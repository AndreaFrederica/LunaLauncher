<template>
  <div class="row q-gutter-sm">
    <q-select class="col" dark outlined v-model="form.version" :options="versions" :label="t('xmcl.add.mcVersion')" />
    <q-btn flat :label="t('xmcl.add.refreshVersions')" :disable="busy || loadingVersions" @click="loadVersions(false)" />
  </div>
  <q-select dark outlined v-model="form.loader" :options="['', 'fabric', 'forge', 'cleanroom', 'outlands', 'neoforge', 'quilt']" :label="t('xmcl.add.loader')" class="q-mt-md"
            :option-label="loaderLabel" :error="incompatible" :error-message="loaderLabel(form.loader)" />
  <div v-if="form.loader" class="row q-gutter-sm q-mt-md">
    <q-select class="col" dark outlined v-model="form.loaderVersion" :options="loaderVersions" :label="t('app.loaderVersion')" />
    <q-btn flat :label="t('app.loadCompatible')" :disable="busy || loadingVersions || !form.version || incompatible" @click="loadVersions(true)" />
  </div>
</template>

<script setup lang="ts">
import { inject } from 'vue';
import { loaderLabel } from '../../../components/useCreationVersions';
import { XmclAddInstanceContextKey } from './XmclAddInstanceContext';

const context = inject(XmclAddInstanceContextKey);
if (!context) throw new Error('XmclAddInstanceContext is missing');
const { t, form, versions, loaderVersions, loadingVersions, incompatible, busy, loadVersions } = context;
</script>

