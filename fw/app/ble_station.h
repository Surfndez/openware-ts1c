/*
 * What the station knows of the iron it is linked to (ble_station.c), for the user interface. Station only.
 */

#ifndef BLE_STATION_H
#define BLE_STATION_H

#if defined(BOARD_STATION)

#include <stdbool.h>
#include <stdint.h>

#include "ironos.h"

struct station_link {
    /* The link holds and the iron's telemetry has been read at least once; false from the disconnect until the first reading of the next link. */
    bool linked;
    /* Counts up with every new reading and with every change of linked: a copy of it that differs from this is a new picture. */
    uint32_t seq;
    /* The telemetry words of the last reading, enum ts1c_tel in ironos.h; meaningful while linked. */
    int32_t tel[TS1C_TEL_COUNT];
};

/* The state; ble_poll() writes it, so read it from the main loop. */
const struct station_link *ble_station_link(void);

#endif

#endif
