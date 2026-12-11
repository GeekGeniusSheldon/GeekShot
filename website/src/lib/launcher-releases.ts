// The Longshot Launcher's releases, read live by the Worker: for the download links (src/pages/download/), the
// versions the pages show (download/launcher/versions.json) and the filled-in /install/ page (lib/install-page.ts).
//
// The channels follow the launcher's rules (Core/ReleaseManifest.cs, Newest; scripts/release.py, newest): drafts never;
// stable the newest vX.Y.Z (X >= 1) that is not a pre-release; nightly the newest nightly-<count>-<8 hex> by its count.
// An old vX.Y.Z-rc.N is on no channel. The release lists are the release mirror's (else git-cdn.magicbean.dev's), kept 60
// seconds in Cloudflare's cache.
import releaseKeys from '../../../scripts/release_keys.json' with { type: 'json' };
import { FORGE, GAME_REPO, LAUNCHER_REPO, USER_AGENT } from './forge.ts';
import { CHANNELS, KINDS, type Channel, type Kind, type LauncherVersions } from './launcher-view.ts';

// The keys the launcher trusts with a release's SHA256SUMS (its Core/ReleaseTrust.cs): the repository's own list.
export const RELEASE_KEYS: string[] = releaseKeys.keys;

// The release list is read through git-cdn.magicbean.dev (the same API path), which keeps it at Cloudflare's edge: each
// location of this Worker asking git.magicbean.dev itself every minute was ~40 requests a minute to Forgejo (2026-11-30).
const FORGE_CDN = FORGE.replace('//git.', '//git-cdn.');
// The release mirror (MagicBeanDev/Release's scripts/mirror.py, after each release): <repo>/releases.json, the published
// releases as the forge lists them in one file, and the recent ones' files at the forge's paths, served with no Worker
// in front. A git-cdn request is a paid Worker request; this is not. Read first; the forge's list, through git-cdn, when
// it can't be had in MIRROR_MS or isn't a usable list.
export const MIRROR = FORGE.replace('//git.', '//releases.');
// (time for the mirror's answer, its body included, so a stalled mirror leaves the forge time to answer before the
// install page gives up on versions.json, after 10 seconds)
export const MIRROR_MS = 3000;
export const CACHE_SECONDS = 60;
const FIRST_MAJOR = 1;
// (release candidates are gone: links to their channel go to stable)
const ALIASES: Record<string, Channel> = { rc: 'stable' };

/** What /download/launcher/…/<kind> gives. windows-portable is for old links: the zip, or the Windows program of a
 * release that has portable mode built in. */
export type FileKind = Kind | 'windows-portable';
// Each file's name endings, the current name first: v2 releases also carry the old names, for older launchers' updates
// (LongshotLauncher's docs/releases.md).
const FILES: Record<FileKind, { suffixes: string[]; label: string }> = {
  windows: { suffixes: ['-windows-x64.exe', '-windows-x64-setup.exe'], label: 'Windows' },
  linux: { suffixes: ['-linux-x64.AppImage', '-x86_64.AppImage'], label: 'Linux' },
  'windows-portable': { suffixes: ['-windows-x64-portable.zip'], label: 'Windows portable' },
};
const isFileKind = (value: string): value is FileKind => Object.hasOwn(FILES, value);

export interface Asset { name: string; size?: number; browser_download_url: string }
export interface Release { tag_name: string; draft: boolean; prerelease: boolean; html_url: string; published_at?: string; assets: Asset[] }

const STABLE = /^v(\d+)\.(\d+)\.(\d+)$/;
const NIGHTLY = /^nightly-([0-9]{1,9})-([0-9a-f]{8})$/;

export function versionKey(tag: string): [number, number, number] | null {
  const m = STABLE.exec(tag || '');
  return m ? [+m[1], +m[2], +m[3]] : null;
}

function compareKeys(a: number[], b: number[]) {
  for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) return a[i] - b[i];
  return 0;
}

/** The release a channel offers, from Forgejo's release list, or null */
export function newest<R extends Pick<Release, 'tag_name' | 'draft' | 'prerelease'>>(releases: R[], channel: Channel): R | null {
  let found: R | null = null;
  for (const r of releases) {
    if (r.draft) continue;
    if (channel === 'nightly') {
      const m = NIGHTLY.exec(r.tag_name);
      if (m && (!found || +m[1] > +NIGHTLY.exec(found.tag_name)![1])) found = r;
      continue;
    }
    const k = versionKey(r.tag_name);
    if (!k || k[0] < FIRST_MAJOR || r.prerelease) continue;
    if (!found || compareKeys(k, versionKey(found.tag_name)!) > 0) found = r;
  }
  return found;
}

