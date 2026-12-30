// Mouse and keys for the house builder's page, aimed in cells of the lot: for the page's test and for screenshots.
(function () {
  'use strict';
  const app = document.getElementById('app'), wait = (ms) => new Promise((r) => setTimeout(r, ms));
  const fire = (type, x, y, more) => (document.elementFromPoint(x, y) || app).dispatchEvent(new MouseEvent(type, Object.assign({ bubbles: true, cancelable: true, clientX: x, clientY: y, button: 0 }, more)));
  const D = window.drive = {
    wait,
    async at(x, y, z) { const [px, py] = sim.screen(x, y, z); fire('mousemove', px, py); await wait(90); return [px, py]; },
    async click(x, y, z) { const [px, py] = await D.at(x, y, z); fire('mousedown', px, py); await wait(60); fire('mouseup', px, py); await wait(120); },
    async drag(x1, y1, x2, y2, hold, z) { const [a, b] = await D.at(x1, y1, z); fire('mousedown', a, b); await wait(90); await D.at((x1 + x2) / 2, (y1 + y2) / 2, z); const [c, d] = await D.at(x2, y2, z); if (!hold) { fire('mouseup', c, d); await wait(120); } },
    async up() { fire('mouseup', 10, 200); await wait(120); },
    async key(key, more) { const t = document.activeElement || document.body; for (const type of ['keydown', 'keyup']) t.dispatchEvent(new KeyboardEvent(type, Object.assign({ key, bubbles: true, cancelable: true }, more))); await wait(80); },
    find: (sel, text) => [...document.querySelectorAll(sel)].find((e) => e.textContent.replace(/\s+/g, ' ').trim().startsWith(text)),
    async press(sel, text) { const e = D.find(sel, text); if (!e) throw new Error('no ' + sel + ' ' + text); e.click(); await wait(120); },
    card: (text, group) => { const g = group ? D.find('.grp', group) : document; const e = [...g.querySelectorAll('.cd')].find((c) => c.textContent.trim() === text); if (!e) throw new Error('no card ' + text); e.click(); return wait(120); },
    step: (n) => { document.querySelectorAll('.step')[n - 1].click(); return wait(120); },
    async build() { for (let i = 0; i < 40 && !D.find('.row', 'Build'); i++) await wait(50); D.find('.row', 'Build').click(); for (let i = 0; i < 40 && !document.querySelector('.strip'); i++) await wait(50); await wait(250); },
    text: (sel) => { const e = document.querySelector(sel); return e ? e.textContent.replace(/\s+/g, ' ').trim() : ''; },
    // Text that does not fit its box, and boxes that leave the window.
    cut: () => [...document.querySelectorAll('.cd span, .tb, .step, .hint, .lot span, .act, .grp h3, .line span, .row small, .pay, .meter, .tray, .strip')].filter((e) => { const r = e.getBoundingClientRect(); return r.width && (e.scrollWidth > e.clientWidth + 1 || e.scrollHeight > e.clientHeight + 1 || r.right > innerWidth + 1 || r.left < -1); }).map((e) => e.className + ' ' + e.textContent.trim().slice(0, 30)),
  };
})();
