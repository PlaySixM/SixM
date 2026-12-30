// The Texts page (online.messages): what each key and click sends, against the arguments its api.json declares, and that
// a server's or a player's words are never markup.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const dir = path.join(__dirname, '../server/examples/online.messages/ui/messages');
const { methods } = JSON.parse(fs.readFileSync(path.join(dir, 'api.json'), 'utf8'));

function check(method, args) {
  const params = methods[method]?.params;
  assert.ok(methods[method], method + ' is declared');
  if (!params) return assert.deepEqual(Object.keys(args), [], method + ' takes no parameters');
  assert.deepEqual(Object.keys(args).sort(), [...params.required].sort(), method);
  for (const [key, value] of Object.entries(args)) {
    if (params.properties[key].type === 'integer') assert.ok(Number.isInteger(value) && value >= 1 && value <= (params.properties[key].maximum ?? 1e9), key);
    else assert.equal(typeof value, params.properties[key].type, key);
  }
}

(async () => {
  const calls = [], pageEvents = {}, documentEvents = {}, serverEvents = {};
  let answered = 0, fail = null;
  const app = { innerHTML: '', focus() {}, querySelector() { return { scrollIntoView() {} }; }, addEventListener(t, cb) { pageEvents[t] = cb; } };
  const at = 1700000000;
  const thread = () => ({ key: 't1', from: 'Dex', texts: [
    { n: 1, text: 'Old one', at, choices: ['Yes'], open: false },
    { n: 2, text: 'Want in? <img src=x onerror=alert(1)>', at, choices: ['Yes', '<b>No</b>', 'Later'], open: !answered, answer: answered || undefined, place: true },
  ] });
  const msix = {
    on(name, cb) { serverEvents[name] = cb; },
    async request(method, args) {
      calls.push([method, JSON.parse(JSON.stringify(args))]);
      if (fail) throw fail;
      if (method.endsWith('.list')) return { threads: [{ key: 't1', from: 'Dex', at, last: 'Want in?', waiting: true }], words: { title: 'Texts', empty: 'None', expired: 'Too late' } };
      if (method.endsWith('.answer')) answered = args.choice;
      return thread();
    },
  };
  vm.runInNewContext(fs.readFileSync(path.join(dir, 'messages.js'), 'utf8'), {
    msix, window: { msix, addEventListener() {} }, document: { getElementById: () => app, addEventListener(t, cb) { documentEvents[t] = cb; } },
  });
  const flush = async () => { for (let i = 0; i < 4; ++i) await new Promise((r) => setImmediate(r)); };
  const key = async (k, repeat = false) => { documentEvents.keydown({ key: k, repeat, preventDefault() {} }); await flush(); };
  const click = async (dataset) => { pageEvents.click({ target: { closest: () => ({ dataset }) } }); await flush(); };
  const sent = (name) => calls.filter(([m]) => m === 'online.messages.' + name).map(([, a]) => a);

  await flush();
  assert.match(app.innerHTML, /Dex/);
  await key('Enter');
  assert.deepEqual(sent('open'), [{ thread: 't1' }]);
  assert.match(app.innerHTML, /Too late/);  // a text whose time to answer is over offers nothing
  assert.doesNotMatch(app.innerHTML, /<img|<b>No/);  // words, never markup
  await key('Enter', true);  // the held key that opened the thread answers nothing
  assert.deepEqual(sent('answer'), []);
  await key('ArrowDown');
  await key('Enter');
  assert.deepEqual(sent('answer'), [{ thread: 't1', n: 2, choice: 2 }]);
  await key('Enter');  // the replies are gone: what is left is the route
  assert.deepEqual([sent('answer').length, sent('route')], [1, [{ thread: 't1', n: 2 }]]);
  fail = { message: 'That text is too old' };
  await click({ act: '0' });
  assert.match(app.innerHTML, /That text is too old/);
  fail = null;
  await key('Backspace');
  const before = sent('list').length;
  serverEvents['online.messages.changed']({ thread: 't1' });
  await flush();
  assert.equal(sent('list').length, before + 1);
  for (const [method, args] of calls) check(method, args);
  console.log('messages page passed');
})().catch((e) => { console.error(e); process.exit(1); });
