import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createHash, randomBytes } from 'node:crypto';
import {
  isHybridMp4Header, parseNetConnections, nonLoopback, checkLog, titleOk, parseAllowList, isNotReady, engineReadies, guardFactsCheck, parseProcessInfo,
  htmlTitle, dockCheck, secretHits, trayCheck, serverDocksCheck, vendorList, scanSecrets, localDocksCheck,
  shortcutCheck, linkCopyCheck, micTapCheck, soundCheck, parseProcessList, engineJobCheck,
  wsConfigReady, listenersCheck, wsPasswordCheck, refusalCheck,
  parseProcessPaths, isUnder, isLoopbackAddress, appListenersCheck, engineGoneCheck,
  guardDockCheck, guardLiveSafetyCheck, guardLatestCheck, guardFrontendCheck,
  guardElevationCheck, diagnosticsCheck, handoffCheck, moduleNoticeCheck, MODULE_NOTICE_SMOKE,
  veyraSourceCheck, portableUpdaterCheck, PORTABLE_UPDATER_LINE,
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
  const fromEngine = ['certifried-chat', 'certifried-activity', 'certifried-controls'];
  const good = { fromEngine, added: ['certifried-activity', 'certifried-chat'], memoryText: memory, cleared: [] };
  assert.deepEqual(serverDocksCheck(good), { pass: true, detail: "the engine's docks.set made certifried-activity, certifried-chat, certifried-controls; the test's certifried-activity, certifried-chat replaced them, remembered without addresses, then removed" });
  // Task 2.10b: the engine's own docks.set at start must have made its three docks
  assert.match(serverDocksCheck({ ...good, fromEngine: [] }).detail, /from the engine: none/);
  assert.match(serverDocksCheck({ ...good, fromEngine: ['certifried-chat', 'certifried-activity'] }).detail, /from the engine/);
  assert.match(serverDocksCheck({ ...good, added: fromEngine }).detail, /made: certifried-activity, certifried-chat, certifried-controls/);
  assert.match(serverDocksCheck({ ...good, added: ['certifried-chat'] }).detail, /made: certifried-chat/);
  assert.match(serverDocksCheck({ ...good, memoryText: memory.replace('"CertiFried Chat"}', '"CertiFried Chat","url":"https://x.test/stream/bot/dock/chat?key=sbk_x"}') }).detail, /docks\.json holds an address/);
  assert.match(serverDocksCheck({ ...good, memoryText: null }).detail, /no docks\.json/);
  assert.match(serverDocksCheck({ ...good, memoryText: '{"serverDocks":[]}' }).detail, /docks\.json does not list/);
  assert.match(serverDocksCheck({ ...good, cleared: ['certifried-chat'] }).detail, /still there after \[\]: certifried-chat/);
});

test('scanSecrets: tokens and dock keys of this run found by hash, in UTF-8 and UTF-16LE, also inside longer runs', () => {
  const sha = (s) => createHash('sha256').update(s, 'utf8').digest('hex');
  const token = randomBytes(32).toString('hex');                    // 64 hex, as studio-engine's tokens
  const key = `sbk_${randomBytes(16).toString('base64url')}`;       // a dock key, as the server makes them
  const odd = randomBytes(15).toString('base64url');                // any token-shaped run (20 characters)
  const hashes = new Set([token, key, odd].map(sha));
  const scan = (buf) => scanSecrets(buf, { hashes });
  assert.deepEqual(scan(Buffer.from('nothing here, 0123456789abcdef0123456789abcdef', 'latin1')), []);
  assert.deepEqual(scan(Buffer.from(`GET /auth?t=${token} HTTP/1.1`, 'latin1')), ['auth token', 'secret of this run']);
  assert.deepEqual(scan(Buffer.from(`xx${token}yy`, 'latin1')), ['secret of this run']);           // inside a longer run
  assert.deepEqual(scan(Buffer.from(`k=${key};`, 'utf16le')), ['secret of this run']);              // UTF-16LE
  assert.deepEqual(scan(Buffer.concat([Buffer.from([0]), Buffer.from(`k=${key};`, 'utf16le')])), ['secret of this run']); // odd offset
  assert.deepEqual(scan(Buffer.from(`ABC${key}xyz`, 'latin1')), ['secret of this run']);          // key run continues
  assert.deepEqual(scan(Buffer.from(` ${odd} `, 'latin1')), ['secret of this run']);
  assert.deepEqual(scanSecrets(Buffer.from('a sbk_fake here', 'latin1'), { raw: ['sbk_fake'] }), ['known test key']);
  assert.deepEqual(scan(Buffer.from('cookie cf_t_51234', 'latin1')), ['session cookie']);
});

test('localDocksCheck: the test\'s own dock pages loaded (chat) and denied (activity) with the made-up key', () => {
  const key = `sbk_${randomBytes(16).toString('base64url')}`;
  const docks = [{ name: 'certifried-chat', loaded: true, denied: false }, { name: 'certifried-activity', loaded: false, denied: true }];
  const requests = [`/stream/bot/dock/chat?key=${key}`, `/stream/bot/dock/activity?key=${key}`];
  assert.deepEqual(localDocksCheck({ started: true, docks, requests, key, cleared: [] }),
    { pass: true, detail: 'chat loaded, activity showed "Reconnect docks" for its denied key, then removed' });
  assert.match(localDocksCheck({ started: false, docks, requests, key, cleared: [] }).detail, /not started/);
  assert.match(localDocksCheck({ started: true, docks: [docks[1]], requests, key, cleared: [] }).detail, /chat did not load/);
  assert.match(localDocksCheck({ started: true, docks: [docks[0], { ...docks[1], denied: false }], requests, key, cleared: [] }).detail, /activity was not seen as denied/);
  assert.match(localDocksCheck({ started: true, docks, requests: [], key, cleared: [] }).detail, /never asked/);
  assert.match(localDocksCheck({ started: true, docks, requests, key, cleared: ['certifried-chat'] }).detail, /still there/);
});

