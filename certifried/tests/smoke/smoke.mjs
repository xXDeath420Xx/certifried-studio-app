#!/usr/bin/env node
// End-to-end smoke test of the packaged app. Usage:
//   node certifried/tests/smoke/smoke.mjs --package out/package [--attach-to-release vX.Y.Z] [--veyra-producer <exe>]
// Always runs on a temp copy of the package (config/ gets the websocket password and portable_mode.txt
// would change the package's behaviour), so the package dir stays clean and shippable.
// Exits 0 when every check passes, 1 otherwise. Prints "PASS|FAIL <name>" per check and "RESULT PASS|FAIL".
// Launches a real GUI process: run it on the CI runner (Task 10) or the owner's PC, never from an agent shell.
//
// TODO(Task 11): verify the virtual camera. The official virtualcam filter only recognises obs64.exe, so our
// certifried-studio.exe may still list "OBS Virtual Camera" as an input. Deliberately not checked here.
import { spawn, execFile } from 'node:child_process';
import { createServer } from 'node:http';
import { createHash, randomBytes } from 'node:crypto';
import { copyFileSync, cpSync, existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, realpathSync, rmSync, statSync, openSync, readSync, closeSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve, dirname, basename } from 'node:path';
import { fileURLToPath } from 'node:url';
import { connectObs } from '../../tools/measure/lib/obs-client.mjs';
import { isHybridMp4Header, parseNetConnections, nonLoopback, checkLog, titleOk, parseAllowList, isNotReady, engineReadies, parseProcessInfo, htmlTitle, guardFactsCheck, dockCheck, trayCheck, serverDocksCheck, vendorList, scanSecrets, localDocksCheck, shortcutCheck, linkCopyCheck, micTapCheck, soundCheck, parseProcessList, engineJobCheck, wsConfigReady, listenersCheck, wsPasswordCheck, refusalCheck, parseProcessPaths, isUnder, appListenersCheck, engineGoneCheck, guardDockCheck, guardLiveSafetyCheck, guardLatestCheck, guardFrontendCheck, guardElevationCheck, diagnosticsCheck, handoffCheck, moduleNoticeCheck, veyraSourceCheck, portableUpdaterCheck } from './lib/checks.mjs';
import { prepareFixture, makePassword } from './lib/fixture.mjs';
import { parseArgs, formatReport, attachCommand, smokeFileText } from './lib/report.mjs';

const HERE = dirname(fileURLToPath(import.meta.url));
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function ps(script, timeoutMs = 15000) {
  return new Promise((res, rej) => {
    execFile('powershell.exe', ['-NoProfile', '-NonInteractive', '-Command', script],
      { timeout: timeoutMs, windowsHide: true }, (err, stdout) => (err ? rej(err) : res(String(stdout))));
  });
}

async function connectWithRetries(opts, child, totalMs = 60000) {
  const deadline = Date.now() + totalMs;
  let lastErr;
  while (Date.now() < deadline) {
    if (child.exitCode !== null) throw new Error(`app exited early with code ${child.exitCode}`);
    try { return await connectObs(opts, { timeoutMs: 3000 }); } catch (e) { lastErr = e; await sleep(1000); }
  }
  throw new Error(`websocket not reachable within ${totalMs / 1000}s: ${lastErr?.message}`);
}

// Repeats a request while OBS answers "not ready" (code 207, still loading), until `deadline` (ms since epoch).
async function requestWhenReady(client, type, child, deadline) {
  for (;;) {
    try { return await client.request(type); } catch (e) {
      if (!isNotReady(e) || Date.now() >= deadline || child.exitCode !== null) throw e;
      await sleep(1000);
    }
  }
}

async function waitForTitle(child, version, totalMs = 30000) {
  const pid = child.pid;
  const deadline = Date.now() + totalMs;
  let title = '';
  while (Date.now() < deadline && child.exitCode === null) {
    try { title = (await ps(`(Get-Process -Id ${pid}).MainWindowTitle`)).trim(); } catch { title = ''; }
    if (titleOk(title, version)) return title;
    await sleep(1000);
  }
  return title;
}

function startNetSampler(pid) {
  const offenders = [];
  let samples = 0; let busy = false;
  const cmd = `Get-NetTCPConnection -OwningProcess ${pid} -ErrorAction SilentlyContinue | Select-Object RemoteAddress,RemotePort,State | ConvertTo-Json -Compress`;
  const tick = async () => {
    if (busy) return;
    busy = true;
    try {
      const rows = nonLoopback(parseNetConnections(await ps(cmd)));
      samples++;
      for (const r of rows) offenders.push(`${r.RemoteAddress}:${r.RemotePort}`);
    } catch { /* a missed sample is not a pass or a fail; counted via samples */ } finally { busy = false; }
  };
  const timer = setInterval(tick, 1000);
  return { stop: () => clearInterval(timer), offenders, samples: () => samples };
}

// CI diagnostics (CF_SMOKE_LOG_DIR): a screenshot of the desktop, e.g. when the app does not exit. Never affects the result.
async function screenshotForCi(name) {
  const dir = process.env.CF_SMOKE_LOG_DIR;
  if (!dir) return;
  const file = join(resolve(dir), name).replaceAll("'", "''");
  try {
    mkdirSync(resolve(dir), { recursive: true });
    await ps(`Add-Type -AssemblyName System.Windows.Forms,System.Drawing; $b=[System.Windows.Forms.SystemInformation]::VirtualScreen; $bmp=New-Object System.Drawing.Bitmap $b.Width,$b.Height; $g=[System.Drawing.Graphics]::FromImage($bmp); $g.CopyFromScreen($b.Left,$b.Top,0,0,$bmp.Size); $bmp.Save('${file}',[System.Drawing.Imaging.ImageFormat]::Png)`);
  } catch (e) { console.error(`smoke: screenshot failed: ${e.message}`); }
}

function killTree(pid) {
  return new Promise((res) => execFile('taskkill', ['/T', '/F', '/PID', String(pid)], { windowsHide: true }, () => res()));
}

function newestLog(logsDir) {
  if (!existsSync(logsDir)) return null;
  const files = readdirSync(logsDir).filter((f) => f.endsWith('.txt')).map((f) => ({ f, t: statSync(join(logsDir, f)).mtimeMs })).sort((a, b) => b.t - a.t);
  return files.length ? join(logsDir, files[0].f) : null;
}

function readHead(file, n) {
  const fd = openSync(file, 'r');
  try { const b = Buffer.alloc(n); const got = readSync(fd, b, 0, n, 0); return b.subarray(0, got); } finally { closeSync(fd); }
}

// StopRecord can answer before the recording output has finished stopping. Closing the window then shows the
// "Active Outputs" confirmation and the app never exits, so wait for the output to stop.
async function waitRecordStopped(client) {
  for (let i = 0; i < 20; i++) {
    try { if (!(await client.request('GetRecordStatus')).outputActive) return; } catch { return; }
    await sleep(500);
  }
}

// Task 2.6 (plan Review Focus 1): studio-engine crashes while a recording runs. The recording must keep going and the
// bridge must have a new engine ready within 5 s. The engine's pid is the one the bridge started and put in its job,
// from its "studio-engine ready (pid N, ...)" log line; killing that process is what a crash looks like from outside.
// "Keeps growing" is the output's byte count (GetRecordStatus outputBytes: every encoded packet), because hybrid MP4
// writes to the file only once per fragment; the finished file must also be larger than it was at the kill.
async function engineCrashWhileRecording(client, child, logsDir, recDir) {
  const readies = () => {
    const log = newestLog(logsDir);
    return log ? engineReadies(readFileSync(log, 'utf8')) : [];
  };
  const firstDeadline = Date.now() + 60000;
  while (readies().length === 0) {
    if (Date.now() > firstDeadline || child.exitCode !== null) return { pass: false, detail: 'studio-engine never reported ready (60 s)' };
    await sleep(500);
  }
  const before = readies();
  const enginePid = before[before.length - 1].pid;
  // Only ever the app's own engine: node.exe, started by the app process.
  const proc = parseProcessInfo(await ps(`Get-CimInstance Win32_Process -Filter "ProcessId=${Number(enginePid)}" | Select-Object Name,ParentProcessId | ConvertTo-Json -Compress`));
  if (!proc || String(proc.Name).toLowerCase() !== 'node.exe' || proc.ParentProcessId !== child.pid) {
    return { pass: false, detail: `pid ${enginePid} is not the app's node.exe (${proc ? `${proc.Name}, parent ${proc.ParentProcessId}` : 'not found'}); nothing killed` };
  }
  const existing = new Set(readdirSync(recDir));
  await client.request('StartRecord');
  let file = null;
  for (let i = 0; i < 40 && !file; i++) {
    await sleep(250);
    file = readdirSync(recDir).find((f) => !existing.has(f)) ?? null;
  }
  await sleep(2000);
  const sizeAtKill = file ? statSync(join(recDir, file)).size : 0;
  const bytesAtKill = (await client.request('GetRecordStatus')).outputBytes;
  const killedAt = Date.now();
  let killError = null;
  try { process.kill(enginePid); } catch (e) { killError = e.code ?? 'error'; }

  let back = null;
  while (!killError && !back && Date.now() - killedAt <= 5000) {
    const now = readies();
    const last = now[now.length - 1];
    if (now.length > before.length && last.pid !== enginePid) back = { ms: Date.now() - killedAt, pid: last.pid };
    else await sleep(200);
  }
  await sleep(Math.max(0, 3000 - (Date.now() - killedAt)));
  const status = await client.request('GetRecordStatus');
  await client.request('StopRecord');
  await waitRecordStopped(client);
  let sizeAtEnd = 0;
  for (let i = 0; i < 20 && file; i++) {
    sizeAtEnd = statSync(join(recDir, file)).size;
    if (sizeAtEnd > sizeAtKill) break;
    await sleep(500);
  }
  const pass = !killError && !!back && status.outputActive === true && status.outputBytes > bytesAtKill && sizeAtEnd > sizeAtKill;
  const detail = killError ? `could not end studio-engine (pid ${enginePid}): ${killError}`
    : `engine ${back ? `back in ${(back.ms / 1000).toFixed(1)} s (pid ${enginePid} -> ${back.pid})` : 'NOT back within 5 s'}; `
      + `recording active=${status.outputActive} bytes ${bytesAtKill} -> ${status.outputBytes}; file ${file ? `${sizeAtKill} -> ${sizeAtEnd}` : 'missing'}`;
  return { pass, detail };
}

