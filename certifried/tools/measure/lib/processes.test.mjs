import test from 'node:test';
import assert from 'node:assert/strict';
import { parseProcessJson, GROUPS, inGroup } from './processes.mjs';

const MB = 1048576;
const fixture = JSON.stringify([
  { ProcessName: 'obs64', Id: 100, WorkingSet64: 500 * MB, PrivateMemorySize64: 300 * MB + 52429, CPU: 12.5 },
  { ProcessName: 'whisper-server', Id: 200, WorkingSet64: 1.04 * MB, PrivateMemorySize64: 2 * MB, CPU: null },
  { ProcessName: 'veyra-capture', Id: 300, WorkingSet64: 10 * MB, PrivateMemorySize64: 20 * MB, CPU: 3 },
]);

test('parses processes, null CPU -> 0, MB rounded to 0.1', () => {
  const p = parseProcessJson(fixture);
  assert.equal(p.length, 3);
  assert.deepEqual(p[0], { name: 'obs64', pid: 100, path: null, wsMB: 500, privMB: 300.1, cpuSec: 12.5 });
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

test('the path is kept when Get-Process shows it', () => {
  const p = parseProcessJson(JSON.stringify({ ProcessName: 'node', Id: 7, Path: 'C:\\App\\studio-engine\\node.exe', WorkingSet64: MB, PrivateMemorySize64: MB, CPU: 1 }));
  assert.equal(p[0].path, 'C:\\App\\studio-engine\\node.exe');
});

test('studioEngine: only the app\'s own node.exe (by path), not any other node; input-helper is a Studio helper', () => {
  const node = (path) => ({ name: 'node', pid: 1, path });
  assert.equal(inGroup(GROUPS.studioEngine, node('C:\\Users\\x\\AppData\\Local\\Programs\\CertiFried Studio App\\studio-engine\\node.exe')), true);
  assert.equal(inGroup(GROUPS.studioEngine, node('D:\\Portable\\CertiFried\\STUDIO-ENGINE\\NODE.EXE')), true);
  assert.equal(inGroup(GROUPS.studioEngine, node('C:\\Program Files\\nodejs\\node.exe')), false);
  assert.equal(inGroup(GROUPS.studioEngine, node(null)), false);
  assert.equal(inGroup(GROUPS.studioEngine, { name: 'whisper-server', pid: 2, path: 'C:\\App\\studio-engine\\app\\src\\voice\\whisper\\whisper-server.exe' }), false);
  assert.equal(inGroup(GROUPS.obs, { name: 'certifried-studio', pid: 3, path: null }), true);
  assert.ok(GROUPS.studioHelpers.test('input-helper'));
});
