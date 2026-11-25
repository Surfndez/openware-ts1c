/*
 * TS1C station loader (WCH CH579M).
 *
 * The stock Miniware bootloader at 0x0000 starts whatever sits at 0x4000 when
 * the string "TS1C Pedestal APP" is at 0x4300 and button B is not pressed.
 * This loader is that image. It serves the vendor protocol of ts1c.h over USB
 * (read memory, erase and program flash, poke, reset) and starts the
 * application at APP_BASE, so an agent can flash and debug the application
 * from the host without anyone touching the station.
 *
 * It stays in the loader, serving USB forever, when
 *   - the previous run asked for it (boot_magic in the NOINIT area),
 *   - there is no valid application, or
 *   - the watchdog reset the chip and a vendor request arrives within 2 s.
 * Otherwise it starts the application at once.
 *
 * No interrupts are used: everything is polled from the main loop.
 */

#include <stddef.h>

#include "flash.h"
#include "../common/board.h"
#include "../common/ts1c.h"
#include "../common/usb.h"

/* Identification string of the stock application, at 0x4300 (the bootloader keeps its "TS1C Pedestal DFU" at offset 0x300 too). */
__attribute__((section(".ident"), used))
static const char image_ident[] = "TS1C Pedestal APP";

#define WDT_WINDOW_MS   2000u

#define RAM_DATA_FIRST  (RAM_DATA_BASE + 1u)    /* SP must point above the first data word */

/* ---- Polled millisecond counter (SysTick, interrupt off) ------------------- */

#define SYST_CSR            (*(volatile uint32_t *)0xE000E010u)
#define SYST_RVR            (*(volatile uint32_t *)0xE000E014u)
#define SYST_CVR            (*(volatile uint32_t *)0xE000E018u)
#define SYST_CSR_ENABLE     (1u << 0)
#define SYST_CSR_CLKSOURCE  (1u << 2)   /* 1 = core clock */
#define SYST_CSR_COUNTFLAG  (1u << 16)  /* set on wrap, cleared by reading CSR */

static uint32_t ticks_ms;

static void tick_init(void)
{
    SYST_RVR = F_SYS_HZ / 1000u - 1u;
    SYST_CVR = 0;
    SYST_CSR = SYST_CSR_CLKSOURCE | SYST_CSR_ENABLE;
}

static void tick_poll(void)
{
    if (SYST_CSR & SYST_CSR_COUNTFLAG) {
        ticks_ms++;
    }
}

/* ---- Application ------------------------------------------------------------ */

static bool app_valid(void)
{
    uint32_t sp = *(const volatile uint32_t *)APP_BASE;
    uint32_t reset = *(const volatile uint32_t *)(APP_BASE + 4u);

    return sp >= RAM_DATA_FIRST && sp <= RAM_END
        && (reset & 1u) != 0 && reset >= APP_BASE && reset < APP_END;
}

/*
 * Start the application the way the stock bootloader starts this image: its
 * first 0x100 bytes go to RAM 0x20000000 (the stock bootloader forwards every
 * exception through that copy), MSP from its first word, jump to its second.
 * The watchdog reset is armed so that a hung application restarts into the loader.
 */
static void app_start(void) __attribute__((noreturn));
static void app_start(void)
{
    const uint32_t *vectors = (const uint32_t *)APP_BASE;
    uint32_t *ram = (uint32_t *)RAM_BASE;

    usb_off();
    SYST_CSR = 0;
    for (uint32_t i = 0; i < VECTOR_COPY_SIZE / 4u; i++) {
        ram[i] = vectors[i];
    }
    wdog_reset_enable();
    __asm__ volatile(
        "msr    msp, %0\n"
        "cpsie  i\n"
        "bx     %1\n"
        :: "r"(vectors[0]), "r"(vectors[1])
        : "memory");
    __builtin_unreachable();
}

/* ---- Vendor requests of the loader -------------------------------------------- */

static bool loader_out(const struct usb_setup *req, const uint8_t *data, uint16_t len)
{
    uint32_t addr = usb_setup_addr(req);

    switch (req->bRequest) {
    case REQ_ERASE:
        return len == 0 && flash_erase_page(addr);
    case REQ_WRITE:
        return len != 0 && flash_write(addr, data, len);
    }
    return false;
}

static const struct usb_config usb_config = {
    .mode = MODE_LOADER,
    .image_id = 0,
    .extra_out = loader_out,
};

int main(void)
{
    bool stay = false;
    bool window = false;
    uint32_t window_end;

    board_init();
    if (noinit.boot_magic == BOOT_MAGIC) {
        stay = true;
    } else if (!app_valid()) {
        stay = true;
    } else if (reset_flag() == RST_FLAG_WTR) {
        window = true;
    }
    noinit.boot_magic = 0;
    if (!stay && !window) {
        app_start();
    }

    tick_init();
    usb_init(&usb_config);
    window_end = ticks_ms + WDT_WINDOW_MS;
    for (;;) {
        wdog_feed();
        tick_poll();
        usb_poll();
        if (window) {
            if (usb_vendor_seen()) {
                window = false;
            } else if ((int32_t)(ticks_ms - window_end) >= 0) {
                app_start();
            }
        }
    }
}
