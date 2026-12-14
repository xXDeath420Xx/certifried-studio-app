// Pure helpers for the smoke test. No I/O so every one can be unit tested with fixtures.
import { createHash } from 'node:crypto';

// Hybrid MP4 (and plain MP4) starts with a box: 4-byte size, then 'ftyp'.
export function isHybridMp4Header(buf) {
  if (!Buffer.isBuffer(buf) || buf.length < 8) return false;
  return buf.subarray(4, 8).toString('latin1') === 'ftyp';
}

// Input is the output of:
//   Get-NetTCPConnection -OwningProcess <pid> | Select-Object RemoteAddress,RemotePort,State | ConvertTo-Json -Compress
// ConvertTo-Json emits a bare object for one row, an array for several, and nothing for none.
export function parseNetConnections(json) {
  const text = String(json ?? '').trim();
  if (text === '') return [];
  let v;
  try { v = JSON.parse(text); } catch { throw new Error('could not parse Get-NetTCPConnection output'); }
  if (v === null) return [];
  return Array.isArray(v) ? v : [v];
}

const LOOPBACK = new Set(['127.0.0.1', '::1', '0.0.0.0', '::']);

export function nonLoopback(rows) {
  return rows.filter((r) => !LOOPBACK.has(r?.RemoteAddress));
}

