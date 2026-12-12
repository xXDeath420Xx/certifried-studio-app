import { test } from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, writeFileSync, readFileSync, rmSync, mkdirSync, existsSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { gzipSync } from 'node:zlib';
import {
  parseStudioPin, parseNodePin, parseWhisperPin, studioMember, extractStudio, verifySha256, shasumFor,
  checkNativeModules, NATIVE_MODULES, unneededPackages, studioExcludes, isExcluded, testArgs, skipArgs, CI_SKIPS,
  lockProblems, forbiddenPaths, requireGraph, testRuns, isInside, flatTarGz, readFlatTarGz, zipNames, pluginSources, packageBin,
} from './engine-lib.mjs';

const readPin = (name) => JSON.parse(readFileSync(new URL(`../engine/${name}`, import.meta.url), 'utf8'));
const tmp = (prefix) => mkdtempSync(join(tmpdir(), prefix));

// ── pins ─────────────────────────────────────────────────────────────────────────────────────

test('the pin files parse', () => {
  const s = parseStudioPin(readPin('studio-pin.json'));
  assert.equal(s.repo, 'xXDeath420Xx/LiveBot');
  assert.match(s.commit, /^[0-9a-f]{40}$/);
  assert.equal(s.path, 'desktop/studio');
  const n = parseNodePin(readPin('node-pin.json'));
  assert.match(n.version, /^22\.\d+\.\d+$/);
  assert.match(n.sha256, /^[0-9a-f]{64}$/);
  const w = parseWhisperPin(readPin('whisper-pin.json'));
  assert.match(w.url, /^https:\/\//);
  assert.match(w.sha256, /^[0-9a-f]{64}$/);
});

test('pins: bad values are refused', () => {
  const good = { repo: 'a/b', commit: 'a'.repeat(40), path: 'desktop/studio' };
  assert.throws(() => parseStudioPin({ ...good, commit: 'abc' }), /commit/);
  assert.throws(() => parseStudioPin({ ...good, path: '../x' }), /path/);
  assert.throws(() => parseStudioPin({ ...good, path: '/abs' }), /path/);
  assert.throws(() => parseStudioPin({ ...good, repo: 'nope' }), /repo/);
  assert.throws(() => parseStudioPin({ ...good, extra: 1 }), /unknown key/);
  assert.throws(() => parseNodePin({ version: '20.1.0', sha256: 'a'.repeat(64) }), /version/);
  assert.throws(() => parseNodePin({ version: '22.1.0', sha256: 'A'.repeat(64) }), /sha256/);
  assert.throws(() => parseWhisperPin({ ...readPin('whisper-pin.json'), url: 'http://x/y.exe' }), /url/);
});

test('whisper pin (R17): an engine-deps asset on a GitHub release of this repo family, never the Studio download site', () => {
  const w = parseWhisperPin(readPin('whisper-pin.json'));
  assert.match(w.url, /^https:\/\/github\.com\/xXDeath420Xx\/certifried-studio-app\/releases\/download\/engine-deps-whisper-[0-9a-f]{12}\/whisper-cpp-studio-\d+\.\d+\.\d+\.tar\.gz$/);
  assert.equal(w.to, 'src/voice/whisper');
  assert.equal(JSON.stringify(readPin('whisper-pin.json')).includes('certifriedmultitool'), false, 'no dependency on the Studio download site');
  const good = readPin('whisper-pin.json');
  for (const url of [
    'https://certifriedmultitool.com/downloads/studio/CertiFried-Studio-Portable-0.2.32.exe',
    'https://github.com.evil.example/a/b/releases/download/engine-deps-x/w.tar.gz',
    'https://github.com/a/b/releases/download/v33.0.3-cf.5/w.tar.gz',
    'https://github.com/a/b/releases/download/engine-deps-x/w.exe',
    'https://github.com/a/b/releases/download/engine-deps-x/../w.tar.gz',
    'https://github.com/a/b/archive/engine-deps-x/w.tar.gz',
  ]) assert.throws(() => parseWhisperPin({ ...good, url }), /url/, url);
  assert.throws(() => parseWhisperPin({ ...good, from: 'resources/app.asar.unpacked/src/voice/whisper' }), /unknown key/);
  assert.throws(() => parseWhisperPin({ ...good, origin: 3 }), /origin/);
});

// ── flat .tar.gz (the whisper mirror, R17) ──────────────────────────────────────────────────

test('flatTarGz / readFlatTarGz: files at the root round-trip byte for byte, in name order, the same bytes every time', () => {
  const files = [
    { name: 'whisper-server.exe', data: Buffer.from([0, 1, 2, 255]) },
    { name: 'LICENSE.whisper.cpp.txt', data: Buffer.from('MIT') },
    { name: 'big.dll', data: Buffer.alloc(70000, 7) },
    { name: 'empty.txt', data: Buffer.alloc(0) },
  ];
  const tgz = flatTarGz(files);
  assert.deepEqual(flatTarGz([...files].reverse()), tgz, 'deterministic: input order and time do not matter');
  const back = readFlatTarGz(tgz);
  assert.deepEqual(back.map((f) => f.name), ['LICENSE.whisper.cpp.txt', 'big.dll', 'empty.txt', 'whisper-server.exe']);
  for (const f of files) assert.deepEqual(back.find((b) => b.name === f.name).data, f.data);
});

test('flatTarGz refuses folders, unsafe names and duplicates', () => {
  for (const name of ['a/b.dll', '..', 'a\\b', 'CON', 'nul.txt', 'x:y', 'trail.', 'trail ', '', 'x'.repeat(101)]) {
    assert.throws(() => flatTarGz([{ name, data: Buffer.from('x') }]), /name/, name);
  }
  assert.throws(() => flatTarGz([{ name: 'a', data: Buffer.from('1') }, { name: 'A', data: Buffer.from('2') }]), /twice/);
});

test('readFlatTarGz refuses anything but plain files at the root, and caps count and size', () => {
  const t = (entries) => gzipSync(makeTar(entries));
  assert.throws(() => readFlatTarGz(t([{ name: 'dir/a.dll', data: 'A' }])), /name/);
  assert.throws(() => readFlatTarGz(t([{ name: '../a.dll', data: 'A' }])), /name/);
  assert.throws(() => readFlatTarGz(t([{ name: 'COM1', data: 'A' }])), /name/);
  assert.throws(() => readFlatTarGz(t([{ name: 'l', type: '2' }])), /only plain files/);
  assert.throws(() => readFlatTarGz(t([{ name: 'd', type: '5' }])), /only plain files/);
  assert.throws(() => readFlatTarGz(t([{ name: 'a', data: '1' }, { name: 'a', data: '2' }])), /twice/);
  assert.throws(() => readFlatTarGz(t([{ name: 'a', data: '1' }, { name: 'b', data: '2' }]), { maxFiles: 1 }), /more than 1 files/);
  assert.throws(() => readFlatTarGz(t([{ name: 'a', data: '123' }]), { maxBytes: 2 }), /more than 2 bytes/);
  assert.throws(() => readFlatTarGz(Buffer.from('not gzip')), /./);
});

// ── zip listing (the Stream Deck / Loupedeck plugin files, R18) ─────────────────────────────

// A minimal zip (stored, no compression) with the given names, built the way zip tools write the central directory.
function makeZip(names) {
  const locals = [];
  const central = [];
  let off = 0;
  for (const n of names) {
    const name = Buffer.from(n);
    const lh = Buffer.alloc(30); lh.writeUInt32LE(0x04034b50, 0); lh.writeUInt16LE(name.length, 26);
    locals.push(lh, name);
    const ch = Buffer.alloc(46); ch.writeUInt32LE(0x02014b50, 0); ch.writeUInt16LE(name.length, 28); ch.writeUInt32LE(off, 42);
    central.push(ch, name);
    off += 30 + name.length;
  }
  const cd = Buffer.concat(central);
  const end = Buffer.alloc(22); end.writeUInt32LE(0x06054b50, 0); end.writeUInt16LE(names.length, 8); end.writeUInt16LE(names.length, 10);
  end.writeUInt32LE(cd.length, 12); end.writeUInt32LE(off, 16);
  return Buffer.concat([...locals, cd, end]);
}

test('zipNames lists a zip\'s entries from its central directory and refuses what is not a zip', () => {
  assert.deepEqual(zipNames(makeZip(['com.certifried.studio.sdPlugin/manifest.json', 'com.certifried.studio.sdPlugin/bin/plugin.js'])),
    ['com.certifried.studio.sdPlugin/manifest.json', 'com.certifried.studio.sdPlugin/bin/plugin.js']);
  assert.deepEqual(zipNames(makeZip([])), []);
  assert.throws(() => zipNames(Buffer.from('not a zip at all, just text')), /not a zip/);
  const cut = makeZip(['a.txt']);
  assert.throws(() => zipNames(cut.subarray(0, cut.length - 30)), /not a zip/);
});

test('pluginSources: the Stream Deck and Loupedeck plugin folders next to the pinned Studio folder', () => {
  const p = pluginSources('desktop/studio');
  assert.deepEqual(p.map((x) => x.path), ['desktop/streamdeck-plugin', 'desktop/loupedeck-plugin']);
  assert.deepEqual(p.map((x) => x.ship), ['streamdeck/com.certifried.studio.streamDeckPlugin', 'loupedeck/CertiFried.lplug4']);
  for (const x of p) assert.ok(x.mustContain.length > 0);
  assert.deepEqual(pluginSources('studio').map((x) => x.path), ['streamdeck-plugin', 'loupedeck-plugin']);
});

// ── tarball path filter ──────────────────────────────────────────────────────────────────────

test('the tarball path filter only takes desktop/studio/**', () => {
  const p = 'desktop/studio';
  assert.equal(studioMember('LiveBot-abc/desktop/studio/package.json', p), 'package.json');
  assert.equal(studioMember('LiveBot-abc/desktop/studio/src/engine/engine-main.js', p), 'src/engine/engine-main.js');
  assert.equal(studioMember('LiveBot-abc/desktop/studio/src/', p), 'src');
  assert.equal(studioMember('LiveBot-abc/desktop/studio/', p), null, 'the folder itself');
  assert.equal(studioMember('LiveBot-abc/desktop/studio', p), null);
  assert.equal(studioMember('LiveBot-abc/desktop/studiox/a.js', p), null, 'a sibling with the same prefix');
  assert.equal(studioMember('LiveBot-abc/desktop/streamdeck-plugin/a.js', p), null);
  assert.equal(studioMember('LiveBot-abc/dashboard/server.js', p), null);
  assert.equal(studioMember('desktop/studio/a.js', p), null, 'the first component is the tarball top folder');
  assert.equal(studioMember('LiveBot-abc/x/desktop/studio/a.js', p), null);
  assert.throws(() => studioMember('LiveBot-abc/desktop/studio/../../evil.js', p), /unsafe/);
  assert.throws(() => studioMember('LiveBot-abc/desktop/studio/a\\..\\..\\evil.js', p), /unsafe/);
});

// A minimal ustar writer for the tests (with pax 'g' / 'x' records like GitHub's tarballs).
function tarHeader(name, size, type) {
  const h = Buffer.alloc(512);
  h.write(name, 0, 100, 'utf8');
  h.write('0000644\0', 100); h.write('0000000\0', 108); h.write('0000000\0', 116);
  h.write(size.toString(8).padStart(11, '0') + '\0', 124);
  h.write('00000000000\0', 136);
  h.write('        ', 148);
  h.write(type, 156);
  h.write('ustar\0', 257); h.write('00', 263);
  let sum = 0;
  for (const b of h) sum += b;
  h.write(sum.toString(8).padStart(6, '0') + '\0 ', 148);
  return h;
}
const pad = (buf) => Buffer.concat([buf, Buffer.alloc((512 - (buf.length % 512)) % 512)]);
const paxRecord = (k, v) => {
  const body = ` ${k}=${v}\n`;
  let len = body.length + 1;
  while (String(len).length + body.length !== len) len = String(len).length + body.length;
  return `${len}${body}`;
};
function makeTar(entries) {
  const parts = [];
  for (const e of entries) {
    if (e.type === 'g' || e.type === 'x') {
      const data = Buffer.from(Object.entries(e.pax).map(([k, v]) => paxRecord(k, v)).join(''));
      parts.push(tarHeader('pax_header', data.length, e.type), pad(data));
    } else {
      const data = Buffer.from(e.data ?? '');
      parts.push(tarHeader(e.name, data.length, e.type ?? '0'), pad(data));
    }
  }
  parts.push(Buffer.alloc(1024));
  return Buffer.concat(parts);
}

test('extractStudio writes only desktop/studio/** and reports the commit', () => {
  const d = tmp('cf-eng-tar-');
  try {
    const sha = 'f'.repeat(40);
    const longName = `LiveBot-x/desktop/studio/${'deep/'.repeat(30)}file.js`;
    const tgz = gzipSync(makeTar([
      { type: 'g', pax: { comment: sha } },
      { name: 'LiveBot-x/', type: '5' },
      { name: 'LiveBot-x/desktop/studio/', type: '5' },
      { name: 'LiveBot-x/desktop/studio/package.json', data: '{"name":"s"}' },
      { name: 'LiveBot-x/desktop/studio/src/', type: '5' },
      { name: 'LiveBot-x/desktop/studio/src/a.js', data: 'A' },
      { type: 'x', pax: { path: longName } },
      { name: 'ignored-short-name', data: 'LONG' },
      { name: 'LiveBot-x/desktop/studiox/b.js', data: 'B' },
      { name: 'LiveBot-x/dashboard/server.js', data: 'S' },
    ]));
    const out = join(d, 'out');
    const r = extractStudio(tgz, 'desktop/studio', out);
    assert.equal(r.commit, sha);
    assert.equal(r.files, 3);
    assert.equal(readFileSync(join(out, 'package.json'), 'utf8'), '{"name":"s"}');
    assert.equal(readFileSync(join(out, 'src/a.js'), 'utf8'), 'A');
    assert.equal(readFileSync(join(out, `${'deep/'.repeat(30)}file.js`), 'utf8'), 'LONG');
    assert.equal(existsSync(join(d, 'studiox')), false);
    assert.equal(existsSync(join(out, 'b.js')), false);
    assert.equal(existsSync(join(out, 'server.js')), false);
  } finally { rmSync(d, { recursive: true, force: true }); }
});

test('extractStudio refuses a link inside desktop/studio and a corrupt header', () => {
  const d = tmp('cf-eng-tar2-');
  try {
    const link = gzipSync(makeTar([{ name: 'r/desktop/studio/l', type: '2' }]));
    assert.throws(() => extractStudio(link, 'desktop/studio', join(d, 'a')), /link/);
    const bad = makeTar([{ name: 'r/desktop/studio/a.js', data: 'A' }]);
    bad[0] ^= 0x01;
    assert.throws(() => extractStudio(gzipSync(bad), 'desktop/studio', join(d, 'b')), /checksum/);
  } finally { rmSync(d, { recursive: true, force: true }); }
});

// ── digests ──────────────────────────────────────────────────────────────────────────────────

test('the node digest check rejects a wrong hash', async () => {
  const d = tmp('cf-eng-sha-');
  try {
    const f = join(d, 'node.exe');
    writeFileSync(f, 'abc');
    const right = 'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad';
    assert.equal(await verifySha256(f, right), right);
    await assert.rejects(verifySha256(f, '0'.repeat(64)), (e) => /0{64}/.test(e.message) && e.message.includes(right));
    await assert.rejects(verifySha256(f, 'not-hex'), /expected sha256/);
  } finally { rmSync(d, { recursive: true, force: true }); }
});

test('shasumFor reads one line of SHASUMS256.txt', () => {
  const text = `${'1'.repeat(64)}  node-v22.1.0-win-x64.zip\n${'2'.repeat(64)}  win-x64/node.exe\n${'3'.repeat(64)}  win-x64/node.lib\n`;
  assert.equal(shasumFor(text, 'win-x64/node.exe'), '2'.repeat(64));
  assert.equal(shasumFor(text, 'node.exe'), null);
});

// ── native modules ───────────────────────────────────────────────────────────────────────────

test('checkNativeModules reports a failure for a missing module', () => {
  const d = tmp('cf-eng-native-');
  try {
    mkdirSync(join(d, 'app', 'node_modules', 'koffi'), { recursive: true });
    writeFileSync(join(d, 'app', 'node_modules', 'koffi', 'index.js'), 'module.exports = 1;');
    const r = checkNativeModules(d, { nodeExe: process.execPath });
    assert.equal(r.ok, false);
    assert.deepEqual(r.failures.map((f) => f.module), NATIVE_MODULES.filter((m) => m !== 'koffi'));
    assert.ok(r.failures.every((f) => /Cannot find module/.test(f.error)), JSON.stringify(r.failures));
    assert.deepEqual(checkNativeModules(d, { nodeExe: process.execPath, modules: ['koffi'] }), { ok: true, failures: [] });
  } finally { rmSync(d, { recursive: true, force: true }); }
});

test('checkNativeModules without a node.exe fails every module', () => {
  const d = tmp('cf-eng-nonode-');
  try {
    const r = checkNativeModules(d);
    assert.equal(r.ok, false);
    assert.equal(r.failures.length, NATIVE_MODULES.length);
  } finally { rmSync(d, { recursive: true, force: true }); }
});

// ── production tree ──────────────────────────────────────────────────────────────────────────

test('unneededPackages drops a dependency and what only it needs', () => {
  const lock = {
    lockfileVersion: 3,
    packages: {
      '': { dependencies: { a: '1', upd: '1' }, devDependencies: { dev: '1' } },
      'node_modules/a': { dependencies: { semver: '^7' }, optionalDependencies: { 'a-win': '1', 'a-mac': '1' } },
      'node_modules/a-win': { optional: true },
      'node_modules/semver': {},
      'node_modules/upd': { dependencies: { b: '1', semver: '~6' } },
      'node_modules/upd/node_modules/semver': {},
      'node_modules/b': { peerDependencies: { c: '1' } },
      'node_modules/c': {},
      'node_modules/dev': { dev: true },
    },
  };
  assert.deepEqual(unneededPackages(lock, ['upd']), ['node_modules/b', 'node_modules/c', 'node_modules/dev', 'node_modules/upd', 'node_modules/upd/node_modules/semver']);
  assert.deepEqual(unneededPackages(lock, []), ['node_modules/dev']);
  assert.throws(() => unneededPackages({ lockfileVersion: 1 }, []), /lockfile/);
});

test("Studio's build.files exclusions apply to the shipped tree", () => {
  const ex = studioExcludes({ build: { files: ['src/**/*', '!src/main/dev-capture.js', '!node_modules/onnxruntime-node/bin/napi-v6/linux/**', '!node_modules/onnxruntime-node/bin/napi-v6/win32/x64/DirectML.dll'] } });
  assert.equal(isExcluded('src/main/dev-capture.js', ex), true);
  assert.equal(isExcluded('src/main/main.js', ex), false);
  assert.equal(isExcluded('node_modules/onnxruntime-node/bin/napi-v6/linux/x64/libonnxruntime.so', ex), true);
  assert.equal(isExcluded('node_modules/onnxruntime-node/bin/napi-v6/win32/x64/DirectML.dll', ex), true);
  assert.equal(isExcluded('node_modules/onnxruntime-node/bin/napi-v6/win32/x64/onnxruntime.dll', ex), false);
  assert.deepEqual(studioExcludes({}), []);
});

test("testArgs turns Studio's npm test script into node arguments", () => {
  assert.deepEqual(testArgs('node --test --test-force-exit --test-concurrency=1 "test/*.test.js"'), ['--test', '--test-force-exit', '--test-concurrency=1', 'test/*.test.js']);
  assert.throws(() => testArgs('jest'), /node/);
  assert.throws(() => testArgs('node --test && rm -rf x'), /shell/);
});

test('skipArgs skips exactly the named tests, each with a reason', () => {
  const args = skipArgs([{ name: 'a (b) c?', reason: 'r' }, { name: 'x.y', reason: 'r' }]);
  assert.deepEqual(args, ['--test-skip-pattern=^a \\(b\\) c\\?$', '--test-skip-pattern=^x\\.y$']);
  const re = new RegExp(args[0].slice('--test-skip-pattern='.length));
  assert.equal(re.test('a (b) c?'), true);
  assert.equal(re.test('a (b) c? and more'), false);
  assert.throws(() => skipArgs([{ name: 'n' }]), /reason/);
  for (const s of CI_SKIPS) assert.ok(s.name && s.reason, JSON.stringify(s));
});

test('studioMember refuses ":" and Windows device names in any segment', () => {
  const p = 'desktop/studio';
  for (const bad of ['a:b.js', 'src/x.js:stream', 'C:', 'CON', 'con.js', 'src/NUL', 'nul.txt', 'Aux.json', 'PRN', 'com1', 'COM9.log', 'lpt1', 'src/LPT9.x.y']) {
    assert.throws(() => studioMember(`top/desktop/studio/${bad}`, p), /unsafe/, bad);
  }
  for (const ok of ['console.js', 'src/con-fig.js', 'com10.js', 'lpt0', 'auxiliary.js', 'nul_test.js']) {
    assert.equal(studioMember(`top/desktop/studio/${ok}`, p), ok);
  }
});

test('lockProblems: every package needs integrity and a registry.npmjs.org resolved', () => {
  const ok = { integrity: 'sha512-abc', resolved: 'https://registry.npmjs.org/a/-/a-1.tgz' };
  assert.deepEqual(lockProblems({ packages: { '': { name: 'x' }, 'node_modules/a': ok, 'node_modules/b': { integrity: 'sha1-x', resolved: undefined } } }), ['node_modules/b: no integrity']);
  const bad = lockProblems({ packages: {
    '': {},
    'node_modules/a': { resolved: 'https://registry.npmjs.org/a/-/a-1.tgz' },
    'node_modules/b': { ...ok, resolved: 'https://evil.example/b.tgz' },
    'node_modules/c': { ...ok, resolved: 'git+ssh://git@github.com/x/c.git' },
    'node_modules/d': { ...ok, resolved: 'https://registry.npmjs.org.evil.example/d.tgz' },
    'node_modules/e': { link: true, resolved: '../e' },
  } });
  assert.deepEqual(bad, [
    'node_modules/a: no integrity',
    'node_modules/b: resolved outside https://registry.npmjs.org/: https://evil.example/b.tgz',
    'node_modules/c: resolved outside https://registry.npmjs.org/: git+ssh://git@github.com/x/c.git',
    'node_modules/d: resolved outside https://registry.npmjs.org/: https://registry.npmjs.org.evil.example/d.tgz',
    'node_modules/e: a link (link: true) to ../e; only registry.npmjs.org packages with an integrity are allowed',
  ]);
  assert.deepEqual(lockProblems({}), ['no "packages" in the lockfile']);
});

test('forbiddenPaths finds electron packages at any node_modules depth and any electron.exe', () => {
  const d = tmp('cf-eng-forbid-');
  try {
    const touch = (rel) => { mkdirSync(join(d, rel, '..'), { recursive: true }); writeFileSync(join(d, rel), 'x'); };
    touch('node_modules/ws/index.js');
    touch('node_modules/a/node_modules/electron-updater/package.json');
    touch('node_modules/a/node_modules/b/node_modules/Electron/index.js');
    touch('node_modules/electron-builder/x.js');
    touch('src/tools/electron.exe');
    touch('src/electron/shim.js');
    touch('node_modules/electron-store/index.js');
    assert.deepEqual(forbiddenPaths(d), [
      'node_modules/a/node_modules/b/node_modules/Electron',
      'node_modules/a/node_modules/electron-updater',
      'node_modules/electron-builder',
      'src/tools/electron.exe',
    ]);
    rmSync(join(d, 'node_modules'), { recursive: true });
    rmSync(join(d, 'src/tools'), { recursive: true });
    assert.deepEqual(forbiddenPaths(d), []);
  } finally { rmSync(d, { recursive: true, force: true }); }
});

test('requireGraph follows relative requires and reports packages that do not resolve', () => {
  const d = tmp('cf-eng-req-');
  try {
    const put = (rel, text) => { mkdirSync(join(d, rel, '..'), { recursive: true }); writeFileSync(join(d, rel), text); };
    put('src/engine/engine-main.js', "require('node:fs'); require('path'); require('electron'); require('../main/main.js');");
    put('src/main/main.js', "const ws = require('ws'); const a = require('./a'); const u = () => require('electron-updater');");
    put('src/main/a.js', "require(\"gone-pkg\"); require('./missing-file');");
    put('src/main/unreached.js', "require('also-gone');");
    put('node_modules/ws/package.json', '{"name":"ws","main":"index.js"}');
    put('node_modules/ws/index.js', '');
    const allow = [
      { from: 'src/engine/engine-main.js', spec: 'electron', reason: 'shim' },
      { from: 'src/main/main.js', spec: 'electron-updater', reason: 'not in app mode' },
    ];
    const r = requireGraph(d, ['src/engine/engine-main.js'], allow);
    assert.equal(r.files, 3);
    assert.deepEqual(r.packages, ['ws']);
    assert.deepEqual(r.missing, [{ from: 'src/main/a.js', spec: 'gone-pkg', error: 'does not resolve' }, { from: 'src/main/a.js', spec: './missing-file', error: 'does not resolve' }]);
    assert.deepEqual(requireGraph(d, ['src/engine/engine-main.js'], [...allow, { from: 'src/main/a.js', spec: './missing-file', reason: 'dev only' }]).missing.map((m) => m.spec), ['gone-pkg']);
    assert.deepEqual(requireGraph(d, ['src/engine/engine-main.js'], []).missing.map((m) => m.spec).sort(), ['./missing-file', 'electron', 'electron-updater', 'gone-pkg']);
  } finally { rmSync(d, { recursive: true, force: true }); }
});

test('testRuns: a skip applies to its own file only; every other file runs together', () => {
  const args = ['--test', '--test-force-exit', '--test-concurrency=1', 'test/*.test.js'];
  const files = ['test/a.test.js', 'test/voice.test.js', 'test/b.test.js', 'test/helper.js', 'test/sub/c.test.js'];
  const runs = testRuns(args, files, [{ file: 'test/voice.test.js', name: 'n (x)', reason: 'r' }]);
  assert.deepEqual(runs, [
    ['--test', '--test-force-exit', '--test-concurrency=1', 'test/a.test.js', 'test/b.test.js'],
    ['--test', '--test-force-exit', '--test-concurrency=1', '--test-skip-pattern=^n \\(x\\)$', 'test/voice.test.js'],
  ]);
  assert.deepEqual(testRuns(args, files, []), [['--test', '--test-force-exit', '--test-concurrency=1', 'test/a.test.js', 'test/b.test.js', 'test/voice.test.js']]);
  assert.throws(() => testRuns(args, files, [{ file: 'test/nope.test.js', name: 'n', reason: 'r' }]), /not in the run/);
  for (const s of CI_SKIPS) assert.ok(s.file && s.name && s.reason, JSON.stringify(s));
});

test('studioMember: trailing space or dot, CONIN$/CONOUT$, superscript COM/LPT are refused', () => {
  const p = 'desktop/studio';
  for (const bad of ['a.js.', 'src/dir./x.js', 'trail ', 'src/sp /x.js', 'CONIN$', 'conout$.txt', 'COM\u00B9', 'com\u00B2.log', 'LPT\u00B3', 'src/lpt\u00B9.x']) {
    assert.throws(() => studioMember(`top/desktop/studio/${bad}`, p), /unsafe/, JSON.stringify(bad));
  }
  for (const ok of ['.gitignore', 'a b.js', 'conin.js', 'com\u2074.js', 'x.y.z']) assert.equal(studioMember(`top/desktop/studio/${ok}`, p), ok, ok);
});

test('requireGraph: a package found only above the app folder counts as missing', () => {
  const d = tmp('cf-eng-anc-');
  try {
    const put = (rel, text) => { mkdirSync(join(d, rel, '..'), { recursive: true }); writeFileSync(join(d, rel), text); };
    put('node_modules/ghost/package.json', '{"name":"ghost","main":"i.js"}');
    put('node_modules/ghost/i.js', '');
    put('app/node_modules/ws/package.json', '{"name":"ws","main":"i.js"}');
    put('app/node_modules/ws/i.js', '');
    put('app/src/main/main.js', "require('ghost'); require('ws'); require('../../../outside.js');");
    put('outside.js', '');
    const r = requireGraph(join(d, 'app'), ['src/main/main.js'], []);
    assert.deepEqual(r.packages, ['ws']);
    assert.deepEqual(r.missing.map((m) => m.spec), ['ghost', '../../../outside.js']);
    assert.ok(r.missing.every((m) => /outside the app/.test(m.error)), JSON.stringify(r.missing));
  } finally { rmSync(d, { recursive: true, force: true }); }
});

test('requireGraph: the allow list is per file; the same spec elsewhere still fails', () => {
  const d = tmp('cf-eng-allow-');
  try {
    const put = (rel, text) => { mkdirSync(join(d, rel, '..'), { recursive: true }); writeFileSync(join(d, rel), text); };
    put('src/main/main.js', "require('./dev-capture'); require('./other.js');");
    put('src/main/other.js', "require('./dev-capture');");
    const r = requireGraph(d, ['src/main/main.js'], [{ from: 'src/main/main.js', spec: './dev-capture', reason: 'dev only' }]);
    assert.deepEqual(r.missing.map((m) => `${m.from} ${m.spec}`), ['src/main/other.js ./dev-capture']);
    assert.throws(() => requireGraph(d, ['src/main/main.js'], [{ from: 'src/main/main.js', spec: './dev-capture' }]), /reason/);
  } finally { rmSync(d, { recursive: true, force: true }); }
});

test('checkNativeModules: ignores NODE_PATH and refuses a module found above the app folder', () => {
  const d = tmp('cf-eng-np-');
  const saved = process.env.NODE_PATH;
  try {
    const put = (rel, text) => { mkdirSync(join(d, rel, '..'), { recursive: true }); writeFileSync(join(d, rel), text); };
    put('extra/viapath/index.js', 'module.exports = 1;');
    put('eng/node_modules/ghost/index.js', 'module.exports = 1;');
    put('eng/app/node_modules/real/index.js', 'module.exports = 1;');
    put('eng/app/node_modules/leaky/index.js', "module.exports = require('ghost');");
    process.env.NODE_PATH = join(d, 'extra');
    const r = checkNativeModules(join(d, 'eng'), { nodeExe: process.execPath, modules: ['viapath', 'ghost', 'real', 'leaky'] });
    assert.deepEqual(r.failures.map((f) => f.module), ['viapath', 'ghost', 'leaky']);
    assert.match(r.failures[2].error, /outside the app.*ghost/);
    assert.match(r.failures[0].error, /Cannot find module/);
    assert.match(r.failures[1].error, /outside the app/);
  } finally {
    if (saved === undefined) delete process.env.NODE_PATH; else process.env.NODE_PATH = saved;
    rmSync(d, { recursive: true, force: true });
  }
});

test('isInside: path prefix, case-insensitive on Windows, not a sibling with the same prefix', () => {
  assert.equal(isInside('C:\\x\\app', 'C:\\x\\app\\node_modules\\ws\\i.js'), true);
  assert.equal(isInside('C:\\x\\app', 'C:\\x\\app2\\i.js'), false);
  assert.equal(isInside('C:\\x\\app', 'C:\\x\\i.js'), false);
  if (process.platform === 'win32') assert.equal(isInside('C:\\X\\App', 'c:\\x\\app\\a.js'), true);
});

test('lockProblems: bundled entries are skipped, links are refused with a clear message', () => {
  const ok = { integrity: 'sha512-abc', resolved: 'https://registry.npmjs.org/a/-/a-1.tgz' };
  assert.deepEqual(lockProblems({ packages: { '': {}, 'node_modules/a': ok, 'node_modules/a/node_modules/b': { version: '1.0.0', inBundle: true } } }), []);
  assert.deepEqual(lockProblems({ packages: { '': {}, 'node_modules/l': { link: true, resolved: 'packages/l' } } }),
    ['node_modules/l: a link (link: true) to packages/l; only registry.npmjs.org packages with an integrity are allowed']);
});

test('testRuns: a glob that matches nothing, or no file left for the main run, never becomes a bare node --test', () => {
  assert.throws(() => testRuns(['--test', 'test/*.test.js'], ['test/helper.js'], []), /matches no test file/);
  assert.throws(() => testRuns(['--test', 'test/*.test.js', 'other/*.test.js'], ['test/a.test.js'], []), /other\/\*\.test\.js/);
  const only = testRuns(['--test', 'test/*.test.js'], ['test/voice.test.js'], [{ file: 'test/voice.test.js', name: 'n', reason: 'r' }]);
  assert.deepEqual(only, [['--test', '--test-skip-pattern=^n$', 'test/voice.test.js']]);
  assert.throws(() => testRuns(['--test'], ['test/a.test.js'], []), /no test file pattern/);
});

test('packageBin: a package\'s bin script inside its own node_modules folder, by name or the only one', () => {
  const d = tmp('cf-eng-bin-');
  try {
    const pkg = (name, bin) => { mkdirSync(join(d, 'node_modules', name), { recursive: true }); writeFileSync(join(d, 'node_modules', name, 'package.json'), JSON.stringify({ name, bin })); };
    pkg('rollup', { rollup: 'dist/bin/rollup' });
    pkg('@elgato/cli', { sd: 'bin/streamdeck.mjs', streamdeck: 'bin/streamdeck.mjs' });
    pkg('single', 'cli.js');
    pkg('evil', { evil: '../../../outside.js' });
    assert.equal(packageBin(d, 'rollup', 'rollup'), join(d, 'node_modules', 'rollup', 'dist', 'bin', 'rollup'));
    assert.equal(packageBin(d, '@elgato/cli', 'streamdeck'), join(d, 'node_modules', '@elgato', 'cli', 'bin', 'streamdeck.mjs'));
    assert.equal(packageBin(d, 'single', 'single'), join(d, 'node_modules', 'single', 'cli.js'));
    assert.throws(() => packageBin(d, 'rollup', 'other'), /no bin "other"/);
    assert.throws(() => packageBin(d, 'evil', 'evil'), /outside/);
    assert.throws(() => packageBin(d, 'missing', 'x'), /not installed/);
    assert.throws(() => packageBin(d, '../x', 'x'), /bad package name/);
  } finally { rmSync(d, { recursive: true, force: true }); }
});
