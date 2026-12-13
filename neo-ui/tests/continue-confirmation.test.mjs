import test from 'node:test';
import assert from 'node:assert/strict';
import { effectScope, ref } from 'vue';
import { usePackReview } from '../src/common/continueConfirmation.ts';

function request(interactionId = 'a') {
  return {
    interactionId, type: 'select', choices: ['Cancel', 'Continue'], prompt: 'Review\nmods/a.jar',
    context: { type: 'untrusted-pack', fileCount: 2, files: ['mods/a.jar'], truncated: true },
  };
}

function setup(t, initial = request()) {
  t.mock.timers.enable({ apis: ['setInterval'] });
  const scope = effectScope();
  t.after(() => scope.stop());
  const input = ref(initial);
  const task = ref('task-1');
  const gate = scope.run(() => usePackReview(() => input.value, () => task.value));
  return { ...gate, scope, task, input, tick: ms => t.mock.timers.tick(ms) };
}

test('cancel is immediate; a check before 3s cannot authorize Continue', t => {
  const gate = setup(t);
  assert.equal(gate.seconds.value, 3);
  assert.equal(gate.allows(0), true);
  gate.tick(2999);
  gate.trusted.value = true;
  assert.equal(gate.trusted.value, false);
  assert.equal(gate.allows(1), false);
  gate.tick(1);
  assert.equal(gate.seconds.value, 0);
  assert.equal(gate.blocked.value, true);
  gate.trusted.value = true;
  assert.equal(gate.allows(1), true);
  assert.equal(gate.allows('1'), false);
  gate.trusted.value = false;
  assert.equal(gate.allows(1), false);
  assert.equal(gate.allows(0), true);
});

test('polling preserves the timer and consent; new interaction, task or reopen resets both', t => {
  const gate = setup(t);
  gate.tick(2000);
  gate.input.value = request();
  assert.equal(gate.seconds.value, 1);
  gate.tick(1000);
  gate.trusted.value = true;
  gate.input.value = request();
  assert.equal(gate.allows(1), true);
  gate.input.value = request('b');
  assert.equal(gate.seconds.value, 3);
  assert.equal(gate.trusted.value, false);
  gate.tick(2500);
  gate.task.value = 'task-2';
  gate.tick(500);
  assert.equal(gate.seconds.value, 3);
  gate.tick(2500);
  gate.trusted.value = true;
  gate.input.value = null;
  gate.input.value = request('b');
  assert.equal(gate.seconds.value, 3);
  assert.equal(gate.allows(1), false);
  gate.scope.stop();
  gate.tick(3000);
  assert.equal(gate.seconds.value, 3);
});

test('regular confirmations and other select dialogs do not inherit the gate', t => {
  const gate = setup(t);
  gate.input.value = { ...request('b'), context: undefined };
  assert.equal(gate.review.value, null);
  assert.equal(gate.allows(1), true);
  gate.input.value = { ...request('c'), choices: [{ kind: 'import-profile' }] };
  assert.equal(gate.review.value, null);
  gate.input.value = { ...request('d'), ...request().context, context: undefined };
  assert.equal(gate.review.value.truncated, true);
  assert.equal(gate.allows(1), false);
  assert.equal(gate.allows(0), true);
});