test('shortcutCheck: shell.readShortcut gave back what the smoke test wrote into its .lnk', () => {
  const want = { target: 'C:\\Windows\\System32\\notepad.exe', args: '--smoke "two words"', cwd: 'C:\\Windows', description: 'CertiFried smoke', icon: 'C:\\Windows\\System32\\shell32.dll', iconIndex: 4 };
  const reply = { id: 'smoke', result: { ...want, target: 'C:\\WINDOWS\\system32\\notepad.exe' } };
  assert.deepEqual(shortcutCheck(reply, want), { pass: true, detail: 'target C:\\WINDOWS\\system32\\notepad.exe, args, cwd, description and icon as written' });
  assert.equal(shortcutCheck({ id: 'smoke', error: { code: 'failed', message: 'x' } }, want).pass, false);
  assert.match(shortcutCheck({ id: 'smoke', error: { code: 'failed', message: 'x' } }, want).detail, /failed/);
  assert.equal(shortcutCheck(null, want).pass, false);
  assert.equal(shortcutCheck({ result: { ...want, args: '' } }, want).pass, false);
  assert.equal(shortcutCheck({ result: { ...want, iconIndex: 0 } }, want).pass, false);
  assert.equal(shortcutCheck({ result: { ...want, target: 'C:\\other.exe' } }, want).pass, false);
});

test('linkCopyCheck: a second copy started with --cf-link exits 0 and Studio gets exactly one more link', () => {
  assert.deepEqual(linkCopyCheck({ exitCode: 0, before: 0, after: 1, ms: 900 }), { pass: true, detail: 'the second copy exited 0 after 900 ms; the link reached Studio' });
  assert.equal(linkCopyCheck({ exitCode: 0, before: 0, after: 0, ms: 900 }).pass, false);
  assert.equal(linkCopyCheck({ exitCode: 1, before: 0, after: 1, ms: 900 }).pass, false);
  assert.equal(linkCopyCheck({ exitCode: null, before: 0, after: 1, ms: 20000 }).pass, false);
  assert.equal(linkCopyCheck({ exitCode: 0, before: 1, after: 3, ms: 900 }).pass, false);
});

test('micTapCheck: every step passed and at least 10 frames reached the engine', () => {
  const steps = [{ name: 'on', ok: true, detail: 'on after 120 ms' }, { name: 'stop', ok: true, detail: 'off' }];
  assert.deepEqual(micTapCheck({ steps, frames: 40 }), { pass: true, detail: 'on: on after 120 ms; stop: off; 40 PCM frames' });
  assert.deepEqual(micTapCheck({ steps: [...steps, { name: 'rename', ok: false, detail: 'no source_missing' }], frames: 40 }),
    { pass: false, detail: 'rename: no source_missing' });
  assert.equal(micTapCheck({ steps, frames: 9 }).pass, false);
  assert.equal(micTapCheck({ steps, frames: undefined }).pass, false);
  assert.equal(micTapCheck({ steps: [], frames: 40 }).pass, false);
  assert.equal(micTapCheck({ steps: null, frames: 40 }).pass, false);
  assert.equal(micTapCheck({ steps: [{ name: 'x' }], frames: 40 }).pass, false); // ok missing is a failure
});

test('soundCheck: started then ended, or (no audio device) playback_error after the sound decoded; a missing one is unsupported', () => {
  const ev = (event, reason = '') => ({ event, id: 'x', reason });
  const missing = { events: [ev('sound.error', 'unsupported_or_missing_file')], ms: 30 };
  const played = { events: [ev('sound.started'), ev('sound.ended')], decoded: 1, ms: 1400 };
  assert.deepEqual(soundCheck({ played, missing }), { pass: true, detail: 'played: started, ended after 1400 ms; missing: unsupported_or_missing_file' });
  const ci = { events: [ev('sound.error', 'playback_error')], decoded: 1, ms: 200 };
  assert.deepEqual(soundCheck({ played: ci, missing }), { pass: true, detail: 'played: decoded, then playback_error (no audio device) after 200 ms; missing: unsupported_or_missing_file' });
  // playback_error before anything decoded proves nothing about fetch and decode
  assert.equal(soundCheck({ played: { ...ci, decoded: 0 }, missing }).pass, false);
  // a hang (no end), a second end, the wrong reason, or nothing at all
  assert.equal(soundCheck({ played: { events: [ev('sound.started')], decoded: 1 }, missing }).pass, false);
  assert.equal(soundCheck({ played: { events: [ev('sound.started'), ev('sound.ended'), ev('sound.ended')], decoded: 1 }, missing }).pass, false);
  assert.equal(soundCheck({ played: { events: [ev('sound.error', 'network_error')], decoded: 1 }, missing }).pass, false);
  assert.equal(soundCheck({ played: { events: [ev('sound.started'), ev('sound.error', 'playback_error')], decoded: 1 }, missing }).pass, true, 'an output that fails after starting still ends once');
  assert.equal(soundCheck({ played, missing: { events: [] } }).pass, false);
  assert.equal(soundCheck({ played, missing: { events: [ev('sound.error', 'network_error')] } }).pass, false);
  assert.equal(soundCheck({}).pass, false);
  assert.equal(soundCheck({ played: null, missing: null }).pass, false);
});

