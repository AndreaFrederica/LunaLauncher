<template>
  <section class="pcl-page pcl-account-page" :class="{ 'is-embedded': embedded }">
    <aside v-if="!embedded" class="pcl-page-nav">
      <PclNavResizeHandle />
      <div class="pcl-page-nav__title"><span class="material-icons">person</span><span>{{ t('account.account') }}</span></div>
      <div class="pcl-page-nav__group">{{ t('account.management') }}</div>
      <button v-for="item in items" :key="item.id" class="pcl-page-nav__item" :class="{ active: section === item.id }" @click="openSection(item.id)">
        <PclIcon :name="item.icon" :size="18" /><span>{{ item.label }}</span>
      </button>
      <div class="pcl-page-nav__hint"><span class="material-icons">info_outline</span><span>{{ t('account.hint') }}</span></div>
    </aside>
    <main class="pcl-page-main">
      <nav v-if="embedded" class="pcl-account-embedded-tabs" :aria-label="t('account.management')">
        <button v-for="item in items" :key="item.id" type="button" :class="{ active: section === item.id }" @click="openSection(item.id)">
          <PclIcon :name="item.icon" :size="16" /><span>{{ item.label }}</span>
        </button>
      </nav>
      <PclHint v-if="accountError" theme="red" closable @close="accountError = ''">{{ accountError }}</PclHint>
      <PclAccountProfileSection v-show="section === 'profile'" />

      <PclAccountServicesSection v-show="section === 'services'" />
      <PclAccountToolsSection v-show="section === 'tools'" />
    </main>
        <PclAccountLoginDialog />
        <PclAccountPresetDialog />
        <PclAccountLocalUserDialog />
  </section>
</template>
<script setup lang="ts">
import { confirmAction } from '../../../../common/confirm-action';
import { canAddOfflineAccount } from '../../../../common/accountAvailability';
import { unifiedPassLogin } from '../../../../unifiedPass';
import { littleSkinLogin, isLittleSkinPasswordLogin } from '../../../../littleSkinLogin';
import { computed, onMounted, provide, reactive, ref, toRef } from 'vue';
import { useI18n } from 'vue-i18n';
import { Platform } from 'quasar';
import PclAccountPanel from './PclAccountPanel.vue';
import PclCard from '../../components/PclCard.vue';
import PclButton from '../../components/PclButton.vue';
import PclCheckbox from '../../components/PclCheckbox.vue';
import PclHint from '../../components/PclHint.vue';
import PclIcon from '../../components/PclIcon.vue';
import PclNavResizeHandle from '../../components/PclNavResizeHandle.vue';
import { PclAccountContextKey } from './PclAccountContext';
import PclIconButton from '../../components/PclIconButton.vue';
import PclInput from '../../components/PclInput.vue';
import PclListItem from '../../components/PclListItem.vue';
import PclLoading from '../../components/PclLoading.vue';
import PclSelect from '../../components/PclSelect.vue';
import PclAccountLocalUserDialog from './PclAccountLocalUserDialog.vue';
import PclAccountLoginDialog from './PclAccountLoginDialog.vue';
import PclAccountPresetDialog from './PclAccountPresetDialog.vue';
import PclAccountProfileSection from './PclAccountProfileSection.vue';
import PclAccountServicesSection from './PclAccountServicesSection.vue';
import PclAccountToolsSection from './PclAccountToolsSection.vue';
import { isTaskItemFinished, taskRowsEqual } from '../../composables/useTaskProgress';

