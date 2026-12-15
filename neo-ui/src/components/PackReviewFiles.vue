<!-- SPDX-License-Identifier: MPL-2.0 -->
<template>
  <div class="review-files">
    <p>{{ t('untrustedPack.warning', { count: files.length }) }}</p>
    <div class="filter">
      <input v-model="query" type="search" :placeholder="t('untrustedPack.search')" :aria-label="t('untrustedPack.search')" />
      <span role="status">{{ matches.length }} / {{ files.length }}</span>
    </div>
    <pre ref="list" tabindex="0" dir="ltr" :aria-label="t('untrustedPack.title')">{{ matches.join('\n') || t('untrustedPack.empty') }}</pre>
  </div>
</template>

<script setup lang="ts">
import { computed, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';
const { t } = useI18n();
const props = defineProps<{ files: string[] }>();
const query = ref('');
const list = ref<HTMLPreElement>();
const matches = computed(() => {
  const search = query.value.trim().toLowerCase();
  return search ? props.files.filter(file => file.toLowerCase().includes(search)) : props.files;
});
watch(query, () => list.value?.scrollTo(0, 0));
</script>

<style scoped>
.filter { display: flex; align-items: center; gap: 12px; margin-bottom: 8px; }
.filter input { flex: 1; min-width: 0; background: transparent; color: inherit; border: 1px solid currentColor; border-radius: 5px; padding: 6px 9px; }
.filter span { font-variant-numeric: tabular-nums; }
.review-files pre { margin: 0; max-height: 35vh; overflow: auto; white-space: pre-wrap; overflow-wrap: anywhere; user-select: text; background: rgb(128 128 128 / 12%); padding: 10px; font: 13px/1.65 monospace; }
</style>
