-- One match: a game, its rounds, its players, on an arena that the room keeps from match to match. The game says what happens
-- (docs/developers/ARCADE.md); this file does everything that is the same in all of them: loading, 3-2-1, who is in and out,
-- places and points, the HUD, people who leave, come late or crash, and a game with a mistake in it. Some of the players may be
-- AI players: the engine moves them, ai.lua thinks for them, and here they are players like everybody else, only never a reason to go on.
local K = require("kit")
local T = require("texts")
local AI = require("ai")
require("heads")
require("wheel")

local M = {POINTS = {10, 7, 5, 3, 2, 1}}
local TICK = 100
local ALONE = 12000   -- how long a round goes on when no person is in it any more
local now = msix.time.now_ms
local arena = msix.arena
local matches = {}   -- arena -> match
M.matches = matches

-- A call to the engine that must not stop the match: a player who has just gone makes some of them fail.
local function try(fn, q)
  local ok, r = pcall(fn, q)
  if ok then return r == nil and true or r end
  msix.log.debug("arcade: ", tostring(r))
  return nil
end
local function fill(text, t) return (text:gsub("{([a-z_]+)}", function(k) return t and t[k] ~= nil and tostring(t[k]) or "" end)) end
M.fill = fill
local function place_word(n)
  local w = T.core.place
  if n % 100 >= 11 and n % 100 <= 13 then return n .. w.th end
  return n .. (w[({"st", "nd", "rd"})[n % 10] or "th"])
end
M.place_word = place_word

-- ---- the round, as a game sees it -----------------------------------------------------------------------------------------
local Round = {}
Round.__index = Round

