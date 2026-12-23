'use strict';
const assert = require('assert');
const {makeFilter, KEY_MS} = require('./vrfilter.js');

function setup() {
	const got = [], frames = [];
	let t = 0;
	const f = makeFilter(e => got.push(JSON.parse(e.data)), fn => frames.push(fn), () => t);
	const send = (components, device = '/user/hand/right') =>
		f.onMessage({data: JSON.stringify({type: 'update_component_states', device, components})});
	return {got, send, f, frame: () => frames.splice(0).forEach(fn => fn()), at: ms => { t = ms; }};
}

{ // unchanged values are left out, changed ones merged into one message a frame
	const s = setup();
	s.send({'/input/trigger/value': 0, '/input/a/click': false});
	s.frame();
	s.send({'/input/trigger/value': 0, '/input/a/click': false});
	s.frame();
	assert.strictEqual(s.got.length, 1);
	s.send({'/input/trigger/value': 0.2, '/input/a/click': false});
	s.send({'/input/trigger/value': 0.4});
	assert.strictEqual(s.got.length, 1, 'nothing before the frame');
	s.frame();
	assert.deepStrictEqual(s.got[1].components, {'/input/trigger/value': 0.4});
	assert.strictEqual(s.got[1].device, '/user/hand/right');
}
{ // a press and its release within one frame both reach the page, in order
	const s = setup();
	s.send({'/input/a/click': false});
	s.frame();
	s.send({'/input/a/click': true});
	s.send({'/input/a/click': false});
	s.frame();
	assert.deepStrictEqual(s.got.map(m => m.components['/input/a/click']), [false, true, false]);
}
{ // everything goes through again after KEY_MS (a widget made since shows its value)
	const s = setup();
	s.send({x: 1});
	s.frame();
	s.at(KEY_MS);
	s.send({x: 1});
	s.frame();
	assert.strictEqual(s.got.length, 2);
}
{ // devices are apart
	const s = setup();
	s.send({x: 1}, '/user/hand/left');
	s.send({x: 1}, '/user/hand/right');
	s.frame();
	assert.strictEqual(s.got.length, 2);
}
{ // anything else goes through untouched, after what was waiting
	const s = setup();
	s.send({x: 1});
	s.f.onMessage({data: '{"type":"other"}'});
	assert.deepStrictEqual(s.got.map(m => m.type), ['update_component_states', 'other']);
	const raw = [];
	const f = makeFilter(e => raw.push(e.data), () => {}, () => 0);
	for (const data of ['not json update_component_states', '{"type":"update_component_states","device":"d"}',
	                    '{"type":"update_component_states","device":"d","components":{"x":{"y":1}}}'])
		f.onMessage({data});
	assert.strictEqual(raw.length, 3);
}
console.log('ok');
