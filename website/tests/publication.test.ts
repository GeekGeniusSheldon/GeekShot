// scripts/check-site.ts on a built site of its own making: it passes a good one and stops a deploy for game names in
// page text or an install page the Worker couldn't fill in.
import test from 'node:test';
import assert from 'node:assert/strict';
import { copyFile, mkdtemp, mkdir, writeFile, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { spawnSync } from 'node:child_process';

const INSTALL = '<html><body><div data-launcher-channel hidden></div><span data-launcher-version></span>' +
  '<a href="/download/launcher/windows" data-launcher-kind="windows">W</a><a href="/download/launcher/linux" data-launcher-kind="linux">L</a>' +
  '<details class="install-os" data-os="windows" open></details><details class="install-os" data-os="linux" open></details>' +
  '<div data-launcher-hashes></div></body></html>';

test('the site check passes a good build, and stops game names and an install page missing its fill-in places', async () => {
  const root = await mkdtemp(path.join(tmpdir(), 'longshot-publication-'));
  const script = fileURLToPath(new URL('../scripts/check-site.ts', import.meta.url));
  const check = () => spawnSync(process.execPath, [script], { cwd: root, encoding: 'utf8' });
  try {
    await mkdir(path.join(root, 'dist/client/schemas'), { recursive: true });
    await mkdir(path.join(root, 'dist/client/install'));
    await copyFile(new URL('../public/schemas/mod.schema.json', import.meta.url), path.join(root, 'dist/client/schemas/mod.schema.json'));
    await writeFile(path.join(root, 'dist/client/index.html'), '<html><body>Longshot <a href="/install/">Install</a></body></html>');
    await writeFile(path.join(root, 'dist/client/install/index.html'), INSTALL);
    let result = check();
    assert.equal(result.status, 0, result.stderr);
    await writeFile(path.join(root, 'dist/client/index.html'), '<html><body>Longshot plays Zelda</body></html>');
    result = check();
    assert.equal(result.status, 1);
    assert.match(result.stderr, /game branding remains/);
    await writeFile(path.join(root, 'dist/client/index.html'), '<html><body>Longshot</body></html>');
    await writeFile(path.join(root, 'dist/client/install/index.html'), INSTALL.replace(' data-launcher-hashes', ''));
    result = check();
    assert.equal(result.status, 1);
    assert.match(result.stderr, /\/install\/: the SHA-256 list is missing/);
  } finally {
    await rm(root, { recursive: true, force: true });
  }
});
