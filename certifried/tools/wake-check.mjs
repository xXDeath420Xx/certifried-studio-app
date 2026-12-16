#!/usr/bin/env node
// wake-to-open Task 8: the accuracy check of the wake listener. Runs `certifried-wake.exe --file <wav>` over every
// file of a manifest and prints, per category and condition, how many open phrases were caught and how many times it
// fired where it must not. Exit 1 when the result is below the pass mark (plan Global Constraints):
//   >= 90% of the phrase takes caught, in every condition (clean, and with game audio), from 3+ voices x 5+ takes each;
//   zero fires on the near-miss list and on 1 h (or more) of game/stream audio.
// --file never opens the mic, starts nothing, takes no mutex and writes no log file (certifried/wake/src/main.cpp).
//
//   node certifried/tools/wake-check.mjs --exe <certifried-wake.exe> --manifest <manifest.json>
//        [--threshold <f>] [--score <f>] [--model <dir>] [--lead <word>] [--jobs <n>] [--json <out.json>]
// --threshold / --score / --model / --lead are passed to the exe as they are (unset: the exe's own defaults).
// Exit codes: 0 pass, 1 below the pass mark, 2 usage, a bad manifest, or a run of the exe that failed.
//
// The manifest (certifried/wake/tests/corpus/corpus-mix.mjs writes one):
//   { "version": 1, "files": [ { "path": "<wav, relative to the manifest>", "category": "phrase" | "variant" |
//     "near-miss" | "background", "condition": "clean" | "game" | ..., "expect": <open phrases in it>,
//     "voice": "<id>" (phrase files), "style": "<how it is said>" (optional), "seconds": <length> (optional; read from
//     the WAV when missing), ... } ] }
// "phrase" and "near-miss" and "background" are gated; "variant" (the other phrase tails) is only reported. The phrase
// hit rate is also reported per style (or per take when there is no style), against the same 90%; that breakdown is
// for reading the result, the gate stays the per-condition one.
import { spawn } from 'node:child_process';
import { openSync, readSync, closeSync, readFileSync, writeFileSync, existsSync } from 'node:fs';
import { cpus } from 'node:os';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

export const PASS_MARK = { minHitRate: 0.9, minVoices: 3, minTakesPerVoice: 5, maxFalseFires: 0, minBackgroundSeconds: 3600 };
export const CATEGORIES = ['phrase', 'variant', 'near-miss', 'background'];
const MUST_STAY_QUIET = ['near-miss', 'background'];

// Throws an Error naming the first problem. Paths are resolved against baseDir.
export function parseManifest(text, baseDir) {
  let m;
  try {
    m = JSON.parse(text);
  } catch (e) {
    throw new Error(`manifest is not JSON: ${e.message}`);
  }
  if (!m || m.version !== 1 || !Array.isArray(m.files) || m.files.length === 0) throw new Error('manifest needs "version": 1 and a non-empty "files" array');
  const seen = new Set();
  const files = m.files.map((f, i) => {
    const where = `files[${i}]`;
    if (!f || typeof f.path !== 'string' || f.path === '') throw new Error(`${where}: "path" missing`);
    if (!CATEGORIES.includes(f.category)) throw new Error(`${where}: "category" must be one of ${CATEGORIES.join(', ')}`);
    if (typeof f.condition !== 'string' || f.condition === '') throw new Error(`${where}: "condition" missing`);
    if (!Number.isInteger(f.expect) || f.expect < 0) throw new Error(`${where}: "expect" must be a whole number >= 0`);
    if (MUST_STAY_QUIET.includes(f.category) && f.expect !== 0) throw new Error(`${where}: a ${f.category} file must expect 0 hits`);
    if ((f.category === 'phrase' || f.category === 'variant') && f.expect < 1) throw new Error(`${where}: a ${f.category} file must expect at least 1 hit`);
    if (f.category === 'phrase' && (typeof f.voice !== 'string' || f.voice === '')) throw new Error(`${where}: a phrase file needs "voice"`);
    if (f.seconds !== undefined && !(typeof f.seconds === 'number' && f.seconds >= 0)) throw new Error(`${where}: "seconds" must be a number >= 0`);
    if (f.style !== undefined && (typeof f.style !== 'string' || f.style === '')) throw new Error(`${where}: "style" must be a non-empty string`);
    const abs = resolve(baseDir, f.path);
    if (seen.has(abs)) throw new Error(`${where}: ${f.path} is listed twice`);
    seen.add(abs);
    return { ...f, abs };
  });
  return { files };
}

