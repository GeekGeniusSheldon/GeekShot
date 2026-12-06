import test from 'node:test';
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { sectionsAt, formatInstallHub } from '../src/repo-docs/format-install.ts';
import { CHANNELS } from '../src/lib/launcher-view.ts';
import { formatCommonIssues, headingId, legacyAnchors } from '../src/repo-docs/format-common-issues.ts';
import { revealManualTarget } from '../src/lib/manual-navigation.ts';

test('sections do not split headings inside backtick or tilde code fences', () => {
  const source = 'Introduction\n## First\n```sh\n## A shell comment\n```\n~~~text\n## Another example\n~~~\n## Second\nDone\n';
  const sections = sectionsAt(source, 2);
  assert.deepEqual(sections.map(section => section.title), ['', 'First', 'Second']);
  assert.equal(sections.map(section => section.heading + section.body).join(''), source);
});

test('installation hub retains source sections and links', () => {
  const source = 'Welcome\n\n## Windows\n[Instructions](../README.md#on-windows)\n\n## Linux\nChoose your platform.\n';
  const formatted = formatInstallHub(source);
  for (const line of source.split('\n').filter(Boolean)) assert(formatted.includes(line));
  assert.equal((formatted.match(/class="install-hub-card"/g) || []).length, 2);
});

test('the launcher download buttons get a channel picker, hidden until a script runs it, and places to fill in', async () => {
  const source = await readFile(new URL('../../docs/user/getting-started.md', import.meta.url), 'utf8');
  const page = source.replace(/https:\/\/longshot\.magicbean\.dev\//g, '/');
  const formatted = formatInstallHub(page);
  assert.equal((formatted.match(/data-launcher-channel /g) || []).length, 1);
  assert.match(formatted, /<div class="launcher-channel" role="radiogroup" aria-labelledby="launcher-channel-label" data-launcher-channel hidden>[\s\S]*<\/p>\n<\/div>\n<p class="launcher-version">[\s\S]*<\/p>\n<div class="download-buttons">/);
  assert.match(formatted, /data-launcher-version role="status"/);
  assert.match(formatted, /The launcher builds Longshot on your PC from your own copy of the game/);
  for (const c of CHANNELS) assert(formatted.includes(`value="${c}"`), `Missing channel: ${c}`);
  assert.equal((formatted.match(/ checked>/g) || []).length, 0);
  assert(!formatted.includes('data-note'));
  assert(formatted.includes('Stable is the recommended way to play.'));   // (one note, whichever channel is chosen)
  // (both buttons main ones as built, each naming its kind for the Worker and the script)
  assert.match(formatted, /<a class="button primary" href="\/download\/launcher\/windows" data-launcher-kind="windows">/);
  assert.match(formatted, /<a class="button primary" href="\/download\/launcher\/linux" data-launcher-kind="linux">/);
  // (no blank line inside, so Markdown keeps it one HTML block)
  assert(!/data-launcher-channel[\s\S]*\n\n[\s\S]*class="download-buttons"/.test(formatted));
  assert(!formatInstallHub('## Elsewhere\n- [Other](/download/other)\n').includes('launcher-channel'));
  // (the SHA-256s' place, at the end of the download card)
  assert.match(formatted, /data-launcher-hashes>[\s\S]*?<\/div>\n\n<\/div>/);
});

test('each OS\'s notes are a fold of their own, open as built; the Linux command is a code block', async () => {
  const source = await readFile(new URL('../../docs/user/getting-started.md', import.meta.url), 'utf8');
  const formatted = formatInstallHub(source.replace(/https:\/\/longshot\.magicbean\.dev\//g, '/'));
  assert.match(formatted, /<details class="install-os" data-os="windows" open>\n<summary>Windows<\/summary>\n\n[A-Z]/);
  assert.match(formatted, /<details class="install-os" data-os="linux" open>\n<summary>Linux[^<]*<\/summary>\n\n[A-Z]/);
  // (a pattern matching the AppImage's current name and its old one)
  assert.match(formatted, /\n```sh\nchmod \+x LongshotLauncher-\*\.AppImage\n```\n/);
  // (the notes' links kept)
  const notes = source.match(/\*\*Windows:\*\*[\s\S]*?(?=\n## )/)![0];
  for (const link of notes.matchAll(/\]\(([^)]+)\)/g)) assert(formatted.includes(link[1].replace('https://longshot.magicbean.dev/', '/')), link[1]);
  const sample = '## Get it\n- [Download for Windows](/download/launcher/windows)\n\n**Linux:** open it, or run\n`chmod +x LongshotLauncher-*-x86_64.AppImage`. **Then** go.\n';
  assert.match(formatInstallHub(sample), /Open it, or run this in the folder you downloaded it to:\n\n```sh\nchmod \+x LongshotLauncher-\*\.AppImage\n```\n\n\*\*Then\*\* go\./);
});

test('symptom cards keep every line of the help page, its anchors and the old topic anchors', async () => {
  const source = await readFile(new URL('../../docs/user/common-issues.md', import.meta.url), 'utf8');
  const page = source.replace(/^# .+\n/m, '');
  const formatted = formatCommonIssues(page);
  const groups = sectionsAt(page, 2).slice(1, -1);
  const problems = groups.flatMap(group => sectionsAt(group.body, 3).slice(1));
  assert.equal(groups.length, 6);
  assert.equal((formatted.match(/class="issue-card"/g) || []).length, problems.length);
  assert.equal((formatted.match(/class="issue-search"/g) || []).length, problems.length);
  // Every group and problem keeps the anchor Forgejo gives its heading, and the finder links to each one.
  for (const section of [...groups, ...problems]) {
    const id = headingId(section.title);
    assert.equal((formatted.match(new RegExp(`id="${id}"`, 'g')) || []).length, 1, `Missing anchor: ${id}`);
    assert(formatted.includes(`href="#${id}"`), `Not in the finder: ${id}`);
  }
  assert(formatted.includes('id="still-stuck"'));
  // Links to the page's topics before it was grouped still land on the problem or group that replaced each one.
  for (const [legacy, target] of legacyAnchors) {
    assert(formatted.includes(`id="${legacy}"`), `Lost old anchor: ${legacy}`);
    assert(formatted.includes(`id="${target}"`), `Old anchor ${legacy} points nowhere: ${target}`);
  }
  // Every line of the problems and of "Still stuck?" is on the page.
  for (const line of sectionsAt(page, 2).slice(1).flatMap(section => section.body.split('\n'))) {
    if (line.trim() && !/^#{3} /.test(line)) assert(formatted.includes(line), `Lost content: ${line}`);
  }
  assert.throws(() => formatCommonIssues(page.replace('## Downloads and antivirus', '## Unknown group')), /structure changed/);
  assert.throws(() => formatCommonIssues(page.replace('- [Starting the game](#starting-the-game)\n', '')), /group list changed/);
  assert.throws(() => formatCommonIssues(page.replace('[Search language reports]', 'Search language reports')),
    /problem structure changed: The game is in the wrong language/);
  assert.throws(() => formatCommonIssues(page.replace(/## Still stuck\?[\s\S]*/, '## Still stuck?\n\nAsk on Discord.\n')), /Still stuck/);
});

test('a legacy symptom link opens its native card, including nested help targets', () => {
  const outer = { tagName: 'DETAILS', open: false, parentElement: null };
  const inner = { tagName: 'DETAILS', open: false, parentElement: outer };
  revealManualTarget({ parentElement: inner, closest: () => null });
  assert.equal(outer.open, true);
  assert.equal(inner.open, true);
});
