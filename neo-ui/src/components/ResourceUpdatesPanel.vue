<!-- SPDX-License-Identifier: MPL-2.0 -->
<template>
  <q-expansion-item v-model="expanded" :label="t('neo.auto2.k4f2b231d46')" icon="update" class="q-my-md">
    <q-dialog :model-value="!!candidate" @update:model-value="cancelChoice">
      <q-card v-if="candidate" dark class="provider-picker">
        <q-card-section>
          <div class="row items-center justify-between">
            <strong class="text-h6">{{ t('modProvider.title') }}</strong>
            <span>{{ position + 1 }} / {{ candidates.length }}</span>
          </div>
          <p>{{ t('modProvider.description', { name: candidate.name || candidate.fileName }) }}</p>
          <small>{{ candidate.fileName }}</small>
        </q-card-section>
        <q-card-section class="column q-pt-none">
          <q-radio dark v-model="provider" val="modrinth" label="Modrinth" />
          <q-radio dark v-model="provider" val="curseforge" label="CurseForge" />
          <q-radio dark v-model="provider" val="hangar" disable :label="t('modProvider.hangar')" />
          <q-checkbox dark v-model="fallback" :label="t('modProvider.fallback')" />
        </q-card-section>
        <q-card-actions align="right" class="q-pa-md">
          <q-btn flat :label="t('modProvider.skip')" @click="choose(false, false)" />
          <q-btn flat :label="t('modProvider.skipAll')" @click="choose(false, true)" />
          <q-btn outline color="primary" :label="t('modProvider.all')" @click="choose(true, true)" />
          <q-btn color="primary" :label="t('modProvider.confirm')" @click="choose(true, false)" />
        </q-card-actions>
      </q-card>
    </q-dialog>
    <div class="q-pa-md">
      <div class="row q-gutter-sm">
        <q-btn color="primary" :loading="pending" :label="t('xmcl.resource.checkUpdates')" :disable="busy || pending" @click="check" />
        <q-btn flat :label="t('neo.auto2.kc6a3e864d6')" :disable="busy || pending || !planId" @click="discard" />
      </div>
      <q-banner v-if="message" class="bg-grey-9 text-white q-my-md">{{ message }}</q-banner>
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
import { computed, onBeforeUnmount, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import { onResourceChanged } from '../common/runtime/resource-events';
import { matchesLock } from '../common/runtime/resource-update-lock';

const { t } = useI18n();
const props = defineProps<{ instance: string; kind: string; busy: boolean; execute: (op: string, p?: Record<string, unknown>) => Promise<any> }>();
const emit = defineEmits<{ applied: [] }>();
const items = ref<any[]>([]), selected = ref<string[]>([]), planId = ref('');
const message = ref(''), error = ref(''), pending = ref(false);
const expanded = ref(false);
const candidates = ref<{ name: string; fileName: string }[]>([]);
const position = ref(0), provider = ref('modrinth'), fallback = ref(true);
const candidate = computed(() => candidates.value[position.value]);
type Batch = { provider: string; fallback: boolean; files: string[] };
let batches: Batch[] = [];
let finishChoice: ((value: Batch[] | null) => void) | undefined;
function cancelChoice() {
  finishChoice?.(null);
  finishChoice = undefined;
  candidates.value = [];
}
function choose(confirm: boolean, all: boolean) {
  if (!candidate.value) return;
  const end = all ? candidates.value.length : position.value + 1;
  if (confirm) {
    let batch = batches.find(b => b.provider === provider.value && b.fallback === fallback.value);
    if (!batch) {
      batch = { provider: provider.value, fallback: fallback.value, files: [] };
      batches.push(batch);
    }
    batch.files.push(...candidates.value.slice(position.value, end).map(item => item.fileName));
  }
  position.value = end;
  provider.value = 'modrinth';
  fallback.value = true;
  if (!candidate.value) {
    finishChoice?.(batches);
    finishChoice = undefined;
    candidates.value = [];
  }
}
function releasePlan(id: string) {
  if (id) void props.execute('resource.updates.discard', { planId: id }).catch(() => {});
}
let generation = 0;
function updateId(item: any) { return String(item?.itemId || item?.id || item?.fileName || ''); }
function reset() {
  generation++;
  cancelChoice();
  releasePlan(planId.value);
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
  expanded.value = true;
  return run(async token => {
    const scope = { instance: props.instance, kind: props.kind };
    if (planId.value) await props.execute('resource.updates.discard', { planId: planId.value });
    if (token !== generation) return;
    let refreshed = false;
    planId.value = message.value = '';
    items.value = [];
    const unresolved: string[] = [];
    if (scope.kind === 'mods') {
      const rows = await props.execute('resource.list', { ...scope, includeIcons: false });
      if (token !== generation) return;
      position.value = 0;
      provider.value = 'modrinth';
      fallback.value = true;
      batches = [];
      candidates.value = rows.filter((r: any) => r.status === 'no-metadata' && !r.metadata && !r.lockUpdate &&
        r.type !== 'folder' && !r.decorations?.symbolicLink && /\.(jar|zip|litemod)(\.disabled)?$/i.test(r.fileName));
      if (candidate.value) {
        const choices = await new Promise<Batch[] | null>(resolve => { finishChoice = resolve; });
        if (!choices || token !== generation) return;
        for (const batch of choices) {
          const result = await props.execute('resource.metadata.resolve', { instance: scope.instance, ...batch });
          if (token !== generation) return;
          unresolved.push(...result.unresolved);
          if (result.resolved.length) refreshed = true;
        }
      }
    }
    const result = await props.execute('resource.updates.check', scope);
    if (token !== generation) { releasePlan(result.planId); return; }
    planId.value = result.planId || result.id || '';
    items.value = (result.items || result.updates || []).filter((item: any) => !item.lockUpdate);
    selected.value = items.value.map(updateId).filter(Boolean);
    message.value = items.value.length ? t('neo.extra.updatesFound', { count: items.value.length }) : t('neo.auto2.k5f3e4d9f2f');
    if (unresolved.length) message.value += ' · ' + t('modProvider.unresolved', { files: unresolved.join(', ') });
    if (!items.value.length && planId.value) {
      await props.execute('resource.updates.discard', { planId: planId.value });
      if (token !== generation) return;
      planId.value = '';
    }
    if (refreshed) emit('applied');
  });
}
function apply() {
  if (!planId.value || !selected.value.length) return;
  return run(async token => {
    const result = await props.execute('resource.updates.apply', { planId: planId.value, items: [...selected.value] });
    if (token !== generation) return;
    planId.value = '';
    reset();
    if (result.complete === false) error.value = result.results.filter((r: any) => r.error).map((r: any) => r.error).join(' · ');
    else message.value = result.message || t('neo.auto2.k264e824404');
    emit('applied');
  });
}
function discard() {
  if (!planId.value) return;
  return run(async token => {
    await props.execute('resource.updates.discard', { planId: planId.value });
    if (token === generation) { planId.value = ''; reset(); }
  });
}
defineExpose({ check });
</script>
<style scoped>
.provider-picker {
  background: #202832;
  color: #eef3fa;
  border: 1px solid #475463;
  border-radius: 10px;
  width: 530px; max-width: 94vw; overflow-wrap: anywhere; }
.provider-picker p { margin: 12px 0 4px; }
.provider-picker small { opacity: .75; }
</style>
