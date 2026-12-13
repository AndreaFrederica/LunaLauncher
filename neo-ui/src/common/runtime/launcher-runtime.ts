import { useLauncherSessionStore as useStore } from './launcher-session-store';
import type { LauncherInstance } from '../../boot/launcher-api';
import { onScopeDispose, ref, shallowReactive, watch, type Ref } from 'vue';
import { isTauri } from '@tauri-apps/api/core';
import { launcher } from '../../boot/launcher-api';
import { affects, type InstanceField } from '../../client/instance-changes';

export type LauncherSessionInstance = LauncherInstance;
export type LauncherSessionAccount = Record<string, any>;

/**
 * Runtime boundary shared by PCL, XMCL and Melody.
 *
 * Keeping this adapter deliberately small prevents themes from creating a
 * second source of truth. It is also the place for runtime-only coordination
 * such as refresh coalescing and cross-window event delivery.
 */
export function useLauncherSessionStore() {
  return useStore();
}

export const instanceLock = launcher.instanceChanges.lock;

type InstanceId = () => string | undefined;
type Draft = { id: InstanceId; dirty: () => boolean; discard: () => void; value: () => unknown };
const drafts = shallowReactive(new Set<Draft>());

/** A settings.list read also establishes versions for name/notes. Defer both
 * kinds of broad reads while any editor in this window has a local draft. */
export function useInstanceDraft(id: InstanceId, dirty: Draft['dirty'], discard: Draft['discard'], value: Draft['value'] = dirty) {
  const session = useStore();
  const draft = { id: () => session.resolveInstanceId(id()), dirty, discard, value };
  drafts.add(draft);
  onScopeDispose(() => drafts.delete(draft));
}

/** Explicit action only. Never replay the rejected write. */
export async function refreshInstance(instance: string) {
  instance = useStore().resolveInstanceId(instance);
  // Only discard the exact text the user confirmed, never edits made during IPC.
  const confirmed = [...drafts].filter(draft => instance && draft.id() === instance && draft.dirty())
    .map(draft => ({ draft, value: draft.value() }));
  await launcher.instanceChanges.refresh(instance);
  // Do not erase anything if the backend is still unavailable or the view changed.
  for (const { draft, value } of confirmed) {
    if (drafts.has(draft) && draft.id() === instance && Object.is(draft.value(), value)) draft.discard();
  }
}

/** Hold one pending invalidation per view. Recheck the editor, visibility and
 * identity after the read too: a user can start typing while IPC is pending. */
export function useInstanceRefresh<T>(selector: InstanceId, fields: InstanceField[], read: (id: string, settingKey?: string) => Promise<T> | T,
                                      commit: (value: T) => void, active: () => boolean = () => true) {
  if (!isTauri()) return;
  const session = useStore();
  const id = () => session.resolveInstanceId(selector());
  const pending = ref(0);
  let retries = 0;
  let settingKey: string | undefined;
  const broad = fields.some(field => ['all', 'settings', 'name', 'notes', 'group', 'iconKey'].includes(field));
  const allowed = () => active() && (!broad || !Array.from(drafts).some(draft => draft.id() === id() && draft.dirty()));
  const stop = launcher.instanceChanges.watch(change => {
    const instance = id();
    if (instance && affects(change, instance, fields)) {
      // An isolated key change should not acknowledge the other fields of an editor.
      const keys = change.fields.filter(key => key.startsWith('setting:'));
      const key = !change.fields.includes('all') && keys.length === 1 ? keys[0].slice(8) : undefined;
      settingKey = pending.value && settingKey !== key ? undefined : key;
      retries = 0;
      ++pending.value;
    }
  });
  onScopeDispose(stop);
  watch(id, () => { pending.value = 0; }, { flush: 'sync' });
  watch([pending, id, allowed], async ([ticket, instance, ready], _, cleanup) => {
    if (!ticket || !instance || !ready) return;
    let obsolete = false;
    let retry: ReturnType<typeof setTimeout> | undefined;
    cleanup(() => { obsolete = true; clearTimeout(retry); });
    try {
      const value = await read(instance, settingKey);
      if (!obsolete && ticket === pending.value && id() === instance && allowed()) {
        pending.value = 0;
        commit(value);
      }
    } catch (error) {
      if (!obsolete) {
        console.warn('[instance.refresh]', fields, error);
        if (retries++ < 3) retry = setTimeout(() => ++pending.value, 1000 * retries);
      }
    }
  }, { flush: 'post' });
}

