import { test } from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, mkdirSync, writeFileSync, readFileSync, existsSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';
import { prepareFixture, makePassword, SMOKE_MARKER } from './fixture.mjs';

const REAL_FIXTURE = join(dirname(fileURLToPath(import.meta.url)), '..', 'fixture');

function fakePackage() {
  const root = mkdtempSync(join(tmpdir(), 'cf-smoke-'));
  const pkg = join(root, 'package');
  mkdirSync(join(pkg, 'bin', '64bit'), { recursive: true });
  writeFileSync(join(pkg, 'certifried-manifest.json'), '{}');
  return { root, pkg };
}

test('makePassword: random, url-safe, long enough', () => {
  const a = makePassword(); const b = makePassword();
  assert.notEqual(a, b);
  assert.match(a, /^[A-Za-z0-9_-]{32,}$/);
});

test('prepareFixture with the real fixture', () => {
  const { root, pkg } = fakePackage();
  try {
    const r = prepareFixture({ packageDir: pkg, fixtureDir: REAL_FIXTURE, now: 1_800_000_000 });
    const cfg = join(pkg, 'config', 'certifried-studio-app');
    assert.equal(r.configRoot, cfg);
    assert.ok(existsSync(join(pkg, 'portable_mode.txt')));
    assert.equal(existsSync(join(pkg, 'config', 'obs-studio')), false);
    // Final review m9: the test copy's marker next to the exe, so the smoke vendors answer there only.
    assert.equal(SMOKE_MARKER, 'certifried-smoke-test.txt');
    assert.ok(existsSync(join(pkg, 'bin', '64bit', SMOKE_MARKER)));

    const ws = JSON.parse(readFileSync(join(cfg, 'plugin_config', 'obs-websocket', 'config.json'), 'utf8'));
    // Task 2.11: no password, auth and the server off; the bridge must turn them on and make a password.
    assert.equal(ws.server_password, '');
    assert.equal(ws.server_enabled, false);
    assert.equal(ws.server_port, 4455);
    assert.equal(ws.auth_required, false);
    assert.equal(ws.alerts_enabled, false);
    assert.equal(ws.first_load, false);

    const up = JSON.parse(readFileSync(join(cfg, 'plugin_config', 'certifried-bridge', 'updater.json'), 'utf8'));
    assert.deepEqual(up, { channel: 'stable', lastCheck: 1_800_000_000 });

    const user = readFileSync(join(cfg, 'user.ini'), 'utf8');
    assert.match(user, /^Profile=Smoke\r?$/m);
    assert.match(user, /^SceneCollection=Smoke\r?$/m);
    assert.match(user, /^FirstRun=true\r?$/m);

    const basic = readFileSync(join(cfg, 'basic', 'profiles', 'Smoke', 'basic.ini'), 'utf8');
    assert.match(basic, /^Name=Smoke\r?$/m);
    assert.match(basic, /^RecFormat2=hybrid_mp4\r?$/m);
    assert.match(basic, /^BaseCX=1280\r?$/m);
    assert.match(basic, /^OutputCY=720\r?$/m);
    assert.match(basic, /^FPSNum=30\r?$/m);
    assert.ok(!basic.includes('__REC__'), 'recording path placeholder replaced');
    assert.ok(basic.includes(join(cfg, 'recordings').replaceAll('\\', '/')));

    const sc = JSON.parse(readFileSync(join(cfg, 'basic', 'scenes', 'Smoke.json'), 'utf8'));
    assert.equal(sc.name, 'Smoke');
    assert.equal(sc.sources.filter((s) => s.id === 'color_source_v3').length, 1);
    assert.equal(sc.sources.filter((s) => s.id === 'scene').length, 1);
    assert.deepEqual(sc.scene_order, [{ name: 'Scene' }]);
  } finally { rmSync(root, { recursive: true, force: true }); }
});

test('prepareFixture: no placeholder survives in any copied file; password not in result or log output', () => {
  const { root, pkg } = fakePackage();
  try {
    const fx = join(root, 'fx');
    mkdirSync(join(fx, 'config', 'certifried-studio-app', 'plugin_config', 'obs-websocket'), { recursive: true });
    writeFileSync(join(fx, 'config', 'certifried-studio-app', 'plugin_config', 'obs-websocket', 'config.json'), '{"server_password":"__PW__"}');
    const r = prepareFixture({ packageDir: pkg, fixtureDir: fx, password: 'abc123', now: 5 });
    assert.ok(!JSON.stringify(r).includes('abc123'));
    const txt = readFileSync(join(pkg, 'config', 'certifried-studio-app', 'plugin_config', 'obs-websocket', 'config.json'), 'utf8');
    assert.equal(txt, '{"server_password":"abc123"}');
  } finally { rmSync(root, { recursive: true, force: true }); }
});

test('prepareFixture: refuses an existing config dir and a missing package bin', () => {
  const { root, pkg } = fakePackage();
  try {
    mkdirSync(join(pkg, 'config', 'certifried-studio-app'), { recursive: true });
    assert.throws(() => prepareFixture({ packageDir: pkg, fixtureDir: REAL_FIXTURE, password: 'x', now: 1 }), /already exists/);
    assert.throws(() => prepareFixture({ packageDir: join(root, 'nope'), fixtureDir: REAL_FIXTURE, password: 'x', now: 1 }), /not a package/);
    const fx = join(root, 'fx');
    mkdirSync(join(fx, 'config', 'certifried-studio-app'), { recursive: true });
    writeFileSync(join(fx, 'config', 'certifried-studio-app', 'a.json'), '{"p":"__PW__"}');
    rmSync(join(pkg, 'config'), { recursive: true, force: true });
    assert.throws(() => prepareFixture({ packageDir: pkg, fixtureDir: fx, password: '', now: 1 }), /password/);
  } finally { rmSync(root, { recursive: true, force: true }); }
});

test('prepareFixture: password with $ replacement patterns is inserted literally', () => {
  const { root, pkg } = fakePackage();
  try {
    const fx = join(root, 'fx');
    mkdirSync(join(fx, 'config', 'certifried-studio-app'), { recursive: true });
    writeFileSync(join(fx, 'config', 'certifried-studio-app', 'a.json'), '{"p":"__PW__"}');
    prepareFixture({ packageDir: pkg, fixtureDir: fx, password: "a$&b$1$$", now: 1 });
    assert.equal(readFileSync(join(pkg, 'config', 'certifried-studio-app', 'a.json'), 'utf8'), '{"p":"a$&b$1$$"}');
  } finally { rmSync(root, { recursive: true, force: true }); }
});
