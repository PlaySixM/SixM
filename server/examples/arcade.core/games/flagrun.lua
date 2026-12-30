-- Flag Run: one flag in the middle, two teams. Carry it into the other team's ring; a shove makes one drop it.
local K = require("kit")
local G = {id = "flagrun", category = "chase", min = 2, max = 12, fill = 8, minutes = 2, limit_s = 170, every = 200, rank = "score", clock = true, team_game = true,
           rules = {shove = true}, unit = "points", colours = {"coral", "cyan"}}
G.GOAL = 4             -- metres round the middle of one's own end
function G.rounds(n) return n <= 4 and 2 or 1 end   -- a small one is soon over
G.even = true   -- AI players make the teams as large as each other
function G.sides() return 2 end
function G.target(n) return n <= 4 and 4 or 5 end
function G.make(n, rng, r)
  local s = K.yard(rng, n <= 4 and 4 or n <= 10 and 5 or 6, n)
  s.ends = {{x = 0, y = -s.half + 5}, {x = 0, y = s.half - 5}}
  s.spawns = {}
  for t = 1, 2 do   -- in a row beside the goal, as many as a team can have
    local dir = t == 1 and 1 or -1
    for k = 1, 9 do s:spawn((k - 5) * (2 * s.half - 6) / 9, -dir * (s.half - 2), 0, t == 1 and 0 or 180); s.spawns[#s.spawns].team = t end
  end
  -- Nothing stands in the goals or where the flag lies.
  local keep = {}
  for _, q in ipairs(s.pieces) do
    local clear = q.kind == "slab" or math.abs(q.y) > s.half - 1 or math.abs(q.x) > s.half - 1
    if not clear then
      clear = K.dist(q, {x = 0, y = 0}) > 4 and K.dist(q, s.ends[1]) > 6.5 and K.dist(q, s.ends[2]) > 6.5
      for _, p in ipairs(s.spawns) do if K.dist(q, p) < 2.4 then clear = false end end
    end
    if clear then keep[#keep + 1] = q end
  end
  s.pieces, s.at = {}, {}
  for i, q in ipairs(keep) do q.id = i; s.pieces[i], s.at[i] = q, q end
  s.marks = {}
  for t = 1, 2 do s:mark("ring", s.ends[t].x, s.ends[t].y, .05, {radius = G.GOAL, colour = G.colours[t]}) end
  r.data = {flags = {0, 0}, at = {0, 0}, target = G.target(n)}
  return s
end
local FLAG = 10   -- its mark
local function lies(r, x, y, by)
  local d = r.data
  if d.p then r:pace(d.p, 1) end
  d.p, d.lies, d.by, d.since = nil, {x = x, y = y}, by, r:now()
  r:marks({{id = FLAG, kind = "beacon", x = x, y = y, z = 1, radius = 1, colour = "white"}})
  r:redraw()
end
local function take(r, p)
  local d = r.data
  if d.p then r:pace(d.p, 1) end
  d.p, d.at_ms, d.lies = p, r:now(), nil
  r:pace(p, .9)
  r:marks({{id = FLAG, kind = "beacon", session = p.session, x = 0, y = 0, z = 2.2, radius = .6, colour = "white"}})
  r:banner(p, r:say("have"), r:say("have_text"), {tone = "good", ms = 1500})
  r:toast(nil, r:say("got", {name = p.name}))
  r:redraw()
end
-- How many flags a team needs: the smaller one fewer.
function G.needs(r)
  local n, t = {0, 0}, {}
  for _, p in ipairs(r.players) do if p.here and p.alive then n[p.team] = n[p.team] + 1 end end
  for i = 1, 2 do
    local mine, other = math.max(1, n[i]), n[3 - i]
    t[i] = mine < other and math.max(1, math.floor(r.data.target * mine / other + .5)) or r.data.target
  end
  return t
end
function G.start(r)
  local need = G.needs(r)
  for _, p in ipairs(r:alive()) do p.d.first_at = p.at; r:goal(p, r.words.name, r:say("goal", {n = need[p.team], name = r:colour(G.colours[3 - p.team])})) end
  lies(r, 0, 0)
end
function G.tick(r)
  local d, s = r.data, r.stage
  r:poses()
  local up = r:where()
  local p = d.p
  if p and p.x then
    if K.dist(p, s.ends[3 - p.team]) < G.GOAL then
      local t = p.team
      d.flags[t], d.at[t] = d.flags[t] + 1, r:now()
      r:score(p, 3)
      r:banner(nil, r:say("in", {name = r:colour(p.colour)}), p.name, {colour = p.colour, tone = "good"})
      if d.flags[t] >= G.needs(r)[t] then lies(r, 0, 0); return r:finish() end
      for _, o in ipairs(r:alive()) do r:put(o, o.d.first_at or o.at, 1200) end   -- everybody at their own end again
      lies(r, 0, 0)
      return
    end
  elseif d.lies then
    if (d.lies.x ~= 0 or d.lies.y ~= 0) and r:now() - d.since > 9000 then return lies(r, 0, 0) end
    local best, near
    for _, o in ipairs(up) do
      local e = K.dist(o, d.lies)
      if e < 2 and not (o == d.by and r:now() - d.since < 1500) and (not near or e < near) then best, near = o, e end
    end
    if best then take(r, best) end
  end
end
function G.shoved(r, p, _, by)
  local d = r.data
  if d.p ~= p or by and by.team == p.team then return end
  if r:now() - d.at_ms < 700 then return end   -- not in the moment one has it
  if by then r:score(by, 1); by.d.stops = (by.d.stops or 0) + 1 end
  lies(r, p.x or 0, p.y or 0, p)
end
function G.left(r, p) if r.data.p == p then lies(r, p.x or 0, p.y or 0) end end
function G.fell(r, p)
  if r.data.p == p then lies(r, 0, 0) end
  local own = {}
  for _, at in ipairs(r.stage.spawns) do if at.team == p.team then own[#own + 1] = at end end
  r:back(p, r.rng:pick(own), 800)
end
function G.done(r)   -- a team without anybody left has lost
  local have = {}
  for _, p in ipairs(r.players) do if p.here and p.alive then have[p.team] = true end end
  return not (have[1] and have[2])
end
function G.order(r, a, b)
  local d = r.data
  if a.team ~= b.team then
    local need = G.needs(r)
    local x, y = d.flags[a.team] / need[a.team], d.flags[b.team] / need[b.team]
    if x ~= y then return x > y end
    if d.at[a.team] ~= d.at[b.team] then return d.at[a.team] < d.at[b.team] end
    -- No flag at all, or both at one moment: the team that did more.
    local sum = {0, 0}
    for _, p in ipairs(r.players) do sum[p.team] = sum[p.team] + p.score end
    if sum[a.team] ~= sum[b.team] then return sum[a.team] > sum[b.team] end
  end
  if a.score ~= b.score then return a.score > b.score end
  if a.score_at ~= b.score_at then return a.score_at < b.score_at end
end
function G.keys(r) return {{key = "action", label = r:say("shove")}} end
function G.top(r, p)
  if not p.team then return end
  local d, need = r.data, G.needs(r)
  return {{label = r:say("ours"), value = d.flags[p.team] .. " / " .. need[p.team]}, {label = r:say("theirs"), value = d.flags[3 - p.team] .. " / " .. need[3 - p.team]}}
end
function G.title(r, p) return p.team and r:say("team", {name = r:colour(p.colour)}) end
function G.note(r, p) return r.data.p == p and r:say("flag") or tostring(p.score) end
function G.best(_, p) return p.score end
return G
