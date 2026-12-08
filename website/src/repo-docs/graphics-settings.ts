import { parse as parseToml } from 'smol-toml';
import { PAGES, TABS } from '../../../game/mods/menu/src/layout.ts';
import { laidOut } from '../../../game/mods/menu/src/view.ts';
import { publicGameText } from '../lib/public-copy.ts';

const escape = value => value.replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('>', '&gt;').replaceAll('"', '&quot;');
const slug = value => value.toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-|-$/g, '');

// The settings table of docs/user/graphics-and-controls.md: one line a menu row, its tab named on the tab's first line.
const TABLE = /^\| Tab \| Option \| Choices \| Default \|\r?\n\|[-| :]+\|\r?\n((?:\|[^\n]+\r?\n?)+)/m;

// The tabs a player sees, by the menu's keys (game/mods/menu/src/layout.ts), as the table names them; the Controls page's
// rows (controls_page) are listed with the Controls tab's, and another page's (Motion, DLSS 5 settings) on its link's
// line. The Debug tab is for testing, not here.
const TAB_NAMES = { graphics: 'Graphics', audio: 'Audio', gameplay: 'Gameplay', controls: 'Controls', controls_page: 'Controls', nfc: 'NFC' };
const OTHER_TABS = ['Audio', 'Gameplay', 'Controls', 'NFC'];
const ACTIONS = new Set(['Save', 'Restart', 'Quit']);   // (rows that do a thing, with no choice to list)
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
  { test: /\bshown while DualSense HD Haptics is On\b/i, label: 'While DualSense HD Haptics is On', shown: true },
  { test: /\bshown while Xbox direct rumble is On\b/i, label: 'While Xbox direct rumble is On', shown: true },
  { test: /\bused with HUD layout set to Custom\b/i, label: 'With HUD layout set to Custom', shown: true },
  { test: /while HDR is on/i, label: 'While HDR is on', shown: true },
  { test: /\bwith HDR set to Native\b/i, label: 'With HDR on Native', shown: true },
  { test: /\bwith User selected\b/i, label: 'With User selected', shown: true },
  { test: /only in builds with/i, label: 'Depends on GPU and build', shown: true },
  { test: /(?:quality )?preset (?:sets|turns) it/i, label: 'Set by quality presets', both: true },
  { test: /on the Controls page/i, label: 'On the Controls page' },
];

/// The system mods' manifests (each game/mods/*/mod.toml's text, read as TOML), in their folders' order: the menu's rows.
export function readManifests(texts) {
  return texts.map(text => parseToml(text));
}

