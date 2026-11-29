/*
 * The iron as an IronOS peripheral (role of Peripheral/APP/peripheral.c and Profile/gattprofile.c of
 * the WCH SDK, reworked): it advertises as Pinecil-XXXXXXXX with the Bulk service UUID in the scan
 * response, as IronOS does, and serves
 *   - Bulk: BulkData (56 bytes, long reads by offset; the measured values of sense.c, the heat state of heat.c
 *     in IronOS units), Build, DeviceID, and the TS1C's own read-only Telemetry (TS1C_TEL_COUNT words, long
 *     reads by offset: every voltage, current, temperature, the charge and heat state; see ironos.h);
 *     the TS1C's own Settings characteristic (TS1C_SET_COUNT u16, whole writes only; see ironos.h); and its Dock
 *     characteristic (TS1C_DOCKW_COUNT u16, whole writes only: the station's dock sensor 0 or 1, its PD contract's mV and
 *     the dock's budget in mA, written by the station at every link and at every change, handed to charge.c, forgotten
 *     at the disconnect; read: charge_docked() and the word's mV and budget); and its read-only PD characteristic
 *     (TS1C_PDW_COUNT words, long reads by offset: the snapshot of the PD sink, see ironos.h);
 *   - Settings: SetTemperature (written: a setpoint for heat.c, 0 stops the heat, 1..400 deg C holds the tip
 *     there, anything else is refused, and a lost link stops the heat whose last command came from here;
 *     read: the reg setpoint heat.c holds now, 0 unless reg is on or pending), SleepTemp (10..400 deg C),
 *     SleepTime (IronOS steps: 0 never, 1..5 x 10 s, 6..15 (v - 5) min) and ShutdownTime (0..60 min, 0 never),
 *     which heat.c keeps in RAM, and save (accepted, nothing is stored).
 * No pairing. One link at a time; advertising restarts after a disconnect.
 */

#if defined(BOARD_IRON)

#include <stdint.h>

#include "CH57xBLE_LIB.H"

#include "ble.h"
#include "charge.h"
#include "heat.h"
#include "ironos.h"
#include "pd.h"
#include "sense.h"
#include "../common/log.h"
#include "../common/ts1c.h"

_Static_assert(TS1C_PDW_PDOS == PD_MAX_PDO, "the PD characteristic's PDO words");

#define ROM_MAC_ADDR        0x40608u   /* the chip's MAC, 6 bytes little-endian; BLE_LibInit takes it from here */
#define ADV_INTERVAL        80u         /* 625 us units: 50 ms, as the WCH example */
#define NAME_PREFIX         "Pinecil-"  /* IronOS: Pinecil-%08X of the low and high 32 bits of the device id, XORed */
#define NAME_LEN            (sizeof(NAME_PREFIX) - 1u + 8u)

#define START_DEVICE_EVT    0x0001u

/* IronOS OperatingMode values (BulkData word 12) */
#define IRONOS_MODE_HOME        0u      /* HomeScreen */
#define IRONOS_MODE_SOLDERING   1u
#define IRONOS_MODE_SLEEPING    3u
#define IRONOS_MODE_DEBUG       5u      /* DebugMenuReadout */

static tmosTaskID iron_task;
static uint8_t mac[B_ADDR_LEN];
static char name[GAP_DEVICE_NAME_LEN + 1];  /* zero-padded, as GGS_SetParameter wants GAP_DEVICE_NAME_LEN bytes */
static bool bulk_read_logged;               /* the first BulkData read of a link goes to the log */
static bool linked;                         /* a central is connected */

bool ble_iron_linked(void)
{
    return linked;
}

/* Advertising: flags, complete name. Scan response: the Bulk service UUID. */
static uint8_t adv_data[3 + 2 + NAME_LEN] = {
    2, GAP_ADTYPE_FLAGS, GAP_ADTYPE_FLAGS_GENERAL | GAP_ADTYPE_FLAGS_BREDR_NOT_SUPPORTED,
    1 + NAME_LEN, GAP_ADTYPE_LOCAL_NAME_COMPLETE,
};
static uint8_t scan_rsp_data[2 + ATT_UUID_SIZE] = {
    1 + ATT_UUID_SIZE, GAP_ADTYPE_128BIT_MORE,
};

