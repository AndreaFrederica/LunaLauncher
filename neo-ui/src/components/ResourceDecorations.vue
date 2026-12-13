<template>
  <span v-if="labels.issue || labels.link || labels.lock" class="resource-decorations">
    <svg v-if="labels.issue" class="issue" role="img" :aria-label="labels.issue" viewBox="0 0 24 24">
      <title>{{ labels.issue }}</title>
      <path d="M12 3 2 21h20L12 3Zm0 6v5m0 3v.2" />
    </svg>
    <svg v-if="labels.link" role="img" :aria-label="labels.link" viewBox="0 0 24 24">
      <title>{{ labels.link }}</title>
      <path d="m10 7 3-3a5 5 0 0 1 7 7l-3 3M7 10l-3 3a5 5 0 0 0 7 7l3-3M8 16l8-8" />
    </svg>
    <svg v-if="labels.lock" role="img" :aria-label="labels.lock" viewBox="0 0 24 24">
      <title>{{ labels.lock }}</title>
      <rect x="5" y="10" width="14" height="11" rx="2" />
      <path d="M8 10V7a4 4 0 0 1 8 0v3m-4 5v2" />
    </svg>
  </span>
</template>

<script setup lang="ts">
import { computed } from 'vue';
import { useI18n } from 'vue-i18n';

type ResourceRow = {
  issues?: string[];
  lockUpdate?: boolean;
  decorations?: {
    hasIssues?: boolean;
    linked?: boolean;
    symbolicLink?: boolean;
    hardLink?: boolean;
    lockUpdate?: boolean;
  };
};

const props = withDefaults(defineProps<{ resource: ResourceRow; showLock?: boolean }>(), { showLock: true });
const { t } = useI18n();
const labels = computed(() => {
  const { decorations, issues, lockUpdate } = props.resource;
  const issue = (decorations?.hasIssues ?? !!issues?.length)
    ? issues?.join('\n') || t('resource.compatibilityIssues') : '';
  const links = [];
  if (decorations?.symbolicLink) links.push(t('resource.symbolicLink'));
  if (decorations?.hardLink) links.push(t('resource.hardLink'));
  if (!links.length && decorations?.linked) links.push(t('resource.linkedResource'));
  const link = links.length ? `${links.join(' / ')}\n${t('resource.linkedEditWarning')}` : '';
  // The shared lock action updates the live top-level flag before the next snapshot.
  const lock = props.showLock && (lockUpdate ?? decorations?.lockUpdate) ? t('resource.updatesLocked') : '';
  return { issue, link, lock };
});
</script>

<style scoped>
.resource-decorations {
  display: inline-flex;
  gap: .2em;
  margin-inline-end: .35em;
  vertical-align: -.16em;
}
.resource-decorations svg {
  width: 1.15em;
  height: 1.15em;
  fill: none;
  stroke: currentColor;
  stroke-width: 2;
  stroke-linecap: round;
  stroke-linejoin: round;
}
.issue { color: var(--q-negative, #db554a); }
</style>
