import { cpSync, existsSync, mkdirSync, readdirSync, readFileSync, statSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { randomBytes } from 'node:crypto';

export function makePassword() {
  return randomBytes(24).toString('base64url');
}

// Rebrand rule C*: the app's config folder under the portable config root.
const APP_DIR = 'certifried-studio-app';

function* walk(dir) {
  for (const name of readdirSync(dir)) {
    const p = join(dir, name);
    if (statSync(p).isDirectory()) yield* walk(p); else yield p;
  }
}

// Copies <fixtureDir>/config/certifried-studio-app into <packageDir>/config/certifried-studio-app, substitutes
// __PW__ (a password, when a fixture file has one) and __REC__ (recording folder), writes portable_mode.txt at the
// package root and a fresh updater.json so the bridge's updater makes no GitHub call during the run.
// The real fixture's obs-websocket config.json has no password: the bridge makes one (Task 2.11).
// The password is never returned or logged.
// The marker of a test copy (certifried/shared/smoke-gate.hpp kSmokeMarkerName).
export const SMOKE_MARKER = 'certifried-smoke-test.txt';

export function prepareFixture({ packageDir, fixtureDir, password, now = Math.floor(Date.now() / 1000) }) {
  if (!existsSync(join(packageDir, 'bin'))) throw new Error(`${packageDir} is not a package (no bin/)`);
  const configRoot = join(packageDir, 'config', APP_DIR);
  if (existsSync(configRoot)) throw new Error(`${configRoot} already exists; use a scratch copy of the package`);

  mkdirSync(join(packageDir, 'config'), { recursive: true });
  cpSync(join(fixtureDir, 'config', APP_DIR), configRoot, { recursive: true });

  const recDir = join(configRoot, 'recordings');
  mkdirSync(recDir, { recursive: true });
  const rec = recDir.replaceAll('\\', '/');
  for (const f of walk(configRoot)) {
    if (!/\.(json|ini)$/i.test(f)) continue;
    const t = readFileSync(f, 'utf8');
    if (!t.includes('__PW__') && !t.includes('__REC__')) continue;
    if (t.includes('__PW__') && !password) throw new Error('a fixture file has __PW__: a password is required');
    // function replacers: a password or path containing $& or $1 must be inserted literally
    writeFileSync(f, t.replaceAll('__PW__', () => password).replaceAll('__REC__', () => rec));
  }

  const bridgeCfg = join(configRoot, 'plugin_config', 'certifried-bridge');
  mkdirSync(bridgeCfg, { recursive: true });
  writeFileSync(join(bridgeCfg, 'updater.json'), JSON.stringify({ channel: 'stable', lastCheck: now }));

  writeFileSync(join(packageDir, 'portable_mode.txt'), '');
  // Final review m9: the smoke vendors answer only in a test copy: CF_SMOKE=1 and this file next to the exe
  // (certifried/shared/smoke-gate.hpp). Only ever written into the scratch copy this function was given.
  writeFileSync(join(packageDir, 'bin', '64bit', SMOKE_MARKER), 'CertiFried Studio test copy (smoke and exit stress tests)\r\n');
  return { configRoot, recordingsDir: recDir };
}