import { useLauncherSessionStore } from '../../../../common/launcher-session';
const launcherSession = useLauncherSessionStore();
type Execute = (operation: string, parameters?: Record<string, unknown>) => Promise<any>;
const props = defineProps<{ accounts: any[]; busy: boolean; execute: Execute; embedded?: boolean }>();
const emit = defineEmits<{ changed: []; 'cancel-login': [] }>();
const { t } = useI18n();
const items = computed(() => [{ id: 'profile', label: t('account.account'), icon: 'user', description: t('account.emptyHint') }, { id: 'services', label: t('account.services'), icon: 'shield-check', description: t('account.hint') }, { id: 'tools', label: t('account.tools'), icon: 'tool-case', description: t('account.refreshAll') }]);
const section = ref('profile'), presets = ref<any[]>([]), helper = ref<any>(null), runtimeInfo = ref<any>({}), loginShown = ref(false), presetShown = ref(false), editingPreset = ref<any>(null), loginType = ref('microsoft');
const presetTest = ref<any>(null), testingPreset = ref('');
const loginBusy = ref(false), loginError = ref(''), accountError = ref('');
const loginTaskId = ref(''), loginDeviceUrl = ref(''), loginDeviceCode = ref('');
const loginStatus = ref(''), loginSteps = ref<any[]>([]);
const localSettings = ref<Record<string, any>>({}), localDataRoot = ref(''), helperChecked = ref(false);
const localServiceError = ref('');
const localExternal = ref(false), localPort = ref('25585'), localPublicUrl = ref(''), localUsers = ref<any[]>([]);
const localUserShown = ref(false), localUserForm = reactive({ username: '', password: '' });
const refreshing = ref(false);
const microsoftModes = computed(() => [{ label: t('account.browserMode'), value: 'oauth' }, { label: t('account.deviceMode'), value: 'device' }]);
const offlineAccountAllowed = computed(() => canAddOfflineAccount(runtimeInfo.value, props.accounts));
const loginTypes = computed(() => [
  ...(offlineAccountAllowed.value ? [{ label: t('account.addOffline'), value: 'offline' }] : []),
  { label: t('account.microsoftLogin'), value: 'microsoft' },
  ...(runtimeInfo.value?.thirdPartyAccountAllowed === false ? [] : [
    { label: t('account.localServer'), value: 'local' },
    { label: 'Yggdrasil / Authlib Injector', value: 'yggdrasil' },
    { label: t('ui.littleSkin'), value: 'littleskin' },
    { label: t('neo.extra.unifiedPass'), value: 'unified-pass' },
  ]),
]);
const offlineUuidModes = computed(() => [{label:t('account.offlineDefault'),value:'default'},{label:t('account.offlineRandom'),value:'random'},{label:t('account.offlineCustom'),value:'custom'}]);
const loginPreset = ref('custom');
const loginForm = reactive<any>({ username: '', password: '', authUrl: '', sessionUrl: '', sourceName: '', authenticateEndpoint: '', refreshEndpoint: '', validateEndpoint: '', profileEndpoint: '', oauthTokenEndpoint: '', tokenType: 'Standard', serverId: '', minecraftProfileName: '', microsoftMode: Platform.is.android ? 'device' : 'oauth', offlineUuidMode: 'default', offlineUuid: '', littleSkinMode: 'password' });
const loginPresetOptions = computed(() => [
  { label: t('account.customServer'), value: 'custom' },
  ...presets.value.filter((preset: any) => !preset.official && !preset.managedLocal).map((preset: any) => ({ label: preset.name, value: preset.name })),
]);
const presetForm = reactive<any>({ name: '', authUrl: '', sessionUrl: '', tokenType: 'Standard' });
async function loadPresets() { try { const result = await props.execute('account.preset.list'); presets.value = Array.isArray(result) ? result : []; } catch { presets.value = []; } }
async function loadRuntime() { try { runtimeInfo.value = await props.execute('runtime.info', {}); } catch { runtimeInfo.value = {}; } }
onMounted(() => { void loadPresets(); void loadRuntime(); });
function openLogin(type: string) {
  if (!loginTypes.value.some(option => option.value === type)) type = 'microsoft';
  loginType.value = type;
  loginError.value = '';
  loginPreset.value = 'custom';
  Object.assign(loginForm, { username: '', password: '', authUrl: '', sessionUrl: '', sourceName: '',
    authenticateEndpoint: '', refreshEndpoint: '', validateEndpoint: '', profileEndpoint: '', oauthTokenEndpoint: '',
    tokenType: 'Standard', serverId: '', minecraftProfileName: '', microsoftMode: Platform.is.android ? 'device' : 'oauth',
    offlineUuidMode: 'default', offlineUuid: '', littleSkinMode: 'password' });
  loginShown.value = true;
}
function applyLoginPreset(name: string) {
  loginForm.password = '';
  if (name === 'custom') {
    Object.assign(loginForm, { authUrl: '', sessionUrl: '', sourceName: '', tokenType: 'Standard',
      authenticateEndpoint: '', refreshEndpoint: '', validateEndpoint: '', profileEndpoint: '', oauthTokenEndpoint: '' });
    return;
  }
  const preset = presets.value.find((item: any) => item.name === name);
  if (!preset) return;
  Object.assign(loginForm, {
    authUrl: preset.authUrl || '', sessionUrl: preset.sessionUrl === preset.authUrl ? '' : preset.sessionUrl || '',
    sourceName: preset.sourceName || preset.name || '',
    authenticateEndpoint: preset.authenticateEndpoint || '', refreshEndpoint: preset.refreshEndpoint || '',
    validateEndpoint: preset.validateEndpoint || '', profileEndpoint: preset.profileEndpoint || '',
    oauthTokenEndpoint: preset.oauthTokenEndpoint || '', tokenType: preset.tokenType || 'Standard',
  });
}
async function loadLocalServiceStatus() {
  try {
    const status = await props.execute('local.yggdrasil.status');
    localExternal.value = Boolean(status?.external);
    localPort.value = String(status?.port || 25585);
    localPublicUrl.value = String(status?.publicUrl || '');
    localServiceError.value = status?.error || (status?.running ? '' : t('ui.localServiceUnavailable'));
    localUsers.value = (Array.isArray(status?.users) ? status.users : []).filter((user: any) => !String(user.username || '').startsWith('snapshot-'));
    if (status?.dataDirectory) localDataRoot.value = String(status.dataDirectory);
  } catch (exception) {
    localServiceError.value = exception instanceof Error ? exception.message : String(exception);
    localUsers.value = [];
  }
}
async function applyLocalService() {
  try {
    await props.execute('local.yggdrasil.configure', {
      external: localExternal.value,
      port: Number(localPort.value) || 25585,
      publicUrl: localPublicUrl.value.trim(),
    });
    await loadLocalServiceStatus();
  } catch (exception) {
    alert(exception instanceof Error ? exception.message : String(exception));
  }
}
function openLocalUser() {
  localUserForm.username = '';
  localUserForm.password = '';
  localUserShown.value = true;
}
async function createLocalUser() {
  try {
    await props.execute('local.yggdrasil.users.create', { username: localUserForm.username, password: localUserForm.password });
    localUserShown.value = false;
    await loadLocalServiceStatus();
  } catch (exception) {
    alert(exception instanceof Error ? exception.message : String(exception));
  }
}
async function removeLocalUser(user: any) {
  if (!await confirmAction(t('pcl.accountPage.deleteLocalUser', { name: user.username }))) return;
  try {
    await props.execute('local.yggdrasil.users.remove', { id: user.id, confirm: true });
    await loadLocalServiceStatus();
  } catch (exception) {
    alert(exception instanceof Error ? exception.message : String(exception));
  }
}

