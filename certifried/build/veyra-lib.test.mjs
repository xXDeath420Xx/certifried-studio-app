import { test } from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, writeFileSync, readFileSync, rmSync, mkdirSync, existsSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createHash } from 'node:crypto';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import {
  parseVeyraPin, formatVeyraPin, veyraReleaseUrl, parseDependents, isApiSet, forbiddenRuntime, dllClosure, veyraShipList,
  checkVeyraRun, pickVeyraArtifact, fetchVeyraZip, verifyVeyraAsset, tarExe, compareForkTags, latestForkRelease, veyraBump,
  veyraSourceText, licenceFor, ffmpegFeatures, checkHosted, checkAncestry, VEYRA_ARTIFACT,
} from './veyra-lib.mjs';

const tmp = (prefix) => mkdtempSync(join(tmpdir(), prefix));
const sha = (buf) => createHash('sha256').update(buf).digest('hex');
const pinFile = () => JSON.parse(readFileSync(new URL('../engine/veyra-pin.json', import.meta.url), 'utf8'));
const GOOD = { repo: 'xXDeath420Xx/Veyra-NRVideo', runId: 48923974963, asset: 'Veyra-ba018aa68c-win64-ci-no-gpu-runtimes.zip', sha256: 'a'.repeat(64) };

// ── the pin ─────────────────────────────────────────────────────────────────────────────────

test('veyra-pin.json parses: the fork, a run or a tag, a zip, a digest', () => {
  const p = parseVeyraPin(pinFile());
  assert.equal(p.repo, 'xXDeath420Xx/Veyra-NRVideo');
  assert.ok(Number.isSafeInteger(p.runId) || /^certifried-(v\d+\.\d+\.\d+-\d+|headless-[0-9a-f]{7,40})$/.test(p.tag));
  assert.match(p.asset, /\.zip$/);
  assert.match(p.sha256, /^[0-9a-f]{64}$/);
});

test('pin: runId or tag, exactly one', () => {
  assert.deepEqual(parseVeyraPin(GOOD), GOOD);
  const { runId, ...noRun } = GOOD;
  const tagged = { ...noRun, tag: 'certifried-v2.2.5-1' };
  assert.deepEqual(parseVeyraPin(tagged), tagged);
  assert.throws(() => parseVeyraPin(noRun), /exactly one of runId, tag/);
  assert.throws(() => parseVeyraPin({ ...GOOD, tag: 'certifried-v2.2.5-1' }), /exactly one of runId, tag/);
});

test('pin: bad values are refused', () => {
  const bad = (o, re) => assert.throws(() => parseVeyraPin(o), re);
  bad(null, /not a JSON object/);
  bad([], /not a JSON object/);
  bad({ ...GOOD, extra: 1 }, /unknown key extra/);
  bad({ ...GOOD, repo: 'nope' }, /repo/);
  bad({ ...GOOD, repo: 'a/b c' }, /repo/);
  bad({ ...GOOD, runId: '48923974963' }, /runId/);
  bad({ ...GOOD, runId: 0 }, /runId/);
  bad({ ...GOOD, runId: 1.5 }, /runId/);
  bad({ ...GOOD, runId: 2 ** 60 }, /runId/);
  const { runId, ...noRun } = GOOD;
  for (const tag of ['v2.2.5', 'certifried-v2.2.5', 'certifried-v2.2-1', 'certifried-v2.2.5-1;rm', '../certifried-v2.2.5-1', 'certifried-v2.2.5-1 ',
    'certifried-headless-', 'certifried-headless-a64c3a', 'certifried-headless-A64C3AF', 'certifried-headless-a64c3afg', `certifried-headless-${'a'.repeat(41)}`]) {
    bad({ ...noRun, tag }, /tag/);
  }
  for (const asset of ['x.exe', '../x.zip', 'a/b.zip', 'a\\b.zip', '.zip', '-x.zip', 'x .zip', 'C:x.zip', `${'a'.repeat(200)}.zip`]) {
    bad({ ...GOOD, asset }, /asset/);
  }
  bad({ ...GOOD, sha256: 'A'.repeat(64) }, /sha256/);
  bad({ ...GOOD, sha256: 'a'.repeat(63) }, /sha256/);
  bad({ ...GOOD, sha256: undefined }, /sha256/);
});

test('pin: a certifried-headless-<commit> tag (the fork build the app ships, tagged at its source commit) is a tag pin', () => {
  const { runId, ...noRun } = GOOD;
  for (const tag of ['certifried-headless-a64c3af', `certifried-headless-${'0123456789'.repeat(4)}`]) {
    assert.deepEqual(parseVeyraPin({ ...noRun, tag }), { ...noRun, tag });
  }
});

test('pin: formatVeyraPin writes what parseVeyraPin reads, keys in a fixed order', () => {
  const text = formatVeyraPin({ sha256: GOOD.sha256, asset: GOOD.asset, runId: GOOD.runId, repo: GOOD.repo });
  assert.equal(text, `{"repo":"${GOOD.repo}","runId":${GOOD.runId},"asset":"${GOOD.asset}","sha256":"${GOOD.sha256}"}\n`);
  assert.deepEqual(parseVeyraPin(JSON.parse(text)), GOOD);
  assert.throws(() => formatVeyraPin({ ...GOOD, sha256: 'x' }), /sha256/);
});

test('pin: a tag pin downloads the release asset by its public URL', () => {
  const { runId, ...noRun } = GOOD;
  assert.equal(veyraReleaseUrl({ ...noRun, tag: 'certifried-v2.2.5-1' }),
    `https://github.com/xXDeath420Xx/Veyra-NRVideo/releases/download/certifried-v2.2.5-1/${GOOD.asset}`);
  assert.throws(() => veyraReleaseUrl(GOOD), /tag/);
});

