-- online.builder: the house document (v1) as the server checks it. The same rules as ui/builder/plan.js (the page) and
-- shared/house_plan.hpp (the game); tests/data/house_plans holds the three together. Nothing here changes a house: the page
-- does that, the server reads the text it gets, says what is wrong and writes it in the one canonical form.
-- The format: docs/developers/BUILDER.md.
local P = {}

local function set(list) local s = {}; for _, v in ipairs(list) do s[v] = true end; return s end
P.LISTS = {
  base = set{"low", "raised", "high"},
  outside = set{"siding", "stucco", "cedar", "brick", "shingles", "battens"},
  roof = set{"slate", "clay", "metal", "shingle"},
  rail = set{"none", "turned", "square", "iron"},
  door = set{"solid", "glass", "mixed"},
  window = set{"plain", "frame", "awning", "shutters"},
  pitch = set{"flat", "low", "steep"},
  eaves = set{"none", "narrow", "wide"},
  walls = set{"cream", "sage", "panelling", "shiplap", "wallpaper", "darkwood", "halftile", "metro", "greentile", "splashback", "concrete"},
  floor = set{"oak", "walnut", "parquet", "terracotta", "checker", "whitetile", "concrete", "carpet"},
  opening = set{"door.single", "door.double", "door.french", "door.front", "door.sliding", "door.way", "door.garage",
                "window.double", "window.picture", "window.tall", "window.small", "window.narrow", "window.sliding"},
  item = set{"fence.picket", "fence.iron", "gate", "path", "hedge", "tree.palm", "tree.oak", "bush", "light.post", "light.wall", "mailbox"},
}
P.LIMITS = {pieces = 780, bytes = 12288, items = 120, list = 600, far = 40, lot_min = 4, lot_max = 16}
-- What each part costs of the piece limit (the generator builds with these numbers; plan.js has the same table).
P.COST = {wall_out = 6, wall_in = 5, opening = 5, closet = 1, cell = 4, porch = 4, edge = 3, rail = 3, stairs = 1, base = 1, eaves = 1, trim = 1, steps = 4, item = 1, fence = 2}
local LISTS, LIMITS, COST = P.LISTS, P.LIMITS, P.COST
local DETAILS = {"rail", "steps", "door", "window", "pitch", "eaves"}
local FLIPS = {["door.single"] = true, ["door.front"] = true}
local ON_EDGE = {["fence.picket"] = true, ["fence.iron"] = true, gate = true, hedge = true}
local DX, DY = {[0] = 1, 0, -1, 0}, {[0] = 0, 1, 0, -1}
local floor = math.floor

-- ---- JSON, only as much as a document needs: strict, no surprises, at most 6 levels deep --------------------------------------
local LIST = {}
local function is_list(t) return type(t) == "table" and getmetatable(t) == LIST end
local function is_record(t) return type(t) == "table" and getmetatable(t) ~= LIST end
function P.decode(text, deepest)
  deepest = deepest or 6
  local at, value = 1, nil
  local function fail(why) error({json = why .. " at " .. at}, 0) end
  local function space() at = text:find("[^ \t\r\n]", at) or #text + 1 end
  local function str()
    local from = at + 1
    local to = text:find('["\\%c]', from)
    if not to or text:byte(to) ~= 34 then fail("string") end  -- a document's strings have nothing to escape
    at = to + 1
    return text:sub(from, to - 1)
  end
  function value(depth)
    if depth > deepest then fail("too deep") end
    space()
    local c = text:sub(at, at)
    if c == '"' then return str() end
    if c == "{" then
      local t = {}
      at = at + 1; space()
      if text:sub(at, at) == "}" then at = at + 1; return t end
      while true do
        space()
        if text:sub(at, at) ~= '"' then fail("name") end
        local k = str()
        if t[k] ~= nil then fail("twice") end
        space()
        if text:sub(at, at) ~= ":" then fail("colon") end
        at = at + 1
        t[k] = value(depth + 1)
        space()
        local s = text:sub(at, at)
        at = at + 1
        if s == "}" then return t elseif s ~= "," then fail("record") end
      end
    end
    if c == "[" then
      local t, n = setmetatable({}, LIST), 0
      at = at + 1; space()
      if text:sub(at, at) == "]" then at = at + 1; return t end
      while true do
        n = n + 1
        t[n] = value(depth + 1)
        space()
        local s = text:sub(at, at)
        at = at + 1
        if s == "]" then return t elseif s ~= "," then fail("list") end
      end
    end
    local word = text:match("^%a+", at)
    if word == "true" or word == "false" then at = at + #word; return word == "true" end
    local num = text:match("^%-?%d+%.?%d*", at)
    if not num or #num > 12 or num:sub(-1) == "." or text:find("^[eE]", at + #num) then fail("value") end
    at = at + #num
    local v = tonumber(num)
    return math.tointeger(v) or v
  end
  local ok, r = pcall(function()
    if type(text) ~= "string" then fail("no text") end
    local v = value(1)
    space()
    if at <= #text then fail("more") end
    return v
  end)
  if ok then return r end
  return nil, type(r) == "table" and r.json or "unreadable"
