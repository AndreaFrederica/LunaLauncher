<template>
  <!-- Port of XMCL Me.vue / MeProfilePanel / UserAccountSwitcher layout. -->
  <div class="xmcl-account-page" :class="{ 'pcl-account-page--classic': pcl }">
    <XmclAccountNav />
    <main class="xmcl-account-content">
      <XmclAccountProfileSection v-show="section === 'profile'" />
      <XmclAccountPresetsSection v-show="section === 'presets'" />
      <XmclAccountToolsSection v-show="section === 'tools'" />
      <q-banner v-if="error" class="bg-red-9 q-mt-md">{{ error }}</q-banner>
    </main>
    <XmclAccountLoginDialog />
    <XmclAccountPresetDialog />
  </div>
</template>
<script setup lang="ts">
import { canAddOfflineAccount } from '../../../common/accountAvailability';
import { useLauncherSessionStore } from '../../../common/launcher-session';
const launcherSession = useLauncherSessionStore();
import { unifiedPassLogin } from '../../../unifiedPass';
import { littleSkinLogin, isLittleSkinPasswordLogin } from '../../../littleSkinLogin';
import { computed, onMounted, provide, ref } from 'vue';
import { useI18n } from 'vue-i18n';
import XmclAccountNav from './XmclAccountNav.vue';
import XmclAccountProfileSection from './XmclAccountProfileSection.vue';
import XmclAccountPresetsSection from './XmclAccountPresetsSection.vue';
import XmclAccountToolsSection from './XmclAccountToolsSection.vue';
import XmclAccountLoginDialog from './XmclAccountLoginDialog.vue';
import XmclAccountPresetDialog from './XmclAccountPresetDialog.vue';
import { XmclAccountContextKey } from './XmclAccountContext';
const props=defineProps<{accounts:any[];busy:boolean;execute:(op:string,p?:Record<string,unknown>)=>Promise<any>;pcl?:boolean}>();const { t } = useI18n();const emit=defineEmits<{changed:[]}>();const section=ref('profile'),presets=ref<any[]>([]),helper=ref<any>(null),runtimeInfo=ref<any>({}),error=ref('');const activeAccount=computed(()=>launcherSession.selectedAccount||props.accounts.find((account:any)=>account.default)||props.accounts[0]);
const offlineAccountAllowed = computed(() => canAddOfflineAccount(runtimeInfo.value, props.accounts));
const thirdPartyAccountAllowed = computed(() => runtimeInfo.value.thirdPartyAccountAllowed !== false);
const restrictedOfflineName = computed(() => runtimeInfo.value.restrictedOfflineName || '');
const busy = computed(() => props.busy);
function skinFaceStyle(url:string){return {backgroundImage:`url(\"${String(url).replace(/\"/g,'%22')}\")`};}const sections=[{id:'profile',label:t('xmcl.account.profile'),icon:'person'},{id:'presets',label:t('xmcl.account.services'),icon:'dns'},{id:'tools',label:t('xmcl.account.tools'),icon:'build'}];
const loginShown=ref(false),loginType=ref('microsoft'),loginForm=ref<any>({username:'',password:'',authUrl:'',sessionUrl:'',serverId:'',presetName:'',managedLocal:false,sourceName:'',tokenType:'Standard',authenticateEndpoint:'',refreshEndpoint:'',validateEndpoint:'',profileEndpoint:'',oauthTokenEndpoint:'',littleSkinMode:'password'});const presetShown=ref(false),presetEditing=ref<any>(null),presetForm=ref<any>({name:'',authUrl:'',sessionUrl:'',tokenType:'Standard'});const loginTitle=computed(()=>({microsoft:t('xmcl.account.loginMicrosoft'),offline:t('xmcl.account.addOffline'),yggdrasil:t('xmcl.account.loginYggdrasil'),'unified-pass':t('xmcl.account.loginUnifiedPass'),littleskin:t('xmcl.account.loginLittleSkin')} as any)[loginType.value]||t('xmcl.account.loginAccount'));
function applyPreset(name:string){loginForm.value.password='';const preset=presets.value.find((p:any)=>p.name===name) || {};Object.assign(loginForm.value,{authUrl:preset.authUrl||'',sessionUrl:preset.sessionUrl===preset.authUrl?'':preset.sessionUrl||'',sourceName:preset.sourceName||preset.name||'',tokenType:preset.tokenType||'Standard',managedLocal:Boolean(preset.managedLocal),authenticateEndpoint:preset.authenticateEndpoint||'',refreshEndpoint:preset.refreshEndpoint||'',validateEndpoint:preset.validateEndpoint||'',profileEndpoint:preset.profileEndpoint||'',oauthTokenEndpoint:preset.oauthTokenEndpoint||''});}
function openLogin(type:string){error.value='';if(type==='offline'&&!offlineAccountAllowed.value)type='microsoft';const preset=presets.value.find((p:any)=>!p.builtin && !p.official);loginType.value=type;loginForm.value={littleSkinMode:'password',username:'',password:'',authUrl:'',sessionUrl:'',serverId:'',presetName:preset?.name||'',managedLocal:false,sourceName:'',tokenType:'Standard',authenticateEndpoint:'',refreshEndpoint:'',validateEndpoint:'',profileEndpoint:'',oauthTokenEndpoint:''};if(type==='yggdrasil'&&preset)applyPreset(preset.name);loginShown.value=true;}
async function submitLogin() {
  error.value = '';
  try {
    const parameters: Record<string, unknown> = loginType.value === 'littleskin' ? littleSkinLogin(loginForm.value) : { type: loginType.value };
    if (loginType.value === 'offline') {
      parameters.username = restrictedOfflineName.value || loginForm.value.username;
    } else if (loginType.value === 'littleskin' && isLittleSkinPasswordLogin(loginForm.value)) {
      if (!loginForm.value.username.trim() || !loginForm.value.password) return;
    } else if (loginType.value === 'unified-pass') {
      Object.assign(parameters, unifiedPassLogin(loginForm.value));
    } else if (loginType.value === 'yggdrasil') {
      const { presetName, serverId, littleSkinMode, ...form } = loginForm.value;
      Object.assign(parameters, form);
    }
    const account = await props.execute('account.login', parameters);
    if (account?.internalId) await launcherSession.selectLoggedInAccount(account.internalId);
    loginShown.value = false;
    emit('changed');
  } catch (exception) {
    error.value = String(exception);
  }
}
function onChanged(){emit('changed');}
function accountRef(account:any){return String(account?.internalId || account?.id || account?.profileName || '');}
async function loadPresets(){try{const r=await props.execute('account.preset.list');presets.value=Array.isArray(r)?r:[];}catch(e){error.value=String(e);}}
async function refreshAll(){for(const account of props.accounts)try{await props.execute('account.refresh',{account:accountRef(account)});}catch(e){error.value=String(e);}emit('changed');}
function editPreset(p:any){presetEditing.value=p;presetForm.value={name:p.name||'',authUrl:p.authUrl||'',sessionUrl:p.sessionUrl===p.authUrl?'':p.sessionUrl||'',tokenType:p.tokenType||'Standard'};presetShown.value=true;}
function addPreset(){presetEditing.value=null;presetForm.value={name:'',authUrl:'',sessionUrl:'',tokenType:'Standard'};presetShown.value=true;}
async function savePreset(){try{const p:any={...presetForm.value};if(presetEditing.value){await props.execute('account.preset.edit',{originalName:presetEditing.value.name,...p,authenticateEndpoint:presetEditing.value.authenticateEndpoint,refreshEndpoint:presetEditing.value.refreshEndpoint,validateEndpoint:presetEditing.value.validateEndpoint,profileEndpoint:presetEditing.value.profileEndpoint,oauthTokenEndpoint:presetEditing.value.oauthTokenEndpoint});}else await props.execute('account.preset.add',p);presetShown.value=false;await loadPresets();}catch(e){error.value=String(e);}}
async function removePreset(p:any){try{await props.execute('account.preset.remove',{name:p.name,confirm:true});await loadPresets();}catch(e){error.value=String(e);}}
async function checkAuthlib(){try{helper.value=await props.execute('authentication.helper.status',{helper:'authlib-injector'});}catch(e){error.value=String(e);}}
async function installAuthlib(){try{await props.execute('authentication.helper.install',{helper:'authlib-injector'});await checkAuthlib();}catch(e){error.value=String(e);}}
onMounted(() => { void loadPresets(); void loadRuntime(); });
async function loadRuntime(){try{runtimeInfo.value=await props.execute('runtime.info',{});}catch{runtimeInfo.value={};}}
provide(XmclAccountContextKey, { t, props, emit, activeAccount, offlineAccountAllowed, thirdPartyAccountAllowed, restrictedOfflineName, sections, section, skinFaceStyle, busy, execute: props.execute, accounts: props.accounts, presets, helper, error, openLogin, onChanged, addPreset, editPreset, removePreset, refreshAll, installAuthlib, checkAuthlib, loginShown, loginType, loginForm, loginTitle, applyPreset, submitLogin, presetShown, presetEditing, presetForm, savePreset });
</script>
<style>.login-card{width:520px;max-width:94vw;background:rgba(31,31,40,.96)!important;border:1px solid rgba(255,255,255,.12);border-radius:20px}.login-card .q-btn{text-transform:none}.xmcl-account-page{display:flex;min-height:680px;max-width:1250px;margin:0 auto}.xmcl-account-nav{width:250px;min-width:250px;padding:30px 18px;display:flex;flex-direction:column;align-items:stretch;gap:5px;border-right:1px solid rgba(255,255,255,.1)}.xmcl-account-avatar{width:76px;height:76px;border-radius:24px;display:flex;align-items:center;justify-content:center;background:linear-gradient(135deg,#6366f1,#312e81);margin-bottom:14px;overflow:hidden}.xmcl-account-avatar .account-face{display:block;width:100%;height:100%;border-radius:inherit;background-repeat:no-repeat;background-size:800% 800%;background-position:14.2857% 14.2857%}.xmcl-account-nav strong{font-size:18px;margin-bottom:18px}.xmcl-account-nav button{display:flex;align-items:center;gap:10px;padding:12px;border:0;border-radius:10px;background:transparent;color:rgba(255,255,255,.65);text-align:left;cursor:pointer}.xmcl-account-nav button:hover,.xmcl-account-nav button.active{background:rgba(129,140,248,.2);color:#fff}.xmcl-account-content{flex:1;min-width:0;padding:30px}.xmcl-account-header{display:flex;justify-content:space-between;align-items:flex-end;gap:20px;margin-bottom:24px}.xmcl-account-header h4{margin:4px 0;font-size:26px}.xmcl-account-header p{margin:0;color:rgba(255,255,255,.55)}.eyebrow{font-size:11px;letter-spacing:.14em;color:#a5b4fc;font-weight:700}.xmcl-preset-list{max-width:900px}@media(max-width:800px){.xmcl-account-page{display:block}.xmcl-account-nav{width:auto;min-width:0;border-right:0;border-bottom:1px solid rgba(255,255,255,.1);flex-direction:row;align-items:center;overflow:auto}.xmcl-account-avatar,.xmcl-account-nav strong{display:none}.xmcl-account-content{padding:20px 12px}.xmcl-account-header{display:block}.xmcl-account-header .row{margin-top:14px}}
.pcl-account-page--classic{color:#31485d;background:#f7f9fc}.pcl-account-page--classic .xmcl-account-nav{border-color:#dce4ec;background:#f7f9fc}.pcl-account-page--classic .xmcl-account-avatar{background:linear-gradient(135deg,#559bd0,#2f6eaa);border-radius:12px}.pcl-account-page--classic .xmcl-account-nav strong{color:#31577b}.pcl-account-page--classic .xmcl-account-nav button{color:#607488;border-radius:6px}.pcl-account-page--classic .xmcl-account-nav button:hover,.pcl-account-page--classic .xmcl-account-nav button.active{background:#dcecf8;color:#236a9f}.pcl-account-page--classic .xmcl-account-content{background:#f7f9fc}.pcl-account-page--classic .xmcl-account-header h4{color:#2f5979}.pcl-account-page--classic .xmcl-account-header p{color:#81909d}.pcl-account-page--classic .eyebrow{color:#4284b2}.pcl-account-page--classic .login-card{background:#fff!important;color:#31485d!important;border:1px solid #d5e0e8}.pcl-account-page--classic .login-card .text-grey-5{color:#81909d!important}.pcl-account-page--classic .login-card .q-field--dark .q-field__control{background:#fff}.pcl-account-page--classic .login-card .q-field--dark .q-field__native,.pcl-account-page--classic .login-card .q-field--dark .q-field__label,.pcl-account-page--classic .login-card .q-icon{color:#49677e}.pcl-account-page--classic .login-card .q-field--dark .q-field__control:before{border-color:#b9c9d6}.pcl-account-page--classic .login-card .bg-blue-grey-9{background:#f2f8fc!important;color:#698296}.pcl-account-page--classic .xmcl-preset-list{border-color:#d5e0e8}.pcl-account-page--classic .xmcl-preset-list .q-item__label{color:#49677e}.pcl-account-page--classic .xmcl-preset-list .q-item__label--caption{color:#81909d}.pcl-account-page--classic .text-grey-5{color:#81909d!important}@media(max-width:800px){.pcl-account-page--classic .xmcl-account-nav{background:#f7f9fc}}</style>
