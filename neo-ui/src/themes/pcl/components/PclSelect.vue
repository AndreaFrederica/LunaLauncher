<template>
  <div ref="root" class="pcl-select">
    <button
      type="button"
      class="pcl-select__control"
      :class="{ open }"
      :disabled="disabled"
      :aria-label="ariaLabel || undefined"
      :aria-expanded="open"
      aria-haspopup="listbox"
      :aria-controls="open ? menuId : undefined"
      :aria-activedescendant="open && activeIndex >= 0 ? menuId + '-' + activeIndex : undefined"
      role="combobox"
      @click="toggle"
      @keydown.esc="closeOnEscape"
      @keydown.tab="open = false"
      @keydown.down.prevent="move(1)"
      @keydown.up.prevent="move(-1)"
      @keydown.enter.prevent="chooseActive"
    >
      <span class="pcl-select__value" :class="{ placeholder: !selectedOption }">{{ selectedOption?.label || effectivePlaceholder }}</span>
      <PclIcon name="chevron-left" :size="12" class="pcl-select__chevron" :class="{ open }" />
    </button>
    <Teleport to="body">
      <Transition name="pcl-select">
        <div v-if="open" :id="menuId" ref="menu" class="pcl-select__menu" :style="menuStyle" role="listbox" @mousedown.prevent>
          <button
            v-for="(option, index) in normalizedOptions"
            :key="option.value"
            :id="menuId + '-' + index"
            tabindex="-1"
            type="button"
            class="pcl-select__option"
            :class="{ active: index === activeIndex, disabled: option.disabled }"
            :disabled="option.disabled"
            role="option"
            :aria-selected="option.value === modelValue"
            @click="choose(option)"
            @mousemove="!option.disabled && (activeIndex = index)"
          >
            {{ option.label }}
          </button>
        </div>
      </Transition>
    </Teleport>
  </div>
</template>

<script setup lang="ts">
import { computed, nextTick, onBeforeUnmount, ref, useId, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import PclIcon from './PclIcon.vue';

type RawOption = string | number | { label: string; value: string | number; disabled?: boolean };
type Option = { label: string; value: string | number; disabled?: boolean };

const props = withDefaults(defineProps<{
  modelValue?: string | number | null;
  options?: RawOption[];
  placeholder?: string;
  disabled?: boolean;
  ariaLabel?: string;
}>(), {
  modelValue: '',
  options: () => [],
  placeholder: '',
  disabled: false,
  ariaLabel: '',
});

const emit = defineEmits<{ 'update:modelValue': [value: any] }>();
const { t } = useI18n();
const effectivePlaceholder = computed(() => props.placeholder || t('dialog.choose'));
const root = ref<HTMLElement | null>(null);
const menu = ref<HTMLElement | null>(null);
const menuId = useId();
const open = ref(false);
const activeIndex = ref(-1);
const menuStyle = ref<Record<string, string>>({ position: 'fixed', left: '0px', top: '0px', width: '0px' });

const normalizedOptions = computed<Option[]>(() => props.options.map(option => {
  if (typeof option === 'string' || typeof option === 'number') return { label: String(option), value: option };
  return option;
}));
const selectedOption = computed(() => normalizedOptions.value.find(option => option.value === props.modelValue));

function toggle() {
  if (props.disabled) return;
  open.value = !open.value;
  if (!open.value) return;
  const options = normalizedOptions.value;
  const current = options.findIndex(option => !option.disabled && option.value === props.modelValue);
  activeIndex.value = current >= 0 ? current : options.findIndex(option => !option.disabled);
}

function closeOnEscape(event: KeyboardEvent) {
  if (!open.value) return;
  event.stopPropagation();
  open.value = false;
}

function choose(option: Option) {
  if (props.disabled || option.disabled) return;
  emit('update:modelValue', option.value);
  open.value = false;
}

function move(step: number) {
  if (!open.value) return toggle();
  const options = normalizedOptions.value;
  for (let offset = 1; offset <= options.length; offset++) {
    const index = (activeIndex.value + step * offset + options.length) % options.length;
    if (!options[index].disabled) {
      activeIndex.value = index;
      revealActive();
      break;
    }
  }
}

function revealActive() {
  menu.value?.children[activeIndex.value]?.scrollIntoView({ block: 'nearest' });
}

function chooseActive() {
  if (!open.value) return toggle();
  const option = normalizedOptions.value[activeIndex.value];
  if (option) choose(option);
}

function onPointerDown(event: PointerEvent) {
  const target = event.target as Node;
  if (!root.value?.contains(target) && !menu.value?.contains(target)) open.value = false;
}

function updatePosition() {
  const rect = root.value?.getBoundingClientRect();
  if (!rect) return;
  if (rect.bottom <= 0 || rect.top >= window.innerHeight || !rect.width) { open.value = false; return; }
  const below = window.innerHeight - rect.bottom - 6;
  const above = rect.top - 6;
  const openUp = below < Math.min(220, normalizedOptions.value.length * 26 + 8) && above > below;
  const width = Math.min(rect.width, window.innerWidth - 8);
  menuStyle.value = {
    position: 'fixed',
    left: Math.max(4, Math.min(rect.left, window.innerWidth - width - 4)) + 'px',
    [openUp ? 'bottom' : 'top']: (openUp ? window.innerHeight - rect.top + 1 : rect.bottom + 1) + 'px',
    maxHeight: Math.min(220, openUp ? above : below) + 'px',
    width: width + 'px',
  };
}

function bindPosition() {
  document.addEventListener('pointerdown', onPointerDown);
  window.addEventListener('scroll', updatePosition, true);
  window.addEventListener('resize', updatePosition);
}

function unbindPosition() {
  document.removeEventListener('pointerdown', onPointerDown);
  window.removeEventListener('scroll', updatePosition, true);
  window.removeEventListener('resize', updatePosition);
}

watch(open, value => {
  if (value) {
    bindPosition();
    updatePosition();
    void nextTick(revealActive);
  } else {
    unbindPosition();
  }
});

watch(() => props.disabled, disabled => { if (disabled) open.value = false; });
onBeforeUnmount(unbindPosition);
</script>

<style scoped>
.pcl-select__chevron {
  transform: rotate(-90deg);
  transition: transform .12s ease;
  opacity: .75;
}
.pcl-select__chevron.open { transform: rotate(90deg); }
.pcl-select-enter-active, .pcl-select-leave-active { transition: opacity .12s ease, transform .12s ease; }
.pcl-select-enter-from, .pcl-select-leave-to { opacity: 0; transform: translateY(-3px); }
</style>
