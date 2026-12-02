/*
 * The iron's text commands, see cmd_iron.h; the fields of their replies and parameters are protocol.h's.
 *   - *IDN? OpenWare,TS1C-IRON,<the MAC, 12 hex digits>,<the version string>; :SYST:ERR? (scpi.c).
 *   - :MEAS? the telemetry (enum ts1c_tel): the values of sense.c, the charge state of charge.c and the heat state of
 *     heat.c, one snapshot; :PD? the USB PD snapshot (enum ts1c_pdw) of pd_status_get().
 *   - :TEMP <0..400> and :TEMP?, :HEAT ON|OFF and :HEAT?, :HEAT:REST ON|OFF, :HEAT:BOOST ON|OFF: heat.c's Bluetooth
 *     entry points (heat.h).
 *   - :SETT? and :SETT:PREHEAT|OFF|BOOST <v>: heat.c's settings (enum ts1c_set), the setpoints 10..400 deg C, the off
 *     time 0..65535 s.
 *   - :DOCK <in>,<mV>,<mA>,<sleep> and :DOCK?: the station's dock word (enum ts1c_dockw) for charge.c; the read gives
 *     charge_docked() for IN.
 * Every write is logged.
 */

#if defined(BOARD_IRON)

#include <stdbool.h>
#include <stdint.h>

#include "CH57xBLE_LIB.H"

#include "ble.h"
#include "charge.h"
#include "cmd_iron.h"
#include "heat.h"
#include "pd.h"
#include "protocol.h"
#include "sense.h"
#include "version.h"
#include "../common/log.h"
#include "../common/ts1c.h"

_Static_assert(TS1C_PDW_PDOS == PD_MAX_PDO, "the PD snapshot's PDO words");
_Static_assert(TS1C_TEL_COUNT <= 32u, "TS1C_TEL_UNSIGNED is a mask of 32 words");

#define SETPOINT_MIN_C      10          /* the lowest preheat or boost setting accepted */
#define WORD16_MAX          0xFFFF      /* the off time, the dock word's mV and mA */

/* Fields NAME=value, ',' between them, of words[0, count) named by names; unsigned and hex: masks of the words so printed. */
static void put_fields(struct scpi_out *o, const char *const *names, const int32_t *words, unsigned count,
                       uint32_t unsigned_words, uint32_t hex_words)
{
    for (unsigned i = 0; i < count; i++) {
        if (i != 0) {
            scpi_put_char(o, ',');
        }
        scpi_put(o, names[i]);
        scpi_put_char(o, '=');
        if (hex_words & (1u << i)) {
            scpi_put(o, "0x");
            scpi_put_hex(o, (uint32_t)words[i], 8);
        } else if (unsigned_words & (1u << i)) {
            scpi_put_uint(o, (uint32_t)words[i]);
        } else {
            scpi_put_int(o, words[i]);
        }
    }
}

static void cmd_idn(struct scpi *s)
{
    const volatile uint8_t *mac = (const volatile uint8_t *)ROM_MAC_ADDR;
    struct scpi_out *o = scpi_reply(s);

    scpi_put(o, "OpenWare,TS1C-IRON,");
    for (unsigned i = B_ADDR_LEN; i-- != 0; ) {
        scpi_put_hex(o, mac[i], 2);
    }
    scpi_put_char(o, ',');
    scpi_put(o, version_string());
}

