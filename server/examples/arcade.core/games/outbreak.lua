-- Outbreak: one hit from an infected player and you are infected too. Points for staying clean and for catching others.
local K, C = require("kit"), require("common")
local G = {id = "outbreak", category = "weapons", min = 2, max = 10, fill = 6, minutes = 4, limit_s = 100, every = 500, rank = "score", armed = true, team_game = true,
           rules = {damage = "teams"}, unit = "points", colours = {"cyan", "coral"}}
local CLEAN, SICK = 1, 2
local EMPTY = 45000   -- from here on nobody has a round left
function G.rounds(n) return n == 3 and 3 or 2 end
function G.make(n, rng, r)
  local s = K.yard(rng, math.min(6, C.yard_size(n) + 1), n)
  s.spread = true
  -- Who starts infected: everybody once before anybody twice.
  local m = r.m
  m.zero = m.zero or {}
  local list = rng:shuffle({table.unpack(r.players)})
  for i, p in ipairs(list) do p.d.i = i end
  table.sort(list, function(a, b) local x, y = m.zero[a.pid] or 0, m.zero[b.pid] or 0; if x ~= y then return x < y end return a.d.i < b.d.i end)
  for _, p in ipairs(r.players) do p.team, p.colour = CLEAN, "cyan" end
  for i = 1, n >= 10 and 2 or 1 do
    local p = list[i]
    m.zero[p.pid] = (m.zero[p.pid] or 0) + 1
    p.team, p.colour, p.d.first = SICK, "coral", true
  end
  r.data = {}
  return s
end
function G.armed(r, p)
  if p.team == SICK then r:give(p, {"machete"})
  elseif r.data.empty then r:give(p, {})
  else r:give(p, {"pistol"}, {ammo = 60}) end
end
local function clean(r) local l = {}; for _, p in ipairs(r.players) do if p.alive and p.team == CLEAN then l[#l + 1] = p end end return l end
function G.start(r)
  local sick
  for _, p in ipairs(r:alive()) do sick = sick or p.team == SICK end
  if not sick and #clean(r) > 1 then G.infect(r, r.rng:pick(clean(r))) end   -- the first one has gone before it began
  for _, p in ipairs(r:alive()) do
    if p.team == SICK then r:banner(p, r:say("first"), r:say("you_text"), {colour = "coral", tone = "bad"}); r:toast(nil, r:say("start", {name = p.name}), "bad") end
  end
  -- Nobody hides until the end: when the time is up it jumps to the clean player who is nearest to an infected one.
  local wait = math.floor(K.clamp(75000 / math.max(1, #clean(r)), 5000, 30000))
  local function jump()
    r:poses()
    local best, near
    for _, p in ipairs(clean(r)) do
      for _, o in ipairs(r.players) do
        if o.alive and o.team == SICK and o.x and p.x then local e = K.dist(p, o); if not near or e < near then best, near = p, e end end
      end
    end
    if best then r:toast(nil, r:say("jump", {name = best.name}), "bad"); G.infect(r, best) end
    if not r.ending then r:clock(wait, 5); r:after(wait, jump) end
  end
  r:clock(wait, 5)
  r:after(wait, jump)
  r:every(10000, function() for _, p in ipairs(clean(r)) do r:score(p, 1) end end)
  r:after(EMPTY, function()
    r.data.empty = true
    for _, p in ipairs(clean(r)) do if not p.down then r:give(p, {}); r:banner(p, r:say("empty"), r:say("empty_text"), {tone = "bad"}) end end
  end)
end
function G.infect(r, p, by)
  if p.team == SICK then return end
  if by then r:score(by, 3) end
  p.team, p.colour, p.d.sick_at = SICK, "coral", r:now()
  local left = #clean(r)
  r:side(p)
  if not p.down then G.armed(r, p) end
  r:banner(p, r:say("you"), r:say("you_text"), {colour = "coral", tone = "bad"})
  r:toast(nil, r:say("x", {name = p.name, left = left}), "bad")
  if left == 0 then
    r:score(p, 5)     -- the last one clean
    r:toast(nil, r:say("last", {name = p.name}), "good")
    r:finish()
  end
end
function G.hit(r, p, _, by) if by and by.team == SICK and p.team == CLEAN then G.infect(r, p, by) end end
function G.died(r, p, killer)
  if p.team == SICK and killer and killer.team == CLEAN then killer.d.stops = (killer.d.stops or 0) + 1 end
  if p.team == CLEAN then G.infect(r, p, killer and killer.team == SICK and killer or nil) end
  if not r.ending then C.respawn(r, p, 2500, G.armed) end
end
function G.fell(r, p) C.respawn(r, p, 500, G.armed) end
-- Whoever comes back comes back infected: leaving is no way to stay clean.
function G.again(r, p)
  G.infect(r, p)
  C.respawn(r, p, 500, G.armed)
end
function G.left(r, gone)   -- `gone` still counts as playing here
  local sick, up = 0, {}
  for _, p in ipairs(clean(r)) do if p ~= gone then up[#up + 1] = p end end
  for _, p in ipairs(r.players) do if p ~= gone and p.alive and p.here and p.team == SICK then sick = sick + 1 end end
  if sick == 0 and #up > 1 then G.infect(r, r.rng:pick(up)) elseif #up == 0 or sick == 0 then r:finish() end
end
-- As many points at the same moment: who stopped more of the infected.
function G.order(_, a, b)
  if a.score ~= b.score then return a.score > b.score end
  if (a.d.stops or 0) ~= (b.d.stops or 0) then return (a.d.stops or 0) > (b.d.stops or 0) end
  if a.score_at ~= b.score_at then return a.score_at < b.score_at end
end
function G.timeout(r) for _, p in ipairs(clean(r)) do r:score(p, 5) end end
function G.top(r, p) return {{label = r:say("clean"), value = #clean(r)}, {label = r:say("points"), value = p.score}} end
function G.note(r, p) return r:say("n_points", {n = p.score}) end
function G.best(_, p) return p.score end
return G