interface EditorSnapshots {
  instance?: Ref<any>;
  details?: Ref<any>;
  notes?: Ref<string>;
  components?: Ref<any[]>;
  settings?: Ref<any[]>;
  icon?: Ref<string>;
  logFiles?: Ref<any[]>;
  worlds?: Ref<any[]>;
  worldError?: Ref<string>;
  active?: () => boolean;
  settingsActive?: () => boolean;
  componentsActive?: () => boolean;
}

/** Only refresh owned snapshots. Do not invoke a page's full reload, which
 * can remount the editor, reset tabs, reconnect consoles or clear drafts. */
export function useInstanceEditorChanges(id: InstanceId, view: EditorSnapshots) {
  function bind(fields: InstanceField[], operation: string, apply: (data: any) => void, visible?: () => boolean) {
    useInstanceRefresh(id, fields, async instance => {
      const result = await launcher.execute(operation, { instance });
      if (!result.ok) throw new Error(result.error || operation);
      return result.data;
    }, apply, () => (view.active?.() ?? true) && (visible?.() ?? true));
  }
  if (view.details) bind(['name', 'group', 'iconKey', 'notes', 'running', 'components'], 'instance.info', info => {
    view.details!.value = info;
    if (view.instance) view.instance.value = { ...view.instance.value, ...info };
    if (view.notes) view.notes.value = String(info.notes ?? '');
  });
  if (view.icon) bind(['iconKey'], 'instance.icon', icon => { view.icon!.value = icon?.dataUrl || ''; });
  if (view.components) bind(['components'], 'instance.components.list', data => {
    view.components!.value = Array.isArray(data) ? data : data.components ?? [];
  }, view.componentsActive);
  const settings = view.settings;
  if (settings) useInstanceRefresh(id, ['settings'], async (instance, key) => {
    const scope = { instance, scope: 'instance' };
    if (key && settings.value.some(row => row.key === key)) {
      const result = await launcher.execute<any>('settings.get', { ...scope, key });
      if (result.ok && result.data?.key === key) return { key, row: result.data };
    }
    const result = await launcher.execute<any>('settings.list', scope);
    if (!result.ok) throw new Error(result.error || 'settings.list');
    return { rows: Array.isArray(result.data) ? result.data : result.data.entries ?? [] };
  }, data => {
    settings.value = data.key ? settings.value.map(row => row.key === data.key ? data.row : row) : data.rows;
  }, () => (view.active?.() ?? true) && (view.settingsActive?.() ?? true));
  if (view.worlds) bind(['worlds'], 'instance.world.list', data => {
    view.worlds!.value = Array.isArray(data) ? data : [];
    if (view.worldError) view.worldError.value = '';
  });
  if (view.logFiles) bind(['files'], 'instance.log.list', data => {
    view.logFiles!.value = Array.isArray(data) ? data : data.files ?? [];
  });
}


/** Preserve other edited keys across a successful single-field save. */
export function useSettingsDraft<Row extends { key: string; redacted?: boolean; value: unknown }>(
  props: { instanceId?: string; settings: Row[] }, draft: Ref<Record<string, any>>, isStructured: (row: Row) => boolean,
) {
  function displayValue(setting: Row) {
    return setting.redacted ? '' : isStructured(setting) ? JSON.stringify(setting.value, null, 2) : setting.value;
  }
  function resetDraft() {
    draft.value = Object.fromEntries(props.settings.map(row => [row.key, displayValue(row)]));
  }
  useInstanceDraft(() => props.instanceId, () => props.settings.some(row => draft.value[row.key] !== displayValue(row)),
    resetDraft, () => JSON.stringify(draft.value));
  watch([() => props.instanceId, () => props.settings], ([id, items], [oldId, previous]) => {
    if (!id || id !== oldId || !previous) { resetDraft(); return; }
    const old = new Map(previous.map(row => [row.key, displayValue(row)]));
    for (const row of items) {
      if (!old.has(row.key) || draft.value[row.key] === old.get(row.key)) draft.value[row.key] = displayValue(row);
    }
  }, { immediate: true });
}