// Task 2.10b (B.6): the engine's job is BREAKAWAY_OK, not SILENT. Studio's controller input is turned on in the dock
// (probe {helper: true}), so the engine starts its input helper: that helper must be in the job. A program started
// through the bridge's own shell.launch (Windows' PING.EXE on the loopback, as Studio's launches are) must not be. Then
// the engine is killed (only the app's own node.exe): the helper must be gone with it, the program still running. The
// program is ended at the end either way.
async function engineJobSmoke(client, child, logsDir) {
  const steps = [];
  const step = (name, ok, detail) => { steps.push({ name, ok: !!ok, detail }); return !!ok; };
  const readies = () => { const log = newestLog(logsDir); return log ? engineReadies(readFileSync(log, 'utf8')) : []; };
  const procs = async (filter) => parseProcessList(await ps(`Get-CimInstance Win32_Process -Filter "${filter}" | Select-Object ProcessId,ParentProcessId,Name | ConvertTo-Json -Compress`));
  const inJob = async (pid) => {
    if (!(await smokeVendor(client, 'job', { pid })).started) return null;
    for (let i = 0; i < 40; i++) {
      const r = await smokeVendor(client, 'job-result');
      if (r.done) return Number(r.inJob);
      await sleep(100);
    }
    return null;
  };
  let pingPid = 0;
  try {
    const before = readies();
    const enginePid = before.length ? before[before.length - 1].pid : 0;
    if (!step('engine', enginePid > 0, `pid ${enginePid}`)) return { steps };
    // the helper: Studio's controller input on, then its input-helper.exe as the engine's child
    let probe = null;
    if ((await smokeVendor(client, 'probe', { helper: true })).started) {
      for (let i = 0; i < 60 && !probe; i++) {
        const p = await smokeVendor(client, 'probe-result');
        if (p.done) probe = p.result; else await sleep(250);
      }
    }
    let helper = null;
    for (let t0 = Date.now(); !helper && Date.now() - t0 < 15000;) {
      helper = (await procs(`Name='input-helper.exe'`)).find((p) => p.ParentProcessId === enginePid) ?? null;
      if (!helper) await sleep(500);
    }
    if (!step('helper', !!helper, helper ? `input-helper.exe pid ${helper.ProcessId} (controller input ${probe?.helper === true ? 'on' : '?'})` : `no input-helper.exe from the engine (probe ${JSON.stringify(probe)})`)) return { steps };
    const helperIn = await inJob(helper.ProcessId);
    if (!step('helper-in-job', helperIn === 1, `inJob ${helperIn}`)) return { steps };
    // the program: through the bridge's shell.launch
    if ((await smokeVendor(client, 'launch')).started) {
      for (let i = 0; i < 40 && !pingPid; i++) {
        const r = await smokeVendor(client, 'launch-result');
        if (r.done) { pingPid = Number(r.reply?.result?.pid) || 0; if (!pingPid) break; } else await sleep(100);
      }
    }
    if (!step('launch', pingPid > 0, pingPid ? `PING.EXE pid ${pingPid}` : 'shell.launch gave no pid')) return { steps };
    const pingIn = await inJob(pingPid);
    if (!step('launch-not-in-job', pingIn === 0, `inJob ${pingIn}`)) return { steps };
    // kill the engine: only the app's own node.exe
    const proc = parseProcessInfo(await ps(`Get-CimInstance Win32_Process -Filter "ProcessId=${Number(enginePid)}" | Select-Object Name,ParentProcessId | ConvertTo-Json -Compress`));
    if (!proc || String(proc.Name).toLowerCase() !== 'node.exe' || proc.ParentProcessId !== child.pid) {
      step('restart', false, `pid ${enginePid} is not the app's node.exe; nothing killed`);
      return { steps };
    }
    const killedAt = Date.now();
    try { process.kill(enginePid); } catch (e) { step('restart', false, `kill: ${e.code ?? 'error'}`); return { steps }; }
    let back = null;
    while (!back && Date.now() - killedAt <= 10000) {
      const now = readies();
      const last = now[now.length - 1];
      if (now.length > before.length && last.pid !== enginePid) back = { ms: Date.now() - killedAt, pid: last.pid }; else await sleep(200);
    }
    if (!step('restart', !!back, back ? `engine back in ${(back.ms / 1000).toFixed(1)} s (pid ${enginePid} -> ${back.pid})` : 'engine not back within 10 s')) return { steps };
    let helperLeft = true;
    for (let t0 = Date.now(); helperLeft && Date.now() - t0 < 5000;) {
      helperLeft = (await procs(`ProcessId=${helper.ProcessId}`)).some((p) => p.ParentProcessId === enginePid);
      if (helperLeft) await sleep(250);
    }
    step('helper-gone', !helperLeft, helperLeft ? `input-helper.exe pid ${helper.ProcessId} still runs` : 'ended with the engine');
    const ping = (await procs(`ProcessId=${pingPid}`))[0];
    step('launch-alive', !!ping && ping.Name.toLowerCase() === 'ping.exe', ping ? `${ping.Name} pid ${pingPid} still runs` : 'PING.EXE is gone');
    return { steps };
  } finally {
    if (pingPid) { try { process.kill(pingPid); } catch { /* already gone */ } }
  }
}

// Task 5.4: the "Veyra (enhanced capture)" source against the test producer (cf-veyra-test-producer, built with the
// plugin tests). The app was started with CF_SMOKE_VEYRA_SESSION=<session>, so the source reads that session's shared
// objects directly (no bridge, no headless Veyra). The source goes into the program scene; once it has rendered, the
// veyra-source vendor names OBS's adapter and the producer starts on it (320x180 at 60 fps). Then the producer is
// killed mid-frame. Returns the source's vendor entries while frames flowed and after the kill.
const VEYRA_SMOKE_SIZE = { width: 320, height: 180 };
async function veyraSourceSmoke(client, producerExe, session) {
  const name = 'Smoke Veyra';
  const vendor = async () => (await client.request('CallVendorRequest', { vendorName: 'certifried-veyra-smoke', requestType: 'state', requestData: {} }))?.responseData ?? {};
  const entry = (st) => (Array.isArray(st.sources) ? st.sources.find((x) => x.name === name) : null) ?? null;
  const until = async (want, ms) => {
    let last = {};
    const t0 = Date.now();
    for (;;) {
      try { last = await vendor(); } catch (e) { last = { error: e.message }; }
      if (want(last) || Date.now() - t0 > ms) return last;
      await sleep(250);
    }
  };
  const { currentProgramSceneName: scene } = await client.request('GetCurrentProgramScene');
  await client.request('CreateInput', { sceneName: scene, inputName: name, inputKind: 'certifried_veyra_source', inputSettings: {}, sceneItemEnabled: true });
  let producer = null;
  try {
    const st = await until((x) => x.adapterLow || x.adapterHigh, 10000);
    if (!st.adapterLow && !st.adapterHigh) return { running: null, stopped: null, detail: 'the source never rendered (no adapter)' };
    const luid = `${(st.adapterLow >>> 0).toString(16)}:${(st.adapterHigh >>> 0).toString(16)}`;
    producer = spawn(producerExe, ['--session', session, '--width', String(VEYRA_SMOKE_SIZE.width), '--height', String(VEYRA_SMOKE_SIZE.height), '--fps', '60', '--adapter-luid', luid], { stdio: 'ignore', windowsHide: true });
    const producerExit = new Promise((r) => { producer.once('exit', r); producer.once('error', r); });
    const live = await until((x) => { const e = entry(x); return e && e.framesCopied >= 60 && e.display === 'frame'; }, 20000);
    const running = entry(live);
    producer.kill(); // TerminateProcess: the producer dies mid-frame
    await producerExit;
    const after = await until((x) => { const e = entry(x); return e && e.display === 'status' && e.openObjects === 0; }, 8000);
    return { running, stopped: entry(after) };
  } finally {
    if (producer && producer.exitCode === null) producer.kill();
    try { await client.request('RemoveInput', { inputName: name }); } catch { /* reported by the check */ }
  }
}

// Task 2.7: the bridge's smoke vendor (it exists only because the app runs with CF_SMOKE=1).
async function smokeVendor(client, requestType, requestData = {}) {
  return (await client.request('CallVendorRequest', { vendorName: 'certifried-smoke', requestType, requestData }))?.responseData ?? {};
}

