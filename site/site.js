// The page works without this file (in English): it adds the other languages, motion, the covers, the tabs and the theme button.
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

  // the language: English is in the page, another one is one file (lang/<code>.json) and the app's pictures in it
  var english = null, words = {}, menu = document.getElementById('lang');
  var names = { en: 'English', bg: 'Български', cs: 'Čeština', da: 'Dansk', de: 'Deutsch', el: 'Ελληνικά', es: 'Español (España)',
    'es-419': 'Español (Latinoamérica)', fi: 'Suomi', fr: 'Français', hu: 'Magyar', id: 'Bahasa Indonesia', it: 'Italiano',
    ja: '日本語', ko: '한국어', nb: 'Norsk', nl: 'Nederlands', pl: 'Polski', 'pt': 'Português (Portugal)', 'pt-BR': 'Português (Brasil)',
    ro: 'Română', ru: 'Русский', sv: 'Svenska', th: 'ไทย', tr: 'Türkçe', uk: 'Українська', vi: 'Tiếng Việt', 'zh-CN': '简体中文', 'zh-TW': '繁體中文' };
  var marks = [['data-i', null], ['data-i-alt', 'alt'], ['data-i-aria', 'aria-label'], ['data-i-content', 'content']];
  function apply(lang, table) {
    marks.forEach(function (m, n) {
      all('[' + m[0] + ']').forEach(function (node) {
        var key = node.getAttribute(m[0]), kept = 'en' + n;
        if (node[kept] === undefined) node[kept] = m[1] ? node.getAttribute(m[1]) : node.textContent;
        var text = table[key] || node[kept];
        if (m[1]) node.setAttribute(m[1], text); else node.textContent = text;
      });
    });
    all('[data-app]').forEach(function (img) {
      var path = 'assets/app/' + lang + '/' + img.dataset.app;
      img.previousElementSibling.srcset = path + '-s.webp';
      img.src = path + '.webp';
    });
    root.lang = lang;
    root.classList.remove('i18n-wait');
    spy();
    toTab(tabs[picked]);
  }
  function speak(lang) {
    if (lang === 'en') { apply('en', {}); return; }
    fetch('lang/' + lang + '.json').then(function (r) { if (!r.ok) throw 0; return r.json(); })
      .then(function (table) { if (menu.value === lang) apply(lang, table); })
      .catch(function () { root.classList.remove('i18n-wait'); });
  }
  window.Q1.langs.forEach(function (code) { menu.add(new Option(names[code], code)); });
  menu.value = root.dataset.lang;
  menu.hidden = false;
  menu.addEventListener('change', function () {
    try { localStorage.setItem('q1-lang', menu.value); } catch (e) { /* not kept */ }
    speak(menu.value);
  });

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

  // the film starts by itself; with reduced motion only its poster shows
  var film = document.querySelector('.film video');
  function play() {
    if (calm.matches) { film.removeAttribute('autoplay'); film.pause(); return; }
    var p = film.play();
    if (p) p.catch(function () { /* refused: the poster stays */ });
  }
  film.muted = true;
  if (calm.matches) play();
  film.addEventListener('canplay', function () { if (seen) play(); });

  // the games behind the first screen: real covers from Steam, as the app shows them, VR or not; the drawn tile stays
  // under a cover that does not come
  var games = [620980, 546560, 438100, 450390, 617830, 823500, 1592190, 629730, 448280, 739630, 620, 400, 220, 413150,
    367520, 1145360, 504230, 105600, 292030, 1245620, 1086940, 427520, 264710, 268910, 588650, 646570, 1794680, 548430,
    782330, 753640, 322330, 227300];
  for (var g = games.length - 1; g > 0; g--) { var h = Math.floor(Math.random() * (g + 1)), k = games[g]; games[g] = games[h]; games[h] = k; }
  var narrow = matchMedia('(max-width: 860px)').matches;
  games = games.slice(0, narrow ? 10 : 24);
  all('.wall .col').slice(0, narrow ? 5 : 8).forEach(function (col, c) {
    all('i', col).forEach(function (tile, r) {
      var img = new Image();
      img.alt = '';
      img.referrerPolicy = 'no-referrer';
      img.loading = 'lazy';
      img.onload = function () { img.classList.add('in'); };
      img.onerror = function () { img.remove(); };
      img.src = 'https://cdn.cloudflare.steamstatic.com/steam/apps/' + games[(c * 3 + r % 5) % games.length] + '/library_600x900.jpg';
      tile.appendChild(img);
    });
  });

  if (!('IntersectionObserver' in window)) { all('.reveal').forEach(function (n) { n.classList.add('in'); }); return; }

  new IntersectionObserver(function (entries) {
    seen = entries[0].isIntersecting;
    if (seen) play(); else film.pause();
  }).observe(film);

  new IntersectionObserver(function (entries) {
    clearInterval(turn);
    if (!entries[0].isIntersecting || calm.matches || touched) return;
    turn = setInterval(function () {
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
  if (root.dataset.lang !== 'en') speak(root.dataset.lang);
})();
