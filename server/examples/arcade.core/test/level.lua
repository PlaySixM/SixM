-- How good AI players are, against players written only for this (test/refs.lua): an expert, who plays the game as well as somebody could
-- with the same body, eyes and hands, and a naive one, who drives or runs about. In the world of test/closer.lua.
--   L.match(s, {id, seed, players = {{skill = .9, ref = "expert", side = 1, tune = {...}}, ...}, rounds, each})  -> the match as test/mixed.lua has it
--   L.ahead(match, a, b): how often one of kind a is before one of kind b, 0 to 1 (both are functions of an entry)
local R = dofile("test/rig.lua")
dofile("test/closer.lua")(R.world)
local refs = dofile("test/refs.lua")
local L = {R = R}
L.TEAMS = {clash = true}

function L.match(s, o)
  s:config({games = {o.id}, seed = o.seed or 1})
  local w = R.world.new(s, {seed = o.seed})
  s:start()
  local M, A, arena = s.env.require("match"), s.env.require("ai"), s.env.msix.arena
  M.weapons, M.cars = s.env.msix.config.weapons, s.env.msix.config.cars
  local def, own, ref = s.env.require("games." .. o.id), A.heads[o.id], refs(s.env.require)[o.id]
  A.heads[o.id] = function(b)
    local how = b.p.ref
    if o.before then o.before(b) end
    if how then return ref[how](b) end
    A.tune = A.tune or {}
    local base = A.tune[o.id]   -- one player's own numbers, for test/search.lua
    A.tune[o.id] = b.p.tune or base
    local ok, why = pcall(own, b)
    A.tune[o.id] = base
    if not ok then error(why, 0) end
  end
  if o.ready then o.ready(A) end
  local g = {s = s, w = w, M = M, A = A, def = def}
  g.arena = arena.open({id = "test", origin = {x = 0, y = 0, z = 400}, rules = {damage = "none"}}).arena
  local list = {}
  for i, k in ipairs(o.players) do
    if k.person then
      s:player({session = "s" .. i, name = "P" .. i, character_id = "c" .. i})
      w:add("s" .. i, {skill = k.skill, ping = 60}).solid = true
      list[i] = {session = "s" .. i, pid = i, name = "P" .. i, party = k.side}
    else
      local name = "R" .. i .. " (AI)"
      list[i] = {session = arena.ai_add({arena = g.arena, name = name}).session, pid = -i, name = name, ai = true, skill = k.skill, party = k.side}
    end
  end
  -- Who is who has to be known before the first head is made.
  local round = A.round
  function A.round(m, r)
    for _, p in ipairs(m.list) do local k = o.players[p.pid < 0 and -p.pid or p.pid]; p.ref, p.tune, p.kind = k.ref, k.tune, k.kind or k.ref or k.skill end
    round(m, r)
  end
  local rounds = o.rounds or def.rounds and def.rounds(#list) or 1
  g.m = M.start({arena = g.arena, def = def, players = list, rounds = rounds, robots = true, seed = (o.seed or 1) * 7919 + #list, on_change = function() end, on_end = function() end, on_outside = function() end})
  local limit, began = 20000 + rounds * (def.limit_s * 1000 + 14000), s.now_ms
  while g.m.phase ~= "over" do
    w:tick(R.bots[o.id])
    if o.each then o.each(g) end
    if s.now_ms - began > limit then error(o.id .. " did not end", 0) end
  end
  if #w.bad > 0 then error(w.bad[1], 0) end
  for _, l in ipairs(s.logs) do if l.level == "error" or l.level == "warn" then error(l.text, 0) end end
  return g
end

function L.ahead(m, a, b)
  local won, n = 0, 0
  for _, x in ipairs(m.results) do for _, y in ipairs(m.results) do
    if x ~= y and a(x) and b(y) and (not x.team or x.team ~= y.team) then n = n + 1; won = won + (x.place < y.place and 1 or x.place == y.place and .5 or 0) end
  end end
  return n > 0 and won / n or .5, n
end
-- Half of one kind, half of the other, taking turns at the places; both change sides from match to match.
function L.duel(id, x, y, k, n)
  n = n or (L.TEAMS[id] and 8 or 6)
  local list = {}
  for i = 1, n do
    local first = (i + k) % 2 == 0
    local q = first and x or y
    list[i] = {skill = q.skill, ref = q.ref, tune = q.tune, kind = first and "x" or "y", side = L.TEAMS[id] and (first and 1 or 2) or nil}
  end
  return list
end
function L.x(p) return p.kind == "x" end
function L.y(p) return p.kind == "y" end
return L
