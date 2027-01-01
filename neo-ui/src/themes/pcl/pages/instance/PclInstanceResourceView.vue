<template>
  <div ref="dropTarget" class="resource-file-drop" :class="{ 'resource-file-dragging': dragging }">
  <PclCard class="pcl-resource-view">
    <div class="pcl-resource-toolbar">
      <PclInput v-model="query" :placeholder="t('resource.filter')" class="pcl-resource-query" @enter="load" />
      <div class="pcl-resource-view-toggle">
        <PclIconButton icon="grid-2x2" :label="t('resource.grid')" :size="32" :class="{ active: viewMode === 'grid' }" @click="setView('grid')" />
        <PclIconButton icon="layout-list" :label="t('resource.list')" :size="32" :class="{ active: viewMode === 'list' }" @click="setView('list')" />
      </div>
      <PclButton v-if="catalogKind" variant="highlight" icon="download" :disabled="busy" @click="openDownload">{{ t('resource.download', { kind: kindLabel }) }}</PclButton>
      <PclButton icon="refresh-cw" :disabled="busy || loading || localBusy" @click="update">{{ t('resource.refresh') }}</PclButton>
      <PclButton v-if="props.kind === 'mods'" icon="sparkles" :disabled="busy || loading || localBusy || !resources.length" @click="autoCategorize">
        {{ autoCategorizing ? t('resource.autoCategorizing') : t('resource.autoCategorize') }}
      </PclButton>
      <PclButton icon="folder-open" :disabled="busy" @click="openFolder">{{ t('resource.openFolder') }}</PclButton>
    </div>

    <div class="pcl-resource-install">
      <PclInput v-model="installSource" :placeholder="t('resource.source')" @enter="install" />
      <PclIconButton icon="folder-open" :label="t('resource.chooseFile')" :size="32" :disabled="busy || localBusy" @click="chooseInstallFile" />
      <PclButton variant="highlight" icon="plus" :disabled="busy || localBusy || !installSource.trim()" @click="install">{{ t('resource.install') }}</PclButton>
      <small>{{ t('resource.dropFiles') }}</small>
    </div>

    <ResourceUpdatesPanel
      v-if="props.kind === 'mods'"
      ref="updatesPanel"
      :instance="props.instance"
      :kind="props.kind"
      :busy="busy || localBusy"
      :selected-files="selectedFileNames"
      :execute="execute"
      @applied="load"
    />

    <div v-if="props.kind === 'mods' && availableCategories.length" class="pcl-resource-batch">
      <PclButton size="sm" :variant="categoryFilter === '__all__' ? 'highlight' : 'ghost'" @click="categoryFilter = '__all__'">
        {{ t('resource.allCategories') }}
      </PclButton>
      <PclButton size="sm" :variant="categoryFilter === '__uncategorized__' ? 'highlight' : 'ghost'" @click="categoryFilter = '__uncategorized__'">
        {{ t('resource.uncategorized') }}
      </PclButton>
      <PclButton
        v-for="cat in availableCategories"
        :key="cat"
        size="sm"
        :variant="categoryFilter === cat ? 'highlight' : 'ghost'"
        @click="categoryFilter = cat"
      >
        {{ cat }}
      </PclButton>
    </div>

    <div v-if="viewMode === 'grid' && filtered.length" class="pcl-resource-batch">
      <PclCheckbox :model-value="allVisible" :indeterminate="someVisible && !allVisible"
          :label="t(allVisible ? 'resource.deselectAll' : 'resource.selectAll')"
          :disabled="localBusy || loading || !visibleKeys.length" @update:model-value="selectVisible" />
    </div>
    <div v-if="selectedCount" class="pcl-resource-batch">
      <span>{{ t('resource.selected', { count: selectedCount }) }}</span>
      <PclButton v-if="props.kind === 'mods'" size="sm" :disabled="busy || localBusy || loading || checking || !selectedFileNames.length" @click="updatesPanel?.check(selectedFileNames)">{{ t('resource.checkSelectedUpdates', { count: selectedFileNames.length }) }}</PclButton>
      <PclButton v-if="props.kind === 'mods'" size="sm" :disabled="busy || localBusy || loading" @click="promptCategoryForSelected">{{ t('resource.setCategory') }}</PclButton>
      <PclButton size="sm" :disabled="busy || localBusy" @click="setSelected(true)">{{ t('resource.enable') }}</PclButton>
      <PclButton size="sm" :disabled="busy || localBusy" @click="setSelected(false)">{{ t('resource.disable') }}</PclButton>
      <PclButton v-if="lockTargets(true).length" size="sm" :disabled="busy || localBusy || loading" @click="setSelectedLock(true)">{{ t('resource.lockUpdates') }}</PclButton>
      <PclButton v-if="lockTargets(false).length" size="sm" :disabled="busy || localBusy || loading" @click="setSelectedLock(false)">{{ t('resource.unlockUpdates') }}</PclButton>
      <PclButton size="sm" variant="red" :disabled="busy || localBusy" @click="removeSelected">{{ t('resource.delete') }}</PclButton>
      <PclButton size="sm" variant="ghost" :disabled="locking" @click="clearSelected">{{ t('resource.clearSelection') }}</PclButton>
    </div>

    <PclHint v-if="lockError" theme="red" closable @close="lockError = ''">{{ lockError }}</PclHint>
    <PclHint v-if="error" theme="red" closable @close="error = ''">{{ error }}</PclHint>
    <div class="pcl-resource-loading" :class="{ 'is-active': loading || localBusy }" aria-live="polite">
      <PclLoading :text="t('resource.loading')" inline />
    </div>

        <PclResourceGridView v-show="viewMode === 'grid'" />

        <PclResourceListView v-show="viewMode === 'list'" />
  </PclCard>
  </div>

  <q-dialog v-model="detailOpen">
    <q-card class="pcl-dialog pcl-resource-detail">
      <q-card-section class="pcl-resource-detail__head">
        <div>
          <div class="pcl-kicker">{{ t('resource.detail') }}</div>
          <h3>{{ detail?.name || detail?.fileName || detail?.path || t('resource.detail') }}</h3>
          <small v-if="detail?.mcmod?.name || detail?.project?.mcmod?.name" class="pcl-resource-detail__mcmod-name">{{ detail.mcmod?.name || detail.project?.mcmod?.name }}</small>
        </div>
        <PclIconButton icon="x" :label="t('resource.close')" :size="28" @click="detailOpen = false" />
      </q-card-section>
      <q-card-section v-if="detailLoading"><PclLoading :text="t('resource.loadingDetail')" inline /></q-card-section>
      <PclHint v-else-if="detailError" theme="red">{{ detailError }}</PclHint>
      <q-card-section v-else class="pcl-resource-detail__body">
        <img v-if="detail?.icon" class="pcl-resource-detail__icon" :src="detail.icon" alt="" />
        <div class="pcl-resource-detail__meta">
          <template v-for="entry in detailEntries" :key="entry[0]">
            <span>{{ entry[0] }}</span><code>{{ entry[1] }}</code>
          </template>
        </div>
        <div v-if="detailLinks.length" class="pcl-resource-detail__links">
          <div v-for="link in detailLinks" :key="link.url">
            <span>{{ link.label }}</span>
            <a :href="link.url" target="_blank" rel="noreferrer" @click.prevent="openExternal(link.url)">{{ link.text }}</a>
          </div>
        </div>
        <pre v-if="detail?.description" class="pcl-resource-detail__description">{{ detail.description }}</pre>
      </q-card-section>
      <q-card-actions align="right">
        <PclButton variant="ghost" @click="detailOpen = false">{{ t('resource.close') }}</PclButton>
        <PclButton variant="highlight" icon="refresh-cw" :disabled="busy || localBusy" @click="update">{{ t('resource.rescan') }}</PclButton>
      </q-card-actions>
    </q-card>
  </q-dialog>
  <q-dialog v-model="downloadOpen">
    <q-card class="pcl-dialog pcl-resource-download">
      <q-card-section class="pcl-resource-download__head">
        <div>
          <div class="pcl-kicker">{{ t('resource.downloadTitle') }}</div>
          <h3>{{ t('resource.download', { kind: kindLabel }) }}</h3>
        </div>
        <PclIconButton icon="x" :label="t('resource.close')" :size="28" @click="downloadOpen = false" />
      </q-card-section>
      <q-card-section class="pcl-resource-download__body">
        <PclCatalogBrowser
          :instance="instance"
          :kind="catalogKind"
          :busy="busy"
          :execute="execute"
          @installed="onDownloadInstalled"
          @install-start="emit('install-start', $event)"
          @install-progress="emit('install-progress', $event)"
          @install-done="emit('install-done', $event)"
        />
      </q-card-section>
    </q-card>
  </q-dialog>

