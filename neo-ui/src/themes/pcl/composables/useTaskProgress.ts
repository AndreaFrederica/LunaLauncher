import { i18n } from '../../../i18n';

/** Shared presentation of legacy and Neo task snapshots. Units come from the backend. */
export function taskState(item: any): string {
  const state = String(item?.state || '').toLowerCase();
  const aliases: Record<string, string> = { active: 'running', 'in-progress': 'running', in_progress: 'running',
    queued: 'waiting', pending: 'waiting', inactive: 'waiting', created: 'waiting',
    success: 'succeeded', done: 'succeeded', completed: 'succeeded', complete: 'succeeded',
    error: 'failed', canceled: 'cancelled', aborted: 'cancelled' };
  if (state) return aliases[state] || state;
  if (item?.finished) return item.successful === false ? 'failed' : item.successful === true ? 'succeeded' : 'finished';
  return item?.running === true ? 'running' : 'waiting';
}
const number = (value: unknown): number => Number.isFinite(Number(value)) ? Math.max(0, Number(value)) : 0;
export const taskItemCurrent = (item: any): number => number(item?.current ?? item?.progress);
export const taskItemTotal = (item: any): number => number(item?.total ?? item?.totalProgress);
export const isTaskItemFinished = (item: any): boolean => Boolean(item?.finished) ||
  ['succeeded', 'failed', 'cancelled', 'interrupted', 'finished', 'skipped'].includes(taskState(item));
export const isTaskItemActive = (item: any): boolean => !isTaskItemFinished(item) && taskState(item) === 'running';
export const isTaskItemWaiting = (item: any): boolean => !isTaskItemFinished(item) && taskState(item) === 'waiting';
export const taskItemLabel = (item: any): string => String(item?.source?.fileName || item?.label || item?.name || item?.status || item?.details || item?.type || i18n.global.t('tasks.title'));
export const taskItemIsBytes = (item: any): boolean => item?.progressUnit === 'bytes' || item?.source?.kind === 'download';

// Use the actual attempt, never the configured downloader or the task's name.
export function taskTransferLabel(row: any): string {
  const { engine, route, activeChunks } = row?.transfer ?? {};
  if (!engine) return '';
  const t = i18n.global.t;
  const fallback = /^(\.NET|aria2)-(load|bridge|start|submit|batch|stall)$/.exec(route);
  if (fallback) return [fallback[1], '→', engine, '·', t('transfer.' + fallback[2])].join(' ');
  if (engine === 'cache') return t('transfer.hit');
  const parts = [engine];
  if (['metadata', 'gateway', 'revalidate', 'forced', 'buffered', 'batch', 'stall', 'load', 'start'].includes(route))
    parts.push(t('transfer.' + route));
  if (isTaskItemActive(row) && Number.isInteger(activeChunks))
    parts.push(t('transfer.chunks', { count: activeChunks }));
  return parts.join(' · ');
}

export function taskTransferSummary(task: any): string {
  const counts = task?.summary?.activeEngines ?? {};
  if (!task?.summary?.activeEngines) {
    for (const row of flattenTaskItems(task)) {
      const engine = row.transfer?.engine;
      if (row.showDownloadEngine && engine && engine !== 'cache' && isTaskItemActive(row))
        counts[engine] = (counts[engine] || 0) + 1;
    }
  }
  return Object.entries(counts).map(([engine, count]) => engine + ' × ' + count).join(' · ');
}

export function downloadLabel(row: any): string {
  const engine = row?.showDownloadEngine && taskTransferLabel(row);
  return engine ? '[' + engine + '] ' + taskItemLabel(row) : taskItemLabel(row);
}

/** File counts are separate from metadata requests and internal wrapper tasks. */
export function taskDownloadStats(task: any, inputRows?: any[]) {
  const rows = (inputRows || flattenTaskItems(task)).filter(row => taskItemIsBytes(row) && row?.source?.kind !== 'metadata');
  const summary = task?.summary?.downloads;
  const total = summary ? number(summary.total) : rows.length;
  const completed = summary ? number(summary.succeeded) : rows.filter(row => taskState(row) === 'succeeded').length;
  const failed = summary ? number(summary.failed) : rows.filter(row => taskState(row) === 'failed').length;
  const active = summary ? number(summary.running) : rows.filter(isTaskItemActive).length;
  const waiting = summary ? number(summary.waiting) : rows.filter(isTaskItemWaiting).length;
  return { total, completed, failed, active, waiting, percent: total > 0 ? Math.round(completed / total * 100) : null };
}

/** Prefer children to duplicated step summaries, and never deduplicate by a display name. */
export function flattenTaskItems(input: any): any[] {
  const rows = new Map<string, any>();
  const children = (item: any): any[] => Array.isArray(item?.children) && item.children.length
    ? item.children : Array.isArray(item?.steps) ? item.steps : [];
  const visit = (item: any, path: string) => {
    if (!item || typeof item !== 'object') return;
    const nested = children(item);
    if (nested.length) { nested.forEach((child, i) => visit(child, `${path}.${i}`)); return; }
    const id = String(item.id || item.taskId || path);
    rows.set(id, { ...item, id });
  };
  (Array.isArray(input) ? input : children(input)).forEach((item, i) => visit(item, String(i)));
  return [...rows.values()];
}

/**
 * Compare the fields rendered by task child lists. Backends may return a new
 * JSON object for every status poll; unchanged rows should keep their array
 * and DOM identity so scroll position and focus remain stable.
 */
