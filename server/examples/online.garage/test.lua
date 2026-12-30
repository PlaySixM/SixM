-- Tests of online.garage: sixm-server --test-resource server/examples/online.garage

-- A small vehicle service: records with owner, state, seats (character ids), metadata and generations.
local function services(s, opts)
  opts = opts or {}
  local w = {cars = {}, seats = {}, poses = {}, next = 1, homes = opts.homes or {}, now = 0, log = {}}
  local function copy(t) if type(t) ~= "table" then return t end local r = {} for k, v in pairs(t) do r[k] = copy(v) end return r end
  local function car(id) local c = w.cars[id]; if not c then error("not-found: no vehicle " .. tostring(id), 0) end return c end
  function w.add(c)
    local id = "v" .. w.next
    w.next = w.next + 1
    c.vehicle_id, c.generation, c.seats = id, c.generation or "1", c.seats or {false, false}
    c.location = c.location or {x = 0, y = 0, z = 0, heading = 0, world = ""}
    c.metadata, c.created_at = c.metadata or {}, w.next
    w.cars[id] = c
    return c
  end
  function w.sit(char, id, seat)
    w.seats[char] = {vehicle_id = id, seat = seat or 0, generation = w.cars[id].generation}
    w.cars[id].seats[(seat or 0) + 1] = char
  end
  s:dependency("gameplay.characters", {version = "2.0.0", exports = {character_of = function(session) return ({s1 = "c1", s2 = "c2"})[session] end}})
  w.entered = {}
  s:dependency("online.homes", {version = "1.5.0", exports = {home_of = function(id) return w.homes[id] end,
    holdings = function(id) return (w.holdings or {})[id] or {owned = {}} end,
    catalogue = function() return w.catalogue or {} end,
    garage_of = function(id, home)
      if id == "c1" and home == "key-lento-house" and not w.sold then
        return {id = home, garage = w.garage, parking = w.parking}
      end
    end,
    enter_from_garage = function(id)
      if w.enter_error then error(w.enter_error, 0) end
      w.entered[#w.entered + 1] = id
      return "Key Lento House"
    end}})
  s:stub("vehicles.models", function() return {sedan = {label = "Sedan", support = "experimental"},
    patrol = {label = "Patrol", support = "experimental", restricted = true}} end, "vehicles.read")
  s:stub("vehicles.owned", function(q)
    local r = {}
    for _, c in pairs(w.cars) do if c.owner.id == q.character_id then r[#r + 1] = copy(c) end end
    table.sort(r, function(a, b) return a.vehicle_id < b.vehicle_id end)
    return r
  end, "vehicles.read")
  s:stub("vehicles.get", function(q) return copy(car(q.vehicle_id)) end, "vehicles.read")
  s:stub("vehicles.spawned", function()
    local r = {}
    for _, c in pairs(w.cars) do if c.state == "spawned" then r[#r + 1] = copy(c) end end
    return r
  end, "vehicles.read")
  s:stub("vehicles.seat_of", function(q) return copy(w.seats[q.character_id]) end, "vehicles.read")
  s:stub("vehicles.register", function(q)
    w.log[#w.log + 1] = "register " .. q.model
    return copy(w.add({model = q.model, owner = {kind = "character", id = q.character_id}, state = "stored", metadata = q.metadata}))
  end, "vehicles.admin")
  s:stub("vehicles.remove", function(q)
    local c = car(q.vehicle_id)
    if c.state == "spawned" then error("unavailable: despawn it first", 0) end
    w.cars[q.vehicle_id] = nil
    w.log[#w.log + 1] = "remove " .. q.vehicle_id
    return true
  end, "vehicles.admin")
  s:stub("vehicles.set_metadata", function(q) car(q.vehicle_id).metadata = q.metadata; return copy(car(q.vehicle_id)) end, "vehicles.manage")
  s:stub("vehicles.leave", function(q)
    local seat = w.seats[q.character_id]
    if seat then w.cars[seat.vehicle_id].seats[seat.seat + 1] = false; w.seats[q.character_id] = nil end
    return true
  end, "vehicles.manage")
  s:stub("vehicles.despawn", function(q)
    local c = car(q.vehicle_id)
    for _, o in ipairs(c.seats) do if o then error("occupied", 0) end end
    c.state = "stored"
    w.log[#w.log + 1] = "despawn " .. q.vehicle_id .. " " .. tostring(q.reason)
    return copy(c)
  end, "vehicles.manage")
  s:stub("vehicles.repair", function(q) local c = car(q.vehicle_id); if c.state == "destroyed" then c.state = "stored" end; return copy(c) end, "vehicles.manage")
  s:stub("vehicles.spawn", function(q)
    if w.spawn_error then error("spawn refused", 0) end
    local c = car(q.vehicle_id)
    if c.state ~= "stored" then error("unavailable: the vehicle is " .. c.state, 0) end
    c.state, c.location = "spawned", copy(q.location)
    c.generation = tostring(tonumber(c.generation) + 1)
    c.bound_to = q.bound_to
    w.log[#w.log + 1] = "spawn " .. q.vehicle_id
    return copy(c)
  end, "vehicles.manage")
  w.instances = {}
  s:stub("instances.of", function(q) return {instance = w.instances[q.character_id] or ""} end, "instances.read")
  s:stub("world.player_pose", function(q) return w.poses[q.session] end, "world.read")
  s:stub("world.visible_players", function() return {} end, "world.read")
  s:stub("session.list", function() return {{session = "s1", character_id = "c1"}, {session = "s2", character_id = "c2"}} end, "sessions.read")
  s:player({session = "s1", name = "Ada", character_id = "c1"})
  s:player({session = "s2", name = "Bo", character_id = "c2"})
  return w
end

-- Ada drives her own spawned (temporary) sedan.
local function driving(w)
  local c = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "spawned", temporary = true,
                   metadata = {resource = "vehicles.freeroam"}})
  w.sit("c1", c.vehicle_id, 0)
  return c
end
local function pv(w, id)
  for _, c in pairs(w.cars) do
    if c.owner.id == id and not c.temporary and c.metadata.resource == "online.garage" then return c end
  end
end

test("register: the car you drive becomes your personal vehicle, with its paint and part slots", function(s)
  local w = services(s)
  driving(w)
  local r = s:ui("online.garage.register", {slots = "FDB508CB:1A2B,96853611:00000000,5a3d8325:ff"}, "s1")
  test.ok(r.ok, r.message)
  local v = pv(w, "c1")
  test.eq(v.model, "sedan")
  test.eq(v.state, "stored")
  test.eq(v.metadata.look, "FDB508CB:00001A2B,5A3D8325:000000FF", "normalised; empty items dropped")
  test.eq(r.result.vehicle.slots, 2)
  test.ok(r.result.text:find("Sedan is your personal vehicle"))
end)

-- 0.2.43: the shared look form (shared/vehicle_look.hpp); tests/core.cpp "vehicle-look" checks the same strings in C++.
local shared_looks = {
  {"6a3f00c1;fdb508cb:2", "6A3F00C1;FDB508CB:00000002", 1},
  {"0;FDB508CB:2", "FDB508CB:00000002", 1},
  {"1;", "00000001;", 0},
  {"8C570222:5,FDB508CB:1", "FDB508CB:00000001", 1},
  {"FDB508CB:1,fdb508cb:2", "FDB508CB:00000001", 1},
}
for _, c in ipairs(shared_looks) do
  test("register keeps the canonical shared look: " .. c[1], function(s)
    local w = services(s)
    driving(w)
    local r = s:ui("online.garage.register", {slots = c[1]}, "s1")
    test.ok(r.ok, r.message)
    test.eq(pv(w, "c1").metadata.look, c[2])
    test.eq(r.result.vehicle.slots, c[3])
  end)
end

test("register refuses a malformed preset or more than 64 slots", function(s)
  local w = services(s)
  driving(w)
  local many = {}
  for i = 1, 65 do many[#many + 1] = string.format("%X:7", 1000 + i) end
  for _, bad in ipairs({"x;FDB508CB:1", "1;2;FDB508CB:1", "123456789;", ";", table.concat(many, ",")}) do
    test.eq(s:ui("online.garage.register", {slots = bad}, "s1").code, "invalid", bad:sub(1, 40))
  end
end)

test("register without slots saves the model only", function(s)
  local w = services(s)
  driving(w)
  local r = s:ui("online.garage.register", {}, "s1")
  test.ok(r.ok, r.message)
  test.eq(pv(w, "c1").metadata.look, "")
  test.ok(r.result.text:find("model only"))
end)

test("register refuses: on foot, a passenger, someone else's car, a police car, a bad slot list", function(s)
  local w = services(s)
  test.eq(s:ui("online.garage.register", {}, "s1").code, "not_found")
  local other = w.add({model = "sedan", owner = {kind = "character", id = "c2"}, state = "spawned", temporary = true, metadata = {}})
  w.sit("c1", other.vehicle_id, 0)
  test.eq(s:ui("online.garage.register", {}, "s1").code, "not_owner")
  w.seats.c1 = nil
  local mine = driving(w)
  w.seats.c1.seat = 1
  test.eq(s:ui("online.garage.register", {}, "s1").code, "invalid")
  w.seats.c1.seat = 0
  w.cars[mine.vehicle_id].model = "patrol"
  test.eq(s:ui("online.garage.register", {}, "s1").code, "restricted")
  w.cars[mine.vehicle_id].model = "sedan"
  for _, bad in ipairs({"FDB508CB", "FDB508CB:XYZ", "FDB508CB:1,,2:3", "123456789:1", '"},{"x', 42}) do
    test.eq(s:ui("online.garage.register", {slots = bad}, "s1").code, "invalid", tostring(bad))
  end
  test.eq(pv(w, "c1"), nil, "nothing was registered")
end)

test("registering another car keeps the previous one in your garage; the new one is the personal vehicle", function(s)
  local w = services(s)
  driving(w)
  test.ok(s:ui("online.garage.register", {}, "s1").ok)
  local first = pv(w, "c1").vehicle_id
  s:advance(11000)
  local r = s:ui("online.garage.register", {slots = "FDB508CB:2"}, "s1")
  test.ok(r.ok, r.message)
  test.ok(w.cars[first] ~= nil, "the old car is still yours")
  test.eq(w.cars[first].metadata.active, false)
  test.ok(r.result.text:find("car 2 of 2"), r.result.text)
  local l = s:command("pv-list", {"s1"})
  test.eq(#l.cars, 2)
  test.eq({l.cars[1].active, l.cars[2].active}, {false, true})
  test.eq(l.cars[2].look, "FDB508CB:00000002")
end)

test("the garage is full at base_slots + slots_per_home for each home you own", function(s)
  local w = services(s)
  w.holdings = {c1 = {owned = {}}}
  driving(w)
  test.ok(s:ui("online.garage.register", {}, "s1").ok)
  s:advance(11000)
  test.ok(s:ui("online.garage.register", {}, "s1").ok)
  s:advance(11000)
  local r = s:ui("online.garage.register", {}, "s1")
  test.eq(r.code, "full")
  test.ok(r.message:find("holds 2 cars"), r.message)
  w.holdings.c1.owned = {{id = "key-lento-house"}}
  s:advance(11000)
  test.ok(s:ui("online.garage.register", {}, "s1").ok, "a home adds room")
  test.eq(s:command("pv-list", {"s1"}).capacity, 6)
end)

test("select swaps the personal vehicle: the old one is stored, Request brings the new one", function(s)
  local w = services(s)
  local a = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "spawned",
                   metadata = {resource = "online.garage", look = "", registered_at = 1, active = true}, location = {x = 3, y = 3, z = 0, heading = 0, world = ""}})
  local b = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "stored",
                   metadata = {resource = "online.garage", look = "FDB508CB:00000005", registered_at = 2, active = false}})
  local r = s:command("pv-select", {"s1", "2"})
  test.ok(r.text:find("personal vehicle now"), r.text)
  test.eq({w.cars[a.vehicle_id].state, w.cars[a.vehicle_id].metadata.active}, {"stored", false})
  test.eq(w.cars[b.vehicle_id].metadata.active, true)
  test.eq(w.cars[b.vehicle_id].metadata.look, "FDB508CB:00000005", "its paint kept")
  w.poses.s1 = {x = 0, y = 0, z = 0, heading = 0}
  s:advance(11000)
  test.ok(s:ui("online.garage.request", {}, "s1").ok)
  test.eq(w.cars[b.vehicle_id].state, "spawned")
  local ok, err = s:try_command("pv-select", {"s1", "9"})
  test.ok(not ok and err:find("no car 9"))
end)

test("release <number> gives up that car; releasing the personal vehicle makes the newest left active", function(s)
  local w = services(s)
  local a = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "stored",
                   metadata = {resource = "online.garage", look = "", registered_at = 1, active = false}})
  local b = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "stored",
                   metadata = {resource = "online.garage", look = "", registered_at = 2, active = true}})
  s:command("pv-release", {"s1", "1"})
  test.eq(w.cars[a.vehicle_id], nil)
  test.eq(w.cars[b.vehicle_id].metadata.active, true, "untouched")
  local c = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "stored",
                   metadata = {resource = "online.garage", look = "", registered_at = 3, active = false}})
  s:command("pv-release", {"s1"})
  test.eq(w.cars[b.vehicle_id], nil)
  test.eq(w.cars[c.vehicle_id].metadata.active, true)
