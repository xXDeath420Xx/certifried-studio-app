#!/usr/bin/env node
// CI check of the PACKAGED wake listener (wake-to-open Task 6b fix round 1): runs
//   <package>/bin/64bit/wake/certifried-wake.exe --file certifried/wake/tests/fixtures/open-the-studio.wav
// and passes only on exit 0 with exactly one "hit <s> computer_open_the_studio" line. It proves that the shipped DLL
// set (sherpa-onnx-c-api.dll and onnxruntime.dll, without onnxruntime_providers_shared.dll) loads and that the model
// file names the exe looks for in wake-model\ are the packaged ones. --file never opens the mic, starts nothing, takes
// no mutex and writes no log file.
//   node certifried/tests/wake-file/wake-file.mjs --package out/package
// Exit codes: 0 pass, 1 usage, 2 fail.
import { spawnSync } from 'node:child_process';
import { existsSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

export const FIXTURE = 'open-the-studio.wav';
export const KEYWORD = 'computer_open_the_studio';
// The listener in the package: its own folder (ruling R17, certifried/shared/wake-names.hpp kListenerInApp).
export const LISTENER_IN_PACKAGE = ['bin', '64bit', 'wake', 'certifried-wake.exe'];

// Problems with one --file run ([] = pass): { status, stdout, error } as spawnSync returns them.
export function judgeFileRun(run, keyword) {
  const problems = [];
  if (run.error) problems.push(`the listener did not run: ${run.error.message}`);
  if (run.status !== 0) {
    const s = run.status;
    problems.push(`exit code ${s === null || s === undefined ? '(none)' : `${s} (0x${(s >>> 0).toString(16).toUpperCase()})`}`);
  }
  const lines = String(run.stdout ?? '').split(/\r?\n/).filter((l) => l.trim() !== '');
  const hits = lines.filter((l) => /^hit \d+\.\d+ \S+$/.test(l));
  for (const l of lines) if (!hits.includes(l)) problems.push(`unexpected output: ${l}`);
  if (hits.length !== 1) problems.push(`${hits.length} hit(s), expected exactly 1 of ${keyword}`);
  for (const h of hits) {
    const k = h.split(' ')[2];
    if (k !== keyword) problems.push(`hit of ${k}, expected ${keyword}`);
  }
  return problems;
}

function main() {
  const args = process.argv.slice(2);
  if (args.length !== 2 || args[0] !== '--package') {
    console.error('usage: node certifried/tests/wake-file/wake-file.mjs --package <package folder>');
    process.exit(1);
  }
  const exe = resolve(args[1], ...LISTENER_IN_PACKAGE);
  const wav = join(dirname(fileURLToPath(import.meta.url)), '..', '..', 'wake', 'tests', 'fixtures', FIXTURE);
  for (const f of [exe, wav]) if (!existsSync(f)) { console.error(`wake-file: not found: ${f}`); process.exit(2); }
  const run = spawnSync(exe, ['--file', wav], { encoding: 'utf8', timeout: 120000, windowsHide: true, cwd: dirname(exe) });
  process.stdout.write(`${exe} --file ${wav}\n--- stdout\n${run.stdout ?? ''}--- stderr\n${run.stderr ?? ''}---\n`);
  const problems = judgeFileRun(run, KEYWORD);
  if (problems.length) {
    for (const p of problems) console.error(`FAIL: ${p}`);
    process.exit(2);
  }
  console.log(`PASS: one hit of ${KEYWORD}`);
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) main();
