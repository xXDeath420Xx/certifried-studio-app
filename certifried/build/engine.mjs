#!/usr/bin/env node
// Builds studio-engine: CertiFried Studio's code (pinned public commit) on a verified portable Node 22 (plan Task 2.5).
//
//   node certifried/build/engine.mjs --out out/engine [--cache <dir>]
//     out/engine/studio-engine/  node.exe + app/ (package.json, src/, assets/, production node_modules); package.mjs
//                                --engine installs it as <app>\studio-engine\
//     out/engine/source/         the pinned desktop/studio tree with the same helper programs; Studio's tests run here
//   node certifried/build/engine.mjs --test --engine <studio-engine dir> --source out/engine/source
//     installs Studio's dev dependencies in the source copy (the shipped tree stays production-only), runs Studio's own
//     `npm test` command with <engine>\node.exe, then checkNativeModules(<engine>) and a whisper-server start check.
//
// Where each part comes from (certifried/engine/*.json; the report of Task 2.5 explains the choices):
//   Studio code     codeload.github.com tarball of studio-pin.json's commit; only <path>/** is extracted, and the
//                   tarball's commit id must equal the pin.
//   Node            nodejs.org/dist/v<version>/win-x64/node.exe; its digest must equal node-pin.json and the
//                   "win-x64/node.exe" line of that release's SHASUMS256.txt.
//   C# helpers      govee-ble-helper.exe, heart-ble-helper.exe, input-helper.exe: compiled from the pinned sources by
//                   Studio's own scripts/build-ble-helper.ps1 and scripts/build-input-helper.ps1 (csc, as Studio does).
//   whisper.cpp     src/voice/whisper (whisper-server.exe and its DLLs): Studio keeps these binaries in its private
//                   repository, not in the public mirror. They are taken from the published Electron Studio build named in
//                   whisper-pin.json (digest checked), the same files that build ships. silero_vad.onnx is in the mirror.
//   node_modules    `npm ci --omit=dev`, then electron-updater and the packages only it needs are removed, and the
//                   "!..." patterns of Studio's package.json build.files are applied (as electron-builder does).
//
// --cache <dir> keeps the Node and Studio downloads by digest between local runs.
// Exit codes: 0 ok, 1 usage error, 2 any failure.
import {
  readFileSync, writeFileSync, mkdirSync, copyFileSync, rmSync, existsSync, readdirSync, renameSync, statSync, createWriteStream,
} from 'node:fs';
import { join, dirname, resolve, relative } from 'node:path';
import { fileURLToPath } from 'node:url';
import { spawnSync } from 'node:child_process';
import { Readable } from 'node:stream';
import { pipeline } from 'node:stream/promises';
import { checkOutDir, OUT_MARKER, sha256File } from './package-lib.mjs';
import {
  parseStudioPin, parseNodePin, parseWhisperPin, extractStudio, verifySha256, shasumFor, checkNativeModules,
  unneededPackages, studioExcludes, isExcluded, testArgs, skipArgs, CI_SKIPS,
} from './engine-lib.mjs';

const here = dirname(fileURLToPath(import.meta.url));
const repoRoot = resolve(here, '../..');
const pinJson = (f) => JSON.parse(readFileSync(join(repoRoot, 'certifried', 'engine', f), 'utf8'));
const log = (s) => console.log(`engine: ${s}`);

// Never shipped in the engine tree (Electron itself, its builder and its updater).
const FORBIDDEN = ['electron', 'electron-builder', 'electron-updater'];
// What the engine must contain besides node.exe (app-relative).
const REQUIRED = [
  'package.json', 'src/engine/engine-main.js', 'src/main/main.js',
  'src/voice/whisper/whisper-server.exe', 'src/voice/whisper/whisper.dll', 'src/voice/whisper/ggml.dll', 'src/voice/whisper/ggml-base.dll',
  'src/voice/silero_vad.onnx', 'src/ble/govee-ble-helper.exe', 'src/ble/heart-ble-helper.exe', 'src/input/input-helper.exe',
];

function parseArgs(argv) {
  const opts = { test: false };
  const names = ['out', 'cache', 'engine', 'source'];
  for (let i = 0; i < argv.length; i++) {
    if (argv[i] === '--test') { opts.test = true; continue; }
    const n = argv[i].replace(/^--/, '');
    if (!argv[i].startsWith('--') || !names.includes(n)) throw new Error(`unknown argument: ${argv[i]}`);
    const v = argv[++i];
    if (v === undefined) throw new Error(`${argv[i - 1]} needs a value`);
    opts[n] = v;
  }
  if (opts.test ? !(opts.engine && opts.source) || opts.out : !opts.out || opts.engine || opts.source) {
    throw new Error('usage: engine.mjs --out <dir> [--cache <dir>]  |  engine.mjs --test --engine <studio-engine dir> --source <dir>');
  }
  return opts;
}

