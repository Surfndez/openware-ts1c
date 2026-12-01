/*
 * The station as an IronOS central (role of Central/APP/central.c of the WCH SDK, reworked): it scans
 * for a device whose advertising carries the IronOS Bulk service UUID, connects, asks for the ATT MTU of BLE_ATT_MTU
 * (the telemetry then comes in one response, not six of the default MTU of 23), finds the Bulk service, reads DeviceID by UUID, finds the SetTemperature, TS1C settings and TS1C dock characteristics, then reads BulkData and
 * the TS1C telemetry characteristic and the iron's PD snapshot, each a long read by offset, once per link, and logs the
 * first two; then it keeps the link and reads the telemetry again, 0.25 s after each read ends, without a log line, for
 * the user interface (ble_station.h), and the PD snapshot after a telemetry read when a second has passed since its last
 * read began. SetTemperature and the settings (settings_station.h) are written on the user interface's
 * request, between the reads, and the settings at every link. The dock sensor (dock_station_iron_in()), the USB PD
 * contract (pd.c: its voltage and the dock's budget) and the station's sleep are written to the iron's dock characteristic before the settings
 * at every link and, on the user interface's and pd_poll()'s request, at every change.
 * Which iron it connects to is decided by pair_station.c: the paired one, or, while an iron in the dock is looked for, any
 * one not turned down; the iron that is not the paired one gets no writes and is disconnected on pair_station.c's request
 * (ble_station_disconnect()).
 * After a disconnect it scans again.
 */

#if defined(BOARD_STATION)

#include <stdint.h>

#include "CH57xBLE_LIB.H"

#include "ble.h"
#include "ble_station.h"
#include "dock_station.h"
#include "ironos.h"
#include "pair_station.h"
#include "pd.h"
#include "settings_station.h"
#include "ui_station.h"
#include "../common/log.h"

#define SCAN_DURATION       2400u       /* 625 us units: 1.5 s per scan */
#define CONN_INTERVAL_MIN   20u         /* 1.25 ms units, as the WCH example */
#define CONN_INTERVAL_MAX   100u
#define CONN_TIMEOUT        100u        /* 10 ms units: 1 s */
#define LINK_TIMEOUT        3200u       /* 625 us units: give up connecting after 2 s */
#define TEL_PERIOD          400u        /* 625 us units: the telemetry is read again 0.25 s after a read ends */
#define IRON_OFF_S          2400u       /* the iron's off timer out of the dock, s: 40 min from the start, the lift or a press of its button, not a setting */
#define PD_PERIOD           1600u       /* 625 us units: the PD snapshot is read again after a telemetry read, 1 s after its last read began */

#define START_DEVICE_EVT    0x0001u
#define LINK_TIMEOUT_EVT    0x0002u
#define TEL_READ_EVT        0x0004u
#define WRITE_EVT           0x0008u

enum step {
    STEP_IDLE,
    STEP_MTU,               /* exchanging the ATT MTU */
    STEP_SERVICE,           /* finding the Bulk service */
    STEP_DEVICE_ID,         /* reading DeviceID by UUID */
    STEP_SET_HANDLE,        /* finding the SetTemperature characteristic by UUID */
    STEP_SETTINGS_HANDLE,   /* finding the TS1C settings characteristic by UUID */
    STEP_WRITE,             /* writing SetTemperature */
    STEP_WRITE_SETTINGS,    /* writing the TS1C settings */
    STEP_DOCK_HANDLE,       /* finding the TS1C dock characteristic by UUID */
    STEP_WRITE_DOCK,        /* writing the dock sensor */
    STEP_READ_HANDLE,       /* reading the current long_reads[] characteristic by UUID, for its handle */
    STEP_READ_DATA,         /* long read of it */
};

