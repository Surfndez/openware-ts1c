/*
 * The home screen, after the stock station's (the user manual, 4.3.1): a status bar on top, the tip temperature
 * large on the left, the setpoint and the supercapacitor voltage in boxes on the right, the heater power bar at
 * the bottom. Not linked: dashes for every value and no status icons.
 *
 * The icons but the moon and the heating mark are from GyverOLED's icons_8x8.h (MIT, see oled.c).
 */

#if defined(BOARD_STATION)

#include <stdbool.h>
#include <stdint.h>

#include "../common/ts1c.h"
#include "ble_station.h"
#include "oled.h"
#include "ui_station.h"

#define VBAT_EMPTY_MV       2600        /* the supercapacitor's range, split into three battery levels */
#define VBAT_FULL_MV        4100
#define POWER_FULL_DW       400         /* 40 W, in 0.1 W */

#define BAR_X0              34          /* the power bar's outline, its label to the left */
#define BAR_Y0              51
#define BAR_X1              127
#define BAR_Y1              62
#define BOX_X0              90          /* the setpoint and voltage boxes */
#define BOX_X1              127

static const uint8_t icon_battery[3][8] = {
    { 0x00, 0x3c, 0x7e, 0x42, 0x42, 0x42, 0x42, 0x7e },     /* empty */
    { 0x00, 0x3c, 0x7e, 0x42, 0x42, 0x7e, 0x7e, 0x7e },     /* half */
    { 0x00, 0x3c, 0x7e, 0x7e, 0x7e, 0x7e, 0x7e, 0x7e },     /* full */
};
static const uint8_t icon_bolt[8] = { 0x00, 0x98, 0xdc, 0xfe, 0x7f, 0x3b, 0x19, 0x18 };
static const uint8_t icon_bluetooth[8] = { 0x00, 0x42, 0x24, 0x18, 0xff, 0x99, 0x66, 0x00 };
static const uint8_t icon_moon[8] = { 0x18, 0x7e, 0x66, 0xc3, 0x81, 0x00, 0x00, 0x00 };
static const uint8_t icon_heat[8] = { 0x99, 0x66, 0x00, 0x99, 0x66, 0x00, 0x99, 0x66 };

static uint32_t shown_seq;

/* Appends the decimal v to s, which it returns advanced to the end; the caller ends the string. */
static char *put_uint(char *s, unsigned v)
{
    char digits[10];
    unsigned n = 0;

    do {
        digits[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v != 0);
    while (n != 0) {
        *s++ = digits[--n];
    }
    return s;
}

/* A whole number, limited to 0..999, as text; returns the number of characters. */
static int number_text(char *s, int v)
{
    char *end = put_uint(s, (unsigned)(v < 0 ? 0 : v > 999 ? 999 : v));

    *end = '\0';
    return (int)(end - s);
}

/* Text centered between the columns x0 and x1, its top at y. */
static void text_centered(int x0, int x1, int y, const char *s, unsigned scale)
{
    int width = 0;

    for (const char *p = s; *p != '\0'; p++) {
        width += 6 * (int)scale;
    }
    width -= (int)scale;                    /* the blank column after the last character */
    oled_text(x0 + (x1 - x0 + 1 - width) / 2, y, s, scale);
}

static void draw_status_bar(const int32_t *tel)
{
    int level = 0;

    if (tel[TS1C_TEL_SC_OK] != 0) {
        level = (tel[TS1C_TEL_VBAT_MV] - VBAT_EMPTY_MV) * 3 / (VBAT_FULL_MV - VBAT_EMPTY_MV);
        level = level < 0 ? 0 : level > 2 ? 2 : level;
    }
    oled_icon(0, 0, icon_battery[level]);
    if (tel[TS1C_TEL_CHARGE_STATE] == TS1C_TEL_CHARGE_ON || tel[TS1C_TEL_CHARGE_STATE] == TS1C_TEL_CHARGE_EOC) {
        oled_icon(10, 0, icon_bolt);
    }
    if (tel[TS1C_TEL_REG_SRC] == TS1C_TEL_SRC_USB || tel[TS1C_TEL_REG_SRC] == TS1C_TEL_SRC_TO_USB) {
        oled_icon(20, 0, icon_moon);
    }
    if (tel[TS1C_TEL_HEAT_MODE] == HEAT_REG) {
        oled_icon(30, 0, icon_heat);
    }
    oled_icon(OLED_WIDTH - 8, 0, icon_bluetooth);
}

static void draw(const struct station_link *link)
{
    const int32_t *tel = link->tel;
    char text[8];
    int power = 0;

    oled_clear();
    if (link->linked) {
        draw_status_bar(tel);
        int digits = number_text(text, (tel[TS1C_TEL_TIP_DC] + 5) / 10);

        oled_text((3 - digits) * 24, 13, text, 4);          /* right-aligned in three digits */
    } else {
        oled_text(0, 13, "---", 4);
    }
    oled_rect(71, 13, 74, 16, OLED_STROKE);                 /* the degree sign */
    oled_text(74, 29, "C", 2);

    oled_rect(BOX_X0, 11, BOX_X1, 28, OLED_STROKE);
    oled_rect(BOX_X0, 32, BOX_X1, 45, OLED_STROKE);
    if (link->linked) {
        if (tel[TS1C_TEL_SETPOINT_C] == 0) {
            text_centered(BOX_X0 + 1, BOX_X1 - 1, 12, "OFF", 2);
        } else {
            number_text(text, tel[TS1C_TEL_SETPOINT_C]);
            text_centered(BOX_X0 + 1, BOX_X1 - 1, 12, text, 2);
        }
        if (tel[TS1C_TEL_SC_OK] != 0) {
            unsigned tenths = (unsigned)(tel[TS1C_TEL_VBAT_MV] + 50) / 100u;
            char *end = put_uint(text, tenths / 10u);

            *end++ = '.';
            end = put_uint(end, tenths % 10u);
            *end++ = 'V';
            *end = '\0';
        } else {
            text[0] = '-';
            text[1] = '-';
            text[2] = '-';
            text[3] = '\0';
        }
        text_centered(BOX_X0 + 1, BOX_X1 - 1, 35, text, 1);
        power = tel[TS1C_TEL_POWER_DW] > POWER_FULL_DW ? POWER_FULL_DW : tel[TS1C_TEL_POWER_DW];
    } else {
        text_centered(BOX_X0 + 1, BOX_X1 - 1, 12, "---", 2);
        text_centered(BOX_X0 + 1, BOX_X1 - 1, 35, "---", 1);
    }

    oled_text(0, 54, "Power", 1);
    oled_rect(BAR_X0, BAR_Y0, BAR_X1, BAR_Y1, OLED_STROKE);
    if (power > 0) {
        int inner = BAR_X1 - BAR_X0 - 3;                    /* a pixel of margin inside the outline */
        int width = (inner * power + POWER_FULL_DW - 1) / POWER_FULL_DW;

        oled_rect(BAR_X0 + 2, BAR_Y0 + 2, BAR_X0 + 1 + width, BAR_Y1 - 2, OLED_FILL);
    }
}

static void show(const struct station_link *link)
{
    shown_seq = link->seq;
    draw(link);
    oled_flush();
}

void ui_station_init(void)
{
    oled_init();
    show(ble_station_link());
}

void ui_station_poll(void)
{
    const struct station_link *link = ble_station_link();

    if (link->seq != shown_seq) {
        show(link);
    }
}

#endif
