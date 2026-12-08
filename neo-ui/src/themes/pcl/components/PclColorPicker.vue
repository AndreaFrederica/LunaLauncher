<!-- SPDX-License-Identifier: MPL-2.0 -->
<template>
  <div class="pcl-color-picker">
    <div class="pcl-color-picker__groups">
      <div v-for="group in ACCENT_COLOR_GROUPS" :key="group.id" class="pcl-color-picker__group">
        <span class="pcl-color-picker__group-label">{{ group.label }}</span>
        <div class="pcl-color-picker__presets">
          <button
            v-for="preset in group.colors"
            :key="preset.value"
            type="button"
            class="pcl-color-picker__chip"
            :class="{ active: normalized === preset.value }"
            :title="`${preset.name} ${preset.value}`"
            :aria-label="`${preset.name} ${preset.value}`"
            @click="choose(preset.value)"
          >
            <span class="pcl-color-picker__dot" :style="{ background: preset.value }">
              <PclIcon v-if="normalized === preset.value" name="check" :size="11" />
            </span>
            <span class="pcl-color-picker__chip-name">{{ preset.name }}</span>
          </button>
        </div>
      </div>
    </div>

    <div class="pcl-color-picker__custom">
      <label class="pcl-color-picker__swatch" :style="{ background: normalized }" :title="t('pcl.color.custom')">
        <input type="color" :value="normalized" @input="onNativeColor" />
      </label>
      <PclInput v-model="draft" placeholder="#2a80e3" @enter="commit" />
      <PclButton size="sm" icon="check" @click="commit">{{ t('common.save') }}</PclButton>
    </div>
  </div>
</template>

<script setup lang="ts">
import { computed, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import { ACCENT_COLOR_GROUPS, normalizePclAccent } from '../../../neo-ui-preferences';
import PclButton from './PclButton.vue';
import PclIcon from './PclIcon.vue';
import PclInput from './PclInput.vue';

const props = defineProps<{ modelValue?: string }>();
const emit = defineEmits<{ 'update:modelValue': [value: string] }>();
const { t } = useI18n();
const draft = ref(props.modelValue || '#2a80e3');
const normalized = computed(() => normalizePclAccent(props.modelValue || draft.value));

watch(() => props.modelValue, value => { draft.value = value || '#2a80e3'; });

function choose(value: string) {
  draft.value = value;
  emit('update:modelValue', value);
}

function commit() {
  const value = normalizePclAccent(draft.value);
  draft.value = value;
  emit('update:modelValue', value);
}

function onNativeColor(event: Event) {
  choose((event.target as HTMLInputElement).value);
}
</script>

<style scoped>
.pcl-color-picker {
  display: flex;
  flex-direction: column;
  gap: 12px;
}

.pcl-color-picker__groups {
  display: flex;
  flex-direction: column;
  gap: 10px;
}

.pcl-color-picker__group {
  display: grid;
  grid-template-columns: 56px minmax(0, 1fr);
  align-items: center;
  gap: 10px;
}

.pcl-color-picker__group-label {
  font-size: calc(11.5px * var(--pcl-font-scale, 1));
  font-weight: 500;
  color: var(--pcl-muted);
  white-space: nowrap;
}

.pcl-color-picker__presets {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
}

.pcl-color-picker__chip {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  height: 28px;
  padding: 0 10px 0 6px;
  border: 1px solid var(--pcl-border);
  border-radius: 999px;
  background: color-mix(in srgb, var(--pcl-card) 75%, transparent);
  color: var(--pcl-text);
  font-size: calc(12px * var(--pcl-font-scale, 1));
  cursor: pointer;
  transition: border-color .14s ease, background-color .14s ease, transform .12s ease;
}

.pcl-color-picker__chip:hover {
  border-color: var(--pcl-c3);
  background: var(--pcl-hover);
  transform: translateY(-1px);
}

.pcl-color-picker__chip.active {
  border-color: var(--pcl-c3);
  background: var(--pcl-selected);
  font-weight: 600;
}

.pcl-color-picker__dot {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 16px;
  height: 16px;
  border-radius: 50%;
  flex: 0 0 16px;
  color: #fff;
  box-shadow: inset 0 0 0 1px rgba(255, 255, 255, .24);
}

.pcl-color-picker__chip-name {
  line-height: 1;
  white-space: nowrap;
}

.pcl-color-picker__custom {
  display: flex;
  align-items: center;
  gap: 8px;
  padding-top: 8px;
  border-top: 1px solid var(--pcl-border);
}

.pcl-color-picker__custom :deep(.pcl-input) {
  width: 120px;
  flex: 0 0 120px;
}

.pcl-color-picker__swatch {
  position: relative;
  display: block;
  flex: 0 0 28px;
  width: 28px;
  height: 28px;
  overflow: hidden;
  border: 1px solid var(--pcl-border);
  border-radius: 50%;
  cursor: pointer;
}

.pcl-color-picker__swatch input {
  position: absolute;
  inset: 0;
  width: 100%;
  height: 100%;
  opacity: 0;
  cursor: pointer;
}

@media (max-width: 600px) {
  .pcl-color-picker__group {
    grid-template-columns: 1fr;
    gap: 5px;
  }
}
</style>
