/*
 * Stub application of the TS1C station: keeps the dock off, feeds the
 * watchdog and answers the common vendor requests (INFO, READ, POKE, RESET)
 * over USB, so the loader tooling can be exercised and the application
 * replaced. The image id (build time) is in the vector table, see startup.S.
 */

#include "../common/board.h"
#include "../common/ts1c.h"
#include "../common/usb.h"

static struct usb_config usb_config = {
    .mode = MODE_APP,
};

int main(void)
{
    board_init();
    usb_config.image_id = *(const volatile uint32_t *)APP_IMAGE_ID_ADDR;
    usb_init(&usb_config);

    for (;;) {
        wdog_feed();
        usb_poll();
    }
}
