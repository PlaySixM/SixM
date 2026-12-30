-- Tests of online.business: sixm-server --test-resource server/examples/online.business
-- One place at the origin, its supplier 1000 m along +y. The world (money, what the economy has seen, the store) can be
-- handed to a second server, which then finds what a stop left behind.
-- The page's exports: their no comes back as {refused = "code: sentence"}.
local function city(s, name, c)
  local r = s:export(name, c)
  if type(r) == "table" and r.refused then error(r.refused, 0) end
  return r
end
local BIZ = {{id = "cafe", name = "Cafe", kind = "Cafe", price = 45000, base = 25, stocked = 60, at = {x = 0.0, y = 0.0, z = 0.0},
              suppliers = {{x = 0.0, y = 1000.0, z = 0.0}}}}
local function world(cash, bank)
  return {cash = {c1 = cash or 100000, c2 = 100000}, bank = {c1 = bank or 0, c2 = 0}, seen = {}, store = {}, writes = 0, pose = {}, car = {}}
end
local function copy(v)
  if type(v) ~= "table" then return v end
  local out = setmetatable({}, getmetatable(v))
  for k, x in pairs(v) do out[k] = copy(x) end
  return out
end
local function setup(s, w, config)
  w = w or world()
  -- One durable write. At write stop_at the server stops: the write is lost, or (after) still arrived.
  local function write()
    if w.dead then error("unavailable: the server stopped", 0) end
    w.writes = w.writes + 1
    if w.stop_at and w.writes >= w.stop_at then
      w.dead = true
      if not w.after then error("unavailable: the server stopped", 0) end
    end
  end
  s:stub("store.get", function(k) return copy(w.store[k]) end, "store")
  s:stub("store.set", function(k, v) write(); w.store[k] = copy(v) end, "store")
  s:stub("store.delete", function(k) write(); w.store[k] = nil; return true end, "store")
  s:stub("store.incr", function(k, n) write(); w.store[k] = (w.store[k] or 0) + n; return w.store[k] end, "store")
  local function move(sign)
    return function(q)
      write()
      if w.seen[q.request_key] then return {replayed = true} end
      local book, n = w[q.kind], q.amount / 100
      if sign < 0 and (w.poor == q.kind or book[q.character_id] < n) then error("insufficient-funds: no", 0) end
      book[q.character_id] = book[q.character_id] + sign * n
      w.seen[q.request_key] = true
      return {replayed = false}
    end
  end
  s:stub("economy.take", move(-1), "economy.admin")
  s:stub("economy.grant", move(1), "economy.admin")
  s:stub("economy.balance", function(q) return {balance = w[q.kind][q.character_id] * 100} end, "economy.read")
  s:stub("session.get", function(q) return {account_id = w.one_account and "acct" or ("acct-" .. q.session)} end, "sessions.read")
  s:stub("world.player_pose", function(q) return w.pose[q.session] end, "world.read")
  s:stub("npcs.street_car", function(q) return w.street and w.street(q) end, "sixm.npcs")
  s:stub("vehicles.seat_of", function(q) return w.car[q.character_id] and {vehicle_id = q.character_id, seat = 0} end, "vehicles.read")
  s:stub("vehicles.get", function(q) return {model = "van", location = w.car[q.vehicle_id]} end, "vehicles.read")
  s:stub("vehicles.models", function() return {van = {category = "van"}} end, "vehicles.read")
  s:dependency("gameplay.characters", {exports = {}})
  local c = {businesses = BIZ}
  for k, v in pairs(config or {}) do c[k] = v end
  s:config(c)
  s:start()
  return w
end
local function at(w, n, y)
  local p = {x = 0.0, y = y + 0.0, z = 0.0}
  w.pose["s" .. n] = p
  if w.car["c" .. n] then w.car["c" .. n] = p end
end
local function join(s, w, n, y)
  at(w, n, y or 500)
  s:player({session = "s" .. n, name = "P" .. n, character_id = "c" .. n})
  s:emit("session.character_activated", {session = "s" .. n, character_id = "c" .. n})
end
local function act(s, n, action, amount, sure)
  return city(s, "city_act", {session = "s" .. n, character_id = "c" .. n, action = action, id = "cafe", amount = amount, sure = sure})
end
local function row(s, n) return city(s, "city_view", {session = "s" .. n, character_id = "c" .. n}).rows[1] end
local function own(w, n) return (w.store["own:c" .. (n or 1)] or {b = {}}).b.cafe end
-- Minutes of play: the player walks up and down, away from the place.
local function play(s, w, n, minutes)
  for i = 1, minutes do at(w, n, 500 + (i % 2) * 50); s:advance(60000) end
