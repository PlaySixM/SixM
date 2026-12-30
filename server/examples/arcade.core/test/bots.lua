-- Simple players for the simulated matches, one way of thinking for each game. They see what a player sees: pieces, marks, the HUD.
-- `skill` from 0 to 1: how fast they react, how often they are right.
local B = {}
local sqrt, abs, max, min = math.sqrt, math.abs, math.max, math.min
local function dist(a, b) return sqrt((a.x - b.x) ^ 2 + (a.y - b.y) ^ 2) end
local OK = {normal = true}

local function sit(w, a, b, at)   -- where to stand on a piece: not always its middle
  local m = b.memory
  if m.sit ~= at.id then m.sit, m.ox, m.oy = at.id, (w:rnd() - .5) * 1.6, (w:rnd() - .5) * 1.6 end
  b.tx, b.ty = at.x + m.ox, at.y + m.oy
end
local function every(w, b, key, ms)
  local m = b.memory
  if (m[key] or 0) > w:now() then return false end
  m[key] = w:now() + ms * (.85 + .3 * w:rnd())
  return true
end
local function others(a, b)
  local l = {}
  for _, o in pairs(a.players) do if o ~= b and not o.dead and not o.spectating and not o.fall then l[#l + 1] = o end end
  table.sort(l, function(x, y) return x.serial < y.serial end)
  return l
end
local function nearest(b, list) local best, d; for _, o in ipairs(list) do local e = dist(b, o); if not d or e < d then best, d = o, e end end return best, d end
local function pieces(a) if a.sorted ~= a.pieces then a.sorted, a.list = a.pieces, {}; for _, p in pairs(a.pieces) do a.list[#a.list + 1] = p end; table.sort(a.list, function(x, y) return x.id < y.id end) end return a.list end
local function wall_of(a)
  if a.wall_for ~= a.pieces then
    a.wall_for, a.wall = a.pieces, 0
    for _, p in ipairs(pieces(a)) do if p.kind == "slab" or p.kind == "floor" then a.wall = max(a.wall, abs(p.x) + (p.kind == "slab" and 4 or 8)) end end
    a.wall = a.wall - 1
  end
  return a.wall
end
-- Off a piece that is about to go: to the nearest one that stays, nearer the middle first.
local function save(w, a, b, reach)
  local here = a.pieces[b.piece or 0]
  if not here or OK[here.state] and #here.todo == 0 then return false end
  if not every(w, b, "save", 300 - 150 * b.skill) then return b.memory.saving end
  local best, v
  for _, p in ipairs(pieces(a)) do
    if (p.kind == "tile" or p.kind == "slab") and w:solid(p) and OK[p.state] and #p.todo == 0 and abs(p.z - b.z) < 1 then
      local e = dist(b, p) + sqrt(p.x * p.x + p.y * p.y) * .15 + w:rnd() * 2 * (1 - b.skill)
      if dist(b, p) < (reach or 60) and (not v or e < v) then best, v = p, e end
    end
  end
  if best then b.memory.sit = nil; sit(w, a, b, best) end
  b.memory.saving = best ~= nil
  return best ~= nil
end
local function wander(w, b, half)
  if every(w, b, "wander", 1800) then b.tx, b.ty = (w:rnd() * 2 - 1) * half, (w:rnd() * 2 - 1) * half end
end
local function hop_low(w, a, b)   -- jump over a low beam that comes
  if b.hop and w:now() < b.hop + 250 then return end
  for _, p in ipairs(a.moving) do
    if p.kind == "beam" and w:solid(p) and p.motions and p.motions[1] then
      local q = w:pose(p)
      local m = p.motions[1]
      local c, s = math.cos(math.rad(q.yaw)), math.sin(math.rad(q.yaw))
      local dx, dy = b.x - q.x, b.y - q.y
      local lx, ly = dx * c + dy * s, -dx * s + dy * c
      if abs(lx) < 6.4 and abs(ly) < 5 and q.z <= b.z + 1.2 then
        local v                                     -- how fast its line comes at the bot
        if m.type == "spin" then
          local r = m.pivot and sqrt(b.x * b.x + b.y * b.y) or abs(lx)
          local toward = ly * m.rate * (m.pivot and 1 or lx >= 0 and 1 or -1) > 0
          v = toward and math.rad(abs(m.rate)) * r or 0
        else v = 9 end
        if v > .3 and abs(ly) / v < .32 then
          if b.memory.beam ~= p.id or (b.memory.beam_at or 0) < w:now() - 900 then
            b.memory.beam, b.memory.beam_at = p.id, w:now()
            if w:rnd() < .925 + .07 * b.skill then b.hop = w:now() + 600 end
          end
        end
      end
    end
  end
end

function B.trapdoor(w, a, b)
  local here = a.pieces[b.piece or 0]
  if b.piece == b.memory.on and not every(w, b, "look", 450 - 250 * b.skill) then return end
  b.memory.on = b.piece
  if not here then return end
  local best, v
  local step = here.kind == "slab" and 8 or 4
  for _, p in ipairs(pieces(a)) do
    if p.kind == here.kind and p ~= here and p.state == "normal" and abs(p.z - b.z) < 1 then
      local d = dist(b, p)
      if d < step * 3 then
        local free = 0
        for i = -1, 1 do for j = -1, 1 do
          local _, q = w:ground(a, p.x + i * step, p.y + j * step, p.z - .2, p.z + .2)
          if q and q.state == "normal" then free = free + 1 end
        end end
        local e = free * 1.0 - d * .8 + w:rnd() * 4 * (1.15 - b.skill)
        if not v or e > v then best, v = p, e end
      end
    end
  end
  if best then sit(w, a, b, best) end
end
B.carfloor = B.trapdoor

function B.callout(w, a, b)
  local m = b.memory
  if a.banner_at ~= m.heard and a.banner and a.banner.colour then
    m.heard, m.go = a.banner_at, w:now() + b.ping + 250 + 500 * (1.1 - b.skill) * w:rnd()
    m.want = w:rnd() < .985 + .012 * b.skill and a.banner.colour or "coral"
  end
  b.wants_shove = w:rnd() < .02
  if m.go and w:now() >= m.go then
    m.go = nil
    local best, d
    for _, p in ipairs(pieces(a)) do if p.kind == "tile" and p.colour == m.want and w:solid(p) then local e = dist(b, p); if not d or e < d then best, d = p, e end end end
    if best then
      -- To its near edge, that is quickest.
      local k = max(0, (d - 1.5) / max(d, .1))
      b.tx, b.ty, m.still = b.x + (best.x - b.x) * k, b.y + (best.y - b.y) * k, w:now() + 5000
    end
  elseif not m.go and w:now() > (m.still or 0) then
    local here = a.pieces[b.piece or 0]
    if here and here.colour ~= "dark" then b.tx, b.ty = here.x, here.y end
  end
end

function B.paint(w, a, b)
  local m = b.memory
  if m.goal and a.pieces[m.goal].colour ~= b.colour and dist(b, a.pieces[m.goal]) > .8 and not every(w, b, "re", 2500) then return end
  local best, v
  for _, p in ipairs(pieces(a)) do
    if p.colour ~= b.colour then
      local e = dist(b, p) * (.6 + b.skill * .6) + w:rnd() * 7 * (1.15 - b.skill) - (p.colour == "amber" and 8 or 0)
      if not v or e < v then best, v = p, e end
    end
  end
  if best then m.goal = best.id; b.tx, b.ty = best.x, best.y end
end

local answers
function B.quiz(w, a, b)
  if not answers then answers = {}; for _, q in ipairs(dofile("data/questions.lua")) do answers[q[2]] = q[3] end end
  local m, q = b.memory, b.hud.goal and b.hud.goal.title
  local shown
  for _, r in ipairs(b.hud.board and b.hud.board.rows or {}) do shown = shown or r.name == answers[q] end
  if not q or not shown then return end   -- the board comes a moment after the question
  if m.q ~= q then
    m.q, m.think = q, w:now() + b.ping + 1500 + 3500 * (1.2 - b.skill) * w:rnd()
    m.knows = w:rnd() < .25 + .6 * b.skill
  elseif m.think and w:now() >= m.think then
    m.think = nil
    local rows = b.hud.board.rows
    local pick = rows[1 + math.floor(w:rnd() * 4)]
    if m.knows then for _, r in ipairs(rows) do if r.name == answers[q] then pick = r end end end
    local list = {}
    for _, p in ipairs(pieces(a)) do if p.colour == pick.colour then list[#list + 1] = p end end
    local p = nearest(b, list)
    if p then b.tx, b.ty = p.x + (p.x > 0 and .5 or -.5), p.y + (p.y > 0 and .5 or -.5) end
  end
end

function B.glass(w, a, b)
  -- The next row in front: a green pane, or the one next to a broken one, or a guess.
  local m = b.memory
  b.careful = true
  local here = a.pieces[b.piece or 0]
  if m.pane and here and here.id == m.pane then m.pane = nil end
  if m.pane and w:solid(a.pieces[m.pane]) and w:now() < m.till then return end
  local rows, first = {}, nil
  for _, p in ipairs(pieces(a)) do
    if p.kind == "glass" and p.y > b.y + 1.2 and (not first or p.y < first + .5) and abs(p.x - b.x) < (here and here.kind == "glass" and 4 or 9) then
      if not first or p.y < first - .5 then rows, first = {}, p.y end
      rows[#rows + 1] = p
    end
  end
  if not first then b.tx, b.ty = b.x, b.y + 6; return end
  if here and here.kind == "glass" and not every(w, b, "think", 900 * (1.3 - b.skill)) then return end
  local best, v
  for _, p in ipairs(rows) do
    if w:solid(p) then
      local mate = nil
      for _, q in ipairs(rows) do if q ~= p and abs(q.x - p.x) < 3.3 then mate = q end end
      local e = abs(p.x - b.x) * .2 + w:rnd() - (p.colour == "lime" and 8 or 0) - (mate and not w:solid(mate) and 8 or 0)
      -- Wait for somebody else to try, for a while.
      if not v or e < v then best, v = p, e end
    end
  end
  if best then
    m.pane, m.till = best.id, w:now() + 2500
    if here and here.kind ~= "glass" and abs(best.x - b.x) > 1 then b.tx, b.ty, m.pane = best.x, b.y < best.y - 2.8 and best.y - 2.5 or b.y, nil; return end
    b.tx, b.ty = best.x, best.y
  end
end

function B.ringout(w, a, b)
  if save(w, a, b) then b.wants_shove = false; return end
  if not every(w, b, "think", 500 - 250 * b.skill) then return end
  local o, d = nearest(b, others(a, b))
  b.wants_shove = true
  if o and d < 12 and w:rnd() < .75 then
    -- From the middle's side, so that the push goes out.
    local r = max(.1, sqrt(o.x * o.x + o.y * o.y))
    local k = min(1.2, d * .5) * b.skill
    b.tx, b.ty = o.x - o.x / r * k, o.y - o.y / r * k
  else b.tx, b.ty = b.x * .4, b.y * .4 end
end

function B.beam(w, a, b)
  hop_low(w, a, b)
  if save(w, a, b, 14) then return end
  local wall
  for _, p in ipairs(a.moving) do if p.kind == "wall" and w:solid(p) then wall = p end end
  if not every(w, b, "think", 400) then return end
  local r = max(.5, sqrt(b.x * b.x + b.y * b.y))
  local want = r
  local reach = 0
  for _, p in ipairs(pieces(a)) do if p.kind == "tile" and p.z == 0 and p.state == "normal" and #p.todo == 0 then reach = max(reach, max(abs(p.x), abs(p.y)) + 1) end end
  if wall then
    local q = w:pose(wall)
    local at = sqrt(q.x * q.x + q.y * q.y)
    if abs(r - at) < 2.8 and w:rnd() < .8 + .2 * b.skill then want = at + 3.2 <= reach and (r >= at or at - 3.2 < 2.8) and at + 3.3 or at - 3.3 end
  end
  want = max(3.1, min(reach, want))
  b.tx, b.ty = b.x / r * want, b.y / r * want
end

function B.gaps(w, a, b)
  hop_low(w, a, b)
  -- The walls that are nearest and still coming.
  local row, way, eta, along
  for _, p in ipairs(a.moving) do
    if p.kind == "wall" and w:solid(p) and p.motions and p.motions[1] and p.motions[1].by then
      local by = p.motions[1].by
      local q = w:pose(p)
      local x = abs(by.x) > 1
      local to = x and (b.x - q.x) * (by.x > 0 and 1 or -1) or not x and (b.y - q.y) * (by.y > 0 and 1 or -1)
      if to > -.6 then
        if not eta or to < eta - .5 then row, eta, along = {}, to, x end
        if to < eta + .5 then row[#row + 1] = x and q.y or q.x end
      end
    end
  end
  if save(w, a, b, 14) then return end
  if not row then if every(w, b, "c", 1500) then b.tx, b.ty = b.x * .5, b.y * .5 end return end
  if not every(w, b, "think", 260) then return end
  table.sort(row)
  local gap
  for i = 1, #row - 1 do if row[i + 1] - row[i] > 4.6 then gap = (row[i] + row[i + 1]) / 2 end end
  gap = gap or (row[1] > 0 and row[1] - 3 or row[#row] + 3)
  if b.memory.gap ~= gap then b.memory.gap, b.memory.see, b.memory.off = gap, w:now() + 200 + 500 * (1.1 - b.skill), (w:rnd() - .5) * (1.7 - 1.0 * b.skill) end
  if w:now() < b.memory.see then return end
  if along then b.tx, b.ty = b.x * .9, gap + b.memory.off else b.tx, b.ty = gap + b.memory.off, b.y * .9 end
end

function B.skyline(w, a, b)
  b.careful = false
  hop_low(w, a, b)
  local here = a.pieces[b.piece or 0]
  if not here or b.air then return end
  if not every(w, b, "think", 250 + 250 * (1 - b.skill)) then return end
  -- The solid piece that is ahead and can be reached; wait on a slider's edge until it is there.
  if b.panes ~= a.pieces then b.panes, b.broken, b.tried = a.pieces, {}, nil end   -- which panes broke is known after a fall too
  if b.tried and not w:solid(a.pieces[b.tried]) then b.broken[b.tried] = true end
  local best, v
  local SZ = {tile = {2, 2}, pillar = {.5, .5}, beam = {.4, 6}, ramp = {2, 3.76}, glass = {1, 1}}
  local hs = SZ[here.kind]
  local hq = w:pose(here)
  if here.kind == "beam" and b.y < hq.y + hs[2] - .8 then b.tx, b.ty = hq.x, hq.y + hs[2] - .4; return end   -- to its end first
  for _, p in ipairs(pieces(a)) do
    local s = SZ[p.kind]
    if s and p ~= here and w:solid(p) and not (p.kind == "beam" and p.is_moving) then
      local q = w:pose(p)
      local ahead = (q.y + s[2]) - (hq.y + hs[2])
      local gap = q.y - s[2] - b.y
      if ahead > .3 and gap < 5.2 and q.y + s[2] < b.y + 20 and q.z - b.z < 2.2 then
        local side = max(0, abs(q.x - b.x) - s[1])
        local e = side * 1.2 + max(0, gap) + (p.colour == "dark" and 50 or 0) + w:rnd() * (p.kind == "glass" and 3 or .5) - (b.broken[p.id] and w:rnd() < b.skill and -20 or 0)
        if not v or e < v then best, v = p, e end
      end
    end
  end
  if not best then b.tx, b.ty = b.x, b.y + 3; return end
  local q, s = w:pose(best), SZ[best.kind]
  if best.is_moving and abs(q.x - b.x) > 1.6 then b.tx, b.ty = min(hq.x + hs[1] - .4, max(hq.x - hs[1] + .4, q.x)), min(b.y + .5, hq.y + hs[2] - .4); return end
  -- First beside it, then straight over.
  if abs(q.x - b.x) > s[1] * .5 + .2 and hs[1] > 1.1 and b.y < hq.y + hs[2] - .8 then 
    b.tx, b.ty = q.x, b.y
    if not w:ground(a, b.x + (q.x > b.x and 1 or -1), b.y, b.z - .3, b.z + .3) then b.tx, b.ty = b.x, b.y + 1.5 end
  else
    if best.kind == "glass" then b.tried = best.id end
    b.tx, b.ty = q.x, min(q.y + s[2] - .3, max(best.kind == "beam" and q.y - s[2] + .5 or q.y, b.y + 2.5))
  end
end

function B.tide(w, a, b)
  b.careful = true
  local m = b.memory
  if m.path then
    local p = m.path[1]
    b.tx, b.ty = p.x, p.y
    if dist(b, p) < .5 then table.remove(m.path, 1); if #m.path == 0 then m.path = nil end end
    if m.path and w:now() < m.path_till then return end
    m.path = nil
  end
  if not every(w, b, "think", 500) then return end
  local level = math.floor((b.z + .6) / 3) * 3
  local best, d, kind
  for _, p in ipairs(pieces(a)) do
    if w:solid(p) and p.z > level and p.z < level + 3 and (p.kind == "ramp" or p.kind == "glass" and p.z < level + 1.5 and b.skill > .75) then
      local e = dist(b, p) - (p.kind == "glass" and 4 or 0)
      if not d or e < d then best, d = p, e end
    end
  end
  if not best then   -- the top: stay on plates that stay
    if not save(w, a, b, 12) and every(w, b, "roam", 2500) then
      local l = {}
      for _, p in ipairs(pieces(a)) do if p.kind == "tile" and w:solid(p) and abs(p.z - b.z) < 1 and #p.todo == 0 then l[#l + 1] = p end end
      if #l > 0 then local p = l[1 + math.floor(w:rnd() * #l)]; b.tx, b.ty = p.x, p.y end
    end
    return
  end
  if best.kind == "ramp" then
    local yaw = math.rad(best.yaw or 0)
    local ux, uy = -math.sin(yaw), math.cos(yaw)     -- up the ramp
    m.path = {{x = best.x - ux * 4.6, y = best.y - uy * 4.6}, {x = best.x, y = best.y}, {x = best.x + ux * 4.6, y = best.y + uy * 4.6}}
    m.path_till = w:now() + 9000
    -- Not across the ramp from the side.
    local side = (b.x - best.x) * uy - (b.y - best.y) * ux
    local along = (b.x - best.x) * ux + (b.y - best.y) * uy
    if along > -4 and abs(side) < 12 then
      local s = side >= 0 and 1 or -1
      if best.x * uy * s - best.y * ux * s + 4 > 9 then s = -s end
      table.insert(m.path, 1, {x = best.x - ux * 4.6 + uy * 4 * s, y = best.y - uy * 4.6 - ux * 4 * s})
    end
  else
    local two
    for _, p in ipairs(pieces(a)) do if p.kind == "glass" and p.z > best.z and p.z < best.z + 1.5 and dist(p, best) < 3 then two = p end end
    if two then
      local ux, uy = two.x - best.x, two.y - best.y
      local l = sqrt(ux * ux + uy * uy)
      ux, uy = ux / l, uy / l
      m.path = {{x = best.x - ux * 2, y = best.y - uy * 2}, {x = best.x, y = best.y}, {x = two.x, y = two.y}, {x = two.x + ux * 3, y = two.y + uy * 3}}
      m.path_till = w:now() + 7000
    end
  end
end

function B.tilt(w, a, b)
  if not every(w, b, "think", 400 - 200 * b.skill) then return end
  local f = a.pieces[1]
  local q = w:pose(f)
  local steep = sqrt(q.pitch ^ 2 + q.roll ^ 2)
  if steep > 14 + 8 * (1 - b.skill) * w:rnd() * 2 then
    -- Up the slope.
    local ux, uy = -q.roll / steep, q.pitch / steep
    b.tx, b.ty = max(-7, min(7, b.x + ux * 5)), max(-7, min(7, b.y + uy * 5))
    return
  end
  local best, d
  for _, m in pairs(a.marks) do if m.kind == "ring" then local e = dist(b, m) + w:rnd(); if not d or e < d then best, d = m, e end end end
  if best and d < 9 then b.tx, b.ty = best.x, best.y else b.tx, b.ty = b.x * .5, b.y * .5 end
end

local function run_from(w, b, o, half)
  local best, v
  for k = 0, 7 do
    local an = k / 8 * 6.283
    local x, y = b.x + math.sin(an) * 6, b.y + math.cos(an) * 6
    x, y = max(-half, min(half, x)), max(-half, min(half, y))
    local e = sqrt((x - o.x) ^ 2 + (y - o.y) ^ 2) + sqrt((x - b.x) ^ 2 + (y - b.y) ^ 2) * .3 + w:rnd() * 3 * (1.1 - b.skill)
    if not v or e > v then best, v = {x, y}, e end
  end
  b.tx, b.ty = best[1], best[2]
end
local function has(b, title) return b.memory.has end
local function chase_game(have)
  return function(w, a, b)
    local half = wall_of(a)
    b.wall = half
    if not every(w, b, "think", 350 - 200 * b.skill) then return end
    -- Who carries: the beacon marks are over their heads.
    local carriers, mine = {}, false
    for _, m in pairs(a.marks) do
      if m.session then
        local o = a.players[m.session]
        if o == b then mine = true elseif o and not o.dead and not o.spectating then carriers[#carriers + 1] = o end
      end
    end
    local o, d = nearest(b, others(a, b))
    if have == "bad" then
      if mine and o then b.tx, b.ty = o.x, o.y
      else local c, e = nearest(b, carriers); if c and e < 14 then run_from(w, b, c, half) else wander(w, b, half * .8) end end
    else
      if mine and o then run_from(w, b, o, half)
      elseif carriers[1] then b.tx, b.ty = carriers[1].x, carriers[1].y
      else b.tx, b.ty = 0, 0; for _, m in pairs(a.marks) do b.tx, b.ty = m.x, m.y end end
    end
  end
end
B.hotcase, B.crown = chase_game("bad"), chase_game("good")

function B.lastspace(w, a, b)
  local m = b.memory
  b.wall = nil
  local half = wall_of(a) - 6
  local open = {}
  for id, k in pairs(a.marks) do if k.kind == "ring" and k.colour == "lime" then open[#open + 1] = k end end
  if #open > 0 then
    table.sort(open, function(x, y) return x.id < y.id end)
    m.see = m.see or w:now() + b.ping + 200 + 700 * (1.1 - b.skill) * w:rnd()
    if w:now() < m.see then return end
    b.wall = half + 5
    local k, d = nearest(b, open)
    b.tx, b.ty = k.x, k.y
    b.pace = d < 6 and .5 or .85 + .15 * b.skill
  else
    m.see, b.pace, b.wall = nil, 1, half + 5
    if every(w, b, "turn", 900) then
      local an = math.atan(b.x, b.y) + .8
      b.tx, b.ty = math.sin(an) * half * .6, math.cos(an) * half * .6
    end
  end
end

function B.derby(w, a, b)
  local here = a.pieces[b.piece or 0]
  if here and (here.state ~= "normal" or #here.todo > 0) then if save(w, a, b, 40) then return end end
  if not every(w, b, "think", 500 - 250 * b.skill) then return end
  local reach = 0
  for _, p in ipairs(pieces(a)) do if p.state == "normal" and #p.todo == 0 then reach = max(reach, abs(p.x) + 3) end end
  b.wall = b.skill > .4 and w:rnd() < .8 + .2 * b.skill and reach or nil
  local o = nearest(b, others(a, b))
  if o and (b.memory.run or 0) < w:now() then
    b.tx, b.ty = o.x, o.y
    if dist(o, b) < 3.5 then b.memory.run = w:now() + 1500; b.tx, b.ty = (w:rnd() * 2 - 1) * reach * .8, (w:rnd() * 2 - 1) * reach * .8 end
  end
end

local function shooter(w, a, b)
  b.wall = wall_of(a)
  if save(w, a, b) then return end
  if not every(w, b, "think", 700) then return end
  local list = {}
  for _, o in ipairs(others(a, b)) do if not o.team or o.team ~= b.team then list[#list + 1] = o end end
  local o, d = nearest(b, list)
  local melee = b.weapons and b.weapons[1] and b.weapons[1].ammo == 0
  if o and (melee or d > 14) then b.tx, b.ty = o.x, o.y
  elseif o then b.tx, b.ty = b.x + (w:rnd() - .5) * 10, b.y + (w:rnd() - .5) * 10
  else wander(w, b, b.wall * .8) end
end
B.ladder, B.clash, B.laststand = shooter, shooter, shooter
function B.outbreak(w, a, b)
  b.wall = wall_of(a)
  if not every(w, b, "think", 350) then return end
  local list = {}
  for _, o in ipairs(others(a, b)) do if o.team ~= b.team then list[#list + 1] = o end end
  local o, d = nearest(b, list)
  if o and b.team == 2 then b.tx, b.ty = o.x, o.y; b.pace = 1.05
  elseif o and d < 12 then run_from(w, b, o, b.wall); b.pace = 1
  else wander(w, b, b.wall * .8) end
end

-- ---- the second ten -------------------------------------------------------------------------------------------------------
function B.freeze(w, a, b)
  local m = b.memory
  local light
  for _, p in ipairs(pieces(a)) do if p.kind == "wall" then light = p.colour; break end end
  if b.light ~= light then b.light, b.see = light, w:now() + b.ping + 220 + 420 * (1.15 - b.skill) * w:rnd(); b.greedy = w:rnd() < .1 * (1.2 - b.skill) end
  if w:now() < (b.see or 0) then return end
  if light == "coral" and not b.greedy then b.tx = nil; return end
  local here = a.pieces[b.piece or 0]
  if not here then return end
  -- Round the holes: the plate in front, or the one beside it.
  if m.goal and dist(b, m.goal) > (b.solid and 1.2 or .6) and m.goal.y > b.y - .5 then b.tx, b.ty = m.goal.x, m.goal.y + (b.solid and 1.4 or 0); return end   -- no braking on every plate
  local best, v
  for _, p in ipairs(pieces(a)) do
    if p.kind == "tile" and p.y > here.y + 2 and p.y < here.y + 6 then local e = abs(p.x - b.x) + w:rnd(); if not v or e < v then best, v = p, e end end
  end
  if best then m.goal = {x = best.x + (w:rnd() - .5) * 2, y = best.y}; b.tx, b.ty = m.goal.x, m.goal.y end
end

-- What a player knows of the field: the signs, the holes, what the scan showed. Reading all of it is what skill means here.
function B.minefield(w, a, b)
  b.careful = true
  local m = b.memory
  if a.map_of ~= a.pieces then a.map_of, a.map = a.pieces, {}; for _, p in ipairs(pieces(a)) do a.map[p.x // 1 * 1000 + p.y // 1] = p end end
  if b.field ~= a.pieces then b.field, b.know, b.shown = a.pieces, {}, nil end
  local function at(x, y) return a.map[x // 1 * 1000 + y // 1] end
  local here = a.pieces[b.piece or 0]
  if b.own and next(b.own) and not b.shown then
    b.shown = true
    for i = -2, 2 do for j = 1, 3 do local q = b.scan_at and at(b.scan_at.x + i * 4, b.scan_at.y + j * 4); if q and w:rnd() < .7 + .3 * b.skill then b.know[q] = "safe" end end end
    for _, k in pairs(b.own) do local q = at(k.x, k.y); if q and w:rnd() < .7 + .3 * b.skill then b.know[q] = "mine" end end
  end
  if m.next then
    b.tx, b.ty = m.next.x, m.next.y
    if dist(b, m.next) > .8 and w:now() < m.till then return end
    m.next = nil
  end
  if b.frozen or not here or not every(w, b, "think", 120 + 350 * (1.1 - b.skill)) then return end
  local function mine_at(q) return not w:solid(q) end
  local function risk(q)
    if q.colour ~= "base" then return 0 end
    if b.know[q] == "safe" then return 0 elseif b.know[q] == "mine" then return .97 end
    local most, least = nil, 1
    for i = -1, 1 do for j = -1, 1 do
      local o = at(q.x + i * 4, q.y + j * 4)
      local n = o and o ~= q and (o.colour == "lime" and 0 or o.colour == "amber" and 1 or o.colour == "coral" and 2.6)
      if n and w:rnd() < .25 + .75 * b.skill then   -- looks at this sign
        local open = 0
        for x = -1, 1 do for y = -1, 1 do
          local c = at(o.x + x * 4, o.y + y * 4)
          if c and c.colour == "base" and c ~= q then if mine_at(c) or b.know[c] == "mine" then n = n - 1 elseif b.know[c] ~= "safe" then open = open + 1 end end
        end end
        local e = n <= 0 and 0 or min(1, n / (open + 1))
        if e == 0 then least = 0 end
        most = max(most or 0, e)
      end
    end end
    return least == 0 and 0 or most or .33
  end
  -- Over plates that are known; from there the best of those that are not.
  local from, todo, best, v, r0 = {[here] = true}, {here}, nil, nil, 0
  for _, p in ipairs(todo) do
    for _, d in ipairs({{0, 4}, {4, 0}, {-4, 0}, {0, -4}}) do
      local q = at(p.x + d[1], p.y + d[2])
      if q and w:solid(q) and not from[q] then
        from[q] = p
        if q.colour ~= "base" or b.know[q] == "safe" and w:rnd() < .4 + .6 * b.skill then todo[#todo + 1] = q; if q.colour == "cyan" then best, v, r0 = q, -1e9, 0; break end
        else
          local r = risk(q)
          local steps, c = 0, p
          while c ~= here do steps, c = steps + 1, from[c] end
          local e = steps * .8 - (q.y - here.y) / 4 * .9 + r * (2 + 9 * b.skill) + w:rnd() * .3
          if not v or e < v then best, v, r0 = q, e, r end
        end
      end
    end
    if v == -1e9 then break end
  end
  if not best then return end
  -- The known part of the way first: that costs nothing; the scan is for where it ends.
  local first = best
  while from[first] ~= here do first = from[first] end
  if first ~= best then r0 = 0 end
  -- Not sure: scan, or wait for the scan, those who are careful.
  if r0 > .12 and b.skill > .3 and w:rnd() < b.skill then
    local ready = (b.scan_ready or 0) - w:now()
    if ready <= 0 and here.colour ~= "cyan" then
      b.tx = nil
      b.press, b.scan_ready, b.scan_at, b.shown = true, w:now() + 4100 + b.ping, here, nil
      m.think = w:now() + 2 * b.ping + 350
      return
    elseif ready < 5000 * b.skill * r0 * 2 then b.tx = nil; return end
  end
  while from[best] ~= here do best = from[best] end
  m.next, m.till = {x = best.x, y = best.y}, w:now() + 1500
end

function B.shuffle(w, a, b)
  if a.shown ~= a.pieces then a.shown, a.want = a.pieces, {} end
  -- Everybody sees which one is marked; how sure somebody is afterwards is a matter of skill.
  local lit = {}
  for _, p in ipairs(pieces(a)) do if p.colour == "lime" then lit[#lit + 1] = p end end
  if #lit > 0 then b.lit = lit; b.sure = nil; b.go = nil; return end
  if not b.lit then return end
  if a.banner and a.banner.tone == "bad" and a.banner_at ~= b.heard then
    b.heard = a.banner_at
    b.go = w:now() + b.ping + 200 + 500 * w:rnd() * (1.2 - b.skill)
    local plates = {}
    for _, p in ipairs(pieces(a)) do if p.is_moving then plates[#plates + 1] = p end end
    b.pick = w:rnd() < .35 + .6 * b.skill and nearest(b, b.lit) or plates[1 + math.floor(w:rnd() * #plates)]
  end
  if b.go and w:now() >= b.go and b.pick then local q = w:pose(b.pick); b.tx, b.ty = q.x, q.y end
end

local function ray(w, a, b, dx, dy, far)   -- metres until a trail, an edge or a piece that is going
  for d = 3, far, 1.5 do
    local x, y = b.x + dx * d, b.y + dy * d
    local _, p = w:ground(a, x, y, b.z - 1, b.z + 1)
    if not p or #p.todo > 0 and p.todo[#p.todo][1] - w:now() < d / 15 * 1000 + 800 then return d end
    for _, q in ipairs(a.posts and a.posts[(x // 4) * 4096 + y // 4] or {}) do
      if (q.of ~= b or (#b.trail.posts - q.n) * 2 > 12) and (q.x - x) ^ 2 + (q.y - y) ^ 2 < 5 then return d end
    end
  end
  return far
end
function B.trails(w, a, b)
  b.heavy, b.wall = true, nil
  if not every(w, b, "think", 220 + 260 * (1.1 - b.skill)) then return end
  local h = math.rad(b.heading or 0)
  local best, v
  for k = -5, 5 do
    local an = h + k * .42
    local dx, dy = math.sin(an), math.cos(an)
    local e = ray(w, a, b, dx, dy, 14 + 26 * b.skill) - abs(k) * 1.6 + w:rnd() * 7 * (1.15 - b.skill)
    if not v or e > v then best, v = {dx, dy}, e end
  end
  b.want = v > 18 and 17 or v > 9 and 13 or 9
  b.tx, b.ty = b.x + best[1] * 20, b.y + best[2] * 20
end

local function whole_reach(w, a)   -- how far out the floor stays for now
  local reach = 0
  for _, p in ipairs(pieces(a)) do if p.kind == "floor" and p.state == "normal" and #p.todo == 0 then reach = max(reach, abs(p.x) + 8) end end
  return reach
end
function B.sixty(w, a, b)
  b.heavy, b.wall = true, nil
  if not every(w, b, "think", 200) then return end
  local reach = whole_reach(w, a)
  local m = b.memory
  b.lane = b.lane or .5 + .26 * w:rnd()
  local r0 = reach * b.lane
  local an = math.atan(b.x, b.y)
  if not b.way or b.speed < 5 then b.way = math.sin(math.rad(b.heading or 0) - an) >= 0 and 1 or -1 end
  local ahead = .55
  b.tx, b.ty = math.sin(an + ahead * b.way) * r0, math.cos(an + ahead * b.way) * r0
  b.want = 17.5 + 4.5 * b.skill - (w:rnd() < .06 and 9 * (1.1 - b.skill) or 0)
  local o, d = nearest(b, others(a, b))
  if o and d < 7 and w:rnd() < b.skill then b.tx, b.ty = b.tx + (b.x - o.x) * 2, b.ty + (b.y - o.y) * 2 end
end

function B.flagrun(w, a, b)
  local half = wall_of(a)
  b.wall = half
  b.wants_shove = false
  if not every(w, b, "think", 320 - 180 * b.skill) then return end
  local flag, ends, m = nil, {}, b.memory
  for _, m in pairs(a.marks) do if m.kind == "beacon" then flag = m elseif m.kind == "ring" then ends[m.colour] = m end end
  if not flag then return end
  local o = flag.session and a.players[flag.session]
  if o == b then
    local goal = ends[b.colour == "coral" and "cyan" or "coral"]
    b.tx, b.ty = goal.x, goal.y
    local foes = {}
    for _, x in ipairs(others(a, b)) do if x.team ~= b.team then foes[#foes + 1] = x end end
    local f, d = nearest(b, foes)
    if f and d < 6 and (f.y - b.y) * (goal.y - b.y) > -1 then   -- past whoever is in front, on the side with more room
      m.side = m.side or (b.x > f.x and 1 or -1)
      if abs(b.x) > half - 3 then m.side = b.x > 0 and -1 or 1 end
      b.tx, b.ty = b.x + m.side * 5, b.y + (goal.y > b.y and 3.5 or -3.5)
    else m.side = nil end
  elseif o and o.team ~= b.team then
    local goal = ends[b.colour]
    local k = min(.8, dist(b, o) / 25) * b.skill
    b.tx, b.ty = o.x + (goal.x - o.x) * k, o.y + (goal.y - o.y) * k
    b.wants_shove = dist(b, o) < 3
  elseif o then
    local foes = {}
    for _, x in ipairs(others(a, b)) do if x.team ~= b.team then foes[#foes + 1] = x end end
    local f = nearest(o, foes)
    if f then b.tx, b.ty, b.wants_shove = f.x, f.y, true end
  else b.tx, b.ty = flag.x + (w:rnd() - .5) * 2, flag.y + (w:rnd() - .5) * 2 end
end

function B.traps(w, a, b)
  local m, t = b.memory, w:now()
  if a.course ~= a.pieces then   -- the lines, by their violet plates, and the plates above that show whether they rest
    a.course, a.lines = a.pieces, {}
    local rows, x = {}, 0
    for _, p in ipairs(pieces(a)) do if p.z == 0 and p.colour == "violet" then rows[p.y] = true; x = max(x, abs(p.x) + 2) end end
    for y in pairs(rows) do if not rows[y - 4] then a.lines[#a.lines + 1] = {from = y - 2, to = y + 6, lanes = {{}, {}}} end end
    table.sort(a.lines, function(u, v) return u.from < v.from end)
    for _, p in ipairs(pieces(a)) do for _, l in ipairs(a.lines) do
      if p.z == 0 and p.colour == "violet" and p.y > l.from and p.y < l.to then table.insert(l.lanes[p.x < 0 and 1 or 2], p)
      elseif p.z > 1 and abs(p.y - (l.from + l.to) / 2) < 1 + 4 then l.pad = p end
    end end
    a.lane_x = x / 2 + 1
  end
  local function blinks(l, k) local p = l.lanes[k][1]; w:solid(p); return p.state ~= "normal" or #p.todo > 0 end
  if b.team == 2 then
    if not every(w, b, "think", 100) then return end
    local near = b.x < 0 and 1 or 2
    -- Who comes into which lane, and how far in they will be when the lane goes.
    if not m.plan or t > m.plan then m.plan, m.slip = t + 900, (w:rnd() + w:rnd() - 1) * 6.5 * (1.05 - b.skill) end
    local function catch(l, k)   -- how many runners a lane that blinks now would take
      local n = 0
      for _, o in ipairs(others(a, b)) do
        if o.team == 1 and (o.x < 0 and 1 or 2) == k and (o.speed or 0) > 1 and ((o.vy or 0) > 1 or o.ty and o.ty > o.y + .5) then
          local inn = o.y - l.from + m.slip
          if inn > .1 and inn < 2.1 then n = n + 1 end
        end
      end
      return n
    end
    for _, l in ipairs(a.lines) do
      if b.y > l.from - 4 and b.y < l.to then
        if m.trap and m.trap.l == l and t < m.trap.till then   -- mine still blinks: is the other lane better now?
          if not m.trap.changed and w:rnd() < b.skill * .8 and catch(l, m.trap.k) == 0 and catch(l, 3 - m.trap.k) > 0 then m.trap.changed = true; b.press = 3 - m.trap.k == near and "action" or "alt" end
        elseif l.pad.colour == "amber" and t > (b.again or 0) and b.hud.top and b.hud.top[#b.hud.top].value == "Ready" then
          local c1, c2 = catch(l, 1), catch(l, 2)
          if c1 + c2 > 0 then
            local k = c1 >= c2 and 1 or 2
            if w:rnd() > .6 + .4 * b.skill then k = 3 - k end
            b.press, m.trap = k == near and "action" or "alt", {l = l, k = k, till = t + 900}
            b.again = t + 300 + 2 * b.ping
          end
        end
      end
    end
    -- To the ready line somebody comes to next.
    local best, v
    for _, l in ipairs(a.lines) do
      local n = l.pad.colour == "amber" and 0 or -5
      for _, o in ipairs(others(a, b)) do if o.team == 1 and o.y < l.from + 2 and o.y > l.from - 7 then n = n + 2.5 end end
      for _, o in ipairs(others(a, b)) do if o.team == 2 and o.x * b.x > 0 and abs(o.y - l.from - 2) < 5 then n = n - 3 end end
      local e = n - abs(b.y - l.from - 2) * (.12 + .15 * b.skill) + w:rnd()
      if not v or e > v then best, v = l, e end
    end
    if every(w, b, "walk", 500) then b.tx, b.ty = b.x, best.from + 2 end
    return
  end
  b.careful = true
  -- What a runner sees of a lane that begins to blink comes later than it happens.
  local late = 2 * b.ping + 230 + 520 * (1.1 - b.skill)
  for _, l in ipairs(a.lines) do for k = 1, 2 do
    l.seen = l.seen or {}
    if blinks(l, k) then l.seen[k] = l.seen[k] or t; if (l.shot or 0) < t - 3000 then l.shot = t end else l.seen[k] = nil end
  end end
  local l, i
  for q, e in ipairs(a.lines) do if b.y < e.to then l, i = e, q; break end end
  if not l then b.tx, b.ty = b.x, b.y + 6; return end
  if m.line ~= i then m.line, m.lane, m.go, m.bait = i, nil, nil, nil end
  local k = b.x < 0 and 1 or 2
  if b.y > l.from + .3 then   -- on the lane
    if l.seen[k] and t - l.seen[k] > late then
      if m.fled == nil then m.fled = b.y - l.from < 2.2 and w:rnd() < .3 + .7 * b.skill end
      if m.fled then b.tx, b.ty = b.x, l.from - 2; return end
    else m.fled = nil end
    if m.bait then b.tx, b.ty = b.x, l.from - 2; m.bait = nil; m.hold = t + 700; return end
    b.tx, b.ty = b.x, l.to + 1.5
    return
  end
  m.fled = nil
  if b.y < l.from - 4 then b.tx, b.ty = b.x, l.from - 2.5; return end
  if not every(w, b, "think", 100) then return end
  if not m.lane then m.lane = w:rnd() < .5 and 1 or 2; m.since = t end
  local x = (m.lane == 1 and -1 or 1) * a.lane_x + (b.serial % 3 - 1) * 1.2
  -- Where the masters are, whether the line rests, which lane is open: those who look go at the right moment.
  local master, gone = 99, l.seen[1] and t - l.seen[1] > late or l.seen[2] and t - l.seen[2] > late
  for _, o in ipairs(others(a, b)) do if o.team == 2 then master = min(master, abs(o.y - l.from - 2)) end end
  local open = l.seen[m.lane] and t - l.seen[m.lane] > late
  if open then
    if not l.seen[3 - m.lane] then m.lane = 3 - m.lane end   -- the other one is safe now
    if w:rnd() < b.skill then b.tx, b.ty = (m.lane == 1 and -1 or 1) * a.lane_x, l.from - 1.5; return end
  end
  local safe = l.pad.colour == "dark" and not open and t - (l.shot or 0) < 5000 - 1300 * b.skill or master > 8
  if not m.go then
    if safe or w:rnd() > .3 + .65 * b.skill or t - m.since > 700 + 2200 * b.skill then m.go = true
    elseif t > (m.hold or 0) and w:rnd() < .16 * b.skill then m.go, m.bait = true, true end
  end
  if m.go and abs(b.x - x) < 1.6 then b.tx, b.ty = x, l.from + 1.5; if not m.bait then b.ty = l.to + 1.5 end else b.tx, b.ty = x, l.from - 1.2 end
  if m.bait and b.y > l.from - .2 then m.go = nil end
end

function B.swap(w, a, b)
  b.heavy, b.wall = true, nil
  if not every(w, b, "think", 300 - 120 * b.skill) then return end
  local load = b.hud.top and b.hud.top[1] and tonumber(b.hud.top[1].value) or 0
  local rings, left = {}, ((b.hud.clock and b.hud.clock.ends_ms or 0) - w:now()) / 1000
  for _, m in pairs(a.marks) do if m.colour == "lime" then rings[#rings + 1] = m end end
  table.sort(rings, function(x, y) return x.id < y.id end)
  local g, d = nearest(b, rings)
  local home = sqrt(b.x * b.x + b.y * b.y)
  local back = load > 0 and (load >= 3 or left < home / 12 + 3 + 3 * w:rnd() or g and d > home * 1.3)
  if back and w:rnd() < .5 + .5 * b.skill then b.tx, b.ty, d = 0, 0, home elseif g then b.tx, b.ty = g.x, g.y else return end
  -- Slower where the car could go over the edge, and to come round to a ring that is beside it.
  local h = math.rad(b.heading or 0)
  local side = abs((b.tx - b.x) * math.cos(h) - (b.ty - b.y) * math.sin(h))
  b.want = min(9 + 9 * b.skill, max(5, d * 1.1)) * (side > d * .7 and .5 or 1)
  local _, p = w:ground(a, b.x + (b.vx or 0) * 1.1, b.y + (b.vy or 0) * 1.1, b.z - 1, b.z + 1)
  if not p and w:rnd() < .4 + .6 * b.skill then b.tx, b.ty, b.want = 0, 0, 12 end
end

function B.pickup(w, a, b)
  b.heavy, b.wall = true, nil
  b.press = b.hud.top and w:rnd() < .06 or nil
  if not every(w, b, "think", 180) then return end
  -- Along the middle of the road, by the plan of the course, as somebody sees it on the way.
  if a.plan_of ~= a.pieces then
    local M = w.s.env.require("match")
    a.plan_of = a.pieces
    for _, m in pairs(M.matches) do if m.arena == a.id then a.way = m.r.stage.way end end
    a.memo = {}
  end
  local way = a.way
  local i = b.at or #way
  if b.course ~= way then b.course, i = way, #way end
  local best, near
  for k = i - 2, i + 8 do local p = way[(k - 1) % #way + 1]; local e = dist(b, p); if not near or e < near then best, near = k, e end end
  b.at = best
  local v = b.speed or 0
  local look = 1 + v / 9
  local p = way[(best + math.floor(look + .5) - 1) % #way + 1]
  b.tx, b.ty = p.x, p.y
  local corner
  for k = 1, 5 do if way[(best + k - 1) % #way + 1].corner then corner = k; break end end
  b.want = corner and max(9 + 3 * b.skill, 5 + corner * 4.5) or 18 + 6 * b.skill
  if near > 6 then b.want = 8 end
end

function B.pindown(w, a, b)
  b.heavy = true
  b.wall = wall_of(a) - 1
  if not every(w, b, "think", 260 - 120 * b.skill) then return end
  local run, hunt = {}, {}
  for _, o in ipairs(others(a, b)) do if o.team == 1 then run[#run + 1] = o elseif o.team == 2 then hunt[#hunt + 1] = o end end
  b.want = 14 + 5 * b.skill
  if b.team == 2 then
    local o, d = nearest(b, run)
    if not o then return end
    local k = min(1.2, d / 18)
    b.tx, b.ty = o.x + (o.vx or 0) * k, o.y + (o.vy or 0) * k
  else
    local best, v
    for k = 0, 11 do
      local an = k / 12 * 6.283
      local x, y = b.x + math.sin(an) * 16, b.y + math.cos(an) * 16
      local e = -max(0, max(abs(x), abs(y)) - b.wall + 2) * 2.5 + ((b.vx or 0) * math.sin(an) + (b.vy or 0) * math.cos(an)) * .5 + w:rnd() * 6 * (1.15 - b.skill)
      for _, o in ipairs(hunt) do e = e - 70 / max(3, sqrt((o.x - x) ^ 2 + (o.y - y) ^ 2)) end
      if not v or e > v then best, v = {x, y}, e end
    end
    b.tx, b.ty = best[1], best[2]
  end
end

return B
