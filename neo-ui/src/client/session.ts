// SPDX-License-Identifier: MPL-2.0
import { instanceKey as resolveInstanceKey, normalizeInstance } from './index';
import { affects } from './instance-changes';
import type { LauncherEvent, LauncherInstance, LunaClient } from './types';

export type LauncherAccount = Record<string, any>;

export interface LauncherSessionState {
  instances: LauncherInstance[];
  accounts: LauncherAccount[];
  icons: Record<string, string>;
  selectedInstanceId: string;
  selectedAccountId: string;
  loading: boolean;
  error: string;
  ready: boolean;
}

export interface LauncherSessionSnapshot extends LauncherSessionState {
  selected: LauncherInstance | null;
  selectedAccount: LauncherAccount | null;
}

export interface SessionOptions {
  state?: LauncherSessionState;
  enabled?: () => boolean;
  startOnSubscribe?: boolean;
  persistInstanceSelection?: (id: string) => void;
  onAccountSelected?: (id: string) => void;
  onDebug?: (kind: string, source: string, message: string, data?: unknown) => void;
}

export interface LunaSession {
  getSnapshot(): LauncherSessionSnapshot;
  subscribe(listener: (snapshot: LauncherSessionSnapshot) => void): () => void;
  start(): Promise<void>;
  startAndRefresh(): Promise<void>;
  refresh(): Promise<void>;
  refreshIcons(): Promise<Record<string, string>>;
  selectInstance(value: string | LauncherInstance | null | undefined): void;
  selectAccount(value: string | LauncherAccount | null | undefined): void;
  setSelectedAccount(value: string | LauncherAccount | null | undefined): void;
  updateInstance(id: string, patch: Partial<LauncherInstance>): void;
  replaceInstances(next: LauncherInstance[]): void;
  replaceAccounts(next: LauncherAccount[]): void;
  dispose(): void;
}

export function instanceKey(value: any): string {
  return String(value?.reference || value?.id || '');
}

export function accountKey(value: any): string {
  return String(value?.internalId ?? value?.id ?? value?.profileName ?? '');
}

function sameValue(left: unknown, right: unknown): boolean {
  if (Object.is(left, right)) return true;
  if (left === null || right === null || typeof left !== 'object' || typeof right !== 'object') return false;
  try { return JSON.stringify(left) === JSON.stringify(right); } catch { return false; }
}

function patchEntity(target: Record<string, any>, incoming: Record<string, any>): string[] {
  const changed: string[] = [];
  for (const key of Object.keys(incoming)) {
    if (sameValue(target[key], incoming[key])) continue;
    target[key] = incoming[key];
    changed.push(key);
  }
  return changed;
}

function initialState(): LauncherSessionState {
  return {
    instances: [],
    accounts: [],
    icons: {},
    selectedInstanceId: '',
    selectedAccountId: '',
    loading: false,
    error: '',
    ready: false,
  };
}

