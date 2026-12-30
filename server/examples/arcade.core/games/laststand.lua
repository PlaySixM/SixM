-- Last Stand: one life, the same weapon for all, and a floor that falls away from the edge.
local K, C = require("kit"), require("common")
local G = {id = "laststand", category = "weapons", min = 2, max = 10, fill = 6, minutes = 4, limit_s = 138, every = 1000, rules = {damage = "none"}, unit = "kills"}
local SPREAD = 8000   -- nobody has a weapon yet: time to find cover
local ARMS = {{"pistol"}, {"smg"}, {"shotgun"}, {"revolver", "knife"}, {"rifle"}, {"microsmg", "knife"}, {"doubleshot"}}
function G.rounds(n) return n <= 4 and 3 or 2 end
function G.make(n, rng, r)
  local size = math.max(5, C.yard_size(n) + (n > 10 and 1 or 0))
  local s = K.yard(rng, size, n, 2)
  r.data.arms = ARMS[(rng:int(0, #ARMS - 1)) + 1]
  -- Everything stands on some ring of slabs and goes with it.
  local rings, most = {}, math.ceil(size / 2)
  for _, p in ipairs(s.pieces) do
    local out = math.max(math.abs(p.x), math.abs(p.y))
    local k = K.clamp(math.floor((s.half - out + .01) / 8) + 1, 1, most)
    rings[k] = rings[k] or {}
    table.insert(rings[k], p.id)
  end
  s.plan = {}
  local at = SPREAD + 30000
  for k = 1, most do s.plan[k] = {at = at, warn = k == most and 8000 or 5000, ids = rings[k]}; at = at + math.floor(60000 / math.max(1, most - 1)) end
  if n <= 8 then   -- two on each side, further apart than eight in a row would be
    local keep = {}
    for i, p in ipairs(s.spawns) do if i <= math.max(4, n) then keep[#keep + 1] = p end end
    s.spawns = keep
  end
  s.spread = true
  return s
end
function G.start(r)
  C.falls(r, r.stage.plan, true)
  r:clock(SPREAD, 3)
  r:banner(nil, r:say("spread"), r:say("spread_text"), {tone = "info", ms = 3500})
  r:after(SPREAD, function()
    if r.over then return end
    r.data.on = true
    r:clock(nil)
    for _, p in ipairs(r:alive()) do r:give(p, r.data.arms) end
    r:rules({damage = "all"})
    r:banner(nil, r:say("armed"), r:say("armed_text", {name = r:weapon(r.data.arms[1])}), {tone = "bad"})
  end)
end
G.hit = C.hit
function G.died(r, p, killer)
  if killer and killer.alive then r:score(killer, 1) end
  r:out(p, "died")
end
function G.note(r, p) return p.score > 0 and r:say("note", {n = p.score}) or "" end
function G.best(_, p) return p.score end
return G
