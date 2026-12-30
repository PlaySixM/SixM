-- SixM Online street races (online.street 1.4): challenge races between two drivers in free roam, with bets, street
-- rep and car meets.
--
--   streetrace <session> [<name>] [<stake>]   challenge the nearest other driver within challenge_radius_m (or that
--                                            driver: the start of their name), for a stake of their own money
--   streetrace <session> accept | no  answer the challenge waiting for you
--   streetrace <session> cancel       take back your challenge, or give up a race (it counts as a loss)
--   streetrace <session> off | on     refuse every challenge from now on, or take them again (on by default)
--   streetrace <session> status | rep | meet
--   streetrace <session> meet add <name> | remove <id> | list   surveyors ([meet] surveyors: account ids) record meet spots
-- Console (operators): script streetcells list | purge <x> <y> <radius_m> | clear   (the learned road cells)
--
-- Press E (1.4, msix.interact, prompt.lua): a driver who stands beside another player's car gets "Race" with that player's
-- name, and the challenged one "Race" and "No". A game without prompts gets the commands in the notices, as before.
--
-- Both players drive a land vehicle (driver's seat: no plane, helicopter or boat), in the same instance, and are in no
-- other activity. While they race they are a two-player "street" activity of online.activities, so races, missions,
-- pool and the rest see them as busy. On accept the server picks a finish on a road: a road spot min_finish_m to
-- max_finish_m from the start, as close to ideal_finish_m as it can, ahead of the challenger's car where possible.
-- Both get the finish as their objective (the game's GPS route) at once, stop if they are rolling (roll_s at most), a
-- countdown where they stand, then GO. The first to cross
-- the finish wins. Losing: the other got there first, out of the driver's seat out_of_car_s, died, left the server,
-- or gave up. Moving false_start_m before GO calls the race off for both (the server cannot tell a push from a
-- start). So does ending the roll closer to the finish than braking explains (head_start): nobody loses, both stakes come
-- back. After max_race_s nobody wins.
--
-- Bets ([bets], 1.1): a stake of bets.min_stake to bets.max_stake, which both put in from their own cash (held by
-- online.activities' escrow: stake, settle_pot, refund, forfeit_stake) before the countdown. Both must be rank
-- bets.min_rank or higher. Who gets the money:
--   * a real finish: the pot less bets.fee_percent (the house's sink) to the winner, but only when the loser raced too
--     (their own progress at least bets.loser_min_progress of the line); otherwise both stakes come back;
--   * time-up, a race called off before GO, or a death another player caused (the killer is a character on this server; a crash, a
--     fall or an NPC is no killer): both stakes come back (killing your rival gains nothing);
--   * a winner who made a jump of more than 100 m in the race (a re-anchor: too short to lose, too long to trust) wins
--     the race but not the money: both stakes come back;
--   * gave up, left the car, left the server (a dropped connection too), a teleport, or died with no killer: the quitter's
--     stake goes to the sink and the opponent gets their own back, with no winnings (no reason to quit while behind);
--   * the challenged player accepts the stake by naming it (streetrace accept <stake>), so it cannot be switched under
--     them; bets need both accounts known and different;
--   * at most bets.pair_daily paid races per pair of accounts per UTC day, and at most bets.daily_win_cap won per account
--     per day: past either, the stakes come back.
--
-- Progress rules (server only; the game claims nothing). Racers are measured from their car, every tick:
--   * a step's time is measured from when the car last moved (a stale position followed by a catch-up burst is one
--     step), up to 15 s for a car that was moving, at a road speed or its own; it is counted when it is no longer than a
--     car could drive in that time (judge.lua): a stalled connection costs nothing;
--   * a step longer than twice that plus 50 m (the client's own relocation rule) loses the race ("teleported"): a
--     teleport, a home door, a jump hidden in a pause or while out of the car;
--   * a shorter implausible step only re-anchors and never counts;
--   * progress is the net approach to the finish over counted steps (circles add nothing, ground a jump closes is never
--     counted); the finish counts only on a counted step that enters it from outside, once progress reaches min_driven
--     of the straight-line distance from the start, and not sooner than that distance at max_avg_mps.
--
-- Finishes: the [[finishes]] seed in config.toml (trusted) plus road cells learned on this server ([learn]): every
-- every_ms the position of each driver of a land vehicle moving at 8-60 m/s marks its cell_m cell; a cell becomes a
-- finish once min_sessions different characters drove through it within height_tolerance_m of its first height. Cells
-- are kept in this resource's store with their count and short hashes of the characters that counted (no names).
--
-- Street rep ([rep], 1.2): each character's standing, kept in this resource's store. Tiers and the loss come from VISE
-- Street Scene by null-pointer-it (MIT): Nobody (0), Known (50), Respected (150), Feared (300); a loss costs
-- rep.loss (3). A win earns rep.win (20) plus rep.tier_bonus (5) for each tier the beaten racer stands above the
-- winner, but only on a real finish against another account whose racer raced (loser_min_progress) and with no jump
-- over 100 m, against a racer of rank rep.min_rank (5) or higher, at most rep.pair_daily (3) rep-earning wins per pair
-- of accounts and rep.daily_cap (60) rep gained per character per UTC day. A forfeit earns the winner nothing and costs
-- the quitter the loss; a player-caused death and a race the winner did not fairly win cost the loser nothing. Rep is
-- changed with an atomic increment (a failed read never resets it). The challenge names the challenger's tier.
--
-- Car meets ([meet], 1.3; off by default): one meet at a time at a surveyed spot ([[meet_spots]] in config.toml, and
-- spots surveyors record in game, kept in the store). The active spot follows the server's clock (every period_min the
-- next spot in id order), so every player sees the same meet and a restart neither skips nor repeats one. It is a
-- street-race blip on everyone's map (online.blips layer "street_meet"); drivers in the public world within
-- notify_radius_m hear about it at most once an hour per meet (not with /streetrace off). At the meet two drivers
-- within its radius can challenge each other from anywhere in it; the finish is picked from the meet spot, and a fair
-- win there earns rep_bonus more rep (inside the same daily limits). No computer-driven or parked cars: they would exist
-- in one player's game only.
--
-- UI events: online.street.challenge {from, expires_s}, online.street.countdown {seconds, opponent},
-- online.street.started {opponent, finish {x,y,z,radius}, distance_m}, online.street.result {won, reason, opponent,
-- time_ms}, online.objective and online.notify.

local cfg = msix.config
local speed = type(cfg.speed) == "table" and cfg.speed or {}
local learn = type(cfg.learn) == "table" and cfg.learn or {}
-- "$1,500"
local function money(n)
  return "$" .. (string.format("%d", math.floor(n)):reverse():gsub("(%d%d%d)", "%1,"):reverse():gsub("^,", ""))
end

local function setting(v, default, lo, hi)
  if type(v) ~= "number" or v ~= v then return default end
  if lo and v < lo then return lo end
  if hi and v > hi then return hi end
  return v
end
local challenge_radius = setting(cfg.challenge_radius_m, 25, 5, 100)
local accept_ms = setting(cfg.accept_s, 20, 5, 120) * 1000
local countdown_s = math.floor(setting(cfg.countdown_s, 3, 1, 10))
local false_start = setting(cfg.false_start_m, 12, 3, 100)
local roll_ms = setting(cfg.roll_s, 5, 0, 30) * 1000
local finish_radius = setting(cfg.finish_radius_m, 20, 5, 100)
local vertical = setting(cfg.vertical_tolerance_m, 8, 1, 50)
local min_finish = setting(cfg.min_finish_m, 900, 100)
local max_finish = math.max(min_finish, setting(cfg.max_finish_m, 1800, 100))
local ideal_finish = math.max(min_finish, math.min(max_finish, setting(cfg.ideal_finish_m, 1300, 100)))
local min_driven = setting(cfg.min_driven, 0.9, 0, 1)
local max_avg = setting(cfg.max_avg_mps, 50, 10, 200)
local max_race_ms = setting(cfg.max_race_s, 360, 30, 3600) * 1000
local out_of_car_ms = setting(cfg.out_of_car_s, 5, 1, 60) * 1000
local cooldown_ms = setting(cfg.decline_cooldown_s, 60, 0, 3600) * 1000
local rate_ms = setting(cfg.challenge_every_s, 10, 0, 600) * 1000
local tick_ms = math.floor(setting(cfg.tick_ms, 200, 50, 1000))
local max_gap_ms = math.max(tick_ms, setting(cfg.max_gap_ms, 1500, 200, 10000))
local car_limit = setting(speed.vehicle_max_mps, 90, 10) * setting(speed.vehicle_tolerance, 1.2, 1)
local slack = setting(speed.slack_m, 3, 0)
local learn_on = learn.enabled ~= false
local learn_ms = math.floor(setting(learn.every_ms, 2000, 500, 60000))
local cell_m = setting(learn.cell_m, 150, 25, 1000)
local min_sessions = math.floor(setting(learn.min_sessions, 3, 1, 100))
local max_cells = math.floor(setting(learn.max_cells, 5000, 0, 100000))
local height_tolerance = setting(learn.height_tolerance_m, 5, 1, 50)
local bets = type(cfg.bets) == "table" and cfg.bets or {}
local bets_on = bets.enabled == true
local min_stake = math.floor(setting(bets.min_stake, 500, 1))
local max_stake = math.max(min_stake, math.floor(setting(bets.max_stake, 10000, 1)))
local fee_percent = setting(bets.fee_percent, 5, 0, 50)
local min_rank = math.floor(setting(bets.min_rank, 5, 0))
local loser_min_progress = setting(bets.loser_min_progress, 0.3, 0, 1)
local pair_daily = math.floor(setting(bets.pair_daily, 3, 0))
local daily_win_cap = math.floor(setting(bets.daily_win_cap, 50000, 0))
local rep_cfg = type(cfg.rep) == "table" and cfg.rep or {}
local rep_on = rep_cfg.enabled ~= false
local rep_win = math.floor(setting(rep_cfg.win, 20, 0, 1000))
local rep_loss = math.floor(setting(rep_cfg.loss, 3, 0, 1000))
local rep_tier_bonus = math.floor(setting(rep_cfg.tier_bonus, 5, 0, 1000))
local rep_pair_daily = math.floor(setting(rep_cfg.pair_daily, 3, 0))
local rep_daily_cap = math.floor(setting(rep_cfg.daily_cap, 60, 0))
local rep_min_rank = math.floor(setting(rep_cfg.min_rank, 5, 0))
local meet_cfg = type(cfg.meet) == "table" and cfg.meet or {}
local meets_on = meet_cfg.enabled == true
local meet_radius = setting(meet_cfg.radius_m, 60, 15, 300)
local meet_period_s = math.floor(setting(meet_cfg.period_min, 30, 5, 1440) * 60)
local meet_notify_radius = setting(meet_cfg.notify_radius_m, 1500, 100, 10000)
local meet_notify_ms = setting(meet_cfg.notify_every_s, 3600, 60, 86400) * 1000
local meet_rep_bonus = math.floor(setting(meet_cfg.rep_bonus, 5, 0, 100))
local surveyors = {}
for _, v in ipairs(type(meet_cfg.surveyors) == "table" and meet_cfg.surveyors or {}) do surveyors[tostring(v)] = true end
local TIERS = {{at = 0, name = "Nobody"}, {at = 50, name = "Known"}, {at = 150, name = "Respected"}, {at = 300, name = "Feared"}}
local NOT_ON_ROADS = {plane = true, helicopter = true, boat = true}
-- Road cells are learned only from these (a known road vehicle; an unknown model teaches nothing).
local ROAD = {utility = true, sedan = true, pickup = true, suv = true, motorcycle = true, muscle = true, van = true,
              coupe = true, sports = true, commercial = true, industrial = true, ["sports-classic"] = true, cycle = true,
              service = true, super = true, compact = true, emergency = true}  -- not off-road: tracks are no streets

local ACT = "online.activities"
local function act(fn, ...) return msix.resources.call(ACT, fn, ...) end
-- register_type answers the street type's token: the money exports (stakes) need it, and only this resource has it.
local token
do
  local ok, res = pcall(act, "register_type", {id = "street", description = "Street race between two drivers", mode = "vehicle",
                                               min_players = 2, max_players = 2, lobby_ms = 60000, countdown_s = 0,
                                               direct_join = false})
  if not ok then msix.log.warn("street activity type not registered:", res) end
  token = ok and type(res) == "string" and res or nil
end

local judge = require("judge")  -- the drive rules shared with online.jobs.taxi (judge.lua)
local J = judge.new({car_limit = car_limit, slack = slack, tick_ms = tick_ms, max_gap_ms = max_gap_ms})
local function now() return msix.time.now_ms() end
local flat = judge.flat

-- ---- finishes ------------------------------------------------------------------------------------------------------
local seeds = {}
for i, f in ipairs(type(cfg.finishes) == "table" and cfg.finishes or {}) do
  if type(f) == "table" and type(f.x) == "number" and type(f.y) == "number" and type(f.z) == "number" then
    seeds[#seeds + 1] = {x = f.x, y = f.y, z = f.z}
  else
    msix.log.warn("finishes[" .. i .. "] needs x, y and z: skipped")
  end
end
local cells = {}       -- "ix:iy" -> {x, y, z, n, who = {hash = true}} (who only until n reaches min_sessions)
local cell_count = 0
local function cell_key(x, y) return math.floor(x / cell_m) .. ":" .. math.floor(y / cell_m) end
-- A short salted hash of a character id: enough to count each character once per cell, not to tell who they are (the
-- salt is this server's own, made once and kept in the store).
local salt = (function()
  local ok, v = pcall(msix.store.get, "salt")
  if ok and type(v) == "string" and #v >= 16 then return v end
  local made = string.format("%x%08x%08x", os.time(), math.random(0, 0x7fffffff), math.random(0, 0x7fffffff))
  pcall(msix.store.set, "salt", made)
  return made
end)()
local function short_hash(s)
  local h = 2166136261
  local text = salt .. "|" .. s
  for i = 1, #text do h = ((h ~ text:byte(i)) * 16777619) & 0xffffffff end
  return string.format("%08x", h)
end
local function save_cell(key, c)
  local who = {}
  if c.n < min_sessions then for h in pairs(c.who) do who[#who + 1] = h end end
  pcall(msix.store.set, "cell:" .. key, {x = c.x, y = c.y, z = c.z, n = c.n, who = who})
end
local function load_cells()
  local cursor
  repeat
    local ok, page = pcall(msix.store.keys, {prefix = "cell:", cursor = cursor, limit = 100})
    if not ok or type(page) ~= "table" then break end
    for _, key in ipairs(page.keys or {}) do
      local c = msix.store.get(key)
      if type(c) == "table" and type(c.x) == "number" and type(c.y) == "number" and type(c.z) == "number" then
        local who = {}
        for _, h in ipairs(type(c.who) == "table" and c.who or {}) do if type(h) == "string" then who[h] = true end end
        if not cells[key:sub(6)] then cell_count = cell_count + 1 end
        cells[key:sub(6)] = {x = c.x, y = c.y, z = c.z, n = math.tointeger(c.n) or 0, who = who}
      end
    end
    cursor = page.cursor
  until not cursor
end
load_cells()

local function candidates()
  local out = {}
  for _, s in ipairs(seeds) do out[#out + 1] = s end
  for _, c in pairs(cells) do
    if c.n >= min_sessions then out[#out + 1] = c end
  end
  return out
end

-- Clockwise degrees from north in the server frame, from a toward b.
local function bearing(a, b)
  local h = math.deg(math.atan(b.x - a.x, b.y - a.y))
  return h < 0 and h + 360 or h
end
local function angle(a, b)
  local d = math.abs(a - b) % 360
  return d > 180 and 360 - d or d
end

-- The finish for a race from `from` (between the two cars, the challenger's facing `heading` or nil). `vary`: a random
-- one of the three best (races from one meet spot must not all go to one learnable finish).
local function pick_finish(from, heading, vary)
  local ranked = {}
  for _, c in ipairs(candidates()) do
    local d = flat(from, c)
    if d >= min_finish and d <= max_finish then
      local score = math.abs(d - ideal_finish)
      if heading and angle(heading, bearing(from, c)) > 90 then score = score + 10000 end
      ranked[#ranked + 1] = {c = c, score = score}
    end
  end
  if #ranked == 0 then return nil end
  table.sort(ranked, function(a, b) return a.score < b.score end)
  local same = 1  -- a varied pick stays among the best kind (ahead, when any finish is ahead)
  while same < #ranked and same < 3 and ranked[same + 1].score < ranked[1].score + 5000 do same = same + 1 end
  local best = ranked[vary and math.random(same) or 1].c
  return {x = best.x, y = best.y, z = best.z, radius = finish_radius}, math.floor(flat(from, best) + 0.5)
end

-- ---- players -------------------------------------------------------------------------------------------------------
local players = {}     -- session -> {character_id, name, off}
local prompts          -- press E (below)
local function name_of(session) return players[session] and players[session].name or "A player" end

local function send(session, name, data)
  if not session then return end
  local ok, err = pcall(msix.ui.send, {session = session, name = name, data = data})
  if not ok then msix.log.warn("ui.send", name, "failed:", err) end
end
local function notify(session, text) send(session, "online.notify", {text = text:sub(1, 120)}) end
local function objective(session, text, at)
  if at then send(session, "online.objective", {text = text:sub(1, 120), x = at.x, y = at.y, z = at.z})
  else send(session, "online.objective", {text = ""}) end
end

local models
local function category(model)
  if not models then
    local ok, m = pcall(msix.vehicles.models)
    if ok and type(m) == "table" then models = m else return nil end  -- not cached: tried again next time
  end
  local m = models[model]
  return type(m) == "table" and m.category or nil
end

-- The player's land vehicle, if they drive one: its position and heading. nil on foot, as a passenger, in a plane,
-- helicopter or boat, or when the car is far from the player (the game no longer drives it).
local CAR_WITH_PLAYER_M = 30
-- A shared street car (stolen from traffic) that the player drives does as well: seat_of knows only SixM's own vehicles.
local function street_car(session)
  if type(msix.npcs) ~= "table" or type(msix.npcs.street_car) ~= "function" then return nil end
  local ok, v = pcall(msix.npcs.street_car, {session = session})
  return ok and type(v) == "table" and type(v.x) == "number" and type(v.y) == "number" and type(v.z) == "number" and v or nil
end
local function driving(session)
  local p = players[session]
  if not p then return nil end
  local okp, me = pcall(msix.world.player_pose, {session = session})
  local ok, seat = pcall(msix.vehicles.seat_of, {character_id = p.character_id})
  if not okp or type(me) ~= "table" then return nil end
  if not ok or type(seat) ~= "table" then
    local s = street_car(session)
    local cat = s and category(s.model)
    if not s or NOT_ON_ROADS[cat or ""] or flat(s, me) > CAR_WITH_PLAYER_M then return nil end
    return {x = s.x, y = s.y, z = s.z, heading = tonumber(s.heading), vehicle_id = "street:" .. tostring(s.entity),
            road = ROAD[cat or ""] == true, speed = tonumber(s.speed)}
  end
  if seat.seat ~= 0 then return nil end
  local got, v = pcall(msix.vehicles.get, {vehicle_id = seat.vehicle_id})
  local at = got and type(v) == "table" and v.location
  if type(at) ~= "table" or type(at.x) ~= "number" or type(at.y) ~= "number" or type(at.z) ~= "number" then return nil end
  local cat = category(v.model)
  if NOT_ON_ROADS[cat or ""] then return nil end
  if flat(at, me) > CAR_WITH_PLAYER_M then return nil end
  local vel = type(v.velocity) == "table" and v.velocity or nil  -- the driver's own reported velocity, when given (judge.lua)
  local spd = vel and type(vel.x) == "number" and type(vel.y) == "number" and math.sqrt(vel.x ^ 2 + vel.y ^ 2) or nil
  return {x = at.x, y = at.y, z = at.z, heading = type(at.heading) == "number" and at.heading or nil, vehicle_id = seat.vehicle_id,
          road = ROAD[cat or ""] == true, speed = spd}
end

local function instance_of(session)
  local p = players[session]
  if not p then return nil end
  local ok, r = pcall(msix.instances.of, {character_id = p.character_id})
  return ok and type(r) == "table" and r.instance or nil
end

-- ---- car meets ----------------------------------------------------------------------------------------------------
local spots = {}  -- id -> {id, name, x, y, z, heading}
for i, m in ipairs(type(cfg.meet_spots) == "table" and cfg.meet_spots or {}) do
  if type(m) == "table" and type(m.x) == "number" and type(m.y) == "number" and type(m.z) == "number" then
    local id = tostring(m.id or ("c" .. i))
    spots[id] = {id = id, name = tostring(m.name or "Car meet"):sub(1, 40), x = m.x, y = m.y, z = m.z, heading = m.heading}
  end
end
do  -- spots surveyors recorded in game
  local cursor
  repeat
    local ok, page = pcall(msix.store.keys, {prefix = "meetspot:", cursor = cursor, limit = 100})
    if not ok or type(page) ~= "table" then break end
    for _, key in ipairs(page.keys or {}) do
      local m = msix.store.get(key)
      if type(m) == "table" and type(m.x) == "number" and type(m.id) == "string" then
        if spots[m.id] then msix.log.warn("meet spot", m.id, "is in config.toml and the store: the config one is kept")
        else spots[m.id] = m end
      end
    end
    cursor = page.cursor
  until not cursor
end
local function spot_list()
  local list = {}
  for _, m in pairs(spots) do list[#list + 1] = m end
  table.sort(list, function(a, b) return a.id < b.id end)
  return list
end
-- The meet now: the same for every player, from the server's clock. The spot chosen for a period stays for that whole
-- period (spots added or removed apply from the next one), unless it is removed.
local current = {period = -1, id = nil}
local function active_meet()
  if not meets_on then return nil end
  local period = os.time() // meet_period_s
  local left = meet_period_s - os.time() % meet_period_s
  if current.period == period and current.id and spots[current.id] then return spots[current.id], left end
  local list = spot_list()
  if #list == 0 then current.period, current.id = period, nil; return nil end
  local m = list[period % #list + 1]
  current.period, current.id = period, m.id
  return m, left
end
-- The public world (as online.sessions: no instance, or one that is not solo or invite-only).
local function public(session)
  local inst = instance_of(session) or ""
  return inst:sub(1, 5) ~= "solo:" and inst:sub(1, 7) ~= "invite:"
end
-- The active meet `car` is at (public world, within its radius), or nil.
local function at_meet(session, car)
  local m = active_meet()
  if not m or not car or not public(session) then return nil end
  if flat(car, m) <= meet_radius and math.abs(car.z - m.z) <= 8 then return m end
  return nil
end

-- ---- challenges and races ------------------------------------------------------------------------------------------
local pending = {}     -- challenged session -> {from, expires}
local outgoing = {}    -- challenger session -> challenged session
local refused = {}     -- "from>to" -> time until which from cannot ask to again
local last_ask = {}    -- challenger session -> when they last challenged anyone
local races = {}       -- id -> race
local racing = {}      -- session -> race id
local by_activity = {} -- activity instance id -> race id
local next_id = 0

-- In a race lobby, a mission, a pool match or any other online.activities activity (as online.pool checks).
local function in_activity(session)
  local p = players[session]
  if not p then return false end
  local ok, iid = pcall(act, "activity_of", p.character_id)
  return ok and type(iid) == "string" and iid ~= ""
end
local function busy(session) return racing[session] ~= nil end

local function clear_challenge(to)
  local c = pending[to]
  if not c then return nil end
  pending[to] = nil
  if outgoing[c.from] == to then outgoing[c.from] = nil end
  return c
end

local function other(race, session) return race.a == session and race.b or race.a end

local LOSS_TEXT = {
  ["left-car"] = {"left their car", "Street race lost: you left the driver's seat"},
  died = {"died", "Street race lost: you died"},
  ["gave-up"] = {"gave up", "You gave up the street race"},
  teleported = {"teleported", "Street race lost: you moved further than a car can drive"},
  left = {"left", "Street race lost"},
}

local function day() return os.date("!%Y%m%d") end
local function account(session) return players[session] and players[session].account_id or ("unknown:" .. session) end
local function pair_key(a, b)
  local x, y = account(a), account(b)
  return "pair:" .. day() .. ":" .. (x < y and (x .. "|" .. y) or (y .. "|" .. x))
end
local function store_num(key) local ok, v = pcall(msix.store.get, key); return ok and tonumber(v) or 0 end

-- ---- street rep ----------------------------------------------------------------------------------------------------
local function rep_of(character_id) return math.max(0, math.floor(store_num("rep:" .. character_id))) end
local function rank_of_char(character_id)
  local ok, prof = pcall(msix.resources.call, "online.progression", "profile", character_id)
  return ok and type(prof) == "table" and prof.progression and tonumber(prof.rank) or nil
end
local function tier_of(rep)
  local t = 1
  for i, tier in ipairs(TIERS) do if rep >= tier.at then t = i end end
  return t
end
-- Adds `delta` to a character's rep with one atomic increment (never below 0; a failed write changes nothing). Returns
-- the new rep and whether the tier changed (+1 up, -1 down), or nil when the store could not be written.
local function add_rep(character_id, delta)
  local ok, after = pcall(msix.store.incr, "rep:" .. character_id, delta)
  if not ok or type(after) ~= "number" then return nil end
  if after < 0 then  -- clamp at 0 with a second increment, never a read-and-write
    local ok2, fixed = pcall(msix.store.incr, "rep:" .. character_id, -after)
    after = ok2 and fixed or 0
  end
  local before = math.max(0, after - delta)
  local tb, ta = tier_of(before), tier_of(after)
  return after, (ta > tb and 1) or (ta < tb and -1) or 0
end
-- The rep of a race that ended (see the header). Returns a line for each player. `fair`: counted(race, winner).
local function settle_rep(race, winner, reason, loser_reason, killed, fair)
  if not rep_on or not winner then return {} end
  local loser = other(race, winner)
  local lines = {}
  local function show(s, delta, now, moved)
    local tier = TIERS[tier_of(now)].name
    local text = string.format("Street rep %+d: %d (%s)", delta, now, tier)
    if moved > 0 then text = text .. ". You're " .. tier .. " now" elseif moved < 0 then text = text .. ". You dropped to " .. tier end
    lines[s] = text
    race.rep = race.rep or {}
    race.rep[s] = {delta = delta, rep = now, tier = tier}
  end
  local lc, wc = race.chars[loser], race.chars[winner]
  if not lc or not wc then return lines end
  fair = reason == "finished" and fair
  -- The loser pays: for a forfeit of their own doing, or a fair loss. Not when killed by a player, nor when the
  -- winner did not fairly win.
  local pays = (reason ~= "finished" and not killed) or fair
  local bonus_tiers = math.max(0, tier_of(rep_of(lc)) - tier_of(rep_of(wc)))  -- before the loss
  if pays and rep_loss > 0 then
    local now, moved = add_rep(lc, -rep_loss)
    if now then show(loser, -rep_loss, now, moved) end
  end
  if not fair then return lines end
  local lr = rank_of_char(lc)
  if not lr or lr < rep_min_rank then
    lines[winner] = "No street rep: the other racer's rank is too low"
    return lines
  end
  local a, b = account(winner), account(loser)
  local key = "repwins:" .. day() .. ":" .. (a < b and (a .. "|" .. b) or (b .. "|" .. a))
  local okc, wins = pcall(msix.store.incr, key, 1, {ttl_s = 2 * 86400})
  if not okc or wins > rep_pair_daily then
    if okc then pcall(msix.store.incr, key, -1, {ttl_s = 2 * 86400}) end
    lines[winner] = "No street rep: you two have raced for rep enough today"
    return lines
  end
  local gain = rep_win + rep_tier_bonus * bonus_tiers + (race.meet and meet_rep_bonus or 0)  -- inside the same limits
  local gkey = "repgain:" .. day() .. ":" .. wc
  local okg, gained = pcall(msix.store.incr, gkey, gain, {ttl_s = 2 * 86400})
  if not okg or gained > rep_daily_cap then
    if okg then pcall(msix.store.incr, gkey, -gain, {ttl_s = 2 * 86400}) end
    pcall(msix.store.incr, key, -1, {ttl_s = 2 * 86400})
    lines[winner] = "No street rep: you've gained your street rep for today"
    return lines
  end
  local now, moved = add_rep(wc, gain)
  if now then show(winner, gain, now, moved) end
  return lines
end

-- Did `winner` fairly win a finished race? The one check bets and rep share. Returns true, or false and why.
local function counted(race, winner)
  local loser = other(race, winner)
  local lr, wr = race.racers[loser], race.racers[winner]
  if (lr.progress or 0) < loser_min_progress * race.straight then return false, "the other racer hardly raced" end
  if wr.tainted then return false, "the winner's position jumped during the race" end
  if not (players[winner] and players[winner].account_id and players[loser] and players[loser].account_id) or
     account(winner) == account(loser) then
    return false, "not two known accounts"
  end
  return true
end

-- Adds to a counter and returns its new value, false when the store refuses. `memo[name]` keeps that value before it is
-- written: a call the server cuts off anywhere (its time limit) and runs again writes the same value, never adds twice.
local function reserve(memo, name, key, amount, ttl_s)
  local ok = pcall(function()
    memo[name] = memo[name] or (math.tointeger(msix.store.get(key)) or 0) + amount
    msix.store.set(key, memo[name], {ttl_s = ttl_s})
  end)
  return ok and memo[name] or false
end
-- The money of a race with a stake (see the header), before the activity ends. Returns a line for each player.
local function settle_money(race, winner, reason, loser_reason, killed)
  if not race.stake then return {} end
  local iid, a, b = race.activity, race.a, race.b
  local function refund_both(why)
    pcall(act, "refund", token, iid)
    return {[a] = "Stakes returned: " .. why, [b] = "Stakes returned: " .. why}
  end
  if not winner then return refund_both((reason == "false-start" or reason == "head-start") and "the race was called off" or "nobody won") end
  local loser = other(race, winner)
  if reason == "finished" then
    local fair, why = counted(race, winner)
    if not fair then return refund_both(why) end
    local won_key = "won:" .. day() .. ":" .. account(winner)
    local paid = race.stake * 2 - math.floor(race.stake * 2 * fee_percent / 100) - race.stake
    -- Reserve both limits before paying, and give them back if the pot is not paid (a crash in between under-pays
    -- nobody: the limit is only used up early).
    -- Kept with the race: a call that is cut off (its time limit) and runs again reserves nothing twice, nor gives back twice.
    local ttl, pair = 2 * 86400, pair_key(a, b)
    local function pair_back() reserve(race, "pair_back", pair, -1, ttl) end
    local pairs_now = reserve(race, "pairs_now", pair, 1, ttl)
    if not pairs_now then return refund_both("the bet could not be recorded") end
    if pairs_now > pair_daily then
      pair_back()
      return refund_both("you two have had your paid races today")
    end
    local won_now = reserve(race, "won_now", won_key, paid, ttl)
    if not won_now or won_now > daily_win_cap then
      if won_now then reserve(race, "won_back", won_key, -paid, ttl) end
      pair_back()
      return refund_both("the daily winnings limit is reached")
    end
    local ok, res = pcall(act, "settle_pot", token, iid, race.chars[winner], fee_percent)
    if not ok and tostring(res):find("already settled", 1, true) then  -- this ran before and was cut off after it paid
      return {[winner] = "You won the bet", [loser] = string.format("You lost your %s stake", money(race.stake))}
    end
    if ok and res.pending then  -- decided, not yet paid: online.activities pays it in a moment, or at the winner's next login
      return {[winner] = string.format("You won %s: it is paid in a moment", money(res.paid - race.stake)),
              [loser] = string.format("You lost your %s stake", money(race.stake))}
    end
    if not ok then
      msix.log.warn("street race", race.id, "pot not paid:", res)
      reserve(race, "won_back", won_key, -paid, ttl)
      pair_back()
      return refund_both("the pot could not be paid")
    end
    return {[winner] = string.format("You won %s (a %s fee)", money(res.paid - race.stake), money(res.fee)),
            [loser] = string.format("You lost your %s stake", money(race.stake))}
  end
  if loser_reason == "died" and killed then return refund_both("a player killed a racer") end
  pcall(act, "forfeit_stake", token, iid, race.chars[loser])
  pcall(act, "refund", token, iid, race.chars[winner])
  return {[winner] = "Your stake is returned (no winnings: the race was not finished)",
          [loser] = string.format("You lost your %s stake", money(race.stake))}
end

-- Ends a race. `winner` nil: nobody wins (`reason` time-up, false-start or head-start). Otherwise `loser_reason` is why the other
-- lost (beaten when the winner crossed the finish). `killed`: the loser died at another player's hand.
-- The end is many writes and the server may cut a call off anywhere (its time limit): close_race remembers each step, and the
-- tick calls it until the race is gone. The money is moved once (online.activities), and nobody stays "racing".
local CLOSE_TRIES = 10
local function close_race(race)
  local o, t = race.outcome, race.outcome.time_ms
  local winner, reason, loser_reason, culprit, killed = o.winner, o.reason, o.loser_reason, o.culprit, o.killed
  race.close_at, race.tries = now() + 1000, (race.tries or 0) + 1
  -- Given up: ending the activity gives stakes back that nobody won.
  if not race.money then race.money = race.tries > CLOSE_TRIES and {} or settle_money(race, winner, reason, loser_reason, killed) end
  if not race.rep_lines then
    race.rep_lines = {}  -- before it counts: rep lost to a cut is better than rep counted twice
    race.rep_lines = settle_rep(race, winner, reason, loser_reason, killed, winner and reason == "finished" and counted(race, winner))
  end
  local money, rep_lines = race.money, race.rep_lines
  for _, s in ipairs(race.told and {} or {race.a, race.b}) do
    racing[s] = nil
    objective(s, "")
    local opp = name_of(other(race, s))
    local won = winner == s
    local why = won and reason or (winner and loser_reason or reason)
    local r = race.rep and race.rep[s]
    send(s, "online.street.result", {won = won, reason = why, opponent = opp, time_ms = won and t or nil,
                                     rep = r and r.rep or nil, rep_delta = r and r.delta or nil, tier = r and r.tier or nil})
    local text
    if won and reason == "finished" then
      text = string.format("You won the street race against %s (%.1f s)", opp, (t or 0) / 1000)
    elseif won then
      text = string.format("You won the street race: %s %s", opp, (LOSS_TEXT[loser_reason] or LOSS_TEXT.left)[1])
    elseif winner and loser_reason == "beaten" then
      text = string.format("%s won the street race", opp)
    elseif winner then
      text = (LOSS_TEXT[loser_reason] or LOSS_TEXT.left)[2]
    elseif reason == "false-start" then
      text = culprit == s and "Street race called off: you moved before GO"
             or string.format("Street race called off: %s moved before GO", opp)
    elseif reason == "head-start" then
      text = "Street race called off: one car stopped far ahead. Line up and try again"
    else
      text = "Street race over: nobody reached the finish in time"
    end
    notify(s, text)
    if money[s] then notify(s, money[s]) end
    if rep_lines[s] then notify(s, rep_lines[s]) end
  end
  race.told = true
  if race.activity then  -- the winner's finish and the loser's leave in online.activities (nothing is paid in 1.0)
    by_activity[race.activity] = nil
    if winner then
      local p = players[winner] or race.chars[winner]
      if p then pcall(act, "finish", race.activity, p.character_id or p, {time_ms = t or 0, cash = 0, rp = 0}) end
    end
    for _, s in ipairs({race.a, race.b}) do
      if s ~= winner then pcall(act, "leave", s, "street-" .. tostring(winner and loser_reason or reason)) end
    end
    pcall(act, "complete", race.activity, winner and "finished" or "cancelled")
  end
  msix.log.info("street race", race.id, "ended:", winner and ("won by " .. name_of(winner)) or "no winner", reason, loser_reason or "")
  races[race.id] = nil
end
local function finish_race(race, winner, reason, loser_reason, culprit, killed)
  if race.state == "ended" then return end
  race.state = "ended"
  race.outcome = {winner = winner, reason = reason, loser_reason = loser_reason, culprit = culprit, killed = killed,
                  time_ms = race.go_ms and now() - race.go_ms or nil}
  close_race(race)
end

-- `loser` loses (the other wins), for `why`. `killed`: a death another player caused.
local function lose(race, loser, why, killed) finish_race(race, other(race, loser), "forfeit", why, nil, killed) end

-- Races whose start was cut off (its time limit) after their activity was made: called off, stakes back.
local starting = {}  -- activity instance id -> {a, b, at}
local function call_off(t)
  for iid, s in pairs(starting) do
    if t >= s.at then
      s.at = t + 10000
      if by_activity[iid] == nil then
        pcall(act, "refund", token, iid)
        for _, back in ipairs({s.a, s.b}) do pcall(act, "leave", back, "street-cancelled") end
        pcall(act, "complete", iid, "cancelled")
      end
      starting[iid] = nil
      return
    end
  end
end

local function start_race(a, b, finish, distance, stake)
  next_id = next_id + 1
  local id = "s" .. next_id
  local t = now()
  local race = {id = id, a = a, b = b, finish = finish, distance = distance, state = "countdown",
                count = countdown_s, next_count = t, racers = {}, chars = {}}
  local iid
  local ok, res = pcall(act, "create", "street", {name = "Street race", key = id, max_players = 2, min_players = 2,
                                                  lobby_ms = 60000, countdown_s = 0, rewards = {}})
  if ok then iid = res else error("busy: " .. tostring(res), 0) end
  starting[iid] = {a = a, b = b, at = t + 2000}
  for _, s in ipairs({a, b}) do
    local joined, err = pcall(act, "join", iid, s)
    if not joined then
      for _, back in ipairs({a, b}) do pcall(act, "leave", back, "street-cancelled") end
      pcall(act, "complete", iid, "cancelled")
      starting[iid] = nil
      error(tostring(err):match("^[a-z][a-z%-]*:") and err or ("busy: " .. tostring(err)), 0)
    end
  end
  if stake then  -- both stakes before the countdown; one that cannot be taken calls it off and gives the other back
    for _, s in ipairs({a, b}) do
      local ok, err = pcall(act, "stake", token, iid, players[s].character_id, stake)
      if not ok then
        pcall(act, "refund", token, iid)
        for _, back in ipairs({a, b}) do pcall(act, "leave", back, "street-cancelled") end
        pcall(act, "complete", iid, "cancelled")
        starting[iid] = nil
        error("not-enough: " .. name_of(s) .. " can't cover the " .. money(stake) .. " stake", 0)
      end
    end
    race.stake = stake
  end
  race.activity = iid
  by_activity[iid] = id
  for _, s in ipairs({a, b}) do
    local car = driving(s)
    race.chars[s] = players[s] and players[s].character_id
    local r = judge.track(car, t)
    r.start, r.accept, r.car_ms = car, car, t
    race.racers[s] = r
    racing[s] = id
  end
  races[id] = race
  starting[iid] = nil
  -- The finish, its route and the distance at once: the seconds before GO are for looking where to go.
  for _, s in ipairs({a, b}) do
    objective(s, string.format("Street race against %s: %.1f km. Wait for ~g~GO~s~", name_of(other(race, s)), distance / 1000), finish)
  end
  msix.log.info("street race", id, name_of(a), "vs", name_of(b), "finish", math.floor(finish.x), math.floor(finish.y), distance, "m")
  return race
end

-- One racer's step: the fraction of the tick at which they entered the finish, "teleported", or nil (judge.lua).
local function step(race, r, car, t)
  local res, from = judge.step(J, r, car, t, race.finish)
  if res == "teleported" then return "teleported" end
  if res ~= "counted" then return nil end
  local at = judge.crossing(from, car, race.finish, vertical)
  if at and r.progress >= min_driven * race.straight and t - race.go_ms >= race.straight / max_avg * 1000 then return at end
  return nil
end

-- How much closer to the finish a racer may come while the cars roll out: false_start, and for one who was moving at the
-- accept a second to react and an easy stop, 50 m at most. The other's own gain counts as well: two cars rolling on
-- together stay level. Whoever only brakes, late or with lag, stays inside it.
local function head_start(race)
  local gain = {}
  for _, s in ipairs({race.a, race.b}) do
    local r = race.racers[s]
    gain[s] = flat(r.accept, race.finish) - flat(r.start, race.finish)
  end
  for _, s in ipairs({race.a, race.b}) do
    local v = race.racers[s].accept.speed or 0
    if gain[s] - math.max(0, gain[other(race, s)]) > false_start + math.min(50, v + v * v / 12) then return true end
  end
  return false
end

local function tick_race(race, t)
  if race.state == "ended" then  -- its end was cut off
    if t >= race.close_at then close_race(race) end
    return
  end
  if race.state == "countdown" then
    -- Accepted while rolling: the count waits until both stand (roll_ms at most) and the start line is where they stopped.
    -- Without this, braking for 12 m counted as moving before GO.
    if race.rolling ~= false then
      local moving
      for _, s in ipairs({race.a, race.b}) do
        local r, car = race.racers[s], driving(s)
        if car then
          r.start, r.car_ms = car, t
          if (car.speed or 0) > 3 then moving = true end
        end
      end
      race.rolling = race.rolling or t
      if moving and t - race.rolling < roll_ms then
        if not race.told_stop then
          race.told_stop = true
          for _, s in ipairs({race.a, race.b}) do notify(s, "Stop for the start") end
        end
        return
      end
      race.rolling, race.next_count = false, t
      if head_start(race) then return finish_race(race, nil, "head-start") end
    end
    for _, s in ipairs({race.a, race.b}) do
      local r, car = race.racers[s], driving(s)
      if car and r.start and flat(car, r.start) > false_start then return finish_race(race, nil, "false-start", nil, s) end
      if car then r.car_ms = t
      elseif t - r.car_ms >= out_of_car_ms then return lose(race, s, "left-car") end
    end
    if t < race.next_count then return end
    if race.count > 0 then
      for _, s in ipairs({race.a, race.b}) do
        send(s, "online.street.countdown", {seconds = race.count, opponent = name_of(other(race, s))})
        notify(s, tostring(race.count))
      end
      race.count = race.count - 1
      race.next_count = t + 1000
      return
    end
    race.state, race.go_ms = "racing", t
    for _, s in ipairs({race.a, race.b}) do
      local r = race.racers[s]
      judge.reset_clock(r, t, driving(s))  -- r.car_ms keeps running from the countdown: out of the car before GO is not forgiven
      send(s, "online.street.started", {opponent = name_of(other(race, s)), distance_m = race.distance,
                                        finish = {x = race.finish.x, y = race.finish.y, z = race.finish.z, radius = race.finish.radius}})
      notify(s, "GO")
      objective(s, "Street race: get to the finish first", race.finish)
    end
    race.straight = flat(race.racers[race.a].start or race.finish, race.finish)
    return
  end
  if t - race.go_ms >= max_race_ms then return finish_race(race, nil, "time-up") end
  local best, best_at
  for _, s in ipairs({race.a, race.b}) do
    local r, car = race.racers[s], driving(s)
    if not car then
      if t - r.car_ms >= out_of_car_ms then return lose(race, s, "left-car") end
      judge.lost(r)  -- out of the car: the next pose in it only re-anchors
    else
      r.car_ms = t
      local at = step(race, r, car, t)
      if at == "teleported" then return lose(race, s, "teleported") end
      if at and (not best_at or at < best_at) then best, best_at = s, at end  -- both in one tick: the earlier crossing
    end
  end
  if best then finish_race(race, best, "finished", "beaten") end
end

msix.timer.every(tick_ms, function()
  local t = now()
  for to, c in pairs(pending) do
    if t >= c.expires then
      clear_challenge(to)
      refused[c.from .. ">" .. to] = t + cooldown_ms
      notify(c.from, name_of(to) .. " did not answer your street race")
    end
  end
  for key, until_ms in pairs(refused) do if until_ms <= t then refused[key] = nil end end
  call_off(t)
  for _, race in pairs(races) do tick_race(race, t) end
end)

-- online.activities took a racer out (they changed session, or staff removed them): they lose.
msix.on("online.activity.left", function(e, info)
  if info.source ~= ACT or type(e) ~= "table" or type(e.instance_id) ~= "string" then return end
  local race = races[by_activity[e.instance_id] or ""]
  if not race or race.state == "ended" or type(e.reason) == "string" and e.reason:sub(1, 7) == "street-" then return end
  for _, s in ipairs({race.a, race.b}) do
    if race.chars[s] == e.character_id then return lose(race, s, "left") end
  end
end)

-- ---- learning road cells -------------------------------------------------------------------------------------------
local last_seen = {}   -- session -> {x, y, t}
if learn_on and max_cells > 0 then
  msix.timer.every(learn_ms, function()
    local t = now()
    for session, p in pairs(players) do
      local car = driving(session)
      if car and not car.road then car = nil end  -- an unknown or non-road model teaches nothing
      local prev = last_seen[session]
      last_seen[session] = car and {x = car.x, y = car.y, t = t} or nil
      if car and prev and t > prev.t then
        local v = flat(car, prev) / ((t - prev.t) / 1000)
        if v >= 8 and v <= 60 then
          local key = cell_key(car.x, car.y)
          local c = cells[key]
          -- The first driver does not fix the height for everyone (a flyover, a car park, a teleport): a second level is
          -- counted beside the first, and each needs its own min_sessions characters.
          if c and math.abs(car.z - c.z) > height_tolerance then key = key .. ":2"; c = cells[key] end
          if not c and cell_count < max_cells then
            c = {x = car.x, y = car.y, z = car.z, n = 0, who = {}}
            cells[key] = c
            cell_count = cell_count + 1
          end
          local h = short_hash(p.character_id)
          if c and c.n < min_sessions and not c.who[h] and math.abs(car.z - c.z) <= height_tolerance then
            c.who[h] = true
            c.n = c.n + 1
            if c.n >= min_sessions then c.who = {} end
            save_cell(key, c)
          end
        end
      end
    end
  end)
end

-- ---- meet blips and notices ---------------------------------------------------------------------------------------
local meet_sent = {}     -- session -> the meet id its map shows ("" for none)
local meet_told = {}     -- session -> {[meet id] = when}
local function send_meet(session, m)
  meet_sent[session] = m and m.id or ""
  send(session, "online.blips", {layer = "street_meet", blips = m and {{id = "meet:" .. m.id, kind = "race", as = "car_meet", x = m.x, y = m.y, z = m.z}} or {}})
end
if meets_on then
  msix.timer.every(5000, function()
    local m = active_meet()
    local t = now()
    for session, p in pairs(players) do
      local shown = (public(session) and not p.off) and m or nil  -- no meet on the map in solo or invite-only rooms
      if meet_sent[session] ~= (shown and shown.id or "") then send_meet(session, shown) end
      if m and not p.off and not racing[session] then
        local car = driving(session)
        local told = meet_told[session] or {}
        meet_told[session] = told
        if car and public(session) and flat(car, m) <= meet_notify_radius and t - (told[m.id] or -meet_notify_ms) >= meet_notify_ms then
          told[m.id] = t
          notify(session, "Car meet at " .. m.name .. ": drive there and challenge someone")
        end
      end
    end
  end)
end

local function surveyor(session)
  local p = players[session]
  return p and p.account_id and surveyors[p.account_id] == true
end
-- Nearest known road spot (seeds and learned cells) to `at`, and its distance.
local function nearest_road(at)
  local best, best_d
  for _, c in ipairs(candidates()) do
    local d = flat(at, c)
    if not best_d or d < best_d then best, best_d = c, d end
  end
  return best, best_d
end
local function meet_command(session, what, rest)
  if what == nil or what == "" then
    local m, left = active_meet()
    if not m then return {meet = false} end
    return {meet = m.name, id = m.id, x = m.x, y = m.y, z = m.z, changes_in_s = left}
  end
  if not surveyor(session) then error("not-permitted: only meet surveyors record meet spots", 0) end
  if what == "list" then return {spots = spot_list()} end
  if what == "remove" then
    local id = rest[1]
    if not id or not spots[id] then error("not-found: no meet spot " .. tostring(id), 0) end
    spots[id] = nil
    pcall(msix.store.delete, "meetspot:" .. id)
    msix.log.info("meet spot", id, "removed by", players[session].account_id)
    return {removed = id}
  end
  if what == "add" then
    local car = driving(session)
    if not car then error("invalid: park your car where the meet is", 0) end
    local road, d = nearest_road(car)
    if not road or d > 300 or math.abs(road.z - car.z) > 10 then
      error("invalid: no known road here at this height (drive on the roads around it first)", 0)
    end
    local name = table.concat(rest, " "):gsub("[%c]", ""):sub(1, 40)
    if name == "" then error("invalid: streetrace meet add <name>", 0) end
    local okn, n = pcall(msix.store.incr, "meetspot_next", 1)
    if not okn or type(n) ~= "number" then error("failed: the spot could not be numbered; try again", 0) end
    local id = string.format("s%04d", n)
    local m = {id = id, name = name, x = car.x, y = car.y, z = car.z, heading = car.heading, by = players[session].account_id}
    spots[id] = m
    pcall(msix.store.set, "meetspot:" .. id, m)
    msix.log.info("meet spot", id, name, string.format("%.1f %.1f %.1f", car.x, car.y, car.z), "by", m.by)
    return {added = id, name = name}
  end
  error("invalid: streetrace meet [add <name> | remove <id> | list]", 0)
end

-- ---- sessions ------------------------------------------------------------------------------------------------------
msix.on("session.character_activated", function(e)
  if type(e) ~= "table" or type(e.session) ~= "string" then return end
  local name, acct = e.character_id, e.account_id
  local ok, info = pcall(msix.session.get, {session = e.session})
  if ok and type(info) == "table" then
    name = info.display_name or name
    acct = info.account_id or acct
  end
  players[e.session] = {character_id = e.character_id, name = tostring(name or "A player"):sub(1, 32),
                        account_id = acct and tostring(acct) or nil}
  meet_sent[e.session] = nil  -- a resumed connection gets the meet blip again
end)
local function gone(e)
  if type(e) ~= "table" or type(e.session) ~= "string" then return end
  local s = e.session
  local id = racing[s]
  if id and races[id] then lose(races[id], s, "left") end
  clear_challenge(s)
  if outgoing[s] then clear_challenge(outgoing[s]) end
  players[s], last_seen[s], last_ask[s] = nil, nil, nil
  meet_sent[s], meet_told[s] = nil, nil
  prompts.drop(s)
end
msix.on("session.character_deactivated", gone)
msix.on("session.closed", gone)
msix.on("gameplay.player.died", function(e)
  if type(e) ~= "table" or not e.character_id then return end
  -- Killed by a player only when the source is a character playing here ("game" is a crash, a fall or an NPC).
  local killed = false
  if type(e.source) == "string" and e.source ~= e.character_id then
    for _, q in pairs(players) do if q.character_id == e.source then killed = true end end
  end
  for s, p in pairs(players) do
    if p.character_id == e.character_id and racing[s] and races[racing[s]] then lose(races[racing[s]], s, "died", killed) end
  end
end)

-- ---- commands ------------------------------------------------------------------------------------------------------
local function rank_of(session)
  local ok, prof = pcall(msix.resources.call, "online.progression", "profile", players[session].character_id)
  return ok and type(prof) == "table" and prof.progression and tonumber(prof.rank) or nil
end
-- A stake both players can bet: nil when none was asked; an error when bets are off or the stake is out of range.
local function check_stake(stake, a, b)
  if not stake then return nil end
  if not bets_on or not token then error("invalid: this server has no street race bets", 0) end
  if stake < min_stake or stake > max_stake then error(string.format("invalid: a stake is %s to %s", money(min_stake), money(max_stake)), 0) end
  for _, s in ipairs({a, b}) do
    if s then
      local r = rank_of(s)
      if not r or r < min_rank then error("not-permitted: bets need rank " .. min_rank .. " (" .. name_of(s) .. ")", 0) end
    end
  end
  for _, s in ipairs({a, b}) do
    if s and not (players[s] and players[s].account_id) then error("not-permitted: bets need a signed-in account", 0) end
  end
  if b and account(a) == account(b) then error("not-permitted: no bets between one account's characters", 0) end
  return stake
end

local function challenge(session, who, stake, to)  -- `to`: this player and nobody else
  if busy(session) then error("busy: you are in a street race (streetrace cancel to give up)", 0) end
  if in_activity(session) then error("busy: leave your race, mission or match first", 0) end
  local t = now()
  if last_ask[session] and last_ask[session] + rate_ms > t then error("busy: wait a few seconds before challenging again", 0) end
  local me = driving(session)
  if not me then error("invalid: drive a car to challenge someone", 0) end
  local mine = instance_of(session)
  local meet = at_meet(session, me)  -- at a car meet: anyone at the same meet, not only the car next to you
  local target, target_d
  for s, p in pairs(players) do
    if s ~= session and (not to or s == to) and (not who or p.name:lower():sub(1, #who) == who:lower()) then
      local car = driving(s)
      if car and instance_of(s) == mine then
        local d = flat(car, me)
        local near = d <= challenge_radius or (meet and at_meet(s, car) == meet)
        if near and (not target_d or d < target_d) then target, target_d = s, d end
      end
    end
  end
  if not target then
    error(who and ("not-found: no driver called " .. who .. " next to you") or "not-found: pull up next to another player's car", 0)
  end
  if players[target].off then error("not-permitted: " .. name_of(target) .. " is not taking street races", 0) end
  if busy(target) or in_activity(target) then error("busy: " .. name_of(target) .. " is busy with something else", 0) end
  if (refused[session .. ">" .. target] or 0) > t then error("busy: wait a bit before asking " .. name_of(target) .. " again", 0) end
  stake = check_stake(stake, session, target)
  if outgoing[session] then clear_challenge(outgoing[session]) end
  local old = clear_challenge(target)  -- the newest challenge replaces an older one
  if old then notify(old.from, name_of(target) .. " got another street race challenge") end
  pending[target] = {from = session, expires = t + accept_ms, stake = stake}
  outgoing[session] = target
  last_ask[session] = t
  send(target, "online.street.challenge", {from = name_of(session), expires_s = math.floor(accept_ms / 1000), stake = stake})
  local tier = rep_on and (" (" .. TIERS[tier_of(rep_of(players[session].character_id))].name .. ")") or ""
  local how = prompts.can(target) and "" or (": /streetrace accept" .. (stake and " " .. stake or ""))
  notify(target, name_of(session) .. tier .. " challenges you to a street race" .. (stake and " for " .. money(stake) or "") .. how)
  if stake then notify(target, "Leaving, giving up or a dropped connection loses the stake") end
  notify(session, "Street race challenge sent to " .. name_of(target) .. (stake and (" for " .. money(stake)) or ""))
  return {challenged = name_of(target), stake = stake}
end

local function accept(session, named)
  local c = pending[session]
  if not c then error("not-found: nobody challenged you", 0) end
  if c.stake and named ~= c.stake then
    error(string.format("invalid: this challenge is for %s: /streetrace accept %d", money(c.stake), c.stake), 0)
  end
  local from = c.from
  if busy(session) or busy(from) or in_activity(session) or in_activity(from) then
    clear_challenge(session)
    error("busy: one of you is in a race or another activity", 0)
  end
  local mine, theirs = driving(session), driving(from)
  if not mine or not theirs then error("invalid: both of you must be driving", 0) end
  local meet = at_meet(session, mine)
  if meet and at_meet(from, theirs) ~= meet then meet = nil end
  if instance_of(session) ~= instance_of(from) or (not meet and flat(mine, theirs) > challenge_radius * 2) then
    clear_challenge(session)
    error("invalid: you are no longer next to each other", 0)
  end
  if meet and flat(mine, theirs) > 20 then  -- a meet widens who you can challenge, not the start: side by side
    error("invalid: pull up next to each other at the meet (within 20 m), then accept", 0)
  end
  clear_challenge(session)
  local stake = c.stake
  if stake then
    check_stake(stake, from, session)
    if store_num(pair_key(from, session)) >= pair_daily then error("busy: you two have had your paid races today", 0) end
  end
  local mid = {x = (mine.x + theirs.x) / 2, y = (mine.y + theirs.y) / 2, z = (mine.z + theirs.z) / 2}
  local finish, distance
  if meet then finish, distance = pick_finish(meet, meet.heading, true)  -- from the meet spot, one of its best three
  else finish, distance = pick_finish(mid, theirs.heading) end
  if not finish then
    notify(from, "No street race finish near here yet: try another part of the map")
    error("not-found: no street race finish near here yet; try another part of the map", 0)
  end
  local race = start_race(from, session, finish, distance, stake)
  race.meet = meet and meet.id or nil
  for _, s in ipairs({from, session}) do
    notify(s, string.format("Street race vs %s: %d m%s. Stay where you are until GO", name_of(s == from and session or from),
                            distance, stake and string.format(", %s each", money(stake)) or ""))
  end
  return {race = true, distance_m = distance, stake = stake}
end

local function decline(session)
  local c = clear_challenge(session)
  if not c then error("not-found: nobody challenged you", 0) end
  refused[c.from .. ">" .. session] = now() + cooldown_ms
  notify(c.from, name_of(session) .. " turned down your street race")
  return {declined = true}
end

local function cancel(session)
  local id = racing[session]
  if id and races[id] then
    lose(races[id], session, "gave-up")
    return {gave_up = true}
  end
  local to = outgoing[session]
  if to and clear_challenge(to) then
    refused[session .. ">" .. to] = now() + cooldown_ms  -- challenge and take back is no way round the cooldown
    notify(to, name_of(session) .. " took back the street race challenge")
    return {cancelled = true}
  end
  error("not-found: no street race or challenge to cancel", 0)
end

local function status(session)
  local id = racing[session]
  if id and races[id] then
    local r = races[id]
    return {state = r.state, opponent = name_of(other(r, session)), distance_m = r.distance}
  end
  if pending[session] then return {state = "challenged", by = name_of(pending[session].from)} end
  if outgoing[session] then return {state = "waiting", opponent = name_of(outgoing[session])} end
  return {state = "none", finishes = #candidates(), taking_challenges = not players[session].off}
end

-- ---- press E ---------------------------------------------------------------------------------------------------------
local function at_car(car, radius)  -- whole metres: a car that creeps does not send a new prompt every time
  return {x = math.floor(car.x + 0.5), y = math.floor(car.y + 0.5), z = math.floor(car.z + 0.5), radius = radius, height = 8, vehicle = "only"}
end
local function show_prompts()
  local t, cars = now(), {}
  for s in pairs(players) do cars[s] = driving(s) end
  for s, p in pairs(players) do
    if not prompts.never(s) then
      local want, me = {}, cars[s]
      local c = pending[s]
      if c and me and cars[c.from] then
        local q = at_car(cars[c.from], 60)
        q.title = name_of(c.from) .. " wants to race"
        q.options = {{id = "accept_" .. (c.stake or 0), label = c.stake and "Race  " .. money(c.stake) or "Race"}, {id = "no", label = "No"}}
        want["street:answer"] = q
      elseif me and not p.off and (me.speed or 0) < 3 and not outgoing[s] and (last_ask[s] or -rate_ms) + rate_ms <= t and
             not busy(s) then
        local mine, best, best_d = nil, nil, nil
        for o, op in pairs(players) do
          local car = o ~= s and not op.off and not busy(o) and not pending[o] and (refused[s .. ">" .. o] or 0) <= t and cars[o]
          local d = car and flat(car, me)
          if d and d <= challenge_radius and (car.speed or 0) < 3 and (not best_d or d < best_d) then
            mine = mine or instance_of(s) or ""
            if (instance_of(o) or "") == mine and not in_activity(o) then best, best_d = o, d end
          end
        end
        if best and not in_activity(s) then
          local q = at_car(cars[best], challenge_radius)
          q.title, q.options, p.rival = name_of(best), {{id = "race", label = "Race"}}, best
          want["street:ask"] = q
        end
      end
      prompts.sync(s, want)
    end
  end
end
prompts = require("prompt").new(function(session, _, option)
  if not players[session] then return end
  local ok, err = pcall(function()
    if option == "race" then challenge(session, nil, nil, players[session].rival)
    elseif option == "no" then decline(session)
    else accept(session, tonumber(option:match("^accept_(%d+)$"))) end
  end)
  if not ok then notify(session, (tostring(err):gsub("^[%a-]+: (%a)", string.upper))) end
  show_prompts()
end)
msix.timer.every(500, show_prompts)

msix.commands.register("streetrace",
  "streetrace <session> [<name>] [<stake>] | accept | no | cancel | off | on | status: challenge the driver next to you to a street race",
  function(args)
    local session, what = args[1], args[2]
    local function amount(v)
      local n = type(v) == "string" and tonumber((v:gsub("^%$", "")))
      return n and math.floor(n) or nil
    end
    if not players[session] then error("invalid: choose a character first", 0) end
    if what == "accept" or what == "yes" then return accept(session, amount(args[3])) end
    if what == "no" or what == "decline" then return decline(session) end
    if what == "cancel" or what == "giveup" then return cancel(session) end
    if what == "status" then return status(session) end
    if what == "meet" then return meet_command(session, args[3], {table.unpack(args, 4)}) end
    if what == "rep" then
      local rep = rep_of(players[session].character_id)
      local t = tier_of(rep)
      local nxt = TIERS[t + 1]
      return {rep = rep, tier = TIERS[t].name, next_tier = nxt and nxt.name or nil, next_at = nxt and nxt.at or nil}
    end
    if what == "off" or what == "on" then
      players[session].off = what == "off"
      if what == "off" then
        local c = clear_challenge(session)
        if c then notify(c.from, name_of(session) .. " is not taking street races") end
      end
      return {taking_challenges = what == "on"}
    end
    if amount(what) then return challenge(session, nil, amount(what)) end
    if args[3] and not amount(args[3]) then error("invalid: streetrace [<name>] [<stake>]", 0) end
    return challenge(session, what, amount(args[3]))
  end)

-- Operators (console only: not a player command): the learned road cells.
msix.commands.register("streetcells", "streetcells list | purge <x> <y> <radius_m> | clear: street race road cells learned on this server",
  function(args)
    local what = args[1] or "list"
    if what == "list" then
      local finishes = 0
      for _, c in pairs(cells) do if c.n >= min_sessions then finishes = finishes + 1 end end
      return {seeds = #seeds, cells = cell_count, finishes = finishes}
    end
    if what == "purge" or what == "clear" then
      local x, y, radius = tonumber(args[2]), tonumber(args[3]), tonumber(args[4])
      if what == "purge" and not (x and y and radius) then error("invalid: streetcells purge <x> <y> <radius_m>", 0) end
      local removed = 0
      for key, c in pairs(cells) do
        if what == "clear" or flat(c, {x = x, y = y}) <= radius then
          cells[key] = nil
          cell_count = cell_count - 1
          removed = removed + 1
          pcall(msix.store.delete, "cell:" .. key)
        end
      end
      msix.log.info("streetcells", what, "removed", removed, "cells")
      return {removed = removed}
    end
    error("invalid: streetcells list | purge <x> <y> <radius_m> | clear", 0)
  end)

msix.log.info("street races:", #seeds, "seed finishes,", cell_count, "learned cells")
