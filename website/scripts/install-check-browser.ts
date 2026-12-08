import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

// Install the pinned headless browser. The hosted Linux job also needs its shared libraries.
const cli = fileURLToPath(new URL('./cli.js', import.meta.resolve('playwright/package.json')));
const args = ['install', '--only-shell', 'chromium'];
if (process.platform === 'linux' && process.env.CI === 'true') args.push('--with-deps');
const result = spawnSync(process.execPath, [cli, ...args], { stdio: 'inherit' });
if (result.error) throw result.error;
process.exitCode = result.status ?? 1;
