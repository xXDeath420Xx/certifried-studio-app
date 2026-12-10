const TOLERANCE_PP = 0.1;
const EPS = 1e-9;
const SKIP_METRICS = ['renderSkippedPct', 'outputSkippedPct', 'recordSkippedPct'];

export function compare(baseline, candidate, { requireRamBelow = false } = {}) {
  const reasons = [];
  for (const m of SKIP_METRICS) {
    const b = baseline[m] ?? 0, c = candidate[m] ?? 0;
    if (c > b + TOLERANCE_PP + EPS) reasons.push(`${m} ${c} exceeds baseline ${b} by more than ${TOLERANCE_PP} percentage points`);
  }
  if (requireRamBelow && !(candidate.totalAvgPrivMB < baseline.totalAvgPrivMB)) {
    reasons.push(`totalAvgPrivMB ${candidate.totalAvgPrivMB} is not below baseline ${baseline.totalAvgPrivMB}`);
  }
  return { pass: reasons.length === 0, reasons };
}
