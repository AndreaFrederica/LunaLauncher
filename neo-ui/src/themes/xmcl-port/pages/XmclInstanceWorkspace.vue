<template>
  <section class="instance-workspace">
    <div class="instance-hero">
      <div class="instance-hero-icon"><img :src="icon || fallback" :alt="instance.name" /></div>
      <div class="instance-hero-copy"><div class="eyebrow">{{ t('ui.instanceWorkspace') }}</div><h1>{{ instance.name }}</h1><p>{{ details?.minecraftVersion || instance.runtime?.minecraft || 'Minecraft' }} · {{ instance.type || t('xmcl.instance.client') }}<span v-if="details?.root"> · {{ details.root }}</span></p></div>
      <div class="instance-hero-actions"><q-btn flat icon="folder_open" :label="t('xmcl.instance.openFolder')" :disable="busy" @click="emit('open-folder')" /><q-btn flat icon="tune" :label="t('xmcl.instance.settings')" :disable="busy" @click="emit('settings')" /><q-btn color="positive" icon="play_arrow" :label="t('xmcl.instance.launch')" :disable="busy || instance.running" @click="emit('launch')" /></div>
    </div>
    <div v-if="!hideToolbar" class="workspace-toolbar"><q-btn-toggle v-model="section" flat toggle-color="primary" :options="workspaceSections" /><q-space/><q-btn flat icon="more_horiz" :label="t('xmcl.instance.moreActions')" @click="moreShown=true" /></div>
        <XmclInstanceOverviewSection v-show="section === 'overview'" />
        <ManagedPackPanel v-if="section === 'pack' && packTarget" :key="packTarget"
          :instance="packTarget" :name="instance.name" :execute="execute" :busy="busy"
          :running="instance.running || details?.running" @updated="emit('refresh')" />
        <XmclInstanceResourcesSection v-show="section === 'resources'" />
        <XmclInstanceComponentsSection v-show="section === 'components'" />
        <XmclInstanceConsoleSection v-show="section === 'console'" />
        <XmclInstanceProvenanceSection v-if="isExternal" v-show="section === 'provenance'" :instance="instance" />
    <XmclInstanceActionsDialog @delete="emit('delete')" @change-icon="emit('change-icon', $event)" />
    <XmclInstanceVersionDialog />
  </section>
