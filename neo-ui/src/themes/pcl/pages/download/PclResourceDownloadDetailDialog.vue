<template>
<q-dialog v-model="detailOpen">
      <q-card class="pcl-dialog pcl-resource-detail">
        <q-card-section class="pcl-resource-detail__head">
          <img v-if="detail?.iconUrl" :src="detail.iconUrl" alt="" />
          <div><div class="pcl-kicker">{{ t('resource.detail') }}</div><h3>{{ detail?.name || t('tasks.loading') }}<span v-if="detail?.mcmod?.name" class="pcl-resource-detail__localized-name"> · {{ detail.mcmod.name }}</span></h3><p>{{ detail?.authors?.map((a:any) => a.name).join(', ') || providerLabel(provider) }}</p></div>
          <PclIconButton icon="x" :label="t('window.close')" :size="28" @click="detailOpen = false" />
        </q-card-section>
        <q-card-section class="pcl-resource-detail__body">
          <div v-if="detailVersions" class="pcl-resource-detail__versions">
            <PclCheckbox :model-value="!!selected[projectKey(detailVersions)]" :label="t('pcl.resourceDownload.selected')"
              @update:model-value="toggleProject(detailVersions, $event)" />
            <PclSelect v-model="detailVersions.versionId" :options="detailVersions.versionOptions"
              :aria-label="t('resource.version')" :placeholder="detailVersions.loadingVersions ? t('tasks.loading') : t('pcl.resourceDownload.noVersions')"
              :disabled="!detailVersions.versionOptions.length" />
            <PclButton v-if="detailVersions.versionError" size="sm" variant="ghost" @click="loadVersionsForEntry(detailVersions, true)">{{ t('common.retry') }}</PclButton>
          </div>
          <small v-if="detailVersions?.versionError" role="status">{{ detailVersions.versionError }}</small>
          <div v-if="detailLoading" class="pcl-resource-detail__loading">{{ t('resource.loadingDetail') }}…</div>
          <div v-else-if="detailBody" class="pcl-resource-detail__description" v-html="detailBody" @click="openDescriptionLink($event, openExternal)" />
          <p v-else>{{ t('pcl.resourceDownload.noDescription') }}</p>
          <div class="pcl-resource-detail__links">
            <template v-for="link in detailLinks" :key="`${link.label}:${link.url}`">
              <a class="pcl-resource-detail__link" :href="link.url" target="_blank" rel="noopener noreferrer" @click.prevent="openExternal(link.url)">{{ link.label }}</a>
            </template>
            <span v-if="!detailLinks.length">{{ providerLabel(provider) }}</span>
          </div>
        </q-card-section>
      </q-card>
    </q-dialog>
</template>
<script setup lang="ts">
import { openDescriptionLink, resourceLinks } from './resourcePresentation';
import { computed, inject } from 'vue'; import { PclResourceDownloadContextKey } from './PclResourceDownloadContext';
import PclButton from '../../components/PclButton.vue'; import PclCheckbox from '../../components/PclCheckbox.vue'; import PclHint from '../../components/PclHint.vue'; import PclIconButton from '../../components/PclIconButton.vue';
import PclSelect from '../../components/PclSelect.vue';
const context = inject(PclResourceDownloadContextKey); if (!context) throw new Error('PclResourceDownloadContext is missing');
const { detailVersions, selected, projectKey, toggleProject, loadVersionsForEntry } = context;
const { t, props, provider, providerLabel, detailOpen, detail, detailBody, detailLoading, openExternal, confirmOpen, confirmEntries, confirmDownload, selectedList, closeWindow, kindLabel } = context;
const detailLinks = computed(() => resourceLinks(detail.value, provider.value, providerLabel, t));
</script>
<style>
.pcl-resource-detail { width:640px; max-width:92vw; max-height:84vh; overflow:hidden; }
.pcl-resource-detail__head { display:flex; align-items:flex-start; gap:10px; padding-bottom:8px; }
.pcl-resource-detail__head img { width:48px; height:48px; flex:0 0 48px; border-radius:4px; object-fit:cover; }
.pcl-resource-detail__head > div { flex:1; min-width:0; }
.pcl-resource-detail__head h3 { margin:3px 0; color:var(--pcl-text); font-size:calc(17px * var(--pcl-font-scale, 1)); }
.pcl-resource-detail__localized-name { color:var(--pcl-muted); font-size:.72em; font-weight:400; }
.pcl-resource-detail__head p { margin:0; color:var(--pcl-muted); font-size:calc(10px * var(--pcl-font-scale, 1)); }
.pcl-resource-detail__versions { display:flex; align-items:center; gap:10px; margin-bottom:12px; }
.pcl-resource-detail__versions .pcl-select { flex:1; min-width:0; }
.pcl-resource-detail__body { max-height:calc(84vh - 100px); overflow-y:auto; color:var(--pcl-text); font-size:calc(11px * var(--pcl-font-scale, 1)); }
.pcl-resource-detail__description { line-height:1.55; overflow-wrap:anywhere; }
.pcl-resource-detail__description :is(ul, ol) { margin:0 0 10px; padding-inline-start:1.6em; }
.pcl-resource-detail__description ul { list-style:disc; }
.pcl-resource-detail__description ol { list-style:decimal; }
.pcl-resource-detail__description pre { white-space:pre-wrap; }
.pcl-resource-detail__description :is(h1,h2,h3,h4,h5,h6) { font-size:1.15em; line-height:1.4; margin:0.6em 0; }
.pcl-resource-detail__description p { margin:0 0 10px; }
.pcl-resource-detail__description a, .pcl-resource-detail__body > a { color:var(--pcl-c3); }
.pcl-resource-detail__links { display:flex; flex-wrap:wrap; align-items:center; gap:5px; margin-top:12px; color:var(--pcl-c3); }
.pcl-resource-detail__link { display:inline-flex; align-items:center; min-height:20px; padding:2px 7px; border:1px solid currentColor; border-radius:4px; color:inherit; line-height:1.2; }
.pcl-resource-detail__link:hover { background:color-mix(in srgb, currentColor 12%, transparent); text-decoration:none; }
</style>
