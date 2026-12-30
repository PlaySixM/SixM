// Lua tests start after the UI host. Exercise the page's actual click handlers and
// check the argument declarations which the host reads before dispatching to Lua.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const root = path.join(__dirname, '../server/examples');
const homes = path.join(root, 'online.property/ui/homes');
const methods = {};
for (const dir of [homes, path.join(root, 'online.furniture/ui/furniture'), path.join(root, 'example.shop/ui/shop')]) {
  Object.assign(methods, JSON.parse(fs.readFileSync(path.join(dir, 'api.json'), 'utf8')).methods);
}

function check(method, args) {
  const entry = methods[method];
  assert.equal(entry.permission, 'app.call:' + method);
  if (!entry.params) return assert.deepEqual(Object.keys(args), [], method + ' takes no parameters');
  assert.equal(entry.params.type, 'object');
  assert.equal(entry.params.additionalProperties, false);
  for (const key of entry.params.required || []) assert.ok(key in args, method + ' requires ' + key);
  for (const [key, value] of Object.entries(args)) {
    const type = entry.params.properties[key]?.type;
    if (type === 'integer') assert.ok(Number.isInteger(value), method + '.' + key);
    else assert.equal(type, typeof value, method + '.' + key);
  }
}

// The Homes page with a fake server; press sends keys as a controller does.
async function openHomes(answer) {
  let click, keydown, keyup;
  const on = {}, calls = [], closed = [];
  const app = { focus() {}, addEventListener(type, handler) { if (type === 'click') click = handler; } };
  const msix = { ui: { async close() { closed.push(1); } }, async request(method, args) {
    calls.push([method.slice('online.property.'.length), JSON.parse(JSON.stringify(args))]);
    check(method, args);
    return answer(calls.at(-1)[0], args);
  } };
  const settle = async () => { for (let i = 0; i < 8; ++i) await new Promise(resolve => setImmediate(resolve)); };
  vm.runInNewContext(fs.readFileSync(path.join(homes, 'homes.js'), 'utf8'), {
    msix, window: { msix, addEventListener(type, handler) { on[type] = handler; } },
    document: { documentElement: {}, getElementById: () => app, addEventListener(type, handler) { if (type === 'keydown') keydown = handler; if (type === 'keyup') keyup = handler; } },
  });
  await settle();
  return {
    calls, closed, settle, focus: async () => { on.focus(); await settle(); },
    text: () => app.innerHTML.replace(/<[^>]*>/g, ' ').replace(/\s+/g, ' '), html: () => app.innerHTML,
    press: async (...keys) => { for (const key of keys) { keydown({ key, preventDefault() {} }); await settle(); keyup({ key }); } },
    click: async dataset => { click({ target: { closest: () => ({ dataset }) } }); await settle(); },
  };
}
const overview = { homes: 1, cash: 100000, cash_text: '$100,000', bank: 50000, cash_only: false, types: [] };
const hotel = { id: 'hotel', name: 'Y <Hotel>', type: 'Suite', area: 'Beach', price: 135000, state: 'for_sale', image: 'img/x.svg',
  stats: [{ label: 'Garage', value: '2 cars' }, { label: 'Status', value: 'x' }], actions: { buy: true, route: true } };
const villa = { ...hotel, id: 'villa', name: 'Villa' };

