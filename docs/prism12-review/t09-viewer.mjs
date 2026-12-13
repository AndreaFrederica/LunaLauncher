// Execute the SFC state logic with Vue reactivity and controlled out-of-order replies.
import { strict as assert } from 'node:assert';
import { readFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { createRequire, stripTypeScriptTypes } from 'node:module';
const root = new URL('../../', import.meta.url);
const vue = createRequire(new URL('neo-ui/package.json', root))('vue');
for (const [label, dir] of [['review', root], ['baseline', new URL('../../luna11-base/PrismLauncher/', root)]]) {
  const source = readFileSync(new URL('neo-ui/src/components/InstanceLogViewer.vue', dir), 'utf8');
  const script = source.split('<script setup lang="ts">')[1].split('</script>')[0];
  assert.ok(script.includes('const files = computed('));
  const setup = new Function('props', '{computed,nextTick,ref,watch}', 'onBeforeUnmount',
    stripTypeScriptTypes(script.slice(script.indexOf('const files = computed('))) +
    '\nreturn {read, selectedPath, content, error, truncated, loading};');
  const pending = [];
  const props = vue.reactive({instance:'first', logFiles:['b.log.gz','a.log'], execute(op, args) {
    const reply = Promise.withResolvers();
    pending.push({op, args, ...reply});
    return reply.promise;
  }});
  function request(file) {
    const r = pending.shift();
    assert.equal(r.op, 'instance.log.read');
    assert.deepEqual(r.args, {instance:props.instance, file, maxBytes:1048576});
    return r;
  }
  let unmount;
  const scope = vue.effectScope();
  const ui = scope.run(() => setup(props, vue, fn => {unmount = fn;}));
  function check(path, text='', error='', truncated=false, loading=false) {
    assert.deepEqual([ui.selectedPath,ui.content,ui.error,ui.truncated,ui.loading].map(x=>x.value),
      [path,text,error,truncated,loading]);
  }
  const a = 'a.log', b = 'b.log.gz';
  const late = request(a);
  const switching = ui.read(b);
  check(b,'','',false,true);
  const text = '\r\n中文\r\n\n末行';
  request(b).resolve({content:text,truncated:true});
  await switching;
  late.resolve({content:'stale'});
  await vue.nextTick();
  check(b,text,'',true);
  const reload = ui.read(b);
  check(b,'','',false,true);
  request(b).resolve({content:'replacement'});
  await reload;
  check(b,'replacement');
  const failed = ui.read(a);
  request(a).reject(Error('locked'));
  await failed;
  check(a,'','locked');
  const retry = ui.read(a);
  request(a).resolve({content:'recovered'});
  await retry;
  check(a,'recovered');
  const previous = ui.read(b), stale = request(b);
  props.instance = 'second';
  check('');
  await vue.nextTick();
  stale.reject(Error('previous instance'));
  await previous;
  check(a,'','',false,true);
  const last = request(a);
  props.logFiles = [];
  await vue.nextTick();
  last.resolve({content:'removed'});
  await vue.nextTick();
  check('');
  const closing = ui.read(b);
  unmount();
  scope.stop();
  request(b).resolve({content:'after unmount'});
  await closing;
  assert.equal(ui.content.value,'');
  assert.equal(pending.length,0);
  console.log(label, createHash('sha256').update(source).digest('hex'), 'PASS switch, reload, error/retry, instance reset, removal, unmount');
}
