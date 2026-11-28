/* The station's dock power: contacts powered while the iron sits in the dock, with the over-current cut-off. */

#ifndef DOCK_STATION_H
#define DOCK_STATION_H

#if defined(BOARD_STATION)

#include <stdbool.h>

/* The dock sensor pins as inputs, the over-current interrupt line in the NVIC (still masked at the pin). */
void dock_station_init(void);

/* Every 100 ms. */
void dock_station_tick(void);

/* The iron was in the dock at the last tick. */
bool dock_station_iron_in(void);

#endif

#endif
