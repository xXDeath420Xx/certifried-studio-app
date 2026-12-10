import test from 'node:test';
import assert from 'node:assert/strict';
import { parseAudioBuffering } from './obslog.mjs';

test('counts buffering events and max total', () => {
  const log = [
    '12:00:00.000: something else',
    '12:00:01.000: adding 21 milliseconds of audio buffering, total audio buffering is now 42 milliseconds',
    '12:00:02.000: adding 21 milliseconds of audio buffering, total audio buffering is now 64 milliseconds',
  ].join('\n');
  assert.deepEqual(parseAudioBuffering(log), { events: 2, maxTotalMs: 64 });
});

test('no events', () => {
  assert.deepEqual(parseAudioBuffering('nothing here'), { events: 0, maxTotalMs: 0 });
});
