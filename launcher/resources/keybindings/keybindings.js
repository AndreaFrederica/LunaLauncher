// SPDX-License-Identifier: GPL-3.0-only
// JSRT module for the instance key bindings editor.
(() => {
    const bindingPattern = /^key_(.+?):((-?\d+|key\.(?:keyboard|mouse)\.[\w.]+|scancode\.\d+)(?::[A-Z][A-Z_]*(?::(?:-?\d+)?)?)?)$/;
    const controlPattern = /^luna-keybinding:([a-f0-9]{64}):(\d+)$/;
    const vanillaActions = new Set([
        'attack', 'use', 'forward', 'left', 'back', 'right', 'jump', 'sneak', 'sprint', 'drop', 'inventory', 'chat',
        'playerlist', 'pickItem', 'command', 'socialInteractions', 'screenshot', 'togglePerspective', 'smoothCamera',
        'fullscreen', 'spectatorOutlines', 'swapHands', 'saveToolbarActivator', 'loadToolbarActivator', 'advancements',
        'swapOffhand', 'toggleGui', 'toggleNarrator', 'quickActions', 'spectatorHotbar', 'friends',
    ]);
    // These bindings are registered without matching language entries.
    const fallbackLabels = {
        'flare.key.start_sampling': ['Start Sampling', '开始采样'],
        'flare.key.stop_sampling': ['Stop Sampling', '停止采样'],
        'flare.key.start_client_sampling': ['Start Client Sampling', '开始客户端采样'],
        'flare.key.stop_client_sampling': ['Stop Client Sampling', '停止客户端采样'],
        'flare.key.open_tick_tracking_menu': ['Open Tick Tracking Menu', '打开刻追踪菜单'],
        'key.neofontrender.emojiTest': ['Open Emoji Test', '打开表情测试界面'],
    };
    const translationAliases = new Map([
        ['key.neenergistics.ingredient.switch', 'key.neenergistics.recipe.ingredient.change'],
    ]);
    let optionsPath;
    let options;

    function compareLanguage(a, b, locale) {
        const family = locale.split('_', 1)[0];
        const rank = language => {
            if (language === locale) return 3;
            if (language === 'en_us') return 2;
            return language.split('_', 1)[0] === family ? 1 : 0;
        };
        return rank(a) - rank(b) || (a < b ? 1 : a > b ? -1 : 0);
    }

    function translationsFor(locale, ids, resourcePacks) {
        const names = new Map();
        for (const entry of launcher.fs.readModLanguages(locale, [...ids], resourcePacks) || []) {
            let translations;
            try {
                translations = JSON.parse(entry.text);
            } catch {
                continue;
            }
            if (!translations || typeof translations !== 'object') continue;
            for (const [id, text] of Object.entries(translations)) {
                const previous = names.get(id);
                if (!previous || compareLanguage(entry.language, previous.language, locale) >= 0) {
                    names.set(id, { text, namespace: entry.namespace, language: entry.language });
                }
            }
        }
        return names;
    }

    function groupFor(id, namespace) {
        const action = id.startsWith('key.') ? id.slice(4) : '';
        if (vanillaActions.has(action) || /^hotbar\.[1-9]$/.test(action) || action.startsWith('debug.')) return 'minecraft';
        if (namespace) return namespace;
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
        const locale = /^[a-z]{2,3}(?:_[a-z0-9]{2,8})*$/.test(gameLocale || '') ? gameLocale : (chinese ? 'zh_cn' : 'en_us');
        let resourcePacks = [];
        try {
            const savedPacks = JSON.parse(options.lines.find(line => line.startsWith('resourcePacks:'))?.slice('resourcePacks:'.length) || '[]');
            if (Array.isArray(savedPacks)) resourcePacks = savedPacks;
        } catch {
            // An invalid pack list should not hide the saved bindings.
        }
        const ids = new Set(entries.map(entry => entry.name));
        for (const [id, alias] of translationAliases) {
            if (ids.has(id)) ids.add(alias);
        }
        const names = translationsFor(locale, ids, resourcePacks);
        for (const entry of entries) {
            const exact = names.get(entry.name);
            const alias = names.get(translationAliases.get(entry.name));
            const translation = alias && (!exact || compareLanguage(alias.language, exact.language, locale) > 0) ? alias : exact;
            panel.controls.push({
                id: 'luna-keybinding:' + options.revision + ':' + entry.index,
                type: 'input',
                label: translation?.text || fallbackLabels[entry.name]?.[locale === 'zh_cn' ? 1 : 0] || entry.name,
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
