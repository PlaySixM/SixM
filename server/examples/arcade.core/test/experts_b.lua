-- Test only: how a person who has played a game for weeks plays it, how somebody does who never thinks, and a post. For the games of
-- test/good_b.lua. They get what a head gets (ai.lua: view, others' places, reaction time) and give the same orders; an expert reacts as
-- quickly as the best AI player and makes no mistakes. return function(s) -> {expert = {id = head}, naive = (goes for it, but stupidly), post = (stands), walk = (at random)}
return function(s)
  local A = s.env.require("ai")
  local K = s.env.require("kit")
  local E, N, P = {}, {}, {}
  local sqrt, abs, max, min, sin, cos, rad, floor = math.sqrt, math.abs, math.max, math.min, math.sin, math.cos, math.rad, math.floor
  local dist = K.dist
  local function clamp(v, a, b) return max(a, min(b, v)) end

  function P.any() end   -- stands where it was put
  function N.any(b)      -- walks about
    if not b:every("n", 1500) then return end
    local h = max(6, b.v.half - 2)
    b:go(b:rand(-h, h), b:rand(-h, h))
  end

  -- ---- Paint Run: always the straight way that paints the most for its length, over seams and corners, the bolt first
  function N.paint(b)   -- to any plate that is not one's own
    if b.m.goal and b.m.goal.colour ~= b.p.colour and not b:every("n", 4000) then return end
    local l = {}
    for _, q in ipairs(b.v.list) do if q.colour ~= b.p.colour then l[#l + 1] = q end end
    if #l > 0 then b.m.goal = b:pick(l); b:go(b.m.goal.x, b.m.goal.y) end
  end
  function E.paint(b)
    local p, v, m = b.p, b.v, b.m
    if not v.x_plates then   -- the field as a grid; the seams between plates
      local q = v.list[1]
      v.x_seam = (q.x + 2) % 4
      v.x_plates = {}
      for _, o in ipairs(v.list) do v.x_plates[floor((o.x - v.x_seam) / 4) * 1000 + floor((o.y - v.x_seam) / 4)] = o end
    end
    local function plate(x, y) return v.x_plates[floor((x - v.x_seam) / 4) * 1000 + floor((y - v.x_seam) / 4)] end
    if m.path then
      if b:dist(m.path[1]) < 1.1 or b.t > m.till then m.path = nil else b.next = min(b.next, b.t + 100); return end
    end
    local best, e
    local function try(path, bonus)
      local seen, n, long, x, y, open = {}, 0, 0, p.x, p.y, 0
      for i, q in ipairs(path) do
        local dx, dy = q.x - x, q.y - y
        local d = sqrt(dx * dx + dy * dy)
        for k = .5, d, .5 do
          local o = plate(x + dx * k / d, y + dy * k / d)
          if not o then open = open + .5; if open > 2.5 or k > d - .5 then return end else
            open = 0
            if not seen[o] and o.colour ~= p.colour then n = n + (o.colour == "amber" and 8 or o.colour == "base" and 1 or 1.25) end
            seen[o] = true
          end
        end
        if i == 1 and d > .1 then long = long + 1.5 - ((p.vx or 0) * dx + (p.vy or 0) * dy) / d * .25 end
        long, x, y = long + d, q.x, q.y
      end
      -- What is left round its end.
      local more = 0
      for k = 0, 7 do local o = plate(x + sin(k * .7854) * 4, y + cos(k * .7854) * 4); if o and not seen[o] and o.colour ~= p.colour then more = more + .12 end end
      for _, o in ipairs(b:others()) do if o.colour == p.colour and dist(o, {x = x, y = y}) < 6 then more = more - 1 end end
      local w = (n + more) / (long + 1) + (bonus or 0)
      if not e or w > e then best, e = path, w end
    end
    for i = 0, 15 do for _, far in ipairs({3.5, 7, 11}) do
      local a = i / 16 * 6.2832
      try({{x = p.x + sin(a) * far, y = p.y + cos(a) * far}})
    end end
    for _, axis in ipairs({"x", "y"}) do
      local u, w = p[axis], p[axis == "x" and "y" or "x"]   -- across, along
      local s0 = floor((u - v.x_seam) / 4) * 4 + v.x_seam
      local r0 = floor((w - v.x_seam) / 4) * 4 + v.x_seam
      for _, s in ipairs({s0, s0 + 4}) do for _, dir in ipairs({1, -1}) do for _, side in ipairs({1, -1}) do
        local path, k = {}, side
        for j = 1, 4 do
          local at = dir > 0 and r0 + 4 * j or r0 + 4 - 4 * j
          if abs(at - w) > .6 then
            local a, c = s + .75 * k, at
            path[#path + 1] = axis == "x" and {x = a, y = c} or {x = c, y = a}
            k = -k
          end
        end
        for n = #path, 2, -1 do try({table.unpack(path, 1, n)}) end
      end end end
    end
    if not best or e < .05 then
      local d
      for _, q in ipairs(v.list) do if q.colour ~= p.colour then local f = b:dist(q); if not d or f < d then best, d = {{x = q.x, y = q.y}}, f end end end
    end
    if best then
      m.path, m.till = best, b.t + 3500
      local q = best[1]
      local d = max(.1, b:dist(q))
      b:go(q.x + (q.x - p.x) / d * 1.2, q.y + (q.y - p.y) / d * 1.2)
      b.next = min(b.next, b.t + max(100, (d - 1) / 6 * 1000))
    end
  end

  function N.glass(b)
    if b.p.home or not b:every("n", 700) then return end
    local best, d
    for _, q in ipairs(b.v.list) do
      if q.kind == "glass" and b.v:solid(q) and q.y > b.p.y + 1.2 and q.y < b.p.y + 4.8 then local e = b:dist(q) + b:rand(0, 9); if not d or e < d then best, d = q, e end end
    end
    if best then b:go(best.x, best.y) else b:go(b.p.x, b.p.y + 3) end
  end

  function E.glass(b)
    local p, v, m = b.p, b.v, b.m
    if p.home then return end
    if not v.x_rows then
      v.x_rows = {}
      for _, q in ipairs(v.list) do
        if q.kind == "glass" then
          local k
          for _, r in ipairs(v.x_rows) do if abs(r.y - q.y) < .5 then k = r end end
          if not k then k = {y = q.y, panes = {}}; v.x_rows[#v.x_rows + 1] = k end
          k.panes[#k.panes + 1] = q
        end
      end
      table.sort(v.x_rows, function(x, y) return x.y < y.y end)
    end
    local here = b:under()
    if not here then return end
    b.next = min(b.next, b.t + 100)
    local function known(i)
      local r = v.x_rows[i]
      if not r then return nil end
      local best, d
      for _, q in ipairs(r.panes) do
        if v:solid(q) then
          local good = q.colour == "lime"
          for _, o in ipairs(r.panes) do if o ~= q and abs(o.x - q.x) < 3.3 and not v:solid(o) then good = true end end
          if good then local e = abs(q.x - p.x); if not d or e < d then best, d = q, e end end
        end
      end
      return b:seen("row" .. i, best or false, 300) and best
    end
    local i
    for k, r in ipairs(v.x_rows) do if r.y > p.y + 1.2 and not i then i = k end end
    if not i then return b:go(p.x, p.y + 8) end
    local q = known(i)
    if q then
      local n = known(i + 1)
      if i == #v.x_rows then return b:go(q.x + (q.x - p.x) * .2, q.y + 6) end
      if n then local d = dist(n, q); return b:go(q.x + (n.x - q.x) / d * .5, q.y + (n.y - q.y) / d * .5) end
      return b:go(q.x, q.y + .4)
    end
    local on = here.kind == "glass"
    if m.row ~= i then m.row, m.since = i, b.t end
    local rival, front = false, false
    for _, o in ipairs(b:others()) do
      if not o.home and abs(o.y - p.y) < 2.5 then rival = true end
      if not o.home and o.y > p.y + 1.5 and o.y < p.y + 5 then front = true end   -- somebody is just trying it
    end
    local first = false
    for _, o in ipairs(b.r.players) do first = first or o.home end
    if (front or rival and not first) and b.t - m.since < (front and 1500 or 6000) then return b:go(here.x, on and here.y + .5 or v.x_rows[i].y - 2.2) end
    if m.pick and m.pick.i == i and v:solid(m.pick.q) then return b:go(m.pick.q.x, m.pick.q.y + .4) end
    local best, d
    for _, o in ipairs(v.x_rows[i].panes) do if v:solid(o) then local e = abs(o.x - p.x) + b:rand(0, 2); if not d or e < d then best, d = o, e end end end
    if best then m.pick = {i = i, q = best}; b:go(best.x, best.y + .4) end
  end

  function N.freeze(b) if not b.p.home and b:every("n", 900) then b:go(b.p.x + b:rand(-3, 3), b.p.y + 6) end end
  function E.freeze(b)
    local p, v = b.p, b.v
    if p.home then return b:stop() end
    b.next = min(b.next, b.t + 100)
    if not v.x_field then
      local f = {row = {}, last = -1e9}
      for _, q in ipairs(v.list) do if q.kind == "tile" then f.row[q.y] = f.row[q.y] or {}; f.row[q.y][q.x] = {x = q.x, y = q.y}; f.last = max(f.last, q.y) end end
      for y = f.last, -1e3, -4 do
        local row, up = f.row[y], f.row[y + 4]
        if not row then break end
        for x, c in pairs(row) do
          if not up then c.far = 0 else
            for k = -1, 1 do
              local n = up[x + 4 * k]
              if n and n.far and (k == 0 or row[x + 4 * k] or up[x]) then local d = n.far + (k == 0 and 4 or 5.66); if not c.far or d < c.far then c.far, c.to = d, n end end
            end
          end
        end
        for _ = 1, 9 do for x, c in pairs(row) do for _, k in ipairs({-4, 4}) do   -- along the row first
          local n = row[x + k]
          if n and n.far and (not c.far or n.far + 4 < c.far) then c.far, c.to = n.far + 4, n end
        end end end
      end
      v.x_field = f
    end
    local light
    for _, q in ipairs(v.list) do if q.kind == "wall" then light = q.colour; break end end
    if b:seen("light", light, light == "coral" and 800 or 330) ~= "lime" then if b.to then b:stop() end return end
    local here = b:under()
    local c = here and v.x_field.row[here.y] and v.x_field.row[here.y][here.x]
    if not c then return end
    local aim, n = {x = p.x, y = p.y + 6}, c
    for _ = 1, 5 do   -- as far along that way as one can run straight
      n = n.to
      if not n then break end
      if v:way(p.x, p.y, n.x, n.y, 0, .1) then aim = n end
    end
    if c.far and c.far < 6 then aim = {x = p.x, y = p.y + 8} end
    local d = max(.1, dist(p, aim))
    b:go(aim.x + (aim.x - p.x) / d * 1, aim.y + (aim.y - p.y) / d * 1)
  end

  function N.skyline(b) if not b.p.home and b:every("n", 700) then b:go(b.p.x * .9, b.p.y + 5) end end
  function E.skyline(b)
    local p, v = b.p, b.v
    if p.home then return b:stop() end
    b.next = min(b.next, b.t + 100)
    local HALF = {tile = {2, 2}, pillar = {.5, .5}, beam = {.4, 6}, ramp = {2, 3.76}, glass = {1, 1}}
    b.weak = b.weak or {}
    for _, q in ipairs(v.list) do if q.kind == "glass" and not v:solid(q) and abs(q.y - p.y) < 30 then b.weak[q] = true end end
    -- The beam that sweeps: a hop as it comes.
    for _, q in ipairs(v.moving) do
      if q.kind == "beam" and v:solid(q) and not b.hop_at and b.t > (b.m.hopped or 0) then
        local was
        for i = 0, 12 do
          local t = b.t + i * 60
          local x, y, z, yaw = v:pose(q, t)
          local dx, dy = p.x + (p.vx or 0) * i * .06 - x, p.y + (p.vy or 0) * i * .06 - y
          local c, s = cos(rad(yaw)), sin(rad(yaw))
          local side, along = -dx * s + dy * c, dx * c + dy * s
          if was and side * was <= 0 and abs(side - was) < 6 and abs(along) < 6.4 and abs(z - p.z) < 1.4 then b.hop_at, b.m.hopped = max(b.t, t - 480), t + 350; break end
          was = side
        end
      end
    end
    local here = b:under()
    if not here then for _, q in ipairs(v:around(p.x, p.y, p.z, 7)) do if q.kind == "beam" and not q.motions and abs(q.x - p.x) < .8 and abs(q.y - p.y) < 6.2 then here = q end end end
    if not here or not HALF[here.kind] then return end
    local function open(from, x0, y0, z0)   -- the pieces one can jump to from there
      local hs, hx, hy = HALF[from.kind], v:pose(from)
      local l = {}
      for _, q in ipairs(v.list) do
        local s = HALF[q.kind]
        if s and q ~= from and abs(q.y - y0) < 20 and v:solid(q) and not (q.kind == "beam" and q.motions) and q.colour ~= "dark" then
          local x, y, z = v:pose(q)
          local gap = (y - s[2]) - (hy + hs[2])
          if (y + s[2]) - (hy + hs[2]) > .3 and gap < 3.4 and z - z0 < 2.4 and z - z0 > -3 then
            if q.motions then x = v:pose(q, b.t + max(0, y - s[2] - y0) / 5.6 * 1000 + 250) end
            l[#l + 1] = {q = q, x = x, y = y, z = z, s = s, gap = max(0, gap), side = max(0, abs(x - x0) - s[1] + .3)}
          end
        end
      end
      return l, hs, hx, hy
    end
    local l, hs, hx, hy = open(here, p.x, p.y, p.z)
    local lo, hi = hx - hs[1], hx + hs[1]   -- all of the platform, not only this plate
    if here.kind == "tile" and not here.motions then
      for _ = 1, 4 do for _, q in ipairs(v.list) do
        if q.kind == "tile" and not q.motions and v:solid(q) and abs(q.y - hy) < .1 and abs(q.z - here.z) < .1 then
          if abs(q.x + 2 - lo) < .3 then lo = lo - 4 elseif abs(q.x - 2 - hi) < .3 then hi = hi + 4 end
        end
      end end
    end
    local best, e
    for _, c in ipairs(l) do
      local w = c.side * 1.1 - c.y * .9
      if c.q.kind == "glass" then
        if b.weak[c.q] then w = w + 30 end
        for _, o in ipairs(v.list) do if o.kind == "glass" and o ~= c.q and abs(o.y - c.q.y) < .3 and b.weak[o] then w = w - 6 end end
      end
      if c.gap > 0 or abs(c.x - p.x) < c.s[1] + 1 or c.q.kind ~= here.kind then if not e or w < e then best, e = c, w end end
    end
    if not best then return b:go(p.x, p.y + 4) end
    -- Where on it: as little to the side as it takes, towards the one after it.
    local after
    for _, c in ipairs((open(best.q, best.x, best.y, best.z))) do if not after or abs(c.x - best.x) - c.y < abs(after.x - best.x) - after.y then after = c end end
    local r = best.s[1] - (best.s[1] > 1.5 and .5 or best.s[1] > .9 and .4 or .5)
    local tx = clamp(p.x + ((after and after.x or best.x) - p.x) * .4, best.x - r, best.x + r)
    local ty = min(best.y + best.s[2] - .4, max(best.kind == "beam" and best.y - best.s[2] + .5 or best.y - best.s[2] + 1, p.y + 2.5))
    local edge = hy + hs[2]
    -- Across the gap on a slant only as far as a jump goes: where the line leaves this one, and where it comes to the other.
    local function crossing(x, y)
      local dx, dy = x - p.x, max(.1, y - p.y)
      local out = clamp((edge - p.y) / dy, 0, 1)
      if dx > .05 then out = min(out, max(0, (hi - p.x) / dx)) elseif dx < -.05 then out = min(out, max(0, (lo - p.x) / dx)) end
      local inn = clamp((best.y - best.s[2] - p.y) / dy, 0, 1)
      if dx > .05 then inn = max(inn, (best.x - best.s[1] - p.x) / dx) elseif dx < -.05 then inn = max(inn, (best.x + best.s[1] - p.x) / dx) end
      return max(0, inn - out) * sqrt(dx * dx + dy * dy)
    end
    if best.gap > .2 and crossing(tx, ty) > 3.1 or best.q.motions and abs(best.x - p.x) > best.s[1] + (hs[1] > 1.5 and 1.5 or .3) then
      local wx, wy = clamp(tx, lo + .4, hi - .4), max(p.y, edge - (best.q.motions and .6 or 1))
      if best.q.motions or abs(wx - p.x) > .3 then return b:go(wx, wy) end
    end
    if hs[1] > 1.1 and (v:blocked(tx, ty, p.z, .4) or v:blocked(p.x, p.y + 1.5, p.z, .4)) then tx = p.x + (p.x >= 0 and 1.5 or -1.5) end
    b:go(tx, ty)
  end

  local function best_way(b, foes, half, o)
    local p, v, best, e = b.p, b.v, nil, nil
    local mps, theirs = o.mps or 5.8, o.theirs or 5.9
    for k = 0, 19 do
      local a = k / 20 * 6.2832
      local dx, dy, x, y, near, bad = sin(a), cos(a), p.x, p.y, 99, 0
      local f = {}
      for i, q in ipairs(foes) do f[i] = {q.x, q.y} end
      for i = 1, 7 do
        local nx, ny = clamp(x + dx * mps * .25, -half, half), clamp(y + dy * mps * .25, -half, half)
        if v:blocked(nx, ny, p.z, .35) then bad = bad + 1 else x, y = nx, ny end
        for _, q in ipairs(f) do
          local d = max(.01, sqrt((x - q[1]) ^ 2 + (y - q[2]) ^ 2))
          local s = min(theirs * .25, max(0, d - .1))
          q[1], q[2] = q[1] + (x - q[1]) / d * s, q[2] + (y - q[2]) / d * s
          near = min(near, d - s + i * .12)
        end
      end
      local w = min(near, o.enough or 9) * 1.5 - bad * .6 + ((p.vx or 0) * dx + (p.vy or 0) * dy) * .08
      for _, q in ipairs(f) do w = w + min(12, sqrt((x - q[1]) ^ 2 + (y - q[2]) ^ 2)) * .25 end
      w = w - max(0, max(abs(x), abs(y)) - half * .72) * .5 - (abs(x) > half * .6 and abs(y) > half * .6 and 2 or 0)   -- a corner is a trap
      if o.more then w = w + o.more(x, y, dx, dy) end
      if not e or w > e then best, e = {x = clamp(p.x + dx * 5, -half, half), y = clamp(p.y + dy * 5, -half, half)}, w end
    end
    return best, e
  end

  local function meet(b, o, mps, half, most)
    local x, y = o.x, o.y
    for _ = 1, 3 do
      local t = min(most or 1.2, sqrt((x - b.p.x) ^ 2 + (y - b.p.y) ^ 2) / mps)
      x, y = clamp(o.x + (o.vx or 0) * t, -half, half), clamp(o.y + (o.vy or 0) * t, -half, half)
    end
    return x, y
  end

  local function past(b, x, y, by) local d = max(.3, sqrt((x - b.p.x) ^ 2 + (y - b.p.y) ^ 2)); return x + (x - b.p.x) / d * by, y + (y - b.p.y) / d * by end
  local function marked(b)   -- who has something over the head
    local l, mine = {}, false
    for _, k in pairs(b.v.marks) do if k.session then
      if k.session == b.p.session then mine = true end
      for _, o in ipairs(b.r.players) do if o ~= b.p and o.session == k.session and o.alive and o.x then l[#l + 1] = o end end
    end end
    table.sort(l, function(x, y) return x.pid < y.pid end)
    return l, mine
  end

  function N.hotcase(b)
    local l, mine = marked(b)
    if mine then local o = b:nearest(b:others()); if o and b:every("n", 500) then b:go(o.x, o.y) end return end
    N.any(b)
  end

  function E.hotcase(b)
    local p, half = b.p, b.v.half - .8
    b.next = min(b.next, b.t + 100)
    local l, mine = marked(b)
    if b:seen("mine", mine, 300) then
      local has, best, e = {}, nil, nil
      for _, o in ipairs(l) do has[o] = true end
      for _, o in ipairs(b:others()) do
        if not has[o] then
          local d = b:dist(o)
          local away = ((o.vx or 0) * (o.x - p.x) + (o.vy or 0) * (o.y - p.y)) / max(.5, d)   -- how fast they get away
          local w = d + away * .6 - (o == b.m.after and 2 or 0) - (max(abs(o.x), abs(o.y)) > half - 4 and 2 or 0)
          if not e or w < e then best, e = o, w end
        end
      end
      b.m.after = best
      if best then local x, y = meet(b, best, 5.9, half, 1); b:go(past(b, x, y, 1)) end
      return
    end
    b.m.after = nil
    if #l == 0 then return b:go(p.x * .6, p.y * .6) end
    local others = b:others()
    b:go((function()
      local w = best_way(b, l, half, {more = function(x, y)   -- somebody else nearer to it is the best shield
        local n = 0
        for _, c in ipairs(l) do
          local mine_d, nearer = sqrt((x - c.x) ^ 2 + (y - c.y) ^ 2), 0
          for _, o in ipairs(others) do if o ~= c and dist(o, c) < mine_d - 1 then nearer = 1 end end
          n = n + nearer
        end
        return n * 1.2
      end})
      return w.x, w.y
    end)())
  end

  function N.crown(b)
    local l, mine = marked(b)
    if mine then return N.any(b) end
    if not b:every("n", 600) then return end
    if l[1] then b:go(l[1].x, l[1].y) else b:go(0, 0) end
  end

  function E.crown(b)
    local p, half = b.p, b.v.half - .8
    b.next = min(b.next, b.t + 100)
    local l, mine = marked(b)
    if mine then local w = best_way(b, b:others(), half, {mps = 5.4}); return b:go(w.x, w.y) end
    local c = l[1]
    if c then
      local x, y = meet(b, c, 5.9, half, 1.4)
      return b:go(past(b, x, y, 1))
    end
    for _, k in pairs(b.v.marks) do if not k.session and k.kind == "beacon" then b:go(past(b, k.x, k.y, 1)) end end
  end

  function N.flagrun(b)
    if not b:every("n", 700) then return end
    for _, k in pairs(b.v.marks) do if k.kind == "beacon" then
      if k.session == b.p.session then return N.any(b) end
      for _, o in ipairs(b:others()) do if o.session == k.session then return b:go(o.x, o.y) end end
      if not k.session then return b:go(k.x, k.y) end
    end end
  end

  function E.flagrun(b)
    local p, v, m = b.p, b.v, b.m
    b.next = min(b.next, b.t + 100)
    local half, flag, own, goal = v.half - .8, nil, nil, nil
    for _, k in pairs(v.marks) do if k.kind == "beacon" then flag = k elseif k.colour == p.colour then own = k else goal = k end end
    if not flag or not own or not goal then return end
    local c
    for _, q in ipairs(b.r.players) do if q.session == flag.session and q.alive and q.x then c = q end end
    local foes, mates = b:foes(), b:others(function(o) return o.team == p.team end)
    if c ~= p and b.t > (m.push or 0) then
      local f, d = b:nearest(foes)
      if c and c.team ~= p.team and b:dist(c) < 2.2 then b:shove(c); b:face(c); m.push = b.t + 820
      elseif f and d < 1.9 and c and c.team == p.team and dist(f, c) < 6 then b:shove(f); m.push = b.t + 820
      elseif f and d < 1.7 and not c and dist(f, flag) < 4 then b:shove(f); m.push = b.t + 820
      elseif b.last.face then b:face(nil) end
    end
    if c == p then
      local w = best_way(b, foes, half, {mps = 5.2, enough = 4, more = function(x, y) return (dist(p, goal) - sqrt((x - goal.x) ^ 2 + (y - goal.y) ^ 2)) * 1.1 end})
      if b:dist(goal) < 7 then return b:go(goal.x, goal.y) end
      return b:go(w.x, w.y)
    elseif c and c.team ~= p.team then
      local nearer = 0
      for _, q in ipairs(mates) do if dist(q, c) < b:dist(c) then nearer = nearer + 1 end end
      local x, y = meet(b, c, 5.9, half, 1.6)
      if nearer >= 2 then x, y = x + (own.x - x) * .5, y + (own.y - y) * .5 end   -- two are at it: the others stand in the way
      return b:go(past(b, x, y, .6))
    elseif c then   -- beside ours, between them and the nearest hunter
      local f, e
      for _, q in ipairs(foes) do local d = dist(q, c); if not e or d < e then f, e = q, d end end
      if f then local x, y = meet(b, f, 5.9, half, .6); return b:go(x, y) end
    else
      local nearer = 0
      for _, q in ipairs(mates) do if dist(q, flag) < b:dist(flag) then nearer = nearer + 1 end end
      if nearer < 2 then return b:go(past(b, flag.x, flag.y, .8)) end
      return b:go(flag.x + (own.x - flag.x) * .25 + b.c.side * 3, flag.y + (own.y - flag.y) * .25)
    end
  end

  function N.outbreak(b)
    if b.p.armed == "machete" then
      local o = b:nearest(b:foes())
      if o and b:every("n", 500) then b:go(o.x, o.y); b:shoot(o, .1) end
      return
    end
    N.any(b)
  end

  function E.outbreak(b)
    local p, half = b.p, b.v.half - 1.2
    b.next = min(b.next, b.t + 100)
    local foes = b:foes()
    if p.armed == "machete" then
      local best, e
      for _, o in ipairs(foes) do
        local d = b:dist(o)
        local crowd = 0
        for _, q in ipairs(b:others()) do if q.team == p.team and dist(q, o) < d - 1 then crowd = crowd + 1 end end
        local w = d + crowd * 3 - (o == b.m.after and 2 or 0)
        if not e or w < e then best, e = o, w end
      end
      b.m.after = best
      if not best then return end
      b:shoot(b:dist(best) < 4 and best or nil, .7)
      return (function() local x, y = meet(b, best, 5.9, half, 1.2); b:go(past(b, x, y, 1)) end)()
    end
    local o, d = b:nearest(foes)
    if not o then return end
    local target
    for _, q in ipairs(foes) do local e = b:dist(q); if e < 16 and b:sees(q) and (not target or e < b:dist(target)) then target = q end end
    local aim = b:seen("target", target or false, 350)
    if p.armed and aim and aim == target then b:shoot(aim, b:aim()) elseif b.last.shoot then b:shoot(nil) end
    if d > 17 then return b:go(p.x * .7, p.y * .7) end
    local w = best_way(b, foes, half, {mps = b.last.shoot and 3.2 or 5.8})
    return b:go(w.x, w.y)
  end

  function N.traps(b)
    local p = b.p
    if p.z > 1.5 then
      if b:every("n", 900) then b:key(b:chance(.5) and "action" or "alt") end
      return
    end
    if b:every("n", 900) then b:go((p.x < 0 and -1 or 1) * 5, p.y + 8) end
  end

  local function lines_of(v)
    if v.x_lines then return v.x_lines end
    local l = {}
    for _, q in ipairs(v.list) do if q.colour == "violet" and q.z == 0 then
      local at
      for _, o in ipairs(l) do if q.y - 2 >= o.from - 4.5 and q.y + 2 <= o.to + 4.5 then at = o end end
      if not at then at = {from = q.y - 2, to = q.y + 2, lanes = {{}, {}}}; l[#l + 1] = at end
      at.from, at.to = min(at.from, q.y - 2), max(at.to, q.y + 2)
      table.insert(at.lanes[q.x < 0 and 1 or 2], q)
      l.x = max(l.x or 0, abs(q.x) + 2)
    end end
    for _, q in ipairs(v.list) do for _, o in ipairs(l) do if q.z > 1 and q.y > o.from and q.y < o.to then o.pad = q end end end
    table.sort(l, function(x, y) return x.from < y.from end)
    v.x_lines = l
    return l
  end

  function E.traps(b)
    local p, v, m, t = b.p, b.v, b.m, b.t
    b.next = min(b.next, t + 100)
    local lines = lines_of(v)
    if p.z > 1.5 then
      local ready = b.r.def.top(b.r, p)[2]
      ready = ready and ready.value == b.r:say("ready")
      local near = p.x < 0 and 1 or 2
      local best, e
      for _, l in ipairs(lines) do
        local n = {0, 0}
        for _, o in ipairs(b:foes()) do
          local inn = o.y + (o.vy or 0) * .1 - l.from
          if (o.vy or 0) > 2 and inn > .5 and inn < 2 then n[o.x < 0 and 1 or 2] = n[o.x < 0 and 1 or 2] + 1 end
        end
        if ready and l.pad.colour ~= "dark" and p.y > l.from - 3.5 and p.y < l.to - .2 and n[1] + n[2] > 0 and t > (m.fired or 0) then
          b:key((n[1] >= n[2] and 1 or 2) == near and "action" or "alt")
          m.fired = t + 1500
        end
        local w = l.pad.colour == "dark" and 6 or 0
        for _, o in ipairs(b:foes()) do if o.y < l.from + 1 then w = w - 6 / (1 + (l.from - o.y) * .25) end end
        w = w + abs(p.y - l.from - 2) * .25
        if not e or w < e then best, e = l, w end
      end
      if best then b:go((p.x > 0 and 1 or -1) * abs(best.pad.x), best.from + 2) end
      return
    end
    local l, i
    for k, q in ipairs(lines) do if p.y < q.to and not l then l, i = q, k end end
    if not l then return b:go(p.x, p.y + 6) end
    -- Never stops and never turns back: over it, or off it by a jump as it goes; only where neither is enough it waits in front.
    if m.line ~= i then m.line, m.shut = i, {} end
    local k = p.x < 0 and 1 or 2
    for n = 1, 2 do
      local s = l.lanes[n][1].state ~= "normal"
      if not b:seen("l" .. i .. n, s, s and 300 or 200) then m.shut[n] = nil elseif not m.shut[n] then m.shut[n] = t + 700 end
    end
    local shut, x = m.shut[k], (k == 1 and -1 or 1) * (lines.x / 2 + 1)
    if shut then
      local left = l.to - p.y - 5.8 * max(0, shut - t) / 1000
      if t < shut and left < 5 then if left > 0 then b.hop_at = max(t, shut - 200) end
      elseif p.y < l.from + 1 then
        if not m.shut[3 - k] and shut + 1500 - t > 2000 then return b:go(-x, max(p.y, l.from - 2)) end
        return b:go(p.x, l.from - 1.5)
      end
    end
    b:go(abs(p.x) < 2 and x or p.x, abs(p.x) < 2 and min(l.from - 1, p.y + 3) or l.to + 3)
  end

  function N.pindown(b)
    if not b:every("n", 1500) then return end
    if b.p.colour == "coral" then local o = b:nearest(b:foes()); if o then return b:go(o.x, o.y, {mps = 9}) end end
    local h = b.v.half - 5
    b:go(b:rand(-h, h), b:rand(-h, h), {mps = 10})
  end

  function E.pindown(b)
    local p, v = b.p, b.v
    b.next = min(b.next, b.t + 100)
    local foes, half = b:foes(), v.half - 4
    local h = rad(p.heading or 0)
    local speed = p.speed or 0
    local function clear(x, y)   -- how far straight on from here
      for d = 3, 12, 3 do
        local l = max(.1, dist(p, {x = x, y = y}))
        local cx, cy = p.x + (x - p.x) / l * d, p.y + (y - p.y) / l * d
        if d <= l + 3 and v:blocked(cx, cy, p.z, 1.3) then return d - 3 end
      end
      return 12
    end
    if p.colour ~= "cyan" then
      local o, d = b:nearest(foes)
      if b.prey_e and b.prey_e.alive and b.prey_e.team ~= p.team and b.prey_e.x and b:dist(b.prey_e) < d + 5 then o, d = b.prey_e, b:dist(b.prey_e) end
      b.prey_e = o
      if not o then return b:go(0, 0, {mps = 8}) end
      local x, y = meet(b, o, 17, half, 1.3)
      return b:go(x, y, {mps = d < 6 and max(6, (o.speed or 0) + 2) or 19})
    end
    local best, e
    for k = -7, 8 do
      local a = h + k * .3927
      local dx, dy = sin(a), cos(a)
      local x, y = clamp(p.x + dx * 16, -half, half), clamp(p.y + dy * 16, -half, half)
      local w = sqrt((x - p.x) ^ 2 + (y - p.y) ^ 2) * .5 - abs(k) * (speed > 6 and .9 or .3) + clear(x, y) * .7
      local tm = 16 / 14
      for _, o in ipairs(foes) do
        local ox, oy = o.x + (o.vx or 0) * .7, o.y + (o.vy or 0) * .7
        w = w - 60 / max(3, sqrt((ox - x) ^ 2 + (oy - y) ^ 2)) - 40 / max(3, sqrt((ox - p.x - dx * 7) ^ 2 + (oy - p.y - dy * 7) ^ 2)) * tm
      end
      w = w - max(0, abs(x) + abs(y) - half * 1.3) * .5
      if not e or w > e then best, e = {x, y}, w end
    end
    b:go(best[1], best[2], {mps = 19})
  end

  return {expert = E, naive = N, post = P, walk = {any = N.any}}
end
