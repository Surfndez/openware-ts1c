/*
 * The station as an IronOS central (role of Central/APP/central.c of the WCH SDK, reworked): it scans
 * for a device whose advertising carries the IronOS Bulk service UUID, connects, finds the Bulk
 * service, reads DeviceID and BulkData (a long read, by offset at the default MTU of 23) once per
 * link and logs them, then keeps the link. After a disconnect it scans again. No pairing.
 */

#if defined(BOARD_STATION)

#include <stdint.h>

#include "CH57xBLE_LIB.H"

#include "ble.h"
#include "ironos.h"
#include "../common/log.h"

#define SCAN_DURATION       2400u       /* 625 us units: 1.5 s per scan */
#define CONN_INTERVAL_MIN   20u         /* 1.25 ms units, as the WCH example */
#define CONN_INTERVAL_MAX   100u
#define CONN_TIMEOUT        100u        /* 10 ms units: 1 s */
#define LINK_TIMEOUT        3200u       /* 625 us units: give up connecting after 2 s */

#define START_DEVICE_EVT    0x0001u
#define LINK_TIMEOUT_EVT    0x0002u

enum step {
    STEP_IDLE,
    STEP_SERVICE,           /* finding the Bulk service */
    STEP_DEVICE_ID,         /* reading DeviceID by UUID */
    STEP_BULK_HANDLE,       /* reading BulkData by UUID, for its handle */
    STEP_BULK_DATA,         /* long read of BulkData */
};

static tmosTaskID station_task;
static bool found;                          /* the iron is known: connect when the scan ends */
static bool searching_logged;               /* "scanning" is logged once per search */
static uint8_t peer_addr[B_ADDR_LEN];
static uint8_t peer_addr_type;
static int8_t peer_rssi;
static uint16_t conn_handle = GAP_CONNHANDLE_INIT;
static enum step step;
static uint16_t service_start, service_end, bulk_handle;
static bool device_id_read;
static uint8_t bulk[IRONOS_BULK_SIZE];
static uint16_t bulk_len;
static uint8_t bulk_reads;                  /* read blob responses of the long read */

static const uint8_t bulk_service_uuid[ATT_UUID_SIZE] = IRONOS_BULK_UUID(IRONOS_BULK_SERVICE);
static const uint8_t bulk_data_uuid[ATT_UUID_SIZE] = IRONOS_BULK_UUID(IRONOS_BULK_DATA);
static const uint8_t device_id_uuid[ATT_UUID_SIZE] = IRONOS_BULK_UUID(IRONOS_BULK_DEVICE_ID);

static uint32_t get_u32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void scan(void)
{
    if (!searching_logged) {
        searching_logged = true;
        log_printf("ble: scanning for the IronOS Bulk service\n");
    }
    found = false;
    GAPRole_CentralStartDiscovery(DEVDISC_MODE_ALL, TRUE, FALSE);
}

/* Advertising or scan response data: does it list the Bulk service UUID? */
static bool adv_has_bulk_service(const gapDeviceInfoEvent_t *info)
{
    const uint8_t *p = info->pEvtData;
    const uint8_t *end = p + info->dataLen;
    bool has = false;

    while (p + 1 < end && p[0] != 0 && p + 1 + p[0] <= end) {
        uint8_t type = p[1];
        uint8_t len = p[0] - 1u;
        const uint8_t *data = p + 2;

        if (type == GAP_ADTYPE_128BIT_MORE || type == GAP_ADTYPE_128BIT_COMPLETE) {
            for (uint8_t i = 0; i + ATT_UUID_SIZE <= len; i += ATT_UUID_SIZE) {
                if (tmos_memcmp(&data[i], bulk_service_uuid, ATT_UUID_SIZE)) {
                    has = true;
                }
            }
        }
        p += 1 + p[0];
    }
    return has;
}

static void read_by_uuid(const uint8_t *uuid)
{
    attReadByTypeReq_t req;

    req.startHandle = service_start;
    req.endHandle = service_end;
    req.type.len = ATT_UUID_SIZE;
    tmos_memcpy(req.type.uuid, uuid, ATT_UUID_SIZE);
    if (GATT_ReadUsingCharUUID(conn_handle, &req, station_task) != SUCCESS) {
        log_printf("ble: read by UUID could not start\n");
        step = STEP_IDLE;
    }
}

static void log_bulk(void)
{
    uint32_t v[IRONOS_BULK_COUNT];

    for (unsigned i = 0; i < IRONOS_BULK_COUNT; i++) {
        v[i] = get_u32(&bulk[i * 4u]);
    }
    log_printf("ble: BulkData %u bytes in %u reads: tip %lu set %lu vin %lu handle %lu pwm %lu src %lu res %lu\n",
               (unsigned)bulk_len, (unsigned)bulk_reads, v[IRONOS_BULK_TIP_C], v[IRONOS_BULK_SETPOINT_C],
               v[IRONOS_BULK_INPUT_DV], v[IRONOS_BULK_HANDLE_DC], v[IRONOS_BULK_PWM], v[IRONOS_BULK_SOURCE],
               v[IRONOS_BULK_TIP_RES_DOHM]);
    log_printf("ble:   uptime %lu x0.1 s, move %lu max %lu uv %lu hall %lu mode %lu power %lu\n",
               v[IRONOS_BULK_UPTIME_DS], v[IRONOS_BULK_MOVEMENT_DS], v[IRONOS_BULK_MAX_C], v[IRONOS_BULK_TIP_UV],
               v[IRONOS_BULK_HALL], v[IRONOS_BULK_MODE], v[IRONOS_BULK_POWER_DW]);
}

