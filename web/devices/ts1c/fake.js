/*
 * A fake iron for development (?demo=<state>): the transport link.js takes, answering the iron's command lines with the
 * telemetry, the PD snapshot and the settings of one of the states the station's screens are drawn in (tools/screens.py,
 * tools/screens/harness.c), so every screen and page can be looked at, and screenshot, without the iron.
 *
 * A state replays the 127 s before it from the moment of the connect, one reading of its history a second (the tip, the
 * power, the setpoint in force, the source; between the key seconds below linearly), with the state's other words, and
 * holds the state from then on: the graphs are full 128 s after the connect. The bench states (heat, hold, dock, idle,
 * off) are tools/screens.py's: its words and its histories, cut down to key seconds; boost and charge are made up
 * alike. :TEMP changes the user's setpoint the iron reports; the settings are taken and read back.
 */

import { NUS_SERVICE, TEL, PDW_FIELDS, SET_FIELDS, SW, CHARGE, SRC, PDW_PDOS, CMD, splitReply } from './protocol.js';

const HIST_S = 127;                 /* the seconds a state's history takes before the state itself */
const VERSION = 0x80000102;         /* v0.1.2 and commits after it */

/* A fixed source PDO (pd_msg.h): voltage in 50 mV, current in 10 mA. */
const fixed = (mv, ma) => (((mv / 50) << 10) | (ma / 10)) >>> 0;

/* The iron's PD snapshot without a source, with a USB-A to USB-C cable (default USB, no PD), on a PD charger. */
const PD_NO_SOURCE = { STATE: 1, LONGEST_US: 41 };
const PD_DEFAULT_USB = { STATE: 2, CC: 1, BC_LVL: 1, LONGEST_US: 58 };
/* harness.c iron_snapshot(): a 12 V 3 A contract out of 5, 9, 12 V 3 A, 15 V 2.67 A and 20 V 2 A */
const PD_CHARGER = {
    STATE: 5, CC: 1, BC_LVL: 2, REV: 3,
    PDOS: [fixed(5000, 3000), fixed(9000, 3000), fixed(12000, 3000), fixed(15000, 2670), fixed(20000, 2000)],
    REQ_MV: 12000, REQ_MA: 3000, CONTRACT_MV: 12000, CONTRACT_MA: 3000, LONGEST_US: 95,
};

/*
 * The states: tel, the telemetry words that are not 0; hist, the key seconds of the history as
 * [second, TIP_DC, POWER_DW, REG_SP_C, REG_SRC], the last one at HIST_S the state's own; pd, the PD snapshot.
 */
