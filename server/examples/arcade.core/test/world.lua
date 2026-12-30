-- A stand-in for msix.arena.* for the tests: it keeps the pieces and moves them like shared/arena.hpp, lets simple bots run, jump, fall,
-- drive and shoot on them, and tells the resource what the engine would tell it, each player with their own delay. It refuses
-- everything that is not in docs/developers/ARENA.md, so a wrong call fails a test.
local W = {}
local WIDTH = dofile("test/width.lua")
W.__index = W

local SIZE = {tile = {4, 4, .5}, slab = {8, 8, .5}, floor = {16, 16, .5}, wall = {4, .5, 4}, beam = {12, .8, .8}, pillar = {1, 1, 6}, block = {2, 2, 2}, ramp = {4, 8, .5}, glass = {2, 2, .12}}
local COLOURS = {base = 1, coral = 1, amber = 1, lime = 1, cyan = 1, violet = 1, white = 1, dark = 1}
local STATES = {normal = true, warn = true, crack = true, fall = false, gone = false}
local MOTIONS = {none = 1, spin = 1, slide = 1, move = 1, tilt = 1}
local MARKS = {gate = 1, ring = 1, beacon = 1, arrow = 1, wall = 1}
local TONES = {good = 1, bad = 1, info = 1}
local floor, sqrt, abs, sin, cos, rad, max, min = math.floor, math.sqrt, math.abs, math.sin, math.cos, math.rad, math.max, math.min

function W.new(s, o)
  o = o or {}
  local w = setmetatable({s = s, arenas = {}, bots = {}, order = {}, out = {}, calls = {}, serial = 0, bad = {}, seed = o.seed or 1, unsupported = {}, lag = o.lag, max_ai = o.max_ai or 48, ais = 0}, W)
  local function native(name, fn) s:stub("arena." .. name, function(q) w.calls[name] = (w.calls[name] or 0) + 1; return fn(w, q) end, "sixm.arena") end
  for _, name in ipairs({"supported", "here", "open", "close", "rules", "build", "set", "move", "marks", "unmark", "enter", "place", "freeze", "leave", "loadout", "car", "uncar", "push", "spectate", "hud", "state", "pace", "trail", "ai_add", "ai_remove", "ai_do"}) do
    native(name, W["n_" .. name])
  end
  return w
