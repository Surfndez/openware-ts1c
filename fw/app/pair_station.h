/*
 * Which iron the station talks to, for the station only: the address of the paired iron is kept in the settings, and an
 * iron becomes paired by following the dock's power (pair_station.c).
 */

#ifndef PAIR_STATION_H
#define PAIR_STATION_H

#if defined(BOARD_STATION)

#include <stdbool.h>
#include <stdint.h>

/* A paired iron is stored. */
bool pair_station_paired(void);

/* An iron is in the dock and the check of which one it is runs. */
bool pair_station_checking(void);

/* A paired iron is stored and addr (as the scan reports it, 6 bytes) is its address. */
bool pair_station_ours(const uint8_t addr[6]);

/*
 * The scan may connect to the advertiser at addr: none while the paired iron is released; while an iron is in the dock
 * and being looked for, any one not turned down; otherwise the paired one.
 */
bool pair_station_may_connect(const uint8_t addr[6]);

/* The linked iron passed the dock check in this stay in the dock: it is the one in this station's dock. */
bool pair_station_docked(void);

/*
 * The paired iron released, on true (three presses of B, ui_station.c; :IRON:LINK OFF): the station drops the link to it
 * and connects to no iron, so that a phone can take it, until it is taken back, on false (three presses of B again,
 * :IRON:LINK ON), an iron is put in the dock or the station resets. why says who for the log. false, with nothing done,
 * for a release with no paired iron.
 */
bool pair_station_release(bool on, const char *why);

/* The paired iron is released (pair_station_release()). */
bool pair_station_released(void);

/* From the main loop at every pass; now_ms is the time in milliseconds. */
void pair_station_poll(uint32_t now_ms);

#endif

#endif
