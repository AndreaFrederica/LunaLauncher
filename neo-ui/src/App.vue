<!-- SPDX-License-Identifier: MPL-2.0 -->
<template>
<StandaloneWindowHost v-if="editorInstanceId || resourceDownloadInstance" />
<div v-else class="xmcl-app text-white" :class="{
  'phone-bottom-nav': neoUiPreferences.androidBottomNavigation,
  'phone-bottom-launch': neoUiPreferences.androidBottomLaunch,
}">
<EndfieldShell v-if="isEndfieldShell" />
<NeoUiChrome v-else :connected="connected" :busy="busy" :page="page" :instance-name="selected?.name" :is-pcl-shell="isPclShell" :is-hmcl3-shell="isHmcl3Shell" :instances="instances" :selected="selected" :icons="icons" @refresh="refresh" @tasks="taskCenterOpen=true" @search="openGlobalSearch" @navigate="navigate" @select="openInstance" @launch="launch" @back="()=>navigate('instances')" @add="addDialog=true">
<div class="xmcl-content neo-page">
 <NeoPclPageHost v-if="pclVisited" v-show="isPclShell" :is-hmcl3-shell="isHmcl3Shell" :page="page" :route-animation="pclRouteAnimation" :instances="instances" :icons="icons" :selected="selected" :busy="busy" :notice="notice" :error="error" :accounts="accounts" :account-id="launchAccountId" :launch-state="launchUiState" :launch-progress="launchProgress" :launch-stage="launchStage" :launch-login-method="launchLoginMethod" :launch-speed="launchSpeed" :launch-details="launchDetails" :launch-children="launchChildren" :launch-error="launchError" :log-lines="consoleLines" :console-monitor-id="consoleMonitorId" :console-monitor-options="consoleMonitorOptions" :execute="catalogExecute" :settings="settings" :scope="settingScope()" :details="instanceDetails" :icon="selected ? icons[selected.id] : undefined" :components="components" :component-error="componentError" :notes="notes" :console-lines="consoleLines" :console-state="consoleState" :log-files="logFiles" :file-log="fileLog" :active-download-count="activeDownloadCount" @navigate="navigate" @select="selectPclInstance" @quick-launch="quickLaunchHome" @connect-server="quickConnect" @launch-instance="menuLaunch" @edit-instance="editInstance" @open-instance-folder="openInstanceFolder" @instance-action="instanceSelectionAction" @launch="selected && launch(selected, launchAccountId)" @cancel="cancel" @download="navigate('pcl-download')" @account-change="selectLaunchAccount" @account-page="navigate('accounts')" @open-folder="openFolder" @settings="openPclInstancePage" @refresh="refresh" @tasks="taskCenterOpen=true" @open-download-manager="downloadManagerOpen=true" @clear-log="clearConsole" @select-console-instance="selectConsoleInstance" @download-launch="navigate('instances')" @installed="onPclInstalled" @install-start="beginInstallProgress" @install-progress="onInstallProgress" @install-done="endInstallProgress" @open-instance="openInstance" @changed="refresh" @cancel-login="cancelDeviceLogin" @manage-launch="selected && launch(selected)" @manage-open-folder="openFolder" @manage-settings="scope='instance';page='pcl-settings';refresh()" @delete="selected && askDelete('instance.delete',{instance:selected.id},selected.name)" @change-icon="changeIcon" @save-notes="run('instance.set-notes',{instance:selected.id,notes:$event})" @connect-console="selected && connectConsole(selected)" @clear-console="clearConsole" @read-log="(file)=>{logFile=file;readLogFile()}" @component-enabled="(component,enabled)=>run('instance.component.set-enabled',{instance:selected.id,component:component.id,enabled})" @component-version="(component,version)=>installComponentVersion(component,version)" @export="exportInstance" @save-setting="(key,value)=>run('settings.set',{scope:'instance',instance:selected.id,key,value})" @action="workspaceAction" />
 <NeoXmclPageHost v-if="!isPclShell" :page="page" :instances="instances" :icons="icons" :selected="selected" :busy="busy" :execute="catalogExecute" :launch-queue="launchQueue" :details="instanceDetails" :icon="selected ? icons[selected.id] : undefined" :components="components" :component-error="componentError" :notes="notes" :console-lines="consoleLines" :console-state="consoleState" :log-files="logFiles" :file-log="fileLog" :creation="creation" :create-mode="createMode" :accounts="accounts" :settings="settings" :scope="settingScope()" @select="openInstance" @launch="launch" @batch-launch="launchMany" @add="addDialog=true" @refresh="refresh" @clear-queue="launchQueue=[]" @open-folder="openFolder" @settings="scope='instance';page='settings';refresh()" @delete="selected && askDelete('instance.delete',{instance:selected.id},selected.name)" @change-icon="changeIcon" @save-notes="run('instance.set-notes',{instance:selected.id,notes:$event})" @connect-console="selected && connectConsole(selected)" @clear-console="clearConsole" @read-log="(file)=>{logFile=file;readLogFile()}" @component-enabled="(component,enabled)=>run('instance.component.set-enabled',{instance:selected.id,component:component.id,enabled})" @component-version="(component,version)=>run('instance.component.set-version',{instance:selected.id,component:component.id,version})" @action="workspaceAction" @create="create" @installed="refresh" @changed="refresh" />
 </div>
</NeoUiChrome>
<q-dialog :model-value="!!packQueue.length" persistent>
 <q-card style="width:460px;max-width:92vw">
  <q-card-section>
   <strong>{{ t('app.importPack') }}</strong>
   <div style="overflow-wrap:anywhere">{{ packQueue[0] }}</div>
   <PackPreview v-if="packQueue.length" :source="packQueue[0]" />
   <q-input :model-value="shellPackName" @update:model-value="shellPackName = String($event ?? '')" :label="t('app.instanceName')" :placeholder="t('download.optionalPackName')" />
  </q-card-section>
  <q-card-actions align="right">
   <q-btn flat :label="t('xmcl.add.cancel')" @click="finishShellPack(false)" />
   <q-btn color="primary" :disable="busy || !connected" :label="t('app.importPack')" @click="finishShellPack(true)" />
  </q-card-actions>
 </q-card>
</q-dialog>
<NeoDeviceLoginDialog v-model="deviceShown" :is-pcl-shell="isPclShell" :device="device" @open-browser="openDeviceBrowser" @copy-code="copyDeviceCode" @cancel="cancelDeviceLogin" />
<PclInstanceEditWindow
 v-for="(editWindow, index) in editWindows"
 :key="editWindow.key"
 :instance="editWindow.instance"
 :index="index"
 :icon="icons[editWindow.instance.id]"
 :accounts="accounts"
 :execute="call"
 @close="editWindows = editWindows.filter(item => item.key !== editWindow.key)"
 @changed="refresh"
