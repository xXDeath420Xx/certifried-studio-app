import { test } from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, writeFileSync, mkdirSync, rmSync, existsSync, readdirSync, readFileSync, statSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, dirname } from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { isExcludedFromPortable, portableFileList, portableZipName, makePortable, missingFromPackage, PORTABLE_REQUIRED, TAR, SMOKE_TEST_MARKER } from './make-portable.mjs';

const script = join(dirname(fileURLToPath(import.meta.url)), 'make-portable.mjs');

function fixture() {
  const root = mkdtempSync(join(tmpdir(), 'cf-portable-'));
  const pkg = join(root, 'package');
  const files = {
    'bin/64bit/certifried-studio.exe': 'exe',
    'bin/64bit/certifried-studio.pdb': 'pdb',
    'bin/64bit/obs.dll': 'dll',
    'core/win-dshow/data/obs-virtualcam-module64.PDB': 'pdb',
    'core/win-dshow/data/virtualcam-install.bat': 'bat',
    'core/obs-websocket/obs-websocket.dll': 'dll',
    'studio-engine/node.exe': 'node',
    'studio-engine/app/src/main/main.js': 'js',
    'obs-plugins/64bit/certifried-bridge.dll': 'dll',
    'obs-plugins/64bit/certifried-bridge.pdb': 'pdb',
    'obs-plugins/64bit/performance-guard.dll': 'dll',
    'obs-plugins/64bit/veyra-source.dll': 'dll',
    'data/obs-studio/locale/en-US.ini': 'ini',
    'data/nested/certifried-manifest.json': '{}',
    'certifried-manifest.json': '{"version":"33.0.3-cf.14"}',
    '.certifried-package-out': 'marker',
  };
  for (const [rel, body] of Object.entries(files)) {
    const p = join(pkg, ...rel.split('/'));
    mkdirSync(dirname(p), { recursive: true });
    writeFileSync(p, body);
  }
  return { root, pkg };
}

test('isExcludedFromPortable: pdb anywhere, bookkeeping only at the root', () => {
  assert.equal(isExcludedFromPortable('bin/64bit/x.pdb'), true);
  assert.equal(isExcludedFromPortable('core/a/B.PDB'), true);
  assert.equal(isExcludedFromPortable('certifried-manifest.json'), true);
  assert.equal(isExcludedFromPortable('.certifried-package-out'), true);
  assert.equal(isExcludedFromPortable('portable_mode.txt'), true);
  assert.equal(isExcludedFromPortable('data/nested/certifried-manifest.json'), false);
  assert.equal(isExcludedFromPortable('bin/64bit/certifried-studio.exe'), false);
  assert.equal(isExcludedFromPortable('bin/64bit/pdbtool.exe'), false);
});