async function exerciseHomes() {
  const answer = (over) => (m, a) => m === 'overview' ? { ...overview, ...over }
    : m === 'detail' ? (a.id === 'villa' ? villa : hotel)
    : m === 'route' ? { text: 'On your map.' }
    : m === 'buy' ? { ...hotel, state: 'owned', actions: { sell: true, sell_price: 90000 }, text: '~g~Yours.' }
    : { items: [hotel, villa], page: a.page, pages: 2, total: 4 };
  let p = await openHomes(answer({}));
  assert.match(p.text(), /^ Homes \$100,000 .*Y &lt;Hotel&gt; \$135,000 Suite, Beach Villa .*More 1 \/ 2 Your homes 1 Where you start/);
  await p.press('PageDown');
  assert.deepEqual(p.calls.at(-1), ['listings', { page: 2, sort: 'price_up', show: 'all' }]);
  await p.press('PageDown', 'ArrowDown', 'Enter');
  assert.deepEqual(p.calls.at(-1), ['detail', { id: 'villa' }], 'no page after the last');
  await p.press(' ');
  assert.equal(p.calls.at(-1)[1].page, 2);
  assert.match(p.html(), /row sel" data-row="1"/, 'back on the row it was opened from');
  // At a door the page opens on that home; the question starts on Back; the money is named.
  p = await openHomes(answer({ at: 'hotel' }));
  assert.deepEqual(p.calls.at(-1), ['detail', { id: 'hotel' }]);
  assert.match(p.text(), /Garage 2 cars/);
  assert.doesNotMatch(p.text(), /Status/);
  await p.press('Enter');
  assert.match(p.text(), /Buy Y &lt;Hotel&gt; \$135,000 from your cash, then your bank\./);
  await p.press('Enter');
  assert.ok(!p.calls.some(([m]) => m === 'buy'), 'Enter alone buys nothing');
  await p.press('Enter', 'ArrowRight', 'Enter');
  assert.deepEqual(p.calls.find(([m]) => m === 'buy')[1], { id: 'hotel' });
  assert.match(p.text(), /Owned.*Sell to the city \$90,000.* Yours\./);
  await p.focus();
  await p.click({ row: '1' });
  assert.equal(p.calls.at(-2)[0], 'route');
  assert.equal(p.closed.length, 1, 'a route closes the page: the map shows it');
  // Cash only: the bank is not named.
  p = await openHomes(answer({ at: 'hotel', cash_only: undefined }));
  await p.press('Enter');
  assert.match(p.text(), /from your cash\. /);
}
async function exerciseStart() {
  const prefs = { home: 'Test', inside_available: true, spawn_at_home: true, spawn_inside: false, toasts: true };
  const p = await openHomes((m, args) => {
    if (m === 'overview') return overview;
    if (m !== 'settings') return { items: {}, page: 1, pages: 1, total: 0 };
    Object.assign(prefs, args);
    if (args.spawn_inside) prefs.spawn_at_home = true;
    if (args.spawn_at_home === false) prefs.spawn_inside = false;
    return { ...prefs };
  });
  await p.click({ row: '1' });
  for (const row of ['0', '1', '2', '1', '3', '3']) await p.click({ row });
  assert.deepEqual(p.calls.filter(([m]) => m === 'settings').map(([, args]) => args), [
    {}, { spawn_at_home: false }, { spawn_at_home: true }, { spawn_inside: true },
    { spawn_inside: false }, { toasts: false }, { toasts: true },
  ]);
  const n = p.calls.length;
  await p.click({ row: '1' });
  assert.equal(p.calls.length, n, 'what is chosen already asks nothing');
}
// One look: the shared stylesheet first, nothing smaller than 0.85rem, no gradients or shadows, no text that names a key.
for (const [dir, name] of [[homes, 'homes'], [path.join(root, 'online.furniture/ui/furniture'), 'furniture'], [path.join(root, 'online.property/ui/homes-hud'), 'hud']]) {
  const file = f => fs.readFileSync(path.join(dir, f), 'utf8');
  if (name !== 'hud') assert.match(file('index.html'), new RegExp('menu\\.css[\\s\\S]*' + name + '\\.css'));
  const css = file(name + '.css');
  assert.doesNotMatch(css, /gradient|shadow|radius/);
  for (const [, size] of css.matchAll(/font-size: ([\d.]+)rem/g)) assert.ok(+size >= 0.85, name + ' ' + size);
  assert.doesNotMatch(file(name + '.js').replace(/^\s*\/\/.*$/gm, ''), /\bF\d+\b|\bEsc\b|[^:] [Pp]ress |Ctrl|Bksp/, name + ' names a key');
}

for (const method of ['detail', 'pin', 'buy', 'sell', 'route']) check('online.property.' + method, { id: 'hotel' });
check('online.furniture.catalogue', { category: 'all', search: '', page: 1 });
check('online.furniture.pieces', { page: 1 });
check('online.furniture.piece', { id: 1 });
check('online.furniture.place', { piece: 'table', variant: 1, x: 1, y: 2, z: 0, rz: 45 });
check('online.furniture.move', { id: 1, turn: -15 });
check('online.furniture.move', { id: 1, x: 2, y: 1, z: 0 });
check('online.furniture.restyle', { id: 1, variant: 2 });
check('online.furniture.remove', { id: 1 });
check('online.furniture.pointer', { over: true, x: 0.1, y: 0.6, look: { dx: 1, dy: -2 }, move: 'w',
  fast: false, mode: 'browse', model: '', rz: 0, bottom: 0, selected: 1, drag: 0, lift: 0 });
check('online.furniture.close', {});
check('online.furniture.close', { then: 'homes' });
check('example.shop.buy', { item: 'water', quantity: 1 });
// Exercise the shipped furniture page with its actual API declarations. A
// virtual clock makes missing mailbox and late server replies deterministic.
async function exerciseFurniture() {
  const elements = {}, documentEvents = {}, pageEvents = {}, timers = new Map(), calls = [];
  let tick, now = 0, catalogue, pieces, gameLive = false, missingRoom = true, hangSave = false, rev = 0, preview = 'loading';
  const flush = () => new Promise(resolve => setImmediate(resolve));
  const never = new Promise(() => {});
  const card = { id: 'table', label: 'Table', category: 'tables', variants: [{ key: '0000000000000001' }] };
  const session = () => ({ home: { id: 'hotel', name: 'Y Hotel' }, rev, count: rev, max: 80, can_undo: !!rev });
  const msix = { request(method, args) {
    calls.push([method, JSON.parse(JSON.stringify(args))]);
    switch (method.slice('online.furniture.'.length)) {
      case 'session': return missingRoom ? never : session();
      case 'catalogue': return catalogue;
      case 'pieces': return pieces;
      case 'pointer': return { live: gameLive, valid: true, preview, x: 2, y: 1, z: 0 };
      case 'place':
        if (hangSave) return never;
        ++rev;
        return { ...session(), id: rev };
      case 'done': return { saved: true };
      case 'close': return {};
      default: throw Error(method);
    }
  } };
  const document = {
    getElementById(id) { return elements[id] ||= {
      focus() {}, classList: { toggle() {} }, querySelector() { return {}; },
      addEventListener(type, cb) { pageEvents[type] = cb; },
    }; },
    addEventListener(type, cb) { documentEvents[type] = cb; },
  };
  const advance = async ms => {
    now += ms;
    for (const [cb, deadline] of timers) if (now >= deadline) { timers.delete(cb); cb(); }
    tick(); await flush();
  };
  const click = async act => {
    pageEvents.click({ target: { closest: () => ({ dataset: { act } }) }, preventDefault() {} });
    await flush();
  };
  const key = async (key, tagName = 'DIV') => {
    documentEvents.keydown({ key, target: { tagName }, preventDefault() {} });
    await flush();
  };
  vm.runInNewContext(fs.readFileSync(path.join(root, 'online.furniture/ui/furniture/furniture.js'), 'utf8'), {
    msix, window: { msix, addEventListener() {} }, document, performance: { now: () => now },
    setTimeout(cb, ms) { timers.set(cb, now + ms); return cb; }, clearTimeout(cb) { timers.delete(cb); },
    setInterval(cb) { tick = cb; },
  });
  assert.doesNotMatch(elements.tools.innerHTML, /Saved/);
  await advance(8100);
  assert.match(elements.block.innerHTML, /Try again/);
  missingRoom = false;
  await click('retry');
  await advance(5100);
  assert.match(elements.wait.innerHTML, /Reload room/);
  assert.doesNotMatch(elements.tools.innerHTML, /Saved/);
  gameLive = true;
  await click('retry');
  await advance(200);
  assert.match(elements.tools.innerHTML, /Ready/);
  catalogue = never;
  await key('Enter');
  await advance(8100);
  assert.match(elements.cards.innerHTML, /Try again/);
  // The game bridge can round-trip Lua's empty items table as {}.
  catalogue = { items: {}, page: 1, pages: 1, total: 0 };
  await click('reload');
  assert.match(elements.cards.innerHTML, /Nothing here yet/);
  const tab = async tab => {
    pageEvents.click({ target: { closest: () => ({ dataset: { tab } }) }, preventDefault() {} });
    await flush();
  };
  pieces = { ...catalogue, count: 0, rev: 0 };
  await tab('mine');
  assert.match(elements.cards.innerHTML, /Nothing placed yet/);
  pieces = { ...pieces, total: 1, count: 1 };
  await click('reload');
  assert.match(elements.cards.innerHTML, /Try again/);
  catalogue = { items: {}, page: 1, pages: 1, total: 1 };
  await tab('add');
  await click('reload');
  assert.match(elements.cards.innerHTML, /Try again/);
  catalogue = { items: [card], page: 1, pages: 1 };
  await click('reload');
  assert.match(elements.cards.innerHTML, /Table/);
  await key('ArrowDown'); await key('Enter'); await advance(10200);
  assert.match(elements.placebar.innerHTML, /Preview failed/);
  await key('Enter'); await key(' ');
  assert.equal(rev, 0);
  preview = 'ready';
  await key('ArrowDown'); await key('Enter'); await key('PageDown'); await advance(200);
  assert.match(elements.placebar.innerHTML, /Click the floor/);
  await key('Enter', 'BUTTON'); // native focus, e.g. Cancel
  assert.equal(rev, 0);
  await key('Enter');
  assert.equal(rev, 1);
  assert.equal(calls.find(([m]) => m.endsWith('.place'))[1].rz, 15);
  assert.match(elements.tools.innerHTML, /Saved/);
  hangSave = true;
  await key('Enter'); await key('ArrowDown'); await key('Enter'); await advance(200);
  await key('Enter'); await key('Enter'); await click('done');
  assert.match(elements.tools.innerHTML, /Saving/);
  await advance(8100);
  assert.match(elements.block.innerHTML, /Save unconfirmed/);
  assert.equal(calls.filter(([m]) => m.endsWith('.done') || m.endsWith('.close')).length, 0);
  await click('retry'); await advance(200);
  assert.equal(calls.filter(([m]) => m.endsWith('.place')).length, 2, 'never retry a paid write');
  assert.match(elements.tools.innerHTML, /Ready/);
  await click('done');
  assert.deepEqual(calls.slice(-2).map(([m]) => m), ['online.furniture.done', 'online.furniture.close']);
  for (const [method, args] of calls) check(method, args);
}
exerciseHomes().then(exerciseStart).then(exerciseFurniture).then(() => console.log('home pages: passed')).catch(error => { console.error(error); process.exitCode = 1; });
