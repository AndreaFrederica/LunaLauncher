<!-- SPDX-License-Identifier: MPL-2.0 -->
<template>
  <div class="pcl-standalone-root">
    <template v-if="assignment?.mode === 'instanceEditor'">
      <EndfieldStandaloneEditor
        v-if="isEndfieldShell"
        :key="`ef-editor:${sessionKey}:${assignment.instanceId}`"
        :instance-id="assignment.instanceId"
      />
      <PclStandaloneInstanceEditor
        v-else
        :key="`pcl-editor:${sessionKey}:${assignment.instanceId}`"
        :instance-id="assignment.instanceId"
      />
    </template>
    <template v-else-if="assignment?.mode === 'resourceDownload'">
      <EndfieldResourceDownloadWindow
        v-if="isEndfieldShell"
        :key="`ef-dl:${sessionKey}:${assignment.instanceId}:${assignment.kind}`"
        :instance-id="assignment.instanceId"
        :instance-name="assignment.instanceName"
        :kind="assignment.kind"
      />
      <PclResourceDownloadWindow
        v-else
        :key="`pcl-dl:${sessionKey}:${assignment.instanceId}:${assignment.kind}`"
        :instance-id="assignment.instanceId"
        :instance-name="assignment.instanceName"
        :kind="assignment.kind"
      />
    </template>
    <PclToastHost v-if="!isEndfieldShell" />
  </div>
</template>

<script setup lang="ts">
import { computed, defineAsyncComponent, nextTick, onMounted, onUnmounted, ref, watch } from 'vue';
import { invoke, isTauri } from '@tauri-apps/api/core';
import { getCurrentWindow } from '@tauri-apps/api/window';
import { applyNeoUiPreferences, neoUiPreferences } from '../neo-ui-preferences';
import { resolveWindowInstance } from '../boot/launcher-api';
import PclToastHost from '../themes/pcl/components/PclToastHost.vue';

interface StandaloneAssignment {
  mode: 'instanceEditor' | 'resourceDownload';
  instanceId: string;
  instanceName: string;
  kind: string;
}

const loadPclEditor = () => import('../themes/pcl/pages/settings/PclStandaloneInstanceEditor.vue');
const loadPclDownload = () => import('../themes/pcl/pages/download/PclResourceDownloadWindow.vue');
const loadEndfieldEditor = () => import('../themes/endfield/pages/EndfieldStandaloneEditor.vue');
const loadEndfieldDownload = () => import('../themes/endfield/pages/EndfieldResourceDownloadWindow.vue');

const PclStandaloneInstanceEditor = defineAsyncComponent(loadPclEditor);
const PclResourceDownloadWindow = defineAsyncComponent(loadPclDownload);
const EndfieldStandaloneEditor = defineAsyncComponent(loadEndfieldEditor);
const EndfieldResourceDownloadWindow = defineAsyncComponent(loadEndfieldDownload);

const isEndfieldShell = computed(() => neoUiPreferences.shell === 'endfield');

function initialAssignmentFromQuery(): StandaloneAssignment | null {
  const query = new URLSearchParams(window.location.search);
  const editorId = query.get('instanceEditor') || '';
  if (editorId) {
    return {
      mode: 'instanceEditor',
      instanceId: editorId,
      instanceName: query.get('name') || '',
      kind: '',
    };
  }
  const downloadInstance = query.get('resourceDownload') || '';
  if (downloadInstance) {
    return {
      mode: 'resourceDownload',
      instanceId: downloadInstance,
      instanceName: query.get('name') || '',
      kind: query.get('kind') || 'mods',
    };
  }
  return null;
}

const requested = ref<StandaloneAssignment | null>(initialAssignmentFromQuery());
const assignment = ref<StandaloneAssignment | null>(null);
watch(requested, async (request, _, cleanup) => {
  assignment.value = null;
  if (!request) return;
  let obsolete = false;
  cleanup(() => { obsolete = true; });
  const instanceId = await resolveWindowInstance(request.instanceId);
  if (!obsolete) assignment.value = { ...request, instanceId };
}, { immediate: true, flush: 'sync' });
const sessionKey = ref(0);
let unlistenAssign: (() => void) | undefined;
let unlistenReset: (() => void) | undefined;

async function revealWindow() {
  if (!isTauri()) return;
  await nextTick();
  await new Promise<void>(resolve => requestAnimationFrame(() => resolve()));
  try {
    const win = getCurrentWindow();
    await win.unminimize().catch(() => {});
    await win.show();
    await win.setFocus().catch(() => {});
  } catch {
    /* Ignore in browser preview. */
  }
}

function prewarmChunks() {
  if (isEndfieldShell.value) {
    void loadEndfieldEditor();
    void loadEndfieldDownload();
  } else {
    void loadPclEditor();
    void loadPclDownload();
  }
}

onMounted(async () => {
  applyNeoUiPreferences();
  if (!isTauri()) return;

  const win = getCurrentWindow();
  unlistenAssign = await win.listen<StandaloneAssignment>('standalone-pool:assign', event => {
    applyNeoUiPreferences();
    sessionKey.value += 1;
    requested.value = event.payload;
    void revealWindow();
  });
  unlistenReset = await win.listen('standalone-pool:reset', () => {
    sessionKey.value += 1;
    requested.value = null;
  });

  if (requested.value) {
    void revealWindow();
  } else {
    prewarmChunks();
  }

  try {
    const ticket = sessionKey.value;
    const pending = await invoke<StandaloneAssignment | null>('standalone_pool_ready');
    if (pending && ticket === sessionKey.value) {
      applyNeoUiPreferences();
      sessionKey.value += 1;
      requested.value = pending;
      void revealWindow();
    }
  } catch {
    /* Non-pooled window or browser preview. */
  }
});

onUnmounted(() => {
  unlistenAssign?.();
  unlistenReset?.();
});
</script>