test('parseProcessList: Win32_Process rows as JSON (one object or an array); malformed rows left out', () => {
  assert.deepEqual(parseProcessList('{"ProcessId":5,"ParentProcessId":4,"Name":"input-helper.exe"}'), [{ ProcessId: 5, ParentProcessId: 4, Name: 'input-helper.exe' }]);
  assert.deepEqual(parseProcessList('[{"ProcessId":5,"ParentProcessId":4,"Name":"a.exe"},{"ProcessId":"x"},null,{"ProcessId":6,"ParentProcessId":4,"Name":"b.exe"}]').map((p) => p.ProcessId), [5, 6]);
  assert.deepEqual(parseProcessList(''), []);
  assert.deepEqual(parseProcessList('not json'), []);
});

test('engineJobCheck: every step, in order; the first failure is the detail', () => {
  const ok = (name) => ({ name, ok: true, detail: name });
  const all = ['helper', 'helper-in-job', 'launch', 'launch-not-in-job', 'restart', 'helper-gone', 'launch-alive'].map(ok);
  assert.equal(engineJobCheck({ steps: all }).pass, true);
  assert.deepEqual(engineJobCheck({ steps: [...all.slice(0, 1), { name: 'helper-in-job', ok: false, detail: 'inJob 0' }] }), { pass: false, detail: 'helper-in-job: inJob 0' });
  assert.equal(engineJobCheck({ steps: all.slice(0, 4) }).pass, false, 'stopped early');
  assert.equal(engineJobCheck({}).pass, false);
});

// Task 2.11
test('wsConfigReady: the bridge made a 24-character [A-Za-z0-9] password and turned the server and auth on', () => {
  const pw = 'Abcdefghijklmnop01234567';
  const ok = wsConfigReady(JSON.stringify({ server_password: pw, auth_required: true, server_enabled: true, server_port: 4455 }));
  assert.equal(ok.ok, true);
  assert.equal(ok.password, pw);
  assert.ok(!ok.detail.includes(pw), 'the detail never holds the password');
  for (const bad of [
    { server_password: '', auth_required: true, server_enabled: true },
    { server_password: 'short', auth_required: true, server_enabled: true },
    { server_password: 'Abcdefghijklmnop0123456_', auth_required: true, server_enabled: true },
    { server_password: pw, auth_required: false, server_enabled: true },
    { server_password: pw, auth_required: true, server_enabled: false },
    { server_password: pw, auth_required: 'true', server_enabled: true },
  ]) {
    const r = wsConfigReady(JSON.stringify(bad));
    assert.equal(r.ok, false, JSON.stringify(bad));
    assert.equal(r.password, undefined);
    assert.ok(!r.detail.includes(pw));
  }
  assert.equal(wsConfigReady('{"server_password": "half').ok, false);
  assert.equal(wsConfigReady('[1]').ok, false);
  assert.equal(wsConfigReady('').ok, false);
  assert.equal(wsConfigReady(null).ok, false);
});

test('listenersCheck: every listener of the app on 127.0.0.1, including the websocket port', () => {
  assert.equal(listenersCheck([{ LocalAddress: '127.0.0.1', LocalPort: 4455 }], 4455).pass, true);
  assert.equal(listenersCheck([{ LocalAddress: '127.0.0.1', LocalPort: 4455 }, { LocalAddress: '127.0.0.1', LocalPort: 50000 }], 4455).pass, true);
  for (const bad of [
    [],
    [{ LocalAddress: '0.0.0.0', LocalPort: 4455 }],
    [{ LocalAddress: '::', LocalPort: 4455 }],
    [{ LocalAddress: '::1', LocalPort: 4455 }],
    [{ LocalAddress: '127.0.0.1', LocalPort: 4455 }, { LocalAddress: '::', LocalPort: 4455 }],
    [{ LocalAddress: '127.0.0.1', LocalPort: 4455 }, { LocalAddress: '192.168.1.5', LocalPort: 9000 }],
    [{ LocalAddress: '127.0.0.1', LocalPort: 4456 }],
  ]) assert.equal(listenersCheck(bad, 4455).pass, false, JSON.stringify(bad));
  assert.match(listenersCheck([{ LocalAddress: '::', LocalPort: 4455 }], 4455).detail, /::.4455/);
  assert.equal(listenersCheck([], 4455).detail, 'no listener');
});

test('wsPasswordCheck: the generated password connects and a wrong one is refused', () => {
  const config = { ok: true, detail: 'password 24 alphanumerics' };
  assert.equal(wsPasswordCheck({ config, connected: true, wrongRefused: true }).pass, true);
  assert.equal(wsPasswordCheck({ config, connected: false, wrongRefused: true }).pass, false);
  assert.equal(wsPasswordCheck({ config, connected: true, wrongRefused: false }).pass, false);
  assert.equal(wsPasswordCheck({ config: { ok: false, detail: 'x' }, connected: true, wrongRefused: true }).pass, false);
  assert.equal(wsPasswordCheck({}).pass, false);
});

