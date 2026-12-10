#!/usr/bin/env node
// Builds the release tree: official OBS zip + our own built files overlaid on top.
//   node certifried/build/package.mjs --official-zip <zip> --expected-sha256 <hex> --build <install dir> --out out/package
// Exit codes: 0 ok, 2 any failure (digest mismatch, plan errors, missing GPU priority), 1 usage error.
import { readdirSync, readFileSync, writeFileSync, mkdirSync, copyFileSync, rmSync, existsSync } from 'node:fs';
import { join, dirname, basename } from 'node:path';
import { fileURLToPath } from 'node:url';
import { spawnSync } from 'node:child_process';
import { planOverlay, hasGpuPriority, sha256File } from './package-lib.mjs';
import { computeVersion, gitVersionInfo } from './version.mjs';

const here = dirname(fileURLToPath(import.meta.url));
const readJson = (f) => JSON.parse(readFileSync(join(here, f), 'utf8'));

function parseArgs(argv) {
  const opts = {};
  const names = ['official-zip', 'expected-sha256', 'build', 'out'];
  for (let i = 0; i < argv.length; i++) {
    const n = argv[i].replace(/^--/, '');
    if (!argv[i].startsWith('--') || !names.includes(n)) throw new Error(`unknown argument: ${argv[i]}`);
    const v = argv[++i];
    if (v === undefined) throw new Error(`${argv[i - 1]} needs a value`);
    opts[n] = v;
  }
  for (const n of names) if (!opts[n]) throw new Error(`missing --${n}`);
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

async function main() {
  let opts;
  try { opts = parseArgs(process.argv.slice(2)); } catch (e) { console.error(`package: ${e.message}`); process.exit(1); }
  const expected = opts['expected-sha256'].toLowerCase();

  // 1. Verify the digest BEFORE touching the archive.
  const actual = await sha256File(opts['official-zip']);
  if (actual !== expected) {
    console.error(`package: sha256 mismatch for ${opts['official-zip']}\n  expected: ${expected}\n  actual:   ${actual}`);
    process.exit(2);
  }

  // 2. Extract the official zip (bsdtar ships with Windows).
  const out = opts.out;
  if (existsSync(out)) rmSync(out, { recursive: true, force: true });
  mkdirSync(out, { recursive: true });
  const tar = process.platform === 'win32' ? join(process.env.SystemRoot ?? 'C:\\Windows', 'System32', 'tar.exe') : 'tar';
  const x = spawnSync(tar, ['-xf', opts['official-zip'], '-C', out], { stdio: 'inherit' });
  if (x.status !== 0) throw new Error('extracting the official zip failed');

  // 3. Plan and apply the overlay.
  const officialFiles = listFiles(out);
  const builtFiles = listFiles(opts.build);
  const plan = planOverlay(officialFiles, builtFiles, readJson('ours.json'), readJson('official-required.json'));
  if (plan.errors.length) throw new Error(`overlay plan has errors:\n  ${plan.errors.join('\n  ')}`);
  for (const p of plan.removed) rmSync(join(out, p), { force: true });
  // Official files covered by an add pattern are replaced wholesale, not mixed with ours.
  const keep = new Set(plan.fromOfficial);
  for (const p of officialFiles) if (!keep.has(p) && !plan.removed.includes(p)) rmSync(join(out, p), { force: true });
  for (const p of plan.fromBuild) {
    mkdirSync(dirname(join(out, p)), { recursive: true });
    copyFileSync(join(opts.build, p), join(out, p));
  }

  // 4. The GPU-priority DLL must be the official one.
  const d3d = join(out, 'bin/64bit/libobs-d3d11.dll');
  if (!hasGpuPriority(readFileSync(d3d))) throw new Error('packaged libobs-d3d11.dll lacks GPU priority support');

  // 5. Manifest.
  const info = gitVersionInfo();
  const files = {};
  for (const p of plan.fromOfficial) files[p] = 'official';
  for (const p of plan.fromBuild) files[p] = 'ours';
  const manifest = {
    version: computeVersion(info),
    upstream: info.upstreamTag,
    official: { zip: basename(opts['official-zip']), sha256: actual },
    files,
  };
  writeFileSync(join(out, 'certifried-manifest.json'), JSON.stringify(manifest, null, 2) + '\n');
  console.log(`package: ${manifest.version}: ${plan.fromOfficial.length} official, ${plan.fromBuild.length} ours, ${plan.removed.length} removed`);
}

main().catch((e) => { console.error(`package: ${e.message}`); process.exit(2); });
