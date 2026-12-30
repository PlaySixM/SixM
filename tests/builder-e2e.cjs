// The house builder's page against the real server: the real page code (builder.js with its own calls, parts and errors), whose calls go
// through a real sixm-client to a real sixm-server in the online mode, and a second client that is sent the house. Off first: no page,
// no commands. Then on: a lot, buying, building, saving in parts, doors and the lock, plan slots, codes, coming back, a restarted
// resource, a restarted server, selling. No game and no window: sim.js answers the two calls the game answers itself (pointer, close),
// so camera, picking, drawing and the prompt at the lot are not tested here.
//   node tests/builder-e2e.cjs <sixm-server> <sixm-client>
'use strict';
const assert = require('node:assert/strict');
const { spawn } = require('node:child_process');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { open, wait } = require('./builder_page/page.cjs');

const [serverExe, clientExe] = process.argv.slice(2).map((p) => path.resolve(p));
const repo = path.join(__dirname, '..'), RECORD = 4096, SPAWN = { x: 100, y: 200, z: 10 };
const data = fs.mkdtempSync(path.join(os.tmpdir(), 'sixm-builder-'));
const running = new Set();
let biggest = 0, step = 'start';
const ok = (text) => console.log('[ ok ] ' + text);
async function until(what, fn, ms = 20000) {
  for (const end = Date.now() + ms; ;) {
    const v = fn();
    if (v) return v;
    if (Date.now() > end) throw new Error('waited for ' + what);
    await wait(40);
  }
}
function start(exe, args) {
  const env = Object.assign({}, process.env); delete env.SIXM_MODE;
  const p = spawn(exe, args, { cwd: data, env, windowsHide: true, stdio: ['pipe', 'pipe', 'inherit'] });
  const s = { p, rows: [], text: '', on: null, gone: new Promise((done) => p.on('exit', (code) => { running.delete(p); done(code); })), write: (line) => p.stdin.write(line + '\n') };
  running.add(p);
  let rest = '';
  p.stdout.setEncoding('utf8').on('data', (more) => {
    const lines = (rest + more).split('\n');
    rest = lines.pop();
    for (const line of lines) {
      s.text += line + '\n';
      if (line[0] !== '{') continue;
      let row; try { row = JSON.parse(line); } catch { continue; }
      if (row.event === 'local_pose' || row.event === 'remote') { s[row.event] = row; continue; }
      s.rows.push(row);
      if (s.on) s.on(row);
    }
  });
  return s;
}
async function serve(enabled) {
  fs.writeFileSync(path.join(data, 'gameplay.toml'), 'mode = "online"\n\n[gameplay]\nserver_id = "sixm-builder-test"\ndatabase = "state/gameplay.db"\nauthentication = "synthetic"\n' +
    (enabled ? '\n[resource_config."online.builder"]\nenabled = true\n' : ''));
  const s = start(serverExe, ['--data', data, '--port', '0', '--diagnostics-ms', '0', '--console', '1', '--world-id', '9', '--spawn-x', String(SPAWN.x), '--spawn-y', String(SPAWN.y), '--spawn-z', String(SPAWN.z)]);
  s.port = (await until('the server', () => s.rows.find((r) => r.event === 'listen'), 60000)).port;
  s.said = (text) => s.rows.some((r) => r.event === 'resource_log' && r.resource === 'online.builder' && r.message.includes(text));
  s.stop = () => { s.p.kill(); return s.gone; };
  await until('the builder', () => s.said(enabled ? 'builder: ON' : 'builder: off'));
  s.write('operator set synthetic:alice owner');
  return s;
}
// A player: a real client that walks up and down the 20 m east of the spawn. `events`: what the server's resources sent, in order.
let serial = 0, joins = 0;  // a cache of its own for each visit: a page that is there already is not reported
async function join(srv, name) {
  const c = start(clientExe, ['--port', String(srv.port), '--login', 'synthetic:' + name, '--shared-world', '1', '--interactive', '1', '--content-cache', path.join(data, 'cache-' + name + ++joins)]);
  const waiting = new Map();
  c.events = [];
  c.on = (row) => {
    if (row.event !== 'notice' && row.event !== 'result') return;
    const bytes = Buffer.byteLength(row.text);
    biggest = Math.max(biggest, bytes);
    assert.ok(bytes <= RECORD, 'one record: ' + bytes + ' bytes of ' + row.text.slice(0, 80));
    let m; try { m = JSON.parse(row.text); } catch { return; }
    if (m.t === 'event') { c.events.push(m); if (c.heard) c.heard(m); }
    const go = row.event === 'result' && waiting.get(m.id);
    if (go) { waiting.delete(m.id); go(m); }
  };
  c.of = (event, from = 0) => c.events.slice(from).filter((e) => e.name === event).map((e) => e.data);
  // What msix.request does in the game: the result, or an error with the server's code and words.
  c.request = async (method, params) => {
    const id = ++serial, line = 'ui ' + JSON.stringify({ id, method, params });
    assert.ok(Buffer.byteLength(line) <= RECORD, method + ' fits one record');
    const m = await new Promise((done) => { waiting.set(id, done); c.write(line); });
    if (m.ok) return m.result;
    const e = m.error || m;
    throw Object.assign(new Error(e.message), { code: e.code });
  };
  c.builder = (method, params) => c.request('online.builder.' + method, params || {});
  c.chat = async (text) => { const from = c.events.length; try { await c.request('online.chat.send', { text }); } catch (e) { return e.message; } return (await until('an answer to ' + text, () => c.of('online.chat', from).find((d) => d.kind === 'reply'))).text; };
  c.pages = async () => {  // the ids of every page the server sends, once all are here
    const n = c.rows.findLast((r) => r.event === 'content_index').pages, all = () => c.rows.filter((r) => r.event === 'content_page' && r.state === 'ready').map((r) => r.id);
    return until(n + ' pages', () => all().length >= n && all());
  };
  c.leave = () => { c.write('quit'); return c.gone; };
  await until(name + ' in the world', () => c.rows.some((r) => r.event === 'login' && r.ok) && c.events.length && c.local_pose);
  await until(name + "'s list of pages", () => c.rows.some((r) => r.event === 'content_index'));
  return c;
}
// The page in that player's game. The game shows the lot while the server says build mode is on.
async function page(c, query) {
  c.heard = null;
  const early = [];
  const t = await open(query || 'at=mine', null, (name, params) => (early.push(name), c.request(name, params)));
  t.sim.srv.edit = false;
  c.heard = (m) => {
    if (m.name === 'online.builder.edit') t.sim.srv.edit = !!m.data.lot;
    if (m.name === 'online.builder.closed') t.sim.emit('closed', m.data);
  };
  t.until = (re) => until('"' + re + '" on the page, which says: ' + t.text(), () => re.test(t.text()));
  t.build = async () => { await t.tap({ row: '0' }); await t.until(/1 Plan 2 Walls/); await until('the lot in the game', () => t.sim.srv.edit); await wait(300); };
  t.idle = () => until('the server', () => !/>Saving</.test(t.app.innerHTML));
  return t;
}
// The house a player was sent last, put together from its parts.
function house(c, from = 0) {
  const all = c.of('online.builder.houses', from), last = all.at(-1);
  if (!last || last.part !== last.parts) return null;
  const parts = all.filter((d) => d.lot === last.lot && d.rev === last.rev).slice(-last.parts);
  assert.deepEqual(parts.map((d) => d.part), parts.map((_, n) => n + 1), 'the parts come in order');
  return Object.assign({}, parts[0], { text: parts.map((d) => d.doc).join('') });
}
const refused = async (code, promise) => { const e = await promise.then(() => null, (x) => x); assert.ok(e, 'expected a refusal: ' + code); assert.equal(e.code, code, e.message); return e.message; };