function run(cmd, args, { cwd, env, shell = false } = {}) {
  const r = spawnSync(cmd, args, { cwd, env, shell, stdio: 'inherit', windowsHide: true });
  if (r.error) throw new Error(`${cmd} could not start: ${r.error.message}`);
  if (r.status !== 0) throw new Error(`${cmd} ${args.join(' ')} failed: exit ${r.status}`);
}

// npm is npm.cmd on Windows, which spawn only starts through a shell. The arguments are fixed strings.
const npm = (args, opts) => run('npm', args, { ...opts, shell: process.platform === 'win32' });

async function download(url, dest) {
  const res = await fetch(url, { redirect: 'follow' });
  if (!res.ok || !res.body) throw new Error(`download failed: ${url}: HTTP ${res.status}`);
  mkdirSync(dirname(dest), { recursive: true });
  await pipeline(Readable.fromWeb(res.body), createWriteStream(dest));
}

// Downloads `url` (or reuses the cached copy) and checks its digest. Returns the local path.
async function fetchVerified(url, sha256, dir) {
  const dest = join(dir, sha256);
  if (existsSync(dest)) {
    if ((await sha256File(dest)) === sha256) { log(`cached ${url}`); return dest; }
    rmSync(dest);
  }
  log(`download ${url}`);
  await download(url, `${dest}.part`);
  await verifySha256(`${dest}.part`, sha256);
  renameSync(`${dest}.part`, dest);
  return dest;
}

function listFiles(root) {
  const out = [];
  const walk = (dir, rel) => {
    for (const e of readdirSync(dir, { withFileTypes: true })) {
      const r = rel ? `${rel}/${e.name}` : e.name;
      if (e.isDirectory()) walk(join(dir, e.name), r);
      else if (e.isFile()) out.push(r);
    }
  };
  walk(root, '');
  return out;
}

const sameBytes = (a, b) => readFileSync(a).equals(readFileSync(b));

function sevenZip() {
  const c = [process.env.SEVEN_ZIP, join(process.env.ProgramFiles ?? 'C:\\Program Files', '7-Zip', '7z.exe')].filter(Boolean);
  const found = c.find((p) => existsSync(p));
  if (!found) throw new Error('7-Zip (7z.exe) not found; set SEVEN_ZIP');
  return found;
}

