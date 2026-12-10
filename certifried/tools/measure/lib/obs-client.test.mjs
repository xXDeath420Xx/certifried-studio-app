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
