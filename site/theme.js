// Before the page is drawn: the viewer's dark or light and language. Without a choice, the system's theme and the browser's
// language (English when the site does not have it).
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
  var theme = null, lang = null;
  try { theme = localStorage.getItem('q1-theme'); lang = localStorage.getItem('q1-lang'); } catch (e) { /* private window */ }
  var asked = /[?&]lang=([\w-]+)/.exec(location.search);
  if (asked) lang = asked[1];
  if (langs.indexOf(lang) < 0) lang = (navigator.languages || [navigator.language]).map(match).filter(Boolean)[0] || 'en';
  if (theme === 'dark' || theme === 'light') root.dataset.theme = theme;
  root.classList.add('js');
  root.dataset.lang = lang;
  window.Q1 = { langs: langs };
  if (lang !== 'en') {
    root.classList.add('i18n-wait'); // no flash of English; shown anyway if the words are slow to come
    setTimeout(function () { root.classList.remove('i18n-wait'); }, 1500);
  }
})();
