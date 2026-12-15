// Rules W01, W02, M01 and M02 (Task 2.11) against the real upstream files of this tree (tag 33.0.3):
//   W01  plugins/obs-websocket/src/websocketserver/WebSocketServer.cpp: listen on 127.0.0.1 only, unless config.json
//        has "cf_allow_lan": true (then both upstream listen paths, IPv4-only and dual-stack, stay as they were);
//   W02  plugins/obs-websocket/src/obs-websocket.cpp: read config.json again at obs_module_post_load, right before the
//        server starts (obs-websocket is a core module and loads before certifried-bridge, which writes that file);
//   M01  frontend/utility/platform-windows.cpp: cf_claim_app_instance, next to the stock single-instance mutex;
//   M02  frontend/obs-main.cpp: run_program calls it before the single-instance check and returns 0 when refused.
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
const FILES = {
  W01: 'plugins/obs-websocket/src/websocketserver/WebSocketServer.cpp',
  W02: 'plugins/obs-websocket/src/obs-websocket.cpp',
  M01: 'frontend/utility/platform-windows.cpp',
  M02: 'frontend/obs-main.cpp',
};
const IDS = Object.keys(FILES);

function rules() {
  const all = loadRules(RULES);
  return IDS.map((id) => {
    const rule = all.find((r) => r.id === id);
    assert.ok(rule, `rebrand-rules.json has a rule ${id}`);
    return rule;
  });
}

// The upstream text as tag 33.0.3 has it, even when this checkout has the rules applied (a local build). obs-main.cpp
// also carries D01-D03 when applied; those are reverted too.
function upstream(file) {
  let text = readFileSync(join(REPO, file), 'utf8');
  for (const rule of loadRules(RULES).filter((r) => r.file === file && typeof r.replace === 'string')) {
    text = text.split(rule.replace).join(rule.find);
  }
  return text;
}

function fixture(rs) {
  const root = mkdtempSync(join(tmpdir(), 'rebrand-ws-'));
  for (const file of new Set(rs.map((r) => r.file))) {
    mkdirSync(join(root, dirname(file)), { recursive: true });
    writeFileSync(join(root, file), upstream(file));
  }
  writeFileSync(join(root, 'rules.json'), JSON.stringify({ rules: rs }));
  return root;
}

const run = (root, mode) => spawnSync(process.execPath, [CLI, mode, '--root', root, '--rules', join(root, 'rules.json')], { encoding: 'utf8' });

function applied() {
  const rs = rules();
  const root = fixture(rs);
  const r = run(root, '--apply');
  assert.equal(r.status, 0, r.stdout + r.stderr);
  const text = Object.fromEntries(IDS.map((id) => [id, readFileSync(join(root, FILES[id]), 'utf8')]));
  return { rs, text };
}

const count = (text, needle) => text.split(needle).length - 1;

test('W01, W02, M01, M02: each patches its file exactly once; pending, then applied after --apply', () => {
  const rs = rules();
  for (const rule of rs) {
    assert.equal(rule.file, FILES[rule.id]);
    assert.equal(rule.count, 1, `${rule.id}: exact count 1 in 33.0.3`);
    assert.ok(!rule.find.includes('\n'), `${rule.id}: a one-line find (the files are CRLF on Windows, LF elsewhere)`);
    assert.ok(!rule.replace.includes('\r'), `${rule.id}: no CR`);
    assert.equal(count(upstream(rule.file), rule.find), 1, `${rule.id}: the upstream text is there exactly once`);
  }
  const root = fixture(rs);
  const before = run(root, '--check');
  assert.equal(before.status, 0, before.stdout + before.stderr);
  for (const id of IDS) assert.match(before.stdout, new RegExp(`^${id} ${FILES[id].replaceAll('.', '\\.')} pending$`, 'm'));

  const apply = run(root, '--apply');
  assert.equal(apply.status, 0, apply.stdout + apply.stderr);
  const after = run(root, '--check');
  assert.equal(after.status, 0, after.stdout + after.stderr);
  for (const id of IDS) assert.match(after.stdout, new RegExp(`^${id} ${FILES[id].replaceAll('.', '\\.')} applied$`, 'm'));
  for (const rule of rs) assert.equal(count(readFileSync(join(root, rule.file), 'utf8'), rule.replace), 1, `${rule.id}'s block is in the file once`);
});

