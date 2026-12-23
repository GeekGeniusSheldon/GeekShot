import { parse as parseToml } from 'smol-toml';
import { PAGES, TABS } from '../../../game/mods/menu/src/layout.ts';
import { laidOut } from '../../../game/mods/menu/src/view.ts';
import { publicGameText } from '../lib/public-copy.ts';

const escape = value => value.replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('>', '&gt;').replaceAll('"', '&quot;');
const slug = value => value.toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-|-$/g, '');

// The settings table of docs/user/graphics-and-controls.md: one line a menu row, its tab named on the tab's first line.
const TABLE = /^\| Tab \| Option \| Choices \| Default \|\r?\n\|[-| :]+\|\r?\n((?:\|[^\n]+\r?\n?)+)/m;

// The tabs a player sees, by the menu's keys (game/mods/menu/src/layout.ts), as the table names them; the Button
// mapping page's rows (controls_page) are listed with the Controls tab's, and another page's (Motion, DLSS 5 settings)
// on its link's line. The Debug tab is for testing, not here.
const TAB_NAMES = { display: 'Display', graphics: 'Graphics', gameplay: 'Gameplay', audio: 'Audio', controls: 'Controls',
  controls_page: 'Controls', nfc: 'NFC' };
// (the tabs whose cards are grouped under the menu's section titles; the others' are one group a tab)
const SECTIONED = ['Display', 'Graphics', 'Gameplay'];
const OTHER_TABS = ['Audio', 'Controls', 'NFC'];
// (a sectioned tab's lines need a default too, but Gameplay's, whose buttons have none)
const STRICT = ['Display', 'Graphics'];
// (a sectioned tab's cards' anchors: the rows Display took from Graphics keep theirs, `setting-<name>`; Gameplay's keep
// theirs, `setting-gameplay-<name>`)
const CARD_PREFIX = { Display: 'setting-', Graphics: 'setting-', Gameplay: 'setting-gameplay-' };
// (cards whose row was renamed: each keeps the anchor its first name gave it, so links to it still open)
const KEPT_IDS = { 'setting-controls-button-mapping': 'setting-controls-controls',
  'setting-controls-bindings': 'setting-controls-controls' };
// (rows that do a thing, with no choice to list: the banner's power menu's, as game/mods/menu/test/menu.test.ts's ACTIONS)
const ACTIONS = new Set(['Save', 'Restart', 'Quit']);
export const RESTART_BADGE = 'After a restart';

