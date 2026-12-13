// Node 22.22+. Load the actual client, task helper and task-center hooks without building Vue.
import { strict as assert } from 'node:assert';
import { stripTypeScriptTypes } from 'node:module';
import { readFileSync, cpSync, mkdtempSync, rmSync, mkdirSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { spawn } from 'node:child_process';
import { once } from 'node:events';
import { createInterface } from 'node:readline';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { setImmediate as tick, setTimeout as sleep } from 'node:timers/promises';
const root = fileURLToPath(new URL('../../', import.meta.url));
const sha = x => createHash('sha256').update(x).digest('hex');
const ok = data => ({ok:true,data});
const task = (state, taskId='t') => ({state,taskId,finished:state==='succeeded'});
const event = (sequence, state) => ({sequence,kind:'task.snapshot',task:task(state)});
const batch = (id,...events) => ({subscriptionId:id,events,nextCursor:events.at(-1)?.sequence || 0});
function sources(dir) {
  const read = file => readFileSync(join(dir,'neo-ui/src',file),'utf8');
  const core = read('client/core.ts');
  const helper = read('themes/pcl/composables/useTaskEvents.ts');
  const page = read('themes/pcl/components/PclTaskCenter.vue');
  console.log('source sha256 (core + helper + page)', sha(core+helper+page));
  const js = code => stripTypeScriptTypes(code.replace(/^import .*;$/gm,'').replace(/^export /gm,''));
  const factory = new Function('formatError','setTimeout','clearTimeout',js(core.slice(core.indexOf('type QueueEntry'))) + '\nreturn createLunaClient;');
  const api = new Function('launcher','i18n',js(helper)+'\nreturn {subscribeTaskSnapshots,waitForTask};');
  const hooks = page.slice(page.indexOf('let unsubscribeTaskSnapshots'),page.indexOf('const activeDownloadCount')) +
    page.slice(page.indexOf('watch(() => props.modelValue'),page.indexOf('</script>'));
  const setup = new Function('subscribeTaskSnapshots','props','isTaskItemFinished',js(`
    let mount,unmount; const onMounted=f=>mount=f,onUnmounted=f=>unmount=f,watch=()=>{};
    const tasks={value:[]}, loading={value:false};\n${hooks}`) + "\nreturn {mount,unmount,tasks,load,applyTaskEvent};");
  return (transport, execute, clock=globalThis) => {
    const create = factory(String,clock.setTimeout,clock.clearTimeout);
    const client = create({transport});
    const methods = api(client,{global:{t:key=>key}});
    const center = setup(methods.subscribeTaskSnapshots,{modelValue:true,execute},t=>t.finished);
    return {...methods,center};
  };
}
async function simulated(make, old) {
  // A bare-ID adapter bypasses the baseline envelope bug to isolate ordering bugs.
  let stream, statusEvent, polls=0, released=0, listeners=0;
  const status = Promise.withResolvers(), list = Promise.withResolvers();
  const history = [event(1,'queued'),event(2,'running'),event(3,'succeeded')];
  const transport = {
    async listen(name, fn) {
      if(name==='launcher-event') statusEvent=fn; else stream=fn;
      listeners++; return ()=>listeners--;
    },
    async invoke(_, {parameters:{operation,parameters:p}}) {
      switch(operation){
        case 'neo.task.status': return status.promise;
        case 'neo.task.subscribe': return {subscriptionId:'s'};
        case 'event.unsubscribe': released++; return ok({removed:true});
        case 'neo.task.list': return ok({tasks:[task('succeeded','other')]});
        case 'event.poll': {
          polls++;
          if(p.after===3) return ok({...batch('s',event(7,'running')),dropped:3});
          return ok({...batch('s',...history.slice(p.after,p.after+1)),hasMore:p.after===1});
        }
        default: throw Error(operation);
      }
    },
  };
  const {subscribeTaskSnapshots,waitForTask,center} = make(transport,()=>list.promise);
  const states=[];
  const stop = await subscribeTaskSnapshots(t=>states.push(t.taskId+':'+t.state));
  await tick();
  stream(batch('foreign',event(9,'other')));
  stream(batch('s',history[2])); // sequence 2 lost
  stream(batch('s',history[2]));
  await tick();
  stream({...batch('s',event(7,'running')),dropped:3});
  await tick();
  stop(); if(!old) stop();
  assert.deepEqual(states,old?['t:succeeded','t:succeeded','t:running']:['t:queued','t:running','t:succeeded','other:succeeded']);
  assert.equal(released,1);
  const seen=[];
  const waiting=waitForTask('t',t=>seen.push(t.state),500);
  await tick();
  statusEvent({kind:'task',task:task('succeeded')});
  status.resolve(ok(task('running')));
  assert.equal((await waiting).state,'succeeded');
  await tick();
  assert.deepEqual(seen,['succeeded']);
  assert.equal(listeners,0);
  const load=center.load();
  center.applyTaskEvent(task('succeeded'));
  list.resolve({tasks:[task('running')]});
  await load;
  const final=center.tasks.value[0].state;
  assert.equal(final,old?'running':'succeeded');
  console.log('controlled',JSON.stringify({states,polls,lateStatus:seen,lateList:final,released,listeners}));
}

async function gated(make,old) {
  // Force registration even in the old helper, which expects a bare payload.
  for(const failure of [false,true]) {
    const gate=Promise.withResolvers(), entered=Promise.withResolvers();
    let listeners=0, subscriptions=0;
    const {center}=make({
      async invoke(_,{parameters:{operation}}){
        if(operation==='neo.task.subscribe'){subscriptions++;return {subscriptionId:'s'};}
        if(operation==='event.unsubscribe'){subscriptions--;return ok({removed:true});}
        return ok(batch('s'));
      },
      async listen(){
        entered.resolve(); await gate.promise;
        if(failure)throw Error('listen failed');
        listeners++; return ()=>listeners--;
      },
    });
    const mount=center.mount();
    await Promise.race([entered.promise,mount.then(()=>{throw Error('listener not reached');})]);
    if(!failure)center.unmount();
    gate.resolve(); await mount;
    if(failure)center.unmount();
    assert.deepEqual([subscriptions,listeners],old?[1,Number(!failure)]:[0,0]);
    console.log('bare-ID',failure?'failure':'unmount pending', {subscriptions,listeners});
  }
}

async function parallelReplay(make) {
  const handlers=new Set(), stalled=Promise.withResolvers(), result=[], removed=[];
  const {subscribeTaskSnapshots}=make({
    async listen(_,fn){handlers.add(fn);return ()=>handlers.delete(fn);},
    async invoke(_,{parameters:{operation,parameters:p}}){
      if(operation==='neo.task.subscribe')return ok({subscriptionId:p.taskId});
      if(operation==='event.unsubscribe'){removed.push(p.subscriptionId);return ok({removed:true});}
      if(p.subscriptionId==='a'&&!p.after)return stalled.promise;
      return ok(batch(p.subscriptionId,event(p.after+1,p.after?'succeeded':'queued')));
    },
  });
  const a=await subscribeTaskSnapshots(t=>result.push('a:'+t.state),'a');
  const b=await subscribeTaskSnapshots(t=>result.push('b:'+t.state),'b');
  await tick();
  for(const fn of handlers)fn(batch('a',event(2,'succeeded')));
  stalled.resolve(ok(batch('a',event(1,'queued'))));
  await tick();
  for(const fn of handlers)fn(batch('b',event(1,'queued'),event(2,'succeeded')));
  a();b();
  assert.equal(handlers.size,0);
  assert.deepEqual(removed,['a','b']);
  assert.deepEqual(result,['b:queued','a:queued','a:succeeded','b:succeeded']);
  console.log('parallel cursors + push during replay',result);
}

async function lostTail(make) {
  let wake, polls=0, delay;
  const clock={setTimeout(fn,ms){wake=fn;delay=ms;return fn;},clearTimeout(id){if(id===wake)wake=null;}};
  const calls=[], states=[];
  const {subscribeTaskSnapshots}=make({
    async listen(){return ()=>{};},
    async invoke(_,{parameters:{operation,parameters}}){
      if(operation==='neo.task.subscribe')return ok({subscriptionId:'s'});
      if(operation==='event.unsubscribe')return ok({removed:true});
      if(operation==='neo.task.list')return ok({tasks:[task('running')]});
      calls.push(parameters.after);
      switch(++polls){
        case 1: return ok(batch('s',event(1,'queued')));
        case 2: throw Error('temporary transport failure');
        case 3: return ok({...batch('s',event(4,'queued')),dropped:2,hasMore:true});
        case 4: return ok(batch('s',event(5,'queued')));
        case 5: return ok(batch('s',event(6,'succeeded')));
        default: throw Error('unexpected poll');
      }
    },
  },undefined,clock);
  const stop=await subscribeTaskSnapshots(t=>states.push(t.state));
  await tick();
  for(const expected of [15000,1000,15000]){assert.equal(delay,expected);await wake();}
  stop(); assert.equal(wake,null);
  assert.deepEqual(calls,[0,1,1,4,5]);
  assert.deepEqual(states,['queued','running','succeeded']);
  console.log('silent tail + retry + evicted pages', {calls,states});
}

async function live(dir, make, old) {
  const temp=mkdtempSync(join(tmpdir(),'t07-'));
  let proc,exit;
  try {
    const runtime=join(temp,'runtime'), data=join(temp,'profile');
    cpSync(join(dir,'install-release'),runtime,{recursive:true}); mkdirSync(data);
    const exe=join(runtime,'lunalauncher-cli.exe');
    console.log('CLI sha256',sha(readFileSync(exe)));
    proc=spawn(exe,['--mcp','--dir',data],{cwd:runtime,windowsHide:true,stdio:['pipe','pipe','ignore'],env:{...process.env,QT_QPA_PLATFORM:'offscreen'}});
    exit=once(proc,'exit');
    let id=0, mode, early=0;
    const replies=new Map(), listeners=new Set(), pushes=new Set();
    const lines=createInterface({input:proc.stdout});
    lines.on('line',line=>{
      if(!line.startsWith('{'))return;
      const r=JSON.parse(line);
      if(r.method==='launcher/stream') {
        pushes.add(r.params.subscriptionId);
        for(const fn of listeners) fn(r.params);
      }
      if(replies.has(r.id)) replies.get(r.id)(r.result);
    });
    async function rpc(operation,parameters={}) {
      const request=++id;
      const response=Promise.withResolvers();
      replies.set(request,response.resolve);
      const timer=setTimeout(()=>response.reject(Error('timeout '+operation)),10000);
      proc.stdin.write(JSON.stringify({jsonrpc:'2.0',id:request,method:'launcher/execute',params:{operation,parameters}})+'\n');
      try {return await response.promise;} finally {clearTimeout(timer);replies.delete(request);}
    }
    async function call(...args){const r=await rpc(...args);assert.ok(r?.ok,JSON.stringify(r));return r.data;}
    async function until(test){for(let i=0;i<200;i++){if(await test())return;await sleep(15);}throw Error('condition timeout: '+test);}
    const {taskId}=await call('neo.task.start',{operation:'instance.export',parameters:{instance:'t07-missing'}});
    let terminal;
    await until(async()=> (terminal=await call('neo.task.status',{taskId})).finished);
    assert.equal(terminal.state,'failed'); // deliberate local failure, no real instance
    for(mode of ['normal','listen-failure','unmount-listening','unmount-subscribing']) {
      const gate=Promise.withResolvers(), entered=Promise.withResolvers();
      let unsubs=0;
      const transport={
        async invoke(_, {parameters:{operation,parameters}}) {
          const result=await rpc(operation,parameters);
          if(operation==='neo.task.subscribe') {
            const first=await call('event.poll',{subscriptionId:result.data.subscriptionId});
            const initial=first.events.some(e=>e.task?.taskId===taskId);
            assert.equal(initial,!old);
            if(mode==='normal')console.log('native initial replay',initial);
            if(!initial)await call('neo.task.start',{operation:'instance.export',parameters:{instance:'t07-missing'}});
            await until(()=>pushes.has(result.data.subscriptionId)); // force push before ID is visible
            early++;
            if(mode==='unmount-subscribing'){entered.resolve();await gate.promise;}
          }
          if(operation==='event.unsubscribe') unsubs++;
          return result;
        },
        async listen(name,fn) {
          if(name==='launcher-event')return ()=>{};
          if(mode==='listen-failure')throw Error('injected registration failure');
          if(mode==='unmount-listening'){entered.resolve();await gate.promise;}
          listeners.add(fn);return ()=>listeners.delete(fn);
        },
      };
      const {center,waitForTask}=make(transport,call);
      if(mode==='normal') {
        const result=await waitForTask(taskId,undefined,old?250:3000).then(t=>t.state,e=>e.message);
        assert.equal(result,old?'pcl.tasks.timeout':'failed');
        console.log('status-only',result);
      }
      const mounted=center.mount();
      const during=mode==='unmount-subscribing'||(mode==='unmount-listening'&&!old);
      if(during){await Promise.race([entered.promise,mounted.then(()=>{throw Error('never reached gate');})]);center.unmount();gate.resolve();}
      await mounted;
      if(!old&&mode==='normal')await until(()=>center.tasks.value[0]?.taskId===taskId);
      if(!during)center.unmount();
      if(!old)await until(()=>unsubs===1);
      const remaining=await call('event.subscriptions');
      const row={mode,state:center.tasks.value[0]?.state??null,subscriptions:remaining.length,listeners:listeners.size,unsubs};
      console.log(JSON.stringify(row));
      assert.deepEqual([row.state,row.subscriptions,row.listeners,row.unsubs],[!old&&mode==='normal'?'failed':null,old?1:0,0,old?0:1]);
      for(const s of remaining)await call('event.unsubscribe',{subscriptionId:s.subscriptionId});
    }
    assert.equal(early,4);
  } finally {
    if(proc){proc.stdin.end();const timer=setTimeout(()=>proc.kill(),2500);await exit;clearTimeout(timer);}
    rmSync(temp,{recursive:true,force:true,maxRetries:4});
  }
}
for(const old of [true,false]) {
  const dir=old?join(root,'../../luna11-base/PrismLauncher'):root;
  console.log(old?'baseline':'review');
  const make=sources(dir);
  await simulated(make,old);
  await gated(make,old);
  if(!old){await parallelReplay(make);await lostTail(make);}
  await live(dir,make,old);
}
