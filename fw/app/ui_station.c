/*
 * The home screen, after the stock station's (the user manual, 4.3.1): a status bar on top, the tip temperature
 * large on the left, the setpoint and the supercapacitor voltage in boxes on the right, the heater power bar at
 * the bottom. Not linked: dashes for every value and no status icons.
 *
 * The icons but the moon and the heating mark are from GyverOLED's icons_8x8.h (MIT, see oled.c).
 *
 * The controls, after the stock station's (docs/station.md 3.4): the encoder moves the target temperature (Work Temp
 * of the settings) by Temp Step a step, in the unit of Temp Unit; 0.5 s after the last step, if the iron is heating,
 * the target is written to it over Bluetooth. A short press of button A turns the heat off (writes 0) or on (writes the
 * target); with the iron asleep it writes the target, which wakes it. Taking the iron out of the dock turns the heat
 * on with the target if it is off.
 *
 * Button B opens the menu, as the stock station's (docs/station.md 1.7) without Language and the disconnect: B goes to the
 * next item, after the last one home; A goes home; the encoder changes the value of the item at once; 10 s without
 * input go home. Every change is saved (settings_station.c); a change of the iron's settings (the temperatures and
 * times) is also sent to the iron 0.5 s after the last one (ble_station_send_settings()). The temperatures are kept
 * in deg C; in deg F the encoder steps a deg F copy of each, so that a step of 1 deg F is not lost in the rounding.
 */

#if defined(BOARD_STATION)

#include <stdbool.h>
#include <stdint.h>

#include "CH57xBLE_LIB.H"

#include "../common/board.h"
#include "../common/ts1c.h"
#include "ble_station.h"
#include "dock_station.h"
#include "oled.h"
#include "settings_station.h"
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
/* The panel's top 16 rows glow yellow, the rest blue, with a gap between: only the status bar lives above BODY_Y. */
#define BODY_Y              16
#define TIP_Y               (BODY_Y + 1)    /* the tip temperature, 28 rows at scale 4 */
#define SET_Y0              BODY_Y          /* the setpoint box, 14-row text at scale 2 */
#define SET_Y1              (BODY_Y + 16)
#define VOLT_Y0             (BODY_Y + 19)   /* the voltage box, 7-row text */
#define VOLT_Y1             (BODY_Y + 31)

#define PIN_KEY_A           (1u << 0)   /* the buttons and the encoder phases: inputs with pull-ups, pressed = 0 */
#define PIN_KEY_B           (1u << 1)
#define PIN_ENC_A           (1u << 5)
#define PIN_ENC_B           (1u << 6)

#define DEBOUNCE_TICKS      32u         /* TMOS_GetSystemClock() ticks of 625 us: 20 ms */
#define LONG_PRESS_TICKS    840u        /* 525 ms: the stock's threshold of a long press */
#define WRITE_DELAY_TICKS   800u        /* 0.5 s after the last encoder step */
#define SHOW_TICKS          3200u       /* the box shows the target for 2 s after the last encoder step */
#define MENU_TIMEOUT_TICKS  16000u      /* 10 s without input in the menu go home */
#define BACKLIGHT_CONTRAST  25          /* contrast = Back Light x 25 */

/* The menu: label in two lines at the left (x 0-46), the value in dark digits in a filled box, its unit beside. */
#define MENU_BOX_X0         48
#define MENU_BOX_X1         104
#define MENU_BOX_Y0         30
#define MENU_BOX_Y1         54
#define MENU_LABEL_Y        34
#define MENU_UNIT_X         107
#define MENU_UNIT_Y         39
#define VERSIONS_Y          22          /* the Versions page: three lines 12 rows apart */
#define LOADER_VERSION_ADDR 0x1004u     /* the Miniware loader's version string, "1.80" */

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
static bool show_target;                /* the setpoint box shows Work Temp until show_until */
static uint32_t show_until;
static bool write_armed;                /* Work Temp goes to the iron at write_at */
static uint32_t write_at;
static bool send_armed;                 /* the settings go to the iron at send_at */
static uint32_t send_at;
static bool redraw;
static bool iron_docked;                /* dock_station_iron_in() at the last poll */

