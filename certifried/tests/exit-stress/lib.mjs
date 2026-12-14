// Pure helpers of the repeat-exit stress test (exit-stress.mjs, Task 5.4b). No process, file or network access here.

export const DEFAULTS = Object.freeze({ runs: 40, exitLimitMs: 20000, colorSources: 8, veyraSources: 1 });
export const COLLECTION = 'Stress';
export const MAIN_SCENE = 'Stress Scene';
export const NESTED_SCENE = 'Stress Nested';
export const VEYRA_KIND = 'certifried_veyra_source';
export const VEYRA_NAME = 'Stress Veyra';

export function parseArgs(argv) {
  const opts = { packageDir: null, runs: DEFAULTS.runs, exitLimitMs: DEFAULTS.exitLimitMs, veyraProducer: null, logDir: null };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    const value = () => {
      const v = argv[++i];
      if (v === undefined || v.startsWith('--')) throw new Error(`${a} needs a value`);
      return v;
    };
    if (a === '--package') opts.packageDir = value();
    else if (a === '--runs') {
      const v = value();
      if (!/^[1-9][0-9]{0,3}$/.test(v)) throw new Error('--runs must be a whole number from 1 to 9999');
      opts.runs = Number(v);
    } else if (a === '--exit-limit-s') {
      const v = value();
      if (!/^[1-9][0-9]{0,2}$/.test(v)) throw new Error('--exit-limit-s must be a whole number of seconds from 1 to 999');
      opts.exitLimitMs = Number(v) * 1000;
    } else if (a === '--veyra-producer') opts.veyraProducer = value();
    else if (a === '--log-dir') opts.logDir = value();
    else throw new Error(`unknown argument: ${a}`);
  }
  if (!opts.packageDir) throw new Error('usage: exit-stress.mjs --package <dir> [--runs N] [--exit-limit-s S] [--veyra-producer <exe>] [--log-dir <dir>]');
  return opts;
}

// A fixed uuid per source (version 4 shape), so every run loads the same collection.
const uuid = (n) => `5f2e0000-0000-4000-8000-${String(n).padStart(12, '0')}`;

function source(id, name, n, settings = {}) {
  return { id, versioned_id: id, name, uuid: uuid(n), enabled: true, muted: false, volume: 1.0, settings };
}

function item(name, n, id, visible = true) {
  return {
    name, source_uuid: uuid(n), id, visible, locked: false,
    pos: { x: 0.0, y: 0.0 }, scale: { x: 1.0, y: 1.0 }, rot: 0.0,
    align: 5, bounds_type: 0, bounds_align: 0, bounds: { x: 0.0, y: 0.0 },
  };
}

// The scene collection every run loads: one scene in the Sources dock with the Veyra source(s) in their test mode,
// several color sources (one of them hidden, one locked) and a nested scene, each a row with its own OBSSourceLabel.
// Returns { collection, mainItems } where mainItems is the number of rows in the Sources dock.
export function stressCollection({ colorSources = DEFAULTS.colorSources, veyraSources = DEFAULTS.veyraSources } = {}) {
  if (!Number.isInteger(colorSources) || colorSources < 1 || colorSources > 64) throw new Error('colorSources: 1 to 64');
  if (!Number.isInteger(veyraSources) || veyraSources < 1 || veyraSources > 4) throw new Error('veyraSources: 1 to 4');
  const sources = [];
  const items = [];
  let n = 0;
  let id = 0;
  for (let v = 0; v < veyraSources; v++) {
    const name = v === 0 ? VEYRA_NAME : `${VEYRA_NAME} ${v + 1}`;
    sources.push(source(VEYRA_KIND, name, ++n));
    items.push(item(name, n, ++id));
  }
  for (let c = 0; c < colorSources; c++) {
    const name = `Stress Color ${c + 1}`;
    // Opaque colours (ABGR), different per source; small so nothing is costly to render.
    sources.push(source('color_source_v3', name, ++n, { color: (0xff000000 + c * 0x00102030) >>> 0, width: 64 + c, height: 36 + c }));
    const it = item(name, n, ++id, c !== 1);
    if (c === 2) it.locked = true;
    items.push(it);
  }
  const nestedColor = ++n;
  sources.push(source('color_source_v3', 'Stress Nested Color', nestedColor, { color: 0xff00ff00, width: 32, height: 32 }));
  const nestedScene = ++n;
  sources.push(source('scene', NESTED_SCENE, nestedScene, { id_counter: 1, custom_size: false, items: [item('Stress Nested Color', nestedColor, 1)] }));
  items.push(item(NESTED_SCENE, nestedScene, ++id));
  const mainScene = ++n;
  sources.push(source('scene', MAIN_SCENE, mainScene, { id_counter: id, custom_size: false, items }));
  const collection = {
    current_program_scene: MAIN_SCENE,
    current_scene: MAIN_SCENE,
    current_transition: 'Fade',
    groups: [],
    modules: {},
    name: COLLECTION,
    preview_locked: false,
    quick_transitions: [],
    saved_projectors: [],
    scaling_enabled: false,
    scene_order: [{ name: MAIN_SCENE }, { name: NESTED_SCENE }],
    sources,
    transitions: [],
  };
  return { collection, mainItems: items.length };
}

