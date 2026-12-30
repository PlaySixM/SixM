-- online.furniture: furnishing a home in SixM Online (the furniture editor, ui/furniture, opened with H inside your home).
--   * a layout per (owner, home): the pieces the owner placed, kept in the store ("layout:<owner>:<home>"), positions
--     relative to the home interior's inside point (online.homes), so the same interior in another place would carry
--     the same room. At most max_pieces pieces, each inside the interior's zone, each a model of this file's catalogue.
--   * only the owner edits, and only while inside that home; every change is saved at once (rev counts them, the page's
--     Saved chip follows it). Undo and Redo: a stack per owner while editing (undo_steps), cleared by Done and by leaving.
--   * the game spawns the pieces: every player inside home:<owner> gets the layout as the game event online.furniture
--     (in parts of PER_EVENT pieces: one event record holds 4 KB), on entering and after each change; leaving clears it.
--   * money: a piece's price (config [[pieces]] price, whole dollars; 0 = free, the first version) is taken from cash when
--     it is placed (request key "furniture:<owner>:<n>"); removing it pays back refund_percent of what was paid.
--
-- UI methods (served by commands; msix.ui.call() gives the caller):
--   online.furniture.session {}                          -> {home, rev, count, max, prices, cash, cash_text, can_undo, can_redo, categories}
--   online.furniture.catalogue {category?, search?, page?} -> {items = {{id, label, category, price, price_text, variants = {{key, bottom}}}}, page, pages, total}
--   online.furniture.pieces {page?}  .piece {id}         -> the placed pieces (My pieces)
--   online.furniture.place {piece, variant, x, y, z, rz} -> {id, rev, count, max, can_undo, can_redo, text, cash?}
--   online.furniture.move {id, x?, y?, z?, rz?, turn?}  .restyle {id, variant}  .remove {id}  .undo {}  .redo {}  .done {}
--   online.furniture.begin {}: the game's H key (through the client): opens the editor page on the owner's game.
-- Game event: online.furniture {home, owner, edit, rev, part, parts, base, zone, pieces = {{id, key, x, y, z, rz}}}.
-- Page event: online.furniture.changed {rev, count, max, can_undo, can_redo}.
local cfg = msix.config
local CURRENCY = type(cfg.currency) == "string" and cfg.currency or "USD"
local function clamp(v, lo, hi, d)
  v = tonumber(v)
  if not v or v ~= v then return d end
  return math.max(lo, math.min(hi, v))
end
local MAX = math.floor(clamp(cfg.max_pieces, 1, 128, 80))  -- the game record holds 128 (FurnitureLayout::maxPieces)
local UNDO = math.floor(clamp(cfg.undo_steps, 0, 200, 50))
local PER_PAGE = math.floor(clamp(cfg.cards_per_page, 1, 12, 6))
local COOLDOWN = math.floor(clamp(cfg.action_cooldown_ms, 0, 10000, 120))
local MARGIN = clamp(cfg.inside_margin_m, 0, 5, 0.5)
local REFUND = math.floor(clamp(cfg.refund_percent, 0, 100, 100))
local PER_EVENT = 30  -- pieces per online.furniture event: 30 x about 50 bytes stays well under one 4 KB record
local PAGE = "furniture"
local array = msix.json and msix.json.array or function(t) return t or {} end

-- ---- the catalogue ----------------------------------------------------------------------------------------------------
local CATEGORIES = {{id = "all", label = "All"}, {id = "seating", label = "Seating"}, {id = "tables", label = "Tables"},
                    {id = "beds", label = "Beds"}, {id = "storage", label = "Storage"}, {id = "lighting", label = "Lighting"},
                    {id = "decor", label = "Decor"}, {id = "art", label = "Art"}, {id = "appliances", label = "Appliances"}}