// The exe's stdout: one "hit <seconds> <keyword>" line per hit. Anything else is returned in `other`.
export function parseHits(stdout) {
  const hits = [], other = [];
  for (const line of String(stdout ?? '').split(/\r?\n/)) {
    if (line.trim() === '') continue;
    const m = /^hit (\d+(?:\.\d+)?) (\S+)$/.exec(line.trim());
    if (m) hits.push({ seconds: Number(m[1]), keyword: m[2] });
    else other.push(line);
  }
  return { hits, other };
}

export function buildArgs(file, { threshold, score, model, lead } = {}) {
  const a = ['--file', file];
  if (threshold !== undefined) a.push('--threshold', String(threshold));
  if (score !== undefined) a.push('--score', String(score));
  if (model !== undefined) a.push('--model', model);
  if (lead !== undefined) a.push('--lead', lead);
  return a;
}

// Seconds of audio in a PCM WAV, from its header (fmt byte rate and data size).
export function wavSeconds(buf) {
  if (buf.toString('latin1', 0, 4) !== 'RIFF' || buf.toString('latin1', 8, 12) !== 'WAVE') return null;
  let off = 12, byteRate = 0;
  while (off + 8 <= buf.length) {
    const id = buf.toString('latin1', off, off + 4), size = buf.readUInt32LE(off + 4);
    if (id === 'fmt ' && off + 20 <= buf.length) byteRate = buf.readUInt32LE(off + 16);
    if (id === 'data') return byteRate ? size / byteRate : null;
    off += 8 + size + (size & 1);
  }
  return null;
}

function readWavSeconds(file) {
  const fd = openSync(file, 'r');
  try {
    const head = Buffer.alloc(4096);
    const n = readSync(fd, head, 0, head.length, 0);
    return wavSeconds(head.subarray(0, n));
  } finally {
    closeSync(fd);
  }
}

// files: parseManifest's; results: Map abs path -> { hits: [{seconds, keyword}] }.
export function score(files, results, mark = PASS_MARK) {
  const groups = new Map(), voices = new Map(), styleMap = new Map(), misses = [], fires = [], duplicates = [];
  let backgroundSeconds = 0;
  for (const f of files) {
    const hits = results.get(f.abs)?.hits ?? [];
    const key = `${f.category}/${f.condition}`;
    const g = groups.get(key) ?? { category: f.category, condition: f.condition, files: 0, expected: 0, caught: 0, falseFires: 0, seconds: 0 };
    g.files++;
    g.seconds += f.seconds ?? 0;
    if (f.expect > 0) {
      const caught = Math.min(hits.length, f.expect);
      g.expected += f.expect;
      g.caught += caught;
      if (caught < f.expect) misses.push({ path: f.path, category: f.category, condition: f.condition, expect: f.expect, hits: hits.length });
      if (hits.length > f.expect) duplicates.push({ path: f.path, hits });
    } else if (hits.length) {
      g.falseFires += hits.length;
      fires.push({ path: f.path, category: f.category, condition: f.condition, hits });
    }
    if (f.category === 'background') backgroundSeconds += f.seconds ?? 0;
    if (f.category === 'phrase') {
      const name = f.style ?? (f.take !== undefined ? `take ${f.take}` : '(no style)');
      const st = styleMap.get(name) ?? { style: name, expected: 0, caught: 0, byCondition: {} };
      const c = st.byCondition[f.condition] ?? { expected: 0, caught: 0 };
      const caught = Math.min(hits.length, f.expect);
      st.expected += f.expect; st.caught += caught; c.expected += f.expect; c.caught += caught;
      st.byCondition[f.condition] = c;
      styleMap.set(name, st);
      const v = voices.get(f.voice) ?? new Map();
      v.set(f.condition, (v.get(f.condition) ?? 0) + 1);
      voices.set(f.voice, v);
    }
    groups.set(key, g);
  }
  for (const g of groups.values()) g.rate = g.expected ? g.caught / g.expected : null;

  const reasons = [];
  const phrase = [...groups.values()].filter((g) => g.category === 'phrase');
  const conditions = phrase.map((g) => g.condition);
  if (!conditions.includes('clean')) reasons.push('no clean phrase takes');
  if (!conditions.some((c) => c !== 'clean')) reasons.push('no phrase takes with game audio');
  for (const g of phrase) if (g.rate < mark.minHitRate) reasons.push(`phrase/${g.condition}: ${pct(g.rate)} caught, below ${pct(mark.minHitRate)}`);
  if (voices.size < mark.minVoices) reasons.push(`phrase takes from ${voices.size} voice(s), need ${mark.minVoices}`);
  for (const [voice, byCondition] of voices) {
    for (const c of conditions) {
      const n = byCondition.get(c) ?? 0;
      if (n < mark.minTakesPerVoice) reasons.push(`voice ${voice}: ${n} ${c} take(s), need ${mark.minTakesPerVoice}`);
    }
  }
  for (const cat of MUST_STAY_QUIET) {
    const n = [...groups.values()].filter((g) => g.category === cat).reduce((a, g) => a + g.falseFires, 0);
    if (n > mark.maxFalseFires) reasons.push(`${cat}: ${n} false fire(s)`);
    if (![...groups.values()].some((g) => g.category === cat)) reasons.push(`no ${cat} files`);
  }
  if (backgroundSeconds < mark.minBackgroundSeconds) reasons.push(`${(backgroundSeconds / 60).toFixed(1)} min of background audio, need ${mark.minBackgroundSeconds / 60}`);
  const styles = [...styleMap.values()].map((st) => ({ ...st, rate: st.caught / st.expected, meets: st.caught / st.expected >= mark.minHitRate }));
  return { pass: reasons.length === 0, reasons, groups: [...groups.values()], voices: [...voices.keys()], styles, styleSummary: styleSummary(styles), backgroundSeconds, misses, fires, duplicates };
}

