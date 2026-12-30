-- Do AI players play like somebody who knows the game? What once looked stupid, in numbers, in a world where cars drive, crash and slide
-- and shots miss as in the engine (test/closer.lua). Each of these was true of the heads before the ones there are now. How good they are
-- against an expert, in full: test/levels.lua.
local L = dofile("test/level.lua")
local env = type(os) == "table" and os.getenv or function() end
local only, show = env("ONLY"), env("NUMBERS")
local function wanted(id) return not only or ("," .. only .. ","):find("," .. id .. ",", 1, true) end
-- `n` matches of `id`; look(p, S, dt, g) sees every player who is in, about ten times a second.
local function watch(what, id, n, kinds, look, judge)
  if not wanted(id) then return end
  local S = {}
  for k = 1, n do test(what .. " " .. k, function(s)
    local list, last = {}, nil
    for i, v in ipairs(kinds) do list[(i + k) % #kinds + 1] = {skill = v} end
    if L.TEAMS[id] then for i, q in ipairs(list) do q.side = i % 2 + 1 end end
    local m = L.match(s, {id = id, seed = 300 + k, players = list, rounds = 1, each = function(g)
      if g.m.phase ~= "play" then last = nil; return end
      local dt = last and (s.now_ms - last) / 1000 or 0
      last = s.now_ms
      for _, p in ipairs(g.m.r.players) do if p.alive and p.here and p.x and not p.down then look(p, S, dt, g) end end
    end}).m
    for _, e in ipairs(m.results) do S.places = (S.places or 0) + 1 end
    if k == n then
      if show then local l = {}; for q, v in pairs(S) do if type(v) == "number" then l[#l + 1] = ("%s %.1f"):format(q, v) end end; table.sort(l); print(id, table.concat(l, "  ")) end
      judge(S, m)
    end
  end) end
end
local function add(S, k, v) S[k] = (S[k] or 0) + v end
local function near(p, half) return math.max(math.abs(p.x), math.abs(p.y)) > half - 1.5 end
local GOOD = {.9, .9, .9, .8, .8, .9}

watch("Scrapyard: nobody crawls about or sticks to the edge, and cars are wrecked", "derby", 3, GOOD, function(p, S, dt, g)
  add(S, "all", dt); add(S, "way", dt * (p.speed or 0))
  if (p.speed or 0) < 4 and g.m.r:t() > 3000 then add(S, "slow", dt) end
  if near(p, g.m.r.stage.half) then add(S, "edge", dt) end
end, function(S, m)
  test.ok(S.way / S.all > 11, "on average only " .. S.way / S.all .. " m/s")
  test.ok((S.slow or 0) / S.all < .16, "slow for " .. (S.slow or 0) / S.all)
  test.ok((S.edge or 0) / S.all < .04, "at the edge for " .. (S.edge or 0) / S.all)
end)
watch("Stay Above 60: good ones do not lose their time on the big floor", "sixty", 3, GOOD, function(p, S, dt, g)
  local t = g.m.r:t()
  if t > 8000 and t < 30000 then add(S, "all", dt); if p.speed < 60 / 3.6 then add(S, "slow", dt) end end
end, function(S) test.ok((S.slow or 0) / S.all < .05, "slow for " .. (S.slow or 0) / S.all) end)
watch("Boost Race: round the corners, not over them or into them", "pickup", 2, {.9, .9, .8, .9}, function(p, S, dt, g)
  if p.home or g.m.r:t() < 3000 then return end
  add(S, "all", dt)
  if p.speed < 2 then add(S, "still", dt) end
  if p.z < -1 and not p.falling_now and not (p.d.thrown and g.s.now_ms - p.d.thrown < 3000) then add(S, "falls", 1) end   -- not when somebody threw it off
  p.falling_now = p.z < -1
  S.best = math.max(S.best or 0, p.score / g.m.r:t() * 1000)
end, function(S)
  test.ok((S.still or 0) / S.all < .08, "standing for " .. (S.still or 0) / S.all)
  test.ok((S.falls or 0) <= 4, (S.falls or 0) .. " falls")
  test.ok(S.all / 8 < 75, "a race takes " .. S.all / 8 .. " s")
end)
watch("Swap: they come home with what they have", "swap", 2, GOOD, function(p, S, dt, g)
  add(S, "all", dt)
  if p.z < -1 and not p.falling_now and not (p.d.thrown and g.s.now_ms - p.d.thrown < 3000) then add(S, "falls", 1) end   -- not when somebody threw it off
  p.falling_now = p.z < -1
end, function(S, m)
  local sum = 0
  for _, e in ipairs(m.results) do sum = sum + e.score end
  if show then print("points", sum) end
  test.ok((S.falls or 0) / S.all * 60 < .8, "falls a minute " .. (S.falls or 0) / S.all * 60)
end)
for _, id in ipairs({"laststand", "ladder", "clash"}) do
  local kinds = id == "clash" and {.9, .9, .8, .8, .9, .9, .8, .8} or GOOD
  watch(id .. ": they move, use their weapon and know nobody they have not seen", id, 2, kinds, function(p, S, dt, g)
    if not p.armed then return end
    add(S, "all", dt)
    if (p.vx or 0) ^ 2 + (p.vy or 0) ^ 2 < .5 then add(S, "still", dt) end
    if p.head.last.shoot then add(S, "shoots", dt) end
    -- What a head thinks to know of one who is behind a wall is old.
    local v = g.m.r.view
    for o, k in pairs(p.head.know or {}) do if o.alive and o.x and g.s.now_ms - k.t < 100 and v:between(p, o) then add(S, "looked", 1) end end
    for o, k in pairs(p.head.know or {}) do if o.alive and g.s.now_ms - k.t > 1500 and v:between(p, o) and math.abs(k.x - o.x) + math.abs(k.y - o.y) < .01 and (o.vx or 0) ^ 2 + (o.vy or 0) ^ 2 > 4 then S.through = true end end
  end, function(S)
    test.ok((S.still or 0) / S.all < .3, "standing for " .. (S.still or 0) / S.all)
    test.ok((S.shoots or 0) / S.all > .2, "shooting for " .. (S.shoots or 0) / S.all)
    test.ok(not S.through, "somebody knows where one behind a wall is")
  end)
end

-- Good ones win against bad ones, bad ones against somebody who only drives or runs at the next thing; and an expert has a match.
local LEAST = {laststand = .3, clash = 0, ladder = .25, lastspace = .2, derby = .35, carfloor = .3, trails = .15, sixty = .08, swap = .25, pickup = .08}   -- six matches are few: far below what test/levels.lua finds
-- 180 matches: more than the server lets one test file think, so only with plain Lua.
for id, least in pairs(type(os) == "table" and os.getenv and LEAST or {}) do if wanted(id) then
  for _, row in ipairs({{"good before bad", {skill = .9}, {skill = .2}, .62}, {"bad before naive", {skill = .2}, {skill = .2, ref = "naive"}, .5}, {"good against an expert", {skill = .9}, {skill = .95, ref = "expert"}, least}}) do
    local sum, n = 0, 6
    for k = 1, n do test(id .. ": " .. row[1] .. " " .. k, function(s)
      sum = sum + L.ahead(L.match(s, {id = id, seed = 700 + k, players = L.duel(id, row[2], row[3], k)}).m, L.x, L.y)
      if k == n then
        if show then print(id, row[1], sum / n) end
        test.ok(sum / n >= row[4], ("only %.2f"):format(sum / n))
      end
    end) end
  end
end end