end
local function told(s, n, text)
  for _, m in ipairs(s:messages({to = "s" .. n, name = "online.notify"})) do if m.data.text:find(text, 1, true) then return true end end
  return false
end
local function drive(s, w, n, y)
  local from = w.pose["s" .. n].y
  local steps = math.max(1, math.ceil(math.abs(y - from) / 4))
  for i = 1, steps do at(w, n, from + (y - from) * i / steps); s:advance(500) end
  s:advance(4000)
end

test("buying: asked first, cash and then the bank, once", function(s)
  local w = setup(s, world(30000, 20000))
  join(s, w, 1)
  test.eq(row(s, 1).right, "$45,000")
  test.ok(act(s, 1, "buy").ask)
  test.ok(act(s, 1, "buy", 1, true).ask, "a price they did not see is asked again")
  act(s, 1, "buy", 45000, true)
  test.eq({w.cash.c1, w.bank.c1}, {0, 5000})
  test.eq(own(w), {paid = 45000, safe = 0, stock = 0})
  test.fails(function() act(s, 1, "buy", 45000, true) end, "already")
  w.cash.c2 = 44999
  join(s, w, 2)
  test.fails(function() act(s, 2, "buy", 45000, true) end, "insufficient_funds")
end)

test("the bank part refused: the cash comes back, nothing is owned", function(s)
  local w = setup(s, world(30000, 20000))
  join(s, w, 1)
  w.poor = "bank"
  test.fails(function() act(s, 1, "buy", 45000, true) end, "insufficient_funds")
  test.eq({w.cash.c1, w.bank.c1, own(w)}, {30000, 20000, nil})
  w.poor = nil
  act(s, 1, "buy", 45000, true)
  test.eq(w.cash.c1 + w.bank.c1, 5000)
end)

test("earning: only while the owner plays; the safe has a limit; leaving loses nothing, being away adds nothing", function(s)
  local w = setup(s)
  join(s, w, 1)
  act(s, 1, "buy", 45000, true)
  play(s, w, 1, 10)
  test.eq(row(s, 1).right, "$250")
  s:advance(60000 * 60)  -- stands still for an hour: only the minutes just after the last step count
  local kept = tonumber((row(s, 1).right:match("^%$(%d+)")))
  test.ok(kept >= 250 and kept <= 325, kept)
  s:emit("session.closed", {session = "s1"})
  test.eq(own(w).safe, kept)
  s:advance(60000 * 600)
  join(s, w, 1)
  test.eq(own(w).safe, kept)
  play(s, w, 1, 200)
  test.eq(row(s, 1).right, "$3,600")
  test.ok(told(s, 1, "safe is full"))
end)

test("collecting: only there, once per visit by itself, never more than was in it", function(s)
  local w = setup(s)
  join(s, w, 1)
  act(s, 1, "buy", 45000, true)
  play(s, w, 1, 10)
  test.ok(act(s, 1, "collect").text:find("Go there"))
  test.eq(w.cash.c1, 55000)
  at(w, 1, 5)
  s:advance(5000)
  test.eq(w.cash.c1, 55250)
  test.ok(told(s, 1, "$250 from the safe"))
  s:advance(60000 * 5)
  test.eq(w.cash.c1, 55250, "standing there pays nothing more")
end)

test("the day's limit is the account's, whichever character; the rest stays in the safe", function(s)
  local w = world()
  w.one_account = true
  setup(s, w, {daily_collect = 300})
  for n = 1, 2 do
    join(s, w, n)
    act(s, n, "buy", 45000, true)
  end
  for i = 1, 10 do at(w, 1, 500 + (i % 2) * 50); at(w, 2, 500 + (i % 2) * 50); s:advance(60000) end
  at(w, 1, 0)
  at(w, 2, 0)
  s:advance(5000)
  test.eq(w.cash.c1 + w.cash.c2, 110000 + 300)
  s:emit("session.closed", {session = "s1"})
  s:emit("session.closed", {session = "s2"})
  test.eq(own(w, 1).safe + own(w, 2).safe, 200)
end)

