// Task 4.1: the installer's CopyObsSettings and the first-run wizard read one list of what is copied from OBS Studio
// (certifried/shared/obs-import-list.h), so the two cannot drift apart.
import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

const read = (rel) => readFileSync(fileURLToPath(new URL(`../${rel}`, import.meta.url)), 'utf8');
const header = read('shared/obs-import-list.h');
const iss = read('installer/certifried-studio.iss').replace(/\r\n/g, '\n');
const rules = read('plugins/certifried-bridge/src/firstrun/firstrun-rules.cpp');

function defines() {
  const out = {};
  for (const m of header.matchAll(/^#define (CF_[A-Z_]+) "([^"\\]*)"$/gm)) out[m[1]] = m[2];
  return out;
}

test('the shared header: three plain lists both preprocessors read the same way', () => {
  const d = defines();
  assert.deepEqual(Object.keys(d).sort(), ['CF_BROWSER_CACHE_DIRS', 'CF_OBS_IMPORT_DIRS', 'CF_OBS_IMPORT_FILES']);
  assert.equal(d.CF_OBS_IMPORT_DIRS, 'basic|plugin_config|scripts');
  assert.equal(d.CF_OBS_IMPORT_FILES, 'global.ini|user.ini');
  assert.equal(d.CF_BROWSER_CACHE_DIRS.split('|').length, 19);
  for (const v of Object.values(d)) assert.doesNotMatch(v, /["'\\]/, 'no quote, apostrophe or backslash in a value');
  // Comments only inside #if 0, with nothing C or ISPP would trip on.
  const lines = header.split(/\r?\n/);
  assert.equal(lines[0], '#if 0');
  const end = lines.indexOf('#endif');
  assert.ok(end > 0);
  for (const l of lines.slice(1, end)) {
    assert.doesNotMatch(l, /['"]/, `comment line without quotes: ${l}`);
    assert.doesNotMatch(l, /^\s*#/, `comment line is not a directive: ${l}`);
  }
  for (const l of lines.slice(end + 1)) assert.ok(l === '' || l.startsWith('#define CF_'), `only defines after the comment: ${l}`);
});

test('the installer includes it and copies, skips and excludes by those lists only', () => {
  assert.ok(iss.includes('#include "..\\shared\\obs-import-list.h"'));
  assert.ok(iss.includes("Rest := '{#CF_OBS_IMPORT_DIRS}';"));
  assert.ok(iss.includes("Rest := '{#CF_OBS_IMPORT_FILES}';"));
  assert.ok(iss.includes("Result := RoboNames('{#CF_BROWSER_CACHE_DIRS}');"));
  // No second copy of the lists in the installer.
  for (const literal of ['"Code Cache"', "'\\global.ini'", "'\\user.ini'", "Src + '\\basic', Dst + '\\basic'"]) {
    assert.ok(!iss.includes(literal), `the installer has no literal ${literal} of its own any more`);
  }
  // plugin_config is copied without its obs-browser profile, which goes on its own without the caches.
  assert.ok(iss.includes("Extra := ' /XD ' + Quoted(Src + '\\plugin_config\\obs-browser');"));
  assert.ok(iss.includes("CopyBrowserProfile(Src + '\\plugin_config\\obs-browser', Dst + '\\plugin_config\\obs-browser')"));
});

test('the wizard reads the same header', () => {
  assert.ok(rules.includes('#include "obs-import-list.h"'));
  assert.ok(rules.includes('splitList(CF_OBS_IMPORT_DIRS)'));
  assert.ok(rules.includes('splitList(CF_OBS_IMPORT_FILES)'));
  assert.ok(rules.includes('splitList(CF_BROWSER_CACHE_DIRS)'));
});
