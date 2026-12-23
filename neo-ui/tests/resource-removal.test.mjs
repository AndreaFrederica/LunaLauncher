// SPDX-License-Identifier: MPL-2.0
import assert from 'node:assert/strict';
import { readFileSync, readdirSync } from 'node:fs';
import { stripTypeScriptTypes } from 'node:module';
import test from 'node:test';

const src = new URL('../src/', import.meta.url);
const read = path => readFileSync(new URL(path, src), 'utf8').replaceAll('\r\n', '\n');
const dialog = stripTypeScriptTypes(read('common/confirm-action.ts')).replace(/^export /gm, '');
const pcl = 'themes/pcl/pages/instance/PclInstanceResourceView.vue';
const xmcl = 'themes/xmcl-port/pages/XmclResourceWorkspace.vue';
const endfield = 'themes/endfield/pages/EndfieldInstancePage.vue';

// Run the actual page handlers with the asynchronous window.confirm installed by Tauri.
function fixture(path, batch, confirm) {
  const source = read(path);
  const section = (from, to) => {
    const start = source.indexOf(from), end = source.indexOf(to, start + 1);
    assert.ok(start >= 0 && end > start);
    return source.slice(start, end);
  };
  const code = path === pcl
    ? section('function resourceRef(', 'async function loadResourceIcons(') +
      section('async function remove(', 'function toggleSelected(') +
      section('async function removeSelected(', 'function resetResources(')
    : path === xmcl ? section('async function remove(', 'async function inspect(')
    : section('async function removeResource(', 'async function openResourceDownload(');
  const files = ['first.jar', 'second.jar'];
  const resources = { value: files.map(fileName => ({ name: 'Same display name', fileName })) };
  const calls = [];
  const props = {
    instance: path === endfield ? { id: 'fixture' } : 'fixture', kind: 'mods', busy: false,
    execute: async (op, args) => calls.push({ op, ...args }),
  };
  const noop = () => {};
  const env = {
    window: { confirm }, props, resources, selected: { value: new Set(files) }, locking: { value: false },
    resourceKind: { value: 'mods' }, localBusy: { value: false }, error: {}, t: key => key,
    load: noop, loadLocal: noop, loadResources: noop, emit: noop,
  };
  const handler = batch ? 'removeSelected' : path === endfield ? 'removeResource' : 'remove';
  const api = Function(...Object.keys(env), `${dialog}
    let resourceRequest = 0, resourceRequestToken = 0;
    ${stripTypeScriptTypes(code)}
    return { run: () => ${handler}(resources.value[0]), refresh() { resourceRequest++; resourceRequestToken++; } };`
  )(...Object.values(env));
  return { ...api, calls, props, files };
}

for (const [name, path, batch] of [['PCL single', pcl, false], ['PCL batch', pcl, true],
  ['Neo', xmcl, false], ['Endfield', endfield, false]]) {
  test(name + ' waits for OK, ignores duplicate clicks and cancels on resource changes', async () => {
    for (const choice of ['cancel', 'refresh', 'ok']) {
      const prompt = Promise.withResolvers();
      let count = 0;
      const f = fixture(path, batch, () => { count++; return prompt.promise; });
      const removal = f.run();
      const duplicate = f.run();
      await new Promise(resolve => setImmediate(resolve));
      assert.equal(count, 1);
      assert.deepEqual(f.calls, []);
      if (choice === 'refresh') f.refresh();
      prompt.resolve(choice !== 'cancel');
      await Promise.all([removal, duplicate]);
      const files = choice === 'ok' ? f.files.slice(0, batch ? 2 : 1) : [];
      assert.deepEqual(f.calls, files.map(resource => ({
        op: 'resource.remove', instance: 'fixture', kind: 'mods', resource, confirm: true,
      })));
    }
  });
}

test('browser confirmation works and failed or ambiguous results never authorize removal', async () => {
  for (const answer of [true, false, undefined, 'OK', Promise.reject(new Error('dialog unavailable'))]) {
    const f = fixture(pcl, false, () => answer);
    await f.run();
    assert.equal(f.calls.length, answer === true ? 1 : 0);
  }
});

test('Neo UI pages always await the shared confirmation', () => {
  for (const file of readdirSync(src, { recursive: true })) {
    if (!/\.(vue|ts)$/.test(file) || file.endsWith('confirm-action.ts')) continue;
    const source = read(file.replaceAll('\\', '/'));
    assert.doesNotMatch(source, /window\.confirm\s*\(/, file);
    assert.doesNotMatch(source, /(?<!await )\bconfirmAction\s*\(/, file);
  }
});
