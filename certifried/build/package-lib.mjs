// Pure helpers for the official-binary overlay packager.
import { createHash } from 'node:crypto';
import { createReadStream } from 'node:fs';
import { resolve, relative, isAbsolute, parse } from 'node:path';

const GPU_MARKER = Buffer.from('D3D11 GPU priority setup success', 'latin1');

// True when the DLL was compiled with GPU_PRIORITY_VAL (OBS's GPU-priority feature).
export function hasGpuPriority(buf) {
  return buf.includes(GPU_MARKER);
}

// Streams the file (the official zip is ~236 MB); lowercase hex.
export function sha256File(path) {
  return new Promise((resolve, reject) => {
    const hash = createHash('sha256');
    const s = createReadStream(path);
    s.on('error', reject);
    s.on('data', (c) => hash.update(c));
    s.on('end', () => resolve(hash.digest('hex')));
  });
}

// "*" matches within one path segment, "**" matches across segments (so "dir/**" is the whole subtree).
export function globToRegExp(glob) {
  let re = '';
  for (let i = 0; i < glob.length; i++) {
    const c = glob[i];
    if (c === '*') {
      if (glob[i + 1] === '*') { re += '.*'; i++; } else re += '[^/]*';
    } else re += c.replace(/[.+?^${}()|[\]\\]/g, '\\$&');
  }
  return new RegExp(`^${re}$`);
}

const matcher = (patterns) => {
  const res = patterns.map(globToRegExp);
  return (p) => res.some((r) => r.test(p));
};

// All paths are relative to the zip content root, with forward slashes.
export function planOverlay(officialFiles, builtFiles, ours, required) {
  const errors = [];
  const isAdd = matcher(ours.add ?? []);
  const isRemove = matcher(ours.remove ?? []);
  const official = new Set(officialFiles);

  for (const r of required) {
    if (!official.has(r)) errors.push(`required official file missing from the official zip: ${r}`);
    if (isRemove(r)) errors.push(`required official file would be deleted by a "remove" pattern: ${r}`);
    if (isAdd(r)) errors.push(`required official file would be overwritten by an "add" pattern: ${r}`);
  }
  for (const pattern of ours.add ?? []) {
    if (!builtFiles.some(matcher([pattern]))) errors.push(`add pattern matches nothing in the build: ${pattern}`);
  }

  const fromBuild = builtFiles.filter(isAdd);
  const removed = officialFiles.filter(isRemove);
  // An add pattern replaces what it covers: official files under it are dropped, not mixed in.
  const fromOfficial = officialFiles.filter((p) => !isRemove(p) && !isAdd(p));
  return { fromOfficial, fromBuild, removed, errors };
}

// True when `dir` equals `other` or is an ancestor of it.
const coversPath = (dir, other) => {
  const rel = relative(dir, other);
  return rel === '' || (!rel.startsWith('..') && !isAbsolute(rel));
};

export const OUT_MARKER = '.certifried-package-out';

// Returns an error string when it is unsafe to delete/replace `out`, otherwise null.
// `protect` lists paths that `out` must neither equal nor contain (cwd, repo root, build dir, official zip/dir).
// `dirState`: { exists, nonEmpty, hasMarker } of `out` as found on disk.
export function checkOutDir(out, protect, dirState) {
  if (typeof out !== 'string' || out.trim() === '') return '--out is empty';
  const abs = resolve(out);
  if (parse(abs).root === abs) return `--out is a filesystem root: ${abs}`;
  for (const [name, p] of Object.entries(protect)) {
    if (p && coversPath(abs, resolve(p))) return `--out (${abs}) equals or contains ${name} (${resolve(p)})`;
  }
  if (dirState.exists && dirState.nonEmpty && !dirState.hasMarker) {
    return `--out (${abs}) is non-empty and has no ${OUT_MARKER} marker; refusing to delete it`;
  }
  return null;
}

// ---------------------------------------------------------------- the wake listener (wake-to-open Task 6b)

