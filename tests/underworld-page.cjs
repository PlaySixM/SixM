// The Street page (online.underworld): every call it makes is declared in api.json, and it is usable with the keys a
// controller sends (arrows, Enter, Tab, Page keys) in every state the server can answer. No browser, no window.
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const dir = path.resolve(__dirname, '../server/examples/online.underworld/ui/underworld');
const read = (file) => fs.readFileSync(path.join(dir, file), 'utf8');
const api = JSON.parse(read('api.json')).methods;
const manifest = JSON.parse(read('manifest.json'));

assert.equal(manifest.sixm.hotkey, 'F3', 'F10 is the emulator\'s own menu');
assert.equal(manifest.sixm.kind, 'fullscreen', 'sizes follow the window, not a box');
const css = read('menu.css');
assert.ok(!/gradient|box-shadow|border-radius/.test(css), 'square and flat');
assert.match(css, /\.menu \{[^}]*width: 24rem[^}]*max-height: 62vh/, 'a quarter of the screen, the minimap stays free');
assert.ok(!/\bF\d{1,2}\b|\bRB\b|\bLB\b|D-pad/.test(read('street.js').replace(/^\s*\/\/.*$/gm, '')), 'no text names a key');
const html = read('index.html');
assert.ok(!/<script(?![^>]*\bsrc=)/i.test(html) && !/\son\w+=/i.test(html), 'no inline scripts');

function check(method, params) {
  const m = api[method];
  assert.ok(m, method + ' is declared');
  assert.equal(m.permission, 'app.call:' + method);
  if (!m.params) return assert.equal(Object.keys(params).length, 0, method + ' takes nothing');
  for (const k of m.params.required) assert.ok(k in params, method + ' needs ' + k);
  for (const [k, v] of Object.entries(params)) {
    const p = m.params.properties[k];
    assert.ok(p, method + ' knows ' + k);
    if (p.type === 'integer') assert.ok(Number.isInteger(v) && v >= p.minimum && v <= p.maximum, k + ' = ' + v);
    else assert.ok(typeof v === 'string' && v.length >= p.minLength && v.length <= p.maxLength, k + ' = ' + v);
  }
}

const goods = (over) => ['palm', 'static', 'coral'].map((id, i) => ({ id, name: ['Palm', 'Static', 'Coral'][i], have: 0, stash: 0, ...over }));
const base = { cash: 5000, carried: 0, carry: 40, loot: 0, jewels: false, fence: true, stars: 0, street: true, drugs: true, home: false,
  stash_units: 120, next_s: 600, legal: false, goods: goods(), cars: [{ name: 'Any sports', dollars: 1920 }, { name: 'Banshee', dollars: 3200, done: true }],
  cars_next_s: 900, cars_wait_s: 0 };

