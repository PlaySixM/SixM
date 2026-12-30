-- SixM Online courier job (online.jobs.courier 1.0): parcels in your own vehicle, judged on the server.
--
--   courier <session> start | stop | status
--
-- Drive any road vehicle, a bike too. A run: stop at the depot and take the parcels, then stop at each address (config
-- parcels) and deliver: press E there (prompt.lua), from the seat or on foot next to the vehicle. Nobody has to: stopped
-- for wait_s does it too, and stop_s in a game without prompts. Somebody standing at the address says thanks.
-- Each parcel is its own one-player "courier" activity, so online.activities' ledger pays it once and a run that ends
-- early (you stop, crash out, lose the connection) has already paid what was delivered.
--
-- Judged from the server's own poses with the drive rules shared with online.street and online.jobs.taxi (judge.lua): a
-- teleport ends the run; a leg with a jump of more than 100 m is not paid and the run goes on; ground a bad connection hid costs its share only. A slow or
-- lagging driver loses only the on-time bonus. Pay is capped per account by the hour and the day. A lost connection keeps the
-- run for away_s: the parcel under way goes on with a new activity when the player is back in a vehicle.
--
-- Events: online.courier.parcel {character_id, session, cash, late}, online.courier.run {character_id, session, parcels,
-- on_time}: a finished run (online.city's daily goals count it). To the player: online.objective, online.blips (layer
-- "courier"), online.notify.
-- Exports for the city page (config city_resources): duty(session, on) -> the sentence, status(session) -> {duty, parcel,
-- parcels, earned_today, daily_cap}, city_now(c) -> {rows}: the run under way, for its first rows.
local cfg = msix.config
-- "$1,500"
local function money(n)
  return "$" .. (string.format("%d", math.floor(n)):reverse():gsub("(%d%d%d)", "%1,"):reverse():gsub("^,", ""))
end

local function setting(v, default, lo, hi)
  if type(v) ~= "number" or v ~= v then return default end
  return math.max(lo or v, math.min(hi or v, v))
end
local ENABLED = cfg.enabled ~= false
local speed = type(cfg.speed) == "table" and cfg.speed or {}
local tick_ms = math.floor(setting(cfg.tick_ms, 200, 50, 1000))
local max_gap_ms = math.max(tick_ms, setting(cfg.max_gap_ms, 1500, 200, 10000))
local stop_radius = setting(cfg.stop_radius_m, 25, 3, 100)
local stop_ms = setting(cfg.stop_s, 3, 0, 60) * 1000
local wait_ms = math.max(stop_ms, setting(cfg.wait_s, 10, 0, 120) * 1000)
local walk_ms = setting(cfg.on_foot_s, 120, 1, 600) * 1000
local stop_mps = setting(cfg.stop_mps, 1, 0.1, 10)
local PARCELS = math.floor(setting(cfg.parcels, 5, 1, 20))
local depot_m, leg_m = setting(cfg.depot_m, 250, 50), setting(cfg.leg_m, 550, 100)
local min_leg = setting(cfg.min_leg_m, 250, 50)
local out_ms = setting(cfg.out_of_car_s, 30, 1, 600) * 1000
local away_ms = setting(cfg.away_s, 180, 0, 3600) * 1000
local timeout_ms = setting(cfg.leg_timeout_s, 600, 60, 7200) * 1000
local cooldown_ms = setting(cfg.cooldown_s, 30, 0, 3600) * 1000
local min_progress = setting(cfg.min_progress, 0.9, 0, 1)
local BASE, PER_M = math.floor(setting(cfg.base, 45, 0, 10000)), setting(cfg.per_m, 8, 1)
local ON_TIME, ALL = math.floor(setting(cfg.on_time, 25, 0, 10000)), math.floor(setting(cfg.all_on_time, 100, 0, 10000))
local pace, grace = setting(cfg.pace_mps, 12, 1), setting(cfg.grace_s, 40, 0)
local RP = math.floor(setting(cfg.rp_per_parcel, 8, 0, 5000))
local hourly_cap, daily_cap = math.floor(setting(cfg.hourly_cap, 10000, 0)), math.floor(setting(cfg.daily_cap, 50000, 0))
local judge = require("judge")  -- identical to online.street's (tests/dev-tools.py checks)
local J = judge.new({car_limit = setting(speed.vehicle_max_mps, 90, 10) * setting(speed.vehicle_tolerance, 1.2, 1),
                     slack = setting(speed.slack_m, 3, 0), tick_ms = tick_ms, max_gap_ms = max_gap_ms})
