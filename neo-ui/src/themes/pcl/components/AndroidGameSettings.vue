<template>
  <PclCard v-if="android" :title="instance ? 'Android · 实例设置' : 'Android · 全局游戏设置'">
    <div class="android-controls">
      <label>图形渲染器
        <select v-model="renderer" :disabled="busy" @change="save">
          <option v-if="instance" value="inherit">跟随全局（{{ globalRenderer }}）</option>
          <option v-for="(name, id) in renderers" :key="id" :value="id">{{ name }}</option>
        </select>
      </label>
      <label>触屏按键叠加层
        <select v-model="overlay" :disabled="busy" @change="save">
          <option v-if="instance" value="inherit">跟随全局（{{ globalOverlay }}）</option>
          <option value="on">开启</option><option value="off">关闭</option>
        </select>
      </label>
      <label v-if="instance">按键布局
        <select v-model="layout" :disabled="busy" @change="save">
          <option value="inherit">跟随全局</option>
          <option value="instance">此实例独立</option>
        </select>
      </label>
      <button v-if="!instance" type="button" @click="remoteSession">远程测试 · 管理本次授权</button>
      <small v-if="error">{{ error }}</small>
      <small v-else>
        <template v-if="instance && layout === 'instance'">首次独立启动会复制全局的三个槽位和当前选择。切回全局会保留独立布局。</template>
        <template v-else>游戏内编辑和切换槽位会影响所有跟随全局的实例。</template>
        设置下次启动生效。游戏中点手柄图标或按返回键编辑布局。
      </small>
    </div>
  </PclCard>
</template>
<script lang="ts">
import { onActivated, ref, watch } from 'vue';
// Both pages can remain mounted under v-show. Publish saved defaults immediately.
const renderers: Record<string,string> = {
  gl4es: 'Holy GL4ES · GLES 2',
  mobileglues: 'MobileGlues · SFPEW（实验）',
  'mobileglues-angle': 'MobileGlues + ANGLE · SFPEW（实验）',
  krypton: 'Krypton · NG-GL4ES',
  vgpu: 'VGPU · 实验',
  angle: 'Holy GL4ES + ANGLE · 实验',
  zink: 'Zink · Vulkan · 实验',
};
const globalRenderer = ref(renderers.gl4es);
const globalOverlay = ref('开启');
function publishDefaults(renderer?: string, overlay?: string) {
  globalRenderer.value = renderer && Object.prototype.hasOwnProperty.call(renderers, renderer) ? renderers[renderer] : renderers.gl4es;
  globalOverlay.value = overlay === 'off' ? '关闭' : '开启';
}
</script>
<script setup lang="ts">
import { Platform } from 'quasar';
import { invoke } from '@tauri-apps/api/core';
import PclCard from './PclCard.vue';
const props = defineProps<{ instance?: string; active?: boolean }>();
const android = Platform.is.android && '__TAURI_INTERNALS__' in window;
const layout = ref('inherit');
const renderer = ref(''), overlay = ref(''), error = ref(''), busy = ref(true);

const key = () => props.instance ? 'android.game.instance.' + props.instance : 'android.game';
let revision = 0;
function remoteSession() {
  const host = (window as Window & { LunaRemote?: { manage(): void } }).LunaRemote;
  if (host) host.manage();
  else error.value = '请更新 Android 调试包后重试';
}
async function reload() {
  if (!android || (!props.instance && props.active === false)) return;
  const id = ++revision;
  busy.value = true;
  try {
    const values = await invoke<Record<string, Record<string, string>>>('get_neo_ui_preferences');
    if (revision !== id) return;
    const defaults = values?.['android.game'];
    publishDefaults(defaults?.renderer, defaults?.overlay);
    layout.value = values?.[key()]?.layout === 'instance' ? 'instance' : 'inherit';
    const choice = values?.[key()]?.renderer;
    renderer.value = choice && Object.prototype.hasOwnProperty.call(renderers, choice) ? choice : (props.instance ? 'inherit' : 'gl4es');
    overlay.value = values?.[key()]?.overlay || (props.instance ? 'inherit' : 'on');
    error.value = '';
  } catch (e) { error.value = String(e); }
  finally { if (id === revision) busy.value = false; }
}
watch(() => [props.instance, props.active], reload, { immediate: true });
onActivated(reload);
async function save() {
  const id = ++revision;
  busy.value = true;
  try {
    const setting = key();
    const value = { renderer: renderer.value, overlay: overlay.value, ...(props.instance ? { layout: layout.value } : {}) };
    await invoke('set_neo_ui_preferences', { preferences: { [setting]: value } });
    if (setting === 'android.game') publishDefaults(value.renderer, value.overlay);
    if (id === revision) error.value = '';
  } catch (e) {
    if (id === revision) {
      await reload();
      if (id + 1 === revision) error.value = '保存失败 ' + String(e);
    }
  } finally { if (id === revision) busy.value = false; }
}
</script>
<style scoped>
.android-controls { display:grid; gap:12px; }
label { display:flex; align-items:center; flex-wrap:wrap; justify-content:space-between; gap:8px; }
select { border:1px solid currentColor; border-radius:6px; background:transparent; color:inherit; min-height:44px; padding:4px 8px; max-width:100%; min-width:0; text-overflow:ellipsis; }
small { opacity:.8; }
</style>