const STATES = {
    /* no iron in reach */
    nolink: null,
    /* heating right after the lift from the dock, from the supercapacitor, no input */
    heat: {
        tel: {
            DOCK_MV: 300, VBUS_MV: 12150, VBAT_MV: 3920, IBAT_MA: 50, SC_OK: 1, TIP_DC: 2373, CHARGE_STATE: CHARGE.OTG,
            VINREG_MV: 4240, HEAT_MODE: 4, SETPOINT_C: 300, REG_SP_C: 300, DUTY_PERMILLE: 800, POWER_DW: 282,
            SWITCHES: SW.SC8815 | SW.REVERSE | SW.HEATER,
        },
        hist: [
            [0, 1000, 16, 100, SRC.USB], [120, 1000, 15, 100, SRC.USB], [121, 1000, 9, 300, SRC.CAP],
            [122, 1232, 71, 300, SRC.CAP], [123, 1631, 283, 300, SRC.CAP], [124, 1882, 283, 300, SRC.CAP],
            [125, 2071, 283, 300, SRC.CAP], [126, 2233, 282, 300, SRC.CAP], [127, 2373, 282, 300, SRC.CAP],
        ],
        pd: PD_NO_SOURCE,
    },
    /* holding the setpoint out of the dock, the USB-C cable plugged in but not used */
    hold: {
        tel: {
            VIN_MV: 4950, DOCK_MV: 300, VBUS_MV: 12125, VBAT_MV: 3830, IBAT_MA: 50, SC_OK: 1, TIP_DC: 2988, BC_LVL: 1,
            CHARGE_STATE: CHARGE.OTG, VINREG_MV: 4150, HEAT_MODE: 4, SETPOINT_C: 300, REG_SP_C: 300, DUTY_PERMILLE: 180,
            POWER_DW: 63, SWITCHES: SW.SC8815 | SW.REVERSE,
        },
        hist: [
            [0, 1000, 16, 100, SRC.USB], [100, 1000, 15, 100, SRC.USB], [101, 1000, 9, 300, SRC.CAP],
            [102, 1232, 71, 300, SRC.CAP], [103, 1631, 283, 300, SRC.CAP], [109, 2647, 284, 300, SRC.CAP],
            [110, 2775, 349, 300, SRC.CAP], [111, 2904, 283, 300, SRC.CAP], [112, 3011, 234, 300, SRC.CAP],
            [114, 3053, 190, 300, SRC.CAP], [115, 2951, 151, 300, SRC.CAP], [117, 3001, 156, 300, SRC.CAP],
            [120, 3005, 112, 300, SRC.CAP], [124, 3018, 89, 300, SRC.CAP], [127, 2988, 63, 300, SRC.CAP],
        ],
        pd: PD_DEFAULT_USB,
    },
    /* as hold, then the iron's button held: the iron works to Boost Temp (400) */
    boost: {
        tel: {
            VIN_MV: 4950, DOCK_MV: 300, VBUS_MV: 12150, VBAT_MV: 3700, IBAT_MA: 50, SC_OK: 1, TIP_DC: 3720, BC_LVL: 1,
            CHARGE_STATE: CHARGE.OTG, VINREG_MV: 4150, HEAT_MODE: 4, SETPOINT_C: 300, REG_SP_C: 400, DUTY_PERMILLE: 800,
            POWER_DW: 282, SWITCHES: SW.SC8815 | SW.REVERSE | SW.HEATER,
        },
        hist: [
            [0, 1000, 16, 100, SRC.USB], [60, 1000, 15, 100, SRC.USB], [61, 1000, 9, 300, SRC.CAP],
            [62, 1232, 71, 300, SRC.CAP], [63, 1631, 283, 300, SRC.CAP], [69, 2647, 284, 300, SRC.CAP],
            [72, 3011, 234, 300, SRC.CAP], [80, 3005, 112, 300, SRC.CAP], [118, 3000, 63, 300, SRC.CAP],
            [119, 3000, 282, 400, SRC.CAP], [127, 3720, 282, 400, SRC.CAP],
        ],
        pd: PD_DEFAULT_USB,
    },
    /* in the dock, charging from the dock, holding Preheat Temp 150 C from the input */
    dock: {
        tel: {
            DOCK_MV: 4640, VBUS_MV: 4450, VBAT_MV: 4040, IBUS_MA: 930, IBAT_MA: 750, SC_OK: 1, TIP_DC: 1498,
            CHARGE_STATE: CHARGE.ON, VINREG_MV: 4360, HEAT_MODE: 4, REG_SRC: SRC.USB, SETPOINT_C: 300, REG_SP_C: 150,
            DUTY_PERMILLE: 100, POWER_DW: 5, SWITCHES: SW.DOCK | SW.SC8815,
        },
        hist: [
            [0, 1547, 46, 150, SRC.USB], [8, 1501, 25, 150, SRC.USB], [28, 1500, 24, 150, SRC.USB],
            [29, 1499, 22, 300, SRC.CAP], [31, 1836, 142, 300, SRC.CAP], [33, 2379, 281, 300, SRC.CAP],
            [35, 2689, 283, 300, SRC.CAP], [37, 2968, 265, 300, SRC.CAP], [39, 3042, 236, 300, SRC.CAP],
            [41, 2954, 129, 300, SRC.CAP], [49, 3009, 95, 300, SRC.CAP], [50, 2900, 0, 150, SRC.USB],
            [56, 2723, 0, 150, SRC.USB], [64, 2549, 0, 150, SRC.USB], [72, 2372, 0, 150, SRC.USB],
            [80, 2215, 0, 150, SRC.USB], [88, 2064, 0, 150, SRC.USB], [96, 1925, 0, 150, SRC.USB],
            [104, 1798, 0, 150, SRC.USB], [112, 1674, 0, 150, SRC.USB], [120, 1572, 0, 150, SRC.USB],
            [126, 1500, 0, 150, SRC.USB], [127, 1498, 5, 150, SRC.USB],
        ],
        pd: PD_NO_SOURCE,
    },
    /* the rest out of the dock on USB-C: reg holds 150 C from the input while the supercapacitor charges */
    idle: {
        tel: {
            VIN_MV: 4950, DOCK_MV: 300, VBUS_MV: 4400, VBAT_MV: 4040, IBUS_MA: 706, IBAT_MA: 700, SC_OK: 1, TIP_DC: 1498,
            BC_LVL: 1, CHARGE_STATE: CHARGE.ON, VINREG_MV: 4360, HEAT_MODE: 4, REG_SRC: SRC.USB, SETPOINT_C: 300,
            REG_SP_C: 150, DUTY_PERMILLE: 230, POWER_DW: 11, SWITCHES: SW.USB | SW.SC8815,
        },
        hist: [
            [0, 1487, 17, 150, SRC.USB], [8, 1498, 24, 150, SRC.USB], [27, 1499, 25, 150, SRC.USB],
            [28, 1499, 22, 300, SRC.CAP], [30, 1836, 142, 300, SRC.CAP], [32, 2547, 284, 300, SRC.CAP],
            [36, 2968, 265, 300, SRC.CAP], [40, 2988, 173, 300, SRC.CAP], [47, 3006, 67, 300, SRC.CAP],
            [48, 3006, 67, 150, SRC.USB], [49, 2900, 0, 150, SRC.USB], [56, 2681, 0, 150, SRC.USB],
            [64, 2505, 0, 150, SRC.USB], [72, 2332, 0, 150, SRC.USB], [80, 2176, 0, 150, SRC.USB],
            [88, 2027, 0, 150, SRC.USB], [96, 1892, 0, 150, SRC.USB], [104, 1767, 0, 150, SRC.USB],
            [112, 1650, 0, 150, SRC.USB], [120, 1547, 0, 150, SRC.USB], [126, 1500, 0, 150, SRC.USB],
            [127, 1498, 11, 150, SRC.USB],
        ],
        pd: PD_DEFAULT_USB,
    },
    /* heat off, in the dock with the USB-C cable plugged in: USB-C charges, the dock is there but not used */
    off: {
        tel: {
            VIN_MV: 4400, DOCK_MV: 4930, VBUS_MV: 4325, VBAT_MV: 4030, IBUS_MA: 717, IBAT_MA: 700, SC_OK: 1, TIP_DC: 1662,
            BC_LVL: 1, CHARGE_STATE: CHARGE.ON, VINREG_MV: 4350, SWITCHES: SW.USB | SW.SC8815,
        },
        hist: [
            [0, 2855, 0, 0, SRC.CAP], [64, 2855, 0, 0, SRC.CAP], [72, 2681, 0, 0, SRC.CAP], [80, 2505, 0, 0, SRC.CAP],
            [88, 2332, 0, 0, SRC.CAP], [96, 2176, 0, 0, SRC.CAP], [104, 2027, 0, 0, SRC.CAP],
            [112, 1892, 0, 0, SRC.CAP], [120, 1767, 0, 0, SRC.CAP], [127, 1662, 0, 0, SRC.CAP],
        ],
        pd: PD_DEFAULT_USB,
    },
    /* heat off out of the dock, cold, charging from a PD charger at 12 V (the PD page shows its caps) */
    charge: {
        tel: {
            VIN_MV: 12020, DOCK_MV: 300, VBUS_MV: 11950, VBAT_MV: 3200, IBUS_MA: 900, IBAT_MA: 3000, SC_OK: 1,
            TIP_DC: 251, BC_LVL: 2, CHARGE_STATE: CHARGE.ON, VINREG_MV: 10800, IBUS_LIM_MA: 2800,
            SWITCHES: SW.USB | SW.SC8815, PD_HV: 1,
        },
        hist: [[0, 252, 0, 0, SRC.CAP], [127, 251, 0, 0, SRC.CAP]],
        pd: PD_CHARGER,
    },
};

