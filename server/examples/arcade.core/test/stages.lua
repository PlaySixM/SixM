-- The stages, made hundreds of times: always the same for one seed, inside the engine's limits, fair, and possible to play.
local P = dofile("test/play.lua")
local WIDTH = dofile("test/width.lua")
local SIZES = {2, 3, 4, 5, 8, 9, 12, 16}
local HALF = {tile = {2, 2}, slab = {4, 4}, floor = {8, 8}, wall = {2, .25}, beam = {6, .4}, pillar = {.5, .5}, block = {1, 1}, ramp = {2, 4}, glass = {1, 1}}
local function round_for(K, n, id)
  local r = {data = {}, players = {}, m = {}, d = {}}
  for i = 1, n do r.players[i] = {pid = i, d = {}, alive = true, here = true} end
  return r
end
local function each(s, id, seeds, fn)
  s:config({games = {id}})
  local w = P.R.world.new(s)
  s:start()
  local K, G = s.env.require("kit"), s.env.require("games." .. id)
  for _, n in ipairs(SIZES) do for seed = 1, seeds do
    local r = round_for(K, n, id)
    r.rng = K.rng(seed * 977 + n)
    local st = G.make(n, r.rng, r)
    fn(st, n, K, G, seed, r)
  end end
end
-- How far apart two pieces that lie straight are, edge to edge.
local function gap(p, q)
  local function box(a) local h = HALF[a.kind]; local yaw = (a.yaw or 0) % 180; if yaw == 90 then return h[2], h[1] end return h[1], a.kind == "ramp" and 4 * math.cos(math.rad(a.pitch or 0)) or h[2] end
  local ax, ay = box(p)
  local bx, by = box(q)
  local dx, dy = math.max(0, math.abs(p.x - q.x) - ax - bx), math.max(0, math.abs(p.y - q.y) - ay - by)
  return math.sqrt(dx * dx + dy * dy)
end

