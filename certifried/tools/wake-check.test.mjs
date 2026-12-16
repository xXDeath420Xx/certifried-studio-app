import { test } from 'node:test';
import assert from 'node:assert/strict';
import { resolve } from 'node:path';
import { parseManifest, parseHits, buildArgs, wavSeconds, score, report, parseArgs, styleSummary, PASS_MARK } from './wake-check.mjs';

const BASE = resolve('/corpus');
const VOICES = ['david', 'zira', 'mark'];

// A manifest that meets the pass mark's coverage: 3 voices x 5 takes x (clean, game), 2 near-misses per condition, and
// 60 min of background.
function corpus() {
  const files = [];
  for (const v of VOICES) {
    for (let t = 1; t <= 5; t++) {
      for (const c of ['clean', 'game']) files.push({ path: `p/${v}-${t}-${c}.wav`, category: 'phrase', condition: c, voice: v, take: t, expect: 1 });
    }
  }
  for (const c of ['clean', 'game']) for (const n of [1, 2]) files.push({ path: `n/${n}-${c}.wav`, category: 'near-miss', condition: c, expect: 0 });
  files.push({ path: 'v/start.wav', category: 'variant', condition: 'clean', voice: 'david', expect: 1 });
  for (const n of [1, 2]) files.push({ path: `bg/${n}.wav`, category: 'background', condition: 'game+chat', expect: 0, seconds: 1800 });
  return { version: 1, files };
}


// Every phrase/variant file hits once, nothing else hits, except the paths listed in `miss` and `fire`.
function results(files, { miss = [], fire = [], extra = [] } = {}) {
  const r = new Map();
  for (const f of files) {
    let out = f.expect > 0 && !miss.includes(f.path) ? 'hit 3.40 computer_open_the_studio\n' : '';
    if (fire.includes(f.path)) out += 'hit 12.30 computer_open_studio\n';
    if (extra.includes(f.path)) out += 'hit 3.90 computer_open_the_studio\n';
    r.set(f.abs, parseHits(out));
  }
  return r;
}

test('parseManifest: resolves paths against the manifest folder and keeps the fields', () => {
  const { files } = parseManifest(JSON.stringify(corpus()), BASE);
  assert.equal(files.length, 30 + 4 + 1 + 2);
  assert.equal(files[0].abs, resolve(BASE, 'p/david-1-clean.wav'));
  assert.equal(files[0].voice, 'david');
  assert.equal(files.at(-1).seconds, 1800);
});

test('parseManifest: refuses broken manifests with the reason', () => {
  const bad = (m, re) => assert.throws(() => parseManifest(typeof m === 'string' ? m : JSON.stringify(m), BASE), re);
  bad('{not json', /not JSON/);
  bad({ version: 2, files: [] }, /version/);
  bad({ version: 1, files: [] }, /non-empty/);
  bad({ version: 1, files: [{ category: 'phrase', condition: 'clean', voice: 'a', expect: 1 }] }, /path/);
  bad({ version: 1, files: [{ path: 'a.wav', category: 'speech', condition: 'clean', expect: 1 }] }, /category/);
  bad({ version: 1, files: [{ path: 'a.wav', category: 'phrase', voice: 'a', expect: 1 }] }, /condition/);
  bad({ version: 1, files: [{ path: 'a.wav', category: 'phrase', condition: 'clean', voice: 'a', expect: 1.5 }] }, /expect/);
  bad({ version: 1, files: [{ path: 'a.wav', category: 'background', condition: 'x', expect: 1 }] }, /expect 0/);
  bad({ version: 1, files: [{ path: 'a.wav', category: 'near-miss', condition: 'x', expect: 2 }] }, /expect 0/);
  bad({ version: 1, files: [{ path: 'a.wav', category: 'phrase', condition: 'clean', voice: 'a', expect: 0 }] }, /at least 1/);
  bad({ version: 1, files: [{ path: 'a.wav', category: 'phrase', condition: 'clean', expect: 1 }] }, /voice/);
  bad({ version: 1, files: [{ path: 'a.wav', category: 'background', condition: 'x', expect: 0, seconds: -1 }] }, /seconds/);
  const twice = { path: 'a.wav', category: 'background', condition: 'x', expect: 0 };
  bad({ version: 1, files: [twice, { ...twice, path: './a.wav' }] }, /twice/);
});

