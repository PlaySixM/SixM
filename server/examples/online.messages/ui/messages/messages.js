// Texts from the server (online.messages). The server keeps the threads and takes each answer once; this page only shows
// them. Keys and controller: up and down choose, Enter opens or sends, Backspace goes back, Escape closes the page.
(function () {
  'use strict';
  const app = document.getElementById('app');
  const st = { threads: [], thread: null, sel: 0, words: { title: 'Texts', empty: '', answered: 'You', expired: '', route: 'Set route' }, busy: false, error: '', loaded: false };
  const list = (v) => (Array.isArray(v) ? v : []);
  const esc = (s) => String(s == null ? '' : s).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  const clock = (at) => {
    const d = new Date(at * 1000), now = new Date();
    return d.toDateString() === now.toDateString()
      ? d.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' })
      : d.toLocaleDateString([], { day: 'numeric', month: 'short' });
  };

  function call(method, params) {
    if (!window.msix || !msix.request) return Promise.reject({ message: 'The game is not connected' });
    return msix.request('online.messages.' + method, params || {});
  }

  function threadRow(t, i) {
    const mark = t.waiting ? ' waiting' : t.unread > 0 ? ' new' : '';
    return `<button class="thread${mark}${i === st.sel ? ' sel' : ''}" data-act="${i}"><div><span>${esc(t.from)}</span><time>${clock(t.at)}</time></div><p>${esc(t.last)}</p></button>`;
  }
  // What can be pressed in an open thread, in order: each open text's replies, then its route.
  function actions() {
    const out = [];
    for (const m of list(st.thread && st.thread.texts)) {
      if (m.open) list(m.choices).forEach((label, i) => out.push({ kind: 'answer', n: m.n, choice: i + 1, label }));
      if (m.place) out.push({ kind: 'route', n: m.n, label: st.words.route });
    }
    return out;
  }
  function textRow(m, acts) {
    const mine = acts.map((a, i) => ({ a, i })).filter(({ a }) => a.n === m.n);
    const keys = mine.map(({ a, i }) =>
      `<button class="${a.kind === 'route' ? 'go' : ''}${i === st.sel ? ' sel' : ''}" data-act="${i}"${st.busy ? ' disabled' : ''}>${esc(a.label)}</button>`).join('');
    const choices = list(m.choices);
    const answer = m.answer ? `<p class="mine">${esc(choices[m.answer - 1])}</p>` : '';
    const late = choices.length && !m.answer && !m.open ? `<span class="late">${esc(st.words.expired)}</span>` : '';
    return `<section class="text"><p>${esc(m.text)}</p><time>${clock(m.at)}</time>${answer}${late}${keys ? `<div class="keys">${keys}</div>` : ''}</section>`;
  }
  function render() {
    const open = st.thread;
    const acts = open ? actions() : [];
    const count = open ? acts.length : st.threads.length;
    st.sel = Math.max(0, Math.min(st.sel, count - 1));
    const body = open
      ? list(open.texts).map((m) => textRow(m, acts)).join('')
      : st.threads.length ? st.threads.map(threadRow).join('') : st.loaded ? `<div class="empty">${esc(st.words.empty)}</div>` : '';
    app.innerHTML = `<header><b>${esc(open ? open.from : st.words.title)}</b>${open ? '<button data-back>&lt;</button>' : ''}</header>` +
      (st.error ? `<div class="bad">${esc(st.error)}</div>` : '') + `<div class="body">${body}</div>`;
    const sel = app.querySelector('.sel');
    if (sel) sel.scrollIntoView({ block: 'nearest' });
  }
  const failed = (e) => { st.error = (e && e.message) || 'That did not work'; };

  async function load() {
    try {
      const r = await call('list');
      st.threads = list(r.threads);
      Object.assign(st.words, r.words || {});
      st.error = '';
      st.loaded = true;
    } catch (e) { failed(e); }
    render();
  }
  async function show(key, last) {
    try {
      st.thread = await call('open', { thread: key });
      st.error = '';
      const acts = actions();
      const newest = acts.length ? acts.findIndex((a) => a.n === acts[acts.length - 1].n) : 0;
      if (last) st.sel = newest;
    } catch (e) { failed(e); }
    render();
    if (last && !app.querySelector('.sel')) { const b = app.querySelector('.body'); b.scrollTop = b.scrollHeight; }
  }
  async function act(i) {
    if (st.busy) return;
    if (!st.thread) { if (st.threads[i]) show(st.threads[i].key, true); return; }
    const a = actions()[i], key = st.thread.key;
    if (!a) return;
    st.busy = true;
    render();
    try {
      if (a.kind === 'route') await call('route', { thread: key, n: a.n });
      else {
        const r = await call('answer', { thread: key, n: a.n, choice: a.choice });
        if (st.thread && st.thread.key === key) st.thread = r;
      }
      st.error = '';
    } catch (e) { failed(e); }
    st.busy = false;
    render();
  }
  function back() { if (st.thread) { st.thread = null; st.sel = 0; st.error = ''; load(); } }

  document.addEventListener('keydown', (e) => {
    const k = e.key;
    if (k === 'ArrowDown' || k === 'ArrowRight') st.sel++;
    else if (k === 'ArrowUp' || k === 'ArrowLeft') st.sel--;
    else if (k === 'Enter' || k === ' ') { e.preventDefault(); if (!e.repeat) act(st.sel); return; }
    else if (k === 'Backspace') { e.preventDefault(); back(); return; }
    else return;
    e.preventDefault();
    render();
  });
  app.addEventListener('click', (e) => {
    const b = e.target.closest('button');
    if (!b) return;
    if ('back' in b.dataset) back();
    else if (b.dataset.act) { st.sel = +b.dataset.act; act(st.sel); }
  });
  if (window.msix && msix.on) msix.on('online.messages.changed', (e) => {
    if (st.thread) { if (e && e.thread === st.thread.key) show(st.thread.key, false); } else load();
  });
  window.addEventListener('focus', () => { st.thread = null; st.sel = 0; load(); });
  render();
  app.focus();
  load();
})();
