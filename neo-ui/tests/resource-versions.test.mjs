// node --test tests/resource-versions.test.mjs (Node 22.13+). No browser or native launcher.
import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { stripTypeScriptTypes } from 'node:module';
import { computed, reactive, ref, watch } from 'vue';

const read = name => readFileSync(new URL(`../src/themes/pcl/pages/download/${name}`, import.meta.url), 'utf8').replaceAll('\r\n','\n');
const helpers = stripTypeScriptTypes(read('resourceVersions.ts')).replace(/^export /gm, '');
const standalone = read('PclResourceDownloadWindow.vue');
const catalog = read('PclCatalogBrowser.vue');
function section(source, start, end) {
  const a = source.indexOf(start), b = source.indexOf(end, a + 1);
  assert.ok(a >= 0 && b > a, `missing ${start} ... ${end}`);
  return source.slice(a,b);
}
// Exercise the actual handlers with Vue proxies and controlled, out-of-order API replies.
function harness(code, state, exposed) {
  const requests = [];
  function execute(op, params) {
    const { promise, resolve, reject } = Promise.withResolvers();
    requests.push({ op, params, resolve, reject });
    return promise;
  }
  const env = { reactive, ref, watch, computed, execute, t:key=>key, provider:ref('curseforge'), error:ref(''),
    props:{ kind:'mods',instance:'fixture',execute }, ...state };
  const run = Function(...Object.keys(env), `${helpers}\n${stripTypeScriptTypes(code)}\nreturn {${exposed}}`);
  return { ...env, requests, ...run(...Object.values(env)) };
}
function windowPage() {
  const code = [section(standalone,'const selected = reactive','const kindLabel ='),
    section(standalone,'function projectKey(', 'async function loadProviders('),
    section(standalone,'function clearSelected()', 'async function changeProvider('),
    section(standalone,'function versionsFor(', 'async function confirmDownload('),
    section(standalone,'async function openDetails(', 'const detailBody =')].join('\n');
  const page = harness(`const selectedList = computed(() => Object.values(selected));\n${code}`, {
    providerCatalog:ref([]),includeOptional:ref(false),
  }, 'selected,detail,detailOpen,detailLoading,detailVersions,openDetails,toggleProject,clearSelected,prepareDownload,confirmOpen,confirmEntries,instanceVersion,instanceLoaders');
  page.instanceVersion.value = '1.12.2'; page.instanceLoaders.value = ['cleanroom'];
  return page;
}
function browser() {
  const code = [section(catalog,'let selectionGeneration =', '// The selected instance'),
    section(catalog,'function normalize(v:', 'function scrollCatalogToTop('),
    section(catalog,'function favoriteKey(', 'function readFavorites('),
    section(catalog,'async function select(item:', 'function prepareBatchDownload(')].join('\n');
  return harness(code, {
    selectedProjects:reactive({}), project:ref(null), version:ref(''), versions:ref([]), browseBusy:ref(false),
    detailLoading:ref(false), gameVersion:ref(''), loader:ref(''), projectTab:ref(''), favorite:ref(false),
    instanceName:ref(''), privateCode:ref(''), readFavorites:()=>[],
  }, 'select,toggleSelected');
}
const a = { projectId:'42',provider:'curseforge',name:'ModularUI' };
const b = { ...a,provider:'modrinth',name:'Different project' };
const rows = [{ versionId:'new',name:'New' }, { id:'old',name:'Older' }];

test('detail requests filtered versions immediately, without selecting; checkbox and prepare share one request', async () => {
  const p = windowPage();
  const opening = p.openDetails(a);
  assert.deepEqual(p.requests.map(r => r.op), ['resource.versions','resource.project']);
  assert.deepEqual(p.requests[0].params, { kind:'mods',provider:'curseforge',projectId:'42',minecraftVersion:'1.12.2',loaders:['forge'] });
  assert.deepEqual(Object.keys(p.selected), []);
  const checking = p.toggleProject(a,true), preparing = p.prepareDownload();
  assert.equal(p.requests.length,2);
  p.requests[0].resolve({ versions:[{},...rows] });
  await Promise.all([checking,preparing]);
  assert.equal(p.detailLoading.value,true);
  assert.equal(p.confirmEntries.value[0].versionId,'new');
  assert.equal(p.selected['curseforge:42'],p.detailVersions.value);
  p.requests[1].reject(new Error('detail unavailable')); await opening;
  assert.equal(p.detailVersions.value.versionOptions.length,2);
});

test('manual version survives check/uncheck, refresh and preparation, falls back only when removed', async () => {
  const p = windowPage();
  const first = p.openDetails(a);
  p.requests[0].resolve(rows); p.requests[1].resolve({}); await first; await p.detailVersions.value.versionRequest;
  await p.toggleProject(a,true); await p.toggleProject(a,false);
  const refresh = p.openDetails(a);
  p.detailVersions.value.versionId = 'old';
  p.requests[2].resolve(rows); p.requests[3].resolve({}); await refresh; await p.toggleProject(a,true);
  await p.prepareDownload(); assert.equal(p.confirmEntries.value[0].versionId,'old');
  const removal = p.openDetails(a);
  p.requests[4].resolve([rows[0]]); p.requests[5].resolve({}); await removal; await p.detailVersions.value.versionRequest;
  assert.equal(p.selected['curseforge:42'].versionId,'new');
});

