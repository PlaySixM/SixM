-- Beam Sweep: a low beam to jump, a tall one that sweeps only one track of the floor at a time.
local K, C = require("kit"), require("common")
local G = {id = "beam", category = "falling", min = 2, max = 12, fill = 8, minutes = 3, limit_s = 105, every = 500, unit = "s", count_plates = true}
local PIVOT = {x = 0, y = 0, z = .01}
local HUB = 2.2     -- a block in the middle that nobody can stand in or climb
local TRACK = 4     -- a tall beam is one wall piece wide
function G.rounds() return 2 end

function G.make(n, rng, r)
  local s = K.stage()
  local side = n <= 4 and 5 or n <= 10 and 7 or 9
  local h = (side - 1) // 2
  s.cells = s:grid("tile", side, K.TILE, 0, function(i, j) local a, b = i - h - 1, j - h - 1; return a * a + b * b <= h * h + 1 and a * a + b * b > 0 end)
  for _, c in ipairs(s.cells) do
    s.reach = math.max(s.reach or 0, math.sqrt((math.abs(c.x) + 2) ^ 2 + (math.abs(c.y) + 2) ^ 2) + .2)
    c.out = math.max(math.abs(c.i - h - 1), math.abs(c.j - h - 1))
    if c.out % 2 == 1 then s.at[c.id].colour = "violet" end
  end
  s.hub = {}
  for q = 0, 3 do s.hub[q + 1] = s:add("wall", q % 2 == 0 and 0 or (q == 1 and HUB - .25 or -HUB + .25), q % 2 == 1 and 0 or (q == 0 and HUB - .25 or -HUB + .25), 4, {yaw = q * 90, colour = "dark"}) end
  s.hub[5] = s:add("tile", 0, 0, -.4, {colour = "dark"})
  -- An arm: beam pieces (12 m) from the hub to beyond the farthest corner of the floor.
  local function arm(turn, colour, gone)
    local ids, a = {}, math.rad(turn)
    for _, at in ipairs(HUB + 12 >= s.reach and {HUB + 6} or {HUB + 6, s.reach - 6}) do
      ids[#ids + 1] = s:add("beam", math.cos(a) * at, math.sin(a) * at, .75, {yaw = turn, colour = colour, gone = gone})
    end
    return ids
  end
  s.low, s.low2 = arm(0, "coral"), arm(180, "coral", true)
  s.tall, s.tracks = {}, {}
  for k = 1, math.floor((s.reach - HUB) / TRACK + .35) do
    local at = HUB + TRACK * (k - .5)
    s.tracks[k] = {at - TRACK / 2, at + TRACK / 2}
    s.tall[k] = s:add("wall", 0, at, 4.05, {yaw = 90, colour = "amber", gone = true})
  end
  s.dir = rng:chance(.5) and 1 or -1
  C.spawns_on(s, s.cells, n, side * 1.35)
  r.data = {rate = 0}
  return s
end
-- Degrees a second of the low beam t ms after GO. Never faster than what can be jumped: with two arms at least 1.1 s apart.
function G.rate(t) return K.lerp(48, 115, t / 60000) end
function G.start(r)
  local s, d = r.stage, r.data
  local function turn(t)
    r:move(s.low, {type = "spin", rate = G.rate(t) * s.dir, pivot = PIVOT})
    r:move(s.low2, {type = "spin", rate = G.rate(t) * s.dir, pivot = PIVOT})
  end
  turn(0)
  r:move(s.tall, {type = "spin", rate = -26 * s.dir, pivot = PIVOT})
  r:every(8000, function()
    if d.calm or r:t() > 62000 then return end
    turn(r:t())
    r:toast(nil, r:say("faster"))
  end)
  local function track(k)
    if d.track then r:set({s.tall[d.track]}, "gone") end
    d.track = k
    r:set({s.tall[k]}, "normal")
    r:toast(nil, r:say("track")[k == 1 and 1 or k == #s.tall and 3 or 2], "bad")
  end
  r:after(11000, function() r:banner(nil, r:say("tall"), r:say("tall_text"), {colour = "amber", tone = "bad"}); track(r.rng:int(1, #s.tall)) end)
  r:every(12000, function()
    if d.calm or not d.track or #s.tall < 2 then return end
    local k = r.rng:int(1, #s.tall - 1)
    track(k >= d.track and k + 1 or k)
  end)
  r:after(32000, function() r:set(s.low2, "normal"); r:banner(nil, r:say("second"), "", {colour = "coral", tone = "bad"}) end)
  -- At last the floor goes, from outside.
  local out, most = {}, 0
  for _, c in ipairs(s.cells) do out[c.out] = out[c.out] or {}; table.insert(out[c.out], c.id); most = math.max(most, c.out) end
  local many = #r.players > 2
  local plan, at = {}, many and 27000 or 40000   -- with more than two somebody is watching
  for k = most, 2, -1 do plan[#plan + 1] = {at = at, warn = 3500, ids = out[k]}; at = at + math.floor((many and 19000 or 24000) / (most - 1)) end
  C.falls(r, plan, true)
  r:after(at - 4000, function()   -- the end is between the players: one slow beam is left
    C.shoving(r)
    if d.track then r:set({s.tall[d.track]}, "gone") end
    d.calm = true
    r:set(s.low2, "gone")
    r:move(s.low, {type = "spin", rate = 60 * s.dir, pivot = PIVOT})
  end)
  at = C.one_by_one(r, out[1], at, many and {slow = 1500, fast = 900} or {slow = 2200, fast = 1500})
  r:after(at - 3000, function() r:drop(s.hub, 1000) end)
end
function G.best(r, p) return math.floor(((p.out_at or r:now()) - r.t0) / 1000) end
return G
