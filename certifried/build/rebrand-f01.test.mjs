// Rules F01, F02 and L05 (Task 4.1) against the real upstream files of this tree (tag 33.0.3).
//   F01 (frontend/widgets/OBSBasic.cpp): in OBSBasic::OBSInit's first-run branch, the bridge's proc cf_first_run opens the
//       CertiFried first-run wizard instead of OBS's auto-configuration wizard; without the bridge (no proc, or
//       shown=false) OBS's wizard opens as before.
//   F02 (same file, fix round 2): on every start, right before that first-run code, it registers certifried_restart_app,
//       OBS's own restart, which the wizard asks for once it has the person's choices; also when the wizard opens after
//       Setup's copy (not OBS's first run), where F01's branch never runs.
//   L05 (frontend/data/locale/en-US.ini): the safe-mode prompt after a crash explains Safe Mode in plain words (spec 10.3).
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
const CPP = 'frontend/widgets/OBSBasic.cpp';
const INI = 'frontend/data/locale/en-US.ini';

function rule(id) {
  const r = loadRules(RULES).find((x) => x.id === id);
  assert.ok(r, `rebrand-rules.json has a rule ${id}`);
  return r;
}

// The upstream text as tag 33.0.3 has it, even when this checkout has the rules applied (a local build).
function upstream(file) {
  let text = readFileSync(join(REPO, file), 'utf8');
  for (const r of loadRules(RULES).filter((x) => x.file === file && typeof x.replace === 'string')) {
    text = text.split(r.replace).join(r.find);
  }
  return text;
}

const run = (root, mode) => spawnSync(process.execPath, [CLI, mode, '--root', root, '--rules', join(root, 'rules.json')], { encoding: 'utf8' });
const count = (text, needle) => text.split(needle).length - 1;

function fixture(rs) {
  const root = mkdtempSync(join(tmpdir(), 'rebrand-f01-'));
  for (const r of rs) {
    mkdirSync(join(root, dirname(r.file)), { recursive: true });
    writeFileSync(join(root, r.file), upstream(r.file));
  }
  writeFileSync(join(root, 'rules.json'), JSON.stringify({ rules: rs }));
  return root;
}

function appliedText(r) {
  const root = fixture([r]);
  const res = run(root, '--apply');
  assert.equal(res.status, 0, res.stdout + res.stderr);
  return readFileSync(join(root, r.file), 'utf8').replace(/\r\n/g, '\n');
}

test('F01, F02 and L05: one-line find, exactly once upstream, pending then applied (counts pinned)', () => {
  const rs = [rule('F01'), rule('F02'), rule('L05')];
  assert.equal(rs[0].file, CPP);
  assert.equal(rs[1].file, CPP);
  assert.equal(rs[2].file, INI);
  for (const r of rs) {
    assert.equal(r.count, 1, `${r.id}: count pinned to 1`);
    assert.ok(!r.find.includes('\n'), `${r.id}: a one-line find (the file is CRLF on Windows, LF elsewhere)`);
    assert.ok(!r.replace.includes('\r'), `${r.id}: no CR`);
    assert.equal(count(upstream(r.file), r.find), 1, `${r.id}: the upstream line is there exactly once`);
  }
  const root = fixture(rs);
  const before = run(root, '--check');
  assert.equal(before.status, 0, before.stdout + before.stderr);
  assert.match(before.stdout, /^F01 frontend\/widgets\/OBSBasic\.cpp pending$/m);
  assert.match(before.stdout, /^F02 frontend\/widgets\/OBSBasic\.cpp pending$/m);
  assert.match(before.stdout, /^L05 frontend\/data\/locale\/en-US\.ini pending$/m);
  assert.equal(run(root, '--apply').status, 0);
  const after = run(root, '--check');
  assert.equal(after.status, 0, after.stdout + after.stderr);
  assert.match(after.stdout, /^F01 frontend\/widgets\/OBSBasic\.cpp applied$/m);
  assert.match(after.stdout, /^F02 frontend\/widgets\/OBSBasic\.cpp applied$/m);
  assert.match(after.stdout, /^L05 frontend\/data\/locale\/en-US\.ini applied$/m);
  for (const r of rs) assert.equal(count(readFileSync(join(root, r.file), 'utf8'), r.replace), 1, `${r.id}'s text is in the file exactly once`);
  // The rule list itself: 108 rules (76, then S01-S07 in Task 5.4b, then U01, M03 and B01-B11 on 2026-12-14, then T01-T08 and
  // L06 on 2026-12-16, then K01-K03 on 2026-12-16), F01, F02 and L05 once
  // each (L03 stays the About text; ruling for Task 4.1).
  const ids = loadRules(RULES).map((x) => x.id);
  assert.equal(ids.length, 108);
  assert.equal(ids.filter((x) => x === 'F01').length, 1);
  assert.equal(ids.filter((x) => x === 'F02').length, 1);
  assert.equal(ids.filter((x) => x === 'L05').length, 1);
  assert.match(rule('L03').find, /^About\.Info=/);
});

