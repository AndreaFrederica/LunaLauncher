<template>
<div class="pcl-launch-right">
          <PclCard v-if="hintVisible" :title="t('pcl.launchPage.neoHint')" :style="{ order: homeCardOrder('hint') }">
            <template #actions>
              <PclIconButton icon="x" :label="t('pcl.common.closeHint')" :size="24" @click="hintDialog = true" />
            </template>
            <p class="pcl-launch-card-copy">{{ t('launch.thanks') }}</p>
            <p class="pcl-launch-card-copy pcl-muted">{{ t('launch.feedback') }}</p>
          </PclCard>

          <PclCard v-for="card in homeCards" :key="card.id" :title="card.title" class="pcl-home-card" :style="{ order: homeCardOrder(`custom:${card.id}`) }">
            <p class="pcl-home-card__content">{{ card.content }}</p>
          </PclCard>

          <PclCard class="pcl-launch-log-card" :title="t('launch.log')" :style="{ order: homeCardOrder('log') }">
            <template #actions>
              <label v-if="consoleMonitorOptions?.length" class="pcl-launch-log__monitor">
                <span>{{ t('launch.monitorInstance') }}</span>
                <select :aria-label="t('launch.monitorInstance')" :title="t('launch.monitorInstance')" :value="consoleMonitorId || ''" @change="emit('select-console-instance', ($event.target as HTMLSelectElement).value)">
                  <option v-for="item in consoleMonitorOptions" :key="item.id" :value="item.id">{{ item.name }}{{ item.running ? ` · ${t('launch.runningStatus')}` : '' }}</option>
                </select>
              </label>
              <DiagnosticExportButton v-if="props.execute" :instance="consoleMonitorId || selected?.id || ''" :console="logLines.join('\n')" :execute="props.execute" pcl />
              <PclCheckbox v-model="preferences.pclLaunchLogAutoScroll" :label="t('launch.autoScroll')" />
              <span v-if="props.execute" class="pcl-log-folder-menu">
                <PclIconButton icon="folder-open" :label="t('interactionSettings.openLogFolder')" :size="24"
                  aria-haspopup="menu" :aria-expanded="logFolderMenuOpen" @click="logFolderMenuOpen = !logFolderMenuOpen" />
                <q-menu v-model="logFolderMenuOpen" no-parent-event anchor="bottom end" self="top end" :offset="[0, 4]">
                  <q-list dense>
                    <q-item v-for="folder in logFolders" :key="folder" clickable v-close-popup
                      :disable="folder !== 'launcher' && !logInstanceId" @click="openLogFolder(folder)">
                      <q-item-section>{{ t(`interactionSettings.logFolders.${folder}`) }}</q-item-section>
                    </q-item>
                  </q-list>
                </q-menu>
              </span>
              <PclIconButton icon="copy" :label="t('common.copyLog')" :size="24" :disabled="!logLines.length" @click="copyLog" />
              <PclIconButton icon="trash-2" :label="t('common.clearLog')" :size="24" :disabled="!logLines.length" @click="emit('clear-log')" />
              <PclIconButton icon="refresh-cw" :label="t('common.refresh')" :size="24" :disabled="busy" @click="emit('refresh')" />
            </template>
            <div ref="logElement" class="pcl-launch-log" aria-live="polite">
              <div v-if="logLines.length" v-for="(line, index) in logLines" :key="index">{{ line }}</div>
              <span v-else>{{ notice || (selected ? t('launch.selected', { name: selected.name }) : t('launch.notSelected')) }}</span>
            </div>
          </PclCard>

          <PclCard v-if="preferences.pclHomeShowInstances" :title="t('pcl.launchPage.allInstances')" class="pcl-home-instances" :style="[homeInstanceStyle, { order: homeCardOrder('instances') }]">
            <template #actions>
              <span v-if="preferences.showTotalPlaytime" class="pcl-home-playtime">总计 {{ totalPlayTimeText }}</span>
              <PclIconButton icon="folder-open" :label="t('app.batchGroup')" :size="24" @click="openGroupSelection" />
              <PclIconButton icon="grid-2x2" :label="t('pcl.launchPage.grid')" :size="24" :class="{ active: preferences.pclHomeInstanceLayout === 'grid' }" @click="setInstanceLayout('grid')" />
              <PclIconButton icon="list" :label="t('pcl.launchPage.list')" :size="24" :class="{ active: preferences.pclHomeInstanceLayout === 'list' }" @click="setInstanceLayout('list')" />
              <PclIconButton icon="refresh-cw" :label="t('common.refresh')" :size="24" :disabled="busy" @click="emit('refresh')" />
            </template>
            <div v-if="instances.length" ref="viewport" class="pcl-home-instance-groups" :style="{ maxHeight: homeInstanceMaxHeight }"
              @scroll="updateScroll" @keydown.tab="keyboardMode = true" @focusout="leaveList">
              <div v-for="group in homeInstanceGroups" :key="group.id" class="pcl-home-instance-group">
                <button
                  v-if="preferences.pclHomeInstanceGrouping === 'grouped'"
                  class="pcl-home-instance-group__head"
                  type="button"
                  :aria-expanded="!isHomeInstanceGroupCollapsed(group.id)"
                  @dragover.prevent
                  @drop.prevent="dropOnGroup(group.id)"
                  @click="toggleHomeInstanceGroup(group.id)"
                >
                  <PclIcon :name="isHomeInstanceGroupCollapsed(group.id) ? 'chevron-right' : 'chevron-down'" :size="13" />
                  <strong>{{ group.label }}</strong>
                  <small>{{ group.items.length }}</small>
                </button>
                <div
                  v-if="!isHomeInstanceGroupCollapsed(group.id)"
                  class="pcl-home-instance-list"
                  :class="['is-' + preferences.pclHomeInstanceLayout, { 'windowed': windowed }]"
                  :style="[preferences.pclHomeInstanceLayout === 'grid' ? homeInstanceGridStyle : undefined, range?.padding]"
                >
                  <button
                    v-for="item in range?.items ?? group.items"
                    :key="item.id"
                    type="button"
                    class="pcl-home-instance"
                    :class="{ active: item.id === selected?.id, 'is-drag-over': dragOverId === item.id, 'text-below': homeInstanceUsesBelow }"
                    :draggable="true"
                    :title="t('pcl.launchPage.doubleLaunchNamed', { name: item.name })"
                    @click="clickInstance(item)"
                    @dblclick="quickLaunch(item)"
                    @contextmenu.prevent.stop="openContextMenu(item, $event)"
                    @dragstart="startDrag(item, $event)"
                    @dragend="endDrag"
                    @dragover.prevent="dragOverId = item.id"
                    @dragleave="dragOverId = ''"
                    @drop.prevent="dropOnInstance(item, $event)"
                  >
                    <span class="pcl-home-instance__icon-wrap"><img v-if="icons[item.id]" :src="icons[item.id]" alt="" /><span v-else class="pcl-home-instance__fallback"><PclIcon name="box" :size="20" /></span><InstanceFormatBadge :instance="item" /></span>
                    <span class="pcl-home-instance__copy">
                      <strong>{{ item.name }}</strong>
                      <small v-if="preferences.pclHomeInstanceShowSubtitle">{{ instanceSubtitle(item) }}</small>
                    </span>
                    <span v-if="item.running" class="pcl-home-instance__running">{{ t('launch.runningStatus') }}</span>
                    <span v-else class="pcl-home-instance__hint">{{ preferences.pclHomeInstanceSort === 'manual' ? t('launch.dragLaunch') : t('launch.doubleLaunch') }}</span>
                  </button>
                </div>
              </div>
            </div>
            <div v-else class="pcl-empty pcl-empty--compact">{{ t('launch.noInstancesYet') }}</div>
          </PclCard>

          <PclCard v-if="preferences.pclHomeShowServers" :title="t('pcl.sidebar.currentServers')" class="pcl-home-servers" :style="{ order: homeCardOrder('servers') }">
            <template #actions>
              <PclIconButton icon="refresh-cw" :label="t('server.refresh')" :size="24" :disabled="busy || serversLoading" @click="loadServers" />
            </template>
            <div class="pcl-home-servers__viewport">
              <div v-if="!selected" class="pcl-empty pcl-empty--compact">{{ t('launch.selectInstance') }}</div>
              <div v-else-if="serversLoading" class="pcl-home-server-loading"><PclLoading inline :text="t('launch.loadingServers')" /></div>
              <div v-else-if="serversError" class="pcl-home-server-error">{{ serversError }}</div>
              <div v-else-if="servers.length" class="pcl-home-server-list">
                <button v-for="server in servers" :key="server.ip" type="button" class="pcl-home-server" @click="connectServer(server)">
                  <img v-if="server.icon" :src="server.icon" class="mc-server-icon" alt="" />
                  <PclIcon v-else name="server" :size="18" />
                  <span class="pcl-home-server__copy">
                    <span class="mc-server-head">
                      <strong>{{ server.name || server.ip }}</strong>
                      <span class="mc-server-meta">
                        <span v-if="server.playersOnline !== null" class="mc-server-players">{{ server.playersOnline }}/{{ server.playersMax ?? '?' }}</span>
                        <span v-if="server.status === 'pinging'" class="mc-ping is-pinging">…</span>
                        <span v-else-if="server.status === 'online' && server.latencyMs !== null" class="mc-ping" :class="`is-${pingLatencyClass(server.latencyMs)}`">{{ server.latencyMs }}ms</span>
                        <span v-else-if="server.status === 'offline'" class="mc-ping is-offline">离线</span>
                      </span>
                    </span>
                    <span v-if="server.motdSegments?.length" class="mc-motd">
                      <span v-for="(seg, idx) in server.motdSegments" :key="idx" :style="motdSegmentStyle(seg)">{{ seg.text }}</span>
                    </span>
                    <small v-else>{{ server.ip }}</small>
                  </span>
                  <PclIcon name="play" :size="14" class="pcl-home-server__play" />
                </button>
              </div>
              <div v-else class="pcl-empty pcl-empty--compact">{{ t('launch.noServers') }}</div>
            </div>
            <p class="pcl-home-servers__hint">{{ t('launch.serverHint') }}</p>
          </PclCard>
        </div>
