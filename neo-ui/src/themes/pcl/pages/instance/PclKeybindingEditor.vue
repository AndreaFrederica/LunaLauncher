<template>
  <div class="binding-editor">
    <div class="binding-toolbar">
      <div class="binding-device" role="group" :aria-label="t('keybindings.device')">
        <button v-for="device in devices" :key="device" type="button" :aria-pressed="mode === device" @click="setMode(device)">
          {{ t('keybindings.' + device) }}
        </button>
      </div>
      <PclInput v-model="query" type="search" :aria-label="t('keybindings.search')" :placeholder="t('keybindings.search')" />
    </div>

    <div class="binding-board" :class="{ 'binding-board--mouse': mode === 'mouse' }">
      <div v-for="(section, sectionIndex) in layout" :key="sectionIndex" class="binding-board__section">
        <div v-for="(row, rowIndex) in section" :key="rowIndex" class="binding-board__row">
          <button
            v-for="key in row" :key="key.modern" type="button" class="binding-key"
            :class="{ 'binding-key--used': counts.has(key.modern), 'binding-key--conflict': (counts.get(key.modern) || 0) > 1 }"
            :style="{ '--key-width': key.width }" :aria-pressed="activeKey === key.modern"
            :aria-label="t('keybindings.keyCount', { key: keyLabel(key), count: counts.get(key.modern) || 0 })"
            :title="t('keybindings.keyCount', { key: keyLabel(key), count: counts.get(key.modern) || 0 })"
            @click="selectKey(key)"
          >{{ keyLabel(key) }}</button>
        </div>
      </div>
    </div>

    <div v-if="editing" ref="editor" class="binding-edit">
      <strong>{{ nameOf(editing) }}</strong>
      <PclInput v-model="draft" :aria-label="t('keybindings.bindingValue')" :disabled="busy" @enter="saveBinding" />
      <PclButton size="sm" variant="ghost" :disabled="busy" @click="draft = bindingWithKey(draftOf(editing), unbound)">{{ t('keybindings.unbind') }}</PclButton>
      <PclButton size="sm" variant="ghost" :disabled="busy" @click="editingId = ''">{{ t('keybindings.cancel') }}</PclButton>
      <PclButton size="sm" variant="highlight" :disabled="busy || !draft.trim() || draft.trim() === draftOf(editing)" @click="saveBinding">{{ t('keybindings.save') }}</PclButton>
      <p>{{ t('keybindings.chooseKey') }}</p>
    </div>

    <div class="binding-summary">
      <button v-if="selectedKey" type="button" class="binding-filter" @click="selectedKey = ''">
        {{ t('keybindings.clearKey', { key: selectedLabel }) }} ×
      </button>
      <span role="status">{{ t('keybindings.results', { count: visible.length }) }}</span>
    </div>

    <p v-if="!visible.length" class="binding-empty">{{ t('keybindings.noResults') }}</p>
    <details v-for="group in groups" :key="group.id" class="binding-group" open>
      <summary>{{ group.label }} <small>{{ group.bindings.length }}</small></summary>
      <div v-for="binding in group.bindings" :key="binding.id" class="binding-row">
        <div class="binding-row__name">
          <strong>{{ nameOf(binding) }}</strong>
          <small>{{ binding.bindingId }}</small>
        </div>
        <button type="button" class="binding-row__key" :disabled="busy" :aria-label="t('keybindings.edit', { name: nameOf(binding) })" @click="edit(binding)">
          {{ displayBinding(binding) }}
        </button>
      </div>
    </details>
  </div>
</template>

<script setup lang="ts">
import { computed, nextTick, ref } from 'vue';
import { useI18n } from 'vue-i18n';
import PclButton from '../../components/PclButton.vue';
import PclInput from '../../components/PclInput.vue';
import { bindingKey, bindingWithKey, keyboard, mouse, unbound, type BindingKey } from './keybinding-layout';