/>
<PclTaskCenter v-if="isPclShell && !isEndfieldShell"  :model-value="taskCenterOpen && !taskPromptOpen" @update:model-value="taskCenterOpen = $event" :execute="call" />
<PclDownloadManager v-if="isPclShell && !isEndfieldShell" :model-value="downloadManagerOpen && !taskPromptOpen" @update:model-value="downloadManagerOpen = $event" :execute="call" :detail-open="installProgressOpen" :suspended="taskPromptOpen" @select-task="inspectDownloadTask" @task-snapshot="onDownloadTaskSnapshot" @active-count="activeDownloadCount = $event" />
<PclInstallProgressDialog :model-value="installProgressOpen && !taskPromptOpen" @update:model-value="installProgressOpen = $event" :title="installProgressTitle" :task="installTask" :cancelling="installCancelling" @background="backgroundInstallProgress" @cancel="cancelInstallProgress" @close="closeInstallProgress" />
<PclToastHost />
<UpdateBackupManager prompt :ready="connected && startupState?.needsSetup === false && !busy && !taskPromptOpen" :execute="call" />
<TaskInteractionDialog v-if="!editorInstanceId && !resourceDownloadInstance && !isEndfieldShell" :execute="call" :pcl="isPclShell" :legacy="legacyTaskInteraction" @legacy-finished="legacyTaskInteraction = null" @prompt-open="taskPromptOpen = $event" />
<NeoUiSetupWizard v-if="startupState?.needsSetup && !editorInstanceId && !resourceDownloadInstance" :status="startupState" :execute="call" @changed="refresh" @complete="finishStartupSetup" />
<NeoUiOverlays v-if="!isEndfieldShell" :add-dialog="addDialog" :suspended="taskPromptOpen" :busy="busy" :execute="catalogExecute" :call="call" :is-pcl-shell="isPclShell" :status="status" :task-snapshot="taskSnapshot" :task-center-open="taskCenterOpen" :search-shown="searchShown" :global-search="globalSearch" :search-results="searchResults" :icons="icons" :dialog="dialog" :prompt="prompt" :answer="answer" :choices="choices" :confirmation="confirmation" :secret="secret" @update:add-dialog="addDialog=$event" @created="refresh" @cancel="cancel" @task-updated="handleTaskUpdate" @update:task-center-open="taskCenterOpen=$event" @update:search-shown="searchShown=$event" @update:global-search="globalSearch=$event" @search-result="openSearchResult" @dialog-finish="finishDialog" @update:answer="answer=$event" />
</div>
</template>
<script setup lang="ts">
import { defineAsyncComponent, provide, nextTick, onMounted, onUnmounted, ref, computed, watch } from 'vue';
import { useLauncherUpdates } from './composables/useLauncherUpdates';
import UpdateBackupManager from './components/UpdateBackupManager.vue';
import { storeToRefs } from 'pinia';
import { useI18n } from 'vue-i18n';
import type { NeoCreationDraft } from './components/NeoCreateInstancePage.vue';
import NeoPclPageHost from './components/NeoPclPageHost.vue';
import NeoDeviceLoginDialog from './components/NeoDeviceLoginDialog.vue';
const NeoXmclPageHost = defineAsyncComponent(() => import('./components/NeoXmclPageHost.vue'));
import PclInstallProgressDialog from './themes/pcl/pages/download/PclInstallProgressDialog.vue';
import PclTaskCenter from './themes/pcl/components/PclTaskCenter.vue';
import PclDownloadManager from './themes/pcl/components/PclDownloadManager.vue';
const PclInstanceEditWindow = defineAsyncComponent(() => import('./themes/pcl/components/PclInstanceEditWindow.vue'));
import StandaloneWindowHost from './components/StandaloneWindowHost.vue';
import PclToastHost from './themes/pcl/components/PclToastHost.vue';
import { showPclToast } from './themes/pcl/composables/usePclToast';
import { initPclMusic } from './themes/pcl/composables/usePclMusic';
import NeoUiChrome from './themes/xmcl-port/components/NeoUiChrome.vue';
const EndfieldShell = defineAsyncComponent(() => import('./themes/endfield/pages/EndfieldShell.vue'));
import TaskInteractionDialog from './components/TaskInteractionDialog.vue';
const NeoUiSetupWizard = defineAsyncComponent(() => import('./components/NeoUiSetupWizard.vue'));
import NeoUiOverlays from './themes/xmcl-port/components/NeoUiOverlays.vue';
import { useQuasar } from 'quasar';
import { androidLanguageList, selectAndroidLanguage } from './i18n';
import { invoke, isTauri } from '@tauri-apps/api/core';
import { listen } from '@tauri-apps/api/event';
const PackPreview = defineAsyncComponent(() => import('./components/PackPreview.vue'));
import { launcher } from './boot/launcher-api';
import { neoUiPreferences, persistNeoUiPreferences } from './neo-ui-preferences';
import { useNeoDialogs } from './composables/useNeoDialogs';
import { isContinueConfirmation } from './common/continueConfirmation';
import { flattenTaskItems, taskActiveItems, taskProgressStats, taskRowsEqual } from './themes/pcl/composables/useTaskProgress';
import { useLauncherSessionStore, useInstanceEditorChanges } from './common/launcher-session';
import { createCatalogExecutor } from './common/runtime/catalog-executor';
import { recordRuntimeDebug } from './common/runtime/runtime-debug';
import { useThemeRuntime } from './common/runtime/theme-runtime';
const { t } = useI18n();
const buildLabel = '2026-09-20.1';
const launchQuery = new URLSearchParams(window.location.search);
const editorInstanceId = launchQuery.get('instanceEditor') || '';
const resourceDownloadInstance = launchQuery.get('resourceDownload') || '';
const isHmcl3Shell = computed(() => neoUiPreferences.shell === 'hmcl3');
const isPclShell = computed(() => neoUiPreferences.shell === 'pcl' || isHmcl3Shell.value);
const pclVisited = ref(isPclShell.value);
watch(isPclShell, active => { if (active) pclVisited.value = true; });
const isEndfieldShell = computed(() => neoUiPreferences.shell === 'endfield');
useThemeRuntime('pcl', isPclShell);
useThemeRuntime('xmcl', () => !isPclShell.value && !isEndfieldShell.value);
const quasar=useQuasar(),connected=ref(false);
const androidTestName = ref('');
provide('androidTestName', androidTestName);
const androidSections = ref(false);
provide('androidSections', androidSections);
watch(connected, async ready => {
 if (!ready || !quasar.platform.is.android) return;
 const info = await call('runtime.info').catch(() => null);
 androidTestName.value = info?.developerBuild ? info.restrictedOfflineName || '' : '';
});
const launcherSession = useLauncherSessionStore();
const { instances, accounts, selected, icons, selectedAccountId } = storeToRefs(launcherSession);
const startupState=ref<any>(null);
function closeMobileNav(){if(quasar.screen.lt.md)drawerOpen.value=false;}
const components=ref<any[]>([]),componentError=ref('');
function sameSnapshot(left: unknown, right: unknown) { try { return JSON.stringify(left) === JSON.stringify(right); } catch { return Object.is(left, right); } }
function replaceArrayIfChanged<T>(target: { value: T[] }, next: T[]) {
  if (sameSnapshot(target.value, next)) return false;
  target.value.splice(0, target.value.length, ...next);
  return true;
}
async function loadComponents(refreshToken = refreshGeneration){componentError.value='';try{const r=await call('instance.components.list',{instance:selected.value.id});if(refreshToken===refreshGeneration){const next=Array.isArray(r?.components)?r.components:[];if(replaceArrayIfChanged(components,next))recordRuntimeDebug('store','app.components','component list patched',{count:next.length});}}catch(e){if(refreshToken===refreshGeneration)componentError.value=message(e);}}
async function changeComponentVersion(c:any){const v=await ask(t('app.changeVersion', { name: c.name || c.id }),c.version);if(v!==null && v.trim())await run('instance.component.set-version',{instance:selected.value.id,component:c.id,version:v.trim()});}
const editWindows=ref<any[]>([]), instanceDetails=ref<any>(null),resourcesLoading=ref(false),resourceError=ref(''),taskSnapshot=ref<any>(null),taskCenterOpen=ref(false),searchShown=ref(false),globalSearch=ref('');
const installProgressOpen=ref(false),installProgressTitle=ref(t('app.installingPack')),installTask=ref<any>(null),installTaskId=ref(''),installCancelling=ref(false);
const downloadManagerOpen=ref(false),activeDownloadCount=ref(0);
const logMode=ref('live'),logFiles=ref<any[]>([]),logFile=ref(''),fileLog=ref('');
const consoleLines=ref<string[]>([]),consoleState=ref(t('app.disconnected')),followLog=ref(true),consoleElement=ref<HTMLElement|null>(null);
const launchQueue=ref<any[]>([])
const launchTaskId=ref('');
type LaunchUiState = 'loading' | 'disabled' | 'download' | 'launch' | 'launching' | 'launched' | 'failed' | 'cancelled';
const launchUiState=ref<LaunchUiState>('loading'), launchProgress=ref(0), launchTargetProgress=ref(0), launchStage=ref(t('app.initializing')), launchLoginMethod=ref(''), launchSpeed=ref(0), launchError=ref(''), launchDetails=ref(''), launchChildren=ref<any[]>([]);
// The selected account is runtime state shared by every shell. Keep the
// launch page bound to Pinia so changing a theme never resets the selection.
const launchAccountId = selectedAccountId;
function selectLaunchAccount(id:string){launcherSession.selectAccount(id);}
let launchUiResetTimer: ReturnType<typeof setTimeout> | undefined;
const detailCache=new Map<string,any>();
let launchingId='',preparingLaunch=false;
const sessions=new Map<string,{subscription:string;lines:string[];state:string}>();
let consoleSubscription='',consoleInstance='',launchInFlight=false;
const consoleMonitorId = ref('');
const consoleMonitorOptions = computed(() => instances.value.filter((item: any) => Boolean(item?.running) || String(item?.id) === consoleMonitorId.value));
function clearConsole(){
 consoleLines.value=[];
 if(consoleInstance){const saved=sessions.get(consoleInstance);if(saved)saved.lines=[];}
}
async function appendConsole(text:string,instanceId=selected.value?.id){
 if(instanceId!==consoleInstance){const saved=sessions.get(instanceId);if(saved){saved.lines.push(text);saved.lines.splice(0,Math.max(0,saved.lines.length-3000));}return;}
 consoleLines.value.push(text);
 if(consoleLines.value.length>3000)consoleLines.value.splice(0,consoleLines.value.length-3000);
 await nextTick();if(followLog.value && consoleElement.value)consoleElement.value.scrollTop=consoleElement.value.scrollHeight;
}
function receiveStream(batch:any){
 const entry=[...sessions.entries()].find(([,v])=>v.subscription===batch.subscriptionId);
 if(!entry)return;
 const instanceId=entry[0];
  const updateRunning=(running:boolean)=>{
   // Keep the reactive objects stable. Replacing the whole array and selected
   // object makes the PCL layout re-evaluate when only `running` changed.
   const item=instances.value.find((entry:any)=>entry.id===instanceId);
   if(item && item.running!==running)launcherSession.updateInstance(instanceId, { running });
  };
 if(entry[0]!==consoleInstance){for(const event of batch.events||[]){if(event.kind==='console.line')entry[1].lines.push(event.text);if(event.kind==='console.data')entry[1].lines.push(new TextDecoder().decode(Uint8Array.from(atob(event.data),c=>c.charCodeAt(0))));if(event.kind==='instance.state'){entry[1].state=event.running?t('app.clientRunning'):t('app.clientStopped');updateRunning(Boolean(event.running));}}entry[1].lines.splice(0,Math.max(0,entry[1].lines.length-3000));return;}
 if(batch.dropped)void appendConsole(t('app.droppedLogs', { count: batch.dropped }));
 for(const event of batch.events || []){
  if(event.kind==='console.line')void appendConsole(event.text);
  else if(event.kind==='console.data')void appendConsole(new TextDecoder().decode(Uint8Array.from(atob(event.data),c=>c.charCodeAt(0))));
  else if(event.kind==='instance.state'){
   consoleState.value=event.running?t('app.clientRunning'):t('app.clientStopped');
   updateRunning(Boolean(event.running));
   if(!event.running && !launchInFlight && !preparingLaunch && ['launched','failed','cancelled'].includes(launchUiState.value)){
    setLaunchState(selected.value ? 'launch' : (instances.value.length ? 'disabled' : 'download'));
   }
   void appendConsole(`[${consoleState.value}]`);
  }else if(event.kind==='console.reset')consoleState.value=event.available?t('app.consoleConnected'):t('app.waitingLaunch');
 }
}
async function connectConsole(i:any){
 if(consoleSubscription && consoleInstance===i.id)return;
 try{
  const existing=sessions.get(i.id);if(existing?.subscription){consoleSubscription=existing.subscription;consoleInstance=i.id;consoleMonitorId.value=i.id;consoleLines.value=existing.lines;consoleState.value=existing.state;return;}
  consoleSubscription='';consoleInstance=i.id;consoleMonitorId.value=i.id;consoleLines.value=[];
  const sub=await call('instance.console.subscribe',{instance:i.id});
  if(consoleInstance!==i.id || !launcherSession.findInstance(i.id)){
   void call('event.unsubscribe',{subscriptionId:sub.subscriptionId}).catch(()=>{});
   return;
  }
  consoleSubscription=sub.subscriptionId;sessions.set(i.id,{subscription:consoleSubscription,lines:consoleLines.value,state:t('app.consoleConnected')});
  consoleState.value=t('app.consoleConnected');
 }catch(e){error.value=message(e);consoleState.value=t('app.connectionFailed');}
}
async function selectConsoleInstance(id: string) {
 const target = launcherSession.findInstance(id);
 if (target) await connectConsole(target);
}
let launchProgressTimer: ReturnType<typeof setInterval> | undefined;
function startLaunchProgressAnimation(){
 if(launchProgressTimer)return;
 launchProgressTimer=setInterval(()=>{
  if(launchUiState.value==='launched'){launchTargetProgress.value=1;launchProgress.value=1;return;}
  if(launchUiState.value!=='launching')return;
  const actual=Math.max(0,Math.min(1,launchTargetProgress.value));
  if(actual>=launchProgress.value) launchProgress.value=Math.min(actual,launchProgress.value+(actual-launchProgress.value)*0.2+0.005);
  else launchProgress.value=actual;
 },200);
}
function stopLaunchProgressAnimation(){if(launchProgressTimer){clearInterval(launchProgressTimer);launchProgressTimer=undefined;}}
function setLaunchState(state:LaunchUiState){launchUiState.value=state;if(state==='launching'||state==='launched')startLaunchProgressAnimation();else stopLaunchProgressAnimation();}
function resetLaunchUiSoon(){if(launchUiResetTimer)clearTimeout(launchUiResetTimer);launchUiResetTimer=setTimeout(()=>{if(launchUiState.value==='launched' || launchUiState.value==='cancelled' || launchUiState.value==='failed'){setLaunchState(selected.value ? 'launch' : (instances.value.length ? 'disabled' : 'download'));launchError.value='';}},2200);}
function updateLaunchProgress(value:any){
 if(!value)return;
 if(launchTaskId.value && value.taskId !== launchTaskId.value)return;
 if(!launchInFlight && !preparingLaunch && !['launching','launched'].includes(launchUiState.value))return;
 const rows=flattenTaskItems(value);
 const stats=taskProgressStats(value, rows);
  if(stats.percent !== null) launchTargetProgress.value=Math.max(0,Math.min(1,stats.percent/100));
  else if(value.state==='succeeded') launchTargetProgress.value=1;
 const activeStep=taskActiveItems(rows, 1)[0];
 launchStage.value=activeStep?.label || activeStep?.status || value.details || value.status || launchStage.value || t('app.executing');
 launchDetails.value=[value.details, stats.itemCount ? stats.summary : '', stats.byteSummary].filter(Boolean).join(' · ');
 if(!taskRowsEqual(launchChildren.value, rows))launchChildren.value=rows;
 launchSpeed.value=Number(value.transferRate || 0);
 if(value.failReason || String(value.state || value.status || '').toLowerCase()==='failed'){launchError.value=value.failReason || value.details || t('app.launchTaskFailed');setLaunchState('failed');}
 else if(!isTaskFinished(value) && (launchInFlight || preparingLaunch))setLaunchState('launching');
}
async function launch(i:any, accountId:string = launchAccountId.value, serverAddress?:string, restoreSelectionId?:string){
 if(busy.value){if(i.id!==launchingId&&!launchQueue.value.some(x=>x.id===i.id))launchQueue.value.push({id:i.id,name:i.name,instance:i,accountId,serverAddress,restoreSelectionId});return;}
 if(launchUiResetTimer)clearTimeout(launchUiResetTimer);
  launchProgress.value=0;launchTargetProgress.value=0;launchStage.value=t('app.initializing');launchSpeed.value=0;launchError.value='';launchDetails.value='';launchChildren.value=[];setLaunchState('launching');
 busy.value=true;launchingId=i.id;preparingLaunch=true;error.value='';notice.value='';
 try{
  await openInstance(i,true,true);if(neoUiPreferences.pclClearLaunchLogOnStart)clearConsole();if(isPclShell.value)page.value='instances';logMode.value='live';await connectConsole(i);preparingLaunch=false;
  if(!consoleSubscription){setLaunchState('failed');launchError.value=t('app.consoleUnavailable');resetLaunchUiSoon();return;}
  launchInFlight=true;
  const parameters:any={instance:i.id};
  // Preserve the clicked identity across refreshes. The backend rejects missing IDs.
  if(accountId) parameters.account=accountId;
  else if(quasar.platform.is.android && !accounts.value.length) {
    parameters.mode = androidTestName.value ? 'offline' : 'demo';
    parameters.offlineName = androidTestName.value || 'Player';
  }
  if(serverAddress)parameters.server=serverAddress;
  let task:any=await call('neo.task.start',{operation:'instance.launch',priority:'high',parameters});
  launchTaskId.value=task?.taskId || '';
  while(task && !isTaskFinished(task)){
    handleTaskUpdate(task);
    syncLaunchLogin(task);
    await new Promise(resolve=>setTimeout(resolve,350));
    task=await call('neo.task.status',{taskId:task.taskId});
  }
  handleTaskUpdate(task);
  if(!task || task.state!=='succeeded')throw new Error(task?.error || t('app.launchFailed'));
  launchTargetProgress.value=1;launchProgress.value=1;launchStage.value=t('app.waitingGameWindow');setLaunchState('launched');
  notice.value=t('app.launchReturned', { pid: task.pid });resetLaunchUiSoon();
 }catch(e){error.value=message(e);if(launchUiState.value!=='cancelled'){launchError.value=error.value;setLaunchState('failed');}void appendConsole(`[${t('app.launchFailed')}] `+error.value,launchingId);resetLaunchUiSoon();}
 finally{busy.value=false;preparingLaunch=false;launchInFlight=false;launchingId='';launchTaskId.value='';clearLaunchLogin();status.value='';taskSnapshot.value=null;taskCenterOpen.value=false;if(restoreSelectionId&&restoreSelectionId!==i.id){const previous=launcherSession.findInstance(restoreSelectionId);if(previous){selected.value=previous;rememberInstance(previous);void call('instance.info',{instance:previous.id}).then((info:any)=>{if(selected.value?.id===previous.id){instanceDetails.value=info;notes.value=info.notes||'';}}).catch(()=>{});}}}
}
function quickLaunchHome(instance:any, switchSelected:boolean){
 if(!instance?.id)return;
 const previous=selected.value?.id || '';
 void launch(instance, launchAccountId.value, undefined, switchSelected ? '' : previous);
}
async function openInstanceEditor(instance: any) {
  if (!instance?.id) return;
  try {
    await launcher.openInstanceEditor(instance.id, instance.name || '');
    return;
  } catch {
    // Browser preview and older desktop builds do not expose the native window command.
  }
  if (editWindows.value.some(window => window.instance.id === instance.id)) return;
  editWindows.value.push({ key: `edit-${Date.now()}-${Math.random().toString(36).slice(2, 6)}`, instance: { ...instance } });
}
function editInstance(instance: any) {
  if (!instance?.id) return;
  if (selected.value?.id === instance.id && !neoUiPreferences.pclEditCurrentInWindow) {
    void openInstance(instance);
    return;
  }
  void openInstanceEditor(instance);
}
function menuLaunch(instance: any) {
  if (!instance?.id) return;
  void launch(instance, launchAccountId.value, undefined, selected.value?.id || '');
}
async function openInstanceFolder(instance: any) {
  if (!instance?.id) return;
  try { await call('instance.open-folder', { instance: instance.id }); }
  catch (exception) { error.value = message(exception); }
}
function quickConnect(address:string){
 if(!selected.value?.id || !address)return;
 void launch(selected.value, launchAccountId.value, address);
}
function launchMany(items:any[]){
 const queue=items.filter((item:any)=>!item.running && item.id)
   .map(instance=>({id:instance.id,name:instance.name,instance,accountId:launchAccountId.value}));
 if(!queue.length)return;
 if(busy.value){for(const item of queue)if(item.id!==launchingId&&!launchQueue.value.some(x=>x.id===item.id))launchQueue.value.push(item);return;}
 launchQueue.value=queue.slice(1);
 void launch(queue[0].instance,queue[0].accountId);
}
async function readLogFile(){try{const r=await call('instance.log.read',{instance:selected.value.id,file:logFile.value,maxBytes:1048576});fileLog.value=r.content+(r.truncated?'\n'+t('app.logTruncated'):'');}catch(e){error.value=message(e);}}
const resources=ref<any[]>([]),resourceKind=ref('mods'),resourceSource=ref('');
const resourceKinds=[{label:t('resource.kinds.mods'),value:'mods'},{label:t('resource.kinds.resourcepacks'),value:'resourcepacks'},{label:t('resource.kinds.shaderpacks'),value:'shaderpacks'},{label:t('resource.kinds.texturepacks'),value:'texturepacks'},{label:t('resource.kinds.datapacks'),value:'datapacks'},{label:t('resource.kinds.schematics'),value:'schematics'},{label:'Yes Steve Model',value:'yesstevemodels'},{label:'Customizable Player Models',value:'customplayermodels'}];
const pages=[{id:'instances',label:t('app.instances'),icon:'apps'},{id:'create',label:t('app.addInstance'),icon:'add_box'},{id:'accounts',label:t('nav.accounts'),icon:'person'},{id:'settings',label:t('nav.settings'),icon:'settings'}];
const drawerOpen=ref(true), addDialog=ref(false), page=ref('instances'), busy=ref(false), error=ref(''), notice=ref(''), status=ref(''), search=ref(''), username=ref(''), notes=ref('');
const pclRouteAnimation=ref('');
let pclRouteAnimationTimer: ReturnType<typeof setTimeout> | undefined;
const pclRouteOrder=['instances','hmcl3-instances','pcl-download','pcl-settings','hmcl3-multiplayer','pcl-tools','accounts','manage'];
watch(page,(next,previous)=>{
 if(next===previous || !isPclShell.value || !neoUiPreferences.animations)return;
 const nextIndex=pclRouteOrder.indexOf(next),previousIndex=pclRouteOrder.indexOf(previous);
 const direction=nextIndex>=0 && previousIndex>=0 && nextIndex<previousIndex?'backward':'forward';
 pclRouteAnimation.value=`pcl-route-slide-${direction}`;
 if(pclRouteAnimationTimer)clearTimeout(pclRouteAnimationTimer);
 pclRouteAnimationTimer=setTimeout(()=>{pclRouteAnimation.value='';pclRouteAnimationTimer=undefined;},420);
});
let lastErrorNotification='';
watch(error,(value)=>{if(value && value!==lastErrorNotification){lastErrorNotification=value;if(isPclShell.value){showPclToast({type:'error',title:t('app.operationFailed'),message:value,timeout:6000});}else{quasar.notify({type:'negative',message:value,timeout:6000,position:'top',progress:true,actions:[{icon:'close',color:'white'}]});}}});
watch(notice,(value)=>{if(!value)return;if(isPclShell.value){showPclToast({type:'success',title:t('app.operationDone'),message:value,timeout:3500});}else{quasar.notify({type:'positive',message:value,timeout:3500,position:'top',progress:true});}});
watch(busy,async value=>{if(!value && launchQueue.value.length){await nextTick();if(!busy.value){const next=launchQueue.value.shift();if(next)void launch(next.instance,next.accountId,next.serverAddress,next.restoreSelectionId);}}});
watch(isPclShell,(value)=>{scope.value='launcher';if(value && page.value==='settings')page.value='pcl-settings';else if(!value && page.value==='pcl-settings')page.value='settings';void refresh();});
const settings=ref<any[]>([]),device=ref<any>(null),deviceShown=ref(false);
function rememberedInstanceId(){
 return launcherSession.resolveInstanceId(launcherSession.selectedInstanceId || neoUiPreferences.selectedInstanceId);
}
function rememberInstance(instance:any){
 if(!instance?.id)return;
 launcherSession.selectInstance(instance);
}
function clearRememberedInstance(){
 launcherSession.selectInstance(null);
}
const searchResults=computed(()=>{const q=globalSearch.value.trim().toLowerCase();if(!q)return instances.value.slice(0,12);return instances.value.filter((i:any)=>`${i.name} ${i.id} ${i.legacyId || ''} ${i.group||''} ${i.type||''} ${i.runtime?.minecraft||i.minecraftVersion||''}`.toLowerCase().includes(q)).slice(0,20);});
const scope=ref('launcher'),settingSearch=ref(''),createMode=ref('vanilla');
const creation=ref<NeoCreationDraft>({name:'',group:'',version:'',loader:'',loaderVersion:'',source:''});
const actions=[{op:'rename',field:'name',label:t('xmcl.instance.rename')},{op:'copy',field:'name',label:t('xmcl.instance.copy')},{op:'group',field:'group',label:t('xmcl.instance.group')},{op:'update',label:t('xmcl.instance.update')},{op:'verify',label:t('xmcl.instance.verify')},{op:'stop',label:t('xmcl.instance.stop')}];
const { dialog, prompt, answer, choices, secret, confirmation, ask, finishDialog, message } = useNeoDialogs();
const legacyTaskInteraction = ref<any>(null);
const taskPromptOpen = ref(false);
const catalogExecute = createCatalogExecutor(call, busy,
  op => new Error([op, t('app.taskBusy'), taskSnapshot.value?.name || status.value || launchingId].filter(Boolean).join(' · ')),
  op => {
    status.value = '';
    taskSnapshot.value = null;
    taskCenterOpen.value = false;
    if (op === 'account.login') {
      deviceShown.value = false;
      device.value = null;
    }
  },
);
async function call(op:string,p:Record<string,unknown>={}){
 if(quasar.platform.is.android) {
  if(op==='desktop.open-url' && '__TAURI_INTERNALS__' in window) {
   const url = new URL(String(p.url));
   if (!['https:', 'http:'].includes(url.protocol)) throw new Error('Only HTTP(S) URLs are supported');
   const { openUrl } = await import('@tauri-apps/plugin-opener');
   await openUrl(url.href);
   return {opened: true};
  }
  if(op==='language.list')return androidLanguageList();
  if(op==='language.select')return selectAndroidLanguage(p,call);
 }
 const r=await launcher.execute<any>(op,p);
 if(!r.ok)throw new Error(r.error||t('app.operationFailed'));
 connected.value=true;
 // XMCL also creates instances directly, without a neo.task.status result.
 if (['instance.create','instance.import','modpack.install','server.distribution.create'].includes(op)) {
  const result = r.data;
  const id = result?.createdInstanceReference || result?.instanceReference || result?.reference || result?.createdInstanceId || result?.id;
  if (typeof id === 'string' && id) await launcherSession.refreshCreatedInstance(id);
 }
 return r.data;
}
async function finishStartupSetup(){
 try{startupState.value=await call('startup.status');await refresh();}
 catch(e){error.value=message(e);}
}
function settingScope(){return scope.value==='instance' && selected.value ? {scope:'instance',instance:selected.value.id} : {scope:'launcher'};}
let resourceRequest=0;
let refreshGeneration=0;
useInstanceEditorChanges(() => selected.value?.id, {
  details: instanceDetails, notes, components, logFiles,
  active: () => page.value === 'manage' && !busy.value && !dialog.value,
});
useInstanceEditorChanges(() => selected.value?.id, {
  settings,
  active: () => !busy.value && !dialog.value && (page.value === 'manage' ||
    (scope.value === 'instance' && ['settings', 'pcl-settings'].includes(page.value))),
});
async function loadResources(refreshToken = refreshGeneration){const request=++resourceRequest;const id=selected.value.id,kind=resourceKind.value;resourceError.value='';resourcesLoading.value=true;try{const data=await call('resource.list',{instance:id,kind,includeIcons:false});if(request===resourceRequest&&refreshToken===refreshGeneration){if(!Array.isArray(data))throw new Error(t('app.resourceFormatError'));if(replaceArrayIfChanged(resources,data))recordRuntimeDebug('store','app.resources','resource list patched',{instance:id,kind,count:data.length});}}catch(e){if(request===resourceRequest&&refreshToken===refreshGeneration)resourceError.value=message(e);}finally{if(request===resourceRequest&&refreshToken===refreshGeneration)resourcesLoading.value=false;}}
async function loadLogFiles(refreshToken = refreshGeneration){try{const files=await call('instance.log.list',{instance:selected.value.id});if(refreshToken===refreshGeneration&&replaceArrayIfChanged(logFiles,Array.isArray(files)?files:[]))recordRuntimeDebug('store','app.logs','log file list patched',{count:files?.length||0});}catch(e){if(refreshToken===refreshGeneration)error.value=message(e);}}
async function refresh(){const refreshToken=++refreshGeneration;recordRuntimeDebug('refresh','App','refresh requested',{page:page.value,token:refreshToken});error.value='';try{if(page.value==='accounts'){const value=await call('account.list');if(refreshToken===refreshGeneration)launcherSession.replaceAccounts(value);}else if(page.value==='settings' || page.value==='pcl-settings'){const [value,accountValue]=await Promise.all([call('settings.list',settingScope()),call('account.list')]);if(refreshToken===refreshGeneration){if(Array.isArray(value)&&!sameSnapshot(settings.value,value))replaceArrayIfChanged(settings,value);if(Array.isArray(accountValue))launcherSession.replaceAccounts(accountValue);}}else if(page.value==='manage'){await loadResources(refreshToken);await loadComponents(refreshToken);await loadLogFiles(refreshToken);if(selected.value){const value=await call('settings.list',{scope:'instance',instance:selected.value.id});if(refreshToken===refreshGeneration&&Array.isArray(value)&&!sameSnapshot(settings.value,value))replaceArrayIfChanged(settings,value);}}else {
  const [instancesResult, accountsResult] = await Promise.allSettled([call('instance.list'), call('account.list')]);
  if(refreshToken!==refreshGeneration)return;
  if(accountsResult.status === 'fulfilled') launcherSession.replaceAccounts(accountsResult.value);
  else error.value = message(accountsResult.reason);
  if(instancesResult.status === 'rejected') throw instancesResult.reason;
  launcherSession.replaceInstances(instancesResult.value);
  // The icon store tracks stale requests independently. Do not block startup on images.
  void launcherSession.refreshIcons().catch(e => recordRuntimeDebug('error','App','icon refresh failed',message(e)));
  if(isPclShell.value){const remembered=rememberedInstanceId();const rememberedInstance=instances.value.find((item:any)=>String(item.id)===remembered);if(!selected.value)launcherSession.selectInstance(rememberedInstance || instances.value[0] || null);if(selected.value)rememberInstance(selected.value);else clearRememberedInstance();}if(!launchInFlight && !['launched','failed','cancelled'].includes(launchUiState.value))setLaunchState(instances.value.length ? (selected.value ? 'launch' : 'disabled') : 'download');}recordRuntimeDebug('refresh','App','refresh completed',{page:page.value,token:refreshToken});}catch(e){if(refreshToken===refreshGeneration){error.value=message(e);recordRuntimeDebug('error','App','refresh failed',message(e));}}}
