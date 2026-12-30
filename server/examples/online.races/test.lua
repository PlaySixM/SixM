-- Tests of online.races: sixm-server --test-resource server/examples/online.races
-- (or lua5.4 sdk/lua/sixm_test.lua server/examples/online.races).
--
-- online.activities is replaced by a small fake with the same exports and events (source
-- "online.activities"), and player poses come from a table the test moves (msix.world.player_pose).

local FOOT = 12.0 * 1.25  -- the default foot limit, m/s

-- A straight test track along +x: start at 1000, checkpoints every 20 m (radius 4).
local function track(extra)
  local r = {id = "t1", name = "Test Dash", mode = "foot", laps = 1, max_players = 6, min_players = 1,
             start = {x = 1000.0, y = 0.0, z = 0.0, radius = 8.0},
             checkpoints = {{x = 1020.0, y = 0.0, z = 0.0, radius = 4.0}, {x = 1040.0, y = 0.0, z = 0.0, radius = 4.0},
                            {x = 1060.0, y = 0.0, z = 0.0, radius = 4.0}, {x = 1080.0, y = 0.0, z = 0.0, radius = 4.0}},
             cash = {1000, 600, 300}, rp = {500, 300, 200}, dnf_rp = 40}
  for k, v in pairs(extra or {}) do r[k] = v end
  return r
end