static const uint8_t bulk_service_uuid[ATT_UUID_SIZE] = IRONOS_BULK_UUID(IRONOS_BULK_SERVICE);
static const uint8_t bulk_data_uuid[ATT_UUID_SIZE] = IRONOS_BULK_UUID(IRONOS_BULK_DATA);
static const uint8_t build_uuid[ATT_UUID_SIZE] = IRONOS_BULK_UUID(IRONOS_BULK_BUILD);
static const uint8_t device_id_uuid[ATT_UUID_SIZE] = IRONOS_BULK_UUID(IRONOS_BULK_DEVICE_ID);
static const uint8_t telemetry_uuid[ATT_UUID_SIZE] = IRONOS_BULK_UUID(IRONOS_BULK_TELEMETRY);
static const uint8_t settings_uuid[ATT_UUID_SIZE] = IRONOS_BULK_UUID(IRONOS_BULK_SETTINGS);
static const uint8_t dock_uuid[ATT_UUID_SIZE] = IRONOS_BULK_UUID(IRONOS_BULK_DOCK);
static const uint8_t pd_uuid[ATT_UUID_SIZE] = IRONOS_BULK_UUID(IRONOS_BULK_PD);
static const uint8_t settings_service_uuid[ATT_UUID_SIZE] = IRONOS_SETTINGS_UUID(IRONOS_SETTINGS_SERVICE);
static const uint8_t set_temperature_uuid[ATT_UUID_SIZE] = IRONOS_SETTINGS_UUID(IRONOS_SET_TEMPERATURE);
static const uint8_t sleep_temp_uuid[ATT_UUID_SIZE] = IRONOS_SETTINGS_UUID(IRONOS_SET_SLEEP_TEMP);
static const uint8_t sleep_time_uuid[ATT_UUID_SIZE] = IRONOS_SETTINGS_UUID(IRONOS_SET_SLEEP_TIME);
static const uint8_t shutdown_time_uuid[ATT_UUID_SIZE] = IRONOS_SETTINGS_UUID(IRONOS_SET_SHUTDOWN_TIME);
static const uint8_t save_uuid[ATT_UUID_SIZE] = IRONOS_SETTINGS_UUID(IRONOS_SETTINGS_SAVE);

static const gattAttrType_t bulk_service = { ATT_UUID_SIZE, bulk_service_uuid };
static const gattAttrType_t settings_service = { ATT_UUID_SIZE, settings_service_uuid };

static uint8_t props_read = GATT_PROP_READ;
static uint8_t props_read_write = GATT_PROP_READ | GATT_PROP_WRITE;
static uint8_t props_setting = GATT_PROP_READ | GATT_PROP_WRITE | GATT_PROP_WRITE_NO_RSP;

/* Values. BulkData and Telemetry are refreshed by a read at offset 0, so a long read sees one snapshot. */
static uint8_t bulk_data[IRONOS_BULK_SIZE];
static uint8_t telemetry[TS1C_TEL_SIZE];
static uint8_t build[16];                   /* "v0.0." and the image id in decimal, at most 15 bytes and a NUL */
static uint16_t build_len;
static uint8_t device_id[8];                /* the MAC as u64 LE, as IronOS */
static uint8_t set_temperature[2];          /* u16 LE, filled from heat_setpoint_c() on every read */
static uint8_t sleep_temp[2];               /* u16 LE, filled from heat_setting() on every read, as the next two */
static uint8_t sleep_time[2];
static uint8_t shutdown_time[2];
static uint8_t settings[TS1C_SET_SIZE];     /* enum ts1c_set, u16 LE each, filled on every read */
static uint8_t dock[TS1C_DOCKW_SIZE];       /* enum ts1c_dockw, u16 LE each, filled from charge.c on every read */
static uint8_t pd_snap[TS1C_PDW_SIZE];      /* enum ts1c_pdw, u32 LE each, a read at offset 0 refreshes it */
static uint8_t save[2];                     /* reads as 0 */

