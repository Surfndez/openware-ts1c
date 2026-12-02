/*
 * Pairing of the station with an iron by the dock's power, for the station only (the iron's BLE address is its chip's MAC,
 * public and stable; the dock contacts it reads are in its telemetry, TS1C_TEL_DOCK_MV).
 *
 * When the dock sensor says an iron is in the dock, the station looks for it: it connects to the irons it hears (those not
 * turned down in this search), and for the one connected it watches the contacts the iron reads (the telemetry of a
 * stranger is read but not shown, ble_station.h). The iron is the one in this dock if its contacts read unpowered while
 * this dock is off (off since the iron was put in, or cut by the station for up to 5 s, dock_station_cut(), when the link
 * came with the power already on) and then powered; an iron whose contacts do not follow is another one, in another dock
 * or on a charger, and the station disconnects it and does not connect to it again in this search. The one that follows
 * is stored as the paired iron (station_settings.iron_addr) if it is not already, and from then on is the only one the
 * station connects to. A reading counts only if the dock power state had held for SETTLE_MS before it, so the iron's
 * 100 ms sampling and the link's delay do not pass for the iron's answer. An iron that is connected but sends no
 * telemetry is turned down by the time limit like any other.
 *
 * The search lasts SEEK_MS at most. Once it has ended, by a result or by that time, nothing is looked for until the iron
 * leaves the dock. A paired iron whose contacts are powered while this station's dock is empty sits in another dock: it
 * is forgotten and disconnected, so that the other station can take it. Without a paired iron the station connects to
 * nobody until one is put in its dock.
 *
 * The paired iron may be released (pair_station_release(): three presses of B, :IRON:LINK OFF): the station drops the
 * link and connects to no iron, so that a phone can take the iron, until it is taken back (the same again), an iron is
 * put in the dock (the start of a search) or the station resets; the release is kept in RAM only.
 */

#if defined(BOARD_STATION)

#include <stdbool.h>
#include <stdint.h>

#include "CH57xBLE_LIB.H"

#include "../common/log.h"
#include "ble_station.h"
#include "dock_station.h"
#include "protocol.h"
#include "pair_station.h"
#include "settings_station.h"

#define SETTLE_MS           600u        /* the dock power state must have held this long for a reading to count */
#define CANDIDATE_MS        15000u      /* an iron that has not passed this long after it was connected is turned down: connecting and the first pass, a cut of up to 5 s, the PD ladder */
#define SEEK_MS             45000u      /* the whole search */
#define REJECTS             4u          /* irons turned down in this search that the scan skips */
#define FOREIGN_MS          2000u       /* the paired iron reads powered contacts this long with the dock empty: it is in another dock */

#define ADDR_FMT            "%02X:%02X:%02X:%02X:%02X:%02X"
#define ADDR_ARGS(a)        (a)[5], (a)[4], (a)[3], (a)[2], (a)[1], (a)[0]

static bool seeking;                    /* an iron is in the dock and which one it is is being looked for */
static bool settled;                    /* the search of this stay in the dock is over, by a result or by time; until the iron leaves */
static uint32_t seek_ms;                /* when the search began */
static uint8_t rejects[REJECTS][6];     /* the irons turned down in this search */
static unsigned reject_count;           /* how many entries of rejects[] hold an address */
static unsigned reject_next;            /* the entry the next one goes to */

static struct {
    uint8_t addr[6];
    bool valid;                         /* an iron is connected and being checked */
    uint32_t since_ms;                  /* when the poll saw it connected */
    bool seen_low;                      /* its contacts read unpowered while the dock power was off */
    bool cut_done;                      /* the dock power was cut for it */
} candidate;

static bool released;                   /* the paired iron is released: no link to any iron */
static bool confirmed;                  /* an iron passed in this stay in the dock */
static uint8_t confirmed_addr[6];
static uint32_t last_tel_seq;           /* station_link.tel_seq at the last poll */
static struct {
    bool on;                            /* the paired iron reads powered contacts with the dock empty */
    uint32_t since_ms;
} foreign;

