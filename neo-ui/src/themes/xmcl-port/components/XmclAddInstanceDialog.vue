<template>
  <!-- Port of XMCL AppAddInstanceDialog/StepConfig/StepperFooter. -->
  <q-dialog v-model="shown" persistent transition-show="fade" transition-hide="fade">
    <q-card class="xmcl-dialog surface-dialog-shell"><q-card-section class="xmcl-dialog-header"><div class="xmcl-dialog-title"><span class="xmcl-dialog-icon"><q-icon name="add" size="22px"/></span><div><div class="text-subtitle1">{{ t('xmcl.add.title') }}</div><small>{{ t('xmcl.add.subtitle') }}</small></div></div><q-btn flat round icon="close" @click="shown=false"/></q-card-section><q-separator inset />
      <q-tabs v-model="mode" class="q-px-lg q-pt-sm" align="left" outside-arrows mobile-arrows><q-tab name="config" :label="t('xmcl.add.new')" icon="code"/><q-tab name="server" :label="t('xmcl.add.server')" icon="dns"/><q-tab name="import" :label="t('xmcl.add.import')" icon="folder_zip"/><q-tab name="market" :label="t('xmcl.add.market')" icon="store"/></q-tabs>
      <q-card-section class="xmcl-dialog-body">
        <CatalogBrowser v-show="mode === 'market'" packs :busy="busy" :execute="execute" @installed="done" />
        <div v-show="mode !== 'market'"><q-input dark outlined :model-value="form.name" @update:model-value="form.name = String($event ?? '')" :label="t('xmcl.add.name')" autofocus class="q-mb-md"/><q-input dark outlined :model-value="form.group" @update:model-value="form.group = String($event ?? '')" :label="t('xmcl.add.group')" class="q-mb-md"/>
          <XmclAddConfigForm v-show="mode === 'config'" />
          <XmclAddServerForm v-show="mode === 'server'" />
          <XmclAddImportForm v-show="mode === 'import'" />
        </div><q-banner v-if="error" class="bg-red-9 q-mt-md">{{ error }}</q-banner>
      </q-card-section><q-separator inset /><q-card-actions class="xmcl-dialog-actions"><q-space/><q-btn flat rounded :label="t('xmcl.add.cancel')" @click="shown=false"/><q-btn color="primary" rounded :loading="busy" :disable="!canCreate" :label="mode==='server'?t('xmcl.add.createServer'):t('xmcl.add.createInstance')" @click="create"/></q-card-actions>
    </q-card>
  </q-dialog>
</template>
<script setup lang="ts">
import { computed, provide, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import { useCreationVersions } from '../../../components/useCreationVersions';
import CatalogBrowser from '../../../components/CatalogBrowser.vue';
import XmclAddConfigForm from './XmclAddConfigForm.vue';
import XmclAddServerForm from './XmclAddServerForm.vue';
import XmclAddImportForm from './XmclAddImportForm.vue';
import { XmclAddInstanceContextKey } from './XmclAddInstanceContext';
const props=defineProps<{modelValue:boolean;busy:boolean;execute:(op:string,p?:Record<string,unknown>)=>Promise<any>}>();
const { t } = useI18n();
const emit=defineEmits<{ 'update:modelValue':[value:boolean];created:[]}>();
const shown = computed({ get: () => props.modelValue, set: value => emit('update:modelValue', value) });
const mode = ref('config');
const importFile = ref<File | null>(null);
const form = ref({ name: '', group: '', version: '', loader: '', loaderVersion: '', source: '' });
const { versions, loaderVersions, loadingVersions, incompatible, ready, error, loadVersions } =
  useCreationVersions(form.value, props.execute);
const canCreate = computed(() => !props.busy && (mode.value === "import" || Boolean(form.value.name.trim())) &&
  (mode.value === 'config' ? ready.value : mode.value === 'import' ? Boolean(form.value.source) : mode.value === 'server'));
async function readFile(file:File|null){if(file)form.value.source=(file as any).path||file.name;}
async function create() {
  if (!canCreate.value) return;
  const { name, group, version, loader, loaderVersion, source } = form.value;
  error.value = '';
  try {
    if (mode.value === 'config') {
      const prismOnly = Boolean(loader && !['forge', 'neoforge', 'fabric', 'quilt'].includes(loader));
      await props.execute('instance.create', { name, group, type: 'vanilla', version, ...(loader ? { loader, loaderVersion } : {}), ...(prismOnly ? { targetFormat: 'prism' } : {}) });
    } else if (mode.value === 'import') {
      await props.execute('instance.import', { name, group, type: 'import', source });
    } else {
      await props.execute('instance.create', { name, group, type: 'server', version, source });
    }
    done();
  } catch (cause) { error.value = String(cause); }
}
function done(){shown.value=false;emit('created');}
watch(shown, value => { if (value) void loadVersions(false); }, { immediate: true });
provide(XmclAddInstanceContextKey, { t, form, versions, loaderVersions, loadingVersions, incompatible, busy: computed(() => props.busy), loadVersions, importFile, readFile });
</script>
<style scoped>.xmcl-dialog{width:900px;max-width:94vw;background:rgba(34,34,40,.9)!important;color:#fff;border-radius:28px!important;backdrop-filter:blur(48px);border:1px solid rgba(255,255,255,.12)}.xmcl-dialog-header{display:flex;align-items:center;padding:24px 24px 16px}.xmcl-dialog-title{display:flex;align-items:center;gap:12px;flex:1}.xmcl-dialog-title small{color:rgba(255,255,255,.58)}.xmcl-dialog-icon{width:40px;height:40px;display:flex;align-items:center;justify-content:center;border-radius:12px;background:rgba(129,140,248,.14);color:#a5b4fc}.xmcl-dialog-body{min-height:330px;max-height:70vh;overflow:auto;padding:24px}.xmcl-dialog-actions{padding:16px 24px 24px}.xmcl-dialog :deep(.q-field__control){border-radius:12px}.xmcl-dialog :deep(.q-btn){text-transform:none}</style>