// Task 3.3: the performance guard's smoke vendor (also CF_SMOKE=1 only): state (dock, fixes' canApply and buttons),
// latest (performance_guard_latest through obs_get_proc_handler, ruling R6).
async function guardVendor(client, requestType, requestData = {}) {
  return (await client.request('CallVendorRequest', { vendorName: 'certifried-guard-smoke', requestType, requestData }))?.responseData ?? {};
}

// Fix round 2 (M3): rule G01's procs, run on the app's UI thread by the guard's vendor; the answer once it is there.
async function guardFrontendProbe(client, reset, totalMs = 5000) {
  try {
    if (!(await guardVendor(client, 'frontend-probe', { reset })).started) return { error: 'the probe was not started' };
    const t0 = Date.now();
    for (;;) {
      const r = await guardVendor(client, 'frontend-probe-result');
      if (r.done || Date.now() - t0 > totalMs) return r;
      await sleep(250);
    }
  } catch (e) { return { error: e.message }; }
}

// The guard's state once want(state) holds, or the last answer after totalMs (the frontend sets "recording" when the
// output's start signal reaches the UI thread, a moment after StartRecord answers).
async function guardStateWhen(client, want, totalMs = 8000) {
  let last = null;
  const t0 = Date.now();
  for (;;) {
    try { last = await guardVendor(client, 'state'); } catch (e) { last = { error: e.message }; }
    if (want(last) || Date.now() - t0 > totalMs) return last;
    await sleep(500);
  }
}

// The engine's own docks.set at start (Task 2.10b: the pinned engine sends it; unpaired, so Studio's three docks
// without addresses: chat, activity, controls), then the bridge's docks.set handler with the vendor's fixed list,
// which replaces them: the server docks appear (hidden, so their pages never open), docks.json lists them without
// addresses, and [] removes them.
async function serverDocksSmoke(client, configRoot) {
  const waitDocks = async (want) => {
    let names = [];
    for (let i = 0; i < 40; i++) {
      names = vendorList((await smokeVendor(client, 'dock')).serverDocks, 'name');
      if (want(names)) break;
      await sleep(250);
    }
    return names;
  };
  const fromEngine = await waitDocks((n) => n.length >= 3);
  await smokeVendor(client, 'docks-set');
  const same = (n, want) => JSON.stringify([...n].sort()) === JSON.stringify([...want].sort());
  const added = await waitDocks((n) => same(n, ['certifried-activity', 'certifried-chat']));
  let memoryText = null;
  try { memoryText = readFileSync(join(configRoot, 'plugin_config', 'certifried-bridge', 'docks.json'), 'utf8'); } catch { /* reported */ }
  await smokeVendor(client, 'docks-set', { clear: true });
  const cleared = await waitDocks((n) => n.length === 0);
  return serverDocksCheck({ fromEngine, added, memoryText, cleared });
}

// The Studio dock: it exists, its page loaded with Studio's own <title>, and window.studio.call('state:get') run in the
// dock answers ok. Waits up to totalMs for the page (the first engine start can take a while).
async function studioDockCheck(client, child, expectedTitle, totalMs = 60000) {
  const deadline = Date.now() + totalMs;
  let dock = null;
  while (Date.now() < deadline && child.exitCode === null) {
    dock = await smokeVendor(client, 'dock');
    if (dock.loaded) break;
    await sleep(500);
  }
  let probe = null;
  if (dock?.loaded && (await smokeVendor(client, 'probe')).started) {
    const probeDeadline = Date.now() + 15000;
    while (Date.now() < probeDeadline) {
      probe = await smokeVendor(client, 'probe-result');
      if (probe.done) break;
      await sleep(250);
    }
  }
  return dockCheck({ dock, probe, expectedTitle });
}

// Task 2.7 fix round 1: a stand-in for CertiFried's dock pages on 127.0.0.1 (nothing leaves the PC). chat is a normal
// dock page; activity is the server's "denied" page (401, "This dock key was replaced or removed", as
// dashboard/views/stream-bot/dock.ejs renders it). Every request's path is kept.
function startFakeDockServer() {
  const requests = [];
  const page = (title, body) => `<!DOCTYPE html><html><head><meta charset="utf-8"><title>${title} · CertiFried</title></head><body>${body}</body></html>`;
  const server = createServer((req, res) => {
    requests.push(req.url);
    if (req.url.startsWith('/stream/bot/dock/activity')) {
      res.writeHead(401, { 'Content-Type': 'text/html; charset=utf-8' });
      res.end(page('CertiFried', '<p class="dock-state">This dock key was replaced or removed. In CertiFried Studio choose Add CertiFried docks again.</p>'));
    } else if (req.url.startsWith('/stream/bot/dock/chat')) {
      res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8' });
      res.end(page('Chat', '<p>chat</p>'));
    } else {
      res.writeHead(404); res.end();
    }
  });
  return new Promise((res) => server.listen(0, '127.0.0.1', () => res({ port: server.address().port, requests, close: () => server.close() })));
}

async function localDocksSmoke(client) {
  const fake = await startFakeDockServer();
  try {
    const r = await smokeVendor(client, 'docks-set-local', { port: fake.port });
    let docks = [];
    for (let i = 0; i < 120 && r.started; i++) {
      docks = (await smokeVendor(client, 'dock')).serverDocks ?? [];
      const by = Object.fromEntries(docks.map((d) => [d.name, d]));
      if (by['certifried-chat']?.loaded && by['certifried-activity']?.denied) break;
      await sleep(250);
    }
    await smokeVendor(client, 'docks-set', { clear: true });
    let cleared = [];
    for (let i = 0; i < 40; i++) {
      cleared = vendorList((await smokeVendor(client, 'dock')).serverDocks, 'name');
      if (!cleared.length) break;
      await sleep(250);
    }
    return { ...localDocksCheck({ started: r.started, docks, requests: fake.requests, key: r.key, cleared }), key: r.key };
  } finally {
    fake.close();
  }
}

// Task 2.7: no studio-engine token, dock key or session cookie is ever written to disk (OBS ini/json files,
// obs-browser's profile folders, logs): every file under the config root, after the app has exited, scanned by
// scanSecrets with the hashes of this run's secrets (smoke vendor "secrets") and the made-up local dock key.
function secretsOnDisk(root, { hashes, raw }) {
  const found = [];
  const walk = (dir) => {
    let entries = [];
    try { entries = readdirSync(dir, { withFileTypes: true }); } catch { return; }
    for (const e of entries) {
      const full = join(dir, e.name);
      if (e.isDirectory()) { walk(full); continue; }
      if (!e.isFile()) continue;
      try {
        if (statSync(full).size > 64 * 1024 * 1024) continue;
        for (const hit of scanSecrets(readFileSync(full), { hashes, raw })) found.push(`${hit} in ${full.slice(root.length + 1)}`);
      } catch { /* unreadable: not ours to judge */ }
    }
  };
  walk(root);
  return found;
}

// Task 2.12: the long form of a path (8.3 short names resolved: a runner's %TEMP% is C:\Users\RUNNER~1\...), or null.
function longPath(p) {
  try { return realpathSync.native(p); } catch { return null; }
}

// Task 2.12: the app's own processes right now: certifried-studio.exe (`appPid`) and every process whose executable is
// inside the package's studio-engine folder (the job's node.exe and the helpers it starts). [{pid, name}]
async function appProcesses(appPid, engineDir) {
  const rows = parseProcessPaths(await ps('Get-CimInstance Win32_Process | Select-Object ProcessId,ParentProcessId,Name,ExecutablePath | ConvertTo-Json -Compress', 30000));
  const cache = new Map();
  const long = (p) => { if (!cache.has(p)) cache.set(p, longPath(p)); return cache.get(p); };
  return rows.filter((r) => r.ProcessId === appPid || (engineDir && r.ExecutablePath && isUnder(engineDir, long(r.ExecutablePath))))
    .map((r) => ({ pid: r.ProcessId, name: r.Name }));
}

// Task 2.12: one sample for appListenersCheck: the app's processes, their TCP listeners and their UDP endpoints.
async function listenerSample(when, appPid, engineDir) {
  const procs = await appProcesses(appPid, engineDir);
  const pids = procs.map((p) => Number(p.pid)).filter(Number.isInteger);
  const query = (cmd) => (pids.length ? ps(`${cmd} -ErrorAction SilentlyContinue | Where-Object { @(${pids.join(',')}) -contains $_.OwningProcess } | Select-Object LocalAddress,LocalPort,OwningProcess | ConvertTo-Json -Compress`, 30000).then(parseNetConnections) : []);
  return { when, procs, rows: await query('Get-NetTCPConnection -State Listen'), udp: await query('Get-NetUDPEndpoint') };
}

const SCRATCH_PREFIX = 'cf-smoke-pkg-';

// Only ever removes the mkdtemp directory this run created.
function removeScratch(root) {
  if (root && basename(root).startsWith(SCRATCH_PREFIX) && resolve(dirname(root)) === resolve(tmpdir())) {
    rmSync(root, { recursive: true, force: true });
  }
}

