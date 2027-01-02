import { computed, reactive, watch } from 'vue';
import { defineStore } from 'pinia';
import { listen, type UnlistenFn } from '@tauri-apps/api/event';
import { invoke, isTauri } from '@tauri-apps/api/core';
import { getCurrentWebviewWindow } from '@tauri-apps/api/webviewWindow';
import { i18n } from './i18n';
import { recordRuntimeDebug } from './common/runtime/runtime-debug';
import { appearanceMediaUrl, initializeAppearanceMedia, migrateAppearanceMedia } from './appearance-media';

export type NeoTheme = 'dark' | 'light' | 'system';
export type NeoDensity = 'comfortable' | 'compact';
export type NeoBackground = 'solid' | 'gradient';
export type NeoShell = 'neo' | 'pcl' | 'hmcl3' | 'melody' | 'endfield';
export type PclFont = 'system' | 'yahei' | 'dengxian' | 'simsun';
export type PclStylePreset = 'luna-neo' | 'pcl';
export type PclLoadingAnimation = 'luna-spinner' | 'pcl-pickaxe' | 'pcl-bar';

export interface PclHomeCard {
  id: string;
  title: string;
  content: string;
}

// SPDX-License-Identifier: MPL-2.0
export interface NeoUiPreferences {
  shell: NeoShell;
  theme: NeoTheme;
  accent: string;
  density: NeoDensity;
  background: NeoBackground;
  animations: boolean;
  debugMode: boolean;
  globalModpackDrop: boolean;
  instanceFolders: string[];
  /** Font stack used by the PCL-inspired shell only. */
  pclFont: PclFont;
  /** Selected sub-preset inside the PCL Style theme. */
  pclStylePreset: PclStylePreset;
  /** Base font size in px for the PCL shell. */
  pclBaseFontSize: number;
  /** Loading indicator used by PCL Style pages and dialogs. */
  pclLoadingAnimation: PclLoadingAnimation;
  /** Refresh remote resource catalogs when their page is opened. */
  pclAutoRefreshOnPageOpen: boolean;
  /** PCL launch-page navigation layout. */
  /** Shared width of PCL page navigation columns, in CSS pixels. */
  pclPageNavWidth: number;
  pclNavLayout: 'pcl' | 'mmc-classic';
  androidBottomNavigation: boolean;
  androidBottomLaunch: boolean;
  pclVerticalNavigation: boolean;
  pclMainNavigationText: boolean;
  pclClassicSide: 'left' | 'right';
  pclClassicIconSize: number;
  /** Enable the PCL launch-page transition and launching panel animation. */
  pclLaunchAnimation: boolean;
  /** Optional floating quick-action buttons on the PCL launch page. */
  pclFloatTasks: boolean;
  pclFloatLog: boolean;
  pclFloatRefresh: boolean;
  pclFloatMusic: boolean;
  /** Open an independent editor window even for the currently selected instance. */
  pclEditCurrentInWindow: boolean;
  /** Clear accumulated launch console output when a new launch starts. */
  pclClearLaunchLogOnStart: boolean;
  /** Keep startup log views pinned to the newest output. */
  pclLaunchLogAutoScroll: boolean;
  pclTitleLogo: boolean;
  pclTitleBadge: boolean;
  pclTitleVersion: boolean;
  /** Show a Luna provenance badge when Luna only added its own metadata. */
  pclShowLunaBadge: boolean;
  /** Show the Luna mark before the PCL title-bar brand. */
  pclTitleIcon: boolean;
  /** Custom text shown in the launcher title bar. */
  pclTitleText: string;
  /** Accent color for the PCL shell (buttons, links, selected rows). */
  pclAccentColor: string;
  /** Accent color for the HMCL 3 Style shell (top app bar, primary actions). */
  hmcl3AccentColor: string;
  /** Show quick overview cards on the HMCL 3 home canvas. */
  hmcl3HomeCardsVisible: boolean;
  /** Show current instance's server list at the bottom of HMCL 3's left sidebar. */
  hmcl3SidebarServers: boolean;
  /** Independent home card order for the HMCL 3 theme. */
  hmcl3HomeCardOrder: string[];
  /** Show per-instance playtime in home, instance list, and instance overview. */
  showInstancePlaytime: boolean;
  /** Show aggregated total playtime across all instances. */
  showTotalPlaytime: boolean;
  /** Format playtime in cumulative hours instead of converting >=24h into days. */
  showPlaytimeWithoutDays: boolean;
  /** Legacy data URL, also used by the browser preview. */
  pclBackgroundImage: string;
  pclBackgroundImageName: string;
  pclBackgroundImageFile: string;
  /** 0..1 opacity of the background image. */
  pclBackgroundOpacity: number;
  /** Background music stored in IndexedDB; localStorage only keeps metadata. */
  pclBackgroundMusicName: string;
  pclBackgroundMusicFile: string;
  pclBackgroundMusicVolume: number;
  pclBackgroundMusicEnabled: boolean;
  /** Custom cards shown at the top of the PCL launch page. */
  pclHomeCards: PclHomeCard[];
  /** Optional PCL launch-page widgets. */
  pclHomeShowInstances: boolean;
  pclHomeShowServers: boolean;
  pclHomeSwitchOnQuickLaunch: boolean;
  pclHomeInstanceLayout: 'grid' | 'list';
  pclHomeInstanceColumns: number | 'auto';
  pclHomeInstanceRows: number;
  pclHomeInstanceWidth: number;
  pclHomeInstanceFontSize: number;
  pclHomeInstanceShowSubtitle: boolean;
  pclHomeInstanceTextPosition: 'beside' | 'below';
  pclHomeInstanceGrouping: 'flat' | 'grouped';
  pclHomeInstanceSort: 'manual' | 'name' | 'version';
  pclHomeInstanceOrder: string[];
  /** Group identifiers collapsed in the PCL instance lists. */
  pclHomeInstanceCollapsedGroups: string[];
  pclHomeCardOrder: string[];
  /** The last instance selected in the classic launcher shell. */
  selectedInstanceId: string;
}

