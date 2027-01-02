// SPDX-License-Identifier: MPL-2.0
// Node 22+, ADB, Luna Neo debug APK with an active local consent session.
import { connect } from 'node:net';
import { createInterface } from 'node:readline';
import { once } from 'node:events';
import { execFileSync } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
import assert from 'node:assert/strict';

const [serial, command, ...args] = process.argv.slice(2);
const app = 'org.lunalauncher.neo';
const renderers = ['inherit','gl4es','krypton','mobileglues','mobileglues-angle','angle','vgpu','zink'];
const usage = `node scripts/android_remote.mjs SERIAL COMMAND [args...]
agent INSTANCE | state INSTANCE | frame INSTANCE [label] | video INSTANCE [fps] | audio INSTANCE
launcher-list [PATH] | launcher-stat PATH | launcher-read PATH | launcher-download PATH LOCAL
stdout INSTANCE | stderr INSTANCE | stdin INSTANCE TEXT
upload INSTANCE LOCAL PATH | download INSTANCE PATH LOCAL
click INSTANCE X Y | look INSTANCE DX DY | keys INSTANCE CODE[,CODE...] ms
catalog [prefix] | call OPERATION [JSON] | request METHOD [JSON]
JSON may be an object, @file.json or - for stdin
open | status | renderer INSTANCE ${renderers.join('|')}
launch INSTANCE [demo|offline] | task TASK_ID | wait-exit [seconds]
wait INSTANCE atlas|world|saved [seconds] | logs INSTANCE | shot [label]
tap X Y | swipe X1 Y1 X2 Y2 ms | key ESCAPE|F3|BACK|...
button GLFW_CODE ms | pad INDEX ms | stick INDEX X Y ms
sleep ms | run FILE.json`;
if (!command || serial === '--help') {
  console.log(usage);
  process.exit(serial === '--help' ? 0 : 2);
}

const output = join('android/build/remote', serial.replace(/[^a-z0-9_-]/gi,'_'),
  new Date().toISOString().replace(/[:.]/g,'-') + '-' + process.pid);
function record(file, data) {
  mkdirSync(output, { recursive: true });
  const path = join(output, file);
  writeFileSync(path, data, { flag: 'wx' });
  return path;
}
const adb = (...argv) => execFileSync('adb', ['-s', serial, ...argv], {
  timeout: 45000, maxBuffer: 32 << 20, stdio: ['ignore','pipe','pipe']
});
const shell = (...argv) => adb('shell', ...argv).toString().trim();
function pid(game = false) {
  const id = shell('pidof ' + app + (game ? ':game' : '') + ' || true');
  assert(/^\d*$/.test(id), 'Ambiguous process');
  return id;
}
function focus(game = false) {
  const line = shell('dumpsys','window').split('\n').find(s => s.includes('mCurrentFocus='));
  assert(line?.includes(app + '/') && (!game || line.includes('GameActivity')),
    'Luna ' + (game ? 'game ' : '') + 'is not focused');
}
async function until(seconds, check) {
  const deadline = Date.now() + seconds * 1000;
  do {
    await authorized();
    const result = await check();
    if (result) return result;
    await sleep(900);
  } while (Date.now() < deadline);
  throw Error('Timed out after ' + seconds + 's');
}

