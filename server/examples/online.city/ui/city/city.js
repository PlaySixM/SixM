// SixM Online city page. It opens on what the player can do where they are, then one row per section (homes, businesses,
// jobs, today's goals, the bank), each one step away. It only draws what online.city answers (rows with their actions) and
// sends back what was chosen; the server decides everything.
// Keys: up / down rows, left / right the row's actions, Enter (A) does it, Space or Backspace one step back (X; the Back row
// does the same), Page Up / Page Down turn pages (LT / RT; the More row does the same), Esc closes (B, the game's UI host).
// In an amount: left / right a digit, up / down change it, Page Up the most, Page Down the least, or type it.
(function () {
  'use strict';
  const app = document.getElementById('app');
  const TITLES = { here: 'City', homes: 'Homes', business: 'Businesses', jobs: 'Jobs', goals: 'Today', bank: 'Bank' };
  const esc = (s) => String(s == null ? '' : s).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  const money = (n) => '$' + Math.floor(n || 0).toString().replace(/\B(?=(\d{3})+(?!\d))/g, ',');
  // box: {kind: 'ask' | 'input', act: what to send again, title, text, ok, sel (0 back, 1 yes), amount} or, for an input,
  // {min, max, value, pos (digit from the right), fresh (nothing typed yet)}.
  const st = { tab: 'here', sub: '', page: 1, view: null, sel: 0, act: 0, box: null, busy: false, msg: '', bad: false };

  // ---- the server -----------------------------------------------------------------------------------------------------
  function call(method, params) {
    if (!window.msix || !msix.request) return Promise.reject({ message: 'The game is not connected' });
    return msix.request('online.city.' + method, params || {});
  }
  function say(text, bad) { st.msg = String(text || '').replace(/~[a-z]~/g, ''); st.bad = !!bad; }
  function failed(e) { say(((e && (e.message || e.code)) || 'Something went wrong').replace(/^[a-z_]+: /, ''), true); }
  let asked = 0;
  function load() {
    const token = ++asked;
    const q = { tab: st.tab, page: st.page };
    if (st.sub) q.sub = st.sub;
    return call('view', q).then((v) => {
      if (token !== asked) return;
      const row = rows()[st.sel];
      st.view = v || {};
      st.list = listed(st.view);
      st.page = st.view.page || 1;
      const same = row ? rows().findIndex((r) => r.id === row.id) : -1;  // the list may have moved under the player
      st.sel = Math.max(0, same >= 0 ? same : Math.min(st.sel, rows().length - 1));
      if (rows()[st.sel] && rows()[st.sel].info) step(1);
      st.act = Math.min(st.act, Math.max(0, acts().length - 1));
      render();
    }).catch((e) => { if (token === asked) { st.view = { rows: [] }; st.list = listed(st.view); failed(e); render(); } });
  }
  function run(q) {
    if (st.busy) return;
    st.busy = true;
    say('');
    render();
    call('act', q).then((r) => {
      st.busy = false;
      r = r || {};
      if (r.ask) st.box = { kind: 'ask', act: q, title: r.ask.title, text: r.ask.text, ok: r.ask.ok, amount: r.ask.amount, sel: 0 };
      else if (r.input) {
        st.box = { kind: 'input', act: q, title: r.input.title, text: r.input.text, min: r.input.min, max: r.input.max, value: r.input.value, fresh: true };
        st.box.pos = String(st.box.value).length - 1;
      } else {
        if (r.text) say(r.text);
        if (r.go) { st.tab = q.tab; st.sub = r.go.sub || ''; st.page = 1; st.sel = 0; st.act = 0; }
        if (r.close && msix.ui && msix.ui.close) { msix.ui.close().catch(() => {}); return render(); }
        load();
      }
      render();
    }).catch((e) => { st.busy = false; failed(e); render(); load(); });
  }

  // ---- what is chosen ---------------------------------------------------------------------------------------------------
  // The server's rows (an empty list arrives as {}, an empty Lua table), then More (another page of them) and Back.
  function listed(v) {
    const list = Array.isArray(v.rows) ? v.rows.slice() : [];
    if (v.pages > 1) list.push({ id: '#more', title: 'More', right: (v.page || 1) + ' / ' + v.pages, acts: [{ more: 1 }] });
    if (st.tab !== 'here') list.push({ id: '#back', title: 'Back', acts: [{ back: 1 }] });
    return list;
  }
  function rows() { return st.view ? st.list || [] : []; }
  // The next row that can be chosen; past the last one the first.
  function step(by) {
    const list = rows(), from = st.sel;
    for (let i = 1; i <= list.length; i++) {
      const n = (((from + by * i) % list.length) + list.length) % list.length;
      if (!list[n].info) { st.sel = n; st.act = 0; return; }
    }
  }
  function acts() { const r = rows()[st.sel]; return r && Array.isArray(r.acts) ? r.acts : []; }
  function go() {
    const r = rows()[st.sel], a = acts()[st.act];
    if (!a || st.busy) return;
    if (a.back) return back();
    if (a.more) return turn(st.page < st.view.pages ? 1 : 1 - st.page);
    if (a.open) return setTab(a.open);
    if (a.go) return open(a.go);
    run({ tab: a.tab || st.tab, action: a.a, id: String(a.id === undefined ? r.id : a.id) });
  }
  function open(sub) { st.sub = sub; st.list = []; st.page = 1; st.sel = 0; st.act = 0; st.view = null; say(''); render(); load(); }
  function setTab(id) { st.tab = id; st.box = null; open(''); }
  function turn(by) {
    const v = st.view || {};
    const next = st.page + by;
    if (next < 1 || next > (v.pages || 1)) return;
    st.page = next; st.sel = 0; st.act = 0;
    load();
  }
  function back() {
    if (st.box) { st.box = null; return render(); }
    if (st.sub) open('');
    else if (st.tab !== 'here') setTab('here');
  }
  function answer() {
    const b = st.box;
    if (b.kind === 'input') { st.box = null; return run({ tab: b.act.tab, action: b.act.action, id: b.act.id, amount: b.value }); }
    st.box = null;
    if (b.sel !== 1) return render();
    run({ tab: b.act.tab, action: b.act.action, id: b.act.id, amount: b.amount, sure: true });
  }
  const clamp = (b, n) => Math.max(b.min, Math.min(b.max, n));
  function boxKey(k) {
    const b = st.box;
    if (k === 'Enter') { answer(); return true; }
    if (b.kind === 'ask') {
      if (k === 'ArrowLeft' || k === 'ArrowRight') b.sel = 1 - b.sel; else return false;
    } else if (k === 'ArrowUp') b.value = clamp(b, b.value + Math.pow(10, b.pos));
    else if (k === 'ArrowDown') b.value = clamp(b, b.value - Math.pow(10, b.pos));
    else if (k === 'ArrowLeft') b.pos = Math.min(String(b.max).length - 1, b.pos + 1);
    else if (k === 'ArrowRight') b.pos = Math.max(0, b.pos - 1);
    else if (k === 'PageUp') b.value = b.max;
    else if (k === 'PageDown') b.value = b.min;
    else if (/^[0-9]$/.test(k)) { b.value = Math.min(b.max, (b.fresh ? 0 : b.value) * 10 + Number(k)); b.fresh = false; b.pos = 0; }
    else if (k === 'Backspace' && !b.fresh && b.value > 0) b.value = Math.floor(b.value / 10);
    else return false;
    render();
    return true;
  }

  // ---- drawing ------------------------------------------------------------------------------------------------------------
  function digits(b) {
    const s = String(b.value).padStart(b.pos + 1, '0');
    let out = '<s>$</s>';
    for (let i = 0; i < s.length; i++) {
      const pos = s.length - 1 - i;
      out += `<u class="${pos === b.pos ? 'on' : ''}" data-digit="${pos}">${s[i]}</u>${pos && pos % 3 === 0 ? '<s>,</s>' : ''}`;
    }
    return out;
  }
  function body() {
    const b = st.box;
    if (b) {
      const buttons = b.kind === 'ask' ? [['Back', b.sel === 0], [b.ok || 'Yes', b.sel === 1]] : [['Next', true]];
      return `<div class="box"><h2>${esc(b.title)}</h2><p>${esc(b.text)}</p>${b.kind === 'input' ? `<div class="digits">${digits(b)}</div>` : ''}
        <div class="acts">${buttons.map(([t, on], i) => `<div class="act${on ? ' on' : ''}" data-box="${i}">${esc(t)}</div>`).join('')}</div></div>`;
    }
    if (!st.view) return '';
    const here = st.tab === 'here' ? st.view.here || 0 : 0;
    const none = Array.isArray(st.view.rows) && st.view.rows.length ? '' : `<div class="empty">${esc(st.view.empty || '')}</div>`;
    return none + '<div class="rows">' + rows().map((r, i) => {
      const on = i === st.sel, list = Array.isArray(r.acts) ? r.acts : [];
      const chips = on && (list.length > 1 || (list[0] && list[0].a)) ? `<div class="acts">${list.map((a, n) => `<div class="act${n === st.act ? ' on' : ''}" data-act="${n}">${esc(a.label)}</div>`).join('')}</div>` : '';
      return `<div class="row${on ? ' sel' : ''}${r.hot ? ' hot' : ''}${r.info ? ' info' : ''}${here && i === here ? ' next' : ''}" data-row="${i}"><div class="line"><span>${esc(r.title)}</span><em>${esc(r.right)}</em></div>${r.text ? `<small>${esc(r.text)}</small>` : ''}${chips}</div>`;
    }).join('') + '</div>';
  }
  function render() {
    const v = st.view || {};
    app.innerHTML = `<div class="top"><b>${esc(v.title || TITLES[st.tab])}</b><span class="cash">${v.cash === undefined ? '' : money(v.cash)}</span></div>
      ${body()}<div class="msg${st.bad ? ' bad' : ''}">${esc(st.msg)}</div>`;
    const sel = app.querySelector && app.querySelector('.sel');
    if (sel) sel.scrollIntoView({ block: 'nearest' });  // a list longer than the menu follows the chosen row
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
  // Opened with E at a counter or a cash machine: E closes it. Not the press that opened it, still held.
  let quick = false, lastE = 0;
  function again(e) {
    const t = Date.now(), still = e.repeat || t - lastE < 300;
    lastE = t;
    if (quick && !still && !st.box && window.msix && msix.ui && msix.ui.close) msix.ui.close().catch(() => {});
  }
  document.addEventListener('keydown', (e) => {
    page.className = 'keys';
    const k = e.key;
    if (held(e)) return e.preventDefault();
    if (k === 'e' || k === 'E') { again(e); return e.preventDefault(); }
    if (st.box && boxKey(k)) { /* done */ }
    else if (k === ' ' || k === 'Backspace') back();
    else if (st.box) return;
    else if (k === 'ArrowDown' || k === 'ArrowUp') {
      step(k === 'ArrowDown' ? 1 : -1);
      render();
    } else if (k === 'ArrowRight' || k === 'ArrowLeft') {
      const n = st.act + (k === 'ArrowRight' ? 1 : -1);
      if (n >= 0 && n < acts().length) { st.act = n; render(); }
    } else if (k === 'PageDown') turn(1);
    else if (k === 'PageUp') turn(-1);
    else if (k === 'Enter') go();
    else return;
    e.preventDefault();
  });
  app.addEventListener('click', (e) => {
    const t = e.target.closest('[data-act],[data-row],[data-box],[data-digit]');
    if (!t) return;
    const d = t.dataset;
    if (d.digit) { st.box.pos = +d.digit; render(); }
    else if (d.box) { st.box.sel = +d.box; answer(); }
    else if (d.act) { st.act = +d.act; go(); }
    else if (d.row && !(rows()[+d.row] || { info: 1 }).info) {
      const again = +d.row === st.sel, one = (rows()[+d.row].acts || []).length === 1;
      if (!again) { st.sel = +d.row; st.act = 0; render(); }
      if (one && !rows()[st.sel].acts[0].a) go();  // a row that only leads somewhere
    }
  });
  // Shown (again): the section a place or /city named, else what is here now.
  function shown() {
    st.box = null; say(''); quick = false; lastE = Date.now();
    call('start').then((r) => { quick = !!(r && r.tab); setTab((r && r.tab) || 'here'); }).catch(() => setTab('here'));
  }
  window.addEventListener('focus', shown);
  render();
  shown();
  app.focus();
})();
