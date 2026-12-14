#!/usr/bin/env node
// Repeat-exit stress test of the packaged app (Task 5.4b, rules S01-S07: the exit crash in OBSSourceLabel's teardown).
//   node certifried/tests/exit-stress/exit-stress.mjs --package out/package [--runs 40] [--exit-limit-s 20]
//        [--veyra-producer <cf-veyra-test-producer.exe>] [--log-dir <dir>]
//
// Starts a scratch copy of the package (never the package itself, never an installed app) N times with a scene
// collection whose Sources dock holds the Veyra source in its test mode (CF_SMOKE=1, CF_SMOKE_VEYRA_SESSION: it reads the
// test producer's frames, no bridge and no veyra-headless), several color sources and a nested scene, each a row with
// its own label. Each run waits until the collection is loaded (and, with --veyra-producer, until the Veyra source shows
// the producer's frames), waits a random 0-1 s, then asks the app to close as a person would (CloseMainWindow). A run
// fails when the app
//   - leaves a new crash dump in %LOCALAPPDATA%\CrashDumps for this exe and pid (Windows Error Reporting),
//   - writes a new crash report in its config folder (OBS's own crash handler),
//   - ends with a non-zero exit code, or
//   - is still running after the exit limit (20 s by default; it is then ended by the test, by its own pid).
// Exits 0 when every run is clean, 1 when any failed, 2 when the test could not run.
//
// Safety (owner's PC): it refuses to run while OBS, this app or Electron Studio runs (someone may be live). The app's
// APPDATA is a scratch folder, so Studio's first-start import never reads %APPDATA%\CertiFried Studio; the config is the
// scratch copy's portable folder, so %APPDATA%\obs-studio and %APPDATA%\certifried-studio-app are never used. A crash
// dump is deleted only when it is exactly "<exe>.<pid>.dmp" of a process this test started and was not there before.
// Only processes this test started (or whose executable is inside its scratch folder) are ever ended.
import { spawn, execFile } from 'node:child_process';
import { randomBytes } from 'node:crypto';
import { copyFileSync, cpSync, existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, realpathSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { basename, dirname, join, resolve, sep } from 'node:path';
import { fileURLToPath } from 'node:url';
import { connectObs } from '../../tools/measure/lib/obs-client.mjs';
import { prepareFixture } from '../smoke/lib/fixture.mjs';
import { isNotReady, wsConfigReady } from '../smoke/lib/checks.mjs';
import { COLLECTION, MAIN_SCENE, VEYRA_NAME, crashDumpName, isOwnDump, judgeRun, parseArgs, stressCollection, summarize } from './lib.mjs';

const HERE = dirname(fileURLToPath(import.meta.url));
const EXE = 'certifried-studio.exe';
const SCRATCH_PREFIX = 'cf-exit-stress-';
const PROFILE = 'Smoke'; // the smoke fixture's profile
const VEYRA_SIZE = { width: 320, height: 180 };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function ps(script, timeoutMs = 20000) {
  return new Promise((res, rej) => {
    execFile('powershell.exe', ['-NoProfile', '-NonInteractive', '-Command', script],
      { timeout: timeoutMs, windowsHide: true }, (err, stdout) => (err ? rej(err) : res(String(stdout))));
  });
}

const listFiles = (dir) => { try { return readdirSync(dir); } catch { return []; } };

function under(path, root) {
  const p = resolve(path).toLowerCase();
  const r = resolve(root).toLowerCase();
  return p.startsWith(r.endsWith(sep) ? r : r + sep);
}

// Someone may be live: OBS, an installed or portable copy of this app, or Electron Studio.
async function othersRunning() {
  const out = await ps("@(Get-Process -Name obs64,obs32,certifried-studio,'CertiFried Studio' -ErrorAction SilentlyContinue | ForEach-Object { $_.ProcessName + ' (pid ' + $_.Id + ')' }) -join ', '");
  return out.trim();
}

// [{ pid, path }] of every process whose executable is inside `root` (the scratch folder).
async function processesUnder(root) {
  let rows = [];
  try {
    const j = JSON.parse((await ps('@(Get-CimInstance Win32_Process | Where-Object { $_.ExecutablePath } | Select-Object ProcessId,ExecutablePath) | ConvertTo-Json -Compress', 30000)).trim() || '[]');
    rows = Array.isArray(j) ? j : [j];
  } catch { return []; }
  return rows.filter((r) => Number.isInteger(r?.ProcessId) && typeof r.ExecutablePath === 'string' && under(r.ExecutablePath, root))
    .map((r) => ({ pid: r.ProcessId, path: r.ExecutablePath }));
}

function endTree(pid) {
  return new Promise((res) => execFile('taskkill', ['/T', '/F', '/PID', String(pid)], { windowsHide: true }, () => res()));
}

async function waitWsConfig(file, child, ms) {
  const end = Date.now() + ms;
  let last = { ok: false, detail: 'config.json not read yet' };
  while (Date.now() < end && child.exitCode === null) {
    try { last = wsConfigReady(readFileSync(file, 'utf8')); } catch (e) { last = { ok: false, detail: `config.json: ${e.code ?? 'unreadable'}` }; }
    if (last.ok) return last;
    await sleep(250);
  }
  throw new Error(`websocket config not ready: ${last.detail}`);
}

async function connect(url, password, child, ms) {
  const end = Date.now() + ms;
  let lastErr;
  while (Date.now() < end) {
    if (child.exitCode !== null) throw new Error(`exited while starting (code ${child.exitCode})`);
    try { return await connectObs({ url, password }, { timeoutMs: 3000 }); } catch (e) { lastErr = e; await sleep(500); }
  }
  throw new Error(`websocket not reachable: ${lastErr?.message}`);
}

async function request(client, child, type, data, ms) {
  const end = Date.now() + ms;
  for (;;) {
    try { return await client.request(type, data); } catch (e) {
      if (!isNotReady(e) || Date.now() >= end || child.exitCode !== null) throw e;
      await sleep(500);
    }
  }
}

async function until(fn, want, ms) {
  const end = Date.now() + ms;
  let last;
  for (;;) {
    try { last = await fn(); } catch (e) { last = { error: e.message }; }
    if (want(last) || Date.now() > end) return last;
    await sleep(250);
  }
}

const veyraState = async (client) => (await client.request('CallVendorRequest', { vendorName: 'certifried-veyra-smoke', requestType: 'state', requestData: {} }))?.responseData ?? {};
const veyraEntry = (st) => (Array.isArray(st?.sources) ? st.sources.find((x) => x?.name === VEYRA_NAME) : null) ?? null;

// Until the collection is loaded: every row of the Sources dock exists, and with a producer the Veyra source shows frames.
async function waitLoaded(ctx, child) {
  const ws = await waitWsConfig(ctx.wsConfigFile, child, 60000);
  let port = 4455;
  try {
    const p = JSON.parse(readFileSync(ctx.wsConfigFile, 'utf8')).server_port;
    if (Number.isInteger(p) && p > 0 && p < 65536) port = p;
  } catch { /* obs-websocket's default */ }
  const client = await connect(`ws://127.0.0.1:${port}`, ws.password, child, 60000);
  try {
    const items = await until(async () => (await request(client, child, 'GetSceneItemList', { sceneName: MAIN_SCENE }, 60000))?.sceneItems ?? [],
      (x) => Array.isArray(x) && x.length === ctx.mainItems, 60000);
    if (!Array.isArray(items) || items.length !== ctx.mainItems) throw new Error(`the Sources dock has ${Array.isArray(items) ? items.length : 'no'} rows, want ${ctx.mainItems}`);
    if (!ctx.producerExe) return;
    if (!ctx.producer) {
      const st = await until(() => veyraState(client), (x) => x.adapterLow || x.adapterHigh, 15000);
      if (!st.adapterLow && !st.adapterHigh) throw new Error('the Veyra source never rendered (no adapter)');
      const luid = `${(st.adapterLow >>> 0).toString(16)}:${(st.adapterHigh >>> 0).toString(16)}`;
      ctx.producer = spawn(ctx.producerExe, ['--session', ctx.session, '--width', String(VEYRA_SIZE.width), '--height', String(VEYRA_SIZE.height), '--fps', '60', '--adapter-luid', luid], { stdio: 'ignore', windowsHide: true });
      ctx.producer.on('error', () => {});
    }
    const live = await until(() => veyraState(client), (x) => veyraEntry(x)?.display === 'frame', 20000);
    const e = veyraEntry(live);
    if (e?.display !== 'frame') throw new Error(`the Veyra source shows no frames (${e ? `display ${e.display}` : 'no entry'})`);
  } finally {
    client.close();
  }
}

async function oneRun(ctx, run) {
  const reportsBefore = new Set(listFiles(ctx.crashesDir));
  const child = spawn(ctx.exe, ['--multi', '--profile', PROFILE, '--collection', COLLECTION], { cwd: ctx.binDir, stdio: 'ignore', windowsHide: false, env: ctx.env });
  let startError = null;
  let exitCode = null;
  const exited = new Promise((r) => {
    child.once('exit', (code) => { exitCode = code; r(true); });
    child.once('error', (e) => { startError = `spawn: ${e.message}`; r(true); });
  });
  const pid = child.pid ?? 0;
  const dumpName = pid ? crashDumpName(EXE, pid) : null;
  const dumpExisted = dumpName ? existsSync(join(ctx.dumpDir, dumpName)) : false;
  const t = Date.now();

  if (!startError) {
    try { await waitLoaded(ctx, child); } catch (e) { startError = e.message; }
  }
  const jitterMs = Math.floor(Math.random() * 1000);
  if (child.exitCode === null) await sleep(jitterMs);

  let timedOut = false;
  let exitMs = null;
  let title = '';
  if (child.exitCode === null && pid) {
    const t0 = Date.now();
    try { await ps(`(Get-Process -Id ${pid}).CloseMainWindow() | Out-Null`); } catch { /* already gone */ }
    const done = await Promise.race([exited, sleep(ctx.exitLimitMs - (Date.now() - t0)).then(() => false)]);
    if (done) exitMs = Date.now() - t0;
    else {
      timedOut = true;
      try { title = (await ps(`(Get-Process -Id ${pid}).MainWindowTitle`)).trim(); } catch { /* gone */ }
      await endTree(pid); // this test's own child only
      await Promise.race([exited, sleep(5000)]);
    }
  } else {
    await Promise.race([exited, sleep(5000)]);
  }

  // Windows Error Reporting writes the dump while the process is held; give it a moment when the exit was not clean.
  let newDump = null;
  if (dumpName) {
    const path = join(ctx.dumpDir, dumpName);
    const waits = exitCode === 0 && !timedOut ? 1 : 12;
    for (let i = 0; i < waits && !newDump; i++) {
      if (existsSync(path) && isOwnDump(dumpName, EXE, pid, dumpExisted)) newDump = dumpName;
      else if (i + 1 < waits) await sleep(250);
    }
    if (newDump) {
      rmSync(path, { force: true }); // exactly this run's dump
      console.log(`exit-stress: run ${run}: deleted ${path}`);
    }
  }
  const newCrashReports = listFiles(ctx.crashesDir).filter((f) => !reportsBefore.has(f));
  if (ctx.logDir) {
    for (const f of newCrashReports) { try { copyFileSync(join(ctx.crashesDir, f), join(ctx.logDir, `run-${run}-${f}`)); } catch { /* best effort */ } }
  }
  const verdict = judgeRun({ exitCode: timedOut ? null : exitCode, exitMs, timedOut, newDump, newCrashReports, exitLimitMs: ctx.exitLimitMs, startError });
  const result = { run, pid, pass: verdict.pass, reasons: verdict.reasons, exitCode, exitMs, timedOut, jitterMs, title, dumpName, dumpExisted, totalMs: Date.now() - t };
  if (!verdict.pass && ctx.logDir) saveNewestLog(ctx, run);
  console.log(`exit-stress: run ${run}/${ctx.runs}: ${verdict.pass ? 'PASS' : 'FAIL'} pid ${pid}, exit code ${exitCode}, `
    + `${exitMs === null ? 'no exit time' : `exited in ${(exitMs / 1000).toFixed(2)} s`} (closed after ${jitterMs} ms more)`
    + `${verdict.pass ? '' : `: ${verdict.reasons.join('; ')}`}${title ? ` [window: ${title}]` : ''}`);
  return result;
}

function saveNewestLog(ctx, run) {
  const logs = join(ctx.configRoot, 'logs');
  const files = listFiles(logs).filter((f) => f.endsWith('.txt')).map((f) => ({ f, t: statSync(join(logs, f)).mtimeMs })).sort((a, b) => b.t - a.t);
  if (files.length) { try { copyFileSync(join(logs, files[0].f), join(ctx.logDir, `run-${run}-${files[0].f}`)); } catch { /* best effort */ } }
}

// Only ever removes the mkdtemp folder this test made.
function removeScratch(root) {
  if (root && basename(root).startsWith(SCRATCH_PREFIX) && resolve(dirname(root)) === resolve(tmpdir())) {
    rmSync(root, { recursive: true, force: true, maxRetries: 10, retryDelay: 500 });
  }
}

async function main() {
  let args;
  try { args = parseArgs(process.argv.slice(2)); } catch (e) { console.error(`exit-stress: ${e.message}`); return 2; }
  if (process.platform !== 'win32') { console.error('exit-stress: Windows only'); return 2; }
  const others = await othersRunning();
  if (others) {
    console.error(`exit-stress: refusing to run while ${others} runs (someone may be live; the app also refuses to start next to Electron Studio)`);
    return 2;
  }
  if (!process.env.LOCALAPPDATA) { console.error('exit-stress: LOCALAPPDATA is not set'); return 2; }
  const producerExe = args.veyraProducer ? resolve(args.veyraProducer) : null;
  if (producerExe && !existsSync(producerExe)) { console.error(`exit-stress: no ${producerExe}`); return 2; }
  const logDir = args.logDir ? resolve(args.logDir) : null;
  if (logDir) mkdirSync(logDir, { recursive: true });

  const scratch = mkdtempSync(join(tmpdir(), SCRATCH_PREFIX));
  const scratchLong = realpathSync.native(scratch); // as Windows reports executable paths (no 8.3 names)
  const results = [];
  const ctx = { runs: args.runs, exitLimitMs: args.exitLimitMs, producerExe, producer: null, logDir };
  try {
    const pkg = join(scratch, 'package');
    cpSync(resolve(args.packageDir), pkg, { recursive: true });
    const { configRoot } = prepareFixture({ packageDir: pkg, fixtureDir: join(HERE, '..', 'smoke', 'fixture') });
    const { collection, mainItems } = stressCollection();
    writeFileSync(join(configRoot, 'basic', 'scenes', `${COLLECTION}.json`), JSON.stringify(collection, null, 2));
    const appData = join(scratch, 'appdata');
    mkdirSync(appData, { recursive: true });
    ctx.session = randomBytes(8).toString('hex');
    Object.assign(ctx, {
      configRoot,
      mainItems,
      binDir: join(pkg, 'bin', '64bit'),
      exe: join(pkg, 'bin', '64bit', EXE),
      crashesDir: join(configRoot, 'crashes'),
      dumpDir: join(process.env.LOCALAPPDATA, 'CrashDumps'),
      wsConfigFile: join(configRoot, 'plugin_config', 'obs-websocket', 'config.json'),
      env: { ...process.env, CF_SMOKE: '1', CF_SMOKE_VEYRA_SESSION: ctx.session, APPDATA: appData },
    });
    if (!existsSync(ctx.exe)) throw new Error(`missing ${ctx.exe}`);
    console.log(`exit-stress: ${args.runs} runs of ${ctx.exe}: ${mainItems} rows in the Sources dock (Veyra test mode${producerExe ? ' with the test producer' : ', no producer'}), exit limit ${args.exitLimitMs / 1000} s`);

    for (let run = 1; run <= args.runs; run++) results.push(await oneRun(ctx, run));

    // A late dump (written after the exit was seen) still fails its run, and is still removed.
    for (const r of results) {
      if (!r.dumpName || r.dumpExisted) continue;
      const path = join(ctx.dumpDir, r.dumpName);
      if (existsSync(path) && isOwnDump(r.dumpName, EXE, r.pid, r.dumpExisted)) {
        rmSync(path, { force: true });
        console.log(`exit-stress: run ${r.run}: late crash dump, deleted ${path}`);
        r.pass = false;
        r.reasons.push(`crash dump ${r.dumpName} (late)`);
      }
    }
  } catch (e) {
    console.error(`exit-stress: ${e.message}`);
    results.push({ run: results.length + 1, pass: false, reasons: [e.message] });
  } finally {
    if (ctx.producer && ctx.producer.exitCode === null) ctx.producer.kill();
    // Anything still running from the scratch copy (the engine's node.exe, a browser helper): ended before the folder goes.
    for (let i = 0; i < 20; i++) {
      const left = await processesUnder(scratchLong);
      if (!left.length) break;
      if (i === 19) for (const p of left) await endTree(p.pid);
      await sleep(500);
    }
    try { removeScratch(scratch); } catch (e) { console.error(`exit-stress: scratch folder not removed: ${e.message}`); }
  }

  const s = summarize(results, args.exitLimitMs);
  for (const r of results.filter((x) => !x.pass)) console.log(`exit-stress: FAIL run ${r.run}: ${r.reasons.join('; ')}`);
  console.log(s.line);
  console.log(`RESULT ${s.pass ? 'PASS' : 'FAIL'}`);
  return s.pass ? 0 : 1;
}

process.exitCode = await main();
