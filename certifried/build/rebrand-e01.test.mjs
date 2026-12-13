// Rules E01 and E02 (Task 3.4, "Restart elevated") against the real upstream frontend/obs-main.cpp of this tree (33.0.3):
//   E01  includes certifried/shared/elevation.hpp at file scope, inside the Windows-only include block;
//   E02  main() takes --cf-wait-pid out of argv and waits for the copy that asked, before libobs, Qt, OBS's switch
//        parser, rule D03 and run_program (so before rule M01 and the single-instance check), and returns 0 for a
//        malformed --cf-wait-pid command line.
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
const FILE = 'frontend/obs-main.cpp';

// The upstream text, even when this checkout has the rules applied (a local build): every rule on the file reverted.
function upstream() {
  let text = readFileSync(join(REPO, FILE), 'utf8');
  for (const rule of loadRules(RULES).filter((r) => r.file === FILE && typeof r.replace === 'string').reverse()) {
    text = text.split(rule.replace).join(rule.find);
  }
  return text;
}

// All rules on obs-main.cpp (R08, D01-D03, M02, E01, E02, C06), applied together as the build does.
function applied() {
  const rs = loadRules(RULES).filter((r) => r.file === FILE);
  const root = mkdtempSync(join(tmpdir(), 'rebrand-e01-'));
  mkdirSync(join(root, dirname(FILE)), { recursive: true });
  writeFileSync(join(root, FILE), upstream());
  writeFileSync(join(root, 'rules.json'), JSON.stringify({ rules: rs }));
  const run = (mode) => spawnSync(process.execPath, [CLI, mode, '--root', root, '--rules', join(root, 'rules.json')], { encoding: 'utf8' });
  const before = run('--check');
  assert.equal(before.status, 0, before.stdout + before.stderr);
  for (const id of ['E01', 'E02']) assert.match(before.stdout, new RegExp(`^${id} frontend/obs-main\\.cpp pending$`, 'm'));
  const apply = run('--apply');
  assert.equal(apply.status, 0, apply.stdout + apply.stderr);
  const after = run('--check');
  for (const id of ['E01', 'E02']) assert.match(after.stdout, new RegExp(`^${id} frontend/obs-main\\.cpp applied$`, 'm'));
  return readFileSync(join(root, FILE), 'utf8');
}

const count = (text, needle) => text.split(needle).length - 1;

test('E01, E02: one-line finds, each exactly once upstream, each block once after --apply', () => {
  const all = loadRules(RULES);
  const text = upstream();
  for (const id of ['E01', 'E02']) {
    const rule = all.find((r) => r.id === id);
    assert.ok(rule, `rule ${id}`);
    assert.equal(rule.file, FILE);
    assert.equal(rule.count, 1);
    assert.ok(!rule.find.includes('\n'), `${id}: one-line find (CRLF on Windows checkouts)`);
    assert.ok(!rule.replace.includes('\r'), `${id}: no CR`);
    assert.equal(count(text, rule.find), 1, `${id}: upstream text once`);
  }
  const out = applied();
  for (const id of ['E01', 'E02']) assert.equal(count(out, all.find((r) => r.id === id).replace), 1);
});

test('E01: the shared header is included at file scope, in the Windows-only block, after <windows.h>', () => {
  const t = applied();
  const inc = t.indexOf('#include "../certifried/shared/elevation.hpp"');
  const win = t.indexOf('#include <windows.h>');
  const ifdef = t.lastIndexOf('#ifdef _WIN32', win);
  const els = t.indexOf('#else', win);
  assert.ok(ifdef >= 0 && ifdef < win && win < inc && inc < els, 'inside #ifdef _WIN32 ... #else, after windows.h');
  assert.ok(inc < t.indexOf('using namespace std;'), 'before any function');
  assert.equal(count(t, '#include "../certifried/shared/elevation.hpp"'), 1);
});

test('E02: main() hands off before libobs, D03, OBS\'s switches and run_program, and exits 0 when refused', () => {
  const t = applied();
  const main = t.indexOf('int main(int argc, char *argv[])');
  const call = t.indexOf('if (!cf_elevation::takeHandoffAndWait(argc, argv))');
  const d03 = t.indexOf('if (!cf_take_link_arguments(argc, argv))');
  const cmdline = t.indexOf('obs_set_cmdline_args(argc, argv);');
  const parse = t.indexOf('for (int i = 1; i < argc; i++) {', main);
  const runProgram = t.indexOf('int ret = run_program(logFile, argc, argv);');
  const claim = t.indexOf('if (!cf_claim_app_instance()) {');
  const single = t.indexOf('CheckIfAlreadyRunning(already_running);');
  assert.ok(main >= 0 && main < call, 'inside main');
  assert.ok(call < d03 && d03 < cmdline && cmdline < parse && parse < runProgram, 'before D03, libobs\'s argv copy and the switch parser');
  // M01's claim (M02) and the single-instance check live in run_program, defined above main and called after E02.
  const runProgramDef = t.indexOf('static int run_program(fstream &logFile, int argc, char *argv[])');
  assert.ok(runProgramDef >= 0 && runProgramDef < claim && claim < single && single < main, 'claim and check inside run_program');
  assert.match(t, /#ifdef _WIN32\n\t\/\* CertiFried \(build rule E02[\s\S]*?\*\/\n\tif \(!cf_elevation::takeHandoffAndWait\(argc, argv\)\)\n\t\treturn 0;\n#endif\n\tbase_get_log_handler\(&def_log_handler, nullptr\);/);
  assert.equal(count(t, 'takeHandoffAndWait'), 1);
});

test('the shared header: only "--cf-wait-pid=<digits>" alone is honoured; the wait is bounded and same-exe only', () => {
  // CRLF in a Windows checkout (core.autocrlf), LF elsewhere.
  const h = readFileSync(join(REPO, 'certifried/shared/elevation.hpp'), 'utf8').replace(/\r\n/g, '\n');
  assert.match(h, /constexpr DWORD kHandoffWaitMs = 30000;/);
  assert.match(h, /if \(wargv\.size\(\) != 2 \|\| argc != 2 \|\| !argv\[1\]\) \{\n\t\treturn HandoffArgs::Refuse;/);
  assert.match(h, /if \(samePath\(processExePath\(process\), self\)\) \{\n\t\tresult = WaitForSingleObject\(process, timeoutMs\)/);
  assert.ok(!/CreateProcess|ShellExecute|schtasks|TaskScheduler/i.test(h.replace(/^\/\/.*$/gm, '')), 'the header itself starts nothing');
});
