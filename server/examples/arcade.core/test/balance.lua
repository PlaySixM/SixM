-- The balance table: many matches of every game with 2 bots to as many as it takes. Takes a few minutes, so it is not part of test.lua:
--   lua5.4 sdk/lua/sixm_test.lua server/examples/arcade.core test/balance.lua
-- len: seconds a round lasts (average, shortest, longest). limit: rounds that ran into their time limit. shared: rounds with more than one winner.
-- spawn: how uneven the starting places won: about 1.0 is chance, above 2 one of them is better. wait: the longest anybody watched.
-- skill: how much better than the average player the winner was (0 = pure luck, .33 = the best one always wins).
local P = dofile("test/play.lua")
local MANY = {[2] = 24, [3] = 20, [5] = 16, [8] = 12, [10] = 10, [12] = 9}
-- Some games only: ONLY=beam,gaps in the environment (the server's own runner has no os.getenv).
local ONLY
local names = type(os) == "table" and os.getenv and os.getenv("ONLY")
if names then ONLY = {}; for id in names:gmatch("%w+") do ONLY[id] = true end end
for _, id in ipairs(P.GAMES) do
  if not ONLY or ONLY[id] then for _, n in ipairs(P.sizes(id)) do
    local a = {len = 0, lo = 1e9, hi = 0, rounds = 0, limit = 0, lot = 0, wait = 0, match = 0, wins = {}, spawns = 0, skill = 0, matches = 0}
    for k = 1, MANY[n] do
      test(id .. " " .. n .. " #" .. k, function(s)
        local st = P.match(s, {id = id, n = n, seed = k * 131 + n})
        a.matches, a.match = a.matches + 1, a.match + st.ms
        for _, r in ipairs(st.log) do
          a.rounds, a.len, a.lo, a.hi = a.rounds + 1, a.len + r.ms, math.min(a.lo, r.ms), math.max(a.hi, r.ms)
          if r.ms >= st.def.limit_s * 1000 then a.limit = a.limit + 1 end
          if r.shared then a.lot = a.lot + 1 end
          a.wait = math.max(a.wait, r.wait)
          if r.spawn then a.wins[r.spawn] = (a.wins[r.spawn] or 0) + 1; a.spawns = r.spawns end
        end
        local sum, best = 0, 0
        for _, b in ipairs(st.g.w.order) do sum = sum + b.skill end
        for _, b in ipairs(st.g.w.order) do if "P" .. b.session:sub(2) == st.m.results[1].name then best = b.skill end end
        a.skill = a.skill + best - sum / n
        if k == MANY[n] then
          local chi, even = 0, a.rounds / a.spawns
          for i = 1, a.spawns do chi = chi + ((a.wins[i] or 0) - even) ^ 2 / even end
          print(string.format("%-10s %2d  len %5.0f (%3.0f-%3.0f)  match %4.0f  limit %3.0f%%  shared %3.0f%%  spawn %4.2f  wait %3.0f  skill %+.2f", id, n, a.len / a.rounds / 1000, a.lo / 1000, a.hi / 1000,
                a.match / a.matches / 1000, 100 * a.limit / a.rounds, 100 * a.lot / a.rounds, chi / (a.spawns - 1), a.wait / 1000, a.skill / a.matches))
        end
      end)
    end
  end end
end
