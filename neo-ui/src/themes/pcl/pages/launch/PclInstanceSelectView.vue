<template>
  <section class="pcl-instance-select">
    <header class="pcl-instance-select__head">
      <PclIconButton icon="arrow-left" :label="t('launch.back')" :size="28" @click="resetSelection(); emit('back')" />
      <div>
        <h1>{{ t('launch.chooseInstance') }}</h1>
        <p>{{ t('pcl.instanceSelect.chooseHint') }}</p>
      </div>
    </header>

    <div class="pcl-instance-select__body">
      <aside class="pcl-instance-select__folders">
        <div class="pcl-instance-select__label">{{ t('instance.instanceDir') }}</div>
        <button class="pcl-folder" :class="{ active: activeFolder === '' }" type="button" @click="activeFolder = ''">
          <PclIcon name="box" :size="17" />
          <span>{{ t('pcl.instanceSelect.all') }}</span>
          <small>{{ instances.length }}</small>
        </button>
        <button
          v-for="folder in folders"
          :key="folder"
          class="pcl-folder"
          :class="{ active: activeFolder === folder }"
          type="button"
          @click="activeFolder = folder"
        >
          <PclIcon name="folder-open" :size="17" />
          <span>{{ folder }}</span>
          <small>{{ folderCount(folder) }}</small>
        </button>

        <div v-if="preferences.showTotalPlaytime" class="pcl-playtime-summary">
          <span>总计游玩时间</span>
          <strong>{{ totalPlayTimeText }}</strong>
        </div>

        <div class="pcl-folder-actions">
          <button type="button" @click="createFolder"><PclIcon name="folder-plus" :size="16" />{{ t('pcl.instanceSelect.newFolder') }}</button>
          <button type="button" @click="emit('download')"><PclIcon name="file-input" :size="16" />{{ t('download.importPack') }}</button>
        </div>
      </aside>

      <main class="pcl-instance-select__main">
        <PclSearchBox v-model="search" :placeholder="t('pcl.instanceSelect.search')" class="pcl-instance-select__search" />

        <div class="pcl-batch-actions">
          <PclButton v-if="!selecting" icon="folder-open" :disabled="!instances.length" @click="selecting = true">{{ t('app.batchGroup') }}</PclButton>
          <template v-else>
            <PclButton variant="highlight" icon="folder-open" :disabled="saving || !selectedIds.length" @click="moveSelected">{{ t('app.moveBatch', { count: selectedIds.length }) }}</PclButton>
            <PclButton :disabled="saving" @click="selectVisible(filteredInstances)">{{ t('app.selectFiltered') }}</PclButton>
            <PclButton variant="ghost" :disabled="saving" @click="resetSelection">{{ t('app.cancelSelection') }}</PclButton>
          </template>
        </div>
        <div class="pcl-instance-select__list">
          <PclCard
            v-for="group in instanceGroups"
            :key="group.id"
            collapsible
            :open="expandedGroups.has(group.id)"
            @update:open="setGroup(group.id, $event)"
          >
            <template #title>
              <span class="pcl-instance-group-title">{{ group.label }} <small>({{ group.items.length }})</small></span>
            </template>
            <template #actions>
              <span class="pcl-instance-group-hint">{{ t('pcl.instanceSelect.count', { count: group.items.length }) }}</span>
            </template>

            <div class="pcl-instance-card__items">
              <div v-for="item in group.items" :key="item.id" class="pcl-instance-row-wrap" @contextmenu.prevent="!selecting && openContext(item, $event)">
                <PclListItem
                  :title="item.name?.trim() || item.id"
                  :info="instanceInfo(item)"
                  :selected="selecting ? selectedIds.includes(item.id) : item.id === selected?.id"
                  @click="selecting ? toggleSelected(item) : emit('select', item)"
                >
                  <template #icon>
                    <span class="pcl-instance-select__icon-wrap"><img class="pcl-instance-select__icon" :src="icons[item.id] || fallback" :alt="item.name" /><InstanceFormatBadge :instance="item" /></span>
                  </template>
                  <template #actions>
                    <PclIcon v-if="item.running" name="play" :size="14" class="pcl-instance-running" />
                    <PclCheckbox v-if="selecting" :model-value="selectedIds.includes(item.id)" :disabled="saving" @click.stop @update:model-value="toggleSelected(item)" />
                    <PclIconButton v-else icon="settings" :label="t('pcl.instanceSelect.actions')" :size="26" @click.stop="openContext(item, $event)" />
                  </template>
                </PclListItem>
              </div>
            </div>
          </PclCard>

          <div v-if="!filteredInstances.length" class="pcl-instance-select__empty">
            <PclIcon name="boxes" :size="38" />
            <strong>{{ t('pcl.instanceSelect.none') }}</strong>
            <span>{{ t('pcl.instanceSelect.noneHint') }}</span>
            <PclButton variant="highlight" icon="download" @click="emit('download')">{{ t('pcl.instanceSelect.openDownload') }}</PclButton>
          </div>
        </div>
      </main>
    </div>

    <div v-if="contextOpen" class="pcl-select-menu-backdrop" @click="closeContext" @contextmenu.prevent="closeContext" />
    <div v-if="contextOpen && contextItem" class="pcl-select-menu" :style="{ left: `${contextPos.x}px`, top: `${contextPos.y}px` }" role="menu" @click.stop>
      <div class="pcl-select-menu__head">{{ contextItem.name || t('pcl.instanceSelect.actions') }}</div>
      <button type="button" @click="runContextAction('inferName')"><PclIcon name="search" :size="15" /><span>{{ t('instance.inferName') }}</span></button>
      <button type="button" @click="runContextAction('rename')"><PclIcon name="pencil" :size="15" /><span>{{ t('instance.rename') }}</span></button>
      <button type="button" @click="runContextAction('group')"><PclIcon name="folder-open" :size="15" /><span>{{ t('app.moveGroup') }}</span></button>
      <button type="button" @click="runContextAction('copy')"><PclIcon name="copy" :size="15" /><span>{{ t('xmcl.instance.copy') }}</span></button>
      <button v-if="contextItem?.format === 'vanilla-compatible' || contextItem?.vanillaCompatible === true" type="button" @click="runContextAction('convert')"><PclIcon name="copy" :size="15" /><span>{{ t('pcl.conversion.action') }}</span></button>
      <button type="button" @click="runContextAction('verify')"><PclIcon name="shield-check" :size="15" /><span>{{ t('instance.verify') }}</span></button>
      <button type="button" @click="runContextAction('stop')"><PclIcon name="power" :size="15" /><span>{{ t('xmcl.instance.stop') }}</span></button>
      <div class="pcl-select-menu__sep" />
      <button type="button" class="danger" @click="runContextAction('delete')"><PclIcon name="trash-2" :size="15" /><span>{{ t('instance.delete') }}</span></button>
    </div>
    <PclMsg v-model="folderDialog" :title="t('pcl.instanceSelect.newFolderPrompt')" v-model:answer="folderName" @finish="finishFolder" />
  </section>