/** The best channel there is: stable, else nightly; [channel, release] or [null, null] */
export function best(releases: Release[]): [Channel, Release] | [null, null] {
  for (const c of CHANNELS) {
    const r = newest(releases, c);
    if (r) return [c, r];
  }
  return [null, null];
}

function fileOf(release: Release, suffix: string) {
  return release.assets.find(a => a.name.startsWith('LongshotLauncher-') && a.name.endsWith(suffix)) ?? null;
}

/** The release's file of a kind, by its current name, else its old one; or null */
export function assetOf(release: Release, kind: FileKind): Asset | null {
  // (a release with one Windows program, …-windows-x64.exe, asks on first start to install or run portably: its zip
  // stays attached for older launchers' updates, and old portable links get the program)
  if (kind === 'windows-portable' && fileOf(release, FILES.windows.suffixes[0])) kind = 'windows';
  for (const suffix of FILES[kind].suffixes) {
    const asset = fileOf(release, suffix);
    if (asset) return asset;
  }
  return null;
}

/** What the pages show before downloading: each channel's newest release and its exact files, and with games (the
 * game's release list) the Longshot version each channel builds */
export function launcherVersions(releases: Release[], games?: Release[] | null): LauncherVersions {
  const channels = Object.fromEntries(CHANNELS.map(channel => {
    const release = newest(releases, channel);
    if (!release) return [channel, null];
    const files = KINDS.flatMap(kind => { const a = assetOf(release, kind); return a ? [[kind, a] as const] : []; });
    return [channel, {
      tag: release.tag_name,
      url: release.html_url,
      ...(games ? { game: newest(games, channel)?.tag_name ?? null } : {}),
      downloads: Object.fromEntries(files.map(([kind, a]) => [kind, viaCdn(a.browser_download_url)])),
      sizes: Object.fromEntries(files.filter(([, a]) => Number.isSafeInteger(a.size) && a.size! > 0).map(([kind, a]) => [kind, a.size])),
    }];
  })) as LauncherVersions['channels'];
  return { bestChannel: best(releases)[0], channels };
}

// ---- the release lists, cached ----

/** Cloudflare's cache in the Worker; none under `astro dev` or in tests, which ask Forgejo each time */
const edgeCache = (): Cache | undefined => (globalThis as any).caches?.default;
type Context = { waitUntil(promise: Promise<unknown>): void };
const cacheable = (body: unknown) => new Response(JSON.stringify(body), {
  headers: { 'Content-Type': 'application/json', 'Cache-Control': `public, max-age=${CACHE_SECONDS}` },
});

/** Every release of repo (the launcher's unless said), slimmed, kept CACHE_SECONDS; ctx.waitUntil keeps the cache
 * write going after the response */
export async function fetchReleases(ctx: Context, repo = LAUNCHER_REPO): Promise<Release[]> {
  const cache = edgeCache();
  const key = new Request(`${FORGE}/api/v1/repos/${repo}/releases?magicbean-site-cache=1`);
  const hit = cache && await cache.match(key);
  if (hit) return hit.json();
  const all = await mirrored(repo) ?? await fromForge(repo);
  const slim: Release[] = all.map(r => ({
    tag_name: r.tag_name, draft: !!r.draft, prerelease: !!r.prerelease, html_url: r.html_url, published_at: r.published_at,
    assets: (r.assets || []).map((a: any) => ({ name: a.name, size: a.size, browser_download_url: viaCdn(a.browser_download_url) })),
  }));
  if (cache) ctx.waitUntil(cache.put(key, cacheable(slim)));
  return slim;
}

/** The mirror's list of repo, or null when it can't be had (no answer, not a list, an empty one: a mirror not yet written) */
async function mirrored(repo: string): Promise<any[] | null> {
  try {
    const r = await fetch(`${MIRROR}/${repo}/releases.json`,
      { headers: { 'User-Agent': USER_AGENT, Accept: 'application/json' }, signal: AbortSignal.timeout(MIRROR_MS) });
    if (!r.ok) return null;
    const items = await r.json();
    return Array.isArray(items) && items.length && items.every(r => usable(r, repo)) ? items : null;
  } catch {
    return null;
  }
}

// (the hosts a mirror's link may name: the mirror, and the forge or git-cdn for what the mirror doesn't hold)
const LINK_HOSTS = ['git.', 'git-cdn.', 'releases.'].map(h => new URL(FORGE).hostname.replace(/^git\./, h));