end)

test("re-registering your personal vehicle itself updates its look", function(s)
  local w = services(s)
  local c = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "spawned", metadata = {resource = "online.garage", look = ""}})
  w.sit("c1", c.vehicle_id, 0)
  local r = s:ui("online.garage.register", {slots = "96853611:7"}, "s1")
  test.ok(r.ok, r.message)
  test.eq(w.cars[c.vehicle_id].metadata.look, "96853611:00000007")
  test.eq(#w.log, 0, "no new record")
end)

test("request: delivered beside you, the previous copy taken off the street, with a blip", function(s)
  local w = services(s)
  local c = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "spawned", metadata = {resource = "online.garage", look = ""},
                   location = {x = 500, y = 500, z = 0, heading = 0, world = ""}})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  w.poses.s1 = {x = 10, y = 20, z = 3, heading = 0}
  local r = s:ui("online.garage.request", {}, "s1")
  test.ok(r.ok, r.message)
  test.eq(w.cars[c.vehicle_id].state, "spawned")
  test.eq(w.cars[c.vehicle_id].bound_to, "c1")
  local l = w.cars[c.vehicle_id].location
  test.eq({math.floor(l.x + 0.5), math.floor(l.y + 0.5)}, {10, 12}, "8 m behind (the front may be a wall)")
  test.eq(w.log[1], "despawn " .. c.vehicle_id .. " redelivered")
  local blips = s:messages({name = "online.blips", to = "s1"})
  local b = blips[#blips].data.blips[1]
  test.eq({blips[#blips].data.layer, b.id, b.kind, math.floor(b.x + 0.5), math.floor(b.y + 0.5), b.z}, {"vehicle", "pv", "vehicle", 10, 12, 3})
  test.eq(s:ui("online.garage.request", {}, "s1").code, "too_fast")
end)

test("destroyed: the next request is a free replacement (insurance)", function(s)
  local w = services(s)
  local c = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "spawned", metadata = {resource = "online.garage", look = ""}})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  w.poses.s1 = {x = 0, y = 0, z = 0, heading = 90}
  test.ok(s:ui("online.garage.request", {}, "s1").ok)
  w.cars[c.vehicle_id].state = "destroyed"
  s:emit("gameplay.vehicle.destroyed", {vehicle_id = c.vehicle_id, generation = w.cars[c.vehicle_id].generation})
  local notes = s:messages({name = "online.notify", to = "s1"})
  test.ok(notes[#notes].data.text:find("destroyed"))
  local blips = s:messages({name = "online.blips", to = "s1"})
  test.eq(blips[#blips].data.blips, {}, "the blip goes with the car")
  s:advance(11000)
  local r = s:ui("online.garage.request", {}, "s1")
  test.ok(r.ok, r.message)
  test.ok(r.result.text:find("Insurance"))
  test.eq(w.cars[c.vehicle_id].state, "spawned")
end)

test("an old copy's despawn does not take the new copy's blip", function(s)
  local w = services(s)
  local c = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "stored", metadata = {resource = "online.garage", look = ""}})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  w.poses.s1 = {x = 0, y = 0, z = 0, heading = 0}
  test.ok(s:ui("online.garage.request", {}, "s1").ok)
  s:emit("gameplay.vehicle.despawned", {vehicle_id = c.vehicle_id, generation = "1", reason = "redelivered"})
  local blips = s:messages({name = "online.blips", to = "s1"})
  test.eq(#blips[#blips].data.blips, 1)
end)

test("on joining: delivered once the player is in the world, at the home's parking point when they started there", function(s)
  local w = services(s, {homes = {c1 = {id = "rico", x = 100, y = 100, z = 2, spawn = true, parking = {x = 110, y = 100, z = 2, heading = 90}}}})
  local c = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "stored", metadata = {resource = "online.garage", look = ""}})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  s:advance(5000)
  test.eq(w.cars[c.vehicle_id].state, "stored", "not before the player is placed")
  w.poses.s1 = {x = 101, y = 99, z = 2, heading = 0}
  s:advance(1000)
  test.eq(w.cars[c.vehicle_id].state, "stored", "the position settles first")
  s:advance(4000)
  test.eq(w.cars[c.vehicle_id].state, "spawned")
  test.eq(w.cars[c.vehicle_id].location.x, 110, "the home's parking point")
  s:advance(10000)
  test.eq(#w.log, 1, "delivered once")
end)

test("on joining away from home (marina fallback): behind the player, not in front", function(s)
  local w = services(s, {homes = {c1 = {id = "rico", x = 100, y = 100, z = 2, spawn = true, parking = {x = 110, y = 100, z = 2, heading = 90}}}})
  local c = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "stored", metadata = {resource = "online.garage", look = ""}})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  w.poses.s1 = {x = -33, y = 43, z = 2.8, heading = 0}
  s:advance(5000)
  test.ok(math.abs(w.cars[c.vehicle_id].location.y - 35) < 0.01, "8 m behind (heading 0 faces +y)")
end)

test("on joining at a doorstep without parking: behind the player, never into the building ahead", function(s)
  local w = services(s, {homes = {c1 = {id = "rico", x = 100, y = 100, z = 2, spawn = true}}})
  local c = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "stored", metadata = {resource = "online.garage", look = ""}})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  w.poses.s1 = {x = 100, y = 100, z = 2, heading = 90}  -- facing the door (+x)
  s:advance(5000)
  local l = w.cars[c.vehicle_id].location
  test.ok(math.abs(l.x - 92) < 0.01 and math.abs(l.y - 100) < 0.01, "8 m behind: " .. l.x .. "," .. l.y)
