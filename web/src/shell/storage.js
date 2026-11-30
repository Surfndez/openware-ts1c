/*
 * Stores of a device module's settings: { load(key) -> object or null, save(key, object) }. localStore keeps them in the
 * browser's localStorage as JSON, under the module's own keys; memoryStore() keeps them in memory for a demo, which must
 * not change the real settings.
 */

export const localStore = {
    load(key) {
        try {
            return JSON.parse(localStorage.getItem(key));
        } catch {
            return null;
        }
    },
    save(key, value) {
        localStorage.setItem(key, JSON.stringify(value));
    },
};

export function memoryStore() {
    const kept = new Map();

    return {
        load: (key) => (kept.has(key) ? JSON.parse(kept.get(key)) : null),
        save: (key, value) => kept.set(key, JSON.stringify(value)),
    };
}
