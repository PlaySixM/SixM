// SixM Homes notices: online.property.toast {kind, kicker, title, text, delta?} from the server, one card at a time at the
// bottom of the screen for 6 s (at most 3 waiting). The cash change is a line with the game's other cash messages, from the server.
(function () {
  'use strict';
  const box = document.getElementById('toasts');
  const esc = (s) => String(s == null ? '' : s).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  // A key on a square tag (purchase, coming home), a car (garage), a note (sale): SixM's own drawings.
  const ICONS = {
    key: '<svg viewBox="2 5 52 52" fill="none" stroke="#fff" stroke-width="3.4" stroke-linejoin="miter" stroke-linecap="square"><circle cx="24" cy="12" r="6"/><circle cx="15" cy="25" r="6"/><path d="M13.5 31 10 55M11 45h-5M10 51H5"/><path d="M29 15l7 6"/><path d="M36 20 49 30v23H23V30z" fill="none"/><circle cx="36" cy="29" r="2.6"/><path d="M29 42h14M29 47h9"/></svg>',
    car: '<svg viewBox="0 0 64 64" fill="none" stroke="#fff" stroke-width="4" stroke-linejoin="miter"><path d="M8 40v-9l6-12h36l6 12v9z"/><path d="M14 31h36"/><rect x="12" y="40" width="8" height="7" fill="#fff"/><rect x="44" y="40" width="8" height="7" fill="#fff"/></svg>',
    cash: '<svg viewBox="0 0 64 64" fill="none" stroke="#fff" stroke-width="4"><rect x="8" y="18" width="48" height="28"/><circle cx="32" cy="32" r="6"/><path d="M14 24v16M50 24v16"/></svg>',
  };
  const ICON_OF = { purchased: 'key', home: 'key', garage: 'car', sold: 'cash' };
  const queue = [];
  let showing = false;

  function next() {
    const t = queue.shift();
    if (!t) { showing = false; return; }
    showing = true;
    const el = document.createElement('div');
    el.className = 'toast';
    el.innerHTML = `<div class="tile">${ICONS[ICON_OF[t.kind] || 'key']}</div><div class="body">
      <div class="kicker">${esc(t.kicker)}</div>
      <div class="title">${esc(t.title)}</div><div class="text">${esc(t.text)}</div></div>`;
    box.appendChild(el);
    setTimeout(() => { el.classList.add('out'); setTimeout(() => { el.remove(); next(); }, 330); }, 6000);
  }
  function toast(t) {
    if (!t || typeof t !== 'object') return;
    if (queue.length >= 3) queue.shift();
    queue.push(t);
    if (!showing) next();
  }
  if (window.msix && msix.on) msix.on('online.property.toast', toast);
  window.sixmHomesToast = toast;  // the offline preview drives it
})();
