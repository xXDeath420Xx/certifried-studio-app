// Helpers for the Veyra part of certifried/build/engine.mjs (plan Task 5.3) and for the app's upstream watcher
// (certifried/build/veyra-watch.mjs). Network access only through the fetch passed in.
//
// certifried/engine/veyra-pin.json names one build of the owner's Veyra fork (a separate GPL-3.0 program):
//   {"repo": "<owner>/<name>", "runId": <n> | "tag": "<tag>", "asset": "<name>.zip", "sha256": "<hex>"}
// runId: the zip inside the "veyra-windows-ci-no-gpu-runtimes" artifact of that green run of the fork's
//        .github/workflows/windows-build.yml (artifacts need a GitHub token to download, and expire).
// tag:   the zip asset of that fork prerelease: certifried-v<x.y.z>-<n> (published by the fork's
//        certifried-veyra-watch.yaml), or certifried-headless-<commit> (a windows-build.yml run of the commit that tag
//        names, published by hand; Task 5.3c). Release assets need no token and do not expire.
// sha256 is the digest of the zip itself; it is the trust anchor, checked before anything in it is used.
import { createWriteStream, existsSync, mkdirSync, readFileSync, rmSync, renameSync, copyFileSync } from 'node:fs';
import { join } from 'node:path';
import { spawnSync } from 'node:child_process';
import { Readable, Transform } from 'node:stream';
import { pipeline } from 'node:stream/promises';
import { sha256File } from './package-lib.mjs';
import { shasumFor } from './engine-lib.mjs';

export const VEYRA_ARTIFACT = 'veyra-windows-ci-no-gpu-runtimes';
export const VEYRA_BUILD_WORKFLOW = '.github/workflows/windows-build.yml';
export const VEYRA_EXE = 'veyra-headless.exe';
export const MAX_ZIP_BYTES = 2 ** 30;

const HEX40 = /^[0-9a-f]{40}$/;
const HEX64 = /^[0-9a-f]{64}$/;
const REPO = /^[A-Za-z0-9-]+\/[A-Za-z0-9._-]+$/;
const FORK_TAG = /^certifried-v(\d{1,4})\.(\d{1,4})\.(\d{1,4})-(\d{1,6})$/;
const HEADLESS_TAG = /^certifried-headless-([0-9a-f]{7,40})$/;
const ASSET = /^[A-Za-z0-9_][A-Za-z0-9._-]{0,150}\.zip$/;

// A value from an API answer, safe to put in a message.
const show = (v) => JSON.stringify(String(v).slice(0, 120));

function plainObject(o, what, keys) {
  if (o === null || typeof o !== 'object' || Array.isArray(o)) throw new Error(`${what}: not a JSON object`);
  if (keys) {
    const extra = Object.keys(o).filter((k) => !keys.includes(k));
    if (extra.length) throw new Error(`${what}: unknown key ${extra.join(', ')}`);
  }
}

export function parseVeyraPin(o) {
  plainObject(o, 'veyra pin', ['repo', 'runId', 'tag', 'asset', 'sha256']);
  if (typeof o.repo !== 'string' || !REPO.test(o.repo) || o.repo.split('/').some((s) => s === '.' || s === '..')) {
    throw new Error(`veyra pin: bad repo ${show(o.repo)}`);
  }
  if ((o.runId === undefined) === (o.tag === undefined)) throw new Error('veyra pin: give exactly one of runId, tag');
  if (o.runId !== undefined && !(typeof o.runId === 'number' && Number.isSafeInteger(o.runId) && o.runId > 0)) {
    throw new Error(`veyra pin: runId must be a positive whole number, got ${show(o.runId)}`);
  }
  if (o.tag !== undefined && !(typeof o.tag === 'string' && (FORK_TAG.test(o.tag) || HEADLESS_TAG.test(o.tag)))) {
    throw new Error(`veyra pin: tag must be certifried-v<x.y.z>-<n> or certifried-headless-<commit>, got ${show(o.tag)}`);
  }
  if (typeof o.asset !== 'string' || !ASSET.test(o.asset)) throw new Error(`veyra pin: asset must be a plain .zip file name, got ${show(o.asset)}`);
  if (typeof o.sha256 !== 'string' || !HEX64.test(o.sha256)) throw new Error('veyra pin: sha256 must be 64 lowercase hex characters');
  return o.runId !== undefined
    ? { repo: o.repo, runId: o.runId, asset: o.asset, sha256: o.sha256 }
    : { repo: o.repo, tag: o.tag, asset: o.asset, sha256: o.sha256 };
}

