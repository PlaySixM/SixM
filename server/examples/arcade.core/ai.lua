-- AI players: what they know of a round, and how they think. The engine moves their bodies (msix.arena.ai_do); here is only the head.
-- A head knows what a person could know: the pieces and marks the match has shown, the words on the screen, where the others are.
-- Everything is noticed a moment later than it happens. How each game is played: heads.lua. docs/developers/ARCADE.md, "AI players".
local K = require("kit")
local A = {heads = {}}
local now = msix.time.now_ms
local floor, sqrt, abs, max, min, sin, cos, rad = math.floor, math.sqrt, math.abs, math.max, math.min, math.sin, math.cos, math.rad
local SIZE = {tile = {4, 4}, slab = {8, 8}, floor = {16, 16}, wall = {4, .5}, beam = {12, .8}, pillar = {1, 1}, block = {2, 2}, ramp = {4, 8}, glass = {2, 2}}
A.SIZE = SIZE

-- ---- the view: a light picture of the stage, kept by what the match itself does --------------------------------------------
local View = {}
View.__index = View
local function key(x, y) return floor(x / 4) * 4096 + floor(y / 4) end
function A.view(stage, t)
  local v = setmetatable({at = {}, list = {}, moving = {}, cells = {}, cover = {}, marks = {}, own = {}, due = {}, trails = {}, brains = {}, half = 0, turn = 0}, View)
  v.shown = stage.shown or {}
  for i, p in ipairs(stage.pieces) do
    local q = {id = p.id, kind = p.kind, x = p.x, y = p.y, z = p.z, yaw = p.yaw or 0, pitch = p.pitch or 0, roll = p.roll or 0, colour = p.colour or "base", state = "normal", since = t}
    v.list[i], v.at[q.id] = q, q
    if q.kind == "slab" or q.kind == "floor" then v.half = max(v.half, abs(q.x) + SIZE[q.kind][1] / 2) end
    if p.motion then v:move({q.id}, p.motion, t) elseif q.kind ~= "wall" and q.kind ~= "block" then v:file(q) end
    if (q.kind == "wall" or q.kind == "block" or q.kind == "pillar") and not p.motion then v.cover[#v.cover + 1] = q end
  end
  return v
end
function View:file(q)
  local s = SIZE[q.kind]
  local c, n = abs(cos(rad(q.yaw))), abs(sin(rad(q.yaw)))
  local hx, hy = (s[1] * c + s[2] * n) / 2, (s[1] * n + s[2] * c) / 2
  for ix = floor((q.x - hx) / 4), floor((q.x + hx - .01) / 4) do for iy = floor((q.y - hy) / 4), floor((q.y + hy - .01) / 4) do
    local k = ix * 4096 + iy
    local l = self.cells[k]
    if l then l[#l + 1] = q else self.cells[k] = {q} end
  end end
end
-- A change that comes later is not known before: it waits here until its time.
local function later(v, ids, what, value, at, t)
  for _, id in ipairs(ids) do
    local q = v.at[id]
    if q then
      if (q.waits or 0) > 0 then
        for i = #v.due, 1, -1 do local e = v.due[i]; if e.q == q and e.what == what and e.at >= at then table.remove(v.due, i); q.waits = q.waits - 1 end end
      end
      if at <= t then q[what] = value; if what == "state" then q.since = at end
      else v.due[#v.due + 1], q.waits = {q = q, what = what, value = value, at = at}, (q.waits or 0) + 1 end
    end
  end
end
function View:set(ids, state, at, t) later(self, ids, "state", state, at, t) end
function View:paint(ids, colour, at, t) later(self, ids, "colour", colour, at, t) end
function View:advance(t)
  local due
  for i = #self.due, 1, -1 do
    local e = self.due[i]
    if e.at <= t then due = due or {}; due[#due + 1] = e; self.due[i] = self.due[#self.due]; self.due[#self.due] = nil end
  end
  if not due then return end
  table.sort(due, function(a, b) return a.at < b.at end)
  for _, e in ipairs(due) do e.q[e.what] = e.value; e.q.waits = e.q.waits - 1; if e.what == "state" then e.q.since = e.at end end
end
local SOLID = {normal = true, warn = true, crack = true}
function View:solid(q) return SOLID[q.state] end
-- Motions, as shared/arena.hpp has them; a new one starts from where the piece is then.
local function after_motion(q, m, t)
  local x, y, z, yaw, pitch, roll = q.x, q.y, q.z, q.yaw, q.pitch, q.roll
  local g = t - m.at
  if m.type == "tilt" then
    local k = K.clamp(g / max(1, m.period_ms), 0, 1)
    k = k * k * (3 - 2 * k)
    return x, y, z, yaw, pitch + (m.by.x - pitch) * k, roll + (m.by.y - roll) * k
  end
  if g <= 0 or m.type == "none" then return x, y, z, yaw, pitch, roll end
  if m.type == "spin" then
    local a = g / 1000 * m.rate
    if m.pivot then
      local c, s, dx, dy = cos(rad(a)), sin(rad(a)), x - m.pivot.x, y - m.pivot.y
      x, y = m.pivot.x + dx * c - dy * s, m.pivot.y + dx * s + dy * c
    end
    return x, y, z, yaw + a, pitch, roll
  end
  local k
  if m.type == "slide" then k = .5 - .5 * cos(2 * math.pi * (g % m.period_ms) / m.period_ms)
  else k = min(1, g / max(1, m.period_ms)); k = k * k * (3 - 2 * k) end
  return x + (m.by.x or 0) * k, y + (m.by.y or 0) * k, z + (m.by.z or 0) * k, yaw, pitch, roll
end
function View:pose(q, t)
  local ms = q.motions
  if not ms then return q.x, q.y, q.z, q.yaw, q.pitch, q.roll end
  while ms[2] and now() >= ms[2].at do
    q.x, q.y, q.z, q.yaw, q.pitch, q.roll = after_motion(q, ms[1], ms[2].at)
    table.remove(ms, 1)
  end
  return after_motion(q, ms[1], t or now())
end
function View:move(ids, motion, at)
  for _, id in ipairs(ids) do
    local q = self.at[id]
    if q then
      if not q.motions then
        q.motions, self.moving[#self.moving + 1] = {}, q
        for i = #self.cover, 1, -1 do if self.cover[i] == q then table.remove(self.cover, i) end end
        for _, l in pairs(self.cells) do for i = #l, 1, -1 do if l[i] == q then table.remove(l, i) end end end
      end
      for i = #q.motions, 1, -1 do if q.motions[i].at >= at then table.remove(q.motions, i) end end
      if at <= now() and q.motions[1] then
        q.x, q.y, q.z, q.yaw, q.pitch, q.roll = self:pose(q, at)
        q.motions = {}
      end
      q.motions[#q.motions + 1] = {type = motion.type, rate = motion.rate, pivot = motion.pivot, by = motion.by, period_ms = motion.period_ms, at = at}
    end
  end
end
function View:mark(list, to)
  local into = self.marks
  if to then self.own[to] = self.own[to] or {}; into = self.own[to] end
  for _, m in ipairs(list) do into[m.id] = m end
end
function View:unmark(ids, to)
  if not ids then if to then self.own[to] = nil else self.marks = {} end return end
  local from = to and self.own[to] or self.marks
  for _, id in ipairs(ids) do from[id] = nil end
end
-- The piece whose top is under (x, y) at about height z, solid or not (any): the highest.
function View:under(x, y, z, any)
  local best
  for _, q in ipairs(self.cells[key(x, y)] or {}) do
    if (any or SOLID[q.state]) and (not best or q.z > best.z) then
      local s, dx, dy = SIZE[q.kind], x - q.x, y - q.y
      if q.yaw ~= 0 then local c, n = cos(rad(q.yaw)), sin(rad(q.yaw)); dx, dy = dx * c + dy * n, -dx * n + dy * c end
      local slack = q.kind == "ramp" and 2.2 or .8
      if abs(dx) <= s[1] / 2 + .2 and abs(dy) <= s[2] / 2 + .2 and abs(q.z - z) < slack then best = q end
    end
  end
  if best then return best end
  for _, q in ipairs(self.moving) do
    if SOLID[q.state] and q.kind ~= "wall" and q.kind ~= "beam" then
      local px, py, pz, yaw = self:pose(q)
      local s, dx, dy = SIZE[q.kind], x - px, y - py
      if yaw ~= 0 then local c, n = cos(rad(yaw)), sin(rad(yaw)); dx, dy = dx * c + dy * n, -dx * n + dy * c end
      if abs(dx) <= s[1] / 2 + .2 and abs(dy) <= s[2] / 2 + .2 and (q.kind == "floor" or abs(pz - z) < .8) then return q end
    end
  end
end
-- The pieces to stand on within `reach` metres and near this height.
function View:around(x, y, z, reach)
  local out, seen = {}, {}
  for ix = floor((x - reach) / 4), floor((x + reach) / 4) do for iy = floor((y - reach) / 4), floor((y + reach) / 4) do
    for _, q in ipairs(self.cells[ix * 4096 + iy] or {}) do
      if not seen[q] and abs(q.z - z) < 1.2 and SOLID[q.state] then seen[q] = true; out[#out + 1] = q end
    end
  end end
  return out
end
-- Does something stand between two places at eye height?
local THICK = {block = 1.1, pillar = .55}
function View:between(a, b)
  local dx, dy = b.x - a.x, b.y - a.y
  local d2 = dx * dx + dy * dy
  if d2 < 1 then return false end
  local x0, x1, y0, y1 = min(a.x, b.x) - 2, max(a.x, b.x) + 2, min(a.y, b.y) - 2, max(a.y, b.y) + 2
  for _, q in ipairs(self.cover) do
    if q.x > x0 and q.x < x1 and q.y > y0 and q.y < y1 and q.z > (a.z or 0) + 1.3 and SOLID[q.state] then
      if q.kind == "wall" then
        local c, s = cos(rad(q.yaw)) * 2, sin(rad(q.yaw)) * 2
        local ax, ay, k = q.x - c - a.x, q.y - s - a.y, (dx * s - dy * c) * 2
        if abs(k) > 1e-6 then
          local u, w = (ax * s - ay * c) * 2 / k, (ax * dy - ay * dx) / k
          if u > 0 and u < 1 and w > 0 and w < 1 then return true end
        end
      else
        local k = ((q.x - a.x) * dx + (q.y - a.y) * dy) / d2
        if k > 0 and k < 1 and (a.x + dx * k - q.x) ^ 2 + (a.y + dy * k - q.y) ^ 2 < THICK[q.kind] ^ 2 then return true end
      end
    end
  end
  return false
end
-- Can one run straight there? Gaps up to `jump` metres count as ground.
function View:way(x0, y0, x1, y1, z, jump)
  local dx, dy = x1 - x0, y1 - y0
  local d = sqrt(dx * dx + dy * dy)
  local gap = 0
  for i = 1, floor(d / .8) do
    local k = i * .8 / d
    if self:under(x0 + dx * k, y0 + dy * k, z) then gap = 0 else gap = gap + .8; if gap > (jump or 3.2) then return false end end
  end
  return true
end
function View:blocked(x, y, z, r)   -- something to walk into
  for _, q in ipairs(self.cover) do
    if abs(q.x - x) < 2.2 + r and abs(q.y - y) < 2.2 + r and q.z > z + 1.05 and q.z < z + 7 and SOLID[q.state] then
      if q.kind ~= "wall" then if (q.x - x) ^ 2 + (q.y - y) ^ 2 < (1.2 + r) ^ 2 then return true end
      else
        local c, s, dx, dy = cos(rad(q.yaw)), sin(rad(q.yaw)), x - q.x, y - q.y
        if abs(dx * c + dy * s) < 2 + r and abs(-dx * s + dy * c) < .25 + r then return true end
      end
    end
  end
  return false
end

-- ---- one head -------------------------------------------------------------------------------------------------------------
local Brain = {}
Brain.__index = Brain
-- What stays the same for a whole match: how good, and what kind of player.
local function character(m, p)
  local rng = K.rng(m.seed + p.pid * -7717)
  local s = K.clamp(p.skill or .5, 0, 1)
  return {skill = s, rng = rng, bold = rng:float(), pushy = rng:float(), side = rng:chance(.5) and 1 or -1, run = K.clamp(5.35 + .55 * s + rng:float(-.22, .22), 5.1, 6.2)}
end
function Brain:rand(a, b) return self.c.rng:float(a, b) end
function Brain:chance(p) return self.c.rng:float() < p end
function Brain:pick(list) return list[self.c.rng:int(1, #list)] end
-- How good it is in this round. Nobody has the same day twice; where hardly anything but skill decides, the best one would win every
-- time otherwise, and nobody in the middle ever.
A.days = {sixty = .35, pickup = .35, swap = .3, minefield = .3, shuffle = .25}
function A.today(c, id)
  local by = A.days[id]
  return by and K.clamp(c.skill + c.rng:float(-by, by), 0, 1) or c.skill
end
function Brain:react() return K.clamp(K.lerp(.9, .35, self.skill) * self:rand(.85, 1.2), .35, .9) * 1000 end
-- True at most once in about `ms`, never at the same moment as somebody else.
function Brain:every(name, ms)
  local m = self.m
  if (m[name] or 0) > self.t then return false end
  m[name] = self.t + ms * self:rand(.8, 1.25)
  return true
end
-- What this head knows of `value`: a change is noticed after its reaction time. ms: another time than the usual.
function Brain:seen(name, value, ms)
  local e = self.eyes[name]
  if not e then e = {at = self.t}; self.eyes[name] = e end
  if value ~= e.next then e.next, e.at = value, self.t + (ms or self:react()) end
  if self.t >= e.at then e.value = e.next end
  return e.value
end
function Brain:under() return self.p.x and self.v:under(self.p.x, self.p.y, self.p.z) end
function Brain:dist(o) return sqrt((self.p.x - o.x) ^ 2 + (self.p.y - o.y) ^ 2) end
-- The others who are in, with a known place; keep(o) chooses.
function Brain:others(keep)
  local l = {}
  for _, o in ipairs(self.r.players) do if o ~= self.p and o.alive and o.here and not o.down and o.x and (not keep or keep(o)) then l[#l + 1] = o end end
  return l
end
function Brain:foes() local mine = self.p.team; return self:others(mine and function(o) return o.team ~= mine end) end
function Brain:nearest(list)
  local best, d
  for _, o in ipairs(list) do local e = self:dist(o); if not d or e < d then best, d = o, e end end
  return best, d
end
function Brain:sees(o) return not self.v:between(self.p, o) end
-- Whom to go for. Two may be after the same one for a moment; then the one who came later finds somebody else.
function Brain:hunt(list, cost)
  local best, v
  self.tired = self.tired or {}
  for _, o in ipairs(list) do
    local e, crowd = cost and cost(o) or self:dist(o), 0
    for _, x in ipairs(self.v.brains) do if x ~= self and x.prey == o and x.p.alive then crowd = crowd + 1 end end
    e = e + crowd * 9 - (o == self.prey and 3 or 0) + (self.t < (self.tired[o] or 0) and 60 or 0)
    if not v or e < v then best, v = o, e end
  end
  if best ~= self.prey then self.prey, self.prey_at = best, self.t end
  if best and #list > 1 and self.t - self.prey_at > 2500 then
    for _, x in ipairs(self.v.brains) do
      if x ~= self and x.prey == best and x.p.alive and (x.prey_at < self.prey_at or x.prey_at == self.prey_at and x.p.pid > self.p.pid) then self.tired[best] = self.t + 5000 end
    end
  end
  return best, best and self:dist(best)
end

-- Orders. What was said last goes on until something else is said; hop, shove and key are for once.
local LASTS = {"go", "mps", "bold", "face", "shoot", "aim", "ram", "boost"}
local function order(b)
  if not b.o then
    b.o = {session = b.p.session}
    for _, k in ipairs(LASTS) do b.o[k] = b.last[k] end
  end
  return b.o
end
function Brain:go(x, y, o)
  local q = order(self)
  q.go, q.mps, q.bold, q.ram = {x = x, y = y, z = o and o.z}, o and o.mps or self.c.run, o and o.bold or nil, nil
  self.to = q.go
end
function Brain:stop() local q = order(self); q.go, q.mps, q.bold, q.ram, q.boost, self.to = nil, nil, nil, nil, nil, nil end
function Brain:hop() order(self).hop = true end
function Brain:face(at) order(self).face = at and (at.session or {x = at.x, y = at.y}) or nil end
function Brain:shove(o) order(self).shove = o.session end
function Brain:key(name) order(self).key = name or "action" end
function Brain:shoot(o, aim) local q = order(self); q.shoot, q.aim = o and o.session or nil, o and (aim or self:aim()) or nil end
function Brain:aim() return K.clamp(.02 + .33 * self.skill, 0, 1) end
function Brain:ram(o, mps) local q = order(self); q.ram, q.go, q.mps, self.to = o.session, nil, mps, nil end
-- A place on a piece that is this player's own, not everybody's middle.
function Brain:stand(q, o)
  if self.m.on ~= q.id then
    local s = SIZE[q.kind]
    self.m.on, self.m.ox, self.m.oy = q.id, self:rand(-.2, .2) * s[1], self:rand(-.2, .2) * s[1]
  end
  self:go(q.x + self.m.ox, q.y + self.m.oy, o)
end
local function same(a, b)
  for _, k in ipairs(LASTS) do
    local x, y = a[k], b[k]
    if type(x) == "table" and type(y) == "table" then if (x.x - y.x) ^ 2 + (x.y - y.y) ^ 2 > .04 then return false end
    elseif k == "mps" then if abs((x or 0) - (y or 0)) > .25 then return false end
    elseif x ~= y then return false end
  end
  return not (a.hop or a.shove or a.key)
end
-- One order for all of an arena's.
local function send(m, list)
  if #list == 0 then return end
  local ok, why = pcall(msix.arena.ai_do, {arena = m.arena, orders = list})
  if not ok then msix.log.debug("arcade: ai_do: ", tostring(why)) end
end

-- ---- all of a round's heads ------------------------------------------------------------------------------------------------
function A.round(m, r)
  r.view = A.view(r.stage, now())
  for _, p in ipairs(r.players) do
    if p.ai then
      p.char = p.char or character(m, p)
      local b = setmetatable({p = p, r = r, v = r.view, c = p.char, skill = A.today(p.char, r.def.id), m = {}, eyes = {}, last = {}, t = now(), next = 0}, Brain)
      p.head = b
      r.view.brains[#r.view.brains + 1] = b
    end
  end
end
-- Where everybody goes, and the light behind the cars, from two looks at their places.
local function watch(v, r)
  if v.posed == r.posed then return end
  local t = r.posed
  for _, p in ipairs(r.players) do
    if p.x and p.seen == t then
      local e = p.trace
      local dt = e and t - e.t or 0
      if dt > 0 and dt < 1000 and (p.x - e.x) ^ 2 + (p.y - e.y) ^ 2 < (dt * .04) ^ 2 then p.vx, p.vy = (p.x - e.x) * 1000 / dt, (p.y - e.y) * 1000 / dt
      else p.vx, p.vy = 0, 0 end
      if e and e.at ~= p.placed then p.fresh = t end   -- has just come back
      p.trace = {x = p.x, y = p.y, t = t, at = p.placed}
      local l = v.trails[p]
      if l then
        if not p.alive then v.trails[p] = nil
        else
          local q = l[#l]
          local d = q and sqrt((p.x - q.x) ^ 2 + (p.y - q.y) ^ 2) or 0
          if not q or d > 40 then l[#l + 1] = {x = p.x, y = p.y, n = #l + 1, of = p}
          else for i = 1, floor(d / 2) do local k = i * 2 / d; l[#l + 1] = {x = q.x + (p.x - q.x) * k, y = q.y + (p.y - q.y) * k, n = #l + 1, of = p} end end
          while (#l - l.first) * 2 > l.length do l.first = l.first + 1 end
        end
      end
    end
  end
  if next(v.trails) then
    v.posts = {}
    for _, l in pairs(v.trails) do for i = l.first, #l do local q = l[i]; local k = key(q.x, q.y); if v.posts[k] then table.insert(v.posts[k], q) else v.posts[k] = {q} end end end
  end
  v.posed = t
end
local MOST = 3   -- heads that think in one tick: twelve take turns within 400 ms
function A.tick(m, r)
  local v, t = r.view, now()
  if not v then return end
  v:advance(t)
  r:poses()
  watch(v, r)
  local list, turn = {}, {}
  for _, b in ipairs(v.brains) do
    local p = b.p
    if p.here and p.inside and p.alive and not p.down and p.x then
      local at = (p.placed or 0) + (p.turned or 0)
      if b.at ~= at then b.at, b.m, b.o, b.last = at, {}, nil, {} end   -- was put somewhere, and the engine forgot the order: begins anew there
      if b.hop_at and t >= b.hop_at - 40 then b.hop_at = nil; b.t = t; b:hop() end
      if t >= b.next then turn[#turn + 1] = b end
      list[#list + 1] = b
    end
  end
  table.sort(turn, function(a, b) if a.next ~= b.next then return a.next < b.next end return a.p.pid > b.p.pid end)
  for i = 1, min(#turn, MOST) do
    local b = turn[i]
    b.t, b.next = t, t + b:rand(160, 260)
    A.think(b)
  end
  local out = {}
  for _, b in ipairs(list) do
    if b.o then
      if not same(b.o, b.last) then out[#out + 1], b.last = b.o, b.o end
      b.o = nil
    end
  end
  send(m, out)
end
function A.think(b)
  local def = b.r.def
  local head = not b.lost and (def.ai or A.heads[def.id]) or A.fallback
  local ok, why = pcall(head, b)
  if ok then return end
  -- A mistake in a head is no fault of the match: this one goes on with the plain one.
  if not b.lost then b.lost = true; msix.log.error("arcade: the head of " .. tostring(def.id) .. ": " .. tostring(why)) end
end
-- The round is over: they stand, and who won is glad.
function A.rest(m, r)
  if not r.view then return end
  local list = {}
  for _, b in ipairs(r.view.brains) do
    if b.p.here and b.p.inside and b.p.alive then
      list[#list + 1] = {session = b.p.session}
      if r.place and r.place[b.p] == 1 then for i = 1, 3 do r:after(500 * i + floor(b:rand(0, 200)), function() if b.p.here and b.p.inside then send(m, {{session = b.p.session, hop = true}}) end end) end end
    end
  end
  send(m, list)
end

-- ---- for a game without a head of its own ----------------------------------------------------------------------------------
-- Off a piece that is about to go, to one that stays. True while it is busy with that.
function A.save(b, reach)
  local p, v, m = b.p, b.v, b.m
  local q = b:under()
  local bad = q and q.state ~= "normal" and q.id or false
  if not m.saving and b:seen("under", bad) ~= bad then return false end
  if not bad then m.saving = nil; return false end
  if m.saving == bad and not b:every("save", 500) then return true end
  local best, e
  for _, o in ipairs(v:around(p.x, p.y, p.z, reach or 14)) do
    if o.state == "normal" and SIZE[o.kind][1] >= 4 and o.kind ~= "ramp" then
      local w = max(0, b:dist(o) - SIZE[o.kind][1] / 2) + sqrt(o.x * o.x + o.y * o.y) * .15 + b:rand(0, 3 * (1 - b.skill))
      if not e or w < e then best, e = o, w end
    end
  end
  if not best then m.saving = nil; return false end
  m.saving, m.on = bad, nil
  b:stand(best, p.in_car and {mps = 14} or nil)
  return true
end
-- Somewhere on the stage that stays, near `at` when given.
function A.somewhere(b, reach, at)
  local p, list = b.p, {}
  at = at or p
  for _, o in ipairs(b.v:around(at.x, at.y, p.z, reach or 12)) do
    if o.state == "normal" and SIZE[o.kind][1] >= 4 and o.kind ~= "ramp" and not b.v:blocked(o.x, o.y, p.z, .4) then list[#list + 1] = o end
  end
  return #list > 0 and b:pick(list) or nil
end
-- A push for whoever is near, by those who like to.
function A.scuffle(b, more)
  local p = b.p
  if not b.v.shove or p.in_car or not b:every("push", 850) then return end
  local o, d = b:nearest(b:foes())
  if o and d < 2.2 and b:chance((more or .15) + .35 * b.c.pushy + .2 * b.skill) then b:shove(o); b:face(o); return true end
  if b.last.face then b:face(nil) end
end
function A.fallback(b)
  local p = b.p
  if p.home or A.save(b) or not b:every("plan", 700) then return end
  if p.armed and A.fight then return A.fight(b) end
  local best, d
  for _, l in ipairs({b.v.own[p.session] or {}, b.v.marks}) do
    for id, q in pairs(l) do
      if not q.session and (not p.z or abs(q.z - p.z) < 2.5) then local e = b:dist(q) + id * .001; if not d or e < d then best, d = q, e end end
    end
  end
  local o, near = b:nearest(b:foes())
  if b.v.shove and o and near < 2 and not p.in_car and b:chance(.2 + .3 * b.c.pushy) then b:shove(o) end
  if best and d > 1 then return b:go(best.x, best.y, p.in_car and {mps = 12} or nil) end
  if best then return end
  local q = A.somewhere(b)
  if q then b:stand(q, p.in_car and {mps = 10} or nil) end
end

return A
