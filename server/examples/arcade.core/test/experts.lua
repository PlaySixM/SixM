-- How somebody who is very good plays: the measure for the heads (test/lab.lua, test/level.lua). They know what a person on the stage
-- knows, notice a change after a quarter of a second and make no mistakes. b is a head as in ai.lua. Only for tests.
local E = {}
local floor, sqrt, abs, max, min, sin, cos, rad, atan = math.floor, math.sqrt, math.abs, math.max, math.min, math.sin, math.cos, math.rad, math.atan
local SEE = 250
local function dist(a, b) return sqrt((a.x - b.x) ^ 2 + (a.y - b.y) ^ 2) end
local function clamp(v, a, b) return v < a and a or v > b and b or v end
local function whole(q) return q and q.state == "normal" end

-- ---- pushing: whoever a push sends over an edge -------------------------------------------------------------------------------
local function ground(v, x, y, z)   -- v:under for plates, which is asked for a hundred times over
  local l = v.cells[floor(x / 4) * 4096 + floor(y / 4)]
  for i = 1, l and #l or 0 do
    local q = l[i]
    if q.kind ~= "tile" then return v:under(x, y, z) end
    if q.state ~= "gone" and q.state ~= "fall" and abs(q.z - z) < .8 and abs(q.x - x) <= 2.2 and abs(q.y - y) <= 2.2 then return q end
  end
end
-- Metres from o away from p until there is no ground that stays.
local function to_edge(b, from, o, far)
  local d = max(.1, dist(from, o))
  local ux, uy = (o.x - from.x) / d, (o.y - from.y) / d
  local v, z = b.v, b.p.z
  if v.memo_t ~= b.t or v.memo_z ~= z then v.memo, v.memo_t, v.memo_z = {}, b.t, z end   -- the same half metres again and again
  for k = 1, far or 7 do
    local x, y = o.x + ux * k, o.y + uy * k
    local at = floor(x * 2) * 65536 + floor(y * 2)
    if v.memo[at] == nil then v.memo[at] = ground(v, x, y, z) and true or false end
    if not v.memo[at] then return k end
  end
  return far or 7
end
local function pushes(b, worth)
  local p, m = b.p, b.m
  if not b.v.shove or b.t < (m.push or 0) then return end
  local best, e
  for _, o in ipairs(b:foes()) do
    if b:dist(o) < 2.2 and abs(o.z - p.z) < 1.5 then
      local w = to_edge(b, p, o)
      if w <= (worth or 7) and (not e or w < e) then best, e = o, w end
    end
  end
  if best then b:face(best); b:shove(best); m.push = b.t + 800; return best end
end

