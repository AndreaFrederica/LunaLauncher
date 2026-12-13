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
function fixture(t) {
  const timers = new Map(), events = new Map(), calls = [], replies = new Map();
  const clock = { setTimeout(fn, ms) { timers.set(fn, ms); return fn; }, clearTimeout(fn) { timers.delete(fn); } };
  const changes = load('client/instance-changes', clock, 'createInstanceChanges, affects');
  const { createLunaClient } = load('client/core', { ...clock, ...changes, formatError: String }, 'createLunaClient');
  const { createLunaSession } = load('client/session', { ...clock, ...changes }, 'createLunaSession');
  const count = name => calls.filter(call => call.operation === name).length;
  const client = createLunaClient({ transport: {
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
  const runtime = load('common/runtime/launcher-runtime', { ...vue, ...clock, ...changes, launcher: client, isTauri: () => true },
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
  return { client, session, runtime, scope, calls, count, events, timers, replies, push, tick, ...changes };
}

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