// ── dumpbin and the DLL closure ──────────────────────────────────────────────────────────────

const DUMPBIN = `Microsoft (R) COFF/PE Dumper Version 14.44.35207.1
Copyright (C) Microsoft Corporation.  All rights reserved.


Dump of file C:\\x\\veyra-headless.exe

File Type: EXECUTABLE IMAGE

  Image has the following dependencies:

    WS2_32.dll
    api-ms-win-core-file-l1-1-0.dll
    d3d12.dll
    dovi.dll
    avcodec-63.dll

  Image has the following delay load dependencies:

    late.dll

  Summary

       2E000 .data
`;

test('parseDependents: the import and delay-load lists of dumpbin /dependents', () => {
  assert.deepEqual(parseDependents(DUMPBIN), ['WS2_32.dll', 'api-ms-win-core-file-l1-1-0.dll', 'd3d12.dll', 'dovi.dll', 'avcodec-63.dll', 'late.dll']);
  assert.deepEqual(parseDependents('Dump of file x.dll\n\nFile Type: DLL\n\n  Summary\n'), []);
  assert.throws(() => parseDependents('LINK : fatal error LNK1181: cannot open input file'), /dumpbin/);
  assert.throws(() => parseDependents(`${DUMPBIN.replace('    dovi.dll', '    dovi dll with spaces')}`), /unexpected/);
});

test('isApiSet: api-ms-win-* and ext-ms-* are API sets, not files', () => {
  assert.equal(isApiSet('api-ms-win-core-file-l1-1-0.dll'), true);
  assert.equal(isApiSet('API-MS-WIN-CRT-RUNTIME-L1-1-0.DLL'), true);
  assert.equal(isApiSet('ext-ms-win-ntuser-window-l1-1-0.dll'), true);
  assert.equal(isApiSet('avcodec-63.dll'), false);
});

test('forbiddenRuntime: NVIDIA, NGX, DLSS, FidelityFX, XeSS and Qt are never shipped', () => {
  for (const n of ['nvngx_dlss.dll', 'nvngx_dlssg.dll', '_nvngx.dll', 'nvsdk_ngx_d.dll', 'NvLowLatencyVk.dll', 'nvapi64.dll', 'sl.interposer.dll',
    'amd_fidelityfx_dx12.dll', 'ffx_fsr3_x64.dll', 'FidelityFX-FSR.dll', 'libxess.dll', 'libxess_fg.dll', 'igxess.dll', 'Qt6Core.dll', 'qt5gui.dll',
    'cudart64_12.dll', 'nvcuda.dll', 'nvEncodeAPI64.dll']) {
    assert.ok(forbiddenRuntime(n), n);
  }
  for (const n of ['avcodec-63.dll', 'dovi.dll', 'z.dll', 'vcruntime140.dll', 'dav1d.dll', 'veyra-headless.exe', 'd3d12.dll']) {
    assert.equal(forbiddenRuntime(n), null, n);
  }
});

const deps = {
  'veyra-headless.exe': ['KERNEL32.dll', 'api-ms-win-core-file-l1-1-0.dll', 'dovi.dll', 'AVCODEC-63.dll', 'd3d12.dll', 'nvngx_dlss.dll'],
  'dovi.dll': ['VCRUNTIME140.dll', 'KERNEL32.dll'],
  'avcodec-63.dll': ['avutil-61.dll', 'dav1d.dll', 'VCRUNTIME140.dll'],
  'avutil-61.dll': ['VCRUNTIME140.dll', 'avcodec-63.dll'],
  'dav1d.dll': ['VCRUNTIME140.dll'],
  'vcruntime140.dll': ['KERNEL32.dll'],
};
const folder = ['veyra-headless.exe', 'dovi.dll', 'avcodec-63.dll', 'avutil-61.dll', 'dav1d.dll', 'vcruntime140.dll', 'Qt6Core.dll', 'swscale-10.dll'];
const depsOf = (name) => { if (!deps[name]) throw new Error(`no deps for ${name}`); return deps[name]; };

test('dllClosure: what the exe loads from its folder, by file name, cycles once; the rest is outside', () => {
  const c = dllClosure('veyra-headless.exe', depsOf, folder);
  assert.deepEqual(c.ship, ['avcodec-63.dll', 'avutil-61.dll', 'dav1d.dll', 'dovi.dll', 'vcruntime140.dll']);
  assert.deepEqual(c.outside, ['d3d12.dll', 'kernel32.dll', 'nvngx_dlss.dll']);
});

test('dllClosure: an exe that links Qt fails, even when Qt is not next to it', () => {
  const qt = { ...deps, 'dovi.dll': ['Qt6Core.dll'] };
  assert.throws(() => dllClosure('veyra-headless.exe', (n) => qt[n], folder), /Qt-free.*Qt6Core\.dll/);
  assert.throws(() => dllClosure('veyra-headless.exe', (n) => qt[n], folder.filter((f) => f !== 'Qt6Core.dll')), /Qt-free/);
});

test('dllClosure: a vendor runtime found next to the exe would be shipped, so it fails', () => {
  assert.throws(() => dllClosure('veyra-headless.exe', depsOf, [...folder, 'nvngx_dlss.dll']), /nvngx_dlss\.dll.*NVIDIA/);
  assert.throws(() => dllClosure('missing.exe', depsOf, folder), /missing\.exe/);
});