test('late details and versions cannot cross providers or restore a cleared selection', async () => {
  const p = windowPage();
  const old = p.openDetails(a), check = p.toggleProject(a,true), pending = p.prepareDownload();
  p.clearSelected();
  const current = p.openDetails(b);
  p.requests[2].resolve([{ id:'mr' }]); p.requests[3].resolve({ name:'B' }); await current;
  p.requests[0].resolve(rows); p.requests[1].resolve({ name:'A' }); await Promise.all([old,check,pending]);
  assert.equal(p.detail.value.name,'B'); assert.equal(p.detailVersions.value.versionId,'mr');
  assert.equal(p.confirmOpen.value,false); assert.deepEqual(Object.keys(p.selected),[]);
});

test('version error and empty response can retry; unchecked pending rows stay unchecked', async () => {
  const p = windowPage();
  const failed = p.toggleProject(a,true); p.requests[0].reject(new Error('offline')); await failed;
  const entry = p.selected['curseforge:42']; assert.equal(entry.versionError,'offline');
  const empty = p.prepareDownload(); p.requests[1].resolve([]); await empty;
  assert.equal(p.confirmOpen.value,false); assert.equal(entry.versionError,'pcl.resourceDownload.noVersions');
  const retry = p.prepareDownload(); await p.toggleProject(a,false); p.requests[2].resolve(rows); await retry;
  assert.equal(p.confirmOpen.value,false); assert.deepEqual(Object.keys(p.selected),[]);
});

test('inline catalog: concurrent checkbox uses Vue reactive entry, manual selection survives slow metadata and refresh', async () => {
  const p = browser();
  const opening = p.select(a), checking = p.toggleSelected(a,true);
  assert.deepEqual(p.requests.map(r=>r.op),['resource.versions','resource.project']);
  p.requests[0].resolve(rows); await checking;
  assert.equal(p.selectedProjects['42'].loadingVersions,false);
  assert.equal(p.selectedProjects['42'].versionOptions.length,2);
  p.version.value='old'; p.requests[1].reject(new Error('offline')); await opening;
  assert.equal(p.selectedProjects['42'].versionId,'old');
  const refresh = p.select(a,true); p.requests[2].resolve(rows); p.requests[3].resolve(a); await refresh;
  assert.equal(p.version.value,'old');
});

test('inline catalog ignores late success and failure for an earlier project', async () => {
  const p = browser();
  const old = p.select(a), current = p.select(b);
  p.requests[2].resolve([{ id:'mr' }]); p.requests[3].resolve(b); await current;
  p.requests[0].resolve(rows); p.requests[1].reject(new Error('stale')); await old;
  assert.equal(p.version.value,'mr'); assert.equal(p.project.value.provider,'modrinth'); assert.equal(p.error.value,'');
});

test('same provider refresh restores a valid choice, not the checkbox; no carry to another source', async () => {
  const p = windowPage();
  const checked = p.toggleProject(a,true); p.requests[0].resolve(rows); await checked;
  p.selected['curseforge:42'].versionId = 'old'; p.clearSelected();
  const open = p.openDetails(a); p.requests[1].resolve(rows); p.requests[2].resolve(a);
  await open; await p.detailVersions.value.versionRequest;
  assert.equal(p.detailVersions.value.versionId,'old'); assert.deepEqual(Object.keys(p.selected),[]);
  const other = p.openDetails(b); p.requests[3].resolve(rows); p.requests[4].resolve(b);
  await other; await p.detailVersions.value.versionRequest;
  assert.equal(p.detailVersions.value.versionId,'new');
});

test('changing the chosen version while resolving dependencies invalidates the old confirmation', async () => {
  const p = windowPage();
  const checked = p.toggleProject(a,true);
  p.requests[0].resolve([{...rows[0],dependencies:[{type:'required',projectId:'dep',versionId:'v'}]},rows[1]]); await checked;
  const preparing = p.prepareDownload(); await new Promise(setImmediate);
  assert.equal(p.requests[1].params.projectId,'dep');
  p.selected['curseforge:42'].versionId = 'old';
  p.requests[1].resolve([]); await preparing;
  assert.equal(p.confirmOpen.value,false);
  await p.prepareDownload(); assert.equal(p.confirmEntries.value[0].versionId,'old');
});

test('modpack operations remain serial under the exclusive launcher busy gate', async () => {
  const p = browser(); p.props.packs = true;
  const opening = p.select(a);
  assert.deepEqual(p.requests.map(r=>r.op),['modpack.project']);
  p.requests[0].resolve(a); await new Promise(setImmediate);
  assert.equal(p.requests[1].op,'modpack.versions');
  p.requests[1].resolve(rows); await opening; assert.equal(p.version.value,'new');
});
