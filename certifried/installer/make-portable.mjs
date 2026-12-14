#!/usr/bin/env node
// Builds the portable zip: the package tree plus an empty portable_mode.txt at its root (OBS checks
// BASE_PATH "/portable_mode.txt"), without debug symbols or package bookkeeping files. It is made from the same package
// as the installer, so it carries the same Studio engine (studio-engine/) and performance guard; a package without them
// is refused (Task 4.3). With portable_mode.txt, OBS keeps every setting under config\ next to the app.
//   node certifried/installer/make-portable.mjs --package out/package --out out/installer [--version <v>]
// Writes <out>/CertiFried-Studio-<v>-Portable.zip. The version defaults to certifried-manifest.json's.
// Uses Windows tar.exe (bsdtar, %SystemRoot%\System32\tar.exe): tar -a -c -f <zip>. Zero dependencies.
// Exit codes: 0 ok, 1 usage error, 2 any other failure.
import { readdirSync, readFileSync, writeFileSync, mkdirSync, copyFileSync, rmSync, existsSync, statSync } from 'node:fs';
import { join, dirname, resolve, basename } from 'node:path';
import { fileURLToPath } from 'node:url';
import { spawnSync } from 'node:child_process';

export const VERSION_RE = /^\d+\.\d+\.\d+-cf\.\d+$/;
export const PORTABLE_MARKER = 'portable_mode.txt';
// certifried/shared/smoke-gate.hpp kSmokeMarkerName: only the smoke tests' scratch copies have it.
export const SMOKE_TEST_MARKER = 'certifried-smoke-test.txt';
const STAGING_PREFIX = '.portable-staging-';

// Task 4.3: what the portable zip must carry, as the installer does (package-relative, forward slashes; a trailing
// slash means a folder). Every core\ module stays too: nothing under core/ is ever left out (isExcludedFromPortable
// drops only .pdb files and the bookkeeping files at the root).
export const PORTABLE_REQUIRED = [
  'bin/64bit/certifried-studio.exe',
  'studio-engine/node.exe',
  'studio-engine/app/',
  'obs-plugins/64bit/certifried-bridge.dll',
  'obs-plugins/64bit/performance-guard.dll',
  'obs-plugins/64bit/veyra-source.dll',
];

// The PORTABLE_REQUIRED entries missing from the package folder pkg.
export function missingFromPackage(pkg) {
  return PORTABLE_REQUIRED.filter((rel) => {
    const p = join(pkg, ...rel.replace(/\/$/, '').split('/'));
    if (!existsSync(p)) return true;
    return rel.endsWith('/') ? !statSync(p).isDirectory() : !statSync(p).isFile();
  });
}

// Files at the package root that are build bookkeeping, not part of the app. portable_mode.txt is
// listed so a stray copy in the package never shadows the empty one this script adds.
const ROOT_EXCLUDES = new Set(['certifried-manifest.json', '.certifried-package-out', PORTABLE_MARKER]);

// rel is a package-relative path with forward slashes.
export function isExcludedFromPortable(rel) {
  if (/\.pdb$/i.test(rel)) return true;
  return !rel.includes('/') && ROOT_EXCLUDES.has(rel.toLowerCase());
}

// Sorted package-relative paths (forward slashes) of every regular file that goes into the zip,
// not counting portable_mode.txt, which is added separately.
export function portableFileList(root) {
  const out = [];
  const walk = (dir, rel) => {
    for (const e of readdirSync(dir, { withFileTypes: true })) {
      const r = rel ? `${rel}/${e.name}` : e.name;
      if (e.isDirectory()) walk(join(dir, e.name), r);
      else if (e.isFile() && !isExcludedFromPortable(r)) out.push(r);
    }
  };
  walk(root, '');
  return out.sort();
}

export function portableZipName(version) {
  if (typeof version !== 'string' || !VERSION_RE.test(version)) throw new Error(`bad version: ${version} (expected like 33.0.3-cf.14, no leading v)`);
  return `CertiFried-Studio-${version}-Portable.zip`;
}

function parseArgs(argv) {
  const opts = {};
  const names = ['package', 'out', 'version'];
  for (let i = 0; i < argv.length; i++) {
    const n = argv[i].replace(/^--/, '');
    if (!argv[i].startsWith('--') || !names.includes(n)) throw new Error(`unknown argument: ${argv[i]}`);
    const v = argv[++i];
    if (v === undefined || v.trim() === '') throw new Error(`${argv[i - 1]} needs a value`);
    opts[n] = v;
  }
  if (!opts.package || !opts.out) throw new Error('missing --package or --out');
  return opts;
}

