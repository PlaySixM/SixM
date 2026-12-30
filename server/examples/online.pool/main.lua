-- SixM Online pool (8-ball) at the game's own pool tables.
--
-- Two players at one table take turns; everyone near the table sees every shot. The server owns the match: who plays,
-- whose turn it is, the rules (rules.lua), the ball layout between shots, timeouts and the reward. The game simulates
-- the balls:
--   1. the shooter's game sends the shot (online.pool.strike {serial, angle, power, spin, ox, oy}); the server checks
--      it is their turn and relays it in the match snapshot, and every other game near the table plays the same shot
--      on its own table (the engine's _HIT_POOL_CUE_BALL);
--   2. once the balls stop, the shooter's game reports where every ball lies and which went down
--      (online.pool.result {serial, pos, pocketed, first_hit}). The server checks the report (balls that were on the
--      table, positions on the cloth, no two balls in one place, sent in time), applies the rules and sends the new
--      layout: every game puts its balls there, so a replay that came out differently is corrected;
--   3. the opponent's game may report what its own replay did (online.pool.witness): a different outcome is logged
--      (pool_witness_mismatch), never acted on, as the engine's determinism is not measured yet.
-- A report the server cannot use voids the shot: the balls go back where they were and the turn passes. After
-- max_invalid_reports the player loses the match.
--
-- Lobby: the first player at a table waits for a second (a different account: no solo games). Players join with
-- F8 > Online > Pool (the game finds the table: online.pool.join with its position and model), with "/pool join" in
-- the chat at a table the server knows, or from a page (online.pool.join). Only this resource seats players: the
-- activity type refuses activity-join (direct_join = false), so a copied instance id cannot take a seat.
-- Found tables (config discovery): the player's game reports a pool table model where the player stands. The game data
-- has the models but not the positions (map data), so a report is only a claim: the table is "unconfirmed" until
-- `confirmations` different accounts' games report it at the same place. An unconfirmed table can be played at, is not
-- on anyone's map and expires after unconfirmed_ttl_h (the store keeps it with that TTL). Each account may report
-- max_found_per_account new tables a day, at most max_unconfirmed wait at once, and the log names who reported and
-- who confirmed each one. A confirmed table is kept (store "table:<id>") and shown on the map (online.blips layer
-- "pool"); operators list, confirm or remove tables with the console command pool-table.
-- A dropped connection keeps the seat (keep_seat_on_suspend): the resumed session takes the player's place.
--
-- Reward: every match is an online.activities
-- instance (type "pool"), and the activity framework's ledger pays each player's share once (request_key
-- "activity:<instance>:<character>", pending record first, settled again after a restart). This resource decides the
-- shares once per match: the winner win_cash and win_rp, the loser lose_cash and lose_rp only when the 8-ball decided
-- it; nothing below min_shots_for_reward shots or min_match_s. Daily caps per account (daily_paid_matches,
-- daily_cash_cap) and per pair of accounts (pair_daily_matches) are kept in the store, so a restart or reconnect does
-- not reset them. Being in a match is being in an activity: a player in a race or mission cannot start one, and
-- leaving the activity (F8 > Online > Leave Race) concedes.
-- Missions: a co-op mission's custom stage with handler "online.pool" is played as an ordinary game between the run's
-- participants; the mission pays, and online.pool.ended {run_id, stage, decided} ends the stage (online.missions).
--
-- UI events (to players and to everyone within spectator_radius_m): online.pool.match (the whole match as the game
-- should show it: see snapshot()), online.pool.near (the table a player stands near, for the game's prompt, and an
-- auto-start countdown), online.blips (layer "pool"), online.notify.
-- UI methods: online.pool.get, online.pool.join, online.pool.leave, online.pool.decline, online.pool.strike,
-- online.pool.result, online.pool.witness. Player command: pool [status | join | leave | no | tables | survey ...]
-- (survey: surveyors only).
-- The nearest table's door goes to each player as online.pool_door ("pool hall doors" below).

local rules = require("rules")

local cfg = msix.config
local function int(v, d) return math.tointeger(v) or d end
local function seconds(v, d) return math.max(1, int(v, d)) * 1000 end
local win_cash = math.max(0, int(cfg.win_cash, 250))
local lose_cash = math.max(0, int(cfg.lose_cash, 50))
local min_shots = math.max(0, int(cfg.min_shots_for_reward, 6))
local min_match_ms = math.max(0, int(cfg.min_match_s, 60)) * 1000
local daily_matches = math.max(0, int(cfg.daily_paid_matches, 10))
local daily_cash = math.max(0, int(cfg.daily_cash_cap, 2500))
local pair_matches = math.max(0, int(cfg.pair_daily_matches, 3))
local aim_ms = seconds(cfg.aim_time_s, 60)
local roll_ms = seconds(cfg.roll_timeout_s, 25)
local min_roll_ms = math.max(0, int(cfg.min_roll_ms, 400))
local lobby_ms = seconds(cfg.lobby_timeout_s, 300)
local ended_ms = seconds(cfg.ended_show_s, 10)
local walk_away_ms = seconds(cfg.walk_away_s, 15)
local max_idle_turns = math.max(1, int(cfg.max_idle_turns, 3))
local max_invalid = math.max(1, int(cfg.max_invalid_reports, 3))
local join_radius = tonumber(cfg.join_radius_m) or 4.0
local leave_radius = tonumber(cfg.leave_radius_m) or 15.0
local watch_radius = tonumber(cfg.spectator_radius_m) or 25.0
local first_contact = cfg.first_contact_rule ~= false
local discovery = cfg.discovery ~= false
local max_tables = math.max(1, int(cfg.max_tables, 40))
local confirmations = math.max(1, int(cfg.confirmations, 2))
local found_ttl_s = math.max(60, math.floor((tonumber(cfg.unconfirmed_ttl_h) or 24) * 3600))
local found_per_day = math.max(0, int(cfg.max_found_per_account, 3))
local max_unconfirmed = math.max(1, int(cfg.max_unconfirmed, 20))
local max_power = tonumber(cfg.max_power) or 1.0
local radius = tonumber(cfg.ball_radius) or 0.028575
local head_x = tonumber(cfg.head_spot_x) or -0.5
local foot_x = tonumber(cfg.foot_spot_x) or 0.5
local layout_tolerance = tonumber(cfg.layout_tolerance_m) or 0.06
local overlap = tonumber(cfg.overlap_tolerance_m) or 0.012
-- The table prompt and auto-start ("the table prompt and auto-start" below).
local auto_on = cfg.auto_start ~= false
local auto_radius = math.max(1, tonumber(cfg.auto_start_radius_m) or 15.0)
local auto_count_ms = math.max(0, int(cfg.auto_start_countdown_s, 10)) * 1000
local auto_cool_ms = math.max(0, int(cfg.auto_start_cooldown_s, 60)) * 1000
local auto_speed = tonumber(cfg.auto_start_max_speed_mps) or 2.5
local near_radius = math.max(auto_on and auto_radius or 0, join_radius + 4)
local DAY_TTL = 2 * 86400

local function now() return msix.time.now_ms() end
local function finite(v, lo, hi) return type(v) == "number" and v == v and v >= lo and v <= hi end

-- ---- table models (the game's own, from its pool script) ----------------------
local models = {}  -- model id -> {id, key, half_length, half_width}
for _, m in ipairs(cfg.models or {}) do
  if type(m.id) == "string" and type(m.key) == "string" and m.key:match("^%x+$") and #m.key == 16 then
    models[m.id] = {id = m.id, key = m.key:upper(), half_length = tonumber(m.half_length) or 1.0,
                    half_width = tonumber(m.half_width) or 0.5}
  else
    msix.log.warn("online.pool: a [[models]] entry needs id and a 16 hex digit key")
  end
end

local function shape(model)
  local m = models[model] or {half_length = 1.0, half_width = 0.5}
  return {half_length = m.half_length, half_width = m.half_width, radius = radius, tolerance = layout_tolerance,
          overlap = overlap}
end

-- ---- tables ---------------------------------------------------------------------------------------------------------
-- table id -> {id, name, x, y, z, heading, model, slot, source ("config" | "found"); found tables also: confirmed,
-- found_by (account), found_character, confirmers (accounts), expires_at (os.time, unconfirmed only)}
local tables = {}
local expires_ms = {}  -- unconfirmed table id -> msix.time.now_ms() when it goes

local confirm  -- forward: a found table reported again
local function unconfirmed(t) return t.source == "found" and not t.confirmed end
local function counts()
  local listed, waiting = 0, 0
  for _, t in pairs(tables) do if unconfirmed(t) then waiting = waiting + 1 else listed = listed + 1 end end
  return listed, waiting
end

local function save_table(t)
  if unconfirmed(t) then
    local left = math.max(1, (t.expires_at or 0) - os.time())
    msix.store.set("table:" .. t.id, t, {ttl_s = left})
  else
    msix.store.set("table:" .. t.id, t)
  end
end

local function add_table(t, persist)
  tables[t.id] = t
  if unconfirmed(t) then
    expires_ms[t.id] = msix.time.now_ms() + math.max(0, (t.expires_at or 0) - os.time()) * 1000
  else
    expires_ms[t.id] = nil
  end
  if persist then save_table(t) end
end

local slot_model = {}  -- the game's slot number -> its table model (config slots, from the game's pool script)
for _, s in ipairs(cfg.slots or {}) do
  if math.tointeger(s.slot) then slot_model[math.tointeger(s.slot)] = s.table end
end
local config_doors = {}  -- the [[tables]] entries, for their doors (below)
for _, t in ipairs(cfg.tables or {}) do
  local slot = math.tointeger(t.slot)
  if slot and slot_model[slot] and slot_model[slot] ~= t.model then
    msix.log.warn("online.pool: table", t.id, "is", t.model, "but the game's slot", slot, "has", slot_model[slot])
  end
  if type(t.id) == "string" and models[t.model] and finite(t.x, -1e5, 1e5) and finite(t.y, -1e5, 1e5) and finite(t.z, -1e4, 1e4) then
    add_table({id = t.id, name = tostring(t.name or "Pool table"):sub(1, 48), x = t.x, y = t.y, z = t.z,
               heading = tonumber(t.heading) or 0, model = t.model, slot = int(t.slot, -1), source = "config"}, false)
    config_doors[#config_doors + 1] = t
  else
    msix.log.warn("online.pool: a [[tables]] entry needs id, a known model and x, y, z")
  end
end
do  -- tables players' games found earlier
  local cursor
  repeat
    local page = msix.store.keys({prefix = "table:", cursor = cursor, limit = 100})
    for _, key in ipairs(page.keys) do
      local t = msix.store.get(key)
      if type(t) == "table" and type(t.id) == "string" and models[t.model] and not tables[t.id] then
        if t.source == "found" and t.confirmed == nil then
          -- Kept before confirmations existed: a claim like any other until a second account confirms it.
          t.confirmed, t.confirmers, t.expires_at = false, {}, os.time() + found_ttl_s
          add_table(t, true)
        else
          add_table(t, false)
        end
      end
    end
    cursor = page.next_cursor
  until not cursor
end

local function table_point(t)
  return {id = t.id, x = t.x, y = t.y, z = t.z, heading = t.heading, model = t.model, key = models[t.model].key}
end

-- ---- players ----------------------------------------------------------------------------------------------------------
local people = {}    -- session -> {session, character_id, account_id, name}
local matches = {}   -- match id -> match
local busy_at = {}   -- table id .. "|" .. scope -> match id
local member = {}    -- session -> match id (players only)
local watching = {}  -- session -> match id (spectators)
local serial = 0
local boot = string.format("%x%04x", os.time(), math.random(0, 0xffff))

local function notify(session, text)
  if session then pcall(msix.ui.send, {session = session, name = "online.notify", data = {text = text:sub(1, 120)}}) end
end

local function person(session)
  local p = people[session]
  if not p then error("no-character: choose a character first", 0) end
  return p
end

local function scope_of(p)
  local ok, r = pcall(msix.instances.of, {character_id = p.character_id})
  return ok and r and r.instance or nil
end

local function pose(session)
  local ok, p = pcall(msix.world.player_pose, {session = session})
  return ok and p or nil
end

local function distance(p, t)
  local dx, dy = p.x - t.x, p.y - t.y
  return math.sqrt(dx * dx + dy * dy), math.abs((p.z or t.z) - t.z)
end

local function nearest_table(session, within)
  local p = pose(session)
  if not p then return nil end
  local best, best_d
  for _, t in pairs(tables) do
    local d, dz = distance(p, t)
    if d <= within and dz <= 3 and (not best_d or d < best_d) then best, best_d = t, d end
  end
  return best, p
end

-- ---- pool hall doors -------------------------------------------------------------------------------------------------
-- Most of the game's tables stand in rooms players cannot walk into: rooms of the ordinary map dressed to be seen (no
-- door entity, a sealed room), or floors only a scripted lift reaches (2026-12-16).
-- The game's own door system cannot be relied on to open them (its door natives are mostly unconfirmed, and a street
-- door would still not reach an upper floor). So a table may have a door of its own, like an apartment's: an entrance
-- outside on the street and an inside point beside the table ([[tables]] entrance and inside). Every player within
-- door_radius_m of either point gets that table's door (online.pool_door); their game shows "Pool hall: go in" at
-- the entrance and "Leave pool hall" at the inside point and moves them through with the apartment door's fade and
-- safe load (adapters/larp/home_door.hpp; interior = true when the inside point is in an interior the game must load).
-- The game moves the player and the server takes the new position like any teleport (shared/relocation.hpp), so
-- everyone else sees them inside. A player near the table (online.pool.near) who cannot reach it, out of the table
-- prompt's range and not come in through the door (2026-12-16, ds_4: beside it behind the hall's glass, in the
-- building next door), gets "E  Enter Pool hall" where they stand: the same move to the inside point. The street
-- entrance has its own blip (send_blips) and the game labels its marker "Pool hall entrance".
-- Doors from the map data are candidates (door_surveyed = false): offered only with unsurveyed_doors. Surveyors (config
-- surveyors) record real points where they stand with "/pool survey <table> entrance|inside" (kept in the store,
-- "door:<table>", over config.toml) and try a door with "/pool survey <table> go"; operators use the console
-- "pool-table door <table> entrance|inside|clear <session>". Each line logged is the config.toml line to keep.
local doors_on = cfg.doors ~= false
local door_radius = tonumber(cfg.door_radius_m) or 60
local unsurveyed_doors = cfg.unsurveyed_doors ~= false
local door_label = tostring(cfg.door_label or "Pool hall"):sub(1, 40)
local surveyors = {}
for _, v in ipairs(type(cfg.surveyors) == "table" and cfg.surveyors or {}) do surveyors[tostring(v)] = true end