// The file text of a pin: one line, keys in the order above.
export function formatVeyraPin(o) {
  return `${JSON.stringify(parseVeyraPin(o))}\n`;
}

export function veyraReleaseUrl(pin) {
  if (!pin.tag) throw new Error('veyra pin: a release URL needs a tag pin');
  return `https://github.com/${pin.repo}/releases/download/${pin.tag}/${pin.asset}`;
}

// ── what veyra-headless.exe links ───────────────────────────────────────────────────────────

// The DLL names in `dumpbin /dependents` output: the import list and the delay-load list.
export function parseDependents(text) {
  if (typeof text !== 'string' || !/^Dump of file /m.test(text)) throw new Error('dumpbin /dependents: no "Dump of file" in its output');
  const out = [];
  let inList = false;
  for (const line of text.split(/\r?\n/)) {
    if (/^ {2}Image has the following (delay load )?dependencies:\s*$/.test(line)) { inList = true; continue; }
    if (!inList || line.trim() === '') continue;
    const m = /^ {4}([A-Za-z0-9._+-]+)$/.exec(line);
    if (m) { out.push(m[1]); continue; }
    if (/^ {4}\S/.test(line)) throw new Error(`dumpbin /dependents: unexpected line ${show(line)}`);
    inList = false;
  }
  return out;
}

export const isApiSet = (name) => /^(api|ext)-ms-/i.test(name);

// Owner decision Q5 and the Global Constraints: no NVIDIA (NGX, DLSS, Streamline, CUDA), AMD FidelityFX or Intel XeSS
// runtime is ever shipped in the app; they come from the user's own Veyra install. Qt: the headless exe is Qt-free.
const NOT_SHIPPED = [
  [/^(_?nvngx|nvsdk_ngx)/, 'NVIDIA NGX runtime'],
  [/dlss/, 'NVIDIA DLSS runtime'],
  [/^(nvapi|nvcuda|nvrtc|cudart|cublas|cudnn|nvinfer|nvencodeapi|nvofapi|nvlowlatency)/, 'NVIDIA runtime'],
  [/^sl\./, 'NVIDIA Streamline runtime'],
  [/fidelityfx|^ffx_/, 'AMD FidelityFX runtime'],
  [/xess/, 'Intel XeSS runtime'],
  [/^qt\d/, 'Qt'],
];
export function forbiddenRuntime(fileName) {
  const n = String(fileName).toLowerCase();
  for (const [re, why] of NOT_SHIPPED) if (re.test(n)) return why;
  return null;
}

// The DLLs `root` loads from its own folder, followed through every DLL found there (Windows looks in the exe's folder
// first). `depsOf(file)` gives a file's imports (parseDependents); `folder` the file names next to the exe. API sets are
// skipped; a DLL not in the folder is "outside" (Windows' own, or the user's Veyra install at runtime).
// Throws when anything links Qt, or when a vendor runtime is in the folder (it would be shipped).
export function dllClosure(root, depsOf, folder) {
  const byName = new Map(folder.map((f) => [f.toLowerCase(), f]));
  const start = byName.get(root.toLowerCase());
  if (!start) throw new Error(`${root} is not in the Veyra package`);
  const ship = new Set();
  const outside = new Set();
  const seen = new Set([start.toLowerCase()]);
  const queue = [start];
  while (queue.length) {
    const file = queue.shift();
    for (const dep of depsOf(file)) {
      const low = dep.toLowerCase();
      if (isApiSet(low)) continue;
      if (/^qt\d/.test(low)) throw new Error(`${VEYRA_EXE} must be Qt-free, but ${file} links ${dep}`);
      if (seen.has(low)) continue;
      seen.add(low);
      const local = byName.get(low);
      if (!local) { outside.add(low); continue; }
      const why = forbiddenRuntime(local);
      if (why) throw new Error(`${file} links ${local} (${why}); it is next to it in the Veyra package and would be shipped, but vendor runtimes must come from the user's Veyra install`);
      ship.add(local);
      queue.push(local);
    }
  }
  return { ship: [...ship].sort(), outside: [...outside].sort() };
}

// The licence text each DLL the app ships needs (SOURCE.txt names them). A DLL not listed here fails the build until its
// licence is checked and added, so nothing third-party ships without its licence text.
const LICENCE_FOR = [
  [/^(avcodec|avformat|avutil|swresample|swscale)-\d+\.dll$/i, 'licenses/FFMPEG-COPYRIGHT.txt'],
  [/^dav1d\.dll$/i, 'licenses/DAV1D-COPYRIGHT.txt'],
  [/^z\.dll$/i, 'licenses/zlib/LICENSE.txt'],
  [/^dovi\.dll$/i, 'licenses/LIBDOVI-LICENSE.txt'],
  [/^vcruntime140(_1)?\.dll$/i, 'THIRD_PARTY_NOTICES.md'],
];
export function licenceFor(dll) {
  for (const [re, file] of LICENCE_FOR) if (re.test(dll)) return file;
  return null;
}

