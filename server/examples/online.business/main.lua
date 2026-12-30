-- SixM Online businesses (online.business 1.0). Each player can own their own copy of each place in config.toml.
--
--   * Earning: every minute the owner is in the world and moved lately (active_s, active_move_m) adds the business's base
--     rate, or the stocked rate while there is stock, to its safe. A full safe takes nothing more. Offline or idle: nothing.
--   * At the place: a person stands there (clerk.lua) and greets who walks up, or the game's own does (prompt_at); press E (prompt.lua) to collect, manage, start
--     a supply run or buy. Without prompts (an older game): stop at the place and the safe is emptied; the city page does the rest.
--   * Collecting: in person; at most daily_collect an account per UTC day.
--   * Supply run: drive to a supplier, stop, load (press E, or wait), drive back, unload: stock for stock_minutes. The way back is judged from the server's
--     own poses (judge.lua); a teleport ends the run. A lost connection keeps it for away_s.
--   * Buying takes cash, then the bank. Selling back pays sell_back_percent of what was paid.
--
-- Money: one record per character (store "own:<character>") holds the businesses, their safes and the one payment that is
-- under way (`pending`, with its request key). It is written in one go with what changes (the safe emptied, the business
-- gone), then the economy pays, then the pending part is cleared. After a stop anywhere the payment is made again with the
-- same key, which the economy pays once: at the next login, or before the next action.
--
-- Events: online.business.collected {character_id, session, business, amount}, online.business.supplied {character_id,
-- session, business}; online.city.open {session, tab} asks online.city to show a tab. Exports for the page (config city_resources): city_view(c), city_act(c), city_now(c); see online.city.
local cfg = msix.config
local function setting(v, default, lo, hi)
  if type(v) ~= "number" or v ~= v then return default end
  return math.max(lo or v, math.min(hi or v, v))
end
local ENABLED = cfg.enabled ~= false
local CURRENCY = cfg.currency or "USD"
local ACTIVE_MS, ACTIVE_M = setting(cfg.active_s, 180, 60, 3600) * 1000, setting(cfg.active_move_m, 20, 1, 1000)
local SAFE_MIN, STOCK_MIN = math.floor(setting(cfg.safe_minutes, 60, 1, 1440)), math.floor(setting(cfg.stock_minutes, 60, 1, 1440))
local RESTOCK = setting(cfg.restock_below, 45, 1)
local BACK = setting(cfg.sell_back_percent, 60, 0, 100)
local DAILY = math.floor(setting(cfg.daily_collect, 60000, 0))
local FLUSH_MIN = math.max(1, math.floor(setting(cfg.flush_s, 300, 60, 3600) / 60))
local RADIUS, STOP_MS, STOP_MPS = setting(cfg.stop_radius_m, 15, 3, 100), setting(cfg.stop_s, 3, 0, 60) * 1000, setting(cfg.stop_mps, 1, 0.1, 10)
local TALK_M, GREET_MS = 2.5, 60000
local AUTO = math.max(1, math.floor(setting(cfg.auto_collect_min, 100, 1)))
local RUN_MS, OUT_MS = setting(cfg.run_timeout_s, 1200, 60, 7200) * 1000, setting(cfg.out_of_car_s, 60, 5, 600) * 1000
local WAIT_MS = math.max(STOP_MS, setting(cfg.wait_s, 10, 0, 120) * 1000)
local AWAY_MS = setting(cfg.away_s, 180, 0, 3600) * 1000
local MIN_PROGRESS = setting(cfg.min_progress, 0.8, 0, 1)
local judge = require("judge")
local J = judge.new({car_limit = 108, slack = 3, tick_ms = 500, max_gap_ms = 2000})
local flat = judge.flat
local function now() return msix.time.now_ms() end

local function place(v)
  return type(v) == "table" and type(v.x) == "number" and type(v.y) == "number" and type(v.z) == "number" and {x = v.x, y = v.y, z = v.z} or nil
