// SPDX-License-Identifier: MPL-2.0
// Node 22.13+: node --test tests/instance-changes.test.mjs. No build or desktop required.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { stripTypeScriptTypes } from 'node:module';
import test from 'node:test';
import * as vue from 'vue';

// Load the actual TS functions with a controlled IPC transport, clock and Vue scope.
function load(path, bindings, names) {
  const ts = readFileSync(new URL('../src/' + path + '.ts', import.meta.url), 'utf8');
  const js = stripTypeScriptTypes(ts).replace(/^import .*;\r?$/gm, '').replace(/^export /gm, '');
  return Function(...Object.keys(bindings), `${js}\nreturn {${names}}`)(...Object.values(bindings));
}
const settle = () => new Promise(resolve => setImmediate(resolve));
const ok = data => ({ ok: true, data });
function fixture(t, homeInstance) {
  const timers = new Map(), events = new Map(), calls = [], replies = new Map();
  const clock = { setTimeout(fn, ms) { timers.set(fn, ms); return fn; }, clearTimeout(fn) { timers.delete(fn); } };
  const identity = load('client/index', {}, 'instanceKey, normalizeInstance, createInstanceIdentity');
  const changes = load('client/instance-changes', clock, 'createInstanceChanges, affects');
  const policy = load('common/runtime/catalog-executor', {}, 'isBackgroundOperation');
  const { createLunaClient } = load('client/core', { ...clock, ...changes, ...identity, ...policy, formatError: String }, 'createLunaClient');
  const { createLunaSession } = load('client/session', { ...clock, ...changes, normalizeInstance: identity.normalizeInstance, resolveInstanceKey: identity.instanceKey }, 'createLunaSession');
  const count = name => calls.filter(call => call.operation === name).length;
  const client = createLunaClient({ homeInstance, transport: {
    async listen(name, fn) {
      assert.ok(!events.has(name), `duplicate ${name}`);
      events.set(name, fn);
      return () => events.delete(name);
    },
    async invoke(command, { parameters: request }) {
      calls.push(request);
      const { operation, parameters } = request;
      if (replies.has(operation)) return replies.get(operation)(parameters);
      if (operation === 'instance.changes.subscribe') {
        const n = count(operation);
        return ok({ subscriptionId: `sub${n}`, revision: n === 1 ? 10 : 0, sessionId: `session${n}` });
      }
      if (operation === 'event.poll') return ok({ subscriptionId: parameters.subscriptionId, events: [] });
      if (operation === 'instance.list') return ok([{ id: 'a', name: `snapshot ${count(operation)}` }, { id: 'b' }]);
      if (operation === 'account.list') return ok([]);
      if (operation === 'instance.info') return ok({ id: parameters.instance, notes: 'remote' });
      if (operation === 'settings.list') return ok([{ key: 'X', value: count(operation) }]);
      if (operation.startsWith('instance.lock.')) {
        const mine = operation.endsWith('acquire');
        return ok({ instance: parameters.instance, locked: mine, mine, owner: mine ? 'session1' : '' });
      }
      return ok({});
    },
  } });
  const runtime = load('common/runtime/launcher-runtime', { ...vue, ...clock, ...changes, launcher: client, isTauri: () => true,
    useStore: () => ({ resolveInstanceId: id => identity.instanceKey(session.getSnapshot().instances, id) }) },
    'useInstanceDraft, useSettingsDraft, useInstanceRefresh, useInstanceEditorChanges, refreshInstance, instanceLock');
  const session = createLunaSession(client), scope = vue.effectScope();
  t.after(() => { scope.stop(); session.dispose(); });
  function push(revision, fields, instance = 'a', subscriptionId = 'sub1') {
    events.get('launcher-stream')({ subscriptionId, events: [{ kind: 'instance.changed', instance, fields, revision }] });
  }
  async function tick(ms) {
    const entry = [...timers].find(([, time]) => time === ms);
    assert.ok(entry, `missing timer ${ms}`);
    timers.delete(entry[0]);
    entry[0]();
    await settle();
  }
  return { client, session, runtime, scope, calls, count, events, timers, replies, push, tick, ...changes, ...identity };
}

