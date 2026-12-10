const TOLERANCE_PP = 0.1;
const EPS = 1e-9;
const SKIP_METRICS = ['renderSkippedPct', 'outputSkippedPct', 'recordSkippedPct'];
const missing = (v) => v === null || v === undefined;

export function compare(baseline, candidate, { requireRamBelow = false } = {}) {
  const reasons = [];
  const notes = [];
  for (const m of SKIP_METRICS) {
    const b = baseline[m], c = candidate[m];
    if (missing(b) || missing(c)) {
      const sides = [missing(b) && 'baseline', missing(c) && 'candidate'].filter(Boolean).join('|');
      notes.push(`${m} unavailable (${sides})`);
      continue;
    }
    if (c > b + TOLERANCE_PP + EPS) reasons.push(`${m} ${c} exceeds baseline ${b} by more than ${TOLERANCE_PP} percentage points`);
  }
  if (requireRamBelow && !(candidate.totalAvgPrivMB < baseline.totalAvgPrivMB)) {
    reasons.push(`totalAvgPrivMB ${candidate.totalAvgPrivMB} is not below baseline ${baseline.totalAvgPrivMB}`);
  }
  return { pass: reasons.length === 0, reasons, notes };
}
