#include "board.h"
#include "ts1c.h"

#define PIN_DOCK_POWER  (1u << 9)   /* PB9: dock power switch, high = charging */
#define PIN_ILIMIT_REF  (1u << 3)   /* PB3: current-limit reference (PWM9 in the stock firmware) */

__attribute__((section(".noinit")))
struct noinit noinit;

static inline void safe_access_enter(void)
{
    R8_SAFE_ACCESS_SIG = SAFE_ACCESS_SIG1;
    R8_SAFE_ACCESS_SIG = SAFE_ACCESS_SIG2;
}

static inline void safe_access_leave(void)
{
    R8_SAFE_ACCESS_SIG = SAFE_ACCESS_SIG0;
}

/* One iteration takes at least 4 cycles. */
#define SPIN_PER_MS (F_SYS_HZ / 1000u / 4u)

void spin_ms(uint32_t ms)
{
    for (volatile uint32_t n = ms * SPIN_PER_MS; n != 0; n--) {
        __asm__ volatile("nop");
    }
}

/* Drive the dock power switch and the current-limit reference low as outputs. */
static void dock_off(void)
{
    R32_PB_CLR = PIN_DOCK_POWER | PIN_ILIMIT_REF;
    R32_PB_DIR |= PIN_DOCK_POWER | PIN_ILIMIT_REF;
}

/* SetSysClock(CLK_SOURCE_HSE_32MHz) of the WCH SDK, PLL on for USB. */
static void clock_init(void)
{
    safe_access_enter();
    R8_HFCK_PWR_CTRL |= RB_CLK_XT32M_PON;
    safe_access_leave();
    spin_ms(2);                                             /* crystal start-up, the SDK waits 1.2 ms */

    safe_access_enter();
    R16_CLK_SYS_CFG = RB_CLK_OSC32M_XT | (2u << 6) | 0x08;  /* HSE 32 MHz, no divider (0x288) */
    safe_access_leave();

    safe_access_enter();
    R8_HFCK_PWR_CTRL |= RB_CLK_PLL_PON;
    safe_access_leave();
    spin_ms(5);                                             /* PLL lock, as in the WCH USB example */
}

void board_init(void)
{
    dock_off();
    clock_init();
}

void wdog_reset_enable(void)
{
    wdog_feed();
    safe_access_enter();
    R8_RST_WDOG_CTRL |= RB_WDOG_RST_EN;
    safe_access_leave();
}

void board_reset(bool stay_in_loader)
{
    if (stay_in_loader) {
        noinit.boot_magic = BOOT_MAGIC;
    }
    /* With RB_WDOG_RST_EN set a software reset leaves the reset flag as it was (datasheet), so the
     * watchdog reset is switched off by a write of its own before SYS_ResetExecute() of the SDK. */
    safe_access_enter();
    R8_RST_WDOG_CTRL &= ~RB_WDOG_RST_EN;
    safe_access_leave();
    safe_access_enter();
    R8_RST_WDOG_CTRL |= RB_SOFTWARE_RESET;
    safe_access_leave();
    for (;;) {
    }
}
