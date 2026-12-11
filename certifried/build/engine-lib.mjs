// Helpers for certifried/build/engine.mjs (studio-engine packaging). No network access here.
import { gunzipSync } from 'node:zlib';
import { spawnSync } from 'node:child_process';
import { mkdirSync, writeFileSync, existsSync, readdirSync, readFileSync } from 'node:fs';
import { join, dirname, relative } from 'node:path';
import { createRequire, builtinModules } from 'node:module';
import { sha256File, globToRegExp } from './package-lib.mjs';

const HEX40 = /^[0-9a-f]{40}$/;
const HEX64 = /^[0-9a-f]{64}$/;

function plainObject(o, what, keys) {
  if (o === null || typeof o !== 'object' || Array.isArray(o)) throw new Error(`${what}: not a JSON object`);
  const extra = Object.keys(o).filter((k) => !keys.includes(k));
  if (extra.length) throw new Error(`${what}: unknown key ${extra.join(', ')}`);
}

// A relative path with forward slashes, no empty, "." or ".." segments.
const safeRel = (p) => typeof p === 'string' && p !== '' && !p.startsWith('/') && !/^[A-Za-z]:/.test(p)
  && !p.includes('\\') && p.split('/').every((s) => s !== '' && s !== '.' && s !== '..');

// certifried/engine/studio-pin.json: the public Studio mirror commit the engine is built from.
export function parseStudioPin(o) {
  plainObject(o, 'studio pin', ['repo', 'commit', 'path']);
  if (typeof o.repo !== 'string' || !/^[A-Za-z0-9-]+\/[A-Za-z0-9._-]+$/.test(o.repo)) throw new Error(`studio pin: bad repo ${o.repo}`);
  if (!HEX40.test(o.commit ?? '')) throw new Error(`studio pin: commit must be a full 40-hex sha, got ${o.commit}`);
  if (!safeRel(o.path)) throw new Error(`studio pin: bad path ${o.path}`);
  return { repo: o.repo, commit: o.commit, path: o.path };
}

// certifried/engine/node-pin.json: a Node 22 release; sha256 is the "win-x64/node.exe" line of its SHASUMS256.txt.
export function parseNodePin(o) {
  plainObject(o, 'node pin', ['version', 'sha256']);
  if (!/^22\.\d+\.\d+$/.test(o.version ?? '')) throw new Error(`node pin: version must be 22.x.y, got ${o.version}`);
  if (!HEX64.test(o.sha256 ?? '')) throw new Error('node pin: sha256 must be 64 lowercase hex characters');
  return { version: o.version, sha256: o.sha256 };
}

// certifried/engine/whisper-pin.json: the published Electron Studio build whose whisper.cpp files the engine ships
// (the public mirror carries no binaries; see the Task 2.5 report).
export function parseWhisperPin(o) {
  plainObject(o, 'whisper pin', ['studioVersion', 'url', 'sha256', 'from', 'to']);
  if (!/^\d+\.\d+\.\d+$/.test(o.studioVersion ?? '')) throw new Error(`whisper pin: bad studioVersion ${o.studioVersion}`);
  if (typeof o.url !== 'string' || !/^https:\/\/[^\s]+$/.test(o.url)) throw new Error(`whisper pin: url must be https, got ${o.url}`);
  if (!HEX64.test(o.sha256 ?? '')) throw new Error('whisper pin: sha256 must be 64 lowercase hex characters');
  if (!safeRel(o.from)) throw new Error(`whisper pin: bad from ${o.from}`);
  if (!safeRel(o.to)) throw new Error(`whisper pin: bad to ${o.to}`);
  return { studioVersion: o.studioVersion, url: o.url, sha256: o.sha256, from: o.from, to: o.to };
}

// Windows device names, reserved with or without an extension (CON, NUL.txt, com1.js, ...).
const RESERVED = /^(con|prn|aux|nul|com[1-9]|lpt[1-9])(\..*)?$/i;

// Tarball entry name -> its path inside `pinPath`, or null when it is outside. GitHub tarballs hold one top folder
// (<repo>-<sha>/), which is skipped. Throws on "." / ".." segments, ":" (drive letters, NTFS streams) and Windows
// device names inside pinPath.
export function studioMember(name, pinPath) {
  const parts = name.replace(/\\/g, '/').split('/');
  parts.shift();
  const rel = parts.join('/');
  const prefix = `${pinPath}/`;
  if (!rel.startsWith(prefix)) return null;
  const inner = rel.slice(prefix.length).replace(/\/+$/, '');
  if (inner === '') return null;
  if (inner.split('/').some((s) => s === '' || s === '.' || s === '..' || s.includes(':') || RESERVED.test(s))) {
    throw new Error(`unsafe path in the tarball: ${name}`);
  }
  return inner;
}