</template>

<script setup lang="ts">
import { computed, ref } from 'vue';
import { useI18n } from 'vue-i18n';
import fallback from '../../../xmcl-port/assets/minecraft.webp';
import PclSearchBox from '../../components/PclSearchBox.vue';
import PclCard from '../../components/PclCard.vue';
import PclButton from '../../components/PclButton.vue';
import InstanceFormatBadge from '../../../../components/InstanceFormatBadge.vue';
import PclIcon from '../../components/PclIcon.vue';
import PclIconButton from '../../components/PclIconButton.vue';
import PclListItem from '../../components/PclListItem.vue';
import PclMsg from '../../components/PclMsg.vue';
import { formatPlayTime, instancePlayTimeSeconds, totalPlayTimeSeconds } from '../../../../common/playtime';
import { neoUiPreferences, persistNeoUiPreferences } from '../../../../neo-ui-preferences';

const props = defineProps<{ instances: any[]; icons: Record<string, string>; selected?: any }>();
const emit = defineEmits<{ select: [instance: any]; back: []; download: []; action: [instance: any, action: string] }>();
const { t } = useI18n();
const search = ref(''), activeFolder = ref('');
import PclCheckbox from '../../components/PclCheckbox.vue';
import { useGroupSelection } from '../../../../composables/useGroupSelection';
const { selecting, selectedIds, saving, toggleSelected, selectVisible, resetSelection, moveSelected } = useGroupSelection(() => props.instances);
defineExpose({ startGrouping: () => { selecting.value = true; } });
const preferences = neoUiPreferences;
const contextItem = ref<any>(null), contextOpen = ref(false);
const folderDialog = ref(false), folderName = ref('');
const folders = computed(() => {
  const assigned = props.instances.map(item => String(item.group || '').trim()).filter(Boolean);
  return [...new Set([...preferences.instanceFolders, ...assigned])].sort((a, b) => a.localeCompare(b));
});
const filteredInstances = computed(() => { const query = search.value.trim().toLowerCase(); return props.instances.filter(item => (!activeFolder.value || String(item.group || '') === activeFolder.value) && (!query || `${item.name} ${item.id} ${item.legacyId || ''} ${item.group || ''} ${item.runtime?.minecraftVersion || item.minecraftVersion || ''}`.toLowerCase().includes(query))); });
const instanceGroups = computed(() => { const groups = new Map<string, any[]>(); for (const item of filteredInstances.value) { const id = String(item.group || '').trim() || '__regular'; const list = groups.get(id) || []; list.push(item); groups.set(id, list); } return [...groups.entries()].map(([id, items]) => ({ id, label: id === '__regular' ? t('pcl.instanceSelect.regular') : id, items })); });
const expandedGroups = computed(() => new Set(instanceGroups.value.map(group => group.id).filter(id => !preferences.pclHomeInstanceCollapsedGroups.includes(id))));
function setGroup(id: string, open: boolean) {
  const collapsed = new Set(preferences.pclHomeInstanceCollapsedGroups);
  if (open) collapsed.delete(id);
  else collapsed.add(id);
  preferences.pclHomeInstanceCollapsedGroups = [...collapsed];
  persistNeoUiPreferences();
}
function folderCount(folder: string) { return props.instances.filter(item => String(item.group || '') === folder).length; }
function createFolder() {
  folderName.value = '';
  folderDialog.value = true;
}
function finishFolder(confirmed: boolean) {
  folderDialog.value = false;
  const name = folderName.value.trim().replace(/\s+/g, ' ');
  if (!confirmed || !name || name === '-' || name === '__regular') return;
  if (!folders.value.includes(name)) {
    preferences.instanceFolders = [...preferences.instanceFolders, name];
    persistNeoUiPreferences();
  }
  activeFolder.value = name;
}
const contextPos = ref({ x: 0, y: 0 });
function openContext(item: any, event?: MouseEvent) {
  contextItem.value = item;
  const menuWidth = 210;
  const menuHeight = 334;
  const rawX = event ? event.clientX : Math.round(window.innerWidth / 2);
  const rawY = event ? event.clientY : Math.round(window.innerHeight / 2);
  contextPos.value = {
    x: Math.max(8, Math.min(rawX, window.innerWidth - menuWidth - 8)),
    y: Math.max(48, Math.min(rawY, window.innerHeight - menuHeight - 8)),
  };
  contextOpen.value = true;
}
function closeContext() {
  contextOpen.value = false;
}
function runContextAction(action: string) {
  const item = contextItem.value;
  contextOpen.value = false;
  if (item) emit('action', item, action);
}
const totalPlayTimeText = computed(() => formatPlayTime(
  totalPlayTimeSeconds(props.instances),
  { withoutDays: preferences.showPlaytimeWithoutDays, zeroText: '0 分钟' },
));