const storageKey = 'luna-neo-ui.preferences';
const defaults: NeoUiPreferences = {
  // The PCL-CE inspired shell is now the default appearance.
  shell: 'pcl',
  theme: 'dark',
  accent: '#818cf8',
  density: 'comfortable',
  background: 'gradient',
  animations: true,
  debugMode: false,
  globalModpackDrop: true,
  instanceFolders: [],
  pclFont: 'system',
  // PCL Style is the shell; its initial visual preset follows Luna Neo.
  // Users can still switch to the classic PCL preset in personalization.
  pclStylePreset: 'luna-neo',
  pclLoadingAnimation: 'luna-spinner',
  pclAutoRefreshOnPageOpen: true,
  pclBaseFontSize: 14,
  pclPageNavWidth: 220,
  pclNavLayout: 'mmc-classic',
  androidBottomNavigation: true,
  androidBottomLaunch: true,
  pclVerticalNavigation: false,
  pclMainNavigationText: true,
  pclClassicSide: 'right',
  pclClassicIconSize: 96,
  pclLaunchAnimation: false,
  pclFloatTasks: false,
  pclFloatLog: false,
  pclFloatRefresh: false,
  pclFloatMusic: false,
  pclEditCurrentInWindow: true,
  pclClearLaunchLogOnStart: true,
  pclLaunchLogAutoScroll: true,
  pclTitleLogo: true,
  pclTitleBadge: true,
  pclTitleVersion: true,
  // A Luna-only sidecar is launcher metadata, so keep the instance list quiet
  // unless the user explicitly wants to see that provenance.
  pclShowLunaBadge: false,
  pclTitleIcon: true,
  pclTitleText: 'LunaLauncher',
  pclAccentColor: '#d65c9a',
  hmcl3AccentColor: '#5c6bc0',
  hmcl3HomeCardsVisible: true,
  hmcl3SidebarServers: true,
  hmcl3HomeCardOrder: ['instances', 'servers', 'log', 'custom:welcome', 'hint'],
  showInstancePlaytime: true,
  showTotalPlaytime: true,
  showPlaytimeWithoutDays: false,
  pclBackgroundImage: '',
  pclBackgroundImageName: '',
  pclBackgroundImageFile: '',
  pclBackgroundOpacity: 0.45,
  pclBackgroundMusicName: '',
  pclBackgroundMusicFile: '',
  pclBackgroundMusicVolume: 0.35,
  pclBackgroundMusicEnabled: false,
  pclHomeCards: [
    { id: 'welcome', title: i18n.global.t('neo.extra.welcomeTitle'), content: i18n.global.t('neo.extra.welcomeContent') },
  ],
  pclHomeShowInstances: true,
  pclHomeShowServers: true,
  pclHomeSwitchOnQuickLaunch: false,
  pclHomeInstanceLayout: 'grid',
  pclHomeInstanceColumns: 'auto',
  pclHomeInstanceRows: 4,
  pclHomeInstanceWidth: 100,
  pclHomeInstanceFontSize: 14,
  pclHomeInstanceShowSubtitle: true,
  pclHomeInstanceTextPosition: 'below',
  pclHomeInstanceGrouping: 'grouped',
  pclHomeInstanceSort: 'name',
  pclHomeInstanceOrder: [],
  pclHomeInstanceCollapsedGroups: [],
  pclHomeCardOrder: ['instances', 'log', 'hint', 'custom:welcome', 'servers'],
  selectedInstanceId: '',
};

