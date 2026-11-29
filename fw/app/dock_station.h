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

/* The sensor forced for the lift emulator: INPUT_DOCK_OUT, INPUT_DOCK_IN, or INPUT_DOCK_AUTO for the real one; applies at the next tick. */
void dock_station_force(uint8_t mode);

/* The iron was in the dock at the last tick (the forced value, if one is set). */
bool dock_station_iron_in(void);

/*
 * From the PD interrupt (pd.c), for a voltage change or a Hard Reset: PB9 = 0 at once; true if the power was on, and then
 * the next tick takes it as off (powered, the over-current interrupt) and switches it on again once PD allows it.
 */
bool dock_station_pd_cut(void);

#endif

#endif