test('refusalCheck: the box titled exactly "CertiFried Studio", never the main window, exit 0, no app log', () => {
  const good = { titles: ['CertiFried Studio'], exitCode: 0, newLogs: 0, blocker: 'held', sentinel: { ran: true, before: 0, left: 0 } };
  assert.equal(refusalCheck(good).pass, true);
  assert.equal(refusalCheck({ ...good, titles: ['CertiFried Studio', 'CertiFried Studio 33.0.3-cf.41 - Profile: Smoke - Scenes: Smoke'] }).pass, false);
  assert.equal(refusalCheck({ ...good, titles: [] }).pass, false);
  assert.equal(refusalCheck({ ...good, titles: ['Already running'] }).pass, false);
  assert.equal(refusalCheck({ ...good, exitCode: null }).pass, false);
  assert.equal(refusalCheck({ ...good, exitCode: 1 }).pass, false);
  assert.equal(refusalCheck({ ...good, newLogs: 1 }).pass, false);
  assert.equal(refusalCheck({ ...good, blocker: null }).pass, false);
  assert.equal(refusalCheck({ ...good, sentinel: undefined }).pass, false);
  assert.equal(refusalCheck({ ...good, sentinel: { ran: false, before: 0, left: 0 } }).pass, false);
  assert.match(refusalCheck({ ...good, sentinel: { ran: true, before: 0, left: 1 } }).detail, /unclean shutdown/);
  assert.equal(refusalCheck({ ...good, sentinel: { ran: true, before: 1, left: 0 } }).pass, false);
  assert.equal(refusalCheck({}).pass, false);
});

test('parseProcessPaths: pid, parent, name and path (null when Windows hides it); malformed entries left out', () => {
  const json = JSON.stringify([
    { ProcessId: 10, ParentProcessId: 1, Name: 'node.exe', ExecutablePath: 'C:\\x\\studio-engine\\node.exe' },
    { ProcessId: 11, ParentProcessId: 1, Name: 'System', ExecutablePath: null },
    { ProcessId: 'x', ParentProcessId: 1, Name: 'bad' },
    null,
  ]);
  assert.deepEqual(parseProcessPaths(json), [
    { ProcessId: 10, ParentProcessId: 1, Name: 'node.exe', ExecutablePath: 'C:\\x\\studio-engine\\node.exe' },
    { ProcessId: 11, ParentProcessId: 1, Name: 'System', ExecutablePath: null },
  ]);
  assert.deepEqual(parseProcessPaths(JSON.stringify({ ProcessId: 5, ParentProcessId: 4, Name: 'a.exe', ExecutablePath: 'C:\\a.exe' })).length, 1);
  assert.deepEqual(parseProcessPaths(''), []);
  assert.deepEqual(parseProcessPaths('not json'), []);
});

test('isUnder: inside the folder, case-insensitive, either slash; not a sibling with the same prefix', () => {
  assert.equal(isUnder('C:\\Temp\\pkg\\studio-engine', 'C:\\Temp\\pkg\\studio-engine\\node.exe'), true);
  assert.equal(isUnder('C:\\Temp\\pkg\\studio-engine\\', 'c:/temp/PKG/studio-engine/app/src/input/input-helper.exe'), true);
  assert.equal(isUnder('C:\\Temp\\pkg\\studio-engine', 'C:\\Temp\\pkg\\studio-engine-old\\node.exe'), false);
  assert.equal(isUnder('C:\\Temp\\pkg\\studio-engine', 'C:\\Temp\\pkg\\studio-engine'), false);
  assert.equal(isUnder('C:\\Temp\\pkg\\studio-engine', null), false);
  assert.equal(isUnder('', 'C:\\x'), false);
});

test('isLoopbackAddress: 127.0.0.0/8 and ::1 only', () => {
  for (const a of ['127.0.0.1', '127.1.2.3', '::1']) assert.equal(isLoopbackAddress(a), true, a);
  for (const a of ['0.0.0.0', '::', '192.168.1.5', '10.0.0.1', '::ffff:127.0.0.1', '1127.0.0.1', '', null, undefined]) assert.equal(isLoopbackAddress(a), false, String(a));
});

test('appListenersCheck: every TCP listener of the app and of its studio-engine processes, in every sample, on 127.0.0.1 exactly', () => {
  const app = { pid: 100, name: 'certifried-studio.exe' };
  const node = { pid: 200, name: 'node.exe' };
  const good = [
    { when: 'dock', procs: [app, node], rows: [{ LocalAddress: '127.0.0.1', LocalPort: 4455, OwningProcess: 100 }, { LocalAddress: '127.0.0.1', LocalPort: 51000, OwningProcess: 200 }] },
    { when: 'end', procs: [app, { pid: 201, name: 'node.exe' }, { pid: 300, name: 'input-helper.exe' }], rows: [{ LocalAddress: '127.0.0.1', LocalPort: 52000, OwningProcess: 201 }] },
  ];
  const r = appListenersCheck(good);
  assert.equal(r.pass, true, r.detail);
  assert.match(r.detail, /3 TCP listeners in 2 samples/);
  const bad = structuredClone(good);
  bad[1].rows.push({ LocalAddress: '0.0.0.0', LocalPort: 43392, OwningProcess: 201 });
  const rb = appListenersCheck(bad);
  assert.equal(rb.pass, false);
  assert.match(rb.detail, /TCP node\.exe \(pid 201\) 0\.0\.0\.0:43392 \(end\)/);
  for (const addr of ['::', '::1', '127.0.0.2', '192.168.1.5']) {
    const x = structuredClone(good);
    x[0].rows.push({ LocalAddress: addr, LocalPort: 4455, OwningProcess: 100 });
    assert.equal(appListenersCheck(x).pass, false, addr);
  }
  // proves nothing without the engine's node.exe in some sample, or without any TCP listener
  assert.equal(appListenersCheck([{ when: 'x', procs: [app], rows: [{ LocalAddress: '127.0.0.1', LocalPort: 4455, OwningProcess: 100 }] }]).pass, false);
  assert.equal(appListenersCheck([{ when: 'x', procs: [app, node], rows: [] }]).pass, false);
  assert.equal(appListenersCheck([]).pass, false);
  assert.equal(appListenersCheck(undefined).pass, false);
  // a listener of a process that is not the app's (not in procs) is not judged here
  const other = structuredClone(good);
  other[0].rows.push({ LocalAddress: '0.0.0.0', LocalPort: 80, OwningProcess: 999 });
  assert.equal(appListenersCheck(other).pass, true);
});

