// SPDX-License-Identifier: MPL-2.0
import type { ApiResult, HostUnlisten, LunaClient, StreamBatch } from './types';

export type InstanceField = 'list' | 'notes' | 'iconKey' | 'running' | 'files' | 'name' | 'group' | 'settings' | 'components' | 'resources' | 'worlds' | 'lock' | 'all' | `setting:${string}`;
export interface InstanceChange {
  instance: string;
  instanceReference?: string;
  legacyInstance?: string;
  fields: InstanceField[];
  revision: number;
}
export interface InstanceLock { instance: string; instanceReference?: string; legacyInstance?: string; locked: boolean; mine: boolean; owner: string }
export type InstanceConflict = 'stale_write' | 'instance_locked' | 'instance_busy';
type Subscription = { subscriptionId: string; revision: number; sessionId: string };
type Transport = Pick<LunaClient, 'execute' | 'invalidate' | 'onStream' | 'onExit'>;

export function affects(change: InstanceChange, instance: string, fields: InstanceField[]) {
  if (instance && (change.instanceReference || change.instance) && instance !== change.instance &&
      instance !== change.instanceReference && instance !== change.legacyInstance) return false;
  return fields.includes('all') || change.fields.some(field => field === 'all' || fields.includes(field) ||
    (field.startsWith('setting:') && fields.includes('settings')) ||
    (field === 'settings' && !change.fields.some(key => key.startsWith('setting:')) && fields.some(key => key.startsWith('setting:'))));
}

/** One stream per client, shared by the dashboard, editors and optional lock controls.
 * Stream sequence indexes the replay buffer; revision indexes the underlying instance state. */
