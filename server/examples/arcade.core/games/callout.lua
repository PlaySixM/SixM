-- Colour Call: a colour and its sign are called; every other plate falls.
local K, C = require("kit"), require("common")
local G = {id = "callout", category = "falling", min = 2, max = 12, fill = 8, minutes = 2, limit_s = 170, every = 100, own_end = true, rules = {shove = true}, unit = "s"}
local LOOK, DOWN, SETTLE = 1000, 1700, 2700   -- see the field; the others are gone; everybody who fell has been told of
-- Calls with a sure way for everybody; after that it gets too fast for all but one. Fewer with many players: nobody watches for long.
function G.last(n) return n >= 12 and 2 or n >= 8 and 3 or 6 end
function G.rounds() return 1 end

function G.make(n, rng, r)
  local s = K.stage()
  s.side = n <= 2 and 5 or n <= 4 and 6 or n <= 8 and 8 or 10
  s.cells = s:grid("tile", s.side, K.TILE, 0)
  C.spawns_on(s, s.cells, n, s.side * 1.3)
  r.data = {last = G.last(n), many = n >= 8, i = 0, live = s.cells, fallen = {}, again = 0}
  return s
end
-- How long a call lasts, in ms.
function G.time(i, many) return math.floor(math.max(2300, 4700 - (many and 480 or 340) * (i - 1))) end
-- Plates of the called colour: few, but one of them is within reach from every plate, wherever one stands.
function G.safe(live, ms, want, rng)
  local reach = (ms / 1000 - K.REACT) * K.RUN + 2   -- to the edge of a plate, not its middle
  local safe, near = {}, {}
  local at = rng:int(1, #live)
  while at do
    local c = live[at]
    safe[#safe + 1] = c
    local far
    at = nil
    for i, d in ipairs(live) do
      near[i] = math.min(near[i] or 1e9, K.dist(c, d))
      if near[i] > .1 and (not far or near[i] > far) then far, at = near[i], i end
    end
    if not at or (far <= reach and #safe >= want) then break end
  end
  return safe
end

-- After LAST nobody is sure any more: one plate, about as far from everybody. Less time as long as all get there, a little more
-- again when nobody did, until it is just enough for some of them.
function G.duel(r, live, tight)
  r:poses()
  local up = r:where()
  local best, ms, worst
  for _ = 1, 12 do
    local c, lo, hi = r.rng:pick(live), 1e9, 0
    for _, p in ipairs(up) do local d = K.dist(p, c); lo, hi = math.min(lo, d), math.max(hi, d) end
    local bad = hi - lo + (lo < 3 and 6 or 0)
    if not worst or bad < worst then best, worst, ms = c, bad, (K.REACT + math.max(0, hi - 2) / K.RUN) * 1000 end
  end
  return best, math.floor(math.max(700, ms * tight))
end

local call
local function settle(r)
  local d = r.data
  local up = r:count()
  for _, p in ipairs(d.fallen) do if p.here and p.alive then up = up - 1 end end   -- who fell and left is not in the count
  if up <= 0 and #d.fallen > 1 and d.again < 3 then
    d.again, d.fell_all = d.again + 1, true
    r:banner(nil, r:say("again"), r:say("again_text"), {tone = "info"})
    local spots = r.rng:shuffle({table.unpack(d.live)})
    for i, p in ipairs(d.fallen) do if p.here and p.alive then local c = spots[(i - 1) % #spots + 1]; r:watch(p, false); r:put(p, {x = c.x, y = c.y, z = 0}, 300) end end
  else
    d.fell_all = false
    for _, p in ipairs(d.fallen) do
      if p.alive then local at = p.d.fell_at; p.down = nil; r:out(p, "fell"); p.out_at = at end
    end
  end
  d.fallen, d.calm, d.fall_at = {}, true, nil
  if r:count() <= 1 then return r:finish() end
  r:after(300, function() call(r) end)
end
call = function(r)
  local d, s = r.data, r.stage
  d.i, d.calm = d.i + 1, false
  local ms = G.time(d.i, d.many)
  if (d.many and (d.i == 2 or d.i == 3 or d.i == 4) or not d.many and (d.i == 3 or d.i == 5 or d.i == 7)) and s.side - 2 * (d.shrunk or 0) > 4 then
    d.shrunk = (d.shrunk or 0) + 1
    local keep, gone = {}, {}
    for _, c in ipairs(d.live) do if K.ring_of(c, s.side) <= d.shrunk then gone[#gone + 1] = c.id else keep[#keep + 1] = c end end
    -- The ones on the edge fall with this call; the called colour is only inside.
    d.live, d.edge = keep, gone
    r:toast(nil, r:say("smaller"), "bad")
  end
  local colours = r.rng:shuffle({table.unpack(K.COLOURS)})
  local colour = colours[1] ~= d.colour and colours[1] or colours[2]
  d.colour = colour
  local want = math.max(1, math.ceil(#d.live * K.lerp(.34, .05, (d.i - 1) / 9)))
  if d.i > d.last then
    local c
    d.tight = d.fell_all and (d.tight or 1) + .05 or (d.tight or 1.03) - .13
    c, ms = G.duel(r, d.live, d.tight)
    d.safe = {c}
  else d.safe = G.safe(d.live, ms, want, r.rng) end
  local is_safe, by, wrong = {}, {}, {}
  for _, c in ipairs(d.safe) do is_safe[c.id] = true end
  for _, c in ipairs(d.live) do
    local k = colour
    if not is_safe[c.id] then repeat k = r.rng:pick(K.COLOURS) until k ~= colour; wrong[#wrong + 1] = c.id end
    by[k] = by[k] or {}
    table.insert(by[k], c.id)
  end
  for _, k in ipairs(K.COLOURS) do if by[k] then r:paint(by[k], k) end end
  if d.edge then r:paint(d.edge, "dark"); for _, id in ipairs(d.edge) do wrong[#wrong + 1] = id end end
  local edge = d.edge
  d.edge = nil
  r:after(LOOK, function()
    local word = r:colour(colour)
    d.word = word
    r:banner(nil, r:say("call", {name = word}), r:say("call_text", {name = word}), {colour = colour, ms = ms + 400, tone = "good"})
    r:clock(ms, 3)
    r:set(wrong, "warn", math.max(0, ms - 700))
    r:set(wrong, "fall", ms)
    r:redraw()
    r:after(ms, function()   -- how near everybody was, for those who fall together
      r:poses()
      for _, p in ipairs(r:where()) do
        p.d.near = 1e9
        for _, c in ipairs(d.safe) do p.d.near = math.min(p.d.near, K.dist(p, c)) end
      end
      d.fall_at = r:now()
    end)
    r:after(ms + DOWN, function()
      local back = {}
      for _, id in ipairs(wrong) do back[#back + 1] = id end
      if edge then for i = #back, #back - #edge + 1, -1 do back[i] = nil end end
      r:set(back, "normal")
      r:clock(nil)
    end)
    r:after(ms + SETTLE, function() settle(r) end)
  end)
end
function G.start(r) call(r) end
function G.fell(r, p)
  local d = r.data
  if d.calm and r:count() - #d.fallen <= 1 then return r:out(p, "fell") end
  p.down, p.d.fell_at = true, d.fall_at or r:now()   -- judged together with the others of this call
  d.fallen[#d.fallen + 1] = p
  r:after(1500, function() if p.down and p.here and p.alive then r:watch(p, true) end end)   -- not down into nothing until the call is over
end
-- Who fell in the same call fell together, whatever the connection: the one nearer to the right plate was better.
function G.order(_, a, b)
  if a.alive ~= b.alive then return a.alive end
  if not a.alive and a.out_at ~= b.out_at then return a.out_at > b.out_at end
  if (a.d.near or 1e9) ~= (b.d.near or 1e9) then return (a.d.near or 1e9) < (b.d.near or 1e9) end
end
function G.done(r) return r:count() <= 1 end
function G.top(r) return {{label = r:say("step"), value = r.data.i}} end
function G.title(r) return r.data.word and r:say("title", {name = r.data.word}) or r:say("wait") end
function G.keys(r) return {{key = "action", label = r:say("key")}} end
function G.best(r, p) return math.floor(((p.out_at or r:now()) - r.t0) / 1000) end
return G
