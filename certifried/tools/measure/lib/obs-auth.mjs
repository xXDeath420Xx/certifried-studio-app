import { createHash } from 'node:crypto';

const sha256b64 = (s) => createHash('sha256').update(s).digest('base64');

// obs-websocket v5: secret = b64(sha256(password + salt)); auth = b64(sha256(secret + challenge))
export function obsAuth(password, salt, challenge) {
  return sha256b64(sha256b64(password + salt) + challenge);
}
