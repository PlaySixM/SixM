-- Tests of online.perks: sixm-server --test-resource server/examples/online.perks
-- The clock is the test's own: DAY is a UTC midnight, `at` moves it.
local DAY = 1800000000 - 1800000000 % 86400
local HOUR = 3600
local clock = DAY
local real = os.time
os.time = function(t) if t then return real(t) end return clock end

local function setup(s, config, perks)
  local w = {perks = perks or {}, cash = {}, paid = {}, tries = 0, accounts = {}}
  clock = DAY + 12 * HOUR
  s:stub("players.perks", function(q) return w.perks[q.session] or {} end, "sixm.players.perks")
  s:stub("session.get", function(q) return {display_name = q.session, account_id = w.accounts[q.session] or ("acct-" .. q.session)} end, "sessions.read")
  s:stub("session.list", function() return w.list or {} end, "sessions.read")
  s:stub("economy.grant", function(q)
    w.tries = w.tries + 1
    if w.refuse then error(w.refuse, 0) end
    test.eq({q.currency, q.kind, q.reason}, {"USD", "cash", "daily gift"})
    local what = q.character_id .. ":" .. q.amount
    if w.paid[q.request_key] then
      if w.paid[q.request_key] ~= what then error("conflict: this request key was used for something else", 0) end
      return {replayed = true}
    end
    w.paid[q.request_key] = what
    w.cash[q.character_id] = (w.cash[q.character_id] or 0) + q.amount / 100
    return {}
  end, "economy.admin")
  config = config or {}
  if config.enabled == nil then config.enabled = true end
  s:config(config)
  s:start()
  return w
end
local function join(s, session, character)
  s:player({session = session, name = session, character_id = character})
  s:emit("session.character_activated", {session = session, character_id = character})
end
local function leave(s, session)
  s:leave(session)
  s:emit("session.closed", {session = session})
end
local function at(s, seconds)  -- the wall clock moves on; the resource's timers run
  clock = clock + seconds
  s:advance(30000)
