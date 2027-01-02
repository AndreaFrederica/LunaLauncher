<!-- SPDX-License-Identifier: MPL-2.0 -->
<template><RuntimeDebugWindow v-if="ready && runtimeDebug" /><StandaloneWindowHost v-else-if="standalone" /><MelodyThemeApp v-else-if="ready && melody" /><DefaultApp v-else-if="ready" /><CrashDiagnosticsHost v-if="ready && primaryWindow" /></template>
<script setup lang="ts">
import { computed, defineAsyncComponent, onMounted, onUnmounted, ref } from 'vue';
import { isTextContextMenu } from './common/text-context-menu';
import { refreshInstance, instanceLock, useLauncherSessionStore } from './common/launcher-session';
import { Notify } from 'quasar';
import { launcher } from './boot/launcher-api';
import { i18n, syncNeoTranslationIndex } from './i18n';
import { isTauri } from '@tauri-apps/api/core';
import { neoUiPreferences, useNeoUiPreferencesStore } from './neo-ui-preferences';
const RuntimeDebugWindow = defineAsyncComponent(() => import('./common/components/RuntimeDebugWindow.vue'));
import CrashDiagnosticsHost from './components/CrashDiagnosticsHost.vue';
const loadDefaultApp = () => import('./App.vue');
const DefaultApp = defineAsyncComponent(loadDefaultApp);
const MelodyThemeApp = defineAsyncComponent(() => import('./themes/melody/pages/MelodyThemeApp.vue'));
const StandaloneWindowHost = defineAsyncComponent(() => import('./components/StandaloneWindowHost.vue'));
// One entry point for all shells. Confirm the actual target by name and ID
// before taking or releasing a lock, including after a selection change.
async function showEditingLock(event: KeyboardEvent) {
  if (!isTauri() || !primaryWindow || event.repeat || !event.ctrlKey || !event.shiftKey || event.code !== 'KeyL') return;
  event.preventDefault();
  const selected = useLauncherSessionStore().selected;
  const t = i18n.global.t;
  if (!selected?.id) { Notify.create({ message: t('instanceConflict.select') }); return; }
  const id = selected.id;
  try {
    const result = await instanceLock.status(id);
    if (!result.ok || !result.data) throw new Error(result.error || 'instance.lock.status');
    const { locked, mine, owner } = result.data;
    const label = mine ? t('instanceConflict.unlock') : t('instanceConflict.lock');
    const toggle = async () => {
      const response = await (mine ? instanceLock.release(id) : instanceLock.acquire(id));
      if (!response.ok) throw new Error(response.error || label);
      Notify.create({ message: t(mine ? 'instanceConflict.unlocked' : 'instanceConflict.locked'), caption: id });
    };
    Notify.create({ group: 'instance-lock', timeout: 10000,
      message: `${selected.name} [${id}]`, caption: locked ? `${t('instanceConflict.locked')} · ${owner}` : t('instanceConflict.unlocked'),
      actions: locked && !mine ? [] : [{ label, handler: () => { void toggle().catch(showLockError); } }],
    });
  } catch (error) { showLockError(error); }
}
function showLockError(error: unknown) { Notify.create({ type: 'negative', message: String(error) }); }
const stopConflict = launcher.instanceChanges.onConflict((code, instance) => {
  Notify.create({ type: 'warning', group: `${code}:${instance}`, timeout: 8000,
    message: i18n.global.t(`instanceConflict.${code}`), caption: instance,
    actions: [{ label: i18n.global.t('instanceConflict.refresh'), handler: () => {
      void refreshInstance(instance).catch(error => Notify.create({ type: 'negative', message: String(error) }));
    } }],
  });
});
const hash = ref(location.hash);
const query = new URLSearchParams(location.search);
const standalone = query.has('instanceEditor') || query.has('resourceDownload') || query.has('standalonePool');
const runtimeDebug = query.has('runtimeDebug');
const ready = ref(!isTauri() || standalone);
const preferencesStore = useNeoUiPreferencesStore();
function onContextMenu(event: MouseEvent) {
  if (!neoUiPreferences.debugMode && !isTextContextMenu(event)) event.preventDefault();
}
document.addEventListener('contextmenu', onContextMenu, true);
onMounted(async () => {
  // Start the data reads while preferences and the main shell load. The
  // shared client coalesces in-flight reads and invalidates stale snapshots.
  if (primaryWindow && isTauri() && !melody.value) {
    void Promise.allSettled([
      loadDefaultApp(),
      launcher.execute('account.list'),
      launcher.execute('startup.status'),
      launcher.execute('instance.list'),
    ]);
  }
  await preferencesStore.hydrate();
  ready.value = true;
  void syncNeoTranslationIndex(async (operation, parameters = {}) => {
    const result = await launcher.execute(operation, parameters);
    if (result && result.ok === false) throw new Error(result.error || operation);
    return result?.data ?? result;
  });
});
const updateHash = () => { hash.value = location.hash; };
window.addEventListener('hashchange', updateHash);
window.addEventListener('keydown', showEditingLock);
onUnmounted(() => {
  stopConflict();
  window.removeEventListener('keydown', showEditingLock);
  window.removeEventListener('hashchange', updateHash);
  document.removeEventListener('contextmenu', onContextMenu, true);
});
const primaryWindow = !standalone && !runtimeDebug && (!query.has('melodyWindow') || query.get('melodyWindow') === 'launcher');
const melody = computed(() => !standalone && (neoUiPreferences.shell === 'melody' || query.get('theme') === 'melody' || /^#\/melody(?:\/|$|\?)/.test(hash.value)));
</script>