// Windows' own bsdtar, not whatever tar.exe comes first on PATH (Git's GNU tar reads "C:" as a remote host).
export const TAR = process.env.SystemRoot ? join(process.env.SystemRoot, 'System32', 'tar.exe') : 'tar.exe';
const tar = (args) => spawnSync(TAR, args, { encoding: 'utf8', maxBuffer: 64 * 1024 * 1024 });

export function makePortable({ packageDir, outDir, version }) {
  const pkg = resolve(packageDir);
  const out = resolve(outDir);
  if (!existsSync(join(pkg, 'bin', '64bit', 'certifried-studio.exe'))) throw new Error(`not a package (no bin/64bit/certifried-studio.exe): ${pkg}`);
  // A smoke or portable run leaves config/ (with credentials) and portable_mode.txt behind; never ship those. Nor the
  // smoke tests' marker (final review m9): with it, CF_SMOKE=1 would turn on the test-only requests.
  if (existsSync(join(pkg, 'config')) || existsSync(join(pkg, PORTABLE_MARKER))) throw new Error(`package contains config/ or ${PORTABLE_MARKER} (a dirty run directory); rebuild it: ${pkg}`);
  if (existsSync(join(pkg, 'bin', '64bit', SMOKE_TEST_MARKER))) throw new Error(`package contains bin/64bit/${SMOKE_TEST_MARKER} (a smoke test copy); rebuild it: ${pkg}`);
  const missing = missingFromPackage(pkg);
  if (missing.length > 0) throw new Error(`package is missing ${missing.join(', ')}: the portable zip must carry the same Studio engine and performance guard as the installer: ${pkg}`);
  if (version === undefined) {
    const manifest = join(pkg, 'certifried-manifest.json');
    if (!existsSync(manifest)) throw new Error('no --version given and no certifried-manifest.json in the package');
    version = JSON.parse(readFileSync(manifest, 'utf8')).version;
  }
  const zipPath = join(out, portableZipName(version));
  const files = portableFileList(pkg);
  if (files.length === 0) throw new Error(`no files to pack in ${pkg}`);

  mkdirSync(out, { recursive: true });
  // Our own fresh folder under --out; it is the only thing ever removed recursively.
  const staging = join(out, `${STAGING_PREFIX}${process.pid}`);
  if (basename(staging) !== `${STAGING_PREFIX}${process.pid}` || dirname(staging) !== out) throw new Error('bad staging path');
  rmSync(staging, { recursive: true, force: true });
  try {
    for (const rel of files) {
      const dst = join(staging, ...rel.split('/'));
      mkdirSync(dirname(dst), { recursive: true });
      copyFileSync(join(pkg, ...rel.split('/')), dst);
    }
    writeFileSync(join(staging, PORTABLE_MARKER), '');

    if (existsSync(zipPath)) rmSync(zipPath);
    const top = readdirSync(staging).sort();
    const made = tar(['-a', '-c', '-f', zipPath, '-C', staging, ...top]);
    if (made.error) throw new Error(`tar.exe could not run: ${made.error.message}`);
    if (made.status !== 0) throw new Error(`tar.exe failed (${made.status}): ${made.stderr}`);

    // Check the zip lists exactly the expected files.
    const listed = tar(['-t', '-f', zipPath]);
    if (listed.status !== 0) throw new Error(`tar.exe could not list ${zipPath}: ${listed.stderr}`);
    const entries = listed.stdout.split(/\r?\n/).filter((l) => l && !l.endsWith('/')).sort();
    const expected = [...files, PORTABLE_MARKER].sort();
    if (entries.length !== expected.length || entries.some((e, i) => e !== expected[i])) {
      throw new Error(`zip contents differ from the package: ${entries.length} entries, expected ${expected.length}`);
    }
    return { zipPath, version, fileCount: expected.length, bytes: statSync(zipPath).size };
  } finally {
    rmSync(staging, { recursive: true, force: true });
  }
}

if (process.argv[1] && fileURLToPath(import.meta.url) === resolve(process.argv[1])) {
  let opts;
  try { opts = parseArgs(process.argv.slice(2)); } catch (e) { console.error(`make-portable: ${e.message}`); process.exit(1); }
  try {
    const r = makePortable({ packageDir: opts.package, outDir: opts.out, version: opts.version });
    console.log(`make-portable: wrote ${r.zipPath} (${r.fileCount} files including ${PORTABLE_MARKER}, ${r.bytes} bytes)`);
  } catch (e) {
    console.error(`make-portable: ${e.message}`);
    process.exit(2);
  }
}
