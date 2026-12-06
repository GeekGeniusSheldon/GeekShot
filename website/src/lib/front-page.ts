// The front page's project facts (components/LongshotHome.astro), read from Forgejo once per build (or dev server):
// the stable release, how many pull requests have been merged, and the last few of them. Whatever can't be read is
// left out of the page; the build goes on.
import { repository } from '../site.ts';
import { apiFor, USER_AGENT } from './forge.ts';
import { publicGameText } from './public-copy.ts';

export interface StableRelease { tag: string; url: string; publishedAt: string }
export interface MergedPull { number: number; title: string; url: string; mergedAt: string }
export interface FrontPage {
  stable: StableRelease | null;
  /** merged pull requests, all time */
  merged: number | null;
  /** the newest merged first */
  recent: MergedPull[];
  generatedAt: string;
}

const API = apiFor();
const PER_PAGE = 50;   // (Forgejo's most a page)
export const RECENT = 7;

/** A pull request's title for the list: without its conventional-commit prefix ("fix(ui): ", "feat(vk)!: "), its first
 * letter a capital, and none of the game's names (public-copy.ts) */
export function pullTitle(title: string): string {
  const plain = title.trim().replace(/^[a-z]+(?:\([^)]*\))?!?:\s*/i, '');
  return publicGameText(plain.charAt(0).toUpperCase() + plain.slice(1));
}

/** A count with thousands separators: 1,250 */
export const formatCount = (n: number) => n.toLocaleString('en-US');

async function request(fetcher: typeof fetch, url: string, signal?: AbortSignal) {
  return fetcher(url, { headers: { Accept: 'application/json', 'User-Agent': USER_AGENT },
    signal: signal ? AbortSignal.any([signal, AbortSignal.timeout(60000)]) : AbortSignal.timeout(60000), redirect: 'error' });
}
async function getJson(fetcher: typeof fetch, url: string, { allowNotFound = false, signal }: { allowNotFound?: boolean; signal?: AbortSignal } = {}) {
  const response = await request(fetcher, url, signal);
  if (allowNotFound && response.status === 404) return null;
  if (!response.ok) throw new Error(`Forgejo ${new URL(url).pathname}: HTTP ${response.status}`);
  return { data: await response.json(), total: Number(response.headers.get('x-total-count')) };
}

/** The newest stable release (Forgejo's latest: not a draft, not a pre-release), or null when there is none */
export async function latestStable(fetcher: typeof fetch = fetch, signal?: AbortSignal): Promise<StableRelease | null> {
  const release = (await getJson(fetcher, `${API}/releases/latest`, { allowNotFound: true, signal }))?.data;
  if (!release) return null;
  if (release.draft !== false || release.prerelease !== false || typeof release.tag_name !== 'string' ||
      !Number.isFinite(Date.parse(release.published_at))) throw new Error('Forgejo gave an invalid latest release');
  return { tag: release.tag_name, url: `${repository}/releases/tag/${encodeURIComponent(release.tag_name)}`, publishedAt: release.published_at };
}

/** Every closed pull request: the merged ones' count and the newest of them. Listed through /issues?type=pulls, whose
 * items carry pull_request.merged and merged_at: /pulls runs git for each pull request in a page, ~8.8 s a page against
 * ~0.5 s (2026-12-05). The first page's X-Total-Count says how many pages follow, read atOnce at a time. */
export async function mergedPulls(fetcher: typeof fetch = fetch, { atOnce = 8, maxPages = 200, signal }: { atOnce?: number; maxPages?: number; signal?: AbortSignal } = {}) {
  const page = (n: number) => getJson(fetcher, `${API}/issues?type=pulls&state=closed&limit=${PER_PAGE}&page=${n}`, { signal });
  const first = await page(1);
  const pages = Math.ceil(first!.total / PER_PAGE);
  if (!Number.isSafeInteger(pages) || pages < 0) throw new Error('Forgejo gave no pull request count');
  if (pages > maxPages) throw new Error(`more than ${maxPages} pages of pull requests`);
  const lists = [first!.data];
  for (let n = 2; n <= pages; n += atOnce) {
    const batch = await Promise.all(Array.from({ length: Math.min(atOnce, pages - n + 1) }, (_, i) => page(n + i)));
    lists.push(...batch.map(b => b!.data));
  }
  const merged: MergedPull[] = [];
  for (const items of lists) {
    if (!Array.isArray(items)) throw new Error('Forgejo gave no pull request list');
    for (const item of items) {
      const pr = item.pull_request;
      if (!pr || pr.merged !== true) continue;
      if (!Number.isSafeInteger(item.number) || typeof item.title !== 'string' || !Number.isFinite(Date.parse(pr.merged_at))) {
        throw new Error('Forgejo gave an invalid pull request');
      }
      merged.push({ number: item.number, title: pullTitle(item.title), url: `${repository}/pulls/${item.number}`, mergedAt: pr.merged_at });
    }
  }
  // (a pull request merged while the pages were read may be on two of them)
  const unique = [...new Map(merged.map(m => [m.number, m])).values()];
  const recent = unique.sort((a, b) => Date.parse(b.mergedAt) - Date.parse(a.mergedAt) || b.number - a.number).slice(0, RECENT);
  return { count: unique.length, recent };
}

/** promise, or null once ms have passed: for what the page can go without */
export async function withinBudget<T>(promise: Promise<T>, ms = BUDGET_MS): Promise<T | null> {
  let timer: ReturnType<typeof setTimeout> | undefined;
  const late = new Promise<null>(done => { timer = setTimeout(() => done(null), ms); });
  try { return await Promise.race([promise, late]); } finally { clearTimeout(timer); }
}

/** How long the front page waits for Forgejo, all of it: past that, the page goes without what hasn't come */
export const BUDGET_MS = 30000;

export async function collectFrontPage(fetcher: typeof fetch = fetch, budgetMs = BUDGET_MS): Promise<FrontPage> {
  // (one budget for every request: past it they are all stopped, and what hadn't come is left out)
  const abort = new AbortController();
  const timer = setTimeout(() => abort.abort(new Error(`Forgejo gave no answer in ${budgetMs / 1000} s`)), budgetMs);
  const [stable, pulls] = await Promise.allSettled([latestStable(fetcher, abort.signal), mergedPulls(fetcher, { signal: abort.signal })])
    .finally(() => clearTimeout(timer));
  for (const result of [stable, pulls]) {
    if (result.status === 'rejected') console.warn(`Front page: left out for this build: ${result.reason?.message ?? result.reason}`);
  }
  return {
    stable: stable.status === 'fulfilled' ? stable.value : null,
    merged: pulls.status === 'fulfilled' ? pulls.value.count : null,
    recent: pulls.status === 'fulfilled' ? pulls.value.recent : [],
    generatedAt: new Date().toISOString(),
  };
}

let built: Promise<FrontPage> | undefined;
/** One collection per build (or dev server) */
export const buildFrontPage = () => (built ??= collectFrontPage());
