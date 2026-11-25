/* Board bring-up shared by the loader and the application. */

#ifndef BOARD_H
#define BOARD_H

#include <stdbool.h>
#include <stdint.h>

#include "CH579SFR.h"

#define F_SYS_HZ        32000000u

/* Dock power off first, then Fsys = 32 MHz from the crystal with the PLL on (needed by USB). */
void board_init(void);

/* Crude busy wait, never shorter than requested at any clock up to 32 MHz. */
void spin_ms(uint32_t ms);

/* Reload the watchdog counter (harmless while the watchdog reset is off). */
static inline void wdog_feed(void)
{
    R8_WDOG_COUNT = 0;
}

/* From now on a watchdog overflow (about 1 s without wdog_feed) resets the chip. */
void wdog_reset_enable(void);

/* R8_RESET_STATUS & RB_RESET_FLAG: why the chip started (RST_FLAG_*). */
static inline uint8_t reset_flag(void)
{
    return R8_RESET_STATUS & RB_RESET_FLAG;
}

/* Software reset; with stay_in_loader the loader does not start the application. Never returns. */
void board_reset(bool stay_in_loader) __attribute__((noreturn));

#endif
