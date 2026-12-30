-- SixM Online races: checkpoint races as activity types of online.activities.
--
--   race.foot     on-foot checkpoint trials (the first live activity)
--   race.vehicle  bring-your-own-vehicle races (off unless vehicles_enabled; needs a native
--                 vehicle capability)
--
-- Each enabled race always has one open instance. Players join it only on purpose: "race join <id>" or the menu
-- (online.activities.join). 0.2.43 (player report: a race started by itself for a player who was just cruising and then
-- kept them on "return to start"): driving or walking into a start area no longer joins anything, it only says how to
-- join (start_hint). online.activities runs the lobby and the countdown; this resource validates progress from the
-- server's authoritative poses every tick and reports finishes, which online.activities rewards once.
--
-- Starting (0.2.43): a race needs min_racers (2) racers; in a vehicle race each must drive their own car (one racer
-- per car: a passenger or a racer on foot does not count and is taken out at the countdown with the reason). Too few
-- and the race is cancelled with "Race cancelled: need at least 2 racers in separate cars". grid_lead_s before the
-- lobby ends, every eligible racer (wherever they are) is placed with their car on a two-wide grid behind the start
-- line facing down the road (online.race.grid). The game module freezes the placed car (or racer on foot) until GO,
-- at most 15 s (adapters/larp NativePresenter stepGridHold); a racer who still moves off their slot before GO is put
-- back on it. Removal: a racer who has not reached the start line
-- start_timeout_s after GO, or makes no progress toward the next checkpoint for [idle] idle_s, leaves the race as with
-- Leave Race (the race screen, objective and blips are cleared). A race left with fewer than min_racers racers (a
-- finisher still counts) ends at once: cancelled when nobody finished, else finished (the rest DNF).
--
-- Progress rules (server only; clients claim nothing):
--   * only the next checkpoint in order counts; it counts when the path between two accepted
--     poses passes within its radius, measured horizontally, with a vertical band (bridges and
--     ramps, a car's height against the checkpoint's);
--   * a pose further from the last accepted one than the mode's speed allows is refused, and
--     nothing counts until the player is again somewhere they could have reached; the path into
--     that next accepted pose never counts (a death, a teleport or a respawn breaks continuity);
--   * observations missing for longer than max_gap_ms also break continuity (a shorter gap
--     still counts, so one lost sample at speed does not drop a checkpoint);
--   * a stalled connection costs nothing (1.1): a racer who was moving and whose position stands still for up to STALL_MS
--     may be as far on as a road speed allows, and passes the checkpoints they drove through meanwhile;
--   * positions: finished first (in finish order), then lap, checkpoint and distance to the next;
--     racers who left are not counted.
--
-- UI events (SIXM_ONLINE_EVENTS.md): online.race.lobby/countdown/checkpoint/position/finished/
-- results/missed/respawn/ended, online.objective (always with a position when the player must go
-- somewhere, empty text to clear) and online.notify.
-- Leaving the route (0.2.41, [abandon] in config.toml): a racer who stays far from the rest of the race is warned
-- with a countdown and then leaves it, as with Leave Race (not finished). "Far" is measured to the nearest point of
-- the remaining route (the line through the last checkpoint passed and those still ahead, the whole loop while laps
-- remain), never to the start, and a long leg allows more room (its roads may curve). Only while the race runs and
-- the racer has not finished; never during a death, the respawn after it, a checkpoint respawn or any other jump no
-- vehicle makes (the first respawn_ignore_s after it); never for a short detour or a crash (confirm_s off the route
-- before the warning); the countdown pauses while the racer heads back and stops as soon as they are back.
-- Command: race <session> list | join <race id> | leave | respawn
--   ui-list | ui-join <id> | ui-leave | ui-route <id>: F8 > Online > Races (online.races.* UI methods, server/gameplay.cpp);
--   each answers with the race list (menu() below).
--   respawn: back to your last checkpoint (or the start line), facing the next checkpoint. The
--   game places the character (and the vehicle it drives) there; the path there never counts.

local cfg = msix.config
local speed = cfg.speed or {}
local tick_ms = math.max(50, cfg.tick_ms or 100)
local position_ms = math.max(200, cfg.position_interval_ms or 500)
local slack = speed.slack_m or 3.0
local vertical = math.max(1.0, cfg.vertical_tolerance_m or 8.0)
local max_gap_ms = math.max(tick_ms, cfg.max_gap_ms or 1500)
local respawn_cooldown_ms = math.max(0, cfg.respawn_cooldown_ms or 3000)
local respawn_grace_ms = 5000  -- the game needs a moment to place the character after a respawn
local missed_hint_ms = 5000    -- at most one "missed checkpoint" hint this often
local limits = {
  foot = (speed.foot_max_mps or 12.0) * (speed.foot_tolerance or 1.25),
  vehicle = (speed.vehicle_max_mps or 90.0) * (speed.vehicle_tolerance or 1.2),
}
local best_mps = {foot = math.max(1, tonumber(speed.foot_best_mps) or 9.0), vehicle = math.max(1, tonumber(speed.vehicle_best_mps) or 60.0)}
local SOURCE = "online.activities"

-- Leaving the route ([abandon] in config.toml; see the header).
local ab = type(cfg.abandon) == "table" and cfg.abandon or {}
local function setting(v, default, lo)
  v = tonumber(v)
  if v == nil or v ~= v then return default end
  return math.max(lo, v)
end
local abandon = {
  enabled = ab.enabled ~= false,
  foot_m = setting(ab.foot_off_route_m, 250, 50),         -- off the route: farther than this from it, on foot
  vehicle_m = setting(ab.vehicle_off_route_m, 500, 50),   -- ... in a vehicle race
  leg_factor = setting(ab.leg_factor, 0.5, 0),            -- a leg of L metres allows max(the above, L * leg_factor)
  confirm_ms = setting(ab.confirm_s, 3, 0) * 1000,        -- off the route this long before the warning
  grace_ms = setting(ab.grace_s, 30, 5) * 1000,           -- the warning's countdown
  returning_m = setting(ab.returning_m, 15, 1),           -- the countdown pauses while the racer gets this much
  returning_ms = setting(ab.returning_s, 5, 1) * 1000,    --   closer every returning_s
  max_ms = setting(ab.max_off_route_s, 180, 30) * 1000,   -- off the route this long in all leaves even while heading back
  ignore_ms = setting(ab.respawn_ignore_s, 10, 0) * 1000, -- after a death, a respawn or a jump nothing counts this long
  teleport_m = setting(ab.teleport_m, 100, 20),           -- a jump this far beyond what a vehicle covers is a teleport
  dead_ms = setting(ab.dead_max_s, 120, 10) * 1000,       -- a death without a respawn event stops pausing after this
  check_ms = math.max(100, math.tointeger(ab.check_ms) or 500),
}

-- Starting and staying in a race (0.2.43; see the header). Solo races and shared cars exist only in test fixtures
-- (test_pose_resource set): a real server always needs two racers in separate cars.
local test_fixture = type(cfg.test_pose_resource) == "string" and cfg.test_pose_resource ~= ""
local min_racers = math.max(test_fixture and 1 or 2, math.tointeger(cfg.min_racers) or 2)
local separate_cars = cfg.separate_cars ~= false or not test_fixture
if cfg.start_join == true then
  msix.log.warn("start_join is no longer supported (0.2.43): players join a race only with race join or the menu")
end
local start_hint = cfg.start_hint ~= false
-- Joining like GTA Online (0.2.43, owner; [auto_join]): each start has a circle (online.race.areas, drawn by the game).
-- A driver (in their own car; standing, for a foot race) in no race who stays inside it, slower than stop_mps, for
-- hold_s joins that race's lobby (the objective line counts down "Joining <race>... 3"); in the lobby it reads
-- "Waiting for players (1/2)". Leaving the circle (beyond leave_m) before the race starts takes them out of the lobby
-- ("Left <race>"). Decided here from the server's accepted positions only. Rolling through joins nothing. After any
-- race or lobby ends for a player, they must leave the circle once before it can join them again (no rejoin loop).
local auto_cfg = type(cfg.auto_join) == "table" and cfg.auto_join or {}
local auto = {
  enabled = auto_cfg.enabled ~= false,
  radius = setting(auto_cfg.radius_m, 10, 2),        -- the circle at each start
  stop = setting(auto_cfg.stop_mps, 2, 0.1),          -- stopped: slower than this (m/s, horizontal)
  hold_ms = setting(auto_cfg.hold_s, 5, 1) * 1000,    -- stopped in the circle this long joins
}
auto.leave = math.max(setting(auto_cfg.leave_m, 15, 3), auto.radius + 1)  -- out beyond this before the start: leaves
local AUTO_EVERY_MS = 250
local HINT_EVERY_MS = 300000                                     -- one hint per race and player at most this often
local grid_lead_ms = setting(cfg.grid_lead_s, 5, 0) * 1000       -- the grid is placed this long before the lobby ends
local start_timeout_ms = setting(cfg.start_timeout_s, 45, 10) * 1000  -- not at the start line this long after GO: out
local START_WARN_MS = 20000                                      -- the last seconds of that show a countdown
local idle_cfg = type(cfg.idle) == "table" and cfg.idle or {}
local idle = {
  enabled = idle_cfg.enabled ~= false,
  ms = setting(idle_cfg.idle_s, 90, 20) * 1000,         -- no progress toward the next checkpoint this long: out
  warn_ms = setting(idle_cfg.warn_s, 20, 5) * 1000,     -- the last seconds of that show a countdown
  progress_m = setting(idle_cfg.progress_m, 15, 1),     -- progress: this much closer to the next checkpoint than before
}
idle.warn_ms = math.min(idle.warn_ms, idle.ms)

