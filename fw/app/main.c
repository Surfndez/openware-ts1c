/*
 * Stub application of the TS1C station or iron: on the station keeps the dock off; on the iron holds
 * the power (PA9) and releases it once USB has been idle for 7 s (power_poll). It feeds the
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
    board_init();                           /* first: on the iron it holds the power */
    log_init();
    usb_config.image_id = *(const volatile uint32_t *)APP_IMAGE_ID_ADDR;
    usb_init(&usb_config);
    log_printf("app start: image %lu, reset flag %u\n", usb_config.image_id, (unsigned)reset_flag());

    SYST_RVR = F_SYS_HZ / TICK_HZ - 1u;
    SYST_CVR = 0;
    SYST_CSR = SYST_CSR_CLKSOURCE | SYST_CSR_ENABLE;
    uint32_t ticks = 0;                     /* SysTick wraps since start, TICK_HZ a second */

    for (;;) {
        wdog_feed();
        usb_poll();
        if (SYST_CSR & SYST_CSR_COUNTFLAG) {
            ticks++;
            if (ticks % (ALIVE_PERIOD_S * TICK_HZ) == 0) {
                log_printf("alive %lu\n", ticks / TICK_HZ);
            }
        }
        power_poll(ticks * (1000u / TICK_HZ));
    }
}
