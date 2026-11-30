import test from 'node:test';
import assert from 'node:assert/strict';
import { readdir, readFile } from 'node:fs/promises';
import { GAME_ROWS_MARKER, gameRowsSource, MODULES_MARKER, readGraphicsSettings } from '../src/repo-docs/graphics-settings.ts';

const page = await readFile(new URL('../../docs/user/graphics-and-controls.md', import.meta.url), 'utf8');
const moduleDir = new URL('../../gpu/vk/menu/', import.meta.url);
const modules = await Promise.all((await readdir(moduleDir)).filter(name => name.endsWith('.cpp')).sort()
  .map(name => readFile(new URL(name, moduleDir), 'utf8')));
const menu = await readFile(new URL('../../gpu/vk/vk_menu.cpp', import.meta.url), 'utf8') + MODULES_MARKER + modules.join('\n') +
  GAME_ROWS_MARKER + gameRowsSource(await Promise.all((await readdir(new URL('../../game/mods/', import.meta.url), { withFileTypes: true }))
    .filter(entry => entry.isDirectory()).map(entry => entry.name).sort()
    .map(name => readFile(new URL(`../../game/mods/${name}/mod.toml`, import.meta.url), 'utf8'))));

test('custom HUD sliders and reset are published with their visibility condition', () => {
  const names = ['Hearts and magic horizontal', 'Hearts and magic vertical', 'Hearts and magic size',
    'Action and item buttons horizontal', 'Action and item buttons vertical', 'Action and item buttons size',
    'Minimap horizontal', 'Minimap vertical', 'Minimap size', 'Reset HUD placement'];
  const settings = readGraphicsSettings(page, menu).filter(group => group.tab === 'Graphics').flatMap(group => group.settings);
  assert.deepEqual(settings.filter(setting => setting.badges.includes('With HUD layout set to Custom'))
    .map(setting => setting.name), names);
  const reset = settings.find(setting => setting.name === 'Reset HUD placement');
  assert.equal(reset?.defaultValue, '—');
  assert.equal(reset?.id, 'setting-reset-hud-placement');

  const undocumented = page.replace(/(\| \| Reset HUD placement \|[^\n]*?) \(used with HUD layout set to Custom; listed from Middle 16:9 on\)/, '$1');
  assert.notEqual(undocumented, page);
  assert.throws(() => readGraphicsSettings(undocumented, menu), /no condition for Reset HUD placement/);
  const unregistered = menu.replace('MENU_HOOK(reset_hud_placement)', 'MENU_HOOK(unknown_action)');
  assert.notEqual(unregistered, menu);
  assert.throws(() => readGraphicsSettings(page, unregistered), /coverage mismatch at Reset HUD placement/);
});
