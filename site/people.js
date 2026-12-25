// Who is shown among the contributors GitHub lists: people, with a profile there. Bots and AI assistants are left out.
function q1People(list) {
  var assistant = /^(claude|copilot|codex|gemini|cursor|devin|deepseek|chatgpt|openai|anthropic|aider|windsurf|jules|web-flow)([-_]?(ai|agent|code|bot|swe-agent|code-assist))?$/i;
  return (Array.isArray(list) ? list : []).filter(function (c) {
    return c && c.type === 'User' && typeof c.login === 'string' && !/(\[bot\]|[-_]bot)$/i.test(c.login) && !assistant.test(c.login) &&
      String(c.html_url).indexOf('https://github.com/') === 0 && String(c.avatar_url).indexOf('https://avatars.githubusercontent.com/') === 0;
  }).map(function (c) {
    return { login: c.login, html_url: c.html_url, avatar_url: c.avatar_url, type: c.type, contributions: Number(c.contributions) || 0 };
  });
}
// What gives each name its own place and pace, the same at each visit (FNV-1a).
function q1Hash(text) {
  var x = 2166136261;
  for (var i = 0; i < text.length; i++) x = Math.imul(x ^ text.charCodeAt(i), 16777619);
  return x >>> 0;
}

// The cloud of bubbles for a board `width` px wide, from the list sorted by contributions: {height, at: [{x, y, size, box, name}]}
// (the item's top left corner, the picture's width, the item's width, and the name's inside it). One cell of a grid each read as an aligned list
// (2026-12-25): instead each one, the most active first and biggest in the middle, goes to the first free point of a spiral
// around the centre, wider than high. Its start, its turn, its height and the room it wants come from the name. A bubble is
// its round picture and its name under it, so that a neighbour can nestle beside one and under the other.
function q1Place(people, width) {
  var most = Math.log(1 + Math.max.apply(null, people.map(function (c) { return c.contributions; }))) || 1;
  // smaller on a phone, and a little in a crowd; squared, so that the ranks are seen
  var crowd = people.length > 24 ? .86 : 1, small = Math.max(48, Math.min(60, width / 14)) * crowd;
  var big = Math.max(small, Math.min(140, width * .32) * crowd), area = 0;
  var items = people.map(function (c) {
    var share = Math.log(1 + c.contributions) / most, size = Math.round(small + (big - small) * share * share);
    // the name's width at 14px semibold, guessed generously from its letters: a longer one is cut by the style
    var name = 6;
    for (var i = 0; i < c.login.length; i++) name += /[mwMW]/.test(c.login[i]) ? 12.5 : /[ijlI1.\-]/.test(c.login[i]) ? 5 : /[A-Z0-9_]/.test(c.login[i]) ? 9.6 : 8.4;
    name = Math.min(Math.ceil(name), 132, width - 8);
    var box = Math.max(size, name);
    area += (box + 24) * (size + 54);
    return { x: q1Hash(c.login), size: size, name: name, box: box };
  });
  var stretch = Math.max(.3, Math.min(2.6, width * width * .8 / (area * 1.3))), placed = [];
  // the gap between a round picture (middle, radius) or a name's rectangle and another; 30 px is a name's height
  function off(x, y, l, t, w) { return Math.hypot(Math.max(l - x, 0, x - l - w), Math.max(t - y, 0, y - t - 22)); }
  function near(a, b, gap) {
    var r = a.size / 2, q = b.size / 2;
    if (Math.hypot(a.cx - b.cx, a.top + r - b.top - q) < r + q + gap) return true;
    if (off(a.cx, a.top + r, b.cx - b.name / 2, b.top + b.size + 8, b.name) < r + gap) return true;
    if (off(b.cx, b.top + q, a.cx - a.name / 2, a.top + a.size + 8, a.name) < q + gap) return true;
    return Math.abs(a.cx - b.cx) < (a.name + b.name) / 2 + gap && Math.abs(a.top + a.size - b.top - b.size) < 22 + gap;
  }
  items.forEach(function (it, i) {
    // at least 14 px: two neighbours float 4 px each, one up while the other goes down
    var gap = 14 + (it.x >>> 7) % 19, turn = it.x & 1 ? 1 : -1, start = ((it.x >>> 3) % 628) / 100;
    var middle = i ? ((it.x >>> 13) % 101 - 50) * .9 : 0;
    for (var angle = 0, far = 0; ; angle += 9 / Math.max(far, 9), far = 4 * angle) {
      it.cx = width / 2 + far * stretch * Math.cos(start + turn * angle);
      it.top = middle + far * Math.sin(start + turn * angle) - it.size / 2;
      if (it.cx - it.box / 2 < 4 || it.cx + it.box / 2 > width - 4) continue;
      if (placed.every(function (other) { return !near(it, other, Math.max(gap, other.gap)); })) break;
    }
    it.gap = gap;
    placed.push(it);
  });
  // the cloud as a whole in the middle of the board, and the board as high as the cloud
  function least(f) { return Math.min.apply(null, items.map(f)); }
  var left = least(function (it) { return it.cx - it.box / 2; }), right = -least(function (it) { return -it.cx - it.box / 2; });
  var top = least(function (it) { return it.top; }), bottom = -least(function (it) { return -it.top - it.size - 30; });
  var across = (width - left - right) / 2;
  return {
    height: Math.ceil(bottom - top) + 12,
    at: items.map(function (it) { return { x: it.cx - it.box / 2 + across, y: it.top - top + 6, size: it.size, box: it.box, name: it.name }; })
  };
}
if (typeof module !== 'undefined') { module.exports = q1People; q1People.place = q1Place; }
