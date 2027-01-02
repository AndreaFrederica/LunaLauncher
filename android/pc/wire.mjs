// SPDX-License-Identifier: MPL-2.0
import { connect } from 'node:net';
import { once } from 'node:events';
import { createHash, randomUUID } from 'node:crypto';
import { createReadStream } from 'node:fs';
import { open, link, unlink, stat } from 'node:fs/promises';
import assert from 'node:assert/strict';

export async function channel(port, req, { data, ready, signal } = {}) {
    const sock = connect({ host: '127.0.0.1', port: Number(port), signal });
    const denied = '请先在手机 Luna 设置 → 启动 → 远程测试中授权';
    sock.setTimeout(req.op === 'check' ? 3500 : 25000, () => sock.destroy(Error('设备响应超时')));
    let header,
        buf = Buffer.alloc(0);
    try {
        sock.write(JSON.stringify(req) + '\n');
        for await (let chunk of sock) {
            if (!header) {
                buf = Buffer.concat([buf, chunk]);
                const end = buf.indexOf(10);
                if (end < 0) {
                    assert(buf.length < (req.op === 'file.list' ? 8 * 1024 * 1024 : 16384));
                    continue;
                }
                header = JSON.parse(buf.subarray(0, end));
                if (header.error) throw Error(header.error);
                if (ready) await ready(header, sock);
                chunk = buf.subarray(end + 1);
            }
            if (chunk.length && data) await data(chunk);
        }
        assert(
            header,
            req.op === 'check' ? denied : '设备已断开或操作被拒绝，请检查实例状态、权限和目标路径',
        );
        return header;
    } catch (e) {
        if (req.op === 'check') throw Error(denied);
        throw e;
    } finally {
        sock.destroy();
    }
}

// Publish new files only after verification. Existing files require explicit edits.
export async function transfer(port, op, instance, path, local, progress = () => {}, signal) {
    assert(
        typeof path === 'string' &&
            path &&
            !path.split('/').some((s) => !s || s === '.' || s === '..' || /[\\:\0]/.test(s)),
        '无效的实例相对路径',
    );
    const hash = createHash('sha256');
    let count = 0;
    if (op === 'upload') {
        const info = await stat(local);
        assert(info.isFile(), '请选择文件');
        for await (const b of createReadStream(local, { signal })) hash.update(b);
        const sha256 = hash.digest('hex');
        let result = '';
        await channel(
            port,
            { op: 'file.put', instance, path, size: info.size, sha256 },
            {
                signal,
                ready: async (h, sock) => {
                    assert(h.ready);
                    for await (const b of createReadStream(local, { signal })) {
                        count += b.length;
                        assert(count <= info.size, '本地文件已改变');
                        if (!sock.write(b)) await once(sock, 'drain');
                        progress(count, info.size);
                    }
                    assert.equal(count, info.size);
                },
                data: (b) => {
                    result += b.toString();
                },
            },
        );
        assert(result && JSON.parse(result).sha256 === sha256, '上传未确认，请刷新后检查文件');
        return { path, size: count, sha256 };
    }
    assert.equal(op, 'download');
    const tmp = local + '.' + randomUUID() + '.part';
    const out = await open(tmp, 'wx');
    try {
        const { size, sha256 } = await receive(
            port,
            instance,
            path,
            signal,
            progress,
            Infinity,
            async (b) => {
                let written = 0;
                while (written < b.length)
                    written += (await out.write(b, written, b.length - written)).bytesWritten;
            },
        );
        await out.close();
        await link(tmp, local);
        return { path, size, sha256 };
    } finally {
        await out.close();
        await unlink(tmp).catch(() => {});
    }
}

export function jpegFrames(emit) {
    let pending = Buffer.alloc(0);
    return (chunk) => {
        pending = Buffer.concat([pending, chunk]);
        while (pending.length >= 4) {
            assert(pending.readUInt16BE() === 0xffd8 && pending.length < 8 * 1024 * 1024, '视频帧无效');
            const end = pending.indexOf(Buffer.from([255, 217]), 2);
            if (end < 0) return;
            emit(pending.subarray(0, end + 2));
            pending = pending.subarray(end + 2);
        }
    };
}

async function receive(port, instance, path, signal, progress, limit, consume) {
    const hash = createHash('sha256');
    let count = 0;
    let size,
        expected = '';
    await channel(
        port,
        { op: 'file.get', instance, path },
        {
            signal,
            ready: (h) => {
                size = h.size;
                assert(size <= limit, '预览上限 4 MiB，请下载文件');
                assert(Number.isSafeInteger(size) && size >= 0);
            },
            data: async (b) => {
                const n = Math.min(b.length, size - count);
                if (n) {
                    hash.update(b.subarray(0, n));
                    await consume(b.subarray(0, n));
                    count += n;
                    progress(count, size);
                }
                expected += b.subarray(n).toString();
                assert(expected.length <= 64, '源文件已变化');
            },
        },
    );
    assert(count === size && expected === hash.digest('hex'), '下载校验失败');

    return { size, sha256: expected };
}

export async function launcherFile(port, op, path = '.', signal) {
    assert(['list', 'stat', 'read'].includes(op), '启动器文件只读');
    if (op !== 'read') {
        const result = await channel(port, { op: 'file.' + op, instance: '', path }, { signal });
        return op === 'list' ? result.entries : result;
    }
    const chunks = [];
    const result = await receive(port, '', path, signal, () => {}, 4 * 1024 * 1024, (b) => chunks.push(b));
    return { ...result, content: new TextDecoder('utf-8', { fatal: true }).decode(Buffer.concat(chunks)) };
}