end)

test("on joining at home: the surveyed garage point is used before the parking point", function(s)
  local w = services(s, {homes = {c1 = {id = "rico", x = 100, y = 100, z = 2, spawn = true,
    garage = {x = 120, y = 95, z = 2, heading = 180}, parking = {x = 110, y = 100, z = 2, heading = 90}}}})
  local c = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "stored", metadata = {resource = "online.garage", look = ""}})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  w.poses.s1 = {x = 101, y = 99, z = 2, heading = 0}
  s:advance(5000)
  test.eq(w.cars[c.vehicle_id].location.x, 120)
  test.eq(w.cars[c.vehicle_id].location.heading, 180)
end)

test("on joining inside a private home: waits until the player is back outside", function(s)
  local w = services(s)
  local c = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "stored", metadata = {resource = "online.garage", look = ""}})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  w.instances.c1 = "home:c1"
  w.poses.s1 = {x = 0, y = 0, z = 0, heading = 0}
  s:advance(300000)
  test.eq(w.cars[c.vehicle_id].state, "stored", "never in the private world, no timeout while inside")
  w.instances.c1 = nil
  s:advance(2000)
  test.eq(w.cars[c.vehicle_id].state, "stored", "settles first")
  s:advance(3000)
  test.eq(w.cars[c.vehicle_id].state, "spawned")
  test.eq(w.cars[c.vehicle_id].location.world, "", "in the public world")
