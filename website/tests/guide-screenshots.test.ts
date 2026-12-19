import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtemp, readFile, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { pathToFileURL } from 'node:url';
import { repoAssets, repositoryAssets } from '../src/repo-docs/assets.ts';
import { renderPage } from '../src/repo-docs/pages.ts';
import { modsUrl } from '../src/site.ts';
import { createMarkdownProcessor } from '@astrojs/markdown-remark';
import { rehypeKeyboardScroll } from '../src/repo-docs/keyboard-scroll.ts';

test('guide tables retain headers and are keyboard reachable without JavaScript', async () => {
  const processor = await createMarkdownProcessor({ rehypePlugins: [rehypeKeyboardScroll] });
  for (const page of ['settings', 'saves']) {
    const { markdown } = await renderPage(page);
    const { code } = await processor.render(markdown);
    for (const [block] of code.matchAll(/<pre\b[^>]*>/g)) assert.match(block, /tabindex="0"/);
    const tables = [...code.matchAll(/<table\b[^>]*>[\s\S]*?<\/table>/g)];
    assert.ok(tables.length > 0, page);
    for (const [table] of tables) {
      assert.match(table, /^<table tabindex="0" aria-label="[^"]+ — data table" data-scroll-label="[^"]+ — data table">/);
      assert.doesNotMatch(table, /<th>\s*<\/th>/);
      assert.match(table, /<thead>[\s\S]*<th>[^<]+<\/th>/);
    }
  }
});

// A filesystem URL must be decoded: otherwise a checkout under "New Volume"
// writes into a literal New%20Volume directory and serves broken image URLs.
test('guide images copy unchanged into a public directory containing spaces', async () => {
  const dir = await mkdtemp(path.join(tmpdir(), 'longshot guide assets '));
  try {
    await repoAssets().hooks['astro:config:setup']({ config: { publicDir: pathToFileURL(dir + path.sep) } } as never);
    for (const [source, target] of Object.entries(repositoryAssets)) {
      assert.deepEqual(await readFile(path.join(dir, target)), await readFile(path.resolve('..', source)), source);
    }
  } finally { await rm(dir, { recursive: true, force: true }); }
});

test('canonical guide images resolve to this site, with descriptive alt text', async () => {
  for (const [page, files] of Object.entries({
    install: ['launcher-welcome.png', 'launcher-build.png'],
    mods: ['launcher-mods.png'],
    'mod-packs': ['launcher-mod-packs.png', 'launcher-mod-pack-export.png'],
    saves: ['launcher-manage-saves.png', 'launcher-saves.png', 'launcher-import.png', 'launcher-import-confirm.png'],
  })) {
    const { markdown } = await renderPage(page);
    const { code } = await (await createMarkdownProcessor()).render(markdown);
    for (const file of files) {
      const asset = `/docs/user/images/guide/${file}`;
      const image = markdown.split('\n').find(line => line.includes(file) && line.trimStart().startsWith('!['));
      assert.match(image ?? '', /^\s*!\[[^\]]{20,}\]\(/, `${file}: descriptive alt text`);
      assert.ok(image?.trim().endsWith(`(${asset})`), `${file}: canonical image path`);
      assert.ok(code.includes(`src="${asset}"`), `${file}: rendered image`);
      assert.ok(code.includes(`href="${asset}"`), `${file}: full-size link`);
    }
  }
});

test('transfer illustrations remain within the action they explain', async () => {
  const { markdown } = await renderPage('saves');
  const { code } = await (await createMarkdownProcessor()).render(markdown);
  const items = [...code.matchAll(/<li>([\s\S]*?)<\/li>/g)].map(match => match[1]);
  const chooser = items.find(item => item.includes('launcher-import.png'));
  const confirmation = items.find(item => item.includes('launcher-import-confirm.png'));
  assert.ok(chooser?.includes('Open folder') && chooser?.includes('Open file'));
  assert.ok(confirmation?.includes('backed up first'));
  assert.ok(confirmation?.includes('When the source and destination are correct'));
  assert.ok(!chooser?.includes('launcher-import-confirm.png'));
  assert.ok(!confirmation?.includes('Start Longshot and load your save'));
});

test('the Mods guide leads to the local pack walkthrough and both index actions', async () => {
  const mods = await renderPage('mods');
  const packs = await renderPage('mod-packs');
  assert.ok(mods.markdown.includes('](/mod-packs/)'));
  assert.ok(packs.markdown.includes('](https://longshot-mods.magicbean.dev/packs/)'));
  assert.ok(packs.markdown.includes('](https://longshot-mods.magicbean.dev/packs/submit/)'));
});

test('the Mods guide opens with its card to Longshot Mods, outside the contents and search', async () => {
  const { markdown } = await renderPage('mods');
  const { code } = await (await createMarkdownProcessor()).render(markdown);
  const card = code.match(/<section class="mods-site\b[^>]*>[\s\S]*?<\/section>/)?.[0];
  assert.ok(card, 'the card is there');
  // (a blank line in it would end Markdown's HTML block: the rest comes back wrapped in a <p> of Markdown's own,
  // which takes the button out of the card's grid; each of the card's own paragraphs has a class)
  assert.doesNotMatch(card, /<p>/, 'the card is one whole block');
  assert.ok(code.trimStart().startsWith(card), 'the card comes before the guide');
  assert.ok(card.includes(`href="${modsUrl}"`));
  assert.match(card, /^<section\b[^>]*\sdata-pagefind-ignore\b/);
  // (its title is no heading, so the page's table of contents stays the guide's)
  assert.doesNotMatch(card, /<h[1-6]\b/);
});
