// SPDX-License-Identifier: MPL-2.0
import type { ApiResult, LauncherInstance } from './types';

type InstanceIdentity = Pick<LauncherInstance, 'id' | 'reference' | 'legacyId'>;
type Payload = Record<string, any>;

// InstanceList accepts compact or hyphenated UUIDs. Bare UUID-looking directory
// names are still IDs first; only an explicit uuid: prefix bypasses that lookup.
function uuidKey(value: string): string {
  const uuid = value.replace(/^uuid:/i, '');
  if (!/^(?:[0-9a-f]{32}|[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12})$/i.test(uuid)) return '';
  return `uuid:${uuid.replace(/-/g, '').toLowerCase()}`;
}

/** Accept both wire rows and UI rows. Never guess by display name or invent a UUID. */
export function instanceKey(instances: readonly InstanceIdentity[], id: string | null | undefined): string {
  if (!id) return '';
  if (!/^uuid:/i.test(id)) {
    const item = instances.find(row => row.id === id || row.legacyId === id);
    if (item) return item.reference || item.id;
  }
  const uuid = uuidKey(id);
  return uuid && instances.some(row => (row.reference || row.id) === uuid) ? uuid : id;
}

export function normalizeInstance<T extends InstanceIdentity>(row: T): T {
  const id = row.reference || row.id;
  if (row.id === id && row.legacyId) return row;
  return { ...row, id, legacyId: row.legacyId || row.id };
}

/** Only learn identities from instance snapshots, never historical task records.
 * A full list replaces the aliases, so reusing a deleted directory is safe. */
export function createInstanceIdentity() {
  const aliases = new Map<string, string>();
  const key = (id: string) => {
    if (!/^uuid:/i.test(id) && aliases.has(id)) return aliases.get(id)!;
    const uuid = uuidKey(id);
    return uuid && aliases.has(uuid) ? uuid : id;
  };

  function snapshot(row: Payload, remember: boolean, partial = false) {
    if (!row?.id) return row;
    // A partial legacy response must not downgrade an identity learned from list.
    const known = partial && !row.reference && aliases.get(row.id);
    const item = normalizeInstance((known && known !== row.id ? { ...row, reference: known } : row) as LauncherInstance);
    if (remember && item.legacyId) {
      aliases.set(item.legacyId, item.id);
      aliases.set(item.id, item.id);
    }
    return item;
  }

  // Only rewrite instance selectors. In particular, `id`, resource IDs, paths,
  // names, and user-supplied values are not instance selectors.
  function parameters(operation: string, input: Payload): Payload {
    let output = input;
    for (const field of ['instance', 'targetInstance', 'sourceInstance']) {
      const value = input[field];
      if (typeof value !== 'string') continue;
      const canonical = key(value);
      if (canonical !== value) output = { ...output, [field]: canonical };
    }
    if (operation === 'api.batch' && Array.isArray(input.operations)) {
      output = { ...output, operations: input.operations.map((step: Payload) =>
        step?.parameters ? { ...step, parameters: parameters(step.operation, step.parameters) } : step) };
    } else if ((operation === 'neo.task.start' || operation === 'task.start') && input.parameters) {
      output = { ...output, parameters: parameters(input.operation, input.parameters) };
    }
    return output;
  }

  function event<T extends Payload>(input: T): T {
    if (!input || typeof input !== 'object') return input;
    let output: Payload = input;
    for (const [field, reference, legacy] of [
      ['instance', 'instanceReference', 'legacyInstance'],
      ['instanceId', 'instanceReference', 'legacyInstanceId'],
      ['createdInstanceId', 'createdInstanceReference', 'legacyCreatedInstanceId'],
    ]) {
      const value = input[field];
      if (typeof value !== 'string') continue;
      const id = input[reference] || key(value);
      if (id !== value) output = { ...output, [field]: id, [legacy]: input[legacy] || value };
    }
    return output as T;
  }

  function notification<T extends Payload>(input: T): T {
    let output = event(input);
    for (const field of ['task', 'data'] as const) {
      const nested = input[field];
      if (!nested) continue;
      const normalized = event(nested);
      if (normalized !== nested) output = { ...output, [field]: normalized };
    }
    if (Array.isArray(input.events)) output = { ...output, events: input.events.map(notification) };
    return output;
  }

  function result(operation: string, args: Payload, response: ApiResult<any>, remember = true): ApiResult<any> {
    const data = response?.data;
    if (!data) return response;
    if (operation === 'api.batch' && Array.isArray(data.results)) {
      const results = data.results.map((item: ApiResult, i: number) => {
        const step = args.operations?.[i];
        return step?.operation ? result(step.operation, step.parameters || {}, item, remember) : item;
      });
      return { ...response, data: { ...data, results } };
    }
    if (!response.ok) return response;
    if (operation === 'instance.list' && Array.isArray(data)) {
      if (remember) aliases.clear();
      return { ...response, data: data.map(row => snapshot(row, remember)) };
    }
    if (operation === 'instance.info' || operation === 'instance.get' ||
        (operation.startsWith('instance.') && data.id && data.reference))
      return { ...response, data: snapshot(data, remember, true) };
    if (operation === 'instance.icons' && Array.isArray(data.icons)) {
      const icons = data.icons.map((icon: Payload) => icon?.id
        ? { ...icon, id: icon.reference || key(icon.id), legacyId: icon.legacyId || icon.id } : icon);
      return { ...response, data: { ...data, icons } };
    }
    if (operation === 'event.poll') return { ...response, data: notification(data) };
    if (operation.startsWith('neo.task.') || operation.startsWith('task.')) {
      if (Array.isArray(data)) return { ...response, data: data.map(event) };
      if (Array.isArray(data.tasks)) return { ...response, data: { ...data, tasks: data.tasks.map(event) } };
      return { ...response, data: notification(data) };
    }
    if (operation.startsWith('instance.lock.') || data.instanceReference) return { ...response, data: event(data) };
    return response;
  }
  return { key, parameters, notification, result };
}