test('a read issued after a pending write cannot reuse a cached or in-flight older snapshot', async t => {
  for (const cached of [true, false]) {
    const f = fixture(t);
    const first = f.client.execute('settings.list');
    if (cached) await first;
    const save = f.client.execute('settings.set', { key: 'X', value: 2 });
    const after = f.client.execute('settings.list');
    await Promise.all([first, save, after]);
    assert.equal((await after).data[0].value, 2);
    assert.deepEqual(f.calls.map(c => c.operation), ['settings.list', 'settings.set', 'settings.list']);
  }
});

test('main dashboard opts into progressive watches and retries strict legacy schemas', async t => {
  const f = fixture(t, () => 'current');
  f.replies.set('instance.list', p => p.home ? { ok: false, exitCode: 2 } : ok([{ id: 'current' }]));
  f.replies.set('instance.changes.subscribe', p => p.progressive ? { ok: false, exitCode: 2 }
    : ok({ subscriptionId: 'sub1', revision: 0, sessionId: 'session1' }));
  await f.session.startAndRefresh();
  await settle();
  const params = op => f.calls.filter(c => c.operation === op).map(c => c.parameters);
  assert.deepEqual(params('instance.changes.subscribe'), [{ progressive: true, preferred: 'current' }, {}]);
  assert.deepEqual(params('instance.list').slice(0, 2), [{ home: true }, {}]);
  assert.equal(f.session.getSnapshot().instances[0].id, 'current');
});

test('watcher catch-up refreshes component summaries without invalidating icons', async t => {
  const f = fixture(t, () => 'a');
  await f.session.startAndRefresh(); await settle();
  await f.session.refreshIcons();
  const lists = f.count('instance.list'), icons = f.count('instance.icons');
  f.push(11, ['resources', 'components'], '');
  await settle();
  assert.equal(f.count('instance.list'), lists + 1);
  assert.equal(f.count('instance.icons'), icons);
});

test('home reads overlap and coalesce, but a write waits for every read even after a failure', async t => {
  const f = fixture(t);
  const ops = ['account.list', 'startup.status', 'instance.list'];
  const gates = ops.map(() => Promise.withResolvers());
  ops.forEach((op, i) => f.replies.set(op, () => gates[i].promise));
  const reads = Promise.allSettled([...ops, 'instance.list'].map(op => f.client.execute(op)));
  const save = f.client.execute('settings.set');
  const after = f.client.execute('account.list');
  await settle();
  assert.deepEqual(f.calls.map(c => c.operation), ops);
  gates[0].resolve(ok([]));
  gates[1].reject(new Error('offline'));
  await settle();
  assert.equal(f.calls.length, 3);
  f.replies.set('account.list', () => ok([{ id: 'new' }]));
  gates[2].resolve(ok([]));
  assert.deepEqual((await reads).map(r => r.status), ['fulfilled', 'rejected', 'fulfilled', 'fulfilled']);
  await save;
  assert.equal((await after).data[0].id, 'new');
  assert.deepEqual(f.calls.map(c => c.operation), [...ops, 'settings.set', 'account.list']);
});

test('write completion releases all home reads, while an invalidated duplicate waits', async t => {
  const f = fixture(t);
  const ops = ['instance.list', 'account.list', 'startup.status'];
  const gate = Promise.withResolvers();
  for (const op of ops) f.replies.set(op, () => gate.promise);
  const pending = ['settings.set', ...ops].map(op => f.client.execute(op));
  f.client.invalidate('instance.list');
  pending.push(f.client.execute('instance.list'));
  await settle();
  assert.deepEqual(f.calls.map(c => c.operation), ['settings.set', ...ops]);
  gate.resolve(ok([]));
  await Promise.all(pending);
  assert.equal(f.count('instance.list'), 2);
});

test('compact icons share image zero and retain distinct images for the same icon key', async t => {
  const f = fixture(t);
  f.session.replaceInstances([{ id: 'a' }, { id: 'b' }, { id: 'c' }]);
  f.replies.set('instance.icons', ({ compact }) => {
    assert.equal(compact, true);
    return ok({ images: ['red', 'blue'], icons: [
      { id: 'a', icon: 'shared', imageIndex: 0 }, { id: 'b', icon: 'shared', imageIndex: 1 },
      { id: 'c', icon: 'shared', imageIndex: 0 },
    ] });
  });
  assert.deepEqual(await f.session.refreshIcons(), { a: 'red', b: 'blue', c: 'red' });
  assert.equal(f.count('instance.icons'), 1);
});