// One module name per line, '#' starts a comment.
export function parseAllowList(text) {
  return String(text ?? '')
    .split(/\r?\n/)
    .map((l) => l.replace(/#.*$/, '').trim())
    .filter(Boolean);
}

const normModule = (s) => s.toLowerCase().replace(/\.dll$/, '');

// Real libobs formats (libobs/obs-module.c:531-542 and :164):
//   Failed to load module file '<full path>', <reason>      /      Failed to load module file '<full path>' (unknown error)
//   Module '<full path>' not loaded                          (LOG_WARNING from os_dlopen failure)
const FAIL_RE = /Failed to load module file '(.+)'(?:,| \()/;
const NOT_LOADED_RE = /Module '(.+)' not loaded/;

function moduleName(line) {
  const m = line.match(FAIL_RE) || line.match(NOT_LOADED_RE);
  return m ? normModule(m[1].split(/[\\/]/).pop()) : null;
}

export function checkLog(text, allowedFailures = []) {
  const allowed = new Set(allowedFailures.map(normModule));
  const lines = String(text ?? '').split(/\r?\n/);
  const bridgeLoaded = lines.some((l) => l.includes('[certifried-bridge] loaded '));
  const moduleFailures = [];
  for (const line of lines) {
    if (!line.includes('Failed to load module') && !NOT_LOADED_RE.test(line)) continue;
    const name = moduleName(line);
    if (name && allowed.has(name)) continue;
    moduleFailures.push(line.trim());
  }
  return { bridgeLoaded, moduleFailures };
}

// Task 3.2: the performance guard's start-up facts line (performance-guard src/core/probe-rules.cpp formatFactsLine):
//   [performance-guard] facts gpu="<name>" vendor=<nvidia|amd|intel|other> vramMB=<n> ... encoders=<ids> tested=<t> ...
// Exactly one per run, with a GPU name (CI's runner renders on WARP: vendor other, which is fine).
const GUARD_FACTS_RE = /\[performance-guard\] facts gpu="([^"]*)" vendor=(nvidia|amd|intel|other) vramMB=(\d+) .*encoders=(\S+) tested=(\S+)/;

export function guardFactsCheck(text) {
  const lines = String(text ?? '').split(/\r?\n/).filter((l) => l.includes('[performance-guard] facts '));
  if (lines.length === 0) return { pass: false, detail: 'no "[performance-guard] facts" line in the log' };
  if (lines.length > 1) return { pass: false, detail: `${lines.length} facts lines, expected one` };
  const m = lines[0].match(GUARD_FACTS_RE);
  if (!m) return { pass: false, detail: `facts line not in the expected shape: ${lines[0].trim().slice(0, 200)}` };
  if (m[1].trim() === '') return { pass: false, detail: 'facts line has an empty GPU name' };
  return { pass: true, detail: `gpu "${m[1]}" vendor ${m[2]} vram ${m[3]} MB encoders ${m[4]} tested ${m[5]}` };
}

// With a known <x.y.z>-cf.<n> version, the title must show it in full (plan Task 11 step 1, rule R14):
// "CertiFried Studio 33.0.3-cf.32 - Profile: ...". OBS's own version string would be only "33.0.3".
export function titleOk(title, version) {
  if (typeof title !== 'string' || !title.startsWith('CertiFried Studio ')) return false;
  if (typeof version === 'string' && /^\d+\.\d+\.\d+-cf\.\d+$/.test(version)) {
    return title.startsWith(`CertiFried Studio ${version} - `);
  }
  return true;
}

// obs-websocket answers requests with code 207 (NotReady) while OBS is still loading, even after it accepts connections.
export function isNotReady(err) {
  return /failed: code 207(\D|$)/.test(err?.message ?? '');
}

// The bridge's "studio-engine ready" lines in the app log (Task 2.6, engine/supervisor.cpp), in order. A restarted
// engine adds a line with a new pid.
const ENGINE_READY_RE = /\[certifried-bridge\] studio-engine ready \(pid (\d+), page port (\d+)\)/;

export function engineReadies(text) {
  const out = [];
  for (const line of String(text ?? '').split(/\r?\n/)) {
    const m = line.match(ENGINE_READY_RE);
    if (m) out.push({ pid: Number(m[1]), port: Number(m[2]) });
  }
  return out;
}

// One process from: Get-CimInstance Win32_Process -Filter "ProcessId=N" | Select-Object Name,ParentProcessId |
// ConvertTo-Json -Compress. Null when there is none or it is malformed.
export function parseProcessInfo(json) {
  let v;
  try { v = JSON.parse(String(json ?? '').trim()); } catch { return null; }
  if (Array.isArray(v)) v = v[0];
  if (!v || typeof v.Name !== 'string' || !Number.isInteger(v.ParentProcessId)) return null;
  return { Name: v.Name, ParentProcessId: v.ParentProcessId };
}

// The <title> of an HTML page (Studio's renderer index.html), with &amp; &lt; &gt; &quot; &#39; decoded and
// whitespace folded. Null when there is none.
export function htmlTitle(html) {
  const m = String(html ?? '').match(/<title[^>]*>([\s\S]*?)<\/title>/i);
  if (!m) return null;
  const decoded = m[1].replace(/&(amp|lt|gt|quot|#39);/g, (_, e) => ({ amp: '&', lt: '<', gt: '>', quot: '"', '#39': "'" })[e]);
  return decoded.replace(/\s+/g, ' ').trim();
}

// Task 2.7: the Studio dock check, from the smoke vendor's answers (bridge src/smoke/smoke-vendor.hpp):
//   dock   {studioDock, visible, loaded, pageTitle, status}   probe  {done, result: {ok, state} | {ok:false, error}}
// Passes when the dock exists, its page loaded with Studio's own <title>, and window.studio.call('state:get') in the
// dock answered ok with a state.
export function dockCheck({ dock, probe, expectedTitle }) {
  const diag = dock ? ` [visible=${!!dock.visible} browser=${!!dock.browser} navigations=${dock.urlEvents ?? '?'} titles=${dock.titleEvents ?? '?'}]` : '';
  const fail = (detail) => ({ pass: false, detail: `${detail}${diag}` });
  if (!dock || !dock.studioDock) return fail('no dock certifried-studio');
  if (!dock.loaded) return fail(`page not loaded (visible=${!!dock.visible}, showing "${dock.status ?? ''}")`);
  if (!expectedTitle) return fail('no <title> in the packaged index.html to compare with');
  if (dock.pageTitle !== expectedTitle) return fail(`title "${dock.pageTitle}", expected "${expectedTitle}"`);
  if (!probe || !probe.done) return fail('state:get did not answer in the dock');
  const r = probe.result ?? {};
  if (r.ok !== true || r.state !== true) return fail(`state:get failed: ${r.error ?? JSON.stringify(r)}`);
  return { pass: true, detail: `dock certifried-studio ${dock.visible ? 'visible' : 'hidden'}, title "${dock.pageTitle}", state:get ok` };
}

// Task 2.7: things that must never be written to disk, found in a file's text (read as latin1): studio-engine's
// /auth?t=<64 hex> (Chromium keeps visited addresses in History, Top Sites and ukm_db, so the token must never be in
// one) and the dock's session cookie cf_t_<port> (the docks' browser storage is in memory only). scanSecrets also
// looks for this run's tokens and dock keys by hash.
export function secretHits(text) {
  const s = String(text ?? '');
  const hits = [];
  if (/auth\?t=[0-9a-f]{64}/i.test(s)) hits.push('auth token');
  if (/cf_t_\d{1,5}/.test(s)) hits.push('session cookie');
  return hits;
}

// The smoke vendor's lists come as [{label}] / [{name}] (obs_data keeps arrays of objects only); plain strings too.
export function vendorList(list, key) {
  return Array.isArray(list) ? list.map((x) => (typeof x === 'string' ? x : x?.[key])).filter((x) => typeof x === 'string') : [];
}

// Task 2.7: Studio's tray items (tray.set at engine start) in the app's tray menu or Tools menu, without Quit (R9).
export function trayCheck(dock) {
  const labels = vendorList(dock?.trayLabels, 'label');
  const fail = (detail) => ({ pass: false, detail });
  if (!labels.length) return fail(`no tray items (place "${dock?.trayPlace ?? ''}")`);
  if (labels.some((l) => String(l).trim() === 'Quit')) return fail('Studio\'s Quit is shown (ruling R9: the app\'s own Exit quits)');
  if (!labels.includes('Open CertiFried Studio')) return fail(`no "Open CertiFried Studio" among ${JSON.stringify(labels)}`);
  if (!['tray', 'tools'].includes(dock.trayPlace)) return fail(`the submenu is nowhere (place "${dock.trayPlace}")`);
  return { pass: true, detail: `${labels.length} items in the ${dock.trayPlace === 'tray' ? 'tray menu' : 'Tools menu'}, no Quit` };
}

// Task 2.7: the bridge's docks.set handler, driven by the smoke vendor's fixed list (activity, chat). `added`: the
// server dock object names after it, `memoryText`: plugin_config/certifried-bridge/docks.json then, `cleared`: the
// names after docks.set [].
export function serverDocksCheck({ fromEngine, added, memoryText, cleared }) {
  const want = ['certifried-activity', 'certifried-chat'];
  const fail = (detail) => ({ pass: false, detail });
  // Task 2.10b: the engine's own docks.set at start (its three docks, no addresses yet: Studio is not paired here)
  const engineDocks = ['certifried-activity', 'certifried-chat', 'certifried-controls'];
  const fe = [...(fromEngine ?? [])].sort();
  if (JSON.stringify(fe) !== JSON.stringify(engineDocks)) return fail(`from the engine: ${fe.join(', ') || 'none'} (expected ${engineDocks.join(', ')})`);
  const got = [...(added ?? [])].sort();
  if (JSON.stringify(got) !== JSON.stringify(want)) return fail(`made: ${got.join(', ') || 'none'} (expected ${want.join(', ')})`);
  if (memoryText == null) return fail('no docks.json');
  if (/https?:|sbk_|stream\/bot\/dock/.test(memoryText)) return fail('docks.json holds an address (dock key)');
  let ids = [];
  try { ids = (JSON.parse(memoryText).serverDocks ?? []).map((d) => d.id).sort(); } catch { /* listed as missing below */ }
  if (JSON.stringify(ids) !== JSON.stringify(['activity', 'chat'])) return fail(`docks.json does not list activity and chat (${JSON.stringify(ids)})`);
  if ((cleared ?? []).length) return fail(`still there after []: ${cleared.join(', ')}`);
  return { pass: true, detail: `the engine's docks.set made ${engineDocks.join(', ')}; the test's ${want.join(', ')} replaced them, remembered without addresses, then removed` };
}

// Task 2.7 fix round 1: secrets found in one file's bytes. hashes: SHA-256 (hex, of the UTF-8 text) of every
// studio-engine token and dock key the bridge saw this run (smoke vendor "secrets"); raw: made-up test keys, matched
// as they are. The bytes are read as Latin-1 and as UTF-16LE (both byte alignments). Candidates: every token-shaped run
// [A-Za-z0-9_-]{16,256}, every 64-hex window inside a run (studio-engine tokens), and every "sbk_" key prefix of 5 to
// 68 characters inside a run (dock keys), so a secret is found also when other letters touch it.
export function scanSecrets(buf, { hashes = new Set(), raw = [] } = {}) {
  const labels = new Set();
  const texts = [buf.toString('latin1'), buf.toString('utf16le')];
  if (buf.length > 1) texts.push(buf.subarray(1).toString('utf16le'));
  const sha = (s) => createHash('sha256').update(s, 'utf8').digest('hex');
  for (const text of texts) {
    for (const hit of secretHits(text)) labels.add(hit);
    for (const r of raw) if (r && text.includes(r)) labels.add('known test key');
    if (!hashes.size) continue;
    for (const m of text.matchAll(/[A-Za-z0-9_-]{16,}/g)) {
      const run = m[0];
      const candidates = [];
      if (run.length <= 256) candidates.push(run);
      if (run.length <= 4096) {
        for (const h of run.matchAll(/(?=([0-9a-f]{64}))/g)) candidates.push(h[1]);
      }
      for (let at = run.indexOf('sbk_'); at !== -1; at = run.indexOf('sbk_', at + 1)) {
        for (let len = 5; len <= 68 && at + len <= run.length; len++) candidates.push(run.slice(at, at + len));
      }
      if (candidates.some((c) => hashes.has(sha(c)))) labels.add('secret of this run');
    }
  }
  const order = ['auth token', 'session cookie', 'known test key', 'secret of this run'];
  return order.filter((l) => labels.has(l));
}

// Task 2.7 fix round 1: the server docks with the test's own local dock pages (smoke vendor docks-set-local): chat's
// page loaded, activity's page is the server's "denied" page (the dock offers "Reconnect docks"), the pages were asked
// for with the made-up key, and docks.set [] removed them again.
export function localDocksCheck({ started, docks, requests, key, cleared }) {
  const fail = (detail) => ({ pass: false, detail });
  if (!started) return fail('docks-set-local not started');
  const byName = Object.fromEntries((docks ?? []).map((d) => [d.name, d]));
  if (!byName['certifried-chat']?.loaded) return fail('chat did not load its page');
  if (!byName['certifried-activity']?.denied) return fail('activity was not seen as denied');
  if (!(requests ?? []).some((r) => r.includes(`key=${key}`))) return fail('the local dock pages were never asked for');
  if ((cleared ?? []).length) return fail(`still there after []: ${cleared.join(', ')}`);
  return { pass: true, detail: 'chat loaded, activity showed "Reconnect docks" for its denied key, then removed' };
}

// Task 2.8: the bridge's shell.readShortcut (smoke vendor read-shortcut) on a .lnk the smoke test wrote. `reply` is the
// whole reply message ({id, result} or {id, error}); `want` is what was written. Windows may report the target in
// another case (C:\WINDOWS\system32), so paths compare without case.
export function shortcutCheck(reply, want) {
  const fail = (detail) => ({ pass: false, detail });
  if (!reply || typeof reply !== 'object') return fail('no answer from shell.readShortcut');
  if (reply.error) return fail(`shell.readShortcut failed: ${reply.error.code} ${reply.error.message ?? ''}`.trim());
  const r = reply.result ?? {};
  const same = (a, b) => String(a ?? '').toLowerCase() === String(b ?? '').toLowerCase();
  if (!same(r.target, want.target)) return fail(`target "${r.target}" (wrote "${want.target}")`);
  if (r.args !== want.args) return fail(`args "${r.args}" (wrote "${want.args}")`);
  if (!same(r.cwd, want.cwd)) return fail(`cwd "${r.cwd}" (wrote "${want.cwd}")`);
  if (r.description !== want.description) return fail(`description "${r.description}" (wrote "${want.description}")`);
  if (!same(r.icon, want.icon) || r.iconIndex !== want.iconIndex) return fail(`icon "${r.icon}",${r.iconIndex} (wrote "${want.icon}",${want.iconIndex})`);
  return { pass: true, detail: `target ${r.target}, args, cwd, description and icon as written` };
}

// Task 2.8, rule D01: a second copy started as the link handler ("<exe>" --cf-link <url>) while the app runs exits 0
// at once (no "already running" box), and the bridge hands Studio exactly one more link (smoke vendor links).
export function linkCopyCheck({ exitCode, before, after, ms }) {
  if (exitCode !== 0) return { pass: false, detail: `the second copy ${exitCode === null ? 'was still running' : `exited ${exitCode}`} after ${ms} ms` };
  if (after !== before + 1) return { pass: false, detail: `links handed to Studio went ${before} -> ${after} (want +1)` };
  return { pass: true, detail: `the second copy exited 0 after ${ms} ms; the link reached Studio` };
}

// Task 2.9: the mic tap, step by step (smoke.mjs micTapSmoke): each step is {name, ok, detail}. Passes when every step
// passed and at least 10 PCM frames reached the link; the detail names the first step that failed.
export function micTapCheck({ steps, frames }) {
  const list = Array.isArray(steps) ? steps : [];
  const bad = list.find((s) => !s?.ok);
  if (!list.length) return { pass: false, detail: 'no steps ran' };
  if (bad) return { pass: false, detail: `${bad.name}: ${bad.detail ?? 'failed'}` };
  if (!(Number(frames) >= 10)) return { pass: false, detail: `only ${Number(frames) || 0} PCM frames reached studio-engine (want >= 10)` };
  return { pass: true, detail: `${list.map((s) => `${s.name}: ${s.detail ?? 'ok'}`).join('; ')}; ${frames} PCM frames` };
}

// Task 2.10: a sound from studio-engine's /sounds/ through the bridge's sound.play. With an audio device it says
// sound.started then sound.ended; on a CI runner (no audio device) it must say playback_error, cleanly, after its bytes
// were fetched (session cookie) and decoded. Either way exactly one end, never a hang. A sound the engine does not have
// says unsupported_or_missing_file.
export function soundCheck({ played, missing } = {}) {
  const names = (r) => (Array.isArray(r?.events) ? r.events : []).map((e) => (e?.event === 'sound.error' ? `error:${e?.reason ?? ''}` : String(e?.event ?? '').replace(/^sound\./, '')));
  const p = names(played);
  const m = names(missing);
  const ends = p.filter((n) => n !== 'started');
  let playedOk = '';
  if (p.length === 2 && p[0] === 'started' && p[1] === 'ended') playedOk = `started, ended after ${played.ms} ms`;
  else if (ends.length === 1 && ends[0] === 'error:playback_error' && p[p.length - 1] === 'error:playback_error' && p.length <= 2 && Number(played?.decoded) >= 1) {
    playedOk = `decoded, then playback_error (no audio device) after ${played.ms} ms`;
  }
  if (!playedOk) return { pass: false, detail: `played: ${p.join(', ') || 'no events'} (decoded ${Number(played?.decoded) || 0})` };
  if (m.length !== 1 || m[0] !== 'error:unsupported_or_missing_file') return { pass: false, detail: `missing: ${m.join(', ') || 'no events'}` };
  return { pass: true, detail: `played: ${playedOk}; missing: unsupported_or_missing_file` };
}

// Several processes from: Get-CimInstance Win32_Process ... | Select-Object ProcessId,ParentProcessId,Name |
// ConvertTo-Json -Compress (one object or an array). Malformed entries are left out.
export function parseProcessList(json) {
  let v;
  try { v = JSON.parse(String(json ?? '').trim()); } catch { return []; }
  const list = Array.isArray(v) ? v : v ? [v] : [];
  return list.filter((p) => p && Number.isInteger(p.ProcessId) && Number.isInteger(p.ParentProcessId) && typeof p.Name === 'string')
    .map((p) => ({ ProcessId: p.ProcessId, ParentProcessId: p.ParentProcessId, Name: p.Name }));
}

// Task 2.10b (B.6): the engine's job is BREAKAWAY_OK, not SILENT. A helper the engine starts (its input helper) is in
// the job and ends when the engine is killed; a program started through the bridge's shell.launch is not in the job and
// survives the engine's restart. steps: [{name, ok, detail}] in order.
export function engineJobCheck({ steps } = {}) {
  const list = Array.isArray(steps) ? steps : [];
  if (!list.length) return { pass: false, detail: 'no steps ran' };
  const bad = list.find((s) => !s?.ok);
  if (bad) return { pass: false, detail: `${bad.name}: ${bad.detail ?? 'failed'}` };
  const want = ['helper', 'helper-in-job', 'launch', 'launch-not-in-job', 'restart', 'helper-gone', 'launch-alive'];
  const missing = want.filter((n) => !list.some((s) => s.name === n));
  if (missing.length) return { pass: false, detail: `steps missing: ${missing.join(', ')}` };
  return { pass: true, detail: list.map((s) => `${s.name}: ${s.detail ?? 'ok'}`).join('; ') };
}

// Task 2.11: obs-websocket's config.json as the bridge leaves it (the smoke fixture starts with no password, auth off
// and the server off): a 24-character [A-Za-z0-9] password, auth on, the server on. `password` is only for connecting;
// `detail` never holds it.
export function wsConfigReady(text) {
  let j;
  try { j = JSON.parse(String(text ?? '')); } catch { return { ok: false, detail: 'config.json is not valid JSON (yet)' }; }
  if (!j || typeof j !== 'object' || Array.isArray(j)) return { ok: false, detail: 'config.json is not an object' };
  const shape = typeof j.server_password === 'string' && /^[A-Za-z0-9]{24}$/.test(j.server_password);
  const ok = shape && j.auth_required === true && j.server_enabled === true;
  const detail = `password ${shape ? '24 alphanumerics' : 'missing or not 24 alphanumerics'}, auth_required=${JSON.stringify(j.auth_required)}, `
    + `server_enabled=${JSON.stringify(j.server_enabled)}, server_port=${JSON.stringify(j.server_port)}`;
  return ok ? { ok, password: j.server_password, detail } : { ok, detail };
}

// Task 2.11 (rule W01): the app's listening sockets, from
//   Get-NetTCPConnection -State Listen -OwningProcess <pid> | Select-Object LocalAddress,LocalPort | ConvertTo-Json -Compress
// (parsed by parseNetConnections). All on 127.0.0.1, and the websocket port among them.
export function listenersCheck(rows, port) {
  const list = (Array.isArray(rows) ? rows : []).map((r) => ({ address: String(r?.LocalAddress ?? ''), port: Number(r?.LocalPort) }));
  if (!list.length) return { pass: false, detail: 'no listener' };
  const outside = list.filter((r) => r.address !== '127.0.0.1');
  const hasPort = list.some((r) => r.address === '127.0.0.1' && r.port === port);
  const detail = `listening on ${list.map((r) => `${r.address}:${r.port}`).join(', ')}`;
  return { pass: outside.length === 0 && hasPort, detail: hasPort ? detail : `${detail} (no 127.0.0.1:${port})` };
}

// Task 2.11: the password the bridge generated connects; a wrong one is refused (auth is really on).
export function wsPasswordCheck({ config, connected, wrongRefused } = {}) {
  const pass = !!config?.ok && connected === true && wrongRefused === true;
  return { pass, detail: `${config?.detail ?? 'no config'}; generated password ${connected ? 'connects' : 'does NOT connect'}; wrong password ${wrongRefused ? 'refused' : 'NOT refused'}` };
}

// Task 2.11 (rules M01, M02): a start while Electron Studio "runs" (its mutex, or a process named CertiFried Studio.exe,
// `blocker` says which was in place) shows only the refusal box, titled exactly "CertiFried Studio", never the main window
// ("CertiFried Studio <version> - ..."); after the box is closed the app exits 0, and it wrote no log (OBS never started).
// sentinel: {ran, before, left}: OBS's crash sentinel folder exists (the start made its run_ file) and no run_ file is
// left (the refused start removed its own; `before` must be 0 for that to mean anything).
export function refusalCheck({ titles, exitCode, newLogs, blocker, sentinel } = {}) {
  const seen = Array.isArray(titles) ? titles : [];
  const box = seen.includes('CertiFried Studio');
  const main = seen.filter((t) => t !== 'CertiFried Studio');
  let why = '';
  if (!blocker) why = 'the blocker was not in place';
  else if (main.length) why = `another window showed: ${main.map((t) => JSON.stringify(t)).join(', ')}`;
  else if (!box) why = 'no refusal box';
  else if (exitCode !== 0) why = exitCode === null ? 'still running after the box was closed' : `exited ${exitCode}`;
  else if (newLogs !== 0) why = `${newLogs} new app log(s): OBS started`;
  else if (!sentinel || sentinel.before !== 0) why = `crash sentinel: ${sentinel ? `${sentinel.before} run_ file(s) before the start` : 'not checked'}`;
  else if (!sentinel.ran) why = 'crash sentinel: no .sentinel folder (the sentinel path did not run)';
  else if (sentinel.left !== 0) why = `crash sentinel: ${sentinel.left} run_ file(s) left: the next start would report an unclean shutdown`;
  return why ? { pass: false, detail: why } : { pass: true, detail: `${blocker}: the refusal box, then exit 0; no main window, no app log, no crash sentinel left` };
}

// Task 2.12: processes with their executable from: Get-CimInstance Win32_Process | Select-Object
// ProcessId,ParentProcessId,Name,ExecutablePath | ConvertTo-Json -Compress. ExecutablePath is null when Windows does not
// show it (another user's or a protected process). Malformed entries are left out.
export function parseProcessPaths(json) {
  let v;
  try { v = JSON.parse(String(json ?? '').trim()); } catch { return []; }
  const list = Array.isArray(v) ? v : v ? [v] : [];
  return list.filter((p) => p && Number.isInteger(p.ProcessId) && Number.isInteger(p.ParentProcessId) && typeof p.Name === 'string')
    .map((p) => ({ ProcessId: p.ProcessId, ParentProcessId: p.ParentProcessId, Name: p.Name, ExecutablePath: typeof p.ExecutablePath === 'string' ? p.ExecutablePath : null }));
}

const winPath = (p) => String(p).replace(/\//g, '\\').replace(/\\+$/, '').toLowerCase();

// True when `file` is inside `dir` (not `dir` itself). Windows paths: case-insensitive, / or \. The caller passes both in
// the same form (smoke.mjs resolves 8.3 short names first: a runner's %TEMP% is C:\Users\RUNNER~1\...).
export function isUnder(dir, file) {
  if (typeof dir !== 'string' || dir === '' || typeof file !== 'string') return false;
  return winPath(file).startsWith(`${winPath(dir)}\\`);
}

// 127.0.0.0/8 or ::1.
export function isLoopbackAddress(a) {
  return typeof a === 'string' && (a === '::1' || /^127\.\d{1,3}\.\d{1,3}\.\d{1,3}$/.test(a));
}

// Task 2.12: no listener of certifried-studio.exe or of its studio-engine processes (the job's node.exe and the helpers
// it starts) off the loopback. samples: [{when, procs: [{pid, name}], rows, udp}], taken at several points of the run:
//   rows  Get-NetTCPConnection -State Listen rows {LocalAddress, LocalPort, OwningProcess}: each must be on 127.0.0.1
//         exactly (spec 10.5: every local server binds 127.0.0.1 only)
//   udp   Get-NetUDPEndpoint rows: a wildcard or LAN address on a port below 49152 (not an ephemeral client port) fails;
//         loopback (127.0.0.0/8, ::1) is fine
// Proves something only when some sample had a node.exe among the processes and at least one TCP listener was seen.
const EPHEMERAL_FIRST = 49152;
export function appListenersCheck(samples) {
  const list = Array.isArray(samples) ? samples : [];
  let tcp = 0;
  let udp = 0;
  let sawNode = false;
  const outside = [];
  for (const s of list) {
    const byPid = new Map((Array.isArray(s?.procs) ? s.procs : []).map((p) => [Number(p?.pid), String(p?.name ?? '?')]));
    if ([...byPid.values()].some((n) => n.toLowerCase() === 'node.exe')) sawNode = true;
    for (const r of Array.isArray(s?.rows) ? s.rows : []) {
      const pid = Number(r?.OwningProcess);
      if (!byPid.has(pid)) continue;
      tcp++;
      if (r?.LocalAddress !== '127.0.0.1') outside.push(`TCP ${byPid.get(pid)} (pid ${pid}) ${r?.LocalAddress}:${r?.LocalPort} (${s.when})`);
    }
    for (const r of Array.isArray(s?.udp) ? s.udp : []) {
      const pid = Number(r?.OwningProcess);
      if (!byPid.has(pid)) continue;
      udp++;
      if (!isLoopbackAddress(r?.LocalAddress) && !(Number(r?.LocalPort) >= EPHEMERAL_FIRST)) {
        outside.push(`UDP ${byPid.get(pid)} (pid ${pid}) ${r?.LocalAddress}:${r?.LocalPort} (${s.when})`);
      }
    }
  }
  if (outside.length) return { pass: false, detail: `off the loopback: ${[...new Set(outside)].slice(0, 5).join(', ')}` };
  if (!sawNode) return { pass: false, detail: `no studio-engine node.exe in ${list.length} samples` };
  if (!tcp) return { pass: false, detail: `no TCP listener seen in ${list.length} samples` };
  return { pass: true, detail: `${tcp} TCP listeners in ${list.length} samples, all on 127.0.0.1; ${udp} UDP endpoints, none on a wildcard or LAN address below ${EPHEMERAL_FIRST}` };
}

// Task 2.12: after a graceful exit (exited), no process from the package's studio-engine folder (the job's node.exe and
// its helpers) is left within 10 s. seen: how many such processes the run saw (0 proves nothing); left: what is still
// there when the wait ended; ms: how long it took.
export function engineGoneCheck({ exited, seen, left, ms } = {}) {
  const rest = Array.isArray(left) ? left : [];
  if (exited !== true) return { pass: false, detail: 'the app did not exit by itself' };
  if (!(Number(seen) > 0)) return { pass: false, detail: 'no studio-engine process was seen during the run' };
  if (rest.length) return { pass: false, detail: `still running ${(Number(ms) / 1000).toFixed(1)} s after the exit: ${rest.slice(0, 5).map((p) => `${p.Name} pid ${p.ProcessId}`).join(', ')}` };
  if (!(Number(ms) <= 10000)) return { pass: false, detail: `gone only after ${(Number(ms) / 1000).toFixed(1)} s (want <= 10 s)` };
  return { pass: true, detail: `${seen} studio-engine processes seen; none left ${(Number(ms) / 1000).toFixed(1)} s after the exit` };
}

// Task 3.3: the performance guard's smoke vendor (certifried-guard-smoke, CF_SMOKE=1 only), request "state": the
// "Performance" dock was added and has shown the monitor's samples.
export function guardDockCheck(state) {
  if (!state || typeof state !== 'object' || state.error) return { pass: false, detail: `no answer from the guard's vendor${state?.error ? `: ${state.error}` : ''}` };
  if (state.dock !== true) return { pass: false, detail: 'the Performance dock was not added' };
  const samples = Number(state.samples);
  if (!Number.isInteger(samples) || samples < 3) return { pass: false, detail: `the dock has shown ${JSON.stringify(state.samples)} monitor samples (want >= 3)` };
  return { pass: true, detail: `Performance dock added, ${samples} monitor samples shown` };
}

const GUARD_LIVE_SAFE = ['lower_bitrate_10', 'hide_optional_sources', 'browser_fps_cap'];
const GUARD_NOT_LIVE = ['switch_encoder', 'lower_output_res', 'lower_fps'];

function guardFixMap(state) {
  const m = new Map();
  for (const f of Array.isArray(state?.fixes) ? state.fixes : []) if (f && typeof f.id === 'string') m.set(f.id, f);
  return m;
}

// Task 3.3 (brief step 4): while the smoke records, canApply(switch_encoder) is false (and lower_output_res, lower_fps
// too, and the dock does not offer them), the live-safe fixes stay allowed; after the recording stopped and no output
// is busy, switch_encoder is allowed again (so a guard that always says no does not pass).
export function guardLiveSafetyCheck({ during, after } = {}) {
  const fail = (detail) => ({ pass: false, detail });
  if (during?.recording !== true) return fail(`the guard did not see the recording (${during?.error ?? JSON.stringify(during ?? null).slice(0, 120)})`);
  const d = guardFixMap(during);
  for (const id of GUARD_NOT_LIVE) {
    const f = d.get(id);
    if (!f) return fail(`no ${id} in the guard's answer while recording`);
    if (f.canApply !== false) return fail(`${id} could be applied while recording`);
    if (f.button === 'apply' || f.button === 'undo') return fail(`the dock offered ${id} while recording (button ${f.button})`);
  }
  for (const id of GUARD_LIVE_SAFE) {
    const f = d.get(id);
    if (!f || f.canApply !== true) return fail(`${id} (live-safe) was refused while recording`);
  }
  if (after?.busy !== false || after?.recording !== false) return fail(`an output was still busy after the recording stopped (${JSON.stringify({ busy: after?.busy, recording: after?.recording })})`);
  const a = guardFixMap(after);
  if (a.get('switch_encoder')?.canApply !== true) return fail('switch_encoder was still refused after the recording stopped');
  return { pass: true, detail: 'while recording: switch_encoder, lower_output_res and lower_fps refused, live-safe fixes allowed; after the stop: switch_encoder allowed' };
}

// Ruling R6: performance_guard_latest(out string json), called through obs_get_proc_handler() by the guard's vendor
// (request "latest"), returns {facts, findings[]}; facts uses PcFacts' field names and is set once the PC was probed.
export function guardLatestCheck(latest) {
  const fail = (detail) => ({ pass: false, detail });
  if (latest?.found !== true) return fail('performance_guard_latest is not registered on obs_get_proc_handler()');
  let j;
  try { j = JSON.parse(latest.json); } catch { return fail(`not JSON: ${String(latest.json).slice(0, 80)}`); }
  if (!j || typeof j !== 'object' || !Array.isArray(j.findings)) return fail('no findings array');
  const f = j.facts;
  if (!f || typeof f !== 'object') return fail('facts is null after the PC was probed');
  for (const key of ['gpuVendor', 'gpuName', 'vramMB', 'cpuCores', 'cpuThreads', 'ramMB', 'encoders']) {
    if (!(key in f)) return fail(`facts has no ${key}`);
  }
  if (!['nvidia', 'amd', 'intel', 'other'].includes(f.gpuVendor)) return fail(`facts.gpuVendor is ${JSON.stringify(f.gpuVendor)}`);
  if (typeof f.gpuName !== 'string' || !f.gpuName.trim()) return fail('facts.gpuName is empty');
  for (const key of ['vramMB', 'cpuCores', 'cpuThreads', 'ramMB']) if (!Number.isInteger(f[key]) || f[key] < 0) return fail(`facts.${key} is ${JSON.stringify(f[key])}`);
  if (!Array.isArray(f.encoders) || f.encoders.some((e) => typeof e !== 'string')) return fail('facts.encoders is not a list of ids');
  for (const x of j.findings) {
    if (!x || typeof x.id !== 'string' || typeof x.text !== 'string' || !['info', 'warning', 'critical'].includes(x.severity) ||
        !Array.isArray(x.fixIds) || x.fixIds.some((id) => typeof id !== 'string')) {
      return fail(`a finding is not {id, severity, text, fixIds[]}: ${JSON.stringify(x).slice(0, 120)}`);
    }
  }
  return { pass: true, detail: `facts ${f.gpuVendor} "${f.gpuName}" encoders ${f.encoders.join(',') || 'none'}; ${j.findings.length} finding(s)` };
}

// Task 3.3 fix round 2 (review M3): rule G01's procs in the running app (guard vendor request frontend-probe, run on
// the Qt UI thread). While the smoke records: certifried_frontend_busy says busy, the guard's full rule
// (outputsBusyForReset) says busy, and certifried_reset_outputs refuses (done false). After the stop, with no output
// busy: certifried_frontend_busy says not busy (so a constant "busy" cannot pass); no rebuild is asked for then.
export function guardFrontendCheck({ during, after } = {}) {
  const fail = (detail) => ({ pass: false, detail });
  if (during?.done !== true) return fail('the frontend probe did not answer while recording');
  if (during.found !== true) return fail('the frontend has no certifried_frontend_busy proc (rule G01)');
  if (during.frontendBusy !== true) return fail('certifried_frontend_busy said not busy while recording');
  if (during.busyRule !== true) return fail('the guard\'s rule said not busy while recording');
  if (during.resetAsked !== true || during.resetFound !== true) return fail('certifried_reset_outputs was not called (rule G01)');
  if (during.resetDone !== false) return fail('certifried_reset_outputs rebuilt the outputs while recording');
  if (after?.done !== true) return fail('the frontend probe did not answer after the recording stopped');
  if (after.resetAsked !== false) return fail('the probe after the stop asked for a rebuild');
  if (after.found !== true || after.frontendBusy !== false || after.busyRule !== false) {
    return fail(`still busy after the recording stopped (${JSON.stringify({ frontendBusy: after.frontendBusy, busyRule: after.busyRule })})`);
  }
  return { pass: true, detail: 'while recording: certifried_frontend_busy busy, the guard\'s rule busy, certifried_reset_outputs refused; after the stop: not busy' };
}

// Task 3.4: the guard's GPU priority and plugins state (vendor certifried-guard-smoke "elevation"). "Restart elevated"
// is offered only to a copy that is not elevated, the log verdict is one of the three, and the plugins view counted
// without taking any of the app's own modules (ownFiles: the DLL names in the package) for third-party ones.
export function guardElevationCheck(state, ownFiles = []) {
  const fail = (detail) => ({ pass: false, detail });
  if (!state || typeof state !== 'object') return fail('no answer from the guard');
  if (typeof state.elevated !== 'boolean') return fail('elevated is not reported');
  if (!['success', 'failed', 'absent'].includes(state.gpuPriority)) return fail(`gpuPriority is ${JSON.stringify(state.gpuPriority)}`);
  if (typeof state.offer !== 'boolean' || typeof state.renderLagSeen !== 'boolean') return fail('offer / renderLagSeen not reported');
  // Ruling R42 (spec 10.1): elevated, the official libobs-d3d11 must raise OBS's graphics priority.
  if (state.elevated && state.gpuPriority !== 'success') return fail(`the app runs elevated but the log says ${state.gpuPriority}, not "D3D11 GPU priority setup success"`);
  if (state.offer && state.elevated) return fail('"Restart elevated" offered to a copy that is already elevated');
  if (state.offer && state.gpuPriority !== 'failed') return fail(`"Restart elevated" offered though the log says ${state.gpuPriority}`);
  if (state.offer && !state.renderLagSeen) return fail('"Restart elevated" offered without frames late to render');
  if (!Number.isInteger(state.thirdPartyPlugins) || state.thirdPartyPlugins < 0) return fail('the plugins view did not count');
  const own = new Set(ownFiles.map((f) => String(f).toLowerCase()));
  const mistaken = vendorList(state.thirdParty, 'file').filter((f) => own.has(String(f).toLowerCase()));
  if (mistaken.length) return fail(`the app's own modules listed as third-party: ${mistaken.slice(0, 5).join(', ')}`);
  return {
    pass: true,
    detail: `app ${state.elevated ? 'elevated' : 'not elevated'}; GPU priority line: ${state.gpuPriority}; render lag seen: ${state.renderLagSeen}; Restart elevated offered: ${state.offer}; third-party plugins: ${state.thirdPartyPlugins}`,
  };
}

// Task 3.4: Help > Create diagnostics file (vendor certifried-smoke "diagnostics"). The planted crash report is in the
// zip (its marker line survived), the fixed files are there, and none of the planted secrets is (the entries are
// stored, so the zip's raw bytes are the scrubbed text). Secret values never appear in the detail.
export function diagnosticsCheck({ result, zipText, secrets = [], crashName, marker } = {}) {
  const fail = (detail) => ({ pass: false, detail });
  if (!result || result.ok !== true) return fail(`not made: ${result?.error ?? 'no result'}`);
  const names = vendorList(result.entries, 'name');
  for (const n of ['README.txt', 'system.txt', 'modules.txt', 'performance-guard.json', 'performance-guard.txt', 'veyra.txt']) {
    if (!names.includes(n)) return fail(`${n} missing`);
  }
  if (!names.some((n) => n.startsWith('logs/obs/'))) return fail('no OBS log in it');
  if (crashName && !names.includes(`crashes/${crashName}`)) return fail('the planted crash report is missing');
  if (typeof zipText !== 'string' || !zipText.length) return fail('the zip could not be read');
  if (marker && !zipText.includes(marker)) return fail('the planted crash report\'s text is not in the zip');
  const leaked = secrets.filter((s) => typeof s === 'string' && s.length >= 6 && zipText.includes(s)).length;
  if (leaked) return fail(`${leaked} of ${secrets.length} planted secrets are in the zip`);
  return { pass: true, detail: `${names.length} files; the planted crash report is in it; ${secrets.length} planted secrets removed` };
}

// Task 3.4 (rules E01, E02): the "Restart elevated" hand-off. A malformed --cf-wait-pid line exits 0 at once and starts
// nothing; a copy started with --cf-wait-pid=<pid of the running app> waits (alive, no window, no log) until that app
// has closed, then starts normally without the "already running" box.
export function handoffCheck({ malformed = [], waited, firstExited, title, titles = [], version } = {}) {
  const fail = (detail) => ({ pass: false, detail });
  for (const m of malformed) {
    if (m.exitCode !== 0) return fail(`"${m.args}" did not exit 0 (${m.exitCode})`);
    if (m.newLogs !== 0) return fail(`"${m.args}" started the app (a log was written)`);
  }
  if (!waited || waited.alive !== true) return fail('the hand-off copy did not wait (it ended at once)');
  if (waited.newLogs !== 0 || waited.title) return fail('the hand-off copy started while the first copy still ran');
  if (firstExited !== true) return fail('the first copy did not close');
  if (titles.some((t) => /already running/i.test(t))) return fail('the hand-off copy showed the "already running" box');
  if (!titleOk(title, version)) return fail(`the hand-off copy did not start after the first closed (title "${title}")`);
  return { pass: true, detail: `${malformed.length} malformed command lines started nothing; the hand-off copy waited for the first to close, then started ("${title}")` };
}

// Task 4.2: the notice when a scene uses a module turned off in Tools > Plugin Manager (performance-guard
// src/core/module-notices.cpp). The fixture's plugin_manager/modules.json turns off a made-up module "CF Smoke Off"
// whose two source types the fixture's scene "Scene" uses three times (two items of one source and one of the other):
// exactly one line, for (Scene, CF Smoke Off).
export const MODULE_NOTICE_SMOKE = "Scene 'Scene' uses CF Smoke Off, which is turned off. Turn it back on in Tools \u2192 Plugin Manager.";
const MODULE_NOTICE_TAG = '[performance-guard] module notice: ';

export function moduleNoticeCheck(text) {
  const lines = String(text ?? '').split(/\r?\n/).filter((l) => l.includes(MODULE_NOTICE_TAG));
  if (lines.length === 0) return { pass: false, detail: 'no "[performance-guard] module notice" line in the log' };
  const notices = lines.map((l) => l.slice(l.indexOf(MODULE_NOTICE_TAG) + MODULE_NOTICE_TAG.length).trim());
  const unexpected = notices.find((n) => n !== MODULE_NOTICE_SMOKE);
  if (unexpected) return { pass: false, detail: `unexpected notice: ${unexpected.slice(0, 200)}` };
  if (notices.length > 1) return { pass: false, detail: `${notices.length} notice lines, expected one` };
  return { pass: true, detail: notices[0] };
}

// Task 5.4: the "Veyra (enhanced capture)" source against the test producer (certifried-veyra-smoke vendor answers).
// running: the source's entry while the producer published; stopped: after the producer was killed mid-frame.
// The source must have the header's size, have copied 60 frames and show them; then show the status frame with
// plain text and every shared object released; and log nothing but its vendor line.
export function veyraSourceCheck({ running, stopped, log, width, height }) {
  if (!running || !stopped) return { pass: false, detail: 'no source in the vendor answer' };
  if (running.width !== width || running.height !== height) return { pass: false, detail: `size ${running.width}x${running.height}, header ${width}x${height}` };
  if (!(running.framesCopied >= 60)) return { pass: false, detail: `only ${running.framesCopied} frames copied` };
  if (running.display !== 'frame') return { pass: false, detail: `not showing frames (${running.display}, ${running.verdict})` };
  if (stopped.display !== 'status') return { pass: false, detail: `no status frame after the producer died (${stopped.display}, ${stopped.verdict})` };
  if (stopped.openObjects !== 0) return { pass: false, detail: `${stopped.openObjects} shared object(s) still open after the producer died` };
  if (!stopped.text) return { pass: false, detail: 'no status text on the status frame' };
  const stray = String(log ?? '').split(/\r?\n/).filter((l) => l.includes('[veyra-source]') && !l.includes('smoke: vendor certifried-veyra-smoke registered'));
  if (stray.length) return { pass: false, detail: `logged: ${stray[0].slice(0, 200)}` };
  return { pass: true, detail: `${running.width}x${running.height}, ${running.framesCopied} frames, then "${stopped.text}" with no handle open` };
}

// Final review I3: the smoke runs a portable copy (config\ next to the app), so its updater must say it never installs
// (the bridge's start line) and must never download or start Setup.
export const PORTABLE_UPDATER_LINE = '[certifried-bridge] portable copy: updates are checked and shown, never installed by Setup';
export function portableUpdaterCheck(text) {
  const lines = String(text ?? '').split(/\r?\n/);
  if (!lines.some((l) => l.includes(PORTABLE_UPDATER_LINE))) return { pass: false, detail: 'no "portable copy: updates ... never installed by Setup" line in the log' };
  const bad = lines.find((l) => /\[certifried-bridge\] (started installer|could not start installer|Downloading update)/.test(l));
  if (bad) return { pass: false, detail: `the portable copy's updater went on: ${bad.trim().slice(0, 200)}` };
  return { pass: true, detail: 'portable: notify only, no download, no Setup' };
}
