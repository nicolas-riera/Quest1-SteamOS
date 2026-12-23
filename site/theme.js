// Before the page is drawn: the viewer's dark or light (the system's without a choice) and, from the English page, the way to
// the page in their language.
(function () {
  var root = document.documentElement;
  var langs = ['en', 'bg', 'cs', 'da', 'de', 'el', 'es', 'es-419', 'fi', 'fr', 'hu', 'id', 'it', 'ja', 'ko', 'nb', 'nl', 'pl', 'pt', 'pt-BR', 'ro', 'ru', 'sv', 'th', 'tr', 'uk', 'vi', 'zh-CN', 'zh-TW'];
  function match(tag) {
    var parts = String(tag).split('-'), lang = parts[0].toLowerCase(), rest = parts.slice(1).join('-').toUpperCase();
    if (lang === 'zh') return /HANT|TW|HK|MO/.test(rest) ? 'zh-TW' : 'zh-CN';
    if (lang === 'no' || lang === 'nn') lang = 'nb';
    if (lang === 'es' && rest && rest !== 'ES') return 'es-419';
    if (lang === 'pt') return rest === 'BR' ? 'pt-BR' : 'pt';
    return langs.indexOf(lang) >= 0 ? lang : null;
  }
  // #top is the very top, on a reload too (the browser would put the page back where it was)
  if (location.hash === '#top') {
    history.scrollRestoration = 'manual';
    history.replaceState(null, '', location.pathname + location.search);
    scrollTo(0, 0);
  } else if (history.scrollRestoration) history.scrollRestoration = location.hash ? 'manual' : 'auto';
  // with a section in the address, a reload goes to the section again (site.js, settle)
  // the way a reload comes back is kept with the page as it is left
  addEventListener('pagehide', function () { history.scrollRestoration = location.hash ? 'manual' : 'auto'; });
  var theme = null, chosen = null;
  try { theme = localStorage.getItem('q1-theme'); chosen = localStorage.getItem('q1-lang'); } catch (e) { /* private window */ }
  if (theme === 'dark' || theme === 'light') root.dataset.theme = theme;
  root.classList.add('js');
  // Each language has its own page. The English one sends a reader whose language has one to it, unless they chose
  // another in the menu (English too).
  if (root.lang === 'en') {
    var asked = /[?&]lang=([\w-]+)/.exec(location.search);
    var want = (asked && asked[1]) || chosen || (navigator.languages || [navigator.language]).map(match).filter(Boolean)[0];
    if (want && want !== 'en' && langs.indexOf(want) >= 0) location.replace(want + '/' + location.hash);
  }
})();