test('legacy hosts rejecting compact parameters retry one batch before per-item fallback', async t => {
  const f = fixture(t);
  f.session.replaceInstances([{ id: 'a' }]);
  f.replies.set('instance.icons', p => p.compact ? { ok: false } : ok({ icons: [{ id: 'a', dataUrl: 'legacy' }] }));
  assert.deepEqual(await f.session.refreshIcons(), { a: 'legacy' });
  assert.equal(f.count('instance.icons'), 2);
  assert.equal(f.count('instance.icon'), 0);
});

test('initial subscription and icon refresh share one batch, later icon changes still refresh', async t => {
  const f = fixture(t);
  const gate = Promise.withResolvers();
  f.replies.set('instance.changes.subscribe', () => gate.promise);
  f.replies.set('instance.icons', () => ok({ icons: [{ id: 'a', dataUrl: 'icon' }] }));
  await f.session.start();
  const initial = f.session.refreshIcons();
  await settle();
  assert.equal(f.count('instance.icons'), 0);
  gate.resolve(ok({ subscriptionId: 'sub1', sessionId: 'session1', revision: 10 }));
  assert.equal((await initial).a, 'icon');
  await settle();
  assert.equal(f.count('instance.icons'), 1);
  f.push(11, ['iconKey']);
  await settle();
  assert.equal(f.count('instance.icons'), 2);
});

test('a stalled subscription does not block icons, and disposal drops pending requests', async t => {
  for (const dispose of [true, false]) {
    const f = fixture(t);
    f.replies.set('instance.changes.subscribe', () => new Promise(() => {}));
    await f.session.start();
    const initial = f.session.refreshIcons();
    if (dispose) f.session.dispose();
    await f.tick(250);
    await initial;
    assert.equal(f.count('instance.icons'), dispose ? 0 : 1);
  }
});

test('completed asynchronous tasks invalidate snapshots taken during execution', async t => {
  const f = fixture(t);
  f.replies.set('neo.task.status', () => ok({ finished: true, operation: 'account.login' }));
  await f.client.execute('account.list');
  await f.client.execute('neo.task.status', { taskId: 'login' });
  await f.client.execute('account.list');
  assert.equal(f.count('account.list'), 2);
});

test('high-priority snapshots cannot jump ahead of a queued mutation', async t => {
  const f = fixture(t);
  await Promise.all(['java.refresh', 'settings.set', 'settings.list'].map(op => f.client.execute(op)));
  assert.deepEqual(f.calls.map(c => c.operation), ['java.refresh', 'settings.set', 'settings.list']);
});

test('single subscription, global and targeted changes, duplicate suppression, snapshot on revision gap', async t => {
  const f = fixture(t), changes = [];
  const stop = f.client.instanceChanges.watch(e => changes.push(e));
  await f.session.startAndRefresh(); await settle();
  f.session.selectInstance('b');
  assert.equal(f.count('instance.changes.subscribe'), 1);
  assert.deepEqual(f.calls.find(c => c.operation === 'instance.changes.subscribe').parameters, {});
  const lists = f.count('instance.list'), accounts = f.count('account.list');
  f.push(11, ['setting:X']);
  assert.ok(f.affects(changes.at(-1), 'a', ['settings']));
  assert.ok(!f.affects(changes.at(-1), 'b', ['setting:X']));
  assert.ok(!f.affects(changes.at(-1), 'a', ['setting:Y']));
  f.push(11, ['name']); f.push(12, ['name'], 'a', 'other');
  await settle();
  assert.equal(f.count('instance.list'), lists);
  f.push(12, ['name', 'group', 'running', 'notes', 'iconKey'], '');
  await settle();
  assert.equal(f.count('instance.list'), lists + 1);
  assert.equal(f.count('account.list'), accounts);
  assert.equal(f.session.getSnapshot().selected.id, 'b');
  f.push(15, ['lock']); await settle();
  assert.deepEqual(changes.at(-1), { revision: 15, instance: '', fields: ['all'] });
  assert.equal(f.count('instance.list'), lists + 2);
  stop(); f.session.dispose(); await settle();
  assert.equal(f.count('event.unsubscribe'), 1);
  assert.equal(f.events.size + f.timers.size, 0);
});

