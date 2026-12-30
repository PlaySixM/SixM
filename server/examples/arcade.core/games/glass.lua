-- Glass Row: two panes in every row, one of them holds. Who falls starts again, and everybody sees what is broken.
local K = require("kit")
local G = {id = "glass", category = "race", min = 2, max = 12, fill = 8, minutes = 3, limit_s = 110, every = 250, rank = "finish", unit = nil}
local STEP, LANE, APART = 3.3, 1.55, 9   -- row to row, lane from the middle, bridge to bridge
function G.rounds() return 2 end

function G.make(n, rng, r)
  local s = K.stage()
  s.rows = n <= 3 and 9 or n <= 8 and 11 or 13
  s.bridges = math.ceil(n / 6)
  -- The side that holds, never the same more than twice in a row.
  s.holds = {}
  for k = 1, s.rows do
    local side = rng:int(1, 2)
    if k > 2 and s.holds[k - 1] == side and s.holds[k - 2] == side then side = 3 - side end
    s.holds[k] = side
  end
  local width = math.max(3, math.ceil((s.bridges * APART + 2) / 4))
  s.start, s.home, s.pane = {}, {}, {}
  local length = (s.rows - 1) * STEP + 2 * (1.3 + 1)
  s.length = length
  for j = 1, 2 do for i = 1, width do
    local x = (i - (width + 1) / 2) * 4
    s.start[s:add("tile", x, -length / 2 - 4 * j + 2, 0, {colour = "base"})] = true
    s.home[s:add("tile", x, length / 2 + 4 * j - 2, 0, {colour = "cyan"})] = true
  end end
  s.panes = {}
  for k = 1, s.rows do
    s.panes[k] = {{}, {}}
    for b = 1, s.bridges do
      local mid = (b - (s.bridges + 1) / 2) * APART
      for side = 1, 2 do
        local id = s:add("glass", mid + (side == 1 and -LANE or LANE), -length / 2 + 2.3 + (k - 1) * STEP, 0)
        s.panes[k][side][b] = id
        s.pane[id] = {row = k, side = side}
      end
    end
  end
  for i = 1, n do   -- in rows of six, the first row as close as the second is wide
    local per = math.min(n, width * 2)
    local row, at = (i - 1) // per, (i - 1) % per
    s:spawn((at - (per - 1) / 2) * (width * 4 - 2) / per, -length / 2 - 2.5 - row * 2.5, 0, 0)
  end
  r.data = {broken = {}, known = {}, gone = 0}
  return s
end
function G.start(r)
  local s, d = r.stage, r.data
  r:after(68000, function()   -- nobody waits for the others for ever: the bridge goes from behind
    r:banner(nil, r:say("crumble"), r:say("crumble_text"), {tone = "bad"})
    d.crumbling = true
    local ids = {}
    for id in pairs(s.start) do ids[#ids + 1] = id end
    table.sort(ids)
    r:drop(ids, 4000)
    for k = 1, s.rows do
      r:after(4000 + k * 2400, function()
        local row = {}
        for side = 1, 2 do for _, id in ipairs(s.panes[k][side]) do if not d.broken[id] then row[#row + 1] = id; d.broken[id] = true end end end
        r:drop(row, 1200)
      end)
    end
  end)
end
function G.step(r, p, e)
  local s, d = r.stage, r.data
  if s.home[e.piece] and not p.home then
    p.home = r:now()
    p.d.homes = true
    r:score(p, s.rows + 1 - p.score)
    if not d.first then
      d.first = p
      r:toast(nil, r:say("soon", {name = p.name}), "good")
      r.ends = math.min(r.ends, r:now() + 15000)
      r:clock(r.ends - r:now(), 5)
    else r:toast(nil, r:say("home", {name = p.name}), "good") end
    return
  end
  local g = s.pane[e.piece]
  if not g or p.home then return end
  if s.holds[g.row] == g.side then
    if g.row > p.score then r:score(p, g.row - p.score) end
    if not d.known[g.row] then d.known[g.row] = true; r:paint(s.panes[g.row][g.side], "lime") end
  elseif not d.broken[e.piece] then
    for _, id in ipairs(s.panes[g.row][g.side]) do d.broken[id] = true end
    r:drop(s.panes[g.row][g.side], 0)
  end
end
function G.fell(r, p)
  local s = r.stage
  if p.home then return r:back(p, {x = 0, y = s.length / 2 + 4, z = 0, heading = 180}, 300) end
  if r.data.crumbling then return r:out(p, "fell") end
  r:back(p, r.rng:pick(s.spawns), 700)
end
function G.done(r)
  for _, p in ipairs(r.players) do if p.alive and not p.home then return false end end
  return true
end
function G.note(r, p) return p.home and "" or r:say("row", {n = p.score}) end
return G
