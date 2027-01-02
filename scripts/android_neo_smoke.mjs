// Exercise the same Tauri command used by the NeoUI client in the local debug APK.
// Run with Node 22 and adb. Only connect to this package's WebView.
import { execFileSync } from 'node:child_process';
import { setTimeout as sleep } from 'node:timers/promises';
import assert from 'node:assert/strict';

const serial = process.argv[2];
const checkCatalog = process.argv.includes('--catalog');
if (!serial) throw new Error('Specify the test device serial');
const adb = (...args) => execFileSync('adb', ['-s', serial, ...args], { encoding: 'utf8' }).trim();
const name = 'org.lunalauncher.neo';
const pid = adb('shell', 'pidof', name);
assert.match(pid, /^\d+$/);
const port = adb('forward', 'tcp:0', 'localabstract:webview_devtools_remote_' + pid);
let socket;
try {
  const targets = await fetch('http://127.0.0.1:' + port + '/json/list').then(r => r.json());
  const page = targets.find(p => /^https?:\/\/tauri\.localhost\//.test(p.url));
  assert.ok(page, 'Local NeoUI WebView missing: ' + targets.map(p => p.url).join(', '));
  socket = new WebSocket(page.webSocketDebuggerUrl);
  await new Promise((resolve, reject) => {
    socket.onopen = resolve;
    socket.onerror = reject;
  });
  const result = new Promise((resolve, reject) => {
    socket.onmessage = ({ data }) => {
      const message = JSON.parse(data);
      if (message.id !== 1) return;
      if (message.error || message.result.exceptionDetails) reject(new Error(JSON.stringify(message)));
      else resolve(message.result.result.value);
    };
    socket.onclose = () => reject(new Error('WebView disconnected'));
  });
  socket.send(JSON.stringify({ id: 1, method: 'Runtime.evaluate', params: {
    expression: `(async () => {
      const execute = (operation, parameters = {}) => window.__TAURI__.core.invoke('launcher_request', {
        method: 'launcher/execute', parameters: { operation, parameters }
      });
      const [runtime, instances, accounts] = await Promise.all(
        ['runtime.info', 'instance.list', 'account.list'].map(operation => execute(operation))
      );
      const catalog = ${checkCatalog}
        ? await execute('component.versions', { uid: 'net.minecraft' }) : null;
      const menu = document.querySelector('.android-sections');
      const box = menu?.getBoundingClientRect();
      const nav = document.querySelector('.pcl-instance-page > .pcl-page-nav');
      return { versions: catalog?.data?.versions?.length,
               sections: box && { hit: menu.contains(document.elementFromPoint(box.x+box.width/2,box.y+box.height/2)),
                                  menuWidth: box.width, sidebarWidth: nav?.offsetWidth },
               runtime: runtime.ok && runtime.data.headless && runtime.data.dataRoot.endsWith('/files/luna'),
               developer: runtime.data?.developerBuild,
               restrictedName: runtime.data?.restrictedOfflineName,
               instances: instances.ok && Array.isArray(instances.data),
               accounts: accounts.ok && Array.isArray(accounts.data),
               width: innerWidth, height: innerHeight, overflow: document.documentElement.scrollWidth - innerWidth,
               content: document.getElementById('q-app')?.childElementCount || 0 };
    })()`,
    awaitPromise: true, returnByValue: true,
  }}));
  const values = await Promise.race([result, sleep(40000, undefined, { ref: false }).then(() => {
    throw new Error('Timed out waiting for the Qt service');
  })]);
  console.log(values);
  for (const key of ['runtime', 'instances', 'accounts']) assert.equal(values[key], true, key);
  const offlineTest = process.argv.includes('--offline-test');
  assert.equal(values.developer, offlineTest, 'Unexpected Android developer build mode');
  assert.equal(values.restrictedName, offlineTest ? 'DeveloperOnly' : '', 'Unexpected developer profile');
  if (checkCatalog) assert.ok(values.versions > 0, 'No Minecraft versions returned');
  assert.equal(values.overflow, 0, 'Document wider than WebView');
  assert.ok(values.content, 'Vue has not mounted');
  if (process.argv.includes('--sections')) {
    assert.ok(values.sections, 'Open the PCL instance overview first');
    const compact = values.width < 760 || values.height < 520;
    if (compact) assert.ok(values.sections.hit, 'Another control covers the section menu');
    assert.equal(values.sections.menuWidth > 0, compact);
    assert.equal(values.sections.sidebarWidth > 0, !compact);
  }
} finally {
  socket?.close();
  adb('forward', '--remove', 'tcp:' + port);
}
