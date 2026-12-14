#!/usr/bin/env node
// Builds studio-engine: CertiFried Studio's code (pinned public commit) on a verified portable Node 22 (plan Task 2.5).
//
//   node certifried/build/engine.mjs --out out/engine [--cache <dir>]
//     out/engine/studio-engine/  node.exe + app/ (package.json, src/, assets/, production node_modules) + the Stream Deck
//                                and Loupedeck plugin files (streamdeck/, loupedeck/); package.mjs --engine installs it
//                                as <app>\studio-engine\
//     out/engine/source/         the pinned desktop/studio tree with the same helper programs; Studio's tests run here
//   node certifried/build/engine.mjs --test --engine <studio-engine dir> --source out/engine/source
//     first checks the shipped tree with <engine>\node.exe (cwd <engine>\app): every production dependency loads, every
//     static require reachable from engine-main.js and main.js resolves, the native modules load, whisper-server starts,
//     no Electron package or electron.exe, the two plugin files are there; then installs Studio's dev dependencies in
//     the source copy only and runs Studio's own `npm test` command with <engine>\node.exe (CI_SKIPS: one
//     runner-dependent test, by file and name).
//
// Where each part comes from (certifried/engine/*.json; the report of Task 2.5 explains the choices):
//   Studio code     codeload.github.com tarball of studio-pin.json's commit; only <path>/** is extracted, and the
//                   tarball's commit id must equal the pin.
//   Node            nodejs.org/dist/v<version>/win-x64/node.exe; its digest must equal node-pin.json and the
//                   "win-x64/node.exe" line of that release's SHASUMS256.txt.
//   C# helpers      govee-ble-helper.exe, heart-ble-helper.exe, input-helper.exe: compiled from the pinned sources by
//                   Studio's own scripts/build-ble-helper.ps1 and scripts/build-input-helper.ps1 (csc, as Studio does).
//   whisper.cpp     src/voice/whisper (whisper-server.exe and its DLLs): Studio keeps these binaries in its private
//                   repository, not in the public mirror. Ruling R17: they come from the app repo's own engine-deps-*
//                   release asset named in whisper-pin.json (a flat .tar.gz, digest checked), which whisper-mirror.mjs made
//                   from the files a published Electron Studio build ships. The build needs neither the Studio download
//                   site nor that build. silero_vad.onnx is in the mirror.
//   plugins         Ruling R18: streamdeck/com.certifried.studio.streamDeckPlugin and loupedeck/CertiFried.lplug4 (Studio's
//                   extraResources; main.js finds them under process.resourcesPath = <app>\studio-engine): built from
//                   desktop/streamdeck-plugin and desktop/loupedeck-plugin of the same pinned commit as their own "pack"
//                   scripts do (engine-lib.mjs pluginSources), after the lockfile check and `npm ci --ignore-scripts`.
//   node_modules    `npm ci --omit=dev --ignore-scripts` after every lockfile entry is checked to have an integrity
//                   and a registry.npmjs.org source; the native modules must then load with the bundled node (a module
//                   that does not is rebuilt alone with `npm rebuild <pkg>`, logged; none needs it at Studio 0.2.32).
//                   Then electron-updater and the packages only it needs are removed, and the "!..." patterns of
//                   Studio's package.json build.files are applied (as electron-builder does).
//
// Veyra (plan Task 5.3; owner decision Q5): out/engine/veyra-headless/ (package.mjs --veyra installs it as
// <app>\veyra-headless\) holds only what the fork build named in veyra-pin.json needs to run headless:
//   veyra-headless.exe     the fork's headless engine (GPL-3.0, a separate program)
//   *.dll                  the DLLs it links that are in the build next to it, found with `dumpbin /dependents` on the exe
//                          and then on every such DLL (API sets ignored); they must not be Qt, NVIDIA (NGX/DLSS),
//                          FidelityFX or XeSS runtimes (veyra-lib.mjs forbiddenRuntime), and nothing may link Qt
//   shaders/**/*.dxil      its compiled shaders (RuntimePaths.cpp looks for shaders\ next to the exe)
//   LICENSE, THIRD_PARTY_NOTICES.md, licenses/**, BUILD-INFO.json, and SOURCE.txt (written here: fork, commit, build)
// The zip comes from the fork's release (tag pin) or its CI artifact (run pin, needs GH_TOKEN; `gh auth token` locally)
// and must have the pin's sha256 before anything in it is used; any mismatch stops the build.
//   node certifried/build/engine.mjs --test --veyra <veyra-headless dir>
//     checks the shipped folder: nothing forbidden, and the exe starts with only its own folder and System32 to load DLLs
//     from (no arguments: it answers its ready line {"ready":false,...} and exits with 2 before doing anything).
// --only studio|veyra builds one part (local runs).
//
// --cache <dir> keeps the Node, Studio and Veyra downloads by digest between local runs.
// Exit codes: 0 ok, 1 usage error, 2 any failure.
import {
  readFileSync, writeFileSync, mkdirSync, copyFileSync, rmSync, existsSync, readdirSync, renameSync, statSync, createWriteStream,
} from 'node:fs';
import { join, dirname, resolve, relative } from 'node:path';
import { tmpdir } from 'node:os';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { spawnSync } from 'node:child_process';
import { Readable } from 'node:stream';
import { pipeline } from 'node:stream/promises';
import { checkOutDir, OUT_MARKER, sha256File } from './package-lib.mjs';
import {
  parseStudioPin, parseNodePin, parseWhisperPin, extractStudio, verifySha256, shasumFor, checkNativeModules,
  unneededPackages, studioExcludes, isExcluded, testArgs, CI_SKIPS, NATIVE_MODULES, lockProblems, forbiddenPaths, testRuns, cleanEnv,
  readFlatTarGz, zipNames, pluginSources, packageBin,
} from './engine-lib.mjs';
import {
  parseVeyraPin, parseDependents, dllClosure, veyraShipList, forbiddenRuntime, fetchVeyraZip, extractZip, VEYRA_EXE,
} from './veyra-lib.mjs';

