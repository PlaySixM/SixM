-- Paint Run: steps paint plates. Up to five play alone, more in teams.
local K, C = require("kit"), require("common")
local G = {id = "paint", category = "race", min = 2, max = 12, fill = 8, minutes = 3, limit_s = 75, every = 100, rank = "score", clock = true, colour_each = true, unit = "plates",
           colours = {"coral", "cyan", "lime", "violet", "white"}}   -- amber is the bolt's
function G.rounds() return 2 end
-- As many teams as can be the same size; when none can, two.
function G.sides(n)
  if n <= 5 then return 0 end
  for _, k in ipairs({4, 5, 3, 2}) do if n % k == 0 and n / k >= 2 then return k end end
  return 2
end
function G.make(n, rng, r)
  local s = K.stage()
  s.side = n <= 2 and 7 or n <= 4 and 8 or n <= 8 and 10 or 12
  s.cells = s:grid("tile", s.side, K.TILE, 0, K.SHAPES[rng:pick(n > 4 and {"square", "disc", "ring", "corners"} or {"square", "disc", "corners"})])
  C.spawns_on(s, s.cells, n, s.side * 1.6)
  r.data = {owner = {}, has = {}, at = {}, cell = {}, bolts = {}, new = {}, spot = {}}
  for _, c in ipairs(s.cells) do r.data.cell[c.id], r.data.spot[c.i * 100 + c.j] = c, c end
  return s
end
local function side_of(p) return p.team or p end
local function size(r, side) local n = 0; for _, p in ipairs(r.players) do if side_of(p) == side then n = n + 1 end end return n end
-- What is compared: plates for each player of a side, so a smaller team is not worse off.
function G.value(r, p)
  local side = side_of(p)
  r.data.size = r.data.size or {}
  r.data.size[side] = r.data.size[side] or math.max(1, size(r, side))
  return (r.data.has[side] or 0) / r.data.size[side]
end
local function take(r, p, c)
  local d, side = r.data, side_of(p)
  local was = d.owner[c.id]
  if was == side then return end
  if was then d.has[was] = d.has[was] - 1 end
  d.owner[c.id], d.has[side], d.at[side] = side, (d.has[side] or 0) + 1, r:now()
  d.new[p.colour] = d.new[p.colour] or {}
  d.new[p.colour][c.id] = true
  for k, l in pairs(d.new) do if k ~= p.colour then l[c.id] = nil end end
  p.d.painted = (p.d.painted or 0) + 1
  r:redraw()
end
function G.start(r)
  r:every(7000, function()
    local d, free = r.data, {}
    if K.count(d.bolts) >= (#r.players > 8 and 3 or 2) then return end
    for _, c in ipairs(r.stage.cells) do
      local near = false
      for _, p in ipairs(r:where()) do if K.dist(p, c) < 7 then near = true end end
      if not near and not d.bolts[c.id] then free[#free + 1] = c end
    end
    if #free == 0 then return end
    local c = r.rng:pick(free)
    d.bolts[c.id] = true
    r:paint({c.id}, "amber")
    r:toast(nil, r:say("bolt"))
  end)
end
function G.step(r, p, e)
  local d, c = r.data, r.data.cell[e.piece]
  if not c then return end
  if d.bolts[c.id] then
    d.bolts[c.id] = nil
    if d.owner[c.id] == side_of(p) then d.new[p.colour] = d.new[p.colour] or {}; d.new[p.colour][c.id] = true end
    for i = -1, 1 do for j = -1, 1 do
      local o = d.spot[(c.i + i) * 100 + c.j + j]
      if o and not d.bolts[o.id] then take(r, p, o) end
    end end
  else take(r, p, c) end
end
function G.tick(r)
  for _, colour in ipairs(G.colours) do
    local l, ids = r.data.new[colour], {}
    if l then
      for id in pairs(l) do ids[#ids + 1] = id end
      r.data.new[colour] = nil
      table.sort(ids)
      r:paint(ids, colour)
    end
  end
end
function G.fell(r, p)
  local c = r.rng:pick(r.stage.cells)
  r:back(p, {x = c.x, y = c.y, z = 0, heading = 0}, 1500)
end
function G.order(r, a, b)
  local va, vb = G.value(r, a), G.value(r, b)
  if va ~= vb then return va > vb end
  if side_of(a) ~= side_of(b) then
    local ta, tb = r.data.at[side_of(a)] or 0, r.data.at[side_of(b)] or 0
    if ta ~= tb then return ta < tb end
  end
  if (a.d.painted or 0) ~= (b.d.painted or 0) then return (a.d.painted or 0) > (b.d.painted or 0) end
end
function G.top(r, p) return {{label = r:say(p.team and "team" or "yours"), value = p.team and K.round(G.value(r, p), 1) or r.data.has[p] or 0}} end
function G.note(r, p) return p.team and tostring(K.round(G.value(r, p), 1)) or r:say("note", {n = r.data.has[p] or 0}) end
function G.title(r, p) return r:say("title", {name = p.colour and r:colour(p.colour) or ""}) end
function G.best(_, p) return p.d.painted or 0 end
return G