// Where certifried-wake.exe and what it loads go in the package (certifried/wake/CMakeLists.txt installs them there).
const WAKE_BIN = 'bin/64bit';
const WAKE_MODEL = `${WAKE_BIN}/wake-model`;
// Ruling R12: the licence texts of sherpa-onnx (Apache-2.0, also the model's) and onnxruntime (MIT, and its notices),
// committed in certifried/wake/licenses and pinned in sherpa-pin.json "licenses".
const WAKE_LICENSES = `${WAKE_BIN}/wake-licenses`;
// The runtime DLLs it loads: certifried-wake.exe imports sherpa-onnx-c-api.dll, which imports onnxruntime.dll.
// onnxruntime_providers_shared.dll is only loaded for a shared execution provider (CUDA, TensorRT, ...); the listener
// uses the CPU provider, so it is not shipped (Task 6b report: dumpbin /dependents, and a --file run without it).
const WAKE_DLLS = ['sherpa-onnx-c-api.dll', 'onnxruntime.dll'];
const WAKE_MODEL_PARTS = ['encoder', 'decoder', 'joiner'];

// Package path -> pinned sha256 (null for certifried-wake.exe, which this repo builds) of every file the listener needs,
// from certifried/wake/sherpa-pin.json: the two DLLs, and in wake-model\ the int8 encoder, decoder and joiner,
// tokens.txt and the committed bpe.vocab (ruling R7: the model archive has none; pinned as bpeVocab), and in
// wake-licenses\ the pinned licence texts (R12). Throws when the pin lacks one of them.
export function wakeExpectedFiles(pin) {
  const out = new Map([[`${WAKE_BIN}/certifried-wake.exe`, null]]);
  const need = (sha, what) => {
    if (typeof sha !== 'string' || !/^[0-9a-f]{64}$/.test(sha)) throw new Error(`sherpa-pin.json has no sha256 for ${what}`);
    return sha;
  };
  for (const dll of WAKE_DLLS) out.set(`${WAKE_BIN}/${dll}`, need(pin?.sherpaOnnx?.files?.[`lib/${dll}`], `lib/${dll}`));
  const modelFiles = Object.keys(pin?.model?.files ?? {});
  for (const part of WAKE_MODEL_PARTS) {
    const name = modelFiles.find((f) => f.startsWith(`${part}-`) && f.endsWith('.int8.onnx'));
    if (!name) throw new Error(`sherpa-pin.json has no int8 ${part} model file`);
    out.set(`${WAKE_MODEL}/${name}`, need(pin.model.files[name], name));
  }
  out.set(`${WAKE_MODEL}/tokens.txt`, need(pin?.model?.files?.['tokens.txt'], 'tokens.txt'));
  out.set(`${WAKE_MODEL}/bpe.vocab`, need(pin?.bpeVocab?.sha256, 'bpe.vocab (bpeVocab)'));
  const licenses = Object.entries(pin?.licenses?.files ?? {});
  if (!licenses.length) throw new Error('sherpa-pin.json has no licence texts (licenses)');
  for (const [name, f] of licenses) out.set(`${WAKE_LICENSES}/${name}`, need(f?.sha256, `licence ${name}`));
  return out;
}

// Errors for the packaged wake files: `files` lists every packaged path, `digests` maps package path -> sha256 of the
// packaged file. Every expected file must be there with its pinned digest, wake-model\ and wake-licenses\ must hold
// nothing else, and the DLL the listener never loads must not be shipped. [] when all is well.
export function checkWakeFiles(files, digests, pin) {
  const errors = [];
  const expected = wakeExpectedFiles(pin);
  const have = new Set(files);
  for (const [p, sha] of expected) {
    if (!have.has(p)) errors.push(`wake listener file missing from the package: ${p}`);
    else if (sha && digests[p] !== sha) errors.push(`wake listener file ${p}: sha256 ${digests[p] ?? '(not computed)'} is not the pinned ${sha}`);
  }
  for (const p of files) {
    if (p.startsWith(`${WAKE_MODEL}/`) && !expected.has(p)) errors.push(`wake-model holds a file the listener does not use: ${p}`);
    if (p.startsWith(`${WAKE_LICENSES}/`) && !expected.has(p)) errors.push(`wake-licenses holds a file that is not pinned: ${p}`);
  }
  if (have.has(`${WAKE_BIN}/onnxruntime_providers_shared.dll`)) errors.push(`not needed by the wake listener, must not be shipped: ${WAKE_BIN}/onnxruntime_providers_shared.dll`);
  return errors;
}
