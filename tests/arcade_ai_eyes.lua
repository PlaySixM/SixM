-- What a match of people and AI players really did, for tests/arcade-ai-e2e.py, which puts `require("test.eyes").watch()` in front of
-- arcade.core's main.lua and `.answer()` behind it in a copy. It only looks on: it counts what the server says and refuses, and looks
-- twice a second where everybody is.
local E = {matches = {}, refused = {}, stage = {}, added = 0, removed = 0}
local real, now
local M
local COUNT = {"step", "fell", "died", "hit", "shoved", "cut", "car_hit", "car_lost", "key"}
local function is_ai(session) return tostring(session or ""):sub(1, 3) == "ai:" end
local function of(arena) local m = M and M.matches[arena]; return m and E.by and E.by[m] end

function E.watch()
  real, now = msix.arena, msix.time.now_ms
  msix.arena = setmetatable({}, {__index = function(_, name)
    return function(q)
      local ok, r = pcall(real[name], q)
      if not ok then
        local m = M and type(q) == "table" and M.matches[q.arena]
        local what = (m and m.def.id .. " " or "") .. name .. ": " .. tostring(r):gsub("%d+", "N")
        -- Somebody who is just coming back: the match asks again, which is its part.
        if not what:find(": away", 1, true) then E.refused[what] = (E.refused[what] or 0) + 1 end
        error(r, 0)
      end
      if name == "build" then if q.replace then E.stage[q.arena] = {} end; for _, x in ipairs(q.pieces) do table.insert(E.stage[q.arena], x) end end
      if name == "ai_add" then E.added = E.added + 1 elseif name == "ai_remove" then E.removed = E.removed + 1 end
      local rec = name == "ai_do" and of(q.arena)
      if rec then for _, o in ipairs(q.orders) do rec.order[o.session] = o; rec.orders = rec.orders + 1; if o.hop then rec.hops = rec.hops + 1 end if o.shoot then rec.shots = rec.shots + 1 end end end
      return r
    end
  end})
  for _, name in ipairs(COUNT) do
    msix.on("arena." .. name, function(e)
      local rec = of(e.arena)
      if not rec or not rec.m.r or rec.m.phase ~= "play" then return end
      local c = rec.count
      local k = name .. (is_ai(e.session) and "_ai" or "_p")
      c[k] = (c[k] or 0) + 1
      if e.by or e.killer then local b = name .. "_by" .. (is_ai(e.by or e.killer) and "_ai" or "_p"); c[b] = (c[b] or 0) + 1 end
    end)
  end
end

local function dist(a, b) return math.sqrt((a.x - b.x) ^ 2 + (a.y - b.y) ^ 2) end
-- Where one stood for so long, what it was told and what is round it: enough to build it again.
local function why(rec, p, s)
  local o, out = rec.order[p.session] or {}, {}
  out[1] = ("%s at %.1f,%.1f,%.2f on %s go %s mps %s bold %s seed %s round %d:"):format(p.name, s.x, s.y, s.z, tostring(s.piece), o.go and ("%.1f,%.1f"):format(o.go.x, o.go.y) or "-", tostring(o.mps), tostring(o.bold), tostring(rec.m.seed), rec.m.round)
  for _, x in ipairs(E.stage[rec.arena] or {}) do
    if dist(x, s) < 9 and #out < 14 then out[#out + 1] = ("%s:%s@%.1f,%.1f,%.1f,%s%s"):format(x.id, x.kind, x.x, x.y, x.z or 0, tostring(x.yaw or 0), x.motion and "*" .. tostring(x.motion.type or "") or "") end
  end
  return table.concat(out, " ")
