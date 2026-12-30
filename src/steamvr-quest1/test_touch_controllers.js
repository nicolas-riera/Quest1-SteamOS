// Test of the Touch controllers' rows on SteamVR's settings page (touch_controllers.js, issue #167):
//   node test_touch_controllers.js [a settings renderer holo-steamvr.sh edited]
// React is a few lines here: elements are plain objects and draw() calls the components, whose hooks keep their state
// between two draws. The web socket and the clock are made up. Nothing of Valve's.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');

let state, at;
const slot = (init) => { const s = state, i = at++; if (!(i in s.v)) s.v[i] = init(); return [s, i]; };
const React = {
  Component: class { constructor(p) { this.props = p; } }, Fragment: 'Fragment',
  createElement: (type, props, ...children) => ({ type, props: { ...props, children } }),
  useState: (v) => { const [s, i] = slot(() => v); return [s.v[i], (n) => { s.v[i] = n; }]; },
  useRef: (v) => { const [s, i] = slot(() => ({ current: v })); return s.v[i]; },
  useEffect: (f) => { slot(() => { s_off.push(f()); return 1; }); },
};
let s_off = [], kept = {};
const draw = (n) => {
  if (Array.isArray(n)) return n.map(draw).flat(9);
  if (n === null || n === undefined || typeof n === 'boolean') return [];
  if (typeof n !== 'object') return [String(n)];
  const { type, props } = n;
  if (type === 'Fragment') return draw(props.children);
  if (typeof type === 'string') return [{ cls: props.className, props, in: draw(props.children) }];
  if (type.prototype instanceof React.Component) {
    const c = new type(props);
    try { return draw(c.render()); } catch (e) { c.state = type.getDerivedStateFromError(e); return draw(c.render()); }
  }
  state = kept[type.name] = kept[type.name] || { v: [] }; at = 0;
  return draw(type(props));
};
const text = (nodes) => nodes.map((n) => (typeof n === 'string' ? n : text(n.in))).join('|');
const button = (nodes, i) => nodes.flatMap(function f(n) { return n.in ? [n, ...n.in.flatMap(f)] : []; }).filter((n) => n.cls === 'ButtonControl')[i];

let sockets = [], ticks = [], later = [], hidden = false;
class WebSocket {
  constructor(url) { this.url = url; this.readyState = 0; this.sent = []; sockets.push(this); }
  send(t) { this.sent.push(t); }
  open() { this.readyState = 1; this.onopen(); }
  answer(m) { this.onmessage({ data: typeof m === 'string' ? m : JSON.stringify(m) }); }
  close() { this.readyState = 3; this.onclose(); }
}
const window = {};
const ctx = { WebSocket, window, JSON, Date, Array, setInterval: (f) => ticks.push(f), clearInterval: (i) => { ticks[i - 1] = null; },
  setTimeout: (f) => later.push(f), clearTimeout: (i) => { if (i) later[i - 1] = null; },
  document: { get visibilityState() { return hidden ? 'hidden' : 'visible'; } } };
const running = () => ticks.filter(Boolean).length;
const tick = () => ticks.filter(Boolean).forEach((f) => f());
const close = () => { s_off.forEach((f) => f()); s_off = []; kept = {}; };

let fails = 0;
const check = (ok, what) => { if (!ok) { console.error('FAILED: ' + what); fails++; } };
const same = (a, b, what) => check(a === b, what + ': ' + a);

const source = fs.readFileSync(path.join(__dirname, 'touch_controllers.js'), 'utf8').trim();
let Page = vm.runInNewContext('(' + source + ')', ctx)(React);
if (process.argv[2]) {
  // the renderer with the control put in it, as the page runs it
  const render = vm.runInNewContext(fs.readFileSync(process.argv[2], 'utf8') + ';render', ctx);
  const el = render(React, { control: 'touch_controllers', name: '/settings/driver_quest1/touchControllers' });
  check(el.props.key === '/settings/driver_quest1/touchControllers', 'its key');
  Page = el.type;
  check(render(React, { control: 'touch_controllers', name: 'x' }).type === Page, 'one component, whatever the number of draws');
  const heading = (r) => text(draw(render(React, { control: 'heading', name: 'h', ...r })).map((x) => ({ in: [x.props.className || 'line', ...x.in] })));
  same(heading({ label: 'Sound' }), 'line|SettingsItem|Sound', 'a line and a title');
  same(heading({ label: 'Controllers', first: true }), 'SettingsItem|Controllers', 'no line above the first one');
  check(render(React, { control: 'label', name: 'l' }).type === 'label', 'the other controls');
}
const show = () => draw(React.createElement(Page));

const L2 = { key: 'w-1', hand: 'left', connected: true, battery: 80, model: 'Quest 2' };
const L1 = { key: 'w-2', hand: 'left', connected: false, battery: null, model: 'Quest 1', serial: '1ABCDEFGHJ2345' };
const R = { key: 'w-3', hand: 'right', connected: true, battery: null, model: 'Quest 1' };
const list = (...controllers) => ({ type: 'touch_controllers', controllers });

