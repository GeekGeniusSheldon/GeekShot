// The install page's launcher downloads in the browser (src/lib/launcher-channel.ts), on a stand-in for the page's DOM.
// No network.
import assert from 'node:assert/strict';
import test from 'node:test';
import { installLauncherChannel, installLauncherStatus, showVisitorOs } from '../src/lib/launcher-channel.ts';

const versions = {
  bestChannel: 'stable',
  channels: {
    stable: { tag: 'v1.0.5', game: 'v3.2.0', downloads: {
      windows: 'https://git-cdn.magicbean.dev/attachments/stable-windows',
      linux: 'https://git-cdn.magicbean.dev/attachments/stable-linux',
    }, sizes: { windows: 104 * 1048576 } },
    nightly: { tag: 'nightly-42-abcdef12', downloads: {
      windows: 'https://git-cdn.magicbean.dev/attachments/nightly-windows',
    } },
  },
};
const empty = { bestChannel: null, channels: { stable: null, nightly: null } };

/** An element: enough of the DOM for the script */
function element(attributes: Record<string, string> = {}, text = '') {
  const attrs = new Map(Object.entries(attributes));
  const dataset = new Proxy({}, { get: (_, key: string) => attrs.get('data-' + key.replace(/[A-Z]/g, c => '-' + c.toLowerCase())) });
  const el: any = {
    hidden: false, open: true, checked: false, disabled: false, children: [] as any[], parentElement: null,
    dataset, classes: new Set((attributes.class || '').split(' ').filter(Boolean)),
    get textContent() { return text + el.children.map(c => c.textContent).join(''); },
    set textContent(value) { text = value; el.children = []; },
    get firstChild() { return { textContent: text }; },
    getAttribute: (name: string) => attrs.get(name) ?? null,
    setAttribute: (name: string, value: string) => attrs.set(name, value),
    removeAttribute: (name: string) => attrs.delete(name),
    hasAttribute: (name: string) => attrs.has(name),
    append: (child: any) => el.children.push(child),
    classList: { toggle: (name: string, on: boolean) => on ? el.classes.add(name) : el.classes.delete(name) },
    listeners: [] as (() => void)[],
    addEventListener: (_: string, fn: () => void) => el.listeners.push(fn),
  };
  return el;
}

/** The install page as built: picker, version line, both buttons, both OS's notes */
function page(userAgent = 'Mozilla X11 Linux x86_64', given?: object) {
  const radios = ['stable', 'nightly'].map(value => {
    const radio = element({ value }); radio.value = value;
    radio.parentElement = { querySelector: () => radio.availability };
    radio.availability = element();
    return radio;
  });
  const root = element(given ? { 'data-launcher-versions': JSON.stringify(given) } : {});
  root.hidden = true;
  root.querySelectorAll = () => radios;
  const version = element({}, 'Enable JavaScript to see the current launcher version.');
  const links = ['windows', 'linux'].map(kind => element({ class: 'button primary', href: `/download/launcher/${kind}`, 'data-launcher-kind': kind },
    `Download for ${kind}`));
  const order: any[] = [];
  const notes = ['windows', 'linux'].map(os => {
    const note = element({ 'data-os': os });
    note.before = (other: any) => { order.splice(order.indexOf(other), 1); order.splice(order.indexOf(note), 0, other); };
    order.push(note);
    return note;
  });
  const document: any = {
    defaultView: { navigator: { userAgent } },
    createElement: () => element(),
    querySelector: (selector: string) => ({ '[data-launcher-channel]': root, '[data-launcher-version]': version })[selector] ?? null,
    querySelectorAll: (selector: string) => ({ 'a[data-launcher-kind]': links, 'details.install-os[data-os]': [...order] })[selector] ?? [],
  };
  const pick = (value: string) => { for (const r of radios) r.checked = r.value === value; for (const fn of root.listeners) fn(); };
  return { document, root, radios, version, links, notes, order, pick };
}
const json = (body: unknown) => async () => Response.json(body);

test('the visitor\'s OS comes first: its button the main one, its notes open and first, the other\'s folded', () => {
  const p = page('Mozilla X11 Linux x86_64');
  showVisitorOs(p.document, 'linux');
  assert.deepEqual(p.links.map(l => l.classes.has('primary')), [false, true]);
  assert.deepEqual(p.notes.map(n => n.open), [false, true]);
  assert.equal(p.order[0], p.notes[1]);
  assert(p.notes[1].hasAttribute('data-visitor-os'));
  // (no desktop OS known: both stay main ones, both notes open)
  const phone = page();
  showVisitorOs(phone.document, null);
  assert.deepEqual(phone.links.map(l => l.classes.has('primary')), [true, true]);
  assert.deepEqual(phone.notes.map(n => n.open), [true, true]);
});

