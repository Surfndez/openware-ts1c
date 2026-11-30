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
    /*
     * The iron's USB PD snapshot (characteristic 9eae1103, enum ts1c_pdw in ironos.h): pd_valid is true once one has
     * been read in this link (false from the disconnect), pd[] holds the words of the last one. The telemetry's seq
     * does not count it; it is read about once a second.
     */
    bool pd_valid;
    int32_t pd[TS1C_PDW_COUNT];
    /* A SetTemperature write is queued or on its way, or the telemetry read after it has not come yet: tel[] does not show it. */
    bool write_busy;
    /* The value of the last ble_station_set_temperature(); meaningful while write_busy. */
    uint16_t write_c;
};

/* The state; ble_poll() writes it, so read it from the main loop. */
const struct station_link *ble_station_link(void);

/*
 * Writes c (deg C, 0 = heat off) to the iron's SetTemperature. false if the link is not up or the iron has no such
 * characteristic; otherwise the value is queued (a newer one replaces a queued one) and goes out when no other GATT
 * procedure runs, after which the telemetry is read at once.
 */
bool ble_station_set_temperature(uint16_t c);

/*
 * Writes the station's settings (station_settings: preheat and boost temperatures, off time)
 * to the iron's TS1C settings characteristic, as they are when the write starts; also done by itself at every link.
 * false if the link is not up or the iron has no such characteristic; otherwise queued like SetTemperature (one waiting
 * settings write at most).
 */
bool ble_station_send_settings(void);

/*
 * Writes the station's dock sensor (dock_station_iron_in()) and its USB PD contract (pd_contract_mv(), pd_budget_ma()), as
 * they are when the write starts, to the iron's TS1C dock characteristic (enum ts1c_dockw); also done by itself at every
 * link, before the settings. false if the link is not up or the iron has no such characteristic; otherwise queued like
 * the settings (one waiting dock write at most).
 */
bool ble_station_send_dock(void);

#endif

#endif
