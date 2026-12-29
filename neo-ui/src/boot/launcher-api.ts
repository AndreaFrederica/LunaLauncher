// SPDX-License-Identifier: MPL-2.0
import { invoke, isTauri } from '@tauri-apps/api/core';
import { listen } from '@tauri-apps/api/event';
import { revealItemInDir } from '@tauri-apps/plugin-opener';
import { i18n } from '../i18n';
import { createLunaClient } from '../client/core';
import { neoUiPreferences } from '../neo-ui-preferences';
import { getCurrentWebviewWindow } from '@tauri-apps/api/webviewWindow';
import type {
  ApiResult,
  HostTransport,
  LauncherInstance,
  LauncherProfile,
  LauncherSettingsEntry,
} from '../client/types';

export type { ApiResult, LauncherInstance, LauncherProfile, LauncherSettingsEntry } from '../client/types';

const transport: HostTransport = {
  invoke: (command, args) => invoke(command, args),
  listen: <T>(event: string, handler: (payload: T) => void) => listen<T>(event, payload => handler(payload.payload)),
};

const client = createLunaClient({
  transport,
  isDesktop: () => isTauri(),
  homeInstance: isTauri() && getCurrentWebviewWindow().label === 'main'
    ? () => neoUiPreferences.selectedInstanceId || '' : undefined,
  translate: key => i18n.global.t(key),
  onSlow: (operation, elapsed) => console.warn(`[launcher-api] slow ${operation}: ${Math.round(elapsed)} ms`),
});

function requireDesktop(): void {
  if (!isTauri()) throw new Error(i18n.global.t('neo.extra.webPreview'));
}

export const launcher = {
  ...client,

  async openPath(path: string): Promise<void> {
    requireDesktop();
    await revealItemInDir(path);
  },
  async openWebUiManager(): Promise<void> {
    requireDesktop();
    await invoke('webui_manager');
  },
  async openInstanceEditor(id: string, name = ''): Promise<void> {
    requireDesktop();
    await invoke('open_instance_editor', { id, name });
  },
  async openResourceDownload(instance: string, kind: string, name = ''): Promise<void> {
    requireDesktop();
    await invoke('open_resource_download', { instance, kind, name });
  },
  async getInstance(reference: string): Promise<ApiResult<LauncherInstance>> {
    return client.execute<LauncherInstance>('instance.get', { instance: reference });
  },
  async listInstances(): Promise<ApiResult<LauncherInstance[]>> {
    return client.execute<LauncherInstance[]>('instance.list');
  },
  async getLauncher(): Promise<ApiResult<LauncherProfile>> {
    return client.execute<LauncherProfile>('launcher.get');
  },
};

// Resolve old deep links once, before mounting an editor. A later list change
// must not retarget an open editor when a directory name is reused.
export async function resolveWindowInstance(id: string): Promise<string> {
  if (!id || !isTauri() || /^uuid:[0-9a-f]{32}$/.test(id)) return id;
  try {
    const result = await launcher.getInstance(id);
    if (result.ok && result.data) return result.data.reference || result.data.id || id;
  } catch { /* Older hosts can still open the original selector. */ }
  return id;
}

if (typeof window !== 'undefined') {
  (window as any).__lunaApiStats = () => launcher.getStats();
}