// Package-relative paths (forward slashes) of the Veyra package that the app ships under veyra-headless\: the exe, the
// DLLs it links from its folder, its compiled shaders (RuntimePaths.cpp shaderDirectory(): shaders\ next to the exe) and
// the licence texts (GPL-3.0 and the DLLs' licences). Nothing else: no Qt front end, no virtual camera, no installers.
export function veyraShipList(files, closureShip) {
  const have = new Set(files);
  const out = new Set();
  const need = (f) => {
    if (!have.has(f)) throw new Error(`the Veyra package has no ${f}`);
    out.add(f);
  };
  need(VEYRA_EXE);
  need('LICENSE');
  for (const d of closureShip) {
    const why = forbiddenRuntime(d);
    if (why) throw new Error(`would ship ${d} (${why})`);
    need(d);
    const licence = licenceFor(d);
    if (!licence) throw new Error(`${VEYRA_EXE} links ${d}, which has no known licence text (add it to LICENCE_FOR in veyra-lib.mjs once checked)`);
    if (!have.has(licence)) throw new Error(`the Veyra package ships ${d} but has no ${licence}`);
  }
  for (const f of files) {
    if (f === 'THIRD_PARTY_NOTICES.md' || f === 'BUILD-INFO.json' || f.startsWith('licenses/') || /^shaders\/.+\.dxil$/i.test(f)) out.add(f);
  }
  if (![...out].some((f) => f.startsWith('shaders/'))) throw new Error(`the Veyra package has no shaders/*.dxil (${VEYRA_EXE} loads them from shaders\\ next to it)`);
  for (const f of out) {
    const base = f.split('/').pop();
    const why = /\.(dll|exe|sys)$/i.test(base) ? forbiddenRuntime(base) : null;
    if (why) throw new Error(`would ship ${f} (${why})`);
  }
  return [...out].sort();
}

// ── download and digest check ───────────────────────────────────────────────────────────────

// The run the pin names must be a finished, green run of the fork's Windows build in the pinned repository.
// Returns the commit it built.
export function checkVeyraRun(run, pin) {
  plainObject(run, 'run');
  if (run.id !== pin.runId) throw new Error(`the API answered for run ${show(run.id)}, not ${pin.runId}`);
  const full = run.repository?.full_name;
  if (typeof full !== 'string' || full.toLowerCase() !== pin.repo.toLowerCase()) throw new Error(`run ${pin.runId} belongs to ${show(full)}, not ${pin.repo}`);
  if (run.path !== VEYRA_BUILD_WORKFLOW) throw new Error(`run ${pin.runId} is ${show(run.path)}, not the fork's ${VEYRA_BUILD_WORKFLOW}`);
  if (run.status !== 'completed' || run.conclusion !== 'success') {
    throw new Error(`run ${pin.runId} is not a green build (status ${show(run.status)}, conclusion ${show(run.conclusion)})`);
  }
  if (typeof run.head_sha !== 'string' || !HEX40.test(run.head_sha)) throw new Error(`run ${pin.runId}: bad head_sha ${show(run.head_sha)}`);
  return run.head_sha;
}

// The run's one unexpired VEYRA_ARTIFACT: {id, size, sha256 (null when the API gives no digest)}.
export function pickVeyraArtifact(list, maxBytes = MAX_ZIP_BYTES) {
  if (list === null || typeof list !== 'object' || !Array.isArray(list.artifacts)) throw new Error('the API answer has no artifacts list');
  const named = list.artifacts.filter((a) => a && typeof a === 'object' && a.name === VEYRA_ARTIFACT);
  if (!named.length) throw new Error(`the run has no ${VEYRA_ARTIFACT} artifact`);
  if (named.length > 1) throw new Error(`the run has more than one ${VEYRA_ARTIFACT} artifact`);
  const a = named[0];
  if (a.expired !== false) throw new Error(`the ${VEYRA_ARTIFACT} artifact has expired; pin a fork release tag (or a newer run)`);
  if (!Number.isSafeInteger(a.id) || a.id <= 0) throw new Error(`artifact: bad id ${show(a.id)}`);
  if (!Number.isSafeInteger(a.size_in_bytes) || a.size_in_bytes <= 0 || a.size_in_bytes > maxBytes) {
    throw new Error(`artifact ${a.id}: ${show(a.size_in_bytes)} bytes (at most ${maxBytes})`);
  }
  let sha256 = null;
  if (a.digest !== null && a.digest !== undefined) {
    const m = typeof a.digest === 'string' ? /^sha256:([0-9a-f]{64})$/.exec(a.digest) : null;
    if (!m) throw new Error(`artifact ${a.id}: bad digest ${show(a.digest)}`);
    sha256 = m[1];
  }
  return { id: a.id, size: a.size_in_bytes, sha256 };
}

