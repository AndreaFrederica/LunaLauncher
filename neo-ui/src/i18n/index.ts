import { ref } from 'vue';
import { createI18n } from 'vue-i18n';
import zhCN from './locales/zh-CN';
import enUS from './locales/en-US';

export const supportedLocales = ['zh-CN', 'en-US'] as const;
export type NeoLocale = string;

export interface NeoLocaleEntry {
  code: string;
  label: string;
  builtin: boolean;
  percent?: number;
}

const builtinLabels: Record<string, string> = {
  'zh-CN': '简体中文 (zh-CN)',
  'en-US': 'English (en-US)',
};

export const availableNeoLocales = ref<NeoLocaleEntry[]>([
  { code: 'zh-CN', label: builtinLabels['zh-CN'], builtin: true },
  { code: 'en-US', label: builtinLabels['en-US'], builtin: true },
]);

export const translationsWorkbenchUrl = ref('https://i18n.sirrus.cc/');
const loadedRemoteLocales = new Set<string>(['zh-CN', 'en-US']);

function formatLocaleLabel(code: string, percent?: number): string {
  if (builtinLabels[code]) return builtinLabels[code];
  let display = code;
  try {
    const names = new Intl.DisplayNames([code, 'en'], { type: 'language', fallback: 'none' });
    const name = names.of(code.replaceAll('_', '-'));
    if (name) display = `${name} (${code})`;
  } catch { /* ignore */ }
  return typeof percent === 'number' ? `${display} · ${Math.round(percent)}%` : display;
}

function findMatchingLocale(value: unknown, pool: string[]): string | null {
  const normalized = String(value || '').trim().toLowerCase().replaceAll('_', '-');
  if (!normalized) return null;
  const exact = pool.find(code => code.toLowerCase().replaceAll('_', '-') === normalized);
  if (exact) return exact;
  const prefix = normalized.split('-')[0];
  if (!prefix) return null;
  return pool.find(code => code.toLowerCase().replaceAll('_', '-').split('-')[0] === prefix) ?? null;
}

function normalizeLocale(value: unknown): NeoLocale {
  const availableCodes = availableNeoLocales.value.map(entry => entry.code);
  const matched = findMatchingLocale(value, availableCodes);
  if (matched) return matched;
  const normalized = String(value || '').trim().toLowerCase().replaceAll('_', '-');
  if (normalized.startsWith('zh')) return 'zh-CN';
  return 'en-US';
}

function initialLocale(): NeoLocale {
  if (typeof window !== 'undefined') {
    if (window.localStorage.getItem('luna-android-follow-locale') === 'true')
      return normalizeLocale(window.navigator.language);
    const stored = window.localStorage.getItem('luna-neo-ui-locale');
    if (stored) return normalizeLocale(stored);
    return normalizeLocale(window.navigator.language);
  }
  return 'en-US';
}

export const i18n = createI18n({
  legacy: false,
  globalInjection: true,
  locale: initialLocale(),
  fallbackLocale: 'en-US',
  messages: { 'zh-CN': zhCN, 'en-US': enUS },
});

type ExecuteFn = (operation: string, parameters?: Record<string, unknown>) => Promise<any>;

export async function loadNeoLocalePack(execute: ExecuteFn, locale: string, refresh = false): Promise<boolean> {
  const code = String(locale || '').trim();
  if (!code) return false;
  if (!refresh && loadedRemoteLocales.has(code)) {
    i18n.global.locale.value = code as any;
    if (typeof window !== 'undefined') window.localStorage.setItem('luna-neo-ui-locale', code);
    return true;
  }
  try {
    const result = await execute('language.neo.pack', { locale: code, ...(refresh ? { refresh: true } : {}) });
    if (result?.messages && typeof result.messages === 'object') {
      i18n.global.setLocaleMessage(code, result.messages);
      loadedRemoteLocales.add(code);
      i18n.global.locale.value = code as any;
      if (typeof window !== 'undefined') window.localStorage.setItem('luna-neo-ui-locale', code);
      return true;
    }
  } catch { /* fall back to built-in locale */ }
  return false;
}

export async function syncNeoTranslationIndex(execute: ExecuteFn, refresh = false): Promise<NeoLocaleEntry[]> {
  try {
    const result = await execute('language.neo.index', refresh ? { refresh: true } : {});
    if (typeof result?.translationsUrl === 'string' && result.translationsUrl) {
      translationsWorkbenchUrl.value = result.translationsUrl;
    }
    const remoteLanguages = result?.languages && typeof result.languages === 'object' ? result.languages : {};
    const entries: NeoLocaleEntry[] = [
      { code: 'zh-CN', label: builtinLabels['zh-CN'], builtin: true },
      { code: 'en-US', label: builtinLabels['en-US'], builtin: true },
    ];
    for (const [code, meta] of Object.entries<any>(remoteLanguages)) {
      if (!code || entries.some(entry => entry.code === code)) continue;
      const total = Number(meta?.total || 0);
      const translated = Number(meta?.translated || 0);
      const percent = total > 0 ? (translated * 100) / total : undefined;
      entries.push({ code, label: formatLocaleLabel(code, percent), builtin: false, percent });
    }
    availableNeoLocales.value = entries;
    const desired = typeof window !== 'undefined'
      ? (window.localStorage.getItem('luna-neo-ui-locale') || window.navigator.language)
      : '';
    const matched = findMatchingLocale(desired, entries.map(entry => entry.code));
    if (matched && !loadedRemoteLocales.has(matched)) {
      await loadNeoLocalePack(execute, matched, refresh);
    }
  } catch { /* keep built-in locales offline */ }
  return availableNeoLocales.value;
}

export function setNeoLocale(value: unknown, execute?: ExecuteFn): NeoLocale {
  const locale = normalizeLocale(value);
  if (loadedRemoteLocales.has(locale)) {
    i18n.global.locale.value = locale as any;
    if (typeof window !== 'undefined') window.localStorage.setItem('luna-neo-ui-locale', locale);
    return locale;
  }
  if (execute) {
    void loadNeoLocalePack(execute, locale);
    return locale;
  }
  const fallback = String(value || '').toLowerCase().startsWith('zh') ? 'zh-CN' : 'en-US';
  i18n.global.locale.value = fallback as any;
  if (typeof window !== 'undefined') window.localStorage.setItem('luna-neo-ui-locale', fallback);
  return fallback;
}

export function localeFromLauncherLanguage(value: unknown): NeoLocale {
  return normalizeLocale(value);
}

// Android ships NeoUI translations independently of the optional Qt catalog.
export function androidLanguageList() {
  const follow = window.localStorage.getItem('luna-android-follow-locale') === 'true';
  const selected = normalizeLocale(follow ? navigator.language : i18n.global.locale.value);
  return {
    languages: availableNeoLocales.value.map(({code, label}) => ({id: code, name: label})),
    selected, useSystemLocale: follow,
  };
}

export function selectAndroidLanguage(params: Record<string, unknown>, execute: ExecuteFn) {
  const follow = params.useSystemLocale === true;
  window.localStorage.setItem('luna-android-follow-locale', String(follow));
  const selected = setNeoLocale(follow ? navigator.language : params.language, execute);
  return { selected, useSystemLocale: follow };
}
