/*
 * The station's user interface on its display (oled.c): the home screen of the iron's telemetry from ble_station.c
 * (home_station.c) and the menu of the settings; and the encoder and the buttons: the encoder sets the iron's
 * temperature, button A turns its heat on and off, button B opens the menu. Station only.
 */

#ifndef UI_STATION_H
#define UI_STATION_H

#if defined(BOARD_STATION)

#include <stdbool.h>
#include <stdint.h>

#include "../common/usb.h"

/*
 * Set the buttons (PA0, PA1) and the encoder (PA5, PA6) as inputs with pull-ups, initialise the display and show the
 * start screen, the OpenWare logo. Call once from main() after board_init().
 */
void ui_station_init(void);

/*
 * Poll the encoder and the buttons, send the setpoint or the heat on/off to the iron when due, and redraw and send the
 * screen if it has changed since the last one, once the logo's 2 s are over; call from the main loop with the
 * milliseconds since it started (SysTick).
 */
void ui_station_poll(uint32_t now_ms);

/*
 * usb_config.extra_out: REQ_INPUT with no data, wValue INPUT_ENC (wIndex the signed number of encoder steps),
 * INPUT_A or INPUT_B; feeds the same code as the real encoder and buttons; or wValue INPUT_DOCK with wIndex
 * INPUT_DOCK_OUT, INPUT_DOCK_IN or INPUT_DOCK_AUTO, which forces the dock sensor (dock_station_force()). Anything else STALLs.
 */
bool ui_station_usb_out(const struct usb_setup *req, const uint8_t *data, uint16_t len);

/*
 * The station sleeps: the iron has stood in the dock for Sleep Time with no input at the station. The heat is off, the
 * display is off, the dock word tells the iron to put its LED out. Any input at the station or taking the iron out of
 * the dock wakes it.
 */
bool ui_station_asleep(void);

/* The iron has stood in the dock for Idle Time with no input at the station: it holds Idle Temp if that is lower than Preheat Temp. */
bool ui_station_dock_idle(void);

#endif

#endif
