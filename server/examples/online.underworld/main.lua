-- online.underworld: illegal money in SixM Online. Four parts, each with its own switch in config.toml:
--   drugs   a supplier sells goods, dealers buy them. A dealer's price = the good's base price * what this dealer pays for
--           it * the window's swing * (1 - how much he bought lately, forgotten with a half life). The same for everyone.
--           Some people in the street (msix.npcs.near, [street] buyers) buy one to three units; each is asked once. A player
--           is offered them only after choosing it ("Sell to people") and while carrying goods.
--   stash   units kept at home, moved only inside your own home.
--   fence   buys jewellery: a robbery's cut taken as goods instead of cash. online.robberies decides that when it pays (goods
--           or cash, never both) and keeps a running total per character; `seen` in the record is how much of it arrived.
--   cars    buys the shared street car a player drives (msix.npcs.street_car): never a garage, dealer or F8 car.
--
-- One record per character in the store, "c:<character>": {goods = {id = n}, stash = {id = n}, loot = dollars,
-- seen = dollars, pend = a payment on its way}. What you carry is therefore the same after a crash or a rejoin.
-- Money moves under a request key kept in `pend`: the goods leave (or are owed) in the same write as the key, then the
-- ledger is asked, then `pend` is cleared. An interrupted one is asked again with the SAME key (the ledger replays it) at
-- the next action, login or 30 s round: nothing is paid twice and nothing is lost.
--
-- Deals happen at the person (1.1): a press-E prompt (msix.interact, prompt.lua) at the supplier, the dealer, the pawn
-- broker, a pedestrian and the car yard. Selling, haggling, a pedestrian's offer and a car need no page at all; "Buy" and
-- "Choose" open the page as a small panel for this one deal. A player whose game or server has no prompts gets a notice with
-- the command instead; the page and the command do everything too.
--
-- Page methods: online.underworld.state {}, .places {}, .legal {}, .act {act, good?, n?, place?}. Chat: /deal opens the
-- page; "/deal <act> ..." does the same as the page's buttons.
local readable = require("names")
local cfg = msix.config or {}
local array = msix.json and msix.json.array or function(t) return t or {} end
local function num(v, d, lo, hi)
  if type(v) ~= "number" or v ~= v then return d end
  return math.max(lo, math.min(hi, v))
end
local function tab(v) return type(v) == "table" and v or {} end
local D, S, H, F, C = tab(cfg.drugs), tab(cfg.street), tab(cfg.stash), tab(cfg.fence), tab(cfg.cars)
local enabled = cfg.enabled == true
local drugs_on = enabled and D.enabled == true
local CURRENCY = type(cfg.currency) == "string" and cfg.currency or "USD"
local LEGAL = type(cfg.legal_page) == "string" and cfg.legal_page ~= "" and cfg.legal_page or nil
local LEGAL_RES = type(cfg.legal_resource) == "string" and cfg.legal_resource or "online.city"
local legal_on = false  -- that resource runs: it started after us, or said so ("<id>.here") when it saw us start
local tick_ms = math.floor(num(cfg.tick_ms, 500, 200, 2000))
local blip_m = num(cfg.blip_m, 200, 0, 5000)
local map_all = cfg.map_all ~= false
local window_s = math.floor(num(cfg.window_s, 1200, 60, 86400))
local carry = math.floor(num(D.carry, 40, 1, 1000))
local buy_hourly = math.floor(num(D.buy_hourly, 160, 0, 100000))
local buy_daily = math.floor(num(D.buy_daily, 480, 0, 1000000))
local swing = num(D.swing, 0.12, 0, 0.5)
local sat_depth = num(D.sat_depth, 60000, 1, 1e9)
local max_sat = num(D.max_sat, 0.5, 0, 0.95)
local sat_half = num(D.sat_half_s, 1200, 1, 86400)
local haggle_s = math.floor(num(D.haggle_s, 300, 1, 86400))
local stash_units = math.floor(num(H.units, 120, 0, 100000))
local list_s = math.floor(num(C.list_s, 1800, 60, 86400))
local PAGE = "underworld"
local TALK_M = 8  -- a dealer who stands somewhere is talked to this close; without one the place's circle counts
local REACH_M, PED_M = 3.0, 2.2  -- ... his prompt shows this close (the game keeps it 0.4 m longer), a pedestrian's this

