/*
 * The iron as an IronOS peripheral (role of Peripheral/APP/peripheral.c and Profile/gattprofile.c of
 * the WCH SDK, reworked): it advertises as Pinecil-XXXXXXXX with the Bulk service UUID in the scan
 * response, as IronOS does, and serves
 *   - Bulk: BulkData (56 bytes, long reads by offset; the measured values of sense.c and the reg setpoint of
 *     heat.c), Build, DeviceID;
 *   - Settings: SetTemperature (written: a setpoint for heat.c, 0 stops the heat, 1..400 deg C holds the tip
 *     there, anything else is refused, and a lost link stops the heat whose last command came from here;
 *     read: the reg setpoint heat.c holds now, 0 unless reg is on or pending) and save (accepted, nothing is
 *     stored).
 * No pairing. One link at a time; advertising restarts after a disconnect.
 */

#if defined(BOARD_IRON)

#include <stdint.h>

#include "CH57xBLE_LIB.H"

#include "ble.h"
#include "heat.h"
#include "ironos.h"
#include "sense.h"
#include "../common/log.h"
#include "../common/ts1c.h"

#define ROM_MAC_ADDR        0x40608u    /* the chip's MAC, 6 bytes little-endian; BLE_LibInit takes it from here */
#define ADV_INTERVAL        80u         /* 625 us units: 50 ms, as the WCH example */
#define NAME_PREFIX         "Pinecil-"  /* IronOS: Pinecil-%08X of the low and high 32 bits of the device id, XORed */
#define NAME_LEN            (sizeof(NAME_PREFIX) - 1u + 8u)

#define START_DEVICE_EVT    0x0001u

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
static const uint8_t settings_service_uuid[ATT_UUID_SIZE] = IRONOS_SETTINGS_UUID(IRONOS_SETTINGS_SERVICE);
static const uint8_t set_temperature_uuid[ATT_UUID_SIZE] = IRONOS_SETTINGS_UUID(IRONOS_SET_TEMPERATURE);
static const uint8_t save_uuid[ATT_UUID_SIZE] = IRONOS_SETTINGS_UUID(IRONOS_SETTINGS_SAVE);

static const gattAttrType_t bulk_service = { ATT_UUID_SIZE, bulk_service_uuid };
static const gattAttrType_t settings_service = { ATT_UUID_SIZE, settings_service_uuid };

static uint8_t props_read = GATT_PROP_READ;
static uint8_t props_setting = GATT_PROP_READ | GATT_PROP_WRITE | GATT_PROP_WRITE_NO_RSP;

/* Values. BulkData is refreshed by a read at offset 0, so a long read sees one snapshot. */
static uint8_t bulk_data[IRONOS_BULK_SIZE];
static uint8_t build[16];                   /* "v0.0." and the image id in decimal, at most 15 bytes and a NUL */
static uint16_t build_len;
static uint8_t device_id[8];                /* the MAC as u64 LE, as IronOS */
static uint8_t set_temperature[2];          /* u16 LE, filled from heat_setpoint_c() on every read */
static uint8_t save[2];                     /* reads as 0 */

static gattAttribute_t bulk_attrs[] = {
    { { ATT_BT_UUID_SIZE, primaryServiceUUID }, GATT_PERMIT_READ, 0, (uint8_t *)&bulk_service },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_read },
    { { ATT_UUID_SIZE, bulk_data_uuid }, GATT_PERMIT_READ, 0, bulk_data },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_read },
    { { ATT_UUID_SIZE, build_uuid }, GATT_PERMIT_READ, 0, build },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_read },
    { { ATT_UUID_SIZE, device_id_uuid }, GATT_PERMIT_READ, 0, device_id },
};

static gattAttribute_t settings_attrs[] = {
    { { ATT_BT_UUID_SIZE, primaryServiceUUID }, GATT_PERMIT_READ, 0, (uint8_t *)&settings_service },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_setting },
    { { ATT_UUID_SIZE, set_temperature_uuid }, GATT_PERMIT_READ | GATT_PERMIT_WRITE, 0, set_temperature },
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

static uint32_t positive(int32_t value)
{
    return value > 0 ? (uint32_t)value : 0u;
}

/*
 * What the application knows so far, in the units of IronOS (ble_handlers.cpp): the uptime (returned),
 * the values of sense.c and the reg setpoint of heat.c; operating mode 0 and every other word 0. Word 10
 * carries the amplifier output at PA15, not the thermocouple-referred uV of IronOS: the amplifier's gain is not known. The
 * last movement is in main loop ticks, the uptime in TMOS's: the main loop does not count while
 * ble_init() waits for the crystal (COUNTFLAG keeps one wrap), so the two start within about one tick.
 */
static uint32_t bulk_data_fill(void)
{
    uint32_t uptime = TMOS_GetSystemClock() / 160u;         /* 625 us ticks to 0.1 s */
    const struct sense *s = sense_values();

    tmos_memset(bulk_data, 0, sizeof(bulk_data));
    put_u32(&bulk_data[IRONOS_BULK_TIP_C * 4u], positive(s->tip_dc) / 10u);
    put_u32(&bulk_data[IRONOS_BULK_SETPOINT_C * 4u], heat_setpoint_c());
    put_u32(&bulk_data[IRONOS_BULK_INPUT_DV * 4u], positive(s->vin_mv + 50) / 100u);
    put_u32(&bulk_data[IRONOS_BULK_HANDLE_DC * 4u], positive(s->handle_dc));
    put_u32(&bulk_data[IRONOS_BULK_UPTIME_DS * 4u], uptime);
    put_u32(&bulk_data[IRONOS_BULK_MOVEMENT_DS * 4u], s->move_ds);
    put_u32(&bulk_data[IRONOS_BULK_TIP_UV * 4u], positive(s->tip_uv));
    return uptime;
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
    } else if (src == build) {
        size = build_len;
    } else if (src == device_id) {
        size = sizeof(device_id);
    } else if (src == set_temperature) {
        uint16_t c = heat_setpoint_c();

        set_temperature[0] = (uint8_t)c;
        set_temperature[1] = (uint8_t)(c >> 8);
        size = sizeof(set_temperature);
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

/* Write request and write command alike: a u16 LE, whole. */
static uint8_t write_attr(uint16_t conn_handle, gattAttribute_t *attr, uint8_t *value, uint16_t len,
                          uint16_t offset, uint8_t method)
{
    (void)conn_handle;
    (void)method;
    if (attr->pValue != set_temperature && attr->pValue != save) {
        return ATT_ERR_ATTR_NOT_FOUND;
    }
    if (offset != 0) {
        return ATT_ERR_ATTR_NOT_LONG;
    }
    if (len != 2) {
        return ATT_ERR_INVALID_VALUE_SIZE;
    }
    if (attr->pValue == set_temperature) {
        uint16_t c = (uint16_t)(value[0] | value[1] << 8);

        if (!heat_ble_setpoint(c)) {
            log_printf("ble: SetTemperature %u refused\n", (unsigned)c);
            return ATT_ERR_INVALID_VALUE;
        }
        log_printf("ble: SetTemperature %u\n", (unsigned)c);
    } else {
        log_printf("ble: save %u, nothing to store\n", (unsigned)(value[0] | value[1] << 8));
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
