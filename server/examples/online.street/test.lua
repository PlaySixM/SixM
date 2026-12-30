-- Tests of online.street: sixm-server --test-resource server/examples/online.street
-- (or lua5.4 sdk/lua/sixm_test.lua server/examples/online.street).
--
-- Players, their cars and seats come from tables the test moves; seed finishes lie 1300 m north and south of the start.
-- online.activities is a small fake that records what the resource asks of it.

local function setup(s, config)
  local W = {poses = {}, seats = {}, cars = {}, inst = {}, names = {}, activity = {}, calls = {}, money = {}, stakes = {},
             rank = {}, accounts = {}}
  s:stub("world.player_pose", function(q) return W.poses[q.session] end, "world.read")
  s:stub("vehicles.seat_of", function(q) return W.seats[q.character_id] end, "vehicles.read")
  s:stub("npcs.street_car", function(q) return W.street and W.street[q.session] end, "sixm.npcs")
  s:stub("vehicles.get", function(q) return W.cars[q.vehicle_id] end, "vehicles.read")
  s:stub("vehicles.models", function() return {car = {category = "sports"}, heli = {category = "helicopter"}, boat = {category = "boat"}} end, "vehicles.read")
  s:stub("instances.of", function(q) return {instance = W.inst[q.character_id] or "w1"} end, "instances.read")
  s:stub("session.get", function(q)
    local acct = W.accounts[q.session]
    if acct == false then acct = nil elseif acct == nil then acct = "acct-" .. q.session end
    return {display_name = W.names[q.session], account_id = acct}
  end, "sessions.read")
  W.old_game = config and config.old_game
  -- Press E, as in online.underworld's tests: what each player's game draws now. W.old_game: a game that cannot.
  W.prompts = {}
  s:stub("interact.show", function(q)
    if W.old_game then return false end
    W.prompts[q.session] = W.prompts[q.session] or {}
    W.prompts[q.session][q.id] = q
    return true
  end, "sixm.interact")
  s:stub("interact.hide", function(q) (W.prompts[q.session] or {})[q.id] = nil; return true end, "sixm.interact")
  s:stub("interact.supported", function() return not W.old_game end, "sixm.interact")
  s:dependency("gameplay.characters", {exports = {}})
  s:dependency("online.progression", {exports = {profile = function(id) return {progression = true, rank = W.rank[id] or 10} end}})
  local n = 0
  local function log(...) W.calls[#W.calls + 1] = table.concat({...}, " ") end
  s:dependency("online.activities", {exports = {
    register_type = function(def) log("register", def.id); return "street-token" end,
    create = function(type_id) n = n + 1; log("create", type_id); return "a" .. n end,
    join = function(iid, session)
      local id = "c-" .. session
      if W.activity[id] then error("busy: leave your current activity first", 0) end
      W.activity[id] = iid
      log("join", iid, session)
      return {instance_id = iid}
    end,
    leave = function(session, reason)
      local id = "c-" .. session
      if not W.activity[id] then return false end
      W.activity[id] = nil
      log("leave", session, reason)
      return true
    end,
    finish = function(iid, id, info) W.activity[id] = nil; log("finish", iid, id, tostring(info.cash)); return {position = 1} end,
    complete = function(iid, reason)
      for id, amount in pairs(W.stakes[iid] or {}) do W.money[id] = (W.money[id] or 0) + amount end  -- held stakes come back
      W.stakes[iid] = nil
      log("complete", iid, reason)
      return {}
    end,
    stake = function(tok, iid, id, amount)
      if tok ~= "street-token" then error("not-permitted: token", 0) end
      if (W.money[id] or 5000) < amount then error("not-enough: insufficient funds", 0) end
      W.money[id] = (W.money[id] or 5000) - amount
      W.stakes[iid] = W.stakes[iid] or {}
      W.stakes[iid][id] = amount
      log("stake", iid, id, tostring(amount))
      return true
    end,
    settle_pot = function(tok, iid, winner, fee)
      local pot = 0
      if not W.stakes[iid] then error("invalid: already settled", 0) end
      for _, amount in pairs(W.stakes[iid]) do pot = pot + amount end
      local f = math.floor(pot * fee / 100)
      W.money[winner] = W.money[winner] + pot - f
      W.stakes[iid] = nil
      log("pot", iid, winner, tostring(pot - f))
      return {pot = pot, fee = f, paid = pot - f}
    end,
    refund = function(tok, iid, id)
      for who, amount in pairs(W.stakes[iid] or {}) do
        if id == nil or who == id then W.money[who] = W.money[who] + amount; W.stakes[iid][who] = nil end
      end
      return true
    end,
    forfeit_stake = function(tok, iid, id) if W.stakes[iid] then W.stakes[iid][id] = nil end; log("forfeit", iid, id); return true end,
    activity_of = function(id) return W.activity[id] end,
  }})
  local c = {finishes = {{x = 0.0, y = 1300.0, z = 0.0}, {x = 0.0, y = -1300.0, z = 0.0}}, learn = {enabled = false},
             challenge_every_s = 0, bets = {enabled = true}}
  for k, v in pairs(config or {}) do c[k] = v end
  s:config(c)
  s:start()
  return W
end

-- A player driving a car (model "car" unless given) at (x, y), facing north.
local function driver(s, W, session, x, y, model)
  local id = "c-" .. session
  W.names[session] = "Name" .. session
  W.poses[session] = {x = x, y = y, z = 0}
  W.seats[id] = {vehicle_id = "v-" .. session, seat = 0}
  W.cars["v-" .. session] = {model = model or "car", location = {x = x, y = y, z = 0, heading = 0}}
  s:player({session = session, name = "Name" .. session, character_id = id})
  s:emit("session.character_activated", {session = session, character_id = id})
end
local function move(W, session, x, y, z, speed)
  W.poses[session] = {x = x, y = y, z = z or 0}
  W.cars["v-" .. session].location = {x = x, y = y, z = z or 0, heading = 0}
  W.cars["v-" .. session].velocity = speed and {x = 0, y = speed, z = 0} or nil  -- the driver's reported velocity
end
-- Drives straight north (or south) from where the car is to y, at mps, one pose per 200 ms tick.
local function drive(s, W, session, y, mps)
  local at = W.cars["v-" .. session].location
  local steps = math.max(1, math.ceil(math.abs(y - at.y) / (mps or 40) * 5))
  local x, y0 = at.x, at.y
  for i = 1, steps do
    move(W, session, x, y0 + (y - y0) * i / steps, nil, mps or 40)
    s:advance(200)
  end
end
local function sent(s, session, name)
  local out = {}
  for _, m in ipairs(s:messages({to = session, name = name})) do out[#out + 1] = m.data end
  return out
end
local function last(s, session, name)
  local all = sent(s, session, name)
  return all[#all]
end
local function told(s, session, pattern)
  for _, m in ipairs(sent(s, session, "online.notify")) do if m.text:find(pattern) then return true end end
  return false
end
local function called(W, text)
  for _, c in ipairs(W.calls) do if c == text then return true end end
  return false
end
-- a challenges b, b accepts, the countdown runs out: racing.
local function race(s, W)
  if not W.poses.a then driver(s, W, "a", 0, 0) end
  if not W.poses.b then driver(s, W, "b", 4, 0) end
  move(W, "a", 0, 0); move(W, "b", 4, 0)
  s:advance(200)
  s:command("streetrace", {"a"})
  test.ok(last(s, "b", "online.street.challenge"), "b is challenged")
  local r = s:command("streetrace", {"b", "accept"})
  test.eq(r.distance_m, 1300, "the finish in range, ahead of the challenger's car")
  s:advance(4200)
  test.ok(last(s, "a", "online.street.started"), "GO")
end

test("a challenge, a countdown, and the first across the finish wins", function(s)
  local W = setup(s)
  race(s, W)
  test.ok(called(W, "register street"), "the street activity type is registered")
  test.ok(called(W, "join a1 a") and called(W, "join a1 b"), "both racers are in a street activity (busy for everyone else)")
  local go = last(s, "b", "online.street.started")
  test.eq(go.finish.y, 1300.0, "the finish north of the start")
  test.eq(#sent(s, "a", "online.street.countdown"), 3, "3, 2, 1")
  test.ok(last(s, "a", "online.objective").y == 1300.0, "the finish is the objective (the GPS route)")
  drive(s, W, "b", 600)
  drive(s, W, "a", 1300)
  local ra, rb = last(s, "a", "online.street.result"), last(s, "b", "online.street.result")
  test.ok(ra and ra.won and ra.reason == "finished" and ra.time_ms, "a crossed the finish first and wins")
  test.ok(rb and not rb.won and rb.reason == "beaten", "b lost")
  test.ok(called(W, "finish a1 c-a 0") and called(W, "leave b street-beaten"), "the activity ends: a finished (nothing paid), b left")
  test.ok(called(W, "complete a1 finished"), "and is completed")
  test.eq(s:command("streetrace", {"a", "status"}).state, "none", "the race is over")
  test.eq(last(s, "a", "online.objective").text, "", "the objective is cleared")
end)

test("a teleport never wins: it loses the race", function(s)
  local W = setup(s)
  race(s, W)
  -- 1100 m of driving back and forth near the start, then the F8 teleport into the finish.
  drive(s, W, "a", 275); drive(s, W, "a", 0); drive(s, W, "a", 275); drive(s, W, "a", 0); drive(s, W, "a", 50)
  move(W, "a", 0, 1300)
  s:advance(400)
  local ra = last(s, "a", "online.street.result")
  test.ok(ra and not ra.won and ra.reason == "teleported", "circles then a teleport into the finish: a loses")
  test.ok(last(s, "b", "online.street.result").won, "b wins")
  race(s, W)
  move(W, "a", 0, 1270)  -- 30 m short, to drive in from there
  s:advance(200)
  test.eq(last(s, "a", "online.street.result").reason, "teleported", "a teleport short of the finish loses too")
end)

test("progress is the net approach: back and forth counts nothing, a lag gap only re-anchors", function(s)
  local W = setup(s)
  race(s, W)
  drive(s, W, "a", 600); drive(s, W, "a", 0)  -- 1200 m driven, nothing gained
  W.seats["c-a"] = nil                         -- out of the car (or no poses) for 2 s while the car rolls on
  move(W, "a", 0, 60)
  s:advance(2000)
  W.seats["c-a"] = {vehicle_id = "v-a", seat = 0}
  s:advance(200)
  test.eq(#sent(s, "a", "online.street.result"), 0, "a gap is no teleport: still racing")
  drive(s, W, "a", 1300)
  test.ok(last(s, "a", "online.street.result").won, "driving to the finish counts")
end)

test("a stalled connection costs nothing: 4 s without news at 30 m/s, then 120 m on, and the win counts", function(s)
  local W = setup(s)
  race(s, W)
  drive(s, W, "a", 600, 30)
  s:advance(3800)
  move(W, "a", 0, 720, 0, 30); s:advance(200)
  drive(s, W, "a", 1180, 30)
  s:advance(3800)
  move(W, "a", 0, 1300, 0, 30); s:advance(200)  -- the last stall ends in the finish
  test.ok((last(s, "a", "online.street.result") or {}).won)
end)

test("a network hitch is no teleport; a jump hidden in a pause is", function(s)
  local W = setup(s)
  race(s, W)
  drive(s, W, "a", 400, 55)
  s:advance(400)          -- the position goes stale for two ticks ...
  move(W, "a", 0, 433)    -- ... and catches up: 33 m in one tick at 55 m/s
  s:advance(200)
  drive(s, W, "a", 1300, 40)  -- (the whole race above 26 s: the minimum for 1300 m)
  test.ok(last(s, "a", "online.street.result").won, "a hitch at 55 m/s does not lose the race")
  race(s, W)
  drive(s, W, "a", 300)
  W.seats["c-a"] = nil    -- out of the car: on foot, the F8 teleport, back into a car within 5 s
  s:advance(3000)
  move(W, "a", 0, 1000)
  W.seats["c-a"] = {vehicle_id = "v-a", seat = 0}
  s:advance(200)
  test.eq(last(s, "a", "online.street.result").reason, "teleported", "700 m while out of the car loses")
  race(s, W)
  drive(s, W, "a", 300)
  W.seats["c-a"] = nil
  s:advance(3000)
  move(W, "a", 0, 500)    -- 200 m: under the teleport margin (at 40 m/s), but it is never counted
  W.seats["c-a"] = {vehicle_id = "v-a", seat = 0}
  s:advance(200)
  drive(s, W, "a", 1300)
  test.eq(#sent(s, "a", "online.street.result"), 2, "no new result: still racing")
  test.ok(s:command("streetrace", {"a", "status"}).state == "racing", "the skipped 200 m are missing from a's progress")
end)

test("too fast for the distance: a finish sooner than the line at 50 m/s does not count", function(s)
  local W = setup(s, {speed = {vehicle_max_mps = 200, vehicle_tolerance = 1.2, slack_m = 3}})
  race(s, W)
  drive(s, W, "a", 1300, 120)  -- 1300 m in 11 s: faster than any car on these roads
  test.eq(#sent(s, "a", "online.street.result"), 0, "not counted")
  drive(s, W, "a", 1200, 40)
  s:advance(16000)
  drive(s, W, "a", 1300, 40)
  test.ok(last(s, "a", "online.street.result").won, "entering again after 26 s counts")
end)

test("accepting shows the finish and the way there at once; cars still rolling get time to stop", function(s)
  local W = setup(s)
  driver(s, W, "a", 0, 0)
  driver(s, W, "b", 4, 0)
  s:command("streetrace", {"a"})
  local function roll(session, x, y, v) move(W, session, x, y); W.cars["v-" .. session].velocity = {x = 0, y = v, z = 0} end
  roll("a", 0, 10, 15); roll("b", 4, 10, 15)
  s:command("streetrace", {"b", "accept"})
  local o = last(s, "a", "online.objective")
  test.ok(o and o.text:find("Wait for") and o.x and o.y, "the finish on the map before the count")
  for i = 1, 5 do roll("a", 0, 10 + 5 * i, 15 - 3 * i); roll("b", 4, 10 + 5 * i, 15 - 3 * i); s:advance(200) end
  test.eq(#sent(s, "a", "online.street.result"), 0, "braking for 25 m is no false start")
  s:advance(3400)
  test.eq(#sent(s, "a", "online.street.started"), 1, "GO three seconds after they stopped")
end)
test("someone who never stops: the count starts after roll_s all the same", function(s)
  local W = setup(s)
  driver(s, W, "a", 0, 0)
  driver(s, W, "b", 4, 0)
  s:command("streetrace", {"a"})
  s:command("streetrace", {"b", "accept"})
  local y = 0
  for _ = 1, 40 do y = y + 4; move(W, "b", 4, y); W.cars["v-b"].velocity = {x = 0, y = 20, z = 0}; s:advance(200) end
  test.eq(last(s, "a", "online.street.result").reason, "head-start")
  test.eq(last(s, "a", "online.objective").text, "", "and nothing stays on the screen")
end)

-- Accepted for a stake of 1000 with a and b rolling at va and vb m/s; `step(i)` places them for each 200 ms of the roll.
local function rolling(s, va, vb, step)
  local W = setup(s)
  driver(s, W, "a", 0, 0); driver(s, W, "b", 4, 0)
  s:command("streetrace", {"a", "1000"})
  move(W, "a", 0, 0, nil, va); move(W, "b", 4, 0, nil, vb)
  s:command("streetrace", {"b", "accept", "1000"})
  for i = 1, 25 do step(W, i); s:advance(200) end
  s:advance(3600)
  return W
end
-- Where a car is and how fast after t seconds: v m/s, a second to react, then braking at 8 m/s2.
local function braking(v, t)
  local b = math.max(0, math.min(t - 1, v / 8))
  return v * math.min(t, 1) + v * b - 4 * b * b, math.max(0, v - 8 * math.max(0, t - 1))
end
test("no head start: flooring it while the cars roll out calls the race off, nobody loses", function(s)
  local W = rolling(s, 0, 0, function(W, i)
    if i <= 20 then move(W, "a", 0, 6 * i, nil, 30) else move(W, "a", 0, 120, nil, 0) end
  end)
  test.eq(#sent(s, "a", "online.street.started"), 0, "120 m ahead: no race")
  for _, who in ipairs({"a", "b"}) do
    local r = last(s, who, "online.street.result")
    test.ok(r and not r.won and r.reason == "head-start", who .. " is told")
    test.eq(W.money["c-" .. who], 5000, who .. " has the stake back")
    test.eq(W.activity["c-" .. who], nil, who .. " is free")
  end
  test.ok(told(s, "b", "Line up and try again"))
end)
test("a jump during the roll is no head start either", function(s)
  rolling(s, 0, 0, function(W, i) if i == 1 then move(W, "a", 0, 0, nil, 10) elseif i == 3 then move(W, "a", 0, 80, nil, 0) end end)
  test.eq(#sent(s, "a", "online.street.started"), 0)
end)
test("whoever only brakes keeps the race: next to a standing car, with lag, or both from high speed", function(s)
  rolling(s, 20, 0, function(W, i)
    local y, v = braking(20, i / 5)
    move(W, "a", 0, y, nil, v)
  end)
  test.eq(#sent(s, "a", "online.street.started"), 1, "20 m/s, 45 m to stop")
end)
test("braking with a position that arrives late and in jumps keeps the race", function(s)
  rolling(s, 20, 0, function(W, i)
    if i % 5 == 0 then local y, v = braking(20, i / 5); move(W, "a", 0, y, nil, v) end
  end)
  test.eq(#sent(s, "a", "online.street.started"), 1)
end)
test("two cars rolling on together from high speed keep the race", function(s)
  rolling(s, 35, 35, function(W, i)
    local y, v = braking(35, i / 5)
    move(W, "a", 0, y, nil, v); move(W, "b", 4, y - 10, nil, v)
  end)
  test.eq(#sent(s, "a", "online.street.started"), 1)
end)

test("moving before GO calls the race off for both", function(s)
  local W = setup(s)
  driver(s, W, "a", 0, 0)
  driver(s, W, "b", 4, 0)
  s:command("streetrace", {"a"})
  s:command("streetrace", {"b", "accept"})
  s:advance(1000)
  move(W, "b", 4, 30)  -- b drove off, or a rammed b: the server cannot tell
  s:advance(200)
  local ra, rb = last(s, "a", "online.street.result"), last(s, "b", "online.street.result")
  test.ok(ra and not ra.won and ra.reason == "false-start", "a does not win")
  test.ok(rb and not rb.won and rb.reason == "false-start", "nor does b")
  test.ok(last(s, "a", "online.notify").text:find("Nameb moved before GO"), "a is told who moved")
  test.ok(called(W, "complete a1 cancelled"), "the activity is cancelled")
  test.eq(W.activity["c-a"], nil, "a is free again")
end)

test("leaving the car, giving up, dying and leaving the server lose the race", function(s)
  local W = setup(s)
  race(s, W)
  W.seats["c-a"] = nil
  s:advance(5200)
  test.eq(last(s, "a", "online.street.result").reason, "left-car", "out of the driver's seat 5 s")
  W.seats["c-a"] = {vehicle_id = "v-a", seat = 0}
  race(s, W)
  s:command("streetrace", {"a", "cancel"})
  test.eq(last(s, "a", "online.street.result").reason, "gave-up", "a gave up")
  test.ok(last(s, "b", "online.street.result").won, "b wins")
  race(s, W)
  s:emit("gameplay.player.died", {character_id = "c-b"})
  s:advance(200)
  test.eq(last(s, "b", "online.street.result").reason, "died", "b died")
  race(s, W)
  s.queue[#s.queue + 1] = {name = "online.activity.left", source = "online.activities",
                           payload = {instance_id = "a4", character_id = "c-a", session = "a", reason = "session_changed"}}
  s:advance(200)
  test.eq(last(s, "a", "online.street.result").reason, "left", "online.activities took a out: a loses")
  race(s, W)
  s:emit("session.closed", {session = "b"})
  s:advance(200)
  test.ok(last(s, "a", "online.street.result").won, "b left: a wins")
end)

test("both across in the same tick: the earlier crossing wins", function(s)
  local W = setup(s)
  race(s, W)
  drive(s, W, "a", 1278)
  drive(s, W, "b", 1275)
  move(W, "a", 0, 1286)  -- 8 m at 40 m/s: enters the finish (radius 20, from y 1280) a quarter of the way through
  move(W, "b", 4, 1283)  -- ... five eighths of the way
  s:advance(200)
  test.ok(last(s, "a", "online.street.result").won, "a, the challenger, was ahead")
  race(s, W)
  drive(s, W, "a", 1275)
  drive(s, W, "b", 1278)
  move(W, "a", 0, 1283); move(W, "b", 4, 1286)
  s:advance(200)
  test.ok(last(s, "b", "online.street.result").won, "b, though checked second, was ahead")
end)

test("who can be challenged", function(s)
  local W = setup(s)
  driver(s, W, "a", 0, 0)
  driver(s, W, "b", 100, 0)
  test.fails(function() s:command("streetrace", {"a"}) end, "not-found", "nobody within 25 m")
  move(W, "b", 10, 0)
  W.seats["c-b"].seat = 1
  test.fails(function() s:command("streetrace", {"a"}) end, "not-found", "a passenger is not a driver")
  W.seats["c-b"].seat = 0
  W.cars["v-b"].model = "heli"
  test.fails(function() s:command("streetrace", {"a"}) end, "not-found", "a helicopter is not a street car")
  W.cars["v-b"].model = "car"
  W.inst["c-b"] = "i2"
  test.fails(function() s:command("streetrace", {"a"}) end, "not-found", "another instance")
  W.inst["c-b"] = nil
  W.activity["c-b"] = "race-lobby-1"
  test.fails(function() s:command("streetrace", {"a"}) end, "busy", "b is in a race lobby")
  W.activity["c-b"] = nil
  W.activity["c-a"] = "mission-2"
  test.fails(function() s:command("streetrace", {"a"}) end, "busy", "a is in a mission")
  W.activity["c-a"] = nil
  W.cars["v-a"].model = "boat"
  test.fails(function() s:command("streetrace", {"a"}) end, "invalid", "the challenger must drive a land vehicle")
  W.cars["v-a"].model = "car"
  test.fails(function() s:command("streetrace", {"a", "Zed"}) end, "not-found", "by name: nobody called Zed")
  s:command("streetrace", {"b", "off"})
  test.fails(function() s:command("streetrace", {"a"}) end, "not-permitted", "b takes no challenges")
  s:command("streetrace", {"b", "on"})
  s:command("streetrace", {"a"})
  s:command("streetrace", {"b", "no"})
  test.ok(last(s, "a", "online.notify").text:find("turned down"), "a hears the no")
  test.fails(function() s:command("streetrace", {"a"}) end, "busy", "not again for a minute")
  s:advance(61000)
  s:command("streetrace", {"a"})
  s:advance(21000)
  test.ok(last(s, "a", "online.notify").text:find("did not answer"), "an unanswered challenge expires")
  test.fails(function() s:command("streetrace", {"b", "accept"}) end, "not-found", "nothing left to accept")
end)

test("no spamming: one challenge per 10 s, a taken-back challenge waits too, the newest replaces an older one", function(s)
  local W = setup(s, {challenge_every_s = 10})
  driver(s, W, "a", 0, 0)
  driver(s, W, "b", 4, 0)
  driver(s, W, "c", 8, 0)
  s:command("streetrace", {"a", "Nameb"})
  s:command("streetrace", {"a", "cancel"})
  s:advance(11000)
  test.fails(function() s:command("streetrace", {"a", "Nameb"}) end, "busy", "after taking it back, not b again for a minute")
  s:command("streetrace", {"a", "Namec"})
  test.fails(function() s:command("streetrace", {"a", "Nameb"}) end, "busy", "one challenge per 10 s")
  s:command("streetrace", {"b", "Namec"})
  test.eq(last(s, "c", "online.street.challenge").from, "Nameb", "c now has b's challenge")
  test.ok(last(s, "a", "online.notify").text:find("got another"), "a hears it was replaced")
  s:command("streetrace", {"c", "accept"})
  test.eq(s:command("streetrace", {"c", "status"}).opponent, "Nameb", "c races b")
end)

test("no finish in range: no race", function(s)
  local W = setup(s, {finishes = {{x = 0.0, y = 200.0, z = 0.0}}})
  driver(s, W, "a", 0, 0)
  driver(s, W, "b", 4, 0)
  s:command("streetrace", {"a"})
  test.fails(function() s:command("streetrace", {"b", "accept"}) end, "not-found", "200 m is too close")
  test.eq(s:command("streetrace", {"a", "status"}).state, "none", "nobody is racing")
end)

test("a finish ahead of the challenger's car is preferred", function(s)
  local W = setup(s, {finishes = {{x = 0.0, y = -1300.0, z = 0.0}, {x = 0.0, y = 1700.0, z = 0.0}}})
  driver(s, W, "a", 0, 0)
  driver(s, W, "b", 4, 0)
  s:command("streetrace", {"a"})
  s:command("streetrace", {"b", "accept"})
  s:advance(4200)
  test.eq(last(s, "a", "online.street.started").finish.y, 1700.0, "north (ahead), though 1300 m south is nearer the ideal")
end)

test("road cells: three different car drivers at one height; no aircraft; operators can purge", function(s)
  local W = setup(s, {finishes = {}, learn = {enabled = true, every_ms = 1000, min_sessions = 3}})
  for _, p in ipairs({"a", "b", "c", "d"}) do driver(s, W, p, 20, 0) end
  driver(s, W, "e", 24, 0)
  local function pass(p, z)
    move(W, p, 20, 1270, z)
    s:advance(1000)
    move(W, p, 20, 1300, z)
    s:advance(1000)
    move(W, p, 20, 0)
    s:advance(2000)
  end
  test.eq(s:command("streetrace", {"e", "status"}).finishes, 0, "no finishes yet")
  pass("a")
  pass("a")
  W.cars["v-b"].model = "heli"
  pass("b")
  W.cars["v-b"].model = "car"
  pass("c", 40)  -- 40 m above the first height: a rooftop, a bridge above, not this road
  W.cars["v-d"].model = "mystery"
  pass("d")      -- a model the catalogue does not know teaches nothing
  W.cars["v-d"].model = "car"
  test.eq(s:command("streetrace", {"e", "status"}).finishes, 0, "the same driver twice, a helicopter, an unknown model and another height do not count")
  pass("b")
  pass("d")
  test.ok(s:command("streetrace", {"e", "status"}).finishes >= 1, "three different car drivers on the road: a finish")
  local kept = s:store_get("cell:0:8")
  test.ok(type(kept) == "table" and kept.n == 3 and #kept.who == 0, "kept with its count; the hashes go once it counts")
  test.eq(s:command("streetcells", {"list"}).finishes, 1, "operators see it")
  test.eq(s:command("streetcells", {"purge", "20", "1300", "50"}).removed, 2, "and can purge it, both levels")
  test.eq(s:command("streetrace", {"e", "status"}).finishes, 0, "gone")
  test.eq(s:store_get("cell:0:8"), nil, "from the store too")
end)

test("road cells: a first driver on another level does not block the road below", function(s)
  local W = setup(s, {finishes = {}, learn = {enabled = true, every_ms = 1000, min_sessions = 3}})
  for i, p in ipairs({"roof", "a", "b", "c"}) do
    driver(s, W, p, 20, 0)
    move(W, p, 20, 1270, i == 1 and 40 or 0); s:advance(1000)
    move(W, p, 20, 1300, i == 1 and 40 or 0); s:advance(1000)
    move(W, p, 20, 0); s:advance(2000)
  end
  driver(s, W, "e", 24, 0)
  test.eq(s:command("streetrace", {"e", "status"}).finishes, 1)
  test.eq(s:store_get("cell:0:8:2").z, 0)
end)

-- ---- press E (1.4) ----------------------------------------------------------------------------------------------------
local function press(s, session, id, option) s:emit("interact.used", {session = session, id = id, option = option, resource = "online.street"}) end
local function shown(W, session, id) return (W.prompts[session] or {})[id] end

test("press E: two drivers side by side, one asks, the other takes it, and they race", function(s)
  local W = setup(s)
  driver(s, W, "a", 0, 0); driver(s, W, "b", 4, 0); s:advance(600)
  local q = shown(W, "a", "street:ask")
  test.eq(q.title, "Nameb"); test.eq(q.options[1].label, "Race"); test.eq(q.vehicle, "only")
  move(W, "b", 4, 0, 0, 12); s:advance(600)
  test.eq(shown(W, "a", "street:ask"), nil, "not at a passing car")
  move(W, "b", 4, 0); s:advance(600)
  press(s, "a", "street:ask", "race")
  test.eq(shown(W, "a", "street:ask"), nil, "asked")
  q = shown(W, "b", "street:answer")
  test.eq(q.title, "Namea wants to race"); test.eq(#q.options, 2)
  test.ok(not told(s, "b", "/streetrace"), "no command for who can press E")
  press(s, "b", "street:answer", q.options[1].id)
  test.ok(called(W, "join a1 a") and called(W, "join a1 b"))
  s:advance(4200)
  test.eq(last(s, "a", "online.street.started").distance_m, 1300)
  test.eq(shown(W, "a", "street:ask"), nil); test.eq(shown(W, "b", "street:answer"), nil, "nothing to press in the race")
end)

test("press E: no, a stake in the label, a player who wants no races, on foot", function(s)
  local W = setup(s)
  driver(s, W, "a", 0, 0); driver(s, W, "b", 4, 0); s:advance(600)
  press(s, "a", "street:ask", "race")
  press(s, "b", "street:answer", "no")
  test.ok(told(s, "a", "turned down"))
  s:advance(1000)
  test.eq(shown(W, "a", "street:ask"), nil, "not again at once")
  s:advance(61000)
  s:command("streetrace", {"a", "Nameb", "500"}); s:advance(600)
  local q = shown(W, "b", "street:answer")
  test.eq(q.options[1].label, "Race  $500")
  press(s, "b", "street:answer", "accept_0")
  test.eq(W.stakes.a1, nil, "an option that is not shown does nothing")
  press(s, "b", "street:answer", q.options[1].id)
  test.eq(W.stakes.a1["c-b"], 500)
  driver(s, W, "c", 500, 0); driver(s, W, "d", 504, 0)
  s:command("streetrace", {"d", "off"}); s:advance(600)
  test.eq(shown(W, "c", "street:ask"), nil); test.eq(shown(W, "d", "street:ask"), nil)
  s:command("streetrace", {"d", "on"}); W.seats["c-c"] = nil; s:advance(600)
  test.eq(shown(W, "c", "street:ask"), nil); test.eq(shown(W, "d", "street:ask"), nil)
end)

test("an old game gets the command in the notice", function(s)
  local W = setup(s, {old_game = true})
  driver(s, W, "a", 0, 0); driver(s, W, "b", 4, 0); s:advance(600)
  s:command("streetrace", {"a"})
  test.ok(told(s, "b", "/streetrace accept"))
end)

-- ---- bets (1.1) ------------------------------------------------------------------------------------------------------
local function bet_race(s, W, stake)
  if not W.poses.a then driver(s, W, "a", 0, 0) end
  if not W.poses.b then driver(s, W, "b", 4, 0) end
  move(W, "a", 0, 0); move(W, "b", 4, 0)
  s:advance(200)
  local r = s:command("streetrace", {"a", "Nameb", tostring(stake)})
  test.eq(r.stake, stake, "the challenge carries the stake")
  test.eq(last(s, "b", "online.street.challenge").stake, stake, "b sees it")
  s:command("streetrace", {"b", "accept", tostring(stake)})
  s:advance(4200)
end
local function wallets(W) return {W.money["c-a"], W.money["c-b"]} end

test("bets: the winner takes the pot less 5 %; a loser who hardly raced gets the stake back", function(s)
  local W = setup(s)
  bet_race(s, W, 1000)
  test.eq(wallets(W), {4000, 4000}, "both stakes taken before the countdown")
  drive(s, W, "b", 600)
  drive(s, W, "a", 1300)
  test.eq(wallets(W), {5900, 4000}, "a wins $900 ($2000 pot, $100 fee), b loses $1000")
  test.ok(told(s, "a", "You won %$900"), "a is told")
  bet_race(s, W, 1000)
  drive(s, W, "b", 200)  -- 200 of 1300 m: under 30 %
  drive(s, W, "a", 1300)
  test.eq(wallets(W), {5900, 4000}, "b hardly raced: both stakes back")
  test.ok(told(s, "b", "hardly raced"), "and told why")
end)

test("bets: forfeits never pay a pot; a player-caused death and a call-off return both stakes", function(s)
  local W = setup(s)
  bet_race(s, W, 1000)
  s:command("streetrace", {"b", "cancel"})
  test.eq(wallets(W), {5000, 4000}, "b gave up: b's stake to the sink, a gets theirs back with no winnings")
  driver(s, W, "c", 500, 0)  -- a third player, far away
  bet_race(s, W, 1000)
  s:emit("gameplay.player.died", {character_id = "c-b", source = "c-c"})
  s:advance(200)
  test.eq(wallets(W), {5000, 4000}, "killed by a player: both back")
  bet_race(s, W, 1000)
  s:emit("gameplay.player.died", {character_id = "c-b", source = "game"})
  s:advance(200)
  test.eq(wallets(W), {5000, 3000}, "a crash ('game' is no killer): b's stake to the sink, a's back")
  bet_race(s, W, 1000)
  s:emit("gameplay.player.died", {character_id = "c-a"})
  s:advance(200)
  test.eq(wallets(W), {4000, 3000}, "a died with no source: a's stake to the sink, b's back")
  driver(s, W, "a", 0, 0)
  s:command("streetrace", {"a", "Nameb", "500"})
  s:command("streetrace", {"b", "accept", "500"})
  s:advance(1000)
  move(W, "b", 4, 30)
  s:advance(200)
  test.eq(wallets(W), {4000, 3000}, "a false start: both back")
end)

test("bets: who may bet, how much, and how often", function(s)
  local W = setup(s)
  driver(s, W, "a", 0, 0)
  driver(s, W, "b", 4, 0)
  test.fails(function() s:command("streetrace", {"a", "Nameb", "100"}) end, "invalid", "under the $500 minimum")
  test.fails(function() s:command("streetrace", {"a", "Nameb", "20000"}) end, "invalid", "over the $10000 maximum")
  W.rank["c-b"] = 3
  test.fails(function() s:command("streetrace", {"a", "Nameb", "1000"}) end, "not-permitted", "b is below rank 5")
  W.rank["c-b"] = nil
  W.accounts.c = "acct-a"  -- a's own second character
  driver(s, W, "c", 0, 60)
  move(W, "b", 4, 100)
  move(W, "c", 4, 0)
  test.fails(function() s:command("streetrace", {"a", "Namec", "1000"}) end, "not-permitted", "one account's two characters")
  move(W, "c", 4, 200)
  move(W, "b", 4, 0)
  W.money["c-b"] = 300
  s:command("streetrace", {"a", "Nameb", "500"})
  test.fails(function() s:command("streetrace", {"b", "accept"}) end, "invalid", "accepting a bet names its stake")
  test.fails(function() s:command("streetrace", {"b", "accept", "50"}) end, "invalid", "the stake named must be the one offered")
  test.fails(function() s:command("streetrace", {"b", "accept", "500"}) end, "not-enough", "b cannot cover $500")
  test.eq(W.money["c-a"], 5000, "a's stake came back")
  test.eq(s:command("streetrace", {"a", "status"}).state, "none", "no race")
  W.money["c-b"] = 5000
  s:command("streetrace", {"a", "1000"})
  test.eq(last(s, "b", "online.street.challenge").stake, 1000, "a stake alone challenges the nearest driver")
end)

test("bets: three paid races per pair a day; then stakes are refused", function(s)
  local W = setup(s)
  for _ = 1, 3 do
    bet_race(s, W, 500)
    drive(s, W, "b", 600)
    drive(s, W, "a", 1300)
    move(W, "a", 0, 0); move(W, "b", 4, 0)
  end
  test.eq(wallets(W), {5000 + 3 * 450, 5000 - 3 * 500}, "three paid races")
  s:command("streetrace", {"a", "Nameb", "500"})
  test.fails(function() s:command("streetrace", {"b", "accept", "500"}) end, "busy", "a fourth paid race today is refused")
  s:command("streetrace", {"a", "Nameb"})
  s:command("streetrace", {"b", "accept"})
  test.eq(s:command("streetrace", {"b", "status"}).state, "countdown", "a race without a stake is still fine")
end)

test("bets: a winner whose position jumped wins the race but not the money; unknown accounts cannot bet", function(s)
  local W = setup(s)
  bet_race(s, W, 1000)
  drive(s, W, "b", 600)
  drive(s, W, "a", 300)
  W.seats["c-a"] = nil
  s:advance(1600)
  move(W, "a", 120, 300)  -- a 120 m hop sideways during a 1.6 s stop: re-anchored, not a teleport
  W.seats["c-a"] = {vehicle_id = "v-a", seat = 0}
  s:advance(200)
  for x = 100, 0, -20 do move(W, "a", x, 300); s:advance(200) end  -- back onto the road, at car speed
  drive(s, W, "a", 1300)
  test.ok(last(s, "a", "online.street.result").won, "a still wins the race")
  test.eq(wallets(W), {5000, 5000}, "but both stakes come back")
  W.accounts.d = false     -- no account known for d
  driver(s, W, "d", 0, 0)
  move(W, "b", 4, 0)
  s:advance(200)
  test.fails(function() s:command("streetrace", {"d", "Nameb", "500"}) end, "not-permitted", "no bets without a known account")
end)

-- ---- street rep (1.2) ------------------------------------------------------------------------------------------------
local function plain_race(s, W)
  race(s, W)
  drive(s, W, "b", 600)
  drive(s, W, "a", 1300)
  move(W, "a", 0, 0); move(W, "b", 4, 0)
end

test("rep: a win earns 20, a loss costs 3, tiers go up, and the challenge names the tier", function(s)
  local W = setup(s)
  plain_race(s, W)
  test.eq(s:command("streetrace", {"a", "rep"}).rep, 20, "a won: +20")
  test.eq(s:command("streetrace", {"b", "rep"}).rep, 0, "b lost (never below 0)")
  test.eq(last(s, "a", "online.street.result").rep_delta, 20, "the result carries the change")
  test.ok(told(s, "a", "Street rep %+20"), "a is told")
  plain_race(s, W)
  plain_race(s, W)
  local r = s:command("streetrace", {"a", "rep"})
  test.eq({r.rep, r.tier}, {60, "Known"}, "three wins: Known")
  plain_race(s, W)
  test.eq(s:command("streetrace", {"a", "rep"}).rep, 60, "a fourth win over the same account today earns nothing")
  race(s, W)
  test.ok(told(s, "b", "Namea %(Known%) challenges you"), "the challenge names the challenger's tier")
end)

test("rep: forfeits earn the winner nothing; beating a higher tier earns a bonus; no rep within one account", function(s)
  local W = setup(s)
  s:store_set("rep:c-b", 160)  -- b is Respected
  race(s, W)
  s:command("streetrace", {"b", "cancel"})
  test.eq({s:command("streetrace", {"a", "rep"}).rep, s:command("streetrace", {"b", "rep"}).rep}, {0, 157},
          "b gave up: -3 for b, nothing for a")
  plain_race(s, W)
  test.eq(s:command("streetrace", {"a", "rep"}).rep, 30, "a (Nobody) beat b (Respected): 20 + 2 tiers x 5")
  W.accounts.c = "acct-a"
  driver(s, W, "c", 500, 0)
  move(W, "c", 4, 0); move(W, "b", 4, 400)
  s:advance(200)
  s:command("streetrace", {"a", "Namec"})
  s:command("streetrace", {"c", "accept"})
  s:advance(4200)
  drive(s, W, "c", 600)
  drive(s, W, "a", 1300)
  test.eq(s:command("streetrace", {"a", "rep"}).rep, 30, "a win over one's own second character earns nothing")
end)

test("rep: no loss when killed by a player; a low-rank loser gives no rep; 60 a day at most", function(s)
  local W = setup(s)
  driver(s, W, "c", 500, 0)
  s:store_set("rep:c-b", 20)
  race(s, W)
  s:emit("gameplay.player.died", {character_id = "c-b", source = "c-c"})
  s:advance(200)
  test.eq(s:command("streetrace", {"b", "rep"}).rep, 20, "b was killed by a player: no rep lost")
  test.eq(s:command("streetrace", {"a", "rep"}).rep, 0, "and a earned nothing")
  W.rank["c-b"] = 2
  plain_race(s, W)
  test.eq(s:command("streetrace", {"a", "rep"}).rep, 0, "beating a rank 2 racer earns no rep")
  test.eq(s:command("streetrace", {"b", "rep"}).rep, 17, "the fair loss still costs b")
  W.rank["c-b"] = nil
  s:store_set("rep:c-b", 300)  -- b is Feared: each win over b earns 20 + 3 x 5 = 35
  plain_race(s, W)
  test.eq(s:command("streetrace", {"a", "rep"}).rep, 35, "35 for beating a Feared racer")
  plain_race(s, W)
  test.eq(s:command("streetrace", {"a", "rep"}).rep, 35, "a second 35 would pass the 60 a day: nothing")
  test.ok(told(s, "a", "gained your street rep for today"), "and a is told")
end)

-- ---- car meets (1.3) -------------------------------------------------------------------------------------------------
local function meet_setup(s)
  return setup(s, {finishes = {{x = 0.0, y = 1300.0, z = 0.0}, {x = 0.0, y = -1300.0, z = 0.0}, {x = 0.0, y = 150.0, z = 0.0}},
                   meet = {enabled = true, surveyors = {"acct-a"}},
                   meet_spots = {{id = "m1", name = "Pier Lot", x = 0.0, y = 0.0, z = 0.0, heading = 0.0}}})
end

test("meets: a blip for everyone, one notice an hour to drivers nearby in the public world", function(s)
  local W = meet_setup(s)
  driver(s, W, "a", 0, 500)
  driver(s, W, "b", 0, 3000)
  W.inst["c-c"] = "solo:c-c"
  driver(s, W, "c", 0, 400)
  s:advance(5200)
  local blips = last(s, "b", "online.blips")
  test.ok(blips and blips.layer == "street_meet" and blips.blips[1].kind == "race", "the meet is a street-race blip")
  test.eq(blips.blips[1].as, "car_meet", "with its own icon for a game that knows it")
  test.ok(told(s, "a", "Car meet at Pier Lot"), "a, 500 m away, hears about it")
  test.ok(not told(s, "b", "Car meet"), "b, 3 km away, does not")
  test.ok(not told(s, "c", "Car meet"), "c, in a solo session, does not")
  local n = #sent(s, "a", "online.notify")
  s:advance(60000)
  test.eq(#sent(s, "a", "online.notify"), n, "not again within the hour")
  test.eq(s:command("streetrace", {"a", "meet"}).meet, "Pier Lot", "/streetrace meet names it")
end)

test("meets: anyone at the meet can be challenged; the race starts from the meet and earns 5 more rep", function(s)
  local W = meet_setup(s)
  driver(s, W, "a", 0, 0)
  driver(s, W, "b", 50, 0)  -- 50 m apart: too far without a meet
  s:command("streetrace", {"a"})
  test.fails(function() s:command("streetrace", {"b", "accept"}) end, "invalid", "a meet start is still side by side")
  move(W, "b", 8, 0)
  s:command("streetrace", {"b", "accept"})
  s:advance(4200)
  test.eq(last(s, "a", "online.street.started").finish.y, 1300.0, "the finish is picked from the meet spot")
  drive(s, W, "b", 600)
  drive(s, W, "a", 1300)
  test.eq(s:command("streetrace", {"a", "rep"}).rep, 25, "a fair win from a meet: 20 + 5")
  move(W, "a", 0, 0); move(W, "b", 90, 0)  -- b outside the meet's 60 m
  s:advance(200)
  test.fails(function() s:command("streetrace", {"a", "Nameb"}) end, "not-found", "outside the meet: the 25 m rule")
end)

test("meets: only surveyors record spots, on a known road at its height", function(s)
  local W = meet_setup(s)
  driver(s, W, "a", 0, 140)
  driver(s, W, "b", 4, 140)
  test.fails(function() s:command("streetrace", {"b", "meet", "add", "Lot"}) end, "not-permitted", "b is no surveyor")
  local r = s:command("streetrace", {"a", "meet", "add", "Beach", "Lot"})
  test.eq(r.name, "Beach Lot", "a records a spot where a's car is")
  test.eq(#s:command("streetrace", {"a", "meet", "list"}).spots, 2, "two spots now")
  move(W, "a", 0, 140, 40)
  test.fails(function() s:command("streetrace", {"a", "meet", "add", "Roof"}) end, "invalid", "40 m above the road: refused")
  move(W, "a", 3000, 3000)
  test.fails(function() s:command("streetrace", {"a", "meet", "add", "Field"}) end, "invalid", "no known road near: refused")
  test.eq(s:command("streetrace", {"a", "meet", "remove", r.added}).removed, r.added, "and removes it")
  test.ok(s:store_get("meetspot:" .. r.added) == nil, "from the store too")
end)


test("hops after a standstill are no drive: they ignore the roads", function(s)
  local W = setup(s)
  race(s, W)
  local y = 0
  for _ = 1, 5 do  -- stop 2 s, hop 200 m, again
    s:advance(2000)
    y = y + 200
    move(W, "a", 0, y)
    s:advance(200)
    if #sent(s, "a", "online.street.result") > 0 then break end
  end
  local r = last(s, "a", "online.street.result")
  test.ok(r == nil or r.reason == "teleported", "never a win from hops")
  if r == nil then
    drive(s, W, "a", 1300)
    test.eq(#sent(s, "a", "online.street.result"), 0, "the hopped ground is missing from the progress")
  end
end)

test("a stolen street car races like one's own", function(s)
  local W = setup(s)
  driver(s, W, "a", 0, 0)
  driver(s, W, "b", 4, 0)
  W.seats["c-a"] = nil
  W.street = {}
  local function at(y, speed)
    W.poses.a = {x = 0, y = y, z = 0}
    W.street.a = {entity = 9, model = "", x = 0, y = y, z = 0, heading = 0, speed = speed or 0}
  end
  at(0)
  s:advance(200)
  s:command("streetrace", {"a"})
  test.ok(last(s, "b", "online.street.challenge"), "b is challenged from the street car")
  s:command("streetrace", {"b", "accept"})
  s:advance(4200)
  for y = 0, 1304, 8 do at(y, 40); s:advance(200) end
  test.ok((last(s, "a", "online.street.result") or {}).won)
end)

-- 12-24: the server may cut a call off anywhere (its time limit).
for _, c in ipairs({{"store.set", 1}, {"store.set", 2}, {"online.activities.settle_pot", 1}, {"online.activities.finish", 1},
                    {"online.activities.leave", 1}, {"online.activities.complete", 1}}) do
  test("the end of a bet race cut off at " .. c[1] .. " " .. c[2] .. ": the pot once, nobody stays in the race", function(s)
    local W = setup(s)
    bet_race(s, W, 1000)
    drive(s, W, "b", 600)
    s:cut(c[1], c[2])
    drive(s, W, "a", 1300)
    s:advance(5000)
    test.eq(wallets(W), {5900, 4000})
    test.eq({W.activity["c-a"], W.activity["c-b"]}, {})
    local results = 0
    for _, m in ipairs(s:messages({to = "a", name = "online.street.result"})) do if m.data.won then results = results + 1 end end
    test.eq(results, 1, "one result card")
    for key in pairs(s.store) do
      local v = s:store_get(key)
      if key:find("^pair:") then test.eq(v, 1, "one paid race of today's") end
      if key:find("^won:") then test.eq(v, 900, "today's winnings, once") end
    end
    test.ok(told(s, "a", "You won") and told(s, "b", "You lost your %$1,000"), "and the right word")
    s.cuts = nil
    bet_race(s, W, 500)  -- free to race again
    test.eq(wallets(W), {5400, 3500})
  end)
end
test("a bet race whose start is cut off: called off, both stakes back", function(s)
  local W = setup(s)
  driver(s, W, "a", 0, 0)
  driver(s, W, "b", 4, 0)
  s:advance(200)
  s:command("streetrace", {"a", "Nameb", "1000"})
  s:cut("online.activities.stake")
  test.eq(s:try_command("streetrace", {"b", "accept", "1000"}), false)
  s:advance(5000)
  test.eq({W.money["c-a"], W.money["c-b"] or 5000}, {5000, 5000})
  test.eq({W.activity["c-a"], W.activity["c-b"]}, {})
end)