/** An https link on one of LINK_HOSTS, nothing else in it (no user, password or port) */
function ourLink(href: unknown): boolean {
  if (typeof href !== 'string') return false;
  try {
    const url = new URL(href);
    return url.protocol === 'https:' && LINK_HOSTS.includes(url.hostname) && !url.username && !url.password && !url.port;
  } catch {
    return false;
  }
}

/** A release's page: on the forge, under repo's releases (what the install page's validateLauncherVersions takes) */
function releasePage(href: unknown, repo: string): boolean {
  if (typeof href !== 'string') return false;
  try {
    const url = new URL(href);
    return url.origin === FORGE && url.pathname.startsWith(`/${repo}/releases/`) && !url.username && !url.password;
  } catch {
    return false;
  }
}

/** A release entry with what the site reads of it, the types right and the links ours: one that isn't makes the whole
 * list the forge's */
function usable(r: any, repo: string): boolean {
  return !!r && typeof r === 'object' && typeof r.tag_name === 'string' && Array.isArray(r.assets)
    && (r.html_url === undefined || releasePage(r.html_url, repo))
    && r.assets.every((a: any) => !!a && typeof a === 'object' && typeof a.name === 'string'
      && ourLink(a.browser_download_url) && (a.size === undefined || (Number.isSafeInteger(a.size) && a.size >= 0)));
}

async function fromForge(repo: string): Promise<any[]> {
  const all: any[] = [];
  for (let page = 1; page <= 5; page++) {
    const r = await fetch(`${FORGE_CDN}/api/v1/repos/${repo}/releases?limit=50&page=${page}`,
      { headers: { 'User-Agent': USER_AGENT, Accept: 'application/json' } });
    if (!r.ok) throw new Error(`git.magicbean.dev answered ${r.status}`);
    const items = await r.json();
    if (!Array.isArray(items)) throw new Error('git.magicbean.dev answered no release list');
    all.push(...items);
    if (items.length < 50) break;
  }
  return all;
}

/** The launcher's releases and versions, with the game version each channel builds when the game's releases can be
 * read (both lists asked for at once). Throws when the launcher's releases can't be read. */
export async function fetchVersions(ctx: Context) {
  const [launcher, games] = await Promise.allSettled([fetchReleases(ctx), fetchReleases(ctx, GAME_REPO)]);
  if (launcher.status === 'rejected') throw launcher.reason;
  const releases = launcher.value;
  return { releases, versions: launcherVersions(releases, games.status === 'fulfilled' ? games.value : null) };
}

/** Everything the install page fills in: the versions, and each channel's checked SHA-256s */
export async function liveLauncher(ctx: Context) {
  const { releases, versions } = await fetchVersions(ctx);
  const hashes = Object.fromEntries(await Promise.all(CHANNELS.map(async c => {
    const r = newest(releases, c);
    return [c, r ? await checkedHashes(r, ctx) : null] as const;
  }))) as Record<Channel, Record<string, string> | null>;
  return { versions, hashes };
}

// ---- each file's SHA-256, from the release's signed SHA256SUMS ----

const b64 = (text: string) => Uint8Array.from(atob(text.replace(/\s+/g, '')), c => c.charCodeAt(0));

/** An ECDSA signature's DER (SEQUENCE of r and s) as WebCrypto's raw r‖s for P-256, or null */
export function derToRaw(der: Uint8Array): Uint8Array | null {
  const read = (at: number): [Uint8Array, number] | null => {
    if (der[at] !== 0x02) return null;
    const n = der[at + 1];
    if (n < 1 || n > 33 || at + 2 + n > der.length) return null;
    let v = der.subarray(at + 2, at + 2 + n);
    while (v.length > 32 && v[0] === 0) v = v.subarray(1);
    if (v.length > 32) return null;
    return [v, at + 2 + n];
  };
  if (der[0] !== 0x30 || der[1] !== der.length - 2) return null;
  const r = read(2), t = r && read(r[1]);
  if (!r || !t || t[1] !== der.length) return null;
  const raw = new Uint8Array(64);
  raw.set(r[0], 32 - r[0].length);
  raw.set(t[0], 64 - t[0].length);
  return raw;
}

/** Whether sig (SHA256SUMS.sig's text: base64 DER) is a signature of sums (bytes) by one of keys (base64 SPKI) */
export async function signedBy(sums: Uint8Array, sig: string, keys = RELEASE_KEYS): Promise<boolean> {
  let raw;
  try { raw = derToRaw(b64(sig)); } catch { return false; }
  if (!raw) return false;
  for (const k of keys) {
    try {
      const key = await crypto.subtle.importKey('spki', b64(k), { name: 'ECDSA', namedCurve: 'P-256' }, false, ['verify']);
      if (await crypto.subtle.verify({ name: 'ECDSA', hash: 'SHA-256' }, key, raw, sums)) return true;
    } catch { /* (a key this runtime can't read: the next) */ }
  }
  return false;
}

