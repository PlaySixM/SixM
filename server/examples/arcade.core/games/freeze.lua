-- Freeze Light: run while it is green, stand still on red. Who moves on red goes back to the last line.
local K = require("kit")
local G = {id = "freeze", category = "race", min = 2, max = 12, fill = 8, minutes = 2, limit_s = 75, every = 200, rank = "finish", clock = true, unit = "s", best_low = true}
local ROWS, LINE = 16, 4   -- rows of plates between the start and the end; a line on every fourth
function G.rounds() return 3 end
-- After the light turned red this long nobody is looked at: to see it, to stop, and for a slow line on top.
G.GRACE = math.floor(K.REACT * 1000) + 500
G.STILL = 1.0              -- metres one may be moved while standing still

function G.make(n, rng, r)
  local s = K.stage()
  s.wide = n <= 4 and 5 or n <= 8 and 7 or 9
  s.from, s.to = -ROWS * 2, ROWS * 2   -- y where the field begins and ends
  s.start, s.home, s.light = {}, {}, {}
  local x0 = (s.wide + 1) / 2
  for i = 1, s.wide do
    local x = (i - x0) * 4
    for j = 1, 2 do
      s:add("tile", x, s.from - j * 4 + 2, 0)
      s.home[s:add("tile", x, s.to + j * 4 - 2, 0, {colour = "cyan"})] = true
    end
    for k = 0, 1 do s.light[#s.light + 1] = s:add("wall", x, s.to + 8, 4 + k * 4, {colour = "coral"}) end
  end
  -- Holes, the same left and right, never two rows after another and never on a line; a third of a row at most.
  local last = 0
  for j = 1, ROWS do
    local hole = {}
    if j > 1 and j % LINE ~= 0 and j - last > 1 and rng:chance(.6) then
      last = j
      local k = rng:int(1, s.wide // 2 + 1)
      hole[k], hole[s.wide + 1 - k] = true, true
    end
    for i = 1, s.wide do
      if not hole[i] then s:add("tile", (i - x0) * 4, s.from + j * 4 - 2, 0, {colour = j % LINE == 0 and "violet" or nil}) end
    end
  end
  local per = s.wide * 2 - 1
  for i = 1, n do
    local row, at = (i - 1) // per, (i - 1) % per
    local here = math.min(per, n - row * per)
    s:spawn((at - (here - 1) / 2) * (here <= s.wide and 3.4 or 2), s.from - 2 - row * 2.5, 0, 0)
  end
  r.data = {red = true, homes = 0}
  return s
end
function G.line_y(s, line) return s.from + line * LINE * 4 - 2 end
local green
local function red(r)
  local d = r.data
  d.red, d.since = true, r:now()
  for _, p in ipairs(r.players) do p.d.stood, p.d.moves = nil, 0 end
  r:paint(r.stage.light, "coral")
  r:banner(nil, r:say("stop"), r:say("stop_text"), {colour = "coral", tone = "bad", ms = 1500})
  r:redraw()
  r:after(G.GRACE + r.rng:int(900, 2200), function() green(r) end)
end
green = function(r)
  local d = r.data
  d.red, d.turn = false, (d.turn or 0) + 1
  r:paint(r.stage.light, "lime")
  r:banner(nil, r:say("go"), r:say("go_text"), {colour = "lime", tone = "good", ms = 1200})
  r:redraw()
  r:after(d.turn == 1 and 2600 or r.rng:int(1300, 3600), function() red(r) end)
end
function G.start(r) green(r) end
-- Moving: further on at two looks. A place that comes late jumps once and then stands, and that is no running.
function G.moved(d, x, y)
  if not d.stood then d.stood, d.look = {x = x, y = y}, {x = x, y = y}; return false end
  if K.dist(d.look, {x = x, y = y}) > .3 then d.moves, d.look = d.moves + 1, {x = x, y = y} end
  return d.moves >= 2 and K.dist(d.stood, d.look) > G.STILL
end
function G.fell(r, p)
  local s = r.stage
  if p.home then return r:back(p, {x = K.clamp(p.x or 0, -4, 4), y = s.to + 4, z = 0, heading = 180}, 300) end
  local half = s.wide * 2 - 1.5
  p.d.stood, p.d.moves = nil, 0
  r:back(p, {x = K.clamp(p.x or 0, -half, half), y = G.line_y(s, p.d.line or 0), z = 0, heading = 0}, 500)
end
function G.tick(r)
  local s, d = r.stage, r.data
  r:poses()
  for _, p in ipairs(r:where()) do
    if not p.home then
      local way = K.clamp((p.y - s.from) / (s.to - s.from), 0, 1)
      p.d.line = math.max(p.d.line or 0, math.floor((p.y - s.from + 2) / (LINE * 4)))
      local v = math.floor(way * 20) * 5
      if v > p.score then r:score(p, v - p.score) end
      if d.red and r:now() - d.since > G.GRACE and G.moved(p.d, p.x, p.y) then
        p.d.caught = (p.d.caught or 0) + 1
        r:banner(p, r:say("caught"), r:say("caught_text"), {tone = "bad", ms = 1500})
        G.fell(r, p)
      elseif s.home[p.piece or 0] then
        p.home, d.homes = r:now() - math.floor(K.clamp((p.y - s.to) / math.max(1, p.speed), 0, .2) * 1000), d.homes + 1   -- when they crossed, not when we looked
        r:toast(nil, r:say("home", {name = p.name}), "good")
        if d.homes == 1 then r.ends = math.min(r.ends, r:now() + 20000); r:clock(r.ends - r:now(), 5) end
        r:redraw()
      end
    end
  end
end
function G.done(r)
  for _, p in ipairs(r.players) do if p.alive and not p.home then return false end end
  return true
end
function G.top(r) return {{label = r:say("light"), value = r:say(r.data.red and "stop" or "go")}} end
function G.note(r, p) return p.home and r:say("done") or p.score .. " %" end
function G.best(r, p) return p.home and math.floor((p.home - r.t0) / 100) / 10 or nil end
return G