end
local catalogue, by_id = {}, {}
for _, b in ipairs(type(cfg.businesses) == "table" and cfg.businesses or {}) do
  local at = place(b.at)
  if type(b.id) == "string" and b.id:match("^[%w%-]+$") and at and not by_id[b.id] and (tonumber(b.price) or 0) >= 1 then
    local e = {id = b.id, name = tostring(b.name or b.id), kind = tostring(b.kind or "Shop"), price = math.floor(b.price), at = at, suppliers = {},
               shop = place(b.shop), clerk = place(b.clerk), model = type(b.model) == "string" and b.model or "s_m_x_aa_industrialcleaner_00"}
    if e.clerk then e.clerk.heading = tonumber(b.clerk.heading) or 0 end
    e.prompt_at = place(b.prompt_at)  -- the counter of the game's own clerk: a prompt there and nobody of ours
    if e.prompt_at then e.prompt_at.radius = setting(b.prompt_at.radius, 2.5, 1, 15) end
    e.base = math.floor(setting(b.base, 10, 0, 10000))
    e.stocked = math.max(e.base, math.floor(setting(b.stocked, e.base, 0, 10000)))
    e.safe = e.stocked * SAFE_MIN
    for _, s in ipairs(type(b.suppliers) == "table" and b.suppliers or {}) do e.suppliers[#e.suppliers + 1] = place(s) end
    catalogue[#catalogue + 1], by_id[e.id] = e, e
  else
    msix.log.warn("business: an entry was left out:", tostring(b.id))
  end
end

local function dollars(n)
  return "$" .. (string.format("%d", math.floor(n)):reverse():gsub("(%d%d%d)", "%1,"):reverse():gsub("^,", ""))
end

-- ---- players and their record ----------------------------------------------------------------------------------------
-- session -> {id, account, own, dirty (minutes not written), anchor, active_at, visit = {business -> true}, run}
local players = {}
local function send(session, name, data)
  local ok, err = pcall(msix.ui.send, {session = session, name = name, data = data})
  if not ok then msix.log.warn("ui.send", name, "failed:", err) end
end
local function notify(session, text) send(session, "online.notify", {text = text:sub(1, 120)}) end
local function point(session, text, at)
  send(session, "online.objective", at and {text = text, x = at.x, y = at.y, z = at.z} or {text = ""})
end
local function load(id)
  local v = msix.store.get("own:" .. id)
  if type(v) ~= "table" or type(v.b) ~= "table" then return {v = 1, seq = 0, b = {}} end
  return v
end
local function write(p, pending) msix.store.set("own:" .. p.id, {v = 1, seq = p.own.seq, b = p.own.b, pending = pending}) end
local function save(p)
  if next(p.own.b) == nil and not p.own.pending and (p.own.seq or 0) == 0 then return end  -- never owned anything
  write(p, p.own.pending)
  p.dirty = 0
end
local function balance(id, kind)
  local ok, a = pcall(msix.economy.balance, {character_id = id, currency = CURRENCY, kind = kind})
  return ok and type(a) == "table" and math.floor((tonumber(a.balance) or 0) / 100) or 0
end

-- ---- the payment under way --------------------------------------------------------------------------------------------
-- pending = {kind = "buy" | "collect" | "sell" | "refund", business, key, cash, bank, amount}
local function grant(p, kind, amount, reason, key)
  if amount <= 0 then return end
  msix.economy.grant({character_id = p.id, currency = CURRENCY, kind = kind, amount = amount * 100, reason = reason, request_key = key})
end
-- Finishes it. Fails (and stays pending, to be tried again) unless the economy answered. Returns why a purchase was refused.
local function settle(p)
  local d = p.own.pending
  if not d then return end
  local refused
  if d.kind == "buy" then
    for _, kind in ipairs({"cash", "bank"}) do
      if d[kind] > 0 then
        local ok, err = pcall(msix.economy.take, {character_id = p.id, currency = CURRENCY, kind = kind, amount = d[kind] * 100,
                                                  reason = "business bought:" .. d.business, request_key = d.key .. ":" .. kind})
        if not ok then
          if not tostring(err):find("insufficient%-funds") then error("busy: the payment is not through yet. Try again in a moment", 0) end
          refused = "insufficient_funds: you do not have " .. dollars(d.cash + d.bank)
          if kind == "bank" and d.cash > 0 then
            d.kind = "refund"  -- written before the money goes back: a stop here must not take the cash again
            write(p, d)
          end
          break
        end
      end
    end
    if not refused then p.own.b[d.business] = {paid = d.cash + d.bank, safe = 0, stock = 0} end
  end
  if d.kind == "refund" then grant(p, "cash", d.cash, "business refund:" .. d.business, d.key .. ":refund")
  elseif d.kind == "collect" then grant(p, "cash", d.amount, "business income:" .. d.business, d.key)
  elseif d.kind == "sell" then grant(p, "bank", d.amount, "business sold:" .. d.business, d.key) end
  p.own.pending = nil
  local ok, err = pcall(save, p)
  if not ok then p.own.pending = d; error(err, 0) end
  return refused
end
local function begin(p, d)
  p.own.seq = (p.own.seq or 0) + 1
  d.key = "biz:" .. p.id .. ":" .. os.time() .. ":" .. p.own.seq  -- the time: a store that was reset never meets old payments
  p.own.pending = d
end
-- Before anything else touches the record.
local function clear(p)
  if not p.own.pending then return end
  local ok, err = pcall(settle, p)
  if not ok then
    msix.log.warn("business: a payment of", p.id, "is still open:", tostring(err))
    error("busy: your last payment is still being made. Try again in a moment", 0)
  end
end

-- ---- where the owner is -----------------------------------------------------------------------------------------------
local NOT_ON_ROADS = {plane = true, helicopter = true, boat = true}
local models
-- A shared street car (stolen from traffic) that the player drives does as well: seat_of knows only SixM's own vehicles.
local function street_car(session)
  if type(msix.npcs) ~= "table" or type(msix.npcs.street_car) ~= "function" then return nil end
  local ok, v = pcall(msix.npcs.street_car, {session = session})
  return ok and type(v) == "table" and type(v.x) == "number" and type(v.y) == "number" and type(v.z) == "number" and v or nil
end
local function driving(session, p, me)
  local ok, seat = pcall(msix.vehicles.seat_of, {character_id = p.id})
  if not ok or type(seat) ~= "table" then
    local s = street_car(session)
    return s and flat(s, me) <= 30 and {x = s.x, y = s.y, z = s.z, speed = tonumber(s.speed)} or nil
  end
  if seat.seat ~= 0 then return nil end
  local got, v = pcall(msix.vehicles.get, {vehicle_id = seat.vehicle_id})
  local at = got and type(v) == "table" and place(v.location)
  if not at or flat(at, me) > 30 then return nil end
  if not models then
    local okm, m = pcall(msix.vehicles.models)
    models = okm and type(m) == "table" and m or nil
  end
  local info = models and models[v.model]
  if type(info) ~= "table" or NOT_ON_ROADS[info.category or ""] then return nil end
  local vel = type(v.velocity) == "table" and v.velocity or nil
  if vel and type(vel.x) == "number" and type(vel.y) == "number" then at.speed = math.sqrt(vel.x ^ 2 + vel.y ^ 2) end
  return at
end
local function pose(session)
  local ok, me = pcall(msix.world.player_pose, {session = session})
  return ok and place(me) or nil
end
local clerk = require("clerk")({flat = flat, place = place})
local prompts  -- press E, below
local function near(me, b)
  local n = b.prompt_at or clerk.of(b)
  return flat(me, b.at) <= RADIUS and math.abs(me.z - b.at.z) <= 10 or
         n ~= nil and flat(me, n) <= (n.radius or TALK_M) + TALK_M and math.abs(me.z - n.z) <= 3
end
-- Where to send a player: the counter, when somebody stands there.
local function spot(b) return b.prompt_at or clerk.of(b) or b.at end

-- ---- the safe -----------------------------------------------------------------------------------------------------------
local function day_key(p) return "out:" .. os.date("!%Y%m%d") .. ":" .. p.account end
-- Pays out a safe. Returns the dollars, or fails with a sentence.
local function collect(session, p, b)
  local mine = p.own.b[b.id]
  if mine.safe < 1 then error("invalid: the safe is empty", 0) end
  local key = day_key(p)
  -- What was used before a collection that the server cut off (its time limit) before it opened the safe: that one does not count.
  local used = p.out and p.out.key == key and p.out.used or math.tointeger(tonumber(msix.store.get(key))) or 0
  local amount = math.min(math.floor(mine.safe), DAILY - used)
  if amount < 1 then error("unavailable: you took out " .. dollars(DAILY) .. " today. The rest waits in the safe", 0) end
  p.out = {key = key, used = used}
  msix.store.set(key, used + amount, {ttl_s = 2 * 86400})
  local before = mine.safe
  mine.safe = before - amount
  begin(p, {kind = "collect", business = b.id, amount = amount})
  p.out = nil
  if not pcall(save, p) then
    mine.safe, p.own.pending = before, nil
    pcall(msix.store.incr, key, -amount, {ttl_s = 2 * 86400})
    error("busy: the safe did not open. Try again", 0)
  end
  clear(p)
  msix.emit("online.business.collected", {character_id = p.id, session = session, business = b.id, amount = amount})
  return amount
end

-- ---- supply runs ---------------------------------------------------------------------------------------------------------
local function end_run(session, p, text)
  if not p.run then return end
  p.run = nil
  point(session)
  if text then notify(session, text) end
end
local function start_run(session, p, b)
  if p.run then error("already: you are on a supply run", 0) end
  local mine = p.own.b[b.id]
  if mine.stock >= RESTOCK then error("invalid: there is stock for " .. math.floor(mine.stock) .. " minutes", 0) end
  if #b.suppliers == 0 then error("unavailable: no supplier for this place", 0) end
  local me = pose(session)
  if not me then error("unavailable: the server does not know where you are yet", 0) end
  local on_foot = not driving(session, p, me)
  local to = b.suppliers[math.random(#b.suppliers)]
  p.run = {b = b, stage = "load", at = to, t = now(), car_t = now() + (on_foot and AWAY_MS or 0)}
  point(session, "Load supplies for " .. b.name, to)
  return (on_foot and "Get a vehicle and load" or "Load") .. " at the supplier"
end
local function tick_run(session, p, me, t)
  local r = p.run
  if t - r.t > RUN_MS then return end_run(session, p, "Supply run over: that took too long") end
  local car = driving(session, p, me)
  if not car then
    if r.tr then judge.lost(r.tr) end
    r.since, r.last, r.press = nil, nil, nil
    if t - r.car_t > OUT_MS then end_run(session, p, "Supply run over: you left your vehicle") end
    return
  end
  r.car_t = t
  if r.tr and judge.step(J, r.tr, car, t, r.at) == "teleported" then
    return end_run(session, p, "Supply run over: you moved further than a car can drive")
  end
  local moved = r.last and flat(car, r.last) / math.max(0.001, (t - r.last_t) / 1000) or 0
  r.last, r.last_t = car, t
  if flat(car, r.at) > RADIUS or moved > STOP_MPS then r.since, r.press = nil, nil; return end
  r.since = r.since or t
  -- Pressing Load does it at once. Who cannot press, or does not, waits.
  if not r.press and t - r.since < (prompts.can(session) and WAIT_MS or STOP_MS) then return end
  r.press = nil
  if r.stage == "load" then
    r.stage, r.since, r.straight = "back", nil, flat(car, r.b.at)
    r.at, r.tr = r.b.at, judge.track(nil, t)
    return point(session, "Bring the supplies to " .. r.b.name, r.at)
  end
  local b = r.b
  -- A hole that no stall explains costs its share of the stock, only a jump all of it.
  local need = MIN_PROGRESS * math.max(0, r.straight - 2 * RADIUS)
  local share = need > 0 and math.min(1, r.tr.progress / need) or 1
  if r.tr.tainted or share < 0.1 then
    return end_run(session, p, "No stock: that drive had a jump in it")
  end
  end_run(session, p)
  local mine = p.own.b[b.id]
  if not mine then return end
  mine.stock = math.max(mine.stock, STOCK_MIN * share)
  if p.own.pending or not pcall(save, p) then p.dirty = FLUSH_MIN end  -- the minute clock writes it
  notify(session, b.name .. " is stocked: " .. dollars(b.stocked) .. " a minute")
  local n = clerk.of(b)  -- they take it, when they stand by the car
  if n and flat(me, n) <= RADIUS and math.abs(me.z - n.z) <= 3 then prompts.react(session, n.entity, "handover") end
  msix.emit("online.business.supplied", {character_id = p.id, session = session, business = b.id})
end

-- ---- clocks ----------------------------------------------------------------------------------------------------------------
local at_places  -- press E, below
-- Every business on the whole map (0.2.47): your own, and the ones you can buy. Sent when that changed. A game before
-- 0.2.47 does not know these kinds and shows nothing, as before.
local function show_map(session, p)
  local list, ids = {}, {}
  for _, b in ipairs(catalogue) do
    local kind = p.own.b[b.id] and "business" or "business_sale"
    local at = b.prompt_at or b.clerk or b.at  -- the counter or the door: at can be 50 m down the road
    list[#list + 1] = {id = b.id, kind = kind, x = at.x, y = at.y, z = at.z}
    ids[#ids + 1] = b.id .. "=" .. kind
  end
  local shown = table.concat(ids, ",")
  if shown == (p.marks or "") then return end
  p.marks = shown
  send(session, "online.blips", {layer = "businesses", blips = list})
end
local function sentence(err) return (tostring(err):gsub("^[%w_%-]+: ", ""):gsub("^%l", string.upper)) end
msix.timer.every(500, function()
  local t = now()
  for session, p in pairs(players) do
    if cfg.map_blips ~= false then show_map(session, p) end
    local me = (prompts.on or next(p.own.b)) and pose(session)
    if me then
      if p.run then tick_run(session, p, me, t) end
      if not p.anchor or flat(me, p.anchor) >= ACTIVE_M then p.anchor, p.active_at = me, t end
      local moved = p.last and flat(me, p.last) / math.max(0.001, (t - p.last_t) / 1000) or 0
      p.last, p.last_t = me, t
      if moved > STOP_MPS then p.since = nil else p.since = p.since or t end
      for id, mine in pairs(p.own.b) do
        local b = by_id[id]
        if b and near(me, b) then
          if p.since and t - p.since >= STOP_MS and not p.visit[id] then
            p.visit[id] = true  -- once per visit, whatever happens
            if mine.safe >= AUTO and not prompts.can(session) then
              local ok, r = pcall(function() clear(p); return collect(session, p, b) end)
              notify(session, ok and (b.name .. ": " .. dollars(r) .. " from the safe") or sentence(r))
            end
          end
        elseif b and flat(me, b.at) > RADIUS * 3 then
          p.visit[id] = nil
        end
      end
      if prompts.on then
        local ok, err = pcall(at_places, session, p, me, t)
        if not ok then msix.log.warn("business: prompts:", tostring(err)) end
      end
    end
  end
end)
msix.timer.every(60000, function()
  local t = now()
  for session, p in pairs(players) do
    if next(p.own.b) and p.active_at and t - p.active_at <= ACTIVE_MS then
      for id, mine in pairs(p.own.b) do
        local b = by_id[id]
        if b and mine.safe < b.safe then  -- a full safe uses no stock either
          local add = mine.stock > 0 and b.stocked or b.base
          mine.stock = math.max(0, mine.stock - 1)
          mine.safe = math.min(b.safe, mine.safe + add)
          if mine.safe >= b.safe then notify(session, b.name .. ": the safe is full") end
        end
      end
      p.dirty = p.dirty + 1
    end
    if p.own.pending then pcall(clear, p)
    elseif p.dirty >= FLUSH_MIN then
      local ok, err = pcall(save, p)
      if not ok then msix.log.warn("business: the income of", p.id, "is not written yet:", tostring(err)) end
    end
  end
end)

-- ---- sessions --------------------------------------------------------------------------------------------------------------
local away = {}  -- character -> {run, t, session}: the connection was lost during a supply run
local function forget(session, keep)
  local p = players[session]
  if not p then return end
  players[session] = nil
  prompts.drop(session)
  if keep and p.run then
    for id, a in pairs(away) do if now() - a.t > AWAY_MS then away[id] = nil end end
    away[p.id] = {run = p.run, t = now(), session = session}
  end
  if p.dirty > 0 then
    local ok, err = pcall(save, p)
    if not ok then msix.log.warn("business: the last minutes of", p.id, "were lost:", tostring(err)) end
  end
end
local function enter(session, id)
  for s, p in pairs(players) do if p.id == id or s == session then forget(s, p.id == id) end end  -- one record, one holder
  local ok, info = pcall(msix.session.get, {session = session})
  local p = {id = id, account = tostring(ok and type(info) == "table" and info.account_id or id), own = load(id), dirty = 0, visit = {}}
  players[session] = p
  if p.own.pending then pcall(clear, p) end
  local a, t = away[id], now()
  away[id] = nil
  if a and t - a.t <= AWAY_MS and p.own.b[a.run.b.id] then
    local r = a.run
    p.run = r
    r.t, r.car_t = r.t + (t - a.t), t + AWAY_MS  -- the time away does not count; then time to get back into a vehicle
    r.since, r.last = nil, nil
    -- They may be put down somewhere else: the next position only anchors.
    if r.tr then r.tr.prev, r.tr.v = nil, 0 end
    point(session, (r.stage == "load" and "Load supplies for " or "Bring the supplies to ") .. r.b.name, r.at)
    notify(session, "Your supply run goes on. Get back into a vehicle")
  end
  return p
end
msix.on("session.character_activated", function(e)
  if type(e) == "table" and type(e.session) == "string" and type(e.character_id) == "string" then enter(e.session, e.character_id) end
end)
local function gone(e)
  if type(e) ~= "table" or type(e.session) ~= "string" then return end
  if e.reason ~= "replaced" then  -- replaced: they came back before the server noticed that the old connection was gone
    for id, a in pairs(away) do if a.session == e.session then away[id] = nil end end
  end
  forget(e.session, e.reason == "replaced")
end
msix.on("session.suspended", function(e) if type(e) == "table" and type(e.session) == "string" then forget(e.session, true) end end)
msix.on("session.character_deactivated", gone)
msix.on("session.closed", gone)
msix.on("gameplay.player.died", function(e)
  if type(e) ~= "table" then return end
  for s, p in pairs(players) do
    if p.id == e.character_id then end_run(s, p, "Supply run over: you died") end
  end
end)

-- ---- the city page ------------------------------------------------------------------------------------------------------------
local function who(c)
  if type(c) ~= "table" or type(c.session) ~= "string" or type(c.character_id) ~= "string" then error("invalid: no character", 0) end
  if not ENABLED then error("unavailable: there are no businesses on this server", 0) end
  local p = players[c.session]
  if not p or p.id ~= c.character_id then p = enter(c.session, c.character_id) end  -- this resource started while they played
  return p
end
local function view(c)
  local p = who(c)
  local rows = {}
  for _, b in ipairs(catalogue) do
    local mine = p.own.b[b.id]
    if mine then
      local on = p.run and p.run.b == b
      rows[#rows + 1] = {id = b.id, title = b.name, right = dollars(mine.safe), hot = mine.safe >= b.safe or nil,
                         text = mine.safe >= b.safe and "The safe is full" or dollars(mine.stock > 0 and b.stocked or b.base) .. " a minute, " ..
                                (mine.stock > 0 and "stock for " .. math.floor(mine.stock) .. " min" or "no stock"),
                         acts = {{a = "collect", label = "Collect"}, on and {a = "stop", label = "Stop run"} or {a = "supply", label = "Supply run"},
                                 {a = "sell", label = "Sell"}}}
    else
      rows[#rows + 1] = {id = b.id, title = b.name, right = dollars(b.price),
                         text = b.kind .. ", " .. dollars(b.base) .. " to " .. dollars(b.stocked) .. " a minute",
                         acts = {{a = "buy", label = "Buy"}, {a = "gps", label = "Route"}}}
    end
  end
  return {rows = rows, page = 1, pages = 1, empty = "Nothing to buy here."}
end
local acts = {}
function acts.gps(c, _, b)
  point(c.session, "Go to " .. b.name, spot(b))
  return {text = "GPS route to " .. b.name .. " set.", close = true}
end
function acts.buy(c, p, b)
  if p.own.b[b.id] then error("already: " .. b.name .. " is yours", 0) end
  local cash = balance(p.id, "cash")
  if cash + balance(p.id, "bank") < b.price then error("insufficient_funds: you need " .. dollars(b.price), 0) end
  if not c.sure or tonumber(c.amount) ~= b.price then
    return {ask = {title = "Buy " .. b.name, amount = b.price, ok = "Buy",
                   text = dollars(b.price) .. ". It earns only while you play. Collect it there; the safe holds " .. dollars(b.safe) .. "."}}
  end
  cash = math.min(cash, b.price)
  begin(p, {kind = "buy", business = b.id, cash = cash, bank = b.price - cash})
  if not pcall(save, p) then p.own.pending = nil; error("busy: that did not go through. Try again", 0) end
  local refused = settle(p)
  if refused then error(refused, 0) end
  return {text = b.name .. " is yours. Do a supply run to earn more."}
end
local function own(p, b)
  return p.own.b[b.id] or error("not_owner: " .. b.name .. " is not yours", 0)
end
function acts.collect(c, p, b)
  own(p, b)
  local me = pose(c.session)
  if not me or not near(me, b) then
    point(c.session, "Collect at " .. b.name, spot(b))
    return {text = "Go there to collect. GPS route set.", close = true}
  end
  local got = collect(c.session, p, b)
  p.visit[b.id] = true
  return {text = dollars(got) .. " from the safe."}
end
function acts.supply(c, p, b)
  own(p, b)
  return {text = start_run(c.session, p, b), close = true}
end
function acts.stop(c, p)
  if not p.run then error("not_found: you are on no supply run", 0) end
  end_run(c.session, p)
  return {text = "Supply run stopped."}
end
function acts.sell(c, p, b)
  local mine = own(p, b)
  local amount = math.floor(mine.paid * BACK / 100)
  if not c.sure or tonumber(c.amount) ~= amount then
    return {ask = {title = "Sell " .. b.name, amount = amount, ok = "Sell",
                   text = "You get " .. dollars(amount) .. " in the bank. The " .. dollars(mine.safe) .. " in the safe stays behind."}}
  end
  if p.run and p.run.b == b then end_run(c.session, p) end
  p.own.b[b.id] = nil
  begin(p, {kind = "sell", business = b.id, amount = amount})
  if not pcall(save, p) then p.own.b[b.id], p.own.pending = mine, nil; error("busy: that did not go through. Try again", 0) end
  clear(p)
  return {text = b.name .. " is sold: " .. dollars(amount) .. " in the bank."}
end
local function act(c)
  local p = who(c)
  local fn, b = type(c.action) == "string" and acts[c.action], by_id[tostring(c.id)]
  if not fn or not b then error("invalid: no such action", 0) end
  clear(p)
  return fn(c, p, b)
end
-- What this player can do with businesses right where they are (the first rows of the city page), and a word for the menu.
local function here(c)
  local p = who(c)
  local rows, me, safe, n = {}, pose(c.session), 0, 0
  for _, mine in pairs(p.own.b) do safe, n = safe + math.floor(mine.safe), n + 1 end
  if p.run then
    rows[1] = {id = p.run.b.id, title = "Supply run", text = p.run.stage == "load" and "Load at the supplier" or "Bring it to " .. p.run.b.name, right = "",
               hot = true, acts = {{a = "stop", label = "Stop run"}}}
  end
  for _, row in ipairs(me and view(c).rows or {}) do
    if near(me, by_id[row.id]) then rows[#rows + 1] = row end
  end
  return {rows = rows, note = n > 0 and dollars(safe) .. " in the safe" .. (n > 1 and "s" or "") or ""}
end

-- ---- press E ----------------------------------------------------------------------------------------------------------------------
local city_here = false  -- online.city runs here: Manage opens its page
msix.on("online.city.ready", function(_, info) if type(info) == "table" and info.source == "online.city" then city_here = true end end)
msix.on("resource.stopped", function(e) if type(e) == "table" and e.id == "online.city" then city_here = false end end)
local CONFIRM_MS, CALM_MS = 6000, 700  -- "Confirm" stays this long; the press that asked cannot also answer
local function options_at(p, b, t)
  local mine, out = p.own.b[b.id], {}
  if mine then
    -- Each has its own key, so none moves when another comes or goes. Without the city page Collect has the E.
    if city_here then out[1] = {id = "manage", label = "Manage", key = "E"} end
    if not p.run and mine.stock < RESTOCK and #b.suppliers > 0 then out[#out + 1] = {id = "supply", label = "Supply run", key = "G"} end
    -- The safe grows by the minute: the prompt changes with it, no more often.
    if mine.safe >= 1 then out[#out + 1] = {id = "collect", label = "Collect  " .. dollars(mine.safe), key = city_here and "B" or "E"} end
  elseif p.sure and p.sure.b == b and t <= p.sure.till then out[1] = {id = "confirm", label = "Confirm  " .. dollars(b.price)}
  else out = {{id = "buy", label = "Buy  " .. dollars(b.price)}, {id = "ask", label = "What does it earn?"}} end
  return out
end
function at_places(session, p, me, t)
  local want, run = {}, p.run
  if run and run.since then  -- stopped at the supplier, or back with the load
    want["biz:run"] = {x = run.at.x, y = run.at.y, z = run.at.z, radius = RADIUS, height = 10, vehicle = "only", title = run.stage == "load" and "Supplier" or run.b.name,
                       options = {{id = "load", label = run.stage == "load" and "Load supplies" or "Unload"}}}
  end
  for _, b in ipairs(ENABLED and not want["biz:run"] and catalogue or {}) do
    clerk.look(b, me)
    local n, c = clerk.of(b), b.prompt_at
    local by = n or c
    local by_person = by and flat(me, by) <= 10 and math.abs(me.z - by.z) <= 3
    if by_person or near(me, b) then
      local options = options_at(p, b, t)
      if #options > 0 then
        local q = {title = b.name, options = options}
        if n then q.entity, q.radius = n.entity, TALK_M
        elseif c then q.x, q.y, q.z, q.radius = c.x, c.y, c.z, c.radius
        else q.x, q.y, q.z, q.radius, q.height, q.vehicle = b.at.x, b.at.y, b.at.z, RADIUS, 10, true end
        want["biz:" .. b.id] = q
      end
    end
    if n and flat(me, n) <= TALK_M and math.abs(me.z - n.z) <= 3 and p.since and t >= (p.greeted or 0) then
      p.greeted = t + GREET_MS
      prompts.react(session, n.entity, "greet")
    end
  end
  prompts.sync(session, want)
end
prompts = require("prompt").new(function(session, id, option)
  local p, t, me = players[session], now(), pose(session)
  if not p or not me then return end
  if id == "biz:run" then
    if p.run and p.run.since then p.run.press = true end  -- the next look, half a second away at most, does it
    return
  end
  local b = by_id[id:sub(5)]
  if not b or not near(me, b) then return end
  local n = clerk.of(b)
  local text
  if option == "buy" then
    local have = balance(p.id, "cash") + balance(p.id, "bank")
    if have >= b.price then p.sure = {b = b, from = t + CALM_MS, till = t + CONFIRM_MS}
    else
      text = "You need " .. dollars(b.price) .. ". You have " .. dollars(have)
      if n then prompts.react(session, n.entity, "refuse") end
    end
  elseif option == "ask" then
    text = dollars(b.base) .. " a minute while you play, " .. dollars(b.stocked) .. " with supplies"
    if n then prompts.react(session, n.entity, "nod") end
  elseif option == "manage" then msix.emit("online.city.open", {session = session, tab = "business"})
  elseif option == "confirm" and (not p.sure or p.sure.b ~= b or t < p.sure.from) then return
  else
    local c = {session = session, character_id = p.id, action = option == "confirm" and "buy" or option, id = b.id}
    if option == "confirm" then p.sure, c.amount, c.sure = nil, b.price, true end
    local ok, r = pcall(act, c)
    text = ok and r.text or sentence(r)
    if not ok and not tostring(r):match("^[a-z_%-]+: ") then
      msix.log.warn("business: prompt", option, "failed:", tostring(r))
      text = "Something went wrong"
    end
    if n then prompts.react(session, n.entity, ok and "handover" or "refuse") end
  end
  if text then notify(session, text) end
  at_places(session, p, me, now())
end)
prompts.on = ENABLED and type(msix.interact) == "table" and type(msix.interact.show) == "function"
-- Server console: the person of a place stands where this player stands ("clear": nobody stands there).
msix.commands.register("business-spot", "business-spot <session|clear> <place>: where the person of a business stands", function(args)
  local b = by_id[args[2] or ""]
  if not b then error("invalid: script business-spot <session|clear> <place>", 0) end
  if b.prompt_at then error("invalid: " .. b.name .. " has the game's own person (prompt_at in the config)", 0) end
  if args[1] == "clear" then clerk.set(b, nil); return b.id .. ": cleared" end
  local ok, me = pcall(msix.world.player_pose, {session = args[1] or ""})
  local at = ok and place(me)
  if not at then error("unavailable: no such player", 0) end
  at.heading = tonumber(me.heading) or 0
  clerk.set(b, at)
  return string.format("%s: clerk = {x = %.2f, y = %.2f, z = %.2f, heading = %.1f}", b.id, at.x, at.y, at.z, at.heading)
end)

-- A refusal ("code: sentence") goes back to the caller as {refused = it}: the server would log a failed export as an error
-- and wrap its text. Anything else is a bug and stays an error.
local function answer(fn)
  return function(...)
    local ok, r = pcall(fn, ...)
    if ok then return r end
    if type(r) == "string" and r:match("^[a-z_%-]+: ") then return {refused = r} end
    error(r, 0)
  end
end
local CITY = {allow = type(cfg.city_resources) == "table" and cfg.city_resources or {"online.city"}}
msix.exports.define("city_view", answer(view), CITY)
msix.exports.define("city_act", answer(act), CITY)
msix.exports.define("city_now", answer(here), CITY)
msix.log.info("businesses:", #catalogue, "places")
