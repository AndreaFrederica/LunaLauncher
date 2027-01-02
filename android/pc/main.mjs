// SPDX-License-Identifier: MPL-2.0
import { app, BrowserWindow, ipcMain, protocol, net, dialog, Menu } from 'electron';
import { join, resolve, sep, basename } from 'node:path';
import { pathToFileURL } from 'node:url';
import { existsSync } from 'node:fs';
import { devices, Link } from './link.mjs';
import { channel, jpegFrames, transfer, launcherFile } from './wire.mjs';

const root = import.meta.dirname;
const spa = existsSync(join(root, 'spa')) ? join(root, 'spa') : resolve(root, '../../neo-ui/dist/spa');
protocol.registerSchemesAsPrivileged([
    {
        scheme: 'luna',
        privileges: { standard: true, secure: true, supportFetchAPI: true, corsEnabled: true },
    },
]);
let hub, neo, game, link, current, video, watch, closing;
const update = (win, type, data) => {
    if (win && !win.isDestroyed()) win.webContents.send('update', type, data);
};
function create(title, width, height) {
    const w = new BrowserWindow({
        title,
        width,
        height,
        minWidth: 640,
        minHeight: 420,
        backgroundColor: '#101522',
        webPreferences: {
            preload: join(root, 'preload.cjs'),
            contextIsolation: true,
            sandbox: true,
            nodeIntegration: false,
        },
    });
    w.webContents.setWindowOpenHandler(() => ({ action: 'deny' }));
    w.webContents.on('will-navigate', (e) => e.preventDefault());
    return w;
}
function showNeo() {
    if (neo) return neo.focus();
    neo = create('Luna · ' + link.serial, 1280, 810);
    neo.on('closed', () => (neo = null));
    neo.webContents.setUserAgent(
        'Mozilla/5.0 (Linux; Android 13; Tablet) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/142.0.0.0 Safari/537.36',
    );
    neo.loadURL('luna://app/index.html');
}
function gameOp(l, target, op, args = {}, options = {}) {
    return channel(
        l.port,
        { ...args, op, instance: target.instance, pid: target.pid },
        { signal: l.signal, ...options },
    );
}
async function streamAudio(l, target, w, signal) {
    while (!signal.aborted) {
        try {
            await gameOp(
                l,
                target,
                'audio',
                {},
                {
                    signal,
                    ready: (h) => {
                        if (h.format !== 's16le' || h.channels !== 2 || h.rate !== 48000)
                            throw Error('不支持的音频格式');
                    },
                    data: (b) => update(w, 'audio', b),
                },
            );
        } catch {}
        if (signal.aborted) return;
        update(w, 'audio-wait');
        await new Promise((resolve) => setTimeout(resolve, 2000));
    }
}
function showGame() {
    if (!current) throw Error('请先启动游戏');
    if (game) return game.focus();
    const l = link,
        target = current,
        w = (game = create('Luna Play · ' + target.id, 1120, 640));
    const controller = (video = new AbortController());
    const signal = AbortSignal.any([l.signal, controller.signal]);
    w.on('closed', () => {
        controller.abort();
        game = null;
    });
    w.loadFile(join(root, 'play.html'))
        .then(async () => {
            if (signal.aborted) return;
            void streamAudio(l, target, w, signal);
            let polling = false;
            const poll = setInterval(async () => {
                if (polling) return;
                polling = true;
                try {
                    update(w, 'state', await gameOp(l, target, 'state', {}, { signal }));
                } catch {
                } finally {
                    polling = false;
                }
            }, 450);
            signal.addEventListener('abort', () => clearInterval(poll), { once: true });
            while (!signal.aborted) {
                try {
                    await gameOp(
                        l,
                        target,
                        'video',
                        { fps: 12 },
                        { signal, data: jpegFrames((b) => update(w, 'frame', b)) },
                    );
                } catch {}
                if (!signal.aborted) {
                    update(w, 'wait');
                    await new Promise((resolve) => setTimeout(resolve, 1200));
                }
            }
        })
        .catch(() => {});
}
async function disconnect(reason) {
    const old = link;
    link = null;
    clearInterval(watch);
    current = null;
    video?.abort();
    game?.destroy();
    neo?.destroy();
    update(hub, 'offline', reason);
    await old?.close();
}
async function connect(serial) {
    const available = await devices();
    if (link || !available.includes(serial)) throw Error('请选择可用的设备');
    const lost = (msg) => {
        if (link === l) void disconnect(msg);
    };
    const l = (link = new Link(
        serial,
        (event) => {
            if (link === l) neo?.webContents.send('event', event);
        },
        lost,
    ));
    try {
        await l.open();
        const list = await l.call('instance.list');
        l.signal.throwIfAborted();
        showNeo();
        let busy = false;
        watch = setInterval(async () => {
            if (busy) return;
            busy = true;
            try {
                const instances = await l.call('instance.list');
                const active = instances.find((i) => i.running);
                const pid = active
                    ? Number(await l.adb('shell', 'pidof', 'org.lunalauncher.neo:game').catch(() => 0))
                    : 0;
                if (link !== l) return;
                update(
                    hub,
                    'instances',
                    instances.map((i) => i.id),
                );
                if (current && (!pid || current.pid !== pid || current.id !== active.id)) {
                    game?.destroy();
                    current = null;
                    update(hub, 'game', null);
                }
                if (pid && !current) {
                    current = { pid, id: active.id, instance: active.uuid || active.id };
                    update(hub, 'game', active.id);
                    showGame();
                }
            } catch (e) {
                lost(e.message);
            } finally {
                busy = false;
            }
        }, 1800);
        return list.map((i) => i.id);
    } catch (e) {
        if (link === l) await disconnect(e.message);
        throw e;
    }
}
ipcMain.handle('link', async (e, cmd, ...args) => {
    const l = link;
    if (e.senderFrame !== e.sender.mainFrame) throw Error('禁止子页面调用');
    if (e.sender === hub?.webContents) {
        if (cmd === 'devices') return devices();
        if (cmd === 'connect') return connect(args[0]);
        if (cmd === 'disconnect') return disconnect('已断开电脑连接，请在手机上关闭本次授权');
        if (!l) throw Error('请先连接');
        if (cmd === 'neo') return showNeo();
        if (cmd === 'game') return showGame();
        if (
            cmd === 'file' &&
            ['list', 'read', 'stat', 'write', 'mkdir', 'rename', 'remove'].includes(args[0])
        ) {
            if (args[1].instance === '') return launcherFile(l.port, args[0], args[1].path, l.signal);
            return l.call('instance.file.' + args[0], args[1]);
        }
        if (cmd === 'upload' || cmd === 'download') {
            const [id, path] = args;
            const upload = cmd === 'upload';
            const local = upload
                ? (await dialog.showOpenDialog(hub, { properties: ['openFile'] })).filePaths[0]
                : (
                      await dialog.showSaveDialog(hub, {
                          defaultPath: basename(path),
                          title: '另存为新文件（不覆盖）',
                      })
                  ).filePath;
            if (!local) return;
            await l.check();
            const remote = upload ? [path, basename(local)].filter(Boolean).join('/') : path;
            return transfer(
                l.port,
                cmd,
                id,
                remote,
                local,
                (n, size) => update(hub, 'progress', Math.round((n * 100) / size)),
                l.signal,
            );
        }
    }
    if (l && e.sender === neo?.webContents && cmd === 'invoke') {
        const [name, params] = args;
        if (name === 'take_pack_sources') return [];
        if (name === 'plugin:window|is_maximized') return neo.isMaximized();
        if (name === 'plugin:window|minimize') return neo.minimize();
        if (name === 'plugin:window|close') return neo.close();
        if (name === 'plugin:window|toggle_maximize')
            return neo.isMaximized() ? neo.unmaximize() : neo.maximize();
        return l.invoke(name, params);
    }
    if (l && e.sender === game?.webContents && current && cmd === 'action') {
        return gameOp(l, current, 'action', args[0]);
    }
    throw Error('操作不可用');
});
app.whenReady().then(async () => {
    Menu.setApplicationMenu(null);
    protocol.handle('luna', (req) => {
        const url = new URL(req.url);
        const file = resolve(spa, '.' + decodeURIComponent(url.pathname));
        if (url.host !== 'app' || !file.startsWith(spa + sep)) return new Response(null, { status: 403 });
        return net.fetch(pathToFileURL(file).href);
    });
    hub = create('Luna Link', 950, 690);
    hub.on('close', (e) => {
        e.preventDefault();
        if (closing) return;
        closing = true;
        disconnect().finally(() => {
            hub.destroy();
            app.quit();
        });
    });
    await hub.loadFile(join(root, 'index.html'));
});
