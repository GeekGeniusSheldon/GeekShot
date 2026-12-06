// /install/ as the Worker fills it in (src/lib/install-page.ts), run in workerd (Miniflare) for its HTMLRewriter, on the
// page made from the real docs/user/getting-started.md. Forgejo is a stand-in: no network.
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { build } from 'esbuild';
import { Miniflare, convertV4MiniflareOptions } from 'miniflare';
import { createMarkdownProcessor } from '@astrojs/markdown-remark';
import { renderPage } from '../src/repo-docs/pages.ts';
import { hashList } from '../src/lib/install-page.ts';
import { validateLauncherVersions } from '../src/lib/launcher-view.ts';

const { markdown } = await renderPage('install');
const { code } = await (await createMarkdownProcessor()).render(markdown);
const PAGE = `<!doctype html><html><body><main>${code}</main></body></html>`;

const FORGE = 'https://git.magicbean.dev';
const release = (repo: string, tag: string, prerelease: boolean, files: [string, number][]) => ({
  tag_name: tag, draft: false, prerelease, html_url: `${FORGE}/${repo}/releases/tag/${tag}`,
  assets: files.map(([name, size]) => ({ name, size, browser_download_url: `${FORGE}/${repo}/releases/download/${tag}/${name}` })),
});
const L = 'MagicBeanDev/LongshotLauncher';
const LAUNCHER = [
  // (launcher v1.3.1 as released: its old file names, and its real SHA256SUMS and signature, tests/fixtures/)
  release(L, 'v1.3.1', false, [['LongshotLauncher-v1.3.1-windows-x64-setup.exe', 104 * 1048576], ['LongshotLauncher-v1.3.1-windows-x64-portable.zip', 90 * 1048576],
    ['LongshotLauncher-v1.3.1-x86_64.AppImage', 39 * 1048576], ['SHA256SUMS', 300], ['SHA256SUMS.sig', 100]]),
  // (a v2 nightly: the current names beside the old ones)
  release(L, 'nightly-12-aaaaaaaa', true, [['LongshotLauncher-nightly-12-aaaaaaaa-windows-x64.exe', 50 * 1048576],
    ['LongshotLauncher-nightly-12-aaaaaaaa-windows-x64-setup.exe', 50 * 1048576], ['LongshotLauncher-nightly-12-aaaaaaaa-linux-x64.AppImage', 40 * 1048576],
    ['LongshotLauncher-nightly-12-aaaaaaaa-x86_64.AppImage', 40 * 1048576]]),
];
const GAMES = [release('MagicBeanDev/Longshot', 'v3.2.0', false, []), release('MagicBeanDev/Longshot', 'nightly-90-bbbbbbbb', true, [])];
const SUMS = readFileSync(new URL('./fixtures/launcher-SHA256SUMS', import.meta.url));
const SIG = readFileSync(new URL('./fixtures/launcher-SHA256SUMS.sig', import.meta.url));

const worker = (await build({
  stdin: { contents: `import { serveInstallPage } from ${JSON.stringify(fileURLToPath(new URL('../src/lib/install-page.ts', import.meta.url)))};
    export default { fetch: (request, env, ctx) => serveInstallPage(request, env, ctx) };`, resolveDir: fileURLToPath(new URL('.', import.meta.url)), loader: 'ts' },
  bundle: true, format: 'esm', platform: 'neutral', write: false, logLevel: 'silent',
})).outputFiles[0].text;

/** GET /install/ from the Worker, with Forgejo answering as forge says (null: as it really would, from the lists above) */
async function install(forge: (url: string) => Response | null = () => null) {
  // (Miniflare 5 takes its earlier options through convertV4MiniflareOptions)
  const mf = new Miniflare(convertV4MiniflareOptions({
    modules: true, script: worker, compatibilityDate: '2026-11-01', cacheAPI: false,
    serviceBindings: { ASSETS: () => new Response(PAGE, { headers: { 'Content-Type': 'text/html; charset=utf-8', ETag: '"built"' } }) },
    outboundService: (request) => {
      const url = request.url;
      const own = forge(url);
      if (own) return own;
      if (!url.startsWith('https://git-cdn.magicbean.dev/')) return new Response('not the CDN', { status: 500 });
      if (url.includes(`/repos/${L}/releases?`)) return Response.json(LAUNCHER);
      if (url.includes('/repos/MagicBeanDev/Longshot/releases?')) return Response.json(GAMES);
      if (url.endsWith('/SHA256SUMS')) return new Response(SUMS);
      if (url.endsWith('/SHA256SUMS.sig')) return new Response(SIG);
      return new Response('', { status: 404 });
    },
  }));
  try {
    const response = await mf.dispatchFetch('https://longshot.magicbean.dev/install/');
    return { status: response.status, headers: response.headers, html: await response.text() };
  } finally { await mf.dispose(); }
}

