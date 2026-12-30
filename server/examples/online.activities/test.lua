-- Tests of online.activities: sixm-server --test-resource server/examples/online.activities
-- (or lua5.4 sdk/lua/sixm_test.lua server/examples/online.activities).

local function setup(s)
  local data = {}
  s:dependency("gameplay.characters", {exports = {character_of = function(session) return ({s1 = "c1", s2 = "c2"})[session] end}})
  s:dependency("online.progression", {exports = {
    grant = function(_, rp) return {awarded = rp} end,
    record = function() return true end,
    profile = function() return {progression = true, rank = 1} end,
  }})
  s:stub("characters.data.get", function(q) return data[q.character_id .. "/" .. q.key] end, "characters.data")
  s:stub("characters.data.set", function(q) data[q.character_id .. "/" .. q.key] = q.value; return true end, "characters.data")
  s:stub("economy.grant", function() return true end, "economy.admin")
  s:stub("session.get", function(q) return {display_name = "Player " .. q.session} end, "sessions.read")
  s:stub("instances.of", function() return {instance = "w1"} end, "instances.read")
  s:player({session = "s1", character_id = "c1"})
  s:player({session = "s2", character_id = "c2"})
  s:start()
  s:export("register_type", {id = "race.foot", lobby_ms = 1000, countdown_s = 0})
  local iid = s:export("create", "race.foot", {name = "Test", key = "t1", rewards = {cash = {100, 50}, rp = {10, 5}}})
  s:export("join", iid, "s1")
  s:export("join", iid, "s2")
  s:advance(1500)  -- the lobby ends, the countdown (0 s) starts the activity
  return iid
end