test('stream replay covers missing final push, eviction, lost subscription and restarted host', async t => {
  const f = fixture(t), seen = [];
  const stop = f.client.instanceChanges.watch(e => seen.push(e));
  await settle();
  const old = f.events.get('launcher-stream');
  f.replies.set('event.poll', ({ subscriptionId }) => ok({ subscriptionId, events: [
    { sequence: 1, revision: 11, kind: 'instance.changed', instance: 'a', fields: ['resources'] },
  ] }));
  await f.tick(15000);
  assert.deepEqual(seen.at(-1).fields, ['resources']);
  f.replies.set('event.poll', ({ subscriptionId }) => ok({ subscriptionId, dropped: 3, nextCursor: 5, events: [] }));
  await f.tick(15000);
  assert.deepEqual(seen.at(-1).fields, ['all']);
  f.replies.set('event.poll', () => ({ ok: false, error: 'gone' }));
  await f.tick(15000);
  f.replies.delete('event.poll'); await f.tick(500);
  assert.equal(f.count('instance.changes.subscribe'), 2);
  assert.equal(seen.at(-1).revision, 0);
  old({ subscriptionId: 'sub1', events: [{ kind: 'instance.changed', revision: 20, fields: ['name'] }] });
  assert.equal(seen.at(-1).revision, 0);
  f.push(1, ['files'], 'a', 'sub2');
  assert.deepEqual(seen.at(-1).fields, ['files']);
  f.events.get('launcher-exit')({}); await f.tick(500);
  assert.equal(f.count('instance.changes.subscribe'), 3);
  stop(); assert.equal(f.timers.size, 0);
});

test('inactive tabs defer reads, dirty drafts block broad reads; conflict refresh explicitly reloads without rewriting', async t => {
  const f = fixture(t), notes = vue.ref('local'), dirty = vue.ref(true), active = vue.ref(false);
  const settings = vue.ref([]), details = vue.ref(null);
  f.scope.run(() => {
    f.runtime.useInstanceDraft(() => 'a', () => dirty.value, () => { dirty.value = false; });
    f.runtime.useInstanceEditorChanges(() => 'a', { details, notes, settings, settingsActive: () => active.value });
  });
  await settle(); f.push(11, ['notes', 'setting:X']); await settle();
  assert.equal(f.count('instance.info') + f.count('settings.list'), 0);
  assert.equal(notes.value, 'local');
  const conflicts = [];
  f.client.instanceChanges.onConflict((...args) => conflicts.push(args));
  for (const errorCode of ['stale_write', 'instance_locked', 'instance_busy']) {
    f.replies.set('instance.set-notes', () => ({ ok: false, errorCode }));
    const result = await f.client.execute('instance.set-notes', { instance: 'a', notes: notes.value });
    assert.equal(result.errorCode, errorCode);
    assert.deepEqual(conflicts.at(-1), [errorCode, 'a']);
  }
  assert.equal(notes.value, 'local');
  await f.runtime.refreshInstance('a'); await settle();
  assert.equal(notes.value, 'remote');
  assert.equal(f.count('instance.set-notes'), 3);
  assert.equal(f.count('settings.list'), 0);
  active.value = true; await settle();
  assert.equal(settings.value[0].value, 1);
  f.push(12, ['settings'], 'b'); await settle();
  assert.equal(f.count('settings.list'), 1);
  f.push(13, ['setting:X']); f.push(14, ['setting:Y']); await settle();
  assert.equal(f.count('settings.list'), 2);
});

