<template>
  <div ref="target" class="resource-file-drop" :class="{ dragging }">
    <div class="resource-file-drop__actions">
      <span role="status">{{ t(installing ? 'resource.installing' : 'resource.dropFiles') }}</span>
      <q-btn flat dense :disable="busy || installing" icon="folder_open" :label="t('resource.chooseFile')" @click="chooseFile" />
    </div>
    <div v-if="error" class="resource-file-drop__error" role="alert">{{ error }}</div>
    <slot />
  </div>
</template>

<script setup lang="ts">
import { ref } from 'vue';
import { useI18n } from 'vue-i18n';
import { installResourceFile, useResourceFileDrop } from '../common/runtime/resource-file-drop';
import { pickPclFile } from '../themes/pcl/composables/usePclFileDialog';

const props = defineProps<{
  instance: string;
  kind: string;
  busy: boolean;
  execute: (operation: string, parameters?: Record<string, unknown>) => Promise<any>;
}>();
const emit = defineEmits<{ installed: [] }>();
const { t } = useI18n();
const target = ref<HTMLElement | null>(null);
const installing = ref(false);
const error = ref('');
const dragging = useResourceFileDrop(target, paths => void install(paths));

async function chooseFile() {
  const path = await pickPclFile({ title: t('resource.chooseInstallTitle') });
  if (path) await install([path]);
}

async function install(paths: string[]) {
  if (props.busy || installing.value || !paths.length) return;
  const { instance, kind, execute } = props;
  installing.value = true;
  error.value = '';
  const failures: string[] = [];
  try {
    for (const source of new Set(paths)) {
      try {
        await installResourceFile(execute, { instance, kind, source });
      } catch (exception) {
        const name = source.split(/[\\/]/).pop() || source;
        failures.push(`${name} · ${String(exception)}`);
      }
    }
    emit('installed');
  } finally {
    error.value = failures.join('\n');
    installing.value = false;
  }
}
</script>

<style scoped>
.resource-file-drop__actions {
  display: flex;
  align-items: center;
  justify-content: space-between;
  flex-wrap: wrap;
}
.resource-file-drop.dragging { outline: 2px solid currentColor; }
.resource-file-drop__error { color: var(--q-negative); white-space: pre-line; }
</style>
