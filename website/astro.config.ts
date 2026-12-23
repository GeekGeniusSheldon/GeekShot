import { fileURLToPath } from 'node:url';
import { defineConfig } from 'astro/config';
import starlight from '@astrojs/starlight';
import cloudflare from '@astrojs/cloudflare';
import { unified } from '@astrojs/markdown-remark';
import { repository, siteUrl, editUrl } from './src/site.ts';
import { DISCORD_URL } from './src/lib/discord.ts';
import { repoAssets } from './src/repo-docs/assets.ts';
import { rehypeKeyboardScroll } from './src/repo-docs/keyboard-scroll.ts';

// `astro build` also builds the Worker (src/worker.ts), with Astro's Cloudflare adapter, into dist/server; `astro dev`
// serves every page in Node, src/pages/download/ for the download routes, and /install/ as built (its browser script
// asks for the launcher versions itself).
const cloudflareOnBuild = {
  name: 'longshot:cloudflare-on-build',
  hooks: {
    'astro:config:setup': ({ command, updateConfig }) => {
      if (command !== 'build') return;
      // (the pages built ahead of time are built in Node too: they read files and Forgejo)
      const adapter = cloudflare({ imageService: 'compile', prerenderEnvironment: 'node' });
      updateConfig({ adapter, integrations: [adapter],
        // (Satteri's WebAssembly build, which the server build reaches but never runs: src/lib/no-satteri.ts)
        vite: { resolve: { alias: { '@bruits/satteri-wasm32-wasi': fileURLToPath(new URL('./src/lib/no-satteri.ts', import.meta.url)) } } } });
    },
  },
};

export default defineConfig({
  site: siteUrl,
  redirects: { '/saves/transfer': '/saves/#moving-saves', '/progress': `${repository}/issues` },
  trailingSlash: 'ignore',
  // Every page is built ahead of time but the download routes (src/pages/download/), answered on each request from the
  // launcher's current releases. No sessions, so no KV store.
  session: false,
  markdown: { processor: unified({ rehypePlugins: [rehypeKeyboardScroll] }) },
  integrations: [cloudflareOnBuild, repoAssets(), starlight({
    expressiveCode: { plugins: [{
      name: 'Keyboard scroll fallback',
      hooks: {
        // Expressive Code replaces the original pre after the Markdown plugins.
        postprocessRenderedBlock: ({ renderData }) => rehypeKeyboardScroll()(renderData.blockAst),
      },
    }] },
    title: 'Longshot',
    description: 'Longshot by Team MagicBean: a static recompilation (recomp) that builds a native PC port from your own copy. Guides, project updates, and practical help.',
    favicon: '/branding/longshot.png',
    // The picture a shared link shows (Discord, Reddit, social sites); Starlight adds the title and description.
    head: [
      { tag: 'meta', attrs: { property: 'og:image', content: `${siteUrl}/social/longshot.png` } },
      { tag: 'meta', attrs: { property: 'og:image:width', content: '1200' } },
      { tag: 'meta', attrs: { property: 'og:image:height', content: '630' } },
      { tag: 'meta', attrs: { property: 'og:image:alt', content: 'Longshot by Team MagicBean: a native PC recompilation, built on your PC from your own copy.' } },
      { tag: 'meta', attrs: { name: 'twitter:card', content: 'summary_large_image' } },
    ],
    customCss: ['./src/styles/theme.css', './src/styles/content.css'],
    components: {
      Header: './src/components/Header.astro',
      Hero: './src/components/LongshotHero.astro',
      Footer: './src/components/Footer.astro',
      PageTitle: './src/components/PageTitle.astro',
      ThemeProvider: './src/components/ThemeProvider.astro',
      ThemeSelect: './src/components/ThemeSelect.astro',
    },
    editLink: { baseUrl: editUrl('website/') },
    tableOfContents: { minHeadingLevel: 2, maxHeadingLevel: 2 },
    sidebar: [
      { label: 'Get started', items: [
        { label: 'Install', slug: 'install' },
        { label: 'System requirements', slug: 'requirements' },
        { label: 'Steam Deck', slug: 'install/steam-deck' },
        { label: 'Settings', slug: 'settings' },
        { label: 'Updates & saves', slug: 'saves' },
        { label: 'Advanced setup', slug: 'settings/advanced' },
      ] },
      { label: 'News', items: [
        { label: 'All news', slug: 'news' },
        { label: 'Longshot 4.3', slug: 'news/longshot-4-3-0' },
        { label: 'Longshot 4.2', slug: 'news/longshot-4-2-0' },
        { label: 'Longshot 4.1', slug: 'news/longshot-4-1-0' },
        { label: 'Longshot 4.0', slug: 'news/longshot-4-0-0' },
      ] },
      { label: 'Help', items: [
        { label: 'Common problems', slug: 'help' },
        { label: 'Report a problem', slug: 'help/report' },
        { label: 'Report slow performance', slug: 'help/performance' },
        { label: 'Antivirus warnings', slug: 'help/antivirus' },
        { label: 'Check a download', slug: 'help/verify' },
      ] },
      { label: 'Mods', items: [
        { label: 'Mods', slug: 'mods' },
        { label: 'Mod packs', slug: 'mod-packs' },
      ] },
      { label: 'Development', items: [
        { label: 'Contributing', slug: 'contributing' },
        { label: 'Help us test (Beanstalk) ↗', link: 'https://beanstalk.magicbean.dev/how' },
        { label: 'Scrub a save', slug: 'saves/scrub' },
        { label: 'Source code ↗', link: repository },
      ] },
      { label: 'About', items: [
        { label: 'About Longshot', slug: 'about' },
        { label: 'What is a recomp?', slug: 'about/recomp' },
        { label: 'Team MagicBean', slug: 'about/team' },
        { label: 'Privacy', slug: 'privacy' },
        { label: 'Discord ↗', link: DISCORD_URL },
      ] },
    ],
  })],
});
