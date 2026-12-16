import { test } from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, writeFileSync, rmSync, existsSync, readdirSync, mkdirSync, readFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { createHash } from 'node:crypto';
import { join } from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { planOverlay, hasGpuPriority, sha256File, globToRegExp, checkOutDir, wakeExpectedFiles, checkWakeFiles } from './package-lib.mjs';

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
      if (!p.startsWith('studio-engine/') && !p.startsWith('bin/64bit/wake/wake-model/') && !p.startsWith('bin/64bit/wake/wake-licenses/')) touch(b, p.replace('**', 'a.txt'));
    }
    const wakePin = wakeFixture(d, b);
    touch(eng, 'node.exe', 'node');
    touch(eng, 'app/src/engine/engine-main.js', 'main');
    touch(eng, 'streamdeck/com.certifried.studio.streamDeckPlugin', 'sd');
    touch(eng, 'loupedeck/CertiFried.lplug4', 'ld');
    const r = spawnSync(process.execPath, [script, '--official-dir', off, '--build', b, '--engine', eng, '--wake-pin', wakePin, '--out', out], { encoding: 'utf8' });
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
      if (!p.startsWith('veyra-headless/') && !p.startsWith('bin/64bit/wake/wake-model/') && !p.startsWith('bin/64bit/wake/wake-licenses/')) touch(b, p.replace('**', 'a.txt'));
    }
    const wakePin = wakeFixture(d, b);
    touch(veyra, 'veyra-headless.exe', 'exe');
    touch(veyra, 'avcodec-63.dll', 'dll');
    touch(veyra, 'shaders/dis/a.dxil', 'shader');
    const r = spawnSync(process.execPath, [script, '--official-dir', off, '--build', b, '--veyra', veyra, '--wake-pin', wakePin, '--out', out], { encoding: 'utf8' });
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

// ---------------------------------------------------------------- the wake listener (wake-to-open Task 6b)

const realPin = JSON.parse(readFileSync(new URL('../wake/sherpa-pin.json', import.meta.url), 'utf8'));
const wakeDir = 'bin/64bit/wake';
const wakeModel = `${wakeDir}/wake-model`;
const wakeLic = `${wakeDir}/wake-licenses`;
const int8 = (part) => `${wakeModel}/${part}-epoch-12-avg-2-chunk-16-left-64.int8.onnx`;

test('wakeExpectedFiles: in bin\\64bit\\wake (R17), the exe, two DLLs, wake-model\\ with exactly the int8 model, tokens.txt and bpe.vocab, and the licences', () => {
  const w = wakeExpectedFiles(realPin);
  assert.deepEqual([...w.keys()].sort(), [
    'bin/64bit/wake/certifried-wake.exe',
    'bin/64bit/wake/onnxruntime.dll',
    'bin/64bit/wake/sherpa-onnx-c-api.dll',
    `${wakeLic}/onnxruntime-LICENSE.txt`, `${wakeLic}/onnxruntime-ThirdPartyNotices.txt`, `${wakeLic}/sherpa-onnx-LICENSE.txt`,
    int8('decoder'), int8('encoder'), int8('joiner'),
    `${wakeModel}/bpe.vocab`,
    `${wakeModel}/tokens.txt`,
  ].sort());
  assert.equal(w.get('bin/64bit/wake/certifried-wake.exe'), null, 'the exe is built here, so it has no pinned digest');
  assert.equal(w.get('bin/64bit/wake/sherpa-onnx-c-api.dll'), realPin.sherpaOnnx.files['lib/sherpa-onnx-c-api.dll']);
  assert.equal(w.get('bin/64bit/wake/onnxruntime.dll'), realPin.sherpaOnnx.files['lib/onnxruntime.dll']);
  // Nothing of the listener in bin\\64bit itself, next to certifried-studio.exe.
  for (const p of w.keys()) assert.ok(p.startsWith(`${wakeDir}/`), p);
  assert.equal(w.get(int8('encoder')), realPin.model.files['encoder-epoch-12-avg-2-chunk-16-left-64.int8.onnx']);
  assert.equal(w.get(`${wakeModel}/tokens.txt`), realPin.model.files['tokens.txt']);
  // R7: the committed bpe.vocab, checked against the pin's own digest for it.
  assert.equal(w.get(`${wakeModel}/bpe.vocab`), realPin.bpeVocab.sha256);
  // R12: the licence texts, against the pin's digests for them.
  assert.equal(w.get(`${wakeLic}/sherpa-onnx-LICENSE.txt`), realPin.licenses.files['sherpa-onnx-LICENSE.txt'].sha256);
});

