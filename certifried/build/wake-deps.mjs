#!/usr/bin/env node
// Downloads and checks the wake listener's two build dependencies (certifried/wake/sherpa-pin.json): the sherpa-onnx
// library (headers, import library, DLLs) and the keyword-spotting model. Run before CMake configure; the configure is
// then given the output folder as -DCF_WAKE_DEPS_DIR (certifried/wake/cmake/sherpa-onnx.cmake).
//   node certifried/build/wake-deps.mjs --out out/wake-deps [--cache <dir>]
// Output:  <out>/sherpa-onnx/{include,lib}   <out>/model/<model files>   <out>/wake-deps.json (marks the folder as ours)
// Every archive and every file CMake or packaging uses is checked against the digests in the pin. The one network use
// is build time (the two URLs are listed in allowed-urls.json); nothing in the shipped app downloads anything.
// Exit codes: 0 ok, 1 usage, 2 failure (one line on stderr).
import { createWriteStream, existsSync, mkdirSync, readFileSync, readdirSync, renameSync, rmSync, writeFileSync, lstatSync } from 'node:fs';
import { Readable } from 'node:stream';
import { pipeline } from 'node:stream/promises';
import { spawnSync } from 'node:child_process';
import { dirname, join, resolve, relative } from 'node:path';
import { fileURLToPath } from 'node:url';
import { sha256File } from './package-lib.mjs';

const here = dirname(fileURLToPath(import.meta.url));
const HEX64 = /^[0-9a-f]{64}$/;
const MARKER = 'wake-deps.json';

function plainObject(o, what, keys) {
  if (o === null || typeof o !== 'object' || Array.isArray(o)) throw new Error(`${what}: not a JSON object`);
  const extra = Object.keys(o).filter((k) => !keys.includes(k));
  if (extra.length) throw new Error(`${what}: unknown key ${extra.join(', ')}`);
  for (const k of keys) if (!(k in o)) throw new Error(`${what}: missing ${k}`);
}

// A relative path with forward slashes, no empty, "." or ".." segments.
const safeRel = (p) => typeof p === 'string' && p !== '' && !p.startsWith('/') && !/^[A-Za-z]:/.test(p)
  && !p.includes('\\') && p.split('/').every((s) => s !== '' && s !== '.' && s !== '..');

const GITHUB_ASSET = /^https:\/\/github\.com\/k2-fsa\/sherpa-onnx\/releases\/download\/[A-Za-z0-9._-]+\/[A-Za-z0-9._-]+\.tar\.bz2$/;

function parseEntry(o, what, withVersion) {
  plainObject(o, what, withVersion ? ['version', 'url', 'sha256', 'dir', 'files'] : ['url', 'sha256', 'dir', 'files']);
  if (typeof o.url !== 'string' || !GITHUB_ASSET.test(o.url)) throw new Error(`${what}: url must be a k2-fsa/sherpa-onnx release .tar.bz2 on github.com, got ${o.url}`);
  if (!HEX64.test(o.sha256 ?? '')) throw new Error(`${what}: sha256 must be 64 lowercase hex characters`);
  if (!safeRel(o.dir) || o.dir.includes('/')) throw new Error(`${what}: bad dir ${o.dir}`);
  if (withVersion && !/^v\d+\.\d+\.\d+$/.test(o.version ?? '')) throw new Error(`${what}: bad version ${o.version}`);
  if (o.files === null || typeof o.files !== 'object' || Array.isArray(o.files) || !Object.keys(o.files).length) throw new Error(`${what}: files must be a non-empty object`);
  for (const [f, h] of Object.entries(o.files)) {
    if (!safeRel(f)) throw new Error(`${what}: bad file name ${f}`);
    if (!HEX64.test(h ?? '')) throw new Error(`${what}: sha256 of ${f} must be 64 lowercase hex characters`);
  }
  return o;
}

