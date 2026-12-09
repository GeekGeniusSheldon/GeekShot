import test from 'node:test';
import assert from 'node:assert/strict';
import { readdir, readFile } from 'node:fs/promises';
import { readGraphicsSettings, readManifests } from '../src/repo-docs/graphics-settings.ts';

const page = await readFile(new URL('../../docs/user/graphics-and-controls.md', import.meta.url), 'utf8');
const modsDir = new URL('../../game/mods/', import.meta.url);
const menu = readManifests(await Promise.all((await readdir(modsDir, { withFileTypes: true }))
  .filter(entry => entry.isDirectory()).map(entry => entry.name).sort()
  .map(name => readFile(new URL(`${name}/mod.toml`, modsDir), 'utf8'))));

test('custom HUD sliders and reset are published with their visibility condition', () => {
  const names = ['Hearts and magic X', 'Hearts and magic Y', 'Hearts and magic size',
    'Item buttons X', 'Item buttons Y', 'Item buttons size',
    'Minimap horizontal', 'Minimap vertical', 'Minimap size', 'Reset HUD placement'];
  // (the Gameplay tab's Customize HUD Placement group since 2026-12-07)
  const settings = readGraphicsSettings(page, menu).filter(group => group.tab === 'Gameplay').flatMap(group => group.settings);
  assert.deepEqual(settings.filter(setting => setting.badges.includes('With HUD layout set to Custom'))
    .map(setting => setting.name), names);
  const reset = settings.find(setting => setting.name === 'Reset HUD placement');
  assert.equal(reset?.defaultValue, '—');
  assert.equal(reset?.id, 'setting-gameplay-reset-hud-placement');

  const undocumented = page.replace(/(\| \| Reset HUD placement \|[^\n]*?) \(used with HUD layout set to Custom; listed from Middle 16:9 on\)/, '$1');
  assert.notEqual(undocumented, page);
  assert.throws(() => readGraphicsSettings(undocumented, menu), /no condition for Reset HUD placement/);
  // (the table's line with no declaration: system/interface's reset left out)
  const undeclared = menu.map(manifest => ({ ...manifest, settings: (manifest.settings || []).filter(setting => setting.id !== 'reset_hud_placement') }));
  assert.equal(undeclared.flatMap(manifest => manifest.settings).length, menu.flatMap(manifest => manifest.settings || []).length - 1);
  assert.throws(() => readGraphicsSettings(page, undeclared), /coverage mismatch at Reset HUD placement/);
});
