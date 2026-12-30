// Street (online.underworld): a small menu. Opened from a person's prompt it is the panel of that one deal and closes when
// the deal is done; opened with its key it lists the nearest places and the wanted cars. The server decides every price and
// deal; this page only asks. Up / down choose, left / right the amount, Enter does it, Tab switches lists (on a pad: D-pad,
// A, RB / LB). The key that opened a deal at a person (E) closes it again; any other closing is the game's.
(function () {
  'use strict';
  const app = document.getElementById('app');
  const DOES = { supplier: 'Buy goods', dealer: 'Sell goods', fence: 'Sell jewellery', yard: 'Sell a stolen car' };
  const ROWS = 6, POLL_MS = 5000, CLOSE_MS = 1100;
  const st = { tab: 'places', sel: 0, first: 0, s: null, at: 0, places: null, n: {}, busy: false, msg: '', bad: false, only: false, shown: false, polled: 0, e: 0 };

  const esc = (s) => String(s == null ? '' : s).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  const money = (n) => '$' + Math.floor(n || 0).toString().replace(/\B(?=(\d{3})+(?!\d))/g, ',');
  const plain = (s) => String(s || '').replace(/~[a-z]~/g, '');
  const list = (v) => (Array.isArray(v) ? v : []);  // an empty Lua table arrives as {}
  const far = (m) => (m === undefined ? '' : m >= 1000 ? (m / 1000).toFixed(1) + ' km' : m + ' m');
  // Seconds left of something the server gave at the last answer, counted on here.
  const left = (s) => Math.max(0, Math.ceil((s || 0) - (Date.now() - st.at) / 1000));
  const clock = (s) => Math.floor(s / 60) + ':' + String(s % 60).padStart(2, '0');

  function call(method, params) {
    if (!window.msix || !msix.request) return Promise.reject({ message: 'Not connected' });
    return msix.request('online.underworld.' + method, params || {});
  }
  function say(text, bad) { st.msg = plain(text); st.bad = !!bad; }
  const reason = (e) => plain((e && e.message) || 'Something went wrong').replace(/^[a-z_]+: /, '');
  function close() { if (window.msix && msix.ui && msix.ui.close) msix.ui.close().catch(() => {}); }

  // ---- the server ------------------------------------------------------------------------------------------------------
  const atDeal = (s) => !!(s && (s.place || s.offer || s.home));
  function take(s) {
    st.s = s; st.at = Date.now();
    if (!atDeal(s) && st.tab === 'deal') st.tab = 'places';
  }
  let asked = 0;
  function load(first) {
    const token = ++asked;
    return call('state').then((s) => {
      if (token !== asked) return;  // a newer answer is on its way
      if (first) { st.only = !!s.deal; st.tab = atDeal(s) ? 'deal' : 'places'; }
      else if (st.only && !atDeal(s)) return close();  // walked away from the person
      take(s);
    }).catch((e) => say(reason(e), true)).then(render);
  }
  function loadPlaces() {
    return call('places').then((r) => { st.places = list(r.places); }).catch((e) => say(reason(e), true)).then(render);
  }
  function act(params) {
    if (st.busy) return;
    st.busy = true;
    ++asked;  // a poll sent before the deal must not draw over its answer
    call('act', params).then((s) => {
      take(s); say(s.text);
      if (st.only && s.done) setTimeout(() => { if (st.only) close(); }, CLOSE_MS);
    }, (e) => { say(reason(e), true); return load(); })
      .then(() => { st.busy = false; if (st.tab === 'places') return loadPlaces(); render(); });
  }

  // ---- rows: {label, note, right, go: params | function, max: amounts to choose, hot, info, off} -------------------------
  const amount = (id, max) => Math.max(1, Math.min(st.n[id] || max, max));
  function goodRow(verb, what, g, max, note, right) {
    const id = what + g.id, n = max > 0 ? amount(id, max) : 0;
    return { label: verb + ' ' + (n || '') + (n ? ' ' : '') + g.name, note, right: n ? right(n) : '', id, max, n, off: max < 1, go: { act: what, good: g.id, n } };
  }
  function dealRows(s) {
    const rows = [], p = s.place, goods = list(s.goods);
    if (s.stars > 0) rows.push({ label: 'Lose the police first', info: true });
    if (s.offer) {
      rows.push({ label: 'Sell ' + s.offer.n + ' ' + s.offer.name, right: money(s.offer.dollars), hot: true, go: { act: 'offer_yes' } });
      if (!s.offer.haggled) rows.push({ label: 'Ask for more', go: { act: 'offer_haggle' } });
      rows.push({ label: 'No deal', go: { act: 'offer_no' } });
      return rows;
    }
    if (p && p.closed) rows.push({ label: 'He does not deal with you now', info: true });
    else if (p && p.kind === 'supplier') {
      const room = s.carry - s.carried;
      for (const g of goods) {
        const max = Math.min(room, Math.floor(s.cash / Math.max(1, g.price)));
        rows.push(goodRow('Buy', 'buy', g, max, money(g.price) + ' each' + (room < 1 ? ', bag full' : max < 1 ? ', not enough cash' : ''), (n) => money(n * g.price)));
      }
    } else if (p && p.kind === 'dealer') {
      const has = goods.filter((g) => g.price && g.have > 0);
      if (has.length > 1) rows.push({ label: 'Sell everything', note: p.count + ' units', right: money(p.total), hot: true, go: { act: 'sell_all' } });
      for (const g of has) rows.push(goodRow('Sell', 'sell', g, g.have, money(g.price) + ' each', (n) => (n === g.have ? money(g.all) : 'about ' + money(n * g.price))));
      if (!has.length) for (const g of goods) if (g.price) rows.push({ label: g.name, note: 'You have none', right: money(g.price), info: true });
      if (!p.haggled && s.carried > 0) rows.push({ label: 'Haggle', note: 'He may pay more, or send you away', go: { act: 'haggle' } });
    } else if (p && p.kind === 'fence') {
      rows.push({ label: 'Sell jewellery', note: s.loot > 0 ? 'Worth ' + money(s.loot) : 'You have none', right: s.loot > 0 ? money(s.loot * p.rate / 100) : '', hot: true, off: s.loot < 1, go: { act: 'fence' } });
    } else if (p && p.kind === 'yard') rows.push(carRow(s));
    if (s.home && s.drugs) {
      const room = s.carry - s.carried;
      for (const g of goods) {
        if (g.have > 0) rows.push(goodRow('Put away', 'stash', g, g.have, 'You carry ' + g.have, () => ''));
        if (g.stash > 0) rows.push(goodRow('Take', 'unstash', g, Math.min(g.stash, room), g.stash + ' in the stash' + (room < 1 ? ', bag full' : ''), () => ''));
      }
      if (!rows.length) rows.push({ label: 'Nothing in the stash', info: true });
    }
    return rows;
  }
  function carRow(s) {
    if (!s.car) return { label: 'Bring a car from the street', info: true };
    const wait = left(s.cars_wait_s);
    return { label: s.car.dollars ? 'Sell ' + s.car.name : s.car.name, note: !s.car.dollars ? 'Not on his list' : wait > 0 ? 'Next car in ' + clock(wait) : 'Condition ' + s.car.condition + '%',
      right: s.car.dollars ? money(s.car.dollars) : '', hot: true, off: !s.car.dollars || wait > 0, go: { act: 'car' } };
  }
  function placeRows(s) {
    if (!st.places) return [{ label: 'One moment', info: true }];
    const rows = st.places.slice().sort((a, b) => (a.m || 0) - (b.m || 0)).map((p) => ({
      label: p.name, note: DOES[p.kind] + (p.m === undefined ? '' : ', ' + far(p.m)) + (p.on ? ', route set' : p.best ? ', pays best' : ''),
      right: p.hint, hot: p.best, go: { act: 'route', place: p.id },
    }));
    if (s.street && s.carried > 0 && !s.place) rows.unshift({ label: 'Offer to the person next to you', go: { act: 'ask' } });
    if (s.people && s.carried > 0) rows.unshift({ label: 'Sell to people', note: s.corner ? 'Some people in the street buy' : 'You leave people alone', right: s.corner ? 'On' : 'Off', go: { act: 'corner' } });
    if (s.fence) rows.push({ label: 'Jewellery robberies pay', note: s.jewels ? 'Sold at a pawn shop' : 'At once', right: s.jewels ? 'Goods' : 'Cash', go: { act: 'jewels' } });
    if (s.legal) rows.push({ label: 'Legal work', go: () => call('legal').catch((e) => { say(reason(e), true); render(); }) });
    return rows;
  }
  function carRows(s) {
    const rows = [];
    if (s.car) rows.push({ label: 'You drive: ' + s.car.name, info: true, right: s.car.dollars ? money(s.car.dollars) : 'Not wanted', hot: !!s.car.dollars });
    for (const c of list(s.cars)) rows.push({ label: c.name, info: true, right: c.done ? 'Delivered' : money(c.dollars), hot: !c.done });
    return rows;
  }
  const tabs = () => (st.only ? [] : (atDeal(st.s) ? [['deal', 'Deal']] : []).concat([['places', 'Places'], ['cars', 'Wanted cars']]));
  function rows() {
    if (!st.s) return [];
    return st.tab === 'deal' ? dealRows(st.s) : st.tab === 'cars' ? carRows(st.s) : placeRows(st.s);
  }
  const can = (r) => r && !r.info && !r.off;

  // ---- drawing ---------------------------------------------------------------------------------------------------------
  function heading(s) {
    if (st.tab === 'cars') return ['Sell them at a yard', 'New list in ' + clock(left(s.cars_next_s))];
    const bag = s.drugs ? 'Bag ' + s.carried + ' / ' + s.carry : '';
    return [bag, st.tab === 'places' || (s.place && s.place.kind !== 'yard') ? 'New prices in ' + clock(left(s.next_s)) : ''];
  }
  function render() {
    const s = st.s, all = rows();
    if (!can(all[st.sel])) st.sel = Math.max(0, all.findIndex(can));
    if (st.sel < st.first) st.first = st.sel;
    if (st.sel >= st.first + ROWS) st.first = st.sel - ROWS + 1;
    st.first = Math.max(0, Math.min(st.first, all.length - ROWS));
    const title = st.tab === 'deal' && s ? (s.offer ? 'A buyer' : s.place ? s.place.name : 'Home stash') : 'Street';
    const h = s ? heading(s) : ['', ''], t = tabs();
    app.innerHTML = `<div class="top"><b>${esc(title)}</b><span class="cash">${s ? money(s.cash) : ''}</span></div>
      ${t.length ? `<div class="tabs">${t.map(([id, name]) => `<div class="tab${st.tab === id ? ' on' : ''}" data-tab="${id}">${name}</div>`).join('')}</div>` : ''}
      ${h[0] || h[1] ? `<div class="head"><span>${esc(h[0])}</span><span>${esc(h[1])}</span></div>` : ''}
      <div class="rows">${all.slice(st.first, st.first + ROWS).map((r, k) => {
        const i = k + st.first, on = i === st.sel && can(r), pick = on && r.max > 1;
        return `<div class="row${on ? ' sel' : ''}${r.info ? ' info' : ''}${r.off ? ' off' : ''}${r.hot ? ' hot' : ''}" data-row="${i}"><div class="line"><span>${esc(r.label)}</span><em>${pick ? '&#9664; ' : ''}${esc(r.right)}${pick ? ' &#9654;' : ''}</em></div>${r.note ? `<small>${esc(r.note)}</small>` : ''}</div>`;
      }).join('')}</div>
      ${all.length > ROWS ? `<div class="pages">${st.sel + 1} / ${all.length}</div>` : ''}
      <div class="msg${st.bad ? ' bad' : ''}">${esc(st.msg)}</div>`;
  }

  // ---- keys and clicks -------------------------------------------------------------------------------------------------
  function setTab(id) {
    st.tab = id; st.sel = 0; st.first = 0; say('');
    render();
    load();
    if (id === 'places') loadPlaces();
  }
  function move(by) {  // past either end it goes on at the other
    const all = rows();
    for (let k = 1; k <= all.length; k++) {
      const i = (st.sel + by * k + all.length * k) % all.length;
      if (can(all[i])) { st.sel = i; break; }
    }
    render();
  }
  function change(by) {
    const r = rows()[st.sel];
    if (!can(r) || !(r.max > 1)) return;
    const next = r.n + by;
    st.n[r.id] = next < 1 ? (r.n === 1 ? r.max : 1) : next > r.max ? (r.n === r.max ? 1 : r.max) : next;
    render();
  }
  function go() {
    const r = rows()[st.sel];
    if (!can(r) || st.busy) return;
    if (typeof r.go === 'function') r.go(); else act(r.go);
  }
  // The panel of one deal was opened with E: E closes it. Not the press that opened it, still held.
  function again(e) {
    const t = Date.now(), held = e.repeat || t - st.e < 300;
    st.e = t;
    if (st.only && !held) close();
  }
  document.addEventListener('keydown', (e) => {
    const k = e.key, t = tabs();
    if (k === 'e' || k === 'E') again(e);
    else if (k === 'Tab') { if (t.length) setTab(t[(t.findIndex((x) => x[0] === st.tab) + (e.shiftKey ? t.length - 1 : 1)) % t.length][0]); }
    else if (k === 'ArrowDown') move(1);
    else if (k === 'ArrowUp') move(-1);
    else if (k === 'ArrowRight') change(1);
    else if (k === 'ArrowLeft') change(-1);
    else if (k === 'PageDown') change(10);
    else if (k === 'PageUp') change(-10);
    else if (k === 'Enter' || k === ' ') go();
    else return;
    e.preventDefault();
  });
  app.addEventListener('click', (e) => {
    const t = e.target.closest('[data-tab],[data-row]');
    if (!t) return;
    if (t.dataset.tab) return setTab(t.dataset.tab);
    const i = +t.dataset.row;
    if (can(rows()[i])) { st.sel = i; go(); }
  });
  function open() {
    st.shown = true; st.polled = st.e = Date.now(); st.places = null; st.n = {}; st.sel = 0; st.first = 0; say('');
    load(true).then(() => { if (st.tab === 'places') return loadPlaces(); });
  }
  window.addEventListener('focus', open);
  window.addEventListener('blur', () => { st.shown = false; });
  // While it is shown the clocks run, and prices, cars and the person in front of the player stay fresh.
  setInterval(() => {
    if (!st.shown || !st.s || st.busy) return;
    const s = st.s;
    if (Date.now() - st.polled >= POLL_MS || left(s.next_s) < 1 || left(s.cars_next_s) < 1 && s.cars_next_s) {
      st.polled = Date.now();
      load();
      if (st.tab === 'places') loadPlaces();
    } else render();
  }, 1000);

  render();
  open();
  app.focus();
})();
