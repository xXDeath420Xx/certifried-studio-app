// Rules M03 and B01-B11 (2026-12-14) against this tree's real upstream files (OBS 33.0.3, obs-browser 2.27.6).
// The incident: a second copy of the app was started with "Launch Anyway" while the first still ran. Its browser could
// not start (CEF exit code 21: the profile was in use), obs-browser never signalled cef_started_event, the frontend's
// InitBrowserPanelSafeBlock waited for ever inside ExecThreadedWithoutBlocking, insideEventLoop never dropped, and
// OBSBasic::isReadyToClose kept the window open: X did nothing and the owner had to end the task.
//   M03        refuses a second copy of this app (M01 records whether this app's mutex already existed);
//   B01-B04    obs-browser: CEF failing to start sets a flag, and wait_for_browser_init returns false on it;
//   B05-B08    InitBrowserPanelSafeBlock returns whether the browser started, and skips the cookie manager if not;
//   B09-B11    the compiled callers (Twitch docks, the sign-in window, What's New) skip their browser UI if not.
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
const IDS = ['M03', 'B01', 'B02', 'B03', 'B04', 'B05', 'B06', 'B07', 'B08', 'B09', 'B10', 'B11'];
const FILES = [...new Set(loadRules(RULES).filter((r) => IDS.includes(r.id) || r.id === 'M01').map((r) => r.file))];

// A file's upstream text, even when this checkout has the rules applied (a local build): every rule on it reverted.
function upstream(file) {
  let text = readFileSync(join(REPO, file), 'utf8').replace(/\r\n/g, '\n');
  for (const rule of loadRules(RULES).filter((r) => r.file === file && typeof r.replace === 'string').reverse()) {
    text = text.split(rule.replace).join(rule.find);
  }
  return text;
}

// Every rule on those files, applied together as the build does; returns file -> text.
let cache;
function applied() {
  if (cache) return cache;
  const rs = loadRules(RULES).filter((r) => FILES.includes(r.file));
  const root = mkdtempSync(join(tmpdir(), 'rebrand-m03-'));
  for (const f of FILES) {
    mkdirSync(join(root, dirname(f)), { recursive: true });
    writeFileSync(join(root, f), upstream(f));
  }
  writeFileSync(join(root, 'rules.json'), JSON.stringify({ rules: rs }));
  const run = (mode) => spawnSync(process.execPath, [CLI, mode, '--root', root, '--rules', join(root, 'rules.json')], { encoding: 'utf8' });
  const apply = run('--apply');
  assert.equal(apply.status, 0, apply.stdout + apply.stderr);
  const after = run('--check');
  for (const id of IDS) assert.match(after.stdout, new RegExp(`^${id} \\S+ applied$`, 'm'));
  cache = Object.fromEntries(FILES.map((f) => [f, readFileSync(join(root, f), 'utf8')]));
  return cache;
}

const count = (text, needle) => text.split(needle).length - 1;
const rule = (id) => loadRules(RULES).find((r) => r.id === id);

test('M03, B01-B11: one-line finds, each exactly once upstream, each block once after --apply', () => {
  const out = applied();
  for (const id of IDS) {
    const r = rule(id);
    assert.ok(r, `rule ${id}`);
    assert.equal(r.count, 1);
    assert.ok(!r.find.includes('\n'), `${id}: one-line find (CRLF on Windows checkouts)`);
    assert.ok(!r.replace.includes('\r'), `${id}: no CR`);
    assert.equal(count(upstream(r.file), r.find), 1, `${id}: upstream text once`);
    assert.equal(count(out[r.file], r.replace), 1, `${id}: applied once`);
  }
});

test('M01 records another copy of this app before claiming; M03 refuses it and keeps OBS\'s box for stock OBS', () => {
  const out = applied();
  const pw = out['frontend/utility/platform-windows.cpp'];
  const flag = pw.indexOf('cf_app_already_open = cf_exclusion::mutexPresent(cf_exclusion::kAppMutex);');
  const create = pw.indexOf('cf_app_mutex = cf_exclusion::createAppMutex(cf_exclusion::kAppMutex, &error);');
  assert.ok(flag > 0 && flag < create, 'checked before this copy creates (opens) the mutex');
  assert.equal(count(pw, 'bool cf_app_already_open = false;'), 1);
  const main = out['frontend/obs-main.cpp'];
  const notRunning = main.indexOf('if (!already_running) {');
  const refuse = main.indexOf('if (!multi && cf_app_already_open) {');
  const box = main.indexOf('QMessageBox mb(QMessageBox::Question, QTStr("AlreadyRunning.Title"),');
  const claim = main.indexOf('if (!cf_claim_app_instance()) {');
  assert.ok(claim > 0 && claim < notRunning && notRunning < refuse && refuse < box, 'after M02\'s claim, only when already running, before OBS\'s box');
  assert.match(main.slice(refuse, box), /QMessageBox::information\([\s\S]*?\);\n\t\t\treturn 0;\n\t\t\}\n#endif\n\t\tif \(!multi\) \{/);
  assert.ok(main.includes('mb.addButton(QTStr("AlreadyRunning.LaunchAnyway"), QMessageBox::YesRole);'), 'Launch Anyway stays for stock OBS');
});

