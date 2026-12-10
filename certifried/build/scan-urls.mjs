#!/usr/bin/env node
// Scans the binaries WE build (after packaging) for obsproject.com URLs. Fails on any URL not in allowed-urls.json.
//   node certifried/build/scan-urls.mjs <package dir> [--allowed <file>]
// Scope: .exe/.dll paths marked "ours" in <package dir>/certifried-manifest.json. Official files are unmodified upstream.
// Exit codes: 0 clean, 1 violations (one "file<TAB>url" line each on stdout), 2 usage or manifest error (one line on stderr).
import { readFileSync, existsSync, statSync } from 'node:fs';
import { join, dirname, resolve, isAbsolute, relative } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));

// URL characters (RFC 3986 reserved + unreserved + "%"). Quotes, angle brackets, backslash, space and controls end a URL.
const URL_RE = /https?:\/\/[A-Za-z0-9\-._~:/?#[\]@!$&*+,;=%]+/g;

const urlsIn = (text) => [...text.matchAll(URL_RE)].map((m) => m[0].replace(/[.,;:!?]+$/, ''));

// Both encodings. UTF-16LE strings start at an even or an odd file offset, so decode from offset 0 and from offset 1.
export function extractUrls(buf) {
  const found = new Set(urlsIn(buf.toString('latin1')));
  for (const start of [0, 1]) {
    for (const u of urlsIn(buf.subarray(start).toString('utf16le'))) found.add(u);
  }
  return [...found];
}

function hostOf(url) {
  const authority = url.replace(/^https?:\/\//i, '').split(/[/?#]/, 1)[0];
  const hostPort = authority.slice(authority.lastIndexOf('@') + 1);
  return hostPort.replace(/:\d*$/, '').replace(/\.$/, '').toLowerCase();
}

const isObsHost = (h) => h === 'obsproject.com' || h.endsWith('.obsproject.com');

// allowed: [{url, reason}]. Exact string match on the URL; only the host check is case-insensitive.
export function findViolations(urlsByFile, allowed) {
  const ok = new Set(allowed.map((a) => a.url));
  const out = [];
  for (const [file, urls] of Object.entries(urlsByFile)) {
    for (const url of urls) {
      if (isObsHost(hostOf(url)) && !ok.has(url)) out.push({ file, url });
    }
  }
  return out;
}

class UsageError extends Error {}

function parseArgs(argv) {
  const opts = { allowed: join(here, 'allowed-urls.json') };
  const rest = [];
  for (let i = 0; i < argv.length; i++) {
    if (argv[i] === '--allowed') {
      if (argv[i + 1] === undefined) throw new UsageError('--allowed needs a value');
      opts.allowed = argv[++i];
    } else if (argv[i].startsWith('--')) throw new UsageError(`unknown argument: ${argv[i]}`);
    else rest.push(argv[i]);
  }
  if (rest.length !== 1) throw new UsageError('usage: scan-urls.mjs <package dir> [--allowed <file>]');
  opts.dir = resolve(rest[0]);
  return opts;
}

function readJson(path, what) {
  let text;
  try { text = readFileSync(path, 'utf8'); } catch (e) { throw new UsageError(`cannot read ${what}: ${path}`); }
  try { return JSON.parse(text); } catch (e) { throw new UsageError(`${what} is not valid JSON: ${path}`); }
}

function run(argv) {
  const { dir, allowed: allowedPath } = parseArgs(argv);
  const manifest = readJson(join(dir, 'certifried-manifest.json'), 'manifest');
  const files = manifest?.files;
  if (files === null || typeof files !== 'object' || Array.isArray(files)) {
    throw new UsageError('manifest has no "files" object');
  }
  const allowed = readJson(allowedPath, 'allowlist');
  if (!Array.isArray(allowed) || allowed.some((a) => typeof a?.url !== 'string')) {
    throw new UsageError(`allowlist must be an array of {url, reason}: ${allowedPath}`);
  }

  const urlsByFile = {};
  for (const [rel, kind] of Object.entries(files)) {
    if (kind !== 'ours' || !/\.(exe|dll)$/i.test(rel)) continue;
    const full = resolve(dir, rel);
    const r = relative(dir, full);
    if (isAbsolute(rel) || r.startsWith('..') || isAbsolute(r)) throw new UsageError(`manifest path escapes the package: ${rel}`);
    if (!existsSync(full) || !statSync(full).isFile()) throw new UsageError(`manifest lists a missing file: ${rel}`);
    urlsByFile[rel] = extractUrls(readFileSync(full));
  }

  const violations = findViolations(urlsByFile, allowed);
  for (const v of violations) console.log(`${v.file}\t${v.url}`);
  return violations.length ? 1 : 0;
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  try {
    process.exitCode = run(process.argv.slice(2));
  } catch (e) {
    if (!(e instanceof UsageError)) throw e;
    console.error(e.message);
    process.exitCode = 2;
  }
}
