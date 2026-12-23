<!-- SPDX-License-Identifier: MPL-2.0 -->
<template>
  <PackImportDialog v-model="importOpen" @submit="importInstance" />
  <div class="ef-instances">
    <div class="ef-instances__toolbar">
      <EfSearchBox v-model="query" placeholder="按名称、版本、分组筛选" />
      <EfButton v-if="!selecting" icon="drive_file_move" :disabled="busy || !instances.length" @click="selecting = true">批量分组</EfButton>
      <template v-else>
        <EfButton icon="select_all" :disabled="busy" @click="selectVisible(filtered)">全选筛选结果</EfButton>
        <EfButton variant="accent" icon="folder" :disabled="busy || !selectedIds.length" @click="openBatch">移动 {{ selectedIds.length }} 个实例</EfButton>
        <EfButton variant="ghost" :disabled="busy" @click="resetSelection">取消多选</EfButton>
      </template>
      <EfButton v-if="!selecting" variant="accent" icon="add" @click="openCreate">新建实例</EfButton>
      <EfButton v-if="!selecting" icon="upload_file" :disabled="busy" @click="importOpen = true">导入</EfButton>
    </div>

    <div v-if="filtered.length" class="ef-instances__table">
      <div class="ef-instances__head">
        <span>No.</span>
        <span>名称</span>
        <span>版本</span>
        <span>分组</span>
        <span>状态</span>
        <span>操作</span>
      </div>
      <article v-for="(item, index) in filtered" :key="item.id" class="ef-instance-row" @contextmenu.prevent="!selecting && openActions(item)" :class="{ current: selecting ? selectedIds.includes(item.id) : item.id === selected?.id }">
        <input v-if="selecting" type="checkbox" :aria-label="item.name || item.id" :checked="selectedIds.includes(item.id)" @change="toggleSelected(item)" />
        <EfField v-else :value="String(index + 1).padStart(3, '0')" />
        <button type="button" class="ef-instance-row__name" @click="selecting ? toggleSelected(item) : emit('select', item)">
          <span class="ef-instance-row__icon"><img v-if="icons?.[item.id]" :src="icons[item.id]" alt="" /><span v-else class="material-icons">inventory_2</span><InstanceFormatBadge :instance="item" /></span>
          <strong>{{ item.name?.trim() || item.id }}</strong>
        </button>
        <span class="ef-instance-row__version">{{ instanceVersion(item) }}</span>
        <span class="ef-instance-row__group">{{ item.group || '—' }}</span>
        <span class="ef-instance-row__state" :class="{ running: item.running }">{{ item.running ? '运行中' : '空闲' }}</span>
        <div v-if="!selecting" class="ef-instance-row__actions">
          <EfIconButton icon="play_arrow" label="启动" :disabled="busy || item.running" @click="emit('launch', item)" />
          <EfIconButton icon="folder_open" label="打开文件夹" :disabled="busy" @click="openFolder(item)" />
          <EfIconButton icon="tune" label="详情" @click="emit('open', item)" />
          <EfIconButton icon="more_horiz" label="更多" @click="openActions(item)" />
        </div>
      </article>
    </div>
    <EfEmpty v-else title="没有实例" description="新建一个实例，或从整合包导入。" icon="inventory_2" />

    <EfDialog v-model="batchOpen" :title="`移动 ${selectedIds.length} 个实例`">
      <div class="ef-form">
        <label>目标分组<EfSelect v-model="destination" :options="groupOptions" /></label>
        <label v-if="destination === 0">新分组名称<EfInput v-model="newGroup" /></label>
      </div>
      <template #actions>
        <EfButton variant="ghost" @click="batchOpen = false">取消</EfButton>
        <EfButton variant="accent" :disabled="busy || !selectedIds.length || (destination === 0 && !newGroup.trim())" @click="applyBatch">确定</EfButton>
      </template>
    </EfDialog>

    <EfDialog v-model="createOpen" title="新建实例">
      <div class="ef-form">
        <label>名称<EfInput v-model="form.name" placeholder="自动生成" /></label>
        <label>Minecraft<EfSelect v-model="form.version" :options="versionOptions" placeholder="选择版本" /></label>
        <label>加载器<EfSelect v-model="form.loader" :options="loaderOptions" /></label>
        <label v-if="form.loader">加载器版本<EfSelect v-model="form.loaderVersion" :options="loaderVersionOptions" placeholder="选择版本" /></label>
      </div>
      <template #actions>
        <EfButton variant="ghost" @click="createOpen = false">取消</EfButton>
        <EfButton variant="accent" :busy="creating" :disabled="!form.version || (!!form.loader && !form.loaderVersion)" @click="createInstance">创建</EfButton>
      </template>
    </EfDialog>

    <EfDialog v-model="actionOpen" :title="actionTitle">
      <p class="ef-action-copy">{{ actionTarget?.name }}</p>
      <EfInput v-if="actionKind" v-model="actionValue" :placeholder="actionKind === 'group' ? '分组名称' : '新名称'" />
      <div class="ef-action-list">
        <EfButton variant="ghost" icon="search" @click="inferName">推断实例名称</EfButton>
        <EfButton variant="ghost" icon="edit" @click="startRename('rename')">重命名</EfButton>
        <EfButton variant="ghost" icon="content_copy" @click="startRename('copy')">复制</EfButton>
        <EfButton variant="ghost" icon="folder" @click="startRename('group')">移动分组</EfButton>
        <EfButton variant="ghost" icon="fact_check" @click="runAction('verify')">校验</EfButton>
        <EfButton variant="ghost" icon="stop_circle" :disabled="!actionTarget?.running" @click="runAction('stop')">停止</EfButton>
        <EfButton variant="red" icon="delete" @click="removeInstance">删除</EfButton>
      </div>
      <template #actions>
        <EfButton variant="ghost" @click="actionOpen = false">关闭</EfButton>
        <EfButton v-if="actionKind" variant="accent" :busy="busy" @click="applyRename">确定</EfButton>
      </template>
    </EfDialog>
  </div>