// Windows Error Reporting's local dump of one process: "<exe file name>.<pid>.dmp".
export function crashDumpName(exeName, pid) {
  if (!/^[A-Za-z0-9._-]{1,64}\.exe$/.test(String(exeName))) throw new Error(`not an exe file name: ${exeName}`);
  if (!Number.isInteger(pid) || pid <= 0) throw new Error(`not a pid: ${pid}`);
  return `${exeName}.${pid}.dmp`;
}

// Only ever this run's own dump: the exact name for this exe and pid, and absent before the run started.
export function isOwnDump(name, exeName, pid, existedBefore) {
  return !existedBefore && name === crashDumpName(exeName, pid);
}

// One run's verdict. exitCode is the process exit code (null when it had to be ended), exitMs the time from the close
// request to the process end.
export function judgeRun({ exitCode, exitMs, timedOut, newDump, newCrashReports = [], exitLimitMs = DEFAULTS.exitLimitMs, startError = null }) {
  const reasons = [];
  if (startError) reasons.push(`did not start or load: ${startError}`);
  if (timedOut) reasons.push(`still running ${Math.round(exitLimitMs / 1000)} s after the close request (ended by the test)`);
  else if (typeof exitMs === 'number' && exitMs > exitLimitMs) reasons.push(`took ${(exitMs / 1000).toFixed(1)} s to exit (limit ${exitLimitMs / 1000} s)`);
  if (!timedOut && exitCode !== 0) reasons.push(`exit code ${exitCode === null ? 'none' : `${exitCode} (0x${(exitCode >>> 0).toString(16)})`}`);
  if (newDump) reasons.push(`crash dump ${newDump}`);
  for (const r of newCrashReports) reasons.push(`crash report ${r}`);
  return { pass: reasons.length === 0, reasons };
}

export function summarize(results, exitLimitMs = DEFAULTS.exitLimitMs) {
  const failed = results.filter((r) => !r.pass);
  const times = results.filter((r) => typeof r.exitMs === 'number' && !r.timedOut).map((r) => r.exitMs).sort((a, b) => a - b);
  const pct = (p) => (times.length ? times[Math.min(times.length - 1, Math.floor((p / 100) * times.length))] : null);
  const fmt = (ms) => (ms === null ? 'n/a' : `${(ms / 1000).toFixed(2)} s`);
  const line = `exit-stress: ${results.length - failed.length}/${results.length} clean exits; exit time median ${fmt(pct(50))}, `
    + `max ${fmt(times.length ? times[times.length - 1] : null)} (limit ${exitLimitMs / 1000} s); `
    + `${failed.length} failed${failed.length ? `: runs ${failed.map((r) => r.run).join(', ')}` : ''}`;
  return { pass: results.length > 0 && failed.length === 0, line };
}
