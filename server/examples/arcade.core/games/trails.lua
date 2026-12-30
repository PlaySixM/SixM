-- Light Trails: every car draws a wall of light behind it. Who drives into one is out. The floor gets smaller.
local K, C = require("kit"), require("common")
local G = {id = "trails", category = "cars", min = 2, max = 8, fill = 6, minutes = 3, limit_s = 76, every = 500, car = "slabs", unit = "s", colour_each = true}
local FREE = 3000      -- ms to drive off before the trails begin
G.STAND = 4000         -- ms a car may stand still before it is pushed on
function G.rounds(n) return n <= 3 and 5 or 3 end   -- with few it is soon over
function G.make(n, _, r)
  local s = K.stage()
  local side = n <= 3 and 5 or n <= 8 and 7 or 9
  s.half = side * 8
  s.cells = s:grid("floor", side, 16, 0)
  local rings = {}
  for _, c in ipairs(s.cells) do
    local k = K.ring_of(c, side)
    rings[k] = rings[k] or {}
    table.insert(rings[k], c.id)
    if (c.i + c.j) % 2 == 0 then s.at[c.id].colour = "dark" end
  end
  s.plan = {}
  local at = 22000
  for k = 1, #rings do
    s.plan[k] = {at = at, warn = k == #rings and 6000 or 4500, ids = rings[k]}
    at = at + math.floor(40000 / (#rings - 1))
  end
  s:ring(n, s.half * .6, 0)
  for _, p in ipairs(s.spawns) do p.heading = (p.heading + 90) % 360 end   -- in a circle, nobody towards anybody
  s.length = n <= 3 and 75 or n <= 8 and 60 or 45
  r.data = {}
  return s
end
local function light(r, p) r:trail(p, true, {length_m = r.stage.length, height_m = 1.4}) end
function G.start(r)
  C.falls(r, r.stage.plan, true)
  r:toast(nil, r:say("soon"))
  r:after(FREE, function()
    if r.over then return end
    r.data.on = true
    for _, p in ipairs(r:alive()) do light(r, p) end
    r:banner(nil, r:say("on"), r:say("on_text"), {tone = "bad", ms = 1800})
  end)
end
function G.tick(r)
  if not r.data.on then return end
  r:poses()
  for _, p in ipairs(r:where()) do
    if p.speed > 3 then p.d.moved_at = r:now()
    elseif r:now() - (p.d.moved_at or r.t0 + FREE) > G.STAND then   -- hiding behind one's own light is no way to win
      p.d.moved_at = r:now()
      local a = math.rad(p.heading)
      r:push(p, math.sin(a) * 11, math.cos(a) * 11, 0)
      r:toast(p, r:say("go_on"), "bad")
    end
  end
end
function G.cut(r, p, _, by)
  if not r.data.on then return end
  if by and by ~= p then
    r:score(by, 1)
    r:toast(nil, r:say("x_cut", {name = p.name, by = by.name}))
  else r:toast(nil, r:say("x_own", {name = p.name})) end
  r:out(p, "cut", true)
end
function G.car_lost(r, p) r:out(p, "fell") end
function G.note(r, p) return p.score > 0 and r:say("note", {n = p.score}) or "" end
function G.best(r, p) return math.floor(((p.out_at or r:now()) - r.t0) / 1000) end
return G
