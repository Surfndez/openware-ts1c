/*
 * TS1C loader (WCH CH579M) of the station or the iron, chosen at build time.
 *
 * The stock Miniware bootloader at 0x0000 starts whatever sits at 0x4000 when
 * the string IMAGE_IDENT (ts1c.h) is at 0x4300 and the update button is not pressed.
 * This loader is that image. It serves text commands on the application's USB serial port (fw/common/cdc.c, the
 * syntax of fw/common/scpi.c): the identity, memory reads, the log ring and the fault record the application left
 * (fw/common/cmd_sys.c), erasing and programming the application's flash, a reset (docs/development.md, "Text
 * commands"); and it starts the application at APP_BASE, so an agent can flash and debug the application from the host
 * without anyone touching the board.
 *
 * It stays in the loader, serving USB forever, when
 *   - the previous run asked for it (boot_magic in the NOINIT area),
 *   - there is no valid application, or
 *   - the watchdog reset the chip and within 5 s the host opens the port or sends to it.
 * Otherwise it starts the application at once. On the iron, while it stays, it releases the power
 * hold once USB has been suspended for 7 s (power_poll).
 *
 * What the stock bootloader does is read from the station's dump; the iron's behaves the same
 * (checked by installing this loader on the iron and by a fault there).
 *
 * No interrupts are used: everything is polled from the main loop.
 */

#include <stddef.h>

#include "../common/board.h"
#include "../common/cdc.h"
#include "../common/cmd_sys.h"
#include "../common/flash.h"
#include "../common/ts1c.h"

/* Identification string of the stock application, at 0x4300. */
__attribute__((section(".ident"), used))
static const char image_ident[] = IMAGE_IDENT;

/* The bench's VM sees a board answer on USB 2.4-3.1 s after a reset: within this it opens the port with time to spare. */
#define WDT_WINDOW_MS   5000u

#define RAM_DATA_FIRST  (RAM_DATA_BASE + 1u)    /* SP must point above the first data word */

/* ---- Polled millisecond counter (SysTick, interrupt off) ------------------- */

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

    cdc_off();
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

/* ---- Text commands of the loader ----------------------------------------------- */

/*
 * :FLAS:ERAS <addr>: the 512-byte page at addr, inside [APP_BASE, FLASH_WRITE_END); -222 for any other address, -311
 * if the flash did not take it.
 */
static void cmd_flash_erase(struct scpi *s)
{
    uint32_t addr;

    if (!scpi_arg_uint(s, 0, 0xFFFFFFFFu, &addr)) {
        return;
    }
    if ((addr & (FLASH_PAGE_SIZE - 1u)) != 0 || !flash_writable(addr, FLASH_PAGE_SIZE)) {
        scpi_error(s, SCPI_ERR_DATA_RANGE);
    } else if (!flash_erase_page(addr)) {
        scpi_error(s, SCPI_ERR_MEMORY);
    }
}

/*
 * :FLAS:WRIT <addr>,<block>: the block's bytes, whole words at a word address, into erased flash of the same range,
 * then read back and compared; -222 for an empty block, one of a length or at an address it does not take, -311 if the
 * flash did not take a word or read back otherwise.
 */
static void cmd_flash_write(struct scpi *s)
{
    uint32_t addr;
    const uint8_t *data;
    unsigned len;

    if (!scpi_arg_uint(s, 0, 0xFFFFFFFFu, &addr) || !scpi_arg_block(s, &data, &len)) {
        return;
    }
    if (len == 0 || ((addr | len) & 3u) != 0 || !flash_writable(addr, len)) {
        scpi_error(s, SCPI_ERR_DATA_RANGE);
    } else if (!flash_write(addr, data, (uint16_t)len)) {
        scpi_error(s, SCPI_ERR_MEMORY);
    }
}

/* Flashing first: it runs them by the hundred. */
static const struct scpi_cmd commands[] = {
    { "FLAS:WRIT", cmd_flash_write, 0 },
    { "FLAS:ERAS", cmd_flash_erase, 0 },
    CMD_SYS_ERR,
    CMD_SYS_IDN,
    CMD_SYS_OTHER,
};

/* The session of the USB serial port, set up by main(): no initial values in flash. */
static struct scpi session;
static char reply[CMD_REPLY_SIZE];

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

    session.cmds = commands;
    session.ncmds = sizeof(commands) / sizeof(commands[0]);
    session.out.buf = reply;
    session.out.size = sizeof(reply);
    session.name = "usb";
    tick_init();
    cdc_init(&session);
    window_end = ticks_ms + WDT_WINDOW_MS;
    for (;;) {
        wdog_feed();
        tick_poll();
        cdc_poll();
        cmd_sys_poll();
        power_poll(ticks_ms);
        if (window) {
            if (cdc_host_seen()) {
                window = false;
            } else if ((int32_t)(ticks_ms - window_end) >= 0) {
                app_start();
            }
        }
    }
}