// Task 2.8: shell.readShortcut, through the bridge's own handler (smoke vendor read-shortcut), on a .lnk written here
// with Windows' own WScript.Shell.
async function readShortcutSmoke(client, dir) {
  const windows = process.env.SystemRoot || 'C:\\Windows';
  const want = {
    target: join(windows, 'System32', 'notepad.exe'), args: '--smoke "two words"', cwd: windows,
    description: 'CertiFried smoke shortcut', icon: join(windows, 'System32', 'shell32.dll'), iconIndex: 4,
  };
  const lnk = join(dir, 'smoke shortcut.lnk');
  const q = (v) => `'${String(v).replaceAll("'", "''")}'`;
  await ps(`$s=(New-Object -ComObject WScript.Shell).CreateShortcut(${q(lnk)}); $s.TargetPath=${q(want.target)}; $s.Arguments=${q(want.args)}; $s.WorkingDirectory=${q(want.cwd)}; $s.Description=${q(want.description)}; $s.IconLocation=${q(`${want.icon},${want.iconIndex}`)}; $s.Save()`);
  if (!existsSync(lnk)) return { pass: false, detail: 'the test .lnk could not be written' };
  const started = await smokeVendor(client, 'read-shortcut', { path: lnk });
  if (!started.started) return { pass: false, detail: 'the vendor did not start read-shortcut' };
  let reply = null;
  for (let i = 0; i < 40 && !reply; i++) {
    const r = await smokeVendor(client, 'read-shortcut-result');
    if (r.done) reply = r.reply;
    else await sleep(250);
  }
  return shortcutCheck(reply, want);
}

// Task 2.8, rule D01: while the app runs, a second copy started as the link handler hands the link over and exits 0
// without the "already running" box. The link (certifried-studio://smoke-test) is not a pairing link: Studio only
// brings its window up.
async function linkSecondCopy(client, exe, binDir) {
  const before = Number((await smokeVendor(client, 'links')).delivered) || 0;
  const t0 = Date.now();
  const copy = spawn(exe, ['--cf-link', 'certifried-studio://smoke-test'], { cwd: binDir, stdio: 'ignore', windowsHide: false });
  const exitCode = await Promise.race([
    new Promise((r) => { copy.once('exit', (code) => r(code)); copy.once('error', () => r(-1)); }),
    sleep(15000).then(() => null),
  ]);
  const ms = Date.now() - t0;
  if (exitCode === null && copy.pid) { await screenshotForCi('link-second-copy.png'); await killTree(copy.pid); }
  let after = before;
  for (let i = 0; i < 20 && after === before; i++) {
    after = Number((await smokeVendor(client, 'links')).delivered) || 0;
    if (after === before) await sleep(250);
  }
  return linkCopyCheck({ exitCode, before, after, ms });
}

// Task 2.9: the mic tap. A media source in the smoke scene plays fixtures/voice-hello.wav (Windows SAPI saying
// "hello", looped) and is muted in the mix: the tap must still hear it. mic.start goes through the bridge's own
// handler (smoke vendor mic-start: the pinned engine sends it only while Studio's voice commands are on). Then:
//   on            mic.state on and >= 10 PCM frames taken by the link for studio-engine
//   engine        Studio's own state (the dock probe's state:get): voice.mic 'on' and voice.level > 0, which only a
//                 decoded PCM frame sets (the engine's voice:level), so the frames reached the engine
//   rename        renaming the source: off/source_missing; renaming it back: on again, frames flow again
//   remove        removing it: off/source_missing; a new source with that name: on again, frames flow again
//   device-lost   the media stopped (no audio at all): error/DeviceLost within 3 s + a margin; played again: on
//   stop          mic.stop: off without a reason, and no more frames
const MIC_SOURCE = 'CF Smoke Voice';
async function micTapSmoke(client) {
  const steps = [];
  const step = (name, ok, detail) => { steps.push({ name, ok: !!ok, detail }); return !!ok; };
  const mic = async () => {
    const r = await smokeVendor(client, 'mic');
    return { frames: Number(r.frames) || 0, states: Array.isArray(r.states) ? r.states : [] };
  };
  // Waits until a state after index `since` matches (state, reason) and frames > minFrames.
  const waitState = async (since, state, reason, { minFrames = -1, ms = 10000 } = {}) => {
    const t0 = Date.now();
    let m = await mic();
    while (Date.now() - t0 < ms) {
      const hit = m.states.slice(since).some((s) => s?.state === state && (reason === null || (s?.reason ?? '') === reason));
      if (hit && m.frames > minFrames) return { ok: true, ms: Date.now() - t0, ...m };
      await sleep(200);
      m = await mic();
    }
    return { ok: false, ms: Date.now() - t0, ...m };
  };
  const last = (m) => JSON.stringify(m.states.slice(-3));
  const wav = join(HERE, 'fixtures', 'voice-hello.wav');
  const input = { inputName: MIC_SOURCE, inputKind: 'ffmpeg_source', inputSettings: { is_local_file: true, local_file: wav, looping: true } };
  // A removed source keeps its name until OBS has destroyed it: CreateInput is tried again for up to 5 s.
  const addSource = async () => {
    const scene = await client.request('GetCurrentProgramScene');
    for (let i = 0; ; i++) {
      try {
        await client.request('CreateInput', { sceneName: scene.currentProgramSceneName ?? scene.sceneName, ...input, sceneItemEnabled: true });
        break;
      } catch (e) {
        if (i >= 10) throw e;
        await sleep(500);
      }
    }
    await client.request('SetInputMute', { inputName: MIC_SOURCE, inputMuted: true });
  };
  try {
    if (!existsSync(wav)) { step('setup', false, `missing ${wav}`); return { steps, frames: 0 }; }
    await addSource();
    let m = await mic();
    if (!(await smokeVendor(client, 'mic-start', { deviceId: MIC_SOURCE })).started) {
      step('on', false, 'the vendor did not start mic.start');
      return { steps, frames: m.frames };
    }
    let r = await waitState(m.states.length, 'on', '', { minFrames: m.frames + 9, ms: 15000 });
    if (!step('on', r.ok, r.ok ? `on after ${r.ms} ms, ${r.frames} frames` : `states ${last(r)}, ${r.frames} frames`)) return { steps, frames: r.frames };

    // Studio itself: voice.mic and voice.level from state:get in the dock (the level only comes from decoded frames),
    // and (Task 2.10b, R25) the engine's own count of PCM frames it received (state.smoke.pcmFrames, CF_SMOKE only).
    let probe = null;
    let pcmFrames = null;
    const engineOk = () => probe?.mic === 'on' && Number(probe.level) > 0 && Number(pcmFrames) >= 10;
    for (let t0 = Date.now(); Date.now() - t0 < 15000;) {
      if ((await smokeVendor(client, 'probe')).started) {
        for (let t1 = Date.now(); Date.now() - t1 < 5000; await sleep(250)) {
          const p = await smokeVendor(client, 'probe-result');
          if (p.done) { probe = p.result?.voice ?? null; pcmFrames = p.result?.pcmFrames ?? null; break; }
        }
      }
      if (engineOk()) break;
      await sleep(500);
    }
    step('engine', engineOk(), `Studio's voice.mic ${probe?.mic ?? '?'}, level ${probe?.level ?? '?'}, engine counted ${pcmFrames ?? '?'} PCM frames (want >= 10)`);

    m = await mic();
    await client.request('SetInputName', { inputName: MIC_SOURCE, newInputName: `${MIC_SOURCE} (renamed)` });
    r = await waitState(m.states.length, 'off', 'source_missing', { ms: 5000 });
    if (step('rename', r.ok, r.ok ? 'off/source_missing' : `states ${last(r)}`)) {
      m = await mic();
      await client.request('SetInputName', { inputName: `${MIC_SOURCE} (renamed)`, newInputName: MIC_SOURCE });
      r = await waitState(m.states.length, 'on', '', { minFrames: m.frames + 5, ms: 10000 });
      step('rename-back', r.ok, r.ok ? `on again after ${r.ms} ms` : `states ${last(r)}, frames ${m.frames} -> ${r.frames}`);
    }

    m = await mic();
    await client.request('RemoveInput', { inputName: MIC_SOURCE });
    r = await waitState(m.states.length, 'off', 'source_missing', { ms: 5000 });
    if (step('remove', r.ok, r.ok ? 'off/source_missing' : `states ${last(r)}`)) {
      m = await mic();
      await addSource();
      r = await waitState(m.states.length, 'on', '', { minFrames: m.frames + 5, ms: 10000 });
      step('re-create', r.ok, r.ok ? `on again after ${r.ms} ms` : `states ${last(r)}, frames ${m.frames} -> ${r.frames}`);
    }

    m = await mic();
    await client.request('TriggerMediaInputAction', { inputName: MIC_SOURCE, mediaAction: 'OBS_WEBSOCKET_MEDIA_INPUT_ACTION_STOP' });
    r = await waitState(m.states.length, 'error', 'DeviceLost', { ms: 8000 });
    if (step('device-lost', r.ok, r.ok ? `error/DeviceLost after ${r.ms} ms` : `states ${last(r)}`)) {
      m = await mic();
      await client.request('TriggerMediaInputAction', { inputName: MIC_SOURCE, mediaAction: 'OBS_WEBSOCKET_MEDIA_INPUT_ACTION_RESTART' });
      r = await waitState(m.states.length, 'on', '', { minFrames: m.frames + 5, ms: 10000 });
      step('device-back', r.ok, r.ok ? `on again after ${r.ms} ms` : `states ${last(r)}, frames ${m.frames} -> ${r.frames}`);
    }

    m = await mic();
    await smokeVendor(client, 'mic-stop');
    r = await waitState(m.states.length, 'off', '', { ms: 5000 });
    await sleep(600);
    const after = await mic();
    await sleep(600);
    const later = await mic();
    step('stop', r.ok && later.frames === after.frames, r.ok ? `off; frames ${after.frames} -> ${later.frames} after 600 ms` : `states ${last(r)}`);
    return { steps, frames: later.frames };
  } catch (e) {
    step('error', false, e.message);
    return { steps, frames: (await mic().catch(() => ({ frames: 0 }))).frames };
  } finally {
    try { await client.request('RemoveInput', { inputName: MIC_SOURCE }); } catch { /* already gone */ }
  }
}

