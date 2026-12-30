-- Players to measure the AI players against; only for tests. An expert sees what the AI players see, moves in the same body, takes a quarter
-- of a second to notice things, and has all the time in the world to think. Its aim is that of the best AI player.
return function(require)
  local A, K = require("ai"), require("kit")
  local floor, sqrt, abs, max, min, sin, cos, rad, deg, atan, pi = math.floor, math.sqrt, math.abs, math.max, math.min, math.sin, math.cos, math.rad, math.deg, math.atan, math.pi
  local clamp, dist, SIZE = K.clamp, K.dist, A.SIZE
  local E, N = {}, {}
  -- ---- naive ones ------------------------------------------------------------------------------------------------------------------
  -- Runs about and shoots at whoever is near and in sight.
  local function runs(b)
    local o, d = nil, nil
    for _, q in ipairs(b:foes()) do local e = b:dist(q); if b:sees(q) and (not d or e < d) then o, d = q, e end end
    b:shoot(b:seen("o", o or false) == o and o or nil)
    if b:every("go", 2200) then local h = b.v.half - 2; b:go(b:rand(-h, h), b:rand(-h, h)) end
  end
  N.ladder, N.clash, N.laststand = runs, runs, runs
  -- Drives to some place on the floor that stands, then to another one.
  local function drives(mps) return function(b)
    if not b:every("go", 2200) then return end
    local q = A.somewhere(b, 30)
    if q then b:go(q.x, q.y, {mps = mps}) end
  end end
  for _, id in ipairs({"derby", "carfloor", "trails", "swap"}) do N[id] = drives(11) end
  N.sixty = drives(20)
  function N.lastspace(b)   -- to some space, without looking who is nearer
    local open = {}
    for _, k in pairs(b.v.marks) do if k.kind == "ring" and k.colour == "lime" then open[#open + 1] = k end end
    table.sort(open, function(x, y) return x.id < y.id end)
    if #open == 0 then b.m.bay = nil; return drives(9)(b) end
    if not b:seen("open", true, 700) then return end
    local still
    for _, k in ipairs(open) do if k == b.m.bay then still = k end end
    b.m.bay = still or b:pick(open)
    b:go(b.m.bay.x, b.m.bay.y, {mps = min(11, max(0, b:dist(b.m.bay) - 1))})
  end
  function N.pickup(b)   -- from corner to corner at one speed
    local way, n = b.v.shown.way, #b.v.shown.way
    if b.p.home then return b:stop() end
    local at, near
    for k = (b.step or n) - 2, (b.step or n) + 8 do local e = b:dist(way[(k - 1) % n + 1]); if not near or e < near then at, near = k, e end end
    b.step = at
    local q = way[(at + 1) % n + 1]
    b:go(q.x, q.y, {mps = 10})
  end
  -- ---- experts at the wheel: they try out in their head where the car would be, many ways of steering, and take the best ----------------
  -- The car as the engine drives it. turn -1 to 1; box: how far out the floor stays, for the braking the car does by itself.
  local function roll(q, turn, mps, dt, box)
    local s, c = sin(q.h), cos(q.h)
    if box then
      local d = min(s > 0 and (box - q.x) / s or s < 0 and (-box - q.x) / s or 1e9, c > 0 and (box - q.y) / c or c < 0 and (-box - q.y) / c or 1e9)
      if d < q.v * q.v / 22.4 + 2.6 then mps = min(mps, d > 3 and sqrt(16.8 * (d - 2.6)) or 0) end
    end
    q.v = q.v + clamp(mps - q.v, -14 * dt, 9 * dt)
    q.h = q.h + turn * min(2.007, q.v / 5, 11 / max(.1, q.v)) * dt
    q.x, q.y = q.x + sin(q.h) * q.v * dt, q.y + cos(q.h) * q.v * dt
  end
  -- The same with a place to go to: the engine's own way of getting there.
  local function towards(q, x, y, mps, dt)
    local dx, dy = x - q.x, y - q.y
    local n = sqrt(dx * dx + dy * dy)
    local off = (deg(atan(dx, dy) - q.h) + 540) % 360 - 180
    if n <= 1 then return roll(q, 0, 0, dt) end
    if abs(off) > 110 and n < 9 then   -- backwards
      q.v = max(-5, q.v - 9 * dt)
      q.h = q.h - (off > 0 and -1 or 1) * min(2.007, abs(q.v) / 5) * dt * (q.v < 0 and 1 or 0)
      q.x, q.y = q.x + sin(q.h) * q.v * dt, q.y + cos(q.h) * q.v * dt
      return
    end
    roll(q, clamp(off / 25, -1, 1), min(mps, max(4, mps * (1 - min(.75, abs(off) / 120)))), dt)
  end
  -- Where a car is right now: the places are up to 150 ms old.
  local function me(b, p)
    p = p or b.p
    local dt = min(.2, (b.t - (p.seen or b.t)) / 1000)
    return {x = p.x + (p.vx or 0) * dt, y = p.y + (p.vy or 0) * dt, h = rad(p.heading or 0), v = p.speed or 0}
  end
  local function steer(b, q, turn, mps)
    local off = turn * 25 + (abs(turn) > .8 and turn * 26 or turn * 8)
    local h = q.h + rad(off)
    b:go(q.x + sin(h) * 60, q.y + cos(h) * 60, {mps = min(60, mps / (1 - abs(off) / 120))})
  end
  -- Where the others will be: as they go now, in the bend they are in.
  local function traffic(b)
    local list = {}
    for _, o in ipairs(b:others()) do
      local h = rad(o.heading or 0)
      local e = o.bend
      if not e or e.t ~= o.seen then
        local w = e and o.seen > e.t and ((h - e.h + pi) % (2 * pi) - pi) / (o.seen - e.t) * 1000 or 0
        o.bend = {t = o.seen, h = h, w = clamp(w, -2, 2)}
      end
      local q = me(b, o)
      q.w, q.o = o.bend.w, o
      list[#list + 1] = q
    end
    return list
  end
  -- Every way of steering of `turns` x `speeds`, then every one of `turns` again: cost(q, t, line) of each tenth of a second (nil: that is
  -- the end of it), last(q, line). Returns the first turn and speed of the cheapest.
  local function plan(b, o)
    local q0, best, turn, mps = me(b), nil, 0, o.speeds[1]
    local ways = traffic(b)
    local n = #o.steps * 0 + (o.steps[1] + o.steps[2])
    for _, w in ipairs(ways) do   -- each one's places, once for all
      local q = {x = w.x, y = w.y, h = w.h}
      for i = 1, n do
        w[i] = {q.x, q.y, q.h}
        q.h = q.h + w.w * .1 * max(0, 1 - i * .06)
        q.x, q.y = q.x + sin(q.h) * w.v * .1, q.y + cos(q.h) * w.v * .1
      end
    end
    for _, m in ipairs(o.speeds) do for _, u in ipairs(o.turns) do
      local base, line = 0, {ways = ways}
      local q = {x = q0.x, y = q0.y, h = q0.h, v = q0.v}
      local dead
      for i = 1, o.steps[1] do
        roll(q, u, m, .1, o.box)
        local c = o.cost(q, i, line)
        if not c then dead = i; break end
        base = base + c
      end
      if dead then
        local c = base + 1000 - dead * 10
        if not best or c < best then best, turn, mps = c, u, m end
      else for _, u2 in ipairs(o.turns2 or o.turns) do for _, m2 in ipairs(o.speeds2 or {m}) do
        local r, c = {x = q.x, y = q.y, h = q.h, v = q.v}, base
        local l2 = {ways = ways, hit = line.hit and {table.unpack(line.hit)}, set = line.set, up = line}
        for i = o.steps[1] + 1, n do
          roll(r, u2, m2, .1, o.box)
          local e = o.cost(r, i, l2)
          if not e then c = c + 1000 - i * 10; dead = true; break end
          c = c + e
        end
        if not dead and o.last then c = c + o.last(r, l2) end
        dead = nil
        if not best or c < best then best, turn, mps = c, u, m end
      end end end
    end end
    steer(b, q0, turn, mps)
    return best, turn, mps
  end
  local function staying(b)   -- how far out the floor stays, and how far out there still is some
    local reach, there = 0, 0
    for _, q in ipairs(b.v.list) do if q.kind == "floor" or q.kind == "slab" then
      local e = abs(q.x) + SIZE[q.kind][1] / 2
      if q.state == "normal" then reach = max(reach, e) end
      if b.v:solid(q) then there = max(there, e) end
    end end
    return reach, there
  end

  function E.lastspace(b)
    local open = {}
    for _, k in pairs(b.v.marks) do if k.kind == "ring" and k.colour == "lime" then open[#open + 1] = k end end
    table.sort(open, function(x, y) return x.id < y.id end)
    if not b:seen("open", #open > 0, #open > 0 and 260 or 0) then   -- near the middle, slowly: from there everything is near
      local an = atan(b.p.x, b.p.y) + .9 * b.c.side
      return b:go(sin(an) * 9, cos(an) * 9, {mps = 7})
    end
    if #open == 0 then return end
    local function takes(q0, k, mps, brake)   -- seconds until it stands in there
      local q = {x = q0.x, y = q0.y, h = q0.h, v = q0.v}
      for i = 1, 90 do
        local d = sqrt((k.x - q.x) ^ 2 + (k.y - q.y) ^ 2)
        if d < 3 and q.v < 1.5 then return i * .1 end
        towards(q, k.x, k.y, min(mps, sqrt(2 * brake * max(0, d - 2.2))), .1)
      end
      return 10
    end
    local cars, best, e, how = {}, nil, nil, nil
    for _, o in ipairs(b:others(function(o) return (o.speed or 0) > .3 or b.t - (o.seen or 0) < 0 or true end)) do cars[#cars + 1] = me(b, o) end
    local q0 = me(b)
    for _, k in ipairs(open) do
      local mine, fast = 99, nil
      for _, mps in ipairs({5, 8, 11, 15, 20, 26}) do local t = takes(q0, k, mps, 11); if t < mine then mine, fast = t, mps end end
      local first = 99
      for _, q in ipairs(cars) do if dist(q, k) < 45 then first = min(first, takes(q, k, 13, 8)) end end
      local w = mine + max(0, mine - first + .2) * 2.5 - (b.m.bay == k.id and .35 or 0)
      if not e or w < e then best, e, how = k, w, fast end
    end
    b.m.bay = best.id
    local d = dist(q0, best)
    b:go(best.x, best.y, {mps = d < 2.6 and 0 or min(how, sqrt(2 * 11 * max(0, d - 2.2)))})
  end

  local TURNS = {0, -.3, .3, -1, 1}
  local FINE = {0, -.12, .12, -.3, .3, -.55, .55, -1, 1}
  function E.derby(b)
    local edge, there = staying(b)
    local outer = max(8, edge - 6)
    plan(b, {turns = FINE, turns2 = TURNS, speeds = {18, 9, 26}, steps = {7, 11}, box = there, cost = function(q, i, l)
      local out = max(abs(q.x), abs(q.y))
      if out > there + .3 then return nil end
      local c = out > edge and 1.5 + (out - edge) * .4 or out > outer and (out - outer) * .12 or 0
      if q.v < 6 then c = c + .5 end
      l.hit = l.hit or {}
      for k, w in ipairs(l.ways) do
        local at = w[i]
        local dx, dy = at[1] - q.x, at[2] - q.y
        local d2 = dx * dx + dy * dy
        if d2 < 17 and not l.hit[k] then
          local d = max(.1, sqrt(d2))
          local va, vb = max(0, (sin(q.h) * dx + cos(q.h) * dy) / d * q.v), max(0, -(sin(at[3]) * dx + cos(at[3]) * dy) / d * w.v)
          l.hit[k] = true
          local function hurt(angle) return clamp((va + vb - 4) * 1.5, 0, 26) * (angle >= .87 and angle <= 2.27 and 1.7 or angle > 2.27 and 1.2 or .7) end
          local soon = 1 - i * .025   -- what is further off is less sure
          if va > vb then c = c - hurt(abs((atan(-dx, -dy) - at[3] + pi) % (2 * pi) - pi)) * .8 * soon
          else c = c + hurt(abs((atan(dx, dy) - q.h + pi) % (2 * pi) - pi)) * soon end
        end
      end
      return c
    end, last = function(q, l)
      local near = 99
      for _, w in ipairs(l.ways) do near = min(near, sqrt((w[18][1] - q.x) ^ 2 + (w[18][2] - q.y) ^ 2)) end
      return max(0, 12 - q.v) * .8 + near * .08 + max(0, max(abs(q.x), abs(q.y)) - outer) * .5
    end})
  end
  function E.sixty(b)
    local edge, there = staying(b)
    local others = b:others()
    if not b.m.way or b:every("look", 1500) then
      local sum = 0
      for _, o in ipairs(others) do sum = sum + ((o.vx or 0) * o.y - (o.vy or 0) * o.x > 0 and 1 or -1) end
      local own = sin(rad(b.p.heading) - atan(b.p.x, b.p.y)) >= 0 and 1 or -1
      b.m.way = b.m.way or own
      if b.r:t() < 2500 and abs(sum) >= 3 and #others > 3 then b.m.way = sum > 0 and 1 or -1 end
    end
    local lane = min(edge - 6.5, 44)
    plan(b, {turns = FINE, turns2 = {0, -.25, .25, -.5, .5, -.75, .75, -1, 1}, speeds = {18.3, 20.5, 17.3}, steps = {8, 15}, box = there, cost = function(q, i, l)
      local out = max(abs(q.x), abs(q.y))
      if out > there + .3 then return nil end
      local c = (q.v < 17 and (17 - q.v) * .6 + .5 or 0) + (out > there - 2 and 5 * (out - there + 2) or out > edge and .3 or 0)
      if abs(abs(q.x) - 14) < 2.4 and abs(abs(q.y) - 14) < 2.4 then c = c + 30 end
      for _, w in ipairs(l.ways) do local at = w[i]; local d = (at[1] - q.x) ^ 2 + (at[2] - q.y) ^ 2; if d < 30 then c = c + (d < 16 and 9 or 2) * (1 - i * .03) end end
      return c
    end, last = function(q)
      local r = max(.1, sqrt(q.x * q.x + q.y * q.y))
      local round = (sin(q.h) * q.y - cos(q.h) * q.x) / r * b.m.way
      return abs(r - lane) * .35 + (1 - round) * 9 + max(0, 17.5 - q.v) * 3
    end})
  end

  -- The first wall of light on a short bit of way, and how it will grow.
  local function lit(b, q, i, ways)
    local v, own = b.v, b.v.trails[b.p]
    local x, y = q.x + sin(q.h) * 1.5, q.y + cos(q.h) * 1.5
    for ix = -1, 1, 2 do for iy = -1, 1, 2 do
      for _, k in ipairs(v.posts and v.posts[floor((x + ix) / 4) * 4096 + floor((y + iy) / 4)] or {}) do
        if (k.of ~= b.p or own and (#own - k.n) * 2 + q.v * i * .1 > 13) and (k.x - x) ^ 2 + (k.y - y) ^ 2 < 2.6 then
          local l = v.trails[k.of]   -- gone by then?
          if not (l and #l - l.first >= l.length / 2 - 1 and (k.n - l.first) * 2 < (k.of.speed or 0) * i * .1 - 2) then return true end
        end
      end
    end end
    for _, w in ipairs(ways) do for j = 1, i, 2 do if (w[j][1] - x) ^ 2 + (w[j][2] - y) ^ 2 < 3.5 then return true end end end
  end
  function E.trails(b)
    local edge, there = staying(b)
    plan(b, {turns = {0, -.4, .4, -1, 1}, speeds = {12, 6.5}, speeds2 = {8}, steps = {6, 14}, box = there, cost = function(q, i, l)
      local out = max(abs(q.x), abs(q.y))
      if out > there - .3 or lit(b, q, i, l.ways) then return nil end
      return out > edge and .5 or out > edge - 17 and .04 or 0
    end, last = function(q, l)   -- how much room there is from there on
      local room, most = 0, 0
      for k = -2, 2 do
        local r, far = {x = q.x, y = q.y, h = q.h + k * .7, v = 1}, 0
        for d = 2, 30, 2 do
          r.x, r.y = q.x + sin(r.h) * d, q.y + cos(r.h) * d
          if max(abs(r.x), abs(r.y)) > edge or lit(b, r, 20, l.ways) then break end
          far = d
        end
        room, most = room + far, max(most, far)
      end
      return -room * .25 - most * .5 + sqrt(q.x * q.x + q.y * q.y) * .12
    end})
  end

  function E.carfloor(b)
    local p, v = b.p, b.v
    if not p.x or not v:under(p.x, p.y, p.z) then return end
    local t0 = b.r:t()
    local lasts = K.lerp(1600, 900, t0 / 70000) / 1000
    local z, age = floor((p.z + 3) / 9) * 9, {}
    local function slab(x, y)
      local q = v:under(x, y, z)
      return q and q.state ~= "fall" and q.state ~= "gone" and q or nil
    end
    local here = slab(p.x, p.y)
    plan(b, {turns = {0, -.5, .5, -1, 1}, speeds = {5.5, 7.5, 11}, speeds2 = {6.5}, steps = {9, 18}, cost = function(q, i, l)
      local s = slab(q.x, q.y)
      if not s then return nil end
      local t = i * .1
      local seen = l.set
      while seen and seen.q ~= s do seen = seen.on end
      local gone
      if s.state == "crack" then gone = lasts - (b.t - s.since) / 1000
      elseif seen then gone = seen.t + lasts
      else l.set = {q = s, t = t, on = l.set}; return s == here and 0 or 1.1 end
      if t > gone - .12 then return nil end
      return 0
    end, last = function(q, l)
      local n, x, y = 0, floor(q.x / 8 + .5), floor(q.y / 8 + .5)
      local todo, seen = {}, {}
      for dx = -2, 2 do for dy = -2, 2 do
        local s = slab(q.x + dx * 8, q.y + dy * 8)
        local used = l.set
        while used and used.q ~= s do used = used.on end
        if s and s.state == "normal" and not used then n = n + 1 / (1 + max(abs(dx), abs(dy))) end
      end end
      return -n * 1.6
    end})
  end

  function E.swap(b)
    local p, v = b.p, b.v
    local top = b.r.def.top(b.r, p)
    local load, left = tonumber(top[1].value) or 0, ((v.ends or b.t) - b.t) / 1000
    local rings, q0 = {}, me(b)
    for _, k in pairs(v.marks) do if k.colour == "lime" then rings[#rings + 1] = k end end
    table.sort(rings, function(x, y) local d, e = dist(q0, x), dist(q0, y); if d ~= e then return d < e end return x.id < y.id end)
    local function takes(q, x, y, reach, mps)
      for i = 1, 60 do
        if (q.x - x) ^ 2 + (q.y - y) ^ 2 < reach * reach then return i * .1 end
        towards(q, x, y, mps, .1)
        local s = v:under(q.x + sin(q.h) * q.v * q.v / 25, q.y + cos(q.h) * q.v * q.v / 25, 0)
        if not s then q.v = max(3, q.v - 1.4) end
        if not v:under(q.x, q.y, 0) then return 9 end
      end
      return 9
    end
    local best, go, fast
    local function try(k, value, x, y, reach, onward)
      for _, mps in ipairs({7, 11, 15, 20}) do
        local q = {x = q0.x, y = q0.y, h = q0.h, v = q0.v}
        local t = takes(q, x, y, reach, mps)
        if t < left - .25 then
          local w, tt = value, t
          if onward then local t2 = takes(q, 0, 0, 5.4, 14); if t + t2 < left - .3 then w, tt = w + load + 1, t + t2 else w = w * .1 end end
          local r = w / (tt + .8)
          if not best or r > best then best, go, fast = r, {x, y}, mps end
        end
      end
    end
    if load > 0 then try(nil, load + .3, 0, 0, 5.6) end
    for i = 1, min(5, #rings) do
      local k, first = rings[i], 1
      for _, o in ipairs(b:others()) do if dist(o, k) + 3 < dist(q0, k) and (o.vx or 0) * (k.x - o.x) + (o.vy or 0) * (k.y - o.y) > 0 then first = .35 end end
      try(k, .25 * first, k.x, k.y, 3.1, true)
    end
    if not go then b:go(rings[1] and rings[1].x or 0, rings[1] and rings[1].y or 0, {mps = 8}); return end
    local d = max(.1, sqrt((go[1] - q0.x) ^ 2 + (go[2] - q0.y) ^ 2))   -- through it
    local x, y = go[1] + (go[1] - q0.x) / d * 5, go[2] + (go[2] - q0.y) / d * 5
    if not v:under(x, y, 0) then x, y = go[1], go[2] end
    b:go(x, y, {mps = fast})
  end

  function E.pickup(b)
    local p, v, way = b.p, b.v, b.v.shown.way
    local n = #way
    if p.home then return b:stop() end
    local at, near
    for k = (b.step or n) - 3, (b.step or n) + 9 do local e = b:dist(way[(k - 1) % n + 1]); if not near or e < near then at, near = k, e end end
    b.step = at
    if (p.z or 0) > 2.5 or (p.z or 0) < -.5 then return end
    if (p.speed or 0) < 1.5 and b.r:t() > 2500 then b.still = b.still or b.t else b.still = nil end
    if b.still and b.t - b.still > 500 or b.free and b.t < b.free then   -- nose at a wall: the car backs away by itself when it is sent elsewhere
      if not b.free or b.t > b.free then b.free = b.t + 900 end
      local w = way[(at + 1) % n + 1]
      return b:go(w.x, w.y, {mps = 7})
    end
    local function on(x, y, k)   -- the step of the way it is at, and how far beside the middle
      local best, d
      for i = k - 1, k + 3 do local w = way[(i - 1) % n + 1]; local e = (w.x - x) ^ 2 + (w.y - y) ^ 2; if not d or e < d then best, d = i, e end end
      return best
    end
    local has = b.r.def.top(b.r, p)[2].value
    local none, boost = has == b.r:say("none"), has == b.r:say("boost")
    local stars = {}
    if none then for _, k in pairs(v.marks) do if k.kind == "beacon" and dist(k, p) < 45 then stars[#stars + 1] = k end end end
    local cost, turn, mps = plan(b, {turns = {0, -.2, .2, -.5, .5, -1, 1}, speeds = {30, 15, 10, 7}, speeds2 = {30, 12, 8}, steps = {7, 13}, cost = function(q, i, l)
      l.at = on(q.x, q.y, l.at or l.up and l.up.at or at)
      local out = 99   -- metres to the side of the road
      for d = -1, 1 do local w = way[(l.at + d - 1) % n + 1]; out = min(out, max(abs(w.x - q.x), abs(w.y - q.y))) end
      if out > 12 then return nil end
      local c = out > 5.8 and (out - 5.8) * .8 or 0
      if out > 7 then c = c + 3 + (out - 7) * 5 end
      for _, k in ipairs(stars) do if (k.x - q.x) ^ 2 + (k.y - q.y) ^ 2 < 6 then c = c - .5 end end
      for _, w in ipairs(l.ways) do local e = w[i]; if (e[1] - q.x) ^ 2 + (e[2] - q.y) ^ 2 < 14 then c = c + .4 end end
      return c
    end, last = function(q, l)
      local w, e = way[(l.at - 1) % n + 1], way[l.at % n + 1]
      local h = rad(w.heading)
      return -(l.at * 8 + (q.x - w.x) * sin(h) + (q.y - w.y) * cos(h)) - q.v * .5 * cos(q.h - rad(e.heading))
    end})
    if boost and abs(turn) < .3 then
      local free = true
      for k = 0, 4 do if way[(at + k - 1) % n + 1].corner then free = false end end
      if free and b:every("item", 300) then b:key() end
    elseif not none and not boost and b:every("item", 400) then
      for _, o in ipairs(b:others()) do
        local dx, dy, h = o.x - p.x, o.y - p.y, rad(p.heading or 0)
        if dx * sin(h) + dy * cos(h) > 4 and b:dist(o) < 40 then b:key(); break end
      end
    end
  end
  -- ---- experts with a weapon: every place a second away is weighed: whom one could hit from there, and who could hit back ---------------
  local REACH = {shotgun = 28, doubleshot = 28, smg = 55, microsmg = 55, rifle = 95, marksman = 130, revolver = 60, heavypistol = 60, pistol = 60, knife = 2.1, machete = 2.1}
  local function odds(aim, d) local a = .1 + .5 * aim; return min(.8, d > 20 and a * 20 / d or a * (1.35 - .35 * d / 20)) end
  local function shooter(give, take, hide)
    return function(b)
      local function did(o) return o.hurt_in == b.r and (o.hurts[b.p] or 0) / 45 or 0 end
      if A.save(b, 24) then b:shoot(nil); return end
      local p, v, m = b.p, b.v, b.m
      b.know = b.know or {}
      local list = {}
      for _, o in ipairs(b:foes()) do   -- only where they were seen last
        if b:sees(o) or p.hurt_in == b.r and p.hurt_by == o and b.t - p.hurt_at < 400 then b.know[o] = {x = o.x, y = o.y, z = o.z, vx = o.vx or 0, vy = o.vy or 0, t = b.t, o = o, sees = b:sees(o)} elseif b.know[o] then b.know[o].sees = false end
        local k = b.know[o]
        if k and b.t - k.t < 6000 then list[#list + 1] = k end
      end
      local melee = p.armed == "knife" or p.armed == "machete"
      local reach = REACH[p.armed or "knife"] or 40
      local target, w
      for _, k in ipairs(list) do if k.sees then
        local d = b:dist(k)
        if d < reach * 1.1 and p.armed then
          local e = odds(.31, d) * (1 + .5 * did(k.o)) * (k.o == m.target and 1.25 or 1)
          for _, q in ipairs(b.v.brains) do if q ~= b and q.p.team and q.p.team == p.team and q.last.shoot == k.o.session then e = e * 1.35 end end
          if not w or e > w then target, w = k, e end
        end
      end end
      m.target = target and target.o
      local aimed = b:seen("target", target and target.o or false, 260)
      b:shoot(aimed and target and aimed == target.o and aimed or nil, .317)
      if #list == 0 then
        if b.to and b:dist(b.to) > 1.5 and not b:every("roam", 5000) then return end
        local h = v.half - 6
        for _ = 1, 8 do local x, y = b:rand(-h, h), b:rand(-h, h); if not v:blocked(x, y, p.z, .5) and v:under(x, y, p.z) then return b:go(x, y) end end
        return
      end
      if melee then
        local o, d = b:nearest(list)
        local k = min(1, d / 6)
        return b:go(o.x + o.vx * k, o.y + o.vy * k)
      end
      local half, hurt = v.half - 1, 0
      if p.hurt_in == b.r then for _, n in pairs(p.hurts) do hurt = hurt + n / 200 end end
      local best, e
      for i = 0, 32 do
        local r = i == 0 and 0 or i <= 16 and 3 or 6.5
        local an = i * pi / 8 + (i > 16 and .2 or 0)
        local x, y = p.x + sin(an) * r, p.y + cos(an) * r
        local q = v:under(x, y, p.z)
        if abs(x) < half and abs(y) < half and q and q.state == "normal" and not v:blocked(x, y, p.z, .5) then
          local at = {x = x, y = y, z = p.z}
          local hit, got, near = 0, 0, 99
          for _, k in ipairs(list) do
            local fx, fy = k.x + clamp(k.vx, -5, 5) * .5, k.y + clamp(k.vy, -5, 5) * .5
            local dx, dy = fx - x, fy - y
            local d = sqrt(dx * dx + dy * dy)
            near = min(near, d)
            if not v:between(at, {x = fx, y = fy, z = p.z}) then
              if d < reach then hit = max(hit, odds(.31, d) * (1 + .5 * did(k.o))) end
              local h = abs((K.heading(k, at) - (k.o.heading or 0) + 540) % 360 - 180)
              local side = r > 0 and abs(sin(an) * dy - cos(an) * dx) / max(1, d) or 0
              got = got + odds(.2, d) * (h < 25 and 1 or .35) * (1 - .25 * side) * (REACH[k.o.armed or "pistol"] or 60) / ((REACH[k.o.armed or "pistol"] or 60) + 0)
            end
          end
          local c = hit * give - got * take * (1 + 1.5 * hurt) - (hit == 0 and near * (1 - hide) * .012 or 0) + b:rand(0, .01)
          if q and (abs(q.x) > v.half - 8 or abs(q.y) > v.half - 8) and hide > 0 then c = c - .06 end
          if not e or c > e then best, e = at, c end
        end
      end
      if best then b:go(best.x, best.y) end
    end
  end
  E.ladder, E.clash, E.laststand = shooter(1, .8, 0), shooter(1, .7, 0), shooter(.5, 3, 1)
  local out = {}
  for id, f in pairs(N) do out[id] = {naive = f, expert = E[id]} end
  return out
end
