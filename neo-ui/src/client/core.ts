// SPDX-License-Identifier: MPL-2.0
import type {
  ApiResult,
  ClientOptions,
  ClientPriority,
  ClientStat,
  LauncherEvent,
  LunaClient,
  StreamBatch,
  StreamReplay,
} from './types';
import { createInstanceIdentity } from './index';
import { createInstanceChanges } from './instance-changes';
import { formatError } from '../common/formatError';

type QueueEntry = {
  operation: string;
  parameters: Record<string, unknown>;
  priority: ClientPriority;
  resolve: (value: ApiResult<any>) => void;
  reject: (reason?: unknown) => void;
};

const READ_ONLY_TTL: Record<string, number> = {
  'api.describe': 60_000,
  'runtime.info': 5_000,
  'startup.status': 2_000,
  'runtime.memory': 1_500,
  'instance.list': 2_000,
  'instance.info': 2_000,
  'instance.icons': 5_000,
  'instance.icon-library': 30_000,
  'account.list': 2_000,
  'settings.list': 1_000,
  'language.list': 30_000,
  'launcher.update.status': 30_000,
  'component.catalog': 30_000,
  'authentication.helper.status': 5_000,
  'scheduler.status': 500,
};

const HIGH_PRIORITY = new Set([
  'runtime.info', 'startup.status', 'runtime.memory', 'instance.list', 'instance.info', 'instance.icons', 'instance.icon-library', 'account.list',
  'settings.list', 'task.list', 'api.describe', 'component.catalog', 'component.versions',
  'language.list', 'launcher.update.status', 'authentication.helper.status',
]);

const TASK_CONTROL = new Set([
  'task.list',
  'task.status',
  'task.cancel',
  'api.describe',
  'instance.changes.subscribe',
  'event.poll',
  'event.subscriptions',
  'event.unsubscribe',
  'server.console.command',
  'server.console.write',
  'server.console.resize',
]);

