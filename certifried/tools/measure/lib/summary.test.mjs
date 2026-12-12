import test from 'node:test';
import assert from 'node:assert/strict';
import { summarize } from './summary.mjs';

const stats = (rt, rs, ot = 0, os = 0, ms = 1) => ({
  renderTotalFrames: rt, renderSkippedFrames: rs, outputTotalFrames: ot, outputSkippedFrames: os, averageFrameRenderTime: ms,
});
const S = (t, st, procs = [], record = null) => ({ t, stats: st, record, procs });

test('renderSkippedPct over two samples', () => {
  const s = summarize([S(0, stats(0, 0)), S(10000, stats(600, 6))], 4);
  assert.equal(s.renderSkippedPct, 1);
  assert.equal(s.durationS, 10);
});

test('counter reset does not go negative', () => {
  const s = summarize([
    S(0, stats(0, 0)), S(5000, stats(600, 6)), S(10000, stats(0, 0)), S(15000, stats(600, 3)),
  ], 4);
  assert.equal(s.renderSkippedPct, 0.75);
  assert.ok(s.renderSkippedPct >= 0);
});

test('output and record skipped pct', () => {
  const rec = (t, sk) => ({ outputActive: true, outputSkippedFrames: sk, outputTotalFrames: t });
  const s = summarize([
    S(0, stats(0, 0, 0, 0), [], rec(0, 0)), S(10000, stats(600, 0, 1000, 5), [], rec(1000, 2)),
  ], 4);
  assert.equal(s.outputSkippedPct, 0.5);
  assert.equal(s.recordSkippedPct, 0.2);
});

test('recordSkippedPct is null with no record samples', () => {
  const s = summarize([S(0, stats(0, 0)), S(1000, stats(60, 0))], 4);
  assert.equal(s.recordSkippedPct, null);
});

test('recordSkippedPct is null when record samples lack counter fields', () => {
  const rec = { outputActive: true, outputPaused: false, outputBytes: 5 };
  const s = summarize([S(0, stats(0, 0), [], rec), S(1000, stats(60, 0), [], rec)], 4);
  assert.equal(s.recordSkippedPct, null);
});

test('frame render avg and p95', () => {
  const samples = [];
  for (let i = 1; i <= 20; i++) samples.push(S(i * 1000, stats(i * 60, 0, 0, 0, i)));
  const s = summarize(samples, 4);
  assert.equal(s.avgFrameRenderMs, 10.5);
  assert.equal(s.p95FrameRenderMs, 19);
});

test('group CPU pct and memory', () => {
  const p = (cpu, priv, ws) => [{ name: 'obs64', pid: 1, wsMB: ws, privMB: priv, cpuSec: cpu }];
  const s = summarize([
    S(0, stats(0, 0), p(0, 100, 200)), S(10000, stats(600, 0), p(8, 300, 400)),
  ], 4);
  assert.equal(s.groups.obs.avgCpuPct, 20);
  assert.equal(s.groups.obs.avgPrivMB, 200);
  assert.equal(s.groups.obs.maxPrivMB, 300);
  assert.equal(s.groups.obs.avgWsMB, 300);
  assert.equal(s.totalAvgPrivMB, 200);
});

test('empty sample list yields zeros', () => {
  const s = summarize([], 4);
  assert.equal(s.durationS, 0);
  assert.equal(s.renderSkippedPct, 0);
});

test('studio-engine node.exe counts toward the total by its path; another node.exe does not', () => {
  const procs = [
    { name: 'certifried-studio', pid: 1, path: 'C:\\App\\bin\\64bit\\certifried-studio.exe', wsMB: 500, privMB: 400, cpuSec: 0 },
    { name: 'node', pid: 2, path: 'C:\\App\\studio-engine\\node.exe', wsMB: 120, privMB: 90, cpuSec: 0 },
    { name: 'node', pid: 3, path: 'C:\\Program Files\\nodejs\\node.exe', wsMB: 300, privMB: 250, cpuSec: 0 },
  ];
  const s = summarize([S(0, stats(0, 0), procs), S(1000, stats(60, 0), procs)], 4);
  assert.equal(s.groups.studioEngine.avgPrivMB, 90);
  assert.equal(s.groups.obs.avgPrivMB, 400);
  assert.equal(s.totalAvgPrivMB, 490);
});