export const pclStylePresetLabels: Record<PclStylePreset, string> = {
  'luna-neo': 'Luna Neo',
  pcl: 'PCL',
};

const PCL_STYLE_PRESETS: Record<PclStylePreset, Partial<NeoUiPreferences>> = {
  'luna-neo': {
    pclLoadingAnimation: 'luna-spinner',
    pclAutoRefreshOnPageOpen: true,
    pclFont: 'system',
    pclBaseFontSize: 14,
    pclNavLayout: 'mmc-classic',
    pclVerticalNavigation: false,
    pclMainNavigationText: true,
    pclClassicSide: 'right',
    pclClassicIconSize: 96,
    pclLaunchAnimation: false,
    pclLaunchLogAutoScroll: true,
      pclFloatTasks: false,
    pclFloatLog: false,
    pclFloatRefresh: false,
    pclFloatMusic: false,
    pclTitleLogo: true,
    pclTitleBadge: true,
    pclTitleIcon: true,
    pclAccentColor: '#d65c9a',
    pclHomeShowInstances: true,
    pclHomeShowServers: true,
    pclHomeSwitchOnQuickLaunch: false,
    pclHomeInstanceLayout: 'grid',
    pclHomeInstanceColumns: 'auto',
    pclHomeInstanceRows: 4,
    pclHomeInstanceWidth: 100,
    pclHomeInstanceFontSize: 14,
    pclHomeInstanceShowSubtitle: true,
    pclHomeInstanceTextPosition: 'below',
    pclHomeInstanceGrouping: 'grouped',
    pclHomeInstanceSort: 'name',
    pclHomeCardOrder: ['instances', 'log', 'hint', 'custom:welcome', 'servers'],
  },
  pcl: {
    pclLoadingAnimation: 'pcl-pickaxe',
    pclAutoRefreshOnPageOpen: true,
    pclFont: 'system',
    pclBaseFontSize: 13,
    pclNavLayout: 'pcl',
    pclVerticalNavigation: false,
    pclMainNavigationText: true,
    pclClassicSide: 'right',
    pclClassicIconSize: 96,
    pclLaunchAnimation: true,
    pclLaunchLogAutoScroll: true,
    pclFloatTasks: true,
    pclFloatLog: true,
    pclFloatRefresh: true,
    pclFloatMusic: true,
    pclTitleLogo: true,
    pclTitleBadge: true,
    pclTitleIcon: true,
    pclAccentColor: '#2a80e3',
    pclHomeShowInstances: false,
    pclHomeShowServers: false,
    pclHomeSwitchOnQuickLaunch: false,
    pclHomeInstanceLayout: 'grid',
    pclHomeInstanceColumns: 2,
    pclHomeInstanceRows: 4,
    pclHomeInstanceWidth: 100,
    pclHomeInstanceFontSize: 13,
    pclHomeInstanceShowSubtitle: true,
    pclHomeInstanceTextPosition: 'beside',
    pclHomeInstanceGrouping: 'flat',
    pclHomeInstanceSort: 'manual',
    pclHomeCardOrder: ['hint', 'custom:welcome', 'log', 'instances', 'servers'],
  },
};

