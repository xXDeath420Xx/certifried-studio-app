import test from 'node:test';
import assert from 'node:assert/strict';
import { parseProcessJson, GROUPS } from './processes.mjs';

const MB = 1048576;
const fixture = JSON.stringify([
  { ProcessName: 'obs64', Id: 100, WorkingSet64: 500 * MB, PrivateMemorySize64: 300 * MB + 52429, CPU: 12.5 },
  { ProcessName: 'whisper-server', Id: 200, WorkingSet64: 1.04 * MB, PrivateMemorySize64: 2 * MB, CPU: null },
  { ProcessName: 'veyra-capture', Id: 300, WorkingSet64: 10 * MB, PrivateMemorySize64: 20 * MB, CPU: 3 },
]);

test('parses processes, null CPU -> 0, MB rounded to 0.1', () => {
  const p = parseProcessJson(fixture);
  assert.equal(p.length, 3);
  assert.deepEqual(p[0], { name: 'obs64', pid: 100, wsMB: 500, privMB: 300.1, cpuSec: 12.5 });
  assert.equal(p[1].cpuSec, 0);
  assert.equal(p[1].wsMB, 1);
  assert.equal(p[2].name, 'veyra-capture');
});

test('single object JSON still returns an array', () => {
  const p = parseProcessJson(JSON.stringify({ ProcessName: 'obs64', Id: 1, WorkingSet64: MB, PrivateMemorySize64: MB, CPU: 1 }));
  assert.ok(Array.isArray(p));
  assert.equal(p.length, 1);
});

test('empty text returns empty array', () => {
  assert.deepEqual(parseProcessJson(''), []);
});

test('GROUPS patterns', () => {
  assert.ok(GROUPS.obs.test('OBS64'));
  assert.ok(GROUPS.obs.test('obs-browser-page'));
  assert.ok(!GROUPS.obs.test('obs64x'));
  assert.ok(GROUPS.studio.test('CertiFried Studio'));
  assert.ok(GROUPS.studioHelpers.test('govee-ble-helper'));
  assert.ok(GROUPS.veyra.test('Veyra-Capture'));
  assert.ok(GROUPS.whisper.test('whisper-server'));
});
