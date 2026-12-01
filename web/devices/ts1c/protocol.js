/*
 * The TS1C iron's Bluetooth protocol, a mirror of fw/app/ironos.h: the UUIDs the app uses, the word layouts of the TS1C
 * characteristics and their constants, and the encoding and decoding of their values. Also the few rules of fw/app/pd.h,
 * pd_msg.h and version.h the station applies to what the iron sends, and the texts of the station's PD and Versions pages
 * (fw/app/ui_station.c). No DOM, no navigator: a native app takes this module as it is.
 */

/* Every IronOS UUID ends in -aa55-33e27f9bc533: the Bulk ones are 9eaeXXXX-9d0d-48c5-..., the Settings ones f6dXXXXX-5a10-4eba-... */
const hex8 = (n) => n.toString(16).padStart(8, '0');
const bulkUuid = (n) => `${hex8(n)}-9d0d-48c5-aa55-33e27f9bc533`;
const settingsUuid = (n) => `${hex8(n)}-5a10-4eba-aa55-33e27f9bc533`;

export const BULK_SERVICE = bulkUuid(0x9eae1000);
/* read: TEL_COUNT x 4 bytes LE (TEL) */
export const TELEMETRY = bulkUuid(0x9eae1100);
/* read, write: SET_COUNT x u16 LE (SET), written whole */
export const SETTINGS = bulkUuid(0x9eae1101);
/* read: PDW_COUNT x 4 bytes LE (PDW): the iron's USB PD snapshot */
export const PD = bulkUuid(0x9eae1103);
export const SETTINGS_SERVICE = settingsUuid(0xf6d80000);
/* read, write: u16 LE, deg C; 0 stops the heat, 1..400 holds the tip there */
export const SET_TEMPERATURE = settingsUuid(0xf6d70000);

const enumOf = (names) => Object.freeze(Object.fromEntries(names.map((name, i) => [name, i])));

/*
 * Words of the telemetry characteristic, enum ts1c_tel: each 4 bytes little-endian, int32 where the value can be negative
 * (the temperatures), else uint32; decoded as int32 here, as the station stores them.
 */
const TEL_NAMES = [
    'UPTIME_DS',        /* uptime, 0.1 s */
    'VIN_MV',           /* USB-C VBUS, PA5, mV */
    'DOCK_MV',          /* dock contacts, PA12, mV */
    'VBUS_MV',          /* SC8815 node, mV */
    'VBAT_MV',          /* supercapacitor, mV */
    'IBUS_MA',          /* SC8815 IBUS, mA, a magnitude: in while charging, out to the node in the reverse mode */
    'IBAT_MA',          /* SC8815 IBAT, the supercapacitor current, mA, a magnitude */
    'SC_OK',            /* 1 if the SC8815 answered at the last reading, so the four words above are current */
    'TIP_DC',           /* tip temperature, 0.1 deg C, signed */
    'TIP_UV',           /* thermocouple amplifier output, uV */
    'HANDLE_DC',        /* handle (cold junction), 0.1 deg C */
    'SUPERCAP_DC',      /* NTC on the supercapacitor, 0.1 deg C */
    'CHIP_DC',          /* the chip's own sensor, 0.1 deg C */
    'BC_LVL',           /* BC_LVL of the CC line the PD sink took: the source's advertised current, 0 none */
    'CHARGE_STATE',     /* CHARGE */
    'VINREG_MV',        /* SC8815 VINREG, mV; 0 unless the charge is on */
    'IBUS_LIM_MA',      /* SC8815 IBUS limit, mA; 0 unless the charge is on */
    'HEAT_MODE',        /* off 0, rtip 1, otg 2, reg 4 */
    'REG_SRC',          /* SRC; 0 unless reg runs */
    'SETPOINT_C',       /* the user's setpoint, deg C; 0 unless reg is the mode or pending */
    'REG_SP_C',         /* the setpoint the controller works to now, deg C; 0 unless reg runs */
    'PULSE_US',         /* the last pulse length, us */
    'DUTY_PERMILLE',    /* heater on-time over the last full second, per mille */
    'POWER_DW',         /* estimated heater power, 0.1 W */
    'TIP_MOHM',         /* the last tip resistance measured since the reset, mOhm; 0 if none */
    'IMAGE_ID',         /* the iron's build id */
    'SWITCHES',         /* the power switches: SW bits */
    'PD_HV',            /* 1 if the iron's USB-C source can give more than 5 V, else 0 */
    'VERSION',          /* the iron's firmware version: major << 16 | minor << 8 | patch, VERSION_DEV */
];
export const TEL = enumOf(TEL_NAMES);
export const TEL_COUNT = TEL_NAMES.length;
export const TEL_SIZE = TEL_COUNT * 4;

