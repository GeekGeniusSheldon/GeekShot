// The launcher view the Worker and the browser share (src/lib/launcher-view.ts). No network, no DOM.
import assert from 'node:assert/strict';
import test from 'node:test';
import { fileDetail, kindOf, launcherHref, preferredPlatform, statusText, validateLauncherVersions, versionText } from '../src/lib/launcher-view.ts';

const versions = {
  bestChannel: 'stable',
  channels: {
    stable: { tag: 'v1.0.5', url: 'https://git.magicbean.dev/MagicBeanDev/LongshotLauncher/releases/tag/v1.0.5', game: 'v3.2.0',
      downloads: { windows: 'https://git-cdn.magicbean.dev/attachments/stable-windows', linux: 'https://git-cdn.magicbean.dev/attachments/stable-linux' },
      sizes: { windows: 104 * 1048576 } },
    nightly: { tag: 'nightly-42-abcdef12', downloads: { windows: 'https://git-cdn.magicbean.dev/attachments/nightly-windows' } },
  },
};

test('valid versions pass; links, sizes and release pages from anywhere else are refused', () => {
  assert.equal(validateLauncherVersions(structuredClone(versions)).bestChannel, 'stable');
  assert.equal(validateLauncherVersions({ bestChannel: null, channels: { stable: null, nightly: null } }).bestChannel, null);
  const bad = (change: (v: any) => void) => { const v: any = structuredClone(versions); change(v); assert.throws(() => validateLauncherVersions(v)); };
  for (const href of ['javascript:alert(1)', 'https://example.com/file', 'https://secret@git.magicbean.dev/file', 'http://git.magicbean.dev/file']) {
    bad(v => { v.channels.stable.downloads.windows = href; });
  }
  bad(v => { v.channels.stable.downloads['windows-portable'] = versions.channels.stable.downloads.windows; });   // (no such button)
  bad(v => { v.channels.stable.sizes.windows = -1; });
  bad(v => { v.channels.stable.sizes.windows = NaN; });
  bad(v => { v.channels.stable.url = 'https://example.com/release'; });
  bad(v => { v.channels.stable.url = 'https://git.magicbean.dev/MagicBeanDev/Other/releases/1'; });
  bad(v => { v.bestChannel = 'rc'; });
  bad(v => { v.channels.stable = null; });   // (the best channel must have a release)
  bad(v => { v.channels.nightly.tag = ' '; });
  bad(v => { v.channels.stable.game = 3; });
});

test('only desktop Windows and Linux get a suggested OS', () => {
  for (const ua of ['Android Linux', 'CrOS Linux', 'iPhone', 'iPad', 'Macintosh', '']) assert.equal(preferredPlatform(ua), null);
  assert.equal(preferredPlatform('Mozilla Windows NT 10.0'), 'windows');
  assert.equal(preferredPlatform('Mozilla X11 Linux x86_64'), 'linux');
});

test('the version line, a button\'s small print and the front page\'s status', () => {
  assert.equal(versionText(versions.channels.stable), 'Longshot Launcher v1.0.5 · For Longshot v3.2.0');
  assert.equal(versionText(versions.channels.nightly), 'Longshot Launcher nightly-42-abcdef12');
  assert.match(versionText(null), /No launcher release/);
  assert.equal(fileDetail(versions.channels.stable, 'windows'), 'EXE · 104 MB');
  assert.equal(fileDetail(versions.channels.stable, 'linux'), null);
  assert.equal(statusText(versions as any), 'Launcher v1.0.5');
  assert.equal(statusText({ bestChannel: 'nightly', channels: { stable: null, nightly: versions.channels.nightly } } as any), 'Launcher nightly-42-abcdef12 (nightly)');
  assert.match(statusText({ bestChannel: null, channels: { stable: null, nightly: null } }), /No launcher release/);
});

test('a channel moves the launcher links, and only them', () => {
  assert.equal(launcherHref('/download/launcher/windows', 'nightly'), '/download/launcher/nightly/windows');
  assert.equal(launcherHref('/download/launcher/nightly/windows-portable', 'stable'), '/download/launcher/stable/windows-portable');
  assert.equal(launcherHref('/download/launcher/stable/linux', ''), '/download/launcher/linux');
  assert.equal(launcherHref('/download', 'stable'), '/download');
  assert.equal(launcherHref('/download/launcher/nightly', 'stable'), '/download/launcher/nightly');
  assert.equal(kindOf('/download/launcher/linux'), 'linux');
  assert.equal(kindOf('/download/launcher/nightly/windows'), 'windows');
  assert.equal(kindOf('/download/launcher/windows-portable'), null);
  assert.equal(kindOf('/download/other'), null);
});