/* Every word of enum ts1c_tel, one snapshot. */
static void cmd_meas(struct scpi *s)
{
    const struct sense *v = sense_values();
    struct heat_tel h;
    int32_t tel[TS1C_TEL_COUNT];

    heat_telemetry(&h);
    tel[TS1C_TEL_UPTIME_DS] = (int32_t)(TMOS_GetSystemClock() / 160u);     /* 625 us ticks to 0.1 s */
    tel[TS1C_TEL_VIN_MV] = v->vin_mv;
    tel[TS1C_TEL_DOCK_MV] = v->dock_mv;
    tel[TS1C_TEL_VBUS_MV] = v->sc_vbus_mv;
    tel[TS1C_TEL_VBAT_MV] = v->sc_vbat_mv;
    tel[TS1C_TEL_IBUS_MA] = v->sc_ibus_ma;
    tel[TS1C_TEL_IBAT_MA] = v->sc_ibat_ma;
    tel[TS1C_TEL_SC_OK] = sense_sc_ok();
    tel[TS1C_TEL_TIP_DC] = v->tip_dc;
    tel[TS1C_TEL_TIP_UV] = v->tip_uv;
    tel[TS1C_TEL_HANDLE_DC] = v->handle_dc;
    tel[TS1C_TEL_SUPERCAP_DC] = v->ntc2_dc;
    tel[TS1C_TEL_CHIP_DC] = v->chip_dc;
    tel[TS1C_TEL_BC_LVL] = v->bc_lvl;
    tel[TS1C_TEL_CHARGE_STATE] = charge_state_code();
    tel[TS1C_TEL_VINREG_MV] = (int32_t)charge_vinreg_mv();
    tel[TS1C_TEL_IBUS_LIM_MA] = (int32_t)charge_ibus_lim_ma();
    tel[TS1C_TEL_HEAT_MODE] = h.mode;
    tel[TS1C_TEL_REG_SRC] = h.src;
    tel[TS1C_TEL_SETPOINT_C] = heat_setpoint_c();
    tel[TS1C_TEL_REG_SP_C] = h.reg_sp_c;
    tel[TS1C_TEL_PULSE_US] = (int32_t)h.pulse_us;
    tel[TS1C_TEL_DUTY_PERMILLE] = (int32_t)h.duty_permille;
    tel[TS1C_TEL_POWER_DW] = (int32_t)h.power_dw;
    tel[TS1C_TEL_TIP_MOHM] = (int32_t)h.tip_mohm;
    tel[TS1C_TEL_IMAGE_ID] = (int32_t)*(const volatile uint32_t *)APP_IMAGE_ID_ADDR;
    tel[TS1C_TEL_SWITCHES] = (int32_t)(charge_switches() | (h.heater_on ? TS1C_SW_HEATER : 0u));
    tel[TS1C_TEL_PD_HV] = pd_source_power_hv();
    tel[TS1C_TEL_VERSION] = (int32_t)version_word();
    put_fields(scpi_reply(s), ts1c_tel_names, tel, TS1C_TEL_COUNT, TS1C_TEL_UNSIGNED, 0);
}

/* Every word of enum ts1c_pdw from one pd_status_get(). */
static void cmd_pd(struct scpi *s)
{
    struct pd_status st;
    int32_t w[TS1C_PDW_COUNT];

    pd_status_get(&st);
    w[TS1C_PDW_STATE] = st.state;
    w[TS1C_PDW_CC] = st.cc;
    w[TS1C_PDW_BC_LVL] = st.bc_lvl;
    w[TS1C_PDW_REV] = st.rev;
    w[TS1C_PDW_PDO_COUNT] = st.pdo_count;
    for (unsigned i = 0; i < TS1C_PDW_PDOS; i++) {
        w[TS1C_PDW_PDO + i] = (int32_t)st.pdo[i];
    }
    w[TS1C_PDW_REQ_MV] = (int32_t)st.req_mv;
    w[TS1C_PDW_REQ_MA] = (int32_t)st.req_ma;
    w[TS1C_PDW_CONTRACT_MV] = (int32_t)st.contract_mv;
    w[TS1C_PDW_CONTRACT_MA] = (int32_t)st.contract_ma;
    w[TS1C_PDW_LONGEST_US] = (int32_t)st.longest_us;
    put_fields(scpi_reply(s), ts1c_pdw_names, w, TS1C_PDW_COUNT, 0xFFFFFFFFu,
               ((1u << TS1C_PDW_PDOS) - 1u) << TS1C_PDW_PDO);
}

static void cmd_temp(struct scpi *s)
{
    int32_t c;

    if (scpi_arg_int(s, 0, HEAT_REG_MAX_C, &c)) {
        log_printf("ble: temp %ld\n", c);
        heat_ble_setpoint((uint16_t)c);
    }
}

static void cmd_temp_query(struct scpi *s)
{
    scpi_put_uint(scpi_reply(s), heat_setpoint_c());
}

static void cmd_heat(struct scpi *s)
{
    bool on;

    if (scpi_arg_bool(s, &on)) {
        log_printf("ble: heat %s\n", on ? "on" : "off");
        if (on ? !heat_ble_on() : !heat_ble_setpoint(0)) {
            scpi_error(s, SCPI_ERR_SETTINGS_CONFLICT);
        }
    }
}

static void cmd_heat_query(struct scpi *s)
{
    scpi_put_bool(scpi_reply(s), heat_on());
}

