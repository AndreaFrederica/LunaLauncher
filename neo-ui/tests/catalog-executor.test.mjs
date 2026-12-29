// SPDX-License-Identifier: MPL-2.0
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { readdirSync, readFileSync } from 'node:fs';
import { setImmediate } from 'node:timers/promises';
import { transformSync } from 'esbuild';
import * as vue from 'vue';
import { parse, compileScript } from 'vue/compiler-sfc';

const source = file => readFileSync(new URL('../src/' + file, import.meta.url), 'utf8');
function load(code) {
  const exports = {};
  const module = { exports };
  const require = id => id === 'vue' ? vue : {
    useI18n: () => ({ t: key => key }), useInstanceEditorChanges: () => {},
  };
  const js = transformSync(code, { loader: 'ts', format: 'cjs' }).code;
  new Function('module', 'exports', 'require', js)(module, exports, require);
  return module.exports;
}
const { createCatalogExecutor, createBusyTracker } = load(source('common/runtime/catalog-executor.ts'));

test('overlapping Endfield actions stay busy through background polls and out-of-order completion', () => {
  const busy = vue.ref(false);
  const begin = createBusyTracker(busy);
  const launch = begin('instance.launch');
  const save = begin('settings.set');
  begin('neo.task.status')();
  assert.equal(busy.value, true);
  save();
  assert.equal(busy.value, true);
  launch();
  assert.equal(busy.value, false);
  const finish = begin('settings.get');
  assert.equal(busy.value, false);
  finish();
});

// Run the real panel setup, watchers and mount hooks without a native window.
function mount(t, file, props) {
  const filename = 'themes/pcl/pages/' + file + '.vue';
  const { descriptor } = parse(source(filename), { filename });
  const component = load(compileScript(descriptor, { id: file }).content).default;
  component.render = () => null;
  const renderer = vue.createRenderer({ createComment: () => ({}), insert() {}, remove() {} });
  const app = renderer.createApp(component, props);
  const vm = app.mount({});
  t.after(() => app.unmount());
  return vm.$.setupState;
}

function catalog(call, active = false) {
  const busy = vue.ref(active);
  const finished = [];
  const execute = createCatalogExecutor(call, busy, op => new Error('busy ' + op), op => finished.push(op));
  return { busy, finished, execute };
}

