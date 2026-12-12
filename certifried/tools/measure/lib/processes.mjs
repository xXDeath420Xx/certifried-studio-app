import { execFile } from 'node:child_process';

// A group is a RegExp on the process name, or {name, path} RegExps that must both match (path: Get-Process's Path,
// null for processes Windows does not show it for).
export const GROUPS = {
  obs: /^(obs64|certifried-studio|obs-browser-page|obs-ffmpeg-mux)$/i,
  studio: /^CertiFried Studio$/i,
  // Task 2.12: Studio inside the app (studio-engine): the app's own node.exe, told from any other node by its folder.
  studioEngine: { name: /^node$/i, path: /\\studio-engine\\node\.exe$/i },
  whisper: /^whisper-server$/i,
  studioHelpers: /^(heart-ble-helper|govee-ble-helper|input-helper)$/i,
  veyra: /^veyra/i,
};

export function inGroup(group, proc) {
  if (group instanceof RegExp) return group.test(proc.name);
  return group.name.test(proc.name) && typeof proc.path === 'string' && group.path.test(proc.path);
}

const MB = 1048576;
const mb = (bytes) => Math.round(((bytes ?? 0) / MB) * 10) / 10;

export function parseProcessJson(text) {
  if (!text || !text.trim()) return [];
  const parsed = JSON.parse(text);
  const list = Array.isArray(parsed) ? parsed : [parsed];
  return list.map((p) => ({
    name: p.ProcessName,
    pid: p.Id,
    path: typeof p.Path === 'string' ? p.Path : null,
    wsMB: mb(p.WorkingSet64),
    privMB: mb(p.PrivateMemorySize64),
    cpuSec: typeof p.CPU === 'number' ? p.CPU : 0,
  }));
}

const PS = 'Get-Process | Select-Object ProcessName,Id,Path,WorkingSet64,PrivateMemorySize64,CPU | ConvertTo-Json -Compress';

export function sampleProcesses() {
  return new Promise((resolve, reject) => {
    execFile('powershell', ['-NoProfile', '-Command', PS], { maxBuffer: 64 * 1024 * 1024, windowsHide: true }, (err, stdout) => {
      if (err) return reject(new Error('process sampling failed'));
      try { resolve(parseProcessJson(stdout)); } catch { reject(new Error('process sampling returned unparseable output')); }
    });
  });
}