export function applyPclStylePreset(preset: PclStylePreset) {
  const values = PCL_STYLE_PRESETS[preset];
  if (!values) return;
  Object.assign(neoUiPreferences, values, { pclStylePreset: preset });
  persistNeoUiPreferences();
}

const pclFontStacks: Record<PclFont, string> = {
  system: '"Segoe UI", "Microsoft YaHei UI", "Microsoft YaHei", "PCL English", sans-serif',
  yahei: '"Microsoft YaHei UI", "Microsoft YaHei", "Segoe UI", sans-serif',
  dengxian: '"DengXian", "Microsoft YaHei UI", "Segoe UI", sans-serif',
  simsun: 'SimSun, "Songti SC", "Microsoft YaHei", serif',
};

function normalizeLoaded(value: any): NeoUiPreferences {
    const merged = { ...defaults, ...(value && typeof value === 'object' ? value : {}) };
    merged.debugMode = merged.debugMode === true;
    merged.globalModpackDrop = merged.globalModpackDrop !== false;
    merged.instanceFolders = Array.isArray(merged.instanceFolders)
      ? [...new Set(merged.instanceFolders.filter((item): item is string => typeof item === 'string').map(item => item.trim()).filter(Boolean))]
      : [];
    const pageNavWidth = Number(merged.pclPageNavWidth);
    merged.pclPageNavWidth = Number.isFinite(pageNavWidth)
      ? Math.max(140, Math.min(360, Math.round(pageNavWidth)))
      : defaults.pclPageNavWidth;
    if (!['luna-spinner', 'pcl-pickaxe', 'pcl-bar'].includes(merged.pclLoadingAnimation)) {
      merged.pclLoadingAnimation = defaults.pclLoadingAnimation;
    }
    if (typeof merged.pclAutoRefreshOnPageOpen !== 'boolean') {
      merged.pclAutoRefreshOnPageOpen = defaults.pclAutoRefreshOnPageOpen;
    }
    if (typeof merged.pclLaunchLogAutoScroll !== 'boolean') {
      merged.pclLaunchLogAutoScroll = defaults.pclLaunchLogAutoScroll;
    }
    if (typeof merged.pclMainNavigationText !== 'boolean') {
      merged.pclMainNavigationText = defaults.pclMainNavigationText;
    }
    merged.androidBottomNavigation = merged.androidBottomNavigation !== false;
    merged.androidBottomLaunch = merged.androidBottomLaunch !== false;
    if (typeof merged.pclVerticalNavigation !== 'boolean') {
      merged.pclVerticalNavigation = defaults.pclVerticalNavigation;
    }
    if (typeof merged.pclTitleIcon !== 'boolean') {
      merged.pclTitleIcon = defaults.pclTitleIcon;
    }
    if (typeof merged.pclTitleVersion !== 'boolean') {
      merged.pclTitleVersion = defaults.pclTitleVersion;
    }

    if (typeof merged.pclHomeInstanceShowSubtitle !== 'boolean') {
      merged.pclHomeInstanceShowSubtitle = defaults.pclHomeInstanceShowSubtitle;
    }
    if (typeof merged.hmcl3HomeCardsVisible !== 'boolean') {
      merged.hmcl3HomeCardsVisible = defaults.hmcl3HomeCardsVisible;
    }
    if (typeof merged.hmcl3SidebarServers !== 'boolean') {
      merged.hmcl3SidebarServers = defaults.hmcl3SidebarServers;
    }
    if (typeof merged.showInstancePlaytime !== 'boolean') {
      merged.showInstancePlaytime = defaults.showInstancePlaytime;
    }
    if (typeof merged.showTotalPlaytime !== 'boolean') {
      merged.showTotalPlaytime = defaults.showTotalPlaytime;
    }
    if (typeof merged.showPlaytimeWithoutDays !== 'boolean') {
      merged.showPlaytimeWithoutDays = defaults.showPlaytimeWithoutDays;
    }
    merged.hmcl3HomeCardOrder = Array.isArray(merged.hmcl3HomeCardOrder)
      ? merged.hmcl3HomeCardOrder.map(String).filter(Boolean)
      : [...defaults.hmcl3HomeCardOrder];
    if (typeof merged.hmcl3AccentColor !== 'string' || !/^#?[0-9a-f]{6}$/i.test(merged.hmcl3AccentColor.trim())) {
      merged.hmcl3AccentColor = defaults.hmcl3AccentColor;
    }

    merged.pclHomeCardOrder = Array.isArray(merged.pclHomeCardOrder)
      ? merged.pclHomeCardOrder.map(String).filter(Boolean)
      : ['hint', 'log', 'instances', 'servers'];
    merged.pclHomeInstanceOrder = Array.isArray(merged.pclHomeInstanceOrder)
      ? merged.pclHomeInstanceOrder.map(String).filter(Boolean)
      : [];
    merged.pclHomeInstanceCollapsedGroups = Array.isArray(merged.pclHomeInstanceCollapsedGroups)
      ? [...new Set(merged.pclHomeInstanceCollapsedGroups.map(String).filter(Boolean))]
      : [];
    merged.pclHomeCards = Array.isArray(merged.pclHomeCards)
      ? merged.pclHomeCards.filter((card: any) => card && typeof card === 'object').map((card: any) => ({
        id: String(card.id || `${Date.now()}-${Math.random().toString(36).slice(2, 7)}`),
        title: String(card.title || ''),
        content: String(card.content || ''),
      }))
      : [];
    return merged;
}

