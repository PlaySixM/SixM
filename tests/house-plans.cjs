// SixM Builder's house document (server/examples/online.builder/ui/builder/plan.js), without a page:
//   node tests/house-plans.cjs            the editing rules, and every shared fixture of tests/data/house_plans
//   node tests/house-plans.cjs --write    fills in what the fixtures expect (read the difference before committing it) and the
//                                         copy the Lua tests read (online.builder/fixtures.lua)
// A fixture: {name, w, h, doc} -> {text (canonical), pieces, rooms: [per level [{x, y, cells}]], issues}, or {name, refused: true}.
// The game's generator (shared/house_plan.hpp) and the server (plan.lua) are held to the same files.
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs'), path = require('node:path');
const root = path.join(__dirname, '..'), dir = path.join(__dirname, 'data/house_plans');
const builder = path.join(root, 'server/examples/online.builder');
const P = require(path.join(builder, 'ui/builder/plan.js'));
const lua = path.join(builder, 'fixtures.lua');

const read = () => fs.readdirSync(dir).filter((f) => f.endsWith('.json')).sort().map((f) => ({ f, c: JSON.parse(fs.readFileSync(path.join(dir, f), 'utf8')) }));
function expected(c) {
  if (P.shape(c.doc)) return { refused: true };
  const doc = P.clean(c.doc), A = P.analyse(doc);
  return { text: P.text(doc), pieces: P.pieces(doc), rooms: A.map((L) => L.rooms.map((r) => ({ x: r.x, y: r.y, cells: r.cells.length }))), issues: P.issues(doc, c.w, c.h) };
}
// The same as a Lua table; the documents stay JSON text, which plan.lua reads itself.
const long = (t) => '[==[' + t + ']==]';
const luaOf = (v) => Array.isArray(v) ? '{' + v.map(luaOf).join(',') + '}' : v && typeof v === 'object' ? '{' + Object.keys(v).map((k) => k + '=' + luaOf(v[k])).join(',') + '}' : typeof v === 'string' ? long(v) : String(v);
const luaText = (list) => '-- Written by tests/house-plans.cjs --write from tests/data/house_plans: do not edit.\nreturn {\n' +
  list.map((x) => '  ' + luaOf({ ...x.c, doc: JSON.stringify(x.c.doc) })).join(',\n') + '\n}\n';