end

-- ---- the shape: types, known names, how many --------------------------------------------------------------------------------
local function int(v) return math.type(v) == "integer" and v >= -LIMITS.far and v <= LIMITS.far end
local function each(l, test)
  if not is_list(l) or #l > LIMITS.list then return false end
  for _, v in ipairs(l) do if not test(v) then return false end end
  return true
end
local function edge(e) return is_record(e) and int(e.x) and int(e.y) and (e.d == "h" or e.d == "v") end
local function four(p) return is_list(p) and #p == 4 and int(p[1]) and int(p[2]) and int(p[3]) and int(p[4]) end
local function has(list, v) return type(v) == "string" and LISTS[list][v] == true end
--- nil when the shape is right, else what is wrong with it.
function P.shape(d)
  if not is_record(d) or d.v ~= 1 then return "version" end
  for _, k in ipairs({"base", "outside", "roof"}) do if not has(k, d[k]) then return k end end
  if not is_record(d.details) then return "details" end
  for _, k in ipairs(DETAILS) do
    if k == "steps" then if type(d.details.steps) ~= "boolean" then return k end
    elseif not has(k, d.details[k]) then return k end
  end
  if not is_list(d.levels) or #d.levels < 1 or #d.levels > 2 then return "levels" end
  for _, l in ipairs(d.levels) do
    if not is_record(l) then return "levels" end
    if not each(l.walls, function(w) return four(w) and (w[1] == w[3]) ~= (w[2] == w[4]) end) then return "walls" end
    if not each(l.openings, function(o) return edge(o) and has("opening", o.k) and (o.flip == 0 or o.flip == 1) end) then return "openings" end
    if not each(l.closets, function(c) return edge(c) and (c.side == 0 or c.side == 1) end) then return "closets" end
    if not each(l.porch, function(p) return four(p) and p[3] >= 1 and p[4] >= 1 end) then return "porch" end
    if not each(l.stairs, function(s) return is_record(s) and int(s.x) and int(s.y) and int(s.dir) and s.dir >= 0 and s.dir <= 3 and (s.len == 2 or s.len == 3) end) then return "stairs" end
    if not each(l.rooms, function(r) return is_record(r) and int(r.x) and int(r.y) and has("walls", r.walls) and has("floor", r.floor) end) then return "rooms" end
  end
  local function num(v) return type(v) == "number" and v == v and math.abs(v) <= LIMITS.far end
  if not each(d.outside_items, function(i) return is_record(i) and has("item", i.k) and num(i.x) and num(i.y) and math.type(i.rz) == "integer" and math.abs(i.rz) <= 3600 end) then
    return "outside_items"
  end
end

-- ---- edges, cells and rooms ----------------------------------------------------------------------------------------------------
-- An edge or a cell as one number: x and y stay within +-(3 * far).
local function key(x, y) return (y + 128) * 512 + (x + 128) end
local function ekey(x, y, d) return key(x, y) * 2 + (d == "v" and 1 or 0) end
local function unkey(k) return k % 512 - 128, k // 512 - 128 end
local function edges_of(walls)
  local e, n = {}, 0
  for _, w in ipairs(walls) do
    local x1, y1, x2, y2 = w[1], w[2], w[3], w[4]
    if y1 == y2 then for x = math.min(x1, x2), math.max(x1, x2) - 1 do local k = ekey(x, y1, "h"); if not e[k] then e[k] = {x = x, y = y1, d = "h"}; n = n + 1 end end
    else for y = math.min(y1, y2), math.max(y1, y2) - 1 do local k = ekey(x1, y, "v"); if not e[k] then e[k] = {x = x1, y = y, d = "v"}; n = n + 1 end end end
  end
  return e, n
