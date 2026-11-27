/* The station's dock power: contacts powered while the iron sits in the dock, with the over-current cut-off. */

#ifndef DOCK_STATION_H
#define DOCK_STATION_H

#if defined(BOARD_STATION)

/* The dock sensor pins as inputs, the over-current interrupt line in the NVIC (still masked at the pin). */
void dock_station_init(void);

/* Every 100 ms. */
void dock_station_tick(void);

#endif

#endif
