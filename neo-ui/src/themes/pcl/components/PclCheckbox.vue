<template>
  <label class="pcl-check" :class="{ disabled }">
    <input type="checkbox" :indeterminate="indeterminate" :aria-label="ariaLabel" @click="emit('activate', $event)" :checked="Boolean(modelValue)" :disabled="disabled" @change="emit('update:modelValue', ($event.target as HTMLInputElement).checked)" />
    <span class="pcl-check__box" aria-hidden="true" />
    <span v-if="label || $slots.default" class="pcl-check__label"><slot>{{ label }}</slot></span>
  </label>
</template>

<script setup lang="ts">
withDefaults(defineProps<{
  modelValue?: boolean;
  indeterminate?: boolean;
  ariaLabel?: string;
  label?: string;
  disabled?: boolean;
}>(), {
  modelValue: false,
  label: '',
  disabled: false,
});

const emit = defineEmits<{ activate: [event: MouseEvent]; 'update:modelValue': [value: boolean] }>();
</script>
