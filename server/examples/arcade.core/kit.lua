-- What the games build with: a random generator that gives the same stage for the same seed, sizes, and shapes of floors.
-- No server calls in here.
local K = {}

-- How far people get. The stages are built for somebody slower than a good player: what a stage asks for is always possible.
K.RUN = 5.0        -- metres a second on foot, on the safe side
K.JUMP = 4.0       -- a running jump, edge to edge
K.HOP = 1.5        -- a standing one
K.STEP_UP = 1.0    -- as high as a jump gets
K.REACT = 0.7      -- seconds to see, think and turn, with 200 ms ping in it
K.TILE, K.SLAB, K.FLOOR = 4, 8, 16
K.KILL = -10       -- every stage stands on z >= 0; below this a player is out

-- ---- random numbers -------------------------------------------------------------------------------------------------------
local Rng = {}
Rng.__index = Rng
function K.rng(seed)
  local s = (math.tointeger(math.floor(seed)) or 1) & 0x7fffffff
  return setmetatable({s = (s * 48271 + 11) % 2147483647 + 1}, Rng)
end
function Rng:next()
  self.s = self.s * 48271 % 2147483647
  return self.s
end
function Rng:float(a, b)
  local f = (self:next() - 1) / 2147483646
  if a then return a + (b - a) * f end
  return f
