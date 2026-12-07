<template>
<PclCard :title="t('pcl.auto2.kd77bcb52c1')">
      <input v-if="!native" ref="musicFile" type="file" accept="audio/*" class="pcl-hidden-file" @change="onMusicFile" />
      <div class="pcl-form-row">
        <span class="pcl-form-row__label">{{ t('pcl.auto2.k46ff734544') }}</span>
        <div class="pcl-form-row__control pcl-background-actions">
          <PclButton size="sm" icon="music" :disabled="busy" @click="chooseTrack">{{ t(native ? 'appearanceMedia.importMusic' : 'pcl.auto2.k47261a4981') }}</PclButton>
          <PclButton v-if="pclMusic.loaded" size="sm" icon="play" @click="togglePclMusic">{{ pclMusic.playing ? t('pcl.auto2.k130448bce6') : t('pcl.auto2.k21925350de') }}</PclButton>
          <PclButton v-if="pclMusic.loaded" size="sm" variant="ghost" :disabled="busy" @click="removePclMusic">{{ t('appearanceMedia.clearMusic') }}</PclButton>
        </div>
        <span class="pcl-form-row__hint">{{ pclMusic.name || t(native ? 'appearanceMedia.musicLimit' : 'pcl.auto2.k5ecfcb94f2') }}</span>
      </div>
      <div v-if="native && tracks.length" class="music-library">
        <div v-for="track in tracks" :key="track" class="music-track">
          <PclButton size="sm" variant="ghost" :title="track" :aria-pressed="pclMusic.name === track" :disabled="busy" @click="updateLibrary(() => selectPclMusic(track))">{{ track }}</PclButton>
          <PclButton size="sm" variant="ghost" icon="trash-2" :aria-label="t('appearanceMedia.removeItem', { name: track })" :disabled="busy" @click="removeTrack(track)" />
        </div>
      </div>
      <div class="pcl-form-row">
        <span class="pcl-form-row__label">{{ t('pcl.auto2.k1aa999a596') }}</span>
        <div class="pcl-form-row__control">
          <input class="pcl-range" type="range" min="0" max="1" step="0.05" :value="pclMusic.volume" :disabled="!pclMusic.loaded" @input="onMusicVolume" />
        </div>
        <span class="pcl-form-row__hint">{{ Math.round(pclMusic.volume * 100) }}%</span>
      </div>
      <PclHint v-if="pclMusic.error" theme="red" closable @close="pclMusic.error = ''">{{ pclMusic.error }}</PclHint>
    </PclCard>
</template>
<script setup lang="ts">
import { isTauri } from '@tauri-apps/api/core';
import { inject, onMounted, ref } from 'vue';
import { importAppearanceMedia, listAppearanceMedia, removeAppearanceMedia } from '../../../../appearance-media';
import { initPclMusic, selectPclMusic } from '../../composables/usePclMusic';
import PclButton from '../../components/PclButton.vue';
import PclCard from '../../components/PclCard.vue';
import PclHint from '../../components/PclHint.vue';
import { PclAppearanceContextKey } from './PclAppearanceContext';

const context = inject(PclAppearanceContextKey);
if (!context) throw new Error('PclAppearanceContext is missing');
const { t, musicFile, pclMusic, chooseMusic, onMusicFile, onMusicVolume, togglePclMusic, removePclMusic } = context;
const native = isTauri();
const tracks = ref<string[]>([]);
const busy = ref(false);

async function updateLibrary(operation?: () => Promise<void>) {
  busy.value = true;
  try {
    await operation?.();
    tracks.value = await listAppearanceMedia('music');
  } catch (error) {
    pclMusic.error = String(error);
  } finally {
    busy.value = false;
  }
}

function chooseTrack() {
  if (!native) return chooseMusic();
  void updateLibrary(async () => {
    const name = await importAppearanceMedia('music');
    if (name) await selectPclMusic(name);
  });
}

function removeTrack(name: string) {
  void updateLibrary(async () => {
    if (pclMusic.name === name) await selectPclMusic('');
    await removeAppearanceMedia('music', name);
  });
}

onMounted(() => { if (native) void updateLibrary(initPclMusic); });
</script>

<style scoped>
.music-library { padding-block: 8px; }
.music-track { display: flex; justify-content: space-between; gap: 8px; }
.music-track :deep(button:first-child) { min-width: 0; overflow-wrap: anywhere; text-align: left; }
.music-track :deep(button[aria-pressed="true"]) { color: var(--pcl-c2); }
</style>
