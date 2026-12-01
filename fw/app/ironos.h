/*
 * The IronOS Bluetooth protocol (Pinecil V2, IronOS 2.21 and later), as its clients PineSAM
 * (pinecil_lib) and PineTool use it: two 128-bit services, Bulk and Settings, and the layout of the
 * BulkData characteristic. Shared by the iron's server (ble_iron.c) and the station's client
 * (ble_station.c). The telemetry, settings, dock and PD characteristics are the TS1C firmware's own, not IronOS's.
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
#define IRONOS_BULK_TELEMETRY       0x9eae1100u     /* read: TS1C_TEL_COUNT x 4 bytes LE, TS1C only (enum ts1c_tel) */
#define IRONOS_BULK_SETTINGS        0x9eae1101u     /* read, write: TS1C_SET_COUNT x u16 LE, TS1C only (enum ts1c_set) */
/* read, write: TS1C_DOCKW_COUNT x u16 LE, TS1C only (enum ts1c_dockw): the station's dock sensor, its PD contract and its sleep */
#define IRONOS_BULK_DOCK            0x9eae1102u
/* read: TS1C_PDW_COUNT x 4 bytes LE, TS1C iron only (enum ts1c_pdw): the iron's USB PD snapshot, for the phone application */
#define IRONOS_BULK_PD              0x9eae1103u
#define IRONOS_SETTINGS_SERVICE     0xf6d80000u
/* Settings are f6d7NNNN with NNNN the IronOS setting index; each is read, write, write without response: u16 LE. */
#define IRONOS_SET_TEMPERATURE      0xf6d70000u     /* 0 SolderingTemp: deg C */
#define IRONOS_SET_SHUTDOWN_TIME    0xf6d7000bu     /* 11 ShutdownTime: minutes since the start or the last button press, 0 never */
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

/*
 * Words of the telemetry characteristic IRONOS_BULK_TELEMETRY: not IronOS, the TS1C firmware's own, read-only,
 * refreshed by a read at offset 0. Each is 4 bytes little-endian: int32 two's complement where the value can be
 * negative (the temperatures), else uint32.
 */
enum ts1c_tel {
    TS1C_TEL_UPTIME_DS,             /* uptime, 0.1 s (as BulkData word 7) */
    TS1C_TEL_VIN_MV,                /* USB-C VBUS, PA5, mV */
    TS1C_TEL_DOCK_MV,               /* dock contacts, PA12, mV */
    TS1C_TEL_VBUS_MV,               /* SC8815 node, mV */
    TS1C_TEL_VBAT_MV,               /* supercapacitor, mV */
    /* SC8815 IBUS, the current on the VBUS node side, mA, a magnitude without sign: in while charging, also in reg
     * from USB; out to the node in the reverse mode (otg, reg from the supercapacitor) */
    TS1C_TEL_IBUS_MA,
    TS1C_TEL_IBAT_MA,               /* SC8815 IBAT, the supercapacitor current, mA, a magnitude without sign */
    TS1C_TEL_SC_OK,                 /* 1 if the SC8815 answered at the last reading, so the four words above are current */
    TS1C_TEL_TIP_DC,                /* tip temperature, 0.1 deg C, signed */
    TS1C_TEL_TIP_UV,                /* thermocouple amplifier output at PA15, uV */
    TS1C_TEL_HANDLE_DC,             /* handle (cold junction), 0.1 deg C */
    TS1C_TEL_SUPERCAP_DC,           /* NTC on the supercapacitor, 0.1 deg C */
    TS1C_TEL_CHIP_DC,               /* the chip's own sensor, 0.1 deg C */
    TS1C_TEL_BC_LVL,                /* BC_LVL of the CC line the PD sink took: the source's advertised current, 0 none */
    TS1C_TEL_CHARGE_STATE,          /* 0 off, 1 on, 2 eoc, 3 hot, 4 fail, 5 otg */
    TS1C_TEL_VINREG_MV,             /* SC8815 VINREG, mV; 0 unless the charge is on */
    TS1C_TEL_IBUS_LIM_MA,           /* SC8815 IBUS limit, mA; 0 unless the charge is on */
    TS1C_TEL_HEAT_MODE,             /* HEAT_OFF 0, HEAT_RTIP 1, HEAT_OTG 2, HEAT_REG 4 */
    TS1C_TEL_REG_SRC,               /* reg's power source: 0 cap, 1 to-usb, 2 usb, 3 to-cap; 0 unless reg runs */
    TS1C_TEL_SETPOINT_C,            /* the user's setpoint, deg C; 0 unless reg is the mode or pending */
    TS1C_TEL_REG_SP_C,              /* the setpoint the controller works to now, deg C; 0 unless reg runs */
    TS1C_TEL_PULSE_US,              /* the last pulse length, us; 0 unless reg runs */
    TS1C_TEL_DUTY_PERMILLE,         /* heater on-time over the last full second, per mille; 0 unless reg runs */
    TS1C_TEL_POWER_DW,              /* estimated heater power, 0.1 W; 0 unless reg runs */
    TS1C_TEL_TIP_MOHM,              /* the last tip resistance rtip measured since the reset, mOhm; 0 if none */
    TS1C_TEL_IMAGE_ID,              /* the iron's build id (IMAGE_ID, the word at 0x601C) */
    TS1C_TEL_SWITCHES,              /* the power switches as the pins and timers are at the snapshot (TS1C_SW_SC8815: see it): TS1C_SW_* bits */
    /* 1 if the iron's USB-C source can give more than 5 V (its caps hold a fixed PDO that pd_caps_power_hv() takes above
     * 5 V) and the latch of two failed transitions above 5 V is not set, else 0; the station allows the heat by it */
    TS1C_TEL_PD_HV,
    /* the iron's firmware version: major << 16 | minor << 8 | patch, bit 31 set for a build that is not exactly a tagged
     * release (version_word(), version.h) */
    TS1C_TEL_VERSION,
    TS1C_TEL_COUNT
};