function localBool(key: string): boolean {
  const value = localSettings.value[key];
  if (typeof value === 'string') return ['true', '1', 'yes', 'on'].includes(value.trim().toLowerCase());
  return Boolean(value);
}
async function loadLocalSettings() {
  try {
    const list = await props.execute('settings.list', { scope: 'launcher' });
    const entries = Array.isArray(list) ? list : (list?.entries || []);
    localSettings.value = Object.fromEntries(entries.map((entry: any) => [entry.key, entry.value]));
  } catch {
    localSettings.value = {};
  }
  try {
    const info = await props.execute('runtime.info', {});
    const root = String(info?.dataRoot || '');
    localDataRoot.value = root ? `${root.replace(/[\\/]+$/, '')}/yggdrasil` : '';
  } catch {
    localDataRoot.value = '';
  }
}
async function setLocalSetting(key: string, value: boolean) {
  try {
    const current = localSettings.value[key];
    const normalized = typeof current === 'string' ? String(value) : value;
    await props.execute('settings.set', { scope: 'launcher', key, value: normalized });
    await loadLocalSettings();
  } catch (exception) {
    accountError.value = exception instanceof Error ? exception.message : String(exception);
  }
}
async function openLocalDir() {
  if (localDataRoot.value) await props.execute('desktop.open-path', { path: localDataRoot.value });
}
function cancelLogin() {
  loginGeneration += 1;
  const taskId = loginTaskId.value;
  loginShown.value = false;
  loginBusy.value = false;
  loginDeviceUrl.value = '';
  loginDeviceCode.value = '';
  if (taskId) void props.execute('neo.task.cancel', { taskId }).catch(() => {});
  loginTaskId.value = '';
  emit('cancel-login');
}

