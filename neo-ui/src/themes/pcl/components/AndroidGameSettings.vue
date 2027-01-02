<template>
  <PclCard v-if="android" :title="instance ? 'Android · 实例设置' : 'Android · 全局游戏设置'">
    <div class="android-controls">
      <div v-if="!instance" class="phone-layout">
        <strong>手机布局</strong>
        <div v-for="row in positions" :key="row.key" class="position-row">
          {{ row.title }}
          <div role="group" :aria-label="row.title">
            <button v-for="bottom in [false, true]" :key="String(bottom)" type="button"
              :aria-pressed="preferences[row.key] === bottom" @click="preferences[row.key] = bottom">
              {{ bottom ? '底部' : '顶部' }}
            </button>
          </div>
        </div>
        <small>在手机竖屏下立即生效，横屏和平板保留原布局。</small>
      </div>
      <label>Java 运行时
        <select v-model="javaRuntime" :disabled="busy" @change="save" @focus="refreshRuntimes">
          <option v-if="instance" value="inherit">跟随全局</option>
          <option value="auto">根据实例自动选择</option>
          <option value="builtin">内置 Java 17</option>
          <option v-for="(version, id) in runtimes" :key="id" :value="id">Java {{ version }} · {{ String(id).slice(0, 8) }}</option>
          <option v-if="missingRuntime" :value="javaRuntime" disabled>运行时已删除，请重新选择</option>
        </select>
      </label>
      <button type="button" @click="javaMenu?.manage()">管理 Java · 下载、导入与检测</button>
      <label>游戏图形后端
        <select v-model="graphicsBackend" :disabled="busy" @change="save">
          <option v-if="instance" value="inherit">跟随全局（{{ globalBackend }}）</option>
          <option v-for="(name, id) in backends" :key="id" :value="id">{{ name }}</option>
        </select>
      </label>
      <small>仅支持切换后端的游戏版本生效。原生 Vulkan 不经过 OpenGL 兼容层，旧版游戏继续使用 OpenGL。</small>
      <label>OpenGL 兼容层
        <select v-model="renderer" :disabled="busy" @change="save">
          <option v-if="instance" value="inherit">跟随全局（{{ globalRenderer }}）</option>
          <option v-for="(name, id) in renderers" :key="id" :value="id">{{ name }}</option>
        </select>
      </label>
      <AndroidDisplay :value="display" :global="globalDisplay" :instance="instance" :busy="busy" @save="saveDisplay" />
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
import { computed, onMounted, onUnmounted, onActivated, ref, watch } from 'vue';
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
const backends: Record<string, string> = { auto: '自动（由游戏决定）', vulkan: '原生 Vulkan', opengl: 'OpenGL' };
const globalDisplay = ref('');
const globalBackend = ref(backends.auto);
const globalRenderer = ref(renderers.gl4es);
const globalOverlay = ref('开启');
function publishDefaults(renderer?: string, overlay?: string, backend?: string) {
  globalBackend.value = backends[backend || 'auto'] || backends.auto;
  globalRenderer.value = renderer && Object.prototype.hasOwnProperty.call(renderers, renderer) ? renderers[renderer] : renderers.gl4es;
  globalOverlay.value = overlay === 'off' ? '关闭' : '开启';
}
</script>
<script setup lang="ts">
import { Platform } from 'quasar';
import { invoke } from '@tauri-apps/api/core';
import PclCard from './PclCard.vue';
import AndroidDisplay from './AndroidDisplay.vue';
import { neoUiPreferences as preferences } from '../../../neo-ui-preferences';
const positions = [
  { key: 'androidBottomNavigation', title: '导航栏位置' },
  { key: 'androidBottomLaunch', title: '首页启动区位置' },
] as const;
const display = ref('');
function saveDisplay(spec:string) { display.value = spec; void save(); }
const props = defineProps<{ instance?: string; active?: boolean }>();
const android = Platform.is.android && '__TAURI_INTERNALS__' in window;
const layout = ref('inherit');
const graphicsBackend = ref('auto');
const javaMenu = (window as Window & { LunaJava?: { list(): string; manage(): void } }).LunaJava;
const javaRuntime = ref('auto');
const runtimes = ref<Record<string, string>>({});
const missingRuntime = computed(() => !['auto', 'inherit', 'builtin'].includes(javaRuntime.value) && !runtimes.value[javaRuntime.value]);
function refreshRuntimes() {
  if (javaMenu) runtimes.value = JSON.parse(javaMenu.list());
}
onMounted(() => window.addEventListener('focus', refreshRuntimes));
onUnmounted(() => window.removeEventListener('focus', refreshRuntimes));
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
    publishDefaults(defaults?.renderer, defaults?.overlay, defaults?.graphicsBackend);
    globalDisplay.value = defaults?.display || '';
    display.value = values?.[key()]?.display || (props.instance ? 'inherit' : '');
    const backend = values?.[key()]?.graphicsBackend;
    graphicsBackend.value = backend && Object.prototype.hasOwnProperty.call(backends, backend) ? backend : (props.instance ? 'inherit' : 'auto');
    layout.value = values?.[key()]?.layout === 'instance' ? 'instance' : 'inherit';
    refreshRuntimes();
    javaRuntime.value = values?.[key()]?.javaRuntime || (props.instance ? 'inherit' : 'auto');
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
    const value = { display: display.value, graphicsBackend: graphicsBackend.value, javaRuntime: javaRuntime.value, renderer: renderer.value, overlay: overlay.value, ...(props.instance ? { layout: layout.value } : {}) };
    await invoke('set_neo_ui_preferences', { preferences: { [setting]: value } });
    if (setting === 'android.game') globalDisplay.value = value.display;
    if (setting === 'android.game') publishDefaults(value.renderer, value.overlay, value.graphicsBackend);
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
.phone-layout { display:none; }
@media (max-width:599px) and (orientation:portrait) {
  .phone-layout { display:grid; gap:5px; border-bottom:1px solid #8884; padding-bottom:10px; margin-bottom:6px; }
  .position-row { display:flex; align-items:center; justify-content:space-between; gap:6px; flex-wrap:wrap; }
  .position-row [role=group] { display:flex; gap:2px; background:var(--pcl-c8); border-radius:10px; padding:3px; }
  .position-row button { border:0; color:inherit; background:transparent; border-radius:8px; min-height:40px; min-width:64px; }
  .position-row button[aria-pressed=true] { background:var(--pcl-c3); color:white; font-weight:600; }
}
.android-controls { display:grid; gap:12px; }
label { display:flex; align-items:center; flex-wrap:wrap; justify-content:space-between; gap:8px; }
select { border:1px solid currentColor; border-radius:6px; background:transparent; color:inherit; min-height:44px; padding:4px 8px; max-width:100%; min-width:0; text-overflow:ellipsis; }
small { opacity:.8; }
</style>
