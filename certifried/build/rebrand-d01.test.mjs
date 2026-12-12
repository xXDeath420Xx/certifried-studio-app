// Rule D01 (Task 2.8) against the real frontend/obs-main.cpp of this tree: a second copy started by a
// certifried-studio:// link hands the link to the running app through \\.\pipe\certifried-studio-app-link and exits
// without the "already running" box; a --cf-link command line with anything else on it starts nothing.
import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { loadRules } from './rebrand-lib.mjs';

const CLI = fileURLToPath(new URL('./rebrand.mjs', import.meta.url));
const REPO = fileURLToPath(new URL('../../', import.meta.url));
const RULES = fileURLToPath(new URL('./rebrand-rules.json', import.meta.url));

function d01() {
  const rule = loadRules(RULES).find((r) => r.id === 'D01');
  assert.ok(rule, 'rebrand-rules.json has a rule D01');
  return rule;
}

// The upstream file as tag 33.0.3 has it, even when this checkout has the rules applied (a local build).
function upstreamObsMain(rule) {
  const text = readFileSync(join(REPO, 'frontend', 'obs-main.cpp'), 'utf8');
  return text.split(rule.replace).join(rule.find);
}

function fixture(rule) {
  const root = mkdtempSync(join(tmpdir(), 'rebrand-d01-'));
  mkdirSync(join(root, 'frontend'), { recursive: true });
  writeFileSync(join(root, 'frontend', 'obs-main.cpp'), upstreamObsMain(rule));
  writeFileSync(join(root, 'rules.json'), JSON.stringify({ rules: [rule] }));
  return root;
}

const run = (root, mode) => spawnSync(process.execPath, [CLI, mode, '--root', root, '--rules', join(root, 'rules.json')], { encoding: 'utf8' });

test('D01 patches frontend/obs-main.cpp exactly once: pending, then applied after --apply', () => {
  const rule = d01();
  assert.equal(rule.file, 'frontend/obs-main.cpp');
  assert.equal(rule.count, 1);
  const root = fixture(rule);

  const before = run(root, '--check');
  assert.equal(before.status, 0, before.stdout + before.stderr);
  assert.match(before.stdout, /^D01 frontend\/obs-main\.cpp pending$/m);

  const applied = run(root, '--apply');
  assert.equal(applied.status, 0, applied.stdout + applied.stderr);
  const after = run(root, '--check');
  assert.equal(after.status, 0, after.stdout + after.stderr);
  assert.match(after.stdout, /^D01 frontend\/obs-main\.cpp applied$/m);

  const text = readFileSync(join(root, 'frontend', 'obs-main.cpp'), 'utf8');
  const count = (needle) => text.split(needle).length - 1;
  assert.equal(count(rule.replace), 1, 'the D01 block is in the file exactly once');
  assert.equal(count('L"\\\\\\\\.\\\\pipe\\\\certifried-studio-app-link"'), 1, 'one pipe name in the code');
});

test('D01 sits right after the single-instance check and before the "already running" box', () => {
  const rule = d01();
  const root = fixture(rule);
  assert.equal(run(root, '--apply').status, 0);
  const text = readFileSync(join(root, 'frontend', 'obs-main.cpp'), 'utf8');
  const check = text.indexOf('CheckIfAlreadyRunning(already_running);');
  const block = text.indexOf('--cf-link');
  const box = text.indexOf('QTStr("AlreadyRunning.Text")');
  assert.ok(check > 0 && block > check && box > block, 'check < D01 block < box');
  // Windows only, and every name it adds is its own (no clash with the rest of run_program).
  assert.match(rule.replace, /#ifdef _WIN32[\s\S]*#endif/);
});

test('D01 block: the pipe name, the exact command line shape, the link checks and the silent exits', () => {
  const r = d01().replace;
  assert.ok(r.startsWith('CheckIfAlreadyRunning(already_running);\n'), 'inserted after the find, which stays');
  assert.ok(r.includes('L"\\\\\\\\.\\\\pipe\\\\certifried-studio-app-link"'), 'pipe \\\\.\\pipe\\certifried-studio-app-link');
  assert.match(r, /CommandLineToArgvW\(GetCommandLineW\(\)/);
  assert.match(r, /cfArgc == 3/);
  assert.match(r, /L"--cf-link"/);
  assert.match(r, /_wcsnicmp\(cfUrl\.c_str\(\), L"certifried-studio:\/\/", 20\) == 0/);
  assert.match(r, /2048/);
  assert.match(r, /SECURITY_SQOS_PRESENT \| SECURITY_IDENTIFICATION/);
  assert.match(r, /GetNamedPipeServerProcessId/);
  assert.match(r, /QueryFullProcessImageNameW/);
  // A bad --cf-link command line and a delivered link both leave run_program with 0 (no box, nothing started).
  assert.ok((r.match(/return 0;/g) ?? []).length >= 2);
  // No CR in the inserted text: obs-main.cpp is checked out with CRLF on Windows and LF elsewhere.
  assert.ok(!r.includes('\r'));
});
