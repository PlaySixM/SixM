-- Skyline Run: an obstacle course, three of them, first to the end. A fall starts again at the last gate.
local K = require("kit")
local G = {id = "skyline", category = "race", min = 2, max = 12, fill = 8, minutes = 4, limit_s = 210, every = 500, rank = "finish", unit = "s", best_low = true, clock = true}
G.CRUMBLE = 1300   -- ms until a plate that was stepped on falls: enough from edge to edge and over the gap, not to stand still
function G.rounds() return 1 end

-- What a course is made of. Each part starts at the edge (0, y, z) of a platform and returns where the next platform's edge is.
-- `way` collects the points a runner goes through: {x, y, z}; a test runs all of them.
local PART = {}
function PART.steps(s, y, z, rng, way)       -- plates, left and right, a little higher each time
  local x = 0
  for _ = 1, 5 do
    local gap = rng:float(1.6, 2.8)
    x = K.clamp(x + (rng:chance(.5) and 1 or -1) * rng:float(1, 2.4), -5, 5)
    y, z = y + gap + 4, z + .5
    s:add("tile", x, y - 2, z, {colour = "violet"})
    way[#way + 1] = {x = x, y = y - 2, z = z}
  end
  return y + 1.5, z
end
function PART.sliders(s, y, z, rng, way)     -- plates that slide from side to side
  for i = 1, 4 do
    y = y + 2 + 4
    local d = i % 2 == 0 and 1 or -1
    s:add("tile", -3 * d, y - 2, z, {colour = "cyan", motion = {type = "slide", by = {x = 6 * d, y = 0, z = 0}, period_ms = 7000 + rng:int(0, 4) * 400}})
    way[#way + 1] = {x = 0, y = y - 2, z = z, slide = #s.pieces}
  end
  return y + 1.8, z
end
function PART.pillars(s, y, z, rng, way)     -- tops of pillars, one metre wide
  local x = 0
  for _ = 1, 6 do
    y = y + 1 + rng:float(1.3, 1.9)
    x = K.clamp(x + rng:float(-1.2, 1.2), -4, 0)   -- the other row is 6 m beside it, and has to end in front of the platform too
    s:add("pillar", x, y - .5, z, {colour = "amber"})
    s:add("pillar", x + 6, y - .5, z, {colour = "amber"})
    way[#way + 1] = {x = x, y = y - .5, z = z}
  end
  return y + 1.5, z
end
function PART.beams(s, y, z, rng, way)       -- long narrow beams
  local x = rng:float(-1.5, 1.5)
  for _ = 1, 2 do
    y = y + 1.2 + 12
    for _, o in ipairs({0, 5}) do s:add("beam", x + o, y - 6, z, {yaw = 90, colour = "lime"}) end
    way[#way + 1] = {x = x, y = y - 11.5, z = z}
    way[#way + 1] = {x = x, y = y - .4, z = z}
    x = x + rng:float(-.9, .9)   -- from a narrow beam only a little to the side
  end
  return y + 1.2, z
end
function PART.crumble(s, y, z, rng, way)     -- plates that fall behind the runner and come back
  for _ = 1, 5 do
    y = y + 1.6 + 4
    local side = rng:chance(.5) and 1 or -1
    for _, x in ipairs({-2.1, 2.1}) do s.crumbles[s:add("tile", x, y - 2, z, {colour = "coral"})] = true end
    way[#way + 1] = {x = 2.1 * side, y = y - 2, z = z}
  end
  return y + 1.6, z
end
function PART.ramp(s, y, z, _, way)          -- up a ramp, down a drop
  local run = 8 * math.cos(math.rad(20))
  local rise = 8 * math.sin(math.rad(20))
  for _, x in ipairs({-4.2, 0, 4.2}) do s:add("ramp", x, y + run / 2, z + rise / 2, {pitch = 20, colour = "violet"}) end
  way[#way + 1] = {x = 0, y = y + .3, z = z}
  way[#way + 1] = {x = 0, y = y + run - .2, z = z + rise}
  for i = -1, 1 do s:add("tile", i * 4, y + run + 2, z + rise) end
  way[#way + 1] = {x = 0, y = y + run + 3, z = z + rise}
  return y + run + 4 + 2, z + rise - .6
end
function PART.sweep(s, y, z, rng, way)       -- a floor with a beam turning over it, low enough to jump
  local rate = rng:int(55, 75) * (rng:chance(.5) and 1 or -1)
  for j = 1, 4 do for i = -1, 1 do s:add("tile", i * 4, y + j * 4 - 2, z) end end
  s:add("beam", 0, y + 8, z + .75, {yaw = 0, colour = "coral", motion = {type = "spin", rate = rate}})
  s:add("pillar", 0, y + 8, z + 1.4, {colour = "dark"})
  for d = 2, 14, 4 do way[#way + 1] = {x = 3.5, y = y + d, z = z} end
  return y + 16 + 1.8, z
end
function PART.glass(s, y, z, rng, way)       -- two panes in a row, one holds; broken ones come back after a while
  for _ = 1, 4 do
    y = y + 1.3 + 2
    local hold = rng:chance(.5) and 1 or -1
    for _, d in ipairs({-1, 1}) do
      local id = s:add("glass", d * 1.55, y - 1, z)
      if d ~= hold then s.weak[id] = true end
    end
    way[#way + 1] = {x = 1.55 * hold, y = y - 1, z = z}
  end
  return y + 1.3, z
end

local COURSES = {
  {"steps", "sliders", "beams", "ramp", "sweep", "pillars"},
  {"ramp", "pillars", "crumble", "steps", "glass", "sliders", "beams"},
  {"sliders", "sweep", "crumble", "glass", "sweep", "steps"},
}
-- With more than eight there is a crowd at every jump: four parts instead of six or seven.
local SHORT = {{"steps", "beams", "ramp", "pillars"}, {"ramp", "crumble", "glass", "beams"}, {"sliders", "crumble", "sweep", "steps"}}
local LONG = 200   -- half the course may be this far from the middle
function G.make(n, rng, r)
  local s = K.stage()
  s.course = (r.data.course or rng:int(1, #COURSES))
  s.gates, s.crumbles, s.weak, s.way = {}, {}, {}, {}
  -- Wide enough for all at the start; the gates are as wide as the start is, nobody waits at a door.
  local y, z = 0, 0
  local function platform(deep, wide, colour)
    local ids = {}
    for i = 1, wide do for j = 1, deep do ids[#ids + 1] = s:add("tile", (i - (wide + 1) / 2) * 4, y + j * 4 - 2, z, {colour = colour}) end end
    local k = #s.gates + 1
    s.gates[k] = {x = 0, y = y + deep * 2, z = z, ids = ids, wide = wide}
    for _, id in ipairs(ids) do s.gate_of = s.gate_of or {}; s.gate_of[id] = k end
    for _, d in ipairs({.5, 3.5, deep * 4 - 3.5, deep * 4 - .5}) do s.way[#s.way + 1] = {x = 0, y = y + d, z = z, gate = k} end
    y = y + deep * 4
  end
  platform(2, n > 8 and 5 or 3)
  local parts = (n > 8 and SHORT or COURSES)[s.course]
  for i, name in ipairs(parts) do
    y, z = PART[name](s, y, z, rng, s.way)
    platform(i == #parts and 2 or 1, i == #parts and 5 or 3, i == #parts and "cyan" or nil)
  end
  -- The middle of the course is the middle of the stage.
  s.shift = y / 2
  if s.shift > LONG then msix.log.warn("arcade: skyline course " .. s.course .. " is " .. math.floor(y) .. " m long") end
  for _, p in ipairs(s.pieces) do p.y = p.y - s.shift end
  for _, w in ipairs(s.way) do w.y = w.y - s.shift end
  for k, g in ipairs(s.gates) do
    g.y = g.y - s.shift
    if k > 1 then s:mark("gate", g.x, g.y, g.z, {heading = 0, radius = 5, colour = k == #s.gates and "cyan" or "amber"}) end
  end
  local per = n > 8 and 8 or 4
  for i = 1, n do
    local row, at = (i - 1) // per, (i - 1) % per
    s:spawn((at - (per - 1) / 2) * (n > 8 and 2.3 or 2.8), s.gates[1].y + 2.6 - row * 2.4, 0, 0)
  end
  r.data.homes = 0
  return s
end
function G.start(r)
  for _, p in ipairs(r.players) do p.d.gate = 1 end
  r:toast(nil, r:say("courses")[r.stage.course])
end
-- A gate further on. After a stall the server may never have seen somebody on the one before, so that one is not asked for; only
-- the way there has to be possible in the time, at more than anybody runs.
local FASTEST = 9
function G.reach(r, p, k)
  local s, d, was = r.stage, r.data, p.d.gate or 1
  if k and k > was and not p.home then
    if k > was + 1 and (s.gates[k].y - s.gates[was].y) / FASTEST * 1000 > r:now() - (p.d.gate_at or r.t0) then return end
    p.d.gate, p.d.gate_at = k, r:now()
    r:score(p, k * 1000 - p.score)
    local passed = {}
    for i = was, k - 1 do passed[#passed + 1] = i end
    r:unmark(passed, p)
    if k == #s.gates then
      p.home, d.homes = r:now(), d.homes + 1
      r:toast(nil, r:say("home", {name = p.name}), "good")
      if d.homes == 1 or d.homes == 3 then   -- the others get half a minute, after the third less
        r.ends = math.min(r.ends, r:now() + (d.homes == 1 and 35000 or 20000))
        r:clock(r.ends - r:now(), 10)
      end
    end
  end
end
function G.step(r, p, e)
  local s, d = r.stage, r.data
  G.reach(r, p, s.gate_of[e.piece])
  if s.crumbles[e.piece] and not d[e.piece] then
    d[e.piece] = true
    r:drop({e.piece}, G.CRUMBLE, "crack")
    r:after(4500, function() r:set({e.piece}, "normal"); d[e.piece] = nil end)
  elseif s.weak[e.piece] and not d[e.piece] then
    d[e.piece] = true
    r:drop({e.piece}, 0)
    r:after(6000, function() r:set({e.piece}, "normal"); d[e.piece] = nil end)
  end
end
function G.tick(r)   -- how far between two gates, for the places
  r:poses()
  local s = r.stage
  for _, p in ipairs(r:where()) do
    G.reach(r, p, s.gate_of[p.piece or 0])
    local a, b = s.gates[p.d.gate or 1], s.gates[(p.d.gate or 1) + 1]
    if b and not p.home and p.z > a.z - 3 then
      local v = (p.d.gate or 1) * 1000 + math.floor(K.clamp((p.y - a.y) / (b.y - a.y), 0, .99) * 20) * 50
      if v > p.score then r:score(p, v - p.score) end
    end
  end
end
function G.fell(r, p)
  local g = r.stage.gates[p.home and #r.stage.gates or p.d.gate or 1]
  p.d.gate_at = r:now()
  r:back(p, {x = r.rng:float(-(g.wide * 2 - 1), g.wide * 2 - 1), y = g.y - .8, z = g.z, heading = 0}, 600)
end
function G.done(r)
  for _, p in ipairs(r.players) do if p.alive and not p.home then return false end end
  return true
end
function G.top(r, p) return {{label = r:say("gate"), value = ((p.d.gate or 1) - 1) .. " / " .. #r.stage.gates - 1}} end
function G.note(r, p) return p.home and r:say("done") or r:say("note", {n = (p.d.gate or 1) - 1}) end
function G.best(r, p) return p.home and math.floor((p.home - r.t0) / 100) / 10 or nil end
return G