test("a supply run: load, drive back, sixty minutes at the better rate; a teleport brings nothing", function(s)
  local w = setup(s)
  join(s, w, 1)
  act(s, 1, "buy", 45000, true)
  test.ok(act(s, 1, "supply").text:find("Get a vehicle"), "it may start on foot")
  s:advance(120000)
  w.car.c1 = {x = 0.0, y = 500.0, z = 0.0}
  drive(s, w, 1, 1000)
  at(w, 1, 0)
  s:advance(5000)
  test.ok(told(s, 1, "further than a car can drive"))
  test.eq(own(w).stock, 0)
  drive(s, w, 1, 300)
  act(s, 1, "supply")
  test.fails(function() act(s, 1, "supply") end, "already")
  drive(s, w, 1, 1000)
  drive(s, w, 1, 0)
  test.eq(own(w).stock, 60)
  test.fails(function() act(s, 1, "supply") end, "there is stock")
  local before = tonumber((row(s, 1).right:match("^%$(%d+)")))
  play(s, w, 1, 5)
  local after = tonumber((row(s, 1).right:match("^%$(%d+)")))
  test.eq(after - before, 300)
end)

test("a supply run in a shared street car", function(s)
  local w = setup(s)
  join(s, w, 1)
  act(s, 1, "buy", 45000, true)
  w.street = function() local p = w.pose.s1; return {entity = 3, model = "", x = p.x, y = p.y, z = p.z, speed = 0.0} end
  test.ok(not act(s, 1, "supply").text:find("Get a vehicle"), "already in one")
  drive(s, w, 1, 1000)
  drive(s, w, 1, 0)
  test.eq(own(w).stock, 60)
end)

test("a supply run with the connection stalling for 4 s at 30 m/s brings the whole stock; a jump in a stall none", function(s)
  local w = setup(s)
  join(s, w, 1)
  act(s, 1, "buy", 45000, true)
  local function back_home(moved)
    w.car.c1 = {x = 0.0, y = 500.0, z = 0.0}
    at(w, 1, 500)
    act(s, 1, "supply")
    drive(s, w, 1, 1000)
    for y = 985, 700, -15 do at(w, 1, y); s:advance(500) end
    s:advance(4000)
    at(w, 1, 700 - moved)
    s:advance(500)
    for y = 700 - moved - 15, 0, -15 do at(w, 1, y); s:advance(500) end
    at(w, 1, 0)
    s:advance(12000)
  end
  back_home(230)
  test.eq(own(w).stock, 0)
  test.ok(told(s, 1, "jump in it"))
  back_home(120)
  test.eq(own(w).stock, 60)
end)

test("a supply run outlives a lost connection; put down at the place, the way back was not driven", function(s)
  local w = setup(s)
  join(s, w, 1)
  act(s, 1, "buy", 45000, true)
  w.car.c1 = {x = 0.0, y = 500.0, z = 0.0}
  local function reconnect(from, to, y)
    w.pose["s" .. from] = nil
    s:emit("session.suspended", {session = "s" .. from, character_id = "c1"})
    s:advance(60000)
    w.pose["s" .. to], w.car.c1 = {x = 0.0, y = y, z = 0.0}, {x = 0.0, y = y, z = 0.0}
    s:player({session = "s" .. to, name = "P1", character_id = "c1"})
    s:emit("session.character_activated", {session = "s" .. to, character_id = "c1", resumed = true})
  end
  local function go(n, y)
    local from = w.pose["s" .. n].y
    for i = 1, math.ceil(math.abs(y - from) / 4) do
      w.pose["s" .. n] = {x = 0.0, y = from + (y - from) * i / math.ceil(math.abs(y - from) / 4), z = 0.0}
      w.car.c1 = w.pose["s" .. n]
      s:advance(500)
    end
    s:advance(4000)
  end
  act(s, 1, "supply")
  go(1, 1000)
  go(1, 600)
  reconnect(1, 7, 600.0)
  go(7, 0)
  test.eq(own(w).stock, 60)
  test.ok(told(s, 7, "is stocked"))
  -- Again, and put down at the place.
  for i = 1, 40 do w.pose.s7 = {x = 0.0, y = 300.0 + (i % 2) * 50, z = 0.0}; s:advance(60000) end
  w.pose.s7, w.car.c1 = {x = 0.0, y = 900.0, z = 0.0}, {x = 0.0, y = 900.0, z = 0.0}
  s:advance(1000)
  city(s, "city_act", {session = "s7", character_id = "c1", action = "supply", id = "cafe"})
  go(7, 1000)
  reconnect(7, 8, 0.0)
  s:advance(8000)
  test.ok(told(s, 8, "No stock"))
  test.ok(own(w).stock < 60)
end)

