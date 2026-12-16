import { inject, ref, watch } from 'vue';

type Instance = { id: string };
type Move = (ids: string[]) => Promise<boolean>;

export function useGroupSelection(items: () => Instance[]) {
  const move = inject<Move>('moveInstanceGroupBatch', async () => false);
  const selecting = ref(false);
  const selectedIds = ref<string[]>([]);
  const saving = ref(false);

  watch(() => items().map(item => item.id), ids => {
    const present = new Set(ids);
    selectedIds.value = selectedIds.value.filter(id => present.has(id));
  });
  function toggleSelected(item: Instance) {
    if (saving.value) return;
    const ids = selectedIds.value;
    selectedIds.value = ids.includes(item.id) ? ids.filter(id => id !== item.id) : [...ids, item.id];
  }
  function selectVisible(visible: Instance[]) {
    if (!saving.value) selectedIds.value = [...new Set([...selectedIds.value, ...visible.map(item => item.id)])];
  }
  function resetSelection() {
    selectedIds.value = [];
    selecting.value = false;
  }
  async function moveSelected() {
    if (saving.value || !selectedIds.value.length) return;
    saving.value = true;
    try {
      if (await move([...selectedIds.value])) resetSelection();
    } finally { saving.value = false; }
  }
  return { selectedIds, selecting, saving, toggleSelected, selectVisible, resetSelection, moveSelected };
}