end)

test("on joining: a car left far away (quick rejoin elsewhere) is brought over", function(s)
  local w = services(s)
  local c = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "spawned", metadata = {resource = "online.garage", look = ""},
                   location = {x = 900, y = 900, z = 0, heading = 0, world = ""}})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  w.poses.s1 = {x = 0, y = 0, z = 0, heading = 0}
  s:advance(5000)
  test.eq(w.log[1], "despawn " .. c.vehicle_id .. " redelivered")
  test.eq(w.log[2], "spawn " .. c.vehicle_id)
  test.ok(math.abs(w.cars[c.vehicle_id].location.y + 8) < 0.01, "beside the player now")
end)

test("on joining: a failed delivery is tried once more 10 s later, then the player is told", function(s)
  local w = services(s)
  local c = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "stored", metadata = {resource = "online.garage", look = ""}})
  local fails = 2
  s:stub("vehicles.spawn", function(q)
    if fails > 0 then fails = fails - 1; error("unavailable: busy", 0) end
    local car = w.cars[q.vehicle_id]; car.state, car.location = "spawned", q.location; return car
  end, "vehicles.manage")
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  w.poses.s1 = {x = 0, y = 0, z = 0, heading = 0}
  s:advance(5000)
  test.eq(#s:messages({name = "online.notify", to = "s1"}), 0, "no notice on the first failure")
  s:advance(11000)
  local notes = s:messages({name = "online.notify", to = "s1"})
  test.ok(#notes == 1 and notes[1].data.text:find("could not be delivered"), "told after the retry")
  test.eq(c.state, "stored")
end)

test("on joining: a car still out nearby stays; a destroyed one is replaced and delivered (insurance); no car, nothing", function(s)
  local w = services(s)
  local c = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "spawned", metadata = {resource = "online.garage", look = ""},
                   location = {x = 5, y = 5, z = 0, heading = 0, world = ""}})
  local d = w.add({model = "sedan", owner = {kind = "character", id = "c2"}, state = "destroyed", metadata = {resource = "online.garage", look = ""}})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  s:emit("session.character_activated", {session = "s2", character_id = "c2"})
  w.poses.s1 = {x = 0, y = 0, z = 0, heading = 0}
  w.poses.s2 = {x = 0, y = 0, z = 0, heading = 0}
  s:advance(5000)
  test.eq(#w.log, 1, "only the destroyed car was spawned")
  test.eq(w.log[1], "spawn " .. d.vehicle_id)
  test.eq(#s:messages({name = "online.blips", to = "s1"}), 1, "the car out gets its blip")
  test.eq(w.cars[d.vehicle_id].state, "spawned")
  local notes = s:messages({name = "online.notify", to = "s2"})
  test.ok(notes[#notes].data.text:find("insurance"))
  test.eq(c.state, "spawned")
end)

test("insure_on_join = false: a destroyed car waits for a request", function(s)
  s:config({insure_on_join = false})
  local w = services(s)
  local d = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "destroyed", metadata = {resource = "online.garage", look = ""}})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  w.poses.s1 = {x = 0, y = 0, z = 0, heading = 0}
  s:advance(5000)
  test.eq(w.cars[d.vehicle_id].state, "destroyed")
  local notes = s:messages({name = "online.notify", to = "s1"})
  test.ok(notes[#notes].data.text:find("destroyed"))
end)

test("release: off the street and forgotten", function(s)
  local w = services(s)
  local c = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "spawned", metadata = {resource = "online.garage", look = ""}})
  w.sit("c1", c.vehicle_id, 0)
  local r = s:ui("online.garage.release", {}, "s1")
  test.ok(r.ok, r.message)
  test.eq(w.cars[c.vehicle_id], nil)
  test.eq(w.seats.c1, nil, "the driver got out first")
  test.eq(s:ui("online.garage.release", {}, "s1").code, "not_found")
  test.eq(s:ui("online.garage.request", {}, "s1").code, "not_found")
end)

test("someone else in your car: no redelivery, no release", function(s)
  local w = services(s)
  local c = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "spawned", metadata = {resource = "online.garage", look = ""}})
  w.sit("c2", c.vehicle_id, 1)
  w.poses.s1 = {x = 0, y = 0, z = 0, heading = 0}
  test.eq(s:ui("online.garage.request", {}, "s1").code, "occupied")
  test.eq(s:ui("online.garage.release", {}, "s1").code, "occupied")