test('appListenersCheck: UDP endpoints: a wildcard or LAN bind below 49152 fails; loopback, or an ephemeral client port, is fine', () => {
  const app = { pid: 100, name: 'certifried-studio.exe' };
  const node = { pid: 200, name: 'node.exe' };
  const tcp = [{ LocalAddress: '127.0.0.1', LocalPort: 4455, OwningProcess: 100 }];
  const sample = (udp) => [{ when: 'w', procs: [app, node], rows: tcp, udp }];
  assert.equal(appListenersCheck(sample([
    { LocalAddress: '127.0.0.1', LocalPort: 5000, OwningProcess: 200 },
    { LocalAddress: '::1', LocalPort: 5001, OwningProcess: 200 },
    { LocalAddress: '0.0.0.0', LocalPort: 49152, OwningProcess: 200 },
    { LocalAddress: '::', LocalPort: 61000, OwningProcess: 100 },
    { LocalAddress: '0.0.0.0', LocalPort: 5353, OwningProcess: 999 },
  ])).pass, true);
  assert.match(appListenersCheck(sample([{ LocalAddress: '127.0.0.1', LocalPort: 5000, OwningProcess: 200 }])).detail, /1 UDP/);
  for (const [addr, port] of [['0.0.0.0', 5353], ['::', 4002], ['192.168.1.5', 4002], ['0.0.0.0', 49151]]) {
    const r = appListenersCheck(sample([{ LocalAddress: addr, LocalPort: port, OwningProcess: 200 }]));
    assert.equal(r.pass, false, `${addr}:${port}`);
    assert.match(r.detail, /UDP node\.exe \(pid 200\)/);
  }
});

test('engineGoneCheck: no studio-engine process left within 10 s of a graceful exit; an engine must have been seen', () => {
  assert.equal(engineGoneCheck({ exited: true, seen: 3, left: [], ms: 1200 }).pass, true);
  assert.match(engineGoneCheck({ exited: true, seen: 3, left: [], ms: 1200 }).detail, /1\.2 s/);
  const left = engineGoneCheck({ exited: true, seen: 3, left: [{ ProcessId: 7, Name: 'node.exe' }], ms: 10000 });
  assert.equal(left.pass, false);
  assert.match(left.detail, /node\.exe pid 7/);
  assert.equal(engineGoneCheck({ exited: true, seen: 3, left: [], ms: 10001 }).pass, false);
  assert.equal(engineGoneCheck({ exited: false, seen: 3, left: [], ms: 0 }).pass, false);
  assert.equal(engineGoneCheck({ exited: true, seen: 0, left: [], ms: 0 }).pass, false);
  assert.equal(engineGoneCheck({}).pass, false);
});

test('guardFactsCheck: one facts line with a GPU name passes (WARP is vendor other)', () => {
  const log = [
    '18:01:02.003: [certifried-bridge] loaded 33.0.3-cf.90',
    '18:01:04.100: [performance-guard] facts gpu="Microsoft Basic Render Driver" vendor=other vramMB=0 cpuCores=2 cpuThreads=4 ramMB=16383 encoders=x264 tested=0/0 adapter=device probe_ms=3',
    '18:01:04.200: [performance-guard] windows checks: hags ok, game_mode ok',
  ].join('\r\n');
  const r = guardFactsCheck(log);
  assert.equal(r.pass, true, r.detail);
  assert.match(r.detail, /Microsoft Basic Render Driver/);
  assert.match(r.detail, /vendor other/);
});

test('guardFactsCheck: missing, duplicated, empty name or malformed lines fail', () => {
  assert.equal(guardFactsCheck('').pass, false);
  assert.equal(guardFactsCheck(null).pass, false);
  const line = '[performance-guard] facts gpu="NVIDIA GeForce RTX 5080" vendor=nvidia vramMB=15977 cpuCores=16 cpuThreads=32 ramMB=65000 encoders=nvenc_h264,x264 tested=1/1 adapter=device probe_ms=9';
  assert.equal(guardFactsCheck(line).pass, true);
  assert.equal(guardFactsCheck(`${line}\n${line}`).pass, false);
  assert.equal(guardFactsCheck(line.replace('"NVIDIA GeForce RTX 5080"', '""')).pass, false);
  assert.equal(guardFactsCheck(line.replace('"NVIDIA GeForce RTX 5080"', '"   "')).pass, false);
  assert.equal(guardFactsCheck(line.replace('vendor=nvidia', 'vendor=matrox')).pass, false);
  assert.equal(guardFactsCheck('[performance-guard] facts gpu=unquoted vendor=other').pass, false);
});

// Task 3.3: the guard's smoke vendor (certifried-guard-smoke): dock, live-safety and performance_guard_latest.
const guardFixes = (canApplyNotLiveSafe, buttons = {}) => [
  ['lower_bitrate_10', true], ['hide_optional_sources', true], ['browser_fps_cap', true],
  ['switch_encoder', false], ['lower_output_res', false], ['lower_fps', false],
].map(([id, liveSafe]) => ({ id, liveSafe, canApply: liveSafe ? true : canApplyNotLiveSafe, button: buttons[id] ?? 'hidden' }));
const recording = () => ({ dock: true, samples: 9, streaming: false, recording: true, busy: true, fixes: guardFixes(false) });
const stopped = () => ({ dock: true, samples: 14, streaming: false, recording: false, busy: false, fixes: guardFixes(true) });

