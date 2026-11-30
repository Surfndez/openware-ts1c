/*
 * The Web Bluetooth transport, the only user of navigator.bluetooth. requestTransport() asks the browser's chooser for a
 * device (it must run from a user's tap) and gives the transport a device module's link uses:
 *   connect()         connects and finds the characteristics of the services asked for; resolves to { services,
 *                     characteristics }, the UUIDs found, at once with the same while connected
 *   read(uuid)        resolves to a DataView of the value (long values are read by offset by the browser)
 *   write(uuid, u8a)  a write request; resolves on the device's answer
 *   onDisconnect(cb)  cb() at every disconnect
 *   disconnect()
 */

/* The browser has Web Bluetooth. */
export const hasWebBluetooth = 'bluetooth' in navigator;

/* filters: requestDevice's, each { services: [uuid] }; optionalServices: the other services a module uses. */
export async function requestTransport(filters, optionalServices) {
    const device = await navigator.bluetooth.requestDevice({ filters, optionalServices });
    const services = [...new Set([...filters.flatMap((f) => f.services), ...optionalServices])];

    return createTransport(device, services);
}

function createTransport(device, services) {
    let found = null;               /* what connect() found in this connection; null while not connected */
    let chars = new Map();

    device.addEventListener('gattserverdisconnected', () => {
        found = null;
        chars = new Map();
    });

    return {
        async connect() {
            if (found !== null && device.gatt.connected) {
                return found;
            }
            const server = await device.gatt.connect();
            const got = [];
            const map = new Map();

            for (const uuid of services) {
                let service;

                try {
                    service = await server.getPrimaryService(uuid);
                } catch {
                    continue;               /* the device has no such service */
                }
                got.push(uuid);
                for (const c of await service.getCharacteristics()) {
                    /* the spec's UUIDs are lower case; under Bluefy on iOS all were found and none matched ours */
                    map.set(c.uuid.toLowerCase(), c);
                }
            }
            chars = map;
            found = { services: got, characteristics: [...map.keys()] };
            return found;
        },

        read(uuid) {
            return chars.get(uuid).readValue();
        },

        write(uuid, bytes) {
            return chars.get(uuid).writeValueWithResponse(bytes);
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