same(text(show()), '', 'nothing before the answer');
const ws = sockets[0];
same(ws.url, 'ws://127.0.0.1:27062', 'SteamVR\'s web socket');
ws.open();
const [, name] = /^mailbox_open (quest1_touch_controllers\/\S+)$/.exec(ws.sent[0]) || [];
same(ws.sent[1], 'mailbox_send frame_controller_pairing ' + JSON.stringify({ type: 'touch_controllers', returnAddress: name }), 'asked at once');

// each one by itself; the model only where a hand has two; the charge when it is known
ws.answer(list(L2, R));
same(text(show()), 'Left Touch controller|Forget|Connected, 80 %|Right Touch controller|Forget|Connected', 'one of each hand');
ws.answer(list(L2, L1, R));
same(text(show()), 'Left Touch controller (Quest 2)|Forget|Connected, 80 %|Left Touch controller (Quest 1)|Forget|Not connected \u00b7 Serial number 1ABCDEFGHJ2345|' +
  'Right Touch controller|Forget|Connected', 'two left ones');
ws.answer('not json');
ws.answer({ type: 'other', controllers: [] });
ws.answer({ type: 'touch_controllers' });
check(text(show()).startsWith('Left Touch controller (Quest 2)'), 'other messages change nothing');

// Forget: a second press, on the same one, sends the request for that one; not twice
const sent = () => ws.sent.filter((t) => t.includes('forget'));
button(show(), 1).props.onClick();
same(button(show(), 1).in[0], 'Confirm', 'armed');
same(sent().length, 0, 'nothing sent yet');
button(show(), 2).props.onClick();
same([0, 1, 2].map((i) => button(show(), i).in[0]).join(), 'Forget,Forget,Confirm', 'another one pressed: that one is armed instead');
later.filter(Boolean).pop()();
same(button(show(), 2).in[0], 'Forget', 'disarmed after a while');
button(show(), 1).props.onClick();
button(show(), 1).props.onClick();
button(show(), 1).props.onClick();
same(sent().join(), 'mailbox_send frame_controller_pairing ' + JSON.stringify({ type: 'forget_touch_controller', key: 'w-2', returnAddress: name }),
  'the one that was pressed, once');
ws.answer(list(L2, R));
same(text(show()), 'Left Touch controller|Forget|Connected, 80 %|Right Touch controller|Forget|Connected', 'gone');
button(show(), 1).props.onClick();
same(button(show(), 1).in[0], 'Confirm', 'the others can be pressed at once');
later.filter(Boolean).pop()();

// asked again while the page is seen, and not while it is hidden
let n = ws.sent.length;
tick();
same(ws.sent.length, n + 1, 'asked again');
ws.answer(list(L2, R));
hidden = true;
tick();
same(ws.sent.length, n + 1, 'not while hidden');
hidden = false;
// the service gone: no rows that may be wrong; back again: the rows
for (let i = 0; i < 4; i++) tick();
same(text(show()), '', 'no answer any more');
ws.answer(list(R));
same(text(show()), 'Right Touch controller|Forget|Connected', 'answers again');
// SteamVR's web server gone, then back
ws.close();
tick();
same(sockets.length, 2, 'connected again');
sockets[1].open();
sockets[1].answer(list(L1));
same(text(show()), 'Left Touch controller|Forget|Not connected \u00b7 Serial number 1ABCDEFGHJ2345', 'the new connection\'s list');

sockets[1].answer(list({ ...R, oldFirmware: '1.14.2' }));
same(text(show()), 'Right Touch controller|Forget|Firmware 1.14.2 is too old: this controller works once Horizon OS has updated it', 'an old firmware');

sockets[1].answer(list({ ...R, firmware: '1.17.2', serial: '1ABCDEFGHJ2345' }));
same(text(show()), 'Right Touch controller|Forget|Connected \u00b7 Firmware 1.17.2 \u00b7 Serial number 1ABCDEFGHJ2345', 'its firmware');

// a list that cannot be drawn takes the rows away, not the page
sockets[1].answer(list({ key: 'k', hand: 'left', connected: true, battery: 1, get model() { return 'x'; } }, null, 3));
same(text(show()), 'Left Touch controller|Forget|Connected, 1 %', 'rubbish in the list');
const Broken = vm.runInNewContext('(' + source + ')', { ...ctx, WebSocket: undefined })(React);
kept = {};
s_off = [];
same(text(draw(React.createElement(Broken))), '', 'an error of ours');
kept = {};
s_off = [];

// closed: nothing runs
ticks = []; sockets = [];
show();
same(running(), 1, 'one timer');
sockets[0].open();
close();
same(running() + ',' + sockets[0].readyState, '0,3', 'nothing left once the page is closed');

if (fails) { console.error('touch controllers: ' + fails + ' checks failed'); process.exit(1); }
console.log('touch controllers: all checks passed');
