// The Arcade's menu in headless Edge (no window, no profile kept, nothing from the net): every scene of
// tests/arcade_page_fake.js at three screen sizes. Nothing runs out of its box, everything can be reached with the arrow
// keys, no script error, and every request fits api.json, which the game checks before the server sees it.
'use strict';
const assert = require('node:assert/strict');
const { spawn } = require('node:child_process');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');

const dir = path.join(__dirname, '../server/examples/arcade.core/ui/arcade');
const read = (f) => fs.readFileSync(path.join(dir, f), 'utf8');
const { methods } = JSON.parse(read('api.json'));
const manifest = JSON.parse(read('manifest.json'));
assert.deepEqual(manifest.permissions, ['app.call:arcade.core.*', 'app.events:arcade.core.*', 'ui.focus']);
assert.equal(manifest.sixm.kind, 'fullscreen');
assert.doesNotMatch(read('index.html'), /<script>|onclick/, 'no inline script');
assert.doesNotMatch(read('arcade.js').replace(/^\s*\/\/.*$/gm, ''), /\bF\d+\b|\bEsc\b|[Pp]ress /, 'no text names a key');

const edge = ['C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe', 'C:/Program Files/Microsoft/Edge/Application/msedge.exe'].find((p) => fs.existsSync(p));
if (!edge) { console.log('Microsoft Edge is needed for this test: nothing was checked'); process.exit(77); }