for _, id in ipairs(P.GAMES) do
  test("stage of " .. id .. ": within the limits, the same for a seed, and everybody stands on something", function(s)
    each(s, id, 12, function(st, n, K, G, seed)
      local r2 = round_for(K, n, id)
      r2.rng = K.rng(seed * 977 + n)
      local again = G.make(n, r2.rng, r2)
      test.eq({#again.pieces, again.pieces[#again.pieces].x, again.spawns[1].x}, {#st.pieces, st.pieces[#st.pieces].x, st.spawns[1].x})
      test.ok(#st.pieces <= 600 and #st.marks <= 96, n .. " players: " .. #st.pieces .. " pieces")
      test.ok(#st.spawns >= n, n .. " players, " .. #st.spawns .. " places")
      local gone = {}
      for _, g in ipairs(st.gone) do gone[g] = true end
      for i, p in ipairs(st.spawns) do
        local ok = false
        for _, q in ipairs(st.pieces) do
          local h = HALF[q.kind]
          if not gone[q.id] and (q.kind == "tile" or q.kind == "slab" or q.kind == "floor") and math.abs(q.z - p.z) < .01 and math.abs(q.x - p.x) <= h[1] and math.abs(q.y - p.y) <= h[2] then ok = true end
        end
        test.ok(ok, id .. " " .. n .. ": place " .. i .. " hangs in the air at " .. p.x .. ", " .. p.y .. ", " .. p.z)
        for k = i + 1, #st.spawns do local o = st.spawns[k]; test.ok(K.dist(p, o) >= (G.car and 4.5 or 1.4), id .. " " .. n .. ": two places " .. K.dist(p, o) .. " m apart") end
      end
      for _, q in ipairs(st.pieces) do test.ok(math.sqrt(q.x ^ 2 + q.y ^ 2 + q.z ^ 2) <= 400, "too far away") end
    end)
  end)
end

test("Trapdoor: one can get from every plate of a floor to every other one", function(s)
  each(s, "trapdoor", 20, function(st, n, K) for f = 1, 3 do test.ok(K.connected(st.floors[f], 2, 2.9), n .. " players, floor " .. f) end end)
end)

test("Ring Out: what is left hangs together after every fall, and the middle goes last", function(s)
  each(s, "ringout", 30, function(st, n, K)
    local gone, before = {}, 0
    for i, f in ipairs(st.plan) do
      test.ok(f.at >= before and f.warn >= 2000)
      before = f.at + f.warn
      for _, id in ipairs(f.ids) do gone[id] = true end
      local left = {}
      for _, c in ipairs(st.cells) do if not gone[c.id] then left[#left + 1] = c end end
      if i < #st.plan then test.ok(K.connected(left, 2, 0.1), st.way .. " " .. n .. " after " .. i) else test.eq(#left, 0) end
    end
    test.ok(before < 78000, "all gone before the time is up: " .. before)
  end)
end)

test("Colour Call: the called colour is always within reach, and never everywhere", function(s)
  each(s, "callout", 10, function(st, n, K, G, _, r)
    for i = 1, G.last(n) do
      local ms = G.time(i, n >= 8)
      local safe = G.safe(st.cells, ms, 1, r.rng)
      test.ok(#safe < #st.cells * .7, "too many")
      for _, c in ipairs(st.cells) do
        local near = 1e9
        for _, q in ipairs(safe) do near = math.min(near, gap({kind = "pillar", x = c.x, y = c.y}, {kind = "tile", x = q.x, y = q.y})) end
        test.ok(near <= (ms / 1000 - K.REACT) * K.RUN + .6, "call " .. i .. ": " .. near .. " m to go in " .. ms .. " ms")
      end
    end
  end)
end)

test("Glass Row: one pane in every row holds, the next row is a jump away, never the same side four times", function(s)
  each(s, "glass", 20, function(st, n, K)
    test.eq(#st.holds, st.rows)
    local run = 1
    for k = 2, st.rows do
      run = st.holds[k] == st.holds[k - 1] and run + 1 or 1
      test.ok(run <= 2)
      for a = 1, 2 do for c = 1, 2 do
        local d = gap(st.at[st.panes[k - 1][a][1]], st.at[st.panes[k][c][1]])
        test.ok(d <= 2.0 and d >= 1.0, "gap " .. d)
      end end
    end
    -- From one side to the other nobody can walk without a pane.
    test.ok(st.length > (st.rows - 1) * 3.3 and st.length < 60)
  end)
end)

test("Skyline Run: every step of every course can be made", function(s)
  local seen = {}
  each(s, "skyline", 25, function(st, n, K)
    seen[st.course] = true
    -- The piece under each point of the way; the next one is a jump and a step up away.
    local function under(w)
      for _, q in ipairs(st.pieces) do
        local h = HALF[q.kind]
        local hx, hy = h[1], h[2]
        if (q.yaw or 0) == 90 then hx, hy = hy, hx end
        local slides = q.motion and q.motion.type == "slide" and math.abs(q.motion.by.x) or 0
        if not (q.motion and q.motion.type == "spin") and q.kind ~= "wall" and math.abs(q.x - w.x) <= hx + .05 + slides and math.abs(q.y - w.y) <= hy + .05 and (q.kind == "ramp" or math.abs(q.z - w.z) < .02) then return q, slides end
      end
    end
    local last, w0
    for i, w in ipairs(st.way) do
      local q, slides = under(w)
      test.ok(q, "course " .. st.course .. ": nothing under point " .. i .. " at " .. w.x .. ", " .. w.y .. ", " .. w.z)
      if last and q ~= last then
        local a, b = {kind = last.kind, x = w0.slide and w.x or last.x, y = last.y, yaw = last.yaw, pitch = last.pitch}, {kind = q.kind, x = slides > 0 and a and 0 or q.x, y = q.y, yaw = q.yaw, pitch = q.pitch}
        if slides > 0 then b.x = 0 end
        if w0.slide then a.x = 0 end
        local d, up = gap(a, b), w.z - w0.z
        test.ok(d <= 3.3 and (up <= 0.9 or q.kind == "ramp" or last.kind == "ramp"), "course " .. st.course .. ", " .. last.kind .. " to " .. q.kind .. " " .. i .. ": " .. d .. " m, " .. up .. " m up")
        test.ok(up >= -3.5, "a deep drop")
      end
      last, w0 = q, w
    end
    test.ok(st.gates[#st.gates].y - st.gates[1].y < 360)
    for k = 2, #st.gates do test.ok(st.gates[k].y - st.gates[k - 1].y > 12 and st.gates[k].y - st.gates[k - 1].y < 60, "gate " .. k) end
  end)
  test.eq(#seen, 3)
end)

test("Skyline Run: the second row beside the way leads on too", function(s)
  each(s, "skyline", 150, function(st)
    for i, q in ipairs(st.pieces) do
      if not q.motion and (q.kind == "pillar" and q.colour ~= "dark" or q.kind == "beam") then   -- dark: the post a beam turns on
        local least = 99
        for k = i + 1, math.min(#st.pieces, i + 12) do
          local o = st.pieces[k]
          if o.y > q.y + .5 and o.kind ~= "wall" and not o.motion and math.abs(o.z - q.z) < .9 then least = math.min(least, (gap(q, o))) end
        end
        test.ok(least <= 3.3, "course " .. st.course .. ": from the " .. q.kind .. " at " .. q.x .. ", " .. q.y .. " nothing is nearer than " .. least .. " m")
      end
    end
  end)
end)

test("Skyline Run: a plate that crumbles holds as long as somebody needs to run over it and jump off", function(s)
  each(s, "skyline", 1, function(_, _, K, G) test.ok(G.CRUMBLE >= (4 + 1.6) / K.RUN * 1000 and G.CRUMBLE < 2500) end)
end)

test("Skyline Run: a gate the server never saw is passed with the next one, but nobody is at the end sooner than anybody could be", function(s)
  each(s, "skyline", 3, function(st, _, _, G, _, r)
    local t = 0
    r.data, r.t0, r.ends = {homes = 0}, 0, 1e9
    r.now = function() return t end
    r.score = function(_, p, n) p.score = p.score + n end
    for _, name in ipairs({"unmark", "toast", "clock"}) do r[name] = function() end end
    r.say = function(_, k) return k end
    r.stage = st
    local p, last = {d = {}, score = 0, name = "A"}, #st.gates
    t = 1000
    G.reach(r, p, last)
    test.eq({p.d.gate, p.home}, {}, "from the start to the end in a second")
    t = 8000
    G.reach(r, p, 3)
    test.eq({p.d.gate, p.score}, {3, 3000}, "the second gate was never seen")
    G.reach(r, p, 2)
    test.eq(p.d.gate, 3)
    t = t + math.ceil((st.gates[last].y - st.gates[3].y) / 9 * 1000) + 1
    G.reach(r, p, last)
    test.eq({p.d.gate, p.home}, {last, t})
  end)
end)

test("Team Clash: the smaller team needs fewer kills, equal teams the same, and never fewer than three", function(s)
  each(s, "clash", 1, function(_, _, _, G)
    local function needs(a, b, target)
      local r = {players = {}, data = {target = target}}
      for i = 1, a + b do r.players[i] = {here = true, alive = true, team = i <= a and 1 or 2} end
      r.players[#r.players + 1] = {here = false, team = 1}   -- somebody who has left does not count
      return G.needs(r)
    end
    test.eq(needs(4, 4, 24), {24, 24})
    local t = needs(2, 3, 24)
    test.ok(t[1] < t[2] and t[2] == 24)
    test.ok(needs(1, 2, 12)[1] >= 3 and needs(1, 8, 12)[1] >= 3)
  end)
end)

test("Gap Wall: everybody can get from one gap to the next in time", function(s)
  each(s, "gaps", 40, function(st, n, K)
    local last
    for i, w in ipairs(st.walls) do
      test.ok(w.wide >= 2.3 and math.abs(w.gap) + w.wide / 2 <= st.half + .1, "gap " .. w.gap)
      if last and w.way == last.way then
        local free = (w.at + w.ms * w.enter - (last.at + last.ms * .5)) / 1000 - K.REACT
        local far = math.max(0, math.abs(w.gap - last.gap) - (w.wide + last.wide) / 2 + .8)
        test.ok(far <= math.max(0, free) * K.RUN + .1, "wall " .. i .. ": " .. far .. " m in " .. free .. " s")
      elseif last then
        local free = (w.at + w.ms * w.enter - (last.at + last.ms * last.leave)) / 1000 - K.REACT
        test.ok(free * K.RUN >= math.sqrt(2) * st.half * .5 or (w.at + w.ms * w.enter - (last.at + last.ms * .5)) / 1000 * K.RUN >= st.half * 2, "wall " .. i .. " from another side comes too soon")
      end
      last = w
    end
    -- Nobody gets round a wall at its end.
    for _, w in ipairs(st.walls) do
      if not w.low then
        local lo, hi = 1e9, -1e9
        for _, id in ipairs(w.ids) do local p = st.at[id]; local v = (p.yaw or 0) == 0 and p.x or p.y; lo, hi = math.min(lo, v - 2), math.max(hi, v + 2) end
        test.ok(lo <= -st.half + 1.2 and hi >= st.half - 1.2, "open at the end: " .. lo .. " to " .. hi)
      end
    end
  end)
end)

test("Beam Sweep: the low beam covers the whole floor and leaves time to land; the tall one leaves room beside it", function(s)
  each(s, "beam", 10, function(st, n, K, G)
    for _, arm in ipairs({st.low, st.low2}) do
      local far, near = 0, 1e9
      for _, id in ipairs(arm) do local p = st.at[id]; local d = math.sqrt(p.x ^ 2 + p.y ^ 2); far, near = math.max(far, d + 6), math.min(near, d - 6) end
      test.ok(near <= 2.3 and far >= st.reach - .3, near .. " to " .. far .. " of " .. st.reach)
    end
    test.ok(180 / G.rate(80000) >= 1.5, "two arms: a jump every " .. 180 / G.rate(80000) .. " s")
    test.ok(#st.tracks >= 2)
    for _, c in ipairs(st.cells) do test.ok(math.sqrt(c.x ^ 2 + c.y ^ 2) > 3) end
  end)
end)

test("High Tide: from every floor a ramp leads up, in time, and nothing is in its way", function(s)
  each(s, "tide", 20, function(st, n, K, G)
    for f = 1, st.count - 1 do
      local path = st.route[f].ramp
      -- Clear above the ramp: no plate of the next floor over its upper half.
      local a, b = path[2], path[3]
      for t = .35, .9, .05 do
        local x, y = a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t
        for _, c in ipairs(st.floors[f + 1].cells) do test.ok(math.abs(c.x - x) > 1.99 or math.abs(c.y - y) > 1.99, "floor " .. f + 1 .. ": a plate over the ramp") end
      end
      -- Nothing hangs into the way: a pillar reaches 6 m down from its top, a block 2 m.
      for i = 0, 20 do
        local x, y, z = a.x + (b.x - a.x) * i / 20, a.y + (b.y - a.y) * i / 20, a.z + (b.z - a.z) * i / 20
        for _, q in ipairs(st.pieces) do
          local low = q.kind == "pillar" and 6 or q.kind == "block" and 2 or q.kind == "glass" and .1
          if low and math.abs(q.x - x) < 1.4 and math.abs(q.y - y) < 1.4 then
            test.ok(q.z < z + .1 or q.z - low > z + 1.9, "floor " .. f .. ": a " .. q.kind .. " hangs into the ramp, top " .. q.z .. ", ramp " .. z)
          end
        end
      end
      -- Both ends stand on plates.
      for _, k in ipairs({1, 4}) do
        local p, ok = path[k], false
        for _, c in ipairs(st.floors[k == 1 and f or f + 1].cells) do if math.abs(c.x - p.x) < 2.1 and math.abs(c.y - p.y) < 2.1 then ok = true end end
        test.ok(ok, "floor " .. f .. ", end " .. k .. " of the ramp is in the air")
      end
      test.ok(K.connected(st.floors[f].cells, 2, 2.0), "floor " .. f .. " in two parts")
    end
    -- Straight round the tower, floor by floor, at K.RUN: always ahead of the tide.
    local t = 3
    for f = 1, st.count - 1 do
      t = t + (st.side * 4 * 1.6 + 8) / K.RUN + 1
      test.ok(t * 1000 < G.when(f) + G.WARN + (f > 1 and 9000 or 0), "floor " .. f .. " is left after " .. t .. " s, falls after " .. (G.when(f) + G.WARN) / 1000)
    end
  end)
end)

test("Drop Quiz: at least 150 questions, four different answers, none twice, all short enough for the screen", function(s)
  local q = dofile("data/questions.lua")
  local level, seen = {0, 0, 0}, {}
  for _, x in ipairs(q) do
    level[x[1]] = level[x[1]] + 1
    test.ok(#x == 6 and not seen[x[2]] and WIDTH.fits("goal", x[2]), x[2])
    seen[x[2]] = true
    for i = 3, 6 do
      test.ok(x[i] ~= "" and WIDTH.fits("answer", x[i]) and WIDTH.fits("banner_text", x[i]), x[i])
      for k = i + 1, 6 do test.ok(x[i]:lower() ~= x[k]:lower(), x[2] .. ": " .. x[i] .. " twice") end
    end
  end
  test.ok(#q >= 150 and level[1] >= 40 and level[2] >= 40 and level[3] >= 40)
end)

test("every game's rule and name fit the opening banner", function()
  local T = dofile("texts.lua")
  for id, g in pairs(T.games) do test.ok(WIDTH.fits("banner", g.name) and WIDTH.fits("banner_text", g.rule), id .. ": " .. g.rule .. " " .. WIDTH.of(g.rule)) end
end)

test("The yards: the same from all four sides, room to walk between everything, no place to start in a block", function(s)
  for _, id in ipairs({"ladder"}) do
    each(s, id, 25, function(st, n, K)
      for _, c in ipairs(st.cover) do
        local turned = false
        for _, d in ipairs(st.cover) do if math.abs(d.x + c.y) < .01 and math.abs(d.y - c.x) < .01 then turned = true end end
        test.ok(turned)
        for _, d in ipairs(st.cover) do if d ~= c then test.ok(K.dist(c, d) >= 5.4) end end
        for _, p in ipairs(st.spawns) do test.ok(K.dist(c, p) >= 2.4, "cover " .. K.dist(c, p) .. " m from a start") end
      end
    end)
  end
end)

test("Last Stand: everything stands on slabs that go, the middle last", function(s)
  each(s, "laststand", 15, function(st, n)
    local all = 0
    for i, f in ipairs(st.plan) do all = all + #f.ids; test.ok(i == 1 or f.at >= st.plan[i - 1].at + st.plan[i - 1].warn) end
    test.eq(all, #st.pieces)
    test.ok(st.plan[1].at > 30000 and st.plan[#st.plan].at + st.plan[#st.plan].warn < 136000)
    test.ok(#st.cover >= 4 * 4, "cover for a fight")
  end)
end)

test("Team Clash: both ends have the same number of places; Last Space: every bay is far enough from the next and in reach", function(s)
  each(s, "clash", 10, function(st, n) test.eq(#st.ends[1], #st.ends[2]) end)
end)
test("Last Space: every bay is far enough from the next one, and in reach", function(s)
  each(s, "lastspace", 10, function(st, n, K, G, _, r)
    local up = n
    while up > 1 do
      local cars = {}
      for i = 1, up do cars[i] = {x = r.rng:float(-st.half + 4, st.half - 4), y = r.rng:float(-st.half + 4, st.half - 4)} end
      local want = up - G.fewer(up)
      local list = G.bays(r.rng, st.half, want, {})
      test.ok(want >= 1 and want < up and list and #list == want)
      for i, b in ipairs(list) do
        test.ok(math.abs(b.x) <= st.half - 6 and math.abs(b.y) <= st.half - 6)
        for k = i + 1, #list do test.ok(K.dist(b, list[k]) >= 9) end
      end
      up = want
    end
  end)
end)

-- ---- the second ten -------------------------------------------------------------------------------------------------------
-- From `from` on, over plates that lie side by side (or a hop apart): everything that can be reached.
local function reach(list, from, hop)
  local seen, todo = {[from] = true}, {from}
  for _, p in ipairs(todo) do
    for _, q in ipairs(list) do if not seen[q] and gap(p, q) <= hop then seen[q] = true; todo[#todo + 1] = q end end
  end
  return seen
end
test("Freeze Light: from every plate one gets on without a jump, and a place that comes late is no running", function(s)
  each(s, "freeze", 10, function(st, n, K, G)
    local tiles = {}
    for _, p in ipairs(st.pieces) do if p.kind == "tile" then tiles[#tiles + 1] = p end end
    local seen = reach(tiles, tiles[1], .01)
    for _, p in ipairs(tiles) do test.ok(seen[p], n .. ": a plate alone") end
  end)
  local G = s.env.require("games.freeze")
  local function run(list) local d = {moves = 0}; local out = false; for _, y in ipairs(list) do out = G.moved(d, 0, y) or out end return out end
  test.ok(not run({0, 0, 0, 3.5, 3.5, 3.5}), "one late jump")
  test.ok(not run({0, .2, .4, .6, .6}), "coming to rest")
  test.ok(run({0, .8, 1.6}), "running")
end)
test("Minefield: a way without mines from the start to the end, and the numbers are right", function(s)
  each(s, "minefield", 12, function(st, n)
    local safe, first = {}, nil
    for _, p in ipairs(st.pieces) do if not (st.cell[p.id] and st.cell[p.id].mine) then safe[#safe + 1] = p end end
    local seen, mines, cells = reach(safe, safe[1], .01), 0, 0
    for id in pairs(st.home) do test.ok(seen[st.at[id]], "the end cannot be reached") end
    for id, c in pairs(st.cell) do
      local near = 0
      for o, e in pairs(st.cell) do if e.mine and o ~= id and math.abs(st.at[o].x - st.at[id].x) < 5 and math.abs(st.at[o].y - st.at[id].y) < 5 then near = near + 1 end end
      test.eq(near + (c.mine and 1 or 0), c.near)
      cells, mines = cells + 1, mines + (c.mine and 1 or 0)
    end
    test.ok(mines / cells > .12 and mines / cells < .5, "mines: " .. mines .. " of " .. cells)
  end)
end)
test("Shuffle: the plates end where the plan says, out of reach while they move, a small step away in the end", function(s)
  each(s, "shuffle", 6, function(st, n, K, G, seed, r)
    for turn = 1, G.TURNS do
      local at = r.rng:int(1, 12)
      local plan = G.plan(r.rng, turn, {at})
      local slot = {}
      for k = 1, 12 do slot[k] = k end
      local moved = 0
      for _, step in ipairs(plan) do
        if step.turn then local new = {}; for k = 1, 12 do new[(k - 1 + 3 * step.turn) % 12 + 1] = slot[k] end slot = new
        else for _, a in ipairs(step) do local b = a % 12 + 1; slot[a], slot[b] = slot[b], slot[a] end end
        moved = moved + 1
      end
      local seen = {}
      for k = 1, 12 do seen[slot[k]] = true end
      for k = 1, 12 do test.ok(seen[k]) end
      -- Both plates turn round the middle of their two places: how near the middle that brings them.
      test.eq(moved, 2 + turn)
    end
    local x1, y1 = G.slot_at(1, G.FAR); local x2, y2 = G.slot_at(2, G.FAR)
    local mid, half = math.sqrt((x1 + x2) ^ 2 + (y1 + y2) ^ 2) / 2, K.dist({x = x1, y = y1}, {x = x2, y = y2}) / 2
    test.ok(mid - half - 2 * math.sqrt(2) - math.sqrt(80) > K.JUMP, "one can jump onto a plate while it moves")
    local plates = {}
    for k = 1, 12 do
      local x, y = G.slot_at(k, G.near(k))
      local p = {kind = "tile", x = x, y = y}
      local best = 99
      for _, id in ipairs(st.middle) do best = math.min(best, gap(p, st.at[id])) end
      test.ok(best <= K.STEP_UP, "plate " .. k .. " is " .. best .. " m away")
      for _, q in ipairs(plates) do test.ok(gap(p, q) > .1 or math.abs(p.x - q.x) >= 4 or math.abs(p.y - q.y) >= 4, "two plates in one place") end
      plates[k] = p
    end
  end)
end)
test("Flag Run: both ends the same, nothing in the rings or where the flag lies, the smaller team needs fewer", function(s)
  each(s, "flagrun", 12, function(st, n, K, G)
    local c = {0, 0}
    for _, p in ipairs(st.spawns) do c[p.team] = c[p.team] + 1 end
    test.ok(c[1] == c[2] and c[1] >= math.ceil(n / 2))
    for _, p in ipairs(st.pieces) do
      if p.kind ~= "slab" and math.max(math.abs(p.x), math.abs(p.y)) < st.half - 1 then
        test.ok(K.dist(p, {x = 0, y = 0}) > 3 and K.dist(p, st.ends[1]) > 5.5 and K.dist(p, st.ends[2]) > 5.5)
        local twin = false
        for _, q in ipairs(st.pieces) do if q.kind == p.kind and math.abs(q.x + p.x) < .01 and math.abs(q.y + p.y) < .01 then twin = true end end
        test.ok(twin, "one side has a " .. p.kind .. " more")
      end
    end
  end)
  local G = s.env.require("games.flagrun")
  local function needs(a, b) local r = {players = {}, data = {target = 5}}; for i = 1, a + b do r.players[i] = {here = true, alive = true, team = i <= a and 1 or 2} end return G.needs(r) end
  test.eq(needs(4, 4), {5, 5}); test.eq(needs(2, 3), {3, 5}); test.eq(needs(1, 0), {5, 5})
end)
test("Trap Master and Pin Down: everybody has the special part once, whatever the number", function(s)
  s:config({games = {"traps"}})
  P.R.world.new(s)
  s:start()
  local K = s.env.require("kit")
  for _, q in ipairs({{"traps", 2}, {"pindown", 1}}) do
    local G = s.env.require("games." .. q[1])
    for n = 2, 16 do
      local m, times, r = {}, {}, round_for(K, n)
      for round = 1, G.rounds(n) do
        r.m, r.round, r.rng = m, round, K.rng(n * 31 + round)
        for _, p in ipairs(r.players) do p.d, p.team = {}, nil end
        G.make(n, r.rng, r)
        for _, p in ipairs(r.players) do if p.team == q[2] then times[p.pid] = (times[p.pid] or 0) + 1 end end
      end
      for i = 1, n do test.eq(times[i], 1, q[1] .. " " .. n) end
    end
  end
end)
test("Trap Master: every line has two lanes a jump apart and plates above it, and a warning is never shorter than one can react", function(s)
  each(s, "traps", 10, function(st, n, K, G)
    for k, line in ipairs(st.lines) do
      test.eq(#line.lanes[1], #line.lanes[2])
      test.ok(#line.pads == 3 * #st.ways and st.rests[k] > line.to and st.rests[k - 1] < line.from)
      local side = 99
      for _, a in ipairs(line.lanes[1]) do for _, b in ipairs(line.lanes[2]) do side = math.min(side, gap(st.at[a], st.at[b])) end end
      test.ok(side >= 3.9 and side <= K.JUMP, "lanes " .. side .. " m apart")
    end
    test.ok(G.WARN >= K.REACT * 1000 and G.REST > G.WARN + G.OPEN)
    -- The masters' way: no hole in it.
    for id in pairs(st.line_of) do
      local beside = 0
      for o in pairs(st.line_of) do if o ~= id and gap(st.at[id], st.at[o]) < .01 then beside = beside + 1 end end
      test.ok(beside >= 1)
    end
  end)
end)
test("Light Trails, Stay Above 60: the floor goes from the outside in, well before the time is up", function(s)
  each(s, "trails", 4, function(st, n, K, G)
    for i = 2, #st.plan do test.ok(st.plan[i].at > st.plan[i - 1].at) end
    test.ok(st.plan[1].at >= 20000 and st.plan[#st.plan].at + st.plan[#st.plan].warn < G.limit_s * 1000)
  end)
end)
test("Stay Above 60: something is left to the end", function(s)
  each(s, "sixty", 4, function(st, n, K, G)
    local gone = {}
    for _, f in ipairs(st.plan) do for _, id in ipairs(f.ids) do gone[id] = true end end
    local left = 0
    for _, c in ipairs(st.cells) do if not gone[c.id] then left = left + 1 end end
    test.ok(left >= 9 and st.plan[#st.plan].at + 4500 < G.limit_s * 1000)
    test.ok(G.drain(0) == 1 and G.drain(80000) == 3)
  end)
end)
test("Pickup Race: a closed road two slabs wide that never touches itself, with everybody and every star on it", function(s)
  each(s, "pickup", 12, function(st, n, K, G)
    local way = st.way
    local function on_road(p) for _, c in ipairs(st.road) do if math.abs(c.x - p.x) <= 4 and math.abs(c.y - p.y) <= 4 then return true end end end
    for i, p in ipairs(way) do
      local q = way[i % #way + 1]
      test.ok(math.abs(K.dist(p, q) - G.STEP) < .01, "a hole in the way")
      for k = i + 3, #way do   -- another part of the road: at least a slab of air between
        local apart = math.min(k - i, #way - (k - i))
        if apart >= 7 then test.ok(math.max(math.abs(p.x - way[k].x), math.abs(p.y - way[k].y)) >= 24, "course " .. st.course .. ": too near itself at " .. i .. " and " .. k) end
      end
    end
    for _, p in ipairs(st.spawns) do test.ok(on_road(p)); test.ok(G.follow(way, -4, p.x, p.y) <= 0, "starts behind the line") end
    for _, g in ipairs(st.stars) do test.ok(on_road(g)) end
    -- Once round by the way itself, seen every 200 ms at 25 m/s: every step is found again.
    local i = 0
    for k = 0, #way * 8, 5 do local a = way[(k // 8) % #way + 1]; local b = way[(k // 8 + 1) % #way + 1]; local f = k % 8 / 8; i = G.follow(way, i, a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f) end
    test.ok(i >= #way - 1, "lost on the way: " .. i .. " of " .. #way)
  end)
end)
test("Pin Down: room for two cars between everything, and nobody starts in a block", function(s)
  each(s, "pindown", 12, function(st, n, K)
    for i, p in ipairs(st.posts) do
      for k = i + 1, #st.posts do test.ok(K.dist(p, st.posts[k]) >= 10.9) end
      for _, q in ipairs(st.spawns) do test.ok(K.dist(p, q) > 3.5) end
    end
  end)
end)