interface BindingControl {
  id: string;
  bindingId: string;
  bindingGroup?: string;
  resolvedLabel?: string;
  label?: string;
  value?: string;
}

const props = defineProps<{
  controls: BindingControl[];
  busy: boolean;
  save: (control: BindingControl, value: string) => Promise<boolean>;
}>();
const { t } = useI18n();
const devices = ['keyboard', 'mouse'] as const;
const mode = ref<(typeof devices)[number]>('keyboard');
const query = ref('');
const selectedKey = ref('');
const editingId = ref('');
const draft = ref('');
const editor = ref<HTMLElement>();
const layout = computed(() => mode.value === 'keyboard' ? keyboard : [[mouse]]);
const editing = computed(() => props.controls.find(control => control.id === editingId.value));
const activeKey = computed(() => editing.value ? bindingKey(draft.value)?.modern : selectedKey.value);
const selectedLabel = computed(() => {
  const key = bindingKey(selectedKey.value);
  return key ? keyLabel(key) : selectedKey.value;
});

function nameOf(control: BindingControl) {
  return control.resolvedLabel || control.label || control.bindingId;
}

function draftOf(control: BindingControl) {
  return String(control.value ?? '');
}

function keyLabel(key: BindingKey) {
  if (key.modern.startsWith('key.mouse.')) {
    return ['left', 'right', 'middle'].includes(key.label) ? t('keybindings.mouseLabels.' + key.label) : key.label;
  }
  return key.label;
}

function displayBinding(control: BindingControl) {
  const [primary, modifier] = draftOf(control).split(':');
  if (primary === unbound.modern || primary === String(unbound.legacy)) return t('keybindings.unbound');
  const key = bindingKey(primary);
  const label = key ? keyLabel(key) : primary;
  return modifier && modifier !== 'NONE' ? modifier + ' + ' + label : label;
}

function groupName(id: string) {
  if (id === 'minecraft') return 'Minecraft';
  return id || t('keybindings.other');
}

const counts = computed(() => {
  const result = new Map<string, number>();
  for (const binding of props.controls) {
    const key = bindingKey(draftOf(binding));
    if (key) result.set(key.modern, (result.get(key.modern) || 0) + 1);
  }
  return result;
});

const visible = computed(() => {
  const terms = query.value.trim().toLowerCase().split(/\s+/).filter(Boolean);
  return props.controls.filter(binding => {
    if (selectedKey.value && bindingKey(draftOf(binding))?.modern !== selectedKey.value) return false;
    const text = [nameOf(binding), binding.bindingId, groupName(binding.bindingGroup || ''), displayBinding(binding), draftOf(binding)].join(' ').toLowerCase();
    return terms.every(term => text.includes(term));
  });
});

const groups = computed(() => {
  const result = new Map<string, BindingControl[]>();
  for (const binding of visible.value) {
    const id = binding.bindingGroup || '';
    const existing = result.get(id);
    if (existing) existing.push(binding);
    else result.set(id, [binding]);
  }
  return Array.from(result, ([id, bindings]) => ({ id, label: groupName(id), bindings })).sort((a, b) =>
    Number(b.id === 'minecraft') - Number(a.id === 'minecraft') || a.label.localeCompare(b.label),
  );
});

function setMode(device: (typeof devices)[number]) {
  if (mode.value === device) return;
  mode.value = device;
  selectedKey.value = '';
}

function selectKey(key: BindingKey) {
  if (editing.value) {
    draft.value = bindingWithKey(draft.value.trim() || draftOf(editing.value), key);
    return;
  }
  selectedKey.value = selectedKey.value === key.modern ? '' : key.modern;
}

async function edit(control: BindingControl) {
  editingId.value = control.id;
  draft.value = draftOf(control);
  mode.value = bindingKey(draft.value)?.modern.startsWith('key.mouse.') ? 'mouse' : 'keyboard';
    await nextTick();
    editor.value?.scrollIntoView({ block: 'nearest' });
    editor.value?.querySelector('input')?.focus({ preventScroll: true });
}

