import { test } from 'node:test';
import assert from 'node:assert/strict';
import { existsSync, readFileSync } from 'node:fs';
import { judgeFileRun, FIXTURE, KEYWORD } from './wake-file.mjs';

test('judgeFileRun: exactly one hit of the open phrase, exit 0', () => {
  assert.deepEqual(judgeFileRun({ status: 0, stdout: 'hit 3.10 computer_open_the_studio\r\n' }, KEYWORD), []);
});

test('judgeFileRun: no hit, two hits, another keyword, a bad exit or a crash are refused', () => {
  assert.match(judgeFileRun({ status: 0, stdout: '' }, KEYWORD).join(' '), /0 hit/);
  assert.match(judgeFileRun({ status: 0, stdout: 'hit 1.00 computer_open_the_studio\nhit 2.00 computer_open_the_studio\n' }, KEYWORD).join(' '), /2 hit/);
  assert.match(judgeFileRun({ status: 0, stdout: 'hit 1.00 computer_open_studio\n' }, KEYWORD).join(' '), /computer_open_studio/);
  assert.match(judgeFileRun({ status: 2, stdout: '' }, KEYWORD).join(' '), /exit code 2/);
  // A DLL that does not load ends the process with STATUS_DLL_NOT_FOUND (0xC0000135).
  assert.match(judgeFileRun({ status: 0xC0000135, stdout: '' }, KEYWORD).join(' '), /C0000135/i);
  assert.match(judgeFileRun({ status: null, error: new Error('spawn ENOENT'), stdout: '' }, KEYWORD).join(' '), /ENOENT/);
  assert.match(judgeFileRun({ status: 0, stdout: 'something else\n' }, KEYWORD).join(' '), /unexpected/);
});

test('the committed fixture is a 16 kHz mono 16-bit PCM WAV with a line in ORIGIN.txt', () => {
  const wav = new URL(`../../wake/tests/fixtures/${FIXTURE}`, import.meta.url);
  assert.ok(existsSync(wav));
  const b = readFileSync(wav);
  assert.equal(b.toString('latin1', 0, 4), 'RIFF');
  assert.equal(b.toString('latin1', 8, 12), 'WAVE');
  assert.equal(b.readUInt16LE(20), 1, 'PCM');
  assert.equal(b.readUInt16LE(22), 1, 'mono');
  assert.equal(b.readUInt32LE(24), 16000, '16 kHz');
  assert.equal(b.readUInt16LE(34), 16, '16-bit');
  assert.ok(b.length < 200 * 1024, 'a few seconds');
  const origin = readFileSync(new URL('../../wake/tests/fixtures/ORIGIN.txt', import.meta.url), 'utf8');
  assert.ok(origin.includes(FIXTURE));
});

test('it runs the listener from its own folder, bin\\64bit\\wake, as wake-names.hpp kListenerInApp says (ruling R17)', async () => {
  const { LISTENER_IN_PACKAGE } = await import('./wake-file.mjs');
  const hpp = readFileSync(new URL('../../shared/wake-names.hpp', import.meta.url), 'utf8');
  const m = hpp.match(/kListenerInApp\[\] = L"((?:[^"\\]|\\.)*)";/);
  assert.ok(m, 'wake-names.hpp has kListenerInApp');
  assert.deepEqual(LISTENER_IN_PACKAGE, m[1].replace(/\\\\/g, '\\').split('\\'));
  assert.deepEqual(LISTENER_IN_PACKAGE, ['bin', '64bit', 'wake', 'certifried-wake.exe']);
});