const cstr = (b) => {
  const z = b.indexOf(0);
  return b.subarray(0, z < 0 ? b.length : z).toString('utf8');
};

function octal(b, what) {
  const s = cstr(b).trim();
  if (!/^[0-7]*$/.test(s)) throw new Error(`tar: bad ${what} field`);
  return s === '' ? 0 : parseInt(s, 8);
}

// "<len> <key>=<value>\n" records.
function parsePax(buf) {
  const out = {};
  let i = 0;
  while (i < buf.length) {
    const sp = buf.indexOf(0x20, i);
    if (sp < 0) break;
    const len = parseInt(buf.subarray(i, sp).toString('latin1'), 10);
    if (!(len > 0)) throw new Error('tar: bad pax record');
    const rec = buf.subarray(sp + 1, i + len - 1).toString('utf8');
    const eq = rec.indexOf('=');
    if (eq > 0) out[rec.slice(0, eq)] = rec.slice(eq + 1);
    i += len;
  }
  return out;
}

// Yields {name, type, data} for a POSIX tar (ustar, pax 'x'/'g', GNU 'L' long names). Global pax keys go to globals.
function* tarEntries(buf, globals) {
  let off = 0;
  let pax = {};
  let longName = null;
  while (off + 512 <= buf.length) {
    const h = buf.subarray(off, off + 512);
    if (h.every((b) => b === 0)) return;
    let sum = 0;
    for (let i = 0; i < 512; i++) sum += i >= 148 && i < 156 ? 0x20 : h[i];
    if (sum !== octal(h.subarray(148, 156), 'checksum')) throw new Error(`tar: header checksum mismatch at offset ${off}`);
    const size = octal(h.subarray(124, 136), 'size');
    const type = h[156] === 0 ? '0' : String.fromCharCode(h[156]);
    let name = cstr(h.subarray(0, 100));
    const prefix = cstr(h.subarray(345, 500));
    if (cstr(h.subarray(257, 263)).startsWith('ustar') && prefix) name = `${prefix}/${name}`;
    const data = buf.subarray(off + 512, off + 512 + size);
    if (data.length !== size) throw new Error('tar: truncated archive');
    off += 512 + Math.ceil(size / 512) * 512;
    if (type === 'x') { pax = parsePax(data); continue; }
    if (type === 'g') { Object.assign(globals, parsePax(data)); continue; }
    if (type === 'L') { longName = cstr(data); continue; }
    if (pax.path) name = pax.path;
    else if (longName) name = longName;
    pax = {};
    longName = null;
    yield { name, type, data };
  }
}

// Extracts the `pinPath` subtree of a GitHub .tar.gz into `outDir`. Returns {files, commit}; commit is the pax global
// "comment" GitHub writes (the commit id), or null. Links inside the subtree are refused.
export function extractStudio(tgz, pinPath, outDir) {
  const globals = {};
  let files = 0;
  for (const e of tarEntries(gunzipSync(tgz), globals)) {
    const rel = studioMember(e.name, pinPath);
    if (rel === null) continue;
    const dest = join(outDir, ...rel.split('/'));
    if (e.type === '5') mkdirSync(dest, { recursive: true });
    else if (e.type === '0' || e.type === '7') {
      mkdirSync(dirname(dest), { recursive: true });
      writeFileSync(dest, e.data);
      files++;
    } else if (e.type === '1' || e.type === '2') throw new Error(`tar: link in the Studio tree is not supported: ${e.name}`);
    else throw new Error(`tar: unsupported entry type '${e.type}': ${e.name}`);
  }
  return { files, commit: globals.comment ?? null };
}

// Resolves with the digest when the file's sha256 equals `expected`, rejects with both digests otherwise.
export async function verifySha256(path, expected) {
  if (!HEX64.test(expected ?? '')) throw new Error(`expected sha256 is not 64 lowercase hex characters: ${expected}`);
  const actual = await sha256File(path);
  if (actual !== expected) throw new Error(`sha256 mismatch for ${path}\n  expected: ${expected}\n  actual:   ${actual}`);
  return actual;
}

// The digest for `name` in a SHASUMS256.txt, or null.
export function shasumFor(text, name) {
  for (const line of text.split(/\r?\n/)) {
    const m = /^([0-9a-f]{64}) [ *](.+)$/.exec(line.trim());
    if (m && m[2] === name) return m[1];
  }
  return null;
}

