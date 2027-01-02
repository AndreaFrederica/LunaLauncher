// SPDX-License-Identifier: MPL-2.0
import { execFile } from 'node:child_process';
import { promisify } from 'node:util';
import { existsSync } from 'node:fs';
import { join } from 'node:path';
import { randomUUID } from 'node:crypto';
import { once } from 'node:events';
import { channel } from './wire.mjs';

const sdk = process.env.ANDROID_HOME || process.env.ANDROID_SDK_ROOT;
const exe = sdk && join(sdk, 'platform-tools', 'adb.exe');
async function adb(...args) {
    const { stdout } = await promisify(execFile)(exe && existsSync(exe) ? exe : 'adb', args, {
        windowsHide: true,
        timeout: 8000,
    });
    return stdout.trim();
}
export async function devices() {
    return (await adb('devices'))
        .split(/\r?\n/)
        .filter((x) => /\sdevice$/.test(x))
        .map((x) => x.split(/\s/)[0]);
}
export class Link {
    ports = [];
    calls = new Map();
    seq = 0;
    controller = new AbortController();
    constructor(serial, notify, lost) {
        this.serial = serial;
        this.notify = notify;
        this.lost = lost;
        this.signal = this.controller.signal;
    }
    adb(...args) {
        return adb('-s', this.serial, ...args);
    }
    remove(p) {
        return this.adb('forward', '--remove', 'tcp:' + p).catch(() => {});
    }
    async forward(name) {
        const port = await this.adb('forward', 'tcp:0', 'localabstract:' + name);
        if (!/^\d+$/.test(port)) throw Error('ADB 转发失败');
        if (this.signal.aborted) {
            await this.remove(port);
            throw Error('已断开');
        }
        this.ports.push(port);
        return port;
    }
    async check() {
        this.signal.throwIfAborted();
        this.checking ??= channel(this.port, { op: 'check' }, { signal: this.signal }).finally(
            () => (this.checking = null),
        );
        const h = await this.checking;
        if (!h.enabled || !Number.isInteger(h.pid) || (this.pid && this.pid !== h.pid))
            throw Error('授权已失效');
        this.pid = h.pid;
    }
    async open() {
        this.port = await this.forward('org.lunalauncher.neo.control');
        await this.check();
        const port = await this.forward('webview_devtools_remote_' + this.pid);
        const pages = await fetch('http://127.0.0.1:' + port + '/json/list', {
            redirect: 'error',
            signal: AbortSignal.timeout(5000),
        }).then((r) => r.json());
        const page = pages.find((p) => /^https?:\/\/tauri\.localhost\//.test(p.url));
        if (!page) throw Error('请在手机上打开 Luna 主界面');
        const url = new URL(page.webSocketDebuggerUrl);
        if (url.protocol !== 'ws:' || url.host !== '127.0.0.1:' + port) throw Error('WebView 地址无效');
        await this.check();
        const ws = (this.ws = new WebSocket(url));
        ws.onclose = () => {
            if (!this.signal.aborted) this.lost('手机连接已断开');
        };
        const binding = 'lunaLink' + randomUUID().replaceAll('-', '');
        ws.onmessage = ({ data }) => {
            const m = JSON.parse(data);
            if (m.method === 'Runtime.bindingCalled' && m.params.name === binding) {
                const event = JSON.parse(m.params.payload);
                if (!this.signal.aborted) this.notify(event);
            }
            const call = this.calls.get(m.id);
            if (call) {
                this.calls.delete(m.id);
                clearTimeout(call.timer);
                if (m.error || m.result.exceptionDetails)
                    call.reject(
                        Error(
                            m.error?.message ||
                                m.result.exceptionDetails.exception?.description ||
                                '手机调用失败',
                        ),
                    );
                else call.resolve(m.result.result?.value);
            }
        };
        await once(ws, 'open', { signal: AbortSignal.timeout(5000) });
        await this.send('Runtime.enable');
        await this.send('Runtime.addBinding', { name: binding });
        // Dispose event subscriptions on the phone when the debug binding disappears.
        await this.evaluate(
            '(async()=>{const send=window.' +
                binding +
                ';const off=[];for(const name of ["launcher-event","launcher-stream","launcher-exit","neo-ui-preferences-changed"])off.push(await window.__TAURI__.event.listen(name,e=>send(JSON.stringify([name,e.payload]))));window.' +
                binding +
                'Off=()=>{off.forEach(f=>f());delete window.' +
                binding +
                'Off};})()',
        );
        this.cleanup = 'window.' + binding + 'Off?.()';
        this.timer = setInterval(() => this.check().catch((e) => this.lost(e.message)), 1200);
    }
    send(method, params = {}) {
        this.signal.throwIfAborted();
        const id = ++this.seq;
        return new Promise((resolve, reject) => {
            this.ws.send(JSON.stringify({ method, params, id }));
            const timer = setTimeout(() => {
                this.calls.delete(id);
                reject(Error('手机响应超时'));
            }, 60000);
            this.calls.set(id, { timer, resolve, reject });
        });
    }
    async evaluate(expression) {
        await this.check();
        return this.send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    }
    invoke(cmd, args) {
        if (
            ![
                'launcher_request',
                'get_neo_ui_preferences',
                'set_neo_ui_preferences',
                'appearance_media_root',
            ].includes(cmd)
        )
            throw Error('不支持的手机接口 ' + cmd);
        return this.evaluate(
            'window.__TAURI__.core.invoke(...JSON.parse(' +
                JSON.stringify(JSON.stringify([cmd, args])) +
                '))',
        );
    }
    async call(operation, parameters = {}) {
        const r = await this.invoke('launcher_request', {
            method: 'launcher/execute',
            parameters: { operation, parameters },
        });
        if (!r.ok) throw Error(r.error?.message || operation);
        return r.data;
    }
    async close() {
        clearInterval(this.timer);
        if (this.cleanup && this.ws.readyState === 1) {
            try {
                this.ws.send(
                    JSON.stringify({
                        method: 'Runtime.evaluate',
                        id: ++this.seq,
                        params: { expression: this.cleanup },
                    }),
                );
            } catch {}
        }
        this.controller.abort();
        this.ws?.close();
        for (const c of this.calls.values()) {
            clearTimeout(c.timer);
            c.reject(Error('已断开'));
        }
        this.calls.clear();
        await Promise.all(this.ports.splice(0).map((p) => this.remove(p)));
    }
}
