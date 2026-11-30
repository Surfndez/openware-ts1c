/*
 * The shell: the screen before a device is linked (Connect, or the line that this browser has no Web Bluetooth), the
 * browser's device chooser for the services of every registered device module, and the hand-over of the chosen device
 * to the module whose service it has. With ?demo=<state> a module that knows the state shows it with a fake device.
 */

import { devices } from '../../devices/index.js';
import { hasWebBluetooth, requestTransport } from './webble.js';

const root = document.getElementById('app');
const params = new URLSearchParams(location.search);
let mounted = null;

function connectScreen() {
    const screen = document.createElement('section');
    const title = document.createElement('h1');
    const note = document.createElement('p');
    const status = document.createElement('p');

    screen.className = 'connect';
    title.textContent = 'OpenWare';
    note.textContent = devices.map((d) => d.name).join(', ');
    status.className = 'status';
    screen.append(title, note);
    if (!hasWebBluetooth) {
        status.textContent = 'This browser has no Web Bluetooth: use Chrome on Android or Bluefy on iPhone.';
        screen.append(status);
        root.replaceChildren(screen);
        return;
    }
    const button = document.createElement('button');

    button.className = 'primary';
    button.textContent = 'Connect';
    button.addEventListener('click', async () => {
        status.textContent = '';
        try {
            const transport = await requestTransport(
                devices.flatMap((d) => d.services.map((s) => ({ services: [s] }))),
                devices.flatMap((d) => d.optionalServices),
            );

            status.textContent = 'Connecting…';
            const found = await transport.connect();
            const device = devices.find((d) => d.services.some((s) => found.services.includes(s)));

            if (!device) {
                transport.disconnect();
                status.textContent = 'This device has none of the services this app knows.';
                return;
            }
            mounted = device;
            device.mount(root, transport);
        } catch (e) {
            status.textContent = e.message;
        }
    });
    screen.append(button, status);
    root.replaceChildren(screen);
}

/* The page goes away: the module lets its device go at once rather than when the link times out. */
window.addEventListener('pagehide', () => {
    mounted?.unmount();
    mounted = null;
});
window.addEventListener('pageshow', (e) => {
    if (e.persisted) {
        connectScreen();
    }
});

if (params.has('demo')) {
    mounted = devices.find((d) => d.demo(root, params)) ?? null;
}
if (mounted === null) {
    connectScreen();
}