end
local function runs_of(edges)
  local out = {}
  for _, e in pairs(edges) do
    local dx, dy = e.d == "h" and 1 or 0, e.d == "h" and 0 or 1
    if not edges[ekey(e.x - dx, e.y - dy, e.d)] then
      local n = 1
      while edges[ekey(e.x + dx * n, e.y + dy * n, e.d)] do n = n + 1 end
      out[#out + 1] = {e.x, e.y, e.x + dx * n, e.y + dy * n}
    end
  end
  table.sort(out, function(a, b)
    for i = 1, 4 do if a[i] ~= b[i] then return a[i] < b[i] end end
    return false
  end)
  return out
end
-- Side 0 of an edge is the cell before it (y - 1 or x - 1), side 1 the cell (x, y).
local function side_cell(e, side)
  if e.d == "h" then return e.x, side == 1 and e.y or e.y - 1 end
  return side == 1 and e.x or e.x - 1, e.y
end
local function between(x, y, dir)  -- the edge between a cell and its neighbour, as its key
  if dir == 0 then return ekey(x + 1, y, "v") elseif dir == 1 then return ekey(x, y + 1, "h") elseif dir == 2 then return ekey(x, y, "v") end
  return ekey(x, y, "h")
end
local function rooms_of(edges)
  local of, rooms = {}, {}
  local x0, y0, x1, y1 = math.huge, math.huge, -math.huge, -math.huge
  for _, e in pairs(edges) do
    x0, y0 = math.min(x0, e.x), math.min(y0, e.y)
    x1, y1 = math.max(x1, e.x + (e.d == "h" and 1 or 0)), math.max(y1, e.y + (e.d == "v" and 1 or 0))
  end
  if x0 == math.huge then return of, rooms end
  local function flood(sx, sy, id)
    local cells, n = {{sx, sy}}, 1
    of[key(sx, sy)] = id
    while cells[n] do
      local x, y = cells[n][1], cells[n][2]
      n = n + 1
      for dir = 0, 3 do
        local nx, ny = x + DX[dir], y + DY[dir]
        if nx >= x0 - 1 and ny >= y0 - 1 and nx <= x1 and ny <= y1 and not of[key(nx, ny)] and not edges[between(x, y, dir)] then
          of[key(nx, ny)] = id
          cells[#cells + 1] = {nx, ny}
        end
      end
    end
    return cells
  end
  flood(x0 - 1, y0 - 1, -1)
  for y = y0, y1 - 1 do
    for x = x0, x1 - 1 do
      if not of[key(x, y)] then rooms[#rooms + 1] = {x = x, y = y, cells = flood(x, y, #rooms + 1)} end
    end
  end
  for k, v in pairs(of) do if v < 0 then of[k] = nil end end
  return of, rooms
end
function P.analyse(doc)
  local A = {}
  for n, l in ipairs(doc.levels) do
    local edges = edges_of(l.walls)
    local of, rooms = rooms_of(edges)
    local porch = {}
    for _, p in ipairs(l.porch) do for y = p[2], p[2] + p[4] - 1 do for x = p[1], p[1] + p[3] - 1 do porch[key(x, y)] = true end end end
    A[n] = {edges = edges, of = of, rooms = rooms, porch = porch}
  end
  return A
end
local function room_at(L, x, y) return L and L.of[key(x, y)] or nil end
P.room_at = room_at

-- ---- the canonical form --------------------------------------------------------------------------------------------------------
local function rects(cells)
  local order, out = {}, {}
  for k in pairs(cells) do order[#order + 1] = k end
  table.sort(order)  -- by y, then x
  local left = {}
  for _, k in ipairs(order) do left[k] = true end
  for _, k in ipairs(order) do
    if left[k] then
      local x, y = unkey(k)
      local w, h = 1, 1
      while left[key(x + w, y)] do w = w + 1 end
      while true do
        local whole = true
        for i = 0, w - 1 do if not left[key(x + i, y + h)] then whole = false break end end
        if not whole then break end
        h = h + 1
      end
      for j = 0, h - 1 do for i = 0, w - 1 do left[key(x + i, y + j)] = nil end end
      out[#out + 1] = {x, y, w, h}
    end
  end
  return out
end
local function values(t, less)
  local out = {}
  for _, v in pairs(t) do out[#out + 1] = v end
  table.sort(out, less)
  return out
end
local function by_edge(a, b)
  if a.x ~= b.x then return a.x < b.x end
  if a.y ~= b.y then return a.y < b.y end
  return a.d < b.d
end
function P.clean(doc)
  local out = {v = 1, base = doc.base, outside = doc.outside, roof = doc.roof, details = {}, levels = {}, outside_items = {}}
  for _, k in ipairs(DETAILS) do out.details[k] = doc.details[k] end
  for n, l in ipairs(doc.levels) do
    local edges, count = edges_of(l.walls)
    if n == 1 or count > 0 then
      local c = {walls = runs_of(edges), porch = {}, stairs = {}, rooms = {}}
      local open, closets, stairs = {}, {}, {}
      for _, o in ipairs(l.openings) do
        local k = ekey(o.x, o.y, o.d)
        if edges[k] then open[k] = {x = o.x, y = o.y, d = o.d, k = o.k, flip = FLIPS[o.k] and o.flip or 0} end
      end
      for _, o in ipairs(l.closets) do
        local k = ekey(o.x, o.y, o.d)
        if edges[k] and not open[k] then closets[k] = {x = o.x, y = o.y, d = o.d, side = o.side} end
      end
      c.openings, c.closets = values(open, by_edge), values(closets, by_edge)
      if n == 1 then
        local cells = {}
        for _, p in ipairs(l.porch) do for y = p[2], p[2] + p[4] - 1 do for x = p[1], p[1] + p[3] - 1 do cells[key(x, y)] = true end end end
        c.porch = rects(cells)
        for _, s in ipairs(l.stairs) do stairs[key(s.x, s.y)] = {x = s.x, y = s.y, dir = s.dir, len = s.len} end
        c.stairs = values(stairs, function(a, b) if a.x ~= b.x then return a.x < b.x end return a.y < b.y end)
      end
      local of, rooms = rooms_of(edges)
      local first = {}
      for _, r in ipairs(l.rooms) do local id = of[key(r.x, r.y)]; if id and not first[id] then first[id] = r end end
      for id, r in ipairs(rooms) do
        local f = first[id]
        if f and (f.walls ~= "cream" or f.floor ~= "oak") then c.rooms[#c.rooms + 1] = {x = r.x, y = r.y, walls = f.walls, floor = f.floor} end
      end
      out.levels[#out.levels + 1] = c
    end
  end
  local items = {}
  for _, i in ipairs(doc.outside_items) do
    local turn = i.k == "path" and 1 or ON_EDGE[i.k] and 180 or 360
    local o = {k = i.k, x = floor(i.x * 4 + 0.5), y = floor(i.y * 4 + 0.5), rz = i.rz % turn}  -- quarters of a cell while sorting
    items[o.k .. "," .. o.x .. "," .. o.y .. "," .. o.rz] = o
  end
  out.outside_items = values(items, function(a, b)
    if a.k ~= b.k then return a.k < b.k end
    if a.x ~= b.x then return a.x < b.x end
    if a.y ~= b.y then return a.y < b.y end
    return a.rz < b.rz
  end)
  for _, o in ipairs(out.outside_items) do o.x, o.y = o.x / 4, o.y / 4 end
  return out
end
local function num(v)  -- 3, 3.25, -0.5
  local i = math.tointeger(v)
  return i and tostring(i) or (("%.2f"):format(v):gsub("0$", ""))
end
local function join(list, fn)
  local t = {}
  for n, v in ipairs(list) do t[n] = fn(v) end
  return "[" .. table.concat(t, ",") .. "]"
end
local function quad(p) return ("[%d,%d,%d,%d]"):format(p[1], p[2], p[3], p[4]) end
--- The text of a clean document.
function P.text(d)
  local D = d.details
  return ('{"v":1,"base":"%s","outside":"%s","roof":"%s","details":{"rail":"%s","steps":%s,"door":"%s","window":"%s","pitch":"%s","eaves":"%s"},"levels":%s,"outside_items":%s}')
    :format(d.base, d.outside, d.roof, D.rail, tostring(D.steps), D.door, D.window, D.pitch, D.eaves,
      join(d.levels, function(l)
        return '{"walls":' .. join(l.walls, quad) ..
          ',"openings":' .. join(l.openings, function(o) return ('{"x":%d,"y":%d,"d":"%s","k":"%s","flip":%d}'):format(o.x, o.y, o.d, o.k, o.flip) end) ..
          ',"closets":' .. join(l.closets, function(o) return ('{"x":%d,"y":%d,"d":"%s","side":%d}'):format(o.x, o.y, o.d, o.side) end) ..
          ',"porch":' .. join(l.porch, quad) ..
          ',"stairs":' .. join(l.stairs, function(s) return ('{"x":%d,"y":%d,"dir":%d,"len":%d}'):format(s.x, s.y, s.dir, s.len) end) ..
          ',"rooms":' .. join(l.rooms, function(r) return ('{"x":%d,"y":%d,"walls":"%s","floor":"%s"}'):format(r.x, r.y, r.walls, r.floor) end) .. "}"
      end),
      join(d.outside_items, function(i) return ('{"k":"%s","x":%s,"y":%s,"rz":%d}'):format(i.k, num(i.x), num(i.y), i.rz) end))
end

-- ---- what is wrong with a house ------------------------------------------------------------------------------------------------
local function is_door(k) return k:sub(1, 5) == "door." end
local function stair_cells(s)
  local c = {}
  for i = 0, s.len - 1 do c[#c + 1] = {s.x + DX[s.dir] * i, s.y + DY[s.dir] * i} end
  return c
end
function P.pieces(doc, A)
  A = A or P.analyse(doc)
  local D, n = doc.details, 0
  for lev, l in ipairs(doc.levels) do
    local L, above = A[lev], A[lev + 1]
    for _, e in pairs(L.edges) do
      local ax, ay = side_cell(e, 0)
      local bx, by = side_cell(e, 1)
      local a, b = room_at(L, ax, ay), room_at(L, bx, by)
      if a and b then n = n + COST.wall_in
      else
        n = n + COST.wall_out
        if lev == 1 then n = n + COST.base end
        if a or b then
          if a then bx, by = ax, ay end
          if not room_at(above, bx, by) then n = n + COST.eaves end
        end
      end
    end
    for _, o in ipairs(l.openings) do
      n = n + COST.opening + (not is_door(o.k) and (D.window == "awning" or D.window == "shutters") and COST.trim or 0)
      if D.steps and lev == 1 and is_door(o.k) then
        local ax, ay = side_cell(o, 0)
        local bx, by = side_cell(o, 1)
        if (room_at(L, ax, ay) == nil) ~= (room_at(L, bx, by) == nil) then n = n + COST.steps end
      end
    end
    n = n + #l.closets * COST.closet + #l.stairs * COST.stairs
    for _, r in ipairs(L.rooms) do
      n = n + COST.cell * #r.cells
    end
    for k in pairs(L.porch) do
      n = n + COST.porch
      local x, y = unkey(k)
      for dir = 0, 3 do
        if not L.porch[key(x + DX[dir], y + DY[dir])] and not L.edges[between(x, y, dir)] then n = n + COST.edge + (D.rail == "none" and 0 or COST.rail) end
      end
    end
  end
  for _, i in ipairs(doc.outside_items) do n = n + ((i.k == "fence.picket" or i.k == "gate") and COST.fence or COST.item) end
  return n
end
--- Every problem of a clean document on a lot of w x h cells: {{code, level (0, 1), x, y}}, sorted by level, y, x, code.
function P.issues(doc, w, h, A)
  A = A or P.analyse(doc)
  local out = {}
  local function add(code, level, x, y) out[#out + 1] = {code = code, level = level, x = x, y = y} end
  local function inside(x, y) return x >= 0 and y >= 0 and x < w and y < h end
  local ground, top = A[1], A[2]
  for lev, l in ipairs(doc.levels) do
    local L, n = A[lev], lev - 1
    for _, r in ipairs(l.walls) do if r[1] < 0 or r[2] < 0 or r[3] > w or r[4] > h then add("outside_lot", n, r[1], r[2]) end end
    local doored, way = {}, false
    for _, o in ipairs(l.openings) do
      if is_door(o.k) then
        local a, b = room_at(L, side_cell(o, 0)), room_at(L, side_cell(o, 1))
        if a then doored[a] = true end
        if b then doored[b] = true end
        if (a ~= nil) ~= (b ~= nil) then
          way = true
          if n == 1 then add("door_drop", 1, o.x, o.y) end
        end
      end
    end
    for _, c in ipairs(l.closets) do if not room_at(L, side_cell(c, c.side)) then add("closet_no_room", n, c.x, c.y) end end
    if n == 0 then
      if L.rooms[1] and not way then add("no_way_in", 0, L.rooms[1].x, L.rooms[1].y) end
      for k in pairs(L.porch) do
        local x, y = unkey(k)
        if not inside(x, y) then add("outside_lot", 0, x, y) end
        if L.of[k] then add("porch_inside", 0, x, y) end
      end
    else
      for _, e in pairs(L.edges) do
        if not room_at(ground, side_cell(e, 0)) and not room_at(ground, side_cell(e, 1)) then add("no_support", 1, e.x, e.y) end
      end
      for _, r in ipairs(L.rooms) do for _, c in ipairs(r.cells) do if not room_at(ground, c[1], c[2]) then add("no_support", 1, c[1], c[2]) end end end
    end
    -- Stairs belong to level 0; the level above has a hole over them.
    local used, good = {}, 0
    for _, s in ipairs(doc.levels[1].stairs) do
      local cells = stair_cells(s)
      local function joined(M, count)  -- the one room that holds the first `count` cells of the way up, no wall between them
        if not M then return nil end
        local id = room_at(M, s.x, s.y)
        for i = 1, count - 1 do
          local x, y = s.x + DX[s.dir] * i, s.y + DY[s.dir] * i
          if not id or room_at(M, x, y) ~= id or M.edges[between(x - DX[s.dir], y - DY[s.dir], s.dir)] then return nil end
        end
        return id
      end
      local below, above = joined(ground, s.len), joined(top, s.len + 1)
      if n == 0 then
        local out_of, over = false, false
        for _, c in ipairs(cells) do
          if not inside(c[1], c[2]) then out_of = true end
          if used[key(c[1], c[2])] then over = true end
        end
        if out_of then add("outside_lot", 0, s.x, s.y) end
        if not below then add("stairs_wall", 0, s.x, s.y) end
        if not above then add("stairs_no_floor", 0, s.x, s.y) end
        if over then add("stairs_overlap", 0, s.x, s.y) end
      end
      for _, c in ipairs(cells) do used[key(c[1], c[2])] = true end
      if n == 1 and below and above then good = good + 1; doored[above] = true end
    end
    local function blocked(e, side) return used[key(side_cell(e, side))] == true end
    for _, o in ipairs(l.openings) do if is_door(o.k) and (blocked(o, 0) or blocked(o, 1)) then add("door_stairs", n, o.x, o.y) end end
    for _, c in ipairs(l.closets) do if blocked(c, c.side) then add("door_stairs", n, c.x, c.y) end end
    if n == 1 and L.rooms[1] and good == 0 then add("no_stairs", 1, L.rooms[1].x, L.rooms[1].y) end
    for id, r in ipairs(L.rooms) do if not doored[id] then add("room_no_door", n, r.x, r.y) end end
  end
  for _, i in ipairs(doc.outside_items) do
    if i.x < 0 or i.y < 0 or i.x > w or i.y > h then add("outside_lot", 0, floor(i.x), floor(i.y)) end
    local e = 0.01
    if room_at(ground, floor(i.x - e), floor(i.y - e)) and room_at(ground, floor(i.x + e), floor(i.y - e)) and
       room_at(ground, floor(i.x - e), floor(i.y + e)) and room_at(ground, floor(i.x + e), floor(i.y + e)) then
      add("item_inside", 0, floor(i.x), floor(i.y))
    end
  end
  if #doc.outside_items > LIMITS.items then add("too_many_items", 0, 0, 0) end
  if P.pieces(doc, A) > LIMITS.pieces then add("too_many_pieces", 0, 0, 0) end
  if #P.text(doc) > LIMITS.bytes then add("too_big", 0, 0, 0) end
  table.sort(out, function(a, b)
    if a.level ~= b.level then return a.level < b.level end
    if a.y ~= b.y then return a.y < b.y end
    if a.x ~= b.x then return a.x < b.x end
    return a.code < b.code
  end)
  return out
end
--- Text from outside -> the clean document and its canonical text, or nil and what is wrong with it.
function P.read(text)
  if type(text) ~= "string" or #text > LIMITS.bytes then return nil, "too_big" end
  local raw = P.decode(text)
  local why = raw == nil and "unreadable" or P.shape(raw)
  if why then return nil, why end
  local doc = P.clean(raw)
  return doc, P.text(doc)
end
P.key, P.edge_key, P.side_cell, P.is_door = key, ekey, side_cell, is_door
return P
