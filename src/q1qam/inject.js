// inject.js: runs in Steam's UI JavaScript context (SharedJSContext), injected by q1qamd through Steam's CEF debug port.
// Adds an "Oculus Quest" tab to the quick menu shown in VR (docs/steam-quick-menu.md, sections 3 and 4). Nothing of
// Valve's is modified on disk: the component that builds the tab list is wrapped in memory, found by the text of its
// source (the minified names change with each Steam update, the strings do not). Every step is in a try/catch: if a
// finder fails, the menu stays as Valve made it and the reason is the script's result (q1qamd logs it).
// window.__q1qamConfig = {port, token, icon} is put before this script by q1qamd (the icon is a data URI or "").
// The mechanism (patch the tab list of the quick menu) is the one of Decky Loader's frontend, rewritten here.
(async () => {
  'use strict';
  const CFG = window.__q1qamConfig || {};
  const VERSION = 3;
  const KEY = 100; // not in Steam's tab enum (0..8)
  try { window.__q1qam && window.__q1qam.deinit && window.__q1qam.deinit(); } catch (e) { /* the old one is gone */ }
  const S = { v: VERSION, arrays: new Set(), memos: [], notes: [] };
  window.__q1qam = S;
  const note = (...a) => { S.notes.push(a.join(' ')); };

  // ---- 1-2 (webpack): Steam's UI up to the client of 2026-12-16 beta: one webpack bundle (sp.js) whose module
  // registry gives the quick menu's module, its component and memos, and Steam's own components by their modules ----
  const findWebpack = () => {
    let req;
    window.webpackChunksteamui.push([[Symbol('q1qam')], {}, (r) => { req = r; }]);
    let modId = null, src = '';
    for (const id of Object.keys(req.m)) {
      let s;
      try { s = req.m[id].toString(); } catch (e) { continue; }
      if (s.includes('QuickAccess-Menu') && s.includes('QuickAccessMenuBrowserView')) { modId = id; src = s; break; }
    }
    if (!modId) return 'found QAM: no (module)';
    const ex = req(modId);
    const vals = Object.values(ex);
    const Ye = vals.find((v) => typeof v === 'function' && v.toString().includes('QuickAccess-Menu'));
    const memos = vals.filter((v) => v && v.$$typeof && typeof v.type === 'function' &&
      /QuickAccessMenu(BrowserView|Embedded)/.test(v.type.toString()));
    if (!Ye || !memos.length) return 'found QAM: no (component ' + !!Ye + ', memos ' + memos.length + ')';
    const idOf = (v) => { const m = src.match(new RegExp('(?:^|[^\\w$])' + v.replace(/\$/g, '\\$') + '=t\\((\\d+)\\)')); return m && m[1]; };
    const comp = (m, i, j) => { const id = idOf(m[i]); if (!id) throw new Error('no module for ' + m[i]); return req(id)[m[j]]; };
    const mF = src.match(/\(0,([\w$]+)\.jsxs\)\(([\w$]+)\.([\w$]+),\{id:"QuickAccess-Menu"/);
    const mS = src.match(/\(0,[\w$]+\.jsxs\)\(([\w$]+)\.([\w$]+),\{title:[\w$]+,children:\[\(0,[\w$]+\.jsx\)\(\1\.([\w$]+),\{children/);
    const mB = src.match(/\(([\w$]+)\.([\w$]+),\{onActivate:\(\)=>[\w$]+\.Settings\("System"\),bottomSeparator/);
    const mR = src.match(/([\w$]+)\.useRef\(/);
    if (!mF || !mS || !mR) return 'found QAM: yes, finders: Focusable ' + !!mF + ' Section ' + !!mS + ' React ' + !!mR;
    const jsxRt = req(idOf(mF[1]));
    const inModule = (marker, re) => {
      for (const id of Object.keys(req.m)) {
        let s;
        try { s = req.m[id].toString(); } catch (e) { continue; }
        if (!s.includes(marker)) continue;
        const m = s.match(re);
        if (!m) continue;
        const v = m[1].replace(/\$/g, '\\$');
        const mid = s.match(new RegExp('(?:^|[^\\w$])' + v + '=t\\((\\d+)\\)'));
        return mid ? req(mid[1])[m[2]] : null;
      }
      return null;
    };
    let Toggle = null, Slider = null, DialogButton = null;
    try {
      const mT = src.match(/\(([\w$]+)\.([\w$]+),\{checked:[\w$]+,onChange:/);
      Toggle = mT ? comp(mT, 1, 2) : null;
      Slider = inModule('#QuickAccess_Tab_Perf_LimitFrameRate"', /\(0,[\w$]+\.jsx\)\(([\w$]+)\.([\w$]+),\{className:[\w$]+,label:\(0,[\w$]+\.we\)\("#QuickAccess_Tab_Perf_LimitFrameRate"/);
    } catch (e) { note('led components:', e.message); }
    try {
      for (const id of Object.keys(req.m)) {
        let s2;
        try { s2 = req.m[id].toString(); } catch (e) { continue; }
        if (!s2.includes('"DialogButton"') || !s2.includes('"_DialogLayout"') || !s2.includes('"Secondary"')) continue;
        DialogButton = Object.values(req(id)).find((v) => v && v.render && /DialogButton[^]*Secondary/.test(v.render.toString()));
        if (DialogButton) break;
      }
    } catch (e) { note('button:', e.message); }
    return { how: 'webpack', React: req(idOf(mR[1])), jsx: jsxRt.jsx, jsxs: jsxRt.jsxs, Focusable: comp(mF, 2, 3),
      Section: comp(mS, 1, 2), Row: comp(mS, 1, 3), Button: mB ? comp(mB, 1, 2) : null, Toggle, Slider, DialogButton, Ye, memos };
  };

  // ---- 1-2 (modules): since the client of 2026-12-16 (beta), Steam's UI is native ES modules (library.js and
  // chunk~*.js files that import each other; no webpack, no sp.js; issue #113). The quick menu's module is the loaded
  // chunk whose text has its strings. Its own components (the menu, its memos) are not exported: the menu is found
  // when it is rendered (isYe below). Steam's components it uses are imported, so a name it uses is followed to the
  // chunk and the export it comes from, and that chunk imported again: a module already loaded is the same instance.
  // React and the JSX runtime are CommonJS modules bundled as functions that return their exports (X=interop(req())).
  // Section and Row may be local to the module: Section a div with its class, Row a component a factory makes from a
  // class (2026-12-18: `function rC(e){...className:r_t` and `iC=due(o_t)`).
  const findModules = async () => {
    const urls = [...new Set(performance.getEntriesByType('resource').map((e) => e.name)
      .filter((u) => /^https:\/\/steamloopback\.host\/(chunk~[0-9a-f]+|library)\.js(\?|$)/.test(u)))];
    const texts = await Promise.all(urls.map((u) => fetch(u).then((r) => r.text()).catch(() => '')));
    const at = texts.findIndex((t) => t.includes('QuickAccessMenuBrowserView') && t.includes('QuickAccess-Menu'));
    if (at < 0) return 'found QAM: no (module, ' + urls.length + ' chunks)';
    const url = urls[at], src = texts[at];
    const imports = new Map(); // a name the module uses -> [the chunk it comes from, its export there]
    for (const m of src.matchAll(/import\{([^}]*)\}from"([^"]+)"/g)) {
      const file = new URL(m[2], url).href;
      for (const part of m[1].split(',')) {
        const [a, b] = part.split(' as ');
        if (a && a.trim()) imports.set((b || a).trim(), [file, a.trim()]);
      }
    }
    const esc = (v) => v.replace(/\$/g, '\\$');
    const get = async (l) => { const e = imports.get(l); return e ? (await import(e[0]))[e[1]] : undefined; };
    const I = '[\\w$]+', Q = '[`"]';
    const str = (v) => { const m = src.match(new RegExp('[,;\\s]' + esc(v) + '=' + Q + '([^`"]+)' + Q)); return m && m[1]; };
    const cjs = async (v) => {
      const m = src.match(new RegExp('(?:^|[^\\w$.])' + esc(v) + '=(?:' + I + '\\()?(' + I + ')\\(\\)'));
      const f = m && await get(m[1]);
      return typeof f === 'function' ? f() : undefined;
    };
    const mF = src.match(new RegExp('\\(0,(' + I + ')\\.jsxs\\)\\((' + I + '),\\{id:' + Q + 'QuickAccess-Menu' + Q));
    const mS = src.match(new RegExp('\\(0,' + I + '\\.jsxs\\)\\((' + I + '),\\{title:' + I + ',children:\\[\\(0,' + I + '\\.jsx\\)\\((' + I + '),\\{children'));
    const mR = src.match(new RegExp('[=,;\\s(](' + I + ')\\.memo\\(function\\(' + I + '\\)\\{[^]{0,300}QuickAccessMenuBrowserView'));
    if (!mF || !mS || !mR) return 'found QAM: yes, finders: Focusable ' + !!mF + ' Section ' + !!mS + ' React ' + !!mR;
    const React = await cjs(mR[1]), jsxRt = await cjs(mF[1]);
    if (!React || !React.useState || !jsxRt || !jsxRt.jsx) return 'found QAM: yes, React ' + !!(React && React.useState) + ', jsx ' + !!(jsxRt && jsxRt.jsx);
    const jsx = jsxRt.jsx;
    let Section = await get(mS[1]);
    if (!Section) {
      const m = src.match(new RegExp('function ' + esc(mS[1]) + '\\(' + I + '\\)\\{[^]{0,200}?className:(' + I + ')'));
      const c = m && str(m[1]);
      if (c) Section = (p) => jsx('div', { className: c, children: p.children });
    }
    let Row = await get(mS[2]);
    if (!Row) {
      const m = src.match(new RegExp('(?:^|[^\\w$.])' + esc(mS[2]) + '=(' + I + ')\\((' + I + ')\\)'));
      const make = m && await get(m[1]), c = m && str(m[2]);
      if (typeof make === 'function' && c) Row = make(c);
    }
    const mB = src.match(new RegExp('\\((' + I + '),\\{onActivate:\\(\\)=>' + I + '\\.Settings\\(' + Q + 'System' + Q + '\\),bottomSeparator'));
    let Toggle = null, Slider = null, DialogButton = null;
    try {
      const mT = src.match(new RegExp('\\((' + I + '),\\{checked:' + I + ',onChange:'));
      Toggle = mT ? await get(mT[1]) : null;
      const mSl = src.match(new RegExp('\\(0,' + I + '\\.jsx\\)\\((' + I + '),\\{className:' + I + ',label:(?:\\(0,' + I + '\\.' + I + '\\)|' + I + ')\\(' + Q + '#QuickAccess_Tab_Perf_LimitFrameRate' + Q));
      Slider = mSl ? await get(mSl[1]) : null;
    } catch (e) { note('led components:', e.message); }
    // Steam's DialogButton (secondary): the export whose render adds the "DialogButton" and "Secondary" classes
    try {
      for (let k = 0; k < urls.length && !DialogButton; k++) {
        if (!texts[k].includes('DialogButton') || !texts[k].includes('Secondary')) continue;
        const ns = await import(urls[k]);
        DialogButton = Object.values(ns).find((v) => {
          try { return v && v.render && /DialogButton[^]*Secondary/.test(v.render.toString()); } catch (e) { return false; }
        }) || null;
      }
    } catch (e) { note('button:', e.message); }
    return { how: 'modules', React, jsx, jsxs: jsxRt.jsxs, Focusable: await get(mF[2]), Section, Row,
      Button: mB ? await get(mB[1]) : null, Toggle, Slider, DialogButton, Ye: null, memos: [], src };
  };

  try {
    const found = window.webpackChunksteamui ? findWebpack() : await findModules();
    if (typeof found === 'string') return found;
    const { React, jsx, jsxs, Focusable, Section, Row, Button, Toggle, Slider, DialogButton, memos, src } = found;
    let Ye = found.Ye; // the menu's component: known here (webpack), or when first seen rendered (modules)
    if (!React || !jsx || !Focusable || !Section || !Row) {
      return 'found QAM: yes (' + found.how + '), components missing: React ' + !!React + ', jsx ' + !!jsx + ', Focusable ' +
        !!Focusable + ', Section ' + !!Section + ', Row ' + !!Row;
    }
    const haveLed = !!(Toggle && Slider);

    // our words in Steam's language (src/q1lang, from q1qamd), English where there are none. Steam reloads this
    // context when its language changes, and q1qamd injects again.
    let lang = CFG.lang;
    try {
      lang = (await Promise.race([window.SteamClient.Settings.GetCurrentLanguage(),
        new Promise((done) => setTimeout(done, 2000))])) || lang;
    } catch (e) { /* not there: the registry's */ }
    const words = (CFG.words && CFG.words[lang]) || {};
    const t = (key, english) => words[key] || english;

    // ---- 3. the local service ----
    const api = (method, path, body) => fetch('http://127.0.0.1:' + CFG.port + path, {
      method, headers: { 'X-Q1QAM-Auth': CFG.token, 'Content-Type': 'application/json' },
      body: body ? JSON.stringify(body) : undefined,
    }).then((r) => r.json().then((j) => ({ ok: r.ok, j })));

    // ---- 4. our tab ----
    class Boundary extends React.Component {
      constructor(p) { super(p); this.state = { bad: false }; }
      static getDerivedStateFromError() { return { bad: true }; }
      componentDidCatch(e) { note('error in our UI' + (this.props.name ? ' (' + this.props.name + ')' : '') + ':', e && e.message); }
      render() { return this.state.bad ? null : this.props.children; }
    }
    // Hands and controllers: one Steam button, only when hand tracking is on and the automatic switch is off.
    const Panel = () => {
      const [st, setSt] = React.useState(null);
      const [busy, setBusy] = React.useState(false);
      const last = React.useRef('');
      // a state is set only when it changed: no repaint of the menu while nothing happens
      const refresh = React.useCallback(() => api('GET', '/state').then((r) => {
        const j = r.ok ? r.j : null;
        const k = JSON.stringify(j);
        if (k !== last.current) { last.current = k; setSt(j); }
      }).catch(() => {}), []);
      React.useEffect(() => {
        refresh();
        const t = setInterval(refresh, 2000); // the popup's contents exist only while the menu is open
        return () => clearInterval(t);
      }, [refresh]);
      if (!st || !st.handTracking || st.handAutoSwitch) return null;
      const hands = st.mode === 'hands';
      // busy until the driver reports the new mode (or 4 s): with one look 700 ms later, a switch that took longer
      // still showed the old label and asked for a second press
      const toggle = () => {
        if (busy) return;
        setBusy(true);
        const want = hands ? 'controllers' : 'hands';
        const t0 = Date.now();
        const wait = () => api('GET', '/state').then((r) => {
          if ((r.ok && r.j.mode === want) || Date.now() - t0 > 4000) { refresh(); setBusy(false); }
          else setTimeout(wait, 250);
        }).catch(() => setBusy(false));
        api('POST', '/hands', { mode: want }).then(() => setTimeout(wait, 250)).catch(() => setBusy(false));
      };
      const label = hands ? t('qam.toControllers', 'Switch to Controllers') : t('qam.toHands', 'Switch to Hand Tracking');
      const btn = DialogButton
        ? jsx(DialogButton, { onClick: toggle, disabled: busy, children: label })
        : jsx(Focusable, { focusable: true, onActivate: toggle, style: { padding: '8px 12px' }, children: label });
      return jsx(Section, { children: jsx(Row, { children: btn }) });
    };
    // The power LED (docs/power-led.md): the toggle, and the effect with the settings it has, from what q1qamd lists.
    const PRESETS = [['red', 'Red', 'ff0000'], ['orange', 'Orange', 'ff4600'], ['yellow', 'Yellow', 'ffc800'], ['green', 'Green', '00ff00'],
      ['cyan', 'Cyan', '00ffff'], ['blue', 'Blue', '0000ff'], ['purple', 'Purple', '8000ff'], ['magenta', 'Magenta', 'ff00ff'],
      ['pink', 'Pink', 'ff3070'], ['warmWhite', 'Warm white', 'ff8030'], ['white', 'White', 'ffffff']]
      .map(([k, english, hex]) => [t('color.' + k, english), hex]);
    const DEFAULT_COLORS = ['ff0000', '00ff00', '0000ff'];
        const sl = (key, props) => jsx(Boundary, { name: 'slider ' + key, children: jsx(Slider, props) }, key);
    const LedPanel = () => {
      const [led, setLed] = React.useState(null);
      const pend = React.useRef({});
      const tm = React.useRef(null);
      React.useEffect(() => {
        api('GET', '/led').then((r) => setLed(r.ok && !r.j.err ? r.j : null)).catch(() => setLed(null));
        return () => clearTimeout(tm.current);
      }, []);
      // sliders send a value per step: one request 300 ms after the last change
      const send = (patch, now) => {
        setLed((l) => ({ ...l, ...patch }));
        Object.assign(pend.current, patch);
        clearTimeout(tm.current);
        const go = () => { const p = pend.current; pend.current = {}; api('POST', '/led', p).catch(() => {}); };
        if (now) go(); else tm.current = setTimeout(go, 300);
      };
      // the LED's colour now, 4 times a second while this section is shown; the dot is repainted only when it changes
      const [dot, setDot] = React.useState('000000');
      const lastDot = React.useRef('');
      React.useEffect(() => {
        const t = setInterval(() => api('GET', '/led/color').then((r) => {
          if (r.ok && r.j.color !== lastDot.current) { lastDot.current = r.j.color; setDot(r.j.color); }
        }).catch(() => {}), 250);
        return () => clearInterval(t);
      }, []);
      if (!led) return null;
      const fx = led.effects.find((e) => e.name === led.effect) || {};
      const rows = [jsx(Row, { children: jsx(Boundary, { name: 'toggle', children: jsx(Toggle, { label: t('qam.ledOverride', 'Override Power LED'), checked: led.override,
        description: t('qam.ledOverrideText', 'Off: the LED shows the battery. On: the effect below.'), bottomSeparator: 'none',
        onChange: (v) => send({ override: v ? 1 : 0 }, true) }) }) }, 'ov')];
      rows.splice(1, 0, jsx(Row, { children: jsxs('div', { style: { display: 'flex', alignItems: 'center', gap: '8px' }, children: [
        jsx('div', { style: { width: '14px', height: '14px', borderRadius: '7px', background: '#' + dot, border: '1px solid #8a8a8a' } }),
        jsx('div', { style: { fontSize: '13px', opacity: 0.8 }, children: t('qam.ledNow', 'Power LED now') })] }) }, 'dot'));
      // choices are Steam's slider with the option names as its value text (its dropdown needs a context of its own)
      const pick = (key, label, opts, cur, onPick) => {
        const i = Math.max(0, opts.findIndex((o) => o.data === cur));
        return sl(key, { label, value: i, min: 0, max: opts.length - 1, step: 1, showValue: true, renderValue: (v) => (opts[v] || opts[i]).label,
          layout: 'below', bottomSeparator: 'none', onChange: (v) => { if (opts[v] && opts[v].data !== cur) onPick(opts[v].data); } });
      };
      if (led.override) {
        rows.push(pick('fx', t('qam.effect', 'Effect'), led.effects.map((e) => ({ data: e.name, label: t('effect.' + e.name, e.name.replace(/_/g, ' ')) })),
          led.effect, (d) => send({ effect: d })));
        for (let i = 0; i < (fx.colors || 0); i++) {
          const cur = led.colors[i] || '';
          const opts = PRESETS.map(([n, h]) => ({ data: h, label: n }));
          if (cur && !PRESETS.some(([, h]) => h === cur)) opts.push({ data: cur, label: '#' + cur });
          if (!cur) opts.unshift({ data: '', label: t('qam.effectDefault', 'Effect default') });
          rows.push(pick('c' + i, fx.colors > 1 ? t('qam.colourN', 'Colour {0}').replace('{0}', i + 1) : t('qam.colour', 'Colour'), opts, cur,
            (d) => { if (d) send({ colors: Array.from({ length: fx.colors }, (_, j) => (j === i ? d : led.colors[j] || DEFAULT_COLORS[j])) }); }));
        }
        if (fx.source) rows.push(pick('src', t('qam.loadOf', 'Load of'), [{ data: 'gpu', label: 'GPU' }, { data: 'cpu', label: 'CPU' }], led.source, (d) => send({ source: d })));
        if (fx.speed) rows.push(sl('sp', { label: t('qam.speed', 'Speed'), value: led.speed, min: 0.25, max: 4, step: 0.25, showValue: true, valueSuffix: 'x',
          layout: 'below', bottomSeparator: 'none', onChange: (v) => send({ speed: v }) }));
        if (fx.floor) rows.push(sl('fl', { label: t('qam.dimmest', 'Dimmest level'), value: Math.round(led.floor * 100), min: 0, max: 100, step: 5, showValue: true, valueSuffix: '%',
          layout: 'below', bottomSeparator: 'none', onChange: (v) => send({ floor: v / 100 }) }));
        if (led.effect !== 'off') rows.push(sl('br', { label: t('qam.brightness', 'Brightness'), value: Math.round(led.brightness * 100), min: 1, max: 100, step: 1, showValue: true, valueSuffix: '%',
          layout: 'below', bottomSeparator: 'none', onChange: (v) => send({ brightness: v / 100 }) }));
      }
      return jsxs(Section, { children: rows });
    };
    const icon = CFG.icon
      ? jsx('div', { style: { width: '30px', height: '24px', margin: '12px 10px', background: 'currentColor', // same 24 px band and margins as Steam's SVG tab icons (centred in the 48 px button)
         WebkitMaskImage: 'url(' + CFG.icon + ')',
        WebkitMaskSize: 'contain', WebkitMaskRepeat: 'no-repeat', WebkitMaskPosition: 'center' } })
      : jsx('svg', { width: 30, height: 24, viewBox: '0 0 30 24', style: { display: 'block', margin: '12px 10px' }, // no icon given: a plain ring logo in the same box
        children: jsx('rect', { x: 2, y: 4, width: 26, height: 16, rx: 8, fill: 'none', stroke: 'currentColor', strokeWidth: 4 }) });
    const entry = {
      key: KEY, strTitle: 'Oculus Quest', title: jsx('div', { children: 'Oculus Quest' }),
      tab: jsx(Boundary, { children: icon }), panel: jsx(Boundary, { children: jsxs(React.Fragment, { children: [jsx(Panel, {}, 'hands'),
        haveLed ? jsx(Boundary, { children: jsx(LedPanel, {}) }, 'led') : null] }) }),
      vrPopupSize: 'fit-content', vrLocation: 'quick-access-menu',
    };

    // ---- 5. the patch: our component replaces the menu's, calls it, and adds the tab to the tree it returns ----
    // In VR the menu is `jsx(Ye, {vr:true,...})`, built as the popupContents prop of the dashboard bar's quick menu
    // button (a component local to its module, with the strings "VRDashboard_QuickAccessMenu" and "popupContents").
    // Nothing exports that button, and the module's export of Ye is a read-only getter, so the types are swapped on
    // React's fibers (what Decky does for its patch of an already rendered tree): the button's function by a wrapper
    // that retypes the Ye element it returns, and Ye itself on a menu already open. A re-scan (q1qamd calls rescan()
    // every 10 s) catches a button mounted later, e.g. after SteamVR restarted.
    const findTabs = (n, d) => {
      if (!n || typeof n !== 'object' || d > 14) return null;
      if (Array.isArray(n)) { for (const c of n) { const r = findTabs(c, d + 1); if (r) return r; } return null; }
      if (n.props) {
        if (Array.isArray(n.props.tabs)) return n.props.tabs;
        return findTabs(n.props.children, d + 1);
      }
      if (n.children) return findTabs(n.children, d + 1); // a portal
      return null;
    };
    // The menu's component: Ye when known; else the first function rendered whose source makes the menu's root element
    // (the quick menu module's own, not exported since Steam's UI is ES modules), which becomes Ye.
    const yeKind = new Map();
    const isYe = (f) => {
      if (typeof f !== 'function') return false;
      if (Ye) return f === Ye;
      if (f.__q1qamOrig || f.__q1qamMenu) return false;
      let k = yeKind.get(f);
      if (k === undefined) {
        k = false;
        try { k = /id:[`"]QuickAccess-Menu[`"]/.test(Function.prototype.toString.call(f)); } catch (e) { /* native */ }
        yeKind.set(f, k);
      }
      if (k) Ye = f;
      return k;
    };
    // ---- 4b. Steam's own refresh rate slider: which rates are experimental (docs/direct-scanout.md, "104 Hz", "60 Hz") ----
    // The text under it is the one of SteamVR's Video page (device/holo-steamvr.sh), in our words.
    // It shows for the rates over 72 in the slider (Samsung's panels), or for 60 where there is none (AUO's). The slider's component is not
    // exported and sits a few components deep in the Performance tab: their names, from the slider up to the tab, are read from
    // the module's text; a component whose own text draws one of them is on the way, and is given a wrapper that looks for
    // the next in what it renders. Nothing found (another Steam): no text, the menu as it is.
    const rateWay = [];
    const RATE = /#QuickAccess_Tab_Perf_RefreshRate[`"]/;
    const isRate = (text) => RATE.test(text) && text.includes('display_refresh_rates_available');
    for (const m of (src || '').matchAll(/#QuickAccess_Tab_Perf_RefreshRate[`"]/g)) {
      const at = src.lastIndexOf('function ', m.index);
      const name = /^function ([\w$]+)\(/.exec(src.slice(at, at + 80));
      if (name && isRate(src.slice(at, m.index + m[0].length))) rateWay.push(name[1]);
    }
    for (let k = 0; k < rateWay.length && rateWay.length < 6; k++) {
      const m = new RegExp('jsxs?\\)\\(' + rateWay[k].replace(/\$/g, '\\$') + ',\\{').exec(src);
      const at = m ? src.lastIndexOf('function ', m.index) : -1;
      const name = at >= 0 && /^function ([\w$]+)\(/.exec(src.slice(at, at + 80));
      if (name && !rateWay.includes(name[1])) rateWay.push(name[1]);
    }
    const experimental = (rates) => rates.map((r) => (r > 90
      ? t('video.refreshRateVeryExperimental', '{0} is very experimental: display problems may occur.')
      : t('video.refreshRateExperimental', '{0} is experimental.')).replace('{0}', r + ' Hz')).join(' ');
    const rateSeen = new Map(); // function -> its wrapper, or null: not on the way
    const rateWrapper = (f) => {
      if (typeof f !== 'function' || f.__q1qamOrig || !rateWay.length) return null;
      let w = rateSeen.get(f);
      if (w !== undefined) return w;
      w = null;
      let text = '';
      try { text = Function.prototype.toString.call(f); } catch (e) { /* native */ }
      if (isRate(text)) {
        w = function Q1RefreshRate(props) {
          const el = f(props);
          try {
            const rates = el && el.props && Array.isArray(el.props.rValues) ? el.props.rValues.filter((r, i, all) => r > 72 || (r < 72 && Math.max(...all) <= 72)) : [];
            if (rates.length) return jsx(el.type, { ...el.props, description: experimental(rates) }, el.key || undefined);
          } catch (e) { note('refresh rate:', e.message); }
          return el;
        };
      } else if (!(f.prototype && f.prototype.isReactComponent) &&
          rateWay.some((n) => text.includes('.jsx)(' + n + ',{') || text.includes('.jsxs)(' + n + ',{'))) {
        w = function Q1RateWay(props) { const el = f(props); try { rateRetype(el, 0); } catch (e) { note('refresh rate:', e.message); } return el; };
      }
      if (w) w.__q1qamOrig = f;
      rateSeen.set(f, w);
      return w;
    };
    const rateRetype = (n, d) => {
      if (!n || typeof n !== 'object' || d > 14) return;
      if (Array.isArray(n)) { n.forEach((c) => rateRetype(c, d + 1)); return; }
      const w = rateWrapper(n.type);
      if (w) n.type = w; else if (n.props) rateRetype(n.props.children, d + 1);
    };
    const W = function Q1QAMMenu(props) {
      const [, bump] = React.useState(0);
      const ret = Ye(props);
      let added = false;
      try {
        const tabs = findTabs(ret, 0);
        if (tabs && !tabs.some((t) => t && t.key === KEY)) {
          // the title as Steam's own tabs have it (their title component, a localised header): reuse their element's type
          const own = tabs.find((t) => t && t.key !== KEY && t.title && t.title.props && t.title.props.locId);
          if (own && !entry.titled) { entry.title = jsx(own.title.type, { locId: 'Oculus Quest' }); entry.titled = true; }
          tabs.push(entry); S.arrays.add(tabs); added = true;
          if (S.arrays.size > 8) S.arrays.delete(S.arrays.values().next().value); }  // (one per render: the old ones are not shown)
        if (tabs && rateWay.length) for (const t of tabs) if (t && t.key !== KEY) rateRetype(t.panel, 0);
        if (!tabs) note('no tab list in the menu');
      } catch (e) { note('tab list:', e.message); }
      // the active tab is read before the list is patched: if ours is the saved one, draw again with it in the list
      React.useEffect(() => { if (added) bump((x) => x + 1); });
      return ret;
    };
    W.__q1qamMenu = true;
    const retype = (n, d) => {
      if (!n || typeof n !== 'object' || d > 14) return;
      if (Array.isArray(n)) { n.forEach((c) => retype(c, d + 1)); return; }
      if (isYe(n.type)) { n.type = W; return; }
      if (n.props) {
        if (n.props.popupContents) retype(n.props.popupContents, d + 1);
        retype(n.props.children, d + 1);
      } else if (n.children) retype(n.children, d + 1);
    };
    const wrapper = (orig) => {
      const w = function () { const ret = orig.apply(this, arguments); try { retype(ret, 0); } catch (e) { note('retype:', e.message); } return ret; };
      w.__q1qamOrig = orig;
      return w;
    };
    const wrappers = new Map(); // original function -> our wrapper, for the button and the memo components
    for (const m of memos) {
      const orig = m.type;
      m.type = wrapper(orig);
      wrappers.set(orig, m.type);
      S.memos.push([m, orig]);
    }
    const kinds = new Map(); // function -> is it the VR quick menu button
    const isButton = (f) => {
      let k = kinds.get(f);
      if (k === undefined) {
        k = false;
        if (!f.__q1qamOrig && !f.__q1qamMenu && f !== Ye) {
          try { const s = Function.prototype.toString.call(f); k = s.includes('VRDashboard_QuickAccessMenu') && s.includes('popupContents'); } catch (e) { /* native */ }
        }
        kinds.set(f, k);
      }
      return k;
    };
    const memoSeen = new Set(memos);
    S.swapped = [];
    S.rescan = () => {
      try { scanPan(); } catch (e) { restorePan(); }
      let n = 0;
      try {
        const rootEl = document.getElementById('root');
        const rk = rootEl && Object.keys(rootEl).find((k) => k.startsWith('__reactContainer'));
        if (!rk) return 0;
        let f = rootEl[rk];
        while (f.return) f = f.return;
        const st = [f];
        while (st.length) {
          const x = st.pop();
          if (x.sibling) st.push(x.sibling);
          if (x.child) st.push(x.child);
          for (const fb of [x, x.alternate]) {
            if (!fb) continue;
            // the quick menu's memo components, not exported since Steam's UI is ES modules: found on their fibers
            const et = fb.elementType;
            if (et && et.$$typeof && typeof et.type === 'function' && !memoSeen.has(et)) {
              memoSeen.add(et);
              let src = '';
              try { src = Function.prototype.toString.call(et.type); } catch (e) { /* native */ }
              if (/QuickAccessMenu(BrowserView|Embedded)/.test(src)) {
                const orig = et.type;
                et.type = wrapper(orig);
                wrappers.set(orig, et.type);
                S.memos.push([et, orig]);
              }
            }
            const t = fb.type;
            if (typeof t === 'function') {
              let w = wrappers.get(t);
              if (!w && isButton(t)) { w = wrapper(t); wrappers.set(t, w); }
              if (w && t !== w && !t.__q1qamOrig) { S.swapped.push([fb, t]); fb.type = w; n++; }
              else if (isYe(t)) { S.swapped.push([fb, t]); fb.type = W; fb.elementType = W; n++; }
            }
            // an element already built with the old type (the popup's contents, not mounted yet)
            for (const p of [fb.memoizedProps, fb.pendingProps]) {
              if (p && p.popupContents && isYe(p.popupContents.type)) { p.popupContents.type = W; n++; }
            }
          }
        }
      } catch (e) { note('rescan:', e.message); }
      S.swappedTotal = (S.swappedTotal || 0) + n;
      return n;
    };
    let pan;
    const isBackground = (w, anim) => {
      if (anim === pan?.a && pan.effect && anim.effect === pan.effect) return anim.playState === 'running';
      const e = anim.effect, el = e?.target;
      if (!(anim instanceof w.CSSAnimation) || anim.playState !== 'running' || el?.tagName !== 'SECTION' ||
          el.clientWidth !== w.innerWidth || el.clientHeight !== w.innerHeight || e.pseudoElement) return false;
      const t = e.getTiming(), keys = e.getKeyframes();
      return t.duration === 60000 && t.iterations === Infinity && keys.length >= 2 &&
        keys.every(k => 'backgroundPositionX' in k && 'backgroundPositionY' in k && Object.keys(k).every(p =>
          ['offset', 'computedOffset', 'easing', 'composite', 'backgroundPositionX', 'backgroundPositionY'].includes(p)));
    };
    // 2026-12-20: repainting the sign-in background each frame takes over half a core
    // (docs/performance.md). Move the same image on its own layer. Keep the CSSAnimation
    // so the reverse trip, current time and off-head pause all follow Steam's clock.
    const restorePan = () => {
      if (!pan) return;
      const { a, original, effect, style, image } = pan;
      pan = null;
      image.onload = null;
      if (!style) return;
      style.remove();
      original.target.removeAttribute('data-q1pan');
      if (a.effect === effect) a.effect = original;
    };
    const scanPan = () => {
      const w = window.g_PopupManager?.GetPopupForVROverlayKey?.('valve.steam.gamepadui.main')?.window;
      const list = w?.document.getAnimations() || [];
      if (pan && list.includes(pan.a) && pan.a.effect === (pan.effect || pan.original) &&
          pan.original.target.clientWidth === 1280 && pan.original.target.clientHeight === 720 &&
          w.getComputedStyle(pan.original.target).backgroundImage === pan.bg) return;
      restorePan();
      if (w?.innerWidth !== 1280 || w.innerHeight !== 720) return;
      const a = list.find(anim => isBackground(w, anim));
      if (!a) return;
      const original = a.effect, el = original.target, t = original.getTiming(), keys = original.getKeyframes();
      if (keys.length !== 2 || t.direction !== 'alternate' || t.easing !== 'linear' ||
          !keys.every(k => k.easing === 'linear') || keys[0].backgroundPositionX !== '0px' ||
          keys[0].backgroundPositionY !== '100%' || keys[1].backgroundPositionX !== '100%' ||
          keys[1].backgroundPositionY !== '0px') return;
      const cs = w.getComputedStyle(el), url = /^url\("([^"]+)"\)$/.exec(cs.backgroundImage);
      if (!url || cs.position !== 'absolute' || cs.backgroundSize !== '160%' ||
          w.getComputedStyle(el, '::before').content !== 'none') return;
      const image = new w.Image();
      pan = { a, original, image, bg: cs.backgroundImage };
      image.onload = () => {
        if (pan?.image !== image || a.effect !== original || image.naturalWidth !== 1920 ||
            image.naturalHeight !== 1080 || w.getComputedStyle(el).backgroundImage !== pan.bg) return;
        try {
          // A 160% background over a 16:9 window travels 60/160 of its own size.
          const style = pan.style = w.document.createElement('style');
          style.textContent = `
            section[data-q1pan] { background-size: 0 0 !important; isolation: isolate; overflow: clip; }
            section[data-q1pan]::before { content: ""; position: absolute; inset: 0 auto auto 0;
              width: 160%; height: 160%; pointer-events: none; z-index: -1;
              background-image: inherit; background-size: 100% 100%; }`;
          w.document.head.append(style);
          el.setAttribute('data-q1pan', '');
          if (w.getComputedStyle(el, '::before').width !== '2048px') return restorePan();
          pan.effect = new w.KeyframeEffect(el, [
            { transform: 'translate(0, -37.5%)' }, { transform: 'translate(-37.5%, 0)' },
          ], { ...t, pseudoElement: '::before' });
          a.effect = pan.effect;
        } catch (e) { restorePan(); }
      };
      image.src = url[1];
    };
    // 2026-12-20: Steam's full-page background kept repainting off-head (1.86 cores of
    // steamwebhelper CPU, 0.21 at rate zero). CSS names change with each Steam update.
    let background, resumeTimer;
    const resumeBackground = () => {
      clearTimeout(resumeTimer);
      const a = background;
      background = null;
      if (a?.playbackRate === 0) a.playbackRate = 1;
    };
    S.idleBackground = (idle) => {
      try {
        const w = idle && window.g_PopupManager?.GetPopupForVROverlayKey?.('valve.steam.gamepadui.main')?.window;
        const a = w && w.document.getAnimations().find(anim => isBackground(w, anim));
        if (!a || a !== background || a.playbackRate !== 0) {
          resumeBackground();
          if (!a || a.playbackRate !== 1) return false;
          background = a;
          a.playbackRate = 0;
        }
        // q1qamd renews every 2 s. A disconnect must also leave the animation running.
        clearTimeout(resumeTimer);
        resumeTimer = setTimeout(resumeBackground, 5000);
        return true;
      } catch (e) {
        resumeBackground();
        return false;
      }
    };
    // --- images that move where nothing shows them: begin (docs/performance.md, 2026-12-24) ---
    // Steam's main VR page costs 12-20 % of a core after Steam's start: an endless image animation that no frame
    // shows (the loading spinner, an APNG, is the likely one). No name of Steam's in here: any image that moves
    // (GIF, APNG, animated WebP or AVIF, by its bytes), and what is done when none of them is on screen any more.
    // Self-contained (window, fetch, timers): a bench evaluates it alone to try the cures on the headset.
    const makeImageRest = (getWindow) => {
      const MAY_MOVE = /\.(gif|a?png|webp|avif)([?#]|$)|^data:image\/(gif|a?png|webp|avif)/i;
      const STILL = 'data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7';
      const text = (d, at, n) => String.fromCharCode.apply(null, d.subarray(at, at + n));
      const moves = (d) => {
        if (text(d, 0, 3) === 'GIF') { // two graphic controls are two frames
          let n = 0;
          for (let i = 0; i + 2 < d.length && n < 2; i++) if (d[i] === 0x21 && d[i + 1] === 0xf9 && d[i + 2] === 4) n++;
          return n > 1;
        }
        if (text(d, 1, 3) === 'PNG') { // acTL comes before the first IDAT
          for (let i = 8; i + 8 <= d.length;) {
            const type = text(d, i + 4, 4);
            if (type === 'acTL') return true;
            if (type === 'IDAT') return false;
            i += 12 + ((d[i] << 24 | d[i + 1] << 16 | d[i + 2] << 8 | d[i + 3]) >>> 0);
          }
          return false;
        }
        if (text(d, 8, 4) === 'WEBP') return text(d, 12, 4) === 'VP8X' && (d[20] & 2) !== 0;
        return text(d, 4, 8) === 'ftypavis';
      };
      const known = new Map(); // url -> true or false, null while it is read
      const read = (url) => {
        if (!url || url === STILL || known.has(url) || !MAY_MOVE.test(url)) return;
        known.set(url, null);
        fetch(url).then((r) => r.arrayBuffer()).then((b) => known.set(url, moves(new Uint8Array(b))))
          .catch(() => known.set(url, false)); // another origin: left alone
      };
      const urlOf = (el) => {
        if (el.tagName === 'IMG') return el.currentSrc || el.src || '';
        const m = /url\(["']?([^"')]+)/.exec(el.style?.backgroundImage || '');
        return m ? m[1] : '';
      };
      const drawn = (w, el) => {
        if (!el.isConnected || !el.getClientRects().length) return false;
        const r = el.getBoundingClientRect();
        return r.width > 0 && r.height > 0 && w.getComputedStyle(el).visibility !== 'hidden';
      };
      const unloaded = new Map(); // element -> its own src
      let win = null, observer = null, shownSince, quiet = 0;
      const restore = (el) => {
        const src = unloaded.get(el);
        unloaded.delete(el);
        if (src !== undefined && el.getAttribute('src') === STILL) el.setAttribute('src', src);
      };
      const cures = {
        // a property that changes no layout, for one moment: the page is drawn again
        repaint: (w) => flash(w, 'opacity', '0.999'),
        layer: (w) => flash(w, 'transform', 'translateZ(0)'),
        // the same image shown off screen for half a second, then taken out again
        blink: (w) => {
          const url = [...known].find(([, m]) => m)?.[0];
          if (!url) return;
          const i = w.document.createElement('img');
          i.src = url;
          i.style.cssText = 'position:fixed;left:-9px;top:-9px;width:1px;height:1px;pointer-events:none';
          w.document.body.appendChild(i);
          setTimeout(() => i.remove(), 500);
        },
        // moving images that are in the page and not shown lose their picture until they are shown again
        unload: (w, hidden) => {
          for (const el of hidden) {
            if (el.tagName !== 'IMG' || unloaded.has(el) || !w.IntersectionObserver) continue;
            const src = el.getAttribute('src');
            if (!src) continue;
            unloaded.set(el, src);
            el.setAttribute('src', STILL);
            const seen = new w.IntersectionObserver((list) => {
              if (list.some((e) => e.isIntersecting)) { seen.disconnect(); restore(el); }
            });
            seen.observe(el);
          }
        },
        // the whole page laid out again, with the focus and the scroll positions put back
        relayout: (w) => {
          const at = w.document.activeElement;
          const scrolled = [...w.document.querySelectorAll('*')].filter((e) => e.scrollTop || e.scrollLeft)
            .map((e) => [e, e.scrollTop, e.scrollLeft]);
          flash(w, 'display', 'none', () => {
            for (const [e, top, left] of scrolled) { e.scrollTop = top; e.scrollLeft = left; }
            if (at && at !== w.document.activeElement) at.focus?.({ preventScroll: true });
          });
        },
      };
      const flash = (w, property, value, then) => {
        const style = w.document.documentElement.style, was = style[property];
        style[property] = value;
        setTimeout(() => { style[property] = was; then && then(); }, 50);
      };
      // One look. The cure runs once each time the last moving image leaves the screen (and once for a window never
      // seen before: at Steam's start it may have left already), after two looks without one.
      const look = (cure) => {
        try {
          const w = getWindow();
          if (!w?.document?.images) return 'no page';
          if (w !== win) {
            observer?.disconnect();
            win = w; shownSince = true; quiet = 0; unloaded.clear();
            // an image that comes and goes between two looks still counts
            observer = w.MutationObserver ? new w.MutationObserver((list) => {
              for (const m of list) {
                for (const n of m.addedNodes) {
                  for (const i of n.tagName === 'IMG' ? [n] : n.querySelectorAll?.('img') || []) {
                    read(urlOf(i));
                    if (known.get(urlOf(i))) { shownSince = true; quiet = 0; }
                  }
                }
              }
            }) : null;
            observer?.observe(w.document.documentElement, { childList: true, subtree: true });
          }
          const all = [...w.document.images, ...w.document.querySelectorAll('[style*="url("]')];
          for (const el of all) read(urlOf(el));
          if ([...known.values()].includes(null)) return 'reading';
          const moving = all.filter((el) => known.get(urlOf(el)));
          if (moving.some((el) => drawn(w, el))) { shownSince = true; quiet = 0; return 'shown'; }
          if (!shownSince) return 'nothing';
          if (++quiet < 2) return 'waiting';
          shownSince = false;
          if (!cures[cure]) return 'nothing';
          cures[cure](w, moving);
          return 'cured: ' + cure;
        } catch (e) { return 'failed: ' + (e && e.message); }
      };
      const stop = () => {
        observer?.disconnect();
        win = null;
        for (const el of [...unloaded.keys()]) restore(el);
      };
      return { look, stop, cures, moves };
    };
    // --- images that move where nothing shows them: end ---
    // Which cure stops the animation is to be found on the headset: none until then, and nothing runs.
    const IMAGE_CURE = '';
    const images = makeImageRest(() =>
      window.g_PopupManager?.GetPopupForVROverlayKey?.('valve.steam.gamepadui.main')?.window);
    S.restImages = images.look;
    const imageTimer = IMAGE_CURE ? setInterval(() => images.look(IMAGE_CURE), 2000) : null;
    S.deinit = () => {
      if (imageTimer) clearInterval(imageTimer);
      images.stop();
      restorePan();
      resumeBackground();
      for (const [m, orig] of S.memos) m.type = orig;
      for (const [fb, t] of S.swapped) { fb.type = t; if (fb.elementType === W) fb.elementType = t; }
      for (const a of S.arrays) { const i = a.findIndex((t) => t && t.key === KEY); if (i >= 0) a.splice(i, 1); }
    };
    const fibers = S.rescan();
    return 'found QAM: yes (' + found.how + '), memos ' + S.memos.length + ', menu ' + !!Ye + ', button ' + !!Button + ', led ui ' + haveLed + ', dialog button ' + !!DialogButton + ', refresh rate ' + (rateWay.join('<') || 'no') + ', swapped ' + fibers + (S.notes.length ? ', ' + S.notes.join('; ') : '');
  } catch (e) {
    try { S.deinit && S.deinit(); } catch (e2) { /* nothing */ }
    return 'failed: ' + (e && e.message);
  }
})()
