-- How AI players play each game: one function for each, called every quarter of a second or so for one of them. b is the head
-- (ai.lua): b.p the player, b.v the view of the stage, b.skill 0 to 1, b.c the character, b.m what it remembers of this life.
-- Nothing here looks at what a game keeps to itself; test/ai.lua reads this file for it.
local K = require("kit")
local A = require("ai")
local Q = require("data.questions")
local H = A.heads
local floor, sqrt, abs, max, min, sin, cos, rad, deg, atan = math.floor, math.sqrt, math.abs, math.max, math.min, math.sin, math.cos, math.rad, math.deg, math.atan
local dist = K.dist
local SIZE = A.SIZE

-- The numbers that matter, a table for each game that has some: test/duel.lua plays other ones against them.
A.num = {
  -- keep: stays on its side; doubt: stops for a look; slip, early: ms; leap: metres a jump takes one; jump: who thinks of it at skill 0;
  -- back: so far in one may still run back; cross: ms a lane stays shut to be worth the way to the other; stand: metres from the edge
  traps = {keep = .33, doubt = .5, slip = 115, early = 270, leap = 5.5, jump = .2, back = 1.6, cross = 2100, stand = 1.5,
           lo = -.6, hi = 1.9},   -- a master's trap: so far in, a runner is caught. By self-play: .67 against the first guess, a third of the falls
  -- weave: who runs along the seams at skill 0, wide: metres beside it; bolt, steal: plates worth; turn, mate: what they cost; form: a good or a bad day
  paint = {weave = .1, wide = .75, bolt = 6, steal = 1.25, turn = 1.2, mate = .12, miss = .8, guess = .5, form = .25},
  -- wait: ms somebody else may try a row first, near: metres behind one that is; think, look: ms; slip: did not see that a pane is known
  -- By play against easy ones, eight in it: among equals impatience wins, but then a good one is hardly before an easy one (.62, now .75).
  glass = {wait = 3200, near = 5.6, think = 840, look = 2700, slip = .55},
  -- side: metres to the side against metres on (on); cut: how much of a corner is cut; jump: metres one dares; doubt: stops to look
  skyline = {side = 2.9, on = 1.02, cut = .45, jump = 2.88, doubt = .5},   -- by self-play: a quarter fewer falls than the first guess
  -- ms from the change of the light on: green, slow: until they run; ride, know, slip: until they stand; greed: who runs on too long; form: a good or a bad day
  freeze = {green = 330, slow = 250, ride = 950, know = .2, slip = 330, greed = .16, form = .75},
  -- For who runs away. chase: how fast the others are taken to be; enough: metres that are safe; keep: goes on as before; far, wall,
  -- corner: what these weigh; guess: how wrong at skill 0. For who runs after somebody. ahead: s to look on; off, edge: whom to take
  hotcase = {chase = .56, enough = 16, keep = .15, far = .25, wall = .4, corner = 2, guess = 5, shield = .38, calm = 22, ahead = .55, off = .61, edge = 2.6},   -- by self-play: .58 against the first guess
  crown = {chase = .33, enough = 11, keep = .13, far = .25, wall = .6, corner = 2.6, guess = 5, ahead = 1.6, mid = .62, cut = .74},   -- by self-play: .57 against the first guess
  -- reach: a push; fear: metres to whom to run round; home: towards the ring; after: how many go for it, guard: the others so far back;
  -- peace: ms nobody pushes the same one again; wait: ms on guard for nothing
  flagrun = {chase = .9, enough = 4, keep = .15, far = .1, wall = .3, corner = 1, guess = 4, ahead = 1.4, reach = 2, fear = 9, home = 1.1, after = 2, guard = .5, peace = 4000, wait = 900},
  -- open: metres to shoot at, run: nearer than this only running helps; calm: metres nobody has to run
  outbreak = {chase = .95, enough = 9, keep = .12, far = .3, wall = .5, corner = 2, guess = 5, ahead = 1.2, open = 14, run = 3.5, calm = 17},
  -- ahead: s; beside: metres; room, free, turn, fear, corner: what the way out weighs, guess: how wrong at skill 0
  pindown = {ahead = 1.3, beside = 7, room = .5, free = .7, turn = .8, fear = 60, corner = .5, guess = 9},
}

-- ---- what several of them do ----------------------------------------------------------------------------------------------
-- The beams that sweep: a hop just before one is here. Now and then somebody misses it.
local function hops(b)
  local p, m, v = b.p, b.m, b.v
  if b.hop_at or b.t < (m.hopped or 0) then return end
  for _, q in ipairs(v.moving) do
    if q.kind == "beam" and v:solid(q) then
      local was
      for i = 0, 14 do
        local t = b.t + i * 70
        local x, y, z, yaw = v:pose(q, t)
        local k = i * .07
        local dx, dy = p.x + (b.to and (p.vx or 0) * k or 0) - x, p.y + (b.to and (p.vy or 0) * k or 0) - y
        local c, s = cos(rad(yaw)), sin(rad(yaw))
        local side, along = -dx * s + dy * c, dx * c + dy * s
        if was and side * was <= 0 and abs(side - was) < 6 and abs(along) < 6.4 and z < p.z + 1.3 and z > p.z - .5 then
          local at = t - 35
          -- Highest when it is under the feet; the jump takes .9 s.
          if b:chance(.82 + .175 * b.skill) then at = at - 450 + b:rand(-1, 1) * (70 - 45 * b.skill) else at = at - b:rand(50, 250) end
          b.hop_at, m.hopped = max(b.t, at), t + 350
          return
        end
        was = side
      end
    end
  end
end
-- Away from all of `list`, `reach` metres at a time, inside the walls and not into a corner.
local function away(b, list, half, reach)
  local p, best, e = b.p, nil, nil
  reach = reach or 6
  for k = 0, 9 do
    local an = k / 10 * 6.283 + b.c.side * .3
    local x, y = K.clamp(p.x + sin(an) * reach, -half, half), K.clamp(p.y + cos(an) * reach, -half, half)
    if not b.v:blocked(x, y, p.z, .5) then
      local w = sqrt((x - p.x) ^ 2 + (y - p.y) ^ 2) * .35 + b:rand(0, 3 * (1.1 - b.skill)) - (abs(x) + abs(y)) / half * 1.5
      if (p.vx or 0) * sin(an) + (p.vy or 0) * cos(an) > 2 then w = w + 1 end
      for _, o in ipairs(list) do w = w - 22 / max(1, sqrt((o.x - x) ^ 2 + (o.y - y) ^ 2)) end
      if not e or w > e then best, e = {x = x, y = y}, w end
    end
  end
  if best then b:go(best.x, best.y) end
end
local function wander(b, half, ms)
  if b.to and dist(b.p, b.to) > 1 and not b:every("wander", ms or 2600) then return end
  for _ = 1, 6 do
    local x, y = b:rand(-half, half), b:rand(-half, half)
    if not b.v:blocked(x, y, b.p.z, .5) and b.v:under(x, y, b.p.z) then b:go(x, y, {mps = b.c.run * .8}); return end
  end
end
-- Where somebody will be when one gets there: the better, the nearer to it.
local function ahead_of(b, o, mps)
  local k = min(1.3, b:dist(o) / (mps or 6)) * b.skill
  local x, y = o.x + (o.vx or 0) * k, o.y + (o.vy or 0) * k
  if mps and mps > 7 then return x, y end
  local d = max(.5, sqrt((x - b.p.x) ^ 2 + (y - b.p.y) ^ 2))   -- at their heels, not braking for where they were
  local on = min(1.5, sqrt((o.vx or 0) ^ 2 + (o.vy or 0) ^ 2) * .3)
  return x + (x - b.p.x) / d * on, y + (y - b.p.y) / d * on