static void cmd_rest(struct scpi *s)
{
    bool on;

    if (scpi_arg_bool(s, &on)) {
        log_printf("ble: rest %s\n", on ? "on" : "off");
        if (!heat_ble_rest(on)) {
            scpi_error(s, SCPI_ERR_SETTINGS_CONFLICT);
        }
    }
}

static void cmd_boost(struct scpi *s)
{
    bool on;

    if (scpi_arg_bool(s, &on)) {
        log_printf("ble: boost %s\n", on ? "on" : "off");
        heat_ble_boost(on);
    }
}

/* :SETT:<name> of the setting s->cmd->arg. */
static void cmd_sett(struct scpi *s)
{
    enum ts1c_set which = (enum ts1c_set)s->cmd->arg;
    bool time = which == TS1C_SET_OFF_S;
    int32_t v;

    if (scpi_arg_int(s, time ? 0 : SETPOINT_MIN_C, time ? WORD16_MAX : HEAT_REG_MAX_C, &v)) {
        heat_setting_set(which, (uint16_t)v);
        log_printf("ble: setting %s %ld\n", ts1c_set_names[which], v);
    }
}

static void cmd_sett_query(struct scpi *s)
{
    int32_t w[TS1C_SET_COUNT];

    for (unsigned i = 0; i < TS1C_SET_COUNT; i++) {
        w[i] = heat_setting((enum ts1c_set)i);
    }
    put_fields(scpi_reply(s), ts1c_set_names, w, TS1C_SET_COUNT, 0, 0);
}

static void cmd_dock(struct scpi *s)
{
    bool in, sleep;
    int32_t mv, ma;

    if (scpi_arg_bool(s, &in) && scpi_arg_int(s, 0, WORD16_MAX, &mv) && scpi_arg_int(s, 0, WORD16_MAX, &ma)
        && scpi_arg_bool(s, &sleep)) {
        charge_dock_word_set(in, (uint16_t)mv, (uint16_t)ma, sleep);
        log_printf("ble: dock %u %ldmV %ldmA sleep %u\n", (unsigned)in, mv, ma, (unsigned)sleep);
    }
}

static void cmd_dock_query(struct scpi *s)
{
    struct scpi_out *o = scpi_reply(s);
    const uint32_t w[TS1C_DOCKW_COUNT] = {
        [TS1C_DOCKW_IN] = charge_docked(), [TS1C_DOCKW_MV] = charge_dock_word_mv(),
        [TS1C_DOCKW_BUDGET_MA] = charge_dock_word_budget_ma(), [TS1C_DOCKW_SLEEP] = charge_dock_word_sleep(),
    };

    for (unsigned i = 0; i < TS1C_DOCKW_COUNT; i++) {
        if (i != 0) {
            scpi_put_char(o, ',');
        }
        scpi_put(o, ts1c_dockw_names[i]);
        scpi_put_char(o, '=');
        if (i == TS1C_DOCKW_IN || i == TS1C_DOCKW_SLEEP) {
            scpi_put_bool(o, w[i] != 0);
        } else {
            scpi_put_uint(o, w[i]);
        }
    }
}

/* The station's poll first. */
const struct scpi_cmd cmd_iron[] = {
    { "MEAS?", cmd_meas, 0 },
    { "PD?", cmd_pd, 0 },
    { "SYST:ERR?", scpi_cmd_syst_err, 0 },
    { "DOCK", cmd_dock, 0 },
    { "SETT:PREHEAT", cmd_sett, TS1C_SET_PREHEAT_C },
    { "SETT:OFF", cmd_sett, TS1C_SET_OFF_S },
    { "SETT:BOOST", cmd_sett, TS1C_SET_BOOST_C },
    { "TEMP", cmd_temp, 0 },
    { "*IDN?", cmd_idn, 0 },
    { "TEMP?", cmd_temp_query, 0 },
    { "HEAT", cmd_heat, 0 },
    { "HEAT?", cmd_heat_query, 0 },
    { "HEAT:REST", cmd_rest, 0 },
    { "HEAT:BOOST", cmd_boost, 0 },
    { "SETT?", cmd_sett_query, 0 },
    { "DOCK?", cmd_dock_query, 0 },
};

const uint8_t cmd_iron_count = sizeof(cmd_iron) / sizeof(cmd_iron[0]);

#endif
