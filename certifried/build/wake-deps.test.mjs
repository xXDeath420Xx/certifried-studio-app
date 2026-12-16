import { test } from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, mkdirSync, writeFileSync, readFileSync, rmSync, existsSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { spawnSync } from 'node:child_process';
import { gzipSync } from 'node:zlib';
import { parseSherpaPin, tarCommand, listArchive, extractArchive, checkFiles, prepareDeps } from './wake-deps.mjs';

const repo = new URL('../../', import.meta.url);
const readJson = (p) => JSON.parse(readFileSync(new URL(p, repo), 'utf8'));
const sha = (b) => createHash('sha256').update(b).digest('hex');
// One-file POSIX tar with the member name exactly as given.
function ustar(name, data) {
  const h = Buffer.alloc(512);
  h.write(name, 0, 'latin1'); h.write('0000644\0', 100); h.write('0000000\0', 108); h.write('0000000\0', 116);
  h.write(data.length.toString(8).padStart(11, '0') + '\0', 124); h.write('00000000000\0', 136);
  h.write('        ', 148); h.write('0', 156); h.write('ustar\0', 257); h.write('00', 263);
  let sum = 0; for (const b of h) sum += b;
  h.write(sum.toString(8).padStart(6, '0') + '\0 ', 148);
  const body = Buffer.alloc(512); body.write(data);
  return Buffer.concat([h, body, Buffer.alloc(1024)]);
}
const tmp = () => mkdtempSync(join(tmpdir(), 'wake-deps-test-'));

// A tiny stand-in for the two archives: <dir>/<files>, as a .tar.gz (tar reads any compression on extract).
function makeArchive(work, name, dir, files) {
  const root = join(work, `src-${name}`);
  for (const [rel, data] of Object.entries(files)) {
    mkdirSync(join(root, dir, rel, '..'), { recursive: true });
    writeFileSync(join(root, dir, rel), data);
  }
  const out = join(work, `${name}.tar.gz`);
  const r = spawnSync(tarCommand(), ['-czf', `../${name}.tar.gz`, dir], { cwd: root });
  assert.equal(r.status, 0, String(r.stderr));
  return out;
}

function fixture() {
  const work = tmp();
  const libFiles = { 'include/x/c-api.h': 'header', 'lib/a.lib': 'lib', 'lib/a.dll': 'dll', 'lib/other.dll': 'unneeded' };
  const modelFiles = { 'tokens.txt': 'tok', 'enc.int8.onnx': 'enc', 'extra.wav': 'wav' };
  const pin = {
    sherpaOnnx: { version: 'v9.9.9', url: 'https://example.invalid/lib.tar.bz2', dir: 'libdir', sha256: '', files: {} },
    model: { url: 'https://example.invalid/model.tar.bz2', dir: 'modeldir', sha256: '', files: {} },
    bpeVocab: { path: 'unused', sha256: sha('vocab'), origin: 'test' },
  };
  const lib = makeArchive(work, 'lib', 'libdir', libFiles);
  const model = makeArchive(work, 'model', 'modeldir', modelFiles);
  pin.sherpaOnnx.sha256 = sha(readFileSync(lib));
  pin.model.sha256 = sha(readFileSync(model));
  for (const k of ['include/x/c-api.h', 'lib/a.lib', 'lib/a.dll']) pin.sherpaOnnx.files[k] = sha(libFiles[k]);
  for (const k of ['tokens.txt', 'enc.int8.onnx']) pin.model.files[k] = sha(modelFiles[k]);
  return { work, pin, lib, model };
}

// ── the committed pin ────────────────────────────────────────────────────────────────────────

test('the committed pin parses, and its URLs are the two github.com assets in allowed-urls.json', () => {
  const pin = parseSherpaPin(readJson('certifried/wake/sherpa-pin.json'));
  assert.equal(pin.sherpaOnnx.version, 'v2.0.3');
  assert.match(pin.sherpaOnnx.url, /^https:\/\/github\.com\/k2-fsa\/sherpa-onnx\/releases\/download\/v2\.0\.3\/.*-win-x64-shared-MD-Release-no-tts\.tar\.bz2$/);
  const allowed = readJson('certifried/build/allowed-urls.json').map((a) => a.url);
  assert.ok(allowed.includes(pin.sherpaOnnx.url));
  assert.ok(allowed.includes(pin.model.url));
});

test('the committed bpe.vocab matches the digest in the pin', () => {
  const pin = parseSherpaPin(readJson('certifried/wake/sherpa-pin.json'));
  assert.equal(sha(readFileSync(new URL(pin.bpeVocab.path, repo))), pin.bpeVocab.sha256);
});

