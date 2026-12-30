-- Does the better one win? For games with parts (a master, a runner): how often, of two with the same part in a round whose skill is
-- at least .15 apart, the better one scores more (50 % is luck), and how much of the course's tries end in a trap. A few minutes, with a
-- plain Lua: lua5.4 sdk/lua/sixm_test.lua server/examples/arcade.core test/skill.lua
local P = dofile("test/play.lua")
local MANY = {[2] = 40, [3] = 40, [5] = 30, [8] = 24, [12] = 18}
local function skill(w, p) return w.bots[p.session].skill end
local function row(t) return t[2] > 0 and ("%3.0f %%"):format(100 * t[1] / t[2]) or "  - " end
local function pair(t, a, b, x, y)   -- skills a, b; results x, y (more is better)
  if math.abs(a - b) < .15 then return end
  t[2] = t[2] + 1
  if x == y then t[1] = t[1] + .5 elseif (a > b) == (x > y) then t[1] = t[1] + 1 end
end
local only = type(os) == "table" and os.getenv and os.getenv("ONLY")
for _, id in ipairs({"traps", "minefield"}) do if not only or only == id then for _, n in ipairs(P.sizes(id)) do
  test("skill in " .. id .. " with " .. n, function(s) s:config({}) end)
  local parts, match, caught, across, points, count = {{0, 0}, {0, 0}}, {0, 0}, 0, 0, {0, 0}, {0, 0}
  for k = 1, MANY[n] do test(id .. " " .. n .. " #" .. k, function(s)
    local w, masters = nil, {}
    local st = P.match(s, {id = id, n = n, seed = k * 77 + n, round = function(m, r)
      w = m
      local bots = P.R.last.w
      for i, p in ipairs(r.players) do
        local part = id == "traps" and p.team or 1
        local v = id == "traps" and p.score or -(p.home or r:now() + (100 - p.score) * 1000)
        points[part], count[part] = points[part] + p.score, count[part] + 1
        caught, across = caught + (p.d.caught or 0), across + (p.d.laps or 0)
        if part == 2 then masters[#masters + 1] = {skill(bots, p), p.score} end
        for j = i + 1, #r.players do
          local o = r.players[j]
          if o.team == p.team then
            local v2 = id == "traps" and o.score or -(o.home or r:now() + (100 - o.score) * 1000)
            if part == 1 then pair(parts[1], skill(bots, p), skill(bots, o), v, v2) end
          end
        end
      end
    end})
    for i = 1, #masters do for j = i + 1, #masters do pair(parts[2], masters[i][1], masters[j][1], masters[i][2], masters[j][2]) end end
    local list, bots = st.m.results, st.g.w
    for i = 1, #list do for j = i + 1, #list do pair(match, bots.bots["s" .. list[i].name:sub(2)].skill, bots.bots["s" .. list[j].name:sub(2)].skill, -list[i].place, -list[j].place) end end
    if k == MANY[n] then
      print(("%-10s %2d  better one ahead: match %s  %s %s  master %s  tries caught %3.0f %%  points: %.1f, master %.1f"):format(id, n, row(match), id == "traps" and "runner" or "round", row(parts[1]), row(parts[2]),
            100 * caught / math.max(1, caught + across), points[1] / count[1], points[2] / math.max(1, count[2])))
    end
  end) end
end end end

-- Every second one reads and scans (.85), the others run and guess (.25): whose round is it, and how long does each take?
if not only or only == "minefield" then for _, n in ipairs({2, 4, 8, 12}) do
  local won, rounds, time, count = 0, 0, {0, 0}, {0, 0}
  for k = 1, 16 do test("careful against guessing " .. n .. " #" .. k, function(s)
    P.match(s, {id = "minefield", n = n, seed = 300 + k, skills = function(i) return (i + k) % 2 == 0 and .85 or .25 end, round = function(_, r)
      rounds = rounds + 1
      for p, place in pairs(r.place) do
        local part = P.R.last.w.bots[p.session].skill > .5 and 1 or 2
        if place == 1 and part == 1 then won = won + 1 end
        time[part], count[part] = time[part] + ((p.home or r:now()) - r.t0) / 1000, count[part] + 1
      end
    end})
    if k == 16 then print(("minefield  %2d  careful ones win %3.0f %% of the rounds, %.0f s against %.0f s"):format(n, 100 * won / rounds, time[1] / count[1], time[2] / count[2])) end
  end) end
end end
