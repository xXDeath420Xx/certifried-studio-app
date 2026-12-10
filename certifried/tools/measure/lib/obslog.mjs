import { readdirSync, readFileSync, statSync } from 'node:fs';
import { join } from 'node:path';

const RE = /adding (\d+) milliseconds of audio buffering, total audio buffering is now (\d+) milliseconds/g;

export function parseAudioBuffering(logText) {
  let events = 0, maxTotalMs = 0;
  for (const m of logText.matchAll(RE)) {
    events++;
    maxTotalMs = Math.max(maxTotalMs, Number(m[2]));
  }
  return { events, maxTotalMs };
}

export function readNewestLog(logDir) {
  const files = readdirSync(logDir).filter((f) => f.endsWith('.txt'))
    .map((f) => ({ f, m: statSync(join(logDir, f)).mtimeMs })).sort((a, b) => b.m - a.m);
  return files.length ? readFileSync(join(logDir, files[0].f), 'utf8') : '';
}
