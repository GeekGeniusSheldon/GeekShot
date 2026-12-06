// The install page (docs/user/getting-started.md) as cards, with its launcher downloads as buttons. Every source
// section, command and link is kept. The built page is what visitors get without scripts; the Worker fills the live
// launcher versions in (src/lib/install-page.ts), and the browser picks the visitor's OS (src/lib/launcher-channel.ts).
import { discordCallout } from '../lib/discord.ts';
import { CHANNELS, CHANNEL_NAMES, kindOf } from '../lib/launcher-view.ts';

// Split actual Markdown headings, never heading-like lines inside fenced code samples.
export function sectionsAt(text, level) {
  const sections = [{ title: '', heading: '', body: '' }];
  let fence = null;
  for (const line of text.match(/[^\n]*\n|[^\n]+$/g) || []) {
    const marker = line.match(/^ {0,3}(`{3,}|~{3,})/);
    if (marker) {
      if (!fence) fence = marker[1];
      else if (marker[1][0] === fence[0] && marker[1].length >= fence.length) fence = null;
      sections.at(-1).body += line;
      continue;
    }
    const heading = !fence && line.match(new RegExp(`^#{${level}} ([^\\n]+)\\n?$`));
    if (heading) sections.push({ title: heading[1], heading: line, body: '' });
    else sections.at(-1).body += line;
  }
  return sections;
}

const wrap = (css, content) => `\n<div class="${css}">\n\n${content.trim()}\n\n</div>\n`;

export function formatInstallHub(source) {
  return wrap('install-hub', sectionsAt(source, 2).map(section => section.title
    ? wrap('install-hub-card', section.heading + '\n' + downloadCard(section.body)) : section.body).join('\n')) +
    '\n' + discordCallout('Ask for help, share your setup, and follow what\'s coming next with the team and other players.') + '\n';
}

// A section whose list links only /download/… gets buttons; with launcher links, the channel picker, the version line,
// each OS's own notes in a fold of its own and, at the card's end, the place for the files' SHA-256s.
function downloadCard(body) {
  let launcher = false;
  body = body.replace(/^(?:- \[[^\]]+\]\(\/download\/[^)\s]+\)\n)+/m, (list) => {
    const links = [...list.matchAll(/- \[([^\]]+)\]\(([^)\s]+)\)/g)];
    launcher = links.some(([, , url]) => kindOf(url));
    // (every button is a main one until the browser knows the visitor's OS)
    const buttons = `<div class="download-buttons">\n${links.map(([, text, url]) => {
      const kind = kindOf(url);
      return `<a class="button primary" href="${url}"${kind ? ` data-launcher-kind="${kind}"` : ''}>${text}</a>`;
    }).join('\n')}\n</div>\n`;
    return (launcher ? channelPicker() +
      '<p class="launcher-version"><span data-launcher-version role="status">Enable JavaScript to see the current launcher version.</span><br>\n' +
      'The launcher builds Longshot on your PC from your own copy of the game, and keeps both up to date. ' +
      'The launcher has its own version numbers, separate from Longshot\'s: you download the launcher, and it gets Longshot for you.</p>\n' : '') + buttons;
  });
  if (!launcher) return body;
  return osNotes(body).trimEnd() + '\n\n' + HASHES + '\n';
}

// The launcher's channels (lib/launcher-view.ts). Hidden until the browser's script runs it: without scripts, the
// buttons keep the best channel there is. No channel starts selected: the script picks the best one.
// (a radiogroup, not a fieldset: a legend can't line up in the row of pills)
const channelPicker = () =>
  `<div class="launcher-channel" role="radiogroup" aria-labelledby="launcher-channel-label" data-launcher-channel hidden>\n` +
  `<span id="launcher-channel-label">Channel</span>\n` +
  CHANNELS.map(c => `<label><input type="radio" name="launcher-channel" value="${c}"> ${CHANNEL_NAMES[c]} <small></small></label>`).join('\n') +
  `\n<p data-launcher-channel-note>Stable is the recommended way to play. Nightly gets changes first, for testing.</p>\n</div>\n`;

// The Worker puts each channel's checked SHA-256s here (lib/install-page.ts); as built, where to find them.
const HASHES = '<div class="launcher-hashes-slot" data-launcher-hashes><p class="launcher-hashes-note">Each release lists its ' +
  'files\' SHA-256 in a signed <code>SHA256SUMS</code>: <a href="/help/verify/">check a download</a>.</p></div>';

// "**Windows:** …" and "**Linux and SteamOS:** …" paragraphs: each in a fold of its own, open as built. The browser
// leaves the visitor's own open and first, and folds the other (lib/launcher-channel.ts).
function osNotes(body) {
  return body.split(/\n{2,}/).map(paragraph => {
    const m = paragraph.match(/^\*\*((Windows|Linux)[^*:]*):\*\*\s*/);
    if (!m) return paragraph;
    let text = paragraph.slice(m[0].length);
    text = text[0].toUpperCase() + text.slice(1);
    // (the Linux command on a line of its own, to copy; its name pattern matching the AppImage's current name,
    // …-linux-x64.AppImage, as well as its old one, …-x86_64.AppImage)
    text = text.replace(/,? or run\s+`(chmod \+x [^`]+)`\.?\s*/, (_, command) =>
      `, or run this in the folder you downloaded it to:\n\n\`\`\`sh\n${command.replace(/-(?:x86_64|linux-x64)\.AppImage$/, '.AppImage')}\n\`\`\`\n\n`);
    return `<details class="install-os" data-os="${m[2].toLowerCase()}" open>\n<summary>${m[1]}</summary>\n\n${text.trim()}\n\n</details>`;
  }).join('\n\n');
}