test('parseHits: reads the --file hit lines (CRLF or LF) and keeps anything else apart', () => {
  const { hits, other } = parseHits('hit 3.10 computer_open_the_studio\r\nhit 14.90 computer_start_the_studio\n\nwhat\n');
  assert.deepEqual(hits, [
    { seconds: 3.1, keyword: 'computer_open_the_studio' },
    { seconds: 14.9, keyword: 'computer_start_the_studio' },
  ]);
  assert.deepEqual(other, ['what']);
  assert.deepEqual(parseHits(''), { hits: [], other: [] });
  assert.deepEqual(parseHits(undefined), { hits: [], other: [] });
});

test('buildArgs: always --file; the tuning options only when given', () => {
  assert.deepEqual(buildArgs('C:\\x.wav'), ['--file', 'C:\\x.wav']);
  assert.deepEqual(buildArgs('x.wav', { threshold: '0.3', score: 1.5, lead: 'hey jarvis' }), ['--file', 'x.wav', '--threshold', '0.3', '--score', '1.5', '--lead', 'hey jarvis']);
  assert.ok(!buildArgs('x.wav', { threshold: 0.3 }).includes('--dry-run'));
});

test('wavSeconds: data size over the byte rate', () => {
  const b = Buffer.alloc(44);
  b.write('RIFF', 0, 'latin1'); b.write('WAVE', 8, 'latin1'); b.write('fmt ', 12, 'latin1'); b.writeUInt32LE(16, 16);
  b.writeUInt32LE(32000, 28); b.write('data', 36, 'latin1'); b.writeUInt32LE(32000 * 90, 40);
  assert.equal(wavSeconds(b), 90);
  assert.equal(wavSeconds(Buffer.from('not a wav at all, no')), null);
});

test('score: everything caught and quiet passes', () => {
  const { files } = parseManifest(JSON.stringify(corpus()), BASE);
  const s = score(files, results(files));
  assert.equal(s.pass, true, s.reasons.join('; '));
  const clean = s.groups.find((g) => g.category === 'phrase' && g.condition === 'clean');
  assert.deepEqual([clean.caught, clean.expected, clean.rate], [15, 15, 1]);
  assert.equal(s.backgroundSeconds, 3600);
  assert.match(report(s), /PASS/);
});

test('score: each condition must reach 90% on its own', () => {
  const { files } = parseManifest(JSON.stringify(corpus()), BASE);
  // 1 miss of 15 = 93.3% (passes); 2 misses of 15 = 86.7% (fails), even though overall it is 28/30 = 93.3%.
  assert.equal(score(files, results(files, { miss: ['p/david-1-game.wav'] })).pass, true);
  const s = score(files, results(files, { miss: ['p/david-1-game.wav', 'p/zira-2-game.wav'] }));
  assert.equal(s.pass, false);
  assert.match(s.reasons.join(' '), /phrase\/game: 86\.7% caught/);
  assert.deepEqual(s.misses.map((m) => m.path), ['p/david-1-game.wav', 'p/zira-2-game.wav']);
  assert.match(report(s), /missed: p\/zira-2-game\.wav/);
});

test('score: one fire on a near-miss or on the background fails', () => {
  const { files } = parseManifest(JSON.stringify(corpus()), BASE);
  let s = score(files, results(files, { fire: ['n/1-game.wav'] }));
  assert.equal(s.pass, false);
  assert.match(s.reasons.join(' '), /near-miss: 1 false fire/);
  s = score(files, results(files, { fire: ['bg/2.wav'] }));
  assert.match(s.reasons.join(' '), /background: 1 false fire/);
  assert.match(report(s), /FIRED: {2}bg\/2\.wav 12\.3s computer_open_studio/);
});

test('score: a second hit on a phrase file is not a false fire (the listener cooldown takes it)', () => {
  const { files } = parseManifest(JSON.stringify(corpus()), BASE);
  const s = score(files, results(files, { extra: ['p/mark-3-clean.wav'] }));
  assert.equal(s.pass, true);
  assert.equal(s.duplicates.length, 1);
});

test('score: variants are reported, not gated', () => {
  const { files } = parseManifest(JSON.stringify(corpus()), BASE);
  const s = score(files, results(files, { miss: ['v/start.wav'] }));
  assert.equal(s.pass, true);
  assert.equal(s.groups.find((g) => g.category === 'variant').rate, 0);
});