/** SHA256SUMS's lines ("<64 hex>  <name>", or "*<name>" for binary mode) as { name: hash } */
export function parseSums(text: string): Record<string, string> {
  const out: Record<string, string> = {};
  for (const line of text.split(/\r?\n/)) {
    const m = /^([0-9a-fA-F]{64}) [ *](.+)$/.exec(line);
    if (m) out[m[2]] = m[1].toLowerCase();
  }
  return out;
}

/** A release's { file name: SHA-256 } when its SHA256SUMS is signed by a key the launcher trusts, else null: the page
 * then says the hashes couldn't be checked (the downloads still work). Kept CACHE_SECONDS, as the release list. */
export async function checkedHashes(release: Release, ctx: Context, repo = LAUNCHER_REPO): Promise<Record<string, string> | null> {
  const sumsAsset = release.assets.find(a => a.name === 'SHA256SUMS');
  const sigAsset = release.assets.find(a => a.name === 'SHA256SUMS.sig');
  if (!sumsAsset || !sigAsset) return null;
  const cache = edgeCache();
  const key = new Request(`${FORGE}/${repo}/releases/${encodeURIComponent(release.tag_name)}?magicbean-site-sums=1`);
  const hit = cache && await cache.match(key);
  if (hit) return (await hit.json()).hashes;
  let hashes: Record<string, string> | null = null;
  try {
    const get = (a: Asset) => fetch(viaCdn(a.browser_download_url), { headers: { 'User-Agent': USER_AGENT } });
    const [sums, sig] = await Promise.all([get(sumsAsset), get(sigAsset)]);
    if (sums.ok && sig.ok) {
      const bytes = new Uint8Array(await sums.arrayBuffer());
      if (bytes.length <= 1 << 20 && await signedBy(bytes, await sig.text())) hashes = parseSums(new TextDecoder().decode(bytes));
    }
  } catch { hashes = null; }
  if (cache) ctx.waitUntil(cache.put(key, cacheable({ hashes })));
  return hashes;
}

// Release files are served by git-cdn.magicbean.dev, from Cloudflare's edge: the same path on its own host. The mirror's
// links (releases.magicbean.dev) are kept as they are.
export function viaCdn(url: string): string {
  return typeof url === 'string' && url.startsWith(FORGE + '/') ? FORGE_CDN + url.slice(FORGE.length) : url;
}

// ---- the download links ----

/** What a /download/ path asks for, read without the releases: the install page, a launcher file or release page
 * (channel null: the best there is), or null for a path no release could answer */
export type LauncherTarget = { channel: Channel | null; kind?: FileKind };
export type DownloadTarget = { install: true } | LauncherTarget;

/** parts: the path after /download/, split at its slashes */
export function parseDownloadPath(parts: string[]): DownloadTarget | null {
  parts = parts.filter(Boolean).map(p => p.toLowerCase());
  //   /download/, /download/launcher                the install page
  if (!parts.length || (parts.length === 1 && parts[0] === 'launcher')) return { install: true };
  if (parts[0] !== 'launcher' || parts.length > 3) return null;
  const [, first, second] = parts;
  //   /download/launcher/<kind>                     that file of the best channel (stable, else nightly)
  if (parts.length === 2 && isFileKind(first)) return { channel: null, kind: first };
  //   /download/launcher/<channel>                  that channel's newest release page
  //   /download/launcher/<channel>/<kind>           that file of the channel's newest release
  const channel = ALIASES[first] ?? first;
  if (!CHANNELS.includes(channel as Channel) || (second !== undefined && !isFileKind(second))) return null;
  return second === undefined ? { channel: channel as Channel } : { channel: channel as Channel, kind: second as FileKind };
}

/** Where a launcher target is in releases: { redirect: url } or { notFound: why } */
export function resolve(target: LauncherTarget, releases: Release[]): { redirect: string } | { notFound: string } {
  const channel = target.channel ?? best(releases)[0];
  if (!channel) return { notFound: 'There is no launcher release yet.' };
  const r = newest(releases, channel);
  if (!r) return { notFound: `There is no ${channel} launcher release yet.` };
  if (!target.kind) return { redirect: r.html_url };
  const a = assetOf(r, target.kind);
  return a ? { redirect: viaCdn(a.browser_download_url) } : { notFound: `Launcher ${r.tag_name} has no ${FILES[target.kind].label} download.` };
}
