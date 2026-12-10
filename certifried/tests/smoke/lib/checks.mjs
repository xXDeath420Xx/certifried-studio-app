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

export function checkLog(text, allowedFailures = []) {
  const allowed = new Set(allowedFailures.map(normModule));
  const lines = String(text ?? '').split(/\r?\n/);
  const bridgeLoaded = lines.some((l) => l.includes('[certifried-bridge] loaded '));
  const moduleFailures = [];
  for (const line of lines) {
    if (!line.includes('Failed to load module')) continue;
    const m = line.match(/Failed to load module\s+'?"?([^'"\s:]+)/);
    const name = m ? normModule(m[1].split(/[\\/]/).pop()) : null;
    if (name && allowed.has(name)) continue;
    moduleFailures.push(line.trim());
  }
  return { bridgeLoaded, moduleFailures };
}

export function titleOk(title) {
  return typeof title === 'string' && title.startsWith('CertiFried Studio ');
}
