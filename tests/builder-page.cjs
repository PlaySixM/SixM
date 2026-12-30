// The house builder's page (online.builder/ui/builder) with the stand-in game of tests/builder_page: the real page code and its real
// handlers, no browser. Every call must fit what api.json declares and, except the local ones, one record of 4096 bytes.
'use strict';
const assert = require('node:assert/strict');
const { open, wait } = require('./builder_page/page.cjs');

const tests = [];
const test = (name, query, fn, change) => tests.push([name, query, fn, change]);
const build = async (t) => { await t.tap({ row: '0' }); await wait(250); assert.match(t.text(), /1 Plan 2 Walls/); };

test('a lot for sale: bought after a question, with Back first', 'at=free', async (t) => {
  assert.match(t.text(), /24 x 24 m For sale/);
  await t.key('Enter');
  assert.match(t.text(), /Buy Bay View for \$50,000\?/);
  await t.key('Enter');
  assert.equal(t.count('buy'), 0, 'the first answer is Back');
  await t.key('Enter'); await t.key('ArrowRight'); await t.key('Enter'); await wait(60);
  assert.equal(t.count('buy'), 1);
  assert.match(t.text(), /Build 24 x 24 m Nothing is built here yet/);
});
test('somebody else\'s lot offers nothing', 'at=taken', async (t) => {
  assert.match(t.text(), /Owned by Lucia/);
  await t.key('Enter'); await wait(40);
  assert.deepEqual(t.calls.map((c) => c[0]), ['session', 'close']);
});
test('too little money: the lot cannot be bought', 'at=free&cash=10&bank=20', async (t) => {
  assert.match(t.app.innerHTML, /class="row off"/);
  await t.tap({ row: '1' });
  assert.ok(!/Buy Bay View/.test(t.text()));
});
test('doors, friends and selling', 'at=built', async (t) => {
  await t.tap({ row: '1' }); await wait(40);
  assert.deepEqual(t.last('lock')[1], { mode: 'friends' });
  assert.match(t.text(), /You and friends/);
  await t.tap({ row: '2' }); await wait(60);
  assert.match(t.text(), /Raul Add Dre Add Back/);
  await t.tap({ row: '1' }); await wait(80);
  assert.match(t.text(), /Raul Remove Players here Dre Add/);
  await t.key('Escape'); await t.tap({ row: '3' });
  assert.match(t.text(), /cannot be undone/);
  await t.tap({ q: '1' }); await wait(80);
  assert.equal(t.count('sell'), 1);
  assert.match(t.text(), /For sale/);
});
test('a house from nothing: rooms, doors, colours, garden, saved and paid once', 'at=mine', async (t) => {
  await build(t);
  await t.key('Tab');
  await t.drag(1, 2, 4, 5); await t.drag(4, 2, 6, 5);
  assert.equal(t.P.analyse(t.doc())[0].rooms.length, 2);
  await t.tap({ do: 'save' });
  assert.equal(t.count('save'), 0, 'no door yet');
  assert.deepEqual(t.hint(), ['warn', 'Each room needs a door.']);
  assert.ok(t.sim.lit.length === 15, 'both rooms are lit: ' + t.sim.lit.length);
  await t.click(2.5, 2, 1.7); await t.click(4, 3.5, 1.7);
  assert.deepEqual(t.doc().levels[0].openings.map((o) => o.k).sort(), ['door.front', 'door.single']);
  assert.equal(t.sim.lit.length, 0);
  await t.card('Tall');
  await t.drag(1.5, 5, 3.5, 5, 1.7);
  assert.equal(t.doc().levels[0].openings.filter((o) => o.k === 'window.tall').length, 3, 'a row of windows');
  await t.tap({ step: '3' }); await t.card('Stone'); await t.card('Bathroom'); await t.click(5, 3.5);
  assert.equal(t.doc().outside, 'brick');
  assert.deepEqual(Array.from(t.P.finishes(t.doc(), t.P.analyse(t.doc()))[0], (f) => f.walls), ['cream', 'halftile']);
  await t.tap({ step: '4' }); await t.card('Awning');
  await t.tap({ step: '5' }); await t.card('Hedge'); await t.drag(0.5, 0, 3.5, 0, 0);
  assert.equal(t.doc().outside_items.length, 4);
  const pieces = t.P.pieces(t.doc());
  assert.ok(t.text().includes('$' + (pieces * 25).toLocaleString('en-US') + ' to pay'));
  await t.tap({ do: 'save' }); await wait(150);
  assert.equal(t.count('save'), 1);
  assert.equal(t.sim.srv.house.text, t.P.text(t.doc()));
  assert.equal(typeof t.last('save')[1].floor, 'number');
  assert.equal(t.sim.srv.cash + t.sim.srv.bank, 152200 - pieces * 25);
  assert.match(t.text(), /Saved You have/);
  await t.tap({ do: 'done' }); await wait(80);
  assert.equal(t.count('done'), 1);
  assert.equal(t.sim.closed, 1);
});
test('undo and redo, with the keys and the buttons', 'at=mine', async (t) => {
  await build(t); await t.key('2');
  await t.drag(1, 1, 3, 3); const one = t.P.text(t.doc());
  await t.drag(4, 1, 6, 3); const two = t.P.text(t.doc());
  await t.key('z', { ctrlKey: true }); await wait(60); assert.equal(t.P.text(t.doc()), one);
  await t.key('y', { ctrlKey: true }); await wait(60); assert.equal(t.P.text(t.doc()), two);
  await t.tap({ do: 'undo' }); await t.tap({ do: 'undo' }); await wait(60);
  assert.equal(t.P.pieces(t.doc()), 0);
});
test('nothing leaves the lot, stands on closed ground or starts outside a room', 'at=mine&steep=1', async (t) => {
  await build(t);
  await t.card('T-shaped'); await t.at(0, 0);
  assert.equal(t.sim.ghost.kind, 'plan');
  await t.click(6, 6);
  assert.deepEqual(t.hint(), ['bad', 'You cannot build here']);
  await t.key('Escape'); await t.key('2');
  await t.drag(5, 5, 8, 8);
  assert.equal(t.P.pieces(t.doc()), 0);
  await t.card('Stairs'); await t.click(3.5, 3.5);
  assert.deepEqual(t.hint(), ['bad', 'Start inside a room']);
});
test('a ready-made plan: placed, turned, kept in a slot, shared and loaded again', 'at=mine', async (t) => {
  await build(t);
  await t.card('Three rooms'); await t.key('r'); await t.click(4, 4);
  const text = t.P.text(t.doc());
  const box = t.P.bounds(t.doc());
  assert.deepEqual([box[2] - box[0], box[3] - box[1]], [4, 5], 'turned: 4 wide, 5 deep');
  await t.card('Empty', 0); await t.choose('Save here');
  assert.match(t.text(), /3 rooms/);
  await t.card('Get code'); await wait(80);
  assert.match(t.text(), /K7QF-M2XA/);
  await t.choose('Close');
  await t.card('Empty lot'); await wait(60);
  assert.equal(t.P.pieces(t.doc()), 0);
  await t.card('Use code'); t.input.value = 'nope'; await t.choose('Load');
  assert.match(t.text(), /No drawing has this code/);
  t.input.value = 'k7qfm2xa'; await t.choose('Load'); await t.click(4, 4);
  assert.equal(t.P.text(t.doc()), text);
});
test('a second floor: stairs bring it, the levels switch, its stairs stay below', 'at=built&plan=three', async (t) => {
  await build(t); await t.key('2'); await t.card('Stairs');
  await t.drag(2.5, 5.5, 3.6, 5.5);
  assert.equal(t.doc().levels.length, 2, t.hint()[1]);
  await t.tap({ do: 'l1' }); await wait(60);
  assert.equal(t.sim.level, 1);
  assert.match(t.app.innerHTML, /disabled>(?:(?!<button).)*<span>Porch/);
  await t.tap({ do: 'view' }); await t.tap({ do: 'roof' }); await wait(60);
  assert.ok(t.sim.plan && t.sim.roof);
});
test('leaving with changes asks; the server may end it at any time', 'at=built', async (t) => {
  await build(t); await t.key('5'); await t.card('Off', 1);
  await t.key('Escape');
  assert.match(t.text(), /Not saved/);
  await t.key('Enter');
  assert.ok(!/Not saved/.test(t.text()) && t.count('done') === 0, 'the first answer keeps building');
  t.sim.emit('closed', { text: 'You left your lot' }); await wait(80);
  assert.match(t.text(), /You left your lot/);
  assert.match(t.text(), /Doors open for/);
});
test('a refused save says why, keeps the drawing and can be tried again', 'at=mine', async (t) => {
  await build(t); await t.card('One room'); await t.click(4, 4);
  await t.tap({ do: 'save' }); await wait(120);
  assert.deepEqual(t.hint(), ['bad', 'The lot is busy']);
  assert.ok(t.P.pieces(t.doc()) > 0);
  await t.tap({ do: 'save' }); await wait(120);
  assert.ok(t.sim.srv.house);
}, (() => { let n = 0; return (m) => (m === 'save' && !n++ ? Object.assign(new Error('the lot is busy'), { code: 'busy' }) : null); })());
test('when the game does not answer, the page says so and nothing is drawn', 'at=mine', async (t) => {
  await build(t); await t.key('2');
  t.sim.srv.edit = false;
  await t.drag(1, 1, 4, 4);
  assert.equal(t.P.pieces(t.doc()), 0);
  await wait(5200);
  assert.deepEqual(t.hint(), ['warn', 'Waiting for the game']);
});
test('names from the server are text, never page code', 'at=mine', async (t) => {
  t.sim.srv.friends.push({ id: 'x', name: '<img src=x onerror=1>' });
  await t.tap({ row: '2' }); await wait(60); await t.tap({ row: '2' }); await wait(80);
  assert.ok(!/<img/.test(t.app.innerHTML)); assert.match(t.app.innerHTML, /&lt;img/);
});

(async () => {
  let bad = 0;
  await Promise.all(tests.map(async ([name, query, fn, change]) => {
    let t;
    try { t = await open(query, change); await fn(t); t.end(); } catch (e) { bad++; console.log('FAIL ' + name + '\n' + e.stack + (t ? '\n  page: ' + t.text().slice(0, 400) : '')); }
  }));
  console.log((tests.length - bad) + ' of ' + tests.length + ' house builder page checks passed');
  process.exit(bad ? 1 : 0);
})();
