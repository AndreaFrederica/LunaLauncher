<template>
  <q-dialog :model-value="modelValue" persistent @update:model-value="emit('update:modelValue', $event)">
    <q-card class="pcl-dialog pcl-install-progress">
      <q-card-section class="pcl-install-progress__head">
        <span class="pcl-install-progress__icon"><PclIcon name="download" :size="22" /></span>
        <div>
          <div class="pcl-kicker">{{ t('pcl.installDialog.kicker') }}</div>
          <h3>{{ title || t('pcl.installDialog.installingPack') }}</h3>
          <p>{{ task?.name || task?.type || t('pcl.installDialog.preparingTask') }}</p>
        </div>
        <div class="pcl-install-progress__head-right">
          <span class="pcl-install-progress__percent">{{ percent === null ? '—' : `${percent}%` }}</span>
          <PclButton
            v-if="!finished"
            size="sm"
            variant="ghost"
            icon="minus"
            class="pcl-install-progress__hide"
            title="隐藏前台窗口并在后台继续执行"
            @click="emit('background')"
            aria-label="隐藏安装进度，继续后台运行"
          />
          <PclButton
            v-else
            size="sm"
            variant="ghost"
            icon="x"
            class="pcl-install-progress__hide"
            :title="t('window.close')"
            @click="emit('close')"
          />
        </div>
      </q-card-section>

      <q-card-section class="pcl-install-progress__body">
        <div class="pcl-progress-track pcl-install-progress__track" :class="{ 'is-indeterminate': percent === null }">
          <span :style="percent === null ? undefined : { width: `${percent}%` }" />
        </div>
        <div v-if="taskTransferSummary(task)" class="text-caption">{{ taskTransferSummary(task) }}</div>
        <div class="pcl-install-progress__status">
          <PclLoading v-if="!finished" inline />
          <span>{{ statusText }}</span>
        </div>
        <div v-if="failed" class="pcl-install-progress__error">
          <strong>{{ t('tasks.states.failed') }}</strong>
          <span>{{ failureMessage }}</span>
        </div>
        <div v-if="localStep" class="pcl-install-progress__current">
          <div class="pcl-install-progress__current-head">
            <span :title="localStep.fileActivity.path">{{ localStep.fileActivity.path || statusText }}</span>
            <small v-if="localPercent !== null">{{ localPercent }}%</small>
          </div>
          <div class="pcl-progress-track pcl-install-progress__current-track" :class="{ 'is-indeterminate': localPercent === null }">
            <span :style="localPercent === null ? undefined : { width: `${localPercent}%` }" />
          </div>
          <div class="pcl-install-progress__current-meta">
            <span v-if="localFileCount">{{ localFileCount }}</span>
            <span v-if="localStep.fileActivity.unit === 'bytes'">{{ formatTaskSize(localStep.current) }} / {{ formatTaskSize(localStep.total) }}</span>
          </div>
        </div>
        <div v-else-if="activeFiles.length" class="pcl-install-progress__files">
          <div class="pcl-install-progress__count">
            {{ t('tasks.runningCount', { count: activeCount }) }}<template v-if="activeCount > activeFiles.length">{{ t('tasks.showingFirst', { count: activeFiles.length }) }}</template>
          </div>
          <div v-for="file in activeFiles" :key="file.id || file.label" class="pcl-install-progress__current">
            <div class="pcl-install-progress__current-head">
              <span :title="downloadLabel(file)">{{ downloadLabel(file) }}</span>
              <small>{{ rateText(file) }}</small>
            </div>
            <div class="pcl-progress-track pcl-install-progress__current-track" :class="{ 'is-indeterminate': childPercent(file) === null }">
              <DownloadSegments v-if="file.transfer?.segments?.length > 1 && file.total > 0" :segments="file.transfer.segments" :total="file.total" /><span v-else :style="childPercent(file) === null ? undefined : { width: `${childPercent(file)}%` }" />
            </div>
            <div class="pcl-install-progress__current-meta">
              <span>{{ fileBytesText(file) }}</span>
              <span>{{ fileStatus(file) }}</span>
            </div>
            <div v-if="file.source?.kind === 'metadata'" class="pcl-install-progress__request">
              <span :title="file.source.url">{{ file.source.url }}</span>
              <span v-if="file.source.requestUrl && file.source.requestUrl !== file.source.url" :title="file.source.requestUrl">{{ t('pcl.installDialog.cacheRequest') }} {{ file.source.requestUrl }}</span>
              <span v-if="taskState(file) === 'running' && !Number(file.current)">{{ t('pcl.installDialog.waitingResponse', { seconds: requestWaitSeconds(file) }) }}</span>
            </div>
          </div>
        </div>
        <div v-else-if="!finished" class="pcl-install-progress__current">
          <div class="pcl-install-progress__current-head"><span>{{ statusText }}</span></div>
          <div class="pcl-progress-track pcl-install-progress__current-track is-indeterminate"><span /></div>
        </div>
        <div class="pcl-install-progress__stages">
          <div v-for="stage in stages" :key="stage.label" class="pcl-install-progress__stage" :class="stage.state">
            <span class="pcl-install-progress__stage-dot" />
            <span>{{ stage.label }}</span>
          </div>
        </div>
        <div v-if="!localStep && (downloads.total || stats.byteSummary)" class="pcl-install-progress__summary">
          <span>{{ downloads.total ? fileSummary : metadataRows.length ? t('pcl.installDialog.metadataSummary', { completed: metadataRows.filter(row => taskState(row) === 'succeeded').length, total: metadataRows.length }) : stats.summary }}</span>
          <span v-if="stats.byteSummary"> · {{ stats.byteSummary }}</span>
          <span v-if="pendingCount"> · {{ t('pcl.installDialog.waitingCount', { count: pendingCount }) }}</span>
        </div>
        <div class="pcl-install-progress__meta">
          <span v-if="rateText(task)">{{ rateText(task) }}</span>
          <span v-if="detailText">{{ detailText }}</span>
        </div>
        <details v-if="localStep?.fileActivity.recentFiles?.length" class="pcl-install-progress__file-details">
          <summary>{{ t('importProgress.recentFiles', { count: localStep.fileActivity.recentFiles.length }) }}</summary>
          <ol class="pcl-install-progress__children pcl-install-progress__local-list">
            <li v-for="(path, index) in [...localStep.fileActivity.recentFiles].reverse()" :key="index" :title="path">{{ path }}</li>
          </ol>
        </details>
        <details v-else-if="!localStep && fileRows.length" class="pcl-install-progress__file-details">
          <summary>{{ t('pcl.installDialog.fileList', { count: downloads.total || fileRows.length }) }}</summary>
          <div class="pcl-install-progress__children">
            <div v-for="file in fileRows" :key="file.id" class="pcl-install-progress__file-row">
              <span :title="downloadLabel(file)">{{ downloadLabel(file) }}</span>
              <small>{{ fileStatus(file) }}<template v-if="fileBytesText(file)"> · {{ fileBytesText(file) }}</template><template v-if="rateText(file)"> · {{ rateText(file) }}</template></small>
            </div>
          </div>
          <p v-if="task?.childrenTruncated" class="pcl-install-progress__list-note">{{ t('pcl.installDialog.fileListLimit') }}</p>
        </details>
      </q-card-section>

      <details class="q-mx-md">
        <summary>{{ t('pcl.auto2.kb923b26d33') }}</summary>
        <pre style="max-height: 25vh; overflow: auto; white-space: pre-wrap; overflow-wrap: anywhere; user-select: text">{{ history.join('\n') }}</pre>
      </details>
      <q-card-actions align="right" class="pcl-install-progress__actions">
        <PclButton v-if="!finished" variant="ghost" :disabled="cancelling" @click="emit('cancel')">
          {{ cancelling ? t('pcl.installDialog.cancelling') : t('pcl.installDialog.cancel') }}
        </PclButton>
        <PclButton v-else variant="ghost" icon="x" @click="emit('close')">{{ t('window.close') }}</PclButton>
      </q-card-actions>
    </q-card>
  </q-dialog>
