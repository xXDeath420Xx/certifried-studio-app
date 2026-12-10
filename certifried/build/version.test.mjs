import { test } from 'node:test';
import assert from 'node:assert/strict';
import { computeVersion } from './version.mjs';

test('computeVersion joins tag and commit count', () => {
  assert.equal(computeVersion({ upstreamTag: '33.0.3', commitsSince: 4 }), '33.0.3-cf.4');
  assert.equal(computeVersion({ upstreamTag: '33.0.3', commitsSince: 0 }), '33.0.3-cf.0');
});

test('computeVersion rejects bad input', () => {
  assert.throws(() => computeVersion({ upstreamTag: 'v33', commitsSince: 1 }));
  assert.throws(() => computeVersion({ upstreamTag: '33.0.3', commitsSince: -1 }));
});
