-- Team Clash: two teams, the first to the number of kills wins.
local K, C = require("kit"), require("common")
local G = {id = "clash", category = "weapons", min = 2, max = 12, fill = 8, minutes = 4, limit_s = 240, every = 1000, rank = "score", clock = true, armed = true, team_game = true,
           rules = {damage = "teams"}, unit = "kills", colours = {"coral", "cyan"}}
local ARMS = {{"rifle", "pistol"}, {"smg", "pistol"}, {"shotgun", "revolver"}, {"marksman", "microsmg"}, {"heavypistol", "knife"}}
function G.rounds() return 1 end
G.even = true   -- AI players make the teams as large as each other
function G.sides() return 2 end
function G.target(n) return n <= 2 and 8 or n <= 4 and 12 or n <= 8 and 24 or 45 end
function G.make(n, rng, r)
  local s = K.yard(rng, C.yard_size(n), n)
  -- Each team has one end: the spawns with y below or above the middle.
  for _, p in ipairs(s.spawns) do
    if math.abs(p.y) < 2 then p.team = p.x < 0 and 1 or 2 else p.team = p.y < 0 and 1 or 2 end
  end
  -- The same number on both ends, however many that is.
  s.ends = {{}, {}}
  for _, p in ipairs(s.spawns) do table.insert(s.ends[p.team], p) end
  s.spread = true
  r.data = {arms = rng:pick(ARMS), kills = {0, 0}, at = {0, 0}, target = G.target(n)}
  return s
end
function G.armed(r, p) r:give(p, r.data.arms) end
-- What each team needs. The smaller one is shot at from more sides, so it needs fewer: measured with bots until both win as often.
function G.needs(r)
  local n, t = {0, 0}, {}
  for _, p in ipairs(r.players) do if p.here and p.alive then n[p.team] = n[p.team] + 1 end end
  for i = 1, 2 do
    local mine, other = math.max(1, n[i]), n[3 - i]
    t[i] = mine < other and math.max(3, math.ceil(r.data.target * (mine / other) ^ (mine == 1 and .85 or 1.6))) or r.data.target
  end
  return t
end
function G.start(r)
  local need = G.needs(r)
  for _, p in ipairs(r:alive()) do r:goal(p, r.words.name, r:say(need[p.team] < need[3 - p.team] and "goal_fewer" or "goal", {n = need[p.team]})) end
end
G.hit = C.hit
function G.fell(r, p) C.respawn(r, p, 500, G.armed, r.stage.ends[p.team]) end
function G.died(r, p, killer)
  local d = r.data
  C.respawn(r, p, 2500, G.armed, r.stage.ends[p.team])
  if not killer or killer.team == p.team then return end
  r:score(killer, 1)
  d.kills[killer.team], d.at[killer.team] = d.kills[killer.team] + 1, r:now()
  r:redraw()
  local k, need = d.kills[killer.team], G.needs(r)[killer.team]
  if k >= need then return r:finish() end
  if k == math.floor(need * .8) then r:toast(nil, r:say("lead", {name = r:colour(killer.colour)}), "bad") end
end
-- A team without anybody left has lost.
function G.done(r)
  local have = {}
  for _, p in ipairs(r.players) do if p.here and p.alive then have[p.team] = true end end
  return not (have[1] and have[2])
end
function G.order(r, a, b)
  local d = r.data
  if a.team ~= b.team then
    local need = G.needs(r)
    local x, y = d.kills[a.team] / need[a.team], d.kills[b.team] / need[b.team]
    if x ~= y then return x > y end
    if d.at[a.team] ~= d.at[b.team] then return d.at[a.team] < d.at[b.team] end   -- equal: who had them first
  end
  if a.score ~= b.score then return a.score > b.score end
  if a.score_at ~= b.score_at then return a.score_at < b.score_at end
end
function G.top(r, p)
  if not p.team then return end   -- who only watches has none
  local d, need = r.data, G.needs(r)
  return {{label = r:say("ours"), value = d.kills[p.team] .. " / " .. need[p.team]}, {label = r:say("theirs"), value = d.kills[3 - p.team] .. " / " .. need[3 - p.team]}}
end
function G.title(r, p) return p.team and r:say("team", {name = r:colour(p.colour)}) end
function G.note(_, p) return tostring(p.score) end
function G.best(_, p) return p.score end
return G
