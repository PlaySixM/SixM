-- AI players at the wheel. A person who drives sees where the car will be if they turn now; so do these: they go through a handful of
-- ways of steering, one now and one a moment later, and take the best. What "best" is, each game says. How far ahead they see, how
-- often they look and how sure they are of what they see comes with their skill. Nothing here a person at the wheel could not know.
-- A.tune: the numbers of each game. test/search.lua let the AI players play thousands of matches against copies of themselves with other
-- numbers; what it found stays only where it also won on seeds it had never seen (40 matches; how often before the numbers set by hand):
-- Swap .82, Light Trails .59. In the other games by hand was as good or better, and those are here. noise, sleepy and unsure make the
-- weaker ones weaker, mob keeps them from all going for one: never to be searched for. Change one only with test/levels.lua before and after.
local K = require("kit")
local A = require("ai")
local H = A.heads
local floor, sqrt, abs, max, min, sin, cos, rad, deg, atan, pi = math.floor, math.sqrt, math.abs, math.max, math.min, math.sin, math.cos, math.rad, math.deg, math.atan, math.pi
local clamp, lerp, dist, SIZE = K.clamp, K.lerp, K.dist, A.SIZE
A.tune = A.tune or {}
local T = A.tune

-- The car as the engine drives it (server/arena_ai_body.hpp): it speeds up by 9 and brakes by 14 m/s a second, and turns in a circle of 5 m
-- up to 7 m/s, of 40 m at 21. there: how far out there is floor; near its end the car brakes by itself.
local function roll(q, turn, mps, dt, there)
  local s, c, v = sin(q.h), cos(q.h), q.v
  if there then
    local d = min(s > .01 and (there - q.x) / s or s < -.01 and (-there - q.x) / s or 1e9, c > .01 and (there - q.y) / c or c < -.01 and (-there - q.y) / c or 1e9)
    if d < v * v / 22.4 + 2.6 then mps = min(mps, d > 3 and sqrt(16.8 * (d - 2.6)) or 0) end
  end
  v = v < mps and min(mps, v + 9 * dt) or max(mps, v - 14 * dt)
  local h = q.h + turn * min(2, v / 5, 11 / max(.1, v)) * dt
  q.v, q.h, q.x, q.y = v, h, q.x + sin(h) * v * dt, q.y + cos(h) * v * dt
end
-- The same towards a place, slower while it is beside or behind.
local function towards(q, x, y, mps, dt)
  local dx, dy = x - q.x, y - q.y
  local off = (deg(atan(dx, dy) - q.h) + 540) % 360 - 180
  if abs(off) > 110 and dx * dx + dy * dy < 81 then   -- the engine backs up to what is close behind
    q.v = max(-5, q.v - 9 * dt)
    if q.v < 0 then q.h = q.h + (off > 0 and 1 or -1) * min(2, -q.v / 5) * dt end
    q.x, q.y = q.x + sin(q.h) * q.v * dt, q.y + cos(q.h) * q.v * dt
    return
  end
  roll(q, clamp(off / 25, -1, 1), min(mps, max(4, mps * (1 - min(.75, abs(off) / 120)))), dt)
end
-- Where a car is now: what is known of the places is a moment old.
local function now_at(b, o)
  local dt = min(.2, (b.t - (o.seen or b.t)) / 1000)
  return {x = o.x + (o.vx or 0) * dt, y = o.y + (o.vy or 0) * dt, h = rad(o.heading or 0), v = o.speed or 0}
end
-- The wheel as an order: a place far off to the side it turns to, and more speed asked for, as the engine takes some off for the bend.
local function steer(b, q, turn, mps)
  local off = turn * (abs(turn) > .8 and 51 or 33)
  local h = q.h + rad(off)
  b:go(q.x + sin(h) * 60, q.y + cos(h) * 60, {mps = min(60, mps / (1 - abs(off) / 120))})