</template>

<script setup lang="ts">
import { confirmAction } from '../../../common/confirm-action';
import PackImportDialog from '../../../components/PackImportDialog.vue';
import { useInstanceDraft } from '../../../common/launcher-session';
import { computed, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import EfButton from '../components/EfButton.vue';
import EfDialog from '../components/EfDialog.vue';
import EfEmpty from '../components/feedback/EfEmpty.vue';
import EfField from '../components/data/EfField.vue';
import EfIconButton from '../components/controls/EfIconButton.vue';
import EfInput from '../components/EfInput.vue';
import EfSearchBox from '../components/controls/EfSearchBox.vue';
import EfSelect from '../components/EfSelect.vue';
import InstanceFormatBadge from '../../../components/InstanceFormatBadge.vue';

const props = defineProps<{
  instances: any[];
  icons?: Record<string, string>;
  selected?: any;
  busy: boolean;
  execute: (op: string, p?: Record<string, unknown>) => Promise<any>;
}>();
const emit = defineEmits<{
  select: [instance: any];
  open: [instance: any];
  launch: [instance: any];
  changed: [createdId?: string];
  toast: [type: 'success' | 'error' | 'info', title: string, message?: string];
}>();
function instanceVersion(item: any) {
  const version = String(item.minecraftVersion || item.runtime?.minecraftVersion || item.version || item.runtime?.minecraft || 'Minecraft');
  const loader = String(item.loaderType || '').trim();
  return loader && loader !== 'vanilla' ? `${version} · ${loader.toUpperCase()}${item.loaderVersion ? ` ${item.loaderVersion}` : ''}` : `${version} · Vanilla`;
}

import { useGroupSelection } from '../../../composables/useGroupSelection';
const { selectedIds, selecting, toggleSelected, selectVisible, resetSelection } = useGroupSelection(() => props.instances);
const batchOpen = ref(false), destination = ref<string | number>(0), newGroup = ref('');
const groupOptions = computed(() => [
  { label: '新建分组', value: 0 }, { label: '未分组', value: '' },
  ...[...new Set(props.instances.map(item => String(item.group || '')).filter(Boolean))].sort().map(value => ({ label: value, value })),
]);
function openBatch() {
  destination.value = 0;
  newGroup.value = '';
  batchOpen.value = true;
}
async function applyBatch() {
  const group = destination.value === 0 ? newGroup.value.trim().replace(/\s+/g, ' ') : destination.value;
  if (destination.value === 0 && (!group || group === '-' || group === '__regular')) {
    emit('toast', 'error', '请输入有效的分组名称');
    return;
  }
  try {
    await props.execute('instance.group-many', { instances: [...selectedIds.value], group });
    batchOpen.value = false;
    resetSelection();
    emit('changed');
    emit('toast', 'success', '分组已更新');
  } catch { /* The shell reports the backend error and keeps the selection for retry. */ }
}
const query = ref('');
const createOpen = ref(false);
const creating = ref(false);
const versions = ref<any[]>([]);
const loaderVersions = ref<any[]>([]);
const form = ref({ name: '', version: '', loader: '', loaderVersion: '' });
const actionOpen = ref(false);
const actionTarget = ref<any>(null);
const actionKind = ref<'' | 'rename' | 'copy' | 'group'>('');
const actionValue = ref('');
useInstanceDraft(() => actionTarget.value?.id, () => actionOpen.value && !!actionKind.value,
  () => { actionKind.value = ''; actionOpen.value = false; }, () => JSON.stringify([actionKind.value, actionValue.value]));
const actionTitle = computed(() => actionKind.value ? '编辑实例' : '实例操作');

const { t } = useI18n();
const loaderOptions = [
  { label: '原版', value: '' },
  { label: 'Fabric', value: 'fabric' },
  { label: 'Quilt', value: 'quilt' },
  { label: 'Forge', value: 'forge' },
  { label: 'NeoForge', value: 'neoforge' },
  { get label() { return t('pcl.features.cleanroom.label'); }, value: 'cleanroom' },
  { get label() { return t('pcl.features.outlands.label'); }, value: 'outlands' },
  { label: 'Legacy Fabric', value: 'legacyfabric' },
];
const loaderUid: Record<string, string> = {
  fabric: 'net.fabricmc.fabric-loader',
  quilt: 'org.quiltmc.quilt-loader',
  forge: 'net.minecraftforge',
  neoforge: 'net.neoforged',
  cleanroom: 'com.cleanroommc.cleanroom',
  outlands: 'top.outlands.outlands',
};

const versionOptions = computed(() => versions.value.map(entry => ({ label: versionOf(entry), value: versionOf(entry) })));
const loaderVersionOptions = computed(() => loaderVersions.value.map(entry => ({ label: versionOf(entry), value: versionOf(entry) })));
const filtered = computed(() => {
  const text = query.value.trim().toLowerCase();
  if (!text) return props.instances;
  return props.instances.filter((item: any) => [
    item.name, item.id, item.legacyId, item.group, item.version, item.minecraftVersion, item.runtime?.minecraftVersion,
    item.runtime?.minecraft, item.loaderType, item.loaderVersion,
  ].join(' ').toLowerCase().includes(text));
});

function versionOf(entry: any) {
  return String(entry?.version || entry?.versionId || entry?.id || entry?.name || '');
}

watch(() => [form.value.loader, form.value.version], () => {
  void loadLoaderVersions(form.value.loader);
}, { flush: 'post' });

async function openCreate() {
  createOpen.value = true;
  form.value = { name: '', version: '', loader: '', loaderVersion: '' };
  if (!versions.value.length) {
    try {
      const result: any = await props.execute('component.versions', { uid: 'net.minecraft' });
      const list = Array.isArray(result) ? result : (result?.versions || []);
      versions.value = list;
      const latest = list[list.length - 1];
      if (latest && !form.value.version) form.value.version = versionOf(latest);
    } catch {
      /* handled by shell */
    }
  }
}

let loaderRequest = 0;
async function loadLoaderVersions(loader: string) {
  const request = ++loaderRequest;
  const previous = form.value.loaderVersion;
  loaderVersions.value = [];
  form.value.loaderVersion = '';
  if (!loader || !form.value.version) return;
  try {
    const result: any = loader === 'legacyfabric'
      ? await props.execute('special.loader.versions', { loader: 'legacyfabric', minecraftVersion: form.value.version })
      : await props.execute('component.versions', { uid: loaderUid[loader], minecraftVersion: form.value.version });
    if (request !== loaderRequest) return;
    const list: any[] = Array.isArray(result) ? result : (result?.versions || []);
    loaderVersions.value = list;
    form.value.loaderVersion = previous && list.some(entry => versionOf(entry) === previous)
      ? previous : versionOf(list[list.length - 1]);
  } catch {
    /* ignore */
  }
}

async function createInstance() {
  if (!form.value.version || (form.value.loader && !form.value.loaderVersion)) return;
  creating.value = true;
  try {
    const parameters: Record<string, unknown> = {
      name: form.value.name.trim() || `${form.value.version} ${form.value.loader || 'Vanilla'}`.trim(),
      version: form.value.version,
    };
    if (form.value.loader && form.value.loader !== 'legacyfabric') {
      parameters.loader = form.value.loader;
      parameters.loaderVersion = form.value.loaderVersion;
    }
    if (form.value.loader && !['forge', 'neoforge', 'fabric', 'quilt'].includes(form.value.loader)) {
      parameters.targetFormat = 'prism';
    }
    let task: any = await props.execute('neo.task.start', { operation: 'instance.create', priority: 'high', parameters });
    while (task && !task.finished) {
      await new Promise(resolve => setTimeout(resolve, 350));
      task = await props.execute('neo.task.status', { taskId: task.taskId });
    }
    if (task?.state !== 'succeeded') throw new Error(task?.error || '创建失败');
    emit('toast', 'success', '实例已创建', parameters.name as string);
    createOpen.value = false;
    emit('changed', task.createdInstanceReference || task.createdInstanceId);
  } catch (error: any) {
    emit('toast', 'error', '创建失败', error?.message || String(error));
  } finally {
    creating.value = false;
  }
}

const importOpen = ref(false);
async function importInstance(path:string, name:string) {
  try {
    const parameters = { source: path, ...(name ? { name } : {}) };
    if (!path) return;
    let task: any = await props.execute('neo.task.start', { operation: 'instance.import', priority: 'high', parameters });
    while (task && !task.finished) {
      await new Promise(resolve => setTimeout(resolve, 400));
      task = await props.execute('neo.task.status', { taskId: task.taskId });
    }
    if (task?.state !== 'succeeded') throw new Error(task?.error || '导入失败');
    emit('toast', 'success', '导入完成');
    emit('changed', task.createdInstanceReference || task.createdInstanceId);
  } catch (error: any) {
    emit('toast', 'error', '导入失败', error?.message || String(error));
  }
}

async function openFolder(instance: any) {
  try { await props.execute('instance.open-folder', { instance: instance.id }); } catch { /* shell toast */ }
}

function openActions(instance: any) {
  actionTarget.value = instance;
  actionKind.value = '';
  actionValue.value = '';
  actionOpen.value = true;
}

async function inferName() {
  const id = actionTarget.value?.id;
  if (!id) return;
  try {
    const info:any = await props.execute('instance.inferName', { instance:id });
    if (!actionOpen.value || actionTarget.value?.id !== id) return;
    startRename('rename');
    actionValue.value = info.suggestedName;
  } catch(e) { emit('toast', 'error', '推断失败', String(e)); }
}

function startRename(kind: 'rename' | 'copy' | 'group') {
  actionKind.value = kind;
  actionValue.value = kind === 'group' ? (actionTarget.value?.group || '') : (actionTarget.value?.name || '');
}

async function applyRename() {
  if (!actionTarget.value || !actionKind.value) return;
  try {
    const parameters: Record<string, unknown> = { instance: actionTarget.value.id };
    if (actionKind.value === 'group') parameters.group = actionValue.value;
    else parameters.name = actionValue.value;
    await props.execute(`instance.${actionKind.value}`, parameters);
    emit('toast', 'success', '已更新');
    actionKind.value = '';
    actionOpen.value = false;
    emit('changed');
  } catch { /* shell toast */ }
}

async function runAction(op: string) {
  if (!actionTarget.value) return;
  try {
    await props.execute(`instance.${op}`, { instance: actionTarget.value.id });
    emit('toast', 'success', op === 'verify' ? '校验完成' : '已停止');
    actionOpen.value = false;
    emit('changed');
  } catch { /* shell toast */ }
}

async function removeInstance() {
  if (!actionTarget.value) return;
  if (!await confirmAction(`删除实例“${actionTarget.value.name}”？此操作不可撤销。`, () => actionTarget.value?.id)) return;
  try {
    await props.execute('instance.delete', { instance: actionTarget.value.id, confirm: true });
    emit('toast', 'success', '实例已删除');
    actionOpen.value = false;
    emit('changed');
  } catch { /* shell toast */ }
}
</script>
<style scoped>
.ef-instance-row__icon { position: relative; display: inline-flex; width: 28px; height: 28px; flex: 0 0 28px; align-items: center; justify-content: center; }
.ef-instance-row__icon img { width: 100%; height: 100%; border-radius: 5px; object-fit: contain; }
.ef-instance-row__icon :deep(.instance-format-badge) { right: 0; bottom: 0; transform: scale(.72); transform-origin: bottom right; }
</style>

<style scoped>
.ef-instances { width: 100%; }
.ef-instance-row input[type=checkbox] { accent-color: var(--ef-accent); }
.ef-instances__toolbar {
  flex-wrap: wrap;
  display: flex;
  gap: 8px;
  align-items: center;
  margin-bottom: 12px;
}
.ef-instances__toolbar > :first-child { flex: 1; }
.ef-instances__table {
  border-top: 1px solid var(--ef-ink);
}
.ef-instances__head,
.ef-instance-row {
  display: grid;
  grid-template-columns: 56px minmax(160px, 1.4fr) minmax(110px, .8fr) minmax(90px, .6fr) 74px auto;
  gap: 8px;
  align-items: center;
}
.ef-instances__head {
  padding: 5px 4px;
  border-bottom: 1px solid var(--ef-rule);
  color: var(--ef-ink-3, #8a8a86);
  font-family: var(--ef-font-ui);
  font-size: 8px;
  letter-spacing: .14em;
  text-transform: uppercase;
}
.ef-instance-row {
  padding: 7px 4px;
  border-bottom: 1px solid var(--ef-rule);
}
.ef-instance-row.current { background: var(--ef-signal); }
.ef-instance-row.current .ef-instance-row__version,
.ef-instance-row.current .ef-instance-row__group { color: var(--ef-on-signal); }
.ef-instance-row__name {
  display: flex;
  align-items: center;
  gap: 8px;
  min-width: 0;
  padding: 0;
  border: 0;
  background: transparent;
  color: inherit;
  text-align: left;
  cursor: pointer;
}
.ef-instance-row__name img {
  width: 24px;
  height: 24px;
  object-fit: contain;
  border: 1px solid var(--ef-rule);
}
.ef-instance-row__name .material-icons { font-size: 18px; color: var(--ef-ink-2); }
.ef-instance-row__name strong {
  overflow: hidden;
  font-family: var(--ef-font-ui);
  font-size: 12px;
  font-weight: 700;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.ef-instance-row__version,
.ef-instance-row__group {
  overflow: hidden;
  color: var(--ef-ink-2);
  font-size: 10px;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.ef-instance-row__state {
  padding: 1px 5px;
  border: 1px dashed var(--ef-rule);
  color: var(--ef-ink-2);
  font-family: var(--ef-font-ui);
  font-size: 8px;
  letter-spacing: .08em;
  text-align: center;
  text-transform: uppercase;
}
.ef-instance-row__state.running {
  border-style: solid;
  border-color: var(--ef-ink);
  background: var(--ef-signal);
  color: var(--ef-on-signal);
}
.ef-instance-row__actions { display: flex; gap: 2px; }
.ef-form { display: flex; flex-direction: column; gap: 10px; min-width: min(380px, 80vw); }
.ef-form label {
  display: flex;
  flex-direction: column;
  gap: 4px;
  color: var(--ef-ink-2);
  font-family: var(--ef-font-ui);
  font-size: 9px;
  letter-spacing: .1em;
  text-transform: uppercase;
}
.ef-action-copy {
  margin: 0 0 8px;
  color: var(--ef-ink-2);
  font-size: 11px;
}
.ef-action-list {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
  margin-top: 10px;
  max-width: 380px;
}
@media (max-width: 900px) {
  .ef-instances__head { display: none; }
  .ef-instance-row { grid-template-columns: 36px minmax(120px, 1fr) auto; }
  .ef-instance-row__version,
  .ef-instance-row__group,
  .ef-instance-row__state { display: none; }
}
</style>
