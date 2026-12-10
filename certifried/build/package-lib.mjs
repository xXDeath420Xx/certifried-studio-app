// Pure helpers for the official-binary overlay packager.
import { createHash } from 'node:crypto';
import { createReadStream } from 'node:fs';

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
