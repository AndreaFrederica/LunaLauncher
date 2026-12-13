import { computed, ref, watch } from 'vue';

const loaderUids: Record<string, string> = {
  fabric: 'net.fabricmc.fabric-loader',
  forge: 'net.minecraftforge',
  cleanroom: 'com.cleanroommc.cleanroom',
  outlands: 'top.outlands.outlands',
  neoforge: 'net.neoforged',
  quilt: 'org.quiltmc.quilt-loader',
};
export const loaderOptions = ['', ...Object.keys(loaderUids)];

export function loaderLabel(loader: string) {
  if (loader === 'cleanroom') return 'Cleanroom (Minecraft 1.12.2)';
  if (loader === 'outlands') return 'Outlands (Minecraft 1.12.2)';
  return loader;
}

type CreationForm = { version: string; loader: string; loaderVersion: string };
type Execute = (op: string, params: Record<string, unknown>) => Promise<any>;

export function useCreationVersions(form: CreationForm, execute: Execute) {
  const versions = ref<string[]>([]);
  const loaderVersions = ref<string[]>([]);
  const loadingVersions = ref(false);
  const error = ref('');
  const incompatible = computed(() => Boolean(form.version && form.version !== '1.12.2' &&
    (form.loader === 'cleanroom' || form.loader === 'outlands')));
  const ready = computed(() => Boolean(form.version && !incompatible.value && (!form.loader || form.loaderVersion)));
  let selection = 0;
  watch([() => form.version, () => form.loader], () => {
    ++selection;
    loaderVersions.value = [];
    form.loaderVersion = '';
    error.value = '';
  }, { flush: 'sync' });

  async function loadVersions(loader: boolean) {
    if (loadingVersions.value || (loader && (!form.version || !loaderUids[form.loader] || incompatible.value))) return;
    const requested = selection;
    loadingVersions.value = true;
    error.value = '';
    try {
      const result = await execute('component.versions', loader
        ? { uid: loaderUids[form.loader], minecraftVersion: form.version }
        : { uid: 'net.minecraft' });
      const list: string[] = Array.isArray(result?.versions)
        ? result.versions.map((item: any) => typeof item === 'string' ? item : item?.version).filter(Boolean) : [];
      if (!loader) versions.value = list;
      else if (requested === selection) {
        loaderVersions.value = list;
        if (!list.includes(form.loaderVersion)) form.loaderVersion = '';
      }
    } catch (cause) {
      if (!loader || requested === selection) error.value = cause instanceof Error ? cause.message : String(cause);
    } finally {
      loadingVersions.value = false;
    }
  }
  return { versions, loaderVersions, loadingVersions, incompatible, ready, error, loadVersions };
}
