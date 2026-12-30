-- One whole match of one game with bots, checked from the outside; used by test.lua (a few) and test/balance.lua (many).
local R = dofile("test/rig.lua")
local P = {R = R}
P.GAMES = {"trapdoor", "callout", "paint", "quiz", "glass", "ringout", "beam", "gaps", "skyline", "tide", "tilt", "hotcase", "crown", "lastspace", "derby", "carfloor", "ladder", "clash", "laststand", "outbreak",
           "freeze", "minefield", "shuffle", "flagrun", "traps", "trails", "sixty", "swap", "pickup", "pindown"}

-- With how many a game is tried: the fewest, and as many as it takes.
P.MAX = {gaps = 8, tilt = 8, hotcase = 10, crown = 10, lastspace = 8, derby = 8, carfloor = 8, ladder = 10, laststand = 10, outbreak = 10, traps = 8, trails = 8, sixty = 8, swap = 8, pickup = 8, pindown = 8}
function P.sizes(id) local m = P.MAX[id] or 12; return m > 8 and {2, 3, 8, m} or {2, 3, 5, 8} end

-- Things that happen on a real server at the worst moment.
local function chaos(g, s, o, rnd, st)
  local w = g.w
  local a = next(w.arenas) and w.arenas[next(w.arenas)]
  local who = w.order[1 + math.floor(rnd() * #w.order)]
  local k = rnd()
  if not a then return end
  local id, session = a.id, who.session
  local function emit(name, e) e.arena, e.session = id, e.session or session; s:emit("arena." .. name, e, "sixm") end
  local other = w.order[1 + math.floor(rnd() * #w.order)].session
  if k < .25 then emit("step", {piece = math.floor(rnd() * 700), was = 1})
  elseif k < .40 then emit("ready", {})
  elseif k < .50 then emit("hit", {by = other, damage = 10})
  elseif k < .60 then emit("shoved", {by = other})
  elseif k < .68 then emit("key", {name = "action"})
  elseif k < .74 then emit("car_hit", {by = other, speed = rnd() * 30})
  elseif k < .78 then emit("cut", {by = "nobody"})
  elseif k < .82 then emit("fell", {}); emit("fell", {})              -- told twice
  elseif k < .85 then emit("died", {killer = other}); emit("died", {killer = other})
  elseif k < .87 then for _, b in ipairs(w.order) do if b.arena and rnd() < .4 then emit("fell", {session = b.session}) end end   -- at the same moment
  elseif k < .88 then emit("car_lost", {})
  elseif k < .885 and st.quits < o.n - 1 and who.arena then st.quits = st.quits + 1; g.drop(session)
  elseif k < .89 and st.quits < o.n - 1 and who.arena then st.quits = st.quits + 1; s:ui("arcade.core.leave", {}, session)
  elseif k < .90 and who.offline then g.join(session); if rnd() < .6 then s:advance(260); s:ui("arcade.core.rejoin", {}, session) end
  elseif k < .905 then emit("step", {session = "nobody", piece = 1}); s:emit("arena.fell", {arena = "gone", session = session}, "sixm"); s:emit("arena.fell", {arena = id, session = session}, "another.resource")
  end
end

-- o = {id, n, seed, chaos, round(m, r) after each round, skills(i)}. Returns what the balance table needs; stops the test when something is not right.
function P.match(s, o)
  local g = R.new(s, {game = o.id, seed = o.seed, config = o.config})
  local w, st = g.w, {quits = 0}
  local x = o.seed * 7919 + 3
  local function rnd() x = x * 48271 % 2147483647; return (x - 1) / 2147483646 end
  for i = 1, o.n do g.join("s" .. i, {skill = o.skills and o.skills(i) or o.skill or .3 + .65 * rnd(), ping = 20 + math.floor(rnd() * 180)}) end
  for i = 1, o.n do s:command("arcade", {"s" .. i, o.id}) end
  s:advance(260)
  for i = 1, o.n do s:ui("arcade.core.ready", {on = true}, "s" .. i) end
  local M = s.env.require("match")
  local def = s.env.require("games." .. o.id)
  local _, m = next(M.matches)
  if not m then error("no match began", 0) end
  local rounds = def.rounds and def.rounds(o.n) or 1
  local limit = 20000 + rounds * (def.limit_s * 1000 + 14000)
  local began, k = s.now_ms, 0
  while m.phase ~= "over" do
    w:tick(R.bots[o.id])
    if o.chaos and rnd() < o.chaos then chaos(g, s, o, rnd, st) end
    k = k + 1
    if m.r and m.r.over and st.last ~= m.r then st.last = m.r; if o.round then o.round(m, m.r) end end
    if s.now_ms - began > limit then error(o.id .. " with " .. o.n .. " did not end in " .. limit / 1000 .. " s, phase " .. m.phase .. " round " .. m.round, 0) end
  end
  st.ms, st.rounds, st.log, st.m, st.g, st.def = s.now_ms - began, rounds, m.log, m, g, def
  -- Exactly one ranking.
  test.ok(not m.was_broken, o.id .. ": the match broke")
  local seen, last = {}, nil
  for i, e in ipairs(m.results) do
    if e.place > i or e.place ~= i and e.place ~= last.place or seen[e.pid] then error("a place twice", 0) end
    seen[e.pid] = true
    if last and (e.here and not last.here or e.here == last.here and e.here and e.points > last.points) then error("a wrong order", 0) end
    last = e
  end
  local total = 0
  for _, e in ipairs(m.list) do total = total + e.points; if e.rounds > 0 and not seen[e.pid] then error("somebody is missing in the results", 0) end end
  for _, r in ipairs(m.log) do if r.wait > 66000 and (not o.chaos or (def.rank or "up") ~= "up" and def.fell) then   -- (in a knockout the chaos may take everybody but two out at once)
    error(o.id .. ": somebody watched for " .. r.wait .. " ms", 0) end end
  for _, r in ipairs(m.log) do if r.ms > def.limit_s * 1000 + 300 then error(o.id .. ": a round of " .. r.ms .. " ms", 0) end end
  for _, l in ipairs(s.logs) do if l.level == "error" or l.level == "warn" then error(l.text, 0) end end
  if #w.bad > 0 then error(w.bad[1], 0) end
  -- Out again, and nobody is left in there.
  s:advance(300)
  for i = 1, o.n do if not w.bots["s" .. i].offline then s:ui("arcade.core.leave", {}, "s" .. i) end end
  g.run(3000)
  if next(w.arenas) then error("an arena is still open", 0) end
  for _, b in ipairs(w.order) do if b.arena then error("still in the arena: " .. b.session, 0) end end
  if next(M.matches) then error("the match goes on", 0) end
  return st
end
return P
