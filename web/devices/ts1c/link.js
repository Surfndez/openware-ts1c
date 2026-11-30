/*
 * The link to the iron, the behaviour of the station's central (fw/app/ble_station.c) over an abstract transport. At
 * every link it reads the telemetry and the PD snapshot once, then reads the iron's settings once (the app does not edit
 * Preheat Temp and writes back the value the iron holds) and writes the app's; then it keeps the link and reads the
 * telemetry again 0.25 s after each read ends, and the PD snapshot after a telemetry read when a second has passed since
 * its last read began. SetTemperature and the settings are written on request between the reads, one GATT procedure at a
 * time; after a SetTemperature write the telemetry is read at once. After a disconnect it connects again by itself.
 *
 * The transport (shell/webble.js, fake.js):
 *   connect()         resolves to { services, characteristics }, the UUIDs found; at once with the same while connected
 *   read(uuid)        resolves to a DataView of the characteristic's value
 *   write(uuid, u8a)  resolves once the iron has answered the write request
 *   onDisconnect(cb)  cb() at every disconnect
 *   disconnect()
 *
 * No DOM, no navigator.
 */

import {
    TELEMETRY, SETTINGS, PD, SET_TEMPERATURE, SET, TEL_COUNT, PDW_COUNT,
    decodeTelemetry, decodePd, decodeSettings, encodeSettings, encodeSetTemperature,
} from './protocol.js';

const TEL_PERIOD_MS = 250;      /* the telemetry is read again 0.25 s after a read ends */
const PD_PERIOD_MS = 1000;      /* the PD snapshot is read again after a telemetry read, 1 s after its last read began */
const RECONNECT_MS = 1000;      /* a connect that failed is tried again this long after */

/*
 * transport as above; appSettings() returns the app's side of the iron's settings, { offS, boostC }, read when the
 * write starts.
 */
