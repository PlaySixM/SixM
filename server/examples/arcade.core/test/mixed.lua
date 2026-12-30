-- Matches of people and AI players, straight on match.lua without the rooms: people are the bots of test/bots.lua, AI players have
-- the resource's own heads (ai.lua) in the bodies of test/world.lua.
local R = dofile("test/rig.lua")
local X = {R = R}

-- o = {id, people = {skill, ...}, ai = {skill, ...}, seed, rounds, max_ai, ping, robots}. Returns the running match and what drives it.
function X.start(s, o)
  s:config({games = {o.id}, seed = o.seed or 1})
  local w = R.world.new(s, {seed = o.seed, max_ai = o.max_ai})
  s:start()
  local M, arena = s.env.require("match"), s.env.msix.arena
  M.weapons, M.cars = s.env.msix.config.weapons, s.env.msix.config.cars
  local g = {s = s, w = w, M = M, def = s.env.require("games." .. o.id), people = {}, ais = {}, next_pid = 0, next_ai = 0}
  g.arena = arena.open({id = "test", origin = {x = 0, y = 0, z = 400}, rules = {damage = "none"}}).arena
  function g.person(skill, b)
    g.next_pid = g.next_pid + 1
    local session = "s" .. g.next_pid
    s:player({session = session, name = "P" .. g.next_pid, character_id = "c" .. g.next_pid})
    local bot = w:add(session, {skill = skill, ping = o.ping or 60 + g.next_pid * 13 % 90, idle = b and b.idle})
    bot.solid = true
    local q = {session = session, pid = g.next_pid, name = "P" .. g.next_pid, party = b and b.party, inside = false}
    g.people[#g.people + 1] = q
    return q
  end
  function g.robot(skill)
    g.next_ai = g.next_ai + 1
    local q = {session = arena.ai_add({arena = g.arena, name = "R" .. g.next_ai .. " (AI)"}).session, pid = -g.next_ai, name = "R" .. g.next_ai .. " (AI)", ai = true, skill = skill, inside = false}
    g.ais[#g.ais + 1] = q
    return q
  end
  -- Somebody's connection is gone, or they left: what the room does then.
  function g.drop(q)
    local e, b = g.m.by[q.session], w.bots[q.session]
    if b and b.arena then w:exit(q.session) end
    if e then M.gone(g.m, e, "left") end
  end
  local list = {}
  for i, v in ipairs(o.people or {}) do list[#list + 1] = g.person(v, o.person and o.person(i)) end
  for _, v in ipairs(o.ai or {}) do list[#list + 1] = g.robot(v) end
  local n = #list
  g.rounds = o.rounds or g.def.rounds and g.def.rounds(n) or 1
  g.m = M.start({arena = g.arena, def = g.def, players = list, rounds = g.rounds, robots = o.robots, seed = (o.seed or 1) * 7919 + n, on_change = function() g.changes = (g.changes or 0) + 1 end, on_end = function() g.ended = s.now_ms end, on_outside = function() end})
  g.limit = 20000 + g.rounds * (g.def.limit_s * 1000 + 14000)
  g.began = s.now_ms
  -- One step of everything. think(w, a, b): how people play.
  function g.step(think) w:tick(think or R.bots[o.id]) end
  -- Until the match is over; each(g) after every step.
  function g.play(each, think)
    while g.m.phase ~= "over" do
      g.step(think)
      if each then each(g) end
      if s.now_ms - g.began > g.limit then error(o.id .. " did not end in " .. g.limit / 1000 .. " s: " .. g.m.phase .. ", round " .. g.m.round, 0) end
    end
    return g.m
  end
  function g.until_(phase, ms, each)
    local till = s.now_ms + (ms or 60000)
    while g.m.phase ~= phase and s.now_ms < till do g.step(); if each then each(g) end end
    return g.m.phase == phase
  end
  function g.check()   -- nothing wrong was asked of the engine, nothing was logged
    if #w.bad > 0 then error(w.bad[1], 0) end
    for _, l in ipairs(s.logs) do if l.level == "error" or l.level == "warn" then error(l.text, 0) end end
  end
  return g
end
return X
