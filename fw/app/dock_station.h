/* The station's dock power: contacts powered while the iron sits in the dock, with the over-current cut-off. */

#ifndef DOCK_STATION_H
#define DOCK_STATION_H

#if defined(BOARD_STATION)

#include <stdbool.h>
#include <stdint.h>

/* The dock sensor pins as inputs, the over-current interrupt line in the NVIC (still masked at the pin). */
void dock_station_init(void);

/* Every 100 ms. */
void dock_station_tick(void);

/* The sensor forced (:SYST:DOCK, cmd_station.c), for a lift emulator: out, in, or the real one; applies at the next tick. */
#define DOCK_FORCE_OUT      0u
#define DOCK_FORCE_IN       1u
#define DOCK_FORCE_AUTO     2u
void dock_station_force(uint8_t mode);

/* The iron was in the dock at the last tick (the forced value, if one is set). */
bool dock_station_iron_in(void);

/* The dock power is on, and stable_ms is the time in the dock since PB9 last changed (switched on or off, by this module or by PD); it does not count while the dock is empty. */
bool dock_station_powered(uint32_t *stable_ms);

/*
 * Cuts the dock power for the pairing check (pair_station.c) and holds it off: it comes back at least 2 s later, as after an
 * over-current, but not before dock_station_cut_end() or 5 s have passed, or the iron leaves. true if it was on.
 */
bool dock_station_cut(void);

/* The pairing check has what it needed: the power may come back. */
void dock_station_cut_end(void);

/*
 * From the PD interrupt (pd.c), for a Hard Reset: PB9 = 0 at once; true if the power was on, and then the next tick takes
 * it as off (powered, the over-current interrupt) and switches it on again once PD allows it.
 */
bool dock_station_pd_cut(void);

#endif

#endif
