import test from 'node:test';
import assert from 'node:assert/strict';
import { withReconnect } from './reconnect.mjs';

test('succeeds after two failures', async () => {
  let n = 0; const sleeps = [];
  const client = await withReconnect(async () => { if (++n <= 2) throw new Error('down'); return { ok: true }; },
    { retryMs: 5000, maxMs: 120000, sleep: async (ms) => { sleeps.push(ms); } });
  assert.deepEqual(client, { ok: true });
  assert.equal(n, 3);
  assert.deepEqual(sleeps, [5000, 5000]);
});

test('gives up with null after maxMs of waiting', async () => {
  let n = 0, slept = 0;
  const client = await withReconnect(async () => { n++; throw new Error('down'); },
    { retryMs: 5000, maxMs: 120000, sleep: async (ms) => { slept += ms; } });
  assert.equal(client, null);
  assert.equal(slept, 120000);
  assert.equal(n, 25);
});
