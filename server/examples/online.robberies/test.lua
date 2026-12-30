-- Tests of online.robberies: sixm-server --test-resource server/examples/online.robberies
--
-- A store at (0, 0) (radius 12, NPC site "store_test", game robbery site 0xABCD1234) and a bank at (1000, 0). Poses come
-- from W.poses and move in small steps (the resource throws out anyone who moves faster than a car). The game's reports
-- arrive as the server's events: sixm.wanted.changed (its own crime) and sixm.wallet.rise (cash it picked up).

local STORE = {id = "store_test", name = "Test Store", kind = "store", site = "store_test", robbery_site = "0xABCD1234",
               x = 0.0, y = 0.0, z = 0.0, radius_m = 12}
local BANK = {id = "bank_test", name = "Test Bank", kind = "bank", x = 1000.0, y = 0.0, z = 0.0, radius_m = 25}
-- 0.2.43 r4: a robbable interior of places_table.lua (247, dn11_cnv_1_f1a): the game names it while the player is inside.
local SHOP_INTERIOR = "926689dc"
local current = {}  -- the running test's W and configured places (setup)

local function setup(s, config, opts)
  opts = opts or {}
  local W = {poses = {}, inst = {}, cash = {}, keys = {}, rp = {}, activity = {}, wanted = {}, states = {}, accounts = {}, seats = {},
             claims = {}, claim_calls = 0, world = {}}
  -- Whose game reports robbery fixtures (msix.robbery_world.client): nobody's unless a test says so (the old way).
  s:stub("robbery_world.client", function(q) return W.world[q.session] == true end, "sixm.robbery_world")
  s:stub("world.player_pose", function(q) return W.poses[q.session] end, "world.read")
  s:stub("vehicles.seat_of", function(q) return W.seats[q.character_id] end, "vehicles.read")
  s:stub("vehicles.get", function() return nil end, "vehicles.read")
  s:stub("instances.of", function(q) return {instance = W.inst[q.character_id] or "world"} end, "instances.read")
  s:stub("session.get", function(q) return {display_name = "Name" .. q.session, account_id = W.accounts[q.session] or ("acct-" .. q.session)} end, "sessions.read")
  s:stub("economy.grant", function(q)
    if W.grant_fails then error("unavailable: economy down", 0) end
    if W.keys[q.request_key] then return {replayed = true} end
    W.keys[q.request_key] = q
    W.cash[q.character_id] = (W.cash[q.character_id] or 0) + q.amount
    return true
  end, "economy.admin")
  if not opts.no_sites then
    s:stub("npcs.list", function(q)
      if q.site ~= "store_test" then return {} end
      return {{entity = 11, behaviour = "stand"}, {entity = 13, behaviour = "guard"}, {entity = 14, behaviour = "wander:5"}}
    end, "sixm.npcs")
    s:stub("npcs.set_state", function(q) W.states[q.entity] = q.state; return true end, "sixm.npcs")
  end
  if not opts.no_claim then  -- the server's claim on a member's wallet rises (server/combat.cpp; in ms of the test clock)
    s:stub("combat.claim_cash", function(q)
      W.claim_calls = W.claim_calls + 1
      W.claims[q.session] = q.ms > 0 and q.ms or nil
      return true
    end, "sixm.cash.claim")
  end
  if not opts.no_wanted then
    s:stub("combat.raise_wanted", function(q) W.wanted[q.session] = q.level; return true end, "sixm.wanted")
  end
  s:dependency("gameplay.characters", {exports = {}})
  s:dependency("online.activities", {exports = {activity_of = function(id) return W.activity[id] end}})
  s:dependency("online.progression", {exports = {grant = function(id, amount, reason, source, key)
    if W.rp[key] then return {gained = 0, duplicate = true} end
    W.rp[key] = {id = id, amount = amount, source = source}
    return {gained = amount, awarded = amount}
  end}})
  if opts.before then opts.before(W) end  -- more stubs (they must come before the start)
  local c = {enabled = true, places = {STORE, BANK}, escape_radius_m = 150, no_wanted_escape_s = 10, wanted_grace_s = 5,
             escape_timeout_s = 120, active_timeout_s = 120, join_window_s = 20, reset_s = 30,
             escape_confirm_s = 0,
             -- The tests of max_take run without fixture reports (an older game): its ceiling up to max_take here; the
             -- shipped legacy_max_take is tested with kinds = {} below.
             kinds = {jewelry = {legacy_max_take = 100000}, bank = {legacy_max_take = 250000}}}
  for k, v in pairs(config or {}) do c[k] = v end
  s:config(c)
  s:start()
  current = {W = W, places = c.places or {}}
  return W
end
local function join(s, W, session, x, y, account)
  local id = "c-" .. session
  W.poses[session] = {x = x, y = y, z = 0.0}
  if account then W.accounts[session] = account end
  s:player({session = session, name = "Name" .. session, character_id = id})
  s:emit("session.character_activated", {session = session, character_id = id})
end
local function walk(s, W, list, x, y)
  local moving = true
  while moving do
    moving = false
    for _, sess in ipairs(list) do
      local p = W.poses[sess]
      local dx, dy = x - p.x, y - p.y
      local d = math.sqrt(dx * dx + dy * dy)
      if d > 0.01 then
        local k = math.min(1, 5 / d)
        W.poses[sess] = {x = p.x + dx * k, y = p.y + dy * k, z = 0.0}
        moving = true
      end
    end
    s:advance(250)
  end