test("selling: asked first, 60 % in the bank, the business and its safe are gone, buying and selling loses", function(s)
  local w = setup(s)
  join(s, w, 1)
  act(s, 1, "buy", 45000, true)
  test.eq(act(s, 1, "sell").ask.amount, 27000)
  act(s, 1, "sell", 27000, true)
  test.eq({w.cash.c1, w.bank.c1, own(w)}, {55000, 27000, nil})
  test.fails(function() act(s, 1, "sell", 27000, true) end, "not_owner")
  act(s, 1, "buy", 45000, true)
  test.eq(w.cash.c1 + w.bank.c1, 100000 - 45000 + 27000 - 45000)
end)

test("a character that comes in twice is one owner: the minutes are not counted twice", function(s)
  local w = setup(s)
  join(s, w, 1)
  act(s, 1, "buy", 45000, true)
  s:player({session = "s9", name = "P1", character_id = "c1"})
  w.pose.s9 = {x = 0.0, y = 500.0, z = 0.0}
  s:emit("session.character_activated", {session = "s9", character_id = "c1"})
  for i = 1, 5 do
    w.pose.s9 = {x = 0.0, y = 500.0 + (i % 2) * 50, z = 0.0}
    at(w, 1, 500 + (i % 2) * 50)
    s:advance(60000)
  end
  s:emit("session.closed", {session = "s1"})
  s:emit("session.closed", {session = "s9"})
  test.eq(own(w).safe, 125)
end)

test("turned off", function(s)
  local w = setup(s, nil, {enabled = false})
  join(s, w, 1)
  test.fails(function() row(s, 1) end, "unavailable")
end)

-- The server stops at write n of an action; the next one starts with what was written. Whatever n is, the money and the
-- goods agree afterwards.
for _, after in ipairs({false, true}) do
  for n = 1, 6 do
    local how = " (write " .. n .. (after and " arrived)" or " lost)")
    local function restart(w) w.dead, w.stop_at = nil, nil end
    local buy, half, take, sell = world(30000, 20000), world(30000, 20000), world(), world()
    test("stop during a purchase" .. how, function(s)
      s:expect_errors()
      setup(s, buy)
      join(s, buy, 1)
      buy.stop_at, buy.after = buy.writes + n, after
      pcall(act, s, 1, "buy", 45000, true)
    end)
    test("stop during a purchase, restarted" .. how, function(s)
      restart(buy)
      setup(s, buy)
      join(s, buy, 1)
      test.eq(buy.cash.c1 + buy.bank.c1, own(buy) and 5000 or 50000)
      test.eq(buy.store["own:c1"] and buy.store["own:c1"].pending, nil)
    end)
    test("stop during a purchase the bank refuses" .. how, function(s)
      s:expect_errors()
      setup(s, half)
      join(s, half, 1)
      half.stop_at, half.after, half.poor = half.writes + n, after, "bank"
      pcall(act, s, 1, "buy", 45000, true)
    end)
    test("stop during a refused purchase, restarted" .. how, function(s)
      restart(half)
      setup(s, half)
      join(s, half, 1)
      test.eq({half.cash.c1, half.bank.c1, own(half)}, {30000, 20000, nil})
    end)
    test("stop while collecting" .. how, function(s)
      s:expect_errors()
      setup(s, take)
      join(s, take, 1)
      act(s, 1, "buy", 45000, true)
      play(s, take, 1, 10)
      at(take, 1, 5)
      take.stop_at, take.after = take.writes + n, after
      pcall(act, s, 1, "collect")
    end)
    test("stop while collecting, restarted" .. how, function(s)
      restart(take)
      setup(s, take)
      join(s, take, 1)
      local got = take.cash.c1 - 55000
      test.ok(got == 0 or got == 250, got)
      test.ok(own(take).safe + got <= 250, "never both")
      test.ok(own(take).safe + got >= 125, "at most the minutes since the last write are gone")
    end)
    test("stop during a sale" .. how, function(s)
      s:expect_errors()
      setup(s, sell)
      join(s, sell, 1)
      act(s, 1, "buy", 45000, true)
      sell.stop_at, sell.after = sell.writes + n, after
      pcall(act, s, 1, "sell", 27000, true)
    end)
    test("stop during a sale, restarted" .. how, function(s)
      restart(sell)
      setup(s, sell)
      join(s, sell, 1)
      test.eq(sell.bank.c1, own(sell) and 0 or 27000)
    end)
  end
end

