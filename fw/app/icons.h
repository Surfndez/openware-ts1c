/*
 * The station screens' icons (no third-party art): bit i of a row is its column i. Included by
 * the screens (home_station.c, ui_station.c). Station only.
 */

#ifndef ICONS_H
#define ICONS_H

#if defined(BOARD_STATION)

#include <stdint.h>

#include "oled.h"

/* 5x9, the Bluetooth rune */
static const uint16_t bt_rows[] = { 0x004, 0x00c, 0x015, 0x00e, 0x004, 0x00e, 0x015, 0x00c, 0x004 };
static const struct oled_icon icon_bt = { 5, 9, bt_rows };
/* 7x9, the state icon of a lost link: the rune in a wider box */
static const struct oled_icon icon_bt_off = { 7, 9, bt_rows };
/* 5x8, charging */
static const uint16_t bolt_rows[] = { 0x018, 0x00c, 0x006, 0x01f, 0x00c, 0x006, 0x003, 0x001 };
static const struct oled_icon icon_bolt = { 5, 8, bolt_rows };
/* 10x8, asleep or idle: "Zz" */
static const uint16_t sleep_rows[] = { 0x01f, 0x008, 0x004, 0x1e2, 0x09f, 0x040, 0x1e0, 0x000 };
static const struct oled_icon icon_sleep = { 10, 8, sleep_rows };
/* 7x9, heating */
static const uint16_t flame_rows[] = { 0x008, 0x018, 0x01c, 0x05e, 0x07e, 0x077, 0x063, 0x063, 0x036 };
static const struct oled_icon icon_flame = { 7, 9, flame_rows };
/* 7x6, ready; saved */
static const uint16_t check_rows[] = { 0x040, 0x060, 0x031, 0x01b, 0x00e, 0x004 };
static const struct oled_icon icon_check = { 7, 6, check_rows };
/* 9x9, the iron in its cradle */
static const uint16_t dock_rows[] = { 0x0c0, 0x060, 0x030, 0x018, 0x10d, 0x105, 0x101, 0x183, 0x0fe };
static const struct oled_icon icon_dock = { 9, 9, dock_rows };
/* 5x3, cooling */
static const uint16_t arrow_dn_rows[] = { 0x01f, 0x00e, 0x004 };
static const struct oled_icon icon_arrow_dn = { 5, 3, arrow_dn_rows };
/* 3x5, the setpoint; the menu caret */
static const uint16_t arrow_r_rows[] = { 0x001, 0x003, 0x007, 0x003, 0x001 };
static const struct oled_icon icon_arrow_r = { 3, 5, arrow_r_rows };
/* 3x5, before the menu value */
static const uint16_t arrow_l_rows[] = { 0x004, 0x006, 0x007, 0x006, 0x004 };
static const struct oled_icon icon_arrow_l = { 3, 5, arrow_l_rows };
/* 3x3, degree, small */
static const uint16_t deg_small_rows[] = { 0x002, 0x005, 0x002 };
static const struct oled_icon icon_deg_small = { 3, 3, deg_small_rows };
/* 4x4, degree */
static const uint16_t deg4_rows[] = { 0x006, 0x009, 0x009, 0x006 };
static const struct oled_icon icon_deg4 = { 4, 4, deg4_rows };
/* 5x6, a limit */
static const uint16_t lock_rows[] = { 0x00e, 0x011, 0x011, 0x01f, 0x01b, 0x01f };
static const struct oled_icon icon_lock = { 5, 6, lock_rows };
/* 3x5 and 5x3, the chevrons of an energy flow: right, left, up, down */
static const uint16_t chev_r_rows[] = { 0x001, 0x002, 0x004, 0x002, 0x001 };
static const struct oled_icon icon_chev_r = { 3, 5, chev_r_rows };
static const uint16_t chev_l_rows[] = { 0x004, 0x002, 0x001, 0x002, 0x004 };
static const struct oled_icon icon_chev_l = { 3, 5, chev_l_rows };
static const uint16_t chev_up_rows[] = { 0x004, 0x00a, 0x011 };
static const struct oled_icon icon_chev_up = { 5, 3, chev_up_rows };
static const uint16_t chev_dn_rows[] = { 0x011, 0x00a, 0x004 };
static const struct oled_icon icon_chev_dn = { 5, 3, chev_dn_rows };

#endif

#endif
