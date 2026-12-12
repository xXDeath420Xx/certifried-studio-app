import { GROUPS, inGroup } from './processes.mjs';

const round = (n, dp) => { const f = 10 ** dp; return Math.round(n * f) / f; };
const pct = (num, den) => (den > 0 ? round((num / den) * 100, 3) : 0);

// Sum of per-pair deltas; a decrease means the counter restarted, so the new value is the delta.
function accumulate(values) {
  let sum = 0;
  for (let i = 1; i < values.length; i++) {
    const prev = values[i - 1], cur = values[i];
    sum += cur >= prev ? cur - prev : cur;
  }
  return sum;
}

function skippedPct(samples, pick, totalKey, skipKey, nullIfNone = false) {
  const rows = samples.map(pick).filter((r) => r && (!nullIfNone || (typeof r[totalKey] === 'number' && typeof r[skipKey] === 'number')));
  if (nullIfNone && rows.length === 0) return null;
  return pct(accumulate(rows.map((r) => r[skipKey] ?? 0)), accumulate(rows.map((r) => r[totalKey] ?? 0)));
}

function groupProcs(procs, group) { return procs.filter((p) => inGroup(group, p)); }

export function summarize(samples, cores) {
  const durationS = samples.length > 1 ? round((samples.at(-1).t - samples[0].t) / 1000, 1) : 0;

  const renders = samples.map((s) => s.stats?.averageFrameRenderTime).filter((v) => typeof v === 'number');
  const avgFrameRenderMs = renders.length ? round(renders.reduce((a, b) => a + b, 0) / renders.length, 3) : 0;
  const sorted = [...renders].sort((a, b) => a - b);
  const p95FrameRenderMs = sorted.length ? round(sorted[Math.ceil(0.95 * sorted.length) - 1], 3) : 0;

  const groups = {};
  let totalAvgPrivMB = 0;
  for (const [g, re] of Object.entries(GROUPS)) {
    const privs = samples.map((s) => groupProcs(s.procs, re).reduce((a, p) => a + p.privMB, 0));
    const wss = samples.map((s) => groupProcs(s.procs, re).reduce((a, p) => a + p.wsMB, 0));
    let cpuDelta = 0;
    for (let i = 1; i < samples.length; i++) {
      const prev = new Map(groupProcs(samples[i - 1].procs, re).map((p) => [p.pid, p.cpuSec]));
      for (const p of groupProcs(samples[i].procs, re)) {
        if (prev.has(p.pid)) cpuDelta += Math.max(0, p.cpuSec - prev.get(p.pid));
      }
    }
    const avg = (a) => (a.length ? a.reduce((x, y) => x + y, 0) / a.length : 0);
    const avgPriv = avg(privs);
    totalAvgPrivMB += avgPriv;
    groups[g] = {
      avgPrivMB: round(avgPriv, 1),
      maxPrivMB: round(privs.length ? Math.max(...privs) : 0, 1),
      avgWsMB: round(avg(wss), 1),
      avgCpuPct: durationS > 0 && cores > 0 ? round((cpuDelta / ((samples.at(-1).t - samples[0].t) / 1000) / cores) * 100, 3) : 0,
    };
  }

  return {
    durationS,
    renderSkippedPct: skippedPct(samples, (s) => s.stats, 'renderTotalFrames', 'renderSkippedFrames'),
    outputSkippedPct: skippedPct(samples, (s) => s.stats, 'outputTotalFrames', 'outputSkippedFrames'),
    recordSkippedPct: skippedPct(samples, (s) => s.record, 'outputTotalFrames', 'outputSkippedFrames', true),
    avgFrameRenderMs,
    p95FrameRenderMs,
    groups,
    totalAvgPrivMB: round(totalAvgPrivMB, 1),
  };
}
