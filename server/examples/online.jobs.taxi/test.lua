-- Tests of online.jobs.taxi: sixm-server --test-resource server/examples/online.jobs.taxi
-- (or lua5.4 sdk/lua/sixm_test.lua server/examples/online.jobs.taxi).
--
-- A straight road along +y with spots every 100 m; the driver's car and seat come from tables the test moves.

local function setup(s, config)
  local W = {poses = {}, seats = {}, cars = {}, calls = {}, paid = {}, activity = {}, money = {}, stakes = {}, accounts = {}}
  s:stub("world.player_pose", function(q) return W.poses[q.session] end, "world.read")
  s:stub("npcs.street_car", function(q) return W.street and W.street(q) end, "sixm.npcs")
  s:stub("vehicles.seat_of", function(q) return W.seats[q.character_id] end, "vehicles.read")
  s:stub("vehicles.get", function(q) return W.cars[q.vehicle_id] end, "vehicles.read")
  s:stub("vehicles.models", function()
    return {cab = {category = "sedan", seats = 4}, bike = {category = "motorcycle", seats = 1}, heli = {category = "helicopter", seats = 4}}
  end, "vehicles.read")
  s:stub("instances.of", function() return {instance = "w1"} end, "instances.read")
  s:stub("session.get", function(q) return {display_name = "Name" .. q.session, account_id = W.accounts[q.session] or ("acct-" .. q.session)} end, "sessions.read")
  s:dependency("gameplay.characters", {exports = {}})
  s:dependency("online.progression", {exports = {profile = function() return {progression = true, rank = 10} end}})
  local n = 0
  local function log(...) W.calls[#W.calls + 1] = table.concat({...}, " ") end
  s:dependency("online.activities", {exports = {
    register_type = function(def) log("register", def.id); return def.id .. "-token" end,
    stake = function(tok, iid, id, amount)
      if tok ~= "taxi.ride-token" then error("not-permitted: token", 0) end
      if (W.money[id] or 1000) < amount then error("not-enough: funds", 0) end
      W.money[id] = (W.money[id] or 1000) - amount
      W.stakes[iid] = {[id] = amount}
      return true
    end,
    settle_split = function(tok, iid, payer, payee, amount, fee)
      if not W.stakes[iid] then error("invalid: already settled", 0) end
      local st = W.stakes[iid][payer]
      local f = math.floor(amount * fee / 100)
      W.money[payee] = (W.money[payee] or 1000) + amount - f
      W.money[payer] = W.money[payer] + st - amount
      W.stakes[iid] = nil
      return {paid = amount - f, fee = f, refunded = st - amount}
    end,
    refund = function(tok, iid)
      for id, amount in pairs(W.stakes[iid] or {}) do W.money[id] = W.money[id] + amount end
      W.stakes[iid] = nil
      return true
    end,
    create = function() n = n + 1; return "t" .. n end,
    join = function(iid, session) W.activity["c-" .. session] = iid; log("join", iid); return {instance_id = iid} end,
    leave = function(session, reason) W.activity["c-" .. session] = nil; log("leave", reason); return true end,
    finish = function(iid, id, info) W.activity[id] = nil; W.paid[#W.paid + 1] = info.cash; log("finish", iid, tostring(info.cash)); return {} end,
    complete = function(iid, reason) log("complete", iid, reason); return {} end,
    activity_of = function(id) return W.activity[id] end,
  }})
  local spots = {}
  for y = 0, 3000, 100 do spots[#spots + 1] = {x = 0.0, y = y + 0.0, z = 0.0} end
  local c = {spots = spots, cooldown_s = 5}
  for k, v in pairs(config or {}) do c[k] = v end
  s:config(c)
  s:start()
  return W
end
local function driver(s, W, session, x, y, model)
  local id = "c-" .. session
  W.poses[session] = {x = x, y = y, z = 0}
  W.seats[id] = {vehicle_id = "v-" .. session, seat = 0}
  W.cars["v-" .. session] = {model = model or "cab", location = {x = x, y = y, z = 0}}
  s:player({session = session, name = "Name" .. session, character_id = id})
  s:emit("session.character_activated", {session = session, character_id = id})
end
local function move(W, session, x, y, speed)
  W.poses[session] = {x = x, y = y, z = 0}
  if W.rider and W.rider_of == session then W.poses[W.rider] = {x = x + 1, y = y, z = 0} end  -- the passenger rides along
  W.cars["v-" .. session].location = {x = x, y = y, z = 0}
  W.cars["v-" .. session].velocity = speed and {x = 0, y = speed, z = 0} or nil  -- the driver's reported velocity
end
local function drive_to(s, W, session, y, mps)
  local at = W.cars["v-" .. session].location
  local steps = math.max(1, math.ceil(math.abs(y - at.y) / (mps or 15) * 5))
  local x, y0 = at.x, at.y
  for i = 1, steps do
    move(W, session, x, y0 + (y - y0) * i / steps, i < steps and (mps or 15) or 0)
    s:advance(200)
  end
end
local function sent(s, session, name)
  local out = {}
  for _, m in ipairs(s:messages({to = session, name = name})) do out[#out + 1] = m.data end
  return out
end
local function last(s, session, name) local a = sent(s, session, name); return a[#a] end
local function told(s, session, pattern)
  for _, m in ipairs(sent(s, session, "online.notify")) do if m.text:find(pattern) then return true end end
  return false
end
-- Starts a shift at y = 0 and drives the fare through: to the pickup, a stop, to the drop-off, a stop.
local function fare(s, W, mps)
  local f = last(s, "a", "online.taxi.fare")
  drive_to(s, W, "a", f.y, mps)
  s:advance(3400)
  local d = last(s, "a", "online.taxi.fare")
  drive_to(s, W, "a", d.y, mps)
  s:advance(3400)
  return f, d
end

test("a fare: to the pickup, a stop, to the drop-off, a stop, paid once", function(s)
  local W = setup(s)
  driver(s, W, "a", 0, 0)
  test.eq(s:command("taxi", {"a", "start"}).tier, "Local", "on duty, Local tier")
  s:advance(400)
  local f = last(s, "a", "online.taxi.fare")
  test.ok(f and f.stage == "pickup" and f.y >= 100 and f.y <= 300, "a pickup about 180 m away")
  test.eq(last(s, "a", "online.objective").y, f.y, "the pickup is the objective")
  drive_to(s, W, "a", f.y)
  s:advance(1000)
  test.eq(last(s, "a", "online.taxi.fare").stage, "pickup", "not aboard before 3 s stopped")
  s:advance(2400)
  local d = last(s, "a", "online.taxi.fare")
  test.ok(d.stage == "dropoff" and d.y - f.y >= 300, "aboard: a drop-off at least 300 m on")
  drive_to(s, W, "a", d.y)
  s:advance(3400)
  local p = last(s, "a", "online.taxi.paid")
  test.ok(p and p.cash > 35 and not p.late, "paid: the Local base plus distance")
  test.eq(#W.paid, 1, "paid once, through the activity's ledger")
  test.eq(s:command("taxi", {"a", "status"}).fares, 1, "one fare done")
  s:advance(6000)
  test.eq(last(s, "a", "online.taxi.fare").stage, "pickup", "the next fare comes after the cooldown")
end)

test("a teleport cancels the fare; leaving the car or dying ends it", function(s)
  local W = setup(s)
  driver(s, W, "a", 0, 0)
  s:command("taxi", {"a", "start"})
  s:advance(400)
  local f = last(s, "a", "online.taxi.fare")
  drive_to(s, W, "a", f.y)
  s:advance(3400)
  local d = last(s, "a", "online.taxi.fare")
  move(W, "a", 0, d.y)  -- straight to the drop-off
  s:advance(200)
  test.eq(last(s, "a", "online.taxi.ended").reason, "teleported", "cancelled")
  test.eq(#W.paid, 0, "nothing paid")
  s:advance(6000)
  W.seats["c-a"] = nil
  s:advance(10400)
  test.eq(last(s, "a", "online.taxi.ended").reason, "left-car", "out of the driver's seat 10 s")
  W.seats["c-a"] = {vehicle_id = "v-a", seat = 0}
  s:advance(6000)
  s:emit("gameplay.player.died", {character_id = "c-a"})
  s:advance(200)
  test.eq(last(s, "a", "online.taxi.ended").reason, "died", "a death")
end)

test("who can drive a taxi", function(s)
  local W = setup(s)
  driver(s, W, "a", 0, 0, "bike")
  test.fails(function() s:command("taxi", {"a", "start"}) end, "invalid", "a one-seat bike")
  W.cars["v-a"].model = "heli"
  test.fails(function() s:command("taxi", {"a", "start"}) end, "invalid", "a helicopter")
  W.cars["v-a"].model = "cab"
  W.activity["c-a"] = "race-1"
  test.fails(function() s:command("taxi", {"a", "start"}) end, "busy", "in a race")
  W.activity["c-a"] = nil
  s:command("taxi", {"a", "start"})
  test.fails(function() s:command("taxi", {"a", "start"}) end, "already", "twice")
  test.eq(s:command("taxi", {"a", "stop"}).duty, false, "stop")
end)

test("late fares are cut, a jolt costs comfort, and fares stop at the hourly cap", function(s)
  local W = setup(s, {hourly_cap = 120})
  driver(s, W, "a", 0, 0)
  s:command("taxi", {"a", "start"})
  s:advance(400)
  fare(s, W, 15)
  local first = last(s, "a", "online.taxi.paid")
  test.eq(first and first.comfort, 100, "a smooth first fare (pulling away and stopping are no jolts)")
  s:advance(6000)
  local f = last(s, "a", "online.taxi.fare")
  drive_to(s, W, "a", f.y, 15)
  s:advance(3400)
  local d = last(s, "a", "online.taxi.fare")
  drive_to(s, W, "a", (f.y + d.y) / 2, 2)  -- crawling: late
  drive_to(s, W, "a", d.y, 20)
  s:advance(3400)
  local second = last(s, "a", "online.taxi.paid")
  test.ok(second == first or (second and second.late), "the second fare is late (or capped)")
  test.ok(#W.paid <= 2 and (W.paid[1] + (W.paid[2] or 0)) <= 120, "never more than the cap allows")
  s:advance(6000)
  fare(s, W, 15)
  test.ok(told(s, "a", "earned your taxi money"), "past the hourly cap: no more pay")
  -- 12-24: the shift went on handing out fares that could not be paid.
  local offered = #sent(s, "a", "online.taxi.fare")
  s:advance(60000)
  test.eq({#sent(s, "a", "online.taxi.fare"), s:command("taxi", {"a", "status"}).duty}, {offered, true}, "no more fares; still there for players")
end)

test("a shared street car does it too; a motorcycle, a passenger's seat and a car far away do not", function(s)
  local W = setup(s)
  local car = {entity = 7, model = "cab", x = 0.0, y = 0.0, z = 0.0, speed = 0.0}
  W.street = function() return car end
  driver(s, W, "a", 0, 0)
  local mine = W.seats["c-a"]
  W.seats["c-a"] = nil
  car.model = "bike"
  test.fails(function() s:command("taxi", {"a", "start"}) end, "passenger seat")
  car.model, car.y = "cab", 80.0
  test.fails(function() s:command("taxi", {"a", "start"}) end, "passenger seat")
  car.y, mine.seat, W.seats["c-a"] = 0.0, 1, mine
  test.fails(function() s:command("taxi", {"a", "start"}) end, "passenger seat")
  W.seats["c-a"], car.model = nil, ""  -- a model the vehicle list does not know
  s:command("taxi", {"a", "start"})
  s:advance(400)
  local function go(y)
    local from = car.y
    for i = 1, math.ceil(math.abs(y - from) / 3) do
      car.y = i == math.ceil(math.abs(y - from) / 3) and y or from + (y > from and 3 or -3) * i
      car.speed, W.poses.a = 15.0, {x = 0, y = car.y, z = 0}
      s:advance(200)
    end
    car.speed = 0.0
    s:advance(3400)
  end
  go(last(s, "a", "online.taxi.fare").y)
  go(last(s, "a", "online.taxi.fare").y)
  test.eq(#W.paid, 1, "paid for the ride in the stolen cab")
end)

test("a fare pays per metre what the courier gets: the same drive for a third was no job", function(s)
  local W = setup(s, {per_m = test.config.per_m})
  driver(s, W, "a", 0, 0)
  s:command("taxi", {"a", "start"})
  s:advance(400)
  local f, d = fare(s, W, 15)
  local m = math.abs(d.y - f.y)
  test.ok(W.paid[1] >= 35 + (m - 30) // 8 and W.paid[1] <= 35 + (m + 30) // 8, W.paid[1] .. " for " .. m .. " m")
end)

test("tiers rise with completed fares", function(s)
  local W = setup(s)
  driver(s, W, "a", 0, 0)
  s:command("taxi", {"a", "start"})
  s:advance(400)
  for _ = 1, 2 do
    fare(s, W, 15)
    s:advance(6000)
  end
  test.eq(s:command("taxi", {"a", "status"}).tier, "City", "two fares: City")
end)

test("a jolt: hard braking between two moving samples costs comfort", function(s)
  local W = setup(s, {comfort_bonus = 0.2})
  driver(s, W, "a", 0, 0)
  s:command("taxi", {"a", "start"})
  s:advance(400)
  local f = last(s, "a", "online.taxi.fare")
  drive_to(s, W, "a", f.y, 15)
  s:advance(3400)
  local d = last(s, "a", "online.taxi.fare")
  drive_to(s, W, "a", f.y + 100, 20)
  local y = f.y + 100
  move(W, "a", 0, y + 4, 20); s:advance(200)
  move(W, "a", 0, y + 5, 5); s:advance(200)  -- the reported speed: 20 m/s to 5 m/s in 200 ms, 75 m/s^2
  move(W, "a", 0, y + 6, 5); s:advance(200)
  drive_to(s, W, "a", d.y, 15)
  s:advance(3400)
  test.ok(last(s, "a", "online.taxi.paid").comfort < 100, "the jolt cost comfort")
end)

test("a ride with the connection stalling for 4 s at 25 m/s is paid in full", function(s)
  local W = setup(s)
  driver(s, W, "a", 0, 0)
  s:command("taxi", {"a", "start"})
  s:advance(400)
  drive_to(s, W, "a", last(s, "a", "online.taxi.fare").y)
  s:advance(3400)
  local d = last(s, "a", "online.taxi.fare")
  local from = W.poses.a.y
  drive_to(s, W, "a", from + 150, 25)
  s:advance(4000)
  move(W, "a", 0, from + 250, 25)
  s:advance(200)
  drive_to(s, W, "a", d.y, 25)
  s:advance(3400)
  test.eq(#W.paid, 1)
  test.ok(last(s, "a", "online.taxi.paid").cash >= 20 + math.floor((d.y - from) / 24), "the whole way is on the meter")
end)

test("hops and leaving the street: a hopped ride is not paid; an apartment door ends the fare", function(s)
  local W = setup(s)
  driver(s, W, "a", 0, 0)
  s:command("taxi", {"a", "start"})
  s:advance(400)
  local f = last(s, "a", "online.taxi.fare")
  drive_to(s, W, "a", f.y)
  s:advance(3400)
  local d = last(s, "a", "online.taxi.fare")
  local y = f.y
  while y + 80 < d.y do  -- 80 m every tick: never a teleport (over 2x the allowance + 50 m), never counted, adding up
    y = y + 80
    move(W, "a", 0, y)
    s:advance(200)
  end
  drive_to(s, W, "a", d.y)
  s:advance(3400)
  local why = last(s, "a", "online.taxi.ended").reason
  test.ok(why == "jumped" or why == "teleported", "a chain of hops from a standstill is a jump: " .. tostring(why))
  test.eq(#W.paid, 0, "nothing paid")
  s:advance(25000)
  local f2 = last(s, "a", "online.taxi.fare")
  s.queue[#s.queue + 1] = {name = "online.activity.left", source = "online.activities",
                           payload = {instance_id = "t2", character_id = "c-a", session = "a", reason = "session_changed"}}
  s:advance(200)
  test.eq(last(s, "a", "online.taxi.ended").reason, "moved", "the activity ended under the fare: it ends at once")
end)

-- ---- player rides (1.1) ----------------------------------------------------------------------------------------------
local function walker(s, W, session, x, y)
  local id = "c-" .. session
  W.poses[session] = {x = x, y = y, z = 0}
  s:player({session = session, name = "Name" .. session, character_id = id})
  s:emit("session.character_activated", {session = session, character_id = id})
end
local function ride_setup(s, W)
  driver(s, W, "d", 0, 0)
  walker(s, W, "p", 0, 200)
  s:command("taxi", {"d", "start"})
  s:advance(200)
  s:command("taxi", {"p", "call", "200"})
  test.ok(told(s, "d", "Namep wants a taxi, up to %$200"), "the driver on duty hears the call")
  s:command("taxi", {"d", "take", "Namep"})
  s:advance(3200)
  test.eq(last(s, "d", "online.objective").y, 200, "the passenger is the driver's objective")
  drive_to(s, W, "d", 200)
  W.seats["c-p"] = {vehicle_id = "v-d", seat = 1}  -- the passenger gets in the back
  W.rider, W.rider_of = "p", "d"
  s:advance(400)
  test.eq(W.money["c-p"], 800, "the passenger's most is held")
end

test("rides: a call, a pickup, the meter, the fare paid to the driver and the change back", function(s)
  local W = setup(s)
  ride_setup(s, W)
  drive_to(s, W, "d", 800)  -- 600 m with the passenger aboard: 20 + 600 / 24 = 45
  W.seats["c-p"] = nil
  W.rider = nil
  s:advance(3400)
  test.eq(W.money["c-p"], 1000 - 45, "the passenger paid $45")
  test.eq(W.money["c-d"], 1000 + 45 - 2, "the driver got $43 ($2 fee)")
  test.ok(told(s, "p", "%$45 paid, %$155 back"), "the passenger is told")
end)

test("rides: too short, a teleport, or one account: everything back", function(s)
  local W = setup(s)
  ride_setup(s, W)
  drive_to(s, W, "d", 400)  -- 200 m: too short
  W.seats["c-p"] = nil
  W.rider = nil
  s:advance(3400)
  test.eq(W.money["c-p"], 1000, "a 200 m ride: the money back")
  test.eq(W.money["c-d"], nil, "the driver got nothing")
  s:command("taxi", {"p", "call", "200"})
  s:command("taxi", {"d", "take", "Namep"})
  W.poses.p = {x = 0, y = 400, z = 0}
  s:advance(400)
  W.seats["c-p"] = {vehicle_id = "v-d", seat = 1}
  W.rider, W.rider_of = "p", "d"
  s:advance(400)
  move(W, "d", 0, 1600)  -- a teleport
  s:advance(200)
  test.eq(W.money["c-p"], 1000, "a teleport: the money back")
  W.accounts.q = "acct-d"
  walker(s, W, "q", 0, 1650)
  W.seats["c-p"] = nil
  s:command("taxi", {"q", "call", "200"})
  test.fails(function() s:command("taxi", {"d", "take", "Nameq"}) end, "not-permitted", "the driver's own other character")
end)

test("rides: who ends the ride pays for it", function(s)
  local W = setup(s)
  ride_setup(s, W)
  drive_to(s, W, "d", 680)  -- 480 m: 20 + 20 = 40
  s:emit("session.closed", {session = "p"})
  s:advance(200)
  test.eq(W.money["c-p"], 1000 - 40, "the passenger left the server mid-ride: charged the meter")
  test.eq(W.money["c-d"], 1000 + 40 - 2, "the driver is paid")
end)

test("rides: the passenger's death is charged; a driver killed by someone else gives everything back", function(s)
  local W = setup(s)
  ride_setup(s, W)
  drive_to(s, W, "d", 680)
  s:emit("gameplay.player.died", {character_id = "c-p", source = "game"})
  s:advance(200)
  test.eq(W.money["c-p"], 1000 - 40, "the passenger jumped out and died: charged")
  W.seats["c-p"] = nil
  W.rider = nil
  s:advance(1000)
  s:command("taxi", {"p", "call", "200"})
  s:command("taxi", {"d", "take", "Namep"})
  W.poses.p = {x = 0, y = 690, z = 0}
  s:advance(400)
  W.seats["c-p"] = {vehicle_id = "v-d", seat = 1}
  W.rider, W.rider_of = "p", "d"
  s:advance(400)
  drive_to(s, W, "d", 1200)
  local before = W.money["c-p"]
  s:emit("gameplay.player.died", {character_id = "c-d", source = "c-x"})
  s:advance(200)
  test.eq(W.money["c-p"], before + 200, "the driver killed by a third player: the passenger's stake comes back whole")
end)

test("rides: a passenger's dropped connection (leaving the activity) is charged; the driver killing them is not paid", function(s)
  local W = setup(s)
  ride_setup(s, W)
  drive_to(s, W, "d", 680)
  s.queue[#s.queue + 1] = {name = "online.activity.left", source = "online.activities",
                           payload = {instance_id = "t2", character_id = "c-p", session = "p", reason = "disconnected"}}
  s:advance(200)
  test.eq(W.money["c-p"], 1000 - 40, "the passenger dropped: charged the meter")
  W.seats["c-p"] = nil
  W.rider = nil
  s:advance(1000)
  s:command("taxi", {"p", "call", "200"})
  s:command("taxi", {"d", "take", "Namep"})
  W.poses.p = {x = 0, y = 690, z = 0}
  s:advance(400)
  W.seats["c-p"] = {vehicle_id = "v-d", seat = 1}
  W.rider, W.rider_of = "p", "d"
  s:advance(400)
  drive_to(s, W, "d", 1200)
  local before = W.money["c-p"]
  s:emit("gameplay.player.died", {character_id = "c-p", source = "c-d"})
  s:advance(200)
  test.eq(W.money["c-p"], before + 200, "killed by their own driver: the stake comes back whole")
end)

-- 12-24: the server may cut a call off anywhere (its time limit).
for _, c in ipairs({{"store.set", 1}, {"store.set", 2}, {"online.activities.finish", 1}, {"store.incr", 1}}) do
  test("a fare whose payment is cut off at " .. c[1] .. " " .. c[2] .. ": the driver is not stuck, the caps count it once", function(s)
    local W = setup(s)
    driver(s, W, "a", 0, 0)
    s:command("taxi", {"a", "start"})
    s:advance(400)
    drive_to(s, W, "a", last(s, "a", "online.taxi.fare").y)
    s:advance(3400)
    drive_to(s, W, "a", last(s, "a", "online.taxi.fare").y)
    s:cut(c[1], c[2])
    s:advance(3600)
    local p = last(s, "a", "online.taxi.paid")
    for _, cash in ipairs(W.paid) do test.eq(cash, W.paid[1], "the same payment again: online.activities pays it once") end
    test.eq(s:store_get("earned:" .. os.date("!%Y%m%d") .. ":acct-a"), W.paid[1])
    if c[1] ~= "store.incr" then test.eq(p.cash, W.paid[1]) end
    s:advance(8000)
    test.eq(last(s, "a", "online.taxi.fare").stage, "pickup", "the next fare")
  end)
end
for _, c in ipairs({{"store.set", 1}, {"store.set", 2}, {"online.activities.settle_split", 1}, {"online.activities.leave", 1}, {"online.activities.complete", 1}}) do
  test("a ride whose end is cut off at " .. c[1] .. ": the fare once, both out of the ride", function(s)
    local W = setup(s)
    ride_setup(s, W)
    drive_to(s, W, "d", 800)
    W.seats["c-p"] = nil
    W.rider = nil
    s:cut(c[1], c[2])
    s:advance(6000)
    test.eq({W.money["c-p"], W.money["c-d"]}, {1000 - 45, 1000 + 45 - 2})
    test.eq(W.activity["c-p"], nil)
    test.ok(told(s, "p", "%$45 paid"))
    s:command("taxi", {"p", "call", "200"})
  end)
end