</template>

<script setup lang="ts">
import { confirmAction } from '../../../../common/confirm-action';
import { useInstanceRefresh } from '../../../../common/launcher-session';
import { computed, inject, provide, ref, toRef, watch } from 'vue';
import { resourceWindowHostKey } from '../../composables/resource-window-host';
import { useI18n } from 'vue-i18n';
import PclButton from '../../components/PclButton.vue';
import PclCard from '../../components/PclCard.vue';
import PclCheckbox from '../../components/PclCheckbox.vue';
import PclHint from '../../components/PclHint.vue';
import PclIcon from '../../components/PclIcon.vue';
import PclIconButton from '../../components/PclIconButton.vue';
import PclInput from '../../components/PclInput.vue';
import PclLoading from '../../components/PclLoading.vue';
import { PclResourceContextKey } from './PclResourceContext';
import { useThemeResource } from '../../../../common/runtime/theme-runtime';
import { onResourceChanged } from '../../../../common/runtime/resource-events';
import { canLock, matchesLock, useUpdateLock } from '../../../../common/runtime/resource-update-lock';
import PclCatalogBrowser from '../download/PclCatalogBrowser.vue';
import ResourceUpdatesPanel from '../../../../components/ResourceUpdatesPanel.vue';
import { launcher } from '../../../../boot/launcher-api';
import { pickPclFile } from '../../composables/usePclFileDialog';
import { installResourceFile, useResourceFileDrop } from '../../../../common/runtime/resource-file-drop';

import PclResourceGridView from './PclResourceGridView.vue';
import PclResourceListView from './PclResourceListView.vue';

