<template>
<div class="pcl-download-section">
          <PclCard class="pcl-resource-panel">
            <PclSelect
              v-model="downloadTargetInstanceId"
              :options="targetOptions"
              :aria-label="t('resource.downloadTarget')"
              :disabled="busy || installing"
            />
            <p class="pcl-download-target-hint">{{ t('resource.downloadTargetHint') }}</p>
            <PclResourceCatalogView
              :refresh-token="refreshKey"
              :instance="downloadTargetInstanceId"
              :kind="resourceKind"
              :minecraft-version="downloadMinecraft"
              :loader="downloadLoader"
              :busy="busy"
              :execute="execute"
              :provider="resourceProvider"
              :tag="resourceTag"
              :active="active !== false && isResource"
               :auto-refresh="preferences.pclAutoRefreshOnPageOpen && isResource && active !== false"
              @installed="emit('refresh')"
              @install-start="installing = true; emit('install-start', $event)"
              @install-progress="emit('install-progress', $event)"
              @install-done="installing = false; emit('install-done', $event)"
            />
          </PclCard>
          </div>
</template>
<script setup lang="ts">
import { computed, inject, ref } from 'vue'; import { PclDownloadContextKey } from './PclDownloadContext';
import PclSelect from '../../components/PclSelect.vue';
import PclButton from '../../components/PclButton.vue'; import PclCard from '../../components/PclCard.vue'; import PclHint from '../../components/PclHint.vue'; import PclInput from '../../components/PclInput.vue'; import PclIcon from '../../components/PclIcon.vue'; import PclIconButton from '../../components/PclIconButton.vue'; import PclListItem from '../../components/PclListItem.vue'; import PclLoading from '../../components/PclLoading.vue'; import PclInstallView from './PclInstallView.vue'; import PclCatalogBrowser from './PclCatalogBrowser.vue'; import PclResourceCatalogView from './PclResourceCatalogView.vue';
const context = inject(PclDownloadContextKey); if (!context) throw new Error('PclDownloadContext is missing');
const { t, props, emit, busy, execute, instances, selected, section, preferences, downloadTargetInstanceId, downloadTargets, refreshKey, preset, initialMinecraftVersion, componentItem, componentVersions, componentMinecraft, componentLoading, componentError, loadComponentVersions, useComponentVersion, isResource, resourceKind, downloadMinecraft, downloadLoader, resourceProvider, resourceTag, favorites, importPath, importName, importError, importing, importDragOver, onImportDrop, chooseImportFile, importInstance, openFavorite, onInstalled, onModpackInstalled, active, resourceKinds } = context;
const installing = ref(false);
const targetOptions = computed(() => [
  { value: '', label: t('resource.downloadTarget') },
  ...downloadTargets.value.map((instance: { id: string; name: string; minecraftVersion?: string; loaderType?: string; runtime?: { minecraftVersion?: string } }) => ({
    value: instance.id,
    label: [instance.name, instance.runtime?.minecraftVersion || instance.minecraftVersion, instance.loaderType].filter(Boolean).join(' · '),
  })),
]);
</script>

<style scoped>
.pcl-download-target-hint {
  margin: 6px 0 16px;
  color: var(--pcl-muted);
}
</style>