// What a row's cells say about when it shows or what sets it, as small badges on its card. A row the menu hides on some
// PCs (readMenuRows' `shown`) must match a `shown` rule, so a new condition in the menu fails the build until the table
// names it.
export const BADGES = [
  { test: /shown only on NVIDIA GPUs/i, label: 'NVIDIA GPUs only', shown: true },
  { test: /shown only on AMD GPUs/i, label: 'AMD GPUs only', shown: true },
  { test: /shown where DLSS runs/i, label: 'Where DLSS runs', shown: true },
  { test: /\bshown with NVIDIA DLSS\b/i, label: 'With NVIDIA DLSS', shown: true },
  { test: /\bshown with DLAA only\b/i, label: 'With DLAA', shown: true },
  { test: /\bshown only with NVIDIA's `nvngx_dlssnr\.dll`/i, label: 'With a DLSS 5 file', shown: true },
  { test: /\bshown only with both NVIDIA Streamline's files\b/i, label: "With Streamline's and NGX's DLSS FG files", shown: true },
  { test: /\bshown while DLSS 5 is On\b/i, label: 'While DLSS 5 is On', shown: true },
  { test: /\bshown while Frame generation is on\b/i, label: 'While Frame generation is on', shown: true },
  { test: /\bshown while Game frame rate cap is Custom\b/i, label: 'While Game frame rate cap is Custom', shown: true },
  { test: /\bshown while Dynamic resolution is On\b/i, label: 'While Dynamic resolution is On', shown: true },
  { test: /\bshown while Dynamic resolution is Off\b/i, label: 'While Dynamic resolution is Off', shown: true },
  { test: /\bshown unless the Upscaler fixes the render size\b/i, label: 'Unless the Upscaler fixes the render size', shown: true },
  { test: /\bshown while Frame generation is Fixed\b/i, label: 'While Frame generation is Fixed', shown: true },
  { test: /\bshown while Frame generation is Auto\b/i, label: 'While Frame generation is Auto', shown: true },
  { test: /\bshown with a CRT filter on\b/i, label: 'With a CRT filter on', shown: true },
  { test: /\bshown while Test microphone runs\b/i, label: 'While Test microphone runs', shown: true },
  { test: /\bnot shown in the menu for now\b/i, label: 'Not in the menu for now', shown: true },
  { test: /\bshown unless the Upscaler is Off\b/i, label: 'Unless the Upscaler is Off', shown: true },
  { test: /\bshown only on a GPU with ray tracing\b/i, label: 'GPUs with ray tracing', shown: true },
  { test: /\bshown on 24 and 25 December\b/i, label: 'On 24 and 25 December', shown: true },
  { test: /\bshown only on a GPU with attachment VRS and storage support\b/i, label: 'GPUs with VRS', shown: true },
  { test: /\bshown while adaptive Variable Rate Shading is active\b/i, label: 'While adaptive VRS is active', shown: true },
  { test: /\bshown while DualSense HD Haptics is On\b/i, label: 'While DualSense HD Haptics is On', shown: true },
  { test: /\bshown while Xbox direct rumble is On\b/i, label: 'While Xbox direct rumble is On', shown: true },
  { test: /\bused with HUD layout set to Custom\b/i, label: 'With HUD layout set to Custom', shown: true },
  { test: /\bshown while HUD layout is Middle 16:9 or Custom\b/i, label: 'While HUD layout is Middle 16:9 or Custom', shown: true },
  { test: /\bshown while Labels over chests and Skulltulas is On\b/i, label: 'While chest and Skulltula labels are on', shown: true },
  { test: /\bshown while the FPS counter is on\b/i, label: 'While the FPS counter is on', shown: true },
  { test: /\bshown while Enable cheats is on\b/i, label: 'While Enable cheats is on', shown: true },
  { test: /while HDR is on/i, label: 'While HDR is on', shown: true },
  { test: /\bwith HDR set to Native\b/i, label: 'With HDR on Native', shown: true },
  { test: /\bwith User selected\b/i, label: 'With User selected', shown: true },
  { test: /only in builds with/i, label: 'Depends on GPU and build', shown: true },
  { test: /\bonly once a benchmark has run\b/i, label: 'After a benchmark has run', shown: true },
  { test: /(?:quality )?preset (?:sets|turns) it/i, label: 'Set by quality presets', both: true },
  { test: /on the Bindings page/i, label: 'On the Bindings page' },
];

/// The system mods' manifests (each game/mods/*/mod.toml's text, read as TOML), in their folders' order: the menu's rows.
export function readManifests(texts) {
  return texts.map(text => parseToml(text));
}

// (the pages the table lists with a tab's rows, each page a section of its own: those that hold a section of a tab
// (layout.ts `from`), and the Customize pages of HDR and the HUD, which a link of their tab opens
// (game/mods/menu/test/menu.test.ts TABLE_PAGES); the FPS counter's and DLSS 5's pages ride on their links' lines)
const CUSTOMIZE_PAGES = ['hdr_custom', 'hud_custom'];
const linkTab = key => TABS.find(tab => tab.entries.some(entry => typeof entry === 'object' && 'link' in entry && entry.link === key));
const TABLE_PAGES = PAGES.flatMap(panel => {
  const tab = TAB_NAMES[panel.from?.tab ?? (CUSTOMIZE_PAGES.includes(panel.key) ? linkTab(panel.key)?.key : '')];
  return tab ? [{ panel, tab }] : [];
});

// (the menu's tabs and pages, and the links that show only while a row is on: layout.ts `shownWith`)
const PANELS = new Set([...TABS, ...PAGES].map(panel => panel.key));
const SHOWN_WITH = new Set([...TABS, ...PAGES].flatMap(panel => panel.entries)
  .flatMap(entry => typeof entry === 'object' && 'link' in entry && entry.shownWith ? [entry.link] : []));

/// The settings the manifests give the Insert menu, as the menu is given them: each one with a place, by its key, with
/// its page, section, anchor (after/before) and order. `shown` is false for a row the menu can hide on some PCs (needs,
/// shownIf or choiceNeeds, as game/mods/menu/test/menu.test.ts reads them).
function declarations(manifests) {
  const decls = [];
  for (const manifest of manifests) {
    for (const setting of manifest.settings || []) {
      const place = setting.place;
      if (!place) continue;
      if (!PANELS.has(place.tab) || !setting.id || !setting.label)
        throw new Error(`Unrecognized menu row: ${setting.id || setting.label} (${manifest.id})`);
      decls.push({ key: setting.id, page: place.tab, section: place.section || '', kind: setting.type,
        label: setting.label, help: setting.help || '', mod: manifest.id, after: place.after || null,
        before: place.before || null, order: place.order || 0, restart: setting.restart === true,
        shown: !setting.needs && !setting.shownIf && !setting.choiceNeeds });
    }
  }
  if (!decls.length) throw new Error('Missing menu rows');
  return decls;
}

// (of a link and a row of one name, the one the table's line is: "Opens ..." a link's)
const lineOf = (named, opens) => (named.length > 1 ? named.find(row => row.link === opens) : named[0]);

/// The menu's rows on the tabs the table lists, as the menu lays them out (view.ts laidOut, from layout.ts and the
/// manifests' declarations): each row, link, heading and own line with its tab's name, key, name, help, restart flag,
/// heading, its section's id (`section`, '' the tab's top) and `shown`, false for a row the menu can hide. The bindings'
/// grid has no lines of its own. The order is the menu's, which the settings table follows
/// (game/mods/menu/test/menu.test.ts), so readGraphicsSettings orders by the table.
export function readMenuRows(manifests) {
  const lines = laidOut(declarations(manifests), english => english).filter(line => line.kind !== 'binding');
  const rowOf = (line, tab, section) => ({ tab, key: line.key, name: line.label, help: line.help,
    restart: line.restart === true, link: line.kind === 'link', heading: line.kind === 'heading', section,
    shown: line.shown !== false && !SHOWN_WITH.has(line.key) });
  const rows = lines.filter(line => TAB_NAMES[line.page]).map(line => rowOf(line, TAB_NAMES[line.page], line.section));
  // (each such page's rows under a heading of the page's title, with its tab's)
  for (const { panel, tab } of TABLE_PAGES) {
    rows.push(rowOf({ kind: 'heading', key: panel.key, label: panel.label, help: '' }, tab, panel.key));
    rows.push(...lines.filter(line => line.page === panel.key && line.kind !== 'tab' && line.kind !== 'page')
      .map(line => rowOf(line, tab, panel.key)));
  }
  return rows;
}

/// The menu's own help for a card: what the row is. Its restart sentence is the card's badge instead.
const summaryOf = help => help.replace(/\s*Applies after (?:a )?restart\.?/g, '').trim();

// Choices and defaults have one maintained source, the settings page's table; names, order, sections, help and restarts
// come from the menu's rows (readMenuRows: the system mods' manifests, readManifests, as the menu lays them out). Fail on
// drift between them instead of publishing a wrong or partial list. Escaped table pipes remain cell content.
export function readGraphicsSettings(page, manifests) {
  const table = page.match(TABLE);
  if (!table) throw new Error('Missing the settings table');
  let tab = '';
  const tabs = [];   // (the tabs in the table's order: the menu's)
  const sectioned = new Map();
  const otherTabs = new Map();
  for (const line of table[1].trim().split('\n')) {
    const cells = line.trim().slice(1, -1).split(/(?<!\\)\|/).map(cell => cell.trim().replaceAll('\\|', '|'));
    if (cells.length !== 4) throw new Error('Changed settings table structure');
    tab = cells[0] || tab;
    const [, name, choices, defaultValue] = cells;
    if (tab === 'Debug' || (!name && !SECTIONED.includes(tab))) continue;
    if (!tabs.includes(tab)) tabs.push(tab);
    if (SECTIONED.includes(tab)) {
      if (!name || !choices || (!defaultValue && STRICT.includes(tab))) throw new Error(`Incomplete ${tab.toLowerCase()} setting`);
      if (!sectioned.has(tab)) sectioned.set(tab, []);
      sectioned.get(tab).push({ name, choices, defaultValue: defaultValue || '—' });
      continue;
    }
    if (!otherTabs.has(tab)) otherTabs.set(tab, []);
    const id = `setting-${slug(tab)}-${slug(name)}`;
    // (a page's link and a row may share a name (the Controls tab's Keyboard): the link's card its own id)
    otherTabs.get(tab).push({ name, choices, defaultValue: defaultValue || '—', opens: /^Opens /.test(choices),
      id: KEPT_IDS[id] ?? id });
  }
  for (const tabSettings of otherTabs.values())
    for (const setting of tabSettings)
      if (setting.opens && tabSettings.some(other => other !== setting && other.name === setting.name)) setting.id += '-page';
  if (!sectioned.get('Graphics')?.length) throw new Error('No Graphics settings in the table');
  if (tabs.some(name => !Object.values(TAB_NAMES).includes(name))) throw new Error('The settings table has an unknown tab');

  const rows = readMenuRows(manifests);
  const withSource = (setting, tabName) => {
    const named = rows.filter(row => !row.heading && row.tab === tabName && row.name === setting.name);
    const row = lineOf(named, setting.opens === true);
    if (!row) throw new Error(`table/menu ${tabName} coverage mismatch at ${setting.name}`);
    // (the table says "after a restart" exactly where the menu's row takes one)
    if (/after a restart/i.test(setting.choices) !== row.restart) throw new Error(`table/menu restart mismatch at ${setting.name}`);
    const badges = BADGES.filter(badge => badge.test.test(badge.both ? `${setting.choices} ${setting.defaultValue}` : setting.choices));
    if (!row.shown && !badges.some(badge => badge.shown)) {
      throw new Error(`The table names no condition for ${setting.name}, which the menu shows only on some PCs`);
    }
    return { ...setting, summary: summaryOf(row.help), restart: row.restart, badges: badges.map(badge => badge.label) };
  };

  // A sectioned tab (Display, Graphics, Gameplay): the table's lines, in the menu's order (game/mods/menu/test/menu.test.ts
  // holds the table to the menu's layout), under the menu's section titles; rows before its first section (a mod's placed
  // on the tab with none) are a group of the tab's name.
  const groupsOf = tabName => {
    const tabRows = rows.filter(row => row.tab === tabName);
    const titles = new Map(tabRows.filter(row => row.heading).map(row => [row.section, row.name]));
    const settings = sectioned.get(tabName) || [];
    const groups = [];
    for (const setting of settings) {
      const opens = /^Opens /.test(setting.choices);
      const named = tabRows.filter(row => !row.heading && row.name === setting.name);
      const row = lineOf(named, opens);
      if (!row) throw new Error(`table/menu ${tabName} coverage mismatch at ${setting.name}`);
      if (!groups.length || row.section !== groups.at(-1).section) {
        if ((row.section && !titles.has(row.section)) || groups.some(group => group.section === row.section))
          throw new Error(`table/menu ${tabName} order mismatch at ${row.name}`);
        groups.push({ name: row.section ? titles.get(row.section) : tabName, section: row.section, settings: [] });
      }
      const { opens: _opens, ...card } = withSource({ ...setting, opens }, tabName);
      // (a page's link and a row may share a name: the link's card its own id)
      groups.at(-1).settings.push({ ...card, id: `${CARD_PREFIX[tabName]}${slug(row.name)}${row.link && named.length > 1 ? '-page' : ''}` });
    }
    const listed = new Set(settings.map(setting => setting.name));
    const unlisted = tabRows.find(row => !row.heading && !listed.has(row.name) && !ACTIONS.has(row.name));
    if (unlisted) throw new Error(`table/menu ${tabName} coverage mismatch at ${unlisted.name}`);
    const sections = new Set(tabRows.filter(row => !row.heading && row.section).map(row => row.section));
    if ([...sections].some(section => !groups.some(group => group.section === section)))
      throw new Error(`table/menu ${tabName} coverage mismatch`);
    return groups.map(({ section: _section, ...group }) => ({ ...group, tab: tabName, id: `settings-${slug(group.name)}` }));
  };

  // The other tabs: every row the menu has there, and nothing it has not
  for (const tabName of OTHER_TABS) {
    const listed = (otherTabs.get(tabName) || []).map(setting => setting.name).sort();
    const source = rows.filter(row => !row.heading && row.tab === tabName && !ACTIONS.has(row.name)).map(row => row.name).sort();
    if (listed.join('\n') !== source.join('\n')) {
      const only = (a, b) => a.filter(name => !b.includes(name)).join(', ') || 'none';
      throw new Error(`table/menu ${tabName} coverage mismatch: the table alone has ${only(listed, source)}; the menu alone has ${only(source, listed)}`);
    }
  }
  // (the tabs in the table's order, the menu's: a sectioned tab's groups, one group for each other tab)
  return tabs.flatMap(name => (SECTIONED.includes(name) ? groupsOf(name) : [{ name, tab: name, id: `settings-${slug(name)}`,
    settings: otherTabs.get(name).map(setting => {
      const { opens: _opens, ...card } = withSource(setting, name);
      return card;
    }) }]));
}

// (choices this short show on their row; longer ones fold away)
export const SHORT_CHOICES = 120;

/// The settings page with its table replaced by the cards: one table, read and replaced in place.
export async function formatGraphicsSettings(text, manifests, processor) {
  const table = text.match(TABLE);
  if (!table) throw new Error('Missing the settings table');
  if (text.slice(table.index + table[0].length).match(TABLE)) throw new Error('Expected one settings table');
  const groups = readGraphicsSettings(text, manifests);
  const count = groups.reduce((sum, group) => sum + group.settings.length, 0);
  const inline = async value => (await processor.render(publicGameText(value))).code.trim().replace(/^<p>([\s\S]*)<\/p>$/, '$1');
  // (the tabs in the menu's order, each with its groups: a sectioned tab's sections, one group for each other tab)
  const tabs = [];
  for (const group of groups) {
    if (tabs.at(-1)?.name !== group.tab) tabs.push({ name: group.tab, groups: [] });
    tabs.at(-1).groups.push(group);
  }
  // (a tab of one group takes that group's id, so links to it keep working; a sectioned tab has its own)
  const tabId = tab => tab.groups.length === 1 && tab.groups[0].name === tab.name ? tab.groups[0].id : `settings-${slug(tab.name)}`;
  const rendered = [];
  for (const tab of tabs) {
    const sections = [];
    for (const group of tab.groups) {
      const titled = group.name !== tab.name;
      const level = titled ? 5 : 4;
      const cards = [];
      for (const setting of group.settings) {
        const badges = [...(setting.restart ? [RESTART_BADGE] : []), ...setting.badges];
        const choices = await inline(setting.choices);
        const short = setting.choices.length <= SHORT_CHOICES;
        // (one row a setting: its name and badges, what it does with its choices, then its default)
        cards.push(`<article class="graphics-row" data-setting>
<div class="graphics-name"><h${level} id="${setting.id}"><a href="#${setting.id}">${escape(publicGameText(setting.name))}</a></h${level}>
${badges.length ? `<ul class="graphics-badges" aria-label="Conditions">${badges.map(badge => `<li${badge === RESTART_BADGE ? ' class="graphics-badge-restart"' : ''}>${escape(badge)}</li>`).join('')}</ul>` : ''}</div>
<div class="graphics-about">${setting.summary ? `<p class="graphics-summary">${escape(publicGameText(setting.summary))}</p>` : ''}
${short ? `<p class="graphics-choices"><span>Choices</span> ${choices}</p>` : `<details><summary>All choices and details</summary><p>${choices}</p></details>`}</div>
<p class="graphics-default"><span>Default</span> ${await inline(setting.defaultValue)}</p>
</article>`);
      }
      sections.push(`<section class="graphics-group" data-settings-group="${group.id}">
${titled ? `<h4 class="graphics-section-title" id="${group.id}">${escape(group.name)}</h4>\n` : ''}<div class="graphics-list">${cards.join('\n')}</div>
</section>`);
    }
    rendered.push(`<section class="graphics-tab-block" data-settings-tab="${tabId(tab)}">
<h3 class="graphics-tab-title" id="${tabId(tab)}">${escape(tab.name)} <span>tab</span></h3>
${sections.join('\n')}
</section>`);
  }
  // (a row of links, one a tab, to its part of the list)
  const jump = `<nav class="graphics-tabs" aria-label="Settings tabs"><ul>${tabs.map(tab => `<li><a href="#${tabId(tab)}">${escape(tab.name)}</a></li>`).join('')}</ul></nav>`;
  const icon = '<svg aria-hidden="true" viewBox="0 0 24 24" width="20" height="20" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round"><circle cx="11" cy="11" r="7"/><path d="m20 20-3.5-3.5"/></svg>';
  return text.slice(0, table.index) + `<div class="graphics-settings" data-graphics-settings>
${jump}
<form class="graphics-search" data-settings-filters hidden role="search" aria-label="Settings">
<label>${icon}<span class="sr-only">Find a setting</span><input type="search" name="query" placeholder="Find a setting: DLSS, HDR, rumble, restart…" autocomplete="off" spellcheck="false" aria-controls="graphics-results" /></label>
</form>
<p class="graphics-count" data-settings-count role="status" aria-live="polite">${count} settings.</p>
<p class="graphics-empty" data-settings-empty hidden>No settings match. Try another word.</p>
<div id="graphics-results">${rendered.join('\n')}</div>
</div>
` + text.slice(table.index + table[0].length);
}
