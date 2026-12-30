-- Tests of online.dealer: sixm-server --test-resource server/examples/online.dealer

-- Stand-ins: online.garage (room, homes, check, grant), the vehicle list and the economy (cents, request keys replay).
local function services(s, opts)
  opts = opts or {}
  if opts.enabled ~= false then s:config({enabled = true}) end
  local w = {cash = opts.cash or {c1 = 5000000 * 100}, bank = opts.bank or {}, keys = {}, takes = 0, grants = 0,
             cars = {}, capacity = opts.capacity or 6, posed = {s1 = true},
             homes = opts.homes or {c1 = {{id = "key-lento-house", name = "Key Lento House", garage = true},
                                          {id = "vc-heights", name = "VC Heights Apts", garage = false}}}}
  local function count(id) local n = 0 for _, c in ipairs(w.cars) do if c.owner == id then n = n + 1 end end return n end
  local function check(id, o)
    if not ({apc = 1, rhino = 1, ridgway = 1, lazer = 1, valkyrie = 1})[o.model] then error("unsupported: not on the list", 0) end
    if count(id) >= w.capacity then error("full: your garage holds " .. w.capacity .. " cars", 0) end
    if o.session and not w.posed[o.session] then error("no-session: you are not in the world yet", 0) end
  end
  s:dependency("online.garage", {version = "2.1.0", exports = {
    room = function(id) return {cars = count(id), capacity = w.capacity} end,
    homes = function(id) return w.homes[id] or {} end,
    check = function(id, o) check(id, o); return true end,
    grant = function(id, o)
      for _, c in ipairs(w.cars) do if c.key == o.key then return {vehicle_id = c.id, already = true, delivered = c.delivered} end end
      if w.grant_error then error(w.grant_error, 0) end
      check(id, o)
      local c = {id = "v" .. (#w.cars + 1), owner = id, model = o.model, look = o.look, key = o.key, home = o.home,
                 colour = o.colour, delivered = o.session ~= nil or (o.home ~= nil and w.parking_clear == true)}
      w.cars[#w.cars + 1] = c
      return {vehicle_id = c.id, model = c.model, label = c.model, look = c.look, active = true, delivered = c.delivered}
    end}})
  s:stub("vehicles.models", function()
    return {apc = {label = "APC"}, rhino = {label = "Rhino"}, ridgway = {label = "Ridgway"}, lazer = {label = "Lazer"},
            valkyrie = {label = "Valkyrie"}, sedan = {label = "Sedan"}}
  end, "vehicles.read")
  local function acct(kind) assert(kind == "cash" or kind == "bank", "cash or bank"); return kind == "cash" and w.cash or w.bank end
  s:stub("economy.balance", function(q) return {balance = acct(q.kind or "cash")[q.character_id] or 0} end, "economy.read")
  local function move(q, sign)
    local a = acct(q.kind)
    if q.request_key and w.keys[q.request_key] then return {transaction_id = "t", replayed = true} end
    if sign < 0 and (a[q.character_id] or 0) < q.amount then error("insufficient-funds: not enough " .. q.kind, 0) end
    a[q.character_id] = (a[q.character_id] or 0) + sign * q.amount
    if q.request_key then w.keys[q.request_key] = true end
    return {transaction_id = "t", replayed = false}
  end
  s:stub("economy.take", function(q) w.takes = w.takes + 1; return move(q, -1) end, "economy.admin")
  s:stub("economy.grant", function(q)
    if w.refund_error == q.kind then error("refund unavailable", 0) end
    w.grants = w.grants + 1
    return move(q, 1)
  end, "economy.admin")
  s:player({session = "s1", name = "Ada", character_id = "c1"})
  s:player({session = "s2", name = "Bo", character_id = "c2"})
  return w
end
local function ok(r) test.ok(r.ok, (r.code or "") .. ": " .. (r.message or "")); return r.result end
local RHINO = 1500000

test("disabled (the default): every method is unavailable", function(s)
  local w = services(s, {enabled = false})
  test.eq(s:ui("online.dealer.state", {}, "s1").code, "unavailable")
  test.eq(s:ui("online.dealer.buy", {slot = 1, colour = 0, delivery = "now", key = 1}, "s1").code, "unavailable")
  test.eq(w.takes, 0)
  test.eq(test.config.enabled, false, "config.toml ships it off")
end)

test("state: the items on sale by slot, cash and bank, your homes with garages, the garage room", function(s)
  services(s, {bank = {c1 = 250000 * 100}})
  local st = ok(s:ui("online.dealer.state", {}, "s1"))
  test.eq({st.enabled, st.cash, st.bank, st.cars, st.capacity}, {true, 5000000, 250000, 0, 6})
  test.eq(st.cash_only, false, "phone can include the bank for cash_then_bank")
  local slots, models = {}, {}
  for _, it in ipairs(st.items) do slots[#slots + 1] = it.slot; models[#models + 1] = it.model end
  test.eq(slots, {0, 1, 2, 3, 4})
  test.eq(models, {"apc", "rhino", "ridgway", "lazer", "valkyrie"})
  test.eq(st.items[2], {slot = 1, model = "rhino", price = RHINO, air = false, garage = true})
  test.eq({st.items[4].air, st.items[4].garage}, {true, false}, "the Lazer is an aircraft: never to a garage")
  test.eq(st.homes, {{id = "key-lento-house", garage = true}, {id = "vc-heights", garage = false}})
end)

test("state: a model the server does not know is skipped with a log line", function(s)
  local w = services(s)
  s:stub("vehicles.models", function() return {apc = {label = "APC"}, rhino = {label = "Rhino"}} end, "vehicles.read")
  local st = ok(s:ui("online.dealer.state", {}, "s1"))
  test.eq(#st.items, 2)
  local logged = false
  for _, l in ipairs(s.logs) do if tostring(l.text):find("lazer", 1, true) then logged = true end end
  test.ok(logged, "a log line names the skipped model")
end)

test("buy now with cash only: paid, the car granted with the colour's look and delivered, event and notice", function(s)
  local w = services(s)
  s:clear_messages()
  local r = ok(s:ui("online.dealer.buy", {slot = 1, colour = 2, delivery = "now", key = 41}, "s1"))
  test.eq({r.result, r.delivery, r.delivered, r.price, r.cash, r.bank, r.slot, r.colour},
          {"bought", "now", true, RHINO, 5000000 - RHINO, 0, 1, 2})
  test.eq(r.vehicle_id, "v1")
  test.eq(w.cash.c1, (5000000 - RHINO) * 100)
  test.eq({w.cars[1].model, w.cars[1].key, w.cars[1].colour, w.cars[1].look}, {"rhino", "dealer:c1:41", 2, test.config.colours[3].look})
  local e = s:messages({name = "online.dealer.bought", to = "s1"})
  test.eq(e[1].data, {slot = 1, colour = 2, delivery = "now"})
  test.eq(#s:messages({name = "online.notify", to = "s1"}), 1)
  test.eq(s:store_get("pending:c1"), nil)
end)

test("buy: cash first, the rest from the bank", function(s)
  local w = services(s, {cash = {c1 = 1000000 * 100}, bank = {c1 = 800000 * 100}})
  local r = ok(s:ui("online.dealer.buy", {slot = 1, colour = 0, delivery = "now", key = "a"}, "s1"))
  test.eq({w.cash.c1, w.bank.c1}, {0, 300000 * 100})
  test.eq({r.cash, r.bank}, {0, 300000})
end)

test("buy: not enough in cash and bank together is refused, nothing taken", function(s)
  local w = services(s, {cash = {c1 = 1000000 * 100}, bank = {c1 = 400000 * 100}})
  local r = s:ui("online.dealer.buy", {slot = 1, colour = 0, delivery = "now", key = "a"}, "s1")
  test.eq(r.code, "insufficient_funds")
  test.eq({w.takes, w.grants, w.cash.c1, w.bank.c1, #w.cars}, {0, 0, 1000000 * 100, 400000 * 100, 0})
  test.eq(s:store_get("req:c1:a"), nil, "nothing recorded: the same key may be used again")
end)

test("payment = cash: the bank is never touched", function(s)
  s:config({payment = "cash"})
  local w = services(s, {cash = {c1 = 1000000 * 100}, bank = {c1 = 9000000 * 100}})
  test.eq(ok(s:ui("online.dealer.state", {}, "s1")).cash_only, true, "phone must exclude the bank")
  test.eq(s:ui("online.dealer.buy", {slot = 1, colour = 0, delivery = "now", key = "a"}, "s1").code, "insufficient_funds")
  test.eq(w.takes, 0)
end)

test("the same key twice: charged once, the first answer again (no cooldown refusal)", function(s)
  local w = services(s)
  local a = ok(s:ui("online.dealer.buy", {slot = 1, colour = 0, delivery = "now", key = 7}, "s1"))
  local b = ok(s:ui("online.dealer.buy", {slot = 1, colour = 0, delivery = "now", key = 7}, "s1"))
  test.eq(b, a)
  test.eq({w.cash.c1, #w.cars, w.takes}, {(5000000 - RHINO) * 100, 1, 1})
  test.eq(s:ui("online.dealer.buy", {slot = 1, colour = 0, delivery = "now", key = 8}, "s1").code, "too_fast")
  s:advance(3000)
  ok(s:ui("online.dealer.buy", {slot = 2, colour = 0, delivery = "now", key = 8}, "s1"))
  test.eq(#w.cars, 2)
end)

test("garage delivery: storage fallback gives retrieval instructions and never charges twice", function(s)
  local w = services(s)
  local order = {slot = 0, colour = 1, delivery = "garage", home = "key-lento-house", key = 1}
  local r = ok(s:ui("online.dealer.buy", order, "s1"))
  test.eq({r.delivery, r.delivered}, {"garage", false})
  test.eq(w.cars[1].home, "key-lento-house")
  test.ok(s:messages({name = "online.notify", to = "s1"})[1].data.text:find("stored", 1, true))
  w.parking_clear = true
  test.eq(ok(s:ui("online.dealer.buy", order, "s1")), r)
  test.eq({w.takes, #w.cars}, {1, 1})
end)

test("garage delivery: one split payment, one delivery notice for the selected home", function(s)
  local w = services(s, {cash = {c1 = 1000000 * 100}, bank = {c1 = 800000 * 100}})
  w.parking_clear = true
  local order = {slot = 1, colour = 1, delivery = "garage", home = "key-lento-house", key = 1}
  local r = ok(s:ui("online.dealer.buy", order, "s1"))
  test.eq({r.delivery, r.delivered}, {"garage", true})
  test.eq(ok(s:ui("online.dealer.buy", order, "s1")), r)
  test.eq({w.takes, #w.cars, w.cash.c1, w.bank.c1}, {2, 1, 0, 300000 * 100})
  local notices = s:messages({name = "online.notify", to = "s1"})
  test.eq(#notices, 1)
  test.ok(notices[1].data.text:find("chosen home", 1, true))
end)

test("garage delivery refused before payment: an aircraft, no home, a home not yours, a home without a garage", function(s)
  local w = services(s)
  test.eq(s:ui("online.dealer.buy", {slot = 3, colour = 0, delivery = "garage", home = "key-lento-house", key = 1}, "s1").code, "invalid")
  test.eq(s:ui("online.dealer.buy", {slot = 0, colour = 0, delivery = "garage", key = 2}, "s1").code, "no_garage")
  test.eq(s:ui("online.dealer.buy", {slot = 0, colour = 0, delivery = "garage", home = "pegassi-residences", key = 3}, "s1").code, "no_garage")
  test.eq(s:ui("online.dealer.buy", {slot = 0, colour = 0, delivery = "garage", home = "vc-heights", key = 4}, "s1").code, "no_garage")
  test.eq(s:ui("online.dealer.buy", {slot = 0, colour = 0, delivery = "garage", home = "key-lento-house", key = 5}, "s2").code, "no_garage",
          "Bo owns no homes")
  test.eq({w.takes, #w.cars}, {0, 0})
end)

test("invalid requests: no key, a bad slot or colour, an unknown delivery", function(s)
  local w = services(s)
  for _, p in ipairs({{slot = 1, colour = 0, delivery = "now"},
                      {slot = 1, colour = 0, delivery = "now", key = "1:bank"},
                      {slot = 1, colour = 0, delivery = "now", key = "1:bank:refund"},
                      {slot = 1, colour = 0, delivery = "now", key = string.rep("x", 65)},
                      {slot = 1, colour = 0, delivery = "now", key = "a b"},
                      {slot = 5, colour = 0, delivery = "now", key = 1},
                      {slot = 1.5, colour = 0, delivery = "now", key = 1},
                      {slot = 1, colour = 6, delivery = "now", key = 1},
                      {slot = 1, colour = 0, delivery = "later", key = 1}}) do
    test.eq(s:ui("online.dealer.buy", p, "s1").code, "invalid")
  end
  test.eq(w.takes, 0)
end)

test("a full garage is too_many; not in the world for delivery now is unavailable; both before payment", function(s)
  local w = services(s, {capacity = 0})
  test.eq(s:ui("online.dealer.buy", {slot = 1, colour = 0, delivery = "now", key = 1}, "s1").code, "too_many")
  w.capacity = 6
  w.posed.s1 = nil
  test.eq(s:ui("online.dealer.buy", {slot = 1, colour = 0, delivery = "now", key = 2}, "s1").code, "unavailable")
  test.eq(w.takes, 0)
end)

test("a refused grant pays cash and bank back; the same key gives the same failure and takes nothing again", function(s)
  local w = services(s, {cash = {c1 = 1000000 * 100}, bank = {c1 = 800000 * 100}})
  w.grant_error = "failed: the vehicle service is down"
  local r = s:ui("online.dealer.buy", {slot = 1, colour = 0, delivery = "now", key = 9}, "s1")
  test.eq(r.code, "failed")
  test.ok(r.message:find("paid back", 1, true), r.message)
  test.eq({w.cash.c1, w.bank.c1, #w.cars}, {1000000 * 100, 800000 * 100, 0})
  test.ok(w.keys["dealer:c1:9:refund"] and w.keys["dealer:c1:9:bank:refund"], "refunded with the purchase keys")
  w.grant_error = nil
  test.eq(s:ui("online.dealer.buy", {slot = 1, colour = 0, delivery = "now", key = 9}, "s1").code, "failed")
  test.eq({w.cash.c1, w.bank.c1, #w.cars}, {1000000 * 100, 800000 * 100, 0})
end)

test("a purchase interrupted after the price was taken is finished on the next login, never charged twice", function(s)
  local w = services(s)
  local key = "dealer:c1:5"
  w.cash.c1 = w.cash.c1 - RHINO * 100
  w.keys[key] = true
  s:store_set("req:c1:5", {state = "paying", key = key, store = "req:c1:5", slot = 1, colour = 0, delivery = "now",
                           model = "rhino", look = "", price = RHINO, cash = RHINO, bank = 0})
  s:store_set("pending:c1", "req:c1:5")
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  test.eq({#w.cars, w.cars[1].delivered, w.cash.c1}, {1, false, (5000000 - RHINO) * 100})
  test.eq(s:store_get("pending:c1"), nil)
  local r = ok(s:ui("online.dealer.buy", {slot = 1, colour = 0, delivery = "now", key = 5}, "s1"))
  test.eq({r.vehicle_id, #w.cars, w.cash.c1}, {"v1", 1, (5000000 - RHINO) * 100}, "the key's answer, nothing more")
end)

test("a purchase interrupted while refunding is only refunded: never taken again, no car", function(s)
  local w = services(s, {cash = {c1 = 0}, bank = {c1 = 0}})
  local key = "dealer:c1:6"
  w.keys[key], w.keys[key .. ":bank"] = true, true
  s:store_set("req:c1:6", {state = "refunding", refund_parts = "both", key = key, store = "req:c1:6", slot = 1, colour = 0,
                           delivery = "now", model = "rhino", look = "", price = RHINO, cash = 1000000, bank = 500000})
  s:store_set("pending:c1", "req:c1:6")
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  test.eq({w.cash.c1, w.bank.c1, #w.cars, w.takes}, {1000000 * 100, 500000 * 100, 0, 0})
  test.eq(s:store_get("req:c1:6").state, "failed")
  test.eq(s:ui("online.dealer.buy", {slot = 1, colour = 0, delivery = "now", key = 6}, "s1").code, "failed")
  test.eq({w.takes, #w.cars}, {0, 0})
end)

test("a temporary bank refund error keeps the order pending, then retries only the refund", function(s)
  local w = services(s, {cash = {c1 = 1000000 * 100}, bank = {c1 = 800000 * 100}})
  w.grant_error, w.refund_error = "home sold", "bank"
  local order = {slot = 1, colour = 0, delivery = "garage", home = "key-lento-house", key = 7}
  local r = s:ui("online.dealer.buy", order, "s1")
  test.eq(r.code, "failed")
  test.eq(s:store_get("req:c1:7").state, "refunding")
  test.eq(s:store_get("pending:c1"), "req:c1:7")
  s:advance(3000)
  test.eq(s:ui("online.dealer.buy", {slot = 1, colour = 0, delivery = "now", key = 8}, "s1").code, "failed")
  test.eq(s:store_get("pending:c1"), "req:c1:7")
  w.grant_error, w.refund_error = nil, nil
  test.eq(s:ui("online.dealer.buy", order, "s1").code, "failed")
  test.eq(s:store_get("pending:c1"), nil)
  test.eq({w.takes, #w.cars, w.cash.c1, w.bank.c1}, {2, 0, 1000000 * 100, 800000 * 100})
end)

test("every configured slot is 0-5 and unique, every colour has a look in the vehicle-look form", function(s)
  local seen = {}
  for _, it in ipairs(test.config.items) do
    test.ok(it.slot >= 0 and it.slot <= 5 and not seen[it.slot], "item slot " .. it.slot)
    seen[it.slot] = true
    test.ok(it.price > 0 and it.price <= 10000000, "under the server's $10,000,000 transaction limit")
    if it.air then test.eq(it.garage, false, it.model .. ": aircraft never to a garage") end
  end
  test.eq(#test.config.colours, 6)
  for i, c in ipairs(test.config.colours) do
    test.eq(c.slot, i - 1)
    test.ok(c.look:match("^[%x;:,]*$"), c.look)
  end
end)

test("no character: the phone is told so", function(s)
  services(s)
  s:player({session = "s9", name = "Nobody"})
  test.eq(s:ui("online.dealer.state", {}, "s9").code, "no_character")
end)

-- 12-24: the server may cut a call off anywhere (its time limit). The timer finishes the order.
for _, c in ipairs({{"store.set_many", 1}, {"store.set", 1}, {"economy.take", 1}, {"economy.take", 2}, {"online.garage.grant", 1},
                    {"store.set", 2}, {"store.delete", 1}}) do
  test("a purchase cut off at " .. c[1] .. " " .. c[2] .. ": one car for one price, and the next one can be bought", function(s)
    local w = services(s, {cash = {c1 = 1000000 * 100}, bank = {c1 = 2500000 * 100}})
    s:cut(c[1], c[2])
    pcall(s.ui, s, "online.dealer.buy", {slot = 1, colour = 0, delivery = "now", key = "a"}, "s1")
    s.cuts = nil
    s:advance(6000)
    test.eq({#w.cars, w.cash.c1, w.bank.c1}, {1, 0, 2000000 * 100})
    test.eq(s:store_get("pending:c1"), nil)
    ok(s:ui("online.dealer.buy", {slot = 1, colour = 0, delivery = "now", key = "b"}, "s1"))
    s:advance(6000)
    test.eq({#w.cars, w.bank.c1}, {2, 500000 * 100})
  end)
end
for _, c in ipairs({{"store.set", 1}, {"economy.grant", 1}, {"economy.grant", 2}, {"store.set", 2}}) do
  test("a refused car whose refund is cut off at " .. c[1] .. " " .. c[2] .. ": all the money back, once", function(s)
    local w = services(s, {cash = {c1 = 1000000 * 100}, bank = {c1 = 800000 * 100}})
    w.grant_error = "home sold"
    s:cut(c[1], c[2])
    pcall(s.ui, s, "online.dealer.buy", {slot = 1, colour = 0, delivery = "now", key = "a"}, "s1")
    s.cuts = nil
    s:advance(16000)
    test.eq({#w.cars, w.cash.c1, w.bank.c1}, {0, 1000000 * 100, 800000 * 100})
    test.eq(s:store_get("pending:c1"), nil)
  end)
end
