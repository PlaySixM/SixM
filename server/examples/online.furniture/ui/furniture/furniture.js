// SixM Furnish: the furniture editor inside your home. The server (online.furniture.*) owns the pieces, the limits and the
// prices; the game client answers the two local methods (pointer, close) and draws the camera, the preview and the hover.
// The page is transparent and has all input while open, so it forwards the world input to the game through "pointer":
// at most every 33 ms while something changes and at least every 150 ms as a heartbeat.
(function () {
  'use strict';
  const NS = 'online.furniture.';
  const app = document.getElementById('app');

  // ---- icons (SixM's own, drawn on a 24 grid) ----------------------------------------------------------------------------
  const I = {
    check: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="3"><path d="m4 12.5 5 5L20 6.5"/></svg>',
    cross: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="3"><path d="M5 5l14 14M19 5 5 19"/></svg>',
    spin: '<svg class="spin" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="3"><path d="M12 3a9 9 0 1 1-9 9"/></svg>',
    prev: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="3.2"><path d="M15 5 8 12l7 7"/></svg>',
    next: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="3.2"><path d="m9 5 7 7-7 7"/></svg>',
    search: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.8"><circle cx="10.5" cy="10.5" r="6.5"/><path d="m15.5 15.5 5 5"/></svg>',
    warn: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.8"><path d="M12 3 2 21h20z"/><path d="M12 10v5M12 17.5v.5"/></svg>',
  };
  const CATS = [['all', 'All'], ['seating', 'Seating'], ['tables', 'Tables'], ['beds', 'Beds'], ['storage', 'Storage'],
    ['lighting', 'Lighting'], ['decor', 'Decor'], ['art', 'Art'], ['appliances', 'Appliances']].map(([id, label]) => ({ id, label }));
  const ICONS = { seating: 1, tables: 1, beds: 1, storage: 1, lighting: 1, decor: 1, art: 1, appliances: 1 };
  const ERR = {
    not_inside: () => 'Go inside your home to furnish it',
    limit: () => 'Your home holds ' + st.max + ' pieces. Remove one to add another',
    outside: () => 'Place it inside your home',
    insufficient_funds: () => 'Not enough cash for that piece',
    too_fast: () => 'Slow down a little',
    invalid: () => 'That did not work',
    not_found: () => 'That piece is not there any more',
    failed: () => 'That change was not saved. Try again',
  };
  // Errors that mean the server refused a change on purpose; anything else means a change may not have been saved.
  const REFUSED = { not_inside: 1, limit: 1, outside: 1, insufficient_funds: 1, too_fast: 1, invalid: 1, not_found: 1 };
  const REQUEST_MS = 8000, GAME_MS = 5000;
  const esc = (s) => String(s == null ? '' : s).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  const plain = (s) => String(s || '').replace(/~[a-zA-Z]~/g, '');
  const icon = (cat) => 'img/' + (ICONS[cat] ? cat : 'decor') + '.svg';
  const clamp01 = (v) => Math.min(1, Math.max(0, v));

  const st = {
    home: null, blocked: null, ready: false, sessionSeq: 0,
    rev: 0, count: 0, max: 80, canUndo: false, canRedo: false, prices: false, cashText: '', categories: CATS,
    mode: 'browse', // browse | place | drag
    shelf: false, tab: 'add', category: 'all', search: '',
    cat: { items: [], page: 1, pages: 1, total: 0, loading: false, loaded: false }, catSeq: 0,
    mine: { items: [], page: 1, pages: 1, total: 0, loading: false, loaded: false }, mineSeq: 0,
    vsel: {},          // catalogue piece id -> chosen variant (0-based)
    hoverCard: -1,     // card under the mouse
    shelfSel: -1,      // card picked with the keyboard or last previewed
    selected: 0,       // the placed piece that is selected (0 none)
    pieces: {},        // placed piece id -> {id, piece, label, category, variant, variants}
    placing: null,     // {item, v, rz}
    placeBusy: false, finishing: false,
    pending: 0, saveFail: false, saved: false,
    status: { live: false, preview: 'none', valid: false, why: '', hover: 0 },
    toast: null,
  };
  const inp = {
    x: 0.5, y: 0.5, over: false, right: false, lookX: 0, lookY: 0, keys: new Set(), shift: false, lift: 0,
    press: null, dragId: 0, dirty: true, lastSend: 0, inflight: false, inflightAt: 0, token: 0, modelSince: 0, lastX: null, lastY: null,
    missingSince: 0, disconnected: false,
  };

  // ---- talking to the server and the game -------------------------------------------------------------------------------
  async function call(method, params) {
    if (!window.msix || !msix.request) throw { code: 'unavailable', message: 'The game is not connected' };
    const request = msix.request(NS + method, params || {});
    if (method === 'pointer') return request; // The heartbeat has its own one-second deadline.
    let timer;
    try {
      return await Promise.race([request, new Promise((_, reject) => {
        timer = setTimeout(() => reject({ code: 'timeout', message: 'No reply. Check your connection.' }), REQUEST_MS);
      })]);
    } finally { clearTimeout(timer); }
  }
  function reason(e) {
    const code = e && e.code;
    const m = e && e.message;
    if (m && m !== code) return plain(m).replace(/^[a-z_]+: /, '');
    return ERR[code] ? ERR[code]() : 'Something went wrong';
  }
  function apply(r) {
    if (!r || (r.rev != null && r.rev < st.rev)) return;
    if (r.rev != null) st.rev = r.rev;
    if (r.count != null) st.count = r.count;
    if (r.max != null) st.max = r.max;
    if (r.can_undo != null) st.canUndo = !!r.can_undo;
    if (r.can_redo != null) st.canRedo = !!r.can_redo;
    if (r.cash_text != null) st.cashText = r.cash_text;
  }
  // A call that changes the home: counts towards "Saving...".
  async function change(method, params) {
    if (!st.ready || st.pending || st.finishing || st.saveFail) throw { message: 'Check the save status first' };
    st.sessionSeq++; // A late focus refresh must not replace an acknowledged edit.
    st.pending++;
    renderTop();
    try {
      const r = await call(method, params);
      if (!r || !Number.isInteger(r.rev) || (method === 'place' && !(r.id > 0))) throw { message: 'No save confirmation' };
      st.saved = true;
      apply(r);
      return r;
    } catch (e) {
      st.saved = false;
      if (!e || !REFUSED[e.code]) {
        // A timeout may happen after a paid piece was persisted. Re-read,
        // never replay the write or invite a second purchase automatically.
        st.saveFail = true;
        block('Save unconfirmed', 'Reload the room to check your pieces before editing again.');
      }
      throw e;
    } finally { st.pending--; renderTop(); }
  }
  function cachePiece(p) { if (p && p.id) st.pieces[p.id] = p; }
  async function findPiece(id) {
    if (!id) return null;
    if (st.pieces[id]) return st.pieces[id];
    try { cachePiece(await call('piece', { id })); } catch (e) { return null; }
    return st.pieces[id] || null;
  }

  let toastTimer = 0;
  function toast(text, bad) {
    st.toast = { text: plain(text), bad: !!bad };
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => { st.toast = null; renderToast(); }, 4200);
    renderToast();
  }
  const fail = (e) => toast(reason(e), true);

  // ---- loading ------------------------------------------------------------------------------------------------------
  function block(title, message) {
    st.blocked = { title, message };
    st.ready = false; st.shelf = false; st.mode = 'browse'; st.placing = null;
    inp.token++; inp.inflight = false; inp.disconnected = false;
    inp.keys.clear(); inp.press = null; inp.dragId = 0; inp.right = false; inp.shift = false;
    renderAll();
  }
  function loadSession() {
    if (st.pending || st.finishing) return;
    const seq = ++st.sessionSeq;
    return call('session', {}).then((s) => {
      if (seq !== st.sessionSeq || st.pending || st.finishing) return;
      if (!s || !s.home || !s.home.id || !Number.isInteger(s.rev)) throw { message: 'Room unavailable' };
      if (!st.ready || !st.home || st.home.id !== s.home.id || st.rev !== s.rev) {
        st.mineSeq++; st.mine.loaded = false; st.mine.loading = false; st.mine.items = [];
        st.pieces = {}; st.selected = 0; st.saved = false; st.rev = 0;
        st.mode = 'browse'; st.placing = null;
      }
      if (!st.ready) {
        inp.missingSince = performance.now(); inp.disconnected = false;
        st.status = { live: false, preview: 'none', valid: false, hover: 0 };
        inp.token++; inp.inflight = false; dirty();
      }
      st.saveFail = false;
      st.blocked = null; st.ready = true;
      st.home = s.home || null; st.prices = !!s.prices; st.cashText = s.cash_text || '';
      if (Array.isArray(s.categories) && s.categories.length) st.categories = s.categories;
      apply(s);
      renderAll();
      if (st.shelf && st.tab === 'mine' && !st.mine.loaded) loadMine(1);
    }).catch((e) => {
      if (seq !== st.sessionSeq || st.pending || st.finishing) return;
      block(e && e.code === 'not_inside' ? 'Not inside' : 'Cannot open editor', reason(e));
    });
  }
  function pageItems(r, message) {
    if (Array.isArray(r.items)) return r.items;
    // An empty Lua table may arrive as {}. Never hide a missing nonempty page.
    if (r.total === 0 && (r.count == null || r.count === 0) &&
        (r.items == null || (typeof r.items === 'object' && !Object.keys(r.items).length))) return [];
    throw { message };
  }
  function loadCat(page) {
    const seq = ++st.catSeq;
    st.cat = { ...st.cat, items: [], loading: true, loaded: false, page: page || 1, error: false };
    st.shelfSel = st.hoverCard = -1;
    renderCards();
    return call('catalogue', { category: st.category, search: st.search, page: page || 1 }).then((r) => {
      if (seq !== st.catSeq) return;
      const items = pageItems(r, 'Catalogue unavailable');
      st.cat = { items, page: r.page || 1, pages: Math.max(1, r.pages || 1), total: r.total || 0, loading: false, loaded: true };
      st.shelfSel = -1;
      renderShelf();
    }).catch((e) => { if (seq !== st.catSeq) return; st.cat.loading = false; st.cat.error = true; renderShelf(); fail(e); });
  }
  function loadMine(page) {
    const seq = ++st.mineSeq;
    st.mine = { ...st.mine, items: [], loading: true, loaded: false, page: page || 1, error: false };
    st.shelfSel = st.hoverCard = -1;
    renderCards();
    return call('pieces', { page: page || 1 }).then((r) => {
      if (seq !== st.mineSeq) return;
      const items = pageItems(r, 'Pieces unavailable');
      if (r.rev != null && r.rev < st.rev) throw { message: 'Your room changed. Refresh your pieces.' };
      items.forEach(cachePiece);
      apply(r);
      st.mine = { items, page: r.page || 1, pages: Math.max(1, r.pages || 1), total: r.total || 0, loading: false, loaded: true };
      if (st.mine.page > st.mine.pages) return loadMine(st.mine.pages);
      st.shelfSel = -1;
      renderShelf(); renderTop();
    }).catch((e) => { if (seq !== st.mineSeq) return; st.mine.loading = false; st.mine.error = true; renderShelf(); fail(e); });
  }
  function list() { return st.tab === 'add' ? st.cat : st.mine; }
  function turnPage(dir) {
    const L = list();
    const p = L.page + dir;
    if (L.loading || p < 1 || p > L.pages) return;
    if (st.tab === 'add') loadCat(p); else loadMine(p);
  }

  // ---- editing ------------------------------------------------------------------------------------------------------
  function select(id) {
    st.selected = id || 0;
    dirty();
    renderDock();
    if (!id) return;
    findPiece(id).then((p) => {
      if (st.selected !== id) return;
      if (!p) st.selected = 0;
      renderDock();
    }).catch(() => {});
  }
  function restyle(id, dir) {
    const p = st.pieces[id];
    if (!p || p.variants < 2 || st.pending || st.finishing) return;
    const variant = ((p.variant - 1 + dir + p.variants) % p.variants) + 1;
    p.variant = variant;
    renderDock(); renderCards();
    change('restyle', { id, variant }).catch((e) => { delete st.pieces[id]; select(st.selected); if (st.tab === 'mine' && st.shelf) loadMine(st.mine.page); fail(e); });
  }
  function removePiece(id) {
    if (!id) return;
    const p = st.pieces[id];
    change('remove', { id }).then((r) => {
      delete st.pieces[id];
      if (st.selected === id) select(0);
      toast(r.text || ('Removed: ' + (p ? p.label : 'piece')));
      if (st.shelf && st.tab === 'mine') loadMine(st.mine.page);
      renderTop();
    }).catch(fail);
  }
  let lastTurn = 0;
  function turnSelected(deg) {
    const now = performance.now();
    if (!st.selected || st.pending || now - lastTurn < 130) return;
    lastTurn = now;
    change('move', { id: st.selected, turn: deg }).catch(fail);
  }
  function history(which) {
    if (which === 'undo' ? !st.canUndo : !st.canRedo) return;
    change(which, {}).then((r) => {
      st.pieces = {};
      if (r.text) toast(r.text);
      if (st.selected) select(st.selected);
      if (st.shelf && st.tab === 'mine') loadMine(st.mine.page);
    }).catch(fail);
  }
  async function finish(then) {
    if (st.pending || st.finishing) return;
    st.finishing = true;
    renderTop();
    try {
      if (st.ready) await call('done', {});
      await call('close', then ? { then } : {});
    } catch (e) { fail(e); }
    finally { st.finishing = false; renderTop(); }
  }

  // ---- placing ------------------------------------------------------------------------------------------------------
  function variantKey() {
    const p = st.placing;
    const v = p && p.item.variants && p.item.variants[p.v];
    return v ? String(v.key || '') : '';
  }
  function variantBottom() {  // the model's bottom below its origin: the game stands it on the floor
    const p = st.placing;
    const v = p && p.item.variants && p.item.variants[p.v];
    return v && isFinite(+v.bottom) ? +v.bottom : 0;
  }
  function startPlace(item) {
    if (!item || st.pending || st.finishing) return;
    st.placing = { item, v: st.vsel[item.id] || 0, rz: 0 };
    st.mode = 'place'; st.shelf = false; inp.lift = 0; st.selected = 0;
    // Both controller and mouse can start above the shelf. Aim into the room
    // until the cursor moves, so Place can use the current floor hit.
    inp.over = true; inp.x = 0.5; inp.y = 0.64;
    app.focus();
    modelChanged();
    renderAll();
  }
  function modelChanged() {
    // Replies to pointer calls sent before this moment describe the old model.
    inp.modelSince = inp.token + 1;
    inp.previewAt = performance.now();
    st.status = Object.assign({}, st.status, { preview: 'loading', valid: false, why: '' });
    dirty();
  }
  function placeVariant(dir) {
    const p = st.placing;
    if (!p || st.placeBusy) return;
    const n = (p.item.variants || []).length;
    if (n < 2) return;
    p.v = (p.v + dir + n) % n;
    st.vsel[p.item.id] = p.v;
    modelChanged();
    renderPlace();
  }
  function placeTurn(deg) {
    if (!st.placing || st.placeBusy) return;
    st.placing.rz = ((st.placing.rz + deg) % 360 + 360) % 360;
    dirty();
    renderPlace();
  }
  function canPlace() {
    const s = st.status;
    return st.ready && !st.finishing && !st.pending && st.mode === 'place' && !!st.placing && !st.placeBusy &&
      s.live && s.preview === 'ready' && !!s.valid;
  }
  function doPlace() {
    if (!canPlace()) return;
    const s = st.status, p = st.placing, it = p.item;
    st.placeBusy = true;
    renderPlace();
    change('place', { piece: it.id, variant: p.v + 1, x: s.x, y: s.y, z: s.z, rz: p.rz }).then((r) => {
      st.placeBusy = false;
      cachePiece({ id: r.id, piece: it.id, label: it.label, category: it.category, variant: p.v + 1, variants: (it.variants || []).length || 1 });
      st.mode = 'browse'; st.placing = null; inp.lift = 0;
      st.mine.loaded = false;
      toast(r.text || ('Placed: ' + it.label));
      renderAll();
      select(r.id);
    }).catch((e) => { st.placeBusy = false; renderPlace(); fail(e); });
  }
  function cancelPlace() {
    if (st.placeBusy) return;
    st.mode = 'browse'; st.placing = null; inp.lift = 0;
    openShelf('add');
  }
  function openShelf(tab) {
    if (!st.ready || st.finishing) return;
    st.shelf = true;
    if (tab) st.tab = tab;
    st.hoverCard = -1;
    app.focus();
    renderAll();
    if (st.tab === 'add' && !st.cat.loaded) loadCat(1);
    if (st.tab === 'mine') loadMine(st.mine.loaded ? st.mine.page : 1);
  }

  // ---- pointer: the game's input and status ---------------------------------------------------------------------------
  function dirty() { inp.dirty = true; }
  function pointerParams() {
    const mode = st.mode;
    const place = mode === 'place' && st.placing;
    return {
      over: !!inp.over, x: +inp.x.toFixed(4), y: +inp.y.toFixed(4),
      look: { dx: Math.round(inp.lookX), dy: Math.round(inp.lookY) },
      move: 'wasdqe'.split('').filter((k) => inp.keys.has(k)).join(''),
      fast: inp.shift && mode !== 'drag',
      mode, model: place ? variantKey() : '', rz: place ? st.placing.rz : 0, bottom: place ? variantBottom() : 0,
      selected: mode === 'place' ? 0 : st.selected, drag: mode === 'drag' ? inp.dragId : 0,
      lift: +inp.lift.toFixed(2),
    };
  }
  function sendPointer() {
    const p = pointerParams();
    inp.lookX -= p.look.dx; inp.lookY -= p.look.dy;
    inp.dirty = false;
    inp.inflight = true; inp.inflightAt = inp.lastSend = performance.now();
    const token = ++inp.token;
    call('pointer', p).then((s) => {
      if (token !== inp.token) return;
      inp.inflight = false;
      setStatus(s && typeof s === 'object' ? s : { live: false }, token);
    }, () => {
      if (token !== inp.token) return;
      inp.inflight = false;
      setStatus({ live: false }, token);
    });
  }
  function setStatus(s, token) {
    const old = st.status;
    const next = {
      live: s.live === true, camera: s.camera, preview: s.preview || 'none', hit: s.hit,
      x: +s.x || 0, y: +s.y || 0, z: +s.z || 0, valid: !!s.valid, why: s.why || '', hover: s.hover | 0, count: s.count,
    };
    if (st.mode === 'place') {
      if (token < inp.modelSince) { next.preview = 'loading'; next.valid = false; next.why = ''; }
      if (next.live && next.preview !== 'ready' && performance.now() - inp.previewAt > 10000) next.preview = 'failed';
    }
    if (!next.live) { next.x = old.x; next.y = old.y; next.z = old.z; }
    st.status = next;
    if (next.live !== old.live) {
      inp.missingSince = performance.now(); inp.disconnected = false;
      renderTop();
    }
    const changed = old.live !== next.live || old.preview !== next.preview || old.valid !== next.valid || old.why !== next.why || old.hover !== next.hover;
    if (changed) { renderPlace(); renderWait(); renderCursor(); }
  }
  setInterval(() => {
    if (!st.ready) return;
    const now = performance.now();
    if (!st.status.live && !inp.disconnected && now - inp.missingSince >= GAME_MS) {
      inp.disconnected = true;
      renderWait(); renderTop();
    }
    if (inp.inflight && now - inp.inflightAt < 1000) return;
    if (inp.inflight && st.status.live) setStatus({ live: false }, inp.token);
    if ((inp.dirty && now - inp.lastSend >= 33) || now - inp.lastSend >= 150) sendPointer();
  }, 16);

  // ---- drawing ------------------------------------------------------------------------------------------------------
  const el = {};
  function build() {
    app.innerHTML = `<div class="menu"><div class="top" id="brand"></div><div id="tools"></div>
      <div class="msg wait" id="wait" hidden></div>
      <div id="placebar" hidden></div>
      <div id="dock" hidden></div>
      <div id="shelf" hidden>
        <div class="tabs" id="stabs"></div>
        <label class="search" id="searchbox">${I.search}<input id="q" type="text" placeholder="Search" maxlength="40" spellcheck="false" autocomplete="off"><button class="clr" data-act="clear" hidden>${I.cross}</button></label>
        <div class="turn" id="chips"></div>
        <div class="cards" id="cards"></div>
        <div class="turn" id="pager"></div>
      </div>
      <div class="box" id="block" hidden></div>
      <div class="msg" id="toast" hidden></div></div>`;
    ['brand', 'tools', 'placebar', 'dock', 'shelf', 'stabs', 'chips', 'cards', 'pager', 'block', 'wait', 'toast', 'q', 'searchbox']
      .forEach((id) => { el[id] = document.getElementById(id); });
    el.clear = el.shelf.querySelector('[data-act="clear"]');
  }
  function renderTop() {
    const h = st.home;
    el.brand.innerHTML = `<b>${esc(h ? h.name : 'Furniture')}</b><span class="cash">${st.prices && st.cashText ? esc(st.cashText) : ''}</span>`;
    let saved;
    if (st.pending > 0) saved = `<span class="st busy">${I.spin}Saving...</span>`;
    else if (st.finishing) saved = `<span class="st busy">${I.spin}Closing...</span>`;
    else if (inp.disconnected) saved = `<span class="st bad">${I.warn}No game response</span>`;
    else if (!st.ready || !st.status.live) saved = `<span class="st busy">${I.spin}Connecting...</span>`;
    else saved = `<span class="st">${I.check}${st.saved ? 'Saved' : 'Ready'}</span>`;
    const off = !st.ready || st.finishing || st.pending ? ' disabled' : '';
    el.tools.innerHTML = `${st.blocked ? '' : `<div class="head">${saved}<span>${st.count} / ${st.max} pieces</span></div>`}
      <div class="acts bar4">
        <button class="act" data-act="undo"${st.canUndo && !off ? '' : ' disabled'}>Undo</button>
        <button class="act" data-act="redo"${st.canRedo && !off ? '' : ' disabled'}>Redo</button>
        <button class="act" data-act="property"${off}>Homes</button>
        <button class="act" data-act="done"${off}>Done</button></div>`;
  }
  function renderPlace() {
    const p = st.placing;
    const on = st.mode === 'place' && !!p && !st.blocked;
    el.placebar.hidden = !on;
    if (!on) return;
    const s = st.status, it = p.item, n = (it.variants || []).length || 1;
    let msg;
    if (st.placeBusy) msg = `<div class="st wait">${I.spin}Placing...</div>`;
    else if (s.live === false) msg = `<div class="st wait">${I.spin}Waiting for the game...</div>`;
    else if (s.preview === 'failed') msg = `<div class="st bad">${I.warn}Preview failed. Cancel or change style.</div>`;
    else if (s.preview !== 'ready') msg = `<div class="st wait">${I.spin}Preparing preview...</div>`;
    else if (!s.valid) msg = `<div class="st bad">${I.warn}${esc(s.why || 'It cannot go there')}</div>`;
    else msg = `<div class="st ok">${I.check}Click the floor to place</div>`;
    const multi = n > 1 ? '' : ' disabled';
    el.placebar.innerHTML = `<div class="name"><b>${esc(it.label)}</b>${msg}</div>
      <div class="turn"><button class="act sq" data-act="pv"${multi}>${I.prev}</button><span>Style ${p.v + 1} / ${n}</span><button class="act sq" data-act="nv"${multi}>${I.next}</button></div>
      <div class="turn"><button class="act sq" data-act="tl">${I.prev}</button><span>Turn ${Math.round(p.rz)}&deg;</span><button class="act sq" data-act="tr">${I.next}</button></div>
      <div class="turn"><button class="act sq" data-act="ld">${I.prev}</button><span>Height</span><button class="act sq" data-act="lu">${I.next}</button></div>
      <div class="acts bar4"><button class="act go" data-act="place"${canPlace() ? '' : ' disabled'}>Place</button><button class="act" data-act="cancel">Cancel</button></div>`;
  }
  function renderDock() {
    const on = !st.shelf && st.mode !== 'place' && !st.blocked && st.ready;
    el.dock.hidden = !on;
    if (!on) return;
    const p = st.selected ? st.pieces[st.selected] : null;
    let body;
    if (!st.selected) body = '<div class="empty">Click a piece to pick it. Drag it to move it.</div>';
    else if (!p) body = '<div class="empty">Finding the piece...</div>';
    else {
      const multi = p.variants > 1 ? '' : ' disabled';
      body = `<div class="name"><b>${esc(p.label)}</b>${st.mode === 'drag' ? '<span class="st">Moving</span>' : ''}</div>
        <div class="turn"><button class="act sq" data-act="rp"${multi}>${I.prev}</button><span>Style ${p.variant} / ${p.variants}</span><button class="act sq" data-act="rn"${multi}>${I.next}</button></div>
        <div class="turn"><button class="act sq" data-act="sl">${I.prev}</button><span>Turn</span><button class="act sq" data-act="sr">${I.next}</button></div>`;
    }
    el.dock.innerHTML = `${body}<div class="acts bar4"><button class="act go" data-act="shelf">Add furniture</button>${p ? '<button class="act" data-act="remove">Remove</button>' : ''}</div>`;
  }
  function renderShelf() {
    const on = st.shelf && !st.blocked;
    el.shelf.hidden = !on;
    if (!on) return;
    const add = st.tab === 'add', L = list();
    el.stabs.innerHTML = `<div class="tab${add ? ' on' : ''}" data-tab="add">Add</div><div class="tab${add ? '' : ' on'}" data-tab="mine">Yours</div>`;
    el.searchbox.hidden = !add; el.chips.hidden = !add;
    el.clear.hidden = !st.search;
    if (add) {  // one category at a time, the neighbours a step to the left and right
      const all = st.categories, n = Math.max(0, all.findIndex((c) => c.id === st.category)), at = (i) => esc((all[(i + all.length) % all.length] || {}).id);
      el.chips.innerHTML = `<button class="act sq" data-cat="${at(n - 1)}">${I.prev}</button><span>${esc((all[n] || {}).label)}</span><button class="act sq" data-cat="${at(n + 1)}">${I.next}</button>`;
    }
    el.pager.innerHTML = `<button class="act" data-act="hide">Back</button><span>${L.page} / ${L.pages}</span><button class="act sq" data-page="-1"${L.page <= 1 ? ' disabled' : ''}>${I.prev}</button>`
      + `<button class="act sq" data-page="1"${L.page >= L.pages ? ' disabled' : ''}>${I.next}</button>`;
    renderCards();
  }
  function priceChip(it) {
    if (!(it.price > 0) && !st.prices) return '';
    const free = !(it.price > 0);
    return `<em>${esc(it.price_text || (free ? 'Free' : '$' + String(it.price).replace(/\B(?=(\d{3})+$)/g, ',')))}</em>`;
  }
  function renderCards() {
    if (!st.shelf || st.blocked) return;
    const L = list(), add = st.tab === 'add';
    if (!L.items.length) {
      let m;
      if (L.error) m = 'Could not load pieces.<div class="acts"><button class="act" data-act="reload">Try again</button></div>';
      else if (L.loading || !L.loaded) m = 'Loading';
      else if (add && st.search) m = `Nothing called "${esc(st.search)}".`;
      else m = add ? 'Nothing here yet.' : 'Nothing placed yet.';
      el.cards.innerHTML = `<div class="empty">${m}</div>`;
      return;
    }
    // A row: the drawing, the name, the style with its arrows on the chosen row, the price (or Remove among your own).
    el.cards.innerHTML = L.items.map((it, n) => {
      const on = isSel(it, n), p = add ? null : st.pieces[it.id] || it, vs = it.variants || [];
      const v = add ? Math.min(st.vsel[it.id] || 0, Math.max(0, vs.length - 1)) + 1 : p.variant, of = add ? vs.length || 1 : p.variants;
      const style = of > 1 && (on || n === st.hoverCard) ? `<button class="act sq" data-var="-1">${I.prev}</button><i>${v} / ${of}</i><button class="act sq" data-var="1">${I.next}</button>` : '';
      return `<div class="row card${on ? ' sel' : ''}" data-card="${n}"><img src="${icon(it.category)}" alt=""><b>${esc(it.label)}</b>${style}${
        add ? priceChip(it) : on ? `<button class="act" data-rm="${it.id}">Remove</button>` : ''}</div>`;
    }).join('');
  }
  function isSel(it, n) {
    if (st.tab === 'mine') return st.selected === it.id || n === st.shelfSel;
    return n === st.shelfSel;
  }
    function renderToast() {
    el.toast.hidden = !st.toast;
    if (!st.toast) return;
    el.toast.className = 'msg' + (st.toast.bad ? ' bad' : '');
    el.toast.textContent = st.toast.text;
  }
  function renderWait() {
    el.wait.hidden = !st.ready || st.status.live || (st.mode === 'place' && !inp.disconnected);
    el.wait.innerHTML = inp.disconnected
      ? 'No game response. <button class="act" data-act="retry">Reload room</button>'
      : 'Waiting for the game...';
  }
  function renderBlock() {
    el.block.hidden = !st.blocked;
    if (!st.blocked) return;
    el.block.innerHTML = `<h2>${esc(st.blocked.title)}</h2><p>${esc(st.blocked.message)}</p>
      <div class="acts"><button class="act on" data-act="retry">Try again</button><button class="act" data-act="property">Homes</button><button class="act" data-act="close">Close</button></div>`;
  }
  function renderCursor() {
    app.classList.toggle('hover-piece', st.mode === 'browse' && !!st.status.hover);
    app.classList.toggle('dragging', st.mode === 'drag');
    app.classList.toggle('placing', st.mode === 'place');
    app.classList.toggle('looking', inp.right);
    app.classList.toggle('shelf-open', st.shelf && !st.blocked);
    app.classList.toggle('mode-place', st.mode === 'place');
  }
  function renderAll() { renderTop(); renderPlace(); renderDock(); renderShelf(); renderBlock(); renderWait(); renderToast(); renderCursor(); }

  // ---- input --------------------------------------------------------------------------------------------------------
  const isWorld = (t) => t === app;
  function cardVariant(n, dir) {
    const L = list(), it = L.items[n];
    if (!it) return;
    if (st.tab === 'mine') { restyle(it.id, dir); return; }
    const k = (it.variants || []).length;
    if (k < 2) return;
    st.vsel[it.id] = ((st.vsel[it.id] || 0) + dir + k) % k;
    renderCards();
  }
  function pickCard(n) {
    const it = list().items[n];
    if (!it) return;
    st.shelfSel = n;
    if (st.tab === 'add') { startPlace(it); return; }
    cachePiece(it);
    st.shelf = false;
    renderAll();
    select(it.id);
  }
  function endDrag() {
    const id = inp.dragId, s = st.status;
    st.mode = 'browse'; inp.dragId = 0; inp.lift = 0;
    renderDock(); renderCursor(); dirty();
    if (!id) return;
    if (s.live === false) { toast('The game did not answer. The piece stays where it was', true); return; }
    if (!s.valid) { toast(s.why || 'It cannot go there', true); return; }
    change('move', { id, x: s.x, y: s.y, z: s.z }).catch(fail);
  }

  document.addEventListener('contextmenu', (e) => e.preventDefault());
  document.addEventListener('mousemove', (e) => {
    const W = window.innerWidth || 1, H = window.innerHeight || 1;
    const mx = e.movementX != null ? e.movementX : (inp.lastX == null ? 0 : e.clientX - inp.lastX);
    const my = e.movementY != null ? e.movementY : (inp.lastY == null ? 0 : e.clientY - inp.lastY);
    inp.lastX = e.clientX; inp.lastY = e.clientY;
    const inRoom = isWorld(e.target) || inp.right || st.mode === 'drag';
    if (inRoom || st.mode !== 'place') {
      inp.x = clamp01(e.clientX / W); inp.y = clamp01(e.clientY / H);
      inp.over = inRoom;
    }
    if (inp.right) { inp.lookX += mx; inp.lookY += my; }
    if (inp.shift && (st.mode === 'drag' || st.mode === 'place')) inp.lift = Math.max(-5, Math.min(5, inp.lift - my * 0.01));
    if (inp.press && st.mode === 'browse' && Math.hypot(e.clientX - inp.press.x, e.clientY - inp.press.y) > 4) {
      st.mode = 'drag'; inp.dragId = inp.press.id; inp.lift = 0;
      renderDock(); renderCursor();
    }
    dirty();
  });
  document.addEventListener('mouseleave', () => { inp.over = false; dirty(); });
  app.addEventListener('mousedown', (e) => {
    if (e.button === 2) {
      if (isWorld(e.target)) { inp.right = true; e.preventDefault(); renderCursor(); dirty(); }
      return;
    }
    if (e.button !== 0 || !isWorld(e.target) || !st.ready || st.pending || st.finishing) return;
    if (document.activeElement && document.activeElement.tagName === 'INPUT') document.activeElement.blur();
    if (st.mode === 'place') { doPlace(); return; }
    const h = st.status.hover | 0;
    if (h) {
      if (st.shelf) { st.shelf = false; renderAll(); }
      if (h !== st.selected) select(h);
      inp.press = { x: e.clientX, y: e.clientY, id: h };
    } else if (st.selected) select(0);
  });
  document.addEventListener('mouseup', (e) => {
    if (e.button === 2) { if (inp.right) { inp.right = false; renderCursor(); dirty(); } return; }
    if (e.button !== 0) return;
    if (st.mode === 'drag') endDrag();
    inp.press = null;
  });
  app.addEventListener('wheel', (e) => {
    const t = e.target;
    if (t.closest && t.closest('.cards')) { e.preventDefault(); turnPage(e.deltaY > 0 ? 1 : -1); return; }
    if (!isWorld(t) && !(st.mode === 'drag')) return;
    e.preventDefault();
    const deg = e.deltaY < 0 ? 15 : -15;
    if (st.mode === 'place') placeTurn(deg);
    else turnSelected(deg);
  }, { passive: false });
  app.addEventListener('mouseover', (e) => {
    const c = e.target.closest && e.target.closest('[data-card]');
    const n = c ? +c.dataset.card : -1;
    if (n !== st.hoverCard) { st.hoverCard = n; if (n >= 0) st.shelfSel = n; renderCards(); }
  });

  document.addEventListener('keydown', (e) => {
    const typing = e.target && e.target.tagName === 'INPUT';
    if (e.key === 'Shift') { inp.shift = true; dirty(); }
    if (typing) { if (e.key === 'Enter') e.target.blur(); return; }
    const k = e.key.length === 1 ? e.key.toLowerCase() : e.key;
    // The overlay maps A to Enter and the bumpers to Tab. Leave a focused
    // button's native activation intact, especially Cancel and Try again.
    if (e.target && e.target.tagName === 'BUTTON' && (k === 'Enter' || k === ' ')) return;
    if (!st.ready || st.finishing || (e.repeat && (k === 'Enter' || k === ' '))) return;
    if (e.ctrlKey || e.metaKey) {
      if (k === 'z' && !e.shiftKey) { e.preventDefault(); history('undo'); }
      else if (k === 'y' || (k === 'z' && e.shiftKey)) { e.preventDefault(); history('redo'); }
      return;
    }
    if ('wasdqe'.indexOf(k) >= 0 && k.length === 1 && !e.altKey) { if (!inp.keys.has(k)) { inp.keys.add(k); dirty(); } e.preventDefault(); return; }
    const dir = k === 'ArrowLeft' ? -1 : k === 'ArrowRight' ? 1 : 0;
    if (st.mode === 'place') {
      if (dir) placeVariant(dir);
      else if (k === 'ArrowUp' || k === 'ArrowDown') {
        inp.y = clamp01(inp.y + (k === 'ArrowDown' ? 0.035 : -0.035)); inp.over = true; dirty();
      }
      else if (k === 'PageUp' || k === 'PageDown') placeTurn(k === 'PageUp' ? -15 : 15);
      else if (k === ' ') cancelPlace();
      else if (k === 'Enter') doPlace();
      else return;
      e.preventDefault();
      return;
    }
    if (st.shelf) {
      const L = list();
      if (k === 'ArrowDown' || k === 'ArrowUp') {
        app.focus();
        st.hoverCard = -1;
        st.shelfSel = L.items.length ? (st.shelfSel < 0 ? 0 :
          (st.shelfSel + (k === 'ArrowUp' ? -1 : 1) + L.items.length) % L.items.length) : -1;
        renderCards();
      }
      else if (dir && st.hoverCard >= 0) cardVariant(st.hoverCard, dir);
      else if (dir) { st.shelfSel = Math.max(0, Math.min(L.items.length - 1, st.shelfSel + dir)); renderCards(); }
      else if (k === 'Enter' && st.shelfSel >= 0) pickCard(st.shelfSel);
      else if (k === 'PageDown') turnPage(1);
      else if (k === 'PageUp') turnPage(-1);
      else if (k === 'Delete' && st.tab === 'mine' && L.items[st.shelfSel]) removePiece(L.items[st.shelfSel].id);
      else return;
      e.preventDefault();
      return;
    }
    if (k === 'Enter' && !e.repeat && st.mode === 'browse') openShelf();
    else if (k === 'Delete' && st.selected) removePiece(st.selected);
    else if (dir && st.selected) restyle(st.selected, dir);
    else return;
    e.preventDefault();
  });
  document.addEventListener('keyup', (e) => {
    if (e.key === 'Shift') { inp.shift = false; dirty(); }
    const k = e.key.length === 1 ? e.key.toLowerCase() : e.key;
    if (inp.keys.delete(k)) dirty();
  });
  window.addEventListener('blur', () => {
    inp.keys.clear(); inp.shift = false; inp.right = false; inp.over = false;
    if (st.mode === 'drag') {
      st.mode = 'browse'; inp.dragId = 0; inp.lift = 0;
      renderDock();
    }
    inp.press = null;
    renderCursor(); dirty();
  });

  let searchTimer = 0;
  app.addEventListener('input', (e) => {
    if (e.target !== el.q) return;
    clearTimeout(searchTimer);
    searchTimer = setTimeout(() => {
      const v = el.q.value.trim().slice(0, 40);
      if (v === st.search) return;
      st.search = v;
      el.clear.hidden = !v;
      loadCat(1);
    }, 220);
  });
  app.addEventListener('click', (e) => {
    const t = e.target.closest('[data-act],[data-tab],[data-cat],[data-page],[data-var],[data-rm],[data-card]');
    if (!t || (t.disabled)) return;
    const d = t.dataset;
    if (d.act) {
      e.preventDefault();
      switch (d.act) {
        case 'undo': history('undo'); break;
        case 'redo': history('redo'); break;
        case 'property': finish('homes'); break;
        case 'done': finish(); break;
        case 'close': call('close', {}).catch(fail); break;
        case 'retry':
          if (!st.pending && !st.finishing) {
            st.ready = false; st.mode = 'browse'; st.placing = null; st.shelf = false;
            inp.disconnected = false; inp.token++; inp.inflight = false;
            st.blocked = null;
            renderAll(); loadSession();
          }
          break;
        case 'reload': if (st.tab === 'add') loadCat(st.cat.page); else loadMine(st.mine.page); break;
        case 'shelf': openShelf(); break;
        case 'hide': st.shelf = false; renderAll(); break;
        case 'clear': el.q.value = ''; st.search = ''; el.clear.hidden = true; loadCat(1); break;
        case 'pv': placeVariant(-1); break;
        case 'nv': placeVariant(1); break;
        case 'tl': placeTurn(-15); break;
        case 'tr': placeTurn(15); break;
        case 'ld': case 'lu': inp.lift = Math.max(-5, Math.min(5, inp.lift + (d.act === 'lu' ? 0.1 : -0.1))); dirty(); break;
        case 'sl': turnSelected(-15); break;
        case 'sr': turnSelected(15); break;
        case 'place': doPlace(); break;
        case 'cancel': cancelPlace(); break;
        case 'rp': restyle(st.selected, -1); break;
        case 'rn': restyle(st.selected, 1); break;
        case 'remove': removePiece(st.selected); break;
      }
      return;
    }
    if (d.tab) { if (d.tab !== st.tab) { st.tab = d.tab; st.shelfSel = -1; st.hoverCard = -1; openShelf(d.tab); } return; }
    if (d.cat) { if (d.cat !== st.category) { st.category = d.cat; renderShelf(); loadCat(1); } return; }
    if (d.page) { turnPage(+d.page); return; }
    if (d.rm) { removePiece(+d.rm); return; }
    const card = t.closest('[data-card]');
    if (d.var) { if (card) cardVariant(+card.dataset.card, +d.var); return; }
    if (d.card) pickCard(+d.card);
  });

  // Another change to this home (another tab, an undo from elsewhere): fresh counters and pieces.
  if (window.msix && msix.on) {
    msix.on(NS + 'changed', (e) => {
      if (!e || !st.ready || (e.rev != null && e.rev < st.rev)) return;
      const stale = e.rev != null && e.rev !== st.rev;
      apply(e);
      if (stale) {
        st.pieces = {};
        st.mine.loaded = false;
        if (st.shelf && st.tab === 'mine') loadMine(st.mine.page);
        if (st.selected) select(st.selected);
      }
      renderTop();
      if (st.shelf) renderShelf();
    });
  }
  // Each time the page is shown again: a fresh session.
  window.addEventListener('focus', () => { if (st.ready && !st.finishing) loadSession(); });

  build();
  renderAll();
  loadSession();
  app.focus();
})();