test('wakeExpectedFiles: refuses a pin without an int8 encoder, decoder or joiner', () => {
  const pin = structuredClone(realPin);
  delete pin.model.files['joiner-epoch-12-avg-2-chunk-16-left-64.int8.onnx'];
  assert.throws(() => wakeExpectedFiles(pin), /joiner/);
});

// The packaged file list and digests a correct package has (from the real pin).
const goodWake = () => {
  const w = wakeExpectedFiles(realPin);
  const digests = {};
  for (const [p, sha] of w) if (sha) digests[p] = sha;
  return { files: ['bin/64bit/certifried-studio.exe', 'bin/64bit/obs.dll', ...w.keys()], digests };
};

test('checkWakeFiles: a correct package has no errors', () => {
  const { files, digests } = goodWake();
  assert.deepEqual(checkWakeFiles(files, digests, realPin), []);
});

test('checkWakeFiles: a missing file, a wrong digest (bpe.vocab) and a missing digest are errors', () => {
  const { files, digests } = goodWake();
  assert.ok(checkWakeFiles(files.filter((f) => !f.endsWith('/tokens.txt')), digests, realPin).some((e) => /missing.*tokens\.txt/.test(e)));
  assert.ok(checkWakeFiles(files.filter((f) => !f.endsWith('certifried-wake.exe')), digests, realPin).some((e) => /missing.*certifried-wake\.exe/.test(e)));
  const bad = { ...digests, [`${wakeModel}/bpe.vocab`]: '0'.repeat(64) };
  const errs = checkWakeFiles(files, bad, realPin);
  assert.equal(errs.length, 1);
  assert.match(errs[0], /bpe\.vocab/);
  assert.match(errs[0], /sha256/);
  const none = { ...digests };
  delete none['bin/64bit/wake/onnxruntime.dll'];
  assert.ok(checkWakeFiles(files, none, realPin).some((e) => /onnxruntime\.dll/.test(e)));
});

test('checkWakeFiles: wake-model\\ and wake-licenses\\ hold nothing else (fp32 model, test_wavs, bpe.model), no providers DLL is shipped', () => {
  const { files, digests } = goodWake();
  for (const extra of [
    `${wakeModel}/encoder-epoch-12-avg-2-chunk-16-left-64.onnx`,
    `${wakeModel}/test_wavs/0.wav`,
    `${wakeModel}/bpe.model`,
    `${wakeLic}/README.md`,
    `${wakeDir}/onnxruntime_providers_shared.dll`,
    `${wakeDir}/sherpa-onnx-cxx-api.dll`,
    `${wakeDir}/notes.txt`,
  ]) {
    const errs = checkWakeFiles([...files, extra], digests, realPin);
    assert.equal(errs.length, 1, extra);
    assert.ok(errs[0].includes(extra), errs[0]);
  }
});

test('checkWakeFiles: the listener\'s .pdb may be packaged in its folder', () => {
  const { files, digests } = goodWake();
  assert.deepEqual(checkWakeFiles([...files, `${wakeDir}/certifried-wake.pdb`], digests, realPin), []);
});

test('checkWakeFiles (R17): none of the listener\'s files is shipped in bin\\64bit next to certifried-studio.exe', () => {
  const { files, digests } = goodWake();
  for (const extra of [
    'bin/64bit/certifried-wake.exe',
    'bin/64bit/certifried-wake.pdb',
    'bin/64bit/sherpa-onnx-c-api.dll',
    'bin/64bit/onnxruntime.dll',
    'bin/64bit/onnxruntime_providers_shared.dll',
    'bin/64bit/wake-model/tokens.txt',
    'bin/64bit/wake-licenses/sherpa-onnx-LICENSE.txt',
  ]) {
    const errs = checkWakeFiles([...files, extra], digests, realPin);
    assert.equal(errs.length, 1, extra);
    assert.ok(errs[0].includes(extra) && errs[0].includes('next to certifried-studio.exe'), errs[0]);
  }
});

