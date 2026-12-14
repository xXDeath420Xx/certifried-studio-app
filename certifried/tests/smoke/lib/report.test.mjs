import { test } from 'node:test';
import assert from 'node:assert/strict';
import { parseArgs, formatReport, attachCommand, smokeFileText } from './report.mjs';

test('parseArgs: package required', () => {
  assert.throws(() => parseArgs([]), /--package/);
  assert.deepEqual(parseArgs(['--package', 'out/package']), { packageDir: 'out/package', attachTo: null, veyraProducer: null });
});
test('parseArgs: --veyra-producer names the test producer exe (Task 5.4)', () => {
  assert.equal(parseArgs(['--package', 'p', '--veyra-producer', 'b/cf-veyra-test-producer.exe']).veyraProducer, 'b/cf-veyra-test-producer.exe');
  assert.throws(() => parseArgs(['--package', 'p', '--veyra-producer']), /--veyra-producer/);
});
test('parseArgs: attach-to-release and scratch', () => {
  const a = parseArgs(['--package', 'p', '--attach-to-release', 'v1.2.3', '--scratch']);
  assert.equal(a.attachTo, 'v1.2.3');
  assert.equal(a.packageDir, 'p');
});
test('parseArgs: rejects bad tag, unknown flag, missing values', () => {
  assert.throws(() => parseArgs(['--package', 'p', '--attach-to-release', '1.2.3']), /vX/);
  assert.throws(() => parseArgs(['--package', 'p', '--attach-to-release', 'v1; rm -rf']), /vX/);
  assert.throws(() => parseArgs(['--package', 'p', '--bogus']), /unknown/);
  assert.throws(() => parseArgs(['--package']), /--package/);
});

test('formatReport: lines and RESULT', () => {
  const r = formatReport([{ name: 'a', pass: true }, { name: 'b', pass: false, detail: 'why' }]);
  assert.deepEqual(r.lines, ['PASS a', 'FAIL b', 'RESULT FAIL']);
  assert.equal(r.ok, false);
  assert.match(r.details.join('\n'), /b: why/);
  assert.deepEqual(formatReport([{ name: 'a', pass: true }]).lines, ['PASS a', 'RESULT PASS']);
});
test('formatReport: an empty check list is a FAIL', () => {
  assert.equal(formatReport([]).ok, false);
});

test('attachCommand', () => {
  const c = attachCommand('v1.2.3', 'D:/tmp');
  assert.equal(c.file, 'D:/tmp/smoke-1.2.3.txt');
  assert.deepEqual(c.args, ['release', 'upload', 'v1.2.3', 'D:/tmp/smoke-1.2.3.txt', '--clobber', '-R', 'xXDeath420Xx/certifried-studio-app']);
});

test('smokeFileText: includes the lines, version and exe hash', () => {
  const t = smokeFileText(['PASS a', 'RESULT PASS'], { version: '33.0.3-cf.14', exeSha256: 'ab12' });
  assert.equal(t, 'PASS a\nRESULT PASS\nversion 33.0.3-cf.14\nsha256 certifried-studio.exe ab12\n');
});