static tmosTaskID station_task;
static bool found;                          /* the iron is known: connect when the scan ends */
static bool searching_logged;               /* "scanning" is logged once per search */
static uint8_t peer_addr[B_ADDR_LEN];
static bool terminating;                    /* ble_station_disconnect() has ended this link; cleared when it is over */
static uint8_t peer_addr_type;
static int8_t peer_rssi;
static uint16_t conn_handle = GAP_CONNHANDLE_INIT;
static enum step step;
static uint16_t service_start, service_end;
static bool device_id_read;
static uint8_t bulk[IRONOS_BULK_SIZE];
static uint8_t tel[TS1C_TEL_SIZE];
static uint8_t pd[TS1C_PDW_SIZE];
static struct station_link link_state;
static unsigned read_index;                 /* the long_reads[] entry being read */
static uint16_t read_handle;                /* its handle, 0 = not found */
static uint16_t tel_handle;                 /* the telemetry's, found by the first pass of the link, 0 = not yet */
static uint16_t pd_handle;                  /* the PD snapshot's, likewise; 0 = not yet or none */
static uint32_t pd_read_at;                 /* TMOS_GetSystemClock() when the last long read of the snapshot began */
static bool first_pass;                     /* the long_reads[] of the link are being read in order, each by UUID first */
static uint16_t set_handle;                 /* SetTemperature's, found by the first pass of the link, 0 = none */
static uint16_t settings_handle;            /* the TS1C settings characteristic's, likewise */
static uint16_t dock_handle;                /* the TS1C dock characteristic's, likewise */
static bool dock_pending;                   /* the dock sensor waits for the GATT procedures to be idle; it is read when the write starts */
static uint8_t dock_written;                /* the one being written */
static bool settings_pending;               /* the settings wait for the GATT procedures to be idle; they are read when the write starts */
static bool write_pending;                  /* a SetTemperature value waits for the GATT procedures to be idle */
static uint16_t write_value;                /* the value waiting */
static uint16_t written_value;              /* the one being written */
static bool write_done;                     /* a write has ended; the next telemetry stored shows its result */
static uint16_t read_len;                   /* bytes of it received */
static uint8_t read_count;                  /* read blob responses of the long read */

static const uint8_t bulk_service_uuid[ATT_UUID_SIZE] = IRONOS_BULK_UUID(IRONOS_BULK_SERVICE);
static const uint8_t bulk_data_uuid[ATT_UUID_SIZE] = IRONOS_BULK_UUID(IRONOS_BULK_DATA);
static const uint8_t device_id_uuid[ATT_UUID_SIZE] = IRONOS_BULK_UUID(IRONOS_BULK_DEVICE_ID);
static const uint8_t telemetry_uuid[ATT_UUID_SIZE] = IRONOS_BULK_UUID(IRONOS_BULK_TELEMETRY);
static const uint8_t pd_uuid[ATT_UUID_SIZE] = IRONOS_BULK_UUID(IRONOS_BULK_PD);
static const uint8_t set_temperature_uuid[ATT_UUID_SIZE] = IRONOS_SETTINGS_UUID(IRONOS_SET_TEMPERATURE);
static const uint8_t settings_uuid[ATT_UUID_SIZE] = IRONOS_BULK_UUID(IRONOS_BULK_SETTINGS);
static const uint8_t dock_uuid[ATT_UUID_SIZE] = IRONOS_BULK_UUID(IRONOS_BULK_DOCK);