test('veyraShipList: the exe, its DLLs, the shaders and the licence texts; nothing else', () => {
  const files = ['veyra-headless.exe', 'veyra_qml_ui.exe', 'dovi.dll', 'avcodec-63.dll', 'Qt6Core.dll', 'opengl32sw.dll', 'LICENSE',
    'THIRD_PARTY_NOTICES.md', 'README.md', 'BUILD-INFO.json', 'CI-BUILD.txt', 'vc_redist.x64.exe', 'licenses/FFMPEG-COPYRIGHT.txt',
    'licenses/capture/x.txt', 'shaders/a.dxil', 'shaders/dis/b.dxil', 'shaders/notes.txt', 'qml/Veyra/qmldir', 'virtualcam/veyra-virtualcam64.dll',
    'licenses/LIBDOVI-LICENSE.txt'];
  assert.deepEqual(veyraShipList(files, ['dovi.dll', 'avcodec-63.dll']), [
    'BUILD-INFO.json', 'LICENSE', 'THIRD_PARTY_NOTICES.md', 'avcodec-63.dll', 'dovi.dll', 'licenses/FFMPEG-COPYRIGHT.txt',
    'licenses/LIBDOVI-LICENSE.txt', 'licenses/capture/x.txt', 'shaders/a.dxil', 'shaders/dis/b.dxil', 'veyra-headless.exe',
  ]);
  assert.throws(() => veyraShipList(files.filter((f) => f !== 'veyra-headless.exe'), []), /veyra-headless\.exe/);
  assert.throws(() => veyraShipList(files.filter((f) => f !== 'LICENSE'), []), /LICENSE/);
  assert.throws(() => veyraShipList(files.filter((f) => !f.endsWith('.dxil')), []), /shader/);
  assert.throws(() => veyraShipList(files, ['libxess.dll']), /libxess\.dll.*XeSS/);
});

test('veyraShipList: every shipped DLL needs its licence text in the package; an unknown DLL fails', () => {
  const base = ['veyra-headless.exe', 'LICENSE', 'THIRD_PARTY_NOTICES.md', 'shaders/a.dxil'];
  const all = ['avcodec-63.dll', 'avformat-63.dll', 'avutil-61.dll', 'swresample-7.dll', 'swscale-10.dll', 'dav1d.dll', 'z.dll', 'dovi.dll', 'vcruntime140.dll'];
  const licences = ['licenses/FFMPEG-COPYRIGHT.txt', 'licenses/DAV1D-COPYRIGHT.txt', 'licenses/zlib/LICENSE.txt', 'licenses/LIBDOVI-LICENSE.txt'];
  assert.equal(veyraShipList([...base, ...all, ...licences], all).length, base.length + all.length + licences.length);
  for (const l of licences) {
    assert.throws(() => veyraShipList([...base, ...all, ...licences.filter((x) => x !== l)], all), new RegExp(`has no ${l.replace(/[.\/]/g, '\\$&')}`));
  }
  assert.throws(() => veyraShipList([...base, 'libssl-3.dll'], ['libssl-3.dll']), /libssl-3\.dll, which has no known licence/);
  assert.equal(licenceFor('VCRUNTIME140.dll'), 'THIRD_PARTY_NOTICES.md');
  assert.equal(licenceFor('avfilter-12.dll'), null);
});

// ── the fork's run and artifact (untrusted API answers) ─────────────────────────────────────

const RUN = {
  id: 48923974963, status: 'completed', conclusion: 'success', path: '.github/workflows/windows-build.yml',
  head_sha: 'ba018aa68c1948f2b1ab5937865d575ebf2e9f4a', repository: { full_name: 'xXDeath420Xx/Veyra-NRVideo' },
};

test('checkVeyraRun: a finished green fork Windows build of the pinned run', () => {
  assert.equal(checkVeyraRun(RUN, GOOD), RUN.head_sha);
  const bad = (o, re) => assert.throws(() => checkVeyraRun({ ...RUN, ...o }, GOOD), re);
  bad({ conclusion: 'failure' }, /not a green/);
  bad({ status: 'in_progress' }, /not a green/);
  bad({ path: '.github/workflows/certifried-veyra-watch.yaml' }, /windows-build\.yml/);
  bad({ id: 1 }, /answered for run "1"/);
  bad({ repository: { full_name: 'someone/else' } }, /someone\/else/);
  bad({ head_sha: 'nope' }, /head_sha/);
  assert.throws(() => checkVeyraRun(null, GOOD), /not a JSON object/);
});

test('pickVeyraArtifact: the one unexpired artifact of the fork build, size capped', () => {
  const art = { id: 16595306323, name: VEYRA_ARTIFACT, expired: false, size_in_bytes: 89245626, digest: `sha256:${'b'.repeat(64)}` };
  const list = { total_count: 2, artifacts: [{ ...art, id: 5, name: 'headless-test-logs' }, art] };
  assert.deepEqual(pickVeyraArtifact(list), { id: 16595306323, size: 89245626, sha256: 'b'.repeat(64) });
  assert.deepEqual(pickVeyraArtifact({ artifacts: [{ ...art, digest: null }] }), { id: 16595306323, size: 89245626, sha256: null });
  assert.throws(() => pickVeyraArtifact({ artifacts: [{ ...art, expired: true }] }), /expired/);
  assert.throws(() => pickVeyraArtifact({ artifacts: [] }), /no .*veyra-windows-ci-no-gpu-runtimes/);
  assert.throws(() => pickVeyraArtifact({ artifacts: [art, art] }), /more than one/);
  assert.throws(() => pickVeyraArtifact({ artifacts: [{ ...art, size_in_bytes: 5 * 2 ** 30 }] }), /bytes/);
  assert.throws(() => pickVeyraArtifact({ artifacts: [{ ...art, id: '1; x' }] }), /id/);
  assert.throws(() => pickVeyraArtifact({ artifacts: [{ ...art, digest: 'md5:x' }] }), /digest/);
  assert.throws(() => pickVeyraArtifact({}), /artifacts/);
});

