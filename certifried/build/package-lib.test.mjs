import { test } from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, writeFileSync, rmSync, existsSync, readdirSync, mkdirSync, readFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { planOverlay, hasGpuPriority, sha256File, globToRegExp, checkOutDir } from './package-lib.mjs';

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

test('planOverlay: remove pattern hitting a required file is an error', () => {
  const p = planOverlay(official, built, { ...ours, remove: ['bin/64bit/*.dll'] }, required);
  assert.ok(p.errors.some((e) => /"remove"/.test(e) && /libobs-d3d11\.dll/.test(e)));
});

test('checkOutDir: empty, root, ancestors, unmarked non-empty', () => {
  assert.match(checkOutDir('', {}, {}), /empty/);
  assert.match(checkOutDir(process.platform === 'win32' ? 'C:\\' : '/', {}, {}), /root/);
  const d = mkdtempSync(join(tmpdir(), 'cf-chk-'));
  try {
    assert.match(checkOutDir(d, { cwd: join(d, 'x') }, {}), /contains cwd/);
    assert.match(checkOutDir(d, { b: d }, {}), /contains b/);
    assert.match(checkOutDir(join(d, 'o'), {}, { exists: true, nonEmpty: true, hasMarker: false }), /marker/);
    assert.equal(checkOutDir(join(d, 'o'), { cwd: d }, { exists: true, nonEmpty: true, hasMarker: true }), null);
    assert.equal(checkOutDir(join(d, 'o'), {}, { exists: false }), null);
  } finally { rmSync(d, { recursive: true, force: true }); }
});

const script = fileURLToPath(new URL('./package.mjs', import.meta.url));
const touch = (root, rel, data = 'x') => { mkdirSync(join(root, rel, '..'), { recursive: true }); writeFileSync(join(root, rel), data); };

test('package.mjs --out . refuses and deletes nothing', () => {
  const d = mkdtempSync(join(tmpdir(), 'cf-dot-'));
  try {
    touch(d, 'keep.txt');
    const r = spawnSync(process.execPath, [script, '--official-dir', join(d, 'off'), '--build', join(d, 'b'), '--out', '.'], { cwd: d, encoding: 'utf8' });
    assert.equal(r.status, 2);
    assert.deepEqual(readdirSync(d), ['keep.txt']);
  } finally { rmSync(d, { recursive: true, force: true }); }
});

test('package.mjs refuses a non-empty --out without marker', () => {
  const d = mkdtempSync(join(tmpdir(), 'cf-nm-'));
  try {
    touch(d, 'target/precious.txt', 'keep me');
    const r = spawnSync(process.execPath, [script, '--official-dir', join(d, 'off'), '--build', join(d, 'b'), '--out', join(d, 'target')], { encoding: 'utf8' });
    assert.equal(r.status, 2);
    assert.match(r.stderr, /marker/);
    assert.equal(readFileSync(join(d, 'target/precious.txt'), 'utf8'), 'keep me');
  } finally { rmSync(d, { recursive: true, force: true }); }
});

test('package.mjs: GPU check failure leaves no out and no temp dir', () => {
  const d = mkdtempSync(join(tmpdir(), 'cf-gpu-'));
  try {
    const off = join(d, 'off'), b = join(d, 'b'), out = join(d, 'out');
    for (const f of JSON.parse(readFileSync(new URL('./official-required.json', import.meta.url), 'utf8'))) touch(off, f);
    touch(off, 'bin/64bit/obs64.exe');
    touch(off, 'bin/64bit/libobs-d3d11.dll', 'no marker here');
    // One file per real ours.json "add" pattern, so the plan passes and the GPU check is what fails.
    for (const p of JSON.parse(readFileSync(new URL('./ours.json', import.meta.url), 'utf8')).add) touch(b, p.replace('**', 'a.txt'));
    const r = spawnSync(process.execPath, [script, '--official-dir', off, '--build', b, '--out', out], { encoding: 'utf8' });
    assert.equal(r.status, 2);
    assert.match(r.stderr, /GPU priority/);
    assert.equal(existsSync(out), false);
    assert.deepEqual(readdirSync(d).sort(), ['b', 'off']);
  } finally { rmSync(d, { recursive: true, force: true }); }
});

