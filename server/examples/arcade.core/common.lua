-- What several games share: floors that crack, edges that fall away, touching, and shooting with respawns.
local K = require("kit")
local C = {}

-- ---- places to start on the cells of a field, evenly round its middle -----------------------------------------------------
function C.spawns_on(stage, cells, n, radius)
  local used = {}
  for i = 1, n do
    local a = (i - 1) / n * 2 * math.pi
    local at = {x = math.sin(a) * radius, y = math.cos(a) * radius}
    local best, d
    for k, c in ipairs(cells) do
      local e = K.dist(c, at)
      if not used[k] and (not d or e < d) then best, d = k, e end
    end
    if best then
      used[best] = true
      local c = cells[best]
      stage:spawn(c.x, c.y, c.z, K.heading(c, {x = 0, y = 0}))
    end
  end
end

-- ---- floors that crack under whoever stands on them (Trapdoor, Car Trapdoor) ----------------------------------------------
-- cells: id -> cell. slow, fast: ms from the first step to the fall, at the start and after `ramp` ms. late: ms after which more
-- plates go by themselves, every one of them by `finish`.
local Cracks = {}
Cracks.__index = Cracks
function C.cracks(r, o)
  local left = {}
  for id in pairs(o.cells) do left[#left + 1] = id end
  table.sort(left)
  r.rng:shuffle(left)
  return setmetatable({r = r, o = o, done = {}, new = {}, left = left, owed = 0}, Cracks)
end
function Cracks:hit(id)
  if not id or self.done[id] or not self.o.cells[id] or self.r:t() < (self.o.grace or 800) then return end
  self.done[id] = true
  self.new[#self.new + 1] = id
end
function Cracks:tick(t)
  local r, o = self.r, self.o
  if not self.looked or t - self.looked >= 400 then   -- also who stands still, or whose step was missed
    self.looked = t
    r:poses()
    for _, p in ipairs(r.players) do if p.alive then self:hit(p.piece) end end
  end
  if t > o.late then
    if not self.said then self.said = true; r:banner(nil, r:say("sudden"), r:say("sudden_floor"), {tone = "bad"}) end
    -- As many as are needed for the last to go at `finish`, faster and faster.
    local k = (t - o.late) / (o.finish - o.late)
    local want = math.floor(self.total * k * k)
    while self.owed < want and #self.left > 0 do
      local id = table.remove(self.left)
      self.owed = self.owed + 1
      if not self.done[id] then self:hit(id) end
    end
  else self.total = #self.left end
  if #self.new > 0 then
    local ids = self.new
    self.new = {}
    r:drop(ids, math.floor(K.lerp(o.slow, o.fast, t / o.ramp)), "crack")
  end
end

-- ---- groups of pieces that fall away one after another --------------------------------------------------------------------
-- plan = {{at = ms, warn = ms, ids = {...}}, ...}
function C.falls(r, plan, say)
  for i, f in ipairs(plan) do
    r:after(f.at, function()
      r:drop(f.ids, f.warn)
      if say then r:toast(nil, r:say(i == #plan and "last_falls" or "edge_falls"), "bad") end
    end)
  end
end

-- The last plates go one after another in no order, so that the end is a fight for one plate and not one fall for all.
function C.one_by_one(r, ids, at, o)
  ids = r.rng:shuffle({table.unpack(ids)})
  for i, id in ipairs(ids) do
    r:after(at, function() r:drop({id}, i == #ids and 3500 or o.warn or 1400) end)
    at = at + (i == #ids - 1 and 4500 or math.floor(K.lerp(o.slow, o.fast, i / #ids)))
  end
  return at
end
-- From now on people may shove: a round that skill alone does not end ends all the same.
function C.shoving(r)
  r:rules({shove = true})
  r:hud(nil, {keys = {{key = "action", label = r:say("shove")}}})
  r:banner(nil, r:say("sudden"), r:say("now_shove"), {tone = "bad"})
end

-- ---- touching ---------------------------------------------------------------------------------------------------------------
-- The nearest of `others` within `reach` metres of p, or nil.
function C.touching(p, others, reach)
  local best, d = nil, reach
  for _, o in ipairs(others) do
    if o ~= p and o.x and p.x and math.abs(o.z - p.z) < 1.8 then
      local e = K.dist(p, o)
      if e <= d then best, d = o, e end
    end
  end
  return best
end

-- ---- shooting with respawns -----------------------------------------------------------------------------------------------
function C.yard_size(n) return n <= 2 and 3 or n <= 5 and 4 or n <= 10 and 5 or 6 end
-- Who is hit knows how much is left of them and who did it; who hit them knows what they did. For A.fight (heads.lua).
function C.hit(r, p, e, by)
  if p.hurt_in ~= r then p.hurt_in, p.hurts = r, {} end
  if by and by ~= p then p.hurts[by], p.hurt_by, p.hurt_at = (p.hurts[by] or 0) + (tonumber(e.damage) or 0), by, r:now() end
end
function C.respawn(r, p, ms, equip, spawns)
  p.hurt_in = nil
  r:back(p, function()
    local others = {}
    for _, o in ipairs(r:where(p)) do if not p.team or o.team ~= p.team then others[#others + 1] = o end end
    return K.far_spawn(r.rng, spawns or r.stage.spawns, others)
  end, ms, true, function() equip(r, p) end)
end

return C
