import { computed, reactive, toRef, watch } from 'vue';
import { defineStore } from 'pinia';
import { isTauri } from '@tauri-apps/api/core';
import { emit, listen } from '@tauri-apps/api/event';
import { launcher } from '../../boot/launcher-api';
import { neoUiPreferences, persistNeoUiPreferences } from '../../neo-ui-preferences';
import { recordRuntimeDebug } from './runtime-debug';
import {
  accountKey,
  createLunaSession,
  type LauncherAccount,
  type LauncherSessionState,
} from '../../client/session';
import { instanceKey } from '../../client/index';
import type { LauncherInstance } from '../../client/types';

/** Shared launcher data model used by every shell and every native window. */
export const useLauncherSessionStore = defineStore('launcher-session', () => {
  const state = reactive<LauncherSessionState>({
    instances: [],
    accounts: [],
    icons: {},
    selectedInstanceId: String(neoUiPreferences.selectedInstanceId || ''),
    selectedAccountId: '',
    loading: false,
    error: '',
    ready: false,
  });

  const session = createLunaSession(launcher, {
    state,
    enabled: () => isTauri(),
    startOnSubscribe: false,
    persistInstanceSelection: id => {
      neoUiPreferences.selectedInstanceId = id;
      persistNeoUiPreferences();
    },
    onAccountSelected: id => {
      // Native Melody preference/account windows are separate webviews. A
      // dedicated selection event keeps their runtime state in sync without
      // causing unrelated components to refresh or rebuild.
      if (isTauri()) void emit('launcher-account-selected', { accountId: id });
    },
    onDebug: (kind, source, message, data) => recordRuntimeDebug(kind as any, source, message, data),
  });

  function resolveInstanceId(id?: string | null) {
    return instanceKey(state.instances, id);
  }
  function findInstance(id?: string | null) {
    const key = resolveInstanceId(id);
    return state.instances.find(item => item.id === key) || null;
  }

  // Keep the first rank when both the old directory and the reference were saved.
  watch(() => {
    const order = neoUiPreferences.pclHomeInstanceOrder;
    return order.length ? [state.instances.map(item => [item.id, item.legacyId]), order] : null;
  }, () => {
    const order = neoUiPreferences.pclHomeInstanceOrder;
    if (!state.instances.length || !order.length) return;
    const migrated = [...new Set(order.map(resolveInstanceId))];
    if (migrated.length === order.length && migrated.every((id, index) => id === order[index])) return;
    neoUiPreferences.pclHomeInstanceOrder = migrated;
    persistNeoUiPreferences();
  });

  async function selectLoggedInAccount(id: string, current: () => boolean = () => true) {
    launcher.invalidate('account.list');
    const result = await launcher.execute<LauncherAccount[]>('account.list');
    if (!current() || !result.ok || !Array.isArray(result.data)) return;
    session.replaceAccounts(result.data);
    if (result.data.some(account => accountKey(account) === id)) session.selectAccount(id);
  }

  async function refreshCreatedInstance(id: string) {
    launcher.invalidate('instance.list');
    await session.refresh();
    const created = findInstance(id);
    if (created) session.selectInstance(created);
  }

  const selected = computed<LauncherInstance | null>({
    get: () => findInstance(state.selectedInstanceId),
    set: value => session.selectInstance(value),
  });
  const selectedAccount = computed(() => state.accounts.find(item => accountKey(item) === state.selectedAccountId) || null);

  let eventsStarted = false;
  let stopSessionEvent: (() => void) | undefined;
  let stopAccountSelectionEvent: (() => void) | undefined;

  function sync() {
    launcher.invalidate('instance.list');
    launcher.invalidate('account.list');
    void session.refresh();
  }

  async function registerEvent(subscription: Promise<() => void>, save: (stop: () => void) => void) {
    try {
      const stop = await subscription;
      if (eventsStarted) save(stop);
      else stop();
    } catch { /* Event bridge is optional for older native hosts. */ }
  }

  function startEventBridge() {
    if (eventsStarted || typeof window === 'undefined') return;
    eventsStarted = true;
    window.addEventListener('melody-instances-changed', sync);
    if (!isTauri()) return;
    void session.start();
    void registerEvent(listen('launcher-session-changed', sync), stop => { stopSessionEvent = stop; });
    void registerEvent(listen<{ accountId?: string }>('launcher-account-selected', event => {
      session.setSelectedAccount(String(event.payload?.accountId || ''));
    }), stop => { stopAccountSelectionEvent = stop; });
  }
  startEventBridge();

  function dispose() {
    if (eventsStarted && typeof window !== 'undefined') window.removeEventListener('melody-instances-changed', sync);
    stopSessionEvent?.();
    stopAccountSelectionEvent?.();
    stopSessionEvent = undefined;
    stopAccountSelectionEvent = undefined;
    eventsStarted = false;
    session.dispose();
  }

  return {
    instances: toRef(state, 'instances'),
    accounts: toRef(state, 'accounts'),
    icons: toRef(state, 'icons'),
    loading: toRef(state, 'loading'),
    error: toRef(state, 'error'),
    selectedInstanceId: toRef(state, 'selectedInstanceId'),
    selectedAccountId: toRef(state, 'selectedAccountId'),
    selected,
    selectedAccount,
    resolveInstanceId,
    findInstance,
    refreshCreatedInstance,
    selectLoggedInAccount,
    selectInstance: session.selectInstance,
    selectAccount: session.selectAccount,
    replaceInstances: session.replaceInstances,
    replaceAccounts: session.replaceAccounts,
    updateInstance: session.updateInstance,
    refresh: session.refresh,
    refreshIcons: session.refreshIcons,
    invalidateAndRefresh: sync,
    dispose,
  };
});
