-- Matches where every seat may think with another head: the game's own at any skill, an expert or a fool of test/experts_b.lua, or another
-- edition of heads.lua (test/good_b.lua, and the search for good numbers). All of them have the same bodies.
local X = dofile("test/mixed.lua")
local D = {X = X}
local BODY = .9   -- an expert has the legs of a good AI player: it is the head that is compared

-- heads.lua once more, beside the resource's own: from another file, or with other numbers. change(A) may set A.num.<game>.
function D.edition(s, file, change)
  local A = setmetatable({heads = {}}, {__index = s.env.require("ai")})
  local f = assert(io.open(file or D.heads or "server/examples/arcade.core/heads.lua"))
  local text = f:read("a")
  f:close()
  local env = setmetatable({require = function(name) return name == "ai" and A or s.env.require(name) end}, {__index = s.env})
  local chunk = assert(load(text, "@heads", "t", env))
  chunk()
  if change then change(A) end
  return A.heads
end

-- o = {id, seats = {.9, "expert", "naive", {name =, skill = .5, head = fn, or file = heads.lua, change = fn(A)}, ...}, people, seed, rounds}. Everybody's sums over the match are in
-- g.sum[pid]: events told (fell, died, shoved ...), ms still, stuck and turning round, and what each(g, p, s) adds after a round.
function D.play(s, o)
  local skills = {}
  for i, q in ipairs(o.seats) do skills[i] = type(q) == "table" and (q.skill or BODY) or type(q) == "number" and q or BODY end
  local g = X.start(s, {id = o.id, ai = skills, people = o.people, robots = true, seed = o.seed, rounds = o.rounds})
  local A = s.env.require("ai")
  local own = A.heads[o.id]
  local experts = dofile("test/experts_b.lua")
  local heads = {}
  g.sum, g.kind = {}, {}
  for i, q in ipairs(o.seats) do
    local h = own
    if q == "expert" or q == "naive" or q == "post" or q == "walk" then h = assert(experts(s)[q][o.id] or experts(s)[q].any, q .. " " .. o.id) elseif type(q) == "table" then h = q.head or (q.file or q.change) and D.edition(s, q.file, q.change)[o.id] or own end
    heads[-i], g.kind[-i], g.sum[-i] = h, type(q) == "table" and q.name or tostring(q), {ms = 0, still = 0, stuck = 0, turns = 0}
  end
  A.heads[o.id] = function(b) return heads[b.p.pid](b) end
  local w, by = g.w, {}
  -- Who hops off a plate as it goes is in the air, as in the engine: on at the same speed until the jump is over.
  local step = w.step_bot
  w.step_bot = function(self, a, b, dt)
    local now = self:now()
    if b.ai and b.hop and not (b.fall or b.air or b.dead or b.car or b.frozen) and now < b.hop and not self:ground(a, b.x, b.y, b.z - .7, b.z + .7) then
      local left = math.min(dt, b.hop - now) / 1000
      b.x, b.y, b.piece = b.x + (b.vx or 0) * left, b.y + (b.vy or 0) * left, nil
      return
    end
    return step(self, a, b, dt)
  end
  for _, q in ipairs(g.ais) do by[q.session] = g.sum[q.pid] end
  local tell = w.tell
  w.tell = function(self, b, name, e, ms) local n = by[b.session]; if n then n[name] = (n[name] or 0) + 1 end return tell(self, b, name, e, ms) end
  local last
  g.play(function()
    if o.watch then o.watch(g) end
    local r = g.m.r
    if g.m.phase == "play" and r and not r.over then
      for _, p in ipairs(r.players) do
        local b, n = w.bots[p.session], by[p.session]
        if n and b and p.alive and not b.frozen and not b.dead and not b.spectating and not b.fall and not p.home then
          local v = b.speed or 0
          n.ms = n.ms + 50
          if v < .4 then
            n.still = n.still + 50
            local go = b.order and b.order.go
            if go and (go.x - b.x) ^ 2 + (go.y - b.y) ^ 2 > 2.5 and not b.air then n.stuck = n.stuck + 50 end
          end
          -- Half round within .4 s, while it runs: a player who does not know where to.
          if v > 2 and w.step % 8 == 0 then
            local h = math.atan(b.vx or 0, b.vy or 0)
            if n.way and n.at == w.step - 8 and math.cos(h - n.way) < -.5 then n.turns = n.turns + 1 end
            n.way, n.at = h, w.step
          end
        end
      end
    end
    if r and r.over and last ~= r then
      last = r
      for _, p in ipairs(r.players) do
        local n = g.sum[p.pid]
        if n then
          n.rounds, n.score, n.place = (n.rounds or 0) + 1, (n.score or 0) + p.score, (n.place or 0) + (r.place and r.place[p] or 0)
          if p.home then n.homes, n.home_s = (n.homes or 0) + 1, (n.home_s or 0) + (p.home - r.t0) / 1000 end
          if not p.alive then n.outs = (n.outs or 0) + 1 end
          if o.each then o.each(g, p, n, r) end
        end
      end
    end
  end)
  g.check()
  return g
end

-- How often a seat of kind a is before one of kind b in the same match: 1 always, .5 as good.
function D.before(g, a, b)
  local won, n = 0, 0
  for _, x in ipairs(g.m.results) do for _, y in ipairs(g.m.results) do
    if g.kind[x.pid] == a and g.kind[y.pid] == b then n = n + 1; won = won + (x.place < y.place and 1 or x.place == y.place and .5 or 0) end
  end end
  return won, n
end
return D
