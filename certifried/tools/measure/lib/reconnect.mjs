// Retries connectFn every retryMs until it succeeds or maxMs of waiting has elapsed.
// Returns the connected client, or null if it never connected.
export async function withReconnect(connectFn, { retryMs = 5000, maxMs = 120000, sleep = (ms) => new Promise((r) => setTimeout(r, ms)) } = {}) {
  let waited = 0;
  while (true) {
    try {
      return await connectFn();
    } catch {
      if (waited + retryMs > maxMs) return null;
      await sleep(retryMs);
      waited += retryMs;
    }
  }
}