test('new page queries require explicit concurrency review', async () => {
  // Check literal query names in CI without granting runtime access by suffix.
  const queries = new Set();
  for (const file of readdirSync(new URL('../src/', import.meta.url), { recursive: true })) {
    if (!/\.(vue|ts)$/.test(file)) continue;
    const calls = source(file).matchAll(/\b(?:execute|catalogExecute)\s*\(\s*['"]([\w.-]+\.(?:get|list|read|status|info|versions|subscribe|catalog))['"]/g);
    for (const [, op] of calls) queries.add(op);
  }
  assert.ok(queries.has('settings.get'));
  const { execute } = catalog(async op => op, true);
  for (const op of queries) assert.equal(await execute(op), op);
});

test('Java panel reads launcher settings and scans during another task', async t => {
  const calls = [];
  const { execute, busy, finished } = catalog(async (op, params) => {
    calls.push([op, params.key]);
    if (op === 'java.refresh') return [{ path: 'jdk/bin/java' }];
    return { value: false };
  }, true);
  const panel = mount(t, 'settings/PclJavaPanel', {
    execute, busy: true, settings: [], scope: { scope: 'instance', instance: 'demo' },
  });
  await setImmediate();
  assert.equal(panel.error, '');
  assert.equal(panel.automatic, false);
  assert.equal(panel.installed[0].path, 'jdk/bin/java');
  assert.deepEqual(calls.filter(([op]) => op === 'settings.get'), [['settings.get', 'AutomaticJavaSwitch']]);
  assert.equal(busy.value, true);
  assert.deepEqual(finished, []);
});

test('server settings load concurrently without acquiring the foreground lock', async t => {
  const keys = [];
  const { execute, finished } = catalog(async (op, params) => {
    if (op === 'settings.get') keys.push(params.key);
    return { value: 'demo' };
  });
  const panel = mount(t, 'instance/PclServerPanel', {
    execute, busy: false, instance: { id: 'demo' }, consoleLines: [], consoleState: '',
  });
  await setImmediate();
  assert.equal(panel.error, '');
  assert.deepEqual(keys, ['StopCommand', 'AuthlibInjectorEnabled', 'AuthlibInjectorApiUrl']);
  assert.deepEqual(finished, []);
});

test('screenshot thumbnails load in bounded parallel batches', async t => {
  let pending = 0, peak = 0;
  const { execute } = catalog(async op => {
    if (op === 'instance.screenshot.list') return Array.from({ length: 11 }, (_, name) => ({ name }));
    peak = Math.max(peak, ++pending);
    await Promise.resolve();
    pending--;
    return { content: 'image' };
  }, true);
  const panel = mount(t, 'instance/PclInstanceExtras', { execute, busy: true, instance: 'demo', section: 'screenshots' });
  await setImmediate();
  assert.equal(peak, 4);
  assert.equal(panel.screenshots.filter(shot => shot.thumbnail).length, 11);
});

test('failed queries preserve the active write and unclassified requests stay exclusive', async () => {
  let rejectWrite;
  const { execute, busy, finished } = catalog(async op => {
    if (op === 'settings.set') return new Promise((_, reject) => { rejectWrite = reject; });
    throw new Error('backend error');
  });
  const write = execute('settings.set');
  await assert.rejects(execute('settings.get'), /backend error/);
  for (const op of ['java.select', 'instance.delete', 'unknown']) await assert.rejects(execute(op), /busy/);
  assert.equal(busy.value, true);
  assert.deepEqual(finished, []);
  rejectWrite(new Error('write failed'));
  await assert.rejects(write, /write failed/);
  assert.equal(busy.value, false);
  assert.deepEqual(finished, ['settings.set']);
});

test('deleting an instance releases the shell before reconciliation and retires the removed editor', async () => {
  const app = source('App.vue');
  const handlers = app.slice(app.indexOf('watch(() => selected.value?.id,'), app.indexOf('async function create('));
  const { setup } = load(
    "import {watch, ref, computed} from 'vue'; export function setup(instances, launcherSession, call) {" +
    `
      const selected=computed(()=>instances.value[0]), page=ref('manage'), scope=ref('launcher');
      const busy=ref(false), error=ref(''), instanceDetails=ref({id:'a'}), launchState=ref('launch');
      const launchQueue=ref([{id:'a'},{id:'b'}]), editWindows=ref([]), sessions=new Map(), detailCache=new Map();
      const launcher={invalidate(){}}, t=String, message=String, setLaunchState=value=>launchState.value=value;
      let refreshGeneration=0, resourceRequest=0, consoleInstance='', launchInFlight=false, preparingLaunch=false;
      const notice=ref(), device=ref(), status=ref(), taskSnapshot=ref(), taskCenterOpen=ref(), resourcesLoading=ref();
      const notes=ref(), components=ref(), componentError=ref(), resources=ref(), resourceError=ref();
      const logFiles=ref(), logFile=ref(), fileLog=ref();
    ` + handlers + 'return {run,page,busy,error,instanceDetails,launchQueue,launchState}; }');
  for (const scenario of ['active', 'external-first', 'last', 'other', 'failed']) {
    const instances = vue.ref(scenario === 'last' ? [{id:'a'}] : [{id:'a'}, {id:'b'}]);
    const replaceInstances = rows => { instances.value = rows; };
    const session = { replaceInstances, refresh: () => new Promise(() => {}) };
    const scope = vue.effectScope();
    const ui = scope.run(() => setup(instances, session, async op => {
      assert.equal(op, 'instance.delete');
      if (scenario === 'failed') throw new Error('locked');
      if (scenario === 'external-first') { replaceInstances([{id:'b'}]); await vue.nextTick(); }
    }));
    const id = scenario === 'other' ? 'b' : 'a';
    await ui.run('instance.delete', {instance:id, confirm:true});
    await vue.nextTick();
    assert.equal(ui.busy.value, false);
    assert.equal(ui.error.value, scenario === 'failed' ? 'Error: locked' : '');
    const kept = scenario === 'failed' || scenario === 'other';
    assert.equal(ui.page.value, kept ? 'manage' : 'instances');
    assert.equal(ui.instanceDetails.value?.id, kept ? 'a' : undefined);
    assert.equal(instances.value[0]?.id, kept ? 'a' : scenario === 'last' ? undefined : 'b');
    assert.equal(ui.launchState.value, scenario === 'last' ? 'download' : 'launch');
    assert.equal(ui.launchQueue.value.some(item => item.id === id), scenario === 'failed');
    scope.stop();
  }
});