// Task 2.10: Studio's sounds through the bridge's native player. The voice fixture is put in Studio's own Sounds folder
// (<config root>\studio\Sounds, served by studio-engine's /sounds/ to the bridge's session cookie); the vendor's
// sound-play sends sound.play for it at volume 0 on the default device through the bridge's own handler.
async function soundSmoke(client, configRoot) {
  const dir = join(configRoot, 'studio', 'Sounds');
  mkdirSync(dir, { recursive: true });
  copyFileSync(join(HERE, 'fixtures', 'voice-hello.wav'), join(dir, 'cf-smoke-sound.wav'));
  const sound = async () => {
    const r = await smokeVendor(client, 'sound');
    return { decoded: Number(r.decoded) || 0, events: Array.isArray(r.events) ? r.events : [] };
  };
  // Plays `name` as `id`; waits up to `ms` for its end (ended or error), then 1 s more for anything after it.
  const playOne = async (name, id, ms) => {
    const t0 = Date.now();
    if (!(await smokeVendor(client, 'sound-play', { name, id })).started) return { events: [], decoded: 0, ms: 0 };
    let s = await sound();
    const mine = () => s.events.filter((e) => e?.id === id);
    while (Date.now() - t0 < ms && !mine().some((e) => e?.event !== 'sound.started')) {
      await sleep(100);
      s = await sound();
    }
    const took = Date.now() - t0;
    await sleep(1000);
    s = await sound();
    return { events: mine(), decoded: s.decoded, ms: took };
  };
  const played = await playOne('cf-smoke-sound.wav', 'smoke-sound-1', 15000);
  const missing = await playOne('cf-smoke-missing.wav', 'smoke-sound-2', 10000);
  return { played, missing };
}

// Task 2.11: the bridge turns obs-websocket's server and auth on and makes a password at obs_module_load (the fixture has
// none). Waits for config.json to say so; the password is only used to connect, never printed.
async function waitForWsConfig(file, child, totalMs = 30000) {
  const deadline = Date.now() + totalMs;
  let last = { ok: false, detail: 'config.json not read yet' };
  while (Date.now() < deadline && child.exitCode === null) {
    try { last = wsConfigReady(readFileSync(file, 'utf8')); } catch (e) { last = { ok: false, detail: `config.json: ${e.code ?? 'unreadable'}` }; }
    if (last.ok) return last;
    await sleep(250);
  }
  return last;
}

// Task 2.11: obs-websocket refuses a wrong password and no password (auth is really on).
async function wrongPasswordRefused() {
  const refused = async (password) => {
    try { const c = await connectObs({ url: 'ws://127.0.0.1:4455', password }, { timeoutMs: 5000 }); c.close(); return false; } catch { return true; }
  };
  return (await refused(`wrong-${makePassword()}`)) && (await refused(''));
}

// Task 2.11 (rules M01, M02): Electron Studio's sign, held by this test: its mutex, from a PowerShell that keeps it until
// its stdin gets a line.
async function holdElectronMutex() {
  const script = "$m = New-Object System.Threading.Mutex($false, 'Local\\CertiFriedStudio-Electron'); [Console]::Out.WriteLine('held'); [Console]::Out.Flush(); [void][Console]::In.ReadLine(); $m.Dispose()";
  const holder = spawn('powershell.exe', ['-NoProfile', '-NonInteractive', '-Command', script], { stdio: ['pipe', 'pipe', 'ignore'], windowsHide: true });
  const gone = new Promise((r) => { holder.once('exit', r); holder.once('error', r); });
  try {
    await new Promise((res, rej) => {
      let out = '';
      const timer = setTimeout(() => rej(new Error('the mutex holder did not start within 20 s')), 20000);
      holder.stdout.on('data', (d) => { out += d; if (out.includes('held')) { clearTimeout(timer); res(); } });
      gone.then(() => { clearTimeout(timer); rej(new Error('the mutex holder ended early')); });
    });
  } catch (e) { await killTree(holder.pid); throw e; }
  return {
    what: 'Local\\CertiFriedStudio-Electron held',
    release: async () => {
      try { holder.stdin.end('\n'); } catch { /* already gone */ }
      if (!(await Promise.race([gone.then(() => true), sleep(5000).then(() => false)]))) await killTree(holder.pid);
    },
  };
}

// Task 2.11 (rule M01): Electron Studio 0.2.31 and older have no mutex; a process named "CertiFried Studio.exe" (here a
// copy of Windows' PING.EXE in this run's scratch folder, pinging the loopback) stands in for it.
async function fakeElectronProcess(dir) {
  mkdirSync(dir, { recursive: true });
  const fake = join(dir, 'CertiFried Studio.exe');
  copyFileSync(join(process.env.SystemRoot ?? 'C:\\Windows', 'System32', 'PING.EXE'), fake);
  const p = spawn(fake, ['-n', '60', '127.0.0.1'], { stdio: 'ignore', windowsHide: true });
  const gone = new Promise((r) => { p.once('exit', r); p.once('error', r); });
  await sleep(500);
  if (p.exitCode !== null || !p.pid) throw new Error('the stand-in "CertiFried Studio.exe" did not keep running');
  return {
    what: 'a process named CertiFried Studio.exe',
    release: async () => {
      try { p.kill(); } catch { /* already gone */ }
      if (!(await Promise.race([gone.then(() => true), sleep(5000).then(() => false)]))) await killTree(p.pid);
    },
  };
}

// Task 2.11 (rules M01, M02): with Electron Studio's sign in place (`blocker`), the app shows only its refusal box,
// titled "CertiFried Studio", never the main window. The box is closed as a person would (CloseMainWindow); the app
// must then exit 0, having written no log (OBS never started). Started without --multi, like a person would, so OBS's
// crash sentinel is made (<config root>\.sentinel\run_<uuid>, by the OBSApp before the refusal) and must be gone
// again: a refused start must not make the next start ask about an unclean shutdown.
async function refusedStart(exe, binDir, configRoot, blocker) {
  const logsDir = join(configRoot, 'logs');
  const sentinelDir = join(configRoot, '.sentinel');
  const countLogs = () => (existsSync(logsDir) ? readdirSync(logsDir).filter((f) => f.endsWith('.txt')).length : 0);
  const sentinels = () => (existsSync(sentinelDir) ? readdirSync(sentinelDir).filter((f) => f.startsWith('run_')).length : 0);
  let held;
  try { held = await blocker(); } catch (e) { return { pass: false, detail: `could not set up: ${e.message}` }; }
  const logsBefore = countLogs();
  const titles = new Set();
  let exitCode = null;
  const sentinelsBefore = sentinels();
  const app = spawn(exe, ['--profile', 'Smoke', '--collection', 'Smoke'], { cwd: binDir, stdio: 'ignore', windowsHide: false });
  const exited = new Promise((r) => { app.once('exit', (code) => r(code)); app.once('error', () => r(-1)); });
  const title = async () => {
    try { return (await ps(`(Get-Process -Id ${app.pid} -ErrorAction SilentlyContinue).MainWindowTitle`)).trim(); } catch { return ''; }
  };
  try {
    const deadline = Date.now() + 30000;
    let box = false;
    while (!box && Date.now() < deadline && app.exitCode === null) {
      const t = await title();
      if (t) titles.add(t);
      box = t === 'CertiFried Studio';
      if (!box) await sleep(300);
    }
    if (box) {
      await sleep(1000); // nothing else may follow
      const t = await title();
      if (t) titles.add(t);
      try { await ps(`(Get-Process -Id ${app.pid}).CloseMainWindow() | Out-Null`); } catch { /* already gone */ }
    }
    exitCode = await Promise.race([exited, sleep(15000).then(() => null)]);
  } finally {
    if (app.exitCode === null && app.pid) {
      await screenshotForCi('refused-start-still-running.png');
      await killTree(app.pid);
      await Promise.race([exited, sleep(5000)]);
    }
    await held.release();
  }
  return refusalCheck({
    titles: [...titles], exitCode, newLogs: countLogs() - logsBefore, blocker: held.what,
    sentinel: { ran: existsSync(sentinelDir), before: sentinelsBefore, left: sentinels() },
  });
}

// Task 3.4: the DLL file names in the package (at most 4096), the app's own modules for guard-elevation.
function packageDlls(dir) {
  const out = [];
  const walk = (d) => {
    let entries = [];
    try { entries = readdirSync(d, { withFileTypes: true }); } catch { return; }
    for (const e of entries) {
      if (out.length >= 4096) return;
      if (e.isDirectory()) walk(join(d, e.name));
      else if (e.isFile() && e.name.toLowerCase().endsWith('.dll')) out.push(e.name);
    }
  };
  walk(dir);
  return out;
}