</template>
<script setup lang="ts">
import { useInstanceDraft } from '../../../common/launcher-session';
import { computed, provide, ref, toRef, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import XmclHomeGrid from './XmclHomeGrid.vue';
import XmclResourceWorkspace from './XmclResourceWorkspace.vue';
import ResourceUpdatesPanel from '../../../components/ResourceUpdatesPanel.vue';
import InstanceExtras from '../../../components/InstanceExtras.vue';
import InstanceLogViewer from '../../../components/InstanceLogViewer.vue';
import LogUploadButton from '../../../components/LogUploadButton.vue';
import fallback from '../assets/minecraft.webp';
import { XmclInstanceContextKey } from './XmclInstanceContext';
import XmclInstanceActionsDialog from './XmclInstanceActionsDialog.vue';
import XmclInstanceVersionDialog from './XmclInstanceVersionDialog.vue';
import XmclInstanceOverviewSection from './XmclInstanceOverviewSection.vue';
import ManagedPackPanel from '../../../components/ManagedPackPanel.vue';
import { managedPackTarget } from '../../../common/managed-pack';
import XmclInstanceResourcesSection from './XmclInstanceResourcesSection.vue';
import XmclInstanceComponentsSection from './XmclInstanceComponentsSection.vue';
import XmclInstanceConsoleSection from './XmclInstanceConsoleSection.vue';
import XmclInstanceProvenanceSection from './XmclInstanceProvenanceSection.vue';
const props=defineProps<{instance:any;details:any;icon?:string;components:any[];componentError?:string;notes:string;busy:boolean;execute:(op:string,p?:Record<string,unknown>)=>Promise<any>;consoleLines:string[];consoleState:string;logFiles:any[];fileLog:string;initialSection?:string;initialResourceKind?:string;hideToolbar?:boolean}>();
const { t } = useI18n();
const emit=defineEmits<{launch:[];'open-folder':[];settings:[];delete:[];'change-icon':[iconKey?:string];'save-notes':[notes:string];refresh:[];'connect-console':[];'clear-console':[];'read-log':[file:string];'component-enabled':[component:any,enabled:boolean];'component-version':[component:any,version:string];action:[op:string]}>();
const section=ref(props.initialSection || 'overview'), resourceKind=ref(props.initialResourceKind || 'mods'), localNotes=ref(props.notes), follow=ref(true), moreShown=ref(false), versionShown=ref(false), editing=ref<any>(null), version=ref('');
const isExternal = computed(() => props.instance?.format === 'vanilla-compatible' || props.instance?.vanillaCompatible === true);
const packTarget = computed(() => managedPackTarget(props.instance, props.details));
watch(packTarget, target => { if (!target && section.value === 'pack') section.value = 'overview'; });
const workspaceSections = computed(() => {
  const sections = [
    { label: t('xmcl.instance.overview'), value: 'overview' },
    { label: t('xmcl.instance.resources'), value: 'resources' },
    { label: t('xmcl.instance.components'), value: 'components' },
    { label: t('xmcl.instance.console'), value: 'console' },
  ];
  if (packTarget.value) sections.push({ label: t('managedPack.title'), value: 'pack' });
  if (isExternal.value) sections.push({ label: '来源痕迹', value: 'provenance' });
  return sections;
});
const resourceKinds=[{label:t('resource.kinds.mods'),value:'mods'},{label:t('resource.kinds.resourcepacks'),value:'resourcepacks'},{label:t('resource.kinds.shaderpacks'),value:'shaderpacks'},{label:t('resource.kinds.datapacks'),value:'datapacks'},{label:t('resource.kinds.schematics'),value:'schematics'}]; const actions=[{op:'inferName',label:t('instance.inferName'),icon:'search'},{op:'rename',label:t('xmcl.instance.rename'),icon:'edit'},{op:'copy',label:t('xmcl.instance.copy'),icon:'content_copy'},{op:'group',label:t('xmcl.instance.group'),icon:'folder'},{op:'update',label:t('xmcl.instance.update'),icon:'system_update'},{op:'verify',label:t('xmcl.instance.verify'),icon:'verified'},{op:'stop',label:t('xmcl.instance.stop'),icon:'stop'}];
useInstanceDraft(() => props.instance?.id, () => localNotes.value !== props.notes,
  () => { localNotes.value = props.notes; }, () => localNotes.value);
watch([() => props.instance?.id, () => props.notes], ([id, value], [previousId, previous]) => {
  if (id !== previousId || localNotes.value === previous) localNotes.value = value;
});
watch(()=>props.initialSection,v=>{if(v) section.value=v;});
watch(()=>props.initialResourceKind,v=>{if(v) resourceKind.value=v || 'mods';});
function goResource(kind:string){if(kind==='save'){section.value='overview';return;}resourceKind.value=kind;section.value='resources';}
function action(item:any){emit('action', item.op);}
function editComponent(component:any){editing.value=component;version.value=component.version || '';versionShown.value=true;}
function saveVersion(){if(editing.value && version.value.trim())emit('component-version',editing.value,version.value.trim());versionShown.value=false;}

provide(XmclInstanceContextKey, {
  t,
  props,
  emit,
  instance: props.instance,
  details: props.details,
  icon: props.icon,
  fallback,
  components: props.components,
  componentError: props.componentError,
  notes: props.notes,
  busy: toRef(props, 'busy'),
  execute: props.execute,
  consoleLines: props.consoleLines,
  consoleState: props.consoleState,
  logFiles: props.logFiles,
  fileLog: props.fileLog,
  initialSection: props.initialSection,
  initialResourceKind: props.initialResourceKind,
  hideToolbar: props.hideToolbar,
  section,
  resourceKind,
  localNotes,
  follow,
  moreShown,
  versionShown,
  editing,
  version,
  resourceKinds,
  actions,
  goResource,
  action,
  editComponent,
  saveVersion,
});
</script>
<style>
.instance-workspace{width:100%;min-width:0;max-width:1320px;margin:0 auto;padding:12px 24px 48px;overflow-x:hidden}.instance-hero{display:flex;align-items:center;gap:18px;padding:18px 0 26px;min-width:0}.instance-hero-icon img{width:82px;height:82px;object-fit:cover;border-radius:22px;box-shadow:0 10px 28px rgba(0,0,0,.28)}.instance-hero-copy{flex:1;min-width:0}.instance-hero-copy h1{margin:4px 0 8px;font-size:34px;letter-spacing:-.04em;overflow-wrap:anywhere}.instance-hero-copy p{margin:0;color:rgba(255,255,255,.55);overflow:hidden;text-overflow:ellipsis;white-space:nowrap}.eyebrow{font-size:10px;letter-spacing:.16em;color:#a5b4fc;font-weight:700}.instance-hero-actions{display:flex;gap:6px;align-items:center;flex-wrap:wrap}.workspace-toolbar{display:flex;align-items:center;min-width:0;max-width:100%;overflow-x:auto;border-bottom:1px solid rgba(255,255,255,.1);margin-bottom:18px}.overview-grid{display:grid;grid-template-columns:1fr 1fr;gap:16px;padding:0 20px;min-width:0}.workspace-card{min-width:0;max-width:100%;overflow:hidden;background:rgba(31,31,40,.78)!important;border:1px solid rgba(255,255,255,.1);border-radius:16px}.card-heading{display:flex;justify-content:space-between;align-items:center;font-size:17px;font-weight:600;margin-bottom:14px}.info-grid{display:grid;grid-template-columns:1fr 1fr;gap:14px}.info-grid div{min-width:0}.info-grid small{display:block;color:rgba(255,255,255,.5);margin-bottom:5px}.info-grid code{display:block;color:rgba(255,255,255,.8);font-size:11px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}.resource-switcher{min-width:0;max-width:100%;padding:0 20px;overflow-x:auto}.console-card{margin-top:16px}.console-toolbar{display:flex;align-items:center;gap:8px;min-width:0;max-width:100%;overflow:hidden}.console-toolbar strong{display:block}.console-toolbar small{display:block;color:rgba(255,255,255,.5);font-size:11px}.console{height:330px;max-width:100%;overflow:auto;white-space:pre-wrap;overflow-wrap:anywhere;word-break:break-word;background:#090d15;padding:16px;border-radius:10px;color:#dbeafe;font:12px/1.55 ui-monospace,SFMono-Regular,Consolas,monospace}.console.history{height:220px}.log-select{min-width:0;width:min(220px,35vw)}.more-card{min-width:330px;max-width:92vw;background:#20202a!important;border-radius:16px}.more-card .q-item{min-height:46px}.more-card .q-btn{text-transform:none}@media(max-width:900px){.instance-hero{display:block}.instance-hero-actions{margin-top:16px;flex-wrap:wrap}.overview-grid{grid-template-columns:1fr;padding:0 8px}.instance-workspace{padding:8px 10px 36px}.info-grid{grid-template-columns:1fr}.workspace-toolbar{overflow:auto}.log-select{min-width:140px;width:140px}}
</style>
