/*
 * The app's settings, those of the station's menu (fw/app/settings_station.c, the stepping of fw/app/ui_station.c) that
 * are not the station's hardware: Work Temp, Boost Temp, Temp Unit, Temp Step, Screen (no No-PD Heat: with a phone the
 * iron heats from any 5 V, docs/SPEC.md), and Idle Time, which is not the station's item of that name: here it is the
 * iron's off time (TS1C_SET_OFF_S), which the station keeps at a constant 40 min. Preheat Temp stays the iron's own
 * (link.js writes back the value it reads). The defaults and the ranges are the station's, Idle Time's are the off time's; a stored record with anything out of range gives the defaults,
 * as the station's CRC or range check does.
 *
 * The store is injected: { load(key) -> object or null, save(key, object) } (shell/storage.js). No DOM, no navigator.
 */

import { SCREEN, SCREEN_NAMES } from './station.js';

/* The ranges, as the stock menu's; the times are multiples of TIME_STEP_S. */
const TEMP_MIN_C = 100;
const TEMP_MAX_C = 400;
const IDLE_MIN_S = 30;
const IDLE_MAX_S = 2400;
const TIME_STEP_S = 30;
const STEP_MIN = 1;
const STEP_MAX = 25;

const KEY = 'ts1c.settings';

const DEFAULTS = Object.freeze({
    workC: 300,             /* Work Temp: the home screen's setpoint, deg C */
    boostC: 400,            /* Boost Temp: the setpoint while the iron's button is held out of the dock, deg C */
    idleS: 2400,            /* Idle Time: from the start of the heat, the lift or the last press of the iron's button to the heat off */
    fahrenheit: false,      /* Temp Unit: deg F; the temperatures above stay in deg C */
    step: 1,                /* Temp Step, in the shown unit */
    screen: SCREEN.FLOW,    /* Screen: the home screen */
});

/* The temperatures the user steps; each has a deg F copy, the one stepped while Temp Unit is deg F. */
const TEMPS = ['workC', 'boostC'];

function clamp(v, lo, hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

function cToF(c) {
    return Math.trunc((c * 9 + 2) / 5) + 32;
}

function fToC(f) {
    return Math.trunc(((f - 32) * 5 + 4) / 9);
}

function inRange(v, lo, hi) {
    return Number.isInteger(v) && v >= lo && v <= hi;
}

function valid(r) {
    return r !== null && typeof r === 'object'
        && inRange(r.workC, TEMP_MIN_C, TEMP_MAX_C)
        && inRange(r.boostC, TEMP_MIN_C, TEMP_MAX_C)
        && inRange(r.idleS, IDLE_MIN_S, IDLE_MAX_S)
        && typeof r.fahrenheit === 'boolean'
        && inRange(r.step, STEP_MIN, STEP_MAX)
        && inRange(r.screen, 0, SCREEN_NAMES.length - 1);
}

/* m:ss of Idle Time, as the menu shows it. */
export function idleText(s) {
    return `${Math.trunc(s / 60)}:${Math.trunc((s % 60) / 10)}${s % 10}`;
}

export function createSettings(store) {
    const stored = store.load(KEY);
    const values = { ...(valid(stored) ? stored : DEFAULTS) };
    const tempF = Object.fromEntries(TEMPS.map((k) => [k, cToF(values[k])]));

    /* A temperature of deg C c in the shown unit. */
    const shown = (c) => (values.fahrenheit ? cToF(c) : c);

    return {
        /* The values in use; change them with the functions below, then save(). */
        values,

        /* The temperature key ('workC', 'boostC') as the user set it, in the shown unit. */
        shownTemp(key) {
            return values.fahrenheit ? tempF[key] : values[key];
        },

        /* Moves the temperature key one Temp Step up or down in the shown unit, within the limits; then the other unit follows. */
        stepTemp(key, dir) {
            const v = Object.fromEntries(TEMPS.map((k) => [k, this.shownTemp(k)]));

            v[key] = clamp(v[key] + dir * values.step, shown(TEMP_MIN_C), shown(TEMP_MAX_C));
            for (const k of TEMPS) {
                if (values.fahrenheit) {
                    tempF[k] = v[k];
                    values[k] = clamp(fToC(v[k]), TEMP_MIN_C, TEMP_MAX_C);
                } else {
                    values[k] = v[k];
                    tempF[k] = cToF(v[k]);
                }
            }
        },

        stepIdle(dir) {
            values.idleS = clamp(values.idleS + dir * TIME_STEP_S, IDLE_MIN_S, IDLE_MAX_S);
        },

        setFahrenheit(on) {
            values.fahrenheit = on;
        },

        stepStep(dir) {
            values.step = clamp(values.step + dir, STEP_MIN, STEP_MAX);
        },

        setScreen(screen) {
            values.screen = screen;
        },

        save() {
            store.save(KEY, values);
        },
    };
}
