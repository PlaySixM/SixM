-- Several real people in one match, at the moments that go wrong: who leaves with the case, the crown or the flag, who comes back,
-- who only watches, two at the same thing.
local X = dofile("test/mixed.lua")
local function still() end
local function at(G, i, x, y) local b = G.w.bots["s" .. i]; b.x, b.y, b.vx, b.vy, b.tx, b.ty = x, y, 0, 0, nil, nil end
local function run(G, ms) for _ = 1, ms // 50 do G.step(still) end end
local function back(G, q)   -- the same person with a new connection
  local n = G.person(.5)
  n.pid = q.pid
  return G.M.join(G.m, n)
end

test("the crown stays where its runner was when they lost the connection, and the next one who comes there has it", function(s)
  local G = X.start(s, {id = "crown", people = {.5, .5, .5}, seed = 3})
  test.ok(G.until_("play")); at(G, 1, 0, 0); at(G, 2, 9, 9); at(G, 3, -9, 9); run(G, 600)
  local d = G.m.r.data
  test.eq(d.p.pid, 1)
  at(G, 1, 6, -6); run(G, 300)
  G.drop(G.people[1])
  test.ok(not d.p and math.abs(d.lies.x - 6) < 1 and math.abs(d.lies.y + 6) < 1)
  at(G, 3, 6, -6); run(G, 400)
  test.eq(d.p.pid, 3)
  G.check()
end)

test("two reach the crown in the same tick: one has it, the nearer one", function(s)
  local G = X.start(s, {id = "crown", people = {.5, .5}, seed = 3})
  test.ok(G.until_("play")); at(G, 1, 1.5, 0); at(G, 2, -1, 0); run(G, 400)
  test.eq(G.m.r.data.p.pid, 2)
end)

test("two cars at one star in the same look: the nearer one has it, not the first in the list", function(s)
  local G = X.start(s, {id = "pickup", people = {.5, .5}, seed = 3})
  test.ok(G.until_("play")); run(G, 300)
  local r, a, b = G.m.r, G.m.by.s1, G.m.by.s2
  local star = r.stage.stars[2]
  r.stage.stars, r.poses = {star}, function() end
  a.x, a.y, a.z, b.x, b.y, b.z = star.x + 2.2, star.y, 0, star.x - .6, star.y, 0
  for _, e in ipairs({a, b}) do e.d.lx, e.d.ly, e.d.item = e.x, e.y, nil end
  G.def.tick(r, r:t())
  test.eq({a.d.item ~= nil, b.d.item ~= nil}, {false, true})
end)

