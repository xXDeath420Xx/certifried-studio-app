// The installer quits, starts and switches off the wake listener (certifried/installer/update-guard.iss, wake-to-open
// Task 6b) by the names certifried-wake.exe and the app's bridge use (certifried/shared/wake-names.hpp). Inno Setup
// cannot include the header, so the names are spelled again there; this test keeps both the same.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';

const hpp = readFileSync(new URL('../shared/wake-names.hpp', import.meta.url), 'utf8');
const iss = readFileSync(new URL('./update-guard.iss', import.meta.url), 'utf8');
const studio = readFileSync(new URL('./certifried-studio.iss', import.meta.url), 'utf8');

// L"..." in C++ (with \\ for one backslash) -> the text.
const cppName = (name) => {
  const m = hpp.match(new RegExp(`${name}\\[\\] = L"((?:[^"\\\\]|\\\\.)*)";`));
  assert.ok(m, `wake-names.hpp has no ${name}`);
  return m[1].replace(/\\\\/g, '\\');
};
// '...' in Pascal (with '' for one quote) -> the text.
const issConst = (name) => {
  const m = iss.match(new RegExp(`^\\s*${name} = '((?:[^']|'')*)';`, 'm'));
  assert.ok(m, `update-guard.iss has no constant ${name}`);
  return m[1].replace(/''/g, "'");
};

test('update-guard.iss spells the wake names as wake-names.hpp does', () => {
  assert.equal(issConst('UpdateGuardWakeRunKey'), cppName('kRunKey'));
  assert.equal(issConst('UpdateGuardWakeRunValue'), cppName('kRunValue'));
  assert.equal(issConst('UpdateGuardWakeWindowClass'), cppName('kWindowClass'));
  assert.equal(issConst('UpdateGuardWakeMutexName'), cppName('kMutex'));
});

test('certifried-studio.iss quits the listener before the wait and the backup, starts it after the install, and on uninstall', () => {
  const prepare = studio.slice(studio.indexOf('function PrepareToInstall'));
  const quit = prepare.indexOf('UpdateGuardQuitWakeListener(');
  assert.ok(quit > 0, 'PrepareToInstall quits the listener');
  assert.ok(quit > prepare.indexOf('UpdateGuardHoldMutex;'), 'after the update mutex is held');
  assert.ok(quit < prepare.indexOf('WaitForAppToExit('), 'before the wait for the app folder\'s processes');
  const post = studio.slice(studio.indexOf('CurStep = ssPostInstall'));
  assert.ok(post.indexOf('UpdateGuardStartWakeListener(') > 0 && post.indexOf('UpdateGuardStartWakeListener(') < post.indexOf('CurStep = ssDone'), 'ssPostInstall starts it');
  const uninstall = studio.slice(studio.indexOf('procedure CurUninstallStepChanged'));
  assert.ok(uninstall.indexOf('UpdateGuardWakeUninstall(') > 0 && uninstall.indexOf('UpdateGuardWakeUninstall(') < uninstall.indexOf('usPostUninstall'), 'usUninstall quits it and removes the Run value');
  // The listener is only ever started as the original user (an elevated one would start the Studio elevated).
  const start = iss.slice(iss.indexOf('procedure UpdateGuardStartWakeListener'));
  assert.match(start.slice(0, start.indexOf('\nend;')), /ExecAsOriginalUser\(/);
  assert.doesNotMatch(iss, /\bExec\(\s*Exe/);
});