test('R12: the committed licence texts (sherpa-onnx Apache-2.0, onnxruntime MIT and its notices) match the pin', () => {
  const pin = parseSherpaPin(readJson('certifried/wake/sherpa-pin.json'));
  assert.equal(pin.licenses.dir, 'certifried/wake/licenses');
  assert.deepEqual(Object.keys(pin.licenses.files).sort(), ['onnxruntime-LICENSE.txt', 'onnxruntime-ThirdPartyNotices.txt', 'sherpa-onnx-LICENSE.txt']);
  for (const [name, f] of Object.entries(pin.licenses.files)) {
    assert.equal(sha(readFileSync(new URL(`${pin.licenses.dir}/${name}`, repo))), f.sha256, name);
  }
  // Each from its project at the tag the pinned binaries come from.
  assert.match(pin.licenses.files['sherpa-onnx-LICENSE.txt'].url, /\/k2-fsa\/sherpa-onnx\/v2\.0\.3\/LICENSE$/);
  assert.match(pin.licenses.files['onnxruntime-LICENSE.txt'].url, /\/microsoft\/onnxruntime\/v1\.28\.2\/LICENSE$/);
  assert.match(readFileSync(new URL(`${pin.licenses.dir}/sherpa-onnx-LICENSE.txt`, repo), 'utf8'), /Apache License\s+Version 2\.0/);
  assert.match(readFileSync(new URL(`${pin.licenses.dir}/onnxruntime-LICENSE.txt`, repo), 'utf8'), /^MIT License/);
});

test('pin: bad values are refused', () => {
  const good = readJson('certifried/wake/sherpa-pin.json');
  const bad = (f) => { const p = structuredClone(good); f(p); return p; };
  assert.throws(() => parseSherpaPin(bad((p) => { p.sherpaOnnx.url = 'http://github.com/k2-fsa/a.tar.bz2'; })), /url/);
  assert.throws(() => parseSherpaPin(bad((p) => { p.model.url = 'https://evil.example/m.tar.bz2'; })), /url/);
  assert.throws(() => parseSherpaPin(bad((p) => { p.model.sha256 = 'ABC'; })), /sha256/);
  assert.throws(() => parseSherpaPin(bad((p) => { p.model.dir = '../x'; })), /dir/);
  assert.throws(() => parseSherpaPin(bad((p) => { p.model.files['../evil'] = 'a'.repeat(64); })), /file/);
  assert.throws(() => parseSherpaPin(bad((p) => { p.model.files['tokens.txt'] = 'nope'; })), /sha256/);
  assert.throws(() => parseSherpaPin(bad((p) => { p.extra = 1; })), /unknown key/);
  assert.throws(() => parseSherpaPin(bad((p) => { p.bpeVocab.path = '/abs'; })), /path/);
  assert.throws(() => parseSherpaPin(bad((p) => { delete p.model; })), /model/);
  assert.throws(() => parseSherpaPin(bad((p) => { delete p.licenses; })), /licenses/);
  assert.throws(() => parseSherpaPin(bad((p) => { p.licenses.dir = '../x'; })), /licenses/);
  assert.throws(() => parseSherpaPin(bad((p) => { p.licenses.files = {}; })), /licenses/);
  assert.throws(() => parseSherpaPin(bad((p) => { p.licenses.files['a/b.txt'] = { sha256: 'a'.repeat(64), url: 'https://x.example/a' }; })), /licenses/);
  assert.throws(() => parseSherpaPin(bad((p) => { p.licenses.files['sherpa-onnx-LICENSE.txt'].sha256 = 'x'; })), /sha256/);
  assert.throws(() => parseSherpaPin(bad((p) => { p.licenses.files['sherpa-onnx-LICENSE.txt'].url = 'http://x'; })), /url/);
});

// ── extraction and verification (local fixtures, no network) ─────────────────────────────────

test('listArchive and extractArchive: a good archive unpacks; a path escaping the folder is refused', () => {
  const { work, lib } = fixture();
  assert.ok(listArchive(lib).some((n) => n.endsWith('lib/a.lib')));
  const dest = join(work, 'dest'); mkdirSync(dest);
  extractArchive(lib, dest);
  assert.equal(readFileSync(join(dest, 'libdir', 'lib', 'a.lib'), 'utf8'), 'lib');
  // an archive with ".." in a member name (hand-made ustar, so it does not depend on the tar program's flags)
  for (const name of ['../escaped.txt', '/abs.txt', 'C:/drive.txt', 'a/../../b.txt']) {
    const evil = join(work, 'evil.tar.gz');
    writeFileSync(evil, gzipSync(ustar(name, 'x')));
    assert.throws(() => listArchive(evil), /unsafe/, name);
    assert.throws(() => extractArchive(evil, join(work, 'dest2')), /unsafe/, name);
    assert.equal(existsSync(join(work, 'escaped.txt')), false);
  }
  rmSync(work, { recursive: true, force: true });
});