async function navigate(id:string){
 if(preparingLaunch)return;
 if(isPclShell.value && id==='manage'){
  if(busy.value)return;
  if(selected.value)await openInstance(selected.value);
  else {page.value='manage';error.value='';notice.value='';}
  return;
 }
 const target=!isPclShell.value && id==='pcl-download'?'store':!isPclShell.value && id==='pcl-tools'?'accounts':!isPclShell.value && id==='pcl-settings'?'settings':id;
 const persistentPclTabs = new Set(['instances','pcl-download','pcl-settings','pcl-tools']);
 const keepPclTabsAlive = isPclShell.value && persistentPclTabs.has(target);
 page.value=target;
 error.value='';
 notice.value='';
 if(target==='settings' || target==='pcl-settings')scope.value='launcher';
 // A background download/install must not lock the whole UI. Render the
 // target page immediately; its own refresh will queue behind the task and
 // fill in when the backend becomes free.
 if(keepPclTabsAlive){
  if(target==='pcl-settings')void refresh();
  return;
 }
 if(busy.value)return;
 await refresh();
}
function openPclCreate(uid?:string,version?:string){createMode.value='vanilla';creation.value={...creation.value,name:creation.value.name || t('app.newInstance'),version:uid==='net.minecraft'?(version || ''):creation.value.version,loader:uid==='net.fabricmc.fabric-loader'?'fabric':uid==='net.minecraftforge'?'forge':uid==='net.neoforged'?'neoforge':uid==='org.quiltmc.quilt-loader'?'quilt':creation.value.loader,loaderVersion:uid && uid!=='net.minecraft'?(version || ''):creation.value.loaderVersion};page.value='create';}
function openGlobalSearch(){globalSearch.value='';searchShown.value=true;}
function openSearchResult(instance:any){searchShown.value=false;void openInstance(instance);}
function xmclTab(tab:string){if(busy.value)return;if(tab==='home'){page.value='manage';return;}if(tab==='mods'||tab==='resourcepacks'||tab==='shaderpacks'){resourceKind.value=tab;page.value='manage';void loadResources();return;}if(tab==='save'){page.value='manage';return;}if(tab==='settings'){scope.value='instance';page.value='settings';void refresh();}}
// A stream update can remove the selection before the delete reply arrives,
// including when the action came from a separate editor window.
watch(() => selected.value?.id, (_, previous) => {
 if(previous && !instances.value.some(item => item.id === previous)) leaveRemovedInstance(previous);
});
function leaveRemovedInstance(id:string){
 ++refreshGeneration;
 ++resourceRequest;
 resourcesLoading.value=false;
 instanceDetails.value=null;
 notes.value='';
 components.value=[];
 componentError.value='';
 resources.value=[];
 resourceError.value='';
 logFiles.value=[];
 logFile.value=fileLog.value='';
 if(page.value==='manage' || scope.value==='instance'){
  scope.value='launcher';
  page.value='instances';
 }
 if(consoleInstance===id){
  consoleSubscription=consoleInstance=consoleMonitorId.value='';
  consoleLines.value=[];
  consoleState.value=t('app.disconnected');
 }
 if(!launchInFlight && !preparingLaunch)setLaunchState(selected.value?'launch':'download');
}
async function run(op:string,p:Record<string,unknown>={}){
 if(busy.value)return;
 busy.value=true;error.value='';notice.value='';device.value=null;
 try{
  await call(op,p);
  notice.value=t('app.operationDone');
  if(op==='instance.delete'){
   const id=String(p.instance);
   const subscriptionId=sessions.get(id)?.subscription;
   sessions.delete(id);
   detailCache.delete(id);
   if(subscriptionId)void call('event.unsubscribe',{subscriptionId}).catch(()=>{});
   launchQueue.value=launchQueue.value.filter(item=>item.id!==id);
   editWindows.value=editWindows.value.filter(item=>item.instance.id!==id);
   launcherSession.replaceInstances(instances.value.filter(item=>item.id!==id));
   launcher.invalidate('instance.list');
   // Reconcile in the background, without holding the launch/editor lock.
   void launcherSession.refresh().catch(e=>{error.value=message(e);});
   return;
  }
  if(op==='instance.set-notes' && selected.value?.id===p.instance)notes.value=String(p.notes ?? '');
  await refresh();
 }catch(e){error.value=message(e);}
 finally{busy.value=false;status.value='';device.value=null;taskSnapshot.value=null;taskCenterOpen.value=false;}
}
async function create(value: NeoCreationDraft & { type?: string; url?: string; fileName?: string; sha1?: string; minecraftVersion?: string }){
 const p:any={...value};for(const k of Object.keys(p))if(!p[k])delete p[k];
 let operation=value.type==='import'?'instance.import':'instance.create';
 if(value.type==='server' && p.url && p.fileName){
  operation='server.distribution.create';
  const serverParams:any={provider:p.serverProvider,url:p.url,fileName:p.fileName,sha1:p.sha1,minecraftVersion:p.minecraftVersion || p.version,name:p.name,group:p.group,icon:'server',arguments:['nogui']};
  for(const k of Object.keys(serverParams))if(!serverParams[k])delete serverParams[k];
  await run(operation,serverParams);
 } else if(value.type==='server'){
  if(!p.source){error.value='请选择服务端文件或使用 FastMirror 下载。';return;}
  delete p.source;p.executable=value.source;p.arguments=['nogui'];
  await run(operation,p);
 } else await run(operation,p);
 if(!error.value){page.value='instances';await refresh();}
}
async function onPclInstalled(result:any){
 const focused = !result?.requestId || (foregroundInstall === result.requestId && installProgressOpen.value);
 // The download view also emits refresh synchronously after installed.
 await nextTick();
 launcher.invalidate('instance.list');
 if(!focused || (result?.requestId && foregroundInstall !== result.requestId))return;
 page.value='instances';
 await refresh();
 const id = result?.createdInstanceReference || result?.reference || result?.createdInstanceId || result?.id;
 const matches = !id && result?.name ? instances.value.filter(item => item.name === result.name) : [];
 const created = id ? launcherSession.findInstance(id) : matches.length === 1 ? matches[0] : null;
 if(created) launcherSession.selectInstance(created);
}
async function openPclInstancePage(){if(!selected.value)return;await openInstance(selected.value);}
async function selectPclInstance(i:any){
 if(!i || preparingLaunch) return;
 selected.value=i;
 rememberInstance(i);
 page.value='instances';
 instanceDetails.value=null;
 notes.value='';
 error.value='';
 if(!launchInFlight && !['launched','failed','cancelled'].includes(launchUiState.value)) setLaunchState('launch');
 // Only the launch header needs the instance summary. Resource/component/log
 // scans are workspace data and must not block switching clients.
 void call('instance.info',{instance:i.id}).then(info=>{
  if(selected.value?.id===i.id){instanceDetails.value=info;notes.value=info.notes || '';}
 }).catch(()=>{/* The launch page can render from instance.list alone. */});
}
async function openInstance(i:any,forceRead=false,forLaunch=false){
 if(preparingLaunch&&!forceRead)return;
 if(busy.value&&!forceRead)return;
 if(selected.value)detailCache.set(selected.value.id,{info:instanceDetails.value,notes:notes.value,components:components.value,resources:resources.value,kind:resourceKind.value,logFiles:logFiles.value});
 if(selected.value?.id!==i.id){
  const old=sessions.get(selected.value?.id);if(old){old.lines=consoleLines.value;old.state=consoleState.value;}
  const saved=sessions.get(i.id);consoleSubscription=saved?.subscription||'';consoleInstance=i.id;consoleMonitorId.value=i.id;consoleLines.value=saved?.lines||[];consoleState.value=saved?.state||t('app.disconnected');logFile.value='';fileLog.value='';logFiles.value=[];
 }
selected.value=i;rememberInstance(i);if(!forLaunch){page.value='manage';if(!launchInFlight && !['launched','failed','cancelled'].includes(launchUiState.value))setLaunchState('launch');}notes.value='';error.value='';instanceDetails.value=null;
 const token=++refreshGeneration;
 const current=()=>token===refreshGeneration && selected.value?.id===i.id;
 try{
  const info=await call('instance.info',{instance:i.id});
  if(!current())return;
  instanceDetails.value=info;notes.value=info.notes || '';
 }catch(e){if(!current())return;error.value=message(e);}
 try{
  const value=await call('settings.list',{scope:'instance',instance:i.id});
  if(current())settings.value=value;
 }catch{/* Older backends may not expose instance settings yet. */}
 if(forLaunch || !current())return;
 await loadResources(token);
 if(current())await loadComponents(token);
 if(current())await loadLogFiles(token);
 if(current())void connectConsole(i);
}
async function changeIcon(iconKey?: string){
 if(!selected.value)return;
 if(iconKey?.trim()){
  await run('instance.set-icon',{instance:selected.value.id,icon:iconKey.trim()});
 }else{
  const path=await ask(t('app.iconPath'));if(path===null||!path.trim())return;
  await run('instance.set-icon',{instance:selected.value.id,path:path.trim()});
 }
 if(!error.value){const icon=await call('instance.icon',{instance:selected.value.id});if(icon?.dataUrl)icons.value[selected.value.id]=icon.dataUrl;}
}
provide('moveInstanceGroupBatch', (ids: string[]) => moveInstanceToGroup(undefined, ids));
async function moveInstanceToGroup(instance?: { id: string; group?: string }, ids?: string[]) {
 if (busy.value || dialog.value) return false;
 const currentGroup = instance?.group || '';
 const groupNames = [...new Set([...neoUiPreferences.instanceFolders, ...instances.value.map(item => item.group || '')])]
  .filter(Boolean).sort((left, right) => left.localeCompare(right));
 const choices = [
  { label: t('app.createGroup'), value: 0 },
  { label: t('xmcl.overlays.ungrouped'), value: '' },
  ...groupNames.map(group => ({ label: group, value: group })),
 ];
 const title = ids ? t('app.moveBatch', { count: ids.length }) : t('app.moveGroup');
 let group = await ask(title, ids ? 0 : currentGroup, false, choices);
 if (group === null) return false;
 if (group === 0) {
  await nextTick();
  const name = await ask(t('app.createGroup'));
  group = typeof name === 'string' ? name.trim().replace(/\s+/g, ' ') : '';
  if (!group || group === '-' || group === '__regular') return false;
 }
 if (ids) {
  try {
   await catalogExecute('instance.group-many', { instances: ids, group });
   launcher.invalidate('instance.list');
   await refresh();
   return true;
  } catch (e) {
   error.value = message(e);
   if (isPclShell.value) showPclToast({type:'error',title:t('app.moveGroup'),message:error.value});
   return false;
  }
 }
 if (instance && group !== currentGroup) await run('instance.group', { instance: instance.id, group });
 return true;
}
const packQueue = ref<string[]>([]);
const shellPackName = ref('');
function finishShellPack(apply:boolean) {
 const source = packQueue.value.shift();
 const name = shellPackName.value.trim();
 shellPackName.value = '';
 if (apply && source) void run('instance.import', {source, ...(name ? {name} : {})});
}
let stopPackListener:(()=>void)|undefined;
onMounted(async () => {
 if (!isTauri() || editorInstanceId || resourceDownloadInstance) return;
 async function drain() {
  const paths = await invoke<string[]>('take_pack_sources').catch(() => []);
  packQueue.value.push(...paths);
 }
 stopPackListener = await listen('pack-open', drain);
 await drain();
});
onUnmounted(() => stopPackListener?.());

