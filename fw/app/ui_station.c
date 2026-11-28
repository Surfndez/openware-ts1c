/*
 * The home screen, after the stock station's (the user manual, 4.3.1): a status bar on top, the tip temperature
 * large on the left, the setpoint and the supercapacitor voltage in boxes on the right, the heater power bar at
 * the bottom. Not linked: dashes for every value and no status icons.
 *
 * The icons but the moon and the heating mark are from GyverOLED's icons_8x8.h (MIT, see oled.c).
 *
 * The controls, after the stock station's (docs/station.md 3.4): the encoder moves the target temperature by 1 deg C a
 * step; 0.5 s after the last step, if the iron is heating, the target is written to it over Bluetooth. A short press
 * of button A turns the heat off (writes 0) or on (writes the target). Taking the iron out of the dock turns the heat on
 * with the target if it is off. Button B does nothing.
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

#define TARGET_MIN_C        100         /* the stock's limits of the setpoint */
#define TARGET_MAX_C        400
#define TARGET_START_C      300
#define DEBOUNCE_TICKS      32u         /* TMOS_GetSystemClock() ticks of 625 us: 20 ms */
#define LONG_PRESS_TICKS    840u        /* 525 ms: the stock's threshold of a long press */
#define WRITE_DELAY_TICKS   800u        /* 0.5 s after the last encoder step */
#define SHOW_TICKS          3200u       /* the box shows the target for 2 s after the last encoder step */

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
static int target_c = TARGET_START_C;   /* what the encoder sets and button A turns the heat on with */
static bool show_target;                /* the setpoint box shows target_c until show_until */
static uint32_t show_until;
static bool write_armed;                /* target_c goes to the iron at write_at */
static uint32_t write_at;
static bool redraw;
static bool iron_docked;                /* dock_station_iron_in() at the last poll */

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

static int clamp_target(int c)
{
    return c < TARGET_MIN_C ? TARGET_MIN_C : c > TARGET_MAX_C ? TARGET_MAX_C : c;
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

        oled_text((3 - digits) * 24, TIP_Y, text, 4);          /* right-aligned in three digits */
    } else {
        oled_text(0, TIP_Y, "---", 4);
    }
    oled_rect(71, TIP_Y, 74, TIP_Y + 3, OLED_STROKE);       /* the degree sign */
    oled_text(74, TIP_Y + 14, "C", 2);                     /* its bottom on the digits' */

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
            number_text(text, show_target ? target_c : holding);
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

static void show(const struct station_link *link)
{
    shown_seq = link->seq;
    redraw = false;
    draw(link);
    oled_flush();
}

/* One encoder step, +1 or -1: moves the target and, if the iron heats, schedules the write of it. */
static void encoder_step(int dir, uint32_t now)
{
    target_c = clamp_target(target_c + dir);
    show_target = true;
    show_until = now + SHOW_TICKS;
    write_armed = heat_on(ble_station_link());
    write_at = now + WRITE_DELAY_TICKS;
    redraw = true;
}

/* Writes c (0 = off) to the iron at once, dropping a pending encoder write and the target on show. */
static void heat_write(uint16_t c)
{
    show_target = false;
    write_armed = false;
    ble_station_set_temperature(c);
    redraw = true;
}

/* A short press and release of a button: A turns the heat off, or on with the target; B has no function yet. */
static void key_pressed(unsigned key)
{
    const struct station_link *link = ble_station_link();

    if (key != KEY_A || !link->linked) {
        return;
    }
    heat_write(heat_on(link) ? 0u : (uint16_t)target_c);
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
                key_pressed(i);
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
    oled_init();
    show(ble_station_link());
}

void ui_station_poll(void)
{
    const struct station_link *link = ble_station_link();
    uint32_t now = TMOS_GetSystemClock();

    encoder_poll(now);
    keys_poll(now);
    if (iron_docked && !dock_station_iron_in() && link->linked && !heat_on(link)) {
        heat_write((uint16_t)target_c);     /* taken out of the dock: soldering starts, the heat comes on */
    }
    iron_docked = dock_station_iron_in();
    if (write_armed && reached(now, write_at)) {
        write_armed = false;
        if (heat_on(link)) {
            ble_station_set_temperature((uint16_t)target_c);
        }
    }
    if (show_target && reached(now, show_until)) {
        show_target = false;
        redraw = true;
    }
    if (heat_on(link) && !link->write_busy && !write_armed && !show_target) {
        target_c = clamp_target(link->tel[TS1C_TEL_SETPOINT_C]);
    }
    if (link->seq != shown_seq || redraw) {
        show(link);
    }
}

bool ui_station_usb_out(const struct usb_setup *req, const uint8_t *data, uint16_t len)
{
    uint32_t now = TMOS_GetSystemClock();

    (void)data;
    if (req->bRequest != REQ_INPUT || len != 0 || req->wValue > INPUT_B) {
        return false;
    }
    if (req->wValue == INPUT_ENC) {
        int steps = (int16_t)req->wIndex;

        for (; steps > 0; steps--) {
            encoder_step(1, now);
        }
        for (; steps < 0; steps++) {
            encoder_step(-1, now);
        }
    } else {
        key_pressed(req->wValue == INPUT_A ? KEY_A : KEY_B);
    }
    return true;
}

#endif
