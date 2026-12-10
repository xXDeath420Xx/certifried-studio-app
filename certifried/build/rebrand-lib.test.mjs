import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, mkdirSync, writeFileSync, readFileSync, statSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, dirname } from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { applyRules, ruleStatus } from './rebrand-lib.mjs';

const CLI = fileURLToPath(new URL('./rebrand.mjs', import.meta.url));

function fixture(files) {
  const root = mkdtempSync(join(tmpdir(), 'rebrand-'));
  for (const [rel, content] of Object.entries(files)) {
    const p = join(root, rel);
    mkdirSync(dirname(p), { recursive: true });
    writeFileSync(p, content);
  }
  return root;
}

const read = (root, rel) => readFileSync(join(root, rel), 'utf8');

test('ruleStatus: pending, applied and mismatch', () => {
  const rule = { id: 'r', file: 'a.txt', find: 'OBS', replace: 'CertiFried', count: 2, why: 't' };
  assert.equal(ruleStatus('OBS and OBS', rule), 'pending');
  assert.equal(ruleStatus('CertiFried and CertiFried', rule), 'applied');
  assert.equal(ruleStatus('OBS only once', rule), 'mismatch');
  assert.equal(ruleStatus('OBS OBS OBS', rule), 'mismatch');
  assert.equal(ruleStatus('CertiFried once', rule), 'mismatch');
  assert.equal(ruleStatus('CertiFried and OBS', rule), 'mismatch');
});

test('a pending rule is applied and changes the file', () => {
  const root = fixture({ 'src/a.cpp': 'name << "OBS ";\n' });
  const rules = [{ id: 'title', file: 'src/a.cpp', find: 'name << "OBS ";', replace: 'name << "CertiFried Studio ";', count: 1, why: 't' }];
  const res = applyRules(root, rules, { write: true });
  assert.equal(res.ok, true);
  assert.deepEqual(res.results, [{ id: 'title', file: 'src/a.cpp', status: 'pending', found: 1 }]);
  assert.equal(read(root, 'src/a.cpp'), 'name << "CertiFried Studio ";\n');
});

test('running again reports applied and leaves the file untouched', () => {
  const root = fixture({ 'src/a.cpp': 'name << "OBS ";\n' });
  const rules = [{ id: 'title', file: 'src/a.cpp', find: 'name << "OBS ";', replace: 'name << "CertiFried Studio ";', count: 1, why: 't' }];
  applyRules(root, rules, { write: true });
  const before = statSync(join(root, 'src/a.cpp')).mtimeMs;
  const content = read(root, 'src/a.cpp');
  const res = applyRules(root, rules, { write: true });
  assert.equal(res.ok, true);
  assert.equal(res.results[0].status, 'applied');
  assert.equal(res.results[0].found, 0);
  assert.equal(read(root, 'src/a.cpp'), content);
  assert.equal(statSync(join(root, 'src/a.cpp')).mtimeMs, before);
});

test('check mode (write:false) never writes', () => {
  const root = fixture({ 'a.txt': 'OBS\n' });
  const res = applyRules(root, [{ id: 'x', file: 'a.txt', find: 'OBS', replace: 'CF', count: 1, why: 't' }], { write: false });
  assert.equal(res.ok, true);
  assert.equal(res.results[0].status, 'pending');
  assert.equal(read(root, 'a.txt'), 'OBS\n');
});

test('count mismatch: ok=false, status mismatch, and no file is written (not even valid rules)', () => {
  const root = fixture({ 'a.txt': 'OBS OBS OBS\n', 'b.txt': 'hello OBS\n' });
  const rules = [
    { id: 'valid', file: 'b.txt', find: 'hello OBS', replace: 'hello CF', count: 1, why: 't' },
    { id: 'bad', file: 'a.txt', find: 'OBS', replace: 'CF', count: 2, why: 't' },
  ];
  const res = applyRules(root, rules, { write: true });
  assert.equal(res.ok, false);
  const bad = res.results.find((r) => r.id === 'bad');
  assert.equal(bad.status, 'mismatch');
  assert.equal(bad.found, 3);
  assert.equal(res.results.find((r) => r.id === 'valid').status, 'pending');
  assert.equal(read(root, 'a.txt'), 'OBS OBS OBS\n');
  assert.equal(read(root, 'b.txt'), 'hello OBS\n');
});