export const NATIVE_MODULES = ['koffi', 'node-hid', 'uiohook-napi', 'onnxruntime-node'];

// Loads each native module with the bundled node (dir/node.exe) from dir/app, one process per module so a failure
// names its module. Returns {ok, failures: [{module, error}]}.
export function checkNativeModules(dir, { nodeExe = join(dir, 'node.exe'), modules = NATIVE_MODULES, timeoutMs = 60000 } = {}) {
  const failures = [];
  for (const m of modules) {
    if (!existsSync(nodeExe)) { failures.push({ module: m, error: `no node at ${nodeExe}` }); continue; }
    const r = spawnSync(nodeExe, ['-e', `require(${JSON.stringify(m)})`], { cwd: join(dir, 'app'), encoding: 'utf8', timeout: timeoutMs, windowsHide: true });
    if (r.status !== 0) {
      const why = r.error?.message || (r.stderr || '').split(/\r?\n/).find((l) => /Error/.test(l)) || r.stderr || `exit ${r.status}`;
      failures.push({ module: m, error: why.trim() });
    }
  }
  return { ok: failures.length === 0, failures };
}

// node_modules paths in a lockfile-v2/v3 tree that production does not need once the top-level `drop` dependencies
// are gone: everything not reachable from the root's dependencies/optionalDependencies (minus `drop`), following
// dependencies, optionalDependencies and peerDependencies with Node's nested-folder resolution. Sorted.
export function unneededPackages(lock, drop) {
  const pk = lock?.packages;
  if (!pk || typeof pk !== 'object' || !(lock.lockfileVersion >= 2)) throw new Error('package-lock.json: lockfileVersion 2 or 3 with "packages" is required');
  const resolve = (from, name) => {
    let base = from;
    for (;;) {
      const cand = base ? `${base}/node_modules/${name}` : `node_modules/${name}`;
      if (pk[cand]) return cand;
      if (!base) return null;
      const i = base.lastIndexOf('/node_modules/');
      base = i < 0 ? '' : base.slice(0, i);
    }
  };
  const depNames = (p, top) => Object.keys({ ...p.dependencies, ...p.optionalDependencies, ...(top ? {} : p.peerDependencies) });
  const root = pk[''] ?? {};
  const seen = new Set();
  const queue = [];
  for (const n of depNames(root, true)) {
    if (drop.includes(n)) continue;
    const r = resolve('', n);
    if (r) queue.push(r);
  }
  while (queue.length) {
    const k = queue.pop();
    if (seen.has(k)) continue;
    seen.add(k);
    for (const n of depNames(pk[k], false)) {
      const r = resolve(k, n);
      if (r && !seen.has(r)) queue.push(r);
    }
  }
  return Object.keys(pk).filter((k) => k !== '' && !seen.has(k)).sort();
}

// The "!..." patterns of Studio's package.json build.files (electron-builder), as RegExps on app-relative paths.
export function studioExcludes(pkg) {
  const files = pkg?.build?.files ?? [];
  return files.filter((f) => typeof f === 'string' && f.startsWith('!')).map((f) => globToRegExp(f.slice(1)));
}

export const isExcluded = (rel, excludes) => excludes.some((re) => re.test(rel));

