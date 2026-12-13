// Rules G01 and G02 (Task 3.3) against the real frontend/widgets/OBSBasic.cpp of this tree (tag 33.0.3): the
// performance guard's not-live fixes change the profile's encoder or video settings, and the frontend proc
// certifried_reset_outputs rebuilds the outputs from the profile, as the Settings dialog does after OK. It decides
// itself, on the Qt UI thread right before the rebuild, with the guard's own "outputs busy" rule
// (certifried/shared/output-busy.hpp, included by G02): never while an output runs, is active or reconnecting, or is
// still starting (fix round 1, I1: a stream that is connecting is active nowhere yet).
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
const IDS = ['G01', 'G02'];

function rules() {
  const all = loadRules(RULES);
  return IDS.map((id) => {
    const r = all.find((x) => x.id === id);
    assert.ok(r, `rebrand-rules.json has a rule ${id}`);
    return r;
  });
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

function fixture(rs) {
  const root = mkdtempSync(join(tmpdir(), 'rebrand-g01-'));
  mkdirSync(join(root, dirname(FILE)), { recursive: true });
  writeFileSync(join(root, FILE), upstream());
  writeFileSync(join(root, 'rules.json'), JSON.stringify({ rules: rs }));
  return root;
}

function applied() {
  const rs = rules();
  const root = fixture(rs);
  const r = run(root, '--apply');
  assert.equal(r.status, 0, r.stdout + r.stderr);
  // CRLF on a Windows checkout; the inserted blocks themselves are LF (as D01-D03).
  return { rs, text: readFileSync(join(root, FILE), 'utf8').replace(/\r\n/g, '\n') };
}

test('G01, G02 patch OBSBasic.cpp exactly once each: one-line find, no CR, pending then applied', () => {
  const rs = rules();
  for (const r of rs) {
    assert.equal(r.file, FILE);
    assert.equal(r.count, 1);
    assert.ok(!r.find.includes('\n'), `${r.id}: a one-line find (the file is CRLF on Windows, LF elsewhere)`);
    assert.ok(!r.replace.includes('\r'), `${r.id}: no CR`);
    assert.equal(count(upstream(), r.find), 1, `${r.id}: the upstream line is there exactly once`);
  }
  assert.ok(rs[0].replace.endsWith(rs[0].find), 'G01 keeps InitPrimitives(); after its block');
  assert.ok(rs[1].replace.startsWith(rs[1].find), 'G02 keeps the include it finds, then adds its own');
  const root = fixture(rs);
  const before = run(root, '--check');
  assert.equal(before.status, 0, before.stdout + before.stderr);
  for (const id of IDS) assert.match(before.stdout, new RegExp(`^${id} frontend/widgets/OBSBasic\\.cpp pending$`, 'm'));
  assert.equal(run(root, '--apply').status, 0);
  const after = run(root, '--check');
  assert.equal(after.status, 0, after.stdout + after.stderr);
  for (const id of IDS) assert.match(after.stdout, new RegExp(`^${id} frontend/widgets/OBSBasic\\.cpp applied$`, 'm'));
  const text = readFileSync(join(root, FILE), 'utf8');
  for (const r of rs) assert.equal(count(text, r.replace), 1, `${r.id}'s block is in the file exactly once`);
});

test('G02 includes the shared rule at file scope by a path that exists from frontend/widgets/', () => {
  const { text } = applied();
  const inc = '#include "../../certifried/shared/output-busy.hpp"';
  const at = text.indexOf(inc);
  assert.ok(at > 0 && at < text.indexOf('void OBSBasic::OBSInit()'), 'included before any function');
  assert.ok(text.lastIndexOf('#define CF_OUTPUT_BUSY_FRONTEND', at) > text.lastIndexOf('#include <qt-wrappers.hpp>', at), 'the frontend mapping is switched on right before the include');
  const header = readFileSync(join(REPO, 'certifried/shared/output-busy.hpp'), 'utf8');
  assert.match(header, /#ifdef CF_OUTPUT_BUSY_FRONTEND/);
  for (const e of ['STREAMING_STARTING', 'STREAMING_STARTED', 'STREAMING_STOPPED', 'RECORDING_STARTING', 'RECORDING_STOPPED',
    'REPLAY_BUFFER_STARTING', 'REPLAY_BUFFER_STOPPED', 'VIRTUALCAM_STARTED', 'VIRTUALCAM_STOPPED']) {
    assert.ok(header.includes(`OBS_FRONTEND_EVENT_${e}`), `the shared rule hears ${e}`);
  }
});

test('G01 registers certifried_reset_outputs in OBSInit and re-checks the shared busy rule right before ResetOutputs', () => {
  const { rs, text } = applied();
  const r = rs[0].replace;
  const at = (s) => { const i = text.indexOf(s); assert.ok(i >= 0, s); return i; };
  const init = at('void OBSBasic::OBSInit()');
  const first = at('\tResetOutputs();\n\tCreateHotkeys();');
  const proc = at('"void certifried_reset_outputs(out bool done)"');
  assert.ok(init < first && first < proc, 'registered in OBSInit after the first ResetOutputs');
  assert.ok(proc < at('\tInitPrimitives();'));
  // The starting window is tracked from the frontend's own events.
  assert.match(r, /static cf::OutputBusy cfOutputBusy;/);
  assert.match(r, /obs_frontend_add_event_callback\(\n\t\t\[\]\(enum obs_frontend_event event, void \*\) \{\n\t\t\tcf::noteFrontendEvent\(cfOutputBusy, event, cf::OutputBusy::monotonicSeconds\(\)\);/);
  // Only on the UI thread and while the main window exists.
  assert.match(r, /OBSBasic \*cfMain = qApp \? OBSBasic::Get\(\) : nullptr;/);
  assert.match(r, /bool cfOk = cfMain && QThread::currentThread\(\) == cfMain->thread\(\);/);
  // Every libobs output, active or reconnecting (obs_output_active covers both).
  assert.match(r, /obs_enum_outputs\(/);
  assert.match(r, /if \(obs_output_active\(output\)\)/);
  // The shared rule, evaluated inside the proc right before the rebuild; ResetOutputs only when it says not busy.
  const decide = r.indexOf('cfOk = !cfOutputBusy.busy(cfMain->Active(), cfAnyOutput, cf::OutputBusy::monotonicSeconds());');
  const reset = r.indexOf('if (cfOk)\n\t\t\t\tcfMain->ResetOutputs();');
  assert.ok(decide > 0 && reset > decide, 'the busy check comes right before the rebuild');
  assert.equal(count(r, 'ResetOutputs()'), 1, 'one guarded ResetOutputs call');
  assert.match(r, /calldata_set_bool\(cd, "done", cfOk\);/);
  // The guard's caller uses this exact name.
  const fixes = readFileSync(join(REPO, 'certifried/plugins/performance-guard/src/fixes.cpp'), 'utf8');
  assert.ok(fixes.includes('proc_handler_call(ph, "certifried_reset_outputs", &cd)'));
  assert.ok(fixes.includes('calldata_bool(&cd, "done")'));
});