test("the shipped places: prices that take hours of play to earn back, suppliers a real drive away", function()
  test.eq(#test.config.businesses, 3)
  for _, b in ipairs(test.config.businesses) do
    test.ok(#b.suppliers == 3 and b.stocked > b.base)
    test.ok(b.price / b.stocked >= 12 * 60, b.id .. " pays itself back in under 12 hours of stocked play")
    for _, p in ipairs(b.suppliers) do
      local d = math.sqrt((p.x - b.at.x) ^ 2 + (p.y - b.at.y) ^ 2)
      test.ok(d > 500 and d < 1200, b.id .. " supplier at " .. d)
    end
  end
end)

-- ---- press E and the person at the place -------------------------------------------------------------------------------------
local function game(s, draws)
  local P = {shown = {}, reacts = {}, npcs = {}, near = {}, spawned = 0, removed = 0}
  s:stub("interact.supported", function() return draws ~= false end, "sixm.interact")
  s:stub("interact.show", function(q)
    if draws == false then return false end
    P.shown[q.id] = copy(q)
    return true
  end, "sixm.interact")
  s:stub("interact.hide", function(q) P.shown[q.id] = nil; return true end, "sixm.interact")
  s:stub("interact.react", function(q) P.reacts[#P.reacts + 1] = q.kind; return true end, "sixm.interact")
  s:stub("npcs.sites", function() return P.no_site and {} or {{name = "biz_cafe"}} end, "sixm.npcs")
  s:stub("npcs.list", function() return copy(P.npcs) end, "sixm.npcs")
  s:stub("npcs.near", function() return copy(P.near) end, "sixm.npcs")
  s:stub("npcs.spawn", function(q)
    P.spawned = P.spawned + 1
    P.npcs = {{entity = 70 + P.spawned, x = q.x, y = q.y, z = q.z, state = "normal", model = q.model}}
    return 70 + P.spawned
  end, "sixm.npcs")
  s:stub("npcs.remove", function() P.npcs = {}; P.removed = P.removed + 1; return true end, "sixm.npcs")
  function P.press(id, option)
    s.queue[#s.queue + 1] = {name = "interact.used", payload = {session = "s1", id = id, option = option, resource = "online.business"}}
    s:_deliver()
  end
  function P.labels(id)
    local out = {}
    for _, o in ipairs((P.shown[id] or {options = {}}).options) do out[#out + 1] = o.label end
    return out
  end
  function P.keys(id)
    local out = {}
    for _, o in ipairs((P.shown[id] or {options = {}}).options) do out[#out + 1] = o.key or "-" end
    return out
  end
  return P
end
local SHOP = {{id = "cafe", name = "Cafe", kind = "Cafe", price = 45000, base = 25, stocked = 60, at = {x = 0.0, y = 0.0, z = 0.0}, shop = {x = 40.0, y = 0.0, z = 1.5},
               suppliers = {{x = 0.0, y = 1000.0, z = 0.0}}}}

test("press E: buy, confirm, collect at the place; no money moves without the second press", function(s)
  local P = game(s)
  P.no_site = true
  local w = setup(s)
  join(s, w, 1, 5)
  s:advance(1000)
  test.eq(P.labels("biz:cafe"), {"Buy  $45,000", "What does it earn?"})
  test.eq({P.shown["biz:cafe"].radius, P.shown["biz:cafe"].vehicle}, {15, true})
  P.press("biz:cafe", "ask")
  test.ok(told(s, 1, "$25 a minute"))
  P.press("biz:cafe", "buy")
  test.eq(P.labels("biz:cafe"), {"Confirm  $45,000"})
  P.press("biz:cafe", "confirm")
  test.eq(own(w), nil, "the press that asked cannot answer")
  s:advance(7000)
  test.eq(P.labels("biz:cafe")[1], "Buy  $45,000", "the question goes away by itself")
  P.press("biz:cafe", "buy")
  s:advance(1000)
  P.press("biz:cafe", "confirm")
  test.eq({own(w).paid, w.cash.c1}, {45000, 55000})
  play(s, w, 1, 10)
  test.eq(P.shown["biz:cafe"], nil, "away: no prompt")
  at(w, 1, 5)
  s:advance(6000)
  test.eq(w.cash.c1, 55000, "not by itself where E does it")
  test.eq(P.labels("biz:cafe"), {"Supply run", "Collect  $250"}, "Manage only with the city page")
  test.eq(P.keys("biz:cafe"), {"G", "E"})
  P.press("biz:cafe", "collect")
  test.eq(w.cash.c1, 55250)
  P.press("biz:cafe", "collect")
  test.eq(w.cash.c1, 55250, "once")
end)

test("prompt_at: the game has its own clerk; the prompt is at the counter, nobody of ours, all of it works", function(s)
  local P = game(s)
  local shop = {}
  for k, v in pairs(SHOP[1]) do shop[k] = v end
  shop.prompt_at, shop.clerk = {x = 41.0, y = 2.0, z = 1.4, radius = 2.2}, {x = 41.0, y = 0.0, z = 1.4, heading = 180.0}
  local w = setup(s, nil, {businesses = {shop}})
  w.store["clerk:cafe"] = {x = 40.0, y = 0.0, z = 1.4, heading = 0.0}  -- recorded before
  join(s, w, 1, 5)
  s.queue[#s.queue + 1] = {name = "online.city.ready", payload = {}, source = "online.city"}
  s:_deliver()
  local function counter() w.pose.s1 = {x = 41.0, y = 3.0, z = 1.4} end
  counter()
  s:advance(3000)
  local q = P.shown["biz:cafe"]
  test.eq({q.x, q.y, q.z, q.radius, q.entity == nil, q.vehicle == nil}, {41.0, 2.0, 1.4, 2.2, true, true})
  test.eq(P.labels("biz:cafe"), {"Buy  $45,000", "What does it earn?"})
  P.press("biz:cafe", "ask")
  test.ok(told(s, 1, "$25 a minute"))
  P.press("biz:cafe", "buy")
  s:advance(1000)
  test.eq(P.labels("biz:cafe"), {"Confirm  $45,000"})
  P.press("biz:cafe", "confirm")
  test.eq(own(w).paid, 45000)
  play(s, w, 1, 10)
  test.eq(P.shown["biz:cafe"], nil, "away: no prompt")
  counter()
  s:advance(1000)
  test.eq(P.labels("biz:cafe"), {"Manage", "Supply run", "Collect  $250"})
  local before = w.cash.c1
  P.press("biz:cafe", "collect")
  test.eq(w.cash.c1, before + 250)
  P.press("biz:cafe", "manage")
  local e
  for _, x in ipairs(s.emitted) do if x.name == "online.city.open" then e = x.payload or x.data end end
  test.eq(e, {session = "s1", tab = "business"})
  P.press("biz:cafe", "supply")
  test.eq(P.labels("biz:cafe"), {"Manage"}, "on the run")
  w.pose.s1 = {x = 41.0, y = 3.0, z = 9.0}
  s:advance(1000)
  test.eq(P.shown["biz:cafe"], nil, "not from the roof")
  test.eq({P.spawned, #P.reacts}, {0, 0}, "nobody made, nobody greets")
  test.ok(not pcall(s.command, s, "business-spot", {"s1", "cafe"}))
  test.eq(P.spawned, 0)
end)

test("Manage asks the city page for its Businesses", function(s)
  local P = game(s)
  local w = setup(s)
  join(s, w, 1)
  act(s, 1, "buy", 45000, true)
  s.queue[#s.queue + 1] = {name = "online.city.ready", payload = {}, source = "online.city"}
  s:_deliver()
  at(w, 1, 5)
  s:advance(1000)
  test.eq({P.labels("biz:cafe"), P.keys("biz:cafe")}, {{"Manage", "Supply run"}, {"E", "G"}})
  play(s, w, 1, 10)
  at(w, 1, 5)
  s:advance(1000)
  test.eq({P.labels("biz:cafe"), P.keys("biz:cafe")}, {{"Manage", "Supply run", "Collect  $250"}, {"E", "G", "B"}}, "money in the safe moves no key")
  act(s, 1, "supply")
  s:advance(1000)
  test.eq({P.labels("biz:cafe"), P.keys("biz:cafe")}, {{"Manage", "Collect  $250"}, {"E", "B"}}, "nor does a run")
  P.press("biz:cafe", "manage")
  local e
  for _, x in ipairs(s.emitted) do if x.name == "online.city.open" then e = x.payload or x.data end end
  test.eq(e, {session = "s1", tab = "business"})
end)

test("supply run: Load and Unload with a press, only stopped and in the car; no press: it happens after a while", function(s)
  local P = game(s)
  P.no_site = true
  local w = setup(s)
  join(s, w, 1)
  act(s, 1, "buy", 45000, true)
  w.car.c1 = {x = 0.0, y = 500.0, z = 0.0}
  act(s, 1, "supply")
  for y = 504, 1000, 4 do at(w, 1, y); s:advance(500) end
  s:advance(1000)
  test.eq({P.labels("biz:run"), P.shown["biz:run"].vehicle, P.shown["biz:run"].title}, {{"Load supplies"}, "only", "Supplier"})
  P.press("biz:run", "load")
  s:advance(500)
  test.eq(P.shown["biz:run"], nil, "loaded")
  for y = 996, 0, -4 do at(w, 1, y); s:advance(500) end
  s:advance(1000)
  test.eq(P.labels("biz:run"), {"Unload"})
  s:advance(5000)
  test.eq(own(w).stock, 0)
  s:advance(6000)
  test.eq(own(w).stock, 60, "a player who does not press loses nothing")
end)

test("supplies: the person hands over the list, and takes the load when they stand by the car", function(s)
  local P = game(s)
  local shop = copy(SHOP)
  shop[1].clerk = {x = 10.0, y = 0.0, z = 0.2, heading = 0.0}
  local w = setup(s, nil, {businesses = shop})
  join(s, w, 1)
  act(s, 1, "buy", 45000, true)
  w.pose.s1 = {x = 9.0, y = 0.0, z = 0.2}
  s:advance(2000)
  P.press("biz:cafe", "supply")
  test.eq(P.reacts, {"greet", "handover"})
  w.car.c1 = {x = 0.0, y = 5.0, z = 0.0}
  drive(s, w, 1, 1000)
  s:advance(9000)
  test.eq(P.shown["biz:run"], nil, "loaded")
  local n = #P.reacts
  drive(s, w, 1, 0)
  s:advance(12000)
  test.eq({own(w).stock, P.reacts[n + 1], #P.reacts}, {60, "handover", n + 1})
end)

test("the person: only where an operator said, never learned from a passer-by; greets once a minute", function(s)
  local P = game(s)
  local w = setup(s, nil, {businesses = SHOP})
  join(s, w, 1, 5)
  w.pose.s1 = {x = 30.0, y = 0.0, z = 0.0}
  P.near = {{entity = 7, x = 32.0, y = 0.0, z = 0.2}}
  s:advance(3000)
  test.eq({P.spawned, w.store["clerk:cafe"]}, {0, nil}, "a passer-by is not a spot")
  for _, bad in ipairs({{x = 32.0, y = 0.0, z = 12.0}, {x = 90.0, y = 0.0, z = 0.0}}) do
    w.pose.s1 = bad
    test.ok(not pcall(s.command, s, "business-spot", {"s1", "cafe"}), "not on a roof, not down the road")
  end
  w.pose.s1 = {x = 32.0, y = 0.0, z = 0.2}
  s:command("business-spot", {"s1", "cafe"})
  w.pose.s1 = {x = 30.0, y = 0.0, z = 0.0}
  s:advance(1500)
  test.eq({P.spawned, P.npcs[1].x, w.store["clerk:cafe"].x}, {1, 32.0, 32.0})
  test.eq({P.shown["biz:cafe"].entity, P.shown["biz:cafe"].radius, #P.reacts}, {71, 2.5, 1})
  s:advance(30000)
  test.eq(#P.reacts, 1)
  s:advance(31000)
  test.eq(P.reacts, {"greet", "greet"})
  -- Buying there; no money: refused by the person.
  w.cash.c1 = 10
  P.press("biz:cafe", "buy")
  local said = s:messages({name = "online.notify", to = "s1"})
  test.eq({P.reacts[#P.reacts], said[#said].data.text, P.labels("biz:cafe")[1]}, {"refuse", "You need $45,000. You have $10", "Buy  $45,000"}, "one line, no question")
  w.cash.c1 = 45000
  P.press("biz:cafe", "buy")
  s:advance(1000)
  P.press("biz:cafe", "confirm")
  test.eq({own(w).paid, P.reacts[#P.reacts]}, {45000, "handover"})
end)

test("the person: at the counter once an operator said so; pushed away is put back; dead for five minutes", function(s)
  local P = game(s)
  local w = setup(s, nil, {businesses = SHOP})
  join(s, w, 1, 5)
  w.pose.s1 = {x = 41.0, y = 2.0, z = 1.4, heading = 90.0}
  test.ok(s:command("business-spot", {"s1", "cafe"}):find("clerk = {x = 41.00, y = 2.00, z = 1.40, heading = 90.0}", 1, true))
  s:advance(1500)
  test.eq({P.spawned, P.npcs[1].x}, {1, 41.0})
  P.npcs[1].x = 60.0
  s:advance(2000)
  test.eq({P.removed == 1, P.npcs[1].x}, {true, 41.0})
  P.npcs[1].state = "dead"
  s:advance(1500)
  test.eq(P.shown["biz:cafe"], nil, "nobody to talk to in the shop")
  local n = P.spawned
  s:advance(200000)
  test.eq(P.spawned, n)
  s:advance(110000)
  test.eq(P.spawned, n + 1)
  s:command("business-spot", {"clear", "cafe"})
  test.eq(w.store["clerk:cafe"], nil)
end)

test("a game without prompts keeps the old way: stop there and the safe is emptied; three seconds to load", function(s)
  local P = game(s, false)
  P.no_site = true
  local w = setup(s)
  join(s, w, 1)
  act(s, 1, "buy", 45000, true)
  play(s, w, 1, 10)
  at(w, 1, 5)
  s:advance(5000)
  test.eq(w.cash.c1, 55250)
  w.car.c1 = {x = 0.0, y = 5.0, z = 0.0}
  act(s, 1, "supply")
  drive(s, w, 1, 1000)
  drive(s, w, 1, 0)
  test.eq(own(w).stock, 60)
end)

test("here and now: the run, and the business one stands at", function(s)
  local w = setup(s)
  join(s, w, 1)
  local function here() return city(s, "city_now", {session = "s1", character_id = "c1"}) end
  test.eq({#here().rows, here().note}, {0, ""})
  act(s, 1, "buy", 45000, true)
  act(s, 1, "supply")
  test.eq({here().rows[1].title, here().rows[1].acts[1].a, here().note}, {"Supply run", "stop", "$0 in the safe"})
  at(w, 1, 5)
  test.eq(here().rows[2].id, "cafe")
end)

test("the map: every business, yours or for sale; sent when that changed", function(s)
  local w = setup(s)
  join(s, w, 1)
  local function layers() return s:messages({to = "s1", name = "online.blips"}) end
  s:advance(3000)
  local l = layers()
  test.eq(#l, 1, "once")
  test.eq({l[1].data.layer, #l[1].data.blips, l[1].data.blips[1].id, l[1].data.blips[1].kind, l[1].data.blips[1].y}, {"businesses", 1, "cafe", "business_sale", 0})
  act(s, 1, "buy", nil, true)
  if not own(w) then act(s, 1, "buy", 45000, true) end
  test.ok(own(w), "bought")
  s:advance(3000)
  l = layers()
  test.eq({#l, l[2].data.blips[1].kind}, {2, "business"}, "yours now")
end)

test("the map: map_blips = false sends none", function(s)
  local w = setup(s, nil, {map_blips = false})
  join(s, w, 1); s:advance(3000)
  test.eq(#s:messages({to = "s1", name = "online.blips"}), 0)
end)

-- 12-24: the server may cut a call off anywhere (its time limit). The payment under way finishes it with the next minute.
for _, c in ipairs({{"store.set", 1}, {"economy.take", 1}, {"store.set", 2}}) do
  test("a purchase cut off at " .. c[1] .. " " .. c[2] .. ": one business for one price", function(s)
    local w = setup(s)
    join(s, w, 1)
    s:cut(c[1], c[2])
    pcall(act, s, 1, "buy", 45000, true)
    s:advance(121000)
    test.eq({w.cash.c1, own(w).paid, w.store["own:c1"].pending}, {55000, 45000})
  end)
end
for _, c in ipairs({{"store.set", 1}, {"store.set", 2}, {"economy.grant", 1}, {"store.set", 3}}) do
  test("collecting cut off at " .. c[1] .. " " .. c[2] .. ": the safe's money once", function(s)
    local w = setup(s)
    join(s, w, 1)
    act(s, 1, "buy", 45000, true)
    play(s, w, 1, 10)
    s:cut(c[1], c[2])
    at(w, 1, 5)
    s:advance(5000)
    s.cuts = nil
    at(w, 1, 500)
    s:advance(121000)
    local had = w.cash.c1 + own(w).safe
    test.ok(had >= 55250 and had <= 55250 + 100, "cash and safe: " .. had)
    test.eq(w.store["own:c1"].pending, nil)
    at(w, 1, 5)
    s:advance(5000)
    local out = 0
    for key, v in pairs(w.store) do if key:find("^out:") then out = out + v end end
    test.eq(out, w.cash.c1 - 55000, "today's limit counts what was taken out")
  end)
end
