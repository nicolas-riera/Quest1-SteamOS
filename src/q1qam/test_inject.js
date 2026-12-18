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

function run(chunks, namespaces) {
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
    setInterval, clearInterval,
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
