// Loads the house builder's real page code (online.builder/ui/builder) without a browser: a small stand-in for the document, sim.js as
// the game, and mouse, keys and cards aimed in cells of the lot. Used by builder-page.cjs and builder-e2e.cjs.
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const ui = path.join(__dirname, '../../server/examples/online.builder/ui/builder');
const read = (dir, name) => fs.readFileSync(path.join(dir, name), 'utf8');
const { methods } = JSON.parse(read(ui, 'api.json'));
const LOCAL = { 'online.builder.pointer': 1, 'online.builder.close': 1 };
const wait = (ms) => new Promise((r) => setTimeout(r, ms));

const matches = (schema, value, at) => {
  const types = [].concat(schema.type || []), is = { integer: Number.isInteger(value), number: typeof value === 'number', string: typeof value === 'string', boolean: typeof value === 'boolean', array: Array.isArray(value), object: !!value && typeof value === 'object' && !Array.isArray(value), null: value === null };
  if (types.length) assert.ok(types.some((t) => is[t]), at + ': ' + JSON.stringify(value));
  if (schema.enum) assert.ok(schema.enum.includes(value), at + ': ' + value);
  if (schema.maxLength !== undefined && typeof value === 'string') assert.ok(value.length <= schema.maxLength, at + ' is too long: ' + value.length);
  if (schema.minimum !== undefined) assert.ok(value >= schema.minimum, at);
  if (schema.maximum !== undefined) assert.ok(value <= schema.maximum, at);
  if (is.object && schema.properties) {
    for (const k of schema.required || []) assert.ok(k in value, at + ' needs ' + k);
    for (const k in value) { if (!schema.properties[k]) { assert.notEqual(schema.additionalProperties, false, at + '.' + k + ' is not declared'); continue; } matches(schema.properties[k], value[k], at + '.' + k); }
  }
  if (is.array && schema.items) value.forEach((v, i) => matches(schema.items, v, at + '[' + i + ']'));
};

// change(method, params) may return an error to throw; server(method, params) answers the calls that are not the game's own instead of sim.js.
async function open(query, change, server) {
  const on = { app: {}, document: {}, window: {} }, listen = (who) => (type, fn) => { (on[who][type] = on[who][type] || []).push(fn); };
  const input = { value: '', focus() {} };
  const app = { innerHTML: '', className: '', focus() {}, addEventListener: listen('app'), querySelector: (q) => (q === '.ask input' && /<input/.test(app.innerHTML) ? input : null), querySelectorAll: () => [] };
  const ctx = new Proxy({}, { get: () => () => {}, set: () => true });
  const document = { getElementById: () => app, addEventListener: listen('document'), activeElement: null, documentElement: {}, body: { prepend() {}, style: {} }, createElement: () => ({ style: {}, getContext: () => ctx }) };
  const box = { document, location: { search: '?' + query }, innerWidth: 1920, innerHeight: 1080, URLSearchParams, performance, console, setTimeout, clearTimeout, setInterval, clearInterval, addEventListener: listen('window'), Date, Math };
  box.window = box.self = box;
  vm.createContext(box);
  const timers = []; box.setInterval = (...a) => { const t = setInterval(...a); timers.push(t); return t; };
  for (const [dir, name] of [[__dirname, 'sim.js'], [ui, 'plan.js'], [ui, 'cards.js']]) vm.runInContext(read(dir, name), box, { filename: name });
  const calls = [], request = box.msix.request, wrong = [];
  box.msix.request = async (name, params) => {
    const plain = JSON.parse(JSON.stringify(params));
    try {
      const m = methods[name];
      assert.ok(m, 'api.json declares ' + name);
      assert.equal(m.permission, 'app.call:' + name);
      if (m.params) matches(m.params, plain, name); else assert.deepEqual(plain, {}, name);
      if (!LOCAL[name]) assert.ok(JSON.stringify({ id: 1e9, method: name, params: plain }).length <= 4096, name + ' fits one record');
    } catch (e) { wrong.push(e); }
    if (name !== 'online.builder.pointer') calls.push([name.slice(15), plain]);
    if (change) { const r = change(name.slice(15), plain); if (r) throw r; }
    return server && !LOCAL[name] ? server(name, plain) : request(name, params);
  };
  vm.runInContext(read(ui, 'builder.js'), box, { filename: 'builder.js' });
  const fire = (who, type, e) => { for (const fn of on[who][type] || []) fn(Object.assign({ target: app, preventDefault() {}, button: 0, movementX: 0, movementY: 0 }, e)); };
  const T = {
    box, calls, app, input, sim: box.sim, P: box.HousePlan,
    text: () => app.innerHTML.replace(/<svg.*?<\/svg>/g, '').replace(/<[^>]*>/g, ' ').replace(/&#39;/g, "'").replace(/\s+/g, ' ').trim(),
    hint: () => (/<div class="hint ([^"]*)">([^<]*)/.exec(app.innerHTML) || []).slice(1),
    async at(x, y, z) { const [px, py] = box.sim.screen(x, y, z); fire('document', 'mousemove', { clientX: px, clientY: py }); await wait(110); },
    async down(x, y, z) { await T.at(x, y, z); fire('app', 'mousedown', {}); await wait(110); }, async up() { fire('document', 'mouseup', {}); await wait(130); },
    async click(x, y, z) { await T.down(x, y, z); await T.up(); },
    async drag(x1, y1, x2, y2, z) { await T.down(x1, y1, z); await T.at(x2, y2, z); await T.up(); },
    async key(key, more) { fire('document', 'keydown', Object.assign({ key, target: app }, more)); fire('document', 'keyup', { key }); await wait(40); },
    async tap(dataset) { fire('app', 'click', { target: { closest: () => ({ dataset }) } }); await wait(60); },
    async card(label, nth) { const all = [...app.innerHTML.matchAll(/data-card="(\d+)"([^>]*)>.*?<span>([^<]*)<\/span>/g)].filter((m) => m[3] === label), m = all[nth || 0]; assert.ok(m, 'a card ' + label); assert.ok(!/disabled/.test(m[2]), label + ' can be used'); await T.tap({ card: m[1] }); },
    async choose(label) { const m = [...app.innerHTML.matchAll(/data-ask="(\d+)">([^<]*)/g)].find((q) => q[2] === label); assert.ok(m, 'an answer ' + label); await T.tap({ ask: m[1] }); await wait(60); },
    doc: () => JSON.parse(JSON.stringify(box.sim.doc)),  // an own copy: the page's lists are of another realm
    count: (name) => calls.filter((c) => c[0] === name).length, last: (name) => calls.filter((c) => c[0] === name).at(-1),
    end() { timers.forEach(clearInterval); if (wrong.length) throw wrong[0]; },
  };
  await wait(60);
  return T;
}

module.exports = { open, wait };
