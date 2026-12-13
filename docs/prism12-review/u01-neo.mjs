// U01: node --test docs/prism12-review/u01-neo.mjs   (Node >= 22.13, built-ins only)
// From any cwd. No npm install, transpiler package, Vue mount, browser, launcher or network.
// Runs selected production declarations from this trusted checkout with ref/API stand-ins.
// [parity] cases expose missing cross-shell behavior, not expected failures or skips.
// Scope: computed values, API arguments and template wiring, not rendering, persistence or gameplay.
import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { stripTypeScriptTypes } from 'node:module';

const root = new URL('../../neo-ui/src/', import.meta.url);
const read = file => readFileSync(new URL(file, root), 'utf8').replaceAll('\r\n', '\n');
const ref = value => ({ value });
const computed = get => ({ get value() { return get(); } });
const t = key => key;
const pcl = 'themes/pcl/pages/', dl = pcl + 'download/', ef = 'themes/endfield/pages/';
const xm = 'themes/xmcl-port/', melody = 'themes/melody/pages/';
const install = dl + 'PclInstallView.vue', download = dl + 'PclDownloadPage.vue';
const efDownload = ef + 'EndfieldDownloadPage.vue', efInstances = ef + 'EndfieldInstancesPage.vue';
const forks = [['cleanroom', 'com.cleanroommc.cleanroom', 'Cleanroom'], ['outlands', 'top.outlands.outlands', 'Outlands']];

// Only extract flush-left declarations; never execute a component's setup or its imports.
// Refuse missing/ambiguous declarations rather than substituting a test implementation.
function declaration(source, name, file) {
  const lines = source.split('\n');
  const head = new RegExp(`^(?:export )?(?:async )?(?:function|const|let) ${name}\\b`);
  const starts = lines.flatMap((line, i) => head.test(line) ? [i] : []);
  assert.equal(starts.length, 1, `${file}: expected one declaration of ${name}`);
  const start = starts[0];
  const fn = /^(?:export )?(?:async )?function /.test(lines[start]);
  let end = start;
  if (!(fn ? /\}\s*$/ : /;\s*$/).test(lines[start])) {
    end = lines.findIndex((line, i) => i > start && (fn ? /^\}\s*$/ : /^[}\]]\)?;\s*$/).test(line));
    assert.ok(end > start, `${file}: missing end of ${name}`);
  }
  return lines.slice(start, end + 1).join('\n').replace(/^export /, '');
}
function evaluate(file, code, names, env) {
  const context = { computed, t, ...env };
  const js = stripTypeScriptTypes(code, { mode: 'strip' });
  return Function(...Object.keys(context), `"use strict";\n${js}\nreturn {${names.join(',')}};\n//# sourceURL=${file}`)(...Object.values(context));
}
function page(file, names, env = {}) {
  const source = read(file);
  const keys = names.split(' ');
  return evaluate(file, keys.map(key => declaration(source, key, file)).join('\n'), keys, env);
}
function wired(file, ...patterns) {
  const template = read(file).split('<script')[0].replace(/<!--[\s\S]*?-->/g, '');
  for (const pattern of patterns) assert.match(template, pattern, `${file}: ${pattern}`);
}
function taskHelpers() {
  const file = 'themes/pcl/composables/useTaskProgress.ts';
  const code = read(file).replace(/^import .*;$/gm, '').replace(/^export /gm, '');
  return evaluate(file, code, ['taskProgressStats', 'taskDownloadStats', 'isTaskItemFinished', 'flattenTaskItems'], { i18n: { global: { t } } });
}