// Runs in the page, after it has drawn itself.
function inside() {
  const bad = [], app = document.getElementById('app');
  window.addEventListener('error', (e) => bad.push('script: ' + e.message));
  const scene = new URLSearchParams(location.search).get('s');
  const things = () => [...app.querySelectorAll('[data-do]')];
  const chosen = () => (app.querySelector('.sel') || { dataset: {} }).dataset.do;
  const key = (k, more) => document.dispatchEvent(new KeyboardEvent('keydown', { key: k, bubbles: true, ...more }));
  const rest = (ms) => new Promise((r) => setTimeout(r, ms || 20));
  const point = (e) => { for (const n of [0, 1]) { const b = e.getBoundingClientRect(); e.dispatchEvent(new MouseEvent('mousemove', { bubbles: true, clientX: b.x + 2 + n, clientY: b.y + 2 })); } };
  const text = () => app.innerText.replace(/\s+/g, ' ');
  function boxes(where) {
    const a = app.getBoundingClientRect();
    if (a.left < 0 || a.top < 0 || a.right > innerWidth + 1 || a.bottom > innerHeight + 1) bad.push(where + ': the page is larger than the screen');
    for (const e of app.querySelectorAll('div,b,span,em,small,u,i,p,h2')) {
      const b = e.getBoundingClientRect();
      if (b.width && (b.left < a.left - 1 || b.right > a.right + 1 || b.top < a.top - 1 || b.bottom > a.bottom + 1)) { bad.push(where + ': out of the page: ' + (e.className || e.tagName) + ' ' + e.innerText.slice(0, 30)); break; }
    }
    const rows = things().map((e) => [e, e.getBoundingClientRect()]);
    for (const [e, b] of rows) for (const [f, c] of rows) if (e !== f && b.left < c.right - 1 && c.left < b.right - 1 && b.top < c.bottom - 1 && c.top < b.bottom - 1) bad.push(where + ': ' + e.dataset.do + ' lies over ' + f.dataset.do);
    if (things().length && !chosen()) bad.push(where + ': nothing is chosen');
  }
  function reach(where) {
    if (!things().length) return;
    const seen = new Set([chosen()]), todo = [chosen()];
    while (todo.length) {
      const from = todo.pop();
      for (const k of ['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown']) {
        point(things().find((e) => e.dataset.do === from));
        key(k);
        const now = chosen();
        if (!seen.has(now)) { seen.add(now); todo.push(now); }
      }
    }
    for (const e of things()) if (!seen.has(e.dataset.do)) bad.push(where + ': no way to ' + e.dataset.do);
  }
  const look = (where) => { boxes(where); reach(where); };
  const press = async (id, ...keys) => { const e = things().find((x) => x.dataset.do === id); if (!e) return bad.push(scene + ': no ' + id); point(e); key('Enter'); await rest(); for (const k of keys) { key(k); await rest(); } return undefined; };
  const want = (method, params) => { const c = window.fake.calls[window.fake.calls.length - 1]; if (JSON.stringify(c) !== JSON.stringify([method, params])) bad.push(scene + ': sent ' + JSON.stringify(c) + ', wanted ' + method + ' ' + JSON.stringify(params)); };
  const says = (t) => { if (!text().includes(t)) bad.push(scene + ': does not say "' + t + '" but ' + text().slice(0, 200)); };
  (async () => {
    await rest(60);
    if (scene === 'home' && chosen() !== 'quick') bad.push('home starts on ' + chosen() + ', an invitation must not take the choice');
    look(scene);
    if (scene === 'home') {
      await press('open:13'); want('join', { room: 13 });
      await press('game:tilt'); want('pick', { game: 'tilt' });
      await press('no'); want('party_answer', { from: 5, yes: false });
      await press('code'); boxes('code'); for (const k of 'krtb') key(k); key('Enter'); await rest(); want('join', { code: 'KRTB' });
      for (let i = 0; i < 5; i++) { key('Backspace'); await rest(); } says('Quick Play');
      window.fake.refuse = 'Leave the game you are in first'; await press('quick'); says('Leave the game'); boxes('refused'); window.fake.refuse = null;
      key('PageDown'); await rest(); look('party alone'); await press('ask:5'); want('party_invite', { pid: 5 });
      key('PageDown'); await rest(); look('numbers'); says('Games played');
      window.fake.emit('room', window.fake.scenes.vote()); await rest(); says('Your vote'); look('taken into a match from another tab');
    }
    if (scene === 'vote') { await press('vote:quiz'); want('vote', { game: 'quiz' }); await press('ready'); want('ready', { on: false }); window.fake.emit('room', { room: { ...window.fake.scenes.playing().room, state: 'loading' } }); await rest(); if (window.fake.closed !== 1) bad.push('the page stays open when the game begins'); }
    if (scene === 'lobby') { await press('r+'); want('settings', { rounds: 1 }); await press('m-'); want('settings', { max: 7 }); await press('m+'); want('settings', { max: 9 }); await press('ai'); want('settings', { ai: false }); await press('l+'); want('settings', { level: 'easy' }); says('8 of 8 players'); await press('setgame'); look('pick'); await press('game:clash'); want('settings', { game: 'clash', tour: false }); await press('start'); want('start', {}); }
    if (scene === 'playing' || scene === 'results') { await press('keep'); if (!window.fake.closed) bad.push(scene + ': does not close'); await press('leave'); want('leave', {}); }
    if (scene === 'party') { key('PageDown'); await rest(); look('party'); await press('kick:5'); want('party_kick', { pid: 5 }); }
    const rows = (c) => app.querySelectorAll('.who' + c).length;
    if (scene === 'alone') {
      says('AI players take the empty places'); says('Start now');
      if (rows('') !== 8 || rows('.ai') > 1) bad.push('alone: ' + rows('') + ' places, ' + rows('.ai') + ' AI players at the start');
      let last = 0;
      for (let i = 0; i < 24; i++) { await rest(500); const n = rows('.ai'); if (n < last || n > last + 1) bad.push('the places do not fill one by one: ' + last + ' then ' + n); last = n; }
      if (last !== 7 || rows('.free')) bad.push('at the end ' + last + ' AI players');
      await press('ready'); want('ready', { on: true });
    }
    if (scene === 'filling') { says('Your vote'); if (rows('.ai') !== 3 || rows('.free') !== 0 + 2) bad.push('filling: ' + rows('.ai') + ' AI players, ' + rows('.free') + ' free'); }
    if (scene === 'full' && (rows('.ai') || rows('.free') || text().includes('AI'))) bad.push('full of people, and still an AI player');
    if (scene === 'line') {
      says('You are number 3 in line'); await press('keep'); if (!window.fake.closed) bad.push('line: does not close');
      window.fake.emit('line', { line: { place: 2, of: 8, kind: 'picked', name: 'Scrapyard', players: 1 } }); await rest(); says('You are number 2 in line');
      await press('leave'); want('leave', {});
      window.fake.emit('line', { line: false }); await rest(); says('Quick Play');
      window.fake.emit('room', window.fake.scenes.filling()); await rest(); says('of 8 players');
    }
    if (scene === 'lineparty') says('Your party of 4 goes in together');
    if (scene === 'held') { says('number 2 in line'); await press('start'); if (window.fake.calls.some((c) => c[0] === 'start')) bad.push('held: starts twice'); }
    if (scene === 'people') { says('Without them'); await press('ai'); want('settings', { ai: true }); }
    if (scene === 'mixed' || scene === 'playbots' || scene === 'lost') { if (!app.querySelector('.bot') || text().includes('(AI)')) bad.push(scene + ': the AI players are not marked with the sign'); }
    if (scene === 'old') says('too old');
    if (scene === 'finalalone') { says('Tour finished'); says('Wins count with 2 or more people'); }
    if (scene === 'final') says('final places');
    const pre = document.createElement('pre');
    pre.id = 'result';
    pre.textContent = JSON.stringify({ bad, calls: window.fake.calls });
    document.body.append(pre);
  })().catch((e) => { document.body.insertAdjacentHTML('beforeend', '<pre id="result">' + JSON.stringify({ bad: ['test: ' + e.message], calls: [] }) + '</pre>'); });
}

