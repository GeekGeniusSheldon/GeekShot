// The launcher's channels and downloads as the site shows them, the same in both places that show them: the Worker,
// which fills the live versions into the built /install/ page (lib/install-page.ts), and the browser, which changes
// channel and picks the visitor's own OS (lib/launcher-channel.ts). Pure: no network, no DOM.
import { FORGE, LAUNCHER_REPO } from './forge.ts';

export const CHANNELS = ['stable', 'nightly'] as const;
export type Channel = typeof CHANNELS[number];
export const CHANNEL_NAMES: Record<Channel, string> = { stable: 'Stable', nightly: 'Nightly' };
/** The files the install page's buttons offer (/download/launcher/<kind>) */
export const KINDS = ['windows', 'linux'] as const;
export type Kind = typeof KINDS[number];
const FORMAT: Record<Kind, string> = { windows: 'EXE', linux: 'AppImage' };

export interface LauncherRelease {
  tag: string;
  /** its release page on Forgejo */
  url?: string;
  /** the Longshot version this channel builds: the game's newest release on the same channel */
  game?: string | null;
  downloads: Partial<Record<Kind, string>>;
  sizes?: Partial<Record<Kind, number>>;
}
export interface LauncherVersions { bestChannel: Channel | null; channels: Record<Channel, LauncherRelease | null> }

const isChannel = (value: unknown): value is Channel => CHANNELS.includes(value as Channel);
const isKind = (value: unknown): value is Kind => KINDS.includes(value as Kind);
const FILE_HOSTS = [new URL(FORGE).hostname, ...['git-cdn.', 'releases.'].map(h => new URL(FORGE).hostname.replace(/^git\./, h))];

/** value (versions.json, or the copy the Worker leaves in the page) as LauncherVersions; throws on anything else, so a
 * version is never shown beside links that aren't its own */
export function validateLauncherVersions(value: any): LauncherVersions {
  if (!value || typeof value !== 'object' || !value.channels || typeof value.channels !== 'object' ||
      (value.bestChannel !== null && !isChannel(value.bestChannel))) throw new Error('Invalid launcher versions');
  for (const channel of CHANNELS) {
    const release = value.channels[channel];
    if (release === null) continue;
    if (!release || typeof release.tag !== 'string' || !release.tag.trim() || !release.downloads || typeof release.downloads !== 'object') {
      throw new Error('Invalid launcher release');
    }
    for (const [kind, href] of Object.entries(release.downloads)) {
      if (!isKind(kind) || typeof href !== 'string') throw new Error('Invalid launcher file');
      const url = new URL(href);
      if (url.protocol !== 'https:' || !FILE_HOSTS.includes(url.hostname) || url.username || url.password || url.port) throw new Error('Invalid launcher URL');
    }
    if (release.sizes && Object.entries(release.sizes).some(([kind, size]) => !isKind(kind) || !Number.isSafeInteger(size) || (size as number) <= 0)) {
      throw new Error('Invalid launcher size');
    }
    if (release.url !== undefined) {
      const url = new URL(release.url);
      if (url.origin !== FORGE || !url.pathname.startsWith(`/${LAUNCHER_REPO}/releases/`) || url.username || url.password) throw new Error('Invalid release URL');
    }
    if (release.game != null && typeof release.game !== 'string') throw new Error('Invalid game version');
  }
  if (value.bestChannel && !value.channels[value.bestChannel]) throw new Error('Missing best launcher release');
  return value;
}

/** The visitor's desktop OS from their browser's User-Agent; null for phones, tablets, ChromeOS and the rest */
export function preferredPlatform(userAgent: string): Kind | null {
  if (/Android|iPhone|iPad|CrOS/i.test(userAgent)) return null;
  if (/Windows/i.test(userAgent)) return 'windows';
  return /Linux|X11/i.test(userAgent) ? 'linux' : null;
}

/** The line above the buttons: the launcher's version and the Longshot it builds */
export function versionText(release: LauncherRelease | null): string {
  return release ? `Longshot Launcher ${release.tag}` + (release.game ? ` · For Longshot ${release.game}` : '')
    : 'No launcher release is available for this channel yet.';
}

/** A button's small print: the file's format and size ("EXE · 104 MB"), or null when its size isn't known */
export function fileDetail(release: LauncherRelease | null, kind: Kind): string | null {
  const size = release?.sizes?.[kind];
  return size ? `${FORMAT[kind]} · ${Math.round(size / 1048576)} MB` : null;
}

/** The front page's short status: the best channel's launcher version */
export function statusText(versions: LauncherVersions): string {
  const channel = versions.bestChannel;
  const release = channel && versions.channels[channel];
  return release ? `Launcher ${release.tag}${channel === 'stable' ? '' : ' (nightly)'}` : 'No launcher release is available yet.';
}

/** A launcher download link moved to a channel ('' for the best there is); any other link as it was */
export function launcherHref(href: string, channel: string): string {
  return href.replace(/^(\/download\/launcher\/)(?:(?:stable|nightly)\/)?(windows|windows-portable|linux)$/,
    (_, base, os) => base + (channel ? channel + '/' : '') + os);
}

/** The kind of file a /download/launcher/… link gives, or null */
export function kindOf(href: string): Kind | null {
  const kind = href.match(/^\/download\/launcher\/(?:(?:stable|nightly)\/)?(windows|linux)$/)?.[1];
  return isKind(kind) ? kind : null;
}