local prompts                 -- press E at a start (below)
local races, order = {}, {}   -- race id -> definition (enabled only); ids in config order
local open = {}               -- server world instance -> race id -> lobby id
local runs = {}               -- instance id -> run {race, racers, started, ...}
local chars = {}              -- session -> character id (active characters)
local inside = {}             -- session -> race id whose start area it is in
local poses = {}              -- session -> injected test pose (test_pose_resource only)
-- [auto_join]: the last sampled position (speed), the wait in a circle {race, since, shown}, "must leave the circle once
-- before it joins them" (set whenever a player is back in free roam: a race or lobby ended or was left, a login), and
-- "was in a race at the last check".
local samples, waits, away, was_busy = {}, {}, {}, {}

local function now() return msix.time.now_ms() end

local function num(v, what)
  if type(v) ~= "number" or v ~= v or v == math.huge or v == -math.huge then error("config: " .. what .. " must be a number", 0) end
  return v
end
local function point(t, what)
  if type(t) ~= "table" then error("config: " .. what .. " must be {x, y, z, radius}", 0) end
  local p = {x = num(t.x, what .. ".x"), y = num(t.y, what .. ".y"), z = num(t.z, what .. ".z"), radius = num(t.radius, what .. ".radius")}
  if p.radius <= 0 or p.radius > 100 then error("config: " .. what .. ".radius must be 0-100 m", 0) end
  return p
end