async function open(state, opts = {}) {
  const calls = [], app = { innerHTML: '', focus() {}, addEventListener(type, cb) { app['on' + type] = cb; } }, events = {};
  const clock = { now: 1e12, tick: null, later: [] };
  let answer = opts.answer || (() => ({ ...state, text: '~g~Done~s~' }));
  const page = { calls, state, closed: 0 };
  const msix = { ui: { async close() { page.closed++; } }, async request(method, params) {
    const plainParams = JSON.parse(JSON.stringify(params));
    check(method, plainParams);
    calls.push([method.replace('online.underworld.', ''), plainParams]);
    if (method.endsWith('.state')) return page.state;
    if (method.endsWith('.places')) return { places: opts.places || [] };
    if (method.endsWith('.legal')) return { opened: 'city' };
    return answer(plainParams);
  } };
  const window = { msix, addEventListener(type, cb) { events[type] = cb; } };
  const document = { getElementById: () => app, addEventListener(type, cb) { events[type] = cb; } };
  vm.runInNewContext(read('street.js'), { msix, window, document, Date: { now: () => clock.now }, setInterval(cb) { clock.tick = cb; }, setTimeout(cb) { clock.later.push(cb); } });
  const settle = async () => { for (let i = 0; i < 8; ++i) await new Promise((r) => setImmediate(r)); };
  await settle();
  const strip = (h) => h.replace(/<[^>]*>/g, ' ').replace(/&#\d+;/g, '').replace(/\s+/g, ' ').trim();
  return Object.assign(page, {
    text: () => strip(app.innerHTML),
    html: () => app.innerHTML,
    title: () => strip((app.innerHTML.match(/<b>(.*?)<\/b>/) || ['', ''])[1]),
    tabs: () => [...app.innerHTML.matchAll(/data-tab="(\w+)"/g)].map((m) => m[1]),
    rows: () => app.innerHTML.split('data-row="').slice(1).map((h) => strip(h.slice(h.indexOf('>') + 1).split('</div></div>')[0].split('<div class="row')[0].split('<div class="msg')[0])),
    selected() { const i = app.innerHTML.split('data-row="').findIndex((h) => /<div class="row sel[^>]*$/.test(h)); return i < 0 ? '' : page.rows()[i]; },
    async key(key, shiftKey) { let used = false; events.keydown({ key, shiftKey, preventDefault() { used = true; } }); await settle(); return used; },
    async click(row) { app.onclick({ target: { closest: () => ({ dataset: { row: String(row) } }) } }); await settle(); },
    async pass(seconds) { for (let i = 0; i < seconds; i++) { clock.now += 1000; clock.tick(); await settle(); } },
    async later() { for (const cb of clock.later.splice(0)) cb(); await settle(); },
    async event(name) { events[name](); await settle(); },
    acts: () => calls.filter(([m]) => m === 'act').map(([, p]) => p),
  });
}

(async () => {
  // From the supplier's prompt: only this deal. The amount with left/right, the total on the row, buy with Enter.
  const supplier = { ...base, deal: true, place: { id: 'sup', kind: 'supplier', name: 'Beach Lockup' }, goods: goods({ price: 60 }) };
  let p = await open(supplier);
  assert.equal(p.title(), 'Beach Lockup');
  assert.deepEqual(p.tabs(), [], 'no lists in the panel of a deal');
  assert.match(p.selected(), /^Buy 40 Palm \$2,400 \$60 each$/);
  await p.key('ArrowRight');
  assert.match(p.selected(), /^Buy 1 Palm \$60/, 'past the most it starts at one');
  await p.key('ArrowLeft'); await p.key('PageUp');
  assert.match(p.selected(), /^Buy 30 Palm \$1,800/);
  await p.key('Enter');
  assert.deepEqual(p.acts(), [{ act: 'buy', good: 'palm', n: 30 }]);
  assert.match(p.text(), /Done/);
  assert.ok(!p.html().includes('~'), 'no colour codes on the screen');
  await p.later();
  assert.equal(p.closed, 0, 'there is room for more');
  // The deal that fills the bag closes the panel, after its answer was seen.
  p = await open(supplier, { answer: () => ({ ...supplier, deal: undefined, carried: 40, done: true, text: 'Bought' }) });
  await p.key('Enter');
  assert.equal(p.closed, 0); assert.match(p.text(), /Bought/);
  await p.later();
  assert.equal(p.closed, 1);
  // Walking away closes it too.
  p = await open(supplier);
  p.state = { ...base };
  await p.pass(6);
  assert.equal(p.closed, 1);

  // Not enough money for one: nothing to press, and it says why.
  p = await open({ ...supplier, cash: 10 });
  await p.key('Enter');
  assert.equal(p.acts().length, 0);
  assert.match(p.text(), /not enough cash/);

  // A dealer: everything in one press, or one good; haggle once.
  const held = goods({ price: 80, all: 780, have: 10 });
  const dealer = { id: 'd', kind: 'dealer', name: 'D', total: 2300, count: 30 };
  p = await open({ ...base, deal: true, carried: 30, place: dealer, goods: held });
  assert.match(p.selected(), /^Sell everything \$2,300 30 units/);
  await p.key('Enter'); await p.key('ArrowDown');
  assert.match(p.selected(), /^Sell 10 Palm \$780 \$80 each/);
  await p.key('ArrowDown'); await p.key('ArrowDown'); await p.key('ArrowDown'); await p.key('Enter');
  assert.deepEqual(p.acts(), [{ act: 'sell_all' }, { act: 'haggle' }]);
  p = await open({ ...base, carried: 30, place: { ...dealer, haggled: true }, goods: held });
  assert.ok(!/Haggle/.test(p.text()));
  p = await open({ ...base, place: { ...dealer, closed: true } });
  assert.match(p.text(), /does not deal with you now/);

  // An offer in the street, for a game without prompts: deal, ask for more (once), no.
  const offer = { name: 'Palm', n: 2, dollars: 170, haggled: false, left_s: 19 };
  p = await open({ ...base, carried: 10, goods: held, offer });
  assert.match(p.selected(), /^Sell 2 Palm \$170/);
  await p.key('ArrowDown'); await p.key('Enter'); await p.key('ArrowUp'); await p.key('Enter');
  assert.deepEqual(p.acts().map((a) => a.act), ['offer_haggle', 'offer_yes']);
  p = await open({ ...base, carried: 10, goods: held, offer: { ...offer, haggled: true } });
  assert.ok(!/Ask for more/.test(p.text()));

  // Home: put away and take, only what fits.
  p = await open({ ...base, home: true, street: false, carried: 10, goods: goods({ have: 10, stash: 50 }) });
  await p.key('Enter'); await p.key('ArrowDown'); await p.key('Enter');
  assert.deepEqual(p.acts(), [{ act: 'stash', good: 'palm', n: 10 }, { act: 'unstash', good: 'palm', n: 30 }]);

  // The pawn shop.
  p = await open({ ...base, loot: 5000, jewels: true, place: { id: 'f', kind: 'fence', name: 'Pawn City', rate: 104 } });
  assert.match(p.selected(), /^Sell jewellery \$5,200/);
  await p.key('Enter');
  assert.deepEqual(p.acts(), [{ act: 'fence' }]);

  // Opened with its key: the nearest places first, one price each, a route with Enter; the switches come last.
  const places = Array.from({ length: 19 }, (_, i) => ({ id: 'p' + i, kind: ['supplier', 'dealer', 'fence', 'yard'][i % 4], name: 'Place ' + i, m: 2000 - i * 100,
    hint: i % 4 < 2 ? 'Palm $60' : undefined, best: i === 17 || undefined }));
  p = await open({ ...base, legal: true }, { places });
  assert.equal(p.title(), 'Street');
  assert.deepEqual(p.tabs(), ['places', 'cars']);
  assert.equal(p.rows().length, 6, 'a short list');
  assert.match(p.selected(), /^Place 18 Sell jewellery, 200 m$/, 'the nearest first');
  assert.match(p.rows()[1], /^Place 17 Palm \$60 Sell goods, 300 m, pays best$/);
  await p.key('ArrowUp'); await p.key('Enter');
  assert.ok(p.calls.some(([m]) => m === 'legal'), 'up from the first row is the last one');
  await p.key('ArrowUp'); await p.key('Enter'); await p.key('ArrowUp');
  assert.match(p.selected(), /^Place 0 Palm \$60 Buy goods, 2\.0 km/, 'the last place is reachable');
  await p.key('Enter');
  assert.deepEqual(p.acts(), [{ act: 'jewels' }, { act: 'route', place: 'p0' }]);
  assert.ok(await p.key('Tab'));
  assert.match(p.text(), /Any sports \$1,920.*Banshee Delivered/);
  await p.key('Tab', true);
  assert.match(p.text(), /Place 18/);
  assert.equal(await p.key('Escape'), false, 'Esc is the game\'s');

  // The clocks run while it is shown, prices come again when they reach zero, and nothing is asked while it is hidden.
  p = await open({ ...base, next_s: 63 }, { places });
  assert.match(p.text(), /New prices in 1:03/);
  await p.pass(3);
  assert.match(p.text(), /New prices in 1:00/);
  const asked = p.calls.length;
  await p.pass(3);
  assert.ok(p.calls.length > asked, 'fresh prices every few seconds');
  await p.event('blur');
  const hidden = p.calls.length;
  await p.pass(30);
  assert.equal(p.calls.length, hidden);
  p.state = supplier;
  await p.event('focus');
  assert.equal(p.title(), 'Beach Lockup', 'shown again at a person: his deal');

  // A yard: the car the player sits in, a car nobody wants, a wait that counts down.
  const yard = { ...base, place: { id: 'y', kind: 'yard', name: "Victor's" } };
  p = await open({ ...yard, car: { name: 'Banshee', condition: 88, dollars: 2816 } });
  assert.match(p.selected(), /^Sell Banshee \$2,816 Condition 88%/);
  await p.key('Enter');
  assert.deepEqual(p.acts(), [{ act: 'car' }]);
  p = await open({ ...yard, car: { name: 'Bus', condition: 100 } });
  await p.key('Enter');
  assert.equal(p.acts().length, 0);
  p = await open({ ...yard, cars_wait_s: 125, car: { name: 'Banshee', condition: 88, dollars: 2816 } });
  assert.match(p.text(), /Next car in 2:05/);

  // Lists that come back empty ({} from Lua), a refusal, a double press, names with markup.
  p = await open({ ...base, cars: {}, goods: goods({ price: 60, name: '<b>x</b>' }), place: { id: 's', kind: 'supplier', name: '<img src=x>' } },
    { answer: () => Promise.reject({ code: 'unavailable', message: 'unavailable: ~r~Lose the police first~s~' }) });
  assert.ok(!/<img|<b>x/.test(p.html()));
  await Promise.all([p.key('Enter'), p.key('Enter')]);
  assert.equal(p.acts().length, 1, 'one press, one deal');
  assert.match(p.text(), /Lose the police first/);
  p = await open(base, { places: {} });
  assert.match(p.text(), /Jewellery robberies pay Cash/);

  // 12-24: E opened a deal and did not close it. The press that opened it, still held, does not count.
  p = await open(supplier);
  await p.key('e');
  assert.equal(p.closed, 0, 'still held from opening it');
  await p.pass(1);
  await p.key('e');
  assert.equal(p.closed, 1);
  p = await open({ ...base }, { places: [] });
  await p.pass(1);
  await p.key('e');
  assert.equal(p.closed, 0, 'the list has its own key');

  // Selling in the street is switched on and off here, for who carries something.
  p = await open({ ...base, carried: 2, people: true, corner: false }, { places: [] });
  const sell = p.rows().findIndex((r) => /^Sell to people Off/.test(r));
  assert.ok(sell >= 0, p.rows().join(' | '));
  await p.click(sell);
  assert.deepEqual(p.acts(), [{ act: 'corner' }]);
  p = await open({ ...base, people: true }, { places: [] });
  assert.ok(!/Sell to people/.test(p.text()), 'nothing to sell');
  console.log('underworld page ok');
})().catch((e) => { console.error(e); process.exit(1); });
