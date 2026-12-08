<template>
  <div class="pcl-download-section">
    <PclCard class="pcl-resource-panel">
      <PclSelect v-model="targetId" :options="targets" :placeholder="t('resource.worldTarget')" />
      <PclHint v-if="!targetId" theme="yellow">{{ t('resource.worldTargetHint') }}</PclHint>
      <PclResourceCatalogView
        kind="worlds"
        provider="curseforge"
        :instance="targetId"
        :minecraft-version="targetMinecraftVersion"
        :refresh-token="refreshKey"
        :busy="busy"
        :execute="execute"
        :active="active !== false"
        :auto-refresh="preferences.pclAutoRefreshOnPageOpen"
        @installed="emit('refresh')"
        @install-start="emit('install-start', $event)"
        @install-progress="emit('install-progress', $event)"
        @install-done="emit('install-done', $event)"
      />
    </PclCard>
  </div>
</template>

<script setup lang="ts">
import { computed, inject, ref, watchEffect } from 'vue';
import type { LauncherInstance } from '../../../../client/types';
import PclCard from '../../components/PclCard.vue';
import PclHint from '../../components/PclHint.vue';
import PclSelect from '../../components/PclSelect.vue';
import { PclDownloadContextKey } from './PclDownloadContext';
import PclResourceCatalogView from './PclResourceCatalogView.vue';

const context = inject(PclDownloadContextKey);
if (!context) throw new Error('PclDownloadContext is missing');
const { t, props, emit, busy, execute, preferences, refreshKey, active } = context;
const instances = computed(() => ((props.instances ?? []) as LauncherInstance[]).filter(instance => instance.type !== 'Server'));
const targets = computed(() => instances.value.map(instance => ({ value: instance.id, label: instance.name })));
const targetId = ref('');
const targetMinecraftVersion = computed(() => {
  const instance = instances.value.find(entry => entry.id === targetId.value);
  return instance?.runtime?.minecraftVersion || instance?.minecraftVersion || '';
});
watchEffect(() => {
  if (targets.value.some(target => target.value === targetId.value)) return;
  const selected = props.selected?.id;
  targetId.value = targets.value.find(target => target.value === selected)?.value ?? '';
});
</script>
