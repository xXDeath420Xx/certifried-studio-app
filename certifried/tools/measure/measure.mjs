#!/usr/bin/env node
import { readFileSync, writeFileSync, appendFileSync, mkdirSync, existsSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import os from 'node:os';
import { connectObs, readObsPassword, defaultConfigRoot } from './lib/obs-client.mjs';
import { sampleProcesses } from './lib/processes.mjs';
import { summarize } from './lib/summary.mjs';
import { parseAudioBuffering, readNewestLog } from './lib/obslog.mjs';
import { compare } from './lib/compare.mjs';

const MEASUREMENTS_DIR = fileURLToPath(new URL('../../measurements/', import.meta.url));

// Writes the result JSON and appends a README row. Only whitelisted fields are written.
export function writeOutputs({ label, startedAt, summary, audio, env }, { dir = MEASUREMENTS_DIR, readmePath = join(dir, 'README.md'), date = new Date().toISOString().slice(0, 10) } = {}) {
  if (!/^[A-Za-z0-9._-]+$/.test(label)) throw new Error('label may only contain letters, digits, dot, underscore and hyphen');
  mkdirSync(dir, { recursive: true });
  const fileName = `${date}-${label}.json`;
  const file = join(dir, fileName);
  writeFileSync(file, JSON.stringify({ label, startedAt, summary, audio, env }, null, 2) + '\n');
  const row = `| ${date} | ${label} | ${summary.durationS} | ${summary.renderSkippedPct} | ${summary.outputSkippedPct} | ${summary.recordSkippedPct} | ${summary.avgFrameRenderMs} | ${summary.totalAvgPrivMB} | ${fileName} |\n`;
  const prefix = existsSync(readmePath) && !readFileSync(readmePath, 'utf8').endsWith('\n') ? '\n' : '';
  appendFileSync(readmePath, prefix + row);
  return { file };
}

function parseArgs(argv) {
  const flags = {}, positional = [];
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a.startsWith('--')) {
      const name = a.slice(2);
      const next = argv[i + 1];
      if (['label', 'minutes', 'interval', 'url'].includes(name)) flags[name] = argv[++i];
      else if (name === 'password-from-obs-config') {
        flags[name] = true;
        if (next !== undefined && !next.startsWith('--')) { flags.configRoot = next; i++; }
      } else flags[name] = true;
    } else positional.push(a);
  }
  return { flags, positional };
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function run(flags) {
  if (!flags.label) throw new Error('--label is required');
  const minutes = Number(flags.minutes ?? 20), interval = Number(flags.interval ?? 5);
  if (!(minutes > 0) || !(interval > 0)) throw new Error('--minutes and --interval must be positive numbers');
  const url = flags.url ?? 'ws://127.0.0.1:42069';
  const configRoot = flags.configRoot ?? defaultConfigRoot();
  const password = flags['password-from-obs-config'] ? readObsPassword(configRoot) : undefined;
  const client = await connectObs({ url, password });
  const cores = os.availableParallelism();
  const startedAt = new Date().toISOString();
  const t0 = Date.now(), end = t0 + minutes * 60000;
  const samples = [];
  try {
    while (true) {
      const stats = await client.request('GetStats');
      let record = null;
      try { const r = await client.request('GetRecordStatus'); if (r.outputActive) record = r; } catch {}
      samples.push({ t: Date.now(), stats, record, procs: await sampleProcesses() });
      if (Date.now() + interval * 1000 > end) break;
      await sleep(interval * 1000);
    }
  } finally { client.close(); }
  const summary = summarize(samples, cores);
  const audio = parseAudioBuffering(readNewestLog(join(configRoot, 'logs')));
  const { file } = writeOutputs({ label: flags.label, startedAt, summary, audio, env: { cores, os: `${os.platform()} ${os.release()}` } });
  console.log(`wrote ${file}`);
}

function runCompare(positional, flags) {
  const [b, c] = positional;
  if (!b || !c) throw new Error('usage: compare <baseline.json> <candidate.json> [--require-ram-below]');
  const base = JSON.parse(readFileSync(b, 'utf8')).summary;
  const cand = JSON.parse(readFileSync(c, 'utf8')).summary;
  const { pass, reasons } = compare(base, cand, { requireRamBelow: !!flags['require-ram-below'] });
  console.log(pass ? 'PASS' : 'FAIL');
  for (const r of reasons) console.log(`- ${r}`);
  return pass ? 0 : 1;
}

async function main(argv) {
  const [mode, ...rest] = argv;
  const { flags, positional } = parseArgs(rest);
  if (mode === 'run') { await run(flags); return 0; }
  if (mode === 'compare') return runCompare(positional, flags);
  console.error('usage: measure.mjs run --label <name> [--minutes 20] [--interval 5] [--url ws://127.0.0.1:42069] [--password-from-obs-config [<config root>]]\n       measure.mjs compare <baseline.json> <candidate.json> [--require-ram-below]');
  return 2;
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  main(process.argv.slice(2)).then((code) => { process.exitCode = code; }, (e) => { console.error(`error: ${e.message}`); process.exitCode = 1; });
}