end)

test("typed commands: pv shows it, errors are plain", function(s)
  local w = services(s)
  test.eq(s:command("pv", {"s1"}).vehicle, nil)
  w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "stored", metadata = {resource = "online.garage", look = "FDB508CB:00000001"}})
  local r = s:command("pv", {"s1"})
  test.eq({r.vehicle.model, r.vehicle.label, r.vehicle.state, r.vehicle.slots}, {"sedan", "Sedan", "stored", 1})
  local ok, err = s:try_command("pv-register", {"s1"})
  test.ok(not ok and err:find("not%-found"))
  ok, err = s:try_command("pv", {"s9"})
  test.ok(not ok and err:find("no%-character"))
end)

-- ---- the home's garage ----------------------------------------------------------------------------------------------
local GARAGE = {x = -2342.0, y = -5541.0, z = 6.9, heading = 90}
local function garaged_home(w)
  w.homes.c1 = {id = "key-lento-house", name = "Key Lento House", x = -2350.05, y = -5538.45, z = 7.04, heading = 180,
                spawn = true, garage = GARAGE}
end
local function pv_out(s, w)
  driving(w)
  test.ok(s:ui("online.garage.register", {}, "s1").ok)
  w.seats.c1 = nil
  w.poses.s1 = {x = -2300, y = -5541, z = 6.9, heading = 90, speed_mps = 0}
  s:advance(11000)  -- past the request cooldown
  test.ok(s:ui("online.garage.request", {}, "s1").ok)
  local v = pv(w, "c1")
  w.sit("c1", v.vehicle_id, 0)
  return v
end