</template>
<script setup lang="ts">
import { computed, inject, ref, watch } from 'vue';
import { formatPlayTime, totalPlayTimeSeconds } from '../../../../common/playtime';
import { formatError } from '../../../../common/formatError';
import { PclLaunchContextKey } from './PclLaunchContext';
import PclAccountAvatar from '../../components/PclAccountAvatar.vue';
import PclButton from '../../components/PclButton.vue';
import PclCard from '../../components/PclCard.vue';
import PclCheckbox from '../../components/PclCheckbox.vue';
import PclExtraButton from '../../components/PclExtraButton.vue';
import PclHint from '../../components/PclHint.vue';
import PclIcon from '../../components/PclIcon.vue';
import InstanceFormatBadge from '../../../../components/InstanceFormatBadge.vue';
import DiagnosticExportButton from '../../../../components/DiagnosticExportButton.vue';
import PclIconButton from '../../components/PclIconButton.vue';
import PclInput from '../../components/PclInput.vue';
import PclListItem from '../../components/PclListItem.vue';
import PclLoading from '../../components/PclLoading.vue';
import { motdSegmentStyle, pingLatencyClass } from '../../../../common/minecraft-motd';
const context = inject(PclLaunchContextKey);
if (!context) throw new Error('PclLaunchContext is missing');
const { openGroupSelection, props, emit, selected, busy, notice, error, instances, icons, selectionOpen, accountMenu, accounts, accountId, launchState, activeAccount, launchDialogOpen, hasAccount, loginMethodLabel, launchButtonLabel, launchButtonDisabled, progressPercent, progressLabel, launchTitle, launchStage, launchLoginMethod, launchSpeed, launchDetails, launchChildren, launchError, launchHint, homeCards, preferences, homeInstanceUsesBelow, homeInstanceStyle, homeInstanceGridStyle, homeInstanceMaxHeight, orderedInstances, homeInstanceGroups, isHomeInstanceGroupCollapsed, toggleHomeInstanceGroup, draggingInstance, dragOverId, contextMenu, servers, serversLoading, serversError, instanceClickTimer, logElement, logLines, hintVisible, hintDialog, hintCode, accountKey, accountTypeLabel, chooseAccount, openAccountPage, selectInstance, onLaunch, confirmHint, formatRate, instanceSubtitle, homeCardOrder, startDrag, endDrag, moveInstanceToGroup, dropOnGroup, dropOnInstance, openContextMenu, closeContextMenu, contextActions, runContextMenu, loadServers, clickInstance, setInstanceLayout, quickLaunch, connectServer, scrollToLog, refreshHome, copyLog, loadHintVisibility, nextTick, showPclToast, pclMusic, togglePclMusic, t, consoleMonitorId, consoleMonitorOptions } = context;
// Only virtualize a single uniform grid. Group headers and running badges can
// change row heights. Keep all targets mounted during keyboard traversal/drag.
const viewport = ref<HTMLElement>();
const keyboardMode = ref(false);
const scrollTop = ref(0);
const metrics = ref({ columns: 4, pitch: 50, height: 220, header: 0 });
const windowed = computed(() => homeInstanceGroups.value.length === 1 && instances.value.length > 48 &&
  !isHomeInstanceGroupCollapsed(homeInstanceGroups.value[0].id) && !instances.value.some((item: any) => item.running));