// Rejects, loudly and with both digests, unless `file` is the zip the pin names.
export async function verifyVeyraAsset(file, pin) {
  const actual = await sha256File(file);
  if (actual !== pin.sha256) {
    throw new Error(`veyra-pin.json sha256 does not match ${pin.asset}\n  expected (veyra-pin.json): ${pin.sha256}\n  actual:                    ${actual}\n`
      + '  Nothing from this download is used. Fix the pin (certifried/engine/veyra-pin.json) or the source it names.');
  }
  return actual;
}

export const tarExe = () => (process.platform === 'win32' ? join(process.env.SystemRoot ?? 'C:\\Windows', 'System32', 'tar.exe') : 'tar');

// Extracts a zip with Windows' bsdtar (as package.mjs does with the official zip); it refuses absolute and ".." paths.
export function extractZip(zip, dir) {
  mkdirSync(dir, { recursive: true });
  const r = spawnSync(tarExe(), ['-xf', zip, '-C', dir], { encoding: 'utf8', windowsHide: true, timeout: 600000 });
  if (r.status !== 0) throw new Error(`extracting ${zip} failed: ${r.error?.message ?? (r.stderr || `exit ${r.status}`)}`);
}

// The URL without its query (a signed download URL's signature stays out of logs).
const shown = (url) => { try { const u = new URL(url); return `${u.origin}${u.pathname}`; } catch { return '(bad URL)'; } };

// A network failure's own words: Node's fetch says only "fetch failed" and keeps the reason in `cause`.
const why = (e) => {
  const c = e?.cause;
  const inner = c ? ` (${[c.code, c.message].filter(Boolean).join(': ').slice(0, 200)})` : '';
  return `${String(e?.message ?? e).slice(0, 200)}${inner}`;
};

// HTTP answers and size caps are final; a dropped connection or a server error (5xx) is tried again.
class FinalError extends Error {}
const DOWNLOAD_ATTEMPTS = 3;

async function downloadOnce(fetchImpl, url, dest, { headers, maxBytes }) {
  const res = await fetchImpl(url, headers ? { redirect: 'follow', headers } : { redirect: 'follow' });
  if (!res.ok || !res.body) {
    const msg = `download failed: ${shown(url)}: HTTP ${res.status}`;
    throw res.status >= 500 ? new Error(msg) : new FinalError(msg);
  }
  const len = Number(res.headers.get('content-length'));
  if (len > maxBytes) throw new FinalError(`download ${shown(url)}: ${len} bytes (at most ${maxBytes})`);
  let n = 0;
  const cap = new Transform({
    transform(chunk, _enc, cb) {
      n += chunk.length;
      if (n > maxBytes) cb(new FinalError(`download ${shown(url)}: more than ${maxBytes} bytes`)); else cb(null, chunk);
    },
  });
  await pipeline(Readable.fromWeb(res.body), cap, createWriteStream(dest));
}

// Up to DOWNLOAD_ATTEMPTS tries (each rewrites dest from the start), `retryDelayMs` apart (doubling).
async function download(fetchImpl, url, dest, opts) {
  const { retryDelayMs = 5000, log = () => {} } = opts;
  for (let attempt = 1; ; attempt++) {
    try {
      return await downloadOnce(fetchImpl, url, dest, opts);
    } catch (e) {
      if (e instanceof FinalError) throw new Error(e.message);
      if (attempt >= DOWNLOAD_ATTEMPTS) throw new Error(`download ${shown(url)}: ${why(e)} after ${attempt} attempts`);
      log(`download ${shown(url)}: attempt ${attempt} of ${DOWNLOAD_ATTEMPTS} failed: ${why(e)}; trying again`);
      await new Promise((r) => setTimeout(r, retryDelayMs * 2 ** (attempt - 1)));
    }
  }
}

