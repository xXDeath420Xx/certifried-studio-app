import test from 'node:test';
import assert from 'node:assert/strict';
import { readObsPassword, defaultConfigRoot } from './obs-client.mjs';
import { mkdtempSync, mkdirSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

test('readObsPassword reads server_password', () => {
  const root = mkdtempSync(join(tmpdir(), 'obscfg-'));
  mkdirSync(join(root, 'plugin_config', 'obs-websocket'), { recursive: true });
  writeFileSync(join(root, 'plugin_config', 'obs-websocket', 'config.json'), JSON.stringify({ server_password: 'abc' }));
  assert.equal(readObsPassword(root), 'abc');
});

test('readObsPassword missing file error does not leak anything secret', () => {
  assert.throws(() => readObsPassword(join(tmpdir(), 'does-not-exist-xyz')), /config/i);
});

test('defaultConfigRoot ends with obs-studio', () => {
  assert.match(defaultConfigRoot(), /obs-studio$/);
});

import { connectObs } from './obs-client.mjs';

class FakeWS {
  constructor(url) { this.l = {}; this.sent = []; FakeWS.last = this; }
  addEventListener(t, f) { (this.l[t] ??= []).push(f); }
  send(s) { this.sent.push(JSON.parse(s)); if (this.throwOnSend) throw new Error('boom'); }
  close() {}
  emit(t, ev) { for (const f of this.l[t] ?? []) f(ev); }
  msg(op, d) { this.emit('message', { data: JSON.stringify({ op, d }) }); }
}
const hello = { authentication: { salt: 'c2FsdA==', challenge: 'Y2hhbGw=' } };

test('readObsPassword with malformed JSON containing the password does not leak it', () => {
  const root = mkdtempSync(join(tmpdir(), 'obscfg-'));
  mkdirSync(join(root, 'plugin_config', 'obs-websocket'), { recursive: true });
  writeFileSync(join(root, 'plugin_config', 'obs-websocket', 'config.json'), '{"server_password": "p@ss-XYZ", oops');
  assert.throws(() => readObsPassword(root), (e) => !String(e.message).includes('p@ss-XYZ') && !String(e.stack).includes('p@ss-XYZ'));
});

test('connectObs auth required with no password rejects without leaking', async () => {
  const p = connectObs({ url: 'ws://x', password: undefined }, { WebSocketImpl: FakeWS });
  FakeWS.last.msg(0, hello);
  await assert.rejects(p, (e) => /password/.test(e.message));
});

test('connectObs wrong password: server closes, error does not contain the password', async () => {
  const p = connectObs({ url: 'ws://x', password: 'p@ss-XYZ' }, { WebSocketImpl: FakeWS });
  FakeWS.last.msg(0, hello);
  assert.equal(FakeWS.last.sent[0].op, 1);
  assert.equal(FakeWS.last.sent[0].d.rpcVersion, 1);
  assert.ok(!JSON.stringify(FakeWS.last.sent[0]).includes('p@ss-XYZ'));
  FakeWS.last.emit('close', {});
  await assert.rejects(p, (e) => !String(e.message).includes('p@ss-XYZ') && !String(e.stack).includes('p@ss-XYZ'));
});

test('request rejects on requestStatus.result false, and when ws.send throws', async () => {
  const p = connectObs({ url: 'ws://x' }, { WebSocketImpl: FakeWS });
  const ws = FakeWS.last;
  ws.msg(0, {});
  ws.msg(2, {});
  const client = await p;
  const r = client.request('GetOutputStatus', { outputName: 'nope' });
  const id = ws.sent.at(-1).d.requestId;
  ws.msg(7, { requestId: id, requestStatus: { result: false, code: 600, comment: 'no such output' } });
  await assert.rejects(r, /code 600/);
  ws.throwOnSend = true;
  await assert.rejects(client.request('GetStats'), /could not be sent/);
});