test('a missing file gives mismatch', () => {
  const root = fixture({ 'a.txt': 'x\n' });
  const res = applyRules(root, [{ id: 'm', file: 'nope/missing.txt', find: 'x', replace: 'y', count: 1, why: 't' }], { write: true });
  assert.equal(res.ok, false);
  assert.equal(res.results[0].status, 'mismatch');
  assert.equal(res.results[0].found, 0);
});

test('several rules on one file apply in order', () => {
  const root = fixture({ 'a.txt': 'A1 B2\n' });
  const rules = [
    { id: 'a', file: 'a.txt', find: 'A1', replace: 'X1', count: 1, why: 't' },
    { id: 'b', file: 'a.txt', find: 'B2', replace: 'Y2', count: 1, why: 't' },
  ];
  assert.equal(applyRules(root, rules, { write: true }).ok, true);
  assert.equal(read(root, 'a.txt'), 'X1 Y2\n');
  const again = applyRules(root, rules, { write: true });
  assert.deepEqual(again.results.map((r) => r.status), ['applied', 'applied']);
});

test('a replace that contains its find (insert after a line) is applied once and is idempotent', () => {
  const root = fixture({ 'CMakeLists.txt': 'add_subdirectory(libobs)\nadd_subdirectory(plugins)\nadd_subdirectory(frontend)\n' });
  const rule = { id: 'plug', file: 'CMakeLists.txt', find: 'add_subdirectory(plugins)', replace: 'add_subdirectory(plugins)\nadd_subdirectory(certifried/plugins)', count: 1, why: 't' };
  const first = applyRules(root, [rule], { write: true });
  assert.equal(first.ok, true);
  assert.equal(first.results[0].status, 'pending');
  const once = 'add_subdirectory(libobs)\nadd_subdirectory(plugins)\nadd_subdirectory(certifried/plugins)\nadd_subdirectory(frontend)\n';
  assert.equal(read(root, 'CMakeLists.txt'), once);
  const second = applyRules(root, [rule], { write: true });
  assert.equal(second.ok, true);
  assert.equal(second.results[0].status, 'applied');
  assert.equal(read(root, 'CMakeLists.txt'), once);
});

test('fileFrom overwrites the file byte-for-byte, then reports applied', () => {
  const src = Buffer.from([0x00, 0x01, 0xff, 0x0d, 0x0a, 0x89, 0x50, 0x4e, 0x47]);
  const root = fixture({ 'frontend/obs.ico': Buffer.from([1, 2, 3]), 'certifried/branding/app.ico': src });
  const rule = { id: 'ico', file: 'frontend/obs.ico', fileFrom: 'certifried/branding/app.ico', why: 't' };
  const res = applyRules(root, [rule], { write: true });
  assert.equal(res.ok, true);
  assert.equal(res.results[0].status, 'pending');
  assert.ok(readFileSync(join(root, 'frontend/obs.ico')).equals(src));
  const again = applyRules(root, [rule], { write: true });
  assert.equal(again.ok, true);
  assert.equal(again.results[0].status, 'applied');
});

test('fileFrom with a missing target or a missing source gives mismatch', () => {
  const root = fixture({ 'certifried/branding/app.ico': 'x', 'frontend/real.ico': 'y' });
  const res = applyRules(root, [
    { id: 't', file: 'frontend/gone.ico', fileFrom: 'certifried/branding/app.ico', why: 't' },
    { id: 's', file: 'frontend/real.ico', fileFrom: 'certifried/branding/none.ico', why: 't' },
  ], { write: true });
  assert.equal(res.ok, false);
  assert.deepEqual(res.results.map((r) => r.status), ['mismatch', 'mismatch']);
  assert.equal(read(root, 'frontend/real.ico'), 'y');
});

