// The page works without this file (in English): it adds the other languages, motion, the covers, the tabs and the theme
// button.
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

  // The languages: English is in the page, another one is one file (lang/<code>.json) and the app's pictures in it.
  var menu = document.querySelector('details.lang'), choices = all('a[data-lang]', menu);
  var marks = [['data-i', null], ['data-i-alt', 'alt'], ['data-i-aria', 'aria-label'], ['data-i-content', 'content']];
  var english = marks.map(function (m) {
    return all('[' + m[0] + ']').map(function (node) {
      return { node: node, key: node.getAttribute(m[0]), name: m[1], text: m[1] ? node.getAttribute(m[1]) : node.textContent };
    });
  });
  var wanted = root.dataset.lang;
  function apply(lang, table) {
    // what the reader is looking at stays where it is, though the texts above change their height
    var held = scrollY > 0 && all('main [data-i], main section, footer').filter(function (n) {
      return n.offsetParent && n.getBoundingClientRect().top >= 0;
    })[0];
    var before = held && held.getBoundingClientRect().top;
    root.style.overflowAnchor = 'none';
    english.forEach(function (list) {
      list.forEach(function (w) {
        var text = table[w.key] || w.text;
        if (w.name) w.node.setAttribute(w.name, text); else w.node.textContent = text;
      });
    });
    all('img[data-app]').forEach(function (img) {
      var path = 'assets/app/' + lang + '/' + img.dataset.app;
      img.previousElementSibling.setAttribute('srcset', path + '-s.webp');
      img.setAttribute('src', path + '.webp');
    });
    root.lang = lang;
    var name = '';
    choices.forEach(function (a) {
      if (a.dataset.lang !== lang) { a.removeAttribute('aria-current'); return; }
      a.setAttribute('aria-current', 'true');
      name = a.textContent;
    });
    menu.querySelector('summary span').textContent = name;
    menu.querySelector('summary').setAttribute('aria-label', (table.language || 'Language') + ': ' + name);
    if (held) scrollBy({ top: held.getBoundingClientRect().top - before, behavior: 'instant' });
    requestAnimationFrame(function () { root.style.overflowAnchor = ''; });
    root.classList.remove('i18n-wait');
    fit();
    spy();
    markTabs();
    settle();
  }
  function speak(lang) {
    wanted = lang;
    if (lang === 'en') { apply(lang, {}); return; }
    fetch('lang/' + lang + '.json').then(function (r) { if (!r.ok) throw 0; return r.json(); })
      .then(function (table) { if (wanted === lang) apply(lang, table); })
      .catch(function () { root.classList.remove('i18n-wait'); });
  }
  menu.addEventListener('click', function (e) {
    var a = e.target.closest('a');
    if (!a || e.ctrlKey || e.metaKey || e.shiftKey) return; // a new tab or window reads ?lang=
    e.preventDefault();
    try { localStorage.setItem('q1-lang', a.dataset.lang); } catch (err) { /* not kept */ }
    menu.open = false;
    menu.querySelector('summary').focus({ preventScroll: true });
    speak(a.dataset.lang);
  });
  addEventListener('click', function (e) { if (!menu.contains(e.target)) menu.open = false; });
  menu.addEventListener('keydown', function (e) {
    if (e.key !== 'Escape' || !menu.open) return;
    menu.open = false;
    menu.querySelector('summary').focus();
  });

  // A link to a section lands under the bar, and stays there when fonts or pictures move it.
  var moved = false;
  ['wheel', 'touchstart', 'keydown', 'pointerdown'].forEach(function (type) { addEventListener(type, function () { moved = true; }, { passive: true }); });
  function settle() {
    var target = location.hash.length > 1 && document.getElementById(location.hash.slice(1));
    if (target && !moved) target.scrollIntoView({ behavior: 'instant' });
  }
  // the logo: the very top, and nothing left in the address
  document.querySelector('.brand').addEventListener('click', function (e) {
    e.preventDefault();
    scrollTo(0, 0);
    history.replaceState(null, '', location.pathname + location.search);
    spy();
  });
  // links that would run into the logo or the language menu are not shown
  function fit() {
    var bar = document.querySelector('.bar');
    bar.classList.remove('tight');
    var links = bar.querySelector('.links').getBoundingClientRect();
    if (links.width && (bar.querySelector('.brand').getBoundingClientRect().right + 12 > links.left ||
        bar.querySelector('.tools').getBoundingClientRect().left - 12 < links.right)) bar.classList.add('tight');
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

  // rows of tabs over pictures of a window: the PC app's pages, and Encore's. Each turns by itself while it is in view,
  // until a tab is chosen.
  function showcase(box) {
    var list = box.querySelector('.tabs'), tabs = all('[role="tab"]', list), glide = glider(list);
    var picked = Math.max(0, tabs.map(function (t) { return t.getAttribute('aria-selected'); }).indexOf('true'));
    var touched = false, turn = 0, turned = 0;
    var ring = box.parentElement.querySelector('.ring');
    function pick(i, focus) {
      picked = (i + tabs.length) % tabs.length;
      tabs.forEach(function (t, n) {
        var on = n === picked;
        t.setAttribute('aria-selected', on);
        t.tabIndex = on ? 0 : -1;
        document.getElementById(t.getAttribute('aria-controls')).classList.toggle('on', on);
      });
      glide(tabs[picked]);
      if (ring) ring.style.setProperty('--turn', ++turned * 90 + 'deg');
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
    return {
      mark: function () { glide(tabs[picked]); },
      watch: function () {
        new IntersectionObserver(function (entries) {
          clearInterval(turn);
          if (!entries[0].isIntersecting || calm.matches || touched) return;
          turn = setInterval(function () {
            if (!box.matches(':hover, :focus-within')) pick(picked + 1);
          }, 5000);
        }, { threshold: 0.4 }).observe(box);
      }
    };
  }
  var shows = all('.showcase').map(showcase);
  function markTabs() { shows.forEach(function (s) { s.mark(); }); }

  // the film starts by itself; with reduced motion only its poster shows
  var film = document.querySelector('.film video');
  var seen = false; // in view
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

  // Quest games under Encore: their covers on Steam; the name shows until one comes, and stays if none does
  all('[data-steam]').forEach(function (tile) {
    var img = new Image();
    img.alt = tile.textContent;
    img.referrerPolicy = 'no-referrer';
    img.onload = function () { tile.appendChild(img); }; // in the page only once it is there: never a broken picture
    img.src = 'https://cdn.cloudflare.steamstatic.com/steam/apps/' + tile.dataset.steam + '/library_600x900.jpg';
  });

  // the contributors, asked from GitHub at each visit, two minutes apart at least (it allows 60 requests an hour to an address). The last
  // answer is shown until the new one is there, and without one (it was all there was for 6 h: a new contributor was not seen, 2026-12-25)
  var section = document.getElementById('people'), board = section.querySelector('ul'), folk = [], width = 0;
  function hash(text) {
    var x = 2166136261;
    for (var i = 0; i < text.length; i++) x = Math.imul(x ^ text.charCodeAt(i), 16777619);
    return x >>> 0;
  }
  // One bubble a cell, moved inside its cell by its name's hash: placed a bit at random, the same at each visit, never
  // over one another (the float's 4 px are counted). Every other row is shifted.
  function place() {
    width = board.clientWidth;
    if (!width) return;
    var per = Math.max(2, Math.min(folk.length, Math.floor(width / 150))), cell = Math.min(190, width / per), high = folk.length > per ? 172 : 230;
    var rows = Math.ceil(folk.length / per), most = Math.log(1 + Math.max.apply(null, folk.map(function (c) { return c.contributions; })));
    all('li', board).forEach(function (li, i) {
      var c = folk[i], x = hash(c.login), size = Math.round(64 + 48 * Math.log(1 + c.contributions) / (most || 1));
      var row = Math.floor(i / per), here = row === rows - 1 ? folk.length - row * per : per;
      var box = Math.min(cell - 16, 130), slack = cell - box - 8, tall = size + 32;
      var shift = rows > 1 && here === per ? (row % 2 ? 1 : -1) * Math.min(20, (width - per * cell) / 2) : 0;
      li.style.width = box + 'px';
      li.style.left = (width - here * cell) / 2 + (i % per) * cell + 4 + slack * ((x % 1000) / 999) + shift + 'px';
      li.style.top = row * high + 6 + (high - tall - 12) * (((x >>> 10) % 1000) / 999) + 'px';
      var img = li.querySelector('img');
      img.width = img.height = size;
    });
    board.style.height = rows * high + 'px';
  }
  function show(list) {
    folk = q1People(list);
    if (!folk.length) return;
    board.textContent = '';
    folk.forEach(function (c) {
      var li = document.createElement('li'), a = document.createElement('a'), img = new Image(), name = document.createElement('span');
      var x = hash(c.login);
      a.href = c.html_url;
      a.target = '_blank';
      a.rel = 'noopener noreferrer';
      a.style.setProperty('--time', 3 + x % 300 / 100 + 's');
      a.style.setProperty('--delay', -(x % 500) / 100 + 's');
      img.alt = '';
      img.loading = 'lazy';
      img.referrerPolicy = 'no-referrer';
      img.src = c.avatar_url + (c.avatar_url.indexOf('?') < 0 ? '?' : '&') + 's=184';
      name.textContent = c.login;
      a.appendChild(img);
      a.appendChild(name);
      li.appendChild(a);
      board.appendChild(li);
    });
    section.hidden = false;
    place();
  }
  (function () {
    var kept = null;
    try { kept = JSON.parse(localStorage.getItem('q1-contributors')); } catch (e) { /* nothing kept */ }
    if (kept) show(kept.list);
    if (kept && Math.abs(Date.now() - kept.at) < 2 * 60e3) return;
    fetch('https://api.github.com/repos/nicolas-riera/Quest1-SteamOS/contributors?per_page=100')
      .then(function (r) { if (!r.ok) throw 0; return r.json(); })
      .then(function (list) {
        list = q1People(list);
        if (JSON.stringify(list) !== JSON.stringify(folk)) show(list); // the same ones stay where they are
        try { localStorage.setItem('q1-contributors', JSON.stringify({ at: Date.now(), list: list })); } catch (e) { /* not kept */ }
      })
      .catch(function () { /* what was kept stays */ });
  })();
  addEventListener('resize', function () { if (board.clientWidth !== width && folk.length) place(); });

  if (!('IntersectionObserver' in window)) { all('.reveal').forEach(function (n) { n.classList.add('in'); }); return; }

  new IntersectionObserver(function (entries) {
    seen = entries[0].isIntersecting;
    if (seen) play(); else film.pause();
  }).observe(film);

  shows.forEach(function (s) { s.watch(); });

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

  addEventListener('resize', function () { fit(); spy(); markTabs(); });
  addEventListener('load', settle);
  if (wanted !== 'en') speak(wanted);

  (document.fonts ? document.fonts.ready : Promise.resolve()).then(function () { fit(); spy(); markTabs(); settle(); });
})();
