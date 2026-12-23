import test from 'node:test';
import assert from 'node:assert/strict';
import { readdir, readFile } from 'node:fs/promises';
import { createMarkdownProcessor } from '@astrojs/markdown-remark';
import { readGraphicsSettings, formatGraphicsSettings, readManifests, readMenuRows, SHORT_CHOICES } from '../src/repo-docs/graphics-settings.ts';
import { matchesSetting, installGraphicsSettings } from '../src/lib/graphics-settings.ts';
import { PAGES, TABS } from '../../game/mods/menu/src/layout.ts';

// The settings page holds the table of every menu row's choices and defaults; the menu's rows hold the rest.
const page = await readFile(new URL('../../docs/user/graphics-and-controls.md', import.meta.url), 'utf8');
// (the system mods' manifests, game/mods/*/mod.toml, as pages.ts gives them)
const modsDir = new URL('../../game/mods/', import.meta.url);
const menu = readManifests(await Promise.all((await readdir(modsDir, { withFileTypes: true }))
  .filter(entry => entry.isDirectory()).map(entry => entry.name).sort()
  .map(name => readFile(new URL(`${name}/mod.toml`, modsDir), 'utf8'))));
const processor = await createMarkdownProcessor();

/// The manifests with the setting `id` changed (`change` given a copy; null leaves it out)
function changed(id, change) {
  let found = false;
  const manifests = menu.map(manifest => ({ ...manifest, settings: (manifest.settings || []).flatMap(setting => {
    if (setting.id !== id) return [setting];
    found = true;
    const copy = change({ ...setting });
    return copy ? [copy] : [];
  }) }));
  assert(found, id);
  return manifests;
}

/// The manifests with `setting` added to the mod `id`'s
const adding = (id, setting) => menu.map(manifest => manifest.id === id ? { ...manifest, settings: [...manifest.settings, setting] } : manifest);

test('the declarations supply the published menu help, section and restart flag', () => {
  const groups = readGraphicsSettings(page, menu);
  const find = name => groups.flatMap(group => group.settings).find(setting => setting.name === name);
  assert(groups.find(group => group.name === 'HUD')?.settings.some(setting => setting.name === 'Ultrawide menus'));
  assert.match(find('Field of view').summary, /100% is the original view/);
  assert(find('Label distance').badges.includes('While chest and Skulltula labels are on'));
  assert.equal(find('Skip title screen').restart, true);
});

test('frame-generation visibility has a badge and still requires its documented condition', () => {
  const setting = readGraphicsSettings(page, menu).flatMap(group => group.settings)
    .find(setting => setting.name === 'Frame generation by');
  assert(setting.badges.includes('While Frame generation is on'));
  const undocumented = page.replace('Shown while Frame generation is on.', 'Choose the interpolation provider.');
  assert.notEqual(undocumented, page);
  assert.throws(() => readGraphicsSettings(undocumented, menu), /no condition for Frame generation by/);
});

test('Dynamic res. min. has a badge and still requires its documented condition', () => {
  const setting = readGraphicsSettings(page, menu).flatMap(group => group.settings)
    .find(setting => setting.name === 'Dynamic res. min.');
  assert(setting.badges.includes('While Dynamic resolution is On'));
  const undocumented = page.replace(/(\| \| Dynamic res\. min\. \|[^\n]*)\(shown while Dynamic resolution is On\)/, '$1');
  assert.notEqual(undocumented, page);
  assert.throws(() => readGraphicsSettings(undocumented, menu), /no condition for Dynamic res\. min\./);
});

test('Custom frame rate cap has a badge and still requires its documented condition', () => {
  const setting = readGraphicsSettings(page, menu).flatMap(group => group.settings)
    .find(setting => setting.name === 'Custom frame rate cap');
  assert(setting.badges.includes('While Game frame rate cap is Custom'));
  const undocumented = page.replace('shown while Game frame rate cap is Custom; ', '');
  assert.notEqual(undocumented, page);
  assert.throws(() => readGraphicsSettings(undocumented, menu), /no condition for Custom frame rate cap/);
});

