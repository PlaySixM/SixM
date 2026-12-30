-- A crowd that does everything at once and in no order: Play, games, Tours, private matches, parties, leaving, crashing, coming back,
-- voting, changing settings. After every step: nobody is in two places, no room is too full, no arena or AI player is left behind.
local R = dofile("test/rig.lua")
local DONE = {}
local function crowd(s, o)
  local g = R.new(s, {seed = o.seed, queue = true, config = {results_s = 3, back_s = 20, idle_matches = 20, welcome_s = 0, queue = {max_matches = o.matches}, limits = o.limits, ai = {most_in_all = o.ai or 48, enabled = o.ai ~= 0}}})
  local w, x = g.w, o.seed * 7919 + 13
  local function rnd(n) x = x * 48271 % 2147483647; return x % n + 1 end
  local IDS = {"trapdoor", "paint", "quiz", "derby", "clash", "ladder"}
  local off, codes, done = {}, {}, {}
  for i = 1, o.n do g.join("s" .. i) end
  local M = s.env.require("match")
  local function ui(m, q, who) local r = s:ui("arcade.core." .. m, q or {}, who); if r.ok then done[m] = (done[m] or 0) + 1 elseif not r.code then error(m .. ": " .. tostring(r.message or r.error), 0) end return r end
  local function check(what, settled)
    local rooms, seats, taken, line = {}, {}, 0, 0
    for i = 1, o.n do
      local who = "s" .. i
      if not off[who] then
        local r = s:ui("arcade.core.state", {}, who)
        if not r.ok then error(what .. ": state of " .. who .. ": " .. tostring(r.message), 0) end
        local v, b = r.result, w.bots[who]
        if v.room and v.line then error(what .. ": " .. who .. " is in a room and in the line", 0) end
        if v.line then line = line + 1; if not v.line.place or v.line.place > v.line.of then error(what .. ": a place in the line", 0) end end
        if v.room then
          local id = v.room.id
          rooms[id], seats[id] = v.room, (seats[id] or 0) + 1
          if v.room.code then codes[v.room.code] = true end
          local me = 0
          for _, p in ipairs(v.room.players) do if p.me then me = me + 1 end end
          if me ~= 1 then error(what .. ": " .. who .. " is " .. me .. " times in the room", 0) end
        elseif b.arena then error(what .. ": " .. who .. " stands in an arena without a match", 0) end
      end
    end
    for id, r in pairs(rooms) do
      local people, all = 0, #r.players
      for _, p in ipairs(r.players) do if not p.ai and not p.away then people = people + 1 end end
      if people ~= seats[id] then error(what .. ": room " .. id .. " shows " .. people .. " people and has " .. seats[id], 0) end
      if people > r.max then error(what .. ": room " .. id .. " (" .. r.state .. ") has " .. people .. " of " .. r.max, 0) end
      if r.kind ~= "private" or r.state ~= "lobby" and r.state ~= "waiting" then taken = taken + 1 end
      if r.state == "vote" and (#r.vote.choices < 2 or not r.in_ms) then error(what .. ": a vote with " .. #r.vote.choices .. " games", 0) end
      if settled and r.state == "waiting" and not r.need then error(what .. ": room " .. id .. " waits for nothing", 0) end
      if settled and r.kind ~= "private" and r.state == "lobby" and not r.need and not r.in_ms then error(what .. ": room " .. id .. " never starts", 0) end
      if not r.host then error(what .. ": room " .. id .. " has no host", 0) end
    end
    if taken > o.matches then error(what .. ": " .. taken .. " matches, " .. o.matches .. " allowed", 0) end
    if settled and line > 0 and taken < o.matches - 1 then error(what .. ": " .. line .. " wait in line and only " .. taken .. " matches are taken", 0) end
    local n, arenas = 0, 0
    for _, b in ipairs(w.order) do if b.ai and w.bots[b.session] == b then n = n + 1; if not w.arenas[b.home] then error(what .. ": an AI player without an arena", 0) end end end
    if n > (o.ai or 48) then error(what .. ": " .. n .. " AI players", 0) end
    for _ in pairs(w.arenas) do arenas = arenas + 1 end
    if arenas > o.matches then error(what .. ": " .. arenas .. " arenas", 0) end
    for _, l in ipairs(s.logs) do if l.level == "error" or l.level == "warn" then error(what .. ": " .. l.text, 0) end end
    for _, b in ipairs(w.bad) do
      -- Calls for somebody who has just gone do nothing on the real server: leaving is asked for to be sure, and a game's own clock
      -- may still name them. Two names with (AI) are too wide for a banner's line.
      if not b:find("^not in an arena") and not b:find("^not in this arena: s") and not b:find("^too wide.*%(AI%)") then error(what .. ": " .. b, 0) end
    end
  end
  for step = 1, o.steps do
    local who, k, what = "s" .. rnd(o.n), rnd(100), "nothing"
    if off[who] then
      if k <= 40 then what = "back"; off[who] = nil; g.join(who, {name = "P" .. who, resumed = k <= 20}); if k > 30 then ui("rejoin", {}, who) end end
    elseif k <= 18 then what = "quick"; ui(what, {}, who)
    elseif k <= 30 then what = "pick"; ui(what, {game = IDS[rnd(#IDS)]}, who)
    elseif k <= 34 then what = "tour"; ui(what, {}, who)
    elseif k <= 38 then what = "create"; ui(what, {game = ({"vote", "random", "paint", "derby"})[rnd(4)], ai = rnd(4) > 1, max = rnd(3) == 1 and rnd(12) + 1 or nil, tour = rnd(6) == 1}, who)
    elseif k <= 44 then what = "join"; local l = {}; for c in pairs(codes) do l[#l + 1] = c end; table.sort(l); if #l > 0 then ui(what, {code = l[rnd(#l)]}, who) end
    elseif k <= 48 then what = "join"; ui(what, {room = rnd(30)}, who)
    elseif k <= 56 then what = "leave"; ui(what, {}, who)
    elseif k <= 61 then what = "crash"; g.drop(who); off[who] = true
    elseif k <= 63 then what = "rejoin"; ui(what, {}, who)
    elseif k <= 75 then what = "ready"; ui(what, {on = rnd(5) > 1}, who)
    elseif k <= 82 then what = "vote"; local r = ui("state", {}, who).result.room; if r and r.vote then ui(what, {game = r.vote.choices[rnd(#r.vote.choices)].game}, who) end
    elseif k <= 87 then what = "start"; ui(what, {}, who)
    elseif k <= 90 then what = "settings"; ui(what, {game = ({"vote", "random", "paint", "derby"})[rnd(4)], ai = rnd(3) > 1, max = rnd(12) + 1, level = "easy"}, who)
    elseif k <= 95 then what = "party"; local pid = rnd(o.n); ui("party_invite", {pid = pid}, who); for i = 1, o.n do local q = "s" .. i; if not off[q] and rnd(3) == 1 then local v = ui("state", {}, q).result; if v.invites then ui("party_answer", {from = v.invites[1].from, yes = true}, q) end end end
    elseif k <= 97 then what = "party_leave"; ui(what, {}, who)
    else
      what = "the engine takes somebody out"
      local a = w.bots[who].arena
      if a then w:exit(who); s:emit("arena.left", {arena = a, session = who, reason = "left"}, "sixm") end
    end
    check(step .. " " .. who .. " " .. what)
    local ms = ({0, 0, 60, 300, 300, 1000, 3000})[rnd(7)]
    if ms > 0 then
      g.run(ms, nil, function() for _, m in pairs(M.matches) do if m.phase == "play" and rnd(20) == 1 then m.r:finish() end end end)
      -- What has become free in the last moment is given out a moment later; three times in a row there was no such moment.
      local ok, e
      for _ = 1, 3 do s:advance(60); ok, e = pcall(check, step .. " and " .. ms .. " ms after " .. what, true); if ok then break end end
      if not ok then error(e, 0) end
    end
  end
  for i = 1, o.n do local who = "s" .. i; if not off[who] then s:advance(260); s:ui("arcade.core.leave", {}, who) end end
  g.run(25000)
  test.eq({next(w.arenas), next(M.matches), #s.timers}, {nil, nil, 0}, "something is left at the end")
  for _, b in ipairs(w.order) do test.ok(not b.ai or w.bots[b.session] ~= b, "an AI player is left") end
  for m, n in pairs(done) do DONE[m] = (DONE[m] or 0) + n end
end
local SMALL = {all = {max = 4, fill = 3}}
for seed = 1, 5 do
  test("a crowd of 14, many free matches, " .. seed, function(s) crowd(s, {seed = seed, n = 14, steps = 500, matches = 12}) end)
  test("a crowd of 24 and three matches, " .. seed, function(s) crowd(s, {seed = 100 + seed, n = 24, steps = 500, matches = 3, limits = SMALL}) end)
  test("a crowd of 10 and few AI players, " .. seed, function(s) crowd(s, {seed = 200 + seed, n = 10, steps = 400, matches = 5, ai = 5, limits = SMALL}) end)
  test("a crowd of 12 without AI players, " .. seed, function(s) crowd(s, {seed = 300 + seed, n = 12, steps = 400, matches = 4, ai = 0, limits = SMALL}) end)
end
test("all of it has really happened, many times", function()
  for _, m in ipairs({"quick", "pick", "tour", "create", "join", "leave", "rejoin", "ready", "vote", "start", "settings", "party_answer", "party_leave"}) do test.ok((DONE[m] or 0) >= 5, m .. " worked only " .. (DONE[m] or 0) .. " times") end
end)
