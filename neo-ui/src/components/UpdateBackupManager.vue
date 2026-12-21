<!-- SPDX-License-Identifier: MPL-2.0 -->
<template>
  <slot v-if="!prompt" :open="open">
    <q-btn flat icon="inventory_2" :label="t('updateBackups.title')" :disable="busy" @click="open" />
  </slot>
  <q-dialog v-model="visible" :persistent="working">
    <q-card class="backup-card">
      <q-card-section class="text-h6">{{ t('updateBackups.title') }}</q-card-section>
      <q-card-section v-if="working"><q-linear-progress indeterminate /></q-card-section>
      <q-card-section v-if="error" class="text-negative" role="alert">{{ error }}</q-card-section>
      <q-card-section v-if="!working && !backups.length && !error">{{ t('updateBackups.empty') }}</q-card-section>
      <q-list v-if="backups.length" separator class="backup-list">
        <q-item v-for="backup in backups" :key="backup.id">
          <q-item-section side top>
            <q-checkbox v-model="selected" :val="backup.id" :disable="working || confirming || !backup.removable" :aria-label="backup.id" />
          </q-item-section>
          <q-item-section>
            <q-item-label>{{ dateLabel(backup.modified) }} · {{ sizeLabel(backup.bytes) }}</q-item-label>
            <q-item-label caption class="backup-path">{{ backup.path }}</q-item-label>
            <q-item-label v-if="backup.latest" caption>{{ t('updateBackups.latest') }}</q-item-label>
            <q-item-label v-if="!backup.removable" caption>{{ t('updateBackups.inspect') }}</q-item-label>
          </q-item-section>
          <q-item-section side>
            <q-btn flat round icon="folder_open" :aria-label="t('updateBackups.openFolder')" :title="t('updateBackups.openFolder')" @click="openFolder(backup.path)" />
          </q-item-section>
        </q-item>
      </q-list>
      <q-card-section v-if="confirming" role="alert">
        {{ t('updateBackups.confirm', { count: selected.length, size: sizeLabel(selectedBytes) }) }}
        <div v-if="removingLatest">{{ t('updateBackups.latestWarning') }}</div>
      </q-card-section>
      <q-card-actions align="right">
        <q-btn flat :label="confirming ? t('updateBackups.cancel') : t('updateBackups.close')" :disable="working" @click="close" />
        <q-btn v-if="backups.length" flat color="negative" :label="confirming ? t('updateBackups.confirmDelete') : t('updateBackups.deleteSelected', { count: selected.length, size: sizeLabel(selectedBytes) })"
          :disable="working || !selected.length" @click="remove" />
      </q-card-actions>
    </q-card>
  </q-dialog>
</template>

<script setup lang="ts">
import { computed, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';

type Backup = { id: string; path: string; modified: string; bytes: number | null; latest: boolean; removable: boolean };
const props = defineProps<{
  execute: (op: string, params: Record<string, unknown>) => Promise<any>;
  busy?: boolean;
  prompt?: boolean;
  ready?: boolean;
}>();
const { t, locale } = useI18n();
const backups = ref<Backup[]>([]);
const selected = ref<string[]>([]);
const visible = ref(false);
const working = ref(false);
const confirming = ref(false);
const error = ref('');
const selectedBackups = computed(() => backups.value.filter(backup => selected.value.includes(backup.id)));
const selectedBytes = computed(() => selectedBackups.value.reduce((sum, backup) => sum + (backup.bytes ?? 0), 0));
const removingLatest = computed(() => selectedBackups.value.some(backup => backup.latest));

function sizeLabel(bytes: number | null) {
  return bytes === null ? t('updateBackups.unknownSize')
    : new Intl.NumberFormat(locale.value, { maximumFractionDigits: 1 }).format(bytes / 1024 ** 2) + ' MiB';
}

function dateLabel(value: string) {
  return value ? new Date(value).toLocaleString(locale.value) : '';
}

async function load(prompt = false) {
  const result = await props.execute('launcher.update.backups', prompt ? { prompt } : {});
  backups.value = result?.backups ?? [];
  selected.value = [];
}

async function open() {
  visible.value = true;
  confirming.value = false;
  working.value = true;
  error.value = '';
  try { await load(); }
  catch (cause) { error.value = String(cause); }
  finally { working.value = false; }
}

let prompted = false;
watch(() => props.ready, async ready => {
  if (!props.prompt || !ready || prompted) return;
  prompted = true;
  try {
    await load(true);
    visible.value = backups.value.length > 0;
  } catch { /* Older backends do not provide this operation. */ }
}, { immediate: true });

function close() {
  if (confirming.value) confirming.value = false;
  else visible.value = false;
}

async function remove() {
  if (!confirming.value) {
    confirming.value = true;
    return;
  }
  working.value = true;
  error.value = '';
  try {
    const result = await props.execute('launcher.update.backups.remove', { ids: selected.value });
    await load();
    if (result.failed?.length) error.value = t('updateBackups.failed', { names: result.failed.join(', ') });
  } catch (cause) { error.value = String(cause); }
  finally {
    confirming.value = false;
    working.value = false;
  }
}

async function openFolder(path: string) {
  try { await props.execute('desktop.open-path', { path }); }
  catch (cause) { error.value = String(cause); }
}
</script>

<style scoped>
.backup-card { width: 620px; max-width: 94vw; background: var(--pcl-card, var(--pcl-card-bg, var(--neo-panel, #252529))); color: var(--pcl-text, #f0f0f1); border: 1px solid var(--pcl-border, rgba(128, 128, 128, 0.25)); }
.backup-list { max-height: min(55vh, 460px); overflow-y: auto; }
.backup-path { overflow-wrap: anywhere; user-select: text; }
</style>