test('CRT-line visibility has a badge and still requires its documented condition', () => {
  const setting = readGraphicsSettings(page, menu).flatMap(group => group.settings)
    .find(setting => setting.name === 'CRT lines');
  assert(setting.badges.includes('With a CRT filter on'));
  const undocumented = page.replace('shown with a CRT filter on; ', '');
  assert.notEqual(undocumented, page);
  assert.throws(() => readGraphicsSettings(undocumented, menu), /no condition for CRT lines/);
});

test('Variable Rate Shading visibility has a badge and still requires its documented condition', () => {
  const setting = readGraphicsSettings(page, menu).flatMap(group => group.settings)
    .find(setting => setting.name === 'Variable Rate Shading');
  assert(setting.badges.includes('GPUs with VRS'));
  const undocumented = page.replace('; shown only on a GPU with attachment VRS and storage support', '');
  assert.notEqual(undocumented, page);
  assert.throws(() => readGraphicsSettings(undocumented, menu), /no condition for Variable Rate Shading/);
});

test('VRS focal protection visibility has a badge and still requires its documented condition', () => {
  const setting = readGraphicsSettings(page, menu).flatMap(group => group.settings)
    .find(setting => setting.name === 'VRS focal protection');
  assert(setting.badges.includes('While adaptive VRS is active'));
  const undocumented = page.replace('; shown while adaptive Variable Rate Shading is active', '');
  assert.notEqual(undocumented, page);
  assert.throws(() => readGraphicsSettings(undocumented, menu), /no condition for VRS focal protection/);
});

test('Custom HUD rows require their visibility condition', () => {
  const settings = readGraphicsSettings(page, menu).flatMap(group => group.settings);
  for (const name of ['Hearts and magic X', 'Reset HUD placement']) {
    assert(settings.find(setting => setting.name === name).badges.includes('With HUD layout set to Custom'));
  }
  assert.throws(() => readGraphicsSettings(page.replaceAll('used with HUD layout set to Custom', 'Custom'), menu),
    /no condition for Hearts and magic X/);
});

test('the fullscreen monitor selector keeps the table\'s choices and default and the menu\'s help', () => {
  const setting = readGraphicsSettings(page, menu).flatMap(group => group.settings)
    .find(setting => setting.name === 'Fullscreen monitor');
  assert.equal(setting.defaultValue, 'Auto (current monitor)');
  assert.equal(setting.restart, false);
  assert.match(setting.choices, /named connected screen/);
  assert.match(setting.summary, /F11 and Alt\+Enter/);
  assert.equal(setting.id, 'setting-fullscreen-monitor');
});

test('the Bindings card keeps the anchor it had as Controls and Button mapping', () => {
  const setting = readGraphicsSettings(page, menu).flatMap(group => group.settings)
    .find(setting => setting.name === 'Bindings');
  assert.equal(setting.id, 'setting-controls-controls');
});

test('HDR Native condition accepts current prose but remains required', () => {
  for (const wording of ['with HDR set to Native', 'shown only with HDR set to Native']) {
    const text = page.replaceAll('with HDR set to Native)', `${wording})`);
    const setting = readGraphicsSettings(text, menu).flatMap(group => group.settings)
      .find(setting => setting.name === 'HDR tone mapper');
    assert(setting.badges.includes('With HDR on Native'));
  }
  assert.throws(() => readGraphicsSettings(page.replaceAll('with HDR set to Native)', 'alternative curve)'), menu),
    /no condition for HDR tone mapper/);
});

