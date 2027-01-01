// SPDX-License-Identifier: MPL-2.0
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { stripTypeScriptTypes } from 'node:module';
import test from 'node:test';
import { computed, nextTick, ref, watch } from 'vue';

// Exercise the same handlers used by both resource views, without the desktop bridge.
const source = readFileSync(new URL('../src/themes/pcl/pages/instance/PclInstanceResourceView.vue', import.meta.url), 'utf8');
function section(from, to) {
  const start = source.indexOf(from), end = source.indexOf(to, start + 1);
  assert.ok(start >= 0 && end > start);
  return source.slice(start, end);
}
const code = stripTypeScriptTypes(
  section('function resourceRef(', 'async function loadResourceIcons(') +
  section('const filtered =', 'const selectedCount =') +
  section('const visibleKeys =', 'function lockTargets(') +
  section('function clearSelected(', 'async function removeSelected(')
);
function fixture() {
  const rows = ['a', 'b', 'c', 'd'].map((id, i) => ({ id, name: 'Example', fileName: id + '.jar', category: i < 2 ? 'pair' : '' }));
  const calls = [];
  const env = { computed, watch, resources: ref(rows), props: { kind: 'mods' }, selected: ref(new Set()),
    query: ref(''), categoryFilter: ref('__all__'), dropTarget: ref(null),
    updatesPanel: ref({ check: files => calls.push(files), pending: false }) };
  const handlers = Function(...Object.keys(env), code +
    ' return { allVisible, someVisible, selectVisible, toggleSelected, clearSelected, checkOne };')(...Object.values(env));
  return { ...env, ...handlers, rows, calls, keys: () => [...env.selected.value] };
}

test('selection follows visible rows, including category and search changes', async () => {
  const f = fixture();
  f.selectVisible(true);
  assert.ok(f.allVisible.value);
  f.categoryFilter.value = 'pair';
  await nextTick();
  assert.deepEqual(f.keys(), ['a', 'b']);
  f.query.value = 'b.jar';
  await nextTick();
  assert.deepEqual(f.keys(), ['b']);
  f.query.value = '';
  await nextTick();
  assert.ok(f.someVisible.value && !f.allVisible.value);
  f.selectVisible(false);
  assert.deepEqual(f.keys(), []);
});

test('reverse Shift range, deselection, and anchor reset', () => {
  const f = fixture();
  f.toggleSelected(f.rows[3], false);
  f.toggleSelected(f.rows[1], true);
  assert.deepEqual(f.keys().sort(), ['b', 'c', 'd']);
  f.toggleSelected(f.rows[2], true);
  assert.deepEqual(f.keys(), ['b']);
  f.clearSelected();
  f.toggleSelected(f.rows[0], true);
  assert.deepEqual(f.keys(), ['a']);
});

test('single check ignores the batch and never broadens a missing file to all mods', () => {
  const f = fixture();
  f.selectVisible(true);
  f.checkOne(f.rows[1]);
  f.checkOne({});
  f.checkOne({ ...f.rows[2], lockUpdate: true });
  f.updatesPanel.value.pending = true;
  f.checkOne(f.rows[3]);
  assert.deepEqual(f.calls, [['b.jar']]);
  assert.ok(f.allVisible.value);
});