test('checkFiles: right digests pass; a changed or missing file is named', async () => {
  const { work, pin, lib } = fixture();
  const dest = join(work, 'd'); mkdirSync(dest);
  extractArchive(lib, dest);
  await checkFiles(join(dest, 'libdir'), pin.sherpaOnnx.files);
  writeFileSync(join(dest, 'libdir', 'lib', 'a.dll'), 'tampered');
  await assert.rejects(checkFiles(join(dest, 'libdir'), pin.sherpaOnnx.files), /sha256 mismatch for lib\/a\.dll/);
  rmSync(join(dest, 'libdir', 'lib', 'a.lib'));
  await assert.rejects(checkFiles(join(dest, 'libdir'), pin.sherpaOnnx.files), /a\.lib|missing/);
  rmSync(work, { recursive: true, force: true });
});

test('prepareDeps: verified archives become out/sherpa-onnx and out/model, with a manifest', async () => {
  const { work, pin, lib, model } = fixture();
  const out = join(work, 'out');
  const res = await prepareDeps({ pin, out, getArchive: async (e) => (e.url === pin.sherpaOnnx.url ? lib : model), log: () => {} });
  assert.equal(readFileSync(join(out, 'sherpa-onnx', 'lib', 'a.lib'), 'utf8'), 'lib');
  assert.equal(readFileSync(join(out, 'model', 'tokens.txt'), 'utf8'), 'tok');
  const m = JSON.parse(readFileSync(join(out, 'wake-deps.json'), 'utf8'));
  assert.equal(m.sherpaOnnx, 'v9.9.9');
  assert.equal(res.out, out);
  rmSync(work, { recursive: true, force: true });
});

test('prepareDeps: an archive with the wrong digest is refused before anything is unpacked', async () => {
  const { work, pin, lib, model } = fixture();
  pin.model.sha256 = 'f'.repeat(64);
  const out = join(work, 'out');
  await assert.rejects(prepareDeps({ pin, out, getArchive: async (e) => (e.url === pin.sherpaOnnx.url ? lib : model), log: () => {} }), /sha256 mismatch/);
  assert.equal(existsSync(join(out, 'sherpa-onnx')), false);
  assert.equal(existsSync(join(out, 'model')), false);
  rmSync(work, { recursive: true, force: true });
});

test('prepareDeps: an unpacked file with the wrong digest, or a missing pinned file, is refused', async () => {
  const { work, pin, lib, model } = fixture();
  const get = async (e) => (e.url === pin.sherpaOnnx.url ? lib : model);
  const out = join(work, 'out');
  const p1 = structuredClone(pin); p1.model.files['tokens.txt'] = sha('other');
  await assert.rejects(prepareDeps({ pin: p1, out, getArchive: get, log: () => {} }), /sha256 mismatch for tokens\.txt/);
  const p2 = structuredClone(pin); p2.model.files['absent.onnx'] = sha('x');
  await assert.rejects(prepareDeps({ pin: p2, out: join(work, 'out2'), getArchive: get, log: () => {} }), /absent\.onnx/);
  assert.equal(existsSync(join(work, 'out2', 'model')), false, 'a failed run leaves no half-made output');
  rmSync(work, { recursive: true, force: true });
});

test('prepareDeps: a second run replaces a previous output; it refuses a non-empty folder it did not make', async () => {
  const { work, pin, lib, model } = fixture();
  const get = async (e) => (e.url === pin.sherpaOnnx.url ? lib : model);
  const out = join(work, 'out');
  await prepareDeps({ pin, out, getArchive: get, log: () => {} });
  await prepareDeps({ pin, out, getArchive: get, log: () => {} });
  const foreign = join(work, 'foreign'); mkdirSync(foreign); writeFileSync(join(foreign, 'keep.txt'), 'mine');
  await assert.rejects(prepareDeps({ pin, out: foreign, getArchive: get, log: () => {} }), /refus/);
  assert.equal(readFileSync(join(foreign, 'keep.txt'), 'utf8'), 'mine');
  rmSync(work, { recursive: true, force: true });
});

// ── command line ─────────────────────────────────────────────────────────────────────────────

test('CLI: exit 1 on bad usage', () => {
  const script = new URL('./wake-deps.mjs', import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, '$1');
  for (const args of [[], ['--out'], ['--bogus', 'x'], ['--out', 'a', 'extra']]) {
    const r = spawnSync(process.execPath, [script, ...args], { encoding: 'utf8' });
    assert.equal(r.status, 1, args.join(' '));
    assert.match(r.stderr, /usage/);
  }
});