type Execute = (operation: string, parameters?: Record<string, unknown>) => Promise<any>;
const props = defineProps<{ instance: string; kind: string; busy: boolean; execute: Execute }>();
const { t, locale } = useI18n();
const emit = defineEmits<{ 'install-start': [info: any]; 'install-progress': [task: any]; 'install-done': [info: any] }>();
const query = ref<any>(''), installSource = ref<any>(''), resources = ref<any[]>([]), loading = ref(false), working = ref(false), error = ref<any>('');
const { locking, lockError, resetLock, setLock } = useUpdateLock(() => props.instance, () => props.kind, props.execute);
const localBusy = computed({ get: () => working.value || locking.value, set: value => { working.value = value; } });
const dropTarget = ref<HTMLElement | null>(null);
const dragging = useResourceFileDrop(dropTarget, paths => { if (themeResourceActive) void installFiles(paths); });
type ResourceView = 'grid' | 'list';
const viewMode = ref<ResourceView>((() => { try { return localStorage.getItem('pcl-resource-view') === 'list' ? 'list' : 'grid'; } catch { return 'grid'; } })());
const folderKind = computed(() => ({
  mods: 'mods', coremods: 'coremods', nilmods: 'nilmods',
  resourcepacks: 'resourcepacks', texturepacks: 'texturepacks', shaderpacks: 'shaderpacks',
  datapacks: 'datapacks', yesstevemodels: 'yesstevemodels',
  customplayermodels: 'customplayermodels', schematics: 'schematics', screenshots: 'screenshots',
} as Record<string, string>)[props.kind] || 'root');
// The catalog API installs resource files into an instance resource folder.
// World saves use a separate folder layout and are intentionally handled by
// the file manager instead of being sent as a normal resource kind.
const catalogKinds = new Set(['mods', 'resourcepacks', 'shaderpacks', 'datapacks', 'texturepacks']);
const catalogKind = computed(() => catalogKinds.has(props.kind) ? ({ texturepacks: 'resourcepacks' } as Record<string, string>)[props.kind] || props.kind : '');
const downloadOpen = ref(false);
const resourceWindowHost = inject(resourceWindowHostKey, undefined);
let unlistenResourceSignal: (() => void) | undefined;
let resourceReloadTimer: ReturnType<typeof setTimeout> | undefined;
let resourceRequestToken = 0;
let reloadPending = false;
watch(locking, active => {
  if (!active && reloadPending) {
    reloadPending = false;
    void load();
  }
});
let themeResourceActive = false;
useInstanceRefresh(() => props.instance, ['resources', 'files'], scheduleResourceReload, () => {},
  () => themeResourceActive && !locking.value);
async function openDownload() {
  try {
    if (resourceWindowHost) { await resourceWindowHost(props.instance, catalogKind.value); return; }
    await launcher.openResourceDownload(props.instance, catalogKind.value, kindLabel.value);
  } catch (exception) {
    // The dedicated window is the normal desktop path. Keep the embedded
    // catalog only for a browser preview where Tauri is unavailable.
    if (!(window as any).__TAURI__) downloadOpen.value = true;
    else error.value = exception instanceof Error ? exception.message : String(exception);
  }
}

function scheduleResourceReload() {
  if (resourceReloadTimer) clearTimeout(resourceReloadTimer);
  resourceReloadTimer = setTimeout(() => void load(), 250);
}

function onDownloadInstalled() {
  downloadOpen.value = false;
  void load();
}


async function openFolder() {
  try {
    const result = await props.execute('instance.folder-path', { instance: props.instance, kind: folderKind.value });
    if (result?.path) await launcher.openPath(result.path);
  } catch (exception) {
    error.value = exception instanceof Error ? exception.message : String(exception);
  }
}

function setView(mode: ResourceView) {
  viewMode.value = mode;
  try { localStorage.setItem('pcl-resource-view', mode); } catch { /* storage may be unavailable */ }
}
const selected = ref(new Set<string>()), detailOpen = ref(false), detail = ref<any>(null), detailLoading = ref(false), detailError = ref<any>('');
const updatesPanel = ref<InstanceType<typeof ResourceUpdatesPanel> | null>(null);
const categoryFilter = ref<string>('__all__');
const availableCategories = computed(() => {
  const set = new Set<string>();
  for (const item of resources.value) {
    const cat = String(item?.category || '').trim();
    if (cat) set.add(cat);
  }
  return Array.from(set).sort((a, b) => a.localeCompare(b));
});
const selectedFileNames = computed(() =>
  resources.value
    .filter(item => selected.value.has(resourceRef(item)))
    .map(item => String(item.fileName || '').trim())
    .filter(Boolean)
);
async function promptCategoryForSelected() {
  const files = selectedFileNames.value;
  if (!files.length) return;
  const current = resources.value.find(item => selected.value.has(resourceRef(item)))?.category || '';
  const input = window.prompt(t('resource.categoryPrompt'), String(current));
  if (input === null) return;
  localBusy.value = true;
  error.value = '';
  try {
    await props.execute('resource.categories.set', {
      instance: props.instance,
      kind: props.kind,
      resources: files,
      category: input.trim(),
    });
    await load();
  } catch (exception) {
    error.value = exception instanceof Error ? exception.message : String(exception);
  } finally {
    localBusy.value = false;
  }
}

