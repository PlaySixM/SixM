-- Tests of online.bank: sixm-server --test-resource server/examples/online.bank

local function world(s, roles, opts)
  opts = opts or {}
  local w = {acct = {}, keys = {}, roles = roles or {}, perms = {}, notes = {}}
  local function k(q) return q.character_id .. ":" .. q.kind end
  s:stub("economy.balance", function(q) return {balance = w.acct[k(q)] or 0} end, "economy.read")
  s:stub("economy.grant", function(q)
    if opts.replay then return {replayed = true} end
    if w.keys[q.request_key] then return true end
    w.keys[q.request_key] = q
    w.acct[k(q)] = (w.acct[k(q)] or 0) + q.amount
    return true
  end, "economy.admin")
  s:stub("economy.take", function(q)
    if w.keys[q.request_key] then return true end
    if (w.acct[k(q)] or 0) < q.amount then error("insufficient-funds: no", 0) end
    w.keys[q.request_key] = q
    w.acct[k(q)] = w.acct[k(q)] - q.amount
    return true
  end, "economy.admin")
  s:stub("session.list", function() return opts.sessions or {
    {session = "s1", account_id = "sxm_owner", display_name = "Morgan", state = "active", character_id = "c1"},
    {session = "s2", account_id = "sxm_bo", display_name = "Bo Diddley", state = "active", character_id = "c2"},
    {session = "s3", account_id = "sxm_bea", display_name = "Bob", state = "active", character_id = "c3"},
  } end, "sessions.read")
  s:stub("players.status", function(q) return {role = w.roles[q.session]} end, "sixm.players.status")
  s:stub("players.allowed", function(q) return w.perms[q.session] == q.permission end, "sixm.players.permissions")
  s:player({session = "s1", name = "Morgan", character_id = "c1"})
  s:player({session = "s2", name = "Bo Diddley", character_id = "c2"})
  s:player({session = "s3", name = "Bob", character_id = "c3"})
  s:start()
  return w
end

test("the owner gives himself any amount, in cash by default, and the ledger names him", function(s)
  local w = world(s, {s1 = "owner"})
  local r = s:command("money-give", {"s1", "me", "2.5m"})
  test.ok(r:find("Gave %$2,500,000 cash to Morgan"), r)
  test.eq(w.acct["c1:cash"], 250000000, "in cents")
  local key, req = next(w.keys)
  test.ok(key:find("^staff:sxm_owner:c1:%d+:1$"), key)
  test.eq(req.reason, "staff:sxm_owner")
  r = s:command("money-give", {"s1", "me", "$10,000", "bank", "test", "money"})
  test.eq(w.acct["c1:bank"], 1000000)
  test.ok(r:find("bank is now %$10,000"), r)
end)

test("giving another player: by name, start of a name or session; they are told", function(s)
  local w = world(s, {s1 = "owner"})
  s:command("money-give", {"s1", "Bo Diddley", "500"})
  test.eq(w.acct["c2:cash"], 50000)
  local notes = s:messages({name = "online.notify", to = "s2"})
  test.ok(notes[#notes].data.text:find("received"))
  s:command("money-give", {"s1", "s3", "1k"})
  test.eq(w.acct["c3:cash"], 100000)
  local ok, err = s:try_command("money-give", {"s1", "bo", "5"})
  test.ok(not ok and err:find("ambiguous"), "Bo Diddley and Bob")
  ok, err = s:try_command("money-give", {"s1", "nobody", "5"})
  test.ok(not ok and err:find("not_found"))
end)

test("refused for players who are not staff; a role with sixm.money may", function(s)
  local w = world(s, {s1 = "owner", s2 = "moderator"})
  local ok, err = s:try_command("money-give", {"s2", "me", "100"})
  test.ok(not ok and err:find("forbidden"))
  ok, err = s:try_command("money-give", {"s3", "me", "100"})
  test.ok(not ok and err:find("forbidden"))
  test.eq(next(w.keys), nil, "nothing moved")
  w.perms.s3 = "sixm.money"
  test.ok(s:command("money-give", {"s3", "me", "100"}):find("Gave"))
end)

test("bad amounts and the per-command limit", function(s)
  local w = world(s, {s1 = "owner"})
  for _, bad in ipairs({"0", "-5", "abc", "1x", ""}) do
    local ok, err = s:try_command("money-give", {"s1", "me", bad})
    test.ok(not ok and err:find("invalid"), bad)
  end
  local ok, err = s:try_command("money-give", {"s1", "me", "10000001"})
  test.ok(not ok and err:find("at most"), "over $10,000,000")
  test.eq(next(w.keys), nil)
end)

test("take: never below zero; money shows both accounts; others' money is staff only", function(s)
  local w = world(s, {s1 = "owner"})
  w.acct["c2:cash"] = 30000
  local r = s:command("money-take", {"s1", "Bo Diddley", "1000"})
  test.ok(r:find("Took %$300 cash"), r)
  test.eq(w.acct["c2:cash"], 0)
  local ok, err = s:try_command("money-take", {"s1", "Bo Diddley", "1"})
  test.ok(not ok and err:find("insufficient"))
  w.acct["c2:bank"] = 123456
  test.ok(s:command("money", {"s2"}):find("cash %$0, bank %$1,234"))
  ok, err = s:try_command("money", {"s2", "Morgan"})
  test.ok(not ok and err:find("forbidden"))
  test.ok(s:command("money", {"s1", "Bo Diddley"}):find("bank %$1,234"))
end)

test("each grant has its own request key (two identical gives both count)", function(s)
  local w = world(s, {s1 = "owner"})
  s:command("money-give", {"s1", "me", "100"})
  s:command("money-give", {"s1", "me", "100"})
  test.eq(w.acct["c1:cash"], 20000)
end)

test("two players with the same name: refused, use the session number", function(s)
  local w = world(s, {s1 = "owner"}, {sessions = {
    {session = "s1", account_id = "sxm_owner", display_name = "Morgan", character_id = "c1"},
    {session = "s2", account_id = "a", display_name = "Alex", character_id = "c2"},
    {session = "s3", account_id = "b", display_name = "Alex", character_id = "c3"},
    {session = "s4", account_id = "c", display_name = "Alexa"},  -- choosing a character: not a target
  }})
  local ok, err = s:try_command("money-give", {"s1", "Alex", "5"})
  test.ok(not ok and err:find("2 players are called"), err)
  s:command("money-give", {"s1", "s3", "5"})
  test.eq(w.acct["c3:cash"], 500)
end)

test("a replayed request key is reported, not shown as paid", function(s)
  world(s, {s1 = "owner"}, {replay = true})
  local ok, err = s:try_command("money-give", {"s1", "me", "5"})
  test.ok(not ok and err:find("moved nothing"), err)
end)

test("every character gets the welcome money once per round, new and existing alike", function(s)
  local w = world(s, {})
  s:emit("session.character_activated", {session = "s2", character_id = "c2"})
  test.eq(w.acct["c2:cash"], 10000000, "$100,000 in cents")
  s:emit("session.character_activated", {session = "s2", character_id = "c2"})
  test.eq(w.acct["c2:cash"], 10000000, "only once")
  s:emit("session.character_activated", {session = "s3", character_id = "c3", resumed = true})
  test.eq(w.acct["c3:cash"], nil, "a resumed session is not an arrival")
  s:emit("session.character_activated", {session = "s3", character_id = "c3"})
  test.eq(w.acct["c3:cash"], 10000000, "the next real arrival gets it")
end)