test("garage: stopping your personal vehicle at your home's garage parks it and takes you inside", function(s)
  local w = services(s)
  garaged_home(w)
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  local v = pv_out(s, w)
  -- Driving past (too fast) parks nothing.
  w.poses.s1 = {x = -2341.0, y = -5540.0, z = 6.9, heading = 90, speed_mps = 12}
  s:advance(2000)
  test.eq(pv(w, "c1").state, "spawned")
  -- Stopped at the garage for a second: parked, inside.
  w.poses.s1.speed_mps = 0.5
  s:advance(2000)
  test.eq(pv(w, "c1").state, "stored")
  test.eq(w.seats.c1, nil, "out of the car")
  test.eq(w.entered, {"c1"})
  local parked
  for _, e in ipairs(s.emitted) do if e.name == "online.garage.parked" then parked = e.payload end end
  test.eq({parked.home_id, parked.label}, {"key-lento-house", "Sedan"})
  -- Out of the home: the car waits at the garage.
  w.seats.c1 = nil
  w.poses.s1 = w.homes.c1
  s:emit("online.home.left", {character_id = "c1", home_id = "key-lento-house", owner = "c1", reason = "walked out"})
  local car = pv(w, "c1")
  test.eq(car.state, "spawned")
  test.eq({car.location.x, car.location.y, car.location.heading}, {GARAGE.x, GARAGE.y, 90})
  test.eq(car.vehicle_id, v.vehicle_id)
end)

test("garage: a different delivery while the owner was inside must not result in overlapping cars", function(s)
  local w = services(s)
  garaged_home(w)
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  local v = pv_out(s, w)
  w.poses.s1 = GARAGE
  s:advance(2000)
  test.eq(w.cars[v.vehicle_id].state, "stored")
  w.poses.s1 = w.homes.c1
  w.add({owner = {id = "c2"}, state = "spawned", location = GARAGE})
  s:emit("online.home.left", {character_id = "c1", owner = "c1"})
  test.eq(w.cars[v.vehicle_id].state, "stored")
end)

test("garage: no garage point, a passenger, or someone else's home: nothing is parked", function(s)
  local w = services(s)
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  w.homes.c1 = {id = "rico-huxley", name = "Rico Huxley Hotels", x = 0, y = 0, z = 0, heading = 0, spawn = true}
  local v = pv_out(s, w)
  w.poses.s1 = {x = -2342.0, y = -5541.0, z = 6.9, heading = 90, speed_mps = 0}
  s:advance(3000)
  test.eq(pv(w, "c1").state, "spawned", "no garage at this home")
  garaged_home(w)
  w.seats.c1.seat = 1
  s:advance(3000)
  test.eq(pv(w, "c1").state, "spawned", "a passenger does not park")
  test.eq(#w.entered, 0)
end)

test("garage: parked even when the way inside is refused, and the player is told", function(s)
  local w = services(s)
  garaged_home(w)
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  pv_out(s, w)
  w.enter_error = "busy: already inside"
  w.poses.s1 = {x = -2342.0, y = -5541.0, z = 6.9, heading = 90, speed_mps = 0}
  s:advance(2000)
  test.eq(pv(w, "c1").state, "stored")
  local m = s:messages({name = "online.notify", to = "s1"})
  test.ok(m[#m].data.text:find("parked in the garage of Key Lento House", 1, true), m[#m].data.text)
end)

test("a resumed session (connection hiccup) does not move a car parked far away", function(s)
  local w = services(s)
  local c = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "spawned", metadata = {resource = "online.garage", look = ""},
                   location = {x = 900, y = 900, z = 0, heading = 0, world = ""}})
  s:emit("session.character_activated", {session = "s1", character_id = "c1", resumed = true})
  w.poses.s1 = {x = 0, y = 0, z = 0, heading = 0}
  s:advance(10000)
  test.eq(#w.log, 0, "not taken off the street")
  test.eq(w.cars[c.vehicle_id].location.x, 900)
end)

test("a car near you with no world recorded counts as near", function(s)
  local w = services(s)
  local c = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "spawned", metadata = {resource = "online.garage", look = ""},
                   location = {x = 5, y = 5, z = 0, heading = 0}})
  w.cars[c.vehicle_id].location.world = nil
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  w.poses.s1 = {x = 0, y = 0, z = 0, heading = 0}
  s:advance(5000)
  test.eq(#w.log, 0)
end)

test("re-saving the personal vehicle keeps its place in the garage list and its active mark", function(s)
  local w = services(s)
  local a = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "stored", metadata = {resource = "online.garage", look = "", registered_at = 1, active = false}})
  local b = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "spawned", metadata = {resource = "online.garage", look = "", registered_at = 2, active = true}})
  local c = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "stored", metadata = {resource = "online.garage", look = "", registered_at = 3, active = false}})
  w.sit("c1", b.vehicle_id, 0)
  test.ok(s:ui("online.garage.register", {slots = "FDB508CB:9"}, "s1").ok)
  test.eq(w.cars[b.vehicle_id].metadata.registered_at, 2, "same place")
  test.eq(w.cars[b.vehicle_id].metadata.active, true)
  local l = s:command("pv-list", {"s1"})
  test.eq({l.cars[1].vehicle_id, l.cars[2].vehicle_id, l.cars[3].vehicle_id}, {a.vehicle_id, b.vehicle_id, c.vehicle_id})
end)

test("registering a car already in your garage makes it active, no duplicate", function(s)
  local w = services(s)
  local a = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "spawned", metadata = {resource = "online.garage", look = "", registered_at = 1, active = false}})
  local b = w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "stored", metadata = {resource = "online.garage", look = "", registered_at = 2, active = true}})
  w.sit("c1", a.vehicle_id, 0)
  local r = s:ui("online.garage.register", {}, "s1")
  test.ok(r.ok, r.message)
  test.ok(r.result.text:find("again"), r.result.text)
  test.eq(#s:command("pv-list", {"s1"}).cars, 2, "no new record")
  test.eq({w.cars[a.vehicle_id].metadata.active, w.cars[b.vehicle_id].metadata.active}, {true, false})
end)