enum temp { TEMP_WORK, TEMP_PREHEAT, TEMP_SLEEP, TEMP_COUNT };  /* in this order each one is at most the one before */

enum item {
    ITEM_HOME = -1,
    ITEM_WORK, ITEM_PREHEAT, ITEM_SLEEP, ITEM_SLEEP_TIME, ITEM_IDLE_TIME, ITEM_UNIT, ITEM_STEP, ITEM_LIGHT, ITEM_VERSIONS,
    ITEM_COUNT
};

static int menu_item = ITEM_HOME;
static uint32_t menu_until;             /* home at this time */
static uint16_t *const temp_c[TEMP_COUNT] = {
    &station_settings.work_c, &station_settings.preheat_c, &station_settings.sleep_c,
};
static int temp_f[TEMP_COUNT];          /* the temperatures in deg F; the one the encoder steps while Temp Unit is deg F */

enum { KEY_A, KEY_B, KEY_COUNT };

struct key {
    uint32_t pin;
    bool pressed;                       /* debounced */
    bool raw;                           /* the last reading */
    uint32_t raw_since;
    uint32_t pressed_since;
};

static struct key keys[KEY_COUNT] = { [KEY_A] = { .pin = PIN_KEY_A }, [KEY_B] = { .pin = PIN_KEY_B } };
static unsigned enc_state;              /* (PA5 << 1) | PA6 */
static int enc_count;                   /* transitions in one direction, +2 or -2 make a step */

/* True once the time now is at or past t (ticks of TMOS_GetSystemClock(), wrap-safe). */
static bool reached(uint32_t now, uint32_t t)
{
    return (int32_t)(now - t) >= 0;
}

static int clamp_int(int v, int min, int max)
{
    return v < min ? min : v > max ? max : v;
}

static int c_to_f(int c)
{
    return (c * 9 + 2) / 5 + 32;
}

static int f_to_c(int f)
{
    return ((f - 32) * 5 + 4) / 9;
}

/* A temperature of deg C c in the shown unit. */
static int shown_temp(int c)
{
    return station_settings.fahrenheit ? c_to_f(c) : c;
}

/* The temperature i as the user set it, in the shown unit. */
static int temp_shown(enum temp i)
{
    return station_settings.fahrenheit ? temp_f[i] : *temp_c[i];
}

/*
 * Moves the temperature i one Temp Step up or down in the shown unit, within the stock's limits; raising stops at the
 * temperature above it, lowering takes the ones below down with it. Then the unit that was not stepped is brought in line.
 */
static void temp_step(enum temp i, int dir)
{
    bool f = station_settings.fahrenheit;
    int v[TEMP_COUNT];
    int n;

    for (unsigned j = 0; j < TEMP_COUNT; j++) {
        v[j] = temp_shown((enum temp)j);
    }
    n = clamp_int(v[i] + dir * station_settings.step, shown_temp(SET_TEMP_MIN_C), shown_temp(SET_TEMP_MAX_C));
    if (i > TEMP_WORK && n > v[i - 1]) {
        n = v[i - 1];
    }
    v[i] = n;
    for (unsigned j = i + 1u; j < TEMP_COUNT; j++) {
        v[j] = v[j] > n ? n : v[j];
    }
    for (unsigned j = 0; j < TEMP_COUNT; j++) {
        if (f) {
            temp_f[j] = v[j];
            *temp_c[j] = (uint16_t)clamp_int(f_to_c(v[j]), SET_TEMP_MIN_C, SET_TEMP_MAX_C);
        } else {
            *temp_c[j] = (uint16_t)v[j];
            temp_f[j] = c_to_f(v[j]);
        }
    }
}

/* The iron heats, or will once the write on its way lands. */
static bool heat_on(const struct station_link *link)
{
    return link->linked && (link->write_busy ? link->write_c != 0 : link->tel[TS1C_TEL_SETPOINT_C] != 0);
}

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
    char *end = put_uint(s, (unsigned)clamp_int(v, 0, 999));

    *end = '\0';
    return (int)(end - s);
}

static int text_len(const char *s)
{
    int n = 0;

    while (s[n] != '\0') {
        n++;
    }
    return n;
}

