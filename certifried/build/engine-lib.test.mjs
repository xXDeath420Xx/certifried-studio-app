import { test } from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, writeFileSync, readFileSync, rmSync, mkdirSync, existsSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { gzipSync } from 'node:zlib';
import {
  parseStudioPin, parseNodePin, parseWhisperPin, studioMember, extractStudio, verifySha256, shasumFor,
  checkNativeModules, NATIVE_MODULES, unneededPackages, studioExcludes, isExcluded, testArgs, skipArgs, CI_SKIPS,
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