end
local function carriers(b)   -- the marks over people: who has the case, the crown, the flag
  local list, mine = {}, nil
  for _, m in pairs(b.v.marks) do
    if m.session then
      if m.session == b.p.session then mine = m
      else for _, o in ipairs(b.r.players) do if o.session == m.session and o.alive and o.x then list[#list + 1] = o end end end
    end
  end
  table.sort(list, function(x, y) return x.pid < y.pid end)
  return list, mine
end
local function top_of(b, i) local l = b.r.def.top and b.r.def.top(b.r, b.p); return l and l[i] and l[i].value end   -- its own screen
local function staying(b)   -- how far out the floor stays for now
  local reach = 0
  for _, q in ipairs(b.v.list) do if (q.kind == "floor" or q.kind == "slab") and q.state == "normal" then reach = max(reach, abs(q.x) + SIZE[q.kind][1] / 2) end end
  return reach
end

-- ---- floors that go ---------------------------------------------------------------------------------------------------------
-- ---- floors of plates: what the heads below share ----------------------------------------------------------------------------
-- The numbers a head goes by. Found by letting heads with other numbers play against these and against test/experts.lua (test/tune.lua),
-- and kept when they were no worse on seeds the search had not seen. Beside them: how often who plays by them is before who plays by the
-- first ones, over 100 such matches; about .5 is a flat top, where other numbers do as well. Quiz and
-- shuffle were set by hand: theirs only say how much somebody knows or sees, and a search would make everybody know everything.
local N = {
  trapdoor = {look = 13, corner = .25, under = .8, crowd = 4, noise = 8, early = 500, nerves = 900, late = 500},   -- .60; late: how much too late who is no good leaves
  callout = {scout = 1, reach = 4, rand = 1.2, wrong = .06, last = 2700, push = 1.3, spread = 1.3, apart = 1.5, alone = 8},   -- .70, nearly all of it by `alone`
  ringout = {think = 130, slow = 330, mid = 1.38, danger = 1.06, gain = .8, fade = .5, near = .1, shy = .7, weak = 1, noise = 8, push = 6, idle = .3, eyes = 3.5, reach = 300, eager = .36, apart = 1},   -- .61; more `apart` wins more still, but then nobody fights
  beam = {miss = .25, jitter = 130, think = 130, slow = 330, mid = 1.6, danger = 1.4, gain = .8, fade = .28, near = .07, shy = 1, weak = 1, noise = 8, push = 6, idle = .19, eyes = 3.5, reach = 300, eager = .35},   -- .53
  gaps = {miss = .25, jitter = 130, off = 1.05, think = 130, slow = 330, mid = 1.2, danger = 1.06, gain = .8, fade = .5, near = .1, shy = .7, weak = 1, noise = 8, push = 6, idle = .3, eyes = 3.5, reach = 300, eager = .35},   -- .49
  tide = {think = 130, slow = 330, mid = 1.2, danger = 2.9, gain = .8, fade = .5, near = .1, shy = .7, weak = 1, noise = 8, push = 6, idle = .3, eyes = 3.5, reach = 300, eager = .35, apart = 2},   -- .84, by `apart`
  tilt = {steep = 45, from = 36, low = 1.2, rival = 9.9, far = 30, noise = 5, back = .12},   -- .80
  quiz = {know = .2, more = .52, most = .16, level = .1},
  minefield = {risk = 9, ahead = 3.6, wait = 7, scan = 4, noise = .8},   -- .53
  shuffle = {eye = .54, more = .45, tire = .055, crowd = .8},
}
A.numbers = N
local function numbers(b, id) return b.numbers and b.numbers[id] or N[id] end

-- The plates as a grid: every head asks often, and this is quicker than v:under.
local function tile_at(v, x, y, z)
  local g = v.tiles
  if not g then
    g = {x = 0, y = 0}
    for _, q in ipairs(v.list) do if q.kind == "tile" and not q.motions then g.x, g.y = q.x % 4, q.y % 4; break end end
    for _, q in ipairs(v.list) do if q.kind == "tile" and not q.motions then g[((floor(q.z + .5) * 256 + floor((q.x - g.x) / 4 + .5) + 100) << 8) + floor((q.y - g.y) / 4 + .5) + 100] = q end end
    v.tiles = g
  end
  return g[((floor(z + .5) * 256 + floor((x - g.x) / 4 + .5) + 100) << 8) + floor((y - g.y) / 4 + .5) + 100]
end
-- The middle of the ground that stays, the same for all for a moment. When nothing stays any more, what still holds is the ground.
local function middle(b)
  local v, g = b.v, b.v.mid
  if g and b.t < g.till and g.z == b.p.z then return g end
  local x, y, n, any = 0, 0, 0, false
  local list = v:around(0, 0, b.p.z, 22)
  for k = 1, 2 do
    any = k == 2
    for _, q in ipairs(list) do if q.kind == "tile" and q.z > -.2 and (any or q.state == "normal") then x, y, n = x + q.x, y + q.y, n + 1 end end
    if n > 0 then break end
  end
  g = {x = x / max(1, n), y = y / max(1, n), n = n, any = any, till = b.t + 300, z = b.p.z}
  v.mid = g
  return g
end
-- Stays, as far as this one has seen: that it blinks is noticed a moment later.
local function whole(b, q)
  if not q then return false end
  if q.state == "normal" or b.v.mid and b.v.mid.any and b.v:solid(q) then return true end
  b.c.eye = b.c.eye or K.lerp(900, 350, b.skill)
  return b.v:solid(q) and b.t - q.since < b.c.eye
end
-- Metres behind (bx, by), seen from (ax, ay), until the ground ends: 7 is far enough, a push throws one 6.
local function behind(b, ax, ay, bx, by)
  local dx, dy = bx - ax, by - ay
  local d = max(.1, sqrt(dx * dx + dy * dy))
  dx, dy = dx / d, dy / d
  for k = 1.5, 6, 1.5 do if not whole(b, tile_at(b.v, bx + dx * k, by + dy * k, b.p.z)) then return k - .5 end end
  return 7
end
-- Whoever is still in the fight: not somebody who is already falling.
local function rivals(b)
  local z, team = b.p.z, b.p.team
  return b:others(function(o) return abs(o.z - z) < 1 and (not team or o.team ~= team) and tile_at(b.v, o.x, o.y, z) ~= nil end)
end
-- Pushes whoever goes over the edge by it, and whoever could do the same to oneself. Who does not know better pushes anyhow.
local function push(b, n)
  local p, m = b.p, b.m
  if not b.v.shove or b.t < (m.pushed or 0) then return end
  local best, e
  for _, o in ipairs(rivals(b)) do
    local d = b:dist(o)
    if d < 2.05 then
      local w = behind(b, p.x, p.y, o.x, o.y) + d * .2   -- of two alike the nearer, never always the first of the list
      if not e or w < e then best, e = o, w end
    end
  end
  if b:seen("reach", best or false, n.reach * (1.15 - b.skill)) ~= best or not best then return end
  if b:chance(e <= n.push + .4 and n.eager + .6 * b.skill or n.idle * (1 - b.skill) * (.5 + b.c.pushy)) then b:shove(best); m.pushed = b.t + 820; return best end
  m.pushed = b.t + 300
end
-- When a low beam will be under somebody who runs to (gx, gy) now, looked at `steps` times 60 ms ahead.
local function meets(b, gx, gy, steps)
  local p, v, first = b.p, b.v, nil
  local dx, dy = gx - p.x, gy - p.y
  local far = sqrt(dx * dx + dy * dy)
  if far > .1 then dx, dy = dx / far, dy / far else dx, dy, far = 0, 0, 0 end
  for _, q in ipairs(v.moving) do
    if q.kind == "beam" and v:solid(q) and abs(q.z - .4 - p.z) < .9 then
      local was, k = nil, 0
      for i = 0, steps do
        if i > 0 then k = k + min(b.c.run, sqrt(16.8 * max(0, far - k))) * .06 end   -- one slows down before one is there
        local x, y, _, yaw = v:pose(q, b.t + i * 60)
        local ox, oy, c, s = p.x + dx * k - x, p.y + dy * k - y, cos(rad(yaw)), sin(rad(yaw))
        local side = oy * c - ox * s
        if was and side * was <= 0 and abs(side - was) < 6 and abs(ox * c + oy * s) < 6.6 then
          local at = b.t + i * 60 - 60 * abs(side) / max(.01, abs(side - was))
          if not first or at < first then first = at end
          break
        end
        was = side
      end
    end
  end
  return first
end
-- A hop over a low beam, highest when it is under the feet. It is looked at again until the hop. Who is less good misses more of them
-- and is less exact. Says whether one is due soon.
local function jumps(b, n)
  local p, m = b.p, b.m
  if b.t < (m.hopped or 0) or b.hop_at and b.hop_at - b.t < 90 then return true end
  b.hop_at = nil
  local at = meets(b, b.to and b.to.x or p.x, b.to and b.to.y or p.y, 14)
  if not at then return false end
  if b.t > (m.slip_till or 0) then m.slip = b:chance(1 - n.miss * (1 - b.skill) ^ 2) and b:rand(-1, 1) * n.jitter * (1 - b.skill) or 445 - b:rand(0, 200) end
  m.slip_till = at + 300
  b.hop_at = max(b.t, at - 445 + m.slip)
  b.next = min(b.next, b.t + 100)
  if b.hop_at - b.t < 200 then m.hopped = at + 250 end
  return b.hop_at - b.t < 300
end
-- The fight for the ground: nearer the middle than the others, never between somebody and the edge, and where one's own push
-- sends them over it. Skill is how much of that somebody sees.
local function brawl(b, n, hop)
  local p, v, m = b.p, b.v, b.m
  b.next = min(b.next, b.t + 95 + n.slow * (1 - b.skill))   -- a fight wants quick eyes
  if push(b, n) then m.plan = b.t + 300 end   -- a new order would call the push off before one has turned to them
  if hop then return end                      -- on the way as it is, or the hop comes at the wrong moment
  if not b:every("plan", n.think + n.slow * (1 - b.skill)) then return end
  local mid = middle(b)
  local all = rivals(b)
  local prey = b:hunt(all, function(o) return b:dist(o) - (7 - behind(b, p.x, p.y, o.x, o.y)) * n.weak * b.skill end)
  local foes = {}
  for _, o in ipairs(all) do
    local d = b:dist(o)
    if d < 8 then foes[#foes + 1] = {x = o.x + (o.vx or 0) * .25 * b.skill, y = o.y + (o.vy or 0) * .25 * b.skill, far = d, who = o, prey = o == prey} end
  end
  table.sort(foes, function(x, y) return x.far < y.far end)
  b:face(foes[1] and foes[1].far < n.eyes and b:chance(.4 + .6 * b.skill) and foes[1].who or nil)   -- squares up to who is near
  if not m.spot or b:dist(m.spot) > 1 then m.spot = {x = p.x, y = p.y, t = b.t} end
  local post = b.t - m.spot.t > 1800 + 1200 * b.c.bold   -- long on one spot: a step to somewhere, however good it is here
  local apart = n.apart and min(1, (#all - 1) / 3) * n.apart * b.skill * (1.4 - .8 * b.c.bold) or 0   -- while many are left let the others fight each other; the bold do not wait
  local ready, best, e = b.t >= (m.pushed or 0) - 200, nil, nil
  for k = 0, foes[1] and foes[1].far < 5 and 8 or 16 do   -- further only when nobody is near
    local far, an = k == 0 and 0 or k <= 8 and 1.4 or 3.2, k * .7854 + (k > 8 and .39 or 0)
    local x, y = p.x + sin(an) * far, p.y + cos(an) * far
    local q = tile_at(v, x, y, p.z)
    if q and q.z > -.2 and whole(b, q) and (k <= 8 or whole(b, tile_at(v, (x + p.x) / 2, (y + p.y) / 2, p.z))) then
      local w = sqrt((x - mid.x) ^ 2 + (y - mid.y) ^ 2) * n.mid * (.3 + .7 * b.skill) + b:rand(0, n.noise * (1.02 - b.skill))
      for i = 1, min(3, #foes) do
        local o = foes[i]
        local d = sqrt((x - o.x) ^ 2 + (y - o.y) ^ 2)
        if d < 7 then
          local near = 1 / (1 + max(0, d - 1.8) * n.fade)
          w = w + (7 - behind(b, o.x, o.y, x, y)) * n.danger * b.skill * near - (7 - behind(b, x, y, o.x, o.y)) * n.gain * (o.prey and 1 or .5) * (ready and 1 or .4) * near
          w = w + max(0, 5.5 - d) * apart
          if not ready and d < 2.7 then w = w + (2.7 - d) * n.shy * b.skill end
        end
      end
      if n.miss and b:chance(b.skill) then local at = meets(b, x, y, 6); if at then w = w + 6 end end   -- into a beam, too late for a hop
      if post and k == 0 then w = w + 4 end
      if prey then w = w + sqrt((x - prey.x) ^ 2 + (y - prey.y) ^ 2) * n.near * (.5 + b.c.bold) end
      if not e or w < e then best, e = {x = x, y = y}, w end
    end
  end
  if best then b:go(best.x, best.y); return end
  local q, d
  for _, s in ipairs(v:around(p.x, p.y, p.z, 16)) do
    if s.kind == "tile" and s.z > -.2 and whole(b, s) then local f = b:dist(s) + sqrt((s.x - mid.x) ^ 2 + (s.y - mid.y) ^ 2) * .15; if not d or f < d then q, d = s, f end end
  end
  if q then b:go(q.x + K.clamp(p.x - q.x, -1.2, 1.2), q.y + K.clamp(p.y - q.y, -1.2, 1.2)) end
end
local function beside(v, q)   -- the eight plates round one
  if not q.beside then
    q.beside = {}
    for i = -1, 1 do for j = -1, 1 do local o = (i ~= 0 or j ~= 0) and tile_at(v, q.x + i * 4, q.y + j * 4, q.z); if o then q.beside[#q.beside + 1] = o end end end
  end
  return q.beside
end
-- A plate holds for a second after the first step on it, and there are only so many: stay on it until it is about to go, and then on
-- to the side with the most plates nobody else gets to first.
function H.trapdoor(b)
  local p, v, m, n = b.p, b.v, b.m, numbers(b, "trapdoor")
  local here = tile_at(v, p.x, p.y, p.z)
  if not here or not v:solid(here) then return end
  if m.on_plate ~= here then m.on_plate, m.since, m.goal, m.slip = here, b.t, nil, b:rand(-n.nerves, n.late) * (1 - b.skill) end
  -- Everybody has learned how long they hold.
  local leave = (here.state == "crack" and here.since or m.since + 100) + K.lerp(1000, 550, (b.t - b.r.t0) / 80000) - n.early + m.slip
  if not m.goal or m.goal.state ~= "normal" then
    local others, own = b:others(function(o) return abs(o.z - p.z) < 2 and b:dist(o) < 16 end), {}
    local function worth(q)   -- a plate somebody else is nearer to is hardly one's own
      local w = own[q]
      if not w then
        local d = b:dist(q)
        w = 1
        for _, o in ipairs(others) do if (o.x - q.x) ^ 2 + (o.y - q.y) ^ 2 < d * d then w = .35; break end end
        own[q] = w
      end
      return w
    end
    local most, best, e = floor(3 + n.look * b.skill), nil, nil
    for _, q in ipairs(beside(v, here)) do
      if q.state == "normal" then
        local seen, todo, w, free = {[q] = true, [here] = true}, {q}, 0, 0
        for i, a in ipairs(todo) do
          if i > most then break end
          w = w + worth(a)
          for _, o in ipairs(beside(v, a)) do if o.state == "normal" and not seen[o] then seen[o] = true; todo[#todo + 1] = o; if i == 1 then free = free + 1 end end end
        end
        w = w - free * n.corner * b.skill + b:rand(0, n.noise * (1.02 - b.skill))
        if q.x ~= here.x and q.y ~= here.y then w = w - .6 end
        if p.z > 3 and tile_at(v, q.x, q.y, q.z - 7) then w = w + n.under * b.skill end
        for _, o in ipairs(others) do if dist(o, q) < 3 then w = w - n.crowd end end
        if not e or w > e then best, e = q, w end
      end
    end
    m.goal = best
  end
  local g = m.goal
  if not g then   -- down with this one, but not through a hole in the next floor as well
    if p.z > 3 and not tile_at(v, p.x, p.y, p.z - 7) and b:chance(b.skill) then
      for _, q in ipairs(beside(v, here)) do local o = tile_at(v, q.x, q.y, q.z - 7); if o and o.state == "normal" then return b:go(K.clamp(q.x, here.x - 1.9, here.x + 1.9), K.clamp(q.y, here.y - 1.9, here.y + 1.9)) end end
    end
    return
  end
  if b.t >= leave - 50 then
    b:go(g.x, g.y)
    b.next = b.t + 130   -- to see where to go from there
  else
    b.next = min(b.next, max(b.t + 60, leave))
    b:go(here.x + K.clamp(g.x - here.x, -1.3, 1.3), here.y + K.clamp(g.y - here.y, -1.3, 1.3))   -- waits at the side it will go to
  end
end

function H.callout(b)
  local p, v, m, n = b.p, b.v, b.m, numbers(b, "callout")
  local called = v.banner and v.banner.tone == "good" and v.banner.colour and v.banner or nil
  local heard = b:seen("call", called)
  if heard and heard == called and b.t < called.at + 5500 then
    if heard ~= m.done then
      m.done, m.on_plate = heard, nil
      local want, best, e = heard.colour, nil, nil
      if b:chance(n.wrong * (1.1 - b.skill)) then want = b:pick(K.COLOURS) end
      for _, q in ipairs(v.list) do
        if q.colour == want and v:solid(q) then
          local d = b:dist(q) + b:rand(0, 7 * (1 - b.skill))
          if v.shove and (v.ends or 0) - b.t > d / b.c.run * 1000 + 500 then   -- time enough for one the others do not run to
            for _, o in ipairs(b:others()) do if dist(o, q) < d then d = d + n.alone * b.skill end end
          end
          if not e or d < e then best, e = q, d end
        end
      end
      m.on_plate = best
      if best then m.ox, m.oy = b:rand(-.5, .5), b:rand(-.5, .5) end
    end
    local q = m.on_plate
    if not q then return end
    -- On that plate out of the others' reach, who all could push: not everybody in its middle.
    if b:dist(q) < 5 and b:every("place", 260 + 300 * (1 - b.skill)) then
      local near, e = b:others(function(o) return dist(o, q) < 4.5 end), nil
      for i = -1, 1 do for j = -1, 1 do
        local x, y = i * n.spread, j * n.spread
        local w = sqrt((q.x + x - p.x) ^ 2 + (q.y + y - p.y) ^ 2) * .3 + b:rand(0, 2.5 * (1 - b.skill))
        for _, o in ipairs(near) do w = w + max(0, 2.6 - sqrt((q.x + x - o.x) ^ 2 + (q.y + y - o.y) ^ 2)) * n.apart * b.skill end
        if not e or w < e then e, m.ox, m.oy = w, x, y end
      end end
    end
    b:go(q.x + m.ox, q.y + m.oy)
    -- Who is pushed off now does not come back in time.
    local left = (v.ends or 0) - b.t
    if v.shove and left > 0 and left < n.last and b:dist(q) < 2.8 and b.t >= (m.pushed or 0) then
      local o, d = b:nearest(b:others(function(o) return dist(o, q) < 3.2 end))
      if o and d < 2.05 and b:seen("reach", o, 400 * (1.2 - b.skill)) == o then
        m.pushed = b.t + 820
        if b:chance(n.push * (.25 + .45 * b.skill + .3 * b.c.pushy)) then b:shove(o) end
      end
    end
    return
  end
  -- Before the call: where every colour there is has a plate near by. Who sees less of it goes for the middle.
  if called and called ~= heard or not b:every("in", 420 + 500 * (1 - b.skill)) then return end
  local here = b:under()
  if not here then return end
  local best, e
  if b:chance(n.scout * b.skill) then
    local plates = {}
    for _, q in ipairs(v.list) do if q.state == "normal" and q.colour ~= "dark" then plates[#plates + 1] = q end end
    for _, q in ipairs(plates) do
      local d = b:dist(q)
      if d < 8 then
        local near = {}
        for _, o in ipairs(plates) do local f = abs(o.x - q.x) + abs(o.y - q.y); if f < (near[o.colour] or 99) then near[o.colour] = f end end
        local w = d * .3 + (abs(q.x) + abs(q.y)) * .08
        for _, f in pairs(near) do w = w + f / n.reach end
        w = w + b:rand(0, n.rand)
        if not e or w < e then best, e = q, w end
      end
    end
  end
  if best then b:go(best.x + b:rand(-1, 1), best.y + b:rand(-1, 1))
  elseif here.colour == "dark" or max(abs(p.x), abs(p.y)) > 5 then b:go(p.x * .6 + b:rand(-1, 1), p.y * .6 + b:rand(-1, 1)) end
end

function H.ringout(b) brawl(b, numbers(b, "ringout")) end

function H.beam(b)
  local p, v, n = b.p, b.v, numbers(b, "beam")
  b.next = min(b.next, b.t + 170)
  local hop = jumps(b, n)
  if v.shove then return brawl(b, n, hop) end
  if A.save(b, 12) or hop then return end
  local wall
  for _, q in ipairs(v.moving) do if q.kind == "wall" and v:solid(q) then wall = q end end
  wall = b:seen("wall", wall or false)
  if b.m.wall ~= wall then b.m.wall, b.m.plan = wall, 0 end
  if not b:every("plan", 420) then return end
  local reach = 0
  for _, q in ipairs(v:around(0, 0, 0, 20)) do if q.kind == "tile" and q.state == "normal" then reach = max(reach, max(abs(q.x), abs(q.y)) + 1) end end
  local r = max(.5, sqrt(p.x * p.x + p.y * p.y))
  local want = r
  if wall then
    local x, y = v:pose(wall)
    local at = sqrt(x * x + y * y)
    if abs(r - at) < 2.9 then want = at + 3.3 <= reach and (r >= at or at - 3.3 < 2.8) and at + 3.3 or at - 3.3 end
  end
  want = K.clamp(want, max(3.2, min(5.2, reach)), max(3.2, reach))   -- further out it is under one for a shorter time
  if abs(want - r) > .4 then
    -- Ahead of the wall, if it would be here before one is off its track.
    local x, y = v:pose(wall or v.list[1])
    local x2, y2 = v:pose(wall or v.list[1], b.t + 500)
    local a, w = atan(p.y, p.x), atan(y2, x2) - atan(y, x)
    if w > math.pi then w = w - 2 * math.pi elseif w < -math.pi then w = w + 2 * math.pi end
    local to = (a - atan(y, x)) * (w < 0 and -1 or 1) % (2 * math.pi)
    if wall and to < .9 then a = a + (w < 0 and -.5 or .5) * b.skill end
    b:go(cos(a) * want, sin(a) * want)
  elseif b:every("shift", 1800) then local a = atan(p.y, p.x) + b:pick({-1, 1}) * b:rand(1, 2.6) / max(want, 2); b:go(cos(a) * want, sin(a) * want) end   -- nobody stands like a post
end

function H.gaps(b)
  local p, v, m, n = b.p, b.v, b.m, numbers(b, "gaps")
  local hop = jumps(b, n)
  local row, eta, along, name
  for _, q in ipairs(v.moving) do
    local by = q.kind == "wall" and v:solid(q) and q.motions[1] and q.motions[1].by
    if by then
      local qx, qy = v:pose(q)
      local x = abs(by.x) > 1
      local to = x and (p.x - qx) * (by.x > 0 and 1 or -1) or not x and (p.y - qy) * (by.y > 0 and 1 or -1)
      if to > -.8 then
        if not eta or to < eta - .5 then row, eta, along, name = {}, to, x, q.motions[1].at end
        if to < eta + .5 then row[#row + 1] = x and qy or qx end
      end
    end
  end
  if not row then
    if v.shove then return brawl(b, n, hop) end
    if A.save(b, 12) then return end
    if b:every("rest", 1500) then b:go(p.x * .6 + b:rand(-1, 1), p.y * .6 + b:rand(-1, 1)) end
    return
  end
  if v.shove then push(b, n) end
  table.sort(row)
  local gap
  for i = 1, #row - 1 do if row[i + 1] - row[i] > 4.6 then gap = (row[i] + row[i + 1]) / 2 end end
  gap = gap or (row[1] > 0 and row[1] - 3 or row[#row] + 3)
  if b:seen("row", name) ~= name or m.row == name and not b:every("plan", 400) then return end
  if m.row ~= name then m.row, m.off, m.back = name, b:rand(-1, 1) * n.off * (1.03 - b.skill), b:rand(.6, .95) end
  local other = (along and p.x or p.y) * m.back
  local q = b:under()
  if q and q.state ~= "normal" then other = other * .5 end   -- through the gap, and off the edge that goes
  if along then b:go(other, gap + m.off) else b:go(gap + m.off, other) end
end

-- Up by the ramps. The way is a list of points. (The steps are for people: they need a jump at the right moment.)
function H.tide(b)
  local p, v, m, n = b.p, b.v, b.m, numbers(b, "tide")
  if m.path then
    local q = m.path[1]
    if dist(p, q) < (#m.path > 1 and 1.5 or .7) then table.remove(m.path, 1); q = m.path[1] end
    if q and b.t < m.path_till then
      if p.z > m.path.z + 2.7 then m.path = nil else return b:go(q.x, q.y, {mps = m.pace}) end
    else m.path = nil end
  end
  local level = floor((p.z + .6) / 3) * 3
  if m.level ~= level then m.level, m.pace = level, b.c.run * (1 - b:rand(0, .55) * (1 - b.skill)) end   -- who is less good is in no hurry
  local ramp
  if m.top ~= level then
    local d
    for _, q in ipairs(v.list) do
      if q.kind == "ramp" and v:solid(q) and q.z > level and q.z < level + 3 then local e = b:dist(q); if not d or e < d then ramp, d = q, e end end
    end
    if not ramp then m.top = level end
  end
  if not ramp then return brawl(b, n) end   -- the top
  if not b:every("way", 300 + 400 * (1 - b.skill)) then return end
  local off, yaw = b:rand(-.9, .9), rad(ramp.yaw or 0)
  local ux, uy = -sin(yaw), cos(yaw)     -- up the ramp
  local ox, oy = uy * off, -ux * off     -- each on a line of their own
  m.path = {{x = ramp.x - ux * 4.6 + ox, y = ramp.y - uy * 4.6 + oy}, {x = ramp.x + ox, y = ramp.y + oy}, {x = ramp.x + ux * 4.8 + ox, y = ramp.y + uy * 4.8 + oy}}
  m.path_till, m.path.z = b.t + 9000, level
  local side, along = (p.x - ramp.x) * uy - (p.y - ramp.y) * ux, (p.x - ramp.x) * ux + (p.y - ramp.y) * uy
  if along > -4 and abs(side) < 12 then   -- not across the ramp from the side
    local s = side >= 0 and 1 or -1
    if ramp.x * uy * s - ramp.y * ux * s + 4 > 9 then s = -s end
    table.insert(m.path, 1, {x = ramp.x - ux * 4.6 + uy * 4 * s, y = ramp.y - uy * 4.6 - ux * 4 * s})
  end
  b:go(m.path[1].x, m.path[1].y, {mps = m.pace})
end

function H.tilt(b)
  local p, v, m, n = b.p, b.v, b.m, numbers(b, "tilt")
  local _, _, _, _, pitch, roll = v:pose(v.list[1])
  local steep = sqrt(pitch * pitch + roll * roll)
  local ux, uy = steep > .1 and -roll / steep or 0, steep > .1 and pitch / steep or 0   -- up the slope
  if b:every("limit", 1500) then m.steep = n.steep + b:rand(-6, 5) * (1 - b.skill) end
  local low = -(p.x * ux + p.y * uy)
  if steep > m.steep or steep > m.steep - 4 and low > 4.5 and b:chance(b.skill) then
    return b:go(K.clamp(p.x + ux * 5, -6.7, 6.7), K.clamp(p.y + uy * 5, -6.7, 6.7), {mps = 6.2})
  end
  if m.ring and not v.marks[m.ring] then m.ring, m.plan = nil, min(m.plan or 0, b.t + 260 * (1.1 - b.skill)) end   -- somebody has it
  if not b:every("plan", 700 - 560 * b.skill) then return end
  local best, e
  for id, k in pairs(v.marks) do
    if k.kind == "ring" then
      local d = b:dist(k)
      local w = d + id * .001 + b:rand(0, n.noise * (1.02 - b.skill))
      for _, o in ipairs(b:others()) do   -- somebody is there first
        local f = sqrt((o.x + (o.vx or 0) * .4 - k.x) ^ 2 + (o.y + (o.vy or 0) * .4 - k.y) ^ 2)
        if f < d - .5 then w = w + n.rival * b.skill end
      end
      if steep > n.from and -(k.x * ux + k.y * uy) > 3 then w = w + (steep - n.from) * n.low * b.skill end   -- at the low end, and it gets steeper
      if not e or w < e then best, e, m.ring = k, w, id end
    end
  end
  if best and e < n.far + 3 * b.c.bold then b:go(best.x + (best.x - p.x) * .12, best.y + (best.y - p.y) * .12)
  else b:go(ux * steep * n.back + b:rand(-1, 1), uy * steep * n.back + b:rand(-1, 1)) end   -- the middle is near everything, a little up is safer
end

-- ---- heads that know something ----------------------------------------------------------------------------------------------
local answers
function H.quiz(b)
  local p, v, m, n = b.p, b.v, b.m, numbers(b, "quiz")
  if not answers then answers = {}; for _, q in ipairs(Q) do answers[q[2]] = q end end
  local asked, board = v.goal, b.r.def.board(b.r)
  if not asked or not board or not b.t then return end
  local over = board.rows[1].out or board.rows[2].out
  local function field(colour) local l = {}; for _, q in ipairs(v.list) do if q.colour == colour and v:solid(q) then l[#l + 1] = q end end return (b:nearest(l)) end
  local function crowd()   -- where most of the others are; not where they only stand from the last question
    local c, most = {}, nil
    for _, o in ipairs(b:others()) do local q = v:under(o.x, o.y, o.z); if q then c[q.colour] = (c[q.colour] or 0) + 1 end end
    for _, r in ipairs(board.rows) do if c[r.colour] and (not most or c[r.colour] > c[most]) then most = r.colour end end
    return most, most and c[most] or 0
  end
  if m.asked ~= asked then
    local q = answers[asked]
    m.asked, m.at, m.pick, m.sure = asked, b.t + 1300 + 4200 * (1.15 - b.skill) * b:rand(.35, 1), nil, false
    -- What somebody this good happens to know, less of the hard ones. Never all of it.
    m.know = q and b:chance(n.know + n.more * b.skill + n.most * b.skill ^ 4 - (q[1] - 2) * n.level) and q[3] or nil
    m.waver = b:chance(.3 + .6 * b.skill - .25 * b.c.bold)
  elseif over then return
  elseif not m.pick and b.t >= m.at then
    local row = b:pick(board.rows)
    for _, r in ipairs(board.rows) do if r.name == m.know then row, m.sure = r, true end end
    m.pick = row.colour
    local q = field(m.pick)
    if q then b:stand(q) end
  elseif m.pick and not m.sure and m.waver and v.ends and v.ends - b.t < 3600 and v.ends - b.t > 2000 then   -- does not know, and looks where the others are
    m.waver = false
    local most, many = crowd()
    if most and most ~= m.pick and many >= 2 then m.pick = most; local q = field(most); if q then b:stand(q) end end
  end
end

-- What a player knows of the field: the signs, the holes, what the scan showed. Reading all of it is what skill means here.
function H.minefield(b)
  local p, v, m, n = b.p, b.v, b.m, numbers(b, "minefield")
  if p.home then return end
  local w = b.field
  if not w then
    w = {map = {}, know = {}, looked = {}, ready = 0}
    for _, q in ipairs(v.list) do w.map[floor(q.x) * 1000 + floor(q.y)] = q end
    b.field = w
  end
  local map, know = w.map, w.know
  local function at(x, y) return map[floor(x) * 1000 + floor(y)] end
  if w.scan and b.t > w.scan.t + 300 then   -- what it showed; the plates without a sign are safe
    for i = -2, 2 do for j = 1, 3 do local q = at(w.scan.x + i * 4, w.scan.y + j * 4); if q and not know[q] and b:chance(.7 + .3 * b.skill) then know[q] = "safe" end end end
    for _, k in pairs(v.own[p.session] or {}) do local q = at(k.x, k.y); if q and b:chance(.8 + .2 * b.skill) then know[q] = "mine" end end
    w.scan = nil
  end
  local here = b:under()
  local function soon(q)   -- looks up again as one comes onto that plate
    local d = max(abs(q.x - p.x), abs(q.y - p.y)) - 1.9
    b.next = min(b.next, b.t + max(60, d / b.c.run * 1000 + 300 * (1 - b.skill)))
  end
  if m.next then
    if here ~= m.next and v:solid(m.next) and b.t < m.till then return soon(m.next) end
    m.next = nil
  end
  if not here or w.scan or not b:every("plan", 60 + 560 * (1 - b.skill)) then return end
  local function open(q) return q.colour == "base" and v:solid(q) and not know[q] end
  -- What the signs near by say. A sign somebody does not read tells them nothing.
  local risk = {}
  for i = -2, 2 do for j = -1, 4 do
    local o = at(here.x + i * 4, here.y + j * 4)
    local k = o and (o.colour == "lime" and 0 or o.colour == "amber" and 1 or o.colour == "coral" and 2.5)
    if k and w.looked[o] == nil then w.looked[o] = b:chance(1 - .7 * (1 - b.skill) ^ 1.5) end   -- reads it or does not; not another time each moment
    if k and w.looked[o] then
      local l = {}
      for x = -1, 1 do for y = -1, 1 do
        local c = at(o.x + x * 4, o.y + y * 4)
        if c and c ~= o and c.colour == "base" then if not v:solid(c) or know[c] == "mine" then k = k - 1 elseif not know[c] then l[#l + 1] = c end end
      end end
      for _, c in ipairs(l) do
        if k <= 0 and o.colour ~= "coral" then know[c] = "safe"
        elseif o.colour == "amber" and #l == 1 then know[c] = "mine"
        else risk[c] = max(risk[c] or 0, K.clamp(k / #l, .1, .95)) end
      end
    end
  end end
  local function danger(q) return (q.colour ~= "base" or know[q] == "safe") and 0 or risk[q] or .33 end
  -- The way with the least time in it, steps and what a mine costs, as far ahead as one looks.
  local from, cost, todo, best, e, i = {}, {[here] = 0}, {here}, nil, nil, 1
  while todo[i] and i < 90 do
    local a = todo[i]
    i = i + 1
    for _, d in ipairs({{0, 4}, {4 * b.c.side, 0}, {-4 * b.c.side, 0}, {0, -4}}) do
      local q = at(a.x + d[1], a.y + d[2])
      if q and q ~= here and v:solid(q) and know[q] ~= "mine" and q.y < here.y + 21 then
        local c = cost[a] + .75 + danger(q) * n.risk * (.35 + .65 * b.skill)
        if not cost[q] or c < cost[q] - .01 then
          cost[q], from[q] = c, a
          todo[#todo + 1] = q
          local x = c - (q.y - here.y) / 4 * n.ahead + b:rand(0, n.noise) * (1 - b.skill) - (q.colour == "cyan" and 50 or 0)
          if not e or x < e then best, e = q, x end
        end
      end
    end
  end
  if not best then return end
  local first = best
  while from[first] ~= here do first = from[first] end
  local r = danger(first)
  -- The scan as soon as it is ready and there is something to see; and who is careful waits for it rather than guess.
  local dark = 0
  for x = -1, 1 do for y = 1, 3 do local q = at(here.x + x * 4, here.y + y * 4); if q and open(q) then dark = dark + 1 end end end
  if b.t >= w.ready and (dark >= n.scan or r > .1) and b:chance(.15 + .85 * b.skill) then
    if r > .1 then b:stop() end
    b:key()
    w.ready, w.scan = b.t + 4150, {x = here.x, y = here.y, t = b.t + b:react() - 300}
    return
  end
  if r > .1 and (w.ready - b.t) / 1000 < r * n.wait * b.skill * (1.3 - .5 * b.c.bold) and w.ready > b.t then return b:stop() end
  m.next, m.till = first, b.t + 1500
  b:go(first.x + b:rand(-.8, .8), first.y + (first.y > here.y and -.6 or 0) + b:rand(-.4, .4))
  soon(first)
end

function H.shuffle(b)
  local p, v, n = b.p, b.v, numbers(b, "shuffle")
  local w = b.watch or {}
  b.watch = w
  local lit, plates = {}, {}
  for _, q in ipairs(v.moving) do if q.kind == "tile" then plates[#plates + 1] = q end end
  for _, q in ipairs(#plates > 0 and plates or v.list) do if q.colour == "lime" then lit[#lit + 1] = q end end
  local call = v.banner and v.banner.tone == "bad" and v.banner or nil
  if #lit > 0 then
    if not w.lit then w.turn = (w.turn or 0) + 1 end
    w.lit, w.unsure = lit, nil
    if b:every("look", 500) then b:face(lit[1]) end
    return
  end
  if not w.lit then
    -- Has lost sight of it: where the others run is the best guess left.
    if w.unsure and b.t >= w.unsure and #plates > 0 then
      w.unsure = nil
      local best, most
      for _, q in ipairs(plates) do
        local x, y = v:pose(q)
        local c = 0
        for _, o in ipairs(b:others()) do
          local d = max(.1, sqrt((x - o.x) ^ 2 + (y - o.y) ^ 2))
          if d < 2.5 then c = c + 1 elseif ((o.vx or 0) * (x - o.x) + (o.vy or 0) * (y - o.y)) / d > 3.5 then c = c + .8 end
        end
        c = c - sqrt((x - p.x) ^ 2 + (y - p.y) ^ 2) * .02
        if not most or c > most then best, most = q, c end
      end
      if most > .5 then local x, y = v:pose(best); b:go(x + b:rand(-.8, .8), y + b:rand(-.8, .8)) end
    end
    return
  end
  if not call or call == w.done then   -- the eyes go with it
    if b:every("look", 450) then local x, y = v:pose(w.lit[1]); b:face({x = x, y = y}) end
    return
  end
  if b:seen("now", call) ~= call or #plates == 0 then return end
  w.done = call
  local best, d, bx, by = nil, nil, nil, nil
  for _, q in ipairs(w.lit) do local x, y = v:pose(q); local e = (x - p.x) ^ 2 + (y - p.y) ^ 2; if not d or e < d then best, d, bx, by = q, e, x, y end end
  -- Kept it in sight or not: harder with every turn. Who lost it takes one that was near it.
  if not b:chance(K.clamp(n.eye + n.more * b.skill - n.tire * (1.15 - b.skill) * (w.turn or 1), .12, .97)) then
    local list = {}
    for _, q in ipairs(plates) do if q ~= best then local x, y = v:pose(q); list[#list + 1] = {q = q, far = (x - bx) ^ 2 + (y - by) ^ 2 + b:rand(0, 60)} end end
    table.sort(list, function(x, y) return x.far < y.far end)
    best = list[1].q
    if b:chance(n.crowd * b.skill) then w.unsure = b.t + b:rand(500, 900) end
  end
  w.lit = nil
  b:face(nil)
  local x, y = v:pose(best)
  b:go(x + b:rand(-.8, .8), y + b:rand(-.8, .8))
end

-- How good it is this round: nobody has the same day twice. Where hardly anything else decides, the better one would always win.
local function form(b, by)
  b.day = b.day or b:rand(-1, 1)
  return max(0, min(1, b.skill + b.day * by))
end
-- ---- races ------------------------------------------------------------------------------------------------------------------
-- The field as a grid, and the seams between its plates: who runs along one, a little to the left and to the right, paints two in a row.
local function plates(v)
  if v.plates then return v.plates end
  local g = {seam = (v.list[1].x + 2) % 4}
  for _, q in ipairs(v.list) do g[floor((q.x - g.seam) / 4) * 1000 + floor((q.y - g.seam) / 4)] = q end
  v.plates = g
  return g
end
function H.paint(b)
  local p, v, m, n = b.p, b.v, b.m, A.num.paint
  local skill = form(b, n.form)
  local g, mine = plates(v), p.colour
  if m.path then
    if b:dist(m.path) < 1.2 or b.t > m.till then
      m.path = m.path.after
      if m.path then b:go(m.path.x, m.path.y); b.next = min(b.next, b.t + 120); return end
    else b.next = min(b.next, b.t + 120); return end
  end
  local mates, best, e = {}, nil, nil
  for _, o in ipairs(b:others()) do if o.colour == mine then mates[#mates + 1] = o end end
  -- What a way paints for its length, looked at after each of its points.
  local function try(path)
    if b:chance(n.miss * (1 - skill)) then return end   -- did not see that one
    local seen, got, long, x, y, open = {}, 0, 1, p.x, p.y, 0
    for i, q in ipairs(path) do
      local dx, dy = q.x - x, q.y - y
      local d = sqrt(dx * dx + dy * dy)
      if i == 1 then long = long + n.turn * (1 - ((p.vx or 0) * dx + (p.vy or 0) * dy) / max(.1, d) / 6) end
      for k = .7, d, .7 do
        local o = g[floor((x + dx * k / d - g.seam) / 4) * 1000 + floor((y + dy * k / d - g.seam) / 4)]
        if not o then open = open + .7; if open > 2.6 then return end
        else
          open = 0
          if not seen[o] and o.colour ~= mine then got = got + (o.colour == "amber" and n.bolt or o.colour == "base" and 1 or n.steal) end
          seen[o] = true
        end
      end
      if open > 0 then return end
      long, x, y = long + d, q.x, q.y
      if got > 0 then
        local w = got / long + b:rand(0, n.guess * (1.05 - skill))
        for _, o in ipairs(mates) do if (o.x - x) ^ 2 + (o.y - y) ^ 2 < 36 then w = w - n.mate end end
        if not e or w > e then best, e = {path, i}, w end
      end
    end
  end
  local turn = b:rand(0, .5)
  for k = 0, 11 do
    local s, c = sin((k + turn) * .5236), cos((k + turn) * .5236)
    try({{x = p.x + s * 3.6, y = p.y + c * 3.6}, {x = p.x + s * 7.2, y = p.y + c * 7.2}, {x = p.x + s * 10.8, y = p.y + c * 10.8}})
  end
  if b.weaves == nil then b.weaves = b:chance(n.weave + skill) end   -- not everybody has found that out
  if b.weaves then
    for along = 0, 1 do
      local u, w = along == 0 and p.x or p.y, along == 0 and p.y or p.x
      local s0, r0 = floor((u - g.seam) / 4) * 4 + g.seam, floor((w - g.seam) / 4) * 4 + g.seam
      if u - s0 > 2 then s0 = s0 + 4 end
      for dir = -1, 1, 2 do for side = -1, 1, 2 do
        local path, k = {}, side
        for j = 1, 4 do
          local at = dir > 0 and r0 + 4 * j or r0 + 4 - 4 * j
          if abs(at - w) > .6 then
            path[#path + 1] = along == 0 and {x = s0 + n.wide * k, y = at} or {x = at, y = s0 + n.wide * k}
            k = -k
          end
        end
        try(path)
      end end
    end
  end
  if best then
    local path, upto = best[1], best[2]
    for i = 1, upto - 1 do path[i].after = path[i + 1] end
    path[upto].after = nil
    m.path = path[1]
  else   -- nothing near: to the nearest that is not one's own
    local d
    for _, q in ipairs(v.list) do if q.colour ~= mine then local f = b:dist(q) + b:rand(0, 3); if not d or f < d then m.path, d = {x = q.x, y = q.y}, f end end end
  end
  if m.path then   -- through it: who stops on every plate is slow
    m.till = b.t + 3000
    local d = max(.1, b:dist(m.path))
    b:go(m.path.x + (m.path.x - p.x) / d * 1.2, m.path.y + (m.path.y - p.y) / d * 1.2)
    b.next = min(b.next, b.t + 120)
  end
end

local function panes(v)   -- the rows, every pane with its mate
  if v.rows then return v.rows end
  local rows, by = {}, {}
  for _, q in ipairs(v.list) do if q.kind == "glass" then
    local k = floor(q.y * 2 + .5)
    if not by[k] then by[k] = {y = q.y, list = {}}; rows[#rows + 1] = by[k] end
    table.insert(by[k].list, {q = q})
  end end
  for _, r in ipairs(rows) do for _, a in ipairs(r.list) do for _, c in ipairs(r.list) do if a ~= c and abs(a.q.x - c.q.x) < 3.3 then a.mate = c.q end end end end
  table.sort(rows, function(a, c) return a.y < c.y end)
  v.rows = rows
  return rows
end
function H.glass(b)
  local p, v, m, n = b.p, b.v, b.m, A.num.glass
  if p.home then return end
  local here = b:under()
  if not here then   -- in the air; or on the very edge, where one would stand for ever
    if (p.speed or 0) > .5 or abs(p.z or 0) > .5 then return end
    here = {kind = "edge", x = p.x, y = p.y}
  end
  b.next = min(b.next, b.t + 130)
  local rows, i = panes(v), nil
  for k, r in ipairs(rows) do if r.y > p.y + 1.2 then i = k; break end end
  if not i then return b:go(p.x, p.y + 7) end
  local on = here.kind == "glass"
  -- The pane of a row that is known to hold, once it has been noticed; now and then somebody has not looked.
  local function known(k)
    local r, best, d = rows[k], nil, nil
    if not r then return end
    for _, a in ipairs(r.list) do
      if v:solid(a.q) and (a.q.colour == "lime" or a.mate and not v:solid(a.mate)) then local f = abs(a.q.x - p.x); if f < (on and 4 or 12) and (not d or f < d) then best, d = a.q, f end end
    end
    if b:seen("row" .. k, best ~= nil, (300 + 500 * (1 - b.skill))) and best then
      b.missed = b.missed or {}
      if b.missed[k] == nil then b.missed[k] = b:chance(n.slip * (1.05 - b.skill)) end
      return not b.missed[k] and best or nil
    end
  end
  local q = known(i)
  if q then
    m.pick = nil
    local after = known(i + 1)
    if on and m.at ~= i then m.at, m.look = i, b.t + n.look * (1 - b.skill) * b:rand(0, 1) end   -- the careful ones look before every jump
    if on and b.t < (m.look or 0) then return b:go(here.x, here.y + .3) end
    if i == #rows and abs(p.x - q.x) < .8 then return b:go(q.x, q.y + 6) end
    if after and b.skill > .4 then local d = max(.1, dist(after, q)); return b:go(q.x + (after.x - q.x) / d * .5, q.y + (after.y - q.y) / d * .5) end
    return b:go(q.x, q.y + .35)
  end
  if m.pick and m.row == i and v:solid(m.pick) then return b:go(m.pick.x, m.pick.y + .35) end
  -- Nobody knows this row. Somebody else may try it first, for a moment; not when the first one is over, or the bridge falls behind one.
  if m.row ~= i then
    m.row, m.pick = i, nil
    m.wait = b.t + 150 + n.think * (1.1 - b.skill) * b:rand(.3, 1)
    m.most = b.t + n.wait * (.35 + .65 * b.skill) * (1.25 - b.c.bold) * b:rand(.5, 1)
  end
  local others, late = false, false
  for _, o in ipairs(b.r.players) do
    if o.home then late = true elseif o ~= p and o.alive and o.x and o.y > p.y - n.near and o.y < p.y + 5 then others = true end
  end
  if rows[1] and not v:under(rows[1].list[1].q.x, rows[1].y - 4, p.z) then late = true end
  if b.t < m.wait or others and not late and b.t < m.most then return b:go(on and here.x or p.x, on and here.y + .4 or max(p.y, rows[i].y - 2.8)) end
  local best, d
  for _, a in ipairs(rows[i].list) do if v:solid(a.q) then local f = abs(a.q.x - p.x) * .5 + b:rand(0, 3); if abs(a.q.x - p.x) < (on and 4 or 12) and (not d or f < d) then best, d = a.q, f end end end
  if best then m.pick = best; b:go(best.x, best.y + .35) end
end

local HALF = {tile = {2, 2}, pillar = {.5, .5}, beam = {.4, 6}, ramp = {2, 3.76}, glass = {1, 1}}
function H.skyline(b)
  local p, v, n = b.p, b.v, A.num.skyline
  if p.home then if b.to then b:stop() end return end
  hops(b)
  b.next = min(b.next, b.t + 110)
  b.broken = b.broken or {}
  if b.tried and not v:solid(b.tried) then b.broken[b.tried] = true end   -- which panes broke is known after a fall too
  local here = b:under()
  if not here then   -- on a beam, or in the air
    for _, q in ipairs(v:around(p.x, p.y, p.z, 7)) do if q.kind == "beam" and not q.motions and abs(q.x - p.x) < .8 and abs(q.y - p.y) < 6.2 then here = q end end
  end
  if not here or not HALF[here.kind] then return end
  if b.pause and b.t < b.pause then return end
  if b:every("doubt", 5200) and b:chance(n.doubt * (1 - b.skill)) then b.pause = b.t + b:rand(250, 900); b:stop(); return end   -- looks before the next jump
  local hs, hx, hy = HALF[here.kind], v:pose(here)
  local edge = hy + hs[2]
  -- The whole platform, not only this plate.
  local lo, hi = hx - hs[1], hx + hs[1]
  if here.kind == "tile" and not here.motions then
    for _ = 1, 3 do
      local l, r = v:under(lo - 1, hy, p.z), v:under(hi + 1, hy, p.z)
      if l and l.kind == "tile" and abs(l.z - here.z) < .1 then lo = lo - 4 end
      if r and r.kind == "tile" and abs(r.z - here.z) < .1 then hi = hi + 4 end
    end
  end
  local best, e, s, x, y, gap
  for _, q in ipairs(v.list) do
    local t = HALF[q.kind]
    if t and q ~= here and abs(q.y - p.y) < 20 and q.y + t[2] > edge + .3 and v:solid(q) and not (q.kind == "beam" and q.motions) then
      local qx, qy, qz = v:pose(q)
      local g = qy - t[2] - edge
      if g < 3.4 and qz - p.z < 2.2 and qz - p.z > -3 then
        if q.motions then qx = v:pose(q, b.t + max(0, qy - t[2] - p.y) / b.c.run * 1000 * b.skill) end   -- where the slider will be
        local w = max(0, abs(qx - p.x) - t[1] + .3) * n.side - qy * n.on + (q.colour == "dark" and 50 or 0) + b:rand(0, q.kind == "glass" and 3 or .6)
        if q.kind == "glass" then
          for o in pairs(b.broken) do if o == q and b:chance(.4 + .6 * b.skill) then w = w + 20 elseif o ~= q and abs(o.y - q.y) < .3 then w = w - 12 end end
        end
        if not e or w < e then best, e, s, x, y, gap = q, w, t, qx, qy, max(0, g) end
      end
    end
  end
  if not best then return b:go(p.x, p.y + 3) end
  if best.kind == "glass" then b.tried = best end
  -- As little to the side as it takes; the weaker ones aim for the middle.
  local r = s[1] - (s[1] > 1.5 and .5 or s[1] > .9 and .4 or .5)
  local tx = K.clamp(p.x + (x - p.x) * (1 - n.cut * b.skill), x - r, x + r)
  local ty = min(y + s[2] - .4, max(best.kind == "beam" and y - s[2] + .5 or y - s[2] + 1, p.y + 2.5))
  -- How long the jump is on a slant: where this way leaves the platform, and where it comes to the other.
  local dx, dy = tx - p.x, max(.1, ty - p.y)
  local out, inn = K.clamp((edge - p.y) / dy, 0, 1), K.clamp((y - s[2] - p.y) / dy, 0, 1)
  if dx > .05 then out, inn = min(out, max(0, (hi - p.x) / dx)), max(inn, (x - s[1] - p.x) / dx)
  elseif dx < -.05 then out, inn = min(out, max(0, (lo - p.x) / dx)), max(inn, (x + s[1] - p.x) / dx) end
  local far = max(0, inn - out) * sqrt(dx * dx + dy * dy)
  local late = best.motions and abs(x - p.x) > s[1] + (hs[1] > 1.5 and 1.3 or .3)   -- a slider that is not here yet
  if late or gap > .2 and far > n.jump + b:rand(0, .5) * (1 - b.skill) then
    local wx, wy = K.clamp(tx, lo + .45, hi - .45), max(p.y, edge - (best.motions and .6 or 1))
    if late or abs(wx - p.x) > .3 then return b:go(wx, wy) end
  end
  if hs[1] > 1.1 and (v:blocked(tx, ty, p.z, .4) or v:blocked(p.x, p.y + 1.5, p.z, .4)) then tx = p.x + (p.x > x + .3 and 2 or p.x < x - .3 and -2 or 2 * b.c.side) end   -- round it
  b:go(tx, ty)
end

-- How far it still is from every plate, round the holes, and which one comes next.
local function field(v)
  if v.field then return v.field end
  local f, last = {}, -1e9
  for _, q in ipairs(v.list) do if q.kind == "tile" then f[q.y] = f[q.y] or {}; f[q.y][q.x] = {x = q.x, y = q.y}; last = max(last, q.y) end end
  for y = last, -1e3, -4 do
    local row, up = f[y], f[y + 4]
    if not row then break end
    for x, c in pairs(row) do
      if not up then c.far = 0
      else for k = -1, 1 do
        local o = up[x + 4 * k]
        if o and o.far and (k == 0 or row[x + 4 * k] or up[x]) then local d = o.far + (k == 0 and 4 or 5.66); if not c.far or d < c.far then c.far, c.to = d, o end end
      end end
    end
    for _ = 1, 9 do for x, c in pairs(row) do for k = -4, 4, 8 do   -- along the row first, where a hole is in front
      local o = row[x + k]
      if o and o.far and (not c.far or o.far + 4 < c.far) then c.far, c.to = o.far + 4, o end
    end end end
  end
  v.field = f
  return f
end
function H.freeze(b)
  local p, v, m, n = b.p, b.v, b.m, A.num.freeze
  local skill = form(b, n.form)
  if p.home then if b.to and b:every("home", 600) then b:stop() end return end
  b.next = min(b.next, b.t + 100)
  local light
  for _, q in ipairs(v.list) do if q.kind == "wall" then light = q.colour; break end end
  -- Red: whoever has played it knows that the first moment does not count, and runs on for a part of it. Sometimes too long.
  local ms = n.green + n.slow * (1 - skill)
  if light ~= b.light then
    b.light, b.wake = light, b:rand(.85, 1.3) * ms
    if light == "coral" then b.wake = max(ms, n.ride * (.98 - n.know * (1 - skill)) + b:rand(-1, 1) * n.slip * (1.15 - skill) + (b:chance(n.greed * (1.1 - skill) * (.5 + b.c.bold)) and 500 or 0)) end
  end
  if b:seen("light", light, b.wake) ~= "lime" then if b.to then b:stop() end m.on = nil; return end
  local here = b:under()
  if not here or here == m.on then return end
  local f = field(v)
  local c = f[here.y] and f[here.y][here.x]
  if not c then return end
  m.on = here
  local aim, o = nil, c
  for _ = 1, 2 + floor(3.5 * skill) do   -- as far along that way as one can run straight
    o = o.to
    if not o then break end
    if not aim or v:way(p.x, p.y, o.x, o.y, 0, .1) then aim = o end
  end
  if not aim or c.far < 6 then return b:go(p.x, p.y + 8) end
  local off = b.off or b:rand(-1.6, 1.6)   -- not everybody on the same line
  b.off = off
  if not v:under(aim.x + off, aim.y, 0) or aim.x ~= here.x then off = off * .5 end
  local d = max(.1, dist(p, aim))
  b:go(aim.x + off + (aim.x - p.x) / d, aim.y + (aim.y - p.y) / d)
end

-- The lines and their lanes, by the violet plates, and the plates above that show whether a line rests.
local function course(v)
  if v.course then return v.course end
  local list, rows, x = {}, {}, 0
  for _, q in ipairs(v.list) do if q.z == 0 and q.colour == "violet" then rows[q.y] = true; x = max(x, abs(q.x) + 2) end end
  for y in pairs(rows) do if not rows[y - 4] then list[#list + 1] = {from = y - 2, to = y + 6, lanes = {{}, {}}} end end
  table.sort(list, function(u, w) return u.from < w.from end)
  for _, q in ipairs(v.list) do for _, l in ipairs(list) do
    if q.z == 0 and q.colour == "violet" and q.y > l.from and q.y < l.to then table.insert(l.lanes[q.x < 0 and 1 or 2], q)
    elseif q.z > 1 and abs(q.y - (l.from + l.to) / 2) < 5 then l.pad = q end
  end end
  list.x = x / 2 + 1
  v.course = list
  return list
end
local function master(b)
  local p, v, t = b.p, b.v, b.t
  local lines = course(v)
  local near = p.x < 0 and 1 or 2
  local w = b.plan or {}
  b.plan = w
  if t > (w.slip_at or 0) then w.slip_at, w.slip = t + 900, b:rand(-1, 1) * 4.5 * (1.05 - b.skill) end
  b.next = min(b.next, t + 120)   -- the eye is on the line
  local function catch(l, k)   -- how many runners a lane that blinks now would take
    local n = 0
    for _, o in ipairs(b:foes()) do
      if (o.x < 0 and 1 or 2) == k and (o.vy or 0) > 1.5 then
        local inn = o.y + o.vy * .12 - l.from + w.slip
        if inn > A.num.traps.lo and inn < A.num.traps.hi then n = n + 1 end
      end
    end
    return n
  end
  for _, l in ipairs(lines) do
    if p.y > l.from - 4 and p.y < l.to then
      if w.trap and w.trap.l == l and t < w.trap.till then   -- mine still blinks: is the other lane better now?
        if not w.trap.changed and t > w.trap.till - 600 and catch(l, w.trap.k) == 0 and catch(l, 3 - w.trap.k) > 0 and b:chance(b.skill * .8) then
          w.trap.changed = true
          b:key(3 - w.trap.k == near and "action" or "alt")
        end
      elseif l.pad.colour == "amber" and t > (w.again or 0) and top_of(b, 2) == b.r:say("ready") then
        local c1, c2 = catch(l, 1), catch(l, 2)
        if c1 + c2 > 0 then
          local k = c1 >= c2 and 1 or 2
          if not b:chance(.6 + .4 * b.skill) then k = 3 - k end
          b:key(k == near and "action" or "alt")
          w.trap, w.again = {l = l, k = k, till = t + 900}, t + 500
        end
      end
    end
  end
  if not b:every("walk", 500) then return end
  local best, e
  for _, l in ipairs(lines) do   -- to the ready line somebody comes to next
    local n = l.pad.colour == "amber" and 0 or -5
    for _, o in ipairs(b:others()) do
      if o.team ~= p.team and o.y < l.from + 2 and o.y > l.from - 7 then n = n + 2.5
      elseif o.team == p.team and o.x * p.x > 0 and abs(o.y - l.from - 2) < 5 then n = n - 3 end
    end
    local x = n - abs(p.y - l.from - 2) * (.12 + .15 * b.skill) + b:rand(0, 1)
    if not e or x > e then best, e = l, x end
  end
  if best then b:go((p.x > 0 and 1 or -1) * abs(best.pad.x), best.from + 2) end
end
function H.traps(b)
  local p, v, t, m, n = b.p, b.v, b.t, b.m, A.num.traps
  if p.z > 1.5 then return master(b) end
  b.next = min(b.next, t + 120)
  local lines = course(v)
  local l, i
  for q, e in ipairs(lines) do if p.y < e.to then l, i = e, q; break end end
  if not l then return b:go(p.x, p.y + 5) end
  if m.line ~= i then   -- who is not sure stops in front of it for a look; the others keep their speed
    m.line, m.off, m.shut, m.flee = i, b:rand(-1.4, 1.4), {}, nil
    m.lane = b:chance(n.keep) and (p.x < 0 and 1 or 2) or b:chance(.5) and 1 or 2
    m.dare = b:chance(n.doubt * (1 - b.skill)) and b:rand(400, 1800) or 0
  end
  local slow = 250 + 480 * (1.1 - b.skill)
  for k = 1, 2 do   -- noticed that this lane blinks: a second later it goes, and it is away for one and a half
    local s = l.lanes[k][1].state ~= "normal"
    if not b:seen("lane" .. i .. k, s, s and slow or 200) then m.shut[k] = nil
    elseif not m.shut[k] then m.shut[k] = t + 1000 - slow + b:rand(-1, 1) * n.slip * (1.1 - b.skill); m.flee = nil end
  end
  local inn, k, run = p.y - l.from, p.x < 0 and 1 or 2, b.c.run / 1000
  if inn > -3 and inn <= .3 and k ~= m.lane and abs(p.x) > 2 and not m.shut[k] then m.lane = k end
  local shut = m.shut[inn > .3 and k or m.lane]
  if shut then
    -- Quick enough to be over, or to jump the rest of it at the last moment?
    local left = l.to - p.y - run * max(0, shut - t)
    if m.flee == nil then
      if left > 0 and left < n.leap and shut > t and b:chance(n.jump + (1 - n.jump) * b.skill) then b.hop_at = max(t, shut - n.early); m.flee = false
      elseif left > 0 then m.flee = inn <= .3 or inn < n.back and b:chance(.3 + .65 * b.skill) end
    end
    if m.flee and inn > .3 then return b:go(p.x, l.from - 2) end
    if m.flee then
      if not m.shut[3 - m.lane] and shut + 1500 - t > n.cross and b:chance(.3 + .6 * b.skill) then m.lane, m.flee = 3 - m.lane, nil   -- the other one is safe now
      else return b:go(k == m.lane and p.x or (m.lane == 1 and -1 or 1) * lines.x, l.from - n.stand) end
    end
  end
  if inn > .3 then return b:go(p.x, l.to + 1.5) end
  local x = (m.lane == 1 and -1 or 1) * lines.x + m.off
  if m.dare > 0 and inn > -3 then m.till = m.till or t + m.dare; if t < m.till then return b:go(x, l.from - 1.6) end m.dare, m.till = 0, nil end
  -- Towards the middle of the lane on the way there, not along the edge.
  b:go(x, abs(p.x - x) < 2 and l.to + 1.5 or max(p.y + .5, l.from - 1.2))
end

-- ---- chases -----------------------------------------------------------------------------------------------------------------
-- Against something, with a place to go to: a few steps to a free side first. True while it does that.
local function wedged(b, half)
  local p, m = b.p, b.m
  if m.round and b.t < m.round_till then b:go(m.round.x, m.round.y); return true end
  m.round = nil
  if not b.to or (p.speed or 0) > .6 or b:dist(b.to) < 1 then m.held = nil; return false end
  m.held = m.held or b.t
  if b.t - m.held < 450 then return false end
  m.tries = b.t < (m.tried or 0) and min(3, (m.tries or 1) + 1) or 1   -- the same again: further, and anywhere
  m.tried = b.t + 2500
  local best, e
  for k = 0, 11 do
    local x, y = p.x + sin(k * .5236) * (1.5 + 1.5 * m.tries), p.y + cos(k * .5236) * (1.5 + 1.5 * m.tries)
    if abs(x) < half and abs(y) < half and not b.v:blocked(x, y, p.z, .45) and not b.v:blocked((x + p.x) / 2, (y + p.y) / 2, p.z, .35) then
      local w = sqrt((x - b.to.x) ^ 2 + (y - b.to.y) ^ 2) + b:rand(0, 4 * m.tries)
      if not e or w < e then best, e = {x = x, y = y}, w end
    end
  end
  m.held = nil
  if not best then return false end
  m.round, m.round_till = best, b.t + 350 + 200 * m.tries
  b:go(best.x, best.y)
  return true
end
-- Away from `foes` who come after one: tries ways all round for the next second and a half, they run too. n: a game's numbers,
-- more(x, y): what else a place is worth. The weaker ones look at fewer ways, less far ahead.
local function escape(b, foes, half, n, more)
  local p, v, best, e = b.p, b.v, nil, nil
  local ways, steps, turn = 8 + floor(8 * b.skill), 3 + floor(4 * b.skill), b:rand(0, 1)
  local mps = b.c.run * .3
  local near = {}   -- the three nearest are enough
  for _, q in ipairs(foes) do near[#near + 1] = q end
  if #near > 3 then table.sort(near, function(x, y) return b:dist(x) < b:dist(y) end); near[4], near[5], near[6], near[7], near[8], near[9] = nil end
  for k = 0, ways - 1 do
    local a = (k + turn) / ways * 6.2832
    local dx, dy, x, y, close, bad = sin(a), cos(a), p.x, p.y, 99, 0
    for i = 1, steps do
      local nx, ny = K.clamp(x + dx * mps, -half, half), K.clamp(y + dy * mps, -half, half)
      if v:blocked(nx, ny, p.z, .35) then bad = bad + 1 else x, y = nx, ny end
      for _, q in ipairs(near) do   -- as near as they can be by then
        close = min(close, sqrt((x - q.x - (q.vx or 0) * .15) ^ 2 + (y - q.y - (q.vy or 0) * .15) ^ 2) - i * mps * n.chase + i * .12)
      end
    end
    local w = min(close, n.enough) * 1.5 - bad * .7 + ((p.vx or 0) * dx + (p.vy or 0) * dy) * n.keep + b:rand(0, n.guess * (1.1 - b.skill))
    for _, q in ipairs(near) do w = w + min(12, sqrt((x - q.x) ^ 2 + (y - q.y) ^ 2)) * n.far end
    w = w - max(0, max(abs(x), abs(y)) - half * .7) * n.wall - (abs(x) > half * .6 and abs(y) > half * .6 and n.corner or 0)   -- a corner is a trap
    if more then w = w + more(x, y) end
    if not e or w > e then best, e = {x = K.clamp(p.x + dx * 5, -half, half), y = K.clamp(p.y + dy * 5, -half, half)}, w end
  end
  if best then b:go(best.x, best.y) end
end
-- To where somebody who runs on as now can be met; the weaker ones run after them.
local function meet(b, o, half, most, by)
  local x, y, k = o.x, o.y, .25 + .75 * b.skill
  for _ = 1, 3 do
    local t = min(most, sqrt((x - b.p.x) ^ 2 + (y - b.p.y) ^ 2) / b.c.run) * k
    x, y = K.clamp(o.x + (o.vx or 0) * t, -half, half), K.clamp(o.y + (o.vy or 0) * t, -half, half)
  end
  local d = max(.3, sqrt((x - b.p.x) ^ 2 + (y - b.p.y) ^ 2))   -- through them, not braking in front
  return x + (x - b.p.x) / d * (by or 1), y + (y - b.p.y) / d * (by or 1)
end
function H.hotcase(b)
  local p, half, n = b.p, b.v.half - .8, A.num.hotcase
  local list, mine = carriers(b)
  mine = b:seen("mine", mine ~= nil, 450 * (1.2 - b.skill))
  if wedged(b, half) then return end
  if not b:every("plan", 330 - 230 * b.skill) then return end
  b.next = min(b.next, b.t + 330 - 230 * b.skill)
  if mine then
    local has = {}
    for _, o in ipairs(list) do has[o] = true end
    local o = b:hunt(b:others(function(q) return not has[q] end), function(q)   -- who is easy to get: near, not on the run, in a corner
      local d = b:dist(q)
      local off = ((q.vx or 0) * (q.x - p.x) + (q.vy or 0) * (q.y - p.y)) / max(.5, d)
      return d + (off * n.off - (max(abs(q.x), abs(q.y)) > half - 4 and n.edge or 0)) * b.skill
    end)
    if o then b:go(meet(b, o, half, n.ahead)) end
    return
  end
  b.prey = nil
  local c, d = b:nearest(list)
  if not c or d > n.calm then return wander(b, half * .6) end
  local others = b:others()
  escape(b, list, half, n, function(x, y)   -- somebody else nearer to it is the best shield
    local w = 0
    for _, q in ipairs(list) do
      local far = sqrt((x - q.x) ^ 2 + (y - q.y) ^ 2)
      for _, o in ipairs(others) do if o ~= q and dist(o, q) < far - 1 then w = w + n.shield; break end end
    end
    return w
  end)
end
function H.crown(b)
  local p, half, n = b.p, b.v.half - .8, A.num.crown
  if wedged(b, half) then return end
  if not b:every("plan", 330 - 230 * b.skill) then return end
  b.next = min(b.next, b.t + 330 - 230 * b.skill)
  local list, mine = carriers(b)
  if b:seen("mine", mine ~= nil, 350) and mine then return escape(b, b:others(), half, n) end
  if list[1] then
    local o, rank = list[1], 1
    for _, q in ipairs(b:others()) do if q ~= o and dist(q, o) < b:dist(o) then rank = rank + 1 end end
    if rank <= 3 then return b:go(meet(b, o, half, n.ahead)) end
    -- Not all of them behind the same back: the others cut off the way through the middle.
    return b:go(o.x * n.mid + (o.vx or 0) * n.cut + b:rand(-2, 2), o.y * n.mid + (o.vy or 0) * n.cut + b:rand(-2, 2))
  end
  for _, k in pairs(b.v.marks) do if not k.session and k.kind == "beacon" then
    local d = max(.3, b:dist(k))
    b:go(k.x + (k.x - p.x) / d + b:rand(-.4, .4), k.y + (k.y - p.y) / d + b:rand(-.4, .4))
  end end
end
function H.flagrun(b)
  local p, v, m, n = b.p, b.v, b.m, A.num.flagrun
  local half = v.half - .8
  local flag, own, goal
  for _, k in pairs(v.marks) do if k.kind == "beacon" then flag = k elseif k.colour == p.colour then own = k elseif k.kind == "ring" then goal = k end end
  if not flag or not own or not goal then return end
  local o
  for _, q in ipairs(b.r.players) do if q.session == flag.session and q.alive and q.x then o = q end end
  o = b:seen("who", o or false, 250 + 350 * (1 - b.skill))   -- who has it now?
  if o and not o.x then o = false end
  local foes, mates = b:foes(), b:others(function(q) return q.team == p.team end)
  -- A push: at whoever has the flag always, else at who is in the way of ours or at the flag before one.
  if o ~= p and b:every("push", 820) then
    local f, d = b:nearest(foes)
    if o and o.team ~= p.team and b:dist(o) < n.reach then f, d = o, b:dist(o) end
    local worth = f and (f == o and .5 + .5 * b.skill or o and o.team == p.team and dist(f, o) < 6 and .2 + .6 * b.skill or not o and dist(f, flag) < 4 and .15 + .5 * b.skill or .1 * b.c.pushy)
    v.pushed = v.pushed or {}   -- who has only just been on the ground is left alone, but for the flag
    if f and f ~= o and b.t - (v.pushed[f] or -1e9) < n.peace then worth = 0 end
    if f and d < n.reach and b:chance(worth) then b:shove(f); v.pushed[f] = b.t elseif f then m.push = b.t + 160 end
  end
  if wedged(b, half) then return end
  if not b:every("plan", 330 - 200 * b.skill) then return end
  b.next = min(b.next, b.t + 330 - 200 * b.skill)
  if o == p then
    local far = b:dist(goal)
    if far < 7 then return b:go(goal.x, goal.y) end
    local list = {}
    for _, q in ipairs(foes) do if b:dist(q) < n.fear and (q.y - p.y) * (goal.y - p.y) > -9 then list[#list + 1] = q end end
    if #list == 0 then return b:go(goal.x + b.c.side * min(3, far * .1), goal.y) end
    return escape(b, list, half, n, function(x, y) return (far - sqrt((x - goal.x) ^ 2 + (y - goal.y) ^ 2)) * n.home end)   -- past them, on towards the ring
  end
  local function rank(q) local k = 0; for _, a in ipairs(mates) do if dist(a, q) < b:dist(q) then k = k + 1 end end return k end
  -- Who keeps a place does so for a moment: when nobody comes, it goes there itself.
  local function idle()
    if (p.speed or 0) > 1 then m.kept = nil else m.kept = m.kept or b.t end
    if m.kept and b.t - m.kept > n.wait then m.join, m.kept = b.t + 4000, nil end
    return b.t < (m.join or 0)
  end
  if o and o.team ~= p.team then
    local x, y = meet(b, o, half, n.ahead, .6)
    if not idle() and rank(o) >= n.after then   -- enough of us at their heels: the others stand in the way to the ring
      x, y = o.x + (own.x - o.x) * n.guard + b.c.side * 2, o.y + (own.y - o.y) * n.guard
    end
    return b:go(K.clamp(x, -half, half), K.clamp(y, -half, half))
  elseif o then   -- ours has it: keep the nearest one off
    local f, e
    for _, q in ipairs(foes) do
      local d = dist(q, o) + b:dist(q) * .4
      for _, a in ipairs(mates) do if a ~= o and dist(a, q) < 2.5 then d = d + 4 end end
      if not e or d < e then f, e = q, d end
    end
    if f then b:go(meet(b, f, half, .7, .4)) end
    return
  end
  if idle() or rank(flag) < n.after then local d = max(.3, b:dist(flag)); return b:go(flag.x + (flag.x - p.x) / d * .8, flag.y + (flag.y - p.y) / d * .8) end
  b:go(flag.x + (own.x - flag.x) * .25 + b.c.side * 4, flag.y + (own.y - flag.y) * .25)
end

-- ---- shooting ---------------------------------------------------------------------------------------------------------------
local MELEE = {knife = true, machete = true}
local RANGE = {shotgun = 28, doubleshot = 28, smg = 55, microsmg = 55, rifle = 95, marksman = 130, revolver = 60, heavypistol = 60, pistol = 60}
-- The numbers of each game (test/search.lua, and see wheel.lua). Found by self-play and better on new seeds too: Gun Ladder won .64 against the
-- numbers set by hand, by caring less about being shot at; Last Stand .60. Not to be changed without test/levels.lua.
-- take: how much being shot at counts against shooting; hurt: how much more when hurt already; hide: how content one is out of sight;
-- stay: how much one wants away from where one has been for two seconds.
A.tune = A.tune or {}
local T = A.tune
T.ladder = {take = .257, hurt = .753, hide = 0, near = .00868, stick = 2.39, wounded = .5, far = 6.5, others = .75, open = .06, stay = .3}
T.clash = {take = .7, hurt = 1.5, hide = 0, near = .012, stick = 1.25, wounded = .5, far = 6.5, others = 1, open = .06, stay = .3}
T.laststand = {take = 3, hurt = 1.94, hide = 1, near = .012, stick = 1.25, wounded = .187, far = 3.38, others = .75, open = .06, stay = .3}
local function odds(aim, d) local a = .1 + .5 * aim; return d > 20 and a * 20 / d or a * (1.35 - .35 * d / 20) end   -- of a shot, roughly
-- Whom one knows about: who is in sight, and for a while where the others were seen last or shot from. Never where somebody is behind a wall.
local function known(b)
  local p, list = b.p, {}
  b.know = b.know or {}
  for _, o in ipairs(b:foes()) do
    local k, sees = b.know[o], b:sees(o)
    if sees or p.hurt_in == b.r and p.hurt_by == o and b.t - p.hurt_at < 400 then
      k = k or {o = o}
      b.know[o] = k
      k.x, k.y, k.vx, k.vy, k.t = o.x, o.y, o.vx or 0, o.vy or 0, b.t
    end
    if k and (k.at or o.placed) ~= o.placed then b.know[o], k = nil, sees and k or nil end   -- came back somewhere else
    if k then
      k.at, k.sees, k.off = o.placed, sees, b:dist(k)
      if b.t - k.t < 2000 + 4000 * b.skill then list[#list + 1] = k end
    end
  end
  table.sort(list, function(x, y) if x.off ~= y.off then return x.off < y.off end return x.o.pid < y.o.pid end)
  return list
end
-- Every place a second away is weighed: whom one could hit from there against who could hit back, more so when hurt.
function A.fight(b)
  local p, v, m, s = b.p, b.v, b.m, b.skill
  local t, half = T[b.r.def.id] or T.clash, v.half - 1.2
  local list = known(b)
  local reach = RANGE[p.armed] or 40
  if MELEE[p.armed or "knife"] then
    local o = list[1]
    if not o then b:shoot(nil); return wander(b, half) end
    b:shoot(o.sees and o.off < 4 and o.o or nil, .25 + .5 * s)
    if b:every("plan", 280) then if o.sees then b:go(ahead_of(b, o.o)) else b:go(o.x, o.y) end end
    if not o.sees and o.off < 1.5 then b.know[o.o] = nil end
    return
  end
  local function did(o) return o.hurt_in == b.r and o.hurts[p] and min(3, o.hurts[p] / 45) or 0 end
  local target, e
  for _, k in ipairs(list) do
    if k.sees and k.off < reach and not (k.o.fresh and b.t - k.o.fresh < 2500) then   -- nobody is shot at the moment they are back
      local w = odds(b:aim(), k.off) * (1 + t.wounded * did(k.o)) * (k.o == m.target and t.stick or 1)
      for _, x in ipairs(v.brains) do if x ~= b and x.last.shoot == k.o.session and x.p.alive then w = w * t.others end end
      if not e or w > e then target, e = k.o, w end
    end
  end
  m.target, b.prey = target, target
  local aimed = b:seen("target", target or false)
  if target and aimed == target then b:shoot(target, b:aim()) elseif b.last.shoot then b:shoot(nil) end
  if not b:every("plan", 160 + 520 * (1 - s)) then return end
  if #list == 0 then
    if b.to and b:dist(b.to) > 1.5 and not b:every("roam", 5000) then return end
    for _ = 1, 6 do
      local x, y = b:rand(-half, half) * .85, b:rand(-half, half) * .85
      if b:dist({x = x, y = y}) > 8 and not v:blocked(x, y, p.z, .5) and v:under(x, y, p.z) then return b:go(x, y) end
    end
    return
  end
  local hurt = 0
  if p.hurt_in == b.r then for _, n in pairs(p.hurts) do hurt = hurt + n / 200 end end
  local take = t.take * (1 + t.hurt * min(1, hurt)) * (1.3 - .6 * b.c.bold) * (.25 + .75 * s)
  local n, best, w = s > .7 and 14 or s > .35 and 10 or 7, nil, nil
  local turn = b:rand(0, 6.28)
  if not m.nest or b:dist(m.nest) > 2.5 then m.nest = {x = p.x, y = p.y, t = b.t} end   -- behind something is good, but nobody camps there
  local camps = b.t - m.nest.t > 2200
  for i = 0, n do
    local far = i == 0 and 0 or i % 2 == 0 and 3 or t.far
    local an = turn + i * 6.283 / n
    local x, y = p.x + sin(an) * far, p.y + cos(an) * far
    if i == n and m.spot then x, y = m.spot.x, m.spot.y end   -- where it was going already
    local q = abs(x) < half and abs(y) < half and v:under(x, y, p.z)
    if q and q.state == "normal" and not v:blocked(x, y, p.z, .5) then
      local at, hit, got, close = {x = x, y = y, z = p.z}, 0, 0, 99
      for j = 1, min(4, #list) do
        local k = list[j]
        local to = {x = k.x + K.clamp(k.vx, -5, 5) * .5, y = k.y + K.clamp(k.vy, -5, 5) * .5, z = p.z}
        local d = dist(at, to)
        close = min(close, d)
        local arm = k.o.armed
        if MELEE[arm] then got = got + (d < 7 and .6 * (1 - d / 7) or 0) end
        if not v:between(at, to) then
          if d < reach then hit = max(hit, odds(b:aim(), d) * (1 + t.wounded * did(k.o))) end
          if arm and not MELEE[arm] and d < (RANGE[arm] or 60) then
            local looks = abs((K.heading(to, at) - (k.o.heading or 0) + 540) % 360 - 180) < 30
            local side = far > 0 and abs(sin(an) * (to.y - y) - cos(an) * (to.x - x)) / max(1, d) or 0   -- across is harder to hit
            got = got + odds(.2, d) * (looks and 1 or .35) * (1 - .25 * side)
          end
        end
      end
      local c = hit - got * take - (hit == 0 and close * t.near * (1 - t.hide) or 0) + b:rand(0, .02 + .2 * (1 - s) ^ 2)
      if camps and dist(at, m.nest) < 2.5 then c = c - t.stay end
      if max(abs(x), abs(y)) > half - 7 then c = c - t.open * (t.hide > 0 and 1 or .3) end
      if not w or c > w then best, w = at, c end
    end
  end
  m.spot = best
  if best then b:go(best.x, best.y) end
end
H.ladder, H.clash = A.fight, A.fight
function H.laststand(b)
  if A.save(b, 24) then return end
  if b.p.armed then return A.fight(b) end
  -- Without a weapon still: behind something, away from the others.
  if not b:every("plan", 1500) then return end
  local best, e
  for _, q in ipairs(b.v.cover) do
    if q.z < 5 and max(abs(q.x), abs(q.y)) < b.v.half - 3 then
      local w = b:dist(q) + b:rand(0, 6)
      for _, o in ipairs(b:others()) do w = w + 30 / max(2, dist(o, q)) end
      if not e or w < e then best, e = q, w end
    end
  end
  if best then local l = max(.1, sqrt(best.x ^ 2 + best.y ^ 2)); b:go(best.x + best.x / l * 1.9, best.y + best.y / l * 1.9) else wander(b, b.v.half * .7) end
end
function H.outbreak(b)
  local p, half, n = b.p, b.v.half - 1.2, A.num.outbreak
  local list = b:foes()
  local turn = 330 - 210 * b.skill
  if p.armed == "machete" then
    if wedged(b, half) then return end
    if not b:every("plan", turn) then return end
    b.next = min(b.next, b.t + turn)
    -- The nearest, but not all after the same one.
    local o, d = b:hunt(list, function(q) return b:dist(q) + (q.fresh and b.t - q.fresh < 2000 and 15 or 0) end)
    if not o then b:shoot(nil); return wander(b, half) end
    b:shoot(d < 4 and o or nil, .25 + .5 * b.skill)
    return b:go(meet(b, o, half, n.ahead))
  end
  local o, d = b:nearest(list)
  if not o then b:shoot(nil); return wander(b, half * .8) end
  -- Shooting makes slow: at who comes near enough to be hit, and not any more when running is all that helps.
  local target
  if p.armed then
    local e
    for _, q in ipairs(list) do local f = b:dist(q); if f < n.open and f > n.run * b.skill and b:sees(q) and (not e or f < e) then target, e = q, f end end
  end
  local aim = b:seen("target", target or false)
  if target and aim == target then b:shoot(target, b:aim()) elseif b.last.shoot then b:shoot(nil) end
  if wedged(b, half) then return end
  if d > n.calm then return wander(b, half * .6) end
  if b:every("flee", turn) then b.next = min(b.next, b.t + turn); escape(b, list, half, n) end
end

-- ---- cars (more of them: wheel.lua) -------------------------------------------------------------------------------------------------------------------
function H.pindown(b)
  local p, v, m, n = b.p, b.v, b.m, A.num.pindown
  if not b:every("plan", 300 - 200 * b.skill) then return end
  b.next = min(b.next, b.t + 300 - 200 * b.skill)
  local foes, half = b:foes(), v.half - 4
  local h, speed = rad(p.heading or 0), p.speed or 0
  local fast = 13 + 6 * b.skill
  -- Nose against something: back, then round.
  if speed > 1.5 or not b.to then m.stands = nil else m.stands = m.stands or b.t end
  if m.stands and b.t - m.stands > 700 + 600 * (1 - b.skill) then m.back, m.stands = b.t + 900, nil end
  if b.t < (m.back or 0) then return b:go(p.x - sin(h) * 7, p.y - cos(h) * 7, {mps = 8}) end
  if p.colour ~= "cyan" then
    local o, d = b:hunt(foes)
    if not o then return b:go(0, 0, {mps = 8}) end
    local x, y, k = o.x, o.y, .3 + .7 * b.skill
    for _ = 1, 3 do
      local t = min(n.ahead, sqrt((x - p.x) ^ 2 + (y - p.y) ^ 2) / 15) * k
      x, y = K.clamp(o.x + (o.vx or 0) * t, -half, half), K.clamp(o.y + (o.vy or 0) * t, -half, half)
    end
    if v:blocked(p.x + sin(h) * 6, p.y + cos(h) * 6, p.z, 1.3) then   -- something in front: round it on the side where they are
      local side = (x - p.x) * cos(h) - (y - p.y) * sin(h) > 0 and 1 or -1
      return b:go(p.x + sin(h + side * .9) * 9, p.y + cos(h + side * .9) * 9, {mps = 11})
    end
    -- Beside a car that is slow, not through it: a hit only pushes it on.
    return b:go(x, y, {mps = d < n.beside and max(5, (o.speed or 0) + 2) or fast})
  end
  local best, e
  for k = -6, 7 do
    local a = h + k * .4488
    local dx, dy = sin(a), cos(a)
    local x, y = K.clamp(p.x + dx * 16, -half, half), K.clamp(p.y + dy * 16, -half, half)
    local free = 12
    for d = 4, 12, 4 do if v:blocked(p.x + dx * d, p.y + dy * d, p.z, 1.3) then free = d - 4; break end end
    local w = sqrt((x - p.x) ^ 2 + (y - p.y) ^ 2) * n.room - abs(k) * (speed > 6 and n.turn or n.turn * .4) + free * n.free + b:rand(0, n.guess * (1.1 - b.skill))
    for _, o in ipairs(foes) do
      local ox, oy = o.x + (o.vx or 0) * .7 * b.skill, o.y + (o.vy or 0) * .7 * b.skill
      w = w - n.fear / max(3, sqrt((ox - x) ^ 2 + (oy - y) ^ 2)) - n.fear * .65 / max(3, sqrt((ox - p.x - dx * 7) ^ 2 + (oy - p.y - dy * 7) ^ 2))
    end
    w = w - max(0, abs(x) + abs(y) - half * 1.3) * n.corner
    if not e or w > e then best, e = {x, y}, w end
  end
  b:go(best[1], best[2], {mps = fast})
end

return A
