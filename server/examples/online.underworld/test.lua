-- Tests of online.underworld: sixm-server --test-resource server/examples/online.underworld
--
-- A supplier at (0, 0), dealers at (1000, 0) and (2000, 0), a pawn shop at (3000, 0) and a yard at (5000, 0). The money
-- is a small ledger with request keys, as the server's: the same key moves nothing twice. Chances are 0 or 1 here.

local PLACES = {
  {id = "sup", kind = "supplier", name = "Supplier", x = 0.0, y = 0.0, z = 0.0, radius = 30},
  {id = "d1", kind = "dealer", name = "Dealer One", x = 1000.0, y = 0.0, z = 0.0, radius = 30, pays = {palm = 1.5, static = 1.2, coral = 1.2}},
  {id = "d2", kind = "dealer", name = "Dealer Two", x = 2000.0, y = 0.0, z = 0.0, radius = 30, pays = {palm = 1.1, static = 1.6}},
  {id = "pawn", kind = "fence", name = "Pawn", x = 3000.0, y = 0.0, z = 0.0, radius = 30},
  {id = "yard", kind = "yard", name = "Yard", x = 5000.0, y = 0.0, z = 0.0, radius = 30},
}
local function merged(section, over)
  local out = {}
  for k, v in pairs(test.config[section]) do out[k] = v end
  for k, v in pairs(over or {}) do out[k] = v end
  return out
end
local function merged_over(base, over)
  for k, v in pairs(over) do base[k] = v end
  return base