test('in-flight changes cannot overwrite a new draft, another instance, or a disposed view', async t => {
  const f = fixture(t), id = vue.ref('a'), dirty = vue.ref(false), inputs = [], writes = [];
  f.scope.run(() => {
    f.runtime.useInstanceDraft(() => id.value, () => dirty.value, () => {});
    f.runtime.useInstanceRefresh(() => id.value, ['settings'], () => new Promise(resolve => inputs.push(resolve)), v => writes.push(v));
  });
  await settle(); dirty.value = true; inputs[0]('draft'); await settle();
  dirty.value = false; await settle(); id.value = 'b'; inputs[1]('wrong'); await settle();
  f.push(11, ['settings'], 'b'); await settle();
  f.push(12, ['settings'], 'b'); await settle();
  inputs[3]('new'); inputs[2]('old'); await settle();
  f.push(13, ['settings'], 'b'); await settle(); f.scope.stop(); inputs[4]('disposed'); await settle();
  assert.deepEqual(writes, ['new']);
});

test('locks are explicit; lock changes do not load the dashboard or implicitly acquire a lock', async t => {
  const f = fixture(t);
  await f.session.startAndRefresh(); await settle();
  const lists = f.count('instance.list');
  f.push(11, ['lock']); await settle();
  assert.equal(f.count('instance.list'), lists);
  assert.equal(f.calls.filter(c => c.operation.startsWith('instance.lock.')).length, 0);
  for (const action of ['status', 'acquire', 'release']) {
    const { data } = await f.runtime.instanceLock[action]('a');
    assert.equal(data.mine, action === 'acquire');
    assert.deepEqual(f.calls.at(-1), { operation: `instance.lock.${action}`, parameters: { instance: 'a' } });
  }
});

test('failed refresh preserves the draft, batch conflicts identify the affected instance', async t => {
  const f = fixture(t), conflicts = [], dirty = vue.ref(true);
  f.scope.run(() => f.runtime.useInstanceDraft(() => 'a', () => dirty.value, () => { dirty.value = false; }));
  f.client.instanceChanges.onConflict((...args) => conflicts.push(args));
  f.replies.set('api.batch', () => ok({ results: [ok({}), { ok: false, errorCode: 'stale_write' }] }));
  await f.client.execute('api.batch', { operations: [
    { operation: 'instance.list' }, { operation: 'instance.rename', parameters: { instance: 'a', name: 'new' } },
  ] });
  assert.deepEqual(conflicts, [['stale_write', 'a']]);
  f.replies.set('instance.info', () => ({ ok: false, error: 'offline' }));
  await assert.rejects(f.runtime.refreshInstance('a'), /offline/);
  assert.equal(dirty.value, true);
  f.replies.delete('instance.info');
  await f.runtime.refreshInstance('b');
  assert.equal(dirty.value, true);
  await f.runtime.refreshInstance('a');
  assert.equal(dirty.value, false);
});

test('typing during an explicit refresh keeps the newer draft', async t => {
  const f = fixture(t), text = vue.ref('old');
  f.scope.run(() => f.runtime.useInstanceDraft(() => 'a', () => !!text.value, () => { text.value = ''; }, () => text.value));
  let finish;
  f.replies.set('instance.info', () => new Promise(resolve => { finish = resolve; }));
  const pending = f.runtime.refreshInstance('a');
  await settle();
  text.value = 'new';
  finish(ok({ id: 'a' }));
  await pending;
  assert.equal(text.value, 'new');
});

test('a late subscribe after disposal releases its backend handle without attaching a listener', async t => {
  const f = fixture(t), pending = Promise.withResolvers();
  f.replies.set('instance.changes.subscribe', () => pending.promise);
  const stop = f.client.instanceChanges.watch(() => assert.fail('disposed'));
  await settle(); stop();
  pending.resolve(ok({ subscriptionId: 'late', revision: 2, sessionId: 'old' }));
  await settle();
  assert.deepEqual(f.calls.at(-1), { operation: 'event.unsubscribe', parameters: { subscriptionId: 'late' } });
  assert.equal(f.events.size + f.timers.size, 0);
});

