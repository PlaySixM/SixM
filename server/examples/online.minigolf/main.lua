-- SixM Online minigolf: turn-based multiplayer minigolf, activity type "minigolf" of online.activities.
--
-- online.activities runs the lobby, the countdown, the reward ledger and its idempotency keys. This resource runs the
-- game itself, entirely on the server:
--   * the course table (config courses): holes with a tee, a cup and optional via points, from a survey;
--   * the turn order: on each hole everyone tees off once in rotation, then the ball furthest from the cup plays;
--   * the strokes: one per shot, +out_penalty when the ball stops outside the hole (it goes back), +1 for a turn that
--     runs out; a hole ends for a player when holed or at max_strokes (picked up);
--   * the shot check: the shooting player's game plays the putt and reports the ball's path. It counts only when the
--     report is for the current turn, starts where the server has the ball, is a plausible putt (length, duration,
--     samples), the shooter's authoritative pose is next to the ball, and "holed" is claimed only at the cup.
--     An implausible report still costs the stroke and the ball stays where it was.
--   * the reward: at the end, through online.activities.finish (key activity:<game>:<character>), only when at least
--     min_paid_players finished the course, and at most daily_paid_games paid games per account per UTC day (kept in
--     the store; per character when the server grants no store). Tied players share a place and its reward.
-- Joining: only here (the 60 m join radius): the activity type refuses activity-join (direct_join = false). A dropped
-- connection keeps the player's place (keep_seat_on_suspend); the resumed session takes it back.
--
-- UI events (sent to every player of the game; "you" marks the recipient's own row):
--   online.minigolf.lobby     {course_id, name, players, max_players, starts_in_ms, names}
--   online.minigolf.hole      {game_id, course_id, name, hole, holes, par, tee{x,y,z,heading}, cup{x,y,z}}
--   online.minigolf.turn      {game_id, turn, hole, shooter, you, stroke, ball{x,y,z}, deadline_ms, balls[{name,x,y,z,holed,you}]}
--   online.minigolf.shot      {game_id, turn, hole, shooter, you, stroke, strokes, path[[x,y,z]...], rest{x,y,z}, holed,
--                              penalty, reason ("ok", "out", "timeout", "implausible", "max")}
--   online.minigolf.scorecard {game_id, course_id, name, final, hole, par[], rows[{name, strokes[], total, position?, cash?, rp?, you}]}
--   online.minigolf.ended     {game_id, reason}
--   and online.objective, online.notify, online.blips (layer "minigolf", kind "golf").
-- UI methods (the game module and the F8 menu, on the player's own connection):
--   online.minigolf.join {course_id?}   online.minigolf.start   online.minigolf.leave
--   online.minigolf.shot {turn, path, holed, duration_ms}
-- Player command (chat "/minigolf ..."): minigolf <session> list | join [course] | start | leave | card | survey ...
--
-- Why an activity type and not an online.missions "custom" stage: minigolf is competitive (places, a reward by place),
-- and a custom stage ends with stage_done/fail for the whole team. online.missions can still wrap a course later: a
-- mission's custom stage would run one game here and call stage_done when its scorecard is final.

local cfg = msix.config
local SOURCE = "online.activities"
local TYPE = "minigolf"

local function now() return msix.time.now_ms() end
local function int(v, default, lo, hi)
  v = math.tointeger(v) or default
  return math.max(lo, math.min(v, hi))
end
local function real(v, default, lo, hi)
  if type(v) ~= "number" or v ~= v then v = default end
  return math.max(lo, math.min(v, hi))
end

local opt = {
  lobby_ms = int(cfg.lobby_ms, 30000, 0, 600000), countdown_s = int(cfg.countdown_s, 3, 0, 10),
  min_players = int(cfg.min_players, 2, 1, 4), max_players = int(cfg.max_players, 4, 1, 4),
  join_radius = real(cfg.join_radius_m, 60, 1, 1000),
  first_turn_ms = int(cfg.first_turn_s, 120, 5, 900) * 1000, turn_ms = int(cfg.turn_s, 45, 5, 600) * 1000,
  afk_turns = int(cfg.afk_turns, 3, 1, 20), max_strokes = int(cfg.max_strokes, 6, 1, 20),
  hole_pause_ms = int(cfg.hole_pause_ms, 5000, 0, 60000), replay_pad_ms = int(cfg.replay_pad_ms, 1200, 0, 10000),
  stance = real(cfg.stance_m, 4.0, 0.5, 50), start_tolerance = real(cfg.start_tolerance_m, 1.0, 0.05, 10),
  cup_tolerance = real(cfg.cup_tolerance_m, 0.75, 0.05, 5), max_shot = real(cfg.max_shot_m, 35, 1, 500),
  max_points = int(cfg.max_path_points, 24, 2, 64), max_shot_ms = int(cfg.max_shot_ms, 20000, 500, 120000),
  require_pose = cfg.require_pose ~= false, out_penalty = int(cfg.out_penalty, 1, 0, 5),
  cash = type(cfg.cash) == "table" and cfg.cash or {}, rp = type(cfg.rp) == "table" and cfg.rp or {},
  min_paid = int(cfg.min_paid_players, 2, 1, 4), daily_paid = int(cfg.daily_paid_games, 5, 0, 1000),
}
local surveyors = {}
for _, a in ipairs(type(cfg.surveyors) == "table" and cfg.surveyors or {}) do surveyors[tostring(a)] = true end

-- ---- course table ---------------------------------------------------------------------------
local function num(v, what)
  if type(v) ~= "number" or v ~= v or v == math.huge or v == -math.huge then error("config: " .. what .. " must be a number", 0) end
  return v
end
local function point(t, what)
  if type(t) ~= "table" then error("config: " .. what .. " must be {x, y, z}", 0) end
  local p = {x = num(t.x, what .. ".x"), y = num(t.y, what .. ".y"), z = num(t.z, what .. ".z")}
  if t.heading ~= nil then p.heading = num(t.heading, what .. ".heading") % 360 end
  return p
end
local function hole_from(h, what)
  if type(h) ~= "table" then error("config: " .. what .. " must be a table", 0) end
  local hole = {par = int(h.par, 2, 1, 10), tee = point(h.tee, what .. ".tee"), cup = point(h.cup, what .. ".cup"), via = {}}
  for k, v in ipairs(type(h.via) == "table" and h.via or {}) do hole.via[k] = point(v, what .. ".via[" .. k .. "]") end
  if #hole.via > 8 then error("config: " .. what .. " has more than 8 via points", 0) end
  return hole
end

local courses, order = {}, {}
for i, c in ipairs(cfg.courses or {}) do
  local where = "courses[" .. i .. "]"
  if type(c.id) ~= "string" or not c.id:match("^[a-z0-9_-]+$") or #c.id > 32 then error("config: " .. where .. ".id must be 1-32 of a-z 0-9 _ -", 0) end
  if courses[c.id] then error("config: duplicate course " .. c.id, 0) end
  local def = {id = c.id, name = tostring(c.name or c.id):sub(1, 48), entrance = point(c.entrance, c.id .. ".entrance"),
               bounds = real(c.bounds_m, 6.0, 0.5, 50), game_course = c.game_course, enabled = c.enabled ~= false, holes = {},
               configured = {}, survey = {}}
  for j, h in ipairs(c.holes or {}) do def.configured[j] = hole_from(h, c.id .. ".holes[" .. j .. "]") end
  if #def.configured > 18 then error("config: " .. c.id .. " has more than 18 holes", 0) end
  for j, h in ipairs(def.configured) do def.holes[j] = h end
  courses[c.id] = def
  order[#order + 1] = c.id
end
local function offered(c) return c.enabled and #c.holes > 0 end
for _, id in ipairs(order) do
  local c = courses[id]
  if not c.enabled then msix.log.info("minigolf course", id, "is disabled in config")
  elseif #c.holes == 0 then msix.log.warn("minigolf course", id, "has no surveyed holes: not offered (minigolf survey)") end
end

-- ---- geometry ---------------------------------------------------------------------------------
local function dist(a, b)
  local dx, dy, dz = a.x - b.x, a.y - b.y, a.z - b.z
  return math.sqrt(dx * dx + dy * dy + dz * dz)
end
local function dist2(a, b)
  local dx, dy = a.x - b.x, a.y - b.y
  return math.sqrt(dx * dx + dy * dy)
end
-- Horizontal distance from p to the segment a-b, and the segment's height there.
local function to_segment(p, a, b)
  local abx, aby = b.x - a.x, b.y - a.y
  local len2 = abx * abx + aby * aby
  local t = 0
  if len2 > 0 then t = math.max(0, math.min(1, ((p.x - a.x) * abx + (p.y - a.y) * aby) / len2)) end
  local x, y = a.x + abx * t, a.y + aby * t
  return math.sqrt((p.x - x) ^ 2 + (p.y - y) ^ 2), a.z + (b.z - a.z) * t
end
-- Is p on the hole: within bounds of its line (tee, via..., cup) and within 3 m of its height there?
local function on_hole(course, hole, p, slack)
  local line = {hole.tee}
  for _, v in ipairs(hole.via) do line[#line + 1] = v end
  line[#line + 1] = hole.cup
  local limit = course.bounds + (slack or 0)
  for k = 1, #line - 1 do
    local d, z = to_segment(p, line[k], line[k + 1])
    if d <= limit and math.abs(p.z - z) <= 3.0 + (slack or 0) then return true end
  end
  return #line == 1 and dist2(p, hole.tee) <= limit
end
local function xyz(p) return {x = p.x, y = p.y, z = p.z} end

-- ---- presentation -----------------------------------------------------------------------------
local function send(session, name, data, nulls)
  if not session then return end
  local ok, err = pcall(msix.ui.send, {session = session, name = name, data = data, nulls = nulls})
  if not ok then msix.log.warn("ui.send", name, "failed:", err) end
end
local function notify(session, text) send(session, "online.notify", {text = text:sub(1, 120)}) end
local function objective(session, text, at)
  if at then send(session, "online.objective", {text = text:sub(1, 120), x = at.x, y = at.y, z = at.z})
  else send(session, "online.objective", {text = ""}) end
end

-- ---- state ------------------------------------------------------------------------------------
local chars = {}      -- session -> character id (active characters)
local accounts = {}   -- session -> account id (the daily cap is per account)
local open = {}       -- scope -> course id -> lobby instance id
local lobbies = {}    -- lobby instance id -> {scope, course, members = {session -> character}}
local games = {}      -- instance id -> game
local game_of = {}    -- session -> instance id of the game it plays
local poses = {}      -- session -> injected test pose (test_pose_resource only)

local function call(fn, ...) return msix.resources.call(SOURCE, fn, ...) end
call("register_type", {id = TYPE, mode = "minigolf", min_players = opt.min_players, max_players = opt.max_players,
     description = "Minigolf: take turns, fewest strokes wins", lobby_ms = opt.lobby_ms, countdown_s = opt.countdown_s,
     direct_join = false, keep_seat_on_suspend = true})

local function pose(session)
  if poses[session] then return poses[session] end
  return msix.world.player_pose({session = session})
end
if type(cfg.test_pose_resource) == "string" and cfg.test_pose_resource ~= "" then
  msix.log.warn("test_pose_resource is set: poses can be replaced by", cfg.test_pose_resource, "(tests only)")
  msix.on("online.test.pose", function(e, info)
    if info.source ~= cfg.test_pose_resource or type(e) ~= "table" or type(e.session) ~= "string" then return end
    if e.clear then poses[e.session] = nil
    elseif type(e.x) == "number" and type(e.y) == "number" and type(e.z) == "number" then poses[e.session] = {x = e.x, y = e.y, z = e.z} end
  end)
end
local function scope_of(session)
  local id = chars[session]
  return id and msix.instances.of({character_id = id}).instance
end

local function open_lobby(scope, course)
  local ok, iid = pcall(call, "create", TYPE, {name = course.name, scope = scope, key = course.id, mode = "minigolf",
                        max_players = opt.max_players, min_players = opt.min_players,
                        rewards = {cash = opt.cash, rp = opt.rp}})
  if not ok then msix.log.error("cannot open minigolf lobby", course.id, iid); return end
  open[scope][course.id] = iid
  lobbies[iid] = {scope = scope, course = course, members = {}}
end
local function ensure_lobbies(scope)
  if not scope then return end
  open[scope] = open[scope] or {}
  for _, id in ipairs(order) do
    if offered(courses[id]) and not open[scope][id] then open_lobby(scope, courses[id]) end
  end
  return open[scope]
end

-- ---- the game -------------------------------------------------------------------------------
local function hole_of(g) return g.course.holes[g.hole] end
local function present(g)
  local list = {}
  for _, id in ipairs(g.order) do
    local p = g.players[id]
    if not p.gone then list[#list + 1] = p end
  end
  return list
end
local function ball_of(g, p) return p.ball or hole_of(g).tee end
local function total(p)
  local t = 0
  for _, s in pairs(p.strokes) do t = t + s end
  return t
end

-- Fewest strokes first; ties keep the join order. Places are shared on a tie (1, 1, 3).
local function ranking(g)
  local list = present(g)
  table.sort(list, function(a, b)
    local ta, tb = total(a), total(b)
    if ta ~= tb then return ta < tb end
    return a.index < b.index
  end)
  local place = 0
  for k, p in ipairs(list) do
    if k == 1 or total(p) ~= total(list[k - 1]) then place = k end
    p.place = place
  end
  return list
end

local function scorecard(g, final)
  local par = {}
  for k, h in ipairs(g.course.holes) do par[k] = h.par end
  local rows = {}
  local list = final and ranking(g) or present(g)
  for _, p in ipairs(list) do
    local strokes = {}
    for k = 1, #g.course.holes do strokes[k] = p.strokes[k] or 0 end
    rows[#rows + 1] = {name = p.name, strokes = strokes, total = total(p), position = final and p.place or nil,
                       cash = final and p.cash or nil, rp = final and p.rp or nil, session = p.session}
  end
  for _, p in ipairs(present(g)) do
    local mine = {}
    for k, r in ipairs(rows) do
      mine[k] = {name = r.name, strokes = r.strokes, total = r.total, position = r.position, cash = r.cash, rp = r.rp,
                 you = r.session == p.session}
    end
    send(p.session, "online.minigolf.scorecard", {game_id = g.id, course_id = g.course.id, name = g.course.name, final = final,
         hole = g.hole, par = par, rows = mine})
  end
  return rows
end

local function choose_shooter(g)
  local list = present(g)
  local n = #list
  if n == 0 then return nil end
  -- Tee shots first, in a rotation that moves one place each hole.
  local start = (g.hole - 1) % n
  for k = 0, n - 1 do
    local p = list[(start + k) % n + 1]
    if not p.holed and not p.teed then return p end
  end
  local cup, best, far = hole_of(g).cup, nil, -1
  for _, p in ipairs(list) do
    if not p.holed then
      local d = dist2(ball_of(g, p), cup)
      if d > far then best, far = p, d end
    end
  end
  return best
end

local next_turn, finish_game  -- forward

local function balls(g, viewer)
  local out = {}
  for _, p in ipairs(present(g)) do
    local b = ball_of(g, p)
    if p.teed and not p.holed then out[#out + 1] = {name = p.name, x = b.x, y = b.y, z = b.z, holed = false, you = p.session == viewer} end
  end
  return out
end

local function start_turn(g, p)
  g.turn = g.turn + 1
  local t = now()
  local first = g.hole == 1 and not g.any_shot
  g.shooter = p
  g.turn_started = t
  g.deadline = t + (first and opt.first_turn_ms or opt.turn_ms)
  g.phase = "turn"
  local b = ball_of(g, p)
  local stroke = (p.strokes[g.hole] or 0) + 1
  for _, q in ipairs(present(g)) do
    send(q.session, "online.minigolf.turn", {game_id = g.id, turn = g.turn, hole = g.hole, shooter = p.name, you = q == p,
         stroke = stroke, ball = xyz(b), deadline_ms = g.deadline - t, balls = balls(g, q.session)})
  end
  objective(p.session, "Your putt: go to your ~y~ball~s~.", b)
  for _, q in ipairs(present(g)) do
    if q ~= p then objective(q.session, "~y~" .. p.name .. "~s~ is putting.") end
  end
end

local function start_hole(g)
  local h = hole_of(g)
  for _, p in ipairs(present(g)) do
    p.ball, p.holed, p.teed = nil, false, false
    p.strokes[g.hole] = 0
  end
  for _, p in ipairs(present(g)) do
    send(p.session, "online.minigolf.hole", {game_id = g.id, course_id = g.course.id, name = g.course.name, hole = g.hole,
         holes = #g.course.holes, par = h.par, tee = {x = h.tee.x, y = h.tee.y, z = h.tee.z, heading = h.tee.heading or 0},
         cup = xyz(h.cup)})
  end
  next_turn(g)
end

next_turn = function(g)
  if g.over then return end
  local p = choose_shooter(g)
  if p then return start_turn(g, p) end
  -- Everyone holed out (or picked up): the scorecard, then the next hole or the end.
  g.phase, g.shooter = "between", nil
  if g.hole >= #g.course.holes then return finish_game(g, "finished") end
  scorecard(g, false)
  g.resume_at = now() + opt.hole_pause_ms
end

-- One stroke of the current shooter. r = {reason, holed, rest, path, penalty}.
local function stroke(g, p, r)
  local h = g.hole
  local cost = 1 + (r.penalty or 0)
  p.strokes[h] = (p.strokes[h] or 0) + cost
  p.teed = true
  g.any_shot = true
  if r.holed then
    p.holed, p.ball = true, xyz(hole_of(g).cup)
  elseif r.rest then
    p.ball = xyz(r.rest)
  end
  local reason = r.reason
  if not p.holed and p.strokes[h] >= opt.max_strokes then
    p.strokes[h] = opt.max_strokes
    p.holed = true
    if reason == "ok" then reason = "max" end
  end
  local path = {}
  for k, q in ipairs(r.path or {}) do path[k] = {q.x, q.y, q.z} end
  local rest = r.holed and xyz(hole_of(g).cup) or r.rest or ball_of(g, p)
  for _, q in ipairs(present(g)) do
    send(q.session, "online.minigolf.shot", {game_id = g.id, turn = g.turn, hole = h, shooter = p.name, you = q == p,
         stroke = p.strokes[h], strokes = p.strokes[h], path = path, rest = xyz(rest), holed = r.holed == true,
         penalty = r.penalty or 0, reason = reason})
  end
  if r.holed then
    local par = hole_of(g).par
    local word = p.strokes[h] == 1 and "a hole in one" or p.strokes[h] < par and "under par" or p.strokes[h] == par and "par" or "over par"
    for _, q in ipairs(present(g)) do notify(q.session, "~y~" .. p.name .. "~s~ holed out: " .. word .. ".") end
  elseif reason == "max" then
    notify(p.session, "Picked up at " .. opt.max_strokes .. " strokes.")
  end
  g.phase, g.shooter = "replay", nil
  g.resume_at = now() + math.min(r.duration_ms or 0, 8000) + opt.replay_pad_ms
  return reason
end

-- Checks a shot report. Returns a stroke result, or nil and a refusal for a report that is not for this turn.
local function judge(g, p, params)
  if math.tointeger(params.turn) ~= g.turn then return nil, "stale: that turn is over" end
  local h = hole_of(g)
  local start = ball_of(g, p)
  local implausible = function(why)
    msix.log.warn("minigolf", g.id, p.id, "shot refused:", why)
    return {reason = "implausible", penalty = 0, why = why}
  end
  local raw = params.path
  if type(raw) ~= "table" or #raw < 2 then return implausible("path needs 2 or more points") end
  if #raw > opt.max_points then return implausible("path has more than " .. opt.max_points .. " points") end
  local path = {}
  for k, q in ipairs(raw) do
    local x, y, z
    if type(q) == "table" then x, y, z = q.x or q[1], q.y or q[2], q.z or q[3] end
    for _, v in ipairs({x, y, z}) do
      if type(v) ~= "number" or v ~= v or v == math.huge or v == -math.huge then return implausible("point " .. k .. " is not x, y, z") end
    end
    path[k] = {x = x, y = y, z = z}
  end
  local duration = math.tointeger(params.duration_ms) or (type(params.duration_ms) == "number" and math.floor(params.duration_ms)) or -1
  if duration < 0 or duration > opt.max_shot_ms then return implausible("duration " .. tostring(params.duration_ms)) end
  if duration > now() - g.turn_started + 1000 then return implausible("the ball rolled longer than the turn lasted") end
  local where = pose(p.session)
  if where then
    if dist(where, start) > opt.stance then return implausible(string.format("shooter %.1f m from the ball", dist(where, start))) end
  elseif opt.require_pose then
    return implausible("no position for the shooter")
  end
  if dist(path[1], start) > opt.start_tolerance then
    return implausible(string.format("path starts %.2f m from the ball", dist(path[1], start)))
  end
  local length = 0
  for k = 2, #path do length = length + dist(path[k - 1], path[k]) end
  if length > opt.max_shot then return implausible(string.format("putt of %.1f m", length)) end
  for k, q in ipairs(path) do
    if not on_hole(g.course, h, q, g.course.bounds + 5) then return implausible("point " .. k .. " far off the hole") end
  end
  local rest = path[#path]
  if params.holed == true then
    if dist2(rest, h.cup) > opt.cup_tolerance or math.abs(rest.z - h.cup.z) > 1.0 then
      return implausible(string.format("holed %.2f m from the cup", dist2(rest, h.cup)))
    end
    return {reason = "ok", holed = true, rest = rest, path = path, penalty = 0, duration_ms = duration}
  end
  if not on_hole(g.course, h, rest) then
    return {reason = "out", holed = false, rest = nil, path = path, penalty = opt.out_penalty, duration_ms = duration}
  end
  return {reason = "ok", holed = false, rest = rest, path = path, penalty = 0, duration_ms = duration}
end

local function shoot(session, params)
  local iid = game_of[session]
  local g = iid and games[iid]
  if not g or g.over then error("not-found: you are not playing minigolf", 0) end
  local p = g.players[chars[session] or ""]
  if not p or p.session ~= session then error("not-found: you are not playing minigolf", 0) end
  if g.phase ~= "turn" or g.shooter ~= p then error("stale: it is not your turn", 0) end
  local r, refusal = judge(g, p, params)
  if not r then error(refusal, 0) end
  p.timeouts = 0
  local reason = stroke(g, p, r)
  if r.reason == "implausible" then notify(session, "~r~Shot not accepted~s~: the stroke counts, the ball stays.") end
  return {accepted = r.reason ~= "implausible", reason = reason, holed = r.holed == true, strokes = p.strokes[g.hole]}
end

-- ---- rewards --------------------------------------------------------------------------------
local function today() return os.date("!%Y-%m-%d") end
local per_account = msix.has_permission == nil or msix.has_permission("store")
if not per_account then msix.log.warn("minigolf: no store permission: daily_paid_games counts per character, not per account") end
-- Reserves one of the account's paid games today for this game (idempotent per game). False when the cap is reached.
-- Per account (store "paid:<day>:<account>"), so a new character does not reset it.
local function reserve_daily(p, iid)
  if opt.daily_paid <= 0 then return false end
  local rec
  if per_account and p.account then
    rec = msix.store.get("paid:" .. today() .. ":" .. p.account)
  else
    rec = msix.characters.data.get({character_id = p.id, key = "minigolf"})
  end
  if type(rec) ~= "table" or rec.schema ~= 1 or rec.day ~= today() or type(rec.paid) ~= "table" then
    rec = {schema = 1, day = today(), paid = {}}
  end
  for _, g in ipairs(rec.paid) do if g == iid then return true end end
  if #rec.paid >= opt.daily_paid then return false end
  rec.paid[#rec.paid + 1] = iid
  if per_account and p.account then
    msix.store.set("paid:" .. today() .. ":" .. p.account, rec, {ttl_s = 2 * 86400})
  else
    msix.characters.data.set({character_id = p.id, key = "minigolf", value = rec})
  end
  return true
end

local function release_game(g)
  for _, p in pairs(g.players) do
    if game_of[p.session] == g.id then game_of[p.session] = nil end
  end
  games[g.id] = nil
end

-- The end of a game in two steps: close_game decides who is paid and hands the finishes to online.activities at once
-- (finish_all writes them down and pays one a turn), end_game shows the result when all are paid (online.activity.ended). The
-- server may cut a call off anywhere (its time limit): every step can run again, and the tick calls it until the game is over.
local PAY_TRIES, PAID_WAIT_MS = 20, 60000
local function end_game(g, results)
  if g.ended then return end
  local paid = {}
  for _, r in ipairs(results or {}) do if r.character_id then paid[r.character_id] = r end end
  local list, n = ranking(g), 0
  for _, p in ipairs(list) do
    p.cash, p.rp = p.want and p.want.cash or 0, p.want and p.want.rp or 0
    local r = paid[p.id]
    if r and p.want then p.cash, p.rp = r.cash or p.cash, r.rp or p.rp end
    if p.want then n = n + 1 end
  end
  g.ended = true
  if g.reason == "finished" then
    scorecard(g, true)
    for _, p in ipairs(list) do
      if p.unpaid == "solo" then notify(p.session, "No reward: minigolf pays when " .. opt.min_paid .. " or more players finish.")
      elseif p.unpaid == "daily_cap" then notify(p.session, "No reward: you had " .. opt.daily_paid .. " paid games today.") end
    end
  end
  for _, p in pairs(g.players) do
    if not p.left_notice then
      send(p.session, "online.minigolf.ended", {game_id = g.id, reason = g.reason})
      objective(p.session, "")
    end
  end
  msix.log.info("minigolf", g.id, g.course.id, "ended:", g.reason, "players", #list, "paid", n)
  release_game(g)
end

local function close_game(g)
  local t = now()
  if g.reported then
    if t - g.reported >= PAID_WAIT_MS then end_game(g) end
    return
  end
  g.pay_at, g.tries = t + 1000, (g.tries or 0) + 1
  local reason = g.reason
  local list = ranking(g)
  local complete = reason == "finished" and g.hole >= #g.course.holes
  local eligible = complete and #list >= opt.min_paid
  -- Unpaid players leave the activity first (their ledger entry stays empty); the paid ones finish in ranking order,
  -- so online.activities' place 1 is the best paid player. The ledger key is activity:<game>:<character>.
  local paid = {}
  for _, p in ipairs(list) do
    p.want, p.unpaid = nil, nil
    local ok, capped = true, false
    if eligible then
      ok, capped = pcall(reserve_daily, p, g.id)
      if not ok then msix.log.warn("minigolf daily cap of", p.id, "unreadable:", capped) end
      capped = ok and not capped
    end
    if eligible and ok and not capped then paid[#paid + 1] = p
    else
      p.unpaid = not eligible and (complete and "solo" or "unfinished") or (capped and "daily_cap" or "error")
      pcall(call, "leave", p.session, "minigolf_unpaid")
    end
  end
  -- Places among the paid players, shared on a tie (1, 1, 3): tied players get the same reward.
  local place, finishes = 0, {}
  for k, p in ipairs(paid) do
    if k == 1 or total(p) ~= total(paid[k - 1]) then place = k end
    p.want = {character_id = p.id, time_ms = t - g.started_at, cash = opt.cash[place] or 0, rp = opt.rp[place] or 0, place = place}
    finishes[k] = p.want
  end
  if #paid > 0 then
    g.asked = true  -- first: a call cut off here still knows the end when it comes
    local ok, err = pcall(call, "finish_all", g.id, finishes)
    if ok then g.reported = t; return end
    msix.log.warn("minigolf finish of", g.id, "refused:", err)
    local never = tostring(err):find("^invalid:") or tostring(err):find("^not%-found:")
    if not never and g.tries < PAY_TRIES then return end  -- the tick asks again
    for _, p in ipairs(paid) do p.want, p.unpaid = nil, "error" end
  end
  pcall(call, "complete", g.id, reason == "finished" and "finished" or "cancelled")
  end_game(g)
end
finish_game = function(g, reason)
  if g.over then return end
  g.over, g.closing, g.reason = true, true, reason
  close_game(g)
end

-- A player is out of the game (left, disconnected, AFK, changed session). The game goes on with the others.
local function drop(g, p, why)
  if p.gone then return end
  p.gone = true
  if game_of[p.session] == g.id then game_of[p.session] = nil end
  for _, q in ipairs(present(g)) do notify(q.session, "~y~" .. p.name .. "~s~ left the game.") end
  msix.log.info("minigolf", g.id, p.id, "out:", why)
  if #present(g) == 0 then return finish_game(g, "cancelled") end
  if #present(g) < opt.min_paid then
    for _, q in ipairs(present(g)) do notify(q.session, "Play on: there is no reward with fewer than " .. opt.min_paid .. " players.") end
  end
  if g.shooter == p then next_turn(g) end
end

-- ---- framework events -----------------------------------------------------------------------
local function ours(e, info) return info.source == SOURCE and type(e) == "table" and e.type == TYPE end

msix.on("online.activity.lobby", function(e, info)
  if not ours(e, info) then return end
  local l = lobbies[e.instance_id]
  if not l then return end
  l.members = {}
  local names = {}
  for _, p in ipairs(e.participants or {}) do
    l.members[p.session] = p.character_id
    names[#names + 1] = tostring(p.name or p.character_id):sub(1, 32)
  end
  for session in pairs(l.members) do
    send(session, "online.minigolf.lobby", {course_id = l.course.id, name = l.course.name, players = e.players or #names,
         max_players = e.max_players or opt.max_players, starts_in_ms = e.starts_in_ms or 0, names = names})
  end
end)

msix.on("online.activity.joined", function(e, info)
  if not ours(e, info) or not lobbies[e.instance_id] then return end
  local c = lobbies[e.instance_id].course
  notify(e.session, "Joined ~y~" .. c.name .. "~s~: the game starts with " .. opt.min_players .. " or more players.")
  objective(e.session, "Wait at ~y~" .. c.name .. "~s~ for the game to start.", c.entrance)
end)

msix.on("online.activity.left", function(e, info)
  if not ours(e, info) then return end
  local l = lobbies[e.instance_id]
  if l then
    l.members[e.session] = nil
    if e.reason ~= "disconnected" then
      send(e.session, "online.minigolf.ended", {game_id = e.instance_id, reason = "left"})
      objective(e.session, "")
    end
  end
  local g = games[e.instance_id]
  if not g or g.closing then return end
  local p = g.players[e.character_id or ""]
  if not p or p.gone then return end  -- already out (AFK): the activity's own event arrives after it
  if e.reason ~= "disconnected" then
    send(e.session, "online.minigolf.ended", {game_id = g.id, reason = "left"})
    objective(e.session, "")
  end
  p.left_notice = true
  drop(g, p, e.reason or "left")
end)

msix.on("online.activity.countdown", function(e, info)
  if not ours(e, info) then return end
  local l = lobbies[e.instance_id]
  if not l then return end
  local lobby = open[l.scope]
  if lobby and lobby[l.course.id] == e.instance_id then
    lobby[l.course.id] = nil
    if offered(l.course) then open_lobby(l.scope, l.course) end
  end
  for _, p in ipairs(e.participants or {}) do
    notify(p.session, e.seconds > 0 and ("Minigolf starts in ~y~" .. e.seconds .. "~s~") or "~y~Tee off!~s~")
  end
end)

msix.on("online.activity.started", function(e, info)
  if not ours(e, info) then return end
  local l = lobbies[e.instance_id]
  if not l then return end
  lobbies[e.instance_id] = nil
  local g = {id = e.instance_id, scope = l.scope, course = l.course, hole = 1, turn = 0, players = {}, order = {},
             started_at = now(), phase = "starting"}
  for _, p in ipairs(e.participants or {}) do
    if p.status == "joined" and not g.players[p.character_id] then
      g.order[#g.order + 1] = p.character_id
      g.players[p.character_id] = {id = p.character_id, session = p.session, name = tostring(p.name or p.character_id):sub(1, 32),
                                   index = #g.order, strokes = {}, timeouts = 0, account = accounts[p.session]}
      game_of[p.session] = g.id
    end
  end
  games[g.id] = g
  msix.log.info("minigolf", g.id, g.course.id, "started with", #g.order, "players")
  start_hole(g)
end)

msix.on("online.activity.ended", function(e, info)
  if not ours(e, info) then return end
  local l = lobbies[e.instance_id]
  if l then
    for session in pairs(l.members) do
      send(session, "online.minigolf.ended", {game_id = e.instance_id, reason = e.reason or "cancelled"})
      objective(session, "")
      if e.reason == "cancelled" then notify(session, "Minigolf needs " .. opt.min_players .. " players: nobody else joined.") end
    end
    lobbies[e.instance_id] = nil
    local lobby = open[l.scope]
    if lobby and lobby[l.course.id] == e.instance_id then lobby[l.course.id] = nil end
  end
  local g = games[e.instance_id]
  if g and g.asked then end_game(g, type(e.results) == "table" and e.results or nil)
  elseif g and not g.closing then finish_game(g, "cancelled") end
end)

-- ---- tick -----------------------------------------------------------------------------------
local next_scope_check = 0
msix.timer.every(250, function()
  local t = now()
  if t >= next_scope_check then
    next_scope_check = t + 1000
    local occupied = {}
    for session in pairs(chars) do
      local scope = scope_of(session)
      if scope then occupied[scope] = true; ensure_lobbies(scope) end
    end
    for scope, list in pairs(open) do
      if not occupied[scope] then
        open[scope] = nil
        for _, iid in pairs(list) do pcall(call, "complete", iid, "cancelled") end
      end
    end
  end
  for _, g in pairs(games) do
    if g.over then
      if g.reported or t >= g.pay_at then close_game(g) end
    elseif g.phase == "turn" and g.shooter and t >= g.deadline then
      local p = g.shooter
      p.timeouts = (p.timeouts or 0) + 1
      notify(p.session, "~r~Out of time~s~: that costs a stroke.")
      stroke(g, p, {reason = "timeout", penalty = 0})
      if p.timeouts >= opt.afk_turns and not p.gone then
        p.left_notice = true
        g.closing = true  -- the activity's own left event is ours
        pcall(call, "leave", p.session, "afk")
        g.closing = false
        send(p.session, "online.minigolf.ended", {game_id = g.id, reason = "afk"})
        objective(p.session, "")
        drop(g, p, "afk")
      end
    elseif (g.phase == "replay" or g.phase == "between") and g.resume_at and t >= g.resume_at then
      g.resume_at = nil
      if g.phase == "between" then
        g.hole = g.hole + 1
        start_hole(g)
      else
        next_turn(g)
      end
    end
  end
end)

-- ---- players ----------------------------------------------------------------------------------
local function near(session, course)
  local p = pose(session)
  return p and dist(p, course.entrance) <= opt.join_radius
end

local function join(session, course_id)
  if not chars[session] then error("no-character: choose a character first", 0) end
  local c = courses[course_id or ""]
  if course_id == nil or course_id == "" then
    -- The nearest offered course, else the first.
    local best, d = nil, math.huge
    local p = pose(session)
    for _, id in ipairs(order) do
      local cc = courses[id]
      if offered(cc) then
        local dd = p and dist(p, cc.entrance) or 0
        if not best or dd < d then best, d = cc, dd end
      end
    end
    c = best
  end
  if not c or not offered(c) then error("not-found: no minigolf course " .. tostring(course_id or "") .. " on this server", 0) end
  if game_of[session] then error("busy: you are already playing minigolf", 0) end
  if not near(session, c) then
    -- Not an error: the menu and chat show the text (0.2.40: the F8 menu showed "refused" for a GPS hint).
    objective(session, "Go to ~y~" .. c.name .. "~s~ to play minigolf.", c.entrance)
    return {joined = false, gps = true, course_id = c.id, name = c.name, text = "GPS set: go to " .. c.name .. " to play"}
  end
  local list = ensure_lobbies(scope_of(session))
  local iid = list and list[c.id]
  if not iid then error("closed: no open minigolf lobby at " .. c.name, 0) end
  call("join", iid, session)
  return {joined = true, course_id = c.id, name = c.name, text = "Joined " .. c.name}
end

-- Everyone is here: a lobby member starts the countdown before lobby_ms runs out (online.activities 1.1 start()).
local function start_now(session)
  for iid, l in pairs(lobbies) do
    if l.members[session] then
      local ok, err = pcall(call, "start", iid)
      if not ok then error((tostring(err):gsub("^not%-enough:", "not-enough:")), 0) end
      return {started = true, text = "Starting " .. l.course.name}
    end
  end
  error("not-found: you are not in a minigolf lobby", 0)
end

local function leave(session)
  if not call("leave", session, "left") then error("not-found: you are not playing minigolf", 0) end
  return {left = true, text = "You left minigolf"}
end

local function card(session)
  local g = games[game_of[session] or ""]
  if not g then error("not-found: you are not playing minigolf", 0) end
  local lines = {}
  for _, r in ipairs(scorecard(g, false)) do lines[#lines + 1] = r.name .. " " .. r.total end
  return {hole = g.hole, holes = #g.course.holes, text = table.concat(lines, ", ")}
end

-- Survey: tee and cup positions from the surveyor's authoritative pose, kept for new games and printed as TOML.
local function hole_toml(h)
  local function p(v, heading)
    local s = string.format("{x = %.3f, y = %.3f, z = %.3f", v.x, v.y, v.z)
    if heading and v.heading then s = s .. string.format(", heading = %.1f", v.heading) end
    return s .. "}"
  end
  local via = {}
  for _, v in ipairs(h.via or {}) do via[#via + 1] = p(v) end
  return string.format("{par = %d, tee = %s, cup = %s, via = [%s]},", h.par or 2, h.tee and p(h.tee, true) or "?",
                       h.cup and p(h.cup) or "?", table.concat(via, ", "))
end
local function survey(session, args, invoker)
  local c = courses[args[3] or ""]
  if not c then error("not-found: no course " .. tostring(args[3]), 0) end
  if args[4] == "list" then
    local out = {}
    for k = 1, math.max(#c.holes, #c.survey) do
      local h = c.survey[k] or c.holes[k]
      out[#out + 1] = h and hole_toml(h) or "# hole " .. k .. " not surveyed"
    end
    local text = "holes = [\n  " .. table.concat(out, "\n  ") .. "\n]"
    msix.log.info("minigolf survey", c.id, text)
    return text
  end
  local ok, info = pcall(msix.session.get, {session = session})
  local allowed = ok and type(info) == "table" and (surveyors[tostring(info.account_id)] or surveyors[tostring(info.display_name)] or
                  surveyors[tostring(info.identity)])
  if not allowed then error("not-permitted: only the server's surveyors can survey holes", 0) end
  local n = math.tointeger(tonumber(args[4] or ""))
  if not n or n < 1 or n > 18 then error("invalid: minigolf survey <course> <hole 1-18> tee|cup|via|par <n>|clear", 0) end
  local h = c.survey[n] or {par = 2, via = {}}
  c.survey[n] = h
  local what = args[5]
  if what == "clear" then c.survey[n] = nil; return "hole " .. n .. " cleared" end
  if what == "par" then h.par = int(tonumber(args[6] or ""), 2, 1, 10); return "hole " .. n .. " par " .. h.par end
  local p = pose(session)
  if not p then error("unavailable: the server has no position for you yet", 0) end
  local at = {x = p.x, y = p.y, z = p.z}
  if what == "tee" then at.heading = (p.heading or 0) % 360; h.tee = at
  elseif what == "cup" then h.cup = at
  elseif what == "via" then
    if #h.via >= 8 then error("invalid: at most 8 via points", 0) end
    h.via[#h.via + 1] = at
  else error("invalid: minigolf survey <course> <hole> tee|cup|via|par <n>|clear|list", 0) end
  -- A hole with a tee and a cup is playable in the next game (in this server run; paste the TOML to keep it). Holes are
  -- played in order: the course is its holes up to the first one with neither a configured nor a complete survey.
  local holes = {}
  for k = 1, 18 do
    local s = c.survey[k]
    local hole = s and s.tee and s.cup and {par = s.par, tee = s.tee, cup = s.cup, via = s.via} or c.configured[k]
    if not hole then break end
    holes[k] = hole
  end
  c.holes = holes
  local line = "hole " .. n .. " " .. hole_toml(h)
  msix.log.info("minigolf survey", c.id, (invoker and invoker.name) or session, line)
  return line
end

-- A command serves a typed chat command and, through msix.ui.register_method, a game or menu request: then its
-- failures are page errors with the reason (msix.ui.error), as online.creator does.
local function serve(fn)
  return function(args, invoker)
    local serving, ui = pcall(msix.ui.call)
    local params = serving and type(ui) == "table" and type(ui.params) == "table" and ui.params or nil
    local ok, r = pcall(fn, args, params, invoker)
    if ok then return r end
    if not serving then error(r, 0) end
    local text = tostring(r)
    local code = text:match("^([%w-]+):") or "refused"
    return msix.ui.error(code:gsub("-", "_"):lower(), (text:gsub("^[%w-]+: ", "")))
  end
end

msix.commands.register("minigolf", "minigolf <session> list | join [course] | start | leave | card | survey <course> ...",
  serve(function(args, _, invoker)
    local session, sub = args[1], args[2]
    if sub == nil or sub == "list" then
      local out = {}
      for _, id in ipairs(order) do
        local c = courses[id]
        out[#out + 1] = id .. " (" .. c.name .. ", " .. (offered(c) and (#c.holes .. " holes") or "not surveyed") .. ")"
      end
      return #out > 0 and table.concat(out, "; ") or "no minigolf courses on this server"
    elseif sub == "join" then return join(session, args[3]).text
    elseif sub == "start" then return start_now(session).text
    elseif sub == "leave" then return leave(session).text
    elseif sub == "card" then return card(session).text
    elseif sub == "survey" then return survey(session, args, invoker)
    end
    error("invalid: minigolf list | join [course] | start | leave | card", 0)
  end))
msix.commands.register("minigolf-join", "minigolf-join <session> [course]: join the minigolf lobby (near a course)",
  serve(function(args, params) return join(args[1], params and params.course_id or args[2]) end))
msix.commands.register("minigolf-start", "minigolf-start <session>: start the lobby's countdown now (2 or more players)",
  serve(function(args) return start_now(args[1]) end))
msix.commands.register("minigolf-leave", "minigolf-leave <session>: leave minigolf",
  serve(function(args) return leave(args[1]) end))
msix.commands.register("minigolf-shot", "minigolf-shot <session>: a putt's result, from the game (UI method only)",
  serve(function(args, params)
    if not params then error("invalid: shots come from the game (online.minigolf.shot)", 0) end
    return shoot(args[1], params)
  end))
msix.ui.register_method({method = "online.minigolf.join", command = "minigolf-join"})
msix.ui.register_method({method = "online.minigolf.start", command = "minigolf-start"})
msix.ui.register_method({method = "online.minigolf.leave", command = "minigolf-leave"})
msix.ui.register_method({method = "online.minigolf.shot", command = "minigolf-shot"})

-- A resumed connection (a new session id, the same character) takes back its place in a lobby or a game.
local function resume(session, id)
  for _, l in pairs(lobbies) do
    for s, c in pairs(l.members) do
      if c == id and s ~= session then l.members[s], l.members[session] = nil, id end
    end
  end
  for _, g in pairs(games) do
    local p = g.players[id]
    if p and not p.gone and not g.over and p.session ~= session then
      if game_of[p.session] == g.id then game_of[p.session] = nil end
      p.session, game_of[session] = session, g.id
      p.account = accounts[session] or p.account
      msix.log.info("minigolf", g.id, id, "resumed as", session)
      local h = hole_of(g)
      send(session, "online.minigolf.hole", {game_id = g.id, course_id = g.course.id, name = g.course.name, hole = g.hole,
           holes = #g.course.holes, par = h.par, tee = {x = h.tee.x, y = h.tee.y, z = h.tee.z, heading = h.tee.heading or 0},
           cup = xyz(h.cup)})
      if g.phase == "turn" and g.shooter then
        local b = ball_of(g, g.shooter)
        send(session, "online.minigolf.turn", {game_id = g.id, turn = g.turn, hole = g.hole, shooter = g.shooter.name,
             you = g.shooter == p, stroke = (g.shooter.strokes[g.hole] or 0) + 1, ball = xyz(b),
             deadline_ms = math.max(0, g.deadline - now()), balls = balls(g, session)})
      end
    end
  end
end

msix.on("session.character_activated", function(e)
  chars[e.session] = e.character_id
  local ok, info = pcall(msix.session.get, {session = e.session})
  accounts[e.session] = ok and type(info) == "table" and info.account_id and tostring(info.account_id) or e.account_id or nil
  resume(e.session, e.character_id)
  ensure_lobbies(scope_of(e.session))
  local list = {}
  for _, id in ipairs(order) do
    local c = courses[id]
    if offered(c) then list[#list + 1] = {id = id, kind = "golf", x = c.entrance.x, y = c.entrance.y, z = c.entrance.z} end
  end
  send(e.session, "online.blips", {layer = "minigolf", blips = list})
end)
local function gone(e)
  if e.session then chars[e.session], poses[e.session], accounts[e.session] = nil, nil, nil end
end
msix.on("session.character_deactivated", gone)
msix.on("session.suspended", gone)
msix.on("session.closed", gone)

-- For tests and other resources: the game a session plays (read only).
msix.exports.define("game", function(session)
  local g = games[game_of[session or ""] or ""]
  if not g then return nil end
  local players = {}
  for _, p in ipairs(present(g)) do
    local strokes = {}
    for k = 1, #g.course.holes do strokes[k] = p.strokes[k] or 0 end
    players[#players + 1] = {name = p.name, session = p.session, strokes = strokes, total = total(p), holed = p.holed,
                             ball = xyz(ball_of(g, p))}
  end
  return {game_id = g.id, course_id = g.course.id, hole = g.hole, turn = g.turn, phase = g.phase,
          shooter = g.shooter and g.shooter.session or nil, players = players}
end)
