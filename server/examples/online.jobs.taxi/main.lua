-- SixM Online taxi job (online.jobs.taxi 1.1): fares in your own car, judged on the server, and rides players call.
--
--   taxi <session> start | stop | status
--   taxi <session> call [<most $>] | cancel      a player on foot calls a taxi (drivers on duty nearby hear it)
--   taxi <session> take <name>                   a driver on duty takes that call
--
-- On duty, in a road vehicle with at least two seats (not a plane, helicopter or boat), and in no other activity, the
-- server gives you a fare: drive to the pickup and stop there (within stop_radius_m, slower than stop_mps for stop_s);
-- the passenger is aboard; drive to the drop-off and stop there. The fare is paid through online.activities (each fare
-- is a one-player "taxi" activity, so its ledger pays it once), then the next one comes after cooldown_s.
--
-- Everything is judged from the server's own poses with the drive rules shared with online.street (judge.lua): a
-- teleport cancels the fare; a fare driven with a re-anchored jump of more than 100 m is not paid; out of the driver's
-- seat out_of_car_s, a death, or past give_up_factor time budgets, the passenger leaves. The passenger itself is the
-- driver's game's business (a later game module step); the server trusts nothing it reports.
--
-- Pay (Taxi Leonida by v3ry, MIT): the tier's base plus a dollar per per_m metres driven (counted steps, at most 1.5 times the
-- straight line), cut to late_factor past the time budget (max(32, (d + max(0, d - 650) * 0.42) / pace + grace) s).
-- A comfort bonus of up to comfort_bonus of the fare, from the server's own speed samples (a speed change faster than
-- harsh_mps2 between two moving samples is a jolt). Fares create money, so each character earns at most hourly_cap an hour and daily_cap a day.
-- Tiers rise with completed fares.
--
-- Player rides ([ride], 1.1): the passenger names the most they will pay; when they sit in the driver's car the most
-- is held (online.activities' escrow: a "taxi.ride" activity of both, its own token) and the meter runs on the
-- server-judged distance driven (judge.lua) while they ride. When they get out (ride.exit_s), the driver is paid
-- base + one unit per per_m metres, never above the most, less fee_percent; the passenger gets the rest back. No fare
-- under min_m or for a ride with a jump. Who ends the ride pays for it: the passenger leaving the server, dying, or
-- killing the driver is charged the metered fare so far; the driver leaving the car or the server, a teleport, a jump or
-- a driver killed by someone else give everything back. A most over rank_from needs rank min_rank. Money moves between players, so per pair of accounts at most pair_daily paid rides and per
-- driver's account at most daily_cap a day.
--
-- UI events: online.taxi.fare {stage = "pickup" | "dropoff", x, y, z, tier, budget_s?}, online.taxi.paid {cash, rp,
-- comfort, late}, online.taxi.ended {reason}, online.objective, online.blips (layer "taxi"), online.notify.

local cfg = msix.config
-- "$1,500"
local function money(n)
  return "$" .. (string.format("%d", math.floor(n)):reverse():gsub("(%d%d%d)", "%1,"):reverse():gsub("^,", ""))
end

local function setting(v, default, lo, hi)
  if type(v) ~= "number" or v ~= v then return default end
  if lo and v < lo then return lo end
  if hi and v > hi then return hi end
  return v
end
local speed = type(cfg.speed) == "table" and cfg.speed or {}
local tick_ms = math.floor(setting(cfg.tick_ms, 200, 50, 1000))
local max_gap_ms = math.max(tick_ms, setting(cfg.max_gap_ms, 1500, 200, 10000))
local stop_radius = setting(cfg.stop_radius_m, 25, 3, 100)
local stop_ms = setting(cfg.stop_s, 3, 0, 60) * 1000
local stop_mps = setting(cfg.stop_mps, 1, 0.1, 10)
local out_of_car_ms = setting(cfg.out_of_car_s, 10, 1, 120) * 1000
local cooldown_ms = setting(cfg.cooldown_s, 20, 0, 3600) * 1000
local min_trip = setting(cfg.min_trip_m, 300, 50)
local late_factor = setting(cfg.late_factor, 0.7, 0, 1)
local give_up = setting(cfg.give_up_factor, 3, 1, 20)
local rp_per_fare = math.floor(setting(cfg.rp_per_fare, 30, 0, 5000))
local hourly_cap = math.floor(setting(cfg.hourly_cap, 10000, 0))
local daily_cap = math.floor(setting(cfg.daily_cap, 50000, 0))
local per_m = setting(cfg.per_m, 24, 1)  -- a config from before 0.2.47 keeps its fares
local comfort_bonus = setting(cfg.comfort_bonus, 0, 0, 1)
local min_progress = setting(cfg.min_progress, 0.9, 0, 1)
local pickup_timeout_ms = setting(cfg.pickup_timeout_s, 300, 30, 3600) * 1000
local harsh = setting(cfg.harsh_mps2, 8, 1, 100)
local car_limit = setting(speed.vehicle_max_mps, 90, 10) * setting(speed.vehicle_tolerance, 1.2, 1)
local slack = setting(speed.slack_m, 3, 0)

local judge = require("judge")  -- identical to online.street's (tests/dev-tools.py checks)
local J = judge.new({car_limit = car_limit, slack = slack, tick_ms = tick_ms, max_gap_ms = max_gap_ms})
local flat = judge.flat
local function now() return msix.time.now_ms() end

local tiers = {}
for _, t in ipairs(type(cfg.tiers) == "table" and cfg.tiers or {}) do
  if type(t) == "table" and type(t.base) == "number" then tiers[#tiers + 1] = t end
end
table.sort(tiers, function(a, b) return (a.at or 0) < (b.at or 0) end)
if #tiers == 0 then tiers = {{at = 0, name = "Local", pickup = 180, leg = 420, pace = 10, grace = 52, base = 35}} end
local spots = {}
for _, p in ipairs(type(cfg.spots) == "table" and cfg.spots or {}) do
  if type(p) == "table" and type(p.x) == "number" and type(p.y) == "number" and type(p.z) == "number" then spots[#spots + 1] = p end
end

local ACT = "online.activities"
local function act(fn, ...) return msix.resources.call(ACT, fn, ...) end
local ride_token  -- the "taxi.ride" type's token: the escrow exports need it (online.activities stake_resources)
do
  local ok, err = pcall(act, "register_type", {id = "taxi", description = "A taxi fare", mode = "vehicle", min_players = 1,
                                               max_players = 1, lobby_ms = 0, countdown_s = 0, direct_join = false})
  if not ok then msix.log.warn("taxi activity type not registered:", err) end
  local ok2, res = pcall(act, "register_type", {id = "taxi.ride", description = "A taxi ride a player called", mode = "vehicle",
                                                min_players = 2, max_players = 2, lobby_ms = 60000, countdown_s = 0,
                                                direct_join = false})
  ride_token = ok2 and type(res) == "string" and res or nil
  if not ok2 then msix.log.warn("taxi.ride activity type not registered:", res) end
end
local ride_cfg = type(cfg.ride) == "table" and cfg.ride or {}
local rides_on = ride_cfg.enabled ~= false
local ride_min_most = math.floor(setting(ride_cfg.min_most, 100, 1))
local ride_max_most = math.max(ride_min_most, math.floor(setting(ride_cfg.max_most, 5000, 1)))
local ride_base = math.floor(setting(ride_cfg.base, 20, 0))
local ride_per_m = setting(ride_cfg.per_m, 24, 1)
local ride_min_m = setting(ride_cfg.min_m, 300, 0)
local ride_fee = setting(ride_cfg.fee_percent, 5, 0, 50)
local ride_exit_ms = setting(ride_cfg.exit_s, 3, 1, 60) * 1000
local ride_call_ms = setting(ride_cfg.call_s, 120, 10, 3600) * 1000
local ride_hear_m = setting(ride_cfg.hear_m, 1500, 100, 10000)
local ride_pair_daily = math.floor(setting(ride_cfg.pair_daily, 5, 0))
local ride_daily_cap = math.floor(setting(ride_cfg.daily_cap, 20000, 0))
local ride_rank_from = math.floor(setting(ride_cfg.rank_from, 500, 0))
local ride_min_rank = math.floor(setting(ride_cfg.min_rank, 5, 0))

-- ---- players -------------------------------------------------------------------------------------------------------
local players = {}  -- session -> {character_id, name, duty = fare state or nil}
local function send(session, name, data)
  local ok, err = pcall(msix.ui.send, {session = session, name = name, data = data})
  if not ok then msix.log.warn("ui.send", name, "failed:", err) end
end
local function notify(session, text) send(session, "online.notify", {text = text:sub(1, 120)}) end
local function objective(session, text, at)
  if at then send(session, "online.objective", {text = text:sub(1, 120), x = at.x, y = at.y, z = at.z})
  else send(session, "online.objective", {text = ""}) end
end
local function blip(session, at)
  send(session, "online.blips", {layer = "taxi", blips = at and {{id = "taxi", kind = "objective", as = "taxi", x = at.x, y = at.y, z = at.z}} or {}})
end

local NOT_ON_ROADS = {plane = true, helicopter = true, boat = true}
local models
local function model_info(model)
  if not models then
    local ok, m = pcall(msix.vehicles.models)
    if ok and type(m) == "table" then models = m else return nil end
  end
  local m = models[model]
  return type(m) == "table" and m or nil
end
-- A shared street car (stolen from traffic) that the player drives does as well: seat_of knows only SixM's own vehicles.
local function street_car(session)
  if type(msix.npcs) ~= "table" or type(msix.npcs.street_car) ~= "function" then return nil end
  local ok, v = pcall(msix.npcs.street_car, {session = session})
  return ok and type(v) == "table" and type(v.x) == "number" and type(v.y) == "number" and type(v.z) == "number" and v or nil
end
-- The player's taxi: a road vehicle with at least two seats that they drive, near them. nil otherwise.
local function driving(session)
  local p = players[session]
  if not p then return nil end
  local okp, me = pcall(msix.world.player_pose, {session = session})
  local ok, seat = pcall(msix.vehicles.seat_of, {character_id = p.character_id})
  if not okp or type(me) ~= "table" then return nil end
  if not ok or type(seat) ~= "table" then
    local s = street_car(session)
    local info = s and model_info(s.model)  -- a model the list does not know: a street car seats two
    if not s or info and (tonumber(info.seats) or 2) < 2 or flat(s, me) > 30 then return nil end
    return {x = s.x, y = s.y, z = s.z, speed = tonumber(s.speed)}
  end
  if seat.seat ~= 0 then return nil end
  local got, v = pcall(msix.vehicles.get, {vehicle_id = seat.vehicle_id})
  local at = got and type(v) == "table" and v.location
  if type(at) ~= "table" or type(at.x) ~= "number" or type(at.y) ~= "number" or type(at.z) ~= "number" then return nil end
  local info = model_info(v.model)
  if not info or NOT_ON_ROADS[info.category or ""] or (tonumber(info.seats) or 0) < 2 then return nil end
  if flat(at, me) > 30 then return nil end
  local vel = type(v.velocity) == "table" and v.velocity or nil  -- the driver's own reported velocity, when given
  local spd = vel and type(vel.x) == "number" and type(vel.y) == "number" and math.sqrt(vel.x ^ 2 + vel.y ^ 2) or nil
  return {x = at.x, y = at.y, z = at.z, speed = spd}
end
local function in_activity(session)
  local p = players[session]
  local ok, iid = pcall(act, "activity_of", p.character_id)
  return ok and type(iid) == "string" and iid ~= ""
end

-- ---- fares ---------------------------------------------------------------------------------------------------------
local function store_num(key) local ok, v = pcall(msix.store.get, key); return ok and tonumber(v) or 0 end
local function tier_of(character_id)
  local done = store_num("fares:" .. character_id)
  local t = tiers[1]
  for _, tier in ipairs(tiers) do if done >= (tier.at or 0) then t = tier end end
  return t
end
-- A road spot about `want` metres from `from` (between 0.6 and 1.6 times), and not `avoid`.
local function spot_near(from, want, avoid, at_least)
  local best, best_score
  for _, p in ipairs(spots) do
    local d = flat(from, p)
    if p ~= avoid and d >= want * 0.6 and d <= want * 1.6 and d >= (at_least or 0) then
      local score = math.abs(d - want) + math.random() * want * 0.3  -- not always the same fare
      if not best_score or score < best_score then best, best_score = p, score end
    end
  end
  return best
end
local function budget_s(tier, d)
  return math.max(32, (d + math.max(0, d - 650) * 0.42) / (tier.pace or 10) + (tier.grace or 40))
end

local by_activity = {}  -- the running fare's activity instance -> session
local function end_fare(session, reason, text)
  local p = players[session]
  local f = p and p.duty
  if not f or not f.stage then return end
  if f.activity then
    by_activity[f.activity] = nil
    pcall(act, "leave", session, "taxi-" .. reason)
    pcall(act, "complete", f.activity, "cancelled")
  end
  f.stage, f.activity, f.bill, f.next_at = nil, nil, nil, now() + cooldown_ms
  objective(session, "")
  blip(session, nil)
  send(session, "online.taxi.ended", {reason = reason})
  if text then notify(session, text) end
end

local function offer(session, t)
  local p = players[session]
  local f = p.duty
  local car = driving(session)
  if not car or in_activity(session) then f.next_at = t + 5000; return end
  local tier = tier_of(p.character_id)
  local pickup = spot_near(car, tier.pickup or 180, nil)
  local dropoff = pickup and spot_near(pickup, tier.leg or 420, pickup, min_trip)
  if not pickup or not dropoff then
    f.next_at = t + 30000
    if not f.told_none then notify(session, "No fares here. Drive into the city"); f.told_none = true end
    return
  end
  f.told_none = nil
  local ok, iid = pcall(act, "create", "taxi", {name = "Taxi fare", key = "taxi-" .. tier.name:lower(), max_players = 1, min_players = 1,
                                                lobby_ms = 0, countdown_s = 0, rewards = {}})
  if not ok or not pcall(act, "join", iid, session) then
    if ok then pcall(act, "complete", iid, "cancelled") end
    f.next_at = t + 10000
    return
  end
  f.activity, f.tier, f.pickup, f.dropoff = iid, tier, pickup, dropoff
  f.stage, f.stopped_since, f.car_ms, f.offered = "pickup", nil, t, t
  by_activity[iid] = session
  objective(session, "Taxi: pick up the passenger", pickup)
  blip(session, pickup)
  send(session, "online.taxi.fare", {stage = "pickup", x = pickup.x, y = pickup.y, z = pickup.z, tier = tier.name})
  notify(session, "New fare (" .. tier.name .. "): pick up the passenger")
end

local function board(session, f, car, t)
  local d = flat(f.pickup, f.dropoff)
  f.stage, f.stopped_since = "dropoff", nil
  f.tr = judge.track(car, t)
  f.started, f.budget, f.straight, f.driven, f.comfort, f.last_v = t, budget_s(f.tier, d), d, 0, 100, nil
  objective(session, "Taxi: take the passenger to the drop-off", f.dropoff)
  blip(session, f.dropoff)
  send(session, "online.taxi.fare", {stage = "dropoff", x = f.dropoff.x, y = f.dropoff.y, z = f.dropoff.z, tier = f.tier.name,
                                     budget_s = math.floor(f.budget)})
  notify(session, string.format("Passenger aboard: %d s to the drop-off", math.floor(f.budget)))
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
-- The fare. The server may cut the call off anywhere (its time limit): `f.bill` then keeps what is decided and reserved, and the
-- next tick goes on with it. online.activities pays it once.
local function pay(session, f, t)
  local p = players[session]
  t = f.bill and f.bill.t or t
  local secs = (t - f.started) / 1000
  if f.tr.tainted then return end_fare(session, "jumped", "Fare not paid: your car jumped during the ride") end
  -- A hole in the ride that no stall explains costs its share of the fare, only a jump all of it.
  local share = math.min(1, f.tr.progress / math.max(1, min_progress * f.straight))
  if share < 0.1 then return end_fare(session, "not-driven", "Fare not paid: the ride was not driven") end
  local billable = math.min(f.driven, f.straight * 1.5)
  local fare = (f.tier.base or 35) + math.floor(billable / per_m)
  local late = secs > f.budget
  if late then fare = math.floor(fare * late_factor) end
  fare = math.floor(fare * share)
  local bonus = math.floor(fare * comfort_bonus * math.max(0, f.comfort - 70) / 30)
  local cash = fare + bonus
  -- Caps: reserve first, give back if the payment fails.
  local who = p.account_id or p.character_id  -- per account: several characters do not multiply the caps
  local hk, dk = "earned:" .. os.date("!%Y%m%d%H") .. ":" .. who, "earned:" .. os.date("!%Y%m%d") .. ":" .. who
  f.bill = f.bill or {t = t}
  local h, d = reserve(f.bill, "h", hk, cash, 2 * 3600), reserve(f.bill, "d", dk, cash, 2 * 86400)
  local okh, okd = h ~= false, d ~= false
  if not okh or not okd or h > hourly_cap or d > daily_cap then
    if okh then pcall(msix.store.incr, hk, -cash, {ttl_s = 2 * 3600}) end
    if okd then pcall(msix.store.incr, dk, -cash, {ttl_s = 2 * 86400}) end
    if okh and okd then p.enough = os.date(d > daily_cap and "!%Y%m%d" or "!%Y%m%d%H") end
    return end_fare(session, "capped", rides_on and "You have earned your taxi money for now. Players can still call you"
                                       or "You have earned your taxi money for now")
  end
  local ok, res = pcall(act, "finish", f.activity, p.character_id, {time_ms = math.floor(secs * 1000), cash = cash, rp = math.floor(rp_per_fare * share)})
  if not ok then
    pcall(msix.store.incr, hk, -cash, {ttl_s = 2 * 3600})
    pcall(msix.store.incr, dk, -cash, {ttl_s = 2 * 86400})
    msix.log.warn("taxi fare not paid:", res)
    return end_fare(session, "failed", "The fare could not be paid")
  end
  by_activity[f.activity] = nil
  f.activity = nil  -- finished: nothing to cancel
  f.stage, f.bill, f.next_at = nil, nil, t + cooldown_ms
  pcall(msix.store.incr, "fares:" .. p.character_id, 1)
  objective(session, "")
  blip(session, nil)
  send(session, "online.taxi.paid", {cash = cash, rp = math.floor(rp_per_fare * share), comfort = f.comfort, late = late})
  notify(session, string.format("Fare paid: %s%s%s", money(cash), bonus > 0 and string.format(" (%s smooth ride)", money(bonus)) or "",
                                late and " (late)" or ""))
end

local function stopped(f, car, t, at)
  if flat(car, at) > stop_radius then f.stopped_since = nil; return false end
  local v = f.last_pose and flat(car, f.last_pose) / math.max(0.001, (t - f.last_pose_ms) / 1000) or 0
  if v > stop_mps then f.stopped_since = nil; return false end
  f.stopped_since = f.stopped_since or t
  return t - f.stopped_since >= stop_ms
end

local function tick_fare(session, t)
  local p = players[session]
  local f = p.duty
  if not f.stage then
    -- At the cap: no more fares this hour (or day), none would be paid. Players' rides have their own cap.
    if p.enough and os.date("!%Y%m%d%H"):sub(1, #p.enough) == p.enough then return end
    if t >= (f.next_at or 0) then offer(session, t) end
    return
  end
  if f.bill then return pay(session, f, t) end  -- cut off while it paid
  local car = driving(session)
  if not car then
    if f.tr then judge.lost(f.tr) end
    if t - f.car_ms >= out_of_car_ms then return end_fare(session, "left-car", "The passenger left: you left the driver's seat") end
    f.last_pose = nil
    return
  end
  f.car_ms = t
  if f.stage == "pickup" then
    if t - f.offered > pickup_timeout_ms then return end_fare(session, "no-show", "The passenger took another ride") end
    if stopped(f, car, t, f.pickup) then board(session, f, car, t) end
  else
    local res, from = judge.step(J, f.tr, car, t, f.dropoff)
    if res == "teleported" then return end_fare(session, "teleported", "Fare cancelled: you moved further than a car can drive") end
    if res == "counted" then
      f.driven = f.driven + flat(from, car)
      -- Comfort from the driver's own reported speed only (positions jitter with the network): a change faster than
      -- harsh_mps2 between two moving samples is a jolt. Without a reported speed, comfort is not measured.
      if car.speed and f.last_v and car.speed > 0.5 and f.last_v > 0.5 and math.abs(car.speed - f.last_v) / (tick_ms / 1000) > harsh then
        f.comfort = math.max(0, f.comfort - 10)
      end
    end
    f.last_v = car.speed
    if (t - f.started) / 1000 > f.budget * give_up then return end_fare(session, "too-slow", "The passenger gave up and left") end
    if res ~= "teleported" and stopped(f, car, t, f.dropoff) then return pay(session, f, t) end
  end
  f.last_pose, f.last_pose_ms = car, t
end


-- ---- player rides --------------------------------------------------------------------------------------------------
local calls = {}   -- passenger session -> {most, at, t}
local rides = {}   -- driver session -> ride {passenger, most, stage, activity, tr, driven, out_since, car_ms}
local riding = {}  -- passenger session -> driver session
local function pose_of(session)
  local ok, p = pcall(msix.world.player_pose, {session = session})
  return ok and type(p) == "table" and p or nil
end
local function seat_of(session)
  local p = players[session]
  local ok, seat = pcall(msix.vehicles.seat_of, {character_id = p.character_id})
  return ok and type(seat) == "table" and seat or nil
end
local function name_of(session) return players[session] and players[session].name or "A player" end
local function account(session) local p = players[session]; return p and p.account_id end

-- The end of a ride. The server may cut the call off anywhere (its time limit): the ride then stays with `r.ending`, and the
-- tick ends it. online.activities moves the money once, and neither player stays in the activity.
local function close_ride(driver, r)
  local e = r.ending
  local reason, fare = e.reason, e.fare
  e.at, e.tries = now() + 1000, e.tries + 1
  local line_d, line_p = "Ride over", "Ride over"
  if r.activity then
    if fare and fare > 0 and e.tries <= 10 then
      local okp, res = pcall(act, "settle_split", ride_token, r.activity, e.passenger_id, e.driver_id, fare, ride_fee)
      if not okp and tostring(res):find("already settled", 1, true) then  -- this ran before and was cut off after it paid
        line_d, line_p = "Ride paid", string.format("Ride: %s paid", money(fare))
      elseif okp then
        line_d = string.format("Ride paid: %s%s", money(res.paid), res.pending and " (in a moment)" or "")
        line_p = string.format("Ride: %s paid, %s back", money(fare), money(res.refunded))
      else
        msix.log.warn("taxi ride not paid:", res)
        if r.give_back then r.give_back() end
        pcall(act, "refund", ride_token, r.activity)
        line_d, line_p = "The ride could not be paid", "The ride could not be paid: your money is back"
      end
    else
      pcall(act, "refund", ride_token, r.activity)
      line_p = "Ride over: your money is back"
    end
    for _, s in ipairs({driver, r.passenger}) do pcall(act, "leave", s, "taxi-" .. reason) end
    pcall(act, "complete", r.activity, (fare and fare > 0) and "finished" or "cancelled")
  end
  rides[driver], riding[r.passenger] = nil, nil
  objective(driver, "")
  blip(driver, nil)
  notify(driver, line_d .. (reason ~= "done" and (" (" .. reason .. ")") or ""))
  notify(r.passenger, line_p .. (reason ~= "done" and (" (" .. reason .. ")") or ""))
end

local function end_ride(driver, reason, fare)
  local r = rides[driver]
  if not r or r.ending then return end
  r.ending = {reason = reason, fare = fare, tries = 0, driver_id = players[driver] and players[driver].character_id,
              passenger_id = players[r.passenger] and players[r.passenger].character_id}
  close_ride(driver, r)
end

-- Ends a ride with the metered fare so far (capped at the most), inside the pair and daily limits; nothing for a
-- jumped ride. Used when the passenger gets out, and when the passenger ends the ride another way.
local function charge(driver, reason)
  local r = rides[driver]
  if not r or r.ending then return end
  if r.stage ~= "ride" or r.tr.tainted then return end_ride(driver, reason) end
  local fare = math.min(r.most, ride_base + math.floor(r.driven / ride_per_m))
  local a, b = account(driver), account(r.passenger)
  if not a or not b or a == b then return end_ride(driver, "no fare between one account's characters") end
  local pk = "ridepair:" .. os.date("!%Y%m%d") .. ":" .. (a < b and (a .. "|" .. b) or (b .. "|" .. a))
  local dk = "ridepaid:" .. os.date("!%Y%m%d") .. ":" .. a
  r.fare = r.fare or fare  -- a charge that was cut off and runs again: the fare it reserved
  fare = r.fare
  local pn, dn = reserve(r, "pn", pk, 1, 2 * 86400), reserve(r, "dn", dk, fare, 2 * 86400)
  local okp, okd = pn ~= false, dn ~= false
  local function give_back()
    if okp then pcall(msix.store.incr, pk, -1, {ttl_s = 2 * 86400}) end
    if okd then pcall(msix.store.incr, dk, -fare, {ttl_s = 2 * 86400}) end
  end
  if not okp or not okd or pn > ride_pair_daily or dn > ride_daily_cap then
    give_back()
    return end_ride(driver, "the daily ride limit is reached")
  end
  r.give_back = give_back  -- end_ride calls it if the split fails
  end_ride(driver, reason, fare)
end

local function board_ride(driver, r, car, t)
  if in_activity(r.passenger) then return end_ride(driver, "busy") end
  local okc, iid = pcall(act, "create", "taxi.ride", {name = "Taxi ride", key = "taxi-ride", max_players = 2, min_players = 2,
                                                     lobby_ms = 60000, countdown_s = 0, rewards = {}})
  if not okc then return end_ride(driver, "busy") end
  r.activity = iid
  for _, s in ipairs({driver, r.passenger}) do
    if not pcall(act, "join", iid, s) then return end_ride(driver, "busy") end
  end
  if not pcall(act, "stake", ride_token, iid, players[r.passenger].character_id, r.most) then
    return end_ride(driver, "the passenger can't cover " .. money(r.most))
  end
  r.stage, r.tr, r.driven, r.car_ms = "ride", judge.track(car, t), 0, t
  objective(driver, "")
  blip(driver, nil)
  notify(driver, "Meter on: drive " .. name_of(r.passenger) .. " where they want to go")
  notify(r.passenger, string.format("Meter on: up to %s. Get out to end the ride", money(r.most)))
end

local function tick_ride(driver, r, t)
  local car = driving(driver)
  if not car then
    if r.tr then judge.lost(r.tr) end
    if t - (r.car_ms or t) >= out_of_car_ms then return end_ride(driver, "the driver left the car") end
    return
  end
  r.car_ms = t
  local seat = seat_of(r.passenger)
  local mine = seat_of(driver)
  local pp = pose_of(r.passenger)
  local near = 5 + ((r.tr and r.tr.v) or 0) * 0.5  -- a passenger's position may trail the car a little at speed
  local aboard = seat and mine and seat.vehicle_id == mine.vehicle_id and seat.seat ~= 0 and pp ~= nil and flat(pp, car) <= near
  if r.stage == "pickup" then
    if t - r.t > ride_call_ms * 2 then return end_ride(driver, "no-show") end
    if aboard then return board_ride(driver, r, car, t) end
    local at = pose_of(r.passenger)
    if at and (not r.shown or t - r.shown > 3000) then
      r.shown = t
      objective(driver, "Taxi: pick up " .. name_of(r.passenger), at)
      blip(driver, at)
    end
    return
  end
  local res, from = judge.step(J, r.tr, car, t, nil)
  if res == "teleported" then return end_ride(driver, "teleported") end
  if res == "counted" and aboard then r.driven = r.driven + flat(from, car) end
  if aboard then r.out_since = nil return end
  r.out_since = r.out_since or t
  if t - r.out_since < ride_exit_ms then return end
  -- The passenger got out: the fare.
  if r.tr.tainted or r.driven < ride_min_m then return end_ride(driver, r.tr.tainted and "jumped" or "too short") end
  charge(driver, "done")
end

msix.timer.every(tick_ms, function()
  local t = now()
  for driver, r in pairs(rides) do
    if r.ending and t >= r.ending.at then close_ride(driver, r); break end
  end
  for session, p in pairs(players) do
    if rides[session] and rides[session].ending then  -- above
    elseif rides[session] then tick_ride(session, rides[session], t)
    elseif p.duty then tick_fare(session, t) end
  end
  for session, c in pairs(calls) do
    if t - c.t > ride_call_ms then
      calls[session] = nil
      notify(session, "No taxi took your call")
    end
  end
end)

-- online.activities ended the fare's activity under it (the driver changed instance: an apartment, a garage, a room):
-- the fare ends at once, with the reason.
local function activity_gone(e, info)
  if info.source ~= ACT or type(e) ~= "table" or type(e.instance_id) ~= "string" then return end
  for driver, r in pairs(rides) do
    if r.activity == e.instance_id and not (type(e.reason) == "string" and e.reason:sub(1, 5) == "taxi-") then
      -- Who left decides who pays: the passenger (a dropped connection, a room) is charged the meter; the driver, or
      -- the activity ending under both, gives everything back.
      local pass = players[r.passenger]
      if pass and e.character_id == pass.character_id then return charge(driver, "the passenger left") end
      return end_ride(driver, "the driver left the street")
    end
  end
  local session = by_activity[e.instance_id]
  if not session then return end
  if type(e.reason) == "string" and e.reason:sub(1, 5) == "taxi-" then return end  -- our own leave
  local p = players[session]
  if p and p.duty and p.duty.activity == e.instance_id then
    end_fare(session, "moved", "Fare cancelled: you left the street (a room, an apartment or a garage)")
  end
end
msix.on("online.activity.left", activity_gone)
msix.on("online.activity.ended", function(e, info)
  if type(e) == "table" and e.reason == "finished" then return end
  activity_gone(e, info)
end)

-- ---- sessions ------------------------------------------------------------------------------------------------------
msix.on("session.character_activated", function(e)
  if type(e) ~= "table" or type(e.session) ~= "string" then return end
  local name = e.character_id
  local ok, info = pcall(msix.session.get, {session = e.session})
  if ok and type(info) == "table" and info.display_name then name = info.display_name end
  local acct = (ok and type(info) == "table" and info.account_id) or e.account_id
  players[e.session] = {character_id = e.character_id, name = tostring(name):sub(1, 32), account_id = acct and tostring(acct) or nil}
end)
local function gone(e)
  if type(e) ~= "table" or type(e.session) ~= "string" or not players[e.session] then return end
  if rides[e.session] then end_ride(e.session, "the driver left") end
  if riding[e.session] then charge(riding[e.session], "the passenger left") end
  calls[e.session] = nil
  end_fare(e.session, "left")
  players[e.session] = nil
end
msix.on("session.character_deactivated", gone)
msix.on("session.closed", gone)
msix.on("gameplay.player.died", function(e)
  if type(e) ~= "table" or not e.character_id then return end
  for s, p in pairs(players) do
    if p.character_id == e.character_id then
      if rides[s] then  -- killed by their own passenger: the passenger pays
        local pass = rides[s].passenger
        if players[pass] and e.source == players[pass].character_id then charge(s, "the passenger killed the driver")
        else end_ride(s, "the driver died") end
      end
      if riding[s] then  -- the passenger died: charged, unless their own driver killed them
        local drv = players[riding[s]]
        if drv and e.source == drv.character_id then end_ride(riding[s], "the driver killed the passenger")
        else charge(riding[s], "the passenger died") end
      end
      if p.duty then end_fare(s, "died", "The passenger left: you died") end
    end
  end
end)

-- ---- command -------------------------------------------------------------------------------------------------------
-- On or off duty; "code: sentence" when it cannot be. Also for the city page's job list (export duty).
local function duty(session, on)
  local p = players[session]
  if not p then error("invalid: choose a character first", 0) end
  if on then
    if p.duty then error("already: you are on duty", 0) end
    if not driving(session) then error("invalid: get into a car with a passenger seat first", 0) end
    if in_activity(session) then error("busy: leave your race, mission or match first", 0) end
    p.duty = {next_at = math.max(0, p.next_ok or 0)}  -- stop-and-start keeps the cooldown (no rerolling fares)
    notify(session, "On duty: fares come to you. /taxi stop to stop")
    return {duty = true, tier = tier_of(p.character_id).name}
  end
  if not p.duty then error("not-found: you are not on duty", 0) end
  end_fare(session, "stopped")
  p.next_ok = p.duty.next_at
  p.duty = nil
  return {duty = false}
end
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
do
  local city = {allow = type(cfg.city_resources) == "table" and cfg.city_resources or {"online.city"}}
  msix.exports.define("duty", answer(function(session, on) return duty(session, on == true) end), city)
  msix.exports.define("status", function(session) return {duty = players[session] ~= nil and players[session].duty ~= nil} end, city)
end

msix.commands.register("taxi", "taxi <session> start | stop | status | call [<most>] | cancel | take <name>: the taxi job", function(args)
  local session, what = args[1], args[2] or "status"
  local p = players[session]
  if not p then error("invalid: choose a character first", 0) end
  if what == "start" or what == "stop" then return duty(session, what == "start") end
  if what == "call" then
    if not rides_on or not ride_token then error("invalid: this server has no player taxi rides", 0) end
    if driving(session) or riding[session] then error("invalid: you are in a car already", 0) end
    if in_activity(session) then error("busy: leave your race, mission or match first", 0) end
    local most = math.floor(tonumber(args[3] and args[3]:gsub("^%$", "") or "") or 300)
    if most < ride_min_most or most > ride_max_most then error(string.format("invalid: %s to %s", money(ride_min_most), money(ride_max_most)), 0) end
    if most > ride_rank_from then
      local okr, prof = pcall(msix.resources.call, "online.progression", "profile", p.character_id)
      local rank = okr and type(prof) == "table" and prof.progression and tonumber(prof.rank) or 0
      if rank < ride_min_rank then error(string.format("not-permitted: over %s needs rank %d", money(ride_rank_from), ride_min_rank), 0) end
    end
    local at = pose_of(session)
    if not at then error("invalid: you are not in the world", 0) end
    calls[session] = {most = most, at = at, t = now()}
    local heard = 0
    for s, q in pairs(players) do
      if s ~= session and q.duty and not rides[s] then
        local car = driving(s)
        if car and flat(car, at) <= ride_hear_m then
          heard = heard + 1
          notify(s, string.format("%s wants a taxi, up to %s: /taxi take %s", p.name, money(most), p.name))
        end
      end
    end
    notify(session, heard > 0 and "Taxi called: a driver will pick you up" or "Taxi called: no driver on duty nearby yet")
    return {called = true, most = most, drivers = heard}
  end
  if what == "cancel" then
    if not calls[session] then error("not-found: you have no taxi call", 0) end
    calls[session] = nil
    return {cancelled = true}
  end
  if what == "take" then
    if not p.duty then error("invalid: go on duty first (/taxi start)", 0) end
    if rides[session] then error("busy: you have a passenger", 0) end
    local who = args[3] and table.concat(args, " ", 3):lower()
    local mine = driving(session)
    local passenger, best
    for s, c in pairs(calls) do
      if players[s] and (not who or players[s].name:lower():sub(1, #who) == who) then
        local d = mine and flat(mine, c.at) or 0
        if not best or d < best then passenger, best = s, d end  -- the nearest call
      end
    end
    if not passenger then error("not-found: no taxi call from " .. tostring(args[3]), 0) end
    if account(passenger) and account(passenger) == p.account_id then error("not-permitted: that's your own account", 0) end
    local c = calls[passenger]
    calls[passenger] = nil
    end_fare(session, "stopped")  -- an NPC fare in progress makes way
    rides[session] = {passenger = passenger, most = c.most, stage = "pickup", t = now(), car_ms = now()}
    riding[passenger] = session
    notify(passenger, p.name .. " is coming: get in their car (not the driver's seat)")
    return {taking = players[passenger].name, most = c.most}
  end
  if what == "status" then
    local f = p.duty
    return {duty = f ~= nil, stage = f and f.stage or nil, tier = tier_of(p.character_id).name,
            fares = math.floor(store_num("fares:" .. p.character_id))}
  end
  error("invalid: taxi start | stop | status", 0)
end)

msix.log.info("taxi job:", #spots, "road spots,", #tiers, "tiers")
