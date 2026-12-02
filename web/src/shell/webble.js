/*
 * The Web Bluetooth transport, the only user of navigator.bluetooth: a pipe of text lines over a UART-like GATT service
 * (the Nordic UART Service). requestTransport() asks the browser's chooser for a device (it must run from a user's tap)
 * and gives the transport a device module's link uses:
 *   connect()         connects, finds the service's RX and TX and turns TX's notifications on; resolves to { service },
 *                     the UUID found, at once with the same while connected
 *   send(line)        writes the line and its LF to RX; resolves when the last write is done
 *   onLine(cb)        cb(line) at every line the device ends with LF (a line may come in several notifications), without
 *                     the LF
 *   dropLine()        forgets a line begun: the bytes that come next start a new one
 *   onDisconnect(cb)  cb() at every disconnect
 *   disconnect()
 */

/* The browser has Web Bluetooth. */
export const hasWebBluetooth = 'bluetooth' in navigator;

/* A write is cut into pieces of this size, which any ATT MTU takes (the default MTU of 23 leaves 20). */
const WRITE_SIZE = 20;

/* uarts: each { service, rx, tx, namePrefix } of a device module: the service the device lists and the name it starts with. */
export async function requestTransport(uarts) {
    const device = await navigator.bluetooth.requestDevice({
        filters: uarts.map((u) => ({ services: [u.service], namePrefix: u.namePrefix })),
    });

    return createTransport(device, uarts);
}

function createTransport(device, uarts) {
    let found = null;               /* what connect() found in this connection, { uart, rx }; null while not connected */
    let lineCb = () => {};
    let text = '';                  /* the bytes of a line not ended yet */
    let decoder = new TextDecoder();

    /* TX's notification: its bytes to the line, which ends at LF (CR is dropped). */
    function notified(event) {
        text += decoder.decode(event.target.value, { stream: true });
        for (let end = text.indexOf('\n'); end >= 0; end = text.indexOf('\n')) {
            const line = text.slice(0, end).replace(/\r$/, '');

            text = text.slice(end + 1);
            if (line !== '') {
                lineCb(line);
            }
        }
    }

    device.addEventListener('gattserverdisconnected', () => {
        found = null;
    });

    return {
        async connect() {
            if (found !== null && device.gatt.connected) {
                return { service: found.uart.service };
            }
            const server = await device.gatt.connect();
            let missed = '';                /* the last failure to find a service, for the error */

            for (const uart of uarts) {
                let service;

                try {
                    service = await server.getPrimaryService(uart.service);
                } catch (e) {
                    missed = [e?.name, e?.message].filter(Boolean).join(' ') || String(e);
                    continue;               /* the device has no such service, or the lookup failed */
                }
                const map = new Map();

                for (const c of await service.getCharacteristics()) {
                    /* the spec's UUIDs are lower case; under Bluefy on iOS all were found and none matched ours */
                    map.set(c.uuid.toLowerCase(), c);
                }
                const rx = map.get(uart.rx);
                const tx = map.get(uart.tx);

                if (!rx || !tx) {
                    throw new Error(`the service has no RX and TX (found: ${[...map.keys()].join(', ') || 'none'})`);
                }
                text = '';
                decoder = new TextDecoder();
                /* addEventListener: Bluefy 3.9 is reported to lack the oncharacteristicvaluechanged property */
                tx.addEventListener('characteristicvaluechanged', notified);
                await tx.startNotifications();
                found = { uart, rx };
                return { service: uart.service };
            }
            throw new Error(`the device has none of the services this app knows${missed ? ` (${missed})` : ''}`);
        },

        async send(line) {
            const { rx } = found;
            const bytes = new TextEncoder().encode(`${line}\n`);

            for (let i = 0; i < bytes.length; i += WRITE_SIZE) {
                const piece = bytes.slice(i, i + WRITE_SIZE);

                if (rx.writeValueWithoutResponse) {
                    await rx.writeValueWithoutResponse(piece);
                } else {
                    await rx.writeValueWithResponse(piece);
                }
            }
        },

        onLine(cb) {
            lineCb = cb;
        },

        dropLine() {
            text = '';
            decoder = new TextDecoder();
        },

        onDisconnect(cb) {
            device.addEventListener('gattserverdisconnected', () => cb());
        },

        disconnect() {
            if (device.gatt.connected) {
                device.gatt.disconnect();
            }
        },
    };
}
