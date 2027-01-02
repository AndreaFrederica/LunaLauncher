<!-- SPDX-License-Identifier: MPL-2.0 -->
<template>
  <div class="pcl-settings-section luna-lang-page">
    <PclCard :title="t('pcl.auto2.kcd99b225a0')">
      <div v-if="!$q.platform.is.android" class="pcl-form-row">
        <span class="pcl-form-row__label">{{ isEn ? 'Core Language (C++ / Qt)' : '核心语言（C++ / Qt）' }}</span>
        <div class="pcl-form-row__control luna-lang-control">
          <PclSelect
            :model-value="languageId"
            :options="languageOptions"
            :placeholder="t('pcl.auto2.kf4bbd91f79')"
            @update:model-value="selectLanguage"
          />
          <PclButton icon="refresh-cw" :disabled="busy || languagesLoading" @click="loadLanguages(true)">
            {{ t('pcl.auto2.k38108eaa1d') }}
          </PclButton>
        </div>
        <span class="pcl-form-row__hint">
          {{ isEn ? 'Controls native Qt UI, backend task messages, crash diagnostics, and syncs NeoUI.' : '控制原生 Qt 界面、后端任务与诊断文案，切换时会自动同步前端语言' }}
        </span>
      </div>

      <div class="pcl-form-row">
        <span class="pcl-form-row__label">{{ isEn ? 'NeoUI Locale (Vue I18n)' : '前端语言（NeoUI）' }}</span>
        <div class="pcl-form-row__control">
          <PclSelect
            :model-value="neoLocale"
            :options="neoLocaleOptions"
            @update:model-value="onSelectNeoLocale"
          />
        </div>
        <span class="pcl-form-row__hint">
          {{ isEn ? 'Controls NeoUI pages, themes, and widgets; can be overridden independently.' : '控制 NeoUI 页面、主题与控件文案，支持独立于核心语言单独切换' }}
        </span>
      </div>

      <div class="pcl-form-row">
        <span class="pcl-form-row__label">{{ isEn ? 'System Locale' : '系统区域' }}</span>
        <div class="pcl-form-row__control">
          <PclCheckbox :model-value="useSystemLocale" :label="t('pcl.auto2.k726bce844f')" @update:model-value="setSystemLocale" />
        </div>
        <span class="pcl-form-row__hint">
          {{ isEn ? 'Follow the operating system language automatically on startup.' : '启动时自动跟随操作系统的默认语言设置' }}
        </span>
      </div>

      <PclLoading v-if="languagesLoading" :text="t('pcl.auto2.kffd7a06887')" inline />
    </PclCard>

    <PclCard :title="isEn ? 'Dual Localization Architecture' : '双语言系统说明'">
      <p class="luna-lang-intro">
        {{
          isEn
            ? 'Luna uses two independent localization layers for the C++ launcher core and the NeoUI frontend. Changing the core language maps to the closest NeoUI locale automatically; unsupported frontend locales fall back cleanly.'
            : 'Luna 由 C++ 启动器核心与 NeoUI 前端共同组成，两者分别维护独立的翻译体系。切换核心语言时会自动映射到对应的 NeoUI 语言，前端暂未覆盖的语种将自动回退。'
        }}
      </p>

      <div class="luna-lang-grid">
        <article class="luna-lang-tile">
          <header class="luna-lang-tile__head">
            <span class="luna-lang-tile__icon"><PclIcon name="settings" :size="16" /></span>
            <div>
              <strong>{{ isEn ? 'Launcher Core (C++ / Qt)' : '启动器核心（C++ / Qt）' }}</strong>
              <small>launcher/translations/*.po</small>
            </div>
            <span class="pcl-tag">{{ currentCoreLabel }}</span>
          </header>
          <p class="luna-lang-tile__desc">
            {{
              isEn
                ? 'Covers native Qt dialogs, launch pipeline statuses, error diagnostics, and backend services.'
                : '负责原生 Qt 界面、启动流程状态、崩溃诊断与后端服务提示，采用标准 Qt / gettext 翻译格式。'
            }}
          </p>
          <div class="luna-lang-tile__meta">
            <span>{{ isEn ? `Available: ${languages.length || 0}` : `已加载语言：${languages.length || 0} 种` }}</span>
          </div>
        </article>

        <article class="luna-lang-tile">
          <header class="luna-lang-tile__head">
            <span class="luna-lang-tile__icon"><PclIcon name="earth" :size="16" /></span>
            <div>
              <strong>{{ isEn ? 'NeoUI Frontend (Vue I18n)' : 'NeoUI 前端（Vue I18n）' }}</strong>
              <small>neo-ui/src/i18n/locales/*.ts</small>
            </div>
            <span class="pcl-tag">{{ currentNeoLabel }}</span>
          </header>
          <p class="luna-lang-tile__desc">
            {{
              isEn
                ? 'Covers all NeoUI shells (HMCL 3, PCL, Endfield, Melody, Native), settings cards, and dialogs.'
                : '负责 HMCL 3 / PCL / 终末地 / 忘却的旋律 / 原生等全部 NeoUI 界面文案，采用 TypeScript 词条即时热切换。'
            }}
          </p>
          <div class="luna-lang-tile__meta">
            <span>{{ isEn ? `Available: ${availableNeoLocales.length} (Built-in: ${supportedLocales.length})` : `可用语言：${availableNeoLocales.length} 种（内置 ${supportedLocales.length} 种）` }}</span>
          </div>
        </article>
      </div>

      <footer class="luna-lang-contrib">
        <div class="luna-lang-contrib__copy">
          <strong>{{ isEn ? 'Contribute Translations' : '参与完善翻译' }}</strong>
          <span>
            {{
              isEn
                ? 'You can improve either Classic UI or NeoUI translations directly in the Luna Translations workbench.'
                : '欢迎在 Luna 翻译工作台完善 Classic UI 或 NeoUI 语言词条，提交前请确认界面无截断或错位。'
            }}
          </span>
        </div>
        <div class="pcl-actions">
          <PclButton variant="highlight" icon="upload" @click="openUrl(translationsWorkbenchUrl)">
            {{ t('pcl.auto2.k5927da4a31') }}
          </PclButton>
          <PclButton icon="book-marked" @click="openUrl(docsUrl)">
            {{ t('pcl.auto2.k550fd49891') }}
          </PclButton>
        </div>
      </footer>
    </PclCard>
  </div>
</template>

<script setup lang="ts">
import { computed, inject, onMounted } from 'vue';
import { Platform } from 'quasar';
import { PclSetupContextKey } from './PclSetupContext';
import {
  availableNeoLocales,
  i18n,
  loadNeoLocalePack,
  setNeoLocale,
  supportedLocales,
  syncNeoTranslationIndex,
  translationsWorkbenchUrl,
} from '../../../../i18n';
import PclButton from '../../components/PclButton.vue';
import PclCard from '../../components/PclCard.vue';
import PclCheckbox from '../../components/PclCheckbox.vue';
import PclIcon from '../../components/PclIcon.vue';
import PclLoading from '../../components/PclLoading.vue';
import PclSelect from '../../components/PclSelect.vue';

const context = inject(PclSetupContextKey);
if (!context) throw new Error('PclSetupContext is missing');
const {
  t,
  busy,
  execute,
  languages,
  languageId,
  useSystemLocale,
  languagesLoading,
  languageOptions,
  docsUrl,
  loadLanguages,
  selectLanguage,
  setSystemLocale,
  openUrl,
} = context;

const neoLocale = computed(() => String(i18n.global.locale.value || 'en-US'));
const isEn = computed(() => !neoLocale.value.toLowerCase().startsWith('zh'));

const neoLocaleOptions = computed(() =>
  availableNeoLocales.value.map(entry => ({ label: entry.label, value: entry.code }))
);

const currentCoreLabel = computed(() => {
  const matched = languageOptions.value.find((item: any) => String(item.value) === String(languageId.value));
  return matched?.label || languageId.value || (isEn.value ? 'Default' : '默认');
});

const currentNeoLabel = computed(() => (
  neoLocaleOptions.value.find(item => item.value === neoLocale.value)?.label || neoLocale.value
));

function onSelectNeoLocale(value: unknown) {
  const target = String(value || '');
  if (!target) return;
  if (Platform.is.android) {
    void selectLanguage(target);
    return;
  }
  const entry = availableNeoLocales.value.find(item => item.code === target);
  if (entry && !entry.builtin) {
    void loadNeoLocalePack(execute, target);
  } else {
    setNeoLocale(target, execute);
  }
}

onMounted(() => {
  void syncNeoTranslationIndex(execute);
});
</script>

<style scoped>
.luna-lang-control {
  display: flex;
  align-items: center;
  gap: 8px;
}

.luna-lang-control :deep(.pcl-select) {
  flex: 1 1 auto;
  min-width: 0;
}

.luna-lang-intro {
  margin: 0 0 14px;
  font-size: calc(12.5px * var(--pcl-font-scale, 1));
  line-height: 1.65;
  color: var(--hmcl-text-secondary, var(--pcl-muted));
}

.luna-lang-grid {
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 12px;
  margin-bottom: 14px;
}

.luna-lang-tile {
  display: flex;
  flex-direction: column;
  gap: 10px;
  padding: 14px 15px;
  border: 1px solid var(--hmcl-border, var(--pcl-border));
  border-radius: 6px;
  background: color-mix(in srgb, var(--hmcl-surface-raised, var(--pcl-c7)) 68%, transparent);
}

.luna-lang-tile__head {
  display: flex;
  align-items: center;
  gap: 10px;
  min-width: 0;
}

.luna-lang-tile__icon {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 32px;
  height: 32px;
  flex: 0 0 32px;
  border-radius: 6px;
  background: color-mix(in srgb, var(--hmcl-accent, var(--pcl-c3)) 15%, transparent);
  color: var(--hmcl-accent, var(--pcl-c3));
}

.luna-lang-tile__head > div {
  display: flex;
  flex-direction: column;
  min-width: 0;
  flex: 1 1 auto;
}

.luna-lang-tile__head strong {
  font-size: calc(13px * var(--pcl-font-scale, 1));
  font-weight: 600;
  color: var(--hmcl-text, var(--pcl-text));
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}

.luna-lang-tile__head small {
  font-family: ui-monospace, 'Cascadia Code', Consolas, monospace;
  font-size: calc(11px * var(--pcl-font-scale, 1));
  color: var(--hmcl-text-muted, var(--pcl-muted));
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}

.luna-lang-tile__desc {
  margin: 0;
  font-size: calc(12px * var(--pcl-font-scale, 1));
  line-height: 1.6;
  color: var(--hmcl-text-secondary, var(--pcl-muted));
  flex: 1 1 auto;
}

.luna-lang-tile__meta {
  padding-top: 8px;
  border-top: 1px solid var(--hmcl-divider, var(--pcl-border));
  font-size: calc(11.5px * var(--pcl-font-scale, 1));
  color: var(--hmcl-text-muted, var(--pcl-muted));
}

.luna-lang-contrib {
  display: flex;
  align-items: center;
  justify-content: space-between;
  flex-wrap: wrap;
  gap: 12px;
  padding-top: 14px;
  border-top: 1px solid var(--hmcl-divider, var(--pcl-border));
}

.luna-lang-contrib__copy {
  display: flex;
  flex-direction: column;
  gap: 3px;
  min-width: 220px;
  flex: 1 1 280px;
}

.luna-lang-contrib__copy strong {
  font-size: calc(13px * var(--pcl-font-scale, 1));
  font-weight: 600;
  color: var(--hmcl-text, var(--pcl-text));
}

.luna-lang-contrib__copy span {
  font-size: calc(12px * var(--pcl-font-scale, 1));
  line-height: 1.5;
  color: var(--hmcl-text-secondary, var(--pcl-muted));
}

@media (max-width: 760px) {
  .luna-lang-grid {
    grid-template-columns: 1fr;
  }
}
</style>
