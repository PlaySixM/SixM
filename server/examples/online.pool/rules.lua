-- 8-ball rules for online.pool: plain Lua, no msix, so every rule is tested on its own (test.lua).
--
-- Simplified 8-ball:
--   * balls 1-7 are solids, 9-15 stripes, 8 the black; 0 is the cue ball.
--   * the break: any object ball pocketed keeps the turn; the 8 pocketed on the break is put back on the foot spot
--     (not a loss); a scratch on the break is a foul.
--   * open table: the first shot after the break that legally pockets balls of only one group gives the shooter that
--     group (the opponent the other). Balls of both groups: the table stays open, the shooter keeps the turn.
--   * the turn continues while the shooter legally pockets a ball of their own group (any object ball on an open table).
--   * fouls: scratch (cue ball pocketed), no ball hit, wrong ball first (when the shooter's game reports the first
--     ball the cue ball touched and first_contact is on), running out of time. A foul ends the turn; after a scratch
--     the cue ball goes back on the head spot (no ball in hand). Balls pocketed on a foul stay down.
--   * the 8: pocketed when the shooter's own seven are down, without a foul, wins. Pocketed earlier (after the
--     break) or together with a foul loses.
--   * leaving, conceding or disconnecting loses (a forfeit).

local R = {}

R.CUE, R.EIGHT, R.BALLS = 0, 8, 16

function R.group_of(ball)
  if ball >= 1 and ball <= 7 then return "solids" end
  if ball >= 9 and ball <= 15 then return "stripes" end
  if ball == 8 then return "eight" end
  return "cue"
end

local function other(group) return group == "solids" and "stripes" or "solids" end

--- A new rack: every ball on the table, `breaker` (1 or 2) to shoot.
function R.new_game(breaker)
  local on = {}
  for b = 0, 15 do on[b] = true end
  return {on = on, groups = {}, shooter = breaker, breaker = breaker, shots = 0, break_shot = true,
          winner = nil, reason = nil, fouls = {0, 0}, consecutive = {0, 0}}
end

--- Balls of `group` still on the table.
function R.remaining(g, group)
  local n = 0
  for b = 0, 15 do
    if g.on[b] and R.group_of(b) == group then n = n + 1 end
  end
  return n
end

--- What player `p` must hit: "open" (no groups yet), their group, or "eight" once their seven are down.
function R.target(g, p)
  local group = g.groups[p]
  if not group then return "open" end
  if R.remaining(g, group) == 0 then return "eight" end
  return group
end

--- Checks a shot report against the table: nil, or a reason the report cannot be true.
--- shot = {pocketed = {ball, ...}, first_hit = ball | -1 (nothing hit) | nil (unknown)}
function R.check(g, shot)
  if type(shot) ~= "table" or type(shot.pocketed) ~= "table" then return "no pocketed list" end
  local seen = {}
  for _, b in ipairs(shot.pocketed) do
    if math.type(b) ~= "integer" or b < 0 or b > 15 then return "ball " .. tostring(b) .. " does not exist" end
    if seen[b] then return "ball " .. b .. " pocketed twice" end
    if not g.on[b] then return "ball " .. b .. " was not on the table" end
    seen[b] = true
  end
  local f = shot.first_hit
  if f ~= nil then
    if math.type(f) ~= "integer" or f < -1 or f > 15 or f == 0 then return "first ball hit is not a ball" end
    if f > 0 and not g.on[f] then return "first ball hit was not on the table" end
    if f == -1 and #shot.pocketed > 0 and not (#shot.pocketed == 1 and seen[0]) then
      return "balls pocketed with nothing hit"
    end
  end
  return nil
end

