<template>
  <q-dialog :model-value="!!current" persistent>
    <q-card
      class="task-interaction"
      :class="{
        'task-interaction--pcl': pcl,
        'task-interaction--restricted': restricted || choosingProfile,
        'pcl-dialog': pcl,
      }"
    >
      <q-card-section>
        <h3>{{ review ? t('untrustedPack.title') : choosingProfile ? t('importProfiles.title') : restricted ? t(downloadFailure ? 'importErrors.downloadTitle' : 'neo.auto2.k2c6ada7570') : current?.request.choices ? t('neo.auto2.k9deb52e20d') : t('neo.auto2.k87758bee86') }}</h3>
        <p v-if="restricted">{{ t(downloadFailure ? 'importErrors.downloadHint' : 'neo.auto2.k7c306073f8') }}</p>
        <PackReviewFiles v-if="review?.files?.length" :key="reviewKey ?? undefined" :files="review.files" />
        <p v-else-if="!choosingProfile && !restricted">{{ current?.request.prompt }}</p>
        <div v-if="review" class="pack-review">
          <small v-if="review.truncated">{{ t('untrustedPack.truncated', { shown: review.files?.length, total: review.fileCount }) }}</small>
          <label><input v-model="trusted" type="checkbox" :disabled="seconds > 0 || submitting" /> {{ t('untrustedPack.trust') }}</label>
          <small role="status">{{ seconds ? t('untrustedPack.wait', { seconds }) : '' }}</small>
        </div>
        <p v-if="error || current?.request.error" class="task-interaction__error" role="alert">{{ error || current?.request.error }}</p>
      </q-card-section>
      <q-card-section v-if="restricted" class="task-interaction__body">
        <div class="task-interaction__tools">
          <PclButton :disabled="submitting" @click="chooseDirectory">{{ t('neo.auto2.k55e40f47a9') }}</PclButton>
          <PclButton :disabled="submitting" @click="submit('scan')">{{ t('neo.auto2.kb9882a253f') }}</PclButton>
          <span>{{ t('neo.extra.filesChecked', { count: matchedCount }) }} / {{ files.length }}</span>
        </div>
        <p class="task-interaction__folders">{{ t('neo.extra.detectedDirectories', { directories: (current?.request.directories || []).join(', ') }) }}</p>
        <ul class="task-interaction__files">
          <li v-for="(file, index) in files" :key="`${file.hash}:${index}`">
            <div class="task-interaction__file-info">
              <strong>{{ file.name }}</strong>
              <span :class="{ verified: file.matched }">{{ file.matched ? t('neo.auto2.k7035f86dd0') : t('neo.auto2.k49fff9ac14') }}</span>
              <small v-if="file.localPath">{{ file.localPath }}</small>
              <small v-if="file.downloadUrl" class="task-interaction__url">{{ file.downloadUrl }}</small>
              <details v-if="file.downloadError" class="task-interaction__diagnostic">
                <summary>{{ t('importErrors.details') }} · {{ downloadErrorSummary(file.downloadError) }}</summary>
                <pre tabindex="0">{{ file.downloadError }}</pre>
              </details>
            </div>
            <div class="task-interaction__tools">
              <PclButton size="sm" :disabled="submitting || !safeUrl(file.url)" @click="openDownload(file.url)">{{ t('neo.auto2.k90ef710913') }}</PclButton>
              <PclButton size="sm" :disabled="submitting" @click="chooseFile(file.name)">{{ t('neo.auto2.k21a6f5a8d9') }}</PclButton>
            </div>
          </li>
        </ul>
      </q-card-section>
      <q-card-section v-else-if="choosingProfile" class="task-interaction__body">
        <ImportProfileChoices v-model="answer" :choices="current?.request.choices || []" :disabled="submitting" />
      </q-card-section>
      <q-card-section v-else-if="!confirming">
        <PclSelect v-if="current?.request.choices" v-model="answer" :options="choiceOptions" />
        <div v-else-if="login" style="display:grid;gap:10px">
          <strong>{{ login.provider }} · {{ login.destination }}</strong>
          <label>{{ login.provider === 'LittleSkin' ? (zh ? 'LittleSkin 注册邮箱' : 'LittleSkin email') : (zh ? '用户名' : 'Username') }}
            <PclInput v-model="loginName" :type="login.provider === 'LittleSkin' ? 'email' : 'text'" /></label>
          <label>{{ zh ? '密码' : 'Password' }}<PclInput v-model="answer" type="password" /></label>
        </div>
        <PclInput v-else v-model="answer" :type="current?.request.secret ? 'password' : 'text'" />
      </q-card-section>
      <q-card-actions align="right">
        <PclButton :variant="pcl ? 'ghost' : 'normal'" :disabled="submitting" @click="submit(confirming ? 0 : null)">{{ restricted ? t('neo.auto2.kaa385c0338') : choosingProfile && !hasValidProfile ? t('importProfiles.close') : t('neo.auto2.k4d0b4688c7') }}</PclButton>
        <PclButton v-if="!choosingProfile || hasValidProfile" variant="highlight"
          :disabled="!!(login && (!loginName.trim() || !answer)) || submitting || blocked || (restricted && !current?.request.complete) || ((choosingProfile || selectingProfile) && !validProfileSelected)"
          @click="submit(login ? loginValue() : restricted ? 'continue' : confirming ? 1 : answer)">{{ review ? t('untrustedPack.continue') : restricted ? t('neo.auto2.k4523bfbe2f') : choosingProfile ? t('importProfiles.confirm') : current?.request.choices ? t('neo.auto2.k1fc1afc5c5') : t('neo.auto2.kb56d9ac6c5') }}</PclButton>
      </q-card-actions>
    </q-card>
  </q-dialog>
