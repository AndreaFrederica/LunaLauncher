<!-- SPDX-License-Identifier: MPL-2.0 -->
<template>
  <section class="hmcl3-home">
    <!-- Left Navigation Drawer (HMCL 3 Root layout) -->
    <aside class="hmcl3-drawer" aria-label="主导航">
      <div class="hmcl3-drawer__scroll">
        <div class="hmcl3-drawer__section">{{ t('nav.accounts') }}</div>
        <div
          class="hmcl3-drawer__entity"
          role="button"
          tabindex="0"
          title="左键管理账户，右键或点击右侧箭头快捷切换"
          @click="emit('account-page')"
          @keydown.enter="emit('account-page')"
          @contextmenu.prevent="toggleAccountMenu"
        >
          <span class="hmcl3-drawer__avatar">
            <PclAccountAvatar :src="activeAccountSkin" :name="activeAccountName" />
          </span>
          <div class="hmcl3-drawer__entity-body">
            <strong>{{ activeAccountName }}</strong>
            <small>{{ activeAccountType }}</small>
          </div>
          <button
            v-if="accounts.length > 0"
            type="button"
            class="hmcl3-drawer__entity-more"
            :title="t('nav.accounts')"
            @click.stop="toggleAccountMenu"
          >
            <PclIcon name="chevron-right" :size="15" />
          </button>
        </div>

        <div class="hmcl3-drawer__divider" />
        <div class="hmcl3-drawer__section">{{ t('xmcl.system.instance') }}</div>

        <div
          class="hmcl3-drawer__entity"
          role="button"
          tabindex="0"
          :title="selected ? `${selected.name}（左键管理实例，右键/箭头快捷切换，滚轮上下切换）` : t('xmcl.system.noInstance')"
          @click="openSelectedInstance"
          @keydown.enter="openSelectedInstance"
          @contextmenu.prevent="toggleInstanceMenu"
          @wheel.prevent="onInstanceWheel"
        >
          <span class="hmcl3-drawer__avatar hmcl3-drawer__avatar--instance">
            <img v-if="selected && icons[selected.id]" :src="icons[selected.id]" :alt="selected.name" />
            <PclIcon v-else name="box" :size="18" />
          </span>
          <div class="hmcl3-drawer__entity-body">
            <strong>{{ selected?.name || t('xmcl.system.noInstance') }}</strong>
            <small>{{ selectedSubtitle }}</small>
          </div>
          <button
            v-if="instances.length > 0"
            type="button"
            class="hmcl3-drawer__entity-more"
            :title="t('launch.chooseInstance')"
            @click.stop="toggleInstanceMenu"
          >
            <PclIcon name="chevron-right" :size="15" />
          </button>
        </div>

        <button
          type="button"
          class="hmcl3-drawer__item"
          @click="openInstanceList"
          @contextmenu.prevent="toggleInstanceMenu"
        >
          <PclIcon name="boxes" :size="18" />
          <span>{{ t('app.instances') }}</span>
        </button>

        <button type="button" class="hmcl3-drawer__item" @click="emit('download')">
          <PclIcon name="download" :size="18" />
          <span>{{ t('xmcl.system.download') }}</span>
        </button>

        <div class="hmcl3-drawer__divider" />
        <div class="hmcl3-drawer__section">通用</div>

        <button type="button" class="hmcl3-drawer__item" @click="emit('navigate', 'pcl-settings')">
          <PclIcon name="settings" :size="18" />
          <span>{{ t('xmcl.system.settings') }}</span>
        </button>

        <button type="button" class="hmcl3-drawer__item" @click="emit('navigate', 'hmcl3-multiplayer')">
          <PclIcon name="network" :size="18" />
          <span>多人联机</span>
        </button>

        <button type="button" class="hmcl3-drawer__item" @click="emit('navigate', 'pcl-tools')">
          <PclIcon name="wrench" :size="18" />
          <span>{{ t('xmcl.system.tools') }}</span>
        </button>

        <template v-if="preferences.hmcl3SidebarServers">
          <div class="hmcl3-drawer__section hmcl3-drawer__section--row">
            <span>{{ t('pcl.sidebar.currentServers') }}</span>
            <button type="button" class="hmcl3-drawer__mini-btn" :disabled="sidebarServersLoading" :title="t('server.refresh')" @click="loadSidebarServers">
              <PclIcon name="refresh-cw" :size="12" />
            </button>
          </div>
          <div v-if="sidebarServersLoading && !sidebarServers.length" class="hmcl3-drawer__empty">{{ t('tasks.loading') }}</div>
          <div v-else-if="!sidebarServers.length" class="hmcl3-drawer__empty">{{ t('pcl.sidebar.noServers') }}</div>
          <div v-else class="hmcl3-drawer__servers">
            <button
              v-for="server in sidebarServers"
              :key="server.ip"
              type="button"
              class="hmcl3-drawer__server"
              :title="`${server.name || server.ip} (${server.ip})`"
              @click="emit('connect-server', server.ip)"
            >
              <img v-if="server.icon" :src="server.icon" class="mc-server-icon is-sm" alt="" />
              <PclIcon v-else name="server" :size="15" />
              <span class="hmcl3-drawer__server-copy">
                <span class="mc-server-head">
                  <strong>{{ server.name || server.ip }}</strong>
                  <span v-if="server.status === 'online' && server.latencyMs !== null" class="mc-ping" :class="`is-${pingLatencyClass(server.latencyMs)}`">{{ server.latencyMs }}ms</span>
                  <span v-else-if="server.status === 'offline'" class="mc-ping is-offline">离线</span>
                  <span v-else-if="server.status === 'pinging'" class="mc-ping is-pinging">…</span>
                </span>
                <span v-if="server.motdSegments?.length" class="mc-motd is-compact">
                  <span v-for="(seg, idx) in server.motdSegments" :key="idx" :style="motdSegmentStyle(seg)">{{ seg.text }}</span>
                </span>
                <small v-else>{{ server.ip }}</small>
                <small v-if="server.playersOnline !== null" class="mc-server-players-sub">{{ server.playersOnline }}/{{ server.playersMax ?? '?' }} 在线</small>
              </span>
            </button>
          </div>
        </template>
      </div>
      <div v-if="preferences.showTotalPlaytime" class="hmcl3-drawer__footer hmcl3-drawer__playtime" :title="`全部实例累计游玩时间：${totalPlayTimeText}`">
        <span class="material-icons" aria-hidden="true">schedule</span>
        <span>总计游玩</span>
        <strong>{{ totalPlayTimeText }}</strong>
      </div>
    </aside>

    <!-- Right Main Canvas (HMCL 3 RootPage canvas + optional full Luna home cards) -->
    <div class="hmcl3-stage">
      <div v-if="preferences.hmcl3HomeCardsVisible" class="hmcl3-stage__cards-host">
        <PclLaunchPage
          :instances="instances"
          :icons="icons"
          :selected="selected"
          :icon="icon"
          :busy="busy"
          :notice="notice"
          :error="error"
          :accounts="accounts"
          :account-id="accountId"
          :launch-state="launchState"
          :launch-progress="launchProgress"
          :launch-stage="launchStage"
          :launch-login-method="launchLoginMethod"
          :launch-speed="launchSpeed"
          :launch-details="launchDetails"
          :launch-children="launchChildren"
          :launch-error="launchError"
          :log-lines="logLines"
          :console-monitor-id="consoleMonitorId"
          :console-monitor-options="consoleMonitorOptions"
          :execute="execute"
          @select="emit('select', $event)"
          @quick-launch="(instance, switchSelected) => emit('quick-launch', instance, switchSelected)"
          @connect-server="emit('connect-server', $event)"
          @launch-instance="emit('launch-instance', $event)"
          @edit-instance="emit('edit-instance', $event)"
          @open-instance-folder="emit('open-instance-folder', $event)"
          @instance-action="(instance, action) => emit('instance-action', instance, action)"
          @launch="emit('launch')"
          @cancel="emit('cancel')"
          @download="emit('download')"
          @account-change="emit('account-change', $event)"
          @account-page="emit('account-page')"
          @open-folder="emit('open-folder')"
          @settings="emit('settings')"
          @refresh="emit('refresh')"
          @tasks="emit('tasks')"
          @clear-log="emit('clear-log')"
          @select-console-instance="emit('select-console-instance', $event)"
        />
      </div>

      <!-- Signature HMCL 3 Bottom-Right Split Launch Button -->
      <div class="hmcl3-launch-dock">
        <div v-if="launchMenuOpen" class="hmcl3-popup is-launch" role="menu">
          <div class="hmcl3-popup__head">{{ t('launch.chooseInstance') }}</div>
          <button
            v-for="item in instances"
            :key="item.id"
            type="button"
            class="hmcl3-quick-row"
            :class="{ active: item.id === selected?.id }"
            @click="selectFromLaunchMenu(item)"
          >
            <img v-if="icons[item.id]" :src="icons[item.id]" :alt="item.name" />
            <PclIcon v-else name="box" :size="18" />
            <div>
              <span>{{ item.name }}</span>
              <small>{{ formatInstanceMeta(item) }}</small>
            </div>
            <PclIcon v-if="item.id === selected?.id" name="check" :size="15" />
          </button>
          <button v-if="!instances.length" type="button" class="hmcl3-quick-row" @click="openDownloadFromMenu">
            <PclIcon name="download" :size="18" />
            <div>
              <span>{{ t('xmcl.system.download') }}</span>
              <small>{{ t('pcl.instanceSelect.none') }}</small>
            </div>
          </button>
        </div>

        <div class="hmcl3-launch-split">
          <button
            type="button"
            class="hmcl3-launch-split__main"
            :disabled="launchState === 'loading'"
            @click="onPrimaryLaunchClick"
          >
            <span
              v-if="launchState === 'launching'"
              class="hmcl3-launch-split__progress"
              :style="{ width: `${Math.round(Math.max(0, Math.min(1, launchProgress)) * 100)}%` }"
            />
            <strong>{{ launchTitle }}</strong>
            <small>{{ launchSubtitle }}</small>
          </button>
          <button
            type="button"
            class="hmcl3-launch-split__menu"
            :aria-label="t('launch.chooseInstance')"
            :title="t('launch.chooseInstance')"
            @click.stop="toggleLaunchMenu"
          >
            <PclIcon :name="launchMenuOpen ? 'chevron-down' : 'chevron-up'" :size="18" />
          </button>
        </div>
      </div>
    </div>

    <!-- Quick Account & Instance Switcher Popups -->
    <div v-if="accountMenuOpen || instanceMenuOpen || launchMenuOpen" class="hmcl3-popup__backdrop" @click="closePopups" />
    <div v-if="accountMenuOpen" class="hmcl3-popup is-account" role="menu">
      <div class="hmcl3-popup__head">{{ t('nav.accounts') }}</div>
      <button
        v-for="account in accounts"
        :key="account.internalId || account.id"
        type="button"
        class="hmcl3-quick-row"
        :class="{ active: String(account.internalId || account.id) === String(activeAccount?.internalId || activeAccount?.id) }"
        @click="selectAccountFromMenu(account)"
      >
        <span class="hmcl3-drawer__avatar" style="width: 26px; height: 26px;">
          <PclAccountAvatar :src="accountSkinUrl(account)" :name="account.profileName || account.displayName" />
        </span>
        <div>
          <span>{{ account.profileName || account.displayName || account.username }}</span>
          <small>{{ formatAccountType(account) }}</small>
        </div>
        <PclIcon v-if="String(account.internalId || account.id) === String(activeAccount?.internalId || activeAccount?.id)" name="check" :size="15" />
      </button>
      <div class="hmcl3-popup__foot">
        <button type="button" class="hmcl3-quick-row" @click="openAccountsFromMenu">
          <PclIcon name="settings" :size="15" />
          <div><span>管理账户列表…</span></div>
        </button>
      </div>
    </div>

    <div v-if="instanceMenuOpen" class="hmcl3-popup is-instance" role="menu">
      <div class="hmcl3-popup__head">{{ t('launch.chooseInstance') }}</div>
      <button
        v-for="item in instances"
        :key="item.id"
        type="button"
        class="hmcl3-quick-row"
        :class="{ active: item.id === selected?.id }"
        @click="selectFromInstanceMenu(item)"
      >
        <img v-if="icons[item.id]" :src="icons[item.id]" :alt="item.name" />
        <PclIcon v-else name="box" :size="18" />
        <div>
          <span>{{ item.name }}</span>
          <small>{{ formatInstanceMeta(item) }}</small>
        </div>
        <PclIcon v-if="item.id === selected?.id" name="check" :size="15" />
      </button>
      <div class="hmcl3-popup__foot">
        <button type="button" class="hmcl3-quick-row" @click="openInstanceListFromMenu">
          <PclIcon name="boxes" :size="15" />
          <div><span>打开完整实例库…</span></div>
        </button>
      </div>
    </div>

    <PclLaunchProgressDialog
      v-if="!preferences.hmcl3HomeCardsVisible"
      v-model="launchDialogOpen"
      :state="launchState"
      :progress="launchProgress"
      :stage="launchStage"
      :speed="launchSpeed"
      :details="launchDetails"
      :children="launchChildren"
      :error="launchError"
      :instance-name="selected?.name"
      :account-name="activeAccountName"
      :login-method="launchLoginMethod"
      @cancel="emit('cancel')"
      @retry="emit('launch')"
    />
  </section>
