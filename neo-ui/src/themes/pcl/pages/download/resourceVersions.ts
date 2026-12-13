// SPDX-License-Identifier: MPL-2.0
type Execute = (operation: string, parameters: Record<string, unknown>) => Promise<any>;

export function versionRows(response: any): any[] {
  const rows = Array.isArray(response) ? response : response?.versions;
  if (!Array.isArray(rows)) return [];
  return rows.map(row => ({ ...row, versionId: String(row?.versionId || row?.id || '').trim() }))
    .filter(row => row.versionId);
}

export function compatibleChoice(rows: any[], preferred: string): string {
  return rows.some(row => row.versionId === preferred) ? preferred : rows[0]?.versionId || '';
}

// Only share in-flight work in one window. A later visit may see a newer release.
export function createVersionRequests(execute: Execute) {
  const pending = new Map<string, Promise<any[]>>();
  function load(params: Record<string, unknown>) {
    const key = JSON.stringify(params);
    const existing = pending.get(key);
    if (existing) return existing;
    const request = execute('resource.versions', params).then(versionRows).finally(() => {
      if (pending.get(key) === request) pending.delete(key);
    });
    pending.set(key, request);
    return request;
  }
  return { load, clear: () => pending.clear() };
}
