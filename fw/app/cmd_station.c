/*
 * The station's text commands, see cmd_station.h:
 *   - *IDN?, :SYST:ERR?, :SYST:INFO?, :SYST:RES, :MEM:READ?, :MEM:WRIT, :SYST:CRAS, :SYST:HANG, :LOG?, :LOG:ALL?,
 *     :SYST:FAUL?, :SYST:FAUL:CLE, and :FLAS:ERAS and :FLAS:WRIT of the loader's flash: both boards' (fw/common/cmd_sys.c, scpi.c);
 *   - the controls, as if on the board (ui_station.c): :SYST:KEY A|B[,<ms>] a short press and release, or held ms
 *     (1..65535); :SYST:ENC <n> n steps of the encoder, + clockwise (-32768..32767);
 *   - :SYST:DOCK OUT|IN|AUTO: the dock sensor forced out or in, or the real one again (dock_station_force());
 *   - what the controls set, as commands (ui_station.c): :HEAT ON|OFF and :HEAT? (A at home); :SETT? every setting of
 *     the menu, :SETT:<name> <v> and :SETT:<name>? one (enum ui_set: the temperatures in deg C, the times in s, the
 *     menu's ranges and rules, -222 for a value the menu could not set), :SETT:RES the Reset item;
 *   - :DISP:DATA?: the display's framebuffer (oled_fb) as a 1-bit BMP in a block, 0 dark and 1 lit, white;
 *   - :PD?: the station's USB PD (pd_status_get()), the fields of the iron's :PD? and BUDGET_MA, HV_BLOCK, TRANSITION;
 *   - its iron (pair_station.c, ble_station.c): :IRON? its address, the link, the release; :IRON:LINK ON|OFF the release,
 *     as three presses of B; :IRON:MEAS?, :IRON:PD?, :IRON:IDN? what the station holds of its linked iron: the last
 *     :MEAS? and :PD? it read and the *IDN? reply of the link, in the iron's form, -221 without them.
 * Every write of a setting or of the heat is logged with the transport's name (s->name).
 */

#if defined(BOARD_STATION)

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ble_station.h"
#include "cmd_station.h"
#include "dock_station.h"
#include "oled.h"
#include "pair_station.h"
#include "pd.h"
#include "protocol.h"
#include "settings_station.h"
#include "ui_station.h"
#include "../common/cmd_sys.h"
#include "../common/log.h"

#define BMP_HEADER          62u                     /* the file header (14), the info header (40), two colours (8) */
#define BMP_ROW             (OLED_WIDTH / 8u)       /* bytes of a row: 16, a multiple of 4 as BMP wants */

_Static_assert(CMD_STATION_BMP_SIZE == BMP_HEADER + BMP_ROW * OLED_HEIGHT, "the BMP's size");
_Static_assert(CMD_STATION_REPLY_SIZE >= CMD_REPLY_SIZE, "the station's reply text holds :MEM:READ? too");

static void cmd_key(struct scpi *s)
{
    static const char *const keys[] = { "A", "B" };
    unsigned key;
    int32_t ms = 0;

    if (scpi_arg_choice(s, keys, 2, &key) && (!scpi_arg_present(s) || scpi_arg_int(s, 1, 0xFFFF, &ms))) {
        ui_station_key(key == 1, (uint16_t)ms);
    }
}

static void cmd_enc(struct scpi *s)
{
    int32_t steps;

    if (scpi_arg_int(s, -32768, 32767, &steps)) {
        ui_station_encoder(steps);
    }
}

static void cmd_dock(struct scpi *s)
{
    static const char *const modes[] = {
        [DOCK_FORCE_OUT] = "OUT", [DOCK_FORCE_IN] = "IN", [DOCK_FORCE_AUTO] = "AUTO",
    };
    unsigned mode;

    if (scpi_arg_choice(s, modes, sizeof(modes) / sizeof(modes[0]), &mode)) {
        dock_station_force((uint8_t)mode);
    }
}