test('ours.json adds every wake file from the build (and the listener\'s .pdb), and nothing of the archives\' extras', () => {
  const real = JSON.parse(readFileSync(new URL('./ours.json', import.meta.url), 'utf8'));
  const add = real.add.map(globToRegExp);
  for (const p of [...wakeExpectedFiles(realPin).keys(), `${wakeDir}/certifried-wake.pdb`]) {
    assert.ok(add.some((r) => r.test(p)), `ours.json does not add ${p}`);
  }
  for (const p of ['bin/64bit/onnxruntime_providers_shared.dll', 'bin/64bit/sherpa-onnx-cxx-api.dll', 'bin/64bit/onnxruntime.lib',
    `${wakeDir}/onnxruntime_providers_shared.dll`, `${wakeDir}/sherpa-onnx-cxx-api.dll`, `${wakeDir}/onnxruntime.lib`,
    'bin/64bit/certifried-wake.exe', 'bin/64bit/onnxruntime.dll', 'bin/64bit/sherpa-onnx-c-api.dll']) {
    assert.ok(!add.some((r) => r.test(p)), `ours.json adds ${p}`);
  }
});

// Writes the wake files into the build folder b (made-up contents) and a pin in d that pins exactly those contents, as
// sherpa-pin.json pins the real ones. Returns the pin's path (package.mjs --wake-pin, test-only).
function wakeFixture(d, b) {
  const pin = structuredClone(realPin);
  const sha = (t) => createHash('sha256').update(t).digest('hex');
  for (const p of wakeExpectedFiles(realPin).keys()) {
    const text = `wake fixture ${p}\n`;
    touch(b, p, text);
    const name = p.split('/').pop();
    if (p.startsWith(`${wakeModel}/`)) {
      if (name === 'bpe.vocab') pin.bpeVocab.sha256 = sha(text);
      else pin.model.files[name] = sha(text);
    } else if (p.startsWith(`${wakeLic}/`)) pin.licenses.files[name].sha256 = sha(text);
    else if (name.endsWith('.dll')) pin.sherpaOnnx.files[`lib/${name}`] = sha(text);
  }
  touch(b, `${wakeDir}/certifried-wake.pdb`, 'pdb');
  const f = join(d, 'wake-pin.json');
  writeFileSync(f, JSON.stringify(pin));
  return f;
}

// An official tree and a build that pass the plan and the GPU check; the wake files from wakeFixture.
function wakePackageInputs(d) {
  const off = join(d, 'off'), b = join(d, 'b');
  for (const f of JSON.parse(readFileSync(new URL('./official-required.json', import.meta.url), 'utf8'))) touch(off, f);
  touch(off, 'bin/64bit/obs64.exe');
  touch(off, 'bin/64bit/libobs-d3d11.dll', 'xx D3D11 GPU priority setup success xx');
  for (const p of JSON.parse(readFileSync(new URL('./ours.json', import.meta.url), 'utf8')).add) {
    if (!p.startsWith('bin/64bit/wake/wake-model/') && !p.startsWith('bin/64bit/wake/wake-licenses/')) touch(b, p.replace('**', 'a.txt'));
  }
  return { off, b, pin: wakeFixture(d, b) };
}

