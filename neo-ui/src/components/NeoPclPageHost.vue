<template>
  <div class="pcl-route-shell" :class="[routeAnimation, { 'sections-open': androidSections }]" @click="closeSection">
    <button v-if="androidSections" type="button" class="android-scrim" :aria-label="t('common.cancel')" @click="androidSections = false" />
    <Hmcl3HomePage v-if="isHmcl3Shell" v-show="page === 'instances'" v-bind="launchProps" @navigate="emit('navigate', $event)" @select="emit('select', $event)" @quick-launch="(instance, switchSelected) => emit('quick-launch', instance, switchSelected)" @connect-server="emit('connect-server', $event)" @launch-instance="emit('launch-instance', $event)" @edit-instance="emit('edit-instance', $event)" @open-instance-folder="emit('open-instance-folder', $event)" @instance-action="(instance, action) => emit('instance-action', instance, action)" @launch="emit('launch')" @cancel="emit('cancel')" @download="emit('download')" @account-change="emit('account-change', $event)" @account-page="emit('account-page')" @open-folder="emit('open-folder')" @settings="emit('settings')" @refresh="emit('refresh')" @tasks="emit('tasks')" @clear-log="emit('clear-log')" @select-console-instance="emit('select-console-instance', $event)" />
    <PclInstanceSelectView v-if="isHmcl3Shell && page === 'hmcl3-instances'" :instances="instances" :icons="icons" :selected="selected" @back="emit('navigate', 'instances')" @select="(item) => { emit('select', item); emit('navigate', 'instances'); }" @download="emit('download')" @action="(instance, action) => emit('instance-action', instance, action)" />
    <PclLaunchPage v-if="!isHmcl3Shell" v-show="page === 'instances'" v-bind="launchProps" @select="emit('select', $event)" @quick-launch="(instance, switchSelected) => emit('quick-launch', instance, switchSelected)" @connect-server="emit('connect-server', $event)" @launch-instance="emit('launch-instance', $event)" @edit-instance="emit('edit-instance', $event)" @open-instance-folder="emit('open-instance-folder', $event)" @instance-action="(instance, action) => emit('instance-action', instance, action)" @launch="emit('launch')" @cancel="emit('cancel')" @download="emit('download')" @account-change="emit('account-change', $event)" @account-page="emit('account-page')" @open-folder="emit('open-folder')" @settings="emit('settings')" @refresh="emit('refresh')" @tasks="emit('tasks')" @clear-log="emit('clear-log')" @select-console-instance="emit('select-console-instance', $event)" />
    <PclDownloadPage v-show="page === 'pcl-download'" :active="page === 'pcl-download'" :selected="selected" :busy="busy" :execute="execute" :instances="instances" :initial-component-uid="downloadComponentUid" :active-download-count="activeDownloadCount" @open-import="emit('navigate', 'pcl-download')" @open-download-manager="emit('open-download-manager')" @refresh="emit('refresh')" @launch="emit('download-launch')" @installed="emit('installed', $event)" @install-start="emit('install-start', $event)" @install-progress="emit('install-progress', $event)" @install-done="emit('install-done', $event)" />
    <PclToolsPage v-if="visited.has('pcl-tools') || visited.has('hmcl3-multiplayer')" v-show="page === 'pcl-tools' || page === 'hmcl3-multiplayer'" :active="page === 'pcl-tools' || page === 'hmcl3-multiplayer'" :initial-section="page === 'hmcl3-multiplayer' ? 'multiplayer' : undefined" :instances="instances" :selected="selected" :busy="busy" :execute="execute" @refresh="emit('refresh')" @open-instance="emit('open-instance', $event)" />
    <PclSetupPage v-if="visited.has('pcl-settings')" v-show="page === 'pcl-settings'" :active="page === 'pcl-settings'" :settings="settings" :busy="busy" :scope="scope" :execute="execute" :accounts="accounts" @changed="emit('changed')" />
    <PclAccountPage v-if="visited.has('accounts')" v-show="page === 'accounts'" :accounts="accounts" :busy="busy" :execute="execute" @changed="emit('changed')" @cancel-login="emit('cancel-login')" />
    <PclInstancePage v-if="visited.has('manage') && selected" :key="selected.id" v-show="page === 'manage'" :instance="selected" :details="details" :icon="icon" :components="components" :settings="settings" :component-error="componentError" :notes="notes" :busy="busy" :execute="execute" :console-lines="consoleLines" :console-state="consoleState" :log-files="logFiles" :file-log="fileLog" @launch="emit('manage-launch')" @open-folder="emit('manage-open-folder')" @settings="emit('manage-settings')" @delete="emit('delete')" @change-icon="emit('change-icon', $event)" @save-notes="emit('save-notes', $event)" @refresh="emit('refresh')" @connect-console="emit('connect-console')" @clear-console="emit('clear-console')" @read-log="emit('read-log', $event)" @component-enabled="(component, enabled) => emit('component-enabled', component, enabled)" @component-version="(component, version) => emit('component-version', component, version)" @browse="emit('browse', $event)" @export="emit('export', $event)" @save-setting="(key, value) => emit('save-setting', key, value)" @install-start="emit('install-start', $event)" @install-progress="emit('install-progress', $event)" @install-done="emit('install-done', $event)" @action="emit('action', $event)" />
    <div v-if="page === 'manage' && !selected" class="pcl-instance-empty">
      <p>{{ t('xmcl.system.noInstance') }}</p>
      <PclButton icon="layout-dashboard" @click="emit('download-launch')">{{ t('xmcl.system.home') }}</PclButton>
    </div>
  </div>