static gattAttribute_t bulk_attrs[] = {
    { { ATT_BT_UUID_SIZE, primaryServiceUUID }, GATT_PERMIT_READ, 0, (uint8_t *)&bulk_service },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_read },
    { { ATT_UUID_SIZE, bulk_data_uuid }, GATT_PERMIT_READ, 0, bulk_data },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_read },
    { { ATT_UUID_SIZE, build_uuid }, GATT_PERMIT_READ, 0, build },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_read },
    { { ATT_UUID_SIZE, device_id_uuid }, GATT_PERMIT_READ, 0, device_id },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_read },
    { { ATT_UUID_SIZE, telemetry_uuid }, GATT_PERMIT_READ, 0, telemetry },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_read_write },
    { { ATT_UUID_SIZE, settings_uuid }, GATT_PERMIT_READ | GATT_PERMIT_WRITE, 0, settings },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_read_write },
    { { ATT_UUID_SIZE, dock_uuid }, GATT_PERMIT_READ | GATT_PERMIT_WRITE, 0, dock },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_read },
    { { ATT_UUID_SIZE, pd_uuid }, GATT_PERMIT_READ, 0, pd_snap },
};

static gattAttribute_t settings_attrs[] = {
    { { ATT_BT_UUID_SIZE, primaryServiceUUID }, GATT_PERMIT_READ, 0, (uint8_t *)&settings_service },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_setting },
    { { ATT_UUID_SIZE, set_temperature_uuid }, GATT_PERMIT_READ | GATT_PERMIT_WRITE, 0, set_temperature },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_setting },
    { { ATT_UUID_SIZE, sleep_temp_uuid }, GATT_PERMIT_READ | GATT_PERMIT_WRITE, 0, sleep_temp },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_setting },
    { { ATT_UUID_SIZE, sleep_time_uuid }, GATT_PERMIT_READ | GATT_PERMIT_WRITE, 0, sleep_time },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_setting },
    { { ATT_UUID_SIZE, shutdown_time_uuid }, GATT_PERMIT_READ | GATT_PERMIT_WRITE, 0, shutdown_time },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_setting },
    { { ATT_UUID_SIZE, save_uuid }, GATT_PERMIT_READ | GATT_PERMIT_WRITE, 0, save },
};

static void put_u32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static void put_u16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

/* IronOS SleepTime steps and seconds: 0 never, 1..5 x 10 s, 6..15 (v - 5) min. */
#define SLEEP_STEP_MAX      15u
#define SHUTDOWN_MAX_MIN    60u
#define SETPOINT_MIN_C      10u         /* the lowest sleep or preheat temperature accepted */

static uint16_t sleep_step_to_s(uint16_t step)
{
    return step <= 5u ? (uint16_t)(step * 10u) : (uint16_t)((step - 5u) * 60u);
}

static uint16_t sleep_s_to_step(uint16_t s)
{
    if (s == 0) {
        return 0;
    }
    if (s < 60u) {
        return s / 10u > 1u ? s / 10u : 1u;
    }
    return 5u + s / 60u < SLEEP_STEP_MAX ? 5u + s / 60u : SLEEP_STEP_MAX;
}

static uint32_t positive(int32_t value)
{
    return value > 0 ? (uint32_t)value : 0u;
}

/*
 * What the application knows, in the units of IronOS (ble_handlers.cpp): the uptime (returned), the values of
 * sense.c and the heat state of heat.c: the power level (PWM, 0..255 of the duty over the last full second), the
 * source (0, DC: there is no PD or QC here), the tip resistance, the maximum temperature, the operating mode
 * (HomeScreen with the heat off, DebugMenuReadout in rtip and otg, Soldering in reg from the supercapacitor,
 * Sleeping in reg from USB, where it only holds the idle setpoint, and in reg's sleep) and the estimated power. Only the
 * Hall sensor and the movement words are left 0 (the accelerometer does not answer on this iron). Word 10 carries the
 * amplifier output at PA15, not the thermocouple-referred uV of IronOS: the amplifier's gain is not known.
 */