for i, r in ipairs(cfg.races or {}) do
  local where = "races[" .. i .. "]"
  if type(r.id) ~= "string" or not r.id:match("^[a-z0-9_-]+$") or #r.id > 32 then error("config: " .. where .. ".id must be 1-32 of a-z 0-9 _ -", 0) end
  if races[r.id] then error("config: duplicate race " .. r.id, 0) end
  if r.mode ~= "foot" and r.mode ~= "vehicle" then error("config: " .. r.id .. ".mode must be foot or vehicle", 0) end
  local def = {id = r.id, name = tostring(r.name or r.id):sub(1, 48), mode = r.mode, laps = math.max(1, math.min(math.tointeger(r.laps) or 1, 20)),
               description = tostring(r.description or ""):sub(1, 160),
               max_players = math.max(2, math.min(math.tointeger(r.max_players) or 8, 16)),
               min_players = math.max(min_racers, math.tointeger(r.min_players) or min_racers),
               start = point(r.start, r.id .. ".start"), checkpoints = {},
               rewards = {cash = r.cash or {}, rp = r.rp or {}, dnf_cash = r.dnf_cash or 0, dnf_rp = r.dnf_rp or 0}}
  for j, c in ipairs(r.checkpoints or {}) do def.checkpoints[j] = point(c, r.id .. ".checkpoints[" .. j .. "]") end
  if #def.checkpoints < 2 or #def.checkpoints > 64 then error("config: " .. r.id .. " needs 2-64 checkpoints", 0) end
  -- The road's direction at the start line (start.heading, clockwise degrees from north), else toward checkpoint 1.
  local first = def.checkpoints[1]
  if r.start.heading ~= nil then
    def.heading = num(r.start.heading, r.id .. ".start.heading") % 360
  else
    def.heading = math.deg(math.atan(first.x - def.start.x, first.y - def.start.y)) % 360
  end
  -- Route length (start, checkpoints, and the loop back while laps remain), for the race list.
  local len, prev = 0, def.start
  local short = 0  -- the shortest way: from edge to edge of the circles, every corner cut
  local function edge(a, b) return math.max(0, math.sqrt((a.x - b.x) ^ 2 + (a.y - b.y) ^ 2) - a.radius - b.radius) end
  for _, c in ipairs(def.checkpoints) do
    len = len + math.sqrt((c.x - prev.x) ^ 2 + (c.y - prev.y) ^ 2)
    short = short + edge(prev, c)
    prev = c
  end
  short = def.laps * short + (def.laps - 1) * (edge(prev, first) - edge(def.start, first))
  def.best_ms = math.floor(short / best_mps[r.mode] * 1000)  -- a faster finish is not paid (reward_of)
  if def.laps > 1 then
    local lap = len - math.sqrt((first.x - def.start.x) ^ 2 + (first.y - def.start.y) ^ 2) +
                math.sqrt((first.x - prev.x) ^ 2 + (first.y - prev.y) ^ 2)
    len = len + lap * (def.laps - 1)
  end
  def.length_m = math.floor(len + 0.5)
  if r.mode == "vehicle" and not cfg.vehicles_enabled then
    msix.log.info("race", r.id, "is a vehicle race and vehicles_enabled is false: not offered")
  else
    races[r.id] = def
    order[#order + 1] = r.id
  end
end

local function call(fn, ...) return msix.resources.call(SOURCE, fn, ...) end
for _, mode in ipairs({"foot", "vehicle"}) do
  call("register_type", {id = "race." .. mode, mode = mode, min_players = min_racers, max_players = 16,
       description = mode == "foot" and "Checkpoint trial on foot" or "Checkpoint race in your own vehicle",
       requirements = {mode = mode}, lobby_ms = cfg.lobby_ms or 20000, countdown_s = cfg.countdown_s or 3})
end

-- ---- presentation ------------------------------------------------------------------------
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
local function xyzr(c) return {x = c.x, y = c.y, z = c.z, radius = c.radius} end

-- Back in freemode: no objective and no GPS destination. A race guides the player only after they chose
-- it (Join in the Online menu, or walking into its start): joining must not send you to a race.
local function intro(session)
  away[session] = true  -- back in free roam: a start's circle joins them only after they left it once
  objective(session, "")
end

-- ---- poses -------------------------------------------------------------------------------
-- A racer in a car is measured from the car: the avatar's own position stops moving while it rides
-- (report 2026-12-14: checkpoints never counted from a vehicle). Only while the player is with the car,
-- though: a seat the game no longer drives (the client lost or removed the car and the player went on without
-- it) leaves the car parked where it last was, and the race would measure the player there (report
-- 0.2.40: nothing happened at a race start 46 m from the parked car). The server holds a driving player's own
-- position at the car, so the two agree within metres while the car is driven.
local CAR_WITH_PLAYER_M = 30
-- A shared street car (stolen from traffic) that the player drives does as well: seat_of knows only SixM's own vehicles.
local function street_car(session)
  if type(msix.npcs) ~= "table" or type(msix.npcs.street_car) ~= "function" then return nil end
  local ok, v = pcall(msix.npcs.street_car, {session = session})
  return ok and type(v) == "table" and type(v.x) == "number" and type(v.y) == "number" and type(v.z) == "number" and v or nil
end
local function pose(session)
  if poses[session] then return poses[session] end
  local p = msix.world.player_pose({session = session})
  local id = chars[session]
  if not p or not id then return p end
  local ok, seat = pcall(msix.vehicles.seat_of, {character_id = id})
  local at
  if ok and seat then
    local got, v = pcall(msix.vehicles.get, {vehicle_id = seat.vehicle_id})
    if not got or type(v) ~= "table" or type(v.location) ~= "table" then return p end
    at = v.location
  else
    at = street_car(session)
    if not at then return p end
  end
  if type(at.x) ~= "number" or type(at.y) ~= "number" or type(at.z) ~= "number" then return p end
  local lx, ly = at.x - p.x, at.y - p.y
  if lx * lx + ly * ly > CAR_WITH_PLAYER_M * CAR_WITH_PLAYER_M then return p end
  local car = {}
  for k, value in pairs(p) do car[k] = value end
  car.x, car.y, car.z = at.x, at.y, at.z
  if at.heading then car.heading = at.heading end
  return car
end
-- The pose, or nil for a session the server no longer has (a disconnect not yet reported): never an error in the tick.
local function safe_pose(session)
  local ok, p = pcall(pose, session)
  return ok and type(p) == "table" and p or nil
end

local function near_player(session, at)
  local ok, p = pcall(msix.world.player_pose, {session = session})
  if not ok or type(p) ~= "table" then return true end
  local dx, dy = at.x - p.x, at.y - p.y
  return dx * dx + dy * dy <= CAR_WITH_PLAYER_M * CAR_WITH_PLAYER_M
end
-- The car a player drives, for the separate-cars rule: the driver's seat (seat 0) of a car that is with them.
-- Returns the vehicle id ("street:<entity>" for a street car), or nil and why not ("passenger" or "no-car").
local function driven_car(session, character_id)
  local ok, seat = pcall(msix.vehicles.seat_of, {character_id = character_id})
  if not ok or type(seat) ~= "table" or seat.vehicle_id == nil then
    local s = street_car(session)
    if s and tostring(s.entity) ~= "" and near_player(session, s) then return "street:" .. tostring(s.entity) end
    return nil, "no-car"
  end
  if seat.seat ~= 0 then return nil, "passenger" end
  local got, v = pcall(msix.vehicles.get, {vehicle_id = seat.vehicle_id})
  local at = got and type(v) == "table" and v.location
  if type(at) == "table" and type(at.x) == "number" and type(at.y) == "number" and not near_player(session, at) then
    return nil, "no-car"  -- a car left behind
  end
  return seat.vehicle_id
end
local WHY = {
  ["no-car"] = "~r~You need to drive a car~s~ to race.",
  passenger = "~r~Passengers can't race:~s~ every racer needs their own car.",
}
if type(cfg.test_pose_resource) == "string" and cfg.test_pose_resource ~= "" then
  msix.log.warn("test_pose_resource is set: poses can be replaced by", cfg.test_pose_resource, "(tests only)")
  msix.on("online.test.pose", function(e, info)
    if info.source ~= cfg.test_pose_resource or type(e) ~= "table" or type(e.session) ~= "string" then return end
    if e.clear then poses[e.session] = nil
    elseif type(e.x) == "number" and type(e.y) == "number" and type(e.z) == "number" then
      poses[e.session] = {x = e.x, y = e.y, z = e.z}
    end
  end)
end

local function dist(a, b)
  local dx, dy, dz = a.x - b.x, a.y - b.y, a.z - b.z
  return math.sqrt(dx * dx + dy * dy + dz * dz)
end
-- Does the path a -> b cross checkpoint c? Horizontally within c.radius at its closest approach, and
-- within the vertical band there. Returns the crossing point on the path, or nil.
local function crossing(a, b, c)
  local abx, aby = b.x - a.x, b.y - a.y
  local len2 = abx * abx + aby * aby
  local t = 0
  if len2 > 0 then t = math.max(0, math.min(1, ((c.x - a.x) * abx + (c.y - a.y) * aby) / len2)) end
  local x, y, z = a.x + abx * t, a.y + aby * t, a.z + (b.z - a.z) * t
  local dx, dy = x - c.x, y - c.y
  if dx * dx + dy * dy > c.radius * c.radius or math.abs(z - c.z) > vertical then return nil end
  return {x = x, y = y, z = z}
end
-- Clockwise degrees from north in the server frame (the frame's heading convention), from a toward b.
local function heading(a, b)
  local h = math.deg(math.atan(b.x - a.x, b.y - a.y))
  return h < 0 and h + 360 or h
end

-- A point `ahead` metres along heading h (clockwise degrees from north) and `right` metres to its right.
local function along(p, h, ahead, right)
  local r = math.rad(h)
  local fx, fy = math.sin(r), math.cos(r)  -- forward; right is (fy, -fx)
  return {x = p.x + fx * ahead + fy * right, y = p.y + fy * ahead - fx * right, z = p.z}
end

-- ---- start grid --------------------------------------------------------------------------
-- report 0.2.42: no dedicated start line, the direction was confusing. Before GO every racer (0.2.43: wherever
-- they are) is placed on a slot of a two-wide grid behind the start line, facing down the road (the race's start
-- heading, toward checkpoint 1 unless start.heading says otherwise); the game places the character and the car it drives
-- (online.race.grid, as a checkpoint respawn). Vehicle slots are 4 m apart side by side and rows 8 m apart (a car is
-- about 2 m by 5 m), so cars never overlap. Until GO a racer who leaves their slot by more than HOLD_M is put back on
-- it (the game module also freezes the placed car or racer until GO; this covers a game that could not).
local start_grid = cfg.start_grid == true
local GRID = {foot = {first = 2.0, row = 1.6, half = 0.9}, vehicle = {first = 6.0, row = 8.0, half = 2.0}}
local ON_SLOT_M = {foot = 2.5, vehicle = 6.0}   -- a racer this close to their slot is on it
local HOLD_M = {foot = 2.0, vehicle = 4.0}      -- once on it, moving further than this before GO puts them back
local HOLD_EVERY_MS, HOLD_RESEND_MS, PLACE_RETRY_MS = 250, 1500, 8000
local function grid_slot(race, i)
  local g = GRID[race.mode]
  local row, col = (i - 1) // 2, (i - 1) % 2
  local p = along(race.start, race.heading, -(g.first + row * g.row), col == 0 and -g.half or g.half)
  p.heading = race.heading
  return p
end

-- ---- leaving the route -------------------------------------------------------------------
local function flat(a, b)
  local dx, dy = a.x - b.x, a.y - b.y
  return math.sqrt(dx * dx + dy * dy)
end
-- Horizontal distance from p to the leg a-b, the leg's length and the leg's point nearest to p.
local function to_leg(p, a, b)
  local abx, aby = b.x - a.x, b.y - a.y
  local len2 = abx * abx + aby * aby
  local k = 0
  if len2 > 0 then k = math.max(0, math.min(1, ((p.x - a.x) * abx + (p.y - a.y) * aby) / len2)) end
  local q = {x = a.x + abx * k, y = a.y + aby * k, z = a.z + (b.z - a.z) * k}
  return flat(p, q), math.sqrt(len2), q
end
-- How far beyond its room p is from a route (points in order; one point is an area): the smallest excess over the
-- legs (each leg's room is max(base, its length * leg_factor)), the distance to the route and its nearest point.
local function off_route(p, route, base)
  local excess, near, at = math.huge, math.huge, nil
  for i = 1, math.max(1, #route - 1) do
    local a = route[i]
    local d, len, q = to_leg(p, a, route[i + 1] or a)
    excess = math.min(excess, d - math.max(base, len * abandon.leg_factor))
    if d < near then near, at = d, q end
  end
  return excess, near, at
end

-- One player, one check. w: their state (a table kept per run); p: the latest pose or nil; base: the room.
-- Returns "warn", "count" (with the seconds left), "back", "abandon" or nil (nothing to show).
local function watch(w, p, t, route, base)
  if not p or #route == 0 then w.last_t = nil; return nil end  -- no observation: nothing counts
  local dt = w.last_t and math.max(0, math.min(t - w.last_t, 1000)) or 0
  w.last_t = t
  local prev = w.prev
  w.prev = {x = p.x, y = p.y, z = p.z}
  -- A jump no vehicle makes (the game's respawn after a death, a placement, a teleport): a fresh start, after a while.
  if prev and flat(prev, p) > abandon.teleport_m + limits.vehicle * dt / 1000 then w.jumped(t) end
  local excess, near, at = off_route(p, route, base)
  if excess <= 0 then  -- on the route: a warning goes at once (a respawn at a checkpoint included)
    local was = w.warned
    w.off_ms, w.warned, w.left_ms, w.ref_d, w.returning = 0, nil, nil, nil, nil
    return was and "back" or nil
  end
  if w.dead and t - w.dead < abandon.dead_ms then return nil end
  if w.ignore_until and t < w.ignore_until then return nil end
  w.off_ms = (w.off_ms or 0) + dt
  if w.off_ms < abandon.confirm_ms then return nil end
  if w.off_ms >= abandon.max_ms then return "abandon" end
  -- Heading back: closer by returning_m over the last returning_s.
  if not w.ref_d then w.ref_d, w.ref_t = near, t
  elseif t - w.ref_t >= abandon.returning_ms then
    w.returning = w.ref_d - near >= abandon.returning_m
    w.ref_d, w.ref_t = near, t
  end
  if not w.warned then
    w.warned, w.left_ms = true, abandon.grace_ms
    return "warn", math.ceil(w.left_ms / 1000), at
  end
  if not w.returning then w.left_ms = w.left_ms - dt end
  if w.left_ms <= 0 then return "abandon" end
  return "count", math.ceil(w.left_ms / 1000), at
end
-- A new watch state. jumped(t) (a jump no vehicle makes, Respawn at Checkpoint) and respawned(t) (the server's respawn
-- after a death): nothing counts for respawn_ignore_s, and a warning already shown starts its countdown again.
local function new_watch()
  local w = {}
  w.jumped = function(t)
    w.off_ms, w.ref_d, w.returning = 0, nil, nil
    w.ignore_until = math.max(w.ignore_until or 0, t + abandon.ignore_ms)
    if w.warned then w.left_ms = abandon.grace_ms end
  end
  w.respawned = function(t)
    w.dead = nil
    w.jumped(t)
  end
  return w
end

-- ---- instances ---------------------------------------------------------------------------
local function open_instance(scope, id)
  local r = races[id]
  local ok, iid = pcall(call, "create", "race." .. r.mode, {name = r.name, scope = scope, key = r.id, mode = r.mode, max_players = r.max_players,
                        min_players = r.min_players, rewards = r.rewards})
  if not ok then msix.log.error("cannot open race", id, iid); return end
  open[scope][id] = iid
  runs[iid] = {scope = scope, race = r, racers = {}, started = false}
end
local function ensure_lobbies(scope)
  if not scope then return end
  open[scope] = open[scope] or {}
  for _, id in ipairs(order) do
    if not open[scope][id] then open_instance(scope, id) end
  end
  return open[scope]
end
local function scope_of(session)
  local id = chars[session]
  return id and msix.instances.of({character_id = id}).instance
end
local next_scope_check = 0

-- Racers still in the race (not left or disconnected), finished ones included.
local function present(run)
  local n = 0
  for _, r in pairs(run.racers) do if not r.gone then n = n + 1 end end
  return n
end

-- Where a respawn puts the racer: the last checkpoint they passed (the start line before the first),
-- facing the checkpoint they are heading to.
local function respawn_point(run, racer)
  local cps = run.race.checkpoints
  local target = cps[racer.cp + 1] or cps[1]
  local from
  if racer.cp > 0 then from = cps[racer.cp]
  elseif racer.lap > 1 then from = cps[#cps]
  else return {x = run.race.start.x, y = run.race.start.y, z = run.race.start.z, heading = run.race.heading} end  -- down the road
  return {x = from.x, y = from.y, z = from.z, heading = heading(from, target)}
end

local function checkpoint_event(run, racer)
  local cps, laps = run.race.checkpoints, run.race.laps
  local total = #cps
  local best = racer.best_lap
  if racer.finished then
    return send(racer.session, "online.race.checkpoint", {index = total, total = total, lap = laps, laps = laps, best_lap_ms = best}, {"next", "after"})
  end
  local idx = racer.cp + 1
  local after
  if idx < total then after = cps[idx + 1] elseif racer.lap < laps then after = cps[1] end
  local last = idx == total and racer.lap >= laps
  -- from: the point before `next` (the start, or the previous checkpoint), so the game can stand a gate across the leg;
  -- finish: `next` is the finish line (a checkered gate, FINISH).
  local from = idx > 1 and cps[idx - 1] or (racer.lap > 1 and cps[total] or run.race.start)
  local data = {index = idx, total = total, lap = racer.lap, laps = laps, next = xyzr(cps[idx]), best_lap_ms = best,
                from = {x = from.x, y = from.y, z = from.z}, finish = last}
  local nulls
  if after then data.after = xyzr(after) else nulls = {"after"} end
  send(racer.session, "online.race.checkpoint", data, nulls)
  racer.away_shown = nil
  objective(racer.session, last and "Go to the ~y~finish~s~." or "Go to the ~y~checkpoint~s~.", cps[idx])
end

-- The rest of the race for one racer: the last checkpoint passed (the start line before the first), the checkpoints
-- ahead, and the whole loop again while laps remain.
local function route_of(run, racer)
  local cps = run.race.checkpoints
  local from
  if racer.cp > 0 then from = cps[racer.cp]
  elseif racer.lap > 1 then from = cps[#cps]
  else from = run.race.start end
  local list = {from}
  for i = racer.cp + 1, #cps do list[#list + 1] = cps[i] end
  if racer.lap < run.race.laps then
    for i = 1, racer.cp do list[#list + 1] = cps[i] end
  end
  return list
end

local function standings(run)
  local list = {}
  for _, r in pairs(run.racers) do
    if not r.gone then list[#list + 1] = r end
  end
  local cps = run.race.checkpoints
  table.sort(list, function(a, b)
    if a.finished ~= b.finished then return a.finished end
    if a.finished then return a.position < b.position end
    if a.lap ~= b.lap then return a.lap > b.lap end
    if a.cp ~= b.cp then return a.cp > b.cp end
    if a.crossed_at and b.crossed_at then
      if a.crossed_at ~= b.crossed_at then return a.crossed_at < b.crossed_at end
      return a.character_id < b.character_id
    end
    local na, nb = cps[a.cp + 1], cps[b.cp + 1]
    local da = a.anchor and dist(a.anchor, na) or math.huge
    local db = b.anchor and dist(b.anchor, nb) or math.huge
    if da ~= db then return da < db end
    return a.character_id < b.character_id
  end)
  return list
end

-- The results so far (finishers in order), to every finisher still here: the result card's table.
local function send_results(run, final, rows)
  if not rows then
    rows = {}
    for _, r in pairs(run.racers) do
      if r.finished then rows[#rows + 1] = {position = r.position, name = r.name, time_ms = r.time_ms} end
    end
    table.sort(rows, function(a, b) return a.position < b.position end)
  end
  if #rows == 0 then return end
  while #rows > 16 do table.remove(rows) end
  for _, racer in pairs(run.racers) do
    if not racer.gone and (final or racer.finished) then
      send(racer.session, "online.race.results", {race_id = run.race.id, final = final, rows = rows})
    end
  end
end

-- What the finish reports: nothing but the time, unless somebody finished faster than the route allows. That finish earns
-- nothing (never a punishment: the place, the time and the result card stay), and it takes no prize from those behind it.
local function reward_of(run, racer, elapsed)
  if elapsed < run.race.best_ms then
    run.unpaid, racer.too_fast = true, true
    msix.log.warn("race", run.race.id, racer.character_id, "finished in", elapsed, "ms, the route allows", run.race.best_ms, ": not paid")
    return {time_ms = elapsed, cash = 0, rp = 0}
  end
  if not run.unpaid then return {time_ms = elapsed} end
  local place = 1
  for _, r in pairs(run.racers) do if r ~= racer and r.report and not r.too_fast then place = place + 1 end end
  local w = run.race.rewards
  return {time_ms = elapsed, cash = w.cash[place] or 0, rp = w.rp[place] or 0}
end

-- One finish a turn: a payment is several writes, and a call has a time limit. Who crossed the line in the same turn waits for
-- the next ones, in the order they crossed. A call that is cut off is tried again (retry_at): online.activities pays once.
local turn_used, crossings = false, 0
local function finish(iid, run, racer, t)
  if not racer.crossed_at then crossings = crossings + 1; racer.crossed_at, racer.crossed_n = t, crossings end
  local elapsed = racer.crossed_at - run.start_ms
  racer.report = racer.report or reward_of(run, racer, elapsed)  -- decided once, also when the finish is tried again
  if turn_used then racer.retry_at = t; return end
  turn_used = true
  racer.retry_at = t + 1000
  local ok, res = pcall(call, "finish", iid, racer.character_id, racer.report)
  if not ok then msix.log.warn("finish of", racer.character_id, "refused:", res); return end
  racer.finished, racer.position, racer.time_ms = true, res.position, elapsed
  checkpoint_event(run, racer)
  objective(racer.session, "")
  send(racer.session, "online.race.finished", {position = res.position, racers = present(run), time_ms = elapsed,
       best_lap_ms = racer.best_lap, cash = res.awarded_cash or res.cash, rp = res.awarded_rp or res.rp})
  if racer.too_fast then notify(racer.session, "No prize: that time is shorter than the route allows") end
  send_results(run, false)
  if not run.dnf_at then run.dnf_at = t + (cfg.dnf_timeout_s or 60) * 1000 end
end

-- Racers over the line whose finish is not through yet, the first one first.
local function finish_waiting(iid, run, t)
  local first
  run.waits = false  -- the race does not end over their heads (at most 15 s)
  for _, r in pairs(run.racers) do
    if r.crossed_at and not r.finished and not r.gone then
      run.waits = run.waits or t - r.crossed_at < 15000
      if t >= r.retry_at and (not first or r.crossed_n < first.crossed_n) then first = r end
    end
  end
  if first then finish(iid, run, first, t) end
end

-- One racer, one pose: accept or refuse it, then credit the next checkpoint if the path hit it.
local function start_at_line(run, racer, p, t)
  if not p then return false end
  local slot = run.slots and run.slots[racer.session]
  local on_slot = slot and flat(p, slot) <= ON_SLOT_M[run.race.mode]
  -- A grid slot still on its way (the game places after collision loads): wait for it a moment, so the jump onto the
  -- slot is not a refused pose. After that the start area counts as before.
  if slot and not on_slot and t < (run.start_ms or 0) + respawn_grace_ms then return false end
  if not on_slot and dist(p, run.race.start) > run.race.start.radius then return false end
  racer.anchor, racer.moved_at = {x = p.x, y = p.y, z = p.z, t = t}, t
  racer.progress_at, racer.best_d, racer.idle_shown, racer.start_shown = t, nil, nil, nil
  checkpoint_event(run, racer)
  return true
end

local function credit(iid, run, racer, t)
  local cps = run.race.checkpoints
  racer.progress_at, racer.best_d = t, nil  -- a checkpoint is progress; the next one is measured afresh
  if racer.idle_shown then racer.idle_shown = nil end
  racer.cp = racer.cp + 1
  if racer.cp == #cps then
    local lap_ms = t - racer.lap_start
    if run.race.laps > 1 and (not racer.best_lap or lap_ms < racer.best_lap) then racer.best_lap = lap_ms end
    if racer.lap >= run.race.laps then
      finish(iid, run, racer, t)
      return true
    end
    racer.lap, racer.cp, racer.lap_start = racer.lap + 1, 0, t
  end
  checkpoint_event(run, racer)
  return false
end

-- Lag: a racer's position stands still at the server while they drive on, then arrives far ahead.
local STALL_MS = 15000
local STALL = {foot = {from = 2, pace = 9}, vehicle = {from = 5, pace = 45}}  -- m/s: was moving; a plausible pace meanwhile
-- The checkpoints a racer who went from a to b (moved metres) can have gone through on the way: each one lies before b, and
-- the way over it is no longer than a road with its bends.
local function credit_stall(iid, run, racer, a, b, moved, budget, t)
  local cps, from, used = run.race.checkpoints, a, 0
  budget = math.min(budget, moved * 1.5)
  for _ = 1, #cps do
    local cp = cps[racer.cp + 1]
    local to, on = math.max(0, flat(from, cp) - cp.radius), math.max(0, flat(cp, b) - cp.radius)
    if used + to + on > budget or flat(from, cp) > flat(from, b) + cp.radius then return false end
    if credit(iid, run, racer, t) then return true end
    from, used = cp, used + to
  end
  return false
end

local function advance(iid, run, racer, t)
  if racer.crossed_at then return end  -- finish_waiting
  local p = safe_pose(racer.session)
  racer.seen = p and {x = p.x, y = p.y, z = p.z} or nil  -- where the racer really is (refused or not): the route check
  if not p then return end  -- a missing observation: the anchor's age decides whether the next path counts
  local a = racer.anchor
  if not a then
    -- Not at the line yet. A racer whose grid placement is still on its way is told to return only after a while.
    if not start_at_line(run, racer, p, t) and racer.grid_wait and t >= racer.grid_wait then
      racer.grid_wait = nil
      objective(racer.session, "Return to the ~y~start~s~.", run.race.start)
    end
    return
  end
  local allowed = limits[run.race.mode] * (t - a.t) / 1000 + slack
  local moved = dist(a, p)
  local stall, budget = STALL[run.race.mode], nil
  local step = racer.seen_at and dist(racer.seen_at, p) or 0  -- since the last look, refused or not
  racer.seen_at = {x = p.x, y = p.y, z = p.z}
  if step > 0.01 then
    local still = t - (racer.moved_at or t)
    if still > 2 * tick_ms and still <= STALL_MS and (racer.pace or 0) >= stall.from and not racer.broken then
      budget = math.max(stall.pace, math.min(racer.pace, limits[run.race.mode])) * still / 1000 + slack
      allowed = math.max(allowed, budget)
    end
    if racer.moved_at and t > racer.moved_at then racer.pace = step / ((t - racer.moved_at) / 1000) end
    racer.moved_at = t
  end
  if moved > allowed then
    -- Refused: the next accepted pose starts a new path (never a chord across the jump).
    racer.broken, racer.pace = true, 0  -- a jump is no speed
    if racer.placing_until and t < racer.placing_until then return end  -- a respawn on its way: expected
    racer.refused = racer.refused + 1
    if not racer.warned then
      racer.warned = true
      msix.log.warn("race", run.race.id, racer.character_id, "pose refused: moved", math.floor(moved), "m, at most",
                    math.floor(allowed), "m allowed")
      local text
      if moved > 200 then text = "~r~Off the route.~s~ Respawn to go back to your last checkpoint."
      elseif run.race.mode == "foot" then text = "~r~Too fast for a foot race.~s~ Checkpoints don't count in a vehicle."
      else text = "~r~Too fast.~s~ Checkpoints don't count." end
      notify(racer.session, text)
    end
    return
  end
  racer.warned = false
  local here = {x = p.x, y = p.y, z = p.z, t = t}
  -- The path counts only when it joins two consecutive observations: never across a refused pose, a
  -- respawn or a long gap in observations.
  local continuous = not racer.broken and t - a.t <= max_gap_ms
  racer.broken = false
  racer.anchor = here
  if not continuous then return end
  if budget then return credit_stall(iid, run, racer, a, here, moved, budget, t) end
  local cps = run.race.checkpoints
  local from = a
  for _ = 1, #cps do  -- a long path can pass more than one checkpoint, in order
    local hit = crossing(from, here, cps[racer.cp + 1])
    if not hit then break end
    if credit(iid, run, racer, t) then return end
    from = hit
  end
  -- Passing the checkpoint after the one you need: a short hint to go back for it.
  local idx = racer.cp + 1
  local after = cps[idx + 1]
  if after and crossing(from, here, after) and t >= (racer.missed_at or 0) + missed_hint_ms then
    racer.missed_at = t
    send(racer.session, "online.race.missed", {index = idx, total = #cps})
  end
end

-- ---- leaving a race (any way) ------------------------------------------------------------
-- Racers still taking part for the "at least min_racers" rule: those racing and those who finished (a finisher who
-- closed the result card still holds their place; the others race on to the DNF timer).
local function taking_part(run)
  local n, finished = 0, false
  for _, r in pairs(run.racers) do
    if r.finished then finished = true end
    if r.finished or not r.gone then n = n + 1 end
  end
  return n, finished
end
local function lobby_count(run)
  local n = 0
  for _ in pairs(run.lobby or {}) do n = n + 1 end
  return n
end

-- After someone left (Leave Race, removed, disconnected): a race left with fewer than min_players ends at once for the
-- rest. Before GO it is cancelled; while it runs it is cancelled when nobody finished, else it ends as finished.
local function after_drop(iid, run)
  if run.ending or runs[iid] ~= run then return end
  local reason
  if run.started then
    local n, finished = taking_part(run)
    if n >= run.race.min_players then return end
    reason = finished and "finished" or "cancelled"
    run.end_note = finished and "Race over: not enough racers left." or "~r~Race cancelled:~s~ not enough racers left."
  elseif run.counting then
    if lobby_count(run) >= run.race.min_players then return end
    reason, run.end_note = "cancelled", "~r~Race cancelled:~s~ not enough racers left."
  else
    return  -- a lobby: online.activities cancels it at the end of its time if it is still short
  end
  run.ending = true
  msix.log.info("race", run.race.id, "ends:", reason, "(fewer than", run.race.min_players, "racers left)")
  local ok, err = pcall(call, "complete", iid, reason)
  if not ok then
    msix.log.warn("race", run.race.id, "complete failed:", err)
    run.ending = nil
  end
end

-- Takes a racer out of the race as with Leave Race: online.activities' online.activity.left then closes their race
-- screen (online.race.ended), clears the objective and GPS, and ends the race for the rest when too few are left.
-- Should online.activities no longer have them, the same is done here.
local finish_leaving
local function remove_racer(iid, run, racer, reason, text)
  if racer.gone then return end
  msix.log.info("race", run.race.id, racer.character_id, "removed:", reason)
  notify(racer.session, text)
  local ok, left = pcall(call, "leave", racer.session, reason)
  racer.gone = true
  if not ok or left == false then
    msix.log.warn("race", run.race.id, racer.character_id, reason .. ": online.activities did not have the racer:", left)
    finish_leaving(iid, run, racer.session)
  end
end
-- The race screen closes for a player who left (or is no longer known to online.activities), and the rest are checked.
finish_leaving = function(iid, run, session)
  send(session, "online.race.ended", {race_id = run.race.id, reason = "left"})
  intro(session)
  after_drop(iid, run)
end

-- Not at the start line start_timeout_s after GO, or no progress toward the next checkpoint for [idle] idle_s: out of
-- the race. Both show a countdown on the objective line for their last seconds. Never while dead (at most dead_max_s)
-- or while a respawn is being placed.
local function check_progress(iid, run, racer, t)
  if racer.finished or racer.gone or racer.crossed_at then return end
  local w = racer.away
  if not racer.anchor then
    local left = (run.start_ms + start_timeout_ms) - t
    if left <= 0 then
      return remove_racer(iid, run, racer, "no-start", "~r~You left the race:~s~ you didn't get to the start line in time.")
    end
    if left <= START_WARN_MS and not racer.grid_wait then
      local secs = math.ceil(left / 1000)
      if racer.start_shown ~= secs then
        racer.start_shown = secs
        objective(racer.session, string.format("Return to the ~y~start~s~ or you'll leave the race  %d", secs), run.race.start)
      end
    end
    return
  end
  if not idle.enabled then return end
  if (w.dead and t - w.dead < abandon.dead_ms) or (racer.placing_until and t < racer.placing_until) then
    racer.progress_at = math.max(racer.progress_at or t, t)
    return
  end
  local target = run.race.checkpoints[racer.cp + 1]
  if racer.seen and target then
    local d = flat(racer.seen, target)
    if not racer.best_d then racer.best_d = d
    elseif d < racer.best_d - idle.progress_m then
      racer.best_d, racer.progress_at = d, t
      if racer.idle_shown then
        racer.idle_shown = nil
        if not w.warned then checkpoint_event(run, racer) end  -- the race's own objective line again
      end
    end
  end
  local left = (racer.progress_at or t) + idle.ms - t
  if left <= 0 then
    return remove_racer(iid, run, racer, "idle", "~r~You left the race:~s~ you stopped racing for too long.")
  end
  if left <= idle.warn_ms and not w.warned then
    local secs = math.ceil(left / 1000)
    if racer.idle_shown ~= secs then
      racer.idle_shown = secs
      objective(racer.session, string.format("~r~Keep racing~s~ or you'll leave the race  %d", secs),
                run.race.checkpoints[racer.cp + 1] or run.race.start)
    end
  end
end

-- Leaving the route: the warning and its countdown on the objective line, then the same as Leave Race.
local function watch_racer(iid, run, racer, t)
  if not abandon.enabled or racer.finished or racer.gone or racer.crossed_at then return end
  local w = racer.away
  if t < (w.next or 0) then return end
  w.next = t + abandon.check_ms
  local base = run.race.mode == "vehicle" and abandon.vehicle_m or abandon.foot_m
  local what, secs = watch(w, racer.seen, t, route_of(run, racer), base)
  if what == "warn" then
    notify(racer.session, "~r~You're off the route.~s~ Go back to the race or you'll leave it (F8: Respawn at Checkpoint).")
  end
  if what == "warn" or what == "count" then
    if racer.away_shown ~= secs then
      racer.away_shown = secs
      objective(racer.session, string.format("~r~Return to the race~s~ or you'll leave it  %d", secs),
                run.race.checkpoints[racer.cp + 1] or run.race.start)
    end
  elseif what == "back" then
    notify(racer.session, "~g~Back on the route~s~")
    checkpoint_event(run, racer)  -- the race's own objective line again
  elseif what == "abandon" then
    msix.log.info("race", run.race.id, racer.character_id, "left the route: abandoned after", math.floor((w.off_ms or 0) / 1000), "s")
    remove_racer(iid, run, racer, "abandoned", "~r~You left the race:~s~ you were too far from the route for too long.")
  end
end

-- A death or a respawn reported by the server's vitals: nothing counts until the racer is back and placed.
local function lifecycle(character_id, dead)
  for _, run in pairs(runs) do
    for _, racer in pairs(run.racers) do
      if racer.character_id == character_id and racer.away then
        if dead then racer.away.dead = now() else racer.away.respawned(now()) end
      end
    end
  end
end
msix.on("gameplay.player.died", function(e) if type(e) == "table" and e.character_id then lifecycle(e.character_id, true) end end)
msix.on("gameplay.player.respawned", function(e) if type(e) == "table" and e.character_id then lifecycle(e.character_id, false) end end)

local function end_run(iid, reason, results)
  local run = runs[iid]
  if not run then return end
  if reason == "finished" and results then
    local rows = {}
    for _, r in ipairs(results) do
      if r.status == "finished" then rows[#rows + 1] = {position = r.position, name = r.name, time_ms = r.time_ms}
      elseif r.status == "dnf" then rows[#rows + 1] = {position = #rows + 1, name = r.name, dnf = true} end
    end
    send_results(run, true, rows)
  end
  -- Why a race ended early, for everyone still in it: too few racers at the start (online.activities cancels a lobby
  -- short of min_players; this resource cancels one short of separate cars), or too few left.
  local note = run.end_note
  if not note and reason == "cancelled" then
    if run.started then note = "~r~Race cancelled.~s~"
    elseif run.race.mode == "vehicle" and separate_cars then
      note = string.format("~r~Race cancelled:~s~ need at least %d racers in separate cars.", run.race.min_players)
    else note = string.format("~r~Race cancelled:~s~ need at least %d racers.", run.race.min_players) end
  end
  local told = {}
  for _, racer in pairs(run.racers) do
    if not racer.gone then
      told[racer.session] = true
      if note and not racer.finished then notify(racer.session, note) end  -- a finisher has their result card
      send(racer.session, "online.race.ended", {race_id = run.race.id, reason = reason})
      intro(racer.session)
    end
  end
  for session, _ in pairs(run.lobby or {}) do
    if not run.racers[session] and not told[session] then
      if note then notify(session, note) end
      send(session, "online.race.ended", {race_id = run.race.id, reason = reason})
      intro(session)
    end
  end
  runs[iid] = nil
  local lobbies = open[run.scope]
  if lobbies and lobbies[run.race.id] == iid then lobbies[run.race.id] = nil end
end

-- The run and racer a session is racing in (finished racers included until the race ends).
local function racer_of(session)
  for iid, run in pairs(runs) do
    local racer = run.racers[session]
    if racer and not racer.gone then return iid, run, racer end
  end
end
-- Sessions busy with a race: in a lobby or racing (finished included until the race ends). A start
-- area does not join them; they must walk out of it and back in once they are free again.
local function busy_sessions()
  local busy = {}
  for _, run in pairs(runs) do
    for session in pairs(run.lobby or {}) do busy[session] = true end
    for session, racer in pairs(run.racers) do if not racer.gone then busy[session] = true end end
  end
  return busy
end

local function respawn(session)
  local _, run, racer = racer_of(session)
  if not run or not run.started then error("not-found: you are not in a race", 0) end
  if racer.finished then error("invalid: you already finished", 0) end
  local t = now()
  if racer.respawned_at and t - racer.respawned_at < respawn_cooldown_ms then error("busy: wait a moment before respawning again", 0) end
  racer.respawned_at = t
  local at = respawn_point(run, racer)
  -- Nothing on the way counts: the anchor moves to the respawn point and the next path is new.
  if racer.anchor then racer.anchor = {x = at.x, y = at.y, z = at.z, t = t} end
  racer.broken, racer.warned, racer.placing_until = true, false, t + respawn_grace_ms
  racer.moved_at, racer.pace, racer.seen_at = nil, nil, nil
  if racer.away then racer.away.jumped(t + respawn_grace_ms) end  -- placed within respawn_grace_ms; then the ignore time
  send(session, "online.race.respawn", {race_id = run.race.id, x = at.x, y = at.y, z = at.z, heading = at.heading,
       checkpoint = racer.cp, lap = racer.lap})
  msix.log.info("race", run.race.id, racer.character_id, "respawn at checkpoint", racer.cp, "lap", racer.lap)
  return racer.cp > 0 and ("respawning at checkpoint " .. racer.cp) or "respawning at the start"
end

-- Leave Race when online.activities no longer has the player: whatever this resource still holds for them goes, and
-- their race screen closes. Returns whether there was anything.
local function drop_local(session)
  for iid, run in pairs(runs) do
    local racer = run.racers[session]
    if (run.lobby and run.lobby[session]) or (racer and not racer.gone) then
      if run.lobby then run.lobby[session] = nil end
      if racer then racer.gone = true end
      finish_leaving(iid, run, session)
      return true
    end
  end
  return false
end

-- ---- start: who races, the grid and the hold ---------------------------------------------
-- The lobby's members in join order: {session, character_id}.
local function members(run)
  local out = {}
  for _, session in ipairs(run.order or {}) do
    local id = run.lobby and run.lobby[session]
    if id then out[#out + 1] = {session = session, character_id = id} end
  end
  return out
end
-- Who can start: everyone in a foot race; in a vehicle race (separate_cars) each driver of their own car, one racer
-- per car. Returns the racers and the rest ({session, character_id, why}).
local function sort_out(run, list)
  if run.race.mode ~= "vehicle" or not separate_cars then return list, {} end
  local ok_list, out, cars = {}, {}, {}
  for _, m in ipairs(list) do
    local car, why = driven_car(m.session, m.character_id)
    if car ~= nil and cars[car] then car, why = nil, "passenger" end
    if car ~= nil then
      cars[car] = true
      ok_list[#ok_list + 1] = m
    else
      out[#out + 1] = {session = m.session, character_id = m.character_id, why = why}
    end
  end
  return ok_list, out
end

local function send_slot(run, session, slot)
  send(session, "online.race.grid", {race_id = run.race.id, slot = slot.n, x = slot.x, y = slot.y, z = slot.z, heading = slot.heading})
end
-- A racer's grid slot (the next free one, in the order they are placed) and the placement there.
local function place(run, session, t)
  run.slots, run.hold = run.slots or {}, run.hold or {}
  local slot = run.slots[session]
  if not slot then
    run.slot_n = (run.slot_n or 0) + 1
    slot = grid_slot(run.race, run.slot_n)
    slot.n = run.slot_n
    run.slots[session] = slot
  end
  run.hold[session] = {sent = t, on = false}
  send_slot(run, session, slot)
end

-- From grid_lead_s before the lobby ends until GO: eligible racers are placed on the grid (once there are enough of
-- them), told what is missing otherwise, and held on their slots.
local function stage(run, t)
  if not start_grid or run.started or run.ending then return end
  if not run.counting and (not run.lobby_ends or t < run.lobby_ends - grid_lead_ms or lobby_count(run) == 0) then return end
  if t < (run.next_hold or 0) then return end
  run.next_hold = t + HOLD_EVERY_MS
  if t >= (run.next_sort or 0) then  -- seats are read once a second
    run.next_sort = t + 1000
    local ok_list, out = sort_out(run, members(run))
    if #ok_list >= run.race.min_players then
      for _, m in ipairs(ok_list) do
        if not (run.slots and run.slots[m.session]) then place(run, m.session, t) end
      end
    end
    run.told = run.told or {}
    for _, m in ipairs(out) do
      if not run.told[m.session] then
        run.told[m.session] = true
        notify(m.session, WHY[m.why] or WHY["no-car"])
      end
    end
  end
  local lim = HOLD_M[run.race.mode]
  for session, h in pairs(run.hold or {}) do
    local slot = run.slots[session]
    if slot and run.lobby and run.lobby[session] then
      local p = safe_pose(session)
      local d = p and flat(p, slot)
      if d and d <= lim then
        h.on = true
      elseif d and h.on and t >= h.sent + HOLD_RESEND_MS then
        -- Moved off the slot before GO: back onto it (the hold).
        h.on, h.sent = false, t
        send_slot(run, session, slot)
        if not h.told then
          h.told = true
          notify(session, "Wait for ~g~GO~s~.")
        end
      elseif not h.on and t >= h.sent + PLACE_RETRY_MS then
        h.sent = t  -- the placement never arrived (the game drops one it cannot do within 10 s): again
        send_slot(run, session, slot)
      end
    end
  end
end

-- ---- framework events --------------------------------------------------------------------
local waiting_text
local function ours(e, info) return info.source == SOURCE and type(e) == "table" and runs[e.instance_id] end

-- The lobby's objective line: "Waiting for players (1/2)" until enough have joined.
waiting_text = function(run, n)
  local need = run.race.min_players
  if n < need then return string.format("Waiting for players (%d/%d)", n, need) end
  return string.format("Starting soon (%d/%d): %s", n, need,
                       start_grid and "you'll be put on the start grid" or "wait at the ~y~start~s~")
end

msix.on("online.activity.lobby", function(e, info)
  local run = ours(e, info)
  if not run then return end
  run.lobby, run.order = {}, {}
  if type(e.starts_in_ms) == "number" and e.starts_in_ms > 0 then run.lobby_ends = now() + e.starts_in_ms end
  -- The start gate, a point down the road from it (the way the race goes) and checkpoint 1: the game draws them
  -- from the lobby on (0.2.42: a clear start line and direction).
  local r = run.race
  local aim = along(r.start, r.heading, 10, 0)
  for _, p in ipairs(e.participants or {}) do
    run.lobby[p.session] = p.character_id
    run.order[#run.order + 1] = p.session
    send(p.session, "online.race.lobby", {race_id = r.id, name = r.name, mode = r.mode, players = e.players,
         max_players = e.max_players, min_players = r.min_players, starts_in_ms = e.starts_in_ms, laps = r.laps,
         checkpoints = #r.checkpoints, description = r.description, length_m = r.length_m, start = xyzr(r.start),
         start_aim = {x = aim.x, y = aim.y, z = aim.z}, first = xyzr(r.checkpoints[1])})
  end
  local n = lobby_count(run)
  for _, p in ipairs(e.participants or {}) do objective(p.session, waiting_text(run, n), r.start) end
end)

msix.on("online.activity.joined", function(e, info)
  local run = ours(e, info)
  if not run then return end
  notify(e.session, "Joined ~y~" .. run.race.name .. "~s~")
  if run.race.mode == "vehicle" and separate_cars then
    local car = driven_car(e.session, e.character_id)
    if car == nil then
      notify(e.session, string.format("Drive a car to race: at least %d racers in separate cars.", run.race.min_players))
    end
  end
  local n = lobby_count(run) + ((run.lobby and run.lobby[e.session]) and 0 or 1)
  objective(e.session, waiting_text(run, n), run.race.start)
end)

msix.on("online.activity.left", function(e, info)
  local run = ours(e, info)
  if not run then return end
  if run.lobby then run.lobby[e.session] = nil end
  if run.hold then run.hold[e.session] = nil end
  local racer = run.racers[e.session]
  if racer then racer.gone = true end
  msix.log.info("race", run.race.id, e.character_id, "left:", e.reason)
  if e.reason ~= "disconnected" then
    finish_leaving(e.instance_id, run, e.session)
  else
    after_drop(e.instance_id, run)
  end
end)

msix.on("online.activity.countdown", function(e, info)
  local run = ours(e, info)
  if not run then return end
  local lobbies = open[run.scope]
  if lobbies and lobbies[run.race.id] == e.instance_id then
    lobbies[run.race.id] = nil
    open_instance(run.scope, run.race.id)
  end
  if not run.counting then
    -- The lobby is over: the last word on who races. Too few racers in separate cars cancels the race for everyone
    -- (with the reason); a passenger or a racer without a car is taken out and told why; the rest are on the grid.
    run.counting = true
    run.lobby, run.order = {}, {}
    for _, p in ipairs(e.participants or {}) do
      if p.status == nil or p.status == "joined" then
        run.lobby[p.session] = p.character_id
        run.order[#run.order + 1] = p.session
      end
    end
    local ok_list, out = sort_out(run, members(run))
    if #ok_list < run.race.min_players then
      run.ending = true
      msix.log.info("race", run.race.id, "cancelled at the start:", #ok_list, "eligible racers of", lobby_count(run))
      local ok, err = pcall(call, "complete", e.instance_id, "cancelled")
      if not ok then
        msix.log.warn("race", run.race.id, "cancel failed:", err)
        run.ending = nil
      end
      return
    end
    for _, m in ipairs(out) do
      run.lobby[m.session] = nil  -- no countdown for them; online.activity.left closes their race screen
      if run.hold then run.hold[m.session] = nil end
      notify(m.session, WHY[m.why] or WHY["no-car"])
      local ok, left = pcall(call, "leave", m.session, m.why)
      if not ok or left == false then finish_leaving(e.instance_id, run, m.session) end
    end
    if start_grid then
      local t = now()
      for _, m in ipairs(ok_list) do
        if not (run.slots and run.slots[m.session]) then place(run, m.session, t) end
      end
    end
  end
  if runs[e.instance_id] ~= run or run.ending then return end
  for _, p in ipairs(e.participants or {}) do
    if run.lobby[p.session] then
      send(p.session, "online.race.countdown", {seconds = e.seconds})
      objective(p.session, "Get ready", run.race.start)  -- not "Starting soon" under the 3, 2, 1
    end
  end
end)

msix.on("online.activity.started", function(e, info)
  local run = ours(e, info)
  if not run or run.ending then return end
  local t = now()
  run.started, run.start_ms, run.last_position, run.hold = true, t, t, nil
  for _, p in ipairs(e.participants or {}) do
    if p.status == "joined" then
      local racer = {session = p.session, character_id = p.character_id, name = tostring(p.name or p.character_id):sub(1, 32),
                     cp = 0, lap = 1, lap_start = t, refused = 0, finished = false, away = new_watch(), progress_at = t}
      run.racers[p.session] = racer
      if not start_at_line(run, racer, safe_pose(p.session), t) then
        if run.slots and run.slots[p.session] then racer.grid_wait = t + respawn_grace_ms  -- the game is placing them
        else objective(p.session, "Return to the ~y~start~s~.", run.race.start) end
      end
    end
  end
  -- A race that starts short (everyone else went during the countdown) ends at once.
  after_drop(e.instance_id, run)
end)

msix.on("online.activity.ended", function(e, info)
  if info.source ~= SOURCE or type(e) ~= "table" or not runs[e.instance_id] then return end
  end_run(e.instance_id, e.reason == "finished" and "finished" or "cancelled", e.results)
end)

-- ---- tick --------------------------------------------------------------------------------
local hints, next_hint = {}, 0  -- hints: session -> race id -> when that race's start hint was last shown
local next_auto = 0
local auto_check  -- defined below the players section (it joins and leaves like the commands)
msix.timer.every(tick_ms, function()
  local t = now()
  turn_used = false
  if t >= next_scope_check then
    next_scope_check = t + 1000
    local occupied = {}
    for session in pairs(chars) do
      local scope = scope_of(session)
      if scope then occupied[scope] = true; ensure_lobbies(scope) end
    end
    for scope, lobbies in pairs(open) do
      if not occupied[scope] then
        open[scope] = nil
        for _, iid in pairs(lobbies) do pcall(call, "complete", iid, "cancelled") end
      end
    end
  end
  for iid, run in pairs(runs) do
    if not run.started then
      stage(run, t)
    else
      finish_waiting(iid, run, t)
      for _, racer in pairs(run.racers) do
        if runs[iid] and not racer.finished and not racer.gone then
          advance(iid, run, racer, t)
          if runs[iid] then watch_racer(iid, run, racer, t) end
          if runs[iid] then check_progress(iid, run, racer, t) end
        end
      end
      if runs[iid] and t - run.last_position >= position_ms then
        run.last_position = t
        local list = standings(run)
        for i, racer in ipairs(list) do
          if not racer.finished then
            send(racer.session, "online.race.position", {position = i, racers = #list, elapsed_ms = t - run.start_ms})
          end
        end
      end
      if runs[iid] and not run.waits and ((run.dnf_at and t >= run.dnf_at) or t - run.start_ms >= (cfg.max_race_s or 900) * 1000) then
        pcall(call, "complete", iid, "finished")
      end
    end
  end
  if auto.enabled and t >= next_auto then
    next_auto = t + AUTO_EVERY_MS
    auto_check(t)
  end
  -- Start areas: walking or driving through one never joins (0.2.43); it says how to join, at most once every
  -- HINT_EVERY_MS per race, and only to players in no race. Twice a second, with the plain pose.
  if not start_hint or t < next_hint then return end
  next_hint = t + 500
  local busy = busy_sessions()
  for session, _ in pairs(chars) do
    local ok, p = pcall(msix.world.player_pose, {session = session})
    if poses[session] then ok, p = true, poses[session] end
    local now_in
    if ok and type(p) == "table" then
      for _, id in ipairs(order) do
        local r = races[id]
        if dist(p, r.start) <= r.start.radius then now_in = id; break end
      end
    end
    if now_in and inside[session] ~= now_in and not busy[session] and not prompts.can(session) then
      local seen = hints[session] or {}
      hints[session] = seen
      if t >= (seen[now_in] or -HINT_EVERY_MS) + HINT_EVERY_MS then
        seen[now_in] = t
        local r = races[now_in]
        if auto.enabled then
          notify(session, string.format("~y~%s~s~ starts here: stop in the circle %d s%s to join (or ~b~/race join %s~s~).",
                                        r.name, auto.hold_ms // 1000, r.mode == "vehicle" and " in a car" or "", r.id))
        else
          notify(session, string.format("~y~%s~s~ starts here. To race: ~b~/race join %s~s~", r.name, r.id))
        end
      end
    end
    inside[session] = now_in
  end
end)

-- ---- players -----------------------------------------------------------------------------
local function join_race(session, id)
  local r = races[id or ""]
  if not r then error("not-found: no race " .. tostring(id), 0) end
  local lobbies = ensure_lobbies(scope_of(session))
  if not lobbies or not lobbies[r.id] then error("closed: no open lobby for " .. r.id, 0) end
  call("join", lobbies[r.id], session)
  return r
end
-- Works in every state (lobby, countdown, racing, finished). Should online.activities no longer have the player,
-- whatever this resource still holds goes anyway and the race screen closes.
local function leave_race(session)
  local ok, left = pcall(call, "leave", session, "left")
  if ok and left then return end
  if drop_local(session) then return end
  send(session, "online.race.ended", {reason = "left"})  -- a race screen left over from anything else closes too
  if not ok then error(left, 0) end
  error("not-found: you are not in a race", 0)
end

-- F8 > Online > Races (0.2.43; the client's MenuRaces, adapters/larp/menu_races.hpp): every race with its open lobby
-- (players joined / needed), the distance from the player to its start (the server's pose, horizontal), its state and
-- whether the player is in it, the race the player is in (current) and the server's sentence for the last action.
-- joined / left: the action just taken (online.activities reports it a moment later).
local function menu(session, text, joined, left)
  local scope = scope_of(session)
  local lobbies = ensure_lobbies(scope) or {}
  local cur
  if joined then
    cur = {id = joined.id, name = joined.name, state = "lobby"}
  elseif not left then
    for _, run in pairs(runs) do
      local racer = run.racers[session]
      if (run.lobby and run.lobby[session]) or (racer and not racer.gone) then
        local state = run.started and (racer and racer.finished and "finished" or "racing") or run.counting and "starting" or "lobby"
        cur = {id = run.race.id, name = run.race.name, state = state}
      end
    end
  end
  local p = safe_pose(session)
  local rows = {}
  for _, id in ipairs(order) do
    local r = races[id]
    local run = lobbies[id] and runs[lobbies[id]]
    local players = 0
    for s in pairs(run and run.lobby or {}) do if not (left and s == session) then players = players + 1 end end
    if joined and joined.id == id and not (run and run.lobby and run.lobby[session]) then players = players + 1 end
    local racing = false  -- a race of this id already counting down or under way (the open lobby is the next one)
    for _, other in pairs(runs) do
      if other ~= run and other.scope == scope and other.race.id == id and (other.started or other.counting) then racing = true end
    end
    local state = not run and "closed" or players > 0 and "waiting" or racing and "racing" or "open"
    rows[#rows + 1] = {id = id, name = r.name, mode = r.mode, players = players, min_players = r.min_players,
                       max_players = r.max_players, length_m = r.length_m, state = state,
                       joined = cur ~= nil and cur.id == id,
                       distance_m = p and math.floor(flat(p, r.start) + 0.5) or nil}
  end
  return {races = rows, current = cur, text = text or ""}
end

-- Press E at a race's start (1.1, msix.interact, prompt.lua): "Join race" in its circle, at once and only on purpose. A
-- player who gets the prompt does not also join by waiting there; one whose game has no prompts still does (auto_check).
local function eligible(session, r)
  if r.mode == "vehicle" then return driven_car(session, chars[session]) ~= nil end
  local ok, seat = pcall(msix.vehicles.seat_of, {character_id = chars[session]})
  return not (ok and type(seat) == "table" and seat.vehicle_id ~= nil) and not street_car(session)  -- a foot race: standing, not in a vehicle
end
local function prompt_check()
  local busy = busy_sessions()
  for session in pairs(chars) do
    if not prompts.never(session) then
      local want, p = {}, not busy[session] and safe_pose(session)
      local near, near_d
      for _, id in ipairs(p and order or {}) do
        local d = flat(p, races[id].start)
        if d <= auto.radius and (not near_d or d < near_d) then near, near_d = races[id], d end
      end
      if near and eligible(session, near) then
        want["race:" .. near.id] = {x = near.start.x, y = near.start.y, z = near.start.z, radius = auto.radius, height = 8,
                                    vehicle = near.mode == "vehicle" and "only" or nil, title = near.name,
                                    options = {{id = "join", label = "Join race"}}}
      end
      prompts.sync(session, want)
    end
  end
end
prompts = require("prompt").new(function(session, id)
  local r = races[id:match("^race:(.+)$") or ""]
  if not r or not chars[session] or busy_sessions()[session] then return end
  local ok, err = pcall(join_race, session, r.id)
  if not ok then notify(session, "Can't join ~y~" .. r.name .. "~s~: " .. tostring(err):gsub("^[%w_-]+: ", "")) end
  prompt_check()
end)
msix.timer.every(500, prompt_check)

-- [auto_join] every AUTO_EVERY_MS (see the header): joins a player who stays stopped in a start's circle for hold_ms,
-- takes a lobby member who drives out of it (beyond leave_m) before the start out again.
local function stop_waiting(session)
  if not waits[session] then return end
  waits[session] = nil
  send(session, "online.objective", {text = ""})
end
auto_check = function(t)
  local busy = busy_sessions()
  for session in pairs(chars) do
    local p = safe_pose(session)  -- the car's position while driving it
    if p then
      local last = samples[session]
      samples[session] = {x = p.x, y = p.y, t = t}
      local speed = last and t > last.t and flat(p, last) / ((t - last.t) / 1000) or nil
      local near, near_d
      for _, id in ipairs(order) do
        local d = flat(p, races[id].start)
        if not near_d or d < near_d then near, near_d = id, d end
      end
      if busy[session] then
        waits[session] = nil  -- joined some other way (the menu, the chat): its own objective follows
        was_busy[session] = true
      else
        if was_busy[session] then was_busy[session], away[session] = nil, true end  -- a race or lobby just ended
        if away[session] and (not near_d or near_d > auto.leave) then away[session] = nil end
        local r = near and near_d <= auto.radius and not away[session] and races[near]
        if r and speed and speed < auto.stop and not prompts.can(session) and eligible(session, r) then
          local w = waits[session]
          if not w or w.race ~= r.id then
            w = {race = r.id, since = t}
            waits[session] = w
          end
          local left = auto.hold_ms - (t - w.since)
          if left <= 0 then
            waits[session] = nil
            local ok, err = pcall(join_race, session, r.id)
            if not ok then
              away[session] = true
              send(session, "online.objective", {text = ""})
              notify(session, "Can't join ~y~" .. r.name .. "~s~: " .. tostring(err):gsub("^[%w_-]+: ", ""))
            end
          else
            local secs = math.ceil(left / 1000)
            if w.shown ~= secs then
              w.shown = secs
              send(session, "online.objective", {text = string.format("Joining ~y~%s~s~... %d", r.name, secs)})
            end
          end
        else
          stop_waiting(session)
        end
      end
    end
  end
  -- Out of the circle before the start: out of the lobby. Only for those who were in it since joining (someone who
  -- joined from the menu far away is not taken out on the way there), never once placed on the grid or counting down.
  local out = {}
  for _, run in pairs(runs) do
    if not run.started and not run.counting and not run.ending and run.lobby then
      run.near = run.near or {}
      for session in pairs(run.lobby) do
        local p = not (run.slots and run.slots[session]) and safe_pose(session)
        if p then
          local d = flat(p, run.race.start)
          if d <= auto.radius then run.near[session] = true
          elseif d > auto.leave and run.near[session] then out[#out + 1] = {session = session, run = run} end
        end
      end
    end
  end
  for _, o in ipairs(out) do
    o.run.near[o.session] = nil
    msix.log.info("race", o.run.race.id, "left the start area:", o.session)
    notify(o.session, "Left ~y~" .. o.run.race.name .. "~s~")
    local ok, left = pcall(call, "leave", o.session, "left-area")
    if not (ok and left) then drop_local(o.session) end
  end
end

msix.commands.register("race", "race <session> list | join <race id> | leave | respawn | ui-list | ui-join <id> | ui-leave | ui-route <id>", function(args)
  local session, sub = args[1], args[2]
  if sub == "ui-list" then
    return menu(session)
  elseif sub == "ui-join" then  -- F8 > Online > Races > Join
    local r = join_race(session, args[3])
    return menu(session, "Joined " .. r.name .. ": it starts with " .. r.min_players ..
                (r.mode == "vehicle" and "+ racers in their own cars" or "+ racers"), r)
  elseif sub == "ui-leave" then
    leave_race(session)
    return menu(session, "You left the race", nil, true)
  elseif sub == "ui-route" then  -- a GPS waypoint to the race's start (online.player.waypoint, as Players > Set Waypoint)
    local r = races[args[3] or ""]
    if not r then error("not-found: no race " .. tostring(args[3]), 0) end
    send(session, "online.player.waypoint", {x = r.start.x, y = r.start.y, z = r.start.z, name = r.name})
    return menu(session, "GPS set: the start of " .. r.name)
  elseif sub == "list" or sub == nil then
    local out = {}
    for _, id in ipairs(order) do
      local r = races[id]
      local line = string.format("%s (%s, %s, %.1f km)", id, r.mode == "foot" and "on foot" or "vehicle", r.name, r.length_m / 1000)
      if r.description ~= "" then line = line .. ": " .. r.description end
      out[#out + 1] = line
    end
    return #out > 0 and table.concat(out, "; ") or "no races on this server"
  elseif sub == "join" then
    return "joined " .. join_race(session, args[3]).id
  elseif sub == "leave" then
    leave_race(session)
    return "left"
  elseif sub == "respawn" then
    return respawn(session)
  end
  error("invalid: race list | join <id> | leave | respawn", 0)
end)

msix.on("session.character_activated", function(e)
  chars[e.session] = e.character_id
  ensure_lobbies(scope_of(e.session))
  intro(e.session)
  away[e.session] = nil  -- a login is no race that just ended: a circle joins them as anyone else
  -- Every offered race's start on the game's own map (BLIP_STYLE_ACTIVITY_RACING_STREET).
  local list = {}
  for _, id in ipairs(order) do
    local r = races[id]
    list[#list + 1] = {id = id, kind = "race", x = r.start.x, y = r.start.y, z = r.start.z}
  end
  send(e.session, "online.blips", {layer = "races", blips = list})
  -- [auto_join]: the circle at every start, drawn by the game (presentation record 21).
  local areas = {}
  if auto.enabled then
    for _, id in ipairs(order) do
      local r = races[id]
      areas[#areas + 1] = {id = id, name = r.name, x = r.start.x, y = r.start.y, z = r.start.z, radius = auto.radius}
    end
  end
  send(e.session, "online.race.areas", {areas = areas})
  if not e.resumed then
    notify(e.session, auto.enabled and "Races: drive to a race marker on the map and stop in its circle, or F8 > Online > Races."
                                    or "Races: F8 > Online > Races, or drive to a race marker and type ~b~/race join <id>~s~.")
  end
end)
local function gone(e)
  if e.session then
    chars[e.session], inside[e.session], poses[e.session], hints[e.session] = nil, nil, nil, nil
    samples[e.session], waits[e.session], away[e.session], was_busy[e.session] = nil, nil, nil, nil
    prompts.drop(e.session)
  end
end
msix.on("session.character_deactivated", gone)
msix.on("session.suspended", gone)
msix.on("session.closed", gone)