// Task 3.4: Help > Create diagnostics file (bridge vendor "diagnostics": the zip goes to <config root>\diagnostics-smoke).
// Planted first, all made up for this run: a Studio secret sealed with DPAPI into studio\secrets.json (untagged, the form
// studio-engine reads as DPAPI), and a crash report that leaks it, the websocket password, a stream key in an rtmp URL and
// an oauth token. The zip must hold the fixed files and the crash report and none of those values. Both plants are
// removed again afterwards.
async function diagnosticsSmoke(client, configRoot, wsPassword) {
  const alnum = (n) => {
    const abc = 'abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789';
    return [...randomBytes(n)].map((b) => abc[b % abc.length]).join('');
  };
  const studioSecret = alnum(28);
  const streamKey = `live_${100000000 + (randomBytes(4).readUInt32LE() % 899999999)}_${alnum(30)}`;
  const oauth = alnum(30);
  const marker = `smoke-diagnostics-${alnum(8)}`;
  const crashName = 'Crash 2099-12-31 23-59-59.txt';
  const crash = join(configRoot, 'crashes', crashName);
  const secretsFile = join(configRoot, 'studio', 'secrets.json');
  const hadSecrets = existsSync(secretsFile);
  const plantedKey = 'cf-smoke-diagnostics';
  try {
    const sealed = (await ps(`Add-Type -AssemblyName System.Security; [Convert]::ToBase64String([Security.Cryptography.ProtectedData]::Protect([Text.Encoding]::UTF8.GetBytes('${studioSecret}'), $null, 'CurrentUser'))`)).trim();
    let secrets = {};
    try { secrets = JSON.parse(readFileSync(secretsFile, 'utf8')); } catch { secrets = {}; }
    secrets[plantedKey] = sealed;
    mkdirSync(dirname(secretsFile), { recursive: true });
    writeFileSync(secretsFile, JSON.stringify(secrets, null, 2));
    mkdirSync(dirname(crash), { recursive: true });
    writeFileSync(crash, `Unhandled exception: c0000005\r\n${marker}\r\nws ${wsPassword}\r\nstudio ${studioSecret}\r\n` +
      `rtmp://live.twitch.tv/app/${streamKey}\r\nPASS oauth:${oauth}\r\n`);

    const started = await smokeVendor(client, 'diagnostics');
    if (!started.started) return { pass: false, detail: 'the diagnostics request did not start' };
    let res = null;
    for (let i = 0; i < 120 && !res?.done; i++) {
      await sleep(250);
      res = await smokeVendor(client, 'diagnostics-result');
    }
    const result = res?.done ? res.result : null;
    let zipText = '';
    try { if (result?.file) zipText = readFileSync(result.file).toString('latin1'); } catch { zipText = ''; }
    return diagnosticsCheck({ result, zipText, secrets: [wsPassword, studioSecret, streamKey, oauth], crashName, marker });
  } finally {
    try { rmSync(crash, { force: true }); } catch { /* gone */ }
    try {
      if (!hadSecrets) rmSync(secretsFile, { force: true });
      else {
        const secrets = JSON.parse(readFileSync(secretsFile, 'utf8'));
        delete secrets[plantedKey];
        writeFileSync(secretsFile, JSON.stringify(secrets, null, 2));
      }
    } catch { /* leave it */ }
  }
}

// Task 3.4 (rules E01, E02): the hand-off "Restart elevated" relies on. Malformed --cf-wait-pid command lines start
// nothing and exit 0. Then the app runs (first copy) and a second copy is started as "<exe> --cf-wait-pid=<its pid>",
// exactly as the guard starts the elevated one (here not elevated: no UAC on CI either way): it waits with no window and
// no log; the first copy is closed like a person would; the second then starts, never showing "already running".
async function handoffSmoke(exe, binDir, configRoot, version) {
  const logsDir = join(configRoot, 'logs');
  const countLogs = () => (existsSync(logsDir) ? readdirSync(logsDir).filter((f) => f.endsWith('.txt')).length : 0);
  const titleOf = async (pid) => {
    try { return (await ps(`(Get-Process -Id ${pid} -ErrorAction SilentlyContinue).MainWindowTitle`)).trim(); } catch { return ''; }
  };
  const exitOf = (p) => new Promise((r) => { if (p.exitCode !== null) r(p.exitCode); p.once('exit', (code) => r(code)); p.once('error', () => r(-1)); });
  const malformed = [];
  for (const argv of [['--cf-wait-pid=12x'], ['--cf-wait-pid=4', '--startrecording']]) {
    const before = countLogs();
    const p = spawn(exe, argv, { cwd: binDir, stdio: 'ignore', windowsHide: false });
    const exitCode = await Promise.race([exitOf(p), sleep(15000).then(() => null)]);
    if (exitCode === null && p.pid) await killTree(p.pid);
    malformed.push({ args: argv.join(' '), exitCode, newLogs: countLogs() - before });
  }

  const first = spawn(exe, ['--profile', 'Smoke', '--collection', 'Smoke'], { cwd: binDir, stdio: 'ignore', windowsHide: false });
  const firstExit = exitOf(first);
  let second = null;
  const titles = [];
  let title = '';
  let waited = null;
  let firstExited = false;
  try {
    if (!titleOk(await waitForTitle(first, version, 60000), version)) return { pass: false, detail: 'the first copy did not start' };
    await sleep(3000); // its plugins and engine settle
    const before = countLogs();
    second = spawn(exe, [`--cf-wait-pid=${first.pid}`], { cwd: binDir, stdio: 'ignore', windowsHide: false });
    await sleep(4000);
    waited = { alive: second.exitCode === null, newLogs: countLogs() - before, title: await titleOf(second.pid) };
    try { await ps(`(Get-Process -Id ${first.pid}).CloseMainWindow() | Out-Null`); } catch { /* gone */ }
    firstExited = await Promise.race([firstExit.then(() => true), sleep(30000).then(() => false)]);
    const deadline = Date.now() + 60000;
    while (Date.now() < deadline && second.exitCode === null) {
      const t = await titleOf(second.pid);
      if (t) titles.push(t);
      if (titleOk(t, version)) { title = t; break; }
      await sleep(500);
    }
  } finally {
    for (const p of [second, first]) {
      if (!p || p.exitCode !== null || !p.pid) continue;
      try { await ps(`(Get-Process -Id ${p.pid}).CloseMainWindow() | Out-Null`); } catch { /* gone */ }
      const ended = await Promise.race([exitOf(p).then(() => true), sleep(30000).then(() => false)]);
      if (!ended) { await screenshotForCi('handoff-still-running.png'); await killTree(p.pid); }
    }
  }
  return handoffCheck({ malformed, waited, firstExited, title, titles, version });
}

