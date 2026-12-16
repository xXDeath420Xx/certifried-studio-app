// Rules K01-K03 (2026-12-16) against this tree's real upstream frontend/oauth/TwitchAuth.cpp (OBS 33.0.3). When the
// Studio starts hidden with its window maximized, OBS's TwitchAuth::LoadSecondaryUIPanes skips restoring the Stream
// Info, Stats and Activity Feed docks and leaves them floating; quitting from the tray then saved that floating layout
// over the person's own. The rules:
//   K01   a file-scope pending layout and a one-shot Show event filter that applies it when the window is first shown;
//   K02   TwitchAuth::SaveInternal keeps the pending layout instead of saveState() while it waits;
//   K03   LoadSecondaryUIPanes, hidden and maximized: hide the three docks and defer the restore to K01.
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
const IDS = ['K01', 'K02', 'K03'];
const TWITCH = 'frontend/oauth/TwitchAuth.cpp';

function upstream(file) {
  let text = readFileSync(join(REPO, file), 'utf8').replace(/\r\n/g, '\n');
  for (const rule of loadRules(RULES).filter((r) => r.file === file && typeof r.replace === 'string').reverse()) {
    text = text.split(rule.replace).join(rule.find);
  }
  return text;
}

let cache;
function applied() {
  if (cache) return cache;
  const rs = loadRules(RULES).filter((r) => r.file === TWITCH);
  const root = mkdtempSync(join(tmpdir(), 'rebrand-k01-'));
  mkdirSync(join(root, dirname(TWITCH)), { recursive: true });
  writeFileSync(join(root, TWITCH), upstream(TWITCH));
  writeFileSync(join(root, 'rules.json'), JSON.stringify({ rules: rs }));
  const run = (mode) => spawnSync(process.execPath, [CLI, mode, '--root', root, '--rules', join(root, 'rules.json')], { encoding: 'utf8' });
  const before = run('--check');
  for (const id of IDS) assert.match(before.stdout, new RegExp(`^${id} \\S+ pending$`, 'm'), `${id} pending on upstream`);
  const apply = run('--apply');
  assert.equal(apply.status, 0, apply.stdout + apply.stderr);
  const after = run('--check');
  for (const id of IDS) assert.match(after.stdout, new RegExp(`^${id} \\S+ applied$`, 'm'), `${id} applied`);
  cache = readFileSync(join(root, TWITCH), 'utf8');
  return cache;
}

const count = (text, needle) => text.split(needle).length - 1;
const rule = (id) => loadRules(RULES).find((r) => r.id === id);

// The body of a function in the applied file: from its signature to the next line that is just "}".
function body(text, signature) {
  const start = text.indexOf(`${signature}\n{`);
  assert.ok(start >= 0, signature);
  return { start, text: text.slice(start, text.indexOf('\n}\n', start)) };
}

test('k_rules_apply_once: one-line finds, each exactly once upstream, each block once after --apply', () => {
  const up = upstream(TWITCH);
  const out = applied();
  for (const id of IDS) {
    const r = rule(id);
    assert.ok(r, `rule ${id}`);
    assert.equal(r.file, TWITCH);
    assert.ok(!r.find.includes('\n'), `${id} find is one line`);
    assert.equal(count(up, r.find), 1, `${id} find once upstream`);
    assert.equal(count(out, r.replace), 1, `${id} block once after apply`);
  }
});

test('k01_pending_layout_and_filter_come_before_their_users', () => {
  const out = applied();
  const decl = out.indexOf('static QByteArray cf_pending_dock_state;');
  const cls = out.indexOf('class CfDockRestoreOnShow : public QObject {');
  const save = out.indexOf('void TwitchAuth::SaveInternal()\n{');
  const secondary = out.indexOf('void TwitchAuth::LoadSecondaryUIPanes()\n{');
  assert.ok(decl > 0 && cls > decl && save > cls && secondary > save, 'declared before SaveInternal and LoadSecondaryUIPanes');
  assert.ok(!/Q_OBJECT/.test(out.slice(cls, save)), 'no Q_OBJECT: the file has no moc entry for it');
});

test('k01_filter_restores_once_on_first_show_then_clears', () => {
  const out = applied();
  const k01 = rule('K01').replace;
  const filter = k01.slice(k01.indexOf('bool eventFilter('), k01.indexOf('} // namespace'));
  assert.match(filter, /watched == parent\(\) && event->type\(\) == QEvent::Show/);
  assert.match(filter, /watched->removeEventFilter\(this\);/, 'one shot');
  assert.match(filter, /QTimer::singleShot\(0, watched, \[\] \{/, 'after the window has its shown size');
  assert.match(filter, /main->restoreState\(cf_pending_dock_state\);/);
  assert.match(filter, /cf_pending_dock_state\.clear\(\);/);
  assert.match(filter, /deleteLater\(\);/);
  assert.match(filter, /return QObject::eventFilter\(watched, event\);/, 'never swallows the Show event');
  assert.ok(out.includes('#include <QTimer>'), 'QTimer is already included upstream');
});

test('k02_save_keeps_the_pending_layout', () => {
  const out = applied();
  const save = body(out, 'void TwitchAuth::SaveInternal()').text;
  assert.match(save, /const QByteArray cfDockState = cf_pending_dock_state\.isEmpty\(\) \? main->saveState\(\) : cf_pending_dock_state;/);
  assert.match(save, /config_set_string\(main->Config\(\), service\(\), "DockState", cfDockState\.toBase64\(\)\.constData\(\)\);/);
  assert.equal(count(save, 'main->saveState().toBase64()'), 0, 'the floating layout is never written directly');
  assert.ok(save.indexOf('if (uiLoaded) {') < save.indexOf('cfDockState'), 'still only once the UI loaded');
});

test('k03_hidden_maximized_defers_instead_of_floating', () => {
  const out = applied();
  const sec = body(out, 'void TwitchAuth::LoadSecondaryUIPanes()').text;
  const k03 = sec.indexOf('/* CertiFried (rule K03');
  const guard = sec.indexOf('\t\tif (main->isVisible() || !main->isMaximized()) {');
  const floating = sec.indexOf('\tfeed->setFloating(true);');
  assert.ok(floating > 0 && k03 > floating && guard > k03, 'after the docks float, right before the upstream guard');
  const block = sec.slice(k03, guard);
  assert.match(block, /if \(!main->isVisible\(\) && main->isMaximized\(\) && !dockState\.isEmpty\(\)\) \{/,
    'exactly the case the upstream guard skips, and only with a layout to restore');
  for (const d of ['info', 'stats', 'feed']) assert.match(block, new RegExp(`\\t${d}->setVisible\\(false\\);`), `${d} hidden`);
  assert.match(block, /cf_pending_dock_state = dockState;/);
  assert.match(block, /main->installEventFilter\(new CfDockRestoreOnShow\(main\)\);/);
  assert.ok(sec.indexOf('main->restoreState(dockState);', guard) > guard, 'the upstream restore is untouched');
});
