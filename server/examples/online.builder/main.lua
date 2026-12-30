-- online.builder: buy a lot in the open world and build your own house on it (ui/builder, opened with /build or E at the lot).
--   * a house is one small document (plan.lua, docs/developers/BUILDER.md), kept as its canonical text with the lot
--     ("lot:<id>"). No list of pieces is stored or sent: every game builds the same pieces from the same text.
--   * nothing from a page or a game is trusted. Save: only the owner, only in build mode at the lot, the text is read, checked against
--     every rule of plan.lua (inside the lot, sizes, known kinds, doors, stairs, the piece limit) and written in canonical form.
--   * money: a lot's price, and piece_price for each piece on Save (the difference to the last save). What is to be paid is
--     written down first ("pending:<character>") and lands in the same write as what it buys, so a call that is cut off, a
--     stop or a store that refuses a write takes and gives everything once.
--   * players near a lot get its house as the game event online.builder.houses in parts (one event holds 4 KB), nearest first, one
--     house a turn; online.builder.gone takes it away. Doors that stand open are kept in memory and told to everyone who has the house.
--   * a plan slot keeps an unfinished drawing (up to plan_slots); a share code gives a drawing to others on this server.
--   * online.furniture hears who is at which built house (event online.builder.room) and furnishes it like any other home.
--
-- Page methods (ui.call gives the caller; a text longer than one message goes in parts):
--   online.builder.session {}                    the lot you stand at: price or house, your slots, money, limits
--   online.builder.buy {} .sell {} .lock {mode}  .near {} .friend {session, add} | {id}
--   online.builder.build {} .done {}             build mode: the game gets online.builder.edit
--   online.builder.doc {part}                    the saved house's text
--   online.builder.part {id, part, parts, text}  a drawing on its way up, then one of:
--   online.builder.save {id, floor}  .plan_save {slot, id}  .export {id}
--   online.builder.plan_load {slot, part}  .plan_delete {slot}  .import {code, part}
-- From the game: online.builder.begin {} (its key at a lot), online.builder.door {lot, level, x, y, d, open}.
local P = require("plan")
local cfg = msix.config or {}
local array = msix.json and msix.json.array or function(t) return t or {} end
local function clamp(v, lo, hi, d)
  v = tonumber(v)
  if not v or v ~= v then return d end
  return math.max(lo, math.min(hi, v))
end
local function whole(v, lo, hi, d) return math.floor(clamp(v, lo, hi, d)) end
local ON = cfg.enabled == true
local CURRENCY = type(cfg.currency) == "string" and cfg.currency or "USD"
local BANK = cfg.payment ~= "cash"
local PIECE_PRICE, REFUND, SELL = whole(cfg.piece_price, 0, 100000, 25), whole(cfg.refund_percent, 0, 100, 80), whole(cfg.sell_percent, 0, 100, 60)
local MAX_LOTS, SLOTS, FRIENDS = whole(cfg.max_lots, 1, 50, 1), whole(cfg.plan_slots, 1, 6, 6), whole(cfg.max_friends, 0, 16, 8)
local CELL, SEND_M, LEAVE_M, FLOOR_M = clamp(cfg.cell_m, 1, 4, 3), clamp(cfg.send_m, 50, 600, 220), clamp(cfg.leave_m, 30, 300, 80), clamp(cfg.floor_range_m, 1, 30, 8)
local FORGET_M = SEND_M + 40
local LOCKS = {owner = true, friends = true, open = true}
local LOCK = LOCKS[cfg.default_lock or ""] and cfg.default_lock or "owner"
local PAGE = "builder"
local TEXT_PART = 2300   -- of a document in one message: with its quotes escaped and the rest of the message well under 4096 bytes
local MAX_PARTS = 6
local AT_LOT_M = 12      -- this near to the lot's border counts as at the lot
local TICK_MS = 500
local SHARES = 10        -- codes one character keeps; an older one is dropped
local SHARE_S = 180 * 86400
local now = msix.time.now_ms

local function dollars(n)
  local out = tostring(math.floor(math.abs(n))):reverse():gsub("(%d%d%d)", "%1,"):reverse():gsub("^,", "")
  return (n < 0 and "-$" or "$") .. out
end
local function plain(v, most)  -- a name or a label: printable, trimmed, short
  if type(v) ~= "string" then return nil end
  v = v:gsub("[%c<>~]", ""):gsub("^%s+", ""):gsub("%s+$", "")
  while #v > most do v = v:sub(1, (utf8.offset(v, -1) or #v) - 1) end
  return v ~= "" and utf8.len(v) and v or nil
end

-- ---- the lots ----------------------------------------------------------------------------------------------------------------
local lots = {}      -- id -> {id, label, x, y, z, heading, w, h, price, made (by /lot)}
local records = {}   -- id -> {rev, owner, name, price, at, lock, friends = {{id, name}}, house = {text, floor, pieces, paid}, hold}
local order = {}     -- ids, sorted
local function read_lot(t, made)
  local ok = type(t) == "table" and type(t.id) == "string" and t.id:match("^[a-z0-9%-]+$") and #t.id <= 32 and plain(t.label or t.id, 32)
  for _, k in ipairs({"x", "y", "z"}) do ok = ok and type(t[k]) == "number" and t[k] == t[k] and math.abs(t[k]) < 100000 end
  local w, h = math.tointeger(t.w), math.tointeger(t.h)
  if not ok or not w or not h or w < P.LIMITS.lot_min or h < P.LIMITS.lot_min or w > P.LIMITS.lot_max or h > P.LIMITS.lot_max then return nil end
  return {id = t.id, label = plain(t.label or t.id, 32), x = t.x, y = t.y, z = t.z, heading = (tonumber(t.heading) or 0) % 360, w = w, h = h,
          price = whole(t.price, 0, 100000000, 0), made = made or nil}