end
function Rng:int(a, b) return a + self:next() % (b - a + 1) end
function Rng:chance(p) return self:float() < p end
function Rng:pick(list) return list[self:int(1, #list)] end
function Rng:shuffle(list)
  for i = #list, 2, -1 do
    local j = self:int(1, i)
    list[i], list[j] = list[j], list[i]
  end
  return list
end

-- ---- numbers --------------------------------------------------------------------------------------------------------------
function K.clamp(v, lo, hi) return v < lo and lo or v > hi and hi or v end
function K.lerp(a, b, t) return a + (b - a) * K.clamp(t, 0, 1) end
function K.dist(a, b) return math.sqrt((a.x - b.x) ^ 2 + (a.y - b.y) ^ 2) end
function K.round(v, n) local k = 10 ^ (n or 0); return math.floor(v * k + .5) / k end
function K.copy(t)
  if type(t) ~= "table" then return t end
  local r = {}
  for k, v in pairs(t) do r[k] = K.copy(v) end
  return r
end
function K.count(t) local n = 0; for _ in pairs(t) do n = n + 1 end return n end
-- The heading (clockwise, 0 along y) from a to b.
function K.heading(a, b) return math.deg(math.atan(b.x - a.x, b.y - a.y)) % 360 end

-- The colours a player or a field can have. `base` is the floor's own, `dark` is too close to it.
K.COLOURS = {"coral", "cyan", "lime", "violet", "amber", "white"}
K.SYMBOL = {coral = "sun", amber = "bolt", lime = "palm", cyan = "wave", violet = "star", white = "ring", dark = "cross"}

-- ---- a stage --------------------------------------------------------------------------------------------------------------
-- pieces for msix.arena.build, spawns {x, y, z, heading}, marks; `at` finds a piece by its id.
local Stage = {}
Stage.__index = Stage
function K.stage() return setmetatable({pieces = {}, spawns = {}, marks = {}, at = {}, gone = {}}, Stage) end
function Stage:add(kind, x, y, z, o)
  local p = {id = #self.pieces + 1, kind = kind, x = x, y = y, z = z}
  for k, v in pairs(o or {}) do p[k] = v end
  if p.gone then p.gone = nil; self.gone[#self.gone + 1] = p.id end
  self.pieces[p.id], self.at[p.id] = p, p
  return p.id, p
end
function Stage:spawn(x, y, z, heading) self.spawns[#self.spawns + 1] = {x = x, y = y, z = z, heading = (heading or 0) % 360} end
function Stage:mark(kind, x, y, z, o)
  local m = {id = #self.marks + 1, kind = kind, x = x, y = y, z = z}
  for k, v in pairs(o or {}) do m[k] = v end
  self.marks[m.id] = m
  return m.id
end
-- n places evenly round a circle, everybody looking at the middle.
function Stage:ring(n, radius, z, phase)
  for i = 1, n do
    local a = (i - 1) / n * 2 * math.pi + (phase or 0)
    local x, y = math.sin(a) * radius, math.cos(a) * radius
    self:spawn(x, y, z, math.deg(a) + 180)
  end
end

-- ---- grids ----------------------------------------------------------------------------------------------------------------
-- A square field of side x side cells, `pitch` metres apart, round (0, 0). keep(i, j, u, v) says which cells there are:
-- u, v run from -1 to 1 across the field. Returns the list of {id, i, j, x, y, z}.
function Stage:grid(kind, side, pitch, z, keep, o)
  local cells = {}
  for j = 1, side do
    for i = 1, side do
      local x, y = (i - (side + 1) / 2) * pitch, (j - (side + 1) / 2) * pitch
      local h = math.max(1, (side - 1) / 2)
      local u, v = (i - (side + 1) / 2) / h, (j - (side + 1) / 2) / h
      if not keep or keep(i, j, u, v) then
        cells[#cells + 1] = {id = (self:add(kind, x, y, z, o)), i = i, j = j, x = x, y = y, z = z, u = u, v = v}
      end
    end
  end
  return cells
end
-- Shapes of a field that look the same from all four sides, so no side is the better one.
K.SHAPES = {
  square = function() return true end,
  disc = function(_, _, u, v) return u * u + v * v <= 1.25 end,
  diamond = function(_, _, u, v) return math.abs(u) + math.abs(v) <= 1.35 end,
  ring = function(_, _, u, v) return math.max(math.abs(u), math.abs(v)) > .3 end,
  cross = function(_, _, u, v) return math.min(math.abs(u), math.abs(v)) <= .55 end,
  corners = function(_, _, u, v) return math.min(math.abs(u), math.abs(v)) > .12 or math.max(math.abs(u), math.abs(v)) < .55 end,
}
-- Whether one can walk (or jump at most `gap` metres) from every cell to every other one. half: half a cell's width.
function K.connected(cells, half, gap)
  if #cells == 0 then return false end
  local seen, todo, n = {[1] = true}, {1}, 1
  while #todo > 0 do
    local c = cells[table.remove(todo)]
    for k, d in ipairs(cells) do
      if not seen[k] then
        local dx, dy = math.max(0, math.abs(c.x - d.x) - 2 * half), math.max(0, math.abs(c.y - d.y) - 2 * half)
        if dx * dx + dy * dy <= gap * gap and math.abs(c.z - d.z) <= K.STEP_UP then
          seen[k], n = true, n + 1
          todo[#todo + 1] = k
        end
      end
    end
  end
  return n == #cells
end
-- Outside in: which ring of the field a cell is in, 1 at the edge.
function K.ring_of(cell, side) return math.floor(math.min(cell.i - 1, cell.j - 1, side - cell.i, side - cell.j)) + 1 end

-- Spreads `list` of ids over calls of msix.arena.* with at most n each.
function K.chunks(list, n)
  local out = {}
  for i = 1, #list, n do out[#out + 1] = table.move(list, i, math.min(i + n - 1, #list), 1, {}) end
  return out
end

-- ---- a yard for the shooting games: a floor with a wall round it and cover that is the same from all four sides ------------
-- size: slabs along a side. Returns the stage with many spawns, all at the edge.
function K.yard(rng, size, n, more)
  local s = K.stage()
  s.floor = s:grid("slab", size, 8, 0)
  local half = size * 4
  s.half = half
  s.walls = {}
  for k = 1, size * 2 do
    local t = (k - .5) * 4 - half
    for _, w in ipairs({{t, half, 0}, {t, -half, 0}, {half, t, 90}, {-half, t, 90}}) do
      s.walls[#s.walls + 1] = s:add("wall", w[1], w[2], 4, {yaw = w[3]})
    end
  end
  -- Cover in one quarter, turned three times. Nothing closer than 5 m to anything else: two people always fit between.
  local placed = {}
  local function free(x, y, r)
    for q = 0, 3 do
      local px, py = x, y
      for _ = 1, q do px, py = -py, px end
      for _, p in ipairs(placed) do if math.sqrt((px - p.x) ^ 2 + (py - p.y) ^ 2) < r then return false end end
      if q > 0 and math.sqrt((px - x) ^ 2 + (py - y) ^ 2) < r then return false end
    end
    return true
  end
  local kinds = {"block", "wall", "pillar", "block", "wall", "stack"}
  local want, tries = size + (n > 8 and 2 or 0) + (more or 0), 0
  local got = 0
  while got < want and tries < 400 do
    tries = tries + 1
    local x, y = rng:float(-half + 7, half - 7), rng:float(2.5, half - 7)
    if free(x, y, more and 5 or 5.5) then
      got = got + 1
      local kind, yaw = kinds[(got - 1) % #kinds + 1], rng:pick({0, 45, 90, 135})
      for q = 0, 3 do
        placed[#placed + 1] = {x = x, y = y, r = kind == "wall" and 2 or 1.5}
        if kind == "wall" then s:add("wall", x, y, 2.2, {yaw = yaw + q * 90})
        elseif kind == "pillar" then s:add("pillar", x, y, 5, {})
        elseif kind == "stack" then
          s:add("block", x, y, 2, {})
          s:add("block", x, y, 4, {yaw = 45})
        else s:add("block", x, y, 1.6, {yaw = yaw + q * 90}) end
        x, y = -y, x
      end
    end
  end
  s.cover = placed
  -- Spawns along the wall, four of them equal by turning, looking inside.
  local per = n > 8 and 4 or n > 4 and 3 or 2
  for k = 1, per do
    local t = (k - (per + 1) / 2) * (2 * half - 10) / per
    local x, y = t, -half + 2.5
    for q = 0, 3 do
      s:spawn(x, y, 0, K.heading({x = x, y = y}, {x = 0, y = 0}))
      x, y = -y, x
    end
  end
  return s
end
-- The spawn that is farthest from everybody in `others` (list of {x, y}), with a little chance in it.
function K.far_spawn(rng, spawns, others)
  local best, far = nil, -1
  for _, s in ipairs(spawns) do
    local near = 1e9
    for _, o in ipairs(others) do near = math.min(near, K.dist(s, o)) end
    near = math.min(near, 60) + rng:float(0, 3)
    if near > far then best, far = s, near end
  end
  return best
end

return K
