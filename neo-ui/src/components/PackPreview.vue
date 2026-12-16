<template>
  <div v-if="info?.suggestedName" class="pack-preview">
    <img v-if="info.icon" :src="info.icon" alt="" width="44" height="44">
    <div><strong>{{ info.suggestedName }}</strong>
      <div>{{ [info.author, info.minecraftVersion, info.loader].filter(Boolean).join(' · ') }}</div>
    </div>
  </div>
</template>

<script setup lang="ts">
import { ref, watch } from 'vue';
import { launcher } from '../boot/launcher-api';

const props = defineProps<{ source: string }>();
const info = ref<any>();
watch(() => props.source, (source, _, cleanup) => {
  info.value = undefined;
  const path = source?.trim();
  if (!path || /^https?:/i.test(path)) return;
  let active = true;
  const timer = setTimeout(async () => {
    try {
      const result = await launcher.execute<any>('instance.inspectImport', { source: path });
      if (active && result.ok) info.value = result.data;
    } catch { /* A missing preview must not prevent import. */ }
  }, 250);
  cleanup(() => { active = false; clearTimeout(timer); });
}, { immediate: true });
</script>

<style scoped>
.pack-preview { display:flex; gap:12px; align-items:center; margin:12px 0; overflow-wrap:anywhere; }
.pack-preview img { border-radius:6px; }
.pack-preview div { min-width:0; }
</style>