if (process.argv.includes('--write')) {
  const list = read();
  for (const x of list) {
    const { name, w, h, doc } = x.c;
    x.c = { name, w, h, doc, ...expected(x.c) };
    fs.writeFileSync(path.join(dir, x.f), JSON.stringify(x.c, null, 1).replace(/\n\s+(?=[-\d"\]}][^\n]{0,24}(\n|$))/g, ' ') + '\n');
  }
  fs.writeFileSync(lua, luaText(read()));
  console.log(list.length + ' fixtures written');
}

let n = 0;
const test = (name, fn) => { try { fn(); n++; } catch (e) { console.error('FAIL ' + name); throw e; } };
const codes = (doc, w = 16, h = 16) => P.issues(doc, w, h).map((i) => i.code);
const E = (x, y, d) => ({ x, y, d });
const box = (x = 0, y = 0, w = 5, h = 5) => P.drawRoom(P.empty(), 0, x, y, x + w, y + h);

const fixtures = read();
for (const { f, c } of fixtures) test(f, () => {
  const { name, w, h, doc, ...want } = c;
  assert.deepEqual(expected(c), want);
  if (!want.refused) assert.equal(P.text(P.parse(want.text)), want.text, 'the canonical text reads back as itself');
});
test('the Lua copy is current', () => assert.equal(fs.readFileSync(lua, 'utf8').replace(/\r/g, ''), luaText(fixtures)));

test('a room: four walls, one room, any two corners', () => {
  const a = box(1, 2, 3, 4), b = P.drawRoom(P.empty(), 0, 4, 6, 1, 2);
  assert.ok(P.same(a, b));
  assert.deepEqual(a.levels[0].walls, [[1, 2, 1, 6], [1, 2, 4, 2], [1, 6, 4, 6], [4, 2, 4, 6]]);
  assert.equal(P.analyse(a)[0].rooms[0].cells.length, 12);
  assert.deepEqual(codes(a), ['no_way_in', 'room_no_door']);
  assert.ok(P.same(P.drawRoom(a, 0, 3, 3, 3, 5), a), 'no width: nothing');
});
test('a wall splits a room and both halves keep its finish; taking it down joins them', () => {
  const a = P.finish(box(), 0, 2, 2, { walls: 'sage', floor: 'carpet' });
  const b = P.drawWall(a, 0, 2, 0, 2, 5);
  assert.equal(P.analyse(b)[0].rooms.length, 2);
  assert.deepEqual(b.levels[0].rooms.map((r) => [r.x, r.y, r.walls, r.floor]), [[0, 0, 'sage', 'carpet'], [2, 0, 'sage', 'carpet']]);
  const c = P.erase(b, 0, { edges: [[2, 1, 'v']] });
  assert.equal(P.analyse(c)[0].rooms.length, 1);
  assert.equal(c.levels[0].rooms.length, 1);
  assert.deepEqual(P.drawWall(a, 0, 0, 0, 3, 3), a, 'walls run along the grid only');
});
test('a wall that closes nothing makes no room', () => {
  const a = P.drawWall(P.empty(), 0, 0, 0, 5, 0);
  assert.equal(P.analyse(a)[0].rooms.length, 0);
  assert.equal(P.pieces(a), 5 * (P.COST.wallOut + P.COST.base));
});
test('a new room takes the finish of nothing but its own cells', () => {
  const a = P.finish(box(0, 0, 3, 3), 0, 0, 0, { floor: 'walnut' }), b = P.drawRoom(a, 0, 3, 0, 6, 3);
  assert.deepEqual(b.levels[0].rooms, [{ x: 0, y: 0, walls: 'cream', floor: 'walnut' }]);
});
test('doors: a click hangs it, again the other side, again gone; double doors have one side', () => {
  let d = box();
  const at = () => d.levels[0].openings;
  d = P.opening(d, 0, E(2, 0, 'h'), 'suitable');
  assert.deepEqual(at(), [{ x: 2, y: 0, d: 'h', k: 'door.front', flip: 0 }]);
  assert.deepEqual(codes(d), []);
  d = P.opening(d, 0, E(2, 0, 'h'), 'suitable'); assert.equal(at()[0].flip, 1);
  d = P.opening(d, 0, E(2, 0, 'h'), 'suitable'); assert.equal(at().length, 0);
  d = P.opening(d, 0, E(2, 0, 'h'), 'door.double');
  d = P.opening(d, 0, E(2, 0, 'h'), 'door.french'); assert.equal(at()[0].k, 'door.french', 'another kind replaces it');
  d = P.opening(d, 0, E(2, 0, 'h'), 'door.french'); assert.equal(at().length, 0);
  assert.ok(P.same(P.opening(d, 0, E(2, 2, 'h'), 'door.front'), d), 'no wall, no door');
  const two = P.drawWall(d, 0, 0, 2, 5, 2);
  assert.equal(P.suitable(two, 0, E(1, 2, 'h')), 'door.single');
});
test('windows: a drag fills the line, skips doors, stops at the end of the wall', () => {
  let d = P.opening(box(), 0, E(2, 0, 'h'), 'door.front');
  d = P.windows(d, 0, P.along(E(4, 0, 'h'), E(0, 0, 'h')), 'window.tall');
  assert.deepEqual(d.levels[0].openings.map((o) => o.k), ['window.tall', 'window.tall', 'door.front', 'window.tall', 'window.tall']);
  assert.equal(P.along(E(0, 0, 'h'), E(3, 1, 'h')).length, 1, 'a drag that leaves the line keeps its first wall');
  assert.equal(P.along(E(2, 2, 'v'), E(2, 2, 'v')).length, 1);
  assert.equal(P.opening(d, 0, E(0, 0, 'h'), '').levels[0].openings.length, 4, 'the eraser');
});
test('closets: from inside, again gone; none outside, none with a window', () => {
  let d = P.closet(box(), 0, E(1, 0, 'h'), 1);
  assert.equal(d.levels[0].closets.length, 1);
  assert.ok(!codes(d).includes('closet_no_room'));
  assert.ok(codes(P.closet(box(), 0, E(1, 0, 'h'), 0)).includes('closet_no_room'));
  assert.equal(P.closet(d, 0, E(1, 0, 'h'), 1).levels[0].closets.length, 0);
  d = P.opening(d, 0, E(1, 0, 'h'), 'window.small');
  assert.equal(d.levels[0].closets.length, 0);
});
test('a porch gives way to a room; the eraser takes single cells', () => {
  let d = P.porch(box(0, 2, 4, 3), 0, 0, 4, 2);
  assert.deepEqual(d.levels[0].porch, [[0, 0, 4, 2]]);
  d = P.erase(d, 0, { cells: [[1, 0]] });
  assert.deepEqual(d.levels[0].porch, [[0, 0, 1, 2], [2, 0, 2, 2], [1, 1, 1, 1]]);
  assert.deepEqual(P.drawRoom(d, 0, 0, 0, 4, 2).levels[0].porch, []);
});
test('a second floor: the outline of the first; stairs bring it along', () => {
  const d = P.stairs(P.drawWall(P.opening(box(0, 0, 6, 5), 0, E(3, 0, 'h'), 'door.front'), 0, 0, 1, 1, 1), 0, 4, 0, 3);
  assert.equal(d.levels.length, 2);
  assert.deepEqual(codes(d), []);
  assert.deepEqual(d.levels[1].walls, [[0, 0, 0, 5], [0, 0, 6, 0], [0, 5, 6, 5], [6, 0, 6, 5]]);
  assert.ok(codes(P.addFloor(box())).includes('no_stairs'));
  assert.equal(P.removeFloor(d).levels[0].stairs.length, 0, 'stairs to nowhere go with it');
  assert.equal(P.addFloor(P.empty()).levels.length, 1);
  const across = P.drawWall(d, 0, 2, 3, 2, 5);
  assert.equal(across.levels[0].stairs.length, 0, 'a wall through the stairs takes them out');
  assert.ok(codes(P.opening(d, 0, E(1, 5, 'h'), 'door.front')).includes('door_stairs'));
  assert.ok(codes(P.opening(d, 1, E(1, 0, 'h'), 'door.front')).includes('door_drop'));
  assert.ok(codes(P.erase(d, 0, { edges: [[0, 0, 'h']] })).includes('no_support'));
});
test('colours: one room, or the whole house', () => {
  const d = P.addFloor(P.drawWall(box(), 0, 2, 0, 2, 5));
  assert.deepEqual(P.finish(d, 0, 4, 4, { walls: 'metro' }).levels[0].rooms, [{ x: 2, y: 0, walls: 'metro', floor: 'oak' }]);
  const all = P.finish(d, 0, null, null, { floor: 'carpet' });
  assert.deepEqual(all.levels.map((l) => l.rooms.length), [2, 1]);
  assert.ok(P.same(P.finish(d, 0, 9, 9, { walls: 'metro' }), d), 'outside: nothing');
  assert.equal(P.style(d, 'pitch', 'steep').details.pitch, 'steep');
  assert.ok(P.same(P.style(d, 'pitch', 'spire'), d));
});
test('outside: one thing per edge, quarters of a cell, nothing indoors', () => {
  let d = P.putItems(box(4, 4, 4, 4), [{ k: 'fence.picket', x: 0.5, y: 0 }, { k: 'gate', x: 0.5, y: 0 }, { k: 'tree.palm', x: 1.1, y: 2.4, rz: 30 }]);
  assert.deepEqual(d.outside_items, [{ k: 'gate', x: 0.5, y: 0, rz: 0 }, { k: 'tree.palm', x: 1, y: 2.5, rz: 30 }]);
  assert.ok(codes(P.putItems(d, [{ k: 'bush', x: 6, y: 6 }])).includes('item_inside'));
  assert.equal(P.drawRoom(d, 0, 0, 1, 3, 4).outside_items.length, 1, 'a room over a tree takes it out');
  assert.equal(P.takeItems(d, P.itemsNear(d, 1, 2, 1)).outside_items.length, 1);
});
test('turning and mirroring keep the house: same pieces, no new problems, back after four and two', () => {
  for (const p of P.PRESETS) {
    const d = P.place(P.preset(p.id), 16, 16, 8, 7);
    let r = d;
    for (let i = 0; i < 4; i++) { r = P.rotate(r, 16, 16); assert.equal(P.pieces(r), P.pieces(d), p.id); assert.deepEqual(codes(r), codes(d), p.id); }
    assert.ok(P.same(r, d), p.id);
    const m = P.mirror(d, 16, 16);
    assert.equal(P.pieces(m), P.pieces(d));
    assert.ok(P.same(P.mirror(m, 16, 16), d), p.id);
  }
  const f = P.opening(box(), 0, E(2, 0, 'h'), 'door.front');
  assert.deepEqual(P.rotate(f, 16, 16).levels[0].openings, [{ x: 5, y: 2, d: 'v', k: 'door.front', flip: 1 }], 'the door still opens inwards');
  assert.equal(P.rotate(P.place(P.preset('tee'), 6, 5, 3, 2.5), 6, 5), null, 'too deep for the lot');
});
test('every ready-made plan can be lived in as it is', () => {
  for (const p of P.PRESETS) {
    const d = P.place(P.preset(p.id), 12, 10, 6, 5);
    assert.deepEqual(P.issues(d, 12, 10), [], p.id);
    assert.ok(P.pieces(d) <= P.LIMITS.pieces * 0.6, p.id);
  }
  const mine = P.style(P.empty(), 'outside', 'brick');
  assert.equal(P.preset('one', mine).outside, 'brick', 'the style stays');
});
test('unreadable or foreign documents are refused', () => {
  for (const t of ['', '{}', '[]', 'null', '{"v":2}', P.text(P.empty()).replace('siding', 'gold'), P.text(P.empty()).replace('"walls":[]', '"walls":[[0,0,2,2]]')]) assert.equal(P.parse(t), null, t);
});
test('the limits', () => {
  let d = box(0, 0, 16, 16);
  for (let i = 1; i < 16; i++) d = P.drawWall(P.drawWall(d, 0, i, 0, i, 16), 0, 0, i, 16, i);
  assert.ok(codes(d).includes('too_many_pieces'));
  assert.equal(P.analyse(d)[0].rooms.length, 256);
});
console.log(n + ' house plan checks passed (' + fixtures.length + ' fixtures)');
