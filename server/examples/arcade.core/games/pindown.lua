-- Pin Down: a few run in their cars, the others hunt. A hunter at the door fills the runner's bar: slowly while the car is fast,
-- quickly when it is stopped. A full bar is a catch.
local K = require("kit")
local G = {id = "pindown", category = "cars", min = 2, max = 8, fill = 6, minutes = 2, limit_s = 45, every = 200, rank = "score", car = "derby", clock = true, team_game = true, sum = true, unit = "points",
           colours = {"cyan", "coral"}}
local RUNNER, HUNTER = 1, 2
G.NEAR, G.HOLD = 7, 2600             -- a hunter this near, for this long beside a car that stands
G.HEAD = 2500                         -- the runners' start before the hunters'
G.FREE, G.CATCH = 3000, 4             -- a runner's point for every so many ms; a hunter's points for a catch
function G.rounds(n) return math.min(n, 4) end
function G.runners(n, round) local k = G.rounds(n); return n // k + (round <= n % k and 1 or 0) end
function G.make(n, rng, r)
  local s = K.stage()
  local side = n <= 4 and 3 or n <= 8 and 4 or 5
  s.half = side * 8
  s.cells = s:grid("floor", side, 16, 0)
  for _, c in ipairs(s.cells) do if (c.i + c.j) % 2 == 0 then s.at[c.id].colour = "dark" end end
  for k = 1, side * 4 do
    local t = (k - .5) * 4 - s.half
    for _, w in ipairs({{t, s.half, 0}, {t, -s.half, 0}, {s.half, t, 90}, {-s.half, t, 90}}) do s:add("wall", w[1], w[2], 3, {yaw = w[3]}) end
  end
  -- Things to drive round, the same from all four sides, with room for two cars between them.
  s.posts = {}
  local want, tries = side - 1, 0
  while #s.posts < want * 4 and tries < 200 do
    tries = tries + 1
    local x, y = rng:float(3, s.half - 8), rng:float(3, s.half - 8)
    local ok = math.abs(math.sqrt(x * x + y * y) - s.half * .78) > 4 and math.sqrt(x * x + y * y) > 9
    for _, o in ipairs(s.posts) do if K.dist(o, {x = x, y = y}) < 11 then ok = false end end
    if K.dist({x = x, y = y}, {x = -y, y = x}) < 11 then ok = false end
    if ok then
      for _ = 1, 4 do
        s.posts[#s.posts + 1] = {x = x, y = y}
        s:add("block", x, y, 1.9, {colour = "violet", yaw = 45})
        x, y = -y, x
      end
    end
  end
  local m = r.m
  m.ran = m.ran or {}
  local list = rng:shuffle({table.unpack(r.players)})
  for i, p in ipairs(list) do p.d.i = i end
  table.sort(list, function(a, b) local u, v = m.ran[a.pid] or 0, m.ran[b.pid] or 0; if u ~= v then return u < v end return a.d.i < b.d.i end)
  local run = K.clamp(G.runners(n, r.round or 1), 1, math.max(1, n - 1))
  for i, p in ipairs(list) do
    p.team, p.colour = i <= run and RUNNER or HUNTER, i <= run and "cyan" or "coral"
    if i <= run then m.ran[p.pid] = (m.ran[p.pid] or 0) + 1 end
  end
  s:ring(run, run == 1 and 0 or 5, 0)
  for _, p in ipairs(s.spawns) do p.team, p.heading = RUNNER, (p.heading + 180) % 360 end
  s:ring(n - run, s.half * .78, 0, .3)
  for i = run + 1, n do s.spawns[i].team = HUNTER end
  r.data = {}
  return s
end
-- How quickly the bar fills beside a hunter.
function G.rate(speed) return speed < 4 and 1 or speed < 9 and .5 or .25 end
-- Equal in points: whose bar was emptier, and who was nearer to the next point.
function G.fine(_, p) return (p.d.free or 0) - 2 * (p.d.held or 0) end
local function runners(r) local l = {}; for _, p in ipairs(r:alive()) do if p.team == RUNNER then l[#l + 1] = p end end return l end
local function mark(r, p) r:marks({{id = p.d.mark, kind = "beacon", session = p.session, x = 0, y = 0, z = 2.4, radius = .7, colour = "cyan"}}) end
function G.start(r)
  local i = 0
  for _, p in ipairs(r:alive()) do
    if p.team == RUNNER then
      i = i + 1
      p.d.mark = i
      mark(r, p)
      r:goal(p, r:say("run"), r:say("run_text"))
    else
      r:goal(p, r:say("hunt"), r:say("hunt_text"))
      r:hold(p, true)
      r:after(G.HEAD, function() if p.here and p.alive then r:hold(p, false) end end)
    end
  end
end
function G.left(r, p) if p.d.mark then r:unmark({p.d.mark}) end end
function G.again(r, p)
  if p.team == RUNNER and p.d.mark then mark(r, p) end
  G.fell(r, p)
end
function G.tick(r, t)
  r:poses()
  local ms = r:now() - (r.data.last or r:now())
  r.data.last = r:now()
  if t < G.HEAD then return end
  local up = r:where()
  for _, p in ipairs(up) do
    if p.team == RUNNER then
      p.d.free = (p.d.free or 0) + ms
      if p.d.free >= G.FREE then p.d.free = p.d.free - G.FREE; r:score(p, 1) end
      local near
      for _, o in ipairs(up) do
        if o.team == HUNTER then local e = K.dist(p, o); if e < G.NEAR and (not near or e < near) then near = e end end
      end
      p.d.held = near and (p.d.held or 0) + ms * G.rate(p.speed) or math.max(0, (p.d.held or 0) - ms * .1)
      local shown = math.floor(p.d.held / G.HOLD * 5) / 5
      if p.d.held >= G.HOLD then G.caught(r, p, up)
      elseif shown ~= (p.d.shown or 0) then p.d.shown = shown; r:goal(p, r:say("run"), r:say("run_text"), shown) end
    end
  end
end
-- Everybody who is at the car has caught it. Whoever was caught hunts from now on.
function G.caught(r, p, up)
  for _, o in ipairs(up) do if o.team == HUNTER and K.dist(p, o) < G.NEAR + 2 then r:score(o, G.CATCH) end end
  r:banner(nil, r:say("x_caught", {name = p.name}), "", {tone = "good", ms = 1800})
  r:unmark({p.d.mark})
  p.team, p.colour = HUNTER, "coral"
  r:side(p)
  r:goal(p, r:say("hunt"), r:say("hunt_text"))
  r:redraw()
end
function G.done(r)
  local have = {}
  for _, p in ipairs(r:alive()) do have[p.team] = true end
  return not (have[RUNNER] and have[HUNTER])
end
function G.fell(r, p) r:back(p, r.rng:pick(r.stage.spawns), 800) end
function G.car_lost(r, p) r:out(p, "wrecked") end
function G.top(r, p) return {{label = r:say("runners"), value = #runners(r)}, {label = r:say("points"), value = p.score}} end
function G.title(r, p) return p.team and r:say(p.team == RUNNER and "run" or "hunt") end
function G.note(r, p) return r:say("n_points", {n = p.score}) end
function G.best(_, p) return p.score end
return G