// Fetches the pinned zip into cacheDir/<sha256> (reused when its digest is right) and returns {file, commit}; commit is
// the fork commit the run built (run pins, when downloaded now), else null. workDir must not exist; it is removed.
export async function fetchVeyraZip(pinIn, { fetchImpl = fetch, token, cacheDir, workDir, maxBytes = MAX_ZIP_BYTES, log = () => {}, retryDelayMs = 5000 }) {
  const pin = parseVeyraPin(pinIn);
  const cached = join(cacheDir, pin.sha256);
  if (existsSync(cached)) {
    if ((await sha256File(cached)) === pin.sha256) { log(`cached ${pin.asset} (sha256 ${pin.sha256})`); return { file: cached, commit: null }; }
    rmSync(cached);
  }
  if (existsSync(workDir)) throw new Error(`work folder already exists: ${workDir}`);
  mkdirSync(workDir, { recursive: true });
  try {
    let file;
    let commit = null;
    if (pin.tag) {
      file = join(workDir, pin.asset);
      log(`download ${veyraReleaseUrl(pin)}`);
      await download(fetchImpl, veyraReleaseUrl(pin), file, { maxBytes, retryDelayMs, log });
    } else {
      if (!token) throw new Error('veyra-pin.json names a workflow run: its artifact needs a GitHub token in GH_TOKEN to download (any token reads a public repository), or pin a fork release tag');
      const headers = { Authorization: `Bearer ${token}`, Accept: 'application/vnd.github+json', 'X-GitHub-Api-Version': '2022-11-28', 'User-Agent': 'certifried-build' };
      const api = (path, extra = {}) => fetchImpl(`https://api.github.com/repos/${pin.repo}${path}`, { headers, ...extra });
      const json = async (path) => {
        const r = await api(path);
        if (!r.ok) throw new Error(`GitHub API ${path}: HTTP ${r.status}`);
        const text = await r.text();
        if (text.length > 4 * 1024 * 1024) throw new Error(`GitHub API ${path}: answer too large`);
        return JSON.parse(text);
      };
      commit = checkVeyraRun(await json(`/actions/runs/${pin.runId}`), pin);
      const art = pickVeyraArtifact(await json(`/actions/runs/${pin.runId}/artifacts`), maxBytes);
      log(`fork run ${pin.runId} of ${pin.repo} (commit ${commit}): artifact ${art.id}, ${art.size} bytes`);
      // The API answers with a redirect to signed storage; the token is not sent there.
      const r = await api(`/actions/artifacts/${art.id}/zip`, { redirect: 'manual' });
      const location = r.headers.get('location');
      if (r.status < 300 || r.status > 399 || !location) throw new Error(`artifact ${art.id}: expected a redirect, got HTTP ${r.status}`);
      let url;
      try { url = new URL(location); } catch { throw new Error(`artifact ${art.id}: bad redirect`); }
      if (url.protocol !== 'https:') throw new Error(`artifact ${art.id}: redirect is not https`);
      const outer = join(workDir, 'artifact.zip');
      await download(fetchImpl, url.href, outer, { maxBytes, retryDelayMs, log });
      if (art.sha256) {
        const got = await sha256File(outer);
        if (got !== art.sha256) throw new Error(`artifact ${art.id}: downloaded sha256 ${got} is not the API's ${art.sha256}`);
      }
      const x = join(workDir, 'artifact');
      extractZip(outer, x);
      file = join(x, pin.asset);
      if (!existsSync(file)) throw new Error(`artifact ${art.id} has no ${pin.asset}`);
    }
    await verifyVeyraAsset(file, pin);
    if (!pin.tag) {
      // The build's own list must agree (the fork writes SHA256SUMS.txt next to the zip).
      const sums = join(workDir, 'artifact', 'SHA256SUMS.txt');
      if (!existsSync(sums)) throw new Error(`the artifact has no SHA256SUMS.txt`);
      const listed = shasumFor(readFileSync(sums, 'utf8'), pin.asset);
      if (listed !== pin.sha256) throw new Error(`the artifact's SHA256SUMS.txt lists ${show(listed)} for ${pin.asset}, veyra-pin.json ${pin.sha256}`);
    }
    mkdirSync(cacheDir, { recursive: true });
    copyFileSync(file, `${cached}.part`);
    renameSync(`${cached}.part`, cached);
    return { file: cached, commit };
  } finally {
    rmSync(workDir, { recursive: true, force: true });
  }
}

// ── SOURCE.txt ──────────────────────────────────────────────────────────────────────────────

