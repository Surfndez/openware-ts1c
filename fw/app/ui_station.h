/*
 * The station's home screen on its display (oled.c): the iron's telemetry from ble_station.c as the status bar,
 * the tip temperature, the setpoint, the supercapacitor voltage and the heater power. Station only.
 */

#ifndef UI_STATION_H
#define UI_STATION_H

#if defined(BOARD_STATION)

/* Initialise the display and show the screen of no link. Call once from main() after board_init(). */
void ui_station_init(void);

/* Redraw and send the screen if the iron's state has changed since the last one; call from the main loop. */
void ui_station_poll(void);

#endif

#endif