const here = dirname(fileURLToPath(import.meta.url));
const repoRoot = resolve(here, '../..');
const pinJson = (f) => JSON.parse(readFileSync(join(repoRoot, 'certifried', 'engine', f), 'utf8'));
const log = (s) => console.log(`engine: ${s}`);

// Dependencies of Studio's package.json that the engine does not ship (removed after npm ci).
const DROPPED = ['electron-updater'];
// Requires reachable from main.js / engine-main.js that are legitimately absent from the engine tree, per file.
const SHIM = "engine-main installs a resolver that answers require('electron') with src/engine/electron-shim.js";
const REQUIRE_ALLOW = [
  { from: 'src/engine/engine-main.js', spec: 'electron', reason: SHIM },
  { from: 'src/engine/electron-shim.js', spec: 'electron', reason: SHIM },
  { from: 'src/main/main.js', spec: 'electron', reason: SHIM },
  { from: 'src/main/updater.js', spec: 'electron-updater', reason: 'required lazily, only outside the app (isApp(env), Task 2.1); not shipped' },
  { from: 'src/main/main.js', spec: './dev-capture', reason: "only when !app.isPackaged plus dev env vars; the shim reports isPackaged true, and Studio's build.files excludes it" },
];
const ENTRIES = ['src/engine/engine-main.js', 'src/main/main.js'];
// What the engine must contain besides node.exe (app-relative).
const REQUIRED = [
  'package.json', 'src/engine/engine-main.js', 'src/main/main.js',
  'src/voice/whisper/whisper-server.exe', 'src/voice/whisper/whisper.dll', 'src/voice/whisper/ggml.dll', 'src/voice/whisper/ggml-base.dll',
  'src/voice/silero_vad.onnx', 'src/ble/govee-ble-helper.exe', 'src/ble/heart-ble-helper.exe', 'src/input/input-helper.exe',
];

