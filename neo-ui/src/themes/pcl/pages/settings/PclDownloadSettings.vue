<template>
<div class="pcl-settings-section">
            <PclCard :title="t('pcl.auto2.k6ebe1abb5d')">
              <div class="pcl-form-row">
                <span class="pcl-form-row__label">{{ t('pcl.auto2.k1165baa252') }}</span>
                <div class="pcl-form-row__control">
                  <PclSelect
                    :model-value="num('DownloadBackend', 2)"
                    :options="downloadBackendOptions"
                    @update:model-value="save('DownloadBackend', $event)"
                  />
                </div>
                <span class="pcl-form-row__hint">{{ t('pcl.auto2.k2a2e0161b1') }}</span>
              </div>
              <div class="pcl-form-row">
                <span class="pcl-form-row__label">{{ t('pcl.auto2.k64327d356b') }}</span>
                <div class="pcl-form-row__control">
                  <PclSelect
                    :model-value="mirrorType"
                    :options="mirrorOptions"
                    @update:model-value="saveMirrorType($event)"
                  />
                </div>
                <span class="pcl-form-row__hint">{{ t('pcl.auto2.k01b7899496') }}</span>
              </div>

              <template v-if="mirrorType === 2">
                <PclHint theme="blue" class="pcl-advanced-hint">{{ t('pcl.auto2.kccbd1ffb95') }}</PclHint>
                <div class="pcl-form-row">
                  <span class="pcl-form-row__label">{{ t('pcl.auto2.kdf4e39f071') }}</span>
                  <div class="pcl-form-row__control">
                    <PclInput
                      :model-value="draftValue('MetaURLOverride', '')"
                      :placeholder="t('pcl.auto2.k1cec1f1b79')"
                      @update:model-value="drafts.MetaURLOverride = $event"
                      @blur="save('MetaURLOverride', drafts.MetaURLOverride)"
                    />
                  </div>
                </div>
                <div class="pcl-form-row">
                  <span class="pcl-form-row__label">{{ t('pcl.auto2.k2fa65ccaca') }}</span>
                  <div class="pcl-form-row__control">
                    <PclInput
                      :model-value="draftValue('MojangDownloadsMirrorURL', '')"
                      placeholder="https://mirror.example.com/"
                      @update:model-value="drafts.MojangDownloadsMirrorURL = $event"
                      @blur="save('MojangDownloadsMirrorURL', drafts.MojangDownloadsMirrorURL)"
                    />
                  </div>
                </div>
                <div class="pcl-form-row">
                  <span class="pcl-form-row__label">{{ t('pcl.auto2.kc0ad229574') }}</span>
                  <div class="pcl-form-row__control">
                    <PclInput
                      :model-value="draftValue('LibrariesURL', '')"
                      :placeholder="t('pcl.auto2.k041dea94f8')"
                      @update:model-value="drafts.LibrariesURL = $event"
                      @blur="save('LibrariesURL', drafts.LibrariesURL)"
                    />
                  </div>
                </div>
                <div class="pcl-form-row">
                  <span class="pcl-form-row__label">{{ t('pcl.auto2.k0e1fb9c698') }}</span>
                  <div class="pcl-form-row__control">
                    <PclInput
                      :model-value="draftValue('ResourceURLOverride', '')"
                      :placeholder="t('pcl.auto2.k3fe4026953')"
                      @update:model-value="drafts.ResourceURLOverride = $event"
                      @blur="save('ResourceURLOverride', drafts.ResourceURLOverride)"
                    />
                  </div>
                </div>
                <div class="pcl-form-row">
                  <span class="pcl-form-row__label">{{ t('pcl.auto2.kc776b5ccce') }}</span>
                  <div class="pcl-form-row__control">
                    <PclInput
                      :model-value="draftValue('LegacyFMLLibsURLOverride', '')"
                      :placeholder="t('pcl.auto2.kecc137ec78')"
                      @update:model-value="drafts.LegacyFMLLibsURLOverride = $event"
                      @blur="save('LegacyFMLLibsURLOverride', drafts.LegacyFMLLibsURLOverride)"
                    />
                  </div>
                </div>
              </template>

              <div class="pcl-form-row">
                <span class="pcl-form-row__label">{{ t('pcl.auto2.k639b8f8d30') }}</span>
                <div class="pcl-form-row__control">
                  <PclSelect
                    :model-value="draftNumber('ModrinthMirror', 0)"
                    :options="modApiMirrorOptions"
                    @update:model-value="save('ModrinthMirror', $event)"
                  />
                  <PclInput
                    v-if="draftNumber('ModrinthMirror', 0) === 2"
                    :model-value="draftValue('ModrinthMirrorURL', '')"
                    :placeholder="t('pcl.auto2.kedac1dee52')"
                    @update:model-value="drafts.ModrinthMirrorURL = $event"
                    @blur="save('ModrinthMirrorURL', drafts.ModrinthMirrorURL)"
                  />
                </div>
              </div>

              <div class="pcl-form-row">
                <span class="pcl-form-row__label">{{ t('pcl.auto2.kd3e7415b66') }}</span>
                <div class="pcl-form-row__control">
                  <PclSelect
                    :model-value="draftNumber('CurseForgeMirror', 0)"
                    :options="modApiMirrorOptions"
                    @update:model-value="save('CurseForgeMirror', $event)"
                  />
                  <PclInput
                    v-if="draftNumber('CurseForgeMirror', 0) === 2"
                    :model-value="draftValue('CurseForgeMirrorURL', '')"
                    :placeholder="t('pcl.auto2.k05899d2a38')"
                    @update:model-value="drafts.CurseForgeMirrorURL = $event"
                    @blur="save('CurseForgeMirrorURL', drafts.CurseForgeMirrorURL)"
                  />
                </div>
              </div>

              <div class="pcl-form-row">
                <span class="pcl-form-row__label">同时下载文件数（.NET）</span>
                <div class="pcl-form-row__control">
                  <PclSlider
                    :model-value="draftNumber('LunaDownloadThreadLimit', 8)"
                    :disabled="bool('LunaDownloadSmartConcurrency')"
                    :min="1"
                    :max="64"
                    :step="1"
                    @update:model-value="drafts.LunaDownloadThreadLimit = $event"
                    @change="save('LunaDownloadThreadLimit', $event)"
                  />
                </div>
                <span class="pcl-form-row__hint">全局同时下载 1–64 个文件；智能并发开启后自动调整。</span>
              </div>

              <div class="pcl-form-row">
                <span class="pcl-form-row__label">单文件分段连接数</span>
                <div class="pcl-form-row__control"><PclSlider :model-value="draftNumber('LunaDownloadChunkLimit', 4)" :min="1" :max="16" :step="1" @update:model-value="drafts.LunaDownloadChunkLimit = $event" @change="save('LunaDownloadChunkLimit', $event)" /></div>
                <span class="pcl-form-row__hint">每个大文件最多 1–16 个连接；小文件或不支持 Range 时使用单连接。独立于文件并发。</span>
              </div>
              <div class="pcl-form-row">
                <span class="pcl-form-row__label">{{ t('pcl.auto2.k7b5aca21d4') }}</span>
                <div class="pcl-form-row__control">
                  <PclSlider
                    :model-value="draftNumber('LunaDownloadSpeedLimitKBps', 0)"
                    :min="0"
                    :max="102400"
                    :step="1024"
                    :format="formatSpeed"
                    @update:model-value="drafts.LunaDownloadSpeedLimitKBps = $event"
                    @change="save('LunaDownloadSpeedLimitKBps', $event)"
                  />
                </div>
                <span class="pcl-form-row__hint">{{ t('pcl.auto2.k71fd57e730') }}</span>
              </div>

              <PclCheckbox :model-value="bool('KeepImportedClientFilename')" label="导入时保留客户端 JAR 原文件名（关闭后按哈希命名）" @update:model-value="save('KeepImportedClientFilename', $event)" />
              <PclCheckbox :model-value="bool('CacheDownloadArtifacts')" label="保留下载文件副本（模组 JAR / 整合包，默认关闭）" @update:model-value="save('CacheDownloadArtifacts', $event)" />
              <PclCheckbox :model-value="bool('LunaDownloadSmartConcurrency')" label="智能并发上限" @update:model-value="save('LunaDownloadSmartConcurrency', $event)" />
              <PclCheckbox :model-value="bool('LunaDownloadSkipRangeProbe')" label="已知大小时跳过 Range 探测（直接整文件 GET）" @update:model-value="save('LunaDownloadSkipRangeProbe', $event)" />
              <PclCheckbox :model-value="bool('SharedResourceLibrary')" label="共享资源库（校验后从全局 Mod 目录复制）" @update:model-value="save('SharedResourceLibrary', $event)" />
              <PclCheckbox :model-value="bool('LunaDownloadSingleSmallFiles')" label="小文件强制单连接（≤ 4 MiB）" @update:model-value="save('LunaDownloadSingleSmallFiles', $event)" />
              <PclCheckbox :model-value="bool('LunaDownloadSlowTakeover')" label="自动接管慢速分片" @update:model-value="save('LunaDownloadSlowTakeover', $event)" />
              <div v-if="bool('LunaDownloadSlowTakeover')" class="pcl-form-row">
                <span class="pcl-form-row__label">分片低速阈值 (KiB/s)</span>
                <div class="pcl-form-row__control"><PclSlider :model-value="draftNumber('LunaDownloadSlowKiB', 16)" :min="1" :max="1024" :step="1" @update:model-value="drafts.LunaDownloadSlowKiB = $event" @change="save('LunaDownloadSlowKiB', $event)" /></div>
                <span class="pcl-form-row__hint">连续 10 秒低于阈值时尝试接管，15 秒无数据时重连当前分片。</span>
              </div>
              <PclHint theme="blue">适用于 Luna .NET 下载器（Luna.Download）：小文件（≤256 KiB）优先，总文件并发最多 32；大文件及大小未知文件最多 8。只替代同时下载文件数，不改变单文件分段连接数。</PclHint>
              <PclCheckbox  :model-value="bool('DownloadDiagnostics')" :label="t('neo.downloadDiagnostics')" @update:model-value="save('DownloadDiagnostics', $event)" />
              <PclCheckbox  :model-value="bool('ShowDownloadEngine')" :label="t('neo.showDownloadEngine')" @update:model-value="save('ShowDownloadEngine', $event)" />
              <PclCheckbox  :model-value="bool('OverwriteForgeUid')" :label="t('neo.overwriteForgeUid')" @update:model-value="save('OverwriteForgeUid', $event)" />
              <PclCheckbox  :model-value="bool('LunaDownloadFallbackToQt')" :label="t('pcl.auto2.k9d5b1f1173')" @update:model-value="save('LunaDownloadFallbackToQt', $event)" />
              <PclCheckbox :model-value="bool('CurseForgeModrinthFallback')" label="CF 下载失败时尝试同文件的 Modrinth 地址" @update:model-value="save('CurseForgeModrinthFallback', $event)" />
              <PclCheckbox :model-value="bool('McModSearchEnabled')" :label="t('resource.mcmodSearchEnabled')" @update:model-value="save('McModSearchEnabled', $event)" />
              <PclHint theme="blue">{{ t('resource.mcmodSearchHint') }}</PclHint>
            </PclCard>

            <PclCard :title="t('libraryPatches.title')">
              <LibraryDownloadPatchSettings :enabled="bool('LibraryDownloadPatchesEnabled')" :busy="busy" :execute="execute" @update:enabled="save('LibraryDownloadPatchesEnabled', $event)" />
            </PclCard>

            <PclCard title="高级 JavaScript 镜像规则">
              <p class="pcl-muted">可以合并多个镜像。每个资源类别单独选择代理；高级规则接管某类资源后，会自动停用该资源的基础镜像规则。</p>
              <div class="pcl-actions pcl-mirror-script-actions">
                <PclButton icon="folder-open" :disabled="busy || mirrorScriptsBusy" @click="openMirrorDirectory">打开镜像配置目录</PclButton>
                <PclButton icon="refresh-cw" :disabled="busy || mirrorScriptsBusy" @click="loadMirrorScripts">刷新列表</PclButton>
                <PclButton icon="save" :disabled="busy || mirrorScriptsBusy" @click="saveMirrorScripts">保存规则配置</PclButton>
              </div>
              <PclHint v-if="mirrorScriptsError" theme="red">{{ mirrorScriptsError }}</PclHint>
              <div v-if="mirrorScripts.length" class="pcl-mirror-table-wrap">
                <table class="pcl-mirror-table">
                  <thead>
                    <tr>
                      <th>顺序</th>
                      <th>镜像源</th>
                      <th v-for="category in mirrorCategories" :key="category.id">{{ category.label }}</th>
                      <th>调整</th>
                    </tr>
                  </thead>
                  <tbody>
                    <tr v-for="(script, index) in mirrorScripts" :key="script.id" :class="{ 'is-disabled': script.enabled === false }">
                      <td class="pcl-mirror-order-number">{{ index + 1 }}</td>
                      <td class="pcl-mirror-source">
                        <PclCheckbox :model-value="script.enabled !== false" :label="script.name || script.id" :disabled="mirrorScriptsBusy" @update:model-value="script.enabled = $event" />
                        <small>{{ script.id }} · priority {{ script.priority }}</small>
                      </td>
                      <td v-for="category in mirrorCategories" :key="category.id" class="pcl-mirror-category">
                        <input
                          type="checkbox"
                          :checked="categoryEnabled(script, category.id)"
                          :disabled="mirrorScriptsBusy || script.enabled === false || !categoryAvailable(script, category.id)"
                          :title="categoryAvailable(script, category.id) ? `启用 ${category.label} 代理` : '此源未声明该类别'"
                          @change="onCategoryChange(script, category.id, $event)"
                        />
                      </td>
                      <td class="pcl-mirror-script-order">
                        <PclIconButton icon="chevron-up" label="上移" :disabled="index === 0 || mirrorScriptsBusy" @click="moveMirrorScript(index, -1)" />
                        <PclIconButton icon="chevron-down" label="下移" :disabled="index === mirrorScripts.length - 1 || mirrorScriptsBusy" @click="moveMirrorScript(index, 1)" />
                      </td>
                    </tr>
                  </tbody>
                </table>
              </div>
              <p v-else class="pcl-muted">没有已加载的镜像规则。请先打开配置目录放入 .json 或 .js 文件，再刷新列表。</p>
            </PclCard>

            <PclCard :title="t('pcl.auto2.k1ed8c078d6')">
              <div class="pcl-form-row">
                <span class="pcl-form-row__label">{{ t('pcl.auto2.ka832ab6015') }}</span>
                <div class="pcl-form-row__control"><PclNumberInput :label="t('pcl.auto2.ka832ab6015')" :model-value="draftNumber('NumberOfConcurrentTasks', 10)" :min="1" :max="99" @update:model-value="save('NumberOfConcurrentTasks', $event)" /></div>
                <span class="pcl-form-row__hint">{{ t('pcl.auto2.k7571a8cbc9') }}</span>
              </div>
              <div class="pcl-form-row">
                <span class="pcl-form-row__label">{{ t('keybindings.fileThreads') }}</span>
                <div class="pcl-form-row__control"><PclNumberInput :label="t('keybindings.fileThreads')" :model-value="draftNumber('FileOperationThreadLimit', 0)" :min="0" :max="256" @update:model-value="save('FileOperationThreadLimit', $event)" /></div>
                <span class="pcl-form-row__hint">{{ t('keybindings.fileThreadsHint') }}</span>
              </div>
              <div class="pcl-form-row">
                <span class="pcl-form-row__label">{{ t('pcl.auto2.ka55f917b70') }}</span>
                <div class="pcl-form-row__control"><PclNumberInput :label="t('pcl.auto2.ka55f917b70')" :model-value="draftNumber('NumberOfConcurrentDownloads', 6)" :min="1" :max="99" @update:model-value="save('NumberOfConcurrentDownloads', $event)" /></div>
                <span class="pcl-form-row__hint">{{ t('pcl.auto2.k15d325f0de') }}</span>
              </div>
              <div class="pcl-form-row">
                <span class="pcl-form-row__label">{{ t('pcl.auto2.ka9131cbf3c') }}</span>
                <div class="pcl-form-row__control"><PclNumberInput :label="t('pcl.auto2.ka9131cbf3c')" :model-value="draftNumber('NumberOfManualRetries', 1)" :min="0" :max="99" @update:model-value="save('NumberOfManualRetries', $event)" /></div>
                <span class="pcl-form-row__hint">{{ t('pcl.auto2.kf3191dd279') }}</span>
              </div>
              <div class="pcl-form-row">
                <span class="pcl-form-row__label">{{ t('pcl.auto2.ke41ce24cf7') }}</span>
                <div class="pcl-form-row__control"><PclNumberInput :label="t('pcl.auto2.ke41ce24cf7')" :model-value="draftNumber('RequestTimeout', 60)" :min="0" :max="99" @update:model-value="save('RequestTimeout', $event)" /></div>
                <span class="pcl-form-row__hint">{{ t('pcl.auto2.keb6aaba1a1') }}</span>
              </div>
            </PclCard>

            <PclCard :title="t('pcl.auto2.k09ca00a842')">
              <div class="pcl-check-grid">
                <PclCheckbox :model-value="bool('Aria2Enabled')" :label="t('pcl.auto2.kcc4cad514a')" @update:model-value="save('Aria2Enabled', $event)" />
                <PclCheckbox :model-value="bool('Aria2AutoInstall')" :label="t('pcl.auto2.k6b79c51cad')" @update:model-value="save('Aria2AutoInstall', $event)" />
                <PclCheckbox :model-value="bool('Aria2FallbackToQt')" :label="t('pcl.auto2.k303ee36411')" @update:model-value="save('Aria2FallbackToQt', $event)" />
              </div>
              <div class="pcl-form-row">
                <span class="pcl-form-row__label">{{ t('pcl.auto2.kb9f4c716af') }}</span>
                <div class="pcl-form-row__control"><PclInput :model-value="draftValue('Aria2ExecutablePath', '')" :placeholder="t('pcl.auto2.kc073f7d55a')" @update:model-value="drafts.Aria2ExecutablePath = $event" @blur="save('Aria2ExecutablePath', drafts.Aria2ExecutablePath)" /><PclIconButton icon="folder-open" :label="t('pcl.auto2.k0323866759')" :size="28" :disabled="busy" @click="chooseFilePath('Aria2ExecutablePath', t('pcl.auto2.ke332de5306'))" /></div>
              </div>
              <div class="pcl-form-row">
                <span class="pcl-form-row__label">{{ t('pcl.auto2.k32d4fcb63a') }}</span>
                <div class="pcl-form-row__control"><PclNumberInput :label="t('pcl.auto2.k26d00a6d80')" :model-value="draftNumber('Aria2MaxConcurrentDownloads', 6)" :min="1" :max="128" :disabled="bool('Aria2FollowLauncherDownloadLimits')" @update:model-value="save('Aria2MaxConcurrentDownloads', $event)" /></div>
                <span class="pcl-form-row__hint">{{ t('pcl.auto2.k184120fd00') }}</span>
              </div>
              <PclCheckbox :model-value="bool('Aria2FollowLauncherDownloadLimits')" :label="t('pcl.auto2.k219d3abd7a')" @update:model-value="save('Aria2FollowLauncherDownloadLimits', $event)" />
            </PclCard>

            <PclCard :title="t('pcl.auto2.kd6b3cf622a')" collapsible :open="true">
              <div class="pcl-form-row"><span class="pcl-form-row__label">{{ t('pcl.auto2.k9ccf3415b8') }}</span><div class="pcl-form-row__control"><PclNumberInput :label="t('pcl.auto2.k9ccf3415b8')" :model-value="draftNumber('Aria2MaxConnectionPerServer', 8)" :min="1" :max="64" @update:model-value="save('Aria2MaxConnectionPerServer', $event)" /></div></div>
              <div class="pcl-form-row"><span class="pcl-form-row__label">{{ t('pcl.auto2.k35a288dea7') }}</span><div class="pcl-form-row__control"><PclNumberInput :label="t('pcl.auto2.k35a288dea7')" :model-value="draftNumber('Aria2Split', 8)" :min="1" :max="64" @update:model-value="save('Aria2Split', $event)" /></div></div>
              <div class="pcl-form-row"><span class="pcl-form-row__label">{{ t('pcl.auto2.kd5c81bf7ef') }}</span><div class="pcl-form-row__control"><PclInput :model-value="draftValue('Aria2MinSplitSize', '1M')" :placeholder="t('pcl.auto2.kcfafbaef6e')" @update:model-value="drafts.Aria2MinSplitSize = $event" @blur="save('Aria2MinSplitSize', drafts.Aria2MinSplitSize)" /></div></div>
              <div class="pcl-form-row"><span class="pcl-form-row__label">{{ t('pcl.auto2.k5016a7bffb') }}</span><div class="pcl-form-row__control"><PclSelect :model-value="draftValue('Aria2FileAllocation', 'none')" :options="[{ label: t('pcl.auto2.ka56ac5dc51'), value: 'none' }, { label: t('pcl.auto2.k9e16271d26'), value: 'prealloc' }, { label: t('pcl.auto2.kce920fef83'), value: 'trunc' }, { label: 'falloc', value: 'falloc' }]" @update:model-value="save('Aria2FileAllocation', $event)" /></div></div>
              <PclCheckbox :model-value="bool('Aria2Continue')" :label="t('pcl.auto2.k108a36d8d6')" @update:model-value="save('Aria2Continue', $event)" />
              <div class="pcl-form-row"><span class="pcl-form-row__label">{{ t('pcl.auto2.k5f40f75c95') }}</span><div class="pcl-form-row__control"><PclNumberInput :label="t('pcl.auto2.k5f40f75c95')" :model-value="draftNumber('Aria2RpcPort', 0)" :min="0" :max="65535" @update:model-value="save('Aria2RpcPort', $event)" /></div><span class="pcl-form-row__hint">{{ t('pcl.auto2.k8195cb3375') }}</span></div>
              <div class="pcl-form-row"><span class="pcl-form-row__label">{{ t('pcl.auto2.k3f6690e65a') }}</span><div class="pcl-form-row__control"><PclNumberInput :label="t('pcl.auto2.k3f6690e65a')" :model-value="draftNumber('Aria2PollInterval', 500)" :min="250" :max="10000" @update:model-value="save('Aria2PollInterval', $event)" /></div><span class="pcl-form-row__hint">{{ t('pcl.auto2.kf3c3d56984') }}</span></div>
            </PclCard>

            <PclCard :title="t('pcl.auto2.k319ee56426')" collapsible>
              <PclCheckbox :model-value="bool('Aria2UseLauncherProxy')" :label="t('pcl.auto2.k48264472f0')" @update:model-value="save('Aria2UseLauncherProxy', $event)" />
              <div class="pcl-form-row"><span class="pcl-form-row__label">{{ t('pcl.auto2.k6caded1529') }}</span><div class="pcl-form-row__control"><PclSelect :model-value="draftValue('Aria2ProxyType', 'None')" :disabled="bool('Aria2UseLauncherProxy')" :options="[{ label: t('pcl.auto2.k4f187022e0'), value: 'None' }, { label: 'HTTP', value: 'HTTP' }, { label: 'SOCKS5', value: 'SOCKS5' }]" @update:model-value="save('Aria2ProxyType', $event)" /></div></div>
              <div class="pcl-form-row"><span class="pcl-form-row__label">{{ t('pcl.auto2.kdd39ea863c') }}</span><div class="pcl-form-row__control"><PclInput :model-value="draftValue('Aria2ProxyAddr', '')" :disabled="ariaProxyDisabled" placeholder="127.0.0.1" @update:model-value="drafts.Aria2ProxyAddr = $event" @blur="save('Aria2ProxyAddr', drafts.Aria2ProxyAddr)" /><PclNumberInput :label="t('pcl.auto2.kb2e8679398')" :model-value="draftNumber('Aria2ProxyPort', 8080)" :min="1" :max="65535" :disabled="ariaProxyDisabled" @update:model-value="save('Aria2ProxyPort', $event)" /></div></div>
              <div class="pcl-form-row"><span class="pcl-form-row__label">{{ t('pcl.auto2.kbd05aec3ce') }}</span><div class="pcl-form-row__control"><PclInput :model-value="draftValue('Aria2ProxyUser', '')" :disabled="ariaProxyDisabled" :placeholder="t('pcl.auto2.k53e32830a5')" @update:model-value="drafts.Aria2ProxyUser = $event" @blur="save('Aria2ProxyUser', drafts.Aria2ProxyUser)" /><PclSecretInput :label="t('pcl.auto2.kbd675552e9')" :configured="secretConfigured('Aria2ProxyPass')" :disabled="ariaProxyDisabled" :save="value => save('Aria2ProxyPass', value)" /></div></div>
              <div class="pcl-form-row pcl-form-row--top"><span class="pcl-form-row__label">{{ t('pcl.auto2.k2f42122d58') }}</span><div class="pcl-form-row__control pcl-form-row__control--column"><PclInput multiline :rows="3" :model-value="draftValue('Aria2ExtraArgs', '')" :placeholder="t('pcl.auto2.k4eb33f3f06')" @update:model-value="drafts.Aria2ExtraArgs = $event" @blur="save('Aria2ExtraArgs', drafts.Aria2ExtraArgs)" /></div></div>
            </PclCard>

            <PclCard :title="t('pcl.auto2.k5cd6bf739a')">
              <div class="pcl-form-row"><span class="pcl-form-row__label">{{ t('pcl.auto2.kf6e39cb4d2') }}</span><div class="pcl-form-row__control"><PclSelect :model-value="draftValue('CurseForgeDownloadBrowser', 'Embedded')" :options="[{ label: t('pcl.auto2.k46a01866fe'), value: 'Embedded' }, { label: t('pcl.auto2.kcb80f053de'), value: 'System' }, { label: t('pcl.auto2.k1a818fb254'), value: 'External' }]" @update:model-value="save('CurseForgeDownloadBrowser', $event)" /></div></div>
              <div class="pcl-form-row"><span class="pcl-form-row__label">{{ t('ui.modrinthToken') }}</span><div class="pcl-form-row__control"><PclSecretInput :label="t('ui.modrinthToken')" :configured="secretConfigured('ModrinthToken')" :disabled="busy" :save="value => save('ModrinthToken', value)" /></div></div>
              <div class="pcl-form-row"><span class="pcl-form-row__label">{{ t('ui.curseforgeApiKey') }}</span><div class="pcl-form-row__control"><PclSecretInput :label="t('ui.curseforgeApiKey')" :configured="secretConfigured('FlameKeyOverride')" :disabled="busy" :save="value => save('FlameKeyOverride', value)" /></div></div>
            </PclCard>
          </div>
