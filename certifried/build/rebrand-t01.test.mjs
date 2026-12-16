// Rules T01-T08 and L06 (2026-12-16, wake-to-open spec B "Close to tray") against this tree's real upstream files
// (OBS 33.0.3). An added Settings > General > System Tray checkbox, CfCloseToTray (off by default), makes the person closing
// the main window hide it to the tray instead of quitting, so the engine, voice and docks keep running:
//   T01, T07   the checkbox in OBSBasicSettings.ui, after systemTrayAlways, and its tab stop;
//   T02-T04    hooked, loaded and saved; always enabled, ticking it ticks the tray icon box and unticking that box
//              unticks it (fix round 1);
//   T05        OBSBasic::closeEvent hides instead of closing, only when that is safe;
//   T06, T08   NativeEventFilter_Windows.cpp records that Windows is ending the session (cf_session_ending);
//   L06        the checkbox's English text.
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
const IDS = ['T01', 'T02', 'T03', 'T04', 'T05', 'T06', 'T07', 'T08', 'L06'];
const UI = 'frontend/forms/OBSBasicSettings.ui';
const SETTINGS = 'frontend/settings/OBSBasicSettings.cpp';
const BASIC = 'frontend/widgets/OBSBasic.cpp';
const FILTER = 'frontend/utility/NativeEventFilter_Windows.cpp';
const LOCALE = 'frontend/data/locale/en-US.ini';
const FILES = [UI, SETTINGS, BASIC, FILTER, LOCALE];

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
  const root = mkdtempSync(join(tmpdir(), 'rebrand-t01-'));
  for (const f of FILES) {
    mkdirSync(join(root, dirname(f)), { recursive: true });
    writeFileSync(join(root, f), upstream(f));
  }
  writeFileSync(join(root, 'rules.json'), JSON.stringify({ rules: rs }));
  const run = (mode) => spawnSync(process.execPath, [CLI, mode, '--root', root, '--rules', join(root, 'rules.json')], { encoding: 'utf8' });
  const before = run('--check');
  for (const id of IDS) assert.match(before.stdout, new RegExp(`^${id} \\S+ pending$`, 'm'), `${id} pending on upstream`);
  const apply = run('--apply');
  assert.equal(apply.status, 0, apply.stdout + apply.stderr);
  const after = run('--check');
  for (const id of IDS) assert.match(after.stdout, new RegExp(`^${id} \\S+ applied$`, 'm'), `${id} applied`);
  cache = Object.fromEntries(FILES.map((f) => [f, readFileSync(join(root, f), 'utf8')]));
  return cache;
}

const count = (text, needle) => text.split(needle).length - 1;
const rule = (id) => loadRules(RULES).find((r) => r.id === id);

// The T05 block in closeEvent: from its comment to the hide's return.
function hideBlock() {
  const b = applied()[BASIC];
  const ev = b.indexOf('void OBSBasic::closeEvent(QCloseEvent *event)\n{');
  assert.ok(ev > 0, 'closeEvent');
  const start = b.indexOf('/* CertiFried (rule T05', ev);
  const hide = b.indexOf('\t\tSetShowing(false);\n', start);
  assert.ok(start > ev && hide > start, 'T05 is inside closeEvent');
  const cond = b.lastIndexOf('\tif (', hide);
  return { b, ev, start, hide, cond: b.slice(cond, b.indexOf(') {\n', cond)) };
}

test('t_rules_apply_once: one-line finds, each exactly once upstream, each block once after --apply', () => {
  const out = applied();
  for (const id of IDS) {
    const r = rule(id);
    assert.ok(r, `rule ${id}`);
    assert.equal(r.count, 1);
    assert.ok(FILES.includes(r.file), `${id}: ${r.file}`);
    assert.ok(!r.find.includes('\n'), `${id}: one-line find (CRLF on Windows checkouts)`);
    assert.ok(!r.replace.includes('\r'), `${id}: no CR`);
    assert.equal(count(upstream(r.file), r.find), 1, `${id}: upstream text once`);
    assert.equal(count(out[r.file], r.replace), 1, `${id}: applied once`);
    assert.ok(!/\b(old|older|new|newer)\b/i.test(r.replace), `${id}: never calls an app old or new`);
    assert.ok(!/localhost/i.test(r.replace), `${id}: 127.0.0.1, never localhost`);
  }
});

