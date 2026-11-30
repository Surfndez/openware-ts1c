/*
 * The TS1C app: the home page (the station's home screen with its controls under it: - and + for the setpoint, the
 * station's encoder; HEAT, its button A; a swipe across the screen for the next or the previous home screen, its B held
 * and the encoder) and the settings pages (its menu on B). A main loop every TICK_MS runs station.js poll() and draws the
 * page on show when it says so. The screen is held on while the iron is linked.
 */

import { createPages } from '../../../src/shell/pages.js';
import { onSwipe } from '../../../src/shell/swipe.js';
import { keepAwake } from '../../../src/shell/wakelock.js';
import { createLink } from '../link.js';
import { createSettings } from '../settings.js';
import { SCREEN_NAMES, createStation } from '../station.js';
import { h } from './dom.js';
import { drawHome } from './home.js';
import { settingsPage, pdPage, versionsPage } from './settings_page.js';
import { H, W, el } from './svg.js';

const TICK_MS = 50;

function homePage(station, settings, openSettings) {
    const panel = el('svg', { class: 'panel', viewBox: `0 0 ${W} ${H}`, role: 'img', 'aria-label': 'Iron' });
    const dots = SCREEN_NAMES.map(() => h('span', { className: 'dot' }));
    const name = h('span', { className: 'name' });
    const sp = h('span', { className: 'sp-value' });
    const heat = h('button', { className: 'heat' });
    const problem = h('p', { className: 'problem' });
    let page = null;
    const act = (fn) => () => {
        fn(performance.now());
        page.render();
    };

    onSwipe(panel, (dir) => act((now) => station.stepScreen(dir, now))());
    heat.onclick = act(() => station.pressHeat());
    page = {
        title: 'TS1C',
        action: h('button', { className: 'settings', textContent: 'Settings', onclick: openSettings }),
        element: h('div', { className: 'home' },
            panel,
            problem,
            h('div', { className: 'screens' }, ...dots, name),
            h('div', { className: 'setpoint' },
                h('button', { className: 'step', textContent: '−', onclick: act((now) => station.stepWork(-1, now)) }),
                h('div', { className: 'sp' }, h('span', { className: 'sp-label', textContent: 'Work Temp' }), sp),
                h('button', { className: 'step', textContent: '+', onclick: act((now) => station.stepWork(1, now)) })),
            heat),
        render() {
            const v = station.view();
            const screen = settings.values.screen;
            const on = station.heatOn();

            drawHome(panel, v, screen);
            problem.textContent = v.st.linked ? '' : [v.st.problem, v.st.step && `${v.st.step}…`].filter(Boolean).join(' · ');
            dots.forEach((d, i) => d.classList.toggle('on', i === screen));
            name.textContent = SCREEN_NAMES[screen];
            sp.textContent = `${settings.shownTemp('workC')}°${settings.values.fahrenheit ? 'F' : 'C'}`;
            heat.textContent = on ? 'TURN HEAT OFF' : 'TURN HEAT ON';
            heat.classList.toggle('on', on);
            heat.setAttribute('aria-pressed', String(on));
            heat.disabled = !v.st.linked;
        },
    };
    return page;
}

/*
 * Mounts the app into container over transport, the settings kept in store; demo: { screen, page } of ?demo, the home
 * screen and the page to open. Returns the unmount.
 */
export function mountApp(container, transport, store, demo = {}) {
    const settings = createSettings(store);

    if (Number.isInteger(demo.screen) && SCREEN_NAMES[demo.screen]) {
        settings.setScreen(demo.screen);
    }
    const link = createLink(transport, () => ({ offS: settings.values.idleS, boostC: settings.values.boostC }));
    const station = createStation(link, settings);
    const pages = createPages(container);
    const pd = pdPage(link);
    const versions = versionsPage(link);
    const settingsList = settingsPage(station, settings, (page) => pages.push(page), pd, versions);
    const home = homePage(station, settings, () => pages.push(settingsList));

    pages.push(home);
    if (demo.page === 'settings' || demo.page === 'pd' || demo.page === 'versions') {
        pages.push(settingsList);
        if (demo.page !== 'settings') {
            pages.push(demo.page === 'pd' ? pd : versions);
        }
    }
    link.start();
    const timer = setInterval(() => {
        const page = pages.top();

        keepAwake(link.state.linked);
        if (station.poll(performance.now(), page === home ? station.animated() : page.animated === true)) {
            page.render();
        }
    }, TICK_MS);

    return () => {
        clearInterval(timer);
        link.stop();
        keepAwake(false);
        pages.destroy();
    };
}