// ── download, digest check (the wrong-sha256 case must fail loudly) ─────────────────────────

const haveTar = process.platform === 'win32' && existsSync(tarExe());

// A zip of `files` ({name: Buffer}) made with Windows tar.exe, as the fork's artifact service and Compress-Archive make zips.
function makeZip(dir, zipName, files) {
  const src = join(dir, `src-${zipName}`);
  mkdirSync(src, { recursive: true });
  for (const [n, data] of Object.entries(files)) writeFileSync(join(src, n), data);
  const out = join(dir, zipName);
  const r = spawnSync(tarExe(), ['-a', '-c', '-f', out, ...Object.keys(files)], { cwd: src });
  assert.equal(r.status, 0, String(r.stderr));
  return out;
}

// A fetch that answers like api.github.com and the blob storage it redirects to; records what it was asked.
function fakeGitHub({ run = RUN, artifactZip, artifactDigest, inner }) {
  const calls = [];
  const fetchImpl = async (url, opts = {}) => {
    calls.push({ url, auth: opts.headers?.Authorization ?? null, redirect: opts.redirect });
    const json = (o) => new Response(JSON.stringify(o), { status: 200, headers: { 'content-type': 'application/json' } });
    if (url === `https://api.github.com/repos/${GOOD.repo}/actions/runs/${GOOD.runId}`) return json(run);
    if (url === `https://api.github.com/repos/${GOOD.repo}/actions/runs/${GOOD.runId}/artifacts`) {
      return json({ artifacts: [{ id: 77, name: VEYRA_ARTIFACT, expired: false, size_in_bytes: readFileSync(artifactZip).length, digest: artifactDigest }] });
    }
    if (url === `https://api.github.com/repos/${GOOD.repo}/actions/artifacts/77/zip`) {
      return new Response(null, { status: 302, headers: { location: 'https://blob.example.test/artifact.zip?sig=1' } });
    }
    if (url === 'https://blob.example.test/artifact.zip?sig=1') return new Response(readFileSync(artifactZip), { status: 200 });
    if (inner && url === veyraReleaseUrl({ ...inner.pin })) return new Response(inner.data, { status: 200 });
    return new Response('not found', { status: 404 });
  };
  return { fetchImpl, calls };
}

test('fetchVeyraZip (run pin): checks the run, follows the artifact redirect without the token, verifies the zip', { skip: !haveTar && 'needs Windows tar.exe' }, async () => {
  const dir = tmp('cf-veyra-');
  try {
    const inner = Buffer.from('the inner zip bytes');
    const sums = `${sha(inner)}  ${GOOD.asset}\n`;
    const artifactZip = makeZip(dir, 'artifact.zip', { [GOOD.asset]: inner, 'SHA256SUMS.txt': `\uFEFF${sums}` });
    const pin = { ...GOOD, sha256: sha(inner) };
    const { fetchImpl, calls } = fakeGitHub({ artifactZip, artifactDigest: `sha256:${sha(readFileSync(artifactZip))}` });
    const token = `ghs_${'x'.repeat(36)}`;
    const logs = [];
    const got = await fetchVeyraZip(pin, { fetchImpl, token, cacheDir: join(dir, 'cache'), workDir: join(dir, 'work'), log: (s) => logs.push(s) });
    assert.equal(got.file, join(dir, 'cache', pin.sha256));
    assert.equal(got.commit, RUN.head_sha);
    assert.deepEqual(readFileSync(got.file), inner);
    // The token goes to api.github.com only, never to the redirect target, and never into a log line.
    for (const c of calls) assert.equal(c.auth === `Bearer ${token}`, c.url.startsWith('https://api.github.com/'), c.url);
    assert.equal(calls.find((c) => c.url.endsWith('/zip')).redirect, 'manual');
    assert.ok(!logs.join('\n').includes(token));
    assert.ok(!existsSync(join(dir, 'work')), 'the work folder is removed');
    // Cached by digest: no network the second time.
    const again = await fetchVeyraZip(pin, { fetchImpl: () => { throw new Error('network used'); }, cacheDir: join(dir, 'cache'), workDir: join(dir, 'work') });
    assert.equal(again.file, got.file);
  } finally { rmSync(dir, { recursive: true, force: true }); }
});

test('fetchVeyraZip: a wrong sha256 in the pin fails loudly with both digests, and nothing is cached', { skip: !haveTar && 'needs Windows tar.exe' }, async () => {
  const dir = tmp('cf-veyra-');
  try {
    const inner = Buffer.from('the inner zip bytes');
    const wrong = sha(Buffer.from('something else'));
    // The build's own SHA256SUMS.txt even agrees with the wrong pin: only the digest of the bytes can catch it.
    const artifactZip = makeZip(dir, 'artifact.zip', { [GOOD.asset]: inner, 'SHA256SUMS.txt': `${wrong}  ${GOOD.asset}\n` });
    const { fetchImpl } = fakeGitHub({ artifactZip, artifactDigest: null });
    await assert.rejects(
      fetchVeyraZip({ ...GOOD, sha256: wrong }, { fetchImpl, token: 't', cacheDir: join(dir, 'cache'), workDir: join(dir, 'work') }),
      (e) => e.message.includes('veyra-pin.json sha256 does not match') && e.message.includes(wrong) && e.message.includes(sha(inner)),
    );
    assert.ok(!existsSync(join(dir, 'cache', wrong)));
    assert.ok(!existsSync(join(dir, 'work')));
  } finally { rmSync(dir, { recursive: true, force: true }); }
});

