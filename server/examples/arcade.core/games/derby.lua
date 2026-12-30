-- Scrapyard: ram the others; the side hurts most; the yard gets smaller.
local K, C = require("kit"), require("common")
local G = {id = "derby", category = "cars", min = 2, max = 8, fill = 6, minutes = 3, limit_s = 100, every = 500, car = "derby", strong = true, unit = "s"}
function G.rounds() return 3 end   -- short ones: who is out first waits a minute at most
function G.make(n, _, r)
  local s = K.stage()
  local side = n <= 3 and 6 or n <= 8 and 8 or 10
  s.half = side * 4
  s.cells = s:grid("slab", side, 8, 0)
  local rings = {}
  for _, c in ipairs(s.cells) do
    c.ring = K.ring_of(c, side)
    rings[c.ring] = rings[c.ring] or {}
    table.insert(rings[c.ring], c.id)
    if c.ring % 2 == 0 then s.at[c.id].colour = "violet" end
  end
  s.plan = {}
  local at = 24000
  for k = 1, #rings do
    s.plan[k] = {at = at, warn = k == #rings and 6000 or 4000, ids = rings[k]}
    at = at + math.floor(34000 / (#rings - 1))
  end
  s:ring(n, s.half * .66, 0)
  r.data.bumps = {}
  return s
end
function G.start(r)
  for _, p in ipairs(r.players) do p.d.car = 100 end
  C.falls(r, r.stage.plan, true)
end
-- How much a hit takes: `angle` is where it came from, 0 the front, 180 the back.
function G.damage(speed, angle)
  local where = angle >= 50 and angle <= 130 and 1.7 or angle > 130 and 1.2 or .7
  return math.floor(K.clamp((speed - 4) * 1.5, 0, 26) * where + .5)
end
function G.car_hit(r, p, e, by)
  if not by or by == p or by.team and by.team == p.team then return end
  -- Both cars tell of the same bump, and one bump may be told twice.
  local key = p.pid .. ">" .. by.pid
  if r:now() - (r.data.bumps[key] or -9999) < 700 then return end
  r.data.bumps[key] = r:now()
  r:poses()
  if not p.x or not by.x then return end
  local angle = math.abs((K.heading(p, by) - (p.heading or 0) + 540) % 360 - 180)
  local hurt = G.damage(tonumber(e.speed) or 0, angle)
  if hurt <= 0 then return end
  p.d.car = p.d.car - hurt
  p.d.by, p.d.by_at = by, r:now()
  by.score = by.score + hurt
  r:redraw()
  if p.d.car <= 0 then
    r:toast(nil, r:say("wrecked", {by = by.name, name = p.name}))
    r:out(p, "wrecked", true)
  end
end
function G.car_lost(r, p) r:out(p, "wrecked") end
function G.top(r, p) return {{label = r:say("car"), value = math.max(0, p.d.car or 100) .. " %"}} end
function G.note(_, p) return p.alive and math.max(0, p.d.car or 100) .. " %" or "" end
function G.best(r, p) return math.floor(((p.out_at or r:now()) - r.t0) / 1000) end
return G