provide('inferInstanceName', inferInstanceName);
async function inferInstanceName(instance:any) {
 const id = instance.id;
 try {
  const result = await call('instance.inferName', { instance:id });
  const name = await ask(t('instance.inferName') + ' · ' + result.source + '  (' + (instance.name || id) + ')', result.suggestedName);
  if (name?.trim() && name.trim() !== instance.name) await run('instance.rename', { instance:id, name:name.trim() });
 } catch(e) { error.value = message(e); }
}
async function instanceAction(op:string,field:string|undefined,label:string){if(op==='inferName')return inferInstanceName(selected.value);const p:any={instance:selected.value.id};if(field==='group'){await moveInstanceToGroup(selected.value);return;}if(field){const v=await ask(label,selected.value.name);if(v===null)return;p[field]=v;}await run('instance.'+op,p);}
async function workspaceAction(op:string){const labels:Record<string,string>={rename:t('xmcl.instance.rename'),copy:t('xmcl.instance.copy'),group:t('xmcl.instance.group')};if(labels[op]){await instanceAction(op,op==='group'?'group':'name',labels[op]);return;}await instanceAction(op,undefined,op);}
async function convertInstanceToPrism(instance:any){
 if(!instance?.id)return;
 try{
  const info=await call('instance.info',{instance:instance.id});
  const source=String(info?.paths?.root || info?.root || instance.paths?.root || instance.root || '').trim();
  if(!source)throw new Error(t('app.operationFailed'));
  const storeData=await call('instance-store.list');
  const stores=(Array.isArray(storeData?.stores)?storeData.stores:[]).filter((store:any)=>
   store?.format==='prism' && store.enabled===true && store.writable===true,
  );
  if(!stores.length){error.value=t('pcl.conversion.noStore');return;}
  const storeId=await ask(
   t('pcl.conversion.target'),
   stores[0].id,
   false,
   stores.map((store:any)=>({label:`${store.name || store.id} — ${store.path}`,value:store.id})),
  );
  if(storeId===null)return;
  const name=await ask(t('pcl.conversion.name'),instance.name || '');
  if(name===null || !String(name).trim())return;
  const group=await ask(t('pcl.conversion.group'),instance.group || '');
  if(group===null)return;

  busy.value=true;
  status.value=t('app.executing');
  let task:any=await call('neo.task.start',{
   operation:'instance.convert.import',
   priority:'normal',
   parameters:{source,targetStoreId:storeId,name:String(name).trim(),group:String(group).trim(),copyGameContent:true},
  });
  window.dispatchEvent(new CustomEvent('luna-neo-task-started',{detail:task}));
  while(task && !task.finished){
   status.value=task.status || task.state || t('app.executing');
   await new Promise(resolve=>setTimeout(resolve,350));
   task=await call('neo.task.status',{taskId:task.taskId});
  }
  if(!task || task.state!=='succeeded')throw new Error(task?.error || t('app.operationFailed'));
  notice.value=t('pcl.conversion.success');
  launcher.invalidate('instance.list');
  await refresh();
  const created = launcherSession.findInstance(task.createdInstanceReference || task.createdInstanceId);
  if (created) launcherSession.selectInstance(created);
 }catch(exception){error.value=message(exception);}
 finally{busy.value=false;status.value='';taskSnapshot.value=null;taskCenterOpen.value=false;}
}
async function instanceSelectionAction(instance:any,op:string){
 if(!instance?.id)return;
 if(op==='inferName')return inferInstanceName(instance);
 if(op==='convert'){await convertInstanceToPrism(instance);return;}
 if(op==='delete'){if(await ask(t('app.confirmRemove', { name: instance.name }),'',true))await run('instance.delete',{instance:instance.id,confirm:true});return;}
 if(op==='group'){await moveInstanceToGroup(instance);return;}
 const labels:Record<string,string>={rename:t('xmcl.instance.rename'),copy:t('xmcl.instance.copy')};
 if(labels[op]){const value=await ask(labels[op],instance.name||'');if(value===null)return;await run(`instance.${op}`,{instance:instance.id,name:value});return;}
 if(op==='verify'){await run('instance.verify',{instance:instance.id});return;}
 if(op==='stop'){await run('instance.stop',{instance:instance.id});return;}
 if(op==='shortcut'){await run('instance.create-shortcut',{instance:instance.id,target:'desktop'});return;}
 if(op==='export'){await openInstance(instance);notice.value=t('app.exportHint');return;}
}
async function askDelete(op:string,p:any,name:string){if(await ask(t('app.confirmRemove', { name }),'',true))await run(op,{...p,confirm:true});}
async function editSetting(s:any){const value=await ask(t('app.editSetting', { key: s.key }),JSON.stringify(s.value));if(value===null)return;try{await run('settings.set',{...settingScope(),key:s.key,value:JSON.parse(value)});}catch(e){error.value=t('app.invalidJson');}}
function isTaskFinished(value:any){return Boolean(value?.finished) || value?.running === false || ['succeeded','failed','aborted','finished','completed','cancelled','canceled'].includes(String(value?.state || value?.status || '').toLowerCase());}
function handleTaskUpdate(value:any){
 // The managed pack panel follows its own task and exposes Skip during game downloads.
 if(value?.operation==='instance.managed-pack.update')return;
 if(!value)return;
 if(launchTaskId.value && value.taskId!==launchTaskId.value)return;
 if(installProgressOpen.value && installTask.value?.taskId && value.taskId!==installTask.value.taskId)return;
 if(installProgressOpen.value && installTaskId.value && installTaskId.value===value.taskId)installTask.value=value;
 updateLaunchProgress(value);
 if(isTaskFinished(value)){if(launchInFlight && (value.failReason || value.successful===false)){launchError.value=value.failReason || value.details || t('app.launchTaskFailed');setLaunchState('failed');}taskSnapshot.value=null;taskCenterOpen.value=false;status.value='';}
 else {taskSnapshot.value=value;status.value=value.status || value.state || t('app.executing');}
}
async function installComponentVersion(component:any,version:string){
 if(!selected.value)return;
 const info={requestId:Symbol(), title: t('app.installingComponent', { name: component?.name || component?.id || t('app.component') }), name: version };
  beginInstallProgress(info);
 try {
  let task:any=await catalogExecute('neo.task.start',{operation:'instance.component.set-version',priority:'high',parameters:{instance:selected.value.id,component:component.id,version,important:component.id==='net.minecraft'}});
  while(task && !task.finished){
   onInstallProgress({...task, requestId:info.requestId});
   await new Promise(resolve=>setTimeout(resolve,300));
   task=await catalogExecute('neo.task.status',{taskId:task.taskId});
  }
  onInstallProgress({...task, requestId:info.requestId});
  if(!task || task.state!=='succeeded')throw new Error(task?.error || t('app.componentInstallFailed'));
  await refresh();
 } catch(exception){error.value=message(exception);}
 finally { endInstallProgress(info); }
}
let foregroundInstall: symbol | undefined;
function beginInstallProgress(info:any){foregroundInstall=info?.requestId;installProgressTitle.value=info?.title || t('app.installingPack');installTask.value=null;installTaskId.value='';installCancelling.value=false;installProgressOpen.value=true;}
function onInstallProgress(task:any){
 if(!task || task.requestId !== foregroundInstall)return;
 if(task.taskId){
  if(!installTaskId.value || installTask.value?.finished)installTaskId.value=String(task.taskId);
  if(installTaskId.value!==String(task.taskId))return;
 }
 installTask.value=task;
}
function onDownloadTaskSnapshot(snapshot:any){
 if(!snapshot?.taskId)return;
 if(installTaskId.value && String(snapshot.taskId)===installTaskId.value){
  installTask.value={ ...(installTask.value || {}), ...snapshot };
 }
}
function backgroundInstallProgress(){
 installProgressOpen.value=false;
 if(isPclShell.value){
  showPclToast({type:'info',title:'已转入后台运行',message:'可在右下角「下载与安装管理」中查看进度与详情',timeout:3000});
 }
}
function inspectDownloadTask(task:any){
 if(!task?.taskId)return;
 downloadManagerOpen.value=false;
 foregroundInstall=Symbol();
 installTaskId.value=String(task.taskId);
 installTask.value=task;
 installProgressTitle.value=String(task?.name || task?.parameters?.name || task?.parameters?.fileName || t('app.installingPack'));
 installCancelling.value=false;
 installProgressOpen.value=true;
}
function endInstallProgress(info?:any){
 if(info?.requestId !== foregroundInstall){
  if(isPclShell.value)showPclToast({type:info?.error?'error':'success',title:info?.name || info?.title,message:info?.error || t('app.operationDone'),timeout:3500});
  return;
 }
 const task=installTask.value,title=info?.title || installProgressTitle.value;
 const state=String(task?.state||'').toLowerCase();
 const failed=task?.successful===false || ['failed','error'].includes(state) || Boolean(task?.failReason || task?.error || info?.error);
 if(failed){
  if(info?.error && (!installTaskId.value || installProgressOpen.value)){
   installTask.value={ ...(task || {}), operation: info.operation || task?.operation, name: info.name || task?.name, state: 'failed', successful: false, status: t('tasks.states.failed'), error: info.error, details: info.error };
  }
  installCancelling.value=false;
  if(!installProgressOpen.value && isPclShell.value){
   showPclToast({type:'error',title:t('tasks.states.failed'),message:String(info?.error || task?.error || task?.failReason || title),timeout:4500});
  }
  return;
 }
 if(state==='succeeded' && isPclShell.value){
  showPclToast({type:'success',title:t('app.operationDone'),message:t('app.completed', { name: title }),timeout:3500});
 }
 if(installProgressOpen.value && (!installTaskId.value || !task?.taskId || String(task.taskId)===installTaskId.value)){
  installProgressOpen.value=false;installCancelling.value=false;installTask.value=null;installTaskId.value='';
 }
}
function closeInstallProgress(){
 installProgressOpen.value=false;installCancelling.value=false;installTask.value=null;installTaskId.value='';
}