end
local function notices(s, session)
  local out = {}
  for _, m in ipairs(s:messages({name = "online.notify", to = session})) do out[#out + 1] = m.data.text end
  return out
end
local function badge(s) for k = #s.emitted, 1, -1 do if s.emitted[k].name == "online.perks.badge" then return s.emitted[k].payload end end end
local OLD = {holder = DAY - 90 * 86400}

test("off, as shipped: no command, no badge, no gift, nothing read", function(s)
  local w = setup(s, {enabled = false}, {s1 = OLD})
  join(s, "s1", "c1")
  at(s, 3600)
  test.eq({s:try_command("perks", {"s1"})}, {false, "unknown command perks"})
  test.eq({#s.emitted, w.tries, #s:messages()}, {0, 0, 0})
end)

test("the gift: a minute after joining, once a day, one line", function(s)
  local w = setup(s, nil, {s1 = OLD})
  join(s, "s1", "c1")
  s:advance(30000)
  test.eq(w.cash.c1, nil, "not while the game is loading")
  at(s, 60)
  test.eq({w.cash.c1, notices(s, "s1")}, {10000, {"Daily gift: +$10,000"}})
  for _ = 1, 5 do at(s, HOUR) end
  test.eq({w.cash.c1, w.tries, #notices(s, "s1")}, {10000, 1, 1})
end)

test("nobody named: no gift and no message; a server that is not the network's finds nobody", function(s)
  local w = setup(s, nil, {s2 = {badge = true}, s3 = {holder = "yes"}, s4 = {holder = 1.5}})
  for n = 1, 4 do join(s, "s" .. n, "c" .. n) end
  at(s, 2 * 86400)
  test.eq({w.tries, #s:messages(), badge(s).sessions}, {0, 0, {}})
end)

test("the hours: none before they are full, then without a new join", function(s)
  local w = setup(s, nil, {s1 = {holder = DAY + 11 * HOUR}})  -- an hour ago
  join(s, "s1", "c1")
  at(s, 60)
  at(s, 11 * HOUR + 30 * 60)  -- the next UTC day, 12.5 hours
  test.eq(w.tries, 0)
  test.ok(s:command("perks", {"s1"}):find("the first one in 11 h %d%d min"))
  at(s, 11 * HOUR + 29 * 60)
  test.eq(w.cash.c1, 10000)
end)

test("a new UTC day while playing pays again, within the minute", function(s)
  local w = setup(s, nil, {s1 = OLD})
  join(s, "s1", "c1")
  at(s, 60)
  clock = DAY + 86400 - 1
  s:advance(30000)
  test.eq(w.cash.c1, 10000)
  at(s, 1)
  test.eq({w.cash.c1, #notices(s, "s1")}, {20000, 2})
end)

test("one account: two characters, leaving and coming back, a server start: one gift", function(s)
  local w = setup(s, nil, {s1 = OLD, s2 = OLD, s3 = OLD})
  w.accounts = {s1 = "acct", s2 = "acct", s3 = "acct"}
  join(s, "s1", "c1")
  at(s, 60)
  leave(s, "s1")
  join(s, "s2", "c2")
  at(s, 60)
  join(s, "s3", "c1")
  at(s, 60)
  test.eq({w.cash.c1, w.cash.c2, w.tries}, {10000, nil, 1})
end)

test("a stop between paying and saving: the next start pays nothing more and tells the player", function(s)
  local w = setup(s, nil, {s1 = OLD, s2 = OLD})
  w.accounts = {s1 = "acct", s2 = "acct"}
  join(s, "s1", "c1")
  s:expect_errors()
  s:cut("economy.grant")  -- the money moved, the record says it is owed
  at(s, 60)
  test.eq({w.cash.c1, s:store_get("gift:" .. os.date("!%Y%m%d", clock) .. ":acct").paid, #notices(s, "s1")}, {10000, nil, 0})
  leave(s, "s1")
  join(s, "s2", "c2")  -- with another character, too: the record names the one it went to
  at(s, 60)
  test.eq({w.cash.c1, w.cash.c2}, {10000, nil})
  test.eq(s:store_get("gift:" .. os.date("!%Y%m%d", clock) .. ":acct").paid, true)
end)

test("a gift owed from yesterday comes with today's", function(s)
  local w = setup(s, nil, {s1 = OLD})
  s:store_set("gift:" .. os.date("!%Y%m%d", clock - 86400) .. ":acct-s1", {id = "c1", amount = 4000})
  join(s, "s1", "c1")
  at(s, 60)
  test.eq({w.cash.c1, w.tries}, {14000, 2}, "the amount it was promised with, and today's")
end)

test("a full wallet: kept and tried again later, one line in the log, none for the player", function(s)
  local w = setup(s, nil, {s1 = OLD})
  w.refuse = "limit-exceeded: balance would exceed the limit"
  join(s, "s1", "c1")
  at(s, 60)
  for _ = 1, 10 do at(s, 30) end
  test.eq({w.tries, #notices(s, "s1")}, {1, 0}, "not every half minute")
  test.ok(s:command("perks", {"s1"}):find("it comes while you play"))
  at(s, 600)
  test.eq(w.tries, 2)
  w.refuse = nil
  at(s, 600)
  test.eq({w.cash.c1, #notices(s, "s1")}, {10000, 1})
  local warned = 0
  for _, l in ipairs(s.logs) do if l.level == "warn" then warned = warned + 1 end end
  test.eq(warned, 1)
end)

test("the time starts again: today's gift stays the only one, then the hours count anew", function(s)
  local w = setup(s, nil, {s1 = OLD, s2 = {holder = DAY + 13 * HOUR}})
  w.accounts = {s1 = "acct", s2 = "acct"}
  join(s, "s1", "c1")
  at(s, 60)
  leave(s, "s1")
  clock = DAY + 14 * HOUR
  join(s, "s2", "c1")  -- a later time than before
  at(s, 60)
  test.eq(w.cash.c1, 10000, "nothing more today")
  test.ok(s:command("perks", {"s2"}):find("paid today, the next one in 22 h 59 min"), s:command("perks", {"s2"}))
  clock = DAY + 86400 + 12 * HOUR
  s:advance(30000)
  test.eq(w.cash.c1, 10000, "the next day, but not 24 hours")
  clock = DAY + 86400 + 13 * HOUR
  s:advance(30000)
  test.eq(w.cash.c1, 20000)
end)

test("the word is gone at the next join: no badge, no gift; it lasts until then", function(s)
  local w = setup(s, nil, {s1 = OLD})
  w.accounts = {s1 = "acct", s2 = "acct"}
  join(s, "s1", "c1")
  at(s, 60)
  test.eq(badge(s).sessions, {"s1"})
  w.perks = {}  -- ended while they play
  clock = DAY + 86400
  s:advance(30000)
  test.eq(w.cash.c1, 20000, "until the next join")
  leave(s, "s1")
  test.eq(badge(s).sessions, {})
  join(s, "s2", "c1")
  at(s, 86400)
  test.eq({w.cash.c1, badge(s).sessions}, {20000, {}})
  test.ok(s:command("perks", {"s2"}):find("You have no perks here"))
end)

test("the badge: whoever has one, hidden when the player says so, told again to a restarted chat", function(s)
  setup(s, {badge_text = "vip", badge_color = "orange"}, {s1 = OLD, s2 = {holder = OLD.holder, badge = false}, s3 = {holder = OLD.holder, badge = true}})
  for n = 1, 3 do join(s, "s" .. n, "c" .. n) end
  test.eq(badge(s), {text = "VIP", color = "orange", sessions = {"s1", "s3"}})
  test.ok(s:command("perks", {"s2"}):find("Badge: hidden."))
  test.ok(s:command("perks", {"s1"}):find("Badge: VIP."))
  join(s, "s4", "c1")  -- the first one's connection broke; its old session was never closed
  test.eq(badge(s).sessions, {"s3"})
  local n = #s.emitted
  s:emit("resource.started", {id = "online.chat"})
  test.eq(#s.emitted, n + 1)
end)

test("a hidden badge still gets the gift; no badge and no gift can be set", function(s)
  local w = setup(s, {gift = 250, badge = false}, {s1 = {holder = OLD.holder, badge = false}})
  join(s, "s1", "c1")
  at(s, 60)
  test.eq({w.cash.c1, #s.emitted}, {250, 0})
  test.ok(not s:command("perks", {"s1"}):find("Badge"))
end)
test("gift = 0", function(s)
  local w = setup(s, {gift = 0}, {s1 = OLD})
  join(s, "s1", "c1")
  at(s, 86400)
  test.eq(w.tries, 0)
  test.ok(not s:command("perks", {"s1"}):find("gift"))
end)

test("/perks: what you have, the page only when there is one, never a word more", function(s)
  setup(s, {link = "example.com/perks"}, {s1 = OLD})
  join(s, "s1", "c1")
  join(s, "s2", "c2")
  at(s, 60)
  test.eq(s:command("perks", {"s1"}), "Badge: MEMBER. Daily gift: $10,000, paid today, the next one in 11 h 59 min. "
          .. "A change to your account counts from your next join. Read about it: example.com/perks")
  test.eq(s:command("perks", {"s2"}), "You have no perks here. Some accounts get a small extra on this server; you don't need it to play. "
          .. "Read about it: example.com/perks")
  test.eq(#s:messages({to = "s2"}), 0, "nothing by itself")
  local ok, err = s:try_command("perks", {"s9"})
  test.ok(not ok and tostring(err):find("choose a character"))
end)
test("/perks without a page", function(s)
  setup(s)
  join(s, "s1", "c1")
  test.ok(not s:command("perks", {"s1"}):find("Read"))
end)

test("odd settings: a badge that is no plain word is left out, a gift stays within its limit", function(s)
  local w = setup(s, {badge_text = "~r~[x]", gift = 1e9}, {s1 = OLD})
  join(s, "s1", "c1")
  at(s, 60)
  test.eq({w.cash.c1, #s.emitted}, {25000, 0})
end)

test("turned on while people play: they are found", function(s)
  local w = {}
  s:stub("session.list", function() return {{session = "s1", state = "active", character_id = "c1"}, {session = "s2", state = "loading"}} end, "sessions.read")
  s:stub("session.get", function() return {account_id = "a"} end, "sessions.read")
  s:stub("players.perks", function() return OLD end, "sixm.players.perks")
  s:config({enabled = true})
  s:player({session = "s1", name = "s1", character_id = "c1"})
  s:start()
  test.eq(badge(s).sessions, {"s1"})
end)