/*
 * One step of the read sequence per response; every step ends in STEP_IDLE on an error. A read by UUID
 * delivers its data first and then one more ATT_READ_BY_TYPE_RSP without pairs that ends the procedure
 * (bleProcedureComplete); the next request goes out only after that.
 */
static void gatt_message(gattMsgEvent_t *msg)
{
    bool error = msg->method == ATT_ERROR_RSP;
    bool has_pairs = msg->method == ATT_READ_BY_TYPE_RSP && msg->msg.readByTypeRsp.numPairs > 0;
    bool read_by_type_done = error || (msg->method == ATT_READ_BY_TYPE_RSP
                                       && (msg->hdr.status != SUCCESS || msg->msg.readByTypeRsp.numPairs == 0));

    if (msg->connHandle != conn_handle) {
        return;
    }
    if (error && step != STEP_IDLE) {
        log_printf("ble: ATT error 0x%02x for request 0x%02x\n", (unsigned)msg->msg.errorRsp.errCode,
                   (unsigned)msg->msg.errorRsp.reqOpcode);
    }

    switch (step) {
    case STEP_SERVICE:
        if (msg->method == ATT_FIND_BY_TYPE_VALUE_RSP && msg->msg.findByTypeValueRsp.numInfo > 0) {
            service_start = ATT_ATTR_HANDLE(msg->msg.findByTypeValueRsp.pHandlesInfo, 0);
            service_end = ATT_GRP_END_HANDLE(msg->msg.findByTypeValueRsp.pHandlesInfo, 0);
        }
        if (error || (msg->method == ATT_FIND_BY_TYPE_VALUE_RSP && msg->hdr.status == bleProcedureComplete)) {
            if (service_start == 0) {
                log_printf("ble: no Bulk service\n");
                step = STEP_IDLE;
            } else {
                log_printf("ble: Bulk service, handles 0x%04x-0x%04x\n", service_start, service_end);
                step = STEP_DEVICE_ID;
                read_by_uuid(device_id_uuid);
            }
        }
        break;

    case STEP_DEVICE_ID:
        if (has_pairs && msg->msg.readByTypeRsp.len >= 2u + 8u) {
            const uint8_t *id = msg->msg.readByTypeRsp.pDataList + 2;

            log_printf("ble: DeviceID 0x%08lx%08lx\n", get_u32(id + 4), get_u32(id));
            device_id_read = true;
        }
        if (read_by_type_done) {
            if (!device_id_read) {
                log_printf("ble: no DeviceID\n");
                step = STEP_IDLE;
            } else {
                step = STEP_BULK_HANDLE;
                read_by_uuid(bulk_data_uuid);
            }
        }
        break;

    case STEP_BULK_HANDLE:
        if (has_pairs) {
            bulk_handle = BUILD_UINT16(msg->msg.readByTypeRsp.pDataList[0], msg->msg.readByTypeRsp.pDataList[1]);
        }
        if (read_by_type_done) {
            attReadBlobReq_t req;

            if (bulk_handle == 0) {
                log_printf("ble: no BulkData\n");
                step = STEP_IDLE;
                break;
            }
            bulk_len = 0;
            bulk_reads = 0;
            req.handle = bulk_handle;
            req.offset = 0;
            step = STEP_BULK_DATA;
            if (GATT_ReadLongCharValue(conn_handle, &req, station_task) != SUCCESS) {
                log_printf("ble: long read could not start\n");
                step = STEP_IDLE;
            }
        }
        break;

    case STEP_BULK_DATA:
        if (msg->method == ATT_READ_BLOB_RSP) {
            uint16_t n = msg->msg.readBlobRsp.len;

            if (n > sizeof(bulk) - bulk_len) {
                n = sizeof(bulk) - bulk_len;
            }
            tmos_memcpy(&bulk[bulk_len], msg->msg.readBlobRsp.pValue, n);
            bulk_len += n;
            if (msg->msg.readBlobRsp.len != 0) {
                bulk_reads++;
            }
        }
        if (error || (msg->method == ATT_READ_BLOB_RSP && msg->hdr.status != SUCCESS)) {
            if (bulk_len == sizeof(bulk)) {
                log_bulk();
            } else {
                log_printf("ble: BulkData short: %u bytes\n", (unsigned)bulk_len);
            }
            step = STEP_IDLE;
        }
        break;

    default:
        break;
    }
}

