-- Tests of online.city: sixm-server --test-resource server/examples/online.city
local function setup(s, config)
  local w = {cash = {c1 = 1000, c2 = 1000, c3 = 1000}, bank = {c1 = 60000, c2 = 0, c3 = 0}, seen = {}, moves = {}, asked = {}, rank = 9, account = {}}
  s:stub("session.get", function(q) return {display_name = "P" .. q.session:sub(2), account_id = w.account[q.session] or ("acct-" .. q.session)} end, "sessions.read")
  s:stub("economy.balance", function(q) return {account_id = q.kind .. "-" .. q.character_id, balance = w[q.kind][q.character_id] * 100} end, "economy.read")
  s:stub("economy.ledger", function(q)
    return {{reason = "staff:someone: secret note", delta = 5000, time = 2, kind = "grant"}, {reason = "home bought:<b>x", delta = -100, time = 1, kind = "take"}}
  end, "economy.read")
  local function move(q, from, to, id)
    if w.refuse then error(w.refuse, 0) end
    test.ok(not w.seen[q.request_key], "a new key each time")
    w.seen[q.request_key] = true
    local n = q.amount / 100
    if w[from][id] < n then error("insufficient-funds: no", 0) end
    w[from][id] = w[from][id] - n
    local other = q.to_character or id
    w[to][other] = w[to][other] + n
  end
  s:stub("economy.deposit", function(q) move(q, "cash", "bank", q.character_id) return {} end, "economy.transfer")
  s:stub("economy.withdraw", function(q) move(q, "bank", "cash", q.character_id) return {} end, "economy.transfer")
  s:stub("economy.transfer", function(q) move(q, q.from_kind, q.to_kind, q.from_character) return {} end, "economy.transfer")
  s:stub("economy.grant", function(q)
    if w.refuse_grant then error("unavailable: no", 0) end
    if w.seen[q.request_key] then return {replayed = true} end
    w.seen[q.request_key] = true
    w.cash[q.character_id] = w.cash[q.character_id] + q.amount / 100
    return {}
  end, "economy.admin")
  local function answers(name)
    return {version = "1.4.0", exports = {
      city_now = function(c) w.asked[#w.asked + 1] = {"now " .. name, c}; if w.off then return {refused = "unavailable: not here"} end return {rows = (w.now or {})[name] or {}, note = name .. " note"} end,
      city_view = function(c) w.asked[#w.asked + 1] = {name, c}; return {rows = {{id = "x", title = name, text = "", right = "", acts = {}}}, page = 1, pages = 1} end,
      city_quote = function() return w.quote or {over = 0} end,
      city_act = function(c)
        w.asked[#w.asked + 1] = {name, c}
        if c.action == "buy" and not w.no then return c.sure and {text = "Yours."} or {ask = {title = "BUY", amount = 1, ok = "BUY", text = ""}} end
        if c.action == "broken" then error("attempt to index nil", 0) end
        return {refused = "not_owner: it is not yours"}
      end}}
  end
  s:dependency("online.property", answers("homes"))
  s:dependency("online.business", answers("business"))
  local function job(name) return {version = "1.2.0", exports = {
    duty = function(session, on) w.asked[#w.asked + 1] = {name, on}; w.duty = on; return name == "courier" and "Load up." or {duty = on} end,
    city_now = function() return {rows = name == "courier" and w.duty and {{id = "courier", title = "Courier", acts = {{a = "stop", label = "Stop"}}}} or {}} end,
    status = function() return {duty = w.duty == true, parcel = name == "courier" and 1 or nil, parcels = 5} end}} end
  s:dependency("online.jobs.courier", job("courier"))
  s:dependency("online.jobs.taxi", job("taxi"))
  s:dependency("online.progression", {exports = {profile = function() return {rank = w.rank, progression = true} end}})
  if config then s:config(config) end
  s:start()
  return w
end
local function join(s, n)
  s:player({session = "s" .. n, name = "P" .. n, character_id = "c" .. n})
  s:emit("session.character_activated", {session = "s" .. n, character_id = "c" .. n})
end
local function view(s, n, tab, sub, page)
  local r = s:ui("online.city.view", {tab = tab, sub = sub, page = page}, "s" .. n)
  test.ok(r.ok, r.message)
  return r.result
end
local function act(s, n, tab, action, id, amount, sure)
  return s:ui("online.city.act", {tab = tab, action = action, id = id, amount = amount, sure = sure}, "s" .. n)
end
local function hear(s, source, name, payload)
  s.queue[#s.queue + 1] = {name = name, payload = payload, source = source}
  s:_deliver()
end
local function ended(s, type, id, cash) hear(s, "online.activities", "online.activity.ended", {type = type, reason = "finished", results = {{character_id = id, status = "finished", cash = cash or 100}}}) end

test("every tab answers with rows, cash and bank; homes and businesses are asked as the caller", function(s)
  local w = setup(s)
  join(s, 1)
  local r = view(s, 1, "homes", "mine", 2)
  test.eq({r.cash, r.bank, r.rows[1].title}, {1000, 60000, "homes"})
  local c = w.asked[1][2]
  test.eq({c.character_id, c.session, c.name, c.sub, c.page}, {"c1", "s1", "P1", "mine", 2})
  test.eq(view(s, 1, "homes").rows[1].title, "New homes")
  test.eq(view(s, 1, "business").rows[1].title, "business")
  test.eq(#view(s, 1, "goals").rows, 4)
  test.eq(#view(s, 1, "jobs").rows, 5)
  test.eq(view(s, 1, "bank").rows[2].right, "$60,000")
  local bad = s:ui("online.city.view", {tab = "nothing"}, "s1")
  test.eq({bad.ok, bad.code}, {false, "invalid"})
end)

test("a refusal reaches the page as a sentence; a bug does not leak", function(s)
  setup(s)
  join(s, 1)
  local r = act(s, 1, "homes", "list", "hotel")
  test.eq({r.ok, r.code, r.message}, {false, "not_owner", "It is not yours"})
  s:expect_errors()
  test.eq(act(s, 1, "homes", "broken", "hotel").code, "handler_failed")
end)

test("deposit and withdraw: an amount first, whole dollars, never more than there is", function(s)
  local w = setup(s)
  join(s, 1)
  local r = act(s, 1, "bank", "deposit").result.input
  test.eq({r.min, r.max}, {1, 1000})
  test.ok(act(s, 1, "bank", "deposit", nil, 400).ok)
  test.eq({w.cash.c1, w.bank.c1}, {600, 60400})
  test.eq(act(s, 1, "bank", "withdraw", nil, 70000).code, "invalid")
  test.eq(act(s, 1, "bank", "withdraw", nil, -5).code, "invalid")
  test.eq(act(s, 1, "bank", "withdraw", nil, 0.5).code, "invalid")
  test.ok(act(s, 1, "bank", "withdraw", nil, 60400).ok)
  test.eq({w.cash.c1, w.bank.c1}, {61000, 0})
  test.eq(act(s, 1, "bank", "withdraw").code, "insufficient_funds")
end)

test("sending: who, how much, yes, once", function(s)
  local w = setup(s)
  join(s, 1)
  join(s, 2)
  test.eq(view(s, 1, "bank", "send").rows[1].title, "P2")
  test.eq(act(s, 1, "bank", "send", "s2").result.input.max, 50000)
  test.ok(act(s, 1, "bank", "send", "s2", 5000, true).result.ask, "a yes to a question that was not asked")
  test.ok(act(s, 1, "bank", "send", "s2", 6000, true).result.ask, "another amount is another question")
  test.eq(w.bank.c2, 0)
  test.ok(act(s, 1, "bank", "send", "s2", 6000, true).result.text:find("sent"))
  test.eq({w.bank.c1, w.bank.c2}, {54000, 6000})
  test.ok(act(s, 1, "bank", "send", "s2", 6000, true).result.ask, "the same yes twice (a double press) asks again")
  test.eq(w.bank.c2, 6000)
  test.ok(s:messages({to = "s2", name = "online.notify"})[1].data.text:find("P1 sent you"))
  s:advance(61000)
  test.ok(act(s, 1, "bank", "send", "s2", 6000, true).result.ask, "a yes a minute late asks again")
  test.eq(act(s, 1, "bank", "send", "s1", 100).code, "not_found", "to yourself")
  s:emit("session.closed", {session = "s2"})
  test.eq(act(s, 1, "bank", "send", "s2", 6000, true).code, "not_found", "they left")
end)

local function pay(s, from, to, n)
  local r = act(s, from, "bank", "send", "s" .. to, n)
  if not r.ok then return r end
  return act(s, from, "bank", "send", "s" .. to, n, true)
end
test("limits: per account and day, sending and receiving; a refused payment uses none; a low rank sends little", function(s)
  local w = setup(s, {send = {max = 50000, sent_daily = 100000, received_daily = 70000, new_player_rank = 5, new_player_daily = 5000}})
  w.bank.c1, w.bank.c3 = 500000, 500000
  join(s, 1); join(s, 2); join(s, 3)
  w.refuse = "unavailable: closed"
  test.eq(pay(s, 1, 2, 50000).code, "failed")
  w.refuse = nil
  test.ok(pay(s, 1, 2, 50000).ok)
  test.eq(pay(s, 3, 2, 50000).code, "unavailable", "P2 got enough today")
  test.ok(pay(s, 1, 3, 50000).ok)
  test.eq(pay(s, 1, 3, 1).code, "unavailable", "sent enough today")
  w.rank = 1
  test.eq(act(s, 3, "bank", "send", "s1").result.input.max, 5000)
  test.ok(pay(s, 3, 1, 5000).ok)
  test.eq(pay(s, 3, 1, 1).code, "unavailable")
  test.eq(w.bank.c1 + w.bank.c2 + w.bank.c3, 1000000, "nothing made, nothing lost")
end)

test("payments: newest first, no staff names and no markup", function(s)
  setup(s)
  join(s, 1)
  local r = view(s, 1, "bank", "log")
  test.eq(r.rows[1].title, "Server staff")
  test.eq({r.rows[3].title, r.rows[3].right}, {"Home bought", "-$1"})
end)

-- Three goals that count fares, parcels and missions, whatever the day.
local GOALS = {goals = {reward = 750, all_reward = 1500, lines = {{{count = "fares", need = 2, title = "Fares"}}, {{count = "parcels", need = 1, title = "Parcel"}},
                                                                  {{count = "missions", need = 1, title = "Mission"}}}}}
test("goals: counted from what was paid, each paid once, the last one with the bonus, per account", function(s)
  local w = setup(s, GOALS)
  w.account.s2 = "acct-s1"  -- a second character of the same account
  join(s, 1); join(s, 2)
  ended(s, "taxi", "c1")
  test.eq(view(s, 1, "goals").rows[1].text, "1 of 2")
  ended(s, "taxi", "c1", 0)
  hear(s, "online.races", "online.activity.ended", {type = "taxi", reason = "finished", results = {{character_id = "c1", status = "finished", cash = 1}}})
  test.eq(w.cash.c1, 1000, "an unpaid fare and another resource's word do not count")
  ended(s, "taxi", "c2")
  test.eq({w.cash.c1, w.cash.c2}, {1000, 1750}, "whoever of the account finished it is paid")
  ended(s, "taxi", "c1")
  ended(s, "taxi", "c1")
  test.eq(w.cash.c1, 1000)
  hear(s, "online.jobs.courier", "online.courier.parcel", {character_id = "c1", session = "s1", cash = 90})
  ended(s, "mission.coop", "c1", 3000)
  test.eq(w.cash.c1, 1000 + 750 + 750 + 1500)
  ended(s, "mission.coop", "c2", 3000)
  test.eq(w.cash.c2, 1750)
  test.eq(view(s, 1, "goals").rows[4].right, "Done")
end)

test("a goal the economy could not pay is owed, and paid at the next login, once", function(s)
  local w = setup(s, GOALS)
  join(s, 1)
  w.refuse_grant = true
  ended(s, "mission.coop", "c1", 3000)
  test.eq(w.cash.c1, 1000)
  w.refuse_grant = nil
  for _ = 1, 2 do
    s:emit("session.closed", {session = "s1"})
    join(s, 1)
  end
  test.eq(w.cash.c1, 1750)
end)

test("jobs: start and stop, a route, the street page", function(s)
  local w = setup(s)
  join(s, 1)
  local r = act(s, 1, "jobs", "start", "courier").result
  test.eq({r.text, r.close, w.duty}, {"Load up.", true, true})
  test.eq(view(s, 1, "jobs").rows[1].acts[1].a, "stop")
  test.eq(act(s, 1, "jobs", "stop", "taxi").result.text, "Off duty.")
  test.eq(act(s, 1, "jobs", "start", "bank").code, "invalid")
  test.ok(act(s, 1, "jobs", "gps", "1").ok)
  test.eq(s:messages({to = "s1", name = "online.objective"})[1].data.x, -94.1)
  test.eq(act(s, 1, "jobs", "gps", "3.5").code, "invalid")
  hear(s, "online.robberies", "online.robberies.here", {})
  test.eq(view(s, 1, "jobs").rows[6].id, "rob", "robberies are listed where they are on")
  hear(s, "host", "resource.stopped", {id = "online.robberies"})
  hear(s, "online.races", "online.underworld.here", {})
  test.eq(#view(s, 1, "jobs").rows, 5, "only the street resource says it is here")
  hear(s, "host", "resource.started", {id = "online.underworld"})
  test.eq(view(s, 1, "jobs").rows[6].id, "street")
  test.eq(s.emitted[#s.emitted].name, "online.city.here")
  hear(s, "host", "resource.stopped", {id = "online.underworld"})
  test.eq(#view(s, 1, "jobs").rows, 5)
  act(s, 1, "jobs", "street", "street")
  test.eq(s:messages({to = "s1", name = "online.page.open"})[1].data.page, "underworld")
end)

test("/city opens the page on the tab it names, once", function(s)
  setup(s)
  join(s, 1)
  s:command("city", {"s1", "bank"})
  test.eq(s:messages({to = "s1", name = "online.page.open"})[1].data.page, "city")
  test.eq(s:ui("online.city.start", {}, "s1").result.tab, "bank")
  test.eq(s:ui("online.city.start", {}, "s1").result.tab, nil)
  test.fails(function() s:command("city", {"s1", "casino"}) end, "invalid")
end)

test("turned off: the page and the command say so", function(s)
  setup(s, {enabled = false})
  join(s, 1)
  test.eq(s:ui("online.city.view", {tab = "bank"}, "s1").code, "unavailable")
  test.fails(function() s:command("city", {"s1"}) end, "unavailable")
end)

test("the shipped goals: three lines, one player can do each alone", function()
  local alone = {fares = true, parcels = true, runs = true, clean_runs = true, missions = true}
  test.eq(#test.config.goals.lines, 3)
  for _, line in ipairs(test.config.goals.lines) do for _, g in ipairs(line) do test.ok(alone[g.count] and g.need >= 1) end end
end)

test("a player who lost the connection and came back is in the list once, and is paid once", function(s)
  local w = setup(s)
  join(s, 1); join(s, 2)
  s:player({session = "s9", name = "P2", character_id = "c2"})
  s:emit("session.suspended", {session = "s2", character_id = "c2"})
  s:emit("session.character_activated", {session = "s9", character_id = "c2", resumed = true})
  local rows = view(s, 1, "bank", "send").rows
  test.eq({#rows, rows[1].id}, {1, "s9"})
  test.eq(act(s, 1, "bank", "send", "s2", 100).code, "not_found")
end)

test("a home above its own price counts as money sent and received, with the bank's; a sale that fails uses nothing", function(s)
  local w = setup(s, {send = {max = 50000, sent_daily = 100000, received_daily = 9000, new_player_rank = 5, new_player_daily = 5000}})
  join(s, 1); join(s, 2); join(s, 3)
  w.rank = 1
  local function buy(n, over, sure) w.quote = {over = over, account = "acct-s2"}; return act(s, n, "homes", "buy", "1", 1, sure) end
  test.eq(buy(1, 5001).code, "unavailable", "told before the yes")
  test.ok(buy(1, 3000).result.ask)
  w.no = true
  test.eq(buy(1, 3000, true).code, "not_owner")
  w.no = nil
  test.ok(buy(1, 3000, true).ok)
  test.eq(buy(1, 2001, true).code, "unavailable", "$2,000 left")
  test.eq(act(s, 1, "bank", "send", "s2").result.input.max, 2000, "the same limit as the bank's")
  test.ok(buy(1, 0, true).ok, "at the home's own price: no limit")
  w.rank = 9
  test.eq(buy(3, 6001, true).code, "unavailable", "the seller had $3,000 today")
  test.ok(buy(3, 6000, true).ok)
end)

test("the page opens on what is here and now, then one row a section; nothing repeats the whole lists", function(s)
  local w = setup(s)
  join(s, 1)
  local r = view(s, 1, "here")
  local titles = {}
  for k, row in ipairs(r.rows) do titles[k] = row.title end
  test.eq({titles, r.here}, {{"Homes", "Businesses", "Jobs", "Today", "Bank"}, 0})
  test.eq({r.rows[1].right, r.rows[4].right, r.rows[5].right, r.rows[5].acts[1].open}, {"homes note", "0 of 3 done", "$60,000", "bank"})
  w.now = {homes = {{id = "vc", title = "VC Heights", acts = {{a = "see", label = "View"}}}}, business = {{id = "cafe", title = "Cafe", acts = {{a = "buy", label = "Buy"}}}}}
  w.duty = true
  r = view(s, 1, "here")
  test.eq({r.here, r.rows[1].title, r.rows[1].acts[1].tab, r.rows[1].acts[1].id, r.rows[2].acts[1].tab}, {4, "VC Heights", "homes", "vc", "business"})
  test.eq({r.rows[3].title, r.rows[4].title, r.rows[4].acts[1].id}, {"Courier", "Taxi", "taxi"})
  test.ok(act(s, 1, "business", "buy", "cafe").result.ask, "its action goes to its own section")
  w.off = true
  test.eq(#view(s, 1, "here").rows, 7, "a section that is off says nothing here")
end)

test("no text names a key", function(s)
  setup(s)
  join(s, 1)
  for _, tab in ipairs({"here", "homes", "business", "jobs", "goals", "bank"}) do
    for _, row in ipairs(view(s, 1, tab).rows) do
      local text = row.title .. " " .. (row.text or "") .. " " .. (row.right or "")
      test.ok(not text:find("%f[%w]F%d") and not text:find("[Pp]ress"), text)
    end
  end
  test.eq(s:command("city", {"s1"}), "Opening City.")
end)

test("Manage at a business opens its section; only that resource may ask", function(s)
  setup(s)
  join(s, 1)
  hear(s, "online.races", "online.city.open", {session = "s1", tab = "business"})
  test.eq(#s:messages({to = "s1", name = "online.page.open"}), 0)
  hear(s, "online.business", "online.city.open", {session = "s1", tab = "business"})
  test.eq(s:messages({to = "s1", name = "online.page.open"})[1].data.page, "city")
  test.eq(s:ui("online.city.start", {}, "s1").result.tab, "business")
end)

test("a purchase confirmed at a prompt: made once, inside the limits, and only when online.property says so", function(s)
  local w = setup(s, {send = {sent_daily = 10000, received_daily = 200000, new_player_rank = 0}})
  join(s, 1)
  w.quote = {over = 8000, account = "acct-s2"}
  local e = {session = "s1", character_id = "c1", action = "buy", id = "1", amount = 60000}
  local function said() local m = s:messages({to = "s1", name = "online.notify"}); return m[#m] and m[#m].data.text end
  hear(s, "online.races", "online.property.confirmed", e)
  test.eq(said(), nil)
  hear(s, "online.property", "online.property.confirmed", e)
  test.eq(said(), "Yours.")
  hear(s, "online.property", "online.property.confirmed", e)
  test.ok(said():find("above the home's own price"), said())
  e.character_id = "c2"
  s:clear_messages()
  hear(s, "online.property", "online.property.confirmed", e)
  test.eq(said(), nil, "another character")
end)

test("cash machines: the game is given their models, eight a prompt; a press opens the bank", function(s)
  local shown = {}
  s:stub("interact.supported", function() return true end, "sixm.interact")
  s:stub("interact.show", function(q) shown[q.id] = #q.models; return true end, "sixm.interact")
  s:stub("interact.hide", function() return true end, "sixm.interact")
  setup(s)
  join(s, 1)
  s:advance(5500)
  local models, prompts = 0, 0
  for _, n in pairs(shown) do test.ok(n <= 8); models, prompts = models + n, prompts + 1 end
  test.eq({models, prompts}, {#test.config.atm.models, 5})
  s.queue[#s.queue + 1] = {name = "interact.used", payload = {session = "s1", id = "city:atm1", option = "bank", resource = "online.city", unchecked = true}}
  s:_deliver()
  test.eq(s:messages({to = "s1", name = "online.page.open"})[1].data.page, "city")
  test.eq(s:ui("online.city.start", {}, "s1").result.tab, "bank")
end)