function samePreferenceValue(left: unknown, right: unknown): boolean {
  if (Object.is(left, right)) return true;
  if (left === null || right === null || typeof left !== 'object' || typeof right !== 'object') return false;
  try { return JSON.stringify(left) === JSON.stringify(right); } catch { return false; }
}

/** Apply a cross-window snapshot without writing unchanged fields into Vue's
 * reactive graph. Components that do not use a changed preference therefore
 * receive no update at all. */
function patchPreferences(value: Partial<NeoUiPreferences>) {
  const next = normalizeLoaded(value);
  const changed: string[] = [];
  for (const key of Object.keys(next) as (keyof NeoUiPreferences)[]) {
    if (samePreferenceValue(neoUiPreferences[key], next[key])) continue;
    (neoUiPreferences[key] as any) = next[key] as any;
    changed.push(key);
  }
  if (changed.length) recordRuntimeDebug('store', 'neo-ui-preferences', 'preference snapshot patched', { fields: changed });
  return changed.length > 0;
}

function load(): NeoUiPreferences {
  if (typeof localStorage === 'undefined') return { ...defaults };
  try { return normalizeLoaded(JSON.parse(localStorage.getItem(storageKey) || '{}')); }
  catch { return { ...defaults }; }
}

function mirrorPreferencesCache(value: NeoUiPreferences) {
  if (typeof localStorage === 'undefined') return;
  try {
    // Avoid storing huge inline data URLs in localStorage while keeping theme/shell/accent instant.
    const cacheable = { ...value, pclBackgroundImage: value.pclBackgroundImage.length > 2048 ? '' : value.pclBackgroundImage };
    localStorage.setItem(storageKey, JSON.stringify(cacheable));
  } catch { /* Ignore storage quota or private mode failures. */ }
}

export const neoUiPreferences = reactive<NeoUiPreferences>(load());
const snapshotPreferences = (): NeoUiPreferences => JSON.parse(JSON.stringify(neoUiPreferences));
let syncedPreferences = snapshotPreferences();
let pendingSave = Promise.resolve();
let preferenceWriteId = 0;
const pendingFields = new Map<string, number>();
let hydrated = !isTauri();
let applyingRemote = false;
let bridgePromise: Promise<void> | undefined;
let bridgeUnlisten: UnlistenFn | undefined;

