// SPDX-License-Identifier: MPL-2.0
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { stripTypeScriptTypes } from 'node:module';
import test from 'node:test';
import { bindingKey, bindingWithKey, unbound } from '../src/themes/pcl/pages/instance/keybinding-layout.ts';

const source = readFileSync(new URL('../src/themes/pcl/pages/instance/PclKeybindingEditor.vue', import.meta.url), 'utf8');
const handler = source.slice(source.indexOf('function selectKey('), source.indexOf('async function edit('));
function clickKeys(original, ...keys) {
  const draft = { value: original };
  const select = new Function('editing', 'draft', 'draftOf', 'bindingWithKey', stripTypeScriptTypes(handler) + '\nreturn selectKey;')(
    { value: { value: original } }, draft, control => control.value, bindingWithKey);
  for (const key of keys) select(bindingKey(key));
  return draft.value;
}

test('key editor composes successive clicks in modern and legacy formats', () => {
  assert.equal(clickKeys('key.keyboard.f', '29', '34'), 'key.keyboard.g:CONTROL');
  assert.equal(clickKeys('0', '29', '34'), '34:CONTROL:29');
  assert.equal(clickKeys('key.keyboard.g:CONTROL', '29', '34'), 'key.keyboard.g');
  assert.equal(clickKeys('46:CONTROL:29', '42', '34'), '34:SHIFT:42');
  assert.equal(bindingWithKey('34:CONTROL:29', unbound), '0');
});
