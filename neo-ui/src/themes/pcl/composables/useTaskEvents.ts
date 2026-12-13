import { launcher } from '../../../boot/launcher-api';
import { i18n } from '../../../i18n';

/**
 * Wait for a task to finish using the launcher event stream instead of
 * repeatedly asking task.status. The stream carries the same snapshot shape.
 */
export async function waitForTask(
  taskId: string,
  onUpdate?: (snapshot: any) => void,
  timeoutMs = 20 * 60 * 1000,
): Promise<any> {
  if (!taskId) throw new Error(i18n.global.t('pcl.tasks.emptyId'));
  return new Promise((resolve, reject) => {
    let settled = false, received = false;
    let unlisten: (() => void) | undefined;
    const finish = (snapshot: any, error?: Error) => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      unlisten?.();
      if (error) reject(error);
      else resolve(snapshot);
    };
    const timer = setTimeout(() => finish(null, new Error(i18n.global.t('pcl.tasks.timeout'))), timeoutMs);
    function update(snapshot: any, initial = false) {
      if (settled || snapshot?.taskId !== taskId) return;
      const done = snapshot.finished || ['succeeded', 'failed', 'cancelled', 'interrupted'].includes(String(snapshot.state || '').toLowerCase());
      if (initial && received && !done) return;
      received = true;
      onUpdate?.(snapshot);
      if (done) finish(snapshot);
    }
    async function listen() {
      unlisten = await launcher.onEvent(event => {
        if (event?.kind === 'task') update(event.task || event.data);
      });
      if (settled) { unlisten(); return; }
      // A task can already be terminal when the listener becomes ready.
      const result = await launcher.execute('neo.task.status', { taskId }).catch(() => null);
      if (result && result.ok !== false) update(result.data ?? result, true);
    }
    void listen().catch(error => finish(null, error instanceof Error ? error : new Error(String(error))));
  });
}

/** Replay the current task list and then receive pushed snapshots. */
export async function subscribeTaskSnapshots(
  onSnapshot: (snapshot: any) => void,
  taskId = '',
  signal?: AbortSignal,
): Promise<() => void> {
  const result = await launcher.execute<{ subscriptionId: string }>('neo.task.subscribe', taskId ? { taskId } : {});
  // Desktop returns ApiResult; adapters may already unwrap the payload.
  const subscriptionId = result.data?.subscriptionId ?? ('subscriptionId' in result ? String(result.subscriptionId) : '');
  if (result.ok === false || !subscriptionId) throw new Error(result.error || 'Missing task subscription');
  let closed = false;
  let unlisten: (() => void) | undefined;
  function release() {
    if (closed) return;
    closed = true;
    signal?.removeEventListener('abort', release);
    try { unlisten?.(); } finally {
      void launcher.execute('event.unsubscribe', { subscriptionId }).catch(() => {});
    }
  }
  if (signal?.aborted) { release(); return release; }
  signal?.addEventListener('abort', release, { once: true });
  try {
    unlisten = await launcher.onStream(batch => {
      if (closed || batch.subscriptionId !== subscriptionId) return;
      for (const event of batch.events || []) {
        if (!closed && event.kind === 'task.snapshot' && event.task) onSnapshot(event.task);
      }
    }, {
      subscriptionId,
      async recover() {
        const list = await launcher.execute<{ tasks: any[] }>('neo.task.list');
        if (!list.ok || !list.data?.tasks) throw new Error(list.error || 'Task refresh failed');
        for (const task of list.data.tasks) {
          if (!closed && (!taskId || task.taskId === taskId)) onSnapshot(task);
        }
      },
    });
    if (closed) unlisten();
    return release;
  } catch (error) {
    release();
    throw error;
  }
}
