import { test } from 'node:test';
import assert from 'node:assert/strict';
import {
  isHybridMp4Header, parseNetConnections, nonLoopback, checkLog, titleOk, parseAllowList,
} from './checks.mjs';

test('isHybridMp4Header: ftyp at bytes 4-7', () => {
  const ok = Buffer.concat([Buffer.from([0, 0, 0, 0x20]), Buffer.from('ftypisom'), Buffer.alloc(8)]);
  assert.equal(isHybridMp4Header(ok), true);
});
test('isHybridMp4Header: rejects mkv, short and non-buffers', () => {
  assert.equal(isHybridMp4Header(Buffer.from([0x1a, 0x45, 0xdf, 0xa3, 0, 0, 0, 0])), false);
  assert.equal(isHybridMp4Header(Buffer.from('ftyp')), false);
  assert.equal(isHybridMp4Header(Buffer.alloc(0)), false);
  assert.equal(isHybridMp4Header(null), false);
  assert.equal(isHybridMp4Header('xxxxftyp'), false);
});

test('parseNetConnections: empty output is no rows', () => {
  assert.deepEqual(parseNetConnections(''), []);
  assert.deepEqual(parseNetConnections('  \r\n'), []);
});
test('parseNetConnections: single object becomes one row', () => {
  const rows = parseNetConnections('{"RemoteAddress":"127.0.0.1","RemotePort":4455,"State":5}');
  assert.equal(rows.length, 1);
  assert.equal(rows[0].RemoteAddress, '127.0.0.1');
});
test('parseNetConnections: array and null', () => {
  assert.equal(parseNetConnections('[{"RemoteAddress":"::1"},{"RemoteAddress":"0.0.0.0"}]').length, 2);
  assert.deepEqual(parseNetConnections('null'), []);
});
test('parseNetConnections: garbage throws without echoing input', () => {
  assert.throws(() => parseNetConnections('secret-text{'), (e) => !/secret-text/.test(e.message));
});

test('nonLoopback: allows 127.0.0.1, ::1, 0.0.0.0, ::', () => {
  const rows = ['127.0.0.1', '::1', '0.0.0.0', '::'].map((RemoteAddress) => ({ RemoteAddress }));
  assert.deepEqual(nonLoopback(rows), []);
});
test('nonLoopback: flags everything else, including ::ffff mapped and 127.0.0.2', () => {
  const rows = [{ RemoteAddress: '140.82.112.3', RemotePort: 443 }, { RemoteAddress: '127.0.0.2' }, { RemoteAddress: '::ffff:1.2.3.4' }, { RemoteAddress: '127.0.0.1' }];
  assert.deepEqual(nonLoopback(rows).map((r) => r.RemoteAddress), ['140.82.112.3', '127.0.0.2', '::ffff:1.2.3.4']);
});
test('nonLoopback: row with no address is flagged', () => {
  assert.equal(nonLoopback([{ RemotePort: 1 }]).length, 1);
});

test('checkLog: bridge loaded and no failures', () => {
  const log = '12:00:00.000: [certifried-bridge] loaded 1.2.3\n12:00:01: ok\n';
  assert.deepEqual(checkLog(log, []), { bridgeLoaded: true, moduleFailures: [] });
});
test('checkLog: bridge missing', () => {
  assert.equal(checkLog('nothing\n', []).bridgeLoaded, false);
  assert.equal(checkLog('[certifried-bridge] loading\n', []).bridgeLoaded, false);
});
test('checkLog: reports module failures, honours allow list, handles CRLF', () => {
  const log = 'a\r\n12:00: Failed to load module \'win-dshow.dll\': x\r\n12:01: Failed to load module \'obs-nvenc.dll\'\r\n';
  const r = checkLog(log, []);
  assert.equal(r.moduleFailures.length, 2);
  const r2 = checkLog(log, ['obs-nvenc']);
  assert.equal(r2.moduleFailures.length, 1);
  assert.match(r2.moduleFailures[0], /win-dshow/);
  assert.equal(checkLog(log, ['obs-nvenc.dll', 'win-dshow']).moduleFailures.length, 0);
});
test('checkLog: allow entry does not match as a loose substring of another module', () => {
  const log = "Failed to load module 'obs-nvenc-extra.dll'\n";
  assert.equal(checkLog(log, ['obs-nvenc']).moduleFailures.length, 1);
});

test('parseAllowList: comments and blanks ignored', () => {
  assert.deepEqual(parseAllowList('# reason\n\n obs-nvenc  # no GPU on runner\r\nwin-dshow.dll\n'), ['obs-nvenc', 'win-dshow.dll']);
  assert.deepEqual(parseAllowList(''), []);
});

test('titleOk', () => {
  assert.equal(titleOk('CertiFried Studio 0.1.0 - Profile: Smoke'), true);
  assert.equal(titleOk('OBS 33.0.3'), false);
  assert.equal(titleOk('CertiFried Studio'), false);
  assert.equal(titleOk(''), false);
  assert.equal(titleOk(undefined), false);
});