test('the tabs follow the table in the menu\'s order, Display first, and Debug stays out', () => {
  const groups = readGraphicsSettings(page, menu);
  assert.deepEqual([...new Set(groups.map(group => group.tab))], ['Display', 'Graphics', 'Gameplay', 'Audio', 'Controls', 'NFC']);
  // (Gameplay's top, before its first heading: Christmas's switch, a group of the tab's name)
  assert.deepEqual(groups.filter(group => group.name === group.tab).map(group => group.name), ['Gameplay', 'Audio', 'Controls', 'NFC']);
  assert(groups.find(group => group.name === 'Controls').settings.some(setting => setting.name === 'Vibration strength'));
  assert.equal(new Set(groups.flatMap(group => group.settings).map(setting => setting.id)).size, groups.flatMap(group => group.settings).length);
});

test('the Custom output size text field keeps its choices, and its restart on both sides', () => {
  const setting = readGraphicsSettings(page, menu).flatMap(group => group.settings)
    .find(setting => setting.name === 'Custom output size');
  assert.equal(setting.defaultValue, 'None');
  assert.equal(setting.restart, true);
  assert.match(setting.choices, /<width>x<height>/);
  assert.throws(() => readGraphicsSettings(page, changed('custom_output_size', setting => ({ ...setting, restart: false }))),
    /restart mismatch at Custom output size/);
  const wrongRestart = page.replace(/(\| \| Custom output size \|[^\n]*)\(most changes apply after a restart\)/, '$1');
  assert.notEqual(wrongRestart, page);
  assert.throws(() => readGraphicsSettings(wrongRestart, menu), /restart mismatch at Custom output size/);
});

test('all Display and Graphics rows follow the source sections and preserve the table\'s choices/defaults', () => {
  const groups = readGraphicsSettings(page, menu);
  for (const [tab, next] of [['Display', 'Graphics'], ['Graphics', 'Gameplay']]) {
    const settings = groups.filter(group => group.tab === tab).flatMap(group => group.settings);
    const lines = page.slice(page.indexOf(`| ${tab} |`), page.indexOf(`| ${next} |`)).trim().split('\n');
    assert.equal(settings.length, lines.length, tab);
    settings.forEach((setting, i) => {
      const [, , name, choices, value] = lines[i].split('|').map(value => value.trim());
      assert.deepEqual([setting.name, setting.choices, setting.defaultValue], [name, choices, value]);
    });
  }
  const settings = groups.flatMap(group => group.settings);
  assert.equal(groups.find(group => group.name === 'Screen').settings.find(setting => setting.name === 'HDR').id, 'setting-hdr');
  assert.equal(groups.find(group => group.name === 'Customize HDR').settings[0].name, 'HDR paper white');
  assert.equal(groups.find(group => group.name === 'Customize HUD Placement').tab, 'Gameplay');
  assert.equal(settings.find(setting => setting.name === 'Output resolution').restart, true);
  assert.equal(settings.find(setting => setting.name === 'Game frame rate cap').restart, false);
  assert(!groups.filter(group => group.tab === 'Graphics').flatMap(group => group.settings).some(setting => setting.name === 'Volume'));
});

test('upstream value, label and section-name edits flow through without another settings list', () => {
  // (the row's line whatever its default's words say)
  const renamed = page.replace(/^\| \| Profile \|[^\n]*$/m, '| | Console profile | Docked, Handheld (after a restart) | Handheld |');
  assert.notEqual(renamed, page, 'the table has a Profile line');
  const groups = readGraphicsSettings(renamed, changed('handheld_profile', setting => ({ ...setting, label: 'Console profile' })));
  assert.equal(groups.find(group => group.name === 'Global').settings
    .find(setting => setting.name === 'Console profile').defaultValue, 'Handheld');
  // (the section titles are the menu's headings, layout.ts's, then the pages the table lists with the tab)
  const headings = key => TABS.find(tab => tab.key === key).entries.filter(entry => typeof entry === 'object' && 'heading' in entry)
    .map(heading => heading.label);
  const pages = keys => PAGES.filter(page => keys.includes(page.key)).map(page => page.label);
  assert.deepEqual(groups.filter(group => group.tab === 'Graphics').map(group => group.name),
    headings('graphics'));
  assert.deepEqual(groups.filter(group => group.tab === 'Display').map(group => group.name),
    [...headings('display'), ...pages(['hdr_custom'])]);
  // (Gameplay's top first, before its first heading: Christmas's switch, a group of the tab's name)
  assert.deepEqual(groups.filter(group => group.tab === 'Gameplay').map(group => group.name),
    ['Gameplay', ...headings('gameplay'), ...pages(['hud_custom'])]);
});