end
local function resort()
  order = {}
  for id in pairs(lots) do order[#order + 1] = id end
  table.sort(order)
end
-- Lot metres (right of and away from the front left corner) <-> the world. A heading is clockwise degrees from +y, as a pose has it.
local function to_world(lot, u, v)
  local a = math.rad(lot.heading)
  return lot.x + u * math.cos(a) + v * math.sin(a), lot.y - u * math.sin(a) + v * math.cos(a)
end
local function to_lot(lot, x, y)
  local a, dx, dy = math.rad(lot.heading), x - lot.x, y - lot.y
  return dx * math.cos(a) - dy * math.sin(a), dx * math.sin(a) + dy * math.cos(a)
end
--- How far a pose is from the lot's border on the ground (0 inside it).
local function away(lot, p)
  if math.abs(p.x - lot.x) > 1000 or math.abs(p.y - lot.y) > 1000 then return 1000 end
  local u, v = to_lot(lot, p.x, p.y)
  local du, dv = math.max(0, -u, u - lot.w * CELL), math.max(0, -v, v - lot.h * CELL)
  return math.sqrt(du * du + dv * dv)
end
local function store_lot(id, r, more)
  more = more or {}
  more["lot:" .. id] = r
  msix.store.set_many(more)
  records[id] = r
end
local function again(r)  -- a record to change and store: the one in memory stays until the write is through
  local c = {}
  for k, v in pairs(r) do c[k] = v end
  c.rev = r.rev + 1
  c.friends = array()
  for n, f in ipairs(r.friends or {}) do c.friends[n] = f end
  return c
end
local function blank(rev) return {rev = rev, lock = LOCK, friends = array()} end
local function keys_of(prefix, fn)
  local cursor
  repeat
    local page = msix.store.keys({prefix = prefix, cursor = cursor, limit = 500})
    for _, k in ipairs(page.keys) do fn(k) end
    cursor = page.next_cursor
  until not cursor
end
local function load_lots()
  for _, t in ipairs(type(cfg.lots) == "table" and cfg.lots or {}) do
    local l = read_lot(t)
    if not l or lots[l.id] then msix.log.warn("builder: a [[lots]] entry needs its own id (a-z 0-9 -), x, y, z, and w and h from 4 to 16:", tostring(type(t) == "table" and t.id))
    else lots[l.id] = l end
  end
  keys_of("site:", function(k)
    local l = read_lot(msix.store.get(k), true)
    if l and not lots[l.id] then lots[l.id] = l end
  end)
  resort()
  for _, id in ipairs(order) do
    local r = msix.store.get("lot:" .. id)
    records[id] = type(r) == "table" and type(r.rev) == "number" and r or blank(0)
  end
end

-- ---- players -------------------------------------------------------------------------------------------------------------------
local players = {}      -- session -> {id, name, seen = {lot -> rev}, room, prompt = {}}
local session_of = {}   -- character -> session
local building = {}     -- lot -> {id, session, at}
local open_doors = {}   -- lot -> {["level,x,y,d"] = true}
local function pose(session)
  local ok, p = pcall(msix.world.player_pose, {session = session})
  return ok and type(p) == "table" and tonumber(p.x) and tonumber(p.y) and tonumber(p.z) and p or nil
end
local function send(session, name, data)
  local ok, err = pcall(msix.ui.send, {session = session, name = name, data = data})
  if not ok then msix.log.warn("builder:", name, "not sent to", session, tostring(err)) end
  return ok
end
local function notify(session, text) send(session, "online.notify", {text = text}) end
local function owned(id)
  local n = 0
  for _, r in pairs(records) do if r.owner == id or r.hold == id then n = n + 1 end end
  return n
end
local function may_open(r, id)
  if r.lock == "open" or r.owner == id then return true end
  if r.lock == "friends" then for _, f in ipairs(r.friends or {}) do if f.id == id then return true end end end
  return false
end
--- The lot a character is at: the nearest within AT_LOT_M, their own first. Build mode keeps its lot.
local function lot_at(session, id)
  local p = pose(session)
  if not p then return nil end
  for lot, b in pairs(building) do if b.id == id and lots[lot] then return lots[lot], p end end
  local best, near
  for _, lot in ipairs(order) do
    local d = away(lots[lot], p)
    if d <= AT_LOT_M and math.abs(p.z - lots[lot].z) <= 30 then
      if records[lot].owner == id then d = d - 1000 end
      if not near or d < near then best, near = lots[lot], d end
    end
  end
  return best, p
end

-- ---- what everyone near sees ------------------------------------------------------------------------------------------------------
local function base_of(lot) return {x = lot.x, y = lot.y, z = lot.z, h = lot.heading} end
local function cut(text)
  local parts = {}
  for at = 1, math.max(1, #text), TEXT_PART do parts[#parts + 1] = text:sub(at, at + TEXT_PART - 1) end
  return parts
end
local function open_list(id)
  local out = array()
  for k in pairs(open_doors[id] or {}) do
    local level, x, y, d = k:match("^(%d),(%-?%d+),(%-?%d+),(%a)$")
    if #out < 40 then out[#out + 1] = {tonumber(level), tonumber(x), tonumber(y), d} end
  end
  return out
end
local function send_house(session, st, id)
  local lot, r = lots[id], records[id]
  local parts = cut(r.house.text)
  for n, text in ipairs(parts) do
    local data = {lot = id, rev = r.rev, part = n, parts = #parts, base = base_of(lot), w = lot.w, h = lot.h, cell = CELL, floor = r.house.floor, doc = text}
    if n == 1 then data.lock, data.may, data.open = r.lock, may_open(r, st.id), open_list(id) end
    if not send(session, "online.builder.houses", data) then return end
  end
  st.seen[id] = r.rev
end
-- The house of a lot changed: whoever has it gets the new one at their next turn; it is taken away where there is none any more.
local function changed(id)
  local r = records[id]
  for session, st in pairs(players) do
    if st.seen[id] and not (r and r.house) then
      st.seen[id] = nil
      send(session, "online.builder.gone", {lot = id})
    end
  end
end
local function blips(session, st)
  if cfg.blips == false then return end
  local out = array()
  for _, id in ipairs(order) do
    local r, l = records[id], lots[id]
    local kind = r.owner == st.id and "home" or not r.owner and not r.hold and "home_sale" or nil
    if kind and #out < 40 then
      local x, y = to_world(l, l.w * CELL / 2, 0)
      out[#out + 1] = {id = id, kind = kind, x = x, y = y, z = l.z}
    end
  end
  send(session, "online.blips", {layer = "online_builder", blips = out})
end
local function all_blips() for session, st in pairs(players) do blips(session, st) end end

-- E at the front of a lot: buy it, or build on your own.
local interact = msix.interact
local function prompt(session, st, id, want)
  if not interact or st.prompt[id] == (want or nil) then return end
  local l = lots[id]
  local ok, yes
  if want and l then
    local x, y = to_world(l, l.w * CELL / 2, 0)
    ok, yes = pcall(interact.show, {session = session, id = "lot:" .. id, x = x, y = y, z = l.z, radius = 5, title = l.label,
                                    options = {{id = "open", label = want == "buy" and "Lot for sale" or "Your lot"}}})
  else ok, yes = pcall(interact.hide, {session = session, id = "lot:" .. id}) end
  st.prompt[id] = want and ok and yes and want or nil
end

-- ---- money ----------------------------------------------------------------------------------------------------------------------
-- pending:<character> = {kind, lot, key, cash, bank, ...}: "buy" (the lot), "save" (house = what it pays for), "pay" (money coming back).
local PENDING = "pending:"
local unpaid = {}  -- character -> when to look at it again
local function balance(id, kind)
  local ok, a = pcall(msix.economy.balance, {character_id = id, currency = CURRENCY, kind = kind})
  return ok and type(a) == "table" and math.floor((tonumber(a.balance) or 0) / 100) or 0
end
local function funds(id) return balance(id, "cash"), BANK and balance(id, "bank") or 0 end
local function move(fn, id, d, kind, amount, suffix)
  return msix.economy[fn]({character_id = id, currency = CURRENCY, kind = kind, amount = amount * 100, reason = d.reason, request_key = d.key .. suffix})
end
local function drop(id, more)
  more = more or {}
  more[PENDING .. id] = false
  msix.store.set_many(more)
  unpaid[id] = nil
  pcall(msix.store.delete, PENDING .. id)
end
-- Finishes what a character has to pay or get. Every step may run twice: the economy answers a known request key without moving
-- money again, and what was bought is written together with the end of the record. Errors: insufficient_funds, failed.
local function settle(id)
  local d = msix.store.get(PENDING .. id)
  if type(d) ~= "table" then unpaid[id] = nil; return nil end
  unpaid[id] = now() + 5000
  if d.kind == "pay" then
    local ok, err = pcall(move, "grant", id, d, "cash", d.cash, "")
    if not ok then
      msix.log.warn("builder: paying", id, dollars(d.cash), "back is tried again:", tostring(err))
      error("busy: money you are owed is still on its way. Try again in a moment", 0)
    end
    drop(id)
    return d
  end
  local r = records[d.lot]
  local function free()  -- the lot kept for this buyer is for sale again
    if d.kind == "buy" and r and r.hold == id then
      local c = again(r)
      c.hold = nil
      drop(id, {["lot:" .. d.lot] = c})
      records[d.lot] = c
      all_blips()
    else drop(id) end
  end
  if not d.back then
    if d.cash > 0 then
      local ok, err = pcall(move, "take", id, d, "cash", d.cash, "")
      if not ok then
        free()
        if tostring(err):find("insufficient%-funds") then error("insufficient_funds: you need " .. dollars(d.cash + d.bank), 0) end
        error("failed: the payment did not go through. Nothing was charged", 0)
      end
    end
    if d.bank > 0 then
      local ok, err = pcall(move, "take", id, d, "bank", d.bank, ":bank")
      if not ok then
        d.back = tostring(err):find("insufficient%-funds") and "insufficient_funds: you need " .. dollars(d.cash + d.bank) or
                 "failed: the payment did not go through. Nothing was charged"
        msix.store.set(PENDING .. id, d)
      end
    end
  end
  -- The lot is not theirs any more (staff took it): what was paid goes back.
  if not d.back and not (r and lots[d.lot] and (d.kind == "buy" and r.hold == id or d.kind == "save" and r.owner == id)) then
    d.back, d.all = "failed: that lot is not yours any more. Nothing was charged", true
    msix.store.set(PENDING .. id, d)
  end
  if d.back then
    if d.cash > 0 then move("grant", id, d, "cash", d.cash, ":back") end
    if d.all and d.bank > 0 then move("grant", id, d, "bank", d.bank, ":back:bank") end
    free()
    error(d.back, 0)
  end
  local c = again(r)
  if d.kind == "buy" then
    c.hold, c.owner, c.name, c.price, c.at, c.lock, c.house = nil, id, d.name, d.cash + d.bank, os.time(), LOCK, nil
    c.friends = array()
  else c.house = d.house end
  drop(id, {["lot:" .. d.lot] = c})
  records[d.lot] = c
  if d.kind == "buy" then all_blips() end
  changed(d.lot)
  msix.log.info("builder:", id, d.kind == "buy" and "bought" or "built on", d.lot, "for", dollars(d.cash + d.bank))
  return d
end
local function note(id, d, more)  -- written down before anything moves
  d.key = "builder:" .. id .. ":" .. os.time() .. ":" .. msix.store.incr("serial", 1)
  more = more or {}
  more[PENDING .. id] = d
  unpaid[id] = now() + 5000
  msix.store.set_many(more)
end
local function settled(id)  -- nothing left over from before; a purchase that is refused now is simply off
  if not unpaid[id] then return end
  local ok, err = pcall(settle, id)
  if not ok and unpaid[id] then error(tostring(err):match("^[a-z_]+: ") and err or "busy: your last payment is still being worked on. Try again in a moment", 0) end
end
local function split(id, amount)
  local cash, bank = funds(id)
  if cash + bank < amount then error("insufficient_funds: you need " .. dollars(amount), 0) end
  local c = math.min(cash, amount)
  return c, amount - c
end

-- ---- who may do what ----------------------------------------------------------------------------------------------------------------
local buckets, last = {}, {}   -- character -> {tokens, at}; character -> {action -> at}
local function spend(id)  -- every page method: 30 at once, 10 a second after that
  local b, t = buckets[id] or {30, now()}, now()
  b[1] = math.min(30, b[1] + (t - b[2]) / 100)
  b[2] = t
  buckets[id] = b
  if b[1] < 1 then error("too_fast: wait a moment", 0) end
  b[1] = b[1] - 1
end
local function gate(id, what, ms)
  local mine, t = last[id] or {}, now()
  last[id] = mine
  if mine[what] and t - mine[what] < ms then error("too_fast: wait a moment", 0) end
  mine[what] = t
end
local function need_lot(call)
  local lot, p = lot_at(call.session, call.character_id)
  if not lot then error("not_here: go to a lot first", 0) end
  return lot, records[lot.id], p
end
local function own_lot(call)
  local lot, r, p = need_lot(call)
  if r.owner ~= call.character_id then error("not_owner: this lot is not yours", 0) end
  return lot, r, p
end
local function number(v, lo, hi)
  v = math.tointeger(v)
  if not v or v < lo or v > hi then error("invalid: that did not work", 0) end
  return v
end
local function part_of(text, part)
  local parts = cut(text)
  part = number(part or 1, 1, #parts)
  return {part = part, parts = #parts, text = parts[part]}
end

-- ---- build mode -------------------------------------------------------------------------------------------------------------------
local function end_build(id, why)
  local b = building[id]
  if not b then return end
  building[id] = nil
  if players[b.session] then
    send(b.session, "online.builder.edit", {})
    if why then pcall(msix.ui.emit, {to = b.session, name = "online.builder.closed", data = {text = why}}) end
  end
end
local function begin(session, id)
  if not lot_at(session, id) then error("not_here: go to a lot first. Lots for sale are on the map", 0) end
  if not send(session, "online.page.open", {page = PAGE}) then error("failed: the builder did not open", 0) end
  return {opening = true}
end
local function slots_of(id)
  local out = array()
  for n = 1, SLOTS do
    local s = msix.store.get("plan:" .. id .. ":" .. n)
    out[n] = type(s) == "table" and type(s.text) == "string" and {slot = n, pieces = s.pieces, rooms = s.rooms, floors = s.floors} or {slot = n}
  end
  return out
end
local function session(call)
  local id = call.character_id
  if unpaid[id] then pcall(settled, id) end
  local lot, r = need_lot(call)
  local cash, bank = funds(id)
  local mine, h = r.owner == id, r.house
  local out = {lot = {id = lot.id, label = lot.label, w = lot.w, h = lot.h, cell = CELL, price = lot.price, price_text = lot.price > 0 and dollars(lot.price) or "Free"},
               state = mine and "mine" or (r.owner or r.hold) and "taken" or "free", owner = r.name, cash = cash, bank = bank, money_text = dollars(cash + bank),
               prices = {piece = PIECE_PRICE, refund = REFUND}, limit = P.LIMITS.pieces, can_buy = owned(id) < MAX_LOTS, building = building[lot.id] ~= nil and mine}
  if mine then
    local paid = h and h.paid or 0
    out.lock, out.max_friends, out.slots = r.lock, FRIENDS, slots_of(id)
    out.friends = array()
    for n, f in ipairs(r.friends or {}) do out.friends[n] = {id = f.id, name = f.name} end
    out.sale = math.floor((r.price or 0) * SELL / 100) + math.floor(paid * REFUND / 100)
    out.house = h and {rev = r.rev, pieces = h.pieces, paid = h.paid, floor = h.floor, parts = #cut(h.text)} or nil
  end
  return out
end
local function build(call)
  local lot, r = own_lot(call)
  gate(call.character_id, "build", 500)
  building[lot.id] = {id = call.character_id, session = call.session, at = now()}
  local cash, bank = funds(call.character_id)
  send(call.session, "online.builder.edit", {lot = lot.id, label = lot.label, base = base_of(lot), w = lot.w, h = lot.h, cell = CELL,
    floor = r.house and r.house.floor or nil, rev = r.rev, prices = {piece = PIECE_PRICE}, cash = cash + bank, limit = P.LIMITS.pieces})
  return session(call)
end
local function done(call)
  for id, b in pairs(building) do if b.id == call.character_id then end_build(id) end end
  return {done = true}
end

-- ---- texts on their way up ----------------------------------------------------------------------------------------------------------
local up = {}  -- character -> {id, parts, got, n, bytes}
local function part(call)
  local p, who = call.params, call.character_id
  if type(p.id) ~= "string" or not p.id:match("^[%w%-]+$") or #p.id > 32 or type(p.text) ~= "string" then error("invalid: that did not work", 0) end
  local parts = number(p.parts, 1, 8)
  local n = number(p.part, 1, parts)
  local u = up[who]
  if not u or u.id ~= p.id or u.parts ~= parts then u = {id = p.id, parts = parts, got = {}, n = 0, bytes = 0}; up[who] = u end
  if not u.got[n] then u.n = u.n + 1 else u.bytes = u.bytes - #u.got[n] end
  u.got[n], u.bytes = p.text, u.bytes + #p.text
  if u.bytes > P.LIMITS.bytes then up[who] = nil; error("invalid: that drawing is too big", 0) end
  return {part = n}
end
local function uploaded(call)
  local u = up[call.character_id]
  if not u or u.id ~= call.params.id or u.n ~= u.parts then error("invalid: the drawing did not arrive. Try again", 0) end
  local doc, text = P.read(table.concat(u.got))
  if not doc then
    msix.log.warn("builder: a drawing of", call.character_id, "was refused:", text)
    error("invalid: that drawing cannot be read", 0)
  end
  return doc, text
end

-- ---- save ----------------------------------------------------------------------------------------------------------------------------
local saves = {}  -- character -> {id, result}: the same request again gets the same answer
local function save(call)
  local id, p = call.character_id, call.params
  if saves[id] and saves[id].id == p.id and type(p.id) == "string" then return saves[id].result end
  settled(id)
  local lot, r, at = own_lot(call)
  local b = building[lot.id]
  if not b or b.id ~= id then error("not_building: open build mode first", 0) end
  if away(lot, at) > LEAVE_M then error("not_here: go back to your lot", 0) end
  gate(id, "save", 1000)
  local level = tonumber(p.floor)
  if not level or level ~= level or math.abs(level - lot.z) > FLOOR_M then error("invalid: the ground is not ready yet. Try again", 0) end
  level = math.floor(level * 1000 + 0.5) / 1000
  local doc, text = uploaded(call)
  local A = P.analyse(doc)
  local wrong = P.issues(doc, lot.w, lot.h, A)[1]
  if wrong then error(("problems: %s %d %d %d"):format(wrong.code, wrong.level, wrong.x, wrong.y), 0) end
  local pieces, h = P.pieces(doc, A), r.house
  local paid, worth = h and h.paid or 0, pieces * PIECE_PRICE
  local house = pieces > 0 and {text = text, floor = level, pieces = pieces, paid = worth} or nil
  local charged = worth - paid
  if (h == nil) == (house == nil) and (not h or h.text == text and h.floor == level) and charged == 0 then charged = 0
  elseif charged > 0 then
    local cash, bank = split(id, charged)
    note(id, {kind = "save", lot = lot.id, cash = cash, bank = bank, reason = "house:" .. lot.id, house = house})
    settle(id)
  else
    local back = math.floor(-charged * REFUND / 100)
    local c = again(r)
    c.house, charged = house, -back
    if back > 0 then
      note(id, {kind = "pay", lot = lot.id, cash = back, bank = 0, reason = "house refund:" .. lot.id}, {["lot:" .. lot.id] = c})
      records[lot.id] = c
      pcall(settle, id)  -- the timer goes on with it when this fails
    else store_lot(lot.id, c) end
    changed(lot.id)
  end
  local doors = open_doors[lot.id]
  if doors then  -- a door that is gone does not stand open
    local there = {}
    for n, l in ipairs(doc.levels) do for _, o in ipairs(l.openings) do there[("%d,%d,%d,%s"):format(n - 1, o.x, o.y, o.d)] = P.is_door(o.k) end end
    for k in pairs(doors) do if not there[k] then doors[k] = nil end end
  end
  up[id] = nil
  local cash, bank = funds(id)
  local now_r = records[lot.id]
  local result = {rev = now_r.rev, pieces = pieces, paid = now_r.house and now_r.house.paid or 0, charged = charged, cash = cash, bank = bank,
                  money_text = dollars(cash + bank), text = charged > 0 and "Saved. " .. dollars(charged) .. " paid." or charged < 0 and "Saved. " .. dollars(-charged) .. " back." or "Saved."}
  saves[id] = {id = p.id, result = result}
  return result
end

-- ---- the lot --------------------------------------------------------------------------------------------------------------------------
local function buy(call)
  local id = call.character_id
  settled(id)
  local lot, r = need_lot(call)
  if r.owner == id then return session(call) end
  if r.owner or r.hold then error("taken: somebody was faster", 0) end
  if owned(id) >= MAX_LOTS then error("limit: you own " .. (MAX_LOTS == 1 and "a lot" or MAX_LOTS .. " lots") .. " already", 0) end
  gate(id, "buy", 1000)
  local cash, bank = split(id, lot.price)
  local c = again(r)
  c.hold = id
  note(id, {kind = "buy", lot = lot.id, cash = cash, bank = bank, reason = "lot:" .. lot.id, name = plain(call.display_name or call.name, 32)}, {["lot:" .. lot.id] = c})
  records[lot.id] = c
  settle(id)
  return session(call)
end
local function clear_lot(id, owner, pay, reason)  -- the lot is for sale again; `pay` dollars go to its owner
  end_build(id, "This lot was sold")
  local c = blank(records[id].rev + 1)
  if pay > 0 then
    note(owner, {kind = "pay", lot = id, cash = pay, bank = 0, reason = reason .. id}, {["lot:" .. id] = c})
    records[id] = c
    pcall(settle, owner)
  else store_lot(id, c) end
  open_doors[id] = nil
  changed(id)
  all_blips()
  msix.emit("online.builder.sold", {lot = id, home = "lot:" .. id, owner = owner, sale = "builder:" .. id .. ":" .. c.rev})
end
local function sell(call)
  local id = call.character_id
  settled(id)
  local lot, r = own_lot(call)
  gate(id, "sell", 1000)
  local pay = math.floor((r.price or 0) * SELL / 100) + math.floor((r.house and r.house.paid or 0) * REFUND / 100)
  clear_lot(lot.id, id, pay, "lot sale:")
  msix.log.info("builder:", id, "sold", lot.id, "for", dollars(pay))
  return {sold = true, paid = pay, text = "Sold for " .. dollars(pay) .. "."}
end
local function lock_changed(lot)
  local r = records[lot.id]
  for session_, st in pairs(players) do
    if st.seen[lot.id] then send(session_, "online.builder.lock", {lot = lot.id, lock = r.lock, may = may_open(r, st.id)}) end
  end
end
-- A change of the lock or the friends does not make a new house: the rev stays, so nobody gets the house again.
local function keep_rev(r) local c = again(r); c.rev = r.rev; return c end
local function lock(call)
  local lot, r = own_lot(call)
  if not LOCKS[call.params.mode] then error("invalid: that did not work", 0) end
  gate(call.character_id, "lock", 150)  -- a quick second press goes on to the next one
  local c = keep_rev(r)
  c.lock = call.params.mode
  store_lot(lot.id, c)
  lock_changed(lot)
  return {lock = c.lock}
end
local function near(call)
  local lot, r = own_lot(call)
  local out, known = array(), {[r.owner] = true}
  for _, f in ipairs(r.friends) do known[f.id] = true end
  for session_, st in pairs(players) do
    local p = not known[st.id] and #out < 12 and pose(session_)
    if p and away(lot, p) <= 40 then out[#out + 1] = {session = session_, name = st.name} end
  end
  table.sort(out, function(a, b) return a.name < b.name end)
  return {players = out}
end
local function friend(call)
  local lot, r = own_lot(call)
  local q, c = call.params, keep_rev(r)
  gate(call.character_id, "friend", 300)
  if type(q.session) == "string" then
    local st = players[q.session]
    local p = st and pose(q.session)
    if not p or away(lot, p) > 40 then error("not_found: they are not here any more", 0) end
    if st.id == r.owner then error("invalid: that is you", 0) end
    for _, f in ipairs(c.friends) do if f.id == st.id then return session(call) end end
    if #c.friends >= FRIENDS then error("limit: " .. FRIENDS .. " friends at most", 0) end
    c.friends[#c.friends + 1] = {id = st.id, name = st.name}
    notify(q.session, "You can open the doors at ~y~" .. lot.label .. "~s~ now.")
  else
    for n, f in ipairs(c.friends) do if f.id == q.id then table.remove(c.friends, n) break end end
  end
  store_lot(lot.id, c)
  lock_changed(lot)
  return session(call)
end

-- ---- drawings: six slots and share codes -----------------------------------------------------------------------------------------------
local function count_rooms(doc) local n = 0; for _, L in ipairs(P.analyse(doc)) do n = n + #L.rooms end; return n end
local function plan_key(call) return "plan:" .. call.character_id .. ":" .. number(call.params.slot, 1, SLOTS) end
local function plan_save(call)
  local key = plan_key(call)
  gate(call.character_id, "plan", 500)
  local doc, text = uploaded(call)
  msix.store.set(key, {text = text, pieces = P.pieces(doc), rooms = count_rooms(doc), floors = #doc.levels, at = os.time()})
  up[call.character_id] = nil
  return {slots = slots_of(call.character_id)}
end
local function plan_load(call)
  local s = msix.store.get(plan_key(call))
  if type(s) ~= "table" or type(s.text) ~= "string" then error("not_found: this slot is empty", 0) end
  return part_of(s.text, call.params.part)
end
local function plan_delete(call)
  msix.store.delete(plan_key(call))
  return {slots = slots_of(call.character_id)}
end
local LETTERS = "ABCDEFGHJKMNPQRSTUVWXYZ23456789"
local function export(call)
  local id = call.character_id
  gate(id, "export", 1000)
  local _, text = uploaded(call)
  local list = msix.store.get("shares:" .. id)
  list = type(list) == "table" and list or {}
  for _, code in ipairs(list) do  -- the same drawing keeps its code
    local s = msix.store.get("share:" .. code)
    if type(s) == "table" and s.text == text then return {code = code} end
  end
  local code
  for _ = 1, 20 do
    code = ""
    for n = 1, 8 do local k = math.random(#LETTERS); code = code .. LETTERS:sub(k, k) .. (n == 4 and "-" or "") end
    if msix.store.set("share:" .. code, {text = text, by = id, at = os.time()}, {ttl_s = SHARE_S, if_absent = true}) then break end
    code = nil
  end
  if not code then error("failed: no code was made. Try again", 0) end
  local kept = array()
  for _, c in ipairs(list) do kept[#kept + 1] = c end
  kept[#kept + 1] = code
  while #kept > SHARES do msix.store.delete("share:" .. table.remove(kept, 1)) end
  msix.store.set("shares:" .. id, kept)
  up[id] = nil
  return {code = code}
end
local function import(call)
  local code = type(call.params.code) == "string" and #call.params.code <= 40 and call.params.code:upper():gsub("[^A-Z0-9]", "") or ""
  if #code ~= 8 then error("not_found: a code has 8 letters and numbers", 0) end
  local s = msix.store.get("share:" .. code:sub(1, 4) .. "-" .. code:sub(5))
  local doc, text
  if type(s) == "table" then doc, text = P.read(s.text) end  -- written by an older version, or not by us: read like anything else
  if not doc then error("not_found: no drawing has this code", 0) end
  return part_of(text, call.params.part)
end
local function doc_(call)
  local _, r = own_lot(call)
  if not r.house then error("not_found: nothing is built here yet", 0) end
  local out = part_of(r.house.text, call.params.part)
  out.rev = r.rev
  return out
end

-- ---- doors ----------------------------------------------------------------------------------------------------------------------------
local plans = {}  -- lot -> {rev, doc, A}: the document read once per rev
local function plan_of(id)
  local r = records[id]
  if not r or not r.house then return nil end
  if not plans[id] or plans[id].text ~= r.house.text then
    local doc = P.read(r.house.text)
    if not doc then return nil end
    plans[id] = {text = r.house.text, doc = doc, A = P.analyse(doc)}
  end
  return plans[id]
end
local function door(call)
  local q, id = call.params, call.character_id
  local lot = type(q.lot) == "string" and lots[q.lot]
  local plan = lot and plan_of(q.lot)
  if not plan or type(q.open) ~= "boolean" or (q.d ~= "h" and q.d ~= "v") then error("not_found: there is no door", 0) end
  local level = number(q.level, 0, #plan.doc.levels - 1)
  local x, y, found = number(q.x, -40, 40), number(q.y, -40, 40), nil
  for _, o in ipairs(plan.doc.levels[level + 1].openings) do if o.x == x and o.y == y and o.d == q.d and P.is_door(o.k) and o.k ~= "door.way" then found = o end end
  local p = found and pose(call.session)
  if not p then error("not_found: there is no door", 0) end
  local u, v = to_lot(lot, p.x, p.y)
  local du, dv = u - (x + (q.d == "h" and 0.5 or 0)) * CELL, v - (y + (q.d == "v" and 0.5 or 0)) * CELL
  if du * du + dv * dv > 25 or math.abs(p.z - records[q.lot].house.floor - level * 3) > 4 then error("not_here: go to the door", 0) end
  gate(id, "door", 250)
  if q.open and not may_open(records[q.lot], id) then
    -- The lock is on the outside doors, and nobody is locked in.
    local L = plan.A[level + 1]
    local a, b = P.room_at(L, P.side_cell(found, 0)), P.room_at(L, P.side_cell(found, 1))
    local inside = P.room_at(plan.A[1], math.floor(u / CELL), math.floor(v / CELL))
    if (a == nil) ~= (b == nil) and not inside then error("locked: this door is locked", 0) end
  end
  local key = ("%d,%d,%d,%s"):format(level, x, y, q.d)
  local doors = open_doors[q.lot] or {}
  open_doors[q.lot] = doors
  if (doors[key] == true) ~= q.open then
    doors[key] = q.open or nil
    for session_, st in pairs(players) do
      if st.seen[q.lot] then send(session_, "online.builder.door", {lot = q.lot, level = level, x = x, y = y, d = q.d, open = q.open, by = session_ == call.session}) end
    end
  end
  return {open = q.open}
end

-- ---- furniture: who is at which built house ------------------------------------------------------------------------------------------------
local function room_for(id)
  local lot, r = lots[id], records[id]
  if not lot or not r or not r.owner or not r.house then return nil end
  local x, y = to_world(lot, lot.w * CELL / 2, lot.h * CELL / 2)
  return {home = "lot:" .. id, name = lot.label, owner = r.owner, inside = {x = x, y = y, z = r.house.floor},
          radius = math.sqrt(lot.w ^ 2 + lot.h ^ 2) * CELL / 2, below = 3, above = 9}
end
local function set_room(session, st, id)
  local room = id and room_for(id)
  local key = room and (id .. ":" .. room.owner .. ":" .. room.inside.z) or nil
  if st.room == key then return end
  st.room = key
  msix.emit("online.builder.room", {character_id = st.id, session = session, room = room})
end

-- ---- the turn: who is near what, unfinished money ------------------------------------------------------------------------------------------
local turn = 0  -- houses this turn may still send: a new house in a crowd goes out over a few turns
local function look(session, st)
  local p = pose(session)
  if not p then return end
  local next_id, nearest, at, at_d
  for _, id in ipairs(order) do
    local r, d = records[id], away(lots[id], p)
    if r.house and d <= SEND_M and st.seen[id] ~= r.rev and (not nearest or d < nearest) then next_id, nearest = id, d end
    if st.seen[id] and (d > FORGET_M or not r.house) then
      st.seen[id] = nil
      send(session, "online.builder.gone", {lot = id})
    end
    if r.house and d <= (st.at == id and 16 or 8) and (not at_d or d < at_d) then at, at_d = id, d end
    prompt(session, st, id, d <= 30 and (r.owner == st.id and "own" or not r.owner and not r.hold and "buy") or nil)
    local b = building[id]
    if b and b.session == session and d > LEAVE_M then end_build(id, "You left your lot") end
  end
  if next_id and turn > 0 then
    turn = turn - 1
    send_house(session, st, next_id)
  end
  st.at = at
  set_room(session, st, at)
end
local function arrive(session, id, name)
  if type(session) ~= "string" or type(id) ~= "string" then return end
  if session_of[id] and session_of[id] ~= session then players[session_of[id]] = nil end
  players[session] = {id = id, name = plain(name, 32) or "Player", seen = {}, prompt = {}}
  session_of[id] = session
  unpaid[id] = unpaid[id] or now() + 1000  -- something a stop interrupted
  blips(session, players[session])
end
local function leave(session)
  local st = players[session]
  if not st then return end
  for id, b in pairs(building) do if b.session == session then building[id] = nil end end
  if st.room then msix.emit("online.builder.room", {character_id = st.id, session = session}) end
  players[session] = nil
  if session_of[st.id] == session then session_of[st.id] = nil end
  buckets[st.id], last[st.id], up[st.id], saves[st.id] = nil, nil, nil, nil
end

-- ---- staff: /lot ----------------------------------------------------------------------------------------------------------------------
local function staff(session)
  local ok, st = pcall(msix.players.status, {session = session})
  if ok and type(st) == "table" then
    for _, role in ipairs(type(cfg.staff_roles) == "table" and cfg.staff_roles or {"owner"}) do if st.role == role then return true end end
  end
  local ok2, yes = pcall(msix.players.allowed, {session = session, permission = cfg.permission or "sixm.builder"})
  return ok2 and yes == true
end
local function line(l) return ("%s: %s, %d x %d, %s, x = %.2f, y = %.2f, z = %.2f, heading = %.1f"):format(l.id, l.label, l.w, l.h, dollars(l.price), l.x, l.y, l.z, l.heading) end
local USAGE = "lot here <w> <h> [label] | list | price <id> <dollars> | name <id> <label> | remove <id> [force]"
local function lot_command(args, invoker)
  local console = type(invoker) == "table" and invoker.console == true
  local s, from = args[1], 2
  if console and ({here = 1, list = 1, price = 1, name = 1, remove = 1})[s or ""] then s, from = nil, 1 end
  if not console and not (type(s) == "string" and staff(s)) then error("forbidden: only the server's owner (or a role with sixm.builder) makes lots", 0) end
  local what, a, b = args[from], args[from + 1], args[from + 2]
  if what == "here" then
    local p = s and pose(s)
    if not p then error("not-found: stand in the world where the lot shall be", 0) end
    local w, h = math.tointeger(tonumber(a)), math.tointeger(tonumber(b))
    if not w or not h or w < 4 or h < 4 or w > 16 or h > 16 then error("invalid: /lot here <w> <h> [label], 4 to 16 cells of " .. CELL .. " m each", 0) end
    local n = msix.store.incr("lot_serial", 1)
    while lots["lot-" .. n] do n = msix.store.incr("lot_serial", 1) end
    local l = {id = "lot-" .. n, label = plain(table.concat(args, " ", from + 3), 32) or "Lot " .. n, x = p.x, y = p.y, z = p.z,
               heading = (tonumber(p.heading) or 0) % 360, w = w, h = h, price = whole(cfg.new_lot_price, 0, 100000000, 50000)}
    l.x, l.y = to_world(l, -w * CELL / 2, 1)  -- you stand in the middle of its front, one metre outside
    local cx, cy = to_world(l, w * CELL / 2, h * CELL / 2)
    for _, id in ipairs(order) do
      local o = lots[id]
      local ox, oy = to_world(o, o.w * CELL / 2, o.h * CELL / 2)
      local room = (math.sqrt(w * w + h * h) + math.sqrt(o.w ^ 2 + o.h ^ 2)) * CELL / 2
      if (ox - cx) ^ 2 + (oy - cy) ^ 2 < room * room and math.abs(o.z - l.z) < 30 then error("too-close: " .. o.label .. " (" .. id .. ") is too near", 0) end
    end
    msix.store.set("site:" .. l.id, l)
    l.made = true
    lots[l.id], records[l.id] = l, blank(0)
    resort()
    all_blips()
    msix.log.info("builder: new lot", line(l))
    return "Made " .. line(l)
  elseif what == "list" then
    local out = {}
    for _, id in ipairs(order) do
      local r = records[id]
      out[#out + 1] = line(lots[id]) .. (r.owner and (", owned by " .. (r.name or r.owner) .. (r.house and (", " .. r.house.pieces .. " pieces") or "")) or ", for sale")
      msix.log.info("builder:", out[#out])
    end
    if #out == 0 then return "No lots yet. Stand in front of one and use /lot here 8 8 Bay View" end
    if #out > 8 then return #out .. " lots; the list is in the server's log" end
    return table.concat(out, "\n")
  end
  local l = lots[a or ""]
  if what ~= "price" and what ~= "name" and what ~= "remove" then error("invalid: " .. USAGE, 0) end
  if not l then error("not-found: no lot is called " .. tostring(a), 0) end
  if not l.made then error("invalid: " .. l.id .. " is in config.toml; change it there", 0) end
  local c = {}
  for k, v in pairs(l) do c[k] = v end
  if what == "remove" then
    local r = records[l.id]
    if r.hold then error("busy: somebody is buying it right now", 0) end
    if r.owner and b ~= "force" then error("owned: " .. (r.name or r.owner) .. " owns it. /lot remove " .. l.id .. " force pays them back in full", 0) end
    if r.owner then
      settled(r.owner)
      r = records[l.id]  -- it may have finished a save: what that cost goes back too
      clear_lot(l.id, r.owner, (r.price or 0) + (r.house and r.house.paid or 0), "lot removed:")
    end
    msix.store.delete_many({"site:" .. l.id, "lot:" .. l.id})
    for session, st in pairs(players) do prompt(session, st, l.id, nil) end
    lots[l.id], records[l.id] = nil, nil
    resort()
    all_blips()
    return "Removed " .. l.label
  end
  if what == "price" then
    c.price = math.tointeger(tonumber(b))
    if not c.price or c.price < 0 or c.price > 100000000 then error("invalid: /lot price <id> <dollars>", 0) end
  else
    c.label = plain(table.concat(args, " ", from + 2), 32)
    if not c.label then error("invalid: /lot name <id> <label>", 0) end
  end
  msix.store.set("site:" .. l.id, c)
  lots[l.id] = c
  return line(c)
end

-- ---- serving ----------------------------------------------------------------------------------------------------------------------------
local CODES = {}
for c in ("invalid not_found not_here not_owner not_building taken limit too_fast insufficient_funds problems locked busy failed unavailable"):gmatch("%S+") do CODES[c] = true end
local function serve(name, fn)
  local command = "builder-" .. name:gsub("_", "-")
  msix.commands.register(command, "UI method online.builder." .. name, function()
    local call = msix.ui.call()
    if not ON then return msix.ui.error("unavailable", "The house builder is off on this server") end
    if not call.character_id or not players[call.session] or players[call.session].id ~= call.character_id then
      return msix.ui.error("no_character", "Choose a character first")
    end
    call.params = type(call.params) == "table" and call.params or {}
    local ok, r = pcall(function() spend(call.character_id); return fn(call) end)
    if ok then return r end
    local code, text = tostring(r):match("^([a-z_]+): (.*)$")
    if code and CODES[code] then return msix.ui.error(code, text) end
    msix.log.error("builder:", name, "failed:", tostring(r))
    return msix.ui.error("failed", "That did not work. Try again")
  end)
  msix.ui.register_method({method = "online.builder." .. name, command = command})
end
for name, fn in pairs({session = session, buy = buy, sell = sell, lock = lock, near = near, friend = friend, build = build, done = done, doc = doc_,
                       part = part, save = save, plan_save = plan_save, plan_load = plan_load, plan_delete = plan_delete, export = export,
                       import = import, door = door, begin = function(call) return begin(call.session, call.character_id) end}) do serve(name, fn) end

if ON then
  msix.commands.register("build", "build <session>: open the house builder at the lot you stand at", function(args)
    local st = players[args[1] or ""]
    if not st then error("no-session: choose a character first", 0) end
    local ok, err = pcall(begin, args[1], st.id)
    return ok and "Opening the builder." or (tostring(err):gsub("^[a-z_]+: ", "") .. ".")
  end)
  msix.commands.register("lot", USAGE .. " (staff)", lot_command)
  load_lots()
  keys_of(PENDING, function(k) unpaid[k:sub(#PENDING + 1)] = now() + 1000 end)
  -- A lot kept for a buyer whose payment is not written down any more is free.
  for id, r in pairs(records) do
    if r.hold and type(msix.store.get(PENDING .. r.hold)) ~= "table" then local c = again(r); c.hold = nil; store_lot(id, c) end
  end
  msix.on("session.character_activated", function(e) if type(e) == "table" then arrive(e.session, e.character_id, e.name) end end)
  msix.on("session.character_deactivated", function(e) if type(e) == "table" then leave(e.session) end end)
  msix.on("session.closed", function(e) if type(e) == "table" then leave(e.session) end end)
  msix.on("interact.used", function(e, info)
    if type(e) ~= "table" or e.resource ~= msix.resource.id or type(info) == "table" and info.source ~= "host" then return end
    local st = players[e.session or ""]
    if st and tostring(e.id):sub(1, 4) == "lot:" then pcall(begin, e.session, st.id) end
  end)
  msix.on("resource.stop", function(e)
    if type(e) == "table" and e.id ~= nil and e.id ~= msix.resource.id then return end
    for session_ in pairs(players) do
      send(session_, "online.builder.edit", {})
      send(session_, "online.builder.gone", {lot = "*"})
    end
  end)
  -- online.furniture started after us: tell it again where everyone is.
  msix.on("resource.started", function(e) if type(e) == "table" and e.id == "online.furniture" then for _, st in pairs(players) do st.room = nil end end end)
  local ok, list = pcall(msix.session.list)
  for _, s in ipairs(ok and type(list) == "table" and list or {}) do
    if s.character_id and s.state ~= "suspended" then arrive(s.session, s.character_id, s.display_name) end
  end
  msix.timer.every(TICK_MS, function()
    turn = 16
    for session_, st in pairs(players) do look(session_, st) end
  end)
  msix.timer.every(1000, function()
    local t = now()
    for id, at in pairs(unpaid) do
      if t >= at then
        unpaid[id] = t + 5000
        local fine, err = pcall(settle, id)
        if not fine and unpaid[id] then msix.log.warn("builder: the payment of", id, "is tried again:", tostring(err)) end
        return
      end
    end
  end)
  msix.log.info("builder: ON:", #order, "lots,", dollars(PIECE_PRICE), "a piece,", P.LIMITS.pieces, "pieces a house")
  if #order == 0 then msix.log.info("builder: no lots yet; stand in front of one in the game and use /lot here 8 8 Bay View") end
else
  msix.log.info("builder: off (enabled = false in its config.toml)")
end

--- The built house a character is at, for resources that depend on online.builder: {home = "lot:<id>", name, owner, inside, radius, below, above} or nil.
msix.exports.define("room_of", function(id)
  local st = players[session_of[id or ""] or ""]
  return st and st.at and room_for(st.at) or nil
end)
--- A character's lots: {{id, label, built, pieces}}.
msix.exports.define("lots_of", function(id)
  local out = {}
  for _, l in ipairs(order) do local r = records[l]; if r.owner == id then out[#out + 1] = {id = l, label = lots[l].label, built = r.house ~= nil, pieces = r.house and r.house.pieces or 0} end end
  return out
end)
