-- SixM Online activity framework.
--
-- Lifecycle of an instance:
--   type registered -> instance "open" (joinable, no timer) -> first join: "lobby" (lobby_ms, or
--   at once when full) -> "countdown" (countdown_s .. 0) -> "active" -> finishes -> "completed"
--   (or "cancelled") -> results and rewards -> participants return to freemode.
-- Everything is decided here, on the server. Players only ask to join or leave; type resources
-- (config type_resources, enforced by the export allow list) report finishes from their own
-- server-side validation.
--
-- Rewards: paid once per (instance, character). Each character's reward ledger (this resource's
-- character data "ledger") is checked before every payout and written after it; cash goes
-- through msix.economy.grant with request_key "activity:<instance>:<character>" and RP through
-- online.progression.grant with the same key, so a crash between the two, a repeated finish or
-- completion, a stale session or a reconnect never pays twice.
--
-- Exports for type resources (allow list: config type_resources):
--   register_type{id, description, mode, min_players, max_players, requirements, lobby_ms, countdown_s, direct_join,
--                 keep_seat_on_suspend}
--     direct_join = false: players cannot enter an instance with activity-join (online.activities.join); only the type
--       resource's own join() does, after its own checks (a pool table, a course's join radius, a mission lobby).
--       Such instances are not listed by "activities" either, except to their members.
--     keep_seat_on_suspend = true: a participant whose connection drops keeps their place until the reconnect grace ends
--       (session.closed); a resumed session takes the place over (a new session id, the same character). Without it a
--       suspension leaves the activity at once.
--   create(type_id, {name, key, max_players, min_players, lobby_ms, countdown_s, invite_only, rewards, data,
--                    start_when_full}) -> instance_id     start_when_full = false: a full lobby waits (for start())
--   invite(instance_id, session)      join(instance_id, session)      leave(session, reason)
--   finish(instance_id, character_id, {time_ms, cash?, rp?, place?}) -> {position, cash, rp, duplicate}
--     cash and rp (whole units) replace the instance's reward by position for this participant: a co-op type
--     (online.missions) decides each player's share; still capped by max_cash_reward and max_rp_reward
--     place: the participant's place when the type shares places (a tie in minigolf): recorded instead of the finish
--     order (place 1 is a win)
--   finish_all(instance_id, {{character_id, time_ms, cash, rp, place?}, ...}) -> true: everybody's finish at once, and the end of
--     the activity. All are written down in one write, then paid one a turn; online.activity.ended brings what each was paid
--     (results: cash, rp, pending = true when it comes in a moment). Asked again after a cut-off call it changes nothing.
--     Use it when several players finish together: a call has 100 ms, and a payment is several writes.
--   start(instance_id)                a lobby with min_players goes to its countdown now (everyone is ready)
--   complete(instance_id, reason) -> {reason, results}      instance(instance_id)      list()
--   rewards = {cash = {1st, 2nd, ...}, rp = {...}, dnf_cash, dnf_rp} (whole currency units)
--   [limits] created_daily / received_daily (0 = off): per account per UTC day, the cash activities may create and the
--   cash an account may win from other players (see "daily limits" below). [limits.types.<type>]: an hourly and a daily
--   limit of that kind alone, and less money for the same small group again and again.
-- A restart: a finish that was not paid yet (the ledger's pending entry) is paid once at the next login, and tried again
--   every 10 s while the player is here. The same for what the server cut off in the middle (the time limit of a call).
--   An activity under way ends unpaid and its players are told so (restart_note).
--   Stakes (1.4, online.street bets): players' own money held for an instance. Only stake_resources (config, default
--   online.street) may call these four, and each takes first the token register_type returned for the instance's
--   type (a type resource reaches only its own instances' money). register_type returns that token (truthy).
--   stake(token, instance_id, character_id, amount) takes it (economy.take, key "stake:<instance>:<character>")
--   settle_pot(token, instance_id, winner_id, fee_percent) pays every stake of the instance, less the fee, to the winner in one
--                                                    grant (key "pot:<instance>") -> {pot, fee, paid}
--   refund(token, instance_id, character_id?)      gives a stake back (key "refund:<instance>:<character>"); all if nil
--   settle_split(token, instance_id, payer_id, payee_id, amount, fee_percent) pays `amount` of the payer's stake, less
--                                                    the fee, to a payee who staked nothing (a taxi fare: the passenger
--                                                    staked their most; the driver is paid the metered fare) and gives
--                                                    the payer the rest back -> {paid, fee, refunded}
--   forfeit_stake(token, instance_id, character_id) keeps it: the money leaves the economy (the house's sink)
--   Each character's escrow (character data "escrow") records a stake before the take. settle_pot first writes one
--   decision for the instance (store "settled:<instance>" = {winner, pot}) and only then touches anyone's escrow, so
--   at login a stake of a settled instance is dropped (it went into the pot), the winner's pot is paid from the
--   decision, and a stake of an instance that no longer runs and was never settled is refunded: a crash or restart at
--   any point never loses or doubles money. Completing an instance refunds any stake still held.
-- Resource events (source "online.activities"):
--   online.activity.lobby {instance_id, type, key, players, max_players, starts_in_ms, participants}
--   online.activity.joined / online.activity.left {instance_id, type, character_id, session, reason, was}
--     (a participant who finished can still leave while the others race: was = "finished")
--   online.activity.countdown {instance_id, type, seconds, participants}
--   online.activity.started {instance_id, type, key, participants}
--   online.activity.ended {instance_id, type, key, reason, results}
--   online.activity.resumed {instance_id, type, key, character_id, session, previous} (keep_seat_on_suspend: the
--     character's new session after a reconnect; previous is the session it had)
-- Player commands (and UI methods online.activities.*): activities, activity-join, activity-leave,
--   activity-invite.

local cfg = msix.config
local currency = cfg.currency or "USD"
local max_cash, max_rp = cfg.max_cash_reward or 25000, cfg.max_rp_reward or 5000
local ledger_size = cfg.ledger_size or 200
local keep_ms = (cfg.completed_keep_s or 600) * 1000
local allow = {allow = cfg.type_resources or {}}

local types = {}       -- type id -> definition
local instances = {}   -- instance id -> instance
local member_of = {}   -- character id -> instance id
local finished_in = {} -- character id -> active instance it finished (Leave still clears its race screen)
local session_of = {}  -- character id -> session
local char_of = {}     -- session -> character id
local serial = 0
local boot = string.format("%x%04x", os.time(), math.random(0, 0xffff))

-- "$1,500"
local function money(n)
  return "$" .. (string.format("%d", math.floor(n)):reverse():gsub("(%d%d%d)", "%1,"):reverse():gsub("^,", ""))
end

local function now() return msix.time.now_ms() end
local CUT_MS, RETRY_MS = 2000, 10000  -- after a call that was cut off; after an answer that was no

-- online.notify: a short line for the player (never diagnostics).
local function notify(session, text)
  if not session then return end
  local ok, err = pcall(msix.ui.send, {session = session, name = "online.notify", data = {text = text:sub(1, 120)}})
  if not ok then msix.log.warn("online.notify failed:", err) end
end

local function snapshot_participants(inst)
  local out = {}
  for _, id in ipairs(inst.order) do
    local p = inst.participants[id]
    if p and p.status ~= "left" then out[#out + 1] = {character_id = id, session = p.session, name = p.name, status = p.status} end
  end
  return out
end
local function present(inst)
  local n = 0
  for _, p in pairs(inst.participants) do if p.status ~= "left" then n = n + 1 end end
  return n
end
local function racing(inst)
  local n = 0
  for _, p in pairs(inst.participants) do if p.status == "joined" then n = n + 1 end end
  return n
end
local function event(name, inst, extra)
  local payload = {instance_id = inst.id, type = inst.type, key = inst.key}
  for k, v in pairs(extra or {}) do payload[k] = v end
  msix.emit(name, payload)
end
local function lobby_event(inst)
  event("online.activity.lobby", inst, {players = present(inst), max_players = inst.max_players, name = inst.name,
        mode = inst.mode, starts_in_ms = inst.lobby_ends and math.max(0, inst.lobby_ends - now()) or 0,
        participants = snapshot_participants(inst)})
end

local function keeps_seat(inst) return types[inst.type] and types[inst.type].keep_seat == true end

local function find_character(session)
  local id = msix.resources.call("gameplay.characters", "character_of", session)
  if not id then error("no-character: the session has no active character", 0) end
  return id
end

local function scope_of(id)
  return msix.instances.of({character_id = id}).instance
end

local function get(iid)
  local inst = type(iid) == "string" and instances[iid]
  if not inst then error("not-found: no activity " .. tostring(iid), 0) end
  return inst
end

local function record(id, rec)
  local ok, err = pcall(msix.resources.call, "online.progression", "record", id, rec)
  if not ok then msix.log.warn("profile record for", id, "failed:", err) end
end

-- ---- reward ledger ----------------------------------------------------------------------
local function load_ledger(id)
  local l = msix.characters.data.get({character_id = id, key = "ledger"})
  if l == nil then return {schema = 1, entries = {}, order = {}} end
  if type(l) ~= "table" or l.schema ~= 1 or type(l.entries) ~= "table" or type(l.order) ~= "table" then
    error("reward ledger requires migration", 0)
  end
  return l
end

local function clamp(v, hi) v = math.tointeger(v) or 0; return math.max(0, math.min(v, hi)) end

local function save_ledger(id, ledger)
  msix.characters.data.set({character_id = id, key = "ledger", value = ledger})
end

-- One outstanding reward per character. All external writes have stable deduplication keys.
-- Keep the full intent until cash, RP and finish statistics have acknowledged it.
local function settle(id, ledger)
  local e = ledger.pending
  local key = "activity:" .. e.instance .. ":" .. id
  if e.cash > 0 then
    msix.economy.grant({character_id = id, currency = e.currency, kind = "cash", amount = e.cash * 100,
                       reason = "activity " .. e.type, request_key = key})
  end
  if e.rp > 0 then
    local res = msix.resources.call("online.progression", "grant", id, e.rp, "activity " .. e.type, msix.resource.id, key)
    e.rp = assert(res.awarded or res.gained, "missing RP receipt")
  end
  if e.status == "finished" then
    msix.resources.call("online.progression", "record", id, {activity = e.type, key = e.key, finished = true,
                        won = e.position == 1, time_ms = e.time_ms, request_key = key})
  end
  local iid = e.instance
  e.instance, e.currency, e.time_ms = nil, nil, nil
  ledger.entries[iid] = e
  table.insert(ledger.order, iid)
  while #ledger.order > ledger_size do ledger.entries[table.remove(ledger.order, 1)] = nil end
  ledger.pending = nil
  save_ledger(id, ledger)
  local parts = {}
  if e.cash > 0 then parts[#parts + 1] = "~g~+" .. money(e.cash) .. "~s~" end
  if e.rp > 0 then parts[#parts + 1] = "~b~+" .. e.rp .. " RP~s~" end
  if #parts > 0 then notify(session_of[id], table.concat(parts, "  ")) end
  return e
end

-- A payout the economy or the disk refused stays the ledger's pending entry: tried again every 10 s while the player is here
-- (its request keys make a second try harmless), else at the next login. The time limit can end a call anywhere, and pcall
-- does not stop that: whatever must go on is noted before it is tried, here and below (see "one payment a turn").
local late = {}  -- character id -> when to try again
local function settle_or_later(id, ledger)
  late[id] = now() + CUT_MS
  local ok, res = pcall(settle, id, ledger)
  late[id] = not ok and now() + RETRY_MS or nil
  if not ok then msix.log.warn("payout of", id, "is tried again:", res) end
  return ok, res
end

-- ---- activities a restart ends ------------------------------------------------------------------------------------
-- Written when an activity of a restart_note type starts, removed when it is over for the player. Still there at a login
-- under another boot: a restart ended it (or it ended while they were away).
local noted_types = {}
for _, t in ipairs(type(cfg.restart_note) == "table" and cfg.restart_note or {}) do noted_types[t] = true end
local function family(type_id) return type_id:match("^[^.]+") end
local function note_running(inst)
  if not (noted_types[inst.type] or noted_types[family(inst.type)]) then return end
  local rows = {}
  for id, p in pairs(inst.participants) do
    if p.status == "joined" then rows["running:" .. id], p.noted = {boot = boot, name = inst.name, instance = inst.id}, true end
  end
  if next(rows) then pcall(msix.store.set_many, rows, {ttl_s = 30 * 86400}) end
end
local function clear_note(inst, only)
  local keys = {}
  for id, p in pairs(inst.participants) do
    if p.noted and (only == nil or only == id) then keys[#keys + 1], p.noted = "running:" .. id, nil end
  end
  if #keys > 0 then pcall(msix.store.delete_many, keys) end
end
local dues = {}  -- store key -> a payout written down by finish_all ("one payment a turn", below)
local function tell_ended(id, session)
  if next(noted_types) == nil then return end
  local key = "running:" .. id
  local ok, v = pcall(msix.store.get, key)
  if not ok or type(v) ~= "table" or member_of[id] then return end
  pcall(msix.store.delete, key)
  if v.boot == boot then return end
  local read, ledger = pcall(load_ledger, id)
  if read and ledger.entries[v.instance] or dues["due:" .. id .. ":" .. tostring(v.instance)] then return end  -- finished: paid
  msix.timer.after(5000, function()  -- not under the first seconds in the world
    if session_of[id] == session then notify(session, "~y~" .. tostring(v.name):sub(1, 48) .. "~s~ ended without pay: the server restarted") end
  end)
end

-- ---- daily limits per account ([limits]; 0 = off) ---------------------------------------------------------------
-- created_daily: cash all activities together pay an account per UTC day (rewards create money: taxi, races, missions,
-- pool); a payout past it is cut to what is left. received_daily: cash an account may win from other players per UTC
-- day (bets' pots, rides' fares); a settlement past it is refused before anything moves (the caller gives stakes back).
local lim = type(cfg.limits) == "table" and cfg.limits or {}
local created_daily = math.max(0, math.tointeger(lim.created_daily) or 0)
local received_daily = math.max(0, math.tointeger(lim.received_daily) or 0)
local function account_of(id)
  local s = session_of[id]
  local ok, info
  if s then ok, info = pcall(msix.session.get, {session = s}) end
  return ok and type(info) == "table" and info.account_id and tostring(info.account_id) or ("character:" .. id)
end
local function today() return os.date("!%Y%m%d") end
-- Reserves `amount` of an account's daily limit `kind`; returns how much fits (all of it when the limit is off).
local function reserve(kind, cap, acct, amount, partial, period)
  if cap <= 0 or amount <= 0 then return amount end
  local key = kind .. ":" .. (period or today()) .. ":" .. acct
  local ok, total = pcall(msix.store.incr, key, amount, {ttl_s = 2 * 86400})
  if not ok then return 0 end
  if total <= cap then return amount end
  local over = total - cap
  local fits = partial and math.max(0, amount - over) or 0
  pcall(msix.store.incr, key, -(amount - fits), {ttl_s = 2 * 86400})
  return fits
end

-- [limits.types.<type>] ("race" stands for "race.foot" and "race.vehicle").
local type_limits = type(lim.types) == "table" and lim.types or {}
local function whole(v, default) return math.max(0, math.floor(tonumber(v) or default)) end
-- Store keys are at most 128 bytes: a group of accounts by its FNV-1a hash.
local function group_key(inst)
  local h = 0xcbf29ce484222325
  for c in table.concat(inst.group, "+"):gmatch(".") do h = (h ~ c:byte()) * 0x100000001b3 end
  return string.format("group:%s:%016x", family(inst.type), h)
end
-- The share (percent) of the money this group still earns; the race counts once, at its first payout.
local function group_percent(inst, l)
  if inst.group_percent then return inst.group_percent end
  inst.group_percent = 100
  if not inst.group or #inst.group > whole(l.group_max, 0) then return 100 end
  local ok, n = pcall(msix.store.incr, group_key(inst), 1, {ttl_s = math.max(1, whole(l.group_window_h, 6)) * 3600})
  local over = ok and math.max(0, n - whole(l.group_full, 3)) or 0
  inst.group_percent = math.max(math.min(100, whole(l.group_least_percent, 25)), 100 - over * whole(l.group_step_percent, 25))
  return inst.group_percent
end
local function limited(inst, id, cash)
  local l = type_limits[inst.type] or type_limits[family(inst.type)]
  if type(l) ~= "table" or cash <= 0 then return cash end
  local label, acct = tostring(l.label or inst.type), account_of(id)
  local percent = group_percent(inst, l)
  if percent < 100 then
    cash = cash * percent // 100
    notify(session_of[id], "Same " .. label .. " group again: " .. percent .. "% of the money")
  end
  local kind, hour = "earned." .. family(inst.type), os.date("!%Y%m%d%H")
  local now_ok = reserve(kind, whole(l.hourly, 0), acct, cash, true, hour)
  local fits = reserve(kind, whole(l.daily, 0), acct, now_ok, true)
  if fits < now_ok and whole(l.hourly, 0) > 0 then
    pcall(msix.store.incr, kind .. ":" .. hour .. ":" .. acct, fits - now_ok, {ttl_s = 2 * 86400})
  end
  if fits < cash then notify(session_of[id], "You have earned your " .. label .. " money for " .. (fits < now_ok and "today" or "this hour")) end
  return fits
end

local function pay(inst, id, position, status)
  local ledger = load_ledger(id)
  if ledger.pending then settle(id, ledger) end
  if ledger.entries[inst.id] then return ledger.entries[inst.id] end
  local r = inst.rewards or {}
  local cash, rp
  local own = inst.participants[id].reward
  if status == "finished" and own then
    cash, rp = own.cash, own.rp
  elseif status == "finished" then
    cash, rp = (r.cash or {})[position] or r.cash_rest or 0, (r.rp or {})[position] or r.rp_rest or 0
  else
    cash, rp = r.dnf_cash or 0, r.dnf_rp or 0
  end
  -- The limits, once per finish: a payout tried again after a failed write never uses them up twice.
  local p = inst.participants[id]
  if not p.allowed then p.allowed = reserve("created", created_daily, account_of(id), limited(inst, id, clamp(cash, max_cash)), true) end
  cash = p.allowed
  ledger.pending = {instance = inst.id, at = os.time(), type = inst.type, key = inst.key, position = position or 0,
                    status = status, currency = currency, cash = clamp(cash, max_cash), rp = clamp(rp, max_rp),
                    time_ms = inst.participants[id].time_ms or 0}
  save_ledger(id, ledger)
  p.written = true  -- from here on it is paid, now or later
  local ok, res = settle_or_later(id, ledger)
  if not ok then error(res, 0) end
  return res
end

local function settle_finisher(inst, id)
  local p = inst.participants[id]
  local entry = pay(inst, id, p.position, "finished")
  p.cash, p.rp, p.status = entry.cash, entry.rp, "finished"
  if member_of[id] == inst.id then member_of[id] = nil end
  finished_in[id] = inst.id
  clear_note(inst, id)
end

-- ---- lifecycle --------------------------------------------------------------------------
local function release(inst)
  clear_note(inst)
  for id in pairs(inst.participants) do
    if member_of[id] == inst.id then member_of[id] = nil end
    if finished_in[id] == inst.id then finished_in[id] = nil end
  end
end

local refund_all  -- stakes (below): an instance that ends with stakes still held gives them back
local function complete(inst, reason)
  if inst.state == "completed" or inst.state == "cancelled" then return inst.result end
  if inst.due then return {instance_id = inst.id, reason = "finished", results = {}, pending = true} end  -- ends when all are paid
  inst.completing = {reason = reason, at = now() + CUT_MS}  -- cut off below: tick goes on with it
  if inst.stakes and next(inst.stakes) then refund_all(inst) end
  local results = {}
  for _, id in ipairs(inst.finish_order) do
    local p = inst.participants[id]
    if p.status == "finishing" then
      local ok, err = pcall(settle_finisher, inst, id)
      if not ok and not p.written then error(err, 0) end  -- not even written down: the type resource asks again
      if not ok then p.status, p.cash, p.rp, p.late = "finished", 0, 0, true end  -- written down: paid later (settle_or_later)
    end
    results[#results + 1] = {character_id = id, name = p.name, position = p.position, time_ms = p.time_ms, status = "finished",
                             cash = p.cash or 0, rp = p.rp or 0, pending = p.late}
  end
  for _, id in ipairs(inst.order) do
    local p = inst.participants[id]
    if p.status == "joined" then
      local entry = {cash = 0, rp = 0}
      if reason == "finished" and inst.state == "active" then
        local ok, res = pcall(pay, inst, id, nil, "dnf")
        if not ok and not p.written then error(res, 0) end
        if ok then entry = res end
      end
      p.status, p.cash, p.rp = "dnf", entry.cash, entry.rp
    end
    if p.status == "dnf" then
      results[#results + 1] = {character_id = id, name = p.name, status = "dnf", cash = p.cash, rp = p.rp}
    end
  end
  inst.state = reason == "finished" and "completed" or "cancelled"
  inst.completed_at, inst.completing = now(), nil
  inst.result = {instance_id = inst.id, reason = reason, results = results}
  release(inst)
  event("online.activity.ended", inst, {reason = reason, results = results})
  return inst.result
end

local function leave(id, reason)
  local iid = member_of[id]
  local inst = iid and instances[iid]
  member_of[id] = nil
  if not iid and finished_in[id] then
    -- Finished, waiting for the others: leaving ends the activity for this player only (no reward change).
    local done = instances[finished_in[id]]
    finished_in[id] = nil
    local p = done and done.participants[id]
    if not done or done.state ~= "active" or not p or p.left_after_finish then return false end
    p.left_after_finish = true
    event("online.activity.left", done, {character_id = id, session = p.session, reason = reason, was = p.status})
    return true
  end
  if not inst then return false end
  local p = inst.participants[id]
  if not p or p.status == "left" then return false end
  local was = p.status
  if was == "joined" then p.status = "left" end
  -- A lost connection may be the server stopping: the note stays, and is dropped at a login under the same boot.
  if reason ~= "disconnected" then clear_note(inst, id) else p.noted = nil end
  event("online.activity.left", inst, {character_id = id, session = p.session, reason = reason, was = was})
  if inst.state == "lobby" or inst.state == "open" then
    if present(inst) == 0 then inst.state, inst.lobby_ends = "open", nil end
    lobby_event(inst)
  elseif (inst.state == "countdown" or inst.state == "active") and racing(inst) == 0 then
    complete(inst, #inst.finish_order > 0 and "finished" or "cancelled")
  end
  return true
end

local function join(inst, session)
  local id = find_character(session)
  local t = types[inst.type]
  local scope = scope_of(id)
  if not scope or (inst.scope and inst.scope ~= scope) then error("not-found: activity is in another session", 0) end
  if member_of[id] == inst.id then error("already: you are in this activity", 0) end
  if member_of[id] then error("busy: leave your current activity first", 0) end
  if inst.state ~= "open" and inst.state ~= "lobby" then error("closed: this activity has started", 0) end
  if present(inst) >= inst.max_players then error("full: this activity is full", 0) end
  if inst.invite_only and not inst.invited[id] then error("not-permitted: this activity is by invitation", 0) end
  local need = (t.requirements or {}).min_rank
  if need and need > 1 then
    local prof = msix.resources.call("online.progression", "profile", id)
    if prof.progression and prof.rank < need then error("not-permitted: rank " .. need .. " needed", 0) end
  end
  finished_in[id] = nil  -- a new activity: Leave no longer refers to the race finished earlier
  local rejoin = inst.participants[id] ~= nil  -- left the lobby earlier; still before the start
  inst.participants[id] = {session = session, name = id, status = "joined", joined_at = now()}
  local okn, info = pcall(msix.session.get, {session = session})
  if okn and info and info.display_name then inst.participants[id].name = info.display_name end
  if not rejoin then table.insert(inst.order, id) end
  member_of[id] = inst.id
  inst.scope = scope
  session_of[id], char_of[session] = session, id
  if inst.state == "open" then
    inst.state = "lobby"
    inst.lobby_ends = now() + inst.lobby_ms
  end
  event("online.activity.joined", inst, {character_id = id, session = session})
  lobby_event(inst)
  return {instance_id = inst.id, state = inst.state, players = present(inst), max_players = inst.max_players}
end

-- What a cut-off call left behind: a finish not paid yet, an end not reached. At most one a turn. True: something was done.
local function catch_up(inst, t)
  if inst.state == "completed" or inst.state == "cancelled" or inst.due then return false end
  if inst.settled_at and not inst.completing and t - inst.settled_at >= 5000 then inst.completing = {reason = "finished", at = t} end
  if inst.completing then
    if t < inst.completing.at then return false end
    inst.completing.at = t + RETRY_MS
    local ok, err = pcall(complete, inst, inst.completing.reason)
    if not ok then msix.log.warn("the end of", inst.id, "is tried again:", err) end
    return true
  end
  for id, p in pairs(inst.participants) do
    if p.status == "finishing" and t >= (p.try_at or 0) then
      p.try_at = t + CUT_MS
      local ok = pcall(settle_finisher, inst, id)
      if not ok and p.written then p.status, p.cash, p.rp, p.late = "finished", 0, 0, true end
      if racing(inst) == 0 and p.status == "finished" then inst.completing = {reason = "finished", at = t} end
      return true
    end
  end
  return false
end

local function tick()
  local t = now()
  for _, inst in pairs(instances) do
    if catch_up(inst, t) then break end
  end
  for iid, inst in pairs(instances) do
    if inst.state == "lobby" or inst.state == "countdown" or inst.state == "active" then
      for id, participant in pairs(inst.participants) do
        if participant.status == "joined" and not participant.suspended and scope_of(id) ~= inst.scope then leave(id, "session_changed") end
      end
    end
    if inst.state == "lobby" then
      if t >= inst.lobby_ends or (present(inst) >= inst.max_players and inst.start_when_full) then
        if present(inst) >= inst.min_players then
          inst.state, inst.count, inst.next_count = "countdown", inst.countdown_s, t
        else
          complete(inst, "cancelled")
        end
      elseif t >= (inst.next_lobby_event or 0) then
        inst.next_lobby_event = t + 1000
        lobby_event(inst)
      end
    end
    if inst.state == "countdown" and t >= inst.next_count then
      event("online.activity.countdown", inst, {seconds = inst.count, participants = snapshot_participants(inst)})
      if inst.count <= 0 then
        inst.state, inst.started_at = "active", t
        event("online.activity.started", inst, {participants = snapshot_participants(inst)})
        note_running(inst)
        if type_limits[inst.type] or type_limits[family(inst.type)] then  -- who raced whom (group_percent)
          inst.group = {}
          for id, p in pairs(inst.participants) do
            if p.status == "joined" then inst.group[#inst.group + 1] = account_of(id) end
          end
          table.sort(inst.group)
        end
        for id, p in pairs(inst.participants) do
          if p.status == "joined" then record(id, {activity = inst.type, key = inst.key, started = true}) end
        end
      else
        inst.count, inst.next_count = inst.count - 1, inst.next_count + 1000
      end
    end
    if (inst.state == "completed" or inst.state == "cancelled") and t - inst.completed_at > keep_ms then
      instances[iid] = nil
    end
  end
end
msix.timer.every(200, tick)

-- ---- exports for type resources -----------------------------------------------------------
msix.exports.define("register_type", function(def)
  if type(def) ~= "table" or type(def.id) ~= "string" or not def.id:match("^[a-z0-9_.]+$") or #def.id > 32 then
    error("invalid: an activity type id is 1-32 of a-z 0-9 _ .", 0)
  end
  if types[def.id] then error("conflict: activity type " .. def.id .. " is already registered", 0) end
  types[def.id] = {id = def.id, description = tostring(def.description or ""):sub(1, 200), mode = def.mode,
                   min_players = math.max(1, math.tointeger(def.min_players) or 1),
                   max_players = math.max(1, math.min(math.tointeger(def.max_players) or 8, 32)),
                   requirements = type(def.requirements) == "table" and def.requirements or {},
                   lobby_ms = math.tointeger(def.lobby_ms) or 30000, countdown_s = math.tointeger(def.countdown_s) or 3,
                   direct_join = def.direct_join ~= false, keep_seat = def.keep_seat_on_suspend == true,
                   -- A secret only the registering resource receives: the money exports (stakes) of this type's
                   -- instances need it, so no other type resource can move them. Made again on every start.
                   token = string.format("%08x%08x%08x%08x", math.random(0, 0x7fffffff), math.random(0, 0x7fffffff),
                                         math.random(0, 0x7fffffff), os.time() & 0x7fffffff)}
  msix.log.info("activity type", def.id, "registered")
  return types[def.id].token
end, allow)

msix.exports.define("create", function(type_id, opts)
  local t = types[type_id]
  if not t then error("not-found: no activity type " .. tostring(type_id), 0) end
  opts = type(opts) == "table" and opts or {}
  serial = serial + 1
  local iid = string.format("%s-%s-%d", type_id:gsub("[^a-z0-9]", ""):sub(1, 16), boot, serial)
  local inst = {id = iid, type = type_id, key = tostring(opts.key or type_id):sub(1, 48), name = tostring(opts.name or type_id):sub(1, 64),
                scope = opts.scope, mode = opts.mode or t.mode, state = "open", invite_only = opts.invite_only == true, invited = {},
                participants = {}, order = {}, finish_order = {},
                max_players = math.max(1, math.min(math.tointeger(opts.max_players) or t.max_players, t.max_players)),
                min_players = math.max(1, math.tointeger(opts.min_players) or t.min_players),
                lobby_ms = math.max(0, math.tointeger(opts.lobby_ms) or t.lobby_ms),
                countdown_s = math.max(0, math.min(math.tointeger(opts.countdown_s) or t.countdown_s, 10)),
                rewards = type(opts.rewards) == "table" and opts.rewards or {}, data = opts.data,
                start_when_full = opts.start_when_full ~= false}
  instances[iid] = inst
  return iid
end, allow)

msix.exports.define("invite", function(iid, session)
  local inst = get(iid)
  local target = find_character(session)
  if inst.scope and inst.scope ~= scope_of(target) then error("not-found: player is in another session", 0) end
  inst.invited[target] = true
  return true
end, allow)

msix.exports.define("join", function(iid, session) return join(get(iid), session) end, allow)

msix.exports.define("leave", function(session, reason)
  local id = char_of[session] or find_character(session)
  return leave(id, type(reason) == "string" and reason:sub(1, 32) or "left")
end, allow)

-- A type resource reports that a participant finished, from its own server-side validation.
-- Rejected unless the instance is active and the character is a participant still racing; an
-- instance and character already in the ledger answer duplicate = true and pay nothing.
msix.exports.define("finish", function(iid, id, info)
  if type(iid) ~= "string" or type(id) ~= "string" then error("invalid: finish(instance_id, character_id, info)", 0) end
  local inst = instances[iid]
  local p = inst and inst.participants[id]
  -- A participant whose connection dropped (keep_seat_on_suspend) is in no session until it resumes: not a change.
  if p and p.status == "joined" and not p.suspended and scope_of(id) ~= inst.scope then error("not-permitted: racer changed session", 0) end
  if not p or (p.status ~= "joined" and p.status ~= "finishing") or inst.state ~= "active" then
    local paid = p and p.status == "finished" and p
    if not inst or (p and p.status == "dnf") then
      local ledger = load_ledger(id)
      if ledger.pending and ledger.pending.instance == iid then settle(id, ledger) end
      paid = ledger.entries[iid]
    end
    if paid then
      if inst and inst.state == "active" and racing(inst) == 0 then complete(inst, "finished") end
      return {position = paid.position, cash = 0, rp = 0, duplicate = true, awarded_cash = paid.cash, awarded_rp = paid.rp}
    end
    if not inst then error("not-found: no activity " .. iid, 0) end
    if inst.state ~= "active" then error("invalid: activity " .. iid .. " is not running (" .. inst.state .. ")", 0) end
    if not p then error("invalid: " .. id .. " is not a participant", 0) end
    error("invalid: participant already " .. p.status, 0)
  end
  if p.status == "joined" then
    info = type(info) == "table" and info or {}
    table.insert(inst.finish_order, id)
    p.status, p.position, p.time_ms = "finishing", #inst.finish_order, math.max(0, math.tointeger(info.time_ms) or 0)
    local place = math.tointeger(info.place)
    if place and place >= 1 and place <= #inst.order then p.position = place end
    if info.cash ~= nil or info.rp ~= nil then p.reward = {cash = clamp(info.cash, max_cash), rp = clamp(info.rp, max_rp)} end
  end
  p.try_at = now() + CUT_MS
  settle_finisher(inst, id)
  if racing(inst) == 0 then complete(inst, "finished") end
  return {position = p.position, cash = p.cash, rp = p.rp, duplicate = false}
end, allow)

-- ---- one payment a turn ---------------------------------------------------------------------------------------------
-- A call has 100 ms and a payment is several writes. finish_all writes down every finish of an activity in one write
-- (store "due:<character>:<instance>"), then they are paid one a turn; when all are paid the activity ends
-- (online.activity.ended, with what each was paid; pending: paid in a moment). After a restart they are paid at the login.
-- The ledger makes each of them once, whatever was cut off.
local due_order = {}
local function add_due(id, iid, row)
  local key = "due:" .. id .. ":" .. iid
  if dues[key] then return end
  dues[key] = {id = id, iid = iid, row = row, at = 0}
  due_order[#due_order + 1] = key
end
local function drop_due(key)
  dues[key] = nil
  for k, v in ipairs(due_order) do if v == key then table.remove(due_order, k); break end end
end
local function pay_due(key, d)
  local inst = instances[d.iid]
  local p = inst and inst.participants[d.id]
  local ok, res
  if p and p.status == "finishing" then
    ok, res = pcall(settle_finisher, inst, d.id)
    if not ok then
      p.status, p.cash, p.rp, p.late = "finished", 0, 0, true
      if member_of[d.id] == d.iid then member_of[d.id] = nil end
      finished_in[d.id] = d.iid
    end
  else  -- the activity is gone, or they left it after finishing
    d.inst = d.inst or {id = d.iid, type = d.row.type, key = d.row.key, participants = {[d.id] = {
      reward = {cash = d.row.cash, rp = d.row.rp}, time_ms = d.row.time_ms, allowed = p and p.allowed}}}
    ok, res = pcall(pay, d.inst, d.id, d.row.position, "finished")
  end
  if ok then
    pcall(msix.store.delete, key)
    drop_due(key)
  else
    msix.log.warn("payout of", d.id, "in", d.iid, "is tried again:", res)
    if not session_of[d.id] then drop_due(key) end  -- written down: at their next login
  end
  if inst and inst.due then
    inst.due[d.id] = nil
    if next(inst.due) == nil then inst.due, inst.completing = nil, {reason = "finished", at = 0} end
  end
end
msix.exports.define("finish_all", function(iid, list)
  local inst = get(iid)
  if inst.due then return true end  -- the caller was cut off after this went through
  if inst.state ~= "active" then error("invalid: activity " .. iid .. " is not running (" .. inst.state .. ")", 0) end
  if type(list) ~= "table" or #list < 1 or #list > 32 then error("invalid: finish_all(instance_id, {{character_id, time_ms, cash, rp, place}, ...})", 0) end
  local rows, finishes = {}, {}
  for _, f in ipairs(list) do
    local p = type(f) == "table" and inst.participants[f.character_id or ""]
    if not p then error("invalid: " .. tostring(type(f) == "table" and f.character_id) .. " is not a participant", 0) end
    if p.status ~= "finished" and not rows["due:" .. f.character_id .. ":" .. iid] then
      local place, position = math.tointeger(f.place), #inst.finish_order + #finishes + 1
      if place and place >= 1 and place <= #inst.order then position = place end
      local row = {type = inst.type, key = inst.key, position = position, time_ms = math.max(0, math.tointeger(f.time_ms) or 0),
                   cash = clamp(f.cash, max_cash), rp = clamp(f.rp, max_rp)}
      rows["due:" .. f.character_id .. ":" .. iid] = row
      finishes[#finishes + 1] = {id = f.character_id, p = p, row = row}
    end
  end
  if #finishes == 0 then return true end
  msix.store.set_many(rows, {ttl_s = 30 * 86400})
  inst.due = {}
  for _, f in ipairs(finishes) do
    inst.due[f.id] = true
    if f.p.status == "joined" then
      inst.finish_order[#inst.finish_order + 1] = f.id
      f.p.status, f.p.position, f.p.time_ms, f.p.reward = "finishing", f.row.position, f.row.time_ms, {cash = f.row.cash, rp = f.row.rp}
    end
    add_due(f.id, iid, f.row)
  end
  return true
end, allow)

-- A type resource starts a lobby early (its own ready step): the countdown begins at the next tick.
msix.exports.define("start", function(iid)
  local inst = get(iid)
  if inst.state ~= "lobby" then error("invalid: activity " .. iid .. " is not in its lobby (" .. inst.state .. ")", 0) end
  if present(inst) < inst.min_players then error("not-enough: " .. inst.min_players .. " players are needed", 0) end
  inst.state, inst.count, inst.next_count = "countdown", inst.countdown_s, now()
  return true
end, allow)

msix.exports.define("complete", function(iid, reason)
  local inst = get(iid)
  if inst.state == "completed" or inst.state == "cancelled" then return inst.result end
  if reason ~= "finished" and reason ~= "cancelled" then error("invalid: reason is finished or cancelled", 0) end
  return complete(inst, reason)
end, allow)

local function describe(inst, for_char)
  return {instance_id = inst.id, type = inst.type, key = inst.key, name = inst.name, mode = inst.mode, state = inst.state,
          players = present(inst), max_players = inst.max_players, min_players = inst.min_players,
          invite_only = inst.invite_only, joined = for_char and member_of[for_char] == inst.id or false,
          direct_join = types[inst.type] == nil or types[inst.type].direct_join,
          starts_in_ms = inst.state == "lobby" and math.max(0, inst.lobby_ends - now()) or 0}
end
msix.exports.define("instance", function(iid)
  local inst = get(iid)
  local d = describe(inst)
  d.participants = snapshot_participants(inst)
  return d
end, allow)
-- The activity a character is in (instance id), or nil: type resources ask before offering their own (online.pool's
-- auto-start never pairs a player who is in a race or mission).
msix.exports.define("activity_of", function(character_id)
  if type(character_id) ~= "string" then return nil end
  return member_of[character_id]
end, allow)
-- ---- stakes (escrow) -------------------------------------------------------------------
local max_stake = math.max(0, math.tointeger(cfg.max_stake) or 100000)  -- whole units per stake
-- Only these resources may move stakes (config stake_resources): narrower than type_resources, so a community
-- activity type cannot settle or forfeit another resource's bets.
local stake_allow = {allow = type(cfg.stake_resources) == "table" and cfg.stake_resources or {"online.street"}}
-- The instance, if `token` is its type's (see register_type).
local function owned_instance(token, iid)
  local inst = get(iid)
  local t = types[inst.type]
  if not t or type(token) ~= "string" or token ~= t.token then error("not-permitted: not this activity type's money", 0) end
  return inst
end
-- The decision of a settled instance: the record, false when there is none, nil when it could not be read.
local function decision_of(iid)
  local ok, v = pcall(msix.store.get, "settled:" .. iid)
  if not ok then return nil end
  return type(v) == "table" and v or false
end
local function load_escrow(id)
  local e = msix.characters.data.get({character_id = id, key = "escrow"})
  if type(e) ~= "table" or type(e.stakes) ~= "table" then e = {schema = 1, stakes = {}} end
  return e
end
local function save_escrow(id, e) msix.characters.data.set({character_id = id, key = "escrow", value = e}) end
local function take_stake(iid, id, s)
  return pcall(msix.economy.take, {character_id = id, currency = s.currency or currency, kind = "cash", amount = s.amount * 100,
                                   reason = "stake " .. tostring(s.type), request_key = "stake:" .. iid .. ":" .. id})
end

local function pay_pot(iid, id, e, s)
  if (s.pot or 0) > 0 then
    msix.economy.grant({character_id = id, currency = s.currency or currency, kind = "cash", amount = s.pot * 100,
                        reason = "pot " .. tostring(s.type), request_key = "pot:" .. iid})
  end
  e.stakes[iid] = nil
  save_escrow(id, e)
  if s.pot > 0 then notify(session_of[id], "Winnings: ~g~+" .. money(s.pot) .. "~s~") end
end

-- A stake of a settled instance that is not the winner's: it went into the pot, except the part the decision gives
-- back (settle_split: the payer's change), refunded under its own key.
local function settled_stake(iid, id, e, s, decided)
  local back = decided.refund_to == id and math.tointeger(decided.refund) or 0
  if back > 0 then
    msix.economy.grant({character_id = id, currency = s.currency or currency, kind = "cash", amount = back * 100,
                        reason = "stake change " .. tostring(s.type), request_key = "refund:" .. iid .. ":" .. id})
  end
  -- The winner's pot too, under its own key (a no-op once paid): a winner with no escrow entry of their own (a
  -- settle_split payee whose entry was never written) is paid when the payer's stake is put right. This relies on the
  -- economy keeping request keys for good (MSix economy.cpp does): do not add key expiry without revisiting it.
  local pot = math.tointeger(decided.pot) or 0
  if type(decided.winner) == "string" and decided.winner ~= id and pot > 0 then
    msix.economy.grant({character_id = decided.winner, currency = s.currency or currency, kind = "cash", amount = pot * 100,
                        reason = "pot " .. tostring(s.type), request_key = "pot:" .. iid})
  end
  e.stakes[iid] = nil
  save_escrow(id, e)
  return back
end

-- Gives one stake back. A stake still "taking" (a crash between recording it and the take) is taken again first: the
-- request key makes that a no-op when the first take went through, and a take that never happened is not refunded.
local function refund_one(iid, id)
  local e = load_escrow(id)
  local s = e.stakes[iid]
  if not s or (s.state ~= "held" and s.state ~= "taking" and s.state ~= "refunding") then return 0 end
  if s.state ~= "refunding" then
    local decided = decision_of(iid)
    if decided == nil then return 0 end  -- cannot tell: leave it for the next login
    if decided then
      if decided.winner == id then  -- the winner's entry never got to "winning": pay the pot from the decision
        s.pot = math.tointeger(decided.pot) or 0
        pay_pot(iid, id, e, s)
        return 0
      end
      return settled_stake(iid, id, e, s, decided)  -- it went into the pot (less any change)
    end
  end
  if s.state == "taking" and not take_stake(iid, id, s) then
    e.stakes[iid] = nil
    save_escrow(id, e)
    return 0
  end
  s.state = "refunding"
  save_escrow(id, e)
  msix.economy.grant({character_id = id, currency = s.currency or currency, kind = "cash", amount = s.amount * 100,
                      reason = "stake refund " .. tostring(s.type), request_key = "refund:" .. iid .. ":" .. id})
  e.stakes[iid] = nil
  save_escrow(id, e)
  notify(session_of[id], "Stake returned: ~g~" .. money(s.amount) .. "~s~")
  return s.amount
end
-- Characters whose stakes are to be looked at again (recover_escrow): noted before money moves, dropped once it has.
local escrow_due = {}  -- character id -> when
refund_all = function(inst)
  for id in pairs(inst.stakes or {}) do
    escrow_due[id] = now() + CUT_MS
    if pcall(refund_one, inst.id, id) then escrow_due[id] = nil end
  end
  inst.stakes = nil
end
msix.exports.define("stake", function(token, iid, id, amount)
  local inst = owned_instance(token, iid)
  local p = type(id) == "string" and inst.participants[id]
  if not p or p.status ~= "joined" then error("invalid: " .. tostring(id) .. " is not taking part", 0) end
  amount = math.tointeger(amount)
  if not amount or amount < 1 or amount > max_stake then error("invalid: a stake is 1 to " .. max_stake, 0) end
  local e = load_escrow(id)
  if e.stakes[iid] then error("already: a stake is held for this activity", 0) end
  local s = {amount = amount, state = "taking", type = inst.type, currency = currency, at = os.time()}
  e.stakes[iid] = s
  escrow_due[id] = now() + CUT_MS
  save_escrow(id, e)
  local ok, err = take_stake(iid, id, s)
  if not ok then
    e.stakes[iid] = nil
    save_escrow(id, e)
    escrow_due[id] = nil
    error("not-enough: " .. tostring(err), 0)
  end
  s.state = "held"
  save_escrow(id, e)
  inst.stakes = inst.stakes or {}
  inst.stakes[id] = amount
  escrow_due[id] = nil
  return true
end, stake_allow)

msix.exports.define("settle_pot", function(token, iid, winner, fee_percent)
  local inst = owned_instance(token, iid)
  local stakes = inst.stakes or {}
  local before = inst.settled_at and not inst.settled and decision_of(iid)
  if before then return {pot = before.pot, fee = 0, paid = before.pot, pending = true} end  -- asked again after a cut
  if inst.settled then error("invalid: already settled", 0) end
  if not stakes[winner] then error("invalid: the winner has no stake in " .. iid, 0) end
  local pot = 0
  for _, amount in pairs(stakes) do pot = pot + amount end
  local fee = math.floor(pot * math.max(0, math.min(tonumber(fee_percent) or 0, 50)) / 100)
  local e = load_escrow(winner)
  local s = e.stakes[iid]
  if not s or s.state ~= "held" then error("invalid: the winner's stake is not held", 0) end
  local won = pot - fee - s.amount  -- what the winner gains from the others
  if reserve("received", received_daily, account_of(winner), won, false) < won then
    error("limit: the winner has won enough from other players today", 0)
  end
  for id in pairs(stakes) do escrow_due[id] = now() + CUT_MS end
  inst.settled_at = now()
  -- The decision first, in one write: from here on every stake of this instance belongs to the pot (login recovery).
  msix.store.set("settled:" .. iid, {winner = winner, pot = pot - fee})  -- kept: tiny, and a late login still finds it
  inst.stakes = nil
  -- From here the money is decided: a failure below only delays it (login recovery and refund_one pay the winner
  -- from the decision and drop the others' stakes), so it is reported as pending, never as "returned".
  local done, err = pcall(function()
    s.state, s.pot = "winning", pot - fee
    save_escrow(winner, e)
    for id in pairs(stakes) do
      if id ~= winner then
        local le = load_escrow(id)
        le.stakes[iid] = nil
        save_escrow(id, le)
      end
    end
    pay_pot(iid, winner, e, s)
    for id in pairs(stakes) do escrow_due[id] = nil end
  end)
  inst.settled = true
  msix.log.info("pot", iid, "to", winner, pot, "fee", fee, done and "paid" or ("pending: " .. tostring(err)))
  return {pot = pot, fee = fee, paid = pot - fee, pending = not done or nil}
end, stake_allow)

msix.exports.define("settle_split", function(token, iid, payer, payee, amount, fee_percent)
  local inst = owned_instance(token, iid)
  local stakes = inst.stakes or {}
  local before = inst.settled_at and not inst.settled and decision_of(iid)
  if before then return {paid = before.pot, fee = 0, refunded = math.tointeger(before.refund) or 0, pending = true} end
  if inst.settled then error("invalid: already settled", 0) end
  local stake = stakes[payer]
  if not stake then error("invalid: the payer has no stake in " .. iid, 0) end
  if type(payee) ~= "string" or payee == payer or stakes[payee] then error("invalid: the payee must be someone else, with no stake", 0) end
  amount = math.tointeger(amount)
  if not amount or amount < 0 or amount > stake then error("invalid: 0 to " .. stake, 0) end
  local e = load_escrow(payer)
  local s = e.stakes[iid]
  if not s or s.state ~= "held" then error("invalid: the payer's stake is not held", 0) end
  local fee = math.floor(amount * math.max(0, math.min(tonumber(fee_percent) or 0, 50)) / 100)
  local pot, back = amount - fee, stake - amount
  if reserve("received", received_daily, account_of(payee), pot, false) < pot then
    error("limit: the payee has been paid enough by other players today", 0)
  end
  escrow_due[payer], escrow_due[payee], inst.settled_at = now() + CUT_MS, now() + CUT_MS, now()
  -- The decision first (as settle_pot): login recovery pays the payee and gives the payer the change from it.
  msix.store.set("settled:" .. iid, {winner = payee, pot = pot, refund_to = payer, refund = back})
  inst.stakes = nil
  local done, err = pcall(function()
    local pe = load_escrow(payee)
    local ps = {amount = 0, state = "winning", pot = pot, type = inst.type, currency = s.currency or currency, at = os.time()}
    pe.stakes[iid] = ps
    save_escrow(payee, pe)
    settled_stake(iid, payer, e, s, {refund_to = payer, refund = back})
    pay_pot(iid, payee, pe, ps)
    escrow_due[payer], escrow_due[payee] = nil, nil
  end)
  inst.settled = true
  msix.log.info("split", iid, amount, "of", payer .. "'s", stake, "to", payee, "fee", fee, done and "paid" or ("pending: " .. tostring(err)))
  return {paid = pot, fee = fee, refunded = back, pending = not done or nil}
end, stake_allow)

msix.exports.define("refund", function(token, iid, id)
  local inst = owned_instance(token, iid)
  if id == nil then
    if inst then refund_all(inst) end
    return true
  end
  if inst and inst.stakes then inst.stakes[id] = nil end
  return refund_one(iid, id)
end, stake_allow)

msix.exports.define("forfeit_stake", function(token, iid, id)
  local inst = owned_instance(token, iid)
  if inst and inst.stakes then inst.stakes[id] = nil end
  local e = load_escrow(id)
  local s = e.stakes[iid]
  if not s or s.state ~= "held" then return 0 end
  e.stakes[iid] = nil
  save_escrow(id, e)
  msix.log.info("stake", iid, id, s.amount, "forfeited")
  return s.amount
end, stake_allow)

-- At login: a stake of a settled instance went into its pot (the winner is paid from the decision, the others' entries
-- dropped); a stake whose instance no longer runs and was never settled is refunded.
local function recover_escrow(id)
  local e = load_escrow(id)
  for iid, s in pairs(e.stakes) do
    local decided = decision_of(iid)
    if decided == nil then goto next_stake end  -- cannot tell: try again at the next login
    local inst = instances[iid]
    local live = inst and (inst.state == "lobby" or inst.state == "countdown" or inst.state == "active")
    if decided and decided.winner == id then
      s.pot = math.tointeger(decided.pot) or s.pot or 0
      pcall(pay_pot, iid, id, e, s)
    elseif decided then
      pcall(settled_stake, iid, id, e, s, decided)
      e = load_escrow(id)
    elseif s.state == "winning" then
      pcall(pay_pot, iid, id, e, s)
    elseif not live then
      pcall(refund_one, iid, id)
      e = load_escrow(id)
    end
    ::next_stake::
  end
end

-- What a login finds: a payout written down before a restart, stakes, an activity the restart ended.
local arrivals = {}  -- character id -> {session, at, tries}
local function arrive(id, a)
  a.at, a.tries = now() + CUT_MS, a.tries + 1
  if a.tries > 5 or session_of[id] ~= a.session then arrivals[id] = nil; return end
  local ledger = load_ledger(id)
  if ledger.pending then settle_or_later(id, ledger) end
  local ok, list = pcall(msix.store.keys, {prefix = "due:" .. id .. ":"})
  for _, key in ipairs(ok and type(list) == "table" and list.keys or {}) do
    local got, row = pcall(msix.store.get, key)
    if got and type(row) == "table" then add_due(id, key:sub(#id + 6), row) end
  end
  recover_escrow(id)
  tell_ended(id, a.session)
  arrivals[id] = nil
end

msix.timer.every(200, function()
  local t = now()
  for id, a in pairs(arrivals) do if t >= a.at then return arrive(id, a) end end
  for _, key in ipairs(due_order) do
    local d = dues[key]
    if t >= d.at then
      d.at = t + RETRY_MS
      return pay_due(key, d)
    end
  end
  for id, at in pairs(late) do
    if t >= at then
      late[id] = t + RETRY_MS
      local ok, ledger = pcall(load_ledger, id)
      if not session_of[id] or (ok and not ledger.pending) then late[id] = nil
      elseif ok then settle_or_later(id, ledger) end
      return
    end
  end
  for id, at in pairs(escrow_due) do
    if t >= at then
      escrow_due[id] = t + RETRY_MS
      recover_escrow(id)
      if not session_of[id] or next(load_escrow(id).stakes) == nil then escrow_due[id] = nil end
      return
    end
  end
end)

msix.exports.define("list", function()
  local out = {}
  for _, inst in pairs(instances) do out[#out + 1] = describe(inst) end
  return out
end, allow)

-- ---- players --------------------------------------------------------------------------
msix.commands.register("activities", "activities <session>: activities you can join", function(args)
  local id = find_character(args[1])
  local out = {}
  local scope = scope_of(id)
  for _, inst in pairs(instances) do
    local direct = types[inst.type] == nil or types[inst.type].direct_join
    if scope and (not inst.scope or inst.scope == scope) and (((inst.state == "open" or inst.state == "lobby") and direct and (not inst.invite_only or inst.invited[id])) or member_of[id] == inst.id) then
      out[#out + 1] = describe(inst, id)
    end
  end
  table.sort(out, function(a, b) return a.instance_id < b.instance_id end)
  return {instances = out}
end)
msix.commands.register("activity-join", "activity-join <session> <instance_id>", function(args)
  local inst = get(args[2])
  -- A type with its own join step (a table, a course, a mission lobby) is entered only there: a copied instance id
  -- must not skip that resource's checks or take a seat it does not know about.
  if types[inst.type] and not types[inst.type].direct_join then
    error("not-permitted: join " .. inst.name .. " where it is played", 0)
  end
  return join(inst, args[1])
end)
msix.commands.register("activity-leave", "activity-leave <session>", function(args)
  local id = find_character(args[1])
  if not leave(id, "left") then error("not-found: you are not in an activity", 0) end
  return {left = true}
end)
msix.commands.register("activity-invite", "activity-invite <session> <player session>", function(args)
  local id = find_character(args[1])
  local inst = member_of[id] and instances[member_of[id]]
  if not inst or (inst.state ~= "open" and inst.state ~= "lobby") then error("not-found: you are not in a lobby", 0) end
  local target = find_character(args[2])
  if inst.scope ~= scope_of(id) or inst.scope ~= scope_of(target) then error("not-found: player is in another session", 0) end
  inst.invited[target] = true
  notify(args[2], "Invitation: ~y~" .. inst.name .. "~s~")
  return {invited = true}
end)

msix.on("session.character_activated", function(e)
  local old = session_of[e.character_id]
  if old and old ~= e.session and char_of[old] == e.character_id then char_of[old] = nil end
  session_of[e.character_id], char_of[e.session] = e.session, e.character_id
  -- A resumed connection (a new session id) takes over the place its character kept (keep_seat_on_suspend).
  local inst = member_of[e.character_id] and instances[member_of[e.character_id]]
  local p = inst and inst.participants[e.character_id]
  if p and p.status ~= "left" then
    local was = p.suspended
    p.session, p.suspended = e.session, nil
    if was then
      event("online.activity.resumed", inst, {character_id = e.character_id, session = e.session, previous = old})
      if inst.state == "lobby" then lobby_event(inst) end
    end
  end
  arrivals[e.character_id] = {session = e.session, at = 0, tries = 0}
  arrive(e.character_id, arrivals[e.character_id])
end)
local function disconnected(e)
  local id = e.character_id or char_of[e.session]
  if id then leave(id, "disconnected") end
  if e.session then char_of[e.session] = nil end
end
msix.on("session.character_deactivated", disconnected)
-- A dropped connection: types that keep seats hold the place until the reconnect grace ends (session.closed).
msix.on("session.suspended", function(e)
  local id = e.character_id or char_of[e.session]
  local inst = id and member_of[id] and instances[member_of[id]]
  local p = inst and inst.participants[id]
  if p and p.status == "joined" and keeps_seat(inst) and inst.state ~= "completed" and inst.state ~= "cancelled" then
    p.suspended = now()
    return
  end
  disconnected(e)
end)
msix.on("session.closed", disconnected)
