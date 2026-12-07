import { convertFileSrc, invoke } from '@tauri-apps/api/core';

export type AppearanceMediaKind = 'backgrounds' | 'music';

let root = '';

export async function initializeAppearanceMedia() {
  root = await invoke<string>('appearance_media_root');
}

export function appearanceMediaUrl(kind: AppearanceMediaKind, name: string): string {
  if (!root || !name || /[\\/:]/.test(name)) return '';
  return convertFileSrc(`${root}/${kind}/${name}`);
}

export function listAppearanceMedia(kind: AppearanceMediaKind) {
  return invoke<string[]>('list_appearance_media', { kind });
}

export function importAppearanceMedia(kind: AppearanceMediaKind) {
  return invoke<string | null>('import_appearance_media', { kind });
}

export function removeAppearanceMedia(kind: AppearanceMediaKind, name: string) {
  return invoke<void>('remove_appearance_media', { kind, name });
}

export async function migrateAppearanceMedia(kind: AppearanceMediaKind, name: string, blob: Blob) {
  return invoke<string>('migrate_appearance_media', await blob.arrayBuffer(), {
    headers: {
      'x-luna-media-kind': kind,
      'x-luna-media-name': JSON.stringify(name).replace(/[^\x20-\x7e]/g, char =>
        '\\u' + char.charCodeAt(0).toString(16).padStart(4, '0')),
    },
  });
}
