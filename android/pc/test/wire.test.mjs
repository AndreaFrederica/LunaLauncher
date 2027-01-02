// SPDX-License-Identifier: MPL-2.0
import test from 'node:test';
import assert from 'node:assert/strict';
import { createServer } from 'node:net';
import { once } from 'node:events';
import { mkdtemp, writeFile, readFile, rm, readdir } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createHash, randomBytes } from 'node:crypto';
import { transfer, jpegFrames, channel, launcherFile } from '../wire.mjs';

async function setup(t, respond) {
    const dir = await mkdtemp(join(tmpdir(), 'luna-wire-'));
    const server = createServer((socket) => {
        let head = '';
        function read(chunk) {
            head += chunk.toString();
            if (!head.includes('\n')) return;
            socket.off('data', read);
            respond(socket, JSON.parse(head));
        }
        socket.on('data', read);
    });
    server.listen(0, '127.0.0.1');
    await once(server, 'listening');
    t.after(async () => {
        server.close();
        await rm(dir, { recursive: true, force: true });
    });
    return { dir, port: server.address().port, file: join(dir, 'local') };
}

test('binary round trip, immutable destination', async (t) => {
    const bytes = randomBytes(5 * 1024 * 1024 + 1);
    const digest = createHash('sha256').update(bytes).digest('hex');
    const { file, port } = await setup(t, (s, r) => {
        assert.equal(r.instance, 'one');
        assert.equal(r.path, 'sub/pack.zip');
        if (r.op === 'file.put') {
            const hash = createHash('sha256');
            let n = 0;
            s.on('data', (b) => {
                n += b.length;
                hash.update(b);
                if (n === r.size) {
                    assert.equal(hash.digest('hex'), r.sha256);
                    s.end(JSON.stringify({ sha256: r.sha256, size: n }) + '\n');
                }
            });
            s.write('{"ready":true}\n');
        } else {
            s.write(JSON.stringify({ size: bytes.length }) + '\n');
            s.write(bytes);
            s.end(digest);
        }
    });
    await writeFile(file, bytes);
    const run = (op, to) => transfer(port, op, 'one', 'sub/pack.zip', to);
    assert.equal((await run('upload', file)).sha256, digest);
    await run('download', file + '2');
    assert.deepEqual(await readFile(file + '2'), bytes);
    await writeFile(file, 'local edits');
    await assert.rejects(run('download', file), { code: 'EEXIST' });
    assert.equal(await readFile(file, 'utf8'), 'local edits');
});
test('refuse malformed paths, closed gateway and corrupt downloads', async (t) => {
    const { port, file, dir } = await setup(t, (s, r) =>
        s.end(r.op === 'check' ? '' : '{"size":1}\nx' + '0'.repeat(64)),
    );
    await assert.rejects(channel(port, { op: 'check' }), /授权/);
    for (const path of ['../x', '/x', 'a\\b', 'x:y', 'a/./b'])
        await assert.rejects(transfer(port, 'download', 'one', path, file), /路径/);
    await assert.rejects(transfer(port, 'download', 'one', 'file', file), /校验/);
    assert.deepEqual(await readdir(dir), []);
});
test('MJPEG frames split across arbitrary transport chunks', () => {
    const frames = [],
        read = jpegFrames((b) => frames.push(b));
    const frame = Buffer.from([255, 216, 1, 2, 3, 255, 217]);
    const bytes = Buffer.concat([frame, frame, frame]);
    read(bytes.subarray(0, 1));
    read(bytes.subarray(1, 6));
    read(bytes.subarray(6));
    assert.deepEqual(frames, [frame, frame, frame]);
});

test('launcher root uses empty instance and verified file.get for previews', async (t) => {
    const bytes = Buffer.from('中文');
    const { port } = await setup(t, (socket, request) => {
        assert.equal(request.instance, '');
        if (request.op === 'file.list') return socket.end('{"entries":[]}\n');
        assert.equal(request.op, 'file.get');
        socket.write(JSON.stringify({ size: bytes.length }) + '\n');
        socket.write(bytes);
        socket.end(createHash('sha256').update(bytes).digest('hex'));
    });
    assert.deepEqual(await launcherFile(port, 'list'), []);
    assert.equal((await launcherFile(port, 'read', 'example')).content, '中文');
    await assert.rejects(launcherFile(port, 'write'));
});