// "all N styles >= 90%", or "all styles >= 90% except slow-low-full-stop (1/8)", or "" when there are no styles.
export function styleSummary(styles, mark = PASS_MARK) {
  if (!styles.length) return '';
  const below = styles.filter((st) => st.caught / st.expected < mark.minHitRate);
  const bar = `>= ${pct(mark.minHitRate).replace('.0%', '%')}`;
  if (!below.length) return `all ${styles.length} styles ${bar}`;
  if (below.length === styles.length) return `no style ${bar}`;
  return `all styles ${bar} except ${below.map((st) => `${st.style} (${st.caught}/${st.expected})`).join(', ')}`;
}

function pct(x) {
  return x === null || x === undefined ? 'n/a' : `${(100 * x).toFixed(1)}%`;
}

export function report(s) {
  const out = [];
  for (const g of s.groups) {
    const name = `${g.category}/${g.condition}`.padEnd(24);
    if (g.expected) out.push(`${name} ${String(g.files).padStart(4)} files  caught ${g.caught}/${g.expected} (${pct(g.rate)})`);
    else out.push(`${name} ${String(g.files).padStart(4)} files  ${(g.seconds / 60).toFixed(1).padStart(6)} min  false fires ${g.falseFires}`);
  }
  out.push(`voices: ${s.voices.join(', ')}; background ${(s.backgroundSeconds / 60).toFixed(1)} min`);
  if (s.styles.length) {
    const conds = [...new Set(s.styles.flatMap((st) => Object.keys(st.byCondition)))];
    out.push(`phrase by style (${conds.join(' / ')} / all):`);
    for (const st of s.styles) {
      const parts = conds.map((c) => (st.byCondition[c] ? `${st.byCondition[c].caught}/${st.byCondition[c].expected}` : '-'));
      out.push(`  ${st.style.padEnd(26)} ${parts.map((x) => x.padStart(6)).join(' ')} ${`${st.caught}/${st.expected}`.padStart(6)} (${pct(st.rate)})${st.meets ? '' : '  below 90%'}`);
    }
    out.push(`styles: ${s.styleSummary}`);
  }
  for (const m of s.misses) out.push(`  missed: ${m.path} (${m.hits}/${m.expect})`);
  for (const f of s.fires) out.push(`  FIRED:  ${f.path} ${f.hits.map((h) => `${h.seconds}s ${h.keyword}`).join(', ')}`);
  for (const d of s.duplicates) out.push(`  more hits than phrases (the cooldown absorbs them): ${d.path} ${d.hits.map((h) => `${h.seconds}s`).join(', ')}`);
  out.push(s.pass ? 'PASS: the pass mark holds' : `FAIL: ${s.reasons.join('; ')}`);
  return out.join('\n');
}

