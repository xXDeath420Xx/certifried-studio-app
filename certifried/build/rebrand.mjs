#!/usr/bin/env node
// CLI for the build-time rebrand transformer.
//   node certifried/build/rebrand.mjs --check    report rule status, write nothing
//   node certifried/build/rebrand.mjs --apply    apply all rules (all-or-nothing)
//   node certifried/build/rebrand.mjs --report   list "obs-studio / "OBS literals in frontend/
// Options: --root <dir> (default: repo root), --rules <file> (default: certifried/build/rebrand-rules.json)
// Exit codes: 0 ok, 2 any mismatch, missing file or other error (bad rules file, read/write failure), 1 usage error.
import { readdirSync, readFileSync } from 'node:fs';
import { join, relative, extname, basename } from 'node:path';
import { fileURLToPath } from 'node:url';
import { applyRules, loadRules } from './rebrand-lib.mjs';

const DEFAULT_ROOT = fileURLToPath(new URL('../../', import.meta.url));
const DEFAULT_RULES = fileURLToPath(new URL('./rebrand-rules.json', import.meta.url));
const REPORT_EXT = new Set(['.c', '.cpp', '.h', '.hpp', '.m', '.mm', '.ui', '.qrc', '.rc', '.in', '.cmake', '.txt', '.ini', '.json', '.plist', '.qss', '.ovt']);
// A line is reported when it has a string literal that starts with OBS or contains obs-studio
// (covers "obs-studio/..., "/obs-studio/..., "obs-studio\\... and L"...obs-studio...).
const STRING_LITERAL = /"(?:[^"\\\n]|\\.)*"/g;
const reportable = (line) => (line.match(STRING_LITERAL) ?? []).some((s) => s.startsWith('"OBS') || s.includes('obs-studio'));

function parseArgs(argv) {
  const opts = { mode: null, root: DEFAULT_ROOT, rules: DEFAULT_RULES };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === '--apply' || a === '--check' || a === '--report') {
      if (opts.mode) throw new Error('give exactly one of --apply, --check, --report');
      opts.mode = a.slice(2);
    } else if (a === '--root' || a === '--rules') {
      const v = argv[++i];
      if (v === undefined) throw new Error(`${a} needs a value`);
      opts[a.slice(2)] = v;
    } else throw new Error(`unknown argument: ${a}`);
  }
  if (!opts.mode) throw new Error('give one of --apply, --check, --report');
  return opts;
}

function* walk(dir) {
  for (const entry of readdirSync(dir, { withFileTypes: true })) {
    const p = join(dir, entry.name);
    if (entry.isDirectory()) yield* walk(p);
    else if (entry.isFile()) yield p;
  }
}

function report(root) {
  const lines = [];
  const frontend = join(root, 'frontend');
  for (const file of walk(frontend)) {
    if (!REPORT_EXT.has(extname(file).toLowerCase())) continue;
    const rel = relative(root, file).split('\\').join('/');
    // Of the translations, only en-US is the source of truth; the rest follow it.
    if (rel.startsWith('frontend/data/locale/') && basename(file) !== 'en-US.ini') continue;
    readFileSync(file, 'utf8').split(/\r?\n/).forEach((text, i) => {
      if (reportable(text)) lines.push(`${rel}:${i + 1}: ${text.trim()}`);
    });
  }
  return lines;
}

function main(argv) {
  let opts;
  try { opts = parseArgs(argv); } catch (e) {
    console.error(`rebrand: ${e.message}`);
    return 1;
  }
  if (opts.mode === 'report') {
    const lines = report(opts.root);
    for (const l of lines) console.log(l);
    console.log(`${lines.length} lines`);
    return 0;
  }
  const rules = loadRules(opts.rules);
  const { ok, results } = applyRules(opts.root, rules, { write: opts.mode === 'apply' });
  for (const r of results) console.log(`${r.id} ${r.file} ${r.status}`);
  const counts = results.reduce((m, r) => ({ ...m, [r.status]: (m[r.status] ?? 0) + 1 }), {});
  console.log(`${results.length} rules: ${Object.entries(counts).map(([k, v]) => `${v} ${k}`).join(', ')}`);
  if (!ok) {
    const byId = new Map(rules.map((r) => [r.id, r]));
    console.log('FAILED (nothing written). id file expected found:');
    for (const r of results.filter((x) => x.status === 'mismatch')) {
      const rule = byId.get(r.id) ?? {};
      const expected = rule.fileFrom !== undefined ? 1 : rule.count;
      console.log(`${r.id} ${r.file} ${expected} ${r.found}${r.error ? ` (${r.error})` : ''}`);
    }
    return 2;
  }
  if (opts.mode === 'apply') console.log('applied');
  return 0;
}

try {
  process.exitCode = main(process.argv.slice(2));
} catch (e) {
  console.error(`rebrand: ${String(e?.message ?? e).split(/\r?\n/)[0]}`);
  process.exitCode = 2;
}
