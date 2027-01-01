<!-- SPDX-License-Identifier: MPL-2.0 -->
<template>
  <q-expansion-item
    v-model="expanded"
    :label="t('neo.auto2.k4f2b231d46')"
    icon="update"
    class="resource-updates-panel q-my-md"
    header-class="resource-updates-panel__header"
  >
    <q-dialog :model-value="!!candidate" @update:model-value="cancelChoice">
      <q-card v-if="candidate" class="pcl-dialog provider-picker">
        <q-card-section>
          <div class="row items-center justify-between">
            <strong class="text-h6">{{ t('modProvider.title') }}</strong>
            <span>{{ position + 1 }} / {{ candidates.length }}</span>
          </div>
          <p>{{ t('modProvider.description', { name: candidate.name || candidate.fileName }) }}</p>
          <small>{{ candidate.fileName }}</small>
        </q-card-section>
        <q-card-section class="column q-pt-none">
          <q-radio v-model="provider" val="modrinth" label="Modrinth" />
          <q-radio v-model="provider" val="curseforge" label="CurseForge" />
          <q-radio v-model="provider" val="hangar" disable :label="t('modProvider.hangar')" />
          <q-checkbox v-model="fallback" :label="t('modProvider.fallback')" />
        </q-card-section>
        <q-card-actions align="right" class="q-pa-md">
          <q-btn flat :label="t('modProvider.skip')" @click="choose(false, false)" />
          <q-btn flat :label="t('modProvider.skipAll')" @click="choose(false, true)" />
          <q-btn outline color="primary" :label="t('modProvider.all')" @click="choose(true, true)" />
          <q-btn color="primary" :label="t('modProvider.confirm')" @click="choose(true, false)" />
        </q-card-actions>
      </q-card>
    </q-dialog>

    <div class="resource-updates-panel__body">
      <div class="resource-updates-panel__toolbar">
        <q-btn
          v-if="hasSelection"
          color="primary"
          unelevated
          :loading="pending"
          :label="t('resource.checkSelectedUpdates', { count: normalizedSelectedFiles.length })"
          :disable="busy || pending"
          @click="check(normalizedSelectedFiles)"
        />
        <q-btn
          :color="hasSelection ? undefined : 'primary'"
          :unelevated="!hasSelection"
          :outline="hasSelection"
          :loading="pending && !hasSelection"
          :label="hasSelection ? t('resource.checkAllUpdates') : t('xmcl.resource.checkUpdates')"
          :disable="busy || pending"
          @click="check([])"
        />
        <q-btn
          v-if="planId"
          flat
          :label="t('neo.auto2.kc6a3e864d6')"
          :disable="busy || pending"
          @click="discard"
        />
      </div>

      <div v-if="message || unresolvedFiles.length" class="resource-updates-panel__banner">
        <div v-if="message" class="resource-updates-panel__summary">{{ message }}</div>
        <details v-if="unresolvedFiles.length" class="resource-updates-panel__unresolved">
          <summary>{{ t('resource.unresolvedCount', { count: unresolvedFiles.length }) }}</summary>
          <div class="resource-updates-panel__unresolved-list">{{ unresolvedFiles.join(', ') }}</div>
        </details>
      </div>

      <div v-if="items.length" class="resource-updates-panel__controls">
        <q-input
          v-model="searchQuery"
          dense
          outlined
          clearable
          class="resource-updates-panel__search"
          :placeholder="t('resource.searchUpdates')"
        >
          <template #prepend><q-icon name="search" /></template>
        </q-input>
        <div class="resource-updates-panel__selection-actions">
          <q-btn flat dense :label="t('resource.selectAll')" :disable="busy || pending || !filteredItems.length" @click="selectAllVisible" />
          <q-btn flat dense :label="t('resource.deselectAll')" :disable="busy || pending || !filteredItems.length" @click="deselectAllVisible" />
          <span class="resource-updates-panel__count">{{ selected.length }} / {{ items.length }}</span>
        </div>
      </div>

      <q-list v-if="filteredItems.length" bordered separator class="resource-updates-panel__list">
        <q-item
          v-for="item in filteredItems"
          :key="updateId(item)"
          clickable
          class="resource-updates-panel__row"
          :class="{ 'resource-updates-panel__row--selected': isSelected(item) }"
          @click="toggleItem(item)"
        >
          <q-item-section side>
            <q-checkbox
              v-model="selected"
              dense
              :val="updateId(item)"
              :disable="busy || pending || !updateId(item)"
              @click.stop
            />
          </q-item-section>
          <q-item-section>
            <q-item-label class="resource-updates-panel__title">
              {{ item.name || item.fileName || item.id || item.itemId }}
            </q-item-label>
            <q-item-label caption class="resource-updates-panel__version">
              <span>{{ currentVersionLabel(item) }}</span>
              <span v-if="targetVersionLabel(item)" class="resource-updates-panel__arrow">→</span>
              <span v-if="targetVersionLabel(item)" class="resource-updates-panel__target">{{ targetVersionLabel(item) }}</span>
            </q-item-label>
          </q-item-section>
          <q-item-section v-if="providerLabel(item)" side>
            <span class="resource-updates-panel__provider">{{ providerLabel(item) }}</span>
          </q-item-section>
        </q-item>
      </q-list>
      <div v-else-if="items.length" class="resource-updates-panel__empty">{{ t('resource.noMatchingUpdates') }}</div>

      <div v-if="items.length" class="resource-updates-panel__footer">
        <q-btn
          color="primary"
          unelevated
          :label="t('neo.auto2.k5e1d738895')"
          :disable="busy || pending || !planId || !selected.length"
          @click="apply"
        />
      </div>

      <q-banner v-if="error" class="resource-updates-panel__error">{{ error }}</q-banner>
    </div>
  </q-expansion-item>