static uint32_t bulk_data_fill(void)
{
    uint32_t uptime = TMOS_GetSystemClock() / 160u;         /* 625 us ticks to 0.1 s */
    const struct sense *s = sense_values();
    struct heat_tel h;
    uint32_t mode;

    heat_telemetry(&h);
    if (h.mode == HEAT_REG) {
        mode = h.sleep || !(h.src == HEAT_SRC_CAP || h.src == HEAT_SRC_TO_CAP) ? IRONOS_MODE_SLEEPING
                                                                              : IRONOS_MODE_SOLDERING;
    } else {
        mode = h.mode == HEAT_OFF ? IRONOS_MODE_HOME : IRONOS_MODE_DEBUG;
    }
    tmos_memset(bulk_data, 0, sizeof(bulk_data));
    put_u32(&bulk_data[IRONOS_BULK_TIP_C * 4u], positive(s->tip_dc) / 10u);
    put_u32(&bulk_data[IRONOS_BULK_SETPOINT_C * 4u], heat_setpoint_c());
    put_u32(&bulk_data[IRONOS_BULK_INPUT_DV * 4u], positive(s->vin_mv + 50) / 100u);
    put_u32(&bulk_data[IRONOS_BULK_HANDLE_DC * 4u], positive(s->handle_dc));
    put_u32(&bulk_data[IRONOS_BULK_PWM * 4u], h.duty_permille * 255u / 1000u);
    put_u32(&bulk_data[IRONOS_BULK_SOURCE * 4u], 0);
    put_u32(&bulk_data[IRONOS_BULK_TIP_RES_DOHM * 4u], h.tip_mohm / 100u);
    put_u32(&bulk_data[IRONOS_BULK_UPTIME_DS * 4u], uptime);
    put_u32(&bulk_data[IRONOS_BULK_MAX_C * 4u], HEAT_REG_MAX_C);
    put_u32(&bulk_data[IRONOS_BULK_TIP_UV * 4u], positive(s->tip_uv));
    put_u32(&bulk_data[IRONOS_BULK_MODE * 4u], mode);
    put_u32(&bulk_data[IRONOS_BULK_POWER_DW * 4u], h.power_dw);
    return uptime;
}

#define put_tel(word, value)    put_u32(&telemetry[(word) * 4u], (value))

/* Telemetry: every word of enum ts1c_tel, one snapshot. */
static void telemetry_fill(void)
{
    const struct sense *s = sense_values();
    struct heat_tel h;

    heat_telemetry(&h);
    put_tel(TS1C_TEL_UPTIME_DS, TMOS_GetSystemClock() / 160u);
    put_tel(TS1C_TEL_VIN_MV, (uint32_t)s->vin_mv);
    put_tel(TS1C_TEL_DOCK_MV, (uint32_t)s->dock_mv);
    put_tel(TS1C_TEL_VBUS_MV, (uint32_t)s->sc_vbus_mv);
    put_tel(TS1C_TEL_VBAT_MV, (uint32_t)s->sc_vbat_mv);
    put_tel(TS1C_TEL_IBUS_MA, (uint32_t)s->sc_ibus_ma);
    put_tel(TS1C_TEL_IBAT_MA, (uint32_t)s->sc_ibat_ma);
    put_tel(TS1C_TEL_SC_OK, sense_sc_ok());
    put_tel(TS1C_TEL_TIP_DC, (uint32_t)s->tip_dc);
    put_tel(TS1C_TEL_TIP_UV, (uint32_t)s->tip_uv);
    put_tel(TS1C_TEL_HANDLE_DC, (uint32_t)s->handle_dc);
    put_tel(TS1C_TEL_SUPERCAP_DC, (uint32_t)s->ntc2_dc);
    put_tel(TS1C_TEL_CHIP_DC, (uint32_t)s->chip_dc);
    put_tel(TS1C_TEL_BC_LVL, s->bc_lvl);
    put_tel(TS1C_TEL_CHARGE_STATE, charge_state_code());
    put_tel(TS1C_TEL_VINREG_MV, charge_vinreg_mv());
    put_tel(TS1C_TEL_IBUS_LIM_MA, charge_ibus_lim_ma());
    put_tel(TS1C_TEL_HEAT_MODE, h.mode);
    put_tel(TS1C_TEL_REG_SRC, h.src);
    put_tel(TS1C_TEL_SETPOINT_C, heat_setpoint_c());
    put_tel(TS1C_TEL_REG_SP_C, h.reg_sp_c);
    put_tel(TS1C_TEL_PULSE_US, h.pulse_us);
    put_tel(TS1C_TEL_DUTY_PERMILLE, h.duty_permille);
    put_tel(TS1C_TEL_POWER_DW, h.power_dw);
    put_tel(TS1C_TEL_TIP_MOHM, h.tip_mohm);
    put_tel(TS1C_TEL_SLEEP, h.sleep);
    put_tel(TS1C_TEL_IMAGE_ID, *(const volatile uint32_t *)APP_IMAGE_ID_ADDR);
    put_tel(TS1C_TEL_SWITCHES, charge_switches() | (h.heater_on ? TS1C_SW_HEATER : 0u));
    put_tel(TS1C_TEL_PD_HV, pd_source_power_hv());
}