-- ---- trapdoor -------------------------------------------------------------------------------------------------------------------
-- As long on a plate as it holds, then on to the one from which most others can still be reached before somebody else has them.
local function next_plates(b, q, used)
  local l = {}
  for i = -1, 1 do for j = -1, 1 do if i ~= 0 or j ~= 0 then
    local o = b.v:under(q.x + i * 4, q.y + j * 4, q.z)
    if whole(o) and o ~= q and not (used and used[o]) then l[#l + 1] = o end
  end end end
  return l
end
local function reach(b, from, others, most)
  local seen, todo, n = {[from] = true}, {from}, 0
  for _, q in ipairs(todo) do
    local w = 1
    for _, o in ipairs(others) do if dist(o, q) < dist(b.p, q) then w = .35 end end
    n = n + w
    if #todo > most then break end
    for _, o in ipairs(next_plates(b, q)) do if not seen[o] then seen[o] = true; todo[#todo + 1] = o end end
  end
  return n
end
function E.trapdoor(b)
  local p, v, m = b.p, b.v, b.m
  b.next = b.t + 90
  local here = b:under()
  if not here then return end
  local others = b:others(function(o) return abs(o.z - p.z) < 2 end)
  if m.on_plate ~= here then
    m.on_plate = here
    m.since = b.t
    m.goal = nil
  end
  local hold = 1000 - 450 * min(1, (b.t - b.r.t0) / 80000)
  if not m.goal or not whole(m.goal) then
    local best, e
    for _, q in ipairs(next_plates(b, here)) do
      local w = reach(b, q, others, 24) - #next_plates(b, q) * .25 - ((q.x ~= here.x and q.y ~= here.y) and .6 or 0)
      if v:under(q.x, q.y, q.z - 7) then w = w + .8 end
      for _, o in ipairs(others) do if dist(o, q) < 3 then w = w - 4 end end
      if not e or w > e then best, e = q, w end
    end
    m.goal = best
  end
  if not m.goal then
    local below = v:under(p.x, p.y, p.z - 7)
    if not below and p.z > 3 then   -- over a hole down there too: where there is something
      for _, q in ipairs(v:around(p.x, p.y, p.z - 7, 6)) do if whole(q) then return b:go(clamp(q.x, here.x - 1.9, here.x + 1.9), clamp(q.y, here.y - 1.9, here.y + 1.9)) end end
    end
    return
  end
  local g = m.goal
  if here.state ~= "normal" and b.t - here.since > hold - 330 or b.t - m.since > hold then b:go(g.x, g.y)
  else b:go(here.x + clamp(g.x - here.x, -1, 1) * 1.45, here.y + clamp(g.y - here.y, -1, 1) * 1.45) end
end

-- ---- callout --------------------------------------------------------------------------------------------------------------------
function E.callout(b)
  local p, v, m = b.p, b.v, b.m
  b.next = b.t + 90
  local called = v.banner and v.banner.tone == "good" and v.banner.colour and v.banner or nil
  if called and b:seen("call", called, SEE) == called then
    if m.done ~= called then
      m.done, m.at = called, nil
      local d
      for _, q in ipairs(v.list) do if q.colour == called.colour and v:solid(q) then local e = b:dist(q); if not d or e < d then m.at, d = q, e end end end
    end
    local q = m.at
    if q and b.t < called.at + 6000 then
      local left = (v.ends or b.t) - b.t
      if v.shove and left > 0 and left < 2700 and b.t >= (m.push or 0) and b:dist(q) < 2.6 then   -- off it, too late to come back
        local o, d = b:nearest(b:others(function(o) return dist(o, q) < 3 end))
        if o and d < 1.92 then b:shove(o); m.push = b.t + 800 end
      end
      return b:go(q.x + clamp(p.x - q.x, -1.1, 1.1), q.y + clamp(p.y - q.y, -1.1, 1.1))
    end
  end
  if b:every("in", 500) then   -- where every colour is near
    local best, e
    for _, q in ipairs(v:around(p.x, p.y, p.z, 9)) do
      if whole(q) and q.colour ~= "dark" then
        local near = {}
        for _, o in ipairs(v.list) do if whole(o) then local d = dist(q, o); if not near[o.colour] or d < near[o.colour] then near[o.colour] = d end end end
        local w = b:dist(q) * .2 + sqrt(q.x * q.x + q.y * q.y) * .1
        for c, d in pairs(near) do if c ~= "dark" and c ~= "base" then w = w + d / 3 end end
        if not e or w < e then best, e = q, w end
      end
    end
    if best then b:go(best.x, best.y) end
  end
end

-- ---- a fight for the ground ----------------------------------------------------------------------------------------------------
-- Stays nearer the middle than the others, on ground that stays, out of reach of who could push it over the edge, and pushes who
-- stands with their back to it.
local function brawl(b, half, free)
  local p, v, m = b.p, b.v, b.m
  pushes(b, 6)
  if b.t < (m.plan or 0) then return end
  m.plan = b.t + 170
  local safe = {}
  for _, q in ipairs(v:around(p.x, p.y, p.z, 16)) do if whole(q) and q.kind == "tile" then safe[#safe + 1] = q end end
  if #safe == 0 then return end
  local cx, cy = 0, 0
  for _, q in ipairs(safe) do cx, cy = cx + q.x / #safe, cy + q.y / #safe end
  local foes, best, e = b:foes(), nil, nil
  table.sort(foes, function(x, y) return b:dist(x) < b:dist(y) end)
  for k = -1, 15 do
    local an, far = k / 8 * 6.283, k < 8 and 1.3 or 3
    local x, y = p.x + (k < 0 and 0 or sin(an) * far), p.y + (k < 0 and 0 or cos(an) * far)
    local q = ground(v, x, y, p.z)
    if whole(q) and (not free or v:way(p.x, p.y, x, y, p.z, 0)) then
      local w = sqrt((x - cx) ^ 2 + (y - cy) ^ 2) * .55
      for i = 1, min(3, #foes) do
        local o = foes[i]
        local d = sqrt((o.x - x) ^ 2 + (o.y - y) ^ 2)
        if d < 7 then
          local at = {x = x, y = y}
          local mine, theirs = to_edge(b, at, o), to_edge(b, o, at)
          if d < 3.2 and b.t < (m.push or 0) + 0 then w = w + (3.2 - d) * 2 end
          w = w + (theirs < 7 and (7 - theirs) or 0) * (d < 3 and .9 or .3) - (mine < 7 and (7 - mine) or 0) * (d < 3 and .8 or .35)
          if b.t >= (m.push or 0) then w = w + d * .12 end
        end
      end
      if not e or w < e then best, e = {x = x, y = y}, w end
    end
  end
  if best then b:go(best.x, best.y)
  else
    local q, d
    for _, s in ipairs(safe) do local f = b:dist(s) + sqrt(s.x * s.x + s.y * s.y) * .15; if not d or f < d then q, d = s, f end end
    b:go(q.x + clamp(p.x - q.x, -1.2, 1.2), q.y + clamp(p.y - q.y, -1.2, 1.2))
  end
end
function E.ringout(b) b.next = b.t + 90; brawl(b) end

-- ---- beams ---------------------------------------------------------------------------------------------------------------------
local function hops(b)
  local p, m, v = b.p, b.m, b.v
  if b.hop_at or b.t < (m.hopped or 0) then return end
  for _, q in ipairs(v.moving) do if q.kind == "beam" and v:solid(q) then
    local was
    for i = 0, 26 do
      local t = b.t + i * 40
      local x, y, _, yaw = v:pose(q, t)
      local k = i * .04
      local dx, dy = p.x + (p.vx or 0) * k - x, p.y + (p.vy or 0) * k - y
      local c, s = cos(rad(yaw)), sin(rad(yaw))
      local side, along = -dx * s + dy * c, dx * c + dy * s
      if was and side * was <= 0 and abs(side - was) < 5 and abs(along) < 6.6 then
        if t - b.t < 700 then b.hop_at, m.hopped = max(b.t, t - 20 - 445), t + 300 end
        return
      end
      was = side
    end
  end end
end
function E.beam(b)
  local p, v = b.p, b.v
  b.next = b.t + 90
  hops(b)
  if v.shove then return brawl(b) end
  local here, wall = b:under(), nil
  for _, q in ipairs(v.moving) do if q.kind == "wall" and v:solid(q) then wall = q end end
  local reach = 0
  for _, q in ipairs(v:around(0, 0, 0, 20)) do if q.kind == "tile" and whole(q) then reach = max(reach, max(abs(q.x), abs(q.y)) + 1) end end
  local r = max(.5, sqrt(p.x * p.x + p.y * p.y))
  local want = r
  if wall then
    local x, y = v:pose(wall)
    local at = sqrt(x * x + y * y)
    if abs(r - at) < 3 then want = at + 3.3 <= reach and (r >= at or at - 3.3 < 2.8) and at + 3.3 or at - 3.3 end
  end
  want = clamp(want, 3.2, max(3.2, reach))
  if here and here.state ~= "normal" or abs(want - r) > .3 then return b:go(p.x / r * want, p.y / r * want) end
  if b.to then b:stop() end
end

-- ---- walls with a gap ------------------------------------------------------------------------------------------------------------
function E.gaps(b)
  local p, v, m = b.p, b.v, b.m
  b.next = b.t + 90
  hops(b)
  local rows = {}
  for _, q in ipairs(v.moving) do
    local by = q.kind == "wall" and v:solid(q) and q.motions[1] and q.motions[1].by
    if by then
      local x, y = v:pose(q)
      local along = abs(by.x) > 1
      local to = along and (p.x - x) * (by.x > 0 and 1 or -1) or not along and (p.y - y) * (by.y > 0 and 1 or -1)
      local at = q.motions[1].at
      if to > -.9 then rows[at] = rows[at] or {to = to, along = along, at = at}; table.insert(rows[at], along and y or x) end
    end
  end
  local row
  for _, w in pairs(rows) do if not row or w.to < row.to then row = w end end
  if row and b.t - row.at > SEE then
    table.sort(row)
    local gap
    for i = 1, #row - 1 do if row[i + 1] - row[i] > 4.6 then gap = (row[i] + row[i + 1]) / 2 end end
    gap = gap or (row[1] > 0 and row[1] - 3 or row[#row] + 3)
    local other = (row.along and p.x or p.y) * .7
    local here = b:under()
    if here and here.state ~= "normal" then other = other * .5 end
    if row.along then b:go(other, gap) else b:go(gap, other) end
    if abs((row.along and p.y or p.x) - gap) > 1 or row.to < 4 then return end
  end
  if v.shove then return brawl(b) end
  if not row then b:go(p.x * .5, p.y * .5) end
end

-- ---- up a tower ------------------------------------------------------------------------------------------------------------------
function E.tide(b)
  local p, v, m = b.p, b.v, b.m
  b.next = b.t + 90
  local level = floor((p.z + .6) / 3) * 3
  if m.path then
    local q = m.path[1]
    if dist(p, q) < (#m.path > 1 and 1.3 or .7) then table.remove(m.path, 1); q = m.path[1] end
    if q and b.t < m.till and p.z < m.path.z + 2.7 then return b:go(q.x, q.y) end
    m.path = nil
  end
  local ramp
  for _, q in ipairs(v.list) do if q.kind == "ramp" and v:solid(q) and q.z > level and q.z < level + 3 then ramp = q end end
  if not ramp then return brawl(b, nil, true) end
  local yaw = rad(ramp.yaw or 0)
  local ux, uy = -sin(yaw), cos(yaw)
  m.path = {{x = ramp.x - ux * 4.6, y = ramp.y - uy * 4.6}, {x = ramp.x, y = ramp.y}, {x = ramp.x + ux * 4.8, y = ramp.y + uy * 4.8}}
  m.till, m.path.z = b.t + 9000, level
  local side, along = (p.x - ramp.x) * uy - (p.y - ramp.y) * ux, (p.x - ramp.x) * ux + (p.y - ramp.y) * uy
  if along > -4 and abs(side) < 12 then
    local s = side >= 0 and 1 or -1
    if ramp.x * uy * s - ramp.y * ux * s + 4 > 9 then s = -s end
    table.insert(m.path, 1, {x = ramp.x - ux * 4.6 + uy * 3 * s, y = ramp.y - uy * 4.6 - ux * 3 * s})
  end
  b:go(m.path[1].x, m.path[1].y)
end

-- ---- a floor that leans ------------------------------------------------------------------------------------------------------------
function E.tilt(b)
  local p, v = b.p, b.v
  b.next = b.t + 90
  local _, _, _, _, pitch, roll = v:pose(v.list[1])
  local steep = sqrt(pitch * pitch + roll * roll)
  local ux, uy = steep > 0 and -roll / steep or 0, steep > 0 and pitch / steep or 0   -- up
  local up = p.x * ux + p.y * uy
  if steep > 32 or steep > 28 and up < -4.5 then return b:go(clamp(p.x + ux * 5, -6.8, 6.8), clamp(p.y + uy * 5, -6.8, 6.8), {mps = 6.3}) end
  local best, e
  for _, k in pairs(v.marks) do if k.kind == "ring" then
    local d = b:dist(k)
    local w = d
    for _, o in ipairs(b:others()) do if dist(o, k) < d - .5 then w = w + 6 end end
    if steep > 14 and k.x * ux + k.y * uy < -3 then w = w + (steep - 14) * 1.2 end
    if not e or w < e then best, e = k, w end
  end end
  if best and e < 30 then b:go(best.x + (best.x - p.x) * .1, best.y + (best.y - p.y) * .1) else b:go(ux * steep * .12, uy * steep * .12) end
end

-- ---- quiz: knows most of it, not all; else goes where most are ------------------------------------------------------------------------
local answers
function E.quiz(b)
  local p, v, m = b.p, b.v, b.m
  if not answers then answers = {}; for _, q in ipairs(dofile("data/questions.lua")) do answers[q[2]] = q end end
  local board = b.r.def.board(b.r)
  if not v.goal or not board then return end
  local rows = board.rows
  if m.asked ~= v.goal then
    m.asked, m.at, m.pick = v.goal, b.t + 1700, nil
    local q = answers[v.goal]
    m.know = q and b:chance(1.02 - q[1] * .1) and q[3] or nil
  end
  if rows[1].out or rows[2].out or b.t < m.at then return end
  local want
  for _, r in ipairs(rows) do if r.name == m.know then want = r.colour end end
  if not want then
    local n, most = {}, nil
    for _, o in ipairs(b:others()) do local q = v:under(o.x, o.y, o.z); if q then n[q.colour] = (n[q.colour] or 0) + 1 end end
    for _, r in ipairs(rows) do if not most or (n[r.colour] or 0) > (n[most] or 0) then most = r.colour end end
    if v.ends and v.ends - b.t > 3600 then return b:go(p.x * .3, p.y * .3) end
    want = most
  end
  if m.pick == want then return end
  local l = {}
  for _, q in ipairs(v.list) do if q.colour == want then l[#l + 1] = q end end
  local q = b:nearest(l)
  if q then m.pick = want; b:go(q.x + clamp(p.x - q.x, -1, 1), q.y + clamp(p.y - q.y, -1, 1)) end
end

-- ---- minefield: what the signs say together, a scan where that is not enough ------------------------------------------------------------
function E.minefield(b)
  local p, v, m = b.p, b.v, b.m
  b.next = b.t + 90
  if p.home then return end
  local w = b.field
  if not w then w = {map = {}, know = {}, ready = 0}; for _, q in ipairs(v.list) do w.map[floor(q.x) * 1000 + floor(q.y)] = q end b.field = w end
  local function at(x, y) return w.map[floor(x) * 1000 + floor(y)] end
  if w.scan then
    if b.t < w.scan.t + SEE then return end
    for i = -2, 2 do for j = 1, 3 do local q = at(w.scan.x + i * 4, w.scan.y + j * 4); if q and not w.know[q] then w.know[q] = "safe" end end end
    for _, k in pairs(v.own[p.session] or {}) do local q = at(k.x, k.y); if q then w.know[q] = "mine" end end
    w.scan = nil
  end
  local here = b:under()
  if not here then return end
  if m.next and b.t < m.till and here ~= m.next and v:solid(m.next) then return end
  m.next = nil
  local function open(q) return q.colour == "base" and v:solid(q) and not w.know[q] end
  local function mine(q) return q.colour == "base" and (not v:solid(q) or w.know[q] == "mine") end
  -- Who has a sign: how many of its open neighbours can still be mines.
  local risk = {}
  for _ = 1, 2 do
    for _, o in ipairs(v:around(p.x, p.y + 4, p.z, 15)) do
      local n = o.colour == "lime" and 0 or o.colour == "amber" and 1 or o.colour == "coral" and 2.5
      if n then
        local l = {}
        for i = -1, 1 do for j = -1, 1 do local c = at(o.x + i * 4, o.y + j * 4); if c and c ~= o and c.colour == "base" then if mine(c) then n = n - 1 elseif open(c) then l[#l + 1] = c end end end end
        for _, c in ipairs(l) do
          if n <= 0 and o.colour ~= "coral" then w.know[c] = "safe"
          elseif o.colour ~= "lime" and #l <= n and n > 0 and o.colour == "amber" then w.know[c] = "mine"
          else risk[c] = max(risk[c] or 0, clamp(n / #l, .1, .95)) end
        end
      end
    end
  end
  local from, cost, todo, best, e = {[here] = here}, {[here] = 0}, {here}, nil, nil
  local i = 1
  while todo[i] do
    local a = todo[i]
    i = i + 1
    for _, d in ipairs({{0, 4}, {4, 0}, {-4, 0}, {0, -4}}) do
      local q = at(a.x + d[1], a.y + d[2])
      if q and v:solid(q) and w.know[q] ~= "mine" then
        local r = (q.colour ~= "base" or w.know[q] == "safe") and 0 or risk[q] or .33
        local c = cost[a] + .75 + r * 9
        if not cost[q] or c < cost[q] - .01 then
          cost[q], from[q] = c, a
          todo[#todo + 1] = q
          local x = c - (q.y - here.y) / 4 * 2.4
          if q.colour == "cyan" then x = x - 50 end
          if not e or x < e then best, e = q, x end
        end
      end
    end
    if i > 400 then break end
  end
  if not best then best = nil; for q, a in pairs(cost) do if q ~= here and a and (not best or cost[q] < cost[best]) then best = q end end if not best then return end end
  local first = best
  while from[first] ~= here do first = from[first] end
  local r = (first.colour ~= "base" or w.know[first] == "safe") and 0 or risk[first] or .33
  -- The scan while it shows the most: whenever it is ready and the way ahead is not known.
  local dark = 0
  for k = -1, 1 do for j = 1, 3 do local q = at(here.x + k * 4, here.y + j * 4); if q and open(q) then dark = dark + 1 end end end
  if b.t >= w.ready and (dark >= 4 or r > .1) then
    b:key()
    w.ready, w.scan = b.t + 4100, {x = here.x, y = here.y, t = b.t}
    if r > .1 then b:stop() end
    return
  end
  if r > .1 and (w.ready - b.t) / 1000 < r * 7 then return b:stop() end
  m.next, m.till = first, b.t + 1500
  b:go(first.x, first.y + (first.y > here.y and -.6 or 0))
end

-- ---- shuffle: keeps the eye on it ---------------------------------------------------------------------------------------------------
function E.shuffle(b)
  local p, v = b.p, b.v
  b.next = b.t + 90
  local w = b.watch or {}
  b.watch = w
  local lit = {}
  for _, q in ipairs(v.list) do if q.colour == "lime" then lit[#lit + 1] = q end end
  if #lit > 0 then w.lit, w.go = lit, nil; if b:every("mid", 700) and not (v.banner and v.banner.tone == "good" and v.banner.title == b.r:say("there")) then b:go(0, 0) end return end
  local call = v.banner and v.banner.tone == "bad" and v.banner or nil
  if not w.lit or not call or b:seen("now", call, SEE) ~= call then return end
  local best, d
  for _, q in ipairs(w.lit) do local x, y = v:pose(q); local e = (x - p.x) ^ 2 + (y - p.y) ^ 2; if not d or e < d then best, d = {x = x, y = y}, e end end
  b:go(best.x, best.y)
end
return E
