// SixM Builder: the pictures on the cards, drawn here from lines and squares (no image files). Every picture is an SVG of 96 x 64.
// `plan` draws a whole drawing from above, so a ready-made plan's card is always what you get.
(function (root, make) {
  if (typeof module === 'object' && module.exports) module.exports = make(require('./plan.js'));
  else root.HouseCards = make(root.HousePlan);
})(typeof self !== 'undefined' ? self : this, function (P) {
  'use strict';
  // What the game has for each name of a drawing (the first kit, builder-1224/notes-game.md): several names look the same there. The page
  // shows one card for each look (SHOWN: its name in the drawing, the label); the other names stay valid in drawings.
  const LOOK = {
    outside: { siding: 'slats', stucco: 'plaster', cedar: 'wood', shingles: 'wood', brick: 'stone', battens: 'travertine' },
    roof: { slate: 'stone', metal: 'stone', clay: 'travertine', shingle: 'wood' },
    walls: { cream: 'plaster', wallpaper: 'plaster', sage: 'tint', greentile: 'tint', panelling: 'travertine', darkwood: 'wood', shiplap: 'slats', halftile: 'half', metro: 'travertine', splashback: 'stone', concrete: 'stone' },
    floor: { oak: 'wood', walnut: 'wood', parquet: 'wood', terracotta: 'travertine', whitetile: 'travertine', checker: 'travertine', concrete: 'stone', carpet: 'plain' },
  };
  const SHOWN = {
    outside: [['stucco', 'Plaster'], ['siding', 'Slats'], ['cedar', 'Dark wood'], ['brick', 'Stone'], ['battens', 'Travertine']],
    roof: [['slate', 'Stone'], ['clay', 'Travertine'], ['shingle', 'Dark wood']],
    walls: [['cream', 'Plaster'], ['sage', 'Plaster 2'], ['shiplap', 'Slats'], ['darkwood', 'Dark wood'], ['halftile', 'Half stone'], ['metro', 'Travertine'], ['concrete', 'Stone']],
    floor: [['oak', 'Dark wood'], ['terracotta', 'Travertine'], ['concrete', 'Stone'], ['carpet', 'Plain']],
  };
  const TONE = { plaster: '#ece8df', tint: '#cdc8bc', slats: '#e2ddd1', wood: '#4a382e', stone: '#8d8e8c', travertine: '#d6c5a6', half: '#e0d6c2', plain: '#b7b0a4' };
  const COLOR = {};
  for (const list in LOOK) { COLOR[list] = {}; for (const id in LOOK[list]) COLOR[list][id] = TONE[LOOK[list][id]]; }
  const W = 96, H = 64, INK = '#0d0d0f', LINE = '#f4f4f5', DIM = '#6b6b76', PINK = '#ff3d8b', GLASS = '#a9d6e6', WOOD = '#b77a48', SUN = '#ffb444', GREEN = '#5f9a5c', BACK = '#2c2c33';
  const svg = (body, back) => `<svg viewBox="0 0 ${W} ${H}" preserveAspectRatio="xMidYMid slice" aria-hidden="true"><rect width="${W}" height="${H}" fill="${back || BACK}"/>${body}</svg>`;
  const r = (x, y, w, h, fill, more) => `<rect x="${x}" y="${y}" width="${w}" height="${h}" fill="${fill}"${more || ''}/>`;
  const l = (x1, y1, x2, y2, stroke, width, more) => `<path d="M${x1} ${y1}L${x2} ${y2}" stroke="${stroke}" stroke-width="${width || 2}"${more || ''}/>`;
  const p = (d, fill, stroke, width) => `<path d="${d}" fill="${fill || 'none'}"${stroke ? ` stroke="${stroke}" stroke-width="${width || 2}"` : ''}/>`;
  const frame = (x, y, w, h, stroke, width, fill) => `<rect x="${x}" y="${y}" width="${w}" height="${h}" fill="${fill || 'none'}" stroke="${stroke}" stroke-width="${width || 2}"/>`;
  const many = (n, fn) => Array.from({ length: n }, (_, i) => fn(i)).join('');
  function shade(hex, f) {  // f < 1 darker, > 1 lighter
    const n = parseInt(hex.slice(1), 16);
    return '#' + [n >> 16, n >> 8 & 255, n & 255].map((c) => Math.max(0, Math.min(255, Math.round(f <= 1 ? c * f : c + (255 - c) * (f - 1)))).toString(16).padStart(2, '0')).join('');
  }

  // ---- a drawing from above, the street at the bottom ------------------------------------------------------------------------------
  function plan(doc) {
    const b = P.bounds(doc);
    if (!b) return svg(`<rect x="22" y="10" width="52" height="44" fill="none" stroke="${DIM}" stroke-width="2" stroke-dasharray="6 4"/>`);
    const s = Math.min(78 / (b[2] - b[0]), 50 / (b[3] - b[1]), 13), ox = (W - s * (b[2] - b[0])) / 2, oy = (H - s * (b[3] - b[1])) / 2;
    const X = (x) => +(ox + (x - b[0]) * s).toFixed(2), Y = (y) => +(H - oy - (y - b[1]) * s).toFixed(2);
    const all = P.analyse(doc), A = all[0], F = P.finishes(doc, all)[0], L = doc.levels[0], e = +(s + 0.3).toFixed(2);
    let out = '';
    for (const [x, y, w, h] of L.porch) {
      out += r(X(x), Y(y + h), +(w * s).toFixed(2), +(h * s).toFixed(2), '#8a7358');
      out += many(h * 2, (i) => l(X(x), Y(y + i / 2), X(x + w), Y(y + i / 2), '#6f5b44', 1));
    }
    A.rooms.forEach((room, i) => { for (const [x, y] of room.cells) out += r(X(x), Y(y + 1), e, e, COLOR.floor[F[i].floor]); });
    for (const t of L.stairs) {
      for (const [x, y] of P.stairCells(t)) {
        out += r(X(x), Y(y + 1), e, e, '#e8e4da') + many(3, (i) => (t.dir % 2 ? l(X(x), Y(y + (i + 0.5) / 3), X(x + 1), Y(y + (i + 0.5) / 3), DIM, 1) : l(X(x + (i + 0.5) / 3), Y(y), X(x + (i + 0.5) / 3), Y(y + 1), DIM, 1)));
      }
    }
    for (const [x1, y1, x2, y2] of L.walls) out += l(X(x1), Y(y1), X(x2), Y(y2), LINE, 3, ' stroke-linecap="square"');
    for (const o of L.openings) {
      const a = 0.16, h = o.d === 'h', x1 = X(o.x + (h ? a : 0)), y1 = Y(o.y + (h ? 0 : a)), x2 = X(o.x + (h ? 1 - a : 0)), y2 = Y(o.y + (h ? 0 : 1 - a));
      out += l(x1, y1, x2, y2, P.isDoor(o.k) ? PINK : '#4f9fc0', 3);
    }
    if (doc.levels[1]) out += r(80, 4, 12, 12, PINK) + `<path d="M83 7.5h6v2.7h-4v2.6h4.2" fill="none" stroke="${INK}" stroke-width="1.8"/>`;
    return svg(out);
  }

  // ---- doors and windows, seen from the front -----------------------------------------------------------------------------------------
  const ground = l(0, 58, W, 58, DIM, 2);
  const leaf = (x, w, fill, panels) => r(x, 16, w, 42, fill) + (panels === false ? '' : frame(x + w * 0.2, 21, w * 0.6, 12, shade(fill, 0.72), 1.5) + frame(x + w * 0.2, 38, w * 0.6, 14, shade(fill, 0.72), 1.5));
  const knob = (x) => `<circle cx="${x}" cy="38" r="1.6" fill="${INK}"/>`;
  const around = (x, w) => p(`M${x - 2} 58V14H${x + w + 2}V58`, 'none', LINE, 3);
  const pane = (x, y, w, h, v, hz) => r(x, y, w, h, GLASS) + many(v || 0, (i) => l(x + w * (i + 1) / (v + 1), y, x + w * (i + 1) / (v + 1), y + h, LINE, 1.6)) +
    many(hz || 0, (i) => l(x, y + h * (i + 1) / (hz + 1), x + w, y + h * (i + 1) / (hz + 1), LINE, 1.6)) + frame(x, y, w, h, LINE, 3);
  const OPENING = {
    suitable: () => ground + around(36, 24) + leaf(36, 12, '#dedad0', false) + leaf(48, 12, WOOD, false) + l(48, 16, 48, 58, INK, 1.5) + p('M42 33v8M38 37h8', 'none', PINK, 2.5) + p('M51 37l3 3 5-6', 'none', INK, 2.2),
    'door.single': () => ground + around(38, 20) + leaf(38, 20, '#dedad0') + knob(54.5),
    'door.double': () => ground + around(28, 40) + leaf(28, 19.5, '#dedad0') + leaf(48.5, 19.5, '#dedad0') + knob(45) + knob(51),
    'door.french': () => ground + around(28, 40) + pane(29, 17, 18, 40, 1, 3) + pane(49, 17, 18, 40, 1, 3),
    'door.front': () => ground + around(37, 22) + leaf(37, 22, WOOD, false) + r(42, 21, 12, 10, GLASS) + frame(42, 37, 12, 15, shade(WOOD, 0.7), 1.5) + knob(56) + r(33, 56, 30, 4, '#8d8d8b'),
    'door.sliding': () => ground + around(20, 56) + pane(21, 17, 28, 40) + pane(47, 17, 28, 40) + p('M55 37h12M63 33l4 4-4 4', 'none', INK, 2),
    'door.way': () => ground + r(37, 16, 22, 42, INK) + around(37, 22),
    'door.garage': () => ground + around(16, 64) + r(16, 16, 64, 42, '#cfd2d2') + many(4, (i) => l(16, 24.4 + i * 8.4, 80, 24.4 + i * 8.4, '#8f9494', 1.6)) + many(4, (i) => r(20 + i * 15, 18.4, 11, 4, GLASS)),
    'window.double': () => pane(28, 14, 40, 34, 1, 1) + r(24, 49, 48, 4, LINE),
    'window.picture': () => pane(16, 14, 64, 34) + r(12, 49, 72, 4, LINE),
    'window.tall': () => pane(34, 6, 28, 48, 0, 1) + r(30, 55, 36, 4, LINE),
    'window.small': () => pane(36, 20, 24, 20, 1) + r(32, 41, 32, 4, LINE),
    'window.narrow': () => pane(41, 8, 14, 44) + r(37, 53, 22, 4, LINE),
    'window.sliding': () => pane(18, 18, 32, 28) + pane(46, 18, 32, 28) + r(14, 47, 68, 4, LINE) + p('M56 32h12M64 28l4 4-4 4', 'none', INK, 2),
    closet: () => ground + around(28, 40) + many(2, (i) => r(28 + i * 20.5, 16, 19.5, 42, '#dedad0') + many(8, (k) => l(31 + i * 20.5, 21 + k * 4.6, 44.5 + i * 20.5, 21 + k * 4.6, '#a5a197', 1.5))) + knob(45) + knob(51),
  };
  const wall = '#474750';
  const opening = (k) => svg((OPENING[k] || (() => ''))(), wall);

  // ---- materials ------------------------------------------------------------------------------------------------------------------------
  const veins = (d) => many(9, (i) => p(`M${(i * 31) % 80} ${5 + i * 7}q8 ${i % 2 ? 2 : -2} ${14 + (i * 5) % 12} 0`, 'none', d, 1.2));
  const slabs = (d, x, y) => l(0, y, W, y, d, 1.6) + l(x, 0, x, H, d, 1.6);
  const SURFACE = {
    plaster: () => '', tint: () => '', slats: (d) => many(12, (i) => r(2 + i * 8, 0, 3, H, d)),
    wood: (d) => many(3, (i) => l(24 + i * 24, 0, 24 + i * 24, H, d, 2.4)) + many(10, (i) => l(4 + (i * 24 + (i % 3) * 5) % 90, (i * 13) % 30, 4 + (i * 24 + (i % 3) * 5) % 90, 30 + (i * 11) % 34, d, 1)),
    stone: (d) => slabs(d, 48, 32) + many(18, (i) => r((i * i * 13 + i * 29) % 93, (i * i * 7 + i * 41) % 61, 1.6 + (i % 3) * 0.7, 1.4, d)), travertine: (d) => veins(d) + slabs(shade(d, 0.9), 48, 32),
    half: (d) => r(0, 0, W, 32, TONE.plaster) + r(0, 32, W, 32, TONE.travertine) + l(0, 32, W, 32, d, 2.4) + l(48, 32, 48, H, d, 1.6) + many(4, (i) => p(`M${6 + i * 23} ${41 + (i % 2) * 10}q7 2 14 0`, 'none', d, 1.2)),
    plain: () => '',
  };
  const material = (list, id) => { const k = LOOK[list][id], c = TONE[k]; return svg(SURFACE[k](shade(c, k === 'wood' ? 0.66 : 0.84)), c); };
  // A room's walls and floor together: the corner of a room.
  function room(walls, floor) {
    const a = LOOK.walls[walls], b = LOOK.floor[floor], w = TONE[a === 'half' ? 'plaster' : a], f = TONE[b], d = shade(w, a === 'wood' ? 0.64 : 0.84), g = shade(f, b === 'wood' ? 0.64 : 0.82), T = TONE.travertine;
    return svg(r(0, 0, 58, 44, w) + p('M58 0H96V64L58 44z', shade(w, 0.84)) + (a === 'half' ? r(0, 25, 58, 19, T) + p('M58 25L96 33V64L58 44z', shade(T, 0.84)) + l(0, 25, 58, 25, shade(T, 0.8), 1.5) : '') +
      (a === 'slats' ? many(9, (i) => r(3 + i * 6.4, 0, 2.4, 44, d)) : a === 'wood' ? l(19, 0, 19, 44, d, 2) + l(39, 0, 39, 44, d, 2) : a === 'stone' || a === 'travertine' ? l(0, 22, 58, 22, d, 1.5) + l(29, 0, 29, 44, d, 1.5) : '') +
      p('M0 44H58L96 64H0z', f) + (b === 'plain' ? '' : l(0, 52, 73.2, 52, g, 1.5) + l(20, 44, 24, 64, g, 1.5) + l(42, 44, 60, 64, g, 1.5)) +
      l(58, 0, 58, 44, shade(w, 0.6), 1.2) + p('M0 44H58L96 64', 'none', shade(f, 0.5), 1.6));
  }

  // ---- details -----------------------------------------------------------------------------------------------------------------------------
  const railing = (post) => r(0, 50, W, 5, '#8a7358') + r(6, 6, 6, 44, LINE) + r(84, 6, 6, 44, LINE) + r(0, 4, W, 4, LINE) + r(12, 26, 72, 3, LINE) + r(12, 45, 72, 2, LINE) + many(7, (i) => post(20 + i * 9.3));
  const slab = (steps) => r(0, 58, W, 6, GREEN) + r(8, 34, 52, 6, '#8a7358') + r(12, 40, 44, 18, '#77716a') + r(8, 6, 4, 28, LINE) + r(52, 6, 4, 28, LINE) + r(4, 4, 58, 4, LINE) +
    (steps ? r(60, 40, 9, 18, '#8d8d8b') + r(69, 46, 9, 12, '#9d9d9a') + r(78, 52, 9, 6, '#adada9') : '');
  // The game's houses have a flat roof with an edge band: `band` is its height, `base` the height of the foundation.
  const hut = (band, base) => r(0, 58, W, 6, GREEN) + r(24, 58 - base - 24, 48, 24, TONE.plaster) + (base ? r(24, 58 - base, 48, base, '#77716a') : '') + r(43, 58 - base - 16, 10, 16, WOOD) + r(28, 58 - base - 17, 10, 9, GLASS) + r(58, 58 - base - 17, 10, 9, GLASS) +
    r(20, 58 - base - 24 - band, 56, band, TONE.travertine);
  const glazed = (body) => ground + around(37, 22) + leaf(37, 22, WOOD, false) + body + knob(56);
  const DETAIL = {
    'rail.none': () => r(0, 50, W, 5, '#8a7358') + l(8, 48, 88, 48, DIM, 2, ' stroke-dasharray="6 5"'),
    'rail.turned': () => railing((x) => p(`M${x} 29v3M${x} 42v3`, 'none', LINE, 2) + `<ellipse cx="${x}" cy="37" rx="2.4" ry="5.4" fill="${LINE}"/>`),
    'rail.square': () => railing((x) => r(x - 1.5, 29, 3, 16, LINE)),
    'rail.iron': () => r(0, 50, W, 5, '#8a7358') + r(6, 6, 6, 44, LINE) + r(84, 6, 6, 44, LINE) + r(0, 4, W, 4, LINE) + many(3, (i) => r(14 + i * 23, 27, 21.5, 21, GLASS) + p(`M${18 + i * 23} 43l9-12`, 'none', LINE, 1.6)),
    'steps.true': () => slab(true), 'steps.false': () => slab(false),
    'door.solid': () => glazed(frame(41.5, 21, 13, 12, shade(WOOD, 0.7), 1.5) + frame(41.5, 38, 13, 15, shade(WOOD, 0.7), 1.5)), 'door.glass': () => glazed(r(41, 20, 14, 34, GLASS)), 'door.mixed': () => glazed(r(41, 20, 14, 15, GLASS) + frame(41.5, 40, 13, 13, shade(WOOD, 0.7), 1.5)),
    'window.plain': () => r(32, 14, 32, 34, GLASS) + l(48, 14, 48, 48, LINE, 1.6), 'window.frame': () => pane(32, 14, 32, 34, 1, 1) + r(27, 9, 42, 4, LINE) + r(27, 50, 42, 4, LINE),
    'window.awning': () => pane(32, 20, 32, 30, 1) + many(6, (i) => p(`M${30 + i * 6} 8h6l${(i - 2) * 1.6} 13h-6.6z`, i % 2 ? LINE : PINK)),
    'eaves.none': () => hut(3, 0), 'eaves.narrow': () => hut(7, 0), 'eaves.wide': () => hut(12, 0), 'base.low': () => hut(6, 0), 'base.raised': () => hut(6, 7), 'base.high': () => hut(6, 14),
  };
  const detail = (key, value) => svg(DETAIL[key + '.' + value](), /^(door|window)$/.test(key) ? wall : '#35414a');

  // ---- outside -------------------------------------------------------------------------------------------------------------------------------
  const lawn = r(0, 54, W, 10, GREEN), trunk = (x, y, h) => r(x - 2.5, y, 5, h, '#7a5a3e');
  const ITEM = {
    'fence.picket': () => lawn + r(0, 27, W, 3.5, LINE) + r(0, 43, W, 3.5, LINE) + many(8, (i) => p(`M${4 + i * 12} 56V23l4-5 4 5v33z`, LINE)),
    'fence.iron': () => lawn + r(0, 20, W, 3, INK) + r(0, 48, W, 3, INK) + many(12, (i) => r(3 + i * 8, 14, 2, 42, INK) + `<circle cx="${4 + i * 8}" cy="13" r="2.4" fill="${INK}"/>`),
    gate: () => lawn + r(16, 12, 6, 44, LINE) + r(74, 12, 6, 44, LINE) + frame(24, 22, 48, 30, LINE, 3) + p('M24 52L72 22', 'none', LINE, 3) + many(3, (i) => r(35 + i * 12, 22, 2.5, 30, LINE)),
    path: () => r(0, 0, W, H, GREEN) + many(4, (k) => many(2, (i) => r(28 + i * 21 + (k % 2 ? -3 : 0), 3 + k * 15.5, 19, 12, k % 2 ? '#b9b5ab' : '#a8a49a'))),
    hedge: () => lawn + r(8, 24, 80, 32, '#3f7a45') + many(22, (i) => r(10 + (i * 43) % 73, 26 + (i * i * 7) % 27, 4, 3, i % 2 ? '#58975a' : '#30613a')),
    'tree.palm': () => lawn + p('M50 56C46 42 46 30 50 20', 'none', '#8a6a48', 5) + many(6, (i) => { const a = [-170, -140, -105, -70, -35, -8][i] * Math.PI / 180, x = 50 + Math.cos(a) * 27, y = 24 + Math.sin(a) * 16; return p(`M50 20Q${(50 + x) / 2} ${y - 5} ${x.toFixed(1)} ${(y + 8).toFixed(1)}`, 'none', i % 2 ? '#3f8a4a' : '#57a55b', 5); }),
    'tree.oak': () => lawn + trunk(48, 34, 22) + p('M26 34c-6-8 0-18 9-17 2-10 18-13 24-5 10-3 18 7 13 15 2 8-6 13-13 11-8 6-20 5-24 0-5 1-8-1-9-4z', '#3f7a45') + p('M36 24c4-5 11-6 16-3', 'none', '#6bab66', 3),
    bush: () => lawn + p('M24 56c-6-10 2-20 11-18 5-9 20-9 25 0 10-1 16 9 10 18z', '#3f7a45') + many(6, (i) => `<circle cx="${32 + (i * 13) % 34}" cy="${44 + (i * 5) % 9}" r="2" fill="${PINK}"/>`),
    'light.post': () => lawn + r(46, 20, 4, 36, INK) + r(42, 54, 12, 3, INK) + p('M41 20l3-10h8l3 10z', SUN) + r(40, 19, 16, 2.5, INK) + r(43, 8, 10, 2.5, INK),
    'light.wall': () => r(0, 0, W, H, TONE.stone) + slabs(shade(TONE.stone, 0.84), 24, 34) + r(44, 16, 8, 5, INK) + p('M38 24h20l-4 18H42z', SUN) + r(37, 22, 22, 3, INK) + r(41, 41, 14, 3, INK),
    mailbox: () => lawn + trunk(48, 36, 20) + p('M28 36V24a8 8 0 0 1 8-8h24a8 8 0 0 1 8 8v12z', '#3b6ea5') + p('M28 36V24a8 8 0 0 1 16 0v12z', '#5487bd') + r(62, 8, 3, 14, PINK) + r(62, 8, 9, 5, PINK),
  };
  const item = (k) => svg(ITEM[k](), '#7fa9bd');

  // ---- tools ----------------------------------------------------------------------------------------------------------------------------------
  const dot = (x, y) => r(x - 3.5, y - 3.5, 7, 7, PINK);
  const TOOL = {
    room: () => frame(26, 14, 44, 36, LINE, 4) + dot(26, 14) + dot(70, 50),
    wall: () => l(18, 32, 78, 32, LINE, 5) + dot(18, 32) + dot(78, 32),
    erase: () => l(12, 32, 34, 32, LINE, 5) + l(62, 32, 84, 32, LINE, 5) + p('M39 23l18 18M57 23L39 41', 'none', '#ff5d63', 4.5),
    porch: () => r(20, 10, 56, 24, '#55555f') + p('M20 34V10H76V34', 'none', LINE, 4) + r(20, 34, 56, 18, '#8a7358') + many(3, (i) => l(20, 38.5 + i * 4.5, 76, 38.5 + i * 4.5, '#6f5b44', 1.4)) + many(4, (i) => r(20 + i * 17.3, 49, 4, 6, LINE)),
    stairs: () => p('M16 54V46H28V38H40V30H52V22H64V14H80V54z', '#8d8d95') + p('M16 46H28V38H40V30H52V22H64V14H80', 'none', LINE, 3.5) + p('M22 30L42 12M42 12h-10M42 12v10', 'none', PINK, 3.5),
    add: () => r(24, 36, 48, 18, '#8d8d95') + frame(24, 36, 48, 18, LINE, 3) + `<rect x="24" y="14" width="48" height="18" fill="none" stroke="${PINK}" stroke-width="3" stroke-dasharray="7 4"/>` + p('M48 17v12M42 23h12', 'none', PINK, 3.5),
    remove: () => r(24, 36, 48, 18, '#8d8d95') + frame(24, 36, 48, 18, LINE, 3) + `<rect x="24" y="14" width="48" height="18" fill="none" stroke="#ff5d63" stroke-width="3" stroke-dasharray="7 4"/>` + p('M42 23h12', 'none', '#ff5d63', 3.5),
    rotate: () => p('M33 16H63V48H33z', 'none', LINE, 4) + p('M74 40A28 28 0 0 1 50 58', 'none', PINK, 3.5) + p('M56 52l-7 6 7 5', 'none', PINK, 3.5) + p('M22 24A28 28 0 0 1 44 6', 'none', PINK, 3.5) + p('M38 1l7 5-6 7', 'none', PINK, 3.5),
    mirror: () => p('M40 14V50H18z', LINE) + p('M56 14V50H78z', 'none', PINK, 3) + l(48, 8, 48, 56, DIM, 2.5, ' stroke-dasharray="5 4"'),
    share: () => frame(16, 18, 64, 28, LINE, 3) + many(4, (i) => r(23 + i * 7, 28, 4.5, 8, PINK)) + r(51, 30.8, 4, 2.4, LINE) + many(2, (i) => r(60 + i * 7, 28, 4.5, 8, PINK)),
    code: () => p('M48 8V34M38 25l10 10 10-10', 'none', PINK, 4) + p('M18 36V54H78V36', 'none', LINE, 4),
  };
  const tool = (k) => svg(TOOL[k]());
  // A plan slot: its number, large; an empty one only as an outline.
  const DIGIT = ['M42 22l8-5v30M41 47h16', 'M39 23c1-8 18-8 18 1 0 7-12 12-18 23h19', 'M39 18h17l-9 11c13-1 13 18 0 18-4 0-8-2-9-6', 'M53 47V17L37 38h22', 'M56 17H41l-1 13c13-5 18 3 17 9-1 9-15 11-19 3', 'M54 18C43 17 37 38 41 44c5 7 17 3 16-6-1-8-13-9-17 1'];
  const slot = (n, full) => svg((full ? r(20, 8, 56, 48, '#3f3f48') : '') + `<rect x="20" y="8" width="56" height="48" fill="none" stroke="${full ? LINE : DIM}" stroke-width="2.5"${full ? '' : ' stroke-dasharray="6 4"'}/>` + p(DIGIT[n - 1], 'none', full ? LINE : DIM, 4));

  return { COLOR, LOOK, SHOWN, shade, plan, opening, material, room, detail, item, tool, slot };
});
