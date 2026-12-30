// A stand-in for the game's page bridge and arcade.core, for tests/arcade-page.cjs and for looking at the page in a
// browser: ?s=<scene>. The messages are the shapes docs/developers/ARCADE.md gives.
(function () {
  const G = [['trapdoor', 'Trapdoor', 'Plates crack under your feet and fall. The last one up wins.', 'falling', 3], ['callout', 'Colour Call', 'Run to the sign that is called. All the others fall.', 'falling', 3],
    ['ringout', 'Ring Out', 'Shove the others off. The edge falls away bit by bit.', 'falling', 3], ['beam', 'Beam Sweep', "Jump over the low beam and stay out of the tall one's way.", 'falling', 3],
    ['tide', 'High Tide', 'The floors vanish from the bottom. Climb.', 'falling', 3], ['tilt', 'Tilt', 'The floor leans to where you all stand. Rings on the edge are points, so is staying up.', 'falling', 3],
    ['paint', 'Paint Run', 'Every plate you step on takes your colour. Most plates at the end win.', 'falling', 2], ['quiz', 'Drop Quiz', 'Stand on the right answer before the time is up. The wrong ones fall, the most right answers win.', 'brains', 4],
    ['glass', 'Glass Row', 'In every row one pane breaks. First one across wins.', 'brains', 3], ['gaps', 'Gap Wall', 'Walls come at you. Stand where the gap is.', 'falling', 3],
    ['skyline', 'Skyline Run', 'Run, jump and climb to the last gate. You start again at the last gate you passed.', 'race', 4], ['hotcase', 'Hot Case', 'Touch somebody to get rid of the case. Who has it at zero is out.', 'chase', 3],
    ['crown', 'Crown Run', 'Hold the crown longer than the others. A touch steals it.', 'chase', 4], ['outbreak', 'Outbreak', 'One hit from the infected and you are one of them. Now and then it jumps to whoever is nearest.', 'chase', 4],
    ['lastspace', 'Last Space', 'When the horn sounds, park. There are not enough spaces.', 'cars', 4], ['derby', 'Scrapyard', 'Ram the other cars. A hit in the side hurts most.', 'cars', 4],
    ['carfloor', 'Car Trapdoor', 'The slabs fall behind your car. Keep moving, last one up wins.', 'cars', 3], ['ladder', 'Gun Ladder', 'Every kill gives you the next weapon. A kill with the last one wins.', 'weapons', 5],
    ['clash', 'Team Clash', 'Two teams. The one that gets to the number of kills first wins.', 'weapons', 5], ['laststand', 'Last Stand', 'One life, one weapon, and the floor gets smaller.', 'weapons', 4],
    ['freeze', 'Freeze Light', 'Run on green, stand still on red. Who moves goes back.', 'race', 2], ['minefield', 'Minefield', 'Plates count the mines beside them, a scan shows those ahead.', 'brains', 2],
    ['shuffle', 'Shuffle', 'Watch the marked plate while they change places. Then stand on it.', 'brains', 2], ['flagrun', 'Flag Run', "Two teams, one flag. Carry it into the other team's ring.", 'chase', 2],
    ['traps', 'Trap Master', 'Cross as often as you can. Everybody is the trap master once.', 'race', 4], ['trails', 'Light Trails', 'Your car draws a wall of light. Who drives into one is out.', 'cars', 3],
    ['sixty', 'Stay Above 60', 'Drive faster than 60 km/h. Five seconds below it and you are out.', 'cars', 2], ['swap', 'Swap Drive', "Take rings to the middle. Every 25 s you get the next one's car.", 'cars', 2],
    ['pickup', 'Pickup Race', 'Two laps. Drive through a star and use what is in it.', 'cars', 3], ['pindown', 'Pin Down', 'Runners drive away. A hunter beside a slow car catches it.', 'cars', 2]]
    .map(([id, name, rule, category, minutes]) => ({ id, name, rule, category, min: 1, max: id === 'derby' || category === 'cars' ? 8 : 12, fill: category === 'cars' ? 6 : 8, minutes, teams: ['clash', 'flagrun', 'traps', 'pindown'].includes(id), cars: category === 'cars', playable: true }));
  const names = ['Ana', 'Ben', 'Cleo', 'Dimitri_the_Very_Longname', 'El', 'Farah', 'Gus', 'Hana', 'Ivo', 'Jun', 'Kai', 'Lena', 'Milo', 'Nora', 'Oz', 'Pia'];
  const crowd = (n, more) => names.slice(0, n).map((name, i) => ({ pid: 3 + i, name, ...(i === 0 ? { me: true } : {}), ...(more ? more(i) : {}) }));
  const bots = ['Zibbo (AI)', 'Marloo (AI)', 'Tixy (AI)', 'Pivlo (AI)', 'Mondu (AI)', 'Jelpo (AI)', 'Morvi (AI)', 'Plenko (AI)', 'Wexley (AI)', 'Brindle (AI)', 'Quorra (AI)'];
  const robots = (n, more) => bots.slice(0, n).map((name, i) => ({ pid: -1 - i, name, ai: true, ...(more ? more(i) : {}) }));
  const four = (mine, votes) => ({ mine, choices: ['ringout', 'quiz', 'lastspace', 'outbreak'].map((g, i) => ({ game: g, ...pick(g), votes: votes[i] })) });
  const pick = (id) => { const g = G.find((x) => x.id === id); return { id, name: g.name, rule: g.rule }; };
  const base = (o) => ({ supported: true, online: 7, pid: 3, name: 'Ana', open: [], invites: {}, ...o });
  const room = (o) => base({ room: { id: 12, kind: 'quick', max: 12, host: 3, ...o } });
  // The places of a match with n people and m AI players, the people not all in front.
  const mixed = (n, m) => { const l = robots(m); crowd(n).forEach((p, i) => l.splice(i * 3 + 1, 0, p)); return l.map((p, i) => ({ place: i + 1, ...p, points: 3 * (l.length - i), ...(i === 0 ? { note: '2 rounds won' } : {}) })); };
  const table = (n, by) => names.slice(0, n).map((name, i) => ({ place: i + 1, pid: 3 + ((i + 1) % n), name: names[(i + 1) % n], points: by * (n - i), ...((i + 1) % n === 0 ? { me: true } : {}), ...(i === 0 ? { note: '2 rounds won' } : {}) }));
  const S = {
    home: () => base({ open: [{ room: 12, kind: 'quick', state: 'vote', players: 4, max: 12, in_ms: 9000 }, { room: 13, kind: 'picked', state: 'playing', game: 'ringout', name: 'Ring Out', players: 6, max: 12, ai: 2, watch: true },
      { room: 14, kind: 'tour', state: 'lobby', players: 3, max: 12, leg: 1, legs: 5, in_ms: 15000 }], invites: [{ from: 5, name: 'Ben', in_ms: 41000 }] }),
    empty: () => base({ online: 1, open: {} }),
    old: () => ({ supported: false }),
    waiting: () => room({ state: 'waiting', need: 1, players: crowd(1) }),
    vote: () => room({ state: 'vote', in_ms: 14200, players: crowd(8, (i) => ({ ready: i % 3 === 0 })), vote: { mine: 'ringout', choices: ['ringout', 'quiz', 'lastspace', 'outbreak'].map((g, i) => ({ game: g, ...pick(g), votes: [4, 1, 2, 0][i], ...(i === 0 ? { again: true } : {}) })) } }),
    lobby: () => room({ kind: 'private', state: 'lobby', code: 'KRTB', max: 8, can_start: true, places: 8, ai: bots.slice(0, 4), game: pick('trapdoor'), settings: { game: 'trapdoor', tour: false, rounds: 0, max: 8, most: 12, ai: true, level: 'auto' }, players: crowd(4, (i) => ({ ready: i < 2 })) }),
    people: () => room({ kind: 'private', state: 'lobby', code: 'KRTB', max: 12, need: 1, places: 8, settings: { game: 'vote', tour: false, rounds: 3, max: 12, most: 12, ai: false, level: 'hard' }, players: crowd(1) }),
    held: () => room({ kind: 'private', state: 'lobby', code: 'KRTB', max: 12, line: 2, places: 8, ai: bots.slice(0, 5), game: pick('quiz'), settings: { game: 'quiz', tour: false, rounds: 0, max: 12, most: 12, ai: true, level: 'normal' }, players: crowd(3) }),
    alone: () => room({ state: 'vote', in_ms: 11900, all_ms: 12000, places: 8, ai: bots.slice(0, 7), players: crowd(1), vote: four(undefined, [0, 0, 0, 0]) }),
    filling: () => room({ state: 'vote', in_ms: 8000, all_ms: 20000, places: 8, ai: bots.slice(0, 5), players: crowd(3, (i) => ({ ready: i === 1 })), vote: four('quiz', [0, 2, 0, 0]) }),
    full: () => room({ state: 'vote', in_ms: 2900, all_ms: 9000, places: 12, players: crowd(12, (i) => ({ ready: i % 2 === 0, away: i === 7 })), vote: four('quiz', [3, 5, 2, 1]) }),
    picked: () => room({ kind: 'picked', state: 'lobby', in_ms: 5000, all_ms: 12000, max: 8, places: 6, ai: bots.slice(0, 5), game: pick('derby'), players: crowd(1) }),
    leg: () => room({ kind: 'tour', state: 'lobby', in_ms: 6000, all_ms: 20000, places: 8, ai: bots.slice(0, 6), players: crowd(2) }),
    sixteen: () => room({ kind: 'picked', state: 'lobby', in_ms: 900, all_ms: 20000, max: 16, places: 16, ai: bots.slice(0, 7), game: pick('trapdoor'), players: crowd(9) }),
    line: () => base({ online: 143, line: { place: 3, of: 9, kind: 'picked', name: 'Scrapyard', players: 1 } }),
    lineparty: () => base({ online: 143, line: { place: 12, of: 12, kind: 'quick', players: 4 }, party: { leader: 3, members: [{ pid: 3, name: 'Ana', me: true }, { pid: 5, name: 'Ben' }] } }),
    playbots: () => room({ state: 'playing', game: pick('ringout'), round: 1, rounds: 3, players: crowd(2, (i) => ({ points: 7 - i * 2 })).concat([{ pid: 9, name: 'Gus', watch: true, points: 0 }], robots(5, (i) => ({ points: 10 - 2 * i, out: i > 2 }))) }),
    mixed: () => room({ state: 'results', in_ms: 9000, game: pick('lastspace'), results: mixed(2, 6), players: crowd(2) }),
    lost: () => room({ state: 'results', in_ms: 9000, game: pick('trapdoor'), results: mixed(1, 7).slice(1).concat(mixed(1, 7)[0]).map((r, i) => ({ ...r, note: undefined, place: i + 1, points: 24 - 3 * i })), players: crowd(1) }),
    touralone: () => room({ kind: 'tour', state: 'results', in_ms: 9000, game: pick('ringout'), results: mixed(1, 7), players: crowd(1), tour: { leg: 2, legs: 5, games: ['trapdoor', 'ringout'], rows: [{ place: 1, pid: 3, name: 'Ana', me: true, points: 17 }] } }),
    finalalone: () => room({ kind: 'tour', state: 'results', in_ms: 19000, game: pick('tide'), results: mixed(1, 7), players: crowd(1), tour: { leg: 5, legs: 5, final: true, games: [], rows: [{ place: 1, pid: 3, name: 'Ana', me: true, points: 41 }] } }),
    playing: () => room({ state: 'playing', game: pick('ringout'), round: 2, rounds: 3, players: crowd(6, (i) => ({ points: 10 - i, out: i > 3 })) }),
    results: () => room({ state: 'results', in_ms: 9000, game: pick('lastspace'), results: table(16, 3), players: crowd(16) }),
    tour: () => room({ kind: 'tour', state: 'results', in_ms: 9000, game: pick('ringout'), results: table(8, 3), players: crowd(8), tour: { leg: 2, legs: 5, games: ['trapdoor', 'ringout'], rows: table(8, 7) } }),
    final: () => room({ kind: 'tour', state: 'results', in_ms: 19000, game: pick('tide'), results: table(5, 3), players: crowd(5), tour: { leg: 5, legs: 5, final: true, games: [], rows: table(5, 11) } }),
    broken: () => room({ state: 'results', in_ms: 9000, game: pick('tilt'), results: {}, players: crowd(3) }),
    shared: () => room({ state: 'results', in_ms: 9000, game: pick('tilt'), results: table(11, 3).map((r, i) => ({ ...r, place: i < 2 ? 1 : i === 10 ? 14 : i + 1, ...(i === 3 ? { gone: true } : {}) })), players: crowd(14) }),
    party: () => base({ party: { leader: 3, members: [{ pid: 3, name: 'Ana', me: true }, { pid: 5, name: 'Ben', room: 12 }], asked: [{ pid: 8, name: 'Cleo' }] } }),
  };
  const scene = new URLSearchParams(location.search).get('s') || 'home';
  const on = {}, calls = [];
  const state = () => (S[scene] || S.home)();
  window.fake = { calls, closed: 0, refuse: null, emit: (name, data) => (on['arcade.core.' + name] || []).forEach((f) => f(JSON.parse(JSON.stringify(data)))), scenes: S };
  window.msix = {
    on(name, fn) { (on[name] = on[name] || []).push(fn); },
    ui: { close() { window.fake.closed++; return Promise.resolve(); } },
    async request(method, params) {
      const m = method.replace('arcade.core.', '');
      calls.push([m, JSON.parse(JSON.stringify(params))]);
      if (window.fake.refuse && !['state', 'games'].includes(m)) throw { code: 'busy', message: window.fake.refuse };
      if (m === 'games') { const page = params.page || 1; return { page, pages: Math.ceil(G.length / 8), games: G.slice((page - 1) * 8, page * 8) }; }
      if (m === 'players') return { players: names.slice(0, 9).map((name, i) => ({ pid: 3 + i, name, ...(i === 4 ? { busy: true } : {}) })) };
      if (m === 'stats') return { played: 41, won: 9, tours: 3, tours_won: 1, games: G.map((g, i) => ({ id: g.id, name: g.name, played: 12 - (i % 5), won: i % 4, ...(i % 3 ? { best: 83 + i, unit: ['s', 'points', 'plates'][i % 3] } : {}) })) };
      return state();
    },
  };
})();