/* The left column of text of n characters at scale centered between the columns x0 and x1. */
static int centered_x(int x0, int x1, int n, unsigned scale)
{
    int width = n * 6 * (int)scale - (int)scale;    /* without the blank column after the last character */

    return x0 + (x1 - x0 + 1 - width) / 2;
}

/* Text centered between the columns x0 and x1, its top at y. */
static void text_centered(int x0, int x1, int y, const char *s, unsigned scale)
{
    oled_text(centered_x(x0, x1, text_len(s), scale), y, s, scale);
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

static void draw_home(const struct station_link *link)
{
    const int32_t *tel = link->tel;
    char text[8];
    int power = 0;

    if (link->linked) {
        draw_status_bar(tel);
        int digits = number_text(text, shown_temp((tel[TS1C_TEL_TIP_DC] + 5) / 10));

        oled_text((3 - digits) * 24, TIP_Y, text, 4);          /* right-aligned in three digits */
    } else {
        oled_text(0, TIP_Y, "---", 4);
    }
    oled_rect(71, TIP_Y, 74, TIP_Y + 3, OLED_STROKE);       /* the degree sign */
    oled_text(74, TIP_Y + 14, station_settings.fahrenheit ? "F" : "C", 2);     /* its bottom on the digits' */

    oled_rect(BOX_X0, SET_Y0, BOX_X1, SET_Y1, OLED_STROKE);
    oled_rect(BOX_X0, VOLT_Y0, BOX_X1, VOLT_Y1, OLED_STROKE);
    if (link->linked) {
        /* what heat_on() decides by: the write on its way, else the telemetry */
        int setpoint = link->write_busy ? (int)link->write_c : (int)tel[TS1C_TEL_SETPOINT_C];
        /* what the iron holds now while reg runs: in the dock or resting on USB at most 150 deg C */
        int holding = link->write_busy || tel[TS1C_TEL_REG_SP_C] == 0 ? setpoint : (int)tel[TS1C_TEL_REG_SP_C];

        if (!show_target && setpoint == 0) {
            text_centered(BOX_X0 + 1, BOX_X1 - 1, SET_Y0 + 2, "OFF", 2);
        } else {
            /* the user's own value in deg F where it is the iron's, not its rounding back from deg C */
            number_text(text, show_target || holding == station_settings.work_c ? temp_shown(TEMP_WORK) : shown_temp(holding));
            text_centered(BOX_X0 + 1, BOX_X1 - 1, SET_Y0 + 2, text, 2);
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
        text_centered(BOX_X0 + 1, BOX_X1 - 1, VOLT_Y0 + 3, text, 1);
        power = tel[TS1C_TEL_POWER_DW] > POWER_FULL_DW ? POWER_FULL_DW : tel[TS1C_TEL_POWER_DW];
    } else {
        text_centered(BOX_X0 + 1, BOX_X1 - 1, SET_Y0 + 2, "---", 2);
        text_centered(BOX_X0 + 1, BOX_X1 - 1, VOLT_Y0 + 3, "---", 1);
    }

    oled_text(0, 54, "Power", 1);
    oled_rect(BAR_X0, BAR_Y0, BAR_X1, BAR_Y1, OLED_STROKE);
    if (power > 0) {
        int inner = BAR_X1 - BAR_X0 - 3;                    /* a pixel of margin inside the outline */
        int width = (inner * power + POWER_FULL_DW - 1) / POWER_FULL_DW;

        oled_rect(BAR_X0 + 2, BAR_Y0 + 2, BAR_X0 + 1 + width, BAR_Y1 - 2, OLED_FILL);
    }
}

/* The value of the menu item as text, and what stands beside it. */
enum unit { UNIT_NONE, UNIT_DEGREE, UNIT_SECOND };

static enum unit item_value(int item, char *text)
{
    const struct station_settings *set = &station_settings;
    unsigned v = 0;
    enum unit unit = UNIT_NONE;

    switch (item) {
    case ITEM_WORK:
    case ITEM_PREHEAT:
    case ITEM_SLEEP:
        v = (unsigned)temp_shown((enum temp)(item - ITEM_WORK));
        unit = UNIT_DEGREE;
        break;
    case ITEM_SLEEP_TIME:
        v = set->sleep_s;
        unit = UNIT_SECOND;
        break;
    case ITEM_IDLE_TIME:
        v = set->idle_s;
        unit = UNIT_SECOND;
        break;
    case ITEM_UNIT:
        text[0] = set->fahrenheit ? 'F' : 'C';
        text[1] = '\0';
        return UNIT_NONE;
    case ITEM_STEP:
        v = set->step;
        unit = UNIT_DEGREE;
        break;
    case ITEM_LIGHT:
        v = set->backlight;
        break;
    }
    *put_uint(text, v) = '\0';
    return unit;
}

static void draw_unit(enum unit unit)
{
    if (unit == UNIT_DEGREE) {
        oled_rect(MENU_UNIT_X, MENU_UNIT_Y, MENU_UNIT_X + 3, MENU_UNIT_Y + 3, OLED_STROKE);     /* the degree sign */
        oled_text(MENU_UNIT_X + 5, MENU_UNIT_Y, station_settings.fahrenheit ? "F" : "C", 2);
    } else if (unit == UNIT_SECOND) {
        oled_text(MENU_UNIT_X, MENU_UNIT_Y, "s", 2);
    }
}

/* The Versions page: the Miniware loader's version and this build's id on the station, the iron's build id while linked. */
static void draw_versions(const struct station_link *link)
{
    const char *loader = (const char *)LOADER_VERSION_ADDR;
    char text[24];
    char *end = text;

    *end++ = 'S';
    *end++ = ':';
    *end++ = ' ';
    for (unsigned i = 0; i < 3; i++) {
        *end++ = loader[i];
    }
    *end++ = ' ';
    *put_uint(end, *(const volatile uint32_t *)APP_IMAGE_ID_ADDR) = '\0';
    oled_text(0, VERSIONS_Y, "HW / FW", 1);
    oled_text(0, VERSIONS_Y + 12, text, 1);
    end = text;
    *end++ = 'P';
    *end++ = ':';
    *end++ = ' ';
    if (link->linked) {
        *put_uint(end, (uint32_t)link->tel[TS1C_TEL_IMAGE_ID]) = '\0';
    } else {
        *end++ = '-';
        *end++ = '-';
        *end = '\0';
    }
    oled_text(0, VERSIONS_Y + 24, text, 1);
}

static void draw_menu(const struct station_link *link)
{
    static const char *const label[ITEM_VERSIONS][2] = {
        [ITEM_WORK] = { "Work", "Temp" }, [ITEM_PREHEAT] = { "Preheat", "Temp" }, [ITEM_SLEEP] = { "Sleep", "Temp" },
        [ITEM_SLEEP_TIME] = { "Sleep", "Time" }, [ITEM_IDLE_TIME] = { "Idle", "Time" },
        [ITEM_UNIT] = { "Temp", "Unit" }, [ITEM_STEP] = { "Temp", "Step" }, [ITEM_LIGHT] = { "Back", "Light" },
    };
    char text[8];

    if (link->linked) {
        draw_status_bar(link->tel);
    }
    if (menu_item == ITEM_VERSIONS) {
        draw_versions(link);
        return;
    }
    oled_text(0, MENU_LABEL_Y, label[menu_item][0], 1);
    oled_text(0, MENU_LABEL_Y + 9, label[menu_item][1], 1);

    enum unit unit = item_value(menu_item, text);
    unsigned scale = text_len(text) > 3 ? 2 : 3;        /* three digits at the large scale fill the box */

    oled_rect(MENU_BOX_X0, MENU_BOX_Y0, MENU_BOX_X1, MENU_BOX_Y1, OLED_FILL);
    oled_text_inv(centered_x(MENU_BOX_X0 + 1, MENU_BOX_X1 - 1, text_len(text), scale),
                  MENU_BOX_Y0 + (MENU_BOX_Y1 - MENU_BOX_Y0 + 1 - 7 * (int)scale) / 2, text, scale);
    draw_unit(unit);
}

static void draw(const struct station_link *link)
{
    oled_clear();
    if (menu_item == ITEM_HOME) {
        draw_home(link);
    } else {
        draw_menu(link);
    }
}

static void show(const struct station_link *link)
{
    shown_seq = link->seq;
    redraw = false;
    draw(link);
    oled_flush();
}

/* A setting changed: it is saved, and sent to the iron 0.5 s after the last change if the iron's side of it (iron) did. */
static void settings_touched(uint32_t now, bool iron)
{
    settings_station_changed(now);
    if (iron) {
        send_armed = true;
        send_at = now + WRITE_DELAY_TICKS;
    }
    redraw = true;
}

/* Work Temp changed: if the iron heats, it gets it 0.5 s after the last change. */
static void work_changed(uint32_t now)
{
    write_armed = heat_on(ble_station_link());
    write_at = now + WRITE_DELAY_TICKS;
    settings_touched(now, true);
}

/* One encoder step, +1 or -1, in the menu: changes the value of the item. */
static void menu_encoder_step(int dir, uint32_t now)
{
    struct station_settings *set = &station_settings;
    bool iron = true;

    switch (menu_item) {
    case ITEM_WORK:
        temp_step(TEMP_WORK, dir);
        work_changed(now);
        return;
    case ITEM_PREHEAT:
    case ITEM_SLEEP:
        temp_step((enum temp)(menu_item - ITEM_WORK), dir);
        break;
    case ITEM_SLEEP_TIME:
        set->sleep_s = (uint16_t)clamp_int(set->sleep_s + dir * SET_TIME_STEP_S, SET_SLEEP_MIN_S, SET_SLEEP_MAX_S);
        break;
    case ITEM_IDLE_TIME:
        set->idle_s = (uint16_t)clamp_int(set->idle_s + dir * SET_TIME_STEP_S, SET_IDLE_MIN_S, SET_IDLE_MAX_S);
        break;
    case ITEM_UNIT:
        set->fahrenheit = dir < 0;                  /* + sets deg C, - sets deg F */
        iron = false;
        break;
    case ITEM_STEP:
        set->step = (uint8_t)clamp_int(set->step + dir, SET_STEP_MIN, SET_STEP_MAX);
        iron = false;
        break;
    case ITEM_LIGHT:
        set->backlight = (uint8_t)clamp_int(set->backlight + dir, SET_LIGHT_MIN, SET_LIGHT_MAX);
        oled_contrast((uint8_t)(set->backlight * BACKLIGHT_CONTRAST));
        iron = false;
        break;
    default:
        return;
    }
    settings_touched(now, iron);
}

/* One encoder step, +1 or -1: in the menu it changes the item; at home it moves the target. */
static void encoder_step(int dir, uint32_t now)
{
    if (menu_item != ITEM_HOME) {
        menu_until = now + MENU_TIMEOUT_TICKS;
        menu_encoder_step(dir, now);
        return;
    }
    temp_step(TEMP_WORK, dir);
    show_target = true;
    show_until = now + SHOW_TICKS;
    work_changed(now);
}

/* Writes c (0 = off) to the iron at once, dropping a pending encoder write and the target on show. */
static void heat_write(uint16_t c)
{
    show_target = false;
    write_armed = false;
    ble_station_set_temperature(c);
    redraw = true;
}

/*
 * A short press and release of a button. In the menu, A goes home and B to the next item, after the last one home; at
 * home B opens the menu, and A turns the heat off, or on with the target; an iron asleep is woken with the target
 * instead of being turned off.
 */
static void key_pressed(unsigned key, uint32_t now)
{
    const struct station_link *link = ble_station_link();

    if (menu_item != ITEM_HOME || key == KEY_B) {
        menu_item = key == KEY_B && menu_item + 1 < ITEM_COUNT ? menu_item + 1 : ITEM_HOME;
        menu_until = now + MENU_TIMEOUT_TICKS;
        show_target = false;
        redraw = true;
        return;
    }
    if (!link->linked) {
        return;
    }
    heat_write(heat_on(link) && link->tel[TS1C_TEL_SLEEP] == 0 ? 0u : station_settings.work_c);
}

static void encoder_poll(uint32_t now)
{
    static const uint8_t forward[4] = { 1, 3, 0, 2 };   /* the next state on the way 0, 1, 3, 2, 0 */
    uint32_t pins = R32_PA_PIN;
    unsigned state = ((pins & PIN_ENC_A) ? 2u : 0u) | ((pins & PIN_ENC_B) ? 1u : 0u);

    if (state == enc_state) {
        return;
    }
    if (state == forward[enc_state]) {
        enc_count++;
    } else if (enc_state == forward[state]) {
        enc_count--;
    }
    enc_state = state;
    if (enc_count >= 2 || enc_count <= -2) {
        encoder_step(enc_count > 0 ? 1 : -1, now);
        enc_count = 0;
    }
}

static void keys_poll(uint32_t now)
{
    uint32_t pins = R32_PA_PIN;

    for (unsigned i = 0; i < KEY_COUNT; i++) {
        struct key *k = &keys[i];
        bool raw = (pins & k->pin) == 0;

        if (raw != k->raw) {
            k->raw = raw;
            k->raw_since = now;
        } else if (raw != k->pressed && now - k->raw_since >= DEBOUNCE_TICKS) {
            k->pressed = raw;
            if (raw) {
                k->pressed_since = now;
            } else if (now - k->pressed_since < LONG_PRESS_TICKS) {
                key_pressed(i, now);
            }
        }
    }
}

void ui_station_init(void)
{
    R32_PA_DIR &= ~(PIN_KEY_A | PIN_KEY_B | PIN_ENC_A | PIN_ENC_B);
    R32_PA_PD_DRV &= ~(PIN_KEY_A | PIN_KEY_B | PIN_ENC_A | PIN_ENC_B);  /* on an input it is the pull-down */
    R32_PA_PU |= PIN_KEY_A | PIN_KEY_B | PIN_ENC_A | PIN_ENC_B;
    enc_state = ((R32_PA_PIN & PIN_ENC_A) ? 2u : 0u) | ((R32_PA_PIN & PIN_ENC_B) ? 1u : 0u);
    settings_station_init();
    for (unsigned i = 0; i < TEMP_COUNT; i++) {
        temp_f[i] = c_to_f(*temp_c[i]);
    }
    oled_init();
    oled_contrast((uint8_t)(station_settings.backlight * BACKLIGHT_CONTRAST));
    show(ble_station_link());
}

void ui_station_poll(void)
{
    const struct station_link *link = ble_station_link();
    uint32_t now = TMOS_GetSystemClock();

    encoder_poll(now);
    keys_poll(now);
    if (dock_station_iron_in() != iron_docked) {
        ble_station_send_dock();                    /* the iron decides where to heat from by this word */
    }
    if (iron_docked && !dock_station_iron_in() && link->linked && !heat_on(link)) {
        heat_write(station_settings.work_c);        /* taken out of the dock: soldering starts, the heat comes on */
    }
    iron_docked = dock_station_iron_in();
    if (write_armed && reached(now, write_at)) {
        write_armed = false;
        if (heat_on(link)) {
            ble_station_set_temperature(station_settings.work_c);
        }
    }
    if (send_armed && reached(now, send_at)) {
        send_armed = false;
        ble_station_send_settings();
    }
    if (menu_item != ITEM_HOME && reached(now, menu_until)) {
        menu_item = ITEM_HOME;
        redraw = true;
    }
    if (show_target && reached(now, show_until)) {
        show_target = false;
        redraw = true;
    }
    settings_station_poll(now);
    if (link->seq != shown_seq || redraw) {
        show(link);
    }
}

bool ui_station_usb_out(const struct usb_setup *req, const uint8_t *data, uint16_t len)
{
    uint32_t now = TMOS_GetSystemClock();

    (void)data;
    if (req->bRequest != REQ_INPUT || len != 0 || req->wValue > INPUT_DOCK
        || (req->wValue == INPUT_DOCK && req->wIndex > INPUT_DOCK_AUTO)) {
        return false;
    }
    if (req->wValue == INPUT_DOCK) {
        dock_station_force((uint8_t)req->wIndex);
    } else if (req->wValue == INPUT_ENC) {
        int steps = (int16_t)req->wIndex;

        for (; steps > 0; steps--) {
            encoder_step(1, now);
        }
        for (; steps < 0; steps++) {
            encoder_step(-1, now);
        }
    } else {
        key_pressed(req->wValue == INPUT_A ? KEY_A : KEY_B, now);
    }
    return true;
}

#endif