function instanceInfo(item: any) {
  const version = item.runtime?.minecraftVersion || item.runtime?.minecraft || item.minecraftVersion || 'Minecraft';
  const loader = item.loaderType && item.loaderType !== 'vanilla'
    ? `${String(item.loaderType).toUpperCase()}${item.loaderVersion ? ` ${item.loaderVersion}` : ''}`
    : 'Vanilla';
  const parts = [version, loader];
  if (item.group) parts.push(String(item.group));
  if (preferences.showInstancePlaytime) {
    const seconds = instancePlayTimeSeconds(item);
    if (seconds > 0) parts.push(`游玩 ${formatPlayTime(seconds, { withoutDays: preferences.showPlaytimeWithoutDays })}`);
  }
  return parts.join(' · ');
}
</script>

<style scoped>
.pcl-instance-select {
  display: flex;
  flex-direction: column;
  width: 100%;
  height: 100%;
  min-height: 0;
  overflow: hidden;
  background: var(--pcl-page-bg);
  color: var(--pcl-text);
}

.pcl-instance-select__head {
  display: flex;
  align-items: center;
  gap: 12px;
  flex: 0 0 48px;
  height: 48px;
  padding: 0 25px;
  border-bottom: 1px solid var(--pcl-border);
}

.pcl-instance-select__head h1 {
  margin: 0;
  color: var(--pcl-text);
  font-size: calc(15px * var(--pcl-font-scale, 1));
  font-weight: 700;
  line-height: 1.2;
}