test('package.mjs puts the wake listener, its two DLLs and wake-model\\ into bin\\64bit\\wake (ours), digests checked', () => {
  const d = mkdtempSync(join(tmpdir(), 'cf-wake-pkg-'));
  try {
    const { off, b, pin } = wakePackageInputs(d);
    // What the archives hold besides: never packaged (not in ours.json "add").
    touch(b, `${wakeDir}/onnxruntime_providers_shared.dll`, 'not needed at runtime');
    touch(b, `${wakeDir}/sherpa-onnx-cxx-api.dll`, 'not used');
    const out = join(d, 'out');
    const r = spawnSync(process.execPath, [script, '--official-dir', off, '--build', b, '--wake-pin', pin, '--out', out], { encoding: 'utf8' });
    assert.equal(r.status, 0, r.stderr);
    const m = JSON.parse(readFileSync(join(out, 'certifried-manifest.json'), 'utf8'));
    for (const p of wakeExpectedFiles(realPin).keys()) {
      assert.equal(readFileSync(join(out, p), 'utf8'), `wake fixture ${p}\n`, p);
      assert.equal(m.files[p], 'ours', p);
    }
    assert.deepEqual(readdirSync(join(out, wakeModel)).sort(), ['bpe.vocab', 'decoder-epoch-12-avg-2-chunk-16-left-64.int8.onnx',
      'encoder-epoch-12-avg-2-chunk-16-left-64.int8.onnx', 'joiner-epoch-12-avg-2-chunk-16-left-64.int8.onnx', 'tokens.txt']);
    assert.deepEqual(readdirSync(join(out, wakeLic)).sort(), ['onnxruntime-LICENSE.txt', 'onnxruntime-ThirdPartyNotices.txt', 'sherpa-onnx-LICENSE.txt']);
    assert.equal(existsSync(join(out, `${wakeDir}/onnxruntime_providers_shared.dll`)), false);
    assert.equal(existsSync(join(out, `${wakeDir}/sherpa-onnx-cxx-api.dll`)), false);
    // R17: the listener's folder holds exactly its files (+ the .pdb); none of them is next to certifried-studio.exe.
    assert.deepEqual(readdirSync(join(out, wakeDir)).sort(), ['certifried-wake.exe', 'certifried-wake.pdb', 'onnxruntime.dll',
      'sherpa-onnx-c-api.dll', 'wake-licenses', 'wake-model']);
    for (const n of ['certifried-wake.exe', 'onnxruntime.dll', 'sherpa-onnx-c-api.dll', 'wake-model', 'wake-licenses']) {
      assert.equal(existsSync(join(out, 'bin/64bit', n)), false, n);
    }
  } finally { rmSync(d, { recursive: true, force: true }); }
});

test('package.mjs refuses a bpe.vocab whose sha256 is not the pinned one, and an extra file in wake-model\\', () => {
  const d = mkdtempSync(join(tmpdir(), 'cf-wake-bad-'));
  try {
    const { off, b, pin } = wakePackageInputs(d);
    touch(b, `${wakeModel}/bpe.vocab`, 'edited\n');
    const out = join(d, 'out');
    const r = spawnSync(process.execPath, [script, '--official-dir', off, '--build', b, '--wake-pin', pin, '--out', out], { encoding: 'utf8' });
    assert.equal(r.status, 2);
    assert.match(r.stderr, /bpe\.vocab/);
    assert.match(r.stderr, /sha256/);
    assert.equal(existsSync(out), false);
    assert.deepEqual(readdirSync(d).sort(), ['b', 'off', 'wake-pin.json']);

    touch(b, `${wakeModel}/bpe.vocab`, `wake fixture ${wakeModel}/bpe.vocab\n`);
    touch(b, `${wakeModel}/encoder-epoch-12-avg-2-chunk-16-left-64.onnx`, 'fp32');
    const r2 = spawnSync(process.execPath, [script, '--official-dir', off, '--build', b, '--wake-pin', pin, '--out', out], { encoding: 'utf8' });
    assert.equal(r2.status, 2);
    assert.match(r2.stderr, /encoder-epoch-12-avg-2-chunk-16-left-64\.onnx/);
    assert.equal(existsSync(out), false);

    // Without --wake-pin the real pin is used: made-up DLLs and model files are refused.
    rmSync(join(b, `${wakeModel}/encoder-epoch-12-avg-2-chunk-16-left-64.onnx`));
    const r3 = spawnSync(process.execPath, [script, '--official-dir', off, '--build', b, '--out', out], { encoding: 'utf8' });
    assert.equal(r3.status, 2);
    assert.match(r3.stderr, /sha256/);
    assert.equal(existsSync(out), false);
  } finally { rmSync(d, { recursive: true, force: true }); }
});