/* Bits of TS1C_TEL_SWITCHES: each is set while that switch conducts (TS1C_SW_SC8815 also while a heater pulse holds the charging converter). */
#define TS1C_SW_USB                 (1u << 0)   /* USB-C VBUS onto the SC8815 node: PB4 reads 1 */
#define TS1C_SW_DOCK                (1u << 1)   /* the dock contacts onto the node: TMR3 PWM on PA2 runs, the PB8 latch reads 0 */
#define TS1C_SW_SC8815              (1u << 2)   /* the converter enabled: PSTOP (PB14) reads 0, or a heater pulse holds it at 1 while the charge is on; at EOC (charge state 2) it does not switch */
#define TS1C_SW_REVERSE             (1u << 3)   /* ... in reverse mode, 12 V onto the node (charge state otg) */
#define TS1C_SW_HEATER              (1u << 4)   /* a heater pulse is on: TMR0 PWM on PA3 runs */

/*
 * Words of the settings characteristic IRONOS_BULK_SETTINGS: not IronOS, the TS1C firmware's own, u16 LE each.
 * The iron keeps them in RAM, factory values after a reset; the station writes them at every link and on every
 * change.
 */
enum ts1c_set {
    TS1C_SET_PREHEAT_C,             /* the setpoint in the dock, deg C (from 5 V at most 150); the station sends Idle Temp here when it is lower, after Idle Time in the dock */
    TS1C_SET_OFF_S,                 /* this long after the start of reg, the lift or the last press of the button, not counting the time in the dock with the station linked: the heat off; 0 never */
    TS1C_SET_BOOST_C,               /* the setpoint while the button is held out of the dock, deg C */
    TS1C_SET_COUNT
};

#define TS1C_SET_SIZE               (TS1C_SET_COUNT * 2u)

/*
 * Words of the dock characteristic IRONOS_BULK_DOCK: not IronOS, the TS1C firmware's own, u16 LE each, written whole by
 * the station at every link, at every change of its dock sensor, of its USB PD contract (pd.c) and of its sleep; the iron forgets them
 * at the link's end.
 */
enum ts1c_dockw {
    TS1C_DOCKW_IN,                  /* 1 while the station's dock sensor sees the iron in the dock, 0 while not */
    TS1C_DOCKW_MV,                  /* the station's PD contract, mV; 0 without PD or while not known */
    TS1C_DOCKW_BUDGET_MA,           /* what the dock may take, mA: the contract's current less 200; 0 without PD */
    TS1C_DOCKW_SLEEP,               /* 1 while the station sleeps: the iron's tail LED is off; 0 while not */
    TS1C_DOCKW_COUNT
};