test('portableFileList: sorted, forward slashes, exclusions applied', () => {
  const { root, pkg } = fixture();
  try {
    assert.deepEqual(portableFileList(pkg), [
      'bin/64bit/certifried-studio.exe',
      'bin/64bit/obs.dll',
      'core/obs-websocket/obs-websocket.dll',
      'core/win-dshow/data/virtualcam-install.bat',
      'data/nested/certifried-manifest.json',
      'data/obs-studio/locale/en-US.ini',
      'obs-plugins/64bit/certifried-bridge.dll',
      'obs-plugins/64bit/performance-guard.dll',
      'obs-plugins/64bit/veyra-source.dll',
      'studio-engine/app/src/main/main.js',
      'studio-engine/node.exe',
    ]);
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

test('portableZipName: exact name, rejects a leading v and other shapes', () => {
  assert.equal(portableZipName('33.0.3-cf.14'), 'CertiFried-Studio-33.0.3-cf.14-Portable.zip');
  for (const bad of ['v33.0.3-cf.14', '33.0.3', '33.0.3-cf.', '33.0.3-cf.14 ', '', undefined]) {
    assert.throws(() => portableZipName(bad), /bad version/);
  }
});

test('makePortable: zip holds the files plus an empty portable_mode.txt, no staging left behind', { skip: process.platform !== 'win32' && 'needs Windows tar.exe' }, () => {
  const { root, pkg } = fixture();
  const out = join(root, 'installer');
  try {
    const r = makePortable({ packageDir: pkg, outDir: out });
    assert.equal(r.version, '33.0.3-cf.14');
    assert.equal(r.zipPath, join(out, 'CertiFried-Studio-33.0.3-cf.14-Portable.zip'));
    assert.equal(r.fileCount, 12);
    assert.deepEqual(readdirSync(out), ['CertiFried-Studio-33.0.3-cf.14-Portable.zip']);
    const x = join(root, 'extracted');
    mkdirSync(x);
    assert.equal(spawnSync(TAR, ['-x', '-f', r.zipPath, '-C', x]).status, 0);
    assert.equal(statSync(join(x, 'portable_mode.txt')).size, 0);
    assert.equal(readFileSync(join(x, 'bin', '64bit', 'certifried-studio.exe'), 'utf8'), 'exe');
    assert.equal(existsSync(join(x, 'bin', '64bit', 'certifried-studio.pdb')), false);
    assert.equal(existsSync(join(x, 'core', 'win-dshow', 'data', 'obs-virtualcam-module64.PDB')), false);
    assert.equal(existsSync(join(x, 'certifried-manifest.json')), false);
    assert.equal(existsSync(join(x, '.certifried-package-out')), false);
    assert.equal(existsSync(join(x, 'data', 'nested', 'certifried-manifest.json')), true);
    // Task 4.3: the same Studio engine, performance guard and core modules as the installer.
    assert.equal(readFileSync(join(x, 'studio-engine', 'node.exe'), 'utf8'), 'node');
    assert.equal(readFileSync(join(x, 'studio-engine', 'app', 'src', 'main', 'main.js'), 'utf8'), 'js');
    assert.equal(readFileSync(join(x, 'obs-plugins', '64bit', 'performance-guard.dll'), 'utf8'), 'dll');
    assert.equal(readFileSync(join(x, 'obs-plugins', '64bit', 'certifried-bridge.dll'), 'utf8'), 'dll');
    // Task 5.4: the Veyra source.
    assert.equal(readFileSync(join(x, 'obs-plugins', '64bit', 'veyra-source.dll'), 'utf8'), 'dll');
    assert.equal(existsSync(join(x, 'obs-plugins', '64bit', 'certifried-bridge.pdb')), false);
    assert.equal(readFileSync(join(x, 'core', 'obs-websocket', 'obs-websocket.dll'), 'utf8'), 'dll');
    assert.equal(readFileSync(join(x, 'core', 'win-dshow', 'data', 'virtualcam-install.bat'), 'utf8'), 'bat');
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

test('make-portable CLI: usage errors exit 1, a non-package exits 2', () => {
  const run = (...args) => spawnSync(process.execPath, [script, ...args], { encoding: 'utf8' });
  assert.equal(run().status, 1);
  assert.equal(run('--package', 'x').status, 1);
  assert.equal(run('--bogus', 'x').status, 1);
  const root = mkdtempSync(join(tmpdir(), 'cf-portable-'));
  try {
    const r = run('--package', root, '--out', join(root, 'o'), '--version', '33.0.3-cf.1');
    assert.equal(r.status, 2);
    assert.match(r.stderr, /not a package/);
    assert.equal(existsSync(join(root, 'o')), false);
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

test('makePortable: refuses a package dir with config/ or portable_mode.txt', () => {
  for (const dirty of ['config/certifried-studio-app/user.ini', 'portable_mode.txt']) {
    const { root, pkg } = fixture();
    try {
      const p = join(pkg, ...dirty.split('/'));
      mkdirSync(dirname(p), { recursive: true });
      writeFileSync(p, 'x');
      const out = join(root, 'o');
      assert.throws(() => makePortable({ packageDir: pkg, outDir: out }), /config\/ or portable_mode\.txt/);
      assert.equal(existsSync(out), false);
      const r = spawnSync(process.execPath, [script, '--package', pkg, '--out', out], { encoding: 'utf8' });
      assert.equal(r.status, 2);
      assert.equal(r.stderr.trim().split(/\r?\n/).length, 1);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  }
});

test('makePortable: refuses a smoke test copy (its marker next to the exe, final review m9)', () => {
  assert.equal(SMOKE_TEST_MARKER, 'certifried-smoke-test.txt');
  const { root, pkg } = fixture();
  try {
    writeFileSync(join(pkg, 'bin', '64bit', SMOKE_TEST_MARKER), 'x');
    const out = join(root, 'o');
    assert.throws(() => makePortable({ packageDir: pkg, outDir: out }), /smoke test copy/);
    assert.equal(existsSync(out), false);
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

test('makePortable: refuses a package without the Studio engine, the performance guard or the bridge (Task 4.3)', () => {
  for (const rel of PORTABLE_REQUIRED.filter((r) => r !== 'bin/64bit/certifried-studio.exe')) {
    const { root, pkg } = fixture();
    try {
      assert.deepEqual(missingFromPackage(pkg), []);
      rmSync(join(pkg, ...rel.replace(/\/$/, '').split('/')), { recursive: true, force: true });
      assert.deepEqual(missingFromPackage(pkg), [rel]);
      const out = join(root, 'o');
      assert.throws(() => makePortable({ packageDir: pkg, outDir: out }), /package is missing .*same Studio engine and performance guard/);
      assert.equal(existsSync(out), false);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  }
  // A file where a folder is required (and the other way round) does not count.
  const { root, pkg } = fixture();
  try {
    rmSync(join(pkg, 'studio-engine', 'app'), { recursive: true, force: true });
    writeFileSync(join(pkg, 'studio-engine', 'app'), 'not a folder');
    assert.deepEqual(missingFromPackage(pkg), ['studio-engine/app/']);
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});
