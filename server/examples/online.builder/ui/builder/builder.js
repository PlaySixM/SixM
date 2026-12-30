// SixM Builder: the page. At a lot: a small menu (buy, build, doors, friends, sell). In build mode: a bar on top, cards and six
// steps at the bottom, and the lot itself between them. The house is one document that plan.js edits; the game draws it and says
// where the cursor is; the server (online.builder.*) checks, charges and keeps it on Save. Nothing here is trusted by the server.
// The page has all input while it is open, so it forwards the world's input to the game through "pointer": at most every 33 ms
// while something changes and at least every 150 ms. The reply has the cursor in cells of the lot.
(function () {
  'use strict';
  const P = window.HousePlan, C = window.HouseCards, NS = 'online.builder.';
  const app = document.getElementById('app');
  const esc = (s) => String(s == null ? '' : s).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  const money = (n) => (n < 0 ? '-$' : '$') + String(Math.abs(Math.round(n))).replace(/\B(?=(\d{3})+$)/g, ',');
  const plural = (n, one, more) => n + ' ' + (n === 1 ? one : more);
  const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));
  const list = (v) => (Array.isArray(v) ? v : []);  // an empty Lua table may arrive as {}

  // ---- words ------------------------------------------------------------------------------------------------------------------
  const STEPS = [['plan', 'Plan'], ['walls', 'Walls'], ['open', 'Doors and windows'], ['colour', 'Colours'], ['detail', 'Details'], ['out', 'Outside']];
  const TOOLS = [['room', 'Room'], ['wall', 'Wall'], ['erase', 'Erase'], ['porch', 'Porch'], ['stairs', 'Stairs']];
  const ACTIONS = [['add', 'Add floor'], ['remove', 'Remove floor'], ['rotate', 'Turn'], ['mirror', 'Mirror']];
  const NAMES = {
    suitable: 'Suitable', 'door.single': 'Single', 'door.double': 'Double', 'door.french': 'French', 'door.front': 'Front', 'door.sliding': 'Sliding', 'door.way': 'Doorway', 'door.garage': 'Garage',
    'window.double': 'Double', 'window.picture': 'Picture', 'window.tall': 'Tall', 'window.small': 'Small', 'window.narrow': 'Narrow', 'window.sliding': 'Sliding', closet: 'Closet', erase: 'Erase',
    'fence.picket': 'Picket fence', 'fence.iron': 'Iron fence', gate: 'Gate', path: 'Path', hedge: 'Hedge', 'tree.palm': 'Palm', 'tree.oak': 'Oak', bush: 'Bush', 'light.post': 'Lamp post', 'light.wall': 'Wall light', mailbox: 'Mailbox',
  };
  const ROOMS = [['Living', 'cream', 'oak'], ['Bedroom', 'sage', 'carpet'], ['Study', 'darkwood', 'oak'], ['Bathroom', 'halftile', 'terracotta'], ['Kitchen', 'metro', 'concrete'], ['Workshop', 'concrete', 'concrete']];
  // The details that differ in the game: no pitched roof (always flat) and no shutters (drawn as an awning) in its first kit.
  const DETAILS = [
    ['rail', 'Porch railing', [['none', 'Off'], ['turned', 'Classic'], ['square', 'Picket'], ['iron', 'Glass']]], ['steps', 'Porch steps', [[true, 'On'], [false, 'Off']]],
    ['door', 'Doors', [['solid', 'Solid'], ['glass', 'Glass'], ['mixed', 'Mixed']]], ['window', 'Windows', [['plain', 'Plain'], ['frame', 'Frame'], ['awning', 'Awning']]],
    ['eaves', 'Roof edge', [['none', 'Low'], ['narrow', 'Medium'], ['wide', 'High']]], ['base', 'Base', [['low', 'Low'], ['raised', 'Raised'], ['high', 'High']]],
  ];
  // Why something cannot go there (beside the cursor) ...
  const NO = {
    outside_lot: 'Outside your lot', porch_inside: 'There is a room here', no_support: 'Nothing underneath', stairs_wall: 'A wall is in the way', stairs_no_floor: 'No floor to arrive on',
    stairs_overlap: 'Stairs are here already', door_stairs: 'Stairs are in the way', door_drop: 'Too high for an outside door', closet_no_room: 'Click from inside a room', item_inside: 'Only outside the house',
    too_many_items: 'Too many things outside', too_many_pieces: 'Piece limit reached', too_big: 'Too much for one house', blocked: 'You cannot build here',
  };
  // ... and what is still missing before a house can be saved: the sentence, and the step to go to.
  const TODO = {
    room_no_door: ['Each room needs a door.', 'open'], no_way_in: ['The house needs a door to the outside.', 'open'], no_stairs: ['The second floor needs stairs.', 'walls'],
    outside_lot: ['Part of the house is outside your lot.', 'walls'], no_support: ['Part of the second floor has nothing underneath.', 'walls'], stairs_wall: ['A wall blocks the stairs.', 'walls'],
    stairs_no_floor: ['The stairs have no floor to arrive on.', 'walls'], stairs_overlap: ['Two stairs are in the same place.', 'walls'], porch_inside: ['The porch runs into a room.', 'walls'],
    door_stairs: ['A door or closet opens onto the stairs.', 'open'], door_drop: ['A door on the second floor leads outside.', 'open'], closet_no_room: ['A closet is outside.', 'open'],
    item_inside: ['Something from the garden is inside the house.', 'out'], too_many_items: ['Too many things outside.', 'out'], too_many_pieces: ['The house has too many pieces.', 'walls'], too_big: ['The drawing is too big.', 'walls'],
    blocked: ['Part of the house is on ground you cannot build on.', 'walls'],
  };
  const SOFT = { room_no_door: 1, no_way_in: 1, no_stairs: 1 };
  const HINT = {
    'plan.': 'Pick a plan, or draw your own in Walls', 'plan.placing': 'Click where it should stand. R turns it. It replaces your drawing',
    'walls.': 'Pick a tool', 'walls.room': 'Drag from corner to corner', 'walls.wall': 'Drag along the grid', 'walls.erase': 'Click a wall, a porch or stairs. Drag for more', 'walls.porch': 'Drag the porch from corner to corner',
    'walls.stairs': 'Start on the first step and drag the way they go up. R turns them',
    'open.': 'Pick a door or a window', 'open.door': 'Click a wall. Click again to hang it on the other side, again to take it out', 'open.plain': 'Click a wall. Click again to take it out', 'open.window': 'Click a wall, or drag for a row. Click again to take it out',
    'open.closet': 'Click a wall from inside the room', 'open.erase': 'Click what should go',
    'colour.': 'The outside changes at once. For rooms, pick a style and click the room', 'colour.room': 'Click a room. Shift and click for the whole house',
    'detail.': 'One style for the whole house', 'out.': 'Pick something for the garden', 'out.edge': 'Drag along the grid', 'out.path': 'Drag the way it runs', 'out.free': 'Click where it should stand. R turns it', 'out.erase': 'Click what should go',
  };
  const ICON = {
    undo: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="3"><path d="M9 5 4 10l5 5"/><path d="M4.500 10H14a5.500 5.500 0 0 1 0 11h-4"/></svg>',
    redo: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="3"><path d="m15 5 5 5-5 5"/><path d="M19.500 10H10a5.500 5.500 0 0 0 0 11h4"/></svg>',
  };

  // ---- state ------------------------------------------------------------------------------------------------------------------
  const st = {
    view: 'menu',           // menu | build
    s: null, error: '',     // the server's answer about the lot
    sub: '', sel: 0, near: null, msg: null, busy: false,  // the menu: '' | friends | sell | buy
    ask: null,              // a question over the build mode: {kind: 'leave' | 'slot' | 'share' | 'code', ...}
  };
  let b = null;             // build mode: see enter()
  const inp = { x: 0.5, y: 0.5, px: 0, py: 0, over: false, right: false, lookX: 0, lookY: 0, wheel: 0, keys: new Set(), shift: false, dirty: true, lastSend: 0, inflight: false, inflightAt: 0, token: 0, liveAt: 0 };
  const dirty = () => { inp.dirty = true; };

  async function call(method, params) {
    if (!window.msix || !msix.request) throw { message: 'The game is not connected' };
    const request = msix.request(NS + method, params || {});
    if (method === 'pointer') return request;
    let timer;
    try { return await Promise.race([request, new Promise((_, no) => { timer = setTimeout(() => no({ code: 'timeout', message: 'No answer from the server. Try again' }), 9000); })]); }
    finally { clearTimeout(timer); }
  }
  const reason = (e) => (e && e.message && e.message !== e.code ? String(e.message).replace(/~[a-z]~/gi, '').replace(/^[a-z_]+: /, '').replace(/^[a-z]/, (c) => c.toUpperCase()) : 'That did not work. Try again');
  let msgTimer = 0;
  function say(text, kind) {
    st.msg = { text, kind: kind || 'good' };
    clearTimeout(msgTimer);
    msgTimer = setTimeout(() => { st.msg = null; render(); }, 4500);
    render();
  }
  const fail = (e) => say(reason(e), 'bad');
  async function work(fn) {  // one request to the server at a time
    if (st.busy) return;
    st.busy = true; render();
    try { await fn(); } catch (e) { fail(e); } finally { st.busy = false; render(); }
  }
  async function fetchText(method, params) {
    let text = '', parts = 1;
    for (let part = 1; part <= parts; part++) {
      const r = await call(method, Object.assign({ part }, params));
      parts = Math.min(8, r.parts); text += r.text;
    }
    const doc = P.parse(text);
    if (!doc) throw { message: 'That drawing cannot be read' };
    return doc;
  }
  async function upload(text) {
    const id = 'd' + Date.now().toString(36) + Math.floor(Math.random() * 1e9).toString(36), size = 2300, parts = Math.ceil(text.length / size);
    for (let n = 0; n < parts; n++) await call('part', { id, part: n + 1, parts, text: text.slice(n * size, (n + 1) * size) });
    return id;
  }

  // ---- the menu at the lot -------------------------------------------------------------------------------------------------------
  async function load() {
    try { st.s = await call('session'); st.error = ''; } catch (e) { st.s = null; st.error = reason(e); }
    render();
  }
  const LOCKS = [['owner', 'Only you'], ['friends', 'You and friends'], ['open', 'Everyone']];
  function rows() {
    const s = st.s;
    if (!s) return st.error ? [{ info: 1, name: st.error }, { name: 'Close', go: close }] : [];
    const size = Math.round(s.lot.w * s.lot.cell) + ' x ' + Math.round(s.lot.h * s.lot.cell) + ' m';
    if (s.state !== 'mine') {
      const out = [{ info: 1, name: size, value: s.state === 'free' ? 'For sale' : 'Sold', small: s.state === 'free' ? 'Buy it and build your own house' : 'Owned by ' + (s.owner || 'somebody') }];
      if (s.state === 'free') {
        const poor = s.cash + s.bank < s.lot.price;
        out.push({ name: 'Buy this lot', value: s.lot.price_text, small: !s.can_buy ? 'You own a lot already' : poor ? 'You have ' + s.money_text : '', off: !s.can_buy || poor, go: () => open('buy') });
      }
      out.push({ name: 'Close', go: close });
      return out;
    }
    if (st.sub === 'friends') {
      const out = list(s.friends).map((f) => ({ name: f.name, value: 'Remove', go: () => work(async () => { st.s = await call('friend', { id: f.id }); await loadNear(); }) }));
      const near = list(st.near);
      out.push({ info: 1, name: 'Players here', small: near.length ? '' : 'Nobody is near your lot. Friends must stand here to be added' });
      for (const p of near) out.push({ name: p.name, value: 'Add', go: () => work(async () => { st.s = await call('friend', { session: p.session }); await loadNear(); }) });
      out.push({ name: 'Back', go: () => open('') });
      return out;
    }
    const h = s.house;
    return [
      { name: 'Build', value: h ? plural(h.pieces, 'piece', 'pieces') : size, small: h ? 'Change your house' : 'Nothing is built here yet', go: () => work(enter) },
      { name: 'Doors open for', value: (LOCKS.find((l) => l[0] === s.lock) || LOCKS[0])[1], small: 'The outside doors. Nobody is locked in', go: () => work(async () => {
        const r = await call('lock', { mode: LOCKS[(LOCKS.findIndex((l) => l[0] === s.lock) + 1) % 3][0] }); s.lock = r.lock; }) },
      { name: 'Friends', value: String(list(s.friends).length), go: () => { open('friends'); work(loadNear); } },
      { name: 'Sell', value: money(s.sale), go: () => open('sell') },
      { name: 'Close', go: close },
    ];
  }
  async function loadNear() { st.near = list((await call('near')).players); }
  function open(sub) { st.sub = sub; st.sel = 0; render(); }
  function question() {
    const s = st.s;
    if (st.sub === 'buy') return { title: 'Buy ' + s.lot.label + ' for ' + s.lot.price_text + '?', text: s.cash >= s.lot.price ? 'Paid from your cash.' : s.cash > 0 ? 'Paid from your cash, the rest from the bank.' : 'Paid from the bank.', yes: 'Buy', go: async () => { st.s = await call('buy'); open(''); say('The lot is yours'); } };
    if (st.sub === 'sell') return { title: 'Sell for ' + money(s.sale) + '?', text: s.house ? 'Your house and what stands in it go too. This cannot be undone.' : 'The lot goes back on the market.', yes: 'Sell', go: async () => { const r = await call('sell'); open(''); await load(); say(r.text || 'Sold'); } };
    return null;
  }
  function renderMenu() {
    const q = st.s && question(), s = st.s;
    let body;
    if (q) {
      body = `<div class="box"><h2>${esc(q.title)}</h2><p>${esc(q.text)}</p><div class="acts"><button class="act${st.sel === 0 ? ' on' : ''}" data-q="0">Back</button><button class="act go${st.sel === 1 ? ' on' : ''}" data-q="1">${esc(q.yes)}</button></div></div>`;
    } else {
      const R = rows();
      while (R[st.sel] && (R[st.sel].info || R[st.sel].off) && st.sel < R.length - 1) st.sel++;
      body = '<div class="rows">' + R.map((r, i) => `<div class="row${r.info ? ' info' : ''}${r.off ? ' off' : ''}${i === st.sel ? ' sel' : ''}" data-row="${i}"><div class="line"><span>${esc(r.name)}</span><em>${esc(r.value || '')}</em></div>${r.small ? `<small>${esc(r.small)}</small>` : ''}</div>`).join('') + '</div>';
    }
    return `<div class="menu"><div class="top"><b>${esc(s ? s.lot.label : 'House builder')}</b><span class="cash">${esc(s ? s.money_text : '')}</span></div>${body}<div class="msg${st.msg && st.msg.kind === 'bad' ? ' bad' : ''}">${st.msg ? esc(st.msg.text) : ''}</div></div>`;
  }
  function pick(i) {
    const q = st.s && question();
    if (q) { if (i === 1) work(q.go); else open(''); return; }
    const r = rows()[i];
    if (!r || r.info || r.off || st.busy) return;
    st.sel = i; render();
    r.go();
  }
  function menuKey(k) {
    const q = st.s && question(), R = q ? [{}, {}] : rows();
    if (k === 'Escape') { if (st.sub) open(''); else close(); return true; }
    if (k === 'Enter' || k === ' ') { pick(st.sel); return true; }
    const d = k === 'ArrowDown' || k === 'ArrowRight' || k === 'Tab' ? 1 : k === 'ArrowUp' || k === 'ArrowLeft' ? -1 : 0;
    if (!d) return false;
    let i = st.sel;
    do { i += d; } while (R[i] && (R[i].info || R[i].off));
    if (R[i]) { st.sel = i; render(); }
    return true;
  }
  function close() { call('close').catch(() => {}); }

  // ---- build mode: entering, the document, undo --------------------------------------------------------------------------------------
  async function enter() {
    const s = await call('build');
    let doc = P.empty();
    try { if (s.house) doc = await fetchText('doc', {}); } catch (e) { call('done').catch(() => {}); throw e; }
    st.s = s; st.view = 'build'; st.ask = null; st.msg = null;
    b = {
      w: s.lot.w, h: s.lot.h, cell: s.lot.cell, doc, text: P.text(doc), saved: s.house ? P.text(doc) : '', paid: s.house ? s.house.paid : 0,
      undo: [], redo: [], docrev: 1, sentrev: 0, step: 0, tool: { plan: '', walls: 'room', open: 'suitable', colour: '', detail: '', out: '' }, cur: 0, zone: '',
      level: 0, plan: false, roof: false, placing: null, dir: 1, rz: 0, press: null, at: null, live: false, blocked: new Set(), ghost: null, tag: null, slots: list(s.slots), share: '',
    };
    if (s.house) b.step = 1;
    inp.liveAt = performance.now();
    measure(); dirty();
  }
  function leave(message) {
    b = null; st.view = 'menu'; st.sub = ''; st.sel = 0; st.ask = null;
    load().then(() => { if (message) say(message, 'bad'); });
  }
  const step = () => STEPS[b.step][0];
  const tool = () => b.tool[step()];
  function measure() {
    b.A = P.analyse(b.doc);
    b.issues = P.issues(b.doc, b.w, b.h, b.A);
    b.pieces = P.pieces(b.doc, b.A);
    if (hitsBlocked(b.doc, b.A)) b.issues.push({ code: 'blocked', level: 0, x: 0, y: 0 });
    b.memo = null;
  }
  function hitsBlocked(doc, A) {
    if (!b.blocked.size) return false;
    for (const k of A[0].of.keys()) if (b.blocked.has(k)) return true;
    for (const k of A[0].porch) if (b.blocked.has(Array.isArray(k) ? k[0] : k)) return true;
    return false;
  }
  function setDoc(doc) {
    const text = P.text(doc);
    if (text === b.text) return false;
    b.undo.push(b.text);
    if (b.undo.length > 100) b.undo.shift();
    b.redo = [];
    show(doc, text);
    return true;
  }
  function show(doc, text) {
    const floors = b.doc.levels.length;
    b.doc = doc; b.text = text; b.docrev++;
    if (doc.levels.length > floors) b.level = b.step === 0 ? 0 : b.level;
    b.level = Math.min(b.level, doc.levels.length - 1);
    measure(); dirty(); render();
  }
  function history(from, to) {
    if (!b[from].length || b.press) return;
    b[to].push(b.text);
    const text = b[from].pop();
    show(P.parse(text), text);
  }

  // ---- what the cursor would do ---------------------------------------------------------------------------------------------------------
  // `aim()` looks at the tool, the cursor and a running drag: {doc: the house after it, ghost: what the game draws, label, why, ok}.
  const metres = (n) => { const m = n * b.cell; return Number.isInteger(m) ? String(m) : m.toFixed(1); };
  const vertex = (at) => [clamp(Math.round(at.x), 0, b.w), clamp(Math.round(at.y), 0, b.h)];
  const cellOf = (at) => [Math.floor(at.x), Math.floor(at.y)];
  const inLot = ([x, y]) => x >= 0 && y >= 0 && x < b.w && y < b.h;
  function gridEdge(at) {  // the grid edge nearest to a point on the ground
    const dx = Math.abs(at.x - Math.round(at.x)), dy = Math.abs(at.y - Math.round(at.y));
    return dy <= dx ? { x: Math.floor(at.x), y: Math.round(at.y), d: 'h', side: at.y >= Math.round(at.y) ? 1 : 0, off: dy } : { x: Math.round(at.x), y: Math.floor(at.y), d: 'v', side: at.x >= Math.round(at.x) ? 1 : 0, off: dx };
  }
  function wallEdge(at) {  // the wall under the cursor: what the game's ray hit, else the nearest one on the floor
    const has = (e) => b.A[b.level].edges.has(e.x + ',' + e.y + ',' + e.d);
    if (at.wall && has(at.wall)) return at.wall;
    if (at.wall === undefined || b.plan) { const e = gridEdge(at); if (e.off < 0.35 && has(e)) return e; }
    return null;
  }
  const edgeBox = (x1, y1, x2, y2) => ({ x1, y1, x2, y2 });
  function judge(doc, ghost, label) {
    const same = P.text(doc) === b.text;
    let why = '';
    if (!same) {
      const A = P.analyse(doc), before = new Set(b.issues.map((i) => i.code + i.level + ',' + i.x + ',' + i.y));
      const bad = P.issues(doc, b.w, b.h, A).find((i) => !SOFT[i.code] && !before.has(i.code + i.level + ',' + i.x + ',' + i.y));
      why = bad ? NO[bad.code] : hitsBlocked(doc, A) && !b.issues.some((i) => i.code === 'blocked') ? NO.blocked : '';
    }
    ghost.ok = !why;
    return { doc, ghost, label, why, ok: !why && !same };
  }
  function aim() {
    const at = b.at;
    if (!at || !b.live || (!inp.over && !b.press)) return null;
    const from = b.press && b.press.at || at, t = tool(), s = step(), n = b.level;
    if (b.placing) {
      const doc = P.place(b.placing.doc, b.w, b.h, at.x, at.y);
      if (!doc) return { doc: b.doc, ghost: { kind: 'plan', ok: false, doc: P.text(b.placing.doc) }, why: 'Too big for your lot', ok: false };
      const x = P.bounds(doc);
      return judge(doc, { kind: 'plan', doc: P.text(doc) }, x ? metres(x[2] - x[0]) + ' x ' + metres(x[3] - x[1]) + ' m' : '');
    }
    if (s === 'walls') {
      if (t === 'room') {
        const [x1, y1] = vertex(from), [x2, y2] = vertex(at);
        return judge(P.drawRoom(b.doc, n, x1, y1, x2, y2), Object.assign({ kind: 'room' }, edgeBox(x1, y1, x2, y2)), b.press ? metres(Math.abs(x2 - x1)) + ' x ' + metres(Math.abs(y2 - y1)) + ' m' : '');
      }
      if (t === 'wall') {
        const [x1, y1] = vertex(from); let [x2, y2] = vertex(at);
        if (Math.abs(x2 - x1) >= Math.abs(y2 - y1)) y2 = y1; else x2 = x1;
        return judge(P.drawWall(b.doc, n, x1, y1, x2, y2), Object.assign({ kind: 'wall' }, edgeBox(x1, y1, x2, y2)), b.press ? metres(Math.abs(x2 - x1) + Math.abs(y2 - y1)) + ' m' : '');
      }
      if (t === 'porch') {
        const a = cellOf(from), c = cellOf(at);
        const x = clamp(Math.min(a[0], c[0]), 0, b.w - 1), y = clamp(Math.min(a[1], c[1]), 0, b.h - 1), w = clamp(Math.max(a[0], c[0]), 0, b.w - 1) - x + 1, h = clamp(Math.max(a[1], c[1]), 0, b.h - 1) - y + 1;
        return judge(P.porch(b.doc, x, y, w, h), { kind: 'porch', x, y, w, h }, b.press ? metres(w) + ' x ' + metres(h) + ' m' : '');
      }
      if (t === 'stairs') {
        const [x, y] = cellOf(from), dx = at.x - (x + 0.5), dy = at.y - (y + 0.5), far = Math.max(Math.abs(dx), Math.abs(dy));
        let dir = b.dir, len = 2;
        if (b.press && far > 0.6) { dir = b.dir = Math.abs(dx) > Math.abs(dy) ? (dx > 0 ? 0 : 2) : (dy > 0 ? 1 : 3); len = far > 2 ? 3 : 2; }
        if (!P.roomAt || P.roomAt(b.A[0], x, y) < 0) return { doc: b.doc, ghost: { kind: 'stairs', ok: false, x, y, dir, len }, why: 'Start inside a room', ok: false };
        return judge(P.stairs(b.doc, x, y, dir, len), { kind: 'stairs', x, y, dir, len }, b.doc.levels.length < 2 ? 'Adds the second floor' : '');
      }
      if (t === 'erase') {
        const e = b.press ? b.press.edge : wallEdge(at);
        if (e) {
          const all = P.along(e, wallEdge(at) || gridEdge(at)).map((q) => [q.x, q.y, q.d]).filter(([x, y, d]) => b.A[n].edges.has(x + ',' + y + ',' + d));
          return judge(P.erase(b.doc, n, { edges: all }), { kind: 'erase', edges: all, cells: [] }, metres(all.length) + ' m');
        }
        const a = cellOf(from), c = cellOf(at), cells = [];
        for (let y = Math.min(a[1], c[1]); y <= Math.max(a[1], c[1]); y++) for (let x = Math.min(a[0], c[0]); x <= Math.max(a[0], c[0]); x++) if (inLot([x, y])) cells.push([x, y]);
        const doc = P.erase(b.doc, n, { cells });
        return P.text(doc) === b.text ? null : judge(doc, { kind: 'erase', edges: [], cells }, '');
      }
      return null;
    }
    if (s === 'open' && t) {
      const e = b.press && b.press.edge || wallEdge(at);
      if (!e) return null;
      if (t === 'closet') return judge(P.closet(b.doc, n, e, e.side), { kind: 'closet', x: e.x, y: e.y, d: e.d, side: e.side }, 'Closet');
      if (t === 'erase') {
        const doc = P.opening(b.doc, n, e, '');
        return P.text(doc) === b.text ? null : judge(doc, { kind: 'erase', edges: [[e.x, e.y, e.d]], cells: [] }, 'Take out');
      }
      const row = t.slice(0, 7) === 'window.' && b.press ? P.along(e, wallEdge(at) || gridEdge(at)) : [e];
      if (row.length > 1) {
        const doc = P.windows(b.doc, n, row, t);
        return judge(doc, { kind: 'opening', x: e.x, y: e.y, d: e.d, k: t, flip: 0, row: row.map((q) => [q.x, q.y, q.d]) }, plural(row.length, 'window', 'windows'));
      }
      const doc = P.opening(b.doc, n, e, t), mine = (d) => d.levels[n].openings.find((o) => o.x === e.x && o.y === e.y && o.d === e.d), next = mine(doc), old = mine(b.doc), k = next ? next.k : old ? old.k : t;
      const name = NAMES[k] + (P.isDoor(k) ? (k === 'door.way' ? '' : ' door') : ' window');
      return judge(doc, { kind: 'opening', x: e.x, y: e.y, d: e.d, k, flip: next ? next.flip : old ? old.flip : 0, gone: !next }, !next ? 'Take out' : next.flip ? 'Other side' : name);
    }
    if (s === 'colour' && t) {
      const id = P.roomAt(b.A[n], ...cellOf(at));
      if (id < 0) return null;
      const [what, k] = t.split(':'), f = what === 'room' ? { walls: ROOMS[k][1], floor: ROOMS[k][2] } : { [what]: k };
      const cells = inp.shift ? [].concat(...b.A[n].rooms.map((r) => r.cells)) : b.A[n].rooms[id].cells;
      return judge(P.finish(b.doc, n, inp.shift ? null : Math.floor(at.x), Math.floor(at.y), f), { kind: 'cells', cells }, inp.shift ? 'Whole house' : '');
    }
    if (s === 'out' && t) {
      if (t === 'erase') {
        const near = P.itemsNear(b.doc, at.x, at.y, 0.75);
        return near.length ? judge(P.takeItems(b.doc, [near[0]]), { kind: 'erase', edges: [], cells: [], items: [near[0]] }, NAMES[near[0].k]) : null;
      }
      const hold = (v, hi) => clamp(v, 0, hi);
      let items;
      if (P.ON_EDGE[t]) {
        const fix = (q) => ({ x: clamp(q.x, 0, q.d === 'h' ? b.w - 1 : b.w), y: clamp(q.y, 0, q.d === 'v' ? b.h - 1 : b.h), d: q.d });
        const a = fix(gridEdge(from)), c = b.press ? fix(a.d === 'h' ? { x: Math.floor(at.x), y: a.y, d: 'h' } : { x: a.x, y: Math.floor(at.y), d: 'v' }) : a;
        items = P.along(a, c).map((q) => (q.d === 'h' ? { k: t, x: q.x + 0.5, y: q.y, rz: 0 } : { k: t, x: q.x, y: q.y + 0.5, rz: 90 }));
      } else if (t === 'path') {
        const a = cellOf(from), c = cellOf(at); items = [];
        const ax = hold(a[0], b.w - 1), ay = hold(a[1], b.h - 1), cx = hold(c[0], b.w - 1), cy = hold(c[1], b.h - 1);
        if (Math.abs(cx - ax) >= Math.abs(cy - ay)) for (let x = Math.min(ax, cx); x <= Math.max(ax, cx); x++) items.push({ k: t, x: x + 0.5, y: ay + 0.5, rz: 0 });
        else for (let y = Math.min(ay, cy); y <= Math.max(ay, cy); y++) items.push({ k: t, x: ax + 0.5, y: y + 0.5, rz: 0 });
      } else items = [{ k: t, x: hold(Math.round(at.x * 4) / 4, b.w), y: hold(Math.round(at.y * 4) / 4, b.h), rz: b.rz }];
      return judge(P.putItems(b.doc, items), { kind: 'item', items }, items.length > 1 ? metres(items.length) + ' m' : '');
    }
    return null;
  }
  function look() {  // the same question is not worked out twice: a reply comes 30 times a second
    const at = b.at, p = b.press;
    const key = at && [b.docrev, b.step, tool(), b.level, b.plan, b.live, inp.over, inp.shift, b.dir, b.rz, (at.x * 4).toFixed(0), (at.y * 4).toFixed(0), JSON.stringify(at.wall || 0), p ? p.id : 0, b.placing ? b.placing.id : ''].join();
    if (!b.memo || b.memo.key !== key) b.memo = { key, r: aim() };
    return b.memo.r;
  }
  function refresh() {
    const r = look();
    b.ghost = r && r.ghost;
    const tag = r && (r.why ? { bad: 1, text: r.why } : r.label ? { text: r.label } : null);
    if (JSON.stringify(tag) !== JSON.stringify(b.tag)) { b.tag = tag; renderTag(); }
  }
  // Drags end where the button was let go; clicks and drags are the same thing.
  let pressId = 0;
  function press() {
    if (b.placing || tool()) b.press = { id: ++pressId, at: null, from: inp.token + 1, until: 0 };
    dirty();
  }
  function release() { if (b.press && !b.press.until) { b.press.until = inp.token + 1; dirty(); } }
  function commit() {
    const r = look();
    b.press = null; b.memo = null;
    if (!r) return refresh();
    if (r.why) say(r.why, 'bad');
    else if (r.ok) {
      const placed = !!b.placing;
      b.placing = null;
      if (setDoc(r.doc) && placed) b.level = 0;
    }
    refresh(); render();
  }
  function cancel() { b.press = null; b.placing = null; b.memo = null; dirty(); refresh(); render(); }

  // ---- the bar, the cards, the steps ---------------------------------------------------------------------------------------------------------
  function place(id, doc) {
    if (!P.bounds(doc)) { setDoc(doc); return; }
    b.placing = { id: id + ':' + (++pressId), doc }; b.memo = null;
    dirty(); refresh(); render();
  }
  function turn() {
    if (b.placing) { b.placing = { id: b.placing.id + 'r', doc: P.rotate(b.placing.doc, 40, 40) }; b.memo = null; dirty(); refresh(); return; }
    if (step() === 'walls' && tool() === 'stairs') { b.dir = (b.dir + 3) % 4; dirty(); refresh(); return; }
    if (step() === 'out' && tool() && !P.ON_EDGE[tool()] && tool() !== 'path' && tool() !== 'erase') { b.rz = (b.rz + 45) % 360; dirty(); refresh(); return; }
    whole('rotate');
  }
  function whole(what) {  // what changes the drawing as a whole, at once
    if (what === 'add') { if (setDoc(P.addFloor(b.doc))) { b.level = b.doc.levels.length - 1; render(); } return; }
    if (what === 'remove') { setDoc(P.removeFloor(b.doc)); return; }
    const doc = P[what](b.doc, b.w, b.h);
    if (!doc) return say('It does not fit on the lot that way', 'bad');
    if (hitsBlocked(doc, P.analyse(doc)) && !b.issues.some((i) => i.code === 'blocked')) return say(NO.blocked, 'bad');
    setDoc(doc);
  }
  function cost() {
    const worth = b.pieces * st.s.prices.piece, diff = worth - b.paid;
    return { diff: b.text === b.saved ? 0 : diff < 0 ? -Math.floor(-diff * st.s.prices.refund / 100) : diff, short: diff > st.s.cash + st.s.bank };
  }
  const unsaved = () => b.text !== b.saved && !(b.saved === '' && b.pieces === 0);
  // The cards of the step: groups of {id, label, svg, on, off, go}.
  function groups() {
    const s = step(), t = tool(), choose = (id) => () => { b.tool[s] = b.tool[s] === id && s !== 'walls' ? '' : id; b.placing = null; b.press = null; b.memo = null; dirty(); refresh(); render(); };
    const card = (id, label, svg) => ({ id, label, svg, on: t === id, go: choose(id) });
    if (s === 'plan') {
      const is = (id) => b.placing && b.placing.id.split(':')[0] === id;
      return [['Ready-made plans', P.PRESETS.map((p) => ({ id: 'p.' + p.id, label: p.label, svg: C.plan(P.preset(p.id)), on: is(p.id), go: () => (is(p.id) ? cancel() : place(p.id, P.preset(p.id, b.doc))) }))],
        ['Your plans', b.slots.map((q, i) => ({ id: 's.' + i, label: q.pieces != null ? plural(q.rooms, 'room', 'rooms') : 'Empty', svg: C.slot(i + 1, q.pieces != null), on: is('slot' + (i + 1)), go: () => askSlot(i + 1) }))],
        ['Share', [{ id: 'share', label: 'Get code', svg: C.tool('share'), off: !P.bounds(b.doc), go: share }, { id: 'code', label: 'Use code', svg: C.tool('code'), go: () => ask({ kind: 'code' }) }]]];
    }
    if (s === 'walls') {
      return [['Draw', TOOLS.map(([id, label]) => Object.assign(card(id, label, C.tool(id)), { off: (id === 'porch' || id === 'stairs') && b.level > 0 }))],
        ['Whole drawing', ACTIONS.map(([id, label]) => ({ id, label, svg: C.tool(id), off: id === 'add' ? b.doc.levels.length > 1 || !b.A[0].rooms.length : id === 'remove' ? b.doc.levels.length < 2 : !P.bounds(b.doc), go: () => whole(id) }))]];
    }
    if (s === 'open') {
      const one = (k) => card(k, NAMES[k], C.opening(k));
      return [['Doors', ['suitable'].concat(P.LISTS.opening.filter(P.isDoor)).map(one)], ['Windows', P.LISTS.opening.filter((k) => !P.isDoor(k)).map(one)], ['More', [one('closet'), card('erase', 'Erase', C.tool('erase'))]]];
    }
    if (s === 'colour') {
      const now = (key) => C.SHOWN[key].map(([id, label]) => ({ id: key + ':' + id, label, svg: C.material(key, id), on: C.LOOK[key][b.doc[key]] === C.LOOK[key][id], go: () => setDoc(P.style(b.doc, key, id)) }));
      const part = (key) => C.SHOWN[key].map(([id, label]) => card(key + ':' + id, label, C.material(key, id)));
      return [['Outside walls', now('outside')], ['Roof edge', now('roof')], ['Whole rooms', ROOMS.map(([label, w, f], i) => card('room:' + i, label, C.room(w, f)))], ['Inside walls', part('walls')], ['Floors', part('floor')]];
    }
    if (s === 'detail') return DETAILS.map(([key, title, values]) => [title, values.map(([v, label]) => ({ id: key + ':' + v, label, svg: C.detail(key, v), on: (key === 'base' ? b.doc.base : key === 'window' && b.doc.details.window === 'shutters' ? 'awning' : b.doc.details[key]) === v, go: () => setDoc(P.style(b.doc, key, v)) }))]);
    const one = (k) => card(k, NAMES[k], C.item(k));
    return [['Along the grid', ['fence.picket', 'fence.iron', 'gate', 'hedge', 'path'].map(one)], ['Plants', ['tree.palm', 'tree.oak', 'bush'].map(one)], ['Lights and more', ['light.post', 'light.wall', 'mailbox'].map(one).concat(card('erase', 'Erase', C.tool('erase')))]];
  }
  const CARD_WIDTH = { plan: [5.5, 3.75, 4], walls: [6.4], open: [5.05], colour: [5.3], detail: [4.2], out: [6.4] };  // rem, for each group (the last one for the rest)
  const cards = () => [].concat(...groups().map((g) => g[1]));
  function todo() {  // the first thing between this house and Save
    const i = b.issues.find((q) => !SOFT[q.code]) || b.issues.find((q) => q.code === 'room_no_door') || b.issues[0];
    return i ? { i, text: TODO[i.code][0], step: TODO[i.code][1] } : null;
  }
  function hint() {
    if (st.msg) return st.msg;
    if (!b.live && performance.now() - inp.liveAt > 5000) return { text: 'Waiting for the game', kind: 'warn' };
    const s = step(), t = tool(), miss = b.issues.find((i) => i.code === 'room_no_door') || b.issues.find((i) => i.code === 'no_way_in');
    if (s === 'open' && miss && (!t || P.isDoor(t) || t === 'suitable')) return { text: TODO[miss.code][0], kind: 'warn' };
    const key = b.placing ? 'placing' : s === 'open' ? (t === 'closet' || t === 'erase' || !t ? t : t.slice(0, 7) === 'window.' ? 'window' : t === 'suitable' || P.FLIPS[t] ? 'door' : 'plain')
      : s === 'colour' ? (t ? 'room' : '') : s === 'out' ? (!t || t === 'erase' || t === 'path' ? t : P.ON_EDGE[t] ? 'edge' : 'free') : t;
    return { text: HINT[s + '.' + key] || HINT[s + '.'], kind: '' };
  }
  function goStep(i) {
    b.step = clamp(i, 0, 5); b.placing = null; b.press = null; b.cur = 0; b.zone = ''; b.memo = null;
    if (step() === 'open' && b.issues.some((q) => q.code === 'room_no_door') && !b.tool.open) b.tool.open = 'suitable';
    if (step() === 'walls' && b.level > 0 && (b.tool.walls === 'porch' || b.tool.walls === 'stairs')) b.tool.walls = 'room';
    st.msg = null;
    dirty(); refresh(); render();
  }
  function setLevel(n) {
    if (n >= b.doc.levels.length) return;
    b.level = n; b.memo = null;
    if (n > 0 && (b.tool.walls === 'porch' || b.tool.walls === 'stairs')) b.tool.walls = 'room';
    dirty(); refresh(); render();
  }
  function renderBuild() {
    const full = b.pieces / st.s.limit, c = cost(), h = hint(), problem = todo(), can = unsaved() && !st.busy;
    const top = `<div class="strip">
      <div class="lot"><span>${esc(st.s.lot.label)}</span></div>
      <div class="meter${full > 1 ? ' full' : full > 0.85 ? ' near' : ''}"><p><span>Pieces</span><span>${b.pieces} <em>/ ${st.s.limit}</em></span></p><div class="bar"><i style="width:${Math.min(100, full * 100).toFixed(1)}%"></i></div></div>
      <button class="tb" data-do="undo" title="Undo (Ctrl+Z)"${b.undo.length ? '' : ' disabled'}>${ICON.undo}</button><button class="tb" data-do="redo" title="Redo (Ctrl+Y)"${b.redo.length ? '' : ' disabled'}>${ICON.redo}</button>
      <div class="gap"></div>
      <button class="tb${b.level === 0 ? ' on' : ''}" data-do="l0">Floor 1</button><button class="tb${b.level === 1 ? ' on' : ''}" data-do="l1"${b.doc.levels.length > 1 ? '' : ' disabled'}>Floor 2</button>
      <button class="tb${b.plan ? ' on' : ''}" data-do="view">Blueprint <kbd>T</kbd></button><button class="tb${b.roof ? ' on' : ''}" data-do="roof">Roof <kbd>F</kbd></button>
      <div class="gap"></div>
      <div class="pay${c.short ? ' bad' : ''}"><b>${!unsaved() ? (b.saved ? 'Saved' : 'Nothing built') : c.diff > 0 ? money(c.diff) + ' to pay' : c.diff < 0 ? money(-c.diff) + ' back' : 'Nothing to pay'}</b><small>You have ${money(st.s.cash + st.s.bank)}</small></div>
      <button class="tb go" data-do="save"${can ? '' : ' disabled'}>${st.busy === 'save' ? 'Saving' : 'Save house'}</button><button class="tb" data-do="done">Done</button></div>`;
    let i = -1;
    const width = CARD_WIDTH[step()], split = { colour: 3 }[step()];  // where the second row starts
    const tray = groups().map(([title, list], n) => `${n === split ? '<div class="brk"></div>' : ''}<div class="grp" style="--cw:${width[Math.min(n, width.length - 1)]}rem"><h3>${title}</h3><div class="set">${list.map((q) => { i++; return `<button class="cd${q.on ? ' on' : ''}${b.zone === 'tray' && b.cur === i ? ' cur' : ''}" data-card="${i}" tabindex="-1"${q.off ? ' disabled' : ''}>${q.svg}<span>${esc(q.label)}</span></button>`; }).join('')}</div></div>`).join('');
    const need = new Set(b.issues.map((q) => TODO[q.code][1]));
    const steps = STEPS.map(([id, label], n) => `<button class="step${n === b.step ? ' on' : n < b.step ? ' done' : ''}${need.has(id) && b.pieces ? ' warn' : ''}" data-step="${n}" tabindex="-1"><span>${n + 1}</span><span>${label}</span></button>`).join('') +
      `<button class="step next" data-do="next" tabindex="-1">${b.step < 5 ? 'Next' : problem || !unsaved() ? 'Done' : 'Save house'}</button>`;
    return `${top}<div class="dock"><div class="hint ${h.kind || ''}">${esc(h.text)}</div><div class="tray" style="--ch:${(width[0] * 2 / 3).toFixed(3)}rem">${tray}</div><div class="steps">${steps}</div></div>${renderAsk()}<div class="tag" hidden></div>`;
  }
  function renderTag() {
    const el = app.querySelector('.tag');
    if (!el) return;
    el.hidden = !b || !b.tag || !inp.over || inp.right;
    if (el.hidden) return;
    el.className = 'tag' + (b.tag.bad ? ' bad' : '');
    el.textContent = b.tag.text;
    const w = el.offsetWidth, x = inp.px + 22 + w > innerWidth ? inp.px - w - 14 : inp.px + 22;
    el.style.transform = `translate(${Math.round(x)}px, ${Math.round(inp.py + 18)}px)`;
  }
  let last = '';
  function render() {
    app.className = 'bx' + (b && (tool() || b.placing) ? ' draw' : '') + (inp.right ? ' looking' : '');
    const html = st.view === 'build' ? renderBuild() : renderMenu();
    if (html === last) return;
    const box = app.querySelector('.ask input'), typed = box && box.value, held = document.activeElement && document.activeElement.dataset && document.activeElement.dataset.do;
    last = html;
    app.innerHTML = html;
    const field = app.querySelector('.ask input');
    if (field) { field.value = typed || ''; field.focus(); }
    else if (held && b && b.zone === 'top') { const el = app.querySelector(`.strip [data-do="${held}"]`); if (el) el.focus(); }
    if (b) renderTag();
  }

  // ---- questions over the lot -------------------------------------------------------------------------------------------------------------------
  function ask(q) { st.ask = q && Object.assign({ sel: 0 }, q); b.press = null; b.placing = null; b.memo = null; dirty(); refresh(); render(); }
  function askBody() {
    const q = st.ask;
    if (q.kind === 'leave') return { title: 'Not saved', text: 'Your changes are lost when you leave.', buttons: [['Keep building', () => ask(null)], ['Leave', leaveNow]].concat(b.issues.length ? [] : [['Save and leave', () => save(true), 'go']]) };
    if (q.kind === 'slot') {
      const s = b.slots[q.n - 1], full = s.pieces != null;
      return { title: 'Plan ' + q.n, text: full ? `${plural(s.rooms, 'room', 'rooms')}, ${plural(s.floors, 'floor', 'floors')}, ${plural(s.pieces, 'piece', 'pieces')}` : P.bounds(b.doc) ? 'Keep your drawing here and use it on any lot.' : 'Empty. Draw something first, then keep it here.',
        buttons: [['Back', () => ask(null)]].concat(full ? [['Delete', () => slotCall('plan_delete')]] : [], P.bounds(b.doc) ? [[full ? 'Replace' : 'Save here', () => slotCall('plan_save'), full ? '' : 'go']] : [], full ? [['Load', loadSlot, 'go']] : []) };
    }
    if (q.kind === 'share') return { title: 'Share this drawing', code: q.code, text: 'For anyone on this server. It works for 180 days.', buttons: [['Close', () => ask(null)]] };
    return { title: 'Use a code', input: true, no: q.no, text: 'Eight letters and numbers from another player.', buttons: [['Back', () => ask(null)], ['Load', useCode, 'go']] };
  }
  function renderAsk() {
    if (!st.ask) return '';
    const q = askBody();
    return `<div class="ask"><div class="top"><b>${esc(q.title)}</b></div><div class="box"><p>${esc(q.text)}</p>${q.code ? `<div class="code">${esc(q.code)}</div>` : ''}${q.input ? '<input maxlength="12" spellcheck="false" autocomplete="off">' : ''}${q.no ? `<div class="no">${esc(q.no)}</div>` : ''}
      <div class="acts">${q.buttons.map(([label, , go], i) => `<button class="act${go ? ' go' : ''}${st.ask.sel === i ? ' on' : ''}" data-ask="${i}">${esc(label)}</button>`).join('')}</div></div></div>`;
  }
  function askSlot(n) { ask({ kind: 'slot', n }); }
  const slotCall = (method) => work(async () => {
    const slot = st.ask.n;
    const r = await call(method, method === 'plan_save' ? { slot, id: await upload(b.text) } : { slot });
    b.slots = list(r.slots); st.ask = null;
    say(method === 'plan_save' ? 'Kept as plan ' + slot : 'Plan ' + slot + ' is empty');
  });
  const loadSlot = () => work(async () => { const n = st.ask.n, doc = await fetchText('plan_load', { slot: n }); st.ask = null; place('slot' + n, doc); });
  const share = () => work(async () => { ask({ kind: 'share', code: (await call('export', { id: await upload(b.text) })).code }); });
  const useCode = () => work(async () => {
    const code = (app.querySelector('.ask input') || {}).value || '';
    try { const doc = await fetchText('import', { code: code.slice(0, 40) }); st.ask = null; place('code', doc); }
    catch (e) { if (st.ask) st.ask.no = reason(e); }
  });

  // ---- saving and leaving ----------------------------------------------------------------------------------------------------------------------------
  function save(then) {
    if (st.busy) return;
    const p = todo();
    if (p) {
      st.ask = null;
      goStep(STEPS.findIndex((s) => s[0] === p.step));
      if (p.i.level < b.doc.levels.length) setLevel(p.i.level);
      if (p.step === 'open') { b.tool.open = 'suitable'; }
      return say(p.text, 'warn');
    }
    if (cost().short) { st.ask = null; return say('You need ' + money(cost().diff), 'bad'); }
    if (!b.at || !b.live || b.at.ready === false || typeof b.at.floor !== 'number') { st.ask = null; return say('The ground is not ready yet. Try again', 'bad'); }
    const text = b.text;
    st.busy = 'save'; render();
    (async () => {
      const r = await call('save', { id: await upload(text), floor: b.at.floor });
      if (!b) return;
      b.saved = b.pieces ? text : ''; b.paid = r.paid; st.s.cash = r.cash; st.s.bank = r.bank;
      if (then) return leaveNow();
      say(r.text || 'Saved');
    })().catch((e) => {
      if (!b) return;
      const m = /^problems: ?(\w+)/.exec(e && e.message || '') || (e && e.code === 'problems' && /^(\w+)/.exec(e.message));
      st.ask = null;
      say(m && TODO[m[1]] ? TODO[m[1]][0] : reason(e), 'bad');
    }).finally(() => { st.busy = false; render(); });
  }
  function done() { if (unsaved()) ask({ kind: 'leave' }); else leaveNow(); }
  async function leaveNow() {
    try { await call('done'); } catch (e) { /* the server ends it by itself when you walk away */ }
    b = null; st.view = 'menu'; st.ask = null; st.sub = '';
    close(); load();
  }

  // ---- the game: where the cursor is ---------------------------------------------------------------------------------------------------------------------
  const lit = () => (step() === 'open' ? [].concat(...b.issues.filter((i) => i.code === 'room_no_door').map((i) => { const A = b.A[i.level], id = P.roomAt(A, i.x, i.y); return id < 0 ? [] : A.rooms[id].cells.map(([x, y]) => [i.level, x, y]); })) : []);
  function sendPointer() {
    const q = { x: +inp.x.toFixed(4), y: +inp.y.toFixed(4), over: !!inp.over, look: { dx: Math.round(inp.lookX), dy: Math.round(inp.lookY) }, move: 'wasdqe'.split('').filter((k) => inp.keys.has(k)).join(''),
      fast: inp.shift, wheel: inp.wheel, tool: step() + '.' + (b.placing ? 'placing' : tool()), level: b.level, view: b.plan ? 'plan' : 'free', roof: b.roof, docrev: b.docrev };
    if (b.sentrev !== b.docrev) q.doc = b.text;
    if (b.ghost) q.ghost = b.ghost;
    const l = lit();
    if (l.length) q.lit = l;
    inp.lookX -= q.look.dx; inp.lookY -= q.look.dy; inp.wheel = 0; inp.dirty = false; inp.inflight = true; inp.inflightAt = inp.lastSend = performance.now();
    const token = ++inp.token;
    call('pointer', q).then((r) => { if (token === inp.token) { inp.inflight = false; if (r && r.live && b) b.sentrev = q.docrev; answer(r || {}, token); } }, () => { if (token === inp.token) { inp.inflight = false; answer({}, token); } });
  }
  function answer(r, token) {
    if (!b) return;
    const was = b.live;
    b.live = r.live === true;
    if (b.live) inp.liveAt = performance.now(); else { b.sentrev = 0; if (was) render(); return; }
    b.at = { x: +r.x, y: +r.y, wall: r.wall === undefined ? undefined : r.wall || null, floor: r.floor, ready: r.ready };
    if (!Number.isFinite(b.at.x) || !Number.isFinite(b.at.y)) b.at = Object.assign(b.at, { x: -9, y: -9, wall: null });
    if (r.blocked && r.blockedrev !== b.blockedrev) { b.blockedrev = r.blockedrev; b.blocked = new Set(list(r.blocked).map(([x, y]) => x + ',' + y)); measure(); render(); }
    const p = b.press;
    if (p && !p.at && token >= p.from) { p.at = b.at; p.edge = step() === 'walls' && tool() === 'erase' || step() === 'open' ? wallEdge(b.at) : null; b.memo = null; }
    if (p && p.at && p.until && token >= p.until) commit(); else refresh();
    if (b.ghost || p) inp.dirty = true;
    if (!was) render();
  }
  setInterval(() => {
    if (!b) return;
    const t = performance.now();
    if (inp.inflight && t - inp.inflightAt > 1000) { inp.inflight = false; inp.token++; answer({}, inp.token); }
    if (!inp.inflight && t - inp.lastSend >= (inp.dirty || inp.keys.size ? 33 : 150)) sendPointer();
    if (!b.live && t - inp.liveAt > 5000 && t - inp.liveAt < 5100) render();
  }, 16);

  // ---- mouse and keys ---------------------------------------------------------------------------------------------------------------------------------------
  const isWorld = (t) => t === app || t === document.body || t === document.documentElement;
  document.addEventListener('contextmenu', (e) => e.preventDefault());
  document.addEventListener('mousemove', (e) => {
    if (!b) return;
    if (inp.right) { inp.lookX += e.movementX; inp.lookY += e.movementY; dirty(); return; }
    inp.px = e.clientX; inp.py = e.clientY; inp.x = clamp(e.clientX / innerWidth, 0, 1); inp.y = clamp(e.clientY / innerHeight, 0, 1);
    inp.over = (isWorld(e.target) || !!b.press) && !st.ask;
    dirty(); renderTag();
  });
  document.addEventListener('mouseleave', () => { inp.over = false; dirty(); if (b) { refresh(); renderTag(); } });
  app.addEventListener('mousedown', (e) => {
    if (!b || !isWorld(e.target) || st.ask) return;
    e.preventDefault(); app.focus(); b.zone = '';
    if (e.button === 2) { if (b.press) cancel(); else { inp.right = true; render(); renderTag(); } }
    else if (e.button === 0 && !st.busy) { inp.over = true; press(); }
  });
  document.addEventListener('mouseup', (e) => {
    if (!b) return;
    if (e.button === 2 && inp.right) { inp.right = false; render(); renderTag(); }
    if (e.button === 0) release();
  });
  app.addEventListener('wheel', (e) => { if (b && isWorld(e.target)) { e.preventDefault(); inp.wheel += e.deltaY < 0 ? 1 : -1; dirty(); } }, { passive: false });
  const DO = {
    undo: () => history('undo', 'redo'), redo: () => history('redo', 'undo'), l0: () => setLevel(0), l1: () => setLevel(1), view: () => { b.plan = !b.plan; b.memo = null; dirty(); render(); }, roof: () => { b.roof = !b.roof; dirty(); render(); },
    save: () => save(), done, next: () => (b.step < 5 ? goStep(b.step + 1) : b.issues.length || !unsaved() ? done() : save()),
  };
  app.addEventListener('click', (e) => {
    const t = e.target.closest('[data-do],[data-card],[data-step],[data-ask],[data-row],[data-q]');
    if (!t || t.disabled) return;
    const d = t.dataset;
    if (d.row) return pick(+d.row);
    if (d.q) return pick(+d.q);
    if (!b) return;
    if (d.ask) { if (!st.busy) askBody().buttons[+d.ask][1](); return; }
    if (st.ask || st.busy) return;
    if (d.do) DO[d.do]();
    else if (d.step) goStep(+d.step);
    else if (d.card) { b.cur = +d.card; cards()[+d.card].go(); }
  });
  app.addEventListener('mouseover', (e) => {
    const t = e.target.closest && e.target.closest('[data-row]');
    if (t && +t.dataset.row !== st.sel) { const r = rows()[+t.dataset.row]; if (r && !r.info && !r.off) { st.sel = +t.dataset.row; render(); } }
  });
  function buildKey(k, e) {
    if (st.ask) {
      const B = askBody().buttons, typing = e.target && e.target.tagName === 'INPUT';
      if (k === 'Escape') ask(null);
      else if (k === 'Enter') { if (!st.busy) B[typing ? B.length - 1 : st.ask.sel][1](); }
      else if (k === 'ArrowLeft' || k === 'ArrowRight' || k === 'Tab') { st.ask.sel = (st.ask.sel + (k === 'ArrowLeft' ? B.length - 1 : 1)) % B.length; render(); }
      else return false;
      return true;
    }
    if (k === 'Escape') { if (b.press || b.placing) cancel(); else if (step() !== 'walls' && tool()) { b.tool[step()] = ''; b.memo = null; dirty(); refresh(); render(); } else done(); return true; }
    if (k === 'Tab') { goStep((b.step + (e.shiftKey ? 5 : 1)) % 6); return true; }
    if (k === 'PageDown' || k === 'PageUp') { goStep(b.step + (k === 'PageDown' ? 1 : -1)); return true; }
    if (b.zone === 'top') {
      const all = [...app.querySelectorAll('.strip button:not([disabled])')], i = all.indexOf(document.activeElement);
      if (k === 'ArrowLeft' || k === 'ArrowRight') { const el = all[clamp(i + (k === 'ArrowLeft' ? -1 : 1), 0, all.length - 1)]; if (el) el.focus(); return true; }
      if (k === 'ArrowDown') { b.zone = 'tray'; app.focus(); render(); return true; }
      if (k === 'Enter' || k === ' ') return false;  // the button's own press
    }
    const all = cards();
    if (k === 'ArrowUp') { b.zone = 'top'; render(); const el = app.querySelector('.strip button:not([disabled])'); if (el) el.focus(); return true; }
    if (k === 'ArrowDown') { b.zone = 'tray'; render(); return true; }
    if (k === 'ArrowLeft' || k === 'ArrowRight') {
      const d = k === 'ArrowLeft' ? -1 : 1;
      let i = b.zone === 'tray' ? b.cur + d : b.cur;
      while (all[i] && all[i].off) i += d;
      b.zone = 'tray';
      if (all[i]) b.cur = i;
      render(); return true;
    }
    if (k === 'Enter' && b.zone === 'tray') { if (all[b.cur] && !all[b.cur].off && !st.busy) all[b.cur].go(); return true; }
    if (k === 'Enter' && !e.repeat) { inp.over = true; press(); release(); return true; }
    if (e.repeat) return false;
    if (k === 't') DO.view(); else if (k === 'f') DO.roof(); else if (k === 'r') turn(); else if (k >= '1' && k <= '6') goStep(+k - 1); else return false;
    return true;
  }
  document.addEventListener('keydown', (e) => {
    const k = e.key.length === 1 ? e.key.toLowerCase() : e.key, typing = e.target && e.target.tagName === 'INPUT';
    if (k === 'Shift') { inp.shift = true; if (b) { b.memo = null; dirty(); refresh(); } return; }
    if (!b) { if (menuKey(k)) e.preventDefault(); return; }
    if (typing && k !== 'Enter' && k !== 'Escape' && k !== 'Tab') return;
    if (e.ctrlKey || e.metaKey) {
      if (st.ask || st.busy || (k !== 'z' && k !== 'y')) return;
      e.preventDefault();
      if (k === 'y' || e.shiftKey) DO.redo(); else DO.undo();
      return;
    }
    if (!st.ask && 'wasdqe'.includes(k) && k.length === 1) { inp.keys.add(k); dirty(); e.preventDefault(); return; }
    if (buildKey(k, e)) e.preventDefault();
  });
  document.addEventListener('keyup', (e) => {
    const k = e.key.length === 1 ? e.key.toLowerCase() : e.key;
    if (k === 'Shift') { inp.shift = false; if (b) { b.memo = null; dirty(); refresh(); } }
    if (inp.keys.delete(k)) dirty();
  });
  window.addEventListener('blur', () => { inp.keys.clear(); inp.shift = false; inp.right = false; inp.over = false; if (b) { b.press = null; b.memo = null; dirty(); render(); renderTag(); } });
  window.addEventListener('focus', () => { if (!b && !st.busy) load(); });
  if (window.msix && msix.on) msix.on(NS + 'closed', (e) => { if (b) leave(e && e.text || 'Build mode ended'); });
  render(); load(); app.focus();
})();
