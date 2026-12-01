/*
 * The station's menu as a phone list (fw/app/ui_station.c): Work Temp, Boost Temp, Idle Time (here the iron's off time,
 * settings.js), Temp Unit, Temp Step, Screen, and the PD and Versions pages of the iron. A change takes effect at once as the station's encoder
 * step does (station.js); the iron's side goes to it 0.5 s after the last change.
 */

import {
    PDW, TEL, PD_STATE, PD_STATE_NAMES, PDW_PDOS, formatMilli, formatPdo, formatVersion, pdBudgetOf,
} from '../protocol.js';
import { idleText } from '../settings.js';
import { SCREEN_NAMES } from '../station.js';
import { h } from './dom.js';

const now = () => performance.now();

/* A row: the label, then the controls. */
function row(label, ...controls) {
    return h('li', {}, h('span', { className: 'label', textContent: label }), ...controls);
}

/* A value with - and + either side; step(dir) changes it. */
function stepper(step, value) {
    const button = (text, dir) => h('button', { className: 'small', textContent: text, onclick: () => step(dir) });

    return [button('−', -1), value, button('+', 1)];
}

/* Two choices; pick(i) takes one, render() marks the one in force by on(). */
function segmented(names, pick) {
    const buttons = names.map((name, i) => h('button', { textContent: name, onclick: () => pick(i) }));

    return {
        element: h('span', { className: 'seg' }, ...buttons),
        render(on) {
            buttons.forEach((b, i) => b.setAttribute('aria-pressed', String(i === on)));
        },
    };
}

/* The settings page; open(page) shows the PD or Versions page over it. */
export function settingsPage(station, settings, open, pdPage, versionsPage) {
    const v = settings.values;
    const value = () => h('span', { className: 'value' });
    const work = value();
    const boost = value();
    const idle = value();
    const step = value();
    let page = null;
    const render = () => page.render();
    const edit = (fn) => (dir) => {
        fn(dir, now());
        render();
    };
    const unit = segmented(['°C', '°F'], (i) => {
        station.setFahrenheit(i === 1, now());
        render();
    });
    const screen = h('select', {
        onchange: () => {
            station.setScreen(Number(screen.value), now());
            render();
        },
    }, ...SCREEN_NAMES.map((name, i) => h('option', { value: String(i), textContent: name })));
    const link = (label, target) => h('li', { className: 'link', onclick: () => open(target) },
        h('span', { className: 'label', textContent: label }), h('span', { className: 'chev', textContent: '›' }));

    const list = h('ul', { className: 'list' },
        row('Work Temp', ...stepper(edit(station.editWork), work)),
        row('Boost Temp', ...stepper(edit(station.editBoost), boost)),
        row('Idle Time', ...stepper(edit(station.editIdle), idle)),
        row('Temp Unit', unit.element),
        row('Temp Step', ...stepper(edit(station.editStep), step)),
        row('Screen', screen),
        link('PD', pdPage),
        link('Versions', versionsPage));

    page = {
        title: 'Settings',
        element: list,
        render() {
            const u = v.fahrenheit ? '°F' : '°C';

            work.textContent = `${settings.shownTemp('workC')}${u}`;
            boost.textContent = `${settings.shownTemp('boostC')}${u}`;
            idle.textContent = idleText(v.idleS);
            step.textContent = `${v.step}${u}`;
            unit.render(v.fahrenheit ? 1 : 0);
            screen.value = String(v.screen);
        },
    };
    return page;
}

/* A list of label and value rows. */
function facts(rows) {
    return h('ul', { className: 'list facts' }, ...rows.map(([label, value]) => row(label,
        typeof value === 'string' ? h('span', { className: 'value', textContent: value }) : value)));
}

/*
 * The iron's PD page (the station's PD page on the iron's view): the state of its USB-C power source, the CC taken with
 * its Type-C current, the PD revision of the caps, the contract and the iron's input budget (or the request on its way),
 * the source's PDOs, the longest service of the PD interrupt. Without a link NO LINK, without a snapshot yet NO DATA.
 */
export function pdPage(link) {
    const element = h('div', { className: 'pd' });

    return {
        title: 'Iron PD',
        element,
        animated: true,
        render() {
            const ls = link.state;

            if (!ls.linked || !ls.pdValid) {
                element.replaceChildren(h('p', { className: 'empty', textContent: ls.linked ? 'NO DATA' : 'NO LINK' }));
                return;
            }
            const w = ls.pd;
            const bc = w[PDW.BC_LVL] !== 0 ? ` ${['', 'USB', '1.5A', '3A'][w[PDW.BC_LVL] & 3]}` : '';
            let contract = '---';

            if (w[PDW.CONTRACT_MV] !== 0) {
                const budget = pdBudgetOf(w[PDW.CONTRACT_MA]);

                contract = `${formatMilli(w[PDW.CONTRACT_MV])}V ${formatMilli(w[PDW.CONTRACT_MA])}A`
                    + (budget !== 0 ? ` in ${formatMilli(budget)}A` : '');
            } else if (w[PDW.STATE] === PD_STATE.NEGOTIATING && w[PDW.REQ_MV] !== 0) {
                contract = `req ${formatMilli(w[PDW.REQ_MV])}V ${formatMilli(w[PDW.REQ_MA])}A`;
            }
            const pdos = h('span', { className: 'pdos' }, ...Array.from(
                w.subarray(PDW.PDO, PDW.PDO + Math.min(w[PDW.PDO_COUNT], PDW_PDOS)),
                (pdo) => h('span', { className: 'pdo', textContent: formatPdo(pdo) })));

            element.replaceChildren(facts([
                ['State', PD_STATE_NAMES[w[PDW.STATE]] ?? String(w[PDW.STATE])],
                ['CC', w[PDW.CC] !== 0 ? `CC${w[PDW.CC]}${bc}` : '---'],
                ['Revision', w[PDW.REV] !== 0 ? `PD${w[PDW.REV]}` : '---'],
                ['Contract', contract],
                ['Source', w[PDW.PDO_COUNT] !== 0 ? pdos : '---'],
                ['Longest service', `${w[PDW.LONGEST_US]} us`],
            ]));
        },
    };
}

/* Versions: the iron's firmware, -- without a link. */
export function versionsPage(link) {
    const element = h('div');

    return {
        title: 'Versions',
        element,
        render() {
            const ls = link.state;

            element.replaceChildren(facts([['Iron firmware', ls.linked ? formatVersion(ls.tel[TEL.VERSION]) : '--']]));
        },
    };
}