end
local function look()
  local t = now()
  for arena, m in pairs(M.matches) do
    local rec = E.by[m]
    if not rec then
      rec = {m = m, game = m.def.id, arena = arena, at = t, orders = 0, hops = 0, shots = 0, count = {}, moved = {}, still = {}, hung = 0, rounds = {}, ai = 0, people = 0, missing = 0, teams = "", order = {}, stuck = {}}
      for _, p in ipairs(m.list) do if p.ai then rec.ai = rec.ai + 1 else rec.people = rec.people + 1 end end
      E.by[m], E.matches[#E.matches + 1] = rec, rec
    end
    local r = m.r
    if m.phase == "play" and r and not r.over then
      local ok, st = pcall(real.state, {arena = arena})
      local where = {}
      for _, s in ipairs(ok and type(st.players) == "table" and st.players or {}) do where[s.session] = s end
      if rec.seen ~= r then   -- the first look at a round
        rec.seen, rec.last = r, {}
        rec.go = rec.go or t
        local side = {}
        for _, p in ipairs(r.players) do
          local s = where[p.session]
          if p.alive and not (s and s.x and (s.piece or s.in_car)) then rec.missing = rec.missing + 1; rec.who = p.name .. (s and s.x and (" %.1f,%.1f,%.1f"):format(s.x, s.y, s.z) or " nowhere") end
          if p.team then side[p.team] = side[p.team] or {0, 0}; side[p.team][p.ai and 2 or 1] = side[p.team][p.ai and 2 or 1] + 1 end
        end
        local text = {}
        for k, v in ipairs(side) do text[k] = v[1] .. "+" .. v[2] end
        if #text > 0 then rec.teams = rec.teams .. (rec.teams == "" and "" or ",") .. table.concat(text, "/") end
      end
      for _, p in ipairs(r.players) do
        local s, was = where[p.session], rec.last[p]
        if p.ai and p.alive and p.here and not p.down and not p.home and s and s.x then
          if not was or was.placed ~= p.placed then rec.last[p] = {x = s.x, y = s.y, at = t, ax = s.x, ay = s.y, placed = p.placed, air = 0}
          else
            local d = dist(s, was)
            rec.moved[p.pid] = (rec.moved[p.pid] or 0) + d
            was.x, was.y = s.x, s.y
            if dist(s, {x = was.ax, y = was.ay}) > 1 then was.ax, was.ay, was.at = s.x, s.y, t end
            if t - was.at > (rec.still[p.pid] or 0) then rec.still[p.pid] = t - was.at end
            if t - was.at > 12000 and not rec.stuck[p.pid] then rec.stuck[p.pid] = why(rec, p, s) end
            was.air = not (s.piece or s.in_car or p.car) and was.air + 1 or 0
            if was.air > rec.hung then rec.hung, rec.hung_at = was.air, ("%.1f,%.1f,%.1f"):format(s.x, s.y, s.z) end
          end
        else rec.last[p] = nil end
      end
    elseif m.phase == "pause" and rec.done ~= r then
      rec.done = r
      local out = {}
      for _, p in ipairs(r.list or {}) do
        out[#out + 1] = ("%s%d:%d:%g:%s"):format(p.ai and "" or "+", p.pid, r.place[p], p.score, p.home and ("h%.0f"):format((p.home - r.t0) / 1000) or p.out_at and ("o%.0f"):format((p.out_at - r.t0) / 1000) or "up")
      end
      rec.rounds[#rec.rounds + 1] = {ms = m.lengths[#m.lengths], alone = r.alone and true, text = table.concat(out, ",")}
    end
  end
  for _, rec in ipairs(E.matches) do if rec.m.phase == "over" and not rec.over then rec.over = t end end
  msix.timer.after(500, look)
end

function E.answer()
  M, E.by = require("match"), setmetatable({}, {__mode = "k"})
  msix.timer.after(500, look)
  msix.commands.register("eyes", "for the test", function(a)
    if a[1] == "refused" then
      local out = {}
      for what, n in pairs(E.refused) do out[#out + 1] = n .. " x " .. what end
      table.sort(out)
      return "eyes " .. #out .. " " .. table.concat(out, "; "):sub(1, 1800)
    elseif a[1] == "ai" then return ("eyes added=%d removed=%d"):format(E.added, E.removed)
    elseif a[1] == "room" then   -- how many AI players the server still has room for: none is left over when it is all of them
      local r = real.open({id = "eyes", origin = {x = 0, y = 0, z = 900, heading = 0}})
      local n = 0
      while n < 200 and pcall(real.ai_add, {arena = r.arena, name = "Eye"}) do n = n + 1 end
      real.close({arena = r.arena})
      return "eyes room=" .. n
    end
    local rec
    for _, x in ipairs(E.matches) do if x.game == a[2] then rec = x end end   -- the last match of that game
    if not rec then return "eyes none" end
    if a[1] == "stuck" then local out = {}; for _, x in pairs(rec.stuck) do out[#out + 1] = x end return "eyes " .. table.concat(out, " | "):sub(1, 1900) end
    if a[1] == "round" then
      local r = rec.rounds[tonumber(a[3])]
      return r and ("eyes ms=%d alone=%s list=%s"):format(r.ms, tostring(r.alone or false), r.text) or "eyes none"
    end
    local out = {("ai=%d people=%d phase=%s round=%d of=%d orders=%d hops=%d shots=%d missing=%d hung=%d rounds=%d faults=%d broken=%s"):format(rec.ai, rec.people, rec.m.phase, rec.m.round, rec.m.rounds,
      rec.orders, rec.hops, rec.shots, rec.missing, rec.hung, #rec.rounds, rec.m.faults, tostring(rec.m.was_broken or false))}
    if rec.go then out[#out + 1] = "load=" .. rec.go - rec.at end
    if rec.over then out[#out + 1] = "took=" .. rec.over - rec.at end
    if rec.teams ~= "" then out[#out + 1] = "teams=" .. rec.teams end
    if rec.who then out[#out + 1] = "who=" .. rec.who:gsub(" ", "_") end
    if rec.hung_at then out[#out + 1] = "hung_at=" .. rec.hung_at end
    for k, v in pairs(rec.count) do out[#out + 1] = k .. "=" .. v end
    local far, still = {}, {}
    for _, p in ipairs(rec.m.list) do if p.ai then far[#far + 1], still[#still + 1] = ("%.0f"):format(rec.moved[p.pid] or 0), ("%.0f"):format((rec.still[p.pid] or 0) / 1000) end end
    out[#out + 1] = "moved=" .. table.concat(far, ",")
    out[#out + 1] = "still=" .. table.concat(still, ",")
    return "eyes " .. table.concat(out, " ")
  end)
end
return E
