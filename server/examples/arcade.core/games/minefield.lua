-- Minefield: every plate one steps on says how many mines are beside it, and a scan shows those just ahead for a moment, to oneself.
-- A mine costs more time than looking: who reads the field is across before who runs. First across wins.
local K = require("kit")
local G = {id = "minefield", category = "brains", min = 2, max = 12, fill = 8, minutes = 2, limit_s = 110, every = 500, rank = "finish", unit = nil}
local HALF = 6   -- rows in each half; between them a safe one to start again from
G.MINES = .4
G.SCAN, G.SHOW, G.STUN = 4000, 3500, 4000   -- ms between two scans, how long one shows, how long a mine holds one at the start again
G.SIDE, G.AHEAD = 2, 3                      -- plates a scan reaches to both sides and ahead
function G.rounds() return 3 end

-- Which cells have a mine: some, but a way of plates side by side leads from the first row to the last.
function G.field(rng, wide)
  local mine, way = {}, {}
  local x = rng:int(2, wide - 1)
  for j = 1, HALF do
    way[x * 100 + j] = true
    if j < HALF then
      local steps, dir = rng:int(0, 2), rng:chance(.5) and 1 or -1
      for _ = 1, steps do if x + dir >= 1 and x + dir <= wide then x = x + dir; way[x * 100 + j] = true end end
    end
  end
  for j = 1, HALF do for i = 1, wide do if not way[i * 100 + j] and rng:chance(G.MINES) then mine[i * 100 + j] = true end end end
  return mine, way
end
function G.make(n, rng, r)
  local s = K.stage()
  s.wide = n <= 4 and 7 or n <= 8 and 9 or 11
  s.cell, s.spot, s.home, s.rest = {}, {}, {}, {}
  local x0, y = (s.wide + 1) / 2, -(HALF * 2 + 5) * 2
  local function row(colour, into)
    y = y + 4
    for i = 1, s.wide do local id = s:add("tile", (i - x0) * 4, y - 2, 0, {colour = colour}); if into then into[id] = true end end
  end
  row("violet"); row("violet")
  s.begin = y - 2
  s.fields = {}
  for h = 1, 2 do
    local mine, way = G.field(rng, s.wide)
    s.fields[h] = {mine = mine, way = way}
    for j = 1, HALF do
      y = y + 4
      for i = 1, s.wide do
        local id = s:add("tile", (i - x0) * 4, y - 2, 0)
        local near = 0
        for a = -1, 1 do for b = -1, 1 do if mine[(i + a) * 100 + j + b] then near = near + 1 end end end
        s.cell[id] = {id = id, i = i, j = j, half = h, row = (h - 1) * (HALF + 1) + j, mine = mine[i * 100 + j], near = near}
      end
    end
    if h == 1 then row("violet", s.rest); s.middle = y - 2 end
  end
  row("cyan", s.home); row("cyan", s.home)
  s.rows = HALF * 2 + 1
  s.finish = y - 4
  local per = s.wide * 2 - 1
  for i = 1, n do
    local row_, at = (i - 1) // per, (i - 1) % per
    local here = math.min(per, n - row_ * per)
    s:spawn((at - (here - 1) / 2) * (here <= s.wide and 3.6 or 2), s.begin - row_ * 2.5, 0, 0)
  end
  r.data = {seen = {}, homes = 0}
  return s
end
G.SIGN = {[0] = "lime", "amber", "coral"}   -- none, one, two or more
function G.start(r) r:goal(nil, r:say("signs"), r:say("signs_text")) end
function G.step(r, p, e)
  local s, d = r.stage, r.data
  if p.home then return end
  local c = s.cell[e.piece]
  if s.home[e.piece] then
    p.home, d.homes = r:now(), d.homes + 1
    r:score(p, s.rows + 1 - p.score)
    r:toast(nil, r:say(d.homes == 1 and "soon" or "home", {name = p.name}), "good")
    if d.homes == 1 then r.ends = math.min(r.ends, r:now() + 20000); r:clock(r.ends - r:now(), 5) end
  elseif s.rest[e.piece] then
    p.d.rest = true
    if p.score < HALF + 1 then r:score(p, HALF + 1 - p.score) end
  elseif c and c.mine then
    if d.seen[c.id] then return end
    d.seen[c.id] = true
    r:drop({c.id}, 0)
    r:toast(p, r:say("boom"), "bad")
  elseif c then
    if not d.seen[c.id] then d.seen[c.id] = true; r:paint({c.id}, G.SIGN[math.min(2, c.near)]) end
    if c.row > p.score then r:score(p, c.row - p.score) end
  end
end
-- What a scan from this plate shows: the mines still there on the next rows.
function G.ahead(s, seen, x, y)
  local list = {}
  for id, c in pairs(s.cell) do
    local q = s.at[id]
    if c.mine and not seen[id] and q.y > y + 1 and q.y < y + G.AHEAD * 4 + 2.5 and math.abs(q.x - x) < G.SIDE * 4 + 2 then list[#list + 1] = id end
  end
  table.sort(list)
  return list
end
function G.key(r, p)
  if p.home or not p.piece then return end
  if r:now() < (p.d.scan or 0) then return r:toast(p, r:say("wait", {n = math.ceil((p.d.scan - r:now()) / 1000)})) end
  p.d.scan = r:now() + G.SCAN
  local at = r.stage.at[p.piece]
  if not at then return end
  local list, ids = {}, {}
  for i, id in ipairs(G.ahead(r.stage, r.data.seen, at.x, at.y)) do
    local q = r.stage.at[id]
    list[i], ids[i] = {id = i, kind = "beacon", x = q.x, y = q.y, z = .3, radius = 1, colour = "coral"}, i
  end
  r:toast(p, r:say("found", {n = #list}))
  if #list == 0 then return end
  r:marks(list, p)
  r:after(G.SHOW, function() if p.here then r:unmark(ids, p) end end)
end
function G.keys(r) return {{key = "action", label = r:say("scan")}} end
function G.fell(r, p)
  local s = r.stage
  local x = K.clamp(p.x or 0, -s.wide * 2 + 1.5, s.wide * 2 - 1.5)
  r:back(p, {x = x, y = p.home and s.finish or p.d.rest and s.middle or s.begin, z = 0, heading = 0}, p.home and 300 or G.STUN)
end
function G.done(r)
  for _, p in ipairs(r.players) do if p.alive and not p.home then return false end end
  return true
end
function G.top(r, p) return {{label = r:say("row"), value = math.min(p.score, r.stage.rows) .. " / " .. r.stage.rows}} end
function G.note(r, p) return p.home and r:say("done") or r:say("row_n", {n = p.score}) end
return G