// certifried/wake/sherpa-pin.json
export function parseSherpaPin(o) {
  plainObject(o, 'sherpa pin', ['sherpaOnnx', 'model', 'bpeVocab', 'licenses']);
  parseEntry(o.sherpaOnnx, 'sherpa pin sherpaOnnx', true);
  parseEntry(o.model, 'sherpa pin model', false);
  plainObject(o.bpeVocab, 'sherpa pin bpeVocab', ['path', 'sha256', 'origin']);
  if (!safeRel(o.bpeVocab.path)) throw new Error(`sherpa pin bpeVocab: bad path ${o.bpeVocab.path}`);
  if (!HEX64.test(o.bpeVocab.sha256 ?? '')) throw new Error('sherpa pin bpeVocab: sha256 must be 64 lowercase hex characters');
  if (typeof o.bpeVocab.origin !== 'string' || !o.bpeVocab.origin) throw new Error('sherpa pin bpeVocab: origin must be a string');
  // Ruling R12: the committed licence texts shipped next to the listener (<dir>/<name>, plain names).
  plainObject(o.licenses, 'sherpa pin licenses', ['dir', 'origin', 'files']);
  if (!safeRel(o.licenses.dir)) throw new Error(`sherpa pin licenses: bad dir ${o.licenses.dir}`);
  if (typeof o.licenses.origin !== 'string' || !o.licenses.origin) throw new Error('sherpa pin licenses: origin must be a string');
  const lic = o.licenses.files;
  if (lic === null || typeof lic !== 'object' || Array.isArray(lic) || !Object.keys(lic).length) throw new Error('sherpa pin licenses: files must be a non-empty object');
  for (const [name, f] of Object.entries(lic)) {
    if (!safeRel(name) || name.includes('/')) throw new Error(`sherpa pin licenses: bad file name ${name}`);
    plainObject(f, `sherpa pin licenses ${name}`, ['sha256', 'url']);
    if (!HEX64.test(f.sha256 ?? '')) throw new Error(`sherpa pin licenses ${name}: sha256 must be 64 lowercase hex characters`);
    if (typeof f.url !== 'string' || !/^https:\/\/[^\s]+$/.test(f.url)) throw new Error(`sherpa pin licenses ${name}: url must be https`);
  }
  return o;
}

// Windows ships bsdtar as System32\tar.exe (it reads .tar.bz2). Git Bash's GNU tar would read "C:\..." as host:file.
export function tarCommand() {
  if (process.platform === 'win32') {
    const sys = join(process.env.SystemRoot || 'C:\\Windows', 'System32', 'tar.exe');
    if (existsSync(sys)) return sys;
  }
  return 'tar';
}

function runTar(args, cwd) {
  const r = spawnSync(tarCommand(), args, { cwd, encoding: 'utf8', windowsHide: true, maxBuffer: 64 * 1024 * 1024 });
  if (r.error) throw new Error(`tar could not start: ${r.error.message}`);
  if (r.status !== 0) throw new Error(`tar ${args.join(' ')} failed: exit ${r.status}: ${String(r.stderr).trim()}`);
  return r.stdout;
}

const unsafeName = (n) => !safeRel(n.replace(/\/$/, ''));

// Member names of an archive. Refuses an absolute path, a drive letter, a backslash or a ".." segment.
export function listArchive(archive) {
  const names = runTar(['-tf', archive], dirname(resolve(archive))).split(/\r?\n/).filter(Boolean);
  const bad = names.find(unsafeName);
  if (bad !== undefined) throw new Error(`unsafe path in archive ${archive}: ${bad}`);
  return names;
}

function noLinks(dir) {
  for (const e of readdirSync(dir, { withFileTypes: true })) {
    const p = join(dir, e.name);
    if (lstatSync(p).isSymbolicLink()) throw new Error(`unsafe link in archive: ${p}`);
    if (e.isDirectory()) noLinks(p);
  }
}

// Unpacks into an existing empty folder, after the member names were checked. No links are allowed in the result.
export function extractArchive(archive, destDir) {
  listArchive(archive);
  mkdirSync(destDir, { recursive: true });
  const dest = resolve(destDir);
  runTar(['-xf', relative(dest, resolve(archive))], dest);
  noLinks(dest);
}

// `files` is {relative path: sha256}. Names the first missing file, or any digest mismatch.
export async function checkFiles(dir, files) {
  for (const [rel, want] of Object.entries(files)) {
    const p = join(dir, ...rel.split('/'));
    if (!existsSync(p)) throw new Error(`missing file ${rel} in ${dir}`);
    const got = await sha256File(p);
    if (got !== want) throw new Error(`sha256 mismatch for ${rel}\n  expected: ${want}\n  actual:   ${got}`);
  }
}

async function checkArchive(path, entry, what) {
  const got = await sha256File(path);
  if (got !== entry.sha256) throw new Error(`sha256 mismatch for the ${what} archive ${entry.url}\n  expected: ${entry.sha256}\n  actual:   ${got}`);
}