end
function W:rnd() self.seed = self.seed * 48271 % 2147483647; return (self.seed - 1) / 2147483646 end
local function check(w, ok, text) if not ok then w.bad[#w.bad + 1] = text; error("arena: " .. text, 0) end end
local function num(w, v, what) check(w, type(v) == "number" and v == v and abs(v) < 1e7, what .. " is a number, not " .. tostring(v)) end
local KEYS = {
  open = "id origin kill_z time weather rules", rules = "arena damage fall_damage shove cars_burn", build = "arena pieces replace", set = "arena ids all state colour in_ms",
  move = "arena ids motion in_ms", marks = "arena marks to", unmark = "arena ids all to", enter = "arena session at team colour frozen", place = "arena session at frozen_ms", freeze = "arena session on",
  leave = "session", loadout = "arena session weapons armour health", car = "arena session model at colour locked strong", uncar = "arena session", push = "arena session by ragdoll_ms",
  spectate = "arena session on", trail = "arena session on colour length_m height_m", hud = "arena session top clock board goal banner toast count keys", state = "arena", close = "arena",
  piece = "id kind x y z yaw pitch roll colour symbol motion", pace = "arena session factor", mark = "id kind session x y z to heading radius colour",
  ai_add = "arena name look", ai_remove = "session", ai_do = "arena orders", order = "session go mps bold face hop shove shoot aim ram boost key",
}
for k, v in pairs(KEYS) do local t = {}; for word in v:gmatch("%S+") do t[word] = true end; KEYS[k] = t end
local function keys(w, name, q) check(w, type(q) == "table", name .. " takes a table"); for k in pairs(q) do check(w, KEYS[name][k], name .. " has no field " .. tostring(k)) end end
local function arena_of(w, q) local a = w.arenas[q.arena]; check(w, a, "no such arena " .. tostring(q.arena)); return a end
local function text_ok(w, v, what, n) check(w, type(v) == "string" or type(v) == "number", what .. " is a text"); check(w, #tostring(v) <= n and utf8.len(tostring(v)), what .. " is too long: " .. tostring(v)) end

function W:now() return self.s.now_ms end
function W:n_supported(q) return not self.unsupported[q.session] and self.bots[q.session] ~= nil end
function W:n_here(q) return self.bots[q.session] ~= nil end
function W:n_open(q)
  keys(self, "open", q)
  check(self, type(q.id) == "string" and #q.id <= 64 and q.id:match("^[%w%._%-]+$"), "an arena's id " .. tostring(q.id))
  for _, a in pairs(self.arenas) do check(self, a.name ~= q.id, q.id .. " is open already") end
  check(self, type(q.origin) == "table", "origin")
  self.serial = self.serial + 1
  local id = self.serial
  self.arenas[id] = {id = id, name = q.id, kill = q.kill_z or -10, pieces = {}, n = 0, cells = {}, moving = {}, marks = {}, rules = {damage = "none"}, players = {}}
  return {arena = id}
end
function W:n_close(q)
  local a = arena_of(self, q)
  for session in pairs(a.players) do self:exit(session) end
  for i = #self.order, 1, -1 do local b = self.order[i]; if b.ai and b.home == a.id then table.remove(self.order, i); self.bots[b.session] = nil end end
  self.arenas[q.arena] = nil
  return true
end
function W:n_rules(q)
  keys(self, "rules", q)
  local a = arena_of(self, q)
  if q.damage then check(self, ({none = 1, all = 1, teams = 1, npcs = 1})[q.damage], "damage " .. tostring(q.damage)) end
  for k, v in pairs(q) do a.rules[k] = v end
  return true
end
-- ---- pieces ---------------------------------------------------------------------------------------------------------------
local function cell_key(x, y) return floor(x / 4) * 4096 + floor(y / 4) end
local function file(a, p)
  local sz = SIZE[p.kind]
  local r = p.kind == "wall" and 0 or 1
  if r == 0 then return end   -- nobody stands on a wall's top
  local c, si = abs(cos(rad(p.yaw or 0))), abs(sin(rad(p.yaw or 0)))
  local hx, hy = (sz[1] * c + sz[2] * si) / 2 + .3, (sz[1] * si + sz[2] * c) / 2 + .3
  for ix = floor((p.x - hx) / 4), floor((p.x + hx) / 4) do
    for iy = floor((p.y - hy) / 4), floor((p.y + hy) / 4) do
      local k = ix * 4096 + iy
      a.cells[k] = a.cells[k] or {}
      table.insert(a.cells[k], p)
    end
  end
end
function W:n_build(q)
  keys(self, "build", q)
  local a = arena_of(self, q)
  if q.replace then a.pieces, a.n, a.cells, a.moving, a.cover = {}, 0, {}, {}, nil end
  for _, p in ipairs(q.pieces) do
    keys(self, "piece", p)
    check(self, math.type(p.id) == "integer" and p.id >= 1 and p.id <= 65535 and not a.pieces[p.id], "piece id " .. tostring(p.id))
    check(self, SIZE[p.kind], "piece kind " .. tostring(p.kind))
    num(self, p.x, "x"); num(self, p.y, "y"); num(self, p.z, "z")
    check(self, abs(p.yaw or 0) <= 3600 and abs(p.pitch or 0) <= 90 and abs(p.roll or 0) <= 180, "a piece's angles")
    check(self, sqrt(p.x ^ 2 + p.y ^ 2 + p.z ^ 2) <= 400, "a piece " .. floor(p.y) .. " m away: more than 400")
    check(self, p.colour == nil or COLOURS[p.colour], "colour " .. tostring(p.colour))
    p.state, p.colour, p.todo = "normal", p.colour or "base", {}
    a.pieces[p.id], a.n = p, a.n + 1
    if p.motion then self:motion(a, p, p.motion, 0) else file(a, p) end
  end
  check(self, a.n <= 600, "more than 600 pieces: " .. a.n)
  for session, b in pairs(a.players) do
    if q.replace and not b.spectating then b.frozen = -1 end   -- held until the resource says otherwise
    b.wait_ready = true; self:tell(b, "ready", {session = session}, 300 + b.ping)
  end
  return true
end
function W:motion(a, p, m, in_ms)
  check(self, type(m) == "table" and MOTIONS[m.type], "motion " .. tostring(type(m) == "table" and m.type))
  if m.type == "spin" then num(self, m.rate, "rate"); check(self, m.rate ~= 0 and abs(m.rate) <= 3600, "rate") elseif m.type ~= "none" then num(self, m.period_ms, "period_ms"); check(self, type(m.by) == "table", "by"); check(self, m.type ~= "slide" or m.period_ms >= 100, "period_ms") end
  if m.type == "tilt" then check(self, abs(m.by.x or 0) <= 60 and abs(m.by.y or 0) <= 60, "a lean of more than 60") end
  -- From where it is now.
  local at = self:pose(p)
  p.motions = p.motions or {}
  if in_ms == 0 then p.x, p.y, p.z, p.yaw = at.x, at.y, at.z, at.yaw; p.pitch, p.roll = at.pitch, at.roll; p.motions = {} end
  p.motions[#p.motions + 1] = {type = m.type, rate = m.rate, pivot = m.pivot, by = m.by, period = m.period_ms, from = self:now() + in_ms, was = {at.pitch or 0, at.roll or 0}}
  if not p.is_moving then
    p.is_moving = true
    a.moving[#a.moving + 1] = p
    for _, c in pairs(a.cells) do for i = #c, 1, -1 do if c[i] == p then table.remove(c, i) end end end
  end
end
function W:pose(p)
  local t = self:now()
  if p.posed == t then return p.pos end
  local q = p.pos or {}
  q.x, q.y, q.z, q.yaw, q.pitch, q.roll = p.x, p.y, p.z, p.yaw or 0, p.pitch or 0, p.roll or 0
  local ms = p.motions
  if ms then
    while ms[2] and t >= ms[2].from do   -- the next one starts from where this one brought it
      local n = ms[2]
      local at = self:after_motion(p, ms[1], n.from)
      p.x, p.y, p.z, p.yaw, p.pitch, p.roll = at.x, at.y, at.z, at.yaw, at.pitch, at.roll
      n.was = {at.pitch, at.roll}
      table.remove(ms, 1)
    end
    if ms[1] then q = self:after_motion(p, ms[1], t) end
  end
  p.pos = q
  p.posed = ms and nil or t
  return q
end
function W:after_motion(p, m, t)
  local q = {x = p.x, y = p.y, z = p.z, yaw = p.yaw or 0, pitch = p.pitch or 0, roll = p.roll or 0}
  local g = t - m.from
  if m.type == "tilt" then
    local k = g <= 0 and 0 or math.min(1, g / math.max(1, m.period))
    k = k * k * (3 - 2 * k)
    q.pitch, q.roll = m.was[1] + (m.by.x - m.was[1]) * k, m.was[2] + (m.by.y - m.was[2]) * k
    return q
  end
  if g <= 0 or m.type == "none" then return q end
  if m.type == "spin" then
    local a = g / 1000 * m.rate
    if m.pivot then
      local c, s, dx, dy = cos(rad(a)), sin(rad(a)), p.x - m.pivot.x, p.y - m.pivot.y
      q.x, q.y = m.pivot.x + dx * c - dy * s, m.pivot.y + dx * s + dy * c
    end
    q.yaw = q.yaw + a
  else
    local k
    if m.type == "slide" then k = .5 - .5 * cos(2 * math.pi * (g % m.period) / m.period)
    else k = math.min(1, g / math.max(1, m.period)); k = k * k * (3 - 2 * k) end
    q.x, q.y, q.z = p.x + (m.by.x or 0) * k, p.y + (m.by.y or 0) * k, p.z + (m.by.z or 0) * k
  end
  return q
end
function W:ids(a, q)
  if q.all then local l = {}; for id in pairs(a.pieces) do l[#l + 1] = id end return l end
  check(self, type(q.ids) == "table" and #q.ids > 0, "ids")
  for _, id in ipairs(q.ids) do check(self, a.pieces[id], "no piece " .. tostring(id)) end
  return q.ids
end
function W:n_set(q)
  keys(self, "set", q)
  local a = arena_of(self, q)
  check(self, q.state == nil or STATES[q.state] ~= nil, "state " .. tostring(q.state))
  check(self, q.colour == nil or COLOURS[q.colour], "colour " .. tostring(q.colour))
  check(self, q.in_ms == nil or q.in_ms >= 0 and q.in_ms < 600000, "in_ms " .. tostring(q.in_ms))
  local at = self:now() + (q.in_ms or 0)
  for _, id in ipairs(self:ids(a, q)) do
    local p = a.pieces[id]
    if q.colour then   -- like the state: at its time, and the last word counts
      a.paint = a.paint or {}
      for i = #a.paint, 1, -1 do if a.paint[i].p == p and a.paint[i].at >= at then table.remove(a.paint, i) end end
      if at <= self:now() then p.colour = q.colour else a.paint[#a.paint + 1] = {at = at, p = p, colour = q.colour} end
    end
    if q.state then
      self:solid(p)   -- what was due by now has happened
      for i = #p.todo, 1, -1 do if p.todo[i][1] >= at then table.remove(p.todo, i) end end
      if at <= self:now() then p.state, p.state_at = q.state, at else p.todo[#p.todo + 1] = {at, q.state} end
      check(self, #p.todo <= 8, "more than 8 changes of one piece are waiting")
    end
  end
  return true
end
function W:solid(p)
  local t = self:now()
  while p.todo[1] and p.todo[1][1] <= t do p.state, p.state_at = p.todo[1][2], p.todo[1][1]; table.remove(p.todo, 1) end
  return STATES[p.state]
end
function W:n_move(q)
  keys(self, "move", q)
  local a = arena_of(self, q)
  for _, id in ipairs(self:ids(a, q)) do self:motion(a, a.pieces[id], q.motion, q.in_ms or 0) end
  return true
end
function W:n_marks(q)
  keys(self, "marks", q)
  local a = arena_of(self, q)
  for _, m in ipairs(q.marks) do
    keys(self, "mark", m)
    check(self, MARKS[m.kind] and math.type(m.id) == "integer" and (m.colour == nil or COLOURS[m.colour]), "mark " .. tostring(m.kind))
    num(self, m.x, "x"); num(self, m.y, "y"); num(self, m.z, "z")
    if m.session then check(self, a.players[m.session], "a mark on nobody") end
    if q.to then local b = select(2, self:inside({arena = q.arena, session = q.to})); b.own = b.own or {}; b.own[m.id] = m else a.marks[m.id] = m end
  end
  local n = 0
  for _ in pairs(a.marks) do n = n + 1 end
  check(self, n <= 96, "more than 96 marks")
  return true
end
function W:n_unmark(q)
  keys(self, "unmark", q)
  local a = arena_of(self, q)
  if q.to then local b = select(2, self:inside({arena = q.arena, session = q.to})); for _, id in ipairs(q.ids or {}) do (b.own or {})[id] = nil end
  elseif q.all then a.marks = {} else for _, id in ipairs(q.ids) do a.marks[id] = nil end end
  return true
end

-- ---- players --------------------------------------------------------------------------------------------------------------
function W:add(session, o)
  o = o or {}
  local b = {session = session, skill = o.skill or .7, ping = o.ping or 50, inside = false, hp = 100, wants_shove = true, serial = #self.order + 1, idle = o.idle}
  self.bots[session] = b
  self.order[#self.order + 1] = b
  return b
end
function W:post(at, name, e) self.posted = (self.posted or 0) + 1; self.out[#self.out + 1] = {at = at, n = self.posted, name = name, e = e} end
function W:tell(b, name, e, ms)
  e.arena = e.arena or b.arena
  local at = (b.when or self:now()) + (ms or b.ping)   -- b.when: the moment inside this step when it happened
  if b.last_told and at < b.last_told then at = b.last_told end   -- one player's events stay in order
  b.last_told = at
  self:post(at, "arena." .. name, e)
end
function W:inside(q) local a = arena_of(self, q); local b = a.players[q.session]; check(self, b, "not in this arena: " .. tostring(q.session)); return a, b end
local function goto_at(w, b, at, frozen)
  num(w, at.x, "at.x"); num(w, at.y, "at.y"); num(w, at.z, "at.z")
  b.x, b.y, b.z, b.heading, b.fall, b.air, b.piece, b.fell, b.throw, b.speed = at.x, at.y, at.z, at.heading or 0, nil, nil, nil, nil, nil, 0
  b.frozen = frozen
  b.memory = {}
  b.own = nil
  b.order, b.jump, b.press = nil, nil, nil   -- an order was for the old spot
  b.vx, b.vy, b.heavy, b.want = 0, 0, nil, nil
end
function W:n_enter(q)
  keys(self, "enter", q)
  local a, b = arena_of(self, q), self.bots[q.session]
  check(self, b and not b.offline, "no such player " .. tostring(q.session))
  check(self, q.colour == nil or COLOURS[q.colour], "colour " .. tostring(q.colour))
  check(self, not b.arena or b.arena == a.id, "already in another arena")
  local new = not b.arena
  b.arena, a.players[q.session], b.team, b.colour = a.id, b, q.team, q.colour
  if q.at then goto_at(self, b, q.at, q.frozen and -1 or nil) end
  b.dead, b.hp, b.spectating, b.order = nil, 100, nil, nil
  if new then b.weapons = {}; b.hud = {}; self:tell(b, "ready", {session = q.session}, 400 + b.ping) end
  return true
end
function W:n_place(q)
  keys(self, "place", q)
  local a, b = self:inside(q)
  local ms = q.frozen_ms or 0
  goto_at(self, b, q.at, ms > 0 and self:now() + ms or nil)
  b.dead, b.hp, b.spectating = nil, 100, nil
  check(self, a.kill < q.at.z, "placed under the stage")
  return true
end
function W:n_freeze(q)
  keys(self, "freeze", q)
  local a = arena_of(self, q)
  if q.session then local _, b = self:inside(q); b.frozen = q.on and -1 or nil else for _, b in pairs(a.players) do b.frozen = q.on and -1 or nil end end
  return true
end
function W:exit(session)
  local b = self.bots[session]
  local a = self.arenas[b.arena or ""]
  if a then a.players[session] = nil end
  b.factor = nil
  b.trail = nil
  b.arena, b.frozen, b.spectating, b.dead, b.car, b.weapons, b.air, b.fall = nil, nil, nil, nil, nil, nil, nil, nil
end
function W:n_leave(q)
  keys(self, "leave", q)
  local b = self.bots[q.session]
  check(self, b and b.arena, "not in an arena: " .. tostring(q.session))
  local arena = b.arena
  self:exit(q.session)
  self:post(self:now(), "arena.left", {arena = arena, session = q.session, reason = "left"})
  return true
end
function W:n_loadout(q)
  keys(self, "loadout", q)
  check(self, type(q.weapons) == "table", "weapons")
  for _, g in ipairs(q.weapons) do check(self, type(g.name) == "string" and g.name:match("^[%w_]+$") and math.type(g.ammo) == "integer" and g.ammo <= 9999, "a weapon is {name, ammo}") end
  check(self, q.armour == nil, "armour does nothing in this build of the game")
  check(self, q.health == nil or q.health >= 1 and q.health <= 100, "health")
  local _, b = self:inside(q)
  b.weapons = q.weapons
  b.hp = q.health or b.hp or 100
  return true
end
function W:n_car(q)
  keys(self, "car", q)
  check(self, type(q.model) == "string" and q.model ~= "", "a car needs a model")
  local _, b = self:inside(q)
  goto_at(self, b, q.at, b.frozen)
  b.car = q.model
  return true
end
function W:n_uncar(q)
  keys(self, "uncar", q)
  local a = arena_of(self, q)
  if q.session then local _, b = self:inside(q); b.car = nil else for _, b in pairs(a.players) do b.car = nil end end
  return true
end
-- The wall of light behind a car: posts every two metres, found again by the 4 m square they stand in.
function W:n_trail(q)
  keys(self, "trail", q)
  local a, b = self:inside(q)
  check(self, type(q.on) == "boolean", "on")
  if not q.on then b.trail = nil; return true end
  check(self, b.car, "a trail needs a car")
  check(self, (q.length_m or 60) >= 4 and (q.length_m or 60) <= 400 and (q.height_m or 1.2) >= .2 and (q.height_m or 1.2) <= 20, "a trail's size")
  a.trails = true
  b.trail = {posts = {}, first = 1, length = q.length_m or 60}
  return true
end
function W:trails(a)
  local t, by = self:now(), {}
  for _, b in ipairs(self.order) do
    local l = b.trail
    if a.players[b.session] == b and l and not b.dead and not b.spectating then
      local last = l.posts[#l.posts]
      if not last or sqrt((last.x - b.x) ^ 2 + (last.y - b.y) ^ 2) >= 2 then l.posts[#l.posts + 1] = {x = b.x, y = b.y, z = b.z, at = t, n = #l.posts + 1, of = b} end
      while (#l.posts - l.first) * 2 > l.length do l.first = l.first + 1 end
      for i = l.first, #l.posts do local q = l.posts[i]; local k = cell_key(q.x, q.y); by[k] = by[k] or {}; table.insert(by[k], q) end
    end
  end
  a.posts = by
  for _, b in ipairs(self.order) do
    if a.players[b.session] == b and b.car and not b.dead and not b.spectating and not b.frozen and not b.fall and t - (b.cut_at or -9999) > 1000 then
      local h = rad(b.heading or 0)
      local x, y = b.x + sin(h) * 1.5, b.y + cos(h) * 1.5
      for ix = -1, 1 do for iy = -1, 1 do
        for _, q in ipairs(by[cell_key(x + ix * 2, y + iy * 2)] or {}) do
          -- Not the bit behind one's own car, nothing so new that this player cannot see it yet.
          local own = q.of == b
          if b.trail_cut ~= t and (own and (#b.trail.posts - q.n) * 2 > 12 or not own and t - q.at > 300) and sqrt((q.x - x) ^ 2 + (q.y - y) ^ 2) < 1.1 and abs(q.z - b.z) < 2 then
            b.trail_cut, b.cut_at = t, t
            self:tell(b, "cut", {session = b.session, by = q.of.session})
          end
        end
      end end
    end
  end
end
function W:n_pace(q)
  keys(self, "pace", q)
  local _, b = self:inside(q)
  check(self, q.factor >= .8 and q.factor <= 1.2, "pace " .. tostring(q.factor))
  b.factor = q.factor
  return true
end
function W:n_push(q)
  keys(self, "push", q)
  local _, b = self:inside(q)
  num(self, q.by.x, "by.x"); num(self, q.by.y, "by.y"); num(self, q.by.z, "by.z")
  b.throw = {x = q.by.x, y = q.by.y, till = self:now() + 500}
  return true
end
function W:n_spectate(q)
  keys(self, "spectate", q)
  local _, b = self:inside(q)
  b.spectating = q.on or nil
  if q.on then b.car, b.fall, b.air, b.trail = nil, nil, nil, nil end
  return true
end
function W:n_hud(q)
  keys(self, "hud", q)
  local a = arena_of(self, q)
  if q.top then check(self, #q.top <= 4, "more than 4 on top"); for _, t in ipairs(q.top) do text_ok(self, t.label, "a label", 24); text_ok(self, t.value, "a value", 28) end end
  if q.banner then text_ok(self, q.banner.title, "a banner", 48); text_ok(self, q.banner.text, "a banner's text", 120); check(self, TONES[q.banner.tone or "info"], "tone") end
  if q.toast then text_ok(self, q.toast.text, "a toast", 80); check(self, TONES[q.toast.tone or "info"], "tone") end
  for part, room in pairs({banner = "banner", goal = "goal", toast = false}) do   -- cut on the screen? (long names may be)
    local t = q[part]
    if t and room and t.title then check(self, WIDTH.fits(room, t.title), "too wide: " .. t.title) end
    if t and t.text then check(self, WIDTH.fits(room and room .. "_text" or "toast", t.text), "too wide: " .. t.text) end
  end
  if q.goal then text_ok(self, q.goal.title, "a goal", 120); text_ok(self, q.goal.text, "a goal's text", 120) end
  if q.board then
    text_ok(self, q.board.title, "a board's title", 120)
    check(self, #q.board.rows <= 9, "more than 9 rows")
    for _, r in ipairs(q.board.rows) do text_ok(self, r.name, "a row's name", 40); text_ok(self, r.note or "", "a row's note", 24); check(self, r.colour == nil or COLOURS[r.colour], "row colour") end
  end
  local list = q.session and {select(2, self:inside(q))} or a.players
  for _, b in pairs(list) do for k, v in pairs(q) do if k ~= "arena" and k ~= "session" then b.hud[k] = v ~= false and v or nil end end end
  if q.banner and not q.session then a.banner, a.banner_at = q.banner, self:now() end
  return true
end
function W:n_state(q)
  local a, list = arena_of(self, q), {}
  for _, b in ipairs(self.order) do
    if a.players[b.session] == b then
      list[#list + 1] = {session = b.session, x = b.x, y = b.y, z = b.z, speed = b.speed or 0, heading = b.heading or 0, alive = not b.dead, in_car = b.car ~= nil, piece = b.piece, ai = b.ai}
    end
  end
  return {players = list, clock = self:now()}
end

-- ---- AI players: the engine's body, the resource's head -------------------------
function W:n_ai_add(q)
  keys(self, "ai_add", q)
  local a = arena_of(self, q)
  text_ok(self, q.name, "a name", 40)
  local n = 0
  for _, b in ipairs(self.order) do if b.ai then n = n + 1 end end
  check(self, n < self.max_ai, "no more AI players: " .. self.max_ai)
  self.ais = self.ais + 1
  local b = self:add("ai:" .. self.ais, {ping = 0})
  b.ai, b.name, b.home, b.solid, b.wants_shove = true, q.name, a.id, true, false
  return {session = b.session}
end
function W:n_ai_remove(q)
  keys(self, "ai_remove", q)
  local b = self.bots[q.session]
  check(self, b and b.ai, "no such AI player: " .. tostring(q.session))
  local arena = b.arena
  self:exit(q.session)
  for i, o in ipairs(self.order) do if o == b then table.remove(self.order, i); break end end
  self.bots[q.session] = nil
  if arena then self:post(self:now(), "arena.left", {arena = arena, session = q.session, reason = "left"}) end
  return true
end
function W:n_ai_do(q)
  keys(self, "ai_do", q)
  local a = arena_of(self, q)
  check(self, type(q.orders) == "table" and #q.orders > 0, "orders")
  for _, o in ipairs(q.orders) do
    keys(self, "order", o)
    local b = self.bots[o.session]
    check(self, not b or b.ai, "not an AI player: " .. tostring(o.session))
    if o.go then num(self, o.go.x, "go.x"); num(self, o.go.y, "go.y"); if o.go.z then num(self, o.go.z, "go.z") end end
    for _, k in ipairs({"mps", "aim", "boost"}) do if o[k] then num(self, o[k], k); check(self, o[k] >= 0 and o[k] <= (k == "mps" and 60 or 1), k .. " " .. tostring(o[k])) end end
    if type(o.face) == "table" then num(self, o.face.x, "face.x"); num(self, o.face.y, "face.y") end
    check(self, o.key == nil or o.key == "action" or o.key == "alt", "key " .. tostring(o.key))
    if b and a.players[o.session] == b then b.orders, b.order = (b.orders or 0) + 1, o; b.press, b.jump = o.key, o.hop end   -- somebody who has just gone is left out
  end
  return true
end
-- What stands in the way of a body: blocks, pillars, walls higher than one can step.
local BODY = {block = {1, 1, 2}, pillar = {.5, .5, 6}, wall = {2, .25, 4}}
function W:in_way(a, x, y, z, r)
  if not a.solids or a.solids_of ~= a.pieces then
    a.solids, a.solids_of = {}, a.pieces
    for _, p in pairs(a.pieces) do
      if BODY[p.kind] and not p.is_moving then
        for ix = floor((p.x - 3.6) / 4), floor((p.x + 3.6) / 4) do for iy = floor((p.y - 3.6) / 4), floor((p.y + 3.6) / 4) do
          local k = ix * 4096 + iy
          a.solids[k] = a.solids[k] or {}
          table.insert(a.solids[k], p)
        end end
      end
    end
  end
  for _, p in ipairs(a.solids[cell_key(x, y)] or {}) do
    local h = BODY[p.kind]
    if p.z > z + 1.05 and p.z - h[3] < z + 1.7 and not p.is_moving and self:solid(p) then
      local dx, dy = x - p.x, y - p.y
      local c, s = cos(rad(p.yaw or 0)), sin(rad(p.yaw or 0))
      dx, dy = dx * c + dy * s, -dx * s + dy * c
      if abs(dx) < h[1] + r and abs(dy) < h[2] + r then return p end
    end
  end
end
function W:apart(b, gx, gy)   -- not through each other
  for _, q in ipairs(self.order) do
    if q ~= b and q.arena == b.arena and not q.dead and not q.spectating and q.x then
      local dx, dy = b.x - q.x, b.y - q.y
      if abs(dx) < .6 and abs(dy) < .6 and abs((q.z or 0) - b.z) < 1.5 then
        local d = max(.05, sqrt(dx * dx + dy * dy))
        gx, gy = gx + dx / d * 1.5, gy + dy / d * 1.5
      end
    end
  end
  return gx, gy
end
-- The way there on foot: round what stands in the way, on the side it took first; starting and turning take a moment.
function W:walk(a, b, dt)
  local o, t = b.order or {}, self:now()
  local gx, gy = 0, 0
  if o.go then
    local dx, dy = o.go.x - b.x, o.go.y - b.y
    local d = sqrt(dx * dx + dy * dy)
    if d > .15 then
      local v = min(min(o.mps or 5, b.aims and 3.2 or 6.3) * (b.factor or 1), sqrt(2 * 14 * .6 * d), d * 1000 / dt)
      dx, dy = dx / d, dy / d
      if self:in_way(a, b.x + dx * min(d, .9), b.y + dy * min(d, .9), b.z, .35) then
        if t > (b.round_till or 0) then b.round = self:rnd() < .5 and 1 or -1 end
        b.round_till = t + 900
        for _, side in ipairs({b.round, -b.round}) do
          local found
          for turn = 25, 150, 25 do
            local c, s = cos(rad(turn * side)), sin(rad(turn * side))
            local ex, ey = dx * c - dy * s, dx * s + dy * c
            if not self:in_way(a, b.x + ex * .9, b.y + ey * .9, b.z, .35) then dx, dy, found = ex, ey, true; break end
          end
          if found then b.round = side; break end
        end
      end
      gx, gy = dx * v, dy * v
    end
  end
  gx, gy = self:apart(b, gx, gy)
  local ax, ay = gx - (b.vx or 0), gy - (b.vy or 0)
  local k = min(1, 18 * dt / 1000 / max(.01, sqrt(ax * ax + ay * ay)))
  b.vx, b.vy = (b.vx or 0) + ax * k, (b.vy or 0) + ay * k
  if not self:in_way(a, b.x, b.y, b.z, .3) then   -- along it, not into it
    if self:in_way(a, b.x + b.vx * dt / 1000, b.y, b.z, .3) then b.vx = 0 end
    if self:in_way(a, b.x + b.vx * dt / 1000, b.y + b.vy * dt / 1000, b.z, .3) then b.vy = 0 end
  end
  local v = sqrt(b.vx * b.vx + b.vy * b.vy)
  if v < .1 then b.vx, b.vy, v = 0, 0, 0 end
  local face = type(o.face) == "string" and self.bots[o.face] or type(o.face) == "table" and o.face or self.bots[o.shoot or ""]
  if face and face.x then b.heading = math.deg(math.atan(face.x - b.x, face.y - b.y)) % 360
  elseif v > .3 then b.heading = math.deg(math.atan(b.vx, b.vy)) % 360 end
  b.speed = v
  return b.vx, b.vy
end
-- At the wheel: as server/arena_ai_body.hpp drives. The car goes where its nose points, turns only as it rolls, and stops for an edge
-- unless it is bold.
function W:drive(a, b, dt)
  local o, h = b.order or {}, rad(b.heading or 0)
  dt = dt / 1000
  local nx, ny = sin(h), cos(h)
  local along, across = b.vx * nx + b.vy * ny, b.vx * ny - b.vy * nx
  local want, turn, go, mps = 0, 0, o.go, o.mps or 5
  local ram = self.bots[o.ram or ""]
  if ram and ram.arena == b.arena and ram.x and not ram.spectating then
    local k = min(.6, sqrt((ram.x - b.x) ^ 2 + (ram.y - b.y) ^ 2) / 25)
    go, mps = {x = ram.x + (ram.vx or 0) * k, y = ram.y + (ram.vy or 0) * k}, max(mps, 16)
  end
  if go then
    local dx, dy = go.x - b.x, go.y - b.y
    local n = sqrt(dx * dx + dy * dy)
    local off = n > .5 and (math.deg(math.atan(dx, dy)) - (b.heading or 0) + 540) % 360 - 180 or 0
    local most = min(mps, 34) * (1 + .35 * (o.boost or 0))
    local behind = abs(off) > 110 and n < 9
    if n > 1 then
      want = behind and -min(5, most) or min(most, max(4, most * (1 - min(.75, abs(off) / 120))))
      turn = behind and (off > 0 and -1 or 1) or max(-1, min(1, off / 25))
    end
  end
  if not o.bold and (want > 0 or along > 1) then
    local dir, stop = along < -.5 and -1 or 1, along * along / (2 * 14 * .8) + 2.6
    local ground = stop
    for d = 1, stop do if not self:ground(a, b.x + nx * d * dir, b.y + ny * d * dir, b.z - 1.2, b.z + .8) then ground = d - 1; break end end
    if ground < stop and ground > 3 then want = min(want, sqrt(2 * 14 * .6 * (ground - 2.6)))
    elseif ground < stop then want = go and abs(along) < 1.5 and -4 or min(want, 0) end
  end
  local rate = 9 * (1 + (o.boost or 0))
  local change = (want > along and (along < -.5 and 14 or rate) or along > .5 and 14 or rate) * dt
  along = along + max(-change, min(change, want - along))
  across = across - max(-13 * dt, min(13 * dt, across))
  local v = abs(along)
  local most = min(115, v > .1 and min(v / 5, 11 / v) * 57.3 or 0)
  b.heading = ((b.heading or 0) + turn * most * (along < 0 and -1 or 1) * dt) % 360
  h = rad(b.heading)
  nx, ny = sin(h), cos(h)
  b.vx, b.vy = nx * along + ny * across, ny * along - nx * across
end
-- What the last order says, before the body moves.
function W:obey(a, b)
  local o, t = b.order or {}, self:now()
  if b.jump then b.jump = nil; if not b.air and not b.fall and not b.frozen and not b.dead and t >= (b.hop or 0) then b.hop, b.hop_from = t + 890, t end end
  b.heavy, b.tx = b.car and true or nil, nil
end

-- ---- moving the bots ------------------------------------------------------------------------------------------------------
local function top_at(w, p, x, y, rim)
  local q = p.is_moving and w:pose(p) or p
  local sz = SIZE[p.kind]
  local dx, dy = x - q.x, y - q.y
  local yaw = q.yaw or 0
  if yaw ~= 0 then local c, s = cos(rad(yaw)), sin(rad(yaw)); dx, dy = dx * c + dy * s, -dx * s + dy * c end
  if abs(dx) > sz[1] / 2 + rim or abs(dy) > sz[2] / 2 + rim then return nil end
  local z = q.z
  if (q.pitch or 0) ~= 0 then z = z + dy * math.tan(rad(q.pitch)) end
  if (q.roll or 0) ~= 0 then z = z - dx * math.tan(rad(q.roll)) end
  return z
end
-- The highest solid top at x, y between lo and hi.
function W:ground(a, x, y, lo, hi)
  local best, piece
  local c = a.cells[cell_key(x, y)]
  if c then for _, p in ipairs(c) do
    local z = top_at(self, p, x, y, .2)
    if z and z >= lo and z <= hi and (not best or z > best) and self:solid(p) then best, piece = z, p end
  end end
  for _, p in ipairs(a.moving) do
    if p.kind ~= "wall" and p.kind ~= "beam" then   -- nobody rides on a beam that sweeps
      local z = top_at(self, p, x, y, .2)
      if z and z >= lo and z <= hi and (not best or z > best) and self:solid(p) then best, piece = z, p end
    end
  end
  return best, piece
end
-- ms of this step are left when the ground goes: the bot falls for just that long now.
function W:drop_bot(b, ms, speed)
  b.piece = nil
  b.z, b.fall = b.z - (speed or 1) * ms / 1000, (speed or 1) + 14 * ms / 1000
end
function W:step_bot(a, b, dt)
  local t = self:now()
  b.when = nil
  if b.dead or b.spectating then return end
  if b.frozen and (b.frozen == -1 or t < b.frozen) then   -- held; which plate that is on is told now, and not again when let go
    b.speed = 0
    local g, p = self:ground(a, b.x, b.y, b.z - .7, b.z + .7)
    if g then self:stand(a, b, p) end
    return
  end
  b.frozen = nil
  if b.fall then
    local z0, z1 = b.z, b.z - b.fall * dt / 1000
    b.fall = b.fall + 14 * dt / 1000
    local g, p = self:ground(a, b.x, b.y, z1, b.z + .1)
    if g then b.z, b.fall = g, nil; self:stand(a, b, p) else b.z = z1 end
    if b.z < a.kill and not b.fell then
      b.fell = true
      b.when = t + (z0 > a.kill and math.floor(dt * (z0 - a.kill) / math.max(.001, z0 - z1)) or 0)
      self:tell(b, "fell", {session = b.session}, b.ping + 200)
      b.when = nil
    end
    return
  end
  if b.air then
    if t + dt < b.air.t1 then local k = (t - b.air.t0) / (b.air.t1 - b.air.t0); b.x, b.y = b.air.x0 + (b.air.x - b.air.x0) * k, b.air.y0 + (b.air.y - b.air.y0) * k; return end
    b.x, b.y = b.air.x, b.air.y
    local z, left = b.air.z, t + dt - math.max(t, b.air.t1)
    b.when = t + dt - left
    b.air = nil
    local g, p = self:ground(a, b.x, b.y, z - 1.2, z + 1.2)
    if g then b.z = g; self:stand(a, b, p) else self:drop_bot(b, left, 3) end
    b.when = nil
    return
  end
  -- A plate that slides takes along who stands on it.
  if b.solid and b.car then b.heavy = true end
  local on = b.piece and a.pieces[b.piece]
  if on and on.is_moving and on.kind ~= "floor" then
    local q = self:pose(on)
    if b.ride == on.id then b.x, b.y = b.x + q.x - b.rx, b.y + q.y - b.ry end
    b.ride, b.rx, b.ry = on.id, q.x, q.y
  else b.ride = nil end
  local g, p = self:ground(a, b.x, b.y, b.z - .7, b.z + .7)
  if not g then   -- since when? A plate that has just gone says so itself
    local was = b.piece and a.pieces[b.piece]
    return self:drop_bot(b, dt + (was and was.state_at and t - was.state_at < dt and t - was.state_at or 0))
  end
  b.z = g
  self:stand(a, b, p)
  local vx, vy, fast, walks = 0, 0, (b.car and 12 or 5.1 + b.skill * .9) * (b.pace or 1) * (b.factor or 1), b.ai and not b.car
  if b.car and b.heavy then   -- a car with weight: 11 m/s2 to speed up, brake and turn; a push is added to its way
    if b.throw then b.vx, b.vy, b.throw = b.vx + b.throw.x, b.vy + b.throw.y, nil end
    if b.ai then self:drive(a, b, dt)
    elseif b.solid then   -- a person at the wheel of a real car
      b.order = {go = b.tx and {x = b.tx, y = b.ty}, mps = (b.want or 15) * (b.pace or 1)}
      self:drive(a, b, dt)
    else
      local gx, gy = 0, 0
      if b.tx then
        local dx, dy = b.tx - b.x, b.ty - b.y
        local d = max(.1, sqrt(dx * dx + dy * dy))
        gx, gy = dx / d * (b.want or 15), dy / d * (b.want or 15)
      end
      local ax, ay = gx - b.vx, gy - b.vy
      local k = min(1, 11 * dt / 1000 / max(.01, sqrt(ax * ax + ay * ay)))
      b.vx, b.vy = b.vx + ax * k, b.vy + ay * k
    end
    if b.wall then
      if abs(b.x + b.vx * dt / 1000) > b.wall then b.vx = 0 end
      if abs(b.y + b.vy * dt / 1000) > b.wall then b.vy = 0 end
    end
    if b.solid and not self:in_way(a, b.x, b.y, b.z, .9) then
      if self:in_way(a, b.x + b.vx * dt / 1000, b.y, b.z, 1) then b.vx = 0 end
      if self:in_way(a, b.x, b.y + b.vy * dt / 1000, b.z, 1) then b.vy = 0 end
    end
    vx, vy = b.vx, b.vy
    b.speed = sqrt(vx * vx + vy * vy)
    if b.speed > 1 and not b.solid then b.heading = math.deg(math.atan(vx, vy)) % 360 end
  elseif b.throw and t < b.throw.till then vx, vy = b.throw.x, b.throw.y; b.speed = sqrt(vx * vx + vy * vy); if walks or b.solid then b.vx, b.vy = vx * .3, vy * .3 end
  elseif walks then
    b.throw = nil
    vx, vy = self:walk(a, b, dt)
  elseif b.solid then   -- a person among AI players has the same body, or the numbers of test/fair.lua would mean nothing
    b.throw = nil
    b.order = {go = b.tx and {x = b.tx, y = b.ty}, mps = (5.1 + b.skill * .9) * (b.pace or 1)}
    vx, vy = self:walk(a, b, dt)
  else
    b.throw = nil
    if b.tx then
      local dx, dy = b.tx - b.x, b.ty - b.y
      local d = sqrt(dx * dx + dy * dy)
      if d > .15 then
        local v = math.min(fast, d * 1000 / dt)
        vx, vy = dx / d * v, dy / d * v
        b.heading = math.deg(math.atan(dx, dy)) % 360
      end
    end
    b.speed = sqrt(vx * vx + vy * vy)
  end
  if (p.pitch or 0) ~= 0 or p.is_moving and p.kind == "floor" then   -- a steep floor slides everybody down
    local q = self:pose(p)
    local sx, sy = math.tan(rad(q.roll or 0)), -math.tan(rad(q.pitch or 0))
    local steep = sqrt(sx * sx + sy * sy)
    if steep > .42 then vx, vy = vx + sx / steep * (steep - .42) * 11, vy + sy / steep * (steep - .42) * 11 end
  end
  if vx == 0 and vy == 0 then return end
  local nx, ny = b.x + vx * dt / 1000, b.y + vy * dt / 1000
  if b.wall and math.max(abs(nx), abs(ny)) > b.wall then nx, ny = math.max(-b.wall, math.min(b.wall, nx)), math.max(-b.wall, math.min(b.wall, ny)) end
  if self:ground(a, nx, ny, b.z - .7, b.z + .8) then b.x, b.y = nx, ny; return end
  -- An edge. Thrown or driving: over it. Else jump when there is something to jump to, and when the bot means to.
  local v = sqrt(vx * vx + vy * vy)
  local slip = b.throw or b.slides or b.car and b.heavy or walks and b.order and b.order.bold
  if b.car and not slip and t >= (b.edge_at or 0) then b.edge_at = t + 100; slip = self:rnd() > b.skill * .9 end
  if slip then
    local lo, hi = 0, 1   -- how much of this step was still on the ground
    for _ = 1, 5 do
      local k = (lo + hi) / 2
      if self:ground(a, b.x + (nx - b.x) * k, b.y + (ny - b.y) * k, b.z - .7, b.z + .8) then lo = k else hi = k end
    end
    b.x, b.y = nx, ny
    return self:drop_bot(b, dt * (1 - lo))
  end
  local ux, uy = vx / v, vy / v
  for d = .5, walks and 3.5 or 4.5, .5 do
    local lx, ly = b.x + ux * d, b.y + uy * d
    local top = self:ground(a, lx, ly, b.z - 8, b.z + 1.05)
    if top and not ((b.careful or walks) and top < b.z - 1.5) then
      if self:rnd() < .012 * (1.6 - b.skill) * (d + 1) * ((b.car or walks) and 0 or 1) then b.x, b.y = b.x + ux * .8, b.y + uy * .8; return self:drop_bot(b, dt, 2) end   -- a bad jump
      d = math.min(d + .6, 4.6)
      local ex, ey = b.x + ux * d, b.y + uy * d
      if not self:ground(a, ex, ey, top - 1, top + 1) then ex, ey = lx, ly end
      b.air = {x0 = b.x, y0 = b.y, x = ex, y = ey, z = top, t0 = t, t1 = t + 200 + floor(d * 130)}
      b.jumped = t
      return
    end
  end
  if walks or b.solid then b.vx, b.vy = 0, 0 end
  b.stuck = t
end
function W:stand(a, b, p)
  if p and b.piece ~= p.id then
    local was = b.piece
    b.piece = p.id
    self:tell(b, "step", {session = b.session, piece = p.id, was = was})
  end
end

-- What sweeps over the stage (beams, walls that move): it throws whoever is in its way and not in the air.
function W:sweep(a, dt)
  local t = self:now()
  for _, p in ipairs(a.moving) do
    if p.kind == "beam" or p.kind == "wall" then
      if self:solid(p) then
        local q = self:pose(p)
        local sz = SIZE[p.kind]
        local c, s = cos(rad(q.yaw)), sin(rad(q.yaw))
        local px, py = p.last_x or q.x, p.last_y or q.y
        for _, b in ipairs(self.order) do
          if a.players[b.session] == b and not b.dead and not b.spectating and not b.fall and not (b.throw and t < b.throw.till) and b.z < q.z - .1 and b.z > q.z - sz[3] - 1.6 then
            local dx, dy = b.x - q.x, b.y - q.y
            local lx, ly = dx * c + dy * s, -dx * s + dy * c
            if abs(lx) < sz[1] / 2 + .2 then
              local key = p.id
              b.side = b.side or {}
              local side = ly >= 0 and 1 or -1
              local was = b.side[key]
              if abs(ly) < 6 then
                -- An AI player's feet have to be over it as long as it is under them (arena_ai_body.hpp: 4.35 m/s up, .25 m to spare).
                local up = b.ai and b.hop and t < b.hop and (t - b.hop_from) / 1000 or 0
                local low = b.ai and p.kind == "beam" and 4.35 * up - 4.9 * up * up < q.z - b.z - .25
                if low and abs(ly) < .73 or not (b.ai and p.kind == "beam") and (was and was ~= side and abs(ly) < 4 or abs(ly) < .5) then
                  local over = not b.ai and q.z <= b.z + 1.2 and (b.hop and t < b.hop)
                  if over then b.side[key] = side
                  elseif abs(ly) < 4 then
                    -- Thrown the way the thing is going.
                    local mx, my = (q.x - px) * 1000 / dt, (q.y - py) * 1000 / dt
                    local m = p.motions and p.motions[1]
                    if m and m.type == "spin" then
                      local w, c = rad(m.rate), m.pivot or q
                      mx, my = -(b.y - c.y) * w, (b.x - c.x) * w
                    end
                    -- As the game does it (arenaKnock): away with its speed and a little more, for most of a second.
                    local d = sqrt(mx * mx + my * my)
                    if d > 2.2 then
                      local v = math.max(3, math.min(14, d * 1.15))
                      b.throw = {x = mx / d * v, y = my / d * v, till = t + 800}
                      b.side[key], self.hits = nil, (self.hits or 0) + 1
                    end
                  end
                else b.side[key] = side end
              else b.side[key] = nil end
            end
          end
        end
        p.last_x, p.last_y = q.x, q.y
      end
    end
  end
end

-- Is something in the way of a shot? Blocks, walls and pillars that stand on the floor of the two.
local THICK = {block = 1.15, pillar = .6, wall = .3}
function W:hidden(a, b, o)
  local dx, dy = o.x - b.x, o.y - b.y
  local d2 = dx * dx + dy * dy
  if d2 < 1 then return false end
  if not a.cover then
    a.cover = {}
    for _, p in pairs(a.pieces) do if THICK[p.kind] and p.z > 1 and p.z < 6 then a.cover[#a.cover + 1] = p end end
    table.sort(a.cover, function(x, y) return x.id < y.id end)
  end
  for _, p in ipairs(a.cover) do
    if self:solid(p) then
      if p.kind == "wall" then
        local c, s = cos(rad(p.yaw or 0)) * 2, sin(rad(p.yaw or 0)) * 2
        local ax, ay = p.x - c - b.x, p.y - s - b.y
        local k = dx * 2 * s - dy * 2 * c
        if abs(k) > 1e-6 then
          local u, v = (ax * 2 * s - ay * 2 * c) / k, (ax * dy - ay * dx) / k
          if u > 0 and u < 1 and v > 0 and v < 1 then return true end
        end
      else
        local k = ((p.x - b.x) * dx + (p.y - b.y) * dy) / d2
        if k > 0 and k < 1 and sqrt((b.x + dx * k - p.x) ^ 2 + (b.y + dy * k - p.y) ^ 2) < THICK[p.kind] then return true end
      end
    end
  end
  return false
end

-- How weapons are used, as armOf and hitChance in server/arena_ai.hpp have it: ms between shots, shots in a burst, the rest after it,
-- reach. What a hit takes of 100: [combat] of the arcade mode, where full health is 200.
W.GUN, W.BLADE = 45 / 2, 70 / 2
local ARMS = {{"melee", 950, 1, 0, 2.1}, {"sniper", 1700, 1, 0, 150}, {"tacrifle", 1000, 1, 0, 130}, {"shotgun", 1000, 1, 0, 28}, {"smg", 130, 6, 750, 55}, {"rifle", 150, 5, 750, 95}, {"revolver", 700, 1, 0, 60}, {"fiftycal", 700, 1, 0, 60}, {"", 420, 1, 0, 60}}
local function arm_of(name) for _, m in ipairs(ARMS) do if name:find(m[1], 1, true) then return m end end end
local function hits(aim, d)
  local at20 = .1 + .5 * aim
  return min(.8, d > 20 and at20 * 20 / d or at20 * (1.35 - .35 * d / 20))
end
-- Shots, blows and rammed cars.
function W:fight(a)
  local t = self:now()
  local mode = a.rules.damage
  for _, b in ipairs(self.order) do
    if a.players[b.session] == b and not b.dead and not b.spectating and not b.frozen and b.weapons and #b.weapons > 0 and mode ~= "none" and t >= (b.shoot_at or 0) then
      local arm = arm_of(b.weapons[1].name)
      local melee, want = arm[1] == "melee", b.ai and b.order and b.order.shoot
      local best, d
      for _, o in ipairs(self.order) do
        if o ~= b and (not b.ai or o.session == want) and a.players[o.session] == o and not o.dead and not o.spectating and not (mode == "teams" and o.team == b.team) then
          local e = sqrt((o.x - b.x) ^ 2 + (o.y - b.y) ^ 2)
          if (not d or e < d) and abs(o.z - b.z) < 3 then best, d = o, e end
        end
      end
      b.aims = b.ai and best and not melee and not self:hidden(a, b, best) or nil
      if not best or d >= arm[5] or best.frozen or not melee and self:hidden(a, b, best) then b.left = nil
      else
        b.left = (b.left or arm[3]) - 1
        b.shoot_at = t + (b.left > 0 and arm[2] or arm[3] > 1 and arm[4] or arm[2])
        if b.left <= 0 then b.left = nil end
        local aim = b.ai and (b.order.aim or .3)
        if not aim then aim = max(.05, .02 + .33 * b.skill) end   -- a person aims like an AI player of that skill
        if self:rnd() < (melee and .45 + .45 * aim or hits(aim, d)) then
          best.hp = best.hp - (melee and W.BLADE or W.GUN)
          self:tell(best, "hit", {session = best.session, by = b.session, damage = melee and 70 or 45})
          if best.hp <= 0 then best.dead = true; best.speed = 0; self:tell(best, "died", {session = best.session, killer = b.session, weapon = b.weapons[1].name, cause = "shot"}) end
        end
      end
    end
  end
  for i, b in ipairs(self.order) do
    if b.car and a.players[b.session] == b and not b.fall then
      for k = i + 1, #self.order do
        local o = self.order[k]
        if o.car and a.players[o.session] == o and not o.fall and abs(o.z - b.z) < 2 and sqrt((o.x - b.x) ^ 2 + (o.y - b.y) ^ 2) < 3 and t >= (b.bump or 0) and t >= (o.bump or 0) then
          local s = math.max(b.speed or 0, o.speed or 0)
          b.bump, o.bump = t + 900, t + 900
          if s > 4 then
            self:tell(o, "car_hit", {session = o.session, by = b.session, speed = s})
            self:tell(b, "car_hit", {session = b.session, by = o.session, speed = s})
            local dx, dy = o.x - b.x, o.y - b.y
            local d = math.max(.1, sqrt(dx * dx + dy * dy))
            if b.heavy then break end
            if not o.frozen then o.throw = {x = dx / d * s * .5, y = dy / d * s * .5, till = t + 300} end
            if not b.frozen then b.throw = {x = -dx / d * s * .4, y = -dy / d * s * .4, till = t + 300} end
          end
        end
      end
    end
  end
end
-- Cars with weight stop each other: most of the speed towards the other one is shared.
function W:bodies(a)
  for i, b in ipairs(self.order) do
    if b.car and b.heavy and a.players[b.session] == b and not b.fall and not b.spectating then
      for k = i + 1, #self.order do
        local o = self.order[k]
        local dx, dy = (o.x or 0) - (b.x or 0), (o.y or 0) - (b.y or 0)
        local d = sqrt(dx * dx + dy * dy)
        if o.car and a.players[o.session] == o and not o.fall and not o.spectating and d < 2.8 and d > .01 and abs(o.z - b.z) < 1.5 then
          local nx, ny = dx / d, dy / d
          local c = (b.vx - o.vx) * nx + (b.vy - o.vy) * ny
          if c > 0 then
            if not b.frozen then b.vx, b.vy = b.vx - nx * c * .6, b.vy - ny * c * .6 end
            if not o.frozen then o.vx, o.vy = o.vx + nx * c * .6, o.vy + ny * c * .6 end
          end
          local push = (2.8 - d) / 2
          if not b.frozen then b.x, b.y = b.x - nx * push, b.y - ny * push end
          if not o.frozen then o.x, o.y = o.x + nx * push, o.y + ny * push end
        end
      end
    end
  end
end
function W:shove(a, b, o, force)
  local t = self:now()
  local dx, dy = o.x - b.x, o.y - b.y
  local d = math.max(.1, sqrt(dx * dx + dy * dy))
  o.throw = {x = dx / d * (force or 7), y = dy / d * (force or 7), till = t + 450}
  self:tell(o, "shoved", {session = o.session, by = b.session})
end

-- Shoving: whoever wants to and is close enough, once in 1.2 s.
function W:shoves(a)
  local t = self:now()
  if not a.rules.shove then return end
  for _, b in ipairs(self.order) do
    local o = b.ai and a.players[b.session] == b and b.order and b.order.shove and self.bots[b.order.shove]
    if o and t >= (b.shove_at or 0) and not b.dead and not b.spectating and not b.fall and not b.air and not b.frozen and not b.car and a.players[o.session] == o and o ~= b
       and not o.dead and not o.spectating and not o.fall and not o.frozen and abs(o.z - b.z) < 1.8 and sqrt((o.x - b.x) ^ 2 + (o.y - b.y) ^ 2) < 2.4 then
      b.shove_at, b.order.shove = t + 800, nil
      self:shove(a, b, o)
    end
    if b.wants_shove and a.players[b.session] == b and not b.dead and not b.spectating and not b.fall and not b.air and not b.frozen and t >= (b.shove_at or 0) then
      for _, o in ipairs(self.order) do
        if o ~= b and a.players[o.session] == o and not o.dead and not o.spectating and not o.fall and not o.air and not o.frozen and abs(o.z - b.z) < 1 and sqrt((o.x - b.x) ^ 2 + (o.y - b.y) ^ 2) < 1.8 then
          b.shove_at = t + 1200
          if self:rnd() < .45 + b.skill * .5 then self:shove(a, b, o) end
          break
        end
      end
    end
  end
end

-- What is due until `till`, each event at its own moment: the server's clock stands at it when the resource hears of it.
function W:deliver(till)
  while true do
    local k
    for i, m in ipairs(self.out) do
      local o = self.out[k]
      if m.at <= till and (not o or m.at < o.at or m.at == o.at and m.n < o.n) then k = i end
    end
    if not k then break end
    local m = table.remove(self.out, k)
    if m.at > self:now() then self.s:advance(m.at - self:now()) end
    self.s:emit(m.name, m.e, "sixm")
  end
  if till > self:now() then self.s:advance(till - self:now()) end
end
-- One step. think(w, arena, bot) sets where a bot wants to go; a bot looks ten times a second, not all at the same moment.
W.STEP = 50
function W:tick(think)
  self.step = (self.step or 0) + 1
  local till = self:now() + W.STEP
  for _, a in pairs(self.arenas) do
    for _, b in ipairs(self.order) do
      if a.players[b.session] == b then
        if b.ai then self:obey(a, b)
        elseif think and (self.step + b.serial) % 2 == 0 and not b.idle and not b.dead and not b.spectating then think(self, a, b) end
        if b.press and not b.frozen then self:tell(b, "key", {session = b.session, key = b.press == "alt" and "alt" or "action"}) end
        b.press = nil
        self:step_bot(a, b, W.STEP)
      end
    end
    self:sweep(a, W.STEP)
    self:shoves(a)
    self:fight(a)
    if a.trails then self:trails(a) end
    self:bodies(a)
    for i = #(a.paint or {}), 1, -1 do if a.paint[i].at <= till then local q = table.remove(a.paint, i); q.p.colour = q.colour end end
  end
  self:deliver(till)
end

return W