// The version vcpkg lists for a package ("zlib:x64-windows   1.3.2#2   ..." -> "1.3.2").
function vcpkgVersion(info, name) {
  const lines = Array.isArray(info.vcpkgPackages) ? info.vcpkgPackages : [];
  for (const line of lines) {
    const m = typeof line === 'string' ? /^([a-z0-9-]+):x64-windows\s+([0-9][0-9A-Za-z.+-]{0,30}?)(?:#\d+)?\s/.exec(line) : null;
    if (m && m[1] === name) return m[2];
  }
  throw new Error(`BUILD-INFO.json lists no ${name} version (vcpkgPackages); SOURCE.txt cannot describe the shipped ${name}`);
}

// FFmpeg features the build may enable (vcpkg's "ffmpeg[<feature>]" lines in BUILD-INFO.json). Each is LGPL-2.1-or-later
// as built. "gpl" and "nonfree" change the licence (nonfree: not redistributable at all); any other feature pulls in a
// library whose licence nobody has checked. Either way the build stops instead of shipping a wrong licence statement.
const FFMPEG_LGPL_FEATURES = new Set(['core', 'avcodec', 'avformat', 'avfilter', 'swresample', 'swscale', 'dav1d', 'zlib']);
export function ffmpegFeatures(info) {
  const lines = Array.isArray(info?.vcpkgPackages) ? info.vcpkgPackages : [];
  const features = [];
  for (const line of lines) {
    const m = typeof line === 'string' ? /^ffmpeg\[([^\]]{1,64})\]:/.exec(line) : null;
    if (!m) continue;
    const f = m[1];
    if (f === 'gpl' || f === 'nonfree') throw new Error(`BUILD-INFO.json: FFmpeg is built with ffmpeg[${f}], so it is not the LGPL build SOURCE.txt describes; the app does not ship it`);
    if (!FFMPEG_LGPL_FEATURES.has(f)) throw new Error(`BUILD-INFO.json: ffmpeg[${show(f).slice(1, -1)}] is not in the known LGPL feature set (${[...FFMPEG_LGPL_FEATURES].join(', ')}); check its licence before shipping`);
    features.push(f);
  }
  if (!features.length) throw new Error('BUILD-INFO.json lists no ffmpeg[...] features; the FFmpeg licence cannot be checked');
  return features;
}

// The FFmpeg corresponding-source archive the fork attaches to each release next to the zip
// (veyra-fork scripts/ci/make-ffmpeg-source.py).
export const ffmpegSourceAsset = (version) => `FFmpeg-${version}-source.tar.gz`;
const FFMPEG_SOURCE = /^FFmpeg-\d{1,4}\.\d{1,4}(\.\d{1,4})?-source\.tar\.gz$/;

// Where SOURCE.txt says FFmpeg's corresponding source is: the archive on the same release as the zip. A run pin has no
// release, so it cannot be shipped.
export function veyraFfmpegSourceUrl(pinIn, info) {
  const pin = parseVeyraPin(pinIn);
  if (!pin.tag) throw new Error('veyra-pin.json names a workflow run: it has no release to host FFmpeg\'s source next to the binaries; pin a fork release');
  return `https://github.com/${pin.repo}/releases/download/${pin.tag}/${ffmpegSourceAsset(vcpkgVersion(info, 'ffmpeg'))}`;
}

// One SOURCE.txt line per shipped DLL (the closure), with its library, version and licence text.
function dllLine(dll, v) {
  const lib = /^(avcodec|avformat|avutil|swresample|swscale)-\d+\.dll$/i.exec(dll);
  if (lib) return `${dll}: FFmpeg ${v.ffmpeg} (lib${lib[1].toLowerCase()}), LGPL-2.1-or-later (licenses\\FFMPEG-COPYRIGHT.txt)`;
  if (/^dav1d\.dll$/i.test(dll)) return `${dll}: dav1d ${v.dav1d}, BSD-2-Clause and the notices in licenses\\DAV1D-COPYRIGHT.txt`;
  if (/^z\.dll$/i.test(dll)) return `${dll}: zlib ${v.zlib()}, zlib licence (licenses\\zlib\\LICENSE.txt)`;
  if (/^dovi\.dll$/i.test(dll)) return `${dll}: libdovi ${v.dovi()}, MIT (licenses\\LIBDOVI-LICENSE.txt)`;
  if (/^vcruntime140(_1)?\.dll$/i.test(dll)) return `${dll}: Microsoft Visual C++ runtime, Microsoft Distributable Code (THIRD_PARTY_NOTICES.md)`;
  throw new Error(`SOURCE.txt cannot describe ${dll} (no known library and licence)`);
}

