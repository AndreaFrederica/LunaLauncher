<template>
<q-dialog v-model="loginShown" :persistent="loginBusy" @hide="loginForm.password = ''">
      <q-card class="pcl-dialog pcl-login-dialog">
        <q-card-section>
          <div class="pcl-kicker">{{ t('account.login') }}</div>
          <h3>{{ t('account.add') }}</h3>
        </q-card-section>
        <q-card-section v-if="!($q.platform.is.android && loginBusy)" class="pcl-login-body">
          <label class="pcl-login-field">
            <span>{{ t('account.loginMethod') }}</span>
            <PclSelect v-model="loginType" :disabled="loginBusy" @update:model-value="loginForm.username = ''; loginForm.password = ''; loginError = ''" :options="loginTypes" />
          </label>
          <template v-if="loginType === 'littleskin'">
            <label class="pcl-login-field"><span>{{ t('ui.littleSkinLoginMode') }}</span><PclSelect v-model="loginForm.littleSkinMode" @update:model-value="loginForm.password = ''; loginError = ''" :disabled="loginBusy" :options="[{ label: t('ui.littleSkinTraditional'), value: 'password' }, { label: t('ui.littleSkinOAuth'), value: 'oauth' }]" /></label>
            <PclHint theme="blue">{{ t(loginForm.littleSkinMode === 'oauth' ? 'ui.littleSkinOAuthHint' : 'ui.littleSkinTraditionalHint') }}</PclHint>
          </template>
          <label v-if="loginType !== 'littleskin' || isLittleSkinPasswordLogin(loginForm)" class="pcl-login-field">
            <span>{{ loginType === 'microsoft' ? t('account.playerNameOptional') : loginType === 'unified-pass' ? t('ui.passUser') : loginType === 'littleskin' ? t('ui.littleSkinUser') : t('account.playerName') }}</span>
            <code v-if="loginType === 'offline' && runtimeInfo.restrictedOfflineName">{{ runtimeInfo.restrictedOfflineName }}</code>
            <PclInput v-else v-model="loginForm.username" :placeholder="loginType === 'microsoft' ? t('account.optional') : loginType === 'unified-pass' ? t('ui.passUser') : loginType === 'littleskin' ? t('ui.littleSkinUser') : t('account.enterPlayerName')" />
          </label>
          <template v-if="loginType === 'offline' && !runtimeInfo.restrictedOfflineName">
            <label class="pcl-login-field">
              <span>{{ t('account.offlineUuidMode') }}</span>
              <PclSelect v-model="loginForm.offlineUuidMode" :options="offlineUuidModes" />
            </label>
            <label v-if="loginForm.offlineUuidMode === 'custom'" class="pcl-login-field">
              <span>{{ t('account.customUuid') }}</span>
              <PclInput v-model="loginForm.offlineUuid" :placeholder="t('account.uuidPlaceholder')" />
            </label>
          </template>
          <label v-if="loginType === 'local' || loginType === 'yggdrasil' || loginType === 'unified-pass' || (loginType === 'littleskin' && isLittleSkinPasswordLogin(loginForm))" class="pcl-login-field">
            <span>{{ t('account.password') }}</span>
            <PclInput v-model="loginForm.password" type="password" :placeholder="t('account.password')" />
          </label>
          <template v-if="loginType === 'yggdrasil'">
            <label class="pcl-login-field">
              <span>{{ t('account.authServer') }}</span>
              <PclSelect v-model="loginPreset" :options="loginPresetOptions" @update:model-value="applyLoginPreset" />
            </label>
            <label class="pcl-login-field">
              <span>{{ t('account.authUrl') }}</span>
              <PclInput v-model="loginForm.authUrl" placeholder="littleskin.cn" />
            </label>
            <label class="pcl-login-field">
              <span>{{ t('account.sessionUrl') }}</span>
              <PclInput v-model="loginForm.sessionUrl" :placeholder="loginForm.authUrl" />
            </label>
            <label class="pcl-login-field">
              <span>{{ t('account.serviceNameOptional') }}</span>
              <PclInput v-model="loginForm.sourceName" :placeholder="t('account.displayName')" />
            </label>
          </template>
          <template v-if="loginType === 'unified-pass'">
            <label class="pcl-login-field"><span>{{ t('ui.passId') }}</span><PclInput v-model="loginForm.serverId" :placeholder="t('ui.passId')" /></label>
            <PclButton :disabled="loginBusy || !validServerId(loginForm.serverId)" @click="registerUnifiedPass">{{ t('ui.passRegister') }}</PclButton>
          </template>
          <template v-if="loginType === 'microsoft'">
            <label class="pcl-login-field">
              <span>{{ t('account.microsoftMode') }}</span>
              <PclSelect v-model="loginForm.microsoftMode" :options="microsoftModes" />
            </label>
            <PclHint theme="blue">
              {{ loginForm.microsoftMode === 'oauth' ? t('account.browserHint') : t('account.deviceHint') }}
            </PclHint>
            <label class="pcl-login-field">
              <span>{{ t('account.profileName') }}</span>
              <PclInput v-model="loginForm.minecraftProfileName" :placeholder="t('account.optional')" />
            </label>
          </template>
        </q-card-section>
        <div v-if="loginBusy" class="pcl-login-progress">
          <div class="pcl-login-progress__head"><PclLoading inline /><span>{{ loginStatus || t('account.checkingStatus') }}</span></div>
          <div v-for="step in ($q.platform.is.android && loginDeviceUrl ? [] : loginSteps.slice(0, 8))" :key="step.id || step.label" class="pcl-login-progress__step">
            <span class="pcl-login-progress__dot" :class="step.state" />
            <span>{{ step.label || step.status || t('account.checking') }}</span>
            <small>{{ step.status || step.details || '' }}</small>
          </div>
        </div>
        <div v-if="loginDeviceUrl" class="pcl-login-device">
          <div class="pcl-login-device__label">{{ loginDeviceCode ? t('account.browserCode') : ($q.platform.is.android ? t('account.openBrowser') : t('account.browserOpened')) }}</div>
          <code v-if="loginDeviceCode" class="pcl-login-device__code">{{ loginDeviceCode }}</code>
          <code class="pcl-login-device__url">{{ $q.platform.is.android ? loginDeviceUrl.split(/[?#]/)[0] : loginDeviceUrl }}</code>
          <div class="pcl-actions">
            <PclButton size="sm" icon="external-link" @click="openDeviceUrl">{{ t('account.openBrowser') }}</PclButton>
            <PclButton v-if="loginDeviceCode" size="sm" icon="copy" @click="copyDeviceCode">{{ t('account.copyCode') }}</PclButton>
          </div>
        </div>
        <PclHint v-if="loginError" theme="red" closable @close="loginError = ''">{{ isLittleSkinEmailVerificationError(loginType, loginForm, loginError) ? t('ui.littleSkinEmailVerification') : loginError }}</PclHint>
        <q-card-actions align="right">
          <PclButton variant="ghost" @click="cancelLogin">{{ t('account.cancel') }}</PclButton>
          <PclButton variant="highlight" :disabled="busy || loginBusy || (loginType === 'local' && (!loginForm.username.trim() || !loginForm.password)) || (loginType === 'littleskin' && isLittleSkinPasswordLogin(loginForm) && (!loginForm.username.trim() || !loginForm.password)) || (loginType === 'unified-pass' && !canLogin(loginForm)) || (!loginForm.username && !['microsoft', 'littleskin'].includes(loginType) && !(loginType === 'offline' && runtimeInfo.restrictedOfflineName))" @click="submitLogin">
            {{ loginBusy ? t('account.waitLogin') : t('account.continue') }}
          </PclButton>
        </q-card-actions>
      </q-card>
    </q-dialog>
</template>
<script setup lang="ts">
import { canLogin, validServerId, registrationUrl } from '../../../../unifiedPass';
import { isLittleSkinPasswordLogin, isLittleSkinEmailVerificationError } from '../../../../littleSkinLogin';
import { inject } from 'vue'; import { PclAccountContextKey } from './PclAccountContext';
import PclButton from '../../components/PclButton.vue'; import PclHint from '../../components/PclHint.vue'; import PclInput from '../../components/PclInput.vue'; import PclLoading from '../../components/PclLoading.vue'; import PclSelect from '../../components/PclSelect.vue';
const context = inject(PclAccountContextKey); if (!context) throw new Error('PclAccountContext is missing');
const { t, props, emit, accounts, busy, execute, embedded, items, section, presets, helper, runtimeInfo, loginShown, presetShown, editingPreset, loginType, presetTest, testingPreset, loginBusy, loginError, loginTaskId, loginDeviceUrl, loginDeviceCode, loginStatus, loginSteps, localSettings, localDataRoot, helperChecked, localExternal, localPort, localPublicUrl, localUsers, localUserShown, localUserForm, refreshing, microsoftModes, offlineAccountAllowed, loginTypes, offlineUuidModes, loginPreset, loginForm, loginPresetOptions, presetForm, presetInfo, openLogin, openPreset, removePreset, testPreset, refreshAll, checkAuthlib, installAuthlib, localBool, setLocalSetting, openLocalDir, loadLocalServiceStatus, applyLocalService, openLocalUser, removeLocalUser, createLocalUser, applyLoginPreset, cancelLogin, openDeviceUrl, copyDeviceCode, submitLogin, savePreset } = context;
async function registerUnifiedPass() {
  const url = registrationUrl(loginForm.serverId);
  if (!url) return;
  try { await execute('desktop.open-url', { url }); }
  catch (e) { loginError.value = String(e); }
}
</script>
<style scoped>
@media (max-width: 600px), (max-height: 520px) {
  .pcl-login-dialog { max-height: 90dvh; overflow-y: auto; }
  .pcl-login-dialog .pcl-login-device { margin: 0 12px; min-width: 0; }
  .pcl-login-device__url { overflow-wrap: anywhere; white-space: normal; }
  .pcl-login-device .pcl-actions { display: flex; flex-wrap: wrap; }
}
</style>