test('close_hides_only_when_safe: every guard is checked before SetShowing(false), between the geometry save and isReadyToClose', () => {
  const { b, ev, start, hide, cond } = hideBlock();
  const geometry = b.indexOf('saveGeometry().toBase64().constData());', ev);
  const ready = b.indexOf('\tif (!isReadyToClose()) {', ev);
  assert.ok(geometry > ev && geometry < start, 'after the geometry save');
  assert.ok(hide < ready, 'before isReadyToClose()');
  assert.ok(b.slice(hide).startsWith('\t\tSetShowing(false);\n\t\treturn;\n\t}\n'), 'hides and returns');
  assert.ok(b.slice(0, hide).endsWith('\t\tevent->ignore();\n'), 'the close event is ignored first');
  const guards = [
    'event->spontaneous()', // only the person closing the window: tray Exit, File > Exit and restarts call close()
    'isVisible()',
    '!cfSessionEnding', // Windows ending the session (rule T06)
    '!restart', // OBS restarting itself
    'config_get_bool(App()->GetUserConfig(), "BasicWindow", "CfCloseToTray")',
    'cfOutputsIdle',
  ];
  for (const g of guards) assert.ok(cond.includes(g), `hide condition has ${g}`);
  assert.ok(!cond.includes('||'), 'all guards are required (no "or")');
  const outputs = b.slice(start, hide);
  for (const g of ['!StreamingActive()', '!RecordingActive()', '!ReplayBufferActive()', '!VirtualCamActive()', '!Active()', 'setupStreamingGuard']) {
    assert.ok(outputs.includes(g), `outputs idle needs ${g}`);
  }
  assert.match(outputs, /const bool cfOutputsIdle = !StreamingActive\(\) && !RecordingActive\(\) && !ReplayBufferActive\(\) &&\s+!VirtualCamActive\(\) && !Active\(\) &&/);
  assert.equal(count(b, 'SetShowing(false)'), count(upstream(BASIC), 'SetShowing(false)') + 1, 'one hide added');
});

