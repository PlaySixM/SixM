-- Car Trapdoor: the slabs fall behind the cars. Three floors.
local K, C = require("kit"), require("common")
local G = {id = "carfloor", category = "cars", min = 2, max = 8, fill = 6, minutes = 3, limit_s = 120, every = 100, car = "slabs", unit = "s", count_plates = true}
local GAP = 9
local COLOUR = {"coral", "violet", "base"}
function G.rounds() return 3 end   -- short ones
function G.make(n, rng)
  local s = K.stage()
  local side = n <= 2 and 5 or n <= 4 and 6 or n <= 8 and 8 or 10
  s.cells = {}
  local top
  for f = 1, 3 do
    local cells = s:grid("slab", side, 8, (f - 1) * GAP, K.SHAPES[f == 1 and "square" or rng:pick({"square", "disc", "corners"})], {colour = COLOUR[f]})
    for _, c in ipairs(cells) do c.floor = f; s.cells[c.id] = c end
    top = cells
  end
  C.spawns_on(s, top, n, side * 8 * .36)
  for _, p in ipairs(s.spawns) do p.heading = (p.heading + 90) % 360 end
  return s
end
function G.start(r) r.data.cracks = C.cracks(r, {cells = r.stage.cells, slow = 1600, fast = 900, ramp = 70000, late = 60000, finish = 108000, grace = 1200}) end
function G.tick(r, t) r.data.cracks:tick(t) end
function G.step(r, _, e) r.data.cracks:hit(e.piece) end
function G.car_lost(r, p) r:out(p, "fell") end
function G.note(r, p) return p.alive and p.z and r:say("floor", {n = K.clamp(math.floor((p.z + 3) / GAP) + 1, 1, 3)}) or "" end
function G.best(r, p) return math.floor(((p.out_at or r:now()) - r.t0) / 1000) end
return G
