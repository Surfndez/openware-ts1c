/*
 * What the station knows of the iron it is linked to (ble_station.c), for the user interface. Station only.
 */

#ifndef BLE_STATION_H
#define BLE_STATION_H

#if defined(BOARD_STATION)

#include <stdbool.h>
#include <stdint.h>

#include "protocol.h"

#define BLE_IRON_IDN_SIZE   64u         /* the iron's *IDN? reply kept: OpenWare,TS1C-IRON,<MAC>,<version> */

struct station_link {
    /*
     * Connected to an iron, whichever it is (pair_station.c decides if it is the paired one): from the link's
     * establishment to its end or ble_station_disconnect(). addr is meaningful while it is true.
     */
    bool connected;
    /* The iron's BLE address as the scan reports it. */
    uint8_t addr[6];
    /* Counts up with every telemetry reading stored of the connected iron, the paired one or not. */
    uint32_t tel_seq;
    /*
     * The link holds to the paired iron and its telemetry has been read at least once; false from the disconnect until
     * the first reading of the next link. An iron that is not the paired one is never linked, so the user interface
     * shows nothing of it.
     */
    bool linked;
    /* Counts up with every new reading of the paired iron and with every change of linked: a copy of it that differs from this is a new picture. */
    uint32_t seq;
    /* The telemetry of the last reading of the connected iron, :MEAS? (enum ts1c_tel in protocol.h); the user interface reads it while linked. */
    int32_t tel[TS1C_TEL_COUNT];
    /*
     * The iron's USB PD snapshot, :PD? (enum ts1c_pdw in protocol.h): pd_valid is true once one has been read in this
     * link of the paired iron (false from the disconnect), pd[] holds the words of the last one. The telemetry's seq
     * does not count it; it is read about once a second.
     */
    bool pd_valid;
    int32_t pd[TS1C_PDW_COUNT];
    /*
     * The connected iron's *IDN? reply, asked in the first line of the link: idn_len bytes of idn (cut at
     * BLE_IRON_IDN_SIZE), 0 until it has come and from the disconnect.
     */
    char idn[BLE_IRON_IDN_SIZE];
    uint8_t idn_len;
    /* A :TEMP is queued or on its way, or the reply of its line has not come yet: tel[] does not show it. */
    bool write_busy;
    /* The value of the last ble_station_set_temperature(); meaningful while write_busy. */
    uint16_t write_c;
};

/* The state; ble_poll() writes it, so read it from the main loop. */
const struct station_link *ble_station_link(void);

/*
 * Sends c (deg C, 0 = heat off) to the iron as :TEMP. false if the link is not up or the iron is not the paired one
 * (pair_station.c); otherwise the value is queued (a newer one replaces a queued one) and goes in the next line, at
 * once if no line is out, else right after its reply, with :MEAS? after it.
 */
bool ble_station_set_temperature(uint16_t c);

/*
 * Sends the station's settings (station_settings: the preheat temperature, Idle Temp in its place when lower after Idle Time
 * in the dock, the boost temperature, and the iron's constant off time) to the iron as :SETT:PREHEAT, :SETT:OFF and
 * :SETT:BOOST, as they are when the line is made; also done by itself at every link. false if the link is not ready
 * (connected, the iron's notifications on) or the iron is not the paired one; otherwise queued like :TEMP (one waiting
 * settings write at most).
 */
bool ble_station_send_settings(void);

/*
 * Sends the station's dock sensor (dock_station_iron_in()), its USB PD contract (pd_contract_mv(), pd_budget_ma()) and
 * its sleep (ui_station_asleep()), as they are when the line is made, to the iron as :DOCK (enum ts1c_dockw); also done
 * by itself at every link, before the settings. false if the link is not ready or the iron is not the paired one;
 * otherwise queued like the settings (one waiting dock write at most).
 */
bool ble_station_send_dock(void);

/*
 * Ends the link, once per link, and at once makes it not connected and not linked (seq counts it); nothing if there is
 * none. For an iron that is not the paired one (pair_station.c). The scan starts when the link is over.
 */
void ble_station_disconnect(void);

#endif

#endif
