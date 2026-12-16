<template>
  <q-dialog :model-value="shown" persistent>
    <q-card class="ef-dialog" :class="{ 'ef-dialog--profiles': choosingProfile }">
      <q-card-section>
        <h3 class="ef-dialog__title">{{ review ? t('untrustedPack.title') : choosingProfile ? t('importProfiles.title') : confirming ? t('neo.auto2.k9deb52e20d') : interaction?.choices ? '选择' : '输入' }}</h3>
        <PackReviewFiles v-if="review?.files?.length" :key="reviewKey ?? undefined" :files="review.files" />
        <p v-else-if="!choosingProfile">{{ interaction?.prompt }}</p>
        <div v-if="review" class="pack-review">
          <small v-if="review.truncated">{{ t('untrustedPack.truncated', { shown: review.files?.length, total: review.fileCount }) }}</small>
          <label><input v-model="trusted" type="checkbox" :disabled="seconds > 0" /> {{ t('untrustedPack.trust') }}</label>
          <small role="status">{{ seconds ? t('untrustedPack.wait', { seconds }) : '' }}</small>
        </div>
        <p v-if="interaction?.error" class="ef-dialog__error">{{ interaction.error }}</p>
      </q-card-section>
      <q-card-section v-if="choosingProfile" class="ef-dialog__profiles">
        <ImportProfileChoices v-model="answer" :choices="interaction?.choices || []" />
      </q-card-section>
      <q-card-section v-else-if="!confirming">
        <EfSelect v-if="interaction?.choices" v-model="answer" :options="choiceOptions" />
        <div v-else-if="login" style="display:grid;gap:10px">
          <strong>{{ login.provider }} · {{ login.destination }}</strong>
          <label>{{ login.provider === 'LittleSkin' ? (zh ? 'LittleSkin 注册邮箱' : 'LittleSkin email') : (zh ? '用户名' : 'Username') }}
            <EfInput v-model="loginName" :type="login.provider === 'LittleSkin' ? 'email' : 'text'" /></label>
          <label>{{ zh ? '密码' : 'Password' }}<EfInput v-model="answer" type="password" /></label>
        </div>
        <EfInput v-else v-model="answer" :type="interaction?.secret ? 'password' : 'text'" />
      </q-card-section>
      <q-card-actions align="right">
        <EfButton variant="ghost" @click="cancel">{{ choosingProfile && !hasValidProfile ? t('importProfiles.close') : t('neo.auto2.k4d0b4688c7') }}</EfButton>
        <EfButton v-if="!choosingProfile || hasValidProfile" variant="accent" :disabled="blocked || (choosingProfile && !validProfileSelected)"
          @click="submit">{{ review ? t('untrustedPack.continue') : choosingProfile ? t('importProfiles.confirm') : t(confirming ? 'neo.auto2.k1fc1afc5c5' : 'neo.auto2.kb56d9ac6c5') }}</EfButton>
      </q-card-actions>
    </q-card>
  </q-dialog>
</template>

<script setup lang="ts">
import { computed, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import { isContinueConfirmation, usePackReview } from '../../../common/continueConfirmation';
import PackReviewFiles from '../../../components/PackReviewFiles.vue';
import ImportProfileChoices from '../../../components/ImportProfileChoices.vue';
import EfButton from './EfButton.vue';
import EfInput from './EfInput.vue';
import EfSelect from './EfSelect.vue';

const props = defineProps<{ shown: boolean; request: any }>();
const emit = defineEmits<{ submit: [value: any]; cancel: [] }>();

const { t, locale } = useI18n();
const zh = computed(() => String(locale.value).startsWith('zh'));
const loginName = ref('');
const answer = ref<string | number>('');
const interaction = computed(() => props.request?.request ?? props.request);
const login = computed(() => interaction.value?.type === 'account-login' ? interaction.value : null);
watch(() => login.value?.interactionId, () => { loginName.value = login.value?.username || ''; }, { immediate: true });
function loginValue() { return JSON.stringify({ username: loginName.value.trim(), password: answer.value }); }

const { review, key: reviewKey, seconds, trusted, blocked, allows } = usePackReview(
  () => props.shown ? interaction.value : null, () => props.request?.taskId,
);
const confirming = computed(() => isContinueConfirmation(interaction.value?.choices));
const choosingProfile = computed(() => interaction.value?.choices?.[0]?.kind === 'import-profile');
const hasValidProfile = computed(() => interaction.value?.choices?.some((choice: any) => !choice.disabled));
const validProfileSelected = computed(() => {
  const choice = interaction.value?.choices?.[Number(answer.value)];
  return typeof answer.value === 'number' && choice && !choice.disabled;
});
const choiceOptions = computed(() => (interaction.value?.choices || []).map((x: any, n: number) => ({ label: typeof x === 'string' ? x : (x.name || x.label || JSON.stringify(x)), value: n })));

watch(() => interaction.value?.interactionId, () => { answer.value = ''; });

function submit() {
  if (login.value && (!loginName.value.trim() || !answer.value)) return;
  const value = login.value ? loginValue() : confirming.value ? 1 : answer.value;
  if (allows(value)) emit('submit', value);
}

function cancel() {
  if (confirming.value) emit('submit', 0);
  else emit('cancel');
}
</script>

<style scoped>
.ef-dialog--profiles { width: 720px; max-width: 94vw; }
.ef-dialog__profiles { max-height: 58vh; overflow: auto; }
.ef-dialog__error { color: var(--ef-danger); font-size: 12px; }
.pack-review label { display: flex; align-items: baseline; gap: .5em; margin-top: .8em; font-weight: 600; }
.pack-review input { flex: none; }
.pack-review small { display: block; min-height: 1.5em; }
</style>
