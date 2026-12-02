/*
 * The iron as a peripheral (role of Peripheral/APP/peripheral.c and Profile/gattprofile.c of the WCH SDK, reworked):
 * it advertises as TS1C-XXXXXXXX with the Nordic UART Service (NUS, protocol.h) UUID in the scan response and serves
 * that service alone:
 *   - RX, written with or without response: the bytes of command lines, run by fw/common/scpi.c against the iron's
 *     table (cmd_iron.c) as each line's LF comes (a line over SCPI_LINE_MAX is dropped with an error);
 *   - TX, notified once the client has turned its notifications on: the reply lines, in pieces of the ATT MTU less 3.
 *     A piece that finds no buffer goes TX_RETRY later from this task, the rest after it; with the notifications off
 *     the replies are dropped.
 * The parser's line, its replies not sent and its error queue start over with every link. No pairing. One link at a
 * time; advertising restarts after a disconnect.
 */

#if defined(BOARD_IRON)

#include <stdint.h>

#include "CH57xBLE_LIB.H"

#include "ble.h"
#include "charge.h"
#include "cmd_iron.h"
#include "heat.h"
#include "protocol.h"
#include "version.h"
#include "../common/cmd_sys.h"
#include "../common/log.h"
#include "../common/scpi.h"
#include "../common/ts1c.h"

#define ADV_INTERVAL        80u         /* 625 us units: 50 ms, as the WCH example */
/* TS1C-%08X of the low and high 32 bits of the MAC as a 64-bit number, XORed, as IronOS's Pinecil- */
#define NAME_LEN            (sizeof(TS1C_NAME_PREFIX) - 1u + 8u)
#define TX_SIZE             CMD_REPLY_SIZE  /* replies not yet notified: :MEAS? and :PD? together take about 700 bytes */
#define TX_RETRY            16u         /* 625 us units: 10 ms, the next try of a notification that found no buffer */

#define START_DEVICE_EVT    0x0001u
#define TX_EVT              0x0002u

static tmosTaskID iron_task;
static uint8_t mac[B_ADDR_LEN];
static char name[GAP_DEVICE_NAME_LEN + 1];  /* zero-padded, as GGS_SetParameter wants GAP_DEVICE_NAME_LEN bytes */
static bool linked;                         /* a central is connected */
static uint16_t conn_handle = GAP_CONNHANDLE_INIT;
static char tx_buf[TX_SIZE];
static uint16_t tx_sent;                    /* bytes of scpi.out notified */

static void scpi_error_log(int16_t code, const char *text, const char *head, unsigned head_len)
{
    log_printf("ble: error %d \"%s\" at \"", code, text);
    log_write(head, head_len);
    log_write("\"\n", 2);
}

static struct scpi scpi;                    /* set up by ble_role_init(): no initial values in flash */

bool ble_iron_linked(void)
{
    return linked;
}

/* Advertising: flags, complete name. Scan response: the NUS UUID. */
static uint8_t adv_data[3 + 2 + NAME_LEN] = {
    2, GAP_ADTYPE_FLAGS, GAP_ADTYPE_FLAGS_GENERAL | GAP_ADTYPE_FLAGS_BREDR_NOT_SUPPORTED,
    1 + NAME_LEN, GAP_ADTYPE_LOCAL_NAME_COMPLETE,
};
static uint8_t scan_rsp_data[2 + ATT_UUID_SIZE] = {
    1 + ATT_UUID_SIZE, GAP_ADTYPE_128BIT_MORE,
};

static const uint8_t nus_service_uuid[ATT_UUID_SIZE] = NUS_UUID(NUS_SERVICE);
static const uint8_t nus_rx_uuid[ATT_UUID_SIZE] = NUS_UUID(NUS_RX);
static const uint8_t nus_tx_uuid[ATT_UUID_SIZE] = NUS_UUID(NUS_TX);

static const gattAttrType_t nus_service = { ATT_UUID_SIZE, nus_service_uuid };

static uint8_t props_rx = GATT_PROP_WRITE | GATT_PROP_WRITE_NO_RSP;
static uint8_t props_tx = GATT_PROP_NOTIFY;
static uint8_t rx_value[1];                 /* never stored: the writes go to the parser */
static uint8_t tx_value[1];                 /* never read: the replies go out as notifications */
/* TX's Client Characteristic Configuration, one per link the library may hold (GATTServApp_*CharCfg()). */
static gattCharCfg_t tx_cfg[GATT_MAX_NUM_CONN];

#define TX_VALUE_ATTR       4u              /* nus_attrs[] index of TX's value: its handle is the notifications' */

static gattAttribute_t nus_attrs[] = {
    { { ATT_BT_UUID_SIZE, primaryServiceUUID }, GATT_PERMIT_READ, 0, (uint8_t *)&nus_service },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_rx },
    { { ATT_UUID_SIZE, nus_rx_uuid }, GATT_PERMIT_WRITE, 0, rx_value },
    { { ATT_BT_UUID_SIZE, characterUUID }, GATT_PERMIT_READ, 0, &props_tx },
    { { ATT_UUID_SIZE, nus_tx_uuid }, 0, 0, tx_value },
    { { ATT_BT_UUID_SIZE, clientCharCfgUUID }, GATT_PERMIT_READ | GATT_PERMIT_WRITE, 0, (uint8_t *)tx_cfg },
};

/* Nothing of the service is read through here: the server application reads the CCCD itself. */
static uint8_t read_attr(uint16_t conn, gattAttribute_t *attr, uint8_t *value, uint16_t *len, uint16_t offset,
                         uint16_t max_len, uint8_t method)
{
    (void)conn;
    (void)attr;
    (void)value;
    (void)offset;
    (void)max_len;
    (void)method;
    *len = 0;
    return ATT_ERR_ATTR_NOT_FOUND;
}