/* Bits of TEL.SWITCHES: each is set while that switch conducts. */
export const SW = Object.freeze({
    USB: 1 << 0,        /* USB-C VBUS onto the SC8815 node */
    DOCK: 1 << 1,       /* the dock contacts onto the node */
    SC8815: 1 << 2,     /* the converter enabled, or held for a heater pulse while the charge is on; at EOC it does not switch */
    REVERSE: 1 << 3,    /* ... in reverse mode, 12 V onto the node */
    HEATER: 1 << 4,     /* a heater pulse is on */
});

/* Values of TEL.CHARGE_STATE. */
export const CHARGE = Object.freeze({ OFF: 0, ON: 1, EOC: 2, HOT: 3, FAIL: 4, OTG: 5 });

/* Values of TEL.REG_SRC. */
export const SRC = Object.freeze({ CAP: 0, TO_USB: 1, USB: 2, TO_CAP: 3 });

/* Words of the settings characteristic, enum ts1c_set, u16 LE each; the iron keeps them in RAM, factory values after a reset. */
const SET_NAMES = [
    'PREHEAT_C',        /* the setpoint in the dock, deg C */
    'OFF_S',            /* this long after the start of reg, the lift or the last press of the button, not counting the time in the dock with the station linked: the heat off; 0 never */
    'BOOST_C',          /* the setpoint while the button is held out of the dock, deg C */
];
export const SET = enumOf(SET_NAMES);
export const SET_COUNT = SET_NAMES.length;
export const SET_SIZE = SET_COUNT * 2;

/* Words of the PD characteristic, enum ts1c_pdw: each 4 bytes little-endian, uint32. */
export const PDW_PDOS = 7;                  /* the raw source PDOs: PD_MAX_PDO */
export const PDW = Object.freeze({
    STATE: 0,           /* PD_STATE_NAMES */
    CC: 1,              /* the CC taken, 1 or 2, 0 none yet */
    BC_LVL: 2,          /* its BC_LVL: 1 default USB, 2 1.5 A, 3 3 A; 0 none */
    REV: 3,             /* the major PD revision of the caps, 0 none */
    PDO_COUNT: 4,       /* the caps' PDO count, 0 none */
    PDO: 5,             /* PDW_PDOS words from here: the raw source PDOs, in order */
    REQ_MV: 5 + PDW_PDOS,   /* the last Request: voltage, mV, 0 none */
    REQ_MA: 6 + PDW_PDOS,   /* ... current, mA */
    CONTRACT_MV: 7 + PDW_PDOS,  /* the contract, mV; 0 without one */
    CONTRACT_MA: 8 + PDW_PDOS,  /* ... mA */
    LONGEST_US: 9 + PDW_PDOS,   /* the longest service of the PD interrupt since the start, us */
});
export const PDW_COUNT = 10 + PDW_PDOS;
export const PDW_SIZE = PDW_COUNT * 4;

/* enum pd_state (pd.h), and its values as the station's PD page names them. */
export const PD_STATE = enumOf(['NO_CHIP', 'NO_SOURCE', 'NO_PD', 'WAIT_CAPS', 'NEGOTIATING', 'READY']);
export const PD_STATE_NAMES = Object.freeze(['NO CHIP', 'NO SOURCE', 'NO PD', 'WAIT CAPS', 'NEGOTIATING', 'READY']);

/* The dock counts as present from this on its contacts, and the iron takes DOCK_MA from it. */
export const DOCK_MIN_MV = 4000;
export const DOCK_MA = 1000;

/* What USB-C can give without a PD contract, by BC_LVL (ts1c_source_ma()): default USB is taken as 2 A. */
export function sourceMa(bcLvl) {
    return [0, 2000, 1500, 3000][bcLvl & 3];
}

/* Left of a PD contract's current for the budget (pd.h PD_BUDGET_RESERVE_MA). */
const PD_BUDGET_RESERVE_MA = 200;