--- Applies one shot to the game and returns what happened:
--- {shooter, pocketed (sorted), foul (nil or "scratch" | "no_contact" | "wrong_ball"), continues, assigned
---  (nil or the shooter's new group), winner (nil, 1 or 2), reason, respot_cue, respot_eight, next}
--- opts.first_contact: judge the first ball hit (the report's first_hit) for wrong-ball fouls.
--- Errors on a report R.check refuses; call R.check first.
function R.apply(g, shot, opts)
  opts = opts or {}
  assert(not g.winner, "the game is over")
  local bad = R.check(g, shot)
  if bad then error("invalid shot: " .. bad, 0) end
  local p, opp = g.shooter, 3 - g.shooter
  local pocket, list = {}, {}
  for _, b in ipairs(shot.pocketed) do pocket[b] = true; list[#list + 1] = b end
  table.sort(list)
  local target = R.target(g, p)
  local result = {shooter = p, pocketed = list, continues = false, respot_cue = false, respot_eight = false}

  local first = shot.first_hit
  local foul
  if pocket[0] then
    foul = "scratch"
  elseif first == -1 then
    foul = "no_contact"
  elseif opts.first_contact and first and first > 0 then
    if target == "open" then
      if first == 8 and not g.break_shot then foul = "wrong_ball" end
    elseif target == "eight" then
      if first ~= 8 then foul = "wrong_ball" end
    elseif R.group_of(first) ~= target then
      foul = "wrong_ball"
    end
  end
  result.foul = foul

  for b in pairs(pocket) do
    if b ~= 0 then g.on[b] = false end
  end
  result.respot_cue = pocket[0] == true

  local winner, reason
  if pocket[8] then
    if g.break_shot then
      g.on[8] = true
      result.respot_eight = true
    elseif target == "eight" and not foul then
      winner, reason = p, "eight"
    else
      winner, reason = opp, foul and "eight_foul" or "eight_early"
    end
  end

  if not winner and not foul then
    local solids, stripes = 0, 0
    for b in pairs(pocket) do
      if R.group_of(b) == "solids" then solids = solids + 1 elseif R.group_of(b) == "stripes" then stripes = stripes + 1 end
    end
    if target == "open" then
      if not g.break_shot and (solids > 0) ~= (stripes > 0) then
        local group = solids > 0 and "solids" or "stripes"
        g.groups[p], g.groups[opp] = group, other(group)
        result.assigned = group
      end
      result.continues = solids + stripes > 0
    elseif target ~= "eight" then
      result.continues = (target == "solids" and solids or stripes) > 0
    end
  end

  g.shots = g.shots + 1
  g.break_shot = false
  if foul then
    g.fouls[p] = g.fouls[p] + 1
    g.consecutive[p] = g.consecutive[p] + 1
  else
    g.consecutive[p] = 0
  end
  if winner then
    g.winner, g.reason = winner, reason
  elseif not result.continues then
    g.shooter = opp
  end
  result.winner, result.reason, result.next = winner, reason, g.shooter
  return result
end

--- The shooter ran out of time (or their shot could not be used): a foul, the turn passes.
function R.lose_turn(g, why)
  assert(not g.winner, "the game is over")
  local p = g.shooter
  g.fouls[p] = g.fouls[p] + 1
  g.consecutive[p] = g.consecutive[p] + 1
  g.shooter = 3 - p
  return {shooter = p, pocketed = {}, foul = why or "time", continues = false, next = g.shooter}
end

--- Player `loser` leaves, concedes or disconnects: the other wins.
function R.forfeit(g, loser, reason)
  if g.winner then return end
  g.winner, g.reason = 3 - loser, reason or "forfeit"
end

-- ---- table geometry (table space: metres from the table's centre; x along its length, y across) ------------------

--- A free spot for `ball` on the table's long axis, from x0 outwards (towards `dir`, +1 or -1), clear of every ball in
--- `layout` (ball -> {x, y}). Used to put the cue ball back on the head spot and the 8 on the foot spot.
function R.free_spot(layout, ball, x0, dir, radius, half_length)
  local gap = 2 * radius + 0.002
  local x = x0
  for _ = 1, 64 do
    local clear = true
    for b, p in pairs(layout) do
      if b ~= ball and p then
        local dx, dy = p[1] - x, p[2]
        if dx * dx + dy * dy < gap * gap then clear = false; break end
      end
    end
    if clear then return {x, 0.0} end
    x = x + dir * gap * 0.5
    if math.abs(x) > half_length - radius then dir, x = -dir, x0 end
  end
  return {x0, 0.0}
end

--- Checks reported positions: nil, or why they cannot be. `positions`: ball -> {x, y} for every ball on the table
--- after the shot; `shape`: {half_length, half_width, radius, tolerance, overlap}.
function R.check_layout(positions, on, shape)
  local hl, hw = shape.half_length + shape.tolerance, shape.half_width + shape.tolerance
  local min = 2 * shape.radius - shape.overlap
  local list = {}
  for b = 0, 15 do
    if on[b] then
      local p = positions[b]
      if type(p) ~= "table" then return "ball " .. b .. " has no position" end
      local x, y = p[1], p[2]
      if type(x) ~= "number" or type(y) ~= "number" or x ~= x or y ~= y then return "ball " .. b .. " has no position" end
      if math.abs(x) > hl or math.abs(y) > hw then return "ball " .. b .. " is off the table" end
      list[#list + 1] = {b, x, y}
    end
  end
  for i = 1, #list do
    for j = i + 1, #list do
      local dx, dy = list[i][2] - list[j][2], list[i][3] - list[j][3]
      if dx * dx + dy * dy < min * min then
        return "balls " .. list[i][1] .. " and " .. list[j][1] .. " overlap"
      end
    end
  end
  return nil
end

return R
