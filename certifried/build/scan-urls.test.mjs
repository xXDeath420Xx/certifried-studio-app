import { test } from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, writeFileSync, rmSync, mkdirSync, readFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { extractUrls, findViolations } from './scan-urls.mjs';

const CLI = fileURLToPath(new URL('./scan-urls.mjs', import.meta.url));
const utf16 = (s) => Buffer.from(s, 'utf16le');

test('extractUrls reads an ASCII URL up to the NUL', () => {
  const buf = Buffer.from('..https://obsproject.com/logs/upload\0..', 'latin1');
  assert.deepEqual(extractUrls(buf), ['https://obsproject.com/logs/upload']);
});

test('extractUrls reads a UTF-16LE URL', () => {
  const buf = Buffer.concat([Buffer.from([0, 0]), utf16('https://auth.obsproject.com/x'), Buffer.from([0, 0])]);
  assert.deepEqual(extractUrls(buf), ['https://auth.obsproject.com/x']);
});

test('extractUrls finds a UTF-16LE URL at both byte alignments', () => {
  for (const pad of [0, 1, 2, 3]) {
    const buf = Buffer.concat([Buffer.alloc(pad, 0x41), utf16('https://obsproject.com/kb'), Buffer.from([0, 0, 0, 0])]);
    assert.deepEqual(extractUrls(buf), ['https://obsproject.com/kb'], `pad ${pad}`);
  }
});

test('extractUrls stops at quote, angle bracket and whitespace, keeps # and %', () => {
  const buf = Buffer.from(`<a href='https://obsproject.com/contribute'>x</a> "https://obsproject.com/kb/encoder-missing#%1" http://a.b/c d`, 'latin1');
  assert.deepEqual(extractUrls(buf), [
    'https://obsproject.com/contribute',
    'https://obsproject.com/kb/encoder-missing#%1',
    'http://a.b/c',
  ]);
});

test('extractUrls deduplicates across encodings and repeats', () => {
  const buf = Buffer.concat([
    Buffer.from('https://obsproject.com/a\0https://obsproject.com/a\0', 'latin1'),
    utf16('https://obsproject.com/a'), Buffer.from([0, 0]),
  ]);
  assert.deepEqual(extractUrls(buf), ['https://obsproject.com/a']);
});

test('extractUrls ignores binary noise and bare scheme', () => {
  assert.deepEqual(extractUrls(Buffer.from([0xff, 0x00, 0x68, 0x74, 0x74, 0x70, 0x3a, 0x2f, 0x2f, 0])), []);
  assert.deepEqual(extractUrls(Buffer.alloc(0)), []);
});

test('findViolations flags non-allowlisted obsproject.com and ignores allowlisted and other hosts', () => {
  const allowed = [{ url: 'https://obsproject.com/kb', reason: 'help link' }];
  const v = findViolations({
    'a.exe': ['https://obsproject.com/logs/upload', 'https://obsproject.com/kb', 'https://github.com/x'],
  }, allowed);
  assert.deepEqual(v, [{ file: 'a.exe', url: 'https://obsproject.com/logs/upload' }]);
});

test('findViolations: subdomains, case-insensitive host, userinfo and port tricks', () => {
  const v = findViolations({
    'b.dll': [
      'https://auth.obsproject.com/x',
      'https://OBSPROJECT.COM/Y',
      'https://obsproject.com:8443/z',
      'https://user@obsproject.com/w',
      'https://notobsproject.com/ok',
      'https://obsproject.com.evil.net/ok',
      'https://github.com/obsproject.com/ok',
    ],
  }, []);
  assert.deepEqual(v.map((x) => x.url), [
    'https://auth.obsproject.com/x',
    'https://OBSPROJECT.COM/Y',
    'https://obsproject.com:8443/z',
    'https://user@obsproject.com/w',
  ]);
});

test('findViolations matches the allowlist exactly (path case and trailing slash matter)', () => {
  const allowed = [{ url: 'https://obsproject.com/kb', reason: 'r' }];
  const v = findViolations({ 'a.exe': ['https://obsproject.com/kb/', 'https://obsproject.com/KB'] }, allowed);
  assert.equal(v.length, 2);
});

