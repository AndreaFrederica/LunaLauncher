<template>
  <aside class="sidebar moveable" role="navigation" aria-label="XMCL sidebar">
    <div class="sidebar__pcl-brand" aria-label="Luna Launcher Neo UI">
      <img class="sidebar__pcl-mark" :src="lunaLogo" alt="Luna Launcher" />
      <span><strong>Luna Launcher</strong><small>Neo UI</small></span>
    </div>
    <div class="sidebar__section">
      <button class="sidebar-back-btn" :aria-label="t('nav.back')" @click="emit('back')"><span class="material-icons">arrow_back</span></button>
      <button class="sidebar-item" :class="{ active: page === 'accounts' }" :aria-label="t('nav.accounts')" @click="emit('navigate', 'accounts')"><span class="sidebar-item__content"><span class="material-icons">person</span><span class="sidebar-item__label">{{ t('nav.accounts') }}</span></span></button>
      <button class="sidebar-item" :class="{ active: page === 'store' || page === 'pcl-download' }" :aria-label="t('nav.downloads')" @click="emit('navigate', 'pcl-download')"><span class="sidebar-item__content"><span class="material-icons">store</span><span class="sidebar-item__label">{{ t('nav.downloads') }}</span></span></button>
    </div>
    <div class="sidebar__divider" />
    <div class="sidebar__instances" role="group" :aria-label="t('nav.instances')">
      <div v-for="instance in instances" :key="instance.id" class="sidebar-instance" :class="{ dragging: dragging === instance.id }">
        <q-menu context-menu touch-position>
          <q-list><q-item clickable v-close-popup @click.stop="inferName?.(instance)">
            <q-item-section>{{ t('instance.inferName') }}</q-item-section>
          </q-item></q-list>
        </q-menu>
        <button class="sidebar-item sidebar-instance__button" :class="{ active: selected?.id === instance.id, running: instance.running }" :title="instance.name" draggable="true" @click="emit('select', instance)" @dblclick="emit('launch', instance)" @dragstart="dragging = instance.id" @dragend="dragging = ''" @drop.prevent="onDrop(instance)">
          <span class="sidebar-instance__indicator" />
          <span class="sidebar-instance__content"><span class="sidebar-instance__icon"><img :src="icons[instance.id] || fallback" :alt="instance.name" draggable="false" /><InstanceFormatBadge :instance="instance" /></span><span class="sidebar-instance__name">{{ instance.name?.trim() || instance.id }}</span><span v-if="instance.running" class="sidebar-instance__status"><span class="material-icons">play_arrow</span></span></span>
        </button>
      </div>
      <button id="create-instance-button" class="sidebar-item sidebar-add" :aria-label="t('nav.addInstance')" @click="emit('add')"><span class="sidebar-item__content"><span class="material-icons">add</span><span class="sidebar-item__label">{{ t('nav.addInstance') }}</span></span></button>
    </div>
    <div class="sidebar__divider" />
    <div class="sidebar__section sidebar__bottom">
      <button class="sidebar-item" :class="{ active: page === 'multiplayer' }" :aria-label="t('nav.multiplayer')" @click="emit('navigate', 'multiplayer')"><span class="sidebar-item__content"><span class="material-icons">hub</span><span class="sidebar-item__label">{{ t('nav.multiplayer') }}</span></span></button>
      <button class="sidebar-item" :class="{ active: page === 'settings' || page === 'pcl-settings' }" :aria-label="t('nav.settings')" @click="emit('navigate', 'pcl-settings')"><span class="sidebar-item__content"><span class="material-icons">settings</span><span class="sidebar-item__label">{{ t('nav.settings') }}</span></span></button>
    </div>
    <div class="sidebar__pcl-launch">
      <div class="sidebar__pcl-account"><span class="material-icons">account_circle</span><span><strong>{{ t('nav.offlineAccount') }}</strong><small>{{ t('nav.ready') }}</small></span></div>
      <button class="sidebar__pcl-launch-button" :disabled="!selected || selected.running" @click="selected && emit('launch', selected)"><span class="material-icons">play_arrow</span>{{ selected?.running ? t('nav.running') : t('nav.launch') }}</button>
      <small class="sidebar__pcl-version">{{ selected?.runtime?.minecraft || selected?.minecraftVersion || t('nav.noInstance') }}</small>
    </div>
  </aside>
</template>
<script setup lang="ts">
import { inject as injectAction } from 'vue';
const inferName = injectAction<(instance:any)=>Promise<void>>('inferInstanceName');

