// SPDX-License-Identifier: GPL-3.0-only
// JSRT module for the instance key bindings editor.
(() => {
    const bindingPattern = /^key_(.+?):((-?\d+|key\.(?:keyboard|mouse)\.[\w.]+|scancode\.\d+)(?::[A-Z][A-Z_]*:?)?)$/;
    const controlPattern = /^luna-keybinding:([a-f0-9]{64}):(\d+)$/;
    const vanillaActions = new Set([
        'attack', 'use', 'forward', 'left', 'back', 'right', 'jump', 'sneak', 'sprint', 'drop', 'inventory', 'chat',
        'playerlist', 'pickItem', 'command', 'socialInteractions', 'screenshot', 'togglePerspective', 'smoothCamera',
        'fullscreen', 'spectatorOutlines', 'swapHands', 'saveToolbarActivator', 'loadToolbarActivator', 'advancements',
        'swapOffhand', 'toggleGui', 'toggleNarrator', 'quickActions', 'spectatorHotbar', 'friends',
    ]);
    let optionsPath;
    let options;

    function translationsFor(locale, ids) {
        const english = new Map();
        const localized = new Map();
        for (const entry of launcher.fs.readModLanguages(locale, [...ids]) || []) {
            const table = entry.language === 'en_us' ? english : localized;
            if (entry.format === 'json') {
                let translations;
                try {
                    translations = JSON.parse(entry.text);
                } catch {
                    continue;
                }
                if (!translations || typeof translations !== 'object') continue;
                for (const id of ids) {
                    if (typeof translations[id] === 'string') table.set(id, { text: translations[id], namespace: entry.namespace });
                }
            } else {
                for (const line of entry.text.split(/\r?\n/)) {
                    const separator = line.indexOf('=');
                    if (separator < 1 || line.startsWith('#')) continue;
                    const id = line.slice(0, separator);
                    if (ids.has(id)) table.set(id, { text: line.slice(separator + 1), namespace: entry.namespace });
                }
            }
        }
        return new Map([...english, ...localized]);
    }

    function groupFor(id, namespace) {
        if (namespace) return namespace;
        const action = id.startsWith('key.') ? id.slice(4) : '';
        if (vanillaActions.has(action) || /^hotbar\.[1-9]$/.test(action) || action.startsWith('debug.')) return 'minecraft';
        return /^(?:key\.)?([a-z0-9_-]+)[.:]/i.exec(id)?.[1] || '';
    }

    globalThis.getTabs = (_state, context) => {
        const chinese = /^zh(?:[_-]|$)/i.test(context.languageId || '');
        const title = chinese ? '按键绑定' : 'Key Bindings';
        const panel = { title, view: 'keybindings', controls: [] };
        if (!launcher.fs.readTextLines || !launcher.fs.replaceLineSuffix || !launcher.fs.readModLanguages) {
            panel.controls.push({ type: 'label', label: chinese ? '此模块需要支持按键编辑的 Neo UI 版本。' : 'This panel requires a Neo UI build with key binding support.' });
            return panel;
        }
        optionsPath = context.gameRoot + '/options.txt';
        options = launcher.fs.readTextLines(optionsPath);
        const entries = [];
        for (const [index, line] of (options?.lines || []).entries()) {
            const match = bindingPattern.exec(line);
            if (match) entries.push({ index, name: match[1], value: match[2] });
        }
        if (!entries.length) {
            panel.controls.push({ type: 'label', label: chinese ? '暂无已保存的按键。请先启动游戏并保存控制设置。' : 'No saved bindings. Launch the game and save its controls first.' });
            return panel;
        }

        const gameLocale = options.lines.find(line => line.startsWith('lang:'))?.slice(5).trim().toLowerCase();
        const locale = /^[a-z]{2,3}_[a-z]{2}$/.test(gameLocale || '') ? gameLocale : (chinese ? 'zh_cn' : 'en_us');
        const names = translationsFor(locale, new Set(entries.map(entry => entry.name)));
        for (const entry of entries) {
            const translation = names.get(entry.name);
            panel.controls.push({
                id: 'luna-keybinding:' + options.revision + ':' + entry.index,
                type: 'input',
                label: translation?.text || entry.name,
                bindingId: entry.name,
                bindingGroup: groupFor(entry.name, translation?.namespace),
                description: entry.name + ' · options.txt:' + (entry.index + 1),
                default: entry.value,
                action: 'lunaWriteKeybinding',
            });
        }
        return panel;
    };

    globalThis.lunaWriteKeybinding = ({ controlId, value }) => {
        const control = controlPattern.exec(controlId);
        if (!control || !options || control[1] !== options.revision) {
            throw new Error('Bindings changed on disk. Refresh the panel and try again.');
        }
        const line = Number(control[2]);
        const previous = bindingPattern.exec(options.lines[line] || '');
        const next = bindingPattern.exec('key_binding:' + String(value).trim());
        if (!previous || !next || next[1] !== 'binding' || /^-?\d+$/.test(previous[3]) !== /^-?\d+$/.test(next[3])) {
            throw new Error('Enter a key in the same format as the saved binding.');
        }
        if (!launcher.fs.replaceLineSuffix(optionsPath, options.revision, line, ':' + previous[2], ':' + next[2])) {
            throw new Error('Could not update options.txt. Close the game or refresh the panel.');
        }
        return { action: 'reloadTabs' };
    };
})();
