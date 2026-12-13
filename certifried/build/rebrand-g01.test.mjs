// Rule G01 (Task 3.3) against the real frontend/widgets/OBSBasic.cpp of this tree (tag 33.0.3): the performance
// guard's not-live fixes change the profile's encoder or video settings, and the frontend proc
// certifried_reset_outputs rebuilds the outputs from the profile, as the Settings dialog does after OK. It must only
// ever do that on the Qt UI thread and while no output is active.
import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, dirname } from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { loadRules } from './rebrand-lib.mjs';

const CLI = fileURLToPath(new URL('./rebrand.mjs', import.meta.url));
const REPO = fileURLToPath(new URL('../../', import.meta.url));
const RULES = fileURLToPath(new URL('./rebrand-rules.json', import.meta.url));
const FILE = 'frontend/widgets/OBSBasic.cpp';

function rule() {
  const r = loadRules(RULES).find((x) => x.id === 'G01');
  assert.ok(r, 'rebrand-rules.json has a rule G01');
  return r;
}

// The upstream text as tag 33.0.3 has it, even when this checkout has the rules applied (a local build): every rule on
// this file is reverted.
function upstream() {
  let text = readFileSync(join(REPO, FILE), 'utf8');
  for (const r of loadRules(RULES).filter((x) => x.file === FILE && typeof x.replace === 'string')) {
    text = text.split(r.replace).join(r.find);
  }
  return text;
}

const run = (root, mode) => spawnSync(process.execPath, [CLI, mode, '--root', root, '--rules', join(root, 'rules.json')], { encoding: 'utf8' });
const count = (text, needle) => text.split(needle).length - 1;

function fixture(r) {
  const root = mkdtempSync(join(tmpdir(), 'rebrand-g01-'));
  mkdirSync(join(root, dirname(FILE)), { recursive: true });
  writeFileSync(join(root, FILE), upstream());
  writeFileSync(join(root, 'rules.json'), JSON.stringify({ rules: [r] }));
  return root;
}

test('G01 patches OBSBasic.cpp exactly once: one-line find, no CR, pending then applied', () => {
  const r = rule();
  assert.equal(r.file, FILE);
  assert.equal(r.count, 1);
  assert.ok(!r.find.includes('\n'), 'a one-line find (the file is CRLF on Windows, LF elsewhere)');
  assert.ok(!r.replace.includes('\r'), 'no CR');
  assert.ok(r.replace.endsWith(r.find), 'keeps the line it finds, after the inserted block');
  assert.equal(count(upstream(), r.find), 1, 'the upstream line is there exactly once');
  const root = fixture(r);
  const before = run(root, '--check');
  assert.equal(before.status, 0, before.stdout + before.stderr);
  assert.match(before.stdout, /^G01 frontend\/widgets\/OBSBasic\.cpp pending$/m);
  assert.equal(run(root, '--apply').status, 0);
  const after = run(root, '--check');
  assert.equal(after.status, 0, after.stdout + after.stderr);
  assert.match(after.stdout, /^G01 frontend\/widgets\/OBSBasic\.cpp applied$/m);
  assert.equal(count(readFileSync(join(root, FILE), 'utf8'), r.replace), 1);
});

test('G01 registers certifried_reset_outputs in OBSInit, after the outputs exist, and guards ResetOutputs', () => {
  const r = rule();
  const root = fixture(r);
  assert.equal(run(root, '--apply').status, 0);
  // CRLF on a Windows checkout; the inserted block itself is LF (as D01-D03).
  const text = readFileSync(join(root, FILE), 'utf8').replace(/\r\n/g, '\n');
  const at = (s) => { const i = text.indexOf(s); assert.ok(i >= 0, s); return i; };
  const init = at('void OBSBasic::OBSInit()');
  const first = at('\tResetOutputs();\n\tCreateHotkeys();');
  const proc = at('"void certifried_reset_outputs(out bool done)"');
  assert.ok(init < first && first < proc, 'registered in OBSInit after the first ResetOutputs');
  assert.ok(proc < at('\tInitPrimitives();'));
  // Only on the UI thread, never while an output is active, never after the main window is gone.
  assert.match(r.replace, /OBSBasic \*cfMain = qApp \? OBSBasic::Get\(\) : nullptr;/);
  assert.match(r.replace, /cfMain && QThread::currentThread\(\) == cfMain->thread\(\) && !cfMain->Active\(\)/);
  assert.match(r.replace, /if \(cfOk\)\n\t\t\t\tcfMain->ResetOutputs\(\);/);
  assert.match(r.replace, /calldata_set_bool\(cd, "done", cfOk\);/);
  // The guard's caller uses this exact name.
  const fixes = readFileSync(join(REPO, 'certifried/plugins/performance-guard/src/fixes.cpp'), 'utf8');
  assert.ok(fixes.includes('proc_handler_call(ph, "certifried_reset_outputs", &cd)'));
  assert.ok(fixes.includes('calldata_bool(&cd, "done")'));
});
