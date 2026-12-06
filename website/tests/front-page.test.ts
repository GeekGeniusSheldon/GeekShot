// The front page's facts from Forgejo (src/lib/front-page.ts). No network: Forgejo is a stand-in.
import assert from 'node:assert/strict';
import test from 'node:test';
import { collectFrontPage, formatCount, latestStable, mergedPulls, pullTitle, withinBudget } from '../src/lib/front-page.ts';

const API = 'https://git.magicbean.dev/api/v1/repos/MagicBeanDev/Longshot';
// (a pull request as /issues?type=pulls lists it)
const pull = (number: number, merged: boolean, day = number) => ({
  number, title: `fix(ui)!: change ${number}`,
  pull_request: { merged, merged_at: merged ? new Date(Date.UTC(2026, 0, 1 + (day % 300))).toISOString() : null },
});

/** A Forgejo answering from pages of closed pull requests (50 a page) and a latest release */
function forge(pulls: object[], latest: object | null | 'error' = null) {
  const asked: string[] = [];
  const fetcher = (async (url: string) => {
    asked.push(url);
    if (url === `${API}/releases/latest`) return latest === 'error' ? new Response('', { status: 500 }) : latest ? Response.json(latest) : new Response('', { status: 404 });
    const page = Number(new URL(url).searchParams.get('page'));
    assert(url.startsWith(`${API}/issues?type=pulls&state=closed&`), url);
    return Response.json(pulls.slice((page - 1) * 50, page * 50), { headers: { 'X-Total-Count': String(pulls.length) } });
  }) as typeof fetch;
  return { fetcher, asked };
}

test('pull request titles lose their conventional-commit prefix and start with a capital', () => {
  assert.equal(pullTitle('fix(ui): the menu closes on Escape'), 'The menu closes on Escape');
  assert.equal(pullTitle('feat(vk)!: texture packs load while the game runs'), 'Texture packs load while the game runs');
  assert.equal(pullTitle('perf: faster loads'), 'Faster loads');
  assert.equal(pullTitle('Docs say so'), 'Docs say so');
  assert.equal(pullTitle('fix: crash in Kokiri Forest'), 'Crash in the starting forest');   // (public-copy.ts's wording)
});

test('big numbers get thousands separators', () => {
  assert.equal(formatCount(1250), '1,250');
  assert.equal(formatCount(999), '999');
  assert.equal(formatCount(1234567), '1,234,567');
});

test('only merged pull requests count, over every page; the newest seven are listed', async () => {
  const pulls = [...Array(123)].map((_, i) => pull(i + 1, i % 5 !== 0));
  const { fetcher, asked } = forge(pulls);
  const { count, recent } = await mergedPulls(fetcher, { atOnce: 2 });
  assert.equal(count, pulls.filter(p => p.pull_request.merged).length);
  assert.deepEqual(asked.map(url => new URL(url).searchParams.get('page')), ['1', '2', '3']);   // (X-Total-Count: three pages)
  assert.equal(recent.length, 7);
  assert.deepEqual(recent.map(p => p.number), [123, 122, 120, 119, 118, 117, 115]);
  assert.equal(recent[0].title, 'Change 123');
  assert.equal(recent[0].url, 'https://git.magicbean.dev/MagicBeanDev/Longshot/pulls/123');
});

test('the stable release, or none', async () => {
  const release = { tag_name: 'v3.2.0', draft: false, prerelease: false, published_at: '2026-11-24T02:47:08Z' };
  assert.deepEqual(await latestStable(forge([], release).fetcher),
    { tag: 'v3.2.0', url: 'https://git.magicbean.dev/MagicBeanDev/Longshot/releases/tag/v3.2.0', publishedAt: '2026-11-24T02:47:08Z' });
  assert.equal(await latestStable(forge([], null).fetcher), null);
  await assert.rejects(latestStable(forge([], { ...release, prerelease: true }).fetcher));
});

test('what can\'t be read is left out, and the rest kept', async (t) => {
  t.mock.method(console, 'warn', () => {});
  const failing = (async (url: string) => url.includes('type=pulls') ? new Response('', { status: 502 }) : Response.json(
    { tag_name: 'v3.2.0', draft: false, prerelease: false, published_at: '2026-11-24T02:47:08Z' })) as typeof fetch;
  const page = await collectFrontPage(failing);
  assert.equal(page.stable?.tag, 'v3.2.0');
  assert.equal(page.merged, null);
  assert.deepEqual(page.recent, []);
  const noRelease = await collectFrontPage(forge([pull(1, true)], 'error').fetcher);
  assert.equal(noRelease.stable, null);
  assert.equal(noRelease.merged, 1);
});

test('Forgejo taking too long leaves the facts out instead of holding the page', async (t) => {
  t.mock.method(console, 'warn', () => {});
  const hanging = ((_: string, init: RequestInit) => new Promise((_, fail) => init.signal!.addEventListener('abort', () => fail(init.signal!.reason)))) as typeof fetch;
  const started = Date.now();
  const page = await collectFrontPage(hanging, 50);
  assert(Date.now() - started < 2000);
  assert.equal(page.stable, null);
  assert.equal(page.merged, null);
  assert.equal(await withinBudget(new Promise(() => {}), 10), null);
  assert.equal(await withinBudget(Promise.resolve(3), 1000), 3);
});
