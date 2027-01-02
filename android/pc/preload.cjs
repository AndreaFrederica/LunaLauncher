// SPDX-License-Identifier: MPL-2.0
const { contextBridge, ipcRenderer } = require('electron');
const run = (...args) => ipcRenderer.invoke('link', ...args);
if (location.protocol === 'luna:') {
    const listeners = new Map(),
        callbacks = new Map();
    let next = 0;
    ipcRenderer.on('event', (_, [event, payload]) => {
        for (const [id, l] of listeners)
            if (event === l.event) callbacks.get(l.handler)?.({ id, event, payload });
    });
    contextBridge.exposeInMainWorld('isTauri', true);
    contextBridge.exposeInMainWorld('__TAURI_EVENT_PLUGIN_INTERNALS__', {
        unregisterListener: (_, id) => listeners.delete(id),
    });
    contextBridge.exposeInMainWorld('__TAURI_INTERNALS__', {
        metadata: {
            currentWindow: { label: 'main' },
            currentWebview: { label: 'main', windowLabel: 'main' },
        },
        transformCallback(fn, once) {
            const id = ++next;
            callbacks.set(
                id,
                once
                    ? (value) => {
                          callbacks.delete(id);
                          fn(value);
                      }
                    : fn,
            );
            return id;
        },
        unregisterCallback: (id) => callbacks.delete(id),
        convertFileSrc: () => '',
        async invoke(cmd, args = {}) {
            if (cmd === 'plugin:event|emit') {
                for (const [id, l] of listeners)
                    if (l.event === args.event) callbacks.get(l.handler)?.({ ...args, id });
                return;
            }
            if (cmd === 'plugin:event|listen') {
                listeners.set(++next, args);
                return next;
            }
            if (cmd === 'plugin:event|unlisten') return listeners.delete(args.eventId);
            return run('invoke', cmd, args);
        },
    });
} else {
    contextBridge.exposeInMainWorld('link', {
        run,
        listen: (fn) => ipcRenderer.on('update', (_, type, data) => fn(type, data)),
    });
}