test('missing tables, incomplete cells, added/removed/reordered rows stop publication', () => {
  assert.throws(() => readGraphicsSettings('', menu), /Missing the settings table/);
  assert.throws(() => readGraphicsSettings(page, []), /Missing menu rows/);
  assert.throws(() => readGraphicsSettings(page.replace('| | Sharpness |', '| | Gone |'), menu), /mismatch/);
  assert.throws(() => readGraphicsSettings(page.replace(/^\| \| Sharpness .*\n/m, ''), menu), /mismatch/);
  assert.throws(() => readGraphicsSettings(page.replace('| 0%; a quality preset sets it |', '| |'), menu), /Incomplete/);
  assert.throws(() => readGraphicsSettings(page.replace('| | Sharpness |', '| | New cell | Sharpness |'), menu), /structure/);
  // (a row its declaration moves to another section, or places on no tab or page the menu has)
  assert.throws(() => readGraphicsSettings(page, changed('tree_shadow_smoothing', setting => ({ ...setting, place: { tab: 'graphics', section: 'global' } }))),
    /order mismatch at Tree shadow smoothing/);
  assert.throws(() => readGraphicsSettings(page, changed('volume', setting => ({ ...setting, place: { tab: 'sound' } }))),
    /Unrecognized menu row: volume/);
});

test('ReShade follows Gamma in Display’s Picture section', () => {
  const picture = readMenuRows(menu).filter(row => row.tab === 'Display' && row.section === 'picture');
  assert.deepEqual(picture.slice(-4).map(row => row.key),
    ['picture_gamma', 'reshade_preset', 'reshade_user_pick', 'reshade_rescan']);
});

test('ReShade actions and user selector are accounted for', () => {
  const settings = readGraphicsSettings(page, menu).flatMap(group => group.settings);
  for (const name of ['User preset file', 'Rescan ReShade presets'])
    assert(settings.some(setting => setting.name === name));
  assert.throws(() => readGraphicsSettings(page.replaceAll('with User selected', 'when selected'), menu), /no condition for User preset file/);
});

test('the View Distance & Vegetation link, the menu\'s own, has its card in the Detail section', () => {
  const groups = readGraphicsSettings(page, menu);
  const setting = groups.find(group => group.name === 'Detail').settings.find(setting => setting.name === 'View Distance & Vegetation');
  assert.equal(setting.id, 'setting-view-distance-vegetation');
});

test('the Volumetric Fog link follows View Distance & Vegetation and the fluid switches in Graphics Detail', () => {
  const rows = readMenuRows(menu);
  const turf = rows.findIndex(row => row.key === 'sim_turf_settings');
  assert(turf >= 0);
  // (the fluid-effects mod places its two switches between them, before the fog link)
  assert.deepEqual(rows.slice(turf + 1, turf + 3).map(row => row.key), ['fluid_simulation_off', 'ground_mist_off']);
  const link = rows[turf + 3];
  assert.deepEqual([link.key, link.tab, link.section, link.name, link.link],
    ['fog_settings', 'Graphics', 'detail', 'Volumetric Fog', true]);
  assert.match(page, /^\| \| Volumetric Fog \| Opens volumetric-fog presets:.+Fully clear; Custom\./m);
});

