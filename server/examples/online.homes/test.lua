-- Tests of online.homes: sixm-server --test-resource server/examples/online.homes

-- The services this resource calls, as stand-ins: per-character data, the server's spawn table, positions, sessions
-- and instances.
local function services(s, data)
  local world = {data = data or {}, spawns = {}, headings = {}, poses = {}, instances = {}, placed = {}}
  local chars = {s1 = "c1", s2 = "c2", s3 = "c3"}
  local names = {s1 = "Ada", s2 = "Bo", s3 = "Cy"}
  s:dependency("gameplay.characters", {version = "2.0.0"})
  s:stub("session.character", function(q) return chars[q.session] end, "sessions.read")
  s:stub("session.get", function(q) return {session = q.session, display_name = names[q.session], account_id = "acc-" .. q.session} end, "sessions.read")
  s:stub("session.list", function()
    local out = {}
    for _, sess in ipairs({"s1", "s2", "s3"}) do
      out[#out + 1] = {session = sess, character_id = chars[sess], state = "active", display_name = names[sess]}
    end
    return out
  end, "sessions.read")
  s:stub("characters.data.get", function(q) local d = world.data[q.character_id]; return d and d[q.key] end, "characters.data")
  s:stub("characters.data.set", function(q)
    world.data[q.character_id] = world.data[q.character_id] or {}
    world.data[q.character_id][q.key] = q.value
    return true
  end, "characters.data")
  s:stub("online.set_spawn", function(q) world.spawns[q.character_id] = {x = q.x, y = q.y, z = q.z}; world.headings[q.character_id] = q.heading; return true end, "sixm.online.spawn")
  s:stub("online.clear_spawn", function(q) world.spawns[q.character_id] = false; return true end, "sixm.online.spawn")
  s:stub("world.player_pose", function(q) return world.poses[q.session] end, "world.read")
  s:stub("instances.of", function(q) return {character_id = q.character_id, instance = world.instances[q.character_id] or "world"} end, "instances.read")
  s:stub("instances.place", function(q)
    world.instances[q.character_id] = q.instance
    world.placed[#world.placed + 1] = {q.character_id, q.instance}
    return {instance = q.instance}
  end, "instances.manage")
  s:stub("instances.return_to_world", function(q)
    world.instances[q.character_id] = nil
    world.placed[#world.placed + 1] = {q.character_id, "world"}
    return {instance = "world"}
  end, "instances.manage")
  s:player({session = "s1", name = "Ada", character_id = "c1"})
  s:player({session = "s2", name = "Bo", character_id = "c2"})
  s:player({session = "s3", name = "Cy", character_id = "c3"})
  return world
end
local RICO = {x = 1960.39, y = 1568.80, z = 4.60}  -- rico-huxley: the Y Hotel lobby's south doors (0.2.43)
local EAST = {x = 1998.29, y = 1580.99, z = 4.60}  -- banner-hotel: the Y Hotel lobby's east doors
local INSIDE = {x = 2001.27, y = 1589.80, z = 25.78}  -- y-hotel-suite (nb15b_hot_1_f1a), both Y Hotel doors' inside
local function rec(id, extra)
  local r = {v = 1, id = id, since = 1}
  for k, v in pairs(extra or {}) do r[k] = v end
  return {home = r}
end
local function find(list, id) for _, a in ipairs(list) do if a.id == id then return a end end end
local function last(s, name, to)
  local m = s:messages({name = name, to = to})
  return m[#m]
end
local function activate(s, sess, char) s:emit("session.character_activated", {session = sess, character_id = char}) end
-- Simulate a server with no surveyed interiors regardless of how many defaults have opened.
local function suite_unmeasured(s)
  local list = {}
  for _, t in ipairs(test.config.interiors) do
    local c = {}
    for k, v in pairs(t) do c[k] = v end
    c.measured = false
    list[#list + 1] = c
  end
  s:config({interiors = list})
end

-- ---- where a character starts (home_spawn_default, the player's own choice) -----------------------------------------
test("a first login gets a starter apartment, saved, and starts at its door (the server default)", function(s)
  local w = services(s)
  activate(s, "s1", "c1")
  local r = w.data.c1.home
  test.ok(r and (r.id == "rico-huxley" or r.id == "banner-hotel"), "a starter with an exterior doorstep")
  test.eq(r.spawn_chosen, nil, "nothing chosen yet")
  test.ok(w.spawns.c1 and w.spawns.c1.x, "the server spawns the character at home")
  test.eq(#s:messages({name = "online.blips", to = "s1"}), 1, "the home blip")
  test.ok(last(s, "online.notify", "s1").data.text:find("Your apartment.*You start here"), "told which apartment is theirs")
  local d = s:command("home", {"s1"})
  test.eq({d.spawn_at_home, d.spawn_default}, {true, "home"})
end)

test("an old record (spawn = true set automatically, never chosen) follows the server default: home", function(s)
  local w = services(s, {c1 = rec("rico-huxley", {spawn = true})})
  activate(s, "s1", "c1")
  test.eq(w.spawns.c1, RICO)
  test.eq(s:command("home", {"s1"}).spawn_at_home, true)
  test.ok(last(s, "online.notify", "s1").data.text:find("^Home: "), "told on joining at home")
end)

test("explicit Start at Home off: marina; on again: home; both survive a rejoin", function(s)
  local w = services(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  test.eq(s:command("home-spawn", {"s1", "off"}).spawn_at_home, false)
  test.eq({w.data.c1.home.spawn, w.data.c1.home.spawn_chosen}, {false, true})
  test.eq(w.spawns.c1, false, "the marina")
  activate(s, "s1", "c1")
  test.eq(w.spawns.c1, false, "rejoin: still the marina")
  local r = s:command("home-spawn", {"s1", "on"})
  test.eq(r.spawn_at_home, true)
  test.eq({w.data.c1.home.spawn, w.data.c1.home.spawn_chosen}, {true, true})
  activate(s, "s1", "c1")
  test.eq(w.spawns.c1, RICO, "rejoin: home")
  test.fails(function() s:command("home-spawn", {"s1", "maybe"}) end, "invalid")
end)

test("home_spawn_default = false: unchosen and old records start at the marina; an explicit on still wins", function(s)
  s:config({home_spawn_default = false})
  local w = services(s, {c1 = rec("rico-huxley", {spawn = true}), c2 = rec("banner-hotel", {spawn = true, spawn_chosen = true})})
  activate(s, "s1", "c1")
  activate(s, "s2", "c2")
  test.eq(w.spawns.c1, false)
  test.eq(w.spawns.c2, EAST)
  test.eq(#s:messages({name = "online.notify", to = "s1"}), 0, "no 'Home:' notice when not starting there")
  test.eq(s:command("home", {"s1"}).spawn_default, "server")
end)

-- ---- races and missions: no home spawn (a death there never sends the player home) ----------------------------------
test("in a race or mission the home is no spawn; back when the player leaves or the activity ends", function(s)
  local w = services(s, {c1 = rec("rico-huxley"), c2 = rec("banner-hotel")})
  activate(s, "s1", "c1")
  activate(s, "s2", "c2")
  s:emit("online.activity.joined", {instance_id = "race-1", type = "race", character_id = "c1", session = "s1"})
  s:emit("online.activity.joined", {instance_id = "race-1", type = "race", character_id = "c2", session = "s2"})
  s:advance(1)
  test.eq({w.spawns.c1, w.spawns.c2}, {false, false}, "no home while racing: a death respawns at the server's points")
  activate(s, "s1", "c1")  -- a reconnect mid-race keeps it so
  test.eq(w.spawns.c1, false)
  s:emit("online.activity.left", {instance_id = "race-1", character_id = "c1", reason = "abandoned"})
  s:advance(1)
  test.eq(w.spawns.c1, RICO, "left the race: home again")
  s:emit("online.activity.ended", {instance_id = "race-1", reason = "finished"})
  s:advance(1)
  test.eq(w.spawns.c2, EAST, "the race ended: home again")
  s:command("home-spawn", {"s1", "off"})
  s:emit("online.activity.joined", {instance_id = "m-1", type = "mission", character_id = "c1", session = "s1"})
  s:emit("online.activity.left", {instance_id = "m-1", character_id = "c1"})
  s:advance(1)
  test.eq(w.spawns.c1, false, "Start at Home off stays off after an activity")
end)

-- ---- the list and moving ----------------------------------------------------------------------------------------------
test("the list: every apartment with its area, tier and price; only apartments one can go into can be chosen", function(s)
  services(s, {c1 = rec("banner-hotel")})
  local r = s:command("home", {"s1"})
  test.eq(r.home.id, "banner-hotel")
  test.eq(#r.apartments, 8)
  for _, id in ipairs({"rico-huxley", "banner-hotel"}) do
    local a = find(r.apartments, id)
    test.eq({a.available, a.interior}, {true, true}, id .. ": the Y Hotel suite is measured")
  end
  local motel = find(r.apartments, "starlet-motel")
  test.eq({motel.available, motel.interior, motel.price_text, motel.owned}, {true, true, "$8,500", false})
  for _, id in ipairs({"vc-heights", "key-lento-house"}) do
    local a = find(r.apartments, id)
    test.eq({a.available, a.interior}, {false, false}, id .. ": the game's own door, but its inside waits for the check")
  end
  test.eq({find(r.apartments, "pegassi-residences").tier, find(r.apartments, "pegassi-residences").available}, {"Penthouse", false})
  local banner, bam = find(r.apartments, "banner-hotel"), find(r.apartments, "bam1-condos")
  test.eq({banner.name, banner.area, banner.tier, banner.price_text, banner.available, banner.current, banner.interior},
          {"Y Hotel East Doors", "Washington Beach, Vice Beach", "Starter", "Free", true, true, true})
  test.eq({bam.available, bam.current}, {false, false})
  test.eq(find(r.apartments, "montana-verde").area, "Little Cuba, Vice City")
  test.eq({r.inside, r.spawn_inside, r.home.interior}, {false, false, true}, "the measured suite is offered; not inside yet")
  test.eq(#r.can_invite, 2, "an inside: the other players can be invited")
end)

test("the list with no measured interior: the game's own doors can be chosen; nobody to invite", function(s)
  suite_unmeasured(s)
  services(s, {c1 = rec("banner-hotel")})
  local r = s:command("home", {"s1"})
  for _, id in ipairs({"vc-heights", "starlet-motel", "key-lento-house"}) do
    local a = find(r.apartments, id)
    test.eq({a.available, a.interior}, {true, false}, id .. ": the game's own door can be chosen; its inside waits for the check")
  end
  test.eq({find(r.apartments, "banner-hotel").available, find(r.apartments, "banner-hotel").interior}, {true, false})
  test.eq({r.inside, r.spawn_inside, r.home.interior}, {false, false, false}, "no unmeasured interior is offered")
  test.eq(r.can_invite, nil, "no inside: nobody to invite")
end)

test("choosing an apartment saves it; the next start follows the player's choice", function(s)
  local w = services(s, {c1 = rec("banner-hotel")})
  activate(s, "s1", "c1")
  local r = s:command("home-move", {"s1", "rico-huxley"})
  test.eq(r.home.id, "rico-huxley")
  test.eq(w.data.c1.home.id, "rico-huxley")
  test.eq(w.spawns.c1, RICO, "the default: home, which moved")
  test.ok(r.text:find("You start there next time"), "the answer says where they start")
  local blips = last(s, "online.blips", "s1")
  test.eq({blips.data.layer, blips.data.blips[1].id, blips.data.blips[1].x}, {"home", "rico-huxley", RICO.x}, "the blip moved")
  s:command("home-spawn", {"s1", "off"})
  s:advance(10000)
  local off = s:command("home-move", {"s1", "banner-hotel"})
  test.eq(w.spawns.c1, false, "Start at Home off stays off after a move")
  test.ok(off.text:find("marina"), "and the answer says so")
  local same = s:command("home-move", {"s1", "banner-hotel"})
  test.ok(same.home.id == "banner-hotel" and same.text:find("already"), "choosing the apartment you live in keeps it (no error)")
  local ok, err = s:try_command("home-move", {"s1", "bam1-condos"})
  test.ok(not ok and err:find("unavailable"), "an apartment without a measured doorstep cannot be chosen")
  ok, err = s:try_command("home-move", {"s1", "nowhere"})
  test.ok(not ok and err:find("not%-found"))
end)

test("too many changes in a row are refused", function(s)
  services(s, {c1 = rec("banner-hotel")})
  for k = 1, 5 do s:command("home-spawn", {"s1", k % 2 == 0 and "on" or "off"}) end
  local ok, err = s:try_command("home-spawn", {"s1", "on"})
  test.ok(not ok and err:find("too%-fast"))
  s:advance(10000)
  test.ok(s:try_command("home-spawn", {"s1", "on"}), "fine again after 10 s")
end)

test("bug 6: a saved apartment missing from config falls back to a starter instead of locking the character out", function(s)
  local w = services(s, {c1 = rec("demolished-tower", {spawn = true, spawn_chosen = true})})
  activate(s, "s1", "c1")
  local r = w.data.c1.home
  test.ok(r.id == "rico-huxley" or r.id == "banner-hotel", "a new starter apartment was saved")
  test.ok(last(s, "online.notify", "s1").data.text:find("no longer offered"), "the player is told")
  test.ok(s:command("home", {"s1"}).home, "home works")
end)

test("an unreadable record (wrong version) also falls back", function(s)
  local w = services(s, {c2 = {home = {v = 7, id = "rico-huxley"}}})
  test.ok(s:command("home", {"s2"}).home, "home answers")
  test.eq(w.data.c2.home.v, 1)
end)

test("home_of: the home and whether the character starts there, without assigning one", function(s)
  local w = services(s, {c1 = rec("rico-huxley", {spawn = true, spawn_chosen = true})})
  local h = s:export("home_of", "c1")
  test.eq({h.id, h.x, h.spawn, h.parking}, {"rico-huxley", RICO.x, true, nil})
  test.eq(s:export("home_of", "c2"), nil)
  test.eq(w.data.c2, nil, "home_of never saves")
  s:command("home-spawn", {"s1", "off"})
  test.eq(s:export("home_of", "c1").spawn, false)
end)

test("home_of: an old automatic record follows the default (home); with the default off it does not count", function(s)
  services(s, {c1 = rec("rico-huxley", {spawn = true})})
  test.eq(s:export("home_of", "c1").spawn, true)
end)
test("home_of with home_spawn_default = false: an unchosen record is not a home start (the car is not parked there)", function(s)
  s:config({home_spawn_default = false})
  services(s, {c1 = rec("rico-huxley", {spawn = true})})
  test.eq(s:export("home_of", "c1").spawn, false)
end)

test("route home: an objective, cleared on arrival (within 6 m, height within 4 m)", function(s)
  local w = services(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  s:command("home-route", {"s1"})
  local obj = last(s, "online.objective", "s1")
  test.eq({obj.data.x, obj.data.source}, {RICO.x, "home"})
  w.poses.s1 = {x = RICO.x, y = RICO.y + 5.4, z = RICO.z + 2.5}  -- 5.4 m off and 2.5 m up: arrived (the old 3 m sphere never cleared this)
  s:advance(600)
  test.eq(last(s, "online.objective", "s1").data.text, "")
end)

test("no character: refused", function(s)
  services(s)
  s:player({session = "s9", name = "Nobody"})
  local ok, err = s:try_command("home", {"s9"})
  test.ok(not ok and err:find("no%-character"))
end)

-- ---- interiors -----------------------------------------------------------------------------------------------------
test("unmeasured interiors stay off: no door for the game, Start Inside and invitations refused", function(s)
  suite_unmeasured(s)
  services(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  test.eq(last(s, "online.home_door", "s1").data, {}, "doorstep only: no door")
  local ok, err = s:try_command("home-inside", {"s1", "on"})
  test.ok(not ok and err:find("no inside"))
  ok, err = s:try_command("home-invite", {"s1", "s2"})
  test.ok(not ok and err:find("no inside"))
end)

-- A test server measuring the candidates: try_unmeasured_interiors.
local function measuring(s, data)
  s:config({try_unmeasured_interiors = true})
  return services(s, data)
end
local function walk_in(s, w, sess)
  w.poses[sess] = {x = RICO.x, y = RICO.y + 1, z = RICO.z}  -- at the door
  s:advance(500)
  w.poses[sess] = {x = INSIDE.x, y = INSIDE.y, z = INSIDE.z}  -- the game moved them in
  s:advance(500)
end
local NAMES = {["rico-huxley"] = "Y Hotel", ["banner-hotel"] = "Y Hotel East Doors"}
local function by_name_of(id) return NAMES[id] end

-- ---- 0.2.42 in-game test (2026-12-16): an apartment with no way in --------------------------------------------
-- The owner's character owned Bam1 Condos (an older assignment): no street door, so no door, no prompt anywhere.
test("an apartment with no street door: the character is moved once to an offered starter, told, with its blip and door", function(s)
  local w = measuring(s, {c1 = rec("bam1-condos", {spawn = true, spawn_chosen = true})})
  activate(s, "s1", "c1")
  local r = w.data.c1.home
  test.ok(r.id == "rico-huxley" or r.id == "banner-hotel", "a starter apartment first: " .. tostring(r.id))
  test.eq({r.moved_from, r.spawn, r.spawn_chosen}, {"bam1-condos", true, true}, "saved; the player's own choices kept")
  local h = s:command("home", {"s1"})
  test.ok(last(s, "online.notify", "s1").data.text:find("^Your apartment moved to ~y~.*: the old one has no way in yet%."),
          last(s, "online.notify", "s1").data.text)
  test.eq(h.home.moved_from, "Bam1 Condos")
  local b = last(s, "online.blips", "s1").data
  test.eq({b.layer, #b.blips, b.blips[1].id}, {"home", 1, r.id}, "the blip is on the new home")
  for _, m in ipairs(s:messages({name = "online.blips", to = "s1"})) do
    for _, x in ipairs(m.data.blips) do test.ok(x.id ~= "bam1-condos", "never a blip for the home with no way in") end
  end
  local d = last(s, "online.home_door", "s1").data
  test.ok(d.entrance and d.inside and d.label == by_name_of(r.id), "the game gets the new home's door")
  test.eq(w.spawns.c1, r.id == "rico-huxley" and RICO or EAST, "and starts at it")
  -- Once: the next start keeps the new home, with the ordinary notice.
  local n = #s:messages({name = "online.notify", to = "s1"})
  activate(s, "s1", "c1")
  test.eq(w.data.c1.home.id, r.id, "kept")
  local msgs = s:messages({name = "online.notify", to = "s1"})
  test.eq(#msgs, n + 1)
  test.ok(msgs[#msgs].data.text:find("^Home: "), "no second move notice")
  -- /home-move still works, and the old apartment cannot be chosen back.
  local other = r.id == "rico-huxley" and "banner-hotel" or "rico-huxley"
  test.eq(s:command("home-move", {"s1", other}).home.id, other)
  local ok, err = s:try_command("home-move", {"s1", "bam1-condos"})
  test.ok(not ok and err:find("unavailable"))
end)

test("no apartment can be gone into yet (no interior measured): a home with no street door still moves to a starter door", function(s)
  suite_unmeasured(s)
  local w = services(s, {c1 = rec("montana-verde"), c2 = rec("vc-heights")})
  activate(s, "s1", "c1")
  activate(s, "s2", "c2")
  local r = w.data.c1.home
  test.ok((r.id == "rico-huxley" or r.id == "banner-hotel") and r.moved_from == "montana-verde", tostring(r.id))
  test.ok(w.spawns.c1 and w.spawns.c1.x, "starts at its door")
  test.eq(w.data.c2.home.id, "vc-heights", "a home with a street door stays while no inside is offered anywhere")
  test.eq(last(s, "online.blips", "s2").data.blips[1].id, "vc-heights")
end)

test("once insides are offered, a home without one moves too; only offered homes get a blip or can be chosen", function(s)
  s:config({interiors = {{id = "suite", name = "int_hot_1_gfa_bespoke", measured = true, inside = {x = 1, y = 2, z = 73}},
                         {id = "loft", name = "int_con_4_gfa_bespoke", inside = {x = 9, y = 9, z = 80}}},
            homes = {{id = "a", name = "A", entrance = {x = 0, y = 0, z = 3}, interior = "suite"},
                     {id = "b", name = "B", starter = false, entrance = {x = 50, y = 0, z = 3}, interior = "loft"}}})
  local w = services(s, {c1 = rec("b")})
  activate(s, "s1", "c1")
  test.eq({w.data.c1.home.id, w.data.c1.home.moved_from}, {"a", "b"})
  test.eq(last(s, "online.blips", "s1").data.blips[1].id, "a")
  local r = s:command("home", {"s1"})
  test.eq({find(r.apartments, "a").available, find(r.apartments, "b").available}, {true, false})
  local ok, err = s:try_command("home-move", {"s1", "b"})
  test.ok(not ok and err:find("no way in"), tostring(err))
end)

test("nothing offered at all: no home blip", function(s)
  s:config({homes = {{id = "a", name = "A", exterior_spawn = false, entrance = {x = 0, y = 0, z = 3}}}})
  local w = services(s, {c1 = rec("a")})
  activate(s, "s1", "c1")
  test.eq(w.data.c1.home.id, "a", "nowhere to move to: kept")
  local b = last(s, "online.blips", "s1")
  test.eq(b and #b.data.blips or 0, 0, "no blip for a home one cannot enter")
end)


test("the door: entrance, inside and the apartment's name go to the game", function(s)
  measuring(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  local d = last(s, "online.home_door", "s1").data
  test.eq({d.entrance.x, d.inside.z, d.label, d.owner, d.move}, {RICO.x, 25.78, "Y Hotel", true, nil})
  test.eq(d.interior, {hash = "0x10BDB692", name = "nb15b_hot_1_f1a_bespoke", sets = {}}, "the game is told which interior to find there")
  test.eq(s:command("home", {"s1"}).home.interior, true)
end)

test("the official config: a rico-huxley (Y Hotel) owner gets the door to the measured Y Hotel suite, with the game's hash", function(s)
  services(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  local d = last(s, "online.home_door", "s1").data
  test.eq({d.entrance.x, d.inside.x, d.inside.y, d.inside.z, d.label, d.owner}, {RICO.x, INSIDE.x, INSIDE.y, INSIDE.z, "Y Hotel", true})
  test.eq({d.interior.name, d.interior.hash}, {"nb15b_hot_1_f1a_bespoke", "0x10BDB692"})
end)

test("walking in places the owner in their private instance; walking out puts them back where they were", function(s)
  local w = measuring(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  w.instances.c1 = "solo:c1"
  walk_in(s, w, "s1")
  test.eq(w.instances.c1, "home:c1")
  local r = s:command("home", {"s1"})
  test.eq({r.inside, r.inside_name, r.guest}, {true, "Y Hotel", false})
  w.poses.s1 = {x = RICO.x, y = RICO.y, z = RICO.z}  -- out of the door
  s:advance(500)
  test.eq(w.instances.c1, "solo:c1", "back in the solo session")
  test.eq(s:command("home", {"s1"}).inside, false)
end)

test("being in the interior without coming through the door (a flight past, a menu teleport) changes nothing", function(s)
  local w = measuring(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  w.poses.s1 = {x = INSIDE.x, y = INSIDE.y, z = INSIDE.z}
  s:advance(1000)
  test.eq(w.instances.c1, nil, "still the open world")
end)

test("another resource moving the player (a session change) ends the stay without overriding it", function(s)
  local w = measuring(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  walk_in(s, w, "s1")
  w.instances.c1 = "solo:c1"
  s:emit("gameplay.instance.entered", {character_id = "c1", instance = "solo:c1"})
  test.eq(s:command("home", {"s1"}).inside, false)
  test.eq(w.instances.c1, "solo:c1", "not returned to the world")
end)

test("a party instance whose host ended it is not restored: the open world instead", function(s)
  local w = measuring(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  w.instances.c1 = "invite:c3"
  w.instances.c3 = "invite:c3"
  walk_in(s, w, "s1")
  w.instances.c3 = nil  -- the host went public
  w.poses.s1 = {x = RICO.x, y = RICO.y, z = RICO.z}
  s:advance(500)
  test.eq(w.instances.c1, nil)
end)

test("invite: the guest gets a route; the door opens only while the owner is inside; owner leaving moves guests out", function(s)
  local w = measuring(s, {c1 = rec("rico-huxley"), c2 = rec("banner-hotel")})
  activate(s, "s1", "c1")
  activate(s, "s2", "c2")
  local r = s:ui("online.homes.invite", {player = "s2"}, "s1")
  test.ok(r.ok, "invited")
  local can = s:command("home", {"s1"}).can_invite
  test.eq({#can, can[1].name, can[1].invited, can[2].name}, {2, "Bo", true, "Cy"})
  test.ok(last(s, "online.objective", "s2").data.text:find("Ada"), "a route to the host")
  test.eq(last(s, "online.home_door", "s2").data.label, "Y Hotel East Doors", "not yet: their own door while Ada is out")
  walk_in(s, w, "s1")
  local d = last(s, "online.home_door", "s2").data
  test.eq({d.label, d.owner}, {"Y Hotel", false}, "Ada is home: Bo's door is Ada's")
  walk_in(s, w, "s2")
  test.eq(w.instances.c2, "home:c1", "the guest is in the owner's instance")
  test.ok(last(s, "online.notify", "s1").data.text:find("Bo"), "the owner is told")
  local o = s:command("home", {"s1"})
  test.eq(o.guests, {"Bo"})
  local g = s:command("home", {"s2"})
  test.eq({g.inside, g.guest, g.inside_owner}, {true, true, "Ada"})
  -- Ada leaves: Bo is asked out (a server move), and put back in the world if the game does not move him.
  w.poses.s1 = {x = RICO.x, y = RICO.y, z = RICO.z}
  s:advance(500)
  local mv = last(s, "online.home_door", "s2").data.move
  test.eq(mv and mv.to, "outside", "the guest's game is asked to move out")
  s:advance(30500)
  test.eq(w.instances.c2, nil, "the game did not: the server ends the stay anyway")
  test.eq(s:command("home", {"s2"}).inside, false)
  test.eq(last(s, "online.home_door", "s2").data.label, "Y Hotel East Doors", "the visit ended: their own door again")
end)

test("doorbell: a player at the door rings, the owner inside lets them in, the game moves them in", function(s)
  local w = measuring(s, {c1 = rec("rico-huxley"), c2 = rec("banner-hotel")})
  activate(s, "s1", "c1")
  activate(s, "s2", "c2")
  local ok, err = s:try_command("home-knock", {"s2"})
  test.ok(not ok and err:find("position"), "no position yet")
  w.poses.s2 = {x = RICO.x + 2, y = RICO.y, z = RICO.z}
  ok, err = s:try_command("home-knock", {"s2"})
  test.ok(not ok and err:find("nobody is home"), "Ada is not inside")
  walk_in(s, w, "s1")
  w.poses.s2 = {x = RICO.x + 2, y = RICO.y, z = RICO.z}
  test.ok(s:ui("online.homes.knock", {}, "s2").ok, "rang")
  test.ok(last(s, "online.notify", "s1").data.text:find("Bo.*door"), "the owner hears it")
  local again = s:ui("online.homes.knock", {}, "s2")
  test.eq(again.code, "too_fast")
  local k = s:command("home", {"s1"}).knocks
  test.eq({#k, k[1].name, k[1].session}, {1, "Bo", "s2"})
  test.ok(s:ui("online.homes.letin", {player = "s2"}, "s1").ok)
  local d = last(s, "online.home_door", "s2").data
  test.eq({d.label, d.move and d.move.to}, {"Y Hotel", "inside"}, "moved in by the server")
  w.poses.s2 = {x = INSIDE.x + 1, y = INSIDE.y, z = INSIDE.z}
  s:advance(500)
  test.eq(w.instances.c2, "home:c1")
  test.eq(s:command("home", {"s1"}).knocks, {}, "the doorbell was answered")
  local nope = s:ui("online.homes.letin", {player = "s3"}, "s1")
  test.eq(nope.code, "not_found", "nobody else rang")
end)

test("ask guests to leave, and a guest leaving through the menu", function(s)
  local w = measuring(s, {c1 = rec("rico-huxley"), c2 = rec("banner-hotel")})
  activate(s, "s1", "c1")
  activate(s, "s2", "c2")
  walk_in(s, w, "s1")
  s:command("home-invite", {"s1", "s2"})
  walk_in(s, w, "s2")
  test.eq(s:ui("online.homes.leave", {}, "s2").ok, true)
  test.eq(last(s, "online.home_door", "s2").data.move.to, "outside")
  w.poses.s2 = {x = RICO.x, y = RICO.y, z = RICO.z}
  s:advance(500)
  test.eq(w.instances.c2, nil)
  local r = s:ui("online.homes.kick", {}, "s1")
  test.eq(r.code, "not_found", "no guests now")
  activate(s, "s3", "c3")
  test.eq(s:ui("online.homes.leave", {}, "s3").code, "invalid", "not in an apartment")
end)

test("Start Inside: only when chosen; the game is moved in once it is at the door; it implies Start at Home", function(s)
  local w = measuring(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  local r = s:ui("online.homes.inside", {enabled = true}, "s1")
  test.ok(r.ok and r.result.spawn_inside and r.result.spawn_at_home)
  test.eq(w.spawns.c1, RICO, "starts at the door")
  activate(s, "s1", "c1")
  w.poses.s1 = {x = RICO.x, y = RICO.y, z = RICO.z}
  s:advance(500)
  s:advance(2500)
  test.eq(last(s, "online.home_door", "s1").data.move.to, "inside", "moved in")
  -- The game could not: told after 30 s.
  s:advance(30500)
  test.ok(last(s, "online.notify", "s1").data.text:find("did not load"))
  s:command("home-spawn", {"s1", "off"})
  test.eq(s:command("home", {"s1"}).spawn_inside, false, "Start at Home off ends Start Inside")
end)

test("choosing the marina while the doorway settles cancels the queued interior move", function(s)
  local w = measuring(s, {c1 = rec("rico-huxley", {inside_spawn = true, spawn = true, spawn_chosen = true})})
  activate(s, "s1", "c1")
  w.poses.s1 = RICO
  s:advance(500)
  s:command("home-spawn", {"s1", "off"})
  s:advance(2500)
  test.ok(not last(s, "online.home_door", "s1").data.move, "no delayed inside move")
  activate(s, "s1", "c1")
  test.eq(w.spawns.c1, false, "marina saved for rejoin")
  s:command("home-move", {"s1", "banner-hotel"})
  test.eq(w.spawns.c1, false, "moving home preserves marina")
  s:command("home-spawn", {"s1", "on"})
  activate(s, "s1", "c1")
  test.eq(w.spawns.c1, EAST, "new doorstep saved for rejoin")
end)

test("moving home while inside is refused; moving cancels invitations", function(s)
  local w = measuring(s, {c1 = rec("rico-huxley"), c2 = rec("banner-hotel")})
  activate(s, "s1", "c1")
  activate(s, "s2", "c2")
  walk_in(s, w, "s1")
  s:command("home-invite", {"s1", "s2"})
  local ok, err = s:try_command("home-move", {"s1", "banner-hotel"})
  test.ok(not ok and err:find("leave the apartment"))
  w.poses.s1 = {x = RICO.x, y = RICO.y, z = RICO.z}
  s:advance(500)
  s:command("home-move", {"s1", "banner-hotel"})
  test.eq(s:command("home", {"s2"}).visit, nil, "the invitation is gone")
end)

test("an owner disconnecting moves the guests out; their records are forgotten", function(s)
  local w = measuring(s, {c1 = rec("rico-huxley"), c2 = rec("banner-hotel")})
  activate(s, "s1", "c1")
  activate(s, "s2", "c2")
  walk_in(s, w, "s1")
  s:command("home-invite", {"s1", "s2"})
  walk_in(s, w, "s2")
  s:emit("session.suspended", {session = "s1", character_id = "c1"})
  test.eq(last(s, "online.home_door", "s2").data.move.to, "outside")
  test.eq(w.instances.c1, nil, "the owner left the instance")
end)

test("surveyors measure points (others are refused); a measured inside opens the door for this run", function(s)
  s:config({surveyors = {"Ada"}})
  local w = services(s, {c1 = rec("rico-huxley"), c2 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  activate(s, "s2", "c2")
  w.poses.s1 = {x = 2001.2, y = 1589.6, z = 25.79, heading = 92}
  w.poses.s2 = w.poses.s1
  local ok, err = s:try_command("home-measure", {"s2", "rico-huxley", "inside"})
  test.ok(not ok and err:find("not%-permitted"))
  local line = s:command("home-measure", {"s1", "rico-huxley", "inside"})
  test.ok(line:find('%[%[interiors%]%] id = "y%-hotel%-suite": inside = {x = 2001.20, y = 1589.60, z = 25.79, heading = 92.0}'), line)
  local d = last(s, "online.home_door", "s2").data
  test.eq({d.inside.x, d.label}, {2001.2, "Y Hotel"}, "everyone living there gets the door")
  test.eq(s:store_get("survey:y-hotel-suite").inside.x, 2001.2, "kept in the store")
  line = s:command("home-measure", {"s1", "rico-huxley", "parking"})
  test.ok(line:find("parking = "))
  test.eq(s:export("home_of", "c1").parking.x, 2001.2)
  test.fails(function() s:command("home-measure", {"s1", "rico-huxley", "roof"}) end, "invalid")
end)

-- ---- the interior catalogue, tiers, home-try, home-check --------------------------------------------------------------
test("the catalogue: the Y Hotel and Starlet Motel rooms are measured", function(s)
  s:config({surveyors = {"Ada"}})
  local w = services(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  local list = s:command("home-try", {"s1"})
  for _, id in ipairs({"y%-hotel%-suite %(Starter, nb15b_hot_1_f1a_bespoke, measured%)", "vc%-heights%-apartment %(Apartment, nm16_apt_1_gfa_bespoke, UNMEASURED",
                       "vc%-heights%-landing %(Apartment", "starlet%-motel%-room %(Motel, lo_int101_mot_1_gfe_bespoke, measured%)",
                       "key%-lento%-house %(House, ky35_hse_1_gfa_bespoke", "little%-cuba%-flat %(Apartment",
                       "sky%-residence %(Condo", "pegassi%-penthouse %(Penthouse"}) do
    test.ok(list:find(id), id)
  end
  test.ok(not list:find("hotel%-room") and not list:find("sky%-flat"), "the two that failed in game are gone")
  test.eq(last(s, "online.home_door", "s1").data.inside.x, INSIDE.x, "the measured suite: its door")
  test.eq(w.instances.c1, nil)
end)

test("a measured catalogue interior opens every apartment using it, with its entity sets", function(s)
  s:config({interiors = {{id = "suite", tier = "Starter", name = "int_hot_1_gfa_bespoke", measured = true,
                          inside = {x = 1, y = 2, z = 73}, entity_sets = {"hash_6A067574", 5, "0x054EB369"}}},
            homes = {{id = "a", name = "A", entrance = {x = 0, y = 0, z = 3}, interior = "suite"},
                     {id = "b", name = "B", entrance = {x = 50, y = 0, z = 3}, interior = "suite"},
                     {id = "c", name = "C", entrance = {x = 90, y = 0, z = 3}, interior = "nowhere"}}})
  local w = services(s, {c1 = rec("a"), c2 = rec("b"), c3 = rec("c")})
  activate(s, "s1", "c1")
  activate(s, "s2", "c2")
  activate(s, "s3", "c3")
  local d1, d2 = last(s, "online.home_door", "s1").data, last(s, "online.home_door", "s2").data
  test.eq({d1.inside.z, d1.interior.name, d1.interior.sets}, {73, "int_hot_1_gfa_bespoke", {"hash_6A067574", "0x054EB369"}})
  test.eq({d2.entrance.x, d2.inside.x}, {50, 1}, "B shares the interior, from its own door")
  -- C names an interior the catalogue does not have: no way in while A and B have one, so its owner is moved.
  local d3 = last(s, "online.home_door", "s3").data
  test.ok(d3.label == "A" or d3.label == "B", "an unknown interior id: no way in; moved to an apartment that has one")
  test.ok(w.data.c3.home.id ~= "c" and w.data.c3.home.moved_from == "c")
  -- Two owners in the same interior are in two instances.
  w.poses.s1 = {x = 0, y = 0.5, z = 3}
  w.poses.s2 = {x = 50, y = 0.5, z = 3}
  s:advance(500)
  w.poses.s1 = {x = 1, y = 2, z = 73}
  w.poses.s2 = {x = 1.5, y = 2, z = 73}
  s:advance(500)
  test.eq({w.instances.c1, w.instances.c2}, {"home:c1", "home:c2"}, "private: one instance per owner")
end)

test("home-try: a surveyor goes into any interior from where they stand, alone, and leaves by that spot", function(s)
  s:config({surveyors = {"Ada"}})
  local w = services(s, {c1 = rec("rico-huxley"), c2 = rec("banner-hotel")})
  activate(s, "s1", "c1")
  activate(s, "s2", "c2")
  local ok, err = s:try_command("home-try", {"s2", "starlet-motel-room"})
  test.ok(not ok and err:find("not%-permitted"), "surveyors only")
  ok, err = s:try_command("home-try", {"s1", "starlet-motel-room"})
  test.ok(not ok and err:find("position"), "needs a position")
  w.poses.s1 = {x = 100, y = 200, z = 5, heading = 30}
  test.ok(not s:try_command("home-try", {"s1", "attic"}), "unknown interior")
  local text = s:command("home-try", {"s1", "starlet-motel-room"})
  test.ok(text:find("starlet%-motel%-room %(Motel, lo_int101_mot_1_gfe_bespoke, measured%)") and text:find("ViceHook.log"), text)
  local d = last(s, "online.home_door", "s1").data
  test.eq({d.entrance.x, d.entrance.y, d.inside.z, d.interior.name, d.move and d.move.to},
          {100, 200, 66.83, "lo_int101_mot_1_gfe_bespoke", "inside"}, "the door is where they stand; the game is moved in")
  w.poses.s1 = {x = -5365.3, y = 3481.9, z = 66.81}  -- the game placed them
  s:advance(500)
  test.eq(w.instances.c1, "home:c1", "alone in their private instance")
  test.eq(s:command("home", {"s1"}).inside_name, "Trial: Starlet Motel Room")
  local chk = s:command("home-check", {"s1"})
  test.ok(chk:find("nearest interior starlet%-motel%-room") and chk:find("IN its zone") and chk:find("instance home:c1") and
          chk:find("inside try:s1"), chk)
  -- Measuring there updates the catalogue interior for this run.
  local line = s:command("home-measure", {"s1", "starlet-motel-room", "inside"})
  test.ok(line:find('id = "starlet%-motel%-room": inside = {x = %-5365.30'), line)
  test.eq(last(s, "online.home_door", "s1").data.inside.x, -5365.3, "the trial door follows the measurement")
  -- Out through the door: back where they stood, the trial over, their own door again (the Y Hotel's: the suite is measured).
  w.poses.s1 = {x = 100, y = 200, z = 5}
  s:advance(500)
  test.eq(w.instances.c1, nil, "back in the world")
  test.eq(last(s, "online.home_door", "s1").data.label, "Y Hotel", "the trial ended")
  test.ok(s:command("home-check", {"s1"}):find("outside"), "home-check: outside")
end)

test("home-try that the game never carries out ends after 30 s; inside an apartment it is refused", function(s)
  s:config({surveyors = {"Ada"}, try_unmeasured_interiors = true})
  local w = services(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  w.poses.s1 = {x = 10, y = 10, z = 5}
  s:command("home-try", {"s1", "sky-residence"})
  s:advance(30500)
  test.ok(last(s, "online.notify", "s1").data.text:find("did not load"))
  test.eq(last(s, "online.home_door", "s1").data.label, "Y Hotel", "back to their own door")
  walk_in(s, w, "s1")
  local ok, err = s:try_command("home-try", {"s1", "sky-residence"})
  test.ok(not ok and err:find("leave the apartment"))
end)

test("home-measure: entrance and parking belong to apartments, inside and wardrobe to interiors", function(s)
  s:config({surveyors = {"Ada"}})
  suite_unmeasured(s)  -- while no apartment can be gone into, a measured doorstep is enough to be chosen
  local w = services(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  w.poses.s1 = {x = 1, y = 2, z = 3}
  test.ok(not s:try_command("home-measure", {"s1", "starlet-motel-room", "entrance"}), "an interior has no entrance")
  test.ok(s:command("home-measure", {"s1", "starlet-motel-room", "wardrobe"}):find('id = "starlet%-motel%-room": wardrobe = '))
  test.ok(s:command("home-measure", {"s1", "bam1-condos", "entrance"}):find('id = "bam1%-condos": entrance = .*remove exterior_spawn = false'))
  test.eq(find(s:command("home", {"s1"}).apartments, "bam1-condos").available, false,
          "offered = false (0.2.43: no apartment interior in Bam1's building) wins over a measured doorstep")
  test.fails(function() s:command("home-measure", {"s1", "montana-verde", "entrance"}) end, "not this apartment's building")
end)

-- ---- 0.2.42: the game's safehouses, surveying kept in the store, arriving through the door -----------------------------
test("the game's safehouses: their doors, insides and the game's interior names go to the game on a test server", function(s)
  local w = measuring(s, {c1 = rec("starlet-motel"), c2 = rec("vc-heights"), c3 = rec("key-lento-house")})
  activate(s, "s1", "c1")
  activate(s, "s2", "c2")
  activate(s, "s3", "c3")
  local m = last(s, "online.home_door", "s1").data
  test.eq({m.entrance.x, m.entrance.z, m.inside.x, m.inside.heading, m.interior.name},
          {-5361.6, 66.83, -5365.46, -144.4, "lo_int101_mot_1_gfe_bespoke"})  -- 215.6 written in (-180, 180] (6101ada)
  local v = last(s, "online.home_door", "s2").data
  test.eq({v.entrance.z, v.inside.z, v.interior.name}, {3.81, 8.1, "nm16_apt_1_gfa_bespoke"})
  local k = last(s, "online.home_door", "s3").data
  test.eq({k.inside.y, k.interior.name}, {-5532.41, "ky35_hse_1_gfa_bespoke"})
  test.eq(w.spawns.c1, {x = -5361.6, y = 3484.75, z = 66.83}, "starts at the motel room's door")
end)

test("a motel room: the walkway outside the door is never inside, even within the zone", function(s)
  local w = measuring(s, {c1 = rec("starlet-motel")})
  activate(s, "s1", "c1")
  local door, inside = {x = -5361.60, y = 3484.75, z = 66.83}, {x = -5365.46, y = 3481.83, z = 66.83}
  w.poses.s1 = door
  s:advance(500)
  w.poses.s1 = {x = door.x + 1.5, y = door.y - 3, z = door.z}  -- along the walkway, 4.8 m from the inside point
  s:advance(500)
  test.eq(w.instances.c1, nil, "walking past the door is not going in")
  w.poses.s1 = {x = inside.x + 0.4, y = inside.y, z = inside.z - 0.02}  -- the door put them in the room
  s:advance(500)
  test.eq(w.instances.c1, "home:c1", "in the room")
  w.poses.s1 = {x = inside.x - 2.5, y = inside.y - 2, z = inside.z}  -- walking about the room
  s:advance(500)
  test.eq(w.instances.c1, "home:c1", "still in")
  w.poses.s1 = door  -- Exit apartment: placed at the door, which is within the zone
  s:advance(500)
  test.eq(w.instances.c1, nil, "out at the door")
  test.eq(s:command("home", {"s1"}).inside, false)
end)

test("/home survey: surveyors record points kept in the store, try insides, check where they stand; others are refused", function(s)
  s:config({surveyors = {"Ada"}})
  suite_unmeasured(s)  -- otherwise the VC Heights owners are moved to the measured suite
  local w = services(s, {c1 = rec("vc-heights"), c2 = rec("vc-heights")})
  activate(s, "s1", "c1")
  activate(s, "s2", "c2")
  w.poses.s1 = {x = -482.5, y = 1222.0, z = 3.85, heading = 200}
  w.poses.s2 = w.poses.s1
  local ok, err = s:try_command("home", {"s2", "survey", "vc-heights", "entrance"})
  test.ok(not ok and err:find("not%-permitted"), "surveyors only")
  test.eq(last(s, "online.home_door", "s2").data, {}, "unmeasured inside: no door yet")
  local status = s:command("home", {"s1", "survey"})
  test.ok(status:find("nearest street door vc%-heights: 0.4 m") and status:find("counts you outside"), status)
  local list = s:command("home", {"s1", "survey", "list"})
  test.ok(list:find("vc%-heights %(Apartment%): door %-482.75, 1222.26, 3.81 %[the game: storyhubs") and
          list:find("NOT OFFERED: its inside is unmeasured"), list)
  local line = s:command("home", {"s1", "survey", "vc-heights", "entrance"})
  -- 0.2.43: a game heading of 200 is written in (-180, 180] (a 270 door left the join stuck at "world").
  test.ok(line:find('%[%[homes%]%] id = "vc%-heights": entrance = {x = %-482.50, y = 1222.00, z = 3.85, heading = %-160.0}'), line)
  test.eq(s:store_get("survey:vc-heights").entrance.x, -482.5, "kept")
  w.poses.s1 = {x = -473.0, y = 1234.0, z = 8.12, heading = 47}
  line = s:command("home", {"s1", "survey", "vc-heights", "inside"})
  test.ok(line:find('id = "vc%-heights%-apartment": inside = {x = %-473.00, y = 1234.00, z = 8.12, heading = 47.0}  # and measured = true'), line)
  local d = last(s, "online.home_door", "s2").data
  test.eq({d.entrance.x, d.inside.x, d.label}, {-482.5, -473, "VC Heights Apts"}, "measured: everyone living there gets the door at once")
  test.ok(s:command("home", {"s1", "survey", "list"}):find("vc%-heights %(Apartment%).*surveyed in game by acc%-s1.*OFFERED"), "the list says so")
  test.ok(not s:try_command("home", {"s1", "survey", "vc-heights", "roof"}), "an unknown point")
  test.ok(not s:try_command("home", {"s1", "survey", "nowhere", "inside"}), "an unknown id")
  -- go: into the other side of the door from where the surveyor stands.
  w.poses.s1 = {x = -482.5, y = 1222.0, z = 3.85}
  test.ok(s:command("home", {"s1", "survey", "vc-heights-landing", "go"}):find("Trying vc%-heights%-landing"))
  test.eq(last(s, "online.home_door", "s1").data.move.to, "inside")
  -- clear: config.toml's points again, and out of the store.
  test.ok(s:command("home", {"s1", "survey", "vc-heights-apartment", "clear"}):find("cleared"))
  test.eq(s:store_get("survey:vc-heights-apartment"), nil)
  test.eq(s:command("home", {"s2"}).home.interior, false, "unmeasured again")
end)

test("surveyed points come back after a restart and open the door; the console records where a player stands", function(s)
  s:store_set("survey:starlet-motel-room", {inside = {x = -5365.4, y = 3481.9, z = 66.84, heading = 215}, by = "acc-s9"})
  s:store_set("survey:bam1-condos", {entrance = {x = -650.0, y = -560.0, z = 3.3, heading = 90}, by = "acc-s9"})
  local w = services(s, {c1 = rec("starlet-motel")})
  activate(s, "s1", "c1")
  local d = last(s, "online.home_door", "s1").data
  test.eq({d.inside.x, d.inside.heading}, {-5365.4, -145}, "the recorded inside (stored as 215 before 0.2.43: sent in (-180, 180]), offered without try_unmeasured_interiors")
  local r = s:command("home", {"s1"})
  test.eq({r.home.interior, find(r.apartments, "bam1-condos").available}, {true, false},
          "a recorded street door with an unmeasured inside cannot be chosen once another apartment can be gone into")
  w.poses.s2 = {x = -2350.1, y = -5532.3, z = 7.05, heading = 0}
  activate(s, "s2", "c2")
  test.ok(s:command("home-survey", {"key-lento-house", "inside", "s2"}):find('id = "key%-lento%-house": inside = {x = %-2350.10'))
  test.eq(s:store_get("survey:key-lento-house").by, "operator")
  test.fails(function() s:command("home-survey", {"key-lento-house", "inside"}) end, "invalid")
  test.ok(s:command("home-survey", {"list"}):find("key%-lento%-house %(House%)"), "the console lists them")
  test.fails(function() s:command("home-survey", {"list"}, {name = "Ada", console = false}) end, "not-permitted")
end)

test("without the store (an older gameplay.toml) surveying still works for this run", function(s)
  s:deny("store")
  s:config({surveyors = {"Ada"}})
  suite_unmeasured(s)  -- exercise the case where the server has no measured rooms yet
  local w = services(s, {c1 = rec("starlet-motel")})
  activate(s, "s1", "c1")
  w.poses.s1 = {x = -5365.4, y = 3481.9, z = 66.84, heading = 215}
  s:expect_errors()
  local line = s:command("home", {"s1", "survey", "starlet-motel-room", "inside"})
  test.ok(line:find("not kept after a restart"), line)
  test.eq(last(s, "online.home_door", "s1").data.inside.x, -5365.4)
end)

test("the start-up log: one line per apartment with its door, its inside and whether it is offered", function(s)
  services(s)
  s:command("home", {"s1"})
  local text = {}
  for _, l in ipairs(s.logs) do text[#text + 1] = l.text end
  text = table.concat(text, "\n")
  test.ok(text:find("homes:\tstarlet%-motel %(Motel%): door %-5361.60, 3484.75, 66.83 %[the game: storyhubs safehouse 0x25DAB739, outside the room's door%]; " ..
                    "inside starlet%-motel%-room %(Motel, lo_int101_mot_1_gfe_bespoke, measured%)[^\n]*; OFFERED"), text)
  test.ok(text:find("rico%-huxley %(Starter%): door 1960.39, 1568.80, 4.60 %[the game's map data: the Y Hotel lobby's south street doors %(not stood on yet%)%]; inside y%-hotel%-suite %(Starter, nb15b_hot_1_f1a_bespoke, measured%)[^\n]*; OFFERED"), text)
  test.ok(text:find("banner%-hotel %(Starter%)[^\n]*; OFFERED"), text)
  test.ok(text:find("vc%-heights %(Apartment%)[^\n]*NOT OFFERED: its inside is unmeasured"), text)
  test.ok(text:find("bam1%-condos %(Condo%)[^\n]*NOT OFFERED: no apartment interior in Bam1's building"), text)
end)

-- ---- ownership (online.property sells; this resource keeps who owns what) ---------------------------------------------
local VC = {x = -482.75, y = 1222.26, z = 3.81}
local function offer_all(s) s:config({try_unmeasured_interiors = true}) end

test("Starlet Motel: an owner gets the surveyed room and walkway, selling returns them to a starter", function(s)
  local w = services(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  local h = find(s:export("catalogue"), "starlet-motel")
  test.eq({h.price, h.enterable, h.offered}, {8500, true, true})
  test.fails(function() s:command("home-move", {"s1", "starlet-motel"}) end, "unavailable")
  test.eq(s:export("grant", "c1", "starlet-motel", h.price), {granted = true})
  s:export("pin", "c1", "starlet-motel")
  test.eq(w.spawns.c1, {x = -5361.60, y = 3484.75, z = 66.83})
  local d = last(s, "online.home_door", "s1").data
  test.eq(d.interior.hash, "0xD2E79F22")
  test.eq({d.inside.x, d.inside.y, d.inside.z}, {-5365.46, 3481.83, 66.83})
  test.eq(s:export("revoke", "c1", "starlet-motel").paid, 8500)
  test.ok(by_name_of(w.data.c1.home.id))
end)

test("a priced apartment is lived in only once owned; the list says Owned and the price", function(s)
  offer_all(s)
  local w = services(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  local err = test.fails(function() s:command("home-move", {"s1", "vc-heights"}) end, "unavailable")
  test.ok(err:find("for sale: buy it first", 1, true), err)
  local d = s:command("home", {"s1"})
  test.eq({find(d.apartments, "vc-heights").price_text, find(d.apartments, "vc-heights").owned}, {"$45,000", false})
  test.eq({find(d.apartments, "rico-huxley").price_text, find(d.apartments, "rico-huxley").owned}, {"Free", true})
  test.eq(s:export("grant", "c1", "vc-heights", 45000), {granted = true})
  test.eq(s:export("grant", "c1", "vc-heights", 45000), {already = true}, "granting twice changes nothing")
  test.eq(w.data.c1.home.owned["vc-heights"].paid, 45000)
  d = s:command("home", {"s1"})
  test.eq({find(d.apartments, "vc-heights").price_text, find(d.apartments, "vc-heights").owned}, {"Owned", true})
  s:command("home-move", {"s1", "vc-heights"})
  test.eq(w.data.c1.home.id, "vc-heights")
  test.eq(w.spawns.c1, VC)
end)

test("a character living in a priced apartment keeps it (a record from before purchases, a price raised later)", function(s)
  offer_all(s)
  local w = services(s, {c1 = rec("vc-heights")})
  activate(s, "s1", "c1")
  test.eq(w.data.c1.home.id, "vc-heights")
  test.eq({w.data.c1.home.owned["vc-heights"].paid, w.data.c1.home.owned["vc-heights"].kept}, {0, true})
  local h = s:export("holdings", "c1")
  test.eq(h.current, "vc-heights")
  test.eq(#h.owned, 1)
  test.eq({h.owned[1].id, h.owned[1].kept}, {"vc-heights", true})
end)

test("moved out of a priced apartment with no way in: it stays the character's own for when it opens", function(s)
  local w = services(s, {c1 = rec("vc-heights")})
  activate(s, "s1", "c1")
  test.ok(w.data.c1.home.id ~= "vc-heights", "moved to an apartment with a way in")
  test.ok(w.data.c1.home.owned["vc-heights"], "the apartment is still owned")
end)

test("a first login never gets a priced apartment while a free one is offered", function(s)
  -- Every apartment a starter, the priced ones included.
  local list = {}
  for _, h in ipairs(test.config.homes) do
    local c = {}
    for k, v in pairs(h) do c[k] = v end
    c.starter = nil
    list[#list + 1] = c
  end
  s:config({homes = list, try_unmeasured_interiors = true})
  local w = services(s)
  for _, p in ipairs({{"s1", "c1"}, {"s2", "c2"}, {"s3", "c3"}}) do
    for _ = 1, 8 do
      w.data[p[2]] = nil
      activate(s, p[1], p[2])
      local id = w.data[p[2]].home.id
      test.ok(id == "rico-huxley" or id == "banner-hotel", id)
    end
  end
end)

test("revoke: selling a home you live in moves you to a free apartment; refused while inside it", function(s)
  offer_all(s)
  local w = services(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  s:export("grant", "c1", "key-lento-house", 135000)
  s:export("pin", "c1", "key-lento-house")
  test.eq(w.data.c1.home.id, "key-lento-house")
  -- Inside: refused.
  local inside = {x = -2350.02, y = -5532.41, z = 7.04}
  w.poses.s1 = {x = -2350.05, y = -5538.45, z = 7.04}
  s:advance(500)
  w.poses.s1 = inside
  s:advance(500)
  test.ok(s:export("holdings", "c1").inside == "key-lento-house", "inside")
  test.fails(function() s:export("revoke", "c1", "key-lento-house") end, "busy")
  -- Out at the door again: sold.
  w.poses.s1 = {x = -2350.05, y = -5538.45, z = 7.04}
  s:advance(500)
  s:clear_messages()
  local r = s:export("revoke", "c1", "key-lento-house")
  test.eq(r.paid, 135000)
  test.ok(r.moved_to == "Y Hotel" or r.moved_to == "Y Hotel East Doors", tostring(r.moved_to))
  test.eq(w.data.c1.home.owned["key-lento-house"], nil)
  test.eq(#s:messages({name = "online.blips", to = "s1"}), 1, "the home blip moved")
  test.fails(function() s:export("revoke", "c1", "key-lento-house") end, "not-owner")
  test.fails(function() s:export("revoke", "c1", "rico-huxley") end, "free")
end)

test("selling a home you do not live in keeps your home", function(s)
  offer_all(s)
  local w = services(s, {c1 = rec("banner-hotel")})
  activate(s, "s1", "c1")
  s:export("grant", "c1", "vc-heights", 40000)
  local r = s:export("revoke", "c1", "vc-heights")
  test.eq({r.paid, r.moved_to}, {40000, nil})
  test.eq(w.data.c1.home.id, "banner-hotel")
end)

test("catalogue exposes both free starter doors and excludes unsafe entrances", function(s)
  services(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  local c = s:export("catalogue")
  for _, id in ipairs({"rico-huxley", "banner-hotel"}) do
    local h = find(c, id)
    test.eq({h.price, h.offered, h.enterable}, {0, true, true}, id)
  end
  test.eq(find(c, "bam1-condos").offered, false)
  for _, h in ipairs(c) do
    if h.price > 0 and not h.enterable then test.eq(h.offered, false, h.id) end
  end
end)

test("catalogue and settings exports", function(s)
  offer_all(s)
  local w = services(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  local c = s:export("catalogue")
  test.eq(#c, #test.config.homes)
  local k = find(c, "key-lento-house")
  test.eq({k.price, k.offered, k.enterable, k.interior, k.garage}, {135000, true, true, "Key Lento House", false})
  test.eq(find(c, "bam1-condos").offered, false, "no street door")
  s:export("settings", "c1", {spawn_at_home = false})
  test.eq(w.spawns.c1, false)
  s:export("settings", "c1", {spawn_inside = true})
  test.eq(s:export("holdings", "c1").spawn_inside, true)
  test.fails(function() s:export("settings", "c1", {}) end, "invalid")
end)

test("route: a GPS route to any apartment's door", function(s)
  local w = services(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  test.eq(s:export("route", "c1", "vc-heights"), "GPS route to VC Heights Apts set.")
  test.eq(last(s, "online.objective", "s1").data.x, VC.x)
end)

test("garage_of: only the owner can receive delivery points, without changing the active home", function(s)
  offer_all(s)
  s:config({surveyors = {"Ada"}})
  local w = services(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  w.poses.s1 = {x = -2342, y = -5541, z = 6.9, heading = 90}
  s:command("home", {"s1", "survey", "key-lento-house", "garage"})
  test.eq(s:export("garage_of", "c1", "key-lento-house"), nil)
  test.eq(s:export("garage_of", "c1", "rico-huxley"), nil, "free starters are not purchased homes")
  s:export("grant", "c1", "key-lento-house", 135000)
  test.eq(s:export("garage_of", "c1", "key-lento-house").garage, w.poses.s1)
  test.eq(s:export("garage_of", "c2", "key-lento-house"), nil)
  test.eq(w.data.c1.home.id, "rico-huxley")
  s:export("revoke", "c1", "key-lento-house")
  test.eq(s:export("garage_of", "c1", "key-lento-house"), nil)
end)

test("garage: surveyed near the door; driving up to it takes the owner inside", function(s)
  offer_all(s)
  s:config({surveyors = {"Ada"}})
  local w = services(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  s:export("grant", "c1", "key-lento-house", 135000)
  s:export("pin", "c1", "key-lento-house")
  test.fails(function() s:export("enter_from_garage", "c1") end, "no garage")
  w.poses.s1 = {x = -2300, y = -5538.45, z = 7.04, heading = 90}
  test.fails(function() s:command("home", {"s1", "survey", "key-lento-house", "garage"}) end, "within 25 m")
  w.poses.s1 = {x = -2342.0, y = -5541.0, z = 6.9, heading = 90}
  local line = s:command("home", {"s1", "survey", "key-lento-house", "garage"})
  test.ok(line:find('garage = {x = -2342.00', 1, true), line)
  test.eq(s:store_get("survey:key-lento-house").garage.x, -2342.0)
  w.poses.s1 = {x = -2330, y = -5541.0, z = 6.9}
  test.fails(function() s:export("enter_from_garage", "c1") end, "too-far")
  w.poses.s1 = {x = -2343.0, y = -5540.0, z = 6.9}
  s:clear_messages()
  test.eq(s:export("enter_from_garage", "c1"), "Key Lento House")
  local door = last(s, "online.home_door", "s1")
  test.eq(door.data.move.to, "inside")
  test.eq(s:export("home_of", "c1").garage.x, -2342.0)
end)

test("room_of (online.furniture): the home a character is inside, its owner and the interior's zone; nil outside", function(s)
  local w = measuring(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  test.eq(s:export("room_of", "c1"), nil, "at the door: not inside")
  walk_in(s, w, "s1")
  local r = s:export("room_of", "c1")
  test.eq({r.home, r.owner, r.own, r.session, r.name}, {"rico-huxley", "c1", true, "s1", "Y Hotel"})
  test.eq({r.inside.x, r.inside.y, r.inside.z}, {INSIDE.x, INSIDE.y, INSIDE.z})
  test.ok(r.radius > 0 and r.below > 0 and r.above > 0, "the zone")
  w.poses.s1 = {x = RICO.x, y = RICO.y, z = RICO.z}  -- out of the door
  s:advance(500)
  test.eq(s:export("room_of", "c1"), nil, "left")
  test.fails(function() s:export("room_of", "") end, "invalid")
end)

-- ---- 0.2.43 audit: an apartment's inside belongs to the building whose door you use (2026-12-18) ----------------
-- Homes whose door and interior may differ in area prefix or lie further apart than max_door_m, each with the reason
-- (none today).
local BUILDING_ALLOW = {}
local function prefix(name) return (tostring(name):match("^([^_]+)_")) end
test("every apartment's door and interior are one building: same building, same area prefix, within max_door_m", function()
  local cfg = test.config
  local max = cfg.max_door_m
  test.ok(type(max) == "number" and max > 0 and max <= 60, "max_door_m is set and sane: " .. tostring(max))
  local cat = {}
  for _, i in ipairs(cfg.interiors) do cat[i.id] = i end
  local checked = 0
  for _, h in ipairs(cfg.homes) do
    local i = type(h.interior) == "string" and cat[h.interior] or nil
    test.ok(h.interior == nil or i, h.id .. ": names an interior the catalogue has")
    if i and not BUILDING_ALLOW[h.id] then
      checked = checked + 1
      local d = math.sqrt((h.entrance.x - i.inside.x)^2 + (h.entrance.y - i.inside.y)^2)
      test.ok(d <= max, string.format("%s: its door is %.0f m from its interior %s (max %d)", h.id, d, i.id, max))
      test.ok(type(h.building) == "string" and h.building ~= "", h.id .. ": names the building of its door")
      test.eq(i.building, h.building, h.id .. ": its interior " .. i.id .. " is in its door's building")
      test.eq(prefix(i.name), prefix(h.building), h.id .. ": the interior " .. i.name .. " has the door's area prefix")
    end
    if h.interior == nil then
      test.ok(h.offered == false or h.exterior_spawn == false, h.id .. ": a home with no interior is not offered")
    end
  end
  test.ok(checked >= 6, "the offered and candidate apartments were checked: " .. checked)
  for id, why in pairs(BUILDING_ALLOW) do test.ok(type(why) == "string" and #why > 20, id .. ": an allowlist entry gives its reason") end
end)

-- A config where an apartment's door is in another building than its measured interior: never entered, never offered.
local function far_home(extra)
  local h = {id = "far-door", name = "Far Door", area = "Downtown, Vice City", tier = "Starter", price = 0,
             building = "dn33_rfa_1", entrance = {x = -569.5, y = -613.9, z = 2.4, heading = 6}, interior = "y-hotel-suite"}
  for k, v in pairs(extra or {}) do h[k] = v end
  return h
end
test("a door of another building than its interior (far, or another building): no door, not offered, its residents moved", function(s)
  local list = {}
  for _, h in ipairs(test.config.homes) do list[#list + 1] = h end
  list[#list + 1] = far_home()
  list[#list + 1] = far_home({id = "near-other", name = "Near Other", building = "nb15b_apt_1",
                              entrance = {x = 2010.0, y = 1625.0, z = 4.8, heading = 0}})
  s:config({homes = list})
  s:expect_errors()  -- the MISMATCH warnings
  local w = services(s, {c1 = rec("far-door"), c2 = rec("near-other")})
  activate(s, "s1", "c1")
  activate(s, "s2", "c2")
  test.ok(w.data.c1.home.id == "rico-huxley" or w.data.c1.home.id == "banner-hotel", "moved to a Y Hotel door: " .. w.data.c1.home.id)
  test.eq(w.data.c1.home.moved_from, "far-door")
  test.eq(w.data.c2.home.moved_from, "near-other")
  local r = s:command("home", {"s1"})
  test.eq({find(r.apartments, "far-door").available, find(r.apartments, "far-door").interior}, {false, false})
  test.eq({find(r.apartments, "near-other").available, find(r.apartments, "near-other").interior}, {false, false})
  local text = {}
  for _, l in ipairs(s.logs) do text[#text + 1] = l.text end
  text = table.concat(text, "\n")
  test.ok(text:find("far%-door %(Starter%)[^\n]*NOT OFFERED: MISMATCH: its door is building dn33_rfa_1, its interior y%-hotel%-suite is in nb15b_hot_1"), text)
  test.ok(text:find("MISMATCH, nobody is taken in through\tnear%-other's door"), text)
  test.ok(s:try_command("home-move", {"s1", "far-door"}) == false, "cannot be chosen")
end)

test("a far door with no building named: the distance alone refuses it", function(s)
  local list = {}
  for _, h in ipairs(test.config.homes) do list[#list + 1] = h end
  list[#list + 1] = far_home({building = ""})
  s:config({homes = list})
  s:expect_errors()
  services(s)
  local r = s:command("home", {"s1"})
  test.eq(find(r.apartments, "far-door").interior, false)
  local text = {}
  for _, l in ipairs(s.logs) do text[#text + 1] = l.text end
  test.ok(table.concat(text, "\n"):find("far%-door[^\n]*MISMATCH: its door is %d+ m from its interior y%-hotel%-suite %(max_door_m 60%)"))
end)

test("surveys cannot move a door away from its interior's building, nor an inside away from its doors", function(s)
  s:config({surveyors = {"Ada"}})
  local w = services(s, {c1 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  w.poses.s1 = {x = -569.5, y = -613.9, z = 2.4, heading = 6}  -- the old Rico Huxley doorstep
  local err = test.fails(function() s:command("home", {"s1", "survey", "rico-huxley", "entrance"}) end, "invalid")
  test.ok(err:find("not this apartment's building", 1, true), err)
  test.eq(s:store_get("survey:rico-huxley"), nil, "nothing kept")
  err = test.fails(function() s:command("home", {"s1", "survey", "y-hotel-suite", "inside"}) end, "invalid")
  test.ok(err:find("street door", 1, true), err)
  w.poses.s1 = {x = RICO.x + 1, y = RICO.y - 0.5, z = RICO.z, heading = 180}
  test.ok(s:command("home", {"s1", "survey", "rico-huxley", "entrance"}):find("entrance = {x = 1961.39", 1, true), "near its own door: kept")
end)

test("a doorstep kept in the store from before the audit is not used when it is another building's", function(s)
  s:store_set("survey:rico-huxley", {entrance = {x = -569.5, y = -613.9, z = 2.4, heading = 6}, by = "acc-s9"})
  local w = services(s, {c1 = rec("rico-huxley")})
  s:expect_errors()
  activate(s, "s1", "c1")
  test.eq(w.spawns.c1, RICO, "the Y Hotel's own door, not the stored Rico Huxley doorstep")
  test.eq(last(s, "online.home_door", "s1").data.entrance.x, RICO.x)
  local text = {}
  for _, l in ipairs(s.logs) do text[#text + 1] = l.text end
  test.ok(table.concat(text, "\n"):find("rico%-huxley\ta surveyed doorstep is not used"), table.concat(text, "\n"))
end)

-- 0.2.43 real-PC audit: a door surveyed (or stored before 0.2.43) at 270 degrees must reach the game in (-180, 180]: the
-- game refused a 270 spawn offer and the join stayed at "world".
test("headings: a stored 270 degree doorstep spawns the character facing -90; every heading sent is in (-180, 180]", function(s)
  s:store_set("survey:starlet-motel", {entrance = {x = -5361.6, y = 3484.75, z = 66.83, heading = 270}, by = "acc-s9"})
  local w = measuring(s, {c1 = rec("starlet-motel")})
  activate(s, "s1", "c1")
  test.eq({w.spawns.c1 and w.spawns.c1.x, w.headings.c1}, {-5361.6, -90}, "the home spawn's heading")
  local d = last(s, "online.home_door", "s1").data
  test.eq(d.entrance.heading, -90, "the door's heading")
  for _, m in ipairs(s:messages({})) do
    for _, part in ipairs({m.data and m.data.entrance, m.data and m.data.inside}) do
      if type(part) == "table" and part.heading then test.ok(part.heading > -180 and part.heading <= 180, m.name .. " " .. part.heading) end
    end
  end
end)


-- ---- 1.7: a home sold to another player (online.property's market) ------------------------------------------------------
local PRICED = "starlet-motel"
local function owned(id, extra) return rec("rico-huxley", {owned = {[id] = {paid = 8500, at = 1}}, [1] = extra}) end
local function copies(w, id)
  local n = 0
  for _, d in pairs(w.data) do if d.home and d.home.owned and d.home.owned[id] then n = n + 1 end end
  return n
end

test("transfer: the buyer owns it, the seller does not, once; both may be offline", function(s)
  local w = services(s, {c1 = owned(PRICED), c2 = rec("banner-hotel")})
  test.eq(s:export("transfer", "c1", "c2", PRICED, 7000), {done = false}, "without a sale id: only checked")
  test.eq(w.data.c1.home.owned[PRICED].paid, 8500, "nothing changed")
  test.eq(s:export("transfer", "c1", "c2", PRICED, 7000, "d1").done, true)
  test.eq({w.data.c1.home.owned[PRICED], w.data.c2.home.owned[PRICED].paid}, {nil, 7000})
  test.eq(s:export("transfer", "c1", "c2", PRICED, 7000, "d1"), {done = true, already = true}, "again: nothing more")
  -- The buyer sells it on: repeating the first sale must not bring it back.
  s:export("transfer", "c2", "c3", PRICED, 6000, "d2")
  s:export("transfer", "c1", "c2", PRICED, 7000, "d1")
  test.eq({copies(w, PRICED), w.data.c3.home.owned[PRICED].paid}, {1, 6000})
end)

test("transfer: a stop after the seller's change is finished with the same sale id, never lost, never doubled", function(s)
  local w = services(s, {c1 = owned(PRICED), c2 = rec("banner-hotel")})
  local set, stop = nil, true
  s:stub("characters.data.set", function(q)
    if stop and q.character_id == "c2" then error("crash", 0) end
    w.data[q.character_id][q.key] = q.value
    return true
  end, "characters.data")
  test.fails(function() s:export("transfer", "c1", "c2", PRICED, 7000, "d1") end, "crash")
  test.eq(copies(w, PRICED), 0, "between the two")
  stop = false
  test.eq(s:export("transfer", "c1", "c2", PRICED, 7000, "d1").done, true)
  test.eq({copies(w, PRICED), w.data.c2.home.owned[PRICED].paid}, {1, 7000})
end)

test("transfer: a seller whose record cannot be written keeps the home, said as a refusal", function(s)
  local w = services(s, {c1 = owned(PRICED), c2 = rec("banner-hotel")})
  s:stub("characters.data.set", function() error("retired: this character is retired", 0) end, "characters.data")
  test.fails(function() s:export("transfer", "c1", "c2", PRICED, 7000, "d1") end, "unavailable: ")
  test.eq({copies(w, PRICED), w.data.c1.home.owned[PRICED] ~= nil}, {1, true})
end)

test("transfer refusals: not the seller's, the buyer has one, somebody inside, a free home, yourself", function(s)
  local w = services(s, {c1 = rec(PRICED, {owned = {[PRICED] = {paid = 8500, at = 1}}}), c2 = rec("banner-hotel"), c3 = owned(PRICED)})
  test.fails(function() s:export("transfer", "c2", "c1", PRICED, 1, "d") end, "not-owner")
  test.fails(function() s:export("transfer", "c1", "c3", PRICED, 1, "d") end, "already")
  test.fails(function() s:export("transfer", "c1", "c1", PRICED, 1, "d") end, "invalid")
  test.fails(function() s:export("transfer", "c1", "c2", "rico-huxley", 1, "d") end, "invalid")
  activate(s, "s1", "c1")
  w.poses.s1 = {x = -5361.60, y = 3484.75, z = 66.83}
  s:advance(500)
  w.poses.s1 = {x = -5365.06, y = 3481.83, z = 66.81}
  s:advance(500)
  test.eq(w.instances.c1, "home:c1")
  test.fails(function() s:export("transfer", "c1", "c2", PRICED, 1, "d") end, "busy")
  test.eq(copies(w, PRICED), 2)
end)

test("transfer: selling the home you live in moves you to a free one, spawn included", function(s)
  local w = services(s, {c1 = rec(PRICED, {owned = {[PRICED] = {paid = 8500, at = 1}}}), c2 = rec("banner-hotel")})
  activate(s, "s1", "c1")
  local r = s:export("transfer", "c1", "c2", PRICED, 7000, "d1")
  test.ok(r.moved_to:find("^Y Hotel"), r.moved_to)
  local free = w.data.c1.home.id
  test.ok(free == "rico-huxley" or free == "banner-hotel", free)
  test.eq(w.spawns.c1, free == "rico-huxley" and RICO or EAST, "starts there")
end)

test("viewing: a home for sale opens near its door with the owner offline, for viewing_s; then the visitor is shown out", function(s)
  s:config({viewing_s = 60})
  local w = services(s, {c1 = owned(PRICED), c2 = rec("banner-hotel")})
  activate(s, "s2", "c2")
  w.poses.s2 = EAST
  test.ok(s:export("viewing", "c2", "c1", PRICED):find("door of Starlet"))
  s:advance(500)
  test.eq(last(s, "online.home_door", "s2").data.label, "Y Hotel East Doors", "far away: their own door still works")
  w.poses.s2 = {x = -5361.60, y = 3484.75, z = 66.83}
  s:advance(500)
  test.eq(last(s, "online.home_door", "s2").data.label, "Starlet Motel")
  w.poses.s2 = {x = -5365.06, y = 3481.83, z = 66.81}
  s:advance(500)
  test.eq(w.instances.c2, "home:c1", "inside the seller's home (with the seller's furniture)")
  test.eq(s:export("transfer", "c1", "c3", PRICED, 1), {done = false}, "a visitor does not hold up the sale")
  s:advance(61000)
  test.eq(last(s, "online.home_door", "s2").data.move.to, "outside", "the viewing is over")
  w.poses.s2 = {x = -5361.60, y = 3484.75, z = 66.83}
  s:advance(500)
  test.eq(w.instances.c2, nil)
  s:advance(500)
  test.eq(last(s, "online.home_door", "s2").data.label, "Y Hotel East Doors", "their own door again")
end)

test("distance: only between players in the same world", function(s)
  local w = services(s, {c1 = rec("rico-huxley"), c2 = rec("banner-hotel")})
  activate(s, "s1", "c1")
  activate(s, "s2", "c2")
  test.eq(s:export("distance", "c1", "c2"), nil, "no positions yet")
  w.poses.s1, w.poses.s2 = {x = 0, y = 0, z = 0}, {x = 3, y = 4, z = 0}
  test.eq(s:export("distance", "c1", "c2"), 5.0)
  w.instances.c2 = "race-1"
  test.eq(s:export("distance", "c1", "c2"), nil)
end)

test("players_near: the others in the same world, nearest first, with their entity", function(s)
  local w = services(s, {c1 = rec("rico-huxley"), c2 = rec("banner-hotel"), c3 = rec("banner-hotel")})
  for n = 1, 3 do activate(s, "s" .. n, "c" .. n) end
  w.poses.s1, w.poses.s2, w.poses.s3 = {x = 0, y = 0, z = 0}, {x = 6, y = 0, z = 0, entity = 12}, {x = 2, y = 0, z = 0, entity = 13}
  local near = s:export("players_near", "c1", 8)
  test.eq({#near, near[1].session, near[1].entity, near[2].character_id}, {2, "s3", 13, "c2"})
  test.eq(#s:export("players_near", "c1", 4), 1)
  w.instances.c3 = "race-1"
  test.eq(#s:export("players_near", "c1", 4), 0)
end)

local DOOR, ROOM = {x = -5361.60, y = 3484.75, z = 66.83}, {x = -5365.06, y = 3481.83, z = 66.81}  -- the Starlet Motel's
local function label(s, who) return last(s, "online.home_door", who).data.label end
local function owner_goes_in(s, w)
  activate(s, "s1", "c1")
  w.poses.s1 = DOOR
  s:advance(500)
  w.poses.s1 = ROOM
  s:advance(500)
  test.eq(w.instances.c1, "home:c1")
end
local function lives(id) return rec(id, {owned = {[id] = {paid = 8500, at = 1}}}) end

test("viewing: the door stays shut while the owner is in, also when they came in after LOOK INSIDE", function(s)
  local w = services(s, {c1 = lives(PRICED), c2 = rec("banner-hotel")})
  activate(s, "s2", "c2")
  w.poses.s2 = EAST
  s:export("viewing", "c2", "c1", PRICED)
  owner_goes_in(s, w)
  w.poses.s2 = DOOR
  s:advance(500)
  test.eq(label(s, "s2"), "Y Hotel East Doors", "not the owner's door")
  test.ok(last(s, "online.notify", "s2").data.text:find("owner is at home"))
  w.poses.s1 = DOOR  -- the owner leaves
  s:advance(1000)
  test.eq(label(s, "s2"), "Starlet Motel")
end)

test("viewing: a visitor who was already going in is turned round, never placed with the owner", function(s)
  local w = services(s, {c1 = lives(PRICED), c2 = rec("banner-hotel")})
  activate(s, "s2", "c2")
  w.poses.s2 = DOOR
  s:export("viewing", "c2", "c1", PRICED)
  s:advance(500)
  owner_goes_in(s, w)
  w.poses.s2 = ROOM
  s:advance(1500)
  test.eq(w.instances.c2, nil)
  local d = last(s, "online.home_door", "s2").data
  test.eq({d.label, d.move and d.move.to}, {"Starlet Motel", "outside"}, "back to the door they came from")
  w.poses.s2 = DOOR
  s:advance(1000)
  test.eq(label(s, "s2"), "Y Hotel East Doors")
end)

test("viewing: the owner coming home ends it", function(s)
  local w = services(s, {c1 = lives(PRICED), c2 = rec("banner-hotel")})
  activate(s, "s2", "c2")
  w.poses.s2 = DOOR
  s:export("viewing", "c2", "c1", PRICED)
  s:advance(500)
  w.poses.s2 = ROOM
  s:advance(500)
  test.eq(w.instances.c2, "home:c1")
  owner_goes_in(s, w)
  s:advance(500)
  test.eq(last(s, "online.home_door", "s2").data.move.to, "outside")
end)

test("viewing: the same home again only after a while; the home can be sold with a visitor inside, who is shown out", function(s)
  s:config({viewing_wait_s = 600})
  local w = services(s, {c1 = owned(PRICED), c2 = rec("banner-hotel"), c3 = rec("rico-huxley")})
  activate(s, "s2", "c2")
  w.poses.s2 = DOOR
  s:export("viewing", "c2", "c1", PRICED)
  s:advance(500)
  w.poses.s2 = ROOM
  s:advance(500)
  w.poses.s2 = DOOR
  s:advance(500)
  test.fails(function() s:export("viewing", "c2", "c1", PRICED) end, "too-fast")
  s:advance(600000)
  s:export("viewing", "c2", "c1", PRICED)
  s:advance(500)
  w.poses.s2 = ROOM
  s:advance(500)
  test.eq(s:export("transfer", "c1", "c3", PRICED, 7000, "d1").done, true)
  test.eq(copies(w, PRICED), 1)
  test.ok(w.data.c3.home.owned[PRICED].from_player, "when it was bought from a player is kept with it")
  test.eq(s:export("holdings", "c3").owned[1].from_player, w.data.c3.home.owned[PRICED].from_player)
  s:advance(500)
  test.eq(last(s, "online.home_door", "s2").data.move.to, "outside")
end)

test("doorsteps: who stands at which door, whether the game shows its own way in, and whether somebody is home", function(s)
  local w = services(s, {c1 = lives("starlet-motel"), c2 = rec("rico-huxley")})
  activate(s, "s1", "c1")
  activate(s, "s2", "c2")
  test.eq(#s:export("doorsteps", 3), 0)
  w.poses.s1, w.poses.s2 = DOOR, DOOR
  s:advance(500)
  local at = {}
  for _, q in ipairs(s:export("doorsteps", 3)) do at[q.session] = q end
  test.eq({at.s1.home, at.s1.own_prompt, at.s1.somebody}, {"starlet-motel", true, false})
  test.eq({at.s2.home, at.s2.own_prompt}, {"starlet-motel", false})
  test.eq(#s:export("doorsteps", 3, "c2"), 1, "one character only")
  w.poses.s2 = {x = DOOR.x, y = DOOR.y, z = DOOR.z + 9}
  test.eq(#s:export("doorsteps", 3, "c2"), 0, "another floor is another door")
  w.poses.s2 = DOOR
  -- The owner goes in: the bell can be rung, and the one who rang is let in.
  w.poses.s1 = ROOM
  s:advance(500)
  local q = s:export("doorsteps", 3)[1]
  test.eq({q.session, q.somebody}, {"s2", true})
  test.ok(s:export("ring", "c2"):find("You rang the doorbell"))
  test.eq(#s:export("waiting", "c2"), 0)
  test.eq(s:export("waiting", "c1")[1].session, "s2")
  test.ok(s:export("let_in", "c1", "s2"):find("in."))
  s:advance(500)
  test.eq(#s:export("doorsteps", 3, "c2"), 0, "on the way in: nothing to press")
end)
