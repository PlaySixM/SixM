-- High Tide: a tower whose floors vanish from the bottom. A wide ramp the long way round, steps for the brave.
local K, C = require("kit"), require("common")
local G = {id = "tide", category = "falling", min = 2, max = 12, fill = 8, minutes = 3, limit_s = 120, every = 500, unit = "s", count_plates = true}
local H, PITCH = 3, 22       -- a floor's height; a ramp is 8 m long: 3 m up at 22 degrees
local COLOUR = {"coral", "amber", "lime", "cyan", "violet"}
function G.rounds() return 2 end

function G.make(n, rng, r)
  local s = K.stage()
  local side, floors = n <= 8 and 5 or 6, n <= 4 and 5 or 6
  s.side, s.count, s.floors, s.route = side, floors, {}, {}
  local h = (side + 1) / 2
  -- A place on the first side of the tower, turned to side q (quarter turns to the left).
  local function turn(x, y, q) for _ = 1, q % 4 do x, y = -y, x end return x, y end
  local function cell(i, j, q) return turn((i - h) * 4, (j - h) * 4, q) end
  local hole = {}            -- floor -> "x,y" -> true
  local function key(x, y) return math.floor(x * 10 + .5) .. "," .. math.floor(y * 10 + .5) end
  local spin = rng:chance(.5) and 1 or 3    -- the ramps go round the tower to the left or to the right
  local q = rng:int(0, 3)
  for f = 1, floors do s.floors[f] = {ids = {}, cells = {}}; hole[f] = {} end
  for f = 1, floors - 1 do
    local z = (f - 1) * H
    local x, y = cell(1, 2.5, q)
    s.floors[f].ids[#s.floors[f].ids + 1] = s:add("ramp", x, y, z + H / 2, {yaw = (q % 4) * 90, pitch = PITCH, colour = "white"})
    for j = 2, 3 do local a, b = cell(1, j, q); hole[f + 1][key(a, b)] = true end
    -- Steps on the other side, 1 m up each. Panes: a pillar would hang down into the ramp two floors below.
    local across = q + 2
    local a, b = cell(1, 3, across)
    hole[f + 1][key(a, b)] = true
    for k, d in ipairs({-1.4, .5}) do
      local px, py = cell(1, 3 + d / 4, across)
      s.floors[f].ids[#s.floors[f].ids + 1] = s:add("glass", px, py, z + k * 1.0, {colour = "amber"})
    end
    local function at(i, j, side_q, zz) local px, py = cell(i, j, side_q); return {x = px, y = py, z = zz} end
    s.route[f] = {ramp = {at(1, 1, q, z), at(1, 1.6, q, z), at(1, 3.45, q, z + H), at(1, 4, q, z + H)},
                  steps = {at(1, 2.2, across, z), at(1, 3 - 1.4 / 4, across, z + 1), at(1, 3 + .5 / 4, across, z + 2), at(1, 4, across, z + H)}}
    q = q + spin
  end
  for f = 1, floors do
    for j = 1, side do for i = 1, side do
      local x, y = (i - h) * 4, (j - h) * 4
      if not hole[f][key(x, y)] then
        local id = s:add("tile", x, y, (f - 1) * H, {colour = f % 2 == 0 and COLOUR[(f // 2 - 1) % #COLOUR + 1] or "base"})
        local fl = s.floors[f]
        fl.ids[#fl.ids + 1], fl.cells[#fl.cells + 1] = id, {id = id, x = x, y = y, z = (f - 1) * H}
      end
    end end
  end
  -- Everybody starts in the middle of the ground floor, as far from the ramp as from the steps.
  s:ring(n, n > 8 and 5.5 or 4, 0, 0)
  r.data.tide = 0
  return s
end
-- When floor f begins to blink, ms after GO, and how long until it falls.
function G.when(f) local at = 0; for k = 1, f do at = at + math.max(6500, 11500 - 1000 * k) end return at end
G.WARN = 3500
function G.start(r)
  local s = r.stage
  for f = 1, s.count - 1 do
    r:after(G.when(f), function()
      r.data.tide = f
      r:drop(s.floors[f].ids, G.WARN)
      if f == 1 then r:toast(nil, r:say("rising"), "bad") end
      r:redraw()
    end)
  end
  local top = s.floors[s.count]
  r:after(G.when(s.count - 1) + G.WARN, function()
    r:banner(nil, r:say("top"), r:say("top_text"), {tone = "bad"})
    r:rules({shove = true})
    r:hud(nil, {keys = {{key = "action", label = r:say("shove")}}})
    local ids = {}
    for i, c in ipairs(top.cells) do ids[i] = c.id end
    C.one_by_one(r, ids, 2500, {slow = 900, fast = 500})
  end)
end
local function floor_of(r, p) return K.clamp(math.floor(((p.z or 0) + .6) / H) + 1, 1, r.stage.count) end
function G.tick(r)
  r:poses()
  for _, p in ipairs(r:where()) do local f = floor_of(r, p); if f ~= p.d.floor then p.d.floor = f; r:redraw() end end
end
function G.top(r, p) return {{label = r:say("level"), value = (p.d.floor or 1) .. " / " .. r.stage.count}} end
function G.note(r, p) return p.alive and r:say("floor", {n = p.d.floor or 1}) or "" end
function G.best(r, p) return math.floor(((p.out_at or r:now()) - r.t0) / 1000) end
return G
