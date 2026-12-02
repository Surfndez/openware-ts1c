#include "board.h"
#include "ts1c.h"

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

#if defined(BOARD_STATION)

#define PIN_DOCK_POWER  (1u << 9)   /* PB9: dock power switch, high = charging */
#define PIN_ILIMIT_REF  (1u << 3)   /* PB3: current-limit reference (PWM9 in the stock firmware) */

/* Drive the dock power switch and the current-limit reference low as outputs. */
static void dock_off(void)
{
    R32_PB_CLR = PIN_DOCK_POWER | PIN_ILIMIT_REF;
    R32_PB_DIR |= PIN_DOCK_POWER | PIN_ILIMIT_REF;
}

void board_init(void)
{
    dock_off();
    clock_init();
}

#else /* BOARD_IRON */

#define PIN_POWER_HOLD  (1u << 9)   /* PA9: high keeps the iron switched on */

/*
 * Hold the power first, push-pull at 20 mA, as the stock application does right after reset
 * (pwr_EarlyInit, GPIO_ModeOut_PP_20mA); no other pin is touched. PD_DRV is set after DIR: on an
 * input it would switch on the pull-down instead.
 */
void board_init(void)
{
    R32_PA_OUT |= PIN_POWER_HOLD;
    R32_PA_DIR |= PIN_POWER_HOLD;
    R32_PA_PD_DRV |= PIN_POWER_HOLD;
    clock_init();
}

void power_poll(uint32_t now_ms)
{
    static bool suspended;
    static uint32_t since;

    if (!(R8_USB_MIS_ST & RB_UMS_SUSPEND)) {
        suspended = false;
    } else if (!suspended) {
        suspended = true;
        since = now_ms;
    } else if (now_ms - since >= POWER_OFF_MS) {
        R32_PA_CLR = PIN_POWER_HOLD;
    }
}

#endif

static bool in_range(uint32_t addr, uint32_t len, uint32_t start, uint32_t end)
{
    return addr >= start && addr <= end && len <= end - addr;
}

bool board_poke(uint32_t addr, const uint8_t *data, uint16_t len)
{
    if (!in_range(addr, len, RAM_BASE, RAM_END) && !in_range(addr, len, PERIPH_BASE, PERIPH_END)) {
        return false;
    }
    /* The flash controller needs no safe access: poking it would bypass flash_writable() and could
     * erase the Miniware bootloader, the only way back in without a programmer. */
    if (addr < FLASH_CTRL_END && addr + len > FLASH_CTRL_BASE) {
        return false;
    }
    /* the words are put together byte by byte: data may sit at any address (a block inside a command line) */
    if (((addr | len) & 3u) == 0) {
        volatile uint32_t *dst = (volatile uint32_t *)addr;

        for (uint16_t i = 0; i < len; i += 4u) {
            dst[i / 4u] = data[i] | (uint32_t)data[i + 1u] << 8 | (uint32_t)data[i + 2u] << 16
                        | (uint32_t)data[i + 3u] << 24;
        }
    } else if (((addr | len) & 1u) == 0) {
        volatile uint16_t *dst = (volatile uint16_t *)addr;

        for (uint16_t i = 0; i < len; i += 2u) {
            dst[i / 2u] = (uint16_t)(data[i] | data[i + 1u] << 8);
        }
    } else {
        volatile uint8_t *dst = (volatile uint8_t *)addr;

        for (uint16_t i = 0; i < len; i++) {
            dst[i] = data[i];
        }
    }
    return true;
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
