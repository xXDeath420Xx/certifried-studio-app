import { execFile } from 'node:child_process';

export const GROUPS = {
  obs: /^(obs64|certifried-studio|obs-browser-page|obs-ffmpeg-mux)$/i,
  studio: /^CertiFried Studio$/i,
  whisper: /^whisper-server$/i,
  studioHelpers: /^(heart-ble-helper|govee-ble-helper)$/i,
  veyra: /^veyra/i,
};

const MB = 1048576;
const mb = (bytes) => Math.round(((bytes ?? 0) / MB) * 10) / 10;

export function parseProcessJson(text) {
  if (!text || !text.trim()) return [];
  const parsed = JSON.parse(text);
  const list = Array.isArray(parsed) ? parsed : [parsed];
  return list.map((p) => ({
    name: p.ProcessName,
    pid: p.Id,
    wsMB: mb(p.WorkingSet64),
    privMB: mb(p.PrivateMemorySize64),
    cpuSec: typeof p.CPU === 'number' ? p.CPU : 0,
  }));
}

const PS = 'Get-Process | Select-Object ProcessName,Id,WorkingSet64,PrivateMemorySize64,CPU | ConvertTo-Json -Compress';

export function sampleProcesses() {
  return new Promise((resolve, reject) => {
    execFile('powershell', ['-NoProfile', '-Command', PS], { maxBuffer: 64 * 1024 * 1024, windowsHide: true }, (err, stdout) => {
      if (err) return reject(new Error('process sampling failed'));
      try { resolve(parseProcessJson(stdout)); } catch { reject(new Error('process sampling returned unparseable output')); }
    });
  });
}
