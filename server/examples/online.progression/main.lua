-- SixM Online progression: RP, rank and the versioned online profile of each character.
--
-- Active only on a server whose gameplay.toml declares [online] realm = "official". There it
--   * checks the realm's isolation policy (config [official]) at start: a forbidden resource, or a
--     resource other than the listed ones holding a currency permission, stops this resource, and
--     the server refuses to start an official realm without it;
--   * keeps RP in the character attribute "rp" (the server's own, atomic) and the profile in this
--     resource's character data ("profile", schema below), so nothing duplicates the wallet,
--     inventory or vehicles;
--   * sends online.rank.changed to the player after login and after every grant.
-- Elsewhere it grants nothing; online-profile still answers (progression = false).
--
-- Exports (callers limited to config grant_sources):
--   grant(character_id, amount, reason, source, request_key) -> {rp, rank, gained, awarded, duplicate}
--   gained is zero on replay and awarded retains the original grant for journalled keys.
--   record(character_id, {activity, key, started, finished, won, time_ms})
-- Exports (any dependent): profile(character_id), rank_of(rp) -> rank, rank_rp(rank) -> rp, active()
-- Emits:   online.rank_up {character_id, session, rank, previous_rank, rp}
-- Command: online-profile <session>   (also the UI method online.profile)

local cfg = msix.config
local SCHEMA = 1
local realm = msix.online.realm()
local active = realm == "official"
local currency = cfg.currency or "USD"
local max_rank = math.max(1, math.min(cfg.max_rank or 100, 1000))
local max_grant = cfg.max_grant or 20000
local sessions = {}   -- character_id -> session of its active character

-- ---- isolation check (official realm) ----------------------------------------------------
local function check_policy()
  local pol = cfg.official or {}
  local forbidden, currency_ok, currency_perm = {}, {}, {}
  for _, id in ipairs(pol.forbidden_resources or {}) do forbidden[id] = true end
  for _, id in ipairs(pol.currency_resources or {}) do currency_ok[id] = true end
  for _, p in ipairs(pol.currency_permissions or {}) do currency_perm[p] = true end
  if not msix.has_permission("sixm.online.policy") then
    error("official realm: online.progression needs the sixm.online.policy grant to check the realm's resources", 0)
  end
  for _, r in ipairs(msix.online.resources()) do
    if forbidden[r.id] then
      error("official realm refuses resource " .. r.id .. ": it is not allowed on an official server (remove it from resources/)", 0)
    end
    for _, p in ipairs(r.permissions or {}) do
      if currency_perm[p] and not currency_ok[r.id] then
        error("official realm refuses resource " .. r.id .. ": it holds " .. p ..
              ", and only " .. table.concat(pol.currency_resources or {}, ", ") .. " may move currency here", 0)
      end
    end
  end
end
if active then check_policy() end

-- ---- rank curve -----------------------------------------------------------------------
local table_rp = cfg.rank_table or {0}
local linear, quadratic = cfg.linear or 2400, cfg.quadratic or 34
local function rank_rp(rank)
  rank = math.max(1, math.min(rank, max_rank))
  if rank <= #table_rp then return table_rp[rank] end
  local last, n = #table_rp, rank - #table_rp
  return table_rp[last] + linear * n + quadratic * n * n
end
for r = 2, max_rank do
  if rank_rp(r) <= rank_rp(r - 1) then error("config: the rank curve must increase (rank " .. r .. ")", 0) end
end
local function rank_of(rp)
  local rank = 1
  while rank < max_rank and rp >= rank_rp(rank + 1) do rank = rank + 1 end
  return rank
end

-- ---- profile --------------------------------------------------------------------------
local function new_profile()
  return {schema = SCHEMA, realm = realm, created_at = os.time(), last_session_at = 0,
          activities = {}, best_ms = {}, history = {}, grant_keys = {},
          stats = {races_started = 0, races_finished = 0, races_won = 0}}
end

-- Schema 0 is an unversioned record: its known fields are kept. A newer schema is never
-- rewritten by an older resource.
local function migrate(p)
  if p == nil then return new_profile(), true end
  if type(p) ~= "table" then error("invalid stored progression profile", 0) end
  local v = p.schema or 0
  if v > SCHEMA then error("profile schema " .. tostring(v) .. " is newer than this resource understands (" .. SCHEMA .. ")", 0) end
  if v == SCHEMA then return p, false end
  local n = new_profile()
  for k, _ in pairs(n) do if p[k] ~= nil and k ~= "schema" then n[k] = p[k] end end
  return n, true
end

local function load_profile(id)
  local p, changed = migrate(msix.characters.data.get({character_id = id, key = "profile"}))
  return p, changed
end
local function save_profile(id, p) msix.characters.data.set({character_id = id, key = "profile", value = p}) end

local function current_rp(id)
  local a = msix.characters.attributes({character_id = id})
  return math.tointeger(a.rp or 0) or 0
end

local function send(session, name, data)
  if not session then return end
  local ok, err = pcall(msix.ui.send, {session = session, name = name, data = data})
  if not ok then msix.log.warn("ui.send", name, "failed:", err) end
end

local function rank_event(id, rp, gained, reason)
  local rank = rank_of(rp)
  send(sessions[id], "online.rank.changed", {rank = rank, rp = rp, rank_rp = rank_rp(rank),
       next_rank_rp = rank_rp(math.min(rank + 1, max_rank)), gained = gained, reason = reason})
end

local function check_source(source)
  for _, s in ipairs(cfg.grant_sources or {}) do if s == source then return end end
  error("not-permitted: " .. tostring(source) .. " is not a progression source", 0)
end

-- Recover the exact RP transition after interruption between the attribute and profile writes.
local function settle(id, p, known_rp)
  local g = p.pending_grant
  local rp = known_rp or current_rp(id)
  if rp ~= g.after then
    if rp ~= g.before then error("conflict: RP changed outside the pending grant", 0) end
    msix.characters.set_attribute({character_id = id, name = "rp", value = g.after})
  end
  local gained = g.after - g.before
  if g.key then
    table.insert(p.grant_keys, {key = g.key, awarded = gained})
    while #p.grant_keys > 64 do table.remove(p.grant_keys, 1) end
  end
  table.insert(p.history, {at = g.at, amount = gained, reason = g.reason, source = g.source})
  while #p.history > 20 do table.remove(p.history, 1) end
  p.pending_grant = nil
  save_profile(id, p)
  msix.log.info("rp grant", id, gained, "reason:", g.reason, "source:", g.source, "rp", g.after)
  rank_event(id, g.after, gained, g.reason)
  local previous, rank = rank_of(g.before), rank_of(g.after)
  if rank > previous then
    send(sessions[id], "online.notify", {text = "~b~Rank up~s~  rank " .. rank})
    msix.emit("online.rank_up", {character_id = id, session = sessions[id], rank = rank, previous_rank = previous, rp = g.after})
  end
end

-- ---- exports ---------------------------------------------------------------------------
msix.exports.define("grant", function(id, amount, reason, source, request_key)
  if not active then return {rp = 0, rank = 1, gained = 0, inactive = true} end
  check_source(source)
  amount = math.tointeger(amount)
  if type(id) ~= "string" or id == "" then error("invalid: character_id", 0) end
  if not amount or amount < 1 or amount > max_grant then error("invalid: RP grants are 1.." .. max_grant, 0) end
  if type(reason) ~= "string" or #reason < 1 or #reason > 64 then error("invalid: a reason of 1-64 characters", 0) end
  if request_key ~= nil and (type(request_key) ~= "string" or #request_key > 128) then error("invalid: request_key", 0) end
  local p = load_profile(id)
  if p.pending_grant then settle(id, p) end
  if request_key then
    for _, k in ipairs(p.grant_keys) do
      if k == request_key or (type(k) == "table" and k.key == request_key) then
        local rp = current_rp(id)
        return {rp = rp, rank = rank_of(rp), gained = 0, duplicate = true, awarded = type(k) == "table" and k.awarded or 0}
      end
    end
  end
  local before = current_rp(id)
  local gained = math.min(amount, 100000000 - before)
  local rp = before + gained
  p.pending_grant = {before = before, after = rp, key = request_key, at = os.time(), reason = reason, source = source}
  save_profile(id, p)
  settle(id, p, before)
  return {rp = rp, rank = rank_of(rp), gained = gained, awarded = gained, duplicate = false}
end, {allow = cfg.grant_sources or {}})

msix.exports.define("record", function(id, rec)
  if not active then return false end
  if type(rec) ~= "table" or type(rec.activity) ~= "string" then error("invalid: record needs an activity", 0) end
  local p = load_profile(id)
  if rec.request_key then
    if type(rec.request_key) ~= "string" or #rec.request_key > 128 then error("invalid: record request_key", 0) end
    p.record_keys = p.record_keys or {}
    for _, key in ipairs(p.record_keys) do if key == rec.request_key then return true end end
    table.insert(p.record_keys, rec.request_key)
    while #p.record_keys > 64 do table.remove(p.record_keys, 1) end
  end
  local s = p.stats
  local race = rec.activity:sub(1, 5) == "race."
  if rec.started and race then s.races_started = s.races_started + 1 end
  if rec.finished then
    p.activities[rec.activity] = (p.activities[rec.activity] or 0) + 1
    if race then s.races_finished = s.races_finished + 1 end
    if race and rec.won then s.races_won = s.races_won + 1 end
    local t = math.tointeger(rec.time_ms)
    if type(rec.key) == "string" and t and t > 0 and (not p.best_ms[rec.key] or t < p.best_ms[rec.key]) then
      p.best_ms[rec.key] = t
    end
  end
  save_profile(id, p)
  return true
end, {allow = cfg.grant_sources or {}})

msix.exports.define("profile", function(id)
  local p = load_profile(id)
  local rp = current_rp(id)
  return {schema = p.schema, realm = realm, progression = active, rp = rp, rank = rank_of(rp),
          stats = p.stats, activities = p.activities, best_ms = p.best_ms, last_session_at = p.last_session_at}
end)
msix.exports.define("rank_of", function(rp) return rank_of(math.tointeger(rp) or 0) end)
msix.exports.define("rank_rp", function(rank) return rank_rp(math.tointeger(rank) or 1) end)
msix.exports.define("active", function() return active end)

-- ---- sessions --------------------------------------------------------------------------
msix.on("session.character_activated", function(e)
  sessions[e.character_id] = e.session
  if not active then return end
  local p = load_profile(e.character_id)
  if p.pending_grant then settle(e.character_id, p) end
  p.realm = realm
  p.last_session_at = os.time()
  save_profile(e.character_id, p)
  rank_event(e.character_id, current_rp(e.character_id), 0, "login")
  if not e.resumed then send(e.session, "online.notify", {text = "Welcome to ~b~SixM Online~s~"}) end
end)
local function gone(e) if e.character_id and sessions[e.character_id] == e.session then sessions[e.character_id] = nil end end
msix.on("session.character_deactivated", gone)
msix.on("session.suspended", gone)

msix.commands.register("online-profile", "online-profile <session>: your SixM Online rank, RP, cash and stats", function(args)
  local id = msix.resources.call("gameplay.characters", "character_of", args[1])
  if not id then error("no-character: the session has no active character", 0) end
  local cash = 0
  local ok, acc = pcall(msix.economy.balance, {character_id = id, currency = currency, kind = "cash"})
  if ok and acc then cash = (acc.balance or 0) // 100 end
  if not active then return {realm = realm, progression = false, cash = cash} end
  local p = load_profile(id)
  local rp = current_rp(id)
  local rank = rank_of(rp)
  return {realm = realm, progression = true, schema = p.schema, rank = rank, rp = rp, rank_rp = rank_rp(rank),
          next_rank_rp = rank_rp(math.min(rank + 1, max_rank)), cash = cash, stats = p.stats,
          activities = p.activities, best_ms = p.best_ms, last_session_at = p.last_session_at}
end)

msix.log.info("realm", realm == "" and "(none)" or realm, active and "progression on" or "progression off")
