// The mods page (docs/user/using-mods.md) opens with a card to Longshot Mods, the site to find mods on, laid out as the
// front page's download card: the guide explains mods, the card is where to get them.
import { modsUrl } from '../site.ts';

// (one HTML block, with no blank line in it, so Markdown leaves it whole; its title is no heading, so the page's
// table of contents stays the guide's own, and search leaves it out, so the page's excerpt is the guide's)
const card = [
  '<section class="mods-site striped not-content" aria-labelledby="mods-site-title" data-pagefind-ignore>',
  '<img src="/branding/longshot-hero.png" alt="" width="88" height="88" decoding="async">',
  '<div>',
  '<p class="eyebrow">LONGSHOT MODS</p>',
  '<p class="mods-site-title" id="mods-site-title">Get mods.</p>',
  '<p class="mods-site-lead">Browse the mods made for Longshot, then install them from the launcher.</p>',
  '</div>',
  `<a class="button primary" href="${modsUrl}">Browse mods <span aria-hidden="true">→</span></a>`,
  '</section>',
].join('\n');

export function formatModsGuide(text: string): string {
  return `\n${card}\n\n${text.trimStart()}`;
}
