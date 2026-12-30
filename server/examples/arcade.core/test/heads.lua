-- The heads of the AI players: they look at nothing a person could not see, nobody is hunted by all of them, they are in no step,
-- a game without a head of its own is played too, and thinking is cheap.
local X = dofile("test/mixed.lua")
local PLAY = dofile("test/play.lua")
local env = type(os) == "table" and os.getenv or function() end
local only, show = env("ONLY"), env("NUMBERS")
local function wanted(id) return not only or ("," .. only .. ","):find("," .. id .. ",", 1, true) end

if not only then
  test("the heads read nothing a game keeps to itself", function(s)
    X.R.world.new(s)
    s:start()
    for name, least in pairs({["heads.lua"] = 500, ["wheel.lua"] = 300}) do
    local f = io and io.open and (io.open(name) or io.open("server/examples/arcade.core/" .. name))
    if not f then return end   -- the server has no files for tests; plain Lua has
    local n = 0
    for line in f:lines() do
      n = n + 1
      line = line:gsub("%-%-.*", "")
      for _, word in ipairs({"%.data%f[%W]", "%.stage%f[%W]", "%.d%f[%W]", "%.todo%f[%W]", "%.rng%f[%W]", "%.seed%f[%W]", "%.score%f[%W]", "msix%.", "require%(\"games", "%.skill%s*=[^=]"}) do
        test.ok(not line:find(word), name .. ":" .. n .. ": " .. line)
      end
      for what in line:gmatch("%.def%.([%w_]+)") do test.ok(what == "board" or what == "top" or what == "id", name .. ":" .. n .. ": " .. line) end
    end
    f:close()
    test.ok(n > least)
    end
  end)
end

-- How long the AI players are after each one, and how many at once. The person must not have more of it than an AI player.
local HUNTS = {ladder = true, laststand = true, derby = true, ringout = true, hotcase = true}
for id in pairs(HUNTS) do
  if wanted(id) then
    test(id .. ": the person is not hunted more than the others, and not by everybody", function(s)
      local G = X.start(s, {id = id, people = {.5}, ai = {.5, .5, .5, .5, .5}, seed = 21, rounds = 3})
      local person, others, up, crowd, longest = 0, 0, 0, 0, 0
      G.play(function()
        local r = G.m.r
        if G.m.phase ~= "play" or not r.view then return end
        local e = G.m.by.s1
        if not e.alive then crowd = 0; return end
        local mine, all, living = 0, 0, 0
        for _, b in ipairs(r.view.brains) do
          if b.p.alive then
            living = living + 1
            if b.prey then all = all + 1; if b.prey == e then mine = mine + 1 end end
          end
        end
        person, others, up = person + mine, others + (all - mine) / math.max(1, living), up + 1
        crowd = mine >= 3 and crowd + 50 or 0
        longest = math.max(longest, crowd)
      end)
      if show then print(("%-10s after the person %.2f, after an AI player %.2f, three at once for at most %.1f s"):format(id, person / up, others / up, longest / 1000)) end
      test.ok(up > 100 and person / up < 1.6 * others / up + .35, ("%.2f after the person, %.2f after each other"):format(person / up, others / up))
      test.ok(longest <= 6000, "three after the person for " .. longest .. " ms")
    end)
  end
end

test("no two are in step: of a crowd told the same at the same moment, few set off together", function(s)
  local G = X.start(s, {id = "callout", people = {.5}, ai = {.5, .5, .5, .5, .5, .5, .5, .5, .5, .5, .5}, seed = 22})
  local at, n = {}, 0
  local call
  G.until_("play")
  for _ = 1, 160 do
    G.step()
    local v = G.m.r.view
    if v.banner and v.banner.colour and not call then call = s.now_ms; for _, q in ipairs(G.ais) do G.w.bots[q.session].order_was = G.w.bots[q.session].order and G.w.bots[q.session].order.go end end
    if call then
      for _, q in ipairs(G.ais) do
        local b = G.w.bots[q.session]
        if not at[q.pid] and b.order and b.order.go ~= b.order_was then at[q.pid] = s.now_ms - call; n = n + 1 end
      end
    end
  end
  test.ok(n >= 6, n .. " set off")
  local times, most = {}, 0
  for _, t in pairs(at) do test.ok(t >= 200, "after " .. t .. " ms: faster than anybody"); times[t] = (times[t] or 0) + 1; most = math.max(most, times[t]) end
  test.ok(most <= 5, most .. " in the same twentieth of a second")
end)

