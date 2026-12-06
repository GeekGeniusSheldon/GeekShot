// /install/ in the Worker (src/worker.ts): the page as built (prerendered from docs/user/getting-started.md, through
// repo-docs/format-install.ts), streamed through Cloudflare's HTMLRewriter with the launcher's live versions filled in:
// the best channel's version, each button pinned to that release's file with its format and size, each channel's
// SHA-256s, and the versions for the browser's channel picker. Nothing depends on the visitor (their OS is the
// browser's to pick, lib/launcher-channel.ts), so the page can be cached publicly. If the releases can't be read, the
// page goes out as built, and the browser asks for the versions itself.
import { CACHE_SECONDS, liveLauncher } from './launcher-releases.ts';
import { CHANNEL_NAMES, fileDetail, versionText, type Channel, type Kind, type LauncherVersions } from './launcher-view.ts';

type Hashes = Partial<Record<Channel, Record<string, string> | null>>;
interface Env { ASSETS: { fetch(request: Request | string | URL): Promise<Response> } }
interface Context { waitUntil(promise: Promise<unknown>): void }

const esc = (s: string) => s.replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]!);

/** Each channel's offered files and their SHA-256, as checked (lib/launcher-releases.ts, checkedHashes); a note when
 * none could be */
export function hashList(versions: LauncherVersions, hashes: Hashes): string {
  const rows = (Object.entries(versions.channels) as [Channel, LauncherVersions['channels'][Channel]][]).flatMap(([channel, release]) => {
    const sums = release && hashes[channel];
    if (!sums) return [];
    // (only the files the buttons offer: a release also carries the old names of the same files, and the zip)
    const offered = new Map(Object.values(release.downloads).map(href => [href.split('/').at(-1)!, href]));
    const files = Object.entries(sums).filter(([file]) => offered.has(file));
    if (!files.length) return [];
    return [`<p><strong>${esc(CHANNEL_NAMES[channel])}, ${esc(release.tag)}</strong></p>\n<ul>${files.map(([file, hash]) =>
      `<li><a href="${esc(offered.get(file)!)}"><code>${esc(file)}</code></a><br><code class="sum">${esc(hash)}</code></li>`).join('')}</ul>`];
  });
  if (!rows.length) {
    return '<p class="launcher-hashes-note">The releases\' signed <code>SHA256SUMS</code> couldn\'t be checked just now, so no SHA-256 is shown. ' +
      'The downloads are the same: <a href="/help/verify/">check one yourself</a>.</p>';
  }
  return `<details class="launcher-hashes"><summary>SHA-256 of each file</summary>\n` +
    `<p>From each release's <code>SHA256SUMS</code>, whose signature this page checked with the launcher's key. ` +
    `<a href="/help/verify/">Check a download</a> shows how to compare yours.</p>\n${rows.join('\n')}</details>`;
}

/** The rewriter that fills the built page in: the best channel's release, as the browser's picker starts with it */
export function installRewriter(versions: LauncherVersions, hashes: Hashes): HTMLRewriter {
  const channel = versions.bestChannel;
  const release = (channel && versions.channels[channel]) || null;
  return new HTMLRewriter()
    .on('[data-launcher-channel]', { element(el) { el.setAttribute('data-launcher-versions', JSON.stringify(versions)); } })
    .on('[data-launcher-version]', { element(el) { el.setInnerContent(versionText(release)); } })
    .on('a[data-launcher-kind]', { element(el) {
      const kind = el.getAttribute('data-launcher-kind') as Kind;
      const href = release?.downloads[kind];
      // (a file the release lacks keeps its /download/launcher/<kind> link, whose page says so)
      if (!href) return;
      el.setAttribute('href', href);
      const detail = fileDetail(release, kind);
      if (detail) el.append(`<small>${esc(detail)}</small>`, { html: true });
    } })
    .on('[data-launcher-hashes]', { element(el) { el.setInnerContent(hashList(versions, hashes), { html: true }); } });
}

/** The /install/ response, from the built page in env.ASSETS */
export async function serveInstallPage(request: Request, env: Env, ctx: Context): Promise<Response> {
  const page = await env.ASSETS.fetch(new URL('/install/', request.url));
  if (!page.ok) return page;
  let filled: Response;
  try {
    const { versions, hashes } = await liveLauncher(ctx);
    filled = installRewriter(versions, hashes).transform(page);
  } catch {
    // (as built: not kept anywhere, so the next visitor gets the versions as soon as they can be read)
    const fallback = new Response(request.method === 'HEAD' ? null : page.body, page);
    fallback.headers.set('Cache-Control', 'no-store');
    return fallback;
  }
  const response = new Response(request.method === 'HEAD' ? null : filled.body, filled);
  for (const header of ['ETag', 'Content-Length', 'Last-Modified']) response.headers.delete(header);
  response.headers.set('Cache-Control', `public, max-age=${CACHE_SECONDS}`);
  return response;
}