static void cmd_heat(struct scpi *s)
{
    bool on;

    if (scpi_arg_bool(s, &on)) {
        log_printf("%s: heat %s\n", s->name, on ? "on" : "off");
        if (!ui_station_heat(on)) {
            scpi_error(s, SCPI_ERR_SETTINGS_CONFLICT);
        }
    }
}

static void cmd_heat_query(struct scpi *s)
{
    scpi_put_bool(scpi_reply(s), ui_station_heat_on());
}

/* ---- The settings ------------------------------------------------------------------------------------------------ */

enum kind { KIND_NUMBER, KIND_UNIT, KIND_BOOL };   /* a value: an integer, C or F (Temp Unit), ON or OFF */

/* Each setting: its name in the headers and in :SETT?, its enum ui_set, the kind of its value. */
#define SETTINGS(X) \
    X("WORK", UI_SET_WORK, NUMBER) X("BOOST", UI_SET_BOOST, NUMBER) X("PREHEAT", UI_SET_PREHEAT, NUMBER) \
    X("IDLETIME", UI_SET_IDLE_TIME, NUMBER) X("IDLETEMP", UI_SET_IDLE_TEMP, NUMBER) \
    X("SLEEPTIME", UI_SET_SLEEP_TIME, NUMBER) X("UNIT", UI_SET_UNIT, UNIT) X("STEP", UI_SET_STEP, NUMBER) \
    X("LIGHT", UI_SET_LIGHT, NUMBER) X("SCREEN", UI_SET_SCREEN, NUMBER) X("NOPD", UI_SET_NOPD, BOOL) \
    X("BEEPSTART", UI_SET_BEEP_START, BOOL) X("BEEPREADY", UI_SET_BEEP_READY, BOOL) X("BEEPLOW", UI_SET_BEEP_LOW, BOOL)

#define SETT_NAME(name, which, kind)    [which] = name,
#define SETT_KIND(name, which, kind)    [which] = KIND_##kind,

static const char *const sett_names[UI_SET_COUNT] = { SETTINGS(SETT_NAME) };
static const uint8_t sett_kinds[UI_SET_COUNT] = { SETTINGS(SETT_KIND) };
static const char *const units[] = { "C", "F" };

static void put_setting(struct scpi_out *o, enum ui_set which)
{
    int32_t v = ui_station_setting(which);

    switch (sett_kinds[which]) {
    case KIND_UNIT:
        scpi_put(o, units[v != 0]);
        break;
    case KIND_BOOL:
        scpi_put_bool(o, v != 0);
        break;
    default:
        scpi_put_int(o, v);
        break;
    }
}

/* :SETT:<name> <v> of the setting s->cmd->arg. */
static void cmd_sett(struct scpi *s)
{
    enum ui_set which = (enum ui_set)s->cmd->arg;
    unsigned unit;
    bool on;
    int32_t v;

    switch (sett_kinds[which]) {
    case KIND_UNIT:
        if (!scpi_arg_choice(s, units, 2, &unit)) {
            return;
        }
        v = (int32_t)unit;
        break;
    case KIND_BOOL:
        if (!scpi_arg_bool(s, &on)) {
            return;
        }
        v = on;
        break;
    default:
        if (!scpi_arg_int(s, INT32_MIN, INT32_MAX, &v)) {
            return;
        }
        break;
    }
    if (!ui_station_setting_set(which, v)) {
        scpi_error(s, SCPI_ERR_DATA_RANGE);
        return;
    }
    log_printf("%s: setting %s %ld\n", s->name, sett_names[which], v);
}

/* :SETT:<name>? of the setting s->cmd->arg. */
static void cmd_sett_query(struct scpi *s)
{
    put_setting(scpi_reply(s), (enum ui_set)s->cmd->arg);
}