async function exportInstance(payload:any){
  if(!selected.value)return;
  const info={requestId:Symbol(), title:t('app.exportingInstance'),name:selected.value.name};
  beginInstallProgress(info);
  try{
    let task:any=await call('neo.task.start',{operation:'instance.export',priority:'high',parameters:{instance:selected.value.id,output:payload.output,format:payload.format||'zip',name:payload.name,version:payload.version,summary:payload.summary,author:payload.author,optionalFiles:Boolean(payload.optionalFiles),overwrite:payload.overwrite!==false,items:payload.items,fileSelection:payload.fileSelection,modMode:payload.modMode||'auto',recommendedRAM:payload.recommendedRAM||0}});
    while(task && !task.finished){onInstallProgress({...task, requestId:info.requestId});await new Promise(resolve=>setTimeout(resolve,400));task=await call('neo.task.status',{taskId:task.taskId});}
    onInstallProgress({...task, requestId:info.requestId});
    if(!task || task.state!=='succeeded')throw new Error(task?.error||t('app.exportFailed'));
    notice.value=t('app.exportedTo') + ' '+(payload.output||'');
  }catch(e){error.value=message(e);}
  finally{endInstallProgress(info);}
}
async function cancelInstallProgress(){
 const taskId=installTask.value?.taskId;
 if(!taskId)return;
 installCancelling.value=true;
 try{await launcher.execute('neo.task.cancel',{taskId});}
 finally{if(installTaskId.value===taskId)installCancelling.value=false;}
}
async function cancel(){try{if(launchTaskId.value)await call('neo.task.cancel',{taskId:launchTaskId.value});else await call('task.cancel');if(launchInFlight || launchUiState.value==='launching'){setLaunchState('cancelled');launchError.value=t('app.launchCancelled');resetLaunchUiSoon();}}catch(e){error.value=message(e);}}
async function openFolder(){
 if(!selected.value)return;
 try{
  // Always resolve the current instance. Cached details can belong to the
  // previously selected instance when the user switches tabs quickly.
  const info=await call('instance.get',{instance:selected.value.id});
  const path=info?.paths?.root || info?.root;
  if(!path)throw new Error(t('app.instanceDirUnread'));
  await launcher.openPath(path);
  if(isPclShell.value) showPclToast({type:'success',title:t('app.folderOpened'),message:path,timeout:2500});
  else quasar.notify({type:'positive',message:t('app.folderOpenedPath', { path }),timeout:2500,position:'top',progress:true});
 }catch(e){error.value=message(e);}
}
async function copyText(value:string){try{await navigator.clipboard?.writeText(value);notice.value=t('app.copiedClipboard');}catch{/* Clipboard may be unavailable in the web preview. */}}
// Launch reauthentication arrives on the owning async task, not the
// standalone account.login event stream. Never submit a second login.
let loginOwner = '';
let cancelledLogin = '';
function clearLaunchLogin(){
 if(loginOwner){deviceShown.value=false;device.value=null;}
 loginOwner='';cancelledLogin='';
}
function syncLaunchLogin(task:any){
 if(!task.taskId || task.taskId!==launchTaskId.value || task.taskId===cancelledLogin)return;
 if(!task.deviceUrl){clearLaunchLogin();return;}
 if(loginOwner===task.taskId && device.value?.url===task.deviceUrl && device.value?.code===(task.deviceCode || ''))return;
 loginOwner=task.taskId;
 device.value={url:task.deviceUrl,code:task.deviceCode || '',expiresIn:task.deviceExpiresIn};
 deviceShown.value=true;
}
async function cancelDeviceLogin(){
 if(loginOwner && loginOwner===launchTaskId.value){
  cancelledLogin=loginOwner;
  deviceShown.value=false;device.value=null;
  await cancel();
  return;
 }
 deviceShown.value=false;device.value=null;
 try{await launcher.execute('task.cancel',{});}catch{/* the login may already have finished */}
}
async function openDeviceBrowser(){const url=String(device.value?.url || '');if(!url)return;try{await call('desktop.open-url',{url});}catch(e){error.value=message(e);}}
async function copyDeviceCode(){const code=String(device.value?.code || '');if(code)await copyText(code);}
const subscriptions = new Set<() => void>();
let disposed = false;
async function registerListener(register: () => Promise<() => void>) {
  try {
    const stop = await register();
    if (disposed) stop();
    else subscriptions.add(stop);
  } catch (e) {
    if (!disposed) error.value = message(e);
  }
}
const openConversionTaskCenter = () => { taskCenterOpen.value = true; };
useLauncherUpdates({
 canCheck: () => !editorInstanceId && !resourceDownloadInstance && connected.value && !busy.value && !installProgressOpen.value && !startupState.value?.needsSetup && !instances.value.some((instance: any) => instance.running),
 execute: (operation) => call(operation),
 available: (release) => {
  quasar.notify({ type: 'info', message: t('pcl.setup.newVersion', { version: release.versionName || release.versionTag }), timeout: 15000,
   actions: [{ label: t('pcl.auto2.k087db63ab1'), handler: () => {
    void call('launcher.update.apply', { versionTag: release.versionTag }).catch((exception) => { error.value = message(exception); });
   } }] });
 },
});
onMounted(async () => {
  if (editorInstanceId || resourceDownloadInstance) return;
  window.addEventListener('luna-neo-task-started', openConversionTaskCenter);
  void initPclMusic();
  void registerListener(() => launcher.onStream(receiveStream));
  void registerListener(() => launcher.onExit((reason)=>{connected.value=false;sessions.clear();consoleSubscription='';consoleMonitorId.value='';consoleState.value=t('app.backendExited');for(const item of instances.value)item.running=false;if(selected.value)selected.value.running=false;error.value=reason.message || t('app.backendDisconnected');}));
  void registerListener(() => launcher.onEvent(async(raw:any)=>{recordRuntimeDebug('event','launcher-event','event received',{kind:raw?.kind,operation:raw?.operation});if(raw.kind==='input'){if(raw.context?.type==='restricted-downloads'||raw.choices?.[0]?.kind==='import-profile'||isContinueConfirmation(raw.choices)){legacyTaskInteraction.value={...raw,context:{...raw,...raw.context}};return;}const opts=raw.choices?.map((x:any,n:number)=>({label:typeof x==='string'?x:(x.name||x.label||JSON.stringify(x)),value:n}));const v=await ask(raw.prompt,'',false,opts||null,raw.secret);try{await launcher.respond(v===null?{interactionId:raw.interactionId,cancel:true}:{interactionId:raw.interactionId,value:v});}catch(e){error.value=message(e);}}else if(raw.kind==='device_code'){device.value=raw.data || raw;deviceShown.value=true;}else if(raw.kind==='status'){const messageText=raw.message || raw.data?.message || (typeof raw.data==='string'?raw.data:t('app.executing'));if(launchInFlight){launchStage.value=messageText;setLaunchState('launching');void appendConsole(`[${t('app.launchPrefix')}] ${messageText}`,launchingId);}status.value=messageText;}else if(raw.kind==='task'){handleTaskUpdate(raw.task || raw.data || null);}}));
  try {
    const [, startup] = await Promise.all([refresh(), call('startup.status')]);
    if (disposed) return;
    startupState.value = startup;
    if (startupState.value?.needsSetup) settings.value = await call('settings.list', { scope: 'launcher' });
  } catch (e) {
    if (!disposed) error.value = message(e);
  }
});
onUnmounted(() => {
  disposed = true;
  ++refreshGeneration;
  stopLaunchProgressAnimation();
  if (pclRouteAnimationTimer) clearTimeout(pclRouteAnimationTimer);
  window.removeEventListener('luna-neo-task-started', openConversionTaskCenter);
  for (const stop of subscriptions) stop();
  subscriptions.clear();
});
</script>
<style scoped>
.pcl-device-dialog{width:520px;max-width:94vw;background:var(--pcl-c6)!important}
.pcl-device-code{margin:0 16px;padding:14px;border:1px solid var(--pcl-card-border);border-radius:4px;background:var(--pcl-c7);color:var(--pcl-c2);font:700 26px/1.2 ui-monospace,Consolas,monospace;letter-spacing:.18em;text-align:center;user-select:all}
.pcl-device-url{display:block;padding:8px 10px;overflow-wrap:anywhere;border:1px solid var(--pcl-card-border);border-radius:4px;background:var(--pcl-c8);color:var(--pcl-text);font:12px/1.5 ui-monospace,Consolas,monospace;user-select:all}
.device-card{width:500px;max-width:94vw;background:rgba(31,31,40,.96)!important;border:1px solid rgba(255,255,255,.12);border-radius:20px}.device-card :deep(.q-btn){text-transform:none}.device-code{padding:18px;text-align:center;border-radius:12px;background:rgba(99,102,241,.18);font:700 28px ui-monospace,SFMono-Regular,Consolas,monospace;letter-spacing:.18em}.form{max-width:720px}.console{height:360px;overflow:auto;white-space:pre-wrap;overflow-wrap:anywhere;background:#0a0e16;padding:16px;font-size:12px;user-select:text;border:1px solid rgba(255,255,255,.06);border-radius:12px}.workspace-heading{display:flex;justify-content:space-between;align-items:flex-end;gap:24px;margin:12px 0 28px}.workspace-heading h1{margin:3px 0 6px;font-size:32px;letter-spacing:-.03em}.workspace-heading p{margin:0;color:var(--neo-muted)}.eyebrow{color:var(--neo-primary);font-size:11px;font-weight:700;letter-spacing:.14em}.heading-actions{display:flex;gap:10px}.library-toolbar{display:flex;align-items:center;gap:20px;padding:6px 14px;margin-bottom:22px;background:var(--neo-panel);border:1px solid var(--neo-border);border-radius:14px}.library-search{flex:1}.library-count{color:var(--neo-muted);font-size:13px}.library-count strong{color:white;font-size:18px;margin-right:4px}.instance-card{overflow:hidden;background:var(--neo-panel)!important;border:1px solid var(--neo-border);border-radius:16px;transition:transform .18s,border-color .18s,box-shadow .18s}.instance-card:hover{transform:translateY(-3px);border-color:rgba(129,140,248,.55);box-shadow:0 14px 36px rgba(0,0,0,.25)}.instance-art{height:112px;padding:16px;display:flex;align-items:flex-end;justify-content:space-between;background:linear-gradient(135deg,#312e81,#4f46e5 50%,#0f172a);color:#fff}.instance-art span{padding:5px 9px;border-radius:20px;background:rgba(0,0,0,.3);font-size:11px}.instance-name{font-size:18px;font-weight:700}.instance-meta{display:flex;align-items:center;gap:5px;margin-top:8px;color:var(--neo-muted);font-size:13px}.instance-id{margin-top:5px;color:#64748b;font-size:11px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}.instance-actions{border-top:1px solid var(--neo-border);padding:10px 14px}.instance-actions .q-btn:first-child{flex:1}.neo-page :deep(h5),.neo-page :deep(h6){letter-spacing:-.015em}.neo-page :deep(.q-card){border-radius:16px}.neo-page :deep(.q-field--outlined .q-field__control){border-radius:10px}.neo-page :deep(.q-btn){border-radius:9px;text-transform:none;font-weight:600}.neo-page :deep(.q-banner){border-radius:10px}.neo-page :deep(.q-item){border-radius:9px}.neo-page :deep(.q-tab){text-transform:none}.neo-page :deep(.q-list--bordered){border-color:var(--neo-border);border-radius:12px;overflow:hidden}
.global-search{width:620px;max-width:94vw;background:rgba(29,29,38,.98)!important;border:1px solid rgba(255,255,255,.12);border-radius:16px}.global-search :deep(.q-item){min-height:58px}.global-search :deep(.q-avatar){background:rgba(255,255,255,.08)}
.pcl-route-enter-active,.pcl-route-leave-active{transition:opacity .18s,transform .35s cubic-bezier(.16,1.3,.3,1)}.pcl-route-enter-from{opacity:0;transform:translateX(20px)}.pcl-route-leave-to{opacity:0;transform:translateX(-20px)}
@media(max-width:700px){.workspace-heading{display:block}.heading-actions{margin-top:18px}.heading-actions .q-btn{flex:1}.library-toolbar{padding-left:10px}.library-count{display:none}}

.pcl-standalone-root {
  width: 100vw;
  height: 100vh;
  overflow: hidden;
  background: var(--pcl-page-bg);
}

@keyframes pcl-route-slide-forward {
  from { opacity: .72; transform: translateX(34px); }
  to { opacity: 1; transform: translateX(0); }
}

@keyframes pcl-route-slide-backward {
  from { opacity: .72; transform: translateX(-34px); }
  to { opacity: 1; transform: translateX(0); }
}

.pcl-route-slide-forward { animation: pcl-route-slide-forward .34s cubic-bezier(.16, 1, .3, 1); }
.pcl-route-slide-backward { animation: pcl-route-slide-backward .34s cubic-bezier(.16, 1, .3, 1); }
</style>
