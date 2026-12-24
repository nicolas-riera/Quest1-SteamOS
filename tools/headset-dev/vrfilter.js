// vrfilter.js: what SteamVR's Test Controller page is sent, cut down to what changes what it shows. TEST ONLY until
// vrsettings.py has shown on the headset what it gains (docs/performance.md, 2026-12-23): nothing installs it.
//
// Why: the page (dashboard chunk~8012d0c89.js, read on SteamVR 2.19.3) calls setState for every value of every
// update_component_states message, changed or not, and each of those redraws a widget, lays the page out twice
// (getBoundingClientRect) and rewrites three SVG attributes. Its pages are drawn on the CPU (no GPU in vrwebhelper).
//
// What: per websocket, a value equal to the last one is left out (all of them go through again every KEY_MS, for a
// widget made since), and what is left is handed to the page once a frame. A button that changes twice within a
// frame is handed over twice, so that a short press still shows. Anything that does not look as expected goes through
// untouched, in order.
(function (root) {
	'use strict';
	const TYPE = 'update_component_states';
	const KEY_MS = 500;

	// The message, parsed, or null when it is not one this understands.
	function parse(data) {
		if (typeof data !== 'string' || data.indexOf(TYPE) < 0)
			return null;
		let m;
		try {
			m = JSON.parse(data);
		} catch (e) {
			return null;
		}
		const c = m && m.components;
		if (!m || m.type !== TYPE || typeof m.device !== 'string' || !c || typeof c !== 'object' || Array.isArray(c))
			return null;
		for (const k in c)
			if (typeof c[k] !== 'number' && typeof c[k] !== 'boolean')
				return null;
		return m;
	}

	// deliver(event): the page's own listener; schedule(fn): call fn at the next frame; now(): ms.
	function makeFilter(deliver, schedule, now) {
		const devices = new Map(); // device -> {seen, keyAt}
		const pending = new Map(); // device -> the message to hand over
		let scheduled = false;

		function flush() {
			scheduled = false;
			const out = Array.from(pending.values());
			pending.clear();
			for (const m of out)
				deliver({data: JSON.stringify(m)});
		}

		function onMessage(ev) {
			const m = parse(ev.data);
			if (!m) {
				flush(); // what came before it stays before it
				deliver(ev);
				return;
			}
			let d = devices.get(m.device);
			const t = now();
			const key = !d || t - d.keyAt >= KEY_MS;
			if (!d)
				devices.set(m.device, d = {seen: new Map(), keyAt: t});
			else if (key)
				d.keyAt = t;
			const changed = {};
			let n = 0;
			for (const k in m.components) {
				if (!key && d.seen.get(k) === m.components[k])
					continue;
				d.seen.set(k, m.components[k]);
				changed[k] = m.components[k];
				n++;
			}
			if (!n)
				return;
			let p = pending.get(m.device);
			if (p && Object.keys(changed).some(k => typeof changed[k] === 'boolean' && k in p.components &&
			                                       p.components[k] !== changed[k])) {
				flush();
				p = undefined;
			}
			if (p)
				Object.assign(p.components, changed);
			else
				pending.set(m.device, Object.assign({}, m, {components: changed}));
			if (!scheduled) {
				scheduled = true;
				schedule(flush);
			}
		}
		return {onMessage, flush};
	}

	if (typeof module !== 'undefined' && module.exports)
		module.exports = {makeFilter, parse, KEY_MS};
	else
		root.q1vrfilter = {makeFilter};
})(typeof window !== 'undefined' ? window : this);
