// SixM Builder: the house document (v1) and everything that changes it. No page code here: the page (builder.js), the tests (node) and
// the stand-in game use this one file. The server checks the same rules in ../../plan.lua, the game in shared/house_plan.hpp;
// the fixtures in tests/data/house_plans hold the three together. The format is written down in docs/developers/BUILDER.md.
//
// Vertices (x, y) are whole numbers from the lot's front left corner, y grows away from the street. An edge is named by its lower
// vertex and "h" (towards +x) or "v" (towards +y). Side 0 of an edge is the cell before it (y - 1 or x - 1), side 1 the cell (x, y).
(function (root, make) {
  if (typeof module === 'object' && module.exports) module.exports = make();
  else root.HousePlan = make();
})(typeof self !== 'undefined' ? self : this, function () {
  'use strict';
  const LISTS = {
    base: ['low', 'raised', 'high'],
    outside: ['siding', 'stucco', 'cedar', 'brick', 'shingles', 'battens'],
    roof: ['slate', 'clay', 'metal', 'shingle'],
    rail: ['none', 'turned', 'square', 'iron'],
    door: ['solid', 'glass', 'mixed'],
    window: ['plain', 'frame', 'awning', 'shutters'],
    pitch: ['flat', 'low', 'steep'],
    eaves: ['none', 'narrow', 'wide'],
    walls: ['cream', 'sage', 'panelling', 'shiplap', 'wallpaper', 'darkwood', 'halftile', 'metro', 'greentile', 'splashback', 'concrete'],
    floor: ['oak', 'walnut', 'parquet', 'terracotta', 'checker', 'whitetile', 'concrete', 'carpet'],
    opening: ['door.single', 'door.double', 'door.french', 'door.front', 'door.sliding', 'door.way', 'door.garage',
      'window.double', 'window.picture', 'window.tall', 'window.small', 'window.narrow', 'window.sliding'],
    item: ['fence.picket', 'fence.iron', 'gate', 'path', 'hedge', 'tree.palm', 'tree.oak', 'bush', 'light.post', 'light.wall', 'mailbox'],
  };
  const DETAILS = ['rail', 'steps', 'door', 'window', 'pitch', 'eaves'];
  const LIMITS = { pieces: 780, bytes: 12288, items: 120, lotMin: 4, lotMax: 16, list: 600, far: 40 };
  // What each part costs of the piece limit. The generator builds with these numbers.
  const COST = { wallOut: 6, wallIn: 5, opening: 5, closet: 1, cell: 4, porch: 4, edge: 3, rail: 3, stairs: 1, base: 1, eaves: 1, trim: 1, steps: 4, item: 1, fence: 2 };
  const FINISH = { walls: 'cream', floor: 'oak' };
  const FLIPS = { 'door.single': 1, 'door.front': 1 };
  const ON_EDGE = { 'fence.picket': 1, 'fence.iron': 1, gate: 1, hedge: 1 };
  const DX = [1, 0, -1, 0], DY = [0, 1, 0, -1];
  const has = (list, v) => LISTS[list].indexOf(v) >= 0;
  const isDoor = (k) => k.slice(0, 5) === 'door.';
  const int = (v) => typeof v === 'number' && Number.isInteger(v) && Math.abs(v) <= LIMITS.far;
  const obj = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);
  const ek = (x, y, d) => x + ',' + y + ',' + d;
  const ck = (x, y) => x + ',' + y;
  const cmp = (a, b) => (a < b ? -1 : a > b ? 1 : 0);
  const quarter = (v) => Math.floor(v * 4 + 0.5) / 4;

  const level = () => ({ walls: [], openings: [], closets: [], porch: [], stairs: [], rooms: [] });
  function empty() {
    return { v: 1, base: 'raised', outside: 'siding', roof: 'slate',
      details: { rail: 'turned', steps: true, door: 'solid', window: 'frame', pitch: 'low', eaves: 'narrow' },
      levels: [level()], outside_items: [] };
  }
  const copy = (doc) => JSON.parse(JSON.stringify(doc));

  // ---- reading ---------------------------------------------------------------------------------------------------------
  // Says what is wrong with a document's shape ('' when nothing is): types, known names, how many. Rules about houses are issues().
  function shape(d) {
    if (!obj(d) || d.v !== 1) return 'version';
    for (const k of ['base', 'outside', 'roof']) if (!has(k, d[k])) return k;
    if (!obj(d.details)) return 'details';
    for (const k of DETAILS) if (k === 'steps' ? typeof d.details.steps !== 'boolean' : !has(k, d.details[k])) return k;
    if (!Array.isArray(d.levels) || d.levels.length < 1 || d.levels.length > 2) return 'levels';
    const list = (l, test) => Array.isArray(l) && l.length <= LIMITS.list && l.every(test);
    const edge = (e) => obj(e) && int(e.x) && int(e.y) && (e.d === 'h' || e.d === 'v');
    for (const l of d.levels) {
      if (!obj(l)) return 'levels';
      if (!list(l.walls, (w) => Array.isArray(w) && w.length === 4 && w.every(int) && (w[0] === w[2]) !== (w[1] === w[3]))) return 'walls';
      if (!list(l.openings, (o) => edge(o) && has('opening', o.k) && (o.flip === 0 || o.flip === 1))) return 'openings';
      if (!list(l.closets, (c) => edge(c) && (c.side === 0 || c.side === 1))) return 'closets';
      if (!list(l.porch, (p) => Array.isArray(p) && p.length === 4 && p.every(int) && p[2] >= 1 && p[3] >= 1)) return 'porch';
      if (!list(l.stairs, (s) => obj(s) && int(s.x) && int(s.y) && int(s.dir) && s.dir >= 0 && s.dir <= 3 && (s.len === 2 || s.len === 3))) return 'stairs';
      if (!list(l.rooms, (r) => obj(r) && int(r.x) && int(r.y) && has('walls', r.walls) && has('floor', r.floor))) return 'rooms';
    }
    const num = (v) => typeof v === 'number' && isFinite(v) && Math.abs(v) <= LIMITS.far;
    if (!list(d.outside_items, (i) => obj(i) && has('item', i.k) && num(i.x) && num(i.y) && Number.isInteger(i.rz) && Math.abs(i.rz) <= 3600)) return 'outside_items';
    return '';
  }
  function parse(text) {
    let d;
    try { d = JSON.parse(text); } catch (e) { return null; }
    return shape(d) ? null : clean(d);
  }

  // ---- edges, cells and rooms --------------------------------------------------------------------------------------------
  function edgesOf(walls) {
    const set = new Map();
    for (const [x1, y1, x2, y2] of walls) {
      if (y1 === y2) for (let x = Math.min(x1, x2); x < Math.max(x1, x2); x++) set.set(ek(x, y1, 'h'), { x, y: y1, d: 'h' });
      else for (let y = Math.min(y1, y2); y < Math.max(y1, y2); y++) set.set(ek(x1, y, 'v'), { x: x1, y, d: 'v' });
    }
    return set;
  }
  function runsOf(edges) {
    const out = [], list = [...edges.values()];
    for (const e of list) {
      const h = e.d === 'h';
      if (edges.has(ek(e.x - (h ? 1 : 0), e.y - (h ? 0 : 1), e.d))) continue;  // not the first of its run
      let n = 1;
      while (edges.has(ek(e.x + (h ? n : 0), e.y + (h ? 0 : n), e.d))) n++;
      out.push([e.x, e.y, e.x + (h ? n : 0), e.y + (h ? 0 : n)]);
    }
    return out.sort((a, b) => a[0] - b[0] || a[1] - b[1] || a[2] - b[2] || a[3] - b[3]);
  }
  const sideCell = (e, side) => (e.d === 'h' ? [e.x, side ? e.y : e.y - 1] : [side ? e.x : e.x - 1, e.y]);
  // The edge between a cell and its neighbour in direction dir.
  function between(x, y, dir) {
    if (dir === 0) return { x: x + 1, y, d: 'v' };
    if (dir === 1) return { x, y: y + 1, d: 'h' };
    return dir === 2 ? { x, y, d: 'v' } : { x, y, d: 'h' };
  }
  // The rooms of one level: cells that walls close off from the outside. Rooms come in the order of their first cell (y, then x).
  function roomsOf(edges) {
    const of = new Map(), rooms = [];
    if (!edges.size) return { of, rooms };
    let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity;
    for (const e of edges.values()) {
      x0 = Math.min(x0, e.x); y0 = Math.min(y0, e.y);
      x1 = Math.max(x1, e.x + (e.d === 'h' ? 1 : 0)); y1 = Math.max(y1, e.y + (e.d === 'v' ? 1 : 0));
    }
    const flood = (sx, sy, id) => {
      const cells = [[sx, sy]];
      of.set(ck(sx, sy), id);
      for (let n = 0; n < cells.length; n++) {
        const [x, y] = cells[n];
        for (let dir = 0; dir < 4; dir++) {
          const nx = x + DX[dir], ny = y + DY[dir], b = between(x, y, dir);
          if (nx < x0 - 1 || ny < y0 - 1 || nx > x1 || ny > y1 || of.has(ck(nx, ny)) || edges.has(ek(b.x, b.y, b.d))) continue;
          of.set(ck(nx, ny), id);
          cells.push([nx, ny]);
        }
      }
      return cells;
    };
    flood(x0 - 1, y0 - 1, -1);
    for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) if (!of.has(ck(x, y))) rooms.push({ x, y, cells: flood(x, y, rooms.length) });
    for (const [k, v] of of) if (v < 0) of.delete(k);
    return { of, rooms };
  }
  function analyse(doc) {
    return doc.levels.map((l) => {
      const edges = edgesOf(l.walls), r = roomsOf(edges);
      const opening = new Map(l.openings.map((o) => [ek(o.x, o.y, o.d), o]));
      const porch = new Set();
      for (const [x, y, w, h] of l.porch) for (let j = 0; j < h; j++) for (let i = 0; i < w; i++) porch.add(ck(x + i, y + j));
      return { edges, of: r.of, rooms: r.rooms, opening, porch };
    });
  }
  const roomAt = (L, x, y) => (L && L.of.has(ck(x, y)) ? L.of.get(ck(x, y)) : -1);
  function finishes(doc, A) {  // per level, per room: {walls, floor}
    return doc.levels.map((l, n) => {
      const out = A[n].rooms.map(() => null);
      for (const r of l.rooms) {
        const id = roomAt(A[n], r.x, r.y);
        if (id >= 0 && !out[id]) out[id] = { walls: r.walls, floor: r.floor };
      }
      return out.map((f) => f || { walls: FINISH.walls, floor: FINISH.floor });
    });
  }

  // ---- the canonical form ------------------------------------------------------------------------------------------------
  function rects(cells) {  // a set of "x,y" cut into rectangles: scan y then x, the longest run, then whole rows down
    const left = new Set(cells), out = [];
    const order = [...left].map((k) => k.split(',').map(Number)).sort((a, b) => a[1] - b[1] || a[0] - b[0]);
    for (const [x, y] of order) {
      if (!left.has(ck(x, y))) continue;
      let w = 1, h = 1;
      while (left.has(ck(x + w, y))) w++;
      const row = (j) => { for (let i = 0; i < w; i++) if (!left.has(ck(x + i, j))) return false; return true; };
      while (row(y + h)) h++;
      for (let j = 0; j < h; j++) for (let i = 0; i < w; i++) left.delete(ck(x + i, y + j));
      out.push([x, y, w, h]);
    }
    return out;
  }
  const byEdge = (a, b) => a.x - b.x || a.y - b.y || cmp(a.d, b.d);
  function clean(doc) {
    const out = { v: 1, base: doc.base, outside: doc.outside, roof: doc.roof, details: {}, levels: [], outside_items: [] };
    for (const k of DETAILS) out.details[k] = doc.details[k];
    doc.levels.forEach((l, n) => {
      const edges = edgesOf(l.walls), c = level();
      if (n === 1 && !edges.size) return;
      c.walls = runsOf(edges);
      const open = new Map(), closet = new Map(), stairs = new Map();
      for (const o of l.openings) if (edges.has(ek(o.x, o.y, o.d))) open.set(ek(o.x, o.y, o.d), { x: o.x, y: o.y, d: o.d, k: o.k, flip: FLIPS[o.k] ? o.flip : 0 });
      for (const o of l.closets) if (edges.has(ek(o.x, o.y, o.d)) && !open.has(ek(o.x, o.y, o.d))) closet.set(ek(o.x, o.y, o.d), { x: o.x, y: o.y, d: o.d, side: o.side });
      c.openings = [...open.values()].sort(byEdge);
      c.closets = [...closet.values()].sort(byEdge);
      if (n === 0) {
        const cells = new Set();
        for (const [x, y, w, h] of l.porch) for (let j = 0; j < h; j++) for (let i = 0; i < w; i++) cells.add(ck(x + i, y + j));
        c.porch = rects(cells);
        for (const s of l.stairs) stairs.set(ck(s.x, s.y), { x: s.x, y: s.y, dir: s.dir, len: s.len });
        c.stairs = [...stairs.values()].sort((a, b) => a.x - b.x || a.y - b.y);
      }
      const R = roomsOf(edges), done = new Map();
      for (const r of l.rooms) {
        const id = R.of.has(ck(r.x, r.y)) ? R.of.get(ck(r.x, r.y)) : -1;
        if (id >= 0 && !done.has(id)) done.set(id, r);
      }
      R.rooms.forEach((r, id) => {
        const f = done.get(id);
        if (f && (f.walls !== FINISH.walls || f.floor !== FINISH.floor)) c.rooms.push({ x: r.x, y: r.y, walls: f.walls, floor: f.floor });
      });
      out.levels.push(c);
    });
    const items = new Map();
    for (const i of doc.outside_items) {
      const turn = i.k === 'path' ? 1 : ON_EDGE[i.k] ? 180 : 360;
      const o = { k: i.k, x: quarter(i.x), y: quarter(i.y), rz: ((i.rz % turn) + turn) % turn };
      items.set([o.k, o.x, o.y, o.rz].join(), o);
    }
    out.outside_items = [...items.values()].sort((a, b) => cmp(a.k, b.k) || a.x - b.x || a.y - b.y || a.rz - b.rz);
    return out;
  }
  const same = (a, b) => text(a) === text(b);
  function text(doc) { return JSON.stringify(doc); }  // of a clean document: its keys are in the format's order

  // ---- what is wrong with a house ------------------------------------------------------------------------------------------
  const stairCells = (s) => { const c = []; for (let i = 0; i < s.len; i++) c.push([s.x + DX[s.dir] * i, s.y + DY[s.dir] * i]); return c; };
  function issues(doc, w, h, A) {
    A = A || analyse(doc);
    const out = [];
    const add = (code, lev, x, y) => out.push({ code, level: lev, x, y });
    const inside = (x, y) => x >= 0 && y >= 0 && x < w && y < h;
    const top = A[1], ground = A[0];
    doc.levels.forEach((l, n) => {
      const L = A[n];
      for (const r of l.walls) if (r[0] < 0 || r[1] < 0 || r[2] > w || r[3] > h) add('outside_lot', n, r[0], r[1]);
      const doored = L.rooms.map(() => false);
      let way = false;
      for (const o of l.openings) {
        if (!isDoor(o.k)) continue;
        const a = roomAt(L, ...sideCell(o, 0)), b = roomAt(L, ...sideCell(o, 1));
        if (a >= 0) doored[a] = true;
        if (b >= 0) doored[b] = true;
        if ((a >= 0) !== (b >= 0)) { way = true; if (n === 1) add('door_drop', 1, o.x, o.y); }
      }
      for (const c of l.closets) if (roomAt(L, ...sideCell(c, c.side)) < 0) add('closet_no_room', n, c.x, c.y);
      if (n === 0) {
        if (L.rooms.length && !way) add('no_way_in', 0, L.rooms[0].x, L.rooms[0].y);
        for (const k of L.porch) {
          const [x, y] = k.split(',').map(Number);
          if (!inside(x, y)) add('outside_lot', 0, x, y);
          if (L.of.has(k)) add('porch_inside', 0, x, y);
        }
      } else {
        for (const e of L.edges.values()) if (roomAt(ground, ...sideCell(e, 0)) < 0 && roomAt(ground, ...sideCell(e, 1)) < 0) add('no_support', 1, e.x, e.y);
        for (const r of L.rooms) for (const [x, y] of r.cells) if (roomAt(ground, x, y) < 0) add('no_support', 1, x, y);
      }
      // Stairs belong to level 0; the level above has a hole over them.
      let good = 0;
      const used = new Set();
      for (const s of doc.levels[0].stairs) {
        const cells = stairCells(s), all = cells.concat([[s.x + DX[s.dir] * s.len, s.y + DY[s.dir] * s.len]]);
        const joined = (M, list) => {
          if (!M) return -1;
          const id = roomAt(M, list[0][0], list[0][1]);
          for (let i = 0; id >= 0 && i < list.length; i++) {
            if (roomAt(M, list[i][0], list[i][1]) !== id) return -1;
            const b = i && between(list[i - 1][0], list[i - 1][1], s.dir);
            if (b && M.edges.has(ek(b.x, b.y, b.d))) return -1;
          }
          return id;
        };
        const below = joined(ground, cells), above = joined(top, all);
        if (n === 0) {
          if (cells.some(([x, y]) => !inside(x, y))) add('outside_lot', 0, s.x, s.y);
          if (below < 0) add('stairs_wall', 0, s.x, s.y);
          if (above < 0) add('stairs_no_floor', 0, s.x, s.y);
          if (cells.some(([x, y]) => used.has(ck(x, y)))) add('stairs_overlap', 0, s.x, s.y);
        }
        for (const [x, y] of cells) used.add(ck(x, y));
        if (n === 1 && below >= 0 && above >= 0) { good++; doored[above] = true; }
      }
      const blocked = (e, side) => used.has(ck(...sideCell(e, side)));
      for (const o of l.openings) if (isDoor(o.k) && (blocked(o, 0) || blocked(o, 1))) add('door_stairs', n, o.x, o.y);
      for (const c of l.closets) if (blocked(c, c.side)) add('door_stairs', n, c.x, c.y);
      if (n === 1 && L.rooms.length && !good) add('no_stairs', 1, L.rooms[0].x, L.rooms[0].y);
      L.rooms.forEach((r, id) => { if (!doored[id]) add('room_no_door', n, r.x, r.y); });
    });
    for (const i of doc.outside_items) {
      if (i.x < 0 || i.y < 0 || i.x > w || i.y > h) add('outside_lot', 0, Math.floor(i.x), Math.floor(i.y));
      const e = 0.01;
      if ([[-e, -e], [e, -e], [-e, e], [e, e]].every(([a, b]) => roomAt(ground, Math.floor(i.x + a), Math.floor(i.y + b)) >= 0)) add('item_inside', 0, Math.floor(i.x), Math.floor(i.y));
    }
    if (doc.outside_items.length > LIMITS.items) add('too_many_items', 0, 0, 0);
    if (pieces(doc, A) > LIMITS.pieces) add('too_many_pieces', 0, 0, 0);
    if (text(doc).length > LIMITS.bytes) add('too_big', 0, 0, 0);
    return out.sort((a, b) => a.level - b.level || a.y - b.y || a.x - b.x || cmp(a.code, b.code));
  }
  function pieces(doc, A) {
    A = A || analyse(doc);
    const D = doc.details;
    let n = 0;
    doc.levels.forEach((l, lev) => {
      const L = A[lev], above = A[lev + 1];
      for (const e of L.edges.values()) {
        const a = roomAt(L, ...sideCell(e, 0)) >= 0, b = roomAt(L, ...sideCell(e, 1)) >= 0;
        if (a && b) { n += COST.wallIn; continue; }
        n += COST.wallOut;
        if (lev === 0) n += COST.base;
        if (a !== b) {  // only where this room has the roof over it
          const c = sideCell(e, a ? 0 : 1);
          if (roomAt(above, ...c) < 0) n += COST.eaves;
        }
      }
      for (const o of l.openings) {
        n += COST.opening + (!isDoor(o.k) && (D.window === 'awning' || D.window === 'shutters') ? COST.trim : 0);
        if (D.steps && lev === 0 && isDoor(o.k) && roomAt(L, ...sideCell(o, 0)) >= 0 !== roomAt(L, ...sideCell(o, 1)) >= 0) n += COST.steps;
      }
      n += l.closets.length * COST.closet + l.stairs.length * COST.stairs;
      for (const r of L.rooms) n += COST.cell * r.cells.length;
      for (const k of L.porch) {
        n += COST.porch;
        const [x, y] = k.split(',').map(Number);
        for (let dir = 0; dir < 4; dir++) {
          const b = between(x, y, dir);
          if (!L.porch.has(ck(x + DX[dir], y + DY[dir])) && !L.edges.has(ek(b.x, b.y, b.d))) n += COST.edge + (D.rail === 'none' ? 0 : COST.rail);
        }
      }
    });
    for (const i of doc.outside_items) n += i.k === 'fence.picket' || i.k === 'gate' ? COST.fence : COST.item;
    return n;
  }

  // ---- changing it ----------------------------------------------------------------------------------------------------------
  // Every change takes a clean document and gives a new clean one. Finishes stay with the cells they were on.
  function rewall(doc, n, change) {
    const before = analyse(doc)[n], was = finishes(doc, analyse(doc))[n], out = copy(doc), l = out.levels[n];
    const edges = edgesOf(l.walls);
    change(edges);
    l.walls = runsOf(edges);
    l.rooms = [];
    const R = roomsOf(edges);
    for (const r of R.rooms) {
      const c = r.cells.slice().sort((a, b) => a[1] - b[1] || a[0] - b[0]).find(([x, y]) => roomAt(before, x, y) >= 0);
      const f = c ? was[roomAt(before, c[0], c[1])] : FINISH;
      l.rooms.push({ x: r.x, y: r.y, walls: f.walls, floor: f.floor });
    }
    if (n === 0) {  // a porch gives way to a room, a yard to a house
      const cells = analyse(out)[0].porch;
      for (const k of [...cells]) if (R.of.has(k)) cells.delete(k);
      l.porch = rects(cells);
      const in_ = (i) => [[-0.01, -0.01], [0.01, -0.01], [-0.01, 0.01], [0.01, 0.01]].every(([a, b]) => R.of.has(ck(Math.floor(i.x + a), Math.floor(i.y + b))));
      out.outside_items = out.outside_items.filter((i) => !in_(i));
    }
    l.closets = l.closets.filter((c) => R.of.has(ck(...sideCell(c, c.side))));
    return dropStairs(clean(out));
  }
  function dropStairs(doc) {  // stairs that no longer stand in one room or lead anywhere go
    if (!doc.levels[0].stairs.length) return doc;
    const bad = new Set(issues(doc, LIMITS.far, LIMITS.far).filter((i) => i.code === 'stairs_wall' || i.code === 'stairs_no_floor').map((i) => ck(i.x, i.y)));
    if (!bad.size) return doc;
    const out = copy(doc);
    out.levels[0].stairs = out.levels[0].stairs.filter((s) => !bad.has(ck(s.x, s.y)));
    return clean(out);
  }
  function addRun(edges, x1, y1, x2, y2) { for (const [k, e] of edgesOf([[x1, y1, x2, y2]])) edges.set(k, e); }
  function drawRoom(doc, n, x1, y1, x2, y2) {
    if (x1 === x2 || y1 === y2 || !doc.levels[n]) return doc;
    return rewall(doc, n, (e) => { addRun(e, x1, y1, x2, y1); addRun(e, x1, y2, x2, y2); addRun(e, x1, y1, x1, y2); addRun(e, x2, y1, x2, y2); });
  }
  function drawWall(doc, n, x1, y1, x2, y2) {
    if ((x1 === x2) === (y1 === y2) || !doc.levels[n]) return doc;
    return rewall(doc, n, (e) => addRun(e, x1, y1, x2, y2));
  }
  /// what: {edges: [[x, y, d]], cells: [[x, y]]}: walls taken down; a porch or stairs on a cell go too.
  function erase(doc, n, what) {
    if (!doc.levels[n]) return doc;
    let out = doc;
    const edges = (what.edges || []).filter(([x, y, d]) => edgesOf(out.levels[n].walls).has(ek(x, y, d)));
    if (edges.length) out = rewall(out, n, (e) => edges.forEach(([x, y, d]) => e.delete(ek(x, y, d))));
    if (n === 0 && what.cells && what.cells.length) {
      out = copy(out);
      const cells = analyse(out)[0].porch, hit = new Set(what.cells.map(([x, y]) => ck(x, y)));
      for (const k of hit) cells.delete(k);
      out.levels[0].porch = rects(cells);
      out.levels[0].stairs = out.levels[0].stairs.filter((s) => !stairCells(s).some(([x, y]) => hit.has(ck(x, y))));
      out = clean(out);
    }
    return out;
  }
  function porch(doc, x, y, w, h) {
    const out = copy(doc);
    out.levels[0].porch.push([x, y, w, h]);
    return clean(out);
  }
  function addFloor(doc) {
    if (doc.levels.length > 1) return doc;
    const out = copy(doc), L = analyse(doc)[0], up = level(), edges = new Map();
    for (const [k, e] of L.edges) if ((roomAt(L, ...sideCell(e, 0)) >= 0) !== (roomAt(L, ...sideCell(e, 1)) >= 0)) edges.set(k, e);
    if (!edges.size) return doc;
    up.walls = runsOf(edges);
    out.levels.push(up);
    return clean(out);
  }
  function removeFloor(doc) {
    if (doc.levels.length < 2) return doc;
    const out = copy(doc);
    out.levels.length = 1;
    return dropStairs(clean(out));
  }
  function stairs(doc, x, y, dir, len) {
    const out = copy(doc.levels.length > 1 ? doc : addFloor(doc));
    out.levels[0].stairs = out.levels[0].stairs.filter((s) => !(s.x === x && s.y === y));
    out.levels[0].stairs.push({ x, y, dir, len });
    return clean(out);
  }
  const outer = (L, e) => (roomAt(L, ...sideCell(e, 0)) >= 0) !== (roomAt(L, ...sideCell(e, 1)) >= 0);
  /// The door that suits a wall: a front door to the outside, a single door between rooms.
  const suitable = (doc, n, e) => (outer(analyse(doc)[n], e) ? 'door.front' : 'door.single');
  /// A click on a wall: the opening; again: the other side (single and front doors); again: gone. kind '' takes out what is there.
  function opening(doc, n, e, kind) {
    const l = doc.levels[n];
    if (!l || !edgesOf(l.walls).has(ek(e.x, e.y, e.d))) return doc;
    const out = copy(doc), L = out.levels[n], here = (o) => o.x === e.x && o.y === e.y && o.d === e.d;
    const old = L.openings.find(here);
    if (kind === 'suitable') kind = suitable(doc, n, e);
    L.openings = L.openings.filter((o) => !here(o));
    if (kind === '') L.closets = L.closets.filter((o) => !here(o));
    else if (!old || old.k !== kind) L.openings.push({ x: e.x, y: e.y, d: e.d, k: kind, flip: 0 });
    else if (FLIPS[kind] && old.flip === 0) L.openings.push({ x: e.x, y: e.y, d: e.d, k: kind, flip: 1 });
    return clean(out);
  }
  /// The wall edges in one line from a to b.
  function along(a, b) {
    const out = [], h = a.d === 'h';
    if (b.d !== a.d || (h ? a.y !== b.y : a.x !== b.x)) return [{ x: a.x, y: a.y, d: a.d }];
    const s = h ? a.x : a.y, t = h ? b.x : b.y;
    for (let i = s; i !== t + Math.sign(t - s || 1); i += Math.sign(t - s || 1)) out.push(h ? { x: i, y: a.y, d: 'h' } : { x: a.x, y: i, d: 'v' });
    return out;
  }
  function windows(doc, n, edges, kind) {  // a drag: a window in each wall of the line that has no door
    const out = copy(doc), L = out.levels[n], walls = edgesOf(L.walls);
    for (const e of edges) {
      if (!walls.has(ek(e.x, e.y, e.d)) || L.openings.some((o) => o.x === e.x && o.y === e.y && o.d === e.d && isDoor(o.k))) continue;
      L.openings.push({ x: e.x, y: e.y, d: e.d, k: kind, flip: 0 });
    }
    return clean(out);
  }
  function closet(doc, n, e, side) {
    if (!doc.levels[n]) return doc;
    const out = copy(doc), L = out.levels[n], here = (o) => o.x === e.x && o.y === e.y && o.d === e.d;
    const old = L.closets.find(here);
    L.closets = L.closets.filter((o) => !here(o));
    if (!old || old.side !== side) { L.openings = L.openings.filter((o) => !here(o)); L.closets.push({ x: e.x, y: e.y, d: e.d, side }); }
    return clean(out);
  }
  /// The finish of the room at a cell (or of every room when x is null): f = {walls?, floor?}.
  function finish(doc, n, x, y, f) {
    const A = analyse(doc), F = finishes(doc, A), out = copy(doc);
    out.levels.forEach((l, m) => {
      const id = x === null ? -2 : m === n ? roomAt(A[m], x, y) : -1;
      l.rooms = A[m].rooms.map((r, i) => {
        const on = id === -2 || id === i;
        return { x: r.x, y: r.y, walls: on && f.walls || F[m][i].walls, floor: on && f.floor || F[m][i].floor };
      });
    });
    return clean(out);
  }
  function style(doc, key, value) {
    const out = copy(doc);
    if (DETAILS.indexOf(key) >= 0) out.details[key] = value; else out[key] = value;
    return shape(out) ? doc : clean(out);
  }
  // Outside: one fence, gate or hedge per edge, one path per cell; the others stand where they are put.
  function putItems(doc, list) {
    const out = copy(doc);
    for (const i of list) {
      const spot = (o) => o.x === i.x && o.y === i.y && (ON_EDGE[i.k] ? ON_EDGE[o.k] : o.k === i.k);
      out.outside_items = out.outside_items.filter((o) => !spot(o));
      out.outside_items.push({ k: i.k, x: i.x, y: i.y, rz: i.rz || 0 });
    }
    return clean(out);
  }
  function itemsNear(doc, x, y, r) {
    return doc.outside_items.map((i) => ({ i, d: Math.hypot(i.x - x, i.y - y) })).filter((o) => o.d <= r).sort((a, b) => a.d - b.d).map((o) => o.i);
  }
  function takeItems(doc, list) {
    const out = copy(doc), gone = new Set(list.map((i) => [i.k, i.x, i.y, i.rz].join()));
    out.outside_items = out.outside_items.filter((i) => !gone.has([i.k, i.x, i.y, i.rz].join()));
    return clean(out);
  }

  // ---- moving the whole drawing ------------------------------------------------------------------------------------------------
  // One map for vertices; edges, cells, sides and directions follow from it. rot: a quarter turn to the left; else left and right swap.
  function remap(doc, rot) {
    const out = copy(doc);
    const V = rot ? (x, y) => [-y, x] : (x, y) => [-x, y];
    const C = rot ? (x, y) => [-y - 1, x] : (x, y) => [-x - 1, y];
    const E = (e) => {
      if (rot) return e.d === 'h' ? { x: -e.y, y: e.x, d: 'v', swap: true } : { x: -e.y - 1, y: e.x, d: 'h', swap: false };
      return e.d === 'h' ? { x: -e.x - 1, y: e.y, d: 'h', swap: false } : { x: -e.x, y: e.y, d: 'v', swap: true };
    };
    for (const l of out.levels) {
      l.walls = l.walls.map(([a, b, c, d]) => {
        const [p, q] = V(a, b), [r, s] = V(c, d);
        return [Math.min(p, r), Math.min(q, s), Math.max(p, r), Math.max(q, s)];
      });
      l.openings = l.openings.map((o) => { const e = E(o); return { x: e.x, y: e.y, d: e.d, k: o.k, flip: e.swap ? 1 - o.flip : o.flip }; });
      l.closets = l.closets.map((o) => { const e = E(o); return { x: e.x, y: e.y, d: e.d, side: e.swap ? 1 - o.side : o.side }; });
      l.porch = l.porch.map(([x, y, w, h]) => {
        const [a, b] = C(x, y), [c, d] = C(x + w - 1, y + h - 1);
        return [Math.min(a, c), Math.min(b, d), Math.abs(a - c) + 1, Math.abs(b - d) + 1];
      });
      l.stairs = l.stairs.map((s) => { const [x, y] = C(s.x, s.y); return { x, y, dir: rot ? (s.dir + 1) % 4 : [2, 1, 0, 3][s.dir], len: s.len }; });
      l.rooms = l.rooms.map((r) => { const [x, y] = C(r.x, r.y); return { x, y, walls: r.walls, floor: r.floor }; });
    }
    out.outside_items = out.outside_items.map((i) => { const [x, y] = V(i.x, i.y); return { k: i.k, x: x + 0, y: y + 0, rz: rot ? i.rz + 270 : 360 - i.rz }; });
    return out;
  }
  function bounds(doc) {
    let b = null;
    const add = (x, y) => { b = b ? [Math.min(b[0], x), Math.min(b[1], y), Math.max(b[2], x), Math.max(b[3], y)] : [x, y, x, y]; };
    for (const l of doc.levels) {
      for (const [x1, y1, x2, y2] of l.walls) { add(x1, y1); add(x2, y2); }
      for (const [x, y, w, h] of l.porch) { add(x, y); add(x + w, y + h); }
    }
    for (const i of doc.outside_items) { add(Math.floor(i.x), Math.floor(i.y)); add(Math.ceil(i.x), Math.ceil(i.y)); }
    return b;
  }
  function shift(doc, dx, dy) {
    const out = copy(doc), m = (o) => { o.x += dx; o.y += dy; };
    for (const l of out.levels) {
      l.walls = l.walls.map(([a, b, c, d]) => [a + dx, b + dy, c + dx, d + dy]);
      l.porch = l.porch.map(([x, y, w, h]) => [x + dx, y + dy, w, h]);
      l.openings.forEach(m); l.closets.forEach(m); l.stairs.forEach(m); l.rooms.forEach(m);
    }
    out.outside_items.forEach(m);
    return clean(out);
  }
  /// Moves a drawing so that its middle is as near (cx, cy) as the lot allows; null when it is larger than the lot.
  function place(doc, w, h, cx, cy, near) {
    near = near || Math.round;
    const b = bounds(doc);
    if (!b) return clean(doc);
    const bw = b[2] - b[0], bh = b[3] - b[1];
    if (bw > w || bh > h) return null;
    const x = Math.max(0, Math.min(w - bw, near(cx - bw / 2))), y = Math.max(0, Math.min(h - bh, near(cy - bh / 2)));
    return shift(doc, x - b[0], y - b[1]);
  }
  function turned(doc, w, h, rot) {
    const b = bounds(doc);
    if (!b) return doc;
    // Half cells go up for a wide drawing and down for a deep one: four quarter turns end where they began.
    return place(remap(doc, rot), w, h, (b[0] + b[2]) / 2, (b[1] + b[3]) / 2, rot && b[2] - b[0] > b[3] - b[1] ? Math.floor : Math.ceil);
  }
  const rotate = (doc, w, h) => turned(doc, w, h, true);
  const mirror = (doc, w, h) => turned(doc, w, h, false);

  // ---- ready-made plans ---------------------------------------------------------------------------------------------------------
  // rooms: [x, y, w, h, walls, floor]; open: "kind x y d"; the street is below y = 0. Only the drawing: the house's style stays.
  const PRESETS = [
    { id: 'empty', label: 'Empty lot' },
    { id: 'one', label: 'One room', rooms: [[0, 0, 3, 2, 'cream', 'oak']],
      open: ['door.front 1 0 h', 'window.double 0 0 h', 'window.double 2 0 h', 'window.picture 1 2 h', 'window.tall 0 1 v', 'window.tall 3 1 v'] },
    { id: 'two', label: 'Two rooms', rooms: [[0, 0, 3, 3, 'cream', 'oak'], [3, 0, 2, 3, 'sage', 'carpet']],
      open: ['door.front 1 0 h', 'door.single 3 1 v', 'window.double 2 0 h', 'window.double 4 0 h', 'window.picture 1 3 h', 'window.double 3 3 h', 'window.tall 0 1 v'] },
    { id: 'three', label: 'Three rooms', rooms: [[0, 0, 3, 4, 'cream', 'oak'], [3, 0, 2, 2, 'sage', 'carpet'], [3, 2, 2, 2, 'halftile', 'terracotta']],
      open: ['door.front 1 0 h', 'door.single 3 1 v', 'door.single 3 2 v', 'window.double 2 0 h', 'window.double 4 0 h', 'window.picture 1 4 h', 'window.small 4 4 h', 'window.tall 0 2 v', 'window.double 5 1 v'] },
    { id: 'porch', label: 'Corner porch', rooms: [[0, 1, 3, 3, 'darkwood', 'oak'], [3, 0, 2, 4, 'cream', 'carpet']], porch: [[0, 0, 3, 1]],
      open: ['door.front 1 1 h', 'door.french 3 0 v', 'door.single 3 2 v', 'window.double 0 1 h', 'window.double 4 0 h', 'window.picture 1 4 h', 'window.double 4 4 h', 'window.double 5 1 v', 'window.tall 0 2 v'] },
    { id: 'ell', label: 'L-shaped', rooms: [[0, 0, 3, 5, 'cream', 'oak'], [3, 3, 3, 2, 'sage', 'carpet']],
      open: ['door.front 1 0 h', 'door.single 3 3 v', 'window.double 0 0 h', 'window.picture 3 1 v', 'window.double 4 3 h', 'window.double 4 5 h', 'window.tall 0 1 v', 'window.tall 0 3 v', 'window.double 6 4 v'] },
    { id: 'tee', label: 'T-shaped', rooms: [[0, 2, 6, 3, 'cream', 'oak'], [2, 0, 2, 2, 'darkwood', 'terracotta']],
      open: ['door.front 2 0 h', 'door.double 3 2 h', 'window.double 0 2 h', 'window.double 5 2 h', 'window.tall 2 1 v', 'window.tall 4 1 v', 'window.picture 1 5 h', 'window.picture 4 5 h', 'window.double 0 3 v', 'window.double 6 3 v'] },
    { id: 'floors', label: 'Two floors', rooms: [[0, 0, 4, 4, 'cream', 'oak']], up: [[0, 0, 4, 2, 'sage', 'carpet'], [0, 2, 4, 2, 'cream', 'oak']],
      stairs: [[1, 3, 0, 2]], open: ['door.front 2 0 h', 'window.double 0 0 h', 'window.double 3 0 h', 'window.double 0 1 v', 'window.picture 4 1 v'],
      openUp: ['door.single 1 2 h', 'window.double 0 0 h', 'window.double 3 0 h', 'window.double 0 2 v', 'window.double 4 2 v'] },
    { id: 'garage', label: 'Garage', rooms: [[0, 0, 2, 3, 'concrete', 'concrete']],
      open: ['door.garage 0 0 h', 'door.garage 1 0 h', 'door.single 2 1 v', 'window.small 0 3 h', 'window.small 1 3 h'] },
    { id: 'workshop', label: 'Workshop', rooms: [[0, 0, 3, 3, 'concrete', 'concrete'], [3, 1, 1, 2, 'halftile', 'terracotta']],
      open: ['door.garage 0 0 h', 'door.garage 2 0 h', 'door.single 3 2 v', 'door.front 3 0 v', 'window.small 0 3 h', 'window.small 2 3 h', 'window.small 3 3 h', 'window.sliding 0 1 v'] },
  ];
  function preset(id, from) {
    const p = PRESETS.find((q) => q.id === id), out = copy(from || empty());
    if (!p) return null;
    out.levels = [level()]; out.outside_items = [];
    const fill = (l, rooms, open) => {
      for (const [x, y, w, h, walls, floor] of rooms) {
        l.walls.push([x, y, x + w, y], [x, y + h, x + w, y + h], [x, y, x, y + h], [x + w, y, x + w, y + h]);
        l.rooms.push({ x, y, walls, floor });
      }
      for (const o of open || []) { const [k, x, y, d] = o.split(' '); l.openings.push({ x: +x, y: +y, d, k, flip: 0 }); }
    };
    if (p.rooms) fill(out.levels[0], p.rooms, p.open);
    for (const r of p.porch || []) out.levels[0].porch.push(r.slice());
    for (const [x, y, dir, len] of p.stairs || []) out.levels[0].stairs.push({ x, y, dir, len });
    if (p.up) { out.levels.push(level()); fill(out.levels[1], p.up, p.openUp); }
    return clean(out);
  }

  return { LISTS, DETAILS, LIMITS, COST, FINISH, FLIPS, ON_EDGE, PRESETS, empty, copy, shape, parse, clean, text, same, analyse, finishes, issues, pieces,
    roomAt, sideCell, between, edgesOf, stairCells, isDoor, outer, suitable, drawRoom, drawWall, erase, porch, addFloor, removeFloor, stairs, opening, along,
    windows, closet, finish, style, putItems, takeItems, itemsNear, bounds, shift, place, rotate, mirror, preset };
});