/* The PD characteristic: every word of enum ts1c_pdw from one pd_status_get(). */
static void pd_fill(void)
{
    struct pd_status st;

    pd_status_get(&st);
    put_u32(&pd_snap[TS1C_PDW_STATE * 4u], st.state);
    put_u32(&pd_snap[TS1C_PDW_CC * 4u], st.cc);
    put_u32(&pd_snap[TS1C_PDW_BC_LVL * 4u], st.bc_lvl);
    put_u32(&pd_snap[TS1C_PDW_REV * 4u], st.rev);
    put_u32(&pd_snap[TS1C_PDW_PDO_COUNT * 4u], st.pdo_count);
    for (unsigned i = 0; i < TS1C_PDW_PDOS; i++) {
        put_u32(&pd_snap[(TS1C_PDW_PDO + i) * 4u], st.pdo[i]);
    }
    put_u32(&pd_snap[TS1C_PDW_REQ_MV * 4u], st.req_mv);
    put_u32(&pd_snap[TS1C_PDW_REQ_MA * 4u], st.req_ma);
    put_u32(&pd_snap[TS1C_PDW_CONTRACT_MV * 4u], st.contract_mv);
    put_u32(&pd_snap[TS1C_PDW_CONTRACT_MA * 4u], st.contract_ma);
    put_u32(&pd_snap[TS1C_PDW_LONGEST_US * 4u], st.longest_us);
}

static uint8_t read_attr(uint16_t conn_handle, gattAttribute_t *attr, uint8_t *value, uint16_t *len,
                         uint16_t offset, uint16_t max_len, uint8_t method)
{
    const uint8_t *src = attr->pValue;
    uint16_t size;

    (void)conn_handle;
    (void)method;
    if (src == bulk_data) {
        if (offset == 0) {
            uint32_t uptime = bulk_data_fill();

            if (!bulk_read_logged) {
                bulk_read_logged = true;
                log_printf("ble: BulkData read, uptime %lu x0.1 s\n", uptime);
            }
        }
        size = sizeof(bulk_data);
    } else if (src == telemetry) {
        if (offset == 0) {
            telemetry_fill();
        }
        size = sizeof(telemetry);
    } else if (src == pd_snap) {
        if (offset == 0) {
            pd_fill();
        }
        size = sizeof(pd_snap);
    } else if (src == build) {
        size = build_len;
    } else if (src == device_id) {
        size = sizeof(device_id);
    } else if (src == set_temperature) {
        uint16_t c = heat_setpoint_c();

        set_temperature[0] = (uint8_t)c;
        set_temperature[1] = (uint8_t)(c >> 8);
        size = sizeof(set_temperature);
    } else if (src == sleep_temp) {
        put_u16(sleep_temp, heat_setting(TS1C_SET_SLEEP_C));
        size = sizeof(sleep_temp);
    } else if (src == sleep_time) {
        put_u16(sleep_time, sleep_s_to_step(heat_setting(TS1C_SET_SLEEP_S)));
        size = sizeof(sleep_time);
    } else if (src == shutdown_time) {
        put_u16(shutdown_time, heat_setting(TS1C_SET_OFF_S) / 60u);
        size = sizeof(shutdown_time);
    } else if (src == settings) {
        for (unsigned i = 0; i < TS1C_SET_COUNT; i++) {
            put_u16(&settings[i * 2u], heat_setting((enum ts1c_set)i));
        }
        size = sizeof(settings);
    } else if (src == dock) {
        put_u16(&dock[TS1C_DOCKW_IN * 2u], charge_docked() ? 1u : 0u);
        put_u16(&dock[TS1C_DOCKW_MV * 2u], charge_dock_word_mv());
        put_u16(&dock[TS1C_DOCKW_BUDGET_MA * 2u], charge_dock_word_budget_ma());
        size = sizeof(dock);
    } else if (src == save) {
        size = sizeof(save);
    } else {
        *len = 0;
        return ATT_ERR_ATTR_NOT_FOUND;
    }
    if (offset > size) {
        *len = 0;
        return ATT_ERR_INVALID_OFFSET;
    }
    *len = size - offset < max_len ? size - offset : max_len;
    tmos_memcpy(value, src + offset, *len);
    return SUCCESS;
}