test('B01-B04: CEF failing to start ends wait_for_browser_init with false instead of waiting for ever', () => {
  const out = applied();
  const plugin = out['plugins/obs-browser/obs-browser-plugin.cpp'];
  const fail = plugin.indexOf('\tif (!success) {');
  assert.ok(plugin.indexOf('volatile bool cef_init_failed = false;') > 0);
  assert.ok(plugin.indexOf('os_atomic_set_bool(&cef_init_failed, true);') > fail, 'set in the failure branch');
  assert.ok(plugin.indexOf('os_atomic_set_bool(&cef_init_failed, true);') < plugin.indexOf('os_event_signal(cef_started_event);'));
  const panel = out['plugins/obs-browser/panel/browser-panel.cpp'];
  const body = panel.slice(panel.indexOf('bool QCefInternal::wait_for_browser_init(void)'));
  assert.match(body, /^bool QCefInternal::wait_for_browser_init\(void\)\n\{\n[\s\S]*?for \(;;\) \{\n\t\tconst int r = os_event_timedwait\(cef_started_event, 50\);\n\t\tif \(r == 0\)\n\t\t\treturn true;\n\t\tif \(os_atomic_load_bool\(&cef_init_failed\) \|\| r != ETIMEDOUT\)\n\t\t\treturn false;\n\t\}\n\}/);
  assert.ok(!body.slice(0, body.indexOf('\n}\n')).includes('os_event_wait(cef_started_event)'), 'no unbounded wait left');
  assert.ok(panel.includes('extern volatile bool cef_init_failed;'));
});

test('B05-B08: InitBrowserPanelSafeBlock says whether the browser started and skips the cookie manager if not', () => {
  const out = applied();
  assert.ok(out['frontend/widgets/OBSBasic.hpp'].includes('\tstatic bool InitBrowserPanelSafeBlock();'));
  const b = out['frontend/widgets/OBSBasic_Browser.cpp'];
  assert.match(b, /bool OBSBasic::InitBrowserPanelSafeBlock\(\)\n\{\n\tbool started = true;\n\tcf_init_browser_panel_safe_block\(started\);\n#ifdef BROWSER_AVAILABLE\n\treturn started && cef && cef->initialized\(\);/);
  const helper = b.slice(b.indexOf('static void cf_init_browser_panel_safe_block(bool &started)\n{'));
  const wait = helper.indexOf('[&started] { started = cef->wait_for_browser_init(); }');
  const bail = helper.indexOf('\tif (!started) {');
  const cookies = helper.indexOf('\tInitPanelCookieManager();\n#endif');
  assert.ok(wait > 0 && wait < bail && bail < cookies, 'the result is checked before the cookie manager');
});

test('B09-B11: the compiled callers skip their browser UI when the browser did not start', () => {
  const out = applied();
  const guard = (file, after) => {
    const t = out[file];
    const call = t.indexOf('if (!OBSBasic::InitBrowserPanelSafeBlock()) {');
    assert.ok(call > 0, file);
    assert.ok(call < t.indexOf(after), `${file}: guarded before ${after}`);
    assert.equal(count(t, 'OBSBasic::InitBrowserPanelSafeBlock()'), 1, `${file}: one call`);
  };
  guard('frontend/oauth/TwitchAuth.cpp', 'browser = cef->create_widget(');
  guard('frontend/dialogs/OAuthLogin.cpp', 'cefWidget = cef->create_widget(this, url, panel_cookies);');
  guard('frontend/dialogs/OBSWhatsNew.cpp', 'cefWidget = cef->create_widget(nullptr, url);');
  assert.match(out['frontend/dialogs/OAuthLogin.cpp'], /if \(!OBSBasic::InitBrowserPanelSafeBlock\(\)\) \{\n[^\n]*\n?\t\tfail = true;\n\t\treturn;\n\t\}|if \(!OBSBasic::InitBrowserPanelSafeBlock\(\)\) \{\n\t\tfail = true;\n\t\treturn;\n\t\}/);
});
