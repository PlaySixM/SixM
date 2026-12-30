-- online.garage: the SixM Online personal vehicle. One per character, kept by the gameplay vehicle service
-- (msix.vehicles.register / owned / spawn), so it survives restarts.
--
--   pv <session>                  your personal vehicle (model, state, saved paint and part slots)
--   pv-register <session> [slots] the car you drive becomes your personal vehicle (model, and the paint and part
--                                 slot items the SixM Menu read from the game: "SLOT:ITEM,..." in hex). It replaces
--                                 your previous personal vehicle.
--   pv-request <session>          delivers it beside you, taking the previous copy off the street. A destroyed one is
--                                 replaced for free (insurance) and delivered.
--   pv-release <session>          it is no longer your personal vehicle (taken off the street and forgotten)
--
-- SixM Menu (F8) > Online > Personal Vehicle calls online.garage.get / register / request / release (UI methods served
-- by these commands). On entering the world the personal vehicle is delivered near the player (the home's parking
-- point when the player started at home and the home has one), with a personal-vehicle blip that follows it.
local cfg = msix.config or {}
local SOURCE = "online.garage"
local cooldown_ms = math.max(1, math.min(300, cfg.request_cooldown_s or 10)) * 1000
local distance = math.max(4, cfg.deliver_distance_m or 8)
local clearance = math.max(4, cfg.vehicle_clearance_m or 6)
local home_radius = math.max(5, cfg.home_radius_m or 60)
local settle_ms = math.max(0, cfg.settle_ms or 3000)
local join_timeout_ms = math.max(10, cfg.join_timeout_s or 180) * 1000
local max_slots = math.max(0, math.min(64, math.floor(cfg.max_slots or 64)))  -- 64: shared/vehicle_look.hpp maxSlots
local idle_despawn_s = math.max(0, math.floor(cfg.idle_despawn_s or 0))
local blip_ms = math.max(500, cfg.blip_refresh_ms or 2000)

local cooldowns = {}  -- character id -> next allowed request (ms)
local online = {}     -- character id -> {session, vehicle_id?, blip = {x, y, z}?}
local pending = {}    -- session -> {character_id, since, first_pose_at?}: delivery on join

local function character(session)
  local id = msix.resources.call("gameplay.characters", "character_of", session)
  if not id then error("no-character: the session has no active character", 0) end
  return id
end
local function notify(session, text) pcall(msix.ui.send, {session = session, name = "online.notify", data = {text = text}}) end
local function label(model)
  local ok, models = pcall(msix.vehicles.models)
  local m = ok and models and models[model]
  return m and m.label or model
end

