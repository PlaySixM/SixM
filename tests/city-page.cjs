// online.city's page: its keys as a controller sends them (arrows, Enter, Page Up / Down, Space), and that every
// request fits the page's api.json, which the game checks before the server sees it.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const dir = path.join(__dirname, '../server/examples/online.city/ui/city');
const read = (f) => fs.readFileSync(path.join(dir, f), 'utf8');
const { methods } = JSON.parse(read('api.json'));
const manifest = JSON.parse(read('manifest.json'));

function check(method, args) {
  const entry = methods[method];
  assert.equal(entry && entry.permission, 'app.call:' + method);
  const params = entry.params || { properties: {} };
  for (const key of params.required || []) assert.ok(args[key] !== undefined, `${method} requires ${key}`);
  for (const [key, value] of Object.entries(args)) {
    const type = params.properties[key] && params.properties[key].type;
    if (type === 'integer') assert.ok(Number.isInteger(value), `${method}.${key}`);
    else assert.equal(type, typeof value, `${method}.${key}`);
  }
}

function open(answer) {
  const on = {}, app = { focus() {}, addEventListener(type, fn) { on['app:' + type] = fn; } };
  const calls = [], closed = [];
  const msix = {
    async request(method, args) {
      const clean = JSON.parse(JSON.stringify(args));
      check(method, clean);
      calls.push([method.replace('online.city.', ''), clean]);
      const r = answer(method.replace('online.city.', ''), clean);
      if (r instanceof Error) throw { code: 'invalid', message: r.message };
      return r;
    },
    ui: { close() { closed.push(1); return Promise.resolve(); } },
  };
  const root = { className: '' };
  vm.runInNewContext(read('city.js'), {
    Date: { now: () => Date.now() },
    msix, window: { msix, addEventListener(type, fn) { on['window:' + type] = fn; } },
    document: { documentElement: root, getElementById: () => app, addEventListener(type, fn) { on[type] = fn; } },
  });
  const settle = async () => { for (let i = 0; i < 8; i++) await new Promise((r) => setImmediate(r)); };
  return {
    calls, closed, settle, on, root,
    text: () => app.innerHTML.replace(/<[^>]*>/g, ' ').replace(/\s+/g, ' '), html: () => app.innerHTML,
    async press(...keys) {
      for (const k of keys) {
        on.keydown({ key: k.replace('Shift+', ''), shiftKey: k.startsWith('Shift+'), preventDefault() {} });
        await settle();
        if (on.keyup) on.keyup({ key: k });
      }
    },
    async hold(k, repeat) { on.keydown({ key: k, repeat, preventDefault() {} }); await settle(); },
  };
}

const rows = (n) => Array.from({ length: n }, (_, i) => ({ id: 'r' + i, title: 'Row ' + i, text: '', right: '$1',
  acts: [{ a: 'buy', label: 'Buy' }, { a: 'gps', label: 'Route' }, { go: 'sub:' + i, label: 'More' }] }));