test('score: too few voices, takes, conditions or background minutes fail', () => {
  const m = corpus();
  const drop = (pred) => {
    const c = { ...m, files: m.files.filter((f) => !pred(f)) };
    const { files } = parseManifest(JSON.stringify(c), BASE);
    return score(files, results(files)).reasons.join(' ');
  };
  assert.match(drop((f) => f.voice === 'mark' && f.category === 'phrase'), /2 voice\(s\), need 3/);
  assert.match(drop((f) => f.path === 'p/zira-5-game.wav'), /voice zira: 4 game take\(s\), need 5/);
  assert.match(drop((f) => f.category === 'phrase' && f.condition === 'game'), /no phrase takes with game audio/);
  assert.match(drop((f) => f.category === 'phrase' && f.condition === 'clean'), /no clean phrase takes/);
  assert.match(drop((f) => f.path === 'bg/2.wav'), /30\.0 min of background audio, need 60/);
  assert.match(drop((f) => f.category === 'near-miss'), /no near-miss files/);
});

test('score: a file the exe never reported on counts as no hits', () => {
  const { files } = parseManifest(JSON.stringify(corpus()), BASE);
  const s = score(files, new Map());
  assert.equal(s.pass, false);
  assert.equal(s.groups.find((g) => g.category === 'phrase' && g.condition === 'clean').caught, 0);
});

test('styles: the phrase rate per style (or per take), per condition and overall, with a one-line summary', () => {
  const STYLES = ['plain', 'fast', 'slow-full-stop', 'soft', 'lead-in'];
  const m = corpus();
  for (const f of m.files) if (f.category === 'phrase') f.style = STYLES[f.take - 1];
  const { files } = parseManifest(JSON.stringify(m), BASE);
  // every slow-full-stop take missed: 6 of 30 (80% per condition, below the gate)
  const s = score(files, results(files, { miss: files.filter((f) => f.style === 'slow-full-stop').map((f) => f.path) }));
  assert.equal(s.pass, false);
  assert.equal(s.styles.length, 5);
  const slow = s.styles.find((st) => st.style === 'slow-full-stop');
  assert.deepEqual([slow.caught, slow.expected, slow.meets], [0, 6, false]);
  assert.deepEqual(slow.byCondition, { clean: { expected: 3, caught: 0 }, game: { expected: 3, caught: 0 } });
  assert.ok(s.styles.filter((st) => st.style !== 'slow-full-stop').every((st) => st.meets && st.rate === 1));
  assert.equal(s.styleSummary, 'all styles >= 90% except slow-full-stop (0/6)');
  const text = report(s);
  assert.match(text, /phrase by style \(clean \/ game \/ all\):/);
  assert.match(text, /slow-full-stop +0\/3 +0\/3 +0\/6 \(0\.0%\) {2}below 90%/);
  assert.match(text, /styles: all styles >= 90% except slow-full-stop \(0\/6\)/);

  // Without a style, takes are named by number.
  const bare = parseManifest(JSON.stringify(corpus()), BASE).files;
  assert.deepEqual(score(bare, results(bare)).styles.map((st) => st.style), ['take 1', 'take 2', 'take 3', 'take 4', 'take 5']);
  assert.equal(score(bare, results(bare)).styleSummary, 'all 5 styles >= 90%');
  assert.equal(styleSummary([]), '');
  assert.equal(styleSummary([{ style: 'a', caught: 0, expected: 2 }]), 'no style >= 90%');
  assert.throws(() => parseManifest(JSON.stringify({ version: 1, files: [{ path: 'a.wav', category: 'phrase', condition: 'clean', voice: 'v', expect: 1, style: '' }] }), BASE), /style/);
});

test('parseArgs: needs --exe and --manifest; numbers checked', () => {
  assert.deepEqual(parseArgs(['--exe', 'w.exe', '--manifest', 'm.json', '--threshold', '0.3', '--jobs', '4']), { exe: 'w.exe', manifest: 'm.json', threshold: '0.3', jobs: '4' });
  assert.throws(() => parseArgs(['--manifest', 'm.json']), /--exe and --manifest/);
  assert.throws(() => parseArgs(['--exe', 'w.exe', '--manifest', 'm.json', '--threshold', 'x']), /--threshold needs a number/);
  assert.throws(() => parseArgs(['--exe', 'w.exe', '--manifest', 'm.json', '--jobs', '0']), /--jobs/);
  assert.throws(() => parseArgs(['--exe', 'w.exe', '--manifest', 'm.json', '--dry-run', 'x']), /unknown/);
  assert.throws(() => parseArgs(['--exe']), /incomplete/);
});

test('the pass mark is the plan\'s', () => {
  assert.deepEqual(PASS_MARK, { minHitRate: 0.9, minVoices: 3, minTakesPerVoice: 5, maxFalseFires: 0, minBackgroundSeconds: 3600 });
});