function Round:now() return now() end
function Round:t() return now() - self.t0 end                    -- ms since GO
function Round:alive()
  local out = {}
  for _, p in ipairs(self.players) do if p.alive then out[#out + 1] = p end end
  return out
end
function Round:count() local n = 0; for _, p in ipairs(self.players) do if p.alive then n = n + 1 end end return n end
function Round:after(ms, fn) self.nth = (self.nth or 0) + 1; self.todo[#self.todo + 1] = {at = now() + ms, fn = fn, n = self.nth} end
function Round:every(ms, fn) self.nth = (self.nth or 0) + 1; self.todo[#self.todo + 1] = {at = now() + ms, fn = fn, every = ms, n = self.nth} end
function Round:say(key, t)
  local w = self.words[key] or T.core[key] or key
  return type(w) == "table" and w or fill(w, t)
end
function Round:colour(name) return T.colours[name] or name end
function Round:by(session) return self.m.by[session or ""] end

-- Pieces.
function Round:set(ids, state, in_ms)
  if self.view then self.view:set(ids, state, now() + (in_ms or 0), now()) end
  if #ids > 0 then try(arena.set, {arena = self.m.arena, ids = ids, state = state, in_ms = in_ms}) end
end
function Round:paint(ids, colour, in_ms)
  if self.view then self.view:paint(ids, colour, now() + (in_ms or 0), now()) end
  if #ids > 0 then try(arena.set, {arena = self.m.arena, ids = ids, colour = colour, in_ms = in_ms}) end
end
function Round:drop(ids, warn_ms, how)   -- blinks (or cracks), then falls
  if #ids == 0 then return end
  if warn_ms > 0 then self:set(ids, how or "warn") end
  self:set(ids, "fall", warn_ms)
end
function Round:move(ids, motion, in_ms)
  if self.view then self.view:move(ids, motion, now() + (in_ms or 0)) end
  if #ids > 0 then try(arena.move, {arena = self.m.arena, ids = ids, motion = motion, in_ms = in_ms}) end
end
function Round:marks(list, p)
  if self.view then self.view:mark(list, p and p.session) end
  if #list > 0 and not (p and p.ai) then try(arena.marks, {arena = self.m.arena, marks = list, to = p and p.session}) end
end
function Round:unmark(ids, p)
  if self.view then self.view:unmark(ids, p and p.session) end
  if p and p.ai then return end
  try(arena.unmark, {arena = self.m.arena, ids = ids, all = not ids or nil, to = p and p.session})
end
function Round:rules(t)
  local q = {arena = self.m.arena}
  for k, v in pairs(t) do q[k] = v end
  if self.view and t.shove ~= nil then self.view.shove = t.shove end
  try(arena.rules, q)
end

-- Words on the screen: p nil = everybody. An AI player has no screen; what is said to all it hears.
function Round:hud(p, t)
  local v = self.view
  if v and not p then
    if t.banner then v.banner = {title = t.banner.title, colour = t.banner.colour, tone = t.banner.tone, at = now()} end
    if t.goal then v.goal = t.goal.title end
    if t.clock ~= nil then v.ends = t.clock and t.clock.ends_ms or nil end
  end
  if p and (p.ai or not p.here) then return end
  for _, k in ipairs({"goal", "keys"}) do   -- for who comes back
    if t[k] ~= nil then
      if p then p.d.screen = p.d.screen or {}; p.d.screen[k] = t[k]
      else for _, q in ipairs(self.players) do if q.d.screen then q.d.screen[k] = nil end end end
    end
  end
  t.arena, t.session = self.m.arena, p and p.session
  try(arena.hud, t)
end
function Round:banner(p, title, text, o)
  o = o or {}
  self:hud(p, {banner = {title = title, text = text or "", colour = o.colour, ms = o.ms or 2500, tone = o.tone or "info"}})
end
function Round:toast(p, text, tone) self:hud(p, {toast = {text = text, tone = tone or "info"}}) end
function Round:goal(p, title, text, progress) self:hud(p, {goal = title and {title = title, text = text or "", progress = progress} or false}) end
function Round:clock(ms, urgent_s)
  self.clock_ends = ms and now() + ms or nil
  self:hud(nil, {clock = ms and {ends_ms = now() + ms, urgent_s = urgent_s or 10} or false})
end
function Round:redraw() self.dirty = true end

-- Where everybody is: p.x y z speed heading piece in_car, not older than 150 ms. Whoever was just put somewhere (there: false)
-- is at that place until their game says so: the positions still on their way are from before.
function Round:poses()
  if self.posed and now() - self.posed < 150 then return end
  self.posed = now()
  local st = try(arena.state, {arena = self.m.arena})
  if type(st) ~= "table" then return end
  for _, s in ipairs(type(st.players) == "table" and st.players or {}) do
    local p = self.m.by[s.session]
    if p and s.x and s.there ~= false then
      p.x, p.y, p.z, p.speed, p.heading, p.piece, p.in_car, p.seen = s.x, s.y, s.z, s.speed or 0, s.heading or 0, s.piece, s.in_car, now()
      if p.alive and not p.down and p.at and not p.moved and K.dist(p, p.at) > 1.5 then p.moved = true end
    end
  end
end
-- The living, as positions (who has none yet is left out).
function Round:where(not_p)
  local out = {}
  for _, p in ipairs(self.players) do if p.alive and p ~= not_p and p.x and not p.down then out[#out + 1] = p end end
  return out
end

function Round:score(p, n)
  p.score = p.score + n
  if n > 0 then p.score_at = now() end
  self.dirty = true
end
function Round:give(p, names, o)
  if not p.here then return end
  local list = {}
  p.armed = names[1]
  for _, name in ipairs(names) do
    local w = M.weapons[name]
    if w then list[#list + 1] = {name = w.name, ammo = o and o.ammo or w.ammo} end
  end
  try(arena.loadout, {arena = self.m.arena, session = p.session, weapons = list, health = o and o.health})
end
function Round:weapon(name) local w = M.weapons[name]; return w and (T.weapons[name] or w.say) or name end
function Round:push(p, x, y, z, ragdoll_ms) try(arena.push, {arena = self.m.arena, session = p.session, by = {x = x, y = y, z = z}, ragdoll_ms = ragdoll_ms}) end

-- The wall of light behind a car, on or off: {length_m, height_m}.
function Round:trail(p, on, o)
  if self.view then self.view.trails[p] = on and {first = 1, length = o and o.length_m or 60} or nil end
  try(arena.trail, {arena = self.m.arena, session = p.session, on = on, colour = p.colour, length_m = o and o.length_m, height_m = o and o.height_m})
end
-- Into a car of the round's own model.
function Round:seat(p, at)
  self.model = self.model or self.rng:pick(M.cars[self.def.car])
  if try(arena.car, {arena = self.m.arena, session = p.session, model = self.model, at = {x = at.x, y = at.y, z = at.z, heading = at.heading or 0}, colour = p.colour,
                     locked = true, strong = self.def.strong}) then p.car = true end
end

-- How fast somebody runs, 0.8 to 1.2; 1 again with the next round. A server without it does not mind.
function Round:pace(p, factor)
  if not arena.pace or (p.pace or 1) == factor or not p.here then return end
  p.pace = factor
  try(arena.pace, {arena = self.m.arena, session = p.session, factor = factor})
end

local function watch(m, p, on) try(arena.spectate, {arena = m.arena, session = p.session, on = on}) end
function Round:watch(p, on) watch(self.m, p, on) end
function Round:hold(p, on) try(arena.freeze, {arena = self.m.arena, session = p.session, on = on}) end
-- After p.team or p.colour changed: the engine's rules and everybody's screens go by it.
function Round:side(p) p.turned = (p.turned or 0) + 1; try(arena.enter, {arena = self.m.arena, session = p.session, team = p.team, colour = p.colour}) end
-- The player goes there now. Falls and deaths the server still tells of from before are not counted for a moment.
function Round:put(p, at, frozen_ms)
  p.at, p.x, p.y, p.z, p.placed = at, at.x, at.y, at.z, (p.placed or 0) + 1
  p.safe, p.piece, p.down = now() + 1200, nil, nil
  try(arena.place, {arena = self.m.arena, session = p.session, at = {x = at.x, y = at.y, z = at.z, heading = at.heading or 0}, frozen_ms = frozen_ms or 0})
end
-- Back into the game after a fall or a death: `ms` later when dead, at once but held for `ms` after a fall.
function Round:back(p, at, ms, died, fn)
  p.down = true
  local r = self
  local function go(frozen)
    if r.over or not p.alive or not p.here then return end
    r:put(p, type(at) == "function" and at() or at, frozen)
    if fn then fn() end
  end
  if died then self:after(ms, function() go(300) end) else go(ms) end
end
-- Out of this round. why: "fell", "died", "left" or a word of the game's own. quiet: the game says itself what happened.
function Round:out(p, why, quiet)
  if not p.alive or self.over then return end
  p.alive, p.out_at, p.down = false, now(), nil
  self.dirty, self.outs = true, self.outs + 1
  local left = self:count()
  if p.here then
    self:banner(p, self:say("out"), self:say("out_place", {place = place_word(left + 1), of = #self.players}), {tone = "bad", ms = 3000})
    self:after(why == "died" and 1800 or 0, function() if p.here and not p.alive then watch(self.m, p, true) end end)
  end
  if not quiet and why ~= "left" and left > 0 then self:toast(nil, self:say(why == "died" and "x_died" or why == "fell" and "x_fell" or "x_out", {name = p.name, left = left})) end
  if self.def.out then self.m.guard(self.m, "out", self.def.out, self, p, why) end
end
function Round:finish() self.ending = true end

-- Sorts the list and returns each one's place: 1, 1, 3 when two are first. better(a, b): true, false, or nil when they are equal.
function M.placed(list, better)
  table.sort(list, function(a, b)
    if a == b then return false end
    local v = better(a, b)
    if v ~= nil then return v end
    return a.pid < b.pid   -- only which line comes first
  end)
  local place = {}
  for i, p in ipairs(list) do place[p] = i > 1 and better(list[i - 1], p) == nil and place[list[i - 1]] or i end
  return place
end

-- ---- places ---------------------------------------------------------------------------------------------------------------
-- One order for each kind of game: when it happened, then what the game counts. Still equal: they share the place, and both get
-- its points. Nothing is ever drawn by lot.
local ORDER = {
  up = function(a, b, def)       -- the longer up the better
    if a.alive ~= b.alive then return a.alive end
    if not a.alive and a.out_at ~= b.out_at then return a.out_at > b.out_at end
    if a.score ~= b.score then return a.score > b.score end
    if def.count_plates and a.plates ~= b.plates then return a.plates > b.plates end
  end,
  score = function(a, b)       -- more points; equal: who had them first
    if a.score ~= b.score then return a.score > b.score end
    if a.score_at ~= b.score_at then return a.score_at < b.score_at end
  end,
  finish = function(a, b)      -- first home; the others by how far they came
    if (a.home or 1e15) ~= (b.home or 1e15) then return (a.home or 1e15) < (b.home or 1e15) end
    if a.score ~= b.score then return a.score > b.score end
    if a.score_at ~= b.score_at then return a.score_at < b.score_at end
  end,
}
local function ranking(r)
  local list = {}
  for _, p in ipairs(r.players) do list[#list + 1] = p end
  local order = r.def.order and function(a, b) return r.def.order(r, a, b) end or function(a, b) return ORDER[r.def.rank or "up"](a, b, r.def) end
  local function better(a, b)   -- true, false or nil: as good
    if a.here ~= b.here then return a.here end          -- who left is behind everybody who stayed
    if not a.here and a.left_at ~= b.left_at then return a.left_at > b.left_at end
    return order(a, b)
  end
  return list, M.placed(list, better)
end

-- ---- the match ------------------------------------------------------------------------------------------------------------
local function present(m) local l = {}; for _, p in ipairs(m.list) do if p.here then l[#l + 1] = p end end return l end
M.present = present
-- Worth going on: two players, and at least one of them a person.
local function enough(m)
  local n, people = 0, 0
  for _, p in ipairs(m.list) do if p.here then n = n + 1; if not p.ai then people = people + 1 end end end
  return n >= 2 and (people > 0 or m.robots)
end
local function changed(m) if m.on_change then m.on_change(m) end end

-- A game's function. A mistake in one is written down; three of them, or a call the server had to cut off, end the match.
local function guard(m, name, fn, ...)
  if not fn then return end
  m.busy = name
  local ok, r = pcall(fn, ...)
  m.busy = nil
  if ok then return r end
  m.faults = m.faults + 1
  msix.log.error("arcade: " .. m.def.id .. "." .. name .. ": " .. tostring(r))
  if m.faults >= 3 then m.broken = true end
end
local function hook(r, name, ...) return guard(r.m, name, r.def[name], r, ...) end

local function sides(m, r)
  local n = #r.players
  local k = r.def.sides and r.def.sides(n) or 0
  local colours = r.def.colours or K.COLOURS
  for _, p in ipairs(r.players) do p.team, p.colour = nil, nil end
  if k < 2 then
    if r.def.colour_each then for i, p in ipairs(r.rng:shuffle({table.unpack(r.players)})) do p.colour = colours[(i - 1) % #colours + 1] end end
    return
  end
  -- Parties stay together as long as the teams stay even; people before AI players, so that each team gets its share of them.
  local groups, by = {}, {}
  for _, p in ipairs(r.rng:shuffle({table.unpack(r.players)})) do
    local key = p.party or p
    if not by[key] then by[key] = {}; groups[#groups + 1] = by[key] end
    table.insert(by[key], p)
  end
  for i, g in ipairs(groups) do g.i, g.ai = i, g[1].ai or false end
  table.sort(groups, function(a, b) if a.ai ~= b.ai then return b.ai end if #a ~= #b then return #a > #b end return a.i < b.i end)
  local size, first = {}, r.rng:int(0, k - 1)
  for t = 1, k do size[t] = 0 end
  local function smallest()
    local best
    for o = 0, k - 1 do local t = (first + o) % k + 1; if not best or size[t] < size[best] then best = t end end
    return best
  end
  local most = math.ceil(n / k)
  for _, g in ipairs(groups) do
    local t = smallest()
    for _, p in ipairs(g) do
      if size[t] >= most then t = smallest() end
      p.team, p.colour, size[t] = t, colours[t], size[t] + 1
    end
  end
  r.teams = k
end

-- Into the arena, to their place on the stage. False: not now (dead, loading, the connection held).
local function bring(m, p, at)
  p.inside = try(arena.enter, {arena = m.arena, session = p.session, at = {x = at.x, y = at.y, z = at.z, heading = at.heading or 0}, team = p.team, colour = p.colour, frozen = true}) and true or false
  return p.inside
end
-- Told once a match; tried again while it goes on.
local function outside(m, p)
  p.alive, p.watching = false, true
  if not p.told then p.told = true; if m.on_outside then m.on_outside(p) end end
end

-- An AI player goes: its place is somebody's now, or it was sent away. It is in no result.
local function dismiss(m, p)
  p.here, p.alive, p.inside, p.left_at, p.sent_off = false, false, false, now(), true
  try(arena.ai_remove, {session = p.session})
end
local function change_places(m)
  for _, p in ipairs(m.list) do
    if p.ai and p.here then
      local q = p.place_for
      if q and not q.here then p.place_for, q = nil, nil end   -- gone again before the round came: the AI player stays
      if p.dropped or q and q.inside then dismiss(m, p) end
    end
  end
end

local function load_round(m)
  if m.ai then
    change_places(m)
    if m.round > 0 and not enough(m) then m.over_now = true; return end
  end
  local r = setmetatable({m = m, def = m.def, words = T.games[m.def.id] or {}, players = present(m), todo = {}, outs = 0, round = m.round + 1, rounds = m.rounds, data = {}}, Round)
  m.round, m.r, m.phase, m.loaded = m.round + 1, r, "loading", now()
  r.rng = K.rng(m.seed + m.round * 7919)
  for i, p in ipairs(r.players) do
    p.alive, p.out_at, p.score, p.score_at, p.home, p.plates, p.trod, p.down, p.watching, p.piece, p.x, p.armed, p.d = true, nil, 0, 0, nil, 0, nil, nil, nil, nil, nil, nil, {}
    p.rounds = p.rounds + 1
  end
  sides(m, r)
  local stage = guard(m, "make", m.def.make, #r.players, r.rng, r)
  if not stage or #stage.spawns == 0 then m.broken = true; return end
  r.stage = stage
  -- Teams have their own ends; else everybody draws a place.
  local free = {}
  for i, s in ipairs(stage.spawns) do s.i = i; free[#free + 1] = s end
  if #free > #r.players and not stage.spread and not stage.spawns[1].team then for i = #free, #r.players + 1, -1 do free[i] = nil end end
  r.rng:shuffle(free)
  -- A grid: who stood in front in the first round stands behind in the second, and so on.
  local grid = {}
  if stage.grid and m.round % 2 == 0 then
    local line = {table.unpack(r.players)}
    for i, p in ipairs(line) do grid[p] = (p.first or r.rng:float(1, #line)) + i * .001 end
    table.sort(line, function(a, b) return grid[a] > grid[b] end)
    for i, p in ipairs(line) do grid[p] = i end
  end
  for i, p in ipairs(r.players) do
    local at
    if grid[p] then for k, s in ipairs(free) do if s.i == grid[p] then at = table.remove(free, k); break end end end
    if p.team then
      for k, s in ipairs(free) do if s.team == p.team then at = table.remove(free, k); break end end
    end
    if not at and stage.spread then at = K.far_spawn(r.rng, #free > 0 and free or stage.spawns, r:where(p)); for k, s in ipairs(free) do if s == at then table.remove(free, k); break end end end
    p.at = at or table.remove(free) or stage.spawns[(i - 1) % #stage.spawns + 1]
    p.x, p.y, p.z, p.first = p.at.x, p.at.y, p.at.z, p.at.i
    p.played_in, p.returning = r, nil
  end

  try(arena.freeze, {arena = m.arena, on = true})
  try(arena.unmark, {arena = m.arena, all = true})
  r:hud(nil, {top = false, board = false, goal = false, clock = false, keys = false})
  local rules = {arena = m.arena, damage = "none", fall_damage = false, shove = false, cars_burn = false}
  for k, v in pairs(m.def.rules or {}) do rules[k] = v end
  try(arena.rules, rules)
  if not try(arena.build, {arena = m.arena, pieces = stage.pieces, replace = true}) then m.broken = true; return end
  if m.ai then AI.round(m, r); r.view.shove = rules.shove end
  r:set(stage.gone, "gone")
  r:marks(stage.marks)
  m.waiting = {}
  for _, p in ipairs(r.players) do
    r:pace(p, 1)
    local at = {x = p.at.x, y = p.at.y, z = p.at.z, heading = p.at.heading or 0}
    if p.inside then
      watch(m, p, false)
      if p.car then try(arena.uncar, {arena = m.arena, session = p.session}); p.car = nil end
      if not try(arena.enter, {arena = m.arena, session = p.session, at = at, team = p.team, colour = p.colour, frozen = true}) then
        try(arena.place, {arena = m.arena, session = p.session, at = at})
      end
      try(arena.loadout, {arena = m.arena, session = p.session, weapons = {}})
      try(arena.freeze, {arena = m.arena, session = p.session, on = true})
      m.waiting[p.session] = true
    else
      bring(m, p, at)
      m.waiting[p.session] = true   -- also when it did not work: tried again until the wait is over
    end
  end
  local first = m.round == 1
  m.wait_until = now() + (first and 17000 or 6000)
  m.show_until = now() + (first and 5000 or 1500)
  r:banner(nil, first and r.words.name or r:say("round_n", {n = m.round, of = m.rounds}), r.words.rule, {ms = first and 7000 or 4000})
  changed(m)
end

local function count_down(m)
  local r = m.r
  m.phase, m.waiting = "count", nil
  for i = #r.players, 1, -1 do   -- who could not come in watches this round
    local p = r.players[i]
    if p.here and not p.inside then
      table.remove(r.players, i)
      p.rounds = p.rounds - 1
      outside(m, p)
    end
  end
  if #r.players < 2 then m.broken = true; return end
  r.t0 = now() + 3200
  for _, p in ipairs(r.players) do
    if p.here and p.alive then   -- not somebody who left this round and is back to watch
      if m.def.car then
        r:seat(p, p.at)
        try(arena.freeze, {arena = m.arena, session = p.session, on = true})
      end
      if m.def.armed then hook(r, "armed", p) end
    end
  end
  if m.def.keys then r:hud(nil, {keys = m.def.keys(r)}) end
  r:hud(nil, {count = {from_ms = r.t0, n = 3}})
  r.dirty = true
end

local function go(m)
  local r = m.r
  m.phase, r.t0, r.last_tick = "play", now(), now()
  try(arena.freeze, {arena = m.arena, on = false})
  r.ends = now() + m.def.limit_s * 1000
  if m.def.clock then r:clock(m.def.limit_s * 1000) end
  for _, p in ipairs(r.players) do p.safe = now() + 300 end
  hook(r, "start")
  if m.def.step then   -- the plate one starts on was stepped on before GO
    r:poses()
    for _, p in ipairs(r:where()) do if p.piece then p.trod = p.piece; hook(r, "step", p, {piece = p.piece}) end end
  end
  changed(m)
end

-- What a round is worth: by its place, or (sum: everybody plays every part once) what was scored in it.
local function worth(m, p, place) return m.def.sum and math.floor(p.score) or M.POINTS[place] or 0 end
-- Two names with "(AI)" behind them are too wide for one line.
local function short(name) return (name:gsub(" %(AI%)$", "")) end
local function close_round(m)
  local r = m.r
  r.over, m.phase = true, "pause"
  m.next_at = now() + 4200   -- whatever a game's own counting below does, the match goes on
  hook(r, "closing")
  local list, place = ranking(r)
  r.list, r.place = list, place
  local first = {}
  for _, p in ipairs(list) do if place[p] == 1 then first[#first + 1] = p end end
  m.lengths[#m.lengths + 1] = now() - r.t0
  local wait = 0   -- how long somebody had to watch
  for _, p in ipairs(r.players) do if p.here and p.out_at and not p.ai then wait = math.max(wait, now() - p.out_at) end end
  m.log[#m.log + 1] = {ms = now() - r.t0, wait = wait, spawn = list[1] and list[1].first, spawns = #r.stage.spawns, shared = #first > 1 and #first or nil}
  for _, p in ipairs(list) do
    local i = place[p]
    p.last = i
    if p.here then p.points = p.points + worth(m, p, i) end
    if m.def.fine then p.fine = (p.fine or 0) + m.def.fine(r, p) end
    if i == 1 and p.here then p.wins = p.wins + 1 end
    if m.def.best and p.here then
      local v = m.def.best(r, p)
      if v and (not p.best or (m.def.best_low and v < p.best) or (not m.def.best_low and v > p.best)) then p.best = v end
    end
  end
  local last = m.round >= m.rounds or not enough(m)
  local won = #first == 1 and r:say("x_won", {name = first[1].name}) or #first == 2 and r:say("two_won", {name = short(first[1].name), other = short(first[2].name)}) or r:say("many_won", {n = #first})
  for _, p in ipairs(list) do
    if p.here then
      local i = place[p]
      r:banner(p, i > 1 and won or #first == 1 and r:say("you_won") or r:say("you_share"), r:say("round_points", {place = place_word(i), points = worth(m, p, i)}),
               {tone = i == 1 and "good" or "info", ms = 3800})
    end
  end
  r:hud(nil, {clock = false, goal = false, keys = false})
  if m.ai then AI.rest(m, r) end
  r.dirty = true
  m.next_at = now() + (last and 3000 or 4200)
  m.last = last
  changed(m)
end

-- The places of the match: points; equal: what the game calls finer, then the better last round (not with sum); still equal: shared. Who left is behind everybody who stayed.
local function result(m)
  local list = {}
  for _, p in ipairs(m.list) do if p.rounds > 0 and not p.sent_off then list[#list + 1] = p end end
  local place = M.placed(list, function(a, b)
    if a.here ~= b.here then return a.here end
    if not a.here then if a.left_at ~= b.left_at then return a.left_at > b.left_at end return nil end
    if a.points ~= b.points then return a.points > b.points end
    -- What the game calls finer, in all rounds together, comes before the last round: the parts or places in that are not equal.
    if (a.fine or 0) ~= (b.fine or 0) and a.rounds == b.rounds then return (a.fine or 0) > (b.fine or 0) end
    if m.def.sum then return nil end
    if (a.last or 99) ~= (b.last or 99) then return (a.last or 99) < (b.last or 99) end
  end)
  for _, p in ipairs(list) do p.place = place[p] end
  return list
end

local function stop_timer(m) if m.timer then msix.timer.cancel(m.timer); m.timer = nil end end
local function finish(m, broken)
  if m.phase == "over" then return end
  m.phase = "over"
  stop_timer(m)
  matches[m.arena] = nil
  if m.r then m.r.over = true end
  m.results = broken and {} or result(m)
  m.was_broken = broken
  if m.on_end then m.on_end(m) end
end

local function run_due(r)
  local t, due = now(), nil
  for i = #r.todo, 1, -1 do
    local e = r.todo[i]
    if t >= e.at then
      due = due or {}
      due[#due + 1] = e
      if e.every then e.at = e.at + e.every else table.remove(r.todo, i) end
    end
  end
  if not due then return end
  table.sort(due, function(a, b) if a.at ~= b.at then return a.at < b.at end return a.n < b.n end)
  for _, e in ipairs(due) do guard(r.m, "after", e.fn) end
end

-- The two lines at the top and the list at the side, for each player their own; sent when something changed, twice a second at most.
local function draw(m)
  local r = m.r
  if not r.dirty or (r.drawn and now() - r.drawn < 500) then return end
  r.dirty, r.drawn = false, now()
  local over = r.over
  local list, place = r.list, r.place
  if not list then list, place = ranking(r) end
  local up = r.def.rank == nil or r.def.rank == "up"
  for _, me in ipairs(m.list) do
    if me.here and me.inside and not me.ai then
      local plays = me.played_in == r   -- a game knows only its round's players
      local top = {}
      if m.rounds > 1 then top[#top + 1] = {label = r:say("round"), value = m.round .. " / " .. m.rounds} end
      if up then top[#top + 1] = {label = r:say("still_up"), value = r:count() .. " / " .. #r.players} end
      for _, t in ipairs(plays and r.def.top and guard(m, "top", r.def.top, r, me) or {}) do if #top < 4 then top[#top + 1] = t end end
      local rows, title = {}, nil
      local own = not over and r.def.board and guard(m, "board", r.def.board, r, me)
      if own then rows, title = own.rows, own.title end
      local mine
      for i, p in ipairs(own and {} or list) do
        if p == me then mine = i end
        if i <= 7 or p == me or (i == 8 and mine) then
          rows[#rows + 1] = {place = place[p], name = p.name, note = over and r:say("n_points", {n = p.points}) or r.def.note and tostring(r.def.note(r, p, me) or "") or "",
                             colour = p.colour, me = p == me or nil, out = not p.alive or nil}
        end
      end
      title = title or plays and r.def.title and r.def.title(r, me) or r.words.name
      local key = {title}
      for _, t in ipairs(top) do key[#key + 1] = t.label .. t.value end
      for _, w in ipairs(rows) do key[#key + 1] = (w.place or "") .. w.name .. (w.note or "") .. tostring(w.out) .. tostring(w.colour) end
      key = table.concat(key, "|")
      if me.drawn ~= key then
        me.drawn = key
        r:hud(me, {top = #top > 0 and top or false, board = {title = title, rows = rows}})
      end
    end
  end
end

-- Is a person still in this round? Who is home has nothing to do in it any more.
local function people_play(r)
  if r.m.robots then return true end
  for _, p in ipairs(r.players) do if p.here and p.alive and not p.ai and not p.home then return true end end
  return false
end
local function people_here(m) if m.robots then return true end for _, p in ipairs(m.list) do if p.here and not p.ai then return true end end return false end
local function tick(m)
  if m.phase == "over" then return end
  -- Still set: the server cut the last call off (it took too long). It may happen once.
  if m.busy then
    msix.log.error("arcade: " .. m.def.id .. "." .. m.busy .. " took too long")
    m.busy, m.faults = nil, m.faults + 1
    if m.faults >= 3 then m.broken = true end
  end
  if m.over_now or m.ai and not people_here(m) then return finish(m) end   -- robots do not play for nobody
  if m.phase == "loading" and not m.waiting then m.broken = true end   -- cut off while the round was being made
  if m.broken then return finish(m, true) end
  local r, t = m.r, now()
  if m.phase == "loading" then
    if t - (m.tried or 0) >= 1000 then
      m.tried = t
      for _, p in ipairs(r.players) do if p.here and not p.inside then bring(m, p, p.at) end end
    end
    if (next(m.waiting) == nil or t >= m.wait_until) and t >= m.show_until then
      if not enough(m) then return finish(m) end
      count_down(m)
    end
  elseif m.phase == "count" then
    if t >= r.t0 then go(m) end
  elseif m.phase == "play" then
    run_due(r)
    if t - r.last_tick >= (m.def.every or 250) then
      r.last_tick = t
      hook(r, "tick", t - r.t0)
    end
    if m.ai and m.phase == "play" then guard(m, "ai", AI.tick, m, r) end
    if t - (r.swept or 0) >= 1000 then
      r.swept = t
      for _, p in ipairs(m.list) do if p.here and not p.inside then M.let_in(m, p) end end
      r:poses()
      for _, p in ipairs(r.players) do if p.alive and p.here and p.z and p.z < K.KILL - 2 and p.seen == r.posed then M.fell(m, p) end end
    end
    if m.phase ~= "play" then return end
    if (m.def.rank or "up") == "up" and not m.def.own_end and r:count() <= 1 then r.ending = true end
    if m.def.done and hook(r, "done") then r.ending = true end
    -- Nobody waits for robots: without a person in it the round has a few seconds left, then its own order counts.
    if not m.ai or people_play(r) then r.alone = nil else r.alone = r.alone or t end
    if t >= r.ends or r.alone and t - r.alone >= ALONE then
      if not r.timed_out then r.timed_out = true; hook(r, "timeout") end
      r.ending = true
    end
    if not enough(m) then r.ending = true end
    if r.ending then close_round(m) end
  elseif m.phase == "pause" then
    run_due(r)
    if t >= m.next_at then
      if m.last or not enough(m) then return finish(m) end
      load_round(m)
    end
  end
  if m.r and m.r.t0 and m.phase ~= "loading" then draw(m) end
end

-- ---- from outside ---------------------------------------------------------------------------------------------------------
local function member(q) return {session = q.session, pid = q.pid, name = q.name, party = q.party, ai = q.ai or nil, skill = q.skill, points = 0, rounds = 0, wins = 0, here = true, inside = q.inside, score = 0, score_at = 0, plates = 0, d = {}} end

-- q = {arena, def, players = {{session, pid, name, party, inside, ai, skill}}, rounds, seed, on_change(m), on_end(m)}. An AI player
-- (ai = true, skill 0 to 1) has the session msix.arena.ai_add gave and a pid below 0. m.results: its row says ai = true.
-- robots = true: AI players alone are enough (test/fair.lua).
function M.start(q)
  local m = {arena = q.arena, def = q.def, list = {}, by = {}, rounds = q.rounds, round = 0, seed = q.seed, on_change = q.on_change, on_end = q.on_end, on_outside = q.on_outside, guard = guard, robots = q.robots, faults = 0, lengths = {}, log = {}}
  for _, p in ipairs(q.players) do
    local e = member(p)
    m.list[#m.list + 1], m.by[p.session] = e, e
    m.ai = m.ai or e.ai
  end
  matches[m.arena] = m
  m.timer = msix.timer.every(TICK, function() tick(m) end)
  load_round(m)
  return m
end
-- Can somebody who was in this round go on in it? Where one gets up again after a fall: yes. Where a fall is the end: no.
local function goes_on(m, e)
  local r = m.r
  if m.phase ~= "play" or r.over or not e.played_in or e.played_in ~= r then return false end
  return m.def.again ~= nil or (m.def.rank or "up") ~= "up" and m.def.fell ~= nil
end
local function again(m, e)
  e.returning = nil
  if e.alive or not e.here or not e.inside or not goes_on(m, e) then return end
  local there
  for _, p in ipairs(m.r.players) do there = there or p == e end
  if not there then table.insert(m.r.players, e); e.rounds = e.rounds + 1 end
  e.alive, e.out_at, e.down, e.watching = true, nil, nil, nil
  if m.def.car and e.at then m.r:seat(e, e.at) end   -- the old one went with the connection
  local own = e.d.screen
  if own and (own.goal ~= nil or own.keys ~= nil) then m.r:hud(e, {goal = own.goal, keys = own.keys}) end   -- what is everybody's the arena says again itself
  hook(m.r, m.def.again and "again" or "fell", e)
  m.r.dirty = true
  changed(m)
end
-- Somebody comes while it is running: watches, and plays from the next round on. Who was here before keeps the points, and goes on
-- at once where that can be, as soon as their game has built the stage.
function M.join(m, q)
  local e
  for _, p in ipairs(m.list) do if p.pid == q.pid then e = p end end
  if e then
    m.by[e.session] = nil
    e.session, e.here, e.inside, e.left_at, e.drawn = q.session, true, q.inside, nil, nil
  else
    e = member(q)
    m.list[#m.list + 1] = e
  end
  e.alive, e.watching, m.by[q.session] = false, true, e
  M.let_in(m, e)
  changed(m)
  return e
end
-- A person takes an AI player's place: watches until the next round, then the AI player goes, and its points with it. Where they
-- cannot come in by then, it plays on until they can. Returns the person's entry.
function M.replace(m, ai_pid, q)
  local e = M.join(m, q)
  for _, p in ipairs(m.list) do
    if p.pid == ai_pid and p.ai and p.here and not p.dropped and not (p.place_for and p.place_for.here) then p.place_for = e end
  end
  return e
end
-- An AI player leaves when the next round begins.
function M.drop_ai(m, pid)
  for _, p in ipairs(m.list) do if p.pid == pid and p.ai and p.here then p.dropped = true; return true end end
  return false
end
-- In to watch, and to go on from there where that can be. Not now: tried again every second while a round runs.
function M.let_in(m, e)
  local r = m.r
  local at = r and r.stage and r.stage.spawns[1]
  if not e.inside and not (at and bring(m, e, at)) then return outside(m, e) end
  watch(m, e, true)
  e.returning = goes_on(m, e) or nil
  if r then r:banner(e, r.words.name, r:say(e.returning and "late_back" or m.round < m.rounds and "late_next" or "late_watch"), {ms = 5000}); r.dirty = true end
end
-- Somebody is no longer there. The caller sees to msix.arena.leave.
function M.gone(m, p, why)
  if not p.here then return end
  p.here, p.left_at, p.inside, p.car = false, now(), false, nil
  if m.waiting then m.waiting[p.session] = nil end
  local r = m.r
  if r and p.alive and not r.over then
    if m.phase == "play" then
      if r.def.left then hook(r, "left", p) end
      r:out(p, "left")
    else p.alive, p.out_at = false, now() end
  end
  if r then r.dirty = true; if not p.ai then r:toast(nil, r:say("x_left", {name = p.name})) end end
  changed(m)
end
function M.stop(m) stop_timer(m); m.phase = "over"; matches[m.arena] = nil; if m.r then m.r.over = true end end

-- Out right after having been placed (a plate that had just gone, a shot nobody can be blamed for): placed once more. The server
-- takes nobody up again by itself, so this must never do nothing. True: seen to.
local function once_more(m, p)
  if now() >= (p.safe or 0) or p.twice or not p.at then p.twice = nil; return false end
  p.twice = true
  m.r:put(p, p.at, 300)
  if m.def.armed then hook(m.r, "armed", p) end
  return true
end
function M.fell(m, p)
  local r = m.r
  if not p.inside then return end
  if m.phase == "play" then
    if not p.alive or p.down or once_more(m, p) then return end
    if r.def.fell then hook(r, "fell", p) else r:out(p, "fell") end
  elseif m.phase == "loading" or m.phase == "count" then
    if p.alive and p.at then
      try(arena.place, {arena = m.arena, session = p.session, at = {x = p.at.x, y = p.at.y, z = p.at.z, heading = p.at.heading or 0}})
      try(arena.freeze, {arena = m.arena, session = p.session, on = true})
    end
  else watch(m, p, true) end
end

local function on(name, fn)
  msix.on("arena." .. name, function(e, info)
    if type(e) ~= "table" or type(info) == "table" and info.source ~= "sixm" and info.source ~= "host" then return end  -- only the server's own
    local m = matches[e.arena]
    local p = m and m.by[e.session or ""]
    if p then fn(m, p, e) end
  end)
end
on("ready", function(m, p)
  if m.waiting then m.waiting[p.session] = nil end
  if p.returning then again(m, p) end
end)
on("fell", function(m, p) M.fell(m, p) end)
on("died", function(m, p, e)
  local r = m.r
  if not p.inside then return end
  if m.phase ~= "play" then
    if m.phase == "pause" then watch(m, p, true) elseif p.alive and p.at then r:put(p, p.at, 0); try(arena.freeze, {arena = m.arena, session = p.session, on = true}) end
    return
  end
  if not p.alive or p.down then return end
  local killer = m.by[e.killer or ""]
  if killer == p or killer and not (killer.here and killer.played_in == r) then killer = nil end
  if not killer and once_more(m, p) then return end
  if r.def.died then hook(r, "died", p, killer, e)
  elseif (r.def.rank or "up") ~= "up" and r.def.fell then hook(r, "fell", p)   -- no part of the game: up again
  else r:out(p, "died") end
end)
-- The rest goes to the game as it is, while it runs and for players who are in it.
for name, other in pairs({step = false, hit = true, shoved = true, cut = true, car_hit = true, car_lost = false, key = false}) do
  on(name, function(m, p, e)
    if m.phase ~= "play" or not p.alive or p.down then return end
    if name == "step" and e.piece ~= p.trod then p.trod, p.plates = e.piece, p.plates + 1 end
    if not m.def[name] then return end
    local by = other and m.by[e.by or ""] or nil
    if by and not (by.here and by.played_in == m.r) then by = nil end   -- somebody who only watches did nothing
    if name == "step" then p.piece = e.piece end
    hook(m.r, name, p, e, by)
  end)
end

return M