-- ---- 2.1: cars bought elsewhere (online.dealer) -------------------------------------------------------------------------
test("grant with a session: a new garage car, the personal vehicle, delivered beside you, with its look", function(s)
  local w = services(s)
  driving(w)
  test.ok(s:ui("online.garage.register", {}, "s1").ok)
  local old = pv(w, "c1")
  w.poses.s1 = {x = 0, y = 0, z = 0, heading = 0}
  local r = s:export("grant", "c1", {model = "sedan", look = "fdb508cb:1a2b", key = "dealer:c1:7", session = "s1"})
  test.eq({r.model, r.look, r.active, r.delivered}, {"sedan", "FDB508CB:00001A2B", true, true})
  local v = w.cars[r.vehicle_id]
  test.eq({v.state, v.metadata.resource, v.metadata.active, v.metadata.grant_key}, {"spawned", "online.garage", true, "dealer:c1:7"})
  test.eq(w.cars[old.vehicle_id].metadata.active, false, "the previous personal vehicle stays, not active")
  local list = s:ui("online.garage.list", {}, "s1").result
  test.eq(#list.cars, 2)
  test.eq(list.cars[2].active, true)
end)

test("grant is idempotent on its key: the same key gives the same car, once", function(s)
  local w = services(s)
  local a = s:export("grant", "c1", {model = "sedan", key = "k1", home = "key-lento-house"})
  local b = s:export("grant", "c1", {model = "sedan", key = "k1", home = "key-lento-house"})
  test.eq(b.vehicle_id, a.vehicle_id)
  test.eq(b.already, true)
  local n = 0
  for _ in pairs(w.cars) do n = n + 1 end
  test.eq(n, 1)
end)

local function grant_home(s, key)
  return s:export("grant", "c1", {model = "sedan", key = key, home = "key-lento-house", x = 1, y = 2, z = 3})
end

test("dealer: the exact surveyed garage wins over client coordinates and delayed join delivery", function(s)
  local w = services(s)
  w.garage, w.poses.s1 = GARAGE, {x = 0, y = 0, z = 2, heading = 12}
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  local a = grant_home(s, "k1")
  test.ok(a.delivered)
  s:advance(10000)
  test.eq(w.cars[a.vehicle_id].location, {x = GARAGE.x, y = GARAGE.y, z = GARAGE.z, heading = 90, world = ""})
  w.sold = true
  test.ok(grant_home(s, "k1").already, "replay after selling still acknowledges the first grant")
  test.fails(function() grant_home(s, "k2") end, "no-garage")
  test.eq(w.log, {"register sedan", "spawn v1"})
end)

test("dealer: a player at the same coordinates in another instance does not obstruct delivery", function(s)
  local w = services(s)
  w.parking, w.poses.s1, w.poses.s2 = GARAGE, {x = 0, y = 0, z = 2, heading = 12}, GARAGE
  w.instances.c2 = "home:c2"
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  test.ok(grant_home(s, "k1").delivered)
end)

test("dealer: sitting down in the delivered car does not put it straight back into storage", function(s)
  local w = services(s)
  garaged_home(w)
  w.garage, w.poses.s1 = GARAGE, w.homes.c1
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  local a = grant_home(s, "k1")
  w.sit("c1", a.vehicle_id, 0)
  w.poses.s1 = GARAGE
  s:advance(3000)
  test.eq(w.cars[a.vehicle_id].state, "spawned")
  w.poses.s1 = {x = -2300, y = -5541, z = 6.9, heading = 90}
  s:advance(1500)
  w.poses.s1 = GARAGE
  s:advance(3000)
  test.eq(w.cars[a.vehicle_id].state, "stored")
end)

test("dealer: blocked garage falls back to parking, keeps the old personal vehicle tracked", function(s)
  local w = services(s)
  w.poses.s1 = {x = 0, y = 0, z = 2, heading = 12}
  w.garage, w.parking = GARAGE, {x = -2320, y = -5541, z = 6.9, heading = 45}
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  local a, b = grant_home(s, "k1"), grant_home(s, "k2")
  test.ok(a.active and b.delivered and not b.active)
  test.eq(w.cars[b.vehicle_id].location.x, w.parking.x)
  test.eq(w.cars[a.vehicle_id].state, "spawned")
  test.eq(s:ui("online.garage.get", {}, "s1").result.vehicle.vehicle_id, a.vehicle_id)
  test.eq(#s:messages({name = "online.blips", to = "s1"}), 1)
end)

for _, reason in ipairs({"remote peer", "buyer", "home instance", "spawn refusal", "not in world"}) do
  test("dealer: store without redelivery if placement is unsafe - " .. reason, function(s)
    local w = services(s)
    w.garage = GARAGE
    if reason ~= "not in world" then w.poses.s1 = {x = 0, y = 0, z = 2, heading = 12} end
    if reason == "buyer" then w.poses.s1 = GARAGE end
    if reason == "remote peer" then w.poses.s2 = GARAGE end
    if reason == "home instance" then w.instances.c1 = "home:c1" end
    if reason == "spawn refusal" then w.spawn_error = true end
    s:emit("session.character_activated", {session = "s1", character_id = "c1"})
    local a = grant_home(s, "k1")
    w.spawn_error = nil
    s:advance(10000)
    test.eq({a.delivered, w.cars[a.vehicle_id].state}, {false, "stored"})
    test.ok(grant_home(s, "k1").already)
    test.eq(w.log, {"register sedan"})
  end)
end

test("grant to a home: stored, metadata.home kept, active only as the first car", function(s)
  local w = services(s)
  local a = s:export("grant", "c1", {model = "sedan", key = "k1", home = "key-lento-house"})
  test.eq({a.active, a.delivered, w.cars[a.vehicle_id].state, w.cars[a.vehicle_id].metadata.home}, {true, false, "stored", "key-lento-house"})
  local b = s:export("grant", "c1", {model = "sedan", key = "k2", home = "key-lento-house"})
  test.eq(b.active, false)
  test.ok(b.text:find("pv-select", 1, true), b.text)
end)

test("check and grant refuse an unknown model, a full garage, a bad look; check needs the player in the world", function(s)
  local w = services(s)
  test.fails(function() s:export("check", "c1", {model = "tank"}) end, "unsupported")
  test.eq(s:export("check", "c1", {model = "sedan"}), true)
  test.fails(function() s:export("check", "c1", {model = "sedan", session = "s1"}) end, "no-session")
  test.fails(function() s:export("grant", "c1", {model = "sedan", key = "k", look = "zz"}) end, "invalid")
  s:export("grant", "c1", {model = "sedan", key = "k1"})
  s:export("grant", "c1", {model = "sedan", key = "k2"})
  test.eq(s:export("room", "c1"), {cars = 2, capacity = 2})
  test.fails(function() s:export("check", "c1", {model = "sedan"}) end, "full")
  test.fails(function() s:export("grant", "c1", {model = "sedan", key = "k3"}) end, "full")
end)

test("grant with a session but no clear spot: the car is kept, stored, and the text says to request it", function(s)
  local w = services(s)
  local r = s:export("grant", "c1", {model = "sedan", key = "k1", session = "s1"})  -- no pose: not in the world
  test.eq({r.delivered, r.active, w.cars[r.vehicle_id].state}, {false, true, "stored"})
  test.ok(r.text:find("request it", 1, true), r.text)
end)

test("homes: the priced homes you own, with whether each has a garage or parking point", function(s)
  local w = services(s)
  w.catalogue = {{id = "vc-heights", name = "VC Heights Apts", garage = false, parking = false},
                 {id = "key-lento-house", name = "Key Lento House", garage = true, parking = false},
                 {id = "starlet-motel", name = "Starlet Motel", garage = false, parking = true}}
  w.holdings = {c1 = {owned = {{id = "key-lento-house", paid = 1}, {id = "vc-heights", paid = 1}, {id = "starlet-motel", paid = 1}}}}
  test.eq(s:export("homes", "c1"), {{id = "key-lento-house", name = "Key Lento House", garage = true},
                                   {id = "vc-heights", name = "VC Heights Apts", garage = false},
                                   {id = "starlet-motel", name = "Starlet Motel", garage = true}})
end)

-- 12-24: the server may cut a call off anywhere (its time limit). No money moves here: no car may be lost or given twice.
local function owned(w)
  local n = 0
  for _, c in pairs(w.cars) do if c.owner.id == "c1" and not c.temporary then n = n + 1 end end
  return n
end
for _, c in ipairs({{"vehicles.register", 1}, {"vehicles.set_metadata", 1}, {"vehicles.despawn", 1}, {"vehicles.spawn", 1}, {"vehicles.owned", 1}}) do
  local at_ = " cut off at " .. c[1] .. ": "
  test("a car from the dealer" .. at_ .. "one car for one key, none lost", function(s)
    local w = services(s)
    w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = "stored", metadata = {resource = "online.garage", look = "", registered_at = 1, active = true}})
    w.poses.s1 = {x = 0, y = 0, z = 0, heading = 0}
    s:cut(c[1])
    pcall(s.export, s, "grant", "c1", {model = "sedan", key = "k1", session = "s1"})
    s.cuts = nil
    local r = s:export("grant", "c1", {model = "sedan", key = "k1", session = "s1"})
    test.eq(owned(w), 2)
    s:advance(11000)
    test.ok(s:ui("online.garage.request", {}, "s1").ok)
    test.eq(w.cars[r.vehicle_id].state, "spawned", "the new one comes")
  end)
  test("choosing and calling a car" .. at_ .. "both cars stay, and asking again works", function(s)
    local w = services(s)
    for n = 1, 2 do
      w.add({model = "sedan", owner = {kind = "character", id = "c1"}, state = n == 1 and "spawned" or "stored", location = {x = 3, y = 3, z = 0, heading = 0, world = ""},
             metadata = {resource = "online.garage", look = "", registered_at = n, active = n == 1}})
    end
    w.poses.s1 = {x = 0, y = 0, z = 0, heading = 0}
    s:cut(c[1])
    s:try_command("pv-select", {"s1", "2"})
    s:command("pv-select", {"s1", "2"})
    s:advance(11000)
    pcall(s.ui, s, "online.garage.request", {}, "s1")
    s.cuts = nil
    s:advance(11000)
    test.ok(s:ui("online.garage.request", {}, "s1").ok)
    test.eq(owned(w), 2)
    test.eq(w.cars.v2.state, "spawned")
  end)
end
