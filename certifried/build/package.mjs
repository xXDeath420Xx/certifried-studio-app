#!/usr/bin/env node
// Builds the release tree: official OBS zip + our own built files overlaid on top.
//   node certifried/build/package.mjs --official-zip <zip> --expected-sha256 <hex> --build <install dir> [--engine <studio-engine dir>] [--veyra <veyra-headless dir>] --out out/package
// --engine <dir> adds a built studio-engine folder (certifried/build/engine.mjs) as studio-engine/** (plan Task 2.5).
// --veyra <dir> adds the veyra-headless folder engine.mjs makes from veyra-pin.json as veyra-headless/** (plan Task 5.3).
// The wake listener (wake-to-open Task 6b) comes from --build: certifried-wake.exe, sherpa-onnx-c-api.dll, onnxruntime.dll,
// wake-model/ and wake-licenses/ in its own folder bin/64bit/wake (certifried/wake/CMakeLists.txt installs them; ruling
// R17: none of them next to certifried-studio.exe). Each is checked against certifried/wake/sherpa-pin.json (bpe.vocab
// against its bpeVocab digest), the folder must hold exactly those files (and the .pdb), and bin/64bit none of them.
// Test-only: --wake-pin <file> checks against another pin (made-up files in the tests); never use it for a release.
// Test-only alternative: --official-dir <dir> uses an already-extracted tree and SKIPS the digest check.
// Never use it for a real release; --official-zip always verifies the digest first.
// The tree is assembled in <out>.tmp-<pid> and renamed to <out> only on full success.
// Exit codes: 0 ok, 2 any failure (digest mismatch, unsafe --out, plan errors, missing GPU priority, wake files), 1 usage error.
import { readdirSync, readFileSync, writeFileSync, mkdirSync, copyFileSync, rmSync, existsSync, cpSync, renameSync } from 'node:fs';
import { join, dirname, basename, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { spawnSync } from 'node:child_process';
import { planOverlay, hasGpuPriority, sha256File, checkOutDir, OUT_MARKER, wakeExpectedFiles, checkWakeFiles } from './package-lib.mjs';
import { computeVersion, gitVersionInfo } from './version.mjs';

const here = dirname(fileURLToPath(import.meta.url));
const repoRoot = resolve(here, '../..');
const readJson = (f) => JSON.parse(readFileSync(join(here, f), 'utf8'));

function parseArgs(argv) {
  const opts = {};
  const names = ['official-zip', 'official-dir', 'expected-sha256', 'build', 'engine', 'veyra', 'wake-pin', 'out'];
  for (let i = 0; i < argv.length; i++) {
    const n = argv[i].replace(/^--/, '');
    if (!argv[i].startsWith('--') || !names.includes(n)) throw new Error(`unknown argument: ${argv[i]}`);
    const v = argv[++i];
    if (v === undefined) throw new Error(`${argv[i - 1]} needs a value`);
    opts[n] = v;
  }
  if (opts.build === undefined || opts.out === undefined) throw new Error('missing --build or --out');
  if (!!opts['official-zip'] === !!opts['official-dir']) throw new Error('give exactly one of --official-zip, --official-dir');
  if (opts['official-zip'] && !opts['expected-sha256']) throw new Error('--official-zip requires --expected-sha256');
  return opts;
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

const dirState = (d) => {
  if (!existsSync(d)) return { exists: false, nonEmpty: false, hasMarker: false };
  const names = readdirSync(d);
  return { exists: true, nonEmpty: names.length > 0, hasMarker: names.includes(OUT_MARKER) };
};

async function main() {
  let opts;
  try { opts = parseArgs(process.argv.slice(2)); } catch (e) { console.error(`package: ${e.message}`); process.exit(1); }
  const source = opts['official-zip'] ?? opts['official-dir'];

  // 0. Refuse unsafe --out before anything else (never delete with unset or unsafe paths).
  const bad = checkOutDir(opts.out, { cwd: process.cwd(), 'the repo root': repoRoot, '--build': opts.build, '--engine': opts.engine, '--veyra': opts.veyra, 'the official source': source }, opts.out.trim() === '' ? {} : dirState(resolve(opts.out)));
  if (bad) { console.error(`package: ${bad}`); process.exit(2); }
  const out = resolve(opts.out);
  const tmp = `${out}.tmp-${process.pid}`;

  // 1. Verify the digest BEFORE touching the archive.
  let actual = null;
  if (opts['official-zip']) {
    actual = await sha256File(opts['official-zip']);
    const expected = opts['expected-sha256'].toLowerCase();
    if (actual !== expected) {
      console.error(`package: sha256 mismatch for ${opts['official-zip']}\n  expected: ${expected}\n  actual:   ${actual}`);
      process.exit(2);
    }
  }

  if (existsSync(tmp)) throw new Error(`temp dir already exists: ${tmp}`);
  try {
    // 2. Extract the official zip (bsdtar ships with Windows) into the temp dir.
    mkdirSync(tmp, { recursive: true });
    if (opts['official-zip']) {
      const tar = process.platform === 'win32' ? join(process.env.SystemRoot ?? 'C:\\Windows', 'System32', 'tar.exe') : 'tar';
      const x = spawnSync(tar, ['-xf', opts['official-zip'], '-C', tmp], { stdio: 'inherit' });
      if (x.status !== 0) throw new Error('extracting the official zip failed');
    } else cpSync(opts['official-dir'], tmp, { recursive: true });

    // 3. Plan and apply the overlay.
    const officialFiles = listFiles(tmp);
    // Package path -> file to copy: the build, plus the engine folder under studio-engine/ and Veyra under veyra-headless/.
    const sources = new Map(listFiles(opts.build).map((p) => [p, join(opts.build, p)]));
    for (const [opt, prefix] of [['engine', 'studio-engine'], ['veyra', 'veyra-headless']]) {
      if (!opts[opt]) continue;
      for (const p of listFiles(opts[opt])) {
        const k = `${prefix}/${p}`;
        if (sources.has(k)) throw new Error(`${k} is in both --build and --${opt}`);
        sources.set(k, join(opts[opt], p));
      }
    }
    const builtFiles = [...sources.keys()];
    const plan = planOverlay(officialFiles, builtFiles, readJson('ours.json'), readJson('official-required.json'));
    if (plan.errors.length) throw new Error(`overlay plan has errors:\n  ${plan.errors.join('\n  ')}`);
    // Removed files and official files covered by an add pattern (replaced wholesale) both go.
    const keep = new Set(plan.fromOfficial);
    for (const p of officialFiles) if (!keep.has(p)) rmSync(join(tmp, p), { force: true });
    for (const p of plan.fromBuild) {
      mkdirSync(dirname(join(tmp, p)), { recursive: true });
      copyFileSync(sources.get(p), join(tmp, p));
    }

    // 4. The GPU-priority DLL must be the official one.
    if (!hasGpuPriority(readFileSync(join(tmp, 'bin/64bit/libobs-d3d11.dll')))) throw new Error('packaged libobs-d3d11.dll lacks GPU priority support');

    // 4b. The wake listener's files in bin/64bit/wake: the pinned DLLs and model files, the committed bpe.vocab, the
    // licences, nothing else there, and none of them in bin/64bit next to certifried-studio.exe.
    const wakePin = JSON.parse(readFileSync(opts['wake-pin'] ?? join(repoRoot, 'certifried/wake/sherpa-pin.json'), 'utf8'));
    const packaged = [...plan.fromOfficial, ...plan.fromBuild];
    const present = new Set(packaged);
    const digests = {};
    for (const [p, sha] of wakeExpectedFiles(wakePin)) if (sha && present.has(p)) digests[p] = await sha256File(join(tmp, p));
    const wakeErrors = checkWakeFiles(packaged, digests, wakePin);
    if (wakeErrors.length) throw new Error(`wake listener files are wrong:\n  ${wakeErrors.join('\n  ')}`);

    // 5. Manifest and marker.
    const info = gitVersionInfo(repoRoot);
    const files = {};
    for (const p of plan.fromOfficial) files[p] = 'official';
    for (const p of plan.fromBuild) files[p] = 'ours';
    const manifest = {
      version: computeVersion(info),
      upstream: info.upstreamTag,
      official: { zip: opts['official-zip'] ? basename(opts['official-zip']) : null, sha256: actual },
      files,
    };
    writeFileSync(join(tmp, 'certifried-manifest.json'), JSON.stringify(manifest, null, 2) + '\n');
    writeFileSync(join(tmp, OUT_MARKER), 'created by certifried/build/package.mjs\n');

    // 6. Swap in. The guard above already approved replacing a marked or empty out.
    if (existsSync(out)) rmSync(out, { recursive: true, force: true });
    renameSync(tmp, out);
    console.log(`package: ${manifest.version}: ${plan.fromOfficial.length} official, ${plan.fromBuild.length} ours, ${plan.removed.length} removed`);
  } catch (e) {
    rmSync(tmp, { recursive: true, force: true });
    throw e;
  }
}

main().catch((e) => { console.error(`package: ${e.message}`); process.exit(2); });