export function createLunaClient(options: ClientOptions): LunaClient {
  const { transport } = options;
  const identity = createInstanceIdentity();
  const now = options.now ?? (() => (typeof performance !== 'undefined' ? performance.now() : Date.now()));
  const queue: QueueEntry[] = [];
  const cache = new Map<string, { expires: number; value: ApiResult<any> }>();
  const inflight = new Map<string, Promise<ApiResult<any>>>();
  const stats = new Map<string, { calls: number; totalMs: number; maxMs: number; slow: number; cacheHits: number }>();
  let running = false;

  function requireDesktop(): void {
    if (options.isDesktop && !options.isDesktop()) {
      throw new Error(options.translate?.('neo.extra.webPreview') ?? 'This page is only available inside the launcher.');
    }
  }

  async function request<T>(method: string, parameters: Record<string, unknown>): Promise<T> {
    requireDesktop();
    return transport.invoke<T>('launcher_request', { method, parameters })
      .catch(error => { throw new Error(formatError(error)); });
  }

  function cacheKey(operation: string, parameters: Record<string, unknown>): string {
    return `${operation}:${JSON.stringify(parameters)}`;
  }

  function record(operation: string, startedAt: number, cacheHit = false): void {
    const elapsed = now() - startedAt;
    const stat = stats.get(operation) || { calls: 0, totalMs: 0, maxMs: 0, slow: 0, cacheHits: 0 };
    stat.calls += 1;
    stat.totalMs += elapsed;
    stat.maxMs = Math.max(stat.maxMs, elapsed);
    if (!cacheHit && elapsed > 900) stat.slow += 1;
    if (cacheHit) stat.cacheHits += 1;
    stats.set(operation, stat);
    if (!cacheHit && elapsed > 900) options.onSlow?.(operation, elapsed);
  }

  function invalidate(operation: string): void {
    // Other native windows can mutate data without passing through this client.
    const prefix = `${operation}:`;
    for (const key of cache.keys()) if (key.startsWith(prefix)) cache.delete(key);
    // A read started before the change must neither satisfy nor evict its replacement.
    for (const key of inflight.keys()) if (key.startsWith(prefix)) inflight.delete(key);
  }

  function getStats(): ClientStat[] {
    return [...stats.entries()].map(([operation, stat]) => ({
      operation,
      calls: stat.calls,
      cacheHits: stat.cacheHits,
      averageMs: Math.round((stat.totalMs / Math.max(1, stat.calls)) * 10) / 10,
      maxMs: Math.round(stat.maxMs),
      slow: stat.slow,
      queued: queue.filter(item => item.operation === operation).length,
    })).sort((a, b) => b.maxMs - a.maxMs);
  }

  function pump(): void {
    if (running) return;
    const index = queue.findIndex(item => item.priority === 'high');
    const entry = index >= 0 ? queue.splice(index, 1)[0] : queue.shift();
    if (!entry) return;
    running = true;
    queueMicrotask(async () => {
      const startedAt = now();
      try {
        const result = await request<ApiResult<any>>('launcher/execute', {
          operation: entry.operation,
          parameters: entry.parameters,
        });
        record(entry.operation, startedAt);
        instanceChanges.report(result, entry.parameters);
        if (entry.operation === 'api.batch' && Array.isArray(result.data?.results)) {
          const steps = entry.parameters.operations as Array<{ parameters?: Record<string, unknown> }>;
          result.data.results.forEach((item: ApiResult, index: number) => instanceChanges.report(item, steps[index]?.parameters ?? {}));
        }
        entry.resolve(result);
      } catch (error) {
        record(entry.operation, startedAt);
        entry.reject(error);
      } finally {
        running = false;
        pump();
      }
    });
  }

  function execute<T = unknown>(operation: string, parameters: Record<string, unknown> = {}): Promise<ApiResult<T>> {
    requireDesktop();
    parameters = identity.parameters(operation, parameters);
    if (operation.startsWith('neo.task.') || TASK_CONTROL.has(operation)) {
      return request<ApiResult<T>>('launcher/execute', { operation, parameters })
        .then(result => identity.result(operation, parameters, result));
    }

    const key = cacheKey(operation, parameters);
    if (operation === 'server.ping') {
      const pending = inflight.get(key);
      if (pending) return pending as Promise<ApiResult<T>>;
      const startedAt = now();
      const promise: Promise<ApiResult<T>> = request<ApiResult<T>>('launcher/execute', { operation, parameters }).finally(() => {
        if (inflight.get(key) === promise) inflight.delete(key);
        record(operation, startedAt);
      });
      inflight.set(key, promise);
      return promise;
    }
    const ttl = READ_ONLY_TTL[operation] || 0;
    const cached = cache.get(key);
    if (ttl > 0 && cached && cached.expires > Date.now()) {
      record(operation, now(), true);
      return Promise.resolve(cached.value as ApiResult<T>);
    }
    if (ttl > 0) {
      const pending = inflight.get(key);
      if (pending) {
        record(operation, now(), true);
        return pending as Promise<ApiResult<T>>;
      }
    }

    const promise = new Promise<ApiResult<T>>((resolve, reject) => {
      queue.push({
        operation,
        parameters,
        priority: HIGH_PRIORITY.has(operation) ? 'high' : 'normal',
        resolve: raw => {
          // An invalidated list must not restore a removed/reused legacy alias.
          const current = !ttl || inflight.get(key) === promise;
          const value = identity.result(operation, parameters, raw, current);
          resolve(value as ApiResult<T>);
          if (ttl > 0 && value.ok && current) {
            // The first info lookup can itself teach us the canonical key.
            const canonical = cacheKey(operation, identity.parameters(operation, parameters));
            cache.set(canonical, { expires: Date.now() + ttl, value });
          }
          if (ttl === 0) cache.clear();
        },
        reject,
      });
      pump();
    });
    if (ttl > 0) {
      inflight.set(key, promise as Promise<ApiResult<any>>);
      void promise.finally(() => {
        if (inflight.get(key) === promise) inflight.delete(key);
      }).catch(() => {});
    }
    return promise;
  }

  function respond(parameters: Record<string, unknown>): Promise<unknown> {
    return request('launcher/respond', parameters);
  }

  function onEvent(handler: (event: LauncherEvent) => void): Promise<() => void> {
    requireDesktop();
    return transport.listen<LauncherEvent>('launcher-event', event => handler(identity.notification(event)));
  }

  async function onStream(handler: (batch: StreamBatch) => void, replay?: StreamReplay): Promise<() => void> {
    requireDesktop();
    const notify = (batch: StreamBatch) => handler(identity.notification(batch));
    if (!replay) return transport.listen<StreamBatch>('launcher-stream', notify);

    // The host broadcasts before listen() resolves. Its poll cursor is independent
    // of notifications. While replaying, remember only the highest wake-up cursor.
    const { subscriptionId, recover } = replay;
    let cursor = 0, target = 0;
    let closed = false, polling = false, ready = false;
    let timer: ReturnType<typeof setTimeout> | undefined;
    function deliver(batch: StreamBatch) {
      const events = (batch.events || []).filter(event => event.sequence > cursor);
      if (!events.length) return;
      handler({ ...batch, events });
      cursor = events[events.length - 1].sequence;
    }
    async function catchUp() {
      if (closed || polling || !ready) return;
      polling = true;
      clearTimeout(timer);
      let delay = 15000; // A lost final push has no subsequent sequence to expose the gap.
      try {
        let after = cursor;
        let evicted = false;
        while (!closed) {
          const result = await execute<StreamBatch>('event.poll', { subscriptionId, after, limit: 256 });
          if (closed) return;
          const batch = result.data;
          if (!result.ok || batch?.subscriptionId !== subscriptionId) throw new Error(result.error || 'Stream unavailable');
          const dropped = Number(batch.dropped || 0);
          if (dropped > 0) evicted = true;
          if (evicted) {
            // Skip all stale pages before refreshing. A single oversized event
            // can leave an empty ring with nextCursor unchanged. Commit only
            // after a successful refresh so failures retry the entire gap.
            const next = Math.max(after + dropped, Number(batch.nextCursor || 0));
            if (batch.hasMore && batch.events?.length && next > after) {
              after = next;
              continue;
            }
            await recover();
            if (closed) return;
            cursor = next;
            evicted = false;
          } else {
            deliver(batch);
          }
          if ((!batch.hasMore && cursor >= target) || cursor === after) break;
          after = cursor;
        }
      } catch {
        if (replay.disconnected && !closed) {
          closed = true;
          unlisten();
          replay.disconnected();
          return;
        }
        delay = 1000; // Retry from the last delivered sequence, not the last notification.
      } finally {
        polling = false;
        if (!closed) timer = setTimeout(catchUp, delay);
      }
    }
    const unlisten = await transport.listen<StreamBatch>('launcher-stream', batch => {
      if (closed || (batch?.subscriptionId && batch.subscriptionId !== subscriptionId)) return;
      if (replay.disconnected && (batch.kind === 'instance.changed' || batch.events?.some(event => event.sequence == null))) {
        if (batch.dropped) void recover();
        notify(batch);
        return;
      }
      if (batch.subscriptionId !== subscriptionId) return;
      const events = batch.events || [];
      target = Math.max(target, Number(batch.nextCursor || 0), Number(events[events.length - 1]?.sequence || 0));
      if (!ready || polling) return;
      const fresh = events.filter(event => event.sequence > cursor);
      if (!batch.dropped && fresh.every((event, index) => event.sequence === cursor + index + 1)) deliver(identity.notification(batch));
      if (batch.dropped || batch.hasMore || cursor < target) void catchUp();
    });
    ready = true;
    void catchUp();
    return () => {
      if (closed) return;
      closed = true;
      clearTimeout(timer);
      unlisten();
    };
  }

  function onExit(handler: (reason: { message?: string }) => void): Promise<() => void> {
    requireDesktop();
    return transport.listen<{ message?: string }>('launcher-exit', handler);
  }

  const instanceChanges = createInstanceChanges({ execute, invalidate, onStream, onExit }, identity.key);
  return {
    instanceChanges,
    execute,
    request: (method, parameters = {}) => request(method, parameters),
    respond,
    invalidate,
    getStats,
    onEvent,
    onStream,
    onExit,
  };
}
