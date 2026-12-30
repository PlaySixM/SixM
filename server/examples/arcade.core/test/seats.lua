-- The rules of seats.lua on their own: how many, how good, what they are called, when it starts.
local S, K = dofile("seats.lua"), dofile("kit.lua")
local function ai(people, o)
  local q = {people = people, fill = 8, max = 12, most = 7, left = 48, others = 11}
  for k, v in pairs(o or {}) do q[k] = v end
  return S.ai(q)
end
test("AI players fill up to the good number, never over it, and make room for people", function()
  for people, n in pairs({[1] = 7, [2] = 6, [5] = 3, [7] = 1, [8] = 0, [9] = 0, [12] = 0}) do test.eq(ai(people), n, people .. " people") end
  test.eq({ai(1, {most = 3}), ai(1, {fill = 8, max = 4}), ai(3, {max = 3}), ai(0)}, {3, 3, 0, 7})
end)
test("teams get the same size where that can be", function()
  test.eq({ai(9, {even = true}), ai(11, {even = true}), ai(8, {even = true}), ai(1, {even = true})}, {1, 1, 0, 7})
  test.eq(ai(9, {even = true, max = 9}), 0, "no place left for one more")
  test.eq(ai(1, {even = true, left = 2, others = 0}), 1, "with two left: one against one")
end)
test("whoever comes late still gets somebody to play with: the last AI players are shared out", function()
  local left, got = 48, {}
  for i = 1, 12 do got[i] = ai(1, {left = left, others = 12 - i}); left = left - got[i] end
  for i = 1, 12 do test.ok(got[i] >= 2, "match " .. i .. " got " .. got[i]) end
  test.ok(left >= 0 and got[1] == 7)
  test.eq({ai(1, {left = 1, others = 5}), ai(1, {left = 0})}, {1, 0})
end)
test("one more for even teams is not taken from the two that are kept for each other match", function()
  test.eq({ai(1, {even = true, fill = 6, left = 6, others = 2}), ai(3, {even = true, fill = 6, left = 6, others = 2})}, {1, 1})
  test.eq(ai(4, {even = true, fill = 5, left = 5, others = 2}), 2, "two are always allowed")
end)
test("the limits: the game's own, the owner's over them, 12 and 8 for a game that does not say", function()
  test.eq(S.limits({min = 2, max = 16}), {max = 12, fill = 8})
  test.eq(S.limits({min = 2, max = 8, fill = 6}), {max = 8, fill = 6})
  test.eq(S.limits({min = 2, max = 8}), {max = 8, fill = 8})
  test.eq(S.limits({min = 2, max = 8, fill = 6}, {max = 4}), {max = 4, fill = 4})
  test.eq(S.limits({min = 2, max = 12, fill = 8}, {max = 99, fill = "x"}), {max = 16, fill = 8})
  test.eq(S.limits({min = 2, max = 12, fill = 8}, {max = 1, fill = 0 / 0}), {max = 2, fill = 2})
end)
test("the clock: alone 12 s, with a second one 20 s from the first, 5 s for the last one, never over 30", function()
  local function at(people, changed, hurry) return S.starts({since = 1000, changed = 1000 + changed, people = people, hurry = hurry and 1000 + hurry, solo = 12000, lobby = 20000, ready = 3000}) - 1000 end
  test.eq({at(1, 0), at(2, 4000), at(3, 14000), at(3, 19000), at(4, 28000)}, {12000, 20000, 20000, 24000, 30000})
  test.eq({at(1, 0, 2000), at(2, 4000, 6000), at(2, 4000, 19000)}, {5000, 9000, 20000}, "all ready: three seconds, never later than without")
  test.eq(at(1, 15000), 20000, "one of two left after 15 s: not at once")
end)
test("how good they are: mixed, one to beat and one to chase; the fixed levels stay where they are", function()
  local rng = K.rng(5)
  for n = 1, 15 do for _, mid in ipairs({.2, .5, .85}) do
    local l = S.skills(n, "auto", mid, rng)
    table.sort(l)
    test.eq(#l, n)
    for _, v in ipairs(l) do test.ok(v >= .05 and v <= .95) end
    if n > 1 then test.ok(l[1] <= .3 and l[n] >= .6, l[1] .. " " .. l[n]) end
  end end
  local function mean(level) local sum = 0; for _, v in ipairs(S.skills(7, level, .9, rng)) do sum = sum + v end return sum / 7 end
  test.ok(mean("easy") < .36 and mean("normal") > .4 and mean("normal") < .6 and mean("hard") > .65)
end)
test("who always ends in the middle and never wins gets easier ones after five matches", function()
  local f
  for _ = 1, 4 do f = S.form(f, 3, 6, 12, 20) end
  test.ok(f.middle == .5, "four are nothing yet")
  f = S.form(f, 3, 6, 12, 20)
  test.ok(math.abs(f.middle - .42) < 1e-9 and f.dry == 0, "five: easier")
  for _ = 1, 4 do f = S.form(f, 4, 6, 12, 20) end
  f = S.form(f, 1, 6, 20, 20)
  for _ = 1, 4 do f = S.form(f, 2, 6, 18, 20) end
  test.ok(math.abs(f.middle - .42) < 1e-9, "a win begins the count again")
end)
test("the form of an evening: three times far behind goes down, three wins go up, a win in between begins again", function()
  local f
  for _ = 1, 2 do f = S.form(f, 8, 8, 1, 20) end
  test.eq(f.middle, .5)
  f = S.form(f, 1, 8, 20, 20)
  for _ = 1, 2 do f = S.form(f, 8, 8, 1, 20) end
  test.eq(f.middle, .5, "one good one in between")
  f = S.form(f, 8, 8, 1, 20)
  test.ok(f.middle < .4)
  for _ = 1, 3 do f = S.form(f, 1, 8, 20, 20) end
  test.eq(K.round(f.middle, 2), .5)
  for _ = 1, 40 do f = S.form(f, 1, 8, 20, 20) end
  test.eq(f.middle, .85)
  for _ = 1, 40 do f = S.form(f, 8, 8, 0, 20) end
  test.eq(f.middle, .2)
  f = S.form(nil, 5, 8, 15, 20)
  test.eq({f.lost, f.won}, {0, 0}, "close behind is not far behind")
end)
test("the names: sixty, all different, short, marked, never one that somebody has", function()
  local seen = {}
  for _, n in ipairs(S.NAMES) do test.ok(not seen[n:lower()] and #n >= 4 and #n <= 8 and n:match("^%u%l+$"), n); seen[n:lower()] = true end
  test.eq(#S.NAMES, 60)
  for seed = 1, 30 do
    local l, had = S.names(15, {"zibbo", "KARVO", "Ana"}, K.rng(seed)), {}
    test.eq(#l, 15)
    for _, n in ipairs(l) do test.ok(n:match("^%u%l+ %(AI%)$") and not had[n] and n ~= "Zibbo (AI)" and n ~= "Karvo (AI)", n); had[n] = true end
  end
end)
test("a person cannot call themselves an AI player", function()
  test.eq({S.plain("Bob (AI)"), S.plain("Bob(ai) ( A I )"), S.plain("(AI)"), S.plain("Al (AI) x"), S.plain("Mai")}, {"Bob", "Bob", "", "Al (AI) x", "Mai"})
end)
test("who gives the place to a person: the one with the fewest points, each only once, and again when that person has gone", function()
  local l = {{pid = 3, here = true, points = 0}, {pid = -1, ai = true, here = true, points = 10}, {pid = -2, ai = true, here = true, points = 3}, {pid = -3, ai = true, here = false, points = 0}}
  test.eq(S.gives_way(l, {}).pid, -2)
  test.eq(S.gives_way(l, {[-2] = 3}).pid, -1)
  test.eq(S.gives_way(l, {[-2] = 3, [-1] = 3}), nil)
  test.eq(S.gives_way(l, {[-2] = 9}).pid, -2)
end)