// SOURCE.txt for <app>\veyra-headless\ (GPL-3.0 section 6 for Veyra, LGPL-2.1 section 4 for FFmpeg): where the exact
// source is, how the package was built, and each shipped DLL (`shipped`: the closure) with its library and licence.
// `info` is the package's BUILD-INFO.json (inside the digest-pinned zip). Throws rather than describe a package wrongly.
export function veyraSourceText(pinIn, info, shipped) {
  const pin = parseVeyraPin(pinIn);
  plainObject(info, 'BUILD-INFO.json');
  if (typeof info.commit !== 'string' || !HEX40.test(info.commit)) throw new Error('BUILD-INFO.json has no commit');
  const headless = pin.tag ? HEADLESS_TAG.exec(pin.tag) : null;
  if (headless && !info.commit.startsWith(headless[1])) throw new Error(`${pin.asset} was built from ${info.commit}, not the commit ${pin.tag} names`);
  if (!Array.isArray(shipped)) throw new Error('veyraSourceText: no list of shipped DLLs');
  const features = ffmpegFeatures(info);
  const sourceUrl = veyraFfmpegSourceUrl(pin, info);
  if (typeof info.vcpkgCommit !== 'string' || !HEX40.test(info.vcpkgCommit)) throw new Error('BUILD-INFO.json has no vcpkgCommit');
  // sdks is the fork's C:\sdk-manifest.json: {"sdks": [{name, repo, commit}, ...]} (a bare array is accepted too).
  const sdkList = Array.isArray(info.sdks) ? info.sdks : Array.isArray(info.sdks?.sdks) ? info.sdks.sdks : [];
  const versions = {
    ffmpeg: vcpkgVersion(info, 'ffmpeg'),
    dav1d: null,
    zlib: () => vcpkgVersion(info, 'zlib'),
    dovi: () => {
      const sdk = sdkList.find((x) => x && typeof x.name === 'string' && /^libdovi \d/.test(x.name));
      const m = sdk ? /^libdovi (\d{1,4}\.\d{1,4}\.\d{1,4})/.exec(sdk.name) : null;
      if (!m) throw new Error('BUILD-INFO.json names no libdovi version (sdks); SOURCE.txt cannot describe the shipped dovi.dll');
      return `${m[1]} (quietvoid/dovi_tool${typeof sdk.commit === 'string' && HEX40.test(sdk.commit) ? ` at ${sdk.commit}` : ''})`;
    },
  };
  if (shipped.some((d) => /^dav1d\.dll$/i.test(d))) versions.dav1d = vcpkgVersion(info, 'dav1d');
  const lines = [...shipped].sort((a, b) => a.localeCompare(b)).map((d) => `  ${dllLine(d, versions)}`);
  const ffmpegShipped = shipped.some((d) => /^(avcodec|avformat|avutil|swresample|swscale)-\d+\.dll$/i.test(d));
  const fork = `https://github.com/${pin.repo}`;
  return [
    `${VEYRA_EXE} is a modified build of Veyra, a separate program licensed under the GPL-3.0 (see LICENSE).`,
    'CertiFried Studio starts it to show Veyra\'s output; it is not part of CertiFried Studio\'s own code.',
    `Source code: ${fork}/tree/${pin.tag} (commit ${info.commit})`,
    `Built by:    ${fork}/releases/tag/${pin.tag} (the fork's .github/workflows/windows-build.yml)`,
    `Package:     ${pin.asset} (sha256 ${pin.sha256})`,
    '',
    'Libraries in this folder (licence texts in licenses\\ and THIRD_PARTY_NOTICES.md, exact build in BUILD-INFO.json):',
    ...lines,
    ...(ffmpegShipped ? [
      '',
      `FFmpeg ${versions.ffmpeg} is LGPL-2.1-or-later as built: vcpkg ${info.vcpkgCommit}, features ${features.join(', ')}`,
      '(no GPL or nonfree part). Its complete corresponding source (the upstream archive and the vcpkg port with every',
      `patch) is on the same release: ${sourceUrl}`,
      'You may replace these FFmpeg DLLs with your own build of the same FFmpeg version.',
    ] : []),
    '',
    'No NVIDIA (NGX, DLSS), AMD FidelityFX or Intel XeSS runtime is included; they are loaded from your own Veyra install.',
    '',
  ].join('\r\n');
}

