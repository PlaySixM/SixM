-- online.dealer: the military vehicles site of the phone's SixM app. Pick a vehicle (item slot) and a colour (colour
-- slot), then "now" (delivered beside you) or "garage" (waiting at one of your homes' garages). Off until config
-- enabled = true: every method then answers msix.ui.error("unavailable").
--   * the phone draws fixed screens authored per release: the server answers ints, bools and stable ids, never text
--     the phone has to show (the sentences are for logs and the online.notify line).
--   * money: cash first, then the bank (payment = "cash_then_bank"), request keys "dealer:<character>:<key>" (and
--     ":bank"); the client's key makes a double press move money once: the same key gives the first answer again.
--   * the car: online.garage's grant export registers it in the character's garage (metadata.resource online.garage,
--     metadata.look the colour's look, metadata.colour the colour slot), so /pv-list shows it. A refused grant pays
--     the price back (keys + ":refund", ":bank:refund").
--   * a purchase a crash interrupted (paid, no car yet) is finished the next time the character plays, with the same
--     keys (store "pending:<character>"), so it is never charged twice.
--
-- UI methods (served by commands, msix.ui.call() gives the caller):
--   online.dealer.state {}  -> {enabled, cash, bank, cash_only, items = {{slot, model, price, air, garage}},
--                               homes = {{id, garage}}, cars, capacity}
--   online.dealer.buy {slot, colour, delivery = "now"|"garage", home?, key}
--                           -> {result = "bought", vehicle_id, delivery, delivered, cash, bank, price, slot, colour}
-- Errors: insufficient_funds, unavailable, invalid, too_fast, too_many (garage full), no_garage, failed, no_character.
-- UI event to the buyer: online.dealer.bought {slot, colour, delivery}; and an online.notify sentence.
local cfg = msix.config or {}
local ENABLED = cfg.enabled == true
local CURRENCY = type(cfg.currency) == "string" and cfg.currency or "USD"
local FROM_BANK = (cfg.payment or "cash_then_bank") ~= "cash"
local COOLDOWN = math.floor(math.max(0, math.min(60000, tonumber(cfg.action_cooldown_ms) or 2000)))
local RECORD_TTL = 30 * 24 * 3600   -- a finished request's answer is kept this long (seconds)
local MAX_SLOT = 5
local array = msix.json and msix.json.array or function(t) return t or {} end

local function garage(name, ...) return msix.resources.call("online.garage", name, ...) end

-- ---- the catalogue: config [[items]] and [[colours]] ---------------------------------------------------------------
local function slot_of(v)
  v = tonumber(v)
  if not v or v ~= v or v ~= math.floor(v) or v < 0 or v > MAX_SLOT then return nil end
  return v
end
local items_cache
local function items()
  if items_cache then return items_cache end
  local ok, models = pcall(msix.vehicles.models)
  if not ok or type(models) ~= "table" then
    msix.log.warn("dealer: the server's vehicle list could not be read:", tostring(models))
    return {list = {}, by = {}}
  end
  local list, by = {}, {}
  for _, it in ipairs(type(cfg.items) == "table" and cfg.items or {}) do
    local slot, price = type(it) == "table" and slot_of(it.slot), type(it) == "table" and tonumber(it.price)
    local model = type(it) == "table" and it.model
    if not slot or type(model) ~= "string" or not price or price <= 0 or price ~= math.floor(price) then
      msix.log.warn("dealer: an [[items]] entry is not valid (slot 0-5, model, a whole price): skipped")
    elseif by[slot] then
      msix.log.warn("dealer: slot", slot, "is named twice: kept the first")
    elseif not models[model] or models[model].support == "planned" then
      msix.log.info("dealer: slot", slot, model, "is not on the server's vehicle list: skipped")
    else
      local air = it.air == true
      local e = {slot = slot, model = model, price = math.floor(price), air = air, garage = it.garage == true and not air}
      by[slot] = e
      list[#list + 1] = e
    end
  end
  table.sort(list, function(a, b) return a.slot < b.slot end)
  items_cache = {list = list, by = by}
  return items_cache
end
local colours = {}
for _, c in ipairs(type(cfg.colours) == "table" and cfg.colours or {}) do
  local slot = type(c) == "table" and slot_of(c.slot)
  local look = type(c) == "table" and (c.look == nil and "" or c.look)
  if slot and type(look) == "string" and #look <= 2304 and look:match("^[%x;:,]*$") and not colours[slot] then
    colours[slot] = {slot = slot, look = look}
  else
    msix.log.warn("dealer: a [[colours]] entry is not valid (slot 0-5, look in the vehicle-look form): skipped")
  end
end

-- ---- money ---------------------------------------------------------------------------------------------------------
local function balance(id, kind)
  local ok, a = pcall(msix.economy.balance, {character_id = id, currency = CURRENCY, kind = kind})
  return ok and type(a) == "table" and math.floor((tonumber(a.balance) or 0) / 100) or 0
end
local function dollars(n)
  local s = tostring(math.floor(math.abs(n)))
  return "$" .. s:reverse():gsub("(%d%d%d)", "%1,"):reverse():gsub("^,", "")
end
local function move(fn, id, kind, amount, reason, key)
  return pcall(fn, {character_id = id, currency = CURRENCY, kind = kind, amount = amount * 100, reason = reason,
                    request_key = key})
end
local PENDING = "pending:"
-- Characters with an order to look at again: a call the server cut off (its time limit) or a refund the economy refused. Noted
-- before the money moves; the timer below goes on with it (resume), as a login does.
local unfinished, session_of = {}, {}  -- character -> when; character -> session
-- The request is first marked refunding, so a crash in between never lets a replay take the money again (a replayed
-- take with a used key takes nothing) and grant the car: a replay only re-issues these refunds (same keys, paid once).
local function refund(id, rec, parts)
  rec.state, rec.refund_parts = "refunding", parts
  msix.store.set(rec.store, rec)
  local function repay(kind, amount, suffix)
    if (amount or 0) > 0 and not move(msix.economy.grant, id, kind, amount, "dealer refund:" .. rec.model, rec.key .. suffix) then
      error("failed: your refund is on its way. It arrives in a moment.", 0)
    end
  end
  repay("cash", rec.cash, ":refund")
  if parts == "both" then repay("bank", rec.bank, ":bank:refund") end
  -- Retain the failed key. A replay after deletion could reuse a refunded debit to get a free car.
  rec.state, rec.error = "failed", "the purchase could not finish (your money was paid back)"
  msix.store.set(rec.store, rec, {ttl_s = RECORD_TTL})
  pcall(msix.store.delete, PENDING .. id)
end

-- ---- requests ------------------------------------------------------------------------------------------------------
local function record_key(id, key) return "req:" .. id .. ":" .. key end
local function key_arg(id, v)
  if math.type and math.type(v) == "integer" then v = string.format("%d", v)
  elseif type(v) == "number" and v == math.floor(v) and v >= 0 and v < 2^53 then v = string.format("%.0f", v) end
  if type(v) ~= "string" or v == "" or #v > 64 or not v:match("^[%w%-_.:]+$") then
    error("invalid: a request key (the phone's request serial, at most 64 characters) is needed", 0)
  end
  if #record_key(id, v) > 128 then error("invalid: the request key is too long", 0) end
  if v:match(":bank$") or v:match(":refund$") then error("invalid: reserved request key", 0) end
  return v
end

local function notify(session, text)
  if session then pcall(msix.ui.send, {session = session, name = "online.notify", data = {text = text}}) end
end

-- Takes the price (a replay with the same keys takes nothing twice), grants the car, stores the answer. rec is the
-- stored request: {state = "paying", id, key (economy key), store (store key), slot, colour, delivery, home?, model,
-- look, price, cash, bank}.
local function finish(id, rec, session)
  local ok, err = true, nil
  if rec.cash > 0 then ok, err = move(msix.economy.take, id, "cash", rec.cash, "dealer:" .. rec.model, rec.key) end
  if ok and rec.bank > 0 then
    ok, err = move(msix.economy.take, id, "bank", rec.bank, "dealer:" .. rec.model, rec.key .. ":bank")
    if not ok then refund(id, rec, "cash") end
  end
  if not ok then
    if rec.state ~= "failed" then pcall(msix.store.delete, rec.store) end
    pcall(msix.store.delete, PENDING .. id)
    local msg = tostring(err)
    if msg:find("insufficient%-funds") then
      error("insufficient_funds: you need " .. dollars(rec.price) .. (FROM_BANK and " (cash and bank together)" or " in cash"), 0)
    end
    if msg:find("amount%-limit") then error("unavailable: this price is over the server's transaction limit", 0) end
    error("failed: " .. msg, 0)
  end
  local granted, g = pcall(garage, "grant", id, {model = rec.model, look = rec.look, key = rec.key, colour = rec.colour,
                                                 session = rec.delivery == "now" and session or nil,
                                                 home = rec.delivery == "garage" and rec.home or nil})
  if not granted or type(g) ~= "table" or not g.vehicle_id then
    refund(id, rec, "both")
    msix.log.warn("dealer: the purchase of", rec.model, "by", id, "was refunded:", tostring(g))
    error("failed: " .. rec.error, 0)
  end
  rec.state = "done"
  rec.result = {result = "bought", vehicle_id = g.vehicle_id, delivery = rec.delivery, delivered = g.delivered == true,
                cash = balance(id, "cash"), bank = balance(id, "bank"), price = rec.price, slot = rec.slot, colour = rec.colour}
  msix.store.set(rec.store, rec, {ttl_s = RECORD_TTL})
  pcall(msix.store.delete, PENDING .. id)
  msix.log.info("dealer:", id, "bought", rec.model, "for", rec.price, "(" .. rec.cash .. " cash, " .. rec.bank .. " bank),",
                rec.delivery, g.vehicle_id)
  if session then
    pcall(msix.ui.emit, {to = session, name = "online.dealer.bought", data = {slot = rec.slot, colour = rec.colour, delivery = rec.delivery}})
    local where = rec.delivery == "garage" and "is parked at your chosen home." or "is parked beside you."
    if not g.delivered then
      where = g.active and "is stored. Request it from the SixM Menu." or
              "is stored. Use /pv-list and /pv-select to choose it, then request it."
    end
    notify(session, "Your ~b~" .. (g.label or rec.model) .. "~s~ " .. where)
  end
  return rec.result
end

local function stored_answer(rec)
  if rec.state == "done" and type(rec.result) == "table" then return rec.result end
  if rec.state == "failed" then error("failed: " .. tostring(rec.error), 0) end
end

local last_action = {}
local function gate(id)
  local t = msix.time.now_ms()
  if last_action[id] and t - last_action[id] < COOLDOWN then error("too_fast: wait a moment", 0) end
  last_action[id] = t
end
-- online.garage's refusals as the phone's codes.
local GARAGE_CODES = {full = "too_many", unsupported = "unavailable", ["no-session"] = "unavailable",
                      occupied = "unavailable", invalid = "invalid"}
local function garage_check(id, opts)
  local ok, err = pcall(garage, "check", id, opts)
  if ok then return end
  local msg = tostring(err)
  local code, text = msg:match("^([a-z][a-z%-]*): (.*)$")
  error((GARAGE_CODES[code or ""] or "failed") .. ": " .. (text or msg), 0)
end

local function buy(call)
  local id, p = call.character_id, call.params
  local key = key_arg(id, p.key)
  local store_key = record_key(id, key)
  local rec = msix.store.get(store_key)
  if type(rec) == "table" then
    if rec.state == "paying" then return finish(id, rec, call.session) end  -- interrupted earlier: same keys
    if rec.state == "refunding" then  -- interrupted while paying back: pay back (once), nothing else
      refund(id, rec, rec.refund_parts or "both")
      error("failed: " .. rec.error, 0)
    end
    local answer = stored_answer(rec)
    if answer then return answer end
  end
  local pending_key = msix.store.get(PENDING .. id)
  if type(pending_key) == "string" and pending_key ~= store_key then
    local pending = msix.store.get(pending_key)
    if type(pending) == "table" and (pending.state == "refunding" or pending.state == "paying") then
      error("failed: your last purchase is still being finished. Try again in a moment.", 0)
    end
  end
  local slot, colour = slot_of(p.slot), slot_of(p.colour)
  local item = slot and items().by[slot]
  if not item then error("invalid: no vehicle in that slot", 0) end
  local c = colour and colours[colour]
  if not c then error("invalid: no colour in that slot", 0) end
  local delivery = p.delivery
  if delivery ~= "now" and delivery ~= "garage" then error("invalid: delivery is now or garage", 0) end
  local home
  if delivery == "garage" then
    if item.air or not item.garage then error("invalid: aircraft are delivered to you, never to a garage", 0) end
    if type(p.home) ~= "string" or p.home == "" or #p.home > 64 then error("no_garage: choose one of your homes with a garage", 0) end
    local okh, homes = pcall(garage, "homes", id)
    for _, h in ipairs(okh and type(homes) == "table" and homes or {}) do
      if h.id == p.home then home = h end
    end
    if not home then error("no_garage: you do not own that home", 0) end
    if not home.garage then error("no_garage: that home has no garage or parking", 0) end
  end
  garage_check(id, {model = item.model, session = delivery == "now" and call.session or nil})
  local cash = balance(id, "cash")
  local funds = cash + (FROM_BANK and balance(id, "bank") or 0)
  if funds < item.price then
    error("insufficient_funds: you need " .. dollars(item.price) .. (FROM_BANK and " (cash and bank together)" or " in cash"), 0)
  end
  gate(id)
  local from_cash = FROM_BANK and math.min(cash, item.price) or item.price
  rec = {state = "paying", key = "dealer:" .. id .. ":" .. key, store = store_key, slot = slot, colour = colour,
         delivery = delivery, home = home and home.id or nil, model = item.model, look = c.look, price = item.price,
         cash = from_cash, bank = item.price - from_cash}
  unfinished[id] = msix.time.now_ms() + 3000
  msix.store.set_many({[store_key] = rec, [PENDING .. id] = store_key})
  return finish(id, rec, call.session)
end

local function state(call)
  local id = call.character_id
  local list = array()
  for _, it in ipairs(items().list) do
    list[#list + 1] = {slot = it.slot, model = it.model, price = it.price, air = it.air, garage = it.garage}
  end
  local homes = array()
  local okh, hs = pcall(garage, "homes", id)
  for _, h in ipairs(okh and type(hs) == "table" and hs or {}) do homes[#homes + 1] = {id = h.id, garage = h.garage == true} end
  local okr, room = pcall(garage, "room", id)
  room = okr and type(room) == "table" and room or {}
  return {enabled = true, cash = balance(id, "cash"), bank = balance(id, "bank"), cash_only = not FROM_BANK, items = list, homes = homes,
          cars = tonumber(room.cars) or 0, capacity = tonumber(room.capacity) or 0}
end

-- ---- serving the phone ---------------------------------------------------------------------------------------------
local CODES = {invalid = true, unavailable = true, too_fast = true, too_many = true, insufficient_funds = true,
               no_garage = true, failed = true}
local function serve(method, command, fn)
  msix.commands.register(command, "UI method " .. method, function()
    local call = msix.ui.call()
    if not ENABLED then return msix.ui.error("unavailable", "The dealer is closed on this server") end
    if not call.character_id then return msix.ui.error("no_character", "Choose a character first") end
    call.params = type(call.params) == "table" and call.params or {}
    session_of[call.character_id] = call.session
    local ok, r = pcall(fn, call)
    if ok then return r end
    local msg = tostring(r)
    local code, text = msg:match("^([a-z_%-]+): (.*)$")
    code = code and code:gsub("%-", "_")
    if code and CODES[code] then return msix.ui.error(code, text) end
    error(r, 0)
  end)
  msix.ui.register_method({method = method, command = command})
end
serve("online.dealer.state", "dealer-state", state)
serve("online.dealer.buy", "dealer-buy", buy)

-- A purchase a crash or a cut-off call interrupted after the price was taken: finished with the same keys (a replay takes no
-- money twice and online.garage grants once per key), at the next login (the car waits in the garage) or by the timer.
local function resume(id, session, login)
  unfinished[id] = msix.time.now_ms() + 10000
  local store_key = msix.store.get(PENDING .. id)
  local rec = type(store_key) == "string" and msix.store.get(store_key)
  if type(rec) == "table" and rec.state == "refunding" then
    if not pcall(refund, id, rec, rec.refund_parts or "both") then
      return login and notify(session, "Your vehicle refund is still pending.")
    end
    unfinished[id] = nil
    return notify(session, "A vehicle purchase that could not finish was paid back.")
  end
  if type(rec) ~= "table" or rec.state ~= "paying" then
    if store_key then pcall(msix.store.delete, PENDING .. id) end
    unfinished[id] = nil
    return
  end
  local ok, err = pcall(finish, id, rec, not login and session or nil)
  msix.log.info("dealer: finished an interrupted purchase for", id, ok and "" or ("(" .. tostring(err) .. ")"))
  if ok then unfinished[id] = nil
  elseif rec.state == "failed" then notify(session, "A vehicle purchase that could not finish was paid back.") end
  if ok and login then notify(session, "A vehicle you bought on your phone is waiting in your garage.") end
end
msix.on("session.character_activated", function(e)
  if not ENABLED or type(e) ~= "table" or not e.character_id then return end
  session_of[e.character_id], unfinished[e.character_id] = e.session, msix.time.now_ms() + 3000
  resume(e.character_id, e.session, true)
end)
msix.on("session.character_deactivated", function(e)
  if type(e) == "table" and e.character_id then
    last_action[e.character_id], session_of[e.character_id], unfinished[e.character_id] = nil, nil, nil
  end
end)
-- A gameplay.toml from before 1.0.1 does not grant "timers": then the next login does it.
if ENABLED and not pcall(function()
  msix.timer.every(1000, function()
    local t = msix.time.now_ms()
    for id, at in pairs(unfinished) do
      if t >= at then return resume(id, session_of[id]) end
    end
  end)
end) then msix.log.warn("dealer: grant \"timers\" to online.dealer in gameplay.toml, so an interrupted purchase is finished at once") end

if ENABLED then
  local n = 0
  for _, cl in pairs(colours) do if cl.look == "" then n = n + 1 end end
  if n > 0 then msix.log.info("dealer:", n, "colour slots have no paint look yet (the game's own paint)") end
end
