/*
 * Stub application of the TS1C station or iron: on the station keeps the dock off; on the iron holds
 * the power (PA9) and releases it once USB has been idle for 7 s (power_poll). It feeds the
 * watchdog and answers the common vendor requests (INFO, READ, POKE, RESET)
 * over USB, so the loader tooling can be exercised and the application
 * replaced. It logs to the NOINIT ring (tools/ts1c.py log) and a fault ends in
 * the loader with the exception state recorded (fault.c). The image id (build
 * time) is in the vector table, see startup.S.
 *
 * Bluetooth (ble.c): the iron serves the IronOS GATT services, the station finds the iron and reads
 * them. Everything is polled from the main loop but the BLE link layer interrupt.
 *
 * The iron also measures (sense.c) and logs its values once a minute instead of "alive".
 */

#include "../common/board.h"
#include "../common/log.h"
#include "../common/ts1c.h"
#include "../common/usb.h"
#include "ble.h"
#include "sense.h"

#define TICK_HZ             10u
#define ALIVE_PERIOD_S      5u

#define STACK_BASE          (NOINIT_BASE + NOINIT_SIZE)     /* the stack: 2 KB from here up to RAM_END */
#define STACK_PAINT         0x5354434Bu                     /* "KCTS" in memory */

static struct usb_config usb_config = {
    .mode = MODE_APP,
};

/*
 * Fill the stack below the current frame with STACK_PAINT, so that its deepest use can be read back
 * over USB: tools/ts1c.py read 0x20007800 0x800, the painted words left at the bottom are unused.
 */
static void stack_paint(void)
{
    uint32_t sp;

    __asm__ volatile("mov %0, sp" : "=r"(sp));
    for (volatile uint32_t *p = (volatile uint32_t *)STACK_BASE; (uint32_t)p < sp - 32u; p++) {
        *p = STACK_PAINT;
    }
}

int main(void)
{
    board_init();                           /* first: on the iron it holds the power */
    stack_paint();
    log_init();
    usb_config.image_id = *(const volatile uint32_t *)APP_IMAGE_ID_ADDR;
    usb_init(&usb_config);
    log_printf("app start: image %lu, reset flag %u\n", usb_config.image_id, (unsigned)reset_flag());
#if defined(BOARD_IRON)
    sense_init();
#endif

    SYST_RVR = F_SYS_HZ / TICK_HZ - 1u;
    SYST_CVR = 0;
    SYST_CSR = SYST_CSR_CLKSOURCE | SYST_CSR_ENABLE;
    uint32_t ticks = 0;                     /* SysTick wraps since start, TICK_HZ a second */
    bool ble = ble_init();

    for (;;) {
        wdog_feed();
        usb_poll();
        if (ble) {
            ble_poll();
        }
        if (SYST_CSR & SYST_CSR_COUNTFLAG) {
            ticks++;
#if defined(BOARD_IRON)
            sense_tick(ticks);
#else
            if (ticks % (ALIVE_PERIOD_S * TICK_HZ) == 0) {
                log_printf("alive %lu\n", ticks / TICK_HZ);
            }
#endif
        }
        power_poll(ticks * (1000u / TICK_HZ));
    }
}
