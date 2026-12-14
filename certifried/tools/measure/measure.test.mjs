import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, mkdirSync, writeFileSync, readFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { writeOutputs, collect, insertTableRow } from './measure.mjs';
import { readObsPassword } from './lib/obs-client.mjs';
import { summarize } from './lib/summary.mjs';

test('written JSON and README row never contain the websocket password', () => {
  const root = mkdtempSync(join(tmpdir(), 'obscfg-'));
  mkdirSync(join(root, 'plugin_config', 'obs-websocket'), { recursive: true });
  writeFileSync(join(root, 'plugin_config', 'obs-websocket', 'config.json'),
    JSON.stringify({ server_password: 'p@ss-XYZ', server_enabled: true }));
  const password = readObsPassword(root);
  assert.equal(password, 'p@ss-XYZ');

  const stats = (rt, rs) => ({ renderTotalFrames: rt, renderSkippedFrames: rs, outputTotalFrames: rt, outputSkippedFrames: 0, averageFrameRenderMs: 1, averageFrameRenderTime: 1 });
  const summary = summarize([{ t: 0, stats: stats(0, 0), record: null, procs: [] }, { t: 10000, stats: stats(600, 6), record: null, procs: [] }], 4);
  const dir = mkdtempSync(join(tmpdir(), 'meas-'));
  const readme = join(dir, 'README.md');
  writeFileSync(readme, '| date | label |\n|---|---|\n');
  const { file } = writeOutputs({
    label: 'baseline', startedAt: '2026-12-10T00:00:00.000Z', summary,
    audio: { events: 0, maxTotalMs: 0 }, env: { cores: 4, os: 'win32' },
  }, { dir, readmePath: readme, date: '2026-12-10', password });
  const json = readFileSync(file, 'utf8');
  const row = readFileSync(readme, 'utf8');
  assert.ok(!json.includes('p@ss-XYZ'));
  assert.ok(!row.includes('p@ss-XYZ'));
  assert.ok(file.endsWith('2026-12-10-baseline.json'));
  assert.match(row, /baseline/);
  assert.equal(JSON.parse(json).label, 'baseline');
});

test('null recordSkippedPct is written as n/a in README and null in JSON; partial flag recorded', () => {
  const dir = mkdtempSync(join(tmpdir(), 'meas-'));
  const readme = join(dir, 'README.md');
  writeFileSync(readme, '| h |\n');
  const summary = { durationS: 1, renderSkippedPct: 0, outputSkippedPct: 0, recordSkippedPct: null, avgFrameRenderMs: 1, totalAvgPrivMB: 5 };
  const { file } = writeOutputs({ label: 'x', startedAt: 'now', summary, audio: {}, env: {}, partial: true }, { dir, readmePath: readme, date: '2026-12-10' });
  assert.match(readFileSync(readme, 'utf8'), /\| 0 \| n\/a \| 1 \|/);
  const j = JSON.parse(readFileSync(file, 'utf8'));
  assert.equal(j.summary.recordSkippedPct, null);
  assert.equal(j.partial, true);
});

test('insertTableRow: the row goes after the measurement table, not at the end of the file (final review m11)', () => {
  const lf = '# M\n\n| date | label |\n|---|---|\n| 2026-12-10 | a |\n\n## Checklist\n1. step\n';
  assert.equal(insertTableRow(lf, '| 2026-12-15 | b |'),
    '# M\n\n| date | label |\n|---|---|\n| 2026-12-10 | a |\n| 2026-12-15 | b |\n\n## Checklist\n1. step\n');
  const crlf = lf.replaceAll('\n', '\r\n');
  assert.equal(insertTableRow(crlf, '| x |'), crlf.replace('| a |\r\n', '| a |\r\n| x |\r\n'));
  // A table at the very end, and no table at all.
  assert.equal(insertTableRow('| date | label |\n|---|---|', '| r |'), '| date | label |\n|---|---|\n| r |');
  assert.equal(insertTableRow('text', '| r |'), 'text\n| r |\n');
  assert.equal(insertTableRow('', '| r |'), '| r |\n');
  // Only the first "| date |" table counts; a later table is left alone.
  const two = '| date | l |\n|-|-|\n\n| other |\n|-|\n';
  assert.equal(insertTableRow(two, '| r |'), '| date | l |\n|-|-|\n| r |\n\n| other |\n|-|\n');
});

test('writeOutputs puts the row into the README table', () => {
  const dir = mkdtempSync(join(tmpdir(), 'meas-'));
  const readme = join(dir, 'README.md');
  writeFileSync(readme, '| date | label |\n|---|---|\n| 2026-12-10 | old |\n\n## After\nlast line\n');
  const summary = { durationS: 1, renderSkippedPct: 0, outputSkippedPct: 0, recordSkippedPct: 0, avgFrameRenderMs: 1, totalAvgPrivMB: 5 };
  writeOutputs({ label: 'new', startedAt: 'now', summary, audio: {}, env: {} }, { dir, readmePath: readme, date: '2026-12-15' });
  const lines = readFileSync(readme, 'utf8').split('\n');
  assert.match(lines[3], /^\| 2026-12-15 \| new \|/);
  assert.equal(lines.at(-2), 'last line');
});

function fakeClient(failAfter = Infinity) {
  let n = 0;
  return {
    closed: false,
    async request(type) {
      if (type === 'GetStats') { if (++n > failAfter) throw new Error('down'); return { renderTotalFrames: n * 10, renderSkippedFrames: 0, outputTotalFrames: 0, outputSkippedFrames: 0, averageFrameRenderTime: 1 }; }
      if (type === 'GetOutputStatus') throw new Error('no output');
      throw new Error('unexpected');
    },
    close() { this.closed = true; },
  };
}

test('collect keeps samples, reconnects and continues after a failure', async () => {
  let t = 0, connects = 0; const warns = [];
  const clients = [fakeClient(2), fakeClient()];
  const r = await collect({
    connect: async () => { connects++; if (connects === 2) throw new Error('still down'); return clients[connects === 1 ? 0 : 1]; },
    getProcs: async () => [], now: () => (t += 1000), sleep: async () => {}, intervalMs: 1000, endAt: 8000,
    warn: (m) => warns.push(m),
  });
  assert.equal(r.partial, false);
  assert.ok(r.samples.length >= 4);
  assert.equal(connects, 3);
  assert.ok(warns.every((w) => !w.includes('p@ss')));
});

test('collect returns partial samples when reconnect never succeeds', async () => {
  let t = 0, connects = 0; const warns = [];
  const r = await collect({
    connect: async () => { if (connects++ === 0) return fakeClient(2); throw new Error('down'); },
    getProcs: async () => [], now: () => (t += 1000), sleep: async () => {}, intervalMs: 1000, endAt: 1e9,
    reconnect: { retryMs: 5000, maxMs: 20000 }, warn: (m) => warns.push(m),
  });
  assert.equal(r.partial, true);
  assert.equal(r.samples.length, 2);
  assert.ok(warns.some((w) => /partial/.test(w)));
});