</template>

<script setup lang="ts">
import { inject, onMounted, ref } from 'vue';
import LibraryDownloadPatchSettings from '../../../../components/LibraryDownloadPatchSettings.vue';
import { PclSetupContextKey } from './PclSetupContext';
import PclCard from '../../components/PclCard.vue';
import PclCheckbox from '../../components/PclCheckbox.vue';
import PclHint from '../../components/PclHint.vue';
import PclIconButton from '../../components/PclIconButton.vue';
import PclButton from '../../components/PclButton.vue';
import PclInput from '../../components/PclInput.vue';
import PclNumberInput from '../../components/PclNumberInput.vue';
import PclSecretInput from '../../components/PclSecretInput.vue';
import PclSelect from '../../components/PclSelect.vue';
import PclSlider from '../../components/PclSlider.vue';

const context = inject(PclSetupContextKey);
if (!context) throw new Error('PclSetupContext is missing');
const { t, props, settings, scope, busy, execute, drafts, languages, languageId, useSystemLocale, languagesLoading, runtimeInfo, updateState, updateCheck, updateChecked, updateChecking, proxy, proxyTestUrl, proxyTestResult, cacheState, cacheRoutes, cacheBusy, cacheError, onlineBackends, onlineBusy, isInstance, windowMode, mirrorType, windowOptions, mirrorOptions, downloadBackendOptions, modApiMirrorOptions, proxyTypeOptions, consoleColorOptions, consoleFontOptions, assetVerificationOptions, assetVerificationDescriptions, languageOptions, pathSettings, toolPathSettings, ariaProxyDisabled, formatBytes, applicationVersion, credits, contributors, projectUrl, licenseUrl, docsUrl, bmclApiUrl, mcimUrl, maxMem, memoryMode, memoryTotalGiB, memoryUsedGiB, memoryUsedPercent, memoryAllocAfterPercent, sectionOverrideGroups, error, notice, val, num, bool, draftNumber, draftValue, formatMib, formatSpeed, setWindowMode, save, saveMirrorType, savePasteUrl, chooseGlobalDataPacks, chooseDirectory, chooseFilePath, secretConfigured, onMemoryMode, refreshSection, verifyAndTrust, loadOnlineBackends, loadCache, purgeYggdrasilCache, clearMetadataCache, loadLanguages, selectLanguage, setSystemLocale, loadRuntime, loadUpdate, configureUpdate, checkUpdate, applyUpdate, loadProxy, saveProxy, testProxy, openUrl, openPath, openLogs, openUpdateLog, section } = context;

