-- Trapdoor: plates crack under your feet and fall. Three floors.
local K, C = require("kit"), require("common")
local G = {id = "trapdoor", category = "falling", min = 2, max = 12, fill = 8, minutes = 3, limit_s = 130, every = 100, unit = "s", count_plates = true}
local GAP = 7   -- metres from floor to floor
local COLOUR = {"coral", "violet", "base"}
function G.rounds() return 3 end   -- short ones

function G.make(n, rng)
  local s = K.stage()
  local side = n <= 2 and 5 or n <= 4 and 6 or n <= 8 and 8 or n <= 12 and 10 or 11
  local names = side > 5 and {"square", "disc", "diamond", "ring", "cross", "corners"} or {"square", "disc", "ring", "corners"}
  rng:shuffle(names)
  s.cells, s.floors = {}, {}
  for f = 1, 3 do
    s.floors[f] = s:grid("tile", side, K.TILE, (f - 1) * GAP, K.SHAPES[f == 1 and "square" or names[f]], {colour = COLOUR[f]})
    for _, c in ipairs(s.floors[f]) do c.floor = f; s.cells[c.id] = c end
  end
  C.spawns_on(s, s.floors[3], n, side * 4 * .36)
  return s
end
function G.start(r) r.data.cracks = C.cracks(r, {cells = r.stage.cells, slow = 1000, fast = 550, ramp = 80000, late = 65000, finish = 120000}) end
function G.tick(r, t) r.data.cracks:tick(t) end
function G.step(r, _, e) r.data.cracks:hit(e.piece) end
function G.note(r, p) return p.alive and p.z and r:say("floor", {n = K.clamp(math.floor((p.z + 2) / GAP) + 1, 1, 3)}) or "" end
function G.best(r, p) return math.floor(((p.out_at or r:now()) - r.t0) / 1000) end
return G