test('session_end_never_hides: the flag is set before both session messages are handled, and closeEvent reads it', () => {
  const out = applied();
  const f = out[FILTER];
  const def = f.indexOf('\nbool cf_session_ending = false;\n');
  assert.ok(def > 0 && def < f.indexOf('\nnamespace OBS {\n'), 'defined at file scope, outside namespace OBS');
  const q = f.indexOf('\t\tcase WM_QUERYENDSESSION:');
  const e = f.indexOf('\t\tcase WM_ENDSESSION:');
  const setQ = f.indexOf('cf_session_ending = true;');
  const setE = f.indexOf('cf_session_ending = msg->wParam != FALSE;');
  assert.ok(setQ > 0 && setQ < q, 'set before WM_QUERYENDSESSION is handled (and returns)');
  assert.ok(setE > 0 && setE < e, 'set before WM_ENDSESSION is handled (and returns)');
  assert.match(f, /\t\tif \(msg->message == WM_QUERYENDSESSION\)\n\t\t\tcf_session_ending = true;\n\t\telse if \(msg->message == WM_ENDSESSION\)\n\t\t\tcf_session_ending = msg->wParam != FALSE;\n/);
  assert.ok(setQ < f.indexOf('OBSBasic *main = OBSBasic::Get();'), 'set even before the main window is looked up');
  const { b, start, hide } = hideBlock();
  assert.match(b.slice(start, hide), /#ifdef _WIN32\n\textern bool cf_session_ending;\n\tconst bool cfSessionEnding = cf_session_ending;\n#else\n\tconst bool cfSessionEnding = false;\n#endif\n/);
});

test('no_tray_never_hides: hiding needs the tray icon setting on, a system tray and a visible tray icon', () => {
  const { cond } = hideBlock();
  for (const g of [
    'config_get_bool(App()->GetUserConfig(), "BasicWindow", "SysTrayEnabled")',
    'QSystemTrayIcon::isSystemTrayAvailable()',
    'trayIcon && trayIcon->isVisible()',
  ]) {
    assert.ok(cond.includes(g), `hide condition has ${g}`);
  }
  assert.ok(!cond.includes('||'));
});

test('ui_checkbox_wired: the .ui names cfCloseToTray; hook, load, save and the English text all reference it', () => {
  const out = applied();
  const ui = out[UI];
  const up = upstream(UI);
  const always = ui.indexOf('<widget class="QCheckBox" name="systemTrayAlways">');
  const box = ui.indexOf('<widget class="QCheckBox" name="cfCloseToTray">');
  const group = ui.indexOf('<widget class="QGroupBox" name="groupBox_13">');
  const nextGroup = ui.indexOf('<widget class="QGroupBox" name="groupBox_18">');
  assert.ok(group < always && always < box && box < nextGroup, 'in the System Tray group, after systemTrayAlways');
  const item = ui.slice(ui.lastIndexOf('<item row="3" column="1">', box), ui.indexOf('</item>', box) + 7);
  assert.match(item, /^<item row="3" column="1">\n\s*<widget class="QCheckBox" name="cfCloseToTray">\n\s*<property name="text">\n\s*<string>Basic\.Settings\.General\.CfCloseToTray<\/string>\n\s*<\/property>\n\s*<\/widget>\n\s*<\/item>$/);
  assert.ok(!item.includes('"enabled"'), 'always enabled: no enabled=false in the .ui');
  for (const [open, close, more] of [['<item', '</item>', 1], ['<widget ', '</widget>', 1], ['<property ', '</property>', 1]]) {
    assert.equal(count(ui, open) - count(up, open), more, `${open}: ${more} more`);
    assert.equal(count(ui, close) - count(up, close), more, `${close}: ${more} more (balanced)`);
  }
  assert.ok(ui.includes('<tabstop>systemTrayAlways</tabstop>\n  <tabstop>cfCloseToTray</tabstop>'), 'tab stop right after systemTrayAlways');
  assert.equal(count(ui, 'cfCloseToTray'), 2, 'the .ui wires nothing else to it (no connection disabling it)');

  const s = out[SETTINGS];
  assert.ok(s.includes('\tHookWidget(ui->systemTrayAlways,     CHECK_CHANGED,  GENERAL_CHANGED);\n\tHookWidget(ui->cfCloseToTray,        CHECK_CHANGED,  GENERAL_CHANGED);'), 'hooked');
  assert.ok(!/cfCloseToTray->setEnabled|ui->cfCloseToTray, &QWidget::setEnabled/.test(s), 'the tray icon box never disables it');
  assert.match(s, /connect\(ui->cfCloseToTray, &QCheckBox::toggled, this, \[this\]\(bool on\) \{\n\t\tif \(on && !loading\)\n\t\t\tui->systemTrayEnabled->setChecked\(true\);\n\t\}\);/, 'ticking it ticks the tray icon box (not while loading)');
  assert.match(s, /connect\(ui->systemTrayEnabled, &QCheckBox::toggled, this, \[this\]\(bool on\) \{\n\t\tif \(!on && !loading\)\n\t\t\tui->cfCloseToTray->setChecked\(false\);\n\t\}\);/, 'unticking the tray icon box unticks it (not while loading)');
  const load = s.slice(s.indexOf('void OBSBasicSettings::LoadGeneralSettings()'));
  assert.ok(load.indexOf('config_get_bool(App()->GetUserConfig(), "BasicWindow", "CfCloseToTray")') > load.indexOf('ui->systemTrayEnabled->setChecked(systemTrayEnabled);'));
  assert.ok(load.includes('ui->cfCloseToTray->setChecked(cfCloseToTray && ui->systemTrayEnabled->isChecked());'), 'loaded; shown ticked only with the tray icon on');
  const saveAt = s.indexOf('\tif (WidgetChanged(ui->cfCloseToTray) || WidgetChanged(ui->systemTrayEnabled)) {');
  assert.ok(saveAt > s.indexOf('\tif (WidgetChanged(ui->systemTrayEnabled)) {'), 'saved after the tray icon setting, also when only the tray icon box changed');
  const save = s.slice(saveAt, s.indexOf('\n\t}\n', s.indexOf('main->SystemTray(false);', saveAt)) + 4);
  assert.ok(save.includes('config_set_bool(App()->GetUserConfig(), "BasicWindow", "CfCloseToTray", cfCloseToTray);'), 'saved');
  assert.match(save, /if \(cfCloseToTray && !config_get_bool\(App\(\)->GetUserConfig\(\), "BasicWindow", "SysTrayEnabled"\)\) \{\n\t\t\tconfig_set_bool\(App\(\)->GetUserConfig\(\), "BasicWindow", "SysTrayEnabled", true\);\n\t\t\tmain->SystemTray\(false\);\n\t\t\}/, 'turning it on saves the tray icon on');

  assert.ok(out[LOCALE].includes('\nBasic.Settings.General.CfCloseToTray="Closing the window keeps CertiFried Studio running in the tray"\n'));
});
