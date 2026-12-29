// certifried/docs/user-guide.md (Task 4.3): it covers what the plan asks for, has no placeholders, and its table of
// contents points at real headings.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const guide = readFileSync(join(here, 'user-guide.md'), 'utf8');

// GitHub's heading anchors: lower case, punctuation other than '-' and spaces dropped, spaces to '-'.
const anchor = (heading) => heading.trim().toLowerCase().replace(/[^\p{L}\p{N} -]/gu, '').replace(/ /g, '-');
const headings = [...guide.matchAll(/^#{2,3} (.+)$/gm)].map((m) => m[1]);

test('user guide: no placeholders', () => {
  for (const word of [/\bTBD\b/i, /\bTODO\b/i, /\bTBA\b/i, /\bFIXME\b/i, /\bXXX\b/, /lorem ipsum/i, /\?\?\?/]) {
    assert.doesNotMatch(guide, word);
  }
});

test('user guide: covers install, first run, Studio dock, mic, sounds, performance, diagnostics, rollback, Veyra', () => {
  const wanted = [
    'Install',
    'The first run',
    'The Studio dock',
    'Voice commands: choosing the microphone',
    'Sounds',
    'The Performance dock',
    'Diagnostics file',
    'Updates and rolling back',
    'The Veyra source',
    'Uninstall',
  ];
  for (const h of wanted) assert.ok(headings.includes(h), `missing section: ${h}`);
});

test('user guide: the contents list links to real headings', () => {
  const links = [...guide.matchAll(/\]\(#([^)]+)\)/g)].map((m) => m[1]);
  assert.ok(links.length >= 10);
  const anchors = new Set(headings.map(anchor));
  for (const l of links) assert.ok(anchors.has(l), `no heading for #${l}`);
});

test('user guide: says what the installer and uninstaller say', () => {
  // The SmartScreen help, as on Setup's welcome page.
  assert.match(guide, /Windows may show "Windows protected your PC"\./);
  assert.match(guide, /\*\*More info\*\*, then \*\*Run anyway\*\*/);
  assert.match(guide, /free and not code-signed/);
  // The uninstaller's checkbox, unchecked by default, and exactly which folder it deletes.
  assert.match(guide, /\*\*Remove my settings\*\*/);
  assert.match(guide, /`%APPDATA%\\certifried-studio-app`/);
  // The one-time question about the other app (kept and maintained, never called older: owner 2026-12-15).
  assert.match(guide, /\*\*Remove the other CertiFried Studio app\?\*\*/);
  assert.doesNotMatch(guide, /\bolder (CertiFried Studio|app)\b|\(new\)/);
});

test('user guide: the Veyra source says how to add and use it (Task 5.4)', () => {
  const section = guide.slice(guide.indexOf('## The Veyra source'), guide.indexOf('## CertiFried Studio for your own OBS'));
  assert.doesNotMatch(section, /later beta|will explain|arrives/);
  assert.match(section, /\*\*Veyra \(enhanced capture\)\*\*/);
  assert.match(section, /\*\*Keep Veyra running when hidden\*\*/);
  // The guide names the setting as the source's properties do, and says that the sound stops with it.
  const source = readFileSync(join(here, '../plugins/veyra-source/src/veyra-source.cpp'), 'utf8');
  const rest = /kRest, "([^"]+)"\)/.exec(source)[1];
  assert.ok(section.includes(`**${rest}**`), rest);
  assert.match(section, /sound it plays from your capture device stops too/);
  assert.match(section, /Install Veyra to use this/);
  assert.match(section, /Not available on this PC/);
  assert.match(section, /Veyra's window is open/);
  assert.match(section, /different graphics card/);
  // Security ruling: the install folder is an app setting (the Tools menu), never a source setting.
  assert.match(section, /\*\*Tools > CertiFried Studio > Veyra folder…\*\*/);
  assert.match(section, /scene collection you import can never change where Veyra runs from/);
});
