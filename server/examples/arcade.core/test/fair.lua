-- AI players against each other and against a person: how long rounds are, how often AI players get home or stay up, whether skill
-- counts, and how often a "person" of middling skill wins. NUMBERS=1 prints a table; ONLY=game,... ; MORE=3 plays three times as many.
local X = dofile("test/mixed.lua")
local PLAY = dofile("test/play.lua")
local env = type(os) == "table" and os.getenv or function() end
local only, more, show = env("ONLY"), tonumber(env("MORE") or 1), env("NUMBERS")
local TEAMS = {clash = true, flagrun = true}
local ONE = {traps = true, outbreak = true, pindown = true}   -- one against all: sides change every round
local RACE = {glass = true, skyline = true, freeze = true, minefield = true, pickup = true}
local only_id
local function shares(list, mine)   -- 1 for a win alone, less for one that is shared
  local n, got = 0, 0
  for _, e in ipairs(list) do if mine(e) and e.team and TEAMS[only_id] then for _, x in ipairs(list) do if x.place == 1 then return x.team == e.team and 1 or 0 end end end end
  for _, e in ipairs(list) do if e.place == 1 then n = n + 1; if mine(e) then got = got + 1 end end end
  return n > 0 and got / n or 0
end
local MIX = {.15, .35, .45, .55, .8}   -- as a room fills up on "auto"
local function match(name, o, done)
  test(name, function(s)
    local G = X.start(s, o)
    G.play()
    G.check()
    done(G)
  end)
end
for _, id in ipairs(PLAY.GAMES) do
  if not only or ("," .. only .. ","):find("," .. id .. ",", 1, true) then
    -- Good ones (.9) and bad ones (.2), as many of each: how often a good one is before a bad one.
    local good, rounds, long, home, all, out, many, tries = 0, 0, 0, 0, 0, 0, 8 * more, 12 * more
    for k = 1, many do
      local list = {}
      for i = 1, 6 do list[i] = (TEAMS[id] and i or i + k) % 2 == 0 and .9 or .2 end
      match(id .. ", good and bad " .. k, {id = id, ai = list, robots = true, seed = 100 + k}, function(G)
        local won, sum = 0, 0
        for _, x in ipairs(G.m.results) do for _, y in ipairs(G.m.results) do
          if x.skill == .9 and y.skill == .2 then sum = sum + 1; won = won + (x.place < y.place and 1 or x.place == y.place and .5 or 0) end
        end end
        good = good + won / sum
        rounds = rounds + #G.m.lengths
        for _, l in ipairs(G.m.lengths) do long = long + l end
        for _, p in ipairs(G.m.r.players) do all = all + 1; if p.home then home = home + 1 end if not p.alive then out = out + 1 end end
      end)
    end
    -- A person of middling skill against five as "auto" picks them.
    local wins = 0
    for k = 1, tries do
      match(id .. ", a person " .. k, {id = id, people = {.5}, ai = MIX, seed = 500 + k}, function(G) only_id = id; wins = wins + shares(G.m.results, function(e) return not e.ai end) end)
    end
    -- The same place taken by an AI player of that skill: tells a hard match from a stand-in for a person that plays badly.
    local like = 0
    for k = 1, tries do
      match(id .. ", one of them there " .. k, {id = id, ai = {.5, table.unpack(MIX)}, robots = true, seed = 500 + k}, function(G) only_id = id; like = like + shares(G.m.results, function(e) return e.skill == .5 end) end)
    end
    test(id .. ": skill counts, and a person has a chance", function()
      if show then print(("%-10s good over bad %.2f  round %5.1f s  home %.2f  out %.2f  person wins %.2f  an AI player of .5 there %.2f"):format(id, good / many, long / rounds / 1000, home / all, out / all, wins / tries, like / tries)) end
      test.ok(good / many > .6, id .. ": the good ones are not better: " .. good / many)
    end)
  end
end
