# Longshot website

The Astro/Starlight site at https://longshot.magicbean.dev: the front page, the player guides and the launcher's
download links. The game build is independent of this directory. Production deploys from main through
MagicBeanAdmin/Release's `longshot-website.yml` (after a push to `main`, and hourly); a pull request's preview is its
`longshot-website-preview.yml`, for a branch of this repository or a fork's with the label `preview`.

## Working on it

Use Node 22.23.4 or newer with the pinned lockfile. From `website/`:

```sh
npm ci
npx playwright install --only-shell chromium # once per Playwright version, for the layout check
npm run dev        # every page, live, in Node: http://127.0.0.1:4321/
npm run build      # the site and the Worker, into dist/
npm run check      # after a build: the built site's checks, then the tests
npx wrangler dev -c dist/server/wrangler.json --port 8788   # the built site with its Worker, as deployed
```

`npm run dev` serves the download routes too (`src/pages/download/`, the same functions as the Worker), and `/install/`
as built, whose script asks `versions.json` for the launcher versions. Only `wrangler dev` shows `/install/` as the
Worker fills it in. Project URLs and the canonical origin are in `src/site.ts`; the Forgejo repositories and the
User-Agent the site sends in `src/lib/forge.ts`; the Discord invite and logo in `src/lib/discord.ts`.

## What the build makes, and what deploys it

`astro build` (with Astro's Cloudflare adapter, which `astro.config.ts` adds for builds only) writes:

- `dist/client/`: every page and file, built ahead of time. Cloudflare serves these as they are (Workers static
  assets), with `public/_headers` and the generated `_redirects`.
- `dist/server/`: the Worker, `src/worker.ts` bundled as `entry.mjs`, and `dist/server/wrangler.json`, the
  configuration to deploy (made from `wrangler.jsonc`, with `dist/client` as its assets). `wrangler deploy` from
  `website/` finds it through `.wrangler/deploy/config.json`; a deploy job must upload exactly that pair,
  `dist/client` and `dist/server/wrangler.json`, not `wrangler.jsonc` from the source tree. The folder also holds
  Astro's own server output for the download routes, which the Worker never loads (see below); it counts towards the
  upload, about 450 KB compressed in all (2026-12-05), far under the free plan's 3 MB.

The Worker (`src/worker.ts`) is small on purpose: no Astro, no Starlight, nothing of the docs. It runs only for
`/install/` (`assets.run_worker_first` in `wrangler.jsonc`) and for paths with no file:

- `/install/`: the built page streamed through Cloudflare's `HTMLRewriter` with the launcher's live versions filled in
  (`src/lib/install-page.ts`): the best channel's version and the Longshot version it builds, each button pinned to
  that release's file with its format and size, each channel's SHA-256s from its signed `SHA256SUMS`, and the versions
  for the channel picker. Nothing depends on the visitor, so the page is cached publicly for a minute. If the releases
  can't be read, the page goes out as built (`no-store`), and its script asks for the versions itself.
- `/download/…` (`src/lib/download-route.ts`): the download links below.
- anything else with no file: the site's `404.html`.

The visitor's OS is chosen in the browser, never on the server (Cloudflare's cache ignores `Vary: User-Agent`):
`src/lib/launcher-channel.ts` makes that OS's button the main one, leaves its notes open and first and folds the other
OS's. Without JavaScript both buttons are main ones, both OS's notes are open, and the buttons link
`/download/launcher/<os>`, which redirects to the newest file. The channel, version, size and button logic the Worker
and the browser share is `src/lib/launcher-view.ts`.

## Download links

