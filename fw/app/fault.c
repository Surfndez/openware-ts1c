/*
 * Fault handler of the application. startup.S marks Default_Handler weak and points NMI, HardFault and
 * the other core vectors at it, image.ld defaults every IRQ vector the image does not handle to it;
 * this definition replaces it, so HardFault, NMI and every IRQ the application does not handle end up
 * here: the exception state goes to noinit.fault and the chip resets into the
 * loader, where tools/ts1c.py fault reads it. The BTLOG=1 build restarts the application instead: with no USB to
 * read the loader, its Bluetooth sends the ring with the fault: line again.
 */

#include <stdint.h>

#include "../common/board.h"
#include "../common/log.h"
#include "../common/ts1c.h"

#define XPSR_ALIGN_PAD  (1u << 9)   /* the hardware inserted a word to align the frame to 8 bytes */

/* The frame is r0-r3, r12, lr, pc, xpsr; called from Default_Handler below, still in handler mode. */
void fault_record_and_reset(const uint32_t *frame) __attribute__((noreturn, used));

void fault_record_and_reset(const uint32_t *frame)
{
    uint32_t ipsr;
    struct fault_record *fault = &noinit.fault;

    __asm__ volatile("mrs %0, ipsr" : "=r"(ipsr));
    fault->image_id = *(const volatile uint32_t *)APP_IMAGE_ID_ADDR;
    fault->ipsr = ipsr & 0x3Fu;
    fault->r0 = frame[0];
    fault->r1 = frame[1];
    fault->r2 = frame[2];
    fault->r3 = frame[3];
    fault->r12 = frame[4];
    fault->lr = frame[5];
    fault->pc = frame[6];
    fault->xpsr = frame[7];
    fault->sp = (uint32_t)frame + 32u + ((frame[7] & XPSR_ALIGN_PAD) ? 4u : 0u);
    fault->magic = FAULT_MAGIC;

    log_printf("fault: exc %lu pc 0x%08lx lr 0x%08lx\n", fault->ipsr, fault->pc, fault->lr);
#if defined(BTLOG)
    board_reset(false);             /* no USB to read it from the loader: the app starts again and broadcasts the ring */
#else
    board_reset(true);
#endif
}

/*
 * Cortex-M0: no tst with an immediate, no it blocks; pick the stack the frame is on (bit 2 of
 * EXC_RETURN in lr set = process stack) and call C. Basic asm only: naked functions allow no operands.
 */
__attribute__((naked)) void Default_Handler(void)
{
    __asm__ volatile(
        "movs   r0, #4          \n"
        "mov    r1, lr          \n"
        "tst    r0, r1          \n"
        "beq    1f              \n"
        "mrs    r0, psp         \n"
        "b      2f              \n"
        "1:                     \n"
        "mrs    r0, msp         \n"
        "2:                     \n"
        "bl     fault_record_and_reset \n");
}
