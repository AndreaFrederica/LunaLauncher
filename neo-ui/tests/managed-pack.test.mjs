// SPDX-License-Identifier: MPL-2.0
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { stripTypeScriptTypes } from 'node:module';
import test from 'node:test';

const source = readFileSync(new URL('../src/common/managed-pack.ts', import.meta.url), 'utf8');
const { managedPackTarget, currentPackVersion, packVersionLabel } =
  await import('data:text/javascript,' + encodeURIComponent(stripTypeScriptTypes(source)));

test('only supported, managed instances expose updates, bound to their own reference', () => {
  const row = { id: 'same', reference: 'uuid:current', managed: true };
  const info = { ...row, managedType: 'modrinth' };
  assert.equal(managedPackTarget(row, info), row.reference);
  assert.equal(managedPackTarget(row, { ...info, reference: 'uuid:other' }), '');
  assert.equal(managedPackTarget(row, { ...info, managed: false }), '');
  assert.equal(managedPackTarget({ ...row, managedType: 'other' }), '');
  assert.equal(managedPackTarget({ ...row, managed: { enabled: true, type: 'flame' } }), row.reference);
  assert.equal(managedPackTarget({ ...row, managed: { enabled: false, type: 'flame' } }), '');
  assert.equal(managedPackTarget({ id: 'legacy', managed: true, managedType: 'modrinth' }), 'legacy');
});

test('Modrinth also matches a display name when the archive uses its own version ID', () => {
  const version = { versionId: '42', name: 'Release 3' };
  const installed = { versionId: 'internal', versionName: version.name };
  assert.equal(currentPackVersion({ ...installed, type: 'modrinth' }, version), true);
  assert.equal(currentPackVersion({ ...installed, type: 'flame' }, version), false);
  assert.equal(currentPackVersion({ type: 'flame', versionId: '42' }, version), true);
});

test('version labels do not repeat the release or game version in the title', () => {
  const version = { name: 'Pack 2.0', version: '2.0', minecraftVersions: ['1.20.1'], type: 'beta' };
  assert.equal(packVersionLabel(version), 'Pack 2.0 1.20.1 [beta]');
  assert.equal(packVersionLabel({ ...version, name: '2.0 for 1.20.1' }), '2.0 for 1.20.1 [beta]');
});