static uint32_t get_u32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* The GATT procedures are over, or could not go on: a waiting write goes out at once, the telemetry is read again soon. */
static void gatt_idle(void)
{
    step = STEP_IDLE;
    first_pass = false;
    if (link_state.connected) {
        tmos_start_task(station_task, TEL_READ_EVT, TEL_PERIOD);
        if (write_pending || settings_pending || dock_pending) {
            tmos_set_event(station_task, WRITE_EVT);
        }
    }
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

/* The first step of the reads of a link: the Bulk service. */
static void discover_service(void)
{
    service_start = service_end = 0;
    device_id_read = false;
    step = STEP_SERVICE;
    if (GATT_DiscPrimaryServiceByUUID(conn_handle, (uint8_t *)bulk_service_uuid, ATT_UUID_SIZE, station_task) != SUCCESS) {
        log_printf("ble: service discovery could not start\n");
        step = STEP_IDLE;
    }
}

/* Reads the characteristic of the UUID found between the handles start and end. */
static void read_by_uuid(const uint8_t *uuid, uint16_t start, uint16_t end)
{
    attReadByTypeReq_t req;

    req.startHandle = start;
    req.endHandle = end;
    req.type.len = ATT_UUID_SIZE;
    tmos_memcpy(req.type.uuid, uuid, ATT_UUID_SIZE);
    if (GATT_ReadUsingCharUUID(conn_handle, &req, station_task) != SUCCESS) {
        log_printf("ble: read by UUID could not start\n");
        gatt_idle();
    }
}

static void log_bulk(uint16_t len, uint8_t reads)
{
    uint32_t v[IRONOS_BULK_COUNT];

    for (unsigned i = 0; i < IRONOS_BULK_COUNT; i++) {
        v[i] = get_u32(&bulk[i * 4u]);
    }
    log_printf("ble: BulkData %u bytes in %u reads: tip %lu set %lu vin %lu handle %lu pwm %lu src %lu res %lu\n",
               (unsigned)len, (unsigned)reads, v[IRONOS_BULK_TIP_C], v[IRONOS_BULK_SETPOINT_C],
               v[IRONOS_BULK_INPUT_DV], v[IRONOS_BULK_HANDLE_DC], v[IRONOS_BULK_PWM], v[IRONOS_BULK_SOURCE],
               v[IRONOS_BULK_TIP_RES_DOHM]);
    log_printf("ble:   uptime %lu x0.1 s, move %lu max %lu uv %lu hall %lu mode %lu power %lu\n",
               v[IRONOS_BULK_UPTIME_DS], v[IRONOS_BULK_MOVEMENT_DS], v[IRONOS_BULK_MAX_C], v[IRONOS_BULK_TIP_UV],
               v[IRONOS_BULK_HALL], v[IRONOS_BULK_MODE], v[IRONOS_BULK_POWER_DW]);
}

static void log_tel(uint16_t len, uint8_t reads)
{
    int32_t v[TS1C_TEL_COUNT];

    for (unsigned i = 0; i < TS1C_TEL_COUNT; i++) {
        v[i] = (int32_t)get_u32(&tel[i * 4u]);
    }
    log_printf("ble: telemetry %u bytes in %u reads: uptime %ld x0.1 s, vin %ld dock %ld vbus %ld vbat %ld mV, ibus %ld ibat %ld mA"
               " sc_ok %ld\n", (unsigned)len, (unsigned)reads, v[TS1C_TEL_UPTIME_DS], v[TS1C_TEL_VIN_MV], v[TS1C_TEL_DOCK_MV],
               v[TS1C_TEL_VBUS_MV], v[TS1C_TEL_VBAT_MV], v[TS1C_TEL_IBUS_MA], v[TS1C_TEL_IBAT_MA],
               v[TS1C_TEL_SC_OK]);
    log_printf("ble:   tip %ld handle %ld supercap %ld chip %ld x0.1 C, tip %ld uV, bc %ld, charge state %ld"
               " vinreg %ld mV ibus_lim %ld mA\n", v[TS1C_TEL_TIP_DC], v[TS1C_TEL_HANDLE_DC],
               v[TS1C_TEL_SUPERCAP_DC], v[TS1C_TEL_CHIP_DC], v[TS1C_TEL_TIP_UV], v[TS1C_TEL_BC_LVL],
               v[TS1C_TEL_CHARGE_STATE], v[TS1C_TEL_VINREG_MV], v[TS1C_TEL_IBUS_LIM_MA]);
    log_printf("ble:   heat mode %ld src %ld set %ld reg_sp %ld C, pulse %ld us duty %ld permille power %ld x0.1 W"
               " tip_res %ld mOhm switches 0x%02lx\n", v[TS1C_TEL_HEAT_MODE], v[TS1C_TEL_REG_SRC], v[TS1C_TEL_SETPOINT_C],
               v[TS1C_TEL_REG_SP_C], v[TS1C_TEL_PULSE_US], v[TS1C_TEL_DUTY_PERMILLE], v[TS1C_TEL_POWER_DW],
               v[TS1C_TEL_TIP_MOHM], v[TS1C_TEL_SWITCHES]);
}

/*
 * Decodes tel into the state the user interface reads; the first reading of a link makes it linked. A reading after a
 * write has ended shows its result, so the write is no longer busy unless another one waits.
 */
static void store_tel(void)
{
    if (terminating) {
        return;                         /* the link is being ended: nothing of it is stored */
    }
    for (unsigned i = 0; i < TS1C_TEL_COUNT; i++) {
        link_state.tel[i] = (int32_t)get_u32(&tel[i * 4u]);
    }
    link_state.tel_seq++;
    if (!pair_station_ours(peer_addr)) {
        return;                         /* a stranger under check (pair_station.c) is not shown */
    }
    if (write_done && !write_pending) {
        link_state.write_busy = false;
    }
    write_done = false;
    link_state.linked = true;
    link_state.seq++;
}

/* Decodes pd into the iron's PD snapshot of the link for the user interface. */
static void store_pd(void)
{
    if (!pair_station_ours(peer_addr)) {
        return;
    }
    for (unsigned i = 0; i < TS1C_PDW_COUNT; i++) {
        link_state.pd[i] = (int32_t)get_u32(&pd[i * 4u]);
    }
    link_state.pd_valid = true;
}

enum { READ_BULK, READ_TEL, READ_PD };

/*
 * The characteristics read by a long read after DeviceID, in this order; each is logged by its log() once complete,
 * in the first reading of a link only (never if log is NULL), and handed to its store() if it has one.
 */
static const struct long_read {
    const uint8_t *uuid;
    uint8_t *buf;
    uint16_t size;
    const char *name;
    void (*log)(uint16_t len, uint8_t reads);
    void (*store)(void);
} long_reads[] = {
    [READ_BULK] = { bulk_data_uuid, bulk, sizeof(bulk), "BulkData", log_bulk, NULL },
    [READ_TEL] = { telemetry_uuid, tel, sizeof(tel), "telemetry", log_tel, store_tel },
    [READ_PD] = { pd_uuid, pd, sizeof(pd), "PD snapshot", NULL, store_pd },
};

/* Long read of the characteristic at handle into long_reads[read_index].buf. */
static void long_read(uint16_t handle)
{
    attReadBlobReq_t req;

    read_len = 0;
    read_count = 0;
    req.handle = handle;
    req.offset = 0;
    if (read_index == READ_PD) {
        pd_read_at = TMOS_GetSystemClock();
    }
    step = STEP_READ_DATA;
    if (GATT_ReadLongCharValue(conn_handle, &req, station_task) != SUCCESS) {
        log_printf("ble: long read could not start\n");
        gatt_idle();
    }
}

/* Starts the long_reads[] entry i: its handle by UUID first; past the last entry the sequence ends. */
static void start_read(unsigned i)
{
    read_index = i;
    if (i >= sizeof(long_reads) / sizeof(long_reads[0])) {
        gatt_idle();
        return;
    }
    first_pass = true;
    read_handle = 0;
    step = STEP_READ_HANDLE;
    read_by_uuid(long_reads[i].uuid, service_start, service_end);
}

/*
 * A long read has ended. In the first pass of the link the next long_reads[] entry follows; later, after a telemetry
 * read, the PD snapshot if a second has passed since its last read began, otherwise (and after the snapshot) the GATT
 * procedures are idle.
 */
static void read_done(void)
{
    if (first_pass) {
        start_read(read_index + 1u);
    } else if (read_index == READ_TEL && pd_handle != 0 && (uint32_t)(TMOS_GetSystemClock() - pd_read_at) >= PD_PERIOD) {
        read_index = READ_PD;
        long_read(pd_handle);
    } else {
        gatt_idle();
    }
}

/* Writes the len bytes of value to the characteristic at handle; true if the request went out. */
static bool write_request(uint16_t handle, const uint8_t *value, uint8_t len)
{
    attWriteReq_t req;

    req.cmd = FALSE;
    req.sig = FALSE;
    req.handle = handle;
    req.len = len;
    req.pValue = GATT_bm_alloc(conn_handle, ATT_WRITE_REQ, req.len, NULL, 0);
    if (req.pValue == NULL) {
        return false;
    }
    tmos_memcpy(req.pValue, value, len);
    if (GATT_WriteCharValue(conn_handle, &req, station_task) == SUCCESS) {
        return true;
    }
    GATT_bm_free((gattMsg_t *)&req, ATT_WRITE_REQ);
    return false;
}

/* The settings words the iron takes (enum ts1c_set) from the station's settings, u16 LE each. */
static void settings_words(uint8_t out[TS1C_SET_SIZE])
{
    uint16_t w[TS1C_SET_COUNT];

    /* after Idle Time in the dock the iron holds the lower of Preheat Temp and Idle Temp */
    w[TS1C_SET_PREHEAT_C] = ui_station_dock_idle() && station_settings.idle_c < station_settings.preheat_c
                            ? station_settings.idle_c : station_settings.preheat_c;
    w[TS1C_SET_BOOST_C] = station_settings.boost_c;
    w[TS1C_SET_OFF_S] = IRON_OFF_S;
    for (unsigned i = 0; i < TS1C_SET_COUNT; i++) {
        out[2u * i] = w[i] & 0xFFu;
        out[2u * i + 1u] = w[i] >> 8;
    }
}

/*
 * Sends a waiting write, the dock sensor first (the iron decides "docked" by it), then the settings, then
 * SetTemperature, if the link is up and idle; otherwise, or if it cannot start, it stays waiting.
 */
static void write_start(void)
{
    if (conn_handle == GAP_CONNHANDLE_INIT || step != STEP_IDLE) {
        return;
    }
    if (dock_pending) {
        uint16_t w[TS1C_DOCKW_COUNT];
        uint8_t value[TS1C_DOCKW_SIZE];

        w[TS1C_DOCKW_IN] = dock_station_iron_in() ? 1u : 0u;
        w[TS1C_DOCKW_MV] = (uint16_t)pd_contract_mv();
        w[TS1C_DOCKW_BUDGET_MA] = (uint16_t)pd_budget_ma();
        w[TS1C_DOCKW_SLEEP] = ui_station_asleep() ? 1u : 0u;
        for (unsigned i = 0; i < TS1C_DOCKW_COUNT; i++) {
            value[2u * i] = w[i] & 0xFFu;
            value[2u * i + 1u] = w[i] >> 8;
        }
        if (write_request(dock_handle, value, sizeof(value))) {
            dock_pending = false;
            dock_written = value[0];
            step = STEP_WRITE_DOCK;
        }
    } else if (settings_pending) {
        uint8_t value[TS1C_SET_SIZE];

        settings_words(value);
        if (write_request(settings_handle, value, sizeof(value))) {
            settings_pending = false;
            step = STEP_WRITE_SETTINGS;
        }
    } else if (write_pending) {
        uint8_t value[2] = { write_value & 0xFFu, write_value >> 8 };

        if (write_request(set_handle, value, sizeof(value))) {
            write_pending = false;
            written_value = write_value;
            step = STEP_WRITE;
        }
    }
}

/*
 * One step of the read sequence per response. A step that cannot go on ends in STEP_IDLE, except that a
 * characteristic that is missing, short or failed in its long read is logged and then, in the first pass, the next
 * long_reads[] entry follows, later read_done(). A read by UUID delivers its data first and then one more ATT_READ_BY_TYPE_RSP without pairs that
 * ends the procedure (bleProcedureComplete); the next request goes out only after that.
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
    case STEP_MTU:
        if (msg->method == ATT_EXCHANGE_MTU_RSP || error) {
            log_printf("ble: ATT MTU %u\n", (unsigned)ATT_GetMTU(conn_handle));
            discover_service();
        }
        break;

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
                read_by_uuid(device_id_uuid, service_start, service_end);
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
                set_handle = 0;
                step = STEP_SET_HANDLE;
                read_by_uuid(set_temperature_uuid, 0x0001u, 0xFFFFu);   /* the Settings service is another one */
            }
        }
        break;

    case STEP_SET_HANDLE:
        if (has_pairs) {
            set_handle = BUILD_UINT16(msg->msg.readByTypeRsp.pDataList[0], msg->msg.readByTypeRsp.pDataList[1]);
        }
        if (read_by_type_done) {
            if (set_handle == 0) {
                log_printf("ble: no SetTemperature, writes refused\n");
            }
            settings_handle = 0;
            step = STEP_SETTINGS_HANDLE;
            read_by_uuid(settings_uuid, service_start, service_end);
        }
        break;

    case STEP_SETTINGS_HANDLE:
        if (has_pairs) {
            settings_handle = BUILD_UINT16(msg->msg.readByTypeRsp.pDataList[0], msg->msg.readByTypeRsp.pDataList[1]);
        }
        if (read_by_type_done) {
            if (settings_handle == 0) {
                log_printf("ble: no settings characteristic, settings not sent\n");
            } else if (pair_station_ours(peer_addr)) {
                settings_pending = true;        /* goes out when this pass of the link ends; an iron not yet paired gets it when it is */
            }
            dock_handle = 0;
            step = STEP_DOCK_HANDLE;
            read_by_uuid(dock_uuid, service_start, service_end);
        }
        break;

    case STEP_DOCK_HANDLE:
        if (has_pairs) {
            dock_handle = BUILD_UINT16(msg->msg.readByTypeRsp.pDataList[0], msg->msg.readByTypeRsp.pDataList[1]);
        }
        if (read_by_type_done) {
            if (dock_handle == 0) {
                log_printf("ble: no dock characteristic, dock state not sent\n");
            } else if (pair_station_ours(peer_addr)) {
                dock_pending = true;            /* before the settings; likewise */
            }
            start_read(READ_BULK);
        }
        break;

    case STEP_WRITE:
        if (msg->method == ATT_WRITE_RSP) {
            log_printf("ble: SetTemperature %u written\n", (unsigned)written_value);
        }
        if (error || msg->method == ATT_WRITE_RSP) {
            write_done = true;
            read_index = READ_TEL;      /* the screen shows the result */
            long_read(tel_handle);
        }
        break;

    case STEP_WRITE_SETTINGS:
        if (msg->method == ATT_WRITE_RSP) {
            log_printf("ble: settings written\n");
        }
        if (error || msg->method == ATT_WRITE_RSP) {
            gatt_idle();
        }
        break;

    case STEP_WRITE_DOCK:
        if (msg->method == ATT_WRITE_RSP) {
            log_printf("ble: dock %u written\n", (unsigned)dock_written);
        }
        if (error || msg->method == ATT_WRITE_RSP) {
            gatt_idle();
        }
        break;

    case STEP_READ_HANDLE:
        if (has_pairs) {
            read_handle = BUILD_UINT16(msg->msg.readByTypeRsp.pDataList[0], msg->msg.readByTypeRsp.pDataList[1]);
        }
        if (read_by_type_done) {
            if (read_handle == 0) {
                log_printf("ble: no %s\n", long_reads[read_index].name);
                start_read(read_index + 1u);
                break;
            }
            if (read_index == READ_TEL) {
                tel_handle = read_handle;
            } else if (read_index == READ_PD) {
                pd_handle = read_handle;
            }
            long_read(read_handle);
        }
        break;

    case STEP_READ_DATA: {
        const struct long_read *r = &long_reads[read_index];

        if (msg->method == ATT_READ_BLOB_RSP) {
            uint16_t n = msg->msg.readBlobRsp.len;

            if (n > r->size - read_len) {
                n = r->size - read_len;
            }
            tmos_memcpy(&r->buf[read_len], msg->msg.readBlobRsp.pValue, n);
            read_len += n;
            if (msg->msg.readBlobRsp.len != 0) {
                read_count++;
            }
        }
        if (error || (msg->method == ATT_READ_BLOB_RSP && msg->hdr.status != SUCCESS)) {
            if (read_len == r->size) {
                if (first_pass && r->log != NULL) {
                    r->log(read_len, read_count);
                }
                if (r->store != NULL) {
                    r->store();
                }
            } else {
                log_printf("ble: %s short: %u bytes\n", r->name, (unsigned)read_len);
            }
            read_done();
        }
        break;
    }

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
        if (!found && adv_has_bulk_service(&event->deviceInfo) && pair_station_may_connect(event->deviceInfo.addr)) {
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
        tmos_memcpy(link_state.addr, peer_addr, B_ADDR_LEN);
        link_state.connected = true;
        searching_logged = false;
        log_printf("ble: connected, handle %u, interval %u x1.25 ms\n", (unsigned)conn_handle,
                   (unsigned)event->linkCmpl.connInterval);
        attExchangeMTUReq_t mtu_req = { .clientRxMTU = BLE_ATT_MTU };

        step = STEP_MTU;
        if (GATT_ExchangeMTU(conn_handle, &mtu_req, station_task) != SUCCESS) {
            log_printf("ble: MTU exchange could not start\n");
            discover_service();
        }
        break;

    case GAP_LINK_TERMINATED_EVENT:
        log_printf("ble: disconnected, reason 0x%02x\n", (unsigned)event->linkTerminate.reason);
        conn_handle = GAP_CONNHANDLE_INIT;
        terminating = false;
        step = STEP_IDLE;
        tmos_stop_task(station_task, TEL_READ_EVT);
        tel_handle = 0;
        pd_handle = 0;
        first_pass = false;
        set_handle = 0;
        settings_handle = 0;
        dock_handle = 0;
        write_pending = false;
        settings_pending = false;
        dock_pending = false;
        write_done = false;
        link_state.write_busy = false;
        link_state.connected = false;
        link_state.linked = false;
        link_state.pd_valid = false;
        link_state.seq++;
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
    if (events & WRITE_EVT) {
        write_start();
        return events ^ WRITE_EVT;
    }
    if (events & TEL_READ_EVT) {
        write_start();                  /* a write goes first; the telemetry is read after it, or now if it could not start */
        if (conn_handle != GAP_CONNHANDLE_INIT && step == STEP_IDLE && tel_handle != 0) {
            read_index = READ_TEL;      /* the handle does not change during a link: no read by UUID */
            long_read(tel_handle);
        }
        return events ^ TEL_READ_EVT;
    }
    if (events & LINK_TIMEOUT_EVT) {
        log_printf("ble: connect timed out\n");
        GAPRole_TerminateLink(INVALID_CONNHANDLE);  /* cancels the attempt, as the WCH example does */
        return events ^ LINK_TIMEOUT_EVT;
    }
    return 0;
}