test('findViolations with no URLs gives no violations', () => {
  assert.deepEqual(findViolations({}, []), []);
});

function pkg(files, manifest) {
  const dir = mkdtempSync(join(tmpdir(), 'scan-'));
  for (const [rel, data] of Object.entries(files)) {
    const p = join(dir, rel);
    mkdirSync(join(p, '..'), { recursive: true });
    writeFileSync(p, data);
  }
  if (manifest !== undefined) writeFileSync(join(dir, 'certifried-manifest.json'), manifest);
  return dir;
}
const run = (...args) => spawnSync(process.execPath, [CLI, ...args], { encoding: 'utf8' });

test('CLI: exit 0 when ours binaries are clean, and official ones are not scanned', () => {
  const dir = pkg({
    'bin/64bit/certifried-studio.exe': 'MZ https://github.com/x\0',
    'bin/64bit/official.dll': 'https://obsproject.com/logs/upload\0',
  }, JSON.stringify({ files: { 'bin/64bit/certifried-studio.exe': 'ours', 'bin/64bit/official.dll': 'official' } }));
  try {
    const r = run(dir);
    assert.equal(r.status, 0, r.stderr);
  } finally { rmSync(dir, { recursive: true, force: true }); }
});

test('CLI: exit 1 and file<TAB>url on a violation in ours; non-exe ours files skipped', () => {
  const dir = pkg({
    'bin/64bit/certifried-studio.exe': 'xx https://obsproject.com/logs/upload\0',
    'data/readme.txt': 'https://obsproject.com/bad',
  }, JSON.stringify({ files: { 'bin/64bit/certifried-studio.exe': 'ours', 'data/readme.txt': 'ours' } }));
  try {
    const r = run(dir);
    assert.equal(r.status, 1);
    assert.equal(r.stdout.trim(), 'bin/64bit/certifried-studio.exe\thttps://obsproject.com/logs/upload');
  } finally { rmSync(dir, { recursive: true, force: true }); }
});

test('CLI: --allowed overrides the allowlist file', () => {
  const dir = pkg({ 'a.dll': 'https://obsproject.com/kb\0' }, JSON.stringify({ files: { 'a.dll': 'ours' } }));
  const al = join(dir, 'al.json');
  writeFileSync(al, JSON.stringify([{ url: 'https://obsproject.com/kb', reason: 'x' }]));
  try {
    assert.equal(run(dir).status, 1);
    assert.equal(run(dir, '--allowed', al).status, 0);
  } finally { rmSync(dir, { recursive: true, force: true }); }
});

test('CLI: exit 2 on usage error, missing manifest, bad manifest, listed file missing', () => {
  assert.equal(run().status, 2);
  const noManifest = pkg({ 'a.exe': 'x' });
  const bad = pkg({ 'a.exe': 'x' }, '{nope');
  const badShape = pkg({ 'a.exe': 'x' }, JSON.stringify({ files: ['a.exe'] }));
  const missing = pkg({}, JSON.stringify({ files: { 'a.exe': 'ours' } }));
  try {
    for (const d of [noManifest, bad, badShape, missing]) {
      const r = run(d);
      assert.equal(r.status, 2, d);
      assert.equal(r.stderr.trim().split('\n').length, 1);
    }
  } finally { for (const d of [noManifest, bad, badShape, missing]) rmSync(d, { recursive: true, force: true }); }
});

test('allowed-urls.json entries all have url and reason', () => {
  const list = JSON.parse(readFileSync(new URL('./allowed-urls.json', import.meta.url), 'utf8'));
  assert.ok(Array.isArray(list));
  for (const e of list) {
    assert.match(e.url, /^https?:\/\//);
    assert.ok(typeof e.reason === 'string' && e.reason.length > 10, e.url);
  }
  assert.equal(new Set(list.map((e) => e.url)).size, list.length);
});

test('allowed-urls.json holds no automatic-call endpoints', () => {
  const list = JSON.parse(readFileSync(new URL('./allowed-urls.json', import.meta.url), 'utf8'));
  const automatic = /patreon|logs\/upload|update_studio|whatsnew|osx_update|auth\.obsproject|\/assets\/|\/placeholders\//i;
  for (const e of list) assert.doesNotMatch(e.url, automatic, e.url);
});