test('shell inventory and live hosts: Neo = XMCL; HMCL3 shares PCL; Melody has its own root', () => {
  const union = read('neo-ui-preferences.ts').match(/type NeoShell\s*=\s*([^;]+)/)[1];
  assert.deepEqual([...union.matchAll(/'([^']+)'/g)].map(m => m[1]).sort(), ['endfield','hmcl3','melody','neo','pcl']);
  wired('NeoRoot.vue', /<MelodyThemeApp\b/, /<DefaultApp\b/);
  wired('App.vue', /<EndfieldShell\b/, /<NeoXmclPageHost\b/, /<NeoPclPageHost\b/, /<PclTaskCenter\b/);
  for (const shell of ['neo', 'pcl', 'hmcl3', 'endfield']) {
    const flags = page('App.vue', 'isHmcl3Shell isPclShell isEndfieldShell', { neoUiPreferences: { shell } });
    assert.equal(flags.isPclShell.value, ['hmcl3','pcl'].includes(shell));
    assert.equal(flags.isEndfieldShell.value, shell === 'endfield');
  }
  wired('components/NeoPclPageHost.vue', /<Hmcl3HomePage\b/, /<PclInstanceSelectView\b/, /<PclLaunchPage\b/, /<PclDownloadPage\b/, /<PclSetupPage\b/);
  wired(pcl + 'launch/PclLaunchPage.vue', /<PclInstanceSelectView\b/);
  wired('components/NeoXmclPageHost.vue', /<XmclDashboard\b/, /<XmclSettingsShell\b/);
  wired(xm + 'components/NeoUiOverlays.vue', /<XmclTaskCenter\b/, /<XmclAddInstanceDialog\b/);
  wired(ef + 'EndfieldShell.vue', /<EfTaskCenter\b/, /<EndfieldInstancesPage\b/, /<EndfieldDownloadPage\b/, /<EndfieldSettingsPage\b/);
  wired(melody + 'MelodyThemeApp.vue', /<MelodyClientsWindow\b/, /<MelodyGamesWindow\b/);
  wired(melody + 'windows/MelodyGamesWindow.vue', /<PclDownloadPage\b/, /<MelodyTaskPanel\b/);
  wired(melody + 'windows/MelodyPreferencesWindow.vue', /<PclSetupPage\b/);
});

const snapshot = { state: 'running', progress: 2, total: 5, childrenTruncated: true,
  summary: { total: 151, succeeded: 141, failed: 1, cancelled: 2, waiting: 4, running: 3,
    downloads: { total: 150, succeeded: 141, running: 2, waiting: 4, failed: 1 } },
  children: [{ id: 'visible', state: 'running', current: 9, total: 10, progressUnit: 'bytes' }] };

test('PCL/HMCL3 and Neo: full queue counts, root ratio, failed/cancelled are not success', () => {
  const helpers = taskHelpers();
  const { taskStats } = page('themes/pcl/components/PclTaskCenter.vue', 'taskStats', helpers);
  const stats = taskStats(snapshot);
  assert.deepEqual([stats.percent, stats.itemCount, stats.completed, stats.active, stats.waiting, stats.failed, stats.cancelled], [40,151,141,3,4,1,2]);
  assert.equal(helpers.taskDownloadStats(snapshot).total, 150);
  assert.equal(helpers.taskDownloadStats({ children: [...snapshot.children, { id: 'meta', progressUnit: 'bytes', source: { kind: 'metadata' } }] }).total, 1);
  const task = ref(snapshot);
  const ui = page(xm + 'components/XmclTaskCenter.vue', 'stats progress progressLabel', { ...helpers, task });
  assert.equal(ui.progress.value, 0.4);
  assert.equal(ui.progressLabel.value, '40%');
  for (const state of ['failed', 'cancelled', 'interrupted']) {
    task.value = { ...snapshot, state, finished: true };
    assert.equal(helpers.isTaskItemFinished(task.value), true);
    assert.equal(ui.stats.value.percent, 40);
  }
  task.value = { state: 'running', total: -1, progress: 99 };
  assert.equal(ui.stats.value.percent, null);
  assert.equal(ui.progressLabel.value, 'xmcl.task.inProgress');
  assert.equal(taskStats({ state: 'succeeded' }).percent, 100);
  assert.equal(helpers.isTaskItemFinished({ state: 'running', current: 5, total: 5 }), false);
});

test('Endfield task center and Melody task panel: unknown, clamped, legacy and current counters', async () => {
  const { progressOf } = page('themes/endfield/components/overlays/EfTaskCenter.vue', 'progressOf');
  const calls = [];
  const { progress, cancel } = page('themes/melody/components/MelodyTaskPanel.vue', 'progress cancel', {
    melodyExecute: async (...args) => calls.push(args), error: ref('') });
  for (const fn of [progressOf, progress]) {
    assert.equal(fn(snapshot), 40);
    assert.equal(fn({ current: 3, totalProgress: 4 }), 75);
    assert.equal(fn({ progress: -1, total: 10 }), 0);
    assert.equal(fn({ progress: 11, total: 10 }), 100);
    assert.equal(fn({ total: -1, current: 120 }) == null, true);
  }
  await cancel('id-2');
  assert.deepEqual(calls, [['neo.task.cancel', { taskId: 'id-2' }]]);
});

test('Endfield download: determinate to unknown, cancellation and interrupted terminal state', () => {
  const progress = ref({});
  const { updateProgress, taskFinished } = page(efDownload, 'updateProgress taskFinished', { progress });
  updateProgress({ ...snapshot, taskId: 'job', status: 'fetch' });
  assert.deepEqual([progress.value.taskId, progress.value.percent, progress.value.known], ['job',40,true]);
  updateProgress({ total: -1, progress: 5 });
  assert.equal(progress.value.known, false);
  for (const state of ['cancelled','interrupted','failed']) {
    updateProgress({ state });
    assert.equal(progress.value.state, state);
    assert.ok(taskFinished({ state }));
  }
});

test('[parity] Endfield download understands current/total like its task center', () => {
  const progress = ref({});
  page(efDownload, 'updateProgress', { progress }).updateProgress({ current: 3, total: 4 });
  assert.equal(progress.value.percent, 75);
});

// LauncherApiInstanceManagement instanceList supplies top-level minecraftVersion and loaderType.
const instances = [
  { id: 'a', name: 'Alpha 工坊', group: 'Main', minecraftVersion: '1.12.2', loaderType: 'cleanroom', running: true },
  { id: 'b', name: 'Alpha Beta', group: 'Other', minecraftVersion: '1.7.10', loaderType: 'outlands', lastLaunch: 42 },
  { id: 'c', name: 'Other', group: 'Main', minecraftVersion: '1.20.1', loaderType: 'fabric' },
];
const ids = rows => rows.map(item => item.id);
function filterPage(file, name = 'filtered') {
  const query = ref(''), filter = ref('all'), activeFolder = ref('');
  const result = page(file, name, { props: { instances }, instances: ref(instances), query, search: query, filter, activeFolder })[name];
  return (q, mode = 'all', folder = '') => {
    query.value = q; filter.value = mode; activeFolder.value = folder;
    return ids(result.value);
  };
}
const dashboard = xm + 'pages/XmclDashboard.vue';
for (const [shell, file, name] of [['Neo', dashboard], ['Endfield', efInstances],
  ['PCL/HMCL3', pcl + 'launch/PclInstanceSelectView.vue', 'filteredInstances'], ['Melody', melody + 'windows/MelodyClientsWindow.vue']]) {
  test(`${shell}: case-insensitive name, CJK, empty and negative instance filters`, () => {
    const filter = filterPage(file, name);
    assert.deepEqual(filter('aLPHa'), ['a','b']);
    assert.deepEqual(filter('工坊'), ['a']);
    assert.deepEqual(filter('no-such-instance'), []);
    if (shell === 'Neo') {
      assert.deepEqual(filter(' Alpha ', 'running'), ['a']);
      assert.deepEqual(filter('alpha', 'recent'), ['b']);
    }
    if (shell === 'PCL/HMCL3') assert.deepEqual(filter(' ALPHA ', 'all', 'Other'), ['b']);
    assert.deepEqual(filter(''), ['a','b','c']);
  });
  // Melody explicitly exposes a name-only client search.
  if (shell !== 'Melody') test(`[parity] ${shell}: instance.list minecraftVersion search`, () => {
    assert.deepEqual(filterPage(file, name)('1.12.2'), ['a']);
  });
}

test('Neo settings: category plus key, invalid edits do not emit, JSON and reset preserve scope', async () => {
  const events = [], draft = ref({}), validation = ref(''), search = ref('mem');
  const settings = [{ key: 'MaxMemAlloc', value: 2048, category: 'java' },
    { key: 'OtherMemory', value: false, category: 'java', surface: 'qt' }, { key: 'Env', value: [] }];
  const { visible, save } = page('components/SettingsPanel.vue', 'metadata categoryOf kind isStructured visible save', {
    props: { settings }, activeCategory: ref('java'), search, draft, validation,
    settingMetadata: {}, legacyGroups: {}, emit: (...args) => events.push(args) });
  assert.deepEqual(visible.value, [settings[0]]);
  for (const [idx, value] of [[0, 'bad'], [2, '[bad']]) {
    draft.value[settings[idx].key] = value; save(settings[idx]); assert.ok(validation.value);
  }
  draft.value.Env = '["a=b"]'; save(settings[2]);
  assert.deepEqual(events, [['save','Env',['a=b']]]);
  const template = read(xm + 'pages/XmclSettingsCategorySection.vue');
  const scope = { scope: 'instance', instance: 'a' }, calls = [];
  for (const action of ['save','reset']) {
    const expr = template.match(new RegExp(`@${action}="([^"]+)"`))[1];
    const { handler } = evaluate('XmclSettingsCategorySection.vue', `const handler = ${expr};`, ['handler'],
      { scope, execute: (...args) => calls.push(args) });
    await handler('Env', ['a=b']);
  }
  assert.deepEqual(calls, [['settings.set', { ...scope, key: 'Env', value: ['a=b'] }], ['settings.reset', { ...scope, key: 'Env' }]]);
});

test('PCL/HMCL3 setup: override before write, typed false, secrets and rejected API echo', async () => {
  const drafts = {}, calls = [], error = ref(''), scope = { scope: 'instance', instance: 'a' };
  const settings = new Map([['MaxMemAlloc', { value: 1024 }], ['OverrideMemory', { value: 'false' }],
    ['Flag', { type: 'QString' }], ['Token', { redacted: true }]]);
  const { persistSetting } = page(pcl + 'settings/PclSetupPage.vue', 'overrideGroups val bool sameSettingValue persistSetting', {
    drafts, settingsMap: ref(settings), error, notice: ref(''), message: String, isInstance: ref(true),
    window: { setTimeout() {} }, emit() {}, props: { scope, execute: async (op, p) => {
      calls.push([op,p]); return { key: p.key, value: p.value === 999 ? 1024 : p.value };
    } } });
  assert.equal(await persistSetting('Token','***'), false);
  assert.equal(await persistSetting('missing', true), false);
  assert.equal(await persistSetting('MaxMemAlloc', 2048), true);
  assert.equal(await persistSetting('Flag', false), true);
  assert.deepEqual(calls, [['OverrideMemory',true],['MaxMemAlloc',2048],['Flag','false']].map(([key,value]) => ['settings.set',{ ...scope,key,value }]));
  assert.equal(await persistSetting('MaxMemAlloc', 999), false);
  assert.ok(error.value);
  assert.equal(drafts.MaxMemAlloc, 2048);
});

test('Endfield settings: launcher vs instance and no selection', async () => {
  const calls = [], scope = ref('launcher'), props = { execute: async (...args) => calls.push(args) };
  const { saveSetting } = page(ef + 'EndfieldSettingsPage.vue', 'saveSetting resetSetting',
    { props, scope, emit() {}, loadInstanceSettings: async () => {} });
  await saveSetting('ShowConsole', false);
  scope.value = 'instance'; await saveSetting('ShowConsole', true);
  props.selected = instances[1]; await saveSetting('ShowConsole', true);
  assert.deepEqual(calls, [['settings.set',{ scope:'launcher',key:'ShowConsole',value:false }],
    ['settings.set',{ scope:'instance',instance:'b',key:'ShowConsole',value:true }]]);
});

test('Melody settings: memory guard, trimmed Java path, secret stripped before native persistence', async () => {
  const calls = [], saved = [], saving = ref(false), settings = {}, selected = [];
  const reference = 'uuid:' + 'a'.repeat(32);
  const { instanceKey } = page('client/index.ts', 'instanceKey');
  const { saveSettings } = page(melody + 'MelodyThemeApp.vue', 'saveSettings', {
    native: true, saving, settings, message: async () => {}, call: async (...args) => calls.push(args),
    invoke: async (...args) => saved.push(args), session: {
      resolveInstanceId: id => instanceKey([{ id: reference, legacyId: 'a', reference }], id),
      selectInstance: id => selected.push(id),
    }, background: ref(''), chooseMelodyBackground: t });
  const input = { memoryMode: 'manual', memory: '127', javaPath: ' java ', password: 'fixture', game: 'a' };
  await saveSettings(input, 'parent'); assert.deepEqual([calls,saved], [[],[]]);
  input.memory = '4096'; await saveSettings(input, 'parent');
  assert.deepEqual(calls, [['settings.set',{ scope:'launcher',key:'MaxMemAlloc',value:4096 }],['java.select',{ scope:'launcher',path:'java' }]]);
  assert.deepEqual(saved, [['set_melody_settings',{ settings:{ ...input,game:reference,password:'' } }]]);
  assert.deepEqual(selected, [reference]);
  assert.equal(saving.value, false);
});

// LauncherApiSettings convertSettingValue rejects null for typed booleans; resetting
// a setting is a different operation, not a settings.set payload with a null value.
for (const [file, scope] of [['EndfieldSettingsPage','launcher'], ['EndfieldSettingsPage','instance'], ['EndfieldInstancePage','instance']]) {
  test(`[parity] ${file} ${scope}: reset uses settings.reset`, async () => {
    const calls = [], instance = instances[0];
    const props = { instance, selected: instance, execute: async (...args) => calls.push(args) };
    const { resetSetting } = page(ef + file + '.vue', 'resetSetting', {
      props, scope: ref(scope), emit() {}, loadSettings: async () => {}, loadInstanceSettings: async () => {} });
    await resetSetting('ShowConsole');
    assert.deepEqual(calls, [['settings.reset', { scope, key: 'ShowConsole', ...(scope === 'instance' ? { instance:'a' } : {}) }]]);
  });
}

test('Loader contract: component buttons, feature toggles, both locale labels and backend identity', () => {
  const { loaders } = page('components/InstanceComponentsPanel.vue', 'loaders');
  const { pclDownloadFeatures } = page('themes/pcl/composables/usePclFeatures.ts', 'pclDownloadFeatures', { feature: id => id });
  wired('components/InstanceComponentsPanel.vue', /v-for="loader in loaders"/, /openVersions\(loader.uid, loader.name\)/);
  wired(download, /<PclDownloadInstallSection\b/, /<PclDownloadResourceSection\b/);
  wired(dl + 'PclDownloadInstallSection.vue', /<PclInstallView\b/);
  wired(dl + 'PclInstallLoaderStep.vue', /v-for="loader in loaderCards"/, /toggleLoader\(/, /selectLoader\(/);
  wired(dl + 'PclDownloadResourceSection.vue', /:loader="downloadLoader"/, /:minecraft-version="downloadMinecraft"/);
  wired(dl + 'PclResourceCatalogView.vue', /<PclCatalogBrowser\b/, /:loader="loader"/);
  for (const [id, uid, label] of forks) {
    assert.deepEqual(loaders.filter(item => item.uid === uid).map(item => item.name), [label]);
    assert.ok(pclDownloadFeatures.includes(id));
    for (const locale of ['zh-CN','en-US']) {
      assert.match(read(`i18n/locales/${locale}.ts`), new RegExp(`\\b${id}:\\s*\\{\\s*label: '([^']+)'`));
    }
    const escaped = uid.replaceAll('.', '\\.');
    assert.match(read('../../launcher/api/LauncherApiInstances.cpp'), new RegExp(`"${id}",\\s*"${escaped}"`));
    assert.match(read('../../launcher/api/LauncherApiInstanceManagement.cpp'), new RegExp(`"${escaped}"\\),\\s*QStringLiteral\\("${id}"`));
  }
});

for (const [id, uid, label] of forks) {
  const instance = instances.find(item => item.loaderType === id);
  const minecraftVersion = instance.minecraftVersion;
  test(`PCL/HMCL3/Melody ${label}: route, installed identity, version lookup, selection and creation`, async () => {
    const { sectionForComponentUid } = page(download, 'componentItems sectionForComponentUid');
    assert.equal(sectionForComponentUid(uid.toUpperCase()), id);
    const props = { components: [{ id: 'net.minecraftforge' }, { uid: uid + ':fixture' }] };
    const { componentFor } = page(pcl + 'instance/PclInstanceSections.vue', 'componentFor', { props });
    assert.equal(componentFor(uid), props.components[1]);
    props.components[1] = { name: label };
    assert.equal(componentFor(uid), props.components[1]);
    const calls = [], events = [], loaderState = {}, error = ref(''), installing = ref(false);
    const execute = async (op, params) => {
      calls.push([op,params]);
      if (op === 'component.versions') return { versions: [{ version:'fork-build' }] };
      return { finished:true, state:'succeeded', createdInstanceId:'new-id' };
    };
    const view = page(install, 'loaderCards versionEntries normalizeVersion isLoaderCompatible isLoaderDisabled toggleLoader selectLoader canInstall install', {
      props: { execute, busy:false }, loaderState, error, installing, nameError: ref(''), openLoader: ref(''),
      selectedLoader: ref(null), selectedVersion: ref({ version:minecraftVersion }), instanceName: ref(' U01 '),
      emit: (...args) => events.push(args), isTaskItemFinished: taskHelpers().isTaskItemFinished });
    const card = view.loaderCards.find(item => item.id === id);
    assert.equal(card?.uid, uid);
    await view.toggleLoader(card, true);
    assert.deepEqual(calls, [['component.versions',{ uid,minecraftVersion }]]);
    assert.equal(loaderState[id].error, '');
    view.selectLoader(card, loaderState[id].versions[0]);
    await view.install();
    assert.equal(error.value, '');
    assert.equal(installing.value, false);
    assert.deepEqual(calls.slice(1), [['neo.task.start', { operation:'instance.create', priority:'high',
      parameters:{ name:'U01',version:minecraftVersion,loader:id,loaderVersion:'fork-build' } }]]);
    assert.ok(events.some(([type,result]) => type === 'installed' && result.id === 'new-id'));
  });

  test(`PCL/HMCL3/Melody ${label}: browse override vs target-compatible version filters`, () => {
    const { downloadMinecraft, downloadLoader } = page(download, 'downloadMinecraft downloadLoader', { downloadTarget: ref(instance) });
    assert.equal(downloadMinecraft.value, minecraftVersion);
    assert.equal(downloadLoader.value, 'forge');
    const props = { instance:instance.id, kind:'mods', minecraftVersion:downloadMinecraft.value, loader:downloadLoader.value };
    const { params, versionParams } = page(dl + 'PclCatalogBrowser.vue', 'params versionParams', {
      props, gameVersion:ref('1.20.1'), loader:ref('fabric') });
    for (const provider of ['modrinth','curseforge']) {
      assert.deepEqual(params(provider), { provider,kind:'mods',minecraftVersion:'1.20.1',loaders:['fabric'] });
      assert.deepEqual(versionParams(provider), { provider,kind:'mods',minecraftVersion,loaders:['forge'] });
    }
    props.kind = 'resourcepacks';
    assert.deepEqual(versionParams('modrinth'), { provider:'modrinth',kind:'resourcepacks',minecraftVersion });
    assert.equal(instance.loaderType, id);
  });

  test(`Standalone resources ${label}: component fallback, provider alias, dedup, label and opt-out`, async () => {
    const props = { instanceId:instance.id,kind:'mods' }, instanceLoaders = ref([]), instanceLoaderLabel = ref('');
    const components = [{ id:'net.minecraft',version:minecraftVersion }, { uid:uid.toUpperCase() }, { id:uid }];
    const calls = [];
    const execute = async (op,p) => { calls.push([op,p]); return op === 'instance.info' ? {} : { components }; };
    const view = page(dl + 'PclResourceDownloadWindow.vue',
      'providerMeta providerSupportsMinecraftFilter providerLoaderFilters requestParams loadInstanceConstraints', {
        props, execute, instanceVersion:ref(''), instanceLoaders, instanceLoaderLabel,
        providerCatalog:ref([{ id:'mirror',platform:'modrinth' },{ id:'unfiltered',minecraftSearchFilter:false }]) });
    await view.loadInstanceConstraints();
    assert.deepEqual(calls, ['instance.info','instance.components.list'].map(op => [op,{ instance:instance.id }]));
    assert.deepEqual(instanceLoaders.value, [id]);
    assert.equal(instanceLoaderLabel.value, label);
    for (const provider of ['modrinth','curseforge','mirror']) {
      assert.deepEqual(view.requestParams(provider), { provider,kind:'mods',minecraftVersion,loaders:['forge'] });
    }
    assert.deepEqual(view.requestParams('unfiltered'), { provider:'unfiltered',kind:'mods' });
    assert.deepEqual(view.requestParams('custom').loaders, [id]);
    assert.deepEqual(instanceLoaders.value, [id]);
    instanceLoaders.value = [id,'forge','fabric'];
    assert.deepEqual(view.requestParams('curseforge').loaders, ['forge','fabric']);
    props.kind = 'shaderpacks';
    assert.deepEqual(view.requestParams('modrinth'), { provider:'modrinth',kind:'shaderpacks',minecraftVersion });
  });

  for (const provider of ['modrinth','curseforge']) {
    test(`[parity] Endfield ${label} ${provider}: constrain both mod search and version list`, async () => {
      const calls = [], props = { selected:instance, execute:async (...args) => { calls.push(args); return []; } };
      const view = page(efDownload, 'versionOf search selectProject', { props, mode:ref('resource'), kind:ref('mods'),
        provider:ref(provider), query:ref('fixture'), searching:ref(false), project:ref(null), versions:ref([]),
        version:ref(''), packName:ref(''), results:ref([]), emit() {} });
      await view.search();
      await view.selectProject({ projectId:'123',name:'fixture' });
      assert.deepEqual(calls.map(([op,p]) => [op,p.provider,p.minecraftVersion,p.loaders]),
        ['resource.search','resource.versions'].map(op => [op,provider,minecraftVersion,['forge']]));
    });
  }
}

for (const file of [efInstances, efDownload]) {
  test(`[parity] ${file}: both forks selectable with correct component UIDs`, () => {
    const { loaderOptions, loaderUid } = page(file, 'loaderOptions loaderUid');
    assert.deepEqual(forks.map(([id]) => [id,loaderOptions.some(option => option.value === id),loaderUid[id]]),
      forks.map(([id,uid]) => [id,true,uid]));
  });
}
test('[parity] Neo/XMCL create dialog: both forks selectable', () => {
  wired(xm + 'components/XmclAddInstanceDialog.vue', /<XmclAddConfigForm\b/);
  const file = xm + 'components/XmclAddConfigForm.vue';
  const options = read(file).match(/<q-select\b[^>]*v-model="form\.loader"[^>]*:options="([^"]+)"/);
  assert.ok(options, 'loader options binding not found');
  const { choices } = evaluate(file, `const choices = ${options[1]};`, ['choices']);
  assert.deepEqual(forks.map(([id]) => id).filter(id => !choices.includes(id)), [], 'Missing loader choices');
});