function parseArgs(argv) {
  const opts = { test: false };
  const names = ['out', 'cache', 'engine', 'source', 'veyra', 'only'];
  for (let i = 0; i < argv.length; i++) {
    if (argv[i] === '--test') { opts.test = true; continue; }
    const n = argv[i].replace(/^--/, '');
    if (!argv[i].startsWith('--') || !names.includes(n)) throw new Error(`unknown argument: ${argv[i]}`);
    const v = argv[++i];
    if (v === undefined) throw new Error(`${argv[i - 1]} needs a value`);
    opts[n] = v;
  }
  const usage = 'usage: engine.mjs --out <dir> [--cache <dir>] [--only studio|veyra]  |  '
    + 'engine.mjs --test [--engine <studio-engine dir> --source <dir>] [--veyra <veyra-headless dir>]';
  if (opts.only !== undefined && !['studio', 'veyra'].includes(opts.only)) throw new Error(usage);
  const bad = opts.test
    ? opts.out || opts.cache || opts.only || !!opts.engine !== !!opts.source || !(opts.engine || opts.veyra)
    : !opts.out || opts.engine || opts.source || opts.veyra;
  if (bad) throw new Error(usage);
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

// whisper.cpp files from the app repo's engine-deps release (R17): a flat .tar.gz, digest checked, into source\<pin.to>.
async function addWhisper(pin, source, dl) {
  const files = readFlatTarGz(readFileSync(await fetchVerified(pin.url, pin.sha256, dl)));
  if (!files.some((f) => f.name === 'whisper-server.exe')) throw new Error(`whisper-server.exe is not in ${pin.url}`);
  const to = join(source, ...pin.to.split('/'));
  for (const f of files) {
    const dest = join(to, f.name);
    if (existsSync(dest)) {
      // A file the public tree already has (the licence) must be the same file: proves the files match the pin.
      if (!readFileSync(dest).equals(f.data)) throw new Error(`${pin.to}/${f.name} in ${pin.url} differs from the pinned source`);
      continue;
    }
    mkdirSync(to, { recursive: true });
    writeFileSync(dest, f.data);
  }
  log(`whisper.cpp: ${files.length} files of Electron Studio ${pin.studioVersion} (${pin.url})`);
}

// The Stream Deck and Loupedeck plugin files (R18), built from the pinned tarball's plugin folders into engine\<ship>.
function buildPlugins(tgz, studioPath, work, engine) {
  for (const p of pluginSources(studioPath)) {
    const dir = join(work, 'plugins', p.path.split('/').pop());
    const got = extractStudio(tgz, p.path, dir);
    if (!got.files) throw new Error(`${p.path} is not in the pinned Studio commit`);
    checkLock(dir);
    npm(['ci', '--ignore-scripts', '--no-audit', '--no-fund'], { cwd: dir });
    for (const step of p.steps) {
      const args = step.node ? [join(dir, step.node)] : [packageBin(dir, ...step.bin), ...step.args];
      run(process.execPath, args, { cwd: dir });
    }
    const out = join(dir, ...p.output.split('/'));
    if (!existsSync(out)) throw new Error(`${p.name}: ${p.output} was not made`);
    const names = zipNames(readFileSync(out));
    const missing = p.mustContain.filter((n) => !names.includes(n));
    if (missing.length) throw new Error(`${p.name}: ${p.output} has no ${missing.join(', ')}`);
    const dest = join(engine, ...p.ship.split('/'));
    mkdirSync(dirname(dest), { recursive: true });
    copyFileSync(out, dest);
    log(`${p.name}: ${p.ship} (${statSync(dest).size} bytes, ${names.length} entries) from ${p.path}`);
  }
}

// Both plugin files are in the engine tree and are zips with the entries their apps need (R18).
function checkPlugins(engine, studioPath) {
  for (const p of pluginSources(studioPath)) {
    const file = join(engine, ...p.ship.split('/'));
    if (!existsSync(file)) throw new Error(`the engine tree is missing ${p.ship}`);
    const names = zipNames(readFileSync(file));
    const missing = p.mustContain.filter((n) => !names.includes(n));
    if (missing.length) throw new Error(`${p.ship} has no ${missing.join(', ')}`);
  }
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

// Fails unless every lockfile entry has an integrity and a registry.npmjs.org source (checked before any npm ci).
function checkLock(dir) {
  const problems = lockProblems(JSON.parse(readFileSync(join(dir, 'package-lock.json'), 'utf8')));
  if (problems.length) throw new Error(`package-lock.json in ${dir}:\n  ${problems.join('\n  ')}`);
}

function assembleApp(source, engine) {
  const app = join(engine, 'app');
  const pkg = JSON.parse(readFileSync(join(source, 'package.json'), 'utf8'));
  const excludes = studioExcludes(pkg);
  mkdirSync(app, { recursive: true });
  for (const f of ['package.json', 'package-lock.json']) copyFileSync(join(source, f), join(app, f));
  for (const d of ['src', 'assets']) copyTree(join(source, d), join(app, d), d, excludes);

  checkLock(app);
  npm(['ci', '--omit=dev', '--ignore-scripts', '--no-audit', '--no-fund'], { cwd: app });
  // No install scripts ran. Each native module must load as installed; one that does not is rebuilt on its own.
  const first = checkNativeModules(engine);
  for (const f of first.failures) {
    log(`native module ${f.module} does not load without its install script (${f.error}); npm rebuild ${f.module}`);
    npm(['rebuild', f.module], { cwd: app });
  }
  const native = checkNativeModules(engine);
  if (!native.ok) throw new Error(`native modules do not load: ${native.failures.map((f) => `${f.module}: ${f.error}`).join('; ')}`);
  log(`native modules load as installed (--ignore-scripts)${first.ok ? '' : `, after rebuilding ${first.failures.map((f) => f.module).join(', ')}`}`);
  const lock = JSON.parse(readFileSync(join(app, 'package-lock.json'), 'utf8'));
  const drop = unneededPackages(lock, DROPPED).filter((k) => existsSync(join(app, k)));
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

  const present = forbiddenPaths(engine);
  if (present.length) throw new Error(`the engine tree must not contain ${present.join(', ')}`);
  const missing = REQUIRED.filter((f) => !existsSync(join(app, f)));
  if (missing.length) throw new Error(`the engine tree is missing ${missing.join(', ')}`);
}

// ── Veyra ───────────────────────────────────────────────────────────────────────────────────

// dumpbin.exe of the newest installed MSVC (Visual Studio's vswhere finds it).
function findDumpbin() {
  if (process.platform !== 'win32') throw new Error('the Veyra part needs Windows (dumpbin.exe)');
  const vswhere = join(process.env['ProgramFiles(x86)'] ?? 'C:\\Program Files (x86)', 'Microsoft Visual Studio', 'Installer', 'vswhere.exe');
  if (!existsSync(vswhere)) throw new Error(`vswhere.exe not found at ${vswhere} (Visual Studio is needed for dumpbin.exe)`);
  const r = spawnSync(vswhere, ['-latest', '-products', '*', '-find', 'VC\\Tools\\MSVC\\**\\bin\\Hostx64\\x64\\dumpbin.exe'], { encoding: 'utf8', windowsHide: true, timeout: 60000 });
  const found = (r.stdout ?? '').split(/\r?\n/).map((s) => s.trim()).filter((s) => s && existsSync(s)).sort();
  if (!found.length) throw new Error('dumpbin.exe not found (install the Visual Studio C++ tools)');
  return found[found.length - 1];
}

function dependentsOf(dumpbin, file) {
  const r = spawnSync(dumpbin, ['/nologo', '/dependents', file], { encoding: 'utf8', windowsHide: true, timeout: 60000, maxBuffer: 8 * 1024 * 1024 });
  if (r.status !== 0) throw new Error(`dumpbin /dependents ${file} failed: ${r.error?.message ?? `exit ${r.status}`}`);
  return parseDependents(r.stdout);
}

// A token for the GitHub API (only a run pin needs one): GH_TOKEN / GITHUB_TOKEN, else the local `gh` login. Never logged.
function githubToken() {
  const env = process.env.GH_TOKEN || process.env.GITHUB_TOKEN;
  if (env) return env;
  const r = spawnSync('gh', ['auth', 'token'], { encoding: 'utf8', windowsHide: true, timeout: 15000 });
  return r.status === 0 ? r.stdout.trim() : '';
}

async function buildVeyra(pin, dest, dl, work) {
  const got = await fetchVeyraZip(pin, { token: pin.runId ? githubToken() : undefined, cacheDir: dl, workDir: join(work, 'veyra-download'), log });
  const x = join(work, 'veyra-zip');
  extractZip(got.file, x);
  const top = readdirSync(x, { withFileTypes: true });
  if (top.length !== 1 || !top[0].isDirectory()) throw new Error(`${pin.asset} must hold exactly one folder; it holds ${top.map((e) => e.name).join(', ')}`);
  const root = join(x, top[0].name);
  const files = listFiles(root);
  const info = JSON.parse(readFileSync(join(root, 'BUILD-INFO.json'), 'utf8').replace(/^\uFEFF/, ''));
  if (typeof info.commit !== 'string' || !/^[0-9a-f]{40}$/.test(info.commit)) throw new Error(`${pin.asset}: BUILD-INFO.json has no commit`);
  if (got.commit && got.commit !== info.commit) throw new Error(`${pin.asset} says it was built from ${info.commit}, the run built ${got.commit}`);

  const dumpbin = findDumpbin();
  const closure = dllClosure(VEYRA_EXE, (f) => dependentsOf(dumpbin, join(root, f)), files.filter((f) => !f.includes('/')));
  const ship = veyraShipList(files, closure.ship);
  for (const f of ship) {
    mkdirSync(dirname(join(dest, f)), { recursive: true });
    copyFileSync(join(root, f), join(dest, f));
  }
  const build = pin.runId ? `https://github.com/${pin.repo}/actions/runs/${pin.runId}` : `https://github.com/${pin.repo}/releases/tag/${pin.tag}`;
  writeFileSync(join(dest, 'SOURCE.txt'), [
    `${VEYRA_EXE} is a modified build of Veyra, a separate program licensed under the GPL-3.0 (see LICENSE).`,
    'CertiFried Studio starts it to show Veyra\'s output; it is not part of CertiFried Studio\'s own code.',
    `Source code: https://github.com/${pin.repo}/tree/${info.commit}`,
    `Built by:    ${build}`,
    `Package:     ${pin.asset} (sha256 ${pin.sha256})`,
    'No NVIDIA (NGX, DLSS), AMD FidelityFX or Intel XeSS runtime is included.',
    '',
  ].join('\r\n'));
  rmSync(x, { recursive: true, force: true });
  log(`veyra-headless: ${pin.repo} ${pin.runId ? `run ${pin.runId}` : pin.tag}, commit ${info.commit}`);
  log(`veyra-headless: ${VEYRA_EXE} links from its folder: ${closure.ship.join(', ')}`);
  log(`veyra-headless: from Windows or the user's Veyra install (not shipped): ${closure.outside.join(', ')}`);
  log(`veyra-headless: ${ship.filter((f) => f.startsWith('shaders/')).length} shaders, ${ship.filter((f) => f.startsWith('licenses/')).length} licence files`);
}

// The packaged veyra-headless folder: nothing forbidden in it, and the exe loads with only its own folder and System32.
function testVeyra(dir) {
  const files = listFiles(dir);
  if (!files.includes(VEYRA_EXE)) throw new Error(`no ${VEYRA_EXE} in ${dir}`);
  for (const f of ['LICENSE', 'SOURCE.txt']) if (!files.includes(f)) throw new Error(`no ${f} in ${dir}`);
  for (const f of files) {
    const base = f.split('/').pop();
    const why = /\.(dll|exe|sys)$/i.test(base) ? forbiddenRuntime(base) : null;
    if (why) throw new Error(`${dir} contains ${f} (${why}), which the app must never ship`);
  }
  const work = join(tmpdir(), `cf-veyra-test-${process.pid}`);
  mkdirSync(work, { recursive: true });
  try {
    const sys = join(process.env.SystemRoot ?? 'C:\\Windows', 'System32');
    // No arguments: the exe answers {"ready":false,...} and exits with 2 before it opens or writes anything
    // (veyra-fork docs/HEADLESS.md). A missing DLL ends it with 0xC0000135 instead.
    const r = spawnSync(join(dir, VEYRA_EXE), [], { cwd: work, input: '', encoding: 'utf8', timeout: 30000, windowsHide: true, env: { SystemRoot: process.env.SystemRoot ?? 'C:\\Windows', PATH: sys } });
    const line = (r.stdout ?? '').trim().split(/\r?\n/)[0] ?? '';
    let ready = null;
    try { ready = JSON.parse(line); } catch { /* reported below */ }
    if (r.status !== 2 || !ready || ready.ready !== false) {
      const code = typeof r.status === 'number' ? `exit ${r.status} (0x${(r.status >>> 0).toString(16)})` : (r.error?.message ?? `signal ${r.signal}`);
      throw new Error(`${VEYRA_EXE} did not start and stop as expected: ${code}, stdout ${JSON.stringify(line.slice(0, 200))}`);
    }
    log(`${VEYRA_EXE} loads its DLLs (own folder and System32 only) and answers ${line}`);
  } finally {
    rmSync(work, { recursive: true, force: true });
  }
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
  const doStudio = opts.only !== 'veyra';
  const doVeyra = opts.only !== 'studio';
  const studio = doStudio ? parseStudioPin(pinJson('studio-pin.json')) : null;
  const node = doStudio ? parseNodePin(pinJson('node-pin.json')) : null;
  const whisper = doStudio ? parseWhisperPin(pinJson('whisper-pin.json')) : null;
  const veyra = doVeyra ? parseVeyraPin(pinJson('veyra-pin.json')) : null;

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
    mkdirSync(tmp, { recursive: true });
    if (doStudio) await buildStudio(studio, node, whisper, tmp, dl);
    if (doVeyra) await buildVeyra(veyra, join(tmp, 'veyra-headless'), dl, tmp);

    writeFileSync(join(tmp, OUT_MARKER), 'created by certifried/build/engine.mjs\n');
    if (!opts.cache) rmSync(dl, { recursive: true, force: true });
    if (existsSync(out)) rmSync(out, { recursive: true, force: true });
    renameSync(tmp, out);
    for (const part of [doStudio && 'studio-engine', doVeyra && 'veyra-headless'].filter(Boolean)) {
      const s = treeSize(join(out, part));
      log(`${part}: ${s.files} files, ${(s.bytes / 1048576).toFixed(1)} MiB; longest path ${part}/${s.longest} (${part.length + 1 + s.longest.length} chars)`);
    }
  } catch (e) {
    rmSync(tmp, { recursive: true, force: true });
    throw e;
  }
}

async function buildStudio(studio, node, whisper, tmp, dl) {
  const source = join(tmp, 'source');
  const engine = join(tmp, 'studio-engine');

  // 1. Studio source at the pinned commit.
  const url = `https://codeload.github.com/${studio.repo}/tar.gz/${studio.commit}`;
  log(`download ${url}`);
  const res = await fetch(url);
  if (!res.ok) throw new Error(`Studio tarball: HTTP ${res.status}`);
  const tgz = Buffer.from(await res.arrayBuffer());
  const got = extractStudio(tgz, studio.path, source);
  if (got.commit !== studio.commit) throw new Error(`the tarball is commit ${got.commit}, the pin is ${studio.commit}`);
  const version = JSON.parse(readFileSync(join(source, 'package.json'), 'utf8')).version;
  if (version !== whisper.studioVersion) throw new Error(`pinned Studio is ${version} but whisper-pin.json is for ${whisper.studioVersion}`);
  log(`Studio ${version}: ${got.files} files of ${studio.repo}@${studio.commit} ${studio.path}`);

  // 2. Helper programs, into the source tree (so the tests see exactly what ships).
  buildHelpers(source);
  await addWhisper(whisper, source, dl);

  // 3. Node and the production app.
  mkdirSync(engine, { recursive: true });
  await nodeExe(node, join(engine, 'node.exe'), dl);
  assembleApp(source, engine);
  buildPlugins(tgz, studio.path, tmp, engine);
  checkPlugins(engine, studio.path);
  rmSync(join(tmp, 'plugins'), { recursive: true, force: true });
}

// Runs a check from engine-lib.mjs under the bundled node (Node's own resolution, as the engine will run).
function underBundledNode(nodeBin, cwd, fn, args) {
  const lib = pathToFileURL(join(here, 'engine-lib.mjs')).href;
  const code = `import(${JSON.stringify(lib)}).then((m) => { const a = JSON.parse(process.env.CF_ENGINE_CHECK_ARGS); `
    + `process.stdout.write(JSON.stringify(m[${JSON.stringify(fn)}](...a))); }).catch((e) => { console.error(e); process.exit(3); });`;
  const r = spawnSync(nodeBin, ['--input-type=module', '-e', code], { cwd, encoding: 'utf8', windowsHide: true, timeout: 120000, env: { ...cleanEnv(), CF_ENGINE_CHECK_ARGS: JSON.stringify(args) } });
  if (r.status !== 0) throw new Error(`${fn} under the bundled node failed: ${r.error?.message ?? r.stderr}`);
  return JSON.parse(r.stdout);
}

// The shipped, pruned tree: every production dependency loads, and every static require reachable from
// engine-main.js and main.js resolves, all with the bundled node and cwd = studio-engine/app.
function checkShippedApp(engine, nodeBin) {
  const app = join(engine, 'app');
  const present = forbiddenPaths(engine);
  if (present.length) throw new Error(`the engine tree must not contain ${present.join(', ')}`);
  const pkg = JSON.parse(readFileSync(join(app, 'package.json'), 'utf8'));
  const deps = [...new Set([...Object.keys(pkg.dependencies ?? {}).filter((d) => !DROPPED.includes(d)), ...NATIVE_MODULES])];
  const loads = checkNativeModules(engine, { modules: deps });
  for (const f of loads.failures) console.error(`engine: dependency ${f.module} does not load: ${f.error}`);
  if (!loads.ok) throw new Error('production dependencies failed to load from the shipped tree');
  log(`production dependencies load with the bundled node: ${deps.join(', ')}`);

  const g = underBundledNode(nodeBin, app, 'requireGraph', [app, ENTRIES, REQUIRE_ALLOW]);
  for (const m of g.missing) console.error(`engine: ${m.from}: require('${m.spec}') ${m.error}`);
  if (g.missing.length) throw new Error('requires reachable from engine-main.js / main.js do not resolve');
  log(`${g.files} files reachable from ${ENTRIES.join(' and ')}: every require resolves inside studio-engine/app (packages: ${g.packages.join(', ')}; allowed absent: ${REQUIRE_ALLOW.map((a) => `${a.from} ${a.spec}`).join(', ')})`);
}

function test(opts) {
  if (opts.veyra) testVeyra(resolve(opts.veyra));
  if (opts.engine) testStudio(opts);
}

function testStudio(opts) {
  const engine = resolve(opts.engine);
  const source = resolve(opts.source);
  const nodeBin = join(engine, 'node.exe');
  if (!existsSync(nodeBin)) throw new Error(`no node.exe in ${engine}`);
  const pkg = JSON.parse(readFileSync(join(source, 'package.json'), 'utf8'));

  // 1. The shipped tree on its own, before anything is installed anywhere.
  checkShippedApp(engine, nodeBin);
  const native = checkNativeModules(engine);
  for (const f of native.failures) console.error(`engine: native module ${f.module} does not load: ${f.error}`);
  if (!native.ok) throw new Error('native modules failed to load');
  log(`native modules load: ${NATIVE_MODULES.join(', ')}`);
  const ws = spawnSync(join(engine, 'app', 'src', 'voice', 'whisper', 'whisper-server.exe'), ['--help'], { encoding: 'utf8', timeout: 30000, windowsHide: true });
  if (ws.status !== 0 || !/usage:/.test(`${ws.stdout}${ws.stderr}`)) throw new Error(`whisper-server.exe --help failed: ${ws.error?.message ?? `exit ${ws.status}`}`);
  log('whisper-server.exe starts and loads its DLLs');
  const studioPath = parseStudioPin(pinJson('studio-pin.json')).path;
  checkPlugins(engine, studioPath);
  log(`plugin files: ${pluginSources(studioPath).map((p) => p.ship).join(', ')}`);

  // 2. Dev dependencies (the test copy only; electron's own binary is needed by the engine-shim resolver test).
  checkLock(source);
  npm(['ci', '--no-audit', '--no-fund'], { cwd: source });

  // 3. Studio's own test command, on the bundled node. GITHUB_ACTIONS makes Studio's tests treat the tree as a
  // source-only checkout and skip the checks of the built helpers; this tree has them, so they are checked.
  const env = cleanEnv();
  delete env.GITHUB_ACTIONS;
  const files = listFiles(join(source, 'test')).map((f) => `test/${f}`);
  for (const s of CI_SKIPS) log(`skipped by name in ${s.file}: "${s.name}": ${s.reason}`);
  for (const args of testRuns(testArgs(pkg.scripts?.test ?? ''), files, CI_SKIPS)) {
    const shown = args.length > 8 ? [...args.slice(0, 4), `... (${args.length - 3} test files)`] : args;
    log(`Studio tests: ${relative(process.cwd(), nodeBin)} ${shown.join(' ')}`);
    run(nodeBin, args, { cwd: source, env });
  }
}

let opts;
try { opts = parseArgs(process.argv.slice(2)); } catch (e) { console.error(`engine: ${e.message}`); process.exit(1); }
try {
  if (opts.test) test(opts); else await build(opts);
} catch (e) {
  console.error(`engine: ${e.message}`);
  process.exit(2);
}
