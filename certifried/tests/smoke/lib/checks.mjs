// Pure helpers for the smoke test. No I/O so every one can be unit tested with fixtures.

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
