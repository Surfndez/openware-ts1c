/*
 * The link to the iron, the behaviour of the station's central (fw/app/ble_station.c) over an abstract transport: it
 * polls the iron with lines of text commands, one line out and its reply in at a time. A line is the writes waiting
 * (the settings, the setpoint), then :MEAS?, then :PD? if a second has passed since the last line that asked it, then
 * :SYST:ERR? if the line writes. The first line of a link asks *IDN? and :SETT? as well: the app does not edit Preheat
 * Temp and writes back the value the iron holds, with the app's other settings, once the reply has come. The next line
 * goes 0.25 s after a reply ends, at once if a write waits (a write asked for while a line is out goes right after its
 * reply), but never while the line before is still being written; a reply that has not come in 2 s, or one that does
 * not answer the line, is given up and its writes wait again; a line that could not be sent is given up likewise, and
 * the next goes 0.25 s later. After a disconnect it connects again by itself.
 *
 * The transport (shell/webble.js, fake.js):
 *   connect()         resolves to { service } once the link is up; at once with the same while connected
 *   send(line)        sends a line, without its LF
 *   onLine(cb)        cb(line) at every reply line
 *   dropLine()        forgets a reply line begun
 *   onDisconnect(cb)  cb() at every disconnect
 *   disconnect()
 *
 * No DOM, no navigator.
 */

import {
    CMD, SET, TEL_COUNT, PDW_COUNT, cmdTemperature, cmdSettings, parseTelemetry, parsePd, parseSettings, splitReply,
} from './protocol.js';

const TEL_PERIOD_MS = 250;      /* the next line goes 0.25 s after a reply ends */
const PD_PERIOD_MS = 1000;      /* :PD? is asked again in the first line 1 s after the last line that asked it */
const REPLY_TIMEOUT_MS = 2000;  /* a reply that has not come this long after its line is given up */
const RECONNECT_MS = 1000;      /* a connect that failed is tried again this long after */
const IRON_OFF_S = 2400;        /* the iron's off timer out of the dock, s: 40 min, the station's constant (fw/app/ble_station.c), not a setting */

/*
 * transport as above; appSettings() returns the app's side of the iron's settings, { boostC }, read when a line with
 * them is made.
 */
