<template>
  <fieldset v-if="entry && !isInstance" class="java-pins" :disabled="busy || saving || !automatic || !paths">
    <legend>按主版本固定 Java 路径</legend>
    <p v-if="!paths" role="alert">无法读取固定路径，未更改原有配置。</p>
    <template v-else>
      <label v-for="major in majors" :key="major">
        <span>Java {{ major }}</span>
        <input :value="draft[major] ?? paths[major] ?? ''" placeholder="自动检测" spellcheck="false"
          @input="edit(major, $event)" />
      </label>
      <div v-if="Object.keys(draft).length" class="actions">
        <button type="button" @click="discard">取消</button>
        <button type="button" @click="save">保存</button>
      </div>
      <p v-if="error" role="alert">{{ error }}</p>
    </template>
  </fieldset>
</template>

<script setup lang="ts">
import { computed, ref, watch } from 'vue';

const props = defineProps<{
  settings: { key: string; value: unknown }[];
  scope: Record<string, unknown>;
  busy: boolean;
  execute: (op: string, params: Record<string, unknown>) => Promise<unknown>;
}>();
const emit = defineEmits<{ changed: [] }>();
const majors = [8, 17, 21, 25];
const isInstance = computed(() => props.scope.scope === 'instance' || Boolean(props.scope.instance));
const entry = computed(() => props.settings.find(item => item.key === 'PinnedJavaPaths'));
const automatic = computed(() => props.settings.find(item => item.key === 'AutomaticJavaSwitch')?.value !== false);
const draft = ref<Record<number, string>>({});
const saving = ref(false);
const error = ref('');
const confirmed = ref<string>();
let scopeRevision = 0;
const paths = computed<Record<string, string> | null>(() => {
  try {
    const value = JSON.parse(String(confirmed.value ?? entry.value?.value ?? '{}'));
    if (!value || typeof value !== 'object' || Array.isArray(value)) return null;
    return Object.values(value).every(path => typeof path === 'string') ? value : null;
  } catch {
    return null;
  }
});

function edit(major: number, event: Event) {
  draft.value[major] = (event.target as HTMLInputElement).value;
}
function discard() {
  draft.value = {};
  error.value = '';
}
watch([() => props.scope.scope, () => props.scope.instance], () => {
  scopeRevision++;
  confirmed.value = undefined;
  saving.value = false;
  discard();
}, { flush: 'sync' });
watch(() => entry.value?.value, value => {
  if (value !== undefined) confirmed.value = undefined;
});

async function save() {
  if (!entry.value || !paths.value || isInstance.value || saving.value || props.busy || !automatic.value) return;
  const revision = scopeRevision;
  const next = { ...paths.value };
  for (const [major, text] of Object.entries(draft.value)) {
    const path = text.trim();
    if (path) next[major] = path;
    else delete next[major];
  }
  saving.value = true;
  error.value = '';
  try {
    const value = JSON.stringify(next);
    const result = await props.execute('settings.set', { ...props.scope, key: 'PinnedJavaPaths', value }) as
      { key?: string; value?: unknown; redacted?: boolean } | null;
    if (revision !== scopeRevision) return;
    if (result?.key !== 'PinnedJavaPaths' || result.redacted || result.value !== value)
      throw new Error('保存后的 Java 路径与提交内容不一致，请刷新后重试。');
    // A second edit can start before the parent refreshes its settings snapshot.
    confirmed.value = value;
    discard();
    emit('changed');
  } catch (cause) {
    if (revision === scopeRevision) error.value = String(cause);
  } finally {
    if (revision === scopeRevision) saving.value = false;
  }
}
</script>

<style scoped>
.java-pins { min-width: 0; display: grid; gap: 8px; margin: 12px 0; padding: 0; border: 0; color: inherit; }
legend { padding: 0 0 8px; font-weight: 600; }
label { display: grid; grid-template-columns: 5em minmax(0, 1fr); align-items: center; }
input, button { min-width: 0; color: inherit; background: transparent; border: 1px solid currentColor; border-radius: 4px; padding: 6px 10px; font: inherit; }
.actions { display: flex; justify-content: flex-end; gap: 8px; }
button { cursor: pointer; }
:disabled:not(fieldset) { opacity: .6; cursor: default; }
</style>