local goods, good_list = {}, {}
for _, g in ipairs(tab(cfg.goods)) do
  if type(g) == "table" and type(g.id) == "string" and num(g.price, 0, 0, 1e6) >= 1 and not goods[g.id] then
    goods[g.id] = {id = g.id, name = tostring(g.name or g.id):sub(1, 24), price = math.floor(g.price)}
    good_list[#good_list + 1] = goods[g.id]
  end
end
local places, place_list = {}, {}
local KINDS = {supplier = true, dealer = true, fence = true, yard = true}
-- Who stands there without a model of the place: a street hustler for the dealers, pawn shop staff for the pawn shops.
local MODELS = {supplier = "s_m_x_aa_junkyardstaffrural_00", dealer = "a_m_x_aa_criminalcity_casual_mixed_mid_00", fence = "s_m_x_aa_pawnshopstafflow_00", yard = "s_m_x_aa_junkyardstaffrural_00"}
-- Who stands outside instead while it snows, for the models without a warm look (a place's winter_model wins; false: nobody else).
local WINTER = {s_m_x_aa_junkyardstaffrural_00 = "s_m_x_aa_farmworkermigrant_00"}
for _, p in ipairs(tab(cfg.places)) do
  if type(p) == "table" and type(p.id) == "string" and KINDS[p.kind] and type(p.x) == "number" and type(p.y) == "number" and
     type(p.z) == "number" and p.enabled ~= false and not places[p.id] then
    local q = {id = p.id, kind = p.kind, name = tostring(p.name or p.id):sub(1, 40), x = p.x, y = p.y, z = p.z,
               radius = num(p.radius, 35, 3, 200), pays = tab(p.pays), model = p.model, winter = p.winter_model, spot = type(p.npc) == "table" and p.npc or nil}
    places[q.id] = q
    place_list[#place_list + 1] = q
  else
    msix.log.warn("online.underworld: a [[places]] entry was left out:", type(p) == "table" and tostring(p.id) or "?")
  end
end
local function npc_fn(name) return type(msix.npcs) == "table" and type(msix.npcs[name]) == "function" and msix.npcs[name] or nil end
local fence_open = false  -- online.robberies hands goods over (asked at the start and twice a minute)
local function open(kind)
  if kind == "fence" then return enabled and F.enabled == true and fence_open end
  if kind == "yard" then return enabled and C.enabled == true and npc_fn("street_car") ~= nil end
  return drugs_on
end

-- ---- small things ---------------------------------------------------------------------------------------------------
local function now() return msix.time.now_ms() end
local function money(n)
  local s = tostring(math.floor(math.abs(n))):reverse():gsub("(%d%d%d)", "%1,"):reverse():gsub("^,", "")
  return (n < 0 and "-$" or "$") .. s
end
local function flat(a, b) return math.sqrt((a.x - b.x) ^ 2 + (a.y - b.y) ^ 2) end
local function fail(code, text) error(code .. ": " .. text, 0) end
local function send(session, name, data) pcall(msix.ui.send, {session = session, name = name, data = data}) end
local function notify(session, text) send(session, "online.notify", {text = text:sub(1, 120)}) end
-- A steady number in 0..1 from words: the same on every call, for every player and after a restart.
local function steady(...)
  local h = 2166136261
  for _, w in ipairs({...}) do
    local s = tostring(w)
    for i = 1, #s do h = ((h ~ s:byte(i)) * 16777619) & 0xffffffff end
    h = ((h ~ 124) * 16777619) & 0xffffffff
  end
  h = ((h ~ (h >> 15)) * 2246822519) & 0xffffffff
  return ((h ~ (h >> 13)) & 0xffffff) / 0x1000000
end
local function chance(p) return math.random() < (tonumber(p) or 0) end
local function window() return os.time() // window_s end

-- ---- players and their records --------------------------------------------------------------------------------------
local players = {}  -- session -> {session, character_id, account, stars, offer, ...}
local recs = {}     -- character -> record

local function units(t)
  local n = 0
  for _, g in ipairs(good_list) do n = n + (t[g.id] or 0) end
  return n
end
-- A record is marked here before it is changed and unmarked when it is saved. Still marked at the next look: the server cut the
-- call off in between (its time limit), and the store is right, not the copy in memory.
local half = {}  -- character -> true
local function load(id)
  if half[id] then recs[id], half[id] = nil, nil end
  if recs[id] then return recs[id] end
  local ok, r = pcall(msix.store.get, "c:" .. id)
  if not ok then fail("busy", "Try again in a moment") end
  r = tab(r)
  r.goods, r.stash, r.loot, r.n = tab(r.goods), tab(r.stash), math.tointeger(r.loot) or 0, math.tointeger(r.n) or 0
  r.seen = math.tointeger(r.seen) or 0
  recs[id] = r
  return r
end
-- Writes the record; when the store refuses, the copy in memory is dropped (the store is right) and nothing after it runs.
local function save(id)
  half[id] = true
  local ok, err = pcall(msix.store.set, "c:" .. id, recs[id])
  half[id] = nil
  if ok then return end
  recs[id] = nil
  msix.log.warn("online.underworld: the store refused a record:", tostring(err))
  fail("busy", "Try again in a moment")
end
local function take_units(t, good, n)
  local left = (t[good] or 0) - n
  t[good] = left > 0 and left or nil
end

-- Jewellery that robberies handed over since the last look, into the bag; and the player's choice (`on` changes it).
local function jewellery(id, on)
  if not open("fence") then return false end
  local ok, g = pcall(msix.resources.call, "online.robberies", "goods", id, on)
  if not ok or type(g) ~= "table" then return false, true end
  local r, total = load(id), math.tointeger(g.total) or 0
  if total ~= r.seen then
    half[id] = true
    r.loot, r.seen = r.loot + math.max(0, total - r.seen), total
    save(id)
  end
  return g.on == true
end

local void = {}  -- keys of payments whose car was not taken after all: never paid, also when the store kept them
-- Finishes the payment on its way (see the header). True when none is left.
local function settle(id)
  local r = load(id)
  local p = r.pend
  if type(p) ~= "table" then return true end
  if void[p.key] then
    local key = p.key
    half[id] = true
    r.pend = nil
    save(id)
    void[key] = nil
    return true
  end
  local q = {character_id = id, currency = CURRENCY, kind = "cash", amount = p.dollars * 100, reason = p.reason, request_key = p.key}
  local ok, err = pcall(p.buy and msix.economy.take or msix.economy.grant, q)
  local broke = p.buy and not ok and tostring(err):find("insufficient", 1, true) ~= nil
  if not ok and not broke then
    msix.log.warn("online.underworld: a payment failed, asked again later:", p.key, tostring(err))
    return false
  end
  half[id] = true
  r.pend = nil
  if ok and p.buy then r.goods[p.good] = (r.goods[p.good] or 0) + p.n end
  save(id)
  if broke then fail("insufficient_funds", "You need " .. money(p.dollars) .. " in cash") end
  return true
end
local function ready(id)
  if not settle(id) then fail("busy", "Your last deal is still being paid. Try again in a moment") end
  return load(id)
end
-- What is owed, with its key, into the record: the caller saves it in one write with the goods it moves.
local function owe(id, r, what)
  half[id] = true
  r.n = r.n + 1
  what.key = "underworld:" .. id .. ":" .. r.n .. ":" .. os.time()
  r.pend = what
  return what.key
end

-- Counts `by` against an account's hour and day; past either it counts nothing. The second value takes it back.
local function limit(kind, account, by, hourly, daily)
  local hk, dk = kind .. ":h:" .. account .. ":" .. os.time() // 3600, kind .. ":d:" .. account .. ":" .. os.time() // 86400
  local okh, h = pcall(msix.store.incr, hk, by, {ttl_s = 7200})
  local okd, d = pcall(msix.store.incr, dk, by, {ttl_s = 2 * 86400})
  local function back()
    if okh then pcall(msix.store.incr, hk, -by, {ttl_s = 7200}) end
    if okd then pcall(msix.store.incr, dk, -by, {ttl_s = 2 * 86400}) end
  end
  if okh and okd and h <= hourly and d <= daily then return true, back end
  back()
  return false
end

-- ---- where a player is ----------------------------------------------------------------------------------------------
local function pose(session)
  local ok, p = pcall(msix.world.player_pose, {session = session})
  if ok and type(p) == "table" and type(p.x) == "number" and type(p.y) == "number" and type(p.z) == "number" then return p end
end
local function instance_of(p)
  local ok, r = pcall(msix.instances.of, {character_id = p.character_id})
  return ok and type(r) == "table" and tostring(r.instance or "") or ""
end
local function on_street(p)
  local inst = instance_of(p)
  return inst:sub(1, 5) ~= "solo:" and inst:sub(1, 7) ~= "invite:" and inst:sub(1, 5) ~= "home:"
end
local function in_activity(p)
  local ok, iid = pcall(msix.resources.call, "online.activities", "activity_of", p.character_id)
  return ok and iid ~= nil
end
local function alive(p)
  local ok, v = pcall(msix.players.vitals, {character_id = p.character_id})
  return not ok or type(v) ~= "table" or type(v.state) ~= "string" or v.state == "alive"
end
local function riding(p)
  local ok, seat = pcall(msix.vehicles.seat_of, {character_id = p.character_id})
  return ok and type(seat) == "table"
end
local function street_car(p)
  if not open("yard") then return nil end
  local ok, car = pcall(msix.npcs.street_car, {session = p.session})
  return ok and type(car) == "table" and car or nil
end
local npcs = {}  -- place id -> {entity, x, y, z, closed_until}
local prompts    -- press-E prompts (below)
local function react(p, entity, kind) if prompts then prompts.react(p.session, entity, kind) end end
-- Sites "uw_<place>" of [[population.sites]]; without one (or with the population off) the place is its circle alone.
local sites, sites_at = {}, nil  -- the server's NPC sites by name, read again every minute
local function has_site(name, t)
  if not sites_at or t - sites_at >= 60000 then
    sites_at, sites = t, {}
    local ok, all = pcall(msix.npcs.sites)
    for _, s in ipairs(ok and tab(all) or {}) do sites[s.name] = true end
  end
  return sites[name] == true
end
-- Where a place's person stands: `npc` in the config, else what an operator set with uw-spot. Never learned from play:
-- 1.0 took the first passer-by near a player (a roof, 25 m down the road), so its stored spots, without `set`, are dropped.
local function read_spot(pl)
  if pl.spot or pl.looked then return pl.spot end
  local ok, v = pcall(msix.store.get, "spot:" .. pl.id)
  if ok then
    pl.looked = true
    if type(v) == "table" and type(v.x) == "number" and type(v.y) == "number" and type(v.z) == "number" then
      if v.set == true then pl.spot = v
      else
        msix.log.info("online.underworld: a spot an older version learned was dropped:", pl.id, v.x, v.y, v.z)
        pcall(msix.store.delete, "spot:" .. pl.id)
      end
    end
  end
  return pl.spot
end
-- Where to send a player: to the person when one stands there (or will), else to the place's point.
local function spot_of(pl) return npcs[pl.id] or has_site("uw_" .. pl.id, now()) and read_spot(pl) or pl end
local function place_at(at)
  local best, best_d
  for _, pl in ipairs(place_list) do
    if open(pl.kind) and math.abs(at.z - pl.z) <= 12 then
      local n = npcs[pl.id]
      local d = flat(at, n or pl)
      if n and pl.kind == "yard" then d = flat(at, pl) end
      if d <= (n and pl.kind ~= "yard" and TALK_M or pl.radius) and (not best or d < best_d) then best, best_d = pl, d end
    end
  end
  return best
end
local WHERE = {supplier = "Go to a supplier", dealer = "Go to a dealer", fence = "Go to a pawn shop", yard = "Drive to a yard"}
-- The place this player can deal at now, and the checks every deal shares.
local function dealing(p, kind)
  local at = pose(p.session)
  if not at then fail("unavailable", "The server does not know where you are yet") end
  if not alive(p) then fail("unavailable", "You are down") end
  if not on_street(p) then fail("unavailable", "Not here") end
  if in_activity(p) then fail("unavailable", "Finish your activity first") end
  if (p.stars or 0) > 0 then fail("unavailable", "Lose the police first") end
  local pl = place_at(at)
  if kind and (not pl or pl.kind ~= kind) then fail("unavailable", WHERE[kind]) end
  if kind and (npcs[pl.id] or {}).closed_until then fail("unavailable", "Nobody here to deal with right now") end
  return pl, at
end
local function on_foot(p, at)
  if riding(p) or street_car(p) then fail("unavailable", "Get out of the car") end
  if (tonumber(at.speed_mps) or 0) > 4 then fail("unavailable", "Stand still") end
end

-- ---- prices ---------------------------------------------------------------------------------------------------------
local sat = {}  -- dealer id -> {v = goods bought (at base price), t = unix time}
local function sold_value(id)
  local s = sat[id]
  if not s then
    local ok, v = pcall(msix.store.get, "sat:" .. id)
    s = ok and type(v) == "table" and type(v.v) == "number" and type(v.t) == "number" and v or {v = 0, t = os.time()}
    sat[id] = s
  end
  return s.v * 0.5 ^ (math.max(0, os.time() - s.t) / sat_half)
end
local function moved(pl, good) return 1 + swing * (2 * steady(pl.id, good, window()) - 1) end
local function supply_price(pl, g) return math.floor(g.price * moved(pl, g.id) + 0.5) end
-- What a dealer pays for n units now, every unit a little less than the one before; and for the first one.
local function dealer_pays(pl, g, n, mult, after)
  local pays = tonumber(pl.pays[g.id])
  if not pays then return nil end
  local v, total, first = after or sold_value(pl.id), 0, nil
  for _ = 1, n do
    local unit = g.price * pays * moved(pl, g.id) * (mult or 1) * (1 - math.min(max_sat, max_sat * v / sat_depth))
    first = first or math.floor(unit)
    total, v = total + unit, v + g.price
  end
  return math.floor(total), first or 0, v
end
-- What he pays for everything in the bag that he buys, sold in one go; and how many units that is.
local function bag_worth(pl, r, mult)
  local total, n, v = 0, 0, sold_value(pl.id)
  for _, g in ipairs(good_list) do
    local have = r.goods[g.id] or 0
    local sum, _, after = dealer_pays(pl, g, have, mult, v)
    if sum and have > 0 then total, n, v = total + sum, n + have, after end
  end
  return total, n
end
local function haggled(p, pl)
  local ok, v = pcall(msix.store.get, "hag:" .. p.character_id .. ":" .. pl.id)
  return ok and tonumber(v) or nil
end
local function fence_rate(pl)
  local lo, hi = num(F.rate_min, 0.95, 0, 2), num(F.rate_max, 1.1, 0, 2)
  return lo + (math.max(lo, hi) - lo) * steady(pl.id, "fence", window())
end
local function reported(p, level, label)
  local ok, done = pcall(msix.combat.raise_wanted, {session = p.session, level = math.floor(num(level, 1, 1, 5)), label = label})
  if ok and done then notify(p.session, "~r~Someone called the police~s~") end
end

-- ---- deals ----------------------------------------------------------------------------------------------------------
local acts = {}
local function want(params)
  local g = goods[params.good or ""]
  if not g then fail("invalid", "Which goods?") end
  local n = math.tointeger(tonumber(params.n))
  if not n or n < 1 or n > 1000 then fail("invalid", "How many?") end
  return g, n
end

function acts.buy(p, params)
  local g, n = want(params)
  local pl, at = dealing(p, "supplier")
  on_foot(p, at)
  local id = p.character_id
  local r = ready(id)
  local room = carry - units(r.goods)
  if room <= 0 then fail("unavailable", "You carry " .. carry .. " already") end
  n = math.min(n, room)
  local ok, back = limit("buy", p.account, n, buy_hourly, buy_daily)
  if not ok then fail("unavailable", "He has not that much for you right now") end
  local cost = supply_price(pl, g) * n
  owe(id, r, {buy = true, good = g.id, n = n, dollars = cost, reason = "street goods"})
  local done, paid = pcall(function() save(id); return settle(id) end)
  if not done then back(); error(paid, 0) end
  if not paid then fail("busy", "Paying takes a moment. Look in your bag shortly") end
  react(p, (npcs[pl.id] or {}).entity, "handover")
  return "Bought " .. n .. " " .. g.name .. " for ~g~" .. money(cost) .. "~s~"
end

-- The dealer in front of the player, who may sell to him, the record and what haggling brought.
local function selling(p)
  local pl, at = dealing(p, "dealer")
  on_foot(p, at)
  local r = ready(p.character_id)
  local mult = haggled(p, pl)
  if mult == 0 then fail("unavailable", "He does not want to see you right now") end
  return pl, r, mult
end
local function sell(p, pl, r, mult, g, n)
  local id = p.character_id
  n = math.min(n, r.goods[g.id] or 0)
  if n < 1 then fail("unavailable", "You have no " .. g.name) end
  local total = dealer_pays(pl, g, n, mult)
  if not total or total < 1 then fail("unavailable", "He does not buy " .. g.name) end
  half[id] = true
  take_units(r.goods, g.id, n)
  owe(id, r, {good = g.id, n = n, dollars = total, reason = "street deal"})
  save(id)
  sat[pl.id] = {v = sold_value(pl.id) + g.price * n, t = os.time()}
  pcall(msix.store.set, "sat:" .. pl.id, sat[pl.id], {ttl_s = math.floor(sat_half * 20) + 1})
  return n, total, settle(id)
end
local function sold(p, pl)
  react(p, (npcs[pl.id] or {}).entity, "handover")
  if chance(D.report_chance) then reported(p, D.report_level or 2, "street deal") end
end
function acts.sell(p, params)
  local g, n = want(params)
  local pl, r, mult = selling(p)
  local count, total = sell(p, pl, r, mult, g, n)
  sold(p, pl)
  return "Sold " .. count .. " " .. g.name .. " for ~g~" .. money(total) .. "~s~"
end
-- Everything he buys, in one press. Each good is its own payment with its own key; one the ledger did not answer yet stops
-- here (it is asked again), and the rest stays in the bag.
function acts.sell_all(p)
  local pl, r, mult = selling(p)
  local count, dollars = 0, 0
  for _, g in ipairs(good_list) do
    if (r.goods[g.id] or 0) > 0 and pl.pays[g.id] then
      local ok, n, total, paid = pcall(sell, p, pl, r, mult, g, r.goods[g.id])
      if not ok then
        if count == 0 then error(n, 0) end
        break
      end
      count, dollars = count + n, dollars + total
      if not paid then break end
    end
  end
  if count < 1 then fail("unavailable", "You have nothing he buys") end
  sold(p, pl)
  return "Sold " .. count .. " for ~g~" .. money(dollars) .. "~s~"
end

-- One try per dealer in haggle_s; the answer is in the store, so leaving and coming back does not give another.
function acts.haggle(p)
  if p.offer then return acts.offer_haggle(p) end
  local pl, at = dealing(p, "dealer")
  on_foot(p, at)
  local win, walk = num(D.haggle_win, 0.45, 0, 1), num(D.haggle_walk, 0.2, 0, 1)
  local roll, answer = math.random(), 1
  if roll < win then answer = 1 + num(D.haggle_up, 0.08, 0, 1) elseif roll < win + walk then answer = 0 end
  if haggled(p, pl) or msix.store.set("hag:" .. p.character_id .. ":" .. pl.id, answer, {ttl_s = haggle_s, if_absent = true}) ~= true then
    fail("unavailable", "That was his last word")
  end
  react(p, (npcs[pl.id] or {}).entity, answer > 1 and "nod" or "refuse")
  if answer == 0 then return "~r~He sends you away~s~" end
  return answer > 1 and "~g~He pays more~s~" or "He does not move"
end

-- "Who pays?" at a supplier, "Who sells?" at a dealer: the answer and the way there. By what is in the bag, else by one unit
-- of each good; a dealer who sent the player away is left out. The nearest supplier.
local send_route
local function best_dealer(p, r)
  local best, best_v
  for _, pl in ipairs(place_list) do
    if pl.kind == "dealer" and open("dealer") and not (npcs[pl.id] or {}).closed_until then
      local mult = haggled(p, pl)
      local v = 0
      if mult ~= 0 then
        if units(r.goods) > 0 then v = bag_worth(pl, r, mult)
        else for _, g in ipairs(good_list) do v = math.max(v, (select(2, dealer_pays(pl, g, 1, mult)) or 0) / g.price) end end
      end
      if v > 0 and (not best or v > best_v) then best, best_v = pl, v end
    end
  end
  return best
end
function acts.tip(p)
  local at = pose(p.session)
  if in_activity(p) then fail("unavailable", "Finish your activity first") end
  local here = at and place_at(at)
  local best
  if here and here.kind == "dealer" then
    local best_d
    for _, pl in ipairs(place_list) do
      if pl.kind == "supplier" and (not best or flat(at, pl) < best_d) then best, best_d = pl, flat(at, pl) end
    end
  else best = best_dealer(p, load(p.character_id)) end
  if not best then fail("unavailable", "Nobody right now") end
  p.route, p.route_to = best.id, nil
  send_route(p, best)
  if here then react(p, (npcs[here.id] or {}).entity, "nod") end
  return best.name .. (best.kind == "dealer" and " pays best now" or " has goods")
end

-- ---- people in the street -------------------------------------------------------------------------------------------
local asked = {}  -- entity -> until (ms)
local function street_open() return drugs_on and S.enabled == true and npc_fn("near") ~= nil end
-- Most passers-by want nothing: who buys is the same for every player and changes with the prices.
local function buys(entity) return steady("buyer", entity, window()) < num(S.buyers, 0.35, 0, 1) end
-- "Sell to people": nobody in the street is offered before the player chose it. It ends with the last goods.
function acts.corner(p)
  if not street_open() then fail("unavailable", "Not on this server") end
  if p.corner then
    p.corner = nil
    return "You leave people alone"
  end
  if units(ready(p.character_id).goods) < 1 then fail("unavailable", "You have nothing to sell") end
  p.corner = true
  return "Walk the streets. ~y~Some people~s~ buy"
end

-- `entity`: the person whose prompt was used; without one, the nearest who was not asked yet.
function acts.ask(p, params)
  if not street_open() then fail("unavailable", "Not on this server") end
  local _, at = dealing(p)
  on_foot(p, at)
  local r = ready(p.character_id)
  if units(r.goods) < 1 then fail("unavailable", "You have nothing to sell") end
  local t = now()
  if (p.ask_at or 0) > t then fail("too_fast", "Not so fast") end
  local ok, people = pcall(msix.npcs.near, {session = p.session, radius = num(S.reach_m, 4, 1, 15)})
  local person, others
  for _, n in ipairs(ok and tab(people) or {}) do
    if (asked[n.entity] or 0) <= t and (not params.entity or n.entity == params.entity) then
      if params.entity or buys(n.entity) then person = n; break end
      others = true
    end
  end
  if not person then
    p.ask_at = t + 1000  -- looking around has its price too, for the server
    fail("unavailable", others and "Nobody here is buying" or "Walk up to someone new")
  end
  p.ask_at = t + num(S.gap_s, 6, 0, 600) * 1000
  asked[person.entity] = t + num(S.again_s, 600, 1, 86400) * 1000
  p.offer = nil
  if chance(num(S.refuse, 0.3, 0, 1)) then
    react(p, person.entity, "refuse")
    return "~r~Not interested~s~"
  end
  react(p, person.entity, "greet")
  -- The cheaper a good, the more people ask for it.
  local have = {}
  for i, g in ipairs(good_list) do
    if (r.goods[g.id] or 0) > 0 then for _ = i, #good_list do have[#have + 1] = g end end
  end
  local g = have[math.random(#have)]
  local n = math.min(math.random(1, 3), r.goods[g.id])
  local lo, hi = num(S.price_min, 1.25, 0, 10), num(S.price_max, 1.55, 0, 10)
  p.offer = {good = g.id, n = n, dollars = math.floor(g.price * n * (lo + (hi - lo) * math.random())), entity = person.entity,
             x = at.x, y = at.y, till = t + num(S.offer_s, 20, 3, 300) * 1000}
  return n .. " " .. g.name .. " for ~g~" .. money(p.offer.dollars) .. "~s~?"
end
local function offer_of(p)
  local o = p.offer
  if not o then fail("unavailable", "Nobody is asking") end
  local _, at = dealing(p)
  if now() > o.till or flat(at, o) > 8 then p.offer = nil; fail("unavailable", "They walked off") end
  return o, at
end
function acts.offer_haggle(p)
  local o = offer_of(p)
  if o.haggled then fail("unavailable", "Take it or leave it") end
  o.haggled = true
  local roll = math.random()
  local win, walk = num(S.haggle_win, 0.4, 0, 1), num(S.haggle_walk, 0.3, 0, 1)
  if roll < win then
    o.dollars = math.floor(o.dollars * (1 + num(S.haggle_up, 0.2, 0, 2)))
    react(p, o.entity, "nod")
    return "~g~" .. money(o.dollars) .. "~s~, last word"
  end
  react(p, o.entity, "refuse")
  if roll < win + walk then
    p.offer = nil
    return "~r~They walk off~s~"
  end
  return "No. ~g~" .. money(o.dollars) .. "~s~"
end
function acts.offer_no(p)
  if p.offer then react(p, p.offer.entity, "bye") end
  p.offer = nil
  return "You leave it"
end
function acts.offer_yes(p)
  local o, at = offer_of(p)
  on_foot(p, at)
  local id = p.character_id
  local r = ready(id)
  p.offer = nil
  if (r.goods[o.good] or 0) < o.n then fail("unavailable", "You no longer have that") end
  if not limit("street", p.account, 1, num(S.hourly, 30, 0, 1e6), 1e9) then
    fail("unavailable", "Word is out. Go to a dealer, or wait an hour")
  end
  half[id] = true
  take_units(r.goods, o.good, o.n)
  owe(id, r, {good = o.good, n = o.n, dollars = o.dollars, reason = "street deal"})
  save(id)
  settle(id)
  react(p, o.entity, "handover")
  if chance(S.report_chance) then
    pcall(msix.npcs.set_state, {entity = o.entity, state = "flee"})
    reported(p, S.report_level or 1, "street deal")
  end
  return "Sold " .. o.n .. " " .. goods[o.good].name .. " for ~g~" .. money(o.dollars) .. "~s~"
end

-- ---- the stash at home ----------------------------------------------------------------------------------------------
local function at_home(p) return drugs_on and H.enabled == true and instance_of(p) == "home:" .. p.character_id end
local function shift(p, params, put)
  if not at_home(p) then fail("unavailable", "Your stash is inside your home") end
  local g, n = want(params)
  local r = ready(p.character_id)
  local from, to = put and r.goods or r.stash, put and r.stash or r.goods
  if (from[g.id] or 0) < 1 then fail("unavailable", "No " .. g.name .. " there") end
  n = math.min(n, from[g.id], (put and stash_units or carry) - units(to))
  if n < 1 then fail("unavailable", "No room") end
  half[p.character_id] = true
  take_units(from, g.id, n)
  to[g.id] = (to[g.id] or 0) + n
  save(p.character_id)
  return n .. " " .. g.name .. (put and " put away" or " taken")
end
function acts.stash(p, params) return shift(p, params, true) end
function acts.unstash(p, params) return shift(p, params, false) end

-- ---- the fence ------------------------------------------------------------------------------------------------------
function acts.jewels(p)
  if not open("fence") then fail("unavailable", "Not on this server") end
  local on, failed = jewellery(p.character_id)
  if not failed then on, failed = jewellery(p.character_id, not on) end
  if failed then fail("busy", "Try again in a moment") end
  return on and "Jewellery robberies now give you ~y~goods~s~ for a pawn shop" or "Jewellery robberies pay you ~g~cash~s~"
end
function acts.fence(p)
  local pl, at = dealing(p, "fence")
  on_foot(p, at)
  local id = p.character_id
  jewellery(id)
  local r = ready(id)
  local dollars = math.floor(r.loot * fence_rate(pl))
  if dollars < 1 then fail("unavailable", "You have no jewellery") end
  half[id] = true
  r.loot = 0
  owe(id, r, {dollars = dollars, reason = "jewellery"})
  save(id)
  settle(id)
  react(p, (npcs[pl.id] or {}).entity, "handover")
  return "Sold the jewellery for ~g~" .. money(dollars) .. "~s~"
end

-- ---- stolen cars ----------------------------------------------------------------------------------------------------
local price = tab(C.price)
local by_class, model_class, model_label, classes = {}, {}, {}, {}
do
  local ok, all = pcall(msix.vehicles.models)
  local names = {}
  for name in pairs(ok and tab(all) or {}) do names[#names + 1] = name end
  table.sort(names)
  for _, name in ipairs(names) do
    local m = all[name]
    if type(m) == "table" and num(price[m.category or ""], 0, 0, 1e7) >= 1 and not m.restricted and m.support ~= "planned" then
      if not by_class[m.category] then by_class[m.category] = {}; classes[#classes + 1] = m.category end
      table.insert(by_class[m.category], name)
      model_class[name] = m.category
      model_label[name] = readable.car(name, m.label)
    end
  end
  table.sort(classes)
end
local list = {orders = {}}
-- The list of this half hour: the same for everyone and after a restart (made from the clock, not kept).
local function orders()
  local period = os.time() // list_s
  if list.period == period then return list.orders, period end
  local out, used = {}, {}
  if #classes > 0 then
    for i = 1, math.floor(num(C.models, 3, 0, 10)) do
      local names = by_class[classes[1 + math.floor(steady("class", i, period) * #classes)]]
      local name = names[1 + math.floor(steady("model", i, period) * #names)]
      if not used[name] then
        used[name] = true
        out[#out + 1] = {id = "m" .. i, model = name, name = model_label[name], dollars = math.floor(price[model_class[name]])}
      end
    end
    for i = 1, math.floor(num(C.classes, 3, 0, 10)) do
      local class = classes[1 + math.floor(steady("any", i, period) * #classes)]
      if not used["any " .. class] then
        used["any " .. class] = true
        out[#out + 1] = {id = "c" .. i, class = class, name = readable.class(class), dollars = math.floor(price[class] * num(C.class_share, 0.6, 0, 1))}
      end
    end
  end
  list.period, list.orders = period, out
  return out, period
end
local cars = {}  -- entity -> {x, y, since, seen, hits, speed, px, py, fresh}
local HIT, BRAKES, FLOOR = num(C.hit_mps, 9, 1, 100), 10, num(C.min_condition, 0.4, 0, 1)
local function condition(c) return c and math.max(FLOOR, 1 - num(C.hit_cost, 0.12, 0, 1) * c.hits) or 1 end
-- One look at the street car a player drives. A hit is a loss of speed no brakes give, between two looks that both
-- brought a new position: a gap, a stale position or a late one never counts against the player.
local function watch(p, t)
  local car = street_car(p)
  p.car = car and car.entity or nil
  if not car then return end
  local c = cars[car.entity]
  if not c then
    c = {x = car.x, y = car.y, since = t, hits = 0}
    cars[car.entity] = c
  end
  local fresh = c.px ~= nil and (car.x ~= c.px or car.y ~= c.py) and t - c.seen <= 1000
  if fresh and c.fresh and c.speed - car.speed > HIT + BRAKES * (t - c.seen) / 1000 then
    c.hits = c.hits + 1
    if p.told_hit ~= car.entity then
      p.told_hit = car.entity
      notify(p.session, "The car took a hit: a buyer pays less")
    end
  end
  c.fresh, c.px, c.py, c.speed, c.seen = fresh, car.x, car.y, car.speed, t
end
local function done_key(period, o, account) return "cars:o:" .. period .. ":" .. o.id .. ":" .. account end
-- The best paid order this car fills that the account has not filled yet; nil and whether one was filled already.
local function order_for(car, account)
  local all, period = orders()
  local best, had
  for _, o in ipairs(all) do
    if (o.model and o.model == car.model) or (o.class and o.class == model_class[car.model]) then
      local ok, v = pcall(msix.store.get, done_key(period, o, account))
      if ok and v ~= nil then had = true
      elseif not best or o.dollars > best.dollars then best = o end
    end
  end
  return best, period, had
end
local function car_wait(p)
  local ok, v = pcall(msix.store.get, "cars:cd:" .. p.account)
  return math.max(0, (ok and math.tointeger(v) or 0) - os.time())
end
-- What the yard pays for the car this player sits in, or an error that says why not.
local function car_quote(p, pl)
  local car = street_car(p)
  if not car then fail("unavailable", riding(p) and "He buys cars from the street, not yours" or "Bring a car from the street") end
  if car.speed > num(C.stop_mps, 2, 0.1, 50) then fail("unavailable", "Stop the car") end
  local o, period, had = order_for(car, p.account)
  if not o then fail("unavailable", had and "You brought him that one already" or "Not on his list") end
  local c = cars[car.entity]
  local far = num(C.min_drive_m, 250, 0, 1e5)
  if c and flat(c, pl) < far then fail("unavailable", ("Too close: take one at least %d m from here"):format(far)) end
  if not c or now() - c.since < num(C.min_drive_s, 20, 0, 3600) * 1000 then fail("unavailable", "Drive it a little longer first") end
  return math.max(1, math.floor(o.dollars * condition(c))), car, o, period
end
function acts.car(p)
  local pl = dealing(p, "yard")
  local dollars, car, o, period = car_quote(p, pl)
  local id = p.character_id
  local r = ready(id)
  -- The cooldown and the hour are taken first and given back when the car is not. So is the debt, written down before the
  -- car goes: a store that refuses costs nobody a car, and a server that stops right after still pays.
  local cd, wait = "cars:cd:" .. p.account, math.floor(num(C.cooldown_s, 240, 1, 86400))
  if msix.store.set(cd, os.time() + wait, {ttl_s = wait, if_absent = true}) ~= true then
    fail("unavailable", "He wants no car from you for " .. math.max(1, car_wait(p)) .. " s")
  end
  local ok, back = limit("cars", p.account, 1, num(C.hourly, 6, 0, 1e6), num(C.daily, 30, 0, 1e6))
  local function undo(code, text)
    pcall(msix.store.delete, cd)
    if back then back() end
    fail(code, text)
  end
  if not ok then undo("unavailable", "Enough cars for now") end
  -- Void until the very moment the car is asked for: a call the server cuts off before that pays nothing.
  local key = owe(id, r, {dollars = dollars, reason = "stolen car"})
  void[key] = true
  if not pcall(save, id) then
    void[key] = nil
    undo("busy", "Try again in a moment")
  end
  void[key] = nil
  local okt, taken = pcall(msix.npcs.take_car, {session = p.session, entity = car.entity})
  if not okt or taken ~= true then
    void[key] = true
    pcall(settle, id)  -- takes the debt back; a store that refuses now is asked again by the 30 s round
    undo("unavailable", "Stay in the car")
  end
  pcall(msix.store.set, done_key(period, o, p.account), true, {ttl_s = 2 * list_s})
  pcall(settle, id)
  cars[car.entity] = nil
  p.yard_said = pl.id  -- he still sits in it: no second offer for it
  return "Sold for ~g~" .. money(dollars) .. "~s~. Leave the car here"
end

-- ---- a way there ----------------------------------------------------------------------------------------------------
-- The route goes out as the player's own one (source "home", as online.homes sends its: the clients know that one). A
-- robbery's, a job's or a race's objective shows over it and is never wiped by it.
local function clear_route(p)
  if p.route then p.route, p.route_to = nil, nil; send(p.session, "online.objective", {source = "home", text = ""}) end
end
function send_route(p, pl)
  local to = spot_of(pl)
  if p.route_to and flat(p.route_to, to) < 3 then return end
  p.route_to = {x = to.x, y = to.y}
  send(p.session, "online.objective", {source = "home", text = "Go to ~y~" .. pl.name .. "~s~", x = to.x, y = to.y, z = to.z})
end
function acts.route(p, params)
  local pl = places[params.place or ""]
  if not pl or not open(pl.kind) then fail("invalid", "Which place?") end
  if in_activity(p) then fail("unavailable", "Finish your activity first") end
  if p.route == pl.id then clear_route(p); return "Route cleared" end
  p.route, p.route_to = pl.id, nil
  send_route(p, pl)
  return "Route set"
end

-- ---- what the page shows --------------------------------------------------------------------------------------------
local function state(p)
  local jewels = jewellery(p.character_id)
  local r = load(p.character_id)
  local at = pose(p.session)
  local street = on_street(p)
  local pl = at and street and place_at(at) or nil
  local ok, cash = pcall(msix.economy.balance, {character_id = p.character_id, currency = CURRENCY, kind = "cash"})
  local out = {cash = ok and math.floor((tonumber(tab(cash).balance) or 0) / 100) or 0, carried = units(r.goods), carry = carry,
               loot = r.loot, jewels = jewels, fence = open("fence"), stars = p.stars or 0,
               street = street and street_open() and not prompts.can(p.session),  -- with press E the offer is at the person
               corner = street and street_open() and prompts.can(p.session) and p.corner == true,
               people = street and street_open() and prompts.can(p.session),
               drugs = drugs_on, home = at_home(p), stash_units = stash_units, next_s = window_s - os.time() % window_s,
               legal = LEGAL ~= nil and legal_on, goods = {}, cars = {}}
  local mult = pl and pl.kind == "dealer" and haggled(p, pl) or nil
  -- Opened from a person's prompt: the page is the panel of that deal (told once).
  if p.deal_at then out.deal, p.deal_at = now() - p.deal_at < 10000 or nil, nil end
  if pl then
    out.place = {id = pl.id, kind = pl.kind, name = pl.name, closed = (npcs[pl.id] or {}).closed_until ~= nil or mult == 0, haggled = mult ~= nil,
                 rate = pl.kind == "fence" and math.floor(fence_rate(pl) * 100 + 0.5) or nil}
  end
  for _, g in ipairs(good_list) do
    local have = r.goods[g.id] or 0
    local row = {id = g.id, name = g.name, have = have, stash = r.stash[g.id] or 0}
    if pl and pl.kind == "supplier" then row.price = supply_price(pl, g) end
    if pl and pl.kind == "dealer" then
      row.all, row.price = dealer_pays(pl, g, math.max(1, have), mult ~= 0 and mult or nil)
      if have < 1 then row.all = nil end
    end
    out.goods[#out.goods + 1] = row
  end
  if out.place and pl.kind == "dealer" and mult ~= 0 then out.place.total, out.place.count = bag_worth(pl, r, mult) end
  local o = p.offer
  if o and now() <= o.till then
    out.offer = {name = goods[o.good].name, n = o.n, dollars = o.dollars, haggled = o.haggled == true, left_s = (o.till - now()) // 1000}
  end
  if open("yard") then
    local all, period = orders()
    for _, x in ipairs(all) do
      local okk, had = pcall(msix.store.get, done_key(period, x, p.account))
      out.cars[#out.cars + 1] = {name = x.name, dollars = x.dollars, done = okk and had ~= nil or nil}
    end
    out.cars_next_s, out.cars_wait_s = list_s - os.time() % list_s, car_wait(p)
    local car = street_car(p)
    if car then
      local order, c = order_for(car, p.account), cars[car.entity]
      out.car = {name = model_label[car.model] or "This car", condition = math.floor(condition(c) * 100 + 0.5),
                 dollars = order and math.floor(order.dollars * condition(c)) or nil}
    end
  end
  out.goods, out.cars = array(out.goods), array(out.cars)
  return out
end
-- Where to go: each place with its distance and one price. A supplier: his cheapest good now. A dealer: what he pays for the
-- whole bag, with an empty bag the good he pays best for. `best`: the dealer who pays most.
local function place_rows(p)
  local at = pose(p.session)
  local r = load(p.character_id)
  local top = open("dealer") and best_dealer(p, r) or nil
  local rows = {}
  for _, pl in ipairs(place_list) do
    if open(pl.kind) then
      local row = {id = pl.id, kind = pl.kind, name = pl.name, m = at and math.floor(flat(at, spot_of(pl))) or nil,
                   on = p.route == pl.id or nil, best = pl == top or nil}
      if pl.kind == "supplier" or pl.kind == "dealer" then
        local mult = pl.kind == "dealer" and haggled(p, pl) or nil
        local total, n = 0, 0
        if pl.kind == "dealer" then total, n = bag_worth(pl, r, mult) end
        if mult == 0 then row.hint = "Not now"
        elseif n > 0 then row.hint = n .. " for " .. money(total)
        else
          local pick, pick_v, pick_dollars
          for _, g in ipairs(good_list) do
            local v
            if pl.kind == "supplier" then v = supply_price(pl, g) else v = select(2, dealer_pays(pl, g, 1, mult)) end
            local share = v and (pl.kind == "supplier" and -v or v) / g.price
            if share and (not pick or share > pick_v) then pick, pick_v, pick_dollars = g, share, v end
          end
          if pick then row.hint = pick.name .. " " .. money(pick_dollars) end
        end
      elseif pl.kind == "fence" and r.loot > 0 then row.hint = money(math.floor(r.loot * fence_rate(pl))) end
      rows[#rows + 1] = row
    end
  end
  return {places = array(rows)}
end

-- ---- players coming and going, death and arrest -----------------------------------------------------------------------
local function account_of(session, id)
  local ok, s = pcall(msix.session.get, {session = session})
  return ok and type(s) == "table" and type(s.account_id) == "string" and s.account_id ~= "" and s.account_id or id
end
local function player(session, id)
  local p = players[session]
  if p and p.character_id == id then return p end
  p = {session = session, character_id = id, account = account_of(session, id), stars = 0}
  players[session] = p
  return p
end
local function lose(id, share, why)
  pcall(jewellery, id)
  local ok, r = pcall(load, id)
  if not ok then return end
  local lost = 0
  for _, g in ipairs(good_list) do
    local have = r.goods[g.id] or 0
    local n = math.min(have, math.ceil(have * share))
    if n > 0 then
      half[id] = true
      lost = lost + n
      take_units(r.goods, g.id, n)
    end
  end
  local loot = math.min(r.loot, math.ceil(r.loot * share))
  if loot > 0 then half[id] = true end
  r.loot = r.loot - loot
  if (lost == 0 and loot == 0) or not pcall(save, id) then return end
  for session, p in pairs(players) do
    if p.character_id == id then
      p.offer = nil
      notify(session, why .. (lost > 0 and " ~r~-" .. lost .. "~s~ goods" or "") .. (loot > 0 and " ~r~-" .. money(loot) .. "~s~ jewellery" or ""))
    end
  end
end

if enabled then
  msix.on("resource.started", function(e) if type(e) == "table" and e.id == LEGAL_RES then
    legal_on = true
    pcall(msix.emit, "online.underworld.here", {})  -- it can offer our page too
  end end)
  msix.on("resource.stopped", function(e) if type(e) == "table" and e.id == LEGAL_RES then legal_on = false end end)
  msix.on(LEGAL_RES .. ".here", function() legal_on = true end)
  msix.on("session.character_activated", function(e)
    if type(e) ~= "table" or not e.session or not e.character_id then return end
    player(e.session, e.character_id)
    pcall(settle, e.character_id)
  end)
  local function gone(e)
    local p = type(e) == "table" and players[e.session or ""]
    if not p then return end
    players[e.session] = nil
    prompts.drop(e.session)
    for _, o in pairs(players) do if o.character_id == p.character_id then return end end
    recs[p.character_id] = nil
  end
  msix.on("session.character_deactivated", gone)
  msix.on("session.closed", gone)
  msix.on("gameplay.player.died", function(e)
    if type(e) == "table" and e.character_id then lose(e.character_id, num(D.death_loss, 0.5, 0, 1), "You died:") end
  end)
  local function arrested(e)
    local id = type(e) == "table" and e.character_id
    if not id then return end
    for _, p in pairs(players) do
      if p.character_id == id then
        if p.arrested_at and now() - p.arrested_at < 15000 then return end  -- the same arrest, told twice
        p.arrested_at = now()
      end
    end
    lose(id, num(D.arrest_loss, 0.75, 0, 1), "The police took:")
  end
  msix.on("sixm.police.arrested", arrested)
  msix.on("sixm.wanted.changed", function(e)
    if type(e) ~= "table" or not e.session then return end
    local p, level = players[e.session], math.tointeger(e.level) or 0
    if p then p.stars = level end
    if level == 0 and e.reason == "arrested" then arrested(e) end
  end)
end

-- ---- the people at the places -----------------------------------------------------------------------------------------
local function snowing()
  local ok, w = pcall(msix.world.state)
  local name = ok and tostring(tab(w).weather) or ""
  return name:find("^snow") ~= nil or name == "blizzard"
end
-- Chosen when he is put there: the weather never changes a person who stands there.
local function model_of(pl)
  local model = pl.model or MODELS[pl.kind]
  if pl.winter == false or not snowing() then return model end
  return type(pl.winter) == "string" and pl.winter or WINTER[model] or model
end
local function staff(pl, session, t)
  local site = "uw_" .. pl.id
  if not has_site(site, t) then npcs[pl.id] = nil; return end
  local ok, all = pcall(msix.npcs.list, {site = site})
  all = ok and tab(all) or {}
  local n = npcs[pl.id]
  if n and n.closed_until then
    if t < n.closed_until then return end
    for _, x in ipairs(all) do pcall(msix.npcs.remove, {entity = x.entity}) end
    all = {}
  end
  local here = all[1]
  -- He stands where the server put him: pushed away he is put back (once a minute).
  local stand = read_spot(pl)
  if here and stand and here.state == "normal" and t >= (pl.back_at or 0) and (flat(here, stand) > 6 or math.abs(here.z - stand.z) > 3) then
    pl.back_at = t + 60000
    pcall(msix.npcs.remove, {entity = here.entity})
    here = nil
  end
  if here then
    npcs[pl.id] = {entity = here.entity, x = here.x, y = here.y, z = here.z, closed_until = here.state == "dead" and t + 300000 or nil}
    return
  end
  npcs[pl.id] = nil
  local spot = stand
  if spot then
    local ok, err = pcall(msix.npcs.spawn, {site = site, model = model_of(pl), x = spot.x, y = spot.y, z = spot.z,
                                            heading = spot.heading or 0, behaviour = "stand"})
    if not ok and not pl.warned then
      pl.warned = true
      msix.log.warn("online.underworld: nobody could be put at", pl.id .. ":", tostring(err))
    end
  end
end

-- ---- press E ----------------------------------------------------------------------------------------------------------
local TITLES = {supplier = "Supplier", dealer = "Dealer", fence = "Pawn broker", yard = "Car buyer"}
local GREET_M, GREET_MS, MAX_PEOPLE = 3.5, 60000, 3
local function reason_of(err)
  local code, text = tostring(err):match("^([a-z_]+): (.*)$")
  return text and ({invalid = true, unavailable = true, insufficient_funds = true, too_fast = true, busy = true})[code] and text or nil
end
-- The price in a label: it stays while he would pay as much or up to 1 % more, so the prompt does not flicker.
local function label_price(p, key, dollars)
  local q = p.quote
  if q and q.key == key and dollars >= q.dollars and dollars <= q.dollars * 1.01 then return money(q.dollars) end
  p.quote = {key = key, dollars = dollars}
  return money(dollars)
end
local function place_options(p, pl)
  local r, out = load(p.character_id), {}
  local function add(id, label, key) out[#out + 1] = {id = id, label = label, key = key} end  -- each keeps its key, whatever else is there
  if pl.kind == "supplier" then
    if units(r.goods) < carry then add("buy", "Buy", "E") end
    add("tip", "Who pays best?", "G")
    if street_open() and units(r.goods) > 0 then add("corner", p.corner and "Leave people alone" or "Sell to people", "B") end
  elseif pl.kind == "dealer" then
    local mult = haggled(p, pl)
    if mult == 0 then return out end
    local total, n = bag_worth(pl, r, mult)
    if n > 0 then
      add("sell_all", "Sell all  " .. label_price(p, pl.id .. n .. ":" .. tostring(mult), total), "E")
      if not mult then add("haggle", "Haggle", "G") end
      add("choose", "Choose", "B")
    else add("tip", "Who has goods?", "E") end
  elseif pl.kind == "fence" then
    local on = jewellery(p.character_id)
    r = load(p.character_id)
    local dollars = math.floor(r.loot * fence_rate(pl))
    if dollars > 0 then add("fence", "Sell jewellery  " .. money(dollars), "E") end
    add("jewels", on and "Stop working for him" or "Work for him", "G")
  end
  return out
end
-- At a yard in a car the server does not know as a street car. A SixM car: his words, once a visit. Else it may be one the
-- game parked there itself, which only the player's own game knows: the prompt is drawn for who sits in a car, and its
-- answer says why not, once a visit.
local function other_car(p, here, at)
  if riding(p) then
    if p.yard_said ~= here.id and prompts.can(p.session) then
      p.yard_said = here.id
      notify(p.session, "He buys cars from the street, not yours")
    end
    return nil
  end
  if p.yard_said == here.id then return nil end
  for _, o in pairs(players) do  -- a passenger: the driver sells it
    local there = o ~= p and o.car and pose(o.session)
    if there and flat(there, at) <= 6 then return nil end
  end
  return {x = here.x, y = here.y, z = here.z, radius = here.radius, height = 12, vehicle = "only", title = TITLES.yard,
          options = {{id = "car", label = "Sell car"}}}
end
-- Everything this player can press E at now. Nothing while the police look for him, in a race, dead or in another world.
local function offers(p, at, t)
  local want = {}
  local here = place_at(at)
  if p.yard_said and not (here and here.id == p.yard_said) then p.yard_said = nil end
  local rec = recs[p.character_id]
  if p.corner and rec and units(rec.goods) < 1 then p.corner = nil end
  local selling_street = not here and street_open() and (p.corner and rec or p.offer)
  if not here and not selling_street then return want end
  if (p.stars or 0) > 0 or not on_street(p) or not alive(p) or in_activity(p) then return want end
  if here and here.kind == "yard" then
    if not p.car then
      want["uw:" .. here.id] = other_car(p, here, at)
      return want
    end
    local ok, dollars = pcall(car_quote, p, here)
    local wait = ok and car_wait(p) or 0
    if ok and wait == 0 then
      want["uw:" .. here.id] = {x = here.x, y = here.y, z = here.z, radius = here.radius, height = 12, vehicle = "only", title = TITLES.yard,
                                options = {{id = "car", label = "Sell car  " .. money(dollars)}}}
    elseif prompts.can(p.session) and p.told_yard ~= p.car then
      local why = ok and "He wants no car from you for " .. wait .. " s" or reason_of(dollars)
      if why ~= "Stop the car" then
        p.told_yard = p.car
        if why then notify(p.session, why) end
      end
    end
    return want
  end
  if riding(p) or street_car(p) then return want end
  if here then
    local n = npcs[here.id]
    if n and n.closed_until then return want end
    if n and flat(at, n) <= GREET_M and p.greeted ~= here.id and t >= (p.greet_at or 0) then
      p.greeted, p.greet_at = here.id, t + GREET_MS
      react(p, n.entity, haggled(p, here) == 0 and "refuse" or "greet")
    end
    local options = place_options(p, here)
    if #options > 0 then
      local q = {title = TITLES[here.kind], options = options}
      if n then q.entity, q.radius = n.entity, REACH_M else q.x, q.y, q.z, q.radius, q.height = here.x, here.y, here.z, here.radius, 12 end
      want["uw:" .. here.id] = q
    end
    return want
  end
  local o = p.offer
  if o and t <= o.till and flat(at, o) <= 8 then
    local options = {{id = "offer_yes", label = "Sell  " .. money(o.dollars), key = "E"}}
    if not o.haggled then options[2] = {id = "offer_haggle", label = "Ask for more", key = "G"} end
    options[#options + 1] = {id = "offer_no", label = "No", key = "B"}
    want["uw:ped:" .. o.entity] = {entity = o.entity, radius = 3, title = "Wants " .. o.n .. " " .. goods[o.good].name, options = options}
    return want
  end
  if (p.ask_at or 0) > t or (tonumber(at.speed_mps) or 0) > 4 then return want end
  local ok, people = pcall(msix.npcs.near, {session = p.session, radius = 6})
  local count = 0
  for _, n in ipairs(ok and tab(people) or {}) do
    if (asked[n.entity] or 0) <= t and count < MAX_PEOPLE and buys(n.entity) then
      count = count + 1
      want["uw:ped:" .. n.entity] = {entity = n.entity, radius = PED_M, options = {{id = "ask", label = "Offer"}}}
    end
  end
  return want
end
local function show_prompts(session, p, t)
  if prompts.never(session) then return end
  local at = pose(session)
  if at and p.greeted and flat(at, npcs[p.greeted] or places[p.greeted]) > 15 then p.greeted = nil end
  local ok, want = pcall(offers, p, at or {x = 1e9, y = 1e9, z = 0}, t)
  if not ok then
    if not reason_of(want) then msix.log.warn("online.underworld: prompts:", tostring(want)) end
    return  -- the store or the ledger was busy: what is shown stays, the next look is half a second away
  end
  prompts.sync(session, want)
end

local round = 0
-- The place's own icon on the map (shared/map_legend.hpp) from anywhere (0.2.47: everything that pays is on the whole map;
-- the page lists every place already, so nothing hidden is told). "as" is for games that know these kinds; an older game
-- shows the plain work icon near the place, as before, and leaves the far ones out. blip_m = 0: no marks at all.
local MAP_KINDS = {supplier = "supplier", dealer = "dealer", fence = "pawn", yard = "yard"}
local function look(session, p, t)
  local at = pose(session)
  local street = at and on_street(p)
  local marks, ids = {}, {}
  for _, pl in ipairs(place_list) do
    if street and open(pl.kind) then
      local d = flat(at, pl)
      if d <= 80 and pl.kind ~= "yard" then staff(pl, session, t) end
      local to = spot_of(pl)
      local close = d <= blip_m
      if blip_m > 0 and (close or map_all) then
        local kind = MAP_KINDS[pl.kind]
        marks[#marks + 1] = {id = pl.id, kind = close and "mission" or kind, as = close and kind or nil, x = to.x, y = to.y, z = to.z}
        ids[#ids + 1] = (close and "" or "far:") .. pl.id .. "@" .. math.floor(to.x / 4) .. "/" .. math.floor(to.y / 4)
      end
      if p.route == pl.id then
        if flat(at, to) <= (to == pl and pl.radius or TALK_M) then clear_route(p) else send_route(p, pl) end
      end
    end
  end
  if p.route and in_activity(p) then clear_route(p) end
  local shown = table.concat(ids, ",")
  if shown ~= (p.marks or "") then
    p.marks = shown
    send(session, "online.blips", {layer = "underworld", blips = array(marks)})
  end
  local here = street and place_at(at) or nil
  if here then
    if p.told ~= here.id and (here.kind ~= "yard" or p.car) and not prompts.can(session) and not in_activity(p) then
      p.told = here.id
      notify(session, "~y~" .. here.name .. "~s~: /deal")
    end
  elseif at and p.told and flat(at, places[p.told]) > places[p.told].radius + 20 then
    p.told = nil
  end
end
local function tick()
  local t = now()
  round = round + 1
  for session, p in pairs(players) do
    if open("yard") then watch(p, t) end
    show_prompts(session, p, t)
    if round % 4 == 0 then look(session, p, t) end
  end
  if round % 240 == 0 then
    for e, till in pairs(asked) do if till <= t then asked[e] = nil end end
    for e, c in pairs(cars) do if t - (c.seen or c.since) > 600000 then cars[e] = nil end end
  end
end

-- ---- the page and the chat ----------------------------------------------------------------------------------------------
local CODES = {invalid = true, unavailable = true, insufficient_funds = true, too_fast = true, busy = true}
local function run(p, act, params)
  local fn = type(act) == "string" and acts[act]
  if not fn then fail("invalid", "Unknown") end
  local t = now()
  if p.act_at and t - p.act_at < 250 then fail("too_fast", "Not so fast") end
  p.act_at = t
  return fn(p, params)
end
-- E was pressed: "Buy" and "Choose" open the panel of this deal, anything else happens at once. The answer is a notice,
-- except while the person's next prompt says it.
prompts = require("prompt").new(function(session, id, option)
  local p = players[session]
  if not p then return end
  if option == "buy" or option == "choose" then
    p.deal_at = now()
    send(session, "online.page.open", {page = PAGE})
    return
  end
  local entity
  if option == "ask" then
    local ok, people = pcall(msix.npcs.near, {session = session, radius = 15})
    for _, n in ipairs(ok and tab(people) or {}) do if id == "uw:ped:" .. n.entity then entity = n.entity end end
    if not entity then return end
  end
  if option == "car" and not street_car(p) and not riding(p) then
    local at = pose(session)
    local here = at and place_at(at)
    p.yard_said = here and here.id
    notify(session, "He can't take this one. Try a car from traffic")
    return show_prompts(session, p, now())
  end
  local ok, text = pcall(run, p, option, {entity = entity})
  if not ok then
    local why = reason_of(text)
    if not why then msix.log.warn("online.underworld: prompt", option, "failed:", tostring(text)) end
    notify(session, why or "Something went wrong")
  elseif not p.offer then notify(session, text) end
  show_prompts(session, p, now())
end)
local function serve(method, command, fn)
  msix.commands.register(command, "UI method " .. method, function()
    local call = msix.ui.call()
    if not call.character_id then return msix.ui.error("no_character", "Choose a character first") end
    if not enabled then return msix.ui.error("unavailable", "Not on this server") end
    local ok, r = pcall(fn, player(call.session, call.character_id), tab(call.params))
    if ok then return r end
    local code, text = tostring(r):match("^([a-z_]+): (.*)$")
    if code and CODES[code] then return msix.ui.error(code, text) end
    error(r, 0)
  end)
  msix.ui.register_method({method = method, command = command})
end
serve("online.underworld.state", "underworld-state", state)
serve("online.underworld.places", "underworld-places", place_rows)
serve("online.underworld.act", "underworld-act", function(p, params)
  local text = run(p, params.act, params)
  local s = state(p)
  s.text = text
  -- Nothing left to do here: the panel of one deal closes itself.
  local pl = s.place
  s.done = params.act == "fence" or params.act == "car" or params.act:sub(1, 6) == "offer_" and not s.offer or
           pl and (pl.closed or pl.kind == "supplier" and s.carried >= carry or pl.kind == "dealer" and s.carried == 0) or nil
  return s
end)
serve("online.underworld.legal", "underworld-legal", function(p)
  if not LEGAL or not legal_on then fail("unavailable", "Not on this server") end
  send(p.session, "online.page.open", {page = LEGAL})
  return {opened = LEGAL}
end)

local WORDS = {people = "corner", all = "sell_all", yes = "offer_yes", no = "offer_no", take = "unstash", put = "stash"}
msix.commands.register("deal", "deal <session> [buy|sell|put|take <goods> <n> | all | people | ask | yes | no | haggle | fence | jewels | car | route <place>]: the street business", function(args)
  local session = args[1]
  if type(session) ~= "string" or session == "" then error("invalid: deal <session>", 0) end
  if not enabled then error("unavailable: Not on this server", 0) end
  if not args[2] then
    send(session, "online.page.open", {page = PAGE})
    return "Opening Street."
  end
  local p = players[session]
  if not p then error("unavailable: Choose a character first", 0) end
  if args[2] == "sell" and not args[3] then args[2] = "all" end
  local text = run(p, WORDS[args[2]] or args[2], {good = args[3], n = args[4] or 1000, place = args[3]})
  notify(session, text)
  return (text:gsub("~%a~", ""))
end)
-- Server console: the person of a place stands where this player stands ("clear": nobody stands there).
msix.commands.register("uw-spot", "(server console: script uw-spot <session|clear> <place>) where a place's person stands", function(args)
  local pl = places[args[2] or ""]
  if not pl then error("invalid: script uw-spot <session|clear> <place>", 0) end
  local at = args[1] ~= "clear" and pose(args[1] or "") or nil
  if args[1] ~= "clear" and not at then error("unavailable: no such player", 0) end
  if at and (flat(at, pl) > pl.radius + 15 or math.abs(at.z - pl.z) > 6) then
    error("invalid: stand on the pavement at " .. pl.name .. ", not on a roof", 0)
  end
  local ok, all = pcall(msix.npcs.list, {site = "uw_" .. pl.id})
  for _, x in ipairs(ok and tab(all) or {}) do pcall(msix.npcs.remove, {entity = x.entity}) end
  npcs[pl.id] = nil
  if not at then
    pl.spot = nil
    msix.store.delete("spot:" .. pl.id)
    return pl.id .. ": cleared"
  end
  pl.spot = {x = at.x, y = at.y, z = at.z, heading = at.heading or 0, set = true}
  msix.store.set("spot:" .. pl.id, pl.spot)
  return string.format("%s: npc = {x = %.2f, y = %.2f, z = %.2f, heading = %.1f}", pl.id, at.x, at.y, at.z, at.heading or 0)
end)

if enabled then
  local function ask_fence()
    if F.enabled ~= true then return end
    local ok, r = pcall(msix.resources.call, "online.robberies", "goods_open")
    fence_open = ok and r == true
  end
  ask_fence()
  msix.timer.every(30000, ask_fence)
  -- Players already here when the resource (re)starts.
  local ok, here = pcall(msix.session.list)
  for _, s in ipairs(ok and tab(here) or {}) do
    if type(s) == "table" and s.session and s.character_id then player(s.session, s.character_id); pcall(settle, s.character_id) end
  end
  msix.timer.every(tick_ms, tick)
  -- A payment the ledger refused is asked again with the same key.
  msix.timer.every(30000, function() for _, p in pairs(players) do pcall(settle, p.character_id) end end)
  if C.enabled == true and not open("yard") then msix.log.warn("online.underworld: this server has no msix.npcs.street_car: cars are not bought") end
end
