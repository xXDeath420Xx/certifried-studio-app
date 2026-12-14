#!/usr/bin/env node
import { readFileSync, writeFileSync, mkdirSync, existsSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import os from 'node:os';
import { connectObs, readObsPassword, defaultConfigRoot } from './lib/obs-client.mjs';
import { sampleProcesses } from './lib/processes.mjs';
import { summarize } from './lib/summary.mjs';
import { parseAudioBuffering, readNewestLog } from './lib/obslog.mjs';
import { compare } from './lib/compare.mjs';
import { withReconnect } from './lib/reconnect.mjs';

const MEASUREMENTS_DIR = fileURLToPath(new URL('../../measurements/', import.meta.url));

// The README's measurement table is the first block of lines starting with "|" whose first line starts with
// "| date |". Final review m11 (5.5b M2): a new row goes right after that table's last row, not at the end of the file
// (which by now is a checklist). Without such a table the row is appended at the end, as before. Line ends follow the
// file's own (CRLF or LF).
export function insertTableRow(text, row) {
  const nl = text.includes('\r\n') ? '\r\n' : '\n';
  const lines = text.split(/\r?\n/);
  const head = lines.findIndex((l) => l.startsWith('| date |'));
  if (head < 0) return text + (text === '' || text.endsWith('\n') ? '' : nl) + row + nl;
  let last = head;
  while (last + 1 < lines.length && lines[last + 1].startsWith('|')) last++;
  lines.splice(last + 1, 0, row);
  return lines.join(nl);
}

// Writes the result JSON and adds a README row to the measurement table. Only whitelisted fields are written.
export function writeOutputs({ label, startedAt, summary, audio, env, partial = false }, { dir = MEASUREMENTS_DIR, readmePath = join(dir, 'README.md'), date = new Date().toISOString().slice(0, 10) } = {}) {
  if (!/^[A-Za-z0-9._-]+$/.test(label)) throw new Error('label may only contain letters, digits, dot, underscore and hyphen');
  mkdirSync(dir, { recursive: true });
  const fileName = `${date}-${label}.json`;
  const file = join(dir, fileName);
  writeFileSync(file, JSON.stringify({ label, startedAt, ...(partial ? { partial: true } : {}), summary, audio, env }, null, 2) + '\n');
  const v = (x) => x ?? 'n/a';
  const row = `| ${date} | ${label}${partial ? ' (partial)' : ''} | ${v(summary.durationS)} | ${v(summary.renderSkippedPct)} | ${v(summary.outputSkippedPct)} | ${v(summary.recordSkippedPct)} | ${v(summary.avgFrameRenderMs)} | ${v(summary.totalAvgPrivMB)} | ${fileName} |`;
  const before = existsSync(readmePath) ? readFileSync(readmePath, 'utf8') : '';
  writeFileSync(readmePath, insertTableRow(before, row));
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

const RECORD_OUTPUTS = ['adv_file_output', 'simple_file_output'];

// GetRecordStatus has no frame counters; GetOutputStatus does. Use whichever file output is active.
async function getRecord(client, warned, warn) {
  for (const outputName of RECORD_OUTPUTS) {
    try {
      const r = await client.request('GetOutputStatus', { outputName });
      if (r.outputActive) return r;
    } catch {
      if (!warned.has(outputName)) { warned.add(outputName); warn(`warning: GetOutputStatus unavailable for ${outputName}`); }
    }
  }
  return null;
}

// Sampling loop with reconnect. Returns {samples, partial}; partial is true if OBS never came back.
export async function collect({ connect, getProcs, now = Date.now, sleep = (ms) => new Promise((r) => setTimeout(r, ms)), intervalMs, endAt, reconnect = {}, warn = (m) => console.error(m) }) {
  const samples = [];
  const warned = new Set();
  let partial = false;
  let client = await connect();
  try {
    while (true) {
      try {
        const stats = await client.request('GetStats');
        const record = await getRecord(client, warned, warn);
        samples.push({ t: now(), stats, record, procs: await getProcs() });
      } catch {
        warn('warning: OBS request failed; attempting to reconnect');
        client.close();
        client = await withReconnect(connect, { sleep, ...reconnect });
        if (!client) { partial = true; warn('warning: could not reconnect to OBS; writing partial results'); break; }
        continue;
      }
      if (now() + intervalMs > endAt) break;
      await sleep(intervalMs);
    }
  } finally { if (client) client.close(); }
  return { samples, partial };
}

async function run(flags) {
  if (!flags.label) throw new Error('--label is required');
  const minutes = Number(flags.minutes ?? 20), interval = Number(flags.interval ?? 5);
  if (!(minutes > 0) || !(interval > 0)) throw new Error('--minutes and --interval must be positive numbers');
  const url = flags.url ?? 'ws://127.0.0.1:42069';
  const configRoot = flags.configRoot ?? defaultConfigRoot();
  const password = flags['password-from-obs-config'] ? readObsPassword(configRoot) : undefined;
  const cores = os.availableParallelism();
  const startedAt = new Date().toISOString();
  const { samples, partial } = await collect({
    connect: () => connectObs({ url, password }),
    getProcs: sampleProcesses,
    intervalMs: interval * 1000,
    endAt: Date.now() + minutes * 60000,
  });
  const summary = summarize(samples, cores);
  const audio = parseAudioBuffering(readNewestLog(join(configRoot, 'logs')));
  const { file } = writeOutputs({ label: flags.label, startedAt, summary, audio, partial, env: { cores, os: `${os.platform()} ${os.release()}` } });
  console.log(`wrote ${file}`);
}

function runCompare(positional, flags) {
  const [b, c] = positional;
  if (!b || !c) throw new Error('usage: compare <baseline.json> <candidate.json> [--require-ram-below]');
  const base = JSON.parse(readFileSync(b, 'utf8')).summary;
  const cand = JSON.parse(readFileSync(c, 'utf8')).summary;
  const { pass, reasons, notes } = compare(base, cand, { requireRamBelow: !!flags['require-ram-below'] });
  console.log(pass ? 'PASS' : 'FAIL');
  for (const r of reasons) console.log(`- ${r}`);
  for (const n of notes) console.log(`note: ${n}`);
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
