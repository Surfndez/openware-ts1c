/*
 * The device modules the app knows. Each is { id, name, uart, demos, mount(container, transport), unmount(),
 * demo(container, params) }: uart is { service, rx, tx, namePrefix }, the Nordic UART Service its devices serve and the
 * name they advertise with (the chooser's filter), demos the [{ state, label }] the connect screen links as
 * ?demo=<state>, mount() takes over the container with a connected transport (shell/webble.js), demo() shows a fake
 * device for ?demo=<state> and returns false for a state it does not know.
 */

import ts1c from './ts1c/index.js';

export const devices = [ts1c];