function startNeoPreferencesBridge() {
  if (bridgePromise) return bridgePromise;
  if (!isTauri()) {
    window.addEventListener('storage', event => {
      if (event.key !== storageKey || !event.newValue) return;
      applyingRemote = true;
      try {
        patchPreferences(JSON.parse(event.newValue));
        syncedPreferences = snapshotPreferences();
      }
      catch { /* Ignore malformed browser preview state. */ }
      finally { queueMicrotask(() => { applyingRemote = false; }); }
    });
    bridgePromise = Promise.resolve();
    return bridgePromise;
  }
  const windowLabel = getCurrentWebviewWindow().label;
  bridgePromise = listen<{
    source: string;
    writeId: number | null;
    preferences: Partial<NeoUiPreferences>;
  }>('neo-ui-preferences-changed', event => {
    const { source, writeId, preferences } = event.payload;
    if (source === windowLabel && writeId !== null) {
      for (const key of Object.keys(preferences)) {
        if (pendingFields.get(key) === writeId) pendingFields.delete(key);
      }
      return;
    }
    persistNeoUiPreferences();
    const changes = Object.fromEntries(Object.entries(preferences).filter(([key]) => !pendingFields.has(key)));
    applyingRemote = true;
    patchPreferences({ ...neoUiPreferences, ...changes });
    syncedPreferences = snapshotPreferences();
    queueMicrotask(() => { applyingRemote = false; });
  }).then(unlisten => { bridgeUnlisten = unlisten; }).catch(error => { console.error('Unable to bridge Neo UI preferences', error); });
  return bridgePromise;
}

export async function hydrateNeoUiPreferences() {
  if (hydrated) { startNeoPreferencesBridge(); return; }
  try {
    const stored = await invoke<Partial<NeoUiPreferences> | null>('get_neo_ui_preferences');
    if (stored) patchPreferences(stored);
  } catch (error) { console.error('Unable to load Neo UI preferences', error); }
  syncedPreferences = snapshotPreferences();
  mirrorPreferencesCache(syncedPreferences);
  hydrated = true;
  startNeoPreferencesBridge();
  try {
    await initializeAppearanceMedia();
    const legacyImage = neoUiPreferences.pclBackgroundImage;
    if (!neoUiPreferences.pclBackgroundImageFile && legacyImage.startsWith('data:image/')) {
      const blob = await (await fetch(legacyImage)).blob();
      const extension = ({ 'image/jpeg': 'jpg', 'image/webp': 'webp', 'image/gif': 'gif' } as Record<string, string>)[blob.type] || 'png';
      const name = neoUiPreferences.pclBackgroundImageName || `background.${extension}`;
      const file = await migrateAppearanceMedia('backgrounds', name, blob);
      if (neoUiPreferences.pclBackgroundImage === legacyImage && !neoUiPreferences.pclBackgroundImageFile) {
        Object.assign(neoUiPreferences, { pclBackgroundImageFile: file, pclBackgroundImageName: '', pclBackgroundImage: '' });
        persistNeoUiPreferences();
      }
    }
  } catch (error) { console.error('Unable to initialize Neo UI appearance media', error); }
  applyNeoUiPreferences();
}

export const useNeoUiPreferencesStore = defineStore('neo-ui-preferences', {
  state: () => ({ preferences: neoUiPreferences }),
  actions: {
    hydrate: hydrateNeoUiPreferences,
    persist: persistNeoUiPreferences,
  },
});
export const neoUiIsDark = computed(() => {
  if (neoUiPreferences.theme === 'dark') return true;
  if (neoUiPreferences.theme === 'light') return false;
  return typeof window === 'undefined' || window.matchMedia('(prefers-color-scheme: dark)').matches;
});

export function pclBackgroundUrl() {
  return appearanceMediaUrl('backgrounds', neoUiPreferences.pclBackgroundImageFile) || neoUiPreferences.pclBackgroundImage;
}

/** Persist immediately when a preference changes at an interaction boundary. */
export function persistNeoUiPreferences() {
  if (!hydrated || applyingRemote) return;
  const value = snapshotPreferences();
  const preferences = Object.fromEntries(
    (Object.keys(value) as (keyof NeoUiPreferences)[])
      .filter(key => !samePreferenceValue(value[key], syncedPreferences[key]))
      .map(key => [key, value[key]]),
  );
  if (!Object.keys(preferences).length) return;
  syncedPreferences = value;
  if (isTauri()) {
    mirrorPreferencesCache(value);
    const writeId = ++preferenceWriteId;
    for (const key of Object.keys(preferences)) pendingFields.set(key, writeId);
    pendingSave = pendingSave
      .then(() => invoke<void>('set_neo_ui_preferences', { preferences, writeId }))
      .catch(error => {
        for (const key of Object.keys(preferences)) {
          if (pendingFields.get(key) === writeId) pendingFields.delete(key);
        }
        console.error('Unable to persist Neo UI preferences', error);
      });
  } else if (typeof localStorage !== 'undefined') {
    try {
      const stored = JSON.parse(localStorage.getItem(storageKey) || '{}');
      localStorage.setItem(storageKey, JSON.stringify({ ...stored, ...preferences }));
    }
    catch { /* Browser preview storage may be unavailable. */ }
  }
}

