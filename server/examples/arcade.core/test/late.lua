-- Positions as a real server gives them: after somebody is put somewhere, the old place until their game has answered
-- (arena.state there = false). A game must not count anything from before.
local P = dofile("test/play.lua")
local W, LATE = P.R.world, 0
local place, enter, state, tick = W.n_place, W.n_enter, W.n_state, W.tick
local function late(fn)
  return function(self, q)
    local b = self.bots[q.session]
    local was = b and b.arena and b.x and (b.stale and self:now() < b.stale.till and b.stale or {x = b.x, y = b.y, z = b.z})
    local r = fn(self, q)
    if was and LATE > 0 then b.stale = {x = was.x, y = was.y, z = was.z, till = self:now() + LATE} end
    return r
  end
end
W.n_place, W.n_enter = late(place), late(enter)
W.n_state = function(self, q)
  local r = state(self, q)
  for _, e in ipairs(r.players) do
    local b = self.bots[e.session]
    local old = b.stale and self:now() < b.stale.till
    e.there = not old
    if old then e.x, e.y, e.z, e.piece = b.stale.x, b.stale.y, b.stale.z, nil end
  end
  return r
end

for _, ms in ipairs({100, 250}) do
  test("trap master with positions " .. ms .. " ms late: no points for lines nobody crossed", function(s)
    LATE = ms
    local seen, laps, free
    laps, free = 0, 0
    W.tick = function(self, ...)
      local G = not seen and s.env and s.env.require and s.env.require("games.traps")
      if G then
        seen = true
        local was = G.tick
        G.tick = function(r)
          local before = {}
          for _, p in ipairs(r.players) do before[p] = {p.score, p.d.laps or 0} end
          was(r)
          for _, p in ipairs(r.players) do
            if p.team == 1 then
              if (p.d.laps or 0) > before[p][2] then laps, p.d.crossed = laps + 1, r:now()
              elseif p.d.crossed and r:now() - p.d.crossed < 600 then free = free + p.score - before[p][1] end
            end
          end
        end
      end
      return tick(self, ...)
    end
    P.match(s, {id = "traps", n = 8, seed = 1, skill = .6})
    W.tick, LATE = tick, 0
    assert(laps > 10, "the runners crossed: " .. laps)
    assert(free == 0, free .. " points for lines nobody crossed")
  end)
end
for _, id in ipairs(P.GAMES) do
  test(id .. " with positions 250 ms late", function(s) LATE = 250; P.match(s, {id = id, n = 5, seed = 77}); LATE = 0 end)
end