function updateScroll() { scrollTop.value = viewport.value?.scrollTop ?? 0; }
function leaveList(event: FocusEvent) {
  if (!viewport.value?.contains(event.relatedTarget as Node | null)) keyboardMode.value = false;
}
const range = computed(() => {
  if (!windowed.value || keyboardMode.value || draggingInstance.value) return;
  const items = homeInstanceGroups.value[0].items;
  const { columns, pitch, height, header } = metrics.value;
  const rows = Math.ceil(items.length / columns);
  const count = Math.ceil(height / pitch) + 5;
  const first = Math.max(0, Math.min(rows - count, Math.floor((scrollTop.value - header) / pitch) - 2));
  const end = Math.min(rows, first + count);
  return {
    items: items.slice(first * columns, end * columns),
    padding: { paddingTop: first * pitch + 'px', paddingBottom: (rows - end) * pitch + 'px' },
  };
});
watch([viewport, windowed, homeInstanceGroups, homeInstanceGridStyle, homeInstanceStyle,
  () => preferences.pclHomeInstanceLayout, () => preferences.pclHomeInstanceShowSubtitle], (_, __, cleanup) => {
  const root = viewport.value;
  if (!root || !windowed.value) return;
  const grid = root.querySelector<HTMLElement>('.pcl-home-instance-list');
  if (!grid) return;
  const measure = () => {
    const button = grid.querySelector<HTMLElement>('.pcl-home-instance');
    if (!button || !root.clientHeight || !button.offsetHeight) return;
    const style = getComputedStyle(grid);
    const columns = style.gridTemplateColumns.split(' ').length;
    const pitch = button.getBoundingClientRect().height + parseFloat(style.rowGap);
    const height = root.clientHeight;
    const header = grid.previousElementSibling?.getBoundingClientRect().height ?? 0;
    const prev = metrics.value;
    if (columns !== prev.columns || pitch !== prev.pitch || height !== prev.height || header !== prev.header)
      metrics.value = { columns, pitch, height, header };
    updateScroll();
  };
  const observer = new ResizeObserver(measure);
  observer.observe(root);
  observer.observe(grid);
  cleanup(() => observer.disconnect());
  measure();
}, { flush: 'post' });
const totalPlayTimeText = computed(() => formatPlayTime(
  totalPlayTimeSeconds(instances.value),
  { withoutDays: preferences.showPlaytimeWithoutDays, zeroText: '0 分钟' },
));
const logFolders = ['game-logs', 'crash-reports', 'game', 'launcher'] as const;
const logFolderMenuOpen = ref(false);
const logInstanceId = computed(() => consoleMonitorId?.value || selected.value?.id);