import { ref } from 'vue';
import { useI18n } from 'vue-i18n';
import fallback from '../assets/minecraft.webp';
import lunaLogo from '../../../assets/luna-launcher.png';
import InstanceFormatBadge from '../../../components/InstanceFormatBadge.vue';
defineProps<{ instances: any[]; selected: any; icons: Record<string, string>; page: string }>();
const emit = defineEmits<{ navigate: [page: string]; select: [instance: any]; launch: [instance: any]; back: []; add: [] }>();
const { t } = useI18n();
const dragging = ref('');
function onDrop(target: any) { if (dragging.value && dragging.value !== target.id) emit('select', target); dragging.value = ''; }
</script>
<style scoped>
.sidebar{position:fixed;top:38px;bottom:8px;left:8px;z-index:30;min-width:80px;width:80px;display:flex;flex-direction:column;align-items:stretch;border-radius:var(--surface-menu-item-radius,12px);padding:8px 0;overflow:hidden;background:rgba(24,24,28,.72);backdrop-filter:blur(18px);color:#eee;box-shadow:0 8px 32px rgba(0,0,0,.18)}.sidebar__pcl-brand,.sidebar__pcl-launch,.sidebar__pcl-account,.sidebar__pcl-version,.sidebar__pcl-mark,.sidebar-item__label,.sidebar-instance__name{display:none}
.sidebar__section{display:flex;flex-direction:column;align-items:center;flex-shrink:0;padding:0 4px}.sidebar__instances{flex:1 1 auto;min-height:0;overflow-y:auto;overflow-x:hidden;padding:0 4px;scrollbar-width:none}.sidebar__instances::-webkit-scrollbar{display:none}.sidebar__divider{margin:6px 16px;height:2px;border-radius:1px;background:rgba(255,255,255,.12);flex-shrink:0}.sidebar-back-btn{display:flex;align-items:center;justify-content:center;width:56px;height:32px;margin:4px auto 8px;padding:0;border:0;border-radius:8px;background:transparent;color:inherit;cursor:pointer}.sidebar-back-btn:hover{background:rgba(255,255,255,.12)}.sidebar-item{position:relative;display:block;width:48px;height:48px;padding:0;border:0;background:transparent;margin:4px auto;flex-shrink:0;color:inherit;cursor:pointer}.sidebar-item__content{position:relative;display:flex;align-items:center;justify-content:center;width:48px;height:48px;border-radius:50%;background:transparent;transition:border-radius .2s,background-color .2s,color .2s;overflow:hidden}.sidebar-item:hover .sidebar-item__content,.sidebar-item.active .sidebar-item__content{border-radius:16px;background:rgba(255,255,255,.16)}.sidebar-item.active .sidebar-item__content{background:#4caf50;color:#fff}.sidebar-item::before{content:'';position:absolute;left:-12px;top:50%;width:4px;height:0;border-radius:0 4px 4px 0;background:#fff;transform:translateY(-50%);transition:height .2s;opacity:.85}.sidebar-item:hover::before{height:20px}.sidebar-item.active::before{height:36px}.sidebar-instance{position:relative;width:100%;height:56px;display:flex;align-items:center;justify-content:center;flex-shrink:0}.sidebar-instance__button{position:relative;margin:0}.sidebar-instance__content{position:relative;display:flex;align-items:center;justify-content:center;width:48px;height:48px;border-radius:50%;overflow:hidden;background:transparent;transition:border-radius .2s,box-shadow .2s}.sidebar-instance__button:hover .sidebar-instance__content,.sidebar-instance__button.active .sidebar-instance__content{border-radius:16px}.sidebar-instance__button.active .sidebar-instance__content{box-shadow:0 0 0 2px #4caf50}.sidebar-instance__content img{width:100%;height:100%;object-fit:contain;user-select:none}.sidebar-instance__indicator{position:absolute;left:-12px;top:50%;width:4px;height:0;border-radius:0 4px 4px 0;background:#fff;transform:translateY(-50%);transition:height .2s;opacity:.85}.sidebar-instance__button:hover .sidebar-instance__indicator{height:20px}.sidebar-instance__button.active .sidebar-instance__indicator{height:36px}.sidebar-instance__status{position:absolute;right:2px;bottom:2px;width:20px;height:20px;display:flex;align-items:center;justify-content:center;border:2px solid #202024;border-radius:50%;background:#4caf50}.sidebar-instance__status .material-icons{font-size:14px}.sidebar-add{--item-color:#4caf50}.dragging{opacity:.5}.sidebar__bottom{margin-top:auto}.material-icons{font-size:23px;line-height:1}
[data-neo-shell="pcl"] .sidebar__pcl-brand,[data-neo-shell="pcl"] .sidebar__pcl-launch,[data-neo-shell="pcl"] .sidebar__pcl-account,[data-neo-shell="pcl"] .sidebar__pcl-version,[data-neo-shell="pcl"] .sidebar__pcl-mark,[data-neo-shell="pcl"] .sidebar-item__label,[data-neo-shell="pcl"] .sidebar-instance__name{display:flex}
[data-neo-shell="pcl"] .sidebar{top:48px;bottom:0;left:0;width:300px;min-width:300px;border-radius:0;padding:0 20px;background:#f7f9fc;color:#2f4052;box-shadow:3px 0 15px rgba(28,48,68,.12);backdrop-filter:none}
[data-neo-shell="pcl"] .sidebar__pcl-brand{align-items:center;gap:10px;height:74px;border-bottom:1px solid #dce4ec;color:#31577b}
[data-neo-shell="pcl"] .sidebar__pcl-mark{align-items:center;justify-content:center;width:34px;height:34px;border-radius:8px;background:#fff;object-fit:contain;box-shadow:0 4px 10px rgba(47,110,170,.25)}
[data-neo-shell="pcl"] .sidebar__pcl-brand strong{font-size:14px;font-weight:700;white-space:nowrap}[data-neo-shell="pcl"] .sidebar__pcl-brand small{display:block;margin-top:2px;color:#8493a3;font-size:10px;letter-spacing:.08em;text-transform:uppercase}
[data-neo-shell="pcl"] .sidebar__section{align-items:stretch;padding:14px 0 8px;gap:3px}[data-neo-shell="pcl"] .sidebar-back-btn{display:none}
[data-neo-shell="pcl"] .sidebar-item{width:100%;height:39px;margin:0;color:#526477;text-align:left}[data-neo-shell="pcl"] .sidebar-item__content{width:100%;height:39px;justify-content:flex-start;gap:11px;border-radius:6px;padding:0 12px;background:transparent}[data-neo-shell="pcl"] .sidebar-item:hover .sidebar-item__content{background:#e8f0f7;color:#2f6eaa}[data-neo-shell="pcl"] .sidebar-item.active .sidebar-item__content{background:#dcecf8;color:#24679d}[data-neo-shell="pcl"] .sidebar-item.active .sidebar-item__content .material-icons{color:#2d78b2}[data-neo-shell="pcl"] .sidebar-item::before{display:none}[data-neo-shell="pcl"] .sidebar-item__label{font-size:13px;font-weight:600}
[data-neo-shell="pcl"] .sidebar__divider{height:1px;margin:6px 0;background:#dce4ec}[data-neo-shell="pcl"] .sidebar__instances{padding:7px 0;scrollbar-width:thin}[data-neo-shell="pcl"] .sidebar-instance{height:54px;justify-content:stretch}[data-neo-shell="pcl"] .sidebar-instance__button{height:48px}[data-neo-shell="pcl"] .sidebar-instance__content{width:100%;height:48px;border-radius:6px;justify-content:flex-start;gap:11px;padding:0 9px;background:transparent}[data-neo-shell="pcl"] .sidebar-instance__button:hover .sidebar-instance__content{background:#e8f0f7}[data-neo-shell="pcl"] .sidebar-instance__button.active .sidebar-instance__content{border-radius:6px;box-shadow:inset 3px 0 #3c8bc9;background:#e0eef8}[data-neo-shell="pcl"] .sidebar-instance__content img{width:34px;height:34px;border-radius:5px}[data-neo-shell="pcl"] .sidebar-instance__name{overflow:hidden;text-overflow:ellipsis;white-space:nowrap;color:#314b63;font-size:13px;font-weight:600}[data-neo-shell="pcl"] .sidebar-instance__indicator{display:none}[data-neo-shell="pcl"] .sidebar-instance__status{right:9px;bottom:7px;width:16px;height:16px;border:2px solid #f7f9fc;background:#55a96a}[data-neo-shell="pcl"] .sidebar-instance__status .material-icons{font-size:10px}
[data-neo-shell="pcl"] .sidebar-add{margin-top:4px}[data-neo-shell="pcl"] .sidebar-add .sidebar-item__content{border:1px dashed #a9bbca;color:#4d7899}[data-neo-shell="pcl"] .sidebar__bottom{margin-top:0;padding-top:8px}[data-neo-shell="pcl"] .sidebar__pcl-launch{display:block;margin:13px 0 18px;padding-top:14px;border-top:1px solid #dce4ec}[data-neo-shell="pcl"] .sidebar__pcl-account{align-items:center;gap:10px;padding:0 5px 12px;color:#49677f}[data-neo-shell="pcl"] .sidebar__pcl-account>.material-icons{font-size:30px;color:#6d9bc0}[data-neo-shell="pcl"] .sidebar__pcl-account strong{display:block;font-size:12px}[data-neo-shell="pcl"] .sidebar__pcl-account small{display:block;margin-top:2px;color:#8c9aaa;font-size:10px}[data-neo-shell="pcl"] .sidebar__pcl-launch-button{display:flex;align-items:center;justify-content:center;gap:7px;width:100%;height:44px;border:0;border-radius:5px;background:linear-gradient(135deg,#4d9bce,#3478ad);color:#fff;font:inherit;font-size:14px;font-weight:700;box-shadow:0 4px 10px rgba(52,120,173,.23);cursor:pointer}[data-neo-shell="pcl"] .sidebar__pcl-launch-button:hover{filter:brightness(1.07)}[data-neo-shell="pcl"] .sidebar__pcl-launch-button:disabled{opacity:.58;cursor:not-allowed}[data-neo-shell="pcl"] .sidebar__pcl-version{justify-content:center;margin-top:8px;color:#8696a5;font-size:10px}
.sidebar-instance__icon { position: relative; display: inline-flex; width: 34px; height: 34px; flex: 0 0 34px; }
.sidebar-instance__icon img { width: 100%; height: 100%; border-radius: 5px; object-fit: contain; }
.sidebar-instance__icon :deep(.instance-format-badge) { right: 0; bottom: 0; transform: scale(.72); transform-origin: bottom right; }
</style>
