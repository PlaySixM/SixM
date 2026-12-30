// A stand-in for the game and the server behind the house builder's page: window.msix with the methods of online.builder, and a
// canvas that draws the lot, the house and the ghost the way the game is asked to. Simple on purpose: flat colours, sorted faces.
(function () {
  'use strict';
  const q = new URLSearchParams(location.search), at = q.get('at') || 'mine', [LW, LH] = (q.get('size') || '8x8').split('x').map(Number);
  const CELL = 3, UP = 3.4, PRICE = 25, sleep = (ms) => new Promise((r) => setTimeout(r, ms));
  let P, C;
  const boot = () => { P = window.HousePlan; C = window.HouseCards; };

  // ---- the server: the same answers as online.builder/main.lua ------------------------------------------------------------------------
  const srv = { state: at === 'free' ? 'free' : at === 'taken' ? 'taken' : 'mine', cash: +(q.get('cash') || 4200), bank: +(q.get('bank') || 148000), house: null, slots: {}, codes: {}, lock: 'owner', friends: [], up: {}, building: false, edit: false };
  const err = (code, message) => { const e = new Error(message); e.code = code; return e; };
  const money = (n) => '$' + String(Math.round(n)).replace(/\B(?=(\d{3})+$)/g, ',');
  const slots = () => [1, 2, 3, 4, 5, 6].map((n) => { const d = srv.slots[n] && P.parse(srv.slots[n]); return d ? { slot: n, pieces: P.pieces(d), rooms: P.analyse(d).reduce((a, l) => a + l.rooms.length, 0), floors: d.levels.length } : { slot: n }; });
  const cut = (text, part) => ({ part, parts: Math.ceil(text.length / 2300), text: text.slice((part - 1) * 2300, part * 2300) });
  function session() {
    const mine = srv.state === 'mine', h = srv.house;
    const s = { lot: { id: 'bay', label: q.get('label') || 'Bay View', w: LW, h: LH, cell: CELL, price: 50000, price_text: '$50,000' }, state: srv.state, owner: srv.state === 'taken' ? 'Lucia' : undefined, cash: srv.cash, bank: srv.bank,
      money_text: money(srv.cash + srv.bank), prices: { piece: PRICE, refund: 80 }, limit: P.LIMITS.pieces, can_buy: true, building: srv.building };
    if (mine) Object.assign(s, { lock: srv.lock, friends: srv.friends.slice(), max_friends: 8, slots: slots(), sale: 30000 + Math.floor((h ? h.paid : 0) * 0.8), house: h ? { rev: h.rev, pieces: h.pieces, paid: h.paid, floor: 10, parts: 1 } : undefined });
    return s;
  }
  const uploaded = (id) => { const doc = P.parse((srv.up[id] || []).join('')); if (!doc) throw err('invalid', 'that drawing cannot be read'); return P.text(P.clean(doc)); };
  const pay = (n) => { if (srv.cash + srv.bank < n) throw err('insufficient_funds', 'you need ' + money(n)); const c = Math.min(srv.cash, n); srv.cash -= c; srv.bank -= n - c; };
  const near = [{ session: 'p2', name: 'Raul' }, { session: 'p3', name: 'Dre' }];
  const METHODS = {
    session,
    buy() { pay(50000); srv.state = 'mine'; return session(); },
    sell() { const v = session().sale; srv.cash += v; srv.house = null; srv.state = 'free'; return { sold: true, paid: v, text: 'Sold for ' + money(v) + '.' }; },
    lock({ mode }) { srv.lock = mode; return { lock: mode }; },
    near: () => ({ players: near.filter((p) => !srv.friends.some((f) => f.id === p.session)) }),
    friend({ session: s, id }) { if (s) srv.friends.push({ id: s, name: near.find((p) => p.session === s).name }); else srv.friends = srv.friends.filter((f) => f.id !== id); return session(); },
    build() { srv.building = srv.edit = true; return session(); }, done() { srv.building = srv.edit = false; sim.doc = srv.house ? P.parse(srv.house.text) : P.empty(); return { done: true }; },
    doc: ({ part }) => cut(srv.house.text, part),
    part({ id, part, text }) { if (JSON.stringify({ id, part, text }).length > 3900) throw err('invalid', 'too big'); (srv.up[id] = srv.up[id] || [])[part - 1] = text; return { part }; },
    save({ id }) {
      const text = uploaded(id), doc = P.parse(text), bad = P.issues(doc, LW, LH)[0], n = P.pieces(doc), paid = srv.house ? srv.house.paid : 0, diff = n * PRICE - paid;
      if (bad) throw err('problems', bad.code + ' ' + bad.level + ' ' + bad.x + ' ' + bad.y);
      if (diff > 0) pay(diff); else srv.cash += Math.floor(-diff * 0.8);
      srv.house = { text, pieces: n, paid: n * PRICE, rev: (srv.house ? srv.house.rev : 0) + 1 };
      return { rev: srv.house.rev, pieces: n, paid: n * PRICE, charged: diff, cash: srv.cash, bank: srv.bank, text: diff > 0 ? 'Saved. ' + money(diff) + ' paid.' : 'Saved.' };
    },
    plan_save({ slot, id }) { srv.slots[slot] = uploaded(id); return { slots: slots() }; }, plan_load: ({ slot, part }) => cut(srv.slots[slot], part), plan_delete({ slot }) { delete srv.slots[slot]; return { slots: slots() }; },
    export({ id }) { srv.codes['K7QF-M2XA'] = uploaded(id); return { code: 'K7QF-M2XA' }; },
    import({ code, part }) { const t = srv.codes[code.toUpperCase().replace(/^(.{4})-?/, '$1-')]; if (!t) throw err('not_found', 'no drawing has this code'); return cut(t, part); },
    close() { sim.closed++; return {}; },
  };

  // ---- the game: camera, picking, drawing --------------------------------------------------------------------------------------------------
  const cam = { x: LW * CELL * 0.5, y: LH * CELL * 0.36, yaw: 0.42, pitch: 0.82, far: 36 };  // metres; looks at (x, y) from the street side
  const sim = window.sim = { doc: null, ghost: null, lit: [], level: 0, roof: false, plan: false, blocked: at === 'steep' || q.get('steep') ? [[LW - 1, LH - 1], [LW - 2, LH - 1], [LW - 1, LH - 2], [LW - 3, LH - 1], [LW - 1, LH - 3]] : [], closed: 0, cam, srv, calls: [] };
  let view;
  function setView() {
    const pitch = sim.plan ? Math.PI / 2 - 0.001 : cam.pitch, yaw = sim.plan ? 0 : cam.yaw, cp = Math.cos(pitch), sp = Math.sin(pitch);
    const f = [Math.sin(yaw) * cp, Math.cos(yaw) * cp, -sp], r = [Math.cos(yaw), -Math.sin(yaw), 0], u = [r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]];
    view = { f, r, u, e: [cam.x - f[0] * cam.far, cam.y - f[1] * cam.far, 1.5 - f[2] * cam.far], k: innerHeight / 0.92, cx: innerWidth / 2, cy: innerHeight * 0.46 };
  }
  const dot = (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
  function project(p) {
    const d = [p[0] - view.e[0], p[1] - view.e[1], p[2] - view.e[2]], z = Math.max(0.5, dot(d, view.f));
    return [view.cx + dot(d, view.r) / z * view.k, view.cy - dot(d, view.u) / z * view.k, z];
  }
  const base = () => ({ low: 0.12, raised: 0.5, high: 0.95 })[(sim.doc || {}).base || 'raised'];
  const levelZ = (n) => base() + n * UP;
  function pick(x, y) {
    const a = (x * innerWidth - view.cx) / view.k, b = -(y * innerHeight - view.cy) / view.k, d = [0, 1, 2].map((i) => view.f[i] + view.r[i] * a + view.u[i] * b);
    const z = levelZ(sim.level), t = (z - view.e[2]) / d[2], out = { x: (view.e[0] + d[0] * t) / CELL, y: (view.e[1] + d[1] * t) / CELL, wall: null };
    if (!(t > 0)) return { x: -9, y: -9, wall: null };
    let best = t + 0.05;
    for (const e of P.analyse(sim.doc)[sim.level].edges.values()) {
      const h = e.d === 'h', n = h ? 1 : 0, s = ((h ? e.y : e.x) * CELL - view.e[n]) / d[n];
      if (!(s > 0) || s >= best) continue;
      const along = (view.e[1 - n] + d[1 - n] * s) / CELL - (h ? e.x : e.y), up = view.e[2] + d[2] * s - z;
      if (along >= 0 && along <= 1 && up >= 0 && up <= 2.7) { best = s; out.wall = { x: e.x, y: e.y, d: e.d, side: d[n] > 0 ? 0 : 1 }; }
    }
    if (sim.plan) delete out.wall;
    return out;
  }
  let faces;
  const face = (pts, color, more) => { const s = pts.map(project); faces.push(Object.assign({ s, color, z: s.reduce((a, p) => a + p[2], 0) / s.length }, more)); };
  function box(x1, y1, z1, x2, y2, z2, color, more) {
    face([[x1, y1, z2], [x2, y1, z2], [x2, y2, z2], [x1, y2, z2]], C.shade(color, 1.12), more);
    if (view.e[1] < y1) face([[x1, y1, z1], [x2, y1, z1], [x2, y1, z2], [x1, y1, z2]], color, more);
    if (view.e[1] > y2) face([[x1, y2, z1], [x2, y2, z1], [x2, y2, z2], [x1, y2, z2]], C.shade(color, 0.86), more);
    if (view.e[0] < x1) face([[x1, y1, z1], [x1, y2, z1], [x1, y2, z2], [x1, y1, z2]], C.shade(color, 0.78), more);
    if (view.e[0] > x2) face([[x2, y1, z1], [x2, y2, z1], [x2, y2, z2], [x2, y1, z2]], C.shade(color, 0.78), more);
  }
  const TALL = { 'door.single': 2.1, 'door.double': 2.1, 'door.french': 2.2, 'door.front': 2.1, 'door.sliding': 2.2, 'door.way': 2.2, 'door.garage': 2.3 };
  const WIN = { 'window.double': [0.9, 2.1, 0.2], 'window.picture': [0.7, 2.2, 0.07], 'window.tall': [0.25, 2.3, 0.25], 'window.small': [1.3, 2.0, 0.28], 'window.narrow': [0.4, 2.2, 0.36], 'window.sliding': [0.8, 2.0, 0.1] };
  const WIDE = { 'door.single': 0.27, 'door.front': 0.25, 'door.double': 0.12, 'door.french': 0.12, 'door.sliding': 0.05, 'door.way': 0.25, 'door.garage': 0.03 };
  function wall(e, z, colors, o, closet, top) {  // one unit of wall: two skins, a hole where something is in it
    const h = e.d === 'h', a = (h ? e.x : e.y) * CELL, c = (h ? e.y : e.x) * CELL, T = 0.09;
    const part = (u1, u2, z1, z2) => [0, 1].forEach((side) => {
      const c1 = side ? c : c - T, c2 = side ? c + T : c;
      box(h ? a + u1 : c1, h ? c1 : a + u1, z + z1, h ? a + u2 : c2, h ? c2 : a + u2, z + z2, colors[side]);
    });
    if (!o) part(0, CELL, 0, top);
    else {
      const w = WIN[o.k], m = (w ? w[2] : WIDE[o.k]) * CELL, low = w ? w[0] : 0, high = w ? w[1] : TALL[o.k];
      part(0, m, 0, top); part(CELL - m, CELL, 0, top); part(m, CELL - m, high, top);
      if (low) part(m, CELL - m, 0, low);
      const glass = w || o.k === 'door.french' || o.k === 'door.sliding', D = sim.doc.details;
      if (o.k !== 'door.way') box(h ? a + m : c - 0.04, h ? c - 0.04 : a + m, z + low, h ? a + CELL - m : c + 0.04, h ? c + 0.04 : a + CELL - m, z + high, glass ? '#a9d6e6' : o.k === 'door.garage' ? '#c9cccc' : o.k === 'door.front' ? '#b77a48' : '#dedad0', { edge: '#f4f4f5' });
      if (w && (D.window === 'shutters' || D.window === 'awning')) box(h ? a + m - 0.1 : c - 0.6, h ? c - 0.6 : a + m - 0.1, z + high, h ? a + CELL - m + 0.1 : c - 0.09, h ? c - 0.09 : a + CELL - m + 0.1, z + high + 0.12, '#ff3d8b');
    }
    if (closet) { const s = closet.side ? 1 : -1, c1 = c + (s > 0 ? T : -T - 0.65); box(h ? a + 0.2 : c1, h ? c1 : a + 0.2, z, h ? a + CELL - 0.2 : c1 + 0.65, h ? c1 + 0.65 : a + CELL - 0.2, z + 2.2, '#dedad0', { edge: '#a5a197' }); }
  }
  function house(doc) {
    const A = P.analyse(doc), F = P.finishes(doc, A), z0 = base(), D = doc.details, skin = C.COLOR.outside[doc.outside];
    doc.levels.forEach((l, n) => {
      if (!sim.roof && n > sim.level) return;
      const L = A[n], z = levelZ(n), top = sim.roof || n < sim.level ? UP - 0.02 : 2.7, hole = new Set(n ? [].concat(...doc.levels[0].stairs.map((s) => P.stairCells(s).map(String))) : []);
      L.rooms.forEach((room, i) => room.cells.forEach(([x, y]) => {
        if (hole.has(x + ',' + y)) return;
        const c = C.COLOR.floor[F[n][i].floor];
        face([[x, y], [x + 1, y], [x + 1, y + 1], [x, y + 1]].map(([a, b]) => [a * CELL, b * CELL, z]), c, { z: 0, under: n * 2 + 1, edge: C.shade(c, 0.86) });
      }));
      for (const e of L.edges.values()) {
        const id = [0, 1].map((s) => P.roomAt(L, ...P.sideCell(e, s)));
        wall(e, z, id.map((i) => (i < 0 ? skin : C.COLOR.walls[F[n][i].walls])), l.openings.find((o) => o.x === e.x && o.y === e.y && o.d === e.d), l.closets.find((o) => o.x === e.x && o.y === e.y && o.d === e.d), top);
        if (n === 0 && id[0] < 0 !== id[1] < 0) { const h = e.d === 'h'; box(h ? e.x * CELL : e.x * CELL - 0.12, h ? e.y * CELL - 0.12 : e.y * CELL, 0, h ? (e.x + 1) * CELL : e.x * CELL + 0.12, h ? e.y * CELL + 0.12 : (e.y + 1) * CELL, z0, '#77716a'); }
      }
      if (n === 0) {
        for (const [x, y, w, h] of l.porch) for (let i = x; i < x + w; i++) for (let j = y; j < y + h; j++) {
          box(i * CELL, j * CELL, 0, (i + 1) * CELL, (j + 1) * CELL, z0, '#8a7358', { edge: '#6f5b44' });
          if (D.rail === 'none') continue;
          for (let dir = 0; dir < 4; dir++) {
            const e = P.between(i, j, dir), nx = i + [1, 0, -1, 0][dir], ny = j + [0, 1, 0, -1][dir];
            if (L.edges.has(e.x + ',' + e.y + ',' + e.d) || l.porch.some(([a, b, c, d]) => nx >= a && ny >= b && nx < a + c && ny < b + d)) continue;
            const h2 = e.d === 'h', ex = e.x * CELL, ey = e.y * CELL, front = l.openings.some((o) => P.isDoor(o.k) && o.d === e.d && (h2 ? o.x === e.x : o.y === e.y));
            box(ex - 0.08, ey - 0.08, z0, ex + 0.08, ey + 0.08, z0 + 2.6, '#f4f4f5');
            if (!front) box(h2 ? ex : ex - 0.04, h2 ? ey - 0.04 : ey, z0 + 0.8, h2 ? ex + CELL : ex + 0.04, h2 ? ey + 0.04 : ey + CELL, z0 + 0.95, '#f4f4f5');
          }
        }
        for (const s of l.stairs) for (let i = 0, N = s.len * 4; i < N; i++) {
          const u = (i + 0.5) / 4 - 0.5, dx = [1, 0, -1, 0][s.dir], dy = [0, 1, 0, -1][s.dir], x = (s.x + 0.5 + dx * u) * CELL, y = (s.y + 0.5 + dy * u) * CELL, r = CELL / 8, w = CELL * 0.42;
          box(x - (dx ? r : w), y - (dy ? r : w), z0, x + (dx ? r : w), y + (dy ? r : w), z0 + UP * (i + 1) / N, '#cfcabd');
        }
      }
      if (sim.roof) roof(A, n, doc);
    });
    for (const i of doc.outside_items) item(i);
  }
  function roof(A, n, doc) {  // flat, with the edge band around it
    const L = A[n], up = A[n + 1], z = levelZ(n) + UP - 0.02, band = { none: 0.15, narrow: 0.35, wide: 0.6 }[doc.details.eaves], c = C.COLOR.roof[doc.roof], top = (x, y) => L.of.has(x + ',' + y) && !(up && up.of.has(x + ',' + y));
    for (const k of L.of.keys()) {
      const [x, y] = k.split(',').map(Number);
      if (!top(x, y)) continue;
      face([[x, y], [x + 1, y], [x + 1, y + 1], [x, y + 1]].map(([a, b]) => [a * CELL, b * CELL, z]), '#c9c6bd', { edge: '#c9c6bd', lift: 1 });
      for (let dir = 0; dir < 4; dir++) {
        if (top(x + [1, 0, -1, 0][dir], y + [0, 1, 0, -1][dir])) continue;
        const e = P.between(x, y, dir), h = e.d === 'h', a = e.x * CELL, b = e.y * CELL;
        box(h ? a - 0.2 : a - 0.2, b - 0.2, z - 0.05, h ? a + CELL + 0.2 : a + 0.2, h ? b + 0.2 : b + CELL + 0.2, z + band, c);
      }
    }
  }
  const blob = (x, y, z, r, color) => { const p = project([x, y, z]); faces.push({ blob: r / p[2] * view.k, s: [p], color, z: p[2] - r }); };
  function item(i, tint) {
    const x = i.x * CELL, y = i.y * CELL, v = i.rz === 90, k = i.k, half = CELL / 2, col = (c) => tint || c;
    const run = (t, z1, z2, c) => box(v ? x - t : x - half, v ? y - half : y - t, z1, v ? x + t : x + half, v ? y + half : y + t, z2, col(c));
    if (k === 'path') { face([[-0.9, -0.9], [0.9, -0.9], [0.9, 0.9], [-0.9, 0.9]].map(([a, b]) => [x + a, y + b, 0.03]), col('#aeaaa0'), { z: 0, under: 0.5, edge: '#8e8a80' }); return; }
    if (k === 'hedge') return run(0.35, 0, 1.1, '#3f7a45');
    if (k === 'fence.picket' || k === 'fence.iron' || k === 'gate') {
      const c = k === 'fence.iron' ? '#1b1b1f' : '#f4f4f5', H = k === 'gate' ? 1.15 : 1;
      for (let u = -half; u < half - 0.01; u += CELL / 8) { const a = u + 0.05; box(v ? x - 0.03 : x + a, v ? y + a : y - 0.03, 0, v ? x + 0.03 : x + a + (c === '#1b1b1f' ? 0.05 : 0.14), v ? y + a + (c === '#1b1b1f' ? 0.05 : 0.14) : y + 0.03, H, col(c)); }
      return run(0.025, H * 0.7, H * 0.7 + 0.08, c);
    }
    if (k === 'tree.palm') { box(x - 0.12, y - 0.12, 0, x + 0.12, y + 0.12, 4.6, col('#8a6a48')); for (let a = 0; a < 7; a++) blob(x + Math.cos(a * 0.9) * 0.95, y + Math.sin(a * 0.9) * 0.95, 4.6 - (a % 2) * 0.25, 0.62, col(a % 2 ? '#3f8a4a' : '#57a55b')); return; }
    if (k === 'tree.oak') { box(x - 0.16, y - 0.16, 0, x + 0.16, y + 0.16, 2, col('#7a5a3e')); for (const [a, b, c, r] of [[0, 0, 3, 1.4], [0.8, 0.3, 2.6, 0.9], [-0.8, 0.2, 2.7, 0.95], [0.1, -0.8, 2.6, 0.9]]) blob(x + a, y + b, c, r, col(c === 3 ? '#4c8a50' : '#3f7a45')); return; }
    if (k === 'bush') { for (const [a, b, r] of [[0, 0, 0.55], [0.45, 0.1, 0.4], [-0.4, 0.15, 0.42]]) blob(x + a, y + b, 0.4, r, col('#3f7a45')); return; }
    if (k === 'light.post') { box(x - 0.05, y - 0.05, 0, x + 0.05, y + 0.05, 2.4, col('#1b1b1f')); box(x - 0.17, y - 0.17, 2.4, x + 0.17, y + 0.17, 2.85, col('#ffb444')); return; }
    if (k === 'light.wall') { box(x - 0.14, y - 0.14, 2, x + 0.14, y + 0.14, 2.4, col('#ffb444')); return; }
    box(x - 0.05, y - 0.05, 0, x + 0.05, y + 0.05, 1, col('#7a5a3e')); box(x - 0.18, y - 0.3, 1, x + 0.18, y + 0.3, 1.35, col('#3b6ea5'));
  }
  function ghost(g) {
    const c = g.ok ? 'rgba(63,208,143,0.55)' : 'rgba(255,93,99,0.6)', solid = g.ok ? '#3fd08f' : '#ff5d63', z = levelZ(sim.level), top = { glow: 1, edge: solid };
    const pane = (x1, y1, x2, y2, h) => face([[x1, y1, z], [x2, y2, z], [x2, y2, z + h], [x1, y1, z + h]].map((p) => [p[0] * CELL, p[1] * CELL, p[2]]), c, top);
    const cell = (x, y, zz) => face([[x, y], [x + 1, y], [x + 1, y + 1], [x, y + 1]].map(([a, b]) => [a * CELL, b * CELL, zz + 0.05]), c, top);
    const line = (x, y, d, h) => pane(x, y, d === 'h' ? x + 1 : x, d === 'h' ? y : y + 1, h);
    if (g.kind === 'room') { const { x1, y1, x2, y2 } = g; if (x1 === x2 && y1 === y2) box(x1 * CELL - 0.15, y1 * CELL - 0.15, z, x1 * CELL + 0.15, y1 * CELL + 0.15, z + 1.4, solid, { glow: 1 }); else { pane(x1, y1, x2, y1, 2.7); pane(x2, y1, x2, y2, 2.7); pane(x1, y2, x2, y2, 2.7); pane(x1, y1, x1, y2, 2.7); } }
    if (g.kind === 'wall') { if (g.x1 === g.x2 && g.y1 === g.y2) box(g.x1 * CELL - 0.15, g.y1 * CELL - 0.15, z, g.x1 * CELL + 0.15, g.y1 * CELL + 0.15, z + 1.4, solid, { glow: 1 }); else pane(g.x1, g.y1, g.x2, g.y2, 2.7); }
    if (g.kind === 'porch') for (let x = g.x; x < g.x + g.w; x++) for (let y = g.y; y < g.y + g.h; y++) cell(x, y, base());
    if (g.kind === 'cells') for (const [x, y] of g.cells) cell(x, y, z);
    if (g.kind === 'erase') { for (const [x, y, d] of g.edges) face([[x, y, z], [d === 'h' ? x + 1 : x, d === 'h' ? y : y + 1, z], [d === 'h' ? x + 1 : x, d === 'h' ? y : y + 1, z + 2.75], [x, y, z + 2.75]].map((p) => [p[0] * CELL, p[1] * CELL, p[2]]), 'rgba(255,93,99,0.6)', { glow: 1, edge: '#ff5d63' }); for (const [x, y] of g.cells) cell(x, y, base()); for (const i of g.items || []) item(i, '#ff5d63'); }
    if (g.kind === 'stairs') for (let i = 0; i < g.len * 4; i++) { const u = (i + 0.5) / 4 - 0.5, dx = [1, 0, -1, 0][g.dir], dy = [0, 1, 0, -1][g.dir], x = (g.x + 0.5 + dx * u) * CELL, y = (g.y + 0.5 + dy * u) * CELL, r = CELL / 8, w = CELL * 0.42; face([[x - (dx ? r : w), y - (dy ? r : w)], [x + (dx ? r : w), y - (dy ? r : w)], [x + (dx ? r : w), y + (dy ? r : w)], [x - (dx ? r : w), y + (dy ? r : w)]].map(([a, b]) => [a, b, z + UP * (i + 1) / (g.len * 4)]), c, top); }
    if (g.kind === 'opening') for (const [x, y, d] of g.row || [[g.x, g.y, g.d]]) line(x, y, d, 2.3);
    if (g.kind === 'closet') line(g.x, g.y, g.d, 2.3);
    if (g.kind === 'plan') { const doc = P.parse(g.doc); if (doc) for (const e of P.analyse(doc)[0].edges.values()) line(e.x, e.y, e.d, 2.2); }
    if (g.kind === 'item') for (const i of g.items) item(i, solid);
  }
  let canvas, ctx;
  function draw() {
    if (!canvas) {
      canvas = document.createElement('canvas'); canvas.style.cssText = 'position:fixed;inset:0;width:100%;height:100%;z-index:-1';
      document.body.prepend(canvas); document.body.style.background = '#8fb3c4'; ctx = canvas.getContext('2d');
    }
    if (canvas.width !== innerWidth || canvas.height !== innerHeight) { canvas.width = innerWidth; canvas.height = innerHeight; }
    setView(); faces = [];
    ctx.fillStyle = '#6f9460'; ctx.fillRect(0, 0, canvas.width, canvas.height);
    const flat = (pts, fill, stroke, w) => { ctx.beginPath(); pts.map(project).forEach((p, i) => ctx[i ? 'lineTo' : 'moveTo'](p[0], p[1])); if (fill) { ctx.closePath(); ctx.fillStyle = fill; ctx.fill(); } if (stroke) { ctx.strokeStyle = stroke; ctx.lineWidth = w; ctx.stroke(); } };
    const W = LW * CELL, H = LH * CELL, px = innerHeight / 1080;
    flat([[-60, -12, 0], [W + 60, -12, 0], [W + 60, -4, 0], [-60, -4, 0]], '#4b4b50'); flat([[-60, -4, 0], [W + 60, -4, 0], [W + 60, -2, 0], [-60, -2, 0]], '#a3a099');
    for (let x = -60; x < W + 60; x += 5) flat([[x, -8.1, 0], [x + 2.5, -8.1, 0], [x + 2.5, -7.9, 0], [x, -7.9, 0]], '#d8d3a8');
    if (srv.edit) {
      for (const [x, y] of sim.blocked) flat([[x, y], [x + 1, y], [x + 1, y + 1], [x, y + 1]].map(([a, b]) => [a * CELL, b * CELL, 0]), 'rgba(214,60,66,0.6)');
      for (let x = 0; x <= LW; x++) flat([[x * CELL, 0, 0], [x * CELL, H, 0]], null, 'rgba(255,255,255,0.35)', px);
      for (let y = 0; y <= LH; y++) flat([[0, y * CELL, 0], [W, y * CELL, 0]], null, 'rgba(255,255,255,0.35)', px);
      flat([[0, 0, 0], [W, 0, 0], [W, H, 0], [0, H, 0], [0, 0, 0]], null, '#ffffff', 3.5 * px);
    }
    if (sim.doc) house(sim.doc);
    for (const [n, x, y] of sim.lit) if (n === sim.level) face([[x, y], [x + 1, y], [x + 1, y + 1], [x, y + 1]].map(([a, b]) => [a * CELL, b * CELL, levelZ(n) + 0.03]), 'rgba(255,196,60,0.75)', { z: 0, under: n * 2 + 1.5 });
    if (srv.edit && sim.ghost) ghost(sim.ghost);
    const order = (f) => (f.glow ? 3 : f.under !== undefined && f.under < 2 ? 0 : 1);
    faces.sort((a, b) => order(a) - order(b) || (order(a) === 0 ? a.under - b.under : (b.under ? 1e3 : b.z) - (a.under ? 1e3 : a.z)));
    for (const f of faces) {
      ctx.beginPath();
      if (f.blob) ctx.arc(f.s[0][0], f.s[0][1], f.blob, 0, 7); else { f.s.forEach((p, i) => ctx[i ? 'lineTo' : 'moveTo'](p[0], p[1])); ctx.closePath(); }
      ctx.fillStyle = f.color; ctx.fill();
      ctx.strokeStyle = f.edge || f.color; ctx.lineWidth = f.glow ? 2.5 * px : f.edge ? 1.2 * px : 0.7; if (!f.blob) ctx.stroke();
    }
  }
  function pointer(p) {
    if (!srv.edit) return { live: false };
    if (p.doc !== undefined) sim.doc = P.parse(p.doc);
    Object.assign(sim, { ghost: p.ghost || null, lit: p.lit || [], level: p.level, roof: p.roof, plan: p.view === 'plan', tool: p.tool });
    cam.yaw += p.look.dx * 0.004; cam.pitch = Math.max(0.25, Math.min(1.5, cam.pitch + p.look.dy * 0.004)); cam.far = Math.max(10, Math.min(80, cam.far * Math.pow(0.9, p.wheel)));
    const s = p.fast ? 0.9 : 0.4, y = sim.plan ? 0 : cam.yaw; for (const [k, a, b] of [['w', Math.sin(y), Math.cos(y)], ['s', -Math.sin(y), -Math.cos(y)], ['d', Math.cos(y), -Math.sin(y)], ['a', -Math.cos(y), Math.sin(y)]]) if (p.move.includes(k)) { cam.x += a * s; cam.y += b * s; }
    draw();
    return Object.assign({ live: true, camera: 'free', floor: 10 + base(), ready: true, blocked: sim.blocked, blockedrev: 1 }, pick(p.x, p.y));
  }
  // The pixel (0..1) of a point of the lot, in cells: tests aim with it.
  sim.screen = (x, y, z) => { setView(); const p = project([x * CELL, y * CELL, z === undefined ? levelZ(sim.level) : z]); return [Math.round(p[0]), Math.round(p[1])]; };
  sim.draw = draw;
  const on = {};
  sim.emit = (name, data) => (on['online.builder.' + name] || []).forEach((fn) => fn(data));
  window.msix = {
    on(name, fn) { (on[name] = on[name] || []).push(fn); },
    async request(name, params) {
      if (!P) boot();
      const m = name.replace('online.builder.', '');
      if (m === 'pointer') return pointer(params);
      if (!sim.doc) { sim.doc = P.empty(); if (at === 'built') { const d = P.place(P.preset(q.get('plan') || 'three'), LW, LH, LW / 2, LH / 2), n = P.pieces(d); srv.house = { text: P.text(d), pieces: n, paid: n * PRICE, rev: 3 }; sim.doc = d; } }
      sim.calls.push([m, params]);
      await sleep(q.get('slow') ? 700 : 5);
      const r = JSON.parse(JSON.stringify(METHODS[m](params)));
      if (!srv.edit) draw();
      return r;
    },
  };
})();
