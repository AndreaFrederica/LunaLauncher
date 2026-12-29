// SPDX-License-Identifier: MPL-2.0
// Serve neo-ui/dist/spa locally and set LUNA_UI_URL. Uses simulated launcher responses.
const { chromium } = require(process.env.PLAYWRIGHT_MODULE || 'playwright');
const assert = require('node:assert/strict');
const fs = require('node:fs'),
    path = require('node:path');
const dir = require('node:os').tmpdir() + '/luna-verified';
fs.mkdirSync(dir, { recursive: true });
(async () => {
    const b = await chromium.launch({ executablePath: process.env.PLAYWRIGHT_CHROMIUM_EXECUTABLE });
    try {
        for (const [shell, theme, size = 1] of [
            ['pcl', 'dark', 500],
            ['pcl', 'dark'],
            ['pcl', 'light'],
            ['neo', 'dark'],
            ['xmcl', 'light'],
        ]) {
            const p = await b.newPage({ locale: 'zh-CN', viewport: { width: 760, height: 420 } });
            p.setDefaultTimeout(8000);
            const errors = [];
            p.on('pageerror', (e) => errors.push(e.message));
            await p.addInitScript(
                ({ shell, theme, size }) => {
                    window.javaScans = 0;
                    window.isTauri = true;
                    let n = 0;
                    window.__TAURI_EVENT_PLUGIN_INTERNALS__ = { unregisterListener() {} };
                    const inst = {
                        id: 'demo',
                        name: 'GTL私货 · 专用测试实例 1.20.1',
                        type: 'OneSix',
                        minecraftVersion: '1.20.1',
                        runtime: { minecraft: '1.20.1' },
                        icon: 'default',
                        group: '',
                        running: false,
                    };
                    const instances = size === 1 ? [inst] : Array.from({ length: size }, (_, i) => ({
                        ...inst, id: 'item-' + i, name: String(i).padStart(3, '0') + (i % 2 ? ' 这是一个非常长的整合包实例名称'.repeat(3) : ''),
                    }));
                    window.__TAURI_INTERNALS__ = {
                        metadata: { currentWindow: { label: 'main' }, currentWebview: { label: 'main' } },
                        transformCallback: () => ++n,
                        unregisterCallback() {},
                        async invoke(cmd, args) {
                            if (cmd === 'get_neo_ui_preferences')
                                return { shell, theme, pclStylePreset: 'luna-neo', animations: false };
                            if (cmd === 'plugin:event|listen') {
                                // Hold event registration until the home screen is usable.
                                if (shell === 'pcl' && theme === 'light' && args.event === 'launcher-event' && window.pendingListeners !== null) {
                                    window.pendingListeners ??= [];
                                    await new Promise(resolve => window.pendingListeners.push(resolve));
                                }
                                return ++n;
                            }
                            if (cmd !== 'launcher_request') return null;
                            const op = args.parameters.operation;
                            if (op === 'java.refresh') window.javaScans++;
                            const data = {
                                'instance.list': instances,
                                'instance.info': inst,
                                'instance.components.list': {
                                    components: [{ id: 'net.minecraft', name: 'Minecraft', version: '1.20.1' }],
                                },
                                'startup.status': { needsSetup: false },
                                'settings.list': [
                                    {
                                        key: 'JavaPath',
                                        value: 'C:/Users/Example/AppData/Roaming/LunaLauncher/java/java-runtime-gamma/bin/java.exe',
                                    },
                                ],
                                'settings.get': { value: true },
                                'runtime.info': { dataRoot: 'D:/Launcher' },
                                'java.refresh': [
                                    {
                                        version: '21.0.1',
                                        architecture: 'x64',
                                        path: 'C:/Java/' + 'LongPath'.repeat(12) + '/bin/java.exe',
                                    },
                                ],
                                'neo.task.list': { tasks: [] },
                                'resource.library-patches': { rules: [] },
                                'instance.icons': { icons: size === 1 ? [] : instances.map(({ id }) => ({
                                    id, dataUrl: 'data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///ywAAAAAAQABAAACAUwAOw==',
                                })) },
                                'instance.changes.subscribe': { subscriptionId: 'a', revision: 0 },
                                'event.poll': { subscriptionId: 'a', events: [] },
                            };
                            return { ok: true, data: data[op] || [] };
                        },
                    };
                },
                { shell, theme, size },
            );
            await p.goto(process.env.LUNA_UI_URL || 'http://127.0.0.1:42719/');
            await p.locator(shell === 'pcl' ? '.pcl-home-instance.active' : '.dashboard-toolbar').first().waitFor();
            if (shell === 'pcl' && theme === 'light') {
                assert.ok(await p.evaluate(() => {
                    const pending = window.pendingListeners || [];
                    window.pendingListeners = null;
                    pending.forEach(resolve => resolve());
                    return pending.length;
                }), 'home screen should be usable while event registration is pending');
            }
            const pause = () => p.waitForTimeout(400);
            if (size > 1) {
                const viewport = p.locator('.pcl-home-instance-groups');
                const rows = viewport.locator('.pcl-home-instance');
                for (const width of [760, 1200, 900]) {
                    await p.setViewportSize({ width, height: 720 });
                    if (width === 900) await p.locator('.pcl-home-instances .pcl-card__title-actions button').nth(2).click();
                    await pause();
                    assert.ok(await rows.count() < 100);
                    for (const fraction of [0, .5, 1]) {
                        await viewport.evaluate((el, f) => el.scrollTop = (el.scrollHeight - el.clientHeight) * f, fraction);
                        await pause();
                        assert.ok(await viewport.evaluate(el => {
                            const bounds = el.getBoundingClientRect();
                            return [...el.querySelectorAll('.pcl-home-instance')].some(row => {
                                const rect = row.getBoundingClientRect();
                                return rect.top >= bounds.top - 1 && rect.bottom <= bounds.bottom + 1;
                            });
                        }), 'no visible item at ' + fraction);
                    }
                    assert.match(await rows.last().innerText(), /499/);
                    assert.ok(await rows.last().locator('.pcl-home-instance__icon-wrap > img').evaluate(img => img.complete && img.naturalWidth > 0));
                    console.log('windowed', width, await rows.count(), 'of', size);
                }
                await rows.last().click();
                await viewport.locator('.pcl-home-instance.active').filter({ hasText: '499' }).waitFor();
                await rows.last().press('Shift+Tab');
                await pause();
                assert.equal(await rows.count(), size);
                assert.deepEqual(errors, []);
                await p.close();
                continue;
            }
            const snap = async (name) => {
                await pause();
                await p.screenshot({ path: path.join(dir, shell + '-' + theme + '-' + name + '.png') });
            };
            async function fits(selector) {
                let result = await p
                    .locator(selector)
                    .evaluateAll((items) =>
                        items
                            .filter((el) => el.clientWidth > 0)
                            .map((el) => [el.className, el.scrollWidth - el.clientWidth]),
                    );
                assert.ok(result.length, selector);
                assert.deepEqual(
                    result.filter(([, overflow]) => overflow > 2),
                    [],
                );
            }
            if (shell === 'pcl') {
                assert.equal(await p.locator('.pcl-setup-page, .pcl-instance-page, .pcl-tools-page, .pcl-instance-select, .pcl-download-view').count(), 0);
                await p.locator('.pcl-home-instances .pcl-card__title-actions button').first().click();
                await p.locator('.pcl-batch-actions button').nth(2).waitFor();
                await p.locator('.pcl-instance-select__head button').first().click();
                const tab = async (index) => {
                    await p.locator('.system-bar-pcl-tabs button').nth(index).click();
                    await pause();
                };
                const section = async (text) => {
                    await p.locator('.pcl-page-nav__item:visible').filter({ hasText: text }).first().click();
                    await pause();
                };
                for (const width of [760, 900, 1200]) {
                    await p.setViewportSize({ width, height: width === 760 ? 420 : width === 1200 ? 826 : 720 });
                    await pause();
                    assert.ok(
                        await p
                            .locator('.system-bar-pcl-tabs button > span:last-child')
                            .evaluateAll(
                                (items) =>
                                    items.length === 5 &&
                                    items.every((el) => el.getBoundingClientRect().height <= 20),
                            ),
                    );
                    await tab(1);
                    if (width === 760) assert.equal(await p.evaluate(() => window.javaScans), 0);
                    for (const [page, selector, id] of [
                        ['启动日志', '.pcl-live-log .pcl-card__title', 'log'],
                        ['模组', '.pcl-resource-toolbar', 'mods'],
                        ['启动选项', '.pcl-form-row', 'options'],
                        ['Java', '.pcl-java-panel', 'java'],
                    ]) {
                        await section(page);
                        await fits(selector);
                        if (width === 760 || id === 'java') await snap(id + width);
                    }
                    if (width === 760) {
                        assert.equal(await p.evaluate(() => window.javaScans), 1);
                        const title = p
                            .locator('.pcl-java-panel .pcl-card__title-text[role=button]:visible')
                            .first();
                        await title.focus();
                        assert.ok(await title.evaluate((e) => document.activeElement === e));
                        await title.press('Enter');
                        await pause();
                        assert.equal(await title.getAttribute('aria-expanded'), 'true');
                        await title.press('Space');
                        await pause();
                        assert.equal(await title.getAttribute('aria-expanded'), 'false');
                        assert.ok(await p.locator('.pcl-java-panel:visible .pcl-card__collapse[inert]').count());
                        await tab(4);
                        await p.locator('.pcl-tools-page:visible').waitFor();
                        await tab(1);
                        await p.locator('.pcl-java-panel:visible').waitFor();
                        assert.equal(await p.evaluate(() => window.javaScans), 1);
                        await tab(3);
                        await section('个性化');
                        const control = p.locator('.pcl-select__control:visible:enabled').first();
                        await control.focus();
                        await control.press('Enter');
                        await pause();
                        const menu = p.locator('.pcl-select__menu');
                        const box = await menu.boundingBox();
                        assert.ok(box && box.y >= 0 && box.y + box.height <= 420);
                        await control.press('ArrowDown');
                        assert.equal(await menu.locator('.active').count(), 1);
                        await control.press('Escape');
                        await pause();
                        assert.equal(await menu.count(), 0);
                        assert.deepEqual(
                            await p.evaluate(() =>
                                [...document.querySelectorAll('button')]
                                    .filter(
                                        (e) => e.clientWidth && !e.innerText.trim() && !e.title && !e.ariaLabel,
                                    )
                                    .map((e) => e.className)
                                    .slice(0, 3),
                            ),
                            [],
                        );
                        await tab(2);
                        await snap('error');
                        const contrast = await p.locator('.neo-error-details').evaluate((el) => {
                            const ctx = document.createElement('canvas').getContext('2d');
                            function luminance(color) {
                                ctx.fillStyle = color;
                                ctx.fillRect(0, 0, 1, 1);
                                return [...ctx.getImageData(0, 0, 1, 1).data].slice(0, 3).reduce((sum, c, i) => {
                                    const s = c / 255;
                                    return (
                                        sum +
                                        [0.2126, 0.7152, 0.0722][i] *
                                            (s <= 0.04045 ? s / 12.92 : ((s + 0.055) / 1.055) ** 2.4)
                                    );
                                }, 0);
                            }
                            const bg = luminance(getComputedStyle(el).backgroundColor),
                                fg = luminance(getComputedStyle(el).color);
                            return (Math.max(bg, fg) + 0.05) / (Math.min(bg, fg) + 0.05);
                        });
                        console.log(theme, 'error contrast', contrast);
                        assert.ok(contrast >= 4.5);
                        await section('下载管理');
                        await p.locator('.pcl-download-manager__head-actions button').last().click();
                        await pause();
                        assert.equal(await p.locator('.pcl-download-manager:visible').count(), 0);
                    }
                }
            } else {
                await snap('library');
                await fits('.dashboard-toolbar');
                if (theme === 'light') {
                    for (const icon of ['.dashboard-actions .q-btn--flat', '.dashboard-search .q-field__prepend']) {
                        assert.equal(await p.locator(icon).first().evaluate(el => getComputedStyle(el).color), 'rgb(71, 85, 105)');
                    }
                }
                assert.ok(
                    await p
                        .locator('.dashboard-toolbar .q-btn')
                        .evaluateAll((btns) => btns.length > 0 && btns.every((btn) => btn.clientHeight < 50)),
                );
            }
            assert.deepEqual(errors, []);
            console.log('PASS', shell, theme);
            await p.close();
        }
    } finally {
        await b.close();
    }
})().catch((e) => {
    console.error(e);
    process.exitCode = 1;
});