test('a stale in-flight settings read cannot repopulate cache after invalidation', async t => {
  const f = fixture(t), pending = Promise.withResolvers(), args = { instance: 'a', scope: 'instance' };
  const stop = f.client.instanceChanges.watch(() => {});
  await settle();
  f.replies.set('settings.list', () => pending.promise);
  const original = f.client.execute('settings.list', args);
  await settle();
  f.push(11, ['settings', 'setting:X']);
  f.replies.delete('settings.list');
  const fresh = f.client.execute('settings.list', args);
  pending.resolve(ok([{ key: 'X', value: 'old' }]));
  assert.equal((await original).data[0].value, 'old');
  assert.equal((await fresh).data[0].value, 2);
  assert.equal((await f.client.execute('settings.list', args)).data[0].value, 2);
  assert.equal(f.count('settings.list'), 2);
  assert.equal(f.affects({ instance: 'a', fields: ['settings', 'setting:X'] }, 'a', ['setting:Y']), false);
  stop();
});

test('failed dashboard snapshot retries without waiting for a second push', async t => {
  const f = fixture(t);
  await f.session.startAndRefresh(); await settle();
  f.replies.set('instance.list', () => ({ ok: false, error: 'try again' }));
  f.push(18, ['components']); await settle();
  assert.match(f.session.getSnapshot().error, /try again/);
  f.replies.delete('instance.list'); await f.tick(1000);
  assert.equal(f.session.getSnapshot().error, '');
  assert.equal(f.session.getSnapshot().instances[0].name, `snapshot ${f.count('instance.list')}`);
});

test('single-key pushes use settings.get and preserve other rows; draft merge is scoped to the instance', async t => {
  const f = fixture(t), settings = vue.ref([]), draft = vue.ref({});
  const props = vue.reactive({ instanceId: 'a', settings });
  f.replies.set('settings.list', () => ok([{ key: 'X', value: 'first' }, { key: 'Y', value: 'second' }]));
  f.replies.set('settings.get', ({ key }) => ok({ key, value: 'changed' }));
  f.scope.run(() => {
    f.runtime.useSettingsDraft(props, draft, () => false);
    f.runtime.useInstanceEditorChanges(() => props.instanceId, { settings });
  });
  await settle();
  const sibling = settings.value[1];
  f.push(11, ['settings', 'setting:X']); await settle();
  assert.equal(f.count('settings.get'), 1);
  assert.equal(f.count('settings.list'), 1);
  assert.equal(settings.value[1], sibling);
  assert.deepEqual(draft.value, { X: 'changed', Y: 'second' });
  draft.value.Y = 'local draft';
  f.push(12, ['settings', 'setting:Y']); await settle();
  assert.equal(f.count('settings.get'), 1);
  settings.value = [{ key: 'X', value: 'saved' }, { key: 'Y', value: 'other window' }];
  await settle();
  assert.deepEqual(draft.value, { X: 'saved', Y: 'local draft' });
  props.instanceId = 'b'; props.settings = [{ key: 'Y', value: 'new instance' }];
  await settle();
  assert.deepEqual(draft.value, { Y: 'new instance' });
});

test('world changes refresh only the matching visible editor and catch up on activation', async t => {
  const f = fixture(t), worlds = vue.ref([]), active = vue.ref(true);
  const op = 'instance.world.list';
  f.replies.set(op, () => ok([{ name: `snapshot ${f.count(op)}` }]));
  f.scope.run(() => f.runtime.useInstanceEditorChanges(() => 'a', { worlds, active: () => active.value }));
  await settle();
  assert.equal(f.count(op), 1);
  f.push(11, ['worlds'], 'b'); await settle();
  assert.equal(f.count(op), 1);
  f.push(12, ['worlds']); await settle();
  assert.equal(worlds.value[0].name, 'snapshot 2');
  active.value = false; await settle();
  f.push(13, ['worlds']); await settle();
  assert.equal(f.count(op), 2);
  active.value = true; await settle();
  assert.equal(worlds.value[0].name, 'snapshot 3');
});

const uuid = '0123456789abcdef0123456789abcdef';
const reference = `uuid:${uuid}`;
const secondReference = `uuid:${'a'.repeat(32)}`;
const rawInstance = Object.freeze({ id: 'folder', reference, uuid, name: 'Not an ID' });