async function saveBinding() {
  const control = editing.value;
  const value = draft.value.trim();
  if (!control || props.busy || !value || value === draftOf(control)) return;
  if (await props.save(control, value)) {
    editingId.value = '';
    if (selectedKey.value) selectedKey.value = bindingKey(value)?.modern || '';
  }
}
</script>

<style scoped>
.binding-editor { display: grid; gap: 12px; min-width: 0; container-type: inline-size; }
.binding-toolbar, .binding-summary { display: flex; flex-wrap: wrap; align-items: center; justify-content: space-between; gap: 8px; }
.binding-toolbar > :last-child { width: min(100%, 280px); }
.binding-device { display: flex; gap: 2px; padding: 3px; border-radius: 5px; background: var(--pcl-c8); }
.binding-device button, .binding-filter { padding: 5px 10px; border: 1px solid transparent; border-radius: 4px; background: transparent; color: var(--pcl-muted); cursor: pointer; }
.binding-device button[aria-pressed="true"], .binding-filter { border-color: var(--pcl-border); background: var(--pcl-c6); color: var(--pcl-text); }
.binding-board { --key-unit: clamp(21px, calc((100cqw - 135px) / 22), 34px); display: flex; gap: 11px; min-width: 0; overflow-x: auto; padding: 10px; border: 1px solid var(--pcl-border); border-radius: 7px; background: var(--pcl-c8); }
.binding-board__section { display: grid; gap: 5px; flex: 0 0 auto; }
.binding-board__row { display: flex; gap: 4px; justify-content: center; min-height: 29px; }
.binding-key { width: calc(var(--key-width) * var(--key-unit) + (var(--key-width) - 1) * 4px); height: 29px; padding: 0 2px; border: 1px solid var(--pcl-border); border-bottom-width: 2px; border-radius: 4px; background: var(--pcl-c6); color: var(--pcl-text); font: 600 10px/1 var(--pcl-font); cursor: pointer; }
.binding-key--used { color: var(--pcl-c2); border-bottom-color: var(--pcl-c3); }
.binding-key--conflict { border-bottom-color: var(--pcl-c4); border-bottom-style: double; }
.binding-key:hover, .binding-key[aria-pressed="true"] { outline: 1px solid var(--pcl-c3); outline-offset: -1px; background: var(--pcl-card-bg); }
.binding-board--mouse .binding-key { width: auto; min-width: 32px; padding: 0 8px; }
.binding-edit { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; padding: 10px; border: 1px solid var(--pcl-border); border-radius: 5px; background: var(--pcl-c7); }
.binding-edit input { width: min(100%, 230px); }
.binding-edit p { flex-basis: 100%; margin: 0; }
.binding-edit p, .binding-summary, .binding-empty, small { color: var(--pcl-muted); font-size: 12px; }
.binding-group { border: 1px solid var(--pcl-border); border-radius: 5px; }
.binding-group summary { padding: 8px 10px; color: var(--pcl-text); font-weight: 600; cursor: pointer; }
.binding-group summary small { margin-left: 6px; }
.binding-row { display: flex; align-items: center; justify-content: space-between; gap: 8px; padding: 6px 10px; border-top: 1px solid var(--pcl-border); }
.binding-row__name { display: grid; gap: 2px; min-width: 0; overflow-wrap: anywhere; }
.binding-row__key { flex: 0 0 auto; max-width: 45%; padding: 5px 8px; border: 1px solid var(--pcl-border); border-radius: 4px; background: var(--pcl-c6); color: var(--pcl-text); overflow-wrap: anywhere; cursor: pointer; }
.binding-row__key:hover:not(:disabled) { border-color: var(--pcl-c3); }
.binding-row__key:disabled { opacity: .55; cursor: default; }
</style>
