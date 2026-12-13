// SPDX-License-Identifier: MPL-2.0
import { onBeforeUnmount, ref, watch } from 'vue';
import { notifyResourceChanged, type ResourceChangedPayload } from './resource-events';

type Execute = (operation: string, parameters: Record<string, unknown>) => Promise<unknown>;
type Row = { id?: string | number; metadata?: unknown; lockUpdate?: boolean };

export function canLock(item: Row) {
  return !!item.metadata && !!String(item.id ?? '').trim();
}

export function matchesLock(event: ResourceChangedPayload, instance: string, kind: string) {
  return event.source === 'update-lock' && event.instanceId === instance && event.kind === kind;
}

export function useUpdateLock(instanceId: () => string, resourceKind: () => string, execute: Execute) {
  const locking = ref(false);
  const lockError = ref('');
  let generation = 0;
  function resetLock() {
    generation++;
    locking.value = false;
    lockError.value = '';
  }
  watch([instanceId, resourceKind], resetLock, { flush: 'sync' });
  onBeforeUnmount(resetLock);

  async function setLock(rows: Row[], locked: boolean) {
    if (locking.value) return;
    const instance = instanceId(), kind = resourceKind(), token = generation;
    const ids = new Set(rows.filter(row => canLock(row) && !!row.lockUpdate !== locked).map(row => String(row.id)));
    if (!instance || !ids.size) return;
    locking.value = true;
    lockError.value = '';
    const failures: string[] = [];
    let changed = false;
    try {
      for (const resource of ids) {
        if (token !== generation) break;
        try {
          await execute('resource.set-update-lock', { instance, kind, resource, locked });
          changed = true;
          if (token === generation) {
            for (const row of rows) if (String(row.id) === resource) row.lockUpdate = locked;
          }
        } catch (e) {
          failures.push(`${resource}: ${e instanceof Error ? e.message : String(e)}`);
        }
      }
      // Even a detached view may have completed a write to its original instance.
      if (changed) await notifyResourceChanged({ instanceId: instance, kind, source: 'update-lock' });
    } finally {
      if (token === generation) {
        lockError.value = failures.join('\n');
        locking.value = false;
      }
    }
  }
  return { locking, lockError, resetLock, setLock };
}
