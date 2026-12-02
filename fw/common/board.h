/* Board bring-up shared by the loader and the application. */

#ifndef BOARD_H
#define BOARD_H

#include <stdbool.h>
#include <stdint.h>

#include "CH579SFR.h"

#define F_SYS_HZ        32000000u

/* SysTick, used polled: its interrupt stays off. */
#define SYST_CSR            (*(volatile uint32_t *)0xE000E010u)
#define SYST_RVR            (*(volatile uint32_t *)0xE000E014u)
#define SYST_CVR            (*(volatile uint32_t *)0xE000E018u)
#define SYST_CSR_ENABLE     (1u << 0)
#define SYST_CSR_CLKSOURCE  (1u << 2)   /* 1 = core clock */
#define SYST_CSR_COUNTFLAG  (1u << 16)  /* set on wrap, cleared by reading CSR */

/* Station: dock power off first; iron: power hold (PA9) first. Then Fsys = 32 MHz from the crystal with the PLL on (needed by USB). */
void board_init(void);

#if defined(BOARD_IRON)
/*
 * Call from every main loop with a millisecond count. Once USB has been suspended for POWER_OFF_MS
 * (no host on the bus, or the host suspended the port), the power hold (PA9) is released, so an iron
 * taken off USB switches itself off the way the stock firmware does 7 s after losing external power,
 * and BOOST + plug-in reaches the Miniware updater again. Only board_init() after the next reset sets
 * the hold again.
 */
#define POWER_OFF_MS    7000u
void power_poll(uint32_t now_ms);
#else
static inline void power_poll(uint32_t now_ms)
{
    (void)now_ms;
}
#endif

/* Interrupts off, returning the previous PRIMASK for irq_restore(). */
static inline uint32_t irq_save(void)
{
    uint32_t primask;

    __asm__ volatile("mrs %0, primask\n\tcpsid i" : "=r"(primask) : : "memory");
    return primask;
}

static inline void irq_restore(uint32_t primask)
{
    __asm__ volatile("msr primask, %0" : : "r"(primask) : "memory");
}

/* SysTick cycles since *last (a SYST_CVR value); polls must come closer together than one SysTick period. */
static inline uint32_t systick_elapsed(uint32_t *last)
{
    uint32_t now = SYST_CVR;
    uint32_t delta = *last >= now ? *last - now : *last + SYST_RVR + 1u - now;

    *last = now;
    return delta;
}

/* Crude busy wait, never shorter than requested at any clock up to 32 MHz. */
void spin_ms(uint32_t ms);

/* Reload the watchdog counter (harmless while the watchdog reset is off). */
static inline void wdog_feed(void)
{
    R8_WDOG_COUNT = 0;
}

/*
 * The RTC count (32768 Hz), read until two reads agree, as RTC_GetCycle32k() of the SDK: the counter runs on its own
 * clock, and a single read can catch a carry half done (seen on the station as jumps of exactly 2048 and 4096 counts).
 */
static inline uint32_t rtc_count(void)
{
    uint32_t v;

    do {
        v = R32_RTC_CNT_32K;
    } while (v != R32_RTC_CNT_32K);
    return v;
}

/* From now on a watchdog overflow (about 1 s without wdog_feed) resets the chip. */
void wdog_reset_enable(void);

/* R8_RESET_STATUS & RB_RESET_FLAG: why the chip started (RST_FLAG_*). */
static inline uint8_t reset_flag(void)
{
    return R8_RESET_STATUS & RB_RESET_FLAG;
}

/*
 * Writes RAM 0x20000000-0x20007FFF or peripheral registers 0x40000000-0x4000FFFF but the flash controller (the vendor
 * request POKE, :MEM:WRIT) with the widest access the address and length allow; false, nothing written, outside them.
 */
bool board_poke(uint32_t addr, const uint8_t *data, uint16_t len);

/* Software reset; with stay_in_loader the loader does not start the application. Never returns. */
void board_reset(bool stay_in_loader) __attribute__((noreturn));

#endif
