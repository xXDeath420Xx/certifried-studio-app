// Build-time rebrand transformer. Upstream OBS files are never edited in commits;
// these literal rules are applied to the checkout before the build instead.
//
// Rule = { id, file, find, replace, count, why }   literal find/replace with an exact expected count
//      | { id, file, fileFrom, why }                overwrite `file` with a file from certifried/
//
// A rule is `pending` (upstream text found exactly `count` times), `applied` (already
// transformed) or `mismatch` (anything else: upstream changed the line, or a file is missing).
// applyRules is all-or-nothing: no file is written unless every rule is pending or applied.
import { readFileSync, writeFileSync, statSync } from 'node:fs';
import { resolve, relative, isAbsolute, sep } from 'node:path';

// Non-overlapping occurrences, scanning left to right (same as split/join).
export function countOccurrences(text, needle) {
  if (!needle) return 0;
  let n = 0;
  for (let i = text.indexOf(needle); i !== -1; i = text.indexOf(needle, i + needle.length)) n++;
  return n;
}

// Occurrences of `find` that are not part of an occurrence of `replace`. Only differs from a
// plain count when `replace` contains `find`, e.g. a rule that inserts a line after `find`.
function countFinds(text, rule) {
  if (!rule.replace.includes(rule.find)) return countOccurrences(text, rule.find);
  return text.split(rule.replace).reduce((n, part) => n + countOccurrences(part, rule.find), 0);
}

function replaceFinds(text, rule) {
  if (!rule.replace.includes(rule.find)) return text.split(rule.find).join(rule.replace);
  return text.split(rule.replace).map((part) => part.split(rule.find).join(rule.replace)).join(rule.replace);
}

function isTextRule(rule) {
  return typeof rule.find === 'string' && rule.find.length > 0 && typeof rule.replace === 'string'
    && Number.isInteger(rule.count) && rule.count > 0 && rule.fileFrom === undefined;
}

export function ruleStatus(text, rule) {
  if (!isTextRule(rule)) return 'mismatch';
  const found = countFinds(text, rule);
  if (found === rule.count) return 'pending';
  if (found === 0 && countOccurrences(text, rule.replace) >= rule.count) return 'applied';
  return 'mismatch';
}

function inside(root, rel) {
  if (typeof rel !== 'string' || rel.length === 0 || isAbsolute(rel)) return null;
  const abs = resolve(root, rel);
  const r = relative(resolve(root), abs);
  if (r === '' || r.startsWith('..') || isAbsolute(r)) return null;
  return abs;
}

function isFile(p) {
  try { return statSync(p).isFile(); } catch { return false; }
}

export function applyRules(root, rules, { write = false } = {}) {
  const results = [];
  const texts = new Map(); // abs path -> { original, current }
  const copies = new Map(); // abs path -> Buffer to write
  const ids = new Set();

  for (const rule of rules) {
    const out = { id: rule.id, file: rule.file, status: 'mismatch', found: 0 };
    results.push(out);
    if (typeof rule.id !== 'string' || ids.has(rule.id)) { out.error = 'missing or duplicate id'; continue; }
    ids.add(rule.id);
    const target = inside(root, rule.file);
    if (!target) { out.error = 'file must be a path inside the root'; continue; }

    if (rule.fileFrom !== undefined) {
      const source = inside(root, rule.fileFrom);
      const certifriedDir = resolve(root, 'certifried') + sep;
      if (!source || !source.startsWith(certifriedDir)) { out.error = 'fileFrom must be inside certifried/'; continue; }
      if (rule.find !== undefined || rule.replace !== undefined || rule.count !== undefined) { out.error = 'fileFrom rule must not have find/replace/count'; continue; }
      if (!isFile(source)) { out.error = 'fileFrom source missing'; continue; }
      if (!isFile(target)) { out.error = 'file missing'; continue; }
      if (texts.has(target) || copies.has(target)) { out.error = 'another rule already touches this file'; continue; }
      out.found = 1;
      const want = readFileSync(source);
      if (readFileSync(target).equals(want)) out.status = 'applied';
      else { out.status = 'pending'; copies.set(target, want); }
      continue;
    }

    if (!isTextRule(rule)) { out.error = 'rule needs find, replace and a positive integer count'; continue; }
    if (copies.has(target)) { out.error = 'a fileFrom rule already replaces this file'; continue; }
    if (!texts.has(target)) {
      if (!isFile(target)) { out.error = 'file missing'; continue; }
      const original = readFileSync(target, 'utf8');
      texts.set(target, { original, current: original });
    }
    const entry = texts.get(target);
    out.found = countFinds(entry.current, rule);
    out.status = ruleStatus(entry.current, rule);
    if (out.status === 'pending') entry.current = replaceFinds(entry.current, rule);
  }

  const ok = results.every((r) => r.status === 'pending' || r.status === 'applied');
  if (ok && write) {
    for (const [path, { original, current }] of texts) if (current !== original) writeFileSync(path, current, 'utf8');
    for (const [path, buf] of copies) writeFileSync(path, buf);
  }
  return { ok, results };
}

export function loadRules(path) {
  const data = JSON.parse(readFileSync(path, 'utf8'));
  const rules = Array.isArray(data) ? data : data.rules;
  if (!Array.isArray(rules)) throw new Error(`${path}: expected an array of rules or { "rules": [...] }`);
  return rules;
}