</template>

<script setup lang="ts">
import { useI18n } from "vue-i18n";
const { t, locale } = useI18n();
import { computed, onBeforeUnmount, onMounted, ref, watch } from 'vue';
import { openUrl } from '@tauri-apps/plugin-opener';
import { launcher } from '../boot/launcher-api';
import { isContinueConfirmation, usePackReview, type PackReviewContext } from '../common/continueConfirmation';
import { formatError } from '../common/formatError';
import PackReviewFiles from './PackReviewFiles.vue';
import ImportProfileChoices from './ImportProfileChoices.vue';
import PclButton from '../themes/pcl/components/PclButton.vue';
import PclInput from '../themes/pcl/components/PclInput.vue';
import PclSelect from '../themes/pcl/components/PclSelect.vue';
import { pickPclDirectory, pickPclFile } from '../themes/pcl/composables/usePclFileDialog';

type Request = {
  interactionId: string; provider?: string; destination?: string; username?: string; type?: string; prompt?: string; secret?: boolean; choices?: any[];
  files?: { name: string; hash: string; url: string; matched: boolean; localPath: string; downloadUrl?: string; downloadError?: string }[];
  context?: PackReviewContext;
  downloadFailure?: boolean;
  directories?: string[]; complete?: boolean; error?: string;
};
const props = defineProps<{
  execute: (operation: string, parameters?: Record<string, unknown>) => Promise<any>;
  pcl?: boolean; legacy?: { interactionId: string; context: Request } | null;
}>();
const emit = defineEmits<{ 'legacy-finished': []; 'prompt-open': [open: boolean] }>();
const tasks = ref<any[]>([]);
const submitted = new Set<string>();
const current = computed(() => {
  if (props.legacy && !submitted.has(props.legacy.interactionId))
    return { taskId: '', request: { ...props.legacy.context, interactionId: props.legacy.interactionId } };
  const task = tasks.value.find(item => !item.finished && item.interaction?.interactionId && !submitted.has(item.interaction.interactionId));
  return task ? { taskId: String(task.taskId), request: task.interaction as Request } : null;
});
const restricted = computed(() => current.value?.request.type === 'restricted-downloads');
const downloadFailure = computed(() => current.value?.request.downloadFailure === true);
const files = computed(() => current.value?.request.files || []);
const matchedCount = computed(() => files.value.filter(file => file.matched).length);
const choiceOptions = computed(() => (current.value?.request.choices || []).map((choice, value) => ({
  label: typeof choice === 'string' ? choice : choice.label || choice.name || String(value), value,
})));
const zh = computed(() => String(locale.value).startsWith('zh'));
const loginName = ref('');
const answer = ref<string | number>('');
const { review, key: reviewKey, seconds, trusted, blocked, allows } = usePackReview(
  () => current.value?.request, () => current.value?.taskId,
);
const confirming = computed(() => isContinueConfirmation(current.value?.request.choices));
const login = computed(() => current.value?.request?.type === 'account-login' ? current.value?.request : null);
watch(() => login.value?.interactionId, () => { loginName.value = login.value?.username || ''; }, { immediate: true });
function loginValue() { return JSON.stringify({ username: loginName.value.trim(), password: answer.value }); }
const choosingProfile = computed(() => current.value?.request.choices?.[0]?.kind === 'import-profile');
const selectingProfile = computed(() => current.value?.request.context?.type === 'profile-selection');
const promptOpen = computed(() => choosingProfile.value || confirming.value);
watch(promptOpen, open => emit('prompt-open', open));
const hasValidProfile = computed(() => current.value?.request.choices?.some(choice => !choice.disabled));
const validProfileSelected = computed(() => {
  const choice = current.value?.request.choices?.[Number(answer.value)];
  return typeof answer.value === 'number' && choice && !choice.disabled;
});
const error = ref('');
const inFlight = ref(new Set<string>());
const submitting = computed(() => !!current.value && inFlight.value.has(current.value.request.interactionId));
let stopped = false;
let timer: ReturnType<typeof setTimeout> | undefined;
watch(() => current.value?.request.interactionId, () => {
  answer.value = current.value?.request.choices && !choosingProfile.value && !confirming.value && !selectingProfile.value ? 0 : '';
  error.value = '';
});

