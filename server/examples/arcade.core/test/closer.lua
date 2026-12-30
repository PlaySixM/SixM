-- test/world.lua, nearer to the engine where it matters for how AI players play: cars and shots as server/arena_ai_body.hpp, arena_ai.hpp
-- and arena.hpp have them (tests/arena_ai_tests.cpp). A car keeps its two ends out of the walls, backs away from what is before its nose,
-- turns in a hit, flies on when it falls; a crash is told once, to the slower one, with the speed of both; light is cut by its line; a shot
-- needs a moment of aiming each time, and who runs across is harder to hit. Changes the W it is given: dofile("test/closer.lua")(W).
local floor, sqrt, abs, sin, cos, rad, deg, atan, max, min = math.floor, math.sqrt, math.abs, math.sin, math.cos, math.rad, math.deg, math.atan, math.max, math.min
local BODY = {block = {1, 1}, pillar = {.5, .5}, wall = {2, .25}}
local function clamp(v, lo, hi) return v < lo and lo or v > hi and hi or v end
local function turned(d) return (d + 540) % 360 - 180 end
local function key(x, y) return floor(x / 4) * 4096 + floor(y / 4) end

return function(W)
  local step_bot = W.step_bot
  -- Out of whatever a point of the car, `room` round, stands in; true when it was in something.
  local function out(w, a, e, z, room)
    local any
    for _ = 1, 2 do
      local hit
      w:in_way(a, e.x, e.y, z, 0)   -- files the pieces
      for _, p in ipairs(a.solids[key(e.x, e.y)] or {}) do
        if p.z > z + .6 and w:solid(p) then
          local h, c, s, dx, dy = BODY[p.kind], cos(rad(p.yaw or 0)), sin(rad(p.yaw or 0)), e.x - p.x, e.y - p.y
          local lx, ly = dx * c + dy * s, -dx * s + dy * c
          local ox, oy = h[1] + room - abs(lx), h[2] + room - abs(ly)
          if ox > 0 and oy > 0 then
            if ox < oy then lx, ly = lx < 0 and -ox or ox, 0 else lx, ly = 0, ly < 0 and -oy or oy end
            local gx, gy = lx * c - ly * s, lx * s + ly * c
            local n = sqrt(gx * gx + gy * gy)
            if n > 1e-4 then
              e.x, e.y = e.x + gx, e.y + gy
              local into = (e.vx * gx + e.vy * gy) / n
              if into < 0 then e.vx, e.vy = e.vx - gx / n * into, e.vy - gy / n * into end
              hit, any = true, true
            end
          end
        end
      end
      if not hit then break end
    end
    return any
  end
  local function drive(w, a, b, dt)
    local o = b.order or {}
    local h = rad(b.heading or 0)
    local nx, ny = sin(h), cos(h)
    local along, across = b.vx * nx + b.vy * ny, b.vx * ny - b.vy * nx
    local go, mps = o.go, o.mps or 5
    local ram = w.bots[o.ram or ""]
    if ram and ram.arena == b.arena and ram.x and not ram.spectating and not ram.dead then
      local k = min(.6, sqrt((ram.x - b.x) ^ 2 + (ram.y - b.y) ^ 2) / 25)
      go, mps = {x = ram.x + (ram.vx or 0) * k, y = ram.y + (ram.vy or 0) * k}, max(mps, 16)
    end
    mps = mps * (b.factor or 1)
    local want, turn, off = 0, 0, 0
    if go then
      local dx, dy = go.x - b.x, go.y - b.y
      local n = sqrt(dx * dx + dy * dy)
      off = turned(deg(atan(dx, dy)) - b.heading)
      local gone = n > .5 and off or 0
      local most = min(mps, 34) * (1 + .35 * (o.boost or 0))
      local behind = abs(gone) > 110 and n < 9
      if n > 1 then
        want = behind and -min(5, most) or min(most, max(4, most * (1 - min(.75, abs(gone) / 120))))
        turn = behind and (gone > 0 and -1 or 1) or clamp(gone / 25, -1, 1)
      end
    end
    if o.bold then b.backing = nil
    elseif want > 0 or along > 1 or b.backing then
      local dir, stop = along < -.5 and -1 or 1, along * along / (2 * 14 * .8) + 2.6
      local function room(way, most, walls)   -- metres of ground that way
        local z, at = b.z, 1
        while at <= most do
          local x, y = b.x + nx * at * way, b.y + ny * at * way
          local g = w:ground(a, x, y, z - 1.2, z + .8)
          if not g or walls and w:in_way(a, x, y, g, .3) then return at - 1 end
          z, at = g, at + 1
        end
        return most
      end
      local ground = room(dir, stop)
      if ground < stop and ground > 3 then want = min(want, sqrt(2 * 14 * .6 * (ground - 2.6)))
      elseif ground < stop then
        if dir > 0 and go and abs(along) < 1.5 then b.backing = true end
        want = min(want, 0)
      end
      if want > 0 and abs(along) < 1.5 and abs(off) > 25 and room(1, 3, true) < 3 then b.backing = true end   -- its nose at a wall
      if b.backing then
        b.backing = go and room(-1, 4, true) > 3 and (room(1, 9, true) < 9 and abs(off) > 25 or room(1, 4) < 4) or nil
        if b.backing then want, turn = -4, off > 0 and -1 or 1 end
      end
    end
    local rate = 9 * (1 + (o.boost or 0))
    local change = (want > along and (along < -.5 and 14 or rate) or along > .5 and 14 or rate) * dt
    along = along + clamp(want - along, -change, change)
    across = across - clamp(across, -13 * dt, 13 * dt)
    local v = abs(along)
    b.heading = (b.heading + turn * min(115, v > .1 and min(v / 5, 11 / v) * 57.3 or 0) * (along < 0 and -1 or 1) * dt) % 360
    h = rad(b.heading)
    nx, ny = sin(h), cos(h)
    b.vx, b.vy = nx * along + ny * across, ny * along - nx * across
  end
  local function others(w, a, b)
    for _, o in ipairs(w.order) do
      if o ~= b and o.car and a.players[o.session] == o and not o.spectating and not o.dead and abs(o.z - b.z) < 1.8 then
        local dx, dy = b.x - o.x, b.y - o.y
        local n = sqrt(dx * dx + dy * dy)
        if n < 3.3 and n > .01 then
          local wx, wy = dx / n, dy / n
          local into = (b.vx - (o.vx or 0)) * wx + (b.vy - (o.vy or 0)) * wy
          b.x, b.y = b.x + wx * (3.3 - n) * .5, b.y + wy * (3.3 - n) * .5
          if into < 0 then
            b.vx, b.vy = b.vx - wx * into * .75, b.vy - wy * into * .75
            local h = rad(b.heading)
            b.heading = (b.heading + clamp(into * (wx * cos(h) - wy * sin(h)) * 2, -14, 14)) % 360
          end
        end
      end
    end
  end
  function W:step_bot(a, b, ms)
    if not b.car or b.dead or b.spectating or not b.heavy and not (b.solid or b.ai) then b.vz, b.ways = nil, nil; return step_bot(self, a, b, ms) end
    local t, dt = self:now(), ms / 1000
    b.when, b.heavy = nil, true
    if b.frozen and (b.frozen == -1 or t < b.frozen) then
      b.speed, b.vx, b.vy, b.backing, b.vz, b.throw = 0, 0, 0, nil, nil, nil
      local g, p = self:ground(a, b.x, b.y, b.z - .7, b.z + .7)
      if g then self:stand(a, b, p) end
      b.ways = {}
      return
    end
    b.frozen, b.vx, b.vy, b.heading = nil, b.vx or 0, b.vy or 0, b.heading or 0
    if b.throw then
      b.vx, b.vy = b.vx + b.throw.x, b.vy + b.throw.y
      if (b.throw.z or 0) > .5 then b.vz = b.throw.z end
      b.throw = nil
    end
    if not b.vz and not self:ground(a, b.x, b.y, b.z - .5, b.z + .8) then b.vz = 0 end
    if b.vz then b.vz = b.vz - 9.8 * dt
    else
      if not b.ai then b.order = {go = b.tx and {x = b.tx, y = b.ty}, mps = (b.want or 15) * (b.pace or 1)} end
      drive(self, a, b, dt)
    end
    others(self, a, b)
    local parts = clamp(floor(sqrt(b.vx * b.vx + b.vy * b.vy) * dt / .4) + 1, 1, 8)
    for _ = 1, parts do
      local was = b.z
      b.x, b.y = b.x + b.vx * dt / parts, b.y + b.vy * dt / parts
      if b.vz then b.z = b.z + b.vz * dt / parts end
      for at = 1.5, -1.5, -3 do   -- its two ends
        local h = rad(b.heading)
        local e = {x = b.x + sin(h) * at, y = b.y + cos(h) * at, vx = b.vx, vy = b.vy}
        local x, y = e.x, e.y
        if out(self, a, e, b.z, 1) then b.walls = (b.walls or 0) + 1; b.x, b.y, b.vx, b.vy = b.x + e.x - x, b.y + e.y - y, e.vx, e.vy end
      end
      if b.wall and not b.ai then b.x, b.y = clamp(b.x, -b.wall, b.wall), clamp(b.y, -b.wall, b.wall) end
      if not b.vz then
        local g, p = self:ground(a, b.x, b.y, b.z - .5, b.z + .8)
        if g then b.z = g; self:stand(a, b, p) else b.vz, b.piece = 0, nil end
      elseif b.vz <= 0 then
        local g, p = self:ground(a, b.x, b.y, b.z - .02, was + .5)
        if g then b.z, b.vz = g, nil; self:stand(a, b, p) end
      end
    end
    b.speed = sqrt(b.vx * b.vx + b.vy * b.vy)
    b.fall = b.vz and b.z < -1 and 1 or nil   -- for the bots that stand in for people
    b.ways = b.ways or {}
    b.ways[#b.ways + 1] = {t, b.vx, b.vy}
    while b.ways[1] and t - b.ways[1][1] > 500 do table.remove(b.ways, 1) end
    if b.z < a.kill and not b.fell then b.fell = true; self:tell(b, "fell", {session = b.session}, b.ping + 50) end
  end
  local n_push = W.n_push
  function W:n_push(q) local r = n_push(self, q); local b = self.bots[q.session]; b.throw.z = q.by.z; return r end
  local n_place = W.n_place
  function W:n_place(q) local r = n_place(self, q); local b = self.bots[q.session]; b.vz, b.backing, b.ways, b.nose = nil, nil, nil, nil; return r end
  local n_car = W.n_car
  function W:n_car(q) local r = n_car(self, q); local b = self.bots[q.session]; b.vz, b.backing, b.ways, b.nose = nil, nil, nil, nil; return r end
  function W:bodies() end

  -- ---- crashes: the boxes of two cars touch, both speeds towards each other of the last half second, told to the slower one ----------
  local function touch(p, q)
    local dx, dy = q.x - p.x, q.y - p.y
    for _, e in ipairs({p, q}) do
      local h = rad(e.heading or 0)
      for k = 0, 1 do
        local ax, ay = sin(h + k * math.pi / 2), cos(h + k * math.pi / 2)
        local reach = 0
        for _, f in ipairs({p, q}) do
          local g = rad(f.heading or 0)
          reach = reach + abs(sin(g) * ax + cos(g) * ay) * 2.6 + abs(cos(g) * ax - sin(g) * ay) * 1.25
        end
        if abs(dx * ax + dy * ay) > reach then return false end
      end
    end
    return true
  end
  local function approach(b, dx, dy)
    local best, n = 0, max(.01, sqrt(dx * dx + dy * dy))
    for _, v in ipairs(b.ways or {}) do best = max(best, (v[2] * dx + v[3] * dy) / n) end
    return best
  end
  local ARMS = {{"melee", 950, 1, 0, 2.1}, {"sniper", 1700, 1, 0, 150}, {"tacrifle", 1000, 1, 0, 130}, {"shotgun", 1000, 1, 0, 28}, {"smg", 130, 6, 750, 55}, {"rifle", 150, 5, 750, 95}, {"revolver", 700, 1, 0, 60}, {"fiftycal", 700, 1, 0, 60}, {"", 420, 1, 0, 60}}
  local function arm_of(name) for _, m in ipairs(ARMS) do if name:find(m[1], 1, true) then return m end end end
  function W:fight(a)
    local t, mode = self:now(), a.rules.damage
    for _, b in ipairs(self.order) do
      b.aims = nil
      if a.players[b.session] == b and not b.dead and not b.spectating and not b.car and b.weapons and #b.weapons > 0 and mode ~= "none" then
        local arm = arm_of(b.weapons[1].name)
        local melee, o, d = arm[1] == "melee", nil, nil
        for _, q in ipairs(self.order) do
          if q ~= b and (not b.ai or b.order and q.session == b.order.shoot) and a.players[q.session] == q and not q.dead and not q.spectating and not (mode == "teams" and q.team == b.team) and abs(q.z - b.z) < 3 then
            local e = sqrt((q.x - b.x) ^ 2 + (q.y - b.y) ^ 2)
            if (not d or e < d) and (b.ai or not self:hidden(a, b, q)) then o, d = q, e end
          end
        end
        if o ~= b.target then b.target, b.saw = o, nil end
        if not o or d > arm[5] * 1.2 or self:hidden(a, b, o) then b.saw = nil
        else
          local free = not (b.frozen and (b.frozen == -1 or t < b.frozen))
          local aim = b.ai and (b.order.aim or .5) or max(.05, .02 + .33 * b.skill)   -- a person aims like an AI player of that skill
          if melee then
            if free and d <= arm[5] and t >= (b.shoot_at or 0) then
              b.shoot_at = t + arm[2]
              if self:rnd() < .45 + .45 * aim then self:strike(b, o, true) end
            end
          elseif free then
            b.aims = true
            if not b.saw then b.saw, b.left = t, arm[3]; b.shoot_at = max(b.shoot_at or 0, t + 350 + self:rnd() * 250) end
            if t >= b.shoot_at and d <= arm[5] and not o.frozen then
              b.left = b.left - 1
              b.shoot_at = t + (b.left > 0 and arm[2] or arm[3] > 1 and arm[4] or arm[2]) + self:rnd() * 80
              if b.left <= 0 then b.left = arm[3] end
              local at20 = .1 + .5 * aim
              local side = d > 1 and abs((o.vx or 0) * (o.y - b.y) - (o.vy or 0) * (o.x - b.x)) / d or 0
              if self:rnd() < min(.8, d > 20 and at20 * 20 / d or at20 * (1.35 - .35 * d / 20)) * (1 - min(.35, side * .05)) then self:strike(b, o) end
            end
          end
        end
      end
    end
    for i, b in ipairs(self.order) do
      if b.car and a.players[b.session] == b and not b.spectating then
        for k = i + 1, #self.order do
          local o = self.order[k]
          if o.car and a.players[o.session] == o and not o.spectating and abs(o.z - b.z) < 2 and abs(o.x - b.x) < 6 and abs(o.y - b.y) < 6 and touch(b, o) then
            local pair = b.serial < o.serial and b.serial * 100000 + o.serial or o.serial * 100000 + b.serial
            local dx, dy = o.x - b.x, o.y - b.y
            local vb, vo = approach(b, dx, dy), approach(o, -dx, -dy)
            a.touched = a.touched or {}
            if vb + vo >= 3 and t - (a.touched[pair] or -9999) > 800 then
              a.touched[pair] = t
              local hurt, by = o, b
              if vo > vb then hurt, by = b, o end
              self.crashes = (self.crashes or 0) + 1
              self:tell(hurt, "car_hit", {session = hurt.session, by = by.session, speed = vb + vo})
            end
          end
        end
      end
    end
  end
  function W:strike(b, o, melee)
    o.hp = o.hp - (melee and W.BLADE or W.GUN)
    b.struck = (b.struck or 0) + 1
    self:tell(o, "hit", {session = o.session, by = b.session, damage = melee and 70 or 45})
    if o.hp <= 0 then o.dead, o.speed = true, 0; self:tell(o, "died", {session = o.session, killer = b.session, weapon = b.weapons[1].name, cause = "shot"}) end
  end

  -- ---- light: a line through the places of the car, one every metre and a half; cut when the way of a nose crosses it -----------------
  function W:trails(a)
    local t, by = self:now(), {}
    for _, b in ipairs(self.order) do
      local l = b.trail
      if a.players[b.session] == b and l and not b.dead and not b.spectating then
        local last = l.posts[#l.posts]
        local d = last and sqrt((last.x - b.x) ^ 2 + (last.y - b.y) ^ 2) or 99
        if d >= 1.5 then l.posts[#l.posts + 1] = {x = b.x, y = b.y, z = b.z, at = t, n = #l.posts + 1, of = b, d = (last and last.d + d or 0)} end
        while l.posts[#l.posts].d - l.posts[l.first].d > l.length do l.first = l.first + 1 end
        for i = l.first, #l.posts do local q = l.posts[i]; local k = key(q.x, q.y); by[k] = by[k] or {}; table.insert(by[k], q) end
      end
    end
    a.posts = by
    for _, b in ipairs(self.order) do
      if a.players[b.session] == b and b.car and not b.dead and not b.spectating then
        local h = rad(b.heading or 0)
        local x, y, was = b.x + sin(h) * 1.5, b.y + cos(h) * 1.5, b.nose
        b.nose = {x, y}
        if was and not b.frozen and t - (b.cut_at or -9999) > 1500 and (x - was[1]) ^ 2 + (y - was[2]) ^ 2 < 25 ^ 2 then
          for _, o in ipairs(self.order) do
            local l = o.trail
            if l and a.players[o.session] == o and not o.spectating and b.cut_at ~= t then
              for i = #l.posts, l.first + 1, -1 do
                local p, q = l.posts[i], l.posts[i - 1]
                local new = o == b and l.posts[#l.posts].d - q.d < 12 or o ~= b and t - p.at < 300
                if not new and abs(p.x - x) < 6 and abs(p.y - y) < 6 then
                  local rx, ry, sx, sy, qx, qy = x - was[1], y - was[2], q.x - p.x, q.y - p.y, p.x - was[1], p.y - was[2]
                  local k = rx * sy - ry * sx
                  if abs(k) > 1e-6 then
                    local u, v = (qx * sy - qy * sx) / k, (qx * ry - qy * rx) / k
                    if u >= 0 and u <= 1 and v >= 0 and v <= 1 and abs(p.z - b.z) < 2.2 then
                      b.cut_at = t
                      self:tell(b, "cut", {session = b.session, by = o.session})
                      break
                    end
                  end
                end
              end
            end
          end
        end
      end
    end
  end
  return W
end