local flat = judge.flat
local function now() return msix.time.now_ms() end

local spots = {}
for _, p in ipairs(type(cfg.spots) == "table" and cfg.spots or {}) do
  if type(p) == "table" and type(p.x) == "number" and type(p.y) == "number" and type(p.z) == "number" then spots[#spots + 1] = p end
end

local ACT = "online.activities"
local function act(fn, ...) return msix.resources.call(ACT, fn, ...) end
-- Whether online.activities takes this job's parcels. It refuses a resource that its config type_resources leaves out (an
-- owner's own config from before the courier); without it no parcel could ever be paid.
local registered = false
local function ready()
  if registered or not ENABLED then return registered end
  local ok, err = pcall(act, "register_type", {id = "courier", description = "A courier's parcel", mode = "vehicle", min_players = 1,
                                               max_players = 1, lobby_ms = 0, countdown_s = 0, direct_join = false})
  registered = ok or tostring(err):find("already registered", 1, true) ~= nil  -- this resource was restarted
  if not registered then
    msix.log.warn("courier: the job is closed. Add \"online.jobs.courier\" to type_resources in online.activities' config.toml:", err)
  end
  return registered
end
ready()

-- ---- players -------------------------------------------------------------------------------------------------------
local players = {}  -- session -> {character_id, account_id, run = the run or nil, next_ok}
local by_activity = {}  -- the running parcel's activity -> session
local prompts  -- press E, below
local function send(session, name, data)
  local ok, err = pcall(msix.ui.send, {session = session, name = name, data = data})
  if not ok then msix.log.warn("ui.send", name, "failed:", err) end
end
local function notify(session, text) send(session, "online.notify", {text = text:sub(1, 120)}) end
local function point(session, text, at)
  send(session, "online.objective", at and {text = text, x = at.x, y = at.y, z = at.z} or {text = ""})
  send(session, "online.blips", {layer = "courier", blips = at and {{id = "courier", kind = "objective", as = "courier", x = at.x, y = at.y, z = at.z}} or {}})
end
local NOT_ON_ROADS = {plane = true, helicopter = true, boat = true}
local models
-- A shared street car (stolen from traffic) that the player drives does as well: seat_of knows only SixM's own vehicles.
local function street_car(session)
  if type(msix.npcs) ~= "table" or type(msix.npcs.street_car) ~= "function" then return nil end
  local ok, v = pcall(msix.npcs.street_car, {session = session})
  return ok and type(v) == "table" and type(v.x) == "number" and type(v.y) == "number" and type(v.z) == "number" and v or nil
end
-- The road vehicle the player drives, near them; nil otherwise.
local function driving(session)
  local p = players[session]
  local okp, me = pcall(msix.world.player_pose, {session = session})
  local ok, seat = pcall(msix.vehicles.seat_of, {character_id = p.character_id})
  if not okp or type(me) ~= "table" then return nil end
  if not ok or type(seat) ~= "table" then
    local s = street_car(session)
    return s and flat(s, me) <= 30 and {x = s.x, y = s.y, z = s.z, speed = tonumber(s.speed)} or nil
  end
  if seat.seat ~= 0 then return nil end
  local got, v = pcall(msix.vehicles.get, {vehicle_id = seat.vehicle_id})
  local at = got and type(v) == "table" and v.location
  if type(at) ~= "table" or type(at.x) ~= "number" or type(at.y) ~= "number" or type(at.z) ~= "number" then return nil end
  if not models then
    local okm, m = pcall(msix.vehicles.models)
    models = okm and type(m) == "table" and m or nil
  end
  local info = models and models[v.model]
  if type(info) ~= "table" or NOT_ON_ROADS[info.category or ""] or flat(at, me) > 30 then return nil end
  local vel = type(v.velocity) == "table" and v.velocity or nil
  local spd = vel and type(vel.x) == "number" and type(vel.y) == "number" and math.sqrt(vel.x ^ 2 + vel.y ^ 2) or nil
  return {x = at.x, y = at.y, z = at.z, speed = spd}
end
local function in_activity(session)
  local ok, iid = pcall(act, "activity_of", players[session].character_id)
  return ok and type(iid) == "string" and iid ~= ""
end
local function spot_near(from, want, avoid, at_least)
  local best, best_score
  for _, p in ipairs(spots) do
    local d = flat(from, p)
    if not avoid[p] and d >= math.max(want * 0.4, at_least or 0) and d <= want * 2.5 then
      local score = math.abs(d - want) + math.random() * want * 0.6  -- not the same round every time
      if not best_score or score < best_score then best, best_score = p, score end
    end
  end
  return best
end

-- ---- a run ---------------------------------------------------------------------------------------------------------
local function drop_activity(r, reason)
  if not r.activity then return end
  local iid = r.activity
  r.activity = nil
  by_activity[iid] = nil
  pcall(act, "leave", r.session, "courier-" .. reason)
  pcall(act, "complete", iid, "cancelled")
end
local function finish_run(session, reason, text)
  local p = players[session]
  local r = p and p.run
  if not r then return end
  drop_activity(r, reason)
  p.run, p.next_ok = nil, now() + cooldown_ms
  prompts.sync(session, {})
  point(session, nil, nil)
  if text then notify(session, text) end
end

local function next_leg(session, r, t)
  local from = r.at
  r.done[from] = true
  local to = r.again or spot_near(from, leg_m, r.done, min_leg) or spot_near(from, leg_m, {[from] = true}, min_leg)
  if not to then return finish_run(session, "no-address", "No more addresses around here. Run over: " .. money(r.cash)) end
  drop_activity(r, "cancelled")  -- one that a call the server cut off made for this leg
  local ok, iid = pcall(act, "create", "courier", {name = "Courier", key = "courier", max_players = 1, min_players = 1, lobby_ms = 0,
                                                   countdown_s = 0, rewards = {}})
  if ok then r.activity, by_activity[iid] = iid, session end  -- noted before the player is in it: a cut leaves nobody behind
  if not ok or not pcall(act, "join", iid, session) then
    if ok then
      r.activity, by_activity[iid] = nil, nil
      pcall(act, "complete", iid, "cancelled")
    end
    r.retries = (r.retries or 0) + 1
    if r.retries > 5 then return finish_run(session, "busy", "Run over: you are in another activity") end
    r.stage, r.wait_until = "wait", t + 2000
    return
  end
  r.retries = nil
  r.stopped_since, r.last, r.parked, r.press = nil, nil, nil, nil
  if r.again then  -- the parcel from before a lost connection: its clock and what was driven stay
    r.stage, r.again = "drop", nil
    return
  end
  r.to, r.leg_t = to, t
  r.straight = flat(from, to)
  r.budget = r.straight * 1.4 / pace + grace
  r.tr = judge.track(nil, t)
  r.stage = "drop"  -- last: until then the tick starts this leg again
  point(session, string.format("Parcel %d of %d", r.n + 1, PARCELS), to)
end

-- Adds to a counter and returns its new value, false when the store refuses. `memo[name]` keeps that value before it is
-- written: a call the server cuts off anywhere (its time limit) and runs again writes the same value, never adds twice.
local function reserve(memo, name, key, amount, ttl_s)
  local ok = pcall(function()
    memo[name] = memo[name] or (math.tointeger(msix.store.get(key)) or 0) + amount
    msix.store.set(key, memo[name], {ttl_s = ttl_s})
  end)
  return ok and memo[name] or false
end
-- Money for one parcel, inside the caps (reserved first, given back if the payment fails). Returns the dollars paid.
-- `r.bill` keeps what is decided and reserved: a call that was cut off (its time limit) and runs again uses nothing up twice.
local function pay(session, r, cash, share)
  local p, bill = players[session], r.bill
  local who = p.account_id or p.character_id
  local keys = {{"earned:" .. os.date("!%Y%m%d%H") .. ":" .. who, hourly_cap, 2 * 3600}, {"earned:" .. os.date("!%Y%m%d") .. ":" .. who, daily_cap, 2 * 86400}}
  local reserved, over = {}, false
  for n, k in ipairs(keys) do
    local v = reserve(bill, n, k[1], cash, k[3])
    local ok = v ~= false
    if ok then reserved[#reserved + 1] = k end
    if not ok or v > k[2] then
      over = true
      if ok then p.enough = k[1]:match(":(%d+):") end  -- this hour or this day
      break
    end
  end
  local paid = false
  if not over then
    local ok, err = pcall(act, "finish", r.activity, p.character_id, {time_ms = math.max(1, now() - r.leg_t), cash = cash, rp = math.floor(RP * share)})
    paid = ok
    if not ok then msix.log.warn("courier parcel not paid:", err) end
  end
  if paid then
    by_activity[r.activity] = nil
    r.activity = nil
    return cash
  end
  for _, k in ipairs(reserved) do pcall(msix.store.incr, k[1], -cash, {ttl_s = k[3]}) end
  drop_activity(r, over and "capped" or "failed")
  return nil, over and "capped" or "failed"
end

-- Somebody who stands at the address turns to the player and says thanks.
local function thanks(session)
  if not msix.npcs then return end
  local ok, people = pcall(msix.npcs.near, {session = session, radius = 10})
  local n = ok and type(people) == "table" and people[1]
  if n then prompts.react(session, n.entity, "handover") end
end
local function deliver(session, r, t)
  local p = players[session]
  r.bill = r.bill or {n = r.n + 1, late = (t - r.leg_t) / 1000 > r.budget}
  local late, last = r.bill.late, r.bill.n >= PARCELS
  r.at, r.n = r.to, r.bill.n
  -- How much of the way was seen driven: a hole that no stall explains costs its share, only a jump the whole parcel.
  local need = min_progress * math.max(0, r.straight - 2 * stop_radius)
  local share = need > 0 and math.max(0, math.min(1, r.tr.progress / need)) or 1
  if r.tr.tainted or share < 0.1 then
    r.on_time = false
    drop_activity(r, "not-driven")
    notify(session, "Parcel not paid: that drive had a jump in it")
  else
    if late then r.on_time = false end
    local cash = math.floor((BASE + math.floor(r.straight / PER_M)) * share) + (late and 0 or ON_TIME) + (last and r.on_time and ALL or 0)
    local got, why = r.bill.got, nil
    if not got then
      got, why = pay(session, r, cash, share)
      r.bill.got = got
    end
    if not got then
      r.bill = nil
      return finish_run(session, why, why == "capped" and "Run over: you have earned your courier money for now" or "Run over: the parcel could not be paid")
    end
    if not r.bill.counted then r.bill.counted, r.cash, r.paid = true, r.cash + got, r.paid + 1 end
    msix.emit("online.courier.parcel", {character_id = p.character_id, session = session, cash = got, late = late})
    thanks(session)
    if not last then notify(session, string.format("Parcel %d of %d: %s%s", r.n, PARCELS, money(got), late and " (late)" or "")) end
  end
  if last then
    if r.paid == PARCELS then
      msix.emit("online.courier.run", {character_id = p.character_id, session = session, parcels = r.paid, on_time = r.on_time})
    end
    return finish_run(session, "done", string.format("Run done: %s%s", money(r.cash), r.on_time and ", all on time" or ""))
  end
  r.bill = nil
  r.stage, r.wait_until = "wait", t  -- the next address in its own turn: paying was enough writes for this one
end

-- Whether what this stop is for happens now: pressed, or stopped long enough.
local function stopped(session, r, car, t, at)
  local moved = r.last and flat(car, r.last) / math.max(0.001, (t - r.last_t) / 1000) or 0
  if flat(car, at) > stop_radius or moved > stop_mps then r.stopped_since, r.parked, r.press = nil, nil, nil; return false end
  r.stopped_since = r.stopped_since or t
  r.parked = r.parked or t
  return r.press or t - r.stopped_since >= (prompts.can(session) and wait_ms or stop_ms)
end
-- Out of the vehicle that stands at the stop, and still there: the stop can be done on foot.
local function on_foot_at(session, r, t)
  if not r.parked or t - r.car_t >= walk_ms or r.stage == "wait" then return false end
  local ok, me = pcall(msix.world.player_pose, {session = session})
  return ok and type(me) == "table" and flat(me, r.stage == "load" and r.at or r.to) <= stop_radius * 2
end
local function show_stop(session, r)
  local want = {}
  if r.parked and r.stage ~= "wait" then
    local load = r.stage == "load"
    local at = load and r.at or r.to
    want["courier:stop"] = {x = at.x, y = at.y, z = at.z, radius = stop_radius, height = 10, vehicle = true,
                            title = load and "Depot" or string.format("Parcel %d of %d", r.n + 1, PARCELS),
                            options = {{id = "do", label = load and "Take parcels" or "Deliver"}}}
  end
  prompts.sync(session, want)
end
local function loaded(session, r, t)
  notify(session, PARCELS .. " parcels loaded")
  r.stage, r.wait_until, r.parked, r.press = "wait", t, nil, nil
end
local function tick(session, r, t)
  if r.bill then  -- cut off while it paid
    r.car_t = t
    return deliver(session, r, t)
  end
  local car = driving(session)
  if not car then
    if r.tr then judge.lost(r.tr) end
    r.last, r.stopped_since = nil, nil
    if on_foot_at(session, r, t) then
      if not r.press then return end
      r.car_t, r.walked = t, true  -- the time to get back into the vehicle starts now
      if r.stage == "load" then return loaded(session, r, t) end
      return deliver(session, r, t)
    end
    r.parked, r.press = nil, nil
    if r.walked and r.stage == "wait" and t >= r.wait_until then
      r.walked = nil
      return next_leg(session, r, t)
    end
    if t - r.car_t >= out_ms then finish_run(session, "left-car", "Run over: you left your vehicle") end
    return
  end
  r.car_t, r.walked = t, nil
  if r.stage == "wait" then
    if t >= r.wait_until then next_leg(session, r, t) end
    return
  end
  if t - r.leg_t > timeout_ms then return finish_run(session, "too-slow", "Run over: that took too long") end
  if r.stage == "load" then
    if stopped(session, r, car, t, r.at) then return loaded(session, r, t) end
  else
    if judge.step(J, r.tr, car, t, r.to) == "teleported" then
      return finish_run(session, "teleported", "Run over: you moved further than a car can drive")
    end
    if stopped(session, r, car, t, r.to) then return deliver(session, r, t) end
  end
  r.last, r.last_t = car, t
end
msix.timer.every(tick_ms, function()
  local t = now()
  for session, p in pairs(players) do
    local r = p.run
    if r then tick(session, r, t) end
    if r and p.run == r then show_stop(session, r) end
  end
end)

-- The activity ended under the run: the player went into a room, a race, another session.
local function activity_gone(e, info)
  if info.source ~= ACT or type(e) ~= "table" or type(e.instance_id) ~= "string" then return end
  if type(e.reason) == "string" and e.reason:sub(1, 8) == "courier-" then return end
  local session = by_activity[e.instance_id]
  local r = session and players[session] and players[session].run
  if r and r.activity == e.instance_id then finish_run(session, "moved", "Run over: you left the street") end
end
msix.on("online.activity.left", activity_gone)
msix.on("online.activity.ended", function(e, info)
  if type(e) == "table" and e.reason == "finished" then return end
  activity_gone(e, info)
end)

-- ---- sessions ------------------------------------------------------------------------------------------------------
local away = {}  -- character -> {run, t, session}: the connection was lost during a run
local function part(session, keep)
  local p = players[session]
  if not p then return end
  local r = p.run
  if keep and r then
    for id, a in pairs(away) do if now() - a.t > away_ms then away[id] = nil end end
    drop_activity(r, "away")
    away[p.character_id], p.run = {run = r, t = now(), session = session}, nil
  end
  finish_run(session, "left")
  players[session] = nil
  prompts.drop(session)
end
local function back(session, id)
  local a, t = away[id], now()
  away[id] = nil
  if not a or t - a.t > away_ms then return end
  local r = a.run
  r.session, r.leg_t = session, r.leg_t + (t - a.t)  -- the time away does not count
  r.car_t = t + away_ms                              -- time to load and to get back into a vehicle
  r.last, r.stopped_since, r.parked, r.press = nil, nil, nil, nil
  -- They may be put down somewhere else: the next position only anchors. A shorter way left is then not driven, not paid.
  if r.tr then r.tr.prev, r.tr.v = nil, 0 end
  if r.stage == "drop" then r.stage, r.wait_until, r.again = "wait", t, r.to end
  players[session].run = r
  if r.stage == "load" then point(session, "Load the parcels: stop at the depot", r.at)
  elseif r.again then point(session, string.format("Parcel %d of %d", r.n + 1, PARCELS), r.again) end
  notify(session, "Your courier run goes on. Get back into a vehicle")
end
msix.on("session.character_activated", function(e)
  if type(e) ~= "table" or type(e.session) ~= "string" or not e.character_id then return end
  for s, p in pairs(players) do if p.character_id == e.character_id or s == e.session then part(s, p.character_id == e.character_id) end end
  local ok, info = pcall(msix.session.get, {session = e.session})
  local acct = ok and type(info) == "table" and info.account_id or e.account_id
  players[e.session] = {character_id = e.character_id, account_id = acct and tostring(acct) or nil}
  back(e.session, e.character_id)
end)
-- "replaced": the player came back before the server noticed that the old connection was gone.
local function gone(e)
  if type(e) ~= "table" or type(e.session) ~= "string" then return end
  if e.reason ~= "replaced" then
    for id, a in pairs(away) do if a.session == e.session then away[id] = nil end end
  end
  part(e.session, e.reason == "replaced")
end
msix.on("session.suspended", function(e) if type(e) == "table" and type(e.session) == "string" then part(e.session, true) end end)
msix.on("session.character_deactivated", gone)
msix.on("session.closed", gone)
msix.on("gameplay.player.died", function(e)
  if type(e) ~= "table" then return end
  for s, p in pairs(players) do
    if p.run and p.character_id == e.character_id then finish_run(s, "died", "Run over: you died. Delivered parcels are paid") end
  end
end)

-- ---- commands and the city page --------------------------------------------------------------------------------------
local function duty(session, on)
  local p = players[session]
  if not p then error("invalid: choose a character first", 0) end
  if not ENABLED then error("unavailable: the courier job is closed", 0) end
  if not on then
    if not p.run then error("not-found: you have no parcels", 0) end
    local cash = p.run.cash
    finish_run(session, "stopped")
    return "Run over. Earned: " .. money(cash)
  end
  if p.run then error("already: you are on a run", 0) end
  if p.enough and os.date("!%Y%m%d%H"):sub(1, #p.enough) == p.enough then error("busy: you have earned your courier money for now", 0) end
  if not ready() then error("unavailable: the courier job is not set up on this server", 0) end
  local wait = (p.next_ok or 0) - now()
  if wait > 0 then error("busy: the next parcels are ready in " .. math.ceil(wait / 1000) .. " s", 0) end
  local car = driving(session)
  if not car then error("invalid: get into a car or on a bike first", 0) end
  if in_activity(session) then error("busy: finish your race, mission or taxi fare first", 0) end
  local depot = spot_near(car, depot_m, {})
  if not depot then error("unavailable: no depot around here. Drive into the city", 0) end
  local t = now()
  p.run = {session = session, stage = "load", at = depot, n = 0, paid = 0, cash = 0, on_time = true, done = {}, car_t = t, leg_t = t}
  point(session, "Load the parcels: stop at the depot", depot)
  notify(session, "Courier: " .. PARCELS .. " parcels. Load them at the depot")
  return "Load the parcels at the depot"
end
local function status(session)
  local p = players[session]
  if not p then return {duty = false, parcels = PARCELS, earned_today = 0, daily_cap = daily_cap} end
  local ok, v = pcall(msix.store.get, "earned:" .. os.date("!%Y%m%d") .. ":" .. (p.account_id or p.character_id))
  return {duty = p.run ~= nil, parcel = p.run and p.run.n or 0, parcels = PARCELS, earned_today = ok and tonumber(v) or 0, daily_cap = daily_cap,
          enabled = ENABLED and registered}
end
prompts = require("prompt").new(function(session)
  local r = players[session] and players[session].run
  if r and r.parked then r.press = true end  -- done by the next tick, a fifth of a second away
end)
msix.commands.register("courier", "courier <session> start | stop | status: the courier job", function(args)
  local what = args[2] or "status"
  if what == "start" or what == "stop" then return {text = duty(args[1], what == "start")} end
  if what == "status" then return status(args[1]) end
  error("invalid: courier start | stop | status", 0)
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
msix.exports.define("duty", answer(function(session, on) return duty(session, on == true) end), CITY)
msix.exports.define("status", function(session) return status(session) end, CITY)
msix.exports.define("city_now", function(c)
  local r = type(c) == "table" and players[c.session] and players[c.session].run
  if not r then return {rows = {}} end
  return {rows = {{id = "courier", title = "Courier", text = r.stage == "load" and "Take the parcels at the depot" or string.format("Parcel %d of %d", math.min(PARCELS, r.n + 1), PARCELS),
                   right = money(r.cash), hot = true, acts = {{a = "stop", label = "Stop"}}}}}
end, CITY)
msix.log.info("courier job:", #spots, "road spots,", PARCELS, "parcels a run")
