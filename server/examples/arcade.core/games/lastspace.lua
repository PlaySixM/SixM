-- Last Space: the horn sounds and there are fewer spaces than cars.
local K, C = require("kit"), require("common")
local G = {id = "lastspace", category = "cars", min = 2, max = 8, fill = 6, minutes = 3, limit_s = 260, every = 200, car = "yard", unit = nil}
local BAY = 3.2
function G.rounds(n) return n <= 2 and 5 or n <= 3 and 3 or n <= 6 and 2 or 1 end
function G.make(n, _, r)
  local s = K.stage()
  local side = n <= 6 and 4 or 5
  s.half = side * 8
  s.cells = s:grid("floor", side, 16, 0)
  for _, c in ipairs(s.cells) do if (c.i + c.j) % 2 == 0 then s.at[c.id].colour = "violet" end end
  s:ring(n, s.half * .62, 0)
  for _, p in ipairs(s.spawns) do p.heading = (p.heading + 90) % 360 end   -- in a circle, nobody towards anybody
  r.data = {turn = 0, bays = {}}
  return s
end
function G.fewer(up) return up > 3 and math.ceil(up / 3) or 1 end
-- Where the bays go: of a dozen tries the one in which everybody's nearest bay is about as far as everybody else's.
function G.bays(rng, half, count, cars)
  local best, worst
  for _ = 1, 12 do
    local list, tries = {}, 0
    while #list < count and tries < 300 do
      tries = tries + 1
      local b, ok = {x = rng:float(-half + 6, half - 6), y = rng:float(-half + 6, half - 6)}, true
      for _, o in ipairs(list) do if K.dist(o, b) < 9 then ok = false end end
      for _, c in ipairs(cars) do if K.dist(c, b) < 8 then ok = false end end
      if ok then list[#list + 1] = b end
    end
    if #list == count then
      local lo, hi = 1e9, 0
      for _, c in ipairs(cars) do
        local near = 1e9
        for _, b in ipairs(list) do near = math.min(near, K.dist(c, b)) end
        lo, hi = math.min(lo, near), math.max(hi, near)
      end
      if not worst or hi - lo < worst then best, worst = list, hi - lo end
    end
  end
  return best
end
local drive
local function settle(r)
  local d = r.data
  d.open = false
  r:clock(nil)
  r:unmark()
  local out, parked = {}, 0
  for _, p in ipairs(r:alive()) do if p.d.bay then parked = parked + 1 else out[#out + 1] = p end end
  if parked == 0 then r:banner(nil, r:say("none"), "", {tone = "info"})
  else for _, p in ipairs(out) do r:out(p, "late") end end
  for _, p in ipairs(r:alive()) do
    if p.d.bay then r:hold(p, false) end
    p.d.bay = nil
  end
  if r:count() > 1 then r:after(2000, function() drive(r) end) end
end
local function horn(r)
  local d = r.data
  r:poses()
  local cars = r:where()
  local n = r:count() - G.fewer(r:count())
  local list = G.bays(r.rng, r.stage.half, n, cars) or G.bays(r.rng, r.stage.half, n, {}) or {}
  while #list < n do list[#list + 1] = {x = r.rng:float(-20, 20), y = r.rng:float(-20, 20)} end
  d.bays, d.open, d.free = list, true, n
  local marks = {}
  for i, b in ipairs(list) do
    marks[#marks + 1] = {id = i, kind = "ring", x = b.x, y = b.y, z = .05, radius = BAY, colour = "lime"}
    marks[#marks + 1] = {id = i + 40, kind = "beacon", x = b.x, y = b.y, z = .05, radius = 1, colour = "lime"}
  end
  r:marks(marks)
  r:banner(nil, r:say("horn"), r:say("horn_text", {n = n, of = r:count()}), {tone = "bad", colour = "lime", ms = 1800})
  local ms = math.max(8500, 13500 - 1000 * d.turn)
  d.ends = r:now() + ms
  r:clock(ms, 4)
  r:redraw()
end
drive = function(r)
  local d = r.data
  d.turn = d.turn + 1
  r:toast(nil, r:say("drive"))
  r:after(r.rng:int(4000, 9000), function() horn(r) end)
end
function G.start(r) drive(r) end
function G.tick(r)
  local d = r.data
  if not d.open then return end
  r:poses()
  for i, b in ipairs(d.bays) do
    if not b.p then
      local best, near
      for _, p in ipairs(r:where()) do
        if not p.d.bay and p.speed < 1.6 then
          local e = K.dist(p, b)
          if e < BAY and (not near or e < near) then best, near = p, e end
        end
      end
      if best then
        b.p, best.d.bay, d.free = best, b, d.free - 1
        r:hold(best, true)     -- parked is parked: nobody pushes them out again
        r:marks({{id = i, kind = "ring", x = b.x, y = b.y, z = .05, radius = BAY, colour = "white"}})
        r:unmark({i + 40})
        r:banner(best, r:say("parked"), r:say("parked_text"), {tone = "good", ms = 1500})
        r:redraw()
      end
    end
  end
  if d.free <= 0 or r:now() >= d.ends then settle(r) end
end
function G.fell(r, p) r:back(p, r.rng:pick(r.stage.spawns), 1200) end
function G.car_lost(r, p) r:out(p, "fell") end
function G.left(r, p)   -- their space is free again, and looks it
  local b = p.d.bay
  if not b then return end
  b.p, r.data.free = nil, r.data.free + 1
  for i, x in ipairs(r.data.bays or {}) do
    if x == b and r.data.open then
      r:marks({{id = i, kind = "ring", x = b.x, y = b.y, z = .05, radius = BAY, colour = "lime"},
               {id = i + 40, kind = "beacon", x = b.x, y = b.y, z = .05, radius = 1, colour = "lime"}})
    end
  end
end
function G.top(r) return r.data.open and {{label = r:say("spaces"), value = r.data.free}} or {} end
function G.note(r, p) return p.d.bay and r:say("parked") or "" end
return G
