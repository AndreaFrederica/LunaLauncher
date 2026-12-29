<template>
  <button
    v-if="showPill"
    type="button"
    class="pcl-download-pill"
    :class="{ 'is-error': !activeTasks.length && unreadFailedCount > 0 }"
    :title="activeTasks.length ? '点击查看正在进行的下载与安装任务' : '点击查看安装失败详情'"
    @click="openManager"
  >
    <span class="pcl-download-pill__icon">
      <PclIcon :name="activeTasks.length ? 'download' : 'triangle-alert'" :size="16" />
    </span>
    <span class="pcl-download-pill__copy">
      <strong v-if="activeTasks.length">
        下载与安装 ({{ activeTasks.length }})
      </strong>
      <strong v-else>
        {{ unreadFailedCount }} 项安装失败
      </strong>
      <small v-if="activeTasks.length">
        <template v-if="overallPercent !== null">{{ overallPercent }}%</template>
        <template v-else>进行中</template>
        <template v-if="totalSpeed > 0"> · {{ formatTaskRate(totalSpeed) }}</template>
      </small>
      <small v-else>点击查看详情</small>
    </span>
    <span v-if="activeTasks.length && overallPercent !== null" class="pcl-download-pill__bar">
      <span :style="{ width: `${overallPercent}%` }" />
    </span>
  </button>

  <q-dialog :model-value="modelValue" @update:model-value="emit('update:modelValue', $event)">
    <q-card class="pcl-dialog pcl-download-manager">
      <q-card-section class="pcl-download-manager__head">
        <div>
          <div class="pcl-kicker">DOWNLOADS & INSTALLS</div>
          <h3>下载与安装管理</h3>
          <p>
            <template v-if="activeTasks.length">
              {{ activeTasks.length }} 项正在进行
              <template v-if="totalSpeed > 0"> · {{ formatTaskRate(totalSpeed) }}</template>
            </template>
            <template v-else>点击任意任务可查看文件进度与详情</template>
          </p>
        </div>
        <div class="pcl-download-manager__head-actions">
          <PclButton size="sm" variant="ghost" icon="refresh-cw" :disabled="loading" @click="load">刷新</PclButton>
          <PclButton size="sm" variant="ghost" icon="x" :aria-label="$t('window.close')" @click="emit('update:modelValue', false)" />
        </div>
      </q-card-section>

      <div class="pcl-download-manager__filters">
        <button
          v-for="tab in filterTabs"
          :key="tab.id"
          type="button"
          class="pcl-download-manager__tab"
          :class="{ 'is-active': filter === tab.id }"
          @click="filter = tab.id"
        >
          <span>{{ tab.label }}</span>
          <small v-if="tab.count > 0">{{ tab.count }}</small>
        </button>
      </div>

      <q-card-section class="pcl-download-manager__body">
        <div v-if="visibleTasks.length" class="pcl-download-manager__list">
          <div
            v-for="task in visibleTasks"
            :key="task.taskId"
            class="pcl-download-manager__row"
            :class="`is-${taskStateKey(task)}`"
            role="button"
            tabindex="0"
            @click="inspectTask(task)"
            @keydown.enter.self.prevent="inspectTask(task)"
            @keydown.space.self.prevent="inspectTask(task)"
          >
            <div class="pcl-download-manager__row-head">
              <div class="pcl-download-manager__row-title">
                <span class="pcl-download-manager__kind">{{ operationLabel(task.operation) }}</span>
                <strong :title="taskDisplayTitle(task)">{{ taskDisplayTitle(task) }}</strong>
              </div>
              <span class="pcl-download-manager__state" :class="taskStateKey(task)">{{ stateLabel(task) }}</span>
            </div>

            <div
              class="pcl-progress-track"
              :class="{ 'is-indeterminate': !isTaskItemFinished(task) && taskPercent(task) === null }"
            >
              <span :style="{ width: `${barPercent(task)}%` }" />
            </div>

            <div class="pcl-download-manager__row-meta">
              <span class="pcl-download-manager__status" :title="task.error || task.status || task.details">
                {{ task.error || task.status || task.details || '等待中…' }}
              </span>
              <span class="pcl-download-manager__numbers">
                <template v-if="taskPercent(task) !== null">{{ Math.round(taskPercent(task) ?? 0) }}%</template>
                <template v-else-if="!isTaskItemFinished(task)">进行中</template>
                <template v-if="!isTaskItemFinished(task) && Number(task.transferRate) > 0">
                  · {{ formatTaskRate(task.transferRate) }}
                </template>
              </span>
            </div>

            <div class="pcl-download-manager__row-foot">
              <span class="pcl-download-manager__summary">{{ taskSummary(task) }}</span>
              <div class="pcl-download-manager__row-actions">
                <PclButton size="sm" variant="ghost" icon="info" @click.stop="inspectTask(task)">查看详情</PclButton>
                <PclButton
                  v-if="!isTaskItemFinished(task)"
                  size="sm"
                  variant="ghost"
                  icon="x"
                  @click.stop="cancel(task)"
                >
                  {{ task.canSkipGameFiles ? '跳过游戏文件下载' : '取消' }}
                </PclButton>
              </div>
            </div>
          </div>
        </div>

        <div v-else class="pcl-download-manager__empty">
          <PclIcon name="download" :size="32" />
          <strong>{{ loading ? '正在加载任务…' : '暂无下载或安装任务' }}</strong>
          <span>安装游戏、整合包或下载模组时，后台进度会显示在这里。</span>
        </div>
      </q-card-section>
    </q-card>
  </q-dialog>
