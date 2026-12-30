-- Gun Ladder: every kill gives the next weapon; a kill with the last one wins.
local K, C = require("kit"), require("common")
local G = {id = "ladder", category = "weapons", min = 2, max = 10, fill = 6, minutes = 4, limit_s = 240, every = 1000, rank = "score", clock = true, armed = true,
           rules = {damage = "all"}, unit = "kills"}
-- Long guns and handguns take turns: who carries guns of their own sees the same one for every step of a class.
local LADDER = {"smg", "pistol", "rifle", "heavypistol", "shotgun", "revolver", "marksman", "microsmg", "doubleshot", "knife"}
local STEPS = {[2] = {1, 2, 5, 6, 10}, [4] = {1, 2, 3, 4, 5, 10}, [8] = {1, 2, 3, 4, 5, 6, 7, 10}, [16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10}}
function G.rounds() return 1 end

function G.make(n, rng, r)
  local s = K.yard(rng, C.yard_size(n), n)
  s.spread = true
  r.data.steps = {}
  for i, k in ipairs(STEPS[n <= 2 and 2 or n <= 4 and 4 or n <= 8 and 8 or 16]) do r.data.steps[i] = LADDER[k] end
  return s
end
local function weapon(r, p) return r.data.steps[math.min(p.score + 1, #r.data.steps)] end
-- Out over the wall, whatever way: back in, like after a death.
function G.fell(r, p) C.respawn(r, p, 500, G.armed) end
G.hit = C.hit
function G.armed(r, p) r:give(p, {weapon(r, p)}) end
function G.died(r, p, killer)
  C.respawn(r, p, 2500, G.armed)
  if not killer or not killer.alive then return end
  r:score(killer, 1)
  if killer.score >= #r.data.steps then return r:finish() end
  if not killer.down then G.armed(r, killer) end
  local last = killer.score == #r.data.steps - 1
  if last then r:toast(nil, r:say("x_last", {name = killer.name}), "bad") end
  r:banner(killer, r:say(last and "last" or "next"), r:weapon(weapon(r, killer)), {tone = "good", ms = 1600})
end
function G.top(r, p) return {{label = r:say("step"), value = math.min(p.score + 1, #r.data.steps) .. " / " .. #r.data.steps}, {label = r:say("weapon"), value = r:weapon(weapon(r, p))}} end
function G.note(r, p) return p.score .. " / " .. #r.data.steps end
function G.best(_, p) return p.score end
return G