export function createInstanceChanges(client: Transport, key: (id: string) => string = id => id) {
  const consumers = new Set<(change: InstanceChange) => void>();
  const conflicts = new Set<(code: InstanceConflict, instance: string) => void>();
  let generation = 0, revision = 0, delay = 500;
  let current: Subscription | undefined;
  let initialConnection: Promise<void> | undefined;
  let stopStream: HostUnlisten | undefined, stopExit: HostUnlisten | undefined;
  let timer: ReturnType<typeof setTimeout> | undefined;

  function publish(change: InstanceChange, freshInfo = false) {
    if (affects(change, '', ['list', 'name', 'group', 'notes', 'iconKey', 'running', 'components'])) client.invalidate('instance.list');
    if (affects(change, '', ['list', 'iconKey'])) client.invalidate('instance.icons');
    if (affects(change, '', ['settings'])) client.invalidate('settings.list');
    if (affects(change, '', ['components'])) client.invalidate('instance.components.list');
    if (affects(change, '', ['resources'])) client.invalidate('resource.list');
    if (affects(change, '', ['worlds'])) client.invalidate('instance.world.list');
    if (affects(change, '', ['files'])) client.invalidate('instance.log.list');
    if (!freshInfo && affects(change, '', ['name', 'notes', 'group', 'list', 'iconKey', 'running', 'components', 'settings', 'files']))
      client.invalidate('instance.info');
    for (const consumer of consumers) {
      try { consumer(change); } catch (error) { console.error('[instance.changes]', error); }
    }
  }
  function snapshot() { publish({ instance: '', fields: ['all'], revision }); }
  function receive(batch: StreamBatch) {
    if (!current || (batch.subscriptionId && batch.subscriptionId !== current.subscriptionId)) return;
    for (const event of batch.events ?? [batch]) {
      if (event.kind !== 'instance.changed') continue;
      if (event.sessionId && event.sessionId !== current.sessionId) continue;
      const next = Number(event.revision);
      if (!Number.isSafeInteger(next)) { snapshot(); continue; }
      if (next <= revision) continue;
      const gap = next !== revision + 1;
      revision = next;
      if (gap || !Array.isArray(event.fields) || !event.fields.length) snapshot();
      else {
        const legacy = String(event.legacyInstance ?? event.instance ?? '');
        const instance = String(event.instanceReference || key(String(event.instance ?? '')));
        publish({ instance, fields: event.fields, revision,
          ...(event.instanceReference ? { instanceReference: String(event.instanceReference) } : {}),
          ...(legacy && instance !== legacy ? { legacyInstance: legacy } : {}) });
      }
    }
  }
  function unsubscribe(subscription: Subscription) {
    void client.execute('event.unsubscribe', { subscriptionId: subscription.subscriptionId }).catch(() => {});
  }
  function disconnect() {
    ++generation;
    initialConnection = undefined;
    clearTimeout(timer);
    stopStream?.(); stopExit?.();
    stopStream = stopExit = undefined;
    if (current) unsubscribe(current);
    current = undefined;
  }
  function retry(token: number) {
    if (token !== generation) return;
    disconnect();
    if (!consumers.size) return;
    timer = setTimeout(connect, delay);
    (timer as unknown as { unref?: () => void }).unref?.();
    delay = Math.min(15000, delay * 2);
  }
  async function connect() {
    const token = ++generation;
    try {
      const exit = await client.onExit(() => retry(token));
      if (token !== generation) { exit(); return; }
      stopExit = exit;
      const result = await client.execute<Subscription>('instance.changes.subscribe', {});
      const sub = result.data;
      if (token !== generation) {
        if (sub?.subscriptionId) unsubscribe(sub);
        return;
      }
      if (!result.ok) { retry(token); return; }
      if (!sub?.subscriptionId || !Number.isSafeInteger(sub.revision) || !sub.sessionId) {
        if (sub?.subscriptionId) unsubscribe(sub);
        retry(token);
        return;
      }
      current = sub;
      revision = sub.revision;
      const stop = await client.onStream(batch => { if (token === generation) receive(batch); }, {
        subscriptionId: sub.subscriptionId,
        recover: async () => { if (token === generation) snapshot(); },
        disconnected: () => retry(token),
      });
      if (token !== generation) { stop(); return; }
      stopStream = stop;
      delay = 500;
      // Cover reads before subscribe resolved, including changes while the host was down.
      snapshot();
    } catch { retry(token); }
  }
  function watch(listener: (change: InstanceChange) => void) {
    const consumer = (change: InstanceChange) => listener(change);
    consumers.add(consumer);
    if (consumers.size === 1) {
      const attempt = connect();
      initialConnection = attempt;
      void attempt.then(() => { if (initialConnection === attempt) initialConnection = undefined; });
    }
    return () => { if (consumers.delete(consumer) && !consumers.size) disconnect(); };
  }
  function onConflict(listener: (code: InstanceConflict, instance: string) => void) {
    conflicts.add(listener);
    return () => { conflicts.delete(listener); };
  }
  function report(result: ApiResult, parameters: Record<string, unknown>) {
    if (result.ok || (result.errorCode !== 'stale_write' && result.errorCode !== 'instance_locked' && result.errorCode !== 'instance_busy')) return;
    // Invalidate without advancing the backend read version or discarding the local draft.
    for (const op of ['instance.list', 'instance.info', 'settings.list', 'instance.components.list', 'resource.list']) client.invalidate(op);
    for (const listener of conflicts) {
      try { listener(result.errorCode, key(String(parameters.instance ?? parameters.targetInstance ?? ''))); } catch (error) { console.error(error); }
    }
  }
  async function refresh(instance: string) {
    // A list refresh alone does not advance the editor's read versions.
    client.invalidate('instance.info');
    let legacy = instance;
    if (instance) {
      const result = await client.execute<{ legacyId?: string }>('instance.info', { instance });
      if (!result.ok) throw new Error(result.error || 'instance.info');
      legacy = result.data?.legacyId || instance;
    }
    const canonical = key(instance);
    publish({ instance: canonical, ...(canonical !== legacy ? { legacyInstance: legacy } : {}), fields: ['all'], revision }, true);
  }
  // No implicit acquisition, renewal or reacquisition on reconnect.
  const lock = (action: 'acquire' | 'release' | 'status') => (instance: string) =>
    client.execute<InstanceLock>(`instance.lock.${action}`, { instance });
  return { watch, onConflict, report, refresh, pendingConnection: () => initialConnection,
    lock: { acquire: lock('acquire'), release: lock('release'), status: lock('status') } };
}
