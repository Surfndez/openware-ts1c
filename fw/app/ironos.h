/*
 * The IronOS Bluetooth protocol (Pinecil V2, IronOS 2.21 and later), as its clients PineSAM
 * (pinecil_lib) and PineTool use it: two 128-bit services, Bulk and Settings, and the layout of the
 * BulkData characteristic. Shared by the iron's server (ble_iron.c) and the station's client
 * (ble_station.c).
 */

#ifndef IRONOS_H
#define IRONOS_H

/*
 * UUIDs in the byte order of the air and of the WCH library (little-endian). Every IronOS UUID ends
 * in -aa55-33e27f9bc533; the Bulk ones are 9eaeXXXX-9d0d-48c5-..., the Settings ones f6dXXXXX-5a10-4eba-...;
 * the argument is the first group, e.g. IRONOS_BULK_UUID(0x9eae1001) is 9eae1001-9d0d-48c5-aa55-33e27f9bc533.
 */
#define IRONOS_UUID_FIRST(n)    (n) & 0xFF, ((n) >> 8) & 0xFF, ((n) >> 16) & 0xFF, ((n) >> 24) & 0xFF
#define IRONOS_BULK_UUID(n)     { 0x33, 0xc5, 0x9b, 0x7f, 0xe2, 0x33, 0x55, 0xaa, \
                                  0xc5, 0x48, 0x0d, 0x9d, IRONOS_UUID_FIRST(n) }
#define IRONOS_SETTINGS_UUID(n) { 0x33, 0xc5, 0x9b, 0x7f, 0xe2, 0x33, 0x55, 0xaa, \
                                  0xba, 0x4e, 0x10, 0x5a, IRONOS_UUID_FIRST(n) }

#define IRONOS_BULK_SERVICE         0x9eae1000u
#define IRONOS_BULK_DATA            0x9eae1001u     /* read: IRONOS_BULK_COUNT x u32 LE */
#define IRONOS_BULK_BUILD           0x9eae1003u     /* read: build string, no NUL */
#define IRONOS_BULK_DEVICE_ID       0x9eae1004u     /* read: u64 LE, the MAC in IronOS */
#define IRONOS_SETTINGS_SERVICE     0xf6d80000u
#define IRONOS_SET_TEMPERATURE      0xf6d70000u     /* read, write, write without response: u16 LE, deg C */
#define IRONOS_SETTINGS_SAVE        0xf6d7ffffu     /* write u16 1: store the settings to flash */

/* Words of BulkData; PineTool wants all 14 (56 bytes). */
enum ironos_bulk {
    IRONOS_BULK_TIP_C,              /* tip temperature, deg C */
    IRONOS_BULK_SETPOINT_C,
    IRONOS_BULK_INPUT_DV,           /* input voltage x10 */
    IRONOS_BULK_HANDLE_DC,          /* handle temperature x10 */
    IRONOS_BULK_PWM,                /* power level */
    IRONOS_BULK_SOURCE,             /* 0 DC, 1 QC, 2 PD over VBUS, 3 PD */
    IRONOS_BULK_TIP_RES_DOHM,       /* tip resistance x10 */
    IRONOS_BULK_UPTIME_DS,          /* uptime x0.1 s */
    IRONOS_BULK_MOVEMENT_DS,        /* last movement x0.1 s */
    IRONOS_BULK_MAX_C,              /* maximum tip temperature */
    IRONOS_BULK_TIP_UV,             /* raw tip reading, uV */
    IRONOS_BULK_HALL,
    IRONOS_BULK_MODE,               /* operating mode */
    IRONOS_BULK_POWER_DW,           /* estimated power x10 W */
    IRONOS_BULK_COUNT
};

#define IRONOS_BULK_SIZE            (IRONOS_BULK_COUNT * 4u)

#endif
