-- The AI players of ten games play well: a good one is far ahead of a fool and not behind an easy one, an easy one is ahead of a post,
-- nobody stands about, runs to and fro or gives up. Every number is one a head once missed. NUMBERS=1 shows them, ONLY=a,b some games,
-- N=20 more matches. The experts to compare with are in test/experts_b.lua; test/duel.lua plays the matches.
local D = dofile("test/duel.lua")
local env = type(os) == "table" and os.getenv or function() end
local only, show, many = env("ONLY"), env("NUMBERS"), tonumber(env("N") or 3)
-- fool: a good one is before a fool this often at least; stand: s nobody stands still for longer; idle: the
-- share of the time somebody may stand (a body of the stand-in cannot slide along a slanting wall, the engine's can); turns: a minute
local GAMES = {
  {id = "paint", size = 4, fool = .8, stand = 2, turns = 6},
  {id = "glass", size = 8, more = 2, fool = .55, stand = 6, turns = 5, home = .8},
  {id = "skyline", fool = .9, stand = 5, turns = 4, home = .75},
  {id = "freeze", fool = .85, stand = 9, turns = 2, home = .9},
  {id = "traps", fool = .5, turns = 6},
  {id = "hotcase", fool = .7, idle = .15, turns = 14},
  {id = "crown", fool = .85, idle = .12, turns = 14},
  {id = "flagrun", fool = .7, idle = .2, turns = 22},
  {id = "outbreak", fool = .5, idle = .2, turns = 9},
  {id = "pindown", fool = .5, turns = 9},
}
for _, g in ipairs(GAMES) do
  if not only or ("," .. only .. ","):find("," .. g.id .. ",", 1, true) then
    local got = {}
    for _, pair in ipairs({{.9, "naive"}, {.9, .2}, {.2, "post"}}) do
      local key = pair[1] .. ":" .. pair[2]
      local t = {won = 0, n = 0, ms = 0, turns = 0, homes = 0, rounds = 0, stand = 0, still = 0}
      got[key] = t
      for k = 1, many * (g.more or 1) do
        test(g.id .. ": " .. key .. ", match " .. k, function(s)
          local seats, since = {}, {}
          for i = 1, g.size or 6 do seats[i] = pair[(i + (g.id == "flagrun" and 0 or k)) % 2 + 1] end
          local m = D.play(s, {id = g.id, seats = seats, seed = 9000 + k, watch = function(m)
            local r = m.m.r
            if m.m.phase ~= "play" or r.over then return end
            for _, p in ipairs(r.players) do
              local b = m.w.bots[p.session]
              if type(m.kind[p.pid]) == "string" and tonumber(m.kind[p.pid]) and p.alive and not p.home and not b.fall and not b.dead and not b.frozen and (b.speed or 0) < .4 then
                since[p] = since[p] or r:t()
                t.stand = math.max(t.stand, r:t() - since[p])
              else since[p] = nil end
            end
          end})
          -- Over the places of every round, which says more than the few matches: 1 always before them, .5 as good.
          for pid, q in pairs(m.sum) do t.won = t.won + (m.kind[pid] == tostring(pair[1]) and -1 or 1) * q.place / #seats; t.n = t.n + q.rounds / 2 end
          for pid, q in pairs(m.sum) do
            if m.kind[pid] == tostring(pair[1]) then t.ms, t.still, t.turns, t.homes, t.rounds = t.ms + q.ms, t.still + q.still, t.turns + q.turns, t.homes + (q.homes or 0), t.rounds + (q.rounds or 0) end
          end
        end)
      end
    end
    test(g.id .. ": good, and better than easy", function()
      for _, t in pairs(got) do t.won = .5 + t.won / t.n end
      local fool, easy, post = got[".9:naive"], got["0.9:0.2"] or got[".9:.2"], got["0.2:post"]
      fool = fool or got["0.9:naive"]
      local idle, turns, home, stand = fool.still / math.max(1, fool.ms), fool.turns / math.max(1, fool.ms) * 60000, fool.homes / math.max(1, fool.rounds), math.max(fool.stand, easy.stand) / 1000
      if show then print(("%-9s good before a fool %.2f, before an easy one %.2f, easy before a post %.2f; turns %.1f a minute, home %.2f, stood %.2f of the time, %.1f s at most"):format(g.id, fool.won, easy.won, post.won, turns, home, idle, stand)) end
      test.ok(fool.won >= g.fool, "before a fool only " .. fool.won)
      test.ok(easy.won >= .5, "before an easy one only " .. easy.won)
      test.ok(post.won >= .7, "an easy one before a post only " .. post.won)
      test.ok(turns <= g.turns, turns .. " times round in a minute")
      if g.home then test.ok(home >= g.home, "home only " .. home) end
      if g.idle then test.ok(idle <= g.idle, "stood for " .. idle .. " of the time") end
      if g.stand then test.ok(stand <= g.stand, "somebody stood for " .. stand .. " s") end
    end)
  end
end