</template>

<script setup lang="ts">
import { computed, onMounted, onUnmounted, ref, watch } from 'vue';
import PclButton from './PclButton.vue';
import PclIcon from './PclIcon.vue';
import { subscribeTaskSnapshots } from '../composables/useTaskEvents';
import {
  formatTaskRate,
  isTaskItemFinished,
  taskProgressStats,
} from '../composables/useTaskProgress';

const DOWNLOAD_INSTALL_OPERATIONS = new Set([
  'instance.create',
  'instance.import',
  'instance.managed-pack.update',
  'modpack.install',
  'resource.install',
  'resource.install-version',
  'resource.install-with-dependencies',
  'instance.component.set-version',
  'instance.special-loader.install',
  'vanilla.loader.install',
  'java.install',
]);

function isDownloadInstallOperation(operation: unknown): boolean {
  return DOWNLOAD_INSTALL_OPERATIONS.has(String(operation || '').trim());
}

const props = withDefaults(defineProps<{
  modelValue: boolean;
  execute: (operation: string, parameters?: Record<string, unknown>) => Promise<any>;
  detailOpen?: boolean;
  suspended?: boolean;
}>(), {
  detailOpen: false,
  suspended: false,
});

const emit = defineEmits<{
  'update:modelValue': [value: boolean];
  'select-task': [task: any];
  'task-snapshot': [task: any];
  'active-count': [count: number];
}>();

const tasks = ref<any[]>([]);
const loading = ref(false);
const filter = ref<'all' | 'active' | 'finished'>('all');
const unreadFailedIds = ref<Set<string>>(new Set());
let unsubscribe: (() => void) | undefined;

function applySnapshot(snapshot: any) {
  if (!snapshot?.taskId) return;
  emit('task-snapshot', snapshot);
  if (!isDownloadInstallOperation(snapshot.operation)) return;

  const id = String(snapshot.taskId);
  const previous = tasks.value.find(item => String(item.taskId) === id);
  const wasFinished = previous ? isTaskItemFinished(previous) : false;
  const nowFinished = isTaskItemFinished(snapshot);
  const state = taskStateKey(snapshot);
  if (!wasFinished && nowFinished && state === 'failed' && !props.modelValue && !props.detailOpen) {
    const next = new Set(unreadFailedIds.value);
    next.add(id);
    unreadFailedIds.value = next;
  }

  const index = tasks.value.findIndex(item => String(item.taskId) === id);
  if (index >= 0) {
    tasks.value[index] = { ...tasks.value[index], ...snapshot };
  } else {
    tasks.value.unshift(snapshot);
  }
}

async function load() {
  loading.value = true;
  try {
    const result = await props.execute('neo.task.list');
    const list = Array.isArray(result?.tasks) ? result.tasks : Array.isArray(result) ? result : [];
    tasks.value = list.filter((item: any) => isDownloadInstallOperation(item?.operation));
  } catch {
    // Keep last known snapshots if backend is momentarily busy.
  } finally {
    loading.value = false;
  }
}