test('the built install page has every place the Worker fills in', () => {
  for (const place of ['data-launcher-channel', 'data-launcher-version', 'data-launcher-kind="windows"', 'data-launcher-kind="linux"', 'data-launcher-hashes']) {
    assert(PAGE.includes(place), place);
  }
});

test('the Worker fills in every place: the version, both buttons, the picker\'s versions and the SHA-256s', async () => {
  const { status, headers, html } = await install();
  assert.equal(status, 200);
  assert.equal(headers.get('Cache-Control'), 'public, max-age=60');
  assert.equal(headers.get('ETag'), null);
  assert.equal(headers.get('Vary'), null);
  // (the version line)
  assert.match(html, /<span data-launcher-version="" role="status">Longshot Launcher v1\.3\.1 · For Longshot v3\.2\.0<\/span>/);
  assert(!html.includes('Enable JavaScript to see the current launcher version.'));
  // (each button pinned to the stable release's file through the CDN, with its format and size; both still main ones)
  const cdn = `https://git-cdn.magicbean.dev/${L}/releases/download/v1.3.1/`;
  assert.match(html, new RegExp(`<a class="button primary" href="${cdn}LongshotLauncher-v1\\.3\\.1-windows-x64-setup\\.exe" data-launcher-kind="windows">Download for Windows<small>EXE · 104 MB</small></a>`));
  assert.match(html, new RegExp(`<a class="button primary" href="${cdn}LongshotLauncher-v1\\.3\\.1-x86_64\\.AppImage" data-launcher-kind="linux">Download for Linux<small>AppImage · 39 MB</small></a>`));
  assert(!/href="\/download\/launcher\//.test(html));
  // (the versions for the channel picker, escaped in the attribute, the nightly on its current file names)
  const attribute = html.match(/data-launcher-versions="([^"]*)"/)![1].replaceAll('&quot;', '"').replaceAll('&amp;', '&');
  const versions = validateLauncherVersions(JSON.parse(attribute));
  assert.equal(versions.bestChannel, 'stable');
  assert.equal(versions.channels.nightly!.game, 'nightly-90-bbbbbbbb');
  assert(versions.channels.nightly!.downloads.windows!.endsWith('-windows-x64.exe'));
  assert(versions.channels.nightly!.downloads.linux!.endsWith('-linux-x64.AppImage'));
  // (the SHA-256s, from the signed SHA256SUMS, in place of the note the page was built with)
  assert.match(html, /<div class="launcher-hashes-slot" data-launcher-hashes=""><details class="launcher-hashes">/);
  assert(html.includes('6867225951d74eb9a6720df63b3df392e3d3b5f23936d88b831ea38ce80c3dbb'));
  assert(!html.includes('Each release lists its files'));
  assert(!html.includes('-windows-x64-portable.zip<'));
});

test('if the launcher\'s releases can\'t be read, the page goes out as built and isn\'t kept', async () => {
  const { status, headers, html } = await install(url => url.includes('/releases?') ? new Response('', { status: 503 }) : null);
  assert.equal(status, 200);
  assert.equal(headers.get('Cache-Control'), 'no-store');
  assert.equal(html, PAGE);
});

test('if the signed SHA256SUMS can\'t be read, the page says the hashes couldn\'t be checked', async () => {
  const { html } = await install(url => url.endsWith('/SHA256SUMS') ? new Response('', { status: 502 }) : null);
  assert.match(html, /data-launcher-hashes=""><p class="launcher-hashes-note">The releases' signed <code>SHA256SUMS<\/code> couldn't be checked just now/);
  assert.match(html, /Longshot Launcher v1\.3\.1/);
});

test('if the game\'s releases can\'t be read, the launcher\'s version stands alone', async () => {
  const { html } = await install(url => url.includes('/MagicBeanDev/Longshot/releases?') ? new Response('', { status: 500 }) : null);
  assert.match(html, /role="status">Longshot Launcher v1\.3\.1<\/span>/);
});

test('the SHA-256 list names only the files the buttons offer', () => {
  const versions = { bestChannel: 'stable' as const, channels: {
    stable: { tag: 'v1.3.1', downloads: { linux: 'https://git-cdn.magicbean.dev/l.AppImage' } }, nightly: null } };
  const sums = { 'l.AppImage': 'a'.repeat(64), 'old-name.AppImage': 'b'.repeat(64) };
  assert.match(hashList(versions, { stable: sums }), /Stable, v1\.3\.1[\s\S]*<code>l\.AppImage<\/code><\/a><br><code class="sum">a{64}/);
  assert.doesNotMatch(hashList(versions, { stable: sums }), /old-name|b{64}/);
  assert.match(hashList(versions, { stable: null }), /couldn't be checked/);
});
