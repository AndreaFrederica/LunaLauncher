import { stripTypeScriptTypes } from 'node:module';
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { strict as assert } from 'node:assert';

const baseline = process.argv.includes('--baseline');
function source(path) {
  const file = `neo-ui/src/themes/pcl/${path}`;
  return baseline ? execFileSync('git', ['show', `cb2a6215d:${file}`], {encoding:'utf8'}) : readFileSync(file, 'utf8');
}
const helper = source('composables/useTaskEvents.ts');
const component = source('components/PclTaskCenter.vue');
const start = component.includes('let disposed = false;') ? 'let disposed = false;' : 'onMounted(';
const hooks = 'let unsubscribeTaskSnapshots;\n' + component.slice(component.indexOf(start), component.indexOf('</script>'));
const code = helper.slice(helper.indexOf('export async function subscribeTaskSnapshots')).replace('export ', '') + '\n' + hooks;
const install = new Function('launcher', 'onMounted', 'onUnmounted', 'props', 'applyTaskEvent', stripTypeScriptTypes(code));
for (const scenario of ['normal','early-unmount','listener-failure']) {
  let mount, unmount, listeners = 0, subscriptions = 0;
  const launcher = {
    async execute(op, params) {
      if (op === 'neo.task.subscribe') {
        subscriptions++;
        return {subscriptionId:'test'};
      }
      assert.equal(op, 'event.unsubscribe');
      assert.equal(params.subscriptionId, 'test');
      subscriptions--;
    },
    async onStream() {
      if (scenario === 'listener-failure') throw Error('registration failed');
      listeners++;
      return () => listeners--;
    },
  };
  install(launcher, fn => mount = fn, fn => unmount = fn, {modelValue:false}, () => {});
  const pending = mount();
  if (scenario === 'early-unmount') unmount();
  await pending;
  if (scenario !== 'early-unmount') unmount();
  await new Promise(resolve => setImmediate(resolve));
  console.log(scenario, {subscriptions, listeners});
  const expected = baseline && scenario !== 'normal' ? [1, Number(scenario === 'early-unmount')] : [0,0];
  assert.deepEqual([subscriptions,listeners], expected);
}
