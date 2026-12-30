-- The table of levels: hard ones (.9) against the expert, easy ones (.2) against the naive one, the levels among themselves, and how often a
-- middling one (.5) wins a room filled as "auto" does. ONLY=derby,... MORE=2 (twice as many matches) SEED=.. WHAT=expert,naive,order,auto
local L = dofile("test/level.lua")
local env = type(os) == "table" and os.getenv or function() end
local only, more, seed, what = env("ONLY"), tonumber(env("MORE") or 1), tonumber(env("SEED") or 0), env("WHAT")
local GAMES = {"laststand", "clash", "ladder", "lastspace", "derby", "carfloor", "trails", "sixty", "swap", "pickup"}
local MIX = {.5, .15, .35, .45, .55, .8}
local function wants(list, x) return not list or ("," .. list .. ","):find("," .. x .. ",", 1, true) end
local ROWS = {
  {"expert", {skill = .9}, {skill = .95, ref = "expert"}}, {"easy-expert", {skill = .2}, {skill = .95, ref = "expert"}}, {"naive", {skill = .2}, {skill = .2, ref = "naive"}},
  {"order", {skill = .9}, {skill = .5}}, {"order2", {skill = .5}, {skill = .2}},
}
for _, id in ipairs(GAMES) do if wants(only, id) then
  local line = {}
  for _, row in ipairs(ROWS) do if wants(what, row[1]) then
    local sum, sq, n = 0, 0, math.floor(12 * more)
    for k = 1, n do test(id .. " " .. row[1] .. " " .. k, function(s)
      local G = L.match(s, {id = id, seed = seed + 1000 + k, players = L.duel(id, row[2], row[3], k)})
      local v = L.ahead(G.m, L.x, L.y)
      sum, sq = sum + v, sq + v * v
      if k == n then line[#line + 1] = ("%s %.2f+-%.2f"):format(row[1], sum / n, math.sqrt(math.max(0, sq / n - (sum / n) ^ 2) / n)) end
    end) end
  end end
  if wants(what, "auto") then
    local got, n = 0, math.floor(24 * more)
    for k = 1, n do test(id .. " auto " .. k, function(s)
      local list = {}
      for i, v in ipairs(MIX) do list[(i + k) % 6 + 1] = {skill = v, kind = i == 1 and "x" or "y"} end
      local G = L.match(s, {id = id, seed = seed + 5000 + k, players = list})
      local first, mine = 0, 0
      for _, e in ipairs(G.m.results) do if e.place == 1 then first = first + 1; if e.kind == "x" then mine = 1 end end end
      got = got + mine / first
      if k == n then line[#line + 1] = ("auto .5 wins %.2f"):format(got / n) end
    end) end
  end
  test(id, function() print(("%-10s "):format(id) .. table.concat(line, "  ")) end)
end end