local CATEGORY = {}
for _, c in ipairs(CATEGORIES) do CATEGORY[c.id] = c.label end
local PIECES, BY_ID, BY_KEY, PRICED = {}, {}, {}, false
for _, p in ipairs(type(cfg.pieces) == "table" and cfg.pieces or {}) do
  local ok = type(p) == "table" and type(p.id) == "string" and p.id:match("^[a-z0-9%-]+$") and #p.id <= 32 and
             type(p.label) == "string" and CATEGORY[p.category] and p.category ~= "all" and type(p.keys) == "table" and
             #p.keys >= 1 and not BY_ID[p.id]
  local keys, bottoms = {}, {}
  for n, k in ipairs(ok and p.keys or {}) do
    if type(k) ~= "string" or not k:match("^%x+$") or #k ~= 16 then ok = false break end
    keys[n] = k:upper()
    bottoms[n] = clamp(type(p.bottoms) == "table" and p.bottoms[n], -5, 5, 0)
  end
  if ok then
    local e = {id = p.id, label = p.label:sub(1, 32), category = p.category, price = math.floor(clamp(p.price, 0, 10000000, 0)),
               keys = keys, bottoms = bottoms, models = type(p.models) == "table" and p.models or {}}
    e.find = (e.label .. " " .. CATEGORY[e.category] .. " " .. e.id):lower()
    PIECES[#PIECES + 1] = e
    BY_ID[e.id] = e
    for n, k in ipairs(keys) do BY_KEY[k] = BY_KEY[k] or {piece = e, variant = n} end
    PRICED = PRICED or e.price > 0
  else
    msix.log.warn("furniture: a [[pieces]] entry needs a unique id, a label, a category and 16-digit hex keys:", tostring(type(p) == "table" and p.id))
  end
end

local function dollars(n)
  local s = tostring(math.floor(math.abs(n)))
  local out = s:reverse():gsub("(%d%d%d)", "%1,"):reverse():gsub("^,", "")
  return (n < 0 and "-$" or "$") .. out
end
local function cash_of(id)
  local ok, a = pcall(msix.economy.balance, {character_id = id, currency = CURRENCY, kind = "cash"})
  return ok and type(a) == "table" and math.floor((tonumber(a.balance) or 0) / 100) or 0
end
local function paged(list, page)
  local pages = math.max(1, math.ceil(#list / PER_PAGE))
  page = math.floor(clamp(page, 1, pages, 1))
  local items = array()
  for n = (page - 1) * PER_PAGE + 1, math.min(#list, page * PER_PAGE) do items[#items + 1] = list[n] end
  return {items = items, page = page, pages = pages, total = #list}
end
local function card(e)
  local variants = array()
  for n, k in ipairs(e.keys) do variants[n] = {key = k, bottom = e.bottoms[n] or 0} end
  return {id = e.id, label = e.label, category = e.category, price = e.price,
          price_text = e.price > 0 and dollars(e.price) or "Free", variants = variants}
end

-- ---- rooms: online.homes says which home a character is inside and its interior's zone ---------------------------------
local function homes_call(name, ...) return msix.resources.call("online.homes", name, ...) end
-- A house built with online.builder (optional: no dependency) is a room too; that resource says who is at one (below).
local built = {}  -- character -> its room
-- {home, name, owner, own, session, inside = {x, y, z}, radius, below, above} or nil.
local function room_of(id)
  local ok, r = pcall(homes_call, "room_of", id)
  if ok and type(r) == "table" and type(r.home) == "string" and type(r.owner) == "string" and type(r.inside) == "table" then return r end
  return built[id]
end
local session_of = {}  -- character -> session
local present = {}     -- character -> {owner, home, session}: who is inside which home (online.home.entered / left)

-- ---- layouts --------------------------------------------------------------------------------------------------------------
-- {v = 1, rev, next, pieces = {{id, p = piece id, v = variant (1-based), x, y, z (from the inside point), rz, paid}}}
local function key_of(owner, home) return "layout:" .. owner .. ":" .. home end
local function load(owner, home)
  local t = msix.store.get(key_of(owner, home))
  if type(t) ~= "table" or type(t.pieces) ~= "table" then t = {v = 1, rev = 0, next = 1, pieces = {}} end
  t.rev, t.next = math.floor(tonumber(t.rev) or 0), math.floor(tonumber(t.next) or 1)
  return t
end
local function row(t)
  local pieces = array()
  for n, p in ipairs(t.pieces) do pieces[n] = p end
  return {v = 1, rev = t.rev, next = t.next, pieces = pieces, sale = t.sale}
end
local function save(owner, home, t) msix.store.set(key_of(owner, home), row(t)) end
local function find(t, id)
  for n, p in ipairs(t.pieces) do if p.id == id then return p, n end end
end
local function round(v, step) return math.floor(v / step + 0.5) * step end
local function wrap(rz)
  rz = rz % 360
  if rz > 180 then rz = rz - 360 end
  return round(rz, 0.1)
end
local function copy(p) return {id = p.id, p = p.p, v = p.v, x = p.x, y = p.y, z = p.z, rz = p.rz, paid = p.paid} end

-- The game's parts of a layout for one session. A piece whose id or variant left the catalogue is not sent.
local function send_layout(session, room, t, edit)
  local list = {}
  for _, p in ipairs(t and t.pieces or {}) do
    local e = BY_ID[p.p]
    local k = e and e.keys[p.v]
    if k then list[#list + 1] = {p.id, k, round(p.x, 0.01), round(p.y, 0.01), round(p.z, 0.01), round(p.rz, 0.1), round(e.bottoms[p.v] or 0, 0.01)} end
  end
  local parts = math.max(1, math.ceil(#list / PER_EVENT))
  for part = 1, parts do
    local pieces = array()
    for n = (part - 1) * PER_EVENT + 1, math.min(#list, part * PER_EVENT) do pieces[#pieces + 1] = list[n] end
    local data = {rev = room and t.rev or 0, part = part, parts = parts, pieces = pieces, edit = edit == true,
                  home = room and room.home or "", owner = room and room.owner or ""}
    if room then
      data.base = {x = room.inside.x, y = room.inside.y, z = room.inside.z}
      data.zone = {radius = room.radius, below = room.below, above = room.above}
    end
    local ok, err = pcall(msix.ui.send, {session = session, name = "online.furniture", data = data})
    if not ok then msix.log.warn("furniture: layout not sent to", session, tostring(err)) return end
  end
end
-- Everyone inside home:<owner> at `home` gets the new layout; the owner's page gets the counters.
local edits = {}  -- owner -> {home, undo = {}, redo = {}}
local function counters(owner, t)
  local e = edits[owner]
  return {rev = t.rev, count = #t.pieces, max = MAX, can_undo = e ~= nil and #e.undo > 0, can_redo = e ~= nil and #e.redo > 0}
end
local function broadcast(owner, home, t, room)
  for id, where in pairs(present) do
    if where.owner == owner and where.home == home then send_layout(where.session, room, t, id == owner) end
  end
  local s = session_of[owner]
  if s then pcall(msix.ui.emit, {to = s, name = "online.furniture.changed", data = counters(owner, t)}) end
end

-- ---- editing ----------------------------------------------------------------------------------------------------------
local last_change = {}
local function gate(id)
  local t = msix.time.now_ms()
  if last_change[id] and t - last_change[id] < COOLDOWN then error("too_fast: wait a moment", 0) end
  last_change[id] = t
end
-- The caller's own home, which they are inside now.
local function own_room(call)
  local r = room_of(call.character_id)
  if not r then error("not_inside: go inside your home to furnish it", 0) end
  if r.owner ~= call.character_id then error("not_owner: only the owner furnishes this home", 0) end
  r.session = r.session or call.session
  present[call.character_id] = {owner = r.owner, home = r.home, session = r.session}
  return r
end
local function edit_of(owner, home)
  local e = edits[owner]
  if not e or e.home ~= home then e = {home = home, undo = {}, redo = {}}; edits[owner] = e end
  return e
end
local function push(e, op)
  if UNDO == 0 then return end
  e.undo[#e.undo + 1] = op
  if #e.undo > UNDO then table.remove(e.undo, 1) end
  e.redo = {}
end
-- A world position inside the room's zone, as the offset from its inside point. Fails with "outside".
local function offset(room, x, y, z)
  x, y, z = tonumber(x), tonumber(y), tonumber(z)
  if not (x and y and z) or x ~= x or y ~= y or z ~= z then error("invalid: no position", 0) end
  local dx, dy, dz = x - room.inside.x, y - room.inside.y, z - room.inside.z
  local radius = (tonumber(room.radius) or 30) - MARGIN
  if math.sqrt(dx * dx + dy * dy) > radius or dz < -(tonumber(room.below) or 4) or dz > (tonumber(room.above) or 16) - MARGIN then
    error("outside: place it inside your home", 0)
  end
  return round(dx, 0.001), round(dy, 0.001), round(dz, 0.001)
end
-- Money: a piece's price on the way in, refund_percent of what it cost on the way out. What is to be paid is written down first
-- (store "pending:<owner>": {home, key, amount, reason, piece = what is bought}) and goes in the same write that puts the piece
-- there; a sold piece goes in the same write that notes its refund. So a call the server cuts off (its time limit) or a stop
-- in between takes and gives everything once: `settle` goes on with it before the next change, by the timer, or at the next login.
local PENDING = "pending:"
local unpaid = {}  -- owner -> when to look at it again
local function settle(owner)
  local d = msix.store.get(PENDING .. owner)
  if type(d) ~= "table" then unpaid[owner] = nil; return end
  unpaid[owner] = msix.time.now_ms() + 2000
  local q = {character_id = owner, currency = CURRENCY, kind = "cash", amount = d.amount * 100, reason = d.reason, request_key = d.key}
  if not d.piece then
    local ok, err = pcall(msix.economy.grant, q)
    if not ok then
      unpaid[owner] = msix.time.now_ms() + 10000
      msix.log.warn("furniture: refund to", owner, "is tried again:", tostring(err))
      error("failed: your last refund is still being paid. Try again in a moment", 0)
    end
    msix.store.delete(PENDING .. owner)
    unpaid[owner] = nil
    return
  end
  local ok, err = pcall(msix.economy.take, q)
  if not ok then
    msix.store.delete(PENDING .. owner)
    unpaid[owner] = nil
    if tostring(err):find("insufficient%-funds") then error("insufficient_funds: you need " .. dollars(d.amount) .. " in cash", 0) end
    error("failed: " .. tostring(err), 0)
  end
  local t = load(owner, d.home)
  if not find(t, d.piece.id) then
    t.pieces[#t.pieces + 1] = d.piece
    t.next, t.rev = math.max(t.next, d.piece.id + 1), t.rev + 1
  end
  msix.store.set_many({[key_of(owner, d.home)] = row(t), [PENDING .. owner] = false})
  unpaid[owner] = nil
  return t, d.home
end
local function note(owner, d, more)
  d.key = "furniture:" .. owner .. ":" .. msix.store.incr("serial:" .. owner, 1) .. (d.piece and "" or ":refund")
  unpaid[owner] = msix.time.now_ms() + 2000
  more = more or {}
  more[PENDING .. owner] = d
  msix.store.set_many(more)
end
-- The caller's layout, with nothing left to pay from before.
local function layout_of(owner, home)
  if unpaid[owner] then
    local ok, err = pcall(settle, owner)
    if not ok and unpaid[owner] then error(err, 0) end  -- refused for good (no cash any more): that purchase is off, this change goes on
  end
  return load(owner, home)
end
-- Both save the layout: add_piece gives it back, remove_piece says what was paid back.
local function add_piece(owner, home, t, p)
  if #t.pieces >= MAX then error("limit: your home holds " .. MAX .. " pieces. Remove one first", 0) end
  local e = BY_ID[p.p]
  if not e or not e.keys[p.v] then error("not_found: that piece is no longer sold", 0) end
  p.paid = e.price
  if e.price > 0 then
    note(owner, {home = home, amount = e.price, reason = "furniture:" .. e.id, piece = p})
    return settle(owner)
  end
  t.pieces[#t.pieces + 1] = p
  t.next, t.rev = math.max(t.next, p.id + 1), t.rev + 1
  save(owner, home, t)
  return t
end
local function remove_piece(owner, home, t, id)
  local p, n = find(t, id)
  if not p then error("not_found: that piece is gone", 0) end
  table.remove(t.pieces, n)
  t.rev = t.rev + 1
  local back = math.floor((tonumber(p.paid) or 0) * REFUND / 100)
  if back <= 0 then save(owner, home, t); return p, 0 end
  note(owner, {home = home, amount = back, reason = "furniture refund:" .. tostring(p.p)}, {[key_of(owner, home)] = row(t)})
  return p, pcall(settle, owner) and back or 0
end
local function result(owner, t, extra)
  local out = counters(owner, t)
  for k, v in pairs(extra or {}) do out[k] = v end
  if PRICED then out.cash = cash_of(owner); out.cash_text = dollars(out.cash) end
  return out
end
local function commit(call, room, t)
  t.rev = t.rev + 1
  save(call.character_id, room.home, t)
  broadcast(call.character_id, room.home, t, room)
end
local function piece_info(p)
  local e = BY_ID[p.p]
  return {id = p.id, piece = p.p, label = e and e.label or "Retired piece", category = e and e.category or "decor",
          variant = p.v, variants = e and #e.keys or 1}
end
local function id_param(call)
  local id = tonumber(call.params.id)
  if not id or id ~= math.floor(id) or id < 1 then error("invalid: name a piece", 0) end
  return id
end

-- The first layout notice can precede the game attaching its mailbox. Allow
-- an owner opening or retrying the editor to recover without moving a piece.
local last_sync = {}
local function session(call)
  local room = own_room(call)
  local t = load(call.character_id, room.home)
  edit_of(call.character_id, room.home)
  local now, last = msix.time.now_ms(), last_sync[call.character_id]
  if not last or last.home ~= room.home or last.session ~= call.session or now - last.at >= 2000 then
    send_layout(call.session, room, t, true)
    last_sync[call.character_id] = {home = room.home, session = call.session, at = now}
  end
  local cats = array()
  for n, c in ipairs(CATEGORIES) do cats[n] = {id = c.id, label = c.label} end
  local out = result(call.character_id, t, {home = {id = room.home, name = room.name or room.home}, prices = PRICED, categories = cats})
  if not out.cash then out.cash = cash_of(call.character_id); out.cash_text = dollars(out.cash) end
  return out
end
local function catalogue(call)
  local p = call.params
  local cat = type(p.category) == "string" and CATEGORY[p.category] and p.category or "all"
  local search = type(p.search) == "string" and p.search:sub(1, 40):lower():gsub("^%s+", ""):gsub("%s+$", "") or ""
  local list = {}
  for _, e in ipairs(PIECES) do
    if (cat == "all" or e.category == cat) and (search == "" or e.find:find(search, 1, true)) then list[#list + 1] = card(e) end
  end
  return paged(list, p.page)
end
local function pieces(call)
  local room = own_room(call)
  local t = load(call.character_id, room.home)
  local list = {}
  for n = #t.pieces, 1, -1 do list[#list + 1] = piece_info(t.pieces[n]) end  -- the newest first
  local out = paged(list, call.params.page)
  out.count, out.max, out.rev = #t.pieces, MAX, t.rev
  return out
end
local function piece(call)
  local room = own_room(call)
  local p = find(load(call.character_id, room.home), id_param(call))
  if not p then error("not_found: that piece is gone", 0) end
  return piece_info(p)
end
local function place(call)
  local room = own_room(call)
  local owner, p = call.character_id, call.params
  local e = type(p.piece) == "string" and BY_ID[p.piece]
  if not e then error("not_found: no such piece", 0) end
  local v = math.floor(clamp(p.variant, 1, #e.keys, 1))
  local x, y, z = offset(room, p.x, p.y, p.z)
  local t = layout_of(owner, room.home)
  if #t.pieces >= MAX then error("limit: your home holds " .. MAX .. " pieces. Remove one first", 0) end
  gate(owner)
  local item = {id = t.next, p = e.id, v = v, x = x, y = y, z = z, rz = wrap(tonumber(p.rz) or 0), paid = 0}
  t = add_piece(owner, room.home, t, item)
  push(edit_of(owner, room.home), {kind = "add", after = copy(item)})
  broadcast(owner, room.home, t, room)
  return result(owner, t, {id = item.id, text = "Placed: " .. e.label .. (item.paid > 0 and (" (" .. dollars(item.paid) .. ")") or "")})
end
local function change(call, fn)
  local room = own_room(call)
  local owner = call.character_id
  local t = layout_of(owner, room.home)
  local p = find(t, id_param(call))
  if not p then error("not_found: that piece is gone", 0) end
  local before = copy(p)
  fn(room, p)
  gate(owner)
  push(edit_of(owner, room.home), {kind = "change", before = before, after = copy(p)})
  commit(call, room, t)
  return result(owner, t)
end
local function move(call)
  local q = call.params
  return change(call, function(room, p)
    if q.x ~= nil or q.y ~= nil or q.z ~= nil then
      p.x, p.y, p.z = offset(room, q.x, q.y, q.z)
    end
    if tonumber(q.rz) then p.rz = wrap(tonumber(q.rz)) end
    if tonumber(q.turn) then p.rz = wrap(p.rz + clamp(q.turn, -180, 180, 0)) end
  end)
end
local function restyle(call)
  return change(call, function(_, p)
    local e = BY_ID[p.p]
    if not e then error("not_found: that piece is no longer sold", 0) end
    p.v = math.floor(clamp(call.params.variant, 1, #e.keys, p.v))
  end)
end
local function remove(call)
  local room = own_room(call)
  local owner = call.character_id
  local t = layout_of(owner, room.home)
  local id = id_param(call)
  gate(owner)
  local p, back = remove_piece(owner, room.home, t, id)
  push(edit_of(owner, room.home), {kind = "remove", before = copy(p)})
  broadcast(owner, room.home, t, room)
  local e = BY_ID[p.p]
  return result(owner, t, {text = "Removed: " .. (e and e.label or "piece") .. (back > 0 and (" (" .. dollars(back) .. " back)") or "")})
end
-- Undo / Redo: an operation applied backwards or forwards. Money follows the pieces (a piece put back is bought again).
-- Returns the words and the saved layout.
local function apply(owner, home, t, op, forward)
  if op.kind == "change" then
    local want = forward and op.after or op.before
    local p = find(t, want.id)
    if not p then error("not_found: that piece is gone", 0) end
    p.x, p.y, p.z, p.rz, p.v = want.x, want.y, want.z, want.rz, want.v
    t.rev = t.rev + 1
    save(owner, home, t)
    return "Moved back", t
  end
  local adding = (op.kind == "add") == forward
  local snap = op.after or op.before
  if adding then
    local p = copy(snap)
    t = add_piece(owner, home, t, p)
    if op.after then op.after.paid = p.paid else op.before.paid = p.paid end
    return "Put back", t
  end
  remove_piece(owner, home, t, snap.id)
  return "Removed", t
end
local function step(call, undo)
  local room = own_room(call)
  local owner = call.character_id
  local e = edit_of(owner, room.home)
  local from, to = undo and e.undo or e.redo, undo and e.redo or e.undo
  local op = from[#from]
  if not op then error("invalid: nothing to " .. (undo and "undo" or "redo"), 0) end
  local t = layout_of(owner, room.home)
  gate(owner)
  local text
  -- Done already by a call that was cut off before it got here: a piece that is there is not bought a second time.
  if op.kind ~= "change" and (find(t, (op.after or op.before).id) ~= nil) == ((op.kind == "add") == not undo) then text = "Done"
  else text, t = apply(owner, room.home, t, op, not undo) end
  table.remove(from)
  to[#to + 1] = op
  broadcast(owner, room.home, t, room)
  return result(owner, t, {text = (undo and "Undone: " or "Redone: ") .. text:lower()})
end
local function done(call)
  edits[call.character_id] = nil
  return {saved = true}
end
-- The game's H key inside your own home (adapters/larp/furniture_host.inl through the client): opens the editor page.
local function begin(call)
  local room = own_room(call)
  edit_of(call.character_id, room.home)
  local ok, err = pcall(msix.ui.send, {session = call.session, name = "online.page.open", data = {page = PAGE}})
  if not ok then error("failed: " .. tostring(err), 0) end
  return {home = room.name or room.home}
end

-- ---- serving the page --------------------------------------------------------------------------------------------------
local CODES = {invalid = true, not_found = true, not_inside = true, not_owner = true, outside = true, limit = true,
               too_fast = true, insufficient_funds = true, failed = true}
local function serve(method, command, fn)
  msix.commands.register(command, "UI method " .. method, function()
    local call = msix.ui.call()
    if not call.character_id then return msix.ui.error("no_character", "Choose a character first") end
    call.params = type(call.params) == "table" and call.params or {}
    session_of[call.character_id] = call.session
    local ok, r = pcall(fn, call)
    if ok then return r end
    local msg = tostring(r)
    local code, text = msg:match("^([a-z_]+): (.*)$")
    if code and CODES[code] then return msix.ui.error(code, text) end
    error(r, 0)
  end)
  msix.ui.register_method({method = method, command = command})
end
serve("online.furniture.session", "furniture-session", session)
serve("online.furniture.catalogue", "furniture-catalogue", catalogue)
serve("online.furniture.pieces", "furniture-pieces", pieces)
serve("online.furniture.piece", "furniture-piece", piece)
serve("online.furniture.place", "furniture-place", place)
serve("online.furniture.move", "furniture-move", move)
serve("online.furniture.restyle", "furniture-restyle", restyle)
serve("online.furniture.remove", "furniture-remove", remove)
serve("online.furniture.undo", "furniture-undo", function(call) return step(call, true) end)
serve("online.furniture.redo", "furniture-redo", function(call) return step(call, false) end)
serve("online.furniture.done", "furniture-done", done)
serve("online.furniture.begin", "furniture-begin", begin)

-- Chat /furnish: the same as H (a player whose game has no H yet, or a pad).
msix.commands.register("furnish", "furnish <session>: open the furniture editor in your home", function(args, invoker)
  local s = args[1]
  if type(s) ~= "string" or s == "" then error("invalid: furnish <session>", 0) end
  local ok, id = pcall(msix.session.character, {session = s})
  if not ok or type(id) ~= "string" then error("no-session: choose a character first", 0) end
  session_of[id] = s
  local r = room_of(id)
  if not r or r.owner ~= id then return "Go inside your own home to furnish it." end
  present[id] = {owner = r.owner, home = r.home, session = r.session or s}
  edit_of(id, r.home)
  pcall(msix.ui.send, {session = s, name = "online.page.open", data = {page = PAGE}})
  return "Opening the furniture editor."
end)

-- ---- who sees which layout ----------------------------------------------------------------------------------------------
local function arrived(id, session)
  local r = room_of(id)
  if not r then return end
  local s = r.session or session or session_of[id]
  if not s then return end
  present[id] = {owner = r.owner, home = r.home, session = s}
  send_layout(s, r, load(r.owner, r.home), r.owner == id)
end
local function departed(id)
  local where = present[id]
  last_sync[id] = nil
  present[id] = nil
  if edits[id] then edits[id] = nil end
  if where and where.session then send_layout(where.session, nil, nil, false) end
end
msix.on("online.home.entered", function(e)
  if type(e) == "table" and type(e.character_id) == "string" then arrived(e.character_id, session_of[e.character_id]) end
end)
msix.on("online.home.left", function(e)
  if type(e) == "table" and type(e.character_id) == "string" then departed(e.character_id) end
end)
-- online.builder: {character_id, session, room = {home = "lot:<id>", name, owner, inside, radius, below, above} or nothing}.
msix.on("online.builder.room", function(e, info)
  if type(e) ~= "table" or type(e.character_id) ~= "string" or type(info) ~= "table" or info.source ~= "online.builder" then return end
  local r, id = e.room, e.character_id
  local was = built[id]
  built[id] = type(r) == "table" and type(r.home) == "string" and type(r.owner) == "string" and type(r.inside) == "table" and r or nil
  if built[id] and room_of(id) == built[id] then
    edits[id] = edits[id] and edits[id].home == r.home and edits[id] or nil
    arrived(id, e.session)
  elseif was and present[id] and present[id].home == was.home then departed(id) end
end)
msix.on("resource.stopped", function(e)
  if type(e) ~= "table" or e.id ~= "online.builder" then return end
  for id, r in pairs(built) do
    built[id] = nil
    if present[id] and present[id].home == r.home then departed(id) end
  end
end)
msix.on("session.character_activated", function(e)
  if type(e) ~= "table" or not e.character_id or not e.session then return end
  session_of[e.character_id] = e.session
  unpaid[e.character_id] = msix.time.now_ms() + 2000  -- a purchase or a refund a stop interrupted: the timer below looks
  arrived(e.character_id, e.session)  -- already inside (Start Inside, or this resource restarted)
end)
-- A home was sold from one player to another (online.property): its furniture goes with it, once per sale. Both layouts
-- change in one write; the buyer's keeps the sale's id, so the event may be told again after a stop. Pieces the buyer had
-- left in that home from an earlier time are gone, what they paid for them comes back.
msix.emit("online.furniture.moves", {})  -- online.property promises buyers the furniture only when it hears this
msix.on("resource.started", function(e) if type(e) == "table" and e.id == "online.property" then msix.emit("online.furniture.moves", {}) end end)
local moving = {}  -- sale -> {e, at}: noted first, so a call that is cut off is tried again (online.property tells it once)
local function move_out(e)
  local m = moving[e.sale] or {e = e}
  m.at = msix.time.now_ms() + 2000
  moving[e.sale] = m
  pcall(settle, e.from)  -- a piece just bought there goes along
  local there = msix.store.get(key_of(e.to, e.home_id))
  if type(there) == "table" and there.sale == e.sale then moving[e.sale] = nil; return end
  local t, old = load(e.from, e.home_id), load(e.to, e.home_id)
  local pieces, back = array(), 0
  for n, p in ipairs(t.pieces) do pieces[n] = p end
  for _, p in ipairs(old.pieces) do back = back + math.floor((tonumber(p.paid) or 0) * REFUND / 100) end
  m.back = m.back or back  -- one request key, one amount
  back = m.back
  if back > 0 then
    msix.economy.grant({character_id = e.to, currency = CURRENCY, kind = "cash", amount = back * 100, reason = "furniture refund: old layout",
                        request_key = "furniture:" .. e.sale .. ":old"})
  end
  msix.store.set_many({[key_of(e.to, e.home_id)] = {v = 1, rev = math.max(t.rev, old.rev) + 1, next = t.next, pieces = pieces, sale = e.sale},
                       [key_of(e.from, e.home_id)] = {v = 1, rev = t.rev + 1, next = t.next, pieces = array()}})
  moving[e.sale] = nil
  edits[e.from] = nil
  msix.log.info("furniture:", #pieces, "pieces of", e.home_id, "went from", e.from, "to", e.to)
end
-- A lot was sold back (online.builder): the furniture goes, its share of what it cost comes back, once per sale.
local function clear_out(e)
  moving[e.sale] = {e = e, at = msix.time.now_ms() + 2000}
  pcall(settle, e.from)
  local t, back = load(e.from, e.home_id), 0
  if t.sale ~= e.sale then
    for _, p in ipairs(t.pieces) do back = back + math.floor((tonumber(p.paid) or 0) * REFUND / 100) end
    if back > 0 then
      msix.economy.grant({character_id = e.from, currency = CURRENCY, kind = "cash", amount = back * 100, reason = "furniture refund: lot sold",
                          request_key = "furniture:" .. e.sale .. ":sold"})
    end
    save(e.from, e.home_id, {rev = t.rev + 1, next = t.next, pieces = {}, sale = e.sale})
    edits[e.from] = nil
  end
  moving[e.sale] = nil
end
msix.on("online.builder.sold", function(e, info)
  if type(e) ~= "table" or type(info) ~= "table" or info.source ~= "online.builder" then return end
  if type(e.sale) ~= "string" or type(e.owner) ~= "string" or type(e.home) ~= "string" then return end
  if msix.store.get(key_of(e.owner, e.home)) then clear_out({sale = e.sale, from = e.owner, home_id = e.home}) end
end)
msix.on("online.home.sold", function(e, info)
  if type(e) ~= "table" or type(info) ~= "table" or info.source ~= "online.property" then return end
  if type(e.sale) ~= "string" or type(e.from) ~= "string" or type(e.to) ~= "string" or type(e.home_id) ~= "string" or e.from == e.to then return end
  move_out(e)
end)
-- What was cut off, one a turn. A gameplay.toml from before 1.1.1 does not grant "timers": then the next change does it.
if not pcall(function()
  msix.timer.every(1000, function()
    local t = msix.time.now_ms()
    for _, m in pairs(moving) do
      if t >= m.at then
        local ok, err = pcall(m.e.to and move_out or clear_out, m.e)
        if not ok then msix.log.warn("furniture: sale", m.e.sale, "is tried again:", tostring(err)) end
        return
      end
    end
    for owner, at in pairs(unpaid) do
      if t >= at then
        if not session_of[owner] then unpaid[owner] = nil; return end
        local ok, layout, home = pcall(settle, owner)
        local r = ok and layout and room_of(owner)
        if r and r.owner == owner and r.home == home then broadcast(owner, home, layout, r) end
        return
      end
    end
  end)
end) then msix.log.warn("furniture: grant \"timers\" to online.furniture in gameplay.toml, so an interrupted purchase is finished at once") end
local function gone(e)
  for id, s in pairs(session_of) do
    if s == e.session then session_of[id] = nil; present[id] = nil; built[id] = nil; unpaid[id] = nil; edits[id] = nil; last_change[id] = nil; last_sync[id] = nil end
  end
end
msix.on("session.character_deactivated", gone)
msix.on("session.closed", gone)

--- How many pieces a home of a character holds (for a resource that depends on online.furniture, e.g. a Furniture row).
msix.exports.define("count", function(owner, home)
  if type(owner) ~= "string" or type(home) ~= "string" then return 0 end
  return #load(owner, home).pieces
end)

msix.log.info("furniture:", #PIECES, "pieces in the catalogue,", MAX, "a home,", PRICED and "priced" or "free")
