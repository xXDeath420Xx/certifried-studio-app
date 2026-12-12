// CertiFried bridge: the guard run in every page a CertiFried dock shows (Task 2.7; dock-rules.hpp pageGuardScript).
// Compiled into the bridge as text (CMake embeds this file); tested in node by tests/page-guard.test.mjs.
//
// obs-browser hands a pop-up's or a middle-clicked link's address to QDesktopServices::openUrl whatever its scheme,
// with no hook for the bridge. So this guard cancels window.open, new-window clicks and middle clicks, and asks the
// bridge instead through the page title: "cf-open:<absolute http(s) address>" (the bridge takes http(s) only, at
// most 2048 characters, through the dock's own rule, its 2 s gate and shell.open). The title channel is
// unauthenticated by design: the page can ask for no more than a target=_blank link could.
//
// Asks are sent one at a time, 50 ms apart, and the page's own title is put back once the queue is empty; it is
// never put back to a "cf-open:" value. At most 4 asks wait; more are dropped. Idempotent per document.
(function () {
  if (window.__cfGuard) return;
  window.__cfGuard = 1;
  var PREFIX = 'cf-open:';
  var MAX = 2048;
  var queue = [];
  var original = null;
  var busy = false;
  function next() {
    if (!queue.length) {
      busy = false;
      if (original !== null) document.title = original;
      original = null;
      return;
    }
    document.title = PREFIX + queue.shift();
    setTimeout(next, 50);
  }
  function ask(u) {
    var a;
    try { a = new URL(String(u), location.href).href; } catch (e) { return; }
    if (!/^https?:/i.test(a) || a.length > MAX || queue.length >= 4) return;
    queue.push(a);
    if (busy) return;
    busy = true;
    var t = String(document.title);
    original = t.indexOf(PREFIX) === 0 ? '' : t;
    next();
  }
  window.open = function (u) { ask(u); return null; };
  function link(e) { return e.target && e.target.closest ? e.target.closest('a[href]') : null; }
  document.addEventListener('click', function (e) {
    var a = link(e);
    if (!a) return;
    if ((a.target && a.target !== '_self') || e.ctrlKey || e.shiftKey || e.metaKey) {
      e.preventDefault();
      ask(a.href);
    }
  }, true);
  document.addEventListener('auxclick', function (e) {
    var a = link(e);
    if (a && e.button === 1) {
      e.preventDefault();
      ask(a.href);
    }
  }, true);
})();