export function taskRowsEqual(previous: any, next: any): boolean {
  const a = Array.isArray(previous) ? previous : [];
  const b = Array.isArray(next) ? next : [];
  if (a.length !== b.length) return false;
  const fields = ['id', 'label', 'state', 'current', 'total', 'progressUnit', 'status', 'details', 'transferRate', 'finished'];
  return a.every((row, index) => fields.every(field => row?.[field] === b[index]?.[field]) &&
    JSON.stringify(row?.transfer?.segments) === JSON.stringify(b[index]?.transfer?.segments) &&
    row?.showDownloadEngine === b[index]?.showDownloadEngine && ['engine', 'route', 'activeChunks'].every(field => row?.transfer?.[field] === b[index]?.transfer?.[field]) &&
    ['kind', 'fileName', 'url', 'requestUrl', 'requestStartedAt'].every(field => row?.source?.[field] === b[index]?.source?.[field]));
}
export function taskActiveItems(input: any, limit = 8): any[] {
  const rows = flattenTaskItems(input);
  return [...rows.filter(isTaskItemActive), ...rows.filter(row => taskState(row) === 'failed'),
    ...rows.filter(isTaskItemWaiting)].slice(0, limit);
}
export function taskItemPercent(item: any): number | null {
  if (taskState(item) === 'succeeded') return 100;
  const total = taskItemTotal(item);
  return total > 0 ? Math.min(100, taskItemCurrent(item) / total * 100) : null;
}
export function formatTaskSize(value: unknown): string {
  let bytes = number(value), index = 0;
  const units = ['B', 'KiB', 'MiB', 'GiB', 'TiB'];
  while (bytes >= 1024 && index < units.length - 1) { bytes /= 1024; index++; }
  return `${bytes.toFixed(index ? 1 : 0)} ${units[index]}`;
}
export const formatTaskRate = (value: unknown): string => number(value) > 0 ? `${formatTaskSize(value)}/s` : '';
const states: Record<string, string> = { succeeded: i18n.global.t('tasks.states.succeeded'), failed: i18n.global.t('tasks.states.failed'), cancelled: i18n.global.t('tasks.states.cancelled'), interrupted: i18n.global.t('tasks.states.interrupted'), waiting: i18n.global.t('tasks.waiting'), running: i18n.global.t('tasks.states.running'), finished: i18n.global.t('pcl.tasks.finished') };
export function taskItemProgressText(item: any): string {
  const state = taskState(item);
  if (state !== 'running') return states[state] || state;
  const total = taskItemTotal(item), current = taskItemCurrent(item);
  if (taskItemIsBytes(item)) return total > 0 ? `${formatTaskSize(current)} / ${formatTaskSize(total)}` : `${formatTaskSize(current)} / ${i18n.global.t('pcl.tasks.unknownSize')}`;
  if (item?.progressUnit === 'files') return total > 0
    ? `${current} / ${total} · ${Math.round(Math.min(1, current / total) * 100)}%`
    : `${current} · ${i18n.global.t('tasks.states.running')}`;
  return total > 0 ? `${Math.round(Math.min(1, current / total) * 100)}%` : i18n.global.t('tasks.states.running');
}
export function taskProgressStats(task: any, inputRows?: any[]) {
  const rows = inputRows || flattenTaskItems(task);
  const authoritative = task?.summary && typeof task.summary.total === 'number' ? task.summary : null;
  const completed = authoritative ? number(authoritative.succeeded) : rows.filter(row => taskState(row) === 'succeeded').length;
  const failed = authoritative ? number(authoritative.failed) : rows.filter(row => taskState(row) === 'failed').length;
  const cancelled = authoritative ? number(authoritative.cancelled) : rows.filter(row => ['cancelled', 'interrupted'].includes(taskState(row))).length;
  const active = authoritative ? number(authoritative.running) : rows.filter(isTaskItemActive).length;
  const waiting = authoritative ? number(authoritative.waiting) : rows.filter(isTaskItemWaiting).length;
  const itemCount = authoritative ? number(authoritative.total) : rows.length;
  const byteRows = rows.filter(taskItemIsBytes);
  const currentBytes = authoritative ? number(authoritative.currentBytes) : byteRows.reduce((sum, row) => sum + taskItemCurrent(row), 0);
  const totalBytes = authoritative ? number(authoritative.totalBytes) : byteRows.reduce((sum, row) => sum + taskItemTotal(row), 0);
  const unknownByteTotals = authoritative ? number(authoritative.unknownByteTotals) : byteRows.filter(row => !taskItemTotal(row)).length;
  const hasBytes = authoritative ? Boolean(authoritative.hasBytes) : byteRows.length > 0;
  // Match Qt ProgressDialog: the root's progress describes the whole current
  // stage. A bounded visible list is never a replacement denominator.
  const total = taskItemTotal(task), current = taskItemCurrent(task);
  const percent = taskState(task) === 'succeeded' ? 100 : total > 0 ? Math.min(100, current / total * 100) : null;
  const byteSummary = hasBytes ? `${formatTaskSize(currentBytes)} / ${unknownByteTotals ? i18n.global.t('pcl.tasks.unknownTotal') : formatTaskSize(totalBytes)}` : '';
  let summary = itemCount ? i18n.global.t('pcl.tasks.summary', { completed, total: itemCount, suffix: authoritative || !task?.childrenTruncated ? '' : i18n.global.t('pcl.tasks.displayed') }) : i18n.global.t('tasks.waiting');
  if (failed) summary += ` · ${i18n.global.t('tasks.states.failed')} ${failed}`;
  if (cancelled) summary += ` · ${i18n.global.t('tasks.states.cancelled')} ${cancelled}`;
  return { percent, current, total, completed, failed, cancelled, active, waiting, itemCount,
    currentBytes, totalBytes, unknownByteTotals, hasBytes, byteSummary, summary };
}
