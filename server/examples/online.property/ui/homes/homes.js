// SixM Homes: the homes the city sells and yours, one home's page, and where you start. Everything it shows comes from
// online.property (msix.request "online.property.*"); every purchase and sale is decided by the server. Opened at a
// home's door it starts on that home. The look is menu.css, the same as the City and Street pages.
// Keys: up / down rows, Enter (A) does it, Space or Backspace one step back (X; the Back row does the same), Page Up / Page
// Down turn pages (LT / RT; the More row does the same), Esc closes (B, the game's UI host).
(function () {
  'use strict';
  const app = document.getElementById('app');
  const esc = (s) => String(s == null ? '' : s).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  const money = (n) => '$' + Math.floor(n || 0).toString().replace(/\B(?=(\d{3})+(?!\d))/g, ',');
  const plain = (s) => String(s || '').replace(/~[a-z]~/g, '');
  // view: list (homes for sale), mine, home (one home's page), start (where you start). from: the list a home was opened from.
  const st = { view: 'list', from: 'list', page: 1, pages: 1, items: null, sel: 0, home: null, settings: null, overview: null, box: null, busy: false, msg: '', bad: false };

  // ---- the server -----------------------------------------------------------------------------------------------------
  function call(method, params) {
    if (!window.msix || !msix.request) return Promise.reject({ message: 'The game is not connected' });
    return msix.request('online.property.' + method, params || {});
  }
  function say(text, bad) { st.msg = plain(text); st.bad = !!bad; }
  function failed(e) { say(((e && (e.message || e.code)) || 'Something went wrong').replace(/^[a-z_]+: /, ''), true); }
  let asked = 0;  // the newest request for a view: an answer to an older one is dropped
  function get(method, params, take) {
    const token = ++asked;
    return call(method, params).then((r) => { if (token === asked) { take(r || {}); keep(); render(); } })
      .catch((e) => { if (token === asked) { st.items = st.items || []; failed(e); render(); } });
  }
  function overview() { return call('overview').then((o) => { st.overview = o || {}; render(); return st.overview; }).catch(() => ({})); }
  function list(view, page) {
    if (st.view !== view || st.page !== page) { st.items = null; st.sel = 0; }
    st.view = view; st.page = page; st.home = null;
    render();
    return get(view === 'mine' ? 'mine' : 'listings', view === 'mine' ? { page } : { page, sort: 'price_up', show: 'all' }, (r) => {
      st.items = Array.isArray(r.items) ? r.items : []; st.page = r.page || 1; st.pages = r.pages || 1;
    });
  }
  function home(id) {
    if (st.view !== 'home') { st.from = st.view === 'mine' ? 'mine' : 'list'; st.back = st.sel; }
    st.view = 'home'; st.home = null; st.sel = 0;
    render();
    return get('detail', { id }, (d) => { st.home = d; });
  }
  function start() {
    st.view = 'start'; st.settings = null; st.sel = 0;
    render();
    return get('settings', {}, (s) => { st.settings = s; });
  }
  function run(kind, params, take) {
    if (st.busy) return;
    st.busy = true;
    say('');
    render();
    call(kind, params).then((r) => {
      st.busy = false;
      take(r || {});
      if (r && r.text) say(r.text);
      keep();
      render();
      overview();
    }).catch((e) => { st.busy = false; failed(e); render(); });
  }

  // ---- rows: {title, text?, right?, hot?, off?, does} ----------------------------------------------------------------------
  function rows() {
    if (st.view === 'start') {
      const s = st.settings || {}, set = (params) => () => run('settings', params, (r) => { st.settings = r; });
      const out = st.settings ? [
        { title: 'Start at the marina', on: !s.spawn_at_home, does: set({ spawn_at_home: false }) },
        { title: 'Start at your door', text: s.home || '', on: s.spawn_at_home && !s.spawn_inside, off: !s.home, does: set(s.spawn_inside ? { spawn_inside: false } : { spawn_at_home: true }) },
        { title: 'Start inside', text: s.inside_available ? s.home : '', on: !!s.spawn_inside, off: !s.inside_available, does: set({ spawn_inside: true }) },
      ].map((r) => ({ title: r.title, text: r.text, right: r.on ? 'Chosen' : '', hot: r.on, off: r.off, does: r.on ? null : r.does })) : [];
      if (st.settings) out.push({ title: 'Home notices', right: s.toasts ? 'On' : 'Off', does: set({ toasts: !s.toasts }) });
      return out.concat({ title: 'Back', does: back });
    }
    if (st.view === 'home') {
      const d = st.home, a = (d && d.actions) || {}, out = [];
      if (d) {
        const go = (kind) => () => run(kind, { id: d.id }, (r) => { if (r.id) st.home = r; });
        if (a.buy) out.push({ title: 'Buy', right: money(d.price), does: () => ask('Buy ' + d.name, pays(d.price), 'Buy', go('buy')) });
        if (a.move_in) out.push({ title: 'Move in', right: 'Free', does: go('pin') });
        if (a.pin) out.push({ title: 'Make it your home', does: go('pin') });
        if (a.route) out.push({ title: 'Route', does: () => run('route', { id: d.id }, () => { if (msix.ui && msix.ui.close) msix.ui.close().catch(() => {}); }) });
        if (a.sell) out.push({ title: 'Sell to the city', right: money(a.sell_price), does: () => ask('Sell ' + d.name, 'You get ' + money(a.sell_price) + ' in cash.' + (d.current ? ' You move to a free hotel suite.' : ''), 'Sell', go('sell')) });
      }
      return out.concat({ title: 'Back', does: back });
    }
    const out = (st.items || []).map((h) => ({ id: h.id, title: h.name, text: h.type + ', ' + h.area, right: h.price_text || money(h.price), hot: h.current || h.state === 'owned', does: () => home(h.id) }));
    if (st.items && st.pages > 1) out.push({ title: 'More', right: st.page + ' / ' + st.pages, does: () => list(st.view, st.page < st.pages ? st.page + 1 : 1) });
    if (st.view === 'mine') return out.concat({ title: 'Back', does: back });
    const o = st.overview;
    return out.concat({ title: 'Your homes', next: true, right: o ? String(o.homes) : '', does: () => list('mine', 1) }, { title: 'Where you start', does: start });
  }
  function pays(price) {
    const o = st.overview || {};
    return money(price) + (o.cash_only === false ? ' from your cash, then your bank.' : ' from your cash.');
  }
  function ask(title, text, ok, does) { st.box = { title, text, ok, does, sel: 0 }; render(); }
  function keep() { st.sel = Math.max(0, Math.min(st.sel, rows().length - 1)); }
  function step(by) {
    const list = rows();
    for (let i = 1; i <= list.length; i++) {
      const n = (((st.sel + by * i) % list.length) + list.length) % list.length;
      if (!list[n].off) { st.sel = n; return; }
    }
  }
  function go() { const r = rows()[st.sel]; if (r && r.does && !r.off && !st.busy) r.does(); }
  function answer() { const b = st.box; st.box = null; if (b.sel === 1) b.does(); else render(); }
  function back() {
    if (st.box) { st.box = null; return render(); }
    if (st.busy) return;
    say('');
    if (st.view === 'home') { const sel = st.back || 0; list(st.from, st.page).then(() => { st.sel = sel; keep(); render(); }); }
    else if (st.view !== 'list') list('list', 1);
  }

  // ---- drawing ------------------------------------------------------------------------------------------------------------
  function status(d) {
    if (d.current) return 'Your home';
    return { owned: 'Owned', free: 'Free', closed: 'Not open yet', for_sale: 'For sale' }[d.state] || '';
  }
  function body() {
    const b = st.box;
    if (b) {
      return `<div class="box"><h2>${esc(b.title)}</h2><p>${esc(b.text)}</p><div class="acts">${['Back', b.ok].map((t, i) =>
        `<div class="act${b.sel === i ? ' on' : ''}" data-box="${i}">${esc(t)}</div>`).join('')}</div></div>`;
    }
    const d = st.view === 'home' && st.home;
    // What it has, in one line each; the price is on the Buy row.
    const facts = d ? (d.stats || []).filter((s) => ['Type', 'Inside', 'Garage', 'You paid'].includes(s.label)) : [];
    return (d ? `<div class="head"><span>${esc(d.area)}</span><span>${esc(status(d))}</span></div>
      <div class="facts">${facts.map((s) => `<span>${esc(s.label)}</span><b>${esc(s.value)}</b>`).join('')}</div>` : '')
      + (st.view === 'mine' && st.items && !st.items.length ? '<div class="empty">You own no home yet.</div>' : '')
      + '<div class="rows">' + rows().map((r, i) => {
        const on = i === st.sel;
        return `<div class="row${on ? ' sel' : ''}${r.hot ? ' hot' : ''}${r.off ? ' off' : ''}${r.next ? ' next' : ''}" data-row="${i}"><div class="line"><span>${esc(r.title)}</span><em>${esc(r.right)}</em></div>${on && r.text ? `<small>${esc(r.text)}</small>` : ''}</div>`;
      }).join('') + '</div>';
  }
  function render() {
    const title = st.view === 'home' ? (st.home ? st.home.name : 'Homes') : { list: 'Homes', mine: 'Your homes', start: 'Where you start' }[st.view];
    app.innerHTML = `<div class="top"><b>${esc(title)}</b><span class="cash">${st.overview && st.overview.cash !== undefined ? money(st.overview.cash) : ''}</span></div>
      ${body()}<div class="msg${st.bad ? ' bad' : ''}">${esc(st.msg)}</div>`;
    const sel = app.querySelector && app.querySelector('.sel');
    if (sel) sel.scrollIntoView({ block: 'nearest' });
  }

  // ---- keys and clicks --------------------------------------------------------------------------------------------------------
  // One press, one answer: a held Enter (or A) also reaches the page as repeats, and the next one would open what was just done.
  let enter = 0;  // when Enter last came while it was held, 0 once it is let go
  function held(e) {
    if (e.key !== 'Enter') return false;
    const t = Date.now(), was = e.repeat || (enter && t - enter < 1000);
    enter = t;
    return !!was;
  }
  document.addEventListener('keyup', (e) => { if (e.key === 'Enter') enter = 0; });
  // The mouse pointer shows once the mouse is moved, and goes again with the next key.
  const page = document.documentElement;
  let mouse = '';
  page.className = 'keys';
  document.addEventListener('mousemove', (e) => {
    const at = e.clientX + ',' + e.clientY;
    if (mouse && at !== mouse) page.className = '';  // the first one only says where it is
    mouse = at;
  });
  document.addEventListener('keydown', (e) => {
    page.className = 'keys';
    const k = e.key;
    if (held(e)) return e.preventDefault();
    if (k === ' ' || k === 'Backspace') back();
    else if (st.box) {
      if (k === 'ArrowLeft' || k === 'ArrowRight') { st.box.sel = 1 - st.box.sel; render(); }
      else if (k === 'Enter') answer();
      else return;
    } else if (k === 'ArrowDown' || k === 'ArrowUp') { step(k === 'ArrowDown' ? 1 : -1); render(); }
    else if (k === 'Enter') go();
    else if (k === 'PageDown' || k === 'PageUp') {
      const page = st.page + (k === 'PageDown' ? 1 : -1);
      if ((st.view === 'list' || st.view === 'mine') && page >= 1 && page <= st.pages) list(st.view, page);
    } else return;
    e.preventDefault();
  });
  app.addEventListener('click', (e) => {
    const t = e.target.closest('[data-row],[data-box]');
    if (!t) return;
    if (t.dataset.box) { st.box.sel = +t.dataset.box; return answer(); }
    const r = rows()[+t.dataset.row];
    if (r && !r.off) { st.sel = +t.dataset.row; render(); go(); }
  });
  // The server's word on cash after a purchase, a sale or a payout.
  if (window.msix && msix.on) msix.on('online.property.changed', (e) => { if (st.overview && e) { st.overview.cash = e.cash; render(); } });
  // Shown (again): at a home's door that home, else the homes for sale.
  function shown() {
    st.box = null; say('');
    overview().then((o) => { if (o.at) { st.from = 'list'; st.view = 'list'; st.page = 1; home(o.at); } else list('list', 1); });
  }
  window.addEventListener('focus', shown);
  render();
  shown();
  app.focus();
})();
