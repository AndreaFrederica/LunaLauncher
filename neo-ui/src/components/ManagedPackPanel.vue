<!-- SPDX-License-Identifier: MPL-2.0 -->
<template>
  <section class="pack-panel" :aria-label="t('managedPack.title')">
    <header>
      <div>
        <strong>{{ pack?.name || name }}</strong>
        <div v-if="pack" class="pack-meta">
          <a v-if="website" :href="website" @click.prevent="openLink(website)">{{ provider }}</a>
          <span v-else>{{ provider }}</span>
          <span v-if="pack.versionName">{{ t('managedPack.current') }} {{ pack.versionName }}</span>
          <span v-if="pack.projectId">{{ t('managedPack.project') }} {{ pack.projectId }}</span>
          <span v-if="pack.versionId">{{ t('managedPack.versionId') }} {{ pack.versionId }}</span>
        </div>
      </div>
      <button type="button" :disabled="busy || loading || updating" @click="load">{{ t('managedPack.reload') }}</button>
    </header>
    <p v-if="result" role="status">{{ result }}</p>
    <p v-if="error" role="alert">{{ error }}</p>
    <p v-if="loading" role="status">{{ t('managedPack.loading') }}</p>
    <p v-if="loadError" role="alert">{{ loadError }}</p>
    <div v-if="updating" class="pack-row" role="status">
      <label>
        {{ task?.status || t('managedPack.updating') }} {{ task?.details }}
        <progress :value="task && task.total > 0 ? task.progress : undefined" :max="task?.total || 1" />
      </label>
      <button type="button" :disabled="!task?.taskId || task.finished || task.cancelRequested" @click="cancel">
        {{ task?.canSkipGameFiles ? t('managedPack.skip') : t('managedPack.cancel') }}
      </button>
    </div>
    <template v-if="pack">
      <div class="pack-row">
        <label v-if="pack.projectId">
          {{ t('managedPack.target') }}
          <select v-model="selected" :disabled="locked || !versions.length">
            <option v-if="!versions.length" value="">{{ t('managedPack.empty') }}</option>
            <option v-for="v in versions" :key="v.versionId" :value="v.versionId">
              {{ packVersionLabel(v) }}{{ currentPackVersion(pack, v) ? ' (' + t('managedPack.current') + ')' : '' }}
            </option>
          </select>
        </label>
        <label v-else>
          {{ t('managedPack.url') }}
          <input v-model.trim="url" type="url" placeholder="https://…" :disabled="locked" @input="scheduleSave" />
        </label>
        <button type="button" class="primary" :disabled="locked || !canUpdate" @click="prepare()">{{ t('managedPack.title') }}</button>
        <button type="button" :disabled="locked" @click="chooseFile">{{ t('managedPack.file') }}</button>
      </div>
      <p v-if="!pack.projectId">{{ t('managedPack.local', { provider }) }}</p>
      <p v-if="running" role="status">{{ t('managedPack.running') }}</p>
      <div v-if="pending" class="pack-confirm" role="group" :aria-label="t('managedPack.confirm', { name })">
        <strong>{{ t('managedPack.confirm', { name }) }}</strong>
        <p>{{ pending.label }}</p>
        <p>{{ t('managedPack.backup') }}</p>
        <div class="pack-row">
          <button type="button" @click="pending = null">{{ t('managedPack.cancel') }}</button>
          <button type="button" class="primary" :disabled="busy || running || updating" @click="update">{{ t('managedPack.apply') }}</button>
        </div>
      </div>
      <template v-if="version">
        <strong>{{ t('managedPack.changelog') }}</strong>
        <article v-if="logHtml" class="pack-log" @click="openDescriptionLink($event, openLink)" v-html="logHtml" />
        <p v-else>{{ logMessage || t('managedPack.noLog') }}</p>
      </template>
    </template>
  </section>
</template>