// whisper.cpp files from the published Electron Studio build (an electron-builder NSIS exe holding app-64.7z).
async function addWhisper(pin, source, work, dl) {
  const exe = await fetchVerified(pin.url, pin.sha256, dl);
  const z = sevenZip();
  const x1 = join(work, 'whisper-x1');
  const x2 = join(work, 'whisper-x2');
  run(z, ['e', '-y', '-bso0', `-o${x1}`, exe, '$PLUGINSDIR\\app-64.7z']);
  run(z, ['x', '-y', '-bso0', `-o${x2}`, join(x1, 'app-64.7z'), pin.from.replace(/\//g, '\\')]);
  const from = join(x2, ...pin.from.split('/'));
  const to = join(source, ...pin.to.split('/'));
  const files = existsSync(from) ? listFiles(from) : [];
  if (!files.includes('whisper-server.exe')) throw new Error(`whisper-server.exe not found under ${pin.from} in ${pin.url}`);
  for (const f of files) {
    const dest = join(to, ...f.split('/'));
    if (existsSync(dest)) {
      // A file the public tree already has (the licence) must be the same file: proves the build matches the pin.
      if (!sameBytes(join(from, f), dest)) throw new Error(`${pin.to}/${f} in ${pin.url} differs from the pinned source`);
      continue;
    }
    mkdirSync(dirname(dest), { recursive: true });
    copyFileSync(join(from, f), dest);
  }
  rmSync(x1, { recursive: true, force: true });
  rmSync(x2, { recursive: true, force: true });
  log(`whisper.cpp: ${files.length} files from Electron Studio ${pin.studioVersion}`);
}

// The C# helpers, compiled by Studio's own build scripts (they write into the tree they live in).
function buildHelpers(source) {
  for (const s of ['build-ble-helper.ps1', 'build-input-helper.ps1']) {
    run('powershell.exe', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', join(source, 'scripts', s)], { cwd: source });
  }
}

async function nodeExe(pin, dest, dl) {
  const base = `https://nodejs.org/dist/v${pin.version}/`;
  const res = await fetch(`${base}SHASUMS256.txt`);
  if (!res.ok) throw new Error(`SHASUMS256.txt for Node ${pin.version}: HTTP ${res.status}`);
  const listed = shasumFor(await res.text(), 'win-x64/node.exe');
  if (listed !== pin.sha256) throw new Error(`node-pin.json sha256 ${pin.sha256} is not the win-x64/node.exe line of Node ${pin.version}'s SHASUMS256.txt (${listed})`);
  const file = await fetchVerified(`${base}win-x64/node.exe`, pin.sha256, dl);
  copyFileSync(file, dest);
  await verifySha256(dest, pin.sha256);
  const v = spawnSync(dest, ['-v'], { encoding: 'utf8', windowsHide: true });
  if ((v.stdout ?? '').trim() !== `v${pin.version}`) throw new Error(`bundled node reports ${v.stdout || v.error?.message}, expected v${pin.version}`);
  log(`node.exe v${pin.version} sha256 ${pin.sha256}`);
}

function copyTree(src, dst, prefix, excludes) {
  for (const f of listFiles(src)) {
    if (isExcluded(`${prefix}/${f}`, excludes)) continue;
    mkdirSync(dirname(join(dst, f)), { recursive: true });
    copyFileSync(join(src, f), join(dst, f));
  }
}

// Folders left empty by the removals (the installer would otherwise create them). Returns true when `dir` is now gone.
function removeEmptyDirs(dir) {
  let empty = true;
  for (const e of readdirSync(dir, { withFileTypes: true })) {
    if (!e.isDirectory() || !removeEmptyDirs(join(dir, e.name))) empty = false;
  }
  if (empty) rmSync(dir, { recursive: true });
  return empty;
}

function assembleApp(source, app) {
  const pkg = JSON.parse(readFileSync(join(source, 'package.json'), 'utf8'));
  const excludes = studioExcludes(pkg);
  mkdirSync(app, { recursive: true });
  for (const f of ['package.json', 'package-lock.json']) copyFileSync(join(source, f), join(app, f));
  for (const d of ['src', 'assets']) copyTree(join(source, d), join(app, d), d, excludes);

  npm(['ci', '--omit=dev', '--no-audit', '--no-fund'], { cwd: app });
  const lock = JSON.parse(readFileSync(join(app, 'package-lock.json'), 'utf8'));
  const drop = unneededPackages(lock, ['electron-updater']).filter((k) => existsSync(join(app, k)));
  for (const k of drop) rmSync(join(app, k), { recursive: true, force: true });
  log(`removed ${drop.length} packages production does not need: ${drop.join(', ')}`);
  let trimmed = 0;
  for (const f of listFiles(join(app, 'node_modules'))) {
    if (isExcluded(`node_modules/${f}`, excludes)) { rmSync(join(app, 'node_modules', f)); trimmed++; }
  }
  log(`removed ${trimmed} node_modules files excluded by Studio's build.files`);
  removeEmptyDirs(join(app, 'node_modules'));
  // npm's lock files describe the tree before the removals above; the app does not need them.
  rmSync(join(app, 'package-lock.json'));
  rmSync(join(app, 'node_modules', '.package-lock.json'), { force: true });

  const present = FORBIDDEN.filter((n) => existsSync(join(app, 'node_modules', n)));
  if (present.length) throw new Error(`the engine tree must not contain ${present.join(', ')}`);
  const missing = REQUIRED.filter((f) => !existsSync(join(app, f)));
  if (missing.length) throw new Error(`the engine tree is missing ${missing.join(', ')}`);
}

function treeSize(dir) {
  let bytes = 0;
  let longest = '';
  const files = listFiles(dir);
  for (const f of files) {
    bytes += statSync(join(dir, f)).size;
    if (f.length > longest.length) longest = f;
  }
  return { files: files.length, bytes, longest };
}

async function build(opts) {
  const studio = parseStudioPin(pinJson('studio-pin.json'));
  const node = parseNodePin(pinJson('node-pin.json'));
  const whisper = parseWhisperPin(pinJson('whisper-pin.json'));

  const outState = (d) => {
    if (!existsSync(d)) return { exists: false, nonEmpty: false, hasMarker: false };
    const n = readdirSync(d);
    return { exists: true, nonEmpty: n.length > 0, hasMarker: n.includes(OUT_MARKER) };
  };
  const bad = checkOutDir(opts.out, { cwd: process.cwd(), 'the repo root': repoRoot, '--cache': opts.cache }, opts.out.trim() === '' ? {} : outState(resolve(opts.out)));
  if (bad) throw new Error(bad);
  const out = resolve(opts.out);
  const tmp = `${out}.tmp-${process.pid}`;
  if (existsSync(tmp)) throw new Error(`temp dir already exists: ${tmp}`);
  const dl = opts.cache ? resolve(opts.cache) : join(tmp, 'downloads');

  try {
    const source = join(tmp, 'source');
    const engine = join(tmp, 'studio-engine');

    // 1. Studio source at the pinned commit.
    const url = `https://codeload.github.com/${studio.repo}/tar.gz/${studio.commit}`;
    log(`download ${url}`);
    const res = await fetch(url);
    if (!res.ok) throw new Error(`Studio tarball: HTTP ${res.status}`);
    const got = extractStudio(Buffer.from(await res.arrayBuffer()), studio.path, source);
    if (got.commit !== studio.commit) throw new Error(`the tarball is commit ${got.commit}, the pin is ${studio.commit}`);
    const version = JSON.parse(readFileSync(join(source, 'package.json'), 'utf8')).version;
    if (version !== whisper.studioVersion) throw new Error(`pinned Studio is ${version} but whisper-pin.json is for ${whisper.studioVersion}`);
    log(`Studio ${version}: ${got.files} files of ${studio.repo}@${studio.commit} ${studio.path}`);

    // 2. Helper programs, into the source tree (so the tests see exactly what ships).
    buildHelpers(source);
    await addWhisper(whisper, source, tmp, dl);

    // 3. Node and the production app.
    mkdirSync(engine, { recursive: true });
    await nodeExe(node, join(engine, 'node.exe'), dl);
    assembleApp(source, join(engine, 'app'));

    writeFileSync(join(tmp, OUT_MARKER), 'created by certifried/build/engine.mjs\n');
    if (!opts.cache) rmSync(dl, { recursive: true, force: true });
    if (existsSync(out)) rmSync(out, { recursive: true, force: true });
    renameSync(tmp, out);
    const s = treeSize(join(out, 'studio-engine'));
    log(`studio-engine: ${s.files} files, ${(s.bytes / 1048576).toFixed(1)} MiB; longest path studio-engine/${s.longest} (${'studio-engine/'.length + s.longest.length} chars)`);
  } catch (e) {
    rmSync(tmp, { recursive: true, force: true });
    throw e;
  }
}

function test(opts) {
  const engine = resolve(opts.engine);
  const source = resolve(opts.source);
  const nodeBin = join(engine, 'node.exe');
  if (!existsSync(nodeBin)) throw new Error(`no node.exe in ${engine}`);
  const pkg = JSON.parse(readFileSync(join(source, 'package.json'), 'utf8'));

  // Dev dependencies (the test copy only; electron's own binary is needed by the engine-shim resolver test).
  npm(['ci', '--no-audit', '--no-fund'], { cwd: source });

  // Studio's own test command, on the bundled node. GITHUB_ACTIONS makes Studio's tests treat the tree as a source-only
  // checkout and skip the checks of the built helpers; this tree has them, so they are checked.
  const env = { ...process.env };
  delete env.GITHUB_ACTIONS;
  const args = testArgs(pkg.scripts?.test ?? '');
  for (const s of CI_SKIPS) log(`skipped by name: "${s.name}": ${s.reason}`);
  args.unshift(...skipArgs(CI_SKIPS));
  log(`Studio tests: ${relative(process.cwd(), nodeBin)} ${args.join(' ')}`);
  run(nodeBin, args, { cwd: source, env });

  const native = checkNativeModules(engine);
  for (const f of native.failures) console.error(`engine: native module ${f.module} does not load: ${f.error}`);
  if (!native.ok) throw new Error('native modules failed to load');
  log('native modules load: koffi, node-hid, uiohook-napi, onnxruntime-node');

  const ws = spawnSync(join(engine, 'app', 'src', 'voice', 'whisper', 'whisper-server.exe'), ['--help'], { encoding: 'utf8', timeout: 30000, windowsHide: true });
  if (ws.status !== 0 || !/usage:/.test(`${ws.stdout}${ws.stderr}`)) throw new Error(`whisper-server.exe --help failed: ${ws.error?.message ?? `exit ${ws.status}`}`);
  log('whisper-server.exe starts and loads its DLLs');
}

let opts;
try { opts = parseArgs(process.argv.slice(2)); } catch (e) { console.error(`engine: ${e.message}`); process.exit(1); }
try {
  if (opts.test) test(opts); else await build(opts);
} catch (e) {
  console.error(`engine: ${e.message}`);
  process.exit(2);
}