#define TS1C_DOCKW_SIZE             (TS1C_DOCKW_COUNT * 2u)

/* A station contract from this voltage up (9 or 12 V) is an HV dock: the iron's budget rules (charge.c) and the screens' dock power. */
#define TS1C_DOCK_HV_MV             7000

/*
 * Words of the PD characteristic IRONOS_BULK_PD: not IronOS, the TS1C firmware's own, read-only, refreshed by a read at
 * offset 0. Each is 4 bytes little-endian, uint32: pd_status_get() of the iron's sink (pd.h).
 */
#define TS1C_PDW_PDOS               7u              /* the raw source PDOs: PD_MAX_PDO */

enum ts1c_pdw {
    TS1C_PDW_STATE,                 /* enum pd_state: 0 no chip, 1 no source, 2 no PD, 3 waiting for caps, 4 negotiating, 5 ready */
    TS1C_PDW_CC,                    /* the CC taken, 1 or 2, 0 none yet */
    TS1C_PDW_BC_LVL,                /* its BC_LVL: 1 default USB, 2 1.5 A, 3 3 A; 0 none */
    TS1C_PDW_REV,                   /* the major PD revision of the caps, 0 none */
    TS1C_PDW_PDO_COUNT,             /* the caps' PDO count, 0 none */
    TS1C_PDW_PDO,                   /* TS1C_PDW_PDOS words from here: the raw source PDOs, in order */
    TS1C_PDW_REQ_MV = TS1C_PDW_PDO + TS1C_PDW_PDOS, /* the last Request: voltage, mV, 0 none */
    TS1C_PDW_REQ_MA,                /* ... current, mA */
    TS1C_PDW_CONTRACT_MV,           /* the contract, mV; 0 without one */
    TS1C_PDW_CONTRACT_MA,           /* ... mA */
    TS1C_PDW_LONGEST_US,            /* the longest service of the PD interrupt since the start, us */
    TS1C_PDW_COUNT
};

#define TS1C_PDW_SIZE               (TS1C_PDW_COUNT * 4u)

/* Values of TS1C_TEL_CHARGE_STATE. */
#define TS1C_TEL_CHARGE_OFF         0
#define TS1C_TEL_CHARGE_ON          1
#define TS1C_TEL_CHARGE_EOC         2
#define TS1C_TEL_CHARGE_HOT         3
#define TS1C_TEL_CHARGE_FAIL        4
#define TS1C_TEL_CHARGE_OTG         5

/* Values of TS1C_TEL_REG_SRC. */
#define TS1C_TEL_SRC_CAP            0
#define TS1C_TEL_SRC_TO_USB         1
#define TS1C_TEL_SRC_USB            2
#define TS1C_TEL_SRC_TO_CAP         3

#define TS1C_TEL_SIZE               (TS1C_TEL_COUNT * 4u)

/*
 * The iron's inputs as its charge (charge.c) treats them, which the station's screens show as what each input can give.
 * The dock counts as present from TS1C_DOCK_MIN_MV on its contacts (dock_PowerTask 0x10F3C takes it above 4 V, PA12 x 11)
 * and gets the input current limit TS1C_DOCK_MA. USB-C gets, with a PD contract, its current less 200 mA (pd_usb_limit_ma()
 * in pd.h; the station takes the contract from the iron's PD snapshot 9eae1103), without one ts1c_source_ma() by BC_LVL
 * 1..3 (default USB, 1.5 A, 3 A).
 * Default USB is taken as 2 A, not 0.5 A: a USB-A to USB-C cable announces it through the resistor in its plug whatever
 * the port can give (docs/SPEC.md). Any other default USB source gets 2 A too: one that cannot give it either sags, and
 * VINREG holds the node, or cuts its output on overcurrent.
 */
#define TS1C_DOCK_MIN_MV            4000
/* USB-C VBUS (PA5 x 11) or the dock contacts (PA12 x 11) below this are no external power (autoOff_Task 0x1ABA0); on USB-C also no source. */
#define TS1C_EXT_POWER_MV           3500
#define TS1C_DOCK_MA                1000

static inline uint16_t ts1c_source_ma(unsigned bc_lvl)
{
    static const uint16_t ma[4] = { 0, 2000, 1500, 3000 };

    return ma[bc_lvl & 3u];
}

#endif
