#!/usr/bin/env node
// Makes the whisper.cpp mirror the engine build fetches (ruling R17). Run by hand, only when Studio's whisper.cpp files
// change; the build itself (engine.mjs) never touches the Studio download site or an Electron Studio build.
//
//   node certifried/build/whisper-mirror.mjs --electron <CertiFried-Studio-Portable-<v>.exe> --sha256 <its sha256>
//                                            --studio-version <v> --out <dir>
//
// Takes resources/app.asar.unpacked/src/voice/whisper out of a published Electron Studio build (an electron-builder NSIS
// exe holding app-64.7z; 7-Zip, or SEVEN_ZIP), exactly as that build ships it, and writes <out>/whisper-cpp-studio-<v>.tar.gz
// (flatTarGz: the same files give the same bytes). Prints the archive's sha256, the release tag to put it on
// (engine-deps-whisper-<first 12 hex of the sha256>) and the whisper-pin.json to commit. Publishing it (PATCHES.md,
// "Engine dependencies"):
//   gh release create engine-deps-whisper-<sha12> <archive> --prerelease --latest=false --target <commit> \
//     --title "Engine dependency: whisper.cpp from Studio <v> (not an app release)" --notes "..."
// Exit codes: 0 ok, 1 usage error, 2 any failure.
import { readFileSync, writeFileSync, mkdirSync, mkdtempSync, rmSync, existsSync, readdirSync, statSync } from 'node:fs';
import { join, resolve, basename } from 'node:path';
import { tmpdir } from 'node:os';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { flatTarGz, readFlatTarGz, verifySha256 } from './engine-lib.mjs';

const FROM = 'resources\\app.asar.unpacked\\src\\voice\\whisper';
const log = (s) => console.log(`whisper-mirror: ${s}`);

function parseArgs(argv) {
  const names = ['electron', 'sha256', 'studio-version', 'out'];
  const o = {};
  for (let i = 0; i < argv.length; i++) {
    const n = argv[i].replace(/^--/, '');
    if (!argv[i].startsWith('--') || !names.includes(n) || argv[i + 1] === undefined) throw new Error(`bad argument: ${argv[i]}`);
    o[n] = argv[++i];
  }
  for (const n of names) if (!o[n]) throw new Error(`usage: whisper-mirror.mjs ${names.map((x) => `--${x} <...>`).join(' ')}`);
  if (!/^\d+\.\d+\.\d+$/.test(o['studio-version'])) throw new Error(`bad --studio-version ${o['studio-version']}`);
  return o;
}

function sevenZip() {
  const c = [process.env.SEVEN_ZIP, join(process.env.ProgramFiles ?? 'C:\\Program Files', '7-Zip', '7z.exe')].filter(Boolean);
  const found = c.find((p) => existsSync(p));
  if (!found) throw new Error('7-Zip (7z.exe) not found; set SEVEN_ZIP');
  return found;
}

function run(cmd, args) {
  const r = spawnSync(cmd, args, { stdio: 'inherit', windowsHide: true });
  if (r.error || r.status !== 0) throw new Error(`${basename(cmd)} ${args[0]} failed: ${r.error?.message ?? `exit ${r.status}`}`);
}

async function main(o) {
  const exe = resolve(o.electron);
  await verifySha256(exe, o.sha256);
  const work = mkdtempSync(join(tmpdir(), 'cf-whisper-mirror-'));
  try {
    const z = sevenZip();
    run(z, ['e', '-y', '-bso0', `-o${join(work, 'x1')}`, exe, '$PLUGINSDIR\\app-64.7z']);
    run(z, ['x', '-y', '-bso0', `-o${join(work, 'x2')}`, join(work, 'x1', 'app-64.7z'), FROM]);
    const dir = join(work, 'x2', FROM);
    const entries = existsSync(dir) ? readdirSync(dir, { withFileTypes: true }) : [];
    const folders = entries.filter((e) => !e.isFile()).map((e) => e.name);
    if (folders.length) throw new Error(`${FROM} has more than files: ${folders.join(', ')}`);
    const files = entries.map((e) => ({ name: e.name, data: readFileSync(join(dir, e.name)) }));
    if (!files.some((f) => f.name === 'whisper-server.exe')) throw new Error(`no whisper-server.exe in ${FROM}`);
    const tgz = flatTarGz(files);
    // The archive reads back to exactly these files.
    const back = readFlatTarGz(tgz);
    if (back.length !== files.length || !files.every((f) => back.find((b) => b.name === f.name)?.data.equals(f.data))) {
      throw new Error('the archive does not read back to the same files');
    }
    mkdirSync(resolve(o.out), { recursive: true });
    const name = `whisper-cpp-studio-${o['studio-version']}.tar.gz`;
    const file = join(resolve(o.out), name);
    writeFileSync(file, tgz);
    const sha = createHash('sha256').update(tgz).digest('hex');
    for (const f of files) log(`${f.name} ${f.data.length} ${createHash('sha256').update(f.data).digest('hex')}`);
    log(`${file}: ${files.length} files, ${statSync(file).size} bytes, sha256 ${sha}`);
    log(`release tag: engine-deps-whisper-${sha.slice(0, 12)}`);
    console.log(JSON.stringify({
      studioVersion: o['studio-version'],
      url: `https://github.com/<owner>/<repo>/releases/download/engine-deps-whisper-${sha.slice(0, 12)}/${name}`,
      sha256: sha,
      to: 'src/voice/whisper',
      origin: `${basename(exe)} (sha256 ${o.sha256}), ${FROM.replace(/\\/g, '/')}`,
    }, null, 2));
  } finally {
    rmSync(work, { recursive: true, force: true });
  }
}

let opts;
try { opts = parseArgs(process.argv.slice(2)); } catch (e) { console.error(`whisper-mirror: ${e.message}`); process.exit(1); }
main(opts).catch((e) => { console.error(`whisper-mirror: ${e.message}`); process.exit(2); });
