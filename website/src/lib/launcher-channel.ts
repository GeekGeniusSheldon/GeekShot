// The install page's launcher downloads in the browser (the page: repo-docs/format-install.ts). The visitor's own OS
// is picked here, never on the server, so every visitor gets the same cacheable page: its button becomes the main one,
// its notes stay open and come first, and the other OS's fold. The channel picker moves the buttons to the chosen
// channel's files, from the versions the Worker left in the page (lib/install-page.ts), else from versions.json. With no
// script, the page works as built: both buttons link /download/launcher/<os>, the best channel's newest file.
import {
  fileDetail, launcherHref, preferredPlatform, statusText, validateLauncherVersions, versionText,
  type Channel, type Kind, type LauncherVersions,
} from './launcher-view.ts';

const VERSIONS_URL = '/download/launcher/versions.json';

/** The visitor's OS first: its button the main one, its notes open and first, the other OS's folded */
export function showVisitorOs(document: Document, os: Kind | null) {
  if (!os) return;
  for (const link of document.querySelectorAll<HTMLElement>('a[data-launcher-kind]')) {
    link.classList.toggle('primary', link.dataset.launcherKind === os);
  }
  const notes = [...document.querySelectorAll<HTMLDetailsElement>('details.install-os[data-os]')];
  const mine = notes.find(note => note.dataset.os === os);
  if (!mine) return;
  for (const note of notes) note.open = note === mine;
  mine.setAttribute('data-visitor-os', '');
  if (notes[0] !== mine) notes[0].before(mine);
}

export function installLauncherChannel(document: Document, fetcher: typeof fetch = fetch) {
  showVisitorOs(document, preferredPlatform(document.defaultView?.navigator.userAgent || ''));
  const root = document.querySelector<HTMLElement>('[data-launcher-channel]');
  if (!root) return;
  const links = [...document.querySelectorAll<HTMLAnchorElement>('a[data-launcher-kind]')].map(link => ({
    link, kind: link.dataset.launcherKind as Kind,
    // (the button's own text, without the size the Worker may have added)
    label: link.firstChild?.textContent ?? link.textContent ?? '',
  }));
  const version = document.querySelector('[data-launcher-version]');
  const radios = [...root.querySelectorAll<HTMLInputElement>('input[type="radio"]')];
  let versions: LauncherVersions | null = null;
  let changedByUser = false;

  const update = () => {
    const picked = radios.find(radio => radio.checked)?.value || '';
    const channel = (picked || versions?.bestChannel || '') as Channel | '';
    const release = (versions && channel && versions.channels[channel]) || null;
    for (const { link, kind, label } of links) {
      const download = release?.downloads[kind];
      link.textContent = label;
      if (versions && !download) {
        link.removeAttribute('href');
        link.setAttribute('role', 'link');
        link.setAttribute('aria-disabled', 'true');
        link.textContent = `${label} — unavailable`;
        continue;
      }
      // (pinned to the release whose version is shown: a newer one published meanwhile can't change it)
      link.setAttribute('href', download || launcherHref(`/download/launcher/${kind}`, changedByUser ? picked : ''));
      link.removeAttribute('role');
      link.removeAttribute('aria-disabled');
      const detail = fileDetail(release, kind);
      if (detail) {
        const small = document.createElement('small');
        small.textContent = detail;
        link.append(small);
      }
    }
    if (version && versions) version.textContent = versionText(release);
  };
  const take = (data: unknown) => {
    versions = validateLauncherVersions(data);
    for (const radio of radios) {
      radio.disabled = !versions.channels[radio.value as Channel];
      const availability = radio.parentElement?.querySelector('small');
      if (availability) availability.textContent = radio.disabled ? 'unavailable' : '';
      if (!changedByUser) radio.checked = radio.value === versions.bestChannel;
    }
    update();
  };

  root.addEventListener('change', () => { changedByUser = true; update(); });
  // (each channel's own links work even when the versions can't be read)
  root.hidden = false;
  for (const radio of radios) radio.disabled = false;
  const given = root.dataset.launcherVersions;
  if (given) {
    try { take(JSON.parse(given)); return; } catch { /* (ask for them, below) */ }
  }
  update();
  if (!version) return;
  version.textContent = 'Checking the current launcher version…';
  return fetcher(VERSIONS_URL, { headers: { Accept: 'application/json' }, signal: AbortSignal.timeout(10000) })
    .then(response => {
      if (!response.ok) throw new Error('Launcher versions unavailable');
      return response.json();
    })
    .then(take)
    .catch(() => { version.textContent = 'Version information is unavailable. Try refreshing this page.'; });
}

/** The front page's launcher version ([data-launcher-status]); left as built if the versions can't be read */
export async function installLauncherStatus(document: Document, fetcher: typeof fetch = fetch) {
  const statuses = [...document.querySelectorAll<HTMLElement>('[data-launcher-status]')];
  if (!statuses.length) return;
  try {
    const response = await fetcher(VERSIONS_URL, { signal: AbortSignal.timeout(10000) });
    if (!response.ok) return;
    const text = statusText(validateLauncherVersions(await response.json()));
    for (const status of statuses) status.textContent = text;
  } catch { /* (the link to the install page still works) */ }
}
