/*
 * The station's home screen on its display (oled.c): the iron's telemetry from ble_station.c as the status bar,
 * the tip temperature, the setpoint, the supercapacitor voltage and the heater power; and the encoder and the
 * buttons: the encoder sets the iron's temperature, button A turns its heat on and off. Station only.
 */

#ifndef UI_STATION_H
#define UI_STATION_H

#if defined(BOARD_STATION)

#include <stdbool.h>

#include "../common/usb.h"

/*
 * Set the buttons (PA0, PA1) and the encoder (PA5, PA6) as inputs with pull-ups, initialise the display and show the
 * screen of no link. Call once from main() after board_init().
 */
void ui_station_init(void);

/*
 * Poll the encoder and the buttons, send the setpoint or the heat on/off to the iron when due, and redraw and send the
 * screen if it has changed since the last one; call from the main loop.
 */
void ui_station_poll(void);

/*
 * usb_config.extra_out: REQ_INPUT with no data, wValue INPUT_ENC (wIndex the signed number of encoder steps),
 * INPUT_A or INPUT_B; feeds the same code as the real encoder and buttons; or wValue INPUT_DOCK with wIndex
 * INPUT_DOCK_OUT, INPUT_DOCK_IN or INPUT_DOCK_AUTO, which forces the dock sensor (dock_station_force()). Anything else STALLs.
 */
bool ui_station_usb_out(const struct usb_setup *req, const uint8_t *data, uint16_t len);

#endif

#endif