test('DLSS FG through names both of its files and Frame generation as its conditions', () => {
  const setting = readGraphicsSettings(page, menu).flatMap(group => group.settings).find(setting => setting.name === 'DLSS FG through');
  assert.deepEqual(setting.badges, ["With Streamline's and NGX's DLSS FG files", 'While Frame generation is on']);
  // (its restart is the renderer's to say, restartWhen, as Frame generation by's: no After a restart badge)
  assert.equal(setting.restart, false);
  assert.equal(setting.defaultValue, 'Streamline');
});

test('the DLSS 5 rows name their conditions; the page row only, and the page\'s rows ride on its card', () => {
  const settings = readGraphicsSettings(page, menu).flatMap(group => group.settings);
  const find = name => settings.find(setting => setting.name === name);
  assert.deepEqual(find('DLSS 5').badges, ['With a DLSS 5 file']);
  // (the page's rows, the preset and the model among them, are on the DLSS 5 settings row's line and have no card of their own:
  // the model's own condition is not the row's, which shows whenever DLSS 5 is On)
  assert.deepEqual(find('DLSS 5 settings').badges, ['While DLSS 5 is On']);
  assert.equal(find('DLSS 5 settings').restart, false);
  assert(!find('DLSS 5 preset') && !find('DLSS 5 model'));
  for (const named of ['DLSS 5 preset (Default:', 'DLSS 5 model (Auto, NVIDIA, FP16:', 'a change to it waits for the game to start again'])
    assert(find('DLSS 5 settings').choices.includes(named), named);
  assert.throws(() => readGraphicsSettings(page.replace("Shown only with NVIDIA's `nvngx_dlssnr.dll`", 'With'), menu),
    /no condition for DLSS 5,/);
  assert.throws(() => readGraphicsSettings(page.replace('Opens the DLSS 5 page (shown while DLSS 5 is On;', 'Opens the DLSS 5 page (('), menu),
    /no condition for DLSS 5 settings/);
});

test('the menu\'s rows are the declarations as the menu lays them out, each hidden where the menu can hide it', () => {
  const rows = readMenuRows(menu);
  const row = name => rows.find(row => row.name === name);
  // (a row the layout does not name goes where its place says: CRT filter in its section of the Display tab, after its
  // heading)
  const crt = rows.find(row => row.name === 'CRT filter' && !row.heading);
  assert.deepEqual([crt.tab, crt.section], ['Display', 'crt']);
  assert.deepEqual([rows[rows.indexOf(crt) - 1].heading, rows[rows.indexOf(crt) - 1].name], [true, 'CRT filter']);
  // (needs, shownIf and choiceNeeds can hide a row, and a link shown with a row hides with it; any other row shows)
  for (const name of ['NVIDIA Reflex', 'CRT lines', 'Frame generation by', 'DLSS 5 settings', 'Customize HDR',
    'Customize HUD Placement', 'Customize FPS Counter']) assert.equal(row(name).shown, false, name);
  assert.equal(row('Fullscreen').shown, true);
  // (the menu's own lines and links are rows too; the bindings' grid is not, and the Debug tab is left out)
  assert(row('Microphone level') && row('Motion') && row('View Distance & Vegetation'));
  assert(!rows.some(row => row.key.startsWith('bind_') || row.key === 'debug_tools'));
  assert.equal(row('GPU device').restart, true);
  assert.equal(row('Fullscreen').restart, false);
});

test('cards take the menu\'s help, the source restart flag and the table\'s conditions', () => {
  const settings = readGraphicsSettings(page, menu).flatMap(group => group.settings);
  const find = name => settings.find(setting => setting.name === name);
  assert.equal(find('Profile').summary, 'Runs the game as the console docked or handheld.');
  assert(settings.every(setting => setting.summary), 'every card has the menu\'s description');
  assert(!settings.some(setting => /Applies after/.test(setting.summary)));
  assert.deepEqual(settings.filter(setting => setting.restart).map(setting => setting.name),
    ['Aspect ratio', 'Output resolution', 'Custom output size', 'Profile', 'GPU performance', 'GPU device', 'VR Headset', 'Game language', 'Skip title screen', 'Autosaves to keep', 'Speaker layout', 'Button prompts']);
  assert.deepEqual(find('Customize HUD Placement').badges, ['While HUD layout is Middle 16:9 or Custom']);
  assert.deepEqual(find('Customize FPS Counter').badges, ['While the FPS counter is on']);
  assert(find('Customize HDR').badges.includes('While HDR is on'));
  assert.deepEqual(find('NVIDIA Reflex').badges, ['NVIDIA GPUs only']);
  assert.deepEqual(find('HDR tone mapper').badges, ['With HDR on Native']);
  assert(find('HDR contrast').badges.includes('While HDR is on'));
  assert(find('Sharpness').badges.includes('Set by quality presets'));
  assert(!settings.some(setting => setting.name === 'Restart' || setting.name === 'Descriptor reuse'));
});