test('the versions the Worker left in the page are used, with nothing to fetch', async () => {
  const p = page('Mozilla Windows NT 10.0', versions);
  await installLauncherChannel(p.document, async () => { throw new Error('nothing to fetch'); });
  assert.equal(p.root.hidden, false);
  assert.equal(p.radios[0].checked, true);
  assert.equal(p.version.textContent, 'Longshot Launcher v1.0.5 · For Longshot v3.2.0');
  assert.equal(p.links[0].getAttribute('href'), versions.channels.stable.downloads.windows);
  assert.equal(p.links[0].textContent, 'Download for windowsEXE · 104 MB');
  assert.deepEqual(p.links.map(l => l.classes.has('primary')), [true, false]);
  // (a channel without one of the files: that button unavailable, the other on its file)
  p.pick('nightly');
  assert.equal(p.version.textContent, 'Longshot Launcher nightly-42-abcdef12');
  assert.equal(p.links[0].getAttribute('href'), versions.channels.nightly.downloads.windows);
  assert.equal(p.links[1].getAttribute('href'), null);
  assert.equal(p.links[1].getAttribute('aria-disabled'), 'true');
  assert.equal(p.links[1].textContent, 'Download for linux — unavailable');
  p.pick('stable');
  assert.equal(p.links[1].getAttribute('href'), versions.channels.stable.downloads.linux);
  assert.equal(p.links[1].getAttribute('aria-disabled'), null);
});

test('without the Worker\'s versions, they are fetched; a channel picked meanwhile keeps its own', async () => {
  const p = page();
  let answer: (r: Response) => void = () => {};
  const ready = installLauncherChannel(p.document, (async (url: string) => {
    assert.equal(url, '/download/launcher/versions.json');
    return new Promise<Response>(done => { answer = done; });
  }) as typeof fetch);
  assert.equal(p.version.textContent, 'Checking the current launcher version…');
  assert.equal(p.links[0].getAttribute('href'), '/download/launcher/windows');   // (the best channel's route until then)
  p.pick('nightly');
  assert.equal(p.links[0].getAttribute('href'), '/download/launcher/nightly/windows');
  answer(Response.json(versions));
  await ready;
  assert.equal(p.radios[1].checked, true);
  assert.match(p.version.textContent, /nightly-42-abcdef12/);
  assert.equal(p.links[0].getAttribute('href'), versions.channels.nightly.downloads.windows);
});

test('no release at all is not a lookup failure', async () => {
  const p = page();
  await installLauncherChannel(p.document, json(empty) as typeof fetch);
  assert.match(p.version.textContent, /No launcher release/);
  assert(p.radios.every(r => r.disabled));
  assert.equal(p.radios[0].availability.textContent, 'unavailable');
  assert(p.links.every(l => l.getAttribute('href') === null));
});

test('a failed or invalid lookup keeps every channel\'s own links working', async () => {
  const bad = structuredClone(versions); bad.channels.stable.downloads.windows = 'https://example.com/file';
  for (const fetcher of [async () => new Response('offline', { status: 502 }), async () => { throw new DOMException('Timeout', 'TimeoutError'); }, json(bad)]) {
    const p = page();
    for (const r of p.radios) r.disabled = true;
    await installLauncherChannel(p.document, fetcher as typeof fetch);
    assert.match(p.version.textContent, /Version information is unavailable/);
    assert.equal(p.root.hidden, false);
    assert(p.radios.every(r => !r.disabled));
    assert.equal(p.links[0].getAttribute('href'), '/download/launcher/windows');
    p.pick('nightly');
    assert.equal(p.links[0].getAttribute('href'), '/download/launcher/nightly/windows');
  }
});

test('versions left in the page that don\'t validate are fetched instead', async () => {
  const p = page(undefined, { bestChannel: 'stable', channels: {} });
  let fetched = false;
  await installLauncherChannel(p.document, (async () => { fetched = true; return Response.json(versions); }) as typeof fetch);
  assert(fetched);
  assert.match(p.version.textContent, /v1\.0\.5/);
});

test('the front page names the launcher and its channel beside its version, not as the game\'s', async () => {
  const statuses = [{ textContent: '' }, { textContent: '' }];
  const document = { querySelectorAll: (selector: string) => selector === '[data-launcher-status]' ? statuses : [] };
  await installLauncherStatus(document as any, json(versions) as typeof fetch);
  for (const status of statuses) assert.equal(status.textContent, 'Launcher v1.0.5');
  const kept = [{ textContent: 'Launcher' }];
  await installLauncherStatus({ querySelectorAll: () => kept } as any, async () => new Response('', { status: 502 }));
  assert.equal(kept[0].textContent, 'Launcher');
});
