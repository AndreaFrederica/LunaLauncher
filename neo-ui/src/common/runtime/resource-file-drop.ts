import { isTauri } from '@tauri-apps/api/core';
import { getCurrentWebview } from '@tauri-apps/api/webview';
import { onMounted, onUnmounted, ref, type Ref } from 'vue';
import { isTaskItemFinished } from '../../themes/pcl/composables/useTaskProgress';

export function useResourceFileDrop(target: Ref<HTMLElement | null>, receive: (paths: string[]) => void) {
  const dragging = ref(false);
  let unlisten: (() => void) | undefined;
  let disposed = false;

  onMounted(async () => {
    if (!isTauri()) return;
    const webview = getCurrentWebview();
    const contains = ({ x, y }: { x: number; y: number }) =>
      target.value?.contains(document.elementFromPoint(x / devicePixelRatio, y / devicePixelRatio)) ?? false;
    try {
      const stop = await webview.onDragDropEvent(({ payload }) => {
        if (disposed) return;
        dragging.value = (payload.type === 'enter' || payload.type === 'over') && contains(payload.position);
        if (payload.type === 'drop' && contains(payload.position)) receive(payload.paths);
      });
      if (disposed) stop();
      else unlisten = stop;
    } catch {
      // The file picker and manual path entry remain available.
    }
  });
  onUnmounted(() => {
    disposed = true;
    unlisten?.();
  });
  return dragging;
}

export async function installResourceFile(
  execute: (operation: string, parameters?: Record<string, unknown>) => Promise<any>,
  parameters: { instance: string; kind: string; source: string },
  progress?: (task: any) => void,
) {
  let task = await execute('neo.task.start', { operation: 'resource.install', priority: 'high', parameters });
  while (task && !isTaskItemFinished(task)) {
    progress?.(task);
    await new Promise(resolve => setTimeout(resolve, 350));
    task = await execute('neo.task.status', { taskId: task.taskId });
  }
  progress?.(task);
  if (task?.state !== 'succeeded') throw new Error(task?.error || parameters.source);
}