async function main() {
  for (const [from, names] of [['server/data/resources', null], ['server/examples', /^(online\..*|gameplay\.lifecycle|vehicles\.freeroam)$/]])
    for (const name of fs.readdirSync(path.join(repo, from))) if (!names || names.test(name)) fs.cpSync(path.join(repo, from, name), path.join(data, 'resources', name), { recursive: true });
  for (const name of ['runtime-capabilities.json', 'appearance-catalogue.larp.json', 'server.toml']) fs.copyFileSync(path.join(repo, 'server/data', name), path.join(data, name));
  fs.copyFileSync(path.join(repo, 'server/presets/online/vehicle-catalogue.json'), path.join(data, 'vehicle-catalogue.json'));

  step = 'off';
  let srv = await serve(false), alice = await join(srv, 'alice');
  const sent = await alice.pages();
  assert.ok(sent.includes('furniture'), 'the other pages are sent: ' + sent);
  assert.ok(!sent.includes('builder'), 'off: the page is not sent to anybody');
  for (const text of ['/build', '/lot list']) assert.match(await alice.chat(text), /unknown command/i);
  assert.ok(!/builder|\/lot|\/build/i.test(await alice.chat('/help')), '/help names neither');
  await refused('unavailable', alice.builder('session'));
  assert.ok(!alice.events.some((e) => e.name.startsWith('online.builder.')), 'nothing of the builder was sent');
  await alice.leave(); await srv.stop();
  ok('off: no page, no /build, no /lot, nothing sent, even to the server\'s owner');

  step = 'a lot';
  srv = await serve(true); alice = await join(srv, 'alice');
  let bob = await join(srv, 'bob');
  assert.ok((await alice.pages()).includes('builder'));
  const dir = alice.rows.find((r) => r.event === 'content_page' && r.id === 'builder').dir;
  assert.equal(JSON.parse(fs.readFileSync(path.join(dir, 'manifest.json'), 'utf8')).sixm.listed, false, 'on: sent, and marked to stay out of the F8 menu');
  assert.match(await bob.chat('/lot here 8 8 Mine'), /only the server's owner/);
  await until('alice walking east', () => alice.local_pose.heading === 90 && alice.local_pose.x > 1 && alice.local_pose.x < 8);  // the lot lies ahead: they walk through it
  assert.match(await alice.chat('/lot here 8 8 Bay View'), /Made lot-1: Bay View, 8 x 8, \$50,000/);
  assert.match(await alice.chat('/build'), /Opening the builder/);
  assert.deepEqual(alice.of('online.page.open').at(-1), { page: 'builder' });
  ok('on: the owner makes a lot from the chat, /build opens the page there');

  step = 'buying';
  let t = await page(alice), b = await page(bob);
  await t.until(/Bay View .*24 x 24 m For sale/);
  const start_ = (await alice.builder('session')); const had = start_.cash + start_.bank;
  await t.tap({ row: '1' }); await t.until(/Buy Bay View for \$50,000\?/); await t.tap({ q: '1' });
  await t.until(/The lot is yours/);
  b.end(); b = await page(bob); await b.until(/Sold Owned by \S+/);
  ok('bought on the page; the other player sees that it is sold');

  step = 'building';
  await t.build();
  assert.deepEqual([alice.of('online.builder.edit').at(-1).lot, bob.of('online.builder.edit').length], ['lot-1', 0], 'only the builder\'s game gets build mode');
  await t.card('One room'); await t.click(4, 4);
  await t.tap({ step: '5' }); await t.card('Picket fence');
  for (const y of [0, 1, 7, 8]) await t.drag(0.5, y, 7.5, y, 0);
  for (const x of [0, 8]) await t.drag(x, 0.5, x, 7.5, 0);
  const text = t.P.text(t.doc()), cost = t.P.pieces(t.doc()) * start_.prices.piece;
  assert.ok(text.length > 2300, 'a drawing of more than one part: ' + text.length);
  await t.tap({ do: 'save' }); await t.until(/Saved/); await t.idle();
  assert.equal(t.count('part'), Math.ceil(text.length / 2300), 'sent up in parts');
  assert.equal(t.count('save'), 1);
  let now = await alice.builder('session');
  assert.equal(had - now.cash - now.bank, 50000 + cost, 'the lot and the pieces are paid, once');
  let got = await until('the house at the other player', () => house(bob));
  assert.ok(got.parts >= 2, 'in ' + got.parts + ' parts');
  assert.equal(got.text, text, 'the very text the page saved');
  assert.deepEqual([got.lot, got.rev, got.floor, got.w, got.h, got.cell, got.lock, got.may], ['lot-1', now.house.rev, 10.5, 8, 8, 3, 'owner', false]);
  assert.equal(await until('the house at its owner', () => house(alice).text), text);
  ok('built and saved on the page: ' + text.length + ' characters up in ' + t.count('part') + ' parts, ' + got.parts + ' parts to the other player, the same text');

  step = 'slots and codes';
  await t.tap({ step: '0' });
  await t.card('Empty', 0); await t.choose('Save here'); await t.until(/Kept as plan 1/);
  await t.card('Get code'); await t.until(/\b[A-Z0-9]{4}-[A-Z0-9]{4}\b/);
  const code = /\b[A-Z0-9]{4}-[A-Z0-9]{4}\b/.exec(t.text())[0];
  await t.choose('Close');
  const centre = (p) => { const q = p.P.bounds(p.doc()); return [q, p.P.text(p.doc())]; };
  await t.card('Empty lot'); await wait(150); assert.equal(t.P.pieces(t.doc()), 0);
  await t.card('Use code'); t.input.value = 'nope'; await t.choose('Load'); await t.until(/A code has 8 letters/);
  t.input.value = 'AAAA-AAAA'; await t.choose('Load'); await t.until(/[Nn]o drawing has this code/);
  t.input.value = code.toLowerCase().replace('-', ''); await t.choose('Load'); await until('the drawing', () => t.sim.ghost); await t.click(4, 4);
  assert.equal(centre(t)[1], text, 'the code brings the same drawing');
  await t.card('Empty lot'); await wait(150);
  await t.card('1 room'); await t.choose('Load'); await until('the plan', () => t.sim.ghost); await t.click(4, 4);
  assert.equal(centre(t)[1], text, 'and so does the slot');
  await t.card('1 room'); await t.choose('Delete'); await t.until(/Plan 1 is empty/);
  await t.tap({ do: 'done' }); await t.until(/Doors open for/);
  await until('the end of build mode', () => !t.sim.srv.edit);
  ok('a plan slot and a share code bring the drawing back, a wrong code says so; Done ends build mode');

  step = 'doors';
  const at = JSON.parse(text).levels[0].openings.find((o) => o.k.startsWith('door.'));
  // Lot cells to the world. (The clients print where they are from the spawn.)
  const { base } = got, turn = base.h * Math.PI / 180, X = (at.x + (at.d === 'h' ? 0.5 : 0)) * 3, Y = (at.y + (at.d === 'v' ? 0.5 : 0)) * 3;
  const door = { x: base.x + X * Math.cos(turn) + Y * Math.sin(turn), y: base.y - X * Math.sin(turn) + Y * Math.cos(turn) };
  // At the door and in front of it: from inside anybody may open it.
  const before = (c) => { const x = SPAWN.x + c.local_pose.x - door.x, y = SPAWN.y + c.local_pose.y - door.y, front = x * Math.sin(turn) + y * Math.cos(turn); return Math.hypot(x, y) < 4 && front < -0.5; };
  const push = async (c, open_) => { await wait(300); await until('a walk past the door', () => before(c), 40000); return c.builder('door', { lot: 'lot-1', level: 0, x: at.x, y: at.y, d: at.d, open: open_ }); };
  assert.match(await refused('locked', push(bob, true)), /locked/);
  await push(alice, true);
  await until('the open door', () => bob.of('online.builder.door').some((d) => d.open === true && d.x === at.x && d.y === at.y));
  await push(alice, false);
  await t.tap({ row: '1' }); await t.until(/You and friends/); await wait(150); await t.tap({ row: '1' }); await t.until(/Everyone/);
  await until('the new lock', () => bob.of('online.builder.lock').some((d) => d.lock === 'open' && d.may === true));
  await push(bob, true);
  await until('the door bob opened', () => alice.of('online.builder.door').at(-1).open === true);
  ok('doors: locked for the other player, open for the owner, seen by both; the lock changed on the page lets the other one in');

  step = 'friends';
  await t.tap({ row: '2' }); await t.until(/Players here \S+ Add/); await t.tap({ row: '1' }); await t.until(/Remove/);
  assert.equal((await alice.builder('session')).friends.length, 1);
  await t.key('Escape');
  ok('a friend added from the players at the lot');

  step = 'reconnect';
  t.end(); await alice.leave(); alice = await join(srv, 'alice');
  got = await until('the house after coming back', () => house(alice));
  assert.deepEqual([got.text === text, got.may, got.lock], [true, true, 'open']);
  t = await page(alice); await t.build();
  assert.equal(t.P.text(t.doc()), text, 'the page loads the house it saved');
  ok('coming back: the house is sent again and the page opens with it');

  step = 'resource restart';
  let mark = bob.events.length;
  srv.write('resource restart online.builder');
  await until('gone', () => bob.of('online.builder.gone', mark).some((d) => d.lot === '*'));
  got = await until('the house after the restart', () => house(bob, mark));
  assert.equal(got.text, text);
  await until('the end of build mode in the game', () => !t.sim.srv.edit);
  t.end(); t = await page(alice); await t.until(/Doors open for/);
  ok('the resource restarted: build mode ends, the house goes away and comes back');

  step = 'server restart';
  t.end(); b.end(); await alice.leave(); await bob.leave(); await srv.stop();
  srv = await serve(true); alice = await join(srv, 'alice'); bob = await join(srv, 'bob');
  assert.equal((await until('the house after a server restart', () => house(bob))).text, text);

  step = 'selling';
  t = await page(alice); await t.until(/Doors open for/);
  now = await alice.builder('session'); mark = bob.events.length;
  await t.tap({ row: '3' }); await t.until(/cannot be undone/); await t.tap({ q: '1' }); await t.until(/Sold for/);
  await until('gone', () => bob.of('online.builder.gone', mark).some((d) => d.lot === 'lot-1'));
  const end = await alice.builder('session');
  assert.deepEqual([end.state, end.cash + end.bank - now.cash - now.bank], ['free', now.sale]);
  assert.match(await alice.chat('/lot remove lot-1'), /Removed Bay View/);
  t.end(); await alice.leave(); await bob.leave();
  ok('the server restarted: all still there; sold on the page, paid, gone for the other player; the lot removed');

  const bad = srv.rows.filter((r) => ['resource_failed', 'resource_permissions_missing', 'content_refused'].includes(r.event) || r.event === 'resource_log' && r.level === 'error');
  assert.deepEqual(bad, []);
  await srv.stop();
  ok('every message fitted one record; the biggest had ' + biggest + ' bytes');
}
main().then(() => console.log('BUILDER E2E PASSED'), (e) => { console.error('[FAIL] ' + step + ': ' + (e && e.stack || e)); process.exitCode = 1; }).finally(async () => {
  for (const p of running) p.kill();
  await wait(300);
  if (!process.exitCode) fs.rmSync(data, { recursive: true, force: true }); else console.error('evidence: ' + data);
  process.exit();
});