</template>

<script setup lang="ts">
import { defineAsyncComponent, computed, toRefs, inject, ref } from 'vue';
import { useVisitedPages } from '../common/runtime/visited-pages';
import { useI18n } from 'vue-i18n';
import PclButton from '../themes/pcl/components/PclButton.vue';
const { t } = useI18n();
const androidSections = inject('androidSections', ref(false));
function closeSection(event: MouseEvent) {
  if (androidSections.value && (event.target as Element)?.closest('.pcl-page-nav__item, .pcl-instance-actions button')) androidSections.value = false;
}
import PclDownloadPage from '../themes/pcl/pages/download/PclDownloadPage.vue';
const PclToolsPage = defineAsyncComponent(() => import('../themes/pcl/pages/tools/PclToolsPage.vue'));
const PclSetupPage = defineAsyncComponent(() => import('../themes/pcl/pages/settings/PclSetupPage.vue'));
const PclAccountPage = defineAsyncComponent(() => import('../themes/pcl/pages/accounts/PclAccountPage.vue'));
const PclInstancePage = defineAsyncComponent(() => import('../themes/pcl/pages/instance/PclInstancePage.vue'));
import PclLaunchPage from '../themes/pcl/pages/launch/PclLaunchPage.vue';
const PclInstanceSelectView = defineAsyncComponent(() => import('../themes/pcl/pages/launch/PclInstanceSelectView.vue'));
const Hmcl3HomePage = defineAsyncComponent(() => import('../themes/hmcl3/pages/Hmcl3HomePage.vue'));

/**
 * Keep the host's public surface explicit.  `Record<string, any>` used to
 * work with the type checker, but Vue's SFC compiler cannot turn that
 * unresolved mapped type into runtime props during the production build.
 * The host deliberately forwards a broad set of catalog values, so each
 * value remains loosely typed while the prop names stay statically visible.
 */
interface PclPageHostProps {
  isHmcl3Shell?: boolean;
  page?: any;
  routeAnimation?: any;
  instances?: any;
  icons?: any;
  selected?: any;
  busy?: any;
  notice?: any;
  error?: any;
  accounts?: any;
  accountId?: any;
  launchState?: any;
  launchProgress?: any;
  launchStage?: any;
  launchLoginMethod?: any;
  launchSpeed?: any;
  launchDetails?: any;
  launchChildren?: any;
  launchError?: any;
  logLines?: any;
  consoleMonitorId?: any;
  consoleMonitorOptions?: any;
  execute?: any;
  settings?: any;
  scope?: any;
  details?: any;
  icon?: any;
  components?: any;
  componentError?: any;
  notes?: any;
  consoleLines?: any;
  consoleState?: any;
  logFiles?: any;
  fileLog?: any;
  downloadComponentUid?: any;
  activeDownloadCount?: number;
}

const props = defineProps<PclPageHostProps>();
const visited = useVisitedPages(() => props.page);
const emit = defineEmits([
  'navigate', 'select', 'quick-launch', 'connect-server', 'launch-instance', 'edit-instance', 'open-instance-folder', 'instance-action', 'launch', 'cancel', 'download', 'account-change', 'account-page', 'open-folder', 'settings', 'refresh', 'tasks', 'open-download-manager', 'clear-log', 'select-console-instance', 'download-launch', 'installed', 'install-start', 'install-progress', 'install-done', 'open-instance', 'changed', 'cancel-login', 'manage-launch', 'manage-open-folder', 'manage-settings', 'delete', 'change-icon', 'save-notes', 'connect-console', 'clear-console', 'read-log', 'component-enabled', 'component-version', 'browse', 'export', 'save-setting', 'action',
]);
const { page, routeAnimation, selected, busy, execute, instances, accounts, downloadComponentUid, settings, scope, details, icon, components, componentError, notes, consoleLines, consoleState, logFiles, fileLog } = toRefs(props);
const launchProps = computed(() => ({
  instances: props.instances, icons: props.icons, selected: props.selected, icon: props.selected ? props.icons?.[props.selected.id] : undefined,
  busy: props.busy, notice: props.notice, error: props.error, accounts: props.accounts, accountId: props.accountId,
  launchState: props.launchState, launchProgress: props.launchProgress, launchStage: props.launchStage, launchLoginMethod: props.launchLoginMethod,
  launchSpeed: props.launchSpeed, launchDetails: props.launchDetails, launchChildren: props.launchChildren, launchError: props.launchError,
  logLines: props.logLines, consoleMonitorId: props.consoleMonitorId, consoleMonitorOptions: props.consoleMonitorOptions, execute: props.execute,
}));
</script>

<style scoped>
.pcl-instance-empty { display: grid; justify-items: center; align-content: center; gap: 16px; min-height: 300px; }
</style>