test('package.mjs --engine installs the engine folder as studio-engine/** (ours) and refuses a clash with --build', () => {
  const d = mkdtempSync(join(tmpdir(), 'cf-eng-pkg-'));
  try {
    const off = join(d, 'off'), b = join(d, 'b'), eng = join(d, 'eng'), out = join(d, 'out');
    for (const f of JSON.parse(readFileSync(new URL('./official-required.json', import.meta.url), 'utf8'))) touch(off, f);
    touch(off, 'bin/64bit/obs64.exe');
    touch(off, 'bin/64bit/libobs-d3d11.dll', 'xx D3D11 GPU priority setup success xx');
    for (const p of JSON.parse(readFileSync(new URL('./ours.json', import.meta.url), 'utf8')).add) {
      if (!p.startsWith('studio-engine/')) touch(b, p.replace('**', 'a.txt'));
    }
    touch(eng, 'node.exe', 'node');
    touch(eng, 'app/src/engine/engine-main.js', 'main');
    touch(eng, 'streamdeck/com.certifried.studio.streamDeckPlugin', 'sd');
    touch(eng, 'loupedeck/CertiFried.lplug4', 'ld');
    const r = spawnSync(process.execPath, [script, '--official-dir', off, '--build', b, '--engine', eng, '--out', out], { encoding: 'utf8' });
    assert.equal(r.status, 0, r.stderr);
    assert.equal(readFileSync(join(out, 'studio-engine/node.exe'), 'utf8'), 'node');
    assert.equal(readFileSync(join(out, 'studio-engine/app/src/engine/engine-main.js'), 'utf8'), 'main');
    const m = JSON.parse(readFileSync(join(out, 'certifried-manifest.json'), 'utf8'));
    assert.equal(m.files['studio-engine/node.exe'], 'ours');
    assert.equal(m.files['studio-engine/streamdeck/com.certifried.studio.streamDeckPlugin'], 'ours');
    assert.equal(m.files['studio-engine/loupedeck/CertiFried.lplug4'], 'ours');

    // Without --engine the studio-engine patterns match nothing: the plan fails and nothing is written.
    const out2 = join(d, 'out2');
    const r2 = spawnSync(process.execPath, [script, '--official-dir', off, '--build', b, '--out', out2], { encoding: 'utf8' });
    assert.equal(r2.status, 2);
    assert.match(r2.stderr, /studio-engine\/node\.exe/);
    assert.equal(existsSync(out2), false);

    touch(b, 'studio-engine/node.exe', 'other');
    const r3 = spawnSync(process.execPath, [script, '--official-dir', off, '--build', b, '--engine', eng, '--out', join(d, 'out3')], { encoding: 'utf8' });
    assert.equal(r3.status, 2);
    assert.match(r3.stderr, /both --build and --engine/);
  } finally { rmSync(d, { recursive: true, force: true }); }
});

test('package.mjs --veyra installs the Veyra folder as veyra-headless/** (ours) and refuses a clash with --build', () => {
  const d = mkdtempSync(join(tmpdir(), 'cf-veyra-pkg-'));
  try {
    const off = join(d, 'off'), b = join(d, 'b'), veyra = join(d, 'veyra'), out = join(d, 'out');
    for (const f of JSON.parse(readFileSync(new URL('./official-required.json', import.meta.url), 'utf8'))) touch(off, f);
    touch(off, 'bin/64bit/obs64.exe');
    touch(off, 'bin/64bit/libobs-d3d11.dll', 'xx D3D11 GPU priority setup success xx');
    for (const p of JSON.parse(readFileSync(new URL('./ours.json', import.meta.url), 'utf8')).add) {
      if (!p.startsWith('veyra-headless/')) touch(b, p.replace('**', 'a.txt'));
    }
    touch(veyra, 'veyra-headless.exe', 'exe');
    touch(veyra, 'avcodec-63.dll', 'dll');
    touch(veyra, 'shaders/dis/a.dxil', 'shader');
    const r = spawnSync(process.execPath, [script, '--official-dir', off, '--build', b, '--veyra', veyra, '--out', out], { encoding: 'utf8' });
    assert.equal(r.status, 0, r.stderr);
    assert.equal(readFileSync(join(out, 'veyra-headless/veyra-headless.exe'), 'utf8'), 'exe');
    assert.equal(readFileSync(join(out, 'veyra-headless/shaders/dis/a.dxil'), 'utf8'), 'shader');
    const m = JSON.parse(readFileSync(join(out, 'certifried-manifest.json'), 'utf8'));
    assert.equal(m.files['veyra-headless/veyra-headless.exe'], 'ours');
    assert.equal(m.files['veyra-headless/avcodec-63.dll'], 'ours');

    // Without --veyra the veyra-headless pattern matches nothing: the plan fails and nothing is written.
    const r2 = spawnSync(process.execPath, [script, '--official-dir', off, '--build', b, '--out', join(d, 'out2')], { encoding: 'utf8' });
    assert.equal(r2.status, 2);
    assert.match(r2.stderr, /veyra-headless\/\*\*/);
    assert.equal(existsSync(join(d, 'out2')), false);

    touch(b, 'veyra-headless/veyra-headless.exe', 'other');
    const r3 = spawnSync(process.execPath, [script, '--official-dir', off, '--build', b, '--veyra', veyra, '--out', join(d, 'out3')], { encoding: 'utf8' });
    assert.equal(r3.status, 2);
    assert.match(r3.stderr, /both --build and --veyra/);
  } finally { rmSync(d, { recursive: true, force: true }); }
});