test('fetchVeyraZip: a tag pin fetches the release asset without a token; a wrong digest fails loudly', async () => {
  const dir = tmp('cf-veyra-');
  try {
    const data = Buffer.from('release zip');
    const { runId, ...noRun } = GOOD;
    const pin = { ...noRun, tag: 'certifried-v2.2.5-1', sha256: sha(data) };
    const { fetchImpl, calls } = fakeGitHub({ artifactZip: null, inner: { pin, data } });
    const got = await fetchVeyraZip(pin, { fetchImpl, cacheDir: join(dir, 'cache'), workDir: join(dir, 'work') });
    assert.deepEqual(readFileSync(got.file), data);
    assert.equal(got.commit, null);
    assert.deepEqual(calls.map((c) => c.auth), [null]);
    const wrong = { ...pin, sha256: 'c'.repeat(64) };
    const f2 = fakeGitHub({ artifactZip: null, inner: { pin: wrong, data } });
    await assert.rejects(fetchVeyraZip(wrong, { fetchImpl: f2.fetchImpl, cacheDir: join(dir, 'c2'), workDir: join(dir, 'w2') }),
      /veyra-pin\.json[\s\S]*c{64}[\s\S]*actual/);
    assert.ok(!existsSync(join(dir, 'c2', 'c'.repeat(64))));
  } finally { rmSync(dir, { recursive: true, force: true }); }
});

test('fetchVeyraZip: a dropped connection is retried (3 attempts in all) and its cause is reported; an HTTP 404 is not retried', async () => {
  const dir = tmp('cf-veyra-');
  try {
    const data = Buffer.from('release zip');
    const { runId, ...noRun } = GOOD;
    const pin = { ...noRun, tag: 'certifried-headless-a64c3af', sha256: sha(data) };
    const dropped = () => new TypeError('fetch failed', { cause: Object.assign(new Error('read ECONNRESET'), { code: 'ECONNRESET' }) });
    const real = fakeGitHub({ artifactZip: null, inner: { pin, data } }).fetchImpl;
    let n = 0;
    const flaky = (url, opts) => (++n <= 2 ? Promise.reject(dropped()) : real(url, opts));
    const logs = [];
    const got = await fetchVeyraZip(pin, { fetchImpl: flaky, cacheDir: join(dir, 'cache'), workDir: join(dir, 'work'), retryDelayMs: 0, log: (l) => logs.push(l) });
    assert.deepEqual(readFileSync(got.file), data);
    assert.equal(n, 3);
    assert.ok(logs.some((l) => /attempt 1 of 3 failed: fetch failed \(ECONNRESET: read ECONNRESET\)/.test(l)), logs.join('\n'));
    let m = 0;
    await assert.rejects(
      fetchVeyraZip(pin, { fetchImpl: () => { m++; return Promise.reject(dropped()); }, cacheDir: join(dir, 'c2'), workDir: join(dir, 'w2'), retryDelayMs: 0 }),
      /fetch failed \(ECONNRESET: read ECONNRESET\) after 3 attempts/);
    assert.equal(m, 3);
    let k = 0;
    const gone = () => { k++; return Promise.resolve(new Response('no', { status: 404 })); };
    await assert.rejects(fetchVeyraZip(pin, { fetchImpl: gone, cacheDir: join(dir, 'c3'), workDir: join(dir, 'w3'), retryDelayMs: 0 }), /HTTP 404/);
    assert.equal(k, 1);
    assert.ok(!existsSync(join(dir, 'w2')) && !existsSync(join(dir, 'w3')));
  } finally { rmSync(dir, { recursive: true, force: true }); }
});

test('fetchVeyraZip: refuses a red run, a missing token, an artifact digest mismatch, a SHA256SUMS mismatch, an oversized download',
  { skip: !haveTar && 'needs Windows tar.exe' }, async () => {
    const dir = tmp('cf-veyra-');
    try {
      const inner = Buffer.from('the inner zip bytes');
      const pin = { ...GOOD, sha256: sha(inner) };
      const opts = (fetchImpl, extra = {}) => ({ fetchImpl, token: 't', cacheDir: join(dir, 'cache'), workDir: join(dir, 'work'), ...extra });
      const az = makeZip(dir, 'a.zip', { [GOOD.asset]: inner, 'SHA256SUMS.txt': `${sha(inner)}  ${GOOD.asset}\n` });
      await assert.rejects(fetchVeyraZip(pin, opts(fakeGitHub({ artifactZip: az, run: { ...RUN, conclusion: 'failure' } }).fetchImpl)), /not a green/);
      await assert.rejects(fetchVeyraZip(pin, opts(fakeGitHub({ artifactZip: az }).fetchImpl, { token: '' })), /token/);
      await assert.rejects(fetchVeyraZip(pin, opts(fakeGitHub({ artifactZip: az, artifactDigest: `sha256:${'d'.repeat(64)}` }).fetchImpl)), /artifact.*sha256/s);
      const bz = makeZip(dir, 'b.zip', { [GOOD.asset]: inner, 'SHA256SUMS.txt': `${'e'.repeat(64)}  ${GOOD.asset}\n` });
      await assert.rejects(fetchVeyraZip(pin, opts(fakeGitHub({ artifactZip: bz }).fetchImpl)), /SHA256SUMS/);
      const cz = makeZip(dir, 'c.zip', { 'other.zip': inner });
      await assert.rejects(fetchVeyraZip(pin, opts(fakeGitHub({ artifactZip: cz }).fetchImpl)), /has no Veyra-ba018aa68c/);
      await assert.rejects(fetchVeyraZip(pin, opts(fakeGitHub({ artifactZip: az }).fetchImpl, { maxBytes: 10 })), /bytes/);
      assert.ok(!existsSync(join(dir, 'work')));
      assert.ok(!existsSync(join(dir, 'cache', pin.sha256)));
    } finally { rmSync(dir, { recursive: true, force: true }); }
  });

