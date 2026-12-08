<!-- SPDX-License-Identifier: MPL-2.0 -->
<template><RuntimeDebugWindow v-if="ready && runtimeDebug" /><StandaloneWindowHost v-else-if="standalone" /><MelodyThemeApp v-else-if="ready && melody" /><DefaultApp v-else-if="ready" /><CrashDiagnosticsHost v-if="ready && primaryWindow" /></template>
<script setup lang="ts">
import { computed, defineAsyncComponent, onMounted, onUnmounted, ref } from 'vue';
import { isTauri } from '@tauri-apps/api/core';
import { neoUiPreferences, useNeoUiPreferencesStore } from './neo-ui-preferences';
import RuntimeDebugWindow from './common/components/RuntimeDebugWindow.vue';
import CrashDiagnosticsHost from './components/CrashDiagnosticsHost.vue';
const DefaultApp = defineAsyncComponent(() => import('./App.vue'));
const MelodyThemeApp = defineAsyncComponent(() => import('./themes/melody/pages/MelodyThemeApp.vue'));
const StandaloneWindowHost = defineAsyncComponent(() => import('./components/StandaloneWindowHost.vue'));
const hash = ref(location.hash);
const query = new URLSearchParams(location.search);
const standalone = query.has('instanceEditor') || query.has('resourceDownload') || query.has('standalonePool');
const runtimeDebug = query.has('runtimeDebug');
const ready = ref(!isTauri() || standalone);
const preferencesStore = useNeoUiPreferencesStore();
function onContextMenu(event: MouseEvent) {
  if (!neoUiPreferences.debugMode) event.preventDefault();
}
document.addEventListener('contextmenu', onContextMenu, true);
onMounted(async () => { await preferencesStore.hydrate(); ready.value = true; });
const updateHash = () => { hash.value = location.hash; };
window.addEventListener('hashchange', updateHash);
onUnmounted(() => {
  window.removeEventListener('hashchange', updateHash);
  document.removeEventListener('contextmenu', onContextMenu, true);
});
const primaryWindow = !standalone && !runtimeDebug && (!query.has('melodyWindow') || query.get('melodyWindow') === 'launcher');
const melody = computed(() => !standalone && (neoUiPreferences.shell === 'melody' || query.get('theme') === 'melody' || /^#\/melody(?:\/|$|\?)/.test(hash.value)));
</script>
