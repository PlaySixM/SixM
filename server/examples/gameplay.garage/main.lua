-- Reference resource: a garage (C009).
--
--   garage <session>              the character's vehicles
--   car <session> <model>         takes out the character's vehicle of that model (the first
--                                 time, registers one), in front of the player, and drives it
--   park <session>                the driver leaves and the vehicle is stored where it stands
--   lock <session> on|off         locks or unlocks the character's spawned vehicle
--
-- Models come from the vehicle catalogue the client runtime publishes (gameplay.toml
-- [vehicles]); with an empty catalogue every model is refused as unsupported.

local cfg = msix.config
local distance = cfg.spawn_distance_m or 4.0

local function character(session)
  local id = msix.resources.call("gameplay.characters", "character_of", session)
  if not id then error("no-character: the session has no active character", 0) end
  return id
end

local function find_owned(id, model)
  for _, v in ipairs(msix.vehicles.owned({character_id = id})) do
    if model == nil or v.model == model then return v end
  end
  return nil
end

local function spawned_of(id)
  for _, v in ipairs(msix.vehicles.owned({character_id = id})) do
    if v.state == "spawned" then return v end
  end
  return nil
end

msix.commands.register("garage", "garage <session>", function(args)
  local id = character(args[1])
  local lines = {}
  for _, v in ipairs(msix.vehicles.owned({character_id = id})) do
    lines[#lines + 1] = string.format("%s %s %s", v.model, v.plate ~= "" and v.plate or "-", v.state)
  end
  return #lines == 0 and "no vehicles" or table.concat(lines, "; ")
end)

msix.commands.register("car", "car <session> <model>", function(args)
  local session, model = args[1], args[2]
  if not model then error("invalid: car <model>", 0) end
  local id = character(session)
  local v = find_owned(id, model)
  if not v then
    -- One starter vehicle per model: the request key makes a repeated command harmless. A
    -- replayed key returns the vehicle first registered, which may since have been given away
    -- or removed: never take out a vehicle that is not the character's own.
    local ok, r = pcall(msix.vehicles.register, {character_id = id, model = model, request_key = "garage:" .. id .. ":" .. model})
    if not ok then error("unavailable: your starter " .. model .. " is gone", 0) end
    if r.owner.kind ~= "character" or r.owner.id ~= id then error("not-owner: your starter " .. model .. " belongs to someone else now", 0) end
    v = r
  end
  if v.state == "destroyed" then error("unavailable: that vehicle is destroyed", 0) end
  if v.state == "stored" then
    local p = msix.world.player_pose({session = session})
    if not p then error("no-session: no position for this session", 0) end
    -- Heading is clockwise from +Y: forward is (sin, cos).
    local h = math.rad(p.heading)
    v = msix.vehicles.spawn({vehicle_id = v.vehicle_id, location = {
      x = p.x + distance * math.sin(h), y = p.y + distance * math.cos(h), z = p.z, heading = p.heading,
      -- In the player's instance: only players there are shown the vehicle.
      world = msix.instances.of({character_id = id}).instance}})
  end
  msix.vehicles.enter({vehicle_id = v.vehicle_id, generation = v.generation, character_id = id, seat = 0})
  return "driving " .. v.model
end)

msix.commands.register("park", "park <session>", function(args)
  local id = character(args[1])
  local seat = msix.vehicles.seat_of({character_id = id})
  local v = seat and msix.vehicles.get({vehicle_id = seat.vehicle_id}) or spawned_of(id)
  if not v or v.state ~= "spawned" then error("not-found: no vehicle to park", 0) end
  if v.owner.kind ~= "character" or v.owner.id ~= id then error("not-owner: not your vehicle", 0) end
  msix.vehicles.despawn({vehicle_id = v.vehicle_id, reason = "parked"})
  return "parked " .. v.model
end)

msix.commands.register("lock", "lock <session> on|off", function(args)
  local id = character(args[1])
  local v = spawned_of(id)
  if not v then error("not-found: no vehicle out", 0) end
  local on = args[2] ~= "off"
  msix.vehicles.set_locked({vehicle_id = v.vehicle_id, locked = on})
  return on and "locked" or "unlocked"
end)

-- A caller supplies the observed generation, so an old join cannot board a replacement.
msix.commands.register("board", "board <session> <vehicle_id> <generation> <seat>", function(args)
  local session, vehicle_id, generation, seat = args[1], args[2], args[3], tonumber(args[4])
  if #args ~= 4 or not seat or seat < 0 or seat % 1 ~= 0 then error("usage: board <vehicle_id> <generation> <seat>", 0) end
  local id = character(session)
  local v = msix.vehicles.get({vehicle_id = vehicle_id})
  local p = msix.world.player_pose({session = session})
  local instance = msix.instances.of({character_id = id}).instance
  if not p or v.state ~= "spawned" or v.generation ~= generation or v.location.world ~= instance then
    error("unavailable vehicle", 0)
  end
  local dx, dy, dz = v.location.x - p.x, v.location.y - p.y, v.location.z - p.z
  if dx*dx + dy*dy + dz*dz > 9 then error("too far to board", 0) end
  msix.vehicles.enter({vehicle_id = vehicle_id, generation = generation, character_id = id, seat = seat})
  return "boarded seat " .. seat
end)

msix.commands.register("leavecar", "leavecar <session>", function(args)
  msix.vehicles.leave({character_id = character(args[1]), reason = "exited"})
  return "left vehicle"
end)
