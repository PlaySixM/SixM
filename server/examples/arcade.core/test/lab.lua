-- The bench for the heads: AI players of any skill beside a reference that plays as well as a person can (test/experts.lua) and beside
-- ones that do not play at all. Bodies are thrown by a shove as the server throws them (server/arena.hpp, arena_ai_body.hpp), which is
-- twice as far as in the plain world.lua. Used by test/goodplay.lua, and by hand:
--   GAME=ringout LIST=.9,.9,.9,x,x,x MANY=40 lua5.4 sdk/lua/sixm_test.lua server/examples/arcade.core test/lab.lua
-- LIST: skills; x the expert, w one that walks about, s one that stands still; FIXED=1 keeps them in that order (people come first).
-- OLD=test.former lets those of .9001 play with the heads in test/former.lua. SEE=500 writes down where everybody is and what they do, every 500 ms.
local X = dofile("test/mixed.lua")
local E = dofile("test/experts.lua")
local L = {TURN = 540 * .05, X = X, E = E, KIND = {x = 2, w = -1, s = -2}}
local env = type(os) == "table" and os.getenv or function() end

-- As the server does it: 7.5 m/s and up, so 4 m through the air and 2 m sliding; then up again, 1.6 s in all.
local W = X.R.world
local walk = W.walk
function W:walk(a, b, dt)
  if not (b.limp and self:now() < b.limp) then return walk(self, a, b, dt) end
  local o = b.order
  b.order = {}
  local vx, vy = walk(self, a, b, dt)
  b.order = o
  return vx, vy
end
local shove = W.shove
function L.shove(w, a, b, o)
  shove(w, a, b, o, 7.5)
  local t = w:now()
  o.throw.till, o.limp = t + 800, t + 1600
  o.shove_at = math.max(o.shove_at or 0, o.limp)
  o.why, o.why_at = "shove", t
  if L.shoved then L.shoved[o.session] = (L.shoved[o.session] or 0) + 1 end
end
-- And one has to be nearer than 1.92 m and to turn to them first (arena_ai.hpp).
local shoves = W.shoves
function W:shoves(a)
  local wait = {}
  if self.shove == L.shove and a.rules.shove then
    for _, b in ipairs(self.order) do
      local o = b.ai and a.players[b.session] == b and b.order and b.order.shove
      if o then
        local q = self.bots[o]
        if b.shove_for ~= o then b.shove_for, b.shove_turn, b.shove_from = o, b.heading or 0, self:now() end
        local on = q and q.x and (q.x - b.x) ^ 2 + (q.y - b.y) ^ 2 < 1.92 ^ 2
        if on then
          local off = (math.deg(math.atan(q.x - b.x, q.y - b.y)) - b.shove_turn + 540) % 360 - 180
          b.shove_turn = b.shove_turn + math.max(-L.TURN, math.min(L.TURN, off))
          on = math.abs(off) < 25
        else b.shove_turn = b.heading or 0 end
        if not on then wait[b] = o; b.order.shove = nil end
        if self:now() - b.shove_from > 1500 then wait[b], b.order.shove = nil, nil end
      end
      if not (o and b.order.shove or wait[b]) then b.shove_for = nil end
    end
  end
  shoves(self, a)
  for b, o in pairs(wait) do b.order.shove = o end
end
-- What threw somebody last: for the table of what they went down by.
local sweep = W.sweep
function W:sweep(a, dt)
  local was, hits = {}, self.hits
  for _, b in ipairs(self.order) do was[b] = b.throw end
  sweep(self, a, dt)
  if self.hits == hits then return end
  local wall = false
  for _, b in ipairs(self.order) do if b.throw ~= was[b] and b.throw then
    for _, p in ipairs(a.moving) do if p.kind == "wall" and self:solid(p) then local q = self:pose(p); if (q.x - b.x) ^ 2 + (q.y - b.y) ^ 2 < 7 then wall = true end end end
    b.why, b.why_at = wall and "wall" or "beam", self:now()
  end end
end

function L.naive(b)   -- somebody who has no idea: walks about, never over an edge
  if b:every("about", 1500) then b:go(b.p.x + b:rand(-7, 7), b.p.y + b:rand(-7, 7)) end
end
-- o = {id, list, seed, people, numbers = {[skill] = {...}}, round(r), each(g), plain}. The list's skills: 0 to 1, or a KIND.
function L.match(s, o)
  if o.plain then W.shove = shove else W.shove = L.shove end
  local G = X.start(s, {id = o.id, people = o.people, ai = o.list, robots = not o.people, seed = o.seed, rounds = o.rounds})
  local A = s.env.require("ai")
  local heads, tick = A.heads, A.tick
  -- The experts think ten times a second, beside the others and not in their turns.
  A.tick = function(m, r)
    local v, t = r.view, s.now_ms
    A.now = r
    if v then
      v:advance(t)
      r:poses()
      for _, b in ipairs(v.brains) do
        local p = b.p
        if p.skill == 2 and p.here and p.inside and p.alive and not p.down and p.x and b.at == (p.placed or 0) + (p.turned or 0) then b.t, b.next = t, t + 1e9; A.think(b) end
        if p.skill == 2 and b.hop_at then b.next = t + 1e9 end
      end
    end
    tick(m, r)
  end
  local own = heads[o.id]
  local former   -- the heads of another version, for everybody whose skill ends in 1 at the fourth place (.9001)
  if env("OLD") then
    s.env.require("heads")
    local now = A.heads
    A.heads = {}; s.env.require(env("OLD")); former, A.heads = A.heads, now
  end
  heads[o.id] = function(b)   -- an expert is quicker of mind, not of foot: runs as a good one does
    local k = b.p.skill
    if k == 2 then b.c.run = math.min(b.c.run, 5.9); return E[o.id](b) elseif k == -1 then return L.naive(b) elseif k == -2 then return end
    if former and math.floor(k * 10000 + .5) % 10 == 1 then return former[o.id](b) end
    if o.numbers then b.numbers = o.numbers(b.p) end
    return own(b)
  end
  local last
  G.play(function(g)
    if o.each then o.each(g) end
    if g.m.r and g.m.r.over and last ~= g.m.r then last = g.m.r; if o.round then o.round(last, g) end end
  end)
  G.check()
  W.shove = shove
  return G
