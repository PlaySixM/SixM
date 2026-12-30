-- Hot Case: whoever has a case when the time is up is out. A touch hands it on.
local K, C = require("kit"), require("common")
local G = {id = "hotcase", category = "chase", min = 2, max = 10, fill = 6, minutes = 3, limit_s = 220, every = 200, unit = "s"}
function G.rounds(n) return n <= 2 and 4 or n <= 4 and 2 or 1 end
function G.make(n, rng, r)
  local s = K.yard(rng, n <= 4 and 3 or n <= 10 and 4 or 5, n)
  s.spread = true
  r.data = {turn = 0, cases = {}, had = {}}
  return s
end
-- How near counts as a touch: more when few are left, or nobody would ever be caught.
function G.reach(up) return up <= 3 and 3 or 2.3 end
local function give(r, i, p, from)
  local c = r.data.cases[i]
  c.p, c.from, c.at = p, from, r:now()
  r:banner(p, r:say("have"), r:say("have_text"), {tone = "bad", ms = 1800, colour = "coral"})
  if from then r:toast(from, r:say("safe"), "good") end
  r:toast(nil, r:say("got", {name = p.name}))
  r:marks({{id = i, kind = "beacon", session = p.session, x = 0, y = 0, z = 2.2, radius = .6, colour = "coral"}})
  r:redraw()
end
local function carrying(r, p) for i, c in ipairs(r.data.cases) do if c.p == p then return i end end end
local function hand_out(r)
  local d, up = r.data, r:alive()
  if #up <= 1 then return end
  d.turn = d.turn + 1
  local n = #up > 3 and math.ceil(#up / 3) or 1
  -- Whoever had one least often gets one.
  r.rng:shuffle(up)
  for i, p in ipairs(up) do p.d.i = i end
  table.sort(up, function(a, b) local x, y = d.had[a] or 0, d.had[b] or 0; if x ~= y then return x < y end return a.d.i < b.d.i end)
  d.cases = {}
  for i = 1, n do
    d.cases[i] = {}
    d.had[up[i]] = (d.had[up[i]] or 0) + 1
    give(r, i, up[i])
  end
  local ms = math.max(9000, 17000 - 1500 * d.turn)
  d.ends = r:now() + ms
  r:clock(ms, 5)
end
function G.start(r) hand_out(r) end
function G.tick(r)
  local d = r.data
  if not d.ends then return end
  r:poses()
  local up = r:where()
  for i, c in ipairs(d.cases) do
    local p = c.p
    if p and p.alive and p.x and r:now() - c.at >= 700 then
      local others = {}
      for _, o in ipairs(up) do if o ~= p and not carrying(r, o) and not (o == c.from and r:now() - c.at < 2500) then others[#others + 1] = o end end
      local o = C.touching(p, others, G.reach(#up))
      if o then give(r, i, o, p) end
    end
  end
  if r:now() >= d.ends then
    d.ends = nil
    r:clock(nil)
    r:unmark()
    r:banner(nil, r:say("boom"), r:say("next"), {tone = "bad", ms = 2000})
    local cases = d.cases
    d.cases = {}
    for _, c in ipairs(cases) do if c.p then r:out(c.p, "case") end end
    r:after(2400, function() hand_out(r) end)
  end
end
-- The case of somebody who goes away falls to whoever is nearest.
function G.left(r, p)
  local i = carrying(r, p)
  if not i then return end
  local best, near
  for _, o in ipairs(r:where(p)) do if not carrying(r, o) then local e = p.x and K.dist(p, o) or 0; if not near or e < near then best, near = o, e end end end
  if best then give(r, i, best) else r.data.cases[i].p = nil; r:unmark({i}) end
end
function G.fell(r, p) r:back(p, r.rng:pick(r.stage.spawns), 500) end
function G.top(r) return {{label = r:say("carriers"), value = #r.data.cases}} end
function G.note(r, p) return carrying(r, p) and r:say("carriers") or "" end
function G.best(r, p) return math.floor(((p.out_at or r:now()) - r.t0) / 1000) end
return G