end
local function setup(s, o)
  o = o or {}
  local W = {poses = {}, inst = {}, cash = {}, keys = {}, moves = 0, activity = {}, wanted = {}, seats = {}, near = {}, cars = {}, taken = {},
             states = {}, vitals = {}, handed = {}, on = {}, prompts = {}, shows = 0, reacts = {}, sites = {}, npcs = {}, spawned = {}, accounts = {}}
  s:stub("world.player_pose", function(q) return W.poses[q.session] end, "world.read")
  s:stub("instances.of", function(q) return {instance = W.inst[q.character_id] or "world"} end, "instances.read")
  s:stub("session.get", function(q) return {account_id = W.accounts[q.session] or ("acct-" .. q.session)} end, "sessions.read")
  s:stub("session.list", function() return {} end, "sessions.read")
  s:stub("players.vitals", function(q) return {state = W.vitals[q.character_id] or "alive"} end, "vitals.read")
  s:stub("vehicles.seat_of", function(q) return W.seats[q.character_id] end, "vehicles.read")
  s:stub("vehicles.models", function()
    return o.models or {banshee = {category = "sports", label = "banshee"}, buffalo = {category = "sports", label = "Buffalo"}, bus = {category = "service"}}
  end, "vehicles.read")
  s:stub("combat.raise_wanted", function(q) W.wanted[q.session] = q.level; return true end, "sixm.wanted")
  s:stub("economy.balance", function(q) return {balance = W.cash[q.character_id] or 0} end, "economy.read")
  local function move(sign)
    return function(q)
      if W.down then error("unavailable: ledger", 0) end
      if W.keys[q.request_key] then return {replayed = true} end
      local have = W.cash[q.character_id] or 0
      if have + sign * q.amount < 0 then error("insufficient-funds: not enough cash", 0) end
      W.cash[q.character_id] = have + sign * q.amount
      W.keys[q.request_key] = q
      W.moves = W.moves + 1
      if W.lost_answer then W.lost_answer = nil; error("timeout: no answer", 0) end  -- it moved, the answer did not come
      return {replayed = false}
    end
  end
  s:stub("economy.take", move(-1), "economy.admin")
  s:stub("economy.grant", move(1), "economy.admin")
  s:stub("npcs.sites", function() return W.sites end, "sixm.npcs")
  s:stub("npcs.list", function(q) local n = W.npcs[q.site]; return n and {n} or {} end, "sixm.npcs")
  s:stub("npcs.set_state", function(q) W.states[q.entity] = q.state; return true end, "sixm.npcs")
  s:stub("npcs.remove", function(q) for k, n in pairs(W.npcs) do if n.entity == q.entity then W.npcs[k] = nil end end return true end, "sixm.npcs")
  s:stub("npcs.spawn", function(q)
    W.spawned[#W.spawned + 1] = q
    W.npcs[q.site] = {entity = 900 + #W.spawned, state = "normal", x = q.x, y = q.y, z = q.z}
    return 900 + #W.spawned
  end, "sixm.npcs")
  if not o.old_server then
    s:stub("npcs.near", function(q) W.looked = (W.looked or 0) + 1; return W.near[q.session] or {} end, "sixm.npcs")
    s:stub("npcs.street_car", function(q) local c = W.cars[q.session]; return c and not W.taken[c.entity] and c or nil end, "sixm.npcs")
    s:stub("npcs.take_car", function(q)
      local c = W.cars[q.session]
      if W.on_take then W.on_take() end
      if W.no_take or not c or c.entity ~= q.entity or W.taken[c.entity] then return false end
      W.taken[c.entity] = true
      return true
    end, "sixm.npcs")
  end
  -- Press E: what each player's game draws now, by prompt id. W.old_game[session]: a game that cannot.
  if o.interact ~= false then
    s:stub("interact.show", function(q)
      if (W.old_game or {})[q.session] then return false end
      W.shows = W.shows + 1
      W.prompts[q.session] = W.prompts[q.session] or {}
      W.prompts[q.session][q.id] = q
      return true
    end, "sixm.interact")
    s:stub("interact.hide", function(q) (W.prompts[q.session] or {})[q.id] = nil; return true end, "sixm.interact")
    s:stub("interact.react", function(q) W.reacts[#W.reacts + 1] = {q.session, q.entity, q.kind}; return true end, "sixm.interact")
  end
  s:dependency("gameplay.characters", {exports = {}})
  s:dependency("online.activities", {exports = {activity_of = function(id) return W.activity[id] end}})
  s:dependency("online.robberies", {exports = {
    goods_open = function() return not o.no_goods end,
    goods = function(id, on)
      if W.robberies_down then error("not running", 0) end
      if on ~= nil then W.on[id] = on end
      return {on = W.on[id] == true, total = W.handed[id] or 0}
    end}})
  s:config({map_all = o.map_all, blip_m = o.blip_m, places = o.places or PLACES,
            drugs = merged("drugs", o.drugs or {swing = 0, report_chance = 0}),
            street = merged("street", merged_over({buyers = 1}, o.street or {refuse = 0, report_chance = 0, gap_s = 0})),
            cars = merged("cars", o.cars or {models = 0, classes = 1}),
            fence = merged("fence", o.fence or {rate_min = 1, rate_max = 1})})
  s:start()
  return W
end
local function at(W, session, x, y) W.poses[session] = {x = x, y = y or 0, z = 0, speed_mps = 0} end
local function join(s, W, session, dollars, x)
  s:player({session = session, name = session, character_id = "c-" .. session})
  W.cash["c-" .. session] = (dollars or 0) * 100
  at(W, session, x or 0)
  s:emit("session.character_activated", {session = session, character_id = "c-" .. session})
end
local function leave(s, session) s:leave(session); s:emit("session.closed", {session = session}) end
local function act(s, session, name, p)
  s:advance(300)
  p = p or {}
  p.act = name
  return s:ui("online.underworld.act", p, session)
end
local function ok(r) test.ok(r.ok, tostring(r.code) .. ": " .. tostring(r.message) .. tostring(r.error or "")); return r.result end
local function no(r, pattern)
  test.ok(not r.ok and r.code ~= "handler_failed", "refused: " .. tostring(r.error or r.result and r.result.text))
  test.ok(tostring(r.message):find(pattern), "'" .. tostring(r.message) .. "' says " .. pattern)
end
local function state(s, session) return ok(s:ui("online.underworld.state", {}, session)) end
local function have(s, session, good) for _, g in ipairs(state(s, session).goods) do if g.id == good then return g.have end end end
local function cash(W, session) return (W.cash["c-" .. session] or 0) / 100 end
local function told(s, session, pattern)
  for _, m in ipairs(s:messages({to = session, name = "online.notify"})) do if m.data.text:find(pattern) then return true end end
  return false
end

test("buy at the supplier, sell at a dealer: the money and the goods add up", function(s)
  local W = setup(s)
  join(s, W, "a", 1000)
  local r = ok(act(s, "a", "buy", {good = "palm", n = 10}))
  test.eq(cash(W, "a"), 400, "10 x $60")
  test.eq(r.carried, 10)
  no(act(s, "a", "sell", {good = "palm", n = 10}), "Go to a dealer")
  at(W, "a", 1000)
  ok(act(s, "a", "sell", {good = "palm", n = 4}))
  test.ok(cash(W, "a") > 755 and cash(W, "a") <= 760, "4 x just under $90: " .. cash(W, "a"))
  test.eq(have(s, "a", "palm"), 6)
  no(act(s, "a", "sell", {good = "coral", n = 1}), "You have no Coral")
end)

test("the bag has a limit, and so have the hour and the money", function(s)
  local W = setup(s, {drugs = {swing = 0, report_chance = 0, buy_hourly = 50, carry = 40}})
  join(s, W, "a", 100000)
  ok(act(s, "a", "buy", {good = "palm", n = 1000}))
  test.eq(have(s, "a", "palm"), 40, "only what fits")
  no(act(s, "a", "buy", {good = "palm", n = 1}), "You carry 40")
  at(W, "a", 1000); ok(act(s, "a", "sell", {good = "palm", n = 40})); at(W, "a", 0)
  no(act(s, "a", "buy", {good = "palm", n = 11}), "right now")
  ok(act(s, "a", "buy", {good = "palm", n = 10}))
  join(s, W, "b", 100)
  local r = act(s, "b", "buy", {good = "palm", n = 5})
  test.eq(r.code, "insufficient_funds")
  test.eq(cash(W, "b"), 100)
  test.eq(have(s, "b", "palm"), 0, "no money, no goods")
  ok(act(s, "b", "buy", {good = "palm", n = 1}))
end)

test("a refused purchase does not use up the hour", function(s)
  local W = setup(s, {drugs = {swing = 0, report_chance = 0, buy_hourly = 10}})
  join(s, W, "a", 0)
  for _ = 1, 5 do test.eq(act(s, "a", "buy", {good = "palm", n = 10}).code, "insufficient_funds") end
  W.cash["c-a"] = 100000
  ok(act(s, "a", "buy", {good = "palm", n = 10}))
end)

test("a dealer who bought a lot pays everyone less, and forgets with time", function(s)
  local W = setup(s)
  join(s, W, "a", 100000)
  join(s, W, "b", 100000, 1000)
  local before = state(s, "b").goods[3].price
  ok(act(s, "a", "buy", {good = "coral", n = 40}))
  at(W, "a", 1000)
  local got = cash(W, "a")
  ok(act(s, "a", "sell", {good = "coral", n = 40}))
  got = cash(W, "a") - got
  test.ok(got < 40 * before and got > 0.85 * 40 * before, "each unit a little less than the one before")
  local after = state(s, "b").goods[3].price
  test.ok(after < before * 0.92, "the other player sees it too: " .. before .. " -> " .. after)
  at(W, "b", 2000)
  test.eq(state(s, "b").goods[2].price, 224, "another dealer is not touched")
end)

test("a dealer forgets half in sat_half_s, also across a restart", function(s)
  s:store_set("sat:d1", {v = 60000, t = os.time() - 1200})
  local W = setup(s)
  join(s, W, "a", 0, 1000)
  local p = state(s, "a").goods[1].price
  test.ok(math.abs(p - 90 * 0.75) <= 1, "half forgotten: 25% less instead of 50%: " .. p)
end)

test("selling in many small deals pays no more than in one", function(s)
  local W = setup(s)
  join(s, W, "a", 100000)
  ok(act(s, "a", "buy", {good = "static", n = 20}))
  at(W, "a", 1000)
  s:store_set("sat:d1", {v = 0, t = os.time()})
  local start = cash(W, "a")
  for _ = 1, 20 do ok(act(s, "a", "sell", {good = "static", n = 1})) end
  local small = cash(W, "a") - start
  at(W, "a", 0)
  ok(act(s, "a", "buy", {good = "static", n = 20}))
  at(W, "a", 2000)  -- the second dealer pays 1.6 / 1.2 of the first for the same goods, untouched so far
  start = cash(W, "a")
  ok(act(s, "a", "sell", {good = "static", n = 20}))
  local one = (cash(W, "a") - start) * 1.2 / 1.6
  test.ok(small <= one + 1 and small > one - 25, small .. " in twenty deals, " .. one .. " in one")
end)

test("every supplier is a trip away from every dealer: standing still never pays", function(s)
  setup(s)
  for _, a in ipairs(test.config.places) do
    if a.kind == "supplier" then
      for _, b in ipairs(test.config.places) do
        if b.kind == "dealer" then
          test.ok(math.sqrt((a.x - b.x) ^ 2 + (a.y - b.y) ^ 2) > 800, a.id .. " to " .. b.id .. " is a trip")
        end
      end
    end
  end
end)

test("haggling: one try, kept over a rejoin; won, final or sent away", function(s)
  local W = setup(s, {drugs = {swing = 0, report_chance = 0, haggle_win = 1, haggle_walk = 0}})
  join(s, W, "a", 10000)
  ok(act(s, "a", "buy", {good = "palm", n = 10}))
  at(W, "a", 1000)
  local p = state(s, "a").goods[1].price
  ok(act(s, "a", "haggle"))
  test.eq(state(s, "a").goods[1].price, math.floor(p * 1.08))
  no(act(s, "a", "haggle"), "last word")
  leave(s, "a")
  s:player({session = "a2", name = "a", character_id = "c-a"})
  at(W, "a2", 1000)
  s:emit("session.character_activated", {session = "a2", character_id = "c-a"})
  no(act(s, "a2", "haggle"), "last word")
  test.eq(state(s, "a2").goods[1].price, math.floor(p * 1.08), "and the price stays")
end)
test("haggling: sent away closes this dealer for this player only", function(s)
  local W = setup(s, {drugs = {swing = 0, report_chance = 0, haggle_win = 0, haggle_walk = 1}})
  join(s, W, "a", 10000)
  join(s, W, "b", 10000)
  ok(act(s, "a", "buy", {good = "palm", n = 5})); ok(act(s, "b", "buy", {good = "palm", n = 5}))
  at(W, "a", 1000); at(W, "b", 1000)
  ok(act(s, "a", "haggle"))
  no(act(s, "a", "sell", {good = "palm", n = 5}), "does not want to see you")
  test.eq(have(s, "a", "palm"), 5, "nothing lost")
  test.ok(state(s, "a").place.closed)
  ok(act(s, "b", "sell", {good = "palm", n = 5}))
end)
test("haggling every time earns no more than about 5% for a macro (the shipped numbers)", function(s)
  setup(s)
  local d, t = test.config.drugs, test.config.street
  local dealer = d.haggle_win * d.haggle_up
  test.ok(dealer <= 0.05, "dealer: +" .. dealer)
  local street = t.haggle_win * (1 + t.haggle_up) + (1 - t.haggle_win - t.haggle_walk)
  test.ok(street < 1, "a person: worth " .. street .. " of the first offer")
end)

test("death costs half, an arrest three quarters, once per arrest", function(s)
  local W = setup(s)
  join(s, W, "a", 100000)
  ok(act(s, "a", "buy", {good = "palm", n = 21}))
  s:emit("gameplay.player.died", {character_id = "c-a", source = "x"})
  test.eq(have(s, "a", "palm"), 10)
  test.ok(told(s, "a", "You died"))
  s:emit("sixm.wanted.changed", {session = "a", character_id = "c-a", level = 0, was = 2, reason = "arrested"})
  s:emit("sixm.police.arrested", {session = "a", character_id = "c-a", level = 2})
  test.eq(have(s, "a", "palm"), 2, "three quarters of 10, rounded up, once")
  s:emit("gameplay.player.died", {character_id = "c-a"})
  s:emit("gameplay.player.died", {character_id = "c-a"})
  test.eq(have(s, "a", "palm"), 0)
end)

test("leaving and coming back keeps the bag: no loss, no copy", function(s)
  local W = setup(s)
  join(s, W, "a", 1000)
  ok(act(s, "a", "buy", {good = "palm", n = 8}))
  leave(s, "a")
  s:emit("gameplay.player.died", {character_id = "c-a"})  -- a death told late still counts
  join(s, W, "a", 0)
  test.eq(have(s, "a", "palm"), 4)
end)

test("money in doubt: the same key is asked again, never paid twice, never lost", function(s)
  local W = setup(s)
  join(s, W, "a", 1000)
  W.lost_answer = true  -- the ledger took the money, the answer was lost
  no(act(s, "a", "buy", {good = "palm", n = 5}), "bag shortly")
  test.eq(cash(W, "a"), 700)
  s:advance(30000)
  test.eq(have(s, "a", "palm"), 5, "the goods came")
  test.eq(cash(W, "a"), 700, "paid once")
  at(W, "a", 1000)
  W.down = true
  ok(act(s, "a", "sell", {good = "palm", n = 5}))
  test.eq(have(s, "a", "palm"), 0)
  no(act(s, "a", "sell", {good = "palm", n = 5}), "still being paid")
  test.eq(cash(W, "a"), 700)
  leave(s, "a")
  W.down = nil
  W.cash["c-a"] = 0
  s:player({session = "a", name = "a", character_id = "c-a"})
  s:emit("session.character_activated", {session = "a", character_id = "c-a"})
  local got = cash(W, "a")
  test.ok(got > 440 and got <= 450, "paid at the next login: " .. got)
  s:advance(120000)
  test.eq(cash(W, "a"), got, "once")
end)

test("a macro: two clicks at once are one deal", function(s)
  local W = setup(s)
  join(s, W, "a", 1000)
  ok(act(s, "a", "buy", {good = "palm", n = 1}))
  no(s:ui("online.underworld.act", {act = "buy", good = "palm", n = 1}, "a"), "Not so fast")
  test.eq(have(s, "a", "palm"), 1)
end)

test("where and when nobody deals: stars, down, a race, another world, a car, on the move, far away", function(s)
  local W = setup(s)
  join(s, W, "a", 1000)
  local function refused(pattern) no(act(s, "a", "buy", {good = "palm", n = 1}), pattern) end
  s:emit("sixm.wanted.changed", {session = "a", character_id = "c-a", level = 2, was = 0, source = "own"})
  refused("Lose the police")
  s:emit("sixm.wanted.changed", {session = "a", character_id = "c-a", level = 0, was = 2, reason = "escaped"})
  W.vitals["c-a"] = "dead"; refused("You are down"); W.vitals["c-a"] = nil
  W.activity["c-a"] = "race"; refused("Finish your activity"); W.activity["c-a"] = nil
  W.inst["c-a"] = "solo:c-a"; refused("Not here"); W.inst["c-a"] = nil
  W.seats["c-a"] = {vehicle_id = "v", seat = 0}; refused("Get out of the car"); W.seats["c-a"] = nil
  W.cars.a = {entity = 5, model = "banshee", x = 0, y = 0, z = 0, speed = 0}; refused("Get out of the car"); W.cars.a = nil
  W.poses.a.speed_mps = 9; refused("Stand still"); W.poses.a.speed_mps = 0
  at(W, "a", 40); refused("Go to a supplier")
  W.poses.a = nil; refused("does not know where")
  at(W, "a", 0)
  test.eq(W.moves, 0, "nothing moved")
  test.eq(act(s, "a", "buy", {good = "gold", n = 1}).code, "invalid")
  test.eq(act(s, "a", "buy", {good = "palm", n = 0}).code, "invalid")
  test.eq(act(s, "a", "buy", {good = "palm", n = -5}).code, "invalid")
  test.eq(act(s, "a", "settle").code, "invalid")
  ok(act(s, "a", "buy", {good = "palm", n = 1}))
end)

test("a reported deal raises the stars", function(s)
  local W = setup(s, {drugs = {swing = 0, report_chance = 1}})
  join(s, W, "a", 1000)
  ok(act(s, "a", "buy", {good = "palm", n = 1}))
  test.eq(W.wanted.a, nil, "the supplier's place is quiet")
  at(W, "a", 1000)
  ok(act(s, "a", "sell", {good = "palm", n = 1}))
  test.eq(W.wanted.a, 2)
  test.ok(told(s, "a", "called the police"))
end)

-- ---- people in the street -------------------------------------------------------------------------------------------
test("a person in the street: an offer, a deal, each person once for everyone", function(s)
  local W = setup(s, {interact = false})
  join(s, W, "a", 1000); join(s, W, "b", 1000)
  ok(act(s, "a", "buy", {good = "palm", n = 10})); ok(act(s, "b", "buy", {good = "palm", n = 10}))
  at(W, "a", 500); at(W, "b", 500)
  no(act(s, "a", "ask"), "someone new")
  local looked = W.looked
  no(act(s, "a", "ask"), "Not so fast")
  test.eq(W.looked, looked, "nobody near: the server does not look again at once")
  s:advance(1000)
  W.near.a = {{entity = 70, x = 501, y = 0, z = 0, distance = 1}}; W.near.b = W.near.a
  local before = cash(W, "a")
  local r = ok(act(s, "a", "ask"))
  test.ok(r.offer and r.offer.n >= 1 and r.offer.n <= 3, "an offer")
  test.ok(r.offer.dollars >= math.floor(60 * 1.25 * r.offer.n) and r.offer.dollars <= 60 * 1.55 * r.offer.n, "in the range")
  no(act(s, "b", "ask"), "someone new")
  ok(act(s, "a", "offer_yes"))
  test.eq(cash(W, "a"), before + r.offer.dollars)
  test.eq(have(s, "a", "palm"), 10 - r.offer.n)
  no(act(s, "a", "offer_yes"), "Nobody is asking")
  no(act(s, "a", "ask"), "someone new")
end)

test("an offer ends: time, distance, stars, goods gone; the police may be called and the person runs", function(s)
  local W = setup(s, {street = {refuse = 0, report_chance = 1, gap_s = 0}})
  join(s, W, "a", 1000)
  ok(act(s, "a", "buy", {good = "palm", n = 10}))
  local function offer(entity) at(W, "a", 500); W.near.a = {{entity = entity, x = 501, y = 0, z = 0, distance = 1}}; return ok(act(s, "a", "ask")).offer end
  offer(1); s:advance(21000); no(act(s, "a", "offer_yes"), "walked off")
  offer(2); at(W, "a", 520); no(act(s, "a", "offer_yes"), "walked off")
  offer(3); s:emit("sixm.wanted.changed", {session = "a", character_id = "c-a", level = 1}); no(act(s, "a", "offer_yes"), "police")
  s:emit("sixm.wanted.changed", {session = "a", character_id = "c-a", level = 0, reason = "escaped"})
  offer(4); s:emit("gameplay.player.died", {character_id = "c-a"}); no(act(s, "a", "offer_yes"), "Nobody is asking")
  offer(5); ok(act(s, "a", "offer_no")); no(act(s, "a", "offer_yes"), "Nobody is asking")
  local o = offer(6)
  test.ok(o)
  ok(act(s, "a", "offer_yes"))
  test.eq(W.states[6], "flee")
  test.eq(W.wanted.a, 1)
end)

test("haggling with a person: once; the hourly limit is the account's, not the character's", function(s)
  local W = setup(s, {street = {refuse = 0, report_chance = 0, gap_s = 0, hourly = 2, haggle_win = 1, haggle_walk = 0}})
  W.accounts.a, W.accounts.b = "same", "same"
  join(s, W, "a", 5000); join(s, W, "b", 5000)
  ok(act(s, "a", "buy", {good = "palm", n = 20})); ok(act(s, "b", "buy", {good = "palm", n = 20}))
  at(W, "a", 500); at(W, "b", 500)
  local n = 0
  local function sell(who)
    n = n + 1
    W.near[who] = {{entity = n, x = 501, y = 0, z = 0, distance = 1}}
    ok(act(s, who, "ask"))
    return act(s, who, "offer_yes")
  end
  W.near.a = {{entity = 99, x = 501, y = 0, z = 0, distance = 1}}
  local first = ok(act(s, "a", "ask")).offer.dollars
  test.eq(ok(act(s, "a", "haggle")).offer.dollars, math.floor(first * 1.2))
  no(act(s, "a", "offer_haggle"), "Take it or leave it")
  ok(act(s, "a", "offer_yes"))
  ok(sell("a"))
  no(sell("b"), "Word is out")
  test.eq(have(s, "b", "palm"), 20, "nothing sold, nothing lost")
end)

-- ---- the stash ------------------------------------------------------------------------------------------------------
test("the stash: only inside your own home; death does not touch it", function(s)
  local W = setup(s)
  join(s, W, "a", 10000)
  ok(act(s, "a", "buy", {good = "palm", n = 30}))
  no(act(s, "a", "stash", {good = "palm", n = 30}), "inside your home")
  W.inst["c-a"] = "home:c-b"
  no(act(s, "a", "stash", {good = "palm", n = 30}), "inside your home")
  W.inst["c-a"] = "home:c-a"
  ok(act(s, "a", "stash", {good = "palm", n = 30}))
  s:emit("gameplay.player.died", {character_id = "c-a"})
  local g = state(s, "a").goods[1]
  test.ok(g.have == 0 and g.stash == 30, "safe at home")
  ok(act(s, "a", "unstash", {good = "palm", n = 1000}))
  no(act(s, "a", "unstash", {good = "palm", n = 1}), "No Palm there")
  test.eq(have(s, "a", "palm"), 30)
end)
test("the stash is full, the bag is full", function(s)
  s:store_set("c:c-a", {goods = {palm = 40}, stash = {coral = 110}, loot = 0, n = 0})
  local W = setup(s)
  join(s, W, "a", 0)
  W.inst["c-a"] = "home:c-a"
  no(act(s, "a", "unstash", {good = "coral", n = 5}), "No room")
  ok(act(s, "a", "stash", {good = "palm", n = 40}))
  local st = state(s, "a").goods
  test.ok(st[1].have == 30 and st[1].stash == 10 and st[3].stash == 110, "120 units at most")
end)

-- ---- the fence ------------------------------------------------------------------------------------------------------
test("jewellery: every handed over dollar arrives once and is sold once, over crashes and rejoins", function(s)
  local W = setup(s)
  join(s, W, "a", 0)
  test.eq(state(s, "a").jewels, false, "cash unless chosen")
  ok(act(s, "a", "jewels"))
  test.eq(W.on["c-a"], true)
  W.handed["c-a"] = 5000
  test.eq(state(s, "a").loot, 5000); test.eq(state(s, "a").loot, 5000)
  no(act(s, "a", "fence"), "pawn shop")
  leave(s, "a")
  W.handed["c-a"] = 6000  -- the payment arrived while they were gone
  join(s, W, "a", 0, 3000)
  ok(act(s, "a", "fence"))
  test.eq(cash(W, "a"), 6000)
  no(act(s, "a", "fence"), "no jewellery")
  W.robberies_down = true
  test.eq(state(s, "a").loot, 0)
  no(act(s, "a", "jewels"), "Try again")
  W.robberies_down = nil
  ok(act(s, "a", "jewels"))
  test.eq(W.on["c-a"], false, "back to cash")
end)
test("jewellery is lost in part on the way, also what was not looked at yet", function(s)
  local W = setup(s)
  join(s, W, "a", 0)
  W.handed["c-a"] = 1000
  s:emit("sixm.police.arrested", {session = "a", character_id = "c-a"})
  test.eq(state(s, "a").loot, 250)
  test.ok(test.config.fence.rate_max <= 1.1, "about what the robbery was worth")
end)
test("a server whose robberies hand nothing over has no pawn shops", function(s)
  local W = setup(s, {no_goods = true})
  join(s, W, "a", 0, 3000)
  test.eq(state(s, "a").fence, false)
  no(act(s, "a", "fence"), "pawn shop")
  no(act(s, "a", "jewels"), "Not on this server")
end)

-- ---- stolen cars ----------------------------------------------------------------------------------------------------
local function drive(s, W, session, entity, from, to, speed, model)
  local steps = math.max(1, math.floor(math.abs(to - from) / (speed * 0.5)))
  for i = 0, steps do
    local x = from + (to - from) * i / steps
    at(W, session, x)
    W.cars[session] = {entity = entity, model = model or "banshee", x = x, y = 0, z = 0, speed = speed}
    s:advance(500)
  end
end
local function stop(s, W, session)  -- ordinary braking
  local c = W.cars[session]
  while c.speed > 0 do c.speed = math.max(0, c.speed - 5); c.x = c.x + 0.5; s:advance(500) end
end

test("a street car on the list, driven to the yard in one piece, is paid once and leaves the street", function(s)
  local W = setup(s)
  join(s, W, "a", 0, 4000)
  local list = state(s, "a").cars
  test.eq(#list, 1); test.eq(list[1].name, "Any sports car"); test.eq(list[1].dollars, 1920)
  drive(s, W, "a", 50, 4000, 5000, 20)
  no(act(s, "a", "car"), "Stop the car")
  stop(s, W, "a")
  local r = ok(act(s, "a", "car"))
  test.eq(cash(W, "a"), 1920)
  test.ok(W.taken[50], "taken off the street")
  test.ok(r.cars[1].done)
  no(act(s, "a", "car"), "Bring a car")
end)

test("cars that can never be sold: your own or a spawned one, a passenger's, one off the list, one from the yard's door", function(s)
  local W = setup(s)
  join(s, W, "a", 0, 5000)
  no(act(s, "a", "car"), "Bring a car")
  W.seats["c-a"] = {vehicle_id = "v1", seat = 0}  -- a garage, dealer or F8 car: a vehicle of the server's, no street car
  no(act(s, "a", "car"), "not yours")
  W.seats["c-a"] = nil
  drive(s, W, "a", 51, 4000, 5000, 20, "bus"); stop(s, W, "a")
  no(act(s, "a", "car"), "Not on his list")
  drive(s, W, "a", 52, 4900, 5000, 2); stop(s, W, "a")
  no(act(s, "a", "car"), "Too close: take one at least 250 m")
  drive(s, W, "a", 53, 4700, 5000, 60); stop(s, W, "a")
  no(act(s, "a", "car"), "a little longer")
  test.eq(W.moves, 0)
end)

test("the next car: a cooldown per account; the same order once; a friend cannot sell the same car again", function(s)
  local W = setup(s)
  join(s, W, "a", 0, 4000); join(s, W, "b", 0, 5000)
  drive(s, W, "a", 60, 4000, 5000, 20); stop(s, W, "a")
  ok(act(s, "a", "car"))
  W.cars.b = {entity = 60, model = "banshee", x = 5000, y = 0, z = 0, speed = 0}
  no(act(s, "b", "car"), "Bring a car")
  drive(s, W, "a", 61, 4000, 5000, 20); stop(s, W, "a")
  no(act(s, "a", "car"), "one already")
  s:store_set("cars:o:" .. os.time() // 1800 .. ":c1:acct-a", nil)
  no(act(s, "a", "car"), "no car from you for")
  test.ok(not W.taken[61], "a refused car stays yours")
  -- The server says no at the last moment (someone else's car now): nothing is paid and nothing is used up.
  drive(s, W, "b", 62, 4000, 5000, 20); stop(s, W, "b")
  W.no_take = true
  no(act(s, "b", "car"), "Stay in the car")
  W.no_take = nil
  ok(act(s, "b", "car"))
end)

test("a stolen car's payment is written down before the car goes", function(s)
  local W = setup(s)
  local set, refuse = s.natives["store.set"].fn, false
  s.natives["store.set"].fn = function(k, ...)
    if refuse and k == "c:c-a" then error("unavailable: the store", 0) end
    return set(k, ...)
  end
  join(s, W, "a", 0, 4000)
  drive(s, W, "a", 90, 4000, 5000, 20); stop(s, W, "a")
  -- The store refuses: the car stays, nothing is used up.
  refuse = true
  no(act(s, "a", "car"), "Try again")
  test.ok(not W.taken[90], "no debt on paper, no car taken")
  -- The car is not taken and the store refuses to forget the debt: it is never paid.
  refuse, W.no_take = false, true
  W.on_take = function() refuse = true end
  no(act(s, "a", "car"), "Stay in the car")
  test.ok(s:store_get("c:c-a").pend, "still on paper")
  refuse, W.no_take = false, nil
  s:advance(61000)
  test.eq(cash(W, "a"), 0, "no car, no money"); test.eq(s:store_get("c:c-a").pend, nil)
  -- Taken: the debt was there first, so a ledger that is down (or a server that stops here) pays later, once.
  local first
  W.on_take = function() first = s:store_get("c:c-a").pend; W.down = true end
  ok(act(s, "a", "car"))
  test.eq(first and first.dollars, 1920, "written down first")
  test.eq(cash(W, "a"), 0)
  W.down = false
  s:advance(61000)
  test.eq(cash(W, "a"), 1920); test.eq(W.moves, 1)
end)

test("condition: hard hits cost, braking, lag, gaps and stale positions never do", function(s)
  local W = setup(s)
  join(s, W, "a", 0, 4000)
  local function look() return state(s, "a").car.condition end
  drive(s, W, "a", 70, 3000, 3200, 30)
  local c = W.cars.a
  -- Lag: the position stands still for two seconds, then the car is 40 m on and slow.
  s:advance(2000)
  c.x, c.speed = c.x + 40, 0; s:advance(500)
  test.eq(look(), 100, "a stale stretch is no hit")
  drive(s, W, "a", 70, 3300, 3500, 30)
  stop(s, W, "a")
  test.eq(look(), 100, "braking is no hit")
  drive(s, W, "a", 70, 3500, 3700, 30)
  local saved = W.cars.a; W.cars.a = nil; s:advance(3000)  -- out of the server's sight
  W.cars.a = saved; saved.x, saved.speed = saved.x + 60, 0; s:advance(500)
  test.eq(look(), 100, "a gap is no hit")
  drive(s, W, "a", 70, 3800, 4000, 30)
  c = W.cars.a
  c.x, c.speed = c.x + 5, 3; s:advance(500)  -- 27 m/s gone in half a second
  test.eq(look(), 88, "a crash")
  for i = 1, 10 do drive(s, W, "a", 70, 4000 + i * 10, 4010 + i * 10, 30); c = W.cars.a; c.x, c.speed = c.x + 5, 0; s:advance(500) end
  test.eq(look(), 40, "never below the floor")
end)

test("the hourly number of cars", function(s)
  local W = setup(s, {cars = {models = 0, classes = 1, hourly = 0}})
  join(s, W, "a", 0, 4000)
  drive(s, W, "a", 80, 4000, 5000, 20); stop(s, W, "a")
  no(act(s, "a", "car"), "Enough cars")
  test.ok(not W.taken[80])
end)

test("an older server without the street functions: no cars, no people, the rest works", function(s)
  local W = setup(s, {old_server = true})
  join(s, W, "a", 1000)
  ok(act(s, "a", "buy", {good = "palm", n = 5}))
  local st = state(s, "a")
  test.eq(#st.cars, 0); test.eq(st.street, false)
  at(W, "a", 500)
  no(act(s, "a", "ask"), "Not on this server")
  at(W, "a", 1000)
  ok(act(s, "a", "sell", {good = "palm", n = 5}))
end)

-- ---- places, page, chat ---------------------------------------------------------------------------------------------
-- What this player can press E at: "title: id=label | id=label" per prompt, sorted.
local function prompt(W, session)
  local out = {}
  for _, q in pairs(W.prompts[session] or {}) do
    local o = {}
    for _, x in ipairs(q.options) do o[#o + 1] = x.id .. "=" .. x.label end
    out[#out + 1] = (q.title or "") .. ": " .. table.concat(o, " | ")
  end
  table.sort(out)
  return table.concat(out, "; ")
end
-- The keys of one prompt, in the order of its options.
local function keys(W, session, id)
  local out = {}
  for _, x in ipairs((W.prompts[session][id] or {options = {}}).options) do out[#out + 1] = x.id .. "=" .. (x.key or "-") end
  return table.concat(out, " ")
end
local function press(s, W, session, id, option)
  s:advance(600)
  s:emit("interact.used", {session = session, id = id, option = option, resource = "online.underworld"})
end
local function reacted(W, session, entity, kind)
  local n = 0
  for _, r in ipairs(W.reacts) do if r[1] == session and r[2] == entity and r[3] == kind then n = n + 1 end end
  return n
end
local function last_told(s, session)
  local m = s:messages({to = session, name = "online.notify"})
  return #m > 0 and m[#m].data.text or ""
end

test("a player's position never puts a person anywhere: passers-by, roofs and spots 1.0 learned are ignored", function(s)
  s:store_set("spot:d1", {x = 1020, y = 0, z = 6, heading = 0})   -- learned on a roof
  s:store_set("spot:d2", {x = 2025, y = 0, z = 0, heading = 0})   -- learned from a passer-by
  local W = setup(s)
  W.sites = {{name = "uw_d1"}, {name = "uw_d2"}}
  W.near.a = {{entity = 1, x = 1002, y = 0, z = 0, distance = 2}}
  join(s, W, "a", 1000, 1000)
  s:advance(60000)
  at(W, "a", 2000); s:advance(5000)
  test.eq(#W.spawned, 0)
  test.eq(s:store_get("spot:d1"), nil); test.eq(s:store_get("spot:d2"), nil, "gone for good")
  test.eq(W.prompts.a["uw:d2"].x, 2000, "the deal is at the place itself")
end)

test("an operator says where a person stands: he is the one to talk to, is put back when pushed, replaced when dead", function(s)
  local W = setup(s)
  W.sites = {{name = "uw_d1"}}
  join(s, W, "a", 1000)
  ok(act(s, "a", "buy", {good = "palm", n = 5}))
  W.poses.a = {x = 1010, y = 0, z = 9, speed_mps = 0}
  test.ok(not s:try_command("uw-spot", {"a", "d1"}), "not on a roof")
  W.poses.a = {x = 1200, y = 0, z = 0, speed_mps = 0}
  test.ok(not s:try_command("uw-spot", {"a", "d1"}), "not somewhere else")
  W.poses.a = {x = 1020, y = 0, z = 0, heading = 90, speed_mps = 0}
  s:command("uw-spot", {"a", "d1"})
  at(W, "a", 1015); s:advance(2500)
  test.eq(#W.spawned, 1); test.eq(W.spawned[1].x, 1020); test.eq(W.spawned[1].heading, 90)
  s:advance(5000)
  test.eq(#W.spawned, 1, "one")
  ok(act(s, "a", "sell", {good = "palm", n = 1}))
  at(W, "a", 990)
  no(act(s, "a", "sell", {good = "palm", n = 1}), "Go to a dealer")
  W.npcs.uw_d1.x = 1035
  at(W, "a", 1015); s:advance(2500)
  test.eq(#W.spawned, 2); test.eq(W.npcs.uw_d1.x, 1020, "back where he belongs")
  W.npcs.uw_d1.state = "dead"; s:advance(2500)
  no(act(s, "a", "sell", {good = "palm", n = 1}), "Nobody here")
  test.eq(prompt(W, "a"), "", "nobody to press E at")
  s:advance(301000)
  test.eq(#W.spawned, 3, "someone else stands there after five minutes")
  ok(act(s, "a", "sell", {good = "palm", n = 1}))
end)

test("in the snow someone in warm clothes stands at the supplier's, placed when it snows", function(s)
  local places, spot = {}, {x = 0, y = 0, z = 0, heading = 0}
  for i, winter in ipairs({"default", "x_warm", false}) do
    places[i] = {id = "s" .. i, kind = "supplier", name = "S" .. i, x = i * 1000.0, y = 0.0, z = 0.0, radius = 30,
                 npc = {x = i * 1000.0, y = 0.0, z = 0.0, heading = 0.0}}
    if winter ~= "default" then places[i].winter_model = winter end
  end
  local weather
  s:stub("world.state", function() if not weather then error("unavailable", 0) end return {weather = weather} end, "world.read")
  local W = setup(s, {places = places})
  W.sites = {{name = "uw_s1"}, {name = "uw_s2"}, {name = "uw_s3"}}
  join(s, W, "a", 0, 500)
  local function placed(i)
    W.npcs = {}
    at(W, "a", i * 1000.0); s:advance(2500)
    return W.spawned[#W.spawned].model
  end
  local own, warm = "s_m_x_aa_junkyardstaffrural_00", "s_m_x_aa_farmworkermigrant_00"
  test.eq(placed(1), own, "a server that says no weather")
  weather = "snow_light"
  local n = #W.spawned
  s:advance(5000); test.eq(#W.spawned, n, "who stands there stays")
  test.eq(placed(1), warm); test.eq(placed(2), "x_warm"); test.eq(placed(3), own, "winter_model = false")
  weather = "blizzard"; test.eq(placed(1), warm)
  weather = "rain"; test.eq(placed(1), own); test.eq(placed(2), own)
end)

test("press E at a dealer: he looks up, one press sells the bag at the price shown, a second player has his own prompt", function(s)
  s:store_set("spot:d1", {x = 1000, y = 0, z = 0, heading = 0, set = true})
  local W = setup(s, {drugs = {swing = 0, report_chance = 0, haggle_win = 1}})
  W.sites = {{name = "uw_d1"}}
  join(s, W, "a", 5000); join(s, W, "b", 5000)
  ok(act(s, "a", "buy", {good = "palm", n = 4})); ok(act(s, "a", "buy", {good = "static", n = 3})); ok(act(s, "b", "buy", {good = "palm", n = 2}))
  at(W, "a", 1002); at(W, "b", 1001)
  s:advance(3000)
  local e = W.npcs.uw_d1.entity
  test.eq(reacted(W, "a", e, "greet"), 1, "once")
  test.eq(W.prompts.a["uw:d1"].entity, e); test.eq(W.prompts.a["uw:d1"].radius, 3.0)
  local worth = state(s, "a").place.total
  test.eq(prompt(W, "a"), "Dealer: sell_all=Sell all  $" .. worth .. " | haggle=Haggle | choose=Choose")
  test.ok(prompt(W, "b"):find("Sell all  $", 1, true), prompt(W, "b"))
  local before = W.shows
  s:advance(5000)
  test.eq(W.shows, before, "nothing changed, nothing sent")
  press(s, W, "a", "uw:d1", "haggle")
  test.ok(told(s, "a", "He pays more"))
  test.eq(reacted(W, "a", e, "nod"), 1)
  test.ok(not prompt(W, "a"):find("Haggle"), "one try")
  test.eq(keys(W, "a", "uw:d1"), "sell_all=E choose=B", "Choose keeps its key")
  worth = state(s, "a").place.total
  local start = cash(W, "a")
  press(s, W, "a", "uw:d1", "sell_all")
  test.eq(cash(W, "a") - start, worth, "what the prompt said")
  test.eq(state(s, "a").carried, 0)
  test.eq(reacted(W, "a", e, "handover"), 1, "one hand-over for the whole bag")
  test.eq(prompt(W, "a"), "Dealer: tip=Who has goods?")
  start = cash(W, "b")
  press(s, W, "b", "uw:d1", "sell_all")
  test.ok(cash(W, "b") > start, "the other player's deal is his own")
  -- Pressing something that is not offered does nothing.
  start = W.moves
  press(s, W, "b", "uw:d1", "sell_all"); press(s, W, "b", "uw:d2", "sell_all"); press(s, W, "zz", "uw:d1", "sell_all")
  ok(act(s, "b", "tip"))
  s:emit("interact.used", {session = "b", id = "uw:d1", option = "tip", resource = "online.street"})
  test.eq(W.moves, start)
end)

test("press E: a dealer who sent you away has nothing to say; stars, a car or a race take the prompt away", function(s)
  local W = setup(s, {drugs = {swing = 0, report_chance = 0, haggle_win = 0, haggle_walk = 1}})
  join(s, W, "a", 5000); join(s, W, "b", 5000)
  ok(act(s, "a", "buy", {good = "palm", n = 4})); ok(act(s, "b", "buy", {good = "palm", n = 4}))
  at(W, "a", 1000); at(W, "b", 1000); s:advance(600)
  press(s, W, "a", "uw:d1", "haggle")
  test.ok(told(s, "a", "sends you away"))
  test.eq(prompt(W, "a"), "")
  test.ok(prompt(W, "b") ~= "", "only him")
  s:emit("sixm.wanted.changed", {session = "b", level = 1}); s:advance(600)
  test.eq(prompt(W, "b"), "")
  s:emit("sixm.wanted.changed", {session = "b", level = 0}); s:advance(600)
  test.ok(prompt(W, "b") ~= "")
  W.seats["c-b"] = {seat = 0}; s:advance(600); test.eq(prompt(W, "b"), "")
  W.seats["c-b"] = nil; W.activity["c-b"] = "race"; s:advance(600); test.eq(prompt(W, "b"), "")
  W.activity["c-b"] = nil; at(W, "b", 1500); s:advance(600); test.eq(prompt(W, "b"), "", "walked away")
end)

test("press E at a supplier: the panel of this deal, or who pays best and the way there", function(s)
  local W = setup(s)
  join(s, W, "a", 5000); s:advance(600)
  test.eq(prompt(W, "a"), "Supplier: buy=Buy | tip=Who pays best?")
  press(s, W, "a", "uw:sup", "buy")
  test.eq(#s:messages({to = "a", name = "online.page.open"}), 1)
  local st = state(s, "a")
  test.eq(st.deal, true); test.eq(state(s, "a").deal, nil, "told once")
  local r = ok(act(s, "a", "buy", {good = "static", n = 5}))
  test.eq(r.done, nil, "room for more")
  press(s, W, "a", "uw:sup", "tip")
  test.ok(last_told(s, "a"):find("Dealer Two pays best now"), last_told(s, "a"))
  local o = s:messages({to = "a", name = "online.objective"})
  test.eq(o[#o].data.x, 2000)
  r = ok(act(s, "a", "buy", {good = "palm", n = 100}))
  test.eq(r.done, true, "the bag is full: the panel closes")
  s:advance(600)
  test.eq(prompt(W, "a"), "Supplier: tip=Who pays best? | corner=Sell to people")
end)

test("press E at a pedestrian: offer, his answer is the next prompt, haggle, sell; the others stay askable", function(s)
  local W = setup(s, {street = {refuse = 0, report_chance = 0, gap_s = 5, haggle_win = 1}})
  join(s, W, "a", 5000)
  at(W, "a", 500); W.near.a = {{entity = 71, x = 501, y = 0, z = 0, distance = 1}, {entity = 72, x = 502, y = 0, z = 0, distance = 2}}
  s:advance(1000)
  test.eq(prompt(W, "a"), "", "nothing to sell, nobody to bother")
  at(W, "a", 0); ok(act(s, "a", "buy", {good = "palm", n = 10})); at(W, "a", 500); s:advance(600)
  test.eq(prompt(W, "a"), "", "carrying goods is not asking for buyers")
  at(W, "a", 0); s:advance(600)
  test.eq(prompt(W, "a"), "Supplier: buy=Buy | tip=Who pays best? | corner=Sell to people")
  press(s, W, "a", "uw:sup", "corner")
  test.ok(last_told(s, "a"):find("Some people"), last_told(s, "a"))
  test.eq(prompt(W, "a"), "Supplier: buy=Buy | tip=Who pays best? | corner=Leave people alone")
  at(W, "a", 500); s:advance(600)
  test.eq(prompt(W, "a"), ": ask=Offer; : ask=Offer")
  press(s, W, "a", "uw:ped:72", "ask")
  test.eq(reacted(W, "a", 72, "greet"), 1, "the one who was asked, not the nearest")
  local dollars = state(s, "a").offer.dollars
  test.ok(prompt(W, "a"):find("^Wants %d Palm: offer_yes=Sell  %$" .. dollars .. " | offer_haggle=Ask for more | offer_no=No$"), prompt(W, "a"))
  test.ok(not told(s, "a", "for ~g~"), "the prompt says it, no notice too")
  press(s, W, "a", "uw:ped:72", "offer_haggle")
  test.ok(not prompt(W, "a"):find("more"))
  test.eq(keys(W, "a", "uw:ped:72"), "offer_yes=E offer_no=B", "No keeps its key")
  dollars = state(s, "a").offer.dollars
  local start = cash(W, "a")
  press(s, W, "a", "uw:ped:72", "offer_yes")
  test.eq(cash(W, "a") - start, dollars)
  test.eq(reacted(W, "a", 72, "handover"), 1)
  s:advance(6000)
  test.eq(prompt(W, "a"), ": ask=Offer", "only the one not asked yet")
end)

test("most passers-by are left alone: who buys is steady and the same for everyone; off again at will and with the last goods", function(s)
  local W = setup(s, {street = {refuse = 0, report_chance = 0, gap_s = 0, buyers = 0.35}})
  join(s, W, "a", 5000); join(s, W, "b", 5000)
  ok(act(s, "a", "buy", {good = "palm", n = 10})); ok(act(s, "b", "buy", {good = "palm", n = 10}))
  ok(act(s, "a", "corner")); ok(act(s, "b", "corner"))
  at(W, "a", 500); at(W, "b", 500)
  local function buyers(session)
    local set, n = {}, 0
    for e = 1, 200 do
      W.near[session] = {{entity = e, x = 501, y = 0, z = 0, distance = 1}}
      s:advance(500)
      if W.prompts[session] and W.prompts[session]["uw:ped:" .. e] then set[e] = true; n = n + 1 end
    end
    return set, n
  end
  local set, n = buyers("a")
  test.ok(n > 45 and n < 95, "about a third: " .. n)
  local same = buyers("b")
  for e = 1, 200 do test.eq(same[e], set[e], "person " .. e) end
  local stranger
  for e = 1, 200 do if not set[e] then stranger = e; break end end
  W.near.a = {{entity = stranger, x = 501, y = 0, z = 0, distance = 1}}
  no(act(s, "a", "ask"), "Nobody here is buying")
  -- Off by his own word, and by itself when the bag is empty.
  local buyer = next(set)
  W.near.a = {{entity = buyer, x = 501, y = 0, z = 0, distance = 1}}; s:advance(1000)
  test.eq(prompt(W, "a"), ": ask=Offer")
  ok(act(s, "a", "corner")); s:advance(600); test.eq(prompt(W, "a"), "")
  ok(act(s, "a", "corner")); s:advance(600); test.eq(prompt(W, "a"), ": ask=Offer")
  at(W, "a", 1000); ok(act(s, "a", "sell_all")); s:advance(600)
  at(W, "a", 0); ok(act(s, "a", "buy", {good = "palm", n = 1})); at(W, "a", 500); s:advance(600)
  test.eq(prompt(W, "a"), "", "new goods, a new choice")
end)

test("press E at the pawn shop and the yard", function(s)
  local W = setup(s)
  join(s, W, "a", 0, 3000); s:advance(600)
  test.eq(prompt(W, "a"), "Pawn broker: jewels=Work for him")
  press(s, W, "a", "uw:pawn", "jewels")
  test.eq(W.on["c-a"], true)
  W.handed["c-a"] = 5000; s:advance(600)
  test.eq(prompt(W, "a"), "Pawn broker: fence=Sell jewellery  $5,000 | jewels=Stop working for him")
  press(s, W, "a", "uw:pawn", "fence")
  test.eq(cash(W, "a"), 5000)
  -- A car: the price in the prompt is what he pays; one he does not want says why, once.
  W.cars.a = {entity = 9, model = "banshee", x = 4000, y = 0, z = 0, speed = 10}
  at(W, "a", 4000); s:advance(25000)
  W.cars.a.x, W.cars.a.speed = 5000, 0
  at(W, "a", 5000); s:advance(1000)
  test.eq(W.prompts.a["uw:yard"].vehicle, "only")
  test.eq(prompt(W, "a"), "Car buyer: car=Sell car  $1,920")
  press(s, W, "a", "uw:yard", "car")
  test.eq(cash(W, "a"), 6920)
  W.cars.a = {entity = 10, model = "bus", x = 5000, y = 0, z = 0, speed = 0}
  s:advance(5000)
  test.eq(prompt(W, "a"), "")
  local n = 0
  for _, m in ipairs(s:messages({to = "a", name = "online.notify"})) do if m.data.text:find("Not on his list") then n = n + 1 end end
  test.eq(n, 1)
end)

test("a yard and a car the server does not know: one prompt for who sits in it, one answer a visit", function(s)
  local W = setup(s)
  local function said(session, text)
    local n = 0
    for _, m in ipairs(s:messages({to = session, name = "online.notify"})) do if m.data.text:find(text, 1, true) then n = n + 1 end end
    return n
  end
  join(s, W, "a", 0, 5000); s:advance(1000)
  test.eq(prompt(W, "a"), "Car buyer: car=Sell car"); test.eq(W.prompts.a["uw:yard"].vehicle, "only", "never drawn on foot")
  test.eq(said("a", "take this one"), 0, "the server cannot tell yet")
  press(s, W, "a", "uw:yard", "car")
  test.eq(said("a", "He can't take this one. Try a car from traffic"), 1)
  s:advance(5000)
  test.eq(prompt(W, "a"), "", "once a visit")
  at(W, "a", 9000); s:advance(3000); at(W, "a", 5000); s:advance(1000)
  test.eq(prompt(W, "a"), "Car buyer: car=Sell car", "the next visit")
  -- A SixM car: the server knows, he says it by himself. A passenger of a street car: the driver sells it.
  W.seats["c-a"] = {vehicle_id = "v", seat = 0}; s:advance(3000)
  test.eq(prompt(W, "a"), ""); test.eq(said("a", "He buys cars from the street, not yours"), 1)
  W.seats["c-a"] = nil
  at(W, "a", 9000); s:advance(1000)
  join(s, W, "b", 0, 4000)
  W.cars.b = {entity = 9, model = "banshee", x = 4000, y = 0, z = 0, speed = 10}
  s:advance(25000)
  W.cars.b.x, W.cars.b.speed = 5000, 0
  at(W, "b", 5000); at(W, "a", 5000); s:advance(1000)
  test.eq(prompt(W, "a"), ""); test.eq(prompt(W, "b"), "Car buyer: car=Sell car  $1,920")
  press(s, W, "b", "uw:yard", "car"); s:advance(3000)
  test.eq(prompt(W, "b"), "", "sold, and still in it: no second offer")
end)

test("the car list: names a player can read", function(s)
  local W = setup(s, {models = {montagnepu = {category = "pickup", label = "montagnepu"}}, cars = {models = 1, classes = 1}})
  join(s, W, "a", 0)
  local c = state(s, "a").cars
  test.eq(c[1].name, "Montagne Pickup"); test.eq(c[2].name, "Any pickup")
end)
test("the car list: a class with its proper name, a model with its number apart", function(s)
  local W = setup(s, {models = {toros2 = {category = "suv", label = "toros2"}}, cars = {models = 1, classes = 1}})
  join(s, W, "a", 0)
  local c = state(s, "a").cars
  test.eq(c[1].name, "Toros 2"); test.eq(c[2].name, "Any SUV")
end)

test("an old game or an old server: a notice with the command, the page and the words do everything", function(s)
  local W = setup(s)
  W.old_game = {a = true}
  join(s, W, "a", 5000); join(s, W, "b", 5000); s:advance(3000)
  test.ok(told(s, "a", "Supplier~s~: /deal")); test.eq(prompt(W, "a"), "")
  test.ok(not told(s, "b", "/deal")); test.ok(prompt(W, "b") ~= "")
  s:command("deal", {"a", "buy", "palm", "5"})
  at(W, "a", 1000)
  s:advance(600); s:command("deal", {"a", "sell"})
  test.eq(state(s, "a").carried, 0)
  at(W, "a", 500); at(W, "b", 500); s:advance(600)
  test.eq(state(s, "a").street, true, "the page offers to the person nearby")
  test.eq(state(s, "b").street, false, "with press E the person does")
end)

test("the places: one clear price each, who pays best, readable names; no text names a key", function(s)
  local W = setup(s)
  join(s, W, "a", 5000)
  local function row(id) for _, r in ipairs(ok(s:ui("online.underworld.places", {}, "a")).places) do if r.id == id then return r end end end
  test.eq(row("sup").hint, "Palm $60"); test.eq(row("d1").hint, "Palm $90"); test.eq(row("d2").hint, "Static $224")
  test.eq(row("d2").best, true); test.eq(row("d1").best, nil)
  ok(act(s, "a", "buy", {good = "palm", n = 10}))
  test.ok(row("d1").hint:find("^10 for %$8%d%d$"), row("d1").hint)
  test.eq(row("d1").best, true, "for what is in the bag")
end)

test("marks near a place, one hint, a route that ends on arrival or with a race", function(s)
  local W = setup(s, {interact = false})
  join(s, W, "a", 1000, 500)
  s:advance(2500)
  local far = s:messages({to = "a", name = "online.blips"})
  test.eq(#far, 1, "the whole map once, nothing resent")
  local kinds = {}
  for _, b in ipairs(far[1].data.blips) do kinds[b.id] = b.kind; test.eq(b.as, nil, "an older game knows none of these: nothing near, nothing drawn") end
  test.eq({kinds.sup, kinds.d1, kinds.d2}, {"supplier", "dealer", "dealer"})
  ok(act(s, "a", "route", {place = "d1"}))
  local o = s:messages({to = "a", name = "online.objective"})
  test.eq(o[#o].data.x, 1000)
  test.eq(o[#o].data.source, "home", "the player's own route: a robbery's or a job's objective shows over it")
  at(W, "a", 1000)
  s:advance(6000)
  o = s:messages({to = "a", name = "online.objective"})
  test.eq(o[#o].data.text, "", "cleared on arrival")
  local b = s:messages({to = "a", name = "online.blips"})
  test.eq(#b, 2)
  local near = {}
  for _, m in ipairs(b[2].data.blips) do near[m.id] = {m.kind, m.as} end
  test.eq(near.d1, {"mission", "dealer"}, "near: an older game's work icon, a newer one's own")
  test.eq(near.d2, {"dealer"}, "far: only for a game that knows it")
  local hints = 0
  for _, m in ipairs(s:messages({to = "a", name = "online.notify"})) do if m.data.text:find("/deal") then hints = hints + 1 end end
  test.eq(hints, 1)
  at(W, "a", 1500); ok(act(s, "a", "route", {place = "d1"}))
  W.activity["c-a"] = "race"
  s:advance(3000)
  o = s:messages({to = "a", name = "online.objective"})
  test.eq(o[#o].data.text, "", "ended by a race")
  for _, m in ipairs(o) do test.eq(m.data.source, "home", "another resource's line is never touched") end
end)

test("the route and the mark lead to the person where one stands; without a site to the building", function(s)
  s:store_set("spot:d1", {x = 1025, y = 10, z = 0, heading = 0, set = true})
  s:store_set("spot:d2", {x = 2020, y = 5, z = 0, heading = 0, set = true})
  local W = setup(s)
  W.sites = {{name = "uw_d1"}}
  join(s, W, "a", 1000, 900)
  local function route() local o = s:messages({to = "a", name = "online.objective"}); return o[#o].data end
  ok(act(s, "a", "route", {place = "d2"})); test.eq(route().x, 2000)
  ok(act(s, "a", "route", {place = "d1"})); test.eq(route().x, 1025)
  at(W, "a", 975); s:advance(5000)
  local b = s:messages({to = "a", name = "online.blips"})
  local mark
  for _, m in ipairs(b[#b].data.blips) do if m.id == "d1" then mark = m end end
  test.eq(mark.x, 1025, "the mark too")
  at(W, "a", 1000); s:advance(2500)
  test.eq(route().x, 1025, "at the building: not there yet")
  at(W, "a", 1022, 10); s:advance(2500)
  test.eq(route().text, "", "there")
end)

test("the map: no marks in a private session, or (map_all = false) far away", function(s)
  local W = setup(s, {map_all = false})
  join(s, W, "a", 1000, 500)
  s:advance(2500)
  test.eq(#s:messages({to = "a", name = "online.blips"}), 0, "far away")
  at(W, "a", 1000); s:advance(2500)
  local b = s:messages({to = "a", name = "online.blips"})
  test.eq({#b[#b].data.blips, b[#b].data.blips[1].as}, {1, "dealer"})
  W.inst["c-a"] = "solo:c-a"; s:advance(2500)
  b = s:messages({to = "a", name = "online.blips"})
  test.eq(#b[#b].data.blips, 0, "a private session has no street business")
end)

test("the map: blip_m = 0 is no marks at all, near or far", function(s)
  local W = setup(s, {blip_m = 0})
  join(s, W, "a", 1000, 1000)
  s:advance(2500)
  test.eq(#s:messages({to = "a", name = "online.blips"}), 0)
end)

test("chat: /deal opens the page, the same deals by words; the answers fit a page reply", function(s)
  local W = setup(s, {places = test.config.places, cars = {}})
  local w = test.config.places[1]
  join(s, W, "a", 100000)
  W.poses.a = {x = w.x, y = w.y, z = w.z, speed_mps = 0}
  s:command("deal", {"a"})
  local p = s:messages({to = "a", name = "online.page.open"})
  test.eq(p[1].data.page, "underworld")
  s:command("deal", {"a", "buy", "palm", "5"})
  test.eq(have(s, "a", "palm"), 5)
  test.ok(not s:try_command("deal", {"zz", "buy", "palm", "5"}))
  test.eq(state(s, "a").legal, false, "no page of legal work, no row")
  no(s:ui("online.underworld.legal", {}, "a"), "Not on this server")
  s:emit("online.city.here", {})
  test.eq(state(s, "a").legal, true)
  s:emit("resource.stopped", {id = "online.city"}); test.eq(state(s, "a").legal, false)
  s:emit("resource.started", {id = "online.city"})
  ok(s:ui("online.underworld.legal", {}, "a"))
  p = s:messages({to = "a", name = "online.page.open"})
  test.eq(p[#p].data.page, "city")
  local function size(v)
    if type(v) == "table" then local n = 2; for k, x in pairs(v) do n = n + #tostring(k) + 4 + size(x) end return n end
    return #tostring(v) + 2
  end
  local rows = ok(s:ui("online.underworld.places", {}, "a"))
  test.eq(#rows.places, #test.config.places)
  test.ok(size(rows) < 3600, "places: " .. size(rows))
  test.ok(size(state(s, "a")) < 3000, "state: " .. size(state(s, "a")))
end)

test("the shipped config: every place is known, money stays in bounds", function(s)
  setup(s, {places = test.config.places})
  local kinds = {}
  for _, p in ipairs(test.config.places) do kinds[p.kind] = (kinds[p.kind] or 0) + 1 end
  test.eq(kinds, {supplier = 3, dealer = 8, fence = 4, yard = 4})
  -- The most one account can earn in an hour with the dearest good at the best dealer in the best window.
  local d, best = test.config.drugs, 0
  for _, p in ipairs(test.config.places) do for _, v in pairs(p.pays or {}) do best = math.max(best, v) end end
  local hour = d.buy_hourly * 320 * (best * (1 + d.swing) * (1 + d.haggle_up) - (1 - d.swing))
  test.ok(hour < 52000, "the ceiling per hour (nobody else sells, every haggle works, no saturation): " .. hour)
  for _, p in ipairs(test.config.places) do
    if p.npc then
      local d = math.sqrt((p.npc.x - p.x) ^ 2 + (p.npc.y - p.y) ^ 2)
      test.ok(d < 15 and math.abs(p.npc.z - p.z) < 3 and p.npc.heading, p.id .. ": his spot is at the place")
    end
  end
end)

-- ---- 12-24: a call the server cuts off (its time limit) ----------------------------------------------------------------
local CUTS = {}
for _, name in ipairs({"store.set", "store.incr", "store.get"}) do for n = 1, 5 do CUTS[#CUTS + 1] = {name, n} end end
for _, name in ipairs({"economy.take", "economy.grant", "npcs.take_car"}) do CUTS[#CUTS + 1] = {name, 1} end
for _, c in ipairs(CUTS) do
  test("cut off at " .. c[1] .. " " .. c[2] .. ": goods and money add up, a car is paid when it is gone", function(s)
    local W = setup(s)
    join(s, W, "a", 1000)
    s:cut(c[1], c[2])
    pcall(act, s, "a", "buy", {good = "palm", n = 5})
    s.cuts = nil
    s:advance(61000)
    test.eq(cash(W, "a") + 60 * have(s, "a", "palm"), 1000, "bought")
    ok(act(s, "a", "buy", {good = "palm", n = 5}))
    local before, had = cash(W, "a"), have(s, "a", "palm")
    at(W, "a", 1000)
    s:cut(c[1], c[2])
    pcall(act, s, "a", "sell", {good = "palm", n = 5})
    s.cuts = nil
    s:advance(61000)
    local got = cash(W, "a") - before
    if had - have(s, "a", "palm") == 5 then test.ok(got > 420 and got <= 450, "sold: " .. got)
    else test.eq({got, have(s, "a", "palm")}, {0, had}, "not sold") end
    before = cash(W, "a")
    at(W, "a", 4000)
    drive(s, W, "a", 90, 4000, 5000, 20); stop(s, W, "a")
    s:cut(c[1], c[2])
    pcall(act, s, "a", "car")
    s.cuts = nil
    s:advance(61000)
    test.eq(cash(W, "a") - before, W.taken[90] and 1920 or 0, "the car")
    test.eq(s:store_get("c:c-a").pend, nil)
  end)
end
-- Anywhere else between two lines: here where it looks at the clock.
for n = 1, 12 do
  test("a sale that ends at its look at the clock " .. n .. ": sold and paid, or neither", function(s)
    local time, left = os.time, 0
    os.time = function(...)  -- taken over by the resource when it starts
      left = left - 1
      if left == 0 then error("time limit exceeded", 0) end
      return time(...)
    end
    local W = setup(s)
    os.time = time
    join(s, W, "a", 600)
    ok(act(s, "a", "buy", {good = "palm", n = 10}))
    at(W, "a", 1000)
    s:advance(1000)
    s:expect_errors()
    left = n
    pcall(s.ui, s, "online.underworld.act", {act = "sell", good = "palm", n = 5}, "a")
    left = 0
    s:advance(61000)
    local got, left_ = cash(W, "a"), have(s, "a", "palm")
    test.ok(got == 0 and left_ == 10 or got > 420 and left_ == 5, got .. " for " .. 10 - left_)
  end)
end
