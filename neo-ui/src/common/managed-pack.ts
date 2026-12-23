// SPDX-License-Identifier: MPL-2.0
import type { LauncherInstance } from '../client/types';

export interface ManagedPack {
  managed: boolean;
  type: 'modrinth' | 'flame';
  projectId: string;
  versionId: string;
  name: string;
  versionName: string;
  url: string;
}

export interface PackVersion {
  versionId: string;
  name: string;
  version: string;
  type: string;
  minecraftVersions?: string[];
  changelog?: string;
}

export function managedPackTarget(instance?: LauncherInstance, details?: LauncherInstance) {
  if (!instance) return '';
  const ref = instance.reference || instance.id;
  const info = (details?.reference || details?.id) === ref ? details : undefined;
  const managed = info?.managed ?? instance.managed;
  const type = typeof managed === 'object' ? managed.type : info?.managedType || instance.managedType;
  const enabled = typeof managed === 'object' ? managed.enabled : managed;
  return enabled && (type === 'flame' || type === 'modrinth') ? ref : '';
}

export function packVersionLabel(version: PackVersion) {
  const name = version.name || version.version || version.versionId;
  const game = version.minecraftVersions?.[0];
  return [name, version.version && !name.includes(version.version) && version.version,
    game && !name.includes(game) && game, version.type && '[' + version.type + ']'].filter(Boolean).join(' ');
}

export function currentPackVersion(pack: ManagedPack, version: PackVersion) {
  // A Modrinth archive's versionId may differ from the catalog entry.
  return (!!pack.versionId && version.versionId === pack.versionId) ||
    (pack.type === 'modrinth' && !!pack.versionName && version.name === pack.versionName);
}