test('UUID keys work for wire and UI rows, respect legacy ID precedence and leave other domains alone', async t => {
  const f = fixture(t);
  const rows = [rawInstance, { id: 'old' }, { id: uuid, reference: secondReference }];
  f.replies.set('instance.list', () => ok(rows));
  const { data } = await f.client.execute('instance.list');
  assert.deepEqual(data[0], { ...rawInstance, id: reference, legacyId: 'folder' });
  assert.equal(rawInstance.id, 'folder');
  for (const list of [rows, data]) {
    assert.equal(f.instanceKey(list, 'folder'), reference);
    assert.equal(f.instanceKey(list, reference), reference);
    assert.equal(f.instanceKey(list, 'UUID:01234567-89AB-CDEF-0123-456789ABCDEF'), reference);
    assert.equal(f.instanceKey(list, uuid), secondReference);
    assert.equal(f.instanceKey(list, 'old'), 'old');
    assert.equal(f.instanceKey(list, 'Not an ID'), 'Not an ID');
    assert.equal(f.instanceKey(list, 'unknown'), 'unknown');
  }
  f.replies.set('account.list', () => ok([rawInstance]));
  assert.equal((await f.client.execute('account.list')).data[0].id, 'folder');
  f.replies.set('instance.get', () => ok(rawInstance));
  assert.equal((await f.client.execute('instance.get', { instance: 'folder' })).data.id, reference);
  assert.equal(f.calls.at(-1).parameters.instance, reference);
});

test('first info lookup learns an alias; cache and inflight keys, mutations and nested batch selectors agree', async t => {
  const f = fixture(t);
  f.replies.set('instance.info', () => ok(rawInstance));
  const old = Object.freeze({ instance: 'folder' });
  const first = await f.client.execute('instance.info', old);
  assert.equal(first.data.id, reference);
  assert.equal((await f.client.execute('instance.info', { instance: reference })).data, first.data);
  assert.equal(f.count('instance.info'), 1);
  f.client.invalidate('instance.info');
  await Promise.all([f.client.execute('instance.info', old), f.client.execute('instance.info', { instance: reference })]);
  assert.equal(f.count('instance.info'), 2);
  const conflicts = [];
  f.client.instanceChanges.onConflict((code, id) => conflicts.push([code, id]));
  f.replies.set('api.batch', () => ok({ results: [ok(rawInstance), { ok: false, errorCode: 'stale_write' }] }));
  const batch = await f.client.execute('api.batch', { operations: [
    { operation: 'instance.get', parameters: old },
    { operation: 'resource.install', parameters: { targetInstance: 'folder', resource: 'folder' } },
  ] });
  assert.equal(batch.data.results[0].data.id, reference);
  assert.deepEqual(f.calls.at(-1).parameters.operations[1].parameters, { targetInstance: reference, resource: 'folder' });
  assert.deepEqual(conflicts, [['stale_write', reference]]);
  assert.equal(old.instance, 'folder');
});

test('session migrates saved selection and icons, patches by either key and retains objects across folder changes', async t => {
  const f = fixture(t);
  f.session.replaceInstances([{ id: 'first' }, { id: 'folder' }]);
  f.session.selectInstance('folder');
  const selected = f.session.getSnapshot().selected;
  f.replies.set('instance.icons', () => ok({ icons: [{ id: 'folder', dataUrl: 'icon' }] }));
  await f.session.refreshIcons();
  f.session.replaceInstances([{ id: 'first' }, rawInstance]);
  let snapshot = f.session.getSnapshot();
  assert.equal(snapshot.selectedInstanceId, reference);
  assert.equal(snapshot.selected, selected);
  assert.deepEqual(snapshot.icons, { [reference]: 'icon' });
  f.session.selectInstance('first');
  f.session.selectInstance('folder');
  f.session.updateInstance('folder', { id: 'folder', notes: 'saved' });
  assert.equal(f.session.getSnapshot().selected.notes, 'saved');
  assert.deepEqual(await f.session.refreshIcons(), { [reference]: 'icon' });
  f.session.replaceInstances([{ ...rawInstance, id: 'renamed' }]);
  snapshot = f.session.getSnapshot();
  assert.equal(snapshot.selected, selected);
  assert.equal(snapshot.selected.legacyId, 'renamed');
  assert.equal(snapshot.selected.id, reference);
});