/* Write request and write command alike: a u16 LE, or TS1C_SET_SIZE bytes for the settings, TS1C_DOCKW_SIZE for the dock, whole. */
static uint8_t write_attr(uint16_t conn_handle, gattAttribute_t *attr, uint8_t *value, uint16_t len,
                          uint16_t offset, uint8_t method)
{
    const uint8_t *dst = attr->pValue;
    uint16_t v;

    (void)conn_handle;
    (void)method;
    if (dst != set_temperature && dst != sleep_temp && dst != sleep_time && dst != shutdown_time && dst != settings
        && dst != dock && dst != save) {
        return ATT_ERR_ATTR_NOT_FOUND;
    }
    if (offset != 0) {
        return ATT_ERR_ATTR_NOT_LONG;
    }
    if (len != (dst == settings ? TS1C_SET_SIZE : dst == dock ? TS1C_DOCKW_SIZE : 2u)) {
        return ATT_ERR_INVALID_VALUE_SIZE;
    }
    v = get_u16(value);
    if (dst == set_temperature) {
        if (!heat_ble_setpoint(v)) {
            log_printf("ble: SetTemperature %u refused\n", (unsigned)v);
            return ATT_ERR_INVALID_VALUE;
        }
        log_printf("ble: SetTemperature %u\n", (unsigned)v);
    } else if (dst == sleep_temp) {
        if (v < SETPOINT_MIN_C || v > HEAT_REG_MAX_C) {
            log_printf("ble: SleepTemp %u refused\n", (unsigned)v);
            return ATT_ERR_INVALID_VALUE;
        }
        heat_setting_set(TS1C_SET_SLEEP_C, v);
        log_printf("ble: SleepTemp %u\n", (unsigned)v);
    } else if (dst == sleep_time) {
        if (v > SLEEP_STEP_MAX) {
            log_printf("ble: SleepTime %u refused\n", (unsigned)v);
            return ATT_ERR_INVALID_VALUE;
        }
        heat_setting_set(TS1C_SET_SLEEP_S, sleep_step_to_s(v));
        log_printf("ble: SleepTime %u, %us\n", (unsigned)v, (unsigned)sleep_step_to_s(v));
    } else if (dst == shutdown_time) {
        if (v > SHUTDOWN_MAX_MIN) {
            log_printf("ble: ShutdownTime %u refused\n", (unsigned)v);
            return ATT_ERR_INVALID_VALUE;
        }
        heat_setting_set(TS1C_SET_OFF_S, (uint16_t)(v * 60u));
        log_printf("ble: ShutdownTime %u min\n", (unsigned)v);
    } else if (dst == settings) {
        uint16_t pre = get_u16(&value[TS1C_SET_PREHEAT_C * 2u]);
        uint16_t sleep_c = get_u16(&value[TS1C_SET_SLEEP_C * 2u]);
        uint16_t boost = get_u16(&value[TS1C_SET_BOOST_C * 2u]);

        if (pre < SETPOINT_MIN_C || pre > HEAT_REG_MAX_C || sleep_c < SETPOINT_MIN_C || sleep_c > HEAT_REG_MAX_C
            || boost < SETPOINT_MIN_C || boost > HEAT_REG_MAX_C) {
            log_printf("ble: settings refused: preheat %u sleep %u boost %u\n", (unsigned)pre, (unsigned)sleep_c,
                       (unsigned)boost);
            return ATT_ERR_INVALID_VALUE;
        }
        for (unsigned i = 0; i < TS1C_SET_COUNT; i++) {
            heat_setting_set((enum ts1c_set)i, get_u16(&value[i * 2u]));
        }
        log_printf("ble: settings preheat %u sleep %u boost %u, sleep after %us, off after %us\n",
                   (unsigned)pre, (unsigned)sleep_c, (unsigned)boost, (unsigned)get_u16(&value[TS1C_SET_SLEEP_S * 2u]),
                   (unsigned)get_u16(&value[TS1C_SET_OFF_S * 2u]));
    } else if (dst == dock) {
        uint16_t mv = get_u16(&value[TS1C_DOCKW_MV * 2u]);
        uint16_t budget = get_u16(&value[TS1C_DOCKW_BUDGET_MA * 2u]);

        if (v > 1u) {
            log_printf("ble: dock %u refused\n", (unsigned)v);
            return ATT_ERR_INVALID_VALUE;
        }
        charge_dock_word_set(v != 0, mv, budget);
        log_printf("ble: dock %u %umV %umA\n", (unsigned)v, (unsigned)mv, (unsigned)budget);
    } else {
        log_printf("ble: save %u, nothing to store\n", (unsigned)v);
    }
    return SUCCESS;
}