/* Write request and write command alike: RX's bytes to the parser, the CCCD to the server application. */
static uint8_t write_attr(uint16_t conn, gattAttribute_t *attr, uint8_t *value, uint16_t len, uint16_t offset,
                          uint8_t method)
{
    (void)method;
    if (attr->pValue == (uint8_t *)tx_cfg) {
        uint8_t status = GATTServApp_ProcessCCCWriteReq(conn, attr, value, len, offset, GATT_CLIENT_CFG_NOTIFY);

        if (status == SUCCESS) {
            log_printf("ble: notifications %s\n",
                       (GATTServApp_ReadCharCfg(conn, tx_cfg) & GATT_CLIENT_CFG_NOTIFY) != 0 ? "on" : "off");
        }
        return status;
    }
    if (attr->pValue != rx_value) {
        return ATT_ERR_ATTR_NOT_FOUND;
    }
    if (offset != 0) {
        return ATT_ERR_ATTR_NOT_LONG;
    }
    scpi_input(&scpi, value, len);
    if (scpi.out.len != tx_sent) {
        tmos_set_event(iron_task, TX_EVT);
    }
    return SUCCESS;
}

static gattServiceCBs_t service_cbs = { read_attr, write_attr, NULL };

/* The replies not yet notified, as many pieces as find a buffer; the rest TX_RETRY later. */
static void tx_send(void)
{
    struct scpi_out *o = &scpi.out;

    while (tx_sent < o->len) {
        attHandleValueNoti_t noti;
        uint16_t max = ATT_GetMTU(conn_handle) - 3u;
        uint16_t n = o->len - tx_sent < max ? o->len - tx_sent : max;
        bStatus_t status;

        if (!linked || !(GATTServApp_ReadCharCfg(conn_handle, tx_cfg) & GATT_CLIENT_CFG_NOTIFY)) {
            break;                          /* nobody listens: dropped */
        }
        noti.handle = nus_attrs[TX_VALUE_ATTR].handle;
        noti.len = n;
        noti.pValue = GATT_bm_alloc(conn_handle, ATT_HANDLE_VALUE_NOTI, n, NULL, 0);
        if (noti.pValue == NULL) {
            tmos_start_task(iron_task, TX_EVT, TX_RETRY);
            return;
        }
        tmos_memcpy(noti.pValue, &o->buf[tx_sent], n);
        status = GATT_Notification(conn_handle, &noti, FALSE);
        if (status != SUCCESS) {
            GATT_bm_free((gattMsg_t *)&noti, ATT_HANDLE_VALUE_NOTI);
            if (status == MSG_BUFFER_NOT_AVAIL || status == bleMemAllocError) {
                tmos_start_task(iron_task, TX_EVT, TX_RETRY);
                return;
            }
            log_printf("ble: notification error 0x%02x, %u bytes of replies dropped\n", (unsigned)status,
                       (unsigned)(o->len - tx_sent));
            break;
        }
        tx_sent += n;
    }
    tx_sent = 0;
    o->len = 0;
}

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
            conn_handle = GAP_CONNHANDLE_INIT;
            GATTServApp_InitCharCfg(INVALID_CONNHANDLE, tx_cfg);
            tmos_stop_task(iron_task, TX_EVT);
            tx_sent = 0;
            scpi_reset(&scpi);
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

            conn_handle = link->connectionHandle;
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

static void rssi_read(uint16_t handle, int8_t rssi)
{
    (void)handle;
    (void)rssi;
}

static void param_updated(uint16_t handle, uint16_t interval, uint16_t latency, uint16_t timeout)
{
    (void)handle;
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
    if (events & TX_EVT) {
        tx_send();
        return events ^ TX_EVT;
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

void ble_role_init(void)
{
    const volatile uint8_t *rom_mac = (const volatile uint8_t *)ROM_MAC_ADDR;
    uint32_t name_id;
    uint8_t pairing = GAPBOND_PAIRING_MODE_NO_PAIRING;
    uint8_t bonding = FALSE;

    for (unsigned i = 0; i < B_ADDR_LEN; i++) {
        mac[i] = rom_mac[i];
    }
    /* The MAC as a 64-bit number: its high 32 bits are mac[4] and mac[5]. */
    name_id = (mac[0] | (uint32_t)mac[1] << 8 | (uint32_t)mac[2] << 16 | (uint32_t)mac[3] << 24)
            ^ (mac[4] | (uint32_t)mac[5] << 8);
    tmos_memcpy(name, TS1C_NAME_PREFIX, sizeof(TS1C_NAME_PREFIX) - 1u);
    put_hex32(&name[sizeof(TS1C_NAME_PREFIX) - 1u], name_id);
    tmos_memcpy(&adv_data[5], name, NAME_LEN);
    tmos_memcpy(&scan_rsp_data[2], nus_service_uuid, ATT_UUID_SIZE);
    scpi.cmds = cmd_iron;
    scpi.ncmds = cmd_iron_count;
    scpi.out.buf = tx_buf;
    scpi.out.size = sizeof(tx_buf);
    scpi.name = cmd_iron_ble_name;
    scpi.on_error = scpi_error_log;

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
    GATTServApp_InitCharCfg(INVALID_CONNHANDLE, tx_cfg);
    GATTServApp_RegisterService(nus_attrs, sizeof(nus_attrs) / sizeof(nus_attrs[0]), GATT_MAX_ENCRYPT_KEY_SIZE,
                                &service_cbs);

    log_printf("ble: iron %s, MAC %02X:%02X:%02X:%02X:%02X:%02X, %s\n", name,
               mac[5], mac[4], mac[3], mac[2], mac[1], mac[0], version_string());
    tmos_set_event(iron_task, START_DEVICE_EVT);
}

#endif
