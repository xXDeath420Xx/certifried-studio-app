import { test } from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, writeFileSync, rmSync, existsSync, readdirSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { planOverlay, hasGpuPriority, sha256File, globToRegExp } from './package-lib.mjs';

const ours = {
  add: ['bin/64bit/certifried-studio.exe', 'data/obs-studio/**', 'core/rtmp-services/**', 'core/certifried-bridge/**'],
  remove: ['bin/64bit/obs64.exe'],
};
const required = ['bin/64bit/libobs-d3d11.dll', 'core/win-capture/data/graphics-hook64.dll'];
const official = [
  'bin/64bit/obs64.exe', 'bin/64bit/libobs-d3d11.dll', 'core/win-capture/data/graphics-hook64.dll',
  'core/rtmp-services/data/services.json', 'data/obs-studio/locale.ini',
];
const built = [
  'bin/64bit/certifried-studio.exe', 'data/obs-studio/locale.ini',
  'core/rtmp-services/data/services.json', 'core/certifried-bridge/bridge.dll',
];

test('planOverlay: normal case', () => {
  const p = planOverlay(official, built, ours, required);
  assert.deepEqual(p.errors, []);
  assert.deepEqual(p.removed, ['bin/64bit/obs64.exe']);
  assert.ok(p.fromBuild.includes('bin/64bit/certifried-studio.exe'));
  assert.ok(p.fromBuild.includes('core/rtmp-services/data/services.json'));
  assert.ok(p.fromBuild.includes('core/certifried-bridge/bridge.dll'));
  assert.ok(p.fromBuild.includes('data/obs-studio/locale.ini'));
  assert.ok(p.fromOfficial.includes('bin/64bit/libobs-d3d11.dll'));
  assert.ok(!p.fromOfficial.includes('bin/64bit/obs64.exe'));
  assert.ok(!p.fromOfficial.includes('core/rtmp-services/data/services.json'));
});

test('planOverlay: required file missing from official', () => {
  const p = planOverlay(official.filter((f) => !f.endsWith('graphics-hook64.dll')), built, ours, required);
  assert.equal(p.errors.length, 1);
  assert.match(p.errors[0], /graphics-hook64\.dll/);
});

test('planOverlay: add pattern overlapping a required file', () => {
  const p = planOverlay(official, [...built, 'bin/64bit/libobs-d3d11.dll'], { ...ours, add: [...ours.add, 'bin/64bit/*.dll'] }, required);
  assert.ok(p.errors.some((e) => /overwritten/.test(e) && /libobs-d3d11\.dll/.test(e)));
});

test('planOverlay: add pattern with no build match', () => {
  const p = planOverlay(official, built.filter((f) => !f.startsWith('core/certifried-bridge')), ours, required);
  assert.ok(p.errors.some((e) => /core\/certifried-bridge\/\*\*/.test(e)));
});

test('globToRegExp: * stays in a segment, ** crosses', () => {
  assert.ok(globToRegExp('bin/*.dll').test('bin/a.dll'));
  assert.ok(!globToRegExp('bin/*.dll').test('bin/x/a.dll'));
  assert.ok(globToRegExp('data/**').test('data/a/b.txt'));
});

test('hasGpuPriority', () => {
  assert.equal(hasGpuPriority(Buffer.from('xxD3D11 GPU priority setup successyy')), true);
  assert.equal(hasGpuPriority(Buffer.from('D3D11 GPU priority setup failed')), false);
});

test('sha256File streams and returns lowercase hex', async () => {
  const d = mkdtempSync(join(tmpdir(), 'cf-sha-'));
  try {
    const f = join(d, 'a.bin');
    writeFileSync(f, 'abc');
    assert.equal(await sha256File(f), 'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad');
  } finally { rmSync(d, { recursive: true, force: true }); }
});

test('package.mjs refuses a wrong sha256 and extracts nothing', () => {
  const d = mkdtempSync(join(tmpdir(), 'cf-pkg-'));
  try {
    const zip = join(d, 'fake.zip');
    writeFileSync(zip, 'not really a zip');
    const out = join(d, 'out');
    const script = fileURLToPath(new URL('./package.mjs', import.meta.url));
    const r = spawnSync(process.execPath, [script, '--official-zip', zip, '--expected-sha256', '0'.repeat(64), '--build', d, '--out', out], { encoding: 'utf8' });
    assert.notEqual(r.status, 0);
    assert.match(r.stderr, /0{64}/);
    assert.match(r.stderr, /[0-9a-f]{64}/);
    assert.equal(existsSync(out), false);
    assert.deepEqual(readdirSync(d), ['fake.zip']);
  } finally { rmSync(d, { recursive: true, force: true }); }
});
