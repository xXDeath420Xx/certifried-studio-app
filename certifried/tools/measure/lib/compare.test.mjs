import test from 'node:test';
import assert from 'node:assert/strict';
import { compare } from './compare.mjs';

const base = { renderSkippedPct: 0.1, outputSkippedPct: 0, recordSkippedPct: 0, totalAvgPrivMB: 1900 };

test('render skipped over tolerance fails and names the metric', () => {
  const r = compare(base, { ...base, renderSkippedPct: 0.25 }, { requireRamBelow: false });
  assert.equal(r.pass, false);
  assert.ok(r.reasons.some((x) => x.includes('renderSkippedPct')));
});

test('equal passes', () => {
  const r = compare(base, { ...base }, { requireRamBelow: false });
  assert.equal(r.pass, true);
});

test('within +0.1 tolerance passes', () => {
  assert.equal(compare(base, { ...base, renderSkippedPct: 0.2 }, { requireRamBelow: false }).pass, true);
});

test('requireRamBelow fails when candidate higher', () => {
  const r = compare(base, { ...base, totalAvgPrivMB: 2000 }, { requireRamBelow: true });
  assert.equal(r.pass, false);
  assert.ok(r.reasons.some((x) => x.includes('totalAvgPrivMB')));
});

test('RAM ignored without requireRamBelow', () => {
  assert.equal(compare(base, { ...base, totalAvgPrivMB: 2000 }, { requireRamBelow: false }).pass, true);
});
