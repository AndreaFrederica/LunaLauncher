// SPDX-License-Identifier: MPL-2.0
import assert from 'node:assert/strict';
import test from 'node:test';
import { resourceVisibility } from '../src/themes/pcl/pages/instance/resourceVisibility.ts';

const pages = ['mods', 'coremods', 'nilmods', 'texturepacks', 'resourcepacks', 'datapacks', 'shaderpacks'];
test('legacy Forge, Cleanroom, modern vanilla and unknown versions', () => {
  assert.deepEqual(pages.filter(resourceVisibility('1.5.2', 'forge', [], [])), ['mods', 'coremods', 'texturepacks']);
  assert.deepEqual(pages.filter(resourceVisibility('1.12.2', 'cleanroom', [], [])), ['mods', 'resourcepacks']);
  assert.deepEqual(pages.filter(resourceVisibility('1.13', 'vanilla', [], [])), ['resourcepacks', 'datapacks']);
  assert.ok(resourceVisibility('24w04a', 'fabric', [], [])('datapacks'));
});
test('installed resources remain visible and disabled components do not add support', () => {
  const show = resourceVisibility('1.12.2', 'forge', [{ id: 'optifine', enabled: false }], ['coremods', 'nilmods']);
  assert.deepEqual(pages.filter(show), ['mods', 'coremods', 'nilmods', 'resourcepacks']);
  assert.ok(resourceVisibility('1.12.2', 'forge', [{ uid: 'optifine' }], [])('shaderpacks'));
});