test('guardDockCheck: the dock was added and has shown monitor samples', () => {
  assert.equal(guardDockCheck(stopped()).pass, true);
  assert.match(guardDockCheck(stopped()).detail, /14 monitor samples/);
  assert.equal(guardDockCheck({ ...stopped(), dock: false }).pass, false);
  assert.equal(guardDockCheck({ ...stopped(), samples: 2 }).pass, false);
  assert.equal(guardDockCheck({ ...stopped(), samples: 'many' }).pass, false);
  assert.equal(guardDockCheck(null).pass, false);
  assert.equal(guardDockCheck({ error: 'no vendor' }).pass, false);
});

test('guardLiveSafetyCheck: not-live fixes refused while recording, allowed after; live-safe ones allowed while recording', () => {
  const ok = guardLiveSafetyCheck({ during: recording(), after: stopped() });
  assert.equal(ok.pass, true, ok.detail);
  // switch_encoder allowed while recording: fail.
  const leak = recording();
  leak.fixes.find((f) => f.id === 'switch_encoder').canApply = true;
  assert.match(guardLiveSafetyCheck({ during: leak, after: stopped() }).detail, /switch_encoder/);
  // The dock offering it while recording: fail, even if canApply says no.
  const offered = { ...recording(), fixes: guardFixes(false, { lower_fps: 'apply' }) };
  assert.match(guardLiveSafetyCheck({ during: offered, after: stopped() }).detail, /offered lower_fps/);
  // "waiting" is the right state while recording.
  const waiting = { ...recording(), fixes: guardFixes(false, { switch_encoder: 'waiting' }) };
  assert.equal(guardLiveSafetyCheck({ during: waiting, after: stopped() }).pass, true);
  // The guard never saw the recording: fail (the check would prove nothing).
  assert.match(guardLiveSafetyCheck({ during: { ...recording(), recording: false }, after: stopped() }).detail, /did not see the recording/);
  // A live-safe fix refused while recording: fail.
  const refused = recording();
  refused.fixes.find((f) => f.id === 'browser_fps_cap').canApply = false;
  assert.match(guardLiveSafetyCheck({ during: refused, after: stopped() }).detail, /browser_fps_cap/);
  // Still refused after the stop (a constant false would pass the first half): fail.
  assert.match(guardLiveSafetyCheck({ during: recording(), after: { ...stopped(), fixes: guardFixes(false) } }).detail, /after the recording stopped/);
  assert.equal(guardLiveSafetyCheck({ during: recording(), after: { ...stopped(), busy: true } }).pass, false);
  // A missing fix entry: fail.
  assert.equal(guardLiveSafetyCheck({ during: { ...recording(), fixes: [] }, after: stopped() }).pass, false);
  assert.equal(guardLiveSafetyCheck({}).pass, false);
  assert.equal(guardLiveSafetyCheck().pass, false);
});

test('guardLatestCheck: performance_guard_latest returns {facts, findings[]} with PcFacts names (ruling R6)', () => {
  const facts = { gpuVendor: 'other', gpuName: 'Microsoft Basic Render Driver', vramMB: 0, cpuCores: 2, cpuThreads: 4, ramMB: 16383, encoders: ['x264'] };
  const finding = { id: 'render_lag', severity: 'warning', text: 'Frames are late.', fixIds: ['hide_optional_sources', 'lower_fps'] };
  const ok = guardLatestCheck({ found: true, json: JSON.stringify({ facts, findings: [finding] }) });
  assert.equal(ok.pass, true, ok.detail);
  assert.match(ok.detail, /Microsoft Basic Render Driver/);
  assert.equal(guardLatestCheck({ found: true, json: JSON.stringify({ facts, findings: [] }) }).pass, true);
  assert.match(guardLatestCheck({ found: false, json: '' }).detail, /not registered/);
  assert.match(guardLatestCheck({ found: true, json: '{oops' }).detail, /not JSON/);
  assert.match(guardLatestCheck({ found: true, json: JSON.stringify({ facts: null, findings: [] }) }).detail, /facts/);
  assert.equal(guardLatestCheck({ found: true, json: JSON.stringify({ facts }) }).pass, false);
  const { encoders, ...noEncoders } = facts;
  assert.match(guardLatestCheck({ found: true, json: JSON.stringify({ facts: noEncoders, findings: [] }) }).detail, /encoders/);
  assert.equal(guardLatestCheck({ found: true, json: JSON.stringify({ facts: { ...facts, gpuName: ' ' }, findings: [] }) }).pass, false);
  assert.equal(guardLatestCheck({ found: true, json: JSON.stringify({ facts: { ...facts, gpuVendor: 'acme' }, findings: [] }) }).pass, false);
  assert.equal(guardLatestCheck({ found: true, json: JSON.stringify({ facts, findings: [{ ...finding, severity: 'bad' }] }) }).pass, false);
  assert.equal(guardLatestCheck({ found: true, json: JSON.stringify({ facts, findings: [{ ...finding, fixIds: 'lower_fps' }] }) }).pass, false);
  assert.equal(guardLatestCheck(null).pass, false);
});