async function openDeviceUrl() {
  if (!loginDeviceUrl.value) return;
  try {
    await props.execute('desktop.open-url', { url: loginDeviceUrl.value });
  } catch (exception) {
    loginError.value = exception instanceof Error ? exception.message : String(exception);
    try { window.open(loginDeviceUrl.value, '_blank', 'noopener,noreferrer'); } catch { /* WebView may block popups. */ }
  }
}

async function copyDeviceCode() {
  if (!loginDeviceCode.value) return;
  try { await navigator.clipboard.writeText(loginDeviceCode.value); } catch { /* ignore */ }
}

let loginGeneration = 0;
async function submitLogin() {
  if (!loginTypes.value.some(option => option.value === loginType.value)) return;
  if (loginType.value === 'local' && (!loginForm.username.trim() || !loginForm.password)) return;
  const generation = ++loginGeneration;
  const payload: any = loginType.value === 'unified-pass' ? unifiedPassLogin(loginForm)
    : loginType.value === 'local' ? {
        type: 'yggdrasil', managedLocal: true, sourceName: t('account.localServer'),
        username: loginForm.username.trim(), password: loginForm.password,
      }
    : loginType.value === 'littleskin' ? littleSkinLogin(loginForm) : { type: loginType.value, ...loginForm };
  delete payload.littleSkinMode;
  delete payload.microsoftMode;
  if (loginType.value === 'microsoft') payload.useDeviceCode = loginForm.microsoftMode !== 'oauth';
  if (loginType.value === 'offline' && runtimeInfo.value?.restrictedOfflineName) {
    payload.username = runtimeInfo.value.restrictedOfflineName;
    payload.offlineUuidMode = 'default';
    delete payload.offlineUuid;
  }
  if (loginType.value !== 'offline') { delete payload.offlineUuidMode; delete payload.offlineUuid; }
  if (!payload.username && !(loginType.value === 'littleskin' && !isLittleSkinPasswordLogin(loginForm)) && loginType.value !== 'microsoft') return;
  if (loginType.value === 'littleskin' && isLittleSkinPasswordLogin(loginForm) && !loginForm.password) return;
  loginBusy.value = true;
  loginError.value = '';
  loginDeviceUrl.value = '';
  loginDeviceCode.value = '';
  loginStatus.value = t('pcl.accountPage.preparingLogin');
  loginSteps.value = [];
  try {
    {
      let task: any = await props.execute('neo.task.start', { operation: 'account.login', priority: 'high', parameters: payload });
      if (generation !== loginGeneration) {
        if (task?.taskId) void props.execute('neo.task.cancel', { taskId: task.taskId }).catch(() => {});
        return;
      }
      loginTaskId.value = task?.taskId || '';
      while (task && !isTaskItemFinished(task)) {
        if (generation !== loginGeneration) return;
        const nextUrl = task.deviceUrl || '';
        const openMicrosoft = Platform.is.android && loginType.value === 'microsoft' && loginForm.microsoftMode === 'oauth'
          && nextUrl !== loginDeviceUrl.value && nextUrl.startsWith('https://login.microsoftonline.com/');
        loginDeviceUrl.value = nextUrl;
        if (openMicrosoft) void openDeviceUrl();
        loginDeviceCode.value = task.deviceCode || '';
        loginStatus.value = task.status || task.details || loginStatus.value;
        const nextSteps = Array.isArray(task.children) ? task.children : [];
        if (!taskRowsEqual(loginSteps.value, nextSteps)) loginSteps.value = nextSteps;
        await new Promise(resolve => setTimeout(resolve, 400));
        task = await props.execute('neo.task.status', { taskId: task.taskId });
      }
      if (generation !== loginGeneration) return;
      if (!task || task.state !== 'succeeded') throw new Error(task?.error || t('pcl.accountPage.loginFailed'));
      if (task.loginAccountId) {
        await launcherSession.selectLoggedInAccount(task.loginAccountId, () => generation === loginGeneration);
      }
    }
    loginShown.value = false;
    loginDeviceUrl.value = '';
    loginDeviceCode.value = '';
    loginStatus.value = '';
    loginSteps.value = [];
    loginTaskId.value = '';
    emit('changed');
  } catch (exception) {
    if (generation === loginGeneration) loginError.value = exception instanceof Error ? exception.message : String(exception);
  } finally {
    if (generation === loginGeneration) {
      loginBusy.value = false;
      loginStatus.value = '';
      loginSteps.value = [];
    }
  }
}
function presetInfo(preset: any) {
  if (preset.official) return t('pcl.accountPage.officialPreset');
  if (preset.managedLocal) return t('pcl.accountPage.localPreset');
  return `${preset.authUrl || ''} · ${preset.sessionUrl || ''}${preset.builtin ? ` · ${t('account.builtin')}` : ''}`;
}
async function testPreset(preset: any, mode: 'ping' | 'function') {
  if (testingPreset.value) return;
  const url = preset.testUrl || preset.authUrl || preset.sessionUrl;
  if (!url) { presetTest.value = { name: preset.name, passed: false, message: t('pcl.accountPage.noTestUrl') }; return; }
  testingPreset.value = preset.name;
  presetTest.value = null;
  try {
    const result = await props.execute('account.preset.test', { url, mode });
    presetTest.value = { name: preset.name, ...result };
  } catch (exception) {
    presetTest.value = { name: preset.name, passed: false, message: exception instanceof Error ? exception.message : String(exception) };
  } finally {
    testingPreset.value = '';
  }
}
function openPreset(preset?: any) { editingPreset.value = preset || null; Object.assign(presetForm, preset ? { name: preset.name, authUrl: preset.authUrl || '', sessionUrl: preset.sessionUrl === preset.authUrl ? '' : preset.sessionUrl || '' } : { name: '', authUrl: '', sessionUrl: '', tokenType: 'Standard' }); presetShown.value = true; }
async function savePreset() {
  try {
    const payload: any = { ...presetForm };
    if (editingPreset.value) await props.execute('account.preset.edit', { originalName: editingPreset.value.name, ...payload });
    else await props.execute('account.preset.add', payload);
    presetShown.value = false;
    await loadPresets();
  } catch (exception) {
    accountError.value = exception instanceof Error ? exception.message : String(exception);
  }
}
async function removePreset(preset: any) {
  try {
    await props.execute('account.preset.remove', { name: preset.name, confirm: true });
    await loadPresets();
  } catch (exception) {
    accountError.value = exception instanceof Error ? exception.message : String(exception);
  }
}
async function refreshAll() {
  if (refreshing.value) return;
  refreshing.value = true;
  accountError.value = '';
  try {
    let tasks: any[] = [];
    for (const account of props.accounts) {
      const key = String(account.internalId || account.id || account.profileName);
      const task = await props.execute('neo.task.start', { operation: 'account.refresh', priority: 'high', parameters: { account: key } });
      if (task?.taskId) tasks.push(task);
    }
    while (tasks.some(task => task && !isTaskItemFinished(task))) {
      await new Promise(resolve => setTimeout(resolve, 300));
      tasks = await Promise.all(tasks.map(task => isTaskItemFinished(task) ? task : props.execute('neo.task.status', { taskId: task.taskId })));
    }
    const failed = tasks.find(task => task?.state !== 'succeeded');
    if (failed) throw new Error(failed.error || t('pcl.accountPage.refreshFailed'));
    emit('changed');
  } catch (exception) {
    accountError.value = exception instanceof Error ? exception.message : String(exception);
  } finally {
    refreshing.value = false;
  }
}
async function checkAuthlib() {
  try {
    helper.value = await props.execute('authentication.helper.status', { helper: 'authlib-injector' });
  } catch {
    helper.value = null;
  } finally {
    helperChecked.value = true;
  }
}
async function installAuthlib() {
  try {
    await props.execute('authentication.helper.install', { helper: 'authlib-injector' });
    await checkAuthlib();
  } catch (exception) {
    accountError.value = exception instanceof Error ? exception.message : String(exception);
  }
}
function openSection(id: string) {
  section.value = id;
  if (id === 'services') void loadServiceData();
}
async function loadServiceData() {
  await loadPresets();
  await loadLocalSettings();
  await checkAuthlib();
  await loadLocalServiceStatus();
}


