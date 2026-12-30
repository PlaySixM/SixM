-- The queue: who sits in which match, with AI players in the empty places, limits, the waiting line, and many real people at once
-- who come, leave and crash at the worst moment. How the matches themselves are played is in the other files.
local R = dofile("test/rig.lua")
local EIGHT = {all = {max = 12, fill = 8}}   -- the same for every game, where a vote decides by chance

local function many(g, n, from) for i = from or 1, n do g.join("s" .. i) end end
local function engine(s) return s.env.require("match") end
local function matches(s) local n = 0; for _ in pairs(engine(s).matches) do n = n + 1 end return n end
local function match(s) local _, m = next(engine(s).matches); return m end
local function errors(s) for _, l in ipairs(s.logs) do if l.level == "error" or l.level == "warn" then return l.text end end end
local function people(room) local n = 0; for _, p in ipairs(room.players) do if not p.ai and not p.away then n = n + 1 end end return n end
local function robots(room) local l = {}; for _, p in ipairs(room.players) do if p.ai then l[#l + 1] = p end end return l end
local function here(m, ai) local n = 0; for _, e in ipairs(m.list) do if e.here and (e.ai or false) == ai then n = n + 1 end end return n end
local function events(s, name, session)
  local l = {}
  for _, m in ipairs(s:messages({name = name})) do if (m.to or m.session) == session then l[#l + 1] = m.data end end
  return l
end
local function told(s, session, words) for _, d in ipairs(events(s, "online.notify", session)) do if d.text:find(words, 1, true) then return true end end return false end
local function ai_in_world(g) local n = 0; for _, b in ipairs(g.w.order) do if b.ai and g.w.bots[b.session] == b then n = n + 1 end end return n end
local function phase(g, s, want, ms) test.ok(g.run(ms or 60000, nil, function() local m = match(s); return m and m.phase == want end), "no match in phase " .. want) end
local function over(g, s, m, ms) test.ok(g.run(ms or 600000, nil, function() return m.phase == "over" end), "the match did not end") end
-- The end of a match without playing it: everybody has moved, and every round is finished as soon as it runs.
local function hurry(g, s, m) test.ok(g.run(400000, nil, function() if m.phase == "play" then for _, e in ipairs(m.list) do e.moved = true end; m.r:finish() end return m.phase == "over" end), "the match did not end") end
local function new(s, o)
  o = o or {}
  o.queue = true
  local g = R.new(s, o)
  s:start()
  return g
end
local function clean(g, s) test.eq({errors(s), g.w.bad[1]}, {}) end
-- Everybody out: nothing is left over anywhere.
local function empty(g, s)
  g.run(8000)
  test.eq({next(g.w.arenas), ai_in_world(g), matches(s), #s.timers}, {nil, 0, 0, 0}, "something is left: an arena, AI players, a match or a timer")
end

-- ---- one person -----------------------------------------------------------------------------------------------------------
test("one person presses Play: a vote, the places filling, and 12 s later a full match", function(s)
  local g = new(s, {config = {limits = EIGHT}})
  many(g, 1)
  local r = g.ask("quick", {}, "s1").room
  test.eq({r.state, #r.vote.choices, #r.players, r.places, #r.ai, r.need}, {"vote", 4, 1, 8, 7, nil})
  test.ok(r.in_ms > 11500 and r.in_ms <= 12000 and r.all_ms == 12000, r.in_ms)
  local seen = {}
  for _, name in ipairs(r.ai) do test.ok(name:match(" %(AI%)$") and not seen[name], name); seen[name] = true end
  g.run(11000)
  test.eq(g.room("s1").state, "vote")
  g.run(1200)
  local m = match(s)
  test.ok(m, "no match after 12 s")
  test.eq({here(m, false), here(m, true), g.room("s1").state}, {1, 7, "loading"})
  for _, e in ipairs(m.list) do if e.ai then test.ok(e.pid < 0 and seen[e.name], "the ones the page showed come: " .. e.name) end end
  local v = g.room("s1")
  test.eq({people(v), #robots(v)}, {1, 7})
  phase(g, s, "play")
  clean(g, s)
end)
test("ready or a vote of one's own is enough to go: three seconds", function(s)
  local g = new(s)
  many(g, 2)
  local r = g.ask("quick", {}, "s1").room
  r = g.ask("vote", {game = r.vote.choices[2].game}, "s1").room
  test.ok(r.in_ms <= 3000, r.in_ms)
  g.run(3200)
  test.eq(match(s).def.id, r.vote.choices[2].game)
  g.ask("pick", {game = "quiz"}, "s2")
  test.ok(g.ask("ready", {on = true}, "s2").room.in_ms <= 3000)
  test.ok(g.ask("ready", {on = false}, "s2").room.in_ms > 10000, "and back")
end)
test("AI players are no players of the server: not online, not in the list, not asked into a party, nothing kept", function(s)
  local g = new(s, {config = {limits = EIGHT}})
  many(g, 2)
  g.ask("quick", {}, "s1")
  g.run(13000)
  local v = g.ask("state", {}, "s2")
  test.eq({v.online, #v.open, v.open[1].players, v.open[1].ai}, {2, 1, 1, 7})
  test.eq(#g.ask("players", {}, "s2").players, 1)
  test.eq(select(2, g.ask("party_invite", {pid = -1}, "s2")).code, "not_found")
  local m = match(s)
  hurry(g, s, m)
  for _, e in ipairs(m.list) do if e.ai then test.eq({s:store_get("p:" .. e.session), s:store_get("p:nil")}, {}) end end
end)
test("alone against AI players a match counts as played, but not as won and not for the best; with a second person it does", function(s)
  local g = new(s, {game = "ladder"})
  many(g, 2)
  local function play(who)
    for i = 1, who do g.ask("pick", {game = "ladder"}, "s" .. i) end
    for i = 1, who do g.ask("ready", {on = true}, "s" .. i) end
    phase(g, s, "play")
    local m = match(s)
    m.r:score(m.by.s1, 5)
    hurry(g, s, m)
    test.eq({m.results[1].pid, m.results[1].place}, {1, 1})
    for i = 1, who do g.ask("leave", {}, "s" .. i) end
  end
  play(1)
  local a = s:store_get("p:a1")
  test.eq({a.played, a.won, a.games.ladder.p, a.games.ladder.w, a.games.ladder.b}, {1, nil, 1, nil, nil})
  play(2)
  a = s:store_get("p:a1")
  test.eq({a.played, a.won, a.games.ladder.w, a.games.ladder.b ~= nil, s:store_get("p:a2").played}, {2, 1, 1, true, 1})
end)
test("results mark the AI players, and the next match has other ones", function(s)
  local g = new(s, {game = "paint"})
  many(g, 1)
  g.ask("quick", {}, "s1")
  g.run(13000)
  local m = match(s)
  local first = {}
  for _, e in ipairs(m.list) do first[e.pid] = true end
  hurry(g, s, m)
  local r = g.room("s1")
  test.eq({r.state, #r.results, ai_in_world(g)}, {"results", 8, 0})
  local n = 0
  for _, e in ipairs(r.results) do test.eq(e.ai or false, e.pid < 0); test.eq(e.ai or false, e.name:match(" %(AI%)$") ~= nil); if e.ai then n = n + 1 end end
  test.eq(n, 7)
  g.run(12500)
  test.eq({g.room("s1").state, #g.room("s1").ai}, {"vote", 7})
  g.run(12500)
  for _, e in ipairs(match(s).list) do test.ok(not e.ai or not first[e.pid], "the same AI player again") end
  clean(g, s)
end)
test("who does not move for two matches is out, also when only AI players are with them, and the room is closed", function(s)
  local g = new(s, {game = "paint"})
  many(g, 1)
  g.ask("quick", {}, "s1")
  test.ok(g.run(200000, nil, function() local m = match(s); if m and m.phase == "play" then m.r:finish() end return not g.w.bots.s1.arena and told(s, "s1", "did not move") end))
  test.eq(g.room("s1"), nil)
  empty(g, s)
end)
test("a person's name never looks like an AI player's", function(s)
  local g = new(s)
  g.join("s1", {name = "Zibbo (AI)"})
  test.eq(g.ask("state", {}, "s1").name, "Zibbo")
  for _, name in ipairs(g.ask("quick", {}, "s1").room.ai) do test.ok(name ~= "Zibbo (AI)") end
end)

-- ---- without AI players ---------------------------------------------------------------------------------------------------
for what, o in pairs({["switched off"] = {config = {ai = {enabled = false}}}, ["on a server that has none"] = {none = true}}) do
  test("AI players " .. what .. ": alone one waits, with a second one it counts down", function(s)
    local g = new(s, o)
    if o.none then s.env.msix.arena.ai_add = nil end
    many(g, 2)
    local r = g.ask("quick", {}, "s1").room
    test.eq({r.state, r.need, r.in_ms, r.ai}, {"waiting", 1})
    g.run(20000)
    test.eq(g.room("s1").state, "waiting")
    r = g.ask("quick", {}, "s2").room
    test.eq({r.state, #r.players, r.ai}, {"vote", 2})
    test.ok(r.in_ms > 19000)
    g.run(20500)
    test.eq(#match(s).list, 2)
    clean(g, s)
  end)
end
test("the server has no AI player left: one is told and waits; it starts by itself when there are some again", function(s)
  local g = new(s)
  local real, no = s.env.msix.arena.ai_add, true
  s.env.msix.arena.ai_add = function(q) if no then error("full: 48 AI players are on the server", 0) end return real(q) end
  many(g, 1)
  g.ask("quick", {}, "s1")
  g.run(12500)
  test.eq({g.room("s1").state, matches(s), told(s, "s1", "AI player")}, {"waiting", 0, true})
  no = false
  g.run(16000)
  test.eq(g.room("s1").state, "vote")
  g.run(12500)
  test.eq(here(match(s), true), 7)
  clean(g, s)
end)
test("the server has only three left: the match begins with those", function(s)
  local g = new(s)
  local real, n = s.env.msix.arena.ai_add, 0
  s.env.msix.arena.ai_add = function(q) n = n + 1; if n > 3 then error("full: no more", 0) end return real(q) end
  many(g, 1)
  g.ask("quick", {}, "s1")
  g.run(12500)
  test.eq({here(match(s), true), here(match(s), false)}, {3, 1})
end)
test("many single matches: never more AI players than allowed, and everybody has at least two", function(s)
  local g = new(s, {config = {ai = {most_in_all = 30}}})
  many(g, 12)
  local ids = {"trapdoor", "callout", "paint", "quiz", "glass", "ringout", "beam", "gaps", "skyline", "tide", "tilt", "hotcase"}
  for i, id in ipairs(ids) do g.ask("pick", {game = id}, "s" .. i) end
  g.run(15000)
  test.eq(matches(s), 12)
  test.ok(ai_in_world(g) <= 30, ai_in_world(g))
  for _, m in pairs(engine(s).matches) do test.ok(here(m, true) >= 2, m.def.id .. " has " .. here(m, true)) end
end)

-- ---- people first ---------------------------------------------------------------------------------------------------------
test("a second person makes the clock 20 s from the first, the last one still gets 5 s", function(s)
  local g = new(s, {config = {limits = EIGHT}})
  many(g, 3)
  g.ask("quick", {}, "s1")
  g.run(8000)
  local r = g.ask("quick", {}, "s2").room
  test.eq({r.id, r.places, #r.ai}, {1, 8, 6})
  test.ok(r.in_ms > 11000 and r.in_ms < 12100, r.in_ms)
  g.run(10000)
  r = g.ask("quick", {}, "s3").room
  test.ok(r.in_ms > 4500 and r.in_ms <= 5000, r.in_ms)
  g.run(5500)
  test.eq({here(match(s), false), here(match(s), true)}, {3, 5})
end)
test("twelve people: no AI player, three seconds, and number thirteen is in the next room", function(s)
  local g = new(s, {config = {limits = EIGHT}})
  many(g, 13)
  for i = 1, 12 do g.ask("quick", {}, "s" .. i) end
  local r = g.room("s1")
  test.eq({#r.players, r.ai, r.max}, {12, nil, 12})
  test.ok(r.in_ms <= 3000)
  test.eq({g.ask("quick", {}, "s13").room.id, #g.room("s13").ai}, {2, 7})
end)
test("every game has its own limit: the ninth person for a game of eight gets another room, a party too big for it is told", function(s)
  local g = new(s, {config = {limits = {derby = {max = 8, fill = 6}, quiz = {max = 2}}}})
  many(g, 9)
  for i = 1, 9 do g.ask("pick", {game = "derby"}, "s" .. i) end
  test.eq({g.room("s8").id, #g.room("s8").players, g.room("s9").id, g.room("s9").places, g.room("s9").max}, {1, 8, 2, 6, 8})
  local seen
  for page = 1, 4 do for _, x in ipairs(g.ask("games", {page = page}, "s1").games) do if x.id == "derby" then seen = x end end end
  test.eq({seen.max, seen.fill, seen.min, seen.playable}, {8, 6, 1, true})
  for i = 7, 9 do g.ask("leave", {}, "s" .. i) end
  for i = 8, 9 do g.ask("party_invite", {pid = i}, "s7"); g.ask("party_answer", {from = 7, yes = true}, "s" .. i) end
  test.eq(select(2, g.ask("pick", {game = "quiz"}, "s7")).code, "full")
  test.eq({g.room("s7"), g.ask("state", {}, "s7").line}, {})
end)
test("a vote never offers a game that does not take everybody who is there", function(s)
  local few = {}
  for _, id in ipairs({"trapdoor", "callout", "paint", "quiz", "glass", "ringout", "beam", "gaps", "skyline", "tide", "tilt", "hotcase", "crown", "lastspace", "derby", "carfloor", "ladder", "clash", "laststand", "outbreak"}) do few[id] = {max = 3} end
  local g = new(s, {config = {limits = few}})
  many(g, 5)
  local r = g.ask("quick", {}, "s1").room
  local voted
  for _ = 1, 20 do   -- some of the four are among the small ones: vote for one of those
    for _, c in ipairs(r.vote.choices) do if few[c.game] then voted = c.game end end
    if voted then break end
    g.ask("leave", {}, "s1"); r = g.ask("quick", {}, "s1").room
  end
  for i = 2, 3 do g.ask("quick", {}, "s" .. i) end
  g.ask("vote", {game = voted}, "s2")
  for i = 4, 5 do g.ask("quick", {}, "s" .. i) end
  r = g.room("s2")
  test.eq({#r.players, #r.vote.choices, r.vote.mine}, {5, 4, nil})
  for _, c in ipairs(r.vote.choices) do test.ok(not few[c.game], c.game .. " takes three") end
  g.run(31000)
  test.ok(not few[match(s).def.id])
  clean(g, s)
end)
test("a person comes into a running match: they watch, the AI player with the fewest points goes, and they play the next round", function(s)
  local g = new(s, {game = "paint"})
  many(g, 3)
  g.ask("quick", {}, "s1")
  g.run(13000)
  phase(g, s, "play")
  local m = match(s)
  local worst
  for i, e in ipairs(m.list) do if e.ai then e.points = 20 - i; worst = e end end
  g.ask("join", {room = 1}, "s2")
  test.eq({m.by.s2.alive, g.room("s2").state}, {false, "playing"})
  g.ask("join", {room = 1}, "s3")
  m.r:finish()
  test.ok(g.run(60000, nil, function() return m.round == 2 and m.phase == "play" end))
  test.eq({here(m, false), here(m, true), m.by.s2.alive, m.by.s3.alive, worst.here}, {3, 5, true, true, false})
  test.eq({#robots(g.room("s1")), ai_in_world(g)}, {5, 5})
  clean(g, s)
end)
test("no more people than the game takes, also into a running match", function(s)
  local g = new(s, {game = "derby", config = {limits = {derby = {max = 4, fill = 4}}}})
  many(g, 6)
  for i = 1, 3 do g.ask("pick", {game = "derby"}, "s" .. i) end
  g.run(21000)
  test.eq({here(match(s), false), here(match(s), true)}, {3, 1})
  test.ok(not select(2, g.ask("join", {room = 1}, "s4")).code)
  test.eq(select(2, g.ask("join", {room = 1}, "s5")).code, "full")
  test.eq(#g.ask("state", {}, "s5").open, 0, "and it is not offered")
end)
test("two rooms for the same thing become one between two games: people first", function(s)
  local g = new(s, {game = "paint", config = {results_s = 3}})
  many(g, 2)
  g.ask("quick", {}, "s1")
  g.run(13000)
  g.ask("quick", {}, "s2")
  g.run(13000)
  test.eq({matches(s), g.room("s1").id, g.room("s2").id}, {2, 1, 2})
  local together = false
  g.run(120000, nil, function() for _, m in pairs(engine(s).matches) do if m.phase == "play" then m.r:finish() end end return matches(s) == 0 end)
  together = g.run(8000, nil, function() return g.room("s1").id == g.room("s2").id end)
  test.ok(together, "still two rooms")
  local r = g.room("s1")
  test.eq({#r.players, #r.ai, r.state, told(s, "s1", "together") or told(s, "s2", "together")}, {2, 6, "vote", true})
  g.run(31000)
  test.eq({matches(s), here(match(s), false)}, {1, 2})
  clean(g, s)
end)

-- ---- the waiting line -----------------------------------------------------------------------------------------------------
test("every match is taken: a line, first come first served, and whoever leaves loses the place", function(s)
  local g = new(s, {config = {queue = {max_matches = 1}, limits = {quiz = {max = 2}}}})
  many(g, 5)
  g.ask("pick", {game = "quiz"}, "s1"); g.ask("pick", {game = "quiz"}, "s2")
  for i = 3, 5 do g.ask("pick", {game = i == 4 and "glass" or "paint"}, "s" .. i) end
  local function place(i) local l = g.ask("state", {}, "s" .. i).line; return l and l.place end
  test.eq({place(3), place(4), place(5), g.room("s3")}, {1, 2, 3})
  local l = g.ask("state", {}, "s5").line
  test.eq({l.of, l.kind, l.name, l.players}, {3, "picked", "Paint Run", 1})
  test.eq(select(2, g.ask("quick", {}, "s5")).code, "busy")
  g.ask("leave", {}, "s3")
  test.eq({place(3), place(4), place(5)}, {nil, 1, 2})
  g.run(300)
  test.eq(events(s, "arcade.core.line", "s5")[#events(s, "arcade.core.line", "s5")].line.place, 2)
  g.ask("pick", {game = "paint"}, "s3")
  test.eq(place(3), 3, "at the end now")
  g.drop("s4")
  g.run(300)
  test.eq({place(5), place(3)}, {1, 2})
  g.ask("leave", {}, "s1"); g.ask("leave", {}, "s2")
  g.run(300)
  test.eq({g.room("s5").game.id, g.room("s3").id == g.room("s5").id, place(3), place(5)}, {"paint", true}, "one room is free, and both want the same")
  test.eq({told(s, "s5", "your turn"), #events(s, "online.page.open", "s5") > 0, events(s, "arcade.core.line", "s5")[#events(s, "arcade.core.line", "s5")].line}, {true, true, false})
  clean(g, s)
end)
test("a party waits together and comes in together; somebody alone behind them takes the one place they cannot use", function(s)
  local g = new(s, {config = {queue = {max_matches = 1}, limits = {all = {max = 4, fill = 4}}}})
  many(g, 8)
  for i = 6, 7 do g.ask("party_invite", {pid = i}, "s5"); g.ask("party_answer", {from = 5, yes = true}, "s" .. i) end
  for i = 1, 4 do g.ask("pick", {game = "paint"}, "s" .. i) end
  g.ask("quick", {}, "s5")
  g.ask("quick", {}, "s8")
  test.eq({g.ask("state", {}, "s7").line.place, g.ask("state", {}, "s6").line.players, g.ask("state", {}, "s8").line.place}, {1, 3, 2})
  g.ask("leave", {}, "s1")
  g.run(300)
  test.eq({g.room("s8").id, g.room("s5"), g.ask("state", {}, "s7").line.place}, {1, nil, 1})
  for i = 2, 4 do g.ask("leave", {}, "s" .. i) end
  g.run(300)
  test.eq({g.room("s5").id, g.room("s6").id, g.room("s7").id, #g.room("s8").players}, {1, 1, 1, 4})
  for i = 5, 8 do g.ask("leave", {}, "s" .. i) end
  empty(g, s)
end)
test("a private match needs a free one too: the host's start waits its turn, and gives the place back between games when others wait", function(s)
  local g = new(s, {config = {queue = {max_matches = 1}, results_s = 3}})
  many(g, 3)
  g.ask("pick", {game = "paint"}, "s1")
  test.eq(g.ask("create", {game = "quiz", rounds = 1}, "s2").room.can_start, true, "the lobby itself takes nobody's match")
  local r = g.ask("start", {}, "s2").room
  test.eq({r.state, r.line, r.can_start}, {"lobby", 1, nil})
  test.eq(select(2, g.ask("start", {}, "s2")).code, "not_now")
  g.ask("leave", {}, "s1")
  g.run(300)
  local m = match(s)
  test.eq({g.room("s2").state, g.room("s2").line, m.def.id}, {"loading", nil, "quiz"})
  g.ask("pick", {game = "paint"}, "s3")
  test.eq(g.ask("state", {}, "s3").line.place, 1)
  hurry(g, s, m)
  g.run(4000)
  test.eq({g.room("s2").state, g.room("s3") and g.room("s3").state, g.w.bots.s2.arena}, {"lobby", "lobby", nil})
  -- Sitting there with its arena and nobody waiting: the next one who comes gets it.
  g.ask("leave", {}, "s3")
  g.run(300)
  g.ask("start", {}, "s2")
  g.run(300)
  hurry(g, s, match(s))
  g.run(4000)
  test.eq({g.room("s2").state, g.w.bots.s2.arena ~= nil}, {"lobby", true})
  test.eq({g.ask("quick", {}, "s3").room.state, g.w.bots.s2.arena}, {"vote", nil})
  clean(g, s)
end)
test("every match is taken and one with AI players is running: Play goes in there to watch, and plays the next round", function(s)
  local g = new(s, {game = "paint", config = {queue = {max_matches = 1}}})
  many(g, 2)
  g.ask("quick", {}, "s1")
  g.run(13000)
  test.eq({g.ask("quick", {}, "s2").room.id, #match(s).list >= 8}, {1, true})
end)

-- ---- private matches and the Tour -----------------------------------------------------------------------------------------
test("a private match: AI players on or off, how good, and the limit of the game", function(s)
  local g = new(s, {config = {limits = {derby = {max = 8, fill = 6}}}})
  many(g, 2)
  local r = g.ask("create", {game = "trapdoor"}, "s1").room
  test.eq({r.settings.ai, r.settings.level, r.settings.max, r.settings.most, r.can_start, #r.ai}, {true, "auto", 12, 12, true, 7})
  r = g.ask("settings", {ai = false}, "s1").room
  test.eq({r.settings.ai, r.can_start, r.ai, r.need}, {false, nil, nil, 1})
  test.eq(select(2, g.ask("start", {}, "s1")).code, "need_players")
  r = g.ask("settings", {ai = true, level = "hard", max = 4}, "s1").room
  test.eq({r.settings.level, r.can_start, #r.ai, r.places, r.in_ms}, {"hard", true, 3, 4})
  test.eq(select(2, g.ask("settings", {level = "mean"}, "s1")).code, "invalid")
  r = g.ask("settings", {game = "derby", max = 16}, "s1").room
  test.eq({r.settings.max, r.settings.most, r.places}, {8, 8, 6})
  test.eq(g.ask("settings", {game = "trapdoor"}, "s1").room.settings.max, 12, "what one set is not forgotten")
  g.ask("settings", {max = 4}, "s1")
  g.ask("start", {}, "s1")
  local m = match(s)
  test.eq({here(m, true), here(m, false)}, {3, 1})
  clean(g, s)
end)
test("a private match with a vote each time: everybody votes, and what has most votes is played", function(s)
  local g = new(s)
  many(g, 2)
  local code = g.ask("create", {game = "vote"}, "s1").room.code
  g.ask("join", {code = code}, "s2")
  local r = g.ask("start", {}, "s1").room
  test.eq({r.state, #r.vote.choices, r.kind}, {"vote", 4, "private"})
  g.ask("vote", {game = r.vote.choices[3].game}, "s1")
  test.eq(select(2, g.ask("settings", {rounds = 2}, "s1")).code, "not_now")
  g.ask("vote", {game = r.vote.choices[3].game}, "s2")
  g.run(3300)
  test.eq(match(s).def.id, r.vote.choices[3].game)
  hurry(g, s, match(s))
  g.run(12500)
  test.eq(g.room("s1").state, "lobby")
end)
test("settings changed while the places are shown: the page still names the game that was played", function(s)
  local g = new(s)
  many(g, 1)
  g.ask("create", {game = "paint", rounds = 1}, "s1")
  g.ask("start", {}, "s1")
  hurry(g, s, match(s))
  test.eq(g.ask("settings", {game = "quiz"}, "s1").room.game.id, "paint")
  g.run(12500)
  test.eq({g.room("s1").state, g.room("s1").game.id}, {"lobby", "quiz"})
end)
test("a Tour alone: five games, other AI players each time, a table of people only, and no Tour won", function(s)
  local g = new(s, {config = {results_s = 3}})
  many(g, 1)
  g.ask("tour", {}, "s1")
  g.run(12500)
  local seen, games = {}, {}
  for leg = 1, 5 do
    local m = match(s)
    test.ok(m and not games[m.def.id], "game " .. leg)
    games[m.def.id] = true
    test.ok(here(m, true) >= 5)
    for _, e in ipairs(m.list) do if e.ai then test.ok(not seen[e.pid]); seen[e.pid] = true end end
    hurry(g, s, m)
    local t = g.room("s1").tour
    test.eq({t.leg, #t.rows, t.rows[1].pid, t.final}, {leg, 1, 1, leg == 5 or nil})
    if leg < 5 then g.run(3300) end
  end
  local a = s:store_get("p:a1")
  test.eq({a.tours, a.tours_won, a.played, a.won}, {1, nil, 5, nil})
  g.run(9500)
  test.eq({g.room("s1").state, g.room("s1").tour}, {"lobby", nil})
  clean(g, s)
end)

-- ---- several real people at once ------------------------------------------------------------------------------------------
test("sixty people press Play within a second: everybody is in a room, none is too full, and all of it starts", function(s)
  local g = new(s)
  many(g, 60)
  for i = 1, 60 do
    local r = s:ui("arcade.core.quick", {}, "s" .. i)
    test.ok(r.ok, "s" .. i .. ": " .. tostring(r.message))
    if i % 4 == 0 then s:advance(60) end
  end
  local size = {}
  for i = 1, 60 do local r = g.room("s" .. i); size[r.id] = people(r) end
  local sum = 0
  for id, n in pairs(size) do test.ok(n <= 12, id .. " has " .. n); sum = sum + n end
  test.eq(sum, 60)
  g.run(30000)
  test.eq(matches(s), 5)
  for i = 1, 60 do test.ok(g.w.bots["s" .. i].arena, "s" .. i .. " is in no match") end
  clean(g, s)
  for i = 1, 60 do g.ask("leave", {}, "s" .. i) end
  empty(g, s)
end)
test("sixty people and three matches: the rest stands in line, and nobody is lost", function(s)
  local g = new(s, {config = {queue = {max_matches = 3}, results_s = 3}})
  many(g, 60)
  for i = 1, 60 do test.ok(s:ui("arcade.core.quick", {}, "s" .. i).ok) end
  g.run(5000)
  local playing, waiting = 0, 0
  for i = 1, 60 do local v = g.ask("state", {}, "s" .. i); if v.room then playing = playing + 1 elseif v.line then waiting = waiting + 1 end end
  test.eq({playing, waiting}, {36, 24})
  local first = {}
  for i = 1, 60 do if g.room("s" .. i) then first[#first + 1] = "s" .. i end end
  for _, who in ipairs(first) do s:ui("arcade.core.leave", {}, who) end
  g.run(1000)
  playing, waiting = 0, 0
  for i = 1, 60 do local v = g.ask("state", {}, "s" .. i); if v.room then playing = playing + 1 elseif v.line then waiting = waiting + 1 end end
  test.eq({playing, waiting}, {24, 0})
  clean(g, s)
end)
test("two people want the last place in the same moment: one gets it, the other is told or gets the next room", function(s)
  local g = new(s, {config = {limits = {all = {max = 3, fill = 3}}}})
  many(g, 6)
  g.ask("pick", {game = "paint"}, "s1"); g.ask("pick", {game = "paint"}, "s2")
  s:advance(300)
  local a, b = s:ui("arcade.core.join", {room = 1}, "s3"), s:ui("arcade.core.join", {room = 1}, "s4")
  test.eq({a.ok, b.ok, b.code}, {true, false, "full"})
  test.eq(g.ask("pick", {game = "paint"}, "s5").room.id, 2)
  s:advance(300)
  a, b = s:ui("arcade.core.pick", {game = "paint"}, "s4"), s:ui("arcade.core.pick", {game = "paint"}, "s6")
  test.eq({a.result.room.id, b.result.room.id, people(b.result.room)}, {2, 2, 3})
end)
test("a party of five and three free places: a room of their own, together; into a room by its number they are told", function(s)
  local g = new(s, {config = {limits = {all = {max = 8, fill = 6}}}})
  many(g, 10)
  for i = 7, 10 do g.ask("party_invite", {pid = i}, "s6"); g.ask("party_answer", {from = 6, yes = true}, "s" .. i) end
  for i = 1, 5 do g.ask("quick", {}, "s" .. i) end
  test.eq(select(2, g.ask("join", {room = 1}, "s6")).code, "full")
  test.eq(g.ask("quick", {}, "s6").room.id, 2)
  for i = 6, 10 do test.eq(g.room("s" .. i).id, 2) end
  test.eq({#g.room("s1").players, #g.room("s6").players}, {5, 5})
end)

-- The host, or anybody else, goes away in every state a room can be in.
local STATES = {"lobby", "loading", "playing", "results"}
local function private_in(s, state, n)
  local g = new(s, {config = {results_s = 6}})
  many(g, n or 3)
  local code = g.ask("create", {game = "paint", rounds = 2}, "s1").room.code
  for i = 2, n or 3 do g.ask("join", {code = code}, "s" .. i) end
  if state ~= "lobby" then g.ask("start", {}, "s1") end
  if state == "playing" then phase(g, s, "play") elseif state == "results" then hurry(g, s, match(s)) end
  test.eq(g.room("s1").state, state)
  return g
end
for _, state in ipairs(STATES) do
  test("the host leaves in " .. state .. ": the next one is the host and can go on", function(s)
    local g = private_in(s, state)
    g.ask("leave", {}, "s1")
    local r = g.room("s2")
    test.eq({r.host, people(r), told(s, "s2", "host"), g.room("s1"), g.w.bots.s1.arena}, {2, 2, true})
    if match(s) then hurry(g, s, match(s)) end
    g.run(6500)
    test.eq({g.room("s2").state, g.room("s2").can_start, g.room("s3").can_start}, {"lobby", true, nil})
    g.ask("start", {}, "s2")
    test.eq(here(match(s), false), 2)
    clean(g, s)
    g.ask("leave", {}, "s2"); g.ask("leave", {}, "s3")
    empty(g, s)
  end)
  test("the host crashes in " .. state .. " and comes back: the place was kept", function(s)
    local g = private_in(s, state)
    g.drop("s1")
    test.eq(g.room("s2").host, 2)
    g.run(1000)
    g.join("s1", {resumed = true, name = "P1"})
    g.run(500)
    test.eq({g.room("s1") and g.room("s1").id, people(g.room("s2")), g.room("s2").host}, {1, 3, 2})
    clean(g, s)
  end)
  for how, out in pairs({leaves = function(g) g.ask("leave", {}, "s1") end, crashes = function(g) g.drop("s1") end}) do
    test("the only person " .. how .. " in " .. state .. ": the room is closed at once and nothing is left of it", function(s)
      local g = private_in(s, state, 1)
      out(g)
      test.eq({next(g.w.arenas), ai_in_world(g), g.w.bots.s1.arena}, {nil, 0}, "at once")
      empty(g, s)
    end)
  end
end
test("somebody crashes in a vote: their vote goes, the others are not held up, the place is kept", function(s)
  local g = new(s, {config = {limits = EIGHT}})
  many(g, 3)
  local r
  for i = 1, 3 do r = g.ask("quick", {}, "s" .. i).room end
  g.ask("vote", {game = r.vote.choices[1].game}, "s1")
  g.ask("vote", {game = r.vote.choices[1].game}, "s2")
  g.drop("s3")
  r = g.room("s1")
  test.ok(r.in_ms <= 3000, "everybody who is there has voted")
  test.eq({people(r), #r.players, #r.ai}, {2, 3, 6})
  g.run(3300)
  g.join("s3", {resumed = true, name = "P3"})
  g.run(500)
  test.eq({g.room("s3").id, here(match(s), false)}, {1, 3})
end)
test("a place that is kept is given to nobody else, and is free again when the time is up", function(s)
  local g = new(s, {game = "paint", config = {limits = {all = {max = 3, fill = 3}}, back_s = 30}})
  many(g, 5)
  for i = 1, 3 do g.ask("pick", {game = "paint"}, "s" .. i) end
  g.run(4000)
  phase(g, s, "play")
  g.drop("s1")
  test.eq({select(2, g.ask("join", {room = 1}, "s4")).code, #g.ask("state", {}, "s4").open}, {"full", 0})
  g.join("s1")
  test.ok(g.ask("rejoin", {}, "s1").room, "their own place")
  test.eq(#match(s).list, 3)
  g.drop("s1")
  g.run(30500)
  test.eq(g.ask("join", {room = 1}, "s4").room.id, 1, "somebody else has it now")
  g.join("s1")
  test.eq({g.ask("state", {}, "s1").back, select(2, g.ask("rejoin", {}, "s1")).code}, {nil, "not_found"})
  test.eq(select(2, g.ask("join", {room = 1}, "s1")).code, "full")
  clean(g, s)
end)
test("somebody crashes between two games of a Tour: back in the same Tour with the same points", function(s)
  local g = new(s)
  many(g, 2)
  g.ask("tour", {}, "s1"); g.ask("tour", {}, "s2")
  g.run(21000)
  hurry(g, s, match(s))
  local function points(pid) for _, r in ipairs(g.room("s2").tour.rows) do if r.pid == pid then return r.points end end end
  local had = points(1)
  test.ok(had > 0)
  g.drop("s1")
  g.run(2000)
  g.join("s1", {resumed = true, name = "P1"})
  g.run(500)
  test.eq({g.room("s1") and g.room("s1").id, points(1), #g.room("s2").tour.rows}, {1, had, 2})
  g.run(12500)
  hurry(g, s, match(s))
  test.ok(points(1) > had and #g.room("s2").tour.rows == 2, "one line in the table, and it goes on")
end)
test("back on a new connection before the old one is seen as gone: asked back in, on the same points", function(s)
  local g = new(s, {game = "paint"})
  many(g, 2)
  for i = 1, 2 do g.ask("pick", {game = "paint"}, "s" .. i) end
  g.run(21000)
  phase(g, s, "play")
  local m = match(s)
  m.by.s1.points = 9
  s:player({session = "t1", name = "P1", character_id = "c1", account_id = "a1"})
  g.w:add("t1")
  s:emit("session.character_activated", {session = "t1", character_id = "c1", account_id = "a1", name = "P1"})
  test.eq(g.ask("state", {}, "t1").back, nil)
  g.drop("s1")
  test.eq(events(s, "arcade.core.back", "t1")[1].back.name, "Paint Run")
  g.ask("rejoin", {}, "t1")
  test.eq({m.by.t1.points, m.by.t1.pid, here(m, false), here(m, true)}, {9, 1, 2, 6})
  clean(g, s)
end)
test("two matches end in the same moment: everybody gets their own places and goes on", function(s)
  local g = new(s, {config = {results_s = 3}})
  many(g, 4)
  for i = 1, 4 do g.ask("pick", {game = i < 3 and "paint" or "quiz"}, "s" .. i) end
  g.run(21500)
  local both = {}
  for _, m in pairs(engine(s).matches) do both[#both + 1] = m; m.rounds = 1 end
  test.eq(#both, 2)
  test.ok(g.run(60000, nil, function() return both[1].phase == "play" and both[2].phase == "play" end))
  both[1].r:finish(); both[2].r:finish()
  test.ok(g.run(10000, nil, function() return both[1].phase == "over" and both[2].phase == "over" end))
  for i = 1, 4 do local r = g.room("s" .. i); test.eq({r.state, r.game.id, s:store_get("p:a" .. i).played}, {"results", i < 3 and "paint" or "quiz", 1}) end
  g.run(3500)
  for i = 1, 4 do local r = g.room("s" .. i); test.eq({r.state, r.game.id, #r.players, #r.ai > 0}, {"lobby", i < 3 and "paint" or "quiz", 2, true}) end
  test.eq(ai_in_world(g), 0)
  clean(g, s)
end)
test("a person who is about to take an AI player's place leaves again: the next one can have it", function(s)
  local g = new(s, {game = "paint"})
  many(g, 3)
  g.ask("quick", {}, "s1")
  g.run(13000)
  phase(g, s, "play")
  local m = match(s)
  g.ask("join", {room = 1}, "s2")
  g.ask("leave", {}, "s2")
  g.ask("join", {room = 1}, "s3")
  m.r:finish()
  test.ok(g.run(60000, nil, function() return m.round == 2 and m.phase == "play" end))
  test.eq(here(m, false), 2)
  test.ok(here(m, false) + here(m, true) <= 8, "more than eight")
  clean(g, s)
end)
test("every message fits into 4096 bytes: long names, AI players, a line, every state", function(s)
  local g = new(s, {config = {limits = {all = {max = 16, fill = 16}}, ai = {most_per_match = 15}}})
  local name = ("\u{416}"):rep(23)
  for i = 1, 9 do g.join("s" .. i, {name = name}) end
  local function size(v)
    if type(v) == "table" then local n = 2; for k, x in pairs(v) do n = n + (type(k) == "number" and 1 or #k + 4) + size(x) end return n end
    return type(v) == "string" and #v + 2 or #tostring(v)
  end
  local function look(what) local v = size(g.ask("state", {}, "s1")); test.ok(v < 4000, v .. " bytes: " .. what) end
  local code = g.ask("create", {game = "vote"}, "s1").room.code
  for i = 2, 8 do g.ask("join", {code = code}, "s" .. i) end
  look("lobby")
  g.ask("start", {}, "s1")
  look("vote")
  for i = 1, 8 do g.ask("ready", {on = true}, "s" .. i) end
  g.run(3500)
  phase(g, s, "play")
  look("playing")
  hurry(g, s, match(s))
  look("results")
  for _, m in ipairs(s:messages({})) do test.ok(size(m.data or {}) < 4000, m.name) end
  clean(g, s)
end)
