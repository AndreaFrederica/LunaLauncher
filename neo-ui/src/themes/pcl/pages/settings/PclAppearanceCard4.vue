<template>
<PclCard :title="t('pcl.auto2.k8c84186614')">
      <input v-if="!native" ref="backgroundFile" type="file" accept="image/png,image/jpeg,image/webp,image/gif" class="pcl-hidden-file" @change="onBackgroundFile" />
      <div class="pcl-form-row">
        <span class="pcl-form-row__label">{{ t('pcl.auto2.k8c84186614') }}</span>
        <div class="pcl-form-row__control pcl-background-actions">
          <PclButton size="sm" icon="image" :disabled="busy" @click="chooseImage">{{ t(native ? 'appearanceMedia.importImage' : 'pcl.auto2.k18104edf89') }}</PclButton>
          <PclButton v-if="pclBackgroundUrl()" size="sm" variant="ghost" :disabled="busy" @click="clearBackground">{{ t('appearanceMedia.clearBackground') }}</PclButton>
        </div>
        <span class="pcl-form-row__hint">{{ preferences.pclBackgroundImageFile || preferences.pclBackgroundImageName || t(native ? 'appearanceMedia.imageLimit' : 'pcl.auto2.kf15863559a') }}</span>
      </div>
      <section v-if="native" class="background-library">
        <strong>{{ t('appearanceMedia.gallery') }}</strong>
        <p v-if="!images.length">{{ t('appearanceMedia.emptyGallery') }}</p>
        <div v-else class="background-grid">
          <div v-for="name in images" :key="name" class="background-item">
            <button type="button" class="background-tile" :aria-pressed="preferences.pclBackgroundImageFile === name" :title="name" :disabled="busy" @click="selectImage(name)">
              <img :src="appearanceMediaUrl('backgrounds', name)" alt="" loading="lazy" decoding="async" />
              <span>{{ name }}</span>
            </button>
            <PclButton size="sm" variant="ghost" icon="trash-2" :aria-label="t('appearanceMedia.removeItem', { name })" :disabled="busy" @click="removeImage(name)" />
          </div>
        </div>
      </section>
      <div class="pcl-form-row">
        <span class="pcl-form-row__label">{{ t('pcl.auto2.kb4efb6cdcf') }}</span>
        <div class="pcl-form-row__control">
          <input v-model.number="preferences.pclBackgroundOpacity" class="pcl-range" type="range" min="0.05" max="1" step="0.05" :disabled="!pclBackgroundUrl()" />
        </div>
        <span class="pcl-form-row__hint">{{ Math.round(preferences.pclBackgroundOpacity * 100) }}%</span>
      </div>
      <div v-if="!native && pclBackgroundUrl()" class="pcl-background-preview" :style="{ backgroundImage: `url(${pclBackgroundUrl()})`, opacity: preferences.pclBackgroundOpacity }" />
    </PclCard>
</template>
<script setup lang="ts">
import { isTauri } from '@tauri-apps/api/core';
import { inject, onMounted, ref } from 'vue';
import { appearanceMediaUrl, importAppearanceMedia, listAppearanceMedia, removeAppearanceMedia } from '../../../../appearance-media';
import { pclBackgroundUrl, persistNeoUiPreferences } from '../../../../neo-ui-preferences';
import PclButton from '../../components/PclButton.vue';
import PclCard from '../../components/PclCard.vue';
import { PclAppearanceContextKey } from './PclAppearanceContext';

const context = inject(PclAppearanceContextKey);
if (!context) throw new Error('PclAppearanceContext is missing');
const { t, preferences, error, backgroundFile, chooseBackground, onBackgroundFile, clearBackground } = context;
const native = isTauri();
const images = ref<string[]>([]);
const busy = ref(false);

async function updateGallery(operation?: () => Promise<void>) {
  busy.value = true;
  try {
    await operation?.();
    images.value = await listAppearanceMedia('backgrounds');
  } catch (exception) {
    error.value = String(exception);
  } finally {
    busy.value = false;
  }
}

function selectImage(name: string) {
  Object.assign(preferences, { pclBackgroundImageFile: name, pclBackgroundImageName: '', pclBackgroundImage: '' });
  persistNeoUiPreferences();
}

function chooseImage() {
  if (!native) return chooseBackground();
  void updateGallery(async () => {
    const name = await importAppearanceMedia('backgrounds');
    if (name) selectImage(name);
  });
}

function removeImage(name: string) {
  void updateGallery(async () => {
    await removeAppearanceMedia('backgrounds', name);
    if (preferences.pclBackgroundImageFile === name) clearBackground();
  });
}

onMounted(() => { if (native) void updateGallery(); });
</script>

<style scoped>
.background-library { padding-block: 12px; }
.background-library p { margin: 8px 0 0; color: var(--pcl-muted); }
.background-grid { display: grid; grid-template-columns: repeat(auto-fill, minmax(124px, 1fr)); gap: 10px; margin-top: 8px; }
.background-item { position: relative; min-width: 0; }
.background-item > :deep(.pcl-btn) { position: absolute; top: 4px; right: 4px; background: var(--pcl-menu-bg); }
.background-tile { width: 100%; padding: 4px; border: 1px solid var(--pcl-border); border-radius: var(--pcl-radius); background: var(--pcl-card); color: var(--pcl-text); text-align: left; cursor: pointer; }
.background-tile[aria-pressed="true"] { border-color: var(--pcl-c3); box-shadow: 0 0 0 1px var(--pcl-c3); }
.background-tile img { display: block; width: 100%; aspect-ratio: 16 / 9; object-fit: cover; border-radius: 3px; }
.background-tile span { display: block; padding: 5px 2px 2px; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
</style>
