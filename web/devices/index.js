/*
 * The device modules the app knows. Each is { id, name, services, optionalServices, mount(container, transport),
 * unmount(), demo(container, params) }: services are the ones its devices advertise (the chooser's filters), mount()
 * takes over the container with a connected transport (shell/webble.js), demo() shows a fake device for ?demo=<state>
 * and returns false for a state it does not know.
 */

import ts1c from './ts1c/index.js';

export const devices = [ts1c];
