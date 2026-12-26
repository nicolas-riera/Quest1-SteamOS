// Test of inject.js's finders on a made-up Steam UI of ES modules (issue #113): node test_inject.js
// The chunks below are written for this test in the shapes Steam's minified UI had on 2026-12-18 (template literals,
// local identifiers, `X=interop(req())`, a Section local to the module and a Row made by a factory); nothing of
// Valve's. The script runs in a vm context with fetch, performance and the dynamic import mocked (`import(` is renamed
// to a function of the context: the vm cannot load a module from a URL).
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const BASE = 'https://steamloopback.host/';
const QAM = 'chunk~00000000a1.js?contenthash=A1';
const LIB = 'chunk~00000000b2.js?contenthash=B2';
const DLG = 'chunk~00000000c3.js?contenthash=C3';

const qamSrc = [
  'import{F as B,T as ps,L as gs,D as due,R as kee,J as $me,P as n}from"./' + LIB + '";',
  'var q=n(kee()),Y=$me(),r_t=`sec-class`,o_t=`row-class`;',
  'function rC(e){let{title:t,children:n}=e;return(0,Y.jsxs)(`div`,{className:r_t,children:[t,n]})}var iC=due(o_t);',
  'function Menu(e){return(0,Y.jsxs)(B,{id:`QuickAccess-Menu`,children:[]})}',
  'var JPi=q.memo(function(e){let{active:t}=e;R6(t,`QuickAccessMenuBrowserView`);return null});',
  'function St(){return(0,Y.jsxs)(rC,{title:x,children:[(0,Y.jsx)(iC,{children:(0,Y.jsx)(ps,{checked:a,onChange:b})})]})}',
  'function Pf(){return(0,Y.jsx)(gs,{className:c,label:A(`#QuickAccess_Tab_Perf_LimitFrameRate`)})}',
].join('\n');

const React = {
  Component: class {}, Fragment: 'Fragment', memo: (f) => ({ $$typeof: 'memo', type: f }),
  useState: (v) => [v, () => {}], useRef: (v) => ({ current: v }), useEffect: () => {}, useCallback: (f) => f,
  createElement: (type, props) => ({ type, props }),
};
const jsxRt = { jsx: (type, props) => ({ type, props }), jsxs: (type, props) => ({ type, props }), Fragment: 'Fragment' };
const libNs = {
  F: function Focusable() {}, T: function Toggle() {}, L: function Slider() {},
  D: (cls) => { const Row = function Row() {}; Row.cls = cls; return Row; },
  R: () => React, J: () => jsxRt, P: (x) => x,
};
const dlgNs = { En: { $$typeof: 'fwd', render: function () { return 'DialogButton _DialogLayout Secondary'; } } };