export interface AccentColorPreset {
  readonly name: string;
  readonly value: string;
}

export interface AccentColorGroup {
  readonly id: string;
  readonly label: string;
  readonly colors: readonly AccentColorPreset[];
}

export const ACCENT_COLOR_GROUPS: readonly AccentColorGroup[] = [
  {
    id: 'blue',
    label: '蓝靛系',
    colors: [
      { name: '猫蓝', value: '#2a80e3' },
      { name: '经典靛蓝', value: '#5c6bc0' },
      { name: '深邃海蓝', value: '#283593' },
      { name: '晴空蓝', value: '#0288d1' },
      { name: '湖青', value: '#0097a7' },
    ],
  },
  {
    id: 'green',
    label: '青绿系',
    colors: [
      { name: '薄荷青', value: '#2fa58a' },
      { name: '森意翠绿', value: '#43a047' },
      { name: '苔藓绿', value: '#3f9b55' },
      { name: '橄榄青', value: '#689f38' },
    ],
  },
  {
    id: 'warm',
    label: '暖阳系',
    colors: [
      { name: '暖阳琥珀', value: '#e67e22' },
      { name: '落日橙', value: '#d68a2e' },
      { name: '珊瑚红', value: '#d0525a' },
      { name: '绯红', value: '#b71c1c' },
    ],
  },
  {
    id: 'purple',
    label: '紫粉系',
    colors: [
      { name: '幻紫', value: '#8a5cf6' },
      { name: '紫罗兰', value: '#9c27b0' },
      { name: '樱花粉', value: '#d65c9a' },
      { name: '玫瑰粉', value: '#c2185b' },
    ],
  },
  {
    id: 'neutral',
    label: '中性系',
    colors: [
      { name: '石墨灰', value: '#5c738a' },
      { name: '蓝石板', value: '#455a64' },
      { name: '暖褐灰', value: '#6d4c41' },
    ],
  },
] as const;

export const PCL_ACCENT_PRESETS: readonly AccentColorPreset[] = ACCENT_COLOR_GROUPS.flatMap(group => group.colors);

export const HMCL3_ACCENT_PRESETS: readonly AccentColorPreset[] = PCL_ACCENT_PRESETS;