test('W01: 127.0.0.1 unless cf_allow_lan is exactly true; both upstream listen paths stay for the allowed case', () => {
  const { text } = applied();
  const t = text.W01;
  const start = t.indexOf('void WebSocketServer::Start()');
  const end = t.indexOf('void WebSocketServer::Stop()');
  assert.ok(start >= 0 && end > start);
  const body = t.slice(start, end);
  // Every listen(...) in Start(): one loopback, and the upstream three (IPv4-only, dual-stack, the IPv4 fallback).
  const listens = body.match(/_server\.listen\([^;]*;/g);
  assert.equal(listens.length, 4, listens.join('\n'));
  assert.equal(listens.filter((l) => l.includes('address_v4::loopback()')).length, 1);
  const loopAt = body.indexOf('address_v4::loopback()');
  const allowAt = body.indexOf('if (!cfAllowLan) {');
  const elseAt = body.indexOf('} else if (conf->Ipv4Only) {');
  assert.ok(allowAt >= 0 && allowAt < loopAt && loopAt < elseAt, 'the loopback listen is the !cfAllowLan branch, before the upstream ones');
  for (const l of listens.filter((x) => !x.includes('loopback'))) assert.ok(body.indexOf(l) > elseAt, `upstream ${l} only when allowed`);
  // The switch: a boolean true in obs-websocket's own config.json, read when the server starts.
  assert.match(body, /obs_module_config_path\("config\.json"\)/);
  assert.match(body, /cfConfig\.is_object\(\) && cfConfig\.contains\("cf_allow_lan"\) &&\n\t\t\t\tcfConfig\["cf_allow_lan"\]\.is_boolean\(\) && cfConfig\["cf_allow_lan"\]\.get<bool>\(\)/);
  assert.match(body, /bfree\(cfConfigPath\);/);
  // The listener's endpoint: 127.0.0.1 and the configured port; errors go to the upstream "Listen failed" path.
  assert.match(body, /tcp::endpoint\(websocketpp::lib::asio::ip::address_v4::loopback\(\), conf->ServerPort\.load\(\)\),\n\t\t\t       errorCode\);/);
  assert.ok(body.indexOf('if (errorCode) {') > elseAt);
});

test('W02: obs-websocket reads config.json again in obs_module_post_load, before the safe-mode check and the start', () => {
  const { text } = applied();
  const t = text.W02;
  const post = t.indexOf('void obs_module_post_load(void)');
  const reload = t.indexOf('_config->Load();');
  const safe = t.indexOf('if (obs_frontend_is_safe_mode_enabled()) {');
  const startAt = t.indexOf('_webSocketServer->Start();');
  assert.ok(post >= 0 && post < reload && reload < safe && safe < startAt);
  assert.equal(count(t, '_config->Load();'), 1);
  assert.ok(t.indexOf('_config->Load(migratedConfig);') < post, 'the upstream load in obs_module_load stays');
});