/* The budget of a contract of ma: its current less PD_BUDGET_RESERVE_MA, 0 if it is not above that (pd_budget_of()). */
export function pdBudgetOf(ma) {
    return ma > PD_BUDGET_RESERVE_MA ? ma - PD_BUDGET_RESERVE_MA : 0;
}

/* The iron's USB-C input current limit (pd_usb_limit_ma()): with a PD contract its budget, without one by BC_LVL. */
export function pdUsbLimitMa(contractMa, bcLvl) {
    return contractMa !== 0 ? pdBudgetOf(contractMa) : sourceMa(bcLvl);
}

/* The telemetry words of a reading (Int32Array), or null if the value is shorter than the layout: another build. */
export function decodeTelemetry(view) {
    if (view.byteLength < TEL_SIZE) {
        return null;
    }
    const tel = new Int32Array(TEL_COUNT);

    for (let i = 0; i < TEL_COUNT; i++) {
        tel[i] = view.getInt32(i * 4, true);
    }
    return tel;
}

/* The PD snapshot's words (Uint32Array), or null if the value is short. */
export function decodePd(view) {
    if (view.byteLength < PDW_SIZE) {
        return null;
    }
    const pd = new Uint32Array(PDW_COUNT);

    for (let i = 0; i < PDW_COUNT; i++) {
        pd[i] = view.getUint32(i * 4, true);
    }
    return pd;
}

/* The settings words (Uint16Array, SET), or null if the value is short. */
export function decodeSettings(view) {
    if (view.byteLength < SET_SIZE) {
        return null;
    }
    const words = new Uint16Array(SET_COUNT);

    for (let i = 0; i < SET_COUNT; i++) {
        words[i] = view.getUint16(i * 2, true);
    }
    return words;
}

/* The bytes of a settings write: words indexed by SET, u16 LE each, the whole characteristic. */
export function encodeSettings(words) {
    const out = new Uint8Array(SET_SIZE);
    const view = new DataView(out.buffer);

    for (let i = 0; i < SET_COUNT; i++) {
        view.setUint16(i * 2, words[i], true);
    }
    return out;
}

/* The bytes of a SetTemperature write: c deg C, 0 = heat off, u16 LE. */
export function encodeSetTemperature(c) {
    return new Uint8Array([c & 0xFF, (c >> 8) & 0xFF]);
}

/* Bit 31 of the version word: the build is not exactly a tagged release. */
export const VERSION_DEV = 0x80000000;

/* "vX.Y.Z" of a version word, a "+" after it for a build that is not exactly a tagged release (put_version()). */
export function formatVersion(word) {
    const w = word >>> 0;
    const s = `v${(w >>> 16) & 0x7FFF}.${(w >>> 8) & 0xFF}.${w & 0xFF}`;

    return (w & VERSION_DEV) !== 0 ? `${s}+` : s;
}

/* v, in thousandths, with at most two decimals and without trailing zeros: 3000 is "3", 3250 "3.25", 1500 "1.5" (put_milli()). */
export function formatMilli(v) {
    const hundredths = Math.trunc((v % 1000) / 10);
    let s = String(Math.trunc(v / 1000));

    if (hundredths !== 0) {
        s += `.${Math.trunc(hundredths / 10)}`;
        if (hundredths % 10 !== 0) {
            s += String(hundredths % 10);
        }
    }
    return s;
}

/* The kinds of a source PDO, bits 31..30 (pd_msg.h). */
const PDO_FIXED = 0;
const PDO_BATTERY = 1;
const PDO_AUGMENTED = 3;

/* A source PDO as text: a fixed one "9V 3A", a PPS one "PPS 3.3-21V 3A", the other kinds by name (put_pdo()). */
export function formatPdo(pdo) {
    const p = pdo >>> 0;

    switch (p >>> 30) {
    case PDO_FIXED:
        return `${formatMilli(((p >>> 10) & 0x3FF) * 50)}V ${formatMilli((p & 0x3FF) * 10)}A`;
    case PDO_AUGMENTED:
        if (((p >>> 28) & 3) !== 0) {
            return 'AVS';
        }
        return `PPS ${formatMilli(((p >>> 8) & 0xFF) * 100)}-${formatMilli(((p >>> 17) & 0xFF) * 100)}V `
            + `${formatMilli((p & 0x7F) * 50)}A`;
    case PDO_BATTERY:
        return 'BAT';
    default:
        return 'VAR';
    }
}