<script setup lang="ts">
import { computed, onBeforeUnmount, onDeactivated, onMounted, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import { currentPackVersion, packVersionLabel, type ManagedPack, type PackVersion } from '../common/managed-pack';
import { pickPclFile } from '../themes/pcl/composables/usePclFileDialog';
import { openDescriptionLink, resourceDescription, resourceUrl } from '../themes/pcl/pages/download/resourcePresentation';

const props = defineProps<{
  instance: string; name: string; busy: boolean; running?: boolean;
  execute: (operation: string, parameters?: Record<string, unknown>) => Promise<any>;
}>();
const emit = defineEmits<{ updated: [] }>();
const { t } = useI18n();
// All hosts key this panel by stable reference. Pin even a delayed picker or task response to that reference.
const instance = props.instance;
const operation = 'instance.managed-pack.update';
const pack = ref<ManagedPack>();
const versions = ref<PackVersion[]>([]);
const selected = ref('');
const version = computed(() => versions.value.find(v => v.versionId === selected.value));
const url = ref('');
const provider = computed(() => pack.value?.type === 'flame' ? 'CurseForge' : 'Modrinth');
const website = computed(() => {
  if (!pack.value?.projectId) return '';
  const base = pack.value.type === 'flame' ? 'https://www.curseforge.com/projects/' : 'https://modrinth.com/modpack/';
  return base + encodeURIComponent(pack.value.projectId);
});
const logHtml = ref('');
const logMessage = ref('');
const loading = ref(false);
const updating = ref(false);
interface UpdateTask {
  taskId: string;
  instanceReference?: string;
  instanceId?: string;
  operation: string;
  state: string;
  finished: boolean;
  error?: string;
  warnings?: string[];
  status?: string;
  details?: string;
  progress: number;
  total: number;
  cancelRequested?: boolean;
  canSkipGameFiles?: boolean;
}
const task = ref<UpdateTask>();
const loadError = ref('');
const error = ref('');
const result = ref('');
const pending = ref<{ label: string; parameters: { source: string } | { versionId: string } } | null>(null);
const locked = computed(() => props.busy || props.running || updating.value || !!pending.value);
const canUpdate = computed(() => pack.value?.projectId ? !!version.value : !!resourceUrl(url.value));
let disposed = false;
let saveTimer: ReturnType<typeof setTimeout> | undefined;
onBeforeUnmount(() => { disposed = true; void flushSave(); });
onDeactivated(() => { pending.value = null; void flushSave(); });

function message(e: unknown) { return e instanceof Error ? e.message : String(e); }
async function openLink(url: string) {
  try { await props.execute('desktop.open-url', { url }); }
  catch (e) { error.value = message(e); }
}

watch(version, async (v, _, onCleanup) => {
  let stale = false;
  onCleanup(() => { stale = true; });
  logHtml.value = resourceDescription(v?.changelog);
  logMessage.value = '';
  if (!v || logHtml.value || pack.value?.type !== 'flame') return;
  logMessage.value = t('managedPack.loading');
  try {
    const data = await props.execute('instance.managed-pack.changelog', { instance, versionId: v.versionId });
    if (!stale) { logHtml.value = resourceDescription(data.changelog); logMessage.value = ''; }
  } catch (e) { if (!stale) logMessage.value = message(e); }
});

async function load() {
  loading.value = true;
  loadError.value = '';
  await flushSave();
  pack.value = undefined;
  pending.value = null;
  versions.value = [];
  selected.value = '';
  try {
    const info: ManagedPack = await props.execute('instance.managed-pack.info', { instance });
    if (!info.managed || !['flame', 'modrinth'].includes(info.type)) throw new Error(t('managedPack.unavailable'));
    pack.value = info;
    url.value = info.url || '';
    if (info.projectId && !disposed) {
      const list: PackVersion[] = await props.execute('instance.managed-pack.versions', { instance });
      versions.value = list.filter(v => v.versionId);
      selected.value = versions.value[0]?.versionId || '';
    }
  } catch (e) { loadError.value = message(e); }
  finally { loading.value = false; }
}

function scheduleSave() {
  clearTimeout(saveTimer);
  saveTimer = setTimeout(flushSave, 600);
}
async function flushSave() {
  if (!saveTimer) return;
  clearTimeout(saveTimer);
  saveTimer = undefined;
  const info = pack.value;
  const value = url.value;
  if (!info || info.projectId || info.url === value) return;
  error.value = '';
  try {
    await props.execute('settings.set', { scope: 'instance', instance, key: 'ManagedPackURL', value });
    info.url = value;
  } catch (e) { error.value = message(e); }
}

async function chooseFile() {
  const extensions = pack.value?.type === 'flame' ? ['zip'] : ['mrpack', 'zip'];
  const file = await pickPclFile({ title: t('managedPack.file'), filters: [{ name: provider.value, extensions }] });
  if (file && !disposed) prepare(file);
}
function prepare(file?: string) {
  if (locked.value) return;
  result.value = '';
  if (!file && pack.value?.projectId && version.value) {
    pending.value = { label: packVersionLabel(version.value), parameters: { versionId: version.value.versionId } };
  } else {
    const source = file || resourceUrl(url.value);
    if (source) pending.value = { label: source, parameters: { source } };
  }
}

async function cancel() {
  if (!task.value || task.value.finished) return;
  try { await props.execute('neo.task.cancel', { taskId: task.value.taskId, skipGameFiles: !!task.value.canSkipGameFiles }); }
  catch (e) { error.value = message(e); }
}
async function update() {
  if (!pending.value || updating.value || props.running || props.busy) return;
  const parameters = { instance, ...pending.value.parameters, confirm: true };
  pending.value = null;
  await followUpdate(parameters);
}

async function followUpdate(parameters?: Record<string, unknown>) {
  updating.value = true;
  error.value = '';
  try {
    if (parameters) {
      task.value = undefined;
      await flushSave();
      if (disposed || props.running) return;
      task.value = await props.execute('neo.task.start', { operation, parameters });
    }
    while (task.value && !task.value.finished) {
      await new Promise(resolve => setTimeout(resolve, 400));
      if (disposed) return;
      task.value = await props.execute('neo.task.status', { taskId: task.value.taskId });
    }
    if (disposed) return;
    if (!task.value) throw new Error(t('managedPack.failed'));
    if (task.value.state === 'cancelled') { result.value = t('managedPack.cancelled'); return; }
    if (task.value.state !== 'succeeded') throw new Error(task.value.error || t('managedPack.failed'));
    await load();
    emit('updated');
    result.value = [t('managedPack.success'), pack.value?.versionName, ...(task.value.warnings || [])].filter(Boolean).join(' · ');
  } catch (e) { error.value = message(e); }
  finally { updating.value = false; }
}
onMounted(async () => {
  // Reopening the editor must reattach to the existing update instead of queuing another.
  const list = await props.execute('neo.task.list').catch(() => null);
  if (disposed) return;
  task.value = list?.tasks?.find((item: UpdateTask) => item.operation === operation && !item.finished &&
    (item.instanceReference || item.instanceId) === instance);
  if (task.value) {
    await followUpdate();
    if (!pack.value && !disposed) await load();
  } else await load();
});
</script>

<style scoped>
.pack-panel {
  --panel: var(--pcl-card, var(--neo-panel));
  --field: var(--pcl-menu-bg, var(--neo-panel-raised));
  --ink: var(--pcl-text, var(--neo-text));
  --rule: var(--pcl-border, var(--neo-border));
  --accent: var(--pcl-c3, var(--neo-primary));
  --radius: var(--pcl-radius, 10px);
  display: grid;
  grid-template-columns: minmax(0, 1fr);
  gap: 16px;
  min-width: 0;
  padding: 18px;
  color: var(--ink);
  background: var(--panel);
  border: 1px solid var(--rule);
  border-radius: var(--radius);
  overflow-wrap: anywhere;
}
:global(:root[data-neo-shell="neo"] .pack-panel) { --accent: var(--q-primary, var(--neo-primary)); }
.pack-panel header, .pack-row, .pack-meta {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px 12px;
}
.pack-panel header { justify-content: space-between; padding-bottom: 14px; border-bottom: 1px solid var(--rule); }
.pack-panel header > div { min-width: 0; }
.pack-panel header strong { font-size: 1.2em; }
.pack-meta { font-size: .92em; margin-top: 6px; }
.pack-panel p { margin: 0; white-space: pre-wrap; }
.pack-panel :deep(a) { color: inherit; text-decoration: underline; text-underline-offset: 3px; cursor: pointer; }
.pack-row { align-items: end; }
.pack-row label { flex: 1 1 240px; min-width: 0; display: grid; gap: 6px; }
.pack-panel :is(input, select, button) {
  max-width: 100%;
  min-height: 36px;
  border: 1px solid var(--rule);
  border-radius: var(--radius);
  padding: 6px 12px;
  background: var(--field);
  color: var(--ink);
  font: inherit;
}
.pack-panel :is(input, select, progress) { min-width: 0; width: 100%; accent-color: var(--accent); }
.pack-panel option { color: var(--ink); background: var(--field); }
.pack-panel button { cursor: pointer; }
.pack-panel button.primary { background: var(--accent); color: white; font-weight: 600; }
.pack-panel button:enabled:hover { border-color: currentColor; }
.pack-panel :disabled { opacity: .6; cursor: default; }
.pack-confirm, .pack-panel [role="alert"] {
  display: grid;
  gap: 8px;
  padding: 12px;
  background: var(--field);
  border-inline-start: 4px solid var(--accent);
}
.pack-log { max-height: 44vh; overflow: auto; user-select: text; }
.pack-log :deep(pre) { white-space: pre-wrap; }
.pack-log :deep(:is(h1,h2,h3,h4,h5,h6)) { font: inherit; font-weight: 700; margin: 0 0 8px; }
:global(:root[data-neo-skin="endfield"] .pack-panel) {
  --panel: var(--ef-panel);
  --ink: var(--ef-ink);
  --rule: var(--ef-rule);
  --field: var(--ef-paper-2);
  --accent: var(--ef-signal);
  --radius: 0px;
}
:global(:root[data-neo-skin="endfield"] .pack-panel button) {
  clip-path: polygon(0 0, 100% 0, 100% calc(100% - 8px), calc(100% - 8px) 100%, 0 100%);
}
:global(:root[data-neo-skin="endfield"] .pack-panel button.primary) { color: var(--ef-on-signal); }
</style>
