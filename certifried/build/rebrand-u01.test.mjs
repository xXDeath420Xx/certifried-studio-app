// Rule U01 (2026-12-14) against the real upstream frontend/obs-main.cpp of this tree (33.0.3): main() quits at once while
// the installer's "update installing" mutex exists (certifried/installer/update-guard.iss), before anything else runs:
// before the MSVC runtime check, rule E02, libobs, Qt, OBS's switches and run_program (so before M01's claim and the
// single-instance check). The mutex name is the same in the rule, in update-guard.iss and in update-guard-test.ps1.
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
const MUTEX = 'Local\\CertiFriedStudioApp-UpdateInstalling';

// The upstream text, even when this checkout has the rules applied (a local build): every rule on the file reverted.
function upstream() {
  let text = readFileSync(join(REPO, FILE), 'utf8');
  for (const rule of loadRules(RULES).filter((r) => r.file === FILE && typeof r.replace === 'string').reverse()) {
    text = text.split(rule.replace).join(rule.find);
  }
  return text;
}

// All rules on obs-main.cpp, applied together as the build does.
function applied() {
  const rs = loadRules(RULES).filter((r) => r.file === FILE);
  const root = mkdtempSync(join(tmpdir(), 'rebrand-u01-'));
  mkdirSync(join(root, dirname(FILE)), { recursive: true });
  writeFileSync(join(root, FILE), upstream());
  writeFileSync(join(root, 'rules.json'), JSON.stringify({ rules: rs }));
  const run = (mode) => spawnSync(process.execPath, [CLI, mode, '--root', root, '--rules', join(root, 'rules.json')], { encoding: 'utf8' });
  const before = run('--check');
  assert.equal(before.status, 0, before.stdout + before.stderr);
  assert.match(before.stdout, /^U01 frontend\/obs-main\.cpp pending$/m);
  const apply = run('--apply');
  assert.equal(apply.status, 0, apply.stdout + apply.stderr);
  assert.match(run('--check').stdout, /^U01 frontend\/obs-main\.cpp applied$/m);
  return readFileSync(join(root, FILE), 'utf8');
}

const count = (text, needle) => text.split(needle).length - 1;

test('U01: a one-line find, once upstream; the block once after --apply', () => {
  const rule = loadRules(RULES).find((r) => r.id === 'U01');
  assert.ok(rule, 'rule U01');
  assert.equal(rule.file, FILE);
  assert.equal(rule.count, 1);
  assert.ok(!rule.find.includes('\n'), 'one-line find (CRLF on Windows checkouts)');
  assert.ok(!rule.replace.includes('\r'), 'no CR');
  assert.equal(count(upstream(), rule.find), 1);
  assert.equal(count(applied(), rule.replace), 1);
});

test('U01: main() checks the mutex first, inside the Windows-only block, and returns 0 while it exists', () => {
  const t = applied();
  const main = t.indexOf('int main(int argc, char *argv[])');
  const check = t.indexOf('OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\\\CertiFriedStudioApp-UpdateInstalling")');
  const ifdef = t.lastIndexOf('#ifdef _WIN32', check);
  const vc = t.indexOf('if (vc_runtime_outdated()) {');
  const dll = t.indexOf('install_dll_blocklist_hook();', main);
  const e02 = t.indexOf('if (!cf_elevation::takeHandoffAndWait(argc, argv))');
  const log = t.indexOf('\tbase_get_log_handler(&def_log_handler, nullptr);');
  const runProgram = t.indexOf('int ret = run_program(logFile, argc, argv);');
  assert.ok(main >= 0 && main < ifdef && ifdef < check, 'inside main, under #ifdef _WIN32');
  assert.ok(check < vc && vc < dll && dll < e02 && e02 < log && log < runProgram, 'before the runtime check, E02, libobs and run_program');
  assert.match(t, /if \(cf_update_mutex\) \{\n\t\t\tCloseHandle\(cf_update_mutex\);\n\t\t\treturn 0;\n\t\t\}\n\t\tif \(GetLastError\(\) == ERROR_ACCESS_DENIED\)\n\t\t\treturn 0;/);
  assert.equal(count(t, 'CertiFriedStudioApp-UpdateInstalling'), 1);
});

test('the mutex name is the same in rule U01, update-guard.iss and update-guard-test.ps1', () => {
  const rule = loadRules(RULES).find((r) => r.id === 'U01');
  assert.ok(rule.replace.includes(`L"${MUTEX.replace('\\', '\\\\')}"`), 'U01 (a C string: the backslash is escaped)');
  const guard = readFileSync(join(REPO, 'certifried/installer/update-guard.iss'), 'utf8');
  assert.match(guard, new RegExp(`UpdateGuardMutexName = '${MUTEX.replace('\\', '\\\\')}';`), 'update-guard.iss (Pascal: no escapes)');
  const ps = readFileSync(join(REPO, 'certifried/tests/update-guard-test.ps1'), 'utf8');
  assert.ok(ps.includes(`$MutexName = '${MUTEX}'`), 'update-guard-test.ps1');
});

test('the installer no longer deletes studio-engine or veyra-headless in [InstallDelete] (Inno never undoes it)', () => {
  const iss = readFileSync(join(REPO, 'certifried/installer/certifried-studio.iss'), 'utf8').replace(/\r\n/g, '\n');
  assert.ok(!/^\[InstallDelete\]/m.test(iss), 'no [InstallDelete] section');
  assert.match(iss, /^#include "update-guard\.iss"$/m);
  // Between the two, only the wake listener's quit (wake-to-open Task 6b), which must also come before the wait.
  assert.match(iss, /UpdateGuardHoldMutex;\n(?:\s+\{[^}]*\}\n)?\s+UpdateGuardQuitWakeListener\(AppDir\);\n\s+Result := WaitForAppToExit\(AppDir\);/, 'the mutex is held before the wait for the app');
  assert.match(iss, /procedure RelaunchApp;[\s\S]*?begin\n\s+UpdateGuardReleaseMutex;/, 'released before the app is started again');
});