const activeTasks = computed(() => tasks.value.filter(task => !isTaskItemFinished(task)));
const finishedTasks = computed(() => tasks.value.filter(task => isTaskItemFinished(task)));
const unreadFailedCount = computed(() => unreadFailedIds.value.size);

const showPill = computed(() => {
  if (props.suspended || props.modelValue || props.detailOpen) return false;
  return activeTasks.value.length > 0 || unreadFailedCount.value > 0;
});

const totalSpeed = computed(() =>
  activeTasks.value.reduce((sum, task) => sum + Math.max(0, Number(task?.transferRate || 0)), 0),
);

const overallPercent = computed<number | null>(() => {
  if (!activeTasks.value.length) return null;
  const values = activeTasks.value
    .map(task => taskPercent(task))
    .filter((value): value is number => value !== null);
  if (!values.length) return null;
  const avg = values.reduce((sum, value) => sum + value, 0) / values.length;
  return Math.max(0, Math.min(100, Math.round(avg)));
});

const filterTabs = computed(() => [
  { id: 'all' as const, label: '全部', count: tasks.value.length },
  { id: 'active' as const, label: '进行中', count: activeTasks.value.length },
  { id: 'finished' as const, label: '已完成 / 失败', count: finishedTasks.value.length },
]);

const visibleTasks = computed(() => {
  if (filter.value === 'active') return activeTasks.value;
  if (filter.value === 'finished') return finishedTasks.value;
  return [...activeTasks.value, ...finishedTasks.value];
});

function taskStateKey(task: any): string {
  const raw = String(task?.state || '').toLowerCase();
  if (raw === 'succeeded' || raw === 'completed' || raw === 'finished') return 'succeeded';
  if (raw === 'failed' || raw === 'error') return 'failed';
  if (raw === 'cancelled' || raw === 'canceled' || raw === 'aborted') return 'cancelled';
  if (raw === 'queued' || raw === 'pending' || raw === 'waiting') return 'queued';
  return 'running';
}

function stateLabel(task: any): string {
  const map: Record<string, string> = {
    running: '进行中',
    queued: '排队中',
    succeeded: '已完成',
    failed: '失败',
    cancelled: '已取消',
  };
  return map[taskStateKey(task)] || '进行中';
}

function operationLabel(operation: string): string {
  const labels: Record<string, string> = {
    'instance.create': '游戏安装',
    'instance.import': '整合包导入',
    'instance.managed-pack.update': '更新整合包',
    'modpack.install': '整合包安装',
    'resource.install': '资源下载',
    'resource.install-version': '资源下载',
    'resource.install-with-dependencies': '模组下载',
    'instance.component.set-version': '组件安装',
    'instance.special-loader.install': '加载器安装',
    'vanilla.loader.install': '加载器安装',
    'java.install': 'Java 下载',
  };
  return labels[String(operation || '')] || '下载安装';
}

function taskDisplayTitle(task: any): string {
  const params = task?.parameters || {};
  return String(
    task?.name ||
    params?.name ||
    params?.fileName ||
    params?.version ||
    params?.instance ||
    operationLabel(task?.operation),
  );
}

function taskPercent(task: any): number | null {
  if (taskStateKey(task) === 'succeeded') return 100;
  return taskProgressStats(task).percent;
}

function barPercent(task: any): number {
  const value = taskPercent(task);
  if (value !== null) return Math.max(0, Math.min(100, value));
  return isTaskItemFinished(task) ? 100 : 35;
}

function taskSummary(task: any): string {
  const stats = taskProgressStats(task);
  const parts: string[] = [];
  if (stats.summary) parts.push(stats.summary);
  if (stats.byteSummary) parts.push(stats.byteSummary);
  return parts.join(' · ') || '点击查看详细进度';
}

function openManager() {
  unreadFailedIds.value = new Set();
  emit('update:modelValue', true);
}

function inspectTask(task: any) {
  if (!task?.taskId) return;
  if (unreadFailedIds.value.has(String(task.taskId))) {
    const next = new Set(unreadFailedIds.value);
    next.delete(String(task.taskId));
    unreadFailedIds.value = next;
  }
  emit('select-task', task);
}

