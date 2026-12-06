// The project's Forgejo, for everything the site reads from it: one place for its address, the repositories and the
// User-Agent the site sends (Cloudflare refuses requests with no browser or tool User-Agent).
import { repository } from '../site.ts';

export const FORGE = new URL(repository).origin;
/** Longshot itself, as owner/name */
export const GAME_REPO = new URL(repository).pathname.slice(1);
/** The Longshot Launcher, as owner/name */
export const LAUNCHER_REPO = 'MagicBeanDev/LongshotLauncher';
export const launcherRepository = `${FORGE}/${LAUNCHER_REPO}`;
/** Forgejo's API for a repository (Longshot's unless said) */
export const apiFor = (repo = GAME_REPO) => `${FORGE}/api/v1/repos/${repo}`;
export const USER_AGENT = 'longshot-website (+https://longshot.magicbean.dev)';