test("every game has a head made for it", function(s)
  X.R.world.new(s)
  s:start()
  s.env.require("match")
  for _, id in ipairs(PLAY.GAMES) do test.ok(s.env.require("ai").heads[id], id) end
end)

-- Without a head of its own: safe ground, marks, a push now and then. With one in the game's file: that one.
for _, id in ipairs(PLAY.GAMES) do
  if wanted(id) then
    test(id .. " with the plain head: to its end without a fault", function(s)
      local G = X.start(s, {id = id, people = {.5}, ai = {.3, .6, .9}, seed = 23, rounds = 1})
      s.env.require("ai").heads[id] = nil
      G.play()
      G.check()
      test.eq(#G.m.results, 4)
    end)
  end
end
test("a head in the game's own file is used; one with a mistake is noted once and the plain one goes on", function(s)
  local G = X.start(s, {id = "ringout", people = {.5}, ai = {.5, .5}, seed = 24, rounds = 1})
  local calls = 0
  G.def.ai = function(b) calls = calls + 1; if b.p.pid == -2 then error("oh") end; b:go(3, 3) end
  G.until_("play")
  for _ = 1, 60 do G.step() end
  test.ok(calls > 5)
  local go = G.w.bots[G.ais[1].session].order
  test.eq({go.go.x, go.go.y}, {3, 3})
  local errors = 0
  for _, l in ipairs(s.logs) do if l.level == "error" then errors = errors + 1 end end
  test.eq(errors, 1)
  G.play()
  test.eq(G.m.was_broken, nil)
end)

test("the head in docs/developers/ARCADE.md works as it stands there", function(s)
  local G = X.start(s, {id = "ringout", people = {.5}, ai = {.4, .8}, seed = 26, rounds = 1})
  local A = s.env.require("ai")
  G.def.ai = function(b)
    if A.save(b) then return end
    if not b:every("plan", 500) then return end
    b:go(b:rand(-1, 1), b:rand(-1, 1))
    A.scuffle(b)
  end
  G.play()
  G.check()
  for _, l in ipairs(s.logs) do test.ok(l.level ~= "error", l.message) end
end)

-- One call may take 3 ms on a server with other things to do. Counted in Lua instructions where there is a debug library: a real server
-- does about 60,000 of them in a millisecond (test/cost.lua prints both).
if type(debug) == "table" and debug.sethook then
  for _, id in ipairs(PLAY.GAMES) do
    if wanted(id) then
      test(id .. ": what thinking costs with as many AI players as it takes", function(s)
        local max = PLAY.MAX[id] or 12
        local list = {}
        for i = 1, max - 1 do list[i] = .3 + i % 6 * .1 end
        local G = X.start(s, {id = id, people = {.5}, ai = list, seed = 25, rounds = 1})
        local A = s.env.require("ai")
        local tick, most, sum, calls, slow = A.tick, 0, 0, 0, 0
        A.tick = function(m, r)
          local n, t = 0, os.clock()
          debug.sethook(function() n = n + 100 end, "", 100)
          tick(m, r)
          debug.sethook()
          t = os.clock() - t
          most, sum, calls, slow = math.max(most, n), sum + n, calls + 1, math.max(slow, t)
        end
        G.play()
        if show then print(("%-10s with %2d: dearest %6d instructions, %.1f ms; on average %5.0f"):format(id, max - 1, most, slow * 1000, sum / calls)) end
        test.ok(calls > 50 and most < 180000, "a tick of " .. most .. " instructions")
      end)
    end
  end
end