static gattServiceCBs_t service_cbs = { read_attr, write_attr, NULL };

static void advertise(void)
{
    uint8_t enable = TRUE;

    GAPRole_SetParameter(GAPROLE_ADVERT_ENABLED, sizeof(enable), &enable);
}

static void state_changed(gapRole_States_t state, gapRoleEvent_t *event)
{
    switch (state) {
    case GAPROLE_ADVERTISING:
    case GAPROLE_WAITING:
        if (event->gap.opcode == GAP_LINK_TERMINATED_EVENT) {
            log_printf("ble: disconnected, reason 0x%02x\n", (unsigned)event->linkTerminate.reason);
            linked = false;
            charge_dock_word_clear();
            heat_ble_link_lost();
            advertise();
        }
        if (state == GAPROLE_ADVERTISING) {
            log_printf("ble: advertising as %s\n", name);
        }
        break;
    case GAPROLE_CONNECTED:
        if (event->gap.opcode == GAP_LINK_ESTABLISHED_EVENT) {
            const gapEstLinkReqEvent_t *link = &event->linkCmpl;

            bulk_read_logged = false;
            linked = true;
            log_printf("ble: connected to %02X:%02X:%02X:%02X:%02X:%02X, interval %u x1.25 ms\n",
                       link->devAddr[5], link->devAddr[4], link->devAddr[3], link->devAddr[2],
                       link->devAddr[1], link->devAddr[0], (unsigned)link->connInterval);
        }
        break;
    case GAPROLE_ERROR:
        log_printf("ble: GAP role error, opcode 0x%02x\n", (unsigned)event->gap.opcode);
        break;
    default:
        break;
    }
}

static void rssi_read(uint16_t conn_handle, int8_t rssi)
{
    (void)conn_handle;
    (void)rssi;
}

static void param_updated(uint16_t conn_handle, uint16_t interval, uint16_t latency, uint16_t timeout)
{
    (void)conn_handle;
    log_printf("ble: link parameters: interval %u x1.25 ms, latency %u, timeout %u x10 ms\n",
               (unsigned)interval, (unsigned)latency, (unsigned)timeout);
}

static gapRolesCBs_t role_cbs = { state_changed, rssi_read, param_updated };
static gapBondCBs_t bond_cbs = { NULL, NULL };

static tmosEvents iron_process_event(tmosTaskID task_id, tmosEvents events)
{
    (void)task_id;
    if (events & SYS_EVENT_MSG) {
        uint8_t *msg = tmos_msg_receive(iron_task);

        if (msg != NULL) {
            tmos_msg_deallocate(msg);
        }
        return events ^ SYS_EVENT_MSG;
    }
    if (events & START_DEVICE_EVT) {
        GAPRole_PeripheralStartDevice(iron_task, &bond_cbs, &role_cbs);
        return events ^ START_DEVICE_EVT;
    }
    return 0;
}