// Whether a URL answers 200 to HEAD (redirects followed): the release really hosts the file SOURCE.txt names.
// Dropped connections are tried again like downloads.
export async function checkHosted(fetchImpl, url, { retryDelayMs = 5000, log = () => {} } = {}) {
  for (let attempt = 1; ; attempt++) {
    let res;
    try {
      res = await fetchImpl(url, { method: 'HEAD', redirect: 'follow' });
    } catch (e) {
      if (attempt >= DOWNLOAD_ATTEMPTS) throw new Error(`${shown(url)}: ${why(e)} after ${attempt} attempts`);
      log(`${shown(url)}: attempt ${attempt} of ${DOWNLOAD_ATTEMPTS} failed: ${why(e)}; trying again`);
      await new Promise((r) => setTimeout(r, retryDelayMs * 2 ** (attempt - 1)));
      continue;
    }
    if (res.status === 200) return;
    if (res.status >= 500 && attempt < DOWNLOAD_ATTEMPTS) {
      await new Promise((r) => setTimeout(r, retryDelayMs * 2 ** (attempt - 1)));
      continue;
    }
    throw new Error(`${shown(url)} is not hosted (HTTP ${res.status}); SOURCE.txt would name a missing file`);
  }
}

// The app's watcher: the compare API's answer for <pinned>...<candidate commit>. The candidate must contain the pinned
// commit (status "ahead" or "identical"); otherwise it may lack what the app relies on (e.g. --runtime-root).
export function checkAncestry(cmp, base, head) {
  plainObject(cmp, 'compare');
  if (cmp.status === 'ahead' || cmp.status === 'identical') return;
  throw new Error(`${head} does not contain the pinned ${base} (GitHub compare status ${show(cmp.status)}); not pinned`);
}

// ── the app's watcher: is there a newer fork prerelease? ────────────────────────────────────

export function compareForkTags(a, b) {
  const pa = FORK_TAG.exec(a);
  const pb = FORK_TAG.exec(b);
  if (!pa || !pb) throw new Error(`not a fork release tag: ${show(pa ? b : a)}`);
  for (let i = 1; i <= 4; i++) {
    const d = Number(pa[i]) - Number(pb[i]);
    if (d) return d;
  }
  return 0;
}

// The newest non-draft certifried-v<x.y.z>-<n> release of a GitHub releases list: {tag, assets} or null.
export function latestForkRelease(releases) {
  if (!Array.isArray(releases)) throw new Error('releases: not an array');
  let best = null;
  for (const r of releases) {
    if (!r || typeof r !== 'object' || r.draft !== false || typeof r.tag_name !== 'string' || !FORK_TAG.test(r.tag_name)) continue;
    if (!best || compareForkTags(r.tag_name, best.tag) > 0) best = { tag: r.tag_name, assets: r.assets };
  }
  return best;
}

// Whether the pin should move to the newest fork release, and to what. A run pin or a certifried-headless-<commit> pin
// moves to any watcher release (those are published only after a green build of certifried synced onto an upstream tag);
// a watcher tag pin only to a newer tag.
export function veyraBump(pinIn, releases) {
  const pin = parseVeyraPin(pinIn);
  const latest = latestForkRelease(releases);
  if (!latest) return { bump: false, reason: `no certifried-v<x.y.z>-<n> release in ${pin.repo}` };
  if (pin.tag && FORK_TAG.test(pin.tag)) {
    const c = compareForkTags(latest.tag, pin.tag);
    if (c === 0) return { bump: false, reason: `up to date: the pin is ${pin.tag}, the newest fork release` };
    if (c < 0) return { bump: false, reason: `the pin ${pin.tag} is newer than the newest fork release ${latest.tag}` };
  }
  const zips = (Array.isArray(latest.assets) ? latest.assets : []).filter((a) => a && typeof a.name === 'string' && /\.zip$/i.test(a.name));
  if (zips.length !== 1) throw new Error(`fork release ${latest.tag} must have exactly one .zip asset, it has ${zips.length}`);
  const m = typeof zips[0].digest === 'string' ? /^sha256:([0-9a-f]{64})$/.exec(zips[0].digest) : null;
  if (!m) throw new Error(`fork release ${latest.tag}: ${show(zips[0].name)} has no sha256 digest`);
  const sources = (Array.isArray(latest.assets) ? latest.assets : []).filter((a) => a && typeof a.name === 'string' && FFMPEG_SOURCE.test(a.name));
  if (sources.length !== 1) throw new Error(`fork release ${latest.tag} must have exactly one FFmpeg-<version>-source.tar.gz asset (FFmpeg's corresponding source), it has ${sources.length}`);
  const next = parseVeyraPin({ repo: pin.repo, tag: latest.tag, asset: zips[0].name, sha256: m[1] });
  const reason = pin.tag && FORK_TAG.test(pin.tag) ? `${next.tag} is newer than ${pin.tag}` : `${next.tag} replaces ${pin.tag ?? `run ${pin.runId}`}`;
  return { bump: true, ...next, reason };
}
