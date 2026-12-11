import { test } from 'node:test';
import assert from 'node:assert/strict';
import {
  isHybridMp4Header, parseNetConnections, nonLoopback, checkLog, titleOk, parseAllowList, isNotReady, engineReadies, parseProcessInfo,
  htmlTitle, dockCheck, secretHits, trayCheck, serverDocksCheck, vendorList,
} from './checks.mjs';

test('isHybridMp4Header: ftyp at bytes 4-7', () => {
  const ok = Buffer.concat([Buffer.from([0, 0, 0, 0x20]), Buffer.from('ftypisom'), Buffer.alloc(8)]);
  assert.equal(isHybridMp4Header(ok), true);
});
test('isHybridMp4Header: rejects mkv, short and non-buffers', () => {
  assert.equal(isHybridMp4Header(Buffer.from([0x1a, 0x45, 0xdf, 0xa3, 0, 0, 0, 0])), false);
  assert.equal(isHybridMp4Header(Buffer.from('ftyp')), false);
  assert.equal(isHybridMp4Header(Buffer.alloc(0)), false);
  assert.equal(isHybridMp4Header(null), false);
  assert.equal(isHybridMp4Header('xxxxftyp'), false);
});

test('parseNetConnections: empty output is no rows', () => {
  assert.deepEqual(parseNetConnections(''), []);
  assert.deepEqual(parseNetConnections('  \r\n'), []);
});
test('parseNetConnections: single object becomes one row', () => {
  const rows = parseNetConnections('{"RemoteAddress":"127.0.0.1","RemotePort":4455,"State":5}');
  assert.equal(rows.length, 1);
  assert.equal(rows[0].RemoteAddress, '127.0.0.1');
});
test('parseNetConnections: array and null', () => {
  assert.equal(parseNetConnections('[{"RemoteAddress":"::1"},{"RemoteAddress":"0.0.0.0"}]').length, 2);
  assert.deepEqual(parseNetConnections('null'), []);
});
test('parseNetConnections: garbage throws without echoing input', () => {
  assert.throws(() => parseNetConnections('secret-text{'), (e) => !/secret-text/.test(e.message));
});

test('nonLoopback: allows 127.0.0.1, ::1, 0.0.0.0, ::', () => {
  const rows = ['127.0.0.1', '::1', '0.0.0.0', '::'].map((RemoteAddress) => ({ RemoteAddress }));
  assert.deepEqual(nonLoopback(rows), []);
});
test('nonLoopback: flags everything else, including ::ffff mapped and 127.0.0.2', () => {
  const rows = [{ RemoteAddress: '140.82.112.3', RemotePort: 443 }, { RemoteAddress: '127.0.0.2' }, { RemoteAddress: '::ffff:1.2.3.4' }, { RemoteAddress: '127.0.0.1' }];
  assert.deepEqual(nonLoopback(rows).map((r) => r.RemoteAddress), ['140.82.112.3', '127.0.0.2', '::ffff:1.2.3.4']);
});
test('nonLoopback: row with no address is flagged', () => {
  assert.equal(nonLoopback([{ RemotePort: 1 }]).length, 1);
});

test('checkLog: bridge loaded and no failures', () => {
  const log = '12:00:00.000: [certifried-bridge] loaded 1.2.3\n12:00:01: ok\n';
  assert.deepEqual(checkLog(log, []), { bridgeLoaded: true, moduleFailures: [] });
});
test('checkLog: bridge missing', () => {
  assert.equal(checkLog('nothing\n', []).bridgeLoaded, false);
  assert.equal(checkLog('[certifried-bridge] loading\n', []).bridgeLoaded, false);
});
const FAIL1 = "12:00:00.100: Failed to load module file 'C:/pkg/obs-plugins/64bit/win-dshow.dll', module failed to open";
const FAIL2 = "12:00:00.200: Failed to load module file 'C:\\Program Files\\x y\\obs-plugins\\64bit\\obs-nvenc.dll' (unknown error)";
const FAIL3 = "12:00:00.300: Failed to load module file 'C:/pkg/obs-plugins/64bit/foo.dll', incompatible version";
const WARN1 = "12:00:00.050: Module 'C:/pkg/obs-plugins/64bit/win-dshow.dll' not loaded";
test('checkLog: reports real libobs module failures, honours allow list, handles CRLF', () => {
  const log = ['a', FAIL1, FAIL2, FAIL3, ''].join('\r\n');
  assert.equal(checkLog(log, []).moduleFailures.length, 3);
  const r2 = checkLog(log, ['obs-nvenc']);
  assert.equal(r2.moduleFailures.length, 2);
  assert.ok(r2.moduleFailures.every((l) => !/obs-nvenc/.test(l)));
  assert.equal(checkLog(log, ['obs-nvenc.dll', 'WIN-DSHOW', 'foo']).moduleFailures.length, 0);
});
test('checkLog: the "Module ... not loaded" warning counts and is allow-listable', () => {
  assert.equal(checkLog(WARN1, []).moduleFailures.length, 1);
  assert.equal(checkLog(WARN1, ['win-dshow']).moduleFailures.length, 0);
  assert.equal(checkLog([WARN1, FAIL1].join('\n'), ['win-dshow']).moduleFailures.length, 0);
});
test('checkLog: allow entry is not a substring match on another module', () => {
  const log = "Failed to load module file 'C:/p/obs-nvenc-extra.dll', module failed to open\n";
  assert.equal(checkLog(log, ['obs-nvenc']).moduleFailures.length, 1);
});
test('checkLog: an unparseable "Failed to load module" line is still reported', () => {
  assert.equal(checkLog('Failed to load module weird\n', ['weird']).moduleFailures.length, 1);
});

