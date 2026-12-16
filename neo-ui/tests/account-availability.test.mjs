import test from 'node:test';
import assert from 'node:assert/strict';
import { computed, ref } from 'vue';
import { canAddOfflineAccount } from '../src/common/accountAvailability.ts';

test('offline option follows ownership changes without remounting the account page', () => {
  const accounts = ref([{ ownsMinecraft: false }]);
  const runtime = { developerBuild: false, offlineAccountAllowed: false };
  const available = computed(() => canAddOfflineAccount(runtime, accounts.value));
  assert.equal(available.value, false);
  accounts.value.push({ ownsMinecraft: true });
  assert.equal(available.value, true);
  runtime.offlineAccountAllowed = true;
  accounts.value.pop();
  assert.equal(available.value, false);
});

test('developer builds retain the runtime decision', () => {
  for (const allowed of [true, false]) {
    assert.equal(canAddOfflineAccount({ developerBuild: true, offlineAccountAllowed: allowed }, []), allowed);
  }
});
