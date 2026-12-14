// Rules S01-S07 (Task 5.4b) against the real upstream file of this tree (tag 33.0.3): frontend/components/OBSSourceLabel.cpp.
// OBS 33.0.3's "destroy" callback ran on libobs' destruction thread, emitted the label's signal there and disconnected
// the label's three connections from there, racing the UI thread that deletes the label at exit (the Task 5.4 crash:
// pthread_mutex_unlock on a freed signal handler). The rules:
//   S05-S07: the destroy callback no longer disconnects anything; ~OBSSourceLabel does it on the UI thread (upstream
//            obsproject/obs-studio da03f160e, not in any release yet: "frontend: Use vector for OBS source label signals").
//   S01-S04: the callbacks touch the label only through QMetaObject::invokeMethod with the label as the context object
//            (run on the label's thread; dropped by Qt when the label is deleted first). "destroy" is always queued.
// The behaviour is tested by certifried/plugins/frontend-tests (ctest certifried-source-label); this file pins the text.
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
const CPP = 'frontend/components/OBSSourceLabel.cpp';
const IDS = ['S01', 'S02', 'S03', 'S04', 'S05', 'S06', 'S07'];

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

function fixture(rs, text) {
  const root = mkdtempSync(join(tmpdir(), 'rebrand-s01-'));
  mkdirSync(join(root, dirname(CPP)), { recursive: true });
  writeFileSync(join(root, CPP), text ?? upstream(CPP));
  writeFileSync(join(root, 'rules.json'), JSON.stringify({ rules: rs }));
  return root;
}

function applied() {
  const root = fixture(IDS.map(rule));
  const res = run(root, '--apply');
  assert.equal(res.status, 0, res.stdout + res.stderr);
  return readFileSync(join(root, CPP), 'utf8').replace(/\r\n/g, '\n');
}

// The body of `void OBSSourceLabel::<name>(...)` up to its closing brace at column 0.
function body(text, name) {
  const start = text.indexOf(`void OBSSourceLabel::${name}(`);
  assert.notEqual(start, -1, `${name} is defined`);
  const end = text.indexOf('\n}\n', start);
  assert.notEqual(end, -1, `${name} ends`);
  return text.slice(start, end + 2);
}

test('S01-S07: one-line finds, each exactly once upstream, pending then applied (counts pinned)', () => {
  const rs = IDS.map(rule);
  for (const r of rs) {
    assert.equal(r.file, CPP, `${r.id}: patches ${CPP}`);
    assert.equal(r.count, 1, `${r.id}: count pinned to 1`);
    assert.ok(!r.find.includes('\n'), `${r.id}: a one-line find (the file is CRLF on Windows, LF elsewhere)`);
    assert.ok(!r.replace.includes('\r'), `${r.id}: no CR`);
    assert.equal(count(upstream(CPP), r.find), 1, `${r.id}: the upstream line is there exactly once`);
    assert.ok(r.replace.includes(`rule ${r.id}`), `${r.id}: the replacement names its rule`);
    assert.ok(typeof r.why === 'string' && r.why.length > 0, `${r.id}: has a why`);
  }
  const root = fixture(rs);
  const before = run(root, '--check');
  assert.equal(before.status, 0, before.stdout + before.stderr);
  for (const id of IDS) assert.match(before.stdout, new RegExp(`^${id} frontend/components/OBSSourceLabel\\.cpp pending$`, 'm'));
  assert.equal(run(root, '--apply').status, 0);
  const after = run(root, '--check');
  assert.equal(after.status, 0, after.stdout + after.stderr);
  for (const id of IDS) assert.match(after.stdout, new RegExp(`^${id} frontend/components/OBSSourceLabel\\.cpp applied$`, 'm'));
});

test('S05-S07: no callback disconnects anything; the label keeps its connections until ~OBSSourceLabel', () => {
  const text = applied();
  assert.equal(count(text, 'Disconnect('), 0, 'nothing in the file disconnects (OBSSignal does it in its destructor)');
  assert.match(text, /da03f160e/, 'cites the upstream commit');
  // The constructor still connects all three, with references (OBSSignal: signal_handler_connect_ref).
  for (const sig of ['rename', 'remove', 'destroy']) {
    assert.equal(count(text, `, "${sig}", &OBSSourceLabel::`), 1, `"${sig}" is connected once`);
  }
});

test('S01-S04: every callback reaches the label only through invokeMethod with the label as the context', () => {
  const text = applied();
  const callbacks = {
    obsSourceRenamed: 'Qt::AutoConnection',
    obsSourceRemoved: 'Qt::AutoConnection',
    obsSourceDestroyed: 'Qt::QueuedConnection',
  };
  for (const [name, type] of Object.entries(callbacks)) {
    const b = body(text, name);
    assert.equal(count(b, 'QMetaObject::invokeMethod('), 1, `${name}: one hand-off`);
    assert.match(b, /QMetaObject::invokeMethod\(\s*&label,/, `${name}: the label is the context (a call for a deleted label is dropped)`);
    assert.ok(b.includes(type), `${name}: ${type}`);
    // Outside the lambda the callback only takes the label's address and copies the calldata.
    const lambdaStart = b.indexOf('[');
    const outside = b.slice(0, lambdaStart);
    assert.doesNotMatch(outside, /label\.|label->|emit /, `${name}: nothing touches the label before the hand-off`);
    const captureEnd = b.indexOf(']()', lambdaStart);
    assert.notEqual(captureEnd, -1, `${name}: a lambda`);
    assert.match(b.slice(lambdaStart, captureEnd + 1), /^\[target = &label[,\]]/, `${name}: captures the label's address as target`);
    assert.doesNotMatch(b.slice(captureEnd), /\blabel\b/, `${name}: the lambda uses its own pointer, not the callback's reference`);
  }
  // rename copies the name: calldata's string is gone once the callback returns.
  assert.match(body(text, 'obsSourceRenamed'), /QString::fromUtf8\(name\)/);
  assert.doesNotMatch(body(text, 'obsSourceRenamed'), /\[[^\]]*&[a-z]*name/, 'the name is copied, never captured by reference');
});

test('S01-S07: an upstream change to any patched line fails the build loudly and writes nothing', () => {
  for (const id of IDS) {
    const r = rule(id);
    const changed = upstream(CPP).replace(r.find, r.find.replace('label', 'lbl'));
    const root = fixture(IDS.map(rule), changed);
    const res = run(root, '--apply');
    assert.equal(res.status, 2, `${id}: exit 2 on a mismatch`);
    assert.match(res.stdout, new RegExp(`^${id} frontend/components/OBSSourceLabel\\.cpp mismatch$`, 'm'));
    assert.match(res.stdout, /FAILED \(nothing written\)/);
    assert.equal(readFileSync(join(root, CPP), 'utf8'), changed, `${id}: nothing written`);
  }
});
