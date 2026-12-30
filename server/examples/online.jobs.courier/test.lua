-- Tests of online.jobs.courier: sixm-server --test-resource server/examples/online.jobs.courier
-- A straight road along +y with a spot every 100 m.
local function setup(s, config, opts)
  opts = opts or {}
  local W = {pose = {}, seat = {}, car = {}, activity = {}, paid = {}, who = {}, n = 0, joins = 0}
  s:stub("world.player_pose", function(q) return W.pose[q.session] end, "world.read")
  s:stub("npcs.street_car", function(q) return W.street and W.street(q) end, "sixm.npcs")
  s:stub("vehicles.seat_of", function(q) return W.seat[q.character_id] end, "vehicles.read")
  s:stub("vehicles.get", function(q) return W.car[q.vehicle_id] end, "vehicles.read")
  s:stub("vehicles.models", function() return {van = {category = "van", seats = 2}, bike = {category = "motorcycle", seats = 1}, heli = {category = "helicopter", seats = 4}} end, "vehicles.read")
  s:stub("session.get", function(q) return {display_name = q.session, account_id = "acct-" .. (opts.one_account and "x" or q.session)} end, "sessions.read")
  s:dependency("gameplay.characters", {exports = {}})
  s:dependency("online.activities", {exports = {
    register_type = function(d)
      if opts.register_error then error(opts.register_error, 0) end
      return d.id .. "-token"
    end,
    create = function() W.n = W.n + 1; return "k" .. W.n end,
    join = function(iid, session)
      if W.refuse_join or W.strict and W.activity[W.who[session] or "c-" .. session] then error("busy: elsewhere", 0) end
      W.joins = W.joins + 1; W.activity[W.who[session] or "c-" .. session] = iid; return {instance_id = iid}
    end,
    leave = function(session) W.activity[W.who[session] or "c-" .. session] = nil; return true end,
    finish = function(iid, id, info)
      W.done = W.done or {}
      if W.done[iid] then return {duplicate = true} end  -- asked again: the ledger's answer
      if W.activity[id] ~= iid then error("invalid: not taking part", 0) end
      W.activity[id], W.done[iid] = nil, true
      W.paid[#W.paid + 1] = info.cash
      return {}
    end,
    complete = function() return {} end,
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
local function put(W, ses, y) W.pose[ses] = {x = 0, y = y, z = 0}; W.car["v-" .. ses].location = {x = 0, y = y, z = 0} end
local function player(s, W, ses, y, model)
  W.seat["c-" .. ses] = {vehicle_id = "v-" .. ses, seat = 0}
  W.car["v-" .. ses] = {model = model or "van"}
  put(W, ses, y)
  s:player({session = ses, name = ses, character_id = "c-" .. ses})
  s:emit("session.character_activated", {session = ses, character_id = "c-" .. ses})
end
local function goal(s, ses)
  local m = s:messages({to = ses, name = "online.objective"})
  return m[#m] and m[#m].data
end
local function drive(s, W, ses, y, mps)
  local from = W.pose[ses].y
  local n = math.max(1, math.ceil(math.abs(y - from) / (mps or 15) * 5))
  for i = 1, n do put(W, ses, from + (y - from) * i / n); s:advance(200) end
end
local function stop(s) s:advance(3600) end
local function leg(s, W, ses, mps) drive(s, W, ses, goal(s, ses).y, mps); stop(s) end
local function emitted(s, name) local out = {} for _, e in ipairs(s.emitted) do if e.name == name then out[#out + 1] = e.payload end end return out end
local function told(s, ses, text) for _, m in ipairs(s:messages({to = ses, name = "online.notify"})) do if m.data.text:find(text, 1, true) then return true end end return false end

test("a run: load, five addresses, each paid once, the bonus with the last", function(s)
  local W = setup(s)
  player(s, W, "a", 1500)
  test.ok(s:command("courier", {"a", "start"}).text:find("depot"))
  leg(s, W, "a")
  test.eq(goal(s, "a").text, "Parcel 1 of 5")
  for _ = 1, 5 do leg(s, W, "a") end
  test.eq(#W.paid, 5)
  for n = 1, 4 do test.ok(W.paid[n] >= 45 + 31 + 25 and W.paid[n] <= 45 + 172 + 25, "parcel " .. n .. ": " .. W.paid[n]) end
  test.ok(told(s, "a", "all on time"))
  local run = emitted(s, "online.courier.run")
  test.eq({#run, run[1].parcels, run[1].on_time}, {1, 5, true})
  test.eq(goal(s, "a").text, "", "nothing left to do")
  test.eq(W.activity["c-a"], nil)
  test.fails(function() s:command("courier", {"a", "start"}) end, "busy")
  s:advance(6000)
  s:command("courier", {"a", "start"})
end)

test("stopping early, dying, leaving: what was delivered is paid, never twice, and no run is counted", function(s)
  local W = setup(s)
  player(s, W, "a", 1500)
  s:command("courier", {"a", "start"})
  leg(s, W, "a")
  leg(s, W, "a")
  test.eq(#W.paid, 1)
  s:advance(400)
  s:emit("session.closed", {session = "a"})
  test.eq(W.activity["c-a"], nil, "the open parcel is given up")
  player(s, W, "a", 1500)
  s:advance(20000)
  test.eq({#W.paid, #emitted(s, "online.courier.run")}, {1, 0})
end)

-- One stall of the connection on the way: the position stands, then is where the car is by then.
local function stalled_leg(s, W, ses, mps, stall_s, jump)
  local from, to = W.pose[ses].y, goal(s, ses).y
  local dir = to > from and 1 or -1
  local half = from + (to - from) / 2
  W.car["v-" .. ses].velocity = {x = 0, y = dir * mps, z = 0}
  drive(s, W, ses, half, mps)
  s:advance(stall_s * 1000)
  put(W, ses, half + dir * (jump or mps * stall_s))
  s:advance(200)
  drive(s, W, ses, to, mps)
  W.car["v-" .. ses].velocity = {x = 0, y = 0, z = 0}
  stop(s)
end
for _, case in ipairs({{30, 2.4}, {30, 3.2}, {25, 3.2}, {20, 3.6}, {15, 4.6}, {30, 6}}) do
  test("a stall of " .. case[2] .. " s at " .. case[1] .. " m/s on every leg costs nothing", function(s)
    local W = setup(s)
    player(s, W, "a", 1500)
    s:command("courier", {"a", "start"})
    leg(s, W, "a")
    for _ = 1, 5 do stalled_leg(s, W, "a", case[1], case[2]) end
    test.eq(#W.paid, 5)
    test.ok(told(s, "a", "all on time"))
  end)
end
test("a jump in a stall is still refused; a long pull-away hidden by lag costs its share only", function(s)
  local W = setup(s)
  player(s, W, "a", 1500)
  s:command("courier", {"a", "start"})
  leg(s, W, "a")
  stalled_leg(s, W, "a", 30, 1, 120)  -- 120 m in a second
  test.eq(#W.paid, 0)
  test.ok(told(s, "a", "that drive had a jump in it"))
  -- From a standstill: 10 s hidden, 150 m further on.
  local from, to = W.pose.a.y, goal(s, "a").y
  local dir = to > from and 1 or -1
  s:advance(10000)
  put(W, "a", from + dir * 150)
  leg(s, W, "a")
  local full = 45 + math.floor(math.abs(to - from) / 8)
  test.eq(#W.paid, 1)
  test.ok(W.paid[1] > 0.5 * full and W.paid[1] < full + 25, "its share: " .. W.paid[1] .. " of " .. full + 25)
end)

test("a teleport after a real stall ends the run", function(s)
  local W = setup(s)
  player(s, W, "a", 1500)
  s:command("courier", {"a", "start"})
  leg(s, W, "a")
  local from, to = W.pose.a.y, goal(s, "a").y
  W.car["v-a"].velocity = {x = 0, y = 30, z = 0}
  drive(s, W, "a", from + (to > from and 15 or -15), 30)
  s:advance(3000)
  put(W, "a", to)
  s:advance(4000)
  test.ok(told(s, "a", "further than a car can drive"))
  test.eq(#W.paid, 0)
end)

test("a teleport to the address pays nothing; a slow driver is only late", function(s)
  local W = setup(s)
  player(s, W, "a", 1500)
  s:command("courier", {"a", "start"})
  leg(s, W, "a")
  put(W, "a", goal(s, "a").y)
  s:advance(5000)
  test.ok(told(s, "a", "further than a car can drive"))
  test.eq(#W.paid, 0)
  s:advance(6000)
  s:command("courier", {"a", "start"})
  leg(s, W, "a")
  local from = W.pose.a.y
  local to = goal(s, "a").y
  drive(s, W, "a", to, 4)
  stop(s)
  test.eq(#W.paid, 1)
  test.eq(W.paid[1], 45 + math.floor(math.abs(to - from) // 100 * 100 / 8), "no on-time bonus")
end)

test("a frozen connection of ten seconds in the middle of a drive costs no parcel", function(s)
  local W = setup(s)
  player(s, W, "a", 1500)
  s:command("courier", {"a", "start"})
  leg(s, W, "a")
  local to = goal(s, "a").y
  local from = W.pose.a.y
  drive(s, W, "a", (from + to) / 2)
  s:advance(1200)                              -- positions stop coming
  put(W, "a", (from + to) / 2 + (to > from and 18 or -18))  -- and catch up
  s:advance(200)
  drive(s, W, "a", to)
  stop(s)
  test.eq(#W.paid, 1)
end)

test("a shared street car does it too", function(s)
  local W = setup(s)
  player(s, W, "a", 1500)
  W.seat["c-a"] = nil
  test.fails(function() s:command("courier", {"a", "start"}) end, "get into a car")
  W.street = function(q) local p = W.pose[q.session]; return {entity = 9, model = "", x = p.x, y = p.y, z = p.z, speed = 0.0} end
  s:command("courier", {"a", "start"})
  leg(s, W, "a")
  leg(s, W, "a")
  test.eq(#W.paid, 1, "the first parcel, delivered in a stolen car")
end)

test("the hourly cap ends the work for an account, whichever character; nothing above it is paid", function(s)
  local W = setup(s, {hourly_cap = 300}, {one_account = true})
  player(s, W, "a", 1500)
  player(s, W, "b", 1500)
  s:command("courier", {"a", "start"})
  for _ = 1, 6 do if goal(s, "a").text ~= "" then leg(s, W, "a") end end
  s:command("courier", {"b", "start"})
  leg(s, W, "b")
  leg(s, W, "b")
  local sum = 0
  for _, c in ipairs(W.paid) do sum = sum + c end
  test.ok(sum <= 300, sum)
  test.ok(told(s, "a", "earned your courier money"))
  s:advance(6000)
  test.fails(function() s:command("courier", {"a", "start"}) end, "earned your courier money", "no run whose parcels cannot be paid")
end)

test("who can start: a road vehicle, nothing else going on, a depot near; out of the vehicle ends it", function(s)
  local W = setup(s)
  player(s, W, "a", 1500, "heli")
  test.fails(function() s:command("courier", {"a", "start"}) end, "invalid")
  W.car["v-a"].model = "bike"
  W.activity["c-a"] = "race"
  test.fails(function() s:command("courier", {"a", "start"}) end, "busy")
  W.activity["c-a"] = nil
  put(W, "a", 90000)
  test.fails(function() s:command("courier", {"a", "start"}) end, "unavailable")
  put(W, "a", 1500)
  s:command("courier", {"a", "start"})
  test.fails(function() s:command("courier", {"a", "start"}) end, "already")
  W.seat["c-a"] = nil
  s:advance(31000)
  test.ok(told(s, "a", "left your vehicle"))
end)

test("going into another activity ends the run; an activity that cannot be joined is given up after a few tries", function(s)
  local W = setup(s)
  player(s, W, "a", 1500)
  s:command("courier", {"a", "start"})
  leg(s, W, "a")
  s.queue[#s.queue + 1] = {name = "online.activity.left", payload = {instance_id = W.activity["c-a"], reason = "moved"}, source = "online.activities"}
  s:_deliver()
  test.ok(told(s, "a", "left the street"))
  s:advance(6000)
  W.refuse_join = true
  s:command("courier", {"a", "start"})
  leg(s, W, "a")
  s:advance(15000)
  test.ok(told(s, "a", "another activity"))
end)

test("turned off: the city page and the command say so", function(s)
  local W = setup(s, {enabled = false})
  player(s, W, "a", 1500)
  test.fails(function() s:command("courier", {"a", "start"}) end, "unavailable")
  test.eq(s:export("status", "a").duty, false)
end)

test("every road spot is a place with a height (the taxi's list)", function()
  test.eq(#test.config.spots, 43)
  for _, p in ipairs(test.config.spots) do test.ok(p.x and p.y and p.z) end
end)

-- The connection drops: online.activities gives the parcel up; the player comes back as a new session.
local function lose(s, W, ses) W.pose[ses] = nil; s:emit("session.suspended", {session = ses, character_id = "c-" .. ses}) end
local function come_back(s, W, ses, new, y)
  W.car["v-" .. ses].location = {x = 0, y = y, z = 0}
  W.pose[new], W.who[new] = {x = 0, y = y, z = 0}, "c-" .. ses
  s:player({session = new, name = ses, character_id = "c-" .. ses})
  s:emit("session.character_activated", {session = new, character_id = "c-" .. ses, resumed = true})
end
local function drive_as(s, W, ses, new, y)
  local from = W.pose[new].y
  local n = math.max(1, math.ceil(math.abs(y - from) / 3))
  for i = 1, n do
    W.pose[new] = {x = 0, y = from + (y - from) * i / n, z = 0}
    W.car["v-" .. ses].location = W.pose[new]
    s:advance(200)
  end
end

test("a lost connection of a minute in the middle of a parcel: the run goes on, on time, and every parcel is paid once", function(s)
  local W = setup(s, nil, {one_account = true})
  player(s, W, "a", 1500)
  s:command("courier", {"a", "start"})
  leg(s, W, "a")
  leg(s, W, "a")
  local from, to = W.pose.a.y, goal(s, "a").y
  local half = (from + to) / 2
  drive(s, W, "a", half)
  lose(s, W, "a")
  test.eq(W.activity["c-a"], nil)
  s:advance(60000)
  come_back(s, W, "a", "b", half)
  test.eq(goal(s, "b"), {text = "Parcel 2 of 5", x = 0, y = to, z = 0})
  s:advance(400)
  drive_as(s, W, "a", "b", to)
  stop(s)
  test.eq(#W.paid, 2)
  for _ = 3, 5 do drive_as(s, W, "a", "b", goal(s, "b").y); stop(s) end
  test.eq(#W.paid, 5)
  test.ok(told(s, "b", "all on time"))
end)

test("a lost connection is no short cut: put down next to the address, that parcel is not paid; the run goes on", function(s)
  local W = setup(s)
  player(s, W, "a", 1500)
  s:command("courier", {"a", "start"})
  leg(s, W, "a")
  local to = goal(s, "a").y
  lose(s, W, "a")
  come_back(s, W, "a", "b", to)
  stop(s); stop(s)
  test.eq(#W.paid, 0)
  test.ok(told(s, "b", "Parcel not paid"))
  test.eq(goal(s, "b").text, "Parcel 2 of 5")
end)

test("away too long, or gone for good: the run is over", function(s)
  local W = setup(s, {away_s = 60})
  for n, ses in ipairs({"a", "b"}) do
    player(s, W, ses, 1500)
    s:command("courier", {ses, "start"})
    lose(s, W, ses)
    if n == 1 then s:advance(61000) else s:emit("session.closed", {session = ses, reason = "grace_expired"}) end
    come_back(s, W, ses, ses .. "2", 1500)
    test.eq(s:export("status", ses .. "2").duty, false)
  end
end)

test("an online.activities that does not know the job: refused at the start, not after the first address", function(s)
  local W = setup(s, nil, {register_error = "not-permitted: online.jobs.courier may not call register_type"})
  player(s, W, "a", 1500)
  test.fails(function() s:command("courier", {"a", "start"}) end, "unavailable: the courier job is not set up")
  test.eq(s:export("status", "a").enabled, false, "the city page leaves it out")
  test.eq(goal(s, "a"), nil)
end)

test("the job restarted while online.activities kept running still works", function(s)
  local W = setup(s, nil, {register_error = "conflict: activity type courier is already registered"})
  player(s, W, "a", 1500)
  s:command("courier", {"a", "start"})
end)

-- ---- press E ---------------------------------------------------------------------------------------------------------------
local function game(s)
  local P = {shown = nil, reacts = {}, people = {}}
  s:stub("interact.supported", function() return true end, "sixm.interact")
  s:stub("interact.show", function(q) P.shown = {title = q.title, label = q.options[1].label, y = q.y, vehicle = q.vehicle}; return true end, "sixm.interact")
  s:stub("interact.hide", function() P.shown = nil; return true end, "sixm.interact")
  s:stub("interact.react", function(q) P.reacts[#P.reacts + 1] = {q.entity, q.kind}; return true end, "sixm.interact")
  s:stub("npcs.near", function() return P.people end, "sixm.npcs")
  function P.press()
    s.queue[#s.queue + 1] = {name = "interact.used", payload = {session = "a", id = "courier:stop", option = "do", resource = "online.jobs.courier"}}
    s:_deliver()
    s:advance(400)
  end
  return P
end

test("press E: take the parcels and deliver, only while stopped there; whoever stands there says thanks", function(s)
  local P = game(s)
  local W = setup(s)
  player(s, W, "a", 1500)
  s:command("courier", {"a", "start"})
  s:advance(1000)
  test.eq(P.shown, nil)
  local depot = goal(s, "a").y
  drive(s, W, "a", depot)
  s:advance(400)
  test.eq(P.shown, {title = "Depot", label = "Take parcels", y = depot, vehicle = true})
  P.press()
  test.eq({P.shown, goal(s, "a").text}, {nil, "Parcel 1 of 5"})
  P.press()
  test.eq(#W.paid, 0, "nothing on the way")
  P.people = {{entity = 31, x = 0, y = 0, z = 0, distance = 4}}
  drive(s, W, "a", goal(s, "a").y)
  s:advance(400)
  test.eq({P.shown.title, P.shown.label}, {"Parcel 1 of 5", "Deliver"})
  P.press()
  test.eq({#W.paid, P.reacts}, {1, {{31, "handover"}}})
  test.eq({goal(s, "a").text, P.shown}, {"Parcel 2 of 5", nil})
  -- Nobody presses: it is delivered after a while.
  drive(s, W, "a", goal(s, "a").y)
  s:advance(5000)
  test.eq(#W.paid, 1)
  s:advance(6000)
  test.eq(#W.paid, 2)
end)

test("press E on foot next to the vehicle: paid once, time to get back in; away from it the run ends as before", function(s)
  local P = game(s)
  local W = setup(s)
  player(s, W, "a", 1500)
  s:command("courier", {"a", "start"})
  drive(s, W, "a", goal(s, "a").y)
  s:advance(400)
  local seat = W.seat["c-a"]
  W.seat["c-a"] = nil
  s:advance(40000)
  test.eq(P.shown.label, "Take parcels", "longer than out_of_car_s")
  P.press()
  test.eq(goal(s, "a").text, "Parcel 1 of 5")
  s:advance(20000)
  W.seat["c-a"] = seat
  drive(s, W, "a", goal(s, "a").y)
  s:advance(400)
  W.seat["c-a"] = nil
  P.press()
  test.eq(#W.paid, 1)
  P.press()
  test.eq(#W.paid, 1, "once")
  s:advance(31000)
  test.ok(told(s, "a", "left your vehicle"))
  test.eq(P.shown, nil)
end)

test("on foot at an address the vehicle never reached: nothing to press", function(s)
  local P = game(s)
  local W = setup(s)
  player(s, W, "a", 1500)
  s:command("courier", {"a", "start"})
  drive(s, W, "a", goal(s, "a").y)
  s:advance(400)
  P.press()
  W.seat["c-a"] = nil
  W.pose.a = {x = 0, y = goal(s, "a").y, z = 0}
  s:advance(1000)
  test.eq(P.shown, nil)
  P.press()
  test.eq(#W.paid, 0)
end)

test("here and now: the run under way", function(s)
  local W = setup(s)
  player(s, W, "a", 1500)
  local function here() return s:export("city_now", {session = "a", character_id = "c-a"}).rows end
  test.eq(#here(), 0)
  s:command("courier", {"a", "start"})
  test.eq({here()[1].text, here()[1].acts[1].a}, {"Take the parcels at the depot", "stop"})
end)

-- 12-24: the server may cut a call off anywhere (its time limit).
for _, c in ipairs({{"store.get", 1}, {"store.set", 1}, {"store.set", 2}, {"online.activities.finish", 1}}) do
  test("a parcel whose payment is cut off at " .. c[1] .. " " .. c[2] .. ": counted and paid once, the run goes on", function(s)
    local W = setup(s)
    player(s, W, "a", 1500)
    s:command("courier", {"a", "start"})
    leg(s, W, "a")
    leg(s, W, "a")
    s:cut(c[1], c[2])
    for _ = 1, 4 do leg(s, W, "a") end
    test.eq(#W.paid, 5)
    local sum = 0
    for _, cash in ipairs(W.paid) do sum = sum + cash end
    test.eq(s:store_get("earned:" .. os.date("!%Y%m%d") .. ":acct-a"), sum, "the caps count each once")
    local run = emitted(s, "online.courier.run")
    test.eq({#run, run[1].parcels}, {1, 5})
  end)
end
for _, name in ipairs({"create", "join"}) do
  test("the start of a leg cut off at " .. name .. ": the player is not left in an activity, the run goes on", function(s)
    local W = setup(s)
    W.strict = true  -- as online.activities: nobody joins a second one
    player(s, W, "a", 1500)
    s:command("courier", {"a", "start"})
    s:cut("online.activities." .. name)
    for _ = 1, 6 do leg(s, W, "a") end
    test.eq(#W.paid, 5)
    s:advance(1000)
    test.eq(W.activity["c-a"], nil)
  end)
end