// Only evaluate the fixed adapters below in the specified app process.
async function web(game, adapter, ...params) {
  const id = pid(game);
  assert(id, 'Process missing. Open Luna or start the game first.');
  const port = adb('forward','tcp:0','localabstract:webview_devtools_remote_' + id).toString().trim();
  assert(/^\d+$/.test(port));
  let socket;
  try {
    const pages = await fetch('http://127.0.0.1:' + port + '/json/list',
      {signal: AbortSignal.timeout(4000)}).then(r => r.json());
    const page = pages.find(p => game ? ['about:blank','https://controls.invalid/'].includes(p.url)
      : /^https?:\/\/tauri\.localhost\//.test(p.url));
    assert(page, 'Debug WebView unavailable');
    const url = new URL(page.webSocketDebuggerUrl);
    assert(url.protocol === 'ws:' && url.hostname === '127.0.0.1' && url.port === port);
    socket = new WebSocket(url);
    return await new Promise((resolve, reject) => {
      const timer = setTimeout(() => reject(Error('WebView timeout; check operation state before retrying')),
        adapter === request ? 180000 : 25000);
      timer.unref();
      socket.onclose = () => { clearTimeout(timer); reject(Error('WebView disconnected')); };
      socket.onerror = () => reject(Error('WebView unavailable'));
      socket.onopen = () => socket.send(JSON.stringify({ id: 1, method:'Runtime.evaluate', params:{
        expression:'(' + adapter.toString() + ')(...JSON.parse(' + JSON.stringify(JSON.stringify(params)) + '))',
        awaitPromise:true, returnByValue:true
      }}));
      socket.onmessage = ({data}) => {
        const msg = JSON.parse(data);
        if (msg.id !== 1) return;
        const error = msg.error?.message || msg.result?.exceptionDetails?.exception?.description;
        if (error || msg.result?.exceptionDetails) reject(Error(error || 'WebView command failed'));
        else resolve(msg.result.result.value);
      };
    });
  } finally {
    socket?.close();
    adb('forward','--remove','tcp:' + port);
  }
}

// Keep the same method and parameter envelope as NeoUI. Never replay writes.
async function request(method, parameters) {
  return window.__TAURI__.core.invoke('launcher_request', {method, parameters});
}

function parameters(raw = {}) {
  if (typeof raw === 'string') {
    const source = raw === '-' ? readFileSync(0,'utf8') :
      raw.startsWith('@') ? readFileSync(raw.slice(1),'utf8') : raw;
    raw = JSON.parse(source.replace(/^\uFEFF/,''));
  }
  assert(raw && typeof raw === 'object' && !Array.isArray(raw),'Expected a JSON object');
  return raw;
}

async function launcher(action, id, value) {
  const invoke = window.__TAURI__.core.invoke;
  const call = async (operation, parameters = {}) => {
    const r = await invoke('launcher_request',{method:'launcher/execute',parameters:{operation,parameters}});
    if (!r.ok) throw Error(r.error?.message || operation + ' failed');
    return r.data;
  };
  if (action === 'task') {
    const {taskId, state, finished, pid, operation} = await call('neo.task.status',{taskId:id});
    return {taskId, state, finished, pid, operation};
  }
  const list = await call('instance.list');
  const prefs = await invoke('get_neo_ui_preferences');
  const key = i => 'android.game.instance.' + (i.uuid || i.id);
  const global = prefs['android.game']?.renderer || 'gl4es';
  if (action === 'status') {
    const runtime = await call('runtime.info');
    return {global, offlineTest:!!runtime.restrictedOfflineName, instances:list.map(i => ({
      id:i.id, version:i.minecraftVersion, running:i.running, renderer:prefs[key(i)]?.renderer || 'inherit'
    }))};
  }
  const instance = list.find(i => i.id === id);
  if (!instance) throw Error('Unknown instance ID');
  if (action === 'resolve') {
    if (!instance.running) throw Error('Instance is not running');
    return {uuid:instance.uuid || instance.id};
  }
  if (action === 'renderer') {
    const k = key(instance);
    const settings = {...prefs[k], renderer:value};
    await invoke('set_neo_ui_preferences',{preferences:{[k]:settings}});
    if ((await invoke('get_neo_ui_preferences'))[k]?.renderer !== value) throw Error('Setting not saved');
    return {id,renderer:value};
  }
  const parameters = {instance:id,mode:value,offlineName:'Player'};
  if (value === 'offline') {
    const runtime = await call('runtime.info');
    if (!runtime.developerBuild || !runtime.restrictedOfflineName) throw Error('Requires offline-test APK');
    parameters.offlineName = runtime.restrictedOfflineName;
  }
  const {taskId} = await call('neo.task.start',{operation:'instance.launch',priority:'high',parameters});
  if (!taskId) throw Error('Missing launch task');
  return {id,taskId};
}

// The phone creates this endpoint only after native consent. No CLI enable command.
const denied = 'Remote control disabled or unavailable. Enable it in Android game settings on the phone.';
async function remote(req, consume) {
  const port = adb('forward','tcp:0','localabstract:' + app + '.control').toString().trim();
  assert(/^\d+$/.test(port));
  const connection = connect({host:'127.0.0.1',port:Number(port)});
  const interrupt = () => connection.destroy();
  process.once('SIGINT',interrupt);
  let header;
  try {
    connection.setTimeout(req.op === 'check' ? 4000 : 20000, () => connection.destroy(Error('Remote timeout')));
    connection.write(JSON.stringify(req)+'\n');
    let buffer = Buffer.alloc(0);
    for await (let chunk of connection) {
      if (!header) {
        buffer = Buffer.concat([buffer,chunk]);
        const end = buffer.indexOf(10);
        if (end < 0) {
          assert(buffer.length <= 32768,'Missing remote header');
          continue;
        }
        header = JSON.parse(buffer.subarray(0,end).toString());
        if (header.error) throw Error(header.error);
        chunk = buffer.subarray(end+1);
      }
      if (consume && chunk.length) await consume(chunk);
    }
    assert(header,req.op === 'check' ? denied : 'Game command unavailable. Launch the game after enabling remote control.');
    return header;
  } catch (e) {
    if (req.op === 'check') throw Error(denied);
    throw e;
  } finally {
    process.off('SIGINT',interrupt);
    connection.destroy();
    adb('forward','--remove','tcp:'+port);
  }
}

async function authorized() {
  const session = await remote({op:'check'});
  assert(session.enabled && String(session.pid) === pid(),denied);
}

let pinned;
async function gameCommand(op, id, data = {}, consume) {
  if (pinned) {
    assert.equal(id,pinned.id);
    return remote({...data,op,instance:pinned.instance,pid:pinned.pid},consume);
  }
  const current = pid(true);
  assert(current && (!gamePid || current === gamePid),'Game missing or changed');
  const {uuid} = await web(false,launcher,'resolve',id);
  return remote({...data,op,instance:uuid,pid:Number(current)},consume);
}

async function pipeStream(op,id,fps) {
  let pending = '';
  const write = async data => {
    if (!process.stdout.write(data)) await once(process.stdout,'drain');
  };
  const result = await gameCommand(op,id,{fps},async chunk => {
    if (op === 'video' || op === 'audio') return write(chunk);
    pending += chunk.toString('ascii');
    const lines = pending.split('\n');
    pending = lines.pop();
    for (const line of lines) {
      const {bytes} = JSON.parse(line);
      if (bytes) await write(Buffer.from(bytes,'base64'));
    }
  });
  return result;
}

async function gameFrame(id,label,index) {
  assert(/^[a-zA-Z0-9_-]+$/.test(label),'Invalid frame label');
  const chunks = [];
  const state = await gameCommand('frame',id,{},chunk => chunks.push(chunk));
  const image = Buffer.concat(chunks);
  assert(image.length > 20 && image.readUInt16BE() === 0xffd8 &&
    image.readUInt16BE(image.length-2) === 0xffd9,'Game frame unavailable');
  return {...state,mime:'image/jpeg',path:record(index+'-'+label+'.jpg',image)};
}
function number(raw, min, max, integer = true) {
  const n = Number(raw);
  assert(String(raw).trim() && Number.isFinite(n) && (!integer || Number.isInteger(n)) &&
    n >= min && n <= max, 'Expected number from ' + min + ' to ' + max);
  return n;
}
function gameLog(id) {
  assert(id && !/[\/\\\0\r\n]/.test(id) && id !== '.' && id !== '..', 'Invalid instance folder');
  const path = "files/luna/instances/" + id + "/minecraft/luna-game.log";
  return shell("run-as " + app + " tail -1500 '" + path.replaceAll("'", "'\\''") + "'");
}
const markers = {atlas:'mob_effects.png-atlas',world:' joined the game',saved:'All chunks are saved'};
function launchRecord() {
  const log = shell('run-as',app,'tail','-3000','files/luna/logs/LunaLauncher-0.log');
  const match = [...log.matchAll(/Task "LaunchTask\([^\n]*?ID: ([\da-f-]+)\)" (starting|succeeded|failed|aborted)/gi)].at(-1);
  return match && {launchId:match[1],state:match[2]};
}
let task, instance, gamePid, launchId;
import {transfer,launcherFile} from '../android/pc/wire.mjs';

async function step([op,...a], index) {
  const [id, value] = a;
  const count = n => assert.equal(a.length,n,'Wrong arguments for ' + op);
  if (!pinned) await authorized();
  switch (op) {
    case 'launcher-list':
    case 'launcher-stat':
    case 'launcher-read':
    case 'launcher-download': {
      if (op !== 'launcher-list' || a.length) count(op === 'launcher-download' ? 2 : 1);
      const port = adb('forward','tcp:0','localabstract:' + app + '.control').toString().trim();
      try {
        if (op === 'launcher-download') return await transfer(port,'download','',id,value);
        return await launcherFile(port,op.slice('launcher-'.length),id ?? '.');
      } finally { adb('forward','--remove','tcp:'+port); }
    }
    case 'upload':
    case 'download': {
      count(3);
      const port = adb('forward','tcp:0','localabstract:' + app + '.control').toString().trim();
      try {
        return await transfer(port,op,id,...(op==='upload'?[a[2],value]:[value,a[2]]));
      } finally { adb('forward','--remove','tcp:'+port); }
    }
    case 'state':
      count(1);
      return gameCommand(op,id);
    case 'frame':
      return gameFrame(id,value ?? 'frame',index);
    case 'audio':
    case 'video':
    case 'stdout':
    case 'stderr':
      assert(command !== 'run','Use a separate process for raw streams');
      return pipeStream(op,id,number(value ?? 8,1,15));
    case 'stdin': {
      count(2);
      const input = Buffer.from(value);
      assert(input.length && input.length <= 4096,'Send 1 to 4096 bytes');
      return gameCommand(op,id,{bytes:input.toString('base64')});
    }
    case 'click':
    case 'look': {
      count(3);
      const range = op === 'click' ? [0,1] : [-4096,4096];
      return gameCommand('action',id,{type:op,x:number(value,...range,false),
        y:number(a[2],...range,false),ms:op === 'click' ? 100 : 1});
    }
    case 'keys': {
      count(3);
      const keys = value.split(',').map(v => number(v,-3,348));
      assert(keys.length <= 16 && keys.every(k => k < 0 || k >= 32),'Invalid key combination');
      return gameCommand('action',id,{type:'keys',keys,ms:number(a[2],1,10000)});
    }
    case 'catalog': {
      assert(a.length <= 1,usage);
      const catalog = await web(false,request,'launcher/catalog',{});
      if (id) catalog.operations = catalog.operations.filter(entry => entry.name.startsWith(id));
      return catalog;
    }
    case 'call':
    case 'request': {
      assert(id && a.length <= 2,usage);
      const input = parameters(value);
      return op === 'call'
        ? web(false,request,'launcher/execute',{operation:id, parameters:input})
        : web(false,request,id,input);
    }
    case 'open':
      assert(!pid(true),'Game already running');
      shell('am','start','-W','-n',app+'/.MainActivity');
      return until(30, () => web(false,launcher,'status').catch(() => null));
    case 'status':
      return {...await web(false,launcher,'status'),gamePid:pid(true) || null};
    case 'renderer':
      count(2);
      assert(renderers.includes(value),'Unknown renderer');
      assert(!pid(true),'Quit the game before changing renderer');
      return web(false,launcher,op,id,value);
    case 'launch': {
      assert(id && a.length <= 2 && ['offline','demo'].includes(value ?? 'demo'),usage);
      assert(!pid(true),'Game already running');
      focus();
      const previous = launchRecord()?.launchId;
      const result = await web(false,launcher,op,id,value ?? 'demo');
      task = result.taskId;
      instance = id;
      gamePid = await until(60, async () => {
        const current = pid(true);
        const record = launchRecord();
        if (record && record.launchId !== previous) {
          launchId = record.launchId;
          if (record.state !== 'starting') throw Error('Game ended during launch: ' + record.state);
        }
        if (!current) {
          const t = await web(false,launcher,'task',task);
          if (t.finished && t.state !== 'succeeded') throw Error('Launch request ' + t.state);
        }
        // The Android process appears before GameActivity accepts game.sock.
        if (!current || !launchId) return false;
        const state = await web(false,launcher,'status');
        return state.instances.some(i => i.id === id && i.running) && current;
      });
      return {...result,gamePid,launchId};
    }
    case 'task':
      assert(id || task,'Supply a task ID or launch first');
      return web(false,launcher,'task',id || task);
    case 'wait-exit': {
      const target = launchId || launchRecord()?.launchId;
      assert(target,'No launch record');
      return until(number(id ?? 120,1,3600), () => {
        const t = launchRecord();
        assert.equal(t?.launchId,target,'Launch changed or log rotated');
        if (t.state === 'starting' || pid(true)) return false;
        assert.equal(t.state,'succeeded','Game ended with ' + t.state);
        instance = gamePid = launchId = undefined;
        return t;
      });
    }
    case 'wait': {
      assert(Object.hasOwn(markers,value),'Unknown game milestone');
      const current = gamePid || pid(true);
      assert(current && (!instance || instance === id),'No matching game');
      const state = await web(false,launcher,'status');
      assert(state.instances.some(i => i.id === id && i.running),'Instance is not running');
      // The game endpoint is created only after the current process truncates
      // its own log. A matching handshake also works after logcat rotation.
      let ready = false;
      return until(number(a[2] ?? 150,1,3600), async () => {
        assert.equal(pid(true),current,'Game exited or changed');
        if (!ready) {
          const session = await gameCommand('state',id).catch(() => null);
          if (!session || String(session.pid) !== current) return false;
          ready = true;
        }
        return gameLog(id).includes(markers[value]) && {id,milestone:value,gamePid:current};
      });
    }
    case 'logs':
      return record(index+'-game.log',gameLog(id));
    case 'shot': {
      const label = id ?? 'screen';
      assert(/^[a-zA-Z0-9_-]+$/.test(label),'Invalid screenshot label');
      focus();
      const png = adb('exec-out','screencap','-p');
      assert.equal(png.readUInt32BE(),0x89504e47);
      return record(index+'-'+label+'.png',png);
    }
    case 'tap':
    case 'swipe': {
      count(op === 'tap' ? 2 : 5);
      const points = a.map((v,i) => String(number(v,i === 4 ? 1 : 0,i === 4 ? 10000 : 32767)));
      focus();
      shell('input',op,...points);
      return {sent:op};
    }
    case 'key':
      count(1);
      assert(/^(BACK|ESCAPE|ENTER|SPACE|TAB|[A-Z0-9]|F([1-9]|1[0-2])|DPAD_(UP|DOWN|LEFT|RIGHT|CENTER))$/.test(id),'Invalid key');
      focus();
      shell('input','keyboard','keyevent','KEYCODE_'+id);
      return {sent:id};
    case 'button':
    case 'pad':
    case 'stick': {
      const stick = op === 'stick';
      count(stick ? 4 : 2);
      const code = number(id,op === 'button' ? -3 : 0,stick ? 1 : op === 'button' ? 348 : 16);
      assert(op !== 'button' || code < 0 || code >= 32,'Invalid GLFW key');
      focus(true);
      const state = await web(false,launcher,'status');
      const active = state.instances.filter(i => i.running);
      assert(active.length === 1,'Expected one active game');
      return gameCommand('action',active[0].id,{type:op === 'button' ? 'keys' : op,keys:[code],
        index:code,x:stick ? number(value,-1,1,false) : 0,
        y:stick ? number(a[2],-1,1,false) : 0,ms:number(a.at(-1),1,10000)});
    }
    case 'sleep':
      count(1);
      await sleep(number(id,1,600000));
      return {ms:Number(id)};
    default: throw Error(usage);
  }
}

// Long-lived JSONL for an agent. Pin one game process; never follow a relaunch.
async function agent(id) {
  assert(id,'Supply an instance ID');
  await authorized();
  gamePid = pid(true);
  const initial = await gameCommand('state',id);
  pinned = {id,instance:initial.instance,pid:initial.pid};
  console.log(JSON.stringify({ready:true,state:initial}));
  let seq = 0;
  for await (const line of createInterface({input:process.stdin,crlfDelay:Infinity})) {
    ++seq;
    try {
      const msg = JSON.parse(line);
      assert(msg && typeof msg === 'object' && !Array.isArray(msg),'Expected a JSON object');
      const op = msg.op;
      const a = msg.args ?? [];
      assert(Array.isArray(a) && a.every(v => typeof v === 'string' || typeof v === 'number'),'Invalid args');
      assert(['click','look','keys','pad','stick','stdin','state','frame'].includes(op),'Unsupported agent action');

      const args = a.map(String);
      let result;
      if (op === 'pad' || op === 'stick') {
        const stick = op === 'stick';
        assert(args.length === (stick ? 4 : 2),'Invalid controller arguments');
        result = await gameCommand('action',id,{type:op,index:number(args[0],0,stick ? 1 : 16),
          x:stick ? number(args[1],-1,1,false) : 0, y:stick ? number(args[2],-1,1,false) : 0,
          ms:number(args.at(-1),1,10000)});
      } else result = await step([op,id,...args],seq);
      let frame;
      if (msg.observe && op !== 'frame') {
        await sleep(number(msg.delay ?? 200,0,10000));
        frame = await gameFrame(id,'after',seq);
      }
      console.log(JSON.stringify({seq,result,frame}));
    } catch (e) {
      console.log(JSON.stringify({seq,error:e.message}));
      if (e.message === denied || pid(true) !== gamePid) break;
    }
  }
}

let index = 0;
try {
  if (command === 'agent') {
    await agent(args[0]);
    process.exit(0);
  }
  const steps = command === 'run' ? JSON.parse(readFileSync(args[0],'utf8').replace(/^\uFEFF/,'')) : [[command,...args]];
  assert(Array.isArray(steps) && steps.length && steps.every(s => Array.isArray(s) && s.length &&
    s.every((v,i) => typeof v === 'string' || typeof v === 'number' ||
      (i === 2 && ['call','request'].includes(s[0]) && v && typeof v === 'object' && !Array.isArray(v)))),
    'Expected a JSON array of command arrays');
  for (const s of steps) {
    const result = await step(s.map(v => typeof v === 'object' ? v : String(v)), ++index);
    if (!['audio','video','stdout','stderr'].includes(command)) console.log(JSON.stringify({index,command:s[0],result}));
    if (['call','request'].includes(s[0]) && result?.ok === false) {
      process.exitCode = 1;
      break;
    }
  }
} catch (error) {
  const evidence = {};
  if (command === 'run') {
    try { evidence.screen = await step(['shot','failure'],index); } catch {}
    if (instance && gamePid) try { await authorized(); evidence.log = record(index+'-failure.log',gameLog(instance)); } catch {}
  }
  console.error(JSON.stringify({index,error:error.message,task,gamePid,...evidence}));
  process.exitCode = 1;
}