.pcl-instance-select__head p {
  margin: 2px 0 0;
  color: var(--pcl-muted);
  font-size: calc(11px * var(--pcl-font-scale, 1));
}

.pcl-instance-select__body {
  display: grid;
  grid-template-columns: 250px minmax(0, 1fr);
  flex: 1;
  min-height: 0;
}

.pcl-instance-select__folders {
  min-height: 0;
  padding: 12px 0;
  overflow-y: auto;
  background: var(--pcl-nav-bg);
  box-shadow: 4px 0 4px rgba(0, 0, 0, .05);
}

.pcl-instance-select__label {
  padding: 4px 13px 8px;
  color: var(--pcl-text);
  font-size: calc(12px * var(--pcl-font-scale, 1));
  opacity: .6;
}

.pcl-folder {
  position: relative;
  display: flex;
  align-items: center;
  gap: 8px;
  width: 100%;
  height: 36px;
  padding: 0 13px;
  border: 0;
  background: transparent;
  color: var(--pcl-text);
  font: 400 calc(13px * var(--pcl-font-scale, 1))/1 var(--pcl-font);
  text-align: left;
  cursor: pointer;
  transition: background .12s ease, color .12s ease;
}

.pcl-folder:hover {
  background: var(--pcl-hover);
  color: var(--pcl-c2);
}

.pcl-folder.active {
  color: var(--pcl-c3);
}

.pcl-folder.active::before {
  content: "";
  position: absolute;
  left: 0;
  top: 8px;
  width: 5px;
  height: 20px;
  border-radius: 2px;
  background: var(--pcl-c3);
}

.pcl-folder small {
  margin-left: auto;
  color: var(--pcl-muted);
  font-size: calc(11px * var(--pcl-font-scale, 1));
}

.pcl-folder-actions {
  display: flex;
  flex-direction: column;
  gap: 2px;
  margin: 18px 10px 0;
  padding-top: 10px;
  border-top: 1px solid var(--pcl-border);
}

.pcl-folder-actions button {
  display: flex;
  align-items: center;
  gap: 7px;
  height: 32px;
  padding: 0 9px;
  border: 0;
  border-radius: 3px;
  background: transparent;
  color: var(--pcl-muted);
  font: 400 calc(12px * var(--pcl-font-scale, 1))/1 var(--pcl-font);
  text-align: left;
  cursor: pointer;
}