static void central_event(gapRoleEvent_t *event)
{
    switch (event->gap.opcode) {
    case GAP_DEVICE_INIT_DONE_EVENT:
        scan();
        break;

    case GAP_DEVICE_INFO_EVENT:
        if (!found && adv_has_bulk_service(&event->deviceInfo)) {
            found = true;
            tmos_memcpy(peer_addr, event->deviceInfo.addr, B_ADDR_LEN);
            peer_addr_type = event->deviceInfo.addrType;
            peer_rssi = event->deviceInfo.rssi;
            GAPRole_CentralCancelDiscovery();
        }
        break;

    case GAP_DEVICE_DISCOVERY_EVENT:
        if (!found) {
            scan();
            break;
        }
        log_printf("ble: found %02X:%02X:%02X:%02X:%02X:%02X, RSSI %ld dBm, connecting\n",
                   peer_addr[5], peer_addr[4], peer_addr[3], peer_addr[2], peer_addr[1], peer_addr[0],
                   (int32_t)peer_rssi);
        GAPRole_CentralEstablishLink(FALSE, FALSE, peer_addr_type, peer_addr);
        tmos_start_task(station_task, LINK_TIMEOUT_EVT, LINK_TIMEOUT);
        break;

    case GAP_LINK_ESTABLISHED_EVENT:
        tmos_stop_task(station_task, LINK_TIMEOUT_EVT);
        if (event->gap.hdr.status != SUCCESS) {
            log_printf("ble: connect failed, status 0x%02x\n", (unsigned)event->gap.hdr.status);
            scan();
            break;
        }
        conn_handle = event->linkCmpl.connectionHandle;
        searching_logged = false;
        log_printf("ble: connected, handle %u, interval %u x1.25 ms\n", (unsigned)conn_handle,
                   (unsigned)event->linkCmpl.connInterval);
        service_start = service_end = bulk_handle = 0;
        device_id_read = false;
        step = STEP_SERVICE;
        if (GATT_DiscPrimaryServiceByUUID(conn_handle, (uint8_t *)bulk_service_uuid, ATT_UUID_SIZE,
                                          station_task) != SUCCESS) {
            log_printf("ble: service discovery could not start\n");
            step = STEP_IDLE;
        }
        break;

    case GAP_LINK_TERMINATED_EVENT:
        log_printf("ble: disconnected, reason 0x%02x\n", (unsigned)event->linkTerminate.reason);
        conn_handle = GAP_CONNHANDLE_INIT;
        step = STEP_IDLE;
        scan();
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

static void data_length_changed(uint16_t handle, uint16_t max_tx, uint16_t max_rx)
{
    (void)handle;
    (void)max_tx;
    (void)max_rx;
}

static gapCentralRoleCB_t role_cbs = { rssi_read, central_event, data_length_changed };
static gapBondCBs_t bond_cbs = { NULL, NULL };

static tmosEvents station_process_event(tmosTaskID task_id, tmosEvents events)
{
    (void)task_id;
    if (events & SYS_EVENT_MSG) {
        uint8_t *msg = tmos_msg_receive(station_task);

        if (msg != NULL) {
            if (((tmos_event_hdr_t *)msg)->event == GATT_MSG_EVENT) {
                gattMsgEvent_t *gatt = (gattMsgEvent_t *)msg;

                gatt_message(gatt);
                GATT_bm_free(&gatt->msg, gatt->method);
            }
            tmos_msg_deallocate(msg);
        }
        return events ^ SYS_EVENT_MSG;
    }
    if (events & START_DEVICE_EVT) {
        GAPRole_CentralStartDevice(station_task, &bond_cbs, &role_cbs);
        return events ^ START_DEVICE_EVT;
    }
    if (events & LINK_TIMEOUT_EVT) {
        log_printf("ble: connect timed out\n");
        GAPRole_TerminateLink(INVALID_CONNHANDLE);  /* cancels the attempt, as the WCH example does */
        return events ^ LINK_TIMEOUT_EVT;
    }
    return 0;
}

void ble_role_init(void)
{
    uint8_t pairing = GAPBOND_PAIRING_MODE_NO_PAIRING;
    uint8_t bonding = FALSE;

    GAPRole_CentralInit();
    station_task = TMOS_ProcessEventRegister(station_process_event);

    GAP_SetParamValue(TGAP_DISC_SCAN, SCAN_DURATION);
    GAP_SetParamValue(TGAP_CONN_EST_INT_MIN, CONN_INTERVAL_MIN);
    GAP_SetParamValue(TGAP_CONN_EST_INT_MAX, CONN_INTERVAL_MAX);
    GAP_SetParamValue(TGAP_CONN_EST_SUPERV_TIMEOUT, CONN_TIMEOUT);
    GAPBondMgr_SetParameter(GAPBOND_CENT_PAIRING_MODE, sizeof(pairing), &pairing);
    GAPBondMgr_SetParameter(GAPBOND_CENT_BONDING_ENABLED, sizeof(bonding), &bonding);
    GATT_InitClient();

    tmos_set_event(station_task, START_DEVICE_EVT);
}

#endif