const work = fs.mkdtempSync(path.join(os.tmpdir(), 'arcade-page-'));
for (const f of ['arcade.js', 'stages.js', 'arcade.css']) fs.copyFileSync(path.join(dir, f), path.join(work, f));
fs.copyFileSync(path.join(__dirname, 'arcade_page_fake.js'), path.join(work, 'fake.js'));
fs.writeFileSync(path.join(work, 'inside.js'), `(${inside})()`);
fs.writeFileSync(path.join(work, 'index.html'), read('index.html').replace('/_msix/msix-ui.js', 'fake.js').replace('</body>', '<script src="inside.js"></script></body>'));

function run(scene, size, n) {
  return new Promise((done) => {
    const p = spawn(edge, ['--headless=new', '--disable-gpu', '--no-first-run', '--disable-extensions', '--user-data-dir=' + path.join(work, 'p' + n), '--window-size=' + size, '--virtual-time-budget=' + (scene === 'alone' ? 16000 : 4000), '--dump-dom',
      'file:///' + work.replace(/\\/g, '/') + '/index.html?s=' + scene], { windowsHide: true });
    let out = '';
    p.stdout.on('data', (d) => { out += d; });
    p.on('close', () => {
      const m = out.match(/<pre id="result">([\s\S]*?)<\/pre>/);
      done({ scene, size, ...(m ? JSON.parse(m[1].replace(/&lt;/g, '<').replace(/&gt;/g, '>').replace(/&amp;/g, '&')) : { bad: ['no answer from the page'], calls: [] }) });
    });
  });
}
function fits(method, params) {
  const entry = methods['arcade.core.' + method];
  assert.ok(entry && entry.permission === 'app.call:arcade.core.' + method, 'api.json has ' + method);
  const p = entry.params || { properties: {} };
  for (const k of p.required || []) assert.ok(params[k] !== undefined, `${method} requires ${k}`);
  for (const [k, v] of Object.entries(params)) {
    const t = p.properties[k];
    assert.ok(t, `${method}.${k} is not in api.json`);
    if (t.type === 'integer') assert.ok(Number.isInteger(v) && v >= t.minimum && v <= t.maximum, `${method}.${k} = ${v}`);
    else assert.equal(typeof v, t.type, `${method}.${k}`);
    if (t.maxLength) assert.ok(v.length >= t.minLength && v.length <= t.maxLength, `${method}.${k}`);
  }
}
(async () => {
  const jobs = [];
  for (const scene of ['home', 'empty', 'old', 'waiting', 'vote', 'lobby', 'playing', 'results', 'tour', 'final', 'broken', 'shared', 'party', 'people', 'held', 'alone', 'filling', 'full', 'picked', 'leg', 'sixteen', 'line', 'lineparty', 'playbots', 'mixed', 'lost', 'touralone', 'finalalone']) for (const size of ['1920,1080', '1280,720', '2560,1440', '3440,1440']) jobs.push([scene, size]);
  const all = [];
  let n = 0;
  await Promise.all(Array.from({ length: 6 }, async () => { while (jobs.length) { const [s, z] = jobs.shift(); all.push(await run(s, z, n++)); } }));
  for (const r of all) for (const [m, p] of r.calls) fits(m, p);
  const bad = all.flatMap((r) => r.bad.map((b) => `${r.scene} ${r.size}: ${b}`));
  try { fs.rmSync(work, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 }); } catch { /* Edge may still hold its profile */ }
  assert.deepEqual(bad, []);
  console.log(`arcade page: ${all.length} scenes and sizes`);
})().catch((e) => { console.error(e.message); process.exit(1); });