export function normalizePclAccent(value: string): string {
  const match = String(value || '').trim().match(/^#?([0-9a-f]{6})$/i);
  return match ? `#${match[1].toLowerCase()}` : '#2a80e3';
}

function mixHex(color: string, target: string, amount: number): string {
  const source = normalizePclAccent(color).slice(1);
  const destination = normalizePclAccent(target).slice(1);
  const channel = (offset: number) => {
    const from = parseInt(source.slice(offset, offset + 2), 16);
    const to = parseInt(destination.slice(offset, offset + 2), 16);
    return Math.round(from + (to - from) * amount).toString(16).padStart(2, '0');
  };
  return `#${channel(0)}${channel(2)}${channel(4)}`;
}

function contrastOnHex(color: string): '#ffffff' | '#1a1c20' {
  const hex = normalizePclAccent(color).slice(1);
  const r = parseInt(hex.slice(0, 2), 16) / 255;
  const g = parseInt(hex.slice(2, 4), 16) / 255;
  const b = parseInt(hex.slice(4, 6), 16) / 255;
  const luminance = 0.2126 * r + 0.7152 * g + 0.0722 * b;
  return luminance > 0.62 ? '#1a1c20' : '#ffffff';
}

export function applyNeoUiPreferences() {
  if (typeof document === 'undefined') return;
  const root = document.documentElement;
  const isDark = neoUiIsDark.value;
  const endfieldSkin = neoUiPreferences.shell === 'endfield';
  const hmcl3Skin = neoUiPreferences.shell === 'hmcl3';
  root.dataset.neoTheme = isDark ? 'dark' : 'light';
  root.dataset.neoShell = endfieldSkin || hmcl3Skin ? 'pcl' : neoUiPreferences.shell;
  if (endfieldSkin) root.dataset.neoSkin = 'endfield';
  else if (hmcl3Skin) root.dataset.neoSkin = 'hmcl3';
  else delete root.dataset.neoSkin;
  root.dataset.neoDensity = neoUiPreferences.density;
  root.dataset.neoBackground = neoUiPreferences.background;
  root.dataset.neoAnimations = neoUiPreferences.animations ? 'on' : 'off';
  root.dataset.pclMainNavigation = neoUiPreferences.shell === 'pcl' && neoUiPreferences.pclVerticalNavigation ? 'vertical' : 'horizontal';
  root.dataset.pclMainNavigationText = neoUiPreferences.pclMainNavigationText ? 'on' : 'off';
  root.dataset.pclTitleLogo = neoUiPreferences.pclTitleLogo ? 'on' : 'off';
  root.dataset.pclTitleBadge = neoUiPreferences.pclTitleBadge ? 'on' : 'off';
  root.dataset.pclTitleIcon = neoUiPreferences.pclTitleIcon ? 'on' : 'off';
  root.style.setProperty('--neo-primary', neoUiPreferences.accent);
  const hmclAccent = normalizePclAccent(neoUiPreferences.hmcl3AccentColor || '#5c6bc0');
  const pclAccent = endfieldSkin ? '#fffa00' : hmcl3Skin ? hmclAccent : normalizePclAccent(neoUiPreferences.pclAccentColor);
  if (hmcl3Skin) {
    root.style.setProperty('--hmcl-accent', hmclAccent);
    root.style.setProperty('--hmcl-accent-dark', mixHex(hmclAccent, '#000000', 0.22));
    root.style.setProperty('--hmcl-accent-light', mixHex(hmclAccent, '#ffffff', 0.28));
    root.style.setProperty('--hmcl-on-accent', contrastOnHex(hmclAccent));
  } else {
    root.style.removeProperty('--hmcl-accent');
    root.style.removeProperty('--hmcl-accent-dark');
    root.style.removeProperty('--hmcl-accent-light');
    root.style.removeProperty('--hmcl-on-accent');
  }
  root.style.setProperty('--pcl-c3', pclAccent);
  root.style.setProperty('--q-primary', pclAccent);
  root.style.setProperty('--pcl-c2', endfieldSkin ? '#fff45c' : isDark ? mixHex(pclAccent, '#ffffff', 0.4) : mixHex(pclAccent, '#000000', 0.2));
  root.style.setProperty('--pcl-c4', endfieldSkin ? '#fff2a6' : mixHex(pclAccent, '#ffffff', 0.2));
  root.style.setProperty('--pcl-c5', endfieldSkin ? '#f2ec00' : isDark ? mixHex(pclAccent, '#000000', 0.32) : mixHex(pclAccent, '#ffffff', 0.6));
  root.style.setProperty('--pcl-font', pclFontStacks[neoUiPreferences.pclFont] || pclFontStacks.system);
  root.style.setProperty('--pcl-font-scale', String(Math.max(9, Math.min(20, Number(neoUiPreferences.pclBaseFontSize) || 13)) / 13));
  root.style.setProperty('--pcl-page-nav-width', `${Math.max(140, Math.min(360, Number(neoUiPreferences.pclPageNavWidth) || defaults.pclPageNavWidth))}px`);
  root.dataset.pclLaunchAnimation = neoUiPreferences.pclLaunchAnimation ? 'on' : 'off';
  const background = pclBackgroundUrl();
  root.dataset.pclBackground = background ? 'on' : 'off';
  root.style.setProperty('--pcl-bg-image', background ? `url("${background}")` : 'none');
  root.style.setProperty('--pcl-bg-overlay', String(Math.max(0, Math.min(1, 1 - neoUiPreferences.pclBackgroundOpacity))));
}

watch(neoUiPreferences, () => {
  if (!applyingRemote) persistNeoUiPreferences();
  applyNeoUiPreferences();
}, { deep: true, immediate: true });

export function resetNeoUiPreferences() {
  Object.assign(neoUiPreferences, defaults);
}
