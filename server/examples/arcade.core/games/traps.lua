-- Trap Master: runners cross three broken bridges as often as they can. The master walks beside them and drops one of the two lanes
-- of the line below; pressing the other key while a lane still blinks changes to that one. Everybody is a master once.
local K = require("kit")
local G = {id = "traps", category = "race", min = 2, max = 8, fill = 6, minutes = 4, limit_s = 50, every = 100, rank = "score", clock = true, team_game = true, sum = true, unit = "points",
           colours = {"cyan", "amber"}}
local RUNNER, MASTER = 1, 2
local LINES, DEEP, UP = 3, 2, 2.5   -- trap lines, rows in each, how high the master walks
G.WARN, G.OPEN, G.REST = 1000, 1500, 5000   -- a lane blinks (never shorter than K.REACT), is gone, and the line rests from the press on
-- And so long the same master cannot set off another line: which one, and when, is the game. Longer against one runner alone.
function G.again_ms(masters, runners) return runners <= masters and 8000 or 4500 end
G.HOME = 3                                 -- points for getting across, on top of one for each line
function G.rounds(n) return math.min(n, 4) end
function G.masters(n, round) local k = G.rounds(n); return n // k + (round <= n % k and 1 or 0) end
-- What a catch is worth: more when a master has few runners to catch.
function G.catch(masters, runners) return K.clamp(math.floor(G.PRICE * masters / math.max(1, runners) + .5), 1, G.PRICE) end
G.PRICE = 7
function G.make(n, rng, r)
  local s = K.stage()
  s.lane = n <= 8 and 2 or 3            -- plates across one lane; between the two a plate is missing
  s.wide = s.lane * 2 + 1
  s.rests, s.lines, s.line_of, s.home = {}, {}, {}, {}
  local x0, half = (s.wide + 1) / 2, s.wide * 2
  local y = -(3 + LINES * (DEEP + 1) + 1) * 2
  local function row(colour, into)
    y = y + 4
    for i = 1, s.wide do local id = s:add("tile", (i - x0) * 4, y - 2, 0, {colour = colour}); if into then into[id] = true end end
  end
  row(); row(); row()
  s.rests[0] = y - 2
  for k = 1, LINES do
    local line = {from = y, lanes = {{}, {}}, pads = {}}
    for _ = 1, DEEP do
      y = y + 4
      for i = 1, s.wide do if i ~= x0 then table.insert(line.lanes[i < x0 and 1 or 2], (s:add("tile", (i - x0) * 4, y - 2, 0, {colour = "violet"}))) end end
    end
    line.to = y
    s.lines[k] = line
    if k < LINES then row() else row("cyan", s.home) end
    s.rests[k] = y - 2
  end
  row("cyan", s.home)
  -- The masters' way; its plates show whether the line below is ready.
  s.ways = n > 8 and {-1, 1} or {1}
  for _, side in ipairs(s.ways) do
    for k, line in ipairs(s.lines) do
      for j = 0, DEEP do
        local id = s:add("tile", side * (half + 5), line.from - 2 + j * 4, UP, {colour = "amber"})
        s.line_of[id] = k
        line.pads[#line.pads + 1] = id
      end
    end
  end
  -- Who is a master: everybody once before anybody twice.
  local m = r.m
  m.mastered = m.mastered or {}
  local list = rng:shuffle({table.unpack(r.players)})
  for i, p in ipairs(list) do p.d.i = i end
  table.sort(list, function(a, b) local u, v = m.mastered[a.pid] or 0, m.mastered[b.pid] or 0; if u ~= v then return u < v end return a.d.i < b.d.i end)
  local masters = K.clamp(G.masters(n, r.round or 1), 1, math.max(1, n - 1))
  for i, p in ipairs(list) do
    p.team, p.colour = i <= masters and MASTER or RUNNER, i <= masters and "amber" or "cyan"
    if i <= masters then m.mastered[p.pid] = (m.mastered[p.pid] or 0) + 1 end
  end
  local run = n - masters
  local per = s.wide * 2 - 1
  for i = 1, run do
    local line, at = (i - 1) // per, (i - 1) % per
    local here = math.min(per, run - line * per)
    s:spawn((at - (here - 1) / 2) * (here <= s.wide and 3.6 or 2), s.rests[0] - 4 - line * 2.5, 0, 0)
    s.spawns[#s.spawns].team = RUNNER
  end
  for i = 1, masters do
    local side = s.ways[(i - 1) % #s.ways + 1]
    s:spawn(side * (half + 5), s.lines[(i - 1) // #s.ways % LINES + 1].from + 2, UP, side > 0 and 270 or 90)
    s.spawns[#s.spawns].team = MASTER
  end
  r.data = {trap = {}, catch = G.catch(masters, run), again = G.again_ms(masters, run)}
  return s
end
function G.start(r)
  for _, p in ipairs(r:alive()) do
    p.d.at = 0
    if p.team == MASTER then
      r:banner(p, r:say("master"), r:say("master_text"), {colour = "amber", tone = "info", ms = 3500})
      r:hud(p, {keys = {{key = "action", label = r:say("near")}, {key = "alt", label = r:say("far")}}})
      r:goal(p, r:say("master"), r:say("master_text"))
    else r:goal(p, r:say("run"), r:say("run_text")) end
  end
end
-- Drops a lane of line k. While the first one still blinks its master may change to the other, once: that one blinks its full time.
function G.fire(r, k, lane, by)
  local d, line, t = r.data, r.stage.lines[k], r:now()
  local trap = d.trap[k]
  if trap and trap.by == by and t < trap.falls and lane ~= trap.lane and not trap.changed then
    r:set(line.lanes[trap.lane], "normal")
    trap.changed, trap.lane, trap.falls = true, lane, t + G.WARN
  elseif trap and t < trap.ready or t < (by.d.again or 0) then return false
  else
    trap = {by = by, lane = lane, falls = t + G.WARN, ready = t + G.REST}
    d.trap[k], by.d.again = trap, t + d.again
    r:redraw()
    r:after(d.again, function() if by.here then r:redraw() end end)
    r:paint(line.pads, "dark")
    r:paint(line.pads, "amber", G.REST)
  end
  r:drop(line.lanes[lane], G.WARN)
  r:set(line.lanes[lane], "normal", G.WARN + G.OPEN)
  return true
end
function G.key(r, p, e)
  if p.team ~= MASTER then return end
  local k = r.stage.line_of[p.piece or 0]
  if not k then return end
  local near = (p.x or 1) < 0 and 1 or 2
  if not G.fire(r, k, e.key == "alt" and 3 - near or near, p) then r:toast(p, r:say(r:now() < (p.d.again or 0) and "wait" or "rests")) end
end
function G.tick(r)
  local s = r.stage
  r:poses()
  for _, p in ipairs(r:where()) do
    if p.team == RUNNER and p.z > -1 then
      local at = p.d.at or 0
      while at < LINES and p.y > s.lines[at + 1].to + .5 do at = at + 1; r:score(p, 1) end
      p.d.at = at
      if at == LINES and s.home[p.piece or 0] then   -- across: once more from the start
        p.d.at, p.d.laps = 0, (p.d.laps or 0) + 1
        r:score(p, G.HOME)
        r:toast(p, r:say("across"), "good")
        r:put(p, {x = K.clamp(p.x, -s.wide * 2 + 2, s.wide * 2 - 2), y = s.rests[0], z = 0, heading = 0}, 200)
      end
    end
  end
end
function G.fell(r, p)
  local s, d = r.stage, r.data
  if p.team == MASTER then
    local side = (p.x or 1) < 0 and #s.ways > 1 and -1 or 1
    return r:back(p, {x = side * (s.wide * 2 + 5), y = s.lines[1].from + 2, z = UP, heading = side > 0 and 270 or 90}, 300)
  end
  local trap = d.trap[(p.d.at or 0) + 1]
  -- Caught: down while the lane was open (and as long after it as a slow line takes to say so).
  if trap and trap.by.here and trap.by.alive and r:now() > trap.falls and r:now() < trap.falls + G.OPEN + 1500 then
    r:score(trap.by, d.catch)
    trap.by.d.got, p.d.caught = (trap.by.d.got or 0) + 1, (p.d.caught or 0) + 1
    r:toast(trap.by, r:say("got", {name = p.name, n = d.catch}), "good")
  end
  p.d.at = 0
  r:back(p, {x = K.clamp(p.x or 0, -s.wide * 2 + 2, s.wide * 2 - 2), y = s.rests[0], z = 0, heading = 0}, 700)
end
function G.done(r)   -- a course without runners or without masters is over
  local have = {}
  for _, p in ipairs(r.players) do if p.here and p.alive then have[p.team] = true end end
  return not (have[RUNNER] and have[MASTER])
end
function G.top(r, p)
  return {{label = r:say("points"), value = p.score}, p.team == MASTER and {label = r:say("trap"), value = r:say(r:now() < (p.d.again or 0) and "wait" or "ready")} or nil}
end
function G.title(r, p) return p.team and r:say(p.team == MASTER and "master" or "run") end
function G.note(r, p) return r:say("n_points", {n = p.score}) end
function G.best(_, p) return p.score end
return G
