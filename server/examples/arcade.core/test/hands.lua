-- What a headless player (sixm-client --arena-trial 1, client/arena_trial.hpp) does in each game on a real server. Only for tests:
-- tests/arcade-e2e.py puts `local H = require("test.hands"); H.watch()` in front of main.lua and `H.play(rooms, players)` behind it.
-- H.want[id](r, p, near) answers the order for player p in round r, or nil: "walk x y m/s", "jump x y z", "key", "shove e", "shoot e
-- weapon", "ram e m/s". The hands may look into the round; what they test is the server, not a player's wits.
local K = require("kit")
local H = {seen = {}, entity = {}, refused = {}, want = {}, armed = {}, last = setmetatable({}, {__mode = "k"})}
local sqrt, abs, rnd = math.sqrt, math.abs, math.random

-- In front of main.lua: remembers every piece as it is built and changed, and what the server refuses.
function H.watch()
  local real = msix.arena
  local now = msix.time.now_ms
  local eyes = {}
  function eyes.build(q)
    if q.replace or not H.seen[q.arena] then H.seen[q.arena] = {} end
    for _, p in ipairs(q.pieces) do H.seen[q.arena][p.id] = {id = p.id, x = p.x, y = p.y, z = p.z, kind = p.kind, still = not p.motion} end
  end
  function eyes.set(q)
    for _, id in ipairs(q.ids or {}) do
      local p = (H.seen[q.arena] or {})[id]
      if p and q.state then p.bad = q.state ~= "normal" and now() + (q.in_ms or 0) or nil end
    end
  end
  function eyes.move(q) for _, id in ipairs(q.ids or {}) do local p = (H.seen[q.arena] or {})[id]; if p then p.still = false end end end
  msix.arena = setmetatable({}, {__index = function(_, name)
    return function(q)
      if eyes[name] then eyes[name](q) end
      local ok, r = pcall(real[name], q)
      if not ok then
        local what = name .. ": " .. tostring(r):gsub("%d+", "N")
        H.refused[what] = (H.refused[what] or 0) + 1
        error(r, 0)
      end
      return r
    end
  end})
  H.real = real
end

local function to(x, y, v) return ("walk %.1f %.1f %.1f"):format(x, y, v or 5) end
local function hop(x, y, z) return ("jump %.1f %.1f %.1f"):format(x, y, z) end
local function nearest(p, list, most)
  local best, d
  for _, o in ipairs(list) do local e = o ~= p and o.x and K.dist(p, o); if e and e < (d or most or 1e9) then best, d = o, e end end
  return best, d
