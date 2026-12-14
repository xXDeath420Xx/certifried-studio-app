// The repeat-exit stress test's pure helpers (Task 5.4b): arguments, the scene collection, crash dump names, verdicts.
import test from 'node:test';
import assert from 'node:assert/strict';
import { COLLECTION, MAIN_SCENE, NESTED_SCENE, VEYRA_KIND, VEYRA_NAME, crashDumpName, isOwnDump, judgeRun, parseArgs, stressCollection, summarize } from './lib.mjs';

test('parseArgs: defaults, values and refusals', () => {
  assert.deepEqual(parseArgs(['--package', 'out/package']), { packageDir: 'out/package', runs: 40, exitLimitMs: 20000, veyraProducer: null, logDir: null });
  assert.deepEqual(parseArgs(['--package', 'p', '--runs', '10', '--exit-limit-s', '25', '--veyra-producer', 'x.exe', '--log-dir', 'l']),
    { packageDir: 'p', runs: 10, exitLimitMs: 25000, veyraProducer: 'x.exe', logDir: 'l' });
  assert.throws(() => parseArgs([]), /usage/);
  assert.throws(() => parseArgs(['--package']), /needs a value/);
  assert.throws(() => parseArgs(['--package', '--runs']), /needs a value/);
  for (const bad of ['0', '-1', '1.5', '10000', 'ten', '']) assert.throws(() => parseArgs(['--package', 'p', '--runs', bad]), /--runs|needs a value/, bad);
  assert.throws(() => parseArgs(['--package', 'p', '--exit-limit-s', '0']), /--exit-limit-s/);
  assert.throws(() => parseArgs(['--package', 'p', '--kill']), /unknown argument/);
});

test('stressCollection: a Veyra source in test mode, several color sources and a nested scene in the Sources dock', () => {
  const { collection, mainItems } = stressCollection();
  assert.equal(collection.name, COLLECTION);
  assert.equal(collection.current_scene, MAIN_SCENE);
  assert.equal(collection.current_program_scene, MAIN_SCENE);
  const byName = new Map(collection.sources.map((s) => [s.name, s]));
  const main = byName.get(MAIN_SCENE);
  assert.equal(main.id, 'scene');
  const items = main.settings.items;
  assert.equal(items.length, mainItems);
  assert.equal(mainItems, 10, '1 Veyra + 8 colors + the nested scene');
  assert.equal(main.settings.id_counter, mainItems);
  // Every row points at a source of the collection by uuid, and every uuid is unique.
  const uuids = collection.sources.map((s) => s.uuid);
  assert.equal(new Set(uuids).size, uuids.length);
  for (const it of items) assert.equal(collection.sources.find((s) => s.uuid === it.source_uuid)?.name, it.name);
  assert.equal(new Set(items.map((i) => i.id)).size, items.length, 'item ids unique');
  assert.equal(byName.get(VEYRA_NAME).id, VEYRA_KIND);
  assert.equal(items.filter((i) => byName.get(i.name).id === 'color_source_v3').length, 8);
  assert.ok(items.some((i) => !i.visible), 'one hidden row');
  assert.ok(items.some((i) => i.locked), 'one locked row');
  assert.equal(byName.get(NESTED_SCENE).settings.items.length, 1);
  assert.ok(items.some((i) => i.name === NESTED_SCENE));
  // Round-trips as JSON (what the app reads).
  assert.deepEqual(JSON.parse(JSON.stringify(collection)), collection);
  assert.equal(stressCollection({ colorSources: 3, veyraSources: 2 }).mainItems, 6);
  assert.throws(() => stressCollection({ colorSources: 0 }));
  assert.throws(() => stressCollection({ veyraSources: 0 }));
});

test('crash dumps: only this exe and pid, and only one that was not there before', () => {
  assert.equal(crashDumpName('certifried-studio.exe', 1234), 'certifried-studio.exe.1234.dmp');
  assert.throws(() => crashDumpName('..\\x.exe', 1));
  assert.throws(() => crashDumpName('certifried-studio.exe', 0));
  assert.throws(() => crashDumpName('certifried-studio', 5));
  assert.equal(isOwnDump('certifried-studio.exe.1234.dmp', 'certifried-studio.exe', 1234, false), true);
  assert.equal(isOwnDump('certifried-studio.exe.1234.dmp', 'certifried-studio.exe', 1234, true), false, 'there before the run');
  assert.equal(isOwnDump('certifried-studio.exe.12345.dmp', 'certifried-studio.exe', 1234, false), false, 'another pid');
  assert.equal(isOwnDump('obs64.exe.1234.dmp', 'certifried-studio.exe', 1234, false), false, 'another exe');
});

test('judgeRun: a dump, a crash report, a non-zero code, a slow or hung exit each fail the run', () => {
  assert.deepEqual(judgeRun({ exitCode: 0, exitMs: 900, timedOut: false, newDump: null }), { pass: true, reasons: [] });
  assert.match(judgeRun({ exitCode: 0, exitMs: 900, timedOut: false, newDump: 'certifried-studio.exe.1.dmp' }).reasons.join(), /crash dump/);
  assert.match(judgeRun({ exitCode: 0, exitMs: 900, timedOut: false, newDump: null, newCrashReports: ['Crash 2026.txt'] }).reasons.join(), /crash report/);
  assert.match(judgeRun({ exitCode: 3221225477, exitMs: 900, timedOut: false, newDump: null }).reasons.join(), /exit code 3221225477 \(0xc0000005\)/);
  assert.match(judgeRun({ exitCode: -1073741819, exitMs: 900, timedOut: false, newDump: null }).reasons.join(), /0xc0000005/);
  assert.match(judgeRun({ exitCode: 0, exitMs: 20001, timedOut: false, newDump: null }).reasons.join(), /took 20\.0 s/);
  assert.equal(judgeRun({ exitCode: 0, exitMs: 20000, timedOut: false, newDump: null }).pass, true, 'the limit itself is fine');
  const hung = judgeRun({ exitCode: null, exitMs: null, timedOut: true, newDump: null });
  assert.equal(hung.pass, false);
  assert.deepEqual(hung.reasons, ['still running 20 s after the close request (ended by the test)']);
  assert.match(judgeRun({ exitCode: null, exitMs: null, timedOut: false, newDump: null, startError: 'websocket not reachable' }).reasons.join(), /did not start or load/);
});

test('summarize: passes only when every run passed', () => {
  const ok = (run, exitMs) => ({ run, pass: true, exitMs, timedOut: false });
  const s = summarize([ok(1, 800), ok(2, 1200), ok(3, 1000)]);
  assert.equal(s.pass, true);
  assert.match(s.line, /3\/3 clean exits; exit time median 1\.00 s, max 1\.20 s \(limit 20 s\); 0 failed$/);
  const f = summarize([ok(1, 800), { run: 2, pass: false, exitMs: null, timedOut: true }]);
  assert.equal(f.pass, false);
  assert.match(f.line, /1\/2 clean exits.*1 failed: runs 2$/);
  assert.equal(summarize([]).pass, false, 'no runs proves nothing');
});
