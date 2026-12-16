import { test } from 'node:test';
import assert from 'node:assert/strict';
import { makeJobs, makeChatLines, wakePhraseIn, CHAT_LINES, VOICES, TAKES, NEAR_MISSES } from './corpus-text.mjs';

test('wakePhraseIn: the lead word then open/start/launch (the) studio, however it is punctuated', () => {
  for (const s of ['Computer, open the Studio.', 'computer open studio', 'Computer... start the studio lights', 'COMPUTER, LAUNCH THE STUDIO', 'Computer, opening the studio'])
    assert.equal(wakePhraseIn(s), true, s);
  for (const s of ['Computer, open Steam.', 'Open the Studio.', "The studio's open.", 'My computer opened the wrong file.', 'Computer, the studio called.', 'Computer, open the downloads folder.'])
    assert.equal(wakePhraseIn(s), false, s);
});

test('chat lines: as many as asked, all different, none says the open phrase, and the trap words are in them', () => {
  const lines = makeChatLines(CHAT_LINES);
  assert.equal(lines.length, CHAT_LINES);
  assert.equal(new Set(lines).size, lines.length);
  assert.ok(lines.every((l) => !wakePhraseIn(l)));
  for (const w of ['computer', 'studio', 'open', 'start', 'launch']) {
    assert.ok(lines.filter((l) => l.toLowerCase().includes(w)).length >= 100, `${w} appears in at least 100 lines`);
  }
  assert.deepEqual(makeChatLines(50), makeChatLines(50), 'deterministic');
});

test('jobs: every voice says the phrase in 5 takes and every near-miss in the same takes', () => {
  const jobs = makeJobs();
  assert.ok(VOICES.length >= 3);
  assert.equal(TAKES.length, 5);
  assert.equal(new Set(TAKES.map((t) => t.style)).size, 5, 'each take has its own style name');
  assert.ok(jobs.filter((j) => j.set !== 'chat').every((j) => typeof j.style === 'string' && j.style !== ''));
  for (const v of VOICES) {
    assert.equal(jobs.filter((j) => j.set === 'phrase' && j.voiceId === v.id).length, 5);
    assert.equal(jobs.filter((j) => j.set === 'near-miss' && j.voiceId === v.id).length, 5 * NEAR_MISSES.length);
  }
  assert.equal(new Set(jobs.map((j) => j.file)).size, jobs.length, 'one file per job');
  assert.ok(jobs.every((j) => j.ssml.startsWith('<speak') && j.ssml.endsWith('</speak>')));
});