test('parseAllowList: comments and blanks ignored', () => {
  assert.deepEqual(parseAllowList('# reason\n\n obs-nvenc  # no GPU on runner\r\nwin-dshow.dll\n'), ['obs-nvenc', 'win-dshow.dll']);
  assert.deepEqual(parseAllowList(''), []);
});

test('titleOk', () => {
  assert.equal(titleOk('CertiFried Studio 0.1.0 - Profile: Smoke'), true);
  assert.equal(titleOk('OBS 33.0.3'), false);
  assert.equal(titleOk('CertiFried Studio'), false);
  assert.equal(titleOk(''), false);
  assert.equal(titleOk(undefined), false);
  // With the package version, the full cf version must be in the title.
  assert.equal(titleOk('CertiFried Studio 33.0.3-cf.32 - Profile: Smoke - Scenes: Smoke', '33.0.3-cf.32'), true);
  assert.equal(titleOk('CertiFried Studio 33.0.3 - Profile: Smoke - Scenes: Smoke', '33.0.3-cf.32'), false);
  assert.equal(titleOk('CertiFried Studio 33.0.3-cf.320 - Profile: Smoke', '33.0.3-cf.32'), false);
  assert.equal(titleOk('CertiFried Studio (Studio Mode) 33.0.3-cf.32 - Profile: Smoke', '33.0.3-cf.32'), false);
  // An unknown version (no manifest) only checks the product name.
  assert.equal(titleOk('CertiFried Studio 33.0.3 - Profile: Smoke', 'unknown'), true);
});

test('isNotReady: obs-websocket code 207 (OBS still loading) only', () => {
  assert.equal(isNotReady(new Error('GetVersion failed: code 207 (OBS is not ready to perform the request.)')), true);
  assert.equal(isNotReady(new Error('GetVersion failed: code 2070')), false);
  assert.equal(isNotReady(new Error('GetVersion failed: code 204')), false);
  assert.equal(isNotReady(new Error('request GetVersion timed out')), false);
  assert.equal(isNotReady(null), false);
});

test('engineReadies: the bridge\'s ready lines, in order, with pid and page port', () => {
  const log = [
    '12:00:00.001: [certifried-bridge] loaded 33.0.3-cf.41',
    '12:00:01.000: [certifried-bridge] studio-engine started (pid 4242)',
    '12:00:02.000: [certifried-bridge] studio-engine ready (pid 4242, page port 51234)',
    '12:00:03.000: [studio-engine] studio-engine ready (pid 1, page port 2)', // the engine's own text never counts
    '12:00:09.000: [certifried-bridge] studio-engine ready (pid 5151, page port 51300)\r',
  ].join('\n');
  assert.deepEqual(engineReadies(log), [{ pid: 4242, port: 51234 }, { pid: 5151, port: 51300 }]);
  assert.deepEqual(engineReadies(''), []);
  assert.deepEqual(engineReadies(null), []);
});

test('parseProcessInfo: Win32_Process Name and ParentProcessId as JSON', () => {
  assert.deepEqual(parseProcessInfo('{"Name":"node.exe","ParentProcessId":4321}'), { Name: 'node.exe', ParentProcessId: 4321 });
  assert.deepEqual(parseProcessInfo('[{"Name":"node.exe","ParentProcessId":1}]'), { Name: 'node.exe', ParentProcessId: 1 });
  assert.equal(parseProcessInfo(''), null);
  assert.equal(parseProcessInfo('not json'), null);
  assert.equal(parseProcessInfo('{"Name":"node.exe"}'), null);
  assert.equal(parseProcessInfo('null'), null);
});

test('htmlTitle: the <title> of a page, entities decoded, whitespace folded', () => {
  assert.equal(htmlTitle('<!doctype html><html><head><meta charset="utf-8">\n<title>CertiFried Studio</title></head>'), 'CertiFried Studio');
  assert.equal(htmlTitle('<TITLE lang="en">  A &amp; B\n  C </TITLE>'), 'A & B C');
  assert.equal(htmlTitle('<html><body>no title</body></html>'), null);
  assert.equal(htmlTitle(null), null);
});

test('dockCheck: dock there, page loaded with Studio\'s title, state:get ok', () => {
  const dock = { studioDock: true, visible: true, loaded: true, pageTitle: 'CertiFried Studio', status: '' };
  assert.deepEqual(dockCheck({ dock, probe: { done: true, result: { ok: true, state: true } }, expectedTitle: 'CertiFried Studio' }),
    { pass: true, detail: 'dock certifried-studio visible, title "CertiFried Studio", state:get ok' });
});

