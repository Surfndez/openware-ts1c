/*
 * The station's home screens (home_station.c): seven layouts of the iron's telemetry, the one shown chosen by the
 * Screen item of the menu (station_settings.screen); the history of the readings for the graphs. Station only.
 */

#ifndef HOME_STATION_H
#define HOME_STATION_H

#if defined(BOARD_STATION)

#include <stdbool.h>
#include <stdint.h>

#include "ble_station.h"

/* The home screens, in the order of the Screen item; the value is what station_settings.screen holds. */
enum screen {
    SCREEN_A,       /* the tip temperature large, the setpoint and the power beside it, a power bar */
    SCREEN_A2,      /* A with the power budget bar: what the input can give against what the tip and the supercapacitor take */
    SCREEN_B2,      /* the "Prius dash": the iron's power path with its switches, the energy flowing as chevrons */
    SCREEN_D,       /* a dial 0..450 deg C */
    SCREEN_C1,      /* a graph of the tip temperature, the setpoint and the power over 64 s */
    SCREEN_C1B,     /* C1 with the power budget, the power comb split by the source */
    SCREEN_C2,      /* the temperature large and a 128 s strip of the temperature and the power */
    SCREEN_COUNT
};

/* The name of each, as the menu shows it. */
extern const char *const home_station_names[];

/* One telemetry reading of link (linked): appended to the history of the graphs and of the 10 s power average. */
void home_station_sample(const struct station_link *link);

/* The link is gone: the history is emptied. */
void home_station_clear(void);

/* The home screen changes by itself: B2 with a link (the chevrons move), or the READY flash is on. */
bool home_station_animated(const struct station_link *link);

/*
 * Draws the home screen station_settings.screen into the framebuffer (oled_fb, not sent). heat_on: the iron heats or
 * will once the write on its way lands; work_shown: Work Temp in the shown unit; show_work: with the heat off, Work Temp
 * is shown where OFF would be (it has just been turned); anim: the chevrons' phase, one more every redraw tick; now:
 * ticks of TMOS_GetSystemClock(), for the READY flash.
 */
void home_station_draw(const struct station_link *link, bool heat_on, int work_shown, bool show_work, unsigned anim,
                       uint32_t now);

#endif

#endif
