-- AI players of one skill against each other: does a starting place win more than its share? One round a match, the places as the match
-- gives them; a game with a grid has two rounds, and its place is that of the first. Not here: one against all, and places that are
-- chosen anew all the time. ONLY=game,... ; MORE=2 plays twice as many. Plain Lua, some minutes.
local X = dofile("test/mixed.lua")
local PLAY = dofile("test/play.lua")
local env = type(os) == "table" and os.getenv or function() end
local only, more, show = env("ONLY"), tonumber(env("MORE") or 1), env("NUMBERS")
local TEAMS = {clash = true, flagrun = true}
local N, GRID = 6, {pickup = true}
local NOT = {traps = true, outbreak = true, pindown = true, hotcase = true, crown = true, ladder = true, laststand = true}
for _, id in ipairs(PLAY.GAMES) do
  if not NOT[id] and (not only or ("," .. only .. ","):find("," .. id .. ",", 1, true)) then
    local wins, many = {}, 60 * more
    for i = 1, N do wins[i] = 0 end
    for k = 1, many do
      test(id .. " " .. k, function(s)
        local G = X.start(s, {id = id, ai = {.5, .5, .5, .5, .5, .5}, robots = true, seed = 900 + k, rounds = GRID[id] and 2 or 1})
        G.until_("play")
        local r, spot = G.m.r, {}
        for _, p in ipairs(r.players) do
          local best, d
          for i, q in ipairs(r.stage.spawns) do local e = (q.x - p.at.x) ^ 2 + (q.y - p.at.y) ^ 2; if not d or e < d then best, d = i, e end end
          spot[p.pid] = best
        end
        G.play()
        local first = {}
        for _, e in ipairs(G.m.results) do if e.place == 1 then first[#first + 1] = e end end
        for _, e in ipairs(first) do local i = TEAMS[id] and e.team or math.min(N, spot[e.pid] or 1); wins[i] = (wins[i] or 0) + 1 / #first end
      end)
    end
    test(id .. ": no place wins more than its share", function()
      local places = TEAMS[id] and 2 or N
      local chi, share, line = 0, many / places, {}
      for i = 1, places do chi = chi + (wins[i] - share) ^ 2 / share; line[i] = ("%2.0f"):format(wins[i] / many * 100) end
      -- 1 in 1000 by chance: 20.5 with six places, 10.8 with two.
      if show then print(("%-10s %% of wins by place: %s   chi2 %.1f"):format(id, table.concat(line, " "), chi)) end
      local most = math.max(table.unpack(wins)) / share
      test.ok(chi < (places == 2 and 10.8 or 20.5) or most < 2, id .. ": " .. table.concat(line, " "))
    end)
  end
end