static bool addr_equal(const uint8_t a[6], const uint8_t b[6])
{
    for (unsigned i = 0; i < 6; i++) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

static void addr_copy(uint8_t dst[6], const uint8_t src[6])
{
    for (unsigned i = 0; i < 6; i++) {
        dst[i] = src[i];
    }
}

static bool rejected(const uint8_t addr[6])
{
    for (unsigned i = 0; i < reject_count; i++) {
        if (addr_equal(rejects[i], addr)) {
            return true;
        }
    }
    return false;
}

static void reject_add(const uint8_t addr[6])
{
    addr_copy(rejects[reject_next], addr);
    reject_next = (reject_next + 1u) % REJECTS;
    if (reject_count < REJECTS) {
        reject_count++;
    }
}

bool pair_station_paired(void)
{
    bool any = false;

    for (unsigned i = 0; i < 6; i++) {
        any |= station_settings.iron_addr[i] != 0;
    }
    return any;
}

bool pair_station_checking(void)
{
    return seeking;
}

bool pair_station_ours(const uint8_t addr[6])
{
    return pair_station_paired() && addr_equal(station_settings.iron_addr, addr);
}

bool pair_station_may_connect(const uint8_t addr[6])
{
    return !released && (seeking ? !rejected(addr) : pair_station_ours(addr));
}

bool pair_station_release(bool on, const char *why)
{
    if (on && !pair_station_paired()) {
        return false;
    }
    if (on != released) {
        released = on;
        log_printf("pair: " ADDR_FMT " %s (%s)\n", ADDR_ARGS(station_settings.iron_addr), on ? "released" : "taken back",
                   why);
    }
    return true;
}

bool pair_station_released(void)
{
    return released;
}

bool pair_station_docked(void)
{
    const struct station_link *link = ble_station_link();

    return confirmed && link->connected && addr_equal(link->addr, confirmed_addr);
}

/* Ends the check of the candidate, and with it the hold of the dock power. */
static void candidate_clear(void)
{
    candidate.valid = false;
    dock_station_cut_end();
}

/* The connected iron's contacts followed the dock power. */
static void confirm(const uint8_t addr[6])
{
    if (!pair_station_ours(addr)) {
        addr_copy(station_settings.iron_addr, addr);
        settings_station_changed(TMOS_GetSystemClock());
        log_printf("pair: " ADDR_FMT " follows the dock power, paired\n", ADDR_ARGS(addr));
    } else {
        log_printf("pair: " ADDR_FMT " follows the dock power\n", ADDR_ARGS(addr));
    }
    addr_copy(confirmed_addr, addr);
    confirmed = true;
    settled = true;
    seeking = false;
    reject_count = 0;
    reject_next = 0;
    candidate_clear();
    ble_station_send_dock();            /* both were held back while the iron was not the paired one */
    ble_station_send_settings();
}

static void reject(const uint8_t addr[6])
{
    reject_add(addr);
    candidate_clear();
    log_printf("pair: " ADDR_FMT " does not follow the dock power\n", ADDR_ARGS(addr));
    ble_station_disconnect();
}

/* A new telemetry reading of the connected iron while the dock is searched. */
static void seek_reading(const struct station_link *link)
{
    uint32_t stable_ms;
    bool powered = dock_station_powered(&stable_ms);
    bool contacts = link->tel[TS1C_TEL_DOCK_MV] >= TS1C_DOCK_MIN_MV;

    if (stable_ms < SETTLE_MS) {
        return;
    }
    if (!powered && !contacts) {
        candidate.seen_low = true;
        dock_station_cut_end();
    } else if (!powered) {
        candidate.seen_low = false;     /* unpowered here, powered there: another dock feeds the contacts */
    } else if (contacts) {
        if (candidate.seen_low) {
            confirm(link->addr);
        } else if (candidate.cut_done) {
            reject(link->addr);         /* the cut is over and its contacts never went unpowered */
        } else if (dock_station_cut()) {
            candidate.cut_done = true;
            log_printf("pair: cutting the dock power to check " ADDR_FMT "\n", ADDR_ARGS(link->addr));
        }
    } else {
        reject(link->addr);             /* powered here, unpowered there: not this dock's */
    }
}

static void seek_poll(const struct station_link *link, bool new_reading, uint32_t now_ms)
{
    if ((uint32_t)(now_ms - seek_ms) >= SEEK_MS) {
        log_printf("pair: no iron followed the dock power in 45 s\n");
        seeking = false;
        settled = true;
        reject_count = 0;
        reject_next = 0;
        candidate_clear();
        return;
    }
    if (!link->connected) {
        candidate_clear();
        return;
    }
    if (!candidate.valid || !addr_equal(candidate.addr, link->addr)) {
        candidate_clear();
        addr_copy(candidate.addr, link->addr);
        candidate.valid = true;
        candidate.since_ms = now_ms;
        candidate.seen_low = false;
        candidate.cut_done = false;
    }
    if (new_reading) {
        seek_reading(link);
    }
    if (seeking && candidate.valid && (uint32_t)(now_ms - candidate.since_ms) >= CANDIDATE_MS) {
        reject(candidate.addr);
    }
}

/* The paired iron, with this dock empty, reads powered contacts: it sits in another dock, and that station may have it. */
static void foreign_poll(const struct station_link *link, bool new_reading, uint32_t now_ms)
{
    if (seeking || dock_station_iron_in() || !link->connected || !pair_station_ours(link->addr)) {
        foreign.on = false;
        return;
    }
    if (new_reading) {
        if (link->tel[TS1C_TEL_DOCK_MV] < TS1C_DOCK_MIN_MV) {
            foreign.on = false;
        } else if (!foreign.on) {
            foreign.on = true;
            foreign.since_ms = now_ms;
        }
    }
    if (foreign.on && (uint32_t)(now_ms - foreign.since_ms) >= FOREIGN_MS) {
        foreign.on = false;
        log_printf("pair: " ADDR_FMT " is powered in another dock, forgotten\n", ADDR_ARGS(link->addr));
        for (unsigned i = 0; i < 6; i++) {
            station_settings.iron_addr[i] = 0;
        }
        settings_station_changed(TMOS_GetSystemClock());
    }
}

void pair_station_poll(uint32_t now_ms)
{
    const struct station_link *link = ble_station_link();
    bool new_reading = link->tel_seq != last_tel_seq;

    last_tel_seq = link->tel_seq;
    if (!pair_station_paired()) {
        released = false;               /* forgotten: nothing is released */
    }
    if (!dock_station_iron_in()) {
        seeking = false;
        settled = false;
        confirmed = false;
        reject_count = 0;
        reject_next = 0;
        candidate_clear();
    } else if (!seeking && !settled) {
        pair_station_release(false, "an iron in the dock");
        seeking = true;
        seek_ms = now_ms;
        log_printf("pair: iron in the dock, checking which\n");
    }
    if (seeking) {
        seek_poll(link, new_reading, now_ms);
    }
    foreign_poll(link, new_reading, now_ms);
    if (link->connected && (released || (!seeking && !pair_station_ours(link->addr)))) {
        /* released, a search that ended without it, the iron left in the middle of the check, or it was forgotten */
        ble_station_disconnect();
    }
}

#endif /* BOARD_STATION */
