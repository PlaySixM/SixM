-- Do the AI players play well? The good ones against experts (test/experts.lua), the easy ones against people who only walk about, the
-- levels in their order, and nothing that looks foolish from outside: standing about, burning plates, a push that sends nobody anywhere.
--   lua5.4 sdk/lua/sixm_test.lua server/examples/arcade.core test/goodplay.lua     ONLY=ringout,beam  MORE=4 for steadier numbers
local L = dofile("test/lab.lua")
local env = type(os) == "table" and os.getenv or function() end
local only, more = env("ONLY"), tonumber(env("MORE") or 1)
-- How often a hard one (.9) has to be before an expert, and most seconds somebody may stand on one spot while others play (till: up to
-- then; later nobody can hold on Tilt's floor, and test/world.lua keeps who slid down at its edge). Shuffle's expert never loses sight of a plate, as nobody can.
local GAMES = {
  {"trapdoor", expert = .3}, {"callout", expert = .2, still = 9}, {"ringout", expert = .3, still = 7}, {"beam", expert = .15, still = 8}, {"gaps", expert = .3, still = 9},
  {"tide", expert = .4, still = 6}, {"tilt", expert = .15, still = 5, till = 40000}, {"quiz", expert = .15}, {"minefield", expert = .05}, {"shuffle", expert = 0},
}
local function skill(v) return function(e) return e.skill == v end end
local function below(v) return function(e) return e.skill < v end end
for _, game in ipairs(GAMES) do
  local id = game[1]
  if not only or ("," .. only .. ","):find("," .. id .. ",", 1, true) then
    local function series(name, list, many, seed, watch)
      local all = {}
      for k = 1, many do
        test(("%s, %s %d"):format(id, name, k), function(s)
          local mine = {}
          for i = 1, #list do mine[i] = list[(i + k - 1) % #list + 1] end
          local G = L.match(s, {id = id, list = mine, seed = seed + k, each = watch and watch.each, round = watch and watch.round})
          all[k] = G.m.results
        end)
      end
      return function(a, b)
        local won, sum = 0, 0
        for _, r in ipairs(all) do local w, n = L.ahead(r, a, b); won, sum = won + w, sum + n end
        return won / sum
      end
    end
    -- What somebody at the edge of the stage sees.
    local w = {still = 0, since = {}, pushes = {}, falls = {}, plates = 0, up = 0}
    function w.each(g)
      local r = g.m.r
      if g.m.phase ~= "play" or r:count() < 2 or r:t() > (game.till or 1e9) then w.since = {}; return end
      for _, p in ipairs(r.players) do
        local b, e = g.w.bots[p.session], w.since[p]
        if p.skill == .9 and p.alive and b and b.x and not b.frozen and not b.fall then
          if not e or (b.x - e.x) ^ 2 + (b.y - e.y) ^ 2 > .3 then w.since[p] = {x = b.x, y = b.y, t = g.s.now_ms}
          else
            local long = (g.s.now_ms - e.t) / 1000
            if long > w.still then w.still, w.where = long, ("at %.1f, %.1f from %.1f s of the round on, %d still in"):format(b.x, b.y, (e.t - r.t0) / 1000, #r:alive()) end
          end
        else w.since[p] = nil end
      end
    end
    function w.round(r)
      if id == "ringout" then
        for _, p in ipairs(r.players) do
          local k = p.skill == 2 and 2 or 1
          w.pushes[k], w.falls[k] = (w.pushes[k] or 0) + (p.d.hits or 0), (w.falls[k] or 0) + p.score
        end
      elseif id == "trapdoor" then
        for _, p in ipairs(r.players) do if p.skill == .9 then w.up, w.plates = w.up + ((p.out_at or r:now()) - r.t0) / 1000, w.plates + 1 end end
      end
    end
    local expert = series("hard ones and experts", {.9, .9, .9, 2, 2, 2}, 6 * more, 3000, w)
    local easy = series("easy ones and somebody walking about", {.2, .2, .2, -1, -1, -2}, 4 * more, 4000)
    local levels = series("all levels", {.1, .1, .5, .5, .9, .9}, 8 * more, 5000)
    test(id .. ": they play well", function()
      local x, y, up, low = expert(skill(.9), skill(2)), easy(skill(.2), below(0)), levels(skill(.9), skill(.5)), levels(skill(.5), skill(.1))
      print(("%-10s hard before an expert %.2f, easy before somebody who does not play %.2f, .9 before .5 %.2f, .5 before .1 %.2f, stood still for at most %.1f s"):format(id, x, y, up, low, w.still))
      test.ok(x >= game.expert, ("the hard ones are before an expert in %.2f only"):format(x))
      test.ok(y >= .7, ("the easy ones are before somebody who does not play in %.2f only"):format(y))
      test.ok(up > .5 and low > .5, ("the levels are not in order: %.2f, %.2f"):format(up, low))
      test.ok(w.still <= (game.still or 99), ("somebody stood still for %.1f s %s"):format(w.still, w.where or ""))
      if id == "ringout" then test.ok(w.falls[1] / math.max(1, w.pushes[1]) > .2, ("only %d of %d pushes sent somebody off"):format(w.falls[1], w.pushes[1])) end
      if id == "trapdoor" then test.ok(w.up / w.plates > 22, ("they burn their plates: gone after %.1f s"):format(w.up / w.plates)) end
    end)
  end
end
-- Whoever is first in the list (people are) is not the one a push goes to whenever two are as good.
if not only or only:find("ringout", 1, true) then
  local got = {}
  for k = 1, 5 * more do
    test("ringout, all alike " .. k, function(s)
      L.shoved = {}
      local G = L.match(s, {id = "ringout", list = {.5, .5, .5, .5, .5, .5}, seed = 6000 + k})
      for i, q in ipairs(G.ais) do got[i] = (got[i] or 0) + (L.shoved[q.session] or 0) end
      L.shoved = nil
    end)
  end
  test("ringout: of six alike nobody is shoved more than their share", function()
    local all = 0
    for _, n in ipairs(got) do all = all + n end
    print("shoved: " .. table.concat(got, " "))
    for i, n in ipairs(got) do test.ok(n < all / #got * 1.6, ("number %d was shoved %d times of %d"):format(i, n, all)) end
  end)
end
