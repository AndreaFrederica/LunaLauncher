<template>
  <PclCard v-if="android" :title="instance ? 'Android · 实例设置' : 'Android · 全局游戏设置'">
    <div class="android-controls">
      <label>图形渲染器
        <select v-model="renderer" :disabled="busy" @change="save">
          <option v-if="instance" value="inherit">跟随全局（{{ globalRenderer }}）</option>
          <option value="gl4es">Holy GL4ES · GLES 2</option>
          <option value="krypton">Krypton · NG-GL4ES</option>
        </select>
      </label>
      <label>触屏按键叠加层
        <select v-model="overlay" :disabled="busy" @change="save">
          <option v-if="instance" value="inherit">跟随全局（{{ globalOverlay }}）</option>
          <option value="on">开启</option><option value="off">关闭</option>
        </select>
      </label>
      <small>{{ error || '下次启动生效。游戏中按返回键可切换按键或退出。' }}</small>
    </div>
  </PclCard>
</template>
<script lang="ts">
import { onActivated, ref, watch } from 'vue';
// Both pages can remain mounted under v-show. Publish saved defaults immediately.
const globalRenderer = ref('Holy GL4ES');
const globalOverlay = ref('开启');
function publishDefaults(renderer?: string, overlay?: string) {
  globalRenderer.value = renderer === 'krypton' ? 'Krypton' : 'Holy GL4ES';
  globalOverlay.value = overlay === 'off' ? '关闭' : '开启';
}
</script>
<script setup lang="ts">
import { Platform } from 'quasar';
import { invoke } from '@tauri-apps/api/core';
import PclCard from './PclCard.vue';
const props = defineProps<{ instance?: string; active?: boolean }>();
const android = Platform.is.android && '__TAURI_INTERNALS__' in window;
const renderer = ref(''), overlay = ref(''), error = ref(''), busy = ref(true);

const key = () => props.instance ? 'android.game.instance.' + props.instance : 'android.game';
let revision = 0;
async function reload() {
  if (!android || (!props.instance && props.active === false)) return;
  const id = ++revision;
  busy.value = true;
  try {
    const values = await invoke<Record<string, Record<string, string>>>('get_neo_ui_preferences');
    if (revision !== id) return;
    const defaults = values?.['android.game'];
    publishDefaults(defaults?.renderer, defaults?.overlay);
    const choice = values?.[key()]?.renderer;
    renderer.value = choice === 'gl4es' || choice === 'krypton' ? choice : (props.instance ? 'inherit' : 'gl4es');
    overlay.value = values?.[key()]?.overlay || (props.instance ? 'inherit' : 'on');
    error.value = '';
  } catch (e) { error.value = String(e); }
  finally { if (id === revision) busy.value = false; }
}
watch(() => [props.instance, props.active], reload, { immediate: true });
onActivated(reload);
async function save() {
  busy.value = true;
  try {
    const setting = key();
    const value = { renderer: renderer.value, overlay: overlay.value };
    await invoke('set_neo_ui_preferences', { preferences: { [setting]: value } });
    if (setting === 'android.game') publishDefaults(value.renderer, value.overlay);
    error.value = '';
  } catch (e) { error.value = '保存失败 ' + String(e); }
  finally { busy.value = false; }
}
</script>
<style scoped>
.android-controls { display:grid; gap:12px; }
label { display:flex; align-items:center; flex-wrap:wrap; justify-content:space-between; gap:8px; }
select { border:1px solid currentColor; border-radius:6px; background:transparent; color:inherit; min-height:44px; padding:4px 8px; max-width:100%; }
small { opacity:.8; }
</style>