async function cancel(task: any) {
  if (!task?.taskId) return;
  try {
    await props.execute('neo.task.cancel', { taskId: task.taskId, skipGameFiles: !!task.canSkipGameFiles });
  } catch {
    // Task may already be finished.
  }
}

watch(activeTasks, list => {
  emit('active-count', list.length);
}, { immediate: true });

watch(() => props.modelValue, open => {
  if (open) {
    unreadFailedIds.value = new Set();
    void load();
  }
});

onMounted(async () => {
  void load();
  try {
    unsubscribe = await subscribeTaskSnapshots(applySnapshot);
  } catch {
    // Fallback to manual refresh if stream is unavailable.
  }
});

onUnmounted(() => {
  unsubscribe?.();
  unsubscribe = undefined;
});
</script>

<style scoped>
.pcl-download-pill {
  position: fixed;
  right: 18px;
  bottom: 18px;
  z-index: 4200;
  display: flex;
  align-items: center;
  gap: 10px;
  min-width: 210px;
  max-width: 320px;
  padding: 9px 14px;
  border: 1px solid var(--pcl-c5, rgba(255, 255, 255, 0.22));
  border-radius: 10px;
  background: var(--pcl-card, rgba(28, 34, 46, 0.94));
  color: var(--pcl-text, #eef4ff);
  box-shadow: 0 10px 28px rgba(0, 0, 0, 0.28);
  backdrop-filter: blur(12px);
  cursor: pointer;
  overflow: hidden;
  text-align: left;
  transition: transform 0.14s ease, border-color 0.14s ease, box-shadow 0.14s ease;
}

.pcl-download-pill:hover {
  transform: translateY(-2px);
  border-color: var(--pcl-c3, #5b8cff);
  box-shadow: 0 14px 32px rgba(0, 0, 0, 0.34);
}

.pcl-download-pill.is-error {
  border-color: var(--pcl-red, #ce2111);
}

.pcl-download-pill__icon {
  display: flex;
  align-items: center;
  justify-content: center;
  flex: 0 0 30px;
  width: 30px;
  height: 30px;
  border-radius: 6px;
  background: var(--pcl-c6, rgba(91, 140, 255, 0.18));
  color: var(--pcl-c2, #7aa2ff);
}

.pcl-download-pill.is-error .pcl-download-pill__icon {
  background: color-mix(in srgb, var(--pcl-red, #ce2111) 18%, transparent);
  color: var(--pcl-red, #ff6b6b);
}

.pcl-download-pill__copy {
  display: flex;
  flex-direction: column;
  min-width: 0;
  flex: 1;
}

.pcl-download-pill__copy strong {
  font-size: calc(12.5px * var(--pcl-font-scale, 1));
  font-weight: 600;
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}

.pcl-download-pill__copy small {
  color: var(--pcl-muted, #9fb0c8);
  font-size: calc(11px * var(--pcl-font-scale, 1));
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}

.pcl-download-pill__bar {
  position: absolute;
  left: 0;
  right: 0;
  bottom: 0;
  height: 3px;
  background: rgba(128, 128, 128, 0.18);
}

.pcl-download-pill__bar > span {
  display: block;
  height: 100%;
  background: var(--pcl-c3, #5b8cff);
  transition: width 0.25s ease;
}

.pcl-download-manager {
  width: 600px;
  max-width: 94vw;
}

.pcl-download-manager__head {
  display: flex;
  align-items: flex-start;
  justify-content: space-between;
  gap: 12px;
  padding-bottom: 10px;
}

.pcl-download-manager__head h3 {
  margin: 3px 0;
  color: var(--pcl-text);
  font-size: calc(17px * var(--pcl-font-scale, 1));
  font-weight: 600;
}

.pcl-download-manager__head p {
  margin: 0;
  color: var(--pcl-muted);
  font-size: calc(12px * var(--pcl-font-scale, 1));
}

.pcl-download-manager__head-actions {
  display: flex;
  align-items: center;
  gap: 6px;
  flex: 0 0 auto;
}

.pcl-download-manager__filters {
  display: flex;
  gap: 6px;
  padding: 0 16px 10px;
}

.pcl-download-manager__tab {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  padding: 5px 11px;
  border: 1px solid var(--pcl-border, rgba(128, 128, 128, 0.24));
  border-radius: 999px;
  background: transparent;
  color: var(--pcl-muted);
  font-size: calc(12px * var(--pcl-font-scale, 1));
  cursor: pointer;
  transition: background-color 0.12s ease, border-color 0.12s ease, color 0.12s ease;
}

.pcl-download-manager__tab.is-active {
  border-color: var(--pcl-c3);
  background: color-mix(in srgb, var(--pcl-c3) 14%, transparent);
  color: var(--pcl-text);
  font-weight: 600;
}

.pcl-download-manager__tab small {
  padding: 0 5px;
  border-radius: 999px;
  background: rgba(128, 128, 128, 0.18);
  font-size: 11px;
}

.pcl-download-manager__body {
  padding-top: 4px;
  max-height: 62vh;
  overflow-y: auto;
}

.pcl-download-manager__list {
  display: flex;
  flex-direction: column;
  gap: 10px;
}

.pcl-download-manager__row {
  display: flex;
  flex-direction: column;
  gap: 7px;
  padding: 12px 14px;
  border: 1px solid var(--pcl-border, rgba(128, 128, 128, 0.22));
  border-radius: 8px;
  background: color-mix(in srgb, var(--pcl-card, #1d2330) 70%, transparent);
  cursor: pointer;
  transition: border-color 0.14s ease, background-color 0.14s ease;
}

.pcl-download-manager__row:hover {
  border-color: var(--pcl-c3);
  background: color-mix(in srgb, var(--pcl-c3) 7%, var(--pcl-card, #1d2330));
}

.pcl-download-manager__row.is-failed {
  border-color: color-mix(in srgb, var(--pcl-red, #ce2111) 50%, transparent);
}

.pcl-download-manager__row-head,
.pcl-download-manager__row-meta,
.pcl-download-manager__row-foot {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 10px;
}

.pcl-download-manager__row-title {
  display: flex;
  align-items: center;
  gap: 8px;
  min-width: 0;
  flex: 1;
}

.pcl-download-manager__row-title strong {
  color: var(--pcl-text);
  font-size: calc(13.5px * var(--pcl-font-scale, 1));
  font-weight: 600;
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}

.pcl-download-manager__kind {
  flex: 0 0 auto;
  padding: 2px 7px;
  border-radius: 4px;
  background: var(--pcl-c6, rgba(91, 140, 255, 0.16));
  color: var(--pcl-c2, #7aa2ff);
  font-size: 11px;
  font-weight: 600;
}

.pcl-download-manager__state {
  flex: 0 0 auto;
  font-size: 11px;
  font-weight: 600;
  padding: 2px 8px;
  border-radius: 999px;
  background: rgba(128, 128, 128, 0.16);
  color: var(--pcl-muted);
}

.pcl-download-manager__state.running {
  background: color-mix(in srgb, var(--pcl-c3) 18%, transparent);
  color: var(--pcl-c2);
}

.pcl-download-manager__state.succeeded {
  background: rgba(46, 160, 67, 0.18);
  color: #3fb950;
}

.pcl-download-manager__state.failed {
  background: rgba(206, 33, 17, 0.18);
  color: #ff6b6b;
}

.pcl-download-manager__status,
.pcl-download-manager__summary {
  min-width: 0;
  flex: 1;
  color: var(--pcl-muted);
  font-size: calc(11.5px * var(--pcl-font-scale, 1));
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}

.pcl-download-manager__numbers {
  flex: 0 0 auto;
  color: var(--pcl-text);
  font-size: calc(11.5px * var(--pcl-font-scale, 1));
  font-variant-numeric: tabular-nums;
}

.pcl-download-manager__row-actions {
  display: flex;
  align-items: center;
  gap: 4px;
  flex: 0 0 auto;
}

.pcl-download-manager__empty {
  display: flex;
  flex-direction: column;
  align-items: center;
  justify-content: center;
  gap: 8px;
  padding: 36px 16px;
  color: var(--pcl-muted);
  text-align: center;
}

.pcl-download-manager__empty strong {
  color: var(--pcl-text);
  font-size: calc(14px * var(--pcl-font-scale, 1));
}
</style>