test("Pickup Race: who started in front starts behind in the second round, also with somebody new", function(s)
  local G = X.start(s, {id = "pickup", people = {.5, .5, .5, .5, .5}, seed = 4, rounds = 2})
  test.ok(G.until_("play"))
  local first = {}
  for _, e in ipairs(G.m.r.players) do first[e.pid] = e.at.i end
  G.M.join(G.m, G.person(.5))
  G.drop(G.people[2])
  while G.m.round == 1 do G.step() end
  test.ok(G.until_("play"))
  local old, taken = {}, {}
  for _, e in ipairs(G.m.r.players) do
    test.ok(not taken[e.at.i], "two in one place")
    taken[e.at.i] = true
    if first[e.pid] then old[#old + 1] = e end
  end
  test.ok(#old >= 4)
  for _, a in ipairs(old) do for _, b in ipairs(old) do if first[a.pid] < first[b.pid] then test.ok(a.at.i > b.at.i, "still in front") end end end
end)

test("Pickup Race: equal points after two rounds: the shorter time in all is better, not the last round", function(s)
  local G = X.start(s, {id = "pickup", people = {.5, .5}, seed = 4, rounds = 2})
  local time = {{60000, 80000}, {70000, 61000}}   -- the first one wins by 20 s, then the other by 9 s
  for k = 1, 2 do
    test.ok(G.until_("play"))
    local r = G.m.r
    for i, e in ipairs({G.m.by.s1, G.m.by.s2}) do e.home = r.t0 + time[k][i] end
    r:finish()
    while G.m.phase == "play" do G.step(still) end
  end
  G.play()
  local place = {}
  for _, e in ipairs(G.m.results) do place[e.pid] = e.place end
  test.eq({G.m.by.s1.points == G.m.by.s2.points, place[1], place[2]}, {true, 1, 2})
end)

test("Tilt: who falls in the same tick as another gets nothing for them; a moment later they do", function(s)
  local G = X.start(s, {id = "tilt", people = {.5, .5, .5}, seed = 3})
  test.ok(G.until_("play")); run(G, 300)
  local r, a, b, c = G.m.r, G.m.by.s1, G.m.by.s2, G.m.by.s3
  r:out(a, "fell"); r:out(b, "fell")
  test.eq({a.score, b.score, c.score}, {0, 0, 4})
end)
test("Tilt: the last two together are equal", function(s)
  local G = X.start(s, {id = "tilt", people = {.5, .5, .5}, seed = 3, rounds = 1})
  test.ok(G.until_("play")); run(G, 300)
  local r, a, b, c = G.m.r, G.m.by.s1, G.m.by.s2, G.m.by.s3
  r:out(a, "fell"); run(G, 200)
  test.eq({a.score, b.score, c.score}, {0, 1, 1})
  r:out(b, "fell"); r:out(c, "fell")
  test.eq({b.score, c.score}, {1, 1})
  G.play()
  local place = {}
  for _, e in ipairs(G.m.results) do place[e.pid] = e.place end
  test.eq({place[1], place[2], place[3]}, {3, 1, 1})
end)

test("a case whose carrier leaves goes to the nearest one without, and everybody sees it there", function(s)
  local G = X.start(s, {id = "hotcase", people = {.5, .5, .5, .5, .5}, seed = 5})
  test.ok(G.until_("play")); run(G, 300)
  local r = G.m.r
  local c = r.data.cases[1]
  local gone = c.p
  G.drop(G.people[gone.pid])
  test.ok(c.p and c.p ~= gone and c.p.alive, "nobody has the case")
  local marks = 0
  for _, m in pairs(G.w.arenas[G.arena].marks) do if m.session == c.p.session then marks = marks + 1 end; test.ok(m.session ~= gone.session, "a mark on nobody") end
  test.eq(marks, 1)
  G.play(); G.check()
end)

test("the flag lies where its carrier left; who comes back in a second round goes to their own end, not to last round's", function(s)
  local G = X.start(s, {id = "flagrun", people = {.5, .5, .5, .5}, seed = 4})
  test.ok(G.until_("play")); at(G, 1, 0, 0); run(G, 400)
  local d = G.m.r.data
  test.eq(d.p.pid, 1)
  G.drop(G.people[1])
  test.ok(not d.p and d.lies)
  local e = back(G, G.people[1])
  run(G, 800)
  test.ok(e.alive, "not in again")
  -- A goal puts everybody at their end; for the one who came back that is an end of their own team too.
  local other
  for _, p in ipairs(G.m.r.players) do if p.team ~= e.team then other = p end end
  e.first_at = {x = 0, y = 999, z = 0}   -- what an earlier round left behind
  G.m.r:poses()
  d.p, d.at_ms, d.lies = other, s.now_ms, nil
  local goal = G.m.r.stage.ends[3 - other.team]
  local b = G.w.bots[other.session]
  b.x, b.y = goal.x, goal.y; run(G, 300)
  test.eq(d.flags[other.team], 1)
  test.ok(math.abs(G.w.bots[e.session].y) < 100, "put to a place of another round")
  test.ok(G.w.bots[e.session].y * G.m.r.stage.ends[e.team].y > 0, "at the other team's end")
end)

test("Outbreak: the first one leaves before it begins, somebody else is it; all of them leave later, it goes on or ends", function(s)
  local G = X.start(s, {id = "outbreak", people = {.5, .5, .5, .5}, seed = 6})
  test.ok(G.until_("count"))
  local function sick() local n, who = 0, nil; for _, p in ipairs(G.m.r.players) do if p.alive and p.here and p.team == 2 then n, who = n + 1, p end end return n, who end
  local _, first = sick()
  G.drop(first)
  test.ok(G.until_("play")); run(G, 100)
  local n, now = sick()
  test.eq(n, 1)
  G.drop(now); run(G, 100)
  n, now = sick()
  test.eq(n, 1, "nobody is after them")
  -- The last clean one alone with somebody who only watches: nothing left to play for.
  G.M.join(G.m, G.person(.5))
  G.drop(now); run(G, 200)
  test.eq(G.m.phase, "pause")
  G.check()
end)

test("who comes back sees their own goal and keys again", function(s)
  local G = X.start(s, {id = "traps", people = {.5, .5, .5}, seed = 7})
  test.ok(G.until_("play")); run(G, 200)
  local master
  for _, p in ipairs(G.m.r.players) do if p.team == 2 then master = p end end
  local was = G.w.bots[master.session].hud
  test.ok(was.keys and #was.keys == 2 and was.goal)
  if #G.m.r.players >= 3 then
    G.m.def.done = nil   -- one master only: the round would be over
    G.drop({session = master.session})
    local e = back(G, {pid = master.pid})
    run(G, 900)
    test.ok(e.alive)
    local hud = G.w.bots[e.session].hud
    test.eq({hud.goal and hud.goal.title, hud.keys and #hud.keys}, {was.goal.title, 2})
  end
end)

test("a shot, a push or a bump of somebody who only watches counts for nobody", function(s)
  local G = X.start(s, {id = "ladder", people = {.5, .5}, seed = 8})
  test.ok(G.until_("play")); run(G, 1500)
  local late = G.M.join(G.m, G.person(.5))
  run(G, 600)
  s:emit("arena.died", {arena = G.arena, session = "s1", killer = late.session}, "sixm")
  test.eq({late.score, G.m.r.def.top and G.m.by.s2.score}, {0, 0})
  G.check()
end)

test("Colour Call: who walks off the edge early watches the rest of the call, and is behind those who stayed longer", function(s)
  local G = X.start(s, {id = "callout", people = {.5, .5, .5, .5}, seed = 9})
  test.ok(G.until_("play")); run(G, 300)
  local e, b = G.m.by.s1, G.w.bots.s1
  s:emit("arena.fell", {arena = G.arena, session = "s1"}, "sixm")
  s:advance(1300); s:emit("arena.fell", {arena = G.arena, session = "s1"}, "sixm")
  local t = s.now_ms
  for _ = 1, 60 do G.step(); if e.down then break end end
  if e.down then
    run(G, 1700)
    test.ok(b.spectating, "falls into nothing until the call is over")
  else test.ok(not e.alive) end
  test.eq(G.m.r.data.fall_at, nil)
  test.ok(s.now_ms > t)
end)

for _, ping in ipairs({200, 400}) do
  test("six people with " .. ping .. " ms: every game to its end, nobody is out in the first four seconds by the line alone", function(s)
    local only = type(os) == "table" and os.getenv and os.getenv("ONLY")
    local id = only or ({[200] = "trapdoor", [400] = "beam"})[ping]
    local G = X.start(s, {id = id, people = {.6, .6, .6, .6, .6, .6}, seed = 10, ping = ping})
    local first
    G.play(function() local r = G.m.r; if not first and r.t0 and r.outs > 0 and G.m.phase == "play" then first = s.now_ms - r.t0 end end)
    G.check()
    test.ok(not first or first > 4000, id .. ": somebody was out after " .. tostring(first) .. " ms")
  end)
end

local PLAY = dofile("test/play.lua")
for _, id in ipairs(PLAY.GAMES) do
  test(id .. ": everybody starts at the end of their own team, no two on one spot", function(s)
    local list = {}
    for i = 1, 2 + (#id * 7) % ((PLAY.MAX[id] or 12) - 1) do list[i] = .5 end
    local G = X.start(s, {id = id, people = list, seed = #id})
    local seen = {}
    for _, e in ipairs(G.m.r.players) do
      test.ok(not e.at.team or e.at.team == e.team, e.name .. " of team " .. tostring(e.team) .. " starts at the end of team " .. tostring(e.at.team))
      test.ok(not seen[e.at], "two on one spot")
      seen[e.at] = true
    end
  end)
end