async function run(args) {
  const checks = [];
  const add = (name, pass, detail) => checks.push({ name, pass: !!pass, detail });
  const scratchRoot = mkdtempSync(join(tmpdir(), SCRATCH_PREFIX));
  try {
    const src = resolve(args.packageDir);
    const pkg = join(scratchRoot, 'package');
    cpSync(src, pkg, { recursive: true });
    // The fixture's obs-websocket config.json has no password, auth off and the server off: the bridge must fix all three.
    const { configRoot, recordingsDir } = prepareFixture({ packageDir: pkg, fixtureDir: join(HERE, 'fixture') });
    const binDir = join(pkg, 'bin', '64bit');
    const exe = join(binDir, 'certifried-studio.exe');
    if (!existsSync(exe)) throw new Error(`missing ${exe}`);
    const exeSha256 = createHash('sha256').update(readFileSync(exe)).digest('hex');
    let version = 'unknown';
    try { version = JSON.parse(readFileSync(join(pkg, 'certifried-manifest.json'), 'utf8')).version ?? 'unknown'; } catch { /* manifest optional */ }

    // Task 2.12: the package's studio-engine folder in its long form (listeners-loopback, engine-gone-after-exit).
    const engineDir = longPath(join(pkg, 'studio-engine'));
    const listenerSamples = [];
    const sampleListeners = async (when) => {
      try { listenerSamples.push(await listenerSample(when, child.pid, engineDir)); } catch (e) { console.error(`smoke: listener sample ${when}: ${e.message}`); }
    };

    let studioTitle = null;
    try { studioTitle = htmlTitle(readFileSync(join(pkg, 'studio-engine', 'app', 'src', 'renderer', 'index.html'), 'utf8')); } catch { /* no engine: the dock check fails */ }

    // The app refuses to start alongside Electron Studio (Task 2.11): say so plainly instead of failing every check.
    if ((await ps("@(Get-Process -Name 'CertiFried Studio' -ErrorAction SilentlyContinue).Count")).trim() !== '0') {
      throw new Error('Electron "CertiFried Studio" is running: quit it from its tray icon first (the app refuses to start alongside it)');
    }

    // CF_SMOKE=1: the bridge registers its smoke vendor (certifried-smoke); a normal start never has it.
    // Task 5.4: CF_SMOKE_VEYRA_SESSION points the Veyra source at the test producer's session (CF_SMOKE=1 only).
    let secretHashes = new Set();
    let localKey = null;
    const veyraSession = randomBytes(8).toString('hex');
    let veyraResult = null;
    const child = spawn(exe, ['--multi', '--profile', 'Smoke', '--collection', 'Smoke'], { cwd: binDir, stdio: 'ignore', windowsHide: false, env: { ...process.env, CF_SMOKE: '1', CF_SMOKE_VEYRA_SESSION: veyraSession } });
    let spawnError = null;
    child.on('error', (e) => { spawnError = e; });
    const exited = new Promise((r) => { child.once('exit', r); child.once('error', r); });
    const sampler = startNetSampler(child.pid);
    let client = null;
    try {
      // 2 websocket, with the password the bridge made (22 ws-password below)
      const wsConfig = await waitForWsConfig(join(configRoot, 'plugin_config', 'obs-websocket', 'config.json'), child);
      try {
        if (!wsConfig.ok) throw new Error(`obs-websocket's config.json was not made ready: ${wsConfig.detail}`);
        // One 60 s budget for connecting and for OBS to finish loading (obs-websocket answers 207 until then).
        const wsDeadline = Date.now() + 60000;
        client = await connectWithRetries({ url: 'ws://127.0.0.1:4455', password: wsConfig.password }, child, 60000);
        const v = await requestWhenReady(client, 'GetVersion', child, wsDeadline);
        add('websocket', typeof v.obsVersion === 'string' || typeof v.obsWebSocketVersion === 'string', 'GetVersion returned no version');
      } catch (e) { add('websocket', false, spawnError ? `spawn failed: ${spawnError.code ?? 'error'}` : e.message); }

      // 22 ws-password, 23 ws-loopback (Task 2.11; rules W01, W02)
      try {
        const r = wsPasswordCheck({ config: wsConfig, connected: !!client, wrongRefused: client ? await wrongPasswordRefused() : false });
        add('ws-password', r.pass, r.detail);
        console.log(`smoke: ws-password: ${r.detail}`);
      } catch (e) { add('ws-password', false, e.message); }
      try {
        const rows = parseNetConnections(await ps(`Get-NetTCPConnection -State Listen -OwningProcess ${child.pid} -ErrorAction SilentlyContinue | Select-Object LocalAddress,LocalPort | ConvertTo-Json -Compress`));
        const r = listenersCheck(rows, 4455);
        add('ws-loopback', r.pass, r.detail);
        console.log(`smoke: ws-loopback: ${r.detail}`);
      } catch (e) { add('ws-loopback', false, e.message); }

      // 3 title
      const title = await waitForTitle(child, version);
      add('title', titleOk(title, version), `title was "${title}" (expected "CertiFried Studio ${version} - ...")`);

      if (client) {
        // 4 record, 5 stats; Task 3.3: the guard's state while recording (guard-live-safety below)
        let guardDuring = null;
        let frontendDuring = null;
        try {
          await client.request('StartRecord');
          const recordStart = Date.now();
          guardDuring = await guardStateWhen(client, (s) => s?.recording === true);
          // While recording, certifried_reset_outputs must refuse (it is asked to rebuild only now).
          if (guardDuring?.recording === true) frontendDuring = await guardFrontendProbe(client, true);
          await sleep(Math.max(0, 10000 - (Date.now() - recordStart)));
          const stop = await client.request('StopRecord');
          const out = stop.outputPath;
          let size = 0; let head = Buffer.alloc(0);
          for (let i = 0; i < 20 && out; i++) {
            if (existsSync(out)) { size = statSync(out).size; if (size > 0) { head = readHead(out, 16); break; } }
            await sleep(500);
          }
          add('record', out && size > 100 * 1024 && isHybridMp4Header(head), `outputPath=${out ? 'set' : 'missing'} size=${size} ftyp=${isHybridMp4Header(head)}`);
        } catch (e) { add('record', false, e.message); }
        try {
          const s = await client.request('GetStats');
          add('stats', s.renderTotalFrames > 250, `renderTotalFrames=${s.renderTotalFrames}`);
        } catch (e) { add('stats', false, e.message); }
        await waitRecordStopped(client);

        // 28 guard-live-safety, 29 guard-dock, 30 guard-latest, 31 guard-frontend (Task 3.3): canApply(switch_encoder) was false while the
        // recording ran and is true once no output is busy; the Performance dock exists and shows the monitor;
        // performance_guard_latest answers {facts, findings[]} (ruling R6).
        try {
          const guardAfter = await guardStateWhen(client, (s) => s?.busy === false);
          const live = guardLiveSafetyCheck({ during: guardDuring, after: guardAfter });
          add('guard-live-safety', live.pass, live.detail);
          console.log(`smoke: guard-live-safety: ${live.detail}`);
          const dock = guardDockCheck(guardAfter);
          add('guard-dock', dock.pass, dock.detail);
          console.log(`smoke: guard-dock: ${dock.detail}`);
          const front = guardFrontendCheck({ during: frontendDuring, after: await guardFrontendProbe(client, false) });
          add('guard-frontend', front.pass, front.detail);
          console.log(`smoke: guard-frontend: ${front.detail}`);
        } catch (e) { add('guard-live-safety', false, e.message); add('guard-dock', false, e.message); add('guard-frontend', false, e.message); }
        try {
          const r = guardLatestCheck(await guardVendor(client, 'latest'));
          add('guard-latest', r.pass, r.detail);
          console.log(`smoke: guard-latest: ${r.detail}`);
        } catch (e) { add('guard-latest', false, e.message); }
        // guard-elevation (Task 3.4): the GPU priority line, Restart elevated offered only when it would help, the plugins view.
        try {
          const r = guardElevationCheck(await guardVendor(client, 'elevation'), packageDlls(pkg));
          add('guard-elevation', r.pass, r.detail);
          console.log(`smoke: guard-elevation: ${r.detail}`);
        } catch (e) { add('guard-elevation', false, e.message); }

        // 11 studio-dock (Task 2.7)
        try {
          const r = await studioDockCheck(client, child, studioTitle);
          add('studio-dock', r.pass, r.detail);
          console.log(`smoke: studio-dock: ${r.detail}`);
          await screenshotForCi('studio-dock.png'); // CI diagnostics only
        } catch (e) { add('studio-dock', false, e.message); }
        await sampleListeners('engine started');

        // 14 tray-items, 15 server-docks (Task 2.7)
        try {
          const r = trayCheck(await smokeVendor(client, 'dock'));
          add('tray-items', r.pass, r.detail);
          console.log(`smoke: tray-items: ${r.detail}`);
        } catch (e) { add('tray-items', false, e.message); }
        try {
          const r = await serverDocksSmoke(client, configRoot);
          add('server-docks', r.pass, r.detail);
          console.log(`smoke: server-docks: ${r.detail}`);
        } catch (e) { add('server-docks', false, e.message); }

        // 10 engine-crash-while-output-active
        try {
          const r = await engineCrashWhileRecording(client, child, join(configRoot, 'logs'), recordingsDir);
          add('engine-crash-while-output-active', r.pass, r.detail);
          console.log(`smoke: engine-crash-while-output-active: ${r.detail}`); // the timings, also when it passes
        } catch (e) {
          add('engine-crash-while-output-active', false, e.message);
          try { await client.request('StopRecord'); } catch { /* not recording */ }
          await waitRecordStopped(client);
        }

        // 12 studio-dock-after-restart (Task 2.7): the restarted engine has a new port and token; the same dock
        // opens /auth again and Studio works in it.
        try {
          const r = await studioDockCheck(client, child, studioTitle, 30000);
          add('studio-dock-after-restart', r.pass, r.detail);
          console.log(`smoke: studio-dock-after-restart: ${r.detail}`);
        } catch (e) { add('studio-dock-after-restart', false, e.message); }
        await sampleListeners('engine restarted');
        // 16 server-docks-local (Task 2.7 fix round 1)
        try {
          const r = await localDocksSmoke(client);
          localKey = r.key;
          add('server-docks-local', r.pass, r.detail);
          console.log(`smoke: server-docks-local: ${r.detail}`);
        } catch (e) { add('server-docks-local', false, e.message); }
        // 17 read-shortcut, 18 link-second-copy (Task 2.8)
        try {
          const r = await readShortcutSmoke(client, scratchRoot);
          add('read-shortcut', r.pass, r.detail);
          console.log(`smoke: read-shortcut: ${r.detail}`);
        } catch (e) { add('read-shortcut', false, e.message); }
        try {
          const r = await linkSecondCopy(client, exe, binDir);
          add('link-second-copy', r.pass, r.detail);
          console.log(`smoke: link-second-copy: ${r.detail}`);
        } catch (e) { add('link-second-copy', false, e.message); }
        // 19 mic-tap (Task 2.9)
        try {
          const r = micTapCheck(await micTapSmoke(client));
          add('mic-tap', r.pass, r.detail);
          console.log(`smoke: mic-tap: ${r.detail}`);
        } catch (e) { add('mic-tap', false, e.message); }
        // 20 sound (Task 2.10)
        try {
          const r = soundCheck(await soundSmoke(client, configRoot));
          add('sound', r.pass, r.detail);
          console.log(`smoke: sound: ${r.detail}`);
        } catch (e) { add('sound', false, e.message); }
        // 21 engine-job (Task 2.10b, B.6)
        try {
          const r = engineJobCheck(await engineJobSmoke(client, child, join(configRoot, 'logs')));
          add('engine-job', r.pass, r.detail);
          console.log(`smoke: engine-job: ${r.detail}`);
        } catch (e) { add('engine-job', false, e.message); }
        // veyra-source (Task 5.4): only with --veyra-producer (the test producer exe from the plugin tests' build).
        if (args.veyraProducer) {
          try {
            veyraResult = await veyraSourceSmoke(client, resolve(args.veyraProducer), veyraSession);
            console.log(`smoke: veyra-source: running=${JSON.stringify(veyraResult.running)} stopped=${JSON.stringify(veyraResult.stopped)}`);
          } catch (e) { veyraResult = { running: null, stopped: null, detail: e.message }; }
        }
        // diagnostics (Task 3.4): Help > Create diagnostics file, with planted secrets that must not be in the zip.
        try {
          const r = await diagnosticsSmoke(client, configRoot, wsConfig?.password ?? '');
          add('diagnostics', r.pass, r.detail);
          console.log(`smoke: diagnostics: ${r.detail}`);
        } catch (e) { add('diagnostics', false, e.message); }
        // 26 listeners-loopback (Task 2.12): the samples above, and one now (mic, sound and the helper have run)
        await sampleListeners('before exit');
        {
          const r = appListenersCheck(listenerSamples);
          add('listeners-loopback', r.pass, r.detail);
          console.log(`smoke: listeners-loopback: ${r.detail}`);
        }
        // this run's tokens and dock keys, as hashes, for no-secrets-on-disk
        try { secretHashes = new Set(vendorList((await smokeVendor(client, 'secrets')).hashes, 'sha256')); } catch { /* reported below */ }
        // Give the UI a moment to see the stop signal before the window is closed.
        await sleep(2000);
      } else {
        add('record', false, 'no websocket'); add('stats', false, 'no websocket');
        add('guard-live-safety', false, 'no websocket'); add('guard-dock', false, 'no websocket'); add('guard-latest', false, 'no websocket'); add('guard-frontend', false, 'no websocket'); add('guard-elevation', false, 'no websocket'); add('diagnostics', false, 'no websocket');
        add('studio-dock', false, 'no websocket');
        add('tray-items', false, 'no websocket'); add('server-docks', false, 'no websocket');
        add('engine-crash-while-output-active', false, 'no websocket');
        add('studio-dock-after-restart', false, 'no websocket');
        add('server-docks-local', false, 'no websocket');
        add('read-shortcut', false, 'no websocket'); add('link-second-copy', false, 'no websocket');
        add('mic-tap', false, 'no websocket'); add('sound', false, 'no websocket'); add('engine-job', false, 'no websocket');
        add('listeners-loopback', false, 'no websocket');
      }

      // 9 clean-exit
      if (client) client.close();
      try { await ps(`(Get-Process -Id ${child.pid}).CloseMainWindow() | Out-Null`); } catch { /* process may already be gone */ }
      const exitedClean = child.exitCode !== null || await Promise.race([exited.then(() => true), sleep(30000).then(() => false)]);
      add('clean-exit', exitedClean && !spawnError, 'process still running 30 s after CloseMainWindow (killed)');

      // 27 engine-gone-after-exit (Task 2.12): after the graceful exit, no process from the package's studio-engine folder
      // (the job's node.exe, its helpers) within 10 s.
      try {
        const seen = new Set(listenerSamples.flatMap((s) => s.procs.filter((p) => p.pid !== child.pid).map((p) => p.pid))).size;
        let left = [];
        let ms = 0;
        if (exitedClean) {
          const t0 = Date.now();
          for (;;) {
            left = (await appProcesses(-1, engineDir)).map((p) => ({ ProcessId: p.pid, Name: p.name }));
            ms = Date.now() - t0;
            if (!left.length || ms > 10000) break;
            await sleep(500);
          }
        }
        const r = engineGoneCheck({ exited: exitedClean && !spawnError, seen, left, ms });
        add('engine-gone-after-exit', r.pass, r.detail);
        console.log(`smoke: engine-gone-after-exit: ${r.detail}`);
      } catch (e) { add('engine-gone-after-exit', false, e.message); }
    } finally {
      sampler.stop();
      if (child.exitCode === null && child.pid) {
        await screenshotForCi('still-running-before-kill.png');
        await killTree(child.pid); await Promise.race([exited, sleep(5000)]);
      }
    }

    // 8 no-network
    const off = [...new Set(sampler.offenders)];
    add('no-network', off.length === 0 && sampler.samples() >= 5, off.length ? `non-loopback: ${off.join(', ')}` : `only ${sampler.samples()} samples taken`);

    // 13 no-secrets-on-disk (Task 2.7), after the app is gone. At least the two engine tokens (before and after the
    // crash) and the made-up keys must have been reported, or the scan would prove nothing.
    const secrets = secretsOnDisk(configRoot, { hashes: secretHashes, raw: localKey ? [localKey] : [] });
    add('no-secrets-on-disk', secrets.length === 0 && secretHashes.size >= 4,
      secrets.length ? secrets.slice(0, 5).join(' | ') : `only ${secretHashes.size} secrets reported by the bridge`);
    console.log(`smoke: no-secrets-on-disk: ${secrets.length} found, ${secretHashes.size} secrets of this run checked`);

    // 1 portable-config
    const logsDir = join(configRoot, 'logs');
    const log = newestLog(logsDir);
    // CI: keep the app logs (CF_SMOKE_LOG_DIR), which the scratch cleanup below deletes. Never affects the result.
    if (process.env.CF_SMOKE_LOG_DIR) {
      for (const sub of ['logs', 'crashes']) {
        if (!existsSync(join(configRoot, sub))) continue;
        try { cpSync(join(configRoot, sub), join(resolve(process.env.CF_SMOKE_LOG_DIR), sub), { recursive: true }); } catch (e) { console.error(`smoke: could not copy ${sub}: ${e.message}`); }
      }
    }
    add('portable-config', !!log && !existsSync(join(pkg, 'config', 'obs-studio')), log ? 'config/obs-studio was created' : `no log in ${logsDir}`);

    // 6 bridge-loaded, 7 modules
    const allow = parseAllowList(readFileSync(join(HERE, 'fixture', 'allowed-module-failures.txt'), 'utf8'));
    const res = log ? checkLog(readFileSync(log, 'utf8'), allow) : { bridgeLoaded: false, moduleFailures: ['no log'] };
    add('bridge-loaded', res.bridgeLoaded, 'no "[certifried-bridge] loaded " line in the log');
    add('modules', res.moduleFailures.length === 0, res.moduleFailures.slice(0, 5).join(' | '));

    // guard-facts (Task 3.2): the performance guard logged its PC facts once, with a GPU name.
    const facts = log ? guardFactsCheck(readFileSync(log, 'utf8')) : { pass: false, detail: 'no log' };
    add('guard-facts', facts.pass, facts.detail);
    console.log(`smoke: guard-facts: ${facts.detail}`);

    // module-notice (Task 4.2): the fixture's scene uses a module turned off in Plugin Manager: one notice line.
    const notice = log ? moduleNoticeCheck(readFileSync(log, 'utf8')) : { pass: false, detail: 'no log' };
    add('module-notice', notice.pass, notice.detail);
    console.log(`smoke: module-notice: ${notice.detail}`);

    // portable-updater (final review I3): this portable copy's updater never downloads or starts Setup.
    const portableUpd = log ? portableUpdaterCheck(readFileSync(log, 'utf8')) : { pass: false, detail: 'no log' };
    add('portable-updater', portableUpd.pass, portableUpd.detail);
    console.log(`smoke: portable-updater: ${portableUpd.detail}`);

    // veyra-source (Task 5.4): the header's size and 60 frames, then the status frame with every handle released, and
    // nothing logged by the source.
    if (args.veyraProducer) {
      const r = veyraResult?.detail && !veyraResult.running
        ? { pass: false, detail: veyraResult.detail }
        : veyraSourceCheck({ running: veyraResult?.running, stopped: veyraResult?.stopped, log: log ? readFileSync(log, 'utf8') : '', ...VEYRA_SMOKE_SIZE });
      add('veyra-source', r.pass, r.detail);
      console.log(`smoke: veyra-source: ${r.detail}`);
    }

    // 24 refused-electron-mutex, 25 refused-electron-process (Task 2.11; rules M01, M02), after the app has gone.
    for (const [name, blocker] of [
      ['refused-electron-mutex', holdElectronMutex],
      ['refused-electron-process', () => fakeElectronProcess(join(scratchRoot, 'electron-studio'))],
    ]) {
      try {
        const r = await refusedStart(exe, binDir, configRoot, blocker);
        add(name, r.pass, r.detail);
        console.log(`smoke: ${name}: ${r.detail}`);
      } catch (e) { add(name, false, e.message); }
    }
    // handoff (Task 3.4; rules E01, E02): Restart elevated's hand-off, after everything else (it starts the app twice).
    try {
      const r = await handoffSmoke(exe, binDir, configRoot, version);
      add('handoff', r.pass, r.detail);
      console.log(`smoke: handoff: ${r.detail}`);
    } catch (e) { add('handoff', false, e.message); }
    return { checks, version, exeSha256 };
  } finally {
    removeScratch(scratchRoot);
  }
}

async function main() {
  const args = parseArgs(process.argv.slice(2));
  const { checks, version, exeSha256 } = await run(args);
  const rep = formatReport(checks);
  for (const l of rep.lines) console.log(l);
  for (const d of rep.details) console.log(`  ${d}`);
  if (args.attachTo && !rep.ok) {
    console.log('not attaching: RESULT is FAIL');
  } else if (args.attachTo) {
    const dir = mkdtempSync(join(tmpdir(), 'cf-smoke-out-')).replaceAll('\\', '/');
    const cmd = attachCommand(args.attachTo, dir);
    writeFileSync(cmd.file, smokeFileText(rep.lines, { version, exeSha256 }));
    await new Promise((res) => execFile('gh', cmd.args, { windowsHide: true }, (err) => {
      console.log(err ? `attach failed: ${err.code ?? 'error'}` : `attached ${cmd.file.split('/').pop()} to ${args.attachTo}`);
      res();
    }));
  }
  process.exit(rep.ok ? 0 : 1);
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  main().catch((e) => { console.error(`FAIL smoke-runner\nRESULT FAIL\n  ${e.message}`); process.exit(1); });
}