// `getArchive(entry)` returns a local path to the entry's archive (a download in the CLI, a fixture in the tests).
// The archives are checked first, then unpacked into a work folder, every pinned file is checked, and only then are
// the results moved into <out>. A failed run leaves nothing but what was in <out> before.
export async function prepareDeps({ pin, out, getArchive, log = console.log }) {
  const dest = resolve(out);
  const existing = existsSync(dest) ? readdirSync(dest) : [];
  if (existing.length && !existing.includes(MARKER)) throw new Error(`refusing to use ${dest}: it is not empty and has no ${MARKER} marker`);
  const archives = {};
  for (const [key, entry] of [['sherpaOnnx', pin.sherpaOnnx], ['model', pin.model]]) {
    archives[key] = await getArchive(entry);
    await checkArchive(archives[key], entry, key);
  }
  mkdirSync(dest, { recursive: true });
  const work = join(dest, `.work-${process.pid}`);
  rmSync(work, { recursive: true, force: true });
  try {
    const staged = {};
    for (const [key, entry, name] of [['sherpaOnnx', pin.sherpaOnnx, 'sherpa-onnx'], ['model', pin.model, 'model']]) {
      const x = join(work, key);
      log(`unpack ${entry.url.split('/').pop()}`);
      extractArchive(archives[key], x);
      const top = join(x, entry.dir);
      if (!existsSync(top)) throw new Error(`the ${key} archive has no ${entry.dir} folder`);
      await checkFiles(top, entry.files);
      staged[name] = top;
    }
    for (const n of [MARKER, 'sherpa-onnx', 'model']) rmSync(join(dest, n), { recursive: true, force: true });
    renameSync(staged['sherpa-onnx'], join(dest, 'sherpa-onnx'));
    renameSync(staged.model, join(dest, 'model'));
    writeFileSync(join(dest, MARKER), JSON.stringify({ sherpaOnnx: pin.sherpaOnnx.version, model: pin.model.dir, bpeVocab: pin.bpeVocab.path }, null, 2) + '\n');
  } finally {
    rmSync(work, { recursive: true, force: true });
  }
  log(`wake deps ready: ${dest}`);
  return { out: dest };
}

// ── command line ─────────────────────────────────────────────────────────────────────────────

const USAGE = 'usage: wake-deps.mjs --out <dir> [--cache <dir>]';

function parseArgs(argv) {
  const opts = {};
  for (let i = 0; i < argv.length; i++) {
    const n = argv[i].replace(/^--/, '');
    if (!argv[i].startsWith('--') || !['out', 'cache'].includes(n)) throw new Error(USAGE);
    const v = argv[++i];
    if (v === undefined) throw new Error(USAGE);
    opts[n] = v;
  }
  if (!opts.out) throw new Error(USAGE);
  return opts;
}

async function download(url, dest) {
  const res = await fetch(url, { redirect: 'follow' });
  if (!res.ok || !res.body) throw new Error(`download failed: ${url}: HTTP ${res.status}`);
  mkdirSync(dirname(dest), { recursive: true });
  await pipeline(Readable.fromWeb(res.body), createWriteStream(dest));
}

async function main() {
  let opts;
  try { opts = parseArgs(process.argv.slice(2)); } catch (e) { console.error(e.message); process.exit(1); }
  try {
    const pin = parseSherpaPin(JSON.parse(readFileSync(join(here, '..', 'wake', 'sherpa-pin.json'), 'utf8')));
    const vocab = join(here, '..', '..', pin.bpeVocab.path);
    if ((await sha256File(vocab)) !== pin.bpeVocab.sha256) throw new Error(`${pin.bpeVocab.path} does not match the digest in sherpa-pin.json`);
    for (const [name, f] of Object.entries(pin.licenses.files)) {
      const lic = join(here, '..', '..', pin.licenses.dir, name);
      if ((await sha256File(lic)) !== f.sha256) throw new Error(`${pin.licenses.dir}/${name} does not match the digest in sherpa-pin.json`);
    }
    const cache = resolve(opts.cache ?? join(opts.out, '..', '.wake-deps-downloads'));
    const getArchive = async (entry) => {
      const file = join(cache, entry.sha256);
      if (existsSync(file) && (await sha256File(file)) === entry.sha256) { console.log(`cached ${entry.url}`); return file; }
      rmSync(file, { force: true });
      console.log(`download ${entry.url}`);
      await download(entry.url, `${file}.part`);
      await checkArchive(`${file}.part`, entry, 'downloaded');
      renameSync(`${file}.part`, file);
      return file;
    };
    await prepareDeps({ pin, out: opts.out, getArchive });
  } catch (e) {
    console.error(`wake-deps: ${e.message}`);
    process.exit(2);
  }
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) await main();
