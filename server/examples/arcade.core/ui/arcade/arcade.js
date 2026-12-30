// The Arcade's menu. It draws what arcade.core says (docs/developers/ARCADE.md) and sends back what was chosen; the
// server decides everything. Keys as a controller sends them: arrows go to the next thing in that direction, Enter chooses,
// Space or Backspace one step back, Page Up / Page Down the tabs; Esc closes the page (the game's page host does).
(function () {
  'use strict';
  const app = document.getElementById('app'), root = document.documentElement;
  const T = {
    title: 'SixM Arcade', play: 'Play', party: 'Party', numbers: 'My numbers', online: (n) => n + (n === 1 ? ' player here' : ' players here'),
    quick: 'Quick Play', quickText: 'Vote on a game and go', tour: 'Tour', tourText: 'Five games in a row, one winner',
    priv: 'Private match', privText: 'Your rules, your friends', code: 'Enter a code', codeText: 'Join a private match', open: 'Going on now', noOpen: 'Nobody is playing. Start something!',
    vote: 'Vote', watch: 'Watch now, play the next round', tourLeg: (a, b) => 'Game ' + a + ' of ' + b, starts: 'starts in ',
    players: (a, b) => (a === b ? a : a + ' to ' + b) + ' players', upTo: (n) => 'up to ' + n, filled: (a, b) => a + ' of ' + b + ' players', free: 'free', bots: 'AI players take the empty places.', botsOff: 'Without them', botsNeed: 'At least 2 people', startNow: 'Start now',
    lineAt: (n) => 'You are number ' + n + ' in line', lineOf: (n) => (n === 1 ? 'Nobody else is waiting.' : n + ' are in line.'), lineText: 'Every match is taken. You go in by yourself when one is free.', lineWalk: 'You can close this and walk around. You keep your place.',
    lineParty: (n) => 'Your party of ' + n + ' goes in together.', lineFor: (n) => 'You wait for ' + n, lineHost: (n) => 'Every match is taken. Yours is number ' + n + ' in line and starts by itself.', lineLeave: 'Leave the line',
    ai: 'AI players', level: 'How good they are', levels: { auto: 'As good as you', easy: 'Easy', normal: 'Normal', hard: 'Hard' }, on: 'On', off_: 'Off', winsCount: 'Wins count with 2 or more people.', tourDone: 'Tour finished', tourMine: 'Your points', minutes: (n) => 'about ' + n + ' min', cars: 'with cars', teams: 'in teams', few: (n) => 'Needs ' + n + ' players: the lobby waits',
    back: 'Back', leave: 'Leave', ready: 'Ready', start: 'Start', again: 'Play again', votes: (n) => n + (n === 1 ? ' vote' : ' votes'), mine: 'Your vote',
    wait: (n) => (n === 1 ? 'One more player and it starts' : n + ' more players and it starts'), waitTitle: 'Waiting for players', waitText: 'You can close this and walk around. You are taken in when it starts.',
    here: 'Players', host: 'host', out: 'out', gone: 'left', broken: 'That game was called off', late: 'next round', away: 'gone for a moment', game: 'Game', rounds: 'Rounds', most: 'Most players', own: 'As the game says', anyVote: 'Vote each time', random: 'Random',
    codeIs: 'Friends join with this code', hostStarts: 'The host starts the match', startsSoon: 'Starts in', round: (a, b) => 'Round ' + a + ' of ' + b, keep: 'Back to the game', shut: 'Close', rejoin: (n) => 'You dropped out of ' + n, goBack: 'Go back in',
    results: 'Results', next: 'Next in', final: 'Tour: final places', tourTable: 'Tour so far', points: 'points', party0: 'Your party', partyText: 'A party goes into every match together.', alone: 'You are on your own. Ask somebody in.',
    ask: 'Ask in', asked: 'asked', remove: 'Remove', leaveParty: 'Leave the party', others: 'Who is here', nobody: 'Nobody else is here right now.', busy: 'in a match', invites: (n) => n + ' asks you into a party', yes: 'Join', no: 'No',
    played: 'Games played', won: 'Won', tours: 'Tours played', toursWon: 'Tours won', noNumbers: 'Play your first game, then your numbers are here.', wins: (n) => n + ' won', times: (n) => n + ' played',
    old: 'Your SixM is too old for the Arcade. Update it and join again.', off: 'The game is not connected', wrong: 'Something went wrong', loading: 'One moment', pickFor: 'Choose the game', join: 'Join',
  };
  const UNIT = { s: ' s', points: ' points', plates: ' plates', kills: ' kills', rings: ' rings', answers: ' right', walls: ' walls' };
  const ORDER = ['falling', 'brains', 'race', 'chase', 'cars', 'weapons'];
  const esc = (s) => String(s == null ? '' : s).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  const list = (v) => (Array.isArray(v) ? v : []);  // an empty Lua table arrives as {}
  // tab: play | party | numbers; view: '' | code | pick (a game for my private match). at: the key of the chosen thing.
  const st = { state: null, games: [], tab: 'play', view: '', at: '', letters: [], pos: 0, people: null, stats: null, busy: false, msg: '', bad: false };

  // ---- the server ----------------------------------------------------------------------------------------------------
  const ask = (method, params) => (window.msix && msix.request ? msix.request('arcade.core.' + method, params || {}) : Promise.reject({ message: T.off }));
  const close = () => { if (window.msix && msix.ui && msix.ui.close) msix.ui.close().catch(() => {}); };
  let sayTimer = 0;
  function say(text, bad) {
    st.msg = text || ''; st.bad = !!bad;
    clearTimeout(sayTimer);
    if (text) sayTimer = setTimeout(() => { st.msg = ''; render(); }, 6000);
  }
  const failed = (e) => say(((e && e.message) || T.wrong).replace(/^[a-z_]+: /, ''), true);
  // Every "in so many ms" becomes a time of this page's clock.
  function due(o) { if (o && typeof o.in_ms === 'number') o.end = Date.now() + o.in_ms; return o; }
  function take(s) {
    if (!s || typeof s !== 'object') return;
    s.open = list(s.open).map(due); s.invites = list(s.invites).map(due);
    due(s.room); due(s.back);
    enter(s.room);
    st.state = s;
  }
  // Into a match: its own screen, and the page out of the way the moment it begins.
  function enter(room) {
    const was = st.state && st.state.room;
    if (room && (!was || was.id !== room.id || was.state !== room.state)) { st.tab = 'play'; st.view = ''; st.at = ''; }
    if (room && room.state === 'loading' && was && was.state !== 'loading') close();
  }
  function send(method, params, then) {
    if (st.busy) return;
    st.busy = true;
    ask(method, params).then((r) => { st.busy = false; say(''); take(r); if (then) then(r); render(); })
      .catch((e) => { st.busy = false; failed(e); render(); });
  }
  function loadGames() {
    const got = [];
    const page = (n) => ask('games', { page: n }).then((r) => { got.push(...list(r.games)); return n < (r.pages || 1) && n < 20 ? page(n + 1) : got; });
    return page(1).then((all) => { st.games = all.slice().sort((a, b) => ORDER.indexOf(a.category) - ORDER.indexOf(b.category)); render(); }).catch(() => {});
  }
  const loadPeople = () => ask('players').then((r) => { st.people = list(r.players); render(); }).catch((e) => { st.people = []; failed(e); render(); });
  const loadStats = () => ask('stats').then((r) => { st.stats = r || {}; render(); }).catch((e) => { st.stats = {}; failed(e); render(); });
  function on(name, fn) { if (window.msix && msix.on) msix.on('arcade.core.' + name, (d) => { if (!st.state) return; fn(d || {}); render(); }); }
  on('room', (d) => { const r = d.room || undefined; enter(due(r)); st.state.room = r; });
  on('open', (d) => { st.state.open = list(d.open).map(due); if (d.online !== undefined) st.state.online = d.online; });
  on('party', (d) => { st.state.party = d.party || undefined; if (st.tab === 'party') loadPeople(); });
  on('line', (d) => { st.state.line = d.line || undefined; });
  on('back', (d) => { st.state.back = due(d.back || undefined); });
  on('invite', (d) => { st.state.invites = st.state.invites.filter((i) => i.from !== d.from); if (!d.gone) st.state.invites.push(due(d)); });

  // ---- drawing ---------------------------------------------------------------------------------------------------------
  // go(key, what it does, class, inside): one thing that can be chosen.
  let does = {};
  function go(key, fn, cls, inside) { does[key] = fn; return `<div class="${cls}" data-do="${esc(key)}">${inside}</div>`; }
  const act = (key, text, fn, cls) => go(key, fn, 'act ' + (cls || ''), esc(text));
  const left = (end) => Math.max(0, Math.ceil((end - Date.now()) / 1000));
  const clock = (end) => `<span class="clock${left(end) <= 5 ? ' soon' : ''}" data-end="${end}">${left(end)}</span>`;
  const art = (id) => `<div class="art">${window.stage(id)}</div>`;
  const byId = (id) => st.games.find((g) => g.id === id);

  function top(right) {
    const n = (st.state && st.state.invites.length) || 0;
    const tab = (id, text, more) => go('tab:' + id, () => setTab(id), 'tab' + (st.tab === id ? ' on' : ''), esc(text) + (more ? `<i>${more}</i>` : ''));
    return `<div class="top"><b>${T.title}</b>${tab('play', T.play)}${tab('party', T.party, n)}${tab('numbers', T.numbers)}<div class="right">${right || ''}</div></div>`;
  }
  function calls() {
    let out = '';
    const s = st.state;
    if (s.back && !s.room && left(s.back.end)) out += `<div class="call"><span>${esc(T.rejoin(s.back.name))}</span>${act('rejoin', T.goBack, () => send('rejoin'), 'do')}</div>`;
    const i = s.invites.find((x) => left(x.end));
    if (i) {
      out += `<div class="call"><span>${esc(T.invites(i.name))}</span>${act('yes', T.yes, () => send('party_answer', { from: i.from, yes: true }), 'do')}`
        + `${act('no', T.no, () => send('party_answer', { from: i.from, yes: false }))}</div>`;
    }
    return out;
  }
  const facts = (g) => [T.players(g.min, g.max), T.minutes(g.minutes)].concat(g.cars ? [T.cars] : [], g.teams ? [T.teams] : []).join(', ');
  function about(key) {
    const g = byId(String(key).replace(/^game:/, '')) || st.games[0];
    if (!g) return '';
    return `<b>${esc(g.name)}</b><span>${esc(g.rule)}</span><em>${esc(facts(g))}${g.playable ? '' : `<i>${esc(T.few(g.min))}</i>`}</em>`;
  }
  const games = (choose) => `<div class="games">${st.games.map((g) => go('game:' + g.id, () => choose(g.id), 'game' + (g.playable ? '' : ' wait'), art(g.id) + `<b>${esc(g.name)}</b><small>${esc(T.upTo(g.max))}</small>`)).join('')}</div>`
    + `<div class="about" id="about">${about(st.at)}</div>`;
  function way(key, title, text, right, fn, cls) { return go(key, fn, 'way ' + (cls || ''), `<b>${esc(title)}</b>${text ? `<small>${text}</small>` : ''}${right ? `<em>${right}</em>` : ''}`); }
  // An AI player: the sign in front, the name without its "(AI)".
  const bot = '<i class="bot">AI</i>';
  const named = (p) => (p.ai ? bot : '') + `<span>${esc(p.ai ? String(p.name).replace(/ \(AI\)$/, '') : p.name)}</span>`;
  function openRow(o) {
    const title = o.kind === 'tour' ? T.tour : o.name || T.vote;
    const text = o.watch ? T.watch : o.kind === 'tour' && o.leg ? T.tourLeg(o.leg, o.legs) : '';
    const soon = o.end && !o.watch ? T.starts + `<span data-end="${o.end}">${left(o.end)}</span> s` : '';
    return way('open:' + o.room, title, [text, soon].filter(Boolean).join(', '), esc(o.players + ' / ' + o.max), () => send('join', { room: o.room }), o.watch ? '' : 'now');
  }
  function home() {
    const open = st.state.open.slice(0, 5);
    return `<div class="body"><div class="side">${go('quick', () => send('quick'), 'quick', `<b>${T.quick}</b><span>${T.quickText}</span>`)}`
      + way('tour', T.tour, T.tourText, '', () => send('tour')) + way('create', T.priv, T.privText, '', () => send('create', { game: 'vote' }))
      + way('code', T.code, T.codeText, '', () => { st.view = 'code'; st.letters = ['', '', '', '']; st.pos = 0; st.at = ''; render(); })
      + `<h2>${T.open}</h2>${open.length ? open.map(openRow).join('') : `<div class="none">${T.noOpen}</div>`}</div>`
      + `<div class="main">${games((id) => send('pick', { game: id }))}</div></div>`;
  }
  function codeView() {
    const full = st.letters.every(Boolean);
    return `<div class="body"><div class="enter"><b>${T.code}</b><br><div class="code">${st.letters.map((c, i) => `<i class="${i === st.pos ? 'on' : ''}" data-pos="${i}">${esc(c)}</i>`).join('')}</div>`
      + `<div class="acts">${act('joincode', T.join, joinCode, full ? 'do' : 'off')}${act('backout', T.back, back)}</div></div></div>`;
  }
  function joinCode() { if (st.letters.every(Boolean)) send('join', { code: st.letters.join('') }); }
  // How many of the AI players who would come are shown already: one after the other while the clock runs, all of them a moment
  // before the end. Where no clock runs they are all there.
  function arrived(room) {
    const n = list(room.ai).length;
    if (!room.end || !room.all_ms) return n;
    const gone = 1 - Math.max(0, room.end - Date.now() - 800) / Math.max(1, room.all_ms - 800);
    return Math.max(0, Math.min(n, Math.floor(gone * n + 0.001)));
  }
  let shownBots = -1;
  // Everybody who plays: people first, then the AI players in the places nobody has taken, then what is still free.
  function people(room) {
    const here = list(room.players).slice(0, 16), bots = list(room.ai).map((name) => ({ name, ai: true })), n = shownBots = arrived(room);
    const rows = here.map((p) => `<div class="who${p.me ? ' me' : ''}${p.out ? ' out' : ''}${p.away ? ' away' : ''}">`
      + `${p.ai ? '' : `<i class="tick${p.ready ? ' on' : ''}"></i>`}${named(p)}<em>${esc(p.away ? T.away : p.watch ? T.late : p.out ? T.out : p.pid === room.host && room.kind === 'private' ? T.host : '')}</em></div>`)
      .concat(bots.slice(0, n).map((p) => `<div class="who ai">${named(p)}</div>`));
    if (!room.places) return `<div class="side"><h2>${T.here} ${rows.length} / ${room.max}</h2><div class="people">${rows.join('')}</div></div>`;
    const full = rows.length;
    while (rows.length < Math.min(16, room.places)) rows.push(`<div class="who free"><span>${T.free}</span></div>`);
    const bar = rows.map((_, i) => `<i class="${i < here.length ? 'on' : i < full ? 'ai' : ''}"></i>`).join('');
    return `<div class="side queue"><h2>${esc(T.filled(full, rows.length))}</h2><div class="fill">${bar}</div>${bots.length ? `<p class="hint">${T.bots}</p>` : ''}<div class="people">${rows.join('')}</div></div>`;
  }
  const mine = (room) => list(room.players).find((p) => p.me) || {};
  const leave = () => act('leave', T.leave, () => send('leave'), 'last');
  // Alone there is nobody to wait for.
  const readyAct = (room) => act('ready', list(room.ai).length && list(room.players).length === 1 ? T.startNow : T.ready, () => send('ready', { on: !mine(room).ready }), mine(room).ready ? 'on' : 'do');
  function voteView(room) {
    const v = room.vote || {}, all = list(v.choices), most = Math.max(1, list(room.players).length);
    const cards = all.map((c) => go('vote:' + c.game, () => send('vote', { game: c.game }), 'vote' + (v.mine === c.game ? ' mine' : ''),
      `<small>${c.again ? T.again : '&nbsp;'}</small>${art(c.game)}<b>${esc(c.name)}</b><span>${esc(c.rule)}</span><u style="--share:${Math.round(100 * (c.votes || 0) / most)}%"><i>${v.mine === c.game ? T.mine : ''}</i>${esc(T.votes(c.votes || 0))}</u>`));
    return `<div class="body"><div class="main"><div class="votes">${cards.join('')}</div><div class="acts">${readyAct(room)}${leave()}</div></div>${people(room)}</div>`;
  }
  function sets(room) {
    const s = room.settings || {}, change = (o) => send('settings', o), g = byId(s.game);
    const name = s.tour ? T.tour : s.game === 'random' ? T.random : g ? g.name : T.anyVote;
    const step = (key, fn, sign) => go(key, fn, 'step', sign), most = s.most || 16, levels = ['auto', 'easy', 'normal', 'hard'], at = Math.max(0, levels.indexOf(s.level));
    const bots = s.ai === undefined ? '' : `<div class="set"><span><small>${T.ai}</small>${s.ai ? T.on : T.off_}</span>${go('ai', () => change({ ai: !s.ai }), 'step wide' + (s.ai ? ' on' : ''), '<i></i>')}</div>`
      + (s.ai ? `<div class="set">${step('l-', () => { if (at > 0) change({ level: levels[at - 1] }); }, '&minus;')}<span><small>${T.level}</small>${T.levels[levels[at]]}</span>${step('l+', () => { if (at < 3) change({ level: levels[at + 1] }); }, '+')}</div>` : `<div class="set"><span><small>${T.botsOff}</small>${T.botsNeed}</span></div>`);
    return `<div class="sets"><div class="set"><span><small>${T.game}</small>${esc(name)}</span>${go('setgame', () => { st.view = 'pick'; st.at = ''; render(); }, 'step', '&hellip;')}</div>`
      + `<div class="set">${step('r-', () => change({ rounds: Math.max(0, (s.rounds || 0) - 1) }), '&minus;')}<span><small>${T.rounds}</small>${s.rounds ? s.rounds : T.own}</span>${step('r+', () => change({ rounds: Math.min(5, (s.rounds || 0) + 1) }), '+')}</div>`
      + `<div class="set">${step('m-', () => change({ max: Math.max(2, (s.max || most) - 1) }), '&minus;')}<span><small>${T.most}</small>${s.max || most}</span>${step('m+', () => change({ max: Math.min(most, (s.max || most) + 1) }), '+')}</div></div>${bots && `<div class="sets">${bots}</div>`}`;
  }
  function lobbyView(room) {
    const host = room.kind === 'private' && mine(room).pid === room.host, s = room.settings || {};
    const g = room.game && room.game.id ? room.game : null;
    const name = g ? g.name : room.state === 'waiting' ? T.waitTitle : room.kind === 'tour' || s.tour ? T.tour : s.game === 'random' ? T.random : T.anyVote;
    const text = g ? g.rule : room.kind === 'tour' || s.tour ? T.tourText : room.state === 'waiting' ? T.waitText : '';
    const note = room.line ? T.lineHost(room.line) : room.need ? T.wait(room.need) : room.kind === 'private' && !host ? T.hostStarts : '';
    const letters = room.code ? `<p>${T.codeIs}</p><div class="code">${room.code.split('').map((c) => `<i>${esc(c)}</i>`).join('')}</div>` : '';
    return `<div class="body"><div class="main"><div class="show">${art(g ? g.id : '')}<div><b>${esc(name)}</b><p>${esc(text)}</p>${note ? `<p>${esc(note)}</p>` : ''}${letters}</div></div>${host ? sets(room) : ''}`
      + `<div class="acts">${host ? act('start', T.start, () => { if (room.can_start) send('start'); }, room.can_start ? 'do' : 'off') : room.state === 'waiting' ? act('keep', T.shut, close, 'do') : readyAct(room)}${leave()}</div></div>${people(room)}</div>`;
  }
  // Every match is taken: the place in the line.
  function lineView(l) {
    const g = st.games.find((x) => x.name === l.name);
    return `<div class="body"><div class="main"><div class="show line"><div class="big"><b>${l.place}</b></div><div><b>${esc(T.lineAt(l.place))}</b><p>${esc(T.lineText)}</p><p>${esc(T.lineOf(l.of))}${l.players > 1 ? ' ' + esc(T.lineParty(l.players)) : ''}</p><p>${T.lineWalk}</p></div></div>`
      + `<div class="acts">${act('keep', T.shut, close, 'do')}${act('leave', T.lineLeave, () => send('leave'), 'last')}</div></div>`
      + `<div class="side"><h2>${esc(T.lineFor(l.name || (l.kind === 'tour' ? T.tour : l.kind === 'private' ? T.priv : T.quick)))}</h2><div class="pic">${window.stage(g ? g.id : '')}</div>${g ? `<p class="hint">${esc(g.rule)}</p>` : ''}</div></div>`;
  }
  const place = (r, note) => `<div class="tr p${r.place}${r.me ? ' me' : ''}${r.gone ? ' gone' : ''}"><b>${r.place}</b><div>${named(r)}</div><em>${esc(note || '')}</em><u>${esc(r.points === undefined ? '' : r.points)}</u></div>`;
  function resultsView(room) {
    const t = room.tour, final = t && t.final, rows = list(final ? t.rows : room.results).slice(0, 16);
    let side = '';
    // Nobody has a place in a Tour of their own: only the points.
    const own = t && list(t.rows).length === 1 ? `<div class="sum"><b>${esc(list(t.rows)[0].points)}</b><span>${T.tourMine}</span></div>` : '';
    if (final && own) return `<div class="body"><div class="main"><h2>${T.tourDone}</h2>${own}<p class="hint">${T.winsCount}</p><div class="acts low">${act('keep', T.shut, close, 'do')}${leave()}</div></div>`
      + `<div class="side"><h2>${esc(room.game ? room.game.name : T.results)}</h2><div class="table">${list(room.results).slice(0, 16).map((r) => place({ ...r, place: r.place + 100 }).replace(`<b>${r.place + 100}`, `<b>${r.place}`)).join('')}</div></div></div>`;
    if (final) side = `<div class="side"><h2>${esc(room.game ? room.game.name : T.results)}</h2><div class="table">${list(room.results).slice(0, 16).map((r) => place({ ...r, place: r.place + 100 }).replace(`<b>${r.place + 100}`, `<b>${r.place}`)).join('')}</div></div>`;
    else if (t) side = `<div class="side"><h2>${T.tourTable}: ${T.tourLeg(t.leg, t.legs)}</h2><div class="table">${own || list(t.rows).slice(0, 16).map((r) => place({ ...r, place: r.place + 100 }).replace(`<b>${r.place + 100}`, `<b>${r.place}`)).join('')}</div></div>`;
    else if (room.game) side = `<div class="side"><div style="height:16rem">${window.stage(room.game.id)}</div></div>`;
    return `<div class="body"><div class="main"><h2>${final ? T.final : T.results + (room.game ? ': ' + esc(room.game.name) : '')}</h2><div class="table places${rows.length > 10 ? ' many' : ''}">${rows.length ? rows.map((r) => place(r, r.gone ? T.gone : r.note)).join('') : `<div class="none">${T.broken}</div>`}</div>`
      + `<div class="acts">${act('keep', T.shut, close, 'do')}${leave()}</div></div>${side}</div>`;
  }
  function cardView(room) {
    const rows = list(room.players).slice().sort((a, b) => (b.points || 0) - (a.points || 0)).slice(0, 8);
    return `<div class="top"><b>${esc(room.game ? room.game.name : T.title)}</b><div class="right">${room.rounds > 1 && room.round ? T.round(room.round, room.rounds) : ''}</div></div>`
      + `<div class="body"><div class="people">${rows.map((p) => `<div class="who${p.me ? ' me' : ''}${p.out ? ' out' : ''}">${named(p)}<em>${esc(p.out ? T.out : p.watch ? T.late : '')}</em><b>${p.points || 0}</b></div>`).join('')}</div>`
      + `<div class="acts">${act('keep', T.keep, close, 'do')}${act('leave', T.leave, () => send('leave'))}</div></div>`;
  }
  function partyView() {
    const s = st.state, p = s.party, members = p ? list(p.members) : [], lead = p && p.leader === s.pid, asked = p ? list(p.asked) : [];
    const rows = members.map((m) => `<div class="call" style="border-color:${m.me ? 'var(--pick)' : 'var(--edge)'}"><span>${esc(m.name)}</span>${lead && !m.me ? act('kick:' + m.pid, T.remove, () => send('party_kick', { pid: m.pid })) : ''}</div>`)
      .concat(asked.map((m) => `<div class="who"><span>${esc(m.name)}</span><em>${T.asked}</em></div>`));
    const free = (st.people || []).filter((q) => q.pid !== s.pid && !members.some((m) => m.pid === q.pid) && !asked.some((m) => m.pid === q.pid)).slice(0, 11);
    return `<div class="body"><div class="split"><div class="list"><h2>${T.party0}</h2>${rows.length ? rows.join('') : `<div class="none">${T.alone}</div>`}<div class="none">${T.partyText}</div>`
      + `${p ? `<div class="acts">${act('partyleave', T.leaveParty, () => send('party_leave'))}</div>` : ''}</div>`
      + `<div class="list"><h2>${T.others}</h2>${!st.people ? `<div class="none">${T.loading}</div>` : free.length ? free.map((q) => way('ask:' + q.pid, q.name, q.busy ? T.busy : '', esc(T.ask), () => send('party_invite', { pid: q.pid }))).join('') : `<div class="none">${T.nobody}</div>`}</div></div></div>`;
  }
  function numbersView() {
    const s = st.stats;
    if (!s) return `<div class="body"><div class="none">${T.loading}</div></div>`;
    const sum = (n, text) => `<div class="sum"><b>${n || 0}</b><span>${text}</span></div>`;
    const rows = list(s.games).map((g) => `<div class="tr"><span>${esc(g.name)}</span><em>${esc(T.times(g.played || 0))}</em><em>${esc(T.wins(g.won || 0))}</em><u>${g.best === undefined ? '' : esc(g.best + (UNIT[g.unit] || ''))}</u></div>`);
    return `<div class="body"><div class="main"><div class="sums">${sum(s.played, T.played)}${sum(s.won, T.won)}${sum(s.tours, T.tours)}${sum(s.tours_won, T.toursWon)}</div><p class="hint">${T.winsCount}</p>`
      + `${rows.length ? `<div class="nums">${rows.join('')}</div>` : `<div class="none">${T.noNumbers}</div>`}</div></div>`;
  }
  function render() {
    does = {};
    const s = st.state, room = s && s.room;
    app.className = '';
    if (!s || s.supported === false) app.innerHTML = `<div class="top"><b>${T.title}</b></div><div class="body"><div class="none">${esc(s ? T.old : st.msg || T.loading)}</div></div>`;
    else if (room && (room.state === 'loading' || room.state === 'playing') && st.tab === 'play') { app.className = 'card'; app.innerHTML = cardView(room) + message(); } else {
      const right = room && room.end ? `${room.state === 'results' ? T.next : T.startsSoon} &nbsp; ${clock(room.end)}` : esc(T.online(s.online || 0));
      const view = st.tab === 'party' ? partyView : st.tab === 'numbers' ? numbersView : st.view === 'code' && !room ? codeView : st.view === 'pick' && room ? () => pickView()
        : !room ? (s.line ? () => lineView(s.line) : home) : room.state === 'vote' ? () => voteView(room) : room.state === 'results' ? () => resultsView(room) : () => lobbyView(room);
      app.innerHTML = top(right) + calls() + view() + message();
    }
    const all = things();
    if (!all.some((e) => e.dataset.do === st.at)) st.at = first(all);
    mark();
  }
  const message = () => (st.msg ? `<div class="msg${st.bad ? ' bad' : ''}">${esc(st.msg)}</div>` : '');
  function pickView() {
    const set = (o) => send('settings', o, () => { st.view = ''; });
    return `<div class="body"><div class="side"><h2>${T.pickFor}</h2>${way('any', T.anyVote, T.quickText, '', () => set({ game: 'vote', tour: false }))}${way('rand', T.random, '', '', () => set({ game: 'random', tour: false }))}`
      + `${way('settour', T.tour, T.tourText, '', () => set({ tour: true }))}<div class="acts">${act('backout', T.back, back)}</div></div><div class="main">${games((id) => set({ game: id, tour: false }))}</div></div>`;
  }

  // ---- choosing ----------------------------------------------------------------------------------------------------------
  const things = () => [...app.querySelectorAll('[data-do]')];
  // Where a screen starts: its main action, never Leave or Remove, nor an invitation that just came up.
  function first(all) {
    const keys = all.map((e) => e.dataset.do);
    return ['rejoin', 'quick', 'start', 'ready', 'any', 'joincode', 'keep'].find((k) => keys.includes(k)) || keys.find((k) => !/^(tab:|kick:|leave$|partyleave$|yes$|no$)/.test(k)) || 'tab:' + st.tab;
  }
  function mark() {
    for (const e of things()) e.classList.toggle('sel', e.dataset.do === st.at);
    const a = document.getElementById('about');
    if (a && /^game:/.test(st.at)) a.innerHTML = about(st.at);
  }
  // The nearest thing in that direction: straight ahead counts more than near by to the side.
  function move(dx, dy) {
    const all = things(), now = all.find((e) => e.dataset.do === st.at);
    if (!now) { st.at = first(all); return mark(); }
    const a = now.getBoundingClientRect();
    let best = null, least = Infinity;
    for (const e of all) {
      if (e === now) continue;
      const b = e.getBoundingClientRect();
      const ahead = dx ? (dx > 0 ? b.left - a.right : a.left - b.right) : dy > 0 ? b.top - a.bottom : a.top - b.bottom;
      if (ahead < -2) continue;
      const aside = dx ? Math.max(0, b.top - a.bottom, a.top - b.bottom) : Math.max(0, b.left - a.right, a.left - b.right);
      const middle = dx ? Math.abs(b.top + b.height / 2 - a.top - a.height / 2) : Math.abs(b.left + b.width / 2 - a.left - a.width / 2);
      const cost = ahead + aside * 4 + middle * 0.3;
      if (cost < least) { least = cost; best = e; }
    }
    if (best) { st.at = best.dataset.do; mark(); }
  }
  function setTab(id) {
    if (st.tab === id) return;
    st.tab = id; st.view = ''; st.at = '';
    if (id === 'party') { st.people = null; loadPeople(); }
    if (id === 'numbers') { st.stats = null; loadStats(); }
    render();
  }
  function back() {
    if (st.view) { st.view = ''; st.at = ''; return render(); }
    if (st.tab !== 'play') return setTab('play');
    return undefined;
  }
  function codeKey(k) {
    const l = st.letters, A = 65;
    if (/^[a-z]$/i.test(k)) { l[st.pos] = k.toUpperCase(); st.pos = Math.min(l.length - 1, st.pos + 1); } else if (k === 'Backspace') {
      if (!l[st.pos] && st.pos) st.pos--;
      else if (!l.some(Boolean)) return false;
      l[st.pos] = '';
    } else if (k === 'ArrowLeft' || k === 'ArrowRight') st.pos = Math.max(0, Math.min(l.length - 1, st.pos + (k === 'ArrowRight' ? 1 : -1)));
    else if (k === 'ArrowUp' || k === 'ArrowDown') l[st.pos] = l[st.pos] ? String.fromCharCode(A + ((l[st.pos].charCodeAt(0) - A + (k === 'ArrowUp' ? 1 : 25)) % 26)) : k === 'ArrowUp' ? 'A' : 'Z';
    else if (k === 'Enter') { joinCode(); return true; } else return false;
    render();
    return true;
  }
  // A key held down since before the page opened is not a choice.
  const held = new Set();
  let shownAt = 0;
  document.addEventListener('keyup', (e) => held.delete(e.key));
  document.addEventListener('keydown', (e) => {
    root.className = 'keys';
    const k = e.key, tabs = ['play', 'party', 'numbers'];
    if (e.repeat && (held.has(k) || Date.now() - shownAt < 300)) { held.add(k); return e.preventDefault(); }
    if (e.repeat && (k === 'Enter' || k === ' ')) return e.preventDefault();
    if (st.view === 'code' && !(st.state && st.state.room) && st.tab === 'play' && codeKey(k)) return e.preventDefault();
    if (k === 'ArrowLeft') move(-1, 0);
    else if (k === 'ArrowRight') move(1, 0);
    else if (k === 'ArrowUp') move(0, -1);
    else if (k === 'ArrowDown') move(0, 1);
    else if (k === 'Enter') { if (does[st.at]) does[st.at](); } else if (k === ' ' || k === 'Backspace') back();
    else if (k === 'PageUp' || k === 'PageDown') setTab(tabs[Math.max(0, Math.min(2, tabs.indexOf(st.tab) + (k === 'PageDown' ? 1 : -1)))]);
    else return undefined;
    return e.preventDefault();
  });
  let mouse = '';
  document.addEventListener('mousemove', (e) => {
    const at = e.clientX + ',' + e.clientY;
    if (mouse && at !== mouse) {
      root.className = '';
      const t = e.target.closest && e.target.closest('[data-do]');
      if (t && t.dataset.do !== st.at) { st.at = t.dataset.do; mark(); }
    }
    mouse = at;
  });
  app.addEventListener('click', (e) => {
    const t = e.target.closest('[data-do],[data-pos]');
    if (!t) return;
    if (t.dataset.pos) { st.pos = +t.dataset.pos; return render(); }
    st.at = t.dataset.do;
    mark();
    if (does[st.at]) does[st.at]();
  });
  // Only the numbers that count down and the places that fill change between two answers of the server.
  setInterval(() => {
    const room = st.state && st.state.room;
    if (room && room.all_ms && room.end && st.tab === 'play' && !st.view && arrived(room) !== shownBots) render();
    for (const e of app.querySelectorAll('[data-end]')) {
      const n = left(+e.dataset.end);
      if (e.textContent !== String(n)) { e.textContent = n; if (e.classList.contains('clock')) e.classList.toggle('soon', n <= 5); }
    }
  }, 200);
  // Shown (again): everything afresh, a match first.
  function shown() {
    shownAt = Date.now(); st.busy = false; st.view = ''; st.tab = 'play'; st.at = ''; say('');
    load();
  }
  // Until there is an answer it asks again: while the game still loads the server refuses everything.
  let again = 0;
  function load() {
    clearTimeout(again);
    ask('state').then((s) => { st.state = null; take(s); render(); loadGames(); })
      .catch((e) => { if (!/^loading/.test((e && (e.code || e.message)) || '')) failed(e); render(); again = setTimeout(load, 1500); });
  }
  window.addEventListener('focus', shown);
  render();
  shown();
  app.focus();
})();
