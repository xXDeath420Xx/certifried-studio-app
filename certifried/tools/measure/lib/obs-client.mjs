import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { randomUUID } from 'node:crypto';
import { obsAuth } from './obs-auth.mjs';

export function defaultConfigRoot() {
  const appdata = process.env.APPDATA;
  if (!appdata) throw new Error('APPDATA is not set; pass the OBS config root explicitly');
  return join(appdata, 'obs-studio');
}

// Reads server_password from the obs-websocket plugin config. Errors never include file contents.
export function readObsPassword(configRoot) {
  const file = join(configRoot, 'plugin_config', 'obs-websocket', 'config.json');
  let password;
  try {
    password = JSON.parse(readFileSync(file, 'utf8')).server_password;
  } catch {
    throw new Error(`cannot read obs-websocket config at ${file}`);
  }
  if (typeof password !== 'string') throw new Error(`obs-websocket config at ${file} has no server_password`);
  return password;
}

export function connectObs({ url, password }, { timeoutMs = 10000, WebSocketImpl = WebSocket } = {}) {
  return new Promise((resolve, reject) => {
    const ws = new WebSocketImpl(url);
    const pending = new Map();
    let identified = false;
    const fail = (err) => {
      for (const p of pending.values()) p.reject(err);
      pending.clear();
      if (!identified) reject(err);
    };
    const connTimer = setTimeout(() => { fail(new Error('OBS websocket connect timed out')); try { ws.close(); } catch {} }, timeoutMs);

    const client = {
      request(type, data) {
        return new Promise((res, rej) => {
          const requestId = randomUUID();
          const timer = setTimeout(() => { pending.delete(requestId); rej(new Error(`request ${type} timed out`)); }, timeoutMs);
          pending.set(requestId, {
            resolve: (v) => { clearTimeout(timer); res(v); },
            reject: (e) => { clearTimeout(timer); rej(e); },
            type,
          });
          const d = { requestType: type, requestId };
          if (data !== undefined) d.requestData = data;
          try {
            ws.send(JSON.stringify({ op: 6, d }));
          } catch {
            const p = pending.get(requestId);
            pending.delete(requestId);
            if (p) p.reject(new Error(`request ${type} could not be sent`));
          }
        });
      },
      close() { try { ws.close(); } catch {} },
    };

    ws.addEventListener('error', () => fail(new Error('OBS websocket error')));
    ws.addEventListener('close', () => { clearTimeout(connTimer); fail(new Error('OBS websocket closed')); });
    ws.addEventListener('message', (ev) => {
      let msg;
      try { msg = JSON.parse(typeof ev.data === 'string' ? ev.data : Buffer.from(ev.data).toString('utf8')); } catch { return; }
      const { op, d } = msg;
      if (op === 0) {
        const identify = { rpcVersion: 1 };
        if (d.authentication) {
          if (!password) { fail(new Error('OBS requires a password but none was provided')); ws.close(); return; }
          identify.authentication = obsAuth(password, d.authentication.salt, d.authentication.challenge);
        }
        ws.send(JSON.stringify({ op: 1, d: identify }));
      } else if (op === 2) {
        identified = true;
        clearTimeout(connTimer);
        resolve(client);
      } else if (op === 7) {
        const p = pending.get(d.requestId);
        if (!p) return;
        pending.delete(d.requestId);
        if (d.requestStatus && d.requestStatus.result === false) {
          p.reject(new Error(`${p.type} failed: code ${d.requestStatus.code}${d.requestStatus.comment ? ` (${d.requestStatus.comment})` : ''}`));
        } else {
          p.resolve(d.responseData ?? {});
        }
      }
    });
  });
}