test('restart, coverage and condition drift between the table and the menu stop publication', () => {
  // (the table says after a restart where the menu applies at once, or not where it takes one)
  const fullscreenRestart = page.replace('| Display | Fullscreen | Off, On', '| Display | Fullscreen | Off, On (after a restart)');
  assert.notEqual(fullscreenRestart, page, 'the table has the Fullscreen line');
  assert.throws(() => readGraphicsSettings(fullscreenRestart, menu), /restart mismatch at Fullscreen/);
  const noSpeakerRestart = page.replace(/^(\| \| Speaker layout \|[^\n]*)after a restart/m, '$1without restarting');
  assert.notEqual(noSpeakerRestart, page, 'Speaker layout fixture must remove its restart annotation');
  assert.throws(() => readGraphicsSettings(noSpeakerRestart, menu), /restart mismatch at Speaker layout/);
  // (a row of another tab added to the menu, or one the table lists that the menu lacks)
  assert.throws(() => readGraphicsSettings(page, adding('system/audio', { id: 'balance', type: 'slider', label: 'Balance', help: 'x', place: { tab: 'audio' } })),
    /Audio coverage mismatch/);
  assert.throws(() => readGraphicsSettings(page, adding('system/graphics', { id: 'gamma', type: 'slider', label: 'Gamma', help: 'x', place: { tab: 'graphics', section: 'global' } })),
    /Graphics coverage mismatch at Gamma/);
  assert.throws(() => readGraphicsSettings(page.replace(/^\| \| Mute in background .*\n/m, ''), menu), /Audio coverage mismatch/);
  assert.throws(() => readGraphicsSettings(page.replace('| | Text size |', '| | Text sizes |'), menu), /Gameplay coverage mismatch/);
  // (a row the menu hides on some PCs, with no condition in the table)
  assert.throws(() => readGraphicsSettings(page.replace(' (shown only on AMD GPUs with `VK_AMD_anti_lag`)', ''), menu), /no condition for AMD Anti-Lag 2/);
  assert.throws(() => readGraphicsSettings(page, changed('game_speed', setting => ({ ...setting, needs: 'reflex' }))), /no condition for Game speed/);
});

test('escaped pipes remain choices and do not become extra cells', () => {
  const groups = readGraphicsSettings(page.replace('0 to 100%, in steps of 10', 'Off \\| On'), menu);
  assert.equal(groups.flatMap(group => group.settings).find(setting => setting.name === 'Sharpness').choices, 'Off | On');
});

