// Rules D01-D03 (Task 2.8) against the real frontend/obs-main.cpp of this tree. certifried-studio:// links:
//   D02  file-scope helpers: the link check, the argument clean-up, the per-user pipe name, the hand-off;
//   D03  main(): --cf-link leaves argv before libobs keeps a copy and before OBS reads its switches;
//   D01  run_program(): with the single-instance mutex held, the link goes to the running app and this copy exits 0
//        without the "already running" box.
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
const IDS = ['D01', 'D02', 'D03'];

function linkRules() {
  const all = loadRules(RULES);
  return IDS.map((id) => {
    const rule = all.find((r) => r.id === id);
    assert.ok(rule, `rebrand-rules.json has a rule ${id}`);
    return rule;
  });
}

// The upstream file as tag 33.0.3 has it, even when this checkout has the rules applied (a local build).
function upstreamObsMain(rules) {
  let text = readFileSync(join(REPO, 'frontend', 'obs-main.cpp'), 'utf8');
  for (const rule of rules) text = text.split(rule.replace).join(rule.find);
  return text;
}

function fixture(rules) {
  const root = mkdtempSync(join(tmpdir(), 'rebrand-d01-'));
  mkdirSync(join(root, 'frontend'), { recursive: true });
  writeFileSync(join(root, 'frontend', 'obs-main.cpp'), upstreamObsMain(rules));
  writeFileSync(join(root, 'rules.json'), JSON.stringify({ rules }));
  return root;
}

const run = (root, mode) => spawnSync(process.execPath, [CLI, mode, '--root', root, '--rules', join(root, 'rules.json')], { encoding: 'utf8' });

function applied() {
  const rules = linkRules();
  const root = fixture(rules);
  assert.equal(run(root, '--apply').status, 0);
  return { rules, text: readFileSync(join(root, 'frontend', 'obs-main.cpp'), 'utf8') };
}

test('D01-D03 each patch frontend/obs-main.cpp exactly once: pending, then applied after --apply', () => {
  const rules = linkRules();
  for (const rule of rules) {
    assert.equal(rule.file, 'frontend/obs-main.cpp');
    assert.equal(rule.count, 1);
    assert.ok(rule.replace.includes(rule.find), `${rule.id} keeps the line it finds`);
    assert.ok(!rule.replace.includes('\r'), `${rule.id}: no CR (the file is CRLF on Windows, LF elsewhere)`);
  }
  const root = fixture(rules);
  const before = run(root, '--check');
  assert.equal(before.status, 0, before.stdout + before.stderr);
  for (const id of IDS) assert.match(before.stdout, new RegExp(`^${id} frontend/obs-main\\.cpp pending$`, 'm'));

  const apply = run(root, '--apply');
  assert.equal(apply.status, 0, apply.stdout + apply.stderr);
  const after = run(root, '--check');
  assert.equal(after.status, 0, after.stdout + after.stderr);
  for (const id of IDS) assert.match(after.stdout, new RegExp(`^${id} frontend/obs-main\\.cpp applied$`, 'm'));

  const text = readFileSync(join(root, 'frontend', 'obs-main.cpp'), 'utf8');
  const count = (needle) => text.split(needle).length - 1;
  for (const rule of rules) assert.equal(count(rule.replace), 1, `${rule.id}'s block is in the file exactly once`);
  assert.equal(count('L"\\\\\\\\.\\\\pipe\\\\certifried-studio-app-link-"'), 1, 'one pipe name in the code');
});

test('D02 is at file scope before run_program; D03 runs in main before obs_set_cmdline_args and the switch loop; D01 right after the single-instance check, before the box', () => {
  const { text } = applied();
  const at = (s) => { const i = text.indexOf(s); assert.ok(i >= 0, s); return i; };
  assert.ok(at('static bool cf_take_link_arguments(') < at('static int run_program('));
  assert.ok(at('static bool cf_forward_link(') < at('static int run_program('));
  const check = at('CheckIfAlreadyRunning(already_running);');
  assert.ok(check < at('cf_forward_link(cf_link_url)') && at('cf_forward_link(cf_link_url)') < at('QTStr("AlreadyRunning.Text")'));
  const main = at('int main(int argc, char *argv[])');
  const take = at('if (!cf_take_link_arguments(argc, argv))');
  assert.ok(main < take && take < at('obs_set_cmdline_args(argc, argv);') && take < at('arg_is(argv[i], "--multi", "-m")'));
});

test('D02: printable ASCII links only, the exact sole pair or exit, argc 1, a pipe owned by this user in this session', () => {
  const d02 = linkRules()[1].replace;
  assert.match(d02, /c < 0x21 \|\| c > 0x7e \|\| c == L'"'/);
  assert.match(d02, /_wcsnicmp\(url\.c_str\(\), L"certifried-studio:\/\/", 20\) != 0/);
  assert.match(d02, /url\.size\(\) > 2048/);
  // The wide command line and the narrow argv must both be exactly <exe> --cf-link <url>, and say the same; any
  // other command line with --cf-link exits (no allow-list: restarts never carry --cf-link, only crafted links do).
  assert.match(d02, /const bool sole = wargv && wargc == 3 && wcscmp\(wargv\[1\], L"--cf-link"\) == 0;/);
  assert.match(d02, /if \(!sole \|\| !cf_link_ok\(url\) \|\| argc != 3 \|\| strcmp\(argv\[1\], "--cf-link"\) != 0\)\n\t\treturn false;/);
  assert.match(d02, /if \(ascii != argv\[2\]\)\n\t\treturn false;/);
  assert.match(d02, /argc = 1;/);
  assert.ok(!/harmless|argv\[kept\+\+\]/.test(d02), 'no allow-list of switches');
  assert.match(d02, /certifried-studio-app-link-" \+ sid \+ L"-" \+ std::to_wstring\(session\)/);
  assert.match(d02, /GENERIC_WRITE \| READ_CONTROL/);
  assert.match(d02, /SECURITY_SQOS_PRESENT \| SECURITY_IDENTIFICATION/);
  assert.match(d02, /GetSecurityInfo\(pipe, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION/);
  assert.match(d02, /cf_pipe_owned_by\(pipe, sid\) && GetNamedPipeServerSessionId\(pipe, &serverSession\) &&\n\t\t    serverSession == session/);
  assert.match(d02, /QueryFullProcessImageNameW/);
  assert.match(d02, /GetLongPathNameW/);
});
