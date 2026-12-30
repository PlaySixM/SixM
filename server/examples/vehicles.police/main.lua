-- Example resource: a police motor pool (C013). Replace or extend it freely.
--
--   patrol <session> on|off on: an authorised officer receives the "police" entitlement and a
--                           patrol car from the shared pool (owner {kind = "server", id =
--                           "police"}), temporary and bound to the officer; off: the car goes
--                           back and the entitlement is revoked.
-- Patrol cars are restricted catalogue models: anyone may ride in one, only an entitled
-- character may take its driver's seat (the vehicle service refuses everyone else).

local cfg = msix.config
local officers = {}
for _, name in ipairs(cfg.officers or {}) do officers[name] = true end
local cars = {}  -- character id -> vehicle id

local function character(session)
  local id = msix.resources.call("gameplay.characters", "character_of", session)
  if not id then error("no-character: the session has no active character", 0) end
  return id
end

local function off_duty(id)
  if cars[id] then pcall(msix.vehicles.despawn, {vehicle_id = cars[id], reason = "returned"}) end
  cars[id] = nil
  pcall(msix.vehicles.revoke_model, {character_id = id, grant = cfg.entitlement})
end

msix.commands.register("patrol", "patrol <session> on|off", function(args)
  local session, mode = args[1], args[2]
  local id = character(session)
  if mode == "off" then
    off_duty(id)
    return "off duty"
  end
  if mode ~= "on" then error("invalid: patrol on|off", 0) end
  if not officers[msix.characters.get({character_id = id}).name] then error("restricted: only authorised officers", 0) end
  if cars[id] then error("invalid: already on duty", 0) end
  msix.vehicles.grant_model({character_id = id, grant = cfg.entitlement})
  local p = msix.world.player_pose({session = session})
  if not p then error("no-session: no position for this session", 0) end
  local h = math.rad(p.heading)
  local ok, v = pcall(msix.vehicles.spawn_temporary, {owner = {kind = "server", id = "police"}, model = cfg.model, bound_to = id,
    location = {x = p.x + cfg.spawn_distance_m * math.sin(h), y = p.y + cfg.spawn_distance_m * math.cos(h), z = p.z,
                heading = p.heading, world = msix.instances.of({character_id = id}).instance}})
  if not ok then
    pcall(msix.vehicles.revoke_model, {character_id = id, grant = cfg.entitlement})
    error(v, 0)
  end
  cars[id] = v.vehicle_id
  msix.vehicles.set_locked({vehicle_id = v.vehicle_id, locked = true})
  msix.vehicles.grant_key({vehicle_id = v.vehicle_id, character_id = id})
  return string.format("on duty %s %s", v.vehicle_id, v.generation)
end)

-- The shift ends when the officer stops playing (logout, lost connection) and is never carried
-- into a new session: an entitlement left by a crash or restart is revoked on the next login.
-- (off_duty also revokes a "police" entitlement granted by hand: give officers who need it
-- permanently another tag.) Matching officers by character name is for the example only; a
-- real server asks its job or whitelist resource.
msix.on("session.character_deactivated", function(e) off_duty(e.character_id) end)
msix.on("session.suspended", function(e) if e.character_id then off_duty(e.character_id) end end)
msix.on("session.character_activated", function(e) off_duty(e.character_id) end)
msix.on("gameplay.vehicle.removed", function(e)
  for id, vehicle_id in pairs(cars) do if vehicle_id == e.vehicle_id then cars[id] = nil end end
end)
