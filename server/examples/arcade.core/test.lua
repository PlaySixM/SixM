-- Tests of arcade.core: sixm-server --test-resource server/examples/arcade.core
-- More of them: --test test/stages.lua (every stage, many seeds), test/chaos.lua (whole matches with trouble in them) and, with a
-- plain Lua because it takes minutes, test/balance.lua (the table to balance with).
local P = dofile("test/play.lua")
local R = P.R
local function many(g, n) for i = 1, n do g.join("s" .. i) end end
local function engine(s) return s.env.require("match") end
local function match(s) local _, m = next(engine(s).matches); return m end
local function to_phase(g, s, phase, ms) test.ok(g.run(ms or 60000, nil, function() local m = match(s); return m and m.phase == phase end), "no match in phase " .. phase) end
-- The one message of this name a page got last.
local function last_event(s, name, session)
  local got
  for _, m in ipairs(s:messages({name = "arcade.core." .. name})) do if m.to == session or m.session == session then got = m.data end end
  return got
end
local function errors(s) for _, l in ipairs(s.logs) do if l.level == "error" or l.level == "warn" then return l.text end end end

test("quick play: alone one waits, with a second player the vote starts, and what has most votes is played", function(s)
  local g = R.new(s)
  many(g, 3)
  local r = g.ask("quick", {}, "s1")
  test.eq({r.room.state, r.room.need, r.room.kind}, {"waiting", 1, "quick"})
  r = g.ask("quick", {}, "s2")
  test.eq({r.room.state, r.room.id, #r.room.players, #r.room.vote.choices}, {"vote", 1, 2, 4})
  test.ok(r.room.in_ms > 19000 and r.room.in_ms <= 20000)
  local kinds = {}
  for _, c in ipairs(r.room.vote.choices) do kinds[s.env.require("games." .. c.game).category] = true end
  local n = 0
  for _ in pairs(kinds) do n = n + 1 end
  test.eq(n, 4, "four different kinds of game")
  g.ask("quick", {}, "s3")
  local want = r.room.vote.choices[3].game
  g.ask("vote", {game = want}, "s1")
  g.ask("vote", {game = want}, "s2")
  test.eq(g.room("s1").state, "vote", "one has not voted")
  test.eq(select(2, g.ask("vote", {game = "nonsense"}, "s3")).code, "invalid")
  r = g.ask("vote", {game = r.room.vote.choices[1].game}, "s3")   -- all have: at once
  test.eq({r.room.state, r.room.game.id}, {"loading", want})
  test.eq(errors(s), nil)
end)

test("the menu comes up by itself: after coming, and when there is a vote, a lobby that counts down or results", function(s)
  local g = R.new(s)
  local function opened(session)
    local n = 0
    for _, m in ipairs(s:messages({name = "online.page.open"})) do if (m.to or m.session) == session and m.data.page == "arcade" then n = n + 1 end end
    return n
  end
  many(g, 3)
  test.eq(opened("s1"), 0, "not while the world still loads")
  g.ask("quick", {}, "s1")
  g.run(6500)
  test.eq({opened("s1"), opened("s3")}, {1, 1}, "once on the way in, and not again by the welcome")
  g.ask("quick", {}, "s2")
  test.eq({opened("s1"), opened("s2"), opened("s3")}, {2, 2, 1}, "the one who waited walking around sees the vote")
end)

test("a vote without votes ends by itself", function(s)
  local g = R.new(s)
  many(g, 2)
  g.ask("quick", {}, "s1"); g.ask("quick", {}, "s2")
  g.run(20500)
  test.eq(g.room("s1").state, "loading")
end)

test("a picked game: waits for a second player, counts down, starts at once when all are ready", function(s)
  local g = R.new(s)
  many(g, 4)
  test.eq({g.ask("pick", {game = "ringout"}, "s1").room.state, g.room("s1").need}, {"lobby", 1})
  g.ask("pick", {game = "ringout"}, "s2")
  test.eq(#g.room("s1").players, 2)
  test.ok(g.room("s1").in_ms > 15000)
  g.ask("ready", {on = true}, "s1")
  test.eq(g.room("s1").state, "lobby")
  g.ask("ready", {on = false}, "s1"); g.ask("ready", {on = true}, "s2")
  test.eq(g.room("s1").state, "lobby")
  g.ask("ready", {on = true}, "s1")
  test.eq(g.room("s1").state, "loading")
  -- Whoever picks the same game now gets a room of their own, and the quick player goes there.
  test.eq(g.ask("pick", {game = "ringout"}, "s3").room.id, 2)
  test.eq(g.ask("quick", {}, "s4").room.id, 2)
  test.eq(select(2, g.ask("pick", {game = "nothing"}, "s4")).code, "busy")
  g.ask("leave", {}, "s4")
  test.eq(select(2, g.ask("pick", {game = "nothing"}, "s4")).code, "not_found")
end)

test("a private match: the code, the host's settings, start, and the host goes on to the next one", function(s)
  local g = R.new(s)
  many(g, 4)
  local r = g.ask("create", {game = "trapdoor", rounds = 1, max = 3}, "s1").room
  test.eq({r.kind, r.state, r.host, r.max, r.settings.game, r.settings.rounds, r.can_start}, {"private", "lobby", 1, 3, "trapdoor", 1, nil})
  test.ok(r.code:match("^[B-Z][B-Z][B-Z][B-Z]$"))
  test.eq(#g.ask("state", {}, "s2").open, 0, "nobody sees it in the list")
  test.eq(select(2, g.ask("join", {room = r.id}, "s2")).code, "not_found")
  test.eq(select(2, g.ask("start", {}, "s1")).code, "need_players")
  g.ask("join", {code = " " .. r.code:lower() .. " "}, "s2")
  g.ask("join", {code = r.code}, "s3")
  test.eq(select(2, g.ask("join", {code = r.code}, "s4")).code, "full")
  test.eq(select(2, g.ask("settings", {max = 8}, "s2")).code, "not_host")
  test.eq(select(2, g.ask("settings", {max = 2}, "s1")).code, "full")
  test.eq(g.ask("settings", {rounds = 2}, "s1").room.settings.rounds, 2)
  test.eq(select(2, g.ask("start", {}, "s2")).code, "not_host")
  g.ask("leave", {}, "s1")
  test.eq({g.room("s2").host, g.room("s2").can_start}, {2, true})
  g.ask("start", {}, "s2")
  test.eq(match(s).rounds, 2)
  test.eq(select(2, g.ask("settings", {rounds = 3}, "s2")).code, "not_now")
end)

test("a code cannot be tried out: after ten wrong ones it is a minute's rest", function(s)
  local g = R.new(s)
  many(g, 1)
  for _ = 1, 10 do test.eq(select(2, g.ask("join", {code = "BBBB"}, "s1")).code, "not_found") end
  test.eq(select(2, g.ask("join", {code = "BBBB"}, "s1")).code, "too_fast")
  s:advance(61000)
  test.eq(select(2, g.ask("join", {code = "BBBB"}, "s1")).code, "not_found")
end)

test("a party: invited, joined, taken along, together in one team, and out again", function(s)
  local g = R.new(s)
  many(g, 6)
  g.ask("party_invite", {pid = 2}, "s1")
  test.eq(last_event(s, "invite", "s2").name, "P1")
  test.eq(g.ask("state", {}, "s2").invites[1].from, 1)
  test.eq(select(2, g.ask("party_answer", {from = 3, yes = true}, "s2")).code, "not_found")
  test.eq(#g.ask("party_answer", {from = 1, yes = true}, "s2").party.members, 2)
  test.eq(select(2, g.ask("party_invite", {pid = 3}, "s2")).code, "not_host")
  g.ask("party_invite", {pid = 3}, "s1")
  test.eq(g.ask("party_answer", {from = 1, yes = false}, "s3").party, nil)
  g.ask("pick", {game = "clash"}, "s1")
  test.eq({g.room("s2").id, g.room("s3")}, {1, nil})
  for i = 3, 6 do g.ask("pick", {game = "clash"}, "s" .. i) end
  for i = 1, 6 do g.ask("ready", {on = true}, "s" .. i) end
  local m = match(s)
  test.eq(m.by.s1.team, m.by.s2.team)
  local size = {0, 0}
  for _, p in ipairs(m.list) do size[p.team] = size[p.team] + 1 end
  test.eq(size, {3, 3})
  g.ask("party_leave", {}, "s1")
  test.eq({g.ask("state", {}, "s2").party, g.ask("state", {}, "s1").party}, {})
end)

test("an invitation ends after a minute, and the leader can put somebody out", function(s)
  local g = R.new(s)
  many(g, 3)
  g.ask("party_invite", {pid = 2}, "s1")
  s:advance(60500)
  test.eq(select(2, g.ask("party_answer", {from = 1, yes = true}, "s2")).code, "not_found")
  g.ask("party_invite", {pid = 2}, "s1"); g.ask("party_answer", {from = 1, yes = true}, "s2")
  g.ask("party_invite", {pid = 3}, "s1"); g.ask("party_answer", {from = 1, yes = true}, "s3")
  test.eq(select(2, g.ask("party_kick", {pid = 3}, "s2")).code, "not_host")
  test.eq(#g.ask("party_kick", {pid = 3}, "s1").party.members, 2)
  test.eq(g.ask("state", {}, "s3").party, nil)
  g.drop("s1")
  test.eq(g.ask("state", {}, "s2").party, nil, "alone is no party")
end)

test("a match: loading, 3-2-1 with everybody held, rounds, points, places, and the next vote", function(s)
  local g = R.new(s, {game = "trapdoor"})
  many(g, 3)
  for i = 1, 3 do g.ask("quick", {}, "s" .. i) end
  g.run(20500)
  local w = g.w
  test.eq(g.room("s1").state, "loading")
  for _, b in ipairs(w.order) do test.ok(b.arena and b.frozen == -1) end
  to_phase(g, s, "count")
  test.ok(w.bots.s1.hud.count and w.bots.s1.frozen == -1)
  to_phase(g, s, "play")
  test.eq({w.bots.s1.frozen, g.room("s1").state, g.room("s1").round, g.room("s1").rounds}, {nil, "playing", 1, 3})
  test.ok(g.run(300000, R.bots.trapdoor, function() return not match(s) end))
  local r = g.room("s1")
  test.eq({r.state, #r.results, r.results[1].place, r.results[3].place}, {"results", 3, 1, 3})
  local sum = 0
  for i, e in ipairs(r.results) do sum = sum + e.points; test.ok(i == 1 or e.points <= r.results[i - 1].points) end
  test.eq(sum, 3 * (10 + 7 + 5))
  g.run(12500)
  test.eq({g.room("s1").state, #g.room("s1").players, w.bots.s1.arena ~= nil}, {"vote", 3, true})
  test.eq({errors(s), w.bad[1]}, {})
end)

test("numbers are kept for each player: played, won and the best result", function(s)
  local g = R.new(s, {game = "ladder"})
  many(g, 2)
  s:store_set("p:a1", {played = 4, won = 2, games = {ladder = {p = 4, w = 2, b = 1}}})
  for i = 1, 2 do g.ask("pick", {game = "ladder"}, "s" .. i) end
  for i = 1, 2 do g.ask("ready", {on = true}, "s" .. i) end
  test.ok(g.run(300000, R.bots.ladder, function() return not match(s) end))
  local first = g.room("s1").results[1].pid
  local a, b = s:store_get("p:a1"), s:store_get("p:a2")
  test.eq({a.played, b.played, (a.won or 0) + (b.won or 0)}, {5, 1, 3})
  test.eq((first == 1 and a or b).games.ladder.b, 5, "all five steps")
  local st = g.ask("stats", {}, "s1")
  test.eq({st.played, st.games[1].id, st.games[1].played, st.games[1].name}, {5, "ladder", 5, "Gun Ladder"})
end)

test("the Tour: five different games in a row, one table, a winner, and then a new lobby", function(s)
  local g = R.new(s)
  many(g, 3)
  test.eq(g.ask("tour", {}, "s1").room.kind, "tour")
  g.ask("tour", {}, "s2"); g.ask("tour", {}, "s3")
  for i = 1, 3 do g.ask("ready", {on = true}, "s" .. i) end
  local seen, legs = {}, 0
  for leg = 1, 5 do
    local m = match(s)
    test.ok(m, "game " .. leg .. " did not begin")
    test.ok(not seen[m.def.id], m.def.id .. " twice")
    test.ok(m.rounds <= 2)
    seen[m.def.id], legs = true, leg
    test.eq(g.room("s2").tour.leg, leg)
    local id = m.def.id
    test.ok(g.run(400000, function(w, a, b) return R.bots[id](w, a, b) end, function() return match(s) ~= m end), id .. " did not end")
    local r = g.room("s1")
    if leg < 5 then test.eq({r.state, r.tour.final}, {"results", nil}); g.run(12500)
    else
      test.eq({r.state, r.tour.final, #r.tour.rows, #r.tour.games}, {"results", true, 3, 5})
      test.ok(r.tour.rows[1].points >= r.tour.rows[2].points and r.tour.rows[2].points >= r.tour.rows[3].points)
      test.eq(s:store_get("p:a" .. r.tour.rows[1].pid).tours_won, 1)
    end
  end
  g.run(19000)
  test.eq({g.room("s1").state, g.room("s1").tour, g.room("s1").kind}, {"lobby", nil, "tour"})
  test.eq({errors(s), g.w.bad[1]}, {})
end)

test("somebody quits: the others go on, the places count it last, and with one left it ends at once", function(s)
  local g = R.new(s, {game = "paint"})
  many(g, 3)
  for i = 1, 3 do g.ask("pick", {game = "paint"}, "s" .. i) end
  for i = 1, 3 do g.ask("ready", {on = true}, "s" .. i) end
  to_phase(g, s, "play")
  g.run(3000, R.bots.paint)
  g.ask("leave", {}, "s1")
  test.eq({g.w.bots.s1.arena, g.room("s1"), #g.room("s2").players, match(s).phase}, {nil, nil, 2, "play"})
  g.run(2000, R.bots.paint)
  g.ask("leave", {}, "s2")
  test.ok(g.run(6000, R.bots.paint, function() return not match(s) end), "nobody plays alone")
  local r = g.room("s3").results
  test.eq({r[1].pid, r[2].pid, r[3].pid, r[2].gone, r[3].gone}, {3, 2, 1, true, true})
  test.eq({s:store_get("p:a3").won, s:store_get("p:a2").won}, {1, nil})
end)

test("a lost connection: the place is kept, coming back goes on with the points, too late is too late", function(s)
  local g = R.new(s, {game = "paint"})
  many(g, 3)
  for i = 1, 3 do g.ask("pick", {game = "paint"}, "s" .. i) end
  for i = 1, 3 do g.ask("ready", {on = true}, "s" .. i) end
  to_phase(g, s, "pause", 120000)
  local had = match(s).by.s1.points
  test.ok(had > 0)
  g.drop("s1")
  g.run(1000)
  local away
  for _, p in ipairs(g.room("s2").players) do if p.away then away = p.name end end
  test.eq(away, "P1")
  g.join("s1")
  test.eq(g.ask("state", {}, "s1").back.name, "Paint Run")
  test.eq(g.ask("rejoin", {}, "s1").room.state, "playing")
  test.eq({match(s).by.s1.points, #match(s).list}, {had, 3})
  test.ok(g.run(20000, R.bots.paint, function() return match(s).by.s1.alive end), "plays in the next round")
  g.drop("s1")
  g.run(121000)
  g.join("s1")
  test.eq({g.ask("state", {}, "s1").back, select(2, g.ask("rejoin", {}, "s1")).code}, {nil, "not_found"})
  test.eq({errors(s), g.w.bad[1]}, {})
end)

test("a connection that comes back by itself goes straight into the match again", function(s)
  local g = R.new(s, {game = "paint"})
  many(g, 3)
  for i = 1, 3 do g.ask("pick", {game = "paint"}, "s" .. i) end
  for i = 1, 3 do g.ask("ready", {on = true}, "s" .. i) end
  to_phase(g, s, "play")
  g.drop("s2")
  g.run(4000, R.bots.paint)
  g.join("s2", {resumed = true, name = "P2"})
  g.run(500)
  test.ok(g.w.bots.s2.arena and g.room("s2").id == 1)
end)

test("coming late: one watches, plays from the next round on, and is told so", function(s)
  local g = R.new(s, {game = "paint"})
  many(g, 3)
  for i = 1, 2 do g.ask("pick", {game = "paint"}, "s" .. i) end
  for i = 1, 2 do g.ask("ready", {on = true}, "s" .. i) end
  to_phase(g, s, "play")
  local open = g.ask("state", {}, "s3").open
  test.eq({#open, open[1].watch, open[1].game}, {1, true, "paint"})
  g.ask("join", {room = open[1].room}, "s3")
  test.eq({match(s).by.s3.alive, g.w.bots.s3.spectating}, {false, true})
  test.ok(g.w.bots.s3.hud.banner.text:find("next round"))
  test.ok(g.run(120000, R.bots.paint, function() return match(s).round == 2 end))
  test.eq({match(s).by.s3.alive, g.w.bots.s3.spectating}, {true, nil})
end)

test("who does nothing for two matches is put back into the world, and the others play on", function(s)
  local g = R.new(s, {game = "ringout", config = {results_s = 3}})
  many(g, 3)
  g.w.bots.s2.idle = true
  g.w.bots.s2.wants_shove = false
  for i = 1, 3 do g.ask("pick", {game = "ringout"}, "s" .. i) end
  local left = g.run(900000, function(w, a, b) b.wants_shove = false; R.bots.ringout(w, a, b); b.wants_shove = false end, function() return #s:messages({name = "online.notify"}) > 0 end)
  test.ok(left)
  test.eq({g.room("s2"), #g.room("s1").players}, {nil, 2})
end)

test("everybody gone: the room and its arena are closed; one left waits for others without an arena", function(s)
  local g = R.new(s, {game = "trapdoor"})
  many(g, 2)
  for i = 1, 2 do g.ask("pick", {game = "trapdoor"}, "s" .. i) end
  for i = 1, 2 do g.ask("ready", {on = true}, "s" .. i) end
  to_phase(g, s, "play")
  g.ask("leave", {}, "s1")
  g.run(20000)
  test.eq({g.room("s2").state, next(g.w.arenas), g.w.bots.s2.arena}, {"lobby", nil, nil})
  g.ask("leave", {}, "s2")
  test.eq(#g.ask("state", {}, "s1").open, 0)
  g.run(3000)
  test.eq(#s.timers, 0, "no timer runs when nothing happens")
end)

test("the resource stops: every arena is closed, so everybody is back in the world", function(s)
  local g = R.new(s, {game = "ladder"})
  many(g, 4)
  for i = 1, 4 do g.ask("pick", {game = "ladder"}, "s" .. i) end
  for i = 1, 4 do g.ask("ready", {on = true}, "s" .. i) end
  to_phase(g, s, "play")
  s:emit("resource.stop", {id = "arcade.core"})
  test.eq(next(g.w.arenas), nil)
  for i = 1, 4 do test.eq({g.w.bots["s" .. i].arena, g.w.bots["s" .. i].weapons}, {}) end
end)

test("the engine takes somebody out (story mode, a closed arena): the match and the page know it", function(s)
  local g = R.new(s, {game = "paint"})
  many(g, 3)
  for i = 1, 3 do g.ask("pick", {game = "paint"}, "s" .. i) end
  for i = 1, 3 do g.ask("ready", {on = true}, "s" .. i) end
  to_phase(g, s, "play")
  local a = g.w.bots.s3.arena
  g.w:exit("s3")
  s:emit("arena.left", {arena = a, session = "s3", reason = "left"}, "sixm")
  test.eq({g.room("s3"), #g.room("s1").players}, {nil, 2})
  -- The same said by another resource means nothing.
  s:emit("arena.left", {arena = a, session = "s1", reason = "left"}, "somebody.else")
  test.eq(#g.room("s1").players, 2)
end)

test("a game that is too old for arenas is told so and never sent into one", function(s)
  local g = R.new(s)
  many(g, 2)
  g.w.unsupported.s1 = true
  test.eq(g.ask("state", {}, "s1").supported, false)
  for _, m in ipairs({"quick", "tour", "create"}) do test.eq(select(2, g.ask(m, {}, "s1")).code, "unsupported") end
end)

test("a server without arenas: the page says so and nothing breaks", function(s)
  s:player({session = "s1", name = "P1", character_id = "c1", account_id = "a1"})
  s:emit("session.character_activated", {session = "s1", character_id = "c1", account_id = "a1", name = "P1"})
  test.eq(s:ui("arcade.core.state", {}, "s1").result.supported, false)
  s:advance(300)
  test.eq(s:ui("arcade.core.quick", {}, "s1").code, "unsupported")
end)

test("no arena is free: everybody is told and nobody is stuck in a room", function(s)
  local g = R.new(s)
  s:stub("arena.open", function() error("too many arenas", 0) end, "sixm.arena")
  many(g, 2)
  for i = 1, 2 do g.ask("pick", {game = "trapdoor"}, "s" .. i) end
  for i = 1, 2 do g.ask("ready", {on = true}, "s" .. i) end
  test.eq({g.room("s1"), g.room("s2")}, {})
  test.ok(#s:messages({name = "online.notify"}) == 2)
end)

test("a game with a mistake in it: three of them and the match is closed, the room lives on", function(s)
  local g = R.new(s, {game = "paint"})
  many(g, 2)
  s:start()
  s.env.require("games.paint").tick = function() error("a mistake") end
  for i = 1, 2 do g.ask("pick", {game = "paint"}, "s" .. i) end
  for i = 1, 2 do g.ask("ready", {on = true}, "s" .. i) end
  to_phase(g, s, "play")
  test.ok(g.run(3000, nil, function() return not match(s) end))
  test.eq({g.room("s1").state, #g.room("s1").results}, {"results", 0})
  test.eq(s:store_get("p:a1"), nil, "a broken match is in nobody's numbers")
  g.run(13000)
  test.eq(g.room("s1").state, "lobby")
end)

test("a call the server cuts off for taking too long does not stop the match for good", function(s)
  local g = R.new(s, {game = "paint"})
  many(g, 2)
  for i = 1, 2 do g.ask("pick", {game = "paint"}, "s" .. i) end
  for i = 1, 2 do g.ask("ready", {on = true}, "s" .. i) end
  to_phase(g, s, "play")
  s:cut("arena.set", 1)
  g.run(2000, R.bots.paint)
  local m = match(s)
  test.ok(m and m.phase == "play" and m.faults <= 1, "faults " .. tostring(m and m.faults))
  test.ok(g.run(200000, R.bots.paint, function() return not match(s) end))
end)

test("cut off right at the beginning of a match: the room is closed, nobody waits for ever", function(s)
  local g = R.new(s, {game = "paint"})
  many(g, 2)
  for i = 1, 2 do g.ask("pick", {game = "paint"}, "s" .. i) end
  g.ask("ready", {on = true}, "s1")
  s:cut("arena.build", 1)
  s:advance(260)
  s:ui("arcade.core.ready", {on = true}, "s2")
  g.run(30000)
  local r = g.room("s1")
  test.ok(not r or r.state ~= "loading", "still loading")
end)

test("every message to a page fits into 4096 bytes, with 12 long names and in every state", function(s)
  local g = R.new(s, {game = "trapdoor"})
  local name = "\u{416}\u{416}\u{416}\u{416}\u{416}\u{416}\u{416}\u{416}\u{416}\u{416}\u{416}\u{416}\u{416}\u{416}\u{416}\u{416}\u{416}\u{416}\u{416}\u{416}\u{416}\u{416}\u{416}"
  for i = 1, 12 do g.join("s" .. i, {name = name}) end
  local function size(v)
    if type(v) == "table" then local n = 2; for k, x in pairs(v) do n = n + (type(k) == "number" and 1 or #k + 4) + size(x) end return n end
    return type(v) == "string" and #v + 2 or #tostring(v)
  end
  local most = 0
  local function look() local v = size(g.ask("state", {}, "s12")); most = math.max(most, v); test.ok(v < 4000, v .. " bytes in " .. tostring((g.room("s12") or {}).state)) end
  for i = 2, 8 do g.ask("party_invite", {pid = i}, "s1"); g.ask("party_answer", {from = 1, yes = true}, "s" .. i) end
  for i = 9, 12 do g.ask("tour", {}, "s" .. i) end
  g.ask("tour", {}, "s1")
  test.eq(#g.room("s1").players, 12)
  look()
  for i = 1, 12 do g.ask("ready", {on = true}, "s" .. i) end
  look()
  to_phase(g, s, "play")
  look()
  test.ok(g.run(200000, R.bots.trapdoor, function() return not match(s) end))
  look()
  for page = 1, 4 do test.ok(size(g.ask("games", {page = page}, "s1")) < 4000) end
  test.ok(size(g.ask("players", {}, "s1")) < 4000)
  for _, m in ipairs(s:messages({})) do test.ok(size(m.data or m.payload or {}) < 4000) end
end)

test("the games: all thirty are there, each with a name and one short rule, and every word has its text", function(s)
  local g = R.new(s)
  many(g, 2)
  local seen = 0
  for page = 1, 4 do
    local r = g.ask("games", {page = page}, "s1")
    test.eq(r.pages, 4)
    for _, x in ipairs(r.games) do
      seen = seen + 1
      test.ok(#x.name <= 20 and #x.rule <= 120 and x.playable and x.min == 2 and x.max >= 8 and x.max <= 12 and x.minutes >= 1 and x.minutes <= 6, x.id)
    end
  end
  test.eq(seen, 30)
  -- Each r:say("...") in the code names a text that exists.
  local T = s.env.require("texts")
  local files = {"common.lua", "match.lua"}
  for _, id in ipairs(P.GAMES) do files[#files + 1] = "games/" .. id .. ".lua" end
  for _, f in ipairs(files) do
    local own = T.games[f:match("games/(.*)%.lua") or ""] or {}
    for key in s.env.msix.files.read(f):gmatch(':say%("([a-z_]+)"') do test.ok(own[key] or T.core[key], f .. ": no text '" .. key .. "'") end
  end
end)

test("other words from the configuration, and a game that is not there is left out", function(s)
  local g = R.new(s, {config = {games = {"trapdoor", "no_such_game", "quiz"}, texts = {games = {trapdoor = {name = "Falltuer"}}, core = {no_room = "Kein Spiel"}}}})
  many(g, 1)
  local r = g.ask("games", {}, "s1")
  test.eq({#r.games, r.games[1].name, r.games[2].name}, {2, "Falltuer", "Drop Quiz"})
  test.eq(select(2, g.ask("ready", {}, "s1")).message, "Kein Spiel")
end)

test("the command: opens the page, goes into a game, joins, leaves, and says what is wrong", function(s)
  local g = R.new(s)
  many(g, 2)
  s:command("arcade", {"s1"})
  test.eq(s:messages({name = "online.page.open"})[1].data.page, "arcade")
  s:command("arcade", {"s1", "glass"})
  test.eq(g.room("s1").game.id, "glass")
  s:command("arcade", {"s1", "leave"})
  test.eq(g.room("s1"), nil)
  s:command("arcade", {"s1", "nothing"})
  s:command("arcade", {"nobody", "quick"})
  test.eq(g.room("s1"), nil)
end)

-- Four players in a game of falling, at the moment when it runs.
local function falling(s, id)
  local g = R.new(s, {game = id})
  many(g, 4)
  for i = 1, 4 do g.ask("pick", {game = id}, "s" .. i) end
  for i = 1, 4 do g.ask("ready", {on = true}, "s" .. i) end
  to_phase(g, s, "play")
  g.run(1000)
  local a = g.w.bots.s1.arena
  return g, match(s), function(name, i, more) local e = {arena = a, session = "s" .. i}; for k, v in pairs(more or {}) do e[k] = v end; s:emit("arena." .. name, e, "sixm") end
end
local function placed(m) local t = {}; for p, place in pairs(m.r.place) do t[p.pid] = place end return t end

test("places: the moment decides, then the plates, and who is still equal shares the place and gets its points", function(s)
  local g, m, tell = falling(s, "trapdoor")
  for i = 1, 4 do m.by["s" .. i].plates, m.by["s" .. i].trod = 0, nil end
  for piece = 1, 3 do tell("step", 1, {piece = 600 + piece}); tell("step", 2, {piece = 600 + piece}); tell("step", 2, {piece = 600 + piece}) end   -- the same plate twice counts once
  tell("step", 3, {piece = 601})
  s:advance(7); tell("fell", 4)          -- a little before the others
  s:advance(3); for i = 1, 3 do tell("fell", i) end
  tell("fell", 1)
  g.run(200)
  test.eq(m.phase, "pause")
  test.eq(placed(m), {1, 1, 3, 4})
  test.eq({m.by.s1.points, m.by.s2.points, m.by.s3.points, m.by.s4.points, m.log[1].shared}, {10, 10, 5, 3, 2})
  test.eq({g.w.bots.s1.hud.banner.title, g.w.bots.s3.hud.banner.title}, {"You share first place!", "P1 and P2 win"})
end)

test("results: equal points and an equal last round share the place, also in the table of the Tour, and both have won", function(s)
  local g, m, tell = falling(s, "gaps")
  for round = 1, 2 do
    if round == 2 then test.ok(g.run(60000, nil, function() return m.phase == "play" and m.round == 2 end)); g.run(1000) end
    for i = 1, 4 do tell("fell", i) end
    g.run(200)
  end
  test.ok(g.run(20000, nil, function() return not match(s) end))
  local r = g.room("s1").results
  test.eq({r[1].place, r[2].place, r[3].place, r[4].place, r[1].points, r[4].points}, {1, 1, 1, 1, 20, 20})
  for i = 1, 4 do test.eq(s:store_get("p:a" .. i).won, 1) end
end)

for _, id in ipairs({"ladder", "trapdoor"}) do
  test("back after a lost connection in " .. id .. ": " .. (id == "ladder" and "on with the same points" or "a fall is the end there, so watching until the next round"), function(s)
    local g, m, tell = falling(s, id)
    if id == "ladder" then tell("died", 2, {killer = "s1"}); tell("died", 3, {killer = "s1"}) end
    local had = m.by.s1.score
    g.drop("s1")
    test.eq({m.by.s1.here, m.by.s1.alive}, {false, false})
    g.run(500)
    g.join("s1")
    g.ask("rejoin", {}, "s1")
    test.eq({m.by.s1.here, m.by.s1.alive}, {true, false}, "not before their game has built the stage")
    g.run(2500)
    test.eq({m.by.s1.alive, m.by.s1.score, g.w.bots.s1.spectating == nil}, {id == "ladder", had, id == "ladder"})
    if id == "ladder" then test.ok(had == 2 and #g.w.bots.s1.weapons > 0) end
  end)
end

test("a fall over the wall or a death that is no part of the game never ends a round for somebody in a game of points", function(s)
  local g, m, tell = falling(s, "ladder")
  for _, id in ipairs(P.GAMES) do
    local def = s.env.require("games." .. id)
    if (def.rank or "up") ~= "up" and id ~= "tilt" then test.ok(def.fell, id .. " has no way back after a fall") end
  end
  tell("fell", 1)
  g.run(1500)
  test.eq({m.by.s1.alive, m.by.s1.down}, {true, nil})
end)

-- The server takes nobody up again by itself: whoever is dead has to be placed, whenever it happened.
for _, id in ipairs({"ladder", "clash", "outbreak"}) do
  test("shot right after having been placed, in " .. id .. ": it counts, and one is placed again", function(s)
    local g, m, tell = falling(s, id)
    local by = 1
    for i = 2, 4 do if m.by["s" .. i].team ~= m.by.s1.team then by = i end end
    local function killed() tell("died", 1, {killer = "s" .. (by == 1 and 2 or by)}) end
    killed()
    test.ok(g.run(5000, nil, function() return not m.by.s1.down end))
    g.run(500)
    test.ok(m.by.s1.safe > s.now_ms)
    local places = g.w.calls.place or 0
    killed()
    test.eq(m.by.s1.down, true)
    test.ok(g.run(5000, nil, function() return not m.by.s1.down end) and g.w.calls.place > places)
    -- A death nobody is to blame for, as soon: at once back, once; the next one counts.
    places = g.w.calls.place
    tell("died", 1)
    test.eq({m.by.s1.down, g.w.calls.place}, {nil, places + 1})
    tell("died", 1)
    test.eq(m.by.s1.down, true)
  end)
end
test("shot in the first moment of Last Stand's fight, or gone under right after GO: never left as neither in nor out", function(s)
  local g, m, tell = falling(s, "laststand")
  m.by.s1.safe, m.by.s2.safe = s.now_ms + 300, s.now_ms + 300
  tell("died", 1, {killer = "s3"})
  test.eq(m.by.s1.alive, false)
  local places = g.w.calls.place or 0
  tell("fell", 2)
  test.eq({m.by.s2.alive, g.w.calls.place}, {true, places + 1})
  tell("fell", 2)
  test.eq(m.by.s2.alive, false)
end)

for _, id in ipairs(P.GAMES) do
  test("somebody comes in the middle of " .. id .. " and only watches: nothing breaks", function(s)
    local g, m = falling(s, id)
    g.join("s5")
    g.ask("join", {room = g.room("s1").id}, "s5")
    test.eq({m.by.s5.here, m.by.s5.alive}, {true, false})
    g.run(3500)
    test.eq({m.faults, errors(s)}, {0})
  end)
end

test("Team Clash ends when a team has only people who watch", function(s)
  local g, m = falling(s, "clash")
  for _, p in ipairs(m.list) do if p.team == m.by.s1.team then p.alive = false end end
  g.run(1500)
  test.ok(m.phase ~= "play")
end)

-- Dead in the lobby, still loading, a held connection: the arena refuses them for a while.
local function refused(s, id, n)
  local real, no = R.world.n_enter, true
  R.world.n_enter = function(w, q) if q.session == "s2" and no then error("away: they are not in the world now", 0) end return real(w, q) end
  local g = R.new(s, {game = id})
  many(g, n)
  for i = 1, n do g.ask("pick", {game = id}, "s" .. i) end
  for i = 1, n do g.ask("ready", {on = true}, "s" .. i) end
  local function told() local k = 0; for _, m in ipairs(s:messages({name = "online.notify"})) do if (m.to or m.session) == "s2" and m.data.text:find("not ready") then k = k + 1 end end return k end
  return g, function() no = false end, told, function() R.world.n_enter = real end
end
test("the arena refuses somebody for two seconds: they play from the first round on", function(s)
  local g, let, told, back = refused(s, "ringout", 3)
  g.run(2000)
  let()
  to_phase(g, s, "play")
  back()
  local m = match(s)
  test.eq({#m.r.players, m.by.s2.alive, m.by.s2.inside, told()}, {3, true, true, 0})
end)
test("the arena refuses somebody for a whole round: they are told, stay in the match and play the next one", function(s)
  local g, let, told, back = refused(s, "ringout", 3)
  to_phase(g, s, "play")
  local m = match(s)
  test.eq({#m.r.players, m.by.s2.here, m.by.s2.alive, told()}, {2, true, false, 1})
  let()
  g.run(1500)
  test.eq({m.by.s2.inside, m.by.s2.alive, g.w.bots.s2.spectating ~= nil}, {true, false, true}, "in to watch, as soon as it can be")
  test.ok(g.run(120000, nil, function() return m.round == 2 and m.phase == "play" end))
  back()
  test.eq({#m.r.players, m.by.s2.alive, m.faults}, {3, true, 0})
end)
test("the arena refuses somebody at the start of Gun Ladder: they come into the running round", function(s)
  local g, let, _, back = refused(s, "ladder", 3)
  to_phase(g, s, "play")
  let()
  g.run(4000)
  back()
  local m = match(s)
  test.eq({#m.r.players, m.by.s2.alive, m.by.s2.down, #g.w.bots.s2.weapons}, {3, true, nil, 1})
end)

test("nobody is asked into a party again and again", function(s)
  local g = R.new(s)
  many(g, 2)
  local function told() local k = 0; for _, m in ipairs(s:messages({name = "online.notify"})) do if (m.to or m.session) == "s2" and m.data.text:find("party") then k = k + 1 end end return k end
  g.ask("party_invite", {pid = 2}, "s1")
  g.ask("party_kick", {pid = 2}, "s1")
  test.eq(select(2, g.ask("party_invite", {pid = 2}, "s1")).code, "too_fast")
  g.ask("party_leave", {}, "s1")
  test.eq({select(2, g.ask("party_invite", {pid = 2}, "s1")).code, told()}, {"too_fast", 1}, "a new party changes nothing")
  s:advance(60500)
  g.ask("party_invite", {pid = 2}, "s1")
  test.eq(told(), 2)
  g.ask("party_answer", {from = 1, yes = false}, "s2")
  s:advance(120000)
  test.eq({select(2, g.ask("party_invite", {pid = 2}, "s1")).code, told()}, {"too_fast", 2}, "a no holds for ten minutes")
  s:advance(500000)
  g.ask("party_invite", {pid = 2}, "s1")
  test.eq(told(), 3)
end)

test("the order of places: 1, 1, 3, 4, 4", function(s)
  local M = (function() s:start(); return s.env.require("match") end)()
  local l = {}
  for i, v in ipairs({5, 9, 9, 7, 5}) do l[i] = {pid = i, v = v} end
  local place = M.placed(l, function(a, b) if a.v ~= b.v then return a.v > b.v end end)
  local out = {}
  for i, p in ipairs(l) do out[i] = p.pid .. ":" .. place[p] end
  test.eq(out, {"2:1", "3:1", "4:3", "1:4", "5:4"})
end)

test("Last Stand: eight seconds without a weapon and without damage, then everybody has the same one", function(s)
  local g, m = falling(s, "laststand")
  local a = g.w.arenas[m.arena]
  test.eq({#g.w.bots.s1.weapons, a.rules.damage}, {0, "none"})
  g.run(6500)
  test.eq({#g.w.bots.s1.weapons, a.rules.damage}, {0, "none"})
  g.run(1000)
  test.eq({a.rules.damage, #g.w.bots.s1.weapons > 0, g.w.bots.s1.weapons[1].name == g.w.bots.s4.weapons[1].name}, {"all", true, true})
end)

for i, id in ipairs(P.GAMES) do
  test("a whole match of " .. id .. " with people who quit, fall twice and come back", function(s) P.match(s, {id = id, n = ({3, 5, 8, 2})[i % 4 + 1], seed = 40 + i, chaos = .06}) end)
end

test("Paint Run: the plate one starts on is one's own from GO", function(s)
  local g = R.new(s, {game = "paint"})
  many(g, 2)
  for i = 1, 2 do g.ask("pick", {game = "paint"}, "s" .. i) end
  for i = 1, 2 do g.ask("ready", {on = true}, "s" .. i) end
  to_phase(g, s, "play")
  local m = match(s)
  for _, p in ipairs(m.list) do test.eq(m.r.data.has[p], 1) end
end)

-- A match of one game with n players, right after GO.
local function playing(s, id, n)
  local g = R.new(s, {game = id})
  many(g, n)
  for i = 1, n do g.ask("pick", {game = id}, "s" .. i) end
  for i = 1, n do g.ask("ready", {on = true}, "s" .. i) end
  to_phase(g, s, "play")
  return g, match(s)
end
test("Pin Down: what one scored counts, not the place in a round; the last round is no better than the first", function(s)
  local g, m = playing(s, "pindown", 2)
  local score = {7, 7}
  for round = 1, 2 do
    local r = m.r
    for _, p in ipairs(r.players) do p.score = p.team == 1 and score[round] or 0 end
    r:finish()
    g.run(200)
    if round == 1 then g.run(30000, nil, function() return m.round == 2 and m.phase == "play" end) end
  end
  g.run(6000)
  test.eq({m.results[1].points, m.results[2].points, m.results[1].place}, {7, 7, 1})
end)
test("Swap Drive: at the swap one gets the next one's place and what is in that car", function(s)
  local g, m = playing(s, "swap", 3)
  local r = m.r
  g.run(1000)
  local a = r:alive()
  for i, p in ipairs(a) do p.d.load = i end
  local at = {}
  for i, p in ipairs(a) do at[i] = {g.w.bots[p.session].x, g.w.bots[p.session].y} end
  r.def.swap(r)
  for i, p in ipairs(a) do
    local k = i % 3 + 1
    local b = g.w.bots[p.session]
    test.eq({p.d.load, b.x, b.y}, {k, at[k][1], at[k][2]})
  end
  test.eq(errors(s), nil)
end)
test("Light Trails: somebody else's light is a point for them, one's own is not, and nothing counts before the light is on", function(s)
  local g, m = playing(s, "trails", 3)
  s:emit("arena.cut", {arena = m.arena, session = "s1", by = "s2"}, "sixm")
  test.eq(m.r:count(), 3)
  g.run(3200)
  s:emit("arena.cut", {arena = m.arena, session = "s1", by = "s2"}, "sixm")
  test.eq({m.r:count(), m.by.s2.score, m.by.s1.alive}, {2, 1, false})
  s:emit("arena.cut", {arena = m.arena, session = "s2", by = "s2"}, "sixm")
  test.eq({m.r:count(), m.by.s2.score, m.by.s3.score}, {1, 1, 0})
end)
test("Freeze Light: a line that hangs and then jumps once on red is not caught, running on is", function(s)
  local g, m = playing(s, "freeze", 2)
  local r = m.r
  g.run(12000, nil, function() return r.data.red and r:now() - r.data.since > r.def.GRACE + 100 end)
  local b, c = g.w.bots.s1, g.w.bots.s2
  b.y = b.y + 3
  for _ = 1, 4 do c.y = c.y + .7; g.run(200) end
  test.ok(not m.by.s1.d.caught and m.by.s2.d.caught, "s1 " .. tostring(m.by.s1.d.caught) .. ", s2 " .. tostring(m.by.s2.d.caught))
end)
test("Trap Master: the other key changes the lane once, that one blinks its full time, and then everything rests", function(s)
  local g, m = playing(s, "traps", 2)
  local r = m.r
  local G, w = r.def, g.w
  local master = r.players[1].team == 2 and r.players[1] or r.players[2]
  g.run(200)
  local function press(key) s:emit("arena.key", {arena = m.arena, session = master.session, key = key}, "sixm") end
  local line = r.stage.lines[r.stage.line_of[master.piece]]
  local a = w.arenas[m.arena]
  local function solid(lane) return w:solid(a.pieces[line.lanes[lane][1]]) end
  press("action")            -- the near lane: the right one
  g.run(G.WARN - 200)
  press("alt")               -- a feint
  g.run(G.WARN - 200)
  test.eq({solid(1), solid(2)}, {true, true}, "a second warning as long as the first")
  press("action")            -- only once
  g.run(300)
  test.eq({solid(1), solid(2)}, {false, true})
  g.run(G.OPEN)
  test.eq({solid(1), solid(2)}, {true, true})
  local falls = r.data.trap[1] and r.data.trap[1].falls or r.data.trap[r.stage.line_of[master.piece]].falls
  press("action")
  test.eq(r.data.trap[r.stage.line_of[master.piece]].falls, falls, "it rests")
  test.eq(errors(s), nil)
end)
test("Minefield: a scan shows the mines ahead to oneself only, for a moment, and not again at once", function(s)
  local g, m = playing(s, "minefield", 2)
  local r = m.r
  g.run(300)
  local p, b, o = m.by.s1, g.w.bots.s1, g.w.bots.s2
  local at = r.stage.at[p.piece]
  local function shown(q) local n = 0; for _ in pairs(q.own or {}) do n = n + 1 end return n end
  local want = #r.def.ahead(r.stage, r.data.seen, at.x, at.y)
  local function press() s:emit("arena.key", {arena = m.arena, session = "s1", key = "action"}, "sixm") end
  press()
  test.eq({shown(b), shown(o)}, {want, 0})
  local again = p.d.scan
  press()
  test.eq(p.d.scan, again)
  g.run(r.def.SHOW + 200)
  test.eq(shown(b), 0)
  test.eq(errors(s), nil)
end)