test('M01: claims Local\\CertiFriedStudio-App first (shared header), then refuses while Electron Studio runs', () => {
  const { text } = applied();
  const t = text.M01;
  const at = (s) => { const i = t.indexOf(s); assert.ok(i >= 0, s); return i; };
  assert.ok(at('bool cf_claim_app_instance(void)') < at('RunOnceMutex CheckIfAlreadyRunning(bool &already_running)'));
  // The checks come from the header the bridge's unit test also runs (relative to frontend/utility/).
  assert.ok(at('#include "../../certifried/shared/app-exclusion.hpp"') < at('bool cf_claim_app_instance(void)'));
  const fn = t.slice(at('bool cf_claim_app_instance(void)'), at('RunOnceMutex CheckIfAlreadyRunning(bool &already_running)'));
  // Claim first, then check; a mutex that cannot be made is logged and the app goes on.
  assert.ok(fn.indexOf('cf_exclusion::createAppMutex(cf_exclusion::kAppMutex, &error)') < fn.indexOf('cf_exclusion::electronStudioRunning()'));
  assert.match(fn, /if \(!cf_app_mutex\)\n\t\t\tblog\(LOG_WARNING, /);
  // A quitting Electron Studio gets a bounded moment (10 x 200 ms), never an endless wait.
  assert.match(fn, /for \(int i = 0; running && i < 10; i\+\+\) \{\n\t\tSleep\(200\);/);
  // On refusal: our mutex released before the box, the brief's exact box, false.
  const refuse = fn.slice(fn.indexOf('if (cf_app_mutex) {'));
  assert.ok(refuse.indexOf('CloseHandle(cf_app_mutex);') < refuse.indexOf('QMessageBox::warning('));
  assert.match(fn, /QMessageBox::warning\(nullptr, QStringLiteral\("CertiFried Studio"\),\n\t\t\t     QStringLiteral\("CertiFried Studio for your own OBS is running\. Only one of the two apps runs at a time: quit it from its tray icon, then open this one\."\)\);\n\treturn false;/);
});

test('certifried/shared/app-exclusion.hpp: the names, the SDDL, access denied counts as running, sessions without a process handle', () => {
  // CRLF in a Windows checkout (core.autocrlf), LF elsewhere.
  const h = readFileSync(join(REPO, 'certifried', 'shared', 'app-exclusion.hpp'), 'utf8').replaceAll('\r\n', '\n');
  // Electron Studio 0.2.32 (exclusive.js) uses exactly these names and OpenMutexW(SYNCHRONIZE).
  assert.match(h, /kAppMutex = L"Local\\\\CertiFriedStudio-App";/);
  assert.match(h, /kElectronMutex = L"Local\\\\CertiFriedStudio-Electron";/);
  assert.match(h, /kElectronImage = L"CertiFried Studio\.exe";/);
  assert.match(h, /return L"O:" \+ userSid \+ L"D:P\(A;;0x00100000;;;" \+ userSid \+ L"\)";/);
  assert.match(h, /CreateMutexExW\(&sa, name, 0, SYNCHRONIZE\)/);
  assert.match(h, /OpenMutexW\(SYNCHRONIZE, FALSE, name\);[\s\S]*return GetLastError\(\) == ERROR_ACCESS_DENIED;/);
  assert.match(h, /WTSEnumerateProcessesW\(WTS_CURRENT_SERVER_HANDLE, 0, 1, &info, &count\)/);
  assert.match(h, /info\[i\]\.SessionId == session && info\[i\]\.pProcessName &&\n\t\t\t_wcsicmp\(info\[i\]\.pProcessName, image\) == 0/);
  assert.ok(!/ProcessIdToSessionId\(info|OpenProcess\(/.test(h), 'no process handle is needed to see another process');
  assert.ok(!/L"[^"]*certifried-studio\.exe/i.test(h), "never our own exe name as a literal");
});

test('M02: run_program refuses before the single-instance check and the link hand-off, and returns 0 (a normal exit)', () => {
  const { text } = applied();
  const t = text.M02;
  const at = (s) => { const i = t.indexOf(s); assert.ok(i >= 0, s); return i; };
  const call = at('if (!cf_claim_app_instance()) {');
  assert.ok(at('static int run_program(') < call);
  assert.ok(at('program.AppInit();') < call, 'after the QApplication and AppInit: the box can show');
  assert.ok(call < at('CheckIfAlreadyRunning(already_running);'));
  assert.match(t, /if \(!cf_claim_app_instance\(\)\) \{\n\t\t\treturn 0;\n\t\t\}/);
  assert.match(t, /#ifdef _WIN32\n\t\t\/\* CertiFried \(rule M02\)[^\n]*\*\/\n\t\tbool cf_claim_app_instance\(void\);/);
});
