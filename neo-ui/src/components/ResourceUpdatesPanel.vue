<!-- SPDX-License-Identifier: MPL-2.0 -->
<template>
  <q-expansion-item :label="t('neo.auto2.k4f2b231d46')" icon="update" class="q-my-md">
    <div class="q-pa-md">
      <div class="row q-gutter-sm">
        <q-btn color="primary" :label="t('neo.auto2.ka6df38586d')" :disable="busy || pending" @click="check" />
        <q-btn flat :label="t('neo.auto2.kc6a3e864d6')" :disable="busy || pending || !planId" @click="discard" />
      </div>
      <q-banner v-if="message" class="bg-grey-9 q-my-md">{{ message }}</q-banner>
      <q-list v-if="items.length" bordered separator>
        <q-item v-for="item in items" :key="updateId(item)">
          <q-item-section>
            <q-checkbox v-model="selected" dark :val="updateId(item)" :disable="busy || pending || !updateId(item)" />
            <q-item-label>{{ item.name || item.fileName || item.id || item.itemId }}</q-item-label>
            <q-item-label caption>{{ item.currentVersion || item.version || '' }} → {{ item.target?.version || item.latestVersion || item.newVersion || '' }}</q-item-label>
          </q-item-section>
        </q-item>
      </q-list>
      <q-btn v-if="items.length" color="primary" :label="t('neo.auto2.k5e1d738895')" :disable="busy || pending || !planId || !selected.length" class="q-mt-md" @click="apply" />
      <q-banner v-if="error" class="bg-red-9 q-mt-md">{{ error }}</q-banner>
    </div>
  </q-expansion-item>
</template>
<script setup lang="ts">
import { onBeforeUnmount, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import { onResourceChanged } from '../common/runtime/resource-events';
import { matchesLock } from '../common/runtime/resource-update-lock';

const { t } = useI18n();
const props = defineProps<{ instance: string; kind: string; busy: boolean; execute: (op: string, p?: Record<string, unknown>) => Promise<any> }>();
const emit = defineEmits<{ applied: [] }>();
const items = ref<any[]>([]), selected = ref<string[]>([]), planId = ref('');
const message = ref(''), error = ref(''), pending = ref(false);
let generation = 0;
function updateId(item: any) { return String(item?.itemId || item?.id || item?.fileName || ''); }
function reset() {
  generation++;
  pending.value = false;
  items.value = [];
  selected.value = [];
  planId.value = message.value = error.value = '';
}
watch([() => props.instance, () => props.kind], reset, { flush: 'sync' });
const stop = onResourceChanged(event => {
  if (!matchesLock(event, props.instance, props.kind)) return;
  const stale = pending.value || !!planId.value || !!message.value;
  reset();
  if (stale) message.value = t('resource.lockPlanChanged');
});
onBeforeUnmount(() => { stop(); reset(); });

async function run(action: (token: number) => Promise<void>) {
  if (props.busy || pending.value) return;
  const token = ++generation;
  pending.value = true;
  error.value = '';
  try { await action(token); }
  catch (e) { if (token === generation) error.value = String(e); }
  finally { if (token === generation) pending.value = false; }
}
function check() {
  return run(async token => {
    const result = await props.execute('resource.updates.check', { instance: props.instance, kind: props.kind });
    if (token !== generation) return;
    planId.value = result.planId || result.id || '';
    items.value = (result.items || result.updates || []).filter((item: any) => !item.lockUpdate);
    selected.value = items.value.map(updateId).filter(Boolean);
    message.value = items.value.length ? t('neo.extra.updatesFound', { count: items.value.length }) : t('neo.auto2.k5f3e4d9f2f');
  });
}
function apply() {
  if (!planId.value || !selected.value.length) return;
  return run(async token => {
    const result = await props.execute('resource.updates.apply', { planId: planId.value, items: [...selected.value] });
    if (token !== generation) return;
    reset();
    message.value = result.message || t('neo.auto2.k264e824404');
    emit('applied');
  });
}
function discard() {
  if (!planId.value) return;
  return run(async token => {
    await props.execute('resource.updates.discard', { planId: planId.value });
    if (token === generation) reset();
  });
}
</script>
