// Before the page is drawn: the viewer's dark or light (the system's without a choice) and language. The page is in English;
// another language is hidden until site.js has put its words in.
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
  // The language: ?lang=xx (kept, then taken out of the address), else the one chosen before, else the browser's, else
  // English. 404.html sends the old address of a language (/fr/) here that way.
  var asked = /[?&]lang=([^&]*)/.exec(location.search), lang;
  if (asked) {
    lang = match(asked[1]) || 'en';
    if (match(asked[1])) { try { localStorage.setItem('q1-lang', lang); } catch (e) { /* not kept */ } }
    var others = location.search.slice(1).split('&').filter(function (p) { return p.indexOf('lang=') !== 0; }).join('&');
    history.replaceState(null, '', location.pathname + (others ? '?' + others : '') + location.hash);
  } else if (langs.indexOf(chosen) >= 0) lang = chosen;
  else lang = (navigator.languages || [navigator.language]).map(match).filter(Boolean)[0] || 'en';
  root.dataset.lang = lang;
  if (lang !== 'en') {
    root.classList.add('i18n-wait'); // no flash of English; shown anyway if the words are slow to come
    setTimeout(function () { root.classList.remove('i18n-wait'); }, 1500);
  }
})();
