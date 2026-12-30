-- Tests of online.pool: sixm-server --test-resource server/examples/online.pool
-- (or lua5.4 sdk/lua/sixm_test.lua server/examples/online.pool).

local R = dofile("rules.lua")

-- ---- the 8-ball rules on their own ------------------------------------------------------------------------------------

local function game(shooter) return R.new_game(shooter or 1) end
local function after_break(shooter)  -- the break done: nothing potted, `shooter` to play an open table
  local g = game(3 - (shooter or 1))
  R.apply(g, {pocketed = {}, first_hit = 1})
  return g
end

test("a new rack: every ball on, an open table, the breaker to shoot", function()
  local g = game(2)
  for b = 0, 15 do test.ok(g.on[b], "ball " .. b) end
  test.eq(g.shooter, 2)
  test.eq(R.target(g, 1), "open")
  test.eq(R.remaining(g, "solids"), 7)
  test.eq(R.remaining(g, "stripes"), 7)
  test.eq({R.group_of(0), R.group_of(1), R.group_of(7), R.group_of(8), R.group_of(9), R.group_of(15)},
          {"cue", "solids", "solids", "eight", "stripes", "stripes"})
end)

test("the break: an object ball down keeps the turn and assigns no group", function()
  local g = game(1)
  local r = R.apply(g, {pocketed = {3, 12}, first_hit = 1})
  test.eq({r.foul, r.continues, r.assigned, r.next}, {nil, true, nil, 1})
  test.eq(g.groups, {})
  test.ok(not g.on[3] and not g.on[12])
  test.ok(not g.break_shot)
end)

test("the break: nothing down passes the turn without a foul", function()
  local g = game(1)
  local r = R.apply(g, {pocketed = {}, first_hit = 1})
  test.eq({r.foul, r.continues, r.next}, {nil, false, 2})
  test.eq(g.fouls, {0, 0})
end)

test("the 8 on the break goes back on the table and loses nothing", function()
  local g = game(1)
  local r = R.apply(g, {pocketed = {8}, first_hit = 1})
  test.ok(r.respot_eight)
  test.ok(g.on[8])
  test.eq({r.winner, r.continues, r.next}, {nil, false, 2})
  g = game(1)
  r = R.apply(g, {pocketed = {8, 5}, first_hit = 1})
  test.eq({r.winner, r.continues, r.next}, {nil, true, 1}, "another ball down keeps the turn")
end)

test("a scratch on the break is a foul; the cue ball comes back", function()
  local g = game(1)
  local r = R.apply(g, {pocketed = {0, 4}, first_hit = 1})
  test.eq({r.foul, r.continues, r.respot_cue, r.next}, {"scratch", false, true, 2})
  test.ok(g.on[0], "the cue ball stays in play")
  test.ok(not g.on[4], "a ball potted on a foul stays down")
  test.eq(g.fouls, {1, 0})
end)

test("an open table: only solids down gives the shooter solids", function()
  local g = after_break(1)
  local r = R.apply(g, {pocketed = {2, 6}, first_hit = 2})
  test.eq({r.assigned, r.continues, r.next}, {"solids", true, 1})
  test.eq(g.groups, {"solids", "stripes"})
  test.eq(R.target(g, 1), "solids")
  test.eq(R.target(g, 2), "stripes")
  test.eq(R.remaining(g, "solids"), 5)
end)

test("an open table: stripes for the second player too", function()
  local g = after_break(2)
  local r = R.apply(g, {pocketed = {11}, first_hit = 11})
  test.eq({r.assigned, r.next}, {"stripes", 2})
  test.eq(g.groups, {"solids", "stripes"})
end)

test("an open table: both groups down keeps it open and the turn", function()
  local g = after_break(1)
  local r = R.apply(g, {pocketed = {1, 9}, first_hit = 1})
  test.eq({r.assigned, r.continues, r.next}, {nil, true, 1})
  test.eq(g.groups, {})
end)

test("an open table: a foul assigns no group", function()
  local g = after_break(1)
  local r = R.apply(g, {pocketed = {0, 3}, first_hit = 3})
  test.eq({r.foul, r.assigned, r.next}, {"scratch", nil, 2})
  test.eq(g.groups, {})
end)

test("own ball down continues; only the opponent's passes the turn without a foul", function()
  local g = after_break(1)
  R.apply(g, {pocketed = {1}, first_hit = 1})
  local r = R.apply(g, {pocketed = {2}, first_hit = 2})
  test.eq({r.continues, r.next}, {true, 1})
  r = R.apply(g, {pocketed = {10}, first_hit = 3})
  test.eq({r.foul, r.continues, r.next}, {nil, false, 2})
  test.ok(not g.on[10], "the opponent's ball stays down")
  test.eq(R.remaining(g, "stripes"), 6)
end)

test("nothing hit is a foul", function()
  local g = after_break(1)
  local r = R.apply(g, {pocketed = {}, first_hit = -1})
  test.eq({r.foul, r.next}, {"no_contact", 2})
end)

test("wrong ball first is a foul only with the first contact rule", function()
  local g = after_break(1)
  R.apply(g, {pocketed = {1}, first_hit = 1})  -- solids
  local snapshot = {}
  for b = 0, 15 do snapshot[b] = g.on[b] end
  local r = R.apply(g, {pocketed = {2}, first_hit = 9}, {first_contact = true})
  test.eq({r.foul, r.continues, r.next}, {"wrong_ball", false, 2})
  test.ok(not g.on[2], "the ball stays down")
  local h = after_break(1)
  R.apply(h, {pocketed = {1}, first_hit = 1})
  r = R.apply(h, {pocketed = {2}, first_hit = 9}, {first_contact = false})
  test.eq({r.foul, r.continues}, {nil, true}, "without the rule the shot counts")
  r = R.apply(h, {pocketed = {}}, {first_contact = true})
  test.eq(r.foul, nil, "an unknown first ball is never a foul")
end)

test("an open table: hitting the 8 first is a foul after the break", function()
  local g = after_break(1)
  local r = R.apply(g, {pocketed = {}, first_hit = 8}, {first_contact = true})
  test.eq(r.foul, "wrong_ball")
  local b = game(1)
  r = R.apply(b, {pocketed = {}, first_hit = 8}, {first_contact = true})
  test.eq(r.foul, nil, "not on the break")
end)

test("the 8 before your group is down loses", function()
  local g = after_break(1)
  R.apply(g, {pocketed = {1}, first_hit = 1})
  local r = R.apply(g, {pocketed = {8}, first_hit = 2})
  test.eq({r.winner, r.reason}, {2, "eight_early"})
  test.eq(g.winner, 2)
  test.fails(function() R.apply(g, {pocketed = {}}) end, "over")
end)

test("the 8 on an open table after the break loses", function()
  local g = after_break(1)
  local r = R.apply(g, {pocketed = {8}, first_hit = 8})
  test.eq({r.winner, r.reason}, {2, "eight_early"})
end)

test("your last ball and the 8 in one shot loses", function()
  local g = after_break(1)
  R.apply(g, {pocketed = {1, 2, 3, 4, 5, 6}, first_hit = 1})
  local r = R.apply(g, {pocketed = {7, 8}, first_hit = 7})
  test.eq({r.winner, r.reason}, {2, "eight_early"})
end)

test("the 8 after your group wins; with a scratch it loses", function()
  local g = after_break(1)
  R.apply(g, {pocketed = {1, 2, 3, 4, 5, 6, 7}, first_hit = 1})
  test.eq(R.target(g, 1), "eight")
  test.eq(R.target(g, 2), "stripes")
  local snap = {}
  for b = 0, 15 do snap[b] = g.on[b] end
  local r = R.apply(g, {pocketed = {8}, first_hit = 8}, {first_contact = true})
  test.eq({r.winner, r.reason, r.foul}, {1, "eight", nil})

  local h = after_break(1)
  R.apply(h, {pocketed = {1, 2, 3, 4, 5, 6, 7}, first_hit = 1})
  r = R.apply(h, {pocketed = {8, 0}, first_hit = 8})
  test.eq({r.winner, r.reason, r.foul}, {2, "eight_foul", "scratch"})

  local w = after_break(1)
  R.apply(w, {pocketed = {1, 2, 3, 4, 5, 6, 7}, first_hit = 1})
  r = R.apply(w, {pocketed = {8}, first_hit = 12}, {first_contact = true})
  test.eq({r.winner, r.reason, r.foul}, {2, "eight_foul", "wrong_ball"}, "hitting a stripe first, then the 8 drops")
end)

test("on the 8: anything else first is a foul, a miss passes the turn", function()
  local g = after_break(1)
  R.apply(g, {pocketed = {1, 2, 3, 4, 5, 6, 7}, first_hit = 1})
  local r = R.apply(g, {pocketed = {}, first_hit = 9}, {first_contact = true})
  test.eq({r.foul, r.next}, {"wrong_ball", 2})
  r = R.apply(g, {pocketed = {}, first_hit = 9})  -- player 2's miss
  test.eq({r.foul, r.next}, {nil, 1})
  r = R.apply(g, {pocketed = {}, first_hit = 8})
  test.eq({r.foul, r.continues, r.next}, {nil, false, 2}, "touching the 8 without potting it")
end)