test('dockCheck: each way it can fail says why', () => {
  const ok = { studioDock: true, visible: true, loaded: true, pageTitle: 'CertiFried Studio', status: '' };
  const good = { done: true, result: { ok: true, state: true } };
  const run = (dock, probe = good, expectedTitle = 'CertiFried Studio') => dockCheck({ dock, probe, expectedTitle });
  assert.equal(run(null).pass, false);
  assert.match(run({ studioDock: false }).detail, /no dock certifried-studio/);
  assert.match(run({ ...ok, loaded: false, status: 'Studio is starting…' }).detail, /page not loaded.*Studio is starting…/);
  assert.match(run({ ...ok, pageTitle: 'Other' }).detail, /title "Other".*expected "CertiFried Studio"/);
  assert.match(run({ ...ok, pageTitle: '', browser: true, urlEvents: 2, titleEvents: 0 }).detail, /\[visible=true browser=true navigations=2 titles=0\]$/);
  assert.match(run(ok, good, null).detail, /no <title>/);
  assert.match(run(ok, { done: false }).detail, /state:get did not answer/);
  assert.match(run(ok, { done: true, result: { ok: false, error: 'disconnected' } }).detail, /state:get failed: disconnected/);
  assert.match(run(ok, { done: true, result: { ok: true, state: false } }).detail, /state:get failed/);
  assert.equal(run(ok, null).pass, false);
});

test('secretHits: a Studio /auth token or a session cookie name in a file', () => {
  const tok = 'a'.repeat(64);
  assert.deepEqual(secretHits(''), []);
  assert.deepEqual(secretHits('GET /index.html 200; session cf_ (no port)'), []);
  assert.deepEqual(secretHits(`http://127.0.0.1:51234/auth?t=${tok}`), ['auth token']);
  assert.deepEqual(secretHits(Buffer.from(`xx\u0000/auth?t=${tok.toUpperCase()}\u0000`, 'latin1').toString('latin1')), ['auth token']);
  assert.deepEqual(secretHits('cookie cf_t_51234=deadbeef'), ['session cookie']);
  assert.deepEqual(secretHits(`/auth?t=${tok} cf_t_1`), ['auth token', 'session cookie']);
  // a shorter value after t= is not the engine's token
  assert.deepEqual(secretHits('auth?t=abc'), []);
});

test('trayCheck: Studio\'s items in the app\'s menu, without Studio\'s Quit', () => {
  const labels = ['Open CertiFried Studio', 'CertiFried: Not connected · OBS: Connected', 'Stop all sounds', 'Reconnect', 'Updates: up to date', 'Check for updates'];
  assert.deepEqual(trayCheck({ trayLabels: labels, trayPlace: 'tray' }), { pass: true, detail: '6 items in the tray menu, no Quit' });
  assert.equal(trayCheck({ trayLabels: labels, trayPlace: 'tools' }).pass, true);
  // as the vendor sends them: [{label}]
  assert.equal(trayCheck({ trayLabels: labels.map((label) => ({ label })), trayPlace: 'tray' }).pass, true);
  assert.deepEqual(vendorList([{ name: 'a' }, 'b', { x: 1 }, null], 'name'), ['a', 'b']);
  assert.deepEqual(vendorList(undefined, 'name'), []);
  assert.match(trayCheck({ trayLabels: [...labels, 'Quit'], trayPlace: 'tray' }).detail, /Quit is shown/);
  assert.match(trayCheck({ trayLabels: ['Stop all sounds'], trayPlace: 'tray' }).detail, /no "Open CertiFried Studio"/);
  assert.match(trayCheck({ trayLabels: [], trayPlace: '' }).detail, /no tray items/);
  assert.equal(trayCheck(null).pass, false);
});

test('serverDocksCheck: a docks.set makes certifried-<id> docks, remembered by id and title only; [] removes them', () => {
  const memory = JSON.stringify({ version: 1, studioPlaced: true, serverDocks: [{ id: 'activity', title: 'CertiFried Activity' }, { id: 'chat', title: 'CertiFried Chat' }] });
  const good = { added: ['certifried-activity', 'certifried-chat'], memoryText: memory, cleared: [] };
  assert.deepEqual(serverDocksCheck(good), { pass: true, detail: 'certifried-activity, certifried-chat made, remembered without addresses, then removed' });
  assert.match(serverDocksCheck({ ...good, added: ['certifried-chat'] }).detail, /made: certifried-chat/);
  assert.match(serverDocksCheck({ ...good, memoryText: memory.replace('"CertiFried Chat"}', '"CertiFried Chat","url":"https://x.test/stream/bot/dock/chat?key=sbk_x"}') }).detail, /docks\.json holds an address/);
  assert.match(serverDocksCheck({ ...good, memoryText: null }).detail, /no docks\.json/);
  assert.match(serverDocksCheck({ ...good, memoryText: '{"serverDocks":[]}' }).detail, /docks\.json does not list/);
  assert.match(serverDocksCheck({ ...good, cleared: ['certifried-chat'] }).detail, /still there after \[\]: certifried-chat/);
});