test('F01 sits in OBSInit\'s first-run branch and falls back to OBS\'s own wizard', () => {
  const r = rule('F01');
  const text = appliedText(r);
  const at = (s, from = 0) => { const i = text.indexOf(s, from); assert.ok(i >= 0, s); return i; };
  const init = at('void OBSBasic::OBSInit()');
  const firstRun = at('bool first_run = config_get_bool(App()->GetUserConfig(), "General", "FirstRun");', init);
  const branch = at('if (!first_run && !has_last_version && !Active()) {', firstRun);
  const block = at('/* CertiFried (rule F01', branch);
  assert.ok(init < firstRun && firstRun < branch && branch < block);
  assert.ok(block < at('void OBSBasic::OnFirstLoad()'), 'inside OBSInit');
  // OBS's wizard only when the bridge did not show its own.
  assert.ok(r.replace.endsWith('\t\tif (!cfWizard)\n\t' + r.find), 'OBS\'s call is kept, behind !cfWizard');
  assert.match(r.replace, /proc_handler_call\(obs_get_proc_handler\(\), "cf_first_run", &cfFirstRun\) &&\n\t+\s*calldata_bool\(&cfFirstRun, "shown"\)/);
  assert.match(r.replace, /calldata_free\(&cfFirstRun\);/);
  // F01 no longer registers the restart (F02 does, on every start).
  assert.doesNotMatch(r.replace, /proc_handler_add/);
  assert.ok(text.includes('extern bool restart;'), 'OBSBasic.cpp sees obs-main.cpp\'s restart flag');
  // The bridge registers and calls these exact names.
  const wizard = readFileSync(join(REPO, 'certifried/plugins/certifried-bridge/src/firstrun/wizard.cpp'), 'utf8');
  assert.ok(wizard.includes('"void cf_first_run(out bool shown)"'), 'the bridge registers cf_first_run');
  assert.ok(wizard.includes('calldata_set_bool(cd, "shown", '), 'and answers shown');
  assert.ok(wizard.includes('proc_handler_call(obs_get_proc_handler(), "certifried_restart_app", &cd)'), 'the wizard asks for the restart');
  assert.ok(wizard.includes('calldata_bool(&cd, "done")'));
});

test('F02 registers OBS\'s own restart on every start, before the first-run branch (fix round 2)', () => {
  const r = rule('F02');
  const text = appliedText(r);
  const at = (s, from = 0) => { const i = text.indexOf(s, from); assert.ok(i >= 0, s); return i; };
  const init = at('void OBSBasic::OBSInit()');
  const block = at('/* CertiFried (rule F02', init);
  const lastVersion = at('bool has_last_version = config_has_user_value(App()->GetAppConfig(), "General", "LastVersion");', block);
  const branch = at('if (!first_run && !has_last_version && !Active()) {', lastVersion);
  assert.ok(init < block && block < lastVersion && lastVersion < branch, 'outside (before) the first-run branch');
  assert.ok(r.replace.endsWith(r.find), 'the upstream line is kept after the block');
  // OBS's own restart (restart = true, then close), only on the UI thread with nothing active or being prepared.
  assert.match(r.replace, /"void certifried_restart_app\(out bool done\)"/);
  assert.match(r.replace, /QThread::currentThread\(\) == cfMain->thread\(\) && !cfMain->Active\(\) &&/);
  assert.match(r.replace, /setupStreamingGuard\.wait_for\(std::chrono::seconds\{0\}\) !=\n\t+\s*std::future_status::ready/);
  assert.match(r.replace, /if \(cfOk\) \{\n\t+restart = true;\n\t+QMetaObject::invokeMethod\(cfMain, "close", Qt::QueuedConnection\);/);
  assert.match(r.replace, /calldata_set_bool\(cd, "done", cfOk\);/);
  assert.equal(text.split('"void certifried_restart_app(out bool done)"').length - 1, 1, 'registered in one place only');
});

test('L05 explains Safe Mode in plain words', () => {
  const r = rule('L05');
  const text = appliedText(r);
  const line = text.split('\n').find((l) => l.startsWith('CrashHandling.Labels.Text='));
  assert.ok(line, 'the key is still there');
  assert.ok(line.startsWith('CrashHandling.Labels.Text="CertiFried Studio did not shut down properly.'));
  assert.ok(line.endsWith('"'));
  assert.equal(count(line, '"'), 2, 'one quoted value');
  assert.ok(line.includes('Run in Safe Mode'), 'still asks the question');
  assert.ok(line.includes('plugins from other makers, scripts and the WebSocket server'));
  assert.ok(line.includes('A plugin made for another OBS version is a common cause of freezes and crashes.'));
  assert.ok(line.includes('Tools > Plugin Manager'));
  assert.ok(!/OBS Studio did not/.test(line));
  assert.ok(!text.includes('CrashHandling.Labels.Text="OBS Studio'), 'the upstream line is gone');
});