end
-- Where the others will be in n steps of dt, if each goes on in the bend it is in.
local function traffic(b, n, dt, far, most)   -- far: who is further off than that does not matter; most: only so many, the nearest
  local list, others = {}, b:others()
  if most and #others > most then table.sort(others, function(x, y) local d, e = b:dist(x), b:dist(y); if d ~= e then return d < e end return x.pid < y.pid end) end
  for i = 1, min(most or 99, #others) do
    local o = others[i]
    local e, h = o.bend, rad(o.heading or 0)
    if not e or e.t ~= o.seen then
      local w = e and o.seen > e.t and ((h - e.h + pi) % (2 * pi) - pi) / (o.seen - e.t) * 1000 or 0
      e = {t = o.seen, h = h, w = clamp(w, -2, 2)}
      o.bend = e
    end
    local q = now_at(b, o)
    if (q.x - b.p.x) ^ 2 + (q.y - b.p.y) ^ 2 < (far or 60) ^ 2 then
      local w = {o = o, v = q.v}
      for k = 1, n do
        q.h = q.h + e.w * dt * max(0, 1 - k * dt * .6)
        q.x, q.y = q.x + sin(q.h) * q.v * dt, q.y + cos(q.h) * q.v * dt
        w[k] = {q.x, q.y, q.h}
      end
      list[#list + 1] = w
    end
  end
  return list
end
-- How far out the floor stays, and how far out there still is some.
local function reach(b)
  local v = b.v
  if v.reach and v.reach.t == b.t then return v.reach[1], v.reach[2] end
  local stays, there = 0, 0
  for _, q in ipairs(v.list) do if q.kind == "floor" or q.kind == "slab" then
    local e = abs(q.x) + SIZE[q.kind][1] / 2
    if q.state == "normal" and e > stays then stays = e end
    if e > there and v:solid(q) then there = e end
  end end
  v.reach = {stays, there, t = b.t}
  return stays, there
end
-- Tries o.turns x o.speeds for o.steps[1] steps of o.dt, then o.turns2 (x o.speeds2) for o.steps[2] more. o.cost(q, i, line): of one step; nil,
-- the end of it. o.last(q, line, i): of where it leads. o.best: how many of the first ones are thought through. o.noise: how wrong a guess may be. Orders the best and gives its cost, turn and speed.
local TURNS, FEW = {0, -.35, .35, -1, 1}, {0, -1, 1}
local function plan(b, o)
  local q0, dt, n1, n = now_at(b, b.p), o.dt or .2, o.steps[1], o.steps[1] + o.steps[2]
  local ways, firsts = o.ways or traffic(b, n, dt), {}
  local best, turn, mps, mine
  for _, m in ipairs(o.speeds) do for _, u in ipairs(o.turns or TURNS) do
    local q, line, base, dead = {x = q0.x, y = q0.y, h = q0.h, v = q0.v}, {ways = ways}, b:rand(0, o.noise or 0), nil
    if b.m.turn == u then base = base - (o.keep or 0) end   -- no swerving between two that are as good
    for i = 1, n1 do
      roll(q, u, m, dt, o.there)
      local c = o.cost(q, i, line)
      if not c then dead = i; break end
      base = base + c
    end
    if dead then
      local c = base + 1000 - dead * 10
      if not best or c < best then best, turn, mps, mine = c, u, m, line end
    else firsts[#firsts + 1] = {q = q, line = line, base = base, u = u, m = m, e = base + o.last(q, line, n1), i = #firsts} end
  end end
  -- Thinking costs time: only what looks best so far is thought through to the end.
  table.sort(firsts, function(x, y) if x.e ~= y.e then return x.e < y.e end return x.i < y.i end)
  for k = 1, min(o.best or 6, #firsts) do
    local f = firsts[k]
    local q, line = f.q, f.line
    for _, m2 in ipairs(o.speeds2 or {f.m}) do for _, u2 in ipairs(o.turns2 or FEW) do
      local r, l2, c, over = {x = q.x, y = q.y, h = q.h, v = q.v}, {ways = ways, up = line, at = line.at, set = line.set, on = line.on, till = line.till}, f.base, nil
      if line.hit then l2.hit = {}; for w in pairs(line.hit) do l2.hit[w] = true end end
      for i = n1 + 1, n do
        roll(r, u2, m2, dt, o.there)
        local e = o.cost(r, i, l2)
        if not e then over = i; break end
        c = c + e
      end
      if over then c = c + 1000 - over * 10 else c = c + o.last(r, l2, n) end
      if not best or c < best then best, turn, mps, mine = c, f.u, f.m, l2 end
    end end
  end
  b.m.turn = turn
  steer(b, q0, turn, mps)
  return best, turn, mps, mine
end
-- The time between two looks, by skill: who is good looks all the time, who is not drives on for a moment with the wheel as it was.
local function looks(b, t) return b:every("plan", 40 + t.sleepy * (1 - b.skill)) end

-- ---- Last Space -------------------------------------------------------------------------------------------------------------
T.lastspace = {wait = 9, cruise = 7, brake = 11, behind = 2.5, keep = .35, unsure = 3, top = 24, late = 1, sleepy = 420}
function H.lastspace(b)
  local p, m, t, s = b.p, b.m, T.lastspace, b.skill
  local open = {}
  for _, k in pairs(b.v.marks) do if k.kind == "ring" and k.colour == "lime" then open[#open + 1] = k end end
  table.sort(open, function(x, y) return x.id < y.id end)
  local horn = b:seen("horn", #open > 0, #open > 0 and b:react() * (1 + t.late * min(.5, 1 - s)) or 0)
  if #open == 0 or not horn then   -- slowly round the middle: from there everything is near
    m.bay = nil
    if #open == 0 and b:every("turn", 350) then
      local an, r = atan(p.x, p.y) + .9 * b.c.side, t.wait + 4 * b.c.bold + 9 * (1 - s)
      b:go(sin(an) * r, cos(an) * r, {mps = t.cruise})
    end
    return
  end
  if not looks(b, t) then return end
  local brake = t.brake * lerp(.5, 1, s)
  local function takes(q0, k, mps)   -- seconds until it stands in there
    local q = {x = q0.x, y = q0.y, h = q0.h, v = q0.v}
    for i = 1, 40 do
      local d = sqrt((k.x - q.x) ^ 2 + (k.y - q.y) ^ 2)
      if d < 3 and q.v < 1.8 then return i * .2 end
      towards(q, k.x, k.y, min(mps, sqrt(2 * brake * max(0, d - 2.2))), .2)
    end
    return 10
  end
  local function guess(q, k)   -- at a glance: how far, and how far round
    return sqrt((k.x - q.x) ^ 2 + (k.y - q.y) ^ 2) / 10 + abs((deg(atan(k.x - q.x, k.y - q.y) - q.h) + 540) % 360 - 180) / 110 + 1.1
  end
  local me, cars, list = now_at(b, p), {}, {}
  for _, o in ipairs(b:others()) do cars[#cars + 1] = now_at(b, o) end
  for _, k in ipairs(open) do
    local first = 99
    for _, q in ipairs(cars) do first = min(first, guess(q, k)) end
    list[#list + 1] = {k = k, first = first, e = guess(me, k)}
  end
  local function loses(l, mine) return mine + max(0, mine - l.first + .2) * t.behind * s - (m.bay == l.k.id and t.keep + .5 * (1 - s) or 0) end
  for _, l in ipairs(list) do l.w = loses(l, l.e) + (m.bay == l.k.id and 0 or b:rand(0, t.unsure * (1 - s))) end
  table.sort(list, function(x, y) if x.w ~= y.w then return x.w < y.w end return x.k.id < y.k.id end)
  local best, e, how
  for i = 1, min(s > .7 and 3 or s > .4 and 2 or 1, #list) do
    local mine, fast = 99, 8
    for _, mps in ipairs(s > .7 and {6, 9, 12, 16, t.top} or {7, 12}) do local w = takes(me, list[i].k, mps); if w < mine then mine, fast = w, mps end end
    local w = loses(list[i], mine)
    if not e or w < e then best, e, how = list[i].k, w, fast end
  end
  if m.bay ~= best.id then m.bay, m.dx, m.dy = best.id, b:rand(-1.8, 1.8) * (1 - s), b:rand(-1.8, 1.8) * (1 - s) end
  local d = b:dist(best)
  b:go(best.x + m.dx, best.y + m.dy, {mps = d < 1.6 + s and 0 or min(how, max(2.2, sqrt(2 * brake * max(0, d - 2.2))))})
end

-- ---- Scrapyard --------------------------------------------------------------------------------------------------------------
-- A hit hurts the slower one, most at the side: fast into somebody's side, never slow in somebody's way.
T.derby = {edge = 7, out = .3, slow = .5, give = .8, take = 1, fade = .5, near = .08, fast = .8, pace = 12, noise = 14, sleepy = 420, weak = 18, mob = .6, keep = .5}
function H.derby(b)
  local t, s = T.derby, b.skill
  if not looks(b, t) then return end
  local stays, there = reach(b)
  stays = b:seen("ring", stays, 300 + 1500 * (1 - s)) or stays
  local outer = max(8, stays - t.edge)
  local give, take = t.give * (.75 + .5 * b.c.bold), t.take * (1.25 - .5 * b.c.bold) * (.4 + .6 * s)
  local worth = {}
  local ways = traffic(b, 9, .2)
  for k, w in ipairs(ways) do   -- one that others are after already is less worth going for
    local n = 1
    for _, x in ipairs(b.v.brains) do if x ~= b and x.prey == w.o and x.p.alive then n = n * t.mob end end
    worth[k] = give * n
  end
  local _, _, _, line = plan(b, {ways = ways, there = there, dt = .2, steps = {4, 5}, speeds = s > .6 and {17, 9, 26} or {t.weak, 10}, noise = t.noise * (1 - s) ^ 1.5, keep = t.keep, cost = function(q, i, l)
    local out = max(abs(q.x), abs(q.y))
    if out > there then return nil end
    local c = out > stays and 3 + (out - stays) * .6 or out > outer and (out - outer) * t.out * 2 or 0
    if q.v < 6 then c = c + t.slow * 2 end
    for k, w in ipairs(l.ways) do
      local at = w[i]
      local dx, dy = at[1] - q.x, at[2] - q.y
      local d2 = dx * dx + dy * dy
      if d2 < 20 and not (l.hit and l.hit[k]) then
        local d = max(.1, sqrt(d2))
        local va, vb = max(0, (sin(q.h) * dx + cos(q.h) * dy) / d * q.v), max(0, -(sin(at[3]) * dx + cos(at[3]) * dy) / d * w.v)
        l.hit = l.hit or {}
        l.hit[k] = true
        local hurt = clamp((va + vb - 4) * 1.5, 0, 26)
        if hurt > 0 then
          local mine = va > vb
          local a = mine and abs((atan(-dx, -dy) - at[3] + pi) % (2 * pi) - pi) or abs((atan(dx, dy) - q.h + pi) % (2 * pi) - pi)
          hurt = hurt * (a >= .87 and a <= 2.27 and 1.7 or a > 2.27 and 1.2 or .7) * (1 - i * .1 * t.fade)
          if mine then c = c - hurt * worth[k]; l.prey = w.o else c = c + hurt * take end
        end
      end
    end
    return c
  end, last = function(q, l, i)
    local near = 99
    for _, w in ipairs(l.ways) do local e = w[i]; near = min(near, sqrt((e[1] - q.x) ^ 2 + (e[2] - q.y) ^ 2)) end
    return max(0, t.pace - q.v) * t.fast + near * t.near + max(0, max(abs(q.x), abs(q.y)) - outer) * .5
  end})
  b.prey = line.prey or line.up and line.up.prey
end

-- ---- Stay Above 60 -----------------------------------------------------------------------------------------------------------
-- The bend is what counts: at 18 m/s a car needs 30 metres to come round, so round and round in the lane the floor leaves, not fast.
T.sixty = {lane = 6.5, off = .35, round = 9, slow = .6, posts = 30, crash = 9, near = 2, noise = 16, sleepy = 520, keep = .3, pace = 18.3}
function H.sixty(b)
  local p, m, t, s = b.p, b.m, T.sixty, b.skill
  if not looks(b, t) then return end
  local stays, there = reach(b)
  stays = b:seen("reach", stays) or stays
  local others = b:others()
  if not b.way or (p.speed or 0) < 5 then b.way = sin(rad(p.heading or 0) - atan(p.x, p.y)) >= 0 and 1 or -1 end
  if b.r:t() < 2500 and #others > 3 then   -- the way round that most of them take
    local sum = 0
    for _, o in ipairs(others) do sum = sum + ((o.vx or 0) * o.y - (o.vy or 0) * o.x > 0 and 1 or -1) end
    if abs(sum) >= 3 then b.way = sum > 0 and 1 or -1 end
  end
  local lane, way = min(stays - t.lane - 3 * b.c.pushy * (1 - s), 44), b.way
  plan(b, {there = there, ways = traffic(b, s > .35 and 9 or 7, .25, 45, 4), best = 4, dt = .25, steps = s > .35 and {3, 6} or {3, 4}, speeds = s > .5 and {t.pace, 20.5, 17.3} or {t.pace + 2.5}, turns = {0, -.12, .12, -.3, .3, -.55, .55, -1, 1}, turns2 = s > .5 and {0, -.25, .25, -.5, .5, -.75, .75, -1, 1} or {0, -.45, .45, -.8, .8}, noise = t.noise * (1 - s) ^ 1.5, keep = t.keep,
    cost = function(q, i, l)
      local out = max(abs(q.x), abs(q.y))
      if out > there + .3 then return nil end
      local c = (q.v < 17 and (17 - q.v) * t.slow + .5 or 0) + (out > there - 2 and 5 * (out - there + 2) or out > stays and .3 or 0)
      if abs(abs(q.x) - 14) < 2.6 and abs(abs(q.y) - 14) < 2.6 then c = c + t.posts end
      for _, w in ipairs(l.ways) do local at = w[i]; local d = (at[1] - q.x) ^ 2 + (at[2] - q.y) ^ 2; if d < 30 then c = c + (d < 16 and t.crash or t.near) * (1 - i * .07) end end
      return c
    end, last = function(q)
      local r = max(.1, sqrt(q.x * q.x + q.y * q.y))
      return abs(r - lane) * t.off + (1 - (sin(q.h) * q.y - cos(q.h) * q.x) / r * way) * t.round + max(0, 17.5 - q.v) * 3
    end})
end

-- ---- Light Trails -------------------------------------------------------------------------------------------------------------
-- Where a car could go and still have room afterwards. Slower turns tighter.
T.trails = {fast = 12, slow = 6.5, edge = 17, wary = .08, room = .25, most = .5, mid = .0709, noise = 26, sleepy = 330, keep = .628, touch = 2.8}
local function lit(b, x, y, gone, near)   -- a wall of light within sqrt(near) metres; the car's own only when it is far enough behind
  local own = b.v.trails[b.p]
  local posts = b.v.posts
  if not posts then return false end
  local ix, iy = floor(x / 4), floor(y / 4)
  local jx, jy = x / 4 - ix > .5 and ix + 1 or ix - 1, y / 4 - iy > .5 and iy + 1 or iy - 1
  for k = 1, 4 do
    local cell = posts[(k % 2 == 1 and ix or jx) * 4096 + (k < 3 and iy or jy)]
    if cell then for i = 1, #cell do
      local q = cell[i]
      if (q.x - x) ^ 2 + (q.y - y) ^ 2 < near and (q.of ~= b.p or own and (#own - q.n) * 2 + gone > 13) then return true end
    end end
  end
  return false
end
function H.trails(b)
  local t, s = T.trails, b.skill
  if not looks(b, t) then return end
  local stays, there = reach(b)
  local far = s > .35 and 5 or 3
  plan(b, {there = there, ways = traffic(b, 3 + far, .2, 30), best = 3, dt = .2, steps = {3, far}, speeds = {t.fast, t.slow}, speeds2 = {8.5}, turns = {0, -.45, .45, -1, 1}, noise = t.noise * (1 - s) ^ 1.5, keep = t.keep, cost = function(q, i, l)
    local out = max(abs(q.x), abs(q.y))
    local x, y = q.x + sin(q.h) * 1.2, q.y + cos(q.h) * 1.2
    if out > there - .3 or lit(b, x, y, q.v * i * .2, t.touch) then return nil end
    for _, w in ipairs(l.ways) do   -- the light they are going to leave
      for j = i % 2 + 1, i, 2 do local e = w[j]; if (e[1] - x) ^ 2 + (e[2] - y) ^ 2 < 5 then return nil end end
    end
    return out > stays and 1 or out > stays - t.edge and t.wary or 0
  end, last = function(q, _, i)
    local room, most = 0, 0
    local quick = i == 3   -- a first look: straight on only
    for k = quick and 0 or -1, quick and 0 or 1 do
      local h, open = q.h + k * 1.1, 0
      local dx, dy = sin(h), cos(h)
      for d = 3, s > .35 and 21 or 12, 3 do
        local x, y = q.x + dx * d, q.y + dy * d
        if max(abs(x), abs(y)) > stays or lit(b, x, y, 20, 3.5) then break end
        open = d
      end
      room, most = room + open, max(most, open)
    end
    return -room * t.room * (quick and 4 or 1.6) - most * t.most + sqrt(q.x * q.x + q.y * q.y) * t.mid
  end})
end

-- ---- Falling Lots -------------------------------------------------------------------------------------------------------------
-- A slab that was driven on is gone a moment later: slowly from one to the next, along the edge of what is there, never into a dead end.
T.carfloor = {fresh = 1.1, room = 1.6, spare = .12, noise = 7, sleepy = 560, keep = .15, slow = 5.5, fast = 9}
function H.carfloor(b)
  local p, v, t, s = b.p, b.v, T.carfloor, b.skill
  local here = b:under()
  if not here or not looks(b, t) then return end
  local z, lasts, far = p.z, lerp(1600, 900, clamp(b.r:t() / 70000, 0, 1)) / 1000, s > .35
  local slabs = {}   -- by their place in the grid: asked for again and again
  local function slab(x, y)
    local k = floor(x / 8) * 4096 + floor(y / 8)
    local q = slabs[k]
    if q == nil then q = v:under(floor(x / 8) * 8 + 4, floor(y / 8) * 8 + 4, z) or false; slabs[k] = q end
    return q
  end
  plan(b, {ways = {}, best = 4, dt = .25, steps = far and {4, 6} or {3, 4}, turns = {0, -.5, .5, -1, 1}, speeds = {t.slow, t.fast}, speeds2 = {6.5}, turns2 = {0, -.6, .6, -1, 1}, noise = t.noise * (1 - s) ^ 1.5, keep = t.keep, cost = function(q, i, l)
    local o = slab(q.x, q.y)
    if not o then return nil end
    if o == l.on and o.state == "normal" and l.till and i * .25 < l.till then return 0 end
    l.on = o
    local till
    if o.state ~= "normal" then till = lasts - (b.t - o.since) / 1000
    else
      local was = l.set
      while was and was.q ~= o do was = was.on end
      if not was then
        l.set, l.till = {q = o, t = i * .25, on = l.set}, i * .25 + lasts - t.spare
        return o == here and 0 or t.fresh
      end
      till = was.t + lasts
    end
    l.till = till - t.spare
    if i * .25 > till - t.spare then return nil end
    return 0
  end, last = function(q, l)
    local n = 0
    for dx = -16, 16, 8 do for dy = -16, 16, 8 do
      local o = slab(q.x + dx, q.y + dy)
      if o and o.state == "normal" then
        local was = l.set
        while was and was.q ~= o do was = was.on end
        if not was then n = n + (dx * dx + dy * dy <= 128 and .5 or .33) end
      end
    end end
    return -n * t.room
  end})
end

-- ---- Swap ---------------------------------------------------------------------------------------------------------------------
-- What a way brings, over the time it takes: rings first, and home with them before the change comes.
T.swap = {edge = .5, spare = .25, home = .177, ring = .25, bank = 3.57, lost = .1, first = .612, pause = .8, unsure = .8, sleepy = 460, top = 37.9}
function H.swap(b)
  local p, v, t, s = b.p, b.v, T.swap, b.skill
  if not looks(b, t) then return end
  local top = b.r.def.top(b.r, p)
  local load, left = tonumber(top[1].value) or 0, ((v.ends or b.t) - b.t) / 1000 - t.spare
  local me, rings = now_at(b, p), {}
  local others = b:others()
  for _, k in pairs(v.marks) do if k.colour == "lime" then
    local dx, dy = k.x - me.x, k.y - me.y
    rings[#rings + 1] = {k = k, far = sqrt(dx * dx + dy * dy) + abs((deg(atan(dx, dy) - me.h) + 540) % 360 - 180) * .06 + b:rand(0, 14 * (1 - s) ^ 1.5)}
  end end
  table.sort(rings, function(x, y) if x.far ~= y.far then return x.far < y.far end return x.k.id < y.k.id end)
  local function takes(q, x, y, near, mps)
    for i = 1, 26 do
      if (q.x - x) ^ 2 + (q.y - y) ^ 2 < near * near then   -- and is there room to go on from there, or only air?
        local l = q.v * q.v / 25 + 3
        return i * .2, not v:under(q.x + sin(q.h) * l, q.y + cos(q.h) * l, 0)
      end
      towards(q, x, y, mps, .2)
      if i % 2 == 0 then
        local l = q.v * q.v / 25 + 1
        if not v:under(q.x + sin(q.h) * l, q.y + cos(q.h) * l, 0) then   -- brakes at the edge
          q.v = max(3, q.v - 5.6)
          if not v:under(q.x, q.y, 0) then return 9 end
        end
      end
    end
    return 9
  end
  local best, x, y, fast
  local function try(worth, tx, ty, near, on)
    for _, mps in ipairs(s > .4 and (on and {6, 10, t.top} or {8, 13, t.top}) or {7 + 6 * s}) do
      local q = {x = me.x, y = me.y, h = me.h, v = me.v}
      local sec, edge = takes(q, tx, ty, near, mps)
      if sec < left then
        local w = worth
        if on then   -- and home from there
          local home = sec + sqrt(tx * tx + ty * ty) / 9 + .5
          if home < left - .1 then w, sec = w + load + t.bank, home else w = w * t.lost end
        end
        if edge then w = w * t.edge end
        w = w / (sec + t.pause) * b:rand(1 - t.unsure * (1 - s), 1)
        if not best or w > best then best, x, y, fast = w, tx, ty, mps end
      end
    end
  end
  if load > 0 then try(load + t.home, 0, 0, 5.6) end
  for i = 1, min(s > .4 and 3 or 2, #rings) do
    local k, first = rings[i].k, 1
    for _, o in ipairs(others) do if dist(o, k) + 3 < b:dist(k) and (o.vx or 0) * (k.x - o.x) + (o.vy or 0) * (k.y - o.y) > 0 then first = t.first end end
    try(t.ring * first, k.x, k.y, 3.1, true)
  end
  if not x then local k = rings[1] and rings[1].k; return b:go(k and k.x or 0, k and k.y or 0, {mps = 8}) end
  local d = max(.1, sqrt((x - me.x) ^ 2 + (y - me.y) ^ 2))   -- through it, not to a stop on it
  local ex, ey = x + (x - me.x) / d * 5, y + (y - me.y) / d * 5
  if not v:under(ex, ey, 0) then ex, ey = x, y end
  b:go(ex, ey, {mps = fast})
end

-- ---- Boost Race ---------------------------------------------------------------------------------------------------------------
-- As far along the way as one gets in two or three seconds, on the road: the braking before a corner comes of itself.
T.pickup = {side = 5.8, rim = 1.6, off = 7, wall = 6, star = 1, crowd = .8, speed = .5, noise = 34, sleepy = 520, keep = .5, clear = 1.1, bend = .3, aim = 40}
function H.pickup(b)
  local p, v, t, s = b.p, b.v, T.pickup, b.skill
  local way = v.shown.way
  local n = #way
  if p.home then if b.to then b:stop() end return end
  if (p.z or 0) > 2.5 or (p.z or 0) < -.5 or not looks(b, t) then return end
  local at, near
  for k = (b.step or n) - 3, (b.step or n) + 9 do local e = b:dist(way[(k - 1) % n + 1]); if not near or e < near then at, near = k, e end end
  b.step = at
  if (p.speed or 0) < 1.5 and b.r:t() > 2500 then b.still = b.still or b.t else b.still = nil end
  if b.still and b.t - b.still > 500 or b.free and b.t < b.free then   -- the nose at a wall: it backs away when it is sent somewhere else
    if not b.free or b.t > b.free then b.free = b.t + 900 end
    local w = way[(at + 1) % n + 1]
    return b:go(w.x, w.y, {mps = 7})
  end
  local has = b.r.def.top(b.r, p)[2].value
  local none, boost, stars = has == b.r:say("none"), has == b.r:say("boost"), {}
  if none then for _, k in pairs(v.marks) do if k.kind == "beacon" and b:dist(k) < 38 * (.4 + .6 * s) and (k.x - p.x) * sin(rad(p.heading or 0)) + (k.y - p.y) * cos(rad(p.heading or 0)) > 0 then stars[#stars + 1] = k end end end
  local far = s > .35
  local road = {}   -- the bit of it that counts now
  for k = at - 1, at + 14 do road[k] = way[(k - 1) % n + 1] end
  local _, turn = plan(b, {ways = traffic(b, far and 9 or 6, .23, 22, 3), dt = .23, steps = far and {3, 6} or {3, 3}, turns = {0, -.25, .25, -.6, .6, -1, 1}, turns2 = {0, -.35, .35, -1, 1}, best = 2, speeds = far and {30, 10} or {30, 13}, speeds2 = far and {30, 9} or {12}, noise = t.noise * (1 - s) ^ 1.5, keep = t.keep, cost = function(q, i, l)
    local k, d, x, y = l.at or at, nil, q.x, q.y
    local out = road[k - 1]   -- metres beside the middle of the road
    out = max(abs(out.x - x), abs(out.y - y))
    for j = k, min(k + 2, at + 14) do
      local w = road[j]
      local dx, dy = w.x - x, w.y - y
      local e = dx * dx + dy * dy
      if not d or e < d then k, d = j, e end
      out = min(out, max(dx < 0 and -dx or dx, dy < 0 and -dy or dy))
    end
    l.at = k
    if out > 12 then return nil end
    local c = out > t.side and (out - t.side) * t.rim or 0
    if out > t.off then c = c + t.wall + (out - t.off) * 10 end
    for _, e in ipairs(stars) do if (e.x - q.x) ^ 2 + (e.y - q.y) ^ 2 < 7 then c = c - t.star end end
    for _, w in ipairs(l.ways) do local e = w[i]; if (e[1] - q.x) ^ 2 + (e[2] - q.y) ^ 2 < 14 then c = c + t.crowd end end
    return c
  end, last = function(q, l)
    local w, e = way[(l.at - 1) % n + 1], way[l.at % n + 1]
    local h = rad(w.heading)
    return -(l.at * 8 + (q.x - w.x) * sin(h) + (q.y - w.y) * cos(h)) - q.v * t.speed * cos(q.h - rad(e.heading))
  end})
  if boost then   -- 12 m/s more: only where there is room to brake again before the next corner; who is not good sees that late
    if abs(turn) < t.bend then
      local v1 = (p.speed or 0) + 12
      for k = 0, floor((v1 * v1 - 110) / 224 * t.clear * (.4 + .6 * s)) + 1 do if way[(at + k - 1) % n + 1].corner then return end end
      if b:every("item", 300 + 900 * (1 - s)) then b:key() end
    end
  elseif not none and b:every("item", 400 + 1200 * (1 - s)) then   -- for somebody who is in front
    local h = rad(p.heading or 0)
    for _, o in ipairs(b:others()) do if (o.x - p.x) * sin(h) + (o.y - p.y) * cos(h) > 4 and b:dist(o) < t.aim then b:key(); break end end
  end
end
return A