</template>
<script setup lang="ts">
import { computed, onBeforeUnmount, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import { onResourceChanged } from '../common/runtime/resource-events';
import { matchesLock } from '../common/runtime/resource-update-lock';

const { t } = useI18n();
const props = defineProps<{
  instance: string;
  kind: string;
  busy: boolean;
  selectedFiles?: string[];
  execute: (op: string, p?: Record<string, unknown>) => Promise<any>;
}>();
const emit = defineEmits<{ applied: [] }>();
const items = ref<any[]>([]), selected = ref<string[]>([]), planId = ref('');
const searchQuery = ref<string | number | null>('');
const unresolvedFiles = ref<string[]>([]);
const message = ref(''), error = ref(''), pending = ref(false);
const expanded = ref(false);

const normalizedSelectedFiles = computed(() =>
  Array.from(new Set((props.selectedFiles || []).map(file => String(file || '').trim()).filter(Boolean)))
);
const hasSelection = computed(() => normalizedSelectedFiles.value.length > 0);
const filteredItems = computed(() => {
  const query = String(searchQuery.value || '').trim().toLowerCase();
  if (!query) return items.value;
  return items.value.filter(item =>
    `${item?.name || ''} ${item?.fileName || ''} ${item?.id || ''} ${item?.itemId || ''} ${currentVersionLabel(item)} ${targetVersionLabel(item)}`.toLowerCase().includes(query)
  );
});

function updateId(item: any) { return String(item?.itemId || item?.id || item?.fileName || ''); }
function currentVersionLabel(item: any) {
  return String(item?.currentVersion || item?.version || item?.fileName || '').trim();
}
function targetVersionLabel(item: any) {
  return String(
    item?.target?.version ||
    item?.target?.name ||
    item?.target?.fileName ||
    item?.latestVersion ||
    item?.newVersion ||
    ''
  ).trim();
}
function providerLabel(item: any) {
  const raw = String(item?.provider || '').trim().toLowerCase();
  if (raw === 'modrinth') return 'Modrinth';
  if (raw === 'curseforge' || raw === 'flame') return 'CurseForge';
  return raw ? raw : '';
}
function isSelected(item: any) {
  const id = updateId(item);
  return Boolean(id && selected.value.includes(id));
}
function toggleItem(item: any) {
  if (props.busy || pending.value) return;
  const id = updateId(item);
  if (!id) return;
  if (selected.value.includes(id)) {
    selected.value = selected.value.filter(value => value !== id);
  } else {
    selected.value = [...selected.value, id];
  }
}
function selectAllVisible() {
  const next = new Set(selected.value);
  for (const item of filteredItems.value) {
    const id = updateId(item);
    if (id) next.add(id);
  }
  selected.value = Array.from(next);
}
function deselectAllVisible() {
  const visible = new Set(filteredItems.value.map(updateId).filter(Boolean));
  selected.value = selected.value.filter(id => !visible.has(id));
}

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
function reset() {
  generation++;
  cancelChoice();
  releasePlan(planId.value);
  pending.value = false;
  items.value = [];
  selected.value = [];
  searchQuery.value = '';
  unresolvedFiles.value = [];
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
function check(filesOverride?: string[]) {
  expanded.value = true;
  const targetFiles = filesOverride !== undefined
    ? Array.from(new Set(filesOverride.map(file => String(file || '').trim()).filter(Boolean)))
    : normalizedSelectedFiles.value;
  const targetSet = new Set(targetFiles);
  return run(async token => {
    const scope = { instance: props.instance, kind: props.kind };
    if (planId.value) await props.execute('resource.updates.discard', { planId: planId.value });
    if (token !== generation) return;
    let refreshed = false;
    planId.value = message.value = '';
    items.value = [];
    selected.value = [];
    searchQuery.value = '';
    unresolvedFiles.value = [];
    const unresolved: string[] = [];
    if (scope.kind === 'mods') {
      const rows = await props.execute('resource.list', { ...scope, includeIcons: false });
      if (token !== generation) return;
      position.value = 0;
      provider.value = 'modrinth';
      fallback.value = true;
      batches = [];
      candidates.value = rows.filter((r: any) =>
        (!targetSet.size || targetSet.has(String(r.fileName || ''))) &&
        r.status === 'no-metadata' && !r.metadata && !r.lockUpdate &&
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
    const checkParams = targetFiles.length ? { ...scope, files: targetFiles } : scope;
    const result = await props.execute('resource.updates.check', checkParams);
    if (token !== generation) { releasePlan(result.planId); return; }
    planId.value = result.planId || result.id || '';
    items.value = (result.items || result.updates || []).filter((item: any) => !item.lockUpdate);
    selected.value = items.value.map(updateId).filter(Boolean);
    unresolvedFiles.value = unresolved;
    message.value = items.value.length ? t('neo.extra.updatesFound', { count: items.value.length }) : t('neo.auto2.k5f3e4d9f2f');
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
defineExpose({ check, pending });
</script>
<style scoped>
.resource-updates-panel {
  border: 1px solid var(--pcl-border, rgba(255, 255, 255, 0.12));
  border-radius: var(--pcl-radius, 8px);
  background: var(--pcl-card, rgba(255, 255, 255, 0.04));
  color: var(--pcl-text, inherit);
  overflow: hidden;
}
.resource-updates-panel__body {
  display: flex;
  flex-direction: column;
  gap: 12px;
  padding: 12px 14px 14px;
}
.resource-updates-panel__toolbar {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 8px;
}
.resource-updates-panel__banner {
  padding: 10px 12px;
  border-radius: 6px;
  border: 1px solid var(--pcl-border, rgba(255, 255, 255, 0.1));
  background: var(--pcl-hover, rgba(255, 255, 255, 0.05));
  color: var(--pcl-text, inherit);
  font-size: 13px;
}
.resource-updates-panel__summary {
  font-weight: 500;
}
.resource-updates-panel__unresolved {
  margin-top: 6px;
  color: var(--pcl-muted, rgba(255, 255, 255, 0.72));
  font-size: 12px;
}
.resource-updates-panel__unresolved summary {
  cursor: pointer;
  user-select: none;
}
.resource-updates-panel__unresolved-list {
  margin-top: 6px;
  max-height: 96px;
  overflow-y: auto;
  overflow-wrap: anywhere;
  line-height: 1.5;
  opacity: 0.88;
}
.resource-updates-panel__controls {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 8px;
}
.resource-updates-panel__search {
  flex: 1 1 220px;
  min-width: 180px;
}
.resource-updates-panel__selection-actions {
  display: flex;
  align-items: center;
  gap: 4px;
}
.resource-updates-panel__count {
  margin-left: 6px;
  font-size: 12px;
  color: var(--pcl-muted, rgba(255, 255, 255, 0.65));
  font-variant-numeric: tabular-nums;
}
.resource-updates-panel__list {
  max-height: 360px;
  overflow-y: auto;
  border-radius: 6px;
  border-color: var(--pcl-border, rgba(255, 255, 255, 0.1));
}
.resource-updates-panel__row {
  min-height: 52px;
  padding: 8px 12px;
  transition: background-color 140ms ease;
}
.resource-updates-panel__title {
  font-weight: 600;
  font-size: 13.5px;
  color: var(--pcl-text, inherit);
}
.resource-updates-panel__version {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 6px;
  margin-top: 2px;
  font-size: 12px;
  color: var(--pcl-muted, rgba(255, 255, 255, 0.68));
  overflow-wrap: anywhere;
}
.resource-updates-panel__arrow {
  opacity: 0.7;
}
.resource-updates-panel__target {
  color: var(--pcl-c3, var(--q-primary, #5c6bc0));
  font-weight: 500;
}
.resource-updates-panel__provider {
  padding: 2px 8px;
  border-radius: 999px;
  font-size: 11px;
  font-weight: 500;
  border: 1px solid var(--pcl-border, rgba(255, 255, 255, 0.12));
  color: var(--pcl-muted, rgba(255, 255, 255, 0.72));
  background: var(--pcl-hover, rgba(255, 255, 255, 0.04));
}
.resource-updates-panel__empty {
  padding: 12px;
  text-align: center;
  font-size: 13px;
  color: var(--pcl-muted, rgba(255, 255, 255, 0.65));
}
.resource-updates-panel__footer {
  display: flex;
  align-items: center;
  justify-content: flex-end;
  gap: 8px;
}
.resource-updates-panel__error {
  border-radius: 6px;
  background: rgba(211, 47, 47, 0.2);
  border: 1px solid rgba(239, 83, 80, 0.45);
  color: var(--pcl-text, #ffebee);
}
.q-card.provider-picker {
  background: var(--pcl-menu-bg, #202832) !important;
  color: var(--pcl-text, #eef3fa);
  border: 1px solid var(--pcl-border, #475463);
  border-radius: 10px;
  width: 530px;
  max-width: 94vw;
  overflow-wrap: anywhere;
}
.provider-picker :deep(.q-radio__inner--falsy),
.provider-picker :deep(.q-checkbox__inner--falsy) {
  color: var(--pcl-muted, currentColor);
}
.provider-picker p { margin: 12px 0 4px; }
.provider-picker small { opacity: .75; }
</style>