// (the pages that hold a section of the Graphics tab, layout.ts `from`: the table lists their rows with the tab's, each
// page a section of its own)
const GRAPHICS_PAGES = PAGES.filter(panel => panel.from?.tab === 'graphics');
const GRAPHICS_PAGE_KEYS = new Set(GRAPHICS_PAGES.map(panel => panel.key));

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
  // (each Graphics page's rows under a heading of the page's title)
  for (const page of GRAPHICS_PAGES) {
    rows.push(rowOf({ kind: 'heading', key: page.key, label: page.label, help: '' }, 'Graphics', page.key));
    rows.push(...lines.filter(line => line.page === page.key && line.kind !== 'tab' && line.kind !== 'page')
      .map(line => rowOf(line, 'Graphics', page.key)));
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
  const settings = [];
  const otherTabs = new Map();
  for (const line of table[1].trim().split('\n')) {
    const cells = line.trim().slice(1, -1).split(/(?<!\\)\|/).map(cell => cell.trim().replaceAll('\\|', '|'));
    if (cells.length !== 4) throw new Error('Changed settings table structure');
    tab = cells[0] || tab;
    const [, name, choices, defaultValue] = cells;
    if (tab !== 'Graphics') {
      if (tab === 'Debug' || !name) continue;
      if (!otherTabs.has(tab)) otherTabs.set(tab, []);
      // (a page's link and a row may share a name (the Controls tab's Keyboard): the link's card its own id)
      otherTabs.get(tab).push({ name, choices, defaultValue: defaultValue || '—', opens: /^Opens /.test(choices),
        id: `setting-${slug(tab)}-${slug(name)}` });
      continue;
    }
    if (!name || !choices || !defaultValue) throw new Error('Incomplete graphics setting');
    settings.push({ name, choices, defaultValue });
  }
  for (const tabSettings of otherTabs.values())
    for (const setting of tabSettings)
      if (setting.opens && tabSettings.some(other => other !== setting && other.name === setting.name)) setting.id += '-page';
  if (!settings.length) throw new Error('No Graphics settings in the table');
  if ([...otherTabs.keys()].some(name => !Object.values(TAB_NAMES).includes(name))) throw new Error('The settings table has an unknown tab');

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

  // The Graphics tab: the table's lines, in the menu's order (game/mods/menu/test/menu.test.ts holds the table to the menu's
  // layout), under the menu's section titles. The rows before the first section are the Quality preset's group.
  const graphics = rows.filter(row => row.tab === 'Graphics');
  const titles = new Map(graphics.filter(row => row.heading).map(row => [row.section, row.name]));
  const groups = [{ name: 'Quality preset', section: '', settings: [] }];
  for (const setting of settings) {
    const opens = /^Opens /.test(setting.choices);
    const named = graphics.filter(row => !row.heading && row.name === setting.name);
    const row = lineOf(named, opens);
    if (!row) throw new Error(`table/menu graphics coverage mismatch at ${setting.name}`);
    if (row.section !== groups.at(-1).section) {
      if (!titles.has(row.section) || groups.some(group => group.section === row.section)) throw new Error(`table/menu graphics order mismatch at ${row.name}`);
      groups.push({ name: titles.get(row.section), section: row.section, settings: [] });
    }
    const { opens: _opens, ...card } = withSource({ ...setting, opens }, 'Graphics');
    // (a page's link and a row may share a name (HDR): the link's card its own id)
    groups.at(-1).settings.push({ ...card, id: `setting-${slug(row.name)}${row.link && named.length > 1 ? '-page' : ''}` });
  }
  const listed = new Set(settings.map(setting => setting.name));
  const unlisted = graphics.find(row => !row.heading && !listed.has(row.name));
  if (unlisted) throw new Error(`table/menu graphics coverage mismatch at ${unlisted.name}`);
  if (groups.some(group => !group.settings.length) || groups.length - 1 !== titles.size) throw new Error('table/menu graphics coverage mismatch');

  // The other tabs: every row the menu has there, and nothing it has not
  for (const tabName of OTHER_TABS) {
    const listed = (otherTabs.get(tabName) || []).map(setting => setting.name).sort();
    const source = rows.filter(row => !row.heading && row.tab === tabName && !ACTIONS.has(row.name)).map(row => row.name).sort();
    if (listed.join('\n') !== source.join('\n')) {
      const only = (a, b) => a.filter(name => !b.includes(name)).join(', ') || 'none';
      throw new Error(`table/menu ${tabName} coverage mismatch: the table alone has ${only(listed, source)}; the menu alone has ${only(source, listed)}`);
    }
  }
  return [
    ...groups.map(({ section: _section, ...group }) => ({ ...group, tab: 'Graphics', id: `settings-${slug(group.name)}` })),
    ...[...otherTabs].map(([name, tabSettings]) => ({ name, tab: name, id: `settings-${slug(name)}`,
      settings: tabSettings.map(setting => {
        const { opens: _opens, ...card } = withSource(setting, name);
        return card;
      }) })),
  ];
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
  // (the tabs in the menu's order, each with its groups: the Graphics tab's sections, one group for each other tab)
  const tabs = [];
  for (const group of groups) {
    if (tabs.at(-1)?.name !== group.tab) tabs.push({ name: group.tab, groups: [] });
    tabs.at(-1).groups.push(group);
  }
  // (a tab of one group takes that group's id, so links to it keep working; the Graphics tab has its own)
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