const mirrorScripts = ref<any[]>([]);
const mirrorScriptsBusy = ref(false);
const mirrorScriptsError = ref('');
const mirrorCategories = [
  { id: 'launcher', label: '启动器' },
  { id: 'libraries', label: '库文件' },
  { id: 'assets', label: '资源' },
  { id: 'java', label: 'Java' },
  { id: 'modrinth', label: 'Modrinth' },
  { id: 'forge', label: 'Forge' },
  { id: 'fabric', label: 'Fabric' },
  { id: 'quilt', label: 'Quilt' },
  { id: 'authlib', label: '认证库' },
];
function categoryAvailable(script: any, category: string) {
  return !Array.isArray(script.categories) || script.categories.length === 0 || script.categories.includes(category);
}
function categoryEnabled(script: any, category: string) {
  return !Array.isArray(script.disabledCategories) || !script.disabledCategories.includes(category);
}
function toggleCategory(script: any, category: string, enabled: boolean) {
  const disabled = Array.isArray(script.disabledCategories) ? script.disabledCategories : [];
  script.disabledCategories = enabled ? disabled.filter((item: string) => item !== category) : [...new Set([...disabled, category])];
}
function onCategoryChange(script: any, category: string, event: Event) {
  toggleCategory(script, category, (event.target as HTMLInputElement).checked);
}
async function loadMirrorScripts() {
  mirrorScriptsBusy.value = true;
  mirrorScriptsError.value = '';
  try { mirrorScripts.value = await execute('resource.mirrors', {}); }
  catch (e) { mirrorScriptsError.value = e instanceof Error ? e.message : String(e); }
  finally { mirrorScriptsBusy.value = false; }
}
async function openMirrorDirectory() {
  mirrorScriptsError.value = '';
  try { await execute('resource.providers.open-directory', {}); }
  catch (e) { mirrorScriptsError.value = e instanceof Error ? e.message : String(e); }
}
async function saveMirrorScripts() {
  mirrorScriptsBusy.value = true;
  mirrorScriptsError.value = '';
  try {
    await execute('resource.mirrors.configure', {
      order: mirrorScripts.value.map(item => item.id),
      disabled: mirrorScripts.value.filter(item => item.enabled === false).map(item => item.id),
      categoryDisabled: Object.fromEntries(mirrorScripts.value
        .filter(item => Array.isArray(item.disabledCategories) && item.disabledCategories.length)
        .map(item => [item.id, item.disabledCategories])),
    });
  } catch (e) { mirrorScriptsError.value = e instanceof Error ? e.message : String(e); }
  finally { mirrorScriptsBusy.value = false; }
}
function moveMirrorScript(index: number, delta: number) {
  const target = index + delta;
  if (target < 0 || target >= mirrorScripts.value.length) return;
  const item = mirrorScripts.value.splice(index, 1)[0];
  mirrorScripts.value.splice(target, 0, item);
  void saveMirrorScripts();
}
onMounted(() => { void loadMirrorScripts(); });
</script>

<style scoped>
.pcl-mirror-script-actions { flex-wrap: wrap; margin: 12px 0; }
.pcl-mirror-table-wrap { overflow-x: auto; margin-top: 12px; }
.pcl-mirror-table { width: 100%; min-width: 940px; border-collapse: collapse; font-size: 13px; }
.pcl-mirror-table th, .pcl-mirror-table td { padding: 8px 7px; border-bottom: 1px solid var(--pcl-border); text-align: center; white-space: nowrap; }
.pcl-mirror-table th { color: var(--pcl-muted); font-weight: 600; }
.pcl-mirror-table .pcl-mirror-source { min-width: 210px; text-align: left; }
.pcl-mirror-source small { display: block; margin: 3px 0 0 28px; color: var(--pcl-muted); }
.pcl-mirror-order-number { width: 42px; color: var(--pcl-muted); }
.pcl-mirror-category input { width: 16px; height: 16px; accent-color: var(--pcl-accent); }
.pcl-mirror-category input:disabled { opacity: .35; }
.pcl-mirror-table tr.is-disabled { opacity: .55; }
.pcl-mirror-script-order { display: flex; gap: 4px; }
</style>

