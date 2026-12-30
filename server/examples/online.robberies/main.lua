-- SixM Online shared robberies (online.robberies 0.2): the game's own robberies (stores, gas stations, liquor stores,
-- jewellery stores, banks) made shared. Off by default (config enabled = false); docs/SIXM_ONLINE.md "Robberies" and
-- (how the game's robbery system works, what is detectable, probes).
--
-- The robbery itself is the game's: whoever robs runs it in their own game (the clerk, the till, the cash). The server
-- only keeps one robbery per place and makes it everyone's:
--   start   a player's own crime inside a place: their game's wanted level rises (sixm.wanted.changed, source "own") while
--           the server has them within the place's radius, with proof of a robbery there (0.2.43 r4, "proof": the robbing
--           flag, a robbable interior or a till/case/safe/trolley grab worth something); or their game reports the
--           robbery site ("rob-site <site hash> <flags>", from the game module's robbery-site poll, ROBBERIES.md) with a
--           robbing flag.
--   crew    every player of the same session (server instance) inside the place when it starts, and those who walk in
--           within join_window_s: one character per account, none in another activity or on their cooldown.
--   stars   everyone inside the place when it starts (crew or not) gets the kind's wanted level through the server's
--           wanted path (msix.combat.raise_wanted), so the shared police come for all of them.
--   take    the cash the crew's games pick up inside the place while it runs, exactly what the game's own pickups gave (2026-12-18: game-native, no multiplier):
--           rises of a crew member's game wallet (sixm.wallet.rise). While a member
--           is inside, the server routes all their rises here, never to NPC loot (msix.combat.claim_cash). Each rise counts
--           as it comes (a running total: many quick grabs add up; the client reports the wallet at most once a second, so
--           grabs in between arrive as one rise; none is dropped: the wallet is reported as a total). A rise that reaches the
--           server just after the member left the place (rise_grace_s) or just before the robbery started there
--           (pre_start_s) counts too. max_take is an anti-cheat ceiling, once for the whole crew.
--           0.2.43 final review: the wallet is the client's word. A member whose game reports the fixtures it robs (shared
--           robbery world state, msix.robbery_world.client) has a rise counted only within fixture_window_s of its own
--           server-accepted first report at the place of a case broken or looted, loot taken, a till, safe or trolley
--           emptied (sixm.robbery.fixture, first = true), up to fixture_max[kind] per fixture; a rise without one is not
--           counted. A member whose game does not (an older client, or a kind without fixtures: an ATM) is counted as before,
--           up to the kind's legacy_max_take for the robbery; so is a member none of whose fixtures was accepted yet at
--           the robbery (the props are from research: "robbery_fixture missing, fallback" in the log).
--   escape  once no crew member is inside (or active_timeout_s), the take is split evenly between the crew still in it;
--           each is paid when outside escape_radius_m with their stars lost (or, without stars, after no_wanted_escape_s
--           outside); losing the stars counts once they stayed lost for escape_confirm_s. Dead, respawned, arrested or
--           departed members forfeit. 0.2.43 r3 (no anti-cheat that can ever hurt a legit player): nothing
--           guessed from movement forfeits any more (a Wi-Fi blip while driving read as a jump): no "moved too fast", no
--           sixm.player.teleported. A teleport alone is no reason to lose the cut.
--   kind    a learned place's kind (and name) comes from the interior the game says the player stands in (the game's own
--           interior names: places_table.lua), else from the data's robbable interiors around the server's position,
--           else default_kind; site_kinds in config.toml wins.
--   view    players of the session within notify_radius_m are told (online.notify, online.robbery.state {place, kind,
--           site, phase, x, y, z}: the game module can sound the site's alarm with it, ROBBERIES.md); the place's shared
--           NPC site (sites.lua, msix.npcs) puts its hands up / cowers for everyone.
--
--   rob <session> [status]   the robbery you are in, or the places and cooldowns
--   rob <session> leave      leave your crew (no cut)
--   rob <session> here       staff debug: your position (places are learned from the game's own sites)
--   rob-site <session> <site hash hex> <flags hex>   the game module's report (not typed by players)
--
-- Pay: cash through msix.economy.grant with request key "robbery:<id>:<character>" and RP through online.progression
-- with the same key, after claiming the robbery for the account ("claim:<id>:<account>", written only if absent). No daily
-- limit (2026-12-18): cooldowns per place (the kind's cooldown_s, for everyone) and per account (player_cooldown_s).

local cfg = msix.config or {}
local sites = require("sites")
local world = require("world")  -- 0.2.43 shared robbery world state: the place put back when its cooldown ends

local function setting(v, default, lo, hi)
  if type(v) ~= "number" or v ~= v then return default end
  if lo and v < lo then return lo end
  if hi and v > hi then return hi end
  return v
end
local enabled = cfg.enabled == true
local CURRENCY = cfg.currency or "USD"
local tick_ms = math.floor(setting(cfg.tick_ms, 250, 50, 1000))
local command_gap_ms = math.floor(setting(cfg.command_gap_ms, 2000, 0, 60000))
local join_window_ms = setting(cfg.join_window_s, 20, 0, 600) * 1000
local active_timeout_ms = setting(cfg.active_timeout_s, 300, 10, 3600) * 1000
local escape_radius = setting(cfg.escape_radius_m, 150, 10, 5000)
local escape_timeout_ms = setting(cfg.escape_timeout_s, 600, 10, 7200) * 1000
local no_wanted_escape_ms = setting(cfg.no_wanted_escape_s, 60, 0, 3600) * 1000
local wanted_grace_ms = setting(cfg.wanted_grace_s, 15, 0, 600) * 1000
local notify_radius = setting(cfg.notify_radius_m, 150, 0, 2000)
local start_min_level = math.floor(setting(cfg.start_min_level, 1, 1, 5))
if cfg.daily_cap ~= nil then msix.log.warn("online.robberies: daily_cap is not supported (no daily limit on robberies)") end
local player_cooldown_s = math.floor(setting(cfg.player_cooldown_s, 300, 1, 30 * 86400))
-- 0.2.43 r3: max_speed_mps / speed_slack_m are gone (a crew member moving "too fast" no longer forfeits: see above).
local reset_ms = setting(cfg.reset_s, 120, 0, 3600) * 1000
-- 0.2.43 robbery earnings: nothing the game's pickups give is lost to timing (main.lua "take").
local rise_grace_ms = setting(cfg.rise_grace_s, 3, 0, 30) * 1000
local pre_start_ms = setting(cfg.pre_start_s, 10, 0, 60) * 1000
-- 0.2.43 final review: 20 s (was 10): the game's own bust clears the stars before its fade and the move to a police
-- station; a respawn, a death or an arrest within the wait forfeits the cut (0.2.43 r3: a teleport alone does not).
local escape_confirm_ms = setting(cfg.escape_confirm_s, 20, 0, 120) * 1000
-- 0.2.43 final review: a member's rise counts only this close in time to its own fixture report at the place, up to the
-- fixture's ceiling (main.lua "take"). One till paid $875 in the 2026-12-05 trace (ROBBERIES.md); a jewellery store's
-- $100,000 is some ten to twenty cases; a bank's $250,000 some ten vault stacks (heist-research.md: ten cash pile keys).
-- 0.2.43 r3 review: 6 s (was 3): a 6 fps PC with a Wi-Fi blip can report the cash and its fixture seconds apart.
local fixture_window_ms = setting(cfg.fixture_window_s, 6, 1, 15) * 1000
local FIXTURE_DEFAULTS = {case = 10000, loot = 25000, till = 2000, safe = 10000, trolley = 50000}
-- Kinds whose cut a player may take as goods for a pawn shop instead of cash (pay() and the goods_* exports below).
local GOODS_KINDS = {}
local goods_until = 0  -- a pawn shop is open until then (ms): the resource that buys the goods says so twice a minute
for _, k in ipairs(type(cfg.goods_kinds) == "table" and cfg.goods_kinds or {"jewelry"}) do GOODS_KINDS[k] = true end
local fixture_max = {}
for k, d in pairs(FIXTURE_DEFAULTS) do
  fixture_max[k] = math.floor(setting(type(cfg.fixture_max) == "table" and cfg.fixture_max[k] or nil, d, 0, 10000000))
end
local LOOTED = 1 | 2  -- shared/robbery_world.hpp: broken, taken
local learned_reach = setting(cfg.learned_reach_m, 35, 2, 200)
local interior_check = setting(cfg.interior_check_m, 60, 10, 500)
local vertical = 8.0  -- a place counts within its radius horizontally and this far above or below it
local robbing_bits = {}
for _, b in ipairs(type(cfg.site_robbing_bits) == "table" and cfg.site_robbing_bits or {3}) do
  if math.tointeger(b) and b >= 0 and b < 32 then robbing_bits[#robbing_bits + 1] = math.tointeger(b) end
end
local function robbing_flag(flags)
  for _, b in ipairs(robbing_bits) do if flags & (1 << b) ~= 0 then return true end end
  return false
end
-- 0.2.43 r4 (test 2026-12-18): a player's own stars start a robbery only with evidence of one (main.lua "proof").
-- The game module's report of the site and interior is this fresh at most (the client repeats it every 5 s inside).
local evidence_ms = setting(cfg.evidence_s, 15, 2, 120) * 1000
-- The game's robbable interiors (places_table.lua: bank, jewellery store, store, gas station, liquor store).
local PLACES_TABLE = require("places_table")
local function role_set(list, default)
  local out = {}
  for _, r in ipairs(type(list) == "table" and list or default) do out[tostring(r)] = true end
  return out
end
local roles_hands_up = role_set(cfg.roles_hands_up, {"teller"})
local roles_cower = role_set(cfg.roles_cower, {"customer", "guard"})
local staff_roles = role_set(cfg.staff_roles, {"owner", "admin"})

-- ---- kinds and places ----------------------------------------------------------------------------------------------
local KIND_DEFAULTS = {
  -- 2026-12-18: cooldowns per place, for everyone (store, gas, liquor 10 min; jewellery 30; bank 40). No stars of
  -- the server's own: the game's robbery and witnesses give them (wanted_level only as an optional override, off).
  -- legacy_max_take (0.2.43 final review): the most a robbery takes from members whose game reports no fixtures (an
  -- older client could otherwise claim max_take with nothing robbed); fixtures: whether the kind's take is backed by them.
  store = {max_take = 1500, cooldown_s = 600, rp = 150, legacy_max_take = 1500, fixtures = true},
  gas = {max_take = 1000, cooldown_s = 600, rp = 120, legacy_max_take = 1000, fixtures = true},
  liquor = {max_take = 1200, cooldown_s = 600, rp = 130, legacy_max_take = 1200, fixtures = true},
  jewelry = {max_take = 100000, cooldown_s = 1800, rp = 800, legacy_max_take = 20000, fixtures = true},
  bank = {max_take = 250000, cooldown_s = 2400, rp = 1500, legacy_max_take = 25000, fixtures = true},
  -- An ATM, if the game's robbery sites include one (its own kind: site_kinds or [[places]]; nothing in the game's data
  -- says where they are). GUESSED values until the in-game survey: the game's own ATM haul decides max_take.
  atm = {max_take = 2000, cooldown_s = 600, rp = 60, legacy_max_take = 2000, fixtures = false},
}
local kinds = {}
for name, d in pairs(KIND_DEFAULTS) do
  local c = type(cfg.kinds) == "table" and type(cfg.kinds[name]) == "table" and cfg.kinds[name] or {}
  kinds[name] = {name = name, max_take = math.floor(setting(c.max_take, d.max_take, 0, 10000000)),
                 -- 0: the game's own stars only (2026-12-18); 1-5 an optional override the server raises for everyone inside.
                 wanted_level = math.floor(setting(c.wanted_level, 0, 0, 5)),
                 cooldown_s = math.floor(setting(c.cooldown_s, d.cooldown_s, 1, 30 * 86400)),
                 rp = math.floor(setting(c.rp, d.rp, 0, 20000)),
                 legacy_max_take = math.floor(setting(c.legacy_max_take, d.legacy_max_take, 0, 10000000)),
                 fixtures = (c.fixtures == nil and d.fixtures) or c.fixtures == true}
  -- 2026-12-18: the take is what the game's own pickups give, never scaled by the server.
  if c.take_scale ~= nil then msix.log.warn("online.robberies: kinds." .. name .. ".take_scale is not supported: the take is the game's own amount") end
end
local KIND_NAMES = {store = "store", gas = "gas station", liquor = "liquor store", jewelry = "jewellery store", bank = "bank", atm = "ATM"}

local places, place_order = {}, {}
local function point(v)
  if type(v) ~= "table" or type(v.x) ~= "number" or type(v.y) ~= "number" or type(v.z) ~= "number" then return nil end
  return {x = v.x, y = v.y, z = v.z}
end
local function site_hash(v)
  if type(v) == "number" then return math.tointeger(v) and (math.tointeger(v) & 0xFFFFFFFF) or nil end
  if type(v) ~= "string" then return nil end
  local h = v:lower():match("^0x(%x+)$") or v:lower():match("^(%x+)$")
  return h and #h <= 8 and tonumber(h, 16) or nil
end
for k, p in ipairs(type(cfg.places) == "table" and cfg.places or {}) do
  local id = type(p) == "table" and type(p.id) == "string" and p.id:match("^[a-z0-9_]+$") and p.id or nil
  local at = type(p) == "table" and point(p)
  local kind = type(p) == "table" and kinds[p.kind or ""]
  if not id or not at or not kind then
    msix.log.warn("online.robberies: places[" .. k .. "] needs id ([a-z0-9_]), x, y, z and a kind (store, gas, liquor, jewelry, bank): ignored")
  elseif places[id] then
    msix.log.warn("online.robberies: place " .. id .. " is listed twice: the second is ignored")
  elseif p.placeholder == true then
    msix.log.info("online.robberies: place " .. id .. " has placeholder coordinates: ignored until they are filled in")
  else
    places[id] = {id = id, name = type(p.name) == "string" and p.name or id, kind = kind, at = at,
                  radius = setting(p.radius_m, kind.name == "bank" and 25 or 12, 2, 200),
                  npc_site = type(p.site) == "string" and p.site or "", robbery_site = site_hash(p.robbery_site)}
    place_order[#place_order + 1] = id
  end
end

-- ---- learned places (0.2.43: no manual setup) ---------------------------------------------------------------------
-- The game knows its own robbable sites. When a player's game reports one ("rob-site", the game's site hash) that no
-- place names, the server learns it: the place is where the SERVER has that player (never a position a client sends),
-- with default_kind (or site_kinds[hash]) and that kind's radius. It is stored ("site:<hash>", indexed in "sites") and
-- used like a configured place from then on: stars for everyone inside, crew, caps, cooldowns. Its centre settles on the
-- average of the first reports. [[places]] stay optional overrides (a place with robbery_site = that hash wins).
-- Guards: the player must be playing, outside a home, at a sane position, not already inside another place; at most one
-- new site per player every learn_gap_s, learn_per_hour new sites per server hour and max_learned in all.
local default_kind = kinds[cfg.default_kind or "store"] or kinds.store
local site_kinds = {}
for k, v in pairs(type(cfg.site_kinds) == "table" and cfg.site_kinds or {}) do
  local h = site_hash(k)
  if h and kinds[v] then site_kinds[h] = kinds[v] end
end
local learn_gap_ms = setting(cfg.learn_gap_s, 60, 0, 86400) * 1000
local learn_per_hour = math.floor(setting(cfg.learn_per_hour, 30, 0, 10000))
local max_learned = math.floor(setting(cfg.max_learned, 500, 0, 5000))
local MAX_COORD, MAX_Z, SETTLE_REPORTS = 20000, 3000, 20
local learned = {}  -- site hash -> place
local function kind_radius(kind) return kind.name == "bank" and 25 or kind.name == "atm" and 6 or 12 end
-- A position the server could really have for a player: finite and on the map.
local function on_map(p)
  return p ~= nil and p.x == p.x and p.y == p.y and p.z == p.z and math.abs(p.x) <= MAX_COORD and math.abs(p.y) <= MAX_COORD and
         math.abs(p.z) <= MAX_Z
end
-- Good enough to learn a place at: on the map and not the origin (a pose not filled in yet).
local function sane(p) return on_map(p) and not (p.x == 0 and p.y == 0 and p.z == 0) end
-- ---- kinds of learned places (0.2.43 robbery earnings) ------------------------------------------------------------
-- The game reports no kind with a robbery site, but it names the interior the player stands in (rob-site's fourth word:
-- the low 32 bits of murmur64 of the MLO name) and its own interior names carry their type (dn20_bnk_1_gf a bank,
-- dn20_jwl_1_gf a jewellery store, ds05_lqr_1_gfa a liquor store, ds01_gas_1_gf a gas station, dn11_cnv_1_f1a a store):
-- places_table.lua, generated from the game's data. The evidence, strongest first:
--   config    site_kinds[hash] in config.toml (always wins);
--   interior  the interior the game reported is a robbable one of the table, and the server has the player within
--             interior_check_m of where the data puts it (a modified game cannot make a corner store a bank across town);
--   position  no interior reported (an older game module, or outside any interior): the table's robbable interiors within
--             25 m of the server's position are all of one kind, and none of another kind is within interior_check_m (the
--             data's positions were 9-35 m off in game checks of four homes, so only an unambiguous match counts);
--   default   default_kind.
-- A learned place's kind is raised to stronger evidence when a later report brings it (never while it is being robbed).
-- kinds.lua decides (shared with every resource that pays by kind); the infer_* payout and the site hash families are
-- log lines only there (a client alone can choose them).
local kinder = require("kinds").new(cfg, function(k) return kinds[k] ~= nil end, PLACES_TABLE, interior_check)
local EVIDENCE = kinder.EVIDENCE
local function kind_for(site, p, interior)
  local k, name, by = kinder:kind_for(site, p, interior)
  if k and kinds[k] then return kinds[k], name, by end
  return default_kind, nil, "default"
end
local function kind_title(kind) return ((KIND_NAMES[kind.name] or "store"):gsub("^%l", string.upper)) end
local function learned_place(site, at, kind, reports, name, by)
  local id = string.format("site_%08x", site)
  local place = {id = id, name = type(name) == "string" and name ~= "" and name or kind_title(kind), kind = kind, at = at,
                 radius = kind_radius(kind), npc_site = "", robbery_site = site, learned = true, reports = reports or 1,
                 kind_by = EVIDENCE[by or ""] and by or "default"}
  places[id] = place
  place_order[#place_order + 1] = id
  learned[site] = place
  return place
end
-- Configured places that name a site hash win over a learned one.
local configured_site = {}
for _, id in ipairs(place_order) do if places[id].robbery_site then configured_site[places[id].robbery_site] = true end end
local index = {}
do
  local ok, list = pcall(msix.store.get, "sites")
  for _, h in ipairs(ok and type(list) == "table" and list or {}) do
    local site = math.tointeger(h)
    if site and not configured_site[site] and not learned[site] then
      local okv, v = pcall(msix.store.get, string.format("site:%08x", site))
      local at = okv and point(v)
      if at and sane(at) then
        local stored = kinds[type(v) == "table" and v.kind or ""]
        learned_place(site, at, site_kinds[site] or stored or default_kind, math.tointeger(v.reports) or 1, v.name,
                      site_kinds[site] and "config" or stored and v.kind_by or "default")
        index[#index + 1] = site
      end
    end
  end
end
local learn_hour, learn_count = 0, 0

-- ---- helpers -------------------------------------------------------------------------------------------------------
local players = {}    -- session -> {character_id, account, name}
local robberies = {}  -- robbery id -> robbery
local by_place = {}   -- place id -> robbery id
local crew_of = {}    -- session -> robbery id
local last_cmd = {}   -- session -> ms of the last rate-limited command
local serial = 0
local boot = string.format("%x%04x", os.time(), math.random(0, 0xffff))

local function now() return msix.time.now_ms() end
local function send(session, name, data)
  local ok, err = pcall(msix.ui.send, {session = session, name = name, data = data})
  if not ok then msix.log.warn("ui.send", name, "failed:", err) end
end
local function notify(session, text) send(session, "online.notify", {text = text:sub(1, 120)}) end
local function objective(session, text, at)
  if text == "" then send(session, "online.objective", {text = ""})
  elseif at then send(session, "online.objective", {text = text:sub(1, 120), x = at.x, y = at.y, z = at.z})
  else send(session, "online.objective", {text = text:sub(1, 120)}) end
end
local function money(n)
  local s = tostring(math.floor(n)):reverse():gsub("(%d%d%d)", "%1,"):reverse():gsub("^,", "")
  return "$" .. s
end
local function flat(a, b) return math.sqrt((a.x - b.x) ^ 2 + (a.y - b.y) ^ 2) end
local function within(p, at, r) return p ~= nil and flat(p, at) <= r and math.abs(p.z - at.z) <= vertical end
-- Inside a place for the take (a crew member grabbing, the robbery still running): within its radius, and for a learned
-- place within learned_reach_m (its centre is where the server had the first reporters, up to the game's 30 m site reach
-- from the till or the vault: a grab at the back of the store must count).
local function inside(place, p)
  return within(p, place.at, place.learned and math.max(place.radius, learned_reach) or place.radius)
end
-- The server routes a member's wallet rises to the take while it holds (msix.combat.claim_cash, server/combat.cpp): never
-- to NPC loot. Renewed every tick while the member is inside; a few seconds more cover a report still on its way.
local claim_api
local function claim(session, ms)
  if claim_api == nil then
    claim_api = type(msix.combat) == "table" and type(msix.combat.claim_cash) == "function" and msix.combat.claim_cash or false
    if not claim_api then msix.log.warn("online.robberies: msix.combat.claim_cash is not available: a till after a kill counts as NPC loot") end
  end
  if claim_api then pcall(claim_api, {session = session, ms = math.floor(ms)}) end
end
local CLAIM_MS = rise_grace_ms + 2000
-- The player's own BuckMe as their game last reported it (msix.players.game_wallet, advisory). A withdrawal at an ATM
-- raises the pocket like a till: a fall of BuckMe is taken back out of what that member put in the take (before or
-- after the rise reaches the server), so a robbery never turns story bank money into SixM cash. Only ever lowers.
local WITHDRAW_MS = 15000
local function bank_of(session)
  if type(msix.players) ~= "table" or type(msix.players.game_wallet) ~= "function" then return nil end
  local ok, w = pcall(msix.players.game_wallet, session)
  local b = ok and type(w) == "table" and math.tointeger(w.bank) or nil
  return b and b >= 0 and b or nil
end

-- A player in a vehicle is measured from the vehicle (the avatar's own pose stops while it rides).
local function pose(session)
  local ok, p = pcall(msix.world.player_pose, {session = session})
  if not ok or type(p) ~= "table" or type(p.x) ~= "number" then return nil end
  local id = players[session] and players[session].character_id
  if not id then return p end
  local oks, seat = pcall(msix.vehicles.seat_of, {character_id = id})
  if not oks or type(seat) ~= "table" or not seat.vehicle_id then return p end
  local got, v = pcall(msix.vehicles.get, {vehicle_id = seat.vehicle_id})
  if not got or type(v) ~= "table" or type(v.location) ~= "table" or type(v.location.x) ~= "number" then return p end
  return {x = v.location.x, y = v.location.y, z = v.location.z}
end
local function instance_of(session)
  local id = players[session] and players[session].character_id
  if not id then return nil end
  local ok, p = pcall(msix.instances.of, {character_id = id})
  return ok and type(p) == "table" and p.instance or ""
end
local function in_activity(session)
  local ok, iid = pcall(msix.resources.call, "online.activities", "activity_of", players[session].character_id)
  return ok and type(iid) == "string" and iid ~= ""
end
-- Seconds of a cooldown left: the key's TTL decides, its value (Unix time) tells how long (as online.missions).
local function cooldown_left(key)
  local ok, until_s = pcall(msix.store.get, key)
  if not ok or until_s == nil then return 0 end
  return math.max(1, (math.tointeger(until_s) or 0) - os.time())
end
local function set_cooldown(key, secs) pcall(msix.store.set, key, os.time() + secs, {ttl_s = secs}) end
local function minutes(secs) return math.max(1, math.ceil(secs / 60)) end
local function sorted_sessions()
  local list = {}
  for s in pairs(players) do list[#list + 1] = s end
  table.sort(list)
  return list
end
local function place_at(p, inst)
  if not p or (inst or ""):sub(1, 5) == "home:" then return nil end
  for _, id in ipairs(place_order) do
    if within(p, places[id].at, places[id].radius) then return places[id] end
  end
end

-- ---- robberies -----------------------------------------------------------------------------------------------------
local function members_in(r)
  local out = {}
  for _, s in ipairs(r.order) do if r.members[s].status == "in" then out[#out + 1] = r.members[s] end end
  return out
end
local function event(name, r, extra)
  local sessions = {}
  for _, s in ipairs(r.order) do sessions[#sessions + 1] = s end
  local payload = {robbery_id = r.id, place = r.place.id, kind = r.place.kind.name, site = r.place.npc_site,
                   robbery_site = r.site, sessions = sessions, x = r.place.at.x, y = r.place.at.y, z = r.place.at.z}
  for k, v in pairs(extra or {}) do payload[k] = v end
  pcall(msix.emit, name, payload)
end
-- Everyone of the session near the place: told what happens there (their game can sound the site's alarm).
local function broadcast(r, phase, text)
  local p = r.place
  for _, s in ipairs(sorted_sessions()) do
    local at = pose(s)
    if at and instance_of(s) == r.instance and flat(at, p.at) <= math.max(notify_radius, p.radius) then
      -- member (0.2.43 r4): this player's own robbery, so their game never sounds its own site's alarm as another's.
      local member = r.members[s] ~= nil and r.members[s].status == "in" or nil
      send(s, "online.robbery.state", {robbery_id = r.id, place = p.id, kind = p.kind.name, site = r.site or 0,
                                        phase = phase, x = p.at.x, y = p.at.y, z = p.at.z, member = member})
      if text and not (r.members[s] and r.members[s].status == "in") then notify(s, text) end
    end
  end
end

local function close(r, result)
  if r.closed then return end
  r.closed = true
  robberies[r.id], by_place[r.place.id] = nil, nil
  for _, s in ipairs(r.order) do
    if crew_of[s] == r.id then crew_of[s] = nil end
    if r.members[s] and r.members[s].claimed then r.members[s].claimed = nil; claim(s, 0) end
  end
  broadcast(r, "ended")
  event("online.robbery.ended", r, {result = result, take = math.floor(r.take)})
  msix.log.info("robbery:", r.id, r.place.id, result, "take", math.floor(r.take), "raw", math.floor(r.raw or 0))
  local site, pid = r.place.npc_site, r.place.id
  if site ~= "" then msix.timer.after(reset_ms, function() if not by_place[pid] then sites.reset(site) end end) end
  world.after_robbery(r.site, pid, cooldown_left("placecd:" .. pid), function(id) return by_place[id] ~= nil end)
  -- Shared world v1: the clerk the robber's game adopted goes back to being each game's own.
  if r.place.robbery_site then sites.remove_all(sites.clerk_site(r.place.robbery_site)) end
  -- What the crew's games say they took and the site hash's family are hints for the log only (kinds.lua): never a kind.
  if r.place.learned and r.place.robbery_site then
    local family, payout = kinder:hints(r.place.robbery_site, r.raw or r.take)
    if (family and family ~= r.place.kind.name) or (payout and payout ~= r.place.kind.name) then
      msix.log.info(string.format("online.robberies: site %08x (%s by %s) hints: family %s, payout %s (log only; site_kinds decides)",
                                  r.place.robbery_site, r.place.kind.name, r.place.kind_by or "default", family or "-", payout or "-"))
    end
  end
end

local function clear_ui(session) objective(session, "") end

-- Shared world v1: the store's own clerk, adopted by the robber's game (msix.npcs site "robbery:<site hash>"), puts its
-- hands up for everyone once it is shared (it may appear a moment after the robbery starts); once per robbery.
local function clerk_hands_up(r)
  if r.clerk_up or not r.place.robbery_site then return end
  if sites.set_state(sites.clerk_site(r.place.robbery_site), roles_hands_up, "hands_up") > 0 then r.clerk_up = true end
end

local function not_running(m) pcall(msix.store.delete, "running:" .. m.character_id) end  -- see welcome_back
local function out(r, m, reason, text)
  if m.status ~= "in" then return end
  m.status, m.reason = "out", reason
  if reason ~= "left the server" then not_running(m) end
  crew_of[m.session] = nil
  if m.claimed then m.claimed = nil; claim(m.session, 0) end
  if players[m.session] then
    clear_ui(m.session)
    send(m.session, "online.robbery.ended", {robbery_id = r.id, place = r.place.id, result = "out", cash = 0, rp = 0, reason = reason})
    notify(m.session, text or ("~r~Out of the robbery~s~: " .. reason))
  end
  for _, o in ipairs(members_in(r)) do notify(o.session, "~y~" .. m.name .. "~s~ is out of the crew (" .. reason .. ")") end
end

local function maybe_close(r)
  if r.closed or #members_in(r) > 0 then return end
  close(r, r.phase == "escape" and "done" or "abandoned")
end

-- Alive as the server's vitals have the member (msix.players.vitals; unknown when it cannot be read: the death events
-- decide then).
local function alive(m)
  if type(msix.players) ~= "table" or type(msix.players.vitals) ~= "function" then return true end
  local ok, v = pcall(msix.players.vitals, {character_id = m.character_id})
  if not ok or type(v) ~= "table" or type(v.state) ~= "string" then return true end
  return v.state == "alive"
end

-- "goods:<character>" = {on = the player's choice, total = dollars of goods handed over, ever}. The total only grows: the
-- buyer (online.underworld) remembers how much of it it has seen, so a crash on either side neither loses nor repeats any.
local function goods_record(id)
  local ok, v = pcall(msix.store.get, "goods:" .. id)
  if not ok then return nil end
  v = type(v) == "table" and v or {}
  return {on = v.on == true, total = math.tointeger(v.total) or 0}
end
-- `job` keeps the new total: a call that was cut off and runs again hands nothing over twice.
local function hand_goods(id, dollars, job)
  if now() >= goods_until and not job.goods_total then return false end
  local g = goods_record(id)
  if not g or not (g.on or job.goods_total) then return false end
  job.goods_total = job.goods_total or g.total + dollars
  g.total = math.max(g.total, job.goods_total)
  return (pcall(msix.store.set, "goods:" .. id, g))
end
do
  local allow = {allow = type(cfg.goods_resources) == "table" and cfg.goods_resources or {}}
  -- A pawn shop is open for the next minute and a half. False: this server hands no goods over.
  msix.exports.define("goods_open", function()
    if not enabled or next(GOODS_KINDS) == nil then return false end
    goods_until = now() + 90000
    return true
  end, allow)
  -- {on, total} of a character; with `on` given, their choice from now on.
  msix.exports.define("goods", function(character_id, on)
    local g = type(character_id) == "string" and character_id ~= "" and goods_record(character_id) or nil
    if not g then error("unavailable: goods", 0) end
    if type(on) == "boolean" and on ~= g.on then
      g.on = on
      msix.store.set("goods:" .. character_id, g)
    end
    return g
  end, allow)
end

-- A cut the economy could not take (a full disk, a write that took too long) is tried again with the same request key, so it is
-- paid once whatever the first try did: every 10 s for ten minutes. It is written down before the first try (store
-- "owed:<character>:<robbery>") and removed once paid: after a restart it is paid when the player is back.
local owed = {}  -- store key -> {q, tries, session}
local function pay_owed()
  for key, o in pairs(owed) do
    o.tries = o.tries + 1
    local ok, err = pcall(msix.economy.grant, o.q)
    if ok then
      pcall(msix.store.delete, key)
      msix.log.info("robbery paid late:", o.q.request_key, o.q.amount // 100)
      if players[o.session] and players[o.session].character_id == o.q.character_id then notify(o.session, "Your cut arrived: ~g~+" .. money(o.q.amount // 100) .. "~s~") end
    elseif o.tries >= 60 then msix.log.error("robbery cut still not paid (tried again at the next login):", o.q.request_key, o.q.amount // 100, err) end
    if ok or o.tries >= 60 then owed[key] = nil end
  end
end
-- At login: cuts still owed, and a robbery a restart ended ("running:<character>", written when the player joins a crew;
-- it stays when the connection is lost, which may be the server stopping).
local function welcome_back(session, id)
  local ok, list = pcall(msix.store.keys, {prefix = "owed:" .. id .. ":"})
  local any = false
  for _, key in ipairs(ok and type(list) == "table" and list.keys or {}) do
    local got, q = pcall(msix.store.get, key)
    if got and type(q) == "table" and q.character_id == id then
      if owed[key] then owed[key].session = session else owed[key] = {q = q, tries = 0, session = session} end
      any = true
    end
  end
  if any then msix.timer.after(5000, pay_owed) end
  local got, v = pcall(msix.store.get, "running:" .. id)
  if not got or type(v) ~= "table" then return end
  pcall(msix.store.delete, "running:" .. id)
  if v.boot == boot then return end
  msix.timer.after(5000, function()
    if players[session] and players[session].character_id == id then
      notify(session, "Your ~y~robbery~s~ ended without a cut: the server restarted")
    end
  end)
end
-- Cuts under way: one a turn (a payment is several writes), and still here after a call that the server cut off (its time
-- limit), so the tick goes on with it. Every step can run again without paying twice.
local paying = {}
local turn_used = false  -- this turn paid somebody already
local function pay_step(job)
  turn_used = true
  local r, m, how, t = job.r, job.m, job.how, now()
  job.at, job.tries = t + tick_ms, job.tries + 1
  local key, note_key = "robbery:" .. r.id .. ":" .. m.character_id, "owed:" .. m.character_id .. ":" .. r.id
  local claim_key = "claim:" .. r.id .. ":" .. m.account
  if job.tries > 20 then  -- nothing of this may hold up the others; a cut written down is still paid (owed)
    msix.log.error("robbery pay given up:", r.id, m.character_id)
    table.remove(paying, 1)
    return clear_ui(m.session)
  end
  if job.cash == nil then
    local got, by = pcall(msix.store.get, claim_key)
    -- Nobody's yet, or written by a call of this job that was cut off.
    if got and (by == nil or job.asked and by == m.character_id) then job.cash, job.rp = job.share, r.place.kind.rp
    else job.cash, job.rp, job.note = 0, 0, "already paid" end
  end
  local cash, rp, note = job.cash, job.rp, job.note
  -- 2026-12-18: no daily limit on robberies. What bounds them: each place's cooldown (cooldown_s, for everyone),
  -- each account's player_cooldown_s, max_take per robbery for the whole crew, and one claim per robbery and account.
  -- As goods instead of cash, when the player chose that and somebody buys them (online.underworld): `job` makes it
  -- once, and only when the store took it is the cash not paid.
  local goods = 0
  if job.goods == nil then
    job.goods = cash > 0 and GOODS_KINDS[r.place.kind.name] ~= nil and hand_goods(m.character_id, cash, job) or false
  end
  if job.goods then goods, cash = cash, 0 end
  local q = cash > 0 and {character_id = m.character_id, currency = CURRENCY, kind = "cash", amount = cash * 100, reason = "robbery " .. r.place.id, request_key = key} or nil
  -- The claim and what is owed in one write: there is never a claim whose cut nobody wrote down.
  if not job.written and not note then
    job.asked = true
    if q then owed[note_key] = owed[note_key] or {q = q, tries = 0, session = m.session} end
    local ok, err
    if q then ok, err = pcall(msix.store.set_many, {[claim_key] = m.character_id, [note_key] = q})
    else ok, err = pcall(msix.store.set, claim_key, m.character_id, {ttl_s = 7 * 86400}) end
    if not ok then msix.log.warn("robbery cut not written down:", r.id, m.character_id, err) end
    job.written = true
  end
  if q then
    not_running(m)
    local ok, err = pcall(msix.economy.grant, q)
    if ok then
      owed[note_key] = nil
      pcall(msix.store.delete, note_key)
      pcall(msix.store.set, claim_key, m.character_id, {ttl_s = 7 * 86400})  -- needed no longer than that
    else
      msix.log.warn("robbery pay failed:", r.id, m.character_id, err)
      cash, note = 0, "the payment failed"
    end
  end
  not_running(m)
  if rp > 0 then
    local ok, res = pcall(msix.resources.call, "online.progression", "grant", m.character_id, rp, "robbery " .. r.place.kind.name, msix.resource.id, key)
    if not ok then msix.log.warn("robbery RP failed:", r.id, m.character_id, res); rp = 0
    elseif type(res) == "table" then rp = math.tointeger(res.awarded or res.gained) or 0 end  -- 0 off an official realm
  end
  table.remove(paying, 1)
  msix.log.info("robbery paid:", r.id, m.character_id, cash, rp, how)
  clear_ui(m.session)
  send(m.session, "online.robbery.ended", {robbery_id = r.id, place = r.place.id, result = "escaped", cash = cash, rp = rp, reason = note or how,
                                             goods = goods > 0 and goods or nil})
  local parts = {}
  if cash > 0 then parts[#parts + 1] = "~g~+" .. money(cash) .. "~s~" end
  if goods > 0 then parts[#parts + 1] = "~y~jewellery worth " .. money(goods) .. "~s~" end
  if rp > 0 then parts[#parts + 1] = "~b~+" .. rp .. " RP~s~" end
  notify(m.session, "Got away with your cut" .. (#parts > 0 and ("  " .. table.concat(parts, "  ")) or "") .. (note and (" (" .. note .. ")") or ""))
  for _, o in ipairs(members_in(r)) do notify(o.session, "~y~" .. m.name .. "~s~ got away") end
end
local function pay(r, m, how)
  if not alive(m) then return out(r, m, "dead", "~r~You are down~s~: no cut") end
  m.status = "paid"
  r.paid_any = true
  crew_of[m.session] = nil
  if m.claimed then m.claimed = nil; claim(m.session, 0) end
  paying[#paying + 1] = {r = r, m = m, how = how, share = r.share, at = 0, tries = 0}
  if #paying == 1 and not turn_used then pay_step(paying[1]) end
end

-- Stars for a player inside the place (crew or bystander): the kind's level, through the server's wanted path.
local function give_stars(r, session)
  if r.starred[session] then return end
  r.starred[session] = true
  if r.place.kind.wanted_level <= 0 then return end  -- the game's own stars (the robber's game reports them)
  if sites.raise_wanted(session, r.place.kind.wanted_level, "robbery") and r.members[session] then
    r.members[session].wanted_asked = true
  end
end

local function add_member(r, s, t)
  local o = players[s]
  if r.members[s] or crew_of[s] or r.accounts[o.account] then return false end
  if cooldown_left("cd:" .. o.account) > 0 then
    notify(s, "You sit this robbery out: you are lying low after your last one")
    return false
  end
  if in_activity(s) then return false end
  r.members[s] = {session = s, character_id = o.character_id, account = o.account, name = o.name, status = "in", pose = pose(s), pose_t = t,
                  bank = bank_of(s), fixtures = r.place.kind.fixtures and world.client(s), credits = {}, pending = {}}
  r.order[#r.order + 1] = s
  r.accounts[o.account] = true
  crew_of[s] = r.id
  set_cooldown("cd:" .. o.account, player_cooldown_s)
  pcall(msix.store.set, "running:" .. o.character_id, {boot = boot}, {ttl_s = 30 * 86400})
  objective(s, "Robbery at " .. r.place.name .. ": grab the cash", r.place.at)
  return true
end

local function begin_escape(r, t)
  local crew = members_in(r)
  if r.take <= 0 or #crew == 0 then
    for _, m in ipairs(crew) do
      m.status, m.reason = "out", "nothing taken"
      not_running(m)
      crew_of[m.session] = nil
      clear_ui(m.session)
      send(m.session, "online.robbery.ended", {robbery_id = r.id, place = r.place.id, result = "empty", cash = 0, rp = 0, reason = "nothing taken"})
      notify(m.session, "Robbery over: nothing was taken")
    end
    return close(r, "empty")
  end
  r.phase, r.phase_at = "escape", t
  r.split = #crew  -- a rise still on its way (rise_grace_s) raises the take: the share is take / split again
  r.share = math.floor(r.take / r.split)
  for _, m in ipairs(crew) do
    objective(m.session, "Escape: get away and lose the cops")
    notify(m.session, string.format("The take: %s, your cut %s. Lose the cops!", money(r.take), money(r.share)))
  end
  broadcast(r, "escape")
end

local function hud(r, t)
  local crew = members_in(r)
  local left = r.phase == "active" and (r.started + active_timeout_ms - t) or (r.phase_at + escape_timeout_ms - t)
  for _, m in ipairs(crew) do
    send(m.session, "online.robbery.state", {robbery_id = r.id, place = r.place.id, kind = r.place.kind.name,
                                             site = r.site or 0, phase = r.phase, take = math.floor(r.take),
                                             max_take = r.place.kind.max_take, seconds_left = math.max(0, math.ceil(left / 1000)),
                                             crew = #crew, share = r.share or 0, x = r.place.at.x, y = r.place.at.y, z = r.place.at.z,
                                             member = true})
  end
end

local function step(r, t)
  local p = r.place
  if r.phase == "active" then clerk_hands_up(r) end
  for _, m in ipairs(members_in(r)) do
    local at = pose(m.session)
    if instance_of(m.session) ~= r.instance then
      out(r, m, "left the session")
    elseif at then
      m.pose, m.pose_t = at, t
    end
    -- Rises that found no fixture report of the member's within fixture_window_s are not counted (0.2.43 final review).
    if m.status == "in" and m.fixtures then
      local keep = {}
      for _, p in ipairs(m.pending) do
        if t - p.t <= fixture_window_ms then keep[#keep + 1] = p
        else msix.log.info("robbery take:", r.id, m.character_id, "rise", p.rise, "not counted: no fixture report of theirs at the place") end
      end
      m.pending = keep
      local live = {}
      for _, c in ipairs(m.credits) do
        if t - c.t <= fixture_window_ms then live[#live + 1] = c else c.listed = false end
      end
      m.credits = live
    end
    -- BuckMe (see bank_of): a fall is a withdrawal, never loot.
    local b = m.status == "in" and bank_of(m.session) or nil
    -- Only while their rises can still count (inside, or just after): a BuckMe payment on the run never costs the take.
    local counting = m.inside_at ~= nil and t - m.inside_at <= rise_grace_ms + 5000
    if b and m.bank and b < m.bank and counting then
      local fall = m.bank - b
      local back = math.min(fall, m.added or 0)
      if back > 0 and not r.paid_any then
        r.take, m.added = r.take - back, m.added - back
        local legacy_back = math.min(back, m.legacy_added or 0)
        r.legacy, m.legacy_added = math.max(0, (r.legacy or 0) - legacy_back), (m.legacy_added or 0) - legacy_back
        if r.split then r.share = math.floor(r.take / r.split) end
        msix.log.info("robbery take:", r.id, m.character_id, "BuckMe fell", fall, "taken back", back, "take", r.take)
      end
      if fall > back then m.withdrawn, m.withdrawn_at = (m.withdrawn or 0) + fall - back, t end
    end
    if b then m.bank = b end
  end
  if #members_in(r) == 0 then return maybe_close(r) end

  if r.phase == "active" then
    -- Late arrivals within the join window: crew (and stars), as are bystanders' stars.
    if t - r.started <= join_window_ms then
      for _, s in ipairs(sorted_sessions()) do
        if not r.starred[s] and instance_of(s) == r.instance and within(pose(s), p.at, p.radius) then
          if add_member(r, s, t) then
            notify(s, "~r~You joined the robbery~s~ at " .. p.name)
            for _, o in ipairs(members_in(r)) do if o.session ~= s then notify(o.session, "~y~" .. players[s].name .. "~s~ joined the crew") end end
          end
          give_stars(r, s)
        end
      end
    end
    -- Inside: the take is theirs to grab. Their wallet rises go to the take, never to NPC loot (claim), until
    -- rise_grace_s after they last were inside.
    local n = 0
    for _, m in ipairs(members_in(r)) do
      if inside(p, m.pose) then
        n = n + 1
        m.inside_at = t
        r.inside_at = t
        claim(m.session, CLAIM_MS)
        m.claimed = true
      end
    end
    -- Nobody inside: the escape. With nothing taken yet, a grab still on its way gets rise_grace_s first.
    local waited = r.take > 0 or t - (r.inside_at or r.started) >= rise_grace_ms
    if (n == 0 and waited) or t - r.started >= active_timeout_ms then begin_escape(r, t) end
  elseif r.phase == "escape" then
    for _, m in ipairs(members_in(r)) do
      local at = m.pose
      if t - r.phase_at >= escape_timeout_ms then
        out(r, m, "too slow", "~r~You did not get away in time~s~: no cut")
      elseif at and flat(at, p.at) > escape_radius then
        m.outside_since = m.outside_since or t
        -- Stars lost, and lost for escape_confirm_s (the game's own bust clears them too: the wait gives its arrest,
        -- respawn or death time to be heard).
        local stars_ok = m.had_stars and (m.stars or 0) == 0 and m.cleared_at ~= nil and t - m.cleared_at >= escape_confirm_ms
        local no_stars = not m.had_stars and (not m.wanted_asked or t - r.started >= wanted_grace_ms)
        if stars_ok then pay(r, m, "lost the cops")
        elseif no_stars and t - m.outside_since >= no_wanted_escape_ms then pay(r, m, "got away") end
      else
        m.outside_since = nil
      end
    end
  end
  if not r.closed then maybe_close(r) end
end

-- The take: what the game's own pickup gave, as it comes, never above the kind's max_take for the whole crew (an
-- anti-cheat ceiling). A rise after the escape began (still on its way) raises every share.
-- 0.2.43 follow-up: robberies must never pay $0 because the fixture props (from research, not yet checked in game)
-- are missed. A member whose game reports fixtures is held to them only once one of theirs was accepted at this robbery;
-- until then their rises count the old way, up to the kind's legacy_max_take for the robbery (the fallback older clients
-- get), and each is logged "robbery_fixture missing, fallback" so the test shows which places need props added.
local function gated(m) return m.fixtures and m.fixture_seen == true end

local function add_take(r, m, rise, why)
  local t = now()
  if m.withdrawn and m.withdrawn > 0 and t - (m.withdrawn_at or 0) <= WITHDRAW_MS then  -- BuckMe fell just before
    local d = math.min(rise, m.withdrawn)
    rise, m.withdrawn = rise - d, m.withdrawn - d
    msix.log.info("robbery take:", r.id, m.character_id, "a BuckMe withdrawal of", d, "is not loot")
  end
  local room = math.max(0, r.place.kind.max_take - r.take)
  -- A member whose game reports no fixtures: today's way, up to legacy_max_take for the whole robbery.
  if not gated(m) then room = math.min(room, math.max(0, r.place.kind.legacy_max_take - (r.legacy or 0))) end
  local add = math.min(rise, room)
  r.take = r.take + add
  if not gated(m) then r.legacy, m.legacy_added = (r.legacy or 0) + add, (m.legacy_added or 0) + add end
  m.added = (m.added or 0) + add
  if r.split then r.share = math.floor(r.take / r.split) end
  msix.log.info("robbery take:", r.id, m.character_id, "rise", rise, "counted", add, "take", r.take, why)
  if add > 0 then
    for _, o in ipairs(members_in(r)) do
      notify(o.session, string.format("~g~+%s~s~ in the bag (%s of %s): yours once you lose the cops", money(add), money(r.take), money(r.place.kind.max_take)))
    end
  end
  return add
end
-- 0.2.43 final review: a fixture-reporting member's rises (pending) against its own fixture reports at the place
-- (credits: one per fixture, fixture_max[kind] each), within fixture_window_s of each other in either order.
local function settle_take(r, m)
  if r.paid_any then m.pending = {}; return end
  local keep = {}
  for _, p in ipairs(m.pending) do
    for _, c in ipairs(m.credits) do
      if p.rise <= 0 then break end
      if c.left > 0 and math.abs(p.t - c.t) <= fixture_window_ms then
        local use = math.min(p.rise, c.left)
        c.left, p.rise = c.left - use, p.rise - use
        add_take(r, m, use, (p.why ~= "" and (p.why .. ", ") or "") .. "a " .. c.kind .. " of theirs")
      end
    end
    if p.rise > 0 then keep[#keep + 1] = p end
  end
  m.pending = keep
end
local function fixture_key(f)
  return string.format("%s:%s:%d:%d:%d", f.kind, f.model or "", math.floor(f.x * 2 + 0.5), math.floor(f.y * 2 + 0.5), math.floor(f.z * 2 + 0.5))
end
-- The fixture lies at the robbery's place: the game's site hash when it has one, else within the place.
local function fixture_at(r, f)
  if r.site then return f.site == r.site end
  return inside(r.place, f)
end
local function add_credit(r, m, f)
  local key = fixture_key(f)
  r.credited = r.credited or {}
  local c = r.credited[key]
  if c then  -- the same fixture again (a case broken, then looted): its window moves on, never a second ceiling
    if c.session == m.session then c.t = math.max(c.t, f.t) end
    if c.session == m.session and not c.listed then m.credits[#m.credits + 1] = c; c.listed = true end
    return
  end
  c = {session = m.session, kind = f.kind, t = f.t, left = fixture_max[f.kind] or 0, listed = true}
  r.credited[key] = c
  m.credits[#m.credits + 1] = c
  m.fixture_seen = true  -- from now on this member's rises need their own fixture reports (gated)
end
-- A rise of a fixture-reporting member with no fixture of theirs accepted at this robbery yet: the fallback.
local function fallback_take(r, m, rise, why)
  msix.log.info("robbery_fixture missing, fallback:", r.id, r.place.id, r.place.kind.name,
                string.format("site %08x", r.site or 0), m.character_id, "rise", rise)
  return add_take(r, m, rise, (why ~= "" and (why .. ", ") or "") .. "fallback: no fixture of theirs reported yet")
end

-- Rises of players in no robbery, for pre_start_s: the game can pay the till a moment before the server hears that the
-- robbery started (the robbing flag and the wallet are reported separately, each at most once a second).
local recent = {}  -- session -> {{t, rise, at}, ...}
local function remember(session, rise, at, t)
  local list = recent[session] or {}
  local keep = {}
  for _, e in ipairs(list) do if t - e.t <= pre_start_ms then keep[#keep + 1] = e end end
  if #keep < 50 then keep[#keep + 1] = {t = t, rise = rise, at = at} end
  recent[session] = keep
end
local recent_fixtures = {}  -- session -> {{t, kind, model, site, x, y, z}, ...}: fixture reports of players in no robbery
local function remember_fixture(session, f)
  local keep = {}
  for _, e in ipairs(recent_fixtures[session] or {}) do if f.t - e.t <= pre_start_ms then keep[#keep + 1] = e end end
  if #keep < 50 then keep[#keep + 1] = f end
  recent_fixtures[session] = keep
end

-- ---- proof of a robbery (0.2.43 r4) ----------------------------------------------------------------------------------
-- Test 2026-12-18: stealing a parked car at the Vice Dock marina spawn started "Robbery at Store". The game names
-- a robbery site there (CDEF04F3: outdoors, no robbable interior within 150 m in the game's data); its first report
-- (flags 0, outside any interior) was learned as a store with a 12 m radius, and the car theft's stars inside that radius
-- started a robbery. Stars are any crime's. So a player's own stars start a robbery only with evidence that it is one:
--   flag      their game's robbing flag (site_robbing_bits) at the place's site, in a report within evidence_s;
--   interior  their game stands them in one of the game's robbable interiors (places_table.lua: a bank, a jewellery
--             store, a store, a gas station, a liquor store) at the place's site, in a report within evidence_s;
--   grab      a till, case, safe or trolley of the place their game was first to loot (sixm.robbery.fixture: a model
--             of the robbery catalogue, server-checked within reach) AND a rise of their wallet (the pickup's value, above
--             $0) within fixture_window_s of it, both within pre_start_s. Not "loot": its catalogue has the game's common
--             cash piles (prop_am_com_cash_pile_*), which lie in parked cars too (the marina's 835467D409DEC45F).
-- No vehicle, no prop off the catalogue, nothing worth $0 and no outdoor site alone is ever evidence.
local GRAB_KINDS = {till = true, case = true, safe = true, trolley = true}
local last_report = {}  -- session -> {t, site, flags, interior}: the game module's last "rob-site"
local function proof(session, place, t)
  local rep = last_report[session]
  if rep and t - rep.t <= evidence_ms and (not place.robbery_site or rep.site == place.robbery_site) then
    if robbing_flag(rep.flags) then return "flag" end
    if rep.interior and rep.interior ~= 0 and PLACES_TABLE[rep.interior] then return "interior" end
  end
  for _, f in ipairs(recent_fixtures[session] or {}) do
    local here = place.robbery_site and f.site == place.robbery_site or (not place.robbery_site and inside(place, f))
    if here and GRAB_KINDS[f.kind] and t - f.t <= pre_start_ms then
      for _, e in ipairs(recent[session] or {}) do
        if e.rise > 0 and t - e.t <= pre_start_ms and math.abs(e.t - f.t) <= fixture_window_ms then return "grab" end
      end
    end
  end
  return nil
end

-- A robbery starts at `place` by `session` (its own crime there, or its game's robbery-site report).
local function start(place, session, how, site)
  if by_place[place.id] or crew_of[session] then return nil end
  if cooldown_left("placecd:" .. place.id) > 0 then return nil end
  local inst = instance_of(session)
  local t = now()
  serial = serial + 1
  local r = {id = boot .. "-" .. serial, place = place, instance = inst, phase = "active", started = t, phase_at = t,
             take = 0, members = {}, order = {}, accounts = {}, starred = {}, how = how,
             site = place.robbery_site or site}  -- the game's site hash: every nearby game sounds its alarm
  -- The starter first (lying low after their last robbery, they get no cut), then everyone of the session inside.
  add_member(r, session, t)
  for _, s in ipairs(sorted_sessions()) do
    if s ~= session and instance_of(s) == inst and within(pose(s), place.at, place.radius) then add_member(r, s, t) end
  end
  if #r.order == 0 then return nil end
  set_cooldown("placecd:" .. place.id, place.kind.cooldown_s)
  -- The place stays robbed for everyone until its cooldown ends (then world.after_robbery puts it back): a minute of slack.
  if r.site then world.hold(r.site, place.kind.cooldown_s + 60) end
  robberies[r.id], by_place[place.id] = r, r.id
  -- The crew's pickups just before the start, inside the place (where the server had them then).
  for _, s in ipairs(r.order) do
    local m = r.members[s]
    if m.fixtures then  -- 0.2.43 final review: matched against the member's own fixture reports there
      for _, f in ipairs(recent_fixtures[s] or {}) do if t - f.t <= pre_start_ms and fixture_at(r, f) then add_credit(r, m, f) end end
      for _, e in ipairs(recent[s] or {}) do
        if t - e.t <= pre_start_ms and inside(place, e.at) then
          if gated(m) then m.pending[#m.pending + 1] = {t = e.t, rise = e.rise, why = "before the start"}
          else fallback_take(r, m, e.rise, "before the start") end
        end
      end
      settle_take(r, m)
    else
      for _, e in ipairs(recent[s] or {}) do
        if t - e.t <= pre_start_ms and inside(place, e.at) then add_take(r, m, e.rise, "before the start") end
      end
    end
    recent[s], recent_fixtures[s] = nil, nil
    if inside(place, m.pose) then m.inside_at, r.inside_at, m.claimed = t, t, true; claim(s, CLAIM_MS) end
  end
  for _, s in ipairs(sorted_sessions()) do
    if instance_of(s) == inst and within(pose(s), place.at, place.radius) then
      give_stars(r, s)
      if not r.members[s] then notify(s, "~r~A robbery~s~ is under way around you" .. (place.kind.wanted_level > 0 and ": the police want everyone inside" or "")) end
    end
  end
  if place.npc_site ~= "" then
    sites.set_state(place.npc_site, roles_hands_up, "hands_up")
    sites.set_state(place.npc_site, roles_cower, "cower")
  end
  clerk_hands_up(r)
  local names = {}
  for _, s in ipairs(r.order) do names[#names + 1] = players[s].name end
  for _, s in ipairs(r.order) do
    notify(s, "~r~Robbery~s~ at " .. place.name .. " (crew: " .. table.concat(names, ", ") .. ")")
  end
  broadcast(r, "active", "~r~Robbery~s~ at " .. place.name)
  hud(r, t)
  event("online.robbery.started", r, {how = how, level = place.kind.wanted_level})
  msix.log.info("robbery:", r.id, "started at", place.id, "by", players[session].character_id, how, "crew", #r.order)
  return r
end

local function status(session)
  local rid = crew_of[session]
  local r = rid and robberies[rid]
  if r then
    return string.format("%s: %s, take %s of %s, crew %d", r.place.name, r.phase, money(r.take), money(r.place.kind.max_take), #members_in(r))
  end
  if #place_order == 0 then return "No robbery has been seen on this server yet: rob a store and the server learns it" end
  local lines = {}
  for _, id in ipairs(place_order) do
    local p = places[id]
    local left = cooldown_left("placecd:" .. id)
    lines[#lines + 1] = p.name .. (by_place[id] and " (being robbed)" or left > 0 and (" (cooldown " .. minutes(left) .. " min)") or "")
  end
  local mine = players[session] and cooldown_left("cd:" .. players[session].account) or 0
  if mine > 0 then lines[#lines + 1] = "You: lie low " .. minutes(mine) .. " more min" end
  return table.concat(lines, "; ")
end

msix.commands.register("rob", "rob <session> [status|leave|here]: shared robberies (SixM Online)", function(args)
  local session, sub = args[1], args[2] or "status"
  if sub == "here" then  -- staff debug only (places are learned from the game: nothing to measure by hand)
    local ok, st = pcall(msix.players.status, {session = session})
    if not (ok and type(st) == "table" and staff_roles[st.role or ""]) then error("forbidden: /rob here is a staff debug tool", 0) end
    local p = session and pose(session)
    if not p then error("not_found: the server has no position for you yet", 0) end
    return string.format("x = %.1f, y = %.1f, z = %.1f", p.x, p.y, p.z)
  end
  if not enabled then error("off: robberies are off on this server", 0) end
  if not session or not players[session] then error("no_character: choose a character first", 0) end
  if sub == "status" then return status(session) end
  local t = now()
  if last_cmd[session] and t - last_cmd[session] < command_gap_ms then error("too_fast: wait a moment", 0) end
  last_cmd[session] = t
  if sub == "leave" then
    local r = crew_of[session] and robberies[crew_of[session]]
    if not r then error("not_found: you are not in a robbery", 0) end
    out(r, r.members[session], "left the crew", "You left the crew: no cut")
    maybe_close(r)
    return "left"
  end
  error("invalid: rob [status|leave|here]", 0)
end)

-- The game module's robbery-site report: rob-site <session> <site hash hex> <flags hex> (ROBBERIES.md). The flags are
-- the player's _HAS_PED_ROBBERY_SITE_FLAG bits at that site; any of site_robbing_bits means they are robbing it. A site
-- no place names is learned (see "learned places" above) where the server has the player.
local learn_last = {}  -- session -> ms of the last site learned for them
local function store_place(place)
  pcall(msix.store.set, string.format("site:%08x", place.robbery_site), {x = place.at.x, y = place.at.y, z = place.at.z,
        kind = place.kind.name, kind_by = place.kind_by, name = place.name, reports = place.reports})
end
local function learn(session, site, p, t, interior)
  if #index >= max_learned or not sane(p) or (instance_of(session) or ""):sub(1, 5) == "home:" then return nil end
  if place_at(p, instance_of(session)) then return nil end  -- inside a place already: that place is the robbery
  if learn_last[session] and t - learn_last[session] < learn_gap_ms then return nil end
  local hour = os.time() // 3600
  if hour ~= learn_hour then learn_hour, learn_count = hour, 0 end
  if learn_count >= learn_per_hour then return nil end
  learn_last[session] = t
  learn_count = learn_count + 1
  local at = {x = math.floor(p.x * 10) / 10, y = math.floor(p.y * 10) / 10, z = math.floor(p.z * 10) / 10}
  local kind, name, by = kind_for(site, p, interior)
  local place = learned_place(site, at, kind, 1, name, by)
  index[#index + 1] = site
  store_place(place)
  pcall(msix.store.set, "sites", index)
  msix.log.info(string.format("online.robberies: learned game robbery site %08x (%s, %s by %s, interior %08x) at %.1f, %.1f, %.1f", site,
                              place.name, place.kind.name, place.kind_by, interior or 0, at.x, at.y, at.z))
  return place
end
-- A learned place's centre settles on the average of its first SETTLE_REPORTS reports (each from the server's pose).
local function settle(place, p)
  if not place.learned or place.reports >= SETTLE_REPORTS or not sane(p) then return end
  local n = place.reports + 1
  place.at = {x = place.at.x + (p.x - place.at.x) / n, y = place.at.y + (p.y - place.at.y) / n, z = place.at.z + (p.z - place.at.z) / n}
  place.reports = n
  if n % 5 == 0 or n == SETTLE_REPORTS then store_place(place) end
end
-- A learned place's kind from stronger evidence than it had (a report naming the interior after one from the street; a
-- place learned before 0.2.43's kinds as default_kind). Never while it is being robbed.
local function rekind(place, site, p, interior)
  if not place.learned or by_place[place.id] then return end
  local kind, name, by = kind_for(site, p, interior)
  if EVIDENCE[by] <= EVIDENCE[place.kind_by or "default"] then return end
  local was = place.kind.name
  place.kind, place.kind_by, place.radius = kind, by, kind_radius(kind)
  if name then place.name = name elseif place.name == kind_title(kinds[was] or default_kind) then place.name = kind_title(kind) end
  store_place(place)
  msix.log.info(string.format("online.robberies: site %08x is a %s (%s, by %s; was %s)", site, kind.name, place.name, by, was))
end
msix.commands.register("rob-site", "rob-site <session> <site hex> <flags hex> [<interior hex>]: the game's robbery site (game module)", function(args)
  local session = args[1]
  if not enabled then return "off" end
  if not session or not players[session] then error("no_character: choose a character first", 0) end
  local site, flags = site_hash(args[2] or ""), site_hash(args[3] or "")
  -- The interior the player stands in (0.2.43 robbery earnings; an older game module sends none).
  local interior = args[4] ~= nil and site_hash(args[4]) or nil
  if not site or not flags or (args[4] ~= nil and not interior) then error("invalid: rob-site <site hex> <flags hex> [<interior hex>]", 0) end
  local t = now()
  -- The player's latest state for proof() (0.2.43 r4), before the rate limit: a quick change is never lost.
  last_report[session] = {t = t, site = site, flags = flags, interior = interior}
  if last_cmd["report:" .. session] and t - last_cmd["report:" .. session] < 250 then return "seen" end
  last_cmd["report:" .. session] = t
  local p = pose(session)
  if not on_map(p) then return "no position" end
  local robbing = robbing_flag(flags)
  local place
  for _, id in ipairs(place_order) do if places[id].robbery_site == site and not places[id].learned then place = places[id] end end
  place = place or learned[site]
  if place and not within(p, place.at, place.radius + 30) then return "not near " .. place.id end  -- the server's pose decides
  if place then settle(place, p); rekind(place, site, p, interior)
  else place = place_at(p, instance_of(session)) or learn(session, site, p, t, interior) end
  if not place or not robbing then return "seen" end
  if last_cmd["site:" .. session] and t - last_cmd["site:" .. session] < 1000 then return "seen" end
  last_cmd["site:" .. session] = t
  local r = start(place, session, "site", site)
  return r and ("robbery " .. r.id) or "seen"
end)

local function find_member(session, character_id)
  for _, r in pairs(robberies) do
    for _, s in ipairs(r.order) do
      local m = r.members[s]
      if m.status == "in" and (s == session or (character_id and m.character_id == character_id)) then return r, m end
    end
  end
end

msix.exports.define("robberies", function()
  local list = {}
  for _, r in pairs(robberies) do
    list[#list + 1] = {robbery_id = r.id, place = r.place.id, kind = r.place.kind.name, phase = r.phase, take = math.floor(r.take),
                       crew = #members_in(r)}
  end
  return list
end)

-- The places worth driving to on the whole map (0.2.47): map_kinds, by default banks and jewellery stores. The small shops
-- are left out: 65 more icons, and the game marks its shops itself. The table names a building once per floor: one icon
-- each. A game before 0.2.47 does not know the kind and shows nothing, as before.
local map_marks = {}
do
  local want, seen, list = {}, {}, {}
  for _, k in ipairs(type(cfg.map_kinds) == "table" and cfg.map_kinds or {"bank", "jewelry"}) do want[k] = true end
  local function add(kind, p)
    if want[kind] then list[#list + 1] = {x = math.floor(p.x + 0.5), y = math.floor(p.y + 0.5), z = math.floor(p.z + 0.5)} end
  end
  for _, id in ipairs(place_order) do if not places[id].learned then add(places[id].kind.name, places[id].at) end end
  local own = #list
  for _, p in pairs(PLACES_TABLE) do if kinds[p.kind] then add(p.kind, p) end end
  local rest = table.move(list, own + 1, #list, 1, {})
  table.sort(rest, function(a, b) if a.x ~= b.x then return a.x < b.x elseif a.y ~= b.y then return a.y < b.y end return a.z < b.z end)
  for n = 1, #list do
    local p = n <= own and list[n] or rest[n - own]
    local double = false
    for _, q in ipairs(seen) do if (p.x - q.x) ^ 2 + (p.y - q.y) ^ 2 < 20 ^ 2 then double = true; break end end
    -- 60: what one message carries (4 KB).
    if not double and #map_marks < 60 then
      seen[#seen + 1] = p
      map_marks[#map_marks + 1] = {id = "r" .. #seen, kind = "robbery", x = p.x, y = p.y, z = p.z}
    end
  end
end

if enabled then
  msix.on("session.character_activated", function(e)
    if type(e) ~= "table" or not e.session or not e.character_id then return end
    local ok, info = pcall(msix.session.get, {session = e.session})
    info = ok and type(info) == "table" and info or {}
    players[e.session] = {character_id = e.character_id, name = info.display_name or "A player",
                          account = info.account_id and tostring(info.account_id) or ("character:" .. tostring(e.character_id))}
    -- The game module reads robbery sites and sounds other players' alarms only while this is on (robbery_host.inl).
    send(e.session, "online.robbery.config", {enabled = true})
    if #map_marks > 0 then send(e.session, "online.blips", {layer = "robberies", blips = map_marks}) end
    welcome_back(e.session, e.character_id)
  end)
  local function gone(e)
    if type(e) ~= "table" or not e.session then return end
    local r, m = find_member(e.session)
    if r then out(r, m, "left the server"); maybe_close(r) end
    players[e.session], last_cmd[e.session], last_cmd["site:" .. e.session] = nil, nil, nil
    last_cmd["report:" .. e.session], learn_last[e.session], recent[e.session] = nil, nil, nil
    recent_fixtures[e.session], last_report[e.session] = nil, nil
  end
  msix.on("session.character_deactivated", gone)
  msix.on("session.suspended", gone)
  msix.on("session.closed", gone)
  msix.on("gameplay.player.died", function(e)
    if type(e) ~= "table" then return end
    local r, m = find_member(e.session, e.character_id)
    if r then out(r, m, "died", "~r~You died~s~: no cut"); maybe_close(r) end
  end)
  -- A respawn forfeits the cut (a death came first). 0.2.43 r3 (no anti-cheat that can ever hurt a legit
  -- player): sixm.player.teleported does not; its "moved" is a guess from positions, and a Wi-Fi blip while driving
  -- looked like one.
  msix.on("gameplay.player.respawned", function(e)
    if type(e) ~= "table" then return end
    local r, m = find_member(e.session, e.character_id)
    if r then out(r, m, "respawned", "~r~Busted or down~s~: no cut"); maybe_close(r) end
  end)
  for _, name in ipairs(sites.ARREST_EVENTS) do
    msix.on(name, function(e)
      if type(e) ~= "table" then return end
      local r, m = find_member(e.session, e.character_id)
      if r then out(r, m, "arrested", "~r~Busted~s~: no cut"); maybe_close(r) end
    end)
  end
  -- Stars: a member's level (escape), and a player's own crime inside a place starts its robbery when there is proof
  -- of one (0.2.43 r4: a car stolen next to an outdoor robbery site gives stars too).
  msix.on("sixm.wanted.changed", function(e)
    if type(e) ~= "table" or type(e.session) ~= "string" then return end
    local level, was = math.tointeger(e.level) or 0, math.tointeger(e.was) or 0
    local r, m = find_member(e.session, e.character_id)
    if r then
      if level == 0 and e.reason == "death" then out(r, m, "died", "~r~You died~s~: no cut"); return maybe_close(r) end
      -- The server's police caught them (its stars end with reason "arrested"; sixm.police.arrested follows).
      if level == 0 and e.reason == "arrested" then out(r, m, "arrested", "~r~Busted~s~: no cut"); return maybe_close(r) end
      m.stars = level
      if level > 0 then m.had_stars = true; m.cleared_at = nil
      elseif m.had_stars and not m.cleared_at then m.cleared_at = now() end
      return
    end
    if e.source ~= "own" or level < start_min_level or level <= was or not players[e.session] then return end
    local place = place_at(pose(e.session), instance_of(e.session))
    if not place then return end
    local why = proof(e.session, place, now())
    if not why then
      msix.log.info(string.format("online.robberies: %s's stars at %s start no robbery: no robbing flag, robbable interior or grab there",
                                  players[e.session].character_id, place.id))
      return
    end
    if start(place, e.session, "wanted") then
      msix.log.info(string.format("online.robberies: %s's stars at %s: proof %s", players[e.session].character_id, place.id, why))
    end
  end)
  -- The till, a vault stack, a jewellery case: a rise of a crew member's game wallet (the server tells every rise it
  -- does not credit as NPC loot, and every rise of a member inside: claim) while the robbery runs, inside the place, or
  -- within rise_grace_s after the member was last inside (the report is at most about a second behind the grab), as
  -- long as nobody has been paid yet. A rise of a player in no robbery is remembered for pre_start_s.
  msix.on("sixm.wallet.rise", function(e)
    if type(e) ~= "table" or type(e.session) ~= "string" then return end
    local rise = math.tointeger(e.rise) or 0
    if rise <= 0 then return end
    local t = now()
    local r, m = find_member(e.session, e.character_id)
    if not r then
      if players[e.session] then remember(e.session, rise, pose(e.session), t) end
      return
    end
    local at = pose(m.session)
    local live = r.phase == "active" and inside(r.place, at)
    -- "claimed": the server routed it here because this member was inside moments before (its claim, CLAIM_MS): never
    -- dropped between the claim's end and rise_grace_s, so it is neither NPC loot nor lost.
    local late = not r.paid_any and (e.outcome == "claimed" or (m.inside_at ~= nil and t - m.inside_at <= rise_grace_ms))
    if not (live or late) then
      msix.log.info("robbery take:", r.id, m.character_id, "rise", rise, "not counted: outside the place")
      return
    end
    if gated(m) then  -- 0.2.43 final review: only with the member's own fixture report there (settle_take)
      m.pending[#m.pending + 1] = {t = t, rise = rise, why = live and "" or "just after leaving"}
      return settle_take(r, m)
    end
    if m.fixtures then return fallback_take(r, m, rise, live and "" or "just after leaving") end
    add_take(r, m, rise, live and "" or "just after leaving")
  end)
  -- The case, loot, till, safe or trolley a member's game was first to break or loot at the place (the shared robbery
  -- world's first-wins, server/robbery_world_service.hpp): a credit for that member's rises (settle_take).
  msix.on("sixm.robbery.fixture", function(e)
    if type(e) ~= "table" or type(e.session) ~= "string" or e.first ~= true or not fixture_max[e.kind or ""] then return end
    if ((math.tointeger(e.added) or 0) & LOOTED) == 0 then return end
    if type(e.x) ~= "number" or type(e.y) ~= "number" or type(e.z) ~= "number" then return end
    local f = {t = now(), kind = e.kind, model = tostring(e.model or ""), site = math.tointeger(e.site), x = e.x, y = e.y, z = e.z}
    local r, m = find_member(e.session)
    if not r then
      if players[e.session] then remember_fixture(e.session, f) end
      return
    end
    if not m.fixtures then return end
    if not fixture_at(r, f) then
      msix.log.info("robbery take:", r.id, m.character_id, "a", f.kind, "of another place: no credit")
      return
    end
    add_credit(r, m, f)
    settle_take(r, m)
  end)

  msix.timer.every(10000, pay_owed)
  local next_ui = 0
  msix.timer.every(tick_ms, function()
    local t = now()
    local ui_due = t >= next_ui
    if ui_due then next_ui = t + 1000 end
    turn_used = false
    if paying[1] and t >= paying[1].at then pay_step(paying[1]) end
    local ids = {}
    for id in pairs(robberies) do ids[#ids + 1] = id end
    table.sort(ids)
    for _, id in ipairs(ids) do
      local r = robberies[id]
      if r then
        step(r, t)
        if not r.closed and ui_due then hud(r, t) end
      end
    end
  end)
  -- The city page lists robberies under Jobs when it hears this.
  local function here() pcall(msix.emit, "online.robberies.here", {}) end
  msix.on("online.city.ready", here)
  here()
  if #place_order == 0 then msix.log.info("online.robberies: no place known yet: they are learned from the game's robbery sites") end
  msix.log.info("online.robberies: on,", #place_order, "places; shared sites", sites.available() and "available" or "not available",
                "; wanted setter", sites.wanted_available() and "available" or "not available")
end
