/*
 * Stub application of the TS1C station: keeps the dock off, feeds the
 * watchdog and answers the common vendor requests (INFO, READ, POKE, RESET)
 * over USB, so the loader tooling can be exercised and the application
 * replaced. It logs to the NOINIT ring (tools/ts1c.py log) and a fault ends in
 * the loader with the exception state recorded (fault.c). The image id (build
 * time) is in the vector table, see startup.S.
 */

#include "../common/board.h"
#include "../common/log.h"
#include "../common/ts1c.h"
#include "../common/usb.h"

#define TICK_HZ             10u
#define ALIVE_PERIOD_S      5u

static struct usb_config usb_config = {
    .mode = MODE_APP,
};

int main(void)
{
    log_init();
    board_init();
    usb_config.image_id = *(const volatile uint32_t *)APP_IMAGE_ID_ADDR;
    usb_init(&usb_config);
    log_printf("app start: image %lu, reset flag %u\n", usb_config.image_id, (unsigned)reset_flag());

    SYST_RVR = F_SYS_HZ / TICK_HZ - 1u;
    SYST_CVR = 0;
    SYST_CSR = SYST_CSR_CLKSOURCE | SYST_CSR_ENABLE;
    uint32_t ticks = 0;

    for (;;) {
        wdog_feed();
        usb_poll();
        if ((SYST_CSR & SYST_CSR_COUNTFLAG) && ++ticks == ALIVE_PERIOD_S * TICK_HZ) {
            ticks = 0;
            static uint32_t seconds;
            seconds += ALIVE_PERIOD_S;
            log_printf("alive %lu\n", seconds);
        }
    }
}
