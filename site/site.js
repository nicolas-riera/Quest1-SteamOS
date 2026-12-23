// The page works without this file: it only adds motion, the tabs of the app's window and the dark/light button.
(function () {
  'use strict';
  var root = document.documentElement;
  var calm = matchMedia('(prefers-reduced-motion: reduce)');
  var all = function (s, from) { return Array.prototype.slice.call((from || document).querySelectorAll(s)); };

  // dark or light
  var button = document.getElementById('theme');
  button.hidden = false;
  button.addEventListener('click', function () {
    var dark = root.dataset.theme ? root.dataset.theme === 'dark' : matchMedia('(prefers-color-scheme: dark)').matches;
    root.dataset.theme = dark ? 'light' : 'dark';
    try { localStorage.setItem('q1-theme', root.dataset.theme); } catch (e) { /* not kept */ }
  });

  // An underline that goes to its place on a damped spring, as the app's bars do (ui/widgets.slint, Follow).
  function glider(box) {
    var mark = document.createElement('i');
    mark.className = 'glide';
    mark.setAttribute('aria-hidden', 'true');
    box.appendChild(mark);
    var at = [0, 0], speed = [0, 0], to = [0, 0], last = 0, running = false;
    function paint() { mark.style.transform = 'translateX(' + at[0] + 'px)'; mark.style.width = Math.max(0, at[1]) + 'px'; }
    function frame(now) {
      var dt = Math.min(0.05, (now - last) / 1000), pace = 16, decay = Math.exp(-pace * dt), moving = false;
      last = now;
      for (var i = 0; i < 2; i++) {
        var off = at[i] - to[i], v = speed[i];
        at[i] = to[i] + (off + (v + pace * off) * dt) * decay;
        speed[i] = (v - pace * (v + pace * off) * dt) * decay;
        if (Math.abs(at[i] - to[i]) > 0.3 || Math.abs(speed[i]) > 3) moving = true; else at[i] = to[i];
      }
      paint();
      running = moving;
      if (moving) requestAnimationFrame(frame);
    }
    return function (item) {
      if (!item || !item.offsetParent) { mark.classList.remove('lit'); return; }
      to = [item.offsetLeft, item.offsetWidth];
      if (calm.matches || !mark.classList.contains('lit')) { at = to.slice(); speed = [0, 0]; paint(); }
      else if (!running) { running = true; last = performance.now(); requestAnimationFrame(frame); }
      mark.classList.add('lit');
    };
  }

  // the header: the underline is under the section being read
  var nav = document.querySelector('.links'), links = all('a', nav), toNav = glider(nav), current = null;
  function spy() {
    var found = null;
    links.forEach(function (a) {
      var s = document.querySelector(a.getAttribute('href'));
      if (s.getBoundingClientRect().top < innerHeight * 0.4) found = a;
    });
    current = found;
    links.forEach(function (a) { a.classList.toggle('here', a === found); });
    toNav(found);
  }
  var waiting = false;
  addEventListener('scroll', function () {
    if (waiting) return;
    waiting = true;
    requestAnimationFrame(function () { waiting = false; spy(); });
  }, { passive: true });
  nav.addEventListener('pointerover', function (e) { var a = e.target.closest('a'); if (a) toNav(a); });
  nav.addEventListener('pointerleave', function () { toNav(current); });

  // the pages of the app
  var list = document.querySelector('.tabs'), tabs = all('[role="tab"]', list), toTab = glider(list);
  var picked = 0, touched = false, seen = false, turn = 0;
  function pick(i, focus) {
    picked = (i + tabs.length) % tabs.length;
    tabs.forEach(function (t, n) {
      var on = n === picked;
      t.setAttribute('aria-selected', on);
      t.tabIndex = on ? 0 : -1;
      document.getElementById(t.getAttribute('aria-controls')).classList.toggle('on', on);
    });
    toTab(tabs[picked]);
    if (focus) tabs[picked].focus();
  }
  function stopTurning() { touched = true; clearInterval(turn); }
  list.addEventListener('click', function (e) {
    var t = e.target.closest('[role="tab"]');
    if (t) { stopTurning(); pick(tabs.indexOf(t)); }
  });
  list.addEventListener('keydown', function (e) {
    var to = { ArrowRight: picked + 1, ArrowLeft: picked - 1, Home: 0, End: tabs.length - 1 }[e.key];
    if (to === undefined) return;
    e.preventDefault();
    stopTurning();
    pick(to, true);
  });

  // the installation's bar, only while it is on screen
  var parts = all('[data-parts] .track'), weights = parts.map(function (p) { return parseFloat(p.style.flex) || 1; });
  var total = weights.reduce(function (a, b) { return a + b; }, 0);
  var names = ["The installer's files", 'Starting the installer', 'Getting ready', 'SteamOS', 'SteamOS packages', 'SteamVR', 'Steam',
    'Headset and controller tracking', 'Hand tracking', 'Fitting it to the Oculus Quest', 'Checking', 'Boot image'];
  var percent = document.querySelector('[data-percent]'), remains = document.querySelector('[data-remains]'), step = document.querySelector('[data-step]');
  var value = 0.45, ticking = 0;
  function show() {
    var from = 0, working = 0;
    parts.forEach(function (p, i) {
      var v = Math.max(0, Math.min(1, (value * total - from) / weights[i]));
      p.firstElementChild.style.width = v * 100 + '%';
      var here = v > 0 && v < 1;
      p.classList.toggle('working', here);
      if (here) working = i;
      from += weights[i];
    });
    percent.textContent = Math.floor(value * 100) + ' %';
    var left = Math.ceil(8 * (1 - value));
    remains.textContent = left > 1 ? 'About ' + left + ' minutes left' : 'About a minute left';
    step.textContent = names[working];
  }
  show();

  if (!('IntersectionObserver' in window)) { all('.reveal').forEach(function (n) { n.classList.add('in'); }); return; }

  new IntersectionObserver(function (entries) {
    seen = entries[0].isIntersecting;
    clearInterval(turn);
    clearInterval(ticking);
    if (!seen || calm.matches) return;
    ticking = setInterval(function () { value = value >= 0.995 ? 0.02 : value + 0.004; show(); }, 300);
    if (!touched) turn = setInterval(function () {
      if (!list.parentElement.matches(':hover, :focus-within')) pick(picked + 1);
    }, 5000);
  }, { threshold: 0.4 }).observe(document.querySelector('.showcase'));

  // what comes into view rises into place, a row one after the other
  var reveal = new IntersectionObserver(function (entries) {
    var n = 0;
    entries.forEach(function (e) {
      if (!e.isIntersecting) return;
      e.target.style.setProperty('--wait', Math.min(n++ * 60, 360) + 'ms');
      e.target.classList.add('in');
      reveal.unobserve(e.target);
    });
  }, { rootMargin: '0px 0px -6% 0px' });
  all('.reveal').forEach(function (n) { reveal.observe(n); });

  // the drifting covers rest when they are out of sight
  var panel = document.querySelector('.panel');
  new IntersectionObserver(function (entries) { panel.classList.toggle('still', !entries[0].isIntersecting); }).observe(panel);

  addEventListener('resize', function () { spy(); toTab(tabs[picked]); });
  (document.fonts ? document.fonts.ready : Promise.resolve()).then(function () { spy(); toTab(tabs[picked]); });
})();