test('verifyVeyraAsset: digest equal passes; different fails naming veyra-pin.json', async () => {
  const dir = tmp('cf-veyra-');
  try {
    const f = join(dir, 'x.zip');
    writeFileSync(f, 'abc');
    assert.equal(await verifyVeyraAsset(f, { ...GOOD, sha256: sha(Buffer.from('abc')) }), sha(Buffer.from('abc')));
    await assert.rejects(verifyVeyraAsset(f, GOOD), /veyra-pin\.json sha256 does not match/);
  } finally { rmSync(dir, { recursive: true, force: true }); }
});

// ── the app's watcher: newer fork prereleases ──────────────────────────────────────────────

const rel = (tag, extra = {}) => ({
  tag_name: tag, draft: false, prerelease: true,
  assets: [
    { name: `Veyra-${tag.length}-win64-ci-no-gpu-runtimes.zip`, digest: `sha256:${'1'.repeat(64)}` },
    { name: 'SHA256SUMS', digest: `sha256:${'2'.repeat(64)}` },
    { name: 'FFmpeg-9.0.2-source.tar.gz', digest: `sha256:${'3'.repeat(64)}` },
  ],
  ...extra,
});

test('compareForkTags: by upstream version, then build number', () => {
  assert.ok(compareForkTags('certifried-v2.2.10-1', 'certifried-v2.2.9-7') > 0);
  assert.ok(compareForkTags('certifried-v2.2.5-2', 'certifried-v2.2.5-10') < 0);
  assert.equal(compareForkTags('certifried-v2.2.5-1', 'certifried-v2.2.5-1'), 0);
});

test('latestForkRelease: the newest certifried-v<x.y.z>-<n> release that is not a draft', () => {
  const list = [rel('certifried-v2.2.5-1'), rel('certifried-v2.2.10-1', { draft: true }), rel('v2.3.0'), rel('certifried-v2.2.6-2'), rel('certifried-v2.2.6-10')];
  assert.equal(latestForkRelease(list).tag, 'certifried-v2.2.6-10');
  assert.equal(latestForkRelease([]), null);
  assert.equal(latestForkRelease([rel('v1.0.0')]), null);
  assert.throws(() => latestForkRelease({}), /array/);
});

test('veyra-watch.mjs: repo and decide read the pin; bad usage is exit 1, an unusable release exit 2', () => {
  const script = fileURLToPath(new URL('./veyra-watch.mjs', import.meta.url));
  const run = (...a) => spawnSync(process.execPath, [script, ...a], { encoding: 'utf8' });
  const pin = parseVeyraPin(pinFile());
  assert.equal(run('repo').stdout.trim(), pin.repo);
  const dir = tmp('cf-veyra-watch-');
  try {
    const f = join(dir, 'releases.json');
    writeFileSync(f, JSON.stringify([rel('certifried-v9.9.9-1')]));
    const d = run('decide', f);
    assert.equal(d.status, 0, d.stderr);
    const got = JSON.parse(d.stdout);
    assert.equal(got.bump, true);
    assert.equal(got.tag, 'certifried-v9.9.9-1');
    assert.equal(got.repo, pin.repo);
    writeFileSync(f, JSON.stringify([rel('certifried-v9.9.9-1', { assets: [] })]));
    assert.equal(run('decide', f).status, 2);
    assert.equal(run('base').stdout.trim(), pin.tag ?? `run:${pin.runId}`);
    const c = join(dir, 'compare.json');
    writeFileSync(c, JSON.stringify({ status: 'ahead' }));
    assert.equal(run('ancestry', c, 'certifried-headless-a64c3af', 'b'.repeat(40)).status, 0);
    writeFileSync(c, JSON.stringify({ status: 'diverged' }));
    const bad = run('ancestry', c, 'certifried-headless-a64c3af', 'b'.repeat(40));
    assert.equal(bad.status, 2);
    assert.match(bad.stderr, /does not contain the pinned certifried-headless-a64c3af/);
    assert.equal(run('ancestry', c).status, 1);
    assert.equal(run('decide').status, 1);
    assert.equal(run('write', 'x').status, 1);
    assert.equal(run('nope').status, 1);
  } finally { rmSync(dir, { recursive: true, force: true }); }
});

test('veyraBump: a certifried-headless-<commit> pin moves to any watcher release, like a run pin; other releases are ignored', () => {
  const { runId, ...noRun } = GOOD;
  const pin = { ...noRun, tag: 'certifried-headless-a64c3af' };
  const list = [rel('certifried-headless-a64c3af'), rel('certifried-headless-0000000'), rel('certifried-v2.2.5-1')];
  const b = veyraBump(pin, list);
  assert.equal(b.bump, true);
  assert.equal(b.tag, 'certifried-v2.2.5-1');
  assert.match(b.reason, /certifried-v2\.2\.5-1 replaces certifried-headless-a64c3af/);
  assert.equal(veyraBump(pin, [rel('certifried-headless-a64c3af')]).bump, false);
});

