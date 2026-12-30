-- Crown Run: the time with the crown counts. A touch steals it.
local K, C = require("kit"), require("common")
local G = {id = "crown", category = "chase", min = 2, max = 10, fill = 6, minutes = 3, limit_s = 150, every = 200, rank = "score", clock = true, unit = "s"}
function G.rounds() return 1 end
function G.target(n) return (n <= 2 and 40 or n <= 4 and 30 or n <= 8 and 22 or 18) * 1000 end
function G.make(n, rng, r)
  local s = K.yard(rng, n <= 4 and 3 or n <= 10 and 4 or 5, n)
  s.spread = true
  r.data = {target = G.target(n)}
  return s
end
local function free(r, x, y)
  local d = r.data
  if d.p then r:pace(d.p, 1) end
  d.p, d.lies = nil, {x = x or 0, y = y or 0}
  r:marks({{id = 1, kind = "beacon", x = d.lies.x, y = d.lies.y, z = 1, radius = 1, colour = "amber"}})
  r:toast(nil, r:say("free"))
  r:redraw()
end
local function take(r, p, from)
  local d = r.data
  if from then r:pace(from, 1) end
  r:pace(p, .92)   -- a little slower than the others, or nobody would ever catch the best runner
  d.p, d.from, d.at, d.last, d.lies = p, from, r:now(), r:now(), nil
  r:banner(p, r:say("have"), r:say("have_text"), {tone = "good", ms = 1500, colour = "amber"})
  r:toast(nil, r:say("got", {name = p.name}))
  r:marks({{id = 1, kind = "beacon", session = p.session, x = 0, y = 0, z = 2.2, radius = .6, colour = "amber"}})
  r:redraw()
end
function G.start(r)
  r:goal(nil, r.words.name, r:say("goal", {n = r.data.target // 1000}))
  free(r)
end
function G.tick(r)
  local d = r.data
  r:poses()
  local up = r:where()
  if d.p then
    local p = d.p
    r:score(p, r:now() - d.last)
    d.last = r:now()
    if p.score >= d.target then return r:finish() end
    if d.target - p.score < 10000 and not p.d.told then p.d.told = true; r:toast(nil, r:say("nearly", {name = p.name}), "bad") end
    -- Two seconds of peace after a theft, or it would go to and fro between two people.
    if r:now() - d.at >= 2000 then
      local others = {}
      for _, o in ipairs(up) do if o ~= p and not (o == d.from and r:now() - d.at < 3500) then others[#others + 1] = o end end
      local o = C.touching(p, others, 2.3)
      if o then take(r, o, p) end
    end
  elseif d.lies then
    local best, near
    for _, o in ipairs(up) do local e = K.dist(o, d.lies); if e < 2 and (not near or e < near) then best, near = o, e end end
    if best then take(r, best) end
  end
end
function G.left(r, p) if r.data.p == p then free(r, p.x, p.y) end end
function G.fell(r, p)
  if r.data.p == p then free(r) end
  r:back(p, r.rng:pick(r.stage.spawns), 1000)
end
function G.top(r, p) return {{label = r:say("yours"), value = p.score // 1000 .. " / " .. r.data.target // 1000}} end
function G.note(r, p) return r:say("sec", {n = p.score // 1000}) end
function G.best(_, p) return p.score // 1000 end
return G