static void cmd_sett_all(struct scpi *s)
{
    struct scpi_out *o = scpi_reply(s);

    for (unsigned i = 0; i < UI_SET_COUNT; i++) {
        if (i != 0) {
            scpi_put_char(o, ',');
        }
        scpi_put(o, sett_names[i]);
        scpi_put_char(o, '=');
        put_setting(o, (enum ui_set)i);
    }
}

static void cmd_sett_reset(struct scpi *s)
{
    log_printf("%s: settings reset\n", s->name);
    ui_station_settings_reset();
}

/* ---- The display and PD -------------------------------------------------------------------------------------------- */

/* v as n bytes, least significant first, at p; p past them. */
static char *put_le(char *p, uint32_t v, unsigned n)
{
    while (n-- != 0) {
        *p++ = (char)v;
        v >>= 8;
    }
    return p;
}

/* The framebuffer as a BMP: 128 x 64, 1 bit a pixel, the bottom row first, colour 0 black and 1 white. */
static void cmd_disp_data(struct scpi *s)
{
    char *p = scpi_put_block(scpi_reply(s), CMD_STATION_BMP_SIZE);

    if (p == NULL) {
        scpi_error(s, SCPI_ERR_DATA_RANGE);     /* the replies before it in the line leave no room */
        return;
    }
    *p++ = 'B';
    *p++ = 'M';
    p = put_le(p, CMD_STATION_BMP_SIZE, 4);
    p = put_le(p, 0, 4);
    p = put_le(p, BMP_HEADER, 4);               /* where the pixels start */
    p = put_le(p, 40, 4);                       /* BITMAPINFOHEADER */
    p = put_le(p, OLED_WIDTH, 4);
    p = put_le(p, OLED_HEIGHT, 4);              /* positive: the rows bottom up */
    p = put_le(p, 1, 2);                        /* one plane */
    p = put_le(p, 1, 2);                        /* 1 bit a pixel */
    p = put_le(p, 0, 4);                        /* not compressed */
    p = put_le(p, BMP_ROW * OLED_HEIGHT, 4);
    p = put_le(p, 2835, 4);                     /* 72 dpi both ways */
    p = put_le(p, 2835, 4);
    p = put_le(p, 2, 4);                        /* two colours, both important */
    p = put_le(p, 0, 4);
    p = put_le(p, 0x000000u, 4);                /* 0: dark */
    p = put_le(p, 0xFFFFFFu, 4);                /* 1: lit */
    for (int y = OLED_HEIGHT - 1; y >= 0; y--) {
        const uint8_t *page = &oled_fb[(unsigned)(y >> 3) * OLED_WIDTH];   /* a byte: 8 rows of a column, the top in bit 0 */

        for (unsigned x = 0; x < OLED_WIDTH; x += 8u) {
            unsigned bits = 0;

            for (unsigned i = 0; i < 8u; i++) {
                bits = bits << 1 | (page[x + i] >> (y & 7) & 1u);     /* the leftmost pixel in the top bit */
            }
            *p++ = (char)bits;
        }
    }
}

/* The station's own PD: the words of the iron's :PD?, then what only the station has. */
static void cmd_pd(struct scpi *s)
{
    static const char *const names[] = { "BUDGET_MA", "HV_BLOCK", "TRANSITION" };
    struct scpi_out *o = scpi_reply(s);
    struct pd_status st;
    int32_t w[TS1C_PDW_COUNT];

    pd_status_get(&st);
    pd_status_words(&st, w);
    cmd_put_fields(o, ts1c_pdw_names, w, TS1C_PDW_COUNT, 0xFFFFFFFFu, TS1C_PDW_HEX);
    const int32_t more[] = { (int32_t)st.budget_ma, st.hv_block, st.transition };

    scpi_put_char(o, ',');
    cmd_put_fields(o, names, more, sizeof(more) / sizeof(more[0]), 0xFFFFFFFFu, 0);
}

/* ---- Its iron ------------------------------------------------------------------------------------------------------ */