Permanent links to the newest [Longshot Launcher](https://git.magicbean.dev/MagicBeanDev/LongshotLauncher/releases),
for READMEs, release notes and chat. Forgejo's `/releases/latest` covers stable only; these cover each channel.

| Link | Goes to |
|---|---|
| `/download/`, `/download/launcher` | the install page |
| `/download/launcher/<os>` | that file of the best channel there is: stable, else nightly |
| `/download/launcher/<channel>` | the newest release page of `stable` or `nightly` (`rc`, the channel there was, goes to stable) |
| `/download/launcher/<channel>/<os>` | that file of the channel's newest release, such as `/download/launcher/stable/windows` |
| `/download/launcher/versions.json` | each channel's launcher version and exact files, for pages the Worker didn't fill in |

`<os>` is `windows` (`…-windows-x64.exe`, or `…-windows-x64-setup.exe` before launcher v2), `linux`
(`…-linux-x64.AppImage`, or `…-x86_64.AppImage`), or `windows-portable` for old links (the Windows program, which has
portable mode built in since v2, else the old `…-windows-x64-portable.zip`). A link is a `302` to the file on the
release mirror, releases.magicbean.dev (or, for a release the mirror doesn't hold, git-cdn.magicbean.dev), kept a minute. A path no release could answer is a `404` page at once, without reading the
releases; a channel or file that isn't there is a `404` page that says so and names the newest launcher; an unreadable
release list is a `502` page. Error pages are never cached. The channels follow the launcher's own rules
(`Core/ReleaseManifest.cs`, `scripts/release.py newest`): `src/lib/launcher-releases.ts`. The launcher's and the
game's release lists are read at once from the release mirror's `releases.json` (MagicBeanDev/Release's
`scripts/mirror.py`, no Worker in front), or through git-cdn.magicbean.dev when the mirror has no usable list within 3
seconds, and kept 60 seconds in Cloudflare's cache.

## News

A post is a page in `src/content/docs/news/` with a `date` in its front matter (`date: 2026-12-05`): it shows under
the post's title, and `/news/` lists every dated post, newest first. Add a line for it to the sidebar's News group in
`astro.config.ts` (Starlight's generated groups cannot read this site's pages). `/news.json` lists the posts for
Longshot Launcher's News panel: each one's title, date, description and page.

## Pages from the repository's documents

`src/content-pages.ts` lists the pages made from the repository's own documents (`docs/user/*.md`), each site path
with the file it is made from; `src/repo-docs/` renders them. Edit those files, not the site: only the listed pages
are published, and their other relative links go to the Forgejo source tree. Some get a presentation of their own,
from their source text, keeping its anchors:

- **Install** (`docs/user/getting-started.md`): each section a card; the download links become buttons with the
  channel picker, the "**Windows:**" and "**Linux…:**" notes each a fold of its own, and a place for the SHA-256s
  (`format-install.ts`). `npm run check` fails if the built page lacks a place the Worker or the script fills in.
- **Settings** (`docs/user/graphics-and-controls.md`): its table of every menu row becomes a card a setting, laid out
  as the menu mod lays them out (`game/mods/*/mod.toml`, `game/mods/menu/src/layout.ts`). A row missing, extra, out of
  order or without the condition the menu shows it under stops the build.
- **Help** (`docs/user/common-issues.md`): a `##` group for each moment a problem shows up, each `###` problem ending in
  a line of report searches; the old topic anchors open their cards.
- **Updates & saves** (`docs/user/updates-and-saves.md`): `/saves/transfer/` redirects to its "Moving saves" section.

## Read from Forgejo when the site is built

- The front page (`src/lib/front-page.ts`): the stable release, the number of merged pull requests and the last seven
  of them (their titles without the `fix(ui):` prefix).
- The team page (`/about/team/`, `src/lib/contributors.ts`): the people with the most commits (Hookshot's history
  included); the front page shows how many.

They are as fresh as the last build (production rebuilds hourly). Whatever can't be read is left out of the page with
a warning in the build log; the build goes on.

## Checks

`npm run check` runs `scripts/check-site.ts` on the built site (every local link, asset and anchor resolves, every
"Edit page" link names a file in the repository, no page names the game, the install page has its fill-in places,
`/schemas/mod.schema.json` is served) and then `node --test tests/*.test.ts`. The reading-column test renders the
built About and News pages in headless Chromium and checks their desktop gutters and title alignment. On Linux, use
`npx playwright install --with-deps --only-shell chromium` if the browser's system libraries are missing. The checks
never build or launch the game.

Imported menu descriptions and pull request titles pass through `src/lib/public-copy.ts`, which rewords the game's
names. In page prose the check rejects the game's title, its maker and the consoles (`GAME_BRANDING`); areas, items
and characters may be named. Literal
commands, save paths and product names are kept; never rename a real file path or setting to hide a term.

Review rendered desktop and mobile layouts, keyboard access and the live install page through `wrangler dev`, and
record the browsers and screenshots in the pull request: the build and the tests don't establish visual correctness.

## mod.toml's schema

`/schemas/mod.schema.json` is `public/schemas/mod.schema.json`, the JSON Schema every mod's `mod.toml` names on its
first line (`#:schema`). It is made by the game's reader of manifests (`game/crates/api/src/manifest/schema.rs`), never by hand:
after a change there, `cargo run -q -p api --example mod_schema > website/public/schemas/mod.schema.json` from the
repository's root. The api test `the_website_serves_this_schema` fails while the copy differs, and `npm run check`
checks the built site serves it. `public/_headers` serves it as `application/schema+json`, cached an hour, to any
origin.