function runOne(exe, args) {
  return new Promise((done) => {
    const p = spawn(exe, args, { windowsHide: true, cwd: dirname(exe) });
    let stdout = '', stderr = '';
    p.stdout.on('data', (d) => (stdout += d));
    p.stderr.on('data', (d) => (stderr += d));
    p.on('error', (error) => done({ status: null, stdout, stderr, error }));
    p.on('close', (status) => done({ status, stdout, stderr }));
  });
}

async function runAll(exe, files, opts, jobs) {
  const results = new Map(), failures = [];
  let i = 0;
  async function worker() {
    while (i < files.length) {
      const f = files[i++];
      const run = await runOne(exe, buildArgs(f.abs, opts));
      const { hits, other } = parseHits(run.stdout);
      if (run.error || run.status !== 0 || other.length) failures.push(`${f.path}: ${run.error ? run.error.message : `exit ${run.status}`}${other.length ? `, unexpected output: ${other[0]}` : ''} ${String(run.stderr).trim().split(/\r?\n/).pop() ?? ''}`);
      results.set(f.abs, { hits });
    }
  }
  await Promise.all(Array.from({ length: Math.max(1, jobs) }, worker));
  return { results, failures };
}

export function parseArgs(argv) {
  const o = {}, names = ['exe', 'manifest', 'threshold', 'score', 'model', 'lead', 'jobs', 'json'];
  for (let i = 0; i < argv.length; i++) {
    const name = argv[i].startsWith('--') ? argv[i].slice(2) : null;
    if (!names.includes(name) || i + 1 >= argv.length) throw new Error(`unknown or incomplete option: ${argv[i]}`);
    o[name] = argv[++i];
  }
  if (!o.exe || !o.manifest) throw new Error('--exe and --manifest are needed');
  for (const n of ['threshold', 'score']) if (o[n] !== undefined && !Number.isFinite(Number(o[n]))) throw new Error(`--${n} needs a number`);
  if (o.jobs !== undefined && !(Number.isInteger(Number(o.jobs)) && Number(o.jobs) > 0)) throw new Error('--jobs needs a whole number > 0');
  return o;
}

async function main() {
  let o;
  try {
    o = parseArgs(process.argv.slice(2));
  } catch (e) {
    console.error(`wake-check: ${e.message}\nusage: node certifried/tools/wake-check.mjs --exe <certifried-wake.exe> --manifest <manifest.json> [--threshold f] [--score f] [--model dir] [--lead word] [--jobs n] [--json out.json]`);
    process.exit(2);
  }
  const exe = resolve(o.exe), manifestPath = resolve(o.manifest);
  let files;
  try {
    if (!existsSync(exe)) throw new Error(`no exe at ${exe}`);
    files = parseManifest(readFileSync(manifestPath, 'utf8'), dirname(manifestPath)).files;
    for (const f of files) {
      if (!existsSync(f.abs)) throw new Error(`missing ${f.path}`);
      if (f.seconds === undefined) f.seconds = readWavSeconds(f.abs) ?? 0;
    }
  } catch (e) {
    console.error(`wake-check: ${e.message}`);
    process.exit(2);
  }
  const opts = { threshold: o.threshold, score: o.score, model: o.model && resolve(o.model), lead: o.lead };
  const started = Date.now();
  const { results, failures } = await runAll(exe, files, opts, Number(o.jobs ?? Math.min(8, cpus().length)));
  const s = score(files, results);
  console.log(`wake-check: ${files.length} files, threshold ${o.threshold ?? '(exe default)'}, score ${o.score ?? '(exe default)'}, ${((Date.now() - started) / 1000).toFixed(1)} s`);
  console.log(report(s));
  if (o.json) {
    const perFile = files.map((f) => ({ path: f.path, category: f.category, condition: f.condition, expect: f.expect, hits: results.get(f.abs)?.hits ?? [] }));
    writeFileSync(o.json, JSON.stringify({ threshold: o.threshold ?? null, score: o.score ?? null, pass: s.pass, reasons: s.reasons, groups: s.groups, styles: s.styles, styleSummary: s.styleSummary, backgroundSeconds: s.backgroundSeconds, failures, perFile }, null, 1) + '\n');
  }
  if (failures.length) {
    for (const f of failures) console.error(`wake-check: run failed: ${f}`);
    process.exit(2);
  }
  process.exit(s.pass ? 0 : 1);
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) main();