test('cards retain markup, stable anchors, conditions and a readable no-JS fallback', async () => {
  const result = await formatGraphicsSettings(page, menu, processor);
  assert.equal((result.match(/class="graphics-row"/g) || []).length, readGraphicsSettings(page, menu).flatMap(group => group.settings).length);
  assert(result.includes('id="setting-output-resolution"'));
  assert(result.includes('<kbd>F11</kbd>'));
  assert(result.includes('VK_NV_low_latency2'));
  assert(result.includes('only in builds with'));
  assert(result.includes('data-settings-filters hidden'));
  assert(result.includes('<li class="graphics-badge-restart">After a restart</li>'));
  assert(result.includes('<li>With HUD layout set to Custom</li>'));
  assert(result.includes('<p class="graphics-summary">Runs the game as the console docked or handheld.</p>'));
  // (a row of links, one a tab, to that tab's heading; each Graphics section keeps its anchor)
  const nav = result.match(/<nav class="graphics-tabs"[\s\S]*?<\/nav>/)[0];
  assert.deepEqual([...nav.matchAll(/<a href="#([^"]+)">([^<]+)<\/a>/g)].map(m => [m[1], m[2]]),
    [['settings-display', 'Display'], ['settings-graphics', 'Graphics'], ['settings-gameplay', 'Gameplay'], ['settings-audio', 'Audio'], ['settings-controls', 'Controls'], ['settings-nfc', 'NFC']]);
  for (const [, id] of nav.matchAll(/href="#([^"]+)"/g)) assert(result.includes(`<h3 class="graphics-tab-title" id="${id}">`), id);
  const groups = readGraphicsSettings(page, menu);
  for (const group of groups) assert(result.includes(`id="${group.id}"`), group.id);
  assert(result.includes('id="settings-customize-hdr"') && result.includes('id="setting-hdr"'));
  // (one search field: no section filter, no reset button)
  assert(!/<select|type="reset"/.test(result));
  assert.equal((result.match(/<input /g) || []).length, 1);
  const long = groups.flatMap(group => group.settings).filter(setting => setting.choices.length > SHORT_CHOICES).length;
  assert.equal((result.match(/<details><summary>All choices and details<\/summary>/g) || []).length, long);
  assert(long > 0 && long < groups.flatMap(group => group.settings).length / 2);
  assert(!result.includes('| Tab | Option | Choices | Default |'), 'the table is replaced by the cards');
  assert(result.includes('Writing the controls in your settings file yourself'), 'the text after the table stays');
  for (const heading of page.match(/^## .+$/gm)) assert(result.includes(heading));
  await assert.rejects(formatGraphicsSettings('no table', menu, processor), /Missing the settings table/);
  const table = page.match(/^\| Tab \| Option[\s\S]*?\n\n/m)[0];
  await assert.rejects(formatGraphicsSettings(page + '\n' + table, menu, processor), /Expected one settings table/);
});

test('search accepts case, whitespace and terms in any order without regex interpretation', () => {
  assert(matchesSetting('NVIDIA DLSS Frame Generation', '  generation NVIDIA '));
  assert(matchesSetting('Minimum (4GB)', '(4gb)'));
  assert(matchesSetting('NVIDIA Reflex', ''));
  assert(!matchesSetting('NVIDIA Reflex', 'AMD'));
  assert(!matchesSetting('NVIDIA Reflex', '.*'));
});

// A small DOM fixture exercises user-action sequences, not browser layout/native
// focus behavior. Those still need the rendered browser review.
function catalogueFixture(unfoldedHdr = false) {
  const events = object => Object.assign(object, {
    listeners: {},
    addEventListener(type, fn) { (this.listeners[type] ??= []).push(fn); },
    emit(type, event = {}) { for (const fn of this.listeners[type] || []) fn(event); },
  });
  const card = (id, textContent, folded = true) => {
    const details = { open: false, setAttribute(name) { if (name === 'open') this.open = true; } };
    const result = { id, textContent, hidden: false, details: folded ? details : null, querySelector: () => folded ? details : null };
    result.heading = { closest: () => result, scrollIntoView() {} };
    return result;
  };
  const cards = [card('setting-upscaler', 'Upscaler NVIDIA DLSS'), card('setting-sharpness', 'Sharpness 0 to 100%'), card('setting-hdr', 'HDR Off Expanded Native', !unfoldedHdr)];
  const groups = [
    { dataset: { settingsGroup: 'picture' }, querySelectorAll: () => cards.slice(0, 2) },
    { dataset: { settingsGroup: 'hdr' }, querySelectorAll: () => cards.slice(2) },
  ];
  const tabs = [{ querySelectorAll: () => groups }];
  const fields = { query: { value: '' } };
  const form = events({ hidden: true, elements: { namedItem: name => fields[name] }, reset() { this.emit('reset'); } });
  const count = {}, empty = {};
  const root = events({
    querySelector: selector => ({ form, '[data-settings-count]': count, '[data-settings-empty]': empty })[selector],
    querySelectorAll: selector => ({ '[data-setting]': cards, '[data-settings-tab]': tabs, '[data-settings-group]': groups })[selector],
    contains: target => cards.some(card => card.heading === target),
  });
  const document = { querySelector: () => root, getElementById: id => cards.find(card => card.id === id)?.heading };
  const window = events({ location: new URL('https://example.test/Longshot/guides/graphics-and-controls/'), requestAnimationFrame: fn => fn() });
  installGraphicsSettings(document, window);
  const search = query => { fields.query.value = query; form.emit('input'); };
  return { cards, groups, tabs, fields, form, count, empty, root, window, search };
}

test('search hides what does not match, then its tab; Esc restores all cards and previous disclosures', () => {
  const f = catalogueFixture();
  assert.equal(f.form.hidden, false);
  f.cards[1].querySelector().open = true;
  f.search('NVIDIA');
  assert.deepEqual(f.cards.map(card => card.hidden), [false, true, true]);
  assert.equal(f.cards[0].querySelector().open, true);
  assert.equal(f.groups[1].hidden, true);
  assert.equal(f.tabs[0].hidden, false);
  assert.equal(f.count.textContent, '1 of 3 settings match.');
  f.search('NVIDIA nothing');
  assert.equal(f.empty.hidden, false);
  assert.equal(f.tabs[0].hidden, true);
  assert.equal(f.count.textContent, '0 of 3 settings match.');
  f.form.emit('keydown', { key: 'Escape' });
  assert.equal(f.fields.query.value, '');
  assert.equal(f.tabs[0].hidden, false);
  f.search('NVIDIA');
  f.form.reset();
  assert(f.cards.every(card => !card.hidden));
  assert.deepEqual(f.cards.map(card => card.querySelector().open), [false, true, false]);
});

test('deep links clear filters, reveal a card and reopen the same permalink', () => {
  const f = catalogueFixture();
  f.search('NVIDIA');
  f.window.location.hash = '#setting-hdr';
  f.window.emit('hashchange');
  assert(f.cards.every(card => !card.hidden));
  assert.equal(f.cards[2].querySelector().open, true);
  f.cards[2].querySelector().open = false;
  f.root.emit('click', { target: { closest: () => ({ href: f.window.location.href }) } });
  assert.equal(f.cards[2].querySelector().open, true);
});

test('printing exposes the whole catalogue then restores filters and disclosure state', () => {
  const f = catalogueFixture();
  f.cards[1].querySelector().open = true;
  f.search('NVIDIA');
  f.window.emit('beforeprint');
  assert(f.cards.every(card => !card.hidden && card.querySelector().open));
  f.window.emit('afterprint');
  assert.equal(f.fields.query.value, 'NVIDIA');
  assert.deepEqual(f.cards.map(card => card.hidden), [false, true, true]);
  f.form.reset();
  assert.deepEqual(f.cards.map(card => card.querySelector().open), [false, true, false]);
});

test('a card whose choices show without a disclosure filters, deep-links and prints like the others', () => {
  const f = catalogueFixture(true);
  f.search('HDR');
  assert.deepEqual(f.cards.map(card => card.hidden), [true, true, false]);
  f.window.location.hash = '#setting-hdr';
  f.window.emit('hashchange');
  assert(f.cards.every(card => !card.hidden));
  f.window.emit('beforeprint');
  assert(f.cards.slice(0, 2).every(card => card.querySelector().open));
  f.window.emit('afterprint');
  f.form.reset();
  assert.equal(f.count.textContent, '3 settings.');
});