local function door_point(v)
  if type(v) ~= "table" or not (finite(v.x, -1e5, 1e5) and finite(v.y, -1e5, 1e5) and finite(v.z, -1e4, 1e4)) then return nil end
  return {x = v.x, y = v.y, z = v.z, heading = finite(v.heading, -720, 720) and v.heading % 360 or 0}
end
-- table id -> {id, entrance?, inside?, interior, interior_hash, label, surveyed, by?}
local doors = {}
for _, t in ipairs(config_doors) do
  local e, i = door_point(t.entrance), door_point(t.inside)
  if e or i then
    doors[t.id] = {id = t.id, entrance = e, inside = i, interior = t.interior == true,
                   interior_hash = type(t.interior_hash) == "string" and t.interior_hash:sub(1, 64) or nil,
                   label = tostring(t.door_label or door_label):sub(1, 40), surveyed = t.door_surveyed == true}
  elseif t.entrance ~= nil or t.inside ~= nil then
    msix.log.warn("online.pool: table", t.id, "has a door point without x, y, z")
  end
end
do  -- points surveyors recorded in game: over config.toml until it has them
  local cursor
  repeat
    local page = msix.store.keys({prefix = "door:", cursor = cursor, limit = 100})
    for _, key in ipairs(page.keys) do
      local rec = msix.store.get(key)
      local id = key:sub(6)
      if type(rec) == "table" and tables[id] then
        local d = doors[id] or {id = id, interior = false, label = door_label, surveyed = false}
        d.entrance = door_point(rec.entrance) or d.entrance
        d.inside = door_point(rec.inside) or d.inside
        -- Surveyed only with both points stood on (0.2.43 audit): one recorded point beside the other from the map data
        -- is still a candidate (a stood-on street door with the map data's inside dropped a player a floor at ds_5).
        d.got = {entrance = door_point(rec.entrance) ~= nil, inside = door_point(rec.inside) ~= nil}
        if d.got.entrance or d.got.inside then d.by = rec.by end
        if d.got.entrance and d.got.inside then d.surveyed = true end
        doors[id] = d
      end
    end
    cursor = page.next_cursor
  until not cursor
end
local function door_usable(d) return d and d.entrance and d.inside and (d.surveyed or unsurveyed_doors) end
local function door_count()
  local n, surveyed = 0, 0
  for _, d in pairs(doors) do
    if door_usable(d) then n = n + 1; if d.surveyed then surveyed = surveyed + 1 end end
  end
  return n, surveyed
end
msix.log.info("online.pool: table prompts within", near_radius, "m;", auto_on and string.format(
  "auto-start within %.0f m after %d s (cooldown %d s)", auto_radius, auto_count_ms // 1000, auto_cool_ms // 1000) or "auto-start off")
do
  local n, surveyed = door_count()
  msix.log.info("online.pool:", n, "pool hall doors offered,", surveyed, "surveyed", doors_on and "" or "(doors = false: none sent)")
end

local door_of = {}  -- session -> {id, key} the door this session's game shows ("" key: none)
local function flat(p, q) return math.sqrt((p.x - q.x) ^ 2 + (p.y - q.y) ^ 2) end
-- How near `p` is to door `d` (its nearer point; nil when further than door_radius_m or another floor).
local function door_reach(d, p)
  local best
  for _, q in ipairs({d.entrance, d.inside}) do
    local f, dz = flat(p, q), math.abs(p.z - q.z)
    if f <= door_radius and dz <= 15 then
      local score = f + dz
      if not best or score < best then best = score end
    end
  end
  return best
end
local function door_key(d)
  local e, i = d.entrance, d.inside
  return string.format("%s|%.2f,%.2f,%.2f,%.1f|%.2f,%.2f,%.2f,%.1f|%s", d.id, e.x, e.y, e.z, e.heading, i.x, i.y, i.z, i.heading,
                       tostring(d.interior))
end
--- Sends `session` the door its game should show (the nearest usable one), when it changed or with a move.
local function send_door(session, d, move)
  local key = d and door_key(d) or ""
  local cur = door_of[session]
  if not move and cur and cur.key == key then return end
  door_of[session] = {id = d and d.id or nil, key = key}
  local data = {}
  if d then
    data = {entrance = d.entrance, inside = d.inside, label = d.label, interior = d.interior, table = d.id}
    if d.interior_hash then data.interior_hash = d.interior_hash end
    if move then data.move = {to = move} end
  end
  pcall(msix.ui.send, {session = session, name = "online.pool_door", data = data})
end
local function nearest_door(p, keep)
  local best, best_score
  for _, d in pairs(doors) do
    if door_usable(d) and tables[d.id] then
      local score = door_reach(d, p)
      if score and (not best_score or score < best_score) then best, best_score = d, score end
    end
  end
  -- The door shown stays while it is in reach and not clearly further than another (two tables in one room).
  local k = keep and doors[keep]
  if k and k ~= best and door_usable(k) then
    local ks = door_reach(k, p)
    if ks and tables[k.id] and (not best_score or ks <= best_score + 2) then return k end
  end
  return best
end
local function refresh_doors()
  if not doors_on then return end
  for session in pairs(people) do
    local p = pose(session)
    if p then
      local cur = door_of[session]
      send_door(session, nearest_door(p, cur and cur.id))
    end
  end
end

-- ---- snapshots ------------------------------------------------------------------------------------------------------
local function round(v) return math.floor(v * 1000 + 0.5) / 1000 end

local function board(m)
  local on, pos = 0, {}
  for b = 0, 15 do
    if m.game.on[b] then on = on | (1 << b) end
    local p = m.layout and m.layout[b]
    pos[#pos + 1] = p and round(p[1]) or 0
    pos[#pos + 1] = p and round(p[2]) or 0
  end
  return on, pos
end

--- What the game near the table shows for `session`: the whole match, so a game that missed an event converges.
local function snapshot(m, session)
  local you = 0
  for i = 1, 2 do if m.players[i] and m.players[i].session == session then you = i end end
  local g = m.game
  local players = {}
  for i = 1, 2 do
    local p = m.players[i]
    local group = g.groups[i]
    players[i] = {name = p and p.name or "", group = group or "",
                  left = group and rules.remaining(g, group) or 7}
  end
  local on, pos = board(m)
  local d = {match = m.id, table = table_point(m.table), state = m.state, phase = m.phase or "", you = you,
             shooter = g.shooter, serial = m.serial, players = players, rack = m.layout == nil, on = on, pos = pos,
             turn_ms = m.phase == "aiming" and math.max(0, m.turn_ends - now()) or 0, text = m.text or "",
             winner = g.winner or 0, reason = g.reason or "", revision = m.revision}
  if m.phase == "rolling" and m.strike then
    local s = m.strike
    d.strike = {serial = s.serial, angle = s.angle, power = s.power, spin = s.spin, ox = s.ox, oy = s.oy}
  end
  return d
end

local function send_none(session, match_id)
  pcall(msix.ui.send, {session = session, name = "online.pool.match",
                       data = {match = match_id or "", state = "none", revision = 0}})
end

local function audience(m)
  local out = {}
  for i = 1, 2 do if m.players[i] then out[#out + 1] = m.players[i].session end end
  for s in pairs(m.spectators) do out[#out + 1] = s end
  return out
end

local function broadcast(m, text)
  if text then m.text = text end
  m.revision = m.revision + 1
  for _, s in ipairs(audience(m)) do
    local ok, err = pcall(msix.ui.send, {session = s, name = "online.pool.match", data = snapshot(m, s)})
    if not ok then msix.log.warn("online.pool.match to", s, "failed:", err) end
  end
end

-- The map: each known table, and each offered pool hall door's street entrance (2026-12-16, ds_4: the table's
-- blip sits over a floor only the hall door reaches, and the door downstairs could not be found). Tables sharing one
-- street door (ds_4, ds_5) share its blip ("door:<first table id>").
local function door_blips()
  local list, seen = {}, {}
  if not doors_on then return list end
  local ids = {}
  for id in pairs(doors) do ids[#ids + 1] = id end
  table.sort(ids)
  for _, id in ipairs(ids) do
    local d, t = doors[id], tables[id]
    if door_usable(d) and t and not unconfirmed(t) then
      local e = d.entrance
      local key = string.format("%.0f,%.0f,%.0f", e.x, e.y, e.z)
      if not seen[key] then
        seen[key] = true
        list[#list + 1] = {id = "door:" .. id, kind = "pool", x = e.x, y = e.y, z = e.z}
      end
    end
  end
  return list
end
local function send_blips(session)
  local list = {}
  for _, t in pairs(tables) do
    -- A table behind a door no one can use (a sealed room or a lift-only floor; test 2026-12-17: the unsurveyed
    -- ds_5 door dropped him a floor and back out) gets no blip: the map shows only tables a player can reach.
    local d = doors_on and doors[t.id] or nil
    local sealed = doors[t.id] ~= nil and not (d and door_usable(d))
    if not unconfirmed(t) and not sealed then list[#list + 1] = {id = t.id, kind = "pool", x = t.x, y = t.y, z = t.z} end
  end
  table.sort(list, function(a, b) return a.id < b.id end)
  while #list > 24 do table.remove(list) end  -- one event; the nearest come from the game's own prompt
  for _, b in ipairs(door_blips()) do list[#list + 1] = b end
  pcall(msix.ui.send, {session = session, name = "online.blips", data = {layer = "pool", blips = list}})
end
local function blips_to_everyone() for s in pairs(people) do send_blips(s) end end

-- ---- rewards (paid by online.activities' ledger) -------------------------------------------------------------------
-- Every match is an online.activities instance of type "pool" with the two players (online.activities config
-- type_resources lists online.pool). The match's reward is each player's share in finish(instance, character,
-- {cash, rp}): the ledger writes a pending record, pays with request_key "activity:<instance>:<character>" and settles
-- it again after a restart, so a match never pays twice. It is the only resource with a currency permission on an
-- official realm (online.progression [official] currency_resources). This resource only decides the shares: the
-- match rules, the daily caps and the pair cap, once per match ("pay:<match>" in the store claims the decision).
local ACT = "online.activities"
local function act(fn, ...) return msix.resources.call(ACT, fn, ...) end
do
  local ok, err = pcall(act, "register_type", {id = "pool", description = "8-ball at a pool table", mode = "pool",
                                               min_players = 2, max_players = 2, lobby_ms = lobby_ms, countdown_s = 0,
                                               direct_join = false, keep_seat_on_suspend = true})
  if not ok and not tostring(err):find("conflict", 1, true) then msix.log.warn("online.pool: activity type not registered:", err) end
end
local win_rp = math.max(0, int(cfg.win_rp, 40))
local lose_rp = math.max(0, int(cfg.lose_rp, 10))

local function day() return os.time() // 86400 end
local function pair_key(a, b)
  return a.account_id < b.account_id and (a.account_id .. "|" .. b.account_id) or (b.account_id .. "|" .. a.account_id)
end

-- Adds to a counter and returns its new value. `memo[name]` keeps that value before it is written: a call the server cuts off
-- anywhere (its time limit) and runs again writes the same value, never adds twice.
local function reserve(memo, name, key, amount)
  memo[name] = memo[name] or (math.tointeger(msix.store.get(key)) or 0) + amount
  msix.store.set(key, memo[name], {ttl_s = DAY_TTL})
  return memo[name]
end
-- How much of `amount` the account may still earn today (and reserves it).
local function allowance(memo, account, amount)
  local d = day()
  local n = reserve(memo, "matches " .. account, "day:" .. d .. ":matches:" .. account, 1)
  if n > daily_matches then return 0, "daily" end
  local total = reserve(memo, "cash " .. account, "day:" .. d .. ":cash:" .. account, amount)
  local before = total - amount
  if before >= daily_cash then return 0, "daily" end
  return math.min(amount, daily_cash - before), nil
end

--- Each player's share of a finished match: {p1 = {cash, rp} | nil, p2 = ...} (no list: a stored list has no holes),
--- decided once per match.
local function shares(m)
  local key = "pay:" .. m.id
  local claimed = msix.store.get(key)
  if claimed then return claimed.shares or {} end
  local g = m.game
  local out = {}
  m.allowed = m.allowed or {}  -- what the daily limits gave each player: used up once, also when this is cut off and runs again
  local decided = g.reason == "eight" or g.reason == "eight_early" or g.reason == "eight_foul"
  local long_enough = g.shots >= min_shots and m.started_at and now() - m.started_at >= min_match_ms
  local a, b = m.players[1], m.players[2]
  local why_not
  if not (a and b) or a.account_id == b.account_id then
    why_not = "no reward: two players are needed"
  elseif not long_enough then
    why_not = "no reward: the match was too short"
  else
    if reserve(m.allowed, "pair", "day:" .. day() .. ":pair:" .. pair_key(a, b), 1) > pair_matches then
      why_not = "no reward: you two have played your paid matches for today"
    else
      for i = 1, 2 do
        local p = m.players[i]
        local won = g.winner == i
        local cash = won and win_cash or (decided and lose_cash or 0)
        if cash > 0 then
          if not m.allowed[i] then
            local fits, cap = allowance(m.allowed, p.account_id, cash)
            m.allowed[i] = fits
            if cap then notify(p.session, "Pool: today's paid matches are used up") end
          end
          local allowed = m.allowed[i]
          out["p" .. i] = {cash = allowed, rp = allowed > 0 and (won and win_rp or lose_rp) or 0}
        end
      end
    end
  end
  msix.store.set(key, {match = m.id, shares = out}, {ttl_s = DAY_TTL})
  if why_not then
    for i = 1, 2 do if m.players[i] then notify(m.players[i].session, why_not) end end
  end
  return out
end

-- Ends the match's activity instance: the winner's share first (position 1), then the loser's; no share ends it
-- without pay for that player. online.activities writes both down at once and pays one a turn (finish_all). The server may cut
-- a call off anywhere (its time limit), so the match stays in `unpaid` until this is through, and tick calls it again.
local unpaid = {}  -- match id -> match
local PAY_TRIES = 20
local function pay(m)
  m.pay_at, m.pay_tries = now() + 1000, (m.pay_tries or 0) + 1
  if not m.activity then unpaid[m.id] = nil; return end
  -- The shares read and write the store: if it fails, the match still ends (cancelled, nothing paid) so neither
  -- player stays "busy" in online.activities.
  local decided, s = pcall(shares, m)
  if not decided then
    msix.log.error("online.pool: shares of", m.id, "not decided:", s)
    for i = 1, 2 do if m.players[i] then notify(m.players[i].session, "Pool: the reward could not be recorded") end end
    local ok, err = pcall(act, "complete", m.activity, "cancelled")
    if not ok then msix.log.warn("online.pool: activity", m.activity, "not completed:", err) end
    unpaid[m.id] = nil
    return
  end
  local list = {}
  for _, i in ipairs({m.game.winner, 3 - (m.game.winner or 1)}) do
    local p, share = m.players[i], s["p" .. i]
    if p and share then list[#list + 1] = {character_id = p.character_id, cash = share.cash, rp = share.rp} end
  end
  if #list > 0 then
    local ok, err = pcall(act, "finish_all", m.activity, list)
    if ok then unpaid[m.id] = nil; return end  -- paid from here on, and the activity ends itself
    msix.log.warn("online.pool: reward for", m.id, "refused:", err)
    local never = tostring(err):find("^invalid:") or tostring(err):find("^not%-found:")
    if not never and m.pay_tries < PAY_TRIES then return end  -- tick asks again
  end
  local ok, err = pcall(act, "complete", m.activity, "cancelled")
  if not ok then msix.log.warn("online.pool: activity", m.activity, "not completed:", err) end
  unpaid[m.id] = nil
end
local function pay_again(t)
  for _, m in pairs(unpaid) do if t >= (m.pay_at or 0) then return pay(m) end end
end

-- ---- match lifecycle ----------------------------------------------------------------------------------------------
local cooldown_until = {}  -- character id -> now() before which no auto-start (a match ended, or "not now")
-- Auto-start countdowns ("the table prompt and auto-start" below).
local pending = {}      -- slot -> {slot, table, scope, a = session, b = session, ends}
local pending_of = {}   -- session -> slot
local near_key = {}     -- session -> the last online.pool.near this session's game was sent
local function release(m)
  for i = 1, 2 do
    local p = m.players[i]
    if p and member[p.session] == m.id then member[p.session] = nil end
    if p then cooldown_until[p.character_id] = now() + auto_cool_ms end
  end
  if busy_at[m.slot] == m.id then busy_at[m.slot] = nil end
end

local REASONS = {eight = "potted the 8", eight_early = "the 8 went down early", eight_foul = "the 8 went down on a foul",
                 forfeit = "the other player left", conceded = "the other player conceded",
                 disconnected = "the other player disconnected", walked_away = "the other player walked away",
                 idle = "the other player stopped playing", invalid_reports = "the other player's game sent bad shots"}

local function finish(m)
  if not m.mission then unpaid[m.id] = m end
  m.state, m.phase, m.ended_at = "ended", "", now()
  local g = m.game
  local w = m.players[g.winner]
  m.text = (w and w.name or "Nobody") .. " wins: " .. (REASONS[g.reason] or g.reason)
  release(m)
  broadcast(m)
  local players = {}
  for i = 1, 2 do if m.players[i] then players[#players + 1] = m.players[i].character_id end end
  -- decided: the 8-ball ended it after real play (not a forfeit, not a too-short game). A mission's pool stage passes
  -- on a decided game (online.missions listens: run_id and stage name the custom stage).
  local decided = (g.reason == "eight" or g.reason == "eight_early" or g.reason == "eight_foul") and g.shots >= min_shots
  msix.emit("online.pool.ended", {match = m.id, table = m.table.id, winner = w and w.character_id or "",
                                  reason = g.reason, shots = g.shots, players = players, decided = decided,
                                  run_id = m.mission and m.mission.run_id or "", stage = m.mission and m.mission.stage or 0})
  if m.mission then
    for i = 1, 2 do if m.players[i] then notify(m.players[i].session, "Mission pool game over: the mission pays its reward") end end
    return
  end
  pay(m)
end

local function forfeit(m, index, reason)
  if m.state == "waiting" then
    m.state, m.ended_at = "ended", now()
    m.text = "The table is free again"
    release(m)
    broadcast(m)
    if m.activity then pcall(act, "complete", m.activity, "cancelled") end
    return
  end
  if m.state ~= "playing" then return end
  rules.forfeit(m.game, index, reason)
  finish(m)
end

-- Co-op missions (online.missions, custom stage with handler "online.pool"): a stage starts, its participants play a
-- game at a table; this resource pays nothing for it (the mission does) and online.pool.ended names the run.
local mission_stages = {}  -- run id -> {run_id, stage, characters = set, at}
msix.on("online.mission.stage", function(e, info)
  if info.source ~= "online.missions" or type(e) ~= "table" or e.handler ~= msix.resource.id or type(e.run_id) ~= "string" then return end
  local set = {}
  for _, p in ipairs(e.participants or {}) do if type(p) == "table" and p.character_id then set[p.character_id] = true end end
  mission_stages[e.run_id] = {run_id = e.run_id, stage = e.stage, characters = set, at = now()}
end)
-- The pending mission stage `character` takes part in, if any.
local function mission_for(character)
  for id, st in pairs(mission_stages) do
    if now() - st.at > 3600000 then
      mission_stages[id] = nil
    elseif st.characters[character] then
      return st
    end
  end
end

local function start(m)
  m.state, m.started_at = "playing", now()
  if m.mission then mission_stages[m.mission.run_id] = nil end
  m.game = rules.new_game(math.random(1, 2))
  m.phase, m.turn_ends, m.serial, m.layout = "aiming", now() + aim_ms, 0, nil
  broadcast(m, (m.mission and "Mission game: " or "") .. m.players[m.game.shooter].name .. " breaks")
end

local function new_match(t, scope, p)
  serial = serial + 1
  local id = string.format("pool-%s-%d", boot, serial)
  -- A mission's pool stage: the mission's own activity holds the players and pays. Any other game is an activity of
  -- its own (a player already in a race or mission is refused by online.activities: "busy").
  local st = mission_for(p.character_id)
  local mission = st and {run_id = st.run_id, stage = st.stage, characters = st.characters}
  local activity
  if not mission then
    activity = act("create", "pool", {name = "Pool", key = t.id, max_players = 2, min_players = 2, lobby_ms = lobby_ms,
                                      countdown_s = 0, rewards = {}})
    local ok, err = pcall(act, "join", activity, p.session)
    if not ok then
      pcall(act, "complete", activity, "cancelled")
      error(err, 0)
    end
  end
  local m = {id = id, table = t, scope = scope, slot = t.id .. "|" .. tostring(scope), activity = activity, mission = mission,
             state = "waiting", players = {p}, spectators = {}, game = rules.new_game(1), serial = 0, phase = "",
             revision = 0, created = now(), invalid = {0, 0}, idle = {0, 0}, away = {}, witness = {}, shooters = {}}
  matches[m.id] = m
  busy_at[m.slot] = m.id
  member[p.session] = m.id
  return m
end

-- Another account's game reports the same unconfirmed table: with `confirmations` accounts it is kept and mapped.
confirm = function(t, p)
  for _, a in ipairs(t.confirmers or {}) do if a == p.account_id then return end end
  t.confirmers = t.confirmers or {}
  t.confirmers[#t.confirmers + 1] = p.account_id
  msix.log.info("online.pool: table", t.id, "reported again by account", p.account_id, "(" .. #t.confirmers .. "/" .. confirmations .. ")")
  if #t.confirmers >= confirmations and counts() < max_tables then
    t.confirmed, t.expires_at = true, nil
    msix.log.info("online.pool: table", t.id, "confirmed; reported by", table.concat(t.confirmers, ", "))
    add_table(t, true)
    blips_to_everyone()
  else
    save_table(t)
  end
end

local function describe(session)
  local id = member[session] or watching[session]
  local m = id and matches[id]
  if m then
    return {match = m.id, table = m.table.id, state = m.state, you = snapshot(m, session).you, text = m.text or ""}
  end
  local t = nearest_table(session, join_radius)
  local pd = pending_of[session] and pending[pending_of[session]]
  if pd then
    local other = people[pd.a == session and pd.b or pd.a]
    return {match = "", table = pd.table.id, state = "starting",
            text = string.format("Pool with %s in %d s", other and other.name or "a player", math.max(0, pd.ends - now()) // 1000)}
  end
  return {match = "", table = t and t.id or "", state = "none",
          text = t and "A pool table: join to play" or "No pool table here"}
end

-- `session` takes the free seat of waiting match `m` and the match starts.
local function seat(m, session)
  local p = person(session)
  if m.players[1].account_id == p.account_id then error("already: wait for another player to join", 0) end
  if m.mission and not m.mission.characters[p.character_id] then error("busy: this table is playing a mission game", 0) end
  if m.activity then act("join", m.activity, session) end
  m.players[2] = p
  member[session] = m.id
  if watching[session] and matches[watching[session]] then matches[watching[session]].spectators[session] = nil end
  watching[session], m.spectators[session] = nil, nil
  start(m)
end

local function join(session, params)
  local p = person(session)
  if member[session] then
    local m = matches[member[session]]
    if m and m.state ~= "ended" then error("already: you are at a pool table (leave first)", 0) end
    member[session] = nil
  end
  local t
  params = type(params) == "table" and params or {}
  if params.x ~= nil then
    -- The game found a table here: one the server knows, or (discovery) a new one where the player stands.
    local model = params.model
    if not models[model] then error("invalid: that is not a pool table model", 0) end
    if not (finite(params.x, -1e5, 1e5) and finite(params.y, -1e5, 1e5) and finite(params.z, -1e4, 1e4) and
            finite(params.heading or 0, -720, 720)) then
      error("invalid: table position", 0)
    end
    local at = pose(session)
    if not at then error("not-ready: the server has no position for you yet", 0) end
    local spot = {x = params.x, y = params.y, z = params.z}
    local d, dz = distance(at, spot)
    if d > join_radius or dz > 3 then error("too-far: stand at the table to play", 0) end
    for _, known in pairs(tables) do
      local kd, kdz = distance(spot, known)
      if kd <= 1.5 and kdz <= 1.5 then
        -- Two tables cannot stand in one place: a different model here is not this table.
        if known.model ~= model then error("invalid: the server has a different table here", 0) end
        t = known
        break
      end
    end
    if t and unconfirmed(t) then
      confirm(t, p)
    elseif not t then
      if not discovery then error("not-found: this server has no pool game at this table", 0) end
      local listed, waiting = counts()
      if listed >= max_tables then error("full: this server has no room for another pool table", 0) end
      if waiting >= max_unconfirmed then error("full: too many new pool tables wait for a second player; try a known one", 0) end
      if found_per_day <= 0 or msix.store.incr("found:" .. day() .. ":" .. p.account_id, 1, {ttl_s = DAY_TTL}) > found_per_day then
        error("full: you have reported enough new pool tables today", 0)
      end
      local id = string.format("t%d_%d", math.floor(params.x + 0.5), math.floor(params.y + 0.5))
      while tables[id] do id = id .. "b" end
      t = {id = id, name = "Pool table", x = params.x, y = params.y, z = params.z, heading = params.heading or 0,
           model = model, slot = -1, source = "found", confirmed = confirmations <= 1, found_by = p.account_id,
           found_character = p.character_id, confirmers = {p.account_id}, expires_at = os.time() + found_ttl_s}
      if t.confirmed then t.expires_at = nil end
      add_table(t, true)
      msix.log.info("online.pool: table", id, model, "reported at", params.x, params.y, params.z, "by account", p.account_id,
                    "character", p.character_id, t.confirmed and "(confirmed)" or "(unconfirmed)")
      if t.confirmed then blips_to_everyone() end
    end
  else
    if type(params.table) == "string" and tables[params.table] then
      local at = pose(session)
      local d, dz
      if at then d, dz = distance(at, tables[params.table]) end
      if not d or d > join_radius or dz > 3 then error("too-far: stand at the table to play", 0) end
      t = tables[params.table]
    else
      t = nearest_table(session, join_radius)
    end
    if not t then error("not-found: stand at a pool table (F8 > Online > Pool finds the one you are at)", 0) end
  end
  local scope = scope_of(p)
  if not scope then error("not-ready: you are not in a session", 0) end
  local slot = t.id .. "|" .. tostring(scope)
  local m = busy_at[slot] and matches[busy_at[slot]]
  if m and m.state == "waiting" then
    seat(m, session)
    return snapshot(m, session)
  end
  if m and m.state == "playing" then error("busy: a game is on at this table; stay near it to watch", 0) end
  if watching[session] and matches[watching[session]] then matches[watching[session]].spectators[session] = nil end
  watching[session] = nil
  m = new_match(t, scope, p)
  broadcast(m, p.name .. " is waiting for an opponent")
  notify(session, "Pool: waiting for an opponent at this table")
  return snapshot(m, session)
end

local function leave(session, reason)
  local id = member[session]
  local m = id and matches[id]
  member[session] = nil
  if not m or m.state == "ended" then return false end
  for i = 1, 2 do
    if m.players[i] and m.players[i].session == session then forfeit(m, i, reason); return true end
  end
  return false
end

-- ---- the table prompt and auto-start --------------------------------------------------------------------------------
-- 2026-12-16 (nm2_1, an upper floor): at the table nothing happened. The game's own table lookup
-- (GET_CLOSEST_OBJECT_OF_TYPE, pool_host.inl) is unverified in game and found nothing, so no prompt showed. Now the
-- server tells each player's game which known table they are near (online.pool.near, every player within
-- near_radius of a table): the game shows "E  Pool: play" at that table from the server's position and model, and E
-- joins it (online.pool.join with that table). Empty data: no table near.
-- Auto-start (auto_start): two players within auto_start_radius_m of the same table, in the same session, both free
-- (no match, no other activity, no mission stage waiting, on foot and slower than auto_start_max_speed_mps, not in
-- the auto_start_cooldown_s after a match of theirs ended or they said "not now"), two accounts that can still be paid
-- today (daily_paid_matches, daily_cash_cap, pair_daily_matches: no unpaid auto-matches between people who only stand
-- in a bar): both get a notice and the countdown (online.pool.near auto {in_ms, with}); after
-- auto_start_countdown_s the match starts. A player already waiting at the table keeps their seat and the nearest
-- free player takes the other. Either player says no with F8 > Online > Pool > Not Now or "/pool no"
-- (online.pool.decline), or walks out of the radius; pressing E plays at once.

local function busy_elsewhere(p)
  local ok, iid = pcall(act, "activity_of", p.character_id)
  return ok and type(iid) == "string" and iid ~= ""
end

-- Free to be paired: no live match, no waiting mission stage, not in the cooldown (and, to start one, not driving past).
local function free_for_auto(session, p, at, t_now, moving_ok)
  if not p or not at then return false end
  if not moving_ok and (tonumber(at.speed_mps) or 0) > auto_speed then return false end
  if (cooldown_until[p.character_id] or 0) > t_now then return false end
  local mid = member[session]
  if mid and matches[mid] and matches[mid].state ~= "ended" then return false end
  return mission_for(p.character_id) == nil
end

-- Both accounts and the pair can still be paid today (read only: the shares count when a match pays).
local function paid_left(a, b)
  local ok, left = pcall(function()
    local d = day()
    local function n(key) return math.tointeger(msix.store.get(key)) or 0 end
    for _, p in ipairs({a, b}) do
      if n("day:" .. d .. ":matches:" .. p.account_id) >= daily_matches then return false end
      if n("day:" .. d .. ":cash:" .. p.account_id) >= daily_cash then return false end
    end
    return n("day:" .. d .. ":pair:" .. pair_key(a, b)) < pair_matches
  end)
  return ok and left
end

local function cancel_pending(pd, why)
  pending[pd.slot] = nil
  for _, s in ipairs({pd.a, pd.b}) do
    if pending_of[s] == pd.slot then pending_of[s] = nil end
    if why and why ~= "" and people[s] then notify(s, "Pool: not starting (" .. why .. ")") end
  end
  if why and why ~= "" then msix.log.info("online.pool: auto-start at", pd.table.id, "cancelled:", why) end
end

-- Says no to the pending auto-start (and to any other for auto_start_cooldown_s).
local function decline(session)
  local p = person(session)
  cooldown_until[p.character_id] = now() + auto_cool_ms
  local slot = pending_of[session]
  if slot and pending[slot] then
    cancel_pending(pending[slot], p.name .. " said not now")
    return {declined = true}
  end
  return {declined = false}
end

-- Why a pending auto-start cannot go on (nil: it goes on; "": it ended quietly, e.g. both pressed E).
local function pending_problem(pd, where, t_now)
  local m = busy_at[pd.slot] and matches[busy_at[pd.slot]]
  if m and m.state == "playing" then
    return (member[pd.a] == m.id and member[pd.b] == m.id) and "" or "a game started at this table"
  end
  for _, s in ipairs({pd.a, pd.b}) do
    local p, w = people[s], where[s]
    if not p or not w then return "a player left" end
    local d, dz = distance(w.pose, pd.table)
    if d > auto_radius or dz > 3 then return p.name .. " walked away" end
    if scope_of(p) ~= pd.scope then return p.name .. " left the session" end
    local waiting_here = m and m.state == "waiting" and member[s] == m.id
    if not waiting_here then
      if m and m.state == "waiting" and m.players[1].session ~= pd.a and m.players[1].session ~= pd.b then
        return "someone else is waiting at this table"
      end
      if not free_for_auto(s, p, w.pose, t_now, true) then return p.name .. " is busy" end
    end
  end
  return nil
end

-- The countdown ran out: the match starts (in the waiting match if one of the two waits there).
local function begin_pending(pd)
  cancel_pending(pd, nil)
  local a, b = people[pd.a], people[pd.b]
  local m = busy_at[pd.slot] and matches[busy_at[pd.slot]]
  local waiter = m and m.state == "waiting" and m.players[1].session
  for _, p in ipairs({a, b}) do
    if p.session ~= waiter and busy_elsewhere(p) then
      cooldown_until[p.character_id] = now() + auto_cool_ms
      return cancel_pending(pd, p.name .. " is in another activity")
    end
  end
  local made
  local ok, err = pcall(function()
    if waiter then
      seat(m, waiter == pd.a and pd.b or pd.a)
    else
      made = new_match(pd.table, pd.scope, a)
      seat(made, pd.b)
    end
  end)
  if not ok then
    if made and made.state == "waiting" then  -- undo the half-made match, no cooldown: nobody left anything
      matches[made.id] = nil
      if busy_at[made.slot] == made.id then busy_at[made.slot] = nil end
      if member[pd.a] == made.id then member[pd.a] = nil end
      if made.activity then pcall(act, "complete", made.activity, "cancelled") end
    end
    msix.log.warn("online.pool: auto-start at", pd.table.id, "failed:", err)
    for _, s in ipairs({pd.a, pd.b}) do notify(s, "Pool: the game could not start (" .. tostring(err):gsub("^[%a%-]+: ", "") .. ")") end
    return
  end
  msix.log.info("online.pool: auto-start at", pd.table.id, "between", a.character_id, "and", b.character_id)
end

local function near_data(session, t, scope)
  if not t then return {}, "" end
  local slot = t.id .. "|" .. tostring(scope)
  local m = busy_at[slot] and matches[busy_at[slot]]
  local state, waiting = "free", nil
  if m and m.state == "waiting" then
    if member[session] == m.id then state = "yours" else state, waiting = "waiting", m.players[1].name end
  elseif m and m.state == "playing" then
    state = "playing"
  end
  local d = {table = table_point(t), name = t.name, state = state, waiting = waiting}
  local key = t.id .. "|" .. state .. "|" .. tostring(waiting)
  local pd = pending_of[session] and pending[pending_of[session]]
  if pd then
    local other = people[pd.a == session and pd.b or pd.a]
    d.auto = {in_ms = math.max(0, pd.ends - now()), with = other and other.name or "", table = pd.table.id}
    key = key .. "|" .. pd.slot .. "|" .. pd.ends
  end
  return d, key
end

local function near_tick()
  local t_now = now()
  -- Where everyone is: their pose and the nearest known table within near_radius (that table's prompt).
  local where = {}
  for session, p in pairs(people) do
    local at = pose(session)
    if at then
      local best, bd
      for _, t in pairs(tables) do
        local d, dz = distance(at, t)
        if d <= near_radius and dz <= 3 and (not bd or d < bd) then best, bd = t, d end
      end
      where[session] = {pose = at, table = best, scope = best and scope_of(p) or nil}
    end
  end
  for _, pd in pairs(pending) do
    local why = pending_problem(pd, where, t_now)
    if why then cancel_pending(pd, why)
    elseif t_now >= pd.ends then begin_pending(pd) end
  end
  if auto_on then
    -- Candidates per table and session: free players (or the one waiting there) within auto_radius.
    local groups = {}
    for session, w in pairs(where) do
      local p = people[session]
      if not pending_of[session] and w.scope then
        local mid = member[session]
        local mine = mid and matches[mid]
        local waits = mine and mine.state == "waiting" and not mine.mission
        if waits or free_for_auto(session, p, w.pose, t_now, false) then
          for _, t in pairs(tables) do
            local d, dz = distance(w.pose, t)
            if d <= auto_radius and dz <= 3 and (not waits or mine.table.id == t.id) then
              local slot = t.id .. "|" .. tostring(w.scope)
              local g = groups[slot] or {slot = slot, table = t, scope = w.scope, list = {}}
              groups[slot] = g
              g.list[#g.list + 1] = {session = session, p = p, d = d, waits = waits}
            end
          end
        end
      end
    end
    local order = {}
    for _, g in pairs(groups) do order[#order + 1] = g end
    table.sort(order, function(x, y)
      if #x.list ~= #y.list then return #x.list > #y.list end
      return x.slot < y.slot
    end)
    for _, g in ipairs(order) do
      local m = busy_at[g.slot] and matches[busy_at[g.slot]]
      if not pending[g.slot] and not (m and (m.state == "playing" or m.mission)) then
        table.sort(g.list, function(x, y)
          if x.waits ~= y.waits then return x.waits end
          if x.d ~= y.d then return x.d < y.d end
          return x.session < y.session
        end)
        local list = {}
        for _, c in ipairs(g.list) do if not pending_of[c.session] then list[#list + 1] = c end end
        local a = list[1]
        -- Someone else waits at this table: only they are paired here.
        if a and m and m.state == "waiting" and not (a.waits and member[a.session] == m.id) then a = nil end
        local b
        if a and (a.waits or not busy_elsewhere(a.p)) then
          for i = 2, #list do
            local c = list[i]
            if not c.waits and c.p.account_id ~= a.p.account_id and paid_left(a.p, c.p) and not busy_elsewhere(c.p) then
              b = c
              break
            end
          end
        end
        if a and b then
          local pd = {slot = g.slot, table = g.table, scope = g.scope, a = a.session, b = b.session, ends = t_now + auto_count_ms}
          pending[g.slot], pending_of[a.session], pending_of[b.session] = pd, g.slot, g.slot
          local secs = math.floor(auto_count_ms / 1000 + 0.5)
          for _, pair in ipairs({{a, b}, {b, a}}) do
            notify(pair[1].session, string.format("Pool with %s in %d s. Say no: walk away, /pool no, or F8 > Online > Pool > Not Now",
                                                  pair[2].p.name, secs))
          end
          msix.log.info("online.pool: auto-start at", g.table.id, "in", secs, "s:", a.p.character_id, "and", b.p.character_id)
        end
      end
    end
  end
  -- Every player's game: the table they are near (the prompt) and any countdown, when it changed.
  for session in pairs(people) do
    local w = where[session]
    if w then
      local d, key = near_data(session, w.table, w.scope)
      if near_key[session] ~= key then
        near_key[session] = key
        pcall(msix.ui.send, {session = session, name = "online.pool.near", data = d})
      end
    end
  end
end

local function in_turn(session, serial_)
  local m = matches[member[session] or ""]
  if not m or m.state ~= "playing" then error("not-found: you are not playing pool", 0) end
  local me = m.players[m.game.shooter]
  if me.session ~= session then error("not-your-turn: it is " .. me.name .. "'s shot", 0) end
  if math.type(serial_) ~= "integer" then error("invalid: serial", 0) end
  return m
end

local function strike(session, params)
  local m = in_turn(session, params.serial)
  if m.phase == "rolling" and params.serial == m.serial then return {serial = m.serial, duplicate = true} end
  if m.phase ~= "aiming" then error("not-your-turn: the balls are still rolling", 0) end
  if params.serial ~= m.serial + 1 then error("stale: shot " .. tostring(params.serial) .. " is not the next shot", 0) end
  local angle, power, spin = params.angle, params.power, params.spin or 0
  local ox, oy = params.ox or 0, params.oy or 0
  if not finite(angle, -720, 720) or not finite(power, 0.01, max_power) or not finite(spin, -1, 1) or
     not finite(ox, -1, 1) or not finite(oy, -1, 1) then
    error("invalid: angle, power (0.01 to " .. max_power .. "), spin and offset (-1 to 1)", 0)
  end
  m.serial, m.phase = params.serial, "rolling"
  m.shooters[m.serial] = session
  m.strike = {serial = m.serial, angle = angle % 360, power = power, spin = spin, ox = ox, oy = oy, at = now()}
  m.before = m.layout
  m.idle[m.game.shooter] = 0
  broadcast(m, m.players[m.game.shooter].name .. " shoots")
  return {serial = m.serial}
end

local FOULS = {scratch = "scratch", no_contact = "no ball hit", wrong_ball = "wrong ball first", time = "out of time",
               void = "shot not counted"}

local function after_shot(m, res)
  local p = m.players[res.shooter]
  local parts = {}
  if #res.pocketed > 0 then
    local down = {}
    for _, b in ipairs(res.pocketed) do down[#down + 1] = b == 0 and "cue" or tostring(b) end
    parts[#parts + 1] = p.name .. " potted " .. table.concat(down, ", ")
  end
  if res.foul then parts[#parts + 1] = "foul: " .. FOULS[res.foul] end
  if res.assigned then parts[#parts + 1] = p.name .. " has " .. res.assigned end
  if m.game.winner then
    m.text = table.concat(parts, "; ")
    return finish(m)
  end
  local nxt = m.players[m.game.shooter]
  parts[#parts + 1] = (res.continues and (nxt.name .. " shoots again") or (nxt.name .. "'s turn"))
  m.phase, m.turn_ends, m.strike = "aiming", now() + aim_ms, nil
  broadcast(m, table.concat(parts, "; "))
end

-- The shot cannot be used: the balls go back, the turn passes. Too many and the player loses.
local function void(m, why)
  local p = m.game.shooter
  m.invalid[p] = m.invalid[p] + 1
  msix.log.warn("online.pool: void shot", m.serial, "of", m.players[p].character_id, "in", m.id, ":", why)
  m.layout = m.before
  if m.invalid[p] >= max_invalid then
    m.strike = nil
    return forfeit(m, p, "invalid_reports")
  end
  after_shot(m, rules.lose_turn(m.game, "void"))
end

local function compare_witness(m, serial_)
  local w, done = m.witness[serial_], m.reported and m.reported[serial_]
  if not w or not done then return end
  m.witness[serial_] = nil
  if done ~= "void" and w ~= done then
    msix.log.warn("online.pool: pool_witness_mismatch match", m.id, "shot", serial_, "shooter", done, "opponent", w)
    m.mismatches = (m.mismatches or 0) + 1
  end
end

local function pocket_key(list)
  local c = {}
  for _, b in ipairs(list) do c[#c + 1] = b end
  table.sort(c)
  return table.concat(c, ",")
end

local function result(session, params)
  local mine = matches[member[session] or ""]
  if mine and mine.reported and mine.reported[params.serial] and mine.shooters[params.serial] == session then
    return {serial = params.serial, duplicate = true}  -- the shooter's own report, sent again
  end
  local m = in_turn(session, params.serial)
  if m.phase ~= "rolling" or params.serial ~= m.serial then error("stale: shot " .. tostring(params.serial) .. " is not rolling", 0) end
  if now() - m.strike.at < min_roll_ms then error("too-soon: the balls cannot have stopped yet", 0) end
  local pocketed, first = params.pocketed, params.first_hit
  if type(pocketed) ~= "table" then pocketed = {} end
  if #pocketed > 16 then return void(m, "too many balls") end
  local list = {}
  for _, b in ipairs(pocketed) do list[#list + 1] = math.tointeger(b) or b end
  local shot = {pocketed = list, first_hit = first ~= nil and math.tointeger(first) or nil}
  local bad = rules.check(m.game, shot)
  local positions = {}
  if not bad then
    local pos = params.pos
    if type(pos) ~= "table" or #pos ~= 32 then
      bad = "pos needs 32 numbers"
    else
      local down = {}
      for _, b in ipairs(list) do down[b] = true end
      local after = {}
      for b = 0, 15 do
        after[b] = m.game.on[b] and not down[b]
        if after[b] then positions[b] = {pos[2 * b + 1], pos[2 * b + 2]} end
      end
      if down[0] then after[0], positions[0] = false, nil end  -- put back below
      bad = rules.check_layout(positions, after, shape(m.table.model))
    end
  end
  m.reported = m.reported or {}
  if bad then
    m.reported[params.serial] = "void"
    void(m, bad)
    return {serial = params.serial, void = true}
  end
  m.reported[params.serial] = pocket_key(list)
  compare_witness(m, params.serial)
  local res = rules.apply(m.game, shot, {first_contact = first_contact})
  local sh = shape(m.table.model)
  if res.respot_cue then positions[0] = rules.free_spot(positions, 0, head_x, -1, radius, sh.half_length) end
  if res.respot_eight then positions[8] = rules.free_spot(positions, 8, foot_x, 1, radius, sh.half_length) end
  m.layout = positions
  after_shot(m, res)
  return {serial = params.serial, foul = res.foul or "", continues = res.continues}
end

local function witness(session, params)
  local m = matches[member[session] or ""]
  if not m or m.state ~= "playing" then error("not-found: you are not playing pool", 0) end
  if m.players[m.game.shooter].session == session and m.phase == "rolling" then error("invalid: the shooter reports with result", 0) end
  if math.type(params.serial) ~= "integer" or params.serial < 1 or params.serial > m.serial then error("stale: no such shot", 0) end
  if type(params.pocketed) ~= "table" or #params.pocketed > 16 then error("invalid: pocketed", 0) end
  local list = {}
  for _, b in ipairs(params.pocketed) do
    if math.type(b) ~= "integer" or b < 0 or b > 15 then error("invalid: pocketed", 0) end
    list[#list + 1] = b
  end
  if m.witness[params.serial] or (m.witnessed or 0) >= params.serial then return {serial = params.serial, duplicate = true} end
  m.witnessed = params.serial
  m.witness[params.serial] = pocket_key(list)
  compare_witness(m, params.serial)
  return {serial = params.serial}
end

-- ---- ticks ----------------------------------------------------------------------------------------------------------
local next_watch = 0
-- Unconfirmed tables nobody confirmed in time go (unless a game is on at one: then at its end).
local function expire_tables(t)
  local busy = {}
  for _, m in pairs(matches) do if m.state ~= "ended" then busy[m.table.id] = true end end
  for id, at in pairs(expires_ms) do
    local tb = tables[id]
    if not tb or not unconfirmed(tb) then
      expires_ms[id] = nil
    elseif t >= at and not busy[id] then
      tables[id], expires_ms[id] = nil, nil
      pcall(msix.store.delete, "table:" .. id)
      msix.log.info("online.pool: unconfirmed table", id, "reported by account", tostring(tb.found_by), "expired")
    end
  end
end

local function tick()
  local t = now()
  local watch = t >= next_watch
  if watch then
    next_watch = t + 1000
    expire_tables(t)
  end
  for id, m in pairs(matches) do
    if m.state == "waiting" and t - m.created > lobby_ms then
      notify(m.players[1].session, "Pool: nobody joined; the table is free again")
      forfeit(m, 1, "timeout")
    elseif m.state == "playing" and m.phase == "aiming" and t > m.turn_ends then
      local p = m.game.shooter
      m.idle[p] = m.idle[p] + 1
      if m.idle[p] >= max_idle_turns then forfeit(m, p, "idle")
      else after_shot(m, rules.lose_turn(m.game, "time")) end
    elseif m.state == "playing" and m.phase == "rolling" and t - m.strike.at > roll_ms then
      m.reported = m.reported or {}
      m.reported[m.serial] = "void"
      void(m, "no report in time")
    end
    if watch and (m.state == "playing" or m.state == "waiting") then
      for i = 1, 2 do  -- a player who walks away loses
        local p = m.players[i]
        local at = p and pose(p.session)
        if p and at then
          local d = distance(at, m.table)
          if d > leave_radius then
            m.away[i] = m.away[i] or t
            if t - m.away[i] > walk_away_ms then forfeit(m, i, "walked_away") end
          else
            m.away[i] = nil
          end
        end
      end
    end
    if watch and m.state ~= "ended" then  -- spectators: everyone near the table in the same session
      for s, who in pairs(people) do
        if member[s] ~= m.id then
          local at = pose(s)
          local near = at and distance(at, m.table) <= watch_radius and scope_of(who) == m.scope
          if near and not m.spectators[s] and not member[s] and (not watching[s] or watching[s] == m.id) then
            m.spectators[s], watching[s] = true, m.id
            pcall(msix.ui.send, {session = s, name = "online.pool.match", data = snapshot(m, s)})
          elseif not near and m.spectators[s] then
            m.spectators[s], watching[s] = nil, nil
            send_none(s, m.id)
          end
        end
      end
    end
    if m.state == "ended" and t - m.ended_at > ended_ms then
      for _, s in ipairs(audience(m)) do
        send_none(s, m.id)
        if watching[s] == m.id then watching[s] = nil end
      end
      matches[id] = nil
    end
  end
end
msix.timer.every(250, tick)
msix.timer.every(250, function() pay_again(now()) end)
msix.timer.every(500, refresh_doors)
msix.timer.every(500, near_tick)

-- ---- players --------------------------------------------------------------------------------------------------------
msix.on("session.character_activated", function(e)
  local name, account = e.character_id, e.account_id
  local ok, info = pcall(msix.session.get, {session = e.session})
  if ok and type(info) == "table" then
    name = info.display_name or name
    account = info.account_id or account
  end
  local p = {session = e.session, character_id = e.character_id, account_id = account or e.session,
             name = tostring(name):sub(1, 32)}
  -- A resumed connection (a new session id, the same character) takes back its seat: the match's player is this
  -- player again, so shots, reports and the payout follow the new session.
  local resumed
  for _, m in pairs(matches) do
    for i = 1, 2 do
      local q = m.players[i]
      if m.state ~= "ended" and q and q.character_id == e.character_id and q.session ~= e.session then
        local old = q.session
        if member[old] == m.id then member[old] = nil end
        people[old] = nil
        q.session = e.session
        member[e.session], m.away[i] = m.id, nil
        p, resumed = q, m
        msix.log.info("online.pool:", e.character_id, "resumed in", m.id, "as", e.session)
      end
    end
  end
  people[e.session] = p
  near_key[e.session] = nil
  send_blips(e.session)
  if resumed then broadcast(resumed) end
end)
local function unwatch(s)
  local w = watching[s] and matches[watching[s]]
  if w then w.spectators[s] = nil end
  watching[s] = nil
end
local function gone(e)
  local s = e.session
  if not s then
    for sess, p in pairs(people) do if p.character_id == e.character_id then s = sess end end
  end
  if not s then return end
  local ok, err = pcall(leave, s, "disconnected")
  if not ok then msix.log.error("online.pool: leaving", s, "failed:", err) end
  unwatch(s)
  people[s] = nil
  door_of[s] = nil
  near_key[s] = nil
end
msix.on("session.character_deactivated", gone)
-- Leaving the match's activity (F8 > Online > Leave Race, another session) concedes the match.
msix.on("online.activity.left", function(e, info)
  if info.source ~= ACT or type(e) ~= "table" or e.reason == "disconnected" then return end
  for _, m in pairs(matches) do
    if m.activity and m.activity == e.instance_id and m.state ~= "ended" and member[e.session] == m.id then
      leave(e.session, "conceded")
    end
  end
end)
msix.on("session.closed", gone)
-- A lost connection within the reconnect grace keeps the player's place (online.activities keeps the seat too:
-- keep_seat_on_suspend): the turn clock still runs (max_idle_turns), and the resumed session takes the seat back.
msix.on("session.suspended", function(e) if e.session then unwatch(e.session) end end)

-- A command serves a typed command and a page's request (msix.ui.register_method): a page's failure is a page error
-- with the reason, as online.creator does. strike, result and witness come from the game only (a page request).
local function serve(fn, page_only)
  return function(args)
    local serving, call = pcall(msix.ui.call)
    if page_only and not serving then error("invalid: this request comes from the game", 0) end
    local params = serving and type(call) == "table" and type(call.params) == "table" and call.params or {}
    local ok, r = pcall(fn, args, params)
    if ok then return r end
    if not serving then error(r, 0) end
    local msg = tostring(r)
    local code = msg:match("^([a-z][a-z%-]*):") or "failed"
    return msix.ui.error((code:gsub("%-", "_")), msg)
  end
end

local function list_tables(session)
  local at = pose(session)
  local out = {}
  for _, t in pairs(tables) do
    local row = table_point(t)
    row.name = t.name
    row.distance = at and math.floor(distance(at, t) + 0.5) or -1
    local m = busy_at[t.id .. "|" .. tostring(people[session] and scope_of(people[session]))]
    row.state = m and matches[m] and matches[m].state or "free"
    row.confirmed = not unconfirmed(t)
    row.door = door_usable(doors[t.id]) and true or false
    out[#out + 1] = row
  end
  table.sort(out, function(a, b) return a.distance < b.distance end)
  while #out > 10 do table.remove(out) end
  return out
end

-- ---- surveying the doors (in game) --------------------------------------------------------------------------------
local function toml_point(p)
  return string.format("{x = %.2f, y = %.2f, z = %.2f, heading = %.1f}", p.x, p.y, p.z, (tonumber(p.heading) or 0) % 360)
end
local function is_surveyor(session)
  local ok, info = pcall(msix.session.get, {session = session})
  return ok and type(info) == "table" and (surveyors[tostring(info.account_id)] or surveyors[tostring(info.display_name)] or
         surveyors[tostring(info.identity)]) and true or false
end
local function door_from_config(id)
  for _, t in ipairs(config_doors) do
    if t.id == id then
      local e, i = door_point(t.entrance), door_point(t.inside)
      if e or i then
        return {id = id, entrance = e, inside = i, interior = t.interior == true,
                interior_hash = type(t.interior_hash) == "string" and t.interior_hash:sub(1, 64) or nil,
                label = tostring(t.door_label or door_label):sub(1, 40), surveyed = t.door_surveyed == true}
      end
    end
  end
  return nil
end
local function door_changed(id)
  for s, cur in pairs(door_of) do if cur.id == id then door_of[s] = {id = id, key = "changed"} end end
  refresh_doors()
  blips_to_everyone()  -- the entrance's blip follows the door
end
--- Records where `session` stands as table `id`'s entrance or inside point (what = "entrance" | "inside"), or forgets
--- the recorded points (what = "clear": config.toml's again). Returns the config.toml line.
local function record_door(id, what, session, by)
  if not tables[id or ""] then error("not-found: no pool table " .. tostring(id) .. " (pool tables lists the nearest)", 0) end
  if what == "clear" then
    pcall(msix.store.delete, "door:" .. id)
    doors[id] = door_from_config(id)
    msix.log.info("online.pool survey", by, id, "door points recorded in game cleared")
    door_changed(id)
    return id .. ": recorded door points cleared (config.toml's are used)"
  end
  if what ~= "entrance" and what ~= "inside" then error("invalid: survey <table> entrance | inside | clear | go", 0) end
  local p = pose(session)
  if not p then error("not-ready: the server has no position for you yet", 0) end
  local at = {x = p.x, y = p.y, z = p.z, heading = (tonumber(p.heading) or 0) % 360}
  local t = tables[id]
  if what == "inside" and (flat(at, t) > join_radius or math.abs(at.z - t.z) > 3) then
    error(string.format("too-far: the inside point must be where Play Here works (within %.0f m of the table; you are %.1f m away)",
                        join_radius, flat(at, t)), 0)
  end
  local d = doors[id] or {id = id, interior = false, label = door_label, surveyed = false}
  doors[id] = d
  d[what], d.by = at, by
  d.got = d.got or {}
  d.got[what] = true
  if d.got.entrance and d.got.inside then d.surveyed = true end
  local rec = msix.store.get("door:" .. id)
  rec = type(rec) == "table" and rec or {}
  rec[what], rec.by, rec.at = at, by, os.time()
  msix.store.set("door:" .. id, rec)
  local line = string.format('[[tables]] id = "%s": %s = %s  # and door_surveyed = true', id, what, toml_point(at))
  msix.log.info("online.pool survey", by, line)
  door_changed(id)
  return line .. (door_usable(d) and "" or "  (the door needs both points)")
end
local function door_text(d)
  if not d then return "no door" end
  local got = d.got or {}
  local state = d.surveyed and "surveyed" or (got.entrance and "entrance surveyed, inside from map data") or
                (got.inside and "inside surveyed, entrance from map data") or "candidate from map data"
  local parts = {state .. (d.interior and ", inside an interior" or "")}
  parts[#parts + 1] = "entrance " .. (d.entrance and toml_point(d.entrance) or "none")
  parts[#parts + 1] = "inside " .. (d.inside and toml_point(d.inside) or "none")
  if not door_usable(d) then parts[#parts + 1] = d.entrance and d.inside and "NOT OFFERED (unsurveyed_doors = false)" or "NOT OFFERED (needs both points)" end
  return table.concat(parts, "; ")
end
--- /pool survey: where you stand against the nearest table and its door.
local function survey_status(session)
  local p = pose(session)
  if not p then error("not-ready: the server has no position for you yet", 0) end
  local best, bd
  for _, t in pairs(tables) do
    local d = flat(p, t) + math.abs(p.z - t.z)
    if not bd or d < bd then best, bd = t, d end
  end
  local parts = {string.format("at %.2f, %.2f, %.2f heading %.0f", p.x, p.y, p.z, (tonumber(p.heading) or 0) % 360)}
  if best then
    parts[#parts + 1] = string.format("nearest table %s: %.1f m, height %+.2f m%s", best.id, flat(p, best), p.z - best.z,
                                      (flat(p, best) <= join_radius and math.abs(p.z - best.z) <= 3) and " (Play Here works here)" or "")
    local d = doors[best.id]
    parts[#parts + 1] = "its door: " .. door_text(d)
    if d and d.entrance then parts[#parts + 1] = string.format("you are %.1f m from its entrance", flat(p, d.entrance)) end
    if d and d.inside then parts[#parts + 1] = string.format("%.1f m from its inside point", flat(p, d.inside)) end
  end
  local cur = door_of[session]
  parts[#parts + 1] = "your game shows " .. (cur and cur.id and ("the door of " .. cur.id) or "no pool door")
  local line = table.concat(parts, "; ")
  msix.log.info("online.pool survey", session, line)
  return line
end
local function survey(session, id, what)
  if not is_surveyor(session) then error("not-permitted: only the server's surveyors survey pool doors (online.pool surveyors)", 0) end
  if not id or id == "" then return survey_status(session) end
  if what == "go" then
    local d = doors[id]
    if not (d and d.entrance and d.inside) then error("not-found: " .. tostring(id) .. " has no door with both points yet", 0) end
    send_door(session, d, "inside")
    msix.log.info("online.pool survey", session, "go", id, door_text(d))
    return "Going in to " .. id .. " (from within 25 m of its entrance). ViceHook.log: 'SixM pool door:'. " .. door_text(d)
  end
  local p = people[session]
  return record_door(id, what, session, p and p.account_id or session)
end

msix.commands.register("pool", "pool <session> [status | join | leave | no | tables | survey [table entrance|inside|clear|go]]: 8-ball at the pool table you stand at (no: not now, no auto-start for a minute)",
  serve(function(args)
    local session, what = args[1], args[2] or "status"
    person(session)
    if what == "survey" then return survey(session, args[3], args[4]) end
    if what == "join" then return join(session, {table = args[3]}) end
    if what == "leave" or what == "concede" then
      if not leave(session, what == "concede" and "conceded" or "forfeit") then error("not-found: you are not at a pool table", 0) end
      return {left = true}
    end
    if what == "tables" then return {tables = list_tables(session)} end
    if what == "no" or what == "decline" then return decline(session) end
    if what == "status" then return describe(session) end
    error("invalid: pool status | join | leave | no | tables | survey", 0)
  end))
msix.commands.register("pool-get", "UI method online.pool.get", serve(function(args)
  local session = args[1]
  person(session)
  local id = member[session] or watching[session]
  if id and matches[id] then pcall(msix.ui.send, {session = session, name = "online.pool.match", data = snapshot(matches[id], session)}) end
  local d = describe(session)
  d.tables = list_tables(session)
  return d
end, true))
msix.commands.register("pool-join", "UI method online.pool.join", serve(function(args, params) return join(args[1], params) end, true))
msix.commands.register("pool-leave", "UI method online.pool.leave", serve(function(args)
  person(args[1])
  if not leave(args[1], "conceded") then error("not-found: you are not at a pool table", 0) end
  return {left = true}
end, true))
msix.commands.register("pool-decline", "UI method online.pool.decline", serve(function(args) return decline(args[1]) end, true))
msix.commands.register("pool-strike", "UI method online.pool.strike", serve(function(args, params) return strike(args[1], params) end, true))
msix.commands.register("pool-result", "UI method online.pool.result", serve(function(args, params) return result(args[1], params) end, true))
msix.commands.register("pool-witness", "UI method online.pool.witness", serve(function(args, params) return witness(args[1], params) end, true))
msix.ui.register_method({method = "online.pool.get", command = "pool-get"})
msix.ui.register_method({method = "online.pool.join", command = "pool-join"})
msix.ui.register_method({method = "online.pool.leave", command = "pool-leave"})
msix.ui.register_method({method = "online.pool.decline", command = "pool-decline"})
msix.ui.register_method({method = "online.pool.strike", command = "pool-strike"})
msix.ui.register_method({method = "online.pool.result", command = "pool-result"})
msix.ui.register_method({method = "online.pool.witness", command = "pool-witness"})

-- For other resources (read-only): the tables and the matches being played.
msix.exports.define("tables", function()
  local out = {}
  for _, t in pairs(tables) do
    out[#out + 1] = {id = t.id, name = t.name, x = t.x, y = t.y, z = t.z, model = t.model, source = t.source,
                     confirmed = not unconfirmed(t), found_by = t.found_by}
  end
  return out
end)

-- Operators (console; not a player command): the tables, who reported them, and confirming or removing one.
msix.commands.register("pool-table", "pool-table list | confirm <id> | remove <id> | doors | door <id> entrance|inside|clear [session]: pool tables and their doors (operators)", function(args)
  local what, id = args[1] or "list", args[2]
  if what == "doors" then
    local out = {}
    for tid in pairs(tables) do
      if doors[tid] then out[#out + 1] = tid .. ": " .. door_text(doors[tid]) end
    end
    table.sort(out)
    return #out > 0 and table.concat(out, " | ") or "no pool doors"
  end
  if what == "door" then
    local which, session = args[3], args[4]
    if which ~= "clear" and not (session and people[session]) then
      error("invalid: pool-table door <id> entrance|inside <session> (where that player stands) | door <id> clear", 0)
    end
    return record_door(id, which, session, "operator")
  end
  if what == "list" then
    local out = {}
    for _, t in pairs(tables) do
      out[#out + 1] = string.format("%s %s %.1f %.1f %.1f %s%s", t.id, t.model, t.x, t.y, t.z, t.source,
                                    t.source == "found" and ((unconfirmed(t) and " unconfirmed" or " confirmed") ..
                                    " by " .. table.concat(t.confirmers or {tostring(t.found_by)}, ",")) or "")
    end
    table.sort(out)
    return #out > 0 and table.concat(out, "; ") or "no pool tables"
  end
  local t = tables[id or ""]
  if not t then error("not-found: no pool table " .. tostring(id), 0) end
  if what == "remove" then
    if t.source ~= "found" then error("invalid: " .. id .. " is in config.toml: remove it there", 0) end
    tables[id], expires_ms[id] = nil, nil
    msix.store.delete("table:" .. id)
    msix.log.info("online.pool: table", id, "removed by an operator")
    blips_to_everyone()
    return "removed " .. id
  elseif what == "confirm" then
    if not unconfirmed(t) then return id .. " is already confirmed" end
    t.confirmed, t.expires_at = true, nil
    add_table(t, true)
    msix.log.info("online.pool: table", id, "confirmed by an operator")
    blips_to_everyone()
    return "confirmed " .. id
  end
  error("invalid: pool-table list | confirm <id> | remove <id> | doors | door <id> entrance|inside|clear [session]", 0)
end)
msix.exports.define("matches", function()
  local out = {}
  for _, m in pairs(matches) do
    out[#out + 1] = {match = m.id, table = m.table.id, state = m.state, shots = m.game.shots,
                     players = {m.players[1] and m.players[1].character_id or "", m.players[2] and m.players[2].character_id or ""}}
  end
  return out
end)
