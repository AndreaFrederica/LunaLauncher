<template>
  <span v-if="kind" class="instance-format-badge" :class="`is-${kind}`" :title="label" :aria-label="label">
    <img v-if="kind === 'vanilla' || kind === 'external'" class="instance-format-badge__icon" :src="grassBadge" alt="" aria-hidden="true" />
    <img v-else-if="kind === 'hmcl'" class="instance-format-badge__icon" :src="hmclBadge" alt="" aria-hidden="true" />
    <img v-else-if="kind === 'pcl'" class="instance-format-badge__icon" :src="pclBadge" alt="" aria-hidden="true" />
    <img v-else-if="kind === 'luna'" class="instance-format-badge__icon" :src="lunaBadge" alt="" aria-hidden="true" />
    <img v-else-if="kind === 'mixed'" class="instance-format-badge__icon" :src="mixedBadge" alt="" aria-hidden="true" />
  </span>
</template>

<script setup lang="ts">
import { computed } from 'vue';
import grassBadge from '../assets/instance-format-grass.png';
import hmclBadge from '../assets/instance-format-hmcl.png';
import pclBadge from '../assets/instance-format-pcl.png';
import lunaBadge from '../assets/instance-format-luna.png';
import mixedBadge from '../assets/instance-format-mixed.png';
import { neoUiPreferences } from '../neo-ui-preferences';

const props = defineProps<{ instance: any }>();
const providers = computed(() => {
  const entries = props.instance?.provenance?.providers;
  return Array.isArray(entries) ? entries : [];
});
const externalProvider = computed(() => providers.value.find((item: any) => {
  const providerId = String(item?.providerId || '').toLowerCase();
  return providerId && !['luna', 'mojang', 'vanilla'].includes(providerId);
}));
const kind = computed(() => {
  // `format` and `vanillaCompatible` are the C++ source of truth.  Keep the
  // provenance fallback for older API snapshots so a recognized external
  // instance never silently loses its source badge while its detail object is
  // being refreshed.
  const provenance = props.instance?.provenance || {};
  const external = props.instance?.format === 'vanilla-compatible' || props.instance?.vanillaCompatible === true || Boolean(provenance.badgeId || provenance.primaryProvider || provenance.providers?.length);
  if (!external) return '';
  const provider = providers.value[0];
  const badge = String(provenance.badgeId || provenance.primaryProvider || provider?.providerId || '').toLowerCase();
  const changes = props.instance?.lunaChanges;
  const substantial = changes?.substantial === true
    || changes?.actions?.includes?.('loader') === true;
  const hasLunaProvider = badge === 'luna' || providers.value.some((item: any) => String(item?.providerId || '').toLowerCase() === 'luna');
  // Remove Luna's compatibility marker from the visual result when it only
  // represents the launcher sidecar. Keep any HMCL/PCL evidence visible.
  if (hasLunaProvider && !neoUiPreferences.pclShowLunaBadge && !substantial) {
    const remaining = providers.value.filter((item: any) => String(item?.providerId || '').toLowerCase() !== 'luna');
    if (!remaining.length) return 'vanilla';
    if (remaining.length > 1) return 'mixed';
    const remainingBadge = String(remaining[0]?.providerId || '').toLowerCase();
    if (remainingBadge === 'hmcl' || remainingBadge === 'pcl') return remainingBadge;
    return externalProvider.value ? 'external' : 'vanilla';
  }
  if (badge === 'mixed' || provenance.mixed === true) return 'mixed';
  const dialect = String(props.instance?.dialect || badge || '').toLowerCase();
  // A Luna sidecar can contain only launcher-owned metadata (name, icon,
  // notes, group). Keep that implementation detail hidden by default. A
  // recorded loader change is a real game modification and remains visible.
  if (dialect === 'hmcl' || dialect === 'pcl' || dialect === 'luna') return dialect;
  return dialect && dialect !== 'mojang' && dialect !== 'vanilla' ? 'external' : 'vanilla';
});
const label = computed(() => {
  switch (kind.value) {
    case 'hmcl': return 'HMCL 实例';
    case 'pcl': return 'PCL 实例';
    case 'luna': return 'Luna 创建的原版兼容实例';
    case 'mixed': return '多启动器修改的外部实例';
    case 'external': return externalProvider.value?.displayName ? `${externalProvider.value.displayName} 实例` : '外部启动器实例';
    case 'vanilla': return '原版格式实例';
    default: return '';
  }
});
</script>

<style scoped>
.instance-format-badge{position:absolute;right:3px;bottom:3px;z-index:2;display:inline-flex;align-items:center;justify-content:center;width:22px;height:22px;overflow:hidden;pointer-events:none}
.instance-format-badge__icon{display:block;width:100%;height:100%;object-fit:contain}
</style>
