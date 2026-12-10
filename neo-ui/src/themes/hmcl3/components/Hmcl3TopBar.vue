<!-- SPDX-License-Identifier: MPL-2.0 -->
<template>
  <header class="hmcl3-topbar" role="toolbar" :aria-label="t('xmcl.system.toolbar')">
    <button
      v-if="page !== 'instances'"
      type="button"
      class="hmcl3-topbar__nav-btn"
      :aria-label="t('xmcl.system.backToLaunch')"
      :title="t('xmcl.system.backToLaunch')"
      @click="emit('navigate', 'instances')"
    >
      <span class="material-icons">arrow_back</span>
    </button>
    <button
      v-if="page !== 'instances'"
      type="button"
      class="hmcl3-topbar__nav-btn"
      :aria-label="t('xmcl.system.home')"
      :title="t('xmcl.system.home')"
      @click="emit('navigate', 'instances')"
    >
      <span class="material-icons">home</span>
    </button>

    <div class="hmcl3-topbar__drag" data-tauri-drag-region @mousedown="startDragging">
      <img
        v-if="page === 'instances' && neoUiPreferences.pclTitleIcon"
        class="hmcl3-topbar__logo"
        :src="lunaLogo"
        alt=""
        aria-hidden="true"
      />
      <span class="hmcl3-topbar__title">{{ barTitle }}</span>
      <span v-if="page === 'instances' && launcherVersion && neoUiPreferences.pclTitleVersion" class="hmcl3-topbar__subtitle">
        {{ launcherVersion }}
      </span>
    </div>

    <div class="hmcl3-topbar__spacer" data-tauri-drag-region @mousedown="startDragging" />

    <button
      type="button"
      class="hmcl3-topbar__action"
      :aria-label="t('xmcl.system.webManager')"
      :title="t('xmcl.system.webManagerTitle')"
      @click="openWebUiManager"
    >
      <span class="material-icons">web</span>
    </button>
    <button
      type="button"
      class="hmcl3-topbar__action"
      aria-label="NeoUI Runtime Debugger"
      title="NeoUI Runtime Debugger"
      @click="openRuntimeDebug"
    >
      <span class="material-icons">bug_report</span>
    </button>
    <button
      type="button"
      class="hmcl3-topbar__action"
      :aria-label="t('xmcl.system.search')"
      :title="t('xmcl.system.search')"
      @click="emit('search')"
    >
      <span class="material-icons">search</span>
    </button>
    <button
      type="button"
      class="hmcl3-topbar__action"
      :aria-label="t('xmcl.system.tasks')"
      :title="t('xmcl.system.tasks')"
      @click="emit('tasks')"
    >
      <span class="material-icons">assignment</span>
      <i v-if="busy" class="hmcl3-topbar__badge-dot" />
    </button>
    <span class="hmcl3-topbar__status" :title="connected ? t('xmcl.system.connected') : t('xmcl.system.disconnected')">
      <span class="hmcl3-topbar__status-dot" :class="{ connected }" />
    </span>
    <button
      type="button"
      class="hmcl3-topbar__action"
      :disabled="busy"
      :aria-label="t('common.refresh')"
      :title="t('common.refresh')"
      @click="emit('refresh')"
    >
      <span class="material-icons">refresh</span>
    </button>

    <span class="hmcl3-topbar__divider" aria-hidden="true" />

    <button type="button" class="hmcl3-topbar__win" :aria-label="t('xmcl.system.minimize')" @click="minimize">
      <span class="material-icons">remove</span>
    </button>
    <button type="button" class="hmcl3-topbar__win" :aria-label="t('xmcl.system.maximize')" @click="toggleMaximize">
      <span class="material-icons">crop_square</span>
    </button>
    <button type="button" class="hmcl3-topbar__win is-close" :aria-label="t('xmcl.system.close')" @click="closeWindow">
      <span class="material-icons">close</span>
    </button>
  </header>
</template>

<script setup lang="ts">
import { computed, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import { invoke, isTauri } from '@tauri-apps/api/core';
import { getCurrentWindow } from '@tauri-apps/api/window';
import { launcher } from '../../../boot/launcher-api';
import { neoUiPreferences } from '../../../neo-ui-preferences';
import lunaLogo from '../../../assets/luna-launcher.png';
import { showPclToast } from '../../pcl/composables/usePclToast';

const props = defineProps<{
  connected: boolean;
  busy: boolean;
  page?: string;
  instanceName?: string;
}>();

const emit = defineEmits<{
  refresh: [];
  tasks: [];
  search: [];
  navigate: [string];
}>();

const { t } = useI18n();
const launcherVersion = ref('');
const page = computed(() => props.page || 'instances');

const barTitle = computed(() => {
  if (page.value === 'hmcl3-instances') {
    return t('app.instances');
  }
  if (page.value === 'hmcl3-multiplayer') {
    return '多人联机';
  }
  if (page.value === 'manage') {
    return props.instanceName
      ? `${t('xmcl.system.instanceManagement')} - ${props.instanceName}`
      : t('xmcl.system.instanceManagement');
  }
  if (page.value === 'pcl-download' || page.value === 'store' || page.value === 'create') {
    return t('xmcl.system.download');
  }
  if (page.value === 'pcl-settings' || page.value === 'settings') {
    return t('xmcl.system.settings');
  }
  if (page.value === 'accounts') {
    return t('nav.accounts');
  }
  if (page.value === 'pcl-tools') {
    return t('xmcl.system.tools');
  }
  return neoUiPreferences.pclTitleText || 'LunaLauncher';
});

watch(
  () => props.connected,
  async (connected) => {
    if (!connected || launcherVersion.value) return;
    try {
      const { data } = await launcher.execute<{ applicationVersion?: string; version?: string }>('runtime.info');
      launcherVersion.value = data?.applicationVersion || data?.version || '';
    } catch {
      /* Ignore if runtime version is unavailable. */
    }
  },
  { immediate: true },
);

async function openWebUiManager() {
  try {
    await launcher.openWebUiManager();
  } catch (e: any) {
    showPclToast({ type: 'error', message: e?.message || String(e), timeout: 4000 });
  }
}

async function openRuntimeDebug() {
  if (!isTauri()) return;
  try {
    await invoke('open_runtime_debug');
  } catch (e: any) {
    showPclToast({ type: 'error', message: e?.message || String(e), timeout: 4000 });
  }
}

function startDragging(event: MouseEvent) {
  if (event.button !== 0 || !isTauri()) return;
  void getCurrentWindow().startDragging().catch(() => {});
}

function minimize() {
  if (isTauri()) void getCurrentWindow().minimize().catch(() => {});
}

async function toggleMaximize() {
  if (!isTauri()) return;
  try {
    const window = getCurrentWindow();
    if (await window.isMaximized()) await window.unmaximize();
    else await window.maximize();
  } catch (error) {
    showPclToast({ type: 'error', message: String(error), timeout: 4000 });
  }
}

function closeWindow() {
  if (isTauri()) void getCurrentWindow().close().catch(() => {});
}
</script>
