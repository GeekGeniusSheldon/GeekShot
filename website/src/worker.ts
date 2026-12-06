// The Worker serving longshot.magicbean.dev (wrangler.jsonc's main). Cloudflare serves the built pages and files
// (dist/client) without it. It runs for /install/ (wrangler.jsonc's assets.run_worker_first), which it fills in with the
// launcher's live versions (lib/install-page.ts), and for paths with no file: the download links and the versions
// (lib/download-route.ts), and the not-found page. Small on purpose: no Astro, no Starlight, nothing of the docs; under
// `astro dev`, src/pages/download/ answers the same paths with the same functions.
import { serveInstallPage } from './lib/install-page.ts';
import { answerDownload, answerVersions } from './lib/download-route.ts';

interface Env { ASSETS: { fetch(request: Request | URL | string): Promise<Response> } }
interface Context { waitUntil(promise: Promise<unknown>): void }

export default {
  async fetch(request: Request, env: Env, ctx: Context): Promise<Response> {
    const { pathname } = new URL(request.url);
    const read = request.method === 'GET' || request.method === 'HEAD';
    if (read && pathname === '/install/') return serveInstallPage(request, env, ctx);
    if (read && pathname === '/download/launcher/versions.json') return answerVersions(ctx);
    if (read && (pathname === '/download' || pathname.startsWith('/download/'))) {
      return answerDownload(decodeURIComponent(pathname.slice('/download'.length)), ctx);
    }
    // (any other path with no file: the site's not-found page)
    const asset = await env.ASSETS.fetch(request);
    if (asset.status !== 404) return asset;
    const page = await env.ASSETS.fetch(new URL('/404.html', request.url));
    return new Response(request.method === 'HEAD' ? null : page.body, { status: 404, headers: page.headers });
  },
};
