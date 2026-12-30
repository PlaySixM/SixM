-- Shuffle (ours): one plate of twelve lights up, the light goes out, and the plates change places. Then stand on the right one.
-- The plates swap in pairs, half a turn round each other, and sometimes the whole ring turns; all of it by the server's clock.
local K = require("kit")
local G = {id = "shuffle", category = "brains", min = 2, max = 12, fill = 8, minutes = 2, limit_s = 120, every = 100, rank = "score", unit = "points"}
local PLATES, FAR = 12, 23   -- the ring: too far away to jump to, even where two plates swing in
G.TURNS, G.LOOK, G.CLOSE, G.PAUSE = 6, 2200, 1200, 2600
function G.rounds() return 1 end
local function slot_at(k, radius) local a = (k - 1) / PLATES * 2 * math.pi; return math.sin(a) * radius, math.cos(a) * radius end
G.slot_at, G.FAR = slot_at, FAR
-- How far out a plate stops when they close in: against the middle, straight ahead as well as at the corners.
function G.near(k) return (k - 1) % 3 == 0 and 10 or 11.55 end
function G.make(n, _, r)
  local s = K.stage()
  s.middle = {}
  for _, c in ipairs(s:grid("tile", 4, K.TILE, 0, function(i, j) return not ((i == 1 or i == 4) and (j == 1 or j == 4)) end, {colour = "violet"})) do s.middle[#s.middle + 1] = c.id end
  s.plates, s.plate = {}, {}
  for k = 1, PLATES do
    local x, y = slot_at(k, FAR)
    s.plates[k] = s:add("tile", x, y, 0)
    s.plate[s.plates[k]] = k
  end
  s:ring(n, n > 8 and 5.4 or 3.6, 0, math.pi / 16)
  r.data = {turn = 0, slot = {table.unpack(s.plates)}, marked = {}}
  return s
end
-- What happens in a turn: a list of steps, each a list of pairs of neighbours that swap, or a turn of the whole ring by quarters.
function G.plan(rng, turn, marked)
  local steps, at = {}, {}
  for i, k in ipairs(marked) do at[i] = k end
  for i = 1, 2 + turn do
    if turn >= 3 and i % 4 == 0 then
      local q = rng:chance(.5) and 1 or -1
      steps[i] = {turn = q}
      for j, k in ipairs(at) do at[j] = (k - 1 + 3 * q) % PLATES + 1 end
    else
      local used, pairs_ = {}, {}
      local function swap(a)
        local b = a % PLATES + 1
        if used[a] or used[b] then return end
        used[a], used[b] = true, true
        pairs_[#pairs_ + 1] = a
      end
      for _, k in ipairs(at) do if rng:chance(.85) then swap(rng:chance(.5) and k or (k - 2) % PLATES + 1) end end   -- the right one hardly ever rests
      for _ = 1, math.min(4, turn) do swap(rng:int(1, PLATES)) end
      steps[i] = pairs_
      for j, k in ipairs(at) do for _, a in ipairs(pairs_) do local b = a % PLATES + 1; if k == a then at[j] = b; break elseif k == b then at[j] = a; break end end end
    end
  end
  return steps
end
function G.pace(turn) return math.floor(K.lerp(1150, 600, (turn - 1) / (G.TURNS - 1))) end
function G.time(turn) return turn <= 2 and 3800 or turn <= 4 and 3300 or 2900 end
local function spots(r)   -- everybody back in the middle
  local list = r.rng:shuffle({table.unpack(r.stage.spawns)})
  for i, p in ipairs(r:alive()) do r:put(p, list[(i - 1) % #list + 1], 300) end
end
local turn
local function judge(r)
  local d, s = r.data, r.stage
  r:poses()
  local first
  for _, p in ipairs(r:alive()) do
    p.d.right = not p.down and d.is[p.piece or 0] and true or nil
    if p.d.right then
      p.d.took = K.clamp((p.d.since or r:now()) - d.asked, 0, G.time(d.turn))
      p.d.ms = (p.d.ms or 0) + p.d.took
      if not first or p.d.took < first then first = p.d.took end
      r:score(p, 2)
    end
  end
  for _, p in ipairs(r:alive()) do
    if p.d.right then
      if p.d.took == first then r:score(p, 1) end
      r:toast(p, r:say(p.d.took == first and "first" or "right"), "good")
    end
  end
  local wrong = {table.unpack(s.middle)}
  for _, id in ipairs(s.plates) do if not d.is[id] then wrong[#wrong + 1] = id end end
  r:paint(d.marked, "lime")
  r:drop(wrong, 0)
  r:banner(nil, r:say("there"), "", {colour = "lime", tone = "good", ms = 1500})
  r:clock(nil)
  d.asking = false
  r:after(G.PAUSE - 700, function()
    r:set(wrong, "normal")
    for k = 1, PLATES do   -- out again
      local x, y = slot_at(k, FAR - G.near(k))
      r:move({d.slot[k]}, {type = "move", by = {x = x, y = y, z = 0}, period_ms = 600})
    end
  end)
  r:after(G.PAUSE, function() if d.turn >= G.TURNS then r:finish() else turn(r) end end)
end
turn = function(r)
  local d = r.data
  if #d.marked > 0 then r:paint(d.marked, "base"); spots(r) end
  d.turn = d.turn + 1
  local first = r.rng:int(1, PLATES)
  local at = {first}
  if #r.players > 8 then at[2] = (first + PLATES // 2 - 1) % PLATES + 1 end   -- two plates for a crowd
  d.marked, d.is = {}, {}
  for i, k in ipairs(at) do d.marked[i] = d.slot[k]; d.is[d.slot[k]] = true end
  r:paint(d.marked, "lime")
  r:banner(nil, r:say(#at > 1 and "watch_two" or "watch"), r:say("watch_text"), {colour = "lime", ms = 2000})
  r:redraw()
  local plan, ms, t = G.plan(r.rng, d.turn, at), G.pace(d.turn), G.LOOK
  r:paint(d.marked, "base", t)
  t = t + 300
  for _, step in ipairs(plan) do
    r:after(t, function()
      if step.turn then
        r:move(d.slot, {type = "spin", rate = -90 * step.turn / (ms / 1000), pivot = {x = 0, y = 0, z = .001}})
        r:move(d.slot, {type = "none"}, ms)
        local new = {}
        for k, id in ipairs(d.slot) do new[(k - 1 + 3 * step.turn) % PLATES + 1] = id end
        d.slot = new
      else
        for i, a in ipairs(step) do
          local b = a % PLATES + 1
          local ax, ay = slot_at(a, FAR)
          local bx, by = slot_at(b, FAR)
          local ids = {d.slot[a], d.slot[b]}
          r:move(ids, {type = "spin", rate = (i % 2 == 0 and 180 or -180) / (ms / 1000), pivot = {x = (ax + bx) / 2, y = (ay + by) / 2, z = .001}})
          r:move(ids, {type = "none"}, ms)
          d.slot[a], d.slot[b] = d.slot[b], d.slot[a]
        end
      end
    end)
    t = t + ms + 120
  end
  r:after(t, function()
    for k = 1, PLATES do
      local x, y = slot_at(k, G.near(k) - FAR)
      r:move({d.slot[k]}, {type = "move", by = {x = x, y = y, z = 0}, period_ms = G.CLOSE})
    end
  end)
  r:after(t + G.CLOSE, function()
    d.asked, d.asking = r:now(), true
    for _, p in ipairs(r.players) do p.d.since, p.d.on = nil, nil end
    r:banner(nil, r:say("now"), r:say("now_text"), {tone = "bad", ms = 1500})
    r:clock(G.time(d.turn), 3)
    r:after(G.time(d.turn), function() judge(r) end)
  end)
end
function G.start(r) turn(r) end
function G.step(r, p, e) if r.data.asking and p.d.on ~= e.piece then p.d.on, p.d.since = e.piece, r:now() end end
function G.fell(r, p)
  local d = r.data
  -- Down with a wrong plate: up again with the next turn. Any other fall: back at once.
  if d.asking then return r:back(p, {x = 0, y = 0, z = 0, heading = 0}, 300) end
  r:back(p, function() return r.rng:pick(r.stage.spawns) end, G.PAUSE, true)
end
function G.top(r, p) return {{label = r:say("turn"), value = r.data.turn .. " / " .. G.TURNS}, {label = r:say("points"), value = p.score}} end
function G.note(r, p) return r:say("n_points", {n = p.score}) end
function G.order(_, a, b)
  if a.score ~= b.score then return a.score > b.score end
  if (a.d.ms or 0) ~= (b.d.ms or 0) then return (a.d.ms or 0) < (b.d.ms or 0) end
end
function G.best(_, p) return p.score end
return G
