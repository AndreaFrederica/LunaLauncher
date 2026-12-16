<template>
  <q-dialog v-model="shown">
    <q-card style="width:460px;max-width:92vw">
      <q-card-section>
        <strong>导入整合包</strong>
        <q-input :model-value="path" @update:model-value="path = String($event ?? '')" autofocus label="本地文件路径或下载地址" />
        <PackPreview :source="path" />
        <q-input :model-value="name" @update:model-value="name = String($event ?? '')" label="实例名称" placeholder="留空自动识别" />
      </q-card-section>
      <q-card-actions align="right">
        <q-btn flat v-close-popup label="取消" />
        <q-btn color="primary" :disable="!path.trim()" label="导入" @click="submit" />
      </q-card-actions>
    </q-card>
  </q-dialog>
</template>
<script setup lang="ts">
import { ref } from 'vue';
import PackPreview from './PackPreview.vue';
const shown = defineModel<boolean>();
const emit = defineEmits<{ submit: [source: string, name: string] }>();
const path = ref(''), name = ref('');
function submit() {
  emit('submit', path.value.trim(), name.value.trim());
  shown.value = false;
  name.value = path.value = '';
}
</script>