end
local function sent(s, session, name)
  local out = {}
  for _, m in ipairs(s:messages({to = session, name = name})) do out[#out + 1] = m.data end
  return out
end
local function last(s, session, name) local a = sent(s, session, name); return a[#a] end
local function told(s, session, pattern)
  for _, m in ipairs(sent(s, session, "online.notify")) do if m.text:find(pattern) then return true end end
  return false
end
-- The player's own stars (sixm.wanted.changed). No proof of a robbery: bare_wanted.
local function bare_wanted(s, session, level, was, source, reason)
  s:emit("sixm.wanted.changed", {session = session, character_id = "c-" .. session, level = level, was = was or 0,
                                 source = source or "own", reason = reason or ""})
end
-- 0.2.43 r4 (main.lua "proof"): an own crime inside a configured test place (STORE, BANK) comes with the game module's
-- report that the player stands in a robbable interior there, as a real robbery's does; then the stars.
local function wanted(s, session, level, was, source, reason)
  local p = current.W and current.W.poses[session]
  if p and (source or "own") == "own" and level > (was or 0) then
    for _, place in ipairs(current.places) do
      if math.sqrt((p.x - place.x) ^ 2 + (p.y - place.y) ^ 2) <= (place.radius_m or 12) then
        local site = place.robbery_site and place.robbery_site:gsub("^0[xX]", "") or "ba4c0001"
        s:try_command("rob-site", {session, site, "0", SHOP_INTERIOR})
        break
      end
    end
  end
  bare_wanted(s, session, level, was, source, reason)
end
local function rise(s, session, amount, outcome)
  s:emit("sixm.wallet.rise", {session = session, character_id = "c-" .. session, rise = amount, outcome = outcome or "no-kill"})
end
local function robbery(s) return s:export("robberies")[1] end
-- A fixture the session's game was first to break or loot (sixm.robbery.fixture, server/robbery_world_service.hpp).
local fixture_serial = 0
local function fixture(s, session, kind, site, x, y, opts)
  opts = opts or {}
  fixture_serial = fixture_serial + 1
  s:emit("sixm.robbery.fixture", {session = session, character_id = "c-" .. session, site = site, site_hex = string.format("%08x", site),
                                  instance = "", kind = kind, model = opts.model or string.format("%016x", 0xA000 + fixture_serial),
                                  flags = opts.added or 2, added = opts.added or 2, first = opts.first ~= false, value = 0.0,
                                  x = x, y = y, z = 0.0})
end

test("off in config.toml (the online mode turns it on); /rob here is a staff debug tool", function(s)
  s:stub("world.player_pose", function() return {x = 12.34, y = -5.0, z = 7.0} end, "world.read")
  local roles = {a = "owner", b = "player"}
  s:stub("players.status", function(q) return {role = roles[q.session]} end, "sixm.players.status")
  s:dependency("gameplay.characters", {exports = {}})
  s:dependency("online.activities", {exports = {}})
  s:dependency("online.progression", {exports = {}})
  s:start()
  test.eq(test.config.enabled, false, "config.toml ships with enabled = false")
  s:player({session = "a", name = "A", character_id = "c-a"})
  s:player({session = "b", name = "B", character_id = "c-b"})
  local ok, err = s:try_command("rob", {"a"})
  test.ok(not ok and err:find("^off"), err)
  test.eq(s:command("rob", {"a", "here"}), "x = 12.3, y = -5.0, z = 7.0")
  ok, err = s:try_command("rob", {"b", "here"})
  test.ok(not ok and err:find("^forbidden"), "players: not for them")
  test.eq(s:command("rob-site", {"a", "abcd1234", "8"}), "off")
end)

test("no places shipped: nothing to set up; every kind is configured", function(s)
  test.eq(test.config.places, nil, "no [[places]] in config.toml (no placeholders)")
  local W = setup(s, {places = {}})
  join(s, W, "a", 0, 0)
  for _, k in ipairs({"store", "gas", "liquor", "jewelry", "bank", "atm"}) do test.ok(test.config.kinds[k], k) end
  test.eq(test.config.daily_cap, nil, "no daily limit")
  test.eq(test.config.kinds.jewelry.max_take, 100000)
  test.eq(test.config.kinds.bank.max_take, 250000)
  for _, k in pairs(test.config.kinds) do test.eq(k.take_scale, nil, "no multiplier") end
  test.eq(s:command("rob", {"a"}), "No robbery has been seen on this server yet: rob a store and the server learns it")
  wanted(s, "a", 2)
  test.eq(#s:export("robberies"), 0, "a crime away from any known site starts nothing")
end)

test("a site the game reports is learned where the server has the player, persisted, and robbable like a place", function(s)
  local W = setup(s, {places = {}})
  join(s, W, "a", 300, 400)
  join(s, W, "b", 305, 402)      -- inside the learned store: crew and stars
  join(s, W, "c", 300, 600)      -- outside
  local r = s:command("rob-site", {"a", "5eed0001", "8"})
  test.ok(r:find("^robbery "), r)
  local stored = s:store_get("site:5eed0001")
  test.ok(stored and stored.x == 300 and stored.y == 400 and stored.kind == "store", "stored where the server has a")
  test.eq(s:store_get("sites")[1], 0x5EED0001, "indexed")
  local rb = robbery(s)
  test.ok(rb.place == "site_5eed0001" and rb.kind == "store" and rb.crew == 2, "crew: a and b")
  test.eq(next(W.wanted), nil, "no stars of the server's own (the game's own)")
  -- Its cap: the store kind's max_take.
  rise(s, "a", 5000)
  test.eq(robbery(s).take, 1500, "capped at the store's max_take")
end)

-- 0.2.43 review: the game reports no kind (its site hash and the player's flags only), so a learned site is default_kind
-- unless site_kinds names its hash. A jewellery store or a bank mapped there is paid as one (not capped at a store's $1,500).
test("site_kinds gives a learned site its kind: a jewellery store and a bank are paid as such", function(s)
  local W = setup(s, {places = {}, site_kinds = {["5eed00a1"] = "jewelry", ["5EED00B2"] = "bank"}})
  join(s, W, "a", 300, 400)
  test.ok(s:command("rob-site", {"a", "5eed00a1", "8"}):find("^robbery "))
  local rb = robbery(s)
  test.ok(rb.place == "site_5eed00a1" and rb.kind == "jewelry", "learned as a jewellery store")
  test.eq(s:store_get("site:5eed00a1").kind, "jewelry", "stored with its kind")
  test.eq(W.wanted.a, nil, "the game's own stars, none of the server's")
  rise(s, "a", 150000)
  test.eq(robbery(s).take, 100000, "capped at the jewellery store's max_take, not a store's")
  join(s, W, "b", 3000, 400)
  s:advance(61000)
  s:command("rob-site", {"b", "5eed00b2", "0"})
  test.eq(s:store_get("site:5eed00b2").kind, "bank", "a bank by its hash (any case)")
  join(s, W, "c", 6000, 400)
  s:advance(61000)
  s:command("rob-site", {"c", "5eed00c3", "0"})
  test.eq(s:store_get("site:5eed00c3").kind, "store", "a hash site_kinds does not name: default_kind")
end)

-- 0.2.43 robbery earnings: the game names the interior the player stands in (rob-site's fourth word, the low 32 bits of
-- murmur64 of the MLO name); places_table.lua, from the game's own data, gives its kind. Peacock (dn05b_jwl_1_gfa,
-- 0xC344D3AA) at (-305.26, 171.12); Fleeca Bank (ds09_bnk_1_gf, 0x09D182E1) at (-941.9, -1102.5); Xero Gas Station
-- (ds01_gas_1_gf, 0xB52BEDA5) at (-1108.0, -886.6); Donovan Banks & Co. (jewellery) 52 m from a Fleeca Bank (ds22).
test("kinds: the interior the game reports gives a learned place its kind and name; caps and stars follow", function(s)
  local W = setup(s, {places = {}, learn_gap_s = 0})
  join(s, W, "a", -300, 175)
  test.ok(s:command("rob-site", {"a", "5eed1001", "8", "c344d3aa"}):find("^robbery "))
  local rb = robbery(s)
  test.ok(rb.kind == "jewelry", "Peacock is a jewellery store: " .. rb.kind)
  test.eq(W.wanted.a, nil, "the game's own stars")
  test.eq(s:store_get("site:5eed1001").name, "Peacock")
  test.eq(s:store_get("site:5eed1001").kind_by, "interior")
  rise(s, "a", 120000)
  test.eq(robbery(s).take, 100000, "the jewellery ceiling, not a store's $1,500")
  join(s, W, "b", -945, -1100)
  test.ok(s:command("rob-site", {"b", "5eed1002", "8", "09D182E1"}):find("^robbery "))
  test.eq(s:store_get("site:5eed1002").kind, "bank")
  test.eq(robbery(s) and #s:export("robberies"), 2, "the bank's robbery too")
  join(s, W, "c", -1105, -890)
  s:command("rob-site", {"c", "5eed1003", "0", "b52beda5"})
  test.eq(s:store_get("site:5eed1003").kind, "gas")
  -- An interior the table does not know (a deli): default_kind, nothing guessed from the position.
  join(s, W, "d", -310, 145)
  s:command("rob-site", {"d", "5eed1004", "0", "12345678"})
  test.eq(s:store_get("site:5eed1004").kind, "store", "an unknown interior: default_kind")
  local ok, err = s:try_command("rob-site", {"d", "5eed1004", "0", "zz"})
  test.ok(not ok and err:find("invalid"), err)
end)

test("kinds: a reported interior far from where the game's data puts it gives nothing (a modified game)", function(s)
  local W = setup(s, {places = {}})
  join(s, W, "a", 300, 400)
  s:command("rob-site", {"a", "5eed1101", "0", "09d182e1"})  -- "the Fleeca Bank", 1,700 m away
  test.eq(s:store_get("site:5eed1101").kind, "store")
  test.eq(s:store_get("site:5eed1101").kind_by, "default")
end)

test("kinds: without an interior, the position when unambiguous; next to a bank, default_kind", function(s)
  local W = setup(s, {places = {}, learn_gap_s = 0})
  join(s, W, "a", -1106, -884)
  s:command("rob-site", {"a", "5eed1201", "0"})       -- an older game module: three words
  test.eq(s:store_get("site:5eed1201").kind, "gas", "only the Xero Gas Station around")
  test.eq(s:store_get("site:5eed1201").kind_by, "position")
  join(s, W, "b", -1215, -1712)
  s:command("rob-site", {"b", "5eed1202", "0", "0"})  -- outside any interior
  test.eq(s:store_get("site:5eed1202").kind, "store", "Donovan Banks & Co. with a Fleeca Bank 52 m away: not sure, default_kind")
end)

test("kinds: a place learned without its kind takes it from a later report naming the interior (not while robbed)", function(s)
  s:store_set("sites", {0x5EED1301})
  s:store_set("site:5eed1301", {x = -330.0, y = 200.0, z = 4.5, kind = "store", reports = 20})  -- learned before kinds
  local W = setup(s, {places = {}})
  join(s, W, "a", -332, 203)      -- 38 m from where the data puts Peacock: too far to guess it from the position
  test.ok(s:command("rob-site", {"a", "5eed1301", "8"}):find("^robbery "), "robbed as a store")
  test.eq(robbery(s).kind, "store")
  s:advance(300)
  s:command("rob-site", {"a", "5eed1301", "8", "c344d3aa"})
  test.eq(s:store_get("site:5eed1301").kind, "store", "not while it is being robbed")
  s:command("rob", {"a", "leave"})
  s:advance(300)
  s:command("rob-site", {"a", "5eed1301", "0", "c344d3aa"})
  test.eq(s:store_get("site:5eed1301").kind, "jewelry", "then the interior's kind")
  test.eq(s:store_get("site:5eed1301").name, "Peacock")
  s:advance(300)
  s:command("rob-site", {"a", "5eed1301", "0"})
  test.eq(s:store_get("site:5eed1301").kind, "jewelry", "weaker evidence never lowers it")
end)

test("kinds: site_kinds in config.toml wins over the interior", function(s)
  local W = setup(s, {places = {}, site_kinds = {["5eed1401"] = "liquor"}})
  join(s, W, "a", -300, 175)
  s:command("rob-site", {"a", "5eed1401", "0", "c344d3aa"})
  test.eq(s:store_get("site:5eed1401").kind, "liquor")
end)

test("learned sites come back after a restart; a configured place with that hash wins", function(s)
  s:store_set("sites", {0x5EED0002, 0xABCD1234})
  s:store_set("site:5eed0002", {x = 2000.0, y = 0.0, z = 0.0, kind = "bank", reports = 20})
  s:store_set("site:abcd1234", {x = 9000.0, y = 0.0, z = 0.0, kind = "store", reports = 3})
  local W = setup(s)            -- STORE names 0xABCD1234 at (0, 0)
  join(s, W, "a", 2005, 3)
  s:command("rob-site", {"a", "5eed0002", "0", SHOP_INTERIOR})  -- inside it (0.2.43 r4: proof of a robbery)
  wanted(s, "a", 2)
  test.eq(robbery(s).place, "site_5eed0002", "the learned bank, from the store")
  test.eq(robbery(s).kind, "bank")
  join(s, W, "b", 9000, 0)
  test.eq(s:command("rob-site", {"b", "abcd1234", "8"}), "not near store_test", "the configured place wins over the stored one")
end)

test("learning is validated: the server's pose, sane positions, not inside a place, rate limits, homes", function(s)
  local W = setup(s, {places = {STORE}, learn_gap_s = 60, learn_per_hour = 3})
  join(s, W, "a", 3, 3)          -- inside the configured store: that place is the robbery, nothing learned
  test.ok(s:command("rob-site", {"a", "77770001", "8"}):find("^robbery "))
  test.eq(s:store_get("site:77770001"), nil, "not learned inside a known place")
  join(s, W, "z", 0, 0)
  W.poses.z = {x = 0 / 0, y = 0, z = 0}
  test.eq(s:command("rob-site", {"z", "77770002", "8"}), "no position", "no sane position")
  W.poses.z = {x = 99999, y = 0, z = 0}
  s:advance(300)
  test.eq(s:command("rob-site", {"z", "77770002", "8"}), "no position", "absurd coordinates")
  W.poses.z = {x = 0, y = 0, z = 0}
  s:advance(300)
  test.eq(s:command("rob-site", {"z", "77770002", "0"}), "seen")
  test.eq(s:store_get("site:77770002"), nil, "never learned at the origin (a pose not filled in)")
  join(s, W, "h", 4000, 0)
  W.inst["c-h"] = "home:h"
  test.eq(s:command("rob-site", {"h", "77770003", "8"}), "seen", "never inside a home")
  test.eq(s:store_get("site:77770003"), nil)
  join(s, W, "p", 5000, 0)
  test.ok(s:command("rob-site", {"p", "77770004", "0"}) == "seen" and s:store_get("site:77770004"), "learned (not robbing)")
  W.poses.p = {x = 5500, y = 0, z = 0}
  s:advance(300)
  test.eq(s:command("rob-site", {"p", "77770005", "0"}), "seen")
  test.eq(s:store_get("site:77770005"), nil, "one new site per player per learn_gap_s")
  s:advance(61000)
  test.ok(s:store_get("site:77770004") and s:command("rob-site", {"p", "77770005", "0"}) == "seen" and s:store_get("site:77770005"),
          "after the gap: learned")
  join(s, W, "q", 7000, 0)
  test.eq(s:command("rob-site", {"q", "77770006", "0"}), "seen")
  join(s, W, "r", 8000, 0)
  test.eq(s:command("rob-site", {"r", "77770007", "0"}), "seen")
  test.ok(s:store_get("site:77770006") ~= nil and s:store_get("site:77770007") == nil, "at most learn_per_hour new sites an hour")
  -- A learned site's report from far away is refused (the server's pose decides).
  W.poses.q = {x = 7000, y = 500, z = 0}
  s:advance(300)
  test.eq(s:command("rob-site", {"q", "77770006", "8"}), "not near site_77770006")
end)

test("a learned site's centre settles on the average of its reports", function(s)
  local W = setup(s, {places = {}})
  join(s, W, "a", 100, 0)
  s:command("rob-site", {"a", "5eed0003", "0"})
  for i = 1, 4 do
    W.poses.a = {x = 100 + (i % 2 == 0 and 2 or -2), y = 4, z = 0}
    s:advance(300)
    s:command("rob-site", {"a", "5eed0003", "0"})
  end
  local stored = s:store_get("site:5eed0003")
  test.ok(stored.reports == 5 and math.abs(stored.x - 100) < 0.5 and math.abs(stored.y - 3.2) < 0.01, "5 reports: the average")
end)

-- Shared world v1 (kinds.lua): banks and jewellery stores told from stores without setup.
local function joaat(name)
  local h = 0
  for i = 1, #name do
    h = (h + name:byte(i)) & 0xFFFFFFFF
    h = (h + (h << 10)) & 0xFFFFFFFF
    h = h ~ (h >> 6)
  end
  h = (h + (h << 3)) & 0xFFFFFFFF
  h = h ~ (h >> 11)
  return (h + (h << 15)) & 0xFFFFFFFF
end

test("0.2.43 merge: a payout never makes a kind, however many accounts report it (two colluding players, a corner store)", function(s)
  local W = setup(s, {places = {}, infer_confirmations = 1})
  for i, who in ipairs({"a", "b", "c"}) do
    join(s, W, who, 300, 400, "acct-" .. i)
    s:command("rob-site", {who, "5eed0010", "8"})
    rise(s, who, 30000)
    s:command("rob", {who, "leave"})
    s:advance(4000 * 1000)  -- past every cooldown
  end
  test.eq(s:store_get("site:5eed0010").kind, "store", "three accounts' $30,000 takes: still a store (log line only)")
end)

test("0.2.43 merge: a bank script's hash names no kind (a modified game can report any hash); site_kinds wins", function(s)
  local fleeca = joaat("bankfleeca1")
  local W = setup(s, {places = {}, site_kinds = {["5eed0020"] = "bank"}})
  join(s, W, "d", 3300, 400)
  test.eq(s:command("rob-site", {"d", string.format("%08x", fleeca), "0"}), "seen")
  test.eq(s:store_get(string.format("site:%08x", fleeca)).kind, "store", "a bank branch script's hash: default_kind")
  join(s, W, "e", 4300, 400)
  s:command("rob-site", {"e", "5eed0020", "0"})
  test.eq(s:store_get("site:5eed0020").kind, "bank", "site_kinds")
end)

test("0.2.43 merge: a bank's interior named next door is refused when another kind's interior is nearer the player", function(s)
  local W = setup(s, {places = {}})
  -- Quick Picks Mini Mart (dn25_cnv_1_gf, -798.33, -277.84) and ShoreFront (dn25_bnk_1_gf 0B2DF39D, -761.94, -228.81) are 61 m
  -- apart in the data. A modified game in the mart, 50 m from the bank's data position, names the bank's interior.
  join(s, W, "a", -792, -269)
  s:command("rob-site", {"a", "5eed0030", "0", "0b2df39d"})
  test.eq(s:store_get("site:5eed0030").kind, "store", "the store's interior is nearer: not a bank")
  join(s, W, "b", -760, -230)
  s:command("rob-site", {"b", "5eed0031", "0", "0b2df39d"})
  local stored = s:store_get("site:5eed0031")
  test.ok(stored.kind == "bank" and stored.kind_by == "interior", "at the bank itself: a bank, by its interior")
end)

test("shared world v1: the clerk the robber's game adopted puts its hands up, and goes back when the robbery ends", function(s)
  local removed = {}
  local W = setup(s, {places = {}}, {no_sites = true, before = function(W)
    s:stub("npcs.list", function(q)
      if q.site ~= "robbery:5eed0030" or removed[31] then return {} end
      return {{entity = 31, behaviour = "stand"}}
    end, "sixm.npcs")
    s:stub("npcs.set_state", function(q) W.states[q.entity] = q.state; return true end, "sixm.npcs")
    s:stub("npcs.remove", function(q) removed[q.entity] = true; return true end, "sixm.npcs")
  end})
  join(s, W, "a", 300, 400)
  test.ok(s:command("rob-site", {"a", "5eed0030", "8"}):find("^robbery "))
  test.eq(W.states[31], "hands_up", "the adopted clerk's hands up for everyone")
  s:command("rob", {"a", "leave"})
  test.ok(removed[31], "the clerk is let go when the robbery ends")
end)

test("an own crime inside a store starts it: crew inside, stars for everyone inside, the clerks react, nearby told", function(s)
  local W = setup(s)
  join(s, W, "a", 0, 1)
  join(s, W, "b", 3, -2)
  join(s, W, "by", -4, 0)        -- inside, but lying low after a robbery: stars, no crew
  s:store_set("cd:acct-by", os.time() + 300)
  join(s, W, "other", 2, 2)      -- inside, another session
  W.inst["c-other"] = "invite:x"
  join(s, W, "near", 0, 60)      -- outside, within the notify radius
  join(s, W, "far", 0, 400)
  wanted(s, "a", 2)
  local r = robbery(s)
  test.ok(r and r.place == "store_test" and r.kind == "store" and r.crew == 2, "a and b")
  test.eq(next(W.wanted), nil, "no stars of the server's own: the robber's game and its witnesses give them")
  test.ok(told(s, "by", "sit this robbery out") and told(s, "by", "under way around you"))
  test.eq(W.states[11], "hands_up")
  test.eq(W.states[13], "cower")
  test.eq(last(s, "near", "online.robbery.state").phase, "active", "a nearby player's game hears of it")
  test.eq(last(s, "near", "online.robbery.state").site, 0xABCD1234)
  test.eq(last(s, "a", "online.robbery.config").enabled, true, "the game module is told robberies are on")
  test.ok(told(s, "near", "Robbery"))
  test.eq(last(s, "far", "online.robbery.state"), nil)
  test.eq(last(s, "other", "online.robbery.state"), nil, "another session sees nothing")
end)

test("the take: wallet rises of crew members inside, capped at the kind's max_take; the split and the pay", function(s)
  local W = setup(s)
  join(s, W, "a", 0, 0)
  join(s, W, "b", 2, 0)
  join(s, W, "x", 300, 0)
  wanted(s, "a", 2)
  rise(s, "a", 875)
  rise(s, "x", 5000)            -- not in the crew
  rise(s, "b", 900)             -- 1775 > 1500: capped
  test.eq(robbery(s).take, 1500)
  test.ok(told(s, "b", "%+%$875"))
  walk(s, W, {"a", "b"}, 0, 200)
  test.eq(robbery(s).phase, "escape")
  test.eq(last(s, "a", "online.robbery.state").share, 750)
  rise(s, "a", 500)             -- after the take closed: nothing
  test.eq(robbery(s).take, 1500)
  wanted(s, "a", 2, 0, "shared"); wanted(s, "b", 2, 0, "shared")
  s:advance(1000)
  test.eq(W.cash["c-a"], nil, "not while wanted")
  wanted(s, "a", 0, 2, "cleared", "escaped")
  s:advance(250)
  test.eq(W.cash["c-a"], 75000)
  test.eq(last(s, "a", "online.robbery.ended").result, "escaped")
  wanted(s, "b", 0, 2, "cleared", "escaped")
  s:advance(250)
  test.eq(W.cash["c-b"], 75000)
  local keys = {}
  for k in pairs(W.keys) do keys[#keys + 1] = k end
  table.sort(keys)
  test.ok(#keys == 2 and keys[1]:find("^robbery:.+:c%-a$"), keys[1])
  test.eq(W.rp[keys[1]].amount, 150, "the store's RP")
  test.eq(W.rp[keys[1]].source, "online.robberies")
  test.eq(#s:export("robberies"), 0)
  s:advance(30000)
  test.eq(W.states[11], "normal", "the clerks go back to normal")
end)

-- 0.2.43 review (earnings game-native, never cut a legitimate haul, never invented by a client): every grab
-- reported counts as it comes; the cap is one for the whole crew; scaled per kind when its game loot is small.
test("many quick pickups add up one by one; the cap is applied once across the crew; the split", function(s)
  local W = setup(s, {places = {{id = "jewel", name = "Jewels", kind = "jewelry", x = 0.0, y = 0.0, z = 0.0, radius_m = 12}}})
  join(s, W, "a", 0, 0)
  join(s, W, "b", 2, 0)
  wanted(s, "a", 2)
  for i = 1, 40 do rise(s, "a", 1250); rise(s, "b", 1000) end  -- 80 grabs, as fast as they come
  test.eq(robbery(s).take, 90000, "every grab counted: 40 x $1,250 + 40 x $1,000")
  for i = 1, 10 do rise(s, "b", 2500) end
  test.eq(robbery(s).take, 100000, "the jewellery cap ($100,000) once for the crew, not per member")
  walk(s, W, {"a", "b"}, 0, 200)
  wanted(s, "a", 0, 2, "cleared", "escaped"); wanted(s, "b", 0, 2, "cleared", "escaped")
  s:advance(11000)
  test.eq(W.cash["c-a"], 5000000, "half the take each ($50,000), whoever grabbed it")
  test.eq(W.cash["c-b"], 5000000)
end)

-- 2026-12-18: game-native. The take is exactly what the game's pickups gave; no server multiplier.
test("the game's own amounts, never scaled; death and arrest lose the take; the escape pays the one who got away", function(s)
  local W = setup(s, {places = {{id = "vault", name = "Vault", kind = "bank", x = 0.0, y = 0.0, z = 0.0, radius_m = 25}},
                      kinds = {bank = {max_take = 250000, wanted_level = 4, cooldown_s = 3600, rp = 1500, take_scale = 20, legacy_max_take = 250000}}})
  join(s, W, "a", 0, 0)
  join(s, W, "b", 2, 0)
  join(s, W, "c", 4, 0)
  wanted(s, "a", 2)
  rise(s, "a", 500)
  test.eq(robbery(s).take, 500, "a $500 stack is $500 (a take_scale in the config is ignored)")
  test.ok(told(s, "b", "%+%$500~"), "the bag notice shows the game's amount")
  for i = 1, 30 do rise(s, "c", 7500) end
  test.eq(robbery(s).take, 225500, "30 stacks of $7,500 more")
  s:emit("gameplay.player.died", {character_id = "c-a", session = "a"})
  wanted(s, "b", 4, 0, "shared")
  wanted(s, "b", 0, 4, "cleared", "arrested")  -- the server's police: the stars end "arrested" (sixm.police.arrested follows)
  test.eq(last(s, "b", "online.robbery.ended").reason, "arrested", "arrested on the stars' reason alone")
  s:emit("sixm.police.arrested", {session = "b"})
  walk(s, W, {"c"}, 0, 300)
  wanted(s, "c", 0, 2, "cleared", "escaped")
  s:advance(11000)
  test.eq(W.cash["c-a"], nil, "died: no cut")
  test.eq(W.cash["c-b"], nil, "arrested: no cut")
  test.eq(W.cash["c-c"], 22550000, "the one who got away gets the whole take, the game's own $225,500")
end)

test("the server routes a member's wallet rises to the take while inside (claim), and lets go after", function(s)
  local W = setup(s)
  join(s, W, "a", 0, 0)
  join(s, W, "b", 5, 0)
  wanted(s, "a", 2)
  test.ok(W.claims.a and W.claims.b, "both claimed from the start")
  s:advance(250)
  test.ok(W.claims.a and W.claims.a <= 5000 and W.claims.a >= 3000, "a few seconds, renewed every tick: " .. tostring(W.claims.a))
  rise(s, "a", 875)
  walk(s, W, {"b"}, 0, 200)
  test.ok(W.claims.b ~= nil, "b's claim simply runs out outside (not renewed)")
  s:command("rob", {"a", "leave"})
  test.eq(W.claims.a, nil, "released when a member is out")
  test.eq(#s:export("robberies"), 1)
  s:advance(30000)
  test.eq(#s:export("robberies"), 0)
  test.eq(W.claims.b, nil, "released when the member is paid or the robbery ends")
end)

test("no grab lost to timing: just after leaving, just before the start, the escape's share follows", function(s)
  local W = setup(s, {places = {{id = "jewel", name = "Jewels", kind = "jewelry", x = 0.0, y = 0.0, z = 0.0, radius_m = 12}}, rise_grace_s = 3, pre_start_s = 10})
  join(s, W, "a", 0, 0)
  join(s, W, "b", 2, 0)
  join(s, W, "z", 900, 0)
  rise(s, "a", 1200)             -- the first case, before the server hears the robbery started
  rise(s, "z", 5000)             -- far away: never this robbery's
  s:advance(2000)
  wanted(s, "a", 2)
  test.eq(robbery(s).take, 1200, "a grab inside just before the start counts")
  rise(s, "b", 800)
  walk(s, W, {"a", "b"}, 0, 20) -- out of the door at a run
  s:advance(1000)
  test.eq(robbery(s).phase, "escape")
  test.eq(last(s, "a", "online.robbery.state").share, 1000)
  rise(s, "a", 2000)             -- the last grab, reported after a left (within rise_grace_s)
  test.eq(robbery(s).take, 4000, "counted")
  s:advance(1000)
  test.eq(last(s, "b", "online.robbery.state").share, 2000, "every share follows")
  s:advance(3000)
  rise(s, "a", 700)              -- long after leaving: not the robbery's
  test.eq(robbery(s).take, 4000)
  rise(s, "b", 300, "claimed")   -- but one the server still routed here (b's claim had not run out): never lost
  test.eq(robbery(s).take, 4300)
  walk(s, W, {"a", "b"}, 0, 200)
  s:advance(11000)
  test.eq(W.cash["c-a"], 215000)
  test.eq(W.cash["c-b"], 215000)
end)

test("a robbery with nothing taken yet waits for a grab still on its way before it ends empty", function(s)
  local W = setup(s, {rise_grace_s = 3})
  join(s, W, "a", 0, 0)
  wanted(s, "a", 2)
  walk(s, W, {"a"}, 0, 20)
  test.eq(robbery(s).phase, "active", "not over at once")
  rise(s, "a", 450)
  s:advance(500)
  test.eq(robbery(s).phase, "escape", "the till counted")
  test.eq(robbery(s).take, 450)
end)

test("the cut waits escape_confirm_s with the stars lost (the game's own bust clears them, then respawns the player)", function(s)
  local W = setup(s, {escape_confirm_s = 10})
  join(s, W, "a", 0, 0)
  wanted(s, "a", 2)
  rise(s, "a", 875)
  wanted(s, "a", 2, 0, "shared")
  walk(s, W, {"a"}, 0, 200)
  wanted(s, "a", 0, 2, "cleared", "escaped")
  s:advance(5000)
  test.eq(W.cash["c-a"], nil, "not yet")
  wanted(s, "a", 1, 0, "shared")  -- seen again
  s:advance(6000)
  wanted(s, "a", 0, 1, "cleared", "escaped")
  s:advance(5000)
  test.eq(W.cash["c-a"], nil, "the wait starts again")
  -- 0.2.43 r3 (no anti-cheat that can ever hurt a legit player): a jump of the position (a Wi-Fi blip while
  -- driving, or a teleport) takes nothing; a respawn (the bust's, or after a death) does.
  W.poses.a = {x = 0.0, y = 2000.0, z = 0.0}
  s:advance(250)
  test.eq(last(s, "a", "online.robbery.ended"), nil, "a jump alone forfeits nothing")
  s:emit("sixm.player.teleported", {session = "a", character_id = "c-a", why = "moved"})
  test.eq(last(s, "a", "online.robbery.ended"), nil, "nor the server's teleport guess")
  s:emit("gameplay.player.respawned", {session = "a", character_id = "c-a"})
  test.eq(last(s, "a", "online.robbery.ended").reason, "respawned", "a respawn forfeits")
  test.eq(W.cash["c-a"], nil)
  -- A real escape: paid once the stars stayed lost.
  local W2 = W
  join(s, W2, "b", 1000, 0)
  wanted(s, "b", 2)
  rise(s, "b", 900)
  wanted(s, "b", 4, 0, "shared")
  walk(s, W2, {"b"}, 1000, 200)
  wanted(s, "b", 0, 4, "cleared", "escaped")
  s:advance(9000)
  test.eq(W2.cash["c-b"], nil)
  W2.poses.b = {x = 1000.0, y = 900.0, z = 0.0}  -- a Wi-Fi blip while driving away: 700 m at once
  s:advance(1250)
  test.eq(W2.cash["c-b"], 90000, "paid after 10 s clear, the blip changes nothing")
end)

test("a rise outside the place does not count; nothing taken ends it quietly", function(s)
  local W = setup(s)
  join(s, W, "a", 0, 0)
  wanted(s, "a", 2)
  walk(s, W, {"a"}, 0, 30)
  s:advance(3000)               -- rise_grace_s: a grab reported this late is no longer the robbery's
  rise(s, "a", 500)
  test.eq(#s:export("robberies"), 0)
  test.eq(last(s, "a", "online.robbery.ended").result, "empty")
  test.eq(next(W.cash), nil)
end)

test("walking in within the join window: crew and stars; after it, nothing", function(s)
  local W = setup(s)
  join(s, W, "a", 0, 0)
  join(s, W, "late", 0, 40)
  join(s, W, "later", 0, -40)
  wanted(s, "a", 2)
  walk(s, W, {"late"}, 0, 5)
  test.eq(robbery(s).crew, 2)
  test.eq(W.wanted.late, nil, "no server stars")
  test.ok(told(s, "a", "Namelate.+joined"))
  s:advance(20000)
  walk(s, W, {"later"}, 0, -5)
  test.eq(robbery(s).crew, 2)
  test.eq(W.wanted.later, nil)
end)

test("the game's robbery-site report starts it; unknown sites are learned; the server's pose decides", function(s)
  local W = setup(s)
  join(s, W, "a", 0, 0)
  test.eq(s:command("rob-site", {"a", "abcd1234", "2"}), "seen", "no robbing bit")
  test.eq(#s:export("robberies"), 0)
  s:advance(300)
  test.ok(s:command("rob-site", {"a", "0xABCD1234", "8"}):find("^robbery "), "bit 3: robbing")
  test.eq(robbery(s).place, "store_test")
  -- Elsewhere: a site no place names is learned there (0.2.43) and its robbery starts.
  join(s, W, "z", 5000, 5000)
  test.ok(s:command("rob-site", {"z", "1111", "8"}):find("^robbery "))
  test.eq(s:store_get("site:00001111").x, 5000)
  -- A place matched by position takes the site hash the game reported (for the alarm on nearby games).
  join(s, W, "w", 1000, 0)
  test.ok(s:command("rob-site", {"w", "2222", "8"}):find("^robbery "))
  test.eq(last(s, "w", "online.robbery.state").site, 0x2222)
  -- A report of the store's site from far away is refused.
  join(s, W, "y", 0, 300)
  test.eq(s:command("rob-site", {"y", "abcd1234", "8"}), "not near store_test")
  local ok, err = s:try_command("rob-site", {"y", "zz", "8"})
  test.ok(not ok and err:find("invalid"), err)
end)

test("not started by shared stars, a lower level, a home, or a place on cooldown", function(s)
  local W = setup(s)
  join(s, W, "a", 0, 0)
  wanted(s, "a", 2, 0, "shared")
  wanted(s, "a", 1, 2, "own")
  W.inst["c-a"] = "home:a"
  wanted(s, "a", 2)
  test.eq(#s:export("robberies"), 0)
  W.inst["c-a"] = "world"
  wanted(s, "a", 2)
  test.eq(#s:export("robberies"), 1)
  s:command("rob", {"a", "leave"})
  test.eq(#s:export("robberies"), 0)
  join(s, W, "b", 1, 1)
  wanted(s, "b", 2)
  test.eq(#s:export("robberies"), 0, "the store cools down (600 s, owner 2026-12-18) after any robbery")
  test.ok(s:command("rob", {"b"}):find("Test Store %(cooldown 10 min%)"))
  s:advance(600 * 1000)
  wanted(s, "b", 3, 2)
  test.eq(#s:export("robberies"), 1)
end)

test("a bank: its own stars, take cap and the account cooldown keeps a robber out of the next crew", function(s)
  local W = setup(s, {player_cooldown_s = 600})
  join(s, W, "a", 1000, 0)
  join(s, W, "b", 1010, 0)
  wanted(s, "a", 1)
  test.eq(W.wanted.b, nil, "a bank: the game's own stars, none of the server's")
  rise(s, "a", 300000)
  test.eq(robbery(s).take, 250000, "the bank's cap ($250,000)")
  walk(s, W, {"a", "b"}, 1000, 200)
  s:advance(10500)
  test.eq(W.cash["c-a"], 12500000, "no stars ever showed for a (wanted_grace_s): the distance escape; half the take each")
  -- The store, while a and b lie low: c starts, a sits out.
  join(s, W, "c", 0, 0)
  W.poses.a = {x = 0.0, y = 2.0, z = 0.0}
  s:advance(1000)
  wanted(s, "c", 2)
  test.eq(robbery(s).crew, 1)
  test.ok(told(s, "a", "sit this robbery out"))
end)

test("failures: died, arrested, left the server, left the session, /rob leave; a jump is none (0.2.43 r3)", function(s)
  local W = setup(s)
  for i, n in ipairs({"a", "b", "c", "d", "e", "f"}) do join(s, W, n, i, 0) end
  wanted(s, "a", 2)
  test.eq(robbery(s).crew, 6)
  s:emit("gameplay.player.died", {character_id = "c-a", session = "a"})
  test.eq(last(s, "a", "online.robbery.ended").reason, "died")
  s:emit("sixm.police.arrested", {session = "b"})
  test.eq(last(s, "b", "online.robbery.ended").reason, "arrested")
  s:emit("session.character_deactivated", {session = "c", character_id = "c-c"})
  W.inst["c-d"] = "solo:d"
  W.poses.e = {x = 0.0, y = 900.0, z = 0.0}
  s:advance(250)
  test.eq(last(s, "d", "online.robbery.ended").reason, "left the session")
  test.eq(last(s, "e", "online.robbery.ended"), nil, "900 m at once (a Wi-Fi blip, a teleport): still in the crew")
  s:advance(2000)
  s:command("rob", {"f", "leave"})
  test.eq(last(s, "f", "online.robbery.ended").reason, "left the crew")
  s:command("rob", {"e", "leave"})
  test.eq(last(s, "e", "online.robbery.ended").reason, "left the crew")
  test.eq(#s:export("robberies"), 0)
end)

-- 2026-12-18: no daily limit. A configured daily_cap is ignored; each robbery is bounded by its own max_take and
-- each place by its cooldown.
test("no daily limit: robbery after robbery pays in full; a daily_cap in the config is ignored", function(s)
  local W = setup(s, {daily_cap = 1000, player_cooldown_s = 1})
  join(s, W, "a", 0, 0)
  s:store_set("earned:" .. os.date("!%Y%m%d") .. ":acct-a", 999999)
  wanted(s, "a", 2)
  rise(s, "a", 1500)
  walk(s, W, {"a"}, 0, 200)
  s:advance(10500)
  test.eq(W.cash["c-a"], 150000, "the whole $1,500")
  walk(s, W, {"a"}, 1000, 0)    -- on to the bank
  s:advance(2000)
  wanted(s, "a", 2, 0)
  rise(s, "a", 30000)
  walk(s, W, {"a"}, 1000, 200)
  s:advance(10500)
  test.eq(W.cash["c-a"], 150000 + 3000000, "and the bank's $30,000 the same day")
end)

test("a claimed robbery is never paid twice; a failed payment is paid later, once", function(s)
  local W = setup(s)
  join(s, W, "a", 0, 0)
  join(s, W, "b", 1000, 0)
  wanted(s, "a", 2)
  s:store_set("claim:" .. robbery(s).robbery_id .. ":acct-a", true)
  rise(s, "a", 100)
  walk(s, W, {"a"}, 0, 200)
  s:advance(10500)
  test.eq(W.cash["c-a"], nil)
  test.eq(last(s, "a", "online.robbery.ended").reason, "already paid")
  W.grant_fails = true
  wanted(s, "b", 2)
  rise(s, "b", 100)
  walk(s, W, {"b"}, 1000, 200)
  s:advance(10500)
  test.eq(last(s, "b", "online.robbery.ended").reason, "the payment failed")
  test.eq(W.cash["c-b"], nil)
  -- 12-24: that cut was lost for good. Now it comes as soon as the economy answers, once.
  test.ok(s:store_get("owed:c-b:" .. last(s, "b", "online.robbery.ended").robbery_id), "written down")
  W.grant_fails = false
  s:advance(30000)
  test.eq(W.cash["c-b"], 10000)
  test.eq(s:store_get("owed:c-b:" .. last(s, "b", "online.robbery.ended").robbery_id), nil)
end)

test("restart: an unpaid cut is paid once at the next login; a robbery it ended is told", function(s)
  local W = setup(s)
  s:store_set("owed:c-a:old-1", {character_id = "c-a", currency = "USD", kind = "cash", amount = 90000, reason = "robbery x",
                                 request_key = "robbery:old-1:c-a"})
  s:store_set("running:c-b", {boot = "old"})
  s:advance(20000)
  test.eq(W.cash["c-a"], nil, "nobody to tell yet")
  join(s, W, "a", 500, 0)
  join(s, W, "b", 500, 5)
  s:advance(6000)
  test.eq(W.cash["c-a"], 90000)
  test.ok(told(s, "a", "Your cut arrived"))
  test.ok(told(s, "b", "ended without a cut: the server restarted"))
  test.ok(not told(s, "a", "ended without a cut"))
  for _, key in ipairs({"owed:c-a:old-1", "running:c-b"}) do test.eq(s:store_get(key), nil, key) end
  join(s, W, "a", 500, 0)
  s:advance(30000)
  test.eq(W.cash["c-a"], 90000, "once")
end)

test("the note of a running robbery: there while it runs and when the connection is lost, gone once paid", function(s)
  local W = setup(s)
  join(s, W, "a", 0, 0)
  join(s, W, "b", 1000, 0)
  wanted(s, "a", 2)
  test.ok(s:store_get("running:c-a"))
  rise(s, "a", 100)
  walk(s, W, {"a"}, 0, 200)
  s:advance(10500)
  test.eq(W.cash["c-a"], 10000)
  test.eq(s:store_get("running:c-a"), nil)
  wanted(s, "b", 2)
  s:emit("session.closed", {session = "b", character_id = "c-b"})
  test.ok(s:store_get("running:c-b"))
  join(s, W, "b", 1000, 100)
  s:advance(6000)
  test.eq(s:store_get("running:c-b"), nil)
  test.ok(not told(s, "b", "the server restarted"), "the same server: only a lost connection")
end)

-- A jewellery robbery by one player: the cut is $1,000.
local function jewel_job(s, W, who)
  W.poses[who] = {x = 0, y = 0, z = 0}
  join(s, W, who, 0, 0)
  wanted(s, who, 2)
  rise(s, who, 1000)
  walk(s, W, {who}, 0, 200)
  wanted(s, who, 0, 2, "cleared", "escaped")
  s:advance(11000)
end
local GOODS_PLACES = {{id = "jewel", name = "Jewels", kind = "jewelry", x = 0.0, y = 0.0, z = 0.0, radius_m = 12},
                      {id = "far", name = "Far Store", kind = "store", x = 1000.0, y = 0.0, z = 0.0, radius_m = 12}}

test("a jewellery cut as goods: only for who chose it, only while somebody buys them, never also in cash", function(s)
  local W = setup(s, {places = GOODS_PLACES})
  join(s, W, "a", 0, 0)
  join(s, W, "b", 2, 0)
  test.eq(s:export("goods_open"), true)
  test.eq(s:export("goods", "c-a", true).on, true)
  wanted(s, "a", 2)
  rise(s, "a", 1000); rise(s, "b", 1000)
  walk(s, W, {"a", "b"}, 0, 200)
  wanted(s, "a", 0, 2, "cleared", "escaped"); wanted(s, "b", 0, 2, "cleared", "escaped")
  s:advance(11000)
  test.eq(W.cash["c-a"], nil, "goods instead of cash")
  test.eq(s:export("goods", "c-a").total, 1000)
  test.eq(W.cash["c-b"], 100000, "the other member's cash")
  test.eq(s:export("goods", "c-b").total, 0)
  local e = last(s, "a", "online.robbery.ended")
  test.ok(e.goods == 1000 and e.cash == 0, "and the player is told")
end)
test("a store is always cash; so is jewellery when nobody buys goods any more", function(s)
  local W = setup(s, {places = GOODS_PLACES})
  s:export("goods_open")
  s:export("goods", "c-d", true); s:export("goods", "c-a", true)
  join(s, W, "d", 1000, 0)
  wanted(s, "d", 2)
  rise(s, "d", 100)
  walk(s, W, {"d"}, 1000, 200)
  s:advance(11000)
  test.eq(W.cash["c-d"], 10000)
  s:advance(90000)
  jewel_job(s, W, "a")
  test.eq(W.cash["c-a"], 100000, "the pawn shops closed")
  test.eq(s:export("goods", "c-a").total, 0)
end)
test("goods turned off in the config: cash", function(s)
  local W = setup(s, {places = GOODS_PLACES, goods_kinds = {}})
  test.eq(s:export("goods_open"), false)
  s:export("goods", "c-a", true)
  jewel_job(s, W, "a")
  test.eq(W.cash["c-a"], 100000)
end)

test("escape timeout: no cut; without the shared sites nothing breaks", function(s)
  local W = setup(s, {escape_timeout_s = 20}, {no_sites = true})
  join(s, W, "a", 0, 0)
  wanted(s, "a", 2)
  rise(s, "a", 100)
  walk(s, W, {"a"}, 0, 20)
  wanted(s, "a", 2, 0, "shared")
  s:advance(21000)
  test.eq(last(s, "a", "online.robbery.ended").reason, "too slow")
  test.eq(W.cash["c-a"], nil)
end)

test("rate limit on /rob; one character per account in a crew", function(s)
  local W = setup(s)
  join(s, W, "x", 0, 0, "same")
  join(s, W, "y", 1, 0, "same")
  wanted(s, "x", 2)
  test.eq(robbery(s).crew, 1)
  s:command("rob", {"x", "status"})
  s:command("rob", {"x", "leave"})
  local ok, err = s:try_command("rob", {"x", "leave"})
  test.ok(not ok and err:find("too_fast"), err)
end)

test("shared robbery world state: the place is put back for everyone when its cooldown ends, not before (world.lua)", function(s)
  local resets, holds = {}, {}
  s:stub("robbery_world.reset", function(q) resets[#resets + 1] = q.site; return 1 end, "sixm.robbery_world")
  s:stub("robbery_world.hold", function(q) holds[#holds + 1] = q; return true end, "sixm.robbery_world")
  local W = setup(s, {kinds = {store = {cooldown_s = 900}}})
  join(s, W, "a", 0, 0)
  test.ok(s:command("rob-site", {"a", "abcd1234", "8"}):find("^robbery "))
  -- 0.2.43 final review: the server's own idle reset (30 min then) waits for the place's cooldown (a bank's is 40 min).
  test.ok(#holds == 1 and holds[1].site == 0xABCD1234 and holds[1].ms == (900 + 60) * 1000 and holds[1].instance == nil,
          "the place is held for its cooldown (and a minute), in every instance")
  s:command("rob", {"a", "leave"})
  test.eq(#s:export("robberies"), 0)
  s:advance(800 * 1000)
  test.eq(#resets, 0, "not while the store cools down")
  s:advance(101 * 1000)
  test.eq(#resets, 1, "put back once its cooldown ended")
  test.eq(resets[1], 0xABCD1234)
  -- The next robbery there (after the cooldown) is put back after its own cooldown.
  s:emit("session.closed", {session = "a"})
  W.poses.a = nil
  join(s, W, "b", 1, 1)
  test.ok(s:command("rob-site", {"b", "abcd1234", "8"}):find("^robbery "))
  s:command("rob", {"b", "leave"})
  s:advance(901 * 1000)
  test.eq(#resets, 2)
end)

-- 2026-12-18: earnings right with many players at once. A store at (0, 0), a bank at (1000, 0), a gas station at
-- (2000, 0); five or more sessions.
local GAS = {id = "gas_test", name = "Test Gas", kind = "gas", x = 2000.0, y = 0.0, z = 0.0, radius_m = 12}

test("many players: two crews and a solo robber at once; pickups count only for their own robbery; bystanders get nothing", function(s)
  local W = setup(s, {places = {STORE, BANK, GAS}})
  join(s, W, "a", 0, 0); join(s, W, "b", 3, 0)          -- crew 1: the store
  join(s, W, "c", 1000, 0); join(s, W, "d", 1005, 0)    -- crew 2: the bank
  join(s, W, "e", 2000, 0)                               -- solo: the gas station
  join(s, W, "f", 0, 60)                                 -- bystander near the store, never inside
  join(s, W, "g", 1003, 0); W.inst["c-g"] = "invite:g"   -- bystander inside the bank, another session
  wanted(s, "a", 2); wanted(s, "c", 2); wanted(s, "e", 2)
  test.eq(#s:export("robberies"), 3, "three robberies at once")
  local function of(place) for _, r in ipairs(s:export("robberies")) do if r.place == place then return r end end end
  test.ok(of("store_test").crew == 2 and of("bank_test").crew == 2 and of("gas_test").crew == 1, "the crews")
  rise(s, "a", 1000); rise(s, "b", 1000)                 -- store crew: $2,000 grabbed, the store's ceiling is $1,500
  rise(s, "c", 40000); rise(s, "d", 60000)
  rise(s, "e", 800)
  rise(s, "f", 5000); rise(s, "g", 9000)                 -- bystanders: nobody's take
  test.eq(of("store_test").take, 1500, "the store's ceiling once for its crew, not per player")
  test.eq(of("bank_test").take, 100000, "the bank's own crew only")
  test.eq(of("gas_test").take, 800)
  walk(s, W, {"a", "b", "c", "d", "e"}, 0, -300)
  s:advance(11000)
  test.eq(W.cash["c-a"], 75000); test.eq(W.cash["c-b"], 75000)
  test.eq(W.cash["c-c"], 5000000); test.eq(W.cash["c-d"], 5000000)
  test.eq(W.cash["c-e"], 80000)
  test.eq(W.cash["c-f"], nil, "bystander: nothing"); test.eq(W.cash["c-g"], nil, "bystander in another session: nothing")
  local n = 0
  for _ in pairs(W.keys) do n = n + 1 end
  test.eq(n, 5, "five payments, one each")
end)

test("many players in one store: a late joiner, a disconnect, an arrest, a bystander, the cooldown for everyone", function(s)
  local W = setup(s, {places = {STORE, BANK}})
  join(s, W, "a", 0, 0); join(s, W, "b", 2, 0)
  join(s, W, "c", 0, 40)                                 -- walks in within the join window
  join(s, W, "d", 0, -40)                                -- walks in after it: a bystander
  join(s, W, "e", -3, 0); s:store_set("cd:acct-e", os.time() + 300)  -- inside, lying low: stars, no cut
  wanted(s, "a", 2)
  test.eq(robbery(s).crew, 2)
  rise(s, "a", 300)
  walk(s, W, {"c"}, 0, 5)
  test.eq(robbery(s).crew, 3, "c joined mid-robbery")
  rise(s, "c", 400)
  rise(s, "e", 450)                                      -- not crew: not counted
  s:advance(20000)
  walk(s, W, {"d"}, 0, -5)
  rise(s, "d", 500)                                      -- after the join window: not crew, not counted
  test.eq(robbery(s).crew, 3)
  test.eq(robbery(s).take, 700)
  rise(s, "b", 200)
  s:emit("session.character_deactivated", {session = "b", character_id = "c-b"})  -- b disconnects with the bag
  test.eq(robbery(s).take, 900, "what b grabbed stays in the crew's take")
  walk(s, W, {"a", "c"}, 0, 200)
  test.eq(robbery(s).phase, "escape")
  wanted(s, "c", 2, 0, "shared")
  wanted(s, "c", 0, 2, "cleared", "arrested")            -- c is caught on the way
  s:emit("sixm.police.arrested", {session = "c", character_id = "c-c"})
  s:advance(11000)
  test.eq(W.cash["c-a"], 45000, "a: half the $900 (the split at the escape: a and c)")
  test.eq(W.cash["c-b"], nil, "b disconnected: no cut")
  test.eq(W.cash["c-c"], nil, "c arrested: no cut")
  test.eq(W.cash["c-d"], nil, "d bystander: nothing")
  test.eq(W.cash["c-e"], nil, "e lying low: nothing")
  test.eq(#s:export("robberies"), 0)
  -- Nothing paid twice: b comes back, a and c try again.
  W.poses.b = {x = 2.0, y = 0.0, z = 0.0}
  s:emit("session.character_activated", {session = "b", character_id = "c-b"})
  W.poses.a = {x = 1.0, y = 1.0, z = 0.0}; W.poses.c = {x = -1.0, y = 1.0, z = 0.0}
  s:advance(1000)
  wanted(s, "b", 3, 2); wanted(s, "d", 2); wanted(s, "a", 3, 2)
  test.eq(#s:export("robberies"), 0, "the store's cooldown holds for everyone")
  test.ok(s:command("rob", {"d"}):find("Test Store %(cooldown 10 min%)"), "and says so")
  test.eq(W.cash["c-a"], 45000, "a paid once")
end)

test("BuckMe: an ATM withdrawal inside never becomes take, before or after the rise reaches the server", function(s)
  local bank = {}
  s:stub("players.game_wallet", function(q) local id = type(q) == "table" and q.session or q; return bank[id] and {bank = bank[id]} or nil end, "sixm.players.wallet")
  local W = setup(s)
  bank.a = 50000
  join(s, W, "a", 0, 0)
  wanted(s, "a", 2)
  rise(s, "a", 875)                                       -- the till
  rise(s, "a", 500)                                       -- an ATM withdrawal: the rise first...
  test.eq(robbery(s).take, 1375)
  bank.a = 49500
  s:advance(250)                                         -- ...BuckMe's fall next
  test.eq(robbery(s).take, 875, "taken back out")
  bank.a = 49200
  s:advance(250)                                         -- BuckMe first...
  rise(s, "a", 300)                                      -- ...then the rise
  test.eq(robbery(s).take, 875, "not counted")
  rise(s, "a", 100)
  test.eq(robbery(s).take, 975, "a grab after it counts")
end)

test("an ATM, if the game names one: its own kind, ceiling and cooldown", function(s)
  local W = setup(s, {places = {}, site_kinds = {["5eed1501"] = "atm"}})
  join(s, W, "a", 300, 400)
  test.ok(s:command("rob-site", {"a", "5eed1501", "8"}):find("^robbery "))
  test.eq(robbery(s).kind, "atm")
  rise(s, "a", 5000)
  test.eq(robbery(s).take, 2000, "the ATM's own ceiling")
end)

test("stars: the game's own by default; an optional wanted_level per kind raises it for everyone inside", function(s)
  local W = setup(s, {kinds = {store = {max_take = 1500, cooldown_s = 600, rp = 150, wanted_level = 2}}})
  join(s, W, "a", 0, 0)
  join(s, W, "by", -4, 0)
  s:store_set("cd:acct-by", os.time() + 300)
  join(s, W, "x", 1000, 0)
  wanted(s, "a", 1)
  test.eq(W.wanted.a, 2, "the override")
  test.eq(W.wanted.by, 2, "a bystander inside too")
  test.ok(told(s, "by", "police want everyone inside"))
  wanted(s, "x", 1)
  test.eq(robbery(s) and W.wanted.x, nil, "the bank has no override: the game's own")
end)

test("cooldowns per place for everyone: store, gas, liquor 10 min, jewellery 30, bank 40", function(s)
  test.eq(test.config.kinds.store.cooldown_s, 600); test.eq(test.config.kinds.gas.cooldown_s, 600)
  test.eq(test.config.kinds.liquor.cooldown_s, 600); test.eq(test.config.kinds.jewelry.cooldown_s, 1800)
  test.eq(test.config.kinds.bank.cooldown_s, 2400)
  for _, k in pairs(test.config.kinds) do test.eq(k.wanted_level, nil, "no server stars by default") end
  local W = setup(s, {player_cooldown_s = 1})
  join(s, W, "a", 1000, 0)
  wanted(s, "a", 1)
  rise(s, "a", 100)
  walk(s, W, {"a"}, 1000, 200)
  s:advance(11000)
  test.eq(W.cash["c-a"], 10000)
  join(s, W, "b", 1003, 0)
  wanted(s, "b", 1)
  test.eq(#s:export("robberies"), 0, "another player: the bank is locked")
  test.ok(s:command("rob", {"b"}):find("Test Bank %(cooldown 40 min%)"))
  s:advance(2400 * 1000)
  wanted(s, "b", 2, 1)
  test.eq(#s:export("robberies"), 1, "open again after 40 min")
end)

-- 0.2.43 final review (finding 3): the take trusted the client's wallet. A member whose game reports robbery fixtures has a
-- rise counted only within fixture_window_s of its own first report at the place, up to fixture_max per fixture; an older
-- game is counted the old way up to the kind's legacy_max_take.
local JEWEL = {id = "jewel", name = "Jewels", kind = "jewelry", robbery_site = "0x7E3E1000", x = 0.0, y = 0.0, z = 0.0, radius_m = 12}

test("fixtures: a rise without the member's fixture report is not counted; one within the window is, either order", function(s)
  local W = setup(s, {kinds = {}})
  W.world.a = true
  join(s, W, "a", 0, 0)
  test.ok(s:command("rob-site", {"a", "abcd1234", "8"}):find("^robbery "))
  fixture(s, "a", "till", 0xABCD1234, 1, 0)            -- the till, then the cash
  s:advance(400)
  rise(s, "a", 875)
  test.eq(robbery(s).take, 875, "the till's cash, the game's own amount")
  s:advance(6500)
  rise(s, "a", 875)                                    -- a wallet rise with nothing robbed (a trainer, a modified game)
  test.eq(robbery(s).take, 875, "not counted yet")
  s:advance(6500)
  test.eq(robbery(s).take, 875, "no fixture report of a's within 6 s: never counted")
  rise(s, "a", 500)                                    -- the cash first ...
  s:advance(1000)
  fixture(s, "a", "till", 0xABCD1234, -1, 0)           -- ... the second till's report a second later
  test.eq(robbery(s).take, 1375, "either order within the window")
  s:advance(6500)                                      -- the window of a's tills is over
  fixture(s, "a", "till", 0x11112222, 2, 0)            -- a till of another place
  rise(s, "a", 200)
  s:advance(6500)
  test.eq(robbery(s).take, 1375, "a fixture of another site backs nothing")
  fixture(s, "a", "till", 0xABCD1234, 3, 0, {first = false})  -- another player got there first ("already")
  rise(s, "a", 200)
  s:advance(6500)
  test.eq(robbery(s).take, 1375, "a second report of someone else's fixture backs nothing")
  fixture(s, "a", "door", 0xABCD1234, 4, 0, {added = 4})       -- a door opened is no loot
  rise(s, "a", 200)
  s:advance(6500)
  test.eq(robbery(s).take, 1375, "a door backs nothing")
end)

-- 0.2.43 r3 review: fixture_window_s is 6 s (was 3): a 6 fps PC with a Wi-Fi blip can report the cash and its fixture
-- seconds apart, either way round.
test("fixtures: a slow PC's report 5 s apart still counts; past 6 s it does not", function(s)
  test.eq(test.config.fixture_window_s, 6)
  local W = setup(s, {kinds = {}})
  W.world.a = true
  join(s, W, "a", 0, 0)
  test.ok(s:command("rob-site", {"a", "abcd1234", "8"}):find("^robbery "))
  fixture(s, "a", "till", 0xABCD1234, 1, 0)
  s:advance(5000)
  rise(s, "a", 875)
  test.eq(robbery(s).take, 875, "the cash 5 s after the till")
  rise(s, "a", 300)                                    -- the cash first ...
  s:advance(5500)
  fixture(s, "a", "till", 0xABCD1234, 2, 0)            -- ... the till 5.5 s later
  test.eq(robbery(s).take, 1175, "the till 5.5 s after the cash")
  s:advance(6500)
  rise(s, "a", 400)
  s:advance(6500)
  test.eq(robbery(s).take, 1175, "6.5 s after the last till: not counted")
end)

test("fixtures: a ceiling per fixture; the same case broken then looted is one; the kind's max_take still holds", function(s)
  local W = setup(s, {places = {JEWEL}, kinds = {}})
  W.world.a = true
  join(s, W, "a", 0, 0)
  test.ok(s:command("rob-site", {"a", "7e3e1000", "8"}):find("^robbery "))
  fixture(s, "a", "case", 0x7E3E1000, 1, 1, {model = "00000000000000c1", added = 1})  -- smashed
  rise(s, "a", 15000)
  test.eq(robbery(s).take, 10000, "one case backs at most fixture_max.case ($10,000)")
  s:advance(2000)
  fixture(s, "a", "case", 0x7E3E1000, 1, 1, {model = "00000000000000c1", added = 2})  -- the same case looted
  rise(s, "a", 3000)
  test.eq(robbery(s).take, 10000, "the same case again: no second ceiling")
  fixture(s, "a", "case", 0x7E3E1000, 3, 1, {model = "00000000000000c1", added = 1})  -- the next case
  test.eq(robbery(s).take, 18000, "the next case backs what still waits within the window ($5,000 + $3,000)")
  s:advance(6500)
  for i = 1, 12 do
    s:advance(200)
    fixture(s, "a", "case", 0x7E3E1000, -i, 2)
    rise(s, "a", 9000)
  end
  test.eq(robbery(s).take, 100000, "the jewellery store's $100,000 for the robbery")
end)

test("fixtures: an older game is counted the old way, up to legacy_max_take for the robbery", function(s)
  test.eq(test.config.kinds.jewelry.legacy_max_take, 20000)
  test.eq(test.config.kinds.bank.legacy_max_take, 25000)
  test.eq(test.config.kinds.atm.fixtures, false)
  test.eq(test.config.fixture_max.till, 2000)
  local W = setup(s, {places = {JEWEL}, kinds = {}})
  W.world.b = true
  join(s, W, "a", 0, 0)                                -- an older client: no fixture reports
  join(s, W, "b", 2, 0)                                -- a current one
  test.ok(s:command("rob-site", {"a", "7e3e1000", "8"}):find("^robbery "))
  rise(s, "a", 150000)
  test.eq(robbery(s).take, 20000, "the old way, at most legacy_max_take, not the $100,000")
  fixture(s, "b", "case", 0x7E3E1000, 1, 0)
  rise(s, "b", 6000)
  test.eq(robbery(s).take, 26000, "a current game's grabs on top, backed by its fixtures")
  rise(s, "a", 5000)
  test.eq(robbery(s).take, 26000, "the older game's share stays at legacy_max_take")
end)

test("fixtures: before the start, the fixture and the cash count once the robbery starts", function(s)
  local W = setup(s, {kinds = {}})
  W.world.a = true
  join(s, W, "a", 0, 0)
  fixture(s, "a", "till", 0xABCD1234, 1, 0)
  rise(s, "a", 875)
  s:advance(1000)
  test.ok(s:command("rob-site", {"a", "abcd1234", "8"}):find("^robbery "))
  test.eq(robbery(s).take, 875, "the till robbed a moment before the server heard of the robbery")
end)

test("fixtures: five players in one jewellery robbery; each counted on their own fixtures", function(s)
  local W = setup(s, {places = {JEWEL}, kinds = {}})
  local crew = {"a", "b", "c", "d", "e"}
  for i, who in ipairs(crew) do
    W.world[who] = true
    join(s, W, who, i, 0)
  end
  test.ok(s:command("rob-site", {"a", "7e3e1000", "8"}):find("^robbery "))
  test.eq(robbery(s).crew, 5)
  for i, who in ipairs(crew) do
    fixture(s, who, "case", 0x7E3E1000, i, 1)
    rise(s, who, 6000)
    s:advance(100)
    fixture(s, who, "case", 0x7E3E1000, i, -1)
    rise(s, who, 6000)
  end
  test.eq(robbery(s).take, 60000, "ten cases, $6,000 each")
  s:advance(6500)                                      -- those cases' windows are over
  rise(s, "c", 9000)                                   -- c's wallet rises with no case of c's
  fixture(s, "d", "case", 0x7E3E1000, 9, 9)            -- d's case does not back c's rise
  rise(s, "d", 1000)
  s:advance(6500)
  test.eq(robbery(s).take, 61000, "c's rise without its own fixture: not counted; d's own: counted")
  walk(s, W, crew, 0, 200)
  for _, who in ipairs(crew) do wanted(s, who, 0, 0, "cleared", "escaped") end
  s:advance(11000)
  for _, who in ipairs(crew) do test.eq(W.cash["c-" .. who], 1220000, who .. ": a fifth of $61,000") end
end)

-- 0.2.43 final review (finding 6): the game's own bust clears the stars before its fade and the move to a police station,
-- so a busted robber could be paid in between. A respawn or death in the wait forfeits; only the living are paid; the
-- wait is 20 s. 0.2.43 r3 (no anti-cheat that can ever hurt a legit player): a teleport alone no longer does.
local function on_the_run(s, W, who, x)
  join(s, W, who, x, 0)
  wanted(s, who, 2)
  rise(s, who, 900)
  wanted(s, who, 3, 0, "shared")
  walk(s, W, {who}, x, 200)
  wanted(s, who, 0, 3, "cleared", "escaped")   -- the game's own bust clears the stars first
end

test("busted: a respawn or death within the wait forfeits, a teleport does not; the dead are never paid; 20 s clear pays", function(s)
  test.eq(test.config.escape_confirm_s, 20)
  local vitals = {}
  local W = setup(s, {escape_confirm_s = test.config.escape_confirm_s, places = {STORE, BANK, {id = "s3", name = "S3", kind = "store", x = 3000.0, y = 0.0, z = 0.0, radius_m = 12},
                                                                             {id = "s4", name = "S4", kind = "store", x = 4000.0, y = 0.0, z = 0.0, radius_m = 12}}},
                  {before = function(W0) s:stub("players.vitals", function(q) return {state = vitals[q.character_id] or "alive"} end, "vitals.read") end})
  on_the_run(s, W, "a", 0)
  s:advance(12000)
  test.eq(W.cash["c-a"], nil, "12 s after the stars went: not yet (it was paid after 10 s before)")
  for _, why in ipairs({"moved", "admission"}) do
    s:emit("sixm.player.teleported", {session = "a", character_id = "c-a", why = why})
  end
  test.eq(last(s, "a", "online.robbery.ended"), nil, "a teleport the server sees (a guess, or an admission) forfeits nothing")
  s:advance(8500)
  test.eq(W.cash["c-a"], 90000, "paid once the stars stayed lost for 20 s")

  on_the_run(s, W, "b", 1000)
  s:advance(5000)
  s:emit("gameplay.player.respawned", {session = "b", character_id = "c-b"})
  test.eq(last(s, "b", "online.robbery.ended").reason, "respawned", "a respawn forfeits")

  on_the_run(s, W, "c", 3000)
  vitals["c-c"] = "dead"                              -- down, the death event not heard
  s:advance(21000)
  test.eq(W.cash["c-c"], nil, "not alive at pay time: no cut")
  test.eq(last(s, "c", "online.robbery.ended").reason, "dead")

  on_the_run(s, W, "d", 4000)
  s:advance(19000)
  test.eq(W.cash["c-d"], nil)
  s:advance(1500)
  test.eq(W.cash["c-d"], 90000, "a real escape: paid once the stars stayed lost for 20 s")
end)

-- 0.2.43 follow-up: a robbery never pays $0 because the game's props are not in the fixture catalogue yet. A
-- fixture-reporting member with no fixture of theirs accepted at the robbery is counted the old way, up to the kind's
-- legacy_max_take, and logged "robbery_fixture missing, fallback"; once one is accepted, their rises need fixtures.
test("fixtures missing: the old way up to the fallback ceiling, logged; strict once a fixture of theirs is accepted", function(s)
  local W = setup(s, {places = {JEWEL}, kinds = {}})
  W.world.a = true
  W.world.b = true
  join(s, W, "a", 0, 0)
  join(s, W, "b", 2, 0)
  test.ok(s:command("rob-site", {"a", "7e3e1000", "8"}):find("^robbery "))
  rise(s, "a", 15000)                                  -- the game's cases, none in the catalogue
  test.eq(robbery(s).take, 15000, "no fixture reported: counted the old way, never $0")
  rise(s, "b", 15000)
  test.eq(robbery(s).take, 20000, "the fallback ceiling for the robbery: a jewellery store's $20,000 (what older clients get)")
  local logged = false
  for _, l in ipairs(s.logs) do if tostring(l.text):find("robbery_fixture missing, fallback", 1, true) then logged = true end end
  test.ok(logged, "the owner's log names the place that needs its props")
  fixture(s, "a", "case", 0x7E3E1000, 1, 1)            -- one of a's cases is recognised after all
  rise(s, "a", 6000)
  test.eq(robbery(s).take, 26000, "backed by its fixture, on top of the fallback")
  s:advance(6500)
  rise(s, "a", 9000)
  test.eq(robbery(s).take, 26000, "from then on a's rises need a fixture of a's")
  rise(s, "b", 9000)
  test.eq(robbery(s).take, 26000, "b (none accepted yet) stays within the fallback ceiling, already reached")
end)

test("fixtures missing at a store: the till's cash still pays", function(s)
  local W = setup(s, {kinds = {}})
  W.world.a = true
  join(s, W, "a", 0, 0)
  test.ok(s:command("rob-site", {"a", "abcd1234", "8"}):find("^robbery "))
  rise(s, "a", 875)
  test.eq(robbery(s).take, 875, "the till robbed with no fixture report: $875, not $0")
end)

-- 0.2.43 r4 (test 2026-12-18, game 2's ViceHook.log): at the Vice Dock marina spawn (-33, 43) the game names a robbery
-- site, CDEF04F3, outdoors ("rob-site cdef04f3 00000000", no interior). It was learned as a store; the player smashed a
-- parked car's window, the car theft's two stars inside that store's 12 m started "Robbery at Store". A loot report of
-- the cash pile in the car (prop_am_com_cash_pile_pocket_01f, worth $0 to the take) came first. Stars alone are no proof.
test("r4: stealing a car at an outdoor robbery site (the marina spawn) starts no robbery", function(s)
  local W = setup(s, {places = {}})
  join(s, W, "a", -33.1, 43.5)
  test.eq(s:command("rob-site", {"a", "cdef04f3", "0"}), "seen", "the site the game names at the spawn, outside")
  W.poses.a = {x = -31.8, y = 40.1, z = 0.0}         -- at the parked car, within the learned site's 12 m
  s:advance(30000)
  fixture(s, "a", "loot", 0xCDEF04F3, -33.73, 37.08, {model = "835467d409dec45f"})  -- the car's cash pile, nothing paid
  s:advance(1000)
  bare_wanted(s, "a", 2)                              -- the car theft's stars
  test.eq(#s:export("robberies"), 0, "no robbery: no robbing flag, no robbable interior, no grab worth anything")
  test.eq(last(s, "a", "online.robbery.state"), nil, "nothing told to the player")
  local logged = false
  for _, l in ipairs(s.logs) do if tostring(l.text):find("start no robbery", 1, true) then logged = true end end
  test.ok(logged, "the log says why")
  -- A cash pickup of $0 next to it is no grab either; a rise with no fixture of the robbery catalogue is none.
  W.poses.a = {x = -32.0, y = 41.0, z = 0.0}
  s:advance(1000)
  rise(s, "a", 0)
  bare_wanted(s, "a", 3, 2)
  test.eq(#s:export("robberies"), 0, "still nothing")
  rise(s, "a", 200)                                   -- $200 from the car's cash pile, 2 s after its loot report
  bare_wanted(s, "a", 4, 3)
  test.eq(#s:export("robberies"), 0, "a common cash pile (loot) with a value is no grab: only a till, case, safe or trolley")
  s:advance(7000)
  rise(s, "a", 300)
  bare_wanted(s, "a", 5, 4)
  test.eq(#s:export("robberies"), 0, "a rise alone is no proof")
end)

test("r4: proof of a robbery: the robbing flag, a robbable interior at the place's site, or a grab with a value", function(s)
  local W = setup(s, {places = {}, learn_gap_s = 0})
  -- interior: the game stands the player in a robbable interior at the place's site (a store's 247 interior).
  join(s, W, "a", 300, 400)
  s:command("rob-site", {"a", "5eed2001", "0"})       -- learned from the street
  W.poses.a = {x = 302, y = 401, z = 0.0}
  s:advance(1000)
  s:command("rob-site", {"a", "5eed2001", "0", SHOP_INTERIOR})
  bare_wanted(s, "a", 2)
  test.eq(robbery(s) and robbery(s).place, "site_5eed2001", "inside its interior: the stars start it")
  s:command("rob", {"a", "leave"})
  -- An interior that is not a robbable one (a home, a boat, a garage) is no proof; nor is the report of another site.
  join(s, W, "b", 3000, 400)
  s:command("rob-site", {"b", "5eed2002", "0", "12345678"})
  s:advance(1000)
  bare_wanted(s, "b", 2)
  test.eq(#s:export("robberies"), 0, "an interior off places_table.lua: none")
  s:command("rob-site", {"b", "5eed2009", "0", SHOP_INTERIOR})
  s:advance(1000)
  bare_wanted(s, "b", 3, 2)
  test.eq(#s:export("robberies"), 0, "a robbable interior reported at another site: none")
  -- A stale report: older than evidence_s.
  s:command("rob-site", {"b", "5eed2002", "0", SHOP_INTERIOR})
  s:advance(16000)
  bare_wanted(s, "b", 4, 3)
  test.eq(#s:export("robberies"), 0, "a report older than 15 s: none")
  -- flag: the game's own robbing state at the place's site (the rob-site path starts it by itself too).
  join(s, W, "c", 5000, 400)
  test.ok(s:command("rob-site", {"c", "5eed2003", "8"}):find("^robbery "), "the robbing flag starts it")
  s:command("rob", {"c", "leave"})
  -- grab: a fixture of the robbery catalogue the player's game was first to loot there, with a wallet rise.
  join(s, W, "d", 7000, 400)
  s:command("rob-site", {"d", "5eed2004", "0"})
  s:advance(16000)
  fixture(s, "d", "till", 0x5EED2004, 7000, 401)
  rise(s, "d", 0)
  bare_wanted(s, "d", 1)
  test.eq(#s:export("robberies"), 0, "a till with nothing in it: none")
  rise(s, "d", 450)
  bare_wanted(s, "d", 2, 1)
  local rb = robbery(s)
  test.ok(rb and rb.place == "site_5eed2004", "a till that paid $450: the stars start it")
  test.eq(rb.take, 450, "and the grab is its take")
end)

test("r4: the robbery-state notice tells a crew member it is their own (no alarm of their own site)", function(s)
  local W = setup(s)
  join(s, W, "a", 0, 1)
  join(s, W, "n", 40, 0)                              -- near, not inside
  wanted(s, "a", 2)
  local mine = last(s, "a", "online.robbery.state")
  test.ok(mine and mine.member == true, "the crew member's own robbery")
  local theirs = sent(s, "n", "online.robbery.state")
  test.ok(#theirs > 0 and theirs[1].member == nil, "a bystander's: another player's robbery")
end)

test("the map: banks and jewellery stores once each at login, in one message; map_kinds chooses", function(s)
  local W = setup(s)
  join(s, W, "m", 5000, 5000)
  local l = sent(s, "m", "online.blips")
  test.eq({#l, l[1].layer}, {1, "robberies"})
  test.ok(#l[1].blips >= 40 and #l[1].blips <= 60, "buildings, not floors: " .. #l[1].blips)
  local bytes = 100
  for i, a in ipairs(l[1].blips) do
    test.eq(a.kind, "robbery")
    bytes = bytes + #string.format('{"id":"%s","kind":"robbery","x":%d,"y":%d,"z":%d},', a.id, a.x, a.y, a.z)
    for k = i + 1, #l[1].blips do
      local b = l[1].blips[k]
      test.ok((a.x - b.x) ^ 2 + (a.y - b.y) ^ 2 >= 400, a.id .. " and " .. b.id .. " are one building")
    end
  end
  test.ok(bytes < 4096, "one message: " .. bytes .. " bytes")
end)

test("the map: map_kinds = {} shows none", function(s)
  local W = setup(s, {map_kinds = {}})
  join(s, W, "m", 5000, 5000)
  test.eq(#sent(s, "m", "online.blips"), 0)
end)

-- 12-24: one cut a turn, and the server may cut a call off anywhere (its time limit).
local function two_away(s)
  local W = setup(s)
  join(s, W, "a", 0, 0)
  join(s, W, "b", 2, 0)
  wanted(s, "a", 2)
  rise(s, "a", 1000)
  walk(s, W, {"a", "b"}, 0, 200)
  wanted(s, "a", 2, 0, "shared"); wanted(s, "b", 2, 0, "shared")
  wanted(s, "a", 0, 2, "cleared", "escaped"); wanted(s, "b", 0, 2, "cleared", "escaped")
  return W
end
for _, c in ipairs({{"none", 1}, {"store.set_many", 1}, {"store.set_many", 2}, {"store.set", 1}, {"store.set", 2}, {"economy.grant", 1}, {"economy.grant", 2}, {"store.delete", 1},
                    {"online.progression.grant", 1}}) do
  test("two cuts at the same moment, cut off at " .. c[1] .. " " .. c[2] .. ": each once, nobody is left in the robbery", function(s)
    local W = two_away(s)
    s:cut(c[1], c[2])
    s:advance(12000)
    test.eq({W.cash["c-a"], W.cash["c-b"]}, {50000, 50000})
    for _, who in ipairs({"a", "b"}) do
      local e = last(s, who, "online.robbery.ended")
      test.eq({e.result, e.cash}, {"escaped", 500}, who)
      test.eq(#s:messages({to = who, name = "online.robbery.ended"}), 1)
    end
    for key in pairs(s.store) do test.ok(not key:find("^owed:") and not key:find("^running:"), key) end
  end)
end
test("a cut is claimed and written down in one write: a server that stops right there still pays it, once", function(s)
  local W = two_away(s)
  local bare = {}
  local function look()
    for key in pairs(s.store) do
      local who = s:store_get(key)
      if key:find("^claim:") and type(who) == "string" and not W.cash[who] then
        local noted = false
        for k in pairs(s.store) do noted = noted or k:find("^owed:" .. who:gsub("%-", "%%-") .. ":") ~= nil end
        if not noted then bare[#bare + 1] = key end
      end
    end
  end
  for _, name in ipairs({"store.set", "store.set_many"}) do
    local fn = s.natives[name].fn
    s.natives[name].fn = function(...) local r = fn(...); look(); return r end
  end
  s:advance(12000)
  test.eq(bare, {}, "a claim nobody wrote the debt of")
  test.eq({W.cash["c-a"], W.cash["c-b"]}, {50000, 50000})
end)
