/*
 * The shell: the screen before a device is linked (Connect, or the line that this browser has no Web Bluetooth; the links
 * to the modules' demos; what a browser needs for Web Bluetooth), the
 * browser's device chooser for the UART service and name of every registered device module, and the hand-over of the chosen device
 * to the module whose service it has. With ?demo=<state> a module that knows the state shows it with a fake device.
 */

import { devices } from '../../devices/index.js';
import { hasWebBluetooth, requestTransport } from './webble.js';

const root = document.getElementById('app');
const params = new URLSearchParams(location.search);
let mounted = null;

const BLUEFY_URL = 'https://apps.apple.com/app/bluefy-web-ble-browser/id1492822055';

/* What to install or turn on for Web Bluetooth, in short (README, «Where it runs»). */
function help() {
    const list = document.createElement('ul');
    const code = (text) => {
        const c = document.createElement('code');

        c.textContent = text;
        return c;
    };
    const item = (who, ...parts) => {
        const li = document.createElement('li');
        const b = document.createElement('b');

        b.textContent = `${who}: `;
        li.append(b, ...parts);
        list.append(li);
    };
    const bluefy = document.createElement('a');

    bluefy.href = BLUEFY_URL;
    bluefy.textContent = 'Bluefy';
    list.className = 'help';
    item('iPhone, iPad', 'install ', bluefy, ' and open this page in it');
    item('Android', 'Chrome');
    item('Windows, Mac', 'Chrome or Edge; on a Mac allow the browser Bluetooth in System Settings → Privacy & Security → Bluetooth');
    item('Brave', 'turn on ', code('brave://flags/#brave-web-bluetooth-api'));
    item('Linux', 'Chrome with ', code('chrome://flags/#enable-experimental-web-platform-features'));
    return list;
}

/* Links to every module's demo states: the app on a fake device, to look at it without one. */
function demoLinks() {
    const p = document.createElement('p');

    p.className = 'demos';
    p.append('Demo without a device: ');
    devices.flatMap((d) => d.demos).forEach(({ state, label }, i) => {
        const a = document.createElement('a');

        a.href = `?demo=${encodeURIComponent(state)}`;
        a.textContent = label;
        p.append(i > 0 ? ' · ' : '', a);
    });
    return p;
}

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
        status.textContent = 'This browser has no Web Bluetooth.';
        screen.append(status, demoLinks(), help());
        root.replaceChildren(screen);
        return;
    }
    const button = document.createElement('button');

    button.className = 'primary';
    button.textContent = 'Connect';
    button.addEventListener('click', async () => {
        let transport = null;

        status.textContent = '';
        try {
            transport = await requestTransport(devices.map((d) => d.uart));

            status.textContent = 'Connecting…';
            const found = await transport.connect();
            const device = devices.find((d) => d.uart.service === found.service);

            mounted = device;
            device.mount(root, transport);
        } catch (e) {
            transport?.disconnect();    /* a link left up keeps the device from advertising */
            status.textContent = e.message;
        }
    });
    screen.append(button, status, demoLinks(), help());
    root.replaceChildren(screen);
}

/* The page goes away: the module lets its device go at once rather than when the link times out. */
window.addEventListener('pagehide', () => {
    mounted?.unmount();
    mounted = null;
});

/* The page as its address says: the demo of ?demo=<state>, else the connect screen. */
function start() {
    mounted = params.has('demo') ? devices.find((d) => d.demo(root, params)) ?? null : null;
    if (mounted === null) {
        connectScreen();
    }
}

/* Back from the back/forward cache: pagehide let the device or the demo go, so the page starts again. */
window.addEventListener('pageshow', (e) => {
    if (e.persisted) {
        start();
    }
});

start();