const autoCategorizing = ref(false);
async function autoCategorize() {
  if (props.kind !== 'mods' || !resources.value.length || autoCategorizing.value) return;
  const files = selectedFileNames.value;
  const targets = files.length
    ? resources.value.filter(item => selected.value.has(resourceRef(item)))
    : resources.value;
  const allCategorized = targets.length > 0 && targets.every(item => Boolean(String(item?.category || '').trim()));
  let overwrite = false;
  if (allCategorized) {
    if (!await confirmAction(t('resource.autoCategorizeOverwrite'), () => resourceRequestToken)) return;
    overwrite = true;
  }
  autoCategorizing.value = true;
  localBusy.value = true;
  error.value = '';
  try {
    const payload: Record<string, unknown> = {
      instance: props.instance,
      kind: props.kind,
      overwrite,
      locale: locale.value,
    };
    if (files.length) payload.resources = files;
    await props.execute('resource.categories.auto', payload);
    await load();
  } catch (exception) {
    error.value = exception instanceof Error ? exception.message : String(exception);
  } finally {
    autoCategorizing.value = false;
    localBusy.value = false;
  }
}

const labels: Record<string, string> = {
  mods: 'mods', coremods: 'coremods', nilmods: 'nilmods', resourcepacks: 'resourcepacks', texturepacks: 'texturepacks',
  shaderpacks: 'shaderpacks', datapacks: 'datapacks', yesstevemodels: 'yesstevemodels', customplayermodels: 'customplayermodels',
  schematics: 'schematics', plugins: 'plugins',
};
const icons: Record<string, string> = {
  mods: 'puzzle', coremods: 'package', nilmods: 'package-plus', resourcepacks: 'palette', texturepacks: 'image',
  shaderpacks: 'sparkles', datapacks: 'layers', yesstevemodels: 'shirt', customplayermodels: 'user',
  schematics: 'grid-2x2', plugins: 'puzzle',
};
const kindLabel = computed(() => {
  const key = labels[props.kind];
  return key ? t(`resource.kinds.${key}`) : props.kind;
});
const icon = computed(() => icons[props.kind] || 'package');
const filtered = computed(() => {
  const value = query.value.trim().toLowerCase();
  return resources.value.filter(item => {
    if (props.kind === 'mods') {
      const cat = String(item?.category || '').trim();
      if (categoryFilter.value === '__uncategorized__' && cat) return false;
      if (categoryFilter.value !== '__all__' && categoryFilter.value !== '__uncategorized__' && cat !== categoryFilter.value) return false;
    }
    return !value || `${item.name || ''} ${item.path || ''} ${item.fileName || ''} ${item.version || ''} ${item.category || ''}`.toLowerCase().includes(value);
  });
});
const selectedCount = computed(() => selected.value.size);
const detailEntries = computed(() => {
  const item = detail.value || {};
  const row = resources.value.find(candidate => resourceRef(candidate) === resourceRef(item));
  return [
    [t('resource.detailFile'), item.path || item.fileName || '—'],
    [t('resource.provider'), item.provider || item.metadata?.provider || t('xmcl.resource.localResource')],
    [t('resource.detailVersion'), item.version || item.metadata?.version || '—'],
    [t('resource.detailStatus'), statusLabel(item)],
    [t('resource.updateLock'), row && canLock(row) ? t(row.lockUpdate ? 'resource.updatesLocked' : 'resource.updatesUnlocked') : '—'],
    [t('resource.detailType'), item.type || '—'],
    [t('resource.detailLoader'), Array.isArray(item.loaders) ? item.loaders.join(', ') : (item.loaders || '—')],
    [t('resource.detailMinecraft'), Array.isArray(item.minecraftVersions) ? item.minecraftVersions.join(', ') : (item.minecraftVersion || '—')],
  ];
});
const detailLinks = computed(() => {
  const item = detail.value || {};
  const project = item.project || {};
  const links: Array<{ label: string; url: string; text: string }> = [];
  const add = (label: string, url: unknown, text?: string) => {
    const value = String(url || '').trim();
    if (!/^https?:\/\//i.test(value) || links.some(link => link.url === value)) return;
    links.push({ label, url: value, text: text || value });
  };
  add(item.provider ? String(item.provider) : t('resource.provider'), item.homepage);
  add(t('resource.projectPage'), project.websiteUrl);
  add(t('resource.sourceCode'), project.sourceUrl);
  add(t('resource.issueTracker'), project.issuesUrl || item.issueTracker);
  add(t('resource.wiki'), project.wikiUrl);
  const mcmod = item.mcmod || project.mcmod;
  add(t('resource.mcmodLink'), mcmod?.url || mcmod?.searchUrl, mcmod?.name || undefined);
  return links;
});

function resourceRef(item: any) {
  return String(item.id ?? '') || String(item.path || item.fileName || item.name || '');
}

async function loadResourceIcons(requestToken: number) {
  // Only mods carry an embedded icon in the current resource model. Keep the
  // list request cheap and hydrate those icons after the rows are visible.
  if (props.kind !== 'mods') return;
  const items = resources.value.slice();
  let next = 0;
  const worker = async () => {
    while (next < items.length) {
      const item = items[next++];
      for (let attempt = 0; attempt < 4; attempt++) {
        try {
          const result = await props.execute('resource.icon', {
            instance: props.instance,
            kind: props.kind,
            resource: resourceRef(item),
          });
          if (requestToken !== resourceRequestToken) return;
          if (result?.icon) {
            const current = resources.value.find(candidate => resourceRef(candidate) === resourceRef(item));
            if (current) current.icon = result.icon;
            break;
          }
          if (!result?.pending) break;
          await new Promise(resolve => setTimeout(resolve, 650));
        } catch {
          // An icon is optional. Keep the type placeholder when an archive has
          // no readable icon or the individual request fails.
          break;
        }
      }
    }
  };
  await Promise.all(Array.from({ length: Math.min(6, items.length) }, worker));
}
function statusLabel(item: any) {
  if (item.status === 'no-metadata') return t('resource.statusNoMetadata');
  if (item.status === 'installed') return t('resource.statusInstalled');
  return t('resource.statusInstalledResource');
}
function formatSize(value: unknown) {
  const size = Number(value || 0);
  if (size < 1024) return `${size} B`;
  if (size < 1048576) return `${(size / 1024).toFixed(1)} KiB`;
  return `${(size / 1048576).toFixed(1)} MiB`;
}
function mergeResources(nextItems: any[]) {
  const previous = new Map(resources.value.map(item => [resourceRef(item), item]));
  return nextItems.map(item => {
    const normalized = { ...item, lockUpdate: !!item.metadata && !!item.lockUpdate, enabled: item.enabled !== false };
    const current = previous.get(resourceRef(normalized));
    if (!current) return normalized;
    if (!item.metadata) delete current.metadata;
    Object.assign(current, normalized);
    return current;
  });
}
async function load() {
  if (!themeResourceActive) return;
  if (locking.value) { reloadPending = true; return; }
  if (resourceReloadTimer) clearTimeout(resourceReloadTimer);
  const requestToken = ++resourceRequestToken;
  loading.value = true;
  error.value = '';
  try {
    const result = await props.execute('resource.list', { instance: props.instance, kind: props.kind, includeIcons: false });
    const list = Array.isArray(result) ? result : (result?.resources || result?.items || result?.data || []);
    if (requestToken !== resourceRequestToken) return;
    resources.value = mergeResources(list);
    const keys = new Set(visibleKeys.value);
    selected.value = new Set([...selected.value].filter(key => keys.has(key)));
    void loadResourceIcons(requestToken);
  } catch (exception) {
    if (requestToken === resourceRequestToken) error.value = exception instanceof Error ? exception.message : String(exception);
  } finally {
    if (requestToken === resourceRequestToken) loading.value = false;
  }
}
async function update() {
  localBusy.value = true;
  error.value = '';
  try {
    await props.execute('resource.update', { instance: props.instance, kind: props.kind });
    await load();
  } catch (exception) {
    error.value = exception instanceof Error ? exception.message : String(exception);
  } finally {
    localBusy.value = false;
  }
}
async function chooseInstallFile() {
  const selected = await pickPclFile({ title: t('resource.chooseInstallTitle') });
  if (selected) installSource.value = selected;
}

async function install() {
  const source = installSource.value.trim();
  if (!source) return;
  await installFiles([source]);
}

async function installFiles(paths: string[]) {
  if (props.busy || localBusy.value || !paths.length) return;
  localBusy.value = true;
  error.value = '';
  const { instance, kind, execute } = props;
  const info = { title: t('resource.installing'), name: paths.map(path => path.split(/[\\/]/).pop() || path).join(', ') };
  emit('install-start', info);
  const failures: string[] = [];
  try {
    for (const source of new Set(paths)) {
      try {
        await installResourceFile(execute, { instance, kind, source }, task => emit('install-progress', task));
      } catch (exception) {
        const fileName = source.split(/[\\/]/).pop() || source;
        failures.push(`${fileName} · ${exception instanceof Error ? exception.message : String(exception)}`);
      }
    }
    if (!failures.length && paths.includes(installSource.value.trim())) installSource.value = '';
    await load();
  } finally {
    const failure = failures.join('\n');
    if (failure) error.value = failure;
    localBusy.value = false;
    emit('install-done', failure ? { ...info, error: failure } : info);
  }
}
async function inspect(item: any) {
  detailOpen.value = true;
  detailLoading.value = true;
  detailError.value = '';
  detail.value = item;
  try {
    detail.value = { ...item, ...(await props.execute('resource.inspect', { instance: props.instance, kind: props.kind, resource: resourceRef(item) })) };
    if (props.kind === 'mods' && detail.value?.metadata?.projectId) {
      const providerName = String(detail.value.provider || detail.value.metadata?.provider || '').toLowerCase();
      const provider = providerName.includes('curse') ? 'curseforge' : providerName.includes('modrinth') ? 'modrinth' : '';
      if (provider) {
        try {
          detail.value = {
            ...detail.value,
            project: await props.execute('resource.project', {
              provider,
              kind: 'mods',
              projectId: String(detail.value.metadata.projectId),
            }),
          };
        } catch {
          // Installed archives can still show local metadata and MCMod links.
        }
      }
    }
  } catch (exception) {
    detailError.value = exception instanceof Error ? exception.message : String(exception);
  } finally {
    detailLoading.value = false;
  }
}

function openExternal(url: string) {
  void props.execute('desktop.open-url', { url }).catch(() => window.open(url, '_blank', 'noopener,noreferrer'));
}
async function setEnabled(item: any, enabled: boolean) {
  localBusy.value = true;
  error.value = '';
  try {
    await props.execute(enabled ? 'resource.enable' : 'resource.disable', { instance: props.instance, kind: props.kind, resource: resourceRef(item) });
    item.enabled = enabled;
  } catch (exception) {
    error.value = exception instanceof Error ? exception.message : String(exception);
  } finally {
    localBusy.value = false;
  }
}
async function remove(item: any) {
  const name = item.name || item.fileName || item.path;
  await removeResources([resourceRef(item)], t('resource.confirmDelete', { name }));
}
async function removeResources(files: string[], message: string) {
  if (props.busy || localBusy.value || !files.length || files.some(file => !file)) return;
  const { instance, kind } = props;
  if (!await confirmAction(message, () => resourceRequestToken)) return;
  if (props.instance !== instance || props.kind !== kind || props.busy || localBusy.value) return;
  localBusy.value = true;
  error.value = '';
  try {
    for (const resource of files) {
      await props.execute('resource.remove', { instance, kind, resource, confirm: true });
    }
    await load();
  } catch (exception) {
    error.value = exception instanceof Error ? exception.message : String(exception);
  } finally {
    localBusy.value = false;
  }
}
const visibleKeys = computed(() => filtered.value.map(resourceRef).filter(Boolean));
const visibleCount = computed(() => visibleKeys.value.filter(key => selected.value.has(key)).length);
const someVisible = computed(() => visibleCount.value > 0);
const allVisible = computed(() => someVisible.value && visibleCount.value === visibleKeys.value.length);
const checking = computed(() => !!updatesPanel.value?.pending);
let anchor = '';
watch([query, categoryFilter], () => {
  anchor = '';
  selected.value = new Set(visibleKeys.value.filter(key => selected.value.has(key)));
});
function selectVisible(checked: boolean) {
  anchor = '';
  selected.value = new Set(checked ? visibleKeys.value : []);
}
function toggleSelected(item: any, shift: boolean) {
  const key = resourceRef(item);
  const keys = visibleKeys.value;
  const end = keys.indexOf(key);
  if (end < 0) return;
  const start = shift ? keys.indexOf(anchor) : -1;
  const next = new Set(selected.value);
  const checked = !next.has(key);
  const range = start < 0 ? [key] : keys.slice(Math.min(start, end), Math.max(start, end) + 1);
  for (const id of range) {
    if (checked) next.add(id);
    else next.delete(id);
  }
  if (start < 0) anchor = key;
  selected.value = next;
}
function checkOne(item: any) {
  const file = String(item.fileName || '').trim();
  if (!file || item.lockUpdate || checking.value) return;
  void updatesPanel.value?.check([file]);
  dropTarget.value?.querySelector('.resource-updates-panel')?.scrollIntoView({ block: 'nearest' });
}
function onResourceKey(event: KeyboardEvent) {
  if (event.defaultPrevented || event.altKey || event.isComposing || loading.value || localBusy.value ||
      !dropTarget.value?.getClientRects().length || document.querySelector('.q-dialog, .q-menu') ||
      (event.target instanceof HTMLElement && (event.target.isContentEditable ||
        event.target.closest('textarea, select, input:not([type=checkbox]), .resource-updates-panel')))) return;
  if ((event.ctrlKey || event.metaKey) && event.key.toLowerCase() === 'a') {
    event.preventDefault();
    selectVisible(true);
  } else if (event.key === 'Escape' && selected.value.size) {
    event.preventDefault();
    clearSelected();
  }
}
function lockTargets(locked: boolean) {
  return resources.value.filter(item => canLock(item) && selected.value.has(resourceRef(item)) && !!item.lockUpdate !== locked);
}

function setSelectedLock(locked: boolean) {
  if (!themeResourceActive || props.busy || localBusy.value || loading.value) return;
  void setLock(lockTargets(locked), locked);
}

async function setSelected(enabled: boolean) {
  const items = resources.value.filter(item => selected.value.has(resourceRef(item)));
  localBusy.value = true;
  try {
    for (const item of items) await setEnabled(item, enabled);
    clearSelected();
  } finally {
    localBusy.value = false;
  }
}
function clearSelected() {
  anchor = '';
  selected.value = new Set<string>();
}
async function removeSelected() {
  const files = resources.value.map(resourceRef).filter(file => selected.value.has(file));
  await removeResources(files, t('resource.confirmDeleteSelected', { count: files.length }));
}
function resetResources() {
  resourceRequestToken++;
  reloadPending = false;
  if (resourceReloadTimer) clearTimeout(resourceReloadTimer);
  resources.value = [];
  query.value = '';
  categoryFilter.value = '__all__';
  clearSelected();
  detailOpen.value = false;
  detail.value = null;
}
watch(() => [props.instance, props.kind], () => {
  resetResources();
  if (themeResourceActive) void load();
});
useThemeResource('pcl', () => {
  window.addEventListener('keydown', onResourceKey);
  themeResourceActive = true;
  void load();
  unlistenResourceSignal = onResourceChanged(payload => {
    if (payload.source === 'update-lock') {
      if (matchesLock(payload, props.instance, props.kind)) {
        if (locking.value) reloadPending = true;
        else scheduleResourceReload();
      }
      return;
    }
    if (!payload.instanceId || String(payload.instanceId) === String(props.instance)) scheduleResourceReload();
  });
  return () => {
    window.removeEventListener('keydown', onResourceKey);
    themeResourceActive = false;
    resetLock();
    resetResources();
    unlistenResourceSignal?.();
    unlistenResourceSignal = undefined;
  };
});

provide(PclResourceContextKey, { t, props, busy: toRef(props, 'busy'), viewMode, filtered, selected, selectedCount, query, loading, localBusy, icon, resourceRef, formatSize, statusLabel, toggleSelected, allVisible, someVisible, visibleKeys, selectVisible, checkOne, checking, inspect, setEnabled, remove, clearSelected, setSelected, removeSelected });
</script>

<style>
.pcl-resource-view {
  position: relative;
  margin-top: 0;
}

.pcl-resource-toolbar {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 7px;
  margin-bottom: 10px;
}

.pcl-resource-loading {
  display: flex;
  align-items: center;
  position: absolute;
  top: 8px;
  right: 8px;
  min-height: 24px;
  pointer-events: none;
  visibility: hidden;
  opacity: 0;
  transition: opacity .12s ease;
}

.pcl-resource-loading.is-active {
  visibility: visible;
  opacity: 1;
}

.pcl-resource-query {
  flex: 1 1 180px;
  min-width: min(160px, 100%);
}

.pcl-resource-view-toggle {
  display: flex;
  align-items: center;
  gap: 2px;
}

.pcl-resource-view-toggle .active {
  color: var(--pcl-c3);
  background: var(--pcl-c6);
}

.pcl-resource-install {
  display: grid;
  grid-template-columns: minmax(0, 1fr) auto;
  gap: 7px;
  margin-bottom: 10px;
}

.resource-file-dragging .pcl-resource-view {
  outline: 2px solid var(--pcl-accent, currentColor);
}

.pcl-resource-batch {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 6px;
  margin: 10px 0;
  padding: 7px 10px;
  border: 1px solid var(--pcl-card-border);
  border-radius: 4px;
  background: var(--pcl-c7);
  color: var(--pcl-muted);
  font-size: calc(12px * var(--pcl-font-scale, 1));
}

.pcl-resource-batch > span {
  margin-right: auto;
}

.pcl-resource-grid {
  display: grid;
  grid-template-columns: repeat(auto-fill, minmax(280px, 1fr));
  gap: 8px;
  margin-top: 10px;
}

.pcl-resource-card {
  display: flex;
  align-items: center;
  gap: 7px;
  min-width: 0;
  min-height: 58px;
  padding: 7px 6px 7px 10px;
  border: 1px solid var(--pcl-card-border);
  border-radius: 4px;
  background: var(--pcl-c7);
  transition: border-color .12s ease, background .12s ease;
}

.pcl-resource-card:hover,
.pcl-resource-card.selected {
  border-color: var(--pcl-c5);
  background: var(--pcl-c6);
}

.pcl-resource-card.off {
  opacity: .62;
}

.pcl-resource-check {
  flex: 0 0 auto;
}

.pcl-resource-icon {
  display: flex;
  align-items: center;
  justify-content: center;
  flex: 0 0 40px;
  width: 40px;
  height: 40px;
  padding: 0;
  overflow: hidden;
  border: 1px solid var(--pcl-card-border);
  border-radius: 4px;
  background: var(--pcl-c8);
  color: var(--pcl-c2);
  cursor: pointer;
}

.pcl-resource-icon img {
  width: 100%;
  height: 100%;
  object-fit: cover;
  image-rendering: pixelated;
}

.pcl-resource-copy {
  display: flex;
  flex-direction: column;
  min-width: 0;
  flex: 1;
  cursor: pointer;
}

.pcl-resource-copy strong,
.pcl-resource-copy small {
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.pcl-resource-copy strong {
  color: var(--pcl-text);
  font-size: calc(12px * var(--pcl-font-scale, 1));
  font-weight: 400;
}

.pcl-resource-copy small {
  margin-top: 2px;
  color: var(--pcl-muted);
  font-size: calc(10px * var(--pcl-font-scale, 1));
}

.pcl-resource-actions {
  display: flex;
  gap: 1px;
  opacity: .3;
  transition: opacity .12s ease;
}

.pcl-resource-card:hover .pcl-resource-actions,
.pcl-resource-card.selected .pcl-resource-actions {
  opacity: 1;
}

.pcl-resource-empty {
  grid-column: 1 / -1;
  min-height: 180px;
}

.q-card.pcl-dialog.pcl-resource-detail {
  overflow: auto;
  max-height: 90vh;
  width: 620px;
  max-width: 94vw;
}

.pcl-resource-detail__head > div {
  min-width: 0;
  overflow-wrap: anywhere;
}

.pcl-resource-detail__head {
  display: flex;
  align-items: flex-start;
  justify-content: space-between;
  border-bottom: 1px solid var(--pcl-border);
}

.pcl-resource-detail__mcmod-name {
  display: block;
  margin-top: 3px;
  color: var(--pcl-muted);
  font-weight: 500;
}

.pcl-resource-detail__body {
  display: grid;
  grid-template-columns: 80px minmax(0, 1fr);
  gap: 14px;
}

.pcl-resource-detail__icon {
  width: 72px;
  height: 72px;
  border-radius: 4px;
  object-fit: cover;
  image-rendering: pixelated;
}

.pcl-resource-detail__meta:first-child {
  grid-column: 1 / -1;
}

.pcl-resource-detail__meta {
  min-width: 0;
  display: grid;
  grid-template-columns: 86px minmax(0, 1fr);
  gap: 5px 9px;
  font-size: calc(12px * var(--pcl-font-scale, 1));
}

.pcl-resource-detail__meta span {
  color: var(--pcl-muted);
}

.pcl-resource-detail__meta code {
  overflow-wrap: anywhere;
  color: var(--pcl-text);
}

.pcl-resource-detail__links {
  grid-column: 1 / -1;
  display: grid;
  gap: 6px;
  padding: 9px 10px;
  border: 1px solid var(--pcl-card-border);
  border-radius: 4px;
  background: var(--pcl-c7);
}

.pcl-resource-detail__links > div {
  display: grid;
  grid-template-columns: 92px minmax(0, 1fr);
  gap: 8px;
  align-items: baseline;
  min-width: 0;
  font-size: calc(12px * var(--pcl-font-scale, 1));
}

.pcl-resource-detail__links span {
  color: var(--pcl-muted);
}

.pcl-resource-detail__links a {
  min-width: 0;
  overflow-wrap: anywhere;
  color: var(--pcl-c3);
  text-decoration: none;
}

.pcl-resource-detail__links a:hover {
  text-decoration: underline;
}

.pcl-resource-detail__description {
  grid-column: 1 / -1;
  max-height: 220px;
  margin: 0;
  overflow: auto;
  padding: 9px;
  border: 1px solid var(--pcl-card-border);
  border-radius: 4px;
  background: var(--pcl-c8);
  color: var(--pcl-text);
  white-space: pre-wrap;
  font: calc(12px * var(--pcl-font-scale, 1))/1.6 var(--pcl-font);
}

.pcl-resource-table {
  margin-top: 10px;
  overflow: hidden;
  border: 1px solid var(--pcl-card-border);
  border-radius: 4px;
}

.pcl-resource-table__head,
.pcl-resource-row {
  display: grid;
  grid-template-columns: 30px minmax(0, 1fr) 120px 74px 66px 84px;
  align-items: center;
  gap: 7px;
}

.pcl-resource-table__head {
  height: 28px;
  padding: 0 8px;
  border-bottom: 1px solid var(--pcl-border);
  background: var(--pcl-c6);
  color: var(--pcl-muted);
  font-size: calc(10px * var(--pcl-font-scale, 1));
}

.pcl-resource-row {
  min-height: 45px;
  padding: 4px 8px;
  border-bottom: 1px solid var(--pcl-border);
  background: var(--pcl-c7);
}

.pcl-resource-row:last-child {
  border-bottom: 0;
}

.pcl-resource-row:hover,
.pcl-resource-row.selected {
  background: var(--pcl-c6);
}

.pcl-resource-row.off {
  opacity: .6;
}

.pcl-resource-row__name {
  display: flex;
  align-items: center;
  gap: 8px;
  min-width: 0;
  padding: 0;
  border: 0;
  background: transparent;
  color: var(--pcl-text);
  text-align: left;
  cursor: pointer;
}

.pcl-resource-row__icon {
  display: flex;
  align-items: center;
  justify-content: center;
  flex: 0 0 26px;
  width: 26px;
  height: 26px;
  overflow: hidden;
  border-radius: 3px;
  background: var(--pcl-c6);
  color: var(--pcl-c2);
}

.pcl-resource-row__icon img {
  width: 100%;
  height: 100%;
  object-fit: cover;
}

.pcl-resource-row__copy {
  display: flex;
  flex-direction: column;
  min-width: 0;
}

.pcl-resource-row__copy strong,
.pcl-resource-row__copy small {
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.pcl-resource-row__copy strong {
  font-size: calc(11px * var(--pcl-font-scale, 1));
  font-weight: 500;
}

.pcl-resource-row__copy small {
  margin-top: 2px;
  color: var(--pcl-muted);
  font-size: calc(9px * var(--pcl-font-scale, 1));
}

.pcl-resource-row__meta {
  overflow: hidden;
  color: var(--pcl-muted);
  font-size: calc(10px * var(--pcl-font-scale, 1));
  text-overflow: ellipsis;
  white-space: nowrap;
}

.pcl-resource-row__status {
  color: var(--pcl-c2);
  font-size: calc(10px * var(--pcl-font-scale, 1));
}

.pcl-resource-row__status.off {
  color: var(--pcl-muted);
}

.pcl-resource-row__actions {
  display: flex;
  justify-content: flex-end;
  gap: 1px;
}

@media (max-width: 900px) {
  .pcl-resource-table__head,
  .pcl-resource-row {
    grid-template-columns: 30px minmax(0, 1fr) 66px 84px;
  }

  .pcl-resource-table__head > :nth-child(4),
  .pcl-resource-table__head > :nth-child(5),
  .pcl-resource-row__meta:nth-of-type(2),
  .pcl-resource-row__status {
    display: none;
  }
}

.pcl-resource-download {
  width: 900px;
  max-width: 96vw;
  max-height: 90vh;
  overflow: hidden;
}

.pcl-resource-download__head {
  display: flex;
  align-items: flex-start;
  justify-content: space-between;
  gap: 10px;
  padding-bottom: 8px;
}

.pcl-resource-download__head h3 {
  margin: 3px 0;
  color: var(--pcl-text);
  font-size: calc(17px * var(--pcl-font-scale, 1));
  font-weight: 500;
}

.pcl-resource-download__body {
  max-height: calc(90vh - 85px);
  overflow-y: auto;
  padding-top: 0;
}
</style>