/* The history's key seconds at second t: the tip and the power between them linearly, the setpoint and the source as before. */
function historyAt(hist, t) {
    let i = 0;

    while (i + 1 < hist.length && hist[i + 1][0] <= t) {
        i++;
    }
    const a = hist[i];
    const b = hist[Math.min(i + 1, hist.length - 1)];
    const k = b[0] > a[0] ? (t - a[0]) / (b[0] - a[0]) : 0;

    return [Math.round(a[1] + (b[1] - a[1]) * k), Math.round(a[2] + (b[2] - a[2]) * k), a[3], a[4]];
}

/* The fields of a reply: NAME=value, ',' between them, in the order of names; what values lacks is 0. */
function fields(names, values) {
    return names.map((name) => `${name}=${values[name] ?? 0}`).join(',');
}

const hex8 = (n) => `0x${(n >>> 0).toString(16).padStart(8, '0')}`;

/* The transport of the state named, or null if there is no such state. */
export function createFakeTransport(name) {
    if (!Object.hasOwn(STATES, name)) {
        return null;
    }
    const state = STATES[name];
    const settings = { PREHEAT: 150, OFF: 2400, BOOST: 400 };
    let t0 = null;                  /* when the replay began: the first connect */
    let setpoint = null;            /* the user's setpoint written with :TEMP */
    let lineCb = () => {};

    function telemetry() {
        const t = Math.min(Math.floor((performance.now() - t0) / 1000), HIST_S);
        const values = { ...state.tel, UPTIME_DS: 36000 + t * 10, VERSION };

        if (t < HIST_S) {
            [values.TIP_DC, values.POWER_DW, values.REG_SP_C, values.REG_SRC] = historyAt(state.hist, t);
        }
        if (setpoint !== null) {
            values.SETPOINT_C = setpoint;
        }
        return fields(Object.keys(TEL), values);
    }

    function pdSnapshot() {
        const { PDOS = [], ...rest } = state.pd;
        const values = { ...rest, PDO_COUNT: PDOS.length };

        PDOS.slice(0, PDW_PDOS).forEach((pdo, i) => {
            values[`PDO${i + 1}`] = hex8(pdo);
        });
        for (let i = PDOS.length; i < PDW_PDOS; i++) {
            values[`PDO${i + 1}`] = hex8(0);
        }
        return fields(PDW_FIELDS, values);
    }

    /* One command of a line: its answer if it is a query, else null. */
    function run(command) {
        const [header, param] = command.split(' ');

        switch (header) {
        case CMD.IDN:
            return `OpenWare,TS1C-IRON,000000000000,v${(VERSION >>> 16) & 0x7FFF}.${(VERSION >>> 8) & 0xFF}.${VERSION & 0xFF}`;
        case CMD.SETT:
            return fields(SET_FIELDS, settings);
        case CMD.MEAS:
            return telemetry();
        case CMD.PD:
            return pdSnapshot();
        case CMD.ERR:
            return '0,"No error"';
        case ':TEMP':
            setpoint = Number(param);
            return null;
        default:
            if (header.startsWith(':SETT:')) {
                settings[header.slice(':SETT:'.length)] = Number(param);
            }
            return null;
        }
    }

    return {
        async connect() {
            if (state === null) {
                throw new Error('demo: no iron in reach');
            }
            t0 ??= performance.now();
            return { service: NUS_SERVICE };
        },

        /* The answers of the line's queries come back as one line a little later, as over the air. */
        async send(line) {
            const answers = splitReply(line).map(run).filter((a) => a !== null);

            if (answers.length > 0) {
                setTimeout(() => lineCb(answers.join(';')), 30);
            }
        },

        onLine(cb) {
            lineCb = cb;
        },

        dropLine() {},

        onDisconnect() {},

        disconnect() {},
    };
}
