import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, mkdirSync, writeFileSync, readFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { writeOutputs } from './measure.mjs';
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
