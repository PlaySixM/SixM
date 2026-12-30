-- Gap Wall: walls with one gap come at the players, from every side, faster and with smaller gaps.
local K, C = require("kit"), require("common")
local G = {id = "gaps", category = "falling", min = 2, max = 8, fill = 6, minutes = 3, limit_s = 105, every = 500, unit = "walls"}
local WALLS = 16
local FROM = 24     -- metres from the middle where a wall starts and ends
-- The four ways a wall can come: along +y, -y, +x, -x. `turn` is the wall's yaw.
local WAYS = {{0, 1, 0, "back"}, {0, -1, 0, "front"}, {1, 0, 90, "left"}, {-1, 0, 90, "right"}}
function G.rounds() return 2 end

-- The whole row of walls, made before the round: {at, ms, way, gap, wide, low, ids}.
function G.plan(half, rng)
  local list, at, last = {}, 1500, nil
  local function near(v) return K.clamp(v, -half + 2.2, half - 2.2) end
  for i = 1, WALLS do
    local hard = (i - 1) / (WALLS - 1)
    local w = {ms = math.floor(K.lerp(7800, 4000, hard)), wide = K.lerp(3.6, 2.3, hard), low = i > 4 and i % 5 == 0}
    -- When the wall is over the near edge and over the far one, as parts of its way (it starts and ends softly).
    w.enter, w.leave = .32, .68
    local gap_ms = math.floor(K.lerp(5400, 2300, hard))
    w.at = at
    if last then
      -- Time from the last wall leaving the floor to this one reaching it decides how far away the gap may be.
      local free = (w.at + w.ms * w.enter - (last.at + last.ms * .5)) / 1000 - K.REACT
      local reach = math.max(0, free * K.RUN)
      if reach > half * 2 and rng:chance(.45) then w.way = rng:int(1, 4) else w.way = last.way end
      if w.way == last.way then w.gap = near(last.gap + rng:float(-1, 1) * math.min(reach, half * 2))
      else w.gap = near(rng:float(-half, half)) end
      -- The same place three times in a row would be a rest.
      if not w.low and math.abs(w.gap - last.gap) < 2 and reach > 6 then w.gap = near(last.gap + (last.gap > 0 and -1 or 1) * math.min(reach, 7)) end
      if w.low then w.gap = last.gap; w.way = last.way end
    else w.way, w.gap = rng:int(1, 4), 0 end
    list[i], last = w, w
    at = at + gap_ms
  end
  return list
end
function G.make(n, rng, r)
  local s = K.stage()
  local side = n <= 6 and 5 or 6
  local half = side * 2
  s.half = half
  s.cells = s:grid("tile", side, K.TILE, 0)
  for _, c in ipairs(s.cells) do c.ring = K.ring_of(c, side); if (c.i + c.j) % 2 == 0 then s.at[c.id].colour = "violet" end end
  s.walls = G.plan(half, rng)
  for _, w in ipairs(s.walls) do
    local dx, dy, yaw = WAYS[w.way][1], WAYS[w.way][2], WAYS[w.way][3]
    w.ids = {}
    local function piece(kind, along, z, colour)   -- `along` the wall; the wall itself goes along (dx, dy)
      local x, y = -dx * FROM, -dy * FROM
      if dx == 0 then x = along else y = along end
      w.ids[#w.ids + 1] = s:add(kind, x, y, z, {yaw = yaw, colour = colour, gone = true})
    end
    if w.low then
      for _, a in ipairs(half > 10 and {-8, 0, 8} or {-6, 6}) do piece("beam", a, .75, "lime") end
    else
      local a = w.gap - w.wide / 2 - 2
      while a > -half - 3.9 do piece("wall", a, 4.02, "coral"); a = a - 3.9 end
      a = w.gap + w.wide / 2 + 2
      while a < half + 3.9 do piece("wall", a, 4.02, "coral"); a = a + 3.9 end
    end
  end
  C.spawns_on(s, s.cells, n, half * .55)
  r.data = {passed = 0}
  return s
end
function G.start(r)
  local s, d = r.stage, r.data
  for i, w in ipairs(s.walls) do
    local way = WAYS[w.way]
    r:after(w.at, function()
      r:set(w.ids, "normal")
      r:move(w.ids, {type = "move", by = {x = way[1] * FROM * 2, y = way[2] * FROM * 2, z = 0}, period_ms = w.ms})
      d.now = w
      if w.low then r:toast(nil, r:say("low"), "info")
      elseif i == 1 or s.walls[i - 1].way ~= w.way then r:toast(nil, r:say("side", {side = r:say(way[4])}), "info") end
    end)
    r:after(w.at + w.ms, function()
      r:set(w.ids, "gone")
      d.passed = i
      for _, p in ipairs(r.players) do if p.alive then p.score = i end end
      r:redraw()
    end)
  end
  local plan, at, inner = {}, s.walls[#s.walls].at - 6000, {}
  for ring = 1, 3 do
    local ids = {}
    for _, c in ipairs(s.cells) do if c.ring == ring then ids[#ids + 1] = c.id end end
    if ring == 1 then plan[1] = {at = at, warn = 4000, ids = ids}; at = at + 8000
    else for _, id in ipairs(ids) do inner[#inner + 1] = id end end
  end
  C.falls(r, plan, true)
  r:after(at, function() C.shoving(r) end)
  C.one_by_one(r, inner, at + 2500, {slow = 1500, fast = 900})
end
function G.top(r) return {{label = r:say("walls"), value = r.data.passed}} end
function G.best(_, p) return p.score end
return G
