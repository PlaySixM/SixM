-- Tests of online.minigolf: sixm-server --test-resource server/examples/online.minigolf
-- (or lua5.4 sdk/lua/sixm_test.lua server/examples/online.minigolf).
--
-- online.activities is a small fake with the same exports and events (source "online.activities"). It pays by finish
-- position from the instance's rewards, like the real one, and records every finish and leave. Player poses come from
-- a table the test moves (msix.world.player_pose).

-- A two-hole test course along +x. Hole 1: tee (100, 0), cup (110, 0). Hole 2: tee (120, 0), cup (130, 0).
local ENTRANCE = {x = 95.0, y = 0.0, z = 1.0}
local function course(extra)
  local c = {id = "test", name = "Test Golf", entrance = ENTRANCE, bounds_m = 3.0, holes = {
    {par = 2, tee = {x = 100.0, y = 0.0, z = 1.0, heading = 270.0}, cup = {x = 110.0, y = 0.0, z = 1.0}},
    {par = 3, tee = {x = 120.0, y = 0.0, z = 1.0}, cup = {x = 130.0, y = 0.0, z = 1.0}},
  }}
  for k, v in pairs(extra or {}) do c[k] = v end
  return c
end

local function setup(s, config, opts)
  opts = opts or {}
  local A = {n = 0, inst = {}, finished = {}, left = {}, completed = {}, poses = {}, data = opts.data or {}}
  local function fire(name, payload)
    payload.type = "minigolf"
    s.queue[#s.queue + 1] = {name = name, payload = payload, source = "online.activities"}
  end
  A.fire = fire
  local function participants(inst)
    local out = {}
    for _, session in ipairs(inst.order) do
      local p = inst.members[session]
      if p.status ~= "left" then out[#out + 1] = {session = session, character_id = p.id, name = "Name " .. session, status = p.status} end
    end
    return out
  end
  A.participants = participants
  s:dependency("gameplay.characters", {exports = {}})
  s:dependency("online.activities", {exports = {
    register_type = function(def) A.type = def; return true end,
    create = function(type_id, o)
      A.n = A.n + 1
      local iid = "g" .. A.n
      A.inst[iid] = {id = iid, type = type_id, key = o.key, state = "open", members = {}, order = {}, finish_order = {},
                     rewards = o.rewards, min_players = o.min_players}
      A.last = iid
      return iid
    end,
    join = function(iid, session)
      local inst = A.inst[iid]
      if not inst then error("not-found: no activity", 0) end
      inst.members[session] = {id = "c-" .. session, status = "joined"}
      inst.order[#inst.order + 1] = session
      inst.state = "lobby"
      fire("online.activity.joined", {instance_id = iid, character_id = "c-" .. session, session = session})
      fire("online.activity.lobby", {instance_id = iid, players = #participants(inst), max_players = 4, starts_in_ms = 30000,
                                     participants = participants(inst)})
      return {instance_id = iid}
    end,
    leave = function(session, reason)
      for iid, inst in pairs(A.inst) do
        local p = inst.members[session]
        if p and p.status == "joined" and inst.state ~= "completed" then
          p.status = "left"
          A.left[#A.left + 1] = {session = session, reason = reason}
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
          p.status, p.position = "finished", #inst.finish_order
          -- Like the real one: the type's own share (info.cash, info.rp) replaces the reward by position.
          local cash, rp = inst.rewards.cash[p.position] or 0, inst.rewards.rp[p.position] or 0
          if info.cash ~= nil then cash, rp = info.cash, info.rp or 0 end
          if info.place then p.position = info.place end
          A.finished[#A.finished + 1] = {session = session, position = p.position, cash = cash, rp = rp, place = info.place,
                                         key = "activity:" .. iid .. ":" .. id}
          return {position = p.position, cash = cash, rp = rp, duplicate = false}
        end
      end
      error("invalid: not playing", 0)
    end,
    -- Every share at once, written down and paid later; then the end with what was paid.
    finish_all = function(iid, list)
      local inst = A.inst[iid]
      if inst.state == "completed" then return true end
      local results = {}
      for _, f in ipairs(list) do
        for session, p in pairs(inst.members) do
          if p.id == f.character_id and p.status == "joined" then
            p.status, p.position = "finished", f.place
            A.finished[#A.finished + 1] = {session = session, position = f.place, cash = f.cash, rp = f.rp, place = f.place,
                                           key = "activity:" .. iid .. ":" .. p.id}
            results[#results + 1] = {character_id = p.id, status = "finished", position = f.place, cash = f.cash, rp = f.rp}
          end
        end
      end
      inst.state = "completed"
      A.completed[#A.completed + 1] = {iid = iid, reason = "finished"}
      fire("online.activity.ended", {instance_id = iid, reason = "finished", results = results})
      return true
    end,
    start = function(iid)
      local inst = A.inst[iid]
      if #participants(inst) < inst.min_players then error("not-enough: " .. inst.min_players .. " players are needed", 0) end
      A.started = iid
      return true
    end,
    complete = function(iid, reason)
      local inst = A.inst[iid]
      if inst.state == "completed" then return {} end
      inst.state = "completed"
      A.completed[#A.completed + 1] = {iid = iid, reason = reason}
      fire("online.activity.ended", {instance_id = iid, reason = reason, results = {}})
      return {reason = reason}
    end,
  }})
  s:stub("world.player_pose", function(q) return A.poses[q.session] end, "world.read")
  s:stub("instances.of", function() return {instance = "w1"} end, "instances.read")
  s:stub("session.get", function(q) return {display_name = "Name " .. q.session, account_id = "acc-" .. q.session} end, "sessions.read")
  s:stub("characters.data.get", function(q) return A.data[q.character_id .. "/" .. q.key] end, "characters.data")
  s:stub("characters.data.set", function(q) A.data[q.character_id .. "/" .. q.key] = q.value; return true end, "characters.data")
  local c = {courses = {course()}, lobby_ms = 30000, countdown_s = 0}
  for k, v in pairs(config or {}) do c[k] = v end
  s:config(c)
  s:start()
  return A
end

local function login(s, A, session, at)
  A.poses[session] = at or {x = ENTRANCE.x, y = ENTRANCE.y, z = ENTRANCE.z}
  s:player({session = session, name = session, character_id = "c-" .. session})
  s:emit("session.character_activated", {session = session, character_id = "c-" .. session})
end
local function at(A, session, x, y, z) A.poses[session] = {x = x, y = y or 0.0, z = z or 1.0} end

local function sent(s, session, name)
  local out = {}
  for _, m in ipairs(s:messages({to = session, name = name})) do out[#out + 1] = m.data end
  return out
end
local function last(s, session, name)
  local list = sent(s, session, name)
  return list[#list]
end

-- Two players join near the entrance; the fake runs the countdown and starts the game.
local function start_game(s, A, sessions)
  sessions = sessions or {"s1", "s2"}
  for _, session in ipairs(sessions) do login(s, A, session) end
  s:advance(1000)  -- the scope check opens the lobby
  for _, session in ipairs(sessions) do s:command("minigolf", {session, "join"}) end
  local iid = A.last
  local inst = A.inst[iid]
  inst.state = "active"
  A.fire("online.activity.countdown", {instance_id = iid, seconds = 0, participants = A.participants(inst)})
  A.fire("online.activity.started", {instance_id = iid, key = inst.key, participants = A.participants(inst)})
  s:advance(250)
  return iid
end

-- A putt from where the server has the shooter's ball to (x, y, z): the shooter stands at the ball first.
local function putt(s, A, session, to, holed, extra)
  local g = s:export("game", session)
  local ball
  for _, p in ipairs(g.players) do if p.session == session then ball = p.ball end end
  at(A, session, ball.x - 0.5, ball.y, ball.z)
  local params = {turn = g.turn, path = {{ball.x, ball.y, ball.z}, {(ball.x + to.x) / 2, (ball.y + to.y) / 2, to.z}, {to.x, to.y, to.z}},
                  holed = holed == true, duration_ms = 500}
  for k, v in pairs(extra or {}) do params[k] = v end
  s:advance(600)
  return s:ui("online.minigolf.shot", params, session)
end
local function after_replay(s) s:advance(3000) end

local function shooter(s, session) return s:export("game", session).shooter end

-- ---- course table and joining ------------------------------------------------------------------

test("a course without surveyed holes is not offered; with holes it has a lobby and a map blip", function(s)
  local A = setup(s, {courses = {course(), course({id = "empty", name = "Empty", holes = {}})}})
  login(s, A, "s1")
  local blips = last(s, "s1", "online.blips")
  test.eq(blips.layer, "minigolf")
  test.eq(#blips.blips, 1, "only the surveyed course")
  test.eq({blips.blips[1].id, blips.blips[1].kind, blips.blips[1].x}, {"test", "golf", ENTRANCE.x})
  s:advance(1000)
  test.eq(A.n, 1, "one lobby: the course with holes")
  test.eq(A.type.min_players, 2)
  test.eq(A.type.max_players, 4)
  local r = s:try_command("minigolf", {"s1", "join", "empty"})
  test.eq(r, false)
end)

test("joining needs the player near the course; far away the GPS is set instead", function(s)
  local A = setup(s)
  login(s, A, "s1", {x = 1000.0, y = 0.0, z = 1.0})
  s:advance(1000)
  test.eq(s:command("minigolf", {"s1", "join"}), "GPS set: go to Test Golf to play")
  local o = last(s, "s1", "online.objective")
  test.eq({o.x, o.y}, {ENTRANCE.x, ENTRANCE.y}, "objective to the entrance")
  at(A, "s1", ENTRANCE.x + 10, 0, 1)
  test.eq(s:command("minigolf", {"s1", "join"}), "Joined Test Golf")
  test.eq(A.inst[A.last].members.s1.status, "joined")
  test.eq(A.inst[A.last].rewards.cash[1], 600, "the lobby carries the configured rewards by place")
  -- The F8 menu's method: the same rule, as a page error.
  login(s, A, "s2", {x = 1000.0, y = 0.0, z = 1.0})
  local r = s:ui("online.minigolf.join", {course_id = "test"}, "s2")
  test.eq({r.ok, r.result.joined, r.result.gps}, {true, false, true})
  at(A, "s2", ENTRANCE.x, 0, 1)
  r = s:ui("online.minigolf.join", {course_id = "test"}, "s2")
  test.eq(r.ok, true)
  test.eq(r.result.course_id, "test")
end)

-- ---- turns and strokes -------------------------------------------------------------------------

test("the game starts at hole 1: everyone gets the hole and the first shooter's turn", function(s)
  local A = setup(s)
  start_game(s, A)
  local h = last(s, "s2", "online.minigolf.hole")
  test.eq({h.hole, h.holes, h.par, h.tee.x, h.cup.x}, {1, 2, 2, 100.0, 110.0})
  local t1, t2 = last(s, "s1", "online.minigolf.turn"), last(s, "s2", "online.minigolf.turn")
  test.eq({t1.you, t2.you, t1.shooter, t1.stroke, t1.ball.x}, {true, false, "Name s1", 1, 100.0})
  test.eq(t1.deadline_ms, 120000, "the first shot leaves time to walk to the tee")
end)

test("only the current shooter's report for the current turn counts", function(s)
  local A = setup(s)
  start_game(s, A)
  local r = putt(s, A, "s2", {x = 105.0, y = 0.0, z = 1.0})
  test.eq({r.ok, r.code}, {false, "stale"}, "not your turn")
  r = putt(s, A, "s1", {x = 105.0, y = 0.0, z = 1.0}, false, {turn = 99})
  test.eq({r.ok, r.code}, {false, "stale"}, "an old turn")
  test.eq(s:export("game", "s1").players[1].strokes[1], 0, "nothing counted")
  test.fails(function() s:command("minigolf-shot", {"s1"}) end, "come from the game", "not from the chat")
end)

test("tee shots go round, then the ball furthest from the cup plays; holing out and the hole's scorecard", function(s)
  local A = setup(s)
  start_game(s, A)
  test.eq(putt(s, A, "s1", {x = 108.0, y = 0.0, z = 1.0}).result.reason, "ok")
  local shot = last(s, "s2", "online.minigolf.shot")
  test.eq({shot.shooter, shot.you, shot.stroke, shot.holed, #shot.path, shot.rest.x}, {"Name s1", false, 1, false, 3, 108.0})
  after_replay(s)
  test.eq(shooter(s, "s1"), "s2", "s2 tees off next")
  putt(s, A, "s2", {x = 104.0, y = 0.0, z = 1.0})
  after_replay(s)
  test.eq(shooter(s, "s1"), "s2", "s2 is further from the cup (6 m against 2 m)")
  local t = last(s, "s1", "online.minigolf.turn")
  test.eq({t.stroke, t.ball.x, #t.balls}, {2, 104.0, 2}, "both balls on the green")
  test.eq(putt(s, A, "s2", {x = 110.1, y = 0.0, z = 0.95}, true).result.holed, true)
  after_replay(s)
  test.eq(putt(s, A, "s1", {x = 110.0, y = 0.1, z = 0.95}, true).result.strokes, 2)
  after_replay(s)
  local card = last(s, "s1", "online.minigolf.scorecard")
  test.eq({card.final, card.hole, card.par, #card.rows}, {false, 1, {2, 3}, 2})
  test.eq({card.rows[1].strokes[1], card.rows[2].strokes[1], card.rows[1].you}, {2, 2, true})
  s:advance(5000)
  local h = last(s, "s1", "online.minigolf.hole")
  test.eq(h.hole, 2)
  test.eq(shooter(s, "s1"), "s2", "the tee order turns one place on each hole")
end)

test("out of the hole: a penalty stroke and the ball goes back", function(s)
  local A = setup(s)
  start_game(s, A)
  local r = putt(s, A, "s1", {x = 105.0, y = 8.0, z = 1.0})
  test.eq(r.result.reason, "out")
  local g = s:export("game", "s1")
  test.eq({g.players[1].strokes[1], g.players[1].ball.x, g.players[1].ball.y}, {2, 100.0, 0.0})
end)

test("implausible reports cost the stroke and leave the ball", function(s)
  local A = setup(s)
  start_game(s, A)
  -- Holed claimed 4 m short of the cup.
  local r = putt(s, A, "s1", {x = 106.0, y = 0.0, z = 1.0}, true)
  test.eq({r.ok, r.result.accepted, r.result.reason}, {true, false, "implausible"})
  local g = s:export("game", "s1")
  test.eq({g.players[1].strokes[1], g.players[1].ball.x, g.players[1].holed}, {1, 100.0, false})
  after_replay(s)
  -- s2: the path does not start at the ball.
  r = putt(s, A, "s2", {x = 105.0, y = 0.0, z = 1.0}, false, {path = {{103.0, 0.0, 1.0}, {105.0, 0.0, 1.0}}})
  test.eq(r.result.reason, "implausible")
  after_replay(s)
  -- s1 standing 20 m from the ball.
  local g2 = s:export("game", "s1")
  r = s:ui("online.minigolf.shot", {turn = g2.turn, path = {{100.0, 0.0, 1.0}, {104.0, 0.0, 1.0}}, holed = false, duration_ms = 400}, "s1")
  test.eq(r.result.reason, "ok", "standing next to it after putt()'s placement")
  after_replay(s)
  local g3 = s:export("game", "s1")
  at(A, "s2", 80.0, 0.0, 1.0)
  r = s:ui("online.minigolf.shot", {turn = g3.turn, path = {{100.0, 0.0, 1.0}, {104.0, 0.0, 1.0}}, holed = false, duration_ms = 400}, "s2")
  test.eq(r.result.reason, "implausible", "the shooter is not at the ball")
  after_replay(s)
  -- s2 again (10 m out against 6 m): a path with more samples than max_path_points.
  local g4 = s:export("game", "s2")
  test.eq(g4.shooter, "s2")
  local path = {{100.0, 0.0, 1.0}}
  for k = 1, 30 do path[#path + 1] = {100.0 + (k % 2) * 0.5, 0.0, 1.0} end
  at(A, "s2", 100.5, 0.0, 1.0)
  r = s:ui("online.minigolf.shot", {turn = g4.turn, path = path, holed = false, duration_ms = 400}, "s2")
  test.eq(r.result.reason, "implausible")
  after_replay(s)
  -- A path through a wall: far off the hole's line.
  local g5 = s:export("game", "s2")
  r = s:ui("online.minigolf.shot", {turn = g5.turn, path = {{100.0, 0.0, 1.0}, {105.0, 20.0, 1.0}, {106.0, 0.0, 1.0}}, holed = false,
                                    duration_ms = 400}, g5.shooter)
  test.eq(r.result.reason, "implausible")
  test.eq(s:export("game", "s1").players[2].strokes[1], 4, "four refused reports: four strokes, the ball still on the tee")
end)

test("a turn that runs out costs a stroke; three in a row and the player is out", function(s)
  local A = setup(s)
  start_game(s, A)
  s:advance(121000)
  local shot = last(s, "s2", "online.minigolf.shot")
  test.eq({shot.reason, shot.shooter, shot.strokes}, {"timeout", "Name s1", 1})
  after_replay(s)
  test.eq(shooter(s, "s1"), "s2")
  putt(s, A, "s2", {x = 109.0, y = 0.0, z = 1.0})
  after_replay(s)
  s:advance(46000)  -- s1 again (furthest): second timeout
  after_replay(s)
  s:advance(46000)  -- third
  s:advance(3000)
  test.eq(A.left[#A.left].reason, "afk")
  test.eq(last(s, "s1", "online.minigolf.ended").reason, "afk")
  test.eq(#s:export("game", "s2").players, 1, "s2 plays on alone")
end)

test("a hole ends for a player at max_strokes (picked up)", function(s)
  local A = setup(s, {max_strokes = 2})
  start_game(s, A)
  putt(s, A, "s1", {x = 101.0, y = 0.0, z = 1.0}); after_replay(s)
  putt(s, A, "s2", {x = 101.0, y = 0.0, z = 1.0}); after_replay(s)
  local r = putt(s, A, "s1", {x = 102.0, y = 0.0, z = 1.0})
  test.eq(r.result.reason, "max")
  test.eq(s:export("game", "s1").players[1].holed, true)
end)

-- ---- the end and the reward --------------------------------------------------------------------

local function play_out(s, A, sessions, strokes)
  -- Every player holes each hole in strokes[session] (1 or 2) putts.
  for hole = 1, 2 do
    local cup = hole == 1 and 110.0 or 130.0
    for _ = 1, 8 do
      local g = s:export("game", sessions[1]) or s:export("game", sessions[2])
      if not g or g.hole ~= hole or not g.shooter then break end
      local who = g.shooter
      local mine
      for _, p in ipairs(g.players) do if p.session == who then mine = p end end
      local holed = mine.strokes[hole] + 1 >= strokes[who]
      putt(s, A, who, {x = holed and cup or cup - 3.0, y = 0.0, z = 1.0}, holed)
      after_replay(s)
    end
    s:advance(5000)
  end
end

test("the final scorecard, places by fewest strokes and one payout each through online.activities", function(s)
  local A = setup(s)
  local iid = start_game(s, A)
  play_out(s, A, {"s1", "s2"}, {s1 = 2, s2 = 1})
  local card = last(s, "s1", "online.minigolf.scorecard")
  test.eq(card.final, true)
  test.eq({card.rows[1].name, card.rows[1].total, card.rows[1].position, card.rows[1].cash}, {"Name s2", 2, 1, 600})
  test.eq({card.rows[2].name, card.rows[2].total, card.rows[2].position, card.rows[2].rp}, {"Name s1", 4, 2, 120})
  test.eq(#A.finished, 2)
  test.eq({A.finished[1].session, A.finished[1].position, A.finished[1].key}, {"s2", 1, "activity:" .. iid .. ":c-s2"})
  test.eq(last(s, "s2", "online.minigolf.ended").reason, "finished")
  test.eq(s:export("game", "s1"), nil, "the game is gone")
  local rec = s:store_get("paid:" .. os.date("!%Y-%m-%d") .. ":acc-s1")
  test.eq({rec.schema, #rec.paid, rec.paid[1]}, {1, 1, iid}, "the account's daily count holds this game")
end)

for _, c in ipairs({{"store.get", 1}, {"store.set", 1}, {"store.set", 2}, {"online.activities.finish_all", 1}}) do
  test("12-24: a game whose payout is cut off at " .. c[1] .. " " .. c[2] .. " (the server's time limit) ends, each paid once", function(s)
    local A = setup(s)
    start_game(s, A)
    s:cut(c[1], c[2])
    play_out(s, A, {"s1", "s2"}, {s1 = 2, s2 = 1})
    s:advance(5000)
    test.eq({#A.finished, A.finished[1].cash, #A.completed}, {2, 600, 1})
    local card = last(s, "s1", "online.minigolf.scorecard")
    test.eq({card.final, card.rows[1].cash}, {true, 600})
    test.eq(s:export("game", "s1"), nil, "nobody is stuck in it")
  end)
end

test("no payout when fewer than two players finish the course", function(s)
  local A = setup(s)
  start_game(s, A)
  s:command("minigolf", {"s2", "leave"})
  test.eq(last(s, "s1", "online.notify").text:find("no reward", 1, true) ~= nil, true)
  play_out(s, A, {"s1", "s2"}, {s1 = 1, s2 = 1})
  test.eq(#A.finished, 0, "nobody is paid")
  test.eq(A.left[#A.left].reason, "minigolf_unpaid")
  test.eq(last(s, "s1", "online.minigolf.scorecard").final, true, "the scorecard still shows")
end)

test("the daily cap: an account with its paid games today plays without a reward; the other is paid", function(s)
  -- M8: per account (another character of the same account does not reset it).
  s:store_set("paid:" .. os.date("!%Y-%m-%d") .. ":acc-s1", {schema = 1, day = os.date("!%Y-%m-%d"), paid = {"older"}})
  local A = setup(s, {daily_paid_games = 1})
  start_game(s, A)
  play_out(s, A, {"s1", "s2"}, {s1 = 1, s2 = 2})
  test.eq(#A.finished, 1)
  test.eq({A.finished[1].session, A.finished[1].position, A.finished[1].cash}, {"s2", 1, 600}, "the paid player gets first place's reward")
  local card = last(s, "s1", "online.minigolf.scorecard")
  test.eq({card.rows[1].name, card.rows[1].position, card.rows[1].cash}, {"Name s1", 1, 0}, "s1 won, unpaid")
  test.eq(last(s, "s1", "online.notify").text:find("paid games today", 1, true) ~= nil, true)
end)

test("a player who leaves mid-game: the game goes on for the others", function(s)
  local A = setup(s)
  start_game(s, A, {"s1", "s2", "s3"})
  test.eq(shooter(s, "s1"), "s1")
  s:command("minigolf", {"s1", "leave"})
  test.eq(shooter(s, "s2"), "s2", "the next player shoots at once")
  test.eq(last(s, "s1", "online.minigolf.ended").reason, "left")
  test.eq(#s:export("game", "s2").players, 2)
end)

-- ---- survey -------------------------------------------------------------------------------------

test("survey: a surveyor records a tee and a cup from the server's pose; the course is offered and printed", function(s)
  local A = setup(s, {surveyors = {"acc-s1"}, courses = {course({holes = {}})}})
  login(s, A, "s1")
  login(s, A, "s2")
  test.fails(function() s:command("minigolf", {"s2", "survey", "test", "1", "tee"}) end, "not-permitted")
  A.poses.s1 = {x = 100.0, y = 0.0, z = 1.0, heading = 90.0}
  s:command("minigolf", {"s1", "survey", "test", "1", "tee"})
  s:advance(1000)
  test.eq(A.n, 0, "a tee alone is not a hole")
  A.poses.s1 = {x = 110.0, y = 0.0, z = 1.0}
  s:command("minigolf", {"s1", "survey", "test", "1", "par", "3"})
  local line = s:command("minigolf", {"s1", "survey", "test", "1", "cup"})
  test.ok(line:find("par = 3", 1, true) and line:find("heading = 90.0", 1, true), line)
  s:advance(1000)
  test.eq(A.n, 1, "now offered")
  local list = s:command("minigolf", {"s1", "survey", "test", "list"})
  test.ok(list:find("^holes = %[") and list:find("x = 110.000", 1, true), list)
end)

test("start: a lobby member starts the countdown early once two players are in", function(s)
  local A = setup(s)
  login(s, A, "s1")
  login(s, A, "s2")
  s:advance(1000)
  s:command("minigolf", {"s1", "join"})
  test.fails(function() s:command("minigolf", {"s1", "start"}) end, "not-enough")
  test.fails(function() s:command("minigolf", {"s2", "start"}) end, "not-found", "not in the lobby")
  s:command("minigolf", {"s2", "join"})
  local r = s:ui("online.minigolf.start", {}, "s2")
  test.eq({r.ok, A.started}, {true, A.last})
end)

-- ---- audit 0.2.40 fixes ---------------------------------------------------------------------------

test("S6/S7: the minigolf activity takes no direct joins and keeps a dropped player's seat", function(s)
  local A = setup(s)
  test.eq({A.type.direct_join, A.type.keep_seat_on_suspend}, {false, true})
end)

test("S7: a reconnected player (new session) takes their turn back", function(s)
  local A = setup(s)
  start_game(s, A)
  test.eq(shooter(s, "s1"), "s1")
  s:emit("session.suspended", {session = "s1", character_id = "c-s1"})
  A.poses.s1b = A.poses.s1
  s:player({session = "s1b", name = "s1b", character_id = "c-s1"})
  s:emit("session.character_activated", {session = "s1b", character_id = "c-s1"})
  test.eq(last(s, "s1b", "online.minigolf.turn").you, true, "the turn is sent to the new session")
  test.eq(shooter(s, "s1b"), "s1b")
  local r = putt(s, A, "s1b", {x = 104.0, y = 0.0, z = 1.0})
  test.eq(r.result.accepted, true, tostring(r.message))
end)

test("M7: tied players share the place and its reward", function(s)
  local A = setup(s)
  start_game(s, A)
  play_out(s, A, {"s1", "s2"}, {s1 = 1, s2 = 1})
  test.eq(#A.finished, 2)
  test.eq({A.finished[1].cash, A.finished[1].place}, {600, 1})
  test.eq({A.finished[2].cash, A.finished[2].place}, {600, 1}, "a tie for first pays first place twice")
  local card = last(s, "s1", "online.minigolf.scorecard")
  test.eq({card.rows[1].position, card.rows[2].position, card.rows[2].cash}, {1, 1, 600})
end)
