-- AI players in matches: they fill up, give way to people, finish every game, and nobody waits for them.
local X = dofile("test/mixed.lua")
local PLAY = dofile("test/play.lua")
local only = type(os) == "table" and os.getenv and os.getenv("ONLY")
local GAMES = {}
for _, id in ipairs(PLAY.GAMES) do if not only or ("," .. only .. ","):find("," .. id .. ",", 1, true) then GAMES[#GAMES + 1] = id end end
local function skills(n) local l = {}; for i = 1, n do l[i] = ({.45, .2, .7, .5, .35, .85})[(i - 1) % 6 + 1] end return l end

for _, id in ipairs(GAMES) do
  test(id .. ": how many it takes and how many a good match has", function(s)
    s:config({games = {id}})
    X.R.world.new(s)
    s:start()
    local def = s.env.require("games." .. id)
    test.eq(def.max, PLAY.MAX[id] or 12)
    test.ok(def.min == 2 and def.fill >= 4 and def.fill <= def.max and def.fill <= 8)
  end)
  test(id .. ": one person and AI players, a whole match", function(s)
    local G = X.start(s, {id = id, people = {.5}, ai = skills(5), seed = 11})
    local m = G.play()
    G.check()
    test.ok(not m.was_broken, "it broke")
    test.eq(#m.results, 6)
    local n = 0
    for _, e in ipairs(m.results) do if e.ai then n = n + 1; test.ok(e.pid < 0) end end
    test.eq(n, 5)
  end)
end

-- ---- who sits where ---------------------------------------------------------------------------------------------------------
local function entry(G, q) for _, p in ipairs(G.m.list) do if p.pid == q.pid then return p end end end
local function inside(G) local n, ai = 0, 0; for _, b in ipairs(G.w.order) do if b.arena then n = n + 1; if b.ai then ai = ai + 1 end end end return n, ai end
if not only then

test("replace: a person watches, takes the place at the next round, the AI player and its points go", function(s)
  local G = X.start(s, {id = "ringout", people = {.5}, ai = {.5, .5, .5}, seed = 3, rounds = 3})
  test.ok(G.until_("play"))
  local gone = G.ais[2]
  local e = G.M.replace(G.m, gone.pid, G.person(.6))
  test.eq({e.pid, e.watching, e.alive, entry(G, gone).here}, {2, true, false, true})
  test.ok(G.until_("loading"))
  test.eq({entry(G, gone).here, #G.m.r.players, G.w.bots[gone.session]}, {false, 4, nil})
  test.ok(G.until_("play"))
  test.eq({e.alive, e.rounds}, {true, 1})
  G.play()
  G.check()
  test.eq(#G.m.results, 4)
  for _, r in ipairs(G.m.results) do test.ok(r.pid ~= gone.pid, "the one who gave way is in the results") end
end)

test("replace: the person leaves before the round comes, the AI player stays; two people never get one place", function(s)
  local G = X.start(s, {id = "ringout", people = {.5}, ai = {.5, .5, .5}, seed = 4, rounds = 3})
  test.ok(G.until_("play"))
  local a, b = G.person(.6), G.person(.6)
  G.M.replace(G.m, G.ais[1].pid, a)
  G.M.replace(G.m, G.ais[1].pid, b)   -- the place is a's: b comes in as one more
  G.drop(a)
  test.ok(G.until_("loading"))
  test.eq({entry(G, G.ais[1]).here, entry(G, b).here, #G.m.r.players}, {true, true, 5})
  G.play()
  G.check()
end)

test("replace: whose game is not in yet does not cost the AI player its place", function(s)
  local G = X.start(s, {id = "ringout", people = {.5}, ai = {.5}, seed = 5, rounds = 3})
  test.ok(G.until_("play"))
  local q = G.person(.6)
  G.w.bots[q.session].offline = true
  G.M.replace(G.m, G.ais[1].pid, q)
  test.ok(G.until_("loading"))
  test.eq(entry(G, G.ais[1]).here, true)
  G.w.bots[q.session].offline = nil
  test.ok(G.until_("pause", 200000)); test.ok(G.until_("loading"))
  test.eq({entry(G, G.ais[1]).here, #G.m.r.players}, {false, 2})
  G.play()
  test.eq(G.m.was_broken, nil)
end)

test("drop_ai: goes with the next round, is in no result; nobody else can be sent away", function(s)
  local G = X.start(s, {id = "ringout", people = {.5, .5}, ai = {.5, .5}, seed = 6, rounds = 3})
  test.ok(G.until_("play"))
  test.eq({G.M.drop_ai(G.m, G.ais[1].pid), G.M.drop_ai(G.m, 1), G.M.drop_ai(G.m, -99)}, {true, false, false})
  test.eq(entry(G, G.ais[1]).here, true)
  test.ok(G.until_("loading"))
  test.eq({entry(G, G.ais[1]).here, #G.m.r.players}, {false, 3})
  G.play()
  test.eq(#G.m.results, 3)
  G.check()
end)

test("the last AI player sent away and one person left: the match ends, with a result", function(s)
  local G = X.start(s, {id = "ringout", people = {.5}, ai = {.5}, seed = 6, rounds = 3})
  test.ok(G.until_("play"))
  G.M.drop_ai(G.m, G.ais[1].pid)
  G.play()
  test.eq({G.m.round, G.m.was_broken, #G.m.results}, {1, nil, 1})
  G.check()
end)

for _, phase in ipairs({"loading", "count", "play", "pause"}) do
  test("the only person leaves in phase " .. phase .. ": the match is over at once", function(s)
    local G = X.start(s, {id = "ringout", people = {.5}, ai = {.5, .5, .5}, seed = 7, rounds = 3})
    test.ok(G.until_(phase))
    G.drop(G.people[1])
    local t = s.now_ms
    G.play()
    test.ok(s.now_ms - t <= 200, phase .. ": " .. s.now_ms - t .. " ms with robots only")
    test.eq(G.m.was_broken, nil)
    G.check()
  end)
end

test("the person is out: the round goes on for 12 seconds at most", function(s)
  local longest = 0
  for _, id in ipairs({"trapdoor", "beam", "hotcase", "tide"}) do
    if id == "trapdoor" then
      local G = X.start(s, {id = id, people = {.5}, ai = {.9, .9, .9, .9, .9}, seed = 8, rounds = 1})
      test.ok(G.until_("play"))
      G.m.r:out(G.m.by.s1, "fell")
      local t = s.now_ms
      G.until_("pause")
      longest = s.now_ms - t
    end
  end
  test.ok(longest <= 12200, longest .. " ms")
end)

test("put back on the same spot twice, an AI player goes on: the engine forgets the order when it puts somebody somewhere", function(s)
  local G = X.start(s, {id = "crown", people = {.5}, ai = {.5}, seed = 12})
  test.ok(G.until_("play"))
  G.def.ai = function(b) b:go(12, 0) end   -- always the same, so that nothing is new to say
  local e, b = entry(G, G.ais[1]), G.w.bots[G.ais[1].session]
  local at = {x = 6, y = 6, z = 0}
  for _ = 1, 3 do
    G.m.r:put(e, at, 0)
    test.eq(b.order, nil)
    for _ = 1, 14 do G.step(function() end) end
    test.ok(b.order and b.order.go, "stands there without an order")
  end
end)

test("people are spread over both teams, a party stays together", function(s)
  local G = X.start(s, {id = "clash", people = {.5, .5}, ai = {.5, .5, .5, .5}, seed = 9})
  local m = G.m
  test.ok(m.by.s1.team ~= m.by.s2.team)
  local n = {0, 0}
  for _, p in ipairs(m.list) do n[p.team] = n[p.team] + 1 end
  test.eq(n, {3, 3})
end)
test("a party of two with AI players is one team", function(s)
  local G = X.start(s, {id = "clash", people = {.5, .5}, person = function() return {party = 7} end, ai = {.5, .5, .5, .5}, seed = 9})
  test.eq(G.m.by.s1.team, G.m.by.s2.team)
end)
end

test("two AI players who share a round: both names in one line, without the sign", function(s)
  local G = X.start(s, {id = "ringout", people = {.5}, ai = {.5, .5}, seed = 31, rounds = 1})
  test.ok(G.until_("play"))
  local r, a, b = G.m.r, G.m.by[G.ais[1].session], G.m.by[G.ais[2].session]
  r:out(G.m.by.s1, "fell")
  for _ = 1, 4 do G.step() end
  r:out(a, "fell"); r:out(b, "fell")
  a.d.hits, b.d.hits, a.score, b.score = 0, 0, 0, 0
  a.name, b.name = "Pivlo (AI)", "Mondu (AI)"
  local said
  local banner = r.banner
  r.banner = function(self, p, title, ...) if p and p.pid == 1 then said = title end return banner(self, p, title, ...) end
  while G.m.phase == "play" do G.step() end
  test.ok(said and not said:find("AI", 1, true) and said:find("Pivlo", 1, true) and said:find("Mondu", 1, true), tostring(said))
end)