test('instance changes match either key, explicit references win over stale aliases, and legacy pushes still match', async t => {
  const f = fixture(t), changes = [];
  const stop = f.client.instanceChanges.watch(change => changes.push(change));
  await settle();
  f.replies.set('instance.list', () => ok([rawInstance]));
  await f.client.execute('instance.list');
  f.push(11, ['resources'], 'folder');
  assert.equal(changes.at(-1).instance, reference);
  assert.ok(f.affects(changes.at(-1), 'folder', ['resources']));
  const raw = Object.freeze({ kind: 'instance.changed', revision: 12, fields: ['notes'], instance: 'folder', instanceReference: secondReference });
  f.events.get('launcher-stream')({ subscriptionId: 'sub1', events: [raw] });
  assert.equal(changes.at(-1).instance, secondReference);
  assert.ok(f.affects(changes.at(-1), 'folder', ['notes']));
  assert.ok(!f.affects(changes.at(-1), reference, ['notes']));
  assert.equal(raw.instance, 'folder');
  stop();
});

test('task control, task lists and event snapshots use references without changing historical wire data', async t => {
  const f = fixture(t), events = [];
  f.replies.set('instance.list', () => ok([rawInstance]));
  await f.client.execute('instance.list');
  const task = Object.freeze({ taskId: 'task', instanceId: 'folder', createdInstanceId: 'copy', createdInstanceReference: secondReference });
  f.replies.set('neo.task.start', () => ok(task));
  f.replies.set('neo.task.list', () => ok({ tasks: [task] }));
  const start = await f.client.execute('neo.task.start', { operation: 'instance.copy', parameters: { instance: 'folder', name: 'folder' } });
  assert.deepEqual(f.calls.at(-1).parameters.parameters, { instance: reference, name: 'folder' });
  const list = await f.client.execute('neo.task.list');
  const stop = await f.client.onEvent(event => events.push(event));
  f.events.get('launcher-event')({ kind: 'task', task });
  f.events.get('launcher-event')({ kind: 'task', data: task });
  for (const row of [start.data, list.data.tasks[0], events[0].task, events[1].data]) {
    assert.equal(row.instanceId, reference);
    assert.equal(row.createdInstanceId, secondReference);
    assert.equal(row.legacyCreatedInstanceId, 'copy');
    assert.equal(row.taskId, 'task');
  }
  assert.equal(task.createdInstanceId, 'copy');
  stop();
});

test('invalidated list cannot teach aliases; replacing the catalog drops obsolete legacy bindings', async t => {
  const f = fixture(t), stale = Promise.withResolvers();
  f.replies.set('instance.list', () => stale.promise);
  const pending = f.client.execute('instance.list');
  await settle();
  f.client.invalidate('instance.list');
  stale.resolve(ok([rawInstance]));
  await pending;
  await f.client.execute('instance.lock.status', { instance: 'folder' });
  assert.equal(f.calls.at(-1).parameters.instance, 'folder');
  for (const rows of [[rawInstance], [{ id: 'folder', reference: secondReference }], []]) {
    f.replies.set('instance.list', () => ok(rows));
    f.client.invalidate('instance.list');
    await f.client.execute('instance.list');
    await f.client.execute('instance.lock.status', { instance: 'folder' });
    assert.equal(f.calls.at(-1).parameters.instance, rows[0]?.reference || 'folder');
  }
});

test('legacy detail snapshots keep known keys and stream tasks use explicit references', async t => {
  const f = fixture(t);
  f.replies.set('instance.list', () => ok([rawInstance]));
  await f.client.execute('instance.list');
  f.replies.set('instance.get', () => ok({ id: 'folder' }));
  const detail = await f.client.execute('instance.get', { instance: 'folder' });
  assert.equal(detail.data.id, reference);
  assert.equal(detail.data.legacyId, 'folder');
  const batches = [];
  const stop = await f.client.onStream(batch => batches.push(batch));
  const task = { instanceId: 'folder', createdInstanceId: '', createdInstanceReference: secondReference };
  f.events.get('launcher-stream')({ events: [{ kind: 'task', task }] });
  const normalized = batches[0].events[0].task;
  assert.equal(normalized.instanceId, reference);
  assert.equal(normalized.createdInstanceId, secondReference);
  stop();
});
