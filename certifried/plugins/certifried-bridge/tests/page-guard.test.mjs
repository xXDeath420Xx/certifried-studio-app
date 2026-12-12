// The dock page guard (src/docks/page-guard.js, compiled into the bridge as text), run in node with a fake page.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import vm from 'node:vm';

const SRC = readFileSync(join(dirname(fileURLToPath(import.meta.url)), '..', 'src', 'docks', 'page-guard.js'), 'utf8');

function page(title = 'Chat · CertiFried') {
  const titles = [];
  const timers = [];
  const handlers = {};
  let current = title;
  const document = {
    get title() { return current; },
    set title(v) { current = String(v); titles.push(current); },
    addEventListener(type, fn, capture) { (handlers[type] ??= []).push({ fn, capture }); },
  };
  const window = { open: () => 'native' };
  const ctx = vm.createContext({ window, document, location: { href: 'https://certifriedmultitool.com/stream/bot/dock/chat?key=k' }, URL, setTimeout: (fn, ms) => timers.push({ fn, ms }), String });
  const run = () => vm.runInContext(SRC, ctx);
  const flush = () => { while (timers.length) timers.shift().fn(); };
  const event = (type, props) => {
    let prevented = false;
    const e = { ...props, preventDefault() { prevented = true; } };
    for (const h of handlers[type] ?? []) h.fn(e);
    return prevented;
  };
  const anchor = (href, target = '') => ({ closest: () => ({ href, target }) });
  return { window, document, titles, timers, handlers, run, flush, event, anchor, get title() { return current; } };
}

test('page guard: two asks in one tick go out one at a time; the page\'s own title comes back once, never a cf-open value', () => {
  const p = page();
  p.run();
  assert.equal(p.window.open('https://a.test/1'), null);
  assert.equal(p.window.open('https://b.test/2'), null);
  p.flush();
  assert.deepEqual(p.titles, ['cf-open:https://a.test/1', 'cf-open:https://b.test/2', 'Chat · CertiFried']);
  assert.equal(p.title, 'Chat · CertiFried');
  assert.ok(p.timers.length === 0);
  // later asks start from the page's title again
  p.window.open('https://c.test/');
  p.flush();
  assert.deepEqual(p.titles.slice(3), ['cf-open:https://c.test/', 'Chat · CertiFried']);
});

test('page guard: a title that already is a cf-open value is never put back', () => {
  const p = page('cf-open:https://stale.test/');
  p.run();
  p.window.open('https://a.test/');
  p.flush();
  assert.deepEqual(p.titles, ['cf-open:https://a.test/', '']);
});

test('page guard: only http(s), at most 2048 characters, relative addresses made absolute, at most 4 waiting', () => {
  const p = page();
  p.run();
  p.window.open('file:///C:/Windows/win.ini');
  p.window.open('ms-settings:privacy');
  p.window.open('javascript:alert(1)');
  p.window.open(`https://a.test/${'x'.repeat(2048)}`);
  p.flush();
  assert.deepEqual(p.titles, [], 'nothing asked');
  p.window.open('/stream/bot/dock/activity');
  p.flush();
  assert.equal(p.titles[0], 'cf-open:https://certifriedmultitool.com/stream/bot/dock/activity');
  const q = page();
  q.run();
  for (let i = 0; i < 8; i++) q.window.open(`https://a.test/${i}`);
  q.flush();
  assert.equal(q.titles.filter((t) => t.startsWith('cf-open:')).length, 5, 'one sent at once, 4 waiting, the rest dropped');
});

test('page guard: new-window and middle clicks are cancelled and asked; plain and right clicks are left alone', () => {
  const p = page();
  p.run();
  assert.equal(p.event('click', { target: p.anchor('https://a.test/', '_blank') }), true);
  assert.equal(p.event('click', { target: p.anchor('https://b.test/'), ctrlKey: true }), true);
  assert.equal(p.event('click', { target: p.anchor('https://c.test/') }), false, 'same-tab click: the bridge\'s navigation guard sees it');
  assert.equal(p.event('auxclick', { target: p.anchor('https://d.test/'), button: 1 }), true);
  assert.equal(p.event('auxclick', { target: p.anchor('https://e.test/'), button: 2 }), false, 'right click: the menu');
  assert.equal(p.event('click', { target: { closest: () => null } }), false);
  p.flush();
  assert.deepEqual(p.titles.filter((t) => t.startsWith('cf-open:')), ['cf-open:https://a.test/', 'cf-open:https://b.test/', 'cf-open:https://d.test/']);
  assert.ok(p.handlers.click.every((h) => h.capture === true), 'capture phase, before the page\'s own handlers');
});

test('page guard: idempotent per document (it runs at every load end and while a page starts)', () => {
  const p = page();
  p.run();
  p.run();
  p.run();
  assert.equal(p.handlers.click.length, 1);
  assert.equal(p.handlers.auxclick.length, 1);
});
