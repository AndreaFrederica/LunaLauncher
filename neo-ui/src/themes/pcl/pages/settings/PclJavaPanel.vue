<template>
  <div class="pcl-java-panel">
    <PclHint v-if="error" theme="red" closable @close="error = ''">{{ error }}</PclHint>

    <PclCard :title="t('java.runtime')">
      <template #actions>
        <PclButton size="sm" icon="refresh-cw" :disabled="busy || localBusy" @click="scan">{{ t('java.scan') }}</PclButton>
      </template>

      <div class="row q-gutter-md q-mb-md">
        <PclCheckbox v-if="!isInstance" :model-value="automatic" :label="t('neo.auto2.ke73929398f')"
          :disabled="busy || localBusy" @update:model-value="toggleAutomatic" />
        <PclCheckbox v-if="!isInstance" :model-value="flag('AutomaticJavaDownload')" :label="t('neo.auto2.k6422ab08e1')"
          :disabled="busy || localBusy" @update:model-value="saveFlag('AutomaticJavaDownload', $event)" />
        <PclCheckbox :model-value="flag('IgnoreJavaCompatibility')" :label="t('instanceSections.ignoreJava')"
          :disabled="busy || localBusy" @update:model-value="saveFlag('IgnoreJavaCompatibility', $event)" />
      </div>
      <PclLoading v-if="localBusy && !installed.length" :text="t('java.scanning')" inline />
      <div v-else class="pcl-java-list">
        <PclListItem
          v-if="isInstance"
          :title="t('java.automatic')"
          :info="t('java.automaticInfo')"
          :selected="automatic"
          @click="toggleAutomatic(true)"
        >
          <template #icon><PclIcon name="sparkles" :size="19" /></template>
          <template #actions>
            <PclIcon v-if="automatic" name="circle-check" :size="16" />
          </template>
        </PclListItem>

        <PclListItem
          v-for="runtime in installed"
          :key="runtime.path"
          :title="runtimeTitle(runtime)"
          :info="runtimeInfo(runtime)"
          :tags="runtimeTags(runtime)"
          :selected="!automatic && selectedPath === runtime.path"
          @click="select(runtime.path)"
        >
          <template #icon><PclIcon name="coffee" :size="19" /></template>
          <template #actions>
            <PclIcon v-if="!automatic && selectedPath === runtime.path" name="circle-check" :size="16" />
            <PclIconButton v-if="runtime.custom" icon="trash-2" label="移除自定义 Java" :size="24" danger @click.stop="removeCustom(runtime)" />
            <PclIconButton v-else-if="isManaged(runtime)" icon="trash-2" :label="t('java.removeManaged')" :size="24" danger @click.stop="remove(runtime)" />
          </template>
        </PclListItem>

        <div v-if="!installed.length" class="pcl-empty">
          <PclIcon name="coffee" :size="34" />
          <strong>{{ t('java.none') }}</strong>
          <span>{{ t('java.noneHint') }}</span>
        </div>
      </div>
    </PclCard>

    <PclCard :title="t('java.manual')">
      <div class="java-manual-row">
        <span class="pcl-form-row__label">{{ t('java.directory') }}</span>
        <div class="java-manual-path">
          <PclInput v-model="manualPath" :placeholder="t('java.pathPlaceholder')" />
          <PclIconButton icon="folder-open" :label="t('java.chooseDirectory')" :size="28" :disabled="busy || localBusy" @click="chooseJavaDirectory" />
          <PclIconButton icon="file" :label="t('java.chooseExecutable')" :size="28" :disabled="busy || localBusy" @click="chooseJavaExecutable" />
        </div>
        <div class="java-manual-actions">
          <PclButton variant="highlight" icon="plus" :disabled="busy || localBusy || !manualPath.trim()" @click="addCustom">添加到列表</PclButton>
          <PclButton icon="check" :disabled="busy || localBusy || !manualPath.trim() || (!automatic && manualPath.trim() === selectedPath)" @click="applyManual">{{ t('java.apply') }}</PclButton>
        </div>
      </div>
      <PclHint theme="blue">{{ t('java.manualHint') }}</PclHint>
    </PclCard>

    <PclCard :title="t('java.diagnostics')">
      <div class="pcl-actions pcl-java-actions">
        <PclButton icon="fact_check" :disabled="busy || localBusy" @click="diagnose">{{ t('java.test') }}</PclButton>
        <PclButton icon="tool-case" :disabled="busy || localBusy" @click="repair">{{ t('java.repair') }}</PclButton>
        <PclButton variant="ghost" icon="folder-open" :disabled="busy || localBusy" @click="openJavaRoot">{{ t('java.openDirectory') }}</PclButton>
      </div>

      <template v-if="diagnostic">
        <div class="pcl-java-summary">
          <span class="pcl-java-summary__dot" :class="{ ok: diagnostic.usable && diagnostic.compatible }" />
          <strong>{{ diagnostic.usable ? t('java.usable') : t('java.unusable') }}</strong>
          <span>{{ diagnostic.compatible ? t('java.compatible') : t('java.incompatible') }}</span>
        </div>
        <div class="pcl-java-meta">
          <span>{{ t('java.version') }}</span><code>{{ diagnostic.version || '—' }}</code>
          <span>{{ t('java.architecture') }}</span><code>{{ diagnostic.architecture || '—' }}{{ diagnostic.is64Bit ? ` · ${t('java.bits64')}` : '' }}</code>
          <span>{{ t('java.path') }}</span><code>{{ diagnostic.executable || diagnostic.resolved || '—' }}</code>
        </div>
        <PclHint v-if="diagnostic.recommendations?.length" theme="yellow">
          <span v-for="recommendation in diagnostic.recommendations" :key="recommendation">{{ recommendation }}</span>
        </PclHint>
        <pre v-if="diagnostic.probeOutput || diagnostic.probeError" class="pcl-java-probe">{{ diagnostic.probeOutput }}{{ diagnostic.probeError }}</pre>
      </template>
      <p v-else class="pcl-muted pcl-java-placeholder">{{ t('java.testHint') }}</p>
    </PclCard>

    <PclCard :title="t('java.download')" collapsible>
      <div class="pcl-form-row">
        <span class="pcl-form-row__label">{{ t('java.vendor') }}</span>
        <div class="pcl-form-row__control">
          <PclSelect v-model="provider" :options="providers" @update:model-value="resetDownload" />
        </div>
      </div>
      <div class="pcl-form-row">
        <span class="pcl-form-row__label">{{ t('java.version') }}</span>
        <div class="pcl-form-row__control">
          <PclSelect v-model="version" :options="versions" :placeholder="t('java.loadFirst')" />
        </div>
        <PclButton size="sm" icon="refresh-cw" :disabled="busy || localBusy" @click="loadVersions">{{ t('java.loadVersions') }}</PclButton>
      </div>
      <div class="pcl-actions">
        <PclButton icon="package" :disabled="busy || localBusy || !version" @click="loadPackages">{{ t('java.findPackages') }}</PclButton>
      </div>
      <div class="pcl-java-packages">
        <div v-for="item in packages" :key="item.url" class="pcl-java-package">
          <div>
            <strong>{{ item.name }} {{ item.version }}</strong>
            <small>{{ item.vendor }} · {{ item.runtimeOS }}</small>
          </div>
          <PclButton size="sm" variant="highlight" icon="download" :disabled="busy || localBusy" @click="install(item)">{{ t('java.install') }}</PclButton>
        </div>
        <PclLoading v-if="localBusy && packagesLoading" :text="t('java.readPackages')" inline />
      </div>
    </PclCard>
    <PclInstallProgressDialog v-model="installOpen" :title="installTitle" :task="installTask" :cancelling="installCancelling" @cancel="cancelInstall" />
  </div>
