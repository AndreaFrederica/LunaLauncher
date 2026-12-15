<template>
  <q-dialog v-model="loginShown" @hide="loginForm.password = ''" persistent>
    <q-card class="login-card text-white">
      <q-card-section>
        <div class="eyebrow">{{ t('ui.accountLogin') }}</div>
        <div class="text-h6">{{ loginTitle }}</div>
        <p class="text-caption text-grey-5">{{ t('xmcl.account.loginHint') }}</p>
      </q-card-section>
      <q-card-section>
        <template v-if="loginType === 'littleskin'">
          <q-select v-model="loginForm.littleSkinMode" @update:model-value="loginForm.password = ''; error = ''" :disable="busy" dark outlined emit-value map-options :options="[{ label: t('ui.littleSkinTraditional'), value: 'password' }, { label: t('ui.littleSkinOAuth'), value: 'oauth' }]" :label="t('ui.littleSkinLoginMode')" class="q-mb-md" />
          <q-banner class="bg-blue-grey-9 q-mb-md">{{ t(loginForm.littleSkinMode === 'oauth' ? 'ui.littleSkinOAuthHint' : 'ui.littleSkinTraditionalHint') }}</q-banner>
          <q-input v-if="isLittleSkinPasswordLogin(loginForm)" v-model="loginForm.password" dark outlined type="password" :label="t('xmcl.account.password')" />
        </template>
        <q-input v-if="loginType === 'yggdrasil' || loginType === 'unified-pass' || (loginType === 'littleskin' && isLittleSkinPasswordLogin(loginForm))" v-model="loginForm.username" dark outlined :label="loginType === 'unified-pass' ? t('ui.passUser') : loginType === 'littleskin' ? t('ui.littleSkinUser') : t('xmcl.account.username')" autofocus class="q-mb-md" />
        <q-input v-if="loginType === 'offline' && restrictedOfflineName" :model-value="restrictedOfflineName" readonly dark outlined :label="t('xmcl.account.offlinePlayer')" />
        <q-input v-else-if="loginType === 'offline'" v-model="loginForm.username" dark outlined :label="t('xmcl.account.offlinePlayer')" />
        <template v-if="loginType === 'yggdrasil'">
          <q-select v-model="loginForm.presetName" clearable dark outlined :options="presets" option-label="name" option-value="name" emit-value map-options :label="t('xmcl.account.authService')" class="q-mb-md" @update:model-value="applyPreset" />
          <q-input v-model="loginForm.password" dark outlined type="password" :label="t('xmcl.account.password')" class="q-mb-md" />
          <q-input v-if="!loginForm.managedLocal" v-model="loginForm.authUrl" placeholder="littleskin.cn" dark outlined :label="t('xmcl.account.authUrl')" class="q-mb-md" />
          <q-input v-if="!loginForm.managedLocal" v-model="loginForm.sessionUrl" :placeholder="loginForm.authUrl" dark outlined :label="t('xmcl.account.sessionUrl')" />
        </template>
        <template v-if="loginType === 'unified-pass'">
          <q-input v-model="loginForm.password" dark outlined type="password" :label="t('xmcl.account.password')" class="q-mb-md" />
          <q-input v-model="loginForm.serverId" dark outlined :label="t('ui.passId')" class="q-mb-md" />
          <q-btn flat :disable="busy || !validServerId(loginForm.serverId)" :label="t('ui.passRegister')" @click="registerUnifiedPass" />
        </template>
        <q-banner v-if="loginType === 'microsoft'" class="bg-blue-grey-9">{{ t('xmcl.account.microsoftHint') }}</q-banner>
      </q-card-section>
      <q-banner v-if="error" class="bg-red-9">{{ isLittleSkinEmailVerificationError(loginType, loginForm, error) ? t('ui.littleSkinEmailVerification') : error }}</q-banner>
      <q-card-actions align="right">
        <q-btn flat :label="t('common.cancel')" @click="loginShown = false" />
        <q-btn color="primary" :label="t('xmcl.account.continue')" :disable="(loginType === 'unified-pass' && !canLogin(loginForm)) || (loginType === 'littleskin' && isLittleSkinPasswordLogin(loginForm) && (!loginForm.username.trim() || !loginForm.password))" :loading="busy" @click="submitLogin" />
      </q-card-actions>
    </q-card>
  </q-dialog>
</template>

<script setup lang="ts">
import { canLogin, validServerId, registrationUrl } from '../../../unifiedPass';
import { isLittleSkinPasswordLogin, isLittleSkinEmailVerificationError } from '../../../littleSkinLogin';
import { inject } from 'vue';
import { XmclAccountContextKey } from './XmclAccountContext';

const context = inject(XmclAccountContextKey);
if (!context) throw new Error('XmclAccountContext is missing');
const { t, execute, error, busy, presets, loginShown, loginType, loginForm, loginTitle, restrictedOfflineName, applyPreset, submitLogin } = context;
async function registerUnifiedPass() {
  const url = registrationUrl(loginForm.value.serverId);
  if (!url) return;
  try { await execute('desktop.open-url', { url }); }
  catch (e) { error.value = String(e); }
}
</script>