const SRC_INFO = {
  commit: 'a64c3af4e1ab10e5a7bfbaa6b087ebba7732e375',
  vcpkgCommit: '30ef65cad98f08e7197c9a1656fbd871bcb72f2d',
  vcpkgPackages: [
    'dav1d:x64-windows                                 1.5.4               dav1d is a new open-source AV1 decoder',
    'ffmpeg:x64-windows                                9.0.2               A library to decode',
    ...['avcodec', 'avfilter', 'avformat', 'dav1d', 'swresample', 'swscale', 'zlib'].map((f) => `ffmpeg[${f}]:x64-windows                                           Build ${f}`),
    'ffmpeg-bin2c:x64-windows                          9.0.1               Host tool bin2c for FFmpeg build',
    'freetype[zlib]:x64-windows-static                                     Use zlib',
    'zlib:x64-windows                                  1.3.2#2             A compression library',
  ],
  sdks: { sdks: [{ name: 'libdovi 3.4.0 (dovi_tool 2.3.3)', repo: 'quietvoid/dovi_tool', commit: 'd1abe0e27ff2c7ab3339614d06db9f8a058af6b2' }] },
};
const SHIPPED = ['avcodec-63.dll', 'avformat-63.dll', 'avutil-61.dll', 'dav1d.dll', 'dovi.dll', 'swresample-7.dll', 'swscale-10.dll', 'vcruntime140.dll', 'z.dll'];
const HEADLESS_PIN = (() => { const { runId, ...noRun } = GOOD; return { ...noRun, tag: 'certifried-headless-a64c3af' }; })();