</template>

<script setup lang="ts">
import { confirmAction } from '../../../../common/confirm-action';
import { computed, onMounted, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import PclCard from '../../components/PclCard.vue';
import PclButton from '../../components/PclButton.vue';
import PclHint from '../../components/PclHint.vue';
import PclIcon from '../../components/PclIcon.vue';
import PclInstallProgressDialog from '../download/PclInstallProgressDialog.vue';
import PclCheckbox from '../../components/PclCheckbox.vue';
import PclIconButton from '../../components/PclIconButton.vue';
import PclInput from '../../components/PclInput.vue';
import PclListItem from '../../components/PclListItem.vue';
import PclLoading from '../../components/PclLoading.vue';
import PclSelect from '../../components/PclSelect.vue';
import { pickPclDirectory, pickPclFile } from '../../composables/usePclFileDialog';
import { isTaskItemFinished } from '../../composables/useTaskProgress';

type Execute = (operation: string, parameters?: Record<string, unknown>) => Promise<any>;
const props = defineProps<{ scope: Record<string, unknown>; settings: any[]; busy: boolean; execute: Execute }>();
const { t } = useI18n();
const emit = defineEmits<{ changed: [] }>();

const installed = ref<any[]>([]);
const diagnostic = ref<any>(null);
const error = ref<any>('');
const localBusy = ref(false);
const installOpen = ref(false), installTask = ref<any>(null), installCancelling = ref(false), installTitle = ref(t('java.installing'));
const packagesLoading = ref(false);
const provider = ref<any>('net.minecraft.java');
const version = ref<any>('');
const versions = ref<string[]>([]);
const packages = ref<any[]>([]);
const managedRoot = ref<any>('');
const providers = [
  { label: 'Mojang', value: 'net.minecraft.java' },
  { label: 'Adoptium', value: 'net.adoptium.java' },
  { label: 'Azul Zulu', value: 'com.azul.java' },
  { label: 'IBM Semeru', value: 'com.ibm.java' },
];
const isInstance = computed(() => props.scope.scope === 'instance');
const automaticKey = computed(() => isInstance.value ? 'AutomaticJava' : 'AutomaticJavaSwitch');
function flag(key: string) {
  const value = props.settings.find(item => item.key === key)?.value;
  return typeof value === 'string' ? ['true', '1', 'yes', 'on'].includes(value.trim().toLowerCase()) : Boolean(value);
}
const launcherAutomatic = ref(true);
watch([() => props.scope.scope, () => props.scope.instance], async (_, __, cleanUp) => {
  if (!isInstance.value) return;
  let active = true;
  cleanUp(() => { active = false; });
  try {
    const setting = await props.execute('settings.get', { scope: 'launcher', key: 'AutomaticJavaSwitch' });
    if (active) launcherAutomatic.value = ['true', '1', 'yes', 'on'].includes(String(setting.value).toLowerCase());
  } catch (e) {
    if (active) error.value = message(e);
  }
}, { immediate: true });
const automatic = computed(() => isInstance.value
  ? launcherAutomatic.value && (!flag('OverrideJavaLocation') || flag('AutomaticJava'))
  : flag('AutomaticJavaSwitch'));
const selectedPath = computed(() => String(props.settings.find(setting => setting.key === 'JavaPath')?.value || ''));
const manualPath = ref(selectedPath.value);

watch(() => props.scope.instance, () => {
  diagnostic.value = null;
  error.value = '';
  manualPath.value = selectedPath.value;
  void scan();
});
watch(selectedPath, value => { manualPath.value = value; });

function message(value: unknown): string {
  return value instanceof Error ? value.message : String(value);
}
async function perform(action: () => Promise<void>, background = false) {
  if (localBusy.value || (props.busy && !background)) return;
  error.value = '';
  localBusy.value = true;
  try {
    await action();
  } catch (exception) {
    error.value = message(exception);
  } finally {
    localBusy.value = false;
  }
}
async function fetchInstalled() {
  const result = await props.execute('java.refresh', {});
  installed.value = Array.isArray(result) ? result : (result?.runtimes || []);
}
function scan() {
  return perform(fetchInstalled, true);
}
defineExpose({ scan });
function diagnose() {
  return perform(async () => {
    diagnostic.value = await props.execute('java.diagnose', {
      ...props.scope,
      arguments: props.settings.find(setting => setting.key === 'JvmArgs')?.value || '',
    });
  });
}
function repair() {
  return perform(async () => {
    diagnostic.value = await props.execute('java.repair', props.scope);
    await fetchInstalled();
    emit('changed');
  });
}
function toggleAutomatic(value: boolean) {
  if (isInstance.value && value && !launcherAutomatic.value) {
    error.value = t('java.enableLauncherAuto');
    return;
  }
  return saveFlag(automaticKey.value, value);
}
function saveFlag(key: string, value: boolean) {
  return perform(async () => {
    await props.execute('settings.set', { ...props.scope, key, value });
    emit('changed');
  });
}
function select(path: string, refresh = false) {
  return perform(async () => {
    await props.execute('java.select', { ...props.scope, path });
    manualPath.value = path;
    if (!isInstance.value && automatic.value)
      await props.execute('settings.set', { ...props.scope, key: 'AutomaticJavaSwitch', value: false });
    if (refresh) await fetchInstalled();
    emit('changed');
  });
}
async function chooseJavaDirectory() {
  const selected = await pickPclDirectory({ title: t('java.chooseDirectory') });
  if (selected) manualPath.value = selected;
}
async function chooseJavaExecutable() {
  const selected = await pickPclFile({ title: t('java.chooseExecutable'), filters: [{ name: t('java.executableFilter'), extensions: ['exe'] }, { name: t('java.allFiles'), extensions: ['*'] }] });
  if (selected) manualPath.value = selected;
}
function runtimeTags(runtime: any): string[] {
  const tags: string[] = [];
  if (runtime?.custom) tags.push('自定义');
  else if (isManaged(runtime)) tags.push('托管');
  return tags;
}

function addCustom() {
  const path = manualPath.value.trim().replace(/^"(.*)"$/, '$1');
  if (!path) return;
  return perform(async () => {
    const result = await props.execute('java.custom.add', { path });
    if (Array.isArray(result?.runtimes)) {
      installed.value = result.runtimes;
    } else {
      await fetchInstalled();
    }
    manualPath.value = '';
    emit('changed');
  });
}

async function removeCustom(runtime: any) {
  if (!await confirmAction(`从自定义 Java 列表中移除 ${runtime.version || runtime.path}？（不会删除磁盘文件）`)) return;
  await perform(async () => {
    const result = await props.execute('java.custom.remove', { path: runtime.path });
    if (Array.isArray(result?.runtimes)) {
      installed.value = result.runtimes;
    } else {
      await fetchInstalled();
    }
    emit('changed');
  });
}

function applyManual() {
  let path = manualPath.value.trim().replace(/^"(.*)"$/, '$1');
  if (!path) return;
  if (!/\.exe$/i.test(path) && !/[\\/]java$/i.test(path) && !/[\\/]bin[\\/]?$/i.test(path)) {
    path = `${path.replace(/[\\/]+$/, '')}\\bin\\java.exe`;
  } else if (/[\\/]bin[\\/]?$/i.test(path)) {
    path = `${path.replace(/[\\/]+$/, '')}\\java.exe`;
  }
  return select(path, true);
}
async function remove(runtime: any) {
  if (!await confirmAction(t('java.confirmRemove', { name: runtime.version || runtime.path }))) return;
  await perform(async () => {
    await props.execute('java.remove', { name: runtime.path, path: runtime.path, confirm: true });
    await fetchInstalled();
    emit('changed');
  });
}
function resetDownload() {
  versions.value = [];
  version.value = '';
  packages.value = [];
}
function loadVersions() {
  return perform(async () => {
    const result = await props.execute('component.versions', { uid: provider.value });
    versions.value = (result?.versions || []).map((item: any) => String(item.version || '')).filter(Boolean);
  });
}
function loadPackages() {
  if (!version.value) return;
  return perform(async () => {
    packagesLoading.value = true;
    try {
      packages.value = await props.execute('java.versions', { uid: provider.value, version: version.value });
    } finally {
      packagesLoading.value = false;
    }
  });
}
async function cancelInstall() {
  installCancelling.value = true;
  try { if (installTask.value?.taskId) await props.execute('neo.task.cancel', { taskId: installTask.value.taskId }); }
  catch { /* already terminal */ }
}

function install(metadata: any) {
  return perform(async () => {
    installTitle.value = t('java.installingNamed', { name: metadata?.name || metadata?.version || '' });
    installTask.value = null;
    installCancelling.value = false;
    installOpen.value = true;
    try {
      let task: any = await props.execute('neo.task.start', { operation: 'java.install', priority: 'high', parameters: { metadata } });
      while (task && !isTaskItemFinished(task)) {
        installTask.value = task;
        await new Promise(resolve => setTimeout(resolve, 300));
        task = await props.execute('neo.task.status', { taskId: task.taskId });
      }
      installTask.value = task;
      if (!task || task.state !== 'succeeded') throw new Error(task?.error || t('java.installFailed'));
      await fetchInstalled();
      emit('changed');
    } finally {
      installOpen.value = false;
      installCancelling.value = false;
      installTask.value = null;
    }
  });
}
async function loadManagedRoot() {
  try {
    const info = await props.execute('runtime.info', {});
    let root = String(info.javaRoot || 'java');
    if (!/^[A-Za-z]:[\\/]/.test(root) && !root.startsWith('/') && info.dataRoot) {
      root = `${String(info.dataRoot).replace(/[\\/]+$/, '')}/${root.replace(/^[\\/]+/, '')}`;
    }
    managedRoot.value = root.replace(/[\\/]+$/, '').replace(/\\/g, '/');
  } catch {
    managedRoot.value = '';
  }
}
function isManaged(runtime: any): boolean {
  if (!managedRoot.value) return false;
  const path = String(runtime?.path || '').replace(/\\/g, '/').replace(/\/+/g, '/');
  return path.toLowerCase().startsWith(`${managedRoot.value.toLowerCase()}/`);
}
async function openJavaRoot() {
  try {
    if (!managedRoot.value) await loadManagedRoot();
    if (managedRoot.value) await props.execute('desktop.open-path', { path: managedRoot.value });
  } catch (exception) {
    error.value = message(exception);
  }
}
function runtimeTitle(runtime: any): string {
  return t('java.runtimeNamed', { version: runtime.version || runtime.id || t('java.unknownVersion') });
}
function runtimeInfo(runtime: any): string {
  const bits = typeof runtime.is64Bit === 'boolean' ? t(runtime.is64Bit ? 'java.bits64' : 'java.bits32') : '';
  return [bits, runtime.architecture, runtime.path].filter(Boolean).join(' · ');
}

onMounted(() => {
  void loadManagedRoot();
  void scan();
});
</script>

<style scoped>
.java-manual-row,
.java-manual-path,
.java-manual-actions {
  display: flex;
  align-items: center;
  gap: 8px;
}

.java-manual-row {
  flex-wrap: wrap;
  margin-bottom: 10px;
}

.java-manual-path {
  flex: 1 1 260px;
  min-width: 0;
}

.java-manual-path > :first-child {
  flex: 1;
  min-width: 0;
}

.pcl-java-list {
  max-height: 420px;
  overflow-y: auto;
}

.pcl-java-actions {
  margin-top: 0;
}

.pcl-java-summary {
  display: flex;
  align-items: center;
  gap: 8px;
  margin: 14px 0 10px;
  font-size: calc(13px * var(--pcl-font-scale, 1));
}

.pcl-java-summary strong {
  font-weight: 700;
}

.pcl-java-summary span:last-child {
  color: var(--pcl-muted);
}

.pcl-java-summary__dot {
  width: 9px;
  height: 9px;
  border-radius: 50%;
  background: var(--pcl-danger);
}

.pcl-java-summary__dot.ok {
  background: #34d399;
}

.pcl-java-meta {
  display: grid;
  grid-template-columns: 44px minmax(0, 1fr);
  gap: 5px 10px;
  color: var(--pcl-muted);
  font-size: calc(12px * var(--pcl-font-scale, 1));
}

.pcl-java-meta code {
  overflow: hidden;
  color: var(--pcl-text);
  font: calc(12px * var(--pcl-font-scale, 1))/1.5 ui-monospace, Consolas, monospace;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.pcl-java-probe {
  max-height: 160px;
  margin: 10px 0 0;
  padding: 9px 11px;
  overflow: auto;
  border-radius: 3px;
  background: var(--pcl-c8);
  color: var(--pcl-muted);
  font: calc(11px * var(--pcl-font-scale, 1))/1.5 ui-monospace, Consolas, monospace;
  white-space: pre-wrap;
  overflow-wrap: anywhere;
}

.pcl-java-placeholder {
  margin: 12px 0 0;
  font-size: calc(13px * var(--pcl-font-scale, 1));
}

.pcl-java-packages {
  margin-top: 10px;
}

.pcl-java-package {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 10px;
  min-height: 44px;
  border-bottom: 1px solid var(--pcl-border);
}

.pcl-java-package > div {
  display: flex;
  flex-direction: column;
  min-width: 0;
}

.pcl-java-package strong {
  overflow: hidden;
  color: var(--pcl-text);
  font-size: calc(13px * var(--pcl-font-scale, 1));
  font-weight: 400;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.pcl-java-package small {
  margin-top: 2px;
  color: var(--pcl-muted);
  font-size: calc(11px * var(--pcl-font-scale, 1));
}
</style>