-- ---- the saved look: paint and part slot items --------------------------------------------------------------------
-- "SLOT:ITEM,SLOT:ITEM" with hex numbers (1-8 digits each), as the SixM Menu reads them with the game's
-- _GET_CURRENT_MOD_ITEM_IN_SLOT_ON_VEHICLE, optionally after the kit preset and ';' ("PRESET;SLOT:ITEM,..."). Stored in
-- the canonical form every SixM game shares (0.2.43, shared/vehicle_look.hpp): 8 upper-case digits, slot order kept,
-- a repeated slot keeps its first item, empty items, a zero preset and the tracker slot (8C570222, which ViceHook takes
-- off every SixM car) dropped. The server sends this look to every player who sees the car (vehicle.look). Anything
-- else is refused: nothing from a client reaches the database unchecked.
local TRACKER_SLOT = 0x8C570222
local function parse_slots(text)
  if text == nil or text == "" then return "", 0 end
  if type(text) ~= "string" or #text > 18 * 128 then error("invalid: the paint and part list is not valid", 0) end
  local prefix = ""
  local preset_text, rest = text:match("^([^;]*);(.*)$")
  if preset_text then
    if not preset_text:match("^%x%x?%x?%x?%x?%x?%x?%x?$") then error("invalid: the paint and part list is not valid", 0) end
    local preset = tonumber(preset_text, 16)
    if preset ~= 0 then prefix = string.format("%08X;", preset) end
    text = rest
  end
  if text == "" then return prefix, 0 end
  local out, seen, n = {}, {}, 0
  for pair in text:gmatch("[^,]+") do
    local slot, item = pair:match("^(%x%x?%x?%x?%x?%x?%x?%x?):(%x%x?%x?%x?%x?%x?%x?%x?)$")
    if not slot then error("invalid: the paint and part list is not valid", 0) end
    local s, i = tonumber(slot, 16), tonumber(item, 16)
    if s ~= 0 and i ~= 0 and s ~= TRACKER_SLOT and not seen[s] then
      seen[s] = true
      n = n + 1
      if n > max_slots then error("invalid: at most " .. max_slots .. " paint and part slots are saved", 0) end
      out[#out + 1] = string.format("%08X:%08X", s, i)
    end
  end
  if text:find(",,", 1, true) or text:sub(1, 1) == "," or text:sub(-1) == "," then error("invalid: the paint and part list is not valid", 0) end
  return prefix .. table.concat(out, ","), n
end

-- ---- the personal vehicle -------------------------------------------------------------------------------------------
local function is_pv(v) return not v.temporary and type(v.metadata) == "table" and v.metadata.resource == SOURCE end
-- The character's garage (2.0, 12-17): every registered car is kept; one is the active personal vehicle (Request
-- delivers it, it comes on join). Oldest first, so the numbers in /pv-list stay put.
local function fleet_of(id)
  local list = {}
  for _, v in ipairs(msix.vehicles.owned({character_id = id})) do if is_pv(v) then list[#list + 1] = v end end
  table.sort(list, function(a, b)
    local ra, rb = tonumber(a.metadata.registered_at) or 0, tonumber(b.metadata.registered_at) or 0
    if ra == rb then return (a.created_at or 0) < (b.created_at or 0) end
    return ra < rb
  end)
  return list
end
-- The active one: marked active (the newest mark wins), else the newest (a garage from before 2.0 has one car).
local function pv_of(id)
  local fleet, best = fleet_of(id), nil
  for _, v in ipairs(fleet) do if v.metadata.active == true then best = v end end
  return best or fleet[#fleet]
end
local base_slots = math.max(1, math.floor(tonumber(cfg.base_slots) or 2))
local per_home = math.max(0, math.floor(tonumber(cfg.slots_per_home) or 4))
local max_cars = math.max(1, math.floor(tonumber(cfg.max_cars) or 8))
-- How many cars the character may keep: base_slots, plus slots_per_home for every home they own (online.homes), at
-- most max_cars (the vehicle service's [vehicles] max_per_owner caps it too).
local function capacity(id)
  local homes = 0
  local ok, h = pcall(msix.resources.call, "online.homes", "holdings", id)
  if ok and type(h) == "table" and type(h.owned) == "table" then homes = #h.owned end
  return math.min(max_cars, base_slots + per_home * homes)
end
local function occupied_by_other(v, except)
  for _, occupant in ipairs(v.seats or {}) do
    if occupant and occupant ~= except then return true end
  end
  return false
end
local function describe(v)
  if not v then return {vehicle = nil} end
  local look = type(v.metadata.look) == "string" and v.metadata.look or ""
  local slots = 0
  for _ in look:gsub("^[^;]*;", ""):gmatch("[^,]+") do slots = slots + 1 end  -- the preset is not a slot
  return {vehicle = {vehicle_id = v.vehicle_id, model = v.model, label = label(v.model), state = v.state,
                     slots = slots, look = look, plate = v.plate}}
end

-- ---- the map blip (blip_style_personal_vehicle; shared/presentation.hpp blipStyle "vehicle") -----------------------
local function send_blip(session, v)
  local list = {}
  if v and v.state == "spawned" and v.location then
    list = {{id = "pv", kind = "vehicle", x = v.location.x, y = v.location.y, z = v.location.z}}
  end
  pcall(msix.ui.send, {session = session, name = "online.blips", data = {layer = "vehicle", blips = list}})
end
local function track(id, v)
  local o = online[id]
  if not o then return end
  if not v or o.vehicle_id ~= v.vehicle_id or o.generation ~= tostring(v.generation) then
    o.at_garage, o.leaving_garage = nil, nil
  end
  o.vehicle_id = v and v.state == "spawned" and v.vehicle_id or nil
  o.generation = o.vehicle_id and tostring(v.generation) or nil
  o.blip = o.vehicle_id and {x = v.location.x, y = v.location.y, z = v.location.z} or nil
  send_blip(o.session, v)
end
msix.timer.every(blip_ms, function()
  for id, o in pairs(online) do
    if o.vehicle_id then
      local ok, v = pcall(msix.vehicles.get, {vehicle_id = o.vehicle_id})
      if not ok or not v or v.state ~= "spawned" then
        track(id, nil)
      elseif not o.blip or (v.location.x - o.blip.x)^2 + (v.location.y - o.blip.y)^2 > 25 then
        track(id, v)
      end
    end
  end
end)
-- The online owner of the copy an event names. A redelivery despawns and spawns the same vehicle id: an event of the
-- old generation must not take the new copy's blip away.
local function owner_of(e)
  for id, o in pairs(online) do
    if o.vehicle_id == e.vehicle_id and (e.generation == nil or tostring(e.generation) == o.generation) then return id, o end
  end
end
msix.on("gameplay.vehicle.destroyed", function(e)
  local id, o = owner_of(e)
  if not id then return end
  track(id, nil)
  notify(o.session, "Your personal vehicle was ~r~destroyed~s~. Request it again from the SixM Menu: the replacement is free.")
end)
for _, name in ipairs({"gameplay.vehicle.despawned", "gameplay.vehicle.removed"}) do
  msix.on(name, function(e)
    local id = owner_of(e)
    if id then track(id, nil) end
  end)
end

-- ---- delivery -------------------------------------------------------------------------------------------------------
local function too_close(a, b, d)
  local dx, dy, dz = a.x - b.x, a.y - b.y, a.z - b.z
  return dx * dx + dy * dy + dz * dz < d * d
end
local function clear_of(spot, fleet, peers, except)
  for _, car in ipairs(fleet) do
    if car.vehicle_id ~= except and car.location and (car.location.world or "") == spot.world and too_close(spot, car.location, clearance) then return false end
  end
  for _, peer in ipairs(peers) do
    if too_close(spot, peer, 3) then return false end
  end
  return true
end
-- Beside the player. Near the player's own home, its surveyed garage then parking point first. Otherwise a ring that
-- starts BEHIND the player, then the sides, the front last (12-17 fix: a player who joins at a doorstep faces the
-- building, so "8 m ahead" put the car inside the hotel), then farther out. Like vehicles.freeroam's spawncar, this
-- only knows server-tracked cars and players; terrain and buildings are the game's.
local ring_order = {180, 90, 270, 0}
local function delivery_spot(session, id, p, except)
  local instance = msix.instances.of({character_id = id}).instance
  local fleet = msix.vehicles.spawned()
  local peers = msix.world.visible_players({session = session}) or {}
  local okh, home = pcall(msix.resources.call, "online.homes", "home_of", id)
  if okh and home and (p.x - home.x)^2 + (p.y - home.y)^2 <= home_radius * home_radius then
    for _, key in ipairs({"garage", "parking"}) do
      local at = home[key]
      if at then
        local spot = {x = at.x, y = at.y, z = at.z, heading = at.heading or p.heading, world = instance}
        if clear_of(spot, fleet, peers, except) then return spot end
      end
    end
  end
  for i = 0, 11 do
    local radius = i < 4 and distance or (i < 8 and distance + clearance or distance + 2 * clearance)
    local angle = math.rad(p.heading + ring_order[i % 4 + 1] + (i >= 4 and 45 or 0))
    local spot = {x = p.x + radius * math.sin(angle), y = p.y + radius * math.cos(angle), z = p.z,
                  heading = p.heading, world = instance}
    if clear_of(spot, fleet, peers, except) then return spot end
  end
  error("occupied: no clear spot near you for your personal vehicle", 0)
end
local function pose(session)
  local p = msix.world.player_pose({session = session})
  if not p then error("no-session: you are not in the world yet", 0) end
  return p
end
-- Takes the copy on the street away (not if someone else sits in it). The caller may be in it: they get out.
local function take_off_street(v, id, reason)
  if v.state ~= "spawned" then return v end
  if occupied_by_other(v, id) then error("occupied: someone is in your personal vehicle", 0) end
  local seat = msix.vehicles.seat_of({character_id = id})
  if seat and seat.vehicle_id == v.vehicle_id then msix.vehicles.leave({character_id = id, reason = "exited"}) end
  return msix.vehicles.despawn({vehicle_id = v.vehicle_id, reason = reason})
end
-- Delivers v (stored or destroyed) beside the player. Returns the spawned vehicle and whether insurance replaced it.
local function deliver(session, id, v, where, active)
  local claimed = false
  if v.state == "destroyed" then
    v = msix.vehicles.repair({vehicle_id = v.vehicle_id})  -- insurance: free for now
    claimed = true
  end
  where = where or delivery_spot(session, id, pose(session), v.vehicle_id)
  v = msix.vehicles.spawn({vehicle_id = v.vehicle_id, location = where, bound_to = id, idle_despawn_s = idle_despawn_s})
  if active ~= false then track(id, v) end
  return v, claimed
end
-- A phone order can be miles from its buyer. Check everyone at the destination, including
-- the buyer, since visible_players is limited to the buyer's current view.
local function deliver_home(id, v, points, active)
  local o = online[id]
  if not o then return end
  local world = msix.instances.of({character_id = id}).instance
  if type(world) ~= "string" or world:sub(1, 5) == "home:" then return end
  local peers, present = {}, false
  for _, player in ipairs(msix.session.list()) do
    if player.character_id then
      local p = msix.world.player_pose({session = player.session})
      if p then
        if player.character_id == id and player.session == o.session then
          present = true
          peers[#peers + 1] = p
        elseif msix.instances.of({character_id = player.character_id}).instance == world then
          peers[#peers + 1] = p
        end
      end
    end
  end
  if not present then return end
  local fleet = msix.vehicles.spawned()
  for _, kind in ipairs({"garage", "parking"}) do
    local at = points[kind]
    if at then
      local spot = {x = at.x, y = at.y, z = at.z, heading = at.heading or 0, world = world}
      if clear_of(spot, fleet, peers, v.vehicle_id) then
        local delivered = deliver(o.session, id, v, spot, active)
        -- A newly seated driver must leave the bay before the drive-in trigger can fire.
        if active then o.leaving_garage = points.id end
        return delivered
      end
    end
  end
end
local function gate(id)
  local now = msix.time.now_ms()
  if (cooldowns[id] or 0) > now then error("too-fast: wait a few seconds before asking again", 0) end
  cooldowns[id] = now + cooldown_ms
end

-- ---- commands (and the SixM Menu's UI methods) ------------------------------------------------------------------------
local function get(session)
  return describe(pv_of(character(session)))
end

local function register(session, slots_text)
  local id = character(session)
  local seat = msix.vehicles.seat_of({character_id = id})
  if not seat then error("not-found: get in the vehicle you want to register first", 0) end
  if seat.seat ~= 0 then error("invalid: drive the vehicle you want to register (driver's seat)", 0) end
  local car = msix.vehicles.get({vehicle_id = seat.vehicle_id})
  if not car.owner or car.owner.kind ~= "character" or car.owner.id ~= id then
    error("not-owner: you can only register a vehicle you spawned or own", 0)
  end
  local m = msix.vehicles.models()[car.model]
  if not m or m.support == "planned" then error("unsupported: this model is not on the server's vehicle list", 0) end
  if m.restricted then error("restricted: emergency and job vehicles cannot be personal vehicles", 0) end
  local look, n = parse_slots(slots_text)
  if n == 0 then msix.log.info("garage: character", id, "registered", car.model, "without paint or part slots (model only)") end
  local meta = {resource = SOURCE, look = look, registered_at = os.time() * 1000 + (msix.time.now_ms() % 1000)}
  local current = pv_of(id)
  gate(id)  -- every register writes the database, re-saving your own car included
  if is_pv(car) and current and current.vehicle_id ~= car.vehicle_id then
    -- A car already in your garage (not the active one): make it active, save its look; never a duplicate record.
    local m = {} for k, x in pairs(car.metadata) do m[k] = x end
    m.look, m.active = look, true
    local cm = {} for k, x in pairs(current.metadata) do cm[k] = x end
    cm.active = false
    msix.vehicles.set_metadata({vehicle_id = current.vehicle_id, metadata = cm})
    if not (current.state == "spawned" and occupied_by_other(current, id)) then pcall(take_off_street, current, id, "stored") end
    local v = msix.vehicles.set_metadata({vehicle_id = car.vehicle_id, metadata = m})
    track(id, v.state == "spawned" and v or nil)
    local out = describe(v)
    out.text = string.format("%s is your personal vehicle again: %d paint and part slots saved", label(car.model), n)
    return out
  end
  if current and current.vehicle_id == car.vehicle_id then
    -- Your personal vehicle itself: keep it and its place in the garage, save its look as it is now.
    local m = {} for k, x in pairs(current.metadata) do m[k] = x end
    m.look, m.active = look, true
    current = msix.vehicles.set_metadata({vehicle_id = car.vehicle_id, metadata = m})
    local out = describe(current)
    out.text = string.format("Saved your %s: %d paint and part slots", label(car.model), n)
    return out
  end
  local fleet, cap = fleet_of(id), capacity(id)
  if #fleet >= cap then
    error(string.format("full: your garage holds %d cars. Release one (/pv-list, /pv-release <number>)%s", cap,
                        #fleet < max_cars and per_home > 0 and " or buy a home for more space" or ""), 0)
  end
  meta.active = true
  local v = msix.vehicles.register({character_id = id, model = car.model, metadata = meta,
                                    request_key = "pv:" .. id .. ":" .. tostring(meta.registered_at)})
  if current then
    -- The previous personal vehicle stays in your garage (stored), no longer the active one.
    local m = {} for k, x in pairs(current.metadata) do m[k] = x end
    m.active = false
    pcall(msix.vehicles.set_metadata, {vehicle_id = current.vehicle_id, metadata = m})
    if not (current.state == "spawned" and occupied_by_other(current, id)) then pcall(take_off_street, current, id, "stored") end
  end
  track(id, nil)
  local out = describe(v)
  out.text = string.format("%s is your personal vehicle (%s), car %d of %d in your garage. Request it from the SixM Menu; it is delivered when you join.",
                           label(car.model), n > 0 and (n .. " paint and part slots") or "model only", #fleet + 1, cap)
  return out
end

local function request(session)
  local id = character(session)
  local v = pv_of(id)
  if not v then error("not-found: you have no personal vehicle. Drive one and choose Register This Vehicle", 0) end
  local seat = msix.vehicles.seat_of({character_id = id})
  if v.state == "spawned" and seat and seat.vehicle_id == v.vehicle_id then error("invalid: you are in your personal vehicle", 0) end
  -- The spot first: with no clear spot the car stays where it is and the cooldown is not used up.
  local where = delivery_spot(session, id, pose(session), v.vehicle_id)
  gate(id)
  pending[session] = nil
  v = take_off_street(v, id, "redelivered")
  local claimed
  v, claimed = deliver(session, id, v, where)
  local out = describe(v)
  out.text = (claimed and "Insurance replaced your " or "Your ") .. label(v.model) .. " is parked beside you."
  notify(session, (claimed and "Insurance replaced your personal vehicle. " or "") .. "Your ~b~" .. label(v.model) .. "~s~ is parked nearby.")
  return out
end

-- Car `which` of the garage (its /pv-list number, or a vehicle id), or the active one.
local function pick(id, which)
  local fleet = fleet_of(id)
  if which == nil or which == "" then
    local v = pv_of(id)
    if not v then error("not-found: you have no personal vehicle", 0) end
    return v, fleet
  end
  local n = tonumber(which)
  if n and fleet[math.floor(n)] then return fleet[math.floor(n)], fleet end
  for _, v in ipairs(fleet) do if v.vehicle_id == which then return v, fleet end end
  error("not-found: you have no car " .. tostring(which) .. " in your garage (/pv-list)", 0)
end
local function list(session)
  local id = character(session)
  local fleet, active = fleet_of(id), pv_of(id)
  local cars = {}
  for i, v in ipairs(fleet) do
    local d = describe(v).vehicle
    d.number, d.active = i, active ~= nil and v.vehicle_id == active.vehicle_id
    cars[#cars + 1] = d
  end
  local cap = capacity(id)
  local lines = {}
  for _, c in ipairs(cars) do
    lines[#lines + 1] = string.format("%d. %s%s (%s)", c.number, c.label, c.active and " [personal vehicle]" or "", c.state)
  end
  return {cars = cars, capacity = cap,
          text = #cars == 0 and ("Your garage is empty (room for " .. cap .. "). Drive a car you own and choose Register.")
                 or (string.format("Garage %d/%d: ", #cars, cap) .. table.concat(lines, "; "))}
end
local function select_car(session, which)
  local id = character(session)
  local v, fleet = pick(id, which)
  local current = pv_of(id)
  if current and current.vehicle_id == v.vehicle_id then
    local out = describe(v); out.text = label(v.model) .. " is already your personal vehicle."; return out
  end
  gate(id)
  if current then
    if current.state == "spawned" and occupied_by_other(current, id) then error("occupied: someone is in your current personal vehicle", 0) end
    local m = {} for k, x in pairs(current.metadata) do m[k] = x end
    m.active = false
    msix.vehicles.set_metadata({vehicle_id = current.vehicle_id, metadata = m})
    pcall(take_off_street, current, id, "stored")
  end
  local m = {} for k, x in pairs(v.metadata) do m[k] = x end
  m.active = true
  v = msix.vehicles.set_metadata({vehicle_id = v.vehicle_id, metadata = m})
  track(id, v.state == "spawned" and v or nil)
  local out = describe(v)
  out.text = label(v.model) .. " is your personal vehicle now. Request it from the SixM Menu to have it delivered."
  return out
end
local function release(session, which)
  local id = character(session)
  local v = pick(id, which)
  local was_active = pv_of(id)
  take_off_street(v, id, "released")
  msix.vehicles.remove({vehicle_id = v.vehicle_id})
  if was_active and was_active.vehicle_id == v.vehicle_id then
    track(id, nil)
    local nxt = pv_of(id)  -- the newest left becomes the personal vehicle
    if nxt then
      local m = {} for k, x in pairs(nxt.metadata) do m[k] = x end
      m.active = true
      pcall(msix.vehicles.set_metadata, {vehicle_id = nxt.vehicle_id, metadata = m})
    end
  end
  return {vehicle = nil, text = label(v.model) .. " is no longer in your garage"}
end

-- A command serves a typed command and, through msix.ui.register_method, a SixM Menu request: then its failures are
-- page errors with the reason (msix.ui.error), not "the server could not handle this request".
local function serve(fn)
  return function(args)
    local serving, call = pcall(msix.ui.call)
    local params = serving and type(call) == "table" and type(call.params) == "table" and call.params or {}
    local ok, r = pcall(fn, args, params)
    if ok then return r end
    if not serving then error(r, 0) end
    local msg = tostring(r)
    local code = msg:match("^([a-z][a-z%-]*):") or "failed"
    return msix.ui.error((code:gsub("%-", "_")), msg)
  end
end
msix.commands.register("pv", "pv <session>: your personal vehicle", serve(function(args) return get(args[1]) end))
msix.commands.register("pv-register", "pv-register <session> [slots]: the car you drive becomes your personal vehicle",
  serve(function(args, params) return register(args[1], params.slots ~= nil and params.slots or args[2]) end))
msix.commands.register("pv-request", "pv-request <session>: deliver your personal vehicle beside you",
  serve(function(args) return request(args[1]) end))
msix.commands.register("pv-list", "pv-list <session>: the cars in your garage", serve(function(args) return list(args[1]) end))
msix.commands.register("pv-select", "pv-select <session> <number>: make a car from your garage your personal vehicle",
  serve(function(args, params) return select_car(args[1], args[2] or params.number or params.vehicle_id) end))
msix.commands.register("pv-release", "pv-release <session> [number]: give up your personal vehicle (or car <number> of your garage)",
  serve(function(args, params) return release(args[1], args[2] or params.number or params.vehicle_id) end))
msix.ui.register_method({method = "online.garage.get", command = "pv"})
msix.ui.register_method({method = "online.garage.register", command = "pv-register"})
msix.ui.register_method({method = "online.garage.request", command = "pv-request"})
msix.ui.register_method({method = "online.garage.release", command = "pv-release"})
msix.ui.register_method({method = "online.garage.list", command = "pv-list"})
msix.ui.register_method({method = "online.garage.select", command = "pv-select"})

-- ---- cars bought elsewhere (2.1, online.dealer: the phone's SixM app dealer site) -----------------------------------
-- Exports for the resources in config grant_resources (default online.dealer). None of them moves money: the seller
-- checks first (check), takes the price, then grants; a refused grant is the seller's to refund.
--   room(character_id)                          -> {cars, capacity}
--   homes(character_id)                         -> {{id, name, garage}}: the priced homes it owns (online.homes
--                                                  holdings), garage = the home has a garage or parking point
--   check(character_id, {model, session?})      -> true, or the error grant would give before anything is written
--                                                  (unsupported, full; with a session: no-session, occupied)
--   grant(character_id, {model, look?, key, session?, home?, colour?})
--       registers a new garage car (metadata.resource = online.garage, so /pv-list shows it) with the look in the
--       shared form (parse_slots). With a session it becomes the personal vehicle and is delivered beside the player
--       (a failed delivery leaves it stored: Request brings it). With home, try that owned address's surveyed garage
--       then parking point, otherwise keep it stored. Only the first car becomes active on home delivery.
--       colour: the seller's colour slot (metadata.colour). Idempotent on
--       key: the same key gives the car it made the first time.
--       -> {vehicle_id, model, label, look, active, delivered, already?, text}
local GRANTERS = {allow = type(cfg.grant_resources) == "table" and cfg.grant_resources or {"online.dealer"}}
local function character_arg(id)
  if type(id) ~= "string" or id == "" or #id > 64 then error("invalid: no character", 0) end
  return id
end
local function model_arg(model)
  local ok, models = pcall(msix.vehicles.models)
  local m = ok and type(models) == "table" and type(model) == "string" and models[model]
  if not m or m.support == "planned" then error("unsupported: this model is not on the server's vehicle list", 0) end
  return m
end
local function room_check(id)
  local n, cap = #fleet_of(id), capacity(id)
  if n >= cap then
    error(string.format("full: your garage holds %d cars. Release one (/pv-list, /pv-release <number>)%s", cap,
                        n < max_cars and per_home > 0 and " or buy a home for more space" or ""), 0)
  end
end
msix.exports.define("room", function(character_id)
  local id = character_arg(character_id)
  return {cars = #fleet_of(id), capacity = capacity(id)}
end, GRANTERS)
msix.exports.define("homes", function(character_id)
  local id = character_arg(character_id)
  local okh, h = pcall(msix.resources.call, "online.homes", "holdings", id)
  local okc, cat = pcall(msix.resources.call, "online.homes", "catalogue")
  local by = {}
  for _, c in ipairs(okc and type(cat) == "table" and cat or {}) do by[c.id] = c end
  local out = {}
  for _, e in ipairs(okh and type(h) == "table" and type(h.owned) == "table" and h.owned or {}) do
    local c = by[e.id]
    if c then out[#out + 1] = {id = c.id, name = c.name, garage = c.garage == true or c.parking == true} end
  end
  return out
end, GRANTERS)
msix.exports.define("check", function(character_id, opts)
  local id = character_arg(character_id)
  opts = type(opts) == "table" and opts or {}
  model_arg(opts.model)
  room_check(id)
  if opts.session ~= nil then delivery_spot(opts.session, id, pose(opts.session)) end
  return true
end, GRANTERS)
msix.exports.define("grant", function(character_id, opts)
  local id = character_arg(character_id)
  opts = type(opts) == "table" and opts or {}
  local key = opts.key
  if type(key) ~= "string" or key == "" or #key > 160 then error("invalid: no request key", 0) end
  for _, v in ipairs(fleet_of(id)) do
    if v.metadata.grant_key == key then
      local d = describe(v).vehicle
      return {vehicle_id = v.vehicle_id, model = v.model, label = d.label, look = d.look, active = v.metadata.active == true,
              delivered = v.state == "spawned", already = true, text = d.label .. " is already in your garage."}
    end
  end
  model_arg(opts.model)
  local look = parse_slots(opts.look)
  room_check(id)
  local home, points = opts.home
  if home ~= nil then
    if opts.session ~= nil or type(home) ~= "string" or home == "" or #home > 64 then error("invalid: choose one delivery destination", 0) end
    points = msix.resources.call("online.homes", "garage_of", id, home)
    if type(points) ~= "table" or points.id ~= home then error("no-garage: that home is not yours", 0) end
  end
  local current = pv_of(id)
  local active = opts.session ~= nil or current == nil
  local meta = {resource = SOURCE, look = look, registered_at = os.time() * 1000 + (msix.time.now_ms() % 1000),
                active = active, grant_key = key, home = home,
                colour = tonumber(opts.colour) and math.max(0, math.min(255, math.floor(tonumber(opts.colour)))) or nil}
  local v = msix.vehicles.register({character_id = id, model = opts.model, metadata = meta, request_key = "pv-grant:" .. key})
  if active and current then
    local m = {} for k, x in pairs(current.metadata) do m[k] = x end
    m.active = false
    pcall(msix.vehicles.set_metadata, {vehicle_id = current.vehicle_id, metadata = m})
    if not (current.state == "spawned" and occupied_by_other(current, id)) then pcall(take_off_street, current, id, "stored") end
    track(id, nil)
  end
  local delivered = false
  if home then
    -- A pending join must not recall the purchase to the buyer or undo a storage fallback.
    if active and online[id] then pending[online[id].session] = nil end
    local ok, dv = pcall(deliver_home, id, v, points, active)
    if ok and dv then v, delivered = dv, true
    elseif not ok then msix.log.warn("garage: home delivery failed for", id, home, tostring(dv)) end
  elseif opts.session ~= nil then
    pending[opts.session] = nil
    local ok, dv = pcall(deliver, opts.session, id, v)
    if ok then v, delivered = dv, true
    else msix.log.warn("garage: a granted", opts.model, "for", id, "was not delivered:", tostring(dv)) end
  end
  local name = label(v.model)
  local text
  if delivered and home then text = "Your " .. name .. " is parked at your chosen home."
  elseif delivered then text = "Your " .. name .. " is parked beside you."
  elseif opts.session ~= nil then text = "Your " .. name .. " is in your garage: request it from the SixM Menu."
  else text = "Your " .. name .. " is waiting in your garage" .. (active and "." or ": choose it with /pv-list and /pv-select.") end
  msix.log.info("garage:", id, "was granted", v.model, v.vehicle_id, delivered and (home and ("(at " .. home .. ")") or "(delivered)") or "(stored)")
  return {vehicle_id = v.vehicle_id, model = v.model, label = name, look = look, active = active, delivered = delivered, text = text}
end, GRANTERS)

-- ---- on entering the world --------------------------------------------------------------------------------------------
msix.on("session.character_activated", function(e)
  if not e.session or not e.character_id then return end
  online[e.character_id] = {session = e.session}
  -- A resumed session (a short connection hiccup) is not a new arrival: the car stays where it was parked.
  if cfg.deliver_on_join ~= false and not e.resumed then
    pending[e.session] = {character_id = e.character_id, since = msix.time.now_ms()}
  elseif e.resumed then
    local v = pv_of(e.character_id)
    if v and v.state == "spawned" then pcall(track, e.character_id, v) end
  end
end)
local function gone(e)
  if e.session then pending[e.session] = nil end
  for id, o in pairs(online) do if o.session == e.session then online[id] = nil end end
end
msix.on("session.character_deactivated", gone)
msix.on("session.suspended", gone)
msix.on("session.closed", gone)

-- The server has a position for the player only once the game placed them in the shared world: wait for it, let it
-- settle, then deliver. A personal vehicle still on the street (back within [vehicles] owner_grace_s) stays where it is.
msix.timer.every(1000, function()
  local now = msix.time.now_ms()
  for session, j in pairs(pending) do
    if now - j.since > join_timeout_ms then
      pending[session] = nil
      msix.log.info("garage: no delivery for", j.character_id, "(never appeared in the world)")
    else
      local okp, p = pcall(msix.world.player_pose, {session = session})
      if okp and p then
        j.first_pose_at = j.first_pose_at or now
        -- Inside a private home (online.homes instance "home:<owner>"): wait until the player is back outside, or
        -- the car would be made in the private world and be gone at the door.
        local oki, inst = pcall(msix.instances.of, {character_id = j.character_id})
        local where = oki and type(inst) == "table" and inst.instance or ""
        if type(where) == "string" and where:sub(1, 5) == "home:" then
          j.first_pose_at, j.since = now, now  -- settle again once they are out (in the world: no join timeout)
        elseif now - j.first_pose_at >= settle_ms then
          do
            pending[session] = nil
            local ok, err = pcall(function()
              local v = pv_of(j.character_id)
              if not v then return end
              if v.state == "spawned" then
                -- Still on the street from the last visit ([vehicles] owner_grace_s): near the player it stays; far
                -- away (a quick rejoin somewhere else) it is brought over.
                local l = v.location
                if l and (l.world or "") == where and (p.x - l.x)^2 + (p.y - l.y)^2 <= home_radius * home_radius then
                  return track(j.character_id, v)
                end
                v = take_off_street(v, j.character_id, "redelivered")
              end
              if v.state == "destroyed" and cfg.insure_on_join == false then
                return notify(session, "Your personal vehicle was destroyed. Request it from the SixM Menu: the replacement is free.")
              end
              local claimed
              v, claimed = deliver(session, j.character_id, v)
              local l = v.location or {}
              msix.log.info("garage: delivered", j.character_id, v.vehicle_id, "on join at",
                            string.format("%.1f,%.1f,%.1f", l.x or 0, l.y or 0, l.z or 0))
              notify(session, "Your ~b~" .. label(v.model) .. "~s~ is parked nearby" .. (claimed and " (insurance replaced it)." or "."))
            end)
            if not ok then
              msix.log.warn("garage: delivery on join failed for", j.character_id, err)
              if not j.retried then
                -- One more try 10 s later (a busy spot, a car still despawning).
                pending[session] = {character_id = j.character_id, since = j.since, retried = true, first_pose_at = now + 10000 - settle_ms}
              else
                notify(session, "Your personal vehicle could not be delivered here. Request it from the SixM Menu.")
              end
            end
          end
        end
      end
    end
  end
end)

-- ---- the home's garage (0.2.43) -----------------------------------------------------------------------------------------
-- Driving your personal vehicle up to your home's garage point (online.homes `garage`, surveyed in game) and stopping
-- there parks it: it is taken off the street (stored) and online.homes takes you inside the way the door does (the game
-- waits until you are out of the car). When you leave the home, the car waits for you at the garage.
local garage_on = cfg.garage_park ~= false
local garage_radius = math.max(2, math.min(12, cfg.garage_radius_m or 5))
local garage_speed = math.max(0.5, cfg.garage_speed_mps or 3)
local garage_hold_ms = math.max(0, cfg.garage_hold_ms or 1000)
local function flat(a, b) return math.sqrt((a.x - b.x)^2 + (a.y - b.y)^2) end
local function park(id, o, v, home)
  local ok, err = pcall(take_off_street, v, id, "garaged")
  if not ok then return msix.log.warn("garage: could not park", id, err) end
  track(id, nil)
  o.garaged = home.id
  local entered, why = pcall(msix.resources.call, "online.homes", "enter_from_garage", id)
  msix.log.info("garage:", id, "parked", v.model, "in the garage of", home.id, entered and "and went inside" or ("(not taken inside: " .. tostring(why) .. ")"))
  msix.emit("online.garage.parked", {character_id = id, home_id = home.id, home = home.name, model = v.model, label = label(v.model)})
  if not entered then notify(o.session, "Your ~b~" .. label(v.model) .. "~s~ is parked in the garage of " .. home.name .. ".") end
end
if garage_on then
  msix.timer.every(500, function()
    local now = msix.time.now_ms()
    for id, o in pairs(online) do
      if o.vehicle_id then
        local okh, home = pcall(msix.resources.call, "online.homes", "home_of", id)
        local g = okh and type(home) == "table" and home.garage
        local seat = g and msix.vehicles.seat_of({character_id = id})
        local p = seat and seat.vehicle_id == o.vehicle_id and seat.seat == 0 and msix.world.player_pose({session = o.session})
        local in_bay = p and flat(p, g) <= garage_radius and math.abs(p.z - g.z) <= 3
        if p and not in_bay then o.leaving_garage = nil end
        if in_bay and o.leaving_garage ~= home.id and (tonumber(p.speed_mps) or 0) <= garage_speed then
          o.at_garage = o.at_garage or now
          if now - o.at_garage >= garage_hold_ms then
            o.at_garage = nil
            local okv, v = pcall(msix.vehicles.get, {vehicle_id = o.vehicle_id})
            if okv and v and v.state == "spawned" and not occupied_by_other(v, id) then park(id, o, v, home) end
          end
        else
          o.at_garage = nil
        end
      end
    end
  end)
  -- Out of the home again: the car that was parked there waits outside the garage.
  msix.on("online.home.left", function(e)
    local id = type(e) == "table" and e.character_id
    local o = id and online[id]
    if not o or not o.garaged or e.owner ~= id then return end
    local home_id = o.garaged
    o.garaged = nil
    local ok, err = pcall(function()
      local home = msix.resources.call("online.homes", "home_of", id)
      local v = pv_of(id)
      if not v or v.state ~= "stored" or not home or home.id ~= home_id or not home.garage then return end
      if deliver_home(id, v, home, true) then
        notify(o.session, "Your ~b~" .. label(v.model) .. "~s~ is waiting at your garage.")
      else
        notify(o.session, "Your garage exit is blocked. Your car is stored. Request it from the SixM Menu.")
      end
    end)
    if not ok then msix.log.warn("garage: could not bring the parked car out for", id, err) end
  end)
end
