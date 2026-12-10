import test from 'node:test';
import assert from 'node:assert/strict';
import { obsAuth } from './obs-auth.mjs';

test('obsAuth matches independently computed vector', () => {
  assert.equal(
    obsAuth('supersecretpassword', 'lM1GncleQOaCu9lT1yeUZhFYnqhsLLP1G5lAGo3ixaI=', '+IxH4CnCiqpX1rM9scsNynZzbOe4KhDeYcTNS3PDaeY='),
    '1Ct943GAT+6YQUUX47Ia/ncufilbe6+oD6lY+5kaCu4=',
  );
});
