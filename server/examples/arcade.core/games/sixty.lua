-- Stay Above 60: below 60 km/h a car's time runs down; at zero it is out. The floor gets smaller.
local K, C = require("kit"), require("common")
local G = {id = "sixty", category = "cars", min = 2, max = 8, fill = 6, minutes = 2, limit_s = 90, every = 200, car = "derby", unit = "s"}
G.LIMIT = 60 / 3.6     -- metres a second
G.GRACE = 8000         -- to get going
G.LEFT = 5000          -- ms below the limit, in all
function G.rounds() return 2 end
function G.make(n, _, r)
  local s = K.stage()
  local side = n <= 8 and 8 or 9
  s.half = side * 8
  s.cells = s:grid("floor", side, 16, 0)
  local rings = {}
  for _, c in ipairs(s.cells) do
    local k = K.ring_of(c, side)
    rings[k] = rings[k] or {}
    table.insert(rings[k], c.id)
    if k % 2 == 0 then s.at[c.id].colour = "violet" end
  end
  -- Four posts to drive round, on the part that stays longest.
  for q = 0, 3 do
    local x, y = 14, 14
    for _ = 1, q do x, y = -y, x end
    s:add("block", x, y, 2, {colour = "amber"})
    s:add("pillar", x, y, 6, {colour = "amber"})
  end
  s.plan = {}
  for k = 1, #rings - 2 do s.plan[k] = {at = 18000 + 13000 * (k - 1), warn = 4500, ids = rings[k]} end
  s:ring(n, s.half * .6, 0)
  for _, p in ipairs(s.spawns) do p.heading = (p.heading + 90) % 360 end
  r.data = {}
  return s
end
function G.start(r)
  for _, p in ipairs(r.players) do p.d.left = G.LEFT end
  C.falls(r, r.stage.plan)
  r:clock(G.GRACE, 3)
  r:banner(nil, r:say("speed_up"), r:say("speed_text"), {tone = "info"})
  r:after(G.GRACE, function() r:clock(nil); r.data.on = r:now(); r:banner(nil, r:say("now"), "", {tone = "bad", ms = 1500}) end)
end
-- How fast the time runs below the limit: as it is at first, three times as fast in the end, so that it does end.
function G.drain(t) return K.lerp(1, 3, (t - 25000) / 40000) end
function G.tick(r, t)
  local d = r.data
  r:poses()
  local ms = r:now() - (d.last or r:now())
  d.last = r:now()
  for _, p in ipairs(r:where()) do
    local slow = p.speed < G.LIMIT
    if d.on and slow then
      p.d.left = p.d.left - ms * G.drain(t)
      if not p.d.slow and r:now() - (p.d.told or -9999) > 4000 then p.d.told = r:now(); r:toast(p, r:say("faster"), "bad") end
      if p.d.left <= 0 then
        local over = math.floor(-p.d.left / G.drain(t))   -- the moment it was up, not the moment we looked
        r:out(p, "slow")
        p.out_at = p.out_at - over
      end
    end
    p.d.slow = slow
    -- Drawn in steps, or every screen would be sent anew all the time.
    local shown = math.floor(p.speed * 3.6 / 10) * 100 + math.ceil(p.d.left / 500)
    if shown ~= p.d.shown then p.d.shown = shown; r:redraw() end
  end
end
function G.fell(r, p)   -- back on the floor, but half of what was left is gone
  p.d.left = p.d.left / 2 - 300
  if p.d.left <= 0 then return r:out(p, "fell") end
  local a = r.rng:float(0, 2 * math.pi)
  r:back(p, {x = math.sin(a) * 24, y = math.cos(a) * 24, z = 0, heading = math.deg(a) + 90}, 300)
end
function G.car_lost(r, p) r:out(p, "fell") end
local function seconds(p) return K.round(math.max(0, p.d.left or G.LEFT) / 1000, 1) end
function G.top(r, p) return {{label = r:say("kmh"), value = math.floor((p.speed or 0) * 3.6 / 10) * 10}, {label = r:say("left"), value = r:say("sec", {n = seconds(p)})}} end
function G.note(r, p) return p.alive and r:say("sec", {n = seconds(p)}) or "" end
function G.best(r, p) return math.floor(((p.out_at or r:now()) - r.t0) / 1000) end
return G
