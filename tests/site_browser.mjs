// The site's page in each language in a real browser (tests/test_site.py): each picture must have a size, the film must have data,
// the fonts must load and nothing may answer an error. Nothing outside the machine is asked (covers, contributors).
//   node site_browser.mjs <chrome> <base address> <language>...
import { spawn } from 'node:child_process';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

if (typeof WebSocket === 'undefined') process.exit(77);
const [chrome, base, ...languages] = process.argv.slice(2);
const profile = mkdtempSync(join(tmpdir(), 'q1site-'));
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const browser = spawn(chrome, ['--headless=new', '--disable-gpu', '--no-first-run', '--no-sandbox', '--remote-debugging-port=0',
  '--host-resolver-rules=MAP * ~NOTFOUND, EXCLUDE 127.0.0.1', `--user-data-dir=${profile}`, 'about:blank'], { stdio: ['ignore', 'ignore', 'pipe'] });
const failures = [];
try {
  const port = await new Promise((resolve, reject) => {
    let said = '';
    browser.stderr.on('data', (d) => { said += d; const m = /DevTools listening on ws:\/\/127\.0\.0\.1:(\d+)/.exec(said); if (m) resolve(m[1]); });
    browser.on('exit', () => reject(new Error('the browser ended: ' + said.slice(-500))));
    setTimeout(() => reject(new Error('the browser did not answer')), 30000).unref();
  });
  const target = (await (await fetch(`http://127.0.0.1:${port}/json`)).json()).find((t) => t.type === 'page');
  const socket = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((r) => (socket.onopen = r));
  let id = 0, at = '';
  const waiting = new Map();
  socket.onmessage = (message) => {
    const d = JSON.parse(message.data);
    if (d.id) waiting.get(d.id)(d);
    else if (d.method === 'Network.responseReceived' && d.params.response.url.startsWith(base) && d.params.response.status >= 400)
      failures.push(`${at}: ${d.params.response.status} ${d.params.response.url}`);
    else if (d.method === 'Runtime.exceptionThrown') failures.push(`${at}: ${d.params.exceptionDetails.exception?.description}`);
  };
  const send = (method, params = {}) => new Promise((r) => { waiting.set(++id, r); socket.send(JSON.stringify({ id, method, params })); });
  const evaluate = async (expression) => (await send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true })).result?.result?.value;
  await send('Page.enable');
  await send('Runtime.enable');
  await send('Network.enable');
  for (const width of [1280, 390]) {
    await send('Emulation.setDeviceMetricsOverride', { width, height: 800, deviceScaleFactor: 1, mobile: width < 600 });
    for (const lang of languages) {
      at = `${lang} at ${width}px`;
      await send('Page.navigate', { url: base + '?lang=' + lang });
      await sleep(150);
      const bad = await evaluate(`(async () => {
        await new Promise((r) => (document.readyState === 'complete' ? r() : addEventListener('load', r)));
        const bad = [];
        for (let i = 0; i < 100 && document.documentElement.lang !== '${lang}'; i++) await new Promise((r) => setTimeout(r, 100));
        if (document.documentElement.lang !== '${lang}') bad.push('the words did not come');
        for (const img of document.querySelectorAll('img')) {
          if (img.closest('.wall, .people')) continue;
          img.loading = 'eager';
          // (decode() gives up when the page changes the picture meanwhile, for the language's own; a busy PC takes its time too)
          // (the size is known from the file's first bytes: only a decode() that ends well says that all of it is there, 2026-12-28)
          for (let i = 0, whole = false; i < 50 && !whole; i++) {
            try { await img.decode(); whole = img.naturalWidth > 0; } catch (e) { await new Promise((r) => setTimeout(r, 100)); }
            // (a browser never asks again for a picture whose answer broke off, once in a while on a busy PC; one that is not there fails again)
            if (!whole && i % 15 === 14 && img.complete && !img.naturalWidth) img.src = img.src;
          }
          if (!img.naturalWidth) bad.push('picture ' + img.getAttribute('src'));
        }
        // the app shows its covers behind an installation (and a backup) only: elsewhere the margins are its plain
        // background (app/src/gui.rs, walls)
        for (const img of document.querySelectorAll('img[data-app]')) {
          if (img.dataset.app === 'installing' || !img.naturalWidth) continue;
          const canvas = document.createElement('canvas');
          canvas.width = img.naturalWidth;
          canvas.height = img.naturalHeight;
          const draw = canvas.getContext('2d');
          for (let i = 0; i < 50; i++) {  // the page may have taken another picture for it since
            try { await img.decode(); break; } catch (e) { await new Promise((r) => setTimeout(r, 100)); }
          }
          draw.drawImage(img, 0, 0);
          for (const [x, y] of [[0.008, 0.3], [0.008, 0.6], [0.008, 0.97]]) {
            const [r, g, b] = draw.getImageData(x * canvas.width, y * canvas.height, 1, 1).data;
            if (Math.abs(r - 27) > 6 || Math.abs(g - 40) > 6 || Math.abs(b - 56) > 6) {
              bad.push('covers behind ' + img.getAttribute('src') + ' at ' + x + ',' + y + ': ' + [r, g, b]);
              break;
            }
          }
        }
        // nothing above the header: at the top of the page it touches the window's edge
        const gap = document.querySelector('.bar').getBoundingClientRect().top + scrollY;
        if (Math.abs(gap) > 0.5) bad.push('a gap of ' + gap + ' px above the header');
        const film = document.querySelector('video');
        const poster = new Image();
        poster.src = film.poster;
        try { await poster.decode(); } catch (e) {}
        if (!poster.naturalWidth) bad.push('poster ' + film.poster);
        for (let i = 0; i < 100 && film.readyState < 1; i++) await new Promise((r) => setTimeout(r, 100));
        if (film.readyState < 1) bad.push('film ' + film.currentSrc);
        for (const face of document.fonts) await face.load().catch(() => bad.push('font ' + face.family + ' ' + face.weight));
        return bad;
      })()`);
      if (!bad) failures.push(`${at}: the page could not be looked at`);
      else failures.push(...bad.map((b) => `${at}: ${b}`));
    }
  }
  // It may be gone before it answers: nothing would be left to wait for then, and node ends with 13 (2026-12-30)
  const gone = new Promise((r) => (socket.onclose = r));
  await Promise.race([send('Browser.close'), gone, sleep(5000)]);
} catch (error) {
  failures.push(String(error));
} finally {
  browser.kill();
  await sleep(500);
  try { rmSync(profile, { recursive: true, force: true }); } catch (e) { /* the browser still holds it */ }
}
console.log(failures.join('\n') || `${languages.length} languages fine`);
process.exit(failures.length ? 1 : 0);
