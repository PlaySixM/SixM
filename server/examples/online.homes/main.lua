-- online.homes: every SixM Online character has a home.
--   * a starter apartment, picked at random from config homes and saved with the character (characters.data "home")
--   * where the character starts: the server default (home_spawn_default; true on SixM Online: its apartment's door)
--     unless the player chose Start at Home on or off themselves (spawn_chosen). After a death it comes back at the same
--     door ([combat] respawn_home_first), except in a race or a mission (no home spawn while in an activity). With home spawn the server offers the doorstep
--     (msix.online.set_spawn); on the official server the home wins over the marina slots (server/home_spawn.hpp).
--   * the apartment's inside, where config confirms one (an interior with a measured inside point; on a test server
--     try_unmeasured_interiors also offers the unmeasured candidates): the game shows a marker and (A) Enter Apartment
--     at the door (online.home_door) and moves the character in and out. Interiors are a catalogue ([[interiors]]:
--     the game's interior, its tier, inside point, entity sets) an apartment names with `interior = "<id>"`; the game
--     loads one the safe way (adapters/larp/home_door.hpp) and falls back to the door when it does not stand inside.
--     The server watches the player's position: inside the interior the character is placed in the owner's private
--     instance ("home:<owner character>"), so nobody outside sees them and only the owner and the players the owner let
--     in are inside together. Walking out
--     (or any move out of the interior) puts the character back in the instance it came from.
--   * guests: the owner invites a player (F8 > Online > Apartments > Invite Player), or a player at the door rings the
--     doorbell (Ring Doorbell) and the owner lets them in. A guest's door shows only while the owner is inside; when
--     the owner leaves, the guests are moved out.
--   * Start Inside (only when chosen): a character that starts at home is moved inside once the game placed it at the
--     door.
--   * commands / menu: the list of apartments (name, area, tier, price), move to one, home spawn, start inside, route
--     home, invite, let in, ring, leave, ask guests to leave. The SixM Menu (F8) > Online > Apartments uses
--     online.home.get / move / spawn / route (the server's own methods) and online.homes.* (registered here).
--   * surveyors (config surveyors) record doorsteps, inside points, wardrobes and parking where they stand with
--     "/home survey <id> entrance|inside|wardrobe|parking" (kept in the store, survey:<id>, over config.toml until it has
--     them; "clear" forgets them), go into any interior from where they stand with "/home survey <id> go" (measured or
--     not, alone in a private instance) and see where they stand against the interiors with "/home survey". The older
--     home-measure, home-try and home-check do the same; operators use the console "home-survey".
--   * a death brings the character back at its apartment's street door, never inside (server/home_spawn.hpp checks the
--     door is clear; an interior needs the door's load, which only the game's door transition does).
--   * export home_of(character_id): the home and whether the character starts there (online.garage delivers the
--     personal vehicle there)
--   * ownership (0.2.43, online.property): a free apartment (price 0) is everyone's; one with a price is lived in only
--     once bought (characters.data "home" owned[<id>] = {paid, at}). The home a character lives in always counts as
--     its own: a record from before purchases opened, or an apartment whose price went up, is kept (kept = true).
--     online.property sells and buys back through the exports below (allow list: config property_resources); this
--     resource never moves money.
--   * garages: an apartment's `garage` point (config, or "/home survey <id> garage"). online.garage parks the
--     owner's personal vehicle there and calls enter_from_garage, which takes the owner inside like the door.
local cfg = msix.config

local function clamp(v, lo, hi, default)
  v = tonumber(v)
  if not v or v ~= v then return default end
  return math.max(lo, math.min(hi, v))
end
local HOME_SPAWN_DEFAULT = cfg.home_spawn_default ~= false
local TRY_UNMEASURED = cfg.try_unmeasured_interiors == true
local INVITE_TTL = math.floor(clamp(cfg.invite_ttl_s, 30, 3600, 300) * 1000)
local KNOCK_TTL = math.floor(clamp(cfg.knock_ttl_s, 15, 600, 120) * 1000)
local KNOCK_RADIUS = clamp(cfg.knock_radius_m, 2, 30, 8)
local VIEW_TTL = math.floor(clamp(cfg.viewing_s, 30, 900, 180) * 1000)  -- a look inside a home for sale (export viewing)
local VIEW_AGAIN = math.floor(clamp(cfg.viewing_wait_s, 0, 86400, 600) * 1000)  -- before the same player looks at the same home again
local VIEW_WAIT = 900000  -- ... and waits this long for them to get there
local MAX_INVITES = math.floor(clamp(cfg.max_invites, 1, 64, 16))
local MOVE_TIMEOUT = 30000  -- a server move the game did not carry out in this time is given up (the game: 15 s to load, a
                            -- 3.5 s check, the way back to the door after a failed entry)
local ARM_MS = 30000        -- the interior counts as entered only this long after the player was at its door
local ARRIVE_M = 2.5        -- ... and once the player arrived within this of the inside point (the door's placement)
local DOOR_M = 1.5          -- standing this close to the apartment's street door is outside, whatever the zone says
local GARAGE_M = clamp(cfg.garage_radius_m, 2, 12, 5)  -- enter_from_garage: this close to the apartment's garage point
local GARAGE_DOOR_M = 25    -- a garage this far from the street door at most (the game takes a server move in from 25 m)
-- An apartment's street door and its interior's inside point at most this far apart (flat): further, the door belongs to
-- another building than the interior (0.2.43 audit, 2026-12-18: Rico Huxley's door led into the Y Hotel, 3.4 km
-- away) and nobody is taken through it.
local MAX_DOOR_M = clamp(cfg.max_door_m, 10, 200, 60)
-- The resources that may sell, buy back and pin homes and take owners in through a garage (msix.exports allow list).
local OWNERSHIP = {allow = type(cfg.property_resources) == "table" and cfg.property_resources or {"online.property", "online.garage"}}
-- The resources that may ask which home a character is inside (export room_of: the furniture editor).
local FURNISHING = {allow = type(cfg.furniture_resources) == "table" and cfg.furniture_resources or {"online.furniture"}}

local surveyors = {}
for _, s in ipairs(type(cfg.surveyors) == "table" and cfg.surveyors or {}) do surveyors[tostring(s)] = true end

-- A heading as every SixM game takes it: (-180, 180] (0.2.43: a door at 270 left the join stuck at "world"; the server
-- also writes what it sends there, shared/heading.hpp). Configs, surveys stored before this and the game's own reading may
-- say 0-360 or any angle.
local function wrap(h)
  h = tonumber(h) or 0
  if h ~= h or h == math.huge or h == -math.huge then return 0 end
  h = math.fmod(h, 360)
  if h > 180 then h = h - 360 elseif h <= -180 then h = h + 360 end
  return h
end

local function point(t)
  if type(t) == "table" and tonumber(t.x) and tonumber(t.y) and tonumber(t.z) then
    return {x = tonumber(t.x), y = tonumber(t.y), z = tonumber(t.z), heading = wrap(t.heading)}
  end
end
-- An interior: {id, name, label, tier, inside, wardrobe?, sets, measured, radius, below, above}. From [[interiors]] (the
-- catalogue an apartment names with interior = "<id>") or an apartment's own [homes.interior] table.
local function interior_from(t, id)
  if type(t) ~= "table" then return nil end
  local inside = point(t.inside)
  if not inside then return nil end
  local sets = {}
  for _, v in ipairs(type(t.entity_sets) == "table" and t.entity_sets or {}) do
    if type(v) == "string" and #v <= 96 and #sets < 16 then sets[#sets + 1] = v end
  end
  return {id = id or (type(t.id) == "string" and t.id or ""), name = type(t.name) == "string" and t.name or "",
          building = type(t.building) == "string" and t.building:sub(1, 64) or "",
          hash = type(t.hash) == "string" and #t.hash <= 16 and t.hash or nil,
          label = type(t.label) == "string" and t.label or "", tier = type(t.tier) == "string" and t.tier or "",
          inside = inside, wardrobe = point(t.wardrobe), sets = sets, measured = t.measured == true,
          source = type(t.source) == "string" and t.source:sub(1, 160) or "",
          radius = clamp(t.zone_radius_m, 3, 80, 30), below = clamp(t.zone_below_m, 1, 20, 4), above = clamp(t.zone_above_m, 2, 40, 16)}
end
local interiors, interior_list = {}, {}
for _, t in ipairs(type(cfg.interiors) == "table" and cfg.interiors or {}) do
  local i = type(t) == "table" and type(t.id) == "string" and t.id ~= "" and not interiors[t.id] and interior_from(t, t.id)
  if i then interiors[i.id] = i; interior_list[#interior_list + 1] = i
  elseif type(t) == "table" then msix.log.warn("homes: an [[interiors]] entry needs a unique id and an inside point:", tostring(t.id)) end
end
-- An apartment's interior: interior = "<catalogue id>", or its own [homes.interior] table; a legacy top-level `inside`
-- is an unmeasured candidate.
local function interior_of(h)
  if type(h.interior) == "string" then
    local i = interiors[h.interior]
    if not i then msix.log.warn("homes: apartment", tostring(h.id), "names interior", h.interior, "which [[interiors]] does not have") end
    return i
  end
  local t = type(h.interior) == "table" and h.interior or (h.inside and {inside = h.inside} or nil)
  return interior_from(t, t and t.id or (tostring(h.id) .. ":inside"))
end

local starters, by_id, homes = {}, {}, {}
for _, h in ipairs(cfg.homes or {}) do
  local e = point(h.entrance)
  if type(h.id) == "string" and type(h.name) == "string" and e and not by_id[h.id] then
    local home = {id = h.id, name = h.name, x = e.x, y = e.y, z = e.z, heading = e.heading,
                  area = type(h.area) == "string" and h.area or "", tier = type(h.tier) == "string" and h.tier or "",
                  price = math.max(0, math.floor(tonumber(h.price) or 0)), interior = interior_of(h), parking = point(h.parking),
                  garage = point(h.garage), building = type(h.building) == "string" and h.building:sub(1, 64) or "",
                  withdrawn = h.offered == false and (type(h.not_offered) == "string" and h.not_offered:sub(1, 160) or "offered = false") or nil}
    home.exterior_spawn = h.exterior_spawn ~= false
    home.entrance_source = type(h.entrance_source) == "string" and h.entrance_source:sub(1, 160) or
                           (home.exterior_spawn and "config doorstep" or "")
    if home.exterior_spawn and h.starter ~= false and not home.withdrawn then starters[#starters + 1] = home end
    by_id[home.id] = home
    homes[#homes + 1] = home
  end
end
-- Why an apartment's door and its interior are not the same building (nil when they are): the interior's building
-- differs from the door's (both named), or the door is further than max_door_m from the inside point. A surveyor's
-- home-try is any interior from where they stand.
local function mismatch(h, i, at)
  i, at = i or h.interior, at or h
  if not i or h.trial then return nil end
  if h.building ~= "" and i.building ~= "" and h.building ~= i.building then
    return "its door is building " .. h.building .. ", its interior " .. i.id .. " is in " .. i.building
  end
  local d = math.sqrt((at.x - i.inside.x)^2 + (at.y - i.inside.y)^2)
  if d > MAX_DOOR_M then return string.format("its door is %.0f m from its interior %s (max_door_m %d)", d, i.id, MAX_DOOR_M) end
  return nil
end
-- An apartment one can go into: a doorstep players can reach and an interior of the door's own building whose inside
-- point was measured (or, on a test server with try_unmeasured_interiors, the unmeasured candidate). A surveyor's
-- home-try is one too.
local function enterable(h)
  return h and not h.withdrawn and h.exterior_spawn and h.interior and (h.interior.measured or TRY_UNMEASURED or h.trial) and
         not mismatch(h) or false
end
-- An apartment a character may live in (the start-up log's OFFERED): one it can go into. On a server where no
-- apartment can be gone into yet (no measured inside and try_unmeasured_interiors off), any with a street door, so
-- players still start at a door. A character whose apartment is not offered is moved to one (ensure), and only
-- offered apartments get a home blip or can be chosen: nobody is left with a home that has no way in (2026-12-16: a Bam1 Condos owner from an older assignment had no door anywhere).
local function any_enterable()
  for _, h in ipairs(homes) do if enterable(h) then return true end end
  return false
end
local function offered(h)
  if not h or not h.exterior_spawn or h.withdrawn then return false end
  return enterable(h) or not any_enterable()
end
-- An apartment to give a character: a random offered free starter apartment, else any offered free apartment, else
-- (a server that prices every apartment) any offered one; nil when none is. A priced apartment is never given away
-- while a free one is offered.
local function pick_home()
  local list = {}
  for _, h in ipairs(starters) do if offered(h) and h.price == 0 then list[#list + 1] = h end end
  if #list == 0 then for _, h in ipairs(homes) do if offered(h) and h.price == 0 then list[#list + 1] = h end end end
  if #list == 0 then for _, h in ipairs(homes) do if offered(h) then list[#list + 1] = h end end end
  return #list > 0 and list[math.random(#list)] or nil
end

-- ---- points surveyors recorded in game (msix.store "survey:<apartment or interior id>") --------------------------------
-- {entrance?, parking?, inside?, wardrobe?, by, at}: over config.toml until it has them. Without the store permission
-- (an older gameplay.toml) surveying still works for the running server, and the log has every line.
local SURVEY = "survey:"
local store_ok = true
local function store_get(key)
  if not store_ok then return nil end
  local ok, v = pcall(msix.store.get, key)
  if not ok then store_ok = false; msix.log.warn("homes: the store is unavailable (grant online.homes \"store\"); surveyed points last until a restart:", tostring(v)) end
  return ok and v or nil
end
local function store_set(key, value)
  if not store_ok then return false end
  local ok, err = pcall(msix.store.set, key, value)
  if not ok then msix.log.warn("homes: could not keep", key, "in the store:", tostring(err)) end
  return ok
end
local function store_delete(key) if store_ok then pcall(msix.store.delete, key) end end
-- What config.toml says, for "clear".
for _, h in ipairs(homes) do
  h.config = {x = h.x, y = h.y, z = h.z, heading = h.heading, exterior_spawn = h.exterior_spawn, parking = h.parking,
              garage = h.garage, entrance_source = h.entrance_source}
end
local function all_interiors()
  local list, seen = {}, {}
  for _, i in ipairs(interior_list) do if not seen[i] then seen[i] = true; list[#list + 1] = i end end
  for _, h in ipairs(homes) do if h.interior and not seen[h.interior] then seen[h.interior] = true; list[#list + 1] = h.interior end end
  return list
end
for _, i in ipairs(all_interiors()) do
  i.config = {inside = i.inside, wardrobe = i.wardrobe, measured = i.measured, source = i.source}
end
local function apply_survey(h, i, rec)
  if type(rec) ~= "table" then return end
  local by = type(rec.by) == "string" and rec.by or "a surveyor"
  if h then
    local e = point(rec.entrance)
    local bad = e and mismatch(h, nil, e)
    if bad then
      msix.log.warn("homes:", h.id, "a surveyed doorstep is not used:", bad, "(\"/home survey " .. h.id .. " clear\" forgets it)")
      e = nil
    end
    if e then
      h.x, h.y, h.z, h.heading, h.exterior_spawn = e.x, e.y, e.z, e.heading, true
      h.entrance_source = "surveyed in game by " .. by
    end
    h.parking = point(rec.parking) or h.parking
    h.garage = point(rec.garage) or h.garage
  end
  if i then
    local at = point(rec.inside)
    if at then i.inside, i.measured, i.source = at, true, "surveyed in game by " .. by end
    i.wardrobe = point(rec.wardrobe) or i.wardrobe
  end
end
for _, h in ipairs(homes) do apply_survey(h, nil, store_get(SURVEY .. h.id)) end
for _, i in ipairs(all_interiors()) do apply_survey(nil, i, store_get(SURVEY .. i.id)) end

local function interior_status(i)
  return i.id .. " (" .. (i.tier ~= "" and i.tier .. ", " or "") .. (i.name ~= "" and i.name or "no game interior named") .. ", " ..
         (i.measured and "measured" or "UNMEASURED") .. ")"
end
-- One line per apartment: its door, its inside and whether it is offered (and why not).
local function apartment_status(h)
  local why
  if h.withdrawn then why = h.withdrawn
  elseif not h.exterior_spawn then why = "no street door (exterior_spawn = false)"
  elseif not h.interior then why = "no interior"
  elseif mismatch(h) then why = "MISMATCH: " .. mismatch(h)
  elseif not enterable(h) then why = "its inside is unmeasured (try_unmeasured_interiors = false)" end
  return string.format("%s (%s): door %s [%s]; inside %s%s; %s", h.id, h.tier ~= "" and h.tier or "no tier",
                       string.format("%.2f, %.2f, %.2f", h.x, h.y, h.z), h.entrance_source ~= "" and h.entrance_source or "not measured",
                       h.interior and interior_status(h.interior) or "none",
                       h.interior and h.interior.source ~= "" and (" [" .. h.interior.source .. "]") or "",
                       why and ("NOT OFFERED: " .. why) or "OFFERED")
end
do
  local open, pending = 0, 0
  for _, h in ipairs(homes) do
    if enterable(h) then open = open + 1 elseif h.interior then pending = pending + 1 end
  end
  local measured = 0
  for _, i in ipairs(interior_list) do if i.measured then measured = measured + 1 end end
  msix.log.info("homes", #homes, "apartments,", #starters, "starter apartments,", open, "with an inside,", pending,
                "awaiting a measured inside or doorstep;", #interior_list, "interiors in the catalogue,", measured, "measured;",
                TRY_UNMEASURED and "unmeasured interiors OFFERED (try_unmeasured_interiors, test servers only);" or "",
                "home spawn default", HOME_SPAWN_DEFAULT and "home" or "server spawn")
  for _, h in ipairs(homes) do
    msix.log.info("homes:", apartment_status(h))
    if mismatch(h) then msix.log.warn("homes: MISMATCH, nobody is taken in through", h.id .. "'s door:", mismatch(h)) end
  end
end

local KEY = "home"
local function now() return msix.time.now_ms() end
local function char_of(session)
  local ok, id = pcall(msix.session.character, {session = session})
  if not ok or not id then error("no-character: choose a character first", 0) end
  return id
end
local function name_of(session)
  local ok, info = pcall(msix.session.get, {session = session})
  return ok and type(info) == "table" and (info.display_name or info.name) or "A player"
end
local function notify(session, text) pcall(msix.ui.send, {session = session, name = "online.notify", data = {text = text}}) end
local function pose(session)
  local ok, p = pcall(msix.world.player_pose, {session = session})
  if ok and type(p) == "table" and tonumber(p.x) and tonumber(p.y) and tonumber(p.z) then return p end
end
local function sessions()
  local ok, list = pcall(msix.session.list)
  return ok and type(list) == "table" and list or {}
end
local function flat(p, q) return math.sqrt((p.x - q.x)^2 + (p.y - q.y)^2) end

-- ---- routes home -----------------------------------------------------------------------------------------------------
local routes = {}
local function clear_route(session)
  if not routes[session] then return end
  routes[session] = nil
  pcall(msix.ui.send, {session = session, name = "online.objective", data = {source = "home", text = ""}})
end
local function set_route(session, h, text)
  routes[session] = h
  pcall(msix.ui.send, {session = session, name = "online.objective", data = {source = "home", text = text, x = h.x, y = h.y, z = h.z}})
end

-- ---- the saved home ------------------------------------------------------------------------------------------------
-- The saved home, or nil. A record this server cannot use (an apartment removed from config, a renamed id, an unknown
-- version) is not an error: the character gets a starter apartment again (ensure) instead of being locked out of every
-- home command. `stale` names the apartment that went away.
local function load(id)
  local v = msix.characters.data.get({character_id = id, key = KEY})
  if v == nil then return nil end
  if type(v) ~= "table" or v.v ~= 1 or type(v.id) ~= "string" or not by_id[v.id] then
    msix.log.warn("homes: character", id, "had apartment", type(v) == "table" and tostring(v.id) or "?", "which this server no longer offers; assigning a starter")
    return nil, type(v) == "table" and type(v.id) == "string" and v.id or "?"
  end
  if v.owned ~= nil and type(v.owned) ~= "table" then v.owned = nil end
  return v
end
local function save(id, rec) msix.characters.data.set({character_id = id, key = KEY, value = rec}) end
-- Whether the character may live in h: a free apartment, one it bought (owned[<id>]), or the one it lives in (kept: a
-- record from before purchases opened, or a price raised while it lived there; ensure writes it into owned).
local function owns(rec, h)
  if not h then return false end
  if h.price == 0 then return true end
  if not rec then return false end
  return (type(rec.owned) == "table" and rec.owned[h.id] ~= nil) or rec.id == h.id
end
-- Writes the lived-in priced apartment into owned when it is missing there. Returns true when rec changed.
local function keep_current(rec)
  local h = rec and by_id[rec.id]
  if not h or h.price == 0 then return false end
  rec.owned = type(rec.owned) == "table" and rec.owned or {}
  if rec.owned[h.id] then return false end
  rec.owned[h.id] = {paid = 0, at = now(), kept = true}
  return true
end
-- Where the character starts. Only the player's own choice (spawn_chosen) overrides the server default: records made
-- before 0.2.41 carry spawn = true without having been chosen, and follow the default.
local function starts_home(rec)
  if not rec then return false end
  -- spawn = false was only ever written by the player's own toggle (0.2.40 had no automatic false): keep it.
  if rec.spawn_chosen or rec.spawn == false then return rec.spawn ~= false end
  return HOME_SPAWN_DEFAULT
end
local function starts_inside(rec) return starts_home(rec) and rec.inside_spawn == true end
-- Characters in a race or a mission (online.activities): no home spawn while they are, so a death there brings them
-- back where the activity's own respawn and the server's respawn points put them, never to their house.
local busy = {}  -- character -> activity instance id
local function apply(id, rec)
  local h = rec and by_id[rec.id]
  if h and h.exterior_spawn and starts_home(rec) and not busy[id] then
    msix.online.set_spawn({character_id = id, x = h.x, y = h.y, z = h.z, heading = wrap(h.heading)})
  else
    msix.online.clear_spawn({character_id = id})
  end
end
-- A home for this character: the saved one, or a new random starter apartment (saved at once). Second result: the
-- id of a saved apartment that is no longer offered; third: true when the apartment was just assigned; fourth: the
-- apartment the character was just moved out of (its saved one is not offered: no way in), once and for good (the
-- record keeps moved_from). Unless `quiet` (the activation handler tells the player itself), a move is applied and
-- told to the character's session at once.
local relocated  -- forward (needs the blip and the door below)
local function ensure(id, quiet)
  local rec, stale = load(id)
  local fresh, moved = false, nil
  if not rec then
    local h = pick_home()
    if h then
      rec = {v = 1, id = h.id, since = now()}
      save(id, rec)
      fresh = true
    end
  elseif not offered(by_id[rec.id]) then
    local h = pick_home()
    if h then
      msix.log.info("homes: character", id, "moved from", rec.id, "(not offered: no way in) to", h.id)
      keep_current(rec)  -- a priced apartment it lived in stays its own for when it opens
      moved = rec.id
      rec.id, rec.since, rec.moved_from = h.id, now(), moved
      save(id, rec)
      if not quiet then relocated(id, rec, moved) end
    end
  end
  if rec and keep_current(rec) then save(id, rec) end
  return rec, stale, fresh, moved
end
local function moved_text(h) return "Your apartment moved to ~y~" .. h.name .. "~s~: the old one has no way in yet." end
-- Each change writes the database: at most 5 per character in 10 s (audit 2026-12-15).
local writes = {}
local function limit(id)
  local t, w = now(), writes[id]
  if not w or t - w.since >= 10000 then w = {since = t, n = 0}; writes[id] = w end
  if w.n >= 5 then error("too-fast: wait a few seconds before changing your home again", 0) end
  w.n = w.n + 1
end

-- ---- who is where ----------------------------------------------------------------------------------------------------
-- live[session] = {character_id, home (apartment id), inside = {owner, home, prev, since}?, armed = {home, until_ms}?, pending =
-- {to, at}?, join_inside = {at, settled}?, door = last door key sent}
local live, session_of = {}, {}
local visits = {}   -- guest character -> {owner, home, expires, owner_name}
local knocks = {}   -- owner character -> {[guest character] = {session, name, expires}}
local last_knock = {}  -- guest character -> ms
local looked = {}      -- "<guest>|<owner>|<home>" -> when a viewing began
local move_serial = 0
local trials = {}   -- "try:<session>" -> the pseudo apartment of a surveyor's home-try
local function home_by(id) return id and (by_id[id] or trials[id]) or nil end

local function home_of_char(id)
  local ok, rec = pcall(load, id)
  return ok and rec and by_id[rec.id] or nil
end
local function owner_inside(owner)
  local s = session_of[owner]
  local st = s and live[s]
  return st and st.inside and st.inside.owner == owner and st.inside or nil
end
local function visit_of(guest)
  local v = visits[guest]
  if v and v.expires <= now() and not v.entered and not v.viewing then visits[guest] = nil; return nil end
  return v
end
-- A home for sale opens for a visitor who came near it; until then the visitor's own door stays theirs.
local function near_viewing(st, v)
  local s, h = session_of[st.character_id], by_id[v.home]
  local p = s and pose(s)
  return p and h and flat(p, h) <= 150
end
-- The owner of the home a visitor came to look at is in it now: its door stays shut, and a visitor just going in is turned round.
local function owner_home(v)
  local o = v and v.viewing and owner_inside(v.owner)
  return o and o.home == v.home or false
end
-- The door this session's game shows: the apartment it is in; else a visit whose owner is inside; else its own home.
-- Second result: whether it is the player's own.
local function active_door(st)
  if st.inside then return home_by(st.inside.home), st.inside.owner == st.character_id, st.inside.owner end
  if st.trial then return st.trial, true, st.character_id end
  local v = visit_of(st.character_id)
  local open = v and (v.viewing and (st.pending and st.pending.to == "outside" or near_viewing(st, v) and not owner_home(v)) or not v.viewing and owner_inside(v.owner))
  if open and enterable(by_id[v.home]) then return by_id[v.home], false, v.owner end
  local h = by_id[st.home or ""]
  if enterable(h) then return h, true, st.character_id end
  return nil
end
local function door_key(h, own) return h and (h.id .. (own and ":own" or ":guest")) or "" end
local function send_door(session, move)
  local st = live[session]
  if not st then return end
  local h, own = active_door(st)
  local key = door_key(h, own)
  if not move and st.door == key then return end
  st.door = key
  local data = {}
  if h then
    local i = h.interior
    data = {entrance = {x = h.x, y = h.y, z = h.z, heading = wrap(h.heading)},
            inside = {x = i.inside.x, y = i.inside.y, z = i.inside.z, heading = wrap(i.inside.heading)},
            label = h.name, owner = own,
            -- The game checks it finds this interior at the inside point and turns these sets on before placing.
            interior = {name = i.name, hash = i.hash, sets = i.sets}}
    if i.wardrobe then data.wardrobe = {x = i.wardrobe.x, y = i.wardrobe.y, z = i.wardrobe.z} end
    if move then data.move = move end
  end
  pcall(msix.ui.send, {session = session, name = "online.home_door", data = data})
end
local function refresh_door_of(character)
  local s = session_of[character]
  if s then send_door(s) end
end
-- Asks the game to move the player in or out now (the same fade and placement as the door).
local function send_move(session, to)
  local st = live[session]
  if not st then return end
  move_serial = move_serial + 1
  st.pending = {to = to, at = now()}
  if to == "inside" then
    local h = active_door(st)
    st.armed = h and {home = h.id, until_ms = now() + ARM_MS} or nil
  end
  send_door(session, {serial = move_serial, to = to})
end

-- The home blip on the game's own map (style blip_style_safehouse; shared/presentation.hpp blipStyle) and the door.
-- Only an offered apartment has a blip: no blip for a home one cannot go into.
local function blip(session, rec)
  local h = rec and by_id[rec.id]
  local list = offered(h) and {{id = h.id, kind = "home", x = h.x, y = h.y, z = h.z}} or {}
  pcall(msix.ui.send, {session = session, name = "online.blips", data = {layer = "home", blips = list}})
  send_door(session)
end
-- A character moved out of an apartment with no way in while playing (ensure outside the activation): its spawn, its
-- blip and door follow, and the player is told.
relocated = function(id, rec, _)
  apply(id, rec)
  local s = session_of[id]
  local st = s and live[s]
  if not st then return end
  st.home = rec.id
  clear_route(s)
  blip(s, rec)
  notify(s, moved_text(by_id[rec.id]))
  msix.emit("online.home.moved", {character_id = id, home_id = rec.id})
end

local function in_zone(h, p)
  local i = h and h.interior
  if not i then return false end
  return flat(p, i.inside) <= i.radius and p.z >= i.inside.z - i.below and p.z <= i.inside.z + i.above
end
-- Where the door's placement puts a player going in (the game stands them on the floor within 2 m of the point).
local function arrived(h, p)
  local i = h and h.interior
  return i and flat(p, i.inside) <= ARRIVE_M and math.abs(p.z - i.inside.z) <= 3 or false
end
-- At the apartment's street door: outside, even where the door is inside the zone (a motel room's walkway).
local function at_door(h, p) return h and flat(p, h) <= DOOR_M and math.abs(p.z - h.z) <= 2.5 or false end
local function placement(id)
  local ok, p = pcall(msix.instances.of, {character_id = id})
  return ok and type(p) == "table" and p.instance or nil
end
-- The instance to go back to: the player's own solo session, a party still running, another server instance; the
-- open world otherwise.
local function back_to(id, prev)
  if type(prev) ~= "string" or prev == "" or prev == "world" or prev:sub(1, 5) == "home:" then return nil end
  if prev:sub(1, 5) == "solo:" then return prev == "solo:" .. id and prev or nil end
  if prev:sub(1, 7) == "invite:" then
    local host = prev:sub(8)
    if host == id then return prev end
    return placement(host) == prev and prev or nil
  end
  return prev
end

local leave  -- forward
local survey_command  -- forward (the surveying section below)
local function guests_of(owner)
  local out = {}
  for s, st in pairs(live) do
    if st.inside and st.inside.owner == owner and st.character_id ~= owner then out[#out + 1] = s end
  end
  table.sort(out)
  return out
end
local function evict_guests(owner, text)
  for _, s in ipairs(guests_of(owner)) do
    notify(s, text)
    send_move(s, "outside")
  end
end
local function enter(session, st, h, owner)
  local id = st.character_id
  local prev = placement(id)
  local inst = "home:" .. owner
  local ok, err = pcall(msix.instances.place, {character_id = id, instance = inst, interior_id = h.interior.name,
                                               location = {x = h.interior.inside.x, y = h.interior.inside.y, z = h.interior.inside.z,
                                                           heading = wrap(h.interior.inside.heading)}})
  if not ok then msix.log.warn("homes: could not place", id, "in", inst, tostring(err)) end
  st.inside = {owner = owner, home = h.id, prev = prev, since = now(), instance = ok}
  st.pending, st.join_inside = nil, nil
  clear_route(session)
  if owner == id then
    knocks[owner] = knocks[owner] or {}
    -- Guests invited earlier may come in now: their door shows.
    for guest, v in pairs(visits) do
      if v.owner == owner then
        if v.viewing and v.entered and v.home == h.id then v.expires = now() end  -- the owner came home: the viewing is over
        refresh_door_of(guest)
      end
    end
  else
    local v = visits[id]
    if v then v.entered = true end
    if v and v.viewing then
      v.expires = now() + VIEW_TTL
      for k, at in pairs(looked) do if now() - at >= VIEW_AGAIN then looked[k] = nil end end
      looked[id .. "|" .. owner .. "|" .. h.id] = now()
    end
    local os = session_of[owner]
    if os then notify(os, "~b~" .. name_of(session) .. "~s~ came into your apartment.") end
    if v and v.viewing then notify(session, "You are looking at a home for sale. Leave by the door.")
    else notify(session, "You are in ~b~" .. (v and v.owner_name or "their") .. "~s~'s apartment. Leave by the door.") end
  end
  local p = pose(session)
  msix.log.info("homes:", id, "inside", h.id, "interior", h.interior.id, h.interior.name, h.interior.measured and "measured" or "UNMEASURED",
                p and string.format("at %.2f, %.2f, %.2f", p.x, p.y, p.z) or "", "instance", inst, ok and "" or "(not placed)")
  msix.emit("online.home.entered", {character_id = id, home_id = h.id, owner = owner})
end
leave = function(session, st, why)
  local id, was = st.character_id, st.inside
  if not was then return end
  st.inside = nil
  st.pending, st.armed = nil, nil  -- the next stay starts at a door again (interiors are shared)
  if trials[was.home] then trials[was.home] = nil; st.trial = nil end  -- a home-try ends at its door
  if was.instance then
    local to = back_to(id, was.prev)
    local ok, err
    if to then ok, err = pcall(msix.instances.place, {character_id = id, instance = to})
    else ok, err = pcall(msix.instances.return_to_world, {character_id = id}) end
    if not ok then msix.log.warn("homes: could not return", id, "from", "home:" .. was.owner, tostring(err)) end
  end
  if was.owner == id then
    evict_guests(id, "The owner left the apartment.")
    for guest, v in pairs(visits) do if v.owner == id then refresh_door_of(guest) end end
    knocks[id] = nil
  else
    visits[id] = nil  -- a visit ends when the guest leaves
  end
  msix.log.info("homes:", id, "left", was.home, why or "")
  msix.emit("online.home.left", {character_id = id, home_id = was.home, owner = was.owner, reason = why or "left"})
  send_door(session)
end

-- Every 500 ms: routes that arrived, who walked into or out of an apartment, moves the game did not carry out, and
-- Start Inside once the game placed the character at its door.
msix.timer.every(500, function()
  local t = now()
  for session, h in pairs(routes) do
    local p = pose(session)
    if p and flat(p, h) <= 6 and math.abs(p.z - h.z) <= 4 then clear_route(session) end
  end
  for session, st in pairs(live) do
    local p = pose(session)
    local visit = visits[st.character_id]
    local there = visit and visit.viewing and not st.inside and by_id[visit.home]
    if p and there then
      if st.pending and st.pending.to == "outside" then
        if at_door(there, p) then st.pending = nil end
      elseif owner_home(visit) then
        if arrived(there, p) and not at_door(there, p) and st.armed and st.armed.home == there.id and st.armed.until_ms > t then
          notify(session, "The owner is at home. Come back later.")
          send_move(session, "outside")
        elseif flat(p, there) <= 6 and math.abs(p.z - there.z) <= 3 and not visit.told then
          visit.told = true
          notify(session, "The owner is at home. The door opens when they leave.")
        end
      end
    end
    local h, _, owner = active_door(st)
    if p and h then
      if flat(p, h) <= 6 and math.abs(p.z - h.z) <= 3 then st.armed = {home = h.id, until_ms = t + ARM_MS} end
      if st.inside then
        if not in_zone(h, p) then leave(session, st, "walked out")
        elseif at_door(h, p) then leave(session, st, "at the street door") end
      elseif arrived(h, p) and not at_door(h, p) and st.armed and st.armed.home == h.id and st.armed.until_ms > t
             and not (st.pending and st.pending.to == "outside") then
        enter(session, st, h, owner)
      end
      if st.join_inside and not st.inside then
        -- Start Inside: once the game has the character at its door for 2 s.
        if flat(p, h) <= 15 and math.abs(p.z - h.z) <= 4 then
          st.join_inside.settled = st.join_inside.settled or t
          if t - st.join_inside.settled >= 2000 then st.join_inside = nil; send_move(session, "inside") end
        end
      end
    elseif st.inside and not h then
      leave(session, st, "the apartment is gone")
    end
    if st.join_inside and t - st.join_inside.at >= 60000 then st.join_inside = nil end
    -- A viewing ends after viewing_s inside: the visitor is shown out, or the door goes back to their own.
    local look = visits[st.character_id]
    if look and look.viewing and not st.inside then send_door(session) end  -- sent only when the door changed
    if look and look.viewing and look.expires <= t and not st.pending then
      if st.inside and st.inside.owner == look.owner then
        look.expires = t + MOVE_TIMEOUT
        notify(session, "The viewing is over.")
        send_move(session, "outside")
      else
        visits[st.character_id] = nil
        send_door(session)
      end
    end
    if st.pending and t - st.pending.at >= MOVE_TIMEOUT then
      local pend = st.pending
      st.pending = nil
      if pend.to == "inside" and not st.inside then
        notify(session, "The apartment did not load. You are at its door.")
        if st.trial then trials[st.trial.id] = nil; st.trial = nil; send_door(session) end
      elseif pend.to == "outside" and st.inside then
        leave(session, st, "moved out by the server")
      end
    end
  end
  for owner, list in pairs(knocks) do
    for guest, k in pairs(list) do if k.expires <= t then list[guest] = nil end end
  end
end)

-- ---- describe ------------------------------------------------------------------------------------------------------
local function dollars(n)
  local s = tostring(math.floor(n))
  local out = s:reverse():gsub("(%d%d%d)", "%1,"):reverse()
  return "$" .. out:gsub("^,", "")
end
local function price_text(h, rec)
  if h.price == 0 then return "Free" end
  if owns(rec, h) then return "Owned" end
  return dollars(h.price)
end
local function describe(session, text)
  local id = char_of(session)
  local rec = ensure(id)
  local h = rec and by_id[rec.id]
  local st = live[session]
  local out = {home = h and {id = h.id, name = h.name, area = h.area, tier = h.tier, exterior_spawn_available = h.exterior_spawn,
                             interior = enterable(h), moved_from = rec.moved_from and by_id[rec.moved_from] and by_id[rec.moved_from].name or nil} or nil,
               spawn_at_home = h and h.exterior_spawn and starts_home(rec) or false,
               spawn_inside = h and enterable(h) and starts_inside(rec) or false,
               spawn_default = HOME_SPAWN_DEFAULT and "home" or "server",
               inside = st and st.inside ~= nil or false, apartments = {}, guests = {}, knocks = {}, text = text}
  if st and st.inside then
    local in_home = home_by(st.inside.home)
    out.inside_name = in_home and in_home.name or ""
    out.guest = st.inside.owner ~= id
    if out.guest then out.inside_owner = (visits[id] and visits[id].owner_name) or "" end
  end
  for _, a in ipairs(homes) do
    out.apartments[#out.apartments + 1] = {id = a.id, name = a.name, area = a.area, tier = a.tier, price = a.price,
      price_text = price_text(a, rec), available = offered(a), current = rec and rec.id == a.id or false, interior = enterable(a),
      owned = owns(rec, a)}
  end
  if st and st.inside and not out.guest then
    for _, s in ipairs(guests_of(id)) do out.guests[#out.guests + 1] = name_of(s) end
    for _, k in pairs(knocks[id] or {}) do
      if k.expires > now() then out.knocks[#out.knocks + 1] = {name = k.name, session = k.session} end
    end
    table.sort(out.knocks, function(a, b) return a.name < b.name end)
  end
  if enterable(h) then
    out.can_invite = {}
    for _, s in ipairs(sessions()) do
      if s.state == "active" and s.character_id and s.session ~= session and s.character_id ~= id and #out.can_invite < 16 then
        local v = visits[s.character_id]
        out.can_invite[#out.can_invite + 1] = {name = s.display_name or "A player", session = s.session,
                                               invited = v ~= nil and v.owner == id}
      end
    end
    table.sort(out.can_invite, function(a, b) return a.name < b.name end)
  end
  local v = visit_of(id)
  if v and not (st and st.inside) then
    local vh = by_id[v.home]
    out.visit = {owner = v.owner_name, name = vh and vh.name or "", owner_home = owner_inside(v.owner) ~= nil}
  end
  return out
end

-- ---- joining and leaving ---------------------------------------------------------------------------------------------
msix.on("session.character_activated", function(p)
  if not p.character_id then return end
  local rec, stale, fresh, moved = ensure(p.character_id, true)
  apply(p.character_id, rec)
  if not p.session then return end
  local old = live[p.session]
  if old and old.inside then leave(p.session, old, "character changed") end
  live[p.session] = {character_id = p.character_id, home = rec and rec.id or nil}
  session_of[p.character_id] = p.session
  if not rec then return end
  local h = by_id[rec.id]
  blip(p.session, rec)
  if stale then
    notify(p.session, "Your apartment is no longer offered. New home: ~y~" .. h.name .. "~s~.")
  elseif moved then
    notify(p.session, moved_text(h))
    msix.emit("online.home.moved", {character_id = p.character_id, home_id = h.id})
  elseif fresh then
    notify(p.session, "Your apartment: ~y~" .. h.name .. "~s~." .. (h.exterior_spawn and starts_home(rec) and " You start here." or "") ..
           " SixM Menu > Online > Apartments.")
  elseif h.exterior_spawn and starts_home(rec) then
    notify(p.session, "Home: ~y~" .. h.name .. "~s~")
  end
  if starts_inside(rec) and enterable(h) then live[p.session].join_inside = {at = now()} end
end)
local function gone(e)
  if not e.session then return end
  routes[e.session] = nil
  local st = live[e.session]
  if not st then return end
  if st.inside then leave(e.session, st, "stopped playing") end
  if st.trial then trials[st.trial.id] = nil end
  live[e.session] = nil
  local id = st.character_id
  if session_of[id] == e.session then session_of[id] = nil end
  knocks[id], last_knock[id], writes[id] = nil, nil, nil
  visits[id] = nil
  for guest, v in pairs(visits) do
    if v.owner == id and not v.viewing then visits[guest] = nil; refresh_door_of(guest) end  -- a viewing needs no owner
  end
  for _, list in pairs(knocks) do list[id] = nil end
end
-- Races and missions: the home is not a spawn while the character takes part (a death respawns it there otherwise:
-- [combat] respawn_home_first). Back when it leaves or the activity ends.
local function rejoin_home(id)
  if not busy[id] then return end
  busy[id] = nil
  local ok, rec = pcall(load, id)
  if ok then pcall(apply, id, rec) end
end
msix.on("online.activity.joined", function(e)
  if type(e) ~= "table" or type(e.character_id) ~= "string" then return end
  busy[e.character_id] = e.instance_id or true
  pcall(msix.online.clear_spawn, {character_id = e.character_id})
end)
msix.on("online.activity.resumed", function(e)
  if type(e) ~= "table" or type(e.character_id) ~= "string" then return end
  busy[e.character_id] = e.instance_id or true
  pcall(msix.online.clear_spawn, {character_id = e.character_id})
end)
msix.on("online.activity.left", function(e)
  if type(e) == "table" and type(e.character_id) == "string" then rejoin_home(e.character_id) end
end)
msix.on("online.activity.ended", function(e)
  if type(e) ~= "table" then return end
  for id, inst in pairs(busy) do if inst == e.instance_id then rejoin_home(id) end end
end)
msix.on("session.character_deactivated", gone)
msix.on("session.suspended", gone)
msix.on("session.closed", gone)
-- Another resource moved the player to another instance (a session change, an activity): it is no longer in the
-- apartment, wherever it stands.
msix.on("gameplay.instance.entered", function(e)
  local s = e.character_id and session_of[e.character_id]
  local st = s and live[s]
  if not st or not st.inside or e.instance == "home:" .. st.inside.owner then return end
  st.inside.instance = false  -- already somewhere else: nothing to restore
  leave(s, st, "placed elsewhere")
end)

-- ---- commands ----------------------------------------------------------------------------------------------------------
-- A command serves a typed command and, through msix.ui.register_method, a SixM Menu request: then its failures are
-- page errors with the reason (msix.ui.error), not "the server could not handle this request".
local function serve(fn)
  return function(args, invoker)
    local serving, call = pcall(msix.ui.call)
    local params = serving and type(call) == "table" and type(call.params) == "table" and call.params or {}
    local ok, r = pcall(fn, args, params, invoker)
    if ok then return r end
    if not serving then error(r, 0) end
    local msg = tostring(r)
    local code = msg:match("^([a-z][a-z%-]*):") or "failed"
    return msix.ui.error((code:gsub("%-", "_")), msg)
  end
end
local function state_of(session)
  local st = live[session]
  if not st then error("no-character: choose a character first", 0) end
  return st
end
local function session_arg(v)
  if type(v) ~= "string" or v == "" or #v > 64 then error("invalid: name a player", 0) end
  return v
end

msix.commands.register("home", "home <session> [survey [list | <id> entrance|inside|wardrobe|parking|garage|clear|go]]: your home and the apartments you can choose; survey: surveyors",
  function(args)
    if args[2] == "survey" then return survey_command(args[1], args[3], args[4]) end
    return describe(args[1])
  end)
-- Makes h the character's home (where it starts, its blip and door): home-move, and online.property's pin. Returns the
-- sentence for the player (also sent as a notice). `rec` is the character's ensured record.
local function move_home(session, id, rec, h)
  if not h.exterior_spawn then error("unavailable: this apartment's street door has not been measured yet", 0) end
  if not offered(h) then error("unavailable: this apartment has no way in yet", 0) end
  if not owns(rec, h) then error("unavailable: " .. h.name .. " is for sale: buy it first (chat /homes)", 0) end
  -- Choosing the apartment you already live in is not an error (the F8 list lets you pick any row).
  if rec.id == h.id then return h.name .. " is already your home." end
  local st = session and live[session]
  if st and st.inside then error("busy: leave the apartment first", 0) end
  limit(id)
  rec.id, rec.since = h.id, now()
  if not enterable(h) then rec.inside_spawn = nil end
  save(id, rec)
  apply(id, rec)
  if st then st.home, st.join_inside = h.id, nil end
  -- Invitations and doorbells were for the old apartment.
  for guest, v in pairs(visits) do if v.owner == id then visits[guest] = nil; refresh_door_of(guest) end end
  knocks[id] = nil
  if session then
    clear_route(session)
    blip(session, rec)
  end
  local next_start = starts_home(rec) and "You start there next time." or "You start at the marina. Turn on Start at Home to start here."
  local text = "You moved to ~y~" .. h.name .. "~s~. " .. next_start
  if session then notify(session, text) end
  msix.emit("online.home.moved", {character_id = id, home_id = h.id})
  return text
end
msix.commands.register("home-move", "home-move <session> <apartment id>: move to another apartment", function(args)
  local id = char_of(args[1])
  local h = by_id[args[2] or ""]
  if not h then error("not-found: no such apartment", 0) end
  local rec = ensure(id) or {v = 1}
  return describe(args[1], move_home(args[1], id, rec, h))
end)
-- Start at Home on or off (home-spawn, online.property's settings). Returns the sentence for the player.
local function set_spawn(session, id, on)
  local rec = ensure(id)
  if not rec then error("not-found: no apartments on this server", 0) end
  if on and not by_id[rec.id].exterior_spawn then error("unavailable: this apartment's street door has not been measured yet", 0) end
  limit(id)
  rec.spawn, rec.spawn_chosen = on, true
  if not on then rec.inside_spawn = nil end
  save(id, rec)
  -- The join may already be waiting for the door to settle. Its old preference no longer applies.
  if not on and live[session] then live[session].join_inside = nil end
  apply(id, rec)
  local text = on and "You will start at ~y~home~s~." or "You will start at the ~y~marina~s~."
  notify(session, text)
  return text
end
-- Start Inside on or off (home-inside, online.property's settings).
local function set_inside(session, id, on)
  local rec = ensure(id)
  local h = rec and by_id[rec.id]
  if not h then error("not-found: no apartments on this server", 0) end
  if on and not enterable(h) then error("unavailable: your apartment has no inside yet", 0) end
  limit(id)
  rec.inside_spawn = on
  if on then rec.spawn, rec.spawn_chosen = true, true end  -- starting inside is starting at home
  save(id, rec)
  if not on and live[session] then live[session].join_inside = nil end
  apply(id, rec)
  local text = on and "You will start ~y~inside~s~ your apartment." or "You will start at your apartment's door."
  notify(session, text)
  return text
end
msix.commands.register("home-spawn", "home-spawn <session> on|off: start at home, or at the server spawn", function(args)
  local id = char_of(args[1])
  if args[2] ~= "on" and args[2] ~= "off" then error("invalid: choose home-spawn on or off", 0) end
  return describe(args[1], set_spawn(args[1], id, args[2] == "on"))
end)
msix.commands.register("home-inside", "home-inside <session> on|off: start inside your apartment", serve(function(args, params)
  local id = char_of(args[1])
  local v = args[2]
  if params.enabled ~= nil then v = params.enabled and "on" or "off" end
  if v ~= "on" and v ~= "off" then error("invalid: choose home-inside on or off", 0) end
  return describe(args[1], set_inside(args[1], id, v == "on"))
end))
msix.commands.register("home-route", "home-route <session>: a GPS route to your home", function(args)
  local id = char_of(args[1])
  local rec = ensure(id)
  local h = rec and by_id[rec.id]
  if not h then error("not-found: no home", 0) end
  set_route(args[1], h, "Go to your ~y~home~s~ at " .. h.name .. ".")
  return describe(args[1], "GPS route to " .. h.name .. " set.")
end)
msix.commands.register("home-invite", "home-invite <session> <player session>: let a player into your apartment", serve(function(args, params)
  local session = args[1]
  local id = char_of(session)
  local target = session_arg(params.player or args[2])
  local h = home_of_char(id)
  if not enterable(h) then error("unavailable: your apartment has no inside yet", 0) end
  local ok, guest = pcall(msix.session.character, {session = target})
  if not ok or not guest then error("not-found: that player is not playing", 0) end
  if guest == id then error("invalid: you cannot invite yourself", 0) end
  local open = 0
  for _, v in pairs(visits) do if v.owner == id and v.expires > now() then open = open + 1 end end
  if open >= MAX_INVITES then error("too-many: too many open invitations", 0) end
  limit(id)
  local owner_name = name_of(session)
  visits[guest] = {owner = id, home = h.id, expires = now() + INVITE_TTL, owner_name = owner_name}
  refresh_door_of(guest)
  local here = owner_inside(id) and "" or " The door opens for them while you are inside."
  set_route(target, h, "Go to ~b~" .. owner_name .. "~s~'s apartment at " .. h.name .. ".")
  notify(target, "~b~" .. owner_name .. "~s~ invited you to their apartment at ~y~" .. h.name .. "~s~. GPS route set.")
  local text = "Invitation sent to ~b~" .. name_of(target) .. "~s~." .. here
  notify(session, text)
  return describe(session, text)
end))
-- Rings the bell of the apartment the player stands at. Returns the sentence for the player.
local function ring(session, id)
  local p = pose(session)
  if not p then error("unavailable: the server has no position for you yet", 0) end
  local t = now()
  if last_knock[id] and t - last_knock[id] < 10000 then error("too-fast: wait a few seconds before ringing again", 0) end
  local best, bestd
  for _, h in ipairs(homes) do
    local d = flat(p, h)
    if enterable(h) and d <= KNOCK_RADIUS and math.abs(p.z - h.z) <= 4 and (not bestd or d < bestd) then best, bestd = h, d end
  end
  if not best then error("not-found: no apartment door here. Stand at the door and ring again.", 0) end
  local mine = home_of_char(id)
  local rung = {}
  for s, st in pairs(live) do
    if st.inside and st.inside.owner == st.character_id and st.inside.home == best.id and st.character_id ~= id then rung[#rung + 1] = s end
  end
  if #rung == 0 then
    if mine and mine.id == best.id then error("invalid: this is your own apartment: go in at the door", 0) end
    error("not-found: nobody is home at " .. best.name .. ".", 0)
  end
  last_knock[id] = t
  local me = name_of(session)
  for _, s in ipairs(rung) do
    local owner = live[s].character_id
    knocks[owner] = knocks[owner] or {}
    knocks[owner][id] = {session = session, name = me, expires = t + KNOCK_TTL}
    notify(s, "~b~" .. me .. "~s~ is at your door. Let them in: City, or SixM Menu > Online > Apartments.")
  end
  return "You rang the doorbell at " .. best.name .. "."
end
msix.commands.register("home-knock", "home-knock <session>: ring the doorbell of the apartment you stand at", serve(function(args)
  local id = char_of(args[1])
  return describe(args[1], ring(args[1], id))
end))
-- Lets in a player who rang (their session). Returns the sentence for the owner.
local function let_in(session, id, target)
  local inside = owner_inside(id)
  if not inside then error("unavailable: you can let players in while you are in your apartment", 0) end
  local ok, guest = pcall(msix.session.character, {session = target})
  local k = ok and guest and knocks[id] and knocks[id][guest]
  if not k or k.expires <= now() then error("not-found: that player is no longer at your door", 0) end
  knocks[id][guest] = nil
  local h = by_id[inside.home]
  local owner_name = name_of(session)
  visits[guest] = {owner = id, home = h.id, expires = now() + INVITE_TTL, owner_name = owner_name}
  local gst = live[target]
  local p = pose(target)
  if gst and p and flat(p, h) <= 15 and math.abs(p.z - h.z) <= 4 then
    send_move(target, "inside")
  else
    refresh_door_of(guest)
  end
  notify(target, "~b~" .. owner_name .. "~s~ let you in.")
  return "Letting ~b~" .. k.name .. "~s~ in."
end
msix.commands.register("home-letin", "home-letin <session> <player session>: let in a player who rang your doorbell", serve(function(args, params)
  local id = char_of(args[1])
  return describe(args[1], let_in(args[1], id, session_arg(params.player or args[2])))
end))
msix.commands.register("home-leave", "home-leave <session>: leave the apartment you are in", serve(function(args)
  local st = state_of(args[1])
  if not st.inside then error("invalid: you are not in an apartment", 0) end
  send_move(args[1], "outside")
  return describe(args[1], "Leaving the apartment.")
end))
msix.commands.register("home-kick", "home-kick <session>: ask your guests to leave", serve(function(args)
  local id = char_of(args[1])
  if not owner_inside(id) then error("unavailable: you are not in your apartment", 0) end
  local list = guests_of(id)
  if #list == 0 then error("not-found: you have no guests", 0) end
  evict_guests(id, "The owner asked you to leave.")
  for guest, v in pairs(visits) do if v.owner == id then visits[guest] = nil end end
  return describe(args[1], #list == 1 and "Your guest is leaving." or (#list .. " guests are leaving."))
end))

-- ---- surveying (in game) ---------------------------------------------------------------------------------------------
local function toml_point(p, heading)
  if heading then return string.format("{x = %.2f, y = %.2f, z = %.2f, heading = %.1f}", p.x, p.y, p.z, wrap(p.heading)) end
  return string.format("{x = %.2f, y = %.2f, z = %.2f}", p.x, p.y, p.z)
end
local function surveyor(session)
  local ok, info = pcall(msix.session.get, {session = session})
  local allowed = ok and type(info) == "table" and (surveyors[tostring(info.account_id)] or surveyors[tostring(info.display_name)] or
                  surveyors[tostring(info.identity)])
  if not allowed then error("not-permitted: only the server's surveyors can survey apartments (online.homes surveyors)", 0) end
  return tostring(info.account_id or info.display_name or session)
end
-- The doors of everyone whose apartment uses this interior (or is this apartment) show the new points at once.
local function refresh_users(h, i)
  for s, st in pairs(live) do
    local mine = home_by(st.home)
    local trial = st.trial
    if (h and st.home == h.id) or (i and ((mine and mine.interior == i) or (trial and trial.interior == i))) then
      st.door = nil
      send_door(s)
    end
  end
end
local function pose_point(session)
  local p = pose(session)
  if not p then error("unavailable: the server has no position for you yet", 0) end
  return {x = p.x, y = p.y, z = p.z, heading = wrap(p.heading)}
end

--- Records `at` as an apartment's entrance or parking, or an interior's inside or wardrobe (an apartment id names its
--- interior), at once for this server and kept in the store over config.toml. Returns the config.toml line.
local function record_survey(id, what, at, by)
  local h, i = by_id[id or ""], interiors[id or ""]
  if not h and not i then error("not-found: no such apartment or interior (/home survey list)", 0) end
  if (what == "entrance" or what == "parking" or what == "garage") and not h then
    error("invalid: " .. what .. " belongs to an apartment: /home survey <apartment id> " .. what, 0)
  end
  local line, key
  if what == "entrance" then
    -- The door must stay its interior's building's (the 0.2.43 audit): a doorstep far from the inside is refused.
    local bad = h.interior and mismatch(h, nil, at)
    if bad then error("invalid: not this apartment's building: " .. bad, 0) end
    local was = h.exterior_spawn
    h.x, h.y, h.z, h.heading, h.exterior_spawn = at.x, at.y, at.z, at.heading, true
    h.entrance_source = "surveyed in game by " .. by
    line = '[[homes]] id = "' .. h.id .. '": entrance = ' .. toml_point(at, true) ..
           ((h.config and h.config.exterior_spawn == false or not was) and "  # and remove exterior_spawn = false" or "")
    key = h.id
  elseif what == "parking" then
    h.parking = at
    line = '[[homes]] id = "' .. h.id .. '": parking = ' .. toml_point(at, true)
    key = h.id
  elseif what == "garage" then
    -- Where the owner drives in: the server takes them inside from here (enter_from_garage), so it must be near the
    -- street door the game loads the inside from.
    if flat(at, h) > GARAGE_DOOR_M then
      error(string.format("invalid: a garage must be within %d m of the apartment's street door (this is %.0f m)", GARAGE_DOOR_M, flat(at, h)), 0)
    end
    h.garage = at
    line = '[[homes]] id = "' .. h.id .. '": garage = ' .. toml_point(at, true)
    key = h.id
  elseif what == "inside" or what == "wardrobe" then
    i = i or h.interior
    if not i and what == "wardrobe" then error("invalid: survey the inside first", 0) end
    if not i then
      i = {id = h.id .. ":inside", name = "", building = "", label = "", tier = "", sets = {}, radius = 30, below = 4, above = 16, source = ""}
      i.config = {}
      h.interior = i
    end
    if what == "inside" then
      -- Every apartment entered through this interior keeps a door of the same building.
      for _, a in ipairs(homes) do
        if a == h or a.interior == i then
          local d = flat(a, at)
          if d > MAX_DOOR_M then
            error(string.format("invalid: %.0f m from %s's street door (max_door_m %d): not its building's inside", d, a.id, MAX_DOOR_M), 0)
          end
        end
      end
    end
    local where = interiors[i.id] == i and ('[[interiors]] id = "' .. i.id .. '"') or (h and h.id .. " [homes.interior]" or i.id)
    if what == "inside" then
      i.inside, i.measured, i.source = at, true, "surveyed in game by " .. by
      line = where .. ": inside = " .. toml_point(at, true) .. "  # and measured = true"
    else
      i.wardrobe = at
      line = where .. ": wardrobe = " .. toml_point(at)
    end
    key = i.id
  else
    error("invalid: /home survey <id> entrance|inside|wardrobe|parking|garage|clear|go", 0)
  end
  local rec = store_get(SURVEY .. key)
  rec = type(rec) == "table" and rec or {}
  rec[what], rec.by, rec.at = {x = at.x, y = at.y, z = at.z, heading = at.heading}, by, os.time()
  local kept = store_set(SURVEY .. key, rec)
  msix.log.info("homes survey", by, line)
  refresh_users(h, i)
  return line .. (kept and "" or "  (not kept after a restart: no store)")
end
--- Forgets the points recorded for `id` (config.toml's are used again).
local function clear_survey(id, by)
  local h, i = by_id[id or ""], interiors[id or ""]
  if not h and not i then error("not-found: no such apartment or interior (/home survey list)", 0) end
  store_delete(SURVEY .. id)
  if h and h.config then
    local c = h.config
    h.x, h.y, h.z, h.heading, h.exterior_spawn, h.parking, h.entrance_source = c.x, c.y, c.z, c.heading, c.exterior_spawn, c.parking, c.entrance_source
    h.garage = c.garage
  end
  if i and i.config then
    local c = i.config
    i.inside, i.wardrobe, i.measured, i.source = c.inside or i.inside, c.wardrobe, c.measured == true, c.source or ""
  end
  msix.log.info("homes survey", by, id, "recorded points cleared (config.toml's are used)")
  refresh_users(h, i)
  return id .. ": recorded points cleared (config.toml's are used)"
end

-- home-try / "/home survey <id> go": a surveyor goes into an interior from where they stand (measured or not), alone in
-- their private instance, through the game's own door transition (the safe load, the fallback). The door to leave by is
-- where they stood.
local function catalogue_text()
  local out = {}
  for _, i in ipairs(interior_list) do out[#out + 1] = interior_status(i) end
  return #out > 0 and ("interiors: " .. table.concat(out, "; ")) or "no [[interiors]] in config"
end
local function try_interior(session, id)
  local i = interiors[id or ""]
  if not i then
    local h = by_id[id or ""]
    i = h and h.interior
  end
  if not i then error("not-found: no such interior (/home survey list)", 0) end
  local st = state_of(session)
  if st.inside then error("busy: leave the apartment first", 0) end
  local p = pose(session)
  if not p then error("unavailable: the server has no position for you yet", 0) end
  local tid = "try:" .. session
  local h = {id = tid, name = "Trial: " .. (i.label ~= "" and i.label or i.id), x = p.x, y = p.y, z = p.z,
             heading = wrap(p.heading), area = "", tier = i.tier, price = 0, interior = i, exterior_spawn = true, trial = true}
  trials[tid] = h
  st.trial = h
  st.door = nil
  send_move(session, "inside")
  msix.log.info("homes survey", session, "try", i.id, "from", toml_point(p))
  return "Trying " .. interior_status(i) .. ". Inside point " .. toml_point(i.inside) .. ". ViceHook.log: 'SixM home door:'. " ..
         "Leave by the door prompt or home-leave."
end

-- home-check / "/home survey": where a surveyor stands against every interior (the zone the server counts as inside, and
-- how far from the inside point), the instance they are in and whether the server counts them as inside.
local function check_text(session)
  local p = pose(session)
  if not p then error("unavailable: the server has no position for you yet", 0) end
  local st = live[session]
  local id = st and st.character_id
  local best, bestd
  for _, i in ipairs(all_interiors()) do
    local d = flat(p, i.inside)
    if not bestd or d < bestd then best, bestd = i, d end
  end
  local parts = {string.format("at %.2f, %.2f, %.2f heading %.0f", p.x, p.y, p.z, wrap(p.heading))}
  if best then
    local inzone = flat(p, best.inside) <= best.radius and p.z >= best.inside.z - best.below and p.z <= best.inside.z + best.above
    parts[#parts + 1] = string.format("nearest interior %s: %.1f m from its inside point, height %+.2f m, %s", interior_status(best),
                                      bestd, p.z - best.inside.z, inzone and "IN its zone" or "outside its zone")
  end
  local door, doord
  for _, h in ipairs(homes) do
    local d = flat(p, h)
    if not doord or d < doord then door, doord = h, d end
  end
  if door then parts[#parts + 1] = string.format("nearest street door %s: %.1f m, height %+.2f m", door.id, doord, p.z - door.z) end
  parts[#parts + 1] = "instance " .. tostring(id and placement(id) or "?")
  parts[#parts + 1] = (st and st.inside) and ("the server counts you inside " .. tostring(st.inside.home)) or "the server counts you outside"
  local line = table.concat(parts, "; ")
  msix.log.info("homes survey", session, "check", line)
  return line
end

--- /home survey [list | <id> entrance|inside|wardrobe|parking|clear|go] (surveyors).
local function survey(session, id, what)
  local by = surveyor(session)
  if not id or id == "" then return check_text(session) end
  if id == "list" then
    local out = {}
    for _, h in ipairs(homes) do out[#out + 1] = apartment_status(h) end
    return catalogue_text() .. " | apartments: " .. table.concat(out, " | ")
  end
  if what == "go" then return try_interior(session, id) end
  if what == "clear" then return clear_survey(id, by) end
  return record_survey(id, what, pose_point(session), by)
end

survey_command = survey
msix.commands.register("home-measure", "home-measure <session> <apartment or interior id> entrance|inside|wardrobe|parking|garage: survey (surveyors)", serve(function(args)
  local by = surveyor(args[1])
  return record_survey(args[2], args[3], pose_point(args[1]), by)
end))
msix.commands.register("home-try", "home-try <session> [interior id]: go into an interior from here to check it (surveyors)", serve(function(args)
  surveyor(args[1])
  if not args[2] or args[2] == "" then return catalogue_text() end
  return try_interior(args[1], args[2])
end))
msix.commands.register("home-check", "home-check <session>: your position against the interiors (surveyors)", serve(function(args)
  surveyor(args[1])
  return check_text(args[1])
end))
-- Operators (console): the catalogue and apartments with their status, or record where a player stands.
msix.commands.register("home-survey", "home-survey list | <id> entrance|inside|wardrobe|parking|garage <session> | <id> clear: apartments and their points (operators)", function(args, invoker)
  if type(invoker) == "table" and invoker.console == false then error("not-permitted: the console's command; players use /home survey", 0) end
  local id, what, session = args[1] or "list", args[2], args[3]
  if id == "list" then
    local out = {catalogue_text()}
    for _, h in ipairs(homes) do out[#out + 1] = apartment_status(h) end
    return table.concat(out, " | ")
  end
  if what == "clear" then return clear_survey(id, "operator") end
  if not (session and live[session]) then
    error("invalid: home-survey <id> entrance|inside|wardrobe|parking|garage <session> (where that player stands) | <id> clear", 0)
  end
  return record_survey(id, what, pose_point(session), "operator")
end)

msix.ui.register_method({method = "online.homes.inside", command = "home-inside"})
msix.ui.register_method({method = "online.homes.invite", command = "home-invite"})
msix.ui.register_method({method = "online.homes.knock", command = "home-knock"})
msix.ui.register_method({method = "online.homes.letin", command = "home-letin"})
msix.ui.register_method({method = "online.homes.leave", command = "home-leave"})
msix.ui.register_method({method = "online.homes.kick", command = "home-kick"})

-- For online.garage: the character's home and whether it starts there. nil without a home. Read-only: it never
-- assigns or saves a home (the activation handler does that).
msix.exports.define("home_of", function(character_id)
  if type(character_id) ~= "string" or character_id == "" then return nil end
  local ok, rec = pcall(load, character_id)
  local h = ok and rec and by_id[rec.id]
  if not h then return nil end
  return {id = h.id, name = h.name, x = h.x, y = h.y, z = h.z, heading = h.heading, parking = h.parking,
          garage = enterable(h) and h.garage or nil,
          spawn = h.exterior_spawn and starts_home(rec), inside = starts_inside(rec) and enterable(h)}
end)

-- ---- ownership, for online.property (and the garage entry, for online.garage) -----------------------------------------
-- Allow list: config property_resources. None of these moves money: online.property takes the price before grant and
-- pays back after revoke.
local function home_arg(home_id)
  local h = type(home_id) == "string" and by_id[home_id]
  if not h then error("not-found: no such home", 0) end
  return h
end
local function character_arg(character_id)
  if type(character_id) ~= "string" or character_id == "" or #character_id > 64 then error("invalid: no character", 0) end
  return character_id
end

--- Every apartment of config.toml, with what the listings need: {id, name, area, tier, price, offered, enterable,
--- interior (its label), x, y, z, heading, garage, parking}. offered: one can live there; enterable: it has an inside.
msix.exports.define("catalogue", function()
  local out = {}
  for _, h in ipairs(homes) do
    local i = h.interior
    out[#out + 1] = {id = h.id, name = h.name, area = h.area, tier = h.tier, price = h.price, offered = offered(h),
                     enterable = enterable(h), interior = i and (i.label ~= "" and i.label or i.id) or nil,
                     x = h.x, y = h.y, z = h.z, heading = h.heading, garage = h.garage ~= nil, parking = h.parking ~= nil}
  end
  return out
end, OWNERSHIP)

-- A phone delivery can target another owned address without changing the owner's home or spawn.
-- Never substitute a street entrance or an interior for a surveyed vehicle point.
msix.exports.define("garage_of", function(character_id, home_id)
  local h = type(home_id) == "string" and by_id[home_id]
  if not h or h.price <= 0 then return nil end
  local rec = load(character_arg(character_id))
  if not owns(rec, h) or (rec.id ~= h.id and type(rec.owned[h.id]) ~= "table") then return nil end
  return {id = h.id, garage = h.garage, parking = h.parking}
end, {allow = {"online.garage"}})

--- What a character holds: {current, owned = {{id, paid, at, kept, from_player? (bought from a player: when, in Unix
--- seconds)}} (priced apartments, oldest first), spawn_at_home,
--- spawn_inside, inside (the apartment it is in, its own or a host's), guests (how many are in its home)}. Read-only:
--- a character with no record yet holds nothing.
msix.exports.define("holdings", function(character_id)
  character_arg(character_id)
  local ok, rec = pcall(load, character_id)
  rec = ok and rec or nil
  local owned, seen = {}, {}
  for hid, e in pairs(rec and type(rec.owned) == "table" and rec.owned or {}) do
    local h = by_id[hid]
    if h and h.price > 0 and type(e) == "table" then
      seen[hid] = true
      owned[#owned + 1] = {id = hid, paid = math.max(0, math.floor(tonumber(e.paid) or 0)), at = tonumber(e.at) or 0, kept = e.kept == true,
                            from_player = tonumber(e.from_player)}
    end
  end
  local cur = rec and by_id[rec.id]
  if cur and cur.price > 0 and not seen[cur.id] then owned[#owned + 1] = {id = cur.id, paid = 0, at = 0, kept = true} end
  table.sort(owned, function(a, b) if a.at == b.at then return a.id < b.id end return a.at < b.at end)
  local s = session_of[character_id]
  local st = s and live[s]
  return {current = cur and cur.id or nil, owned = owned, spawn_at_home = cur and cur.exterior_spawn and starts_home(rec) or false,
          spawn_inside = cur and enterable(cur) and starts_inside(rec) or false,
          inside = st and st.inside and st.inside.home or nil, guests = st and st.inside and #guests_of(character_id) or 0}
end, OWNERSHIP)

--- The character now owns home_id (online.property, once it took the price). paid: what it paid, in whole dollars (the
--- buy-back price is a share of it). Idempotent: {granted = true} the first time, {already = true} after.
msix.exports.define("grant", function(character_id, home_id, paid)
  local id, h = character_arg(character_id), home_arg(home_id)
  if not offered(h) then error("unavailable: " .. h.name .. " cannot be lived in yet", 0) end
  local rec = ensure(id, true)
  if not rec then error("not-found: no apartments on this server", 0) end
  rec.owned = type(rec.owned) == "table" and rec.owned or {}
  if rec.owned[h.id] then return {already = true} end
  rec.owned[h.id] = {paid = math.max(0, math.floor(tonumber(paid) or 0)), at = now()}
  save(id, rec)
  msix.log.info("homes:", id, "owns", h.id, "(paid", rec.owned[h.id].paid, ")")
  return {granted = true}
end, OWNERSHIP)

-- A free apartment for someone who parts with the home they live in; nil when the server has none.
local function free_apartment()
  local list = {}
  for _, f in ipairs(starters) do if offered(f) and f.price == 0 then list[#list + 1] = f end end
  if #list == 0 then for _, f in ipairs(homes) do if offered(f) and f.price == 0 then list[#list + 1] = f end end end
  return list[1] and list[math.random(#list)] or nil
end
-- The sales a record took part in (transfer), so that none is done twice; the newest 12 are plenty.
local function remember(rec, ref)
  local list = {}
  for r, at in pairs(type(rec.sales) == "table" and rec.sales or {}) do list[#list + 1] = {r, tonumber(at) or 0} end
  table.sort(list, function(a, b) return a[2] > b[2] end)
  rec.sales = {[ref] = os.time()}
  for n = 1, math.min(#list, 11) do rec.sales[list[n][1]] = list[n][2] end
end
-- Takes h away from the character, in one write: when it lived there it moves to a free apartment, and invitations end.
-- The caller has checked ownership and that nobody is inside. Returns what was paid, kept, the new apartment.
local function part_with(id, rec, h, ref)
  local s = session_of[id]
  local st = s and live[s]
  local e = type(rec.owned) == "table" and rec.owned[h.id] or {}
  local paid, kept = math.max(0, math.floor(tonumber(e.paid) or 0)), e.kept == true
  local moved
  if rec.id == h.id then
    moved = free_apartment()
    if not moved then error("unavailable: this server has no free apartment to move you to: keep " .. h.name, 0) end
  end
  if rec.owned then rec.owned[h.id] = nil end
  if ref then remember(rec, ref) end
  if moved then rec.id, rec.since, rec.inside_spawn = moved.id, now(), nil end
  save(id, rec)
  for guest, v in pairs(visits) do
    if v.owner == id and v.home == h.id then
      if v.viewing and v.entered then v.expires = now()  -- somebody is looking at it: they are shown out
      else visits[guest] = nil; refresh_door_of(guest) end
    end
  end
  if moved then
    apply(id, rec)
    knocks[id] = nil
    if st then
      st.home = moved.id
      clear_route(s)
      blip(s, rec)  -- the blip and the door follow; online.property tells the player
    end
    msix.emit("online.home.moved", {character_id = id, home_id = moved.id})
  end
  msix.log.info("homes:", id, "no longer owns", h.id, moved and ("; moved to " .. moved.id) or "")
  return paid, kept, moved
end

--- The character no longer owns home_id (online.property, before it pays the buy-back). Refused while the character
--- is inside it. Selling the home it lives in moves it to a free starter apartment. Returns {paid, kept, moved_to?}.
msix.exports.define("revoke", function(character_id, home_id)
  local id, h = character_arg(character_id), home_arg(home_id)
  if h.price == 0 then error("invalid: " .. h.name .. " is free: there is nothing to sell", 0) end
  local rec = ensure(id, true)
  if not rec or not owns(rec, h) then error("not-owner: you do not own " .. h.name, 0) end
  local s = session_of[id]
  local st = s and live[s]
  if st and st.inside and st.inside.home == h.id then error("busy: leave " .. h.name .. " first", 0) end
  local paid, kept, moved = part_with(id, rec, h)
  return {paid = paid, kept = kept, moved_to = moved and moved.name or nil}
end, OWNERSHIP)

--- A home one character sells to another (online.property's market): `to` owns it, `from` no longer does, both or
--- neither. Two characters are two writes, so each keeps `ref` (the sale's id) with the change it made: called again
--- with the same ref after a stop in between, it only does what is missing. ref = nil: check only, nothing changes.
--- Refused with a code (not-owner, busy, already, unavailable, invalid, not-found) only while nothing has changed; any
--- other error ("failed: ...") means call again. Either character may be offline.
--- Returns {done = true, already?, moved_to?} (moved_to: where the seller lives now, when it was the seller's home).
msix.exports.define("transfer", function(from, to, home_id, paid, ref)
  local h = home_arg(home_id)
  character_arg(from)
  character_arg(to)
  if from == to then error("invalid: that is your own home", 0) end
  if ref ~= nil and (type(ref) ~= "string" or ref == "" or #ref > 64) then error("invalid: no sale", 0) end
  local trec, frec = ensure(to, true), ensure(from, true)
  if not trec or not frec then error("failed: a character's home could not be read", 0) end
  if ref and type(trec.sales) == "table" and trec.sales[ref] then return {done = true, already = true} end
  local moved
  if not (ref and type(frec.sales) == "table" and frec.sales[ref]) then
    if h.price == 0 then error("invalid: " .. h.name .. " is free: there is nothing to sell", 0) end
    if not owns(frec, h) then error("not-owner: that home is no longer the seller's", 0) end
    if type(trec.owned) == "table" and trec.owned[h.id] then error("already: you already own " .. h.name, 0) end
    if not offered(h) then error("unavailable: " .. h.name .. " cannot be lived in yet", 0) end
    for _, st in pairs(live) do
      local v = visits[st.character_id]  -- a visitor who looks at it does not hold up the sale
      if st.inside and st.inside.owner == from and st.inside.home == h.id and not (v and v.viewing) then error("busy: somebody is inside " .. h.name .. " now", 0) end
    end
    if frec.id == h.id and not free_apartment() then error("unavailable: this server has no free apartment for the seller", 0) end
    if not ref then return {done = false} end
    local ok, a, _, m = pcall(part_with, from, frec, h, ref)
    if ok then moved = m
    else
      -- Did the change reach the seller's record? If not (a deleted character, a full disk) nothing happened.
      local again = load(from)
      if not (again and type(again.sales) == "table" and again.sales[ref]) then error("unavailable: the seller's home could not be changed", 0) end
      msix.log.warn("homes: sale", ref, "after the seller's change:", tostring(a))
    end
  end
  trec.owned = type(trec.owned) == "table" and trec.owned or {}
  if trec.owned[h.id] then msix.log.warn("homes: sale", ref, "gives", to, h.id, "which it already has") end
  trec.owned[h.id] = {paid = math.max(0, math.floor(tonumber(paid) or 0)), at = now(), from_player = os.time()}
  remember(trec, ref)
  save(to, trec)
  msix.log.info("homes:", to, "now owns", h.id, "from", from, "sale", ref)
  return {done = true, moved_to = moved and moved.name or nil}
end, OWNERSHIP)

--- Lets a player look inside a home that is for sale while its owner is out or offline (online.property's market): its
--- street door opens for them, once, for viewing_s. Returns the sentence for the player.
msix.exports.define("viewing", function(guest, owner, home_id)
  local h = home_arg(home_id)
  local s = session_of[character_arg(guest)]
  local st = s and live[s]
  if not st then error("no-session: you are not in the world yet", 0) end
  if guest == owner then error("invalid: that is your own home", 0) end
  if not enterable(h) then error("unavailable: " .. h.name .. " has no inside to look at", 0) end
  if st.inside then error("busy: leave the apartment you are in first", 0) end
  local at_home = owner_inside(owner)
  if at_home and at_home.home == h.id then error("busy: the owner is at home. Try again later", 0) end
  local again = VIEW_AGAIN - (now() - (looked[guest .. "|" .. owner .. "|" .. h.id] or -VIEW_AGAIN))
  if again > 0 then error("too-fast: you have just seen this home. Look again in " .. math.ceil(again / 60000) .. " min", 0) end
  limit(guest)
  visits[guest] = {owner = owner, home = h.id, expires = now() + VIEW_WAIT, owner_name = "the seller", viewing = true}
  send_door(s)
  set_route(s, h, "Look inside ~y~" .. h.name .. "~s~.")
  return "The door of " .. h.name .. " is open for you. GPS route set."
end, OWNERSHIP)

--- How far apart two characters stand, in metres, or nil when they are not both in the same world (online.property's
--- offers to a player beside you: that resource has no positions of its own).
msix.exports.define("distance", function(a, b)
  local sa, sb = session_of[character_arg(a)], session_of[character_arg(b)]
  if not sa or not sb or placement(a) ~= placement(b) then return nil end
  local pa, pb = pose(sa), pose(sb)
  if not pa or not pb then return nil end
  return math.sqrt((pa.x - pb.x)^2 + (pa.y - pb.y)^2 + (pa.z - pb.z)^2)
end, OWNERSHIP)

--- The doorstep every player outside (or this character) stands at (online.property's prompts), within radius metres: {{session, character_id, home,
--- x, y, z, own_prompt (the game shows its own way in here), somebody (an owner is at home: the bell can be rung)}}.
msix.exports.define("doorsteps", function(radius, character_id)
  local out, residents = {}, {}
  radius = clamp(radius, 1, 50, 12)
  for _, st in pairs(live) do
    if st.inside and st.inside.owner == st.character_id then residents[st.inside.home] = true end
  end
  for session, st in pairs(live) do
    local p = (not character_id or st.character_id == character_id) and not st.inside and not st.pending and pose(session)
    local best, bestd
    for _, h in ipairs(p and homes or {}) do
      local d = flat(p, h)
      if h.exterior_spawn and not h.withdrawn and d <= radius and math.abs(p.z - h.z) <= 4 and (not bestd or d < bestd) then best, bestd = h, d end
    end
    if best then
      out[#out + 1] = {session = session, character_id = st.character_id, home = best.id, x = best.x, y = best.y, z = best.z,
                       own_prompt = active_door(st) == best, somebody = residents[best.id] == true and enterable(best) ~= false}
    end
  end
  return out
end, OWNERSHIP)

--- The players within radius metres of a character, in the same world, nearest first: {{session, character_id, entity, x, y, z,
--- distance}}.
msix.exports.define("players_near", function(character_id, radius)
  local s, out = session_of[character_arg(character_id)], {}
  local p, here = s and pose(s), s and placement(character_id)
  radius = clamp(radius, 1, 50, 10)
  for other, st in pairs(p and live or {}) do
    local q = other ~= s and placement(st.character_id) == here and pose(other)
    local d = q and math.sqrt((p.x - q.x)^2 + (p.y - q.y)^2 + (p.z - q.z)^2)
    if d and d <= radius then
      out[#out + 1] = {session = other, character_id = st.character_id, entity = q.entity, x = q.x, y = q.y, z = q.z, distance = d}
    end
  end
  table.sort(out, function(a, b) return a.distance < b.distance end)
  return out
end, OWNERSHIP)

--- The bell: ring at the door the character stands at; who is waiting ({{name, session}}); let one of them in.
msix.exports.define("ring", function(character_id)
  local s = session_of[character_arg(character_id)]
  if not s then error("no-session: you are not in the world yet", 0) end
  return ring(s, character_id)
end, OWNERSHIP)
msix.exports.define("waiting", function(character_id)
  local out = {}
  if not owner_inside(character_arg(character_id)) then return out end
  for _, k in pairs(knocks[character_id] or {}) do
    if k.expires > now() then out[#out + 1] = {name = k.name, session = k.session} end
  end
  table.sort(out, function(a, b) return a.name < b.name end)
  return out
end, OWNERSHIP)
msix.exports.define("let_in", function(character_id, target)
  local s = session_of[character_arg(character_id)]
  if not s then error("no-session: you are not in the world yet", 0) end
  return let_in(s, character_id, session_arg(target))
end, OWNERSHIP)

--- Makes an owned (or free) apartment the character's home: online.property's "Set as home". Returns the sentence.
msix.exports.define("pin", function(character_id, home_id)
  local id, h = character_arg(character_id), home_arg(home_id)
  local rec = ensure(id, true)
  if not rec then error("not-found: no apartments on this server", 0) end
  return move_home(session_of[id], id, rec, h)
end, OWNERSHIP)

--- A GPS route to any apartment's street door (online.property's "Show on map"). Needs the character in the world.
msix.exports.define("route", function(character_id, home_id)
  local id, h = character_arg(character_id), home_arg(home_id)
  local s = session_of[id]
  if not s then error("no-session: you are not in the world yet", 0) end
  set_route(s, h, "Go to ~y~" .. h.name .. "~s~.")
  return "GPS route to " .. h.name .. " set."
end, OWNERSHIP)

--- Start at Home and Start Inside (online.property's settings). settings = {spawn_at_home = bool?, spawn_inside = bool?}.
msix.exports.define("settings", function(character_id, settings)
  local id = character_arg(character_id)
  local s = session_of[id]
  if not s then error("no-session: you are not in the world yet", 0) end
  if type(settings) ~= "table" then error("invalid: no settings", 0) end
  local text
  if type(settings.spawn_inside) == "boolean" then text = set_inside(s, id, settings.spawn_inside)
  elseif type(settings.spawn_at_home) == "boolean" then text = set_spawn(s, id, settings.spawn_at_home)
  else error("invalid: no settings", 0) end
  return text
end, OWNERSHIP)

--- The apartment a character is inside now (its own or a host's), for online.furniture: {home, name, owner, own, session,
--- interior, inside = {x, y, z, heading}, radius, below, above} (the interior's zone), or nil when not inside one.
msix.exports.define("room_of", function(character_id)
  character_arg(character_id)
  local s = session_of[character_id]
  local st = s and live[s]
  local inn = st and st.inside
  local h = inn and home_by(inn.home)
  local i = h and h.interior
  if not i or trials[inn.home] then return nil end  -- a surveyor's home-try is nobody's home
  return {home = h.id, name = h.name, owner = inn.owner, own = inn.owner == character_id, session = s, interior = i.id,
          inside = {x = i.inside.x, y = i.inside.y, z = i.inside.z, heading = wrap(i.inside.heading)},
          radius = i.radius, below = i.below, above = i.above}
end, FURNISHING)

--- online.garage parked the owner's personal vehicle at its home's garage point: the owner goes inside the way the door
--- takes them (the game waits until they are on foot, up to 10 s). Returns the apartment's name.
msix.exports.define("enter_from_garage", function(character_id)
  local id = character_arg(character_id)
  local s = session_of[id]
  local st = s and live[s]
  if not st then error("no-session: you are not in the world yet", 0) end
  if st.inside then error("busy: already inside", 0) end
  local h = by_id[st.home or ""]
  if not (h and h.garage and enterable(h)) then error("unavailable: your home has no garage", 0) end
  local p = pose(s)
  if not p or flat(p, h.garage) > GARAGE_M or math.abs(p.z - h.garage.z) > 3 then error("too-far: drive up to your garage", 0) end
  st.trial = nil
  send_move(s, "inside")
  msix.log.info("homes:", id, "in through the garage of", h.id)
  return h.name
end, OWNERSHIP)
