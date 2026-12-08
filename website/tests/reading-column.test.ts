import { strict as assert } from 'node:assert';
import { resolve } from 'node:path';
import { test } from 'node:test';
import { chromium } from 'playwright';

const build = resolve(process.env.WEBSITE_LAYOUT_BUILD ?? 'dist/client');
const origin = 'http://longshot.test';
const width = 1920;
const tolerance = 1;

test('desktop reading column is centered and aligned on About and News', async (t) => {
  const browser = await chromium.launch();
  t.after(() => browser.close());
  const page = await browser.newPage({ viewport: { width, height: 980 } });

  // Render the built page and its styles without a server or network requests.
  await page.route('**/*', (route) => {
    const { origin: host, pathname } = new URL(route.request().url());
    if (host !== origin) return route.abort();
    if (pathname === '/about/' || pathname === '/news/') {
      return route.fulfill({ path: resolve(build, '.' + pathname, 'index.html') });
    }
    if (/^\/_astro\/[\w.-]+\.css$/.test(pathname)) {
      return route.fulfill({ path: resolve(build, '.' + pathname) });
    }
    return route.abort();
  });

  for (const path of ['/about/', '/news/']) {
    await t.test(path, async () => {
      const response = await page.goto(origin + path, { waitUntil: 'load' });
      assert.ok(response?.ok(), 'the built page loads');
      assert.equal(await page.locator('html[data-has-sidebar][data-has-toc]').count(), 1);
      assert.ok(await page.locator('.right-sidebar-panel').isVisible(), 'the desktop contents rail is visible');

      const pane = await page.locator('.main-pane').boundingBox();
      const title = await page.locator('main h1').boundingBox();
      const body = await page.locator('main .sl-markdown-content').boundingBox();
      assert.ok(pane && title && body, 'the reading pane, title, and body have visible bounds');
      const left = body.x - pane.x;
      const right = pane.x + pane.width - (body.x + body.width);
      assert.ok(left > 0 && right > 0, 'the body has gutters inside the reading pane');
      assert.ok(Math.abs(left - right) <= tolerance, `body gutters should match: ${left}px left, ${right}px right`);
      assert.ok(Math.abs(title.x - body.x) <= tolerance, 'title and body should share a leading edge');
    });
  }
});
