<template>
  <div class="xmcl-instance-resources">
    <div class="resource-switcher">
      <q-tabs v-model="resourceKind" align="left" outside-arrows>
        <q-tab v-for="item in resourceKinds" :key="item.value" :name="item.value" :label="item.label" />
      </q-tabs>
    </div>
    <XmclResourceWorkspace :instance="props.instance.id" :kind="resourceKind" :minecraft-version="props.details?.minecraftVersion" :busy="busy" :execute="execute" />
    <InstanceExtras :instance="props.instance.id" :busy="busy" :execute="execute" @changed="emit('refresh')" />
  </div>
</template>
<script setup lang="ts">
import { inject } from 'vue'; import { XmclInstanceContextKey } from './XmclInstanceContext';
import XmclResourceWorkspace from './XmclResourceWorkspace.vue';
import InstanceExtras from '../../../components/InstanceExtras.vue';
const context = inject(XmclInstanceContextKey); if (!context) throw new Error('XmclInstanceContext is missing');
const { emit, props, busy, execute, resourceKind, resourceKinds } = context;
</script>
<style>
:root[data-neo-theme="light"] .xmcl-instance-resources { color: var(--neo-text); }
:root[data-neo-theme="light"] .xmcl-resource-main small { color: #475569 !important; }
</style>
