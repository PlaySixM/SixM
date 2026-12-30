-- Swap Drive (ours): rings go into the car, the middle turns them into points, and every 25 seconds everybody sits in the next one's
-- car, with everything that is in it.
local K = require("kit")
local G = {id = "swap", category = "cars", min = 2, max = 8, fill = 6, minutes = 2, limit_s = 129, every = 200, rank = "score", car = "yard", unit = "points"}
G.LEG, G.LEGS = 25000, 5
G.BANK, G.RING = 6, 3.4   -- metres
function G.rounds() return 1 end
function G.make(n, _, r)
  local s = K.stage()
  local side = n <= 4 and 5 or n <= 8 and 6 or 7
  s.half = side * 8
  s.cells = s:grid("floor", side, 16, 0, function(i, j) return not ((i == 1 or i == side) and (j == 1 or j == side)) end)
  for _, c in ipairs(s.cells) do if (c.i + c.j) % 2 == 0 then s.at[c.id].colour = "violet" end end
  s:ring(n, s.half * .55, 0)
  s:mark("ring", 0, 0, .06, {radius = G.BANK, colour = "white"})
  r.data = {rings = {}, n = 0, leg = 1}
  return s
end
-- A ring lies on the floor, away from the middle, from the other rings and from every car.
local function new_ring(r)
  local d, best, far = r.data, nil, -1
  for _ = 1, 10 do
    local c = r.rng:pick(r.stage.cells)
    local at = {x = c.x + r.rng:float(-5, 5), y = c.y + r.rng:float(-5, 5)}
    local near = K.dist(at, {x = 0, y = 0}) - 12
    for _, g in pairs(d.rings) do near = math.min(near, K.dist(at, g) - 6) end
    for _, p in ipairs(r:where()) do near = math.min(near, K.dist(at, p) - 8) end
    if near > far or not best then best, far = at, near end
  end
  d.n = d.n % 80 + 1
  d.rings[d.n + 1] = best
  r:marks({{id = d.n + 1, kind = "ring", x = best.x, y = best.y, z = .06, radius = G.RING, colour = "lime"}})
end
-- Whose car everybody gets: once round everybody who is still there.
local function chain(r, gone)   -- `gone` is leaving and still counts as playing here
  local list = {}
  for _, p in ipairs(r:alive()) do if p ~= gone then list[#list + 1] = p end end
  for i, p in ipairs(list) do p.d.next = list[i % #list + 1] end
end
local function leg(r)
  local d = r.data
  r:clock(G.LEG, 5)
  chain(r)
  r:redraw()
  r:after(G.LEG - 5000, function() if d.leg < G.LEGS then r:toast(nil, r:say("soon"), "bad") end end)
  r:after(G.LEG, function()
    if d.leg >= G.LEGS then return r:finish() end
    d.leg = d.leg + 1
    G.swap(r)
    leg(r)
  end)
end
function G.swap(r)
  r:poses()
  chain(r)
  local list, had = r:alive(), {}
  for _, p in ipairs(list) do
    -- Where a car is falling or gone, its last place on the floor.
    local ok = not p.down and p.z and p.z > -1 and p.x
    local at = ok and p or p.d.good or p.at
    had[p] = {x = at.x, y = at.y, z = 0, heading = at.heading or 0, load = p.d.load or 0}
  end
  for _, p in ipairs(list) do
    local c = had[p.d.next]
    p.d.load = c.load
    r:put(p, c, 900)
    r:banner(p, r:say("swapped"), r:say(c.load > 0 and "in_it" or "empty", {name = p.d.next.name, n = c.load}), {tone = c.load > 0 and "good" or "info", ms = 2000})
  end
end
function G.start(r)
  for _, p in ipairs(r.players) do p.d.load = 0 end
  for _ = 1, #r.players + 1 do new_ring(r) end
  leg(r)
end
function G.tick(r)
  local d = r.data
  r:poses()
  local taken = {}
  for _, p in ipairs(r:where()) do
    if p.z > -.6 and p.piece then
      p.d.good = {x = p.x, y = p.y, heading = p.heading}
      if (p.d.load or 0) > 0 and K.dist(p, {x = 0, y = 0}) < G.BANK then
        r:score(p, p.d.load)
        r:toast(p, r:say("banked", {n = p.d.load}), "good")
        p.d.load = 0
      end
      for id, g in pairs(d.rings) do
        if K.dist(p, g) < G.RING and not taken[id] then taken[id] = true; p.d.load = (p.d.load or 0) + 1; r:redraw() end
      end
    end
  end
  local ids = {}
  for id in pairs(taken) do ids[#ids + 1] = id end
  table.sort(ids)
  if #ids > 0 then
    for _, id in ipairs(ids) do d.rings[id] = nil end
    r:unmark(ids)
    for _ = 1, #ids do new_ring(r) end
  end
end
function G.fell(r, p)   -- what was in the car is lost
  if (p.d.load or 0) > 0 then r:toast(p, r:say("lost", {n = p.d.load}), "bad") end
  p.d.load = 0
  r:redraw()
  r:back(p, r.rng:pick(r.stage.spawns), 1200)
end
function G.car_lost(r, p) r:seat(p, p.at); G.fell(r, p) end
function G.left(r, p) chain(r, p); r:redraw() end
function G.top(r, p)
  return {{label = r:say("load"), value = p.d.load or 0}, {label = r:say("points"), value = p.score}, r.data.leg < G.LEGS and p.d.next and {label = r:say("next"), value = p.d.next.name} or nil}
end
function G.note(r, p) return r:say("pair", {n = p.score, load = p.d.load or 0}) end
function G.best(_, p) return p.score end
return G