provide(PclAccountContextKey, { t, props, emit, accounts: toRef(props, 'accounts'), busy: toRef(props, 'busy'), execute: props.execute, embedded: props.embedded, items, section, presets, helper, runtimeInfo, loginShown, presetShown, editingPreset, loginType, presetTest, testingPreset, loginBusy, loginError, accountError, loginTaskId, loginDeviceUrl, loginDeviceCode, loginStatus, loginSteps, localSettings, localDataRoot, helperChecked, localExternal, localPort, localPublicUrl, localServiceError, localUsers, localUserShown, localUserForm, refreshing, microsoftModes, offlineAccountAllowed, loginTypes, offlineUuidModes, loginPreset, loginForm, loginPresetOptions, presetForm, presetInfo, openLogin, openPreset, removePreset, testPreset, refreshAll, checkAuthlib, installAuthlib, localBool, setLocalSetting, openLocalDir, loadLocalServiceStatus, applyLocalService, openLocalUser, removeLocalUser, createLocalUser, applyLoginPreset, cancelLogin, openDeviceUrl, copyDeviceCode, submitLogin, savePreset, openSection });
</script>
<style>
.pcl-account-section {
  display: block;
  min-width: 0;
}
.pcl-page{display:flex;min-height:100%;width:100%;color:#31485d}.pcl-page-nav{width:var(--pcl-page-nav-width, 220px);min-width:var(--pcl-page-nav-width, 220px);padding:25px 14px 30px 0;border-right:1px solid #d8e2eb}.pcl-page-nav__title{display:flex;align-items:center;gap:10px;padding:0 15px 20px;color:#315d80;font-size: calc(18px * var(--pcl-font-scale, 1));font-weight:700}.pcl-page-nav__title .material-icons{color:#3b83b7}.pcl-page-nav__group{padding:18px 15px 7px;color:#8a99a7;font-size: calc(10px * var(--pcl-font-scale, 1));font-weight:800;letter-spacing:.12em}.pcl-page-nav__item{display:flex;align-items:center;gap:10px;width:100%;height:39px;padding:0 14px;border:0;border-radius:5px;background:transparent;color:#607488;text-align:left;font:inherit;font-size: calc(13px * var(--pcl-font-scale, 1));cursor:pointer}.pcl-page-nav__item:hover,.pcl-page-nav__item.active{background:#dcecf8;color:#236a9f}.pcl-page-nav__item.active{font-weight:700;box-shadow:inset 3px 0 #3c8bc9}.pcl-page-nav__hint{display:flex;gap:8px;margin:28px 12px 0;padding:11px;border:1px solid #d9e4ec;border-radius:5px;color:#8a99a7;font-size: calc(11px * var(--pcl-font-scale, 1));line-height:1.5}.pcl-page-main{flex:1;min-width:0;padding:30px 34px 54px}.pcl-page-header{display:flex;justify-content:space-between;align-items:flex-end;gap:24px;padding-bottom:20px;border-bottom:1px solid #d8e2eb}.pcl-page-header h1{margin:4px 0 5px;color:#2f5979;font-size: calc(28px * var(--pcl-font-scale, 1))}.pcl-page-header p{margin:0;color:#81909d;font-size: calc(13px * var(--pcl-font-scale, 1))}.pcl-kicker{color:#4284b2;font-size: calc(10px * var(--pcl-font-scale, 1));letter-spacing:.16em;font-weight:800}.pcl-panel{margin-top:22px;padding:22px;border:1px solid #d5e0e8;background:#fff!important;border-radius:7px;box-shadow:0 4px 13px #22445f12}.pcl-card-heading{display:flex;align-items:center;justify-content:space-between;margin-bottom:14px;color:#355d79;font-weight:700;font-size: calc(16px * var(--pcl-font-scale, 1))}.pcl-account-actions{display:flex;gap:9px;flex-wrap:wrap}.pcl-muted{color:#81909d;font-size: calc(12px * var(--pcl-font-scale, 1))}.pcl-dialog{width:520px;max-width:94vw;background:#fff;color:#31485d}.pcl-dialog h3{margin:4px 0 0;color:#2f5979}
.pcl-account-empty {
  min-height: 300px;
}

.pcl-account-service-list {
  max-height: 460px;
  overflow-y: auto;
}

.pcl-account-actions {
  margin-top: 0;
}

.pcl-local-status {
  display: flex;
  align-items: center;
  gap: 8px;
  margin-bottom: 12px;
  color: var(--pcl-text);
  font-size: calc(13px * var(--pcl-font-scale, 1));
}

.pcl-local-status strong {
  font-weight: 700;
}

.pcl-local-status > span:last-child {
  color: var(--pcl-muted);
}

.pcl-local-status__dot {
  width: 9px;
  height: 9px;
  border-radius: 50%;
  background: var(--pcl-danger);
}

.pcl-local-status__dot.ok {
  background: #34d399;
}

.pcl-local-path {
  overflow: hidden;
  color: var(--pcl-text);
  font: calc(12px * var(--pcl-font-scale, 1))/1.5 ui-monospace, Consolas, monospace;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.pcl-login-dialog {
  overflow: visible;
  background: var(--pcl-c6) !important;
}

.pcl-login-body {
  display: flex;
  flex-direction: column;
  gap: 10px;
  overflow: visible;
}

.pcl-login-field {
  display: flex;
  flex-direction: column;
  gap: 4px;
  color: var(--pcl-muted);
  font-size: calc(12px * var(--pcl-font-scale, 1));
}

.pcl-login-field .pcl-input,
.pcl-login-field .pcl-select {
  width: 100%;
}

.pcl-login-device {
  display: flex;
  flex-direction: column;
  gap: 7px;
  padding: 12px;
  border: 1px solid color-mix(in srgb, var(--pcl-c1) 45%, transparent);
  border-radius: 6px;
  background: color-mix(in srgb, var(--pcl-c1) 10%, transparent);
}

.pcl-login-device__label {
  color: var(--pcl-muted);
  font-size: calc(12px * var(--pcl-font-scale, 1));
}

.pcl-login-device__code {
  color: var(--pcl-text);
  font: 700 calc(24px * var(--pcl-font-scale, 1))/1.2 ui-monospace, Consolas, monospace;
  letter-spacing: 4px;
}

.pcl-login-device__url {
  overflow-wrap: anywhere;
  color: var(--pcl-muted);
  font: calc(12px * var(--pcl-font-scale, 1))/1.5 ui-monospace, Consolas, monospace;
}

.pcl-local-network {
  display: flex;
  flex-direction: column;
  gap: 9px;
  padding: 12px;
  border: 1px solid var(--pcl-border);
  border-radius: 5px;
  background: var(--pcl-c8);
}

.pcl-local-network__head,
.pcl-local-users__head {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 10px;
}

.pcl-local-network__head strong,
.pcl-local-users__head strong {
  color: var(--pcl-text);
  font-size: calc(12px * var(--pcl-font-scale, 1));
}

.pcl-local-network__grid {
  display: grid;
  grid-template-columns: 130px 1fr;
  gap: 10px;
}

.pcl-local-users {
  display: flex;
  flex-direction: column;
  gap: 8px;
  margin-top: 10px;
  padding: 12px;
  border: 1px solid var(--pcl-border);
  border-radius: 5px;
  background: var(--pcl-c8);
}

.pcl-local-users__list {
  display: flex;
  flex-direction: column;
  gap: 2px;
}

.pcl-local-users__row {
  display: flex;
  align-items: center;
  gap: 7px;
  min-height: 30px;
  padding: 0 5px;
  border-bottom: 1px solid var(--pcl-border);
  color: var(--pcl-text);
  font-size: calc(11px * var(--pcl-font-scale, 1));
}

.pcl-local-users__row span {
  flex: 1;
}

.pcl-local-users__row small {
  color: var(--pcl-muted);
  font-size: calc(9px * var(--pcl-font-scale, 1));
}

@media (max-width: 700px) {
  .pcl-local-network__grid { grid-template-columns: 1fr; }
}

.pcl-login-progress {
  display: flex;
  flex-direction: column;
  gap: 5px;
  margin: 2px 0 4px;
  padding: 8px 10px;
  border: 1px solid var(--pcl-border);
  border-radius: 5px;
  background: var(--pcl-c8);
}

.pcl-login-progress__head {
  display: flex;
  align-items: center;
  gap: 7px;
  color: var(--pcl-text);
  font-size: calc(11px * var(--pcl-font-scale, 1));
}

.pcl-login-progress__step {
  display: flex;
  align-items: center;
  gap: 6px;
  min-width: 0;
  color: var(--pcl-muted);
  font-size: calc(10px * var(--pcl-font-scale, 1));
}

.pcl-login-progress__step > span:nth-child(2) {
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.pcl-login-progress__step small {
  margin-left: auto;
  color: var(--pcl-c5);
  font-size: calc(9px * var(--pcl-font-scale, 1));
}

.pcl-login-progress__dot {
  flex: 0 0 5px;
  width: 5px;
  height: 5px;
  border-radius: 50%;
  background: var(--pcl-c5);
}

.pcl-login-progress__dot.running { background: var(--pcl-c3); }
.pcl-login-progress__dot.succeeded { background: #34d399; }
.pcl-login-progress__dot.failed { background: #fb7185; }

.pcl-account-page.is-embedded {
  display: block;
  height: auto;
  overflow: visible;
  background: transparent;
}

.pcl-account-page.is-embedded .pcl-page-main {
  width: 100%;
  height: auto;
  padding: 0;
  overflow: visible;
}

.pcl-account-embedded-tabs { display: flex; flex-wrap: wrap; gap: 4px; margin-bottom: 10px; }
.pcl-account-embedded-tabs button { display: inline-flex; align-items: center; gap: 5px; padding: 5px 9px; border: 1px solid var(--pcl-border); border-radius: 3px; background: var(--pcl-c8); color: var(--pcl-muted); font: inherit; font-size: calc(10px * var(--pcl-font-scale, 1)); cursor: pointer; }
.pcl-account-embedded-tabs button.active { border-color: var(--pcl-c3); color: var(--pcl-c3); background: var(--pcl-c6); }
</style>