export function createLink(transport, appSettings) {
    /* What the user interface reads, struct station_link (fw/app/ble_station.h). */
    const state = {
        /* the link holds and the telemetry has been read at least once; false from the disconnect */
        linked: false,
        /* counts up with every new reading and every change of linked: a copy that differs is a new picture */
        seq: 0,
        /* the telemetry words of the last reading (TEL); meaningful while linked */
        tel: new Int32Array(TEL_COUNT),
        /* a PD snapshot has been read in this link; pd holds its words (PDW); the seq does not count it */
        pdValid: false,
        pd: new Uint32Array(PDW_COUNT),
        /* a SetTemperature write is queued or on its way, or the telemetry read after it has not come yet */
        writeBusy: false,
        /* the value of the last setTemperature(); meaningful while writeBusy */
        writeC: 0,
    };

    let gen = 0;                /* counts the links: a continuation of an older one does nothing */
    let connected = false;
    let stopped = false;
    let busy = false;           /* a GATT procedure runs */
    let has = new Set();        /* the characteristics of this link */
    let preheat = null;         /* the iron's Preheat Temp, read once a link */
    let settingsPending = false;
    let settingsRetry = false;  /* the iron's settings could not be read: the write goes again after the next telemetry read */
    let writePending = false;   /* a SetTemperature value waits for the GATT procedures to be idle */
    let writeValue = 0;
    let writeDone = false;      /* a write has ended; the next telemetry stored shows its result */
    let pdReadAt = -Infinity;   /* when the last read of the PD snapshot began */
    let telTimer = null;

    const now = () => performance.now();

    /* fn()'s result, null if it failed: a failed procedure ends as the station's ATT error does, the sequence goes on. */
    async function attempt(fn) {
        try {
            return await fn();
        } catch {
            return null;
        }
    }

    /* A telemetry read; a complete one is stored, the first of a link makes it linked. false if the link is gone. */
    async function readTelemetry(g) {
        const view = await attempt(() => transport.read(TELEMETRY));
        const tel = view && decodeTelemetry(view);

        if (g !== gen) {
            return false;
        }
        if (tel) {
            state.tel = tel;
            if (writeDone && !writePending) {
                state.writeBusy = false;
            }
            writeDone = false;
            state.linked = true;
            state.seq++;
        }
        return true;
    }

    async function readPd(g) {
        pdReadAt = now();
        const view = await attempt(() => transport.read(PD));
        const pd = view && decodePd(view);

        if (g !== gen) {
            return false;
        }
        if (pd) {
            state.pd = pd;
            state.pdValid = true;
        }
        return true;
    }

    /* A telemetry read and, if a second has passed since the last one began, the PD snapshot's after it. */
    async function readTelemetryAndPd(g) {
        if (await readTelemetry(g) && has.has(PD) && now() - pdReadAt >= PD_PERIOD_MS) {
            await readPd(g);
        }
    }

    /* The first pass of a link: the telemetry, the PD snapshot; the settings go out when it ends. */
    async function firstPass(g) {
        if (has.has(TELEMETRY) && !await readTelemetry(g)) {
            return;
        }
        if (has.has(PD) && !await readPd(g)) {
            return;
        }
        settingsPending = has.has(SETTINGS);
    }

    /* The iron's settings with the app's in them; first, once a link, the iron's own for its Preheat Temp. */
    async function writeSettings(g) {
        if (preheat === null) {
            const view = await attempt(() => transport.read(SETTINGS));
            const words = view && decodeSettings(view);

            if (g !== gen) {
                return;
            }
            if (!words) {
                settingsRetry = true;
                return;
            }
            preheat = words[SET.PREHEAT_C];
        }
        const app = appSettings();
        const words = [];

        words[SET.PREHEAT_C] = preheat;
        words[SET.OFF_S] = app.offS;
        words[SET.BOOST_C] = app.boostC;
        await attempt(() => transport.write(SETTINGS, encodeSettings(words)));
    }

    /* SetTemperature, then the telemetry at once: the screen shows the result. */
    async function writeSetTemperature(g) {
        await attempt(() => transport.write(SET_TEMPERATURE, encodeSetTemperature(writeValue)));
        if (g !== gen) {
            return;
        }
        writeDone = true;
        await readTelemetryAndPd(g);
    }

    /* Runs a sequence of GATT procedures; when it ends, the procedures are idle. */
    function run(sequence) {
        const g = gen;

        busy = true;
        sequence(g).then(() => {
            if (g === gen) {
                idle();
            }
        });
    }

    /*
     * The GATT procedures are over: a waiting write goes out at once, the telemetry is read again soon -- also before the
     * first reading has come, so a first read that failed is tried again.
     */
    function idle() {
        busy = false;
        if (connected) {
            clearTimeout(telTimer);
            telTimer = setTimeout(telEvent, TEL_PERIOD_MS);
            writeStart();
        }
    }

    /* Sends a waiting write, the settings first, then SetTemperature, if the link is up and idle. */
    function writeStart() {
        if (!connected || busy) {
            return;
        }
        if (settingsPending) {
            settingsPending = false;
            run(writeSettings);
        } else if (writePending) {
            writePending = false;
            run(writeSetTemperature);
        }
    }

    function telEvent() {
        writeStart();               /* a write goes first; the telemetry is read after it, or now */
        if (connected && !busy && has.has(TELEMETRY)) {
            run(readTelemetryAndPd);
        }
        if (settingsRetry) {
            settingsRetry = false;
            settingsPending = true; /* goes out from idle() once this tick's procedure ends: every tick reads the telemetry */
        }
    }

    async function connect() {
        const g = gen;
        const found = await attempt(() => transport.connect());

        if (g !== gen || stopped) {
            return;
        }
        if (!found) {
            setTimeout(connect, RECONNECT_MS);
            return;
        }
        connected = true;
        has = new Set(found.characteristics);
        run(firstPass);
    }

    transport.onDisconnect(() => {
        gen++;
        connected = false;
        busy = false;
        clearTimeout(telTimer);
        has = new Set();
        preheat = null;
        writePending = false;
        settingsPending = false;
        settingsRetry = false;
        writeDone = false;
        state.writeBusy = false;
        state.linked = false;
        state.pdValid = false;
        state.seq++;
        if (!stopped) {
            connect();
        }
    });

    return {
        state,

        start() {
            connect();
        },

        /* Ends the link for good: no reconnect. */
        stop() {
            stopped = true;
            clearTimeout(telTimer);
            transport.disconnect();
        },

        /*
         * Writes c (deg C, 0 = heat off) to SetTemperature. false if the link is not up or the iron has no such
         * characteristic; otherwise queued (a newer value replaces a waiting one).
         */
        setTemperature(c) {
            if (!state.linked || !has.has(SET_TEMPERATURE)) {
                return false;
            }
            writeValue = c;
            writePending = true;
            state.writeBusy = true;
            state.writeC = c;
            writeStart();
            return true;
        },

        /* Writes the settings as they are when the write starts; false if the link is not up or has no such characteristic. */
        sendSettings() {
            if (!state.linked || !has.has(SETTINGS)) {
                return false;
            }
            settingsPending = true;
            writeStart();
            return true;
        },
    };
}
