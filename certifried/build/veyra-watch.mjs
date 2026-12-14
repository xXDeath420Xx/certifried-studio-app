#!/usr/bin/env node
// The Veyra half of .github/workflows/certifried-upstream-watch.yaml (plan Task 5.3, spec 6.7): moves
// certifried/engine/veyra-pin.json to the newest prerelease the owner's Veyra fork published
// (certifried-v<x.y.z>-<n>, made by the fork's certifried-veyra-watch.yaml after a green build).
//   node certifried/build/veyra-watch.mjs repo                       prints the pinned fork (owner/name)
//   node certifried/build/veyra-watch.mjs decide <releases.json>     prints {"bump", "repo", "tag", "asset", "sha256", "reason"}
//                                                                    for the fork's GitHub releases list (veyra-lib veyraBump)
//   node certifried/build/veyra-watch.mjs write <tag> <asset> <sha256>
//                                                                    rewrites the pin to that release (same fork), checked
// Exit codes: 0 ok, 1 usage error, 2 any failure (an unusable newest release included).
import { readFileSync, writeFileSync } from 'node:fs';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';
import { parseVeyraPin, formatVeyraPin, veyraBump } from './veyra-lib.mjs';

const pinPath = join(dirname(fileURLToPath(import.meta.url)), '..', 'engine', 'veyra-pin.json');
const readPin = () => parseVeyraPin(JSON.parse(readFileSync(pinPath, 'utf8')));

const [cmd, ...args] = process.argv.slice(2);
const usage = () => { console.error('usage: veyra-watch.mjs repo | decide <releases.json> | write <tag> <asset> <sha256>'); process.exit(1); };
try {
  if (cmd === 'repo' && args.length === 0) {
    console.log(readPin().repo);
  } else if (cmd === 'decide' && args.length === 1) {
    const text = readFileSync(args[0], 'utf8');
    if (text.length > 16 * 1024 * 1024) throw new Error('releases list too large');
    console.log(JSON.stringify(veyraBump(readPin(), JSON.parse(text))));
  } else if (cmd === 'write' && args.length === 3) {
    const [tag, asset, sha256] = args;
    writeFileSync(pinPath, formatVeyraPin({ repo: readPin().repo, tag, asset, sha256 }));
    console.log(`veyra-pin.json: ${tag} ${asset} ${sha256}`);
  } else usage();
} catch (e) {
  console.error(`veyra-watch: ${e.message}`);
  process.exit(2);
}
