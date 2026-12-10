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
