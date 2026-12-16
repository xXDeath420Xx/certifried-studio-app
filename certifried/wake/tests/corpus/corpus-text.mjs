#!/usr/bin/env node
// wake-to-open Task 8, corpus step 1 of 3: the words. Writes <corpus>/tts-jobs.json, the list of every recording that
// corpus-tts.ps1 makes with the Windows SAPI voices on this PC. Nothing is downloaded (controller ruling R14) and no
// audio is committed: the corpus lives in a scratch folder.
//   node certifried/wake/tests/corpus/corpus-text.mjs <corpus folder>
// Then: corpus-tts.ps1 <corpus folder>, corpus-mix.mjs <corpus folder>, and certifried/tools/wake-check.mjs.
//
// Deterministic: a fixed seed, so the same jobs come out every time.
//
// What it lists:
// - phrase:    "Computer, open the Studio", every voice x 5 takes (TAKES: pitch, rate, pause, volume, a sentence before).
// - variant:   the other three tails ("start the Studio", "launch the Studio", "open Studio"), every voice x 1 take.
// - near-miss: the plan's four (Global Constraints pass mark), every voice x the same 5 takes.
// - chat:      CHAT_LINES varied sentences read as stream chat (TTS chat readouts) and as game commentary. They use
//              "computer", "studio", "open", "start" and "launch" in other ways on purpose (the lead word with other
//              commands, "open the studio" without the lead word, "the studio's open", OBS Studio, open fire, launch
//              day...). None says the open phrase itself: wakePhraseIn() rejects any line where the lead word is
//              followed by open/start/launch and (the) studio.
import { mkdirSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

// The SAPI voices installed on the owner's PC (Windows 11 26300). "Microsoft David" (OneCore) is left out: through
// System.Speech it gives byte-identical audio to "Microsoft David Desktop".
export const VOICES = [
  { id: 'david', name: 'Microsoft David Desktop' },
  { id: 'zira', name: 'Microsoft Zira Desktop' },
  { id: 'zira1c', name: 'Microsoft Zira' },
  { id: 'mark', name: 'Microsoft Mark' },
];

export const PHRASE = 'Computer, open the Studio.';
export const VARIANTS = ['Computer, start the Studio.', 'Computer, launch the Studio.', 'Computer, open Studio.'];
export const NEAR_MISSES = [
  'Computer, open Steam.',
  'Computer, open the downloads folder.',
  'Open the Studio.',
  "The studio's open.",
];
export const CHAT_LINES = 3000;

// Five takes of one line. `text` is the line as written; each take changes how it is said. `style` names the take in
// the manifest, so certifried/tools/wake-check.mjs can report the hit rate per way of saying it.
export const TAKES = [
  { take: 1, style: 'plain', pitch: 'default', rate: 'medium', volume: 'default', form: (t) => esc(t) },
  { take: 2, style: 'fast-high-no-comma', pitch: 'high', rate: 'fast', volume: 'default', form: (t) => esc(t.replace(/,/g, '')) },
  { take: 3, style: 'slow-low-full-stop', pitch: 'low', rate: 'slow', volume: 'default', form: (t) => withPause(t) },
  { take: 4, style: 'x-low-soft-lower-case', pitch: 'x-low', rate: 'medium', volume: 'soft', form: (t) => esc(t.toLowerCase()) },
  { take: 5, style: 'x-high-fast-loud-lead-in', pitch: 'x-high', rate: 'fast', volume: 'loud', form: (t) => `Okay, let's go. <break time="300ms"/>${esc(t)}` },
];

function esc(s) {
  return s.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/'/g, '&apos;');
}

// "Computer, open X" -> "Computer. <pause> open X"; a line without a comma is left as it is.
function withPause(t) {
  const i = t.indexOf(',');
  if (i < 0) return esc(t);
  return `${esc(t.slice(0, i))}. <break time="400ms"/>${esc(t.slice(i + 1).trim())}`;
}

export function ssml(body, { pitch = 'default', rate = 'medium', volume = 'default' } = {}) {
  return `<speak version="1.0" xmlns="http://www.w3.org/2001/10/synthesis" xml:lang="en-US"><prosody pitch="${pitch}" rate="${rate}" volume="${volume}">${body}</prosody></speak>`;
}

// True when a sentence says the open phrase (lead word, then open/start/launch, then "studio" or "the studio").
export function wakePhraseIn(text) {
  return /\bcomputer\W+(open|start|launch)\w*\W+(the\W+)?studio/i.test(text);
}

// mulberry32
export function rng(seed) {
  let a = seed >>> 0;
  return () => {
    a = (a + 0x6d2b79f5) >>> 0;
    let t = a;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

const W = {
  user1: ['pixel', 'turbo', 'sleepy', 'crispy', 'noodle', 'ghost', 'lucky', 'salty', 'cosmic', 'frosty', 'mighty', 'tiny', 'grumpy', 'shadow', 'neon', 'rusty', 'happy', 'wild', 'silent', 'golden'],
  user2: ['wolf', 'panda', 'gamer', 'otter', 'knight', 'taco', 'fox', 'badger', 'pilot', 'wizard', 'goose', 'raccoon', 'ninja', 'potato', 'dragon', 'falcon', 'muffin', 'shark', 'cactus', 'robot'],
  object: ['door', 'map', 'chest', 'inventory', 'menu', 'settings', 'gate', 'loot box', 'shop', 'vault', 'hatch', 'garage', 'portal', 'crate', 'locker', 'window', 'trunk', 'bunker', 'quest log', 'skill tree'],
  startable: ['match', 'round', 'raid', 'engine', 'car', 'timer', 'stream', 'giveaway', 'podcast', 'race', 'heist', 'mission', 'boss fight', 'tournament', 'countdown', 'generator', 'next level', 'playlist', 'poll', 'drill'],
  launchable: ['rocket', 'missile', 'grenade', 'drone', 'flare', 'satellite', 'probe', 'firework', 'airstrike', 'torpedo', 'glider', 'catapult', 'jet', 'harpoon', 'shuttle'],
  app: ['Steam', 'Discord', 'Spotify', 'the browser', 'the calculator', 'the downloads folder', 'my documents', 'the map', 'the door', 'the garage', 'YouTube', 'the inventory', 'the settings', 'the music player', 'the camera', 'notepad', 'the weather', 'the calendar', 'the game', 'the launcher'],
  computerCmd: ['play some music', "what's the weather", 'set a timer for five minutes', 'turn off the lights', 'mute the game', 'skip this song', 'how far is the moon', 'take a screenshot', 'pause the music', 'start recording', 'start a timer', 'launch the rocket', 'open fire', 'stop the stream', 'turn it up', 'say hello to chat', 'what time is it', 'roll a dice', 'shut down', 'save the clip'],
  place: ['the bridge', 'the tower', 'the warehouse', 'the river', 'the left side', 'the hill', 'the rooftop', 'the tunnel', 'the farm', 'the docks', 'the stadium', 'the mall', 'the castle', 'the swamp', 'the beach', 'the factory', 'the crater', 'the lighthouse', 'the market', 'the bunker'],
  player: ['Crispy', 'the sniper', 'their medic', 'the tank', 'the last guy', 'our team', 'the other squad', 'the computer player', 'the bot', 'the boss', 'Wolfz', 'the healer', 'blue team', 'red team', 'the jungler', 'their captain'],
  studioWho: ['The studio behind this game', 'That indie studio', 'The animation studio', 'The recording studio', 'The art studio downtown', 'A small studio in Canada', 'The dance studio', 'The studio audience', 'The yoga studio', 'The photo studio', 'OBS Studio', 'Visual Studio', 'The studio apartment', 'The studio lights', 'The pottery studio'],
  studioDoes: ['just announced a sequel', 'is hiring artists', 'released a patch today', 'opened a second office', 'is closed on Sundays', 'keeps crashing on me', 'went quiet for a year', 'got bought out', 'is open late tonight', 'started a new project', 'launched a demo', 'sounds amazing', 'needs new speakers', 'opens at nine', 'started streaming too'],
  computerThing: ['My computer', 'This computer', 'The computer', 'Your computer', 'Our school computer', 'The old computer', 'My brother\'s computer', 'The library computer', 'That gaming computer', 'The work computer'],
  computerDoes: ['crashed during the boss fight', 'is way too loud', 'started updating again', 'cannot run this game', 'is cheating, I swear', 'froze for ten seconds', 'needs more RAM', 'opened the wrong file', 'launched the old version', 'just blue screened', 'restarted by itself', 'sounds like a jet engine', 'is older than me', 'took forever to start', 'runs it at sixty frames'],
  time: ['tonight', 'tomorrow', 'on Friday', 'this weekend', 'at noon', 'after the stream', 'next week', 'in an hour', 'later', 'right now'],
  react: ['lol', 'no way', 'that was clean', 'gg', 'clip it', 'unlucky', 'let\'s go', 'oh my god', 'pog', 'what a play', 'so close', 'chat is going crazy', 'hype', 'rip', 'nice shot'],
  greet: ['hi everyone', 'hello from Germany', 'good morning chat', 'first time here', 'just got home', 'back from work', 'hey Wolfz', 'love the new overlay', 'what game is this', 'how long have you been live'],
};

function pick(r, a) {
  return a[Math.floor(r() * a.length)];
}
function cap(s) {
  return s.charAt(0).toUpperCase() + s.slice(1);
}

const CHAT_FORMS = [
  (r) => `${cap(pick(r, W.greet))}.`,
  (r) => `Can you open the ${pick(r, W.object)}?`,
  (r) => `Open the ${pick(r, W.object)} first.`,
  (r) => `Did you open the studio door ${pick(r, W.time)}?`,
  (r) => `Is the studio open ${pick(r, W.time)}?`,
  (r) => `Start the ${pick(r, W.startable)} already.`,
  (r) => `When does the ${pick(r, W.startable)} start?`,
  (r) => `Launch the ${pick(r, W.launchable)} now.`,
  (r) => `Computer, ${pick(r, W.computerCmd)}.`,
  (r) => `Computer, open ${pick(r, W.app)}.`,
  (r) => `${pick(r, W.studioWho)} ${pick(r, W.studioDoes)}.`,
  (r) => `${pick(r, W.computerThing)} ${pick(r, W.computerDoes)}.`,
  (r) => `The studio's open ${pick(r, W.time)}, come by.`,
  (r) => `Open the studio ${pick(r, ['lights', 'doors', 'files', 'settings', 'chat', 'scene'])} please.`,
  (r) => `Start the studio ${pick(r, ['recording', 'tour', 'cleanup', 'session'])} ${pick(r, W.time)}.`,
  (r) => `${cap(pick(r, W.react))}, ${pick(r, W.react)}.`,
  (r) => `Is it launch day ${pick(r, W.time)}?`,
  (r) => `Open world games are the best.`,
  (r) => `I opened ${pick(r, W.app)} and ${pick(r, W.computerThing).toLowerCase()} ${pick(r, W.computerDoes)}.`,
  (r) => `Starting the ${pick(r, W.startable)} in ${2 + Math.floor(r() * 9)} minutes.`,
  (r) => `Computer science homework can wait, ${pick(r, W.react)}.`,
  (r) => `Open studio night at the art center ${pick(r, W.time)}.`,
  (r) => `The computer opened the ${pick(r, W.object)} by itself.`,
  (r) => `Computer, the studio called ${pick(r, W.time)}.`,
  (r) => `My studio computer is open on the desk.`,
];

const READOUTS = [
  (u, m) => `${u} says: ${m}`,
  (u, m) => `${u}: ${m}`,
  (u, m) => `${u} said ${m}`,
  (u, m, r) => `${u} cheered ${pick(r, [100, 250, 500, 1000])} bits. ${m}`,
  (u, m, r) => `${u} subscribed for ${2 + Math.floor(r() * 30)} months. ${m}`,
  (u) => `Thank you for the follow, ${u}.`,
  (u, m, r) => `${u} is raiding with ${5 + Math.floor(r() * 200)} viewers.`,
];

const COMMENTARY = [
  (r) => `${cap(pick(r, W.player))} launches a ${pick(r, W.launchable)} at ${pick(r, W.place)}.`,
  (r) => `Open fire on ${pick(r, W.place)}!`,
  (r) => `They're starting to push ${pick(r, W.place)}.`,
  (r) => `Opening the ${pick(r, W.object)} now, cover me.`,
  (r) => `Start the ${pick(r, W.startable)}, we're ready.`,
  (r) => `${cap(pick(r, W.player))} is opening ${pick(r, W.place)} up.`,
  (r) => `Launch pad is ready, go go go.`,
  (r) => `Okay chat, I'm going to open the ${pick(r, W.object)} and see what's inside.`,
  (r) => `The studio that made this game really cooked.`,
  (r) => `${cap(pick(r, W.player))} is down, ${pick(r, W.react)}.`,
  (r) => `We need to start over from ${pick(r, W.place)}.`,
  (r) => `That ${pick(r, W.launchable)} came out of nowhere.`,
  (r) => `The computer team is camping ${pick(r, W.place)} again.`,
  (r) => `Wait, is the shop open yet? Open it, open it.`,
  (r) => `I'll start the ${pick(r, W.startable)} after this one, chat.`,
  (r) => `Studio mode is on, scenes are ready.`,
  (r) => `Computer, ${pick(r, W.computerCmd)}. Okay, it didn't hear me.`,
  (r) => `Let me open the studio settings real quick, no wait, never mind.`,
  (r) => `They launched it from ${pick(r, W.place)}, rotate now.`,
  (r) => `${cap(pick(r, W.react))}! ${cap(pick(r, W.player))} just wiped the whole squad.`,
];

function chatLine(r) {
  if (r() < 0.62) {
    const user = `${pick(r, W.user1)} ${pick(r, W.user2)}${r() < 0.5 ? ` ${Math.floor(r() * 99)}` : ''}`;
    return pick(r, READOUTS)(user, pick(r, CHAT_FORMS)(r), r);
  }
  return pick(r, COMMENTARY)(r);
}

// count unique lines (or as many as the forms allow in 50x the attempts), none saying the open phrase.
export function makeChatLines(count, seed = 8) {
  const r = rng(seed);
  const seen = new Set();
  for (let tries = 0; seen.size < count && tries < count * 50; tries++) {
    const line = chatLine(r);
    if (!wakePhraseIn(line)) seen.add(line);
  }
  return [...seen];
}

const RATES = ['slow', 'medium', 'medium', 'fast', 'x-fast'];
const PITCHES = ['x-low', 'low', 'default', 'default', 'high', 'x-high'];

export function makeJobs() {
  const jobs = [];
  for (const v of VOICES) {
    for (const t of TAKES) {
      jobs.push({ set: 'phrase', file: `tts/phrase/${v.id}-t${t.take}.wav`, voice: v.name, voiceId: v.id, take: t.take, style: t.style, text: PHRASE, ssml: ssml(t.form(PHRASE), t) });
      NEAR_MISSES.forEach((n, i) => {
        jobs.push({ set: 'near-miss', file: `tts/near/${v.id}-n${i + 1}-t${t.take}.wav`, voice: v.name, voiceId: v.id, take: t.take, style: t.style, text: n, ssml: ssml(t.form(n), t) });
      });
    }
    VARIANTS.forEach((p, i) => {
      jobs.push({ set: 'variant', file: `tts/variant/${v.id}-v${i + 1}.wav`, voice: v.name, voiceId: v.id, take: 1, style: TAKES[0].style, text: p, ssml: ssml(TAKES[0].form(p), TAKES[0]) });
    });
  }
  const r = rng(80);
  makeChatLines(CHAT_LINES).forEach((line, i) => {
    const v = VOICES[i % VOICES.length];
    const prosody = { pitch: pick(r, PITCHES), rate: pick(r, RATES), volume: 'default' };
    jobs.push({ set: 'chat', file: `tts/chat/c${String(i).padStart(4, '0')}.wav`, voice: v.name, voiceId: v.id, text: line, ssml: ssml(esc(line), prosody) });
  });
  return jobs;
}

function main() {
  const dir = process.argv[2];
  if (!dir) {
    console.error('usage: node corpus-text.mjs <corpus folder>');
    process.exit(1);
  }
  const out = resolve(dir);
  mkdirSync(out, { recursive: true });
  const jobs = makeJobs();
  writeFileSync(join(out, 'tts-jobs.json'), JSON.stringify(jobs, null, 1) + '\n');
  const by = {};
  for (const j of jobs) by[j.set] = (by[j.set] ?? 0) + 1;
  console.log(`tts-jobs.json: ${jobs.length} jobs ${JSON.stringify(by)}`);
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) main();