</template>

<script setup lang="ts">
import DownloadSegments from '../../../../components/DownloadSegments.vue';
import { computed, onUnmounted, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import PclButton from '../../components/PclButton.vue';
import PclIcon from '../../components/PclIcon.vue';
import PclLoading from '../../components/PclLoading.vue';
import {
  flattenTaskItems,
  isTaskItemFinished,
  formatTaskRate,
  taskItemProgressText,
  taskItemPercent,
  isTaskItemActive,
  taskItemLabel, downloadLabel, taskTransferSummary,
  taskProgressStats,
  taskState,
  taskDownloadStats,
  taskItemIsBytes,
  formatTaskSize,
} from '../../composables/useTaskProgress';
import { formatError } from '../../../../common/formatError';

const props = withDefaults(defineProps<{
  modelValue: boolean;
  title?: string;
  task?: any;
  cancelling?: boolean;
}>(), {
  title: '',
  task: null,
  cancelling: false,
});

const emit = defineEmits<{
  'update:modelValue': [value: boolean];
  background: [];
  cancel: [];
  close: [];
}>();
const { t } = useI18n();

const finished = computed(() => isTaskItemFinished(props.task));
const children = computed<any[]>(() => flattenTaskItems(props.task));
const localStep = computed(() => children.value.find(child => child.fileActivity?.kind && taskState(child) === 'running'));
const localPercent = computed(() => {
  const row = localStep.value;
  return row?.total > 0 ? Math.min(100, Math.floor(100 * row.current / row.total)) : null;
});
const localFileCount = computed(() => {
  const activity = localStep.value?.fileActivity;
  if (!activity || activity.completedFiles < 0 || activity.completedFiles == null) return '';
  return activity.totalFiles >= 0
    ? t('importProgress.fileCount', { done: activity.completedFiles, total: activity.totalFiles })
    : t('importProgress.scannedCount', { count: activity.completedFiles });
});
const failed = computed(() => {
  const state = taskState(props.task);
  return props.task?.successful === false || Boolean(props.task?.failReason || props.task?.error) || ['failed', 'error'].includes(state) || children.value.some(child => ['failed', 'error'].includes(taskState(child)));
});
const failureMessage = computed(() => {
  if (!failed.value) return '';
  const failedItem = [props.task, ...children.value].find(item => item?.successful === false || item?.failReason || item?.error || ['failed', 'error'].includes(taskState(item))) || props.task;
  return formatError(failedItem?.error || failedItem?.failReason || failedItem?.message || failedItem?.details || t('app.operationFailed'));
});
const history = ref<string[]>([]);
const lastStatus = new Map<string, string>();
watch(() => props.task?.taskId, () => { history.value = []; lastStatus.clear(); });
watch(() => [props.task, ...children.value].filter(Boolean).map(item => {
  const label = taskItemLabel(item);
  const reason = item.error || item.failReason || item.message || item.details;
  const text = [label, taskState(item), item.status, reason && formatError(reason)].filter(Boolean).join(' · ');
  return [String(item.id || label), text];
}), rows => {
  const time = new Date().toLocaleTimeString();
  for (const [id, text] of rows) {
    if (!text || lastStatus.get(id) === text) continue;
    lastStatus.set(id, text);
    history.value.push(time + '  ' + text);
  }
  history.value = history.value.slice(-300);
}, { immediate: true });
const stats = computed(() => taskProgressStats(props.task, children.value));
const downloads = computed(() => taskDownloadStats(props.task, children.value));
const fileRows = computed(() => children.value.filter(taskItemIsBytes));
const metadataRows = computed(() => fileRows.value.filter(row => row.source?.kind === 'metadata'));
const activeMetadata = computed(() => metadataRows.value.filter(row => taskState(row) === 'running'));
const fileSummary = computed(() => t('pcl.installDialog.fileSummary', { completed: downloads.value.completed, total: downloads.value.total }));
const statusText = computed(() => {
  if (finished.value) return t(taskState(props.task) === 'succeeded' ? 'pcl.installDialog.done' : taskState(props.task) === 'cancelled' ? 'tasks.states.cancelled' : 'tasks.states.failed');
  if (props.task?.interaction?.interactionId || /waiting for input/i.test(String(props.task?.status || '')))
    return t('pcl.installDialog.awaitingConfirmation');
  if (localStep.value) return localStep.value.status || props.task?.status || t('pcl.installDialog.preparing');
  if (activeMetadata.value.length) return t('pcl.installDialog.loadingGameMetadata');
  if (downloads.value.total && !finished.value && (downloads.value.active || downloads.value.waiting))
    return t(['instance.import', 'modpack.install'].includes(props.task?.operation) ? 'pcl.installDialog.downloadingMods' : 'pcl.installDialog.downloadingFiles',
      { completed: downloads.value.completed, total: downloads.value.total });
  const status = String(props.task?.status || '');
  if (/resolving mod ids/i.test(status)) return t('pcl.installDialog.resolvingMods');
  if (children.value.some(child => taskState(child) === 'running' && /loading components|downloading metadata/i.test(`${child.status} ${child.details}`)))
    return t('pcl.installDialog.loadingGameMetadata');
  if (/executing task|please wait|task finished/i.test(status) && /downloading game files/i.test(String(props.task?.details || '')))
    return t('pcl.installDialog.installingGameFiles');
  return status || t('pcl.installDialog.preparing');
});
const detailText = computed(() => {
  if (activeMetadata.value.length || localStep.value) return '';
  const text = String(props.task?.details || '');
  return /^\d+ out of \d+ complete$/i.test(text) ? '' : text;
});
const stagePercent = computed<number | null>(() => {
  if (localStep.value) return localPercent.value;
  if (activeMetadata.value.length) {
    if (activeMetadata.value.some(row => !(Number(row.total) > 0))) return null;
    const total = activeMetadata.value.reduce((sum, row) => sum + Number(row.total), 0);
    return Math.round(activeMetadata.value.reduce((sum, row) => sum + Number(row.current || 0), 0) / total * 100);
  }
  if (downloads.value.total && !finished.value) return downloads.value.percent;
  return stats.value.percent === null ? null : Math.round(stats.value.percent);
});
const percent = ref<number | null>(null);
const now = ref(Date.now());
const waitTimer = setInterval(() => { now.value = Date.now(); }, 1000);
onUnmounted(() => clearInterval(waitTimer));
const activeFiles = computed(() => fileRows.value.filter(isTaskItemActive));
const activeCount = computed(() => downloads.value.active + activeMetadata.value.length);
const pendingCount = computed(() => downloads.value.waiting + metadataRows.value.filter(row => taskState(row) === 'waiting').length);
const stages = computed(() => {
  const labels = props.task?.operation === 'modpack.install'
    ? [t('pcl.installDialog.prepare'), t('pcl.installDialog.downloadPack'), t('pcl.installDialog.unpack'), t('pcl.installDialog.downloadMods'), t('pcl.installDialog.done')]
    : [t('pcl.installDialog.prepare'), t('pcl.installDialog.download'), t('pcl.installDialog.install'), t('pcl.installDialog.done')];
  const status = String(props.task?.status || '').toLowerCase();
  const finishedTask = taskState(props.task) === 'succeeded';
  let active = 0;
  if (finishedTask) active = labels.length - 1;
  else if (localStep.value) active = 2;
  else if (downloads.value.active || downloads.value.waiting) active = props.task?.operation === 'modpack.install' ? 3 : 1;
  else if (/unpack|install|解压|整理|扫描|复制|校验|配置|写入|清理/.test(status)) active = Math.min(labels.length - 2, 2);
  else if (children.value.length || status.includes('download')) active = 1;
  return labels.map((label, index) => ({ label, state: index < active ? 'done' : index === active ? 'active' : 'waiting' }));
});
// The final marker denotes success and carries no work of its own.
const overallEstimate = computed(() => {
  if (!props.task) return null;
  if (taskState(props.task) === 'succeeded') return 100;
  if (finished.value) return null;
  const active = stages.value.findIndex(stage => stage.state === 'active');
  const fraction = stagePercent.value;
  if (active === 0 && fraction === null) return null;
  return Math.min(99, Math.floor((100 * active + (fraction ?? 0)) / (stages.value.length - 1)));
});

watch([() => props.task?.taskId ?? props.task?.id, () => props.modelValue, overallEstimate],
  ([id, open, estimate], [previousId, previouslyOpen]) => {
    if (!props.task || !open || !previouslyOpen || id !== previousId) {
      percent.value = open ? estimate : null;
    } else if (estimate !== null) {
      percent.value = Math.max(percent.value ?? 0, estimate);
    }
  }, { immediate: true });
const childPercent = taskItemPercent;
function fileBytesText(file: any) {
  if (!taskItemIsBytes(file)) return taskItemProgressText(file);
  if (taskState(file) === 'waiting') return '';
  const current = formatTaskSize(file.current);
  return Number(file.total) > 0 ? `${current} / ${formatTaskSize(file.total)}` : `${current} / ${t('pcl.tasks.unknownSize')}`;
}
function fileStatus(file: any) {
  const state = taskState(file);
  if (state !== 'running') return t(state === 'succeeded' ? 'tasks.states.succeeded' : state === 'failed' ? 'tasks.states.failed' : 'pcl.installDialog.queued');
  if (file.source?.kind === 'metadata' && !Number(file.current)) return t('pcl.installDialog.awaitingResponse');
  if (file.status === 'Connecting') return t('pcl.installDialog.connecting');
  if (file.status === 'Verifying file') return t('pcl.installDialog.verifying');
  return t('pcl.installDialog.downloading');
}
function requestWaitSeconds(file: any) {
  return Math.max(0, Math.floor((now.value - Number(file.source?.requestStartedAt || now.value)) / 1000));
}

function rateText(value: any) {
  if (!value) return '';
  if (Number(value.transferRate) > 0) return formatTaskRate(value.transferRate);
  const match = String(value.details || '').match(/([\d.]+\s*(?:B|KiB|MiB|GiB|KB|MB|GB)\s*\/s)/i);
  return match ? match[1] : '';
}

</script>

<style scoped>
.pcl-install-progress {
  width: 520px;
  max-width: 94vw;
}

.pcl-install-progress__head {
  display: flex;
  align-items: flex-start;
  gap: 10px;
  padding-bottom: 10px;
}

.pcl-install-progress__icon {
  display: flex;
  align-items: center;
  justify-content: center;
  flex: 0 0 34px;
  width: 34px;
  height: 34px;
  border-radius: 5px;
  background: var(--pcl-c6);
  color: var(--pcl-c2);
}

.pcl-install-progress__head > div:not(.pcl-install-progress__head-right) {
  min-width: 0;
  flex: 1;
}

.pcl-install-progress__head-right {
  display: flex;
  align-items: center;
  gap: 8px;
  flex: 0 0 auto;
}

.pcl-install-progress__hide {
  white-space: nowrap;
}

.pcl-install-progress__head h3 {
  margin: 3px 0;
  color: var(--pcl-text);
  font-size: calc(16px * var(--pcl-font-scale, 1));
  font-weight: 500;
}

.pcl-install-progress__head p {
  margin: 0;
  overflow: hidden;
  color: var(--pcl-muted);
  font-size: calc(10px * var(--pcl-font-scale, 1));
  text-overflow: ellipsis;
  white-space: nowrap;
}

.pcl-install-progress__percent {
  color: var(--pcl-c2);
  font-size: calc(20px * var(--pcl-font-scale, 1));
  font-weight: 600;
}

.pcl-install-progress__body {
  padding-top: 0;
}

.pcl-install-progress__track {
  margin: 4px 0 10px;
}

.pcl-install-progress__files {
  display: flex;
  flex-direction: column;
  gap: 7px;
  margin-top: 10px;
}

.pcl-install-progress__count {
  color: var(--pcl-c3);
  font-size: calc(11px * var(--pcl-font-scale, 1));
}

.pcl-install-progress__files > .pcl-install-progress__current {
  padding: 5px 8px;
  gap: 2px;
  min-width: 0;
}

.pcl-install-progress__current {
  display: flex;
  flex-direction: column;
  gap: 4px;
  padding: 8px 9px;
  border: 1px solid var(--pcl-border);
  border-radius: 4px;
  background: var(--pcl-c8);
}

.pcl-install-progress__current-head,
.pcl-install-progress__current-meta {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  min-width: 0;
}

.pcl-install-progress__current-head span {
  overflow: hidden;
  color: var(--pcl-text);
  font-size: calc(10px * var(--pcl-font-scale, 1));
  text-overflow: ellipsis;
  white-space: nowrap;
}

.pcl-install-progress__current-head small {
  flex: 0 0 auto;
  color: var(--pcl-c3);
  font-size: calc(9px * var(--pcl-font-scale, 1));
}

.pcl-install-progress__current-track {
  height: 5px !important;
  margin: 0 !important;
}

.pcl-install-progress__current-meta {
  color: var(--pcl-muted);
  font-size: calc(9px * var(--pcl-font-scale, 1));
}

.pcl-install-progress__current-meta span:last-child {
  overflow: hidden;
  margin-left: auto;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.pcl-install-progress__stages {
  display: flex;
  align-items: center;
  gap: 5px;
  margin-top: 12px;
  overflow: hidden;
}

.pcl-install-progress__stage {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  min-width: 0;
  color: var(--pcl-muted);
  font-size: calc(9px * var(--pcl-font-scale, 1));
  white-space: nowrap;
}

.pcl-install-progress__stage:not(:last-child)::after {
  content: '';
  width: 10px;
  height: 1px;
  margin-left: 2px;
  background: var(--pcl-border);
}

.pcl-install-progress__stage-dot {
  width: 5px;
  height: 5px;
  border-radius: 50%;
  background: var(--pcl-c6);
}

.pcl-install-progress__stage.done { color: #34d399; }
.pcl-install-progress__stage.done .pcl-install-progress__stage-dot { background: #34d399; }
.pcl-install-progress__stage.active { color: var(--pcl-c3); }
.pcl-install-progress__stage.active .pcl-install-progress__stage-dot { background: var(--pcl-c3); box-shadow: 0 0 6px var(--pcl-c3); }

.pcl-install-progress__summary {
  display: flex;
  flex-wrap: wrap;
  gap: 5px;
  margin-top: 8px;
  color: var(--pcl-muted);
  font-size: calc(9px * var(--pcl-font-scale, 1));
}

.pcl-progress-track.is-indeterminate > span {
  width: 40% !important;
  animation: pcl-progress-indeterminate 1.1s ease-in-out infinite;
}

@keyframes pcl-progress-indeterminate {
  0% { margin-left: -40%; }
  100% { margin-left: 100%; }
}

.pcl-install-progress__children {
  display: flex;
  flex-direction: column;
  gap: 8px;
  max-height: 220px;
  margin-top: 10px;
  overflow-y: auto;
  padding: 8px;
  border: 1px solid var(--pcl-border);
  border-radius: 4px;
  background: var(--pcl-c8);
}

.pcl-install-progress__body { max-height: 65vh; overflow-y: auto; }
.pcl-install-progress__file-details { margin-top: 12px; font-size: calc(11px * var(--pcl-font-scale, 1)); }
.pcl-install-progress__file-details summary { cursor: pointer; color: var(--pcl-c3); }
.pcl-install-progress__file-row { display: flex; flex-direction: column; gap: 3px; min-width: 0; }
.pcl-install-progress__file-row > span { overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.pcl-install-progress__local-list {
  margin: 8px 0 0;
  padding-left: 24px;
  overflow-wrap: anywhere;
  color: var(--pcl-text);
  user-select: text;
}
.pcl-install-progress__file-row small, .pcl-install-progress__list-note { color: var(--pcl-muted); }

.pcl-install-progress__children-head,
.pcl-install-progress__child-head,
.pcl-install-progress__child-meta {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  min-width: 0;
}

.pcl-install-progress__children-head {
  color: var(--pcl-muted);
  font-size: calc(10px * var(--pcl-font-scale, 1));
  font-weight: 600;
}

.pcl-install-progress__children-head small {
  color: var(--pcl-c5);
  font-size: calc(9px * var(--pcl-font-scale, 1));
}

.pcl-install-progress__child {
  display: flex;
  flex-direction: column;
  gap: 4px;
  min-width: 0;
}

.pcl-install-progress__child-head span {
  overflow: hidden;
  color: var(--pcl-text);
  font-size: calc(10px * var(--pcl-font-scale, 1));
  text-overflow: ellipsis;
  white-space: nowrap;
}

.pcl-install-progress__child-head small,
.pcl-install-progress__child-meta {
  color: var(--pcl-c5);
  font-size: calc(9px * var(--pcl-font-scale, 1));
}

.pcl-install-progress__child-meta span:last-child {
  overflow: hidden;
  margin-left: auto;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.pcl-install-progress__child-track {
  height: 4px !important;
  margin: 0 !important;
}

.pcl-install-progress__status {
  display: flex;
  align-items: center;
  gap: 7px;
  min-height: 24px;
  color: var(--pcl-muted);
  font-size: calc(11px * var(--pcl-font-scale, 1));
}

.pcl-install-progress__error {
  display: flex;
  flex-direction: column;
  gap: 4px;
  margin-top: 8px;
  padding: 9px 10px;
  border: 1px solid color-mix(in srgb, var(--pcl-danger, #c94a4a) 45%, var(--pcl-border));
  border-radius: 4px;
  background: color-mix(in srgb, var(--pcl-danger, #c94a4a) 10%, var(--pcl-c8));
  color: var(--pcl-danger, #c94a4a);
  font-size: calc(10px * var(--pcl-font-scale, 1));
  line-height: 1.5;
  overflow-wrap: anywhere;
  white-space: pre-wrap;
}

.pcl-install-progress__error span {
  color: var(--pcl-text);
  max-height: 24vh;
  overflow: auto;
}
.pcl-install-progress__request { display: flex; flex-direction: column; gap: 3px; margin-top: 6px; font-size: 11px; opacity: .8; }
.pcl-install-progress__request span { overflow-wrap: anywhere; }

.pcl-install-progress__steps {
  display: flex;
  flex-direction: column;
  gap: 4px;
  margin-top: 9px;
  padding: 8px;
  border: 1px solid var(--pcl-border);
  border-radius: 4px;
  background: var(--pcl-c8);
}

.pcl-install-progress__step {
  display: flex;
  align-items: center;
  gap: 7px;
  min-width: 0;
  color: var(--pcl-muted);
  font-size: calc(10px * var(--pcl-font-scale, 1));
}

.pcl-install-progress__step > span:nth-child(2) {
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.pcl-install-progress__step small {
  margin-left: auto;
  color: var(--pcl-c5);
  font-size: calc(9px * var(--pcl-font-scale, 1));
}

.pcl-install-progress__dot {
  flex: 0 0 6px;
  width: 6px;
  height: 6px;
  border-radius: 50%;
  background: var(--pcl-c5);
}

.pcl-install-progress__dot.done {
  background: var(--pcl-c2);
}

.pcl-install-progress__dot.active {
  background: var(--pcl-c3);
  box-shadow: 0 0 0 3px color-mix(in srgb, var(--pcl-c3) 20%, transparent);
}

.pcl-install-progress__meta {
  display: flex;
  justify-content: space-between;
  gap: 10px;
  min-height: 16px;
  margin-top: 7px;
  color: var(--pcl-c5);
  font-size: calc(9px * var(--pcl-font-scale, 1));
}

.pcl-install-progress__actions {
  padding-top: 0;
}
</style>
