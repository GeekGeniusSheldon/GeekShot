// After `astro build`: every link and asset on the site's own pages resolves, every #anchor exists, every "Edit page"
// link names a file that exists in the repository, no page names the game, and the built /install/ page has every
// place the Worker fills in (src/lib/install-page.ts).
import { readFile, readdir, stat } from 'node:fs/promises';
import path from 'node:path';
import { editUrl, siteUrl } from '../src/site.ts';
import { GAME_BRANDING as gameBranding } from '../src/lib/public-copy.ts';

// (the built pages and files: Astro's Cloudflare adapter puts them in dist/client, beside the Worker in dist/server)
const dist = path.resolve('dist/client');
const editBase = editUrl('');
const pages = (await readdir(dist, { recursive: true })).filter((file) => file.endsWith('.html'))
  .map((file) => path.join(dist, file));
const html = new Map(await Promise.all(pages.map(async (file) => [file, await readFile(file, 'utf8')] as const)));
const ids = new Map([...html].map(([file, text]) => [file, new Set([...text.matchAll(/\bid="([^"]+)"/g)].map((m) => m[1]))]));

const errors: string[] = [];
let links = 0;
for (const [file, text] of html) {
  const route = '/' + path.relative(dist, file).replaceAll(path.sep, '/').replace(/index\.html$/, '');
  // Audit published prose. Literal code/file paths and link destinations must remain usable and exact.
  const prose = text.replace(/<(script|style|code|pre)\b[^>]*>[\s\S]*?<\/\1>/gi, '')
    .replace(/<!--[^]*?-->/g, '').replace(/<[^>]+>/g, ' ');
  if (gameBranding.test(prose)) errors.push(`${route}: game branding remains in published text`);
  for (const [, url] of text.matchAll(/href="(https:\/\/git\.magicbean\.dev\/[^"]+\/_edit\/[^"]+)"/g)) {
    if (!url.startsWith(editBase)) errors.push(`${route}: edit link to another repository or branch: ${url}`);
    else await stat(path.join('..', url.slice(editBase.length))).catch(() => errors.push(`${route}: edit link to a missing file: ${url}`));
  }
  for (const [, tag, raw] of text.matchAll(/<(a|img|script|link)\b[^>]*?\b(?:href|src)="([^"]+)"/g)) {
    if (/^(?:data:|mailto:|tel:|javascript:)/.test(raw)) continue;
    const url = new URL(raw.replaceAll('&amp;', '&'), siteUrl + route);
    if (url.origin !== siteUrl) continue;
    // The Worker answers /download/… on each request (src/pages/download/): no file of the build.
    if (url.pathname === '/download' || url.pathname.startsWith('/download/')) { links++; continue; }
    // Astro emits a /404/ canonical link, but the page is 404.html.
    if (tag === 'link' && url.pathname === '/404/') continue;
    let target = path.join(dist, decodeURIComponent(url.pathname));
    try {
      if ((await stat(target)).isDirectory()) target = path.join(target, 'index.html');
      await stat(target);
      links++;
    } catch { errors.push(`${route}: missing target: ${raw}`); continue; }
    const anchor = decodeURIComponent(url.hash.slice(1));
    if (tag === 'a' && anchor && ids.has(target) && !ids.get(target)!.has(anchor)) errors.push(`${route}: missing anchor: ${raw}`);
  }
}
// (what the Worker fills in on /install/, and the browser's script picks from)
const install = html.get(path.join(dist, 'install', 'index.html'));
if (install !== undefined) {
  for (const [what, pattern] of [['the channel picker', /data-launcher-channel[\s>=]/], ['the version line', /data-launcher-version[\s>=]/],
    ['the Windows button', /data-launcher-kind="windows"/], ['the Linux button', /data-launcher-kind="linux"/],
    ['the SHA-256 list', /data-launcher-hashes[\s>=]/], ['the Windows notes', /<details class="install-os" data-os="windows"/],
    ['the Linux notes', /<details class="install-os" data-os="linux"/]] as const) {
    if (!pattern.test(install)) errors.push(`/install/: ${what} is missing, so the Worker or the browser can't fill it in`);
  }
} else if (pages.length) errors.push('/install/ was not built');
// (the mod manifest's schema, from public/schemas/: game/crates/api makes it and its test keeps the copy current)
try {
  const schema = JSON.parse(await readFile(path.join(dist, 'schemas', 'mod.schema.json'), 'utf8'));
  if (schema.$id !== new URL('/schemas/mod.schema.json', siteUrl).href) errors.push(`schemas/mod.schema.json: its $id is ${schema.$id}, not where it is served`);
} catch (error) {
  errors.push(`schemas/mod.schema.json is not served: ${error.message}`);
}
if (!pages.length) errors.push('No pages in dist/client/: run the build first.');
if (errors.length) {
  console.error([...new Set(errors)].join('\n'));
  process.exitCode = 1;
} else {
  console.log(`Site check passed: ${pages.length} pages, ${links} local links and assets, their anchors and edit links.`);
}