export function createLink(transport, appSettings) {
    /* What the user interface reads, struct station_link (fw/app/ble_station.h). */
    const state = {
        /* the link holds and the telemetry has been read at least once; false from the disconnect */
        linked: false,
        /* counts up with every new reading, every change of linked and, while not linked, of problem or step */
        seq: 0,
        /* the telemetry words of the last reading (TEL); meaningful while linked */
        tel: new Int32Array(TEL_COUNT),
        /* a PD snapshot has been read in this link; pd holds its words (PDW); the seq does not count it */
        pdValid: false,
        pd: new Uint32Array(PDW_COUNT),
        /* a :TEMP write is queued or on its way, or the telemetry read after it has not come yet */
        writeBusy: false,
        /* the value of the last setTemperature(); meaningful while writeBusy */
        writeC: 0,
        /*
         * While not linked, what the screen shows under the panel: the last failure ('disconnected', 'connect: error') and
         * the step under way ('connect', 'telemetry'); both '' once a reading comes.
         */
        problem: '',
        step: '',
    };

    let gen = 0;                /* counts the links: a continuation of an older one does nothing */
    let lineId = 0;             /* counts the lines: a timeout or a failure of an older one does nothing */
    let connected = false;
    let stopped = false;
    let awaiting = false;       /* a line is out, its reply not in */
    let sendingId = 0;          /* the line still being written to the transport, 0 none */
    let asked = null;           /* what the line out asked and wrote: { idn, sett, pd, err, settings, temp, tempC } */
    let firstLine = true;       /* the next line is the link's first: *IDN? */
    let preheat = null;         /* the iron's Preheat Temp, read once a link */
    let settingsPending = false;    /* the settings wait for the next line */
    let writePending = false;   /* a :TEMP value waits likewise */
    let writeValue = 0;
    let writeDone = false;      /* a line with :TEMP has its reply; the next telemetry stored shows its result */
    let pdAskedAt = -Infinity;  /* when the last line with :PD? was made */
    let pollTimer = null;
    let replyTimer = null;

    const now = () => performance.now();

    /* While not linked: the step under way and the last failure the screen shows. */
    function note(step, problem) {
        if (!state.linked && (state.step !== step || state.problem !== problem)) {
            state.step = step;
            state.problem = problem;
            state.seq++;
        }
    }

    /* Makes the next line and sends it, if the link is up and no line is out. */
    function poll() {
        if (!connected || awaiting || sendingId !== 0) {
            return;
        }
        const id = ++lineId;
        const parts = [];
        const words = [];
        const a = { idn: firstLine, sett: preheat === null, pd: false, err: false, settings: false, temp: false, tempC: 0 };

        clearTimeout(pollTimer);
        if (settingsPending && preheat !== null) {
            settingsPending = false;
            a.settings = true;
            words[SET.PREHEAT_C] = preheat;
            words[SET.OFF_S] = IRON_OFF_S;
            words[SET.BOOST_C] = appSettings().boostC;
            parts.push(cmdSettings(words));
        }
        if (writePending) {
            writePending = false;
            a.temp = true;
            a.tempC = writeValue;
            parts.push(cmdTemperature(writeValue));
        }
        if (a.idn) {
            firstLine = false;
            parts.push(CMD.IDN);
        }
        if (a.sett) {
            parts.push(CMD.SETT);
        }
        parts.push(CMD.MEAS);
        if (now() - pdAskedAt >= PD_PERIOD_MS) {
            pdAskedAt = now();
            a.pd = true;
            parts.push(CMD.PD);
        }
        if (a.settings || a.temp) {
            a.err = true;
            parts.push(CMD.ERR);
        }
        asked = a;
        awaiting = true;
        replyTimer = setTimeout(() => giveUp(id, 'no reply in 2 s'), REPLY_TIMEOUT_MS);
        note('telemetry', state.problem);
        sendingId = id;
        transport.send(parts.join(';')).then(
            () => sent(id),
            (e) => sent(id, [e?.name, e?.message].filter(Boolean).join(' ') || String(e)),
        );
    }

    const writesWaiting = () => (settingsPending && preheat !== null) || writePending;

    /* The line id is written to the transport, or could not be (error). */
    function sent(id, error) {
        if (id !== sendingId) {
            return;                 /* a line of a link that is gone */
        }
        sendingId = 0;
        if (error !== undefined && awaiting) {
            giveUp(id, error, true);
        } else if (!awaiting) {
            /* its reply came, or was given up, while it was still being written: the next line, held for this, is made here */
            clearTimeout(pollTimer);
            if (error === undefined && writesWaiting()) {
                poll();
            } else {
                pollTimer = setTimeout(poll, TEL_PERIOD_MS);
            }
        }
    }

    /* The line's reply is over or given up: the next line 0.25 s later, at once if a write waits and the line was sent. */
    function replyOver(failed) {
        awaiting = false;
        clearTimeout(replyTimer);
        clearTimeout(pollTimer);
        if (!failed && writesWaiting()) {
            poll();
        } else {
            pollTimer = setTimeout(poll, TEL_PERIOD_MS);
        }
    }

    /*
     * The writes of the line out wait again: it got no reply, or one that does not answer it (a late reply of the line
     * before). Each sets a value, so sending it twice is harmless; a newer value waiting stays.
     */
    function requeue() {
        settingsPending ||= asked.settings;
        if (asked.temp && !writePending) {
            writePending = true;
            writeValue = asked.tempC;
        }
    }

    /* No reply to the line in time, or it could not be sent (failed): its writes wait again. */
    function giveUp(id, why, failed = false) {
        if (id !== lineId || !awaiting) {
            return;
        }
        note('', `telemetry: ${why}`);
        transport.dropLine();
        requeue();
        replyOver(failed);
    }

    /* The telemetry of a reply; the first of a link makes it linked. */
    function takeTelemetry(text) {
        const tel = parseTelemetry(text);

        if (!tel) {
            note('', `telemetry: not taken: ${text.length} bytes`);
            return;
        }
        state.tel = tel;
        if (writeDone && !writePending) {
            state.writeBusy = false;
        }
        writeDone = false;
        state.linked = true;
        state.problem = '';
        state.step = '';
        state.seq++;
    }

    /* :SYST:ERR?'s <code>,"<text>": an error the iron reports. */
    function takeError(text) {
        if (!text.startsWith('0,')) {
            console.warn(`iron error ${text}`);
        }
    }

    /* A reply line: its parts, in the order of the queries of the line out, to what they answer. */
    function takeReply(line) {
        const parts = splitReply(line);
        const want = 1 + asked.idn + asked.sett + asked.pd + asked.err;

        if (parts.length !== want) {
            note('', `telemetry: reply of ${parts.length} parts to ${want} queries`);
            requeue();
            return;
        }
        let k = 0;

        if (asked.idn) {
            console.info(`iron ${parts[k++]}`);
        }
        if (asked.sett) {
            const words = parseSettings(parts[k++]);

            if (words) {
                preheat = words[SET.PREHEAT_C];
                settingsPending = true;
            }
        }
        if (asked.temp) {
            writeDone = true;       /* the telemetry of this reply shows it */
        }
        takeTelemetry(parts[k++]);
        if (asked.pd) {
            const pd = parsePd(parts[k++]);

            if (pd) {
                state.pd = pd;
                state.pdValid = true;
            }
        }
        if (asked.err) {
            takeError(parts[k++]);
        }
    }

    async function connect() {
        const g = gen;

        note('connect', state.problem);
        try {
            await transport.connect();
        } catch (e) {
            if (g === gen) {
                note('', `connect: ${[e?.name, e?.message].filter(Boolean).join(' ') || String(e)}`);
            }
            if (g === gen && !stopped) {
                setTimeout(connect, RECONNECT_MS);
            }
            return;
        }
        if (g !== gen || stopped) {
            return;
        }
        note('', state.problem);
        connected = true;
        poll();
    }

    transport.onLine((line) => {
        if (!awaiting) {
            return;                 /* one that came after its time ran out */
        }
        takeReply(line);
        replyOver();
    });

    transport.onDisconnect(() => {
        gen++;
        lineId++;
        connected = false;
        awaiting = false;
        sendingId = 0;
        firstLine = true;
        clearTimeout(pollTimer);
        clearTimeout(replyTimer);
        preheat = null;
        pdAskedAt = -Infinity;
        writePending = false;
        settingsPending = false;
        writeDone = false;
        state.writeBusy = false;
        state.linked = false;
        state.pdValid = false;
        state.problem = 'disconnected';
        state.step = '';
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
            clearTimeout(pollTimer);
            clearTimeout(replyTimer);
            transport.disconnect();
        },

        /*
         * Writes c (deg C, 0 = heat off) with :TEMP: in the next line, at once if none is out. false if the link is not
         * up; otherwise queued (a newer value replaces a waiting one).
         */
        setTemperature(c) {
            if (!state.linked) {
                return false;
            }
            writeValue = c;
            writePending = true;
            state.writeBusy = true;
            state.writeC = c;
            poll();
            return true;
        },

        /* Writes the settings as they are when their line is made; false if the link is not up. */
        sendSettings() {
            if (!state.linked) {
                return false;
            }
            settingsPending = true;
            poll();
            return true;
        },
    };
}
