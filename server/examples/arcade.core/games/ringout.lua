-- Ring Out: shove the others off while the edge falls away.
local K, C = require("kit"), require("common")
local G = {id = "ringout", category = "falling", min = 2, max = 12, fill = 8, minutes = 3, limit_s = 80, every = 500, rules = {shove = true}, unit = "points"}
function G.rounds(n) return n <= 6 and 3 or 2 end

-- How far out a cell is: the cells with the highest number go first. The middle one is always 0, and what is left always hangs together.
local WAYS = {
  square = function(a, b) return math.max(a, b) end,
  round = function(a, b) return math.floor(math.sqrt(a * a + b * b) + .5) end,
  diamond = function(a, b) return math.ceil((a + b) / 2) end,
  strips = function(a, b, h) return b > 0 and b + math.ceil(h / 2) or math.ceil(a / 2) end,
}
function G.make(n, rng)
  local s = K.stage()
  local side = n <= 3 and 5 or n <= 8 and 7 or 9
  local h = (side - 1) // 2
  s.way = rng:pick({"square", "round", "diamond", "strips"})
  local cells = s:grid("tile", side, K.TILE, 0, s.way == "round" and K.SHAPES.disc or nil)
  local groups, most = {}, 0
  for _, c in ipairs(cells) do
    local a, b = math.abs(c.i - h - 1), math.abs(c.j - h - 1)
    c.group = WAYS[s.way](a, b, h)
    most = math.max(most, c.group)
    groups[c.group] = groups[c.group] or {}
    table.insert(groups[c.group], c.id)
    if c.group % 2 == 1 then s.at[c.id].colour = "violet" end
  end
  s.cells, s.plan = cells, {}
  local at, step = 10000, K.clamp(34000 / math.max(1, most), 5000, 11000)
  for g = most, 0, -1 do
    if groups[g] then
      s.plan[#s.plan + 1] = {at = math.floor(at), warn = g == 0 and 5000 or 3000, ids = groups[g]}
      at = at + (g == 1 and 13000 or step)
    end
  end
  C.spawns_on(s, cells, n, (h - (n > 8 and 0 or .5)) * 4 * .8)
  return s
end
function G.start(r) C.falls(r, r.stage.plan, true) end
function G.keys(r) return {{key = "action", label = r:say("key")}} end
function G.shoved(r, p, _, by) if by then p.d.by, p.d.by_at = by, r:now(); by.d.hits = (by.d.hits or 0) + 1 end end
function G.fell(r, p)
  local by, quiet = p.d.by, nil
  if by and by.here and r:now() - p.d.by_at < 5000 then
    quiet = true
    r:score(by, 1)
    r:toast(nil, r:say("shoved", {by = by.name, name = p.name}))
  end
  r:out(p, "fell", quiet)
end
-- Together from the last plate: more people pushed off, then more shoves that landed.
function G.order(_, a, b)
  if a.alive ~= b.alive then return a.alive end
  if not a.alive and a.out_at ~= b.out_at then return a.out_at > b.out_at end
  if a.score ~= b.score then return a.score > b.score end
  if (a.d.hits or 0) ~= (b.d.hits or 0) then return (a.d.hits or 0) > (b.d.hits or 0) end
end
function G.note(r, p) return p.score > 0 and r:say("note", {n = p.score}) or "" end
return G