const struct station_link *ble_station_link(void)
{
    return &link_state;
}

bool ble_station_set_temperature(uint16_t c)
{
    if (!link_state.linked || set_handle == 0 || !pair_station_ours(peer_addr)) {
        return false;
    }
    write_value = c;
    write_pending = true;
    link_state.write_busy = true;
    link_state.write_c = c;
    tmos_set_event(station_task, WRITE_EVT);
    return true;
}

bool ble_station_send_settings(void)
{
    if (!link_state.connected || settings_handle == 0 || !pair_station_ours(peer_addr)) {
        return false;
    }
    settings_pending = true;
    tmos_set_event(station_task, WRITE_EVT);
    return true;
}

bool ble_station_send_dock(void)
{
    if (!link_state.connected || dock_handle == 0 || !pair_station_ours(peer_addr)) {
        return false;
    }
    dock_pending = true;
    tmos_set_event(station_task, WRITE_EVT);
    return true;
}

void ble_station_disconnect(void)
{
    if (conn_handle == GAP_CONNHANDLE_INIT || terminating) {
        return;
    }
    terminating = true;
    log_printf("ble: disconnecting\n");
    GAPRole_TerminateLink(conn_handle);
    link_state.connected = false;
    link_state.linked = false;
    link_state.seq++;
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