</template>

<script setup lang="ts">
import { computed, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import PclAccountAvatar from '../../pcl/components/PclAccountAvatar.vue';
import PclButton from '../../pcl/components/PclButton.vue';
import PclIcon from '../../pcl/components/PclIcon.vue';
import PclLaunchProgressDialog from '../../pcl/components/PclLaunchProgressDialog.vue';
import PclLaunchPage from '../../pcl/pages/launch/PclLaunchPage.vue';
import { applyPingResult, mapRawServer, motdSegmentStyle, pingLatencyClass, type LiveServerEntry } from '../../../common/minecraft-motd';
import { formatPlayTime, instancePlayTimeSeconds, totalPlayTimeSeconds } from '../../../common/playtime';
import { neoUiPreferences, persistNeoUiPreferences } from '../../../neo-ui-preferences';

const props = withDefaults(defineProps<{
  instances?: any[];
  icons?: Record<string, string>;
  selected?: any;
  icon?: string;
  busy?: boolean;
  notice?: string;
  error?: string;
  accounts?: any[];
  accountId?: string;
  launchState?: 'loading' | 'disabled' | 'download' | 'launch' | 'launching' | 'launched' | 'failed' | 'cancelled';
  launchProgress?: number;
  launchStage?: string;
  launchLoginMethod?: string;
  launchSpeed?: number;
  launchDetails?: string;
  launchChildren?: any[];
  launchError?: string;
  logLines?: string[];
  consoleMonitorId?: string;
  consoleMonitorOptions?: any[];
  execute?: (op: string, params?: Record<string, unknown>) => Promise<any>;
}>(), {
  instances: () => [],
  icons: () => ({}),
  accounts: () => [],
  launchState: 'launch',
  launchProgress: 0,
  launchStage: '',
  launchLoginMethod: '',
  launchSpeed: 0,
  launchDetails: '',
  launchChildren: () => [],
  launchError: '',
  logLines: () => [],
});

const emit = defineEmits([
  'select',
  'quick-launch',
  'connect-server',
  'launch-instance',
  'edit-instance',
  'open-instance-folder',
  'instance-action',
  'launch',
  'cancel',
  'download',
  'account-change',
  'account-page',
  'open-folder',
  'settings',
  'refresh',
  'tasks',
  'clear-log',
  'select-console-instance',
  'navigate',
]);

const { t } = useI18n();
const preferences = neoUiPreferences;
const launchMenuOpen = ref(false);
const accountMenuOpen = ref(false);
const instanceMenuOpen = ref(false);
const launchDialogOpen = ref(false);
const sidebarServers = ref<LiveServerEntry[]>([]);
const sidebarServersLoading = ref(false);
let sidebarServerToken = 0;

async function pingSidebarServers(list: LiveServerEntry[], token: number) {
  if (!props.execute || !list.length) return;
  const concurrency = 4;
  let cursor = 0;
  const worker = async () => {
    while (cursor < list.length && token === sidebarServerToken) {
      const entry = list[cursor++];
      if (!entry?.ip) continue;
      try {
        const ping = await props.execute!('server.ping', { address: entry.ip });
        if (token !== sidebarServerToken) return;
        applyPingResult(entry, ping);
      } catch (exception) {
        if (token !== sidebarServerToken) return;
        entry.status = 'offline';
        entry.latencyMs = null;
        entry.error = exception instanceof Error ? exception.message : String(exception);
      }
    }
  };
  await Promise.all(Array.from({ length: Math.min(concurrency, list.length) }, () => worker()));
}

async function loadSidebarServers() {
  const token = ++sidebarServerToken;
  sidebarServers.value = [];
  if (!preferences.hmcl3SidebarServers || !props.execute || !props.selected?.id) return;
  sidebarServersLoading.value = true;
  try {
    const result = await props.execute('instance.servers.read', { instance: props.selected.id });
    if (token !== sidebarServerToken) return;
    sidebarServers.value = Array.isArray(result?.servers)
      ? result.servers.map(mapRawServer).filter((server: LiveServerEntry) => server.ip)
      : [];
    void pingSidebarServers(sidebarServers.value, token);
  } catch {
    if (token === sidebarServerToken) sidebarServers.value = [];
  } finally {
    if (token === sidebarServerToken) sidebarServersLoading.value = false;
  }
}

watch(
  [() => props.selected?.id, () => preferences.hmcl3SidebarServers],
  () => { void loadSidebarServers(); },
  { immediate: true },
);

watch(
  () => props.launchState,
  (state) => {
    if (state === 'launching' || state === 'failed') {
      launchDialogOpen.value = true;
    } else if (state === 'launched' || state === 'cancelled') {
      launchDialogOpen.value = false;
    }
  },
);

const activeAccount = computed(() => {
  const list = props.accounts || [];
  if (!list.length) return null;
  if (props.accountId) {
    const matched = list.find((item: any) => String(item.internalId || item.id) === String(props.accountId));
    return matched || null;
  }
  return list.find((item: any) => item.active || item.default) || list[0];
});

const activeAccountName = computed(() => {
  const acc = activeAccount.value;
  return acc?.profileName || acc?.displayName || acc?.username || t('nav.accounts');
});

function accountSkinUrl(account: any): string {
  return account?.profile?.skin?.url || account?.skinUrl || account?.avatarUrl || '';
}

const activeAccountSkin = computed(() => accountSkinUrl(activeAccount.value));

function formatAccountType(account: any): string {
  if (!account) return '未登录账户';
  const raw = String(account.type || account.kind || '').toLowerCase();
  if (raw.includes('msa') || raw.includes('microsoft')) return '微软账户';
  if (raw.includes('unified')) {
    const server = account?.unifiedPass?.displayName
      || account?.unifiedPass?.serverName
      || account?.unifiedPass?.serverId
      || account?.authServer?.displayName
      || account?.authServerName;
    return server ? `统一通行证 · ${server}` : '统一通行证';
  }
  if (raw.includes('authlib') || raw.includes('yggdrasil')) {
    const server = account?.yggdrasil?.displayName
      || account?.yggdrasil?.sourceName
      || account?.authServer?.displayName
      || account?.authServerName
      || account?.serverName;
    return server ? `外置登录 · ${server}` : '外置登录';
  }
  if (raw.includes('offline')) return '离线账户';
  return account.type || '账户';
}

const activeAccountType = computed(() => formatAccountType(activeAccount.value));

function formatInstanceMeta(item: any): string {
  if (!item) return '';
  const mc = item.runtime?.minecraftVersion || item.runtime?.minecraft || item.minecraftVersion || item.version || '';
  const loader = item.loader || item.modLoader || '';
  const parts = [mc, loader].filter(Boolean);
  if (preferences.showInstancePlaytime) {
    const seconds = instancePlayTimeSeconds(item);
    if (seconds > 0) {
      parts.push(formatPlayTime(seconds, { withoutDays: preferences.showPlaytimeWithoutDays }));
    }
  }
  return parts.join(' · ') || item.id || '';
}

const totalPlayTimeText = computed(() => formatPlayTime(
  totalPlayTimeSeconds(props.instances),
  { withoutDays: preferences.showPlaytimeWithoutDays, zeroText: '0 分钟' },
));

const selectedSubtitle = computed(() => {
  if (!props.selected) return '点击选择或下载版本';
  return formatInstanceMeta(props.selected) || 'Minecraft 实例';
});

const recentInstances = computed(() => (props.instances || []).slice(0, 5));

const recentLogText = computed(() => (props.logLines || []).slice(-60).join('\n'));

const launchTitle = computed(() => {
  if (props.launchState === 'launching') {
    const pct = Math.round(Math.max(0, Math.min(1, props.launchProgress || 0)) * 100);
    return `正在启动 (${pct}%)`;
  }
  if (props.launchState === 'launched') return '游戏已启动';
  if (!props.selected && !(props.instances || []).length) return t('xmcl.system.download');
  return '启动游戏';
});

const launchSubtitle = computed(() => {
  if (props.launchState === 'launching') {
    return props.launchStage || props.selected?.name || '';
  }
  if (!props.selected) return t('xmcl.system.noInstance');
  const name = String(props.selected.name || '').trim();
  const meta = formatInstanceMeta(props.selected).trim();
  if (!meta || meta.toLowerCase() === name.toLowerCase()) return name;
  return `${name} · ${meta}`;
});

function closePopups() {
  launchMenuOpen.value = false;
  accountMenuOpen.value = false;
  instanceMenuOpen.value = false;
}

function toggleLaunchMenu() {
  accountMenuOpen.value = false;
  instanceMenuOpen.value = false;
  launchMenuOpen.value = !launchMenuOpen.value;
}

function toggleAccountMenu() {
  launchMenuOpen.value = false;
  instanceMenuOpen.value = false;
  accountMenuOpen.value = !accountMenuOpen.value;
}

function toggleInstanceMenu() {
  launchMenuOpen.value = false;
  accountMenuOpen.value = false;
  instanceMenuOpen.value = !instanceMenuOpen.value;
}

function selectFromLaunchMenu(item: any) {
  launchMenuOpen.value = false;
  emit('select', item);
}

function selectFromInstanceMenu(item: any) {
  instanceMenuOpen.value = false;
  emit('select', item);
}

function openAccountsFromMenu() {
  accountMenuOpen.value = false;
  emit('account-page');
}

function openInstanceListFromMenu() {
  instanceMenuOpen.value = false;
  openInstanceList();
}

function openDownloadFromMenu() {
  launchMenuOpen.value = false;
  emit('download');
}

function selectAccountFromMenu(account: any) {
  accountMenuOpen.value = false;
  if (account?.internalId || account?.id) emit('account-change', String(account.internalId || account.id));
}

function openInstanceList() {
  emit('navigate', 'hmcl3-instances');
}

function openSelectedInstance() {
  if (props.selected) emit('settings');
  else openInstanceList();
}

function onInstanceWheel(event: WheelEvent) {
  const list = props.instances || [];
  if (list.length < 2) return;
  const currentIndex = list.findIndex((item: any) => item.id === props.selected?.id);
  const delta = event.deltaY > 0 ? 1 : -1;
  const nextIndex = (currentIndex + delta + list.length) % list.length;
  emit('select', list[nextIndex]);
}

function onPrimaryLaunchClick() {
  if (props.launchState === 'launching') {
    launchDialogOpen.value = true;
    return;
  }
  if (!props.selected) {
    if ((props.instances || []).length) openInstanceList();
    else emit('download');
    return;
  }
  emit('launch');
}

function toggleHomeCards() {
  preferences.hmcl3HomeCardsVisible = !preferences.hmcl3HomeCardsVisible;
  persistNeoUiPreferences();
}
</script>
