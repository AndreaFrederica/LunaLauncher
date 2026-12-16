import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { stripTypeScriptTypes } from 'node:module';
import { createApp, ref, watch, nextTick, inject } from 'vue';

const source = path => readFileSync(new URL('../src/' + path, import.meta.url), 'utf8');
const selection = stripTypeScriptTypes(source('composables/useGroupSelection.ts'))
  .replace(/^import .*$/m, '').replace('export function', 'function');
const app = source('App.vue');
const chooser = stripTypeScriptTypes(app.slice(app.indexOf('async function moveInstanceToGroup('), app.indexOf('const packQueue =')));
function fixture() {
  const instances = ref([{ id: 'a', group: 'One' }, { id: 'b', group: 'Two' }, { id: 'c', group: '' }]);
  const prompts = [], answers = [], writes = [];
  const env = {
    ref, watch, inject, nextTick, instances, busy: ref(false), dialog: ref(false),
    neoUiPreferences:{instanceFolders:['Empty']}, t:k=>k, message:String, error:ref(''), isPclShell:ref(false),
    ask:(...params)=>{ prompts.push(params); return answers.shift(); },
    catalogExecute:async (...args)=>{ writes.push(args); if (args[1].group === 'Locked') throw Error('locked'); },
    launcher:{invalidate(){}}, refresh:async()=>{},
  };
  const { useGroupSelection, moveInstanceToGroup } = Function(...Object.keys(env),
    selection + '\n' + chooser + '\nreturn {useGroupSelection,moveInstanceToGroup}')(...Object.values(env));
  const root = createApp({});
  root.provide('moveInstanceGroupBatch', ids => moveInstanceToGroup(undefined, ids));
  return { ...env, answers, prompts, writes, ...root.runWithContext(() => useGroupSelection(() => instances.value)) };
}

test('select filtered rows across groups, deduplicate, prune missing rows and create a group', async () => {
  const p = fixture();
  p.selectVisible(p.instances.value.slice(0,2));
  p.selectVisible(p.instances.value.slice(1));
  p.instances.value.splice(1,1);
  await nextTick();
  assert.deepEqual(p.selectedIds.value, ['a','c']);
  p.answers.push(0,'  New   group ');
  await p.moveSelected();
  assert.ok(p.prompts[0][3].some(item => item.value === 'Empty'));
  assert.deepEqual(p.writes, [['instance.group-many',{instances:['a','c'],group:'New group'}]]);
  assert.deepEqual(p.selectedIds.value,[]);
});

test('cancel and write rejection retain selection, ungroup is a separate explicit choice', async () => {
  const p = fixture();
  p.toggleSelected(p.instances.value[1]);
  p.answers.push(null,0,null,'Locked','');
  await p.moveSelected();
  await p.moveSelected();
  assert.equal(p.writes.length,0);
  await p.moveSelected();
  assert.deepEqual(p.selectedIds.value,['b']);
  assert.match(p.error.value,/locked/);
  await p.moveSelected();
  assert.equal(p.writes[1][1].group,'');
  assert.deepEqual(p.selectedIds.value,[]);
});