static void put_hex32(char *out, uint32_t value)
{
    for (int i = 7; i >= 0; i--) {
        out[i] = "0123456789ABCDEF"[value & 0xFu];
        value >>= 4;
    }
}

static uint16_t put_dec(uint8_t *out, uint32_t value)
{
    char digits[10];
    uint16_t n = 0;
    uint16_t len = 0;

    do {
        digits[n++] = (char)('0' + value % 10u);
        value /= 10u;
    } while (value != 0);
    while (n != 0) {
        out[len++] = (uint8_t)digits[--n];
    }
    return len;
}

void ble_role_init(void)
{
    const volatile uint8_t *rom_mac = (const volatile uint8_t *)ROM_MAC_ADDR;
    uint32_t name_id;
    uint8_t pairing = GAPBOND_PAIRING_MODE_NO_PAIRING;
    uint8_t bonding = FALSE;

    for (unsigned i = 0; i < B_ADDR_LEN; i++) {
        mac[i] = rom_mac[i];
        device_id[i] = mac[i];
    }
    /* The device id is the MAC: its high 32 bits are mac[4] and mac[5]. */
    name_id = (mac[0] | (uint32_t)mac[1] << 8 | (uint32_t)mac[2] << 16 | (uint32_t)mac[3] << 24)
            ^ (mac[4] | (uint32_t)mac[5] << 8);
    tmos_memcpy(name, NAME_PREFIX, sizeof(NAME_PREFIX) - 1u);
    put_hex32(&name[sizeof(NAME_PREFIX) - 1u], name_id);
    tmos_memcpy(&adv_data[5], name, NAME_LEN);
    tmos_memcpy(&scan_rsp_data[2], bulk_service_uuid, ATT_UUID_SIZE);
    /* Dotted numbers like IronOS's "v2.24": PineSAM compares the build with int() on each part. */
    tmos_memcpy(build, "v0.0.", 5);
    build_len = 5u + put_dec(&build[5], *(const volatile uint32_t *)APP_IMAGE_ID_ADDR);

    GAPRole_PeripheralInit();
    iron_task = TMOS_ProcessEventRegister(iron_process_event);

    advertise();
    GAPRole_SetParameter(GAPROLE_ADVERT_DATA, sizeof(adv_data), adv_data);
    GAPRole_SetParameter(GAPROLE_SCAN_RSP_DATA, sizeof(scan_rsp_data), scan_rsp_data);
    GAP_SetParamValue(TGAP_DISC_ADV_INT_MIN, ADV_INTERVAL);
    GAP_SetParamValue(TGAP_DISC_ADV_INT_MAX, ADV_INTERVAL);
    GGS_SetParameter(GGS_DEVICE_NAME_ATT, GAP_DEVICE_NAME_LEN, name);
    GAPBondMgr_SetParameter(GAPBOND_PERI_PAIRING_MODE, sizeof(pairing), &pairing);
    GAPBondMgr_SetParameter(GAPBOND_PERI_BONDING_ENABLED, sizeof(bonding), &bonding);

    GGS_AddService(GATT_ALL_SERVICES);
    GATTServApp_AddService(GATT_ALL_SERVICES);
    GATTServApp_RegisterService(bulk_attrs, sizeof(bulk_attrs) / sizeof(bulk_attrs[0]),
                                GATT_MAX_ENCRYPT_KEY_SIZE, &service_cbs);
    GATTServApp_RegisterService(settings_attrs, sizeof(settings_attrs) / sizeof(settings_attrs[0]),
                                GATT_MAX_ENCRYPT_KEY_SIZE, &service_cbs);

    log_printf("ble: iron %s, MAC %02X:%02X:%02X:%02X:%02X:%02X, build %s\n", name,
               mac[5], mac[4], mac[3], mac[2], mac[1], mac[0], (const char *)build);
    tmos_set_event(iron_task, START_DEVICE_EVT);
}

#endif
