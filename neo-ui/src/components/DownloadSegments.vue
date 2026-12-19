<template>
  <div class="segment-track" :style="{ backgroundImage: fill }" role="progressbar" :aria-valuenow="percent" aria-valuemin="0" aria-valuemax="100">
    <div v-for="([start, length, received], index) in segments" :key="start" class="segment-slot"
         :style="{ left: start / total * 100 + '%', width: length / total * 100 + '%' }"
         :title="(index + 1) + ' / ' + segments.length + ' · ' + Math.floor(received / length * 100) + '%'" />
  </div>
</template>
<script setup lang="ts">
import { computed } from 'vue';
const props = defineProps<{ segments: [number, number, number][]; total: number }>();
const percent = computed(() => Math.round(props.segments.reduce((sum, part) => sum + part[2], 0) / props.total * 100));
const fill = computed(() => {
  if (props.total <= 0) return 'none';
  const stops = props.segments.flatMap(([start, length, received]) => {
    const from = start / props.total * 100;
    const to = (start + Math.min(length, received)) / props.total * 100;
    return to > from ? [`transparent ${from}%, var(--fill) ${from}% ${to}%, transparent ${to}%`] : [];
  });
  return stops.length ? `linear-gradient(to right, ${stops.join(', ')})` : 'none';
});
</script>
<style scoped>
.segment-track { --fill: var(--pcl-accent, var(--q-primary, #398ced)); position: relative; width: 100%; height: 100%; min-height: 4px; overflow: hidden; border-radius: inherit; background-color: #9098a73d; }
.segment-slot { position: absolute; inset-block: 0; }
</style>

