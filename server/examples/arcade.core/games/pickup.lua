-- Pickup Race: two laps round a course in the air. Stars give one thing to use: a boost, or a throw for the car in front.
local K = require("kit")
local G = {id = "pickup", category = "cars", min = 2, max = 8, fill = 6, minutes = 3, limit_s = 120, every = 200, rank = "finish", car = "slabs", clock = true, unit = "s", best_low = true}
G.LAPS, G.STEP = 2, 8       -- a step of the way is one slab; the road is two slabs wide
local LINE = 6              -- steps from the first corner to the start line
-- The corners of a course, in steps; closed, square, the first side along x and long enough for the start.
G.COURSES = {
  {{0, 0}, {14, 0}, {14, 6}, {8, 6}, {8, 11}, {0, 11}},
  {{0, 0}, {16, 0}, {16, 9}, {11, 9}, {11, 4}, {5, 4}, {5, 9}, {0, 9}},
  {{0, 0}, {12, 0}, {12, 5}, {17, 5}, {17, 12}, {6, 12}, {6, 7}, {0, 7}},
}
function G.rounds() return 2 end
-- The points of the way from the start line on, one every step: {x, y, heading}.
function G.way(corners, mirrored)
  local list = {}
  for i, c in ipairs(corners) do
    local e = corners[i % #corners + 1]
    local dx, dy = e[1] - c[1], e[2] - c[2]
    local n = math.abs(dx) + math.abs(dy)
    dx, dy = dx // n, dy // n
    for k = 0, n - 1 do list[#list + 1] = {x = c[1] + dx * k, y = (c[2] + dy * k) * (mirrored and -1 or 1), corner = k == 0} end
  end
  local lo, hi = {1e9, 1e9}, {-1e9, -1e9}
  for _, p in ipairs(list) do lo[1], hi[1], lo[2], hi[2] = math.min(lo[1], p.x), math.max(hi[1], p.x), math.min(lo[2], p.y), math.max(hi[2], p.y) end
  local out = {}
  for i = 1, #list do
    local p = list[(i - 1 + LINE) % #list + 1]
    out[i] = {x = (p.x - (lo[1] + hi[1]) / 2) * G.STEP, y = (p.y - (lo[2] + hi[2]) / 2) * G.STEP, corner = p.corner}
  end
  for i, p in ipairs(out) do p.heading = K.heading(p, out[i % #out + 1]) end
  return out
end
function G.make(n, rng, r)
  local s = K.stage()
  s.course = rng:int(1, #G.COURSES)
  s.way = G.way(G.COURSES[s.course], rng:chance(.5))
  -- Four slabs round every point of the way.
  local road, order = {}, {}
  local function key(x, y) return math.floor(x + .5) .. "," .. math.floor(y + .5) end
  for i, p in ipairs(s.way) do
    for _, d in ipairs({{-4, -4}, {4, -4}, {-4, 4}, {4, 4}}) do
      local x, y = p.x + d[1], p.y + d[2]
      if not road[key(x, y)] then road[key(x, y)] = s:add("slab", x, y, 0, {colour = i <= 1 and "cyan" or i % 6 == 0 and "violet" or nil}); order[#order + 1] = {x = x, y = y} end
    end
  end
  s.road = order
  -- Walls where the road turns; the straights are open.
  for _, c in ipairs(order) do
    local near = 1e9
    for _, p in ipairs(s.way) do if p.corner then near = math.min(near, math.max(math.abs(p.x - c.x), math.abs(p.y - c.y))) end end
    if near < 14 then
      for _, d in ipairs({{8, 0, 90}, {-8, 0, 90}, {0, 8, 0}, {0, -8, 0}}) do
        if not road[key(c.x + d[1], c.y + d[2])] then
          for _, k in ipairs({-2, 2}) do s:add("wall", c.x + d[1] / 2 + (d[3] == 0 and k or 0), c.y + d[2] / 2 + (d[3] == 90 and k or 0), 1.6, {yaw = d[3], colour = "coral"}) end
        end
      end
    end
  end
  local line = s.way[1]
  s:mark("gate", line.x, line.y, 0, {heading = line.heading, radius = 8, colour = "cyan"})
  -- Three stars in a row, every nine or ten steps, never in a corner.
  s.stars = {}
  for i = 5, #s.way - 3, 9 do
    local k = i
    while s.way[k].corner or s.way[k % #s.way + 1].corner do k = k - 1 end
    local p = s.way[k]
    local a = math.rad(p.heading + 90)
    for _, side in ipairs({-4.6, 0, 4.6}) do s.stars[#s.stars + 1] = {x = p.x + math.sin(a) * side, y = p.y + math.cos(a) * side} end
  end
  for i, g in ipairs(s.stars) do s:mark("beacon", g.x, g.y, .8, {radius = .9, colour = "violet"}); g.id = i + 1 end
  for i = 1, n do   -- two in a row behind the line, everybody heading along the road; with an odd number the last one has the row alone
    local row, at = (i - 1) // 2, (i - 1) % 2
    s:spawn(line.x - 5 - row * 6.2, line.y + (at - .5) * 7, 0, line.heading)
  end
  s.grid = true   -- the front row is worth a lot: in the second round it is for those from behind
  s.shown = {way = s.way}   -- the road, as everybody sees it: for the AI players
  r.data = {homes = 0}
  return s
end
function G.start(r)
  for _, p in ipairs(r.players) do p.d.i = -4 end
  r:toast(nil, r:say("laps", {n = G.LAPS}))
end
-- Where somebody is on the way: the nearest point a little before or after the last one, so nobody takes a short cut.
function G.follow(way, i, x, y)
  local best, near
  for k = i - 3, i + 9 do
    local p = way[(k % #way) + 1]
    local e = math.max(math.abs(p.x - x), math.abs(p.y - y))
    if e < 12 and (not near or e < near - .01) then best, near = k, e end
  end
  return best or i
end
local function item(r, p)
  local ahead = 0
  for _, o in ipairs(r.players) do if o.alive and o.score > p.score then ahead = ahead + 1 end end
  -- The further back, the more often a boost; in front mostly the other one.
  return r.rng:chance(#r.players > 1 and .3 + .6 * ahead / (#r.players - 1) or 1) and "boost" or "throw"
end
local function past(p, g)   -- how near the line from the last look to now came to a star
  local ax, ay = p.d.lx or p.x, p.d.ly or p.y
  local dx, dy = p.x - ax, p.y - ay
  local l = dx * dx + dy * dy
  local t = l > 0 and l < 900 and K.clamp(((g.x - ax) * dx + (g.y - ay) * dy) / l, 0, 1) or 1
  return math.sqrt((ax + dx * t - g.x) ^ 2 + (ay + dy * t - g.y) ^ 2)
end
function G.tick(r)
  local s, d = r.stage, r.data
  r:poses()
  local full = #s.way * G.LAPS
  for _, p in ipairs(r:where()) do
    if p.z > -2 and p.d.i then
      local i = G.follow(s.way, p.d.i, p.x, p.y)
      p.d.i = i
      if not p.home then
        if i > 0 and i * 10 > p.score then
          local lap = i // #s.way
          if lap > (p.d.lap or 0) then p.d.lap = lap; if lap == G.LAPS - 1 then r:banner(p, r:say("last"), "", {tone = "info", ms = 1500}) end end
          r:score(p, i * 10 - p.score)
        end
        if i >= full then
          p.home, d.homes = r:now(), d.homes + 1
          r:toast(nil, r:say("home", {name = p.name}), "good")
          if d.homes == 1 then r.ends = math.min(r.ends, r:now() + 25000); r:clock(r.ends - r:now(), 5) end
        end
      end
    end
  end
  for _, g in ipairs(s.stars) do   -- two cars at one star: it is for the one who came nearer to its middle
    local best, near
    for _, p in ipairs(g.gone and {} or r:where()) do
      if p.z > -2 and p.d.i and not p.home and not p.d.item then local e = past(p, g); if e < 3 and (not near or e < near) then best, near = p, e end end
    end
    if best then
      g.gone, best.d.item = true, item(r, best)
      r:unmark({g.id})
      r:after(5000, function() g.gone = nil; r:marks({{id = g.id, kind = "beacon", x = g.x, y = g.y, z = .8, radius = .9, colour = "violet"}}) end)
      r:toast(best, r:say(best.d.item == "boost" and "got_boost" or "got_throw"), "good")
      r:redraw()
    end
  end
  for _, p in ipairs(r:where()) do if p.z > -2 and p.d.i then p.d.lx, p.d.ly = p.x, p.y end end
end
function G.key(r, p)
  if not p.d.item or p.home then return end
  r:poses()
  if p.d.item == "boost" then
    local a = math.rad(p.heading or 0)
    r:push(p, math.sin(a) * 12, math.cos(a) * 12, 0)
  else
    local best, near
    for _, o in ipairs(r:where(p)) do
      local ahead = (o.d.i or 0) - (p.d.i or 0)
      if not o.home and ahead >= 0 and ahead <= 7 and (o.score > p.score or ahead > 0) and (not near or ahead < near) and r:now() - (o.d.thrown or -9999) > 3000 then best, near = o, ahead end
    end
    if not best then return r:toast(p, r:say("nobody")) end   -- kept for later
    best.d.thrown = r:now()
    local a = math.rad((best.heading or 0) + (r.rng:chance(.5) and 90 or -90))
    r:push(best, math.sin(a) * 2.5, math.cos(a) * 2.5, 5.5)
    r:toast(best, r:say("thrown", {name = p.name}), "bad")
    r:toast(p, r:say("hit", {name = best.name}), "good")
  end
  p.d.item = nil
  r:redraw()
end
function G.fell(r, p)
  local at = r.stage.way[((p.d.i or 0) % #r.stage.way) + 1]
  p.d.lx = nil
  r:back(p, {x = at.x, y = at.y, z = 0, heading = at.heading}, 900)
end
function G.car_lost(r, p) if not p.home then r:seat(p, p.at); G.fell(r, p) end end
function G.done(r)
  for _, p in ipairs(r.players) do if p.alive and not p.home then return false end end
  return true
end
function G.fine(r, p) return -((p.home or r:now() + 1000) - r.t0) end   -- equal points: the shorter time in all
function G.keys(r) return {{key = "action", label = r:say("key")}} end
local function lap(p) return K.clamp((p.d.lap or 0) + 1, 1, G.LAPS) end
function G.top(r, p) return {{label = r:say("lap"), value = lap(p) .. " / " .. G.LAPS}, {label = r:say("item"), value = r:say(p.d.item or "none")}} end
function G.note(r, p) return p.home and r:say("done") or r:say("lap_n", {n = lap(p)}) end
function G.best(r, p) return p.home and math.floor((p.home - r.t0) / 100) / 10 or nil end
return G
