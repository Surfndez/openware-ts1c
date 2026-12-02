/*
 * The TS1C iron's Bluetooth protocol, a mirror of fw/app/protocol.h and docs/development.md, "Bluetooth demo": the iron
 * serves text command lines over the Nordic UART Service. This module holds the service's UUIDs, the names and
 * constants of the fields of its replies, the parsing of a reply into the arrays the user interface reads and the
 * builders of the commands. Also the few rules of fw/app/pd.h, pd_msg.h and version.h the station applies to what the
 * iron sends, and the texts of the station's PD and Versions pages (fw/app/ui_station.c). No DOM, no navigator: a native
 * app takes this module as it is.
 */

/* The Nordic UART Service: the iron takes command lines at RX (write) and answers at TX (notify). */
export const NUS_SERVICE = '6e400001-b5a3-f393-e0a9-e50e24dcca9e';
export const NUS_RX = '6e400002-b5a3-f393-e0a9-e50e24dcca9e';
export const NUS_TX = '6e400003-b5a3-f393-e0a9-e50e24dcca9e';
/* The iron advertises as TS1C-XXXXXXXX. */
export const NAME_PREFIX = 'TS1C-';

const enumOf = (names) => Object.freeze(Object.fromEntries(names.map((name, i) => [name, i])));

/*
 * Fields of :MEAS?, enum ts1c_tel, named as in the reply (NAME=value, in this order); kept as int32 here, as the station
 * stores them.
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

/*
 * Settings, enum ts1c_set: the fields of :SETT? and the headers :SETT:<name> that set them (the names of the iron's
 * reply, SET_FIELDS, by the index SET); the iron keeps them in RAM, factory values after a reset.
 */
export const SET = enumOf([
    'PREHEAT_C',        /* PREHEAT: the setpoint in the dock, deg C */
    'OFF_S',            /* OFF: this long after the start of reg, the lift or the last press of the button, not counting the time in the dock with the station linked: the heat off; 0 never */
    'BOOST_C',          /* BOOST: the setpoint while the button is held out of the dock, deg C */
]);
export const SET_FIELDS = ['PREHEAT', 'OFF', 'BOOST'];
export const SET_COUNT = SET_FIELDS.length;

/* Fields of :PD?, enum ts1c_pdw, by the index PDW; uint32. */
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

/* Their names in the reply, by the index PDW. */
export const PDW_FIELDS = [
    'STATE', 'CC', 'BC_LVL', 'REV', 'PDO_COUNT', 'PDO1', 'PDO2', 'PDO3', 'PDO4', 'PDO5', 'PDO6', 'PDO7',
    'REQ_MV', 'REQ_MA', 'CONTRACT_MV', 'CONTRACT_MA', 'LONGEST_US',
];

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

/*
 * The fields NAME=value, ',' between them, of a reply into out by their names (fields[i] is the name of out[i]): a decimal
 * or 0x integer each. true if every name came with a number; the others of the reply are passed over.
 */
function takeFields(text, fields, out) {
    const seen = new Set();

    for (const field of text.split(',')) {
        const eq = field.indexOf('=');

        if (eq < 0) {
            return false;
        }
        const i = fields.indexOf(field.slice(0, eq));
        const value = field.slice(eq + 1);
        const v = value === '' ? NaN : Number(value);

        if (!Number.isInteger(v)) {
            return false;
        }
        if (i >= 0) {
            out[i] = v;
            seen.add(i);
        }
    }
    return seen.size === fields.length;
}

/* The words of a :MEAS? reply (Int32Array, TEL), or null if it lacks a field. */
export function parseTelemetry(text) {
    const tel = new Int32Array(TEL_COUNT);

    return takeFields(text, TEL_NAMES, tel) ? tel : null;
}

/* The words of a :PD? reply (Uint32Array, PDW), or null if it lacks a field. */
export function parsePd(text) {
    const pd = new Uint32Array(PDW_COUNT);

    return takeFields(text, PDW_FIELDS, pd) ? pd : null;
}

/* The words of a :SETT? reply (Int32Array, SET), or null if it lacks a field. */
export function parseSettings(text) {
    const words = new Int32Array(SET_COUNT);

    return takeFields(text, SET_FIELDS, words) ? words : null;
}

/* The commands of a line; queries end in '?'. */
export const CMD = Object.freeze({
    IDN: '*IDN?',
    MEAS: ':MEAS?',
    PD: ':PD?',
    SETT: ':SETT?',
    ERR: ':SYST:ERR?',
});

/* :TEMP, c deg C, 0 = heat off, 1..400 holds the tip there. */
export function cmdTemperature(c) {
    return `:TEMP ${c}`;
}

/* The three :SETT:<name> commands, words indexed by SET. */
export function cmdSettings(words) {
    return SET_FIELDS.map((name, i) => `:SETT:${name} ${words[i]}`).join(';');
}

/*
 * The parts of a reply line, split at the ';' outside quotes (a :SYST:ERR? answer is `<code>,"<text>"`, and the text may
 * hold one).
 */
export function splitReply(line) {
    const parts = [];
    let from = 0;
    let quoted = false;

    for (let i = 0; i <= line.length; i++) {
        if (i === line.length || (line[i] === ';' && !quoted)) {
            parts.push(line.slice(from, i));
            from = i + 1;
        } else if (line[i] === '"') {
            quoted = !quoted;
        }
    }
    return parts;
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