async function refresh() {
  try {
    const result = await props.execute('neo.task.list');
    if (!stopped) {
      const id = current.value?.request.interactionId;
      const next = [...(result?.tasks || [])];
      const index = id ? next.findIndex(task => task.interaction?.interactionId === id) : -1;
      if (index > 0) next.unshift(...next.splice(index, 1));
      tasks.value = next;
    }
  } catch { /* Backend disconnects are reported by the application shell. */ }
  if (!stopped) timer = setTimeout(refresh, 800);
}
onMounted(() => { void refresh(); });
onBeforeUnmount(() => { stopped = true; clearTimeout(timer); if (promptOpen.value) emit('prompt-open', false); });

async function submit(value: string | number | null) {
  const pending = current.value;
  if (!pending || submitting.value || !allows(value) || ((choosingProfile.value || selectingProfile.value) && value !== null && !validProfileSelected.value)) return;
  const id = pending.request.interactionId;
  inFlight.value.add(id);
  error.value = '';
  try {
    const parameters = { interactionId: pending.request.interactionId, ...(value === null ? { cancel: true } : { value }) };
    if (pending.taskId && value === null) await props.execute('neo.task.cancel', { taskId: pending.taskId });
    else if (pending.taskId) await props.execute('neo.task.respond', { taskId: pending.taskId, ...parameters });
    else {
      await launcher.respond(parameters);
      if (props.legacy?.interactionId === id) emit('legacy-finished');
    }
    submitted.add(pending.request.interactionId);
    tasks.value = tasks.value.filter(task => task.interaction?.interactionId !== pending.request.interactionId);
  } catch (exception) {
    if (current.value?.request.interactionId === id) error.value = formatError(exception);
  } finally { inFlight.value.delete(id); }
}
async function chooseDirectory() {
  const path = await pickPclDirectory({ title: t('neo.auto2.ka9d30729d6') });
  if (path) await submit(path);
}
async function chooseFile(name: string) {
  const path = await pickPclFile({ title: t('neo.extra.chooseDownload', { name }) });
  if (path) await submit(path);
}
function safeUrl(value: string): boolean {
  try { return ['https:', 'http:'].includes(new URL(value).protocol); } catch { return false; }
}
function downloadErrorSummary(value: string): string {
  const http = value.match(/(?:HTTP[^\r\n]{0,40}?|status code[^\r\n]{0,40}?)([45]\d{2})/i);
  if (http) return `HTTP ${http[1]}`;
  return value.split(/\r?\n/).find(line => line.trim())?.slice(0, 180) || t('importErrors.unknown');
}
async function openDownload(url: string) {
  if (!safeUrl(url)) return;
  try { await openUrl(url); }
  catch (exception) { error.value = formatError(exception); }
}
</script>

<style scoped>
.task-interaction { width: 780px; max-width: 94vw; background: var(--neo-panel, #202733); color: var(--neo-text, #eef4ff); }
.task-interaction--pcl { color: var(--pcl-text); }
.task-interaction--pcl:not(.task-interaction--restricted) { width: 520px; }
.task-interaction:not(.task-interaction--pcl) :deep(.pcl-btn) { padding: 7px 12px; border: 1px solid #64748b; border-radius: 6px; background: #283549; color: #eef4ff; cursor: pointer; }
.task-interaction:not(.task-interaction--pcl) :deep(.pcl-btn:disabled) { opacity: .45; cursor: default; }
.task-interaction:not(.task-interaction--pcl) :deep(.pcl-btn--highlight) { background: #246bd4; }
.task-interaction h3 { margin: 0 0 10px; font-size: 19px; }
.task-interaction p { margin: 6px 0; line-height: 1.6; }
.task-interaction__body { max-height: 58vh; overflow: auto; }
.task-interaction__tools { display: flex; align-items: center; flex-wrap: wrap; gap: 8px; }
.task-interaction__folders { font-size: 12px; overflow-wrap: anywhere; opacity: .75; }
.task-interaction__files { padding: 0; margin: 16px 0 0; list-style: none; }
.task-interaction__files li { display: flex; flex-wrap: wrap; align-items: center; gap: 12px; padding: 12px 0; border-top: 1px solid var(--neo-border, #526075); }
.task-interaction__file-info { display: flex; flex: 1; min-width: 200px; flex-direction: column; gap: 4px; overflow-wrap: anywhere; }
.task-interaction__file-info span, .task-interaction__file-info small { font-size: 12px; }
.task-interaction__file-info .verified { color: #4fbd8b; }
.task-interaction__error { color: #ed7373; max-height: 24vh; overflow: auto; overflow-wrap: anywhere; white-space: pre-wrap; }
.task-interaction__diagnostic { min-width: 0; font-size: 12px; }
.task-interaction__diagnostic summary { cursor: pointer; overflow-wrap: anywhere; }
.task-interaction__diagnostic pre { max-height: 160px; overflow: auto; white-space: pre-wrap; overflow-wrap: anywhere; }
.task-interaction__file-info { min-width: 0; flex-basis: 280px; }
.pack-review label { display: flex; align-items: baseline; gap: .5em; margin-top: .8em; font-weight: 600; }
.pack-review input { flex: none; }
.pack-review small { display: block; min-height: 1.5em; }
</style>
