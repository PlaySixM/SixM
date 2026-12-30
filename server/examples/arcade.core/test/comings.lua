-- Every game with one person and AI players up to as many as it takes, while people come, give up, lose their connection and come
-- back, and AI players give way, at any moment. Nobody may be left on an empty stage, and the match ends by itself.
local X = dofile("test/mixed.lua")
local PLAY = dofile("test/play.lua")
local env = type(os) == "table" and os.getenv or function() end
local only, more = env("ONLY"), tonumber(env("MORE") or 1)

local function run(s, id, robots, seed)
  local ai = {}
  for i = 1, robots do ai[i] = .15 + (i * 37 + seed * 13) % 80 / 100 end
  local G = X.start(s, {id = id, people = {.5}, ai = ai, seed = seed, ping = seed % 2 == 0 and 380 or nil})
  local m, max = G.m, G.def.max
  local x = seed * 7919 + 3
  local function rnd() x = x * 48271 % 2147483647; return (x - 1) / 2147483646 end
  local function some(keep) local l = {}; for _, p in ipairs(m.list) do if keep(p) then l[#l + 1] = p end end return l[1 + math.floor(rnd() * #l)] end
  local function count(keep) local n = 0; for _, p in ipairs(m.list) do if keep(p) then n = n + 1 end end return n end
  local function here(p) return p.here end
  local function person(p) return p.here and not p.ai end
  local function robot(p) return p.here and p.ai and not p.dropped and not p.place_for end
  local gone, low, did = {}, {}, {}
  local function act()
    local k = rnd()
    if k < .25 and count(robot) > 0 and count(person) < 4 then
      G.M.replace(m, some(robot).pid, G.person(.5)); did[#did + 1] = "replace"
    elseif k < .35 and count(here) < max then
      G.M.join(m, G.person(.5)); did[#did + 1] = "join"
    elseif k < .55 and count(person) > 1 then
      local p = some(person)
      G.w:exit(p.session)
      G.M.gone(m, p, k < .45 and "left" or "lost")
      if k >= .45 then gone[#gone + 1] = {p = p, at = s.now_ms + 500 + math.floor(rnd() * 25000)} end
      did[#did + 1] = "gone"
    elseif k < .62 and count(robot) > 1 then
      G.M.drop_ai(m, some(robot).pid); did[#did + 1] = "drop"
    elseif k < .75 then
      local p = some(here)
      if p then local e = {arena = G.arena, session = p.session}; s:emit("arena.fell", e, "sixm"); if rnd() < .5 then s:emit("arena.fell", e, "sixm") end end
    elseif k < .80 then
      local p, q = some(here), some(here)
      if p then s:emit("arena.died", {arena = G.arena, session = p.session, killer = q.session}, "sixm") end
    end
  end
  G.play(function()
    if rnd() < .03 then act() end
    for i = #gone, 1, -1 do   -- back with a new connection, the same person
      local g = gone[i]
      if s.now_ms >= g.at then
        table.remove(gone, i)
        if m.phase ~= "over" and not g.p.here then
          local q = G.person(.5)
          q.pid = g.p.pid
          G.M.join(m, q)
          test.ok(m.by[q.session] == g.p, "somebody else")
        end
      end
    end
    if m.phase == "over" then return end
    test.ok(count(person) > 0, "robots alone play on")
    test.ok(count(here) <= max + 4, "more than the game takes")
    for _, p in ipairs(m.list) do
      local b = G.w.bots[p.session]
      if p.ai and not p.here then test.ok(b == nil, "an AI player that gave way is still there") end
      -- In the round, but under it or in the air for seconds: stranded.
      if m.phase == "play" and p.here and p.alive and b and b.arena and b.fall and not b.spectating then
        low[p] = low[p] or s.now_ms
        test.ok(s.now_ms - low[p] < 6000, p.name .. " hangs under the stage, " .. table.concat(did, " "))
      else low[p] = nil end
      if m.phase == "play" and p.here and p.alive and not p.down and b and not b.arena then
        p.lost_since = p.lost_since or s.now_ms
        test.ok(s.now_ms - p.lost_since < 3000, p.name .. " is in the round and not in the arena, " .. table.concat(did, " "))
      else p.lost_since = nil end
    end
  end)
  G.check()
  test.ok(not m.was_broken, "it broke")
  test.ok(#m.results >= 1, "no result")
  for _, e in ipairs(m.results) do test.ok(e.place and (e.pid > 0) == not e.ai, "a row") end
end

for _, id in ipairs(PLAY.GAMES) do
  if not only or ("," .. only .. ","):find("," .. id .. ",", 1, true) then
    local max = PLAY.MAX[id] or 12
    for _, robots in ipairs({1, 2, 4, max - 1}) do for k = 1, more do
      test(id .. ": one person and " .. robots .. " AI players, coming and going " .. k, function(s) run(s, id, robots, robots * 100 + k) end)
    end end
  end
end
