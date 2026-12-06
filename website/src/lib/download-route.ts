// What the Worker answers under /download/ (src/worker.ts; under `astro dev`, src/pages/download/), from the launcher's
// current releases:
//
//   /download/, /download/launcher                  302 to the install page
//   /download/launcher/<os>                          302 to that file of the best channel (stable, else nightly)
//   /download/launcher/<channel>                     302 to that channel's newest release page
//   /download/launcher/<channel>/<os>                302 to that file of the channel's newest release
//   /download/launcher/versions.json                 the versions the pages show (answerVersions)
//
// <channel> is stable or nightly (rc, the channel there was, goes to stable: old pages link it); <os> is windows,
// linux, or windows-portable (old links: the zip, or the Windows program that has portable mode built in). Anything
// else is a small page of its own (no Starlight in the Worker), and only a path that a release could answer reads the
// releases. Redirects are kept a minute anywhere; error pages nowhere.
import { CACHE_SECONDS, best, fetchReleases, fetchVersions, parseDownloadPath, resolve, type Release } from './launcher-releases.ts';
import { launcherRepository } from './forge.ts';

type Context = { waitUntil(promise: Promise<unknown>): void };
const esc = (s: string) => s.replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]!);

const redirect = (location: string) =>
  new Response(null, { status: 302, headers: { Location: location, 'Cache-Control': `public, max-age=${CACHE_SECONDS}` } });

/** The page for a download that isn't there (404) or can't be looked up (502): what happened, the newest launcher, and
 * the way on. releases: the list, when it was read; without it the browser asks for the newest version. */
export function downloadPage(status: 404 | 502, { reason = '', releases = null as Release[] | null } = {}): Response {
  const heading = status === 404 ? 'That download link is out of date or mistyped.' : 'Can\'t reach git.magicbean.dev just now.';
  const [channel, newest] = releases ? best(releases) : [null, null];
  const latest = newest ? `The newest launcher is Longshot Launcher ${esc(newest.tag_name)} (${channel}).`
    : status === 404 ? 'The install page has the newest launcher.' : '';
  const html = `<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="robots" content="noindex"><title>${esc(heading)} · Longshot</title><link rel="icon" href="/branding/longshot.png">
<style>
body { margin: 0; min-height: 100vh; display: grid; place-items: center; background: #211915; color: #f2e3c6; font: 1.05rem/1.6 system-ui, sans-serif; }
main { max-width: 34rem; padding: 2rem; }
h1 { font-size: 1.6rem; line-height: 1.25; margin: 1rem 0; color: #fff8ea; }
a { color: #e3b451; }
.actions { display: flex; flex-wrap: wrap; align-items: center; gap: 1rem 1.5rem; margin-top: 1.5rem; }
.button { padding: .7rem 1.1rem; border-radius: 10px; background: #e3b451; color: #211915; font-weight: 700; text-decoration: none; }
</style></head>
<body><main>
<img src="/branding/longshot-standalone.png" alt="" width="64" height="64">
<h1>${esc(heading)}</h1>
${reason ? `<p>${esc(reason)}</p>\n` : ''}${status === 502 ? `<p>Try again in a minute, or download from the <a href="${launcherRepository}/releases">launcher's releases</a>.</p>\n` : ''}<p data-newest>${latest}</p>
<p class="actions"><a class="button" href="/install/">Download the launcher</a> <a href="/help/">Get help</a></p>
</main>${releases ? '' : `
<script>fetch('/download/launcher/versions.json').then(r => r.ok ? r.json() : null).then(v => {
  const c = v && v.bestChannel, r = c && v.channels[c];
  if (r) document.querySelector('[data-newest]').textContent = 'The newest launcher is Longshot Launcher ' + r.tag + ' (' + c + ').';
}).catch(() => {});</script>`}
</body></html>
`;
  return new Response(html, { status, headers: { 'Content-Type': 'text/html; charset=utf-8', 'Cache-Control': 'no-store' } });
}

/** The answer for /download/<path> */
export async function answerDownload(path: string, ctx: Context, read = fetchReleases): Promise<Response> {
  const target = parseDownloadPath(path.split('/'));
  if (!target) return downloadPage(404);
  if ('install' in target) return redirect('/install/');
  let releases: Release[];
  try { releases = await read(ctx); } catch { return downloadPage(502); }
  const answer = resolve(target, releases);
  return 'redirect' in answer ? redirect(answer.redirect) : downloadPage(404, { reason: answer.notFound, releases });
}

/** /download/launcher/versions.json: the launcher's versions and files, for the browser when the page it's on wasn't
 * filled in by the Worker (lib/launcher-channel.ts). The same for every visitor, so kept a minute anywhere. */
export async function answerVersions(ctx: Context, read = fetchVersions): Promise<Response> {
  try {
    const { versions } = await read(ctx);
    return Response.json(versions, { headers: { 'Cache-Control': `public, max-age=${CACHE_SECONDS}` } });
  } catch {
    return Response.json({ error: 'Launcher versions unavailable' }, { status: 502, headers: { 'Cache-Control': 'no-store' } });
  }
}
