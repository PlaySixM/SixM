-- Tilt: the floor leans to where most people stand. Rings at the edge are points, and so is still being there.
local K = require("kit")
local G = {id = "tilt", category = "falling", min = 2, max = 8, fill = 6, minutes = 3, limit_s = 75, every = 500, rank = "score", unit = "rings"}
local HALF = 8
function G.rounds() return 2 end

function G.make(n, _, r)
  local s = K.stage()
  s.floor = s:add("floor", 0, 0, 0)
  s:ring(n, n > 8 and 6 or 4.5, 0)
  r.data = {lean = {x = 0, y = 0}, rings = {}, n = 0}
  return s
end
-- The steepest the floor gets t ms after GO, degrees. From about 23 on people begin to slide.
function G.steep(t) return K.lerp(10, 47, t / 52000) end
-- pitch lifts the far side, roll drops the right one: the side with the crowd goes down.
function G.lean(people, t, tip)
  local x, y = tip and tip.x or 0, tip and tip.y or 0
  for _, p in ipairs(people) do x, y = x + p.x / math.max(1, #people), y + p.y / math.max(1, #people) end
  local most = G.steep(t)
  local k = most / 4.5     -- the crowd 4.5 m from the middle leans it all the way
  local px, py = -y * k, x * k
  local d = math.sqrt(px * px + py * py)
  if d > most then px, py = px / d * most, py / d * most end
  return {x = px, y = py}
end
function G.height(lean, x, y) return y * math.tan(math.rad(lean.x)) - x * math.tan(math.rad(lean.y)) end
local function draw(r)
  local d, list = r.data, {}
  for id, g in pairs(d.rings) do list[#list + 1] = {id = id, kind = "ring", x = g.x, y = g.y, z = G.height(d.lean, g.x, g.y) + .1, radius = 1.4, colour = "amber"} end
  table.sort(list, function(a, b) return a.id < b.id end)
  r:marks(list)
end
local function new_ring(r)
  local d = r.data
  local a = r.rng:float(0, 2 * math.pi)
  local x, y = math.sin(a) * 9, math.cos(a) * 9
  d.n = d.n % 90 + 1
  d.rings[d.n] = {x = K.clamp(x, -HALF + 1.2, HALF - 1.2), y = K.clamp(y, -HALF + 1.2, HALF - 1.2)}
end
function G.start(r)
  local many = #r.players > 6 and 3 or 2
  for _ = 1, many do new_ring(r) end
  r:every(11000, function()   -- now and then it tips by itself
    local a = r.rng:float(0, 2 * math.pi)
    r.data.tip = {x = math.sin(a) * 4, y = math.cos(a) * 4, till = r:t() + 3000}
    r:toast(nil, r:say("tip"), "bad")
  end)
end
function G.tick(r, t)
  local d = r.data
  r:poses()
  local up = r:where()
  if d.tip and t > d.tip.till then d.tip = nil end
  -- At the end nothing holds: it turns to one side and stays there.
  local tip = d.tip
  if t > 56000 then local a = t / 2500; tip = {x = math.sin(a) * 9, y = math.cos(a) * 9} end
  local lean = G.lean(up, t, tip)
  if math.abs(lean.x - d.lean.x) + math.abs(lean.y - d.lean.y) > .4 then
    d.lean = lean
    r:move({r.stage.floor}, {type = "tilt", by = {x = K.round(lean.x, 1), y = K.round(lean.y, 1), z = 0}, period_ms = 700})
  end
  local gone = {}
  for id, g in pairs(d.rings) do
    local best, near
    for _, p in ipairs(up) do local e = K.dist(p, g); if e < 1.7 and (not near or e < near) then best, near = p, e end end
    if best then
      gone[#gone + 1] = id
      best.d.rings = (best.d.rings or 0) + 1
      r:score(best, 1)
      r:toast(best, r:say("ring"), "good")
    end
  end
  for _, id in ipairs(gone) do d.rings[id] = nil; new_ring(r) end
  if #gone > 0 then r:unmark(gone) end
  draw(r)
end
-- A point for everybody who is still up when somebody goes, three for the last.
-- Who goes in the same server tick as somebody else was not up any longer than they were, and gets nothing for them.
function G.out(r, p)
  local up, got = r:alive(), p.d.got
  if got and r:now() - got.at < 50 then r:score(p, -got.n) end
  for _, o in ipairs(up) do
    local n = #up == 1 and 3 or 1
    r:score(o, n)
    if o.d.got and r:now() - o.d.got.at < 50 then o.d.got.n = o.d.got.n + n else o.d.got = {at = r:now(), n = n} end
  end
end
function G.done(r) return r:count() <= 1 end
function G.order(_, a, b)
  if a.score ~= b.score then return a.score > b.score end
  if a.alive ~= b.alive then return a.alive end
  if (a.out_at or 0) ~= (b.out_at or 0) then return (a.out_at or 0) > (b.out_at or 0) end
end
function G.top(r, p) return {{label = r:say("yours"), value = p.score}, {label = r:say("still_up"), value = r:count() .. " / " .. #r.players}} end
function G.note(r, p) return r:say("n_points", {n = p.score}) end
function G.best(_, p) return p.d.rings or 0 end
return G