end
-- How often one of `a` is before one of `b` (skills): .5 is as good.
function L.ahead(results, a, b)
  local won, sum = 0, 0
  for _, x in ipairs(results) do for _, y in ipairs(results) do
    if a(x) and b(y) then sum = sum + 1; won = won + (x.place < y.place and 1 or x.place == y.place and .5 or 0) end
  end end
  return won, sum
end
function L.list(text)
  local l = {}
  for w in text:gmatch("[^,]+") do l[#l + 1] = L.KIND[w] or tonumber(w) end
  return l
end

if env("GAME") and not TUNE then
  local id, list, many, from = env("GAME"), L.list(env("LIST") or ".9,.9,.9,x,x,x"), tonumber(env("MANY") or 20), tonumber(env("FROM") or 1000)
  local see = env("SEE")
  local by = {}
  for k = 1, many do
    test(id .. " " .. k, function(s)
      local mine = {}
      for i = 1, #list do mine[i] = env("FIXED") and list[i] or list[(i + k - 1) % #list + 1] end
      local looked = 0
      local G = L.match(s, {id = id, list = mine, seed = from + k, plain = env("PLAIN"), each = see and function(g)
        local r = g.m.r
        if g.m.phase ~= "play" or g.s.now_ms < looked then return end
        looked = g.s.now_ms + tonumber(see)
        local line = {}
        for _, p in ipairs(r.players) do
          local b = g.w.bots[p.session]
          line[#line + 1] = p.alive and ("%s%.1f(%5.1f,%5.1f,%4.1f)%s%s%s"):format(p.pid, p.skill, b.x, b.y, b.z, b.fall and "F" or "", b.throw and "T" or "", b.order and b.order.go and (">%.0f,%.0f"):format(b.order.go.x, b.order.go.y) or "") or p.pid .. " -"
        end
        print(("%d %5.1f "):format(g.m.round, r:t() / 1000) .. table.concat(line, " "))
      end, round = function(r, g)
        if see then print("ROUND OVER") end
        for _, p in ipairs(r.players) do
          local e = by[p.skill] or {n = 0, up = 0, score = 0, home = 0, homes = 0, alive = 0, place = 0, first = 0, hits = 0, why = {}}
          by[p.skill] = e
          if not p.alive then local b = g.w.bots[p.session]; local y = b.why and (p.out_at - b.why_at) < 4500 and b.why or "floor"; e.why[y] = (e.why[y] or 0) + 1 end
          e.n, e.up, e.score, e.place = e.n + 1, e.up + ((p.out_at or r:now()) - r.t0) / 1000, e.score + p.score, e.place + r.place[p]
          e.alive, e.first, e.hits = e.alive + (p.alive and 1 or 0), e.first + (r.place[p] == 1 and 1 or 0), e.hits + (p.d.hits or p.d.rings or 0)
          if p.home then e.home, e.homes = e.home + (p.home - r.t0) / 1000, e.homes + 1 end
        end
      end})
      for _, e in ipairs(G.m.results) do local q = by[e.skill]; q.m, q.won, q.mp = (q.m or 0) + 1, (q.won or 0) + (e.place == 1 and 1 or 0), (q.mp or 0) + e.place end
    end)
  end
  test("table", function()
    local ks = {}
    for k in pairs(by) do ks[#ks + 1] = k end
    table.sort(ks)
    for _, k in ipairs(ks) do
      local e = by[k]
      local why = {}
      for _, y in ipairs({"shove", "beam", "wall", "floor"}) do if e.why[y] then why[#why + 1] = ("%s %.2f"):format(y, e.why[y] / e.n) end end
      print(("%-9s %4s  match place %.2f won %.2f | round place %.2f won %.2f up %5.1f s alive %.2f score %5.2f hits %.2f home %.2f at %5.1f s down by %s"):format(id, k == 2 and "EXP" or k == -1 and "walk" or k == -2 and "still" or k,
        e.mp / e.m, e.won / e.m, e.place / e.n, e.first / e.n, e.up / e.n, e.alive / e.n, e.score / e.n, e.hits / e.n, e.homes / e.n, e.homes > 0 and e.home / e.homes or 0, table.concat(why, ", ")))
    end
  end)
end
return L