.pcl-folder-actions button:hover {
  background: var(--pcl-hover);
  color: var(--pcl-c2);
}

.pcl-instance-select__main {
  min-width: 0;
  padding: 25px;
  overflow-y: auto;
}

.pcl-instance-select__search {
  max-width: 520px;
  margin-bottom: 15px;
}

.pcl-batch-actions { display: flex; flex-wrap: wrap; gap: 8px; margin-bottom: 12px; }
.pcl-instance-select__list {
  display: flex;
  flex-direction: column;
  gap: 15px;
}

.pcl-instance-group-title {
  display: inline-flex;
  align-items: baseline;
  gap: 5px;
}

.pcl-instance-group-title small,
.pcl-instance-group-hint {
  color: var(--pcl-muted);
  font-size: calc(11px * var(--pcl-font-scale, 1));
  font-weight: 400;
}

.pcl-instance-card__items {
  display: flex;
  flex-direction: column;
}

.pcl-instance-row-wrap {
  display: flex;
  align-items: center;
}

.pcl-instance-row-wrap :deep(.pcl-list-item) {
  flex: 1;
}

.pcl-instance-select__icon {
  width: 30px;
  height: 30px;
  border-radius: 6px;
  object-fit: contain;
  image-rendering: pixelated;
  image-rendering: crisp-edges;
}
.pcl-instance-select__icon-wrap { position: relative; display: inline-flex; width: 30px; height: 30px; flex: 0 0 30px; }
.pcl-instance-select__icon-wrap :deep(.instance-format-badge) { right: 0; bottom: 0; transform: scale(.72); transform-origin: bottom right; }

.pcl-instance-running {
  color: #34d399;
}

.pcl-instance-select__empty {
  display: flex;
  flex-direction: column;
  align-items: center;
  justify-content: center;
  gap: 7px;
  min-height: 280px;
  color: var(--pcl-muted);
  text-align: center;
}

.pcl-instance-select__empty strong {
  color: var(--pcl-text);
  font-size: calc(14px * var(--pcl-font-scale, 1));
  font-weight: 400;
}

.pcl-instance-select__empty span {
  font-size: calc(12px * var(--pcl-font-scale, 1));
}

.pcl-instance-danger {
  color: #ff6b6b !important;
}

.pcl-select-menu-backdrop {
  position: fixed;
  inset: 0;
  z-index: 90;
}

.pcl-select-menu {
  position: fixed;
  z-index: 95;
  min-width: 204px;
  padding: 6px;
  border-radius: 6px;
  background: var(--pcl-menu-bg, #282828);
  border: 1px solid var(--pcl-border);
  box-shadow: 0 10px 28px rgba(0, 0, 0, 0.36);
  display: flex;
  flex-direction: column;
  gap: 2px;
}

.pcl-select-menu__head {
  padding: 6px 10px;
  font-size: 12px;
  font-weight: 600;
  color: var(--pcl-muted);
  border-bottom: 1px solid var(--pcl-border);
  margin-bottom: 3px;
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}

.pcl-select-menu button {
  display: flex;
  align-items: center;
  gap: 10px;
  width: 100%;
  padding: 7px 10px;
  border: 0;
  border-radius: 4px;
  background: transparent;
  color: var(--pcl-text);
  font-size: 13px;
  text-align: left;
  cursor: pointer;
}

.pcl-select-menu button:hover {
  background: var(--pcl-hover);
}

.pcl-select-menu button.danger {
  color: var(--pcl-danger, #ff6b6b);
}

.pcl-select-menu__sep {
  height: 1px;
  margin: 4px 6px;
  background: var(--pcl-border);
}

.pcl-context-menu :deep(.q-item) {
  min-height: 30px;
  color: var(--pcl-text);
}
</style>