/* ADDR: the paired iron's address as its *IDN? gives the MAC, 000000000000 for none; LINKED: linked to it; LINK: not released. */
static void cmd_iron_state(struct scpi *s)
{
    struct scpi_out *o = scpi_reply(s);

    scpi_put(o, "ADDR=");
    for (unsigned i = 6; i-- != 0; ) {
        scpi_put_hex(o, station_settings.iron_addr[i], 2);
    }
    scpi_put(o, ",LINKED=");
    scpi_put_bool(o, ble_station_link()->linked);
    scpi_put(o, ",LINK=");
    scpi_put_bool(o, !pair_station_released());
}

static void cmd_iron_link(struct scpi *s)
{
    bool on;

    if (scpi_arg_bool(s, &on) && !pair_station_release(!on, s->name)) {
        scpi_error(s, SCPI_ERR_SETTINGS_CONFLICT);      /* no paired iron to release */
    }
}

/* The linked iron, or NULL with -221. */
static const struct station_link *linked(struct scpi *s)
{
    const struct station_link *link = ble_station_link();

    if (!link->linked) {
        scpi_error(s, SCPI_ERR_SETTINGS_CONFLICT);
        return NULL;
    }
    return link;
}

static void cmd_iron_meas(struct scpi *s)
{
    const struct station_link *link = linked(s);

    if (link != NULL) {
        cmd_put_fields(scpi_reply(s), ts1c_tel_names, link->tel, TS1C_TEL_COUNT, TS1C_TEL_UNSIGNED, 0);
    }
}

static void cmd_iron_pd(struct scpi *s)
{
    const struct station_link *link = linked(s);

    if (link == NULL) {
        return;
    }
    if (!link->pd_valid) {
        scpi_error(s, SCPI_ERR_SETTINGS_CONFLICT);      /* not read in this link yet */
        return;
    }
    cmd_put_fields(scpi_reply(s), ts1c_pdw_names, link->pd, TS1C_PDW_COUNT, 0xFFFFFFFFu, TS1C_PDW_HEX);
}

static void cmd_iron_idn(struct scpi *s)
{
    const struct station_link *link = linked(s);

    if (link == NULL) {
        return;
    }
    if (link->idn_len == 0) {
        scpi_error(s, SCPI_ERR_SETTINGS_CONFLICT);      /* its reply has not come in this link */
        return;
    }
    scpi_put_n(scpi_reply(s), link->idn, link->idn_len);
}

#define SETT_CMDS(name, which, kind)    { "SETT:" name, cmd_sett, which }, { "SETT:" name "?", cmd_sett_query, which },

const struct scpi_cmd cmd_station[] = {
    CMD_SYS_IDN,
    CMD_SYS_ERR,
    { "HEAT", cmd_heat, 0 },
    { "HEAT?", cmd_heat_query, 0 },
    { "SETT?", cmd_sett_all, 0 },
    SETTINGS(SETT_CMDS)
    { "SETT:RES", cmd_sett_reset, 0 },
    { "DISP:DATA?", cmd_disp_data, 0 },
    { "PD?", cmd_pd, 0 },
    { "IRON?", cmd_iron_state, 0 },
    { "IRON:LINK", cmd_iron_link, 0 },
    { "IRON:MEAS?", cmd_iron_meas, 0 },
    { "IRON:PD?", cmd_iron_pd, 0 },
    { "IRON:IDN?", cmd_iron_idn, 0 },
    { "SYST:KEY", cmd_key, 0 },
    { "SYST:ENC", cmd_enc, 0 },
    { "SYST:DOCK", cmd_dock, 0 },
    CMD_SYS_OTHER,
    CMD_SYS_MEM_WRIT,
    CMD_SYS_TEST,
    CMD_SYS_FLAS,
};

const uint8_t cmd_station_count = sizeof(cmd_station) / sizeof(cmd_station[0]);

#endif