end
-- A whole plate near by, never the one stood on.
local function plate(r, p, reach)
  local good = {}
  for _, t in pairs(H.seen[r.m.arena] or {}) do
    local d = sqrt((t.x - p.x) ^ 2 + (t.y - p.y) ^ 2)
    if not t.bad and t.still and (t.kind == "tile" or t.kind == "slab" or t.kind == "floor") and abs(t.z - p.z) < 1.5 and d > 1 and d < (reach or 7) then good[#good + 1] = t end
  end
  table.sort(good, function(a, b) return a.id < b.id end)
  return good[rnd(math.max(1, #good))]
end
local function about(r, p, reach, v) local t = plate(r, p, reach); return t and to(t.x, t.y, v) end
local function push(p, near) local o, d = nearest(p, near); if o and d < 2 and p.turn % 2 == 0 then return "shove " .. (H.entity[o.session] or 0) end end
local function inside(r, x, y) local h = (r.stage.half or 12) - 2; return K.clamp(x, -h, h), K.clamp(y, -h, h) end
local function away(r, p, o, v) local d = math.max(.1, K.dist(p, o)); local x, y = inside(r, p.x + (p.x - o.x) / d * 7 + rnd(-2, 2), p.y + (p.y - o.y) / d * 7 + rnd(-2, 2)); return to(x, y, v) end
-- Towards the other one, no closer than 3 m, and shoot.
local function shoot(r, p, near, melee)
  local foes = {}
  for _, o in ipairs(near) do if not p.team or o.team ~= p.team then foes[#foes + 1] = o end end
  local o, d = nearest(p, foes)
  if not H.armed[p.session] then H.armed[p.session] = true; return "armed" end
  if not o then return about(r, p) end
  if p.turn % 2 == 0 and d > 1 and d < (melee and 4 or 60) then return ("shoot %s 5875B5DC"):format(H.entity[o.session] or 0) end
  local k = d > 3 and (d - 3) / d or 0
  return d > 1 and to(p.x + (o.x - p.x) * k + .2, p.y + (o.y - p.y) * k) or to(p.pid % 2 * 8 - 4, 0)
end
local W = H.want

function W.ladder(r, p, near) return shoot(r, p, near) end
W.clash = W.ladder
function W.laststand(r, p, near) return r.data.on and shoot(r, p, near) or about(r, p) end
function W.outbreak(r, p, near) if p.team == 2 then return shoot(r, p, near, true) end return p.turn % 3 == 0 and shoot(r, p, near) or about(r, p) end
function W.ringout(r, p, near)
  local o = nearest(p, near)
  return push(p, near) or o and p.turn % 5 > 1 and to(o.x, o.y) or about(r, p)
end
function W.derby(r, p, near)
  local o, d = nearest(p, near)
  if o and d < 6 and p.turn % 3 == 0 then return ("ram %s 14"):format(H.entity[o.session] or 0) end
  return o and d > 5 and p.turn % 5 > 1 and to(o.x, o.y, 9) or about(r, p, 13)
end
function W.carfloor(r, p) return about(r, p, 13, 9) end
function W.callout(r, p)
  local d = r.data
  if d.safe and not d.calm and (d.i + p.pid) % 7 ~= 0 then local t = nearest(p, d.safe); if t then return to(t.x, t.y, 6) end end
end
function W.paint(r, p)
  local best, v
  for _, c in ipairs(r.stage.cells) do local e = K.dist(p, c) + rnd() * 3; if r.data.owner[c.id] ~= p and (not v or e < v) then best, v = c, e end end
  return best and to(best.x, best.y)
end
function W.quiz(r, p)
  local d = r.data
  if not d.right or d.judged then return end
  local f = (d.i + p.pid) % 3 == 0 and d.i % 4 + 1 or d.right
  local at = r.stage.at[r.stage.fields[f][1]]
  return hop(at.x, at.y, .05)   -- it cannot walk over the gap
end
function W.glass(r, p)
  local s, k = r.stage, p.score + 1
  if p.home then return end
  local mid = s.at[s.panes[1][1][1]].x
  if k > s.rows then return hop(0, s.length / 2 + 2, .05) end
  local side = rnd() < .85 and s.holds[k] or 3 - s.holds[k]
  local t = s.at[s.panes[k][side][1]]
  return hop(t.x, t.y, .05), mid
end
function W.beam(r, p, near) return push(p, near) or about(r, p) end
W.gaps, W.trapdoor = W.beam, W.beam
function W.skyline(r, p)   -- along the way the stage was made with
  local s = r.stage
  if p.home then return end
  for _, w in ipairs(s.way) do if w.y > p.y + 1.5 and not w.slide and (p.turn + p.pid) % 9 > 0 then return hop(w.x, w.y, w.z + .05) end end
  return about(r, p)
end
function W.tide(r, p, near)
  local s, f = r.stage, K.clamp(math.floor((p.z + .6) / 3) + 1, 1, r.stage.count)
  if f < s.count and r.data.tide >= f - 1 and (p.turn + p.pid) % 4 == 0 then local t = s.route[f].ramp[4]; return hop(t.x, t.y, t.z + .05) end
  return push(p, near) or about(r, p)
end
function W.tilt(r, p)
  local list = {}
  for _, g in pairs(r.data.rings) do list[#list + 1] = g end
  local g = nearest(p, list)
  return g and to(g.x, g.y)
end
function W.hotcase(r, p, near)
  local mine
  for _, c in ipairs(r.data.cases) do if c.p == p then mine = true end end
  local o, d = nearest(p, near)
  if mine and o then return to(o.x, o.y, 6) end
  return o and d < 8 and away(r, p, o) or about(r, p, 14)
end
function W.crown(r, p, near)
  local d = r.data
  if d.p == p then local o = nearest(p, near); return o and away(r, p, o) end
  local at = d.p or d.lies
  return at and at.x and to(at.x, at.y, 6)
end
function W.lastspace(r, p)
  local free = {}
  if p.d.bay then return end
  for _, b in ipairs(r.data.open and r.data.bays or {}) do if not b.p then free[#free + 1] = b end end
  local b = nearest(p, free)
  if b then return to(b.x, b.y, 9) end
  if p.turn % 4 == 0 then return to(rnd(-15, 15), rnd(-15, 15), 8) end
end

-- The second ten.
function W.freeze(r, p)
  if p.home then return end
  if r.data.red then return "stop" end
  local best, v
  for _, t in pairs(H.seen[r.m.arena]) do
    if t.kind == "tile" and t.y > p.y + 1.5 and t.y < p.y + 5.6 then local e = abs(t.x - p.x); if not v or e < v then best, v = t, e end end
  end
  if best then return v > .8 and to(best.x, p.y, 6) or to(best.x, best.y, 6) end   -- beside a hole first, then on
end
function W.minefield(r, p)
  if p.home then return end
  if p.turn % 9 == 1 then return "key" end
  local s, best, v = r.stage, nil, nil
  for _, t in ipairs(s.pieces) do
    local c = s.cell[t.id]
    if t.y > p.y + 1.5 and t.y < p.y + 5.6 and not (c and c.mine and (r.data.seen[t.id] or (p.turn + p.pid) % 8 > 0)) then
      local e = abs(t.x - p.x)
      if not v or e < v then best, v = t, e end
    end
  end
  return best and hop(best.x, best.y, .05)
end
function W.shuffle(r, p)
  local d = r.data
  if not d.asking then return end
  local id = (d.turn + p.pid) % 4 == 0 and d.slot[1] or d.marked[1]
  local k
  for i, q in ipairs(d.slot) do if q == id then k = i end end
  if p.piece == id then return "stop" end
  local x, y = r.m.def.slot_at(k, r.m.def.near(k))
  return hop(x, y, .05)
end
function W.flagrun(r, p, near)
  local d = r.data
  if d.p == p then local e = r.stage.ends[3 - p.team]; return to(e.x, e.y, 5) end
  if d.p and d.p.x then
    local o = d.p
    if o.team ~= p.team and K.dist(o, p) < 2 then return "shove " .. (H.entity[o.session] or 0) end
    return to(o.x, o.y, 6)
  end
  return d.lies and to(d.lies.x, d.lies.y, 5.5)
end
function W.traps(r, p)
  local s = r.stage
  if p.team == 2 then   -- beside the line somebody is about to cross; the key when they are on it
    local to_line
    for _, o in ipairs(r:where()) do
      if o.team == 1 then for _, l in ipairs(s.lines) do if o.y > l.from - 7 and o.y < l.to - 3 then to_line = l end end end
    end
    if not to_line then return end
    if abs(p.y - to_line.from - 2) > 3 then return to(p.x, to_line.from + 2) end
    return "key"
  end
  local x = (p.turn // 24 + p.pid) % 2 * 2 - 1
  x = x * (s.lane + 1) * 2
  return abs(p.x - x) > 1.5 and p.y < s.rests[0] + 2 and to(x, p.y) or to(x, p.y + 6)
end
local function round_about(r, p, k, v)
  local a = math.atan(p.x, p.y) + .7
  local h = (r.stage.half or 40) * k
  return to(math.sin(a) * h, math.cos(a) * h, v)
end
function W.trails(r, p) return round_about(r, p, .2 + .35 * rnd(), 12) end   -- now nearer, now further out: sooner or later into a light
function W.sixty(r, p) return round_about(r, p, r:t() < 25000 and .5 or .3, (p.pid % 2 == 0 or r:t() < 20000) and 20 or 13) end
function W.swap(r, p)
  if (p.d.load or 0) >= 2 then return to(0, 0, 10) end
  local g = {}
  for _, q in pairs(r.data.rings) do g[#g + 1] = q end
  local q = nearest(p, g)
  return q and to(q.x, q.y, 10)
end
function W.pickup(r, p)
  if p.d.item and p.turn % 4 == 0 then return "key" end
  local way = r.stage.way
  local q = way[((p.d.i or 0) + 2) % #way + 1]
  local c = way[((p.d.i or 0) + 1) % #way + 1]
  if c.corner then q = c end   -- not across a corner
  return to(q.x, q.y, 15)
end
function W.pindown(r, p, near)
  local foes = {}
  for _, o in ipairs(near) do if o.team ~= p.team then foes[#foes + 1] = o end end
  local o = nearest(p, foes)
  if not o then return end
  if p.team == 1 then return away(r, p, o, 7) end
  return to(o.x, o.y, 12)
end

-- Behind main.lua, with its own tables.
function H.play(rooms, players)
  local function order(room, p, text) pcall(H.real.hud, {arena = room.arena, session = p.session, goal = {title = "bot", text = text}}) end
  local function think()
    for _, room in pairs(rooms) do
      local m = room.match
      local r = m and m.r
      H.last[room] = m or H.last[room]
      if m and m.phase == "play" and r.stage and W[m.def.id] then
        r:poses()
        local up = r:where()
        for _, p in ipairs(up) do
          p.turn = (p.turn or 0) + 1
          local near = {}
          for _, o in ipairs(up) do if o ~= p then near[#near + 1] = o end end
          local ok, text = pcall(W[m.def.id], r, p, near)
          if not ok then msix.log.error("hands of " .. m.def.id .. ": " .. tostring(text)) elseif text then
            if text:sub(1, 4) == "jump" then order(room, p, "stop") end   -- an old walk would take it back
            order(room, p, text)
          end
        end
      end
    end
    msix.timer.after(500, think)
  end
  msix.timer.after(500, think)
  msix.commands.register("hands", "for the test", function(args)
    if args[1] == "entity" then H.entity[args[2]] = args[3] return "ok" end
    if args[1] == "refused" then
      local out = {}
      for what, n in pairs(H.refused) do out[#out + 1] = n .. " x " .. what end
      return "refused " .. #out .. " " .. table.concat(out, "; "):sub(1, 1500)
    end
    local p = players[args[2] or ""]
    if not p then return "nobody" end
    local room = p.room
    if not room then return "see none" end
    local out = {}
    for _, r in ipairs(room.results or {}) do local e; for _, x in ipairs(H.last[room] and H.last[room].list or {}) do if x.pid == r.pid then e = x end end
      out[#out + 1] = r.place .. ":" .. r.pid .. ":" .. r.points .. ":" .. tostring(e and e.best) end   -- (the best: did they play it at all?)
    local t = room.tour
    return ("see %s %s %s %d %d %d %s %s"):format(room.state, room.match and room.match.def.id or "-", room.match and room.match.phase or "-", room.match and room.match.round or 0,
      t and t.leg or 0, #room.members, t and t.final and "final" or "-", #out > 0 and table.concat(out, ",") or "-")
  end)
end
return H