(async () => {
  assert.equal(manifest.sixm.hotkey, 'F4');
  assert.equal(manifest.sixm.kind, 'fullscreen', 'a panel without a size makes 1vh tiny');
  assert.match(read('index.html'), /menu\.css[\s\S]*city\.css/, 'the shared look first');
  assert.doesNotMatch(read('city.js').replace(/^\s*\/\/.*$/gm, ''), /\bF\d+\b|\bEsc\b|[Pp]ress /, 'no text names a key');
  assert.doesNotMatch(read('city.css'), /font-size|color/, 'sizes and colours are menu.css');
  assert.deepEqual(manifest.permissions, ['app.call:online.city.*', 'app.events:online.city.*', 'ui.focus']);
  assert.doesNotMatch(read('index.html'), /<script>|onclick/, 'no inline script');
  assert.doesNotMatch(read('city.css'), /gradient\(|border-radius|box-shadow/, 'square and flat');

  // It opens on what is here; a row there acts in its own section; sections, pages, sub-pages and back.
  const start = { here: 1, pages: 1, page: 1, cash: 1234, bank: 5, rows: [
    { id: 'homes:vc', title: 'VC Heights', text: 'For sale here', right: '$45,000', acts: [{ a: 'see', label: 'View', tab: 'homes', id: 'vc' }] },
    { id: 'homes', title: 'Homes', text: '', right: '', acts: [{ open: 'homes', label: 'Open' }] },
    { id: 'bank', title: 'Bank', text: '', right: '$5', acts: [{ open: 'bank', label: 'Open' }] }] };
  let p = open((m, a) => (m === 'start' ? {} : m === 'view' ? (a.tab === 'here' ? start : { rows: rows(3), page: a.page, pages: 2, cash: 1234, bank: 5 }) : { text: 'Done.' }));
  await p.settle();
  assert.equal(p.calls.at(-1)[1].tab, 'here');
  assert.match(p.text(), /^ City \$1,234 VC Heights \$45,000 For sale here View Homes Bank \$5/);
  assert.match(p.html(), /class="row next" data-row="1"/, 'a gap before the sections');
  await p.press('Enter');
  assert.deepEqual(p.calls.find(([m]) => m === 'act')[1], { tab: 'homes', action: 'see', id: 'vc' });
  await p.press('ArrowUp', 'Enter');
  assert.deepEqual(p.calls.at(-1)[1], { tab: 'bank', page: 1 }, 'up from the first row is the last');
  p.calls.length = 0;
  await p.press('ArrowDown', 'ArrowRight', 'Enter');
  assert.deepEqual(p.calls.find(([m]) => m === 'act')[1], { tab: 'bank', action: 'gps', id: 'r1' });
  assert.match(p.text(), /Done\./);
  await p.press('PageDown');
  assert.equal(p.calls.at(-1)[1].page, 2);
  const before = p.calls.length;
  await p.press('PageDown');
  assert.equal(p.calls.length, before, 'no page after the last');
  await p.press('ArrowUp', 'ArrowUp', 'Enter');
  assert.equal(p.calls.at(-1)[1].page, 1, 'More on the last page is the first again');
  await p.press('ArrowRight', 'ArrowRight', 'ArrowRight', 'Enter');
  assert.deepEqual(p.calls.at(-1), ['view', { tab: 'bank', page: 1, sub: 'sub:0' }]);
  await p.press('ArrowUp', 'Enter');
  assert.deepEqual(p.calls.at(-1), ['view', { tab: 'bank', page: 1 }], 'the Back row');
  await p.press(' ');
  assert.equal(p.calls.at(-1)[1].tab, 'here');
  await p.press(' ');
  assert.equal(p.calls.at(-1)[1].tab, 'here');

  // Rows that are only to read are stepped over.
  p = open((m, a) => (m === 'start' ? { tab: 'goals' } : a.tab === 'here' ? start : { rows: [{ id: 'g1', title: 'Goal', right: '$750', info: true, acts: {} }], page: 1, pages: 1 }));
  await p.settle();
  assert.match(p.html(), /row sel" data-row="1"><div class="line"><span>Back/);
  await p.press('Enter');
  assert.equal(p.calls.at(-1)[1].tab, 'here');

  // An amount with the arrows only, then a question whose first choice is no.
  const seen = [];
  p = open((m, a) => {
    if (m !== 'act') return m === 'start' ? { tab: 'bank' } : { rows: rows(1), page: 1, pages: 1 };
    seen.push(a);
    if (a.amount === undefined) return { input: { title: 'SEND', text: '', min: 1, max: 5200, value: 1000 } };
    if (!a.sure) return { ask: { title: 'SEND?', text: '', amount: a.amount, ok: 'SEND' } };
    return { text: 'Sent.', go: { sub: '' } };
  });
  await p.settle();
  assert.equal(p.calls.at(-1)[1].tab, 'bank', 'the tab /city named');
  await p.press('Enter', 'ArrowUp', 'ArrowUp', 'ArrowRight', 'ArrowUp', 'ArrowRight', 'ArrowRight', 'ArrowDown', 'Enter');
  assert.equal(seen.at(-1).amount, 3099, '1000 + 2000 + 100 - 1');
  await p.press('Enter');
  assert.equal(seen.length, 2, 'Enter on Back sends nothing');
  await p.press('Enter', 'PageUp', 'Enter', 'ArrowRight', 'Enter');
  assert.deepEqual(seen.at(-1), { tab: 'bank', action: 'buy', id: 'r0', amount: 5200, sure: true });
  assert.match(p.text(), /Sent\./);
  // Enter still down after the last step (its repeats, with or without the flag): the list stays, no new amount opens.
  await p.press('Enter');
  await p.hold('Enter');
  await p.press('ArrowRight');
  const paid = seen.length;
  p.on.keyup({ key: 'Enter' });
  await p.hold('Enter');
  assert.match(p.text(), /Sent\./);
  assert.equal(seen.length, paid + 1);
  await p.hold('Enter'); await p.hold('Enter', true);
  assert.equal(seen.length, paid + 1, 'a held Enter does nothing more');
  assert.match(p.text(), /Sent\./);
  assert.doesNotMatch(p.html(), /class="digits"/);
  p.on.keyup({ key: 'Enter' });
  // The pointer: only once the mouse moved.
  assert.equal(p.root.className, 'keys');
  p.on.mousemove({ clientX: 5, clientY: 5 });
  assert.equal(p.root.className, 'keys');
  p.on.mousemove({ clientX: 9, clientY: 5 });
  assert.equal(p.root.className, '');
  await p.press('Enter', '7', '5', '9', '9', '9');
  assert.match(p.html(), /data-digit="0"/);
  await p.press('Enter');
  assert.equal(seen.at(-1).amount, 5200, 'typed above the most');
  const sent = seen.length;
  await p.press(' ', 'Enter', ' ');
  assert.equal(seen.length, sent + 1, 'Space leaves the question and the amount');

  // Empty lists arrive as {} (an empty Lua table): the keys go on working when rows appear.
  let list = {};
  p = open((m) => (m === 'start' ? { tab: 'business' } : { rows: list, page: 1, pages: 1, empty: 'Nothing here.' }));
  await p.settle();
  assert.match(p.text(), /Nothing here\./);
  await p.press('ArrowDown', 'ArrowRight');
  list = [{ id: 'a', title: 'First', right: '', acts: {} }, { id: 'b', title: 'Second', right: '', acts: [{ a: 'gps', label: 'Route' }] }];
  p.on['window:focus']();
  await p.settle();
  await p.press('ArrowDown', 'Enter');
  assert.deepEqual(p.calls.find(([m]) => m === 'act')[1], { tab: 'business', action: 'gps', id: 'b' });

  // The mouse, a refusal, names with markup, an answer that closes the page.
  p = open((m, a) => (m === 'act' ? (a.action === 'buy' ? new Error('invalid: No <b>money</b>') : { text: 'GPS', close: true })
    : m === 'start' ? { tab: 'jobs' } : { rows: [{ id: 'x', title: '<img src=x>', text: '', right: '', acts: [{ a: 'buy', label: 'Buy' }, { a: 'gps', label: 'Route' }] }], page: 1, pages: 1 }));
  await p.settle();
  assert.doesNotMatch(p.html(), /<img/);
  const click = async (dataset) => { p.on['app:click']({ target: { closest: () => ({ dataset }) } }); await p.settle(); };
  await click({ act: '0' });
  assert.match(p.html(), /msg bad">No &lt;b&gt;/);
  await click({ act: '1' });
  assert.equal(p.closed.length, 1);
  p.calls.length = 0;
  await click({ row: '1' });
  assert.equal(p.calls.at(-1)[1].tab, 'here', 'a click on Back goes back');

  // E at a counter opened it: E closes it, not the same press still held, not from the list, not over a question.
  let when = 1e12;
  const real = Date.now;
  Date.now = () => when;
  for (const [start, closes] of [[{ tab: 'business' }, 1], [{}, 0]]) {
    p = open((m) => (m === 'start' ? start : { rows: rows(2), page: 1, pages: 1 }));
    await p.settle();
    await p.press('e');
    assert.equal(p.closed.length, 0, 'still held from opening it');
    when += 1000;
    await p.press('e');
    assert.equal(p.closed.length, closes);
  }
  Date.now = real;
  console.log('city page: passed');
})().catch((e) => { console.error(e); process.exit(1); });