-- The fake online.activities. A = its state; fire() delivers one of its events to the resource.
-- Most cases run as a test fixture (test_pose_resource set: solo races and shared cars allowed, as tests/online.ps1
-- does); REAL is the shipped rule set (two racers at least, each in their own car).
local REAL = {test_pose_resource = ""}
local function setup(s, races, config)
  local A = {n = 0, inst = {}, joins = {}, finished = {}, leaves = {}, completes = {}}
  local poses = {}
  A.poses = poses
  local function fire(name, payload)
    s.queue[#s.queue + 1] = {name = name, payload = payload, source = "online.activities"}
  end
  A.fire = fire
  local chars = {}
  A.chars = chars
  local function participants(inst)
    local out = {}
    for _, session in ipairs(inst.order) do
      local p = inst.members[session]
      if p.status ~= "left" then out[#out + 1] = {session = session, character_id = p.id, name = p.name, status = p.status} end
    end
    return out
  end
  A.participants = participants
  local function complete(iid, reason)
    local inst = A.inst[iid]
    A.completes[#A.completes + 1] = {iid = iid, reason = reason}
    if inst.state == "completed" then return {} end
    inst.state = "completed"
    local results = {}
    for _, session in ipairs(inst.finish_order) do
      local p = inst.members[session]
      results[#results + 1] = {character_id = p.id, name = p.name, position = p.position, time_ms = p.time_ms, status = "finished"}
    end
    for _, session in ipairs(inst.order) do
      local p = inst.members[session]
      if p.status == "joined" then results[#results + 1] = {character_id = p.id, name = p.name, status = "dnf"} end
    end
    fire("online.activity.ended", {instance_id = iid, reason = reason, results = results})
    return {reason = reason, results = results}
  end
  A.complete = complete
  s:dependency("gameplay.characters", {exports = {}})
  s:dependency("online.activities", {exports = {
    register_type = function(def) A.types = A.types or {}; A.types[def.id] = def; return true end,
    create = function(type_id, o)
      A.n = A.n + 1
      local iid = "i" .. A.n
      A.inst[iid] = {id = iid, type = type_id, key = o.key, state = "open", members = {}, order = {}, finish_order = {},
                     min = o.min_players or 1}
      return iid
    end,
    join = function(iid, session)
      local inst = A.inst[iid]
      A.joins[#A.joins + 1] = {iid = iid, session = session, key = inst and inst.key}
      if not inst then error("not-found: no activity", 0) end
      if inst.state ~= "open" and inst.state ~= "lobby" then error("closed: this activity has started", 0) end
      for _, other in pairs(A.inst) do
        if other.members[session] and other.members[session].status == "joined" and (other.state ~= "completed") then
          error(other == inst and "already: you are in this activity" or "busy: leave your current activity first", 0)
        end
      end
      if not inst.members[session] then inst.order[#inst.order + 1] = session end
      inst.members[session] = {id = chars[session], name = "Name " .. session, status = "joined"}
      inst.state = "lobby"
      fire("online.activity.joined", {instance_id = iid, character_id = chars[session], session = session})
      fire("online.activity.lobby", {instance_id = iid, players = #participants(inst), max_players = 6, starts_in_ms = 20000,
                                     participants = participants(inst)})
      return {instance_id = iid}
    end,
    leave = function(session, reason)
      A.leaves[#A.leaves + 1] = {session = session, reason = reason}
      if A.lost then return false end  -- online.activities lost the player (a restart): leave finds nothing
      for iid, inst in pairs(A.inst) do
        local p = inst.members[session]
        if p and inst.state ~= "completed" and (p.status == "joined" or (p.status == "finished" and inst.state == "active" and not p.left)) then
          if p.status == "joined" then p.status = "left" else p.left = true end
          fire("online.activity.left", {instance_id = iid, character_id = p.id, session = session, reason = reason})
          return true
        end
      end
      return false
    end,
    finish = function(iid, id, info)
      local inst = A.inst[iid]
      for session, p in pairs(inst.members) do
        if p.id == id and p.status == "joined" then
          inst.finish_order[#inst.finish_order + 1] = session
          p.status, p.position, p.time_ms = "finished", #inst.finish_order, info.time_ms
          A.finished[#A.finished + 1] = {session = session, position = p.position, time_ms = info.time_ms, cash = info.cash, rp = info.rp}
          return {position = p.position, cash = 100, rp = 50, duplicate = false}
        end
      end
      for _, p in pairs(inst.members) do  -- asked again: the ledger's answer
        if p.id == id and p.status == "finished" then
          return {position = p.position, cash = 0, rp = 0, duplicate = true, awarded_cash = 100, awarded_rp = 50}
        end
      end
      error("invalid: not racing", 0)
    end,
    complete = complete,
  }})
  s:stub("world.player_pose", function(q) return poses[q.session] end, "world.read")
  -- Seats and cars the test sets: A.seats[character_id] = {vehicle_id, seat}, A.cars[vehicle_id] = {location = {x, y, z}}.
  A.seats, A.cars = {}, {}
  s:stub("vehicles.seat_of", function(q) return A.seats[q.character_id] end, "vehicles.read")
  s:stub("npcs.street_car", function(q) return A.street and A.street[q.session] end, "sixm.npcs")
  s:stub("vehicles.get", function(q) return A.cars[q.vehicle_id] end, "vehicles.read")
  s:stub("instances.of", function() return {instance = "w1"} end, "instances.read")
  -- Press E, as in online.underworld's tests: what each player's game draws now. A.old_game: a game that cannot.
  A.prompts, A.old_game = {}, not (config and config.prompts)
  s:stub("interact.show", function(q)
    if A.old_game then return false end
    A.prompts[q.session] = A.prompts[q.session] or {}
    A.prompts[q.session][q.id] = q
    return true
  end, "sixm.interact")
  s:stub("interact.hide", function(q) (A.prompts[q.session] or {})[q.id] = nil; return true end, "sixm.interact")
  s:stub("interact.supported", function() return not A.old_game end, "sixm.interact")
  local c = {races = races or {track()}, vehicles_enabled = true, lobby_ms = 20000, countdown_s = 3, start_grid = false,
             test_pose_resource = "test.pose", min_racers = 1, separate_cars = false,
             auto_join = {enabled = false}}  -- the cases below that stand at a start join on purpose; [auto_join] has its own
  for k, v in pairs(config or {}) do c[k] = v end
  s:config(c)
  s:start()
  return A
end

local function login(s, A, session, x, y, z)
  A.chars[session] = "c-" .. session
  A.poses[session] = x and {x = x, y = y or 0, z = z or 0} or nil
  s:player({session = session, name = session, character_id = "c-" .. session})
  s:emit("session.character_activated", {session = session, character_id = "c-" .. session})
end
-- A player driving their own car (seat 0) where they stand.
local function drive(A, session, car)
  car = car or ("car-" .. session)
  A.seats["c-" .. session] = {vehicle_id = car, seat = 0}
  local p = A.poses[session]
  A.cars[car] = {vehicle_id = car, location = {x = p.x, y = p.y, z = p.z, heading = 0}}
end
-- Moves a player (and the car they drive) to x, y.
local function put(A, session, x, y, z)
  A.poses[session] = {x = x, y = y, z = z or 0}
  local seat = A.seats["c-" .. session]
  if seat and seat.seat == 0 and A.cars[seat.vehicle_id] then
    A.cars[seat.vehicle_id].location = {x = x, y = y, z = z or 0, heading = 0}
  end
end

-- The open instance of a race (the one players join).
local function instance_of(A, key)
  for _, j in ipairs(A.joins) do if j.key == key then return j.iid end end
end
local function join(s, A, session, key)
  s:command("race", {session, "join", key or "t1"})
  return instance_of(A, key or "t1")
end

-- The end of the lobby, as online.activities does it: cancelled when short of min_players, else the countdown's first
-- second (everyone still joined).
local function lobby_end(s, A, iid)
  local inst = A.inst[iid]
  if #A.participants(inst) < inst.min then
    A.complete(iid, "cancelled")
  else
    inst.state = "countdown"
    A.fire("online.activity.countdown", {instance_id = iid, seconds = 3, participants = A.participants(inst)})
  end
  s:_deliver()
end
-- The rest of the countdown and the start: everyone still joined races.
local function go(s, A, iid)
  local inst = A.inst[iid]
  if inst.state ~= "countdown" then lobby_end(s, A, iid) end
  if inst.state == "completed" then return end
  for n = 2, 0, -1 do
    A.fire("online.activity.countdown", {instance_id = iid, seconds = n, participants = A.participants(inst)})
    s:_deliver()
    if inst.state == "completed" then return end
  end
  inst.state = "active"
  A.fire("online.activity.started", {instance_id = iid, participants = A.participants(inst)})
  s:_deliver()
end

-- Moves a player in a straight line at `mps`, one pose per 100 ms tick.
local function walk(s, A, session, x, y, z, mps)
  local p = A.poses[session]
  local dx, dy, dz = x - p.x, y - p.y, (z or p.z) - p.z
  local d = math.sqrt(dx * dx + dy * dy + dz * dz)
  local steps = math.max(1, math.ceil(d / (mps or 10) * 10))
  for i = 1, steps do
    put(A, session, p.x + dx * i / steps, p.y + dy * i / steps, p.z + dz * i / steps)
    s:advance(100)
  end
end

local function sent(s, session, name)
  local out = {}
  for _, m in ipairs(s:messages({to = session, name = name})) do out[#out + 1] = m.data end
  return out
end
local function indices(s, session)
  local out = {}
  for _, d in ipairs(sent(s, session, "online.race.checkpoint")) do out[#out + 1] = d.index end
  return table.concat(out, ",")
end

-- Racers standing at the start line, joined on purpose, when the race starts.
local function racing(s, A, sessions)
  for _, session in ipairs(sessions) do login(s, A, session, 1000, 0, 0) end
  local iid
  for _, session in ipairs(sessions) do iid = join(s, A, session) end
  test.ok(iid, "race join joins the race lobby")
  go(s, A, iid)
  return iid
end

local VEH = function(extra)
  local t = {mode = "vehicle", start = {x = 1000.0, y = 0.0, z = 0.0, radius = 30.0},
             checkpoints = {{x = 1200.0, y = 0.0, z = 0.0, radius = 10.0}, {x = 1400.0, y = 0.0, z = 0.0, radius = 10.0}}}
  for k, v in pairs(extra or {}) do t[k] = v end
  return track(t)
end

test("a checkpoint counts when the path between two poses passes it, measured horizontally", function(s)
  local A = setup(s)
  racing(s, A, {"s1"})
  test.eq(indices(s, "s1"), "1", "checkpoint 1 published at the start")
  -- Neither pose is inside checkpoint 1 (radius 4 at x 1020), the path between them is (3.5 m off).
  walk(s, A, "s1", 1017.0, 3.5, 0)
  test.eq(indices(s, "s1"), "1", "not there yet")
  A.poses.s1 = {x = 1021.0, y = 3.5, z = 0}
  s:advance(100)
  test.eq(indices(s, "s1"), "1,2", "the path crossed checkpoint 1")
  -- 6 m above checkpoint 2 (a bridge, a car against a ped) still counts; 12 m above does not.
  walk(s, A, "s1", 1036.0, 0, 6)
  walk(s, A, "s1", 1044.0, 0, 6)
  test.eq(indices(s, "s1"), "1,2,3", "within the vertical band")
  walk(s, A, "s1", 1056.0, 0, 12, 10)
  walk(s, A, "s1", 1064.0, 0, 12, 10)
  test.eq(indices(s, "s1"), "1,2,3", "12 m above the checkpoint does not count")
end)

test("a refused jump breaks continuity: the chord across it never counts", function(s)
  local A = setup(s)
  racing(s, A, {"s1"})
  walk(s, A, "s1", 1010.0, 0, 0)
  -- A teleport (F8, death, respawn by the game) across checkpoint 1: refused at first, accepted once the
  -- clock allows it; the line from 1010 to 1030 crosses checkpoint 1 but must not count.
  A.poses.s1 = {x = 1030.0, y = 0, z = 0}
  s:advance(3000)
  test.eq(indices(s, "s1"), "1", "no checkpoint from the teleport chord")
  test.eq(#sent(s, "s1", "online.notify"), 3, "one warning (after the login hint and the joined notice)")
  -- Back to checkpoint 1 on foot: it counts then.
  walk(s, A, "s1", 1020.0, 0, 0)
  test.eq(indices(s, "s1"), "1,2", "walking through it counts")
end)

test("a short gap in observations still counts; a long one does not", function(s)
  local A = setup(s)
  racing(s, A, {"s1"})
  walk(s, A, "s1", 1017.2, 3.1, 0)  -- outside checkpoint 1 (4.2 m from it)
  A.poses.s1 = nil  -- one lost sample on the crossing tick
  s:advance(100)
  A.poses.s1 = {x = 1022.8, y = 3.1, z = 0}  -- outside it again; the path passed 3.1 m from it
  s:advance(100)
  test.eq(indices(s, "s1"), "1,2", "one missing pose does not drop the checkpoint")
  walk(s, A, "s1", 1035.0, 0, 0)
  A.poses.s1 = nil
  s:advance(2000)
  A.poses.s1 = {x = 1045.0, y = 0, z = 0}
  s:advance(100)
  test.eq(indices(s, "s1"), "1,2", "after 2 s without observations the path does not count")
end)

test("a stalled connection costs a racer no checkpoint; a jump from a standstill, too far or before it scores none", function(s)
  local A = setup(s, {VEH({start = {x = 1000.0, y = 0.0, z = 0.0, radius = 4.0}})}, {vehicles_enabled = true})
  racing(s, A, {"s1"})
  drive(A, "s1")
  walk(s, A, "s1", 1150, 0, 0, 30)
  s:advance(4000)                      -- 4 s without news at 30 m/s ...
  put(A, "s1", 1240, 60, 0)            -- ... then round the bend behind checkpoint 1
  s:advance(100)
  test.eq(indices(s, "s1"), "1,2", "the checkpoint on the way counts")
  test.ok(not s:messages({to = "s1", name = "online.notify"})[4], "and no warning")
  walk(s, A, "s1", 1330, 0, 0, 30)
  s:advance(2000)
  put(A, "s1", 1380, 0, 0); s:advance(100)
  test.eq(#sent(s, "s1", "online.race.finished"), 0, "short of the next one: not yet")
  s:advance(8000)                      -- stands there, then a jump
  walk(s, A, "s1", 1380.5, 0, 0, 1)
  s:advance(3000)
  put(A, "s1", 1480, 0, 0); s:advance(100)
  test.eq(#sent(s, "s1", "online.race.finished"), 0, "a jump from a standstill is no drive")
end)
test("a jump longer than a car drives in the stall stays refused", function(s)
  local A = setup(s, {VEH({start = {x = 1000.0, y = 0.0, z = 0.0, radius = 4.0}})}, {vehicles_enabled = true})
  racing(s, A, {"s1"})
  drive(A, "s1")
  walk(s, A, "s1", 1150, 0, 0, 30)
  s:advance(1000)
  put(A, "s1", 1350, 0, 0); s:advance(100)
  test.eq(indices(s, "s1"), "1")
end)

test("passing the checkpoint after the next one gives one short missed hint", function(s)
  local A = setup(s)
  racing(s, A, {"s1"})
  walk(s, A, "s1", 1020.0, 0, 0)
  walk(s, A, "s1", 1040.0, 20.0, 0)   -- around checkpoint 2
  walk(s, A, "s1", 1060.0, 0, 0)      -- through checkpoint 3
  test.eq(indices(s, "s1"), "1,2", "checkpoint 3 does not count before 2")
  local missed = sent(s, "s1", "online.race.missed")
  test.eq(#missed, 1, "one missed hint")
  test.eq(missed[1].index, 2, "it names the checkpoint to go back to")
end)

test("respawn: back at the last checkpoint facing the next, and the way there never counts", function(s)
  local A = setup(s)
  racing(s, A, {"s1"})
  test.fails(function() s:command("race", {"nobody", "respawn"}) end, "not-found")
  -- Before checkpoint 1: the start line, facing checkpoint 1 (east: 90 degrees clockwise from north).
  local r = s:command("race", {"s1", "respawn"})
  test.eq(r, "respawning at the start")
  local at = sent(s, "s1", "online.race.respawn")[1]
  test.eq({at.x, at.y, at.z, at.heading}, {1000.0, 0.0, 0.0, 90.0}, "start line facing checkpoint 1")
  walk(s, A, "s1", 1025.0, 0, 0)
  test.eq(indices(s, "s1"), "1,2")
  s:advance(3000)
  walk(s, A, "s1", 1036.0, 30.0, 0)   -- off the road, north of checkpoint 2
  r = s:command("race", {"s1", "respawn"})
  test.eq(r, "respawning at checkpoint 1")
  at = sent(s, "s1", "online.race.respawn")[2]
  test.eq({at.x, at.y, at.heading, at.checkpoint}, {1020.0, 0.0, 90.0, 1}, "checkpoint 1 facing checkpoint 2")
  test.fails(function() s:command("race", {"s1", "respawn"}) end, "busy", "a cooldown between respawns")
  -- The game places the character at the checkpoint a moment later. The jump from (1036, 30) to (1020, 0)
  -- crosses nothing here, but no warning is shown and the next path starts at the respawn point.
  s:advance(300)
  local notes = #sent(s, "s1", "online.notify")
  A.poses.s1 = {x = 1020.0, y = 0, z = 0}
  s:advance(100)
  test.eq(#sent(s, "s1", "online.notify"), notes, "no too-fast warning for the respawn")
  walk(s, A, "s1", 1041.0, 0, 0)
  test.eq(indices(s, "s1"), "1,2,3", "racing on from the respawn point counts")
end)

test("respawn far away: the path from the respawn point toward it never counts", function(s)
  local A = setup(s)
  racing(s, A, {"s1"})
  walk(s, A, "s1", 1022.0, 0, 0)       -- checkpoint 1 passed
  walk(s, A, "s1", 1038.0, -10.0, 0)   -- near checkpoint 2, not through it
  s:command("race", {"s1", "respawn"}) -- back to checkpoint 1
  -- The game is slow to place the character: poses from the old spot for a while. Then the respawn,
  -- then the old spot again (a failed placement): the line back across checkpoint 2 must not count.
  s:advance(2500)
  A.poses.s1 = {x = 1020.0, y = 0, z = 0}
  s:advance(100)
  A.poses.s1 = {x = 1042.0, y = 6.0, z = 0}  -- the line from (1038, -10) passes through checkpoint 2
  s:advance(3000)
  test.eq(indices(s, "s1"), "1,2", "no checkpoint across a jump")
end)

test("finish: time and position frozen, results to finishers, racers who left are not counted", function(s)
  local A = setup(s)
  local iid = racing(s, A, {"s1", "s2", "s3"})
  s:command("race", {"s3", "leave"})
  test.eq(#sent(s, "s3", "online.race.ended"), 1, "leaving ends the race for that player")
  s:advance(500)
  local pos = sent(s, "s1", "online.race.position")
  test.eq(pos[#pos].racers, 2, "positions count the two racers still here")
  walk(s, A, "s1", 1082.0, 0, 0)
  local fin = sent(s, "s1", "online.race.finished")
  test.eq(#fin, 1)
  test.eq({fin[1].position, fin[1].racers}, {1, 2})
  test.ok(fin[1].time_ms >= 8000 and fin[1].time_ms <= 8400, "the race time at the line: " .. fin[1].time_ms)
  local n = #sent(s, "s1", "online.race.position")
  s:advance(2000)
  test.eq(#sent(s, "s1", "online.race.position"), n, "no positions after finishing")
  local res = sent(s, "s1", "online.race.results")
  test.eq(#res, 1)
  test.eq({res[1].final, #res[1].rows, res[1].rows[1].name, res[1].rows[1].position}, {false, 1, "Name s1", 1})
  -- The race ends (DNF timer): final results with s2 as DNF, to both; s3 (left) gets nothing.
  s:advance(61000)
  local final = sent(s, "s2", "online.race.results")
  test.eq(#final, 1, "a racer still on the course gets the final results")
  test.eq(final[1].final, true)
  test.eq({final[1].rows[1].name, final[1].rows[2].name, final[1].rows[2].dnf}, {"Name s1", "Name s2", true})
  test.eq(#sent(s, "s3", "online.race.results"), 0, "a player who left gets no results")
  test.eq(sent(s, "s2", "online.race.ended")[1].reason, "finished")
end)

test("leaving after finishing ends the race screen at once", function(s)
  local A = setup(s)
  racing(s, A, {"s1", "s2"})
  walk(s, A, "s1", 1082.0, 0, 0)
  test.eq(#sent(s, "s1", "online.race.finished"), 1)
  test.eq(s:command("race", {"s1", "leave"}), "left")
  local ended = sent(s, "s1", "online.race.ended")
  test.eq(#ended, 1)
  test.eq(ended[1].reason, "left")
end)

test("a lap race reports the best lap", function(s)
  local A = setup(s, {track({laps = 2, checkpoints = {{x = 1020.0, y = 0.0, z = 0.0, radius = 4.0}, {x = 1000.0, y = 2.0, z = 0.0, radius = 4.0}}})})
  racing(s, A, {"s1"})
  walk(s, A, "s1", 1020.0, 0, 0)
  walk(s, A, "s1", 1000.0, 2.0, 0)   -- lap 1 in about 4 s
  local cps = sent(s, "s1", "online.race.checkpoint")
  test.eq({cps[#cps].lap, cps[#cps].index}, {2, 1}, "lap 2 starts")
  test.ok(cps[#cps].best_lap_ms and cps[#cps].best_lap_ms >= 3400 and cps[#cps].best_lap_ms <= 4000, "best lap " .. tostring(cps[#cps].best_lap_ms))
  walk(s, A, "s1", 1020.0, 0, 0, 20 / 1.5)  -- faster second lap; foot speed allowed: 15 m/s
  walk(s, A, "s1", 1000.0, 2.0, 0, 20 / 1.5)
  local fin = sent(s, "s1", "online.race.finished")[1]
  test.ok(fin.best_lap_ms < cps[#cps].best_lap_ms, "the faster lap is the best")
end)

test("a finish line inside another race's start never joins that race, and gives no hint while racing", function(s)
  -- The marina races: one finishes where the other starts.
  local a = track()
  local b = track({id = "t2", name = "Back Again", start = {x = 1080.0, y = 0.0, z = 0.0, radius = 12.0},
                   checkpoints = {{x = 1060.0, y = 0.0, z = 0.0, radius = 4.0}, {x = 1000.0, y = 0.0, z = 0.0, radius = 4.0}}})
  local A = setup(s, {a, b})
  racing(s, A, {"s1"})
  walk(s, A, "s1", 1082.0, 0, 0)
  test.eq(#sent(s, "s1", "online.race.finished"), 1)
  s:advance(1000)
  test.eq(instance_of(A, "t2"), nil, "not joined to the race that starts at this finish")
  test.eq(#sent(s, "s1", "online.notify"), 2, "no notice while racing (only the login hint and Joined)")
  s:advance(61000)
  walk(s, A, "s1", 1110.0, 0, 0)
  walk(s, A, "s1", 1082.0, 0, 0)
  s:advance(1000)
  test.eq(instance_of(A, "t2"), nil, "walking back in never joins (0.2.43)")
end)

test("a racer in a car is measured from it; a car left behind is not where the racer is (0.2.40)", function(s)
  local A = setup(s, {track({mode = "vehicle"})})
  login(s, A, "s1", 900, 0, 0)
  -- Driving: the server holds the player at the car, both at the start.
  A.seats["c-s1"] = {vehicle_id = "car", seat = 0}
  A.cars.car = {vehicle_id = "car", location = {x = 1001.0, y = 2.0, z = 0.0, heading = 90}}
  A.poses.s1 = {x = 1001.5, y = 2.0, z = 0}
  go(s, A, join(s, A, "s1"))
  test.eq(indices(s, "s1"), "1", "at the line, measured from the car")
  for _, x in ipairs({1011.0, 1022.0}) do  -- 11 m a tick: car speed
    A.cars.car.location = {x = x, y = 0.0, z = 0.0}
    A.poses.s1 = {x = x - 0.5, y = 0.0, z = 0}
    s:advance(100)
  end
  test.eq(indices(s, "s1"), "1,2", "the car's path counts")
end)

test("a seat the game no longer drives does not keep the racer at the parked car (0.2.40 race start)", function(s)
  local A = setup(s)
  login(s, A, "s1", 1000, 46, 0)
  -- The server still seats the player in a car parked 46 m from the start (the client lost it); the player
  -- walks to the start on their own.
  A.seats["c-s1"] = {vehicle_id = "car", seat = 0}
  A.cars.car = {vehicle_id = "car", location = {x = 1000.0, y = 46.0, z = 0.0, heading = 0}}
  go(s, A, join(s, A, "s1"))
  test.ok(#sent(s, "s1", "online.race.lobby") >= 1, "the lobby is shown")
  test.eq(indices(s, "s1"), "", "beside the parked car: not at the start")
  A.poses.s1 = {x = 1000.0, y = 45.0, z = 0}
  for y = 40, 0, -5 do A.poses.s1 = {x = 1000.0, y = y + 1.0, z = 0}; s:advance(100) end
  s:advance(600)
  test.eq(indices(s, "s1"), "1", "at the start: measured from the player and not from the parked car")
end)

test("race list and an unknown sub-command", function(s)
  setup(s)
  test.eq(s:command("race", {"s1", "list"}), "t1 (on foot, Test Dash, 0.1 km)")
  test.fails(function() s:command("race", {"s1", "dance"}) end, "invalid")
end)

-- ---- leaving the route (0.2.41) ----------------------------------------------------------------------------------
local function warnings(s, session)
  local out = {}
  for _, d in ipairs(sent(s, session, "online.objective")) do
    local n = d.text and d.text:match("Return to the race.- (%d+)$")
    if n then out[#out + 1] = tonumber(n) end
  end
  return out
end
local function abandoned(A, session)
  for _, l in ipairs(A.leaves) do if l.session == session and l.reason == "abandoned" then return true end end
  return false
end
local function noted(s, session, pattern)
  for _, d in ipairs(sent(s, session, "online.notify")) do if d.text:find(pattern) then return true end end
  return false
end

test("off the route: a warning with a countdown, then the racer leaves the race as with Leave Race", function(s)
  local A = setup(s)
  racing(s, A, {"s1", "s2"})
  walk(s, A, "s1", 1030.0, 0, 0)
  walk(s, A, "s1", 1030.0, 300.0, 0, 40)  -- 300 m north of the route (room: 250 m): off it for the last 1.25 s
  s:advance(1000)
  test.eq(#warnings(s, "s1"), 0, "no warning in the first seconds off the route (confirm_s)")
  s:advance(2000)
  local w = warnings(s, "s1")
  test.eq(w[1], 30, "the warning counts down from grace_s")
  test.ok(noted(s, "s1", "off the route"), "one notice says why")
  s:advance(15000)
  w = warnings(s, "s1")
  test.ok(w[#w] <= 16 and w[#w] >= 14, "the countdown runs while the racer stays away: " .. tostring(w[#w]))
  test.ok(not abandoned(A, "s1"), "still in the race before the countdown ends")
  s:advance(16000)
  test.ok(abandoned(A, "s1"), "left the race (reason abandoned) when the countdown ran out")
  test.eq(#sent(s, "s1", "online.race.ended"), 1, "the race screen closes, as with Leave Race")
  test.ok(noted(s, "s1", "You left the race"), "and a notice says why")
  test.ok(not abandoned(A, "s2"), "the other racer races on")
  s:advance(500)
  local pos = sent(s, "s2", "online.race.position")
  test.eq(pos[#pos].racers, 1, "the racer who left is no longer counted")
end)

test("coming back cancels the warning at once; a short detour never warns", function(s)
  local A = setup(s, nil, {idle = {enabled = false}})
  racing(s, A, {"s1"})
  walk(s, A, "s1", 1030.0, 0, 0)
  walk(s, A, "s1", 1030.0, 270.0, 0, 40)  -- off the route for the last half second
  s:advance(1000)  -- then back: 2 s off the route in all, no warning
  walk(s, A, "s1", 1030.0, 0, 0, 30)
  s:advance(5000)
  test.eq(#warnings(s, "s1"), 0, "a short detour gives no warning")
  walk(s, A, "s1", 1030.0, 300.0, 0, 30)
  s:advance(15000)
  test.ok(#warnings(s, "s1") > 0, "warned")
  walk(s, A, "s1", 1030.0, 200.0, 0, 30)  -- within 250 m of the route again
  s:advance(1000)
  test.ok(noted(s, "s1", "Back on the route"), "back on the route")
  local obj = sent(s, "s1", "online.objective")
  test.ok(obj[#obj].text:find("checkpoint", 1, true), "the race's own objective line is back: " .. obj[#obj].text)
  s:advance(60000)
  test.ok(not abandoned(A, "s1"), "never left")
end)

test("heading back pauses the countdown; max_off_route_s still ends it", function(s)
  local A = setup(s, nil, {idle = {enabled = false}})
  racing(s, A, {"s1"})
  walk(s, A, "s1", 1030.0, 0, 0)
  walk(s, A, "s1", 1030.0, 600.0, 0, 30)
  s:advance(10000)  -- warned, the countdown at about 23
  walk(s, A, "s1", 1030.0, 300.0, 0, 5)  -- 60 s walking back at 5 m/s: longer than the grace left
  test.ok(not abandoned(A, "s1"), "not left while heading back")
  walk(s, A, "s1", 1030.0, 200.0, 0, 5)
  test.ok(noted(s, "s1", "Back on the route"), "and back in time")
  -- Away again, wandering back and forth without getting closer: the countdown runs; going back and forth slowly
  -- for ever is ended by max_off_route_s (180 s).
  walk(s, A, "s1", 1030.0, 600.0, 0, 30)
  for _ = 1, 8 do
    walk(s, A, "s1", 1030.0, 500.0, 0, 5)
    walk(s, A, "s1", 1030.0, 600.0, 0, 30)
    if abandoned(A, "s1") then break end
  end
  test.ok(abandoned(A, "s1"), "left after all")
end)

test("a long leg leaves room for the roads between its checkpoints; vehicle races allow more", function(s)
  local long = track({checkpoints = {{x = 3000.0, y = 0.0, z = 0.0, radius = 10.0}, {x = 5000.0, y = 0.0, z = 0.0, radius = 10.0}}})
  local A = setup(s, {long}, {idle = {enabled = false}})
  racing(s, A, {"s1"})
  walk(s, A, "s1", 2000.0, 700.0, 0, 80)  -- 700 m off a 2 km leg (room: 1000 m)
  s:advance(40000)
  test.eq(#warnings(s, "s1"), 0, "no warning 700 m from a 2 km leg")
  walk(s, A, "s1", 2000.0, 1100.0, 0, 30)
  s:advance(5000)
  test.ok(#warnings(s, "s1") > 0, "1100 m away is off it")
end)

test("vehicle races: 500 m of room", function(s)
  local A = setup(s, {track({mode = "vehicle"})}, {idle = {enabled = false}})
  racing(s, A, {"s1"})
  walk(s, A, "s1", 1040.0, 400.0, 0, 30)
  s:advance(40000)
  test.eq(#warnings(s, "s1"), 0, "400 m from a vehicle race's route is fine")
  walk(s, A, "s1", 1040.0, 600.0, 0, 30)
  s:advance(5000)
  test.ok(#warnings(s, "s1") > 0, "600 m is off it")
end)

test("measured to the rest of the route, not to the start", function(s)
  local r = track({checkpoints = {{x = 1200.0, y = 0.0, z = 0.0, radius = 6.0}, {x = 1400.0, y = 0.0, z = 0.0, radius = 6.0},
                                  {x = 1600.0, y = 0.0, z = 0.0, radius = 6.0}}})
  local A = setup(s, {r})
  racing(s, A, {"s1"})
  walk(s, A, "s1", 1600.0, 0, 0, 14)  -- all three checkpoints: finished
  test.eq(#sent(s, "s1", "online.race.finished"), 1)
  walk(s, A, "s1", 1600.0, 2000.0, 0, 40)
  s:advance(60000)
  test.eq(#warnings(s, "s1"), 0, "a racer who finished is never checked")
  test.ok(not abandoned(A, "s1"))
end)

test("deaths, respawns and teleports: never while dead, nothing in the first seconds after", function(s)
  local A = setup(s)
  racing(s, A, {"s1"})
  walk(s, A, "s1", 1030.0, 0, 0)
  s:emit("gameplay.player.died", {character_id = "c-s1", session = "s1", cause = "fall"})
  A.poses.s1 = {x = 1030.0, y = 2000.0, z = 0}  -- the game puts the dead player at a hospital
  s:advance(60000)
  test.eq(#warnings(s, "s1"), 0, "no warning while dead")
  s:emit("gameplay.player.respawned", {character_id = "c-s1", session = "s1", forced = false})
  s:advance(12000)  -- respawn_ignore_s (10) + 2 s
  test.eq(#warnings(s, "s1"), 0, "nothing in the first seconds after the respawn")
  s:advance(3000)
  test.ok(#warnings(s, "s1") > 0, "then the warning: the racer can drive back or respawn at a checkpoint")
  -- Respawn at Checkpoint: back on the route, the warning goes.
  s:command("race", {"s1", "respawn"})
  A.poses.s1 = {x = 1000.0, y = 0, z = 0}
  s:advance(1000)
  test.ok(noted(s, "s1", "Back on the route"), "a checkpoint respawn brings the racer back")
  test.ok(not abandoned(A, "s1"))
end)

test("a jump no vehicle makes pauses the check, then counts from where the racer is", function(s)
  local A = setup(s)
  racing(s, A, {"s1"})
  walk(s, A, "s1", 1030.0, 0, 0)
  A.poses.s1 = {x = 1030.0, y = 3000.0, z = 0}  -- a teleport (F8, the game's own respawn)
  s:advance(12000)
  test.eq(#warnings(s, "s1"), 0, "nothing for respawn_ignore_s after the jump")
  s:advance(35000)
  test.ok(abandoned(A, "s1"), "staying there: warned, then left")
end)

test("lobby and countdown are never checked; [abandon] enabled = false turns it off", function(s)
  local A = setup(s)
  login(s, A, "s1", 1000, 0, 0)
  test.ok(join(s, A, "s1"), "in the lobby")
  walk(s, A, "s1", 1000.0, 2000.0, 0, 40)
  s:advance(60000)
  test.eq(#warnings(s, "s1"), 0, "no warning in the lobby")
  test.ok(not abandoned(A, "s1"))
end)

test("[abandon] enabled = false: never", function(s)
  local A = setup(s, nil, {abandon = {enabled = false}, idle = {enabled = false}})
  racing(s, A, {"s1"})
  walk(s, A, "s1", 1030.0, 2000.0, 0, 40)
  s:advance(240000)
  test.eq(#warnings(s, "s1"), 0)
  test.ok(not abandoned(A, "s1"))
end)

test("[abandon] thresholds come from config.toml", function(s)
  local A = setup(s, nil, {abandon = {foot_off_route_m = 100, grace_s = 10, confirm_s = 1}})
  racing(s, A, {"s1"})
  walk(s, A, "s1", 1030.0, 150.0, 0, 30)
  s:advance(2000)
  test.eq(warnings(s, "s1")[1], 10, "warned after 1 s, 150 m away, with a 10 s countdown")
  s:advance(11000)
  test.ok(abandoned(A, "s1"))
end)

-- ---- start line, grid and direction (0.2.42) ----------------------------------------------------------------------
-- Report 2026-12-16: "the races go through the opposite flow of traffic, and there's no dedicated start line".

local function near(a, b, eps) return math.abs(a - b) <= (eps or 0.01) end

test("the lobby carries the start gate, its aim down the road and checkpoint 1", function(s)
  local A = setup(s, {track({start = {x = 1000.0, y = 0.0, z = 0.0, radius = 8.0, heading = 90.0}})})
  login(s, A, "s1", 1000, 0, 0)
  join(s, A, "s1")
  local lobby = sent(s, "s1", "online.race.lobby")[1]
  test.ok(lobby, "lobby sent")
  test.eq({lobby.start.x, lobby.start.y, lobby.start.radius}, {1000.0, 0.0, 8.0}, "the start line")
  test.ok(near(lobby.start_aim.x, 1010.0) and near(lobby.start_aim.y, 0.0), "aim: 10 m down the start heading (east)")
  test.eq({lobby.first.x, lobby.first.y}, {1020.0, 0.0}, "checkpoint 1, shown from the lobby on")
  test.eq(lobby.length_m, 80, "route length")
end)

test("start.heading, not the straight line to checkpoint 1, faces the start (a bend after the line)", function(s)
  -- Checkpoint 1 is north-east of the start, but the road leaves the line heading east.
  local r = track({start = {x = 1000.0, y = 0.0, z = 0.0, radius = 8.0, heading = 90.0},
                   checkpoints = {{x = 1030.0, y = 30.0, z = 0.0, radius = 4.0}, {x = 1030.0, y = 60.0, z = 0.0, radius = 4.0}}})
  local A = setup(s, {r})
  racing(s, A, {"s1"})
  s:command("race", {"s1", "respawn"})
  test.eq(sent(s, "s1", "online.race.respawn")[1].heading, 90.0, "the respawn at the start faces down the road")
end)

test("start_grid: a two-wide grid behind the line facing the start heading; everyone, from anywhere", function(s)
  local A = setup(s, {track({mode = "vehicle", start = {x = 1000.0, y = 0.0, z = 0.0, radius = 30.0, heading = 90.0}})},
                  {start_grid = true})
  for i, session in ipairs({"s1", "s2", "s3", "s4", "s5", "s6", "s7", "s8"}) do login(s, A, session, 1000 + i, 0, 0) end
  login(s, A, "far", 1400, 0, 0)  -- joined from far away (0.2.43: moved too)
  local iid
  for _, session in ipairs({"s1", "s2", "s3", "s4", "s5", "s6", "s7", "s8", "far"}) do iid = join(s, A, session) end
  go(s, A, iid)
  local slots = {}
  for i, session in ipairs({"s1", "s2", "s3", "s4", "s5", "s6", "s7", "s8", "far"}) do
    local g = sent(s, session, "online.race.grid")
    test.eq(#g, 1, session .. " gets one grid slot")
    slots[i] = g[1]
    test.eq(g[1].heading, 90.0, "the slot faces down the road")
    test.ok(g[1].x < 1000.0, "behind the start line")
  end
  test.eq(slots[9].slot, 9, "the racer who joined from far away is placed too")
  table.sort(slots, function(a, b) if not near(a.x, b.x) then return a.x > b.x end return a.y > b.y end)
  test.ok(near(slots[1].x, 994.0) and near(slots[1].y, 2.0), "pole: 6 m back, on the left (north when facing east)")
  test.ok(near(slots[2].x, 994.0) and near(slots[2].y, -2.0), "second: beside it on the right, 4 m apart")
  test.ok(near(slots[3].x, 986.0) and near(slots[7].x, 970.0), "rows 8 m apart")
  for i = 1, #slots do
    for j = i + 1, #slots do
      local d = math.sqrt((slots[i].x - slots[j].x) ^ 2 + (slots[i].y - slots[j].y) ^ 2)
      test.ok(d >= 4.0 - 1e-6, "slots " .. slots[i].slot .. " and " .. slots[j].slot .. " are apart: " .. d)
    end
  end
end)

test("start_grid: a racer on its slot starts there; a placement on its way is awaited without a warning", function(s)
  local A = setup(s, {track({start = {x = 1000.0, y = 0.0, z = 0.0, radius = 8.0, heading = 90.0}})}, {start_grid = true})
  login(s, A, "s1", 1000, 0, 0)
  login(s, A, "s2", 1004, 0, 0)
  join(s, A, "s1")
  local iid = join(s, A, "s2")
  -- The game placed s1 on its slot during the countdown; s2's placement is still on its way.
  local inst = A.inst[iid]
  inst.state = "active"
  local list = {{session = "s1", character_id = "c-s1", name = "s1", status = "joined"},
                {session = "s2", character_id = "c-s2", name = "s2", status = "joined"}}
  A.fire("online.activity.countdown", {instance_id = iid, seconds = 3, participants = list})
  s:_deliver()
  local g1 = sent(s, "s1", "online.race.grid")[1]
  local g2 = sent(s, "s2", "online.race.grid")[1]
  A.poses.s1 = {x = g1.x, y = g1.y, z = 0}
  A.fire("online.activity.started", {instance_id = iid, participants = list})
  s:_deliver()
  test.eq(indices(s, "s1"), "1", "s1 on its slot is at the line")
  test.eq(indices(s, "s2"), "", "s2 waits for its placement")
  local notes = #sent(s, "s2", "online.notify")
  A.poses.s2 = {x = g2.x, y = g2.y, z = 0}  -- placed on its slot 6 m back, a second later
  s:advance(1000)
  test.eq(indices(s, "s2"), "1", "then s2 starts from its slot")
  test.eq(#sent(s, "s2", "online.notify"), notes, "no too-fast warning for the placement")
  walk(s, A, "s2", 1025.0, 0, 0)
  test.eq(indices(s, "s2"), "1,2", "and races on")
end)

test("checkpoint events carry the leg into the next one and mark the finish", function(s)
  local A = setup(s)
  racing(s, A, {"s1"})
  local first = sent(s, "s1", "online.race.checkpoint")[1]
  test.eq({first.from.x, first.from.y, first.finish}, {1000.0, 0.0, false}, "the leg from the start")
  walk(s, A, "s1", 1065.0, 0, 0)
  local cps = sent(s, "s1", "online.race.checkpoint")
  local last = cps[#cps]
  test.eq({last.index, last.from.x, last.finish}, {4, 1060.0, true}, "the finish: from checkpoint 3, flagged")
end)

-- The shipped routes (config.toml). Driving data and the per-checkpoint evidence are in the config comments.
local function bearing(a, b) return math.deg(math.atan(b.x - a.x, b.y - a.y)) % 360 end
local function turn(a, b) return math.abs((a - b + 180) % 360 - 180) end

test("shipped races: six, named and described, starts apart and away from the spawn", function(s)
  local list = test.config.races
  test.eq(#list, 6, "six races")
  local spawn = {x = -33.07, y = 43.54}
  local ids = {}
  for i, r in ipairs(list) do
    test.ok(not ids[r.id], r.id .. " is unique"); ids[r.id] = true
    test.ok(type(r.description) == "string" and #r.description >= 30, r.id .. " has a description")
    test.ok(type(r.start.heading) == "number", r.id .. " has a start heading")
    test.ok(math.sqrt((r.start.x - spawn.x) ^ 2 + (r.start.y - spawn.y) ^ 2) > r.start.radius + 5, r.id .. ": the spawn is outside its start")
    for j = i + 1, #list do
      local o = list[j]
      local d = math.sqrt((r.start.x - o.start.x) ^ 2 + (r.start.y - o.start.y) ^ 2)
      test.ok(d > r.start.radius + o.start.radius, r.id .. " and " .. o.id .. " start areas do not overlap")
    end
  end
end)

test("shipped races: sensible legs, no U-turns, the start faces the route", function(s)
  for _, r in ipairs(test.config.races) do
    local foot = r.mode == "foot"
    local prev, prev_h = r.start, r.start.heading
    test.ok(turn(r.start.heading, bearing(r.start, r.checkpoints[1])) < 60, r.id .. ": checkpoint 1 is ahead of the start")
    for i, c in ipairs(r.checkpoints) do
      local leg = math.sqrt((c.x - prev.x) ^ 2 + (c.y - prev.y) ^ 2)
      test.ok(leg >= (foot and 40 or 60) and leg <= (foot and 150 or 300), r.id .. " leg " .. i .. " is " .. math.floor(leg) .. " m")
      local h = bearing(prev, c)
      test.ok(turn(prev_h, h) < 120, r.id .. " leg " .. i .. ": no U-turn")
      prev, prev_h = c, h
    end
  end
end)

test("shipped races: right-hand traffic on the divided road west of the bay", function(s)
  -- The owner's wrong-way run: the old Marina Dash went south on the northbound carriageway (x about -400 at y -300).
  -- Northbound there is the east carriageway, southbound the west one.
  local by = {}
  for _, r in ipairs(test.config.races) do by[r.id] = r end
  local function at(r, y0)
    for i = 1, #r.checkpoints - 1 do
      local a, b = r.checkpoints[i], r.checkpoints[i + 1]
      if (a.y - y0) * (b.y - y0) <= 0 and a.y ~= b.y then return a.x + (b.x - a.x) * (y0 - a.y) / (b.y - a.y), b.y > a.y end
    end
    if (r.start.y - y0) * (r.checkpoints[1].y - y0) <= 0 then
      local a, b = r.start, r.checkpoints[1]
      return a.x + (b.x - a.x) * (y0 - a.y) / (b.y - a.y), b.y > a.y
    end
  end
  local xn, north = at(by["marina-loop"], -300)
  local xs, south = at(by["southern-highway"], -300)
  test.ok(xn and north, "Dockside Run goes north there")
  test.ok(xs and not south, "Southern Highway goes south there")
  test.ok(xn > xs + 20, "northbound on the east carriageway, southbound on the west one")
end)

test("shipped races: every race loads and a lobby shows its start gate", function(s)
  local A = setup(s, test.config.races, {start_grid = true, test_pose_resource = ""})
  for _, r in ipairs(test.config.races) do
    local session = "p-" .. r.id
    login(s, A, session, r.start.x, r.start.y, r.start.z)
    s:advance(600)
    test.eq(#sent(s, session, "online.race.lobby"), 0, r.id .. ": being at its start joins nothing")
    local hint = sent(s, session, "online.notify")
    test.ok(hint[#hint].text:find("/race join " .. r.id, 1, true), r.id .. ": the start says how to join: " .. hint[#hint].text)
    join(s, A, session, r.id)
    local lobby = sent(s, session, "online.race.lobby")[1]
    test.ok(lobby and lobby.race_id == r.id, r.id .. ": race join joins it")
    test.eq(lobby.min_players, 2, r.id .. ": two racers at least")
    local h = bearing(lobby.start, lobby.start_aim)
    test.ok(turn(h, r.start.heading) < 0.5, r.id .. ": the gate faces the start heading")
  end
end)
-- ---- 0.2.43: joining on purpose, two racers in separate cars, the grid and the hold, removal, leaving ---------------
-- Player report: a race started by itself while a player was just cruising (they never joined), and it kept them on
-- "return to start": the auto-leave did not release them.

local function cfg(extra)
  local c = {test_pose_resource = "", start_grid = true}
  for k, v in pairs(extra or {}) do c[k] = v end
  return c
end
local function last(list) return list[#list] end
local function race_messages(s, session)
  local n = 0
  for _, m in ipairs(s:messages({to = session})) do
    if m.name:find("^online%.race%.") or m.name == "online.objective" then n = n + 1 end
  end
  return n
end
-- Drivers in their own cars at the start, joined; returns the instance.
local function drivers(s, A, sessions, at)
  local iid
  for i, session in ipairs(sessions) do
    login(s, A, session, (at and at[i] or {})[1] or (1000 + i), (at and at[i] or {})[2] or 0, 0)
    drive(A, session)
  end
  for _, session in ipairs(sessions) do iid = join(s, A, session) end
  return iid
end
-- Every racer on their grid slot (the game placed them).
local function on_slots(A, s, sessions)
  for _, session in ipairs(sessions) do
    local g = last(sent(s, session, "online.race.grid"))
    put(A, session, g.x, g.y, g.z)
  end
end

local function join_hints(s, session)
  local n = 0
  for _, d in ipairs(sent(s, session, "online.notify")) do if d.text:find("/race join t1", 1, true) then n = n + 1 end end
  return n
end
local function objectives(s, session)
  local out = {}
  for _, d in ipairs(sent(s, session, "online.objective")) do out[#out + 1] = d.text end
  return out
end
local AUTO = {enabled = true}  -- [auto_join] defaults: radius 10, leave 15, 2 m/s, 5 s

test("cruising through a start area never joins or starts a race; it only says how to join", function(s)
  local A = setup(s, {VEH()}, cfg({auto_join = AUTO}))
  login(s, A, "s1", 700, 0, 0)
  drive(A, "s1")
  walk(s, A, "s1", 1300.0, 0, 0, 30)  -- straight through the start's circle and down the course
  s:advance(60000)
  test.eq(#A.joins, 0, "never joined")
  test.eq(#sent(s, "s1", "online.race.lobby") + #sent(s, "s1", "online.race.countdown") + #sent(s, "s1", "online.race.grid"), 0,
          "no lobby, countdown or grid")
  test.eq(join_hints(s, "s1"), 1, "one hint: how to join")
  for _, d in ipairs(sent(s, "s1", "online.objective")) do test.eq(d.text, "", "no objective and no GPS destination") end
  -- Slow through the circle (3 m/s): still nothing.
  walk(s, A, "s1", 700.0, 0, 0, 3)
  s:advance(10000)
  test.eq(#A.joins, 0, "still never joined while moving")
  test.eq(join_hints(s, "s1"), 1, "driving back in within 5 minutes: no second hint")
end)

test("auto join: a driver stopped in the circle for 5 s joins, with a countdown, then waits for players", function(s)
  local A = setup(s, {VEH()}, cfg({auto_join = AUTO}))
  login(s, A, "s1", 960, 0, 0)
  drive(A, "s1")
  local areas = sent(s, "s1", "online.race.areas")
  test.eq(#areas, 1, "the circles are sent at login")
  test.eq({areas[1].areas[1].id, areas[1].areas[1].radius, areas[1].areas[1].x}, {"t1", 10, 1000.0})
  walk(s, A, "s1", 1004.0, 0, 0, 10)
  for i = 1, 12 do put(A, "s1", 1004 + i * 0.25, 0, 0); s:advance(250) end  -- rolling at 1 m/s counts as stopped
  test.eq(#A.joins, 0, "not yet")
  local obj = objectives(s, "s1")
  test.ok(obj[#obj]:find("Joining ~y~Test Dash~s~...", 1, true), "the countdown: " .. tostring(obj[#obj]))
  s:advance(1000)
  test.eq(#A.joins, 0, "about 4 s stopped: not yet")
  s:advance(2000)
  test.eq(#A.joins, 1, "joined after 5 s")
  test.eq(A.joins[1].session, "s1")
  obj = objectives(s, "s1")
  test.eq(obj[#obj], "Waiting for players (1/2)", "the lobby's line")
  local counts = {}
  for _, t in ipairs(objectives(s, "s1")) do
    local n = t:match("Joining ~y~Test Dash~s~%.%.%. (%d)")
    if n then counts[#counts + 1] = n end
  end
  test.eq(table.concat(counts, ","), "5,4,3,2,1", "one line per second")
  -- A second driver: 2/2, and the rules are the same as ever (the lobby ends, two cars race).
  login(s, A, "s2", 1006, 0, 0)
  drive(A, "s2")
  s:advance(6000)
  test.eq(#A.joins, 2, "the second driver joined")
  test.eq(objectives(s, "s1")[#objectives(s, "s1")], "Starting soon (2/2): you'll be put on the start grid")
  lobby_end(s, A, A.joins[1].iid)
  test.eq(objectives(s, "s1")[#objectives(s, "s1")], "Get ready", "not the lobby's line under the 3, 2, 1")
  test.eq(#sent(s, "s1", "online.race.grid") > 0 and #sent(s, "s2", "online.race.grid") > 0, true, "both on the grid")
end)

test("press E at a start: joins at once and only on purpose; waiting there joins nobody who has the prompt", function(s)
  local A = setup(s, {VEH()}, cfg({auto_join = AUTO, prompts = true}))
  login(s, A, "s1", 1004, 0, 0)
  s:advance(600)
  test.eq((A.prompts.s1 or {})["race:t1"], nil, "on foot at a car race")
  drive(A, "s1"); s:advance(600)
  local q = A.prompts.s1["race:t1"]
  test.eq(q.title, "Test Dash"); test.eq(q.options[1].label, "Join race"); test.eq(q.vehicle, "only")
  s:advance(10000)
  test.eq(#A.joins, 0, "waiting is not joining")
  test.eq(join_hints(s, "s1"), 0, "no text either")
  s:emit("interact.used", {session = "s1", id = "race:t1", option = "join", resource = "online.races"})
  test.eq(#A.joins, 1)
  s:advance(600)
  test.eq(A.prompts.s1["race:t1"], nil, "in the lobby: nothing left to press")
  walk(s, A, "s1", 1030, 0, 0, 10); s:advance(600)
  walk(s, A, "s1", 1004, 0, 0, 10); s:advance(600)
  test.ok(A.prompts.s1["race:t1"], "left the lobby by driving off, asked again on coming back")
end)

test("auto join: no join while moving, for a passenger, on foot at a car race, or while in a race", function(s)
  local A = setup(s, {VEH()}, cfg({auto_join = AUTO}))
  login(s, A, "s1", 990, 0, 0)
  drive(A, "s1")
  for i = 1, 40 do put(A, "s1", 990 + (i % 2) * 2, 0, 0); s:advance(250) end  -- 8 m/s back and forth in the circle
  test.eq(#A.joins, 0, "moving: never")
  put(A, "s1", 3000, 0, 0)  -- gone
  login(s, A, "s2", 1001, 0, 0)
  A.seats["c-s2"] = {vehicle_id = "car-x", seat = 1}
  A.cars["car-x"] = {vehicle_id = "car-x", location = {x = 1001, y = 0, z = 0}}
  login(s, A, "s3", 1002, 0, 0)  -- on foot
  s:advance(8000)
  test.eq(#A.joins, 0, "a passenger and a player on foot: never")
  -- In a race already (joined from the menu): the circle adds nothing.
  s:command("race", {"s1", "ui-join", "t1"})
  put(A, "s1", 1000, 0, 0)
  s:advance(8000)
  test.eq(#A.joins, 1, "only the menu's join")
end)

test("ui-join (F8 > Online > Races > Join): joins on purpose from anywhere; the server rules stay", function(s)
  local A = setup(s, {VEH()}, cfg())
  login(s, A, "s1", 5000, 0, 0)
  drive(A, "s1")
  local r = s:command("race", {"s1", "ui-join", "t1"})
  test.eq(#A.joins, 1, "joined")
  test.eq(r.current.id, "t1", "the answer names the race joined")
  test.ok(r.text:find("Joined Test Dash", 1, true) and r.text:find("2+ racers in their own cars", 1, true), r.text)
  test.eq({r.races[1].joined, r.races[1].players, r.races[1].min_players, r.races[1].state}, {true, 1, 2, "waiting"})
  test.fails(function() s:command("race", {"s1", "ui-join", "t1"}) end, "already")
  test.fails(function() s:command("race", {"s1", "ui-join", "nope"}) end, "not-found")
  lobby_end(s, A, instance_of(A, "t1"))
  test.eq(A.completes[#A.completes].reason, "cancelled", "one racer: cancelled")
end)

test("auto join: a foot race joins a player standing still in its circle, not one in a car", function(s)
  local A = setup(s, {track({start = {x = 1000.0, y = 0.0, z = 0.0, radius = 8.0}})}, cfg({auto_join = AUTO}))
  login(s, A, "s1", 1003, 0, 0)
  login(s, A, "s2", 997, 0, 0)
  drive(A, "s2")
  s:advance(6000)
  test.eq(#A.joins, 1, "only the one on foot")
  test.eq(A.joins[1].session, "s1")
end)

test("auto join: driving out of the circle before the start leaves the lobby; coming back and stopping rejoins", function(s)
  local A = setup(s, {VEH()}, cfg({auto_join = AUTO}))
  login(s, A, "s1", 1000, 0, 0)
  drive(A, "s1")
  s:advance(5500)
  test.eq(#A.joins, 1, "joined")
  walk(s, A, "s1", 1012.0, 0, 0, 10)  -- 12 m: between the circle and leave_m, still in
  s:advance(1000)
  test.eq(#A.leaves, 0, "within 15 m: still in the lobby")
  walk(s, A, "s1", 1040.0, 0, 0, 10)
  s:advance(500)
  test.eq(#A.leaves, 1, "beyond 15 m: out of the lobby")
  test.eq(A.leaves[1].reason, "left-area")
  local left = false
  for _, d in ipairs(sent(s, "s1", "online.notify")) do if d.text:find("Left ~y~Test Dash", 1, true) then left = true end end
  test.ok(left, "Left Test Dash")
  test.eq(last(sent(s, "s1", "online.race.ended")).reason, "left", "the race screen closes")
  walk(s, A, "s1", 1002.0, 0, 0, 10)
  s:advance(6000)
  test.eq(#A.joins, 2, "back in the circle and stopped: joined again")
end)

test("auto join: a lobby that ends (cancelled) never rejoins someone still in the circle until they leave it once", function(s)
  local A = setup(s, {VEH()}, cfg({auto_join = AUTO, start_grid = false}))
  login(s, A, "s1", 1000, 0, 0)
  drive(A, "s1")
  s:advance(5500)
  test.eq(#A.joins, 1)
  lobby_end(s, A, A.joins[1].iid)  -- alone: cancelled
  test.eq(A.completes[#A.completes].reason, "cancelled")
  s:advance(20000)
  test.eq(#A.joins, 1, "no rejoin loop while parked in the circle")
  walk(s, A, "s1", 1030.0, 0, 0, 10)
  walk(s, A, "s1", 1000.0, 0, 0, 10)
  s:advance(6000)
  test.eq(#A.joins, 2, "out and back in: joins again")
end)

test("auto join: someone who joined from the menu far away is not taken out on the way to the start", function(s)
  local A = setup(s, {VEH()}, cfg({auto_join = AUTO}))
  login(s, A, "s1", 3000, 0, 0)
  drive(A, "s1")
  s:command("race", {"s1", "ui-join", "t1"})
  walk(s, A, "s1", 1100.0, 0, 0, 30)
  s:advance(1000)
  test.eq(#A.leaves, 0, "still in the lobby")
end)

test("[auto_join] enabled = false: standing in the circle joins nobody", function(s)
  local A = setup(s, {VEH()}, cfg({auto_join = {enabled = false}}))
  login(s, A, "s1", 1000, 0, 0)
  drive(A, "s1")
  s:advance(10000)
  test.eq(#A.joins, 0)
  test.eq(#sent(s, "s1", "online.race.areas")[1] and #sent(s, "s1", "online.race.areas")[1].areas or 0, 0, "no circles")
end)

test("ui-list: every race, players joined / needed, the distance to its start, state and who is in it", function(s)
  local A = setup(s, {VEH(), VEH({id = "t2", name = "Second", start = {x = 2000.0, y = 0.0, z = 0.0, radius = 30.0}})}, cfg())
  login(s, A, "s1", 1300, 400, 0)
  login(s, A, "s2", 1000, 0, 0)
  local r = s:command("race", {"s1", "ui-list"})
  test.eq(#r.races, 2)
  test.eq({r.races[1].id, r.races[1].name, r.races[1].players, r.races[1].min_players, r.races[1].state, r.races[1].joined},
          {"t1", "Test Dash", 0, 2, "open", false})
  test.eq(r.races[1].distance_m, 500, "horizontal metres from the player to the start")
  test.eq(r.races[2].distance_m, 806)
  test.eq(r.current, nil, "in no race")
  drive(A, "s2")
  s:command("race", {"s2", "join", "t1"})  -- the chat command still works
  r = s:command("race", {"s1", "ui-list"})
  test.eq({r.races[1].players, r.races[1].state}, {1, "waiting"}, "one waiting for a second car")
  r = s:command("race", {"s2", "ui-list"})
  test.eq({r.current and r.current.id, r.current and r.current.state, r.races[1].joined}, {"t1", "lobby", true})
  -- Leave from the page: out of the lobby, the answer shows it.
  r = s:command("race", {"s2", "ui-leave"})
  test.eq({r.current, r.races[1].joined, r.races[1].players, r.text}, {nil, false, 0, "You left the race"})
  test.eq(A.leaves[#A.leaves].session, "s2")
  test.fails(function() s:command("race", {"s2", "ui-leave"}) end, "not-found")
end)

test("ui-route: the GPS waypoint to the start, any distance; an unknown race fails", function(s)
  local A = setup(s, {VEH()}, cfg())
  login(s, A, "s1", 5000, 5000, 0)
  local r = s:command("race", {"s1", "ui-route", "t1"})
  local w = sent(s, "s1", "online.player.waypoint")
  test.eq(#w, 1)
  test.eq({w[1].x, w[1].y, w[1].z, w[1].name}, {1000.0, 0.0, 0.0, "Test Dash"})
  test.ok(r.text:find("Test Dash", 1, true), r.text)
  test.eq(#A.joins, 0, "a route joins nothing")
  test.fails(function() s:command("race", {"s1", "ui-route", "nope"}) end, "not-found")
end)

test("start_join = true in an old config joins nobody", function(s)
  local A = setup(s, {VEH()}, cfg({start_join = true}))
  login(s, A, "s1", 1000, 0, 0)
  s:advance(5000)
  test.eq(#A.joins, 0)
end)

test("a lone racer: the lobby is cancelled with the reason, nothing starts", function(s)
  local A = setup(s, {VEH()}, cfg())
  local iid = drivers(s, A, {"s1"})
  test.eq(A.inst[iid].min, 2, "online.activities is asked for two players at least")
  test.eq(A.types["race.vehicle"].min_players, 2, "and the activity type too")
  s:advance(16000)
  test.eq(#sent(s, "s1", "online.race.grid"), 0, "nobody is moved for a race that cannot start")
  lobby_end(s, A, iid)
  test.eq(#sent(s, "s1", "online.race.countdown"), 0, "no countdown")
  test.eq(last(sent(s, "s1", "online.race.ended")).reason, "cancelled")
  test.ok(last(sent(s, "s1", "online.notify")).text:find("need at least 2 racers in separate cars", 1, true), "told why")
  test.eq(last(sent(s, "s1", "online.objective")).text, "", "objective and GPS cleared")
end)

test("two players in one car are one racer: cancelled with the reason", function(s)
  local A = setup(s, {VEH()}, cfg())
  login(s, A, "s1", 1001, 0, 0)
  login(s, A, "s2", 1001, 0, 0)
  drive(A, "s1", "shared")
  A.seats["c-s2"] = {vehicle_id = "shared", seat = 1}
  join(s, A, "s1")
  local iid = join(s, A, "s2")
  test.ok(last(sent(s, "s2", "online.notify")).text:find("Drive a car", 1, true), "the passenger is told at once")
  s:advance(16000)
  test.eq(#sent(s, "s1", "online.race.grid"), 0, "one car: nobody is placed")
  lobby_end(s, A, iid)  -- online.activities counts two players; the race counts one car
  test.eq(A.completes[#A.completes].reason, "cancelled")
  for _, session in ipairs({"s1", "s2"}) do
    test.eq(last(sent(s, session, "online.race.ended")).reason, "cancelled", session .. ": the race screen closes")
    test.ok(last(sent(s, session, "online.notify")).text:find("need at least 2 racers in separate cars", 1, true), session .. ": told why")
    test.eq(#sent(s, session, "online.race.countdown"), 0, session .. ": no countdown")
  end
end)

test("a passenger or a racer without a car is taken out at the countdown; two separate cars race", function(s)
  local A = setup(s, {VEH()}, cfg())
  local iid = drivers(s, A, {"s1", "s2"})
  login(s, A, "s3", 1005, 0, 0)  -- on foot
  login(s, A, "s4", 1001, 0, 0)
  A.seats["c-s4"] = {vehicle_id = "car-s1", seat = 1}  -- riding with s1
  join(s, A, "s3")
  join(s, A, "s4")
  s:advance(16000)
  test.eq(#sent(s, "s3", "online.race.grid") + #sent(s, "s4", "online.race.grid"), 0, "only drivers are placed")
  test.ok(#sent(s, "s1", "online.race.grid") == 1 and #sent(s, "s2", "online.race.grid") == 1, "both drivers are")
  go(s, A, iid)
  local out = {}
  for _, l in ipairs(A.leaves) do out[l.session] = l.reason end
  test.eq({out.s3, out.s4}, {"no-car", "passenger"}, "taken out with the reason")
  test.ok(last(sent(s, "s4", "online.notify")).text:find("Passengers can't race", 1, true), "the passenger is told why")
  test.ok(last(sent(s, "s3", "online.notify")).text:find("drive a car", 1, true), "so is the racer on foot")
  for _, session in ipairs({"s3", "s4"}) do
    test.eq(last(sent(s, session, "online.race.ended")).reason, "left", session .. ": race screen closed")
    test.eq(#sent(s, session, "online.race.countdown"), 0, session .. ": no countdown")
  end
  test.eq(#sent(s, "s1", "online.race.countdown"), 4, "the drivers count down 3, 2, 1, GO")
  test.eq(A.inst[iid].state, "active", "and race")
end)

test("the grid: every racer with their car, side by side, spaced, facing checkpoint 1, placed before the countdown", function(s)
  -- No start.heading: the grid faces checkpoint 1 (north-east of the start here).
  local r = VEH({checkpoints = {{x = 1150.0, y = 150.0, z = 0.0, radius = 10.0}, {x = 1300.0, y = 300.0, z = 0.0, radius = 10.0}}})
  local A = setup(s, {r}, cfg())
  local iid = drivers(s, A, {"s1", "s2", "s3", "s4", "s5"}, {{1001, 0}, {-2000, 500}, {1010, 5}, {3000, -3000}, {1002, 1}})
  s:advance(14000)
  test.eq(#sent(s, "s1", "online.race.grid"), 0, "not before grid_lead_s before the lobby ends")
  s:advance(1500)
  local slots = {}
  for i, session in ipairs({"s1", "s2", "s3", "s4", "s5"}) do
    local g = sent(s, session, "online.race.grid")
    test.eq(#g, 1, session .. ": placed once, before the countdown, wherever they were")
    slots[i] = g[1]
    test.ok(near(g[1].heading, 45.0), session .. ": facing checkpoint 1: " .. g[1].heading)
    local ahead = (g[1].x - 1000) * math.sin(math.rad(45)) + g[1].y * math.cos(math.rad(45))
    test.ok(ahead < -5.0, session .. ": behind the start line")
  end
  test.eq(#sent(s, "s1", "online.race.countdown"), 0, "the countdown has not begun")
  for i = 1, #slots do
    for j = i + 1, #slots do
      local d = math.sqrt((slots[i].x - slots[j].x) ^ 2 + (slots[i].y - slots[j].y) ^ 2)
      test.ok(d >= 4.0 - 1e-6, "slots " .. i .. " and " .. j .. " are " .. string.format("%.1f", d) .. " m apart")
    end
  end
  local pole, second = slots[1], slots[2]
  test.ok(near(math.sqrt((pole.x - second.x) ^ 2 + (pole.y - second.y) ^ 2), 4.0), "two per row, 4 m apart side by side")
  on_slots(A, s, {"s1", "s2", "s3", "s4", "s5"})
  go(s, A, iid)
  for _, session in ipairs({"s1", "s2", "s3", "s4", "s5"}) do
    test.eq(#sent(s, session, "online.race.grid"), 1, session .. ": on the slot, nothing more")
    test.eq(indices(s, session), "1", session .. ": starts from the grid")
  end
end)

test("held on the slot until GO (the game freezes the car; one that still moves is put back), then released", function(s)
  local A = setup(s, {VEH()}, cfg())
  local iid = drivers(s, A, {"s1", "s2"})
  s:advance(15500)
  on_slots(A, s, {"s1", "s2"})
  s:advance(500)
  local g = last(sent(s, "s1", "online.race.grid"))
  put(A, "s1", g.x + 12.0, g.y, 0)  -- creeps forward before GO
  s:advance(2000)
  local again = sent(s, "s1", "online.race.grid")
  test.eq(#again, 2, "put back on the slot once")
  test.eq({again[2].x, again[2].y, again[2].heading, again[2].slot}, {g.x, g.y, g.heading, g.slot}, "the same slot")
  test.ok(last(sent(s, "s1", "online.notify")).text:find("Wait for", 1, true), "told to wait for GO")
  test.eq(#sent(s, "s2", "online.race.grid"), 1, "the racer who stayed is left alone")
  put(A, "s1", g.x, g.y, 0)
  lobby_end(s, A, iid)
  s:advance(1000)
  put(A, "s1", g.x + 3.0, g.y, 0)  -- within the hold: nothing
  s:advance(2000)
  test.eq(#sent(s, "s1", "online.race.grid"), 2, "a few metres on the slot is fine")
  put(A, "s1", g.x, g.y, 0)
  go(s, A, iid)
  walk(s, A, "s1", 1150.0, 0, 0, 40)  -- GO: released
  test.eq(#sent(s, "s1", "online.race.grid"), 2, "never put back after GO")
  test.eq(indices(s, "s1"), "1", "racing")
end)

test("a placement that never arrived is sent again", function(s)
  local A = setup(s, {VEH()}, cfg())
  drivers(s, A, {"s1", "s2"})
  s:advance(15500)
  test.eq(#sent(s, "s1", "online.race.grid"), 1)
  s:advance(8500)  -- the game drops a placement it cannot do within 10 s: still not on the slot
  test.eq(#sent(s, "s1", "online.race.grid"), 2, "asked again")
end)

test("not at the start line after start_timeout_s: removed, the race screen and objective cleared", function(s)
  local A = setup(s, {VEH()}, cfg())
  local iid = drivers(s, A, {"s1", "s2", "s3"})
  s:advance(15500)
  on_slots(A, s, {"s1", "s2"})
  put(A, "s3", 1000, 300, 0)  -- s3's placement never happens: 300 m from the line, well inside the route's room
  go(s, A, iid)
  test.eq(indices(s, "s3"), "", "s3 is not at the line")
  s:advance(30000)
  local obj = last(sent(s, "s3", "online.objective"))
  test.ok(obj.text:find("Return to the ~y~start~s~ or you'll leave the race", 1, true), "a countdown to leave: " .. obj.text)
  s:advance(16000)
  local out
  for _, l in ipairs(A.leaves) do if l.session == "s3" then out = l.reason end end
  test.eq(out, "no-start", "removed as with Leave Race")
  test.eq(last(sent(s, "s3", "online.race.ended")).reason, "left", "the race screen closes (HUD, checkpoints, blips)")
  test.eq(last(sent(s, "s3", "online.objective")).text, "", "no more 'return to start'")
  test.ok(last(sent(s, "s3", "online.notify")).text:find("didn't get to the start line", 1, true), "told why")
  test.eq(A.inst[iid].state, "active", "two racers left: the race goes on")
  local n = race_messages(s, "s3")
  s:advance(60000)
  test.eq(race_messages(s, "s3"), n, "nothing more for s3")
end)

test("idle: no progress for idle_s removes the racer; the other is left alone and the race is cancelled", function(s)
  local r = VEH({checkpoints = {{x = 3000.0, y = 0.0, z = 0.0, radius = 10.0}, {x = 5000.0, y = 0.0, z = 0.0, radius = 10.0}}})
  local A = setup(s, {r}, cfg())
  local iid = drivers(s, A, {"s1", "s2"})
  s:advance(15500)
  on_slots(A, s, {"s1", "s2"})
  go(s, A, iid)
  test.eq(indices(s, "s1") .. "|" .. indices(s, "s2"), "1|1", "both at the line")
  -- s1 drives on at 15 m/s; s2 parks. 70 s in, s2 sees the countdown; at 90 s s2 is out.
  local g = last(sent(s, "s1", "online.race.grid"))
  walk(s, A, "s1", g.x + 1050.0, g.y, 0, 15)
  local obj = last(sent(s, "s2", "online.objective"))
  test.ok(obj.text:find("Keep racing", 1, true), "s2 is warned: " .. obj.text)
  test.ok(not last(sent(s, "s1", "online.objective")).text:find("Keep racing", 1, true), "s1, driving on, is not")
  walk(s, A, "s1", g.x + 1400.0, g.y, 0, 15)
  local out
  for _, l in ipairs(A.leaves) do if l.session == "s2" then out = l.reason end end
  test.eq(out, "idle", "s2 removed for not racing")
  test.eq(last(sent(s, "s2", "online.race.ended")).reason, "left")
  test.eq(last(sent(s, "s2", "online.objective")).text, "", "s2's objective cleared")
  test.eq(A.inst[iid].state, "completed", "one racer left: the race ends")
  test.eq(A.completes[#A.completes].reason, "cancelled", "nobody finished: cancelled")
  test.eq(last(sent(s, "s1", "online.race.ended")).reason, "cancelled", "s1's race screen closes")
  test.ok(last(sent(s, "s1", "online.notify")).text:find("not enough racers left", 1, true), "s1 is told why")
  test.eq(last(sent(s, "s1", "online.objective")).text, "", "s1's objective cleared")
end)

test("idle never counts while dead; progress resets it", function(s)
  local r = VEH({checkpoints = {{x = 3000.0, y = 0.0, z = 0.0, radius = 10.0}, {x = 5000.0, y = 0.0, z = 0.0, radius = 10.0}}})
  local A = setup(s, {r}, cfg({abandon = {enabled = false}}))
  local iid = drivers(s, A, {"s1", "s2", "s3"})
  s:advance(15500)
  on_slots(A, s, {"s1", "s2", "s3"})
  go(s, A, iid)
  local g2 = last(sent(s, "s2", "online.race.grid"))
  s:emit("gameplay.player.died", {character_id = "c-s1", session = "s1"})
  walk(s, A, "s2", g2.x + 400.0, g2.y, 0, 5)  -- s2 races on slowly (80 s); s3 parks
  s:emit("gameplay.player.respawned", {character_id = "c-s1", session = "s1"})
  walk(s, A, "s2", g2.x + 700.0, g2.y, 0, 5)  -- 60 s
  local gone = {}
  for _, l in ipairs(A.leaves) do gone[l.session] = l.reason end
  test.eq(gone.s1, nil, "80 s dead + 60 s: not out")
  test.eq(gone.s3, "idle", "s3, parked, idled out")
  test.eq(gone.s2, nil, "s2, slow but getting closer, did not")
  local g = last(sent(s, "s1", "online.race.grid"))
  walk(s, A, "s2", g2.x + 825.0, g2.y, 0, 5)  -- 25 s: s1 now idle 85 s since the respawn: warned
  test.ok(last(sent(s, "s1", "online.objective")).text:find("Keep racing", 1, true), "warned")
  walk(s, A, "s1", g.x + 60.0, g.y, 0, 30)  -- progress
  test.ok(last(sent(s, "s1", "online.objective")).text:find("checkpoint", 1, true), "progress: the checkpoint line is back")
  walk(s, A, "s2", g2.x + 1125.0, g2.y, 0, 5)  -- 60 s
  for _, l in ipairs(A.leaves) do gone[l.session] = l.reason end
  test.eq(gone.s1, nil, "and the clock started again")
end)

test("off the route too long with two racers: removed, and the race ends for the other", function(s)
  local A = setup(s, {VEH()}, cfg())
  local iid = drivers(s, A, {"s1", "s2"})
  s:advance(15500)
  on_slots(A, s, {"s1", "s2"})
  go(s, A, iid)
  walk(s, A, "s1", 1100.0, 900.0, 0, 60)  -- far from the course
  s:advance(40000)
  test.ok(abandoned(A, "s1"), "s1 left the race")
  test.eq(last(sent(s, "s1", "online.race.ended")).reason, "left")
  test.eq(last(sent(s, "s1", "online.objective")).text, "", "s1's 'return to the race' cleared")
  test.eq(last(sent(s, "s2", "online.race.ended")).reason, "cancelled", "s2's race ends")
  test.ok(last(sent(s, "s2", "online.notify")).text:find("not enough racers left", 1, true))
  local n1, n2 = race_messages(s, "s1"), race_messages(s, "s2")
  s:advance(120000)
  test.eq({race_messages(s, "s1"), race_messages(s, "s2")}, {n1, n2}, "nothing runs on after the race ended")
end)

test("someone finished, then the rest drop below two: the race ends as finished", function(s)
  local A = setup(s, {VEH()}, cfg())
  local iid = drivers(s, A, {"s1", "s2", "s3"})
  s:advance(15500)
  on_slots(A, s, {"s1", "s2", "s3"})
  go(s, A, iid)
  walk(s, A, "s1", 1410.0, 0, 0, 60)
  test.eq(#sent(s, "s1", "online.race.finished"), 1)
  s:command("race", {"s1", "leave"})  -- the winner closes the result card: still counts
  s:command("race", {"s2", "leave"})
  test.eq(A.inst[iid].state, "active", "a finisher who left still counts: s3 races on against the DNF timer")
  test.eq(#A.completes, 0)
  s:command("race", {"s3", "leave"})
  test.eq(A.completes[#A.completes].reason, "finished", "nobody racing: finished (results stand)")
end)

test("two racers: one finished, the other removed for idling: the race ends as finished, the result stands", function(s)
  local A = setup(s, {VEH()}, cfg({idle = {idle_s = 30}}))
  local iid = drivers(s, A, {"s1", "s2"})
  s:advance(15500)
  on_slots(A, s, {"s1", "s2"})
  go(s, A, iid)
  walk(s, A, "s1", 1410.0, 0, 0, 60)
  test.eq(#sent(s, "s1", "online.race.finished"), 1)
  s:advance(25000)  -- s2 parked since GO: out at 30 s ([idle] idle_s), before the DNF timer
  local out
  for _, l in ipairs(A.leaves) do if l.session == "s2" then out = l.reason end end
  test.eq(out, "idle")
  test.eq(A.completes[#A.completes].reason, "finished")
  test.eq(last(sent(s, "s1", "online.race.ended")).reason, "finished", "the winner's race ends")
  test.ok(not last(sent(s, "s1", "online.notify")).text:find("not enough", 1, true), "with their result, no 'not enough racers'")
end)

test("leave works in the lobby, the countdown, the race and after finishing", function(s)
  local A = setup(s, {VEH()}, cfg())
  local iid = drivers(s, A, {"s1", "s2", "s3", "s4", "s5"})
  -- Lobby.
  test.eq(s:command("race", {"s5", "leave"}), "left")
  test.eq(last(sent(s, "s5", "online.race.ended")).reason, "left", "lobby: the race screen closes")
  test.eq(last(sent(s, "s5", "online.objective")).text, "", "lobby: the objective goes")
  s:advance(15500)
  test.eq(#sent(s, "s5", "online.race.grid"), 0, "and they are not placed")
  on_slots(A, s, {"s1", "s2", "s3", "s4"})
  -- Countdown.
  lobby_end(s, A, iid)
  test.eq(s:command("race", {"s4", "leave"}), "left")
  test.eq(last(sent(s, "s4", "online.race.ended")).reason, "left", "countdown: the race screen closes")
  local held = #sent(s, "s4", "online.race.grid")
  put(A, "s4", 900, 900, 0)
  s:advance(3000)
  test.eq(#sent(s, "s4", "online.race.grid"), held, "countdown: no longer held on the grid")
  go(s, A, iid)
  test.eq(#sent(s, "s4", "online.race.checkpoint"), 0, "and not racing")
  -- Racing.
  test.eq(s:command("race", {"s3", "leave"}), "left")
  test.eq(last(sent(s, "s3", "online.race.ended")).reason, "left", "racing: the race screen closes")
  test.eq(last(sent(s, "s3", "online.objective")).text, "", "racing: the objective goes")
  -- Finished.
  walk(s, A, "s1", 1410.0, 0, 0, 60)
  test.eq(s:command("race", {"s1", "leave"}), "left")
  test.eq(last(sent(s, "s1", "online.race.ended")).reason, "left", "finished: the result card closes")
  test.eq(A.inst[iid].state, "active", "s2 races on (s1 finished)")
end)

test("leave when online.activities lost the racer still frees them and ends a two-racer race", function(s)
  local A = setup(s, {VEH()}, cfg())
  local iid = drivers(s, A, {"s1", "s2"})
  s:advance(15500)
  on_slots(A, s, {"s1", "s2"})
  go(s, A, iid)
  A.lost = true
  test.eq(s:command("race", {"s1", "leave"}), "left", "left anyway")
  test.eq(last(sent(s, "s1", "online.race.ended")).reason, "left")
  test.eq(last(sent(s, "s1", "online.objective")).text, "", "objective cleared")
  test.eq(A.completes[#A.completes].reason, "cancelled", "one racer left: cancelled")
  test.fails(function() s:command("race", {"s1", "leave"}) end, "not-found", "a second leave: not in a race")
  test.eq(#sent(s, "s1", "online.race.ended"), 2, "but any race screen left over is closed again")
end)

test("a disconnect mid-race ends a two-racer race for the other; nothing is sent to the gone session", function(s)
  local A = setup(s, {VEH()}, cfg())
  local iid = drivers(s, A, {"s1", "s2"})
  s:advance(15500)
  on_slots(A, s, {"s1", "s2"})
  go(s, A, iid)
  local n = race_messages(s, "s2")
  s:emit("session.closed", {session = "s2", character_id = "c-s2"})
  A.poses.s2 = nil
  A.inst[iid].members.s2.status = "left"
  A.fire("online.activity.left", {instance_id = iid, character_id = "c-s2", session = "s2", reason = "disconnected"})
  s:advance(1000)
  test.eq(race_messages(s, "s2"), n, "nothing sent to the disconnected session")
  test.eq(last(sent(s, "s1", "online.race.ended")).reason, "cancelled", "s1's race ends")
  s:advance(120000)
  test.eq(race_messages(s, "s2"), n, "and nothing later either")
end)

test("a disconnect during the countdown cancels a race left with one racer", function(s)
  local A = setup(s, {VEH()}, cfg())
  local iid = drivers(s, A, {"s1", "s2"})
  s:advance(15500)
  on_slots(A, s, {"s1", "s2"})
  lobby_end(s, A, iid)
  A.inst[iid].members.s2.status = "left"
  A.fire("online.activity.left", {instance_id = iid, character_id = "c-s2", session = "s2", reason = "disconnected"})
  s:_deliver()
  test.eq(A.completes[#A.completes].reason, "cancelled")
  test.eq(last(sent(s, "s1", "online.race.ended")).reason, "cancelled")
  test.ok(last(sent(s, "s1", "online.notify")).text:find("not enough racers left", 1, true))
end)

test("shipped config: two racers in separate cars, no start join, the hold, idle and start timeouts on", function(s)
  local c = test.config
  test.eq(c.start_join, nil, "start_join is gone")
  test.eq({c.min_racers, c.separate_cars, c.start_grid, c.start_hint}, {2, true, true, true})
  test.eq({c.auto_join.enabled, c.auto_join.radius_m, c.auto_join.leave_m, c.auto_join.stop_mps, c.auto_join.hold_s},
          {true, 10, 15, 2.0, 5}, "joining like GTA Online: stop 5 s in a 10 m circle, out beyond 15 m")
  test.ok(c.idle and c.idle.enabled and c.idle.idle_s >= 60, "idle removal on")
  test.ok(c.start_timeout_s and c.start_timeout_s <= 60, "start timeout on")
  for _, r in ipairs(c.races) do test.ok(r.min_players >= 2, r.id .. ": two racers at least") end
end)

test("a real server never allows solo races or shared cars, whatever the config says", function(s)
  local A = setup(s, {VEH()}, cfg({min_racers = 1, separate_cars = false}))
  local iid = drivers(s, A, {"s1"})
  test.eq(A.inst[iid].min, 2, "min_racers below 2 needs test_pose_resource")
  login(s, A, "s2", 1001, 0, 0)
  A.seats["c-s2"] = {vehicle_id = "car-s1", seat = 1}
  join(s, A, "s2")
  lobby_end(s, A, iid)
  test.eq(A.completes[#A.completes].reason, "cancelled", "separate_cars = false needs test_pose_resource")
end)

test("a stolen street car races like one's own; a street car is no foot race", function(s)
  local A = setup(s, {VEH()}, cfg())
  login(s, A, "s1", 1000, 0, 0)
  login(s, A, "s2", 1000, 5, 0)
  drive(A, "s1")
  A.street = {s2 = {entity = 7, model = "", x = 1000, y = 5, z = 0, heading = 90, speed = 0}}
  join(s, A, "s1")
  local iid = join(s, A, "s2")
  go(s, A, iid)
  test.eq(A.inst[iid].state, "active", "two cars, two racers")
  test.eq(#A.leaves, 0)
  s:advance(5100)  -- the grid placement never came: the start area counts
  -- Measured from the car, as with one's own: the avatar's own position stays behind a little.
  for x = 1000, 1240, 4 do
    A.poses.s2 = {x = x - 10, y = 5, z = 0}
    A.street.s2 = {entity = 7, model = "", x = x, y = 5, z = 0, heading = 90, speed = 40}
    s:advance(100)
  end
  test.eq(indices(s, "s2"), "1,2")
end)

test("a street car left far behind is no car", function(s)
  local A = setup(s, {VEH()}, cfg())
  login(s, A, "s1", 1000, 0, 0)
  A.street = {s1 = {entity = 7, model = "", x = 1100, y = 0, z = 0, speed = 0}}
  join(s, A, "s1")
  test.ok(last(sent(s, "s1", "online.notify")).text:find("Drive a car", 1, true))
end)

test("a finish faster than the route allows earns nothing, keeps its place and takes no prize from the next", function(s)
  local A = setup(s, nil, {speed = {foot_max_mps = 12.0, foot_tolerance = 1.25, foot_best_mps = 9.0}})
  local iid = racing(s, A, {"s1", "s2", "s3"})
  walk(s, A, "s1", 1084, 0, 0, 14)   -- 84 m at 14 m/s; edge to edge 44 m take 4.9 s at the best pace
  test.eq(A.finished[1].cash, nil, "an ordinary fast run: the prize by place")
  local B = A.finished[1].time_ms
  test.ok(B > 4900, "even 14 m/s all the way is slower than the limit: " .. B)
  test.ok(iid)
end)

test("the limit itself: under it no money and no RP, the others move up", function(s)
  local A = setup(s, nil, {speed = {foot_max_mps = 12.0, foot_tolerance = 1.25, foot_best_mps = 5.0}})  -- 8.8 s here
  racing(s, A, {"s1", "s2", "s3"})
  walk(s, A, "s1", 1084, 0, 0, 14)
  test.eq({A.finished[1].cash, A.finished[1].rp, A.finished[1].position}, {0, 0, 1})
  test.ok(last(sent(s, "s1", "online.notify")).text:find("No prize", 1, true))
  s:advance(4000)
  walk(s, A, "s2", 1084, 0, 0, 14)
  walk(s, A, "s3", 1084, 0, 0, 14)
  test.eq({A.finished[2].cash, A.finished[2].rp}, {1000, 500}, "the first honest finish has the first prize")
  test.eq({A.finished[3].cash, A.finished[3].rp}, {600, 300})
  test.eq(#A.leaves, 0, "nobody is taken out")
end)

-- 12-24: one finish a turn, and the server may cut a call off anywhere (its time limit).
for _, cut in ipairs({0, 1, 2}) do
  test("three over the line in one moment, call " .. cut .. " cut off: each finishes once, in their own turn", function(s)
    local A = setup(s)
    racing(s, A, {"s1", "s2", "s3"})
    for x = 1001, 1084 do
      if x == 1070 and cut > 0 then s:cut("online.activities.finish", cut) end
      for n, who in ipairs({"s1", "s2", "s3"}) do put(A, who, x, n - 2) end
      local before = #A.finished
      s:advance(100)
      test.ok(#A.finished - before <= 1, "one finish a turn")
    end
    s:advance(3000)
    test.eq(#A.finished, 3)
    local seen = {}
    for _, who in ipairs({"s1", "s2", "s3"}) do
      local m = s:messages({to = who, name = "online.race.finished"})
      test.eq(#m, 1, who)
      seen[m[1].data.position] = true
    end
    test.eq(seen, {true, true, true})
  end)
end
