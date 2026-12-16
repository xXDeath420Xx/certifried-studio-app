#!/usr/bin/env node
// wake-to-open Task 8, corpus step 3 of 3: the mix. Reads the TTS recordings corpus-tts.ps1 made and writes the corpus
// certifried/tools/wake-check.mjs runs over, plus <corpus>/manifest.json. 16 kHz mono 16-bit PCM throughout.
//   node certifried/wake/tests/corpus/corpus-mix.mjs <corpus folder>
//
// Nothing is downloaded (ruling R14), so "game and stream audio" is a stand-in made here, all synthetic:
// - gameBed(): layers of pink and brown noise (wind, room, rumble), music (a chord loop of 4-partial tones with a bass
//   line, kick, snare and hats at 84-150 bpm), explosions (low-passed noise bursts with a long decay and a sub thump),
//   gunfire (bursts of 3-15 short clicks), an engine (a sawtooth at 45-110 Hz with a slow wobble), UI beeps and footsteps.
//   Each 20-60 s scene picks a random set of layers and gains.
// - Background files (BG_FILES x BG_MINUTES = 3.6 h, so every chat line is placed at least once): two speech streams
//   over the bed. Stream A reads the chat lines (in a shuffled order) one after another (TTS chat readouts); stream B is
//   sparser, 6-14 dB lower, and overlaps A (commentary). Each scene is one of:
//   speech over the bed at -3..+20 dB SNR (60%), the bed alone (15%), speech alone (15%), the bed louder than the speech,
//   -6..0 dB (10%). Each file then gets its own level (overall RMS -38..-16 dBFS) and never clips.
// - Phrase and near-miss takes: "clean" is the TTS take with 1 s of silence before and after; "game" is the same take
//   over a fresh gameBed() scene at 15, 10 or 5 dB SNR (cycling), half of them with a chat line 12-18 dB under the take.
// SNR here is the take's active-speech RMS (20 ms frames above a tenth of the loudest) against the bed's RMS.
import { readFileSync, writeFileSync, mkdirSync, existsSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { rng } from './corpus-text.mjs';

export const RATE = 16000;
const BG_FILES = 36;
const BG_MINUTES = 6;
const GAME_SNRS = [15, 10, 5];
const SPEECH_RMS = 0.08;

export function readWav(file) {
  const b = readFileSync(file);
  if (b.toString('ascii', 0, 4) !== 'RIFF' || b.toString('ascii', 8, 12) !== 'WAVE') throw new Error(`not a WAV: ${file}`);
  let off = 12, fmt = null;
  while (off + 8 <= b.length) {
    const id = b.toString('ascii', off, off + 4), size = b.readUInt32LE(off + 4), body = off + 8;
    if (id === 'fmt ') fmt = { format: b.readUInt16LE(body), channels: b.readUInt16LE(body + 2), rate: b.readUInt32LE(body + 4), bits: b.readUInt16LE(body + 14) };
    else if (id === 'data') {
      if (!fmt || fmt.format !== 1 || fmt.bits !== 16 || fmt.channels !== 1 || fmt.rate !== RATE) throw new Error(`want 16 kHz mono 16-bit PCM: ${file}`);
      const n = Math.floor(Math.min(size, b.length - body) / 2);
      const x = new Float32Array(n);
      for (let i = 0; i < n; i++) x[i] = b.readInt16LE(body + 2 * i) / 32768;
      return x;
    }
    off = body + size + (size & 1);
  }
  throw new Error(`no data chunk: ${file}`);
}

export function writeWav(file, x) {
  const n = x.length, b = Buffer.alloc(44 + 2 * n);
  b.write('RIFF', 0, 'ascii'); b.writeUInt32LE(36 + 2 * n, 4); b.write('WAVE', 8, 'ascii');
  b.write('fmt ', 12, 'ascii'); b.writeUInt32LE(16, 16); b.writeUInt16LE(1, 20); b.writeUInt16LE(1, 22);
  b.writeUInt32LE(RATE, 24); b.writeUInt32LE(RATE * 2, 28); b.writeUInt16LE(2, 32); b.writeUInt16LE(16, 34);
  b.write('data', 36, 'ascii'); b.writeUInt32LE(2 * n, 40);
  for (let i = 0; i < n; i++) b.writeInt16LE(Math.max(-32768, Math.min(32767, Math.round(x[i] * 32767))), 44 + 2 * i);
  mkdirSync(dirname(file), { recursive: true });
  writeFileSync(file, b);
}

function rms(x, from = 0, to = x.length) {
  let s = 0;
  for (let i = from; i < to; i++) s += x[i] * x[i];
  return to > from ? Math.sqrt(s / (to - from)) : 0;
}

// RMS of the 20 ms frames louder than a tenth of the loudest frame (the speech, not the pauses).
export function activeRms(x) {
  const f = RATE / 50, frames = [];
  for (let i = 0; i + f <= x.length; i += f) frames.push(rms(x, i, i + f));
  const top = Math.max(0, ...frames);
  const on = frames.filter((v) => v > top / 10);
  return on.length ? Math.sqrt(on.reduce((a, v) => a + v * v, 0) / on.length) : 0;
}

const db = (d) => Math.pow(10, d / 20);
const uni = (r, a, b) => a + (b - a) * r();

// ---- the synthetic game bed ----
function addPink(out, r, g) {
  let b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
  for (let i = 0; i < out.length; i++) {
    const w = r() * 2 - 1;
    b0 = 0.99886 * b0 + w * 0.0555179; b1 = 0.99332 * b1 + w * 0.0750759; b2 = 0.969 * b2 + w * 0.153852;
    b3 = 0.8665 * b3 + w * 0.3104856; b4 = 0.55 * b4 + w * 0.5329522; b5 = -0.7616 * b5 - w * 0.016898;
    out[i] += g * 0.11 * (b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362); b6 = w * 0.115926;
  }
}
function addBrown(out, r, g) {
  let y = 0;
  for (let i = 0; i < out.length; i++) { y = (y + 0.02 * (r() * 2 - 1)) * 0.998; out[i] += g * 3 * y; }
}
function tone(out, at, dur, f, g, partials, r, decay = 3) {
  const s = Math.floor(at * RATE), n = Math.min(Math.floor(dur * RATE), out.length - s);
  const ph = r() * 6.28;
  for (let i = 0; i < n; i++) {
    const t = i / RATE, env = Math.min(1, t / 0.01) * Math.exp(-decay * t / dur);
    let v = 0;
    for (let k = 1; k <= partials; k++) v += Math.sin(6.2832 * f * k * t + ph * k) / k;
    out[s + i] += g * env * v;
  }
}
function burst(out, at, dur, g, cutoff, r, sub = 0) {
  const s = Math.floor(at * RATE), n = Math.min(Math.floor(dur * RATE), out.length - s);
  let y = 0;
  for (let i = 0; i < n; i++) {
    const t = i / RATE, env = Math.min(1, t / 0.004) * Math.exp(-5 * t / dur);
    const a = Math.min(1, (cutoff * (1 - 0.8 * t / dur)) * 6.2832 / RATE);
    y += a * ((r() * 2 - 1) - y);
    out[s + i] += g * env * (y * 2 + sub * Math.sin(6.2832 * 48 * t));
  }
}
const SCALE = [0, 2, 3, 5, 7, 8, 10];
function addMusic(out, r, g) {
  const sec = out.length / RATE, bpm = uni(r, 84, 150), beat = 60 / bpm, root = 110 * Math.pow(2, Math.floor(r() * 12) / 12);
  const prog = [0, 5, 3, 4].map(() => SCALE[Math.floor(r() * 7)]);
  for (let b = 0, t = 0; t < sec; b++, t += beat) {
    const deg = prog[Math.floor(b / 4) % 4], f = root * Math.pow(2, deg / 12);
    if (b % 4 === 0) for (const iv of [0, 3, 7]) tone(out, t, beat * 4, f * Math.pow(2, iv / 12) * 2, g * 0.12, 4, r, 2);
    tone(out, t, beat * 0.9, f / 2, g * 0.25, 2, r, 4);
    if (b % 2 === 0) { const s = Math.floor(t * RATE); for (let i = 0; i < 0.25 * RATE && s + i < out.length; i++) { const u = i / RATE; out[s + i] += g * 0.6 * Math.exp(-14 * u) * Math.sin(6.2832 * (45 + 80 * Math.exp(-30 * u)) * u); } }
    else burst(out, t, 0.15, g * 0.3, 3000, r);
    burst(out, t + beat / 2, 0.03, g * 0.15, 7000, r);
    if (r() < 0.3) tone(out, t + beat / 2, beat / 2, f * 4 * Math.pow(2, SCALE[Math.floor(r() * 7)] / 12), g * 0.08, 3, r, 3);
  }
}
function addExplosions(out, r, g) {
  const sec = out.length / RATE;
  for (let t = uni(r, 0, 8); t < sec - 0.2; t += uni(r, 3, 25)) burst(out, t, uni(r, 0.6, 2.5), g * uni(r, 0.5, 1.4), uni(r, 300, 2500), r, 0.6);
}
function addGunfire(out, r, g) {
  const sec = out.length / RATE;
  for (let t = uni(r, 0, 5); t < sec - 2; t += uni(r, 2, 15)) {
    const shots = 3 + Math.floor(r() * 13), gap = uni(r, 0.06, 0.14), lvl = g * uni(r, 0.4, 1.2);
    for (let k = 0; k < shots; k++) burst(out, t + k * gap, uni(r, 0.025, 0.06), lvl, uni(r, 2500, 6000), r, 0.2);
  }
}
function addEngine(out, r, g) {
  const f0 = uni(r, 45, 110), lfo = uni(r, 0.1, 0.5);
  let ph = 0, y = 0;
  for (let i = 0; i < out.length; i++) {
    const f = f0 * (1 + 0.15 * Math.sin(6.2832 * lfo * i / RATE));
    ph = (ph + f / RATE) % 1;
    y += 0.08 * ((ph * 2 - 1) - y);
    out[i] += g * 0.8 * y;
  }
}
function addBeeps(out, r, g) {
  const sec = out.length / RATE;
  for (let t = uni(r, 0, 4); t < sec - 0.3; t += uni(r, 1, 9)) tone(out, t, uni(r, 0.06, 0.2), uni(r, 600, 2000), g * 0.3, 1, r, 1);
}
function addSteps(out, r, g) {
  const sec = out.length / RATE, gap = uni(r, 0.3, 0.6);
  for (let t = 0; t < sec - 0.1; t += gap * uni(r, 0.9, 1.1)) burst(out, t, 0.08, g * 0.35, 400, r);
}
const LAYERS = { pink: addPink, brown: addBrown, music: addMusic, explosions: addExplosions, gunfire: addGunfire, engine: addEngine, beeps: addBeeps, steps: addSteps };

// One scene of game audio, RMS 1. Returns the samples and the layers used.
export function gameBed(seconds, r) {
  const out = new Float32Array(Math.round(seconds * RATE));
  const names = Object.keys(LAYERS).filter(() => r() < 0.45);
  if (!names.length) names.push(r() < 0.5 ? 'music' : 'explosions');
  for (const name of names) LAYERS[name](out, r, uni(r, 0.3, 1));
  const v = rms(out) || 1;
  for (let i = 0; i < out.length; i++) out[i] /= v;
  return { x: out, layers: names };
}

function addAt(out, x, at, g) {
  for (let i = 0; i < x.length && at + i < out.length; i++) out[at + i] += g * x[i];
}

function fitPeak(x, peak = 0.97) {
  let p = 0;
  for (const v of x) p = Math.max(p, Math.abs(v));
  if (p > peak) for (let i = 0; i < x.length; i++) x[i] *= peak / p;
  return x;
}

// ---- background files ----
function backgroundFile(lines, next, r) {
  const n = BG_MINUTES * 60 * RATE, out = new Float32Array(n), speech = new Float32Array(n);
  const scenes = [], used = [];
  let pos = 0;
  while (pos < n) {
    const len = Math.min(n - pos, Math.round(uni(r, 20, 60) * RATE)), u = r();
    const mode = u < 0.6 ? 'speech+game' : u < 0.75 ? 'game' : u < 0.9 ? 'speech' : 'game-louder';
    const snr = mode === 'speech+game' ? uni(r, -3, 20) : mode === 'game-louder' ? uni(r, -6, 0) : null;
    if (mode !== 'game') {
      // stream A: chat readouts back to back; stream B: sparser commentary, quieter, overlapping A
      for (let t = pos + Math.round(uni(r, 0, 1) * RATE); t < pos + len;) {
        const x = lines[next.i++ % lines.length]; used.push(x.id);
        addAt(speech, x.x, t, (SPEECH_RMS / (x.active || 1)) * db(uni(r, -6, 3)));
        t += x.x.length + Math.round(uni(r, 0.2, 2.5) * RATE);
      }
      for (let t = pos + Math.round(uni(r, 1, 6) * RATE); t < pos + len; t += Math.round(uni(r, 4, 12) * RATE)) {
        const x = lines[next.i++ % lines.length]; used.push(x.id);
        addAt(speech, x.x, t, (SPEECH_RMS / (x.active || 1)) * db(-uni(r, 6, 14)));
        t += x.x.length;
      }
    }
    if (mode !== 'speech') {
      const bed = gameBed(len / RATE, r), g = mode === 'game' ? SPEECH_RMS * db(uni(r, -10, 6)) : SPEECH_RMS / db(snr);
      addAt(out, bed.x, pos, g);
      scenes.push({ at: +(pos / RATE).toFixed(1), seconds: +(len / RATE).toFixed(1), mode, snrDb: snr === null ? null : +snr.toFixed(1), layers: bed.layers });
    } else scenes.push({ at: +(pos / RATE).toFixed(1), seconds: +(len / RATE).toFixed(1), mode, snrDb: null, layers: [] });
    pos += len;
  }
  for (let i = 0; i < n; i++) out[i] += speech[i];
  const level = uni(r, -38, -16), v = rms(out) || 1;
  for (let i = 0; i < n; i++) out[i] *= db(level) / v;
  fitPeak(out);
  return { x: out, scenes, used, levelDbfs: +(20 * Math.log10(rms(out))).toFixed(1) };
}

// ---- takes ----
function padded(x) {
  const out = new Float32Array(x.length + 2 * RATE);
  out.set(x, RATE);
  return out;
}
function overGame(take, snr, chat, r) {
  const x = padded(take), bed = gameBed(x.length / RATE, r), g = activeRms(take) / db(snr);
  const out = Float32Array.from(x);
  addAt(out, bed.x, 0, g);
  if (chat) addAt(out, chat.x, Math.round(uni(r, 0, 0.5) * RATE), (activeRms(take) / (chat.active || 1)) * db(-uni(r, 12, 18)));
  return { x: fitPeak(out), layers: bed.layers };
}

function main() {
  const dir = process.argv[2];
  if (!dir) {
    console.error('usage: node corpus-mix.mjs <corpus folder>');
    process.exit(1);
  }
  const root = resolve(dir);
  const jobs = JSON.parse(readFileSync(join(root, 'tts-jobs.json'), 'utf8'));
  for (const j of jobs) if (!existsSync(join(root, j.file))) throw new Error(`missing ${j.file}: run corpus-tts.ps1 first`);
  const r = rng(808);
  const files = [];
  const chat = jobs.filter((j) => j.set === 'chat').map((j) => { const x = readWav(join(root, j.file)); return { id: j.file, x, active: activeRms(x) }; });
  const chatSeconds = chat.reduce((a, c) => a + c.x.length, 0) / RATE;

  let k = 0;
  for (const j of jobs.filter((x) => x.set !== 'chat')) {
    const take = readWav(join(root, j.file)), base = j.file.replace(/^tts\//, '').replace(/\.wav$/, '');
    const category = j.set, meta = { voice: j.voiceId, take: j.take, style: j.style, text: j.text, expect: category === 'near-miss' ? 0 : 1 };
    writeWav(join(root, 'corpus', `${base}-clean.wav`), padded(take));
    files.push({ path: `corpus/${base}-clean.wav`, category, condition: 'clean', ...meta });
    if (category === 'variant') continue;
    const snr = GAME_SNRS[k++ % GAME_SNRS.length], withChat = k % 2 === 0 ? chat[Math.floor(r() * chat.length)] : null;
    const g = overGame(take, snr, withChat, r);
    writeWav(join(root, 'corpus', `${base}-game${snr}.wav`), g.x);
    files.push({ path: `corpus/${base}-game${snr}.wav`, category, condition: 'game', snrDb: snr, layers: g.layers, chatUnder: !!withChat, ...meta });
  }

  const next = { i: 0 }, bgLog = [];
  const order = chat.map((c) => [r(), c]).sort((a, b) => a[0] - b[0]).map((p) => p[1]);
  for (let f = 1; f <= BG_FILES; f++) {
    const bg = backgroundFile(order, next, r), path = `corpus/background/bg${String(f).padStart(2, '0')}.wav`;
    writeWav(join(root, path), bg.x);
    files.push({ path, category: 'background', condition: 'game+chat', expect: 0, seconds: bg.x.length / RATE });
    bgLog.push({ path, seconds: bg.x.length / RATE, levelDbfs: bg.levelDbfs, chatLines: bg.used.length, scenes: bg.scenes });
  }
  const manifest = {
    version: 1,
    note: 'wake-to-open Task 8 corpus (certifried/wake/tests/corpus): Windows SAPI voices + synthetic game audio, all made offline.',
    files,
  };
  writeFileSync(join(root, 'manifest.json'), JSON.stringify(manifest, null, 1) + '\n');
  const scenes = bgLog.flatMap((b) => b.scenes);
  const modes = {};
  for (const s of scenes) modes[s.mode] = +((modes[s.mode] ?? 0) + s.seconds).toFixed(1);
  const layers = {};
  for (const s of scenes) for (const l of s.layers) layers[l] = (layers[l] ?? 0) + 1;
  const summary = {
    chatLinesMade: chat.length, chatSecondsMade: +chatSeconds.toFixed(1),
    chatPlacements: next.i, distinctChatLinesPlaced: Math.min(next.i, chat.length),
    backgroundFiles: BG_FILES, backgroundSeconds: BG_FILES * BG_MINUTES * 60, scenes: scenes.length, secondsByMode: modes, scenesByLayer: layers,
    byCategory: files.reduce((a, f) => { const key = `${f.category}/${f.condition}`; a[key] = (a[key] ?? 0) + 1; return a; }, {}),
  };
  writeFileSync(join(root, 'corpus-log.json'), JSON.stringify({ summary, background: bgLog }, null, 1) + '\n');
  console.log(JSON.stringify(summary, null, 1));
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) main();