async function openLogFolder(kind: typeof logFolders[number]) {
  if (!props.execute) return;
  try {
    if (kind !== 'launcher') {
      if (!logInstanceId.value) return;
      await props.execute('instance.open-folder', { instance: logInstanceId.value, kind });
    } else {
      const info = await props.execute('runtime.info');
      const root = info?.dataRoot || info?.root;
      if (!root) throw new Error(t('pcl.auto2.k83bd4d1767'));
      await props.execute('desktop.open-path', { path: `${root}/logs` });
    }
  } catch (exception) {
    showPclToast({ type: 'error', title: t('interactionSettings.openLogFolder'), message: formatError(exception) });
  }
}
</script>
<style scoped>
.pcl-home-instance-groups { overflow-anchor: none; }
.pcl-home-instance-list.windowed .text-below .pcl-home-instance__copy strong { height: 2.4em; }
.pcl-home-instance-list.windowed .pcl-home-instance__hint { white-space: nowrap; }
.pcl-log-folder-menu { display: inline-flex; }
.pcl-home-instance__icon-wrap { position: relative; display: inline-flex; width: 38px; height: 38px; flex: 0 0 38px; align-items: center; justify-content: center; }
.pcl-home-instance__icon-wrap > img, .pcl-home-instance__icon-wrap > .pcl-home-instance__fallback { width: 38px; height: 38px; }
.pcl-home-instance__icon-wrap > img { object-fit: contain; }
.pcl-home-instance__icon-wrap :deep(.instance-format-badge) { right: 0; bottom: 0; transform: scale(.78); transform-origin: bottom right; }
</style>