// Task 3.3 fix round 2 (review M3): rule G01's procs in the running app, through the guard's vendor.
test('guardFrontendCheck: while recording the frontend says busy and certifried_reset_outputs refuses; after the stop not busy', () => {
  const during = { done: true, found: true, frontendBusy: true, busyRule: true, resetAsked: true, resetFound: true, resetDone: false };
  const after = { done: true, found: true, frontendBusy: false, busyRule: false, resetAsked: false, resetFound: false, resetDone: false };
  const ok = guardFrontendCheck({ during, after });
  assert.equal(ok.pass, true, ok.detail);
  assert.match(guardFrontendCheck({ during: { ...during, resetDone: true }, after }).detail, /rebuilt the outputs while recording/);
  assert.match(guardFrontendCheck({ during: { ...during, frontendBusy: false }, after }).detail, /not busy while recording/);
  assert.match(guardFrontendCheck({ during: { ...during, busyRule: false }, after }).detail, /guard's rule/);
  assert.match(guardFrontendCheck({ during: { ...during, found: false }, after }).detail, /certifried_frontend_busy/);
  assert.match(guardFrontendCheck({ during: { ...during, resetFound: false }, after }).detail, /certifried_reset_outputs/);
  assert.match(guardFrontendCheck({ during: { ...during, done: false }, after }).detail, /did not answer/);
  // A constant "busy" fails the second half.
  assert.match(guardFrontendCheck({ during, after: { ...after, frontendBusy: true } }).detail, /after the recording stopped/);
  assert.equal(guardFrontendCheck({ during, after: { ...after, busyRule: true } }).pass, false);
  // The probe after the stop must not have asked for a rebuild.
  assert.equal(guardFrontendCheck({ during, after: { ...after, resetAsked: true } }).pass, false);
  assert.equal(guardFrontendCheck({}).pass, false);
  assert.equal(guardFrontendCheck().pass, false);
});


test('guardElevationCheck: Restart elevated only for a copy that is not elevated, after render lag, when the log says failed', () => {
  const base = { elevated: false, gpuPriority: 'failed', renderLagSeen: true, offer: true, thirdPartyPlugins: 0, crashFlagged: 0 };
  assert.equal(guardElevationCheck(base).pass, true);
  assert.equal(guardElevationCheck({ ...base, offer: false, renderLagSeen: false }).pass, true);
  assert.equal(guardElevationCheck({ ...base, elevated: true, gpuPriority: 'success', offer: false }).pass, true);
  assert.match(guardElevationCheck({ ...base, elevated: true, gpuPriority: 'success' }).detail, /already elevated/);
  assert.match(guardElevationCheck({ ...base, gpuPriority: 'absent' }).detail, /log says absent/);
  assert.match(guardElevationCheck({ ...base, renderLagSeen: false }).detail, /without frames late/);
  assert.match(guardElevationCheck({ ...base, gpuPriority: 'maybe' }).detail, /gpuPriority/);
  assert.equal(guardElevationCheck({ ...base, thirdPartyPlugins: -1 }).pass, false);
  assert.equal(guardElevationCheck(null).pass, false);
  // R42: elevated means the success line.
  assert.match(guardElevationCheck({ ...base, elevated: true, gpuPriority: 'failed', offer: false }).detail, /runs elevated but the log says failed/);
  assert.match(guardElevationCheck({ ...base, elevated: true, gpuPriority: 'absent', offer: false }).detail, /runs elevated but the log says absent/);
  // CI's first run: the app's own modules were listed as third-party (relative paths from libobs).
  const own = ['certifried-bridge.dll', 'obs-ffmpeg.dll'];
  assert.match(guardElevationCheck({ ...base, thirdPartyPlugins: 1, thirdParty: [{ file: 'Certifried-Bridge.dll' }] }, own).detail, /own modules listed as third-party: Certifried-Bridge\.dll/);
  assert.equal(guardElevationCheck({ ...base, thirdPartyPlugins: 1, thirdParty: [{ file: 'obs-ndi.dll' }] }, own).pass, true);
});

test('diagnosticsCheck: the fixed files and the planted crash report are in the zip, no planted secret is', () => {
  const secrets = [randomBytes(16).toString('hex'), randomBytes(16).toString('hex')];
  const entries = ['README.txt', 'system.txt', 'modules.txt', 'performance-guard.json', 'performance-guard.txt', 'veyra.txt',
    'logs/obs/2026-12-12 10-00-00.txt', 'crashes/Crash 2099-12-31 23-59-59.txt'].map((name) => ({ name }));
  const result = { ok: true, file: 'x.zip', error: '', entries };
  const args = { result, zipText: 'PK... smoke-marker [removed] ...', secrets, crashName: 'Crash 2099-12-31 23-59-59.txt', marker: 'smoke-marker' };
  const ok = diagnosticsCheck(args);
  assert.equal(ok.pass, true, ok.detail);
  assert.ok(!secrets.some((s) => ok.detail.includes(s)));
  const leak = diagnosticsCheck({ ...args, zipText: `PK smoke-marker ${secrets[1]}` });
  assert.match(leak.detail, /1 of 2 planted secrets/);
  assert.ok(!leak.detail.includes(secrets[1]), 'a secret is never printed');
  assert.match(diagnosticsCheck({ ...args, result: { ok: false, error: 'boom' } }).detail, /not made: boom/);
  assert.match(diagnosticsCheck({ ...args, result: { ...result, entries: entries.slice(1) } }).detail, /README\.txt missing/);
  assert.match(diagnosticsCheck({ ...args, result: { ...result, entries: entries.slice(0, 7) } }).detail, /crash report is missing/);
  // Final review m5: Veyra's state file is always in it.
  assert.match(diagnosticsCheck({ ...args, result: { ...result, entries: entries.filter((e) => e.name !== 'veyra.txt') } }).detail, /veyra\.txt missing/);
  assert.match(diagnosticsCheck({ ...args, zipText: 'PK nothing' }).detail, /text is not in the zip/);
});

test('handoffCheck: malformed lines start nothing; the hand-off copy waits, then starts without the already-running box', () => {
  const version = '33.0.3-cf.96';
  const title = `CertiFried Studio ${version} - Profile: Smoke - Scenes: Smoke`;
  const good = {
    malformed: [{ args: '--cf-wait-pid=12x', exitCode: 0, newLogs: 0 }, { args: '--cf-wait-pid=4 --startrecording', exitCode: 0, newLogs: 0 }],
    waited: { alive: true, newLogs: 0, title: '' }, firstExited: true, title, titles: [title], version,
  };
  assert.equal(handoffCheck(good).pass, true);
  assert.match(handoffCheck({ ...good, malformed: [{ args: 'x', exitCode: null, newLogs: 0 }] }).detail, /did not exit 0/);
  assert.match(handoffCheck({ ...good, malformed: [{ args: 'x', exitCode: 0, newLogs: 1 }] }).detail, /started the app/);
  assert.match(handoffCheck({ ...good, waited: { alive: false, newLogs: 0, title: '' } }).detail, /did not wait/);
  assert.match(handoffCheck({ ...good, waited: { alive: true, newLogs: 1, title: '' } }).detail, /started while the first/);
  assert.match(handoffCheck({ ...good, titles: ['Already running', title] }).detail, /already running/);
  assert.match(handoffCheck({ ...good, title: '' }).detail, /did not start after/);
  assert.match(handoffCheck({ ...good, firstExited: false }).detail, /did not close/);
});

test('moduleNoticeCheck: exactly one notice line, for the fixture scene and the turned-off module (Task 4.2)', () => {
  assert.equal(MODULE_NOTICE_SMOKE, "Scene 'Scene' uses CF Smoke Off, which is turned off. Turn it back on in Tools \u2192 Plugin Manager.");
  const line = `18:01:03.000: [performance-guard] module notice: ${MODULE_NOTICE_SMOKE}`;
  const ok = ['18:01:02.003: [certifried-bridge] loaded 33.0.3-cf.90', line].join('\r\n');
  assert.equal(moduleNoticeCheck(ok).pass, true, moduleNoticeCheck(ok).detail);
  assert.match(moduleNoticeCheck('nothing').detail, /no "\[performance-guard\] module notice" line/);
  assert.match(moduleNoticeCheck([line, line].join('\n')).detail, /2 notice lines, expected one/);
  const other = '18:01:03.000: [performance-guard] module notice: Scene \'Scene\' uses Other, which is turned off. Turn it back on in Tools \u2192 Plugin Manager.';
  assert.match(moduleNoticeCheck(other).detail, /unexpected notice/);
});

test('veyraSourceCheck: the header size, 60 frames, then the status frame with every handle released and no warning (Task 5.4)', () => {
  const running = { name: 'Veyra', width: 320, height: 180, framesCopied: 75, display: 'frame', verdict: 'ready', openObjects: 5 };
  const stopped = { name: 'Veyra', width: 320, height: 180, framesCopied: 80, display: 'status', verdict: 'producer-gone', openObjects: 0, text: 'Veyra stopped' };
  const log = '12:00:00.000: [veyra-source] smoke: vendor certifried-veyra-smoke registered (CF_SMOKE=1)\n12:00:01.000: other line';
  const ok = veyraSourceCheck({ running, stopped, log, width: 320, height: 180 });
  assert.equal(ok.pass, true, ok.detail);
  assert.match(veyraSourceCheck({ running: { ...running, width: 1920 }, stopped, log, width: 320, height: 180 }).detail, /size 1920x180/);
  assert.match(veyraSourceCheck({ running: { ...running, framesCopied: 59 }, stopped, log, width: 320, height: 180 }).detail, /59 frames/);
  assert.match(veyraSourceCheck({ running: { ...running, display: 'status' }, stopped, log, width: 320, height: 180 }).detail, /not showing frames/);
  assert.match(veyraSourceCheck({ running, stopped: { ...stopped, openObjects: 1 }, log, width: 320, height: 180 }).detail, /1 shared object/);
  assert.match(veyraSourceCheck({ running, stopped: { ...stopped, display: 'last-frame' }, log, width: 320, height: 180 }).detail, /status frame/);
  assert.match(veyraSourceCheck({ running, stopped: { ...stopped, text: '' }, log, width: 320, height: 180 }).detail, /no status text/);
  assert.match(veyraSourceCheck({ running: null, stopped, log, width: 320, height: 180 }).detail, /no source/);
  const bad = log + '\n12:00:02.000: [veyra-source] a control round failed';
  assert.match(veyraSourceCheck({ running, stopped, log: bad, width: 320, height: 180 }).detail, /a control round failed/);
});

test('portableUpdaterCheck: the portable copy says it never installs, and never downloads or starts Setup (final review I3)', () => {
  const start = `12:00:00.000: ${PORTABLE_UPDATER_LINE}`;
  const ok = ['12:00:00.000: [certifried-bridge] loaded 33.0.3-cf.130', start].join('\r\n');
  assert.equal(portableUpdaterCheck(ok).pass, true, portableUpdaterCheck(ok).detail);
  assert.match(portableUpdaterCheck('12:00:00.000: [certifried-bridge] loaded 33.0.3-cf.130').detail, /no "portable copy/);
  assert.match(portableUpdaterCheck(`${ok}\n12:00:09.000: [certifried-bridge] started installer CertiFried-Studio-33.0.3-cf.131-Setup.exe (pid 4)`).detail, /went on: .*started installer/);
  assert.match(portableUpdaterCheck(`${ok}\n12:00:09.000: [certifried-bridge] Downloading update 33.0.3-cf.131…`).detail, /Downloading update/);
});
