// One small stage for every minigame, drawn from the same plates, beams and walls the arena is built of (shared/arena.hpp).
// stage(id) answers an <svg>. Units: a plate is 1 x 1; i goes down right, j down left, k up.
(function () {
  'use strict';
  const RGB = { base: '#4a3c7a', coral: '#ff5a4e', amber: '#ffb238', lime: '#8ee04a', cyan: '#35c9f0', violet: '#9a6bff', white: '#f4efff', dark: '#2b2145' };
  const shade = (hex, f) => '#' + [1, 3, 5].map((n) => Math.round(parseInt(hex.slice(n, n + 2), 16) * f).toString(16).padStart(2, '0')).join('');
  function pen(s, ox, oy) {
    const at = (i, j, k) => [(ox + (i - j) * s * 0.87).toFixed(1), (oy + (i + j) * s * 0.5 - k * s).toFixed(1)].join(',');
    let out = '';
    const poly = (points, fill, more) => { out += `<path d="M${points.join('L')}Z" fill="${fill}"${more || ''}/>`; };
    const me = {
      // a box: its corner, its size, its colour; fade 0..1 for what is falling
      box(i, j, k, w, d, h, colour, fade) {
        const c = RGB[colour] || colour, o = fade ? ` opacity="${fade}"` : '', t = k + h;
        poly([at(i, j + d, t), at(i + w, j + d, t), at(i + w, j + d, k), at(i, j + d, k)], shade(c, 0.62), o);
        poly([at(i + w, j, t), at(i + w, j + d, t), at(i + w, j + d, k), at(i + w, j, k)], shade(c, 0.42), o);
        poly([at(i, j, t), at(i + w, j, t), at(i + w, j + d, t), at(i, j + d, t)], c, o);
        return me;
      },
      plate(i, j, k, colour, fade) { return me.box(i + 0.04, j + 0.04, k - 0.16, 0.92, 0.92, 0.16, colour, fade); },
      field(n, m, pick) { for (let i = 0; i < n; i++) for (let j = 0; j < m; j++) { const p = pick(i, j); if (p) me.plate(i, j, p[1] || 0, p[0], p[2]); } return me; },
      // a player: feet at i, j, k
      one(i, j, k, colour) {
        me.box(i - 0.13, j - 0.13, k, 0.26, 0.26, 0.62, colour || 'white');
        const [x, y] = at(i, j, k + 0.86).split(',');
        out += `<circle cx="${x}" cy="${y}" r="${(s * 0.17).toFixed(1)}" fill="${RGB[colour || 'white']}"/>`;
        return me;
      },
      car(i, j, k, colour, turned) {
        const [w, d] = turned ? [0.62, 1.2] : [1.2, 0.62];
        me.box(i, j, k + 0.08, w, d, 0.26, colour);
        return turned ? me.box(i + 0.06, j + 0.3, k + 0.34, 0.5, 0.55, 0.22, 'dark') : me.box(i + 0.3, j + 0.06, k + 0.34, 0.55, 0.5, 0.22, 'dark');
      },
      flat(points, colour, more) { poly(points.map((p) => at(p[0], p[1], p[2])), RGB[colour] || colour, more); return me; },
      line(a, b, colour, w) { out += `<path d="M${at(...a)}L${at(...b)}" stroke="${RGB[colour]}" stroke-width="${w}" fill="none"/>`; return me; },
      word(i, j, k, text, colour, size) { const [x, y] = at(i, j, k).split(','); out += `<text x="${x}" y="${y}" text-anchor="middle" font-size="${size}" font-weight="700" fill="${RGB[colour]}">${text}</text>`; return me; },
      done: () => `<svg viewBox="0 0 120 72" aria-hidden="true">${out}</svg>`,
    };
    return me;
  }
  const STAGES = {
    trapdoor: () => pen(15, 60, 18).field(3, 3, (i, j) => (i === 2 && j === 1 ? null : i === 1 && j === 2 ? ['coral', -0.7, 0.75] : ['base'])).one(0.5, 1.5, 0),
    callout: () => pen(15, 60, 20).field(3, 3, (i, j) => (j === 1 ? ['cyan', i === 1 ? 0.35 : 0.35] : ['base', -0.55, 0.6])).one(1.5, 1.5, 0.35),
    paint: () => pen(12, 60, 14).field(4, 4, (i, j) => [i + j < 3 ? 'cyan' : i > 1 && j > 0 ? 'coral' : 'base']).one(1.5, 0.5, 0).one(2.5, 2.5, 0),
    quiz: () => pen(10, 60, 24).box(0, 0, -0.2, 1.9, 1.9, 0.2, 'cyan').box(2.1, 0, -1, 1.9, 1.9, 0.2, 'amber', 0.5).box(0, 2.1, -1, 1.9, 1.9, 0.2, 'lime', 0.5).box(2.1, 2.1, -1, 1.9, 1.9, 0.2, 'coral', 0.5)
      .one(0.95, 0.95, 0).word(0, 0, 0.75, '?', 'white', 17),
    glass: () => pen(13, 48, 14).field(4, 2, (i, j) => (i === 2 && j === 0 ? null : ['cyan', 0, i === 1 && j === 1 ? 0.9 : 0.45])).one(1.5, 1.5, 0).box(4.2, 0, -0.16, 0.7, 2, 0.16, 'lime'),
    ringout: () => pen(15, 60, 20).field(3, 3, (i, j) => ((i === 0 && j === 2) || (i === 2 && j === 0) ? ['base', -0.8, 0.5] : ['base'])).one(1.1, 1.3, 0, 'coral').one(1.75, 1.3, 0, 'cyan')
      .line([0.3, 1.3, 0.5], [0.75, 1.3, 0.5], 'amber', 2.5),
    beam: () => pen(15, 60, 18).field(3, 3, () => ['base']).one(0.6, 0.7, 0.35).box(-0.4, 1.45, 0.12, 3.9, 0.24, 0.24, 'coral').box(1.3, 1.3, 0, 0.5, 0.5, 0.6, 'violet'),
    gaps: () => pen(13, 52, 26).field(4, 3, () => ['base']).box(1.4, 0, 0, 0.28, 0.95, 1.35, 'coral').box(1.4, 1.95, 0, 0.28, 1.05, 1.35, 'coral').one(3, 1.45, 0),
    skyline: () => pen(13, 42, 26).plate(0, 1, 0, 'base').plate(1.3, 1, 0.3, 'base').plate(2.6, 1, 0.65, 'base').box(3.95, 1.04, 0.84, 0.92, 0.92, 0.16, 'lime').one(1.8, 1.5, 0.3)
      .line([4.4, 1, 1], [4.4, 1, 2.3], 'amber', 2.5).line([4.4, 2, 1], [4.4, 2, 2.3], 'amber', 2.5).line([4.4, 1, 2.3], [4.4, 2, 2.3], 'amber', 2.5),
    tide: () => pen(10, 60, 37).box(0, 0, 0, 3.4, 3.4, 0.18, 'coral', 0.45).box(0.4, 0.4, 0.95, 2.6, 2.6, 0.18, 'violet').box(0.8, 0.8, 1.9, 1.8, 1.8, 0.18, 'base').one(1.7, 1.7, 2.08),
    tilt: () => pen(13, 60, 27).box(1.45, 1.45, -1.9, 0.3, 0.3, 1.5, 'violet').flat([[0, 3.2, 0.1], [3.2, 3.2, -0.9], [3.2, 3.2, -1.15], [0, 3.2, -0.15]], '#2e2550')
      .flat([[3.2, 0, -0.9], [3.2, 3.2, -0.9], [3.2, 3.2, -1.15], [3.2, 0, -1.15]], '#1f193a').flat([[0, 0, 0.9], [3.2, 0, -0.9], [3.2, 3.2, -0.9], [0, 3.2, 0.9]], 'base')
      .one(2.5, 0.8, -0.5).one(2.7, 1.6, -0.62, 'cyan').one(2.4, 2.4, -0.45, 'coral'),
    hotcase: () => pen(14, 60, 22).field(3, 3, () => ['base']).one(0.6, 0.9, 0).one(1.6, 1.4, 0, 'coral').box(1.35, 1.2, 1.15, 0.55, 0.35, 0.36, 'amber').one(0.9, 2.4, 0),
    crown: () => pen(14, 60, 24).field(3, 3, () => ['base']).one(0.7, 2.3, 0, 'cyan').one(1.5, 1.4, 0)
      .flat([[1.25, 1.65, 1.1], [1.75, 1.15, 1.1], [1.82, 1.08, 1.62], [1.62, 1.28, 1.36], [1.5, 1.4, 1.7], [1.38, 1.52, 1.36], [1.18, 1.72, 1.62]], 'amber'),
    lastspace: () => pen(12, 58, 18).box(0, 0, -0.16, 4, 3.4, 0.16, 'dark').line([0.1, 1.05, 0], [1.6, 1.05, 0], 'white', 1.5).line([0.1, 2.1, 0], [1.6, 2.1, 0], 'white', 1.5).car(0.15, 0.25, 0, 'cyan')
      .car(0.15, 2.4, 0, 'violet').flat([[0.15, 1.2, 0], [1.5, 1.2, 0], [1.5, 1.95, 0], [0.15, 1.95, 0]], 'lime').car(2.5, 0.5, 0, 'coral', true).car(2.6, 2, 0, 'amber', true),
    derby: () => pen(14, 56, 22).box(0, 0, -0.16, 3.4, 2.8, 0.16, 'dark').car(0.3, 1.1, 0, 'coral').car(1.62, 0.75, 0, 'cyan', true).line([1.55, 1.3, 0.7], [1.45, 1.15, 1.2], 'amber', 2.5).line([1.5, 1.6, 0.7], [1.2, 1.7, 1.1], 'amber', 2.5),
    carfloor: () => pen(12, 58, 18).box(0, 0, -0.9, 1.9, 1.9, 0.2, 'coral', 0.6).box(2, 0, -0.2, 1.9, 1.9, 0.2, 'base').box(0, 2, -0.2, 1.9, 1.9, 0.2, 'base').box(2, 2, -0.2, 1.9, 1.9, 0.2, 'base').car(2.35, 0.7, 0, 'cyan'),
    ladder: () => pen(12, 40, 34).box(0, 1, 0, 0.9, 0.9, 0.3, 'base').box(1.05, 1, 0, 0.9, 0.9, 0.8, 'base').box(2.1, 1, 0, 0.9, 0.9, 1.3, 'base').box(3.15, 1, 0, 0.9, 0.9, 1.8, 'violet').box(4.2, 1, 0, 0.9, 0.9, 2.3, 'amber').one(2.55, 1.45, 1.3),
    clash: () => pen(14, 60, 20).field(3, 3, (i) => [i === 0 ? 'cyan' : i === 2 ? 'coral' : 'base']).one(0.5, 0.6, 0, 'cyan').one(0.5, 1.6, 0, 'cyan').one(2.5, 1.3, 0, 'coral').one(2.5, 2.4, 0, 'coral'),
    laststand: () => pen(12, 60, 16).field(4, 4, (i, j) => (i > 0 && i < 3 && j > 0 && j < 3 ? ['base', 0] : ['coral', -0.5, 0.45])).one(2, 2, 0),
    outbreak: () => pen(14, 60, 20).field(3, 3, () => ['base']).one(0.6, 0.6, 0).one(1.4, 1.5, 0, 'lime').one(2.4, 1.1, 0).one(0.8, 2.4, 0, 'lime').one(2.3, 2.4, 0),
    freeze: () => pen(12, 50, 22).field(4, 3, (i) => [i === 3 ? 'cyan' : 'base']).box(4.15, 0, 0, 0.26, 1.42, 1.5, 'lime').box(4.15, 1.58, 0, 0.26, 1.42, 1.5, 'coral').one(1.6, 0.7, 0).one(0.6, 2.2, 0, 'amber'),
    minefield: () => pen(12, 60, 14).field(4, 4, (i, j) => (i === 2 && j === 1 ? null : [i + j === 1 || (i === 0 && j === 0) ? 'lime' : i === 1 && j === 1 ? 'coral' : i === 1 && j === 2 ? 'amber' : 'base'])).one(1.5, 2.5, 0)
      .line([2.5, 1.5, 0.2], [2.5, 1.5, 1.1], 'amber', 2.5).line([2.35, 1.65, 0.3], [2.1, 1.9, 0.9], 'amber', 2.5).line([2.65, 1.35, 0.3], [2.9, 1.1, 0.9], 'amber', 2.5),
    shuffle: () => pen(13, 60, 21).plate(1, -0.5, 0, 'base').plate(-0.5, 1, 0, 'base').field(3, 3, (i, j) => (i === 1 && j === 1 ? ['violet'] : null)).plate(2.5, 1, 0, 'lime').plate(1, 2.5, 0, 'base').one(1.5, 1.5, 0)
      .line([2.9, 2.2, 0], [2.65, 2.65, 0], 'amber', 2.5).line([2.65, 2.65, 0], [2.2, 2.9, 0], 'amber', 2.5).line([2.2, 2.9, 0], [2.5, 2.95, 0], 'amber', 2.5).line([2.2, 2.9, 0], [2.3, 2.6, 0], 'amber', 2.5),
    flagrun: () => pen(13, 60, 22).field(4, 3, (i) => [i === 0 ? 'cyan' : i === 3 ? 'coral' : 'base']).one(3.4, 1.4, 0, 'cyan').one(1.4, 2.5, 0, 'coral').line([2.2, 1.7, 0], [2.2, 1.7, 1.6], 'white', 2.5)
      .flat([[2.2, 1.7, 1.6], [2.2, 1.7, 1], [1.3, 1.7, 1.3]], 'amber'),
    traps: () => pen(11, 54, 26).field(5, 3, (i, j) => (i === 1 || i === 3 ? (j === 1 ? null : i === 1 && j === 0 ? ['coral', -0.6, 0.6] : ['violet']) : [i === 4 ? 'cyan' : 'base'])).one(0.5, 2.5, 0).one(2.5, 0.6, 0).box(0.4, -1.7, 0.5, 4.2, 0.9, 0.18, 'dark').box(1.05, -1.65, 0.68, 0.8, 0.8, 0.08, 'amber').one(1.45, -1.25, 0.76, 'amber'),
    trails: () => pen(12, 58, 20).box(0, 0, -0.16, 4, 3.6, 0.16, 'dark').box(0.4, 0.7, 0, 1.9, 0.08, 0.5, 'cyan').car(2.3, 0.45, 0, 'cyan').box(1, 2.75, 0, 2.5, 0.08, 0.5, 'coral').box(0.92, 1.9, 0, 0.08, 0.93, 0.5, 'coral').car(0.68, 1.15, 0, 'coral', true),
    sixty: () => pen(13, 60, 28).box(0, 0, -0.16, 3.4, 2.8, 0.16, 'base').line([0.2, 1, 0], [1.1, 1, 0], 'white', 1.5).line([0.4, 1.35, 0], [1.1, 1.35, 0], 'white', 1.5).line([0.2, 1.7, 0], [1.1, 1.7, 0], 'white', 1.5).car(1.4, 1.05, 0, 'coral').word(0.4, 0.4, 0.95, '60', 'amber', 19),
    swap: () => pen(13, 60, 20).box(0, 0, -0.16, 3.6, 3.2, 0.16, 'dark').car(0.35, 0.4, 0, 'cyan').car(2, 2.2, 0, 'coral').line([2, 0.7, 0.3], [2.8, 0.7, 0.3], 'amber', 2.5).line([2.8, 0.7, 0.3], [2.8, 1.8, 0.3], 'amber', 2.5).line([2.8, 1.8, 0.3], [2.55, 1.5, 0.3], 'amber', 2.5)
      .line([2.8, 1.8, 0.3], [3.05, 1.5, 0.3], 'amber', 2.5).line([1.6, 2.5, 0.3], [0.8, 2.5, 0.3], 'amber', 2.5).line([0.8, 2.5, 0.3], [0.8, 1.4, 0.3], 'amber', 2.5).line([0.8, 1.4, 0.3], [0.55, 1.7, 0.3], 'amber', 2.5).line([0.8, 1.4, 0.3], [1.05, 1.7, 0.3], 'amber', 2.5),
    pickup: () => pen(11, 60, 16).field(4, 4, (i, j) => (i > 0 && i < 3 && j > 0 && j < 3 ? null : [i === 0 && j === 2 ? 'cyan' : 'base'])).car(1.2, 0.2, 0, 'coral').car(2.2, 3.2, 0, 'cyan').box(3.3, 1.8, 0.5, 0.42, 0.42, 0.42, 'amber'),
    pindown: () => pen(13, 60, 22).box(0, 0, -0.16, 3.6, 3, 0.16, 'dark').car(0.2, 1.2, 0, 'coral').car(1.75, 0.05, 0, 'coral', true).car(1.5, 1.35, 0, 'cyan').car(1.7, 2.2, 0, 'coral').line([2.05, 1.6, 1.1], [2.05, 1.6, 2], 'amber', 2.5).line([2.05, 1.6, 1.1], [1.8, 1.85, 1.45], 'amber', 2.5)
      .line([2.05, 1.6, 1.1], [2.3, 1.35, 1.45], 'amber', 2.5),
  };
  window.stage = (id) => (Object.prototype.hasOwnProperty.call(STAGES, id) ? STAGES[id]() : pen(15, 60, 18).field(3, 3, (i, j) => [(i + j) % 2 ? 'violet' : 'base'])).done();
})();