test('a fileFrom source outside certifried/ is rejected', () => {
  const root = fixture({ 'frontend/a.png': 'a', 'other/b.png': 'b' });
  const res = applyRules(root, [{ id: 'o', file: 'frontend/a.png', fileFrom: 'other/b.png', why: 't' }], { write: true });
  assert.equal(res.ok, false);
  assert.equal(res.results[0].status, 'mismatch');
  assert.equal(read(root, 'frontend/a.png'), 'a');
});

test('a malformed rule (no count) gives mismatch', () => {
  const root = fixture({ 'a.txt': 'OBS\n' });
  const res = applyRules(root, [{ id: 'nc', file: 'a.txt', find: 'OBS', replace: 'CF', why: 't' }], { write: true });
  assert.equal(res.ok, false);
  assert.equal(res.results[0].status, 'mismatch');
  assert.equal(read(root, 'a.txt'), 'OBS\n');
});

test('CLI exits 2 on mismatch and prints id file expected found', () => {
  const root = fixture({
    'a.txt': 'OBS OBS OBS\n',
    'rules.json': JSON.stringify([{ id: 'bad', file: 'a.txt', find: 'OBS', replace: 'CF', count: 2, why: 't' }]),
  });
  const r = spawnSync(process.execPath, [CLI, '--apply', '--root', root, '--rules', join(root, 'rules.json')], { encoding: 'utf8' });
  assert.equal(r.status, 2);
  assert.match(r.stdout + r.stderr, /bad a\.txt 2 3/);
  assert.equal(read(root, 'a.txt'), 'OBS OBS OBS\n');
});

test('CLI exits 2 with a one-line message on a malformed or missing rules file', () => {
  const root = fixture({ 'a.txt': 'OBS\n', 'rules.json': '[{ "id": "x", ' });
  const bad = spawnSync(process.execPath, [CLI, '--check', '--root', root, '--rules', join(root, 'rules.json')], { encoding: 'utf8' });
  assert.equal(bad.status, 2);
  assert.match(bad.stderr, /^rebrand: /);
  assert.equal(bad.stderr.trim().split('\n').length, 1);
  const missing = spawnSync(process.execPath, [CLI, '--apply', '--root', root, '--rules', join(root, 'nope.json')], { encoding: 'utf8' });
  assert.equal(missing.status, 2);
  assert.equal(read(root, 'a.txt'), 'OBS\n');
});

test('CLI exits 0 on --check, --apply and --check again', () => {
  const root = fixture({
    'a.txt': 'OBS\n',
    'rules.json': JSON.stringify([{ id: 'ok', file: 'a.txt', find: 'OBS', replace: 'CF', count: 1, why: 't' }]),
  });
  const run = (mode) => spawnSync(process.execPath, [CLI, mode, '--root', root, '--rules', join(root, 'rules.json')], { encoding: 'utf8' });
  assert.equal(run('--check').status, 0);
  assert.equal(read(root, 'a.txt'), 'OBS\n');
  assert.equal(run('--apply').status, 0);
  assert.equal(read(root, 'a.txt'), 'CF\n');
  const again = run('--check');
  assert.equal(again.status, 0);
  assert.match(again.stdout, /ok a\.txt applied/);
});

test('CLI --report lists "obs-studio and "OBS literals in frontend/ with file:line', () => {
  const root = fixture({
    'frontend/x.cpp': 'int a;\nGetAppConfigPath("obs-studio/basic");\nQString t = "OBS Studio";\n',
    'frontend/y.hpp': 'nothing here\n',
    'other/z.cpp': '"obs-studio/never"\n',
  });
  const r = spawnSync(process.execPath, [CLI, '--report', '--root', root], { encoding: 'utf8' });
  assert.equal(r.status, 0);
  assert.match(r.stdout, /frontend\/x\.cpp:2:/);
  assert.match(r.stdout, /frontend\/x\.cpp:3:/);
  assert.doesNotMatch(r.stdout, /y\.hpp/);
  assert.doesNotMatch(r.stdout, /never/);
});