export function createLunaSession(client: Pick<LunaClient, 'execute' | 'onEvent'> & Partial<Pick<LunaClient, 'invalidate' | 'instanceChanges'>>, options: SessionOptions = {}): LunaSession {
  const state = options.state ?? initialState();
  const listeners = new Set<(snapshot: LauncherSessionSnapshot) => void>();
  let refreshPromise: Promise<void> | undefined;
  let startPromise: Promise<void> | undefined;
  let stopEvents: (() => void) | undefined;
  let stopChanges: (() => void) | undefined;
  let includeAccounts = false;
  let snapshotRetry: ReturnType<typeof setTimeout> | undefined;
  let iconRequest = 0;
  let iconsRequested = false;
  let generation = 0;
  let reading = false;
  let refreshAgain = false;

  const debug = (kind: string, source: string, message: string, data?: unknown) => options.onDebug?.(kind, source, message, data);

  function selectedInstance(): LauncherInstance | null {
    return state.instances.find(item => instanceKey(item) === state.selectedInstanceId) || null;
  }

  function selectedAccount(): LauncherAccount | null {
    return state.accounts.find(item => accountKey(item) === state.selectedAccountId) || null;
  }

  function getSnapshot(): LauncherSessionSnapshot {
    return {
      instances: state.instances.slice(),
      accounts: state.accounts.slice(),
      icons: { ...state.icons },
      selectedInstanceId: state.selectedInstanceId,
      selectedAccountId: state.selectedAccountId,
      loading: state.loading,
      error: state.error,
      ready: state.ready,
      selected: selectedInstance(),
      selectedAccount: selectedAccount(),
    };
  }

  function notify(): void {
    if (!listeners.size) return;
    const snapshot = getSnapshot();
    for (const listener of listeners) {
      try { listener(snapshot); } catch (error) { console.error('[luna.session] subscriber failed', error); }
    }
  }

  function replaceInstances(next: LauncherInstance[]): void {
    const incoming = Array.isArray(next) ? next.map(normalizeInstance) : [];
    const oldById = new Map(state.instances.map(item => [instanceKey(item), item]));
    const incomingIds = new Set(incoming.map(instanceKey));
    const changedEntities: Array<{ id: string; fields: string[] }> = [];
    const ordered = incoming.map(item => {
      const existing = oldById.get(item.id) ?? (item.legacyId && oldById.get(item.legacyId));
      if (existing) {
        const fields = patchEntity(existing as any, item as any);
        if (fields.length) changedEntities.push({ id: instanceKey(item), fields });
        return existing;
      }
      return item;
    });
    const orderChanged = ordered.length !== state.instances.length || ordered.some((item, index) => item !== state.instances[index]);
    if (orderChanged) state.instances.splice(0, state.instances.length, ...ordered);
    for (const item of incoming) {
      const legacy = item.legacyId;
      if (legacy && legacy !== item.id && Object.prototype.hasOwnProperty.call(state.icons, legacy))
        state.icons[item.id] ??= state.icons[legacy];
    }
    for (const id of Object.keys(state.icons)) {
      if (!incomingIds.has(id)) delete state.icons[id];
    }
    const selected = resolveInstanceKey(incoming, state.selectedInstanceId);
    const nextId = incomingIds.has(selected) ? selected : incoming[0]?.id || '';
    const selectionChanged = state.selectedInstanceId !== nextId;
    if (selectionChanged) {
      state.selectedInstanceId = nextId;
      options.persistInstanceSelection?.(nextId);
    }
    if (orderChanged || changedEntities.length || selectionChanged) {
      debug('store', 'launcher-session.instances', orderChanged ? `instances list patched (${ordered.length})` : 'instance entities patched', { orderChanged, changedEntities });
      notify();
    }
  }

  function replaceAccounts(next: LauncherAccount[]): void {
    const incoming = Array.isArray(next) ? next : [];
    const oldById = new Map(state.accounts.map(item => [accountKey(item), item]));
    const changedEntities: Array<{ id: string; fields: string[] }> = [];
    const ordered = incoming.map(item => {
      const existing = oldById.get(accountKey(item));
      if (existing) {
        const fields = patchEntity(existing, item);
        if (fields.length) changedEntities.push({ id: accountKey(item), fields });
        return existing;
      }
      return item;
    });
    const orderChanged = ordered.length !== state.accounts.length || ordered.some((item, index) => item !== state.accounts[index]);
    if (orderChanged) state.accounts.splice(0, state.accounts.length, ...ordered);
    let selectionChanged = false;
    // An event from another window may arrive before the account list update.
    if (!state.selectedAccountId) {
      const preferred = incoming.find(item => item.default) || incoming[0];
      const next = accountKey(preferred);
      if (state.selectedAccountId !== next) selectionChanged = true;
      state.selectedAccountId = next;
    }
    if (orderChanged || changedEntities.length || selectionChanged) {
      debug('store', 'launcher-session.accounts', orderChanged ? `accounts list patched (${ordered.length})` : 'account entities patched', { orderChanged, changedEntities });
      notify();
    }
  }

  function updateInstance(id: string, patch: Partial<LauncherInstance>): void {
    const key = resolveInstanceKey(state.instances, id);
    const item = state.instances.find(value => value.id === key);
    if (!item) return;
    Object.assign(item, patch, { id: key });
    notify();
  }

  function selectInstance(value: string | LauncherInstance | null | undefined): void {
    const id = resolveInstanceKey(state.instances, typeof value === 'string' ? value : instanceKey(value));
    state.selectedInstanceId = id;
    options.persistInstanceSelection?.(id);
    notify();
  }

  function setSelectedAccount(value: string | LauncherAccount | null | undefined): void {
    const id = typeof value === 'string' ? value : accountKey(value);
    if (state.selectedAccountId === id) return;
    state.selectedAccountId = id;
    notify();
  }

  function selectAccount(value: string | LauncherAccount | null | undefined): void {
    const id = typeof value === 'string' ? value : accountKey(value);
    if (state.selectedAccountId === id) return;
    state.selectedAccountId = id;
    // Native Melody windows are separate webviews; let the shell mirror explicit
    // account selection without turning inbound sync events into a loop.
    options.onAccountSelected?.(id);
    notify();
  }

  function refresh() { return refreshLists(true); }

  async function refreshLists(accountsRequested: boolean): Promise<void> {
    if (options.enabled && !options.enabled()) return;
    includeAccounts ||= accountsRequested;
    if (refreshPromise) {
      // A different window may have invalidated the lists during this read.
      if (reading) refreshAgain = true;
      return refreshPromise;
    }
    const current = generation;
    refreshPromise = Promise.resolve().then(async () => {
      if (current !== generation) return;
      state.loading = true;
      try {
        debug('refresh', 'launcher-session', 'refresh requested');
        notify();
        do {
          if (current !== generation) return;
          refreshAgain = false;
          reading = true;
          try {
            const [instances, accounts] = await Promise.all([
              client.execute<LauncherInstance[]>('instance.list'),
              includeAccounts ? client.execute<LauncherAccount[]>('account.list') : undefined,
            ]);
            if (current !== generation || refreshAgain) continue;
            if (!instances.ok || !Array.isArray(instances.data)) throw new Error(instances.error || 'instance.list');
            if (accounts && (!accounts.ok || !Array.isArray(accounts.data))) throw new Error(accounts.error || 'account.list');
            replaceInstances(instances.data);
            if (current !== generation) return;
            if (accounts?.data) replaceAccounts(accounts.data);
            if (current !== generation) return;
            state.error = '';
            if (accounts) state.ready = true;
            debug('refresh', 'launcher-session', 'refresh completed');
          } catch (cause) {
            if (current !== generation || refreshAgain) continue;
            state.error = String(cause);
            debug('error', 'launcher-session', 'refresh failed', state.error);
          }
        } while (current === generation && refreshAgain);
      } finally {
        if (current === generation) {
          reading = false;
          includeAccounts = false;
          state.loading = false;
          refreshPromise = undefined;
          notify();
        }
      }
    });
    return refreshPromise;
  }

  async function refreshIcons(): Promise<Record<string, string>> {
    const request = ++iconRequest;
    // The first stream snapshot invalidates every pre-subscription icon.
    // Wait only for that attempt, never for retries or a stalled legacy host.
    const connecting = !iconsRequested && client.instanceChanges?.pendingConnection?.();
    if (connecting) {
      let timeout: ReturnType<typeof setTimeout> | undefined;
      try {
        await Promise.race([connecting, new Promise<void>(resolve => { timeout = setTimeout(resolve, 250); })]);
      } finally { clearTimeout(timeout); }
      if (request !== iconRequest) return { ...state.icons };
    }
    iconsRequested = true;
    const fallback = async () => {
      await Promise.all(state.instances.map(async instance => {
        try {
          const result = await client.execute<{ dataUrl?: string }>('instance.icon', { instance: instanceKey(instance) });
          if (request === iconRequest && result.ok && result.data?.dataUrl) state.icons[instanceKey(instance)] = result.data.dataUrl;
        } catch { /* Keep the dashboard fallback when an old backend has no icon API. */ }
      }));
    };
    try {
      type Batch = {
        icons?: Array<{ id?: string; reference?: string; dataUrl?: string; imageIndex?: number }>;
        images?: string[];
      };
      // Older hosts either ignore the option or reject unknown parameters.
      let result = await client.execute<Batch>('instance.icons', { compact: true });
      if (!result.ok && request === iconRequest) result = await client.execute<Batch>('instance.icons');
      if (request === iconRequest) {
        if (result.ok && Array.isArray(result.data?.icons)) {
          const keys = new Map(state.instances.map(item => [item.legacyId || item.id, item.id]));
          for (const icon of result.data.icons) {
            if (!icon?.id) continue;
            const index = icon.imageIndex;
            const url = icon.dataUrl ?? (typeof index === 'number' ? result.data.images?.[index] : undefined);
            if (url) state.icons[icon.reference || keys.get(icon.id) || icon.id] = url;
          }
        } else {
          await fallback();
        }
      }
    } catch {
      if (request === iconRequest) await fallback();
    }
    if (request === iconRequest) {
      const ids = new Set(state.instances.map(instanceKey));
      for (const id of Object.keys(state.icons)) {
        if (!ids.has(id)) delete state.icons[id];
      }
      notify();
    }
    return { ...state.icons };
  }

  async function start(): Promise<void> {
    if (stopEvents) return;
    if (startPromise) return startPromise;
    const current = generation;
    stopChanges ??= client.instanceChanges?.watch(change => {
      if (current !== generation || !affects(change, '', ['list', 'name', 'group', 'notes', 'iconKey', 'running', 'components'])) return;
      const icons = iconsRequested && affects(change, '', ['list', 'iconKey']);
      const ticket = icons ? ++iconRequest : iconRequest;
      clearTimeout(snapshotRetry);
      const reload = async (attempt: number) => {
        await refreshLists(false);
        if (current !== generation) return;
        if (state.error && attempt < 3) {
          clearTimeout(snapshotRetry);
          snapshotRetry = setTimeout(() => void reload(attempt + 1), 1000 * (attempt + 1));
        } else if (icons && ticket === iconRequest) void refreshIcons();
      };
      void reload(0);
    });
    startPromise = (async () => {
      try {
        const stop = await client.onEvent((event: LauncherEvent) => {
          if (current !== generation) return;
          const kind = String(event?.kind || '');
          const task = kind === 'task' ? event.task ?? event.data : undefined;
          if (task && !task.finished && !['succeeded', 'failed', 'cancelled', 'interrupted'].includes(String(task.state || ''))) return;
          const operation = String(event?.operation || event?.data?.operation || task?.operation || '');
          const instances = kind.includes('instance') || operation.startsWith('instance.') ||
            operation === 'modpack.install' || operation === 'vanilla.loader.install';
          const accounts = kind.includes('account') || operation.startsWith('account.');
          if (!instances && !accounts) return;
          if (instances) {
            client.invalidate?.('instance.list');
            client.invalidate?.('instance.info');
            client.invalidate?.('instance.icons');
          }
          if (accounts) client.invalidate?.('account.list');
          debug('event', 'launcher-event', 'instance/account domain event received', { kind, operation });
          // Keep icon loading lazy and let a newer explicit request take precedence.
          const reloadIcons = instances && iconsRequested;
          const request = reloadIcons ? ++iconRequest : iconRequest;
          void refresh().then(() => {
            if (reloadIcons && request === iconRequest && current === generation) void refreshIcons();
          });
        });
        if (current === generation) stopEvents = stop;
        else stop();
      } catch { /* Event bridge is optional for older native hosts. */ }
    })();
    try { await startPromise; } finally {
      if (current === generation) startPromise = undefined;
    }
  }

  async function startAndRefresh(): Promise<void> {
    const current = generation;
    await start();
    if (current === generation) await refresh();
  }

  function subscribe(listener: (snapshot: LauncherSessionSnapshot) => void): () => void {
    const current = generation;
    listeners.add(listener);
    try { listener(getSnapshot()); } catch (error) {
      listeners.delete(listener);
      throw error;
    }
    if (current === generation && options.startOnSubscribe !== false) {
      void startAndRefresh().catch(() => {});
    }
    return () => { if (current === generation) listeners.delete(listener); };
  }

  function dispose(): void {
    ++generation;
    ++iconRequest;
    iconsRequested = false;
    const stop = stopEvents;
    stopEvents = undefined;
    startPromise = undefined;
    refreshPromise = undefined;
    clearTimeout(snapshotRetry);
    stopChanges?.();
    stopChanges = undefined;
    includeAccounts = reading = refreshAgain = false;
    state.loading = false;
    listeners.clear();
    stop?.();
  }

  return {
    getSnapshot,
    subscribe,
    start,
    startAndRefresh,
    refresh,
    refreshIcons,
    selectInstance,
    selectAccount,
    setSelectedAccount,
    updateInstance,
    replaceInstances,
    replaceAccounts,
    dispose,
  };
}
