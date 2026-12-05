// inject.js: runs in Steam's UI JavaScript context (SharedJSContext), injected by q1qamd through Steam's CEF debug port.
// Adds an "Oculus Quest" tab to the quick menu shown in VR (docs/steam-quick-menu.md, sections 3 and 4). Nothing of
// Valve's is modified on disk: the component that builds the tab list is wrapped in memory, found by the text of its
// source (the minified names change with each Steam update, the strings do not). Every step is in a try/catch: if a
// finder fails, the menu stays as Valve made it and the reason is the script's result (q1qamd logs it).
// window.__q1qamConfig = {port, token, icon} is put before this script by q1qamd (the icon is a data URI or "").
// The mechanism (patch the tab list of the quick menu) is the one of Decky Loader's frontend, rewritten here.
(() => {
  'use strict';
  const CFG = window.__q1qamConfig || {};
  const VERSION = 1;
  const KEY = 100; // not in Steam's tab enum (0..8)
  try { window.__q1qam && window.__q1qam.deinit && window.__q1qam.deinit(); } catch (e) { /* the old one is gone */ }
  const S = { v: VERSION, arrays: new Set(), memos: [], notes: [] };
  window.__q1qam = S;
  const note = (...a) => { S.notes.push(a.join(' ')); };

  try {
    // ---- 1. webpack's require, and the module that holds the quick menu (found by its strings) ----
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

    // ---- 2. Steam's own components, by how the built-in tabs use them ----
    const idOf = (v) => { const m = src.match(new RegExp('(?:^|[^\\w$])' + v.replace(/\$/g, '\\$') + '=t\\((\\d+)\\)')); return m && m[1]; };
    const comp = (m, i, j) => { const id = idOf(m[i]); if (!id) throw new Error('no module for ' + m[i]); return req(id)[m[j]]; };
    const mF = src.match(/\(0,([\w$]+)\.jsxs\)\(([\w$]+)\.([\w$]+),\{id:"QuickAccess-Menu"/);
    const mS = src.match(/\(0,[\w$]+\.jsxs\)\(([\w$]+)\.([\w$]+),\{title:[\w$]+,children:\[\(0,[\w$]+\.jsx\)\(\1\.([\w$]+),\{children/);
    const mB = src.match(/\(([\w$]+)\.([\w$]+),\{onActivate:\(\)=>[\w$]+\.Settings\("System"\),bottomSeparator/);
    const mR = src.match(/([\w$]+)\.useRef\(/);
    if (!mF || !mS || !mR) return 'found QAM: yes, finders: Focusable ' + !!mF + ' Section ' + !!mS + ' React ' + !!mR;
    const React = req(idOf(mR[1]));
    const jsxRt = req(idOf(mF[1]));
    const jsx = jsxRt.jsx, jsxs = jsxRt.jsxs;
    const Focusable = comp(mF, 2, 3);
    const Section = comp(mS, 1, 2);
    const Row = comp(mS, 1, 3);
    const Button = mB ? comp(mB, 1, 2) : null; // Steam's clickable row (the "SIDELOADED STEAM" one)
    if (!Focusable || !Section || !Row) return 'found QAM: yes, components missing';
    // the power LED section needs a toggle, a slider and a dropdown, found in the modules that use them (by the strings
    // of their uses: the Perf tab's frame-rate slider, the remote clients' dropdown); without them it is left out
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
    let Toggle = null, Slider = null;
    try {
      const mT = src.match(/\(([\w$]+)\.([\w$]+),\{checked:[\w$]+,onChange:/);
      Toggle = mT ? comp(mT, 1, 2) : null;
      Slider = inModule('#QuickAccess_Tab_Perf_LimitFrameRate"', /\(0,[\w$]+\.jsx\)\(([\w$]+)\.([\w$]+),\{className:[\w$]+,label:\(0,[\w$]+\.we\)\("#QuickAccess_Tab_Perf_LimitFrameRate"/);
    } catch (e) { note('led components:', e.message); }
    // Steam's DialogButton (secondary): the export whose render adds the "DialogButton" and "Secondary" classes
    let DialogButton = null;
    try {
      for (const id of Object.keys(req.m)) {
        let s2;
        try { s2 = req.m[id].toString(); } catch (e) { continue; }
        if (!s2.includes('"DialogButton"') || !s2.includes('"_DialogLayout"') || !s2.includes('"Secondary"')) continue;
        const ex2 = req(id);
        DialogButton = Object.values(ex2).find((v) => v && v.render && /DialogButton[^]*Secondary/.test(v.render.toString()));
        if (DialogButton) break;
      }
    } catch (e) { note('button:', e.message); }
    const haveLed = !!(Toggle && Slider);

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
      const label = hands ? 'Switch to Controllers' : 'Switch to Hand Tracking';
      const btn = DialogButton
        ? jsx(DialogButton, { onClick: toggle, disabled: busy, children: label })
        : jsx(Focusable, { focusable: true, onActivate: toggle, style: { padding: '8px 12px' }, children: label });
      return jsx(Section, { children: jsx(Row, { children: btn }) });
    };
    // The power LED (docs/power-led.md): the toggle, and the effect with the settings it has, from what q1qamd lists.
    const PRESETS = [['Red', 'ff0000'], ['Orange', 'ff4600'], ['Yellow', 'ffc800'], ['Green', '00ff00'], ['Cyan', '00ffff'],
      ['Blue', '0000ff'], ['Purple', '8000ff'], ['Magenta', 'ff00ff'], ['Pink', 'ff3070'], ['Warm white', 'ff8030'], ['White', 'ffffff']];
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
      const rows = [jsx(Row, { children: jsx(Boundary, { name: 'toggle', children: jsx(Toggle, { label: 'Override Power LED', checked: led.override,
        description: 'Off: the LED shows the battery. On: the effect below.', bottomSeparator: 'none',
        onChange: (v) => send({ override: v ? 1 : 0 }, true) }) }) }, 'ov')];
      rows.splice(1, 0, jsx(Row, { children: jsxs('div', { style: { display: 'flex', alignItems: 'center', gap: '8px' }, children: [
        jsx('div', { style: { width: '14px', height: '14px', borderRadius: '7px', background: '#' + dot, border: '1px solid #8a8a8a' } }),
        jsx('div', { style: { fontSize: '13px', opacity: 0.8 }, children: 'Power LED now' })] }) }, 'dot'));
      // choices are Steam's slider with the option names as its value text (its dropdown needs a context of its own)
      const pick = (key, label, opts, cur, onPick) => {
        const i = Math.max(0, opts.findIndex((o) => o.data === cur));
        return sl(key, { label, value: i, min: 0, max: opts.length - 1, step: 1, showValue: true, renderValue: (v) => (opts[v] || opts[i]).label,
          layout: 'below', bottomSeparator: 'none', onChange: (v) => { if (opts[v] && opts[v].data !== cur) onPick(opts[v].data); } });
      };
      if (led.override) {
        rows.push(pick('fx', 'Effect', led.effects.map((e) => ({ data: e.name, label: e.name.replace(/_/g, ' ') })), led.effect, (d) => send({ effect: d })));
        for (let i = 0; i < (fx.colors || 0); i++) {
          const cur = led.colors[i] || '';
          const opts = PRESETS.map(([n, h]) => ({ data: h, label: n }));
          if (cur && !PRESETS.some(([, h]) => h === cur)) opts.push({ data: cur, label: '#' + cur });
          if (!cur) opts.unshift({ data: '', label: 'Effect default' });
          rows.push(pick('c' + i, fx.colors > 1 ? 'Colour ' + (i + 1) : 'Colour', opts, cur,
            (d) => { if (d) send({ colors: Array.from({ length: fx.colors }, (_, j) => (j === i ? d : led.colors[j] || DEFAULT_COLORS[j])) }); }));
        }
        if (fx.source) rows.push(pick('src', 'Load of', [{ data: 'gpu', label: 'GPU' }, { data: 'cpu', label: 'CPU' }], led.source, (d) => send({ source: d })));
        if (fx.speed) rows.push(sl('sp', { label: 'Speed', value: led.speed, min: 0.25, max: 4, step: 0.25, showValue: true, valueSuffix: 'x',
          layout: 'below', bottomSeparator: 'none', onChange: (v) => send({ speed: v }) }));
        if (fx.floor) rows.push(sl('fl', { label: 'Dimmest level', value: Math.round(led.floor * 100), min: 0, max: 100, step: 5, showValue: true, valueSuffix: '%',
          layout: 'below', bottomSeparator: 'none', onChange: (v) => send({ floor: v / 100 }) }));
        if (led.effect !== 'off') rows.push(sl('br', { label: 'Brightness', value: Math.round(led.brightness * 100), min: 1, max: 100, step: 1, showValue: true, valueSuffix: '%',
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
          tabs.push(entry); S.arrays.add(tabs); added = true; }
        if (!tabs) note('no tab list in the menu');
      } catch (e) { note('tab list:', e.message); }
      // the active tab is read before the list is patched: if ours is the saved one, draw again with it in the list
      React.useEffect(() => { if (added) bump((x) => x + 1); });
      return ret;
    };
    const retype = (n, d) => {
      if (!n || typeof n !== 'object' || d > 14) return;
      if (Array.isArray(n)) { n.forEach((c) => retype(c, d + 1)); return; }
      if (n.type === Ye) { n.type = W; return; }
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
        if (!f.__q1qamOrig && f !== Ye && f !== W) {
          try { const s = Function.prototype.toString.call(f); k = s.includes('VRDashboard_QuickAccessMenu') && s.includes('popupContents'); } catch (e) { /* native */ }
        }
        kinds.set(f, k);
      }
      return k;
    };
    S.swapped = [];
    S.rescan = () => {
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
            const t = fb.type;
            if (typeof t === 'function') {
              let w = wrappers.get(t);
              if (!w && isButton(t)) { w = wrapper(t); wrappers.set(t, w); }
              if (w && t !== w && !t.__q1qamOrig) { S.swapped.push([fb, t]); fb.type = w; n++; }
              else if (t === Ye) { S.swapped.push([fb, t]); fb.type = W; fb.elementType = W; n++; }
            }
            // an element already built with the old type (the popup's contents, not mounted yet)
            for (const p of [fb.memoizedProps, fb.pendingProps]) {
              if (p && p.popupContents && p.popupContents.type === Ye) { p.popupContents.type = W; n++; }
            }
          }
        }
      } catch (e) { note('rescan:', e.message); }
      S.swappedTotal = (S.swappedTotal || 0) + n;
      return n;
    };
    S.deinit = () => {
      for (const [m, orig] of S.memos) m.type = orig;
      for (const [fb, t] of S.swapped) { fb.type = t; if (fb.elementType === W) fb.elementType = t; }
      for (const a of S.arrays) { const i = a.findIndex((t) => t && t.key === KEY); if (i >= 0) a.splice(i, 1); }
    };
    const fibers = S.rescan();
    return 'found QAM: yes, memos ' + memos.length + ', button ' + !!Button + ', led ui ' + haveLed + ', dialog button ' + !!DialogButton + ', swapped ' + fibers + (S.notes.length ? ', ' + S.notes.join('; ') : '');
  } catch (e) {
    try { S.deinit && S.deinit(); } catch (e2) { /* nothing */ }
    return 'failed: ' + (e && e.message);
  }
})()