function run(chunks, namespaces, extra = {}) {
  const ctx = {
    window: { __q1qamConfig: { port: 1, token: 't', icon: '' } },
    performance: { getEntriesByType: () => Object.keys(chunks).map((u) => ({ name: BASE + u }))
      .concat([{ name: BASE + 'css/chunk~00000000a1.css?contenthash=X' }]) },
    fetch: (u) => Promise.resolve({ text: () => Promise.resolve(chunks[u.replace(BASE, '')] || '') }),
    __imp: (u) => {
      const ns = namespaces[u.replace(BASE, '')];
      return ns ? Promise.resolve(ns) : Promise.reject(new Error('no module ' + u));
    },
    document: { getElementById: () => null },
    URL, Promise, Map, Set, Object, Array, JSON, RegExp, Function, Date, Math, setTimeout, clearTimeout,
    setInterval, clearInterval, ...extra,
  };
  ctx.window.window = ctx.window;
  const src = fs.readFileSync(path.join(__dirname, 'inject.js'), 'utf8').replace(/\bimport\(/g, '__imp(');
  const script = new vm.Script('window.__q1qamConfig;' + src);
  vm.createContext(ctx);
  // the script reads window.* and bare globals: give it both
  Object.assign(ctx, { __q1qamConfig: ctx.window.__q1qamConfig });
  return script.runInContext(ctx);
}

let fails = 0;
const check = (ok, what) => { if (!ok) { console.error('FAILED: ' + what); fails++; } };

(async () => {
  // the quick menu found, with every component Steam's tab needs
  const all = { [QAM]: qamSrc, [LIB]: 'export{}', [DLG]: 'DialogButton Secondary' };
  const out = String(await run(all, { [QAM]: {}, [LIB]: libNs, [DLG]: dlgNs }));
  check(out.startsWith('found QAM: yes (modules)'), 'modules found: ' + out);
  check(out.includes('led ui true'), 'toggle and slider: ' + out);
  check(out.includes('dialog button true'), 'dialog button: ' + out);
  check(out.includes('menu false'), 'the menu is found only when rendered: ' + out);

  // The main VR window has its own CSSAnimation class. Only its full-page background should stop.
  const frames = [{ offset: 0, backgroundPositionX: '0%', backgroundPositionY: '0%' },
    { offset: 1, backgroundPositionX: '100%', backgroundPositionY: '100%' }];
  class CSSAnimation {
    constructor(keys = frames, iterations = Infinity) {
      this.playState = 'running';
      this.playbackRate = 1;
      this.effect = { target: { tagName: 'SECTION', clientWidth: 1280, clientHeight: 720 },
        getTiming: () => ({ iterations, duration: 60000 }), getKeyframes: () => keys };
    }
  }
  const bg = new CSSAnimation(), small = new CSSAnimation(), stopped = new CSSAnimation();
  small.effect.target.clientWidth = 80;
  stopped.playState = 'paused';
  const others = [small, stopped, new CSSAnimation(frames, 1), new CSSAnimation([{ transform: 'rotate(1turn)' }]),
    new CSSAnimation([frames[0], { ...frames[1], opacity: 0 }])];
  const view = { CSSAnimation, innerWidth: 1280, innerHeight: 720, document: { getAnimations: () => [...others, bg] } };
  const window = { g_PopupManager: { GetPopupForVROverlayKey: k => k === 'valve.steam.gamepadui.main' && { window: view } } };
  let expire;
  await run(all, { [QAM]: {}, [LIB]: libNs, [DLG]: dlgNs },
    { window, setTimeout: f => { expire = f; return 1; }, clearTimeout: () => { expire = null; } });
  const q = window.__q1qam;
  const allAnimations = view.document.getAnimations;
  view.document.getAnimations = () => others;
  check(!q.idleBackground(true) && !expire, 'no matching animation');
  view.document.getAnimations = allAnimations;
  check(q.idleBackground(true) && bg.playbackRate === 0, 'panels off');
  check(others.every(a => a.playbackRate === 1), 'finite, other, small and already paused animations untouched');
  check(q.idleBackground(true) && bg.playbackRate === 0, 'renew without restarting');
  q.idleBackground(false);
  check(bg.playbackRate === 1 && !expire, 'put on again');
  q.idleBackground(true);
  expire();
  check(bg.playbackRate === 1, 'daemon lost');
  bg.playbackRate = 0;
  check(!q.idleBackground(true), 'leave an existing rate of zero alone');
  q.idleBackground(false);
  check(bg.playbackRate === 0, 'only resume our own change');
  bg.playbackRate = 1;
  q.idleBackground(true);
  bg.playbackRate = 2;
  check(!q.idleBackground(true), 'stop holding after the page changes the rate');
  q.idleBackground(false);
  check(bg.playbackRate === 2, 'leave a rate set by the page alone');
  bg.playbackRate = 1;
  q.idleBackground(true);
  q.deinit();
  check(bg.playbackRate === 1 && !expire, 'reinjection');
  // Keep Steam's clock (including the reverse trip) and the off-head hold on the same animation.
  const pan = new CSSAnimation([{ backgroundPositionX: '0px', backgroundPositionY: '100%', easing: 'linear' },
    { backgroundPositionX: '100%', backgroundPositionY: '0px', easing: 'linear' }]);
  const original = pan.effect, section = original.target;
  original.getTiming = () => ({ duration: 60000, iterations: Infinity, direction: 'alternate', easing: 'linear' });
  let marked = false, styled = false;
  section.setAttribute = () => { marked = true; };
  section.removeAttribute = () => { marked = false; };
  view.document.getAnimations = () => [pan];
  view.document.createElement = () => ({ remove: () => { styled = false; } });
  view.document.head = { append: () => { styled = true; } };
  view.getComputedStyle = () => ({ backgroundSize: '160%', backgroundImage: 'url("a.jpg")',
    position: 'absolute', content: 'none', width: '2048px' });
  view.KeyframeEffect = class {
    constructor(target, frames, timing) { Object.assign(this, { target, frames, ...timing }); }
  };
  const image = { naturalWidth: 1920, naturalHeight: 1200 };
  view.Image = class { constructor() { return image; } };
  q.rescan();
  image.onload?.();
  check(!marked && !styled && pan.effect === original, 'different image aspect ratio');
  view.document.getAnimations = () => [];
  q.rescan();
  view.document.getAnimations = () => [pan];
  image.naturalHeight = 1080;
  q.rescan();
  image.onload?.();
  check(marked && styled && pan.effect.pseudoElement === '::before', 'pan on its own layer');
  check(pan.effect.direction === 'alternate' && pan.effect.frames[1].transform === 'translate(-37.5%, 0)',
    'same endpoints and direction');
  const translated = pan.effect;
  q.rescan();
  check(pan.effect === translated, 'rescan does not restart the pan');
  check(q.idleBackground(true) && pan.playbackRate === 0, 'pause transformed background');
  q.deinit();
  check(!styled && !marked && pan.effect === original && pan.playbackRate === 1, 'restore CSS on reinjection');
  q.rescan();
  const late = image.onload;
  view.document.getAnimations = () => [];
  q.rescan();
  late();
  check(!marked && !styled && pan.effect === original, 'ignore a load after leaving the page');
  delete window.g_PopupManager;
  check(!q.idleBackground(true), 'absent popup manager');

  // the image that moves where nothing shows it: the main page is named for a nudge once, when no spinner has been on
  // screen for 30 s
  {
    const bytes = (...p) => Uint8Array.from(p.flatMap((x) => typeof x === 'string' ? [...x].map((c) => c.charCodeAt(0)) : x));
    const chunk = (type) => bytes([0, 0, 0, 0], type, [0, 0, 0, 0]);
    const png = (...types) => bytes([0x89], 'PNG', [13, 10, 26, 10], ...types.map((t) => [...chunk(t)]));
    const files = { 'a/spinner.png': png('IHDR', 'acTL', 'IDAT'), 'a/still.png': png('IHDR', 'IDAT') };
    let now = 1000, fetched = 0, page;
    const win = { __q1qamConfig: { port: 1, token: 't', icon: '' },
      g_PopupManager: { GetPopupForVROverlayKey: () => ({ window: page }) } };
    const image = (src) => ({ src, currentSrc: src, width: 100,
      getBoundingClientRect() { return { width: this.width, height: this.width }; } });
    const spinner = image('a/spinner.png');
    const newPage = () => ({ innerWidth: 1280, innerHeight: 720, getComputedStyle: () => ({ visibility: 'visible' }),
      document: { title: 'main', visibilityState: 'visible', images: [spinner, image('a/still.png'), image('a/photo.jpg')] } });
    page = newPage();
    await run(all, { [QAM]: {}, [LIB]: libNs, [DLG]: dlgNs }, {
      window: win, Date: { now: () => now },
      fetch: (u) => { if (!files[u]) return Promise.resolve({ text: () => Promise.resolve(all[u.replace(BASE, '')] || '') });
        fetched++; return Promise.resolve({ arrayBuffer: () => Promise.resolve(files[u].buffer) }); },
    });
    const look = async (later = 0) => { now += later; const r = win.__q1qam.unstickImages();
      await new Promise((d) => setImmediate(d)); return r; };
    check(await look() === null && await look(60000) === null && fetched === 2, 'a spinner on screen is waited for; no JPEG read');
    spinner.width = 0;
    check(await look(29000) === null, 'not before 30 s without one');
    page.document.visibilityState = 'hidden';
    check(await look(2000) === null, 'not while the page draws nothing');
    page.document.visibilityState = 'visible';
    const r = await look();
    check(r && r.title === 'main' && r.width === 1280 && r.height === 720, 'the page to nudge: ' + JSON.stringify(r));
    check(await look(60000) === null, 'once');
    page = newPage();
    check(await look() === null && (await look(31000))?.title === 'main', 'and again for a new window');
    delete win.g_PopupManager;
    check(win.__q1qam.unstickImages() === null, 'no window: silent');
  }

  // the refresh rate slider, components deep in the Performance tab: our text under it, for the experimental rates only
  const rateSrc = qamSrc + [
    'function Deck(e){return(0,Y.jsx)(ipn,{label:A(`#QuickAccess_Tab_Perf_RefreshRate`),rValues:o})}',
    'function J$n(e){let t=eL(sk)??{},i=t?.display_refresh_rates_available?.map(e=>e);return(0,Y.jsx)(ipn,{label:A(`#QuickAccess_Tab_Perf_RefreshRate`),rValues:i})}',
    'function Tdi(e){return(0,Y.jsxs)(Y.Fragment,{children:[(0,Y.jsx)(iC,{children:(0,Y.jsx)(J$n,{})})]})}',
    'function Pdi(){return(0,Y.jsx)(Y.Fragment,{children:(0,Y.jsx)(Tdi,{})})}',
    'function Fdi(){return x?(0,Y.jsx)(Pdi,{}):null}',
    'function Tabs(){return[{key:4,panel:(0,Y.jsx)(Fdi,{})}]}',
  ].join('\n');
  const quickMenu = async (rates, words) => {
    // the live functions, with the same text as in the module
    const w = { Y: jsxRt, ipn: 'slider', iC: 'row', A: (t) => t, sk: 0, x: true, eL: () => ({ display_refresh_rates_available: rates }) };
    const names = Object.keys(w), live = new Function(...names, rateSrc.slice(rateSrc.indexOf('function J$n')) +
      '\nreturn{menu:function Menu(e){return(0,Y.jsxs)(`div`,{id:`QuickAccess-Menu`,tabs:Tabs()})}}')(...names.map((n) => w[n]));
    const menu = live.menu;
    const root = { type: menu, child: null, sibling: null, return: null };
    const out = String(await run({ ...all, [QAM]: rateSrc }, { [QAM]: {}, [LIB]: libNs, [DLG]: dlgNs }, {
      window: { __q1qamConfig: { port: 1, token: 't', icon: '', ...(words ? { lang: 'french', words: { french: words } } : {}) } },
      document: { getElementById: () => ({ __reactContainer$1: root }) } }));
    check(out.includes('refresh rate J$n<Tdi<Pdi<Fdi'), 'the way to the slider: ' + out);
    const draw = (n) => { // renders to the slider's props
      if (!n || typeof n !== 'object') return null;
      if (Array.isArray(n)) { for (const c of n) { const r = draw(c); if (r) return r; } return null; }
      if (n.type === 'slider') return n.props;
      if (typeof n.type === 'function') return draw(n.type(n.props));
      return n.props ? draw(n.props.tabs ? n.props.tabs.map((t) => t.panel) : n.props.children) : null;
    };
    const first = draw({ type: root.type, props: {} }), again = draw({ type: root.type, props: {} });
    check(first && again && first.description === again.description && first.rValues.length === rates.length, 'the slider drawn');
    return first && first.description;
  };
  check(await quickMenu([72, 90, 104], { 'video.refreshRateExperimental': '{0}, essai.', 'video.refreshRateVeryExperimental': '{0}, attention.' }) ===
    '90 Hz, essai. 104 Hz, attention.', 'the text in the language of Steam');
  check(await quickMenu([72, 90], {}) === '90 Hz is experimental.', 'a language without the words, and 90 alone');
  check(await quickMenu([72, 90, 104]) === '90 Hz is experimental. 104 Hz is very experimental: display problems may occur.', 'no words at all');
  check(await quickMenu([72]) === undefined, 'panels that take 72 only: no text');
  check(await quickMenu([60, 72, 80, 90, 104]) === '80 Hz is experimental. 90 Hz is experimental. 104 Hz is very experimental: display problems may occur.',
    "60 on Samsung's panels is Meta's own");
  check(await quickMenu([60, 72]) === '60 Hz is experimental.', "60 on AUO's");

  // the menu mounted again and again: only the fibers that are there are kept, and each of these gets its own type back
  {
    const live = new Function('Y', 'return function Menu(e){return(0,Y.jsxs)(`div`,{id:`QuickAccess-Menu`,children:[]})}')(jsxRt);
    const root = { type: null, child: null, sibling: null, return: null };
    const win = { __q1qamConfig: { port: 1, token: 't', icon: '' } };
    const mount = () => { root.child = { type: live, elementType: live, child: null, sibling: null, return: root }; return root.child; };
    const first = mount();
    await run(all, { [QAM]: {}, [LIB]: libNs, [DLG]: dlgNs }, { window: win, document: { getElementById: () => ({ __reactContainer$1: root }) } });
    const q = win.__q1qam;
    check(first.type !== live && q.swapped.length === 1, 'the menu swapped');
    let last;
    for (let i = 0; i < 50; i++) { last = mount(); q.rescan(); }
    check(last.type !== live && q.swapped.length === 1, 'fibers kept after 50 menus: ' + q.swapped.length);
    last.type = live; // drawn again by React
    q.rescan();
    check(last.type !== live && q.swapped.length === 1, 'the same one again: ' + q.swapped.length);
    q.deinit();
    check(last.type === live && last.elementType === live, 'its own type is back');
  }

  // the LED's sliders: a change is sent 300 ms after the last one, and also when the menu closes before
  {
    const src = fs.readFileSync(path.join(__dirname, 'inject.js'), 'utf8');
    const at = src.indexOf('const LedPanel = () => {');
    const body = src.slice(at + 24, src.indexOf("// the LED's colour now", at));
    const sent = [], effects = [];
    let timer = null;
    const R = { useState: (v) => [v, () => {}], useRef: (v) => ({ current: v }), useEffect: (f) => effects.push(f) };
    const api = (m, u, p) => { if (m === 'POST') sent.push(p); return new Promise(() => {}); };
    const send = new Function('React', 'api', 'setTimeout', 'clearTimeout', body + '; return send;')(R, api, (f) => { timer = f; return 1; }, () => { timer = null; });
    const close = effects[0]();
    send({ brightness: 10 });
    send({ brightness: 20, speed: 3 });
    check(!sent.length && timer, 'held back');
    close();
    check(JSON.stringify(sent) === '[{"brightness":20,"speed":3}]' && !timer, 'closed: ' + JSON.stringify(sent));
    close();
    send({ brightness: 30 }, true);
    close();
    check(sent.length === 2, 'nothing twice: ' + JSON.stringify(sent));
  }

  // Section local to the module, Row from a factory: they must resolve, or the script says which is missing
  const noRow = qamSrc.replace('var iC=due(o_t);', 'var iC=zz;');
  const out2 = String(await run({ [QAM]: noRow, [LIB]: '', [DLG]: '' }, { [QAM]: {}, [LIB]: libNs, [DLG]: dlgNs }));
  check(out2.includes('components missing') && out2.includes('Row false') && out2.includes('Section true'), 'row missing: ' + out2);

  // no quick menu module at all: said so, nothing patched
  const out3 = String(await run({ [LIB]: 'export{}' }, { [LIB]: libNs }));
  check(out3.startsWith('found QAM: no (module'), 'no module: ' + out3);

  if (fails) { console.error('q1qam inject: ' + fails + ' checks failed'); process.exit(1); }
  console.log('q1qam inject: all checks passed');
})().catch((e) => { console.error('FAILED: ' + (e && e.stack)); process.exit(1); });