test("check refuses reports that cannot be true", function()
  local g = after_break(1)
  R.apply(g, {pocketed = {3}, first_hit = 3})
  test.eq(R.check(g, {pocketed = {3}}), "ball 3 was not on the table")
  test.eq(R.check(g, {pocketed = {4, 4}}), "ball 4 pocketed twice")
  test.eq(R.check(g, {pocketed = {16}}), "ball 16 does not exist")
  test.eq(R.check(g, {pocketed = {1.5}}), "ball 1.5 does not exist")
  test.eq(R.check(g, {pocketed = {}, first_hit = 0}), "first ball hit is not a ball")
  test.eq(R.check(g, {pocketed = {}, first_hit = 3}), "first ball hit was not on the table")
  test.eq(R.check(g, {pocketed = {5}, first_hit = -1}), "balls pocketed with nothing hit")
  test.eq(R.check(g, {pocketed = {0}, first_hit = -1}), nil, "a scratch with nothing hit can happen")
  test.eq(R.check(g, {}), "no pocketed list")
  test.eq(R.check(g, {pocketed = {5}, first_hit = 5}), nil)
  test.fails(function() R.apply(g, {pocketed = {3}}) end, "not on the table")
end)

test("running out of time is a foul and passes the turn; a forfeit names the winner", function()
  local g = after_break(1)
  local r = R.lose_turn(g, "time")
  test.eq({r.foul, r.next}, {"time", 2})
  test.eq(g.fouls, {1, 0})
  R.forfeit(g, 2, "conceded")
  test.eq({g.winner, g.reason}, {1, "conceded"})
  R.forfeit(g, 1, "forfeit")
  test.eq(g.winner, 1, "a decided game stays decided")
end)

test("consecutive fouls are counted per player and reset by a good shot", function()
  local g = after_break(1)
  R.apply(g, {pocketed = {}, first_hit = -1})  -- 1 fouls
  R.apply(g, {pocketed = {}, first_hit = 2})   -- 2 misses
  R.apply(g, {pocketed = {}, first_hit = -1})  -- 1 fouls
  test.eq(g.consecutive, {2, 0})
  R.apply(g, {pocketed = {}, first_hit = 2})
  R.apply(g, {pocketed = {}, first_hit = 2})
  test.eq(g.consecutive, {0, 0})
end)

