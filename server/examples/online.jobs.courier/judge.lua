-- Drive judge: is a vehicle's path driven, or did it jump? Shared by online.street, the jobs and online.business (each resource
-- carries an identical copy: a resource can only require its own files; tests/dev-tools.py checks the copies match).
--
-- A tracker follows one vehicle from the server's own poses, one step per tick:
--   * a step's time runs from when the vehicle last moved, so a stale position and its catch-up are one step. A step the
--     vehicle could have driven in that time is counted. "Could have" starts from how fast it was going (its reported
--     speed, or its last steps), plus A_MAX acceleration, up to the top speed;
--   * a stall of the connection costs nothing: a car that was moving is covered for up to STALL_MS at a road speed (or its
--     own, if faster). A car at rest is covered for REST_MS only (under 100 m): a longer hop after a standstill is no
--     drive (it would ignore the roads);
--   * a step longer than twice that allowance plus 50 m (the client's own relocation rule) is "teleported": a teleport,
--     a home door, a jump hidden in a pause or while out of the vehicle;
--   * a shorter implausible step only re-anchors and never counts. Faster than a road speed over all its time, and more
--     than 100 m, or more than 200 m of such steps in all, it taints the tracker (too short to call a teleport, too long
--     to pay on: a chain of short hops is a jump too). Slower than that it may be lag: it is not counted, nothing more;
--   * progress is the net approach to a target over counted steps (circles add nothing).
local M = {}
local A_MAX = 12          -- m/s^2: a fast car's launch
local ROAD_MPS = 45       -- a plausible pace over a longer gap
local STALL_MS, REST_MS = 15000, 4000
local MOVING_MPS = 5

local function flat(a, b) return math.sqrt((a.x - b.x) ^ 2 + (a.y - b.y) ^ 2) end
M.flat = flat

-- opts: car_limit (m/s, tolerance included), slack (m), tick_ms, max_gap_ms.
function M.new(opts)
  return {car_limit = opts.car_limit, slack = opts.slack, tick_ms = opts.tick_ms, max_gap_ms = opts.max_gap_ms}
end

-- A tracker starting at `at` (nil: the first step only anchors) at time `t`.
function M.track(at, t)
  return {prev = at, prev_ms = t, moved_ms = t, progress = 0, broken = false, tainted = false, reanchored = 0, v = 0}
end

-- Out of the vehicle (no pose): the next pose in it only re-anchors.
function M.lost(tr) tr.broken = true end

-- Restarts the clocks at `t` (a countdown ends: the time before it is no step).
function M.reset_clock(tr, t, at)
  if at then tr.prev = at end
  tr.prev_ms, tr.moved_ms = t, t
end

-- One step to `at` at time `t`. `target` (optional {x, y}): progress is the net approach to it. Returns "teleported",
-- "anchored" (re-anchored or first pose: not counted) or "counted", and the step's start point (for crossing checks).
function M.step(j, tr, at, t, target)
  if not tr.prev then
    tr.prev, tr.prev_ms, tr.moved_ms = at, t, t
    return "anchored", at
  end
  local from = tr.prev
  local moved = flat(at, from)
  local gap = t - tr.prev_ms
  local v = tr.v or 0
  local still = t - tr.moved_ms
  local since_s = math.max(math.min(still, v >= MOVING_MPS and STALL_MS or REST_MS), j.tick_ms) / 1000
  local function reach(sec) return v * sec + 0.5 * A_MAX * sec * sec end
  local allowed = math.min(j.car_limit * since_s, reach(since_s), math.max(reach(2), math.max(v, ROAD_MPS) * since_s)) + j.slack
  local result
  if moved > 2 * allowed + 50 then
    return "teleported", from
  elseif moved > allowed then  -- implausible: re-anchored, and towards the taint
    tr.broken = true
    if moved > ROAD_MPS * math.max(math.min(still, STALL_MS), j.tick_ms) / 1000 then
      tr.reanchored = (tr.reanchored or 0) + moved
      if moved > 100 or tr.reanchored > 200 then tr.tainted = true end
    end
    result = "anchored"
  elseif tr.broken then
    tr.broken = false
    result = "anchored"
  else
    if target then tr.progress = tr.progress + flat(from, target) - flat(at, target) end
    result = "counted"
  end
  -- The speed the next step starts from: the vehicle's reported speed, or this step's (never above the top speed). A
  -- position that did not change at speed is stale, not a stop: the speed is kept (a real stop slows over the ticks
  -- before it).
  if type(at.speed) == "number" then
    tr.v = math.min(at.speed, j.car_limit)
  elseif moved <= allowed then
    local step_v = math.min(moved / (math.max(gap, j.tick_ms) / 1000), j.car_limit)
    if moved > 0.01 or v < MOVING_MPS then tr.v = step_v end
  else  -- a road speed after all (a hole hid the pull-away): the next steps start from it
    local pace = moved / (math.max(still, j.tick_ms) / 1000)
    if pace <= ROAD_MPS then tr.v = pace end
  end
  if moved > 0.01 then tr.moved_ms = t end
  tr.prev, tr.prev_ms = at, t
  return result, from
end

-- Where along a -> b (0..1) the path enters circle c {x, y, z, radius} from outside, or nil (within `vertical` m of
-- its height there).
function M.crossing(a, b, c, vertical)
  local dx, dy = b.x - a.x, b.y - a.y
  local fx, fy = a.x - c.x, a.y - c.y
  local qa, qb, qc = dx * dx + dy * dy, 2 * (fx * dx + fy * dy), fx * fx + fy * fy - c.radius * c.radius
  if qc <= 0 or qa <= 0 then return nil end
  local disc = qb * qb - 4 * qa * qc
  if disc < 0 then return nil end
  local t = (-qb - math.sqrt(disc)) / (2 * qa)
  if t < 0 or t > 1 then return nil end
  if math.abs(a.z + (b.z - a.z) * t - c.z) > vertical then return nil end
  return t
end

return M