local function emitted(s, name)
  local out = {}
  for _, e in ipairs(s.emitted) do if e.name == name then out[#out + 1] = e.payload end end
  return out
end

test("an activity starts after its lobby", function(s)
  setup(s)
  test.eq(#emitted(s, "online.activity.started"), 1)
end)

test("a finisher can leave while the others still race (their race screen closes)", function(s)
  local iid = setup(s)
  local r = s:export("finish", iid, "c1", {time_ms = 5000})
  test.eq(r.position, 1)
  test.eq(s:command("activity-leave", {"s1"}), {left = true})
  local left = emitted(s, "online.activity.left")
  test.eq(#left, 1)
  test.eq({left[1].session, left[1].was, left[1].reason}, {"s1", "finished", "left"})
  test.fails(function() s:command("activity-leave", {"s1"}) end, "not-found", "only once")
  test.eq(s:export("instance", iid).state, "active", "the others still race")
  -- The reward is not changed by leaving.
  test.eq(s:export("complete", iid, "finished").results[1].cash, 100)
end)

test("leaving an ended activity after finishing is refused", function(s)
  local iid = setup(s)
  s:export("finish", iid, "c1", {time_ms = 5000})
  s:export("finish", iid, "c2", {time_ms = 6000})
  test.eq(s:export("instance", iid).state, "completed")
  test.fails(function() s:command("activity-leave", {"s1"}) end, "not-found")
end)

-- online.missions (co-op): its own ready step starts the lobby early, and it decides each player's reward.
local function coop(s, granted)
  local data = {}
  s:dependency("gameplay.characters", {exports = {character_of = function(session) return ({s1 = "c1", s2 = "c2"})[session] end}})
  s:dependency("online.progression", {exports = {
    grant = function(_, rp) granted.rp[#granted.rp + 1] = rp; return {awarded = rp} end,
    record = function() return true end,
    profile = function() return {progression = true, rank = 1} end,
  }})
  s:stub("characters.data.get", function(q) return data[q.character_id .. "/" .. q.key] end, "characters.data")
  s:stub("characters.data.set", function(q) data[q.character_id .. "/" .. q.key] = q.value; return true end, "characters.data")
  s:stub("economy.grant", function(q) granted.cash[#granted.cash + 1] = {amount = q.amount, key = q.request_key}; return true end, "economy.admin")
  s:stub("session.get", function(q) return {display_name = "Player " .. q.session} end, "sessions.read")
  s:stub("instances.of", function() return {instance = "w1"} end, "instances.read")
  s:player({session = "s1", character_id = "c1"})
  s:player({session = "s2", character_id = "c2"})
  s:start()
  s:export("register_type", {id = "mission.coop", lobby_ms = 60000, countdown_s = 0})
  local iid = s:export("create", "mission.coop", {name = "Coop", key = "m1", min_players = 2, rewards = {}})
  s:export("join", iid, "s1")
  return iid
end

test("start: a lobby with min_players goes to its countdown at once", function(s)
  local iid = coop(s, {cash = {}, rp = {}})
  test.fails(function() s:export("start", iid) end, "not-enough", "one of two players")
  s:export("join", iid, "s2")
  test.eq(s:export("start", iid), true)
  s:advance(400)
  test.eq(#emitted(s, "online.activity.started"), 1, "started long before the 60 s lobby ended")
  test.fails(function() s:export("start", iid) end, "invalid", "only from the lobby")
end)

test("finish with cash and rp pays that share once, capped, with the run's request key", function(s)
  local granted = {cash = {}, rp = {}}
  local iid = coop(s, granted)
  s:export("join", iid, "s2")
  s:export("start", iid)
  s:advance(400)
  local r = s:export("finish", iid, "c1", {time_ms = 1000, cash = 3000, rp = 450})
  test.eq({r.cash, r.rp}, {3000, 450})
  test.eq(granted.cash[1].amount, 300000, "in cents")
  test.eq(granted.cash[1].key, "activity:" .. iid .. ":c1")
  local again = s:export("finish", iid, "c1", {time_ms = 1000, cash = 3000, rp = 450})
  test.eq({again.duplicate, again.cash, #granted.cash}, {true, 0, 1}, "a repeated finish pays nothing")
  r = s:export("finish", iid, "c2", {time_ms = 1000, cash = 999999, rp = 0})
  test.eq(r.cash, 25000, "capped by max_cash_reward")
  test.eq(#granted.rp, 1, "no RP grant of zero")
  test.eq(s:export("instance", iid).state, "completed")
end)

test("start_when_full = false: a full lobby waits for start()", function(s)
  local iid = coop(s, {cash = {}, rp = {}})
  local held = s:export("create", "mission.coop", {name = "Held", key = "m2", max_players = 1, min_players = 1, start_when_full = false})
  s:export("leave", "s1", "left")
  s:export("join", held, "s1")
  s:advance(1000)
  test.eq(s:export("instance", held).state, "lobby", "full, still in its lobby")
  s:export("start", held)
  s:advance(400)
  test.eq(s:export("instance", held).state, "active")
  test.ok(iid, "the first lobby is unaffected")
end)

-- ---- audit 0.2.40 S6: a type with its own join step cannot be entered by instance id --------------------------------
local function owned(s, def, scope_of)
  local data, granted = {}, {cash = {}}
  s:dependency("gameplay.characters", {exports = {character_of = function(session)
    return ({s1 = "c1", s2 = "c2", s3 = "c3", s1b = "c1"})[session] end}})
  s:dependency("online.progression", {exports = {
    grant = function(_, rp) return {awarded = rp} end,
    record = function() return true end,
    profile = function() return {progression = true, rank = 1} end,
  }})
  s:stub("characters.data.get", function(q) return data[q.character_id .. "/" .. q.key] end, "characters.data")
  s:stub("characters.data.set", function(q) data[q.character_id .. "/" .. q.key] = q.value; return true end, "characters.data")
  s:stub("economy.grant", function(q) granted.cash[#granted.cash + 1] = {amount = q.amount, key = q.request_key, id = q.character_id}; return true end, "economy.admin")
  s:stub("session.get", function(q) return {display_name = "Player " .. q.session} end, "sessions.read")
  s:stub("instances.of", function(q) return {instance = scope_of and scope_of(q.character_id) or "w1"} end, "instances.read")
  for _, id in ipairs({"s1", "s2", "s3"}) do s:player({session = id, character_id = "c" .. id:sub(2)}) end
  s:start()
  def.lobby_ms, def.countdown_s, def.min_players, def.max_players = 300000, 0, 2, 2
  s:export("register_type", def)
  return granted
end

test("S6: activity-join cannot enter a type that joins through its own resource", function(s)
  owned(s, {id = "pool", direct_join = false})
  local iid = s:export("create", "pool", {name = "Pool", key = "bar", max_players = 2, min_players = 2})
  s:export("join", iid, "s1")  -- the owner resource seats the first player after its own checks
  test.fails(function() s:command("activity-join", {"s3", iid}) end, "not-permitted", "a copied instance id is refused")
  test.eq(s:export("instance", iid).players, 1, "the griefer took no seat")
  test.eq(s:command("activities", {"s3"}).instances, {}, "not offered to others")
  test.eq(#s:command("activities", {"s1"}).instances, 1, "still shown to its member")
  s:export("join", iid, "s2")  -- the real opponent, through the owner resource
  test.eq(s:export("instance", iid).players, 2)
end)

test("S6: a type without the flag is still joined by id (races)", function(s)
  owned(s, {id = "race.foot"})
  local iid = s:export("create", "race.foot", {name = "Race", key = "r1"})
  test.eq(s:command("activity-join", {"s1", iid}).players, 1)
  test.eq(s:command("activities", {"s2"}).instances[1].direct_join, true)
end)

-- ---- audit 0.2.40 S7: a dropped connection keeps the seat and the payout -----------------------------------------
local function seated(s, scopes)
  local granted = owned(s, {id = "pool", direct_join = false, keep_seat_on_suspend = true},
                        function(id) return scopes[id] == nil and "w1" or scopes[id] or nil end)
  local iid = s:export("create", "pool", {name = "Pool", key = "bar", max_players = 2, min_players = 2})
  s:export("join", iid, "s1")
  s:export("join", iid, "s2")
  s:advance(400)
  test.eq(s:export("instance", iid).state, "active")
  return iid, granted
end

test("S7: a participant who reconnects within the grace keeps the seat and is paid", function(s)
  local scopes = {}
  local iid, granted = seated(s, scopes)
  scopes.c1 = false  -- suspended: the server forgets the character's session instance
  s:emit("session.suspended", {session = "s1", character_id = "c1"})
  s:advance(1000)
  test.eq(#emitted(s, "online.activity.left"), 0, "the suspension is not a leave")
  test.eq(s:export("instance", iid).state, "active")
  -- The reconnect: a new session id for the same character.
  scopes.c1 = nil
  s:player({session = "s1b", character_id = "c1"})
  s:emit("session.character_activated", {session = "s1b", character_id = "c1"})
  test.eq(emitted(s, "online.activity.resumed")[1].session, "s1b")
  local r = s:export("finish", iid, "c1", {cash = 250, rp = 40})
  test.eq({r.position, r.cash, r.duplicate}, {1, 250, false})
  test.eq(granted.cash[1], {amount = 25000, key = "activity:" .. iid .. ":c1", id = "c1"})
  test.eq(s:command("activity-leave", {"s1b"}), {left = true}, "the new session is the participant's now")
end)

test("S7: the result is paid even while the winner is still away", function(s)
  local scopes = {}
  local iid, granted = seated(s, scopes)
  scopes.c1, scopes.c2 = false, false
  s:emit("session.suspended", {session = "s1", character_id = "c1"})
  s:emit("session.suspended", {session = "s2", character_id = "c2"})
  s:advance(1000)
  test.eq(s:export("instance", iid).state, "active", "both away: not cancelled")
  local r = s:export("finish", iid, "c2", {cash = 250, rp = 40})
  test.eq({r.cash, #granted.cash}, {250, 1}, "decided while away: still paid")
end)

test("S7: a participant who does not come back leaves when the grace ends", function(s)
  local scopes = {}
  local iid = seated(s, scopes)
  scopes.c1 = false
  s:emit("session.suspended", {session = "s1", character_id = "c1"})
  s:emit("session.closed", {session = "s1", reason = "expired"})
  local left = emitted(s, "online.activity.left")
  test.eq({#left, left[1].character_id, left[1].reason}, {1, "c1", "disconnected"})
  test.fails(function() s:export("finish", iid, "c1", {cash = 250}) end, "invalid")
end)

test("S7: without keep_seat_on_suspend a suspension still leaves (races)", function(s)
  local iid = setup(s)
  s:emit("session.suspended", {session = "s1", character_id = "c1"})
  test.eq(emitted(s, "online.activity.left")[1].reason, "disconnected")
  test.eq(s:export("instance", iid).players, 1)
end)

test("M7: a shared place is recorded as that place", function(s)
  local iid = setup(s)
  s:export("finish", iid, "c1", {time_ms = 1000, cash = 600, place = 1})
  local r = s:export("finish", iid, "c2", {time_ms = 1000, cash = 600, place = 1})
  test.eq({r.position, r.cash}, {1, 600}, "both first")
end)

test("activity_of: the activity a character is in, for type resources (online.pool's auto-start)", function(s)
  local iid = setup(s)
  test.eq({s:export("activity_of", "c1"), s:export("activity_of", "c2")}, {iid, iid})
  test.eq(s:export("activity_of", "c9"), nil)
  test.eq(s:export("activity_of", 5), nil, "not a character id")
  s:command("activity-leave", {"s1"})
  test.eq(s:export("activity_of", "c1"), nil, "left")
end)

local T  -- the street type's token (register_type)
-- ---- stakes (1.4) ----------------------------------------------------------------------------------------------------
-- A bank of two players with $5000 each; takes and grants keep request keys idempotent, as the economy service does.
local function bank(s, opts)
  local data, money, keys, log = {}, {c1 = 5000 * 100, c2 = 5000 * 100}, {}, {}
  s:dependency("gameplay.characters", {exports = {character_of = function(session) return ({s1 = "c1", s2 = "c2"})[session] end}})
  s:dependency("online.progression", {exports = {grant = function(_, rp) return {awarded = rp} end, record = function() return true end,
                                                 profile = function() return {progression = true, rank = 1} end}})
  s:stub("characters.data.get", function(q) return data[q.character_id .. "/" .. q.key] end, "characters.data")
  s:stub("characters.data.set", function(q) data[q.character_id .. "/" .. q.key] = q.value; return true end, "characters.data")
  s:stub("economy.take", function(q)
    if keys[q.request_key] then return true end
    if (opts or {}).fail_take == q.character_id then error("failed: the take did not go through", 0) end
    if money[q.character_id] < q.amount then error("insufficient-funds: not enough cash", 0) end
    money[q.character_id] = money[q.character_id] - q.amount
    keys[q.request_key] = true
    log[#log + 1] = "take " .. q.character_id .. " " .. q.amount // 100 .. " " .. q.request_key
    return true
  end, "economy.admin")
  s:stub("economy.grant", function(q)
    if keys[q.request_key] then return true end
    if (opts or {}).grant_fails and opts.grant_fails.on then error("failed: balance limit", 0) end
    money[q.character_id] = money[q.character_id] + q.amount
    keys[q.request_key] = true
    log[#log + 1] = "grant " .. q.character_id .. " " .. q.amount // 100 .. " " .. q.request_key
    return true
  end, "economy.admin")
  s:stub("session.get", function(q) return {display_name = "Player " .. q.session} end, "sessions.read")
  s:stub("instances.of", function() return {instance = "w1"} end, "instances.read")
  s:player({session = "s1", character_id = "c1"})
  s:player({session = "s2", character_id = "c2"})
  if (opts or {}).config then s:config(opts.config) end
  s:start()
  local token = s:export("register_type", {id = "street", lobby_ms = 60000, countdown_s = 0, min_players = 2, max_players = 2, direct_join = false})
  T = token
  local iid = s:export("create", "street", {name = "Street race", key = "s1"})
  s:export("join", iid, "s1")
  s:export("join", iid, "s2")
  s:advance(400)
  return iid, money, log, data
end
local function cash(money, id) return money[id] // 100 end

test("stakes: both taken, the pot less the fee to the winner, once", function(s)
  local iid, money, log = bank(s)
  test.ok(s:export("stake", T, iid, "c1", 1000) and s:export("stake", T, iid, "c2", 1000), "both stakes taken")
  test.eq({cash(money, "c1"), cash(money, "c2")}, {4000, 4000}, "held out of both wallets")
  local r = s:export("settle_pot", T, iid, "c1", 5)
  test.eq({r.pot, r.fee, r.paid}, {2000, 100, 1900}, "a $2000 pot, $100 fee")
  test.eq({cash(money, "c1"), cash(money, "c2")}, {5900, 4000}, "the winner gains $900, the loser loses $1000")
  test.fails(function() s:export("settle_pot", T, iid, "c1", 5) end, "invalid", "a pot is paid once")
  s:export("complete", iid, "finished")
  test.eq({cash(money, "c1"), cash(money, "c2")}, {5900, 4000}, "completing pays nothing more")
end)

test("stakes: refunds, an uncovered stake, a forfeit, and completion with stakes held", function(s)
  local iid, money = bank(s)
  test.fails(function() s:export("stake", T, iid, "c1", 6000) end, "not-enough", "more than the wallet")
  test.eq(cash(money, "c1"), 5000, "nothing taken")
  test.fails(function() s:export("stake", T, iid, "c3", 100) end, "invalid", "not a participant")
  test.fails(function() s:export("stake", T, iid, "c1", 0) end, "invalid", "a stake is at least 1")
  s:export("stake", T, iid, "c1", 1000)
  test.fails(function() s:export("stake", T, iid, "c1", 1000) end, "already", "one stake per activity")
  s:export("stake", T, iid, "c2", 1000)
  test.eq(s:export("refund", T, iid, "c2"), 1000, "c2's stake back")
  test.eq(s:export("forfeit_stake", T, iid, "c1"), 1000, "c1's stake kept (the sink)")
  test.eq({cash(money, "c1"), cash(money, "c2")}, {4000, 5000}, "c1 lost $1000 to nobody; c2 is even")
  local iid2 = s:export("create", "street", {name = "Street race", key = "s2"})
  s:export("leave", "s1", "x"); s:export("leave", "s2", "x")
  s:export("join", iid2, "s1"); s:export("join", iid2, "s2")
  s:advance(400)
  s:export("stake", T, iid2, "c1", 500)
  s:export("stake", T, iid2, "c2", 500)
  s:export("complete", iid2, "cancelled")
  test.eq({cash(money, "c1"), cash(money, "c2")}, {4000, 5000}, "an instance that ends with stakes held refunds them")
end)

test("stakes: a crash between the take and the outcome is put right at the next login", function(s)
  local iid, money, log, data = bank(s)
  s:export("stake", T, iid, "c1", 1000)
  s:export("stake", T, iid, "c2", 1000)
  -- The server restarts mid-race: the instance is gone, the stakes are still recorded.
  local e = data["c2/escrow"]
  e.stakes["street-gone-1"] = e.stakes[iid]
  e.stakes[iid] = nil
  s:emit("session.character_activated", {session = "s2", character_id = "c2"})
  s:advance(200)
  test.eq(cash(money, "c2"), 5000, "a stake whose activity no longer runs comes back")
  test.eq(next(data["c2/escrow"].stakes), nil, "and is cleared")
  -- A stake recorded but never taken (a crash before the take): nothing is refunded.
  data["c2/escrow"].stakes["street-gone-2"] = {amount = 700, state = "taking", type = "street", currency = "USD"}
  s:emit("session.character_activated", {session = "s2", character_id = "c2"})
  s:advance(200)
  test.eq(cash(money, "c2"), 5000, "the take and its refund cancel out: no money from nowhere")
  -- A won pot recorded but not yet paid: paid at login, once.
  data["c2/escrow"].stakes["street-gone-3"] = {amount = 1000, state = "winning", pot = 1900, type = "street", currency = "USD"}
  s:emit("session.character_activated", {session = "s2", character_id = "c2"})
  s:emit("session.character_activated", {session = "s2", character_id = "c2"})
  s:advance(200)
  test.eq(cash(money, "c2"), 6900, "the pot is paid once")
end)

test("stakes: a crash in the middle of settling creates no money", function(s)
  local iid, money, log, data = bank(s)
  s:export("stake", T, iid, "c1", 1000)
  s:export("stake", T, iid, "c2", 1000)
  -- The decision is written, then the server stops before anyone's escrow changes: both entries still say "held".
  s:store_set("settled:" .. iid, {winner = "c1", pot = 1900})
  local e1, e2 = data["c1/escrow"], data["c2/escrow"]
  for _, e in ipairs({e1, e2}) do e.stakes["street-gone-9"] = e.stakes[iid]; e.stakes[iid] = nil end
  s:store_set("settled:street-gone-9", {winner = "c1", pot = 1900})
  s:emit("session.character_activated", {session = "s2", character_id = "c2"})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  s:advance(200)
  test.eq({cash(money, "c1"), cash(money, "c2")}, {5900, 4000}, "the loser's stake went into the pot; the winner is paid once")
end)

test("stakes: only the type's own token moves its money; a store that cannot be read refunds nothing", function(s)
  local iid, money, log, data = bank(s)
  test.fails(function() s:export("stake", "not-the-token", iid, "c1", 1000) end, "not-permitted", "another type's token")
  s:export("stake", T, iid, "c1", 1000)
  s:export("stake", T, iid, "c2", 1000)
  test.fails(function() s:export("forfeit_stake", nil, iid, "c1") end, "not-permitted", "no token")
  -- A decision exists, but the winner's escrow never got to 'winning' (a failed write): a refund pays the winner the pot
  -- from the decision and drops the loser's stake.
  s:store_set("settled:" .. iid, {winner = "c1", pot = 1900})
  s:export("refund", T, iid)
  test.eq({cash(money, "c1"), cash(money, "c2")}, {5900, 4000}, "the decided pot is paid, not refunded")
end)

test("stakes: a pot that fails after its decision is pending, paid at the next login", function(s)
  local gate = {on = false}
  local iid, money, log, data = bank(s, {grant_fails = gate})
  s:export("stake", T, iid, "c1", 1000)
  s:export("stake", T, iid, "c2", 1000)
  gate.on = true
  local r = s:export("settle_pot", T, iid, "c1", 5)
  test.ok(r.pending, "the pot is pending, not refunded")
  s:export("complete", iid, "finished")
  test.eq({cash(money, "c1"), cash(money, "c2")}, {4000, 4000}, "nothing came back to either yet")
  gate.on = false
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  s:emit("session.character_activated", {session = "s2", character_id = "c2"})
  s:advance(200)
  test.eq({cash(money, "c1"), cash(money, "c2")}, {5900, 4000}, "paid at the winner's login; the loser's stake stays in the pot")
end)

test("stakes: a split pays part of a stake to someone who staked nothing and gives the rest back, crash-safe", function(s)
  local iid, money, log, data = bank(s)
  s:export("stake", T, iid, "c1", 1000)  -- the passenger's most
  local r = s:export("settle_split", T, iid, "c1", "c2", 300, 5)
  test.eq({r.paid, r.fee, r.refunded}, {285, 15, 700}, "a $300 fare: $285 to the driver, $15 fee, $700 back")
  test.eq({cash(money, "c1"), cash(money, "c2")}, {4700, 5285}, "the passenger paid $300, the driver got $285")
  test.fails(function() s:export("settle_split", T, iid, "c1", "c2", 300, 5) end, "invalid", "once")
  -- A crash after the decision: both entries recovered at login, once.
  local iid2 = s:export("create", "street", {name = "Ride", key = "r2"})
  s:export("leave", "s1", "x"); s:export("leave", "s2", "x")
  s:export("join", iid2, "s1"); s:export("join", iid2, "s2")
  s:advance(400)
  s:export("stake", T, iid2, "c1", 1000)
  s:store_set("settled:" .. iid2, {winner = "c2", pot = 190, refund_to = "c1", refund = 800})
  local e = data["c1/escrow"]
  e.stakes["ride-gone"] = e.stakes[iid2]; e.stakes[iid2] = nil
  s:store_set("settled:ride-gone", {winner = "c2", pot = 190, refund_to = "c1", refund = 800})
  data["c2/escrow"] = {schema = 1, stakes = {["ride-gone"] = {amount = 0, state = "winning", pot = 190, type = "street", currency = "USD"}}}
  for _ = 1, 2 do
    s:emit("session.character_activated", {session = "s1", character_id = "c1"})
    s:emit("session.character_activated", {session = "s2", character_id = "c2"})
  end
  s:advance(200)
  test.eq({cash(money, "c1"), cash(money, "c2")}, {4700 - 1000 + 800, 5285 + 190}, "the change back and the fare paid, once each")
end)

test("stakes: a split whose payee entry was never written still pays the payee, from the payer's side", function(s)
  local iid, money, log, data = bank(s)
  s:export("stake", T, iid, "c1", 1000)
  local e = data["c1/escrow"]
  e.stakes["ride-x"] = e.stakes[iid]; e.stakes[iid] = nil
  s:store_set("settled:ride-x", {winner = "c2", pot = 285, refund_to = "c1", refund = 700})  -- the crash: no c2 entry
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  s:advance(200)
  test.eq({cash(money, "c1"), cash(money, "c2")}, {4700, 5285}, "the change back and the fare to the driver, once each")
end)

test("limits: what an account may win from other players in a day", function(s)
  local iid, money = bank(s, {config = {limits = {received_daily = 1500}}})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  s:export("stake", T, iid, "c1", 1000)
  s:export("stake", T, iid, "c2", 1000)
  s:export("settle_pot", T, iid, "c1", 5)  -- c1 wins $900 from c2
  test.eq(cash(money, "c1"), 5900, "the first pot is paid")
  local iid2 = s:export("create", "street", {name = "Street race", key = "s2"})
  s:export("leave", "s1", "x"); s:export("leave", "s2", "x")
  s:export("join", iid2, "s1"); s:export("join", iid2, "s2")
  s:advance(400)
  s:export("stake", T, iid2, "c1", 1000)
  s:export("stake", T, iid2, "c2", 1000)
  test.fails(function() s:export("settle_pot", T, iid2, "c1", 5) end, "limit", "another $900 would pass $1500 today")
  s:export("refund", T, iid2)
  test.eq({cash(money, "c1"), cash(money, "c2")}, {5900, 4000}, "the caller gives the stakes back; nothing moved")
end)

test("limits: what activities may pay an account in a day", function(s)
  local data, granted = {}, {}
  s:dependency("gameplay.characters", {exports = {character_of = function(session) return ({s1 = "c1"})[session] end}})
  s:dependency("online.progression", {exports = {grant = function(_, rp) return {awarded = rp} end, record = function() return true end,
                                                 profile = function() return {progression = true, rank = 1} end}})
  s:stub("characters.data.get", function(q) return data[q.character_id .. "/" .. q.key] end, "characters.data")
  s:stub("characters.data.set", function(q) data[q.character_id .. "/" .. q.key] = q.value; return true end, "characters.data")
  s:stub("economy.grant", function(q) granted[#granted + 1] = q.amount // 100; return true end, "economy.admin")
  s:stub("session.get", function(q) return {display_name = "P", account_id = "acct-1"} end, "sessions.read")
  s:stub("instances.of", function() return {instance = "w1"} end, "instances.read")
  s:player({session = "s1", character_id = "c1"})
  s:config({limits = {created_daily = 1500}})
  s:start()
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  s:export("register_type", {id = "taxi", lobby_ms = 0, countdown_s = 0, min_players = 1, max_players = 1, direct_join = false})
  for n = 1, 2 do
    local iid = s:export("create", "taxi", {name = "Fare", key = "f" .. n})
    s:export("join", iid, "s1")
    s:advance(600)
    s:export("finish", iid, "c1", {cash = 1000, rp = 0})
  end
  test.eq(granted, {1000, 500}, "$1000, then only the $500 left of the $1500 day")
end)

-- ---- 12-24: limits of one kind, the same group again and again, and what a restart leaves -------------------------
local function races(s, config, shared)
  local W = shared or {data = {}, paid = {}, keys = {}}
  s:dependency("gameplay.characters", {exports = {character_of = function(session) return "c" .. session:sub(2) end}})
  s:dependency("online.progression", {exports = {grant = function(_, rp) return {awarded = rp} end, record = function() return true end,
                                                 profile = function() return {progression = true, rank = 1} end}})
  s:stub("characters.data.get", function(q) return W.data[q.character_id .. "/" .. q.key] end, "characters.data")
  s:stub("characters.data.set", function(q) W.data[q.character_id .. "/" .. q.key] = q.value; return true end, "characters.data")
  s:stub("economy.grant", function(q)
    if W.down then error("unavailable: economy down", 0) end
    if W.keys[q.request_key] then return {replayed = true} end
    W.keys[q.request_key] = true
    W.paid[q.character_id] = (W.paid[q.character_id] or 0) + q.amount // 100
    return true
  end, "economy.admin")
  s:stub("session.get", function(q) return {display_name = "P", account_id = "acct-" .. q.session} end, "sessions.read")
  s:stub("instances.of", function() return {instance = "w1"} end, "instances.read")
  for n = 1, 5 do s:player({session = "s" .. n, character_id = "c" .. n}) end
  s:config({limits = {types = {race = config or {}}}, restart_note = {"race"}})
  s:start()
  s:export("register_type", {id = "race.foot", lobby_ms = 0, countdown_s = 0, min_players = 1, max_players = 8})
  s:export("register_type", {id = "race.vehicle", lobby_ms = 0, countdown_s = 0, min_players = 1, max_players = 8})
  -- One race of these players, finished in this order for these prizes.
  function W.race(sessions, cash, type_id)
    local iid = s:export("create", type_id or "race.vehicle", {name = "Dash", key = "d", rewards = {cash = cash}})
    for _, session in ipairs(sessions) do s:export("join", iid, session) end
    s:advance(600)
    local out = {}
    for i, session in ipairs(sessions) do out[i] = s:export("finish", iid, "c" .. session:sub(2), {time_ms = 1000 * i}).cash end
    return out
  end
  function W.told(session, text)
    local n = 0
    for _, m in ipairs(s:messages({to = session, name = "online.notify"})) do if m.data.text:find(text, 1, true) then n = n + 1 end end
    return n
  end
  return W
end

test("limits.types: an hour and a day of race money per player, foot and car together; the rest of the last prize is cut", function(s)
  local W = races(s, {hourly = 10000, daily = 12000, label = "race"})
  test.eq(W.race({"s1", "s2"}, {6000, 500})[1], 6000)
  test.eq(W.race({"s1", "s3"}, {6000, 500}, "race.foot"), {4000, 500}, "only what is left of the hour; the other player has their own")
  test.eq(W.told("s1", "earned your race money for this hour"), 1)
  test.eq(W.race({"s1", "s4"}, {6000, 500}), {0, 500}, "the hour is full: the race itself goes on")
  s:store_set("earned.race:" .. os.date("!%Y%m%d%H") .. ":acct-s1", 0)  -- the next hour
  test.eq(W.race({"s1", "s5"}, {6000, 500})[1], 2000, "the day's limit")
  test.eq(W.told("s1", "earned your race money for today"), 1)
  test.eq(W.paid.c1, 12000)
end)

test("limits.types: the same small group again and again earns less; others, and a big group, do not", function(s)
  local W = races(s, {group_max = 2, group_full = 2, group_step_percent = 25, group_least_percent = 25, label = "race"})
  local got = {}
  for n = 1, 6 do
    local order = n % 2 == 0 and {"s1", "s2"} or {"s2", "s1"}  -- taking turns to win is the same group
    got[n] = W.race(order, {1000, 400})[1]
  end
  test.eq(got, {1000, 1000, 750, 500, 250, 250})
  test.eq(W.told("s1", "Same race group again: 75% of the money"), 1)
  test.eq(W.race({"s1", "s3"}, {1000, 400}), {1000, 400}, "another rival: in full")
  for _ = 1, 4 do test.eq(W.race({"s1", "s2", "s3"}, {1000, 400, 100}), {1000, 400, 100}, "three are more than group_max") end
end)

test("a payout tried again never uses the limit twice, and arrives by itself", function(s)
  local W = races(s, {hourly = 10000, label = "race"})
  W.down = true
  local iid = s:export("create", "race.vehicle", {name = "Dash", key = "d", rewards = {cash = {6000}}})
  s:export("join", iid, "s1"); s:advance(600)
  for _ = 1, 3 do test.fails(function() s:export("finish", iid, "c1", {time_ms = 1}) end, "economy down") end
  s:export("complete", iid, "finished")
  test.eq(s:export("activity_of", "c1"), nil, "nobody is stuck in a race whose payout waits")
  W.down = false
  s:advance(11000)
  test.eq(W.paid.c1, 6000)
  s:advance(30000)
  test.eq(W.paid.c1, 6000, "once")
  test.eq(s:store_get("earned.race:" .. os.date("!%Y%m%d%H") .. ":acct-s1"), 6000)
end)

test("restart: a finished race that was not paid is paid once at the next login", function(s)
  local W = races(s)
  W.data["c1/ledger"] = {schema = 1, entries = {}, order = {}, pending = {instance = "racevehicle-old-1", at = 1, type = "race.vehicle",
    key = "d", position = 1, status = "finished", currency = "USD", cash = 5000, rp = 0, time_ms = 9}}
  s:store_set("running:c1", {boot = "old", name = "Dash", instance = "racevehicle-old-1"})
  W.down = true
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  test.eq(W.paid.c1, nil)
  W.down = false
  s:advance(11000)
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  s:advance(11000)
  test.eq(W.paid.c1, 5000)
end)

test("restart: who was in a running race is told once that it ended; who finished or left it is not", function(s)
  local W = races(s)
  for n = 1, 3 do s:emit("session.character_activated", {session = "s" .. n, character_id = "c" .. n}) end
  local iid = s:export("create", "race.vehicle", {name = "Dash", key = "d", rewards = {cash = {10}}})
  for n = 1, 3 do s:export("join", iid, "s" .. n) end
  s:advance(600)
  test.eq(s:store_get("running:c1").name, "Dash")
  s:export("finish", iid, "c2", {time_ms = 1})
  s:export("leave", "s3", "left")
  test.eq({s:store_get("running:c2"), s:store_get("running:c3")}, {}, "finished, left")
  s:emit("session.closed", {session = "s1", character_id = "c1"})
  local note = s:store_get("running:c1")
  test.ok(note, "a lost connection may be the server stopping: the note stays")
  s:emit("session.character_activated", {session = "s1", character_id = "c1"}); s:advance(6000)
  test.eq(W.told("s1", "the server restarted"), 0, "it was not")
  note.boot = "old"
  s:store_set("running:c1", note)
  s:emit("session.character_activated", {session = "s1", character_id = "c1"}); s:advance(6000)
  s:emit("session.character_activated", {session = "s1", character_id = "c1"}); s:advance(6000)
  test.eq(W.told("s1", "~y~Dash~s~ ended without pay: the server restarted"), 1)
end)

-- ---- 12-24: one payment a turn, and the server may cut a call off anywhere (its time limit) --------------------------
local function group(s, W)
  local iid = s:export("create", "race.vehicle", {name = "Dash", key = "d", rewards = {}})
  for n = 1, 3 do s:emit("session.character_activated", {session = "s" .. n, character_id = "c" .. n}); s:export("join", iid, "s" .. n) end
  s:advance(600)
  local list = {}
  for n = 1, 3 do list[n] = {character_id = "c" .. n, time_ms = 10, cash = 1000 * n, rp = 5} end
  return iid, list
end
local function ended(s) local out = {} for _, e in ipairs(s.emitted) do if e.name == "online.activity.ended" then out[#out + 1] = e.payload end end return out end

test("finish_all: written down at once, paid one a turn, then the end with what was paid", function(s)
  local W = races(s)
  local iid, list = group(s, W)
  test.eq(s:export("finish_all", iid, list), true)
  test.eq({s:store_get("due:c1:" .. iid).cash, s:store_get("due:c3:" .. iid).cash, W.paid.c1}, {1000, 3000})
  s:advance(200); test.eq({W.paid.c1, W.paid.c2}, {1000}, "one a turn")
  s:advance(200); test.eq({W.paid.c1, W.paid.c2, W.paid.c3}, {1000, 2000})
  test.eq(s:export("complete", iid, "cancelled").pending, true, "it does not end before all are paid")
  s:advance(600)
  local e = ended(s)
  test.eq({#e, e[1].reason, #e[1].results, e[1].results[3].cash}, {1, "finished", 3, 3000})
  test.eq({s:store_get("due:c1:" .. iid), s:export("activity_of", "c1")}, {})
  test.fails(function() s:export("finish_all", iid, list) end, "not running")
end)

for _, c in ipairs({{"store.set_many", 2}, {"economy.grant", 1}, {"economy.grant", 2}, {"online.progression.grant", 2}, {"characters.data.set", 1},
                    {"characters.data.set", 2}, {"characters.data.set", 4}, {"store.delete", 1}}) do
  test("finish_all cut off at " .. c[1] .. " " .. c[2] .. ": everybody once, nobody stuck", function(s)
    local W = races(s)
    local iid, list = group(s, W)
    s:cut(c[1], c[1] == "store.set_many" and 1 or c[2])
    if not pcall(s.export, s, "finish_all", iid, list) then s:export("finish_all", iid, list) end  -- the caller asks again
    s:advance(15000)
    test.eq(W.paid, {c1 = 1000, c2 = 2000, c3 = 3000})
    test.eq(#ended(s), 1)
    for n = 1, 3 do test.eq(s:export("activity_of", "c" .. n), nil) end
  end)
  if c[1] ~= "store.set_many" then
    test("finish cut off at " .. c[1] .. " " .. c[2] .. ": paid once without being asked again, and the activity ends", function(s)
      local W = races(s)
      local iid, list = group(s, W)
      s:cut(c[1], c[2])
      for n = 1, 3 do pcall(s.export, s, "finish", iid, "c" .. n, list[n]) end
      s:advance(15000)
      test.eq(W.paid, {c1 = 1000, c2 = 2000, c3 = 3000})
      test.eq(#ended(s), 1)
      for n = 1, 3 do test.eq(s:export("activity_of", "c" .. n), nil) end
    end)
  end
end

test("finish_all, then the server stops: paid at the next login, once, and no word of an activity without pay", function(s)
  local W = races(s)
  s:store_set("due:c1:racevehicle-old-7", {type = "race.vehicle", key = "d", position = 1, time_ms = 9, cash = 700, rp = 0})
  s:store_set("running:c1", {boot = "old", name = "Dash", instance = "racevehicle-old-7"})
  for _ = 1, 2 do
    s:emit("session.character_activated", {session = "s1", character_id = "c1"})
    s:advance(8000)
  end
  test.eq({W.paid.c1, W.told("s1", "without pay")}, {700, 0})
  test.eq(s:store_get("due:c1:racevehicle-old-7"), nil)
end)

for _, c in ipairs({{"characters.data.set", 1}, {"characters.data.set", 2}, {"economy.grant", 1}, {"store.set", 1}}) do
  test("a pot cut off at " .. c[1] .. " " .. c[2] .. ": the winner has it once, without a new login", function(s)
    local iid, money = bank(s)
    for n = 1, 2 do s:emit("session.character_activated", {session = "s" .. n, character_id = "c" .. n}) end
    s:export("stake", T, iid, "c1", 1000); s:export("stake", T, iid, "c2", 1000)
    s:cut(c[1], c[2])
    test.fails(function() s:export("settle_pot", T, iid, "c1", 5) end, "time limit")
    local r = s:export("settle_pot", T, iid, "c1", 5)  -- the caller asks again
    test.eq(r.paid, 1900)
    s:advance(15000)
    test.eq({cash(money, "c1"), cash(money, "c2")}, {5900, 4000})
    test.eq(s:export("activity_of", "c1"), nil, "nobody asked for the end: it ends anyway")
  end)
end

test("a stake cut off after it was taken goes back when nothing comes of it", function(s)
  local iid, money = bank(s)
  for n = 1, 2 do s:emit("session.character_activated", {session = "s" .. n, character_id = "c" .. n}) end
  s:cut("economy.take")
  test.fails(function() s:export("stake", T, iid, "c1", 1000) end, "time limit")
  test.eq(cash(money, "c1"), 4000)
  s:export("complete", iid, "cancelled")
  s:advance(15000)
  test.eq(cash(money, "c1"), 5000)
end)