// Studio's package.json "test" script -> arguments for the bundled node. Only a plain `node ...` command is accepted.
export function testArgs(script) {
  if (/[&|;<>`$]/.test(script)) throw new Error(`test script uses shell syntax: ${script}`);
  const args = [...script.matchAll(/"([^"]*)"|(\S+)/g)].map((m) => m[1] ?? m[2]);
  if (args.shift() !== 'node') throw new Error(`test script does not start with node: ${script}`);
  return args;
}

// Studio tests skipped by exact name in `engine.mjs --test` (CI), each because the hosted runner cannot provide what
// it needs. Nothing here may concern studio-engine itself: the shipped tree is checked by every other test.
export const CI_SKIPS = [
  {
    file: 'test/voice.test.js',
    name: 'the real helper recognises phrases spoken by a Windows voice, offline',
    reason: "Windows System.Speech recognition of a synthesized voice through src/voice/speech-helper.ps1 (Windows PowerShell, not the bundled node) hears nothing on the hosted runner (run 48835640082: heard []); the same helper passes the runner's '0.2.10, the real helper with log all speech' test, and this test passes on a desktop PC",
  },
];

// --test-skip-pattern arguments (Node 22) matching exactly these test names.
export function skipArgs(skips) {
  return skips.map((s) => {
    if (!s?.reason) throw new Error(`skipped test without a reason: ${s?.name}`);
    return `--test-skip-pattern=^${s.name.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')}$`;
  });
}

// package-lock.json entries npm ci would fetch without a registry integrity check: every "packages" entry except the
// root needs an "integrity" and, when it has a "resolved", one on https://registry.npmjs.org/. Returns problem lines.
export function lockProblems(lock) {
  const out = [];
  for (const [k, p] of Object.entries(lock?.packages ?? {})) {
    if (k === '') continue;
    if (p.link) { out.push(`${k}: a link, not a registry package`); continue; }
    if (typeof p.integrity !== 'string' || !/^sha(256|384|512)-/.test(p.integrity)) out.push(`${k}: no integrity`);
    if (p.resolved !== undefined && !String(p.resolved).startsWith('https://registry.npmjs.org/')) out.push(`${k}: resolved outside https://registry.npmjs.org/: ${p.resolved}`);
  }
  if (!lock?.packages) out.push('no "packages" in the lockfile');
  return out;
}

export const FORBIDDEN_PACKAGES = ['electron', 'electron-builder', 'electron-updater'];

// Relative paths (forward slashes) under `root` of an Electron, electron-builder or electron-updater package folder at
// any node_modules depth, and of any electron.exe. Sorted.
export function forbiddenPaths(root) {
  const out = [];
  const walk = (dir, rel, parentName) => {
    for (const e of readdirSync(dir, { withFileTypes: true })) {
      const r = rel ? `${rel}/${e.name}` : e.name;
      if (e.isDirectory()) {
        if (parentName === 'node_modules' && FORBIDDEN_PACKAGES.includes(e.name.toLowerCase())) out.push(r);
        walk(join(dir, e.name), r, e.name.toLowerCase());
      } else if (e.name.toLowerCase() === 'electron.exe') out.push(r);
    }
  };
  walk(root, '', '');
  return out.sort();
}

const BUILTIN = new Set(builtinModules);
const REQUIRE_RE = /\brequire\(\s*(['"])([^'"\n]+)\1\s*\)/g;

// Follows the static require('...') calls from `entries` (app-relative files) through every relative file they reach,
// resolving each bare package with Node's own resolution from the requiring file (run it under the bundled node).
// `allow` maps a specifier (bare or relative) that may legitimately be absent to the reason. Returns {files, packages, missing}.
export function requireGraph(appDir, entries, allow = {}) {
  const seen = new Set();
  const packages = new Set();
  const missing = [];
  const queue = entries.map((e) => join(appDir, ...e.split('/')));
  while (queue.length) {
    const file = queue.pop();
    if (seen.has(file)) continue;
    seen.add(file);
    const req = createRequire(file);
    const from = relative(appDir, file).replace(/\\/g, '/');
    for (const m of readFileSync(file, 'utf8').matchAll(REQUIRE_RE)) {
      const spec = m[2];
      if (spec.startsWith('node:') || BUILTIN.has(spec)) continue;
      if (Object.hasOwn(allow, spec)) continue;
      const bare = !spec.startsWith('.') && !spec.startsWith('/');
      let resolved;
      try { resolved = req.resolve(spec); } catch { missing.push({ from, spec }); continue; }
      if (bare) packages.add(spec);
      else if (/\.(c?js)$/.test(resolved)) queue.push(resolved);
    }
  }
  return { files: seen.size, packages: [...packages].sort(), missing };
}

// The runs for Studio's test command: `args` from testArgs (flags plus a glob such as test/*.test.js), `files` the
// test files on disk (forward slashes, relative to the test cwd). Files with entries in `skips` ({file, name, reason})
// run on their own with --test-skip-pattern for exactly those names; all other files run together.
export function testRuns(args, files, skips) {
  const flags = args.filter((a) => a.startsWith('-'));
  const globs = args.filter((a) => !a.startsWith('-')).map(globToRegExp);
  const selected = files.filter((f) => globs.some((g) => g.test(f))).sort();
  for (const s of skips) {
    if (!s?.reason) throw new Error(`skipped test without a reason: ${s?.name}`);
    if (!selected.includes(s.file)) throw new Error(`skipped test's file is not in the run: ${s.file}`);
  }
  const skipFiles = [...new Set(skips.map((s) => s.file))];
  const runs = [[...flags, ...selected.filter((f) => !skipFiles.includes(f))]];
  for (const f of skipFiles) runs.push([...flags, ...skipArgs(skips.filter((s) => s.file === f)), f]);
  return runs;
}