local shape = {half_length = 1.0, half_width = 0.5, radius = 0.028575, tolerance = 0.06, overlap = 0.012}
local function grid(on)
  local p = {}
  for b = 0, 15 do if on == nil or on[b] then p[b] = {-0.8 + (b % 8) * 0.2, -0.3 + (b // 8) * 0.3} end end
  return p
end
local function all_on() local on = {}; for b = 0, 15 do on[b] = true end; return on end

test("check_layout: on the cloth, apart, every ball placed", function()
  local on = all_on()
  test.eq(R.check_layout(grid(), on, shape), nil)
  local p = grid(); p[3] = {1.2, 0}
  test.eq(R.check_layout(p, on, shape), "ball 3 is off the table")
  p = grid(); p[4] = {0, 0.6}
  test.eq(R.check_layout(p, on, shape), "ball 4 is off the table")
  p = grid(); p[5] = {1.05, 0}; p[13] = nil; on[13] = false
  test.eq(R.check_layout(p, on, shape), nil, "on the cushion's lip is still on")
  p = grid(); p[6] = {p[7][1] + 0.03, p[7][2]}
  test.eq(R.check_layout(p, all_on(), shape), "balls 6 and 7 overlap")
  p = grid(); p[6] = {p[7][1] + 0.047, p[7][2]}
  test.eq(R.check_layout(p, all_on(), shape), nil, "touching balls are fine")
  p = grid(); p[9] = nil
  test.eq(R.check_layout(p, all_on(), shape), "ball 9 has no position")
  p = grid(); p[9] = {0 / 0, 0}
  test.eq(R.check_layout(p, all_on(), shape), "ball 9 has no position")
end)

test("free_spot: the head spot, or the nearest free place along the table", function()
  test.eq(R.free_spot({}, 0, -0.5, -1, 0.028575, 1.0), {-0.5, 0.0})
  local spot = R.free_spot({[3] = {-0.5, 0.0}}, 0, -0.5, -1, 0.028575, 1.0)
  test.ok(spot[1] < -0.5 - 0.05, "moved away from the ball on the spot")
  test.eq(spot[2], 0.0)
  spot = R.free_spot({[0] = {-0.5, 0.0}}, 0, -0.5, -1, 0.028575, 1.0)
  test.eq(spot, {-0.5, 0.0}, "the ball itself is not in its way")
end)

test("a whole game: break, groups, fouls and the 8", function()
  local g = game(1)
  local plays = {
    {{5}, 1, {next = 1}},              -- break: a solid down, no group yet
    {{}, 2, {next = 2}},               -- miss
    {{9, 10}, 9, {next = 2, assigned = "stripes"}},
    {{0}, 11, {next = 1, foul = "scratch"}},
    {{1, 2, 3}, 1, {next = 1}},
    {{4, 6, 7}, 4, {next = 1}},
    {{8}, 8, {winner = 1, reason = "eight"}},
  }
  for i, p in ipairs(plays) do
    local r = R.apply(g, {pocketed = p[1], first_hit = p[2]}, {first_contact = true})
    for k, v in pairs(p[3]) do test.eq(r[k], v, "shot " .. i .. " " .. k) end
  end
  test.eq(g.shots, 7)
  test.eq(g.fouls, {0, 1})
end)

-- ---- the resource ---------------------------------------------------------------------------------------------------

local TABLE = {x = 100.0, y = 200.0, z = 10.0}
local function server(s, opts)
  opts = opts or {}
  local poses = {}
  local grants, completed, created = {}, {}, {}
  s.poses, s.grants, s.completed, s.created, s.busy = poses, grants, completed, created, {}
  -- A fake online.activities: instances, joins (a player in another activity is "busy"), finish shares, completion.
  local n = 0
  s:dependency("online.activities", {exports = {
    register_type = function(def) s.registered = def; return true end,
    create = function(type_id, o) n = n + 1; local id = "act" .. n; created[#created + 1] = {id = id, type = type_id, opts = o}; return id end,
    join = function(iid, session)
      if s.busy[session] then error("busy: leave your current activity first", 0) end
      s.joined = s.joined or {}
      s.joined[#s.joined + 1] = {iid, session}
      return {instance_id = iid}
    end,
    finish = function(iid, character, info)
      if s.fail_finish then error("invalid: activity " .. iid .. " is not running (lobby)", 0) end
      grants[#grants + 1] = {instance = iid, character_id = character, cash = info.cash, rp = info.rp}
      return {position = #grants, cash = info.cash, rp = info.rp}
    end,
    finish_all = function(iid, list)
      if s.fail_finish then error("invalid: activity " .. iid .. " is not running (lobby)", 0) end
      if s.due == iid then return true end
      s.due = iid
      for _, f in ipairs(list) do grants[#grants + 1] = {instance = iid, character_id = f.character_id, cash = f.cash, rp = f.rp} end
      completed[#completed + 1] = {iid, "finished"}
      return true
    end,
    complete = function(iid, reason) completed[#completed + 1] = {iid, reason}; return {reason = reason} end,
    activity_of = function(character) return s.in_activity and s.in_activity[character] or nil end,
  }})
  s:stub("world.player_pose", function(q) return poses[q.session] end, "world.read")
  s:stub("instances.of", function(q) return {instance = opts.instance and opts.instance(q.character_id) or "w1"} end, "instances.read")
  s:stub("session.get", function(q) return {account_id = "acc-" .. q.session, display_name = "Player " .. q.session} end, "sessions.read")
  local cfg = {tables = {{id = "bar", name = "Bar table", slot = 3, model = "prop_am_pool_table_01a", x = TABLE.x, y = TABLE.y, z = TABLE.z, heading = 90.0}}}
  for k, v in pairs(opts.table or {}) do cfg.tables[1][k] = v end  -- the table's door and the like
  if opts.shipped then cfg = {} end  -- config.toml's own tables
  cfg.auto_start = false  -- the tests of auto-start turn it on (config)
  for k, v in pairs(opts.config or {}) do cfg[k] = v end
  s:config(cfg)
  for _, id in ipairs(opts.players or {"s1", "s2"}) do
    s:player({session = id, character_id = "c" .. id, account_id = "acc-" .. id})
    poses[id] = {x = TABLE.x + 1, y = TABLE.y, z = TABLE.z, world = "1"}
  end
  s:start()
  for _, id in ipairs(opts.players or {"s1", "s2"}) do
    s:emit("session.character_activated", {session = id, character_id = "c" .. id, account_id = "acc-" .. id, name = id})
  end
  return s
end

local function last(s, session, name)
  local list = s:messages({to = session, name = name or "online.pool.match"})
  return list[#list] and list[#list].data
end

local function start_match(s)
  local a = s:ui("online.pool.join", {}, "s1")
  test.eq(a.ok, true, "first player joins")
  test.eq(a.result.state, "waiting")
  local b = s:ui("online.pool.join", {}, "s2")
  test.eq(b.ok, true, "second player joins")
  test.eq(b.result.state, "playing")
  return last(s, "s1")
end

local function shooter(s)
  local d = last(s, "s1")
  local you1 = d.you
  return (d.shooter == you1) and "s1" or (s.other or "s2"), d  -- s.other: s2's session after a reconnect
end

-- One shot by whoever's turn it is: pocketed balls and the first ball hit. Returns the result reply.
local function shoot(s, pocketed, first, positions)
  local who, d = shooter(s)
  local n = d.serial + 1
  local st = s:ui("online.pool.strike", {serial = n, angle = 30, power = 0.6, spin = 0, ox = 0, oy = 0}, who)
  test.eq(st.ok, true, "strike: " .. tostring(st.message))
  s:advance(1000)
  local down = {}
  for _, b in ipairs(pocketed) do down[b] = true end
  local pos = {}
  local p = positions or grid()
  for b = 0, 15 do
    local q = p[b] or {0, 0}
    pos[#pos + 1] = q[1]
    pos[#pos + 1] = q[2]
  end
  local r = s:ui("online.pool.result", {serial = n, pos = pos, pocketed = pocketed, first_hit = first}, who)
  return r, who
end

test("two players at a table: the first waits, the second starts the match", function(s)
  server(s)
  local d = start_match(s)
  test.eq(d.state, "playing")
  test.eq(d.phase, "aiming")
  test.eq(d.rack, true)
  test.eq(d.on, 0xFFFF)
  test.eq(d.table.id, "bar")
  test.eq(d.table.key, "85D0327384C390FC")
  test.eq(d.table.heading, 90.0)
  test.eq(#d.pos, 32)
  test.eq(d.players[1].name, "Player s1")
  test.eq(d.players[2].name, "Player s2")
  test.ok(d.shooter == 1 or d.shooter == 2)
  test.eq(d.you, 1)
  test.eq(last(s, "s2").you, 2)
  test.ok(d.turn_ms > 0 and d.turn_ms <= 60000)
  test.eq(s:export("matches")[1].state, "playing")
end)

test("the same account cannot take both seats", function(s)
  local poses = {}
  s:stub("world.player_pose", function(q) return poses[q.session] end, "world.read")
  s:stub("instances.of", function() return {instance = "w1"} end, "instances.read")
  s:stub("session.get", function() return {account_id = "acc-same", display_name = "Twin"} end, "sessions.read")
  s:dependency("online.activities", {exports = {register_type = function() return true end, create = function() return "a1" end,
    join = function() return {} end, complete = function() return {} end}})
  s:config({tables = {{id = "bar", model = "prop_am_pool_table_01a", x = 0.0, y = 0.0, z = 0.0}}})
  for _, id in ipairs({"s1", "s2"}) do
    s:player({session = id, character_id = "c" .. id, account_id = "acc-same"})
    poses[id] = {x = 1, y = 0, z = 0}
  end
  s:start()
  for _, id in ipairs({"s1", "s2"}) do
    s:emit("session.character_activated", {session = id, character_id = "c" .. id, account_id = "acc-same"})
  end
  test.eq(s:ui("online.pool.join", {}, "s1").ok, true)
  local r = s:ui("online.pool.join", {}, "s2")
  test.eq({r.ok, r.code}, {false, "already"})
end)

test("joining needs a character and the player at the table", function(s)
  server(s)
  s.poses.s1 = {x = TABLE.x + 10, y = TABLE.y, z = TABLE.z}
  local r = s:ui("online.pool.join", {}, "s1")
  test.eq({r.ok, r.code}, {false, "not_found"})
  r = s:ui("online.pool.join", {table = "bar"}, "s1")
  test.eq({r.ok, r.code}, {false, "too_far"})
  s.poses.s1 = {x = TABLE.x, y = TABLE.y, z = TABLE.z + 6}
  r = s:ui("online.pool.join", {table = "bar"}, "s1")
  test.eq({r.ok, r.code}, {false, "too_far"}, "a floor above is not at the table")
  s:player({session = "s9", character_id = nil})
  r = s:ui("online.pool.join", {}, "s9")
  test.eq({r.ok, r.code}, {false, "no_character"})
end)

test("a table the game finds is a claim until a second account's game reports it; then it is kept and on the map", function(s)
  server(s)
  s.poses.s1 = {x = 500.0, y = 600.0, z = 5.0}
  s:clear_messages()
  local r = s:ui("online.pool.join", {x = 501.2, y = 600.4, z = 5.0, heading = -30.0, model = "prop_am_pool_table_03a"}, "s1")
  test.eq(r.ok, true, tostring(r.message))
  test.eq(r.result.table.id, "t501_600")
  test.eq(r.result.table.key, "301C91A7E61709BC")
  test.eq(r.result.state, "waiting", "an unconfirmed table can be played at")
  local saved = s:store_get("table:t501_600")
  test.eq({saved.model, saved.source, saved.heading, saved.confirmed, saved.found_by}, {"prop_am_pool_table_03a", "found", -30.0, false, "acc-s1"})
  test.ok(s.store["table:t501_600"].expires, "kept only for unconfirmed_ttl_h")
  test.eq(last(s, "s2", "online.blips"), nil, "not on anyone's map yet")
  -- The same table again (another account's game, a little off): no second table, and now it is confirmed.
  s.poses.s2 = {x = 500.5, y = 600.0, z = 5.0}
  r = s:ui("online.pool.join", {x = 501.0, y = 600.0, z = 5.1, heading = -30.0, model = "prop_am_pool_table_03a"}, "s2")
  test.eq(r.result.state, "playing")
  test.eq(#s:export("tables"), 2)
  saved = s:store_get("table:t501_600")
  test.eq({saved.confirmed, saved.confirmers}, {true, {"acc-s1", "acc-s2"}})
  test.eq(s.store["table:t501_600"].expires, nil, "kept for good")
  local blips = last(s, "s2", "online.blips")
  test.eq(blips.layer, "pool")
  test.eq(#blips.blips, 2)
  test.eq(blips.blips[2].kind, "pool")
end)

test("S8: one player's game cannot fill the map with fake tables", function(s)
  server(s, {config = {max_found_per_account = 2, unconfirmed_ttl_h = 0.02}})  -- 72 s
  local function report(session, x)
    s.poses[session] = {x = x, y = 600.0, z = 5.0}
    local r = s:ui("online.pool.join", {x = x, y = 600.0, z = 5.0, model = "prop_am_pool_table_01a"}, session)
    if r.ok then s:ui("online.pool.leave", {}, session) end
    return r
  end
  test.eq(report("s1", 500).ok, true)
  test.eq(report("s1", 520).ok, true)
  local r = report("s1", 540)
  test.eq({r.ok, r.code}, {false, "full"}, "a cap per account and day")
  test.eq(#s:export("tables"), 3)
  for _, b in ipairs(s:messages({name = "online.blips"})) do test.eq(#b.data.blips, 1, "only the listed table is on any map") end
  s:advance(75000)
  test.eq(#s:export("tables"), 1, "unconfirmed tables expire")
  test.eq(s:store_get("table:t500_600"), nil, "and leave the store")
  local found = false
  for _, l in ipairs(s.logs) do if l.text:find("reported at", 1, true) and l.text:find("acc-s1", 1, true) then found = true end end
  test.ok(found, "the log names the reporting account")
end)

test("S8: unconfirmed tables are capped server-wide; a second report by the same account confirms nothing", function(s)
  server(s, {players = {"s1", "s2", "s3"}, config = {max_unconfirmed = 2}})
  local function report(session, x)
    s.poses[session] = {x = x, y = 600.0, z = 5.0}
    local r = s:ui("online.pool.join", {x = x, y = 600.0, z = 5.0, model = "prop_am_pool_table_01a"}, session)
    if r.ok then s:ui("online.pool.leave", {}, session) end
    return r
  end
  test.eq(report("s1", 500).ok, true)
  test.eq(report("s1", 500).ok, true, "the same table again")
  test.eq(s:store_get("table:t500_600").confirmed, false, "the same account cannot confirm its own claim")
  test.eq(report("s2", 520).ok, true)
  local r = report("s3", 540)
  test.eq({r.ok, r.code}, {false, "full"}, "max_unconfirmed")
  s.poses.s2 = {x = 500.0, y = 600.0, z = 5.0}
  r = s:ui("online.pool.join", {x = 500.0, y = 600.0, z = 5.0, model = "prop_am_pool_table_03a"}, "s2")
  test.eq({r.ok, r.code}, {false, "invalid"}, "a different model where a table already is")
end)

test("S8: operators list, confirm and remove found tables", function(s)
  server(s)
  s.poses.s1 = {x = 500.0, y = 600.0, z = 5.0}
  s:ui("online.pool.join", {x = 500.0, y = 600.0, z = 5.0, model = "prop_am_pool_table_01a"}, "s1")
  test.ok(s:command("pool-table", {"list"}):find("t500_600 prop_am_pool_table_01a 500.0 600.0 5.0 found unconfirmed by acc-s1", 1, true))
  test.eq(s:command("pool-table", {"confirm", "t500_600"}), "confirmed t500_600")
  test.eq(#last(s, "s2", "online.blips").blips, 2)
  test.fails(function() s:command("pool-table", {"remove", "bar"}) end, "invalid", "config tables stay in config")
  test.eq(s:command("pool-table", {"remove", "t500_600"}), "removed t500_600")
  test.eq(s:store_get("table:t500_600"), nil)
  test.eq(#last(s, "s2", "online.blips").blips, 1)
end)

test("a found table must be a pool table at the player", function(s)
  server(s)
  local r = s:ui("online.pool.join", {x = TABLE.x, y = TABLE.y, z = TABLE.z, model = "prop_am_sofa_01a"}, "s1")
  test.eq({r.ok, r.code}, {false, "invalid"})
  r = s:ui("online.pool.join", {x = TABLE.x + 30, y = TABLE.y, z = TABLE.z, model = "prop_am_pool_table_01a"}, "s1")
  test.eq({r.ok, r.code}, {false, "too_far"})
  r = s:ui("online.pool.join", {x = 0 / 0, y = TABLE.y, z = TABLE.z, model = "prop_am_pool_table_01a"}, "s1")
  test.eq({r.ok, r.code}, {false, "invalid"})
  -- The known table, reported by the game: joins it.
  r = s:ui("online.pool.join", {x = TABLE.x + 0.3, y = TABLE.y, z = TABLE.z, heading = 90.0, model = "prop_am_pool_table_01a"}, "s1")
  test.eq(r.result.table.id, "bar")
end)

test("discovery off: only listed tables", function(s)
  server(s, {config = {discovery = false}})
  s.poses.s1 = {x = 500.0, y = 600.0, z = 5.0}
  local r = s:ui("online.pool.join", {x = 500.0, y = 600.0, z = 5.0, model = "prop_am_pool_table_01a"}, "s1")
  test.eq({r.ok, r.code}, {false, "not_found"})
end)

-- ---- pool hall doors --------------------------------------------------------------------------------------------------
local DOOR = {entrance = {x = 130.0, y = 200.0, z = 3.0, heading = 270.0}, inside = {x = 101.5, y = 200.0, z = 11.0, heading = 90.0}}

test("doors: a player near a table's entrance gets its door; one far away gets none", function(s)
  server(s, {table = {entrance = DOOR.entrance, inside = DOOR.inside}, config = {unsurveyed_doors = true}})
  s.poses.s1 = {x = 129.0, y = 201.0, z = 3.0}
  s.poses.s2 = {x = 900.0, y = 900.0, z = 3.0}
  s:advance(600)
  local d = last(s, "s1", "online.pool_door")
  test.eq({d.table, d.label, d.interior}, {"bar", "Pool hall", false})
  test.eq(d.entrance, DOOR.entrance)
  test.eq(d.inside, DOOR.inside)
  test.eq(d.move, nil, "no move: the player walks through")
  test.eq(last(s, "s2", "online.pool_door"), {}, "nobody near: no door")
  local n = #s:messages({to = "s1", name = "online.pool_door"})
  s:advance(2000)
  test.eq(#s:messages({to = "s1", name = "online.pool_door"}), n, "sent once while it stays the same")
  s.poses.s1 = {x = 900.0, y = 900.0, z = 3.0}
  s:advance(600)
  test.eq(last(s, "s1", "online.pool_door"), {}, "walked away: the door goes")
  test.eq(s:ui("online.pool.get", {}, "s1").result.tables[1].door, true, "the table list says it has a door")
end)

test("doors: inside the room the same door shows (to leave by)", function(s)
  server(s, {table = {entrance = DOOR.entrance, inside = DOOR.inside, interior = true}, config = {unsurveyed_doors = true}})
  s.poses.s1 = {x = 101.5, y = 200.0, z = 11.0}
  s:advance(600)
  local d = last(s, "s1", "online.pool_door")
  test.eq({d.table, d.interior}, {"bar", true})
  test.eq(s:ui("online.pool.join", {}, "s1").ok, true, "Play Here works from the inside point")
end)

test("doors: candidates from the map data only with unsurveyed_doors", function(s)
  server(s, {table = {entrance = DOOR.entrance, inside = DOOR.inside}, config = {unsurveyed_doors = false}})
  s.poses.s1 = {x = 129.0, y = 201.0, z = 3.0}
  s:advance(600)
  test.eq(last(s, "s1", "online.pool_door"), {}, "a candidate is not offered")
  test.ok(s:command("pool-table", {"doors"}):find("NOT OFFERED", 1, true))
end)

test("doors: the shipped candidates (bk_1, ds_1, ds_2, ds_4, ds_5) load and reach the right table", function(s)
  server(s, {shipped = true, config = {unsurveyed_doors = true}})
  test.ok(s:command("pool-table", {"doors"}):find("ds_2: candidate from map data; entrance {x = -1053.50", 1, true))
  s.poses.s1 = {x = -1053.5, y = -1363.5, z = 3.3}
  s.poses.s2 = {x = -29.0, y = -940.9, z = 3.7}
  s:advance(600)
  test.eq(last(s, "s1", "online.pool_door").table, "ds_2")
  local bk = last(s, "s2", "online.pool_door")
  test.eq({bk.table, bk.interior, bk.inside.z}, {"bk_1", true, 189.35}, "the penthouse 186 m above its street door")
  s.poses.s1 = {x = -598.7, y = -794.2, z = 3.1}
  s:advance(600)
  local first = last(s, "s1", "online.pool_door").table
  test.ok(first == "ds_4" or first == "ds_5", "the shared street door of ds_4 and ds_5")
  s.poses.s1 = {x = -621.1, y = -797.7, z = 34.4}
  s:advance(600)
  test.eq(last(s, "s1", "online.pool_door").table, "ds_4", "beside ds_4: its door")
  s.poses.s1 = {x = -617.2, y = -795.9, z = 34.4}
  s:advance(600)
  test.eq(last(s, "s1", "online.pool_door").table, "ds_5", "beside ds_5 (4 m on): its own door to leave by")
  test.eq(s:ui("online.pool.join", {table = "ds_5"}, "s1").ok, true, "and Play Here works there")
end)

test("doors: the street entrance is on the map too, once per shared door; a candidate only with unsurveyed_doors", function(s)
  server(s, {shipped = true, config = {unsurveyed_doors = true}})
  local b = last(s, "s1", "online.blips")
  local by = {}
  for _, x in ipairs(b.blips) do by[x.id] = x end
  test.ok(by.ds_4 and by.ds_5, "the tables keep their blips")
  local e = by["door:ds_4"]
  test.eq({e and e.kind, e and e.x, e and e.y, e and e.z}, {"pool", -598.66, -794.25, 3.10}, "ds_4's street door")
  test.eq(by["door:ds_5"], nil, "ds_5 shares that street door: one blip")
  for _, id in ipairs({"door:bk_1", "door:ds_1", "door:ds_2"}) do test.ok(by[id], id) end
  local doors = 0
  for _, x in ipairs(b.blips) do if x.id:sub(1, 5) == "door:" then doors = doors + 1 end end
  test.eq(doors, 4)
end)

test("doors: no entrance blip for a candidate door without unsurveyed_doors", function(s)
  server(s, {table = {entrance = DOOR.entrance, inside = DOOR.inside}, config = {unsurveyed_doors = false}})
  test.eq(#last(s, "s1", "online.blips").blips, 0, "neither the door nor the table behind it (0.2.43: no blip for a table no one can reach)")
end)

test("doors: an offered door's entrance blip", function(s)
  server(s, {table = {entrance = DOOR.entrance, inside = DOOR.inside}, config = {unsurveyed_doors = true}})
  local b = last(s, "s1", "online.blips").blips
  test.eq(#b, 2)
  test.eq({b[2].id, b[2].x, b[2].y}, {"door:bar", 130.0, 200.0})
end)

test("doors = false: no door is sent", function(s)
  server(s, {table = {entrance = DOOR.entrance, inside = DOOR.inside}, config = {doors = false}})
  s.poses.s1 = {x = 129.0, y = 201.0, z = 3.0}
  s:advance(600)
  test.eq(last(s, "s1", "online.pool_door"), nil)
end)

test("doors: a surveyed door in config is offered without unsurveyed_doors", function(s)
  server(s, {table = {entrance = DOOR.entrance, inside = DOOR.inside, door_surveyed = true}, config = {unsurveyed_doors = false}})
  s.poses.s1 = {x = 129.0, y = 201.0, z = 3.0}
  s:advance(600)
  test.eq(last(s, "s1", "online.pool_door").table, "bar")
end)

test("doors: surveyors record the entrance and the inside where they stand; kept over config.toml", function(s)
  server(s, {config = {surveyors = {"acc-s1"}, unsurveyed_doors = false}})
  local ok, err = s:try_command("pool", {"s2", "survey", "bar", "entrance"})
  test.eq(ok, false)
  test.ok(tostring(err):find("not-permitted", 1, true), tostring(err))
  s.poses.s1 = {x = 131.25, y = 199.5, z = 3.25, heading = 265.0}
  local line = s:command("pool", {"s1", "survey", "bar", "entrance"})
  test.eq(line, '[[tables]] id = "bar": entrance = {x = 131.25, y = 199.50, z = 3.25, heading = 265.0}  # and door_surveyed = true  (the door needs both points)')
  s.poses.s1 = {x = 110.0, y = 200.0, z = 10.0}
  ok, err = s:try_command("pool", {"s1", "survey", "bar", "inside"})
  test.eq(ok, false, "the inside point must be where Play Here works")
  test.ok(tostring(err):find("too-far", 1, true), tostring(err))
  s.poses.s1 = {x = 101.0, y = 201.0, z = 11.0, heading = 90.0}
  line = s:command("pool", {"s1", "survey", "bar", "inside"})
  test.ok(line:find('inside = {x = 101.00, y = 201.00, z = 11.00, heading = 90.0}', 1, true), line)
  test.eq(s:store_get("door:bar").entrance, {x = 131.25, y = 199.5, z = 3.25, heading = 265.0})
  s:advance(600)
  local d = last(s, "s1", "online.pool_door")
  test.eq(d.entrance.x, 131.25, "the surveyed door is offered at once")
  test.ok(s:command("pool", {"s1", "survey"}):find("nearest table bar", 1, true))
  -- Survey go: the game is asked to move the player in.
  s.poses.s1 = {x = 130.0, y = 200.0, z = 3.0}
  test.ok(s:command("pool", {"s1", "survey", "bar", "go"}):find("Going in", 1, true))
  test.eq(last(s, "s1", "online.pool_door").move, {to = "inside"})
  -- Clear: config.toml's (none here) again.
  test.ok(s:command("pool", {"s1", "survey", "bar", "clear"}):find("cleared", 1, true))
  test.eq(s:store_get("door:bar"), nil)
  s:advance(600)
  test.eq(last(s, "s1", "online.pool_door"), {})
end)

test("doors: one surveyed point beside a candidate from the map data is still a candidate (0.2.43)", function(s)
  server(s, {table = {entrance = DOOR.entrance, inside = DOOR.inside}, config = {surveyors = {"acc-s1"}, unsurveyed_doors = false}})
  s.poses.s1 = {x = 131.25, y = 199.5, z = 3.25, heading = 265.0}
  local line = s:command("pool", {"s1", "survey", "bar", "entrance"})
  test.ok(line:find("(the door needs both points)", 1, true), line)
  s:advance(600)
  test.eq(last(s, "s1", "online.pool_door"), {}, "the street door alone does not offer the map data's inside")
  test.ok(s:command("pool-table", {"doors"}):find("bar: entrance surveyed, inside from map data", 1, true))
  s.poses.s1 = {x = 101.0, y = 201.0, z = 11.0, heading = 90.0}
  s:command("pool", {"s1", "survey", "bar", "inside"})
  s.poses.s1 = {x = 129.0, y = 201.0, z = 3.0}
  s:advance(600)
  test.eq(last(s, "s1", "online.pool_door").entrance.x, 131.25, "both points stood on: offered")
end)

test("doors: a restart with one recorded point keeps the door a candidate", function(s)
  s:store_set("door:bar", {entrance = DOOR.entrance, by = "acc-s9"})
  server(s, {table = {entrance = DOOR.entrance, inside = DOOR.inside}, config = {unsurveyed_doors = false}})
  s.poses.s1 = {x = 129.0, y = 201.0, z = 3.0}
  s:advance(600)
  test.eq(last(s, "s1", "online.pool_door"), {}, "no door: the entrance alone was stood on")
end)

test("doors: recorded points come back after a restart; operators record from a player's position", function(s)
  s:store_set("door:bar", {entrance = DOOR.entrance, inside = DOOR.inside, by = "acc-s9"})
  server(s, {config = {unsurveyed_doors = false}})
  s.poses.s1 = {x = 129.0, y = 201.0, z = 3.0}
  s:advance(600)
  test.eq(last(s, "s1", "online.pool_door").table, "bar")
  s.poses.s2 = {x = 132.0, y = 202.0, z = 3.0, heading = 0.0}
  test.ok(s:command("pool-table", {"door", "bar", "entrance", "s2"}):find("entrance = {x = 132.00", 1, true))
  test.fails(function() s:command("pool-table", {"door", "bar", "entrance"}) end, "invalid")
  test.fails(function() s:command("pool-table", {"door", "nope", "clear"}) end, "not-found")
  test.ok(s:command("pool-table", {"doors"}):find("bar: surveyed", 1, true))
end)

test("found tables come back after a restart; one kept before confirmations is a claim again", function(s)
  s:store_set("table:t1_2", {id = "t1_2", name = "Pool table", x = 1.0, y = 2.0, z = 3.0, heading = 0, model = "prop_am_pool_table_01a",
                             source = "found", confirmed = true, confirmers = {"a", "b"}})
  s:store_set("table:t9_9", {id = "t9_9", name = "Pool table", x = 9.0, y = 9.0, z = 3.0, heading = 0, model = "prop_am_pool_table_01a", source = "found"})
  server(s)
  test.eq(#s:export("tables"), 3)
  test.eq(#last(s, "s1", "online.blips").blips, 2, "the listed and the confirmed table")
  test.ok(s.store["table:t9_9"].expires, "the old claim expires unless confirmed")
end)

test("only the shooter shoots, once per shot, within the power scale", function(s)
  server(s)
  start_match(s)
  local who, d = shooter(s)
  local other = who == "s1" and "s2" or "s1"
  local r = s:ui("online.pool.strike", {serial = 1, angle = 10, power = 0.5}, other)
  test.eq({r.ok, r.code}, {false, "not_your_turn"})
  r = s:ui("online.pool.strike", {serial = 2, angle = 10, power = 0.5}, who)
  test.eq({r.ok, r.code}, {false, "stale"})
  r = s:ui("online.pool.strike", {serial = 1, angle = 10, power = 5}, who)
  test.eq({r.ok, r.code}, {false, "invalid"})
  r = s:ui("online.pool.strike", {serial = 1, angle = 10, power = 0.5, spin = 2}, who)
  test.eq({r.ok, r.code}, {false, "invalid"})
  r = s:ui("online.pool.strike", {serial = 1, angle = 370, power = 0.5, spin = -0.25, ox = 0.1, oy = -0.1}, who)
  test.eq(r.ok, true)
  local seen = last(s, other)
  test.eq(seen.phase, "rolling")
  test.eq(seen.strike, {serial = 1, angle = 10, power = 0.5, spin = -0.25, ox = 0.1, oy = -0.1}, "the opponent replays it")
  r = s:ui("online.pool.strike", {serial = 1, angle = 10, power = 0.5}, who)
  test.eq(r.result.duplicate, true, "a resent shot is the same shot")
  r = s:ui("online.pool.strike", {serial = 2, angle = 10, power = 0.5}, who)
  test.eq({r.ok, r.code}, {false, "not_your_turn"}, "balls still rolling")
end)

test("a report sets the layout everyone snaps to", function(s)
  server(s)
  start_match(s)
  local r, who = shoot(s, {3}, 1)
  test.eq(r.ok, true, tostring(r.message))
  local d = last(s, "s2")
  test.eq(d.phase, "aiming")
  test.eq(d.rack, false)
  test.eq(d.on, 0xFFFF & ~(1 << 3))
  test.eq({d.pos[1], d.pos[2]}, {-0.8, -0.3})
  test.eq({d.pos[7], d.pos[8]}, {0, 0}, "a potted ball has no position")
  test.eq(d.serial, 1)
  test.eq(d.strike, nil)
  test.ok(d.text:find("potted 3", 1, true), d.text)
  local again = s:ui("online.pool.result", {serial = 1, pos = {}, pocketed = {}}, who)
  test.eq(again.result.duplicate, true, "a resent report changes nothing")
  local other = who == "s1" and "s2" or "s1"
  local theirs = s:ui("online.pool.result", {serial = 1, pos = {}, pocketed = {}}, other)
  test.eq(theirs.ok, false, "only the shooter's own report is a duplicate")
end)

test("a report too soon after the shot is refused", function(s)
  server(s)
  start_match(s)
  local who = shooter(s)
  s:ui("online.pool.strike", {serial = 1, angle = 0, power = 0.5}, who)
  local pos = {}
  for i = 1, 32 do pos[i] = 0 end
  local r = s:ui("online.pool.result", {serial = 1, pos = pos, pocketed = {}}, who)
  test.eq({r.ok, r.code}, {false, "too_soon"})
end)

test("a report the server cannot use voids the shot: the balls go back, the turn passes", function(s)
  server(s)
  start_match(s)
  shoot(s, {}, 1)                       -- the break: nothing down, the turn passes
  local before = last(s, "s1")
  local layout = grid()
  layout[5] = {3.0, 0.0}                -- off the table
  local r, who = shoot(s, {}, 2, layout)
  test.eq(r.result.void, true)
  local d = last(s, "s1")
  test.eq(d.pos, before.pos, "the balls are where they were")
  test.ok(d.shooter ~= before.shooter, "the turn passed")
  test.ok(d.text:find("shot not counted", 1, true), d.text)
  r = shoot(s, {7, 7}, 7)
  test.eq(r.result.void, true, "a ball potted twice")
  r = shoot(s, {}, 2, {})
  test.eq(r.result.void, true, "no positions")
end)

test("too many void shots lose the match", function(s)
  server(s)
  start_match(s)
  shoot(s, {}, 1)
  local first = shooter(s)
  for _ = 1, 10 do
    if last(s, "s1").state == "ended" then break end
    local who = shooter(s)
    if who == first then shoot(s, {}, 2, {}) else shoot(s, {}, 2) end
  end
  local d = last(s, "s1")
  test.eq(d.state, "ended")
  test.eq(d.reason, "invalid_reports")
  test.eq(d.players[d.winner].name ~= ("Player " .. first), true)
end)

test("no report in time voids the shot", function(s)
  server(s)
  start_match(s)
  local who = shooter(s)
  s:ui("online.pool.strike", {serial = 1, angle = 0, power = 0.5}, who)
  s:advance(26000)
  local d = last(s, "s1")
  test.eq(d.phase, "aiming")
  test.ok(d.text:find("shot not counted", 1, true))
  test.eq(d.rack, true, "the rack stays")
  local r = s:ui("online.pool.result", {serial = 1, pos = {}, pocketed = {}}, who)
  test.eq(r.result.duplicate, true, "a late report changes nothing")
end)

test("the turn clock: a foul when it runs out, a loss after three in a row", function(s)
  server(s)
  start_match(s)
  local first = shooter(s)
  s:advance(61000)
  local d = last(s, "s1")
  test.ok(d.text:find("out of time", 1, true), d.text)
  test.ok(shooter(s) ~= first)
  s:advance(61000)
  s:advance(61000)
  s:advance(61000)
  s:advance(61000)
  d = last(s, "s1")
  test.eq(d.state, "ended")
  test.eq(d.reason, "idle")
end)

-- Plays a whole match: the breaker clears solids and pots the 8. Returns the winner's session.
local function play_out(s, spacing, cut)
  local w = shooter(s)
  local layout = grid()
  shoot(s, {1}, 1); s:advance(spacing)
  local on = {}
  for b = 0, 15 do on[b] = b ~= 1 end
  shoot(s, {2}, 2, grid(on)); s:advance(spacing)
  on[2] = false
  shoot(s, {3, 4}, 3, grid(on)); s:advance(spacing)
  on[3], on[4] = false, false
  shoot(s, {5}, 5, grid(on)); s:advance(spacing)
  on[5] = false
  shoot(s, {6, 7}, 6, grid(on)); s:advance(spacing)
  on[6], on[7] = false, false
  if cut then s:cut(cut[1], cut[2]) end  -- the call of the last shot ends there
  local r = shoot(s, {8}, 8, grid(on))
  test.eq(r.ok, cut == nil, tostring(r.message))
  return w
end

test("a finished match: online.activities pays the winner's share, then the loser's", function(s)
  server(s)
  start_match(s)
  test.eq(s.registered.id, "pool")
  test.eq({s.registered.min_players, s.registered.max_players}, {2, 2})
  test.eq(s.created[1].type, "pool")
  test.eq(s.created[1].opts.max_players, 2)
  test.eq(s.joined, {{"act1", "s1"}, {"act1", "s2"}}, "both players are in the match's activity")
  local w = play_out(s, 15000)
  local d = last(s, "s1")
  test.eq(d.state, "ended")
  test.eq(d.reason, "eight")
  test.eq(d.players[d.winner].name, "Player " .. w)
  local l = w == "s1" and "s2" or "s1"
  test.eq(s.grants, {{instance = "act1", character_id = "c" .. w, cash = 250, rp = 40},
                     {instance = "act1", character_id = "c" .. l, cash = 50, rp = 10}}, "winner first (position 1)")
  test.eq(s.completed, {{"act1", "finished"}})
  test.ok(s:store_get("pay:" .. d.match), "the decision is claimed once")
  test.eq(s:export("matches")[1].state, "ended")
  s:advance(11000)
  test.eq(last(s, "s1").state, "none", "the result clears")
  test.eq(#s:export("matches"), 0)
end)

test("a short match pays nothing and cancels its activity", function(s)
  server(s)
  start_match(s)
  play_out(s, 0)
  test.eq(last(s, "s1").reason, "eight")
  test.eq(#s.grants, 0)
  test.eq(s.completed, {{"act1", "cancelled"}})
  local notes = s:messages({to = "s1", name = "online.notify"})
  test.ok(notes[#notes].data.text:find("too short", 1, true))
end)

test("a refused share is logged and the activity still ends", function(s)
  server(s)
  start_match(s)
  s.fail_finish = true
  play_out(s, 15000)
  test.eq(#s.grants, 0)
  test.eq(s.completed, {{"act1", "cancelled"}})
  local found = false
  for _, l in ipairs(s.logs) do if l.text:find("reward for", 1, true) then found = true end end
  test.ok(found, "logged")
end)

test("a player in a race or mission cannot start a match", function(s)
  server(s)
  s.busy.s1 = true
  local r = s:ui("online.pool.join", {}, "s1")
  test.eq({r.ok, r.code}, {false, "busy"})
  test.eq(s.completed, {{"act1", "cancelled"}}, "the unused activity is cancelled")
  test.eq(s:ui("online.pool.join", {}, "s2").result.state, "waiting", "the table stays free")
end)

test("leaving the match's activity concedes it", function(s)
  server(s)
  start_match(s)
  s.queue[#s.queue + 1] = {name = "online.activity.left", source = "online.activities",
                           payload = {instance_id = "act1", session = "s2", reason = "left", was = "joined"}}
  s:_deliver()
  local d = last(s, "s1")
  test.eq({d.state, d.reason, d.players[d.winner].name}, {"ended", "conceded", "Player s1"})
end)

test("a lone player leaving frees the table and cancels the activity", function(s)
  server(s)
  s:ui("online.pool.join", {}, "s1")
  s:ui("online.pool.leave", {}, "s1")
  test.eq(s.completed, {{"act1", "cancelled"}})
end)

test("a forfeit after enough play pays the winner only", function(s)
  server(s)
  start_match(s)
  for _ = 1, 3 do shoot(s, {}, 1); s:advance(20000) end
  local quitter = shooter(s)
  test.eq(s:ui("online.pool.leave", {}, quitter).ok, true)
  local d = last(s, "s1")
  test.eq(d.reason, "conceded")
  test.eq(#s.grants, 0, "three shots are not enough")
end)

test("a forfeit pays the winner, not the one who left", function(s)
  server(s, {config = {min_shots_for_reward = 3}})
  start_match(s)
  for _ = 1, 3 do shoot(s, {}, 1); s:advance(25000) end
  local quitter = shooter(s)
  test.eq(s:command("pool", {quitter, "concede"}), {left = true})
  test.eq(#s.grants, 1)
  test.ok(s.grants[1].character_id ~= "c" .. quitter)
  test.eq({s.grants[1].cash, s.grants[1].rp}, {250, 40})
end)

test("daily caps: paid matches per pair and per account", function(s)
  server(s, {config = {pair_daily_matches = 2, daily_paid_matches = 10}})
  for i = 1, 3 do
    start_match(s)
    play_out(s, 15000)
    s:advance(11000)
  end
  test.eq(#s.grants, 4, "two matches paid, the third not")
  test.eq(s.completed[3], {"act3", "cancelled"})
  local notes = s:messages({to = "s1", name = "online.notify"})
  test.ok(notes[#notes].data.text:find("paid matches for today", 1, true))
end)

test("daily caps: the account's money", function(s)
  server(s, {config = {daily_cash_cap = 400, pair_daily_matches = 10}})
  for i = 1, 3 do
    start_match(s)
    play_out(s, 15000)
    s:advance(11000)
  end
  local total = {}
  for _, g in ipairs(s.grants) do total[g.character_id] = (total[g.character_id] or 0) + g.cash end
  for _, v in pairs(total) do test.ok(v <= 400, "at most $400 a day: " .. v) end
  test.ok(total.cs1 == 400 or total.cs2 == 400, "the winner's third match pays up to the cap")
end)

test("spectators near the table see the match; walking off clears it", function(s)
  server(s, {players = {"s1", "s2", "s3"}})
  start_match(s)
  s.poses.s3 = {x = TABLE.x + 10, y = TABLE.y, z = TABLE.z}
  s:advance(1100)
  local d = last(s, "s3")
  test.eq(d.state, "playing")
  test.eq(d.you, 0)
  local who = shooter(s)
  s:ui("online.pool.strike", {serial = 1, angle = 45, power = 0.7}, who)
  test.eq(last(s, "s3").strike.angle, 45, "spectators replay the shot")
  s.poses.s3 = {x = TABLE.x + 40, y = TABLE.y, z = TABLE.z}
  s:advance(1100)
  test.eq(last(s, "s3").state, "none")
  local r = s:ui("online.pool.join", {}, "s3")
  test.eq({r.ok, r.code}, {false, "not_found"}, "not at the table")
end)

test("spectators in another session see nothing", function(s)
  server(s, {players = {"s1", "s2", "s3"}, instance = function(c) return c == "cs3" and "w2" or "w1" end})
  start_match(s)
  s:advance(1100)
  test.eq(last(s, "s3"), nil)
end)

test("a player who walks away loses", function(s)
  server(s)
  start_match(s)
  s.poses.s2 = {x = TABLE.x + 30, y = TABLE.y, z = TABLE.z}
  s:advance(17000)
  local d = last(s, "s1")
  test.eq(d.state, "ended")
  test.eq(d.reason, "walked_away")
  test.eq(d.players[d.winner].name, "Player s1")
end)

test("a disconnect loses; the table is free again", function(s)
  server(s)
  start_match(s)
  s:emit("session.closed", {session = "s2", reason = "quit"})
  local d = last(s, "s1")
  test.eq(d.reason, "disconnected")
  s:advance(11000)
  test.eq(s:ui("online.pool.join", {}, "s1").result.state, "waiting")
end)

test("a lost connection keeps the seat", function(s)
  server(s)
  start_match(s)
  s:emit("session.suspended", {session = "s2", character_id = "cs2"})
  test.eq(last(s, "s1").state, "playing")
end)

test("S6/S7: the pool activity takes no direct joins and keeps a dropped player's seat", function(s)
  server(s)
  test.eq({s.registered.direct_join, s.registered.keep_seat_on_suspend}, {false, true})
end)

test("S7: a reconnected player (new session) plays on, wins and is paid", function(s)
  server(s)
  start_match(s)
  s:emit("session.suspended", {session = "s2", character_id = "cs2"})
  s:advance(2000)
  s:player({session = "s2b", character_id = "cs2", account_id = "acc-s2"})
  s:emit("session.character_activated", {session = "s2b", character_id = "cs2", account_id = "acc-s2"})
  s.other = "s2b"
  local d = last(s, "s2b")
  test.eq({d.state, d.you}, {"playing", 2}, "the match is sent to the new session")
  test.eq(s:command("pool", {"s2b", "status"}).state, "playing")
  local w = play_out(s, 15000)
  test.eq(last(s, "s2b").state, "ended")
  local winner = w == "s1" and "cs1" or "cs2"
  test.eq(s.grants[1].character_id, winner, "the winner is paid, whichever seat")
  test.eq(#s.grants, 2)
  test.eq(s.completed, {{"act1", "finished"}})
end)

test("M6: a store failure while deciding the shares still ends the match (nobody stays busy)", function(s)
  s:stub("store.get", function(k)
    if k:find("^pay:") then error("store unavailable", 0) end
    local e = s.store[k]
    return e and e.value
  end, "store")
  server(s)
  start_match(s)
  play_out(s, 15000)
  test.eq(#s.grants, 0)
  test.eq(s.completed, {{"act1", "cancelled"}}, "the activity is completed")
  local notes = s:messages({to = "s1", name = "online.notify"})
  test.ok(notes[#notes].data.text:find("could not be recorded", 1, true))
end)

test("M6: a disconnect while the store fails still frees the player", function(s)
  s:stub("store.get", function(k)
    if k:find("^pay:") then error("store unavailable", 0) end
    local e = s.store[k]
    return e and e.value
  end, "store")
  server(s, {config = {min_shots_for_reward = 1}})
  start_match(s)
  for _ = 1, 2 do shoot(s, {}, 1); s:advance(25000) end
  s:emit("session.closed", {session = "s2", reason = "quit"})
  test.eq(last(s, "s1").reason, "disconnected")
  test.eq(s.completed, {{"act1", "cancelled"}})
  s:advance(11000)
  test.eq(s:ui("online.pool.join", {}, "s1").result.state, "waiting", "the table and the player are free")
end)

test("waiting alone frees the table after the lobby timeout", function(s)
  server(s)
  s:ui("online.pool.join", {}, "s1")
  s:advance(301000)
  test.eq(last(s, "s1").state, "ended")
  s:advance(11000)
  test.eq(last(s, "s1").state, "none")
  test.eq(s:ui("online.pool.join", {}, "s2").result.state, "waiting")
end)

test("a busy table: no third player, and one table at a time", function(s)
  server(s, {players = {"s1", "s2", "s3"}})
  start_match(s)
  local r = s:ui("online.pool.join", {}, "s3")
  test.eq({r.ok, r.code}, {false, "busy"})
  r = s:ui("online.pool.join", {}, "s1")
  test.eq({r.ok, r.code}, {false, "already"})
end)

test("the opponent's own replay is compared, never acted on", function(s)
  server(s)
  start_match(s)
  local r, who = shoot(s, {3}, 1)
  local other = who == "s1" and "s2" or "s1"
  local w = s:ui("online.pool.witness", {serial = 1, pocketed = {3, 4}}, other)
  test.eq(w.ok, true)
  local found = false
  for _, l in ipairs(s.logs) do if l.text:find("pool_witness_mismatch", 1, true) then found = true end end
  test.ok(found, "logged")
  test.eq(last(s, "s1").on, 0xFFFF & ~(1 << 3), "the shooter's report stands")
  w = s:ui("online.pool.witness", {serial = 1, pocketed = {3}}, other)
  test.eq(w.result.duplicate, true)
  w = s:ui("online.pool.witness", {serial = 9, pocketed = {}}, other)
  test.eq({w.ok, w.code}, {false, "stale"})
end)

test("the typed pool command: status, tables, join and leave", function(s)
  server(s)
  test.eq(s:command("pool", {"s1"}).text, "A pool table: join to play")
  test.eq(s:command("pool", {"s1", "tables"}).tables[1].id, "bar")
  test.eq(s:command("pool", {"s1", "join"}).state, "waiting")
  test.eq(s:command("pool", {"s1", "status"}).state, "waiting")
  test.eq(s:command("pool", {"s1", "leave"}), {left = true})
  local ok, err = s:try_command("pool", {"s1", "leave"})
  test.eq(ok, false)
  test.ok(tostring(err):find("not-found", 1, true))
end)

test("shots come from the game only, never a typed command", function(s)
  server(s)
  start_match(s)
  local ok, err = s:try_command("pool-strike", {"s1"})
  test.eq(ok, false)
  test.ok(tostring(err):find("comes from the game", 1, true))
end)

test("online.pool.get resends the match and lists the tables", function(s)
  server(s)
  start_match(s)
  s:clear_messages()
  local r = s:ui("online.pool.get", {}, "s1")
  test.eq(r.result.state, "playing")
  test.eq(r.result.tables[1].state, "playing")
  test.eq(last(s, "s1").state, "playing")
end)

test("a mission's pool stage: the participants' game names the run and pays nothing here", function(s)
  server(s)
  local function from_missions(payload)
    s.queue[#s.queue + 1] = {name = "online.mission.stage", payload = payload, source = "online.missions"}
    s:_deliver()
  end
  s.queue[#s.queue + 1] = {name = "online.mission.stage", source = "host",
                           payload = {run_id = "fake", stage = 1, handler = "online.pool", participants = {{character_id = "cs1"}, {character_id = "cs2"}}}}
  from_missions({run_id = "r7", stage = 2, kind = "custom", handler = "minigame.other",
                 participants = {{session = "s1", character_id = "cs1"}, {session = "s2", character_id = "cs2"}}})
  from_missions({run_id = "r8", stage = 2, kind = "custom", handler = "online.pool",
                 participants = {{session = "s1", character_id = "cs1"}, {session = "s2", character_id = "cs2"}}})
  start_match(s)
  test.ok(last(s, "s1").text:find("Mission game", 1, true))
  play_out(s, 15000)
  test.eq(#s.grants, 0, "the mission pays")
  test.eq(#s.created, 0, "the mission's own activity holds the players")
  local ended
  for _, e in ipairs(s.emitted) do if e.name == "online.pool.ended" then ended = e.payload end end
  test.eq({ended.run_id, ended.stage, ended.decided, ended.reason}, {"r8", 2, true, "eight"})
end)

test("an ordinary game names no run", function(s)
  server(s)
  start_match(s)
  s:ui("online.pool.leave", {}, "s1")
  local ended
  for _, e in ipairs(s.emitted) do if e.name == "online.pool.ended" then ended = e.payload end end
  test.eq({ended.run_id, ended.decided, ended.reason}, {"", false, "conceded"})
end)

test("every match event fits one protocol record", function(s)
  server(s)
  start_match(s)
  shoot(s, {}, 1)
  local who = shooter(s)
  s:ui("online.pool.strike", {serial = 2, angle = 123.456, power = 0.75, spin = 0.5, ox = 0.25, oy = -0.25}, who)
  local d = last(s, "s1")
  local function size(v)
    if type(v) == "table" then
      local n = 2
      for k, x in pairs(v) do n = n + #tostring(k) + 4 + size(x) end
      return n
    end
    return #tostring(v) + 2
  end
  test.ok(size(d) < 2000, "about " .. size(d) .. " bytes")
end)

-- ---- the table prompt and auto-start (2026-12-16) ---------------------------------------------------------------

local function notes(s, session)
  local out = {}
  for _, m in ipairs(s:messages({to = session, name = "online.notify"})) do out[#out + 1] = m.data.text end
  return out
end
local function noted(s, session, text)
  for _, t in ipairs(notes(s, session)) do if t:find(text, 1, true) then return true end end
  return false
end
local function auto(cfg)
  local c = {auto_start = true}
  for k, v in pairs(cfg or {}) do c[k] = v end
  return c
end

test("the server names the table each player is near, for the game's prompt", function(s)
  server(s, {players = {"s1", "s2", "s3"}})
  s.poses.s3 = {x = TABLE.x + 40, y = TABLE.y, z = TABLE.z}
  s:advance(600)
  local n = last(s, "s1", "online.pool.near")
  test.eq({n.table.id, n.table.key, n.table.model, n.state, n.name}, {"bar", "85D0327384C390FC", "prop_am_pool_table_01a", "free", "Bar table"})
  test.eq({n.table.x, n.table.y, n.table.z, n.table.heading}, {TABLE.x, TABLE.y, TABLE.z, 90.0})
  test.eq(n.auto, nil, "auto-start is off in this test")
  test.eq(last(s, "s3", "online.pool.near"), {}, "nobody near: no table")
  local before = #s:messages({to = "s1", name = "online.pool.near"})
  s:advance(2000)
  test.eq(#s:messages({to = "s1", name = "online.pool.near"}), before, "sent again only when it changes")
  s:ui("online.pool.join", {}, "s1")
  s:advance(600)
  test.eq(last(s, "s1", "online.pool.near").state, "yours")
  n = last(s, "s2", "online.pool.near")
  test.eq({n.state, n.waiting}, {"waiting", "Player s1"})
  s:ui("online.pool.join", {}, "s2")
  s:advance(600)
  test.eq(last(s, "s2", "online.pool.near").state, "playing")
  s.poses.s3 = {x = TABLE.x + 6, y = TABLE.y, z = TABLE.z}
  s:advance(600)
  test.eq(last(s, "s3", "online.pool.near").state, "playing", "a third player sees the game is on")
end)

test("the prompt's join: the game sends the server's own table back and plays there", function(s)
  server(s)
  s:advance(600)
  local t = last(s, "s1", "online.pool.near").table
  local r = s:ui("online.pool.join", {x = t.x, y = t.y, z = t.z, heading = t.heading, model = t.model}, "s1")
  test.eq({r.ok, r.result.state, r.result.table.id}, {true, "waiting", "bar"})
  test.eq(#s:export("tables"), 1, "no new table reported")
end)

test("auto-start: two free players within 15 m get a countdown, then a match", function(s)
  server(s, {config = auto()})
  s.poses.s2 = {x = TABLE.x + 12, y = TABLE.y, z = TABLE.z}
  s:advance(600)
  local n1, n2 = last(s, "s1", "online.pool.near"), last(s, "s2", "online.pool.near")
  test.eq({n1.auto.with, n2.auto.with, n1.auto.table}, {"Player s2", "Player s1", "bar"})
  test.ok(n1.auto.in_ms > 9000 and n1.auto.in_ms <= 10000, "about 10 s: " .. n1.auto.in_ms)
  test.ok(noted(s, "s1", "Pool with Player s2 in 10 s"), "s1 is told")
  test.ok(noted(s, "s2", "/pool no"), "s2 is told how to say no")
  test.eq(s:command("pool", {"s1", "status"}).state, "starting")
  test.eq(last(s, "s1"), nil, "no match during the countdown")
  s:advance(10000)
  local d = last(s, "s1")
  test.eq({d.state, d.phase, d.rack}, {"playing", "aiming", true})
  test.eq({d.you, last(s, "s2").you}, {1, 2})
  test.eq(#s.created, 1, "one activity, as for a match started by hand")
  test.eq(last(s, "s1", "online.pool.near").auto, nil, "the countdown is gone")
  s:advance(20000)
  test.eq(#s.created, 1, "nothing else starts during the match")
end)

test("auto-start: a player waiting at the table keeps the seat; the nearest free player takes the other", function(s)
  server(s, {players = {"s1", "s2", "s3"}, config = auto()})
  s.poses.s2 = {x = TABLE.x + 8, y = TABLE.y, z = TABLE.z}
  s.poses.s3 = {x = TABLE.x + 14, y = TABLE.y, z = TABLE.z}
  test.eq(s:ui("online.pool.join", {}, "s1").result.state, "waiting")
  s:advance(600)
  test.eq(last(s, "s1", "online.pool.near").auto.with, "Player s2")
  test.eq(last(s, "s3", "online.pool.near").auto, nil, "the further player is not paired")
  s:advance(10000)
  local d = last(s, "s1")
  test.eq({d.state, d.players[1].name, d.players[2].name}, {"playing", "Player s1", "Player s2"})
  test.eq(#s.created, 1, "the waiting match's own activity")
end)

test("auto-start: walking away cancels it; it comes back when both are near again", function(s)
  server(s, {config = auto()})
  s:advance(600)
  test.ok(last(s, "s1", "online.pool.near").auto)
  s.poses.s2 = {x = TABLE.x + 30, y = TABLE.y, z = TABLE.z}
  s:advance(600)
  test.ok(noted(s, "s1", "not starting (Player s2 walked away)"), "s1 is told why")
  test.eq(last(s, "s1", "online.pool.near").auto, nil)
  s:advance(15000)
  test.eq(last(s, "s1"), nil, "no match")
  s.poses.s2 = {x = TABLE.x + 2, y = TABLE.y, z = TABLE.z}
  s:advance(600)
  test.ok(last(s, "s2", "online.pool.near").auto, "walking away is no 'not now'")
end)

test("auto-start: 'not now' from either player stops it, and no auto-start for them for a minute", function(s)
  server(s, {config = auto()})
  s:advance(600)
  test.eq(s:command("pool", {"s2", "no"}), {declined = true})
  test.ok(noted(s, "s1", "Player s2 said not now"))
  s:advance(30000)
  test.eq(last(s, "s1"), nil)
  test.eq(last(s, "s1", "online.pool.near").auto, nil, "no countdown within the minute")
  s:advance(31000)
  test.ok(last(s, "s1", "online.pool.near").auto, "a countdown again after the minute")
  local r = s:ui("online.pool.decline", {}, "s1")
  test.eq({r.ok, r.result.declined}, {true, true}, "the game's Not Now")
  test.eq(s:ui("online.pool.decline", {}, "s1").result.declined, false, "nothing to say no to")
end)

test("auto-start: E during the countdown plays at once", function(s)
  server(s, {config = auto()})
  s:advance(600)
  test.eq(s:ui("online.pool.join", {}, "s2").result.state, "waiting", "s2 presses E")
  s:advance(600)
  test.eq(last(s, "s2", "online.pool.near").auto.with, "Player s1", "the countdown goes on for the other")
  test.eq(s:ui("online.pool.join", {}, "s1").result.state, "playing", "s1 presses E too")
  s:advance(11000)
  test.eq(#s.created, 1)
  test.eq(last(s, "s1").state, "playing")
  test.ok(not noted(s, "s1", "not starting"), "no cancel notice when they started it themselves")
end)

test("auto-start: one presses E and waits; the other is seated when the countdown ends", function(s)
  server(s, {config = auto()})
  s:advance(600)
  s:ui("online.pool.join", {}, "s1")
  s:advance(10000)
  local d = last(s, "s2")
  test.eq({d.state, d.you, d.players[1].name}, {"playing", 2, "Player s1"})
end)

test("auto-start: not for a player whose match ended in the last minute", function(s)
  server(s, {config = auto()})
  start_match(s)
  test.eq(s:ui("online.pool.leave", {}, "s2").ok, true)
  s:advance(11000)
  test.eq(last(s, "s1").state, "none", "the ended match cleared")
  s:advance(30000)
  test.eq(last(s, "s1", "online.pool.near").auto, nil, "no countdown within the minute")
  s:advance(21000)
  test.ok(last(s, "s1", "online.pool.near").auto, "a countdown once the minute is over")
end)

test("auto-start: not for players in a race or mission, a mission stage, driving past, or another session", function(s)
  server(s, {players = {"s1", "s2"}, config = auto()})
  s.in_activity = {cs1 = "race-1"}
  s:advance(1100)
  test.eq(last(s, "s1", "online.pool.near").auto, nil, "s1 is in a race")
  s.in_activity = {}
  s.poses.s2 = {x = TABLE.x + 5, y = TABLE.y, z = TABLE.z, speed_mps = 12}
  s:advance(1100)
  test.eq(last(s, "s1", "online.pool.near").auto, nil, "s2 drives past")
  s.poses.s2 = {x = TABLE.x + 5, y = TABLE.y, z = TABLE.z, speed_mps = 1.2}
  s:advance(600)
  test.ok(last(s, "s1", "online.pool.near").auto, "walking is fine")
end)

test("auto-start: players in other sessions are never paired", function(s)
  server(s, {players = {"s1", "s2"}, config = auto(), instance = function(c) return c == "cs2" and "w2" or "w1" end})
  s:advance(1100)
  test.eq(last(s, "s1", "online.pool.near").auto, nil, "another session")
end)

test("auto-start: a player a floor above is not at the table", function(s)
  server(s, {config = auto()})
  s.poses.s2 = {x = TABLE.x + 2, y = TABLE.y, z = TABLE.z + 6}
  s:advance(1100)
  test.eq(last(s, "s1", "online.pool.near").auto, nil)
  test.eq(last(s, "s2", "online.pool.near"), {}, "no prompt a floor above either")
end)

test("auto-start respects the daily caps: no unpaid auto-matches", function(s)
  server(s, {config = auto({pair_daily_matches = 3, daily_paid_matches = 10})})
  local d = os.time() // 86400
  s:store_set("day:" .. d .. ":pair:acc-s1|acc-s2", 3)
  s:advance(1100)
  test.eq(last(s, "s1", "online.pool.near").auto, nil, "the pair has played its paid matches")
  s:store_set("day:" .. d .. ":pair:acc-s1|acc-s2", 1)
  s:store_set("day:" .. d .. ":matches:acc-s2", 10)
  s:advance(1100)
  test.eq(last(s, "s1", "online.pool.near").auto, nil, "s2 has played their paid matches")
  s:store_set("day:" .. d .. ":matches:acc-s2", 2)
  s:advance(600)
  test.ok(last(s, "s1", "online.pool.near").auto, "both can still be paid")
  test.eq(s:command("pool", {"s1", "join"}).state, "waiting", "pressing E still plays at a capped table")
end)

test("auto-start: a player who becomes busy before the end is not seated", function(s)
  server(s, {config = auto()})
  s:advance(600)
  s.in_activity = {cs2 = "mission-1"}
  s:advance(10000)
  test.eq(last(s, "s1"), nil, "no match")
  test.ok(noted(s, "s1", "not starting"), "told")
  test.eq(#s.created, 0)
end)

test("auto-start off: the prompt still comes, no countdown", function(s)
  server(s, {config = {auto_start = false}})
  s:advance(15000)
  test.eq(last(s, "s1", "online.pool.near").state, "free")
  test.eq(last(s, "s1"), nil)
end)

test("doors: the shipped tables behind unsurveyed doors get no blip by default (0.2.43)", function(s)
  server(s, {shipped = true})
  local by = {}
  for _, x in ipairs(last(s, "s1", "online.blips").blips) do by[x.id] = x end
  for _, id in ipairs({"bk_1", "ds_1", "ds_2", "ds_4", "ds_5", "door:ds_4", "door:bk_1"}) do test.eq(by[id], nil, id) end
  test.ok(by.fi_1, "a table on the street keeps its blip")
end)

-- ---- 12-24: a call the server cuts off (its time limit) ----------------------------------------------------------------
for _, c in ipairs({{"store.set", 1}, {"store.set", 2}, {"store.set", 3}, {"store.set", 5}, {"store.set", 6}, {"online.activities.finish_all", 1}}) do
  test("a match whose payout is cut off at " .. c[1] .. " " .. c[2] .. ": both shares once, the activity ends", function(s)
    server(s)
    start_match(s)
    play_out(s, 15000, c)
    s:advance(5000)
    test.eq(#s.grants, 2)
    test.eq({s.grants[1].cash, s.grants[2].cash}, {250, 50})
    test.eq(s.completed, {{"act1", "finished"}})
    local cash = 0
    for key in pairs(s.store) do
      local v = s:store_get(key)
      if key:find("^day:%d+:pair:") or key:find("^day:%d+:matches:") then test.eq(v, 1, key) end
      if key:find("^day:%d+:cash:") then cash = cash + v end
    end
    test.eq(cash, 300, "the day's limits count it once")
  end)
end