test('veyraSourceText: the source tag and commit, the build, one line per shipped DLL, and FFmpeg\'s source on the same release', () => {
  const pin = HEADLESS_PIN;
  const info = SRC_INFO;
  const text = veyraSourceText(pin, info, SHIPPED);
  assert.match(text, /GPL-3\.0/);
  assert.match(text, new RegExp(`https://github\\.com/xXDeath420Xx/Veyra-NRVideo/tree/certifried-headless-a64c3af \\(commit ${info.commit}\\)`));
  assert.match(text, /releases\/tag\/certifried-headless-a64c3af/);
  for (const d of SHIPPED) assert.match(text, new RegExp(`\\r\\n  ${d.replace('.', '\\.')}: `), d);
  assert.equal(text.split('\r\n').filter((l) => /^ {2}\S+\.dll: /.test(l)).length, SHIPPED.length, 'exactly one line per shipped DLL');
  assert.match(text, /avcodec-63\.dll: FFmpeg 9\.0\.2 \(libavcodec\), LGPL-2\.1-or-later/);
  assert.match(text, /dav1d\.dll: dav1d 1\.5\.4/);
  assert.match(text, /z\.dll: zlib 1\.3\.2,/);
  assert.match(text, /dovi\.dll: libdovi 3\.4\.0 \(quietvoid\/dovi_tool at d1abe0e2/);
  assert.match(text, /features core|features avcodec, avfilter, avformat, dav1d, swresample, swscale, zlib/);
  assert.match(text, /https:\/\/github\.com\/xXDeath420Xx\/Veyra-NRVideo\/releases\/download\/certifried-headless-a64c3af\/FFmpeg-9\.0\.2-source\.tar\.gz/);
  assert.match(text, /30ef65cad98f08e7197c9a1656fbd871bcb72f2d/);
  assert.match(text, /No NVIDIA/);
  assert.ok(text.endsWith('\r\n') && !/[^\r]\n/.test(text), 'CRLF lines');
  // What ships decides what is described: no z.dll, an extra vcruntime140_1.dll.
  const other = veyraSourceText(pin, info, [...SHIPPED.filter((d) => d !== 'z.dll'), 'vcruntime140_1.dll']);
  assert.doesNotMatch(other, /z\.dll|zlib 1\.3\.2/);
  assert.match(other, /vcruntime140_1\.dll: Microsoft Visual C\+\+ runtime/);
  assert.throws(() => veyraSourceText(pin, info, [...SHIPPED, 'libssl-3.dll']), /cannot describe libssl-3\.dll/);
  assert.throws(() => veyraSourceText(pin, info), /shipped DLLs/);
  // A headless tag names its commit: the package must have been built from it.
  assert.throws(() => veyraSourceText(pin, { ...info, commit: 'b'.repeat(40) }, SHIPPED), /built from b{40}, not the commit certifried-headless-a64c3af names/);
  // A bare sdks array is accepted too.
  assert.equal(veyraSourceText(pin, { ...info, sdks: info.sdks.sdks }, SHIPPED), text);
  // A run pin has no release to host FFmpeg's source: not shippable.
  assert.throws(() => veyraSourceText(GOOD, info, SHIPPED), /no release to host FFmpeg's source/);
  // A package without one of the shipped libraries' versions is refused rather than described wrongly.
  assert.throws(() => veyraSourceText(pin, { ...info, vcpkgPackages: info.vcpkgPackages.slice(1) }, SHIPPED), /dav1d/);
  assert.throws(() => veyraSourceText(pin, { ...info, sdks: [] }, SHIPPED), /libdovi/);
  assert.throws(() => veyraSourceText(pin, { ...info, sdks: { sdks: 'x' } }, SHIPPED), /libdovi/);
  assert.throws(() => veyraSourceText(pin, { ...info, commit: 'x' }, SHIPPED), /commit/);
});

test('ffmpegFeatures: only the known LGPL features; gpl, nonfree or anything unknown stops the build', () => {
  assert.deepEqual(ffmpegFeatures(SRC_INFO), ['avcodec', 'avfilter', 'avformat', 'dav1d', 'swresample', 'swscale', 'zlib']);
  const withFeature = (f) => ({ ...SRC_INFO, vcpkgPackages: [...SRC_INFO.vcpkgPackages, `ffmpeg[${f}]:x64-windows   Build ${f}`] });
  assert.throws(() => ffmpegFeatures(withFeature('gpl')), /ffmpeg\[gpl\], so it is not the LGPL build/);
  assert.throws(() => ffmpegFeatures(withFeature('nonfree')), /ffmpeg\[nonfree\]/);
  assert.throws(() => ffmpegFeatures(withFeature('x264')), /ffmpeg\[x264\] is not in the known LGPL feature set/);
  assert.throws(() => ffmpegFeatures({ ...SRC_INFO, vcpkgPackages: SRC_INFO.vcpkgPackages.filter((l) => !l.startsWith('ffmpeg[')) }), /no ffmpeg\[\.\.\.\] features/);
  // The SOURCE.txt licence line follows: a gpl build is never described as LGPL.
  assert.throws(() => veyraSourceText(HEADLESS_PIN, withFeature('gpl'), SHIPPED), /gpl/);
});

test('checkHosted: HEAD 200 passes; 404 names the missing file; a dropped connection is tried again', async () => {
  const url = 'https://github.com/o/r/releases/download/t/FFmpeg-9.0.2-source.tar.gz';
  const calls = [];
  await checkHosted((u, o) => { calls.push(o.method); return Promise.resolve(new Response(null, { status: 200 })); }, url, { retryDelayMs: 0 });
  assert.deepEqual(calls, ['HEAD']);
  await assert.rejects(checkHosted(() => Promise.resolve(new Response(null, { status: 404 })), url, { retryDelayMs: 0 }), /FFmpeg-9\.0\.2-source\.tar\.gz is not hosted \(HTTP 404\)/);
  let n = 0;
  const flaky = () => (++n < 3 ? Promise.reject(new TypeError('fetch failed', { cause: { code: 'ECONNRESET' } })) : Promise.resolve(new Response(null, { status: 200 })));
  await checkHosted(flaky, url, { retryDelayMs: 0 });
  assert.equal(n, 3);
  await assert.rejects(checkHosted(() => Promise.reject(new TypeError('fetch failed')), url, { retryDelayMs: 0 }), /after 3 attempts/);
});

test('checkAncestry: the candidate must contain the pinned commit', () => {
  assert.doesNotThrow(() => checkAncestry({ status: 'ahead' }, 'certifried-headless-a64c3af', 'b'.repeat(40)));
  assert.doesNotThrow(() => checkAncestry({ status: 'identical' }, 'a', 'b'));
  assert.throws(() => checkAncestry({ status: 'diverged' }, 'certifried-headless-a64c3af', 'bbb'), /bbb does not contain the pinned certifried-headless-a64c3af \(GitHub compare status "diverged"\)/);
  assert.throws(() => checkAncestry({ status: 'behind' }, 'a', 'b'), /behind/);
  assert.throws(() => checkAncestry(null, 'a', 'b'), /not a JSON object/);
});

test('veyraBump: a run pin moves to any fork release; a tag pin only to a newer one; checks the zip and its digest', () => {
  const list = [rel('certifried-v2.2.5-1'), rel('certifried-v2.2.6-1')];
  const b = veyraBump(GOOD, list);
  assert.deepEqual(b, { bump: true, repo: GOOD.repo, tag: 'certifried-v2.2.6-1', asset: 'Veyra-19-win64-ci-no-gpu-runtimes.zip', sha256: '1'.repeat(64), reason: 'certifried-v2.2.6-1 replaces run 48923974963' });
  const { runId, ...noRun } = GOOD;
  assert.equal(veyraBump({ ...noRun, tag: 'certifried-v2.2.6-1' }, list).bump, false);
  assert.match(veyraBump({ ...noRun, tag: 'certifried-v2.2.6-1' }, list).reason, /up to date/);
  assert.equal(veyraBump({ ...noRun, tag: 'certifried-v2.2.7-1' }, list).bump, false);
  assert.equal(veyraBump({ ...noRun, tag: 'certifried-v2.2.5-1' }, list).bump, true);
  assert.match(veyraBump(GOOD, []).reason, /no certifried/);
  const twoZips = rel('certifried-v2.2.7-1');
  twoZips.assets.push({ name: 'Other.zip', digest: `sha256:${'3'.repeat(64)}` });
  assert.throws(() => veyraBump(GOOD, [twoZips]), /exactly one \.zip/);
  const noSource = rel('certifried-v2.2.7-1');
  noSource.assets = noSource.assets.filter((a) => !a.name.endsWith('.tar.gz'));
  assert.throws(() => veyraBump(GOOD, [noSource]), /exactly one FFmpeg-<version>-source\.tar\.gz asset/);
  assert.throws(() => veyraBump(GOOD, [rel('certifried-v2.2.7-1', { assets: [{ name: 'x.zip', digest: null }] })]), /digest/);
  assert.throws(() => veyraBump(GOOD, [rel('certifried-v2.2.7-1', { assets: [{ name: 'x y.zip', digest: `sha256:${'1'.repeat(64)}` }] })]), /asset/);
});
