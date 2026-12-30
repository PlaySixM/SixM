-- Tests of online.social: sixm-server --test-resource server/examples/online.social

-- Where everyone stands (server metres) and who sees whom: s1 and s2 are near each other, s3 is far away but in scope.
local function world(s)
  local w = {poses = {
    s1 = {entity = "101", x = 0, y = 0, z = 0, speed_mps = 0},
    s2 = {entity = "102", x = 10, y = 0, z = 0, speed_mps = 0},
    s3 = {entity = "103", x = 500, y = 0, z = 0, speed_mps = 0},
  }}
  s:stub("world.player_pose", function(q) return w.poses[q.session] end, "world.read")
  s:stub("world.visible_players", function(q)
    if not w.poses[q.session] then return nil end
    local rows = {}
    for session, p in pairs(w.poses) do
      if session ~= q.session then
        rows[#rows + 1] = {session = session, player = session, entity = p.entity, visibility_generation = "1", x = p.x, y = p.y, z = p.z, heading = 0, speed_mps = p.speed_mps}
      end
    end
    table.sort(rows, function(a, b) return a.session < b.session end)
    return rows
  end, "world.read")
  for _, s_ in ipairs({"s1", "s2", "s3", "s4"}) do s:player({session = s_, name = s_, character_id = "c" .. s_}) end
  -- Server vehicles: the seat a character holds (w.seats[character] = {vehicle_id, seat}).
  w.seats = {}
  s:stub("session.character", function(q) return "c" .. tostring(q.session) end, "sessions.read")
  s:stub("vehicles.seat_of", function(q) return w.seats[q.character_id] end, "vehicles.read")
  -- Instances: everyone in the public world unless the test moves them (w.instances[character] = name).
  w.instances = {}
  s:stub("instances.of", function(q) return {instance = w.instances[q.character_id] or "world"} end, "instances.read")
  return w
end
local function sent(s, name, to) return s:messages({name = name, to = to}) end
local function last(s, name, to)
  local list = sent(s, name, to)
  return list[#list]
end

test("the emote table: every emote of config.toml loads, with its scenario hashes", function(s)
  world(s)
  local r = s:command("emotes", {"s1"})
  local ids = {}
  for _, e in ipairs(r.emotes) do ids[#ids + 1] = e.id end
  test.eq(ids, {"dance", "dance_techno", "dance_rock", "dance_latin", "smoke", "drink", "cheer", "arms_crossed",
                "phone", "selfie", "photo", "tablet", "notebook", "clipboard", "map", "read", "eat", "wait", "guard", "binoculars", "exhausted",
                "inspect", "sit", "yoga", "sleep", "lean", "fish", "mop", "sweep", "leaf_blower", "rake", "weld", "hammer", "drill"})
  test.eq({r.nametags, r.nametag_distance, r.playing}, {true, 50, nil})
end)

test("name tags: the server's setting goes to each player's game when its character enters", function(s)
  world(s)
  s:emit("session.character_activated", {session = "s2", character_id = "cs2"})
  test.eq(last(s, "online.nametags", "s2").data, {enabled = true, distance = 50})
  test.eq(s:command("nametags", {"s1"}), {enabled = true, distance = 50})
  test.eq(#sent(s, "online.nametags", "s1"), 1, "asking sends it again")
end)

test("name tags can be turned off for the server", function(s)
  world(s)
  s:config({nametags = false, nametag_distance = 500})
  s:emit("session.character_activated", {session = "s1", character_id = "cs1"})
  test.eq(last(s, "online.nametags", "s1").data, {enabled = false, distance = 100}, "off, the distance clamped to 100 m")
end)

test("an emote plays on the player for themselves and for everyone near them, not for players far away", function(s)
  world(s)
  local r = s:command("emote", {"s1", "dance"})
  test.eq({r.emote, r.nearby, r.serial}, {"dance", 1, 1})
  local mine = last(s, "online.emote", "s1").data
  test.eq({mine.entity, mine.self, mine.serial, mine.emote, mine.scenario, mine.duration_ms},
          {"101", true, 1, "dance", "2D4B22B4", 0})
  local theirs = last(s, "online.emote", "s2").data
  test.eq({theirs.entity, theirs.self, theirs.scenario}, {"101", false, "2D4B22B4"})
  test.eq(#sent(s, "online.emote", "s3"), 0, "s3 is 500 m away")
  test.eq(#sent(s, "online.emote", "s4"), 0, "s4 is not in the world")
end)

test("smoke carries its puff and drink its drunk effect, the drunk effect only to the player who drinks", function(s)
  world(s)
  s:command("emote", {"s1", "smoke"})
  local puff = last(s, "online.emote", "s2").data.puff
  test.eq({puff.asset, puff.fx, puff.every_ms, puff.offset[3]}, {"core", "ent_amb_smoke_factory_generic", 6000, 0.68})
  test.ok(last(s, "online.emote", "s1").data.enter, "the scenario's intro plays")
  s:advance(2000)
  s:command("emote", {"s1", "drink"})
  local mine, theirs = last(s, "online.emote", "s1").data, last(s, "online.emote", "s2").data
  test.eq({mine.emote, mine.scenario, mine.drunk.level, mine.drunk.ms, mine.drunk.shake}, {"drink", "68AA60CB", 0.5, 90000, "DRUNK_SHAKE"})
  test.eq(theirs.drunk, nil, "a viewer does not get drunk")
  test.eq(last(s, "online.emote.stop", "s2").data, {entity = "101", self = false, serial = 1}, "the cigarette ended for the viewer")
end)

test("the scenario variants take turns so everyone sees the same one", function(s)
  world(s)
  local seen = {}
  for i = 1, 4 do
    s:command("emote", {"s1", "dance"})
    seen[i] = last(s, "online.emote", "s2").data.scenario
    s:advance(5000)
  end
  test.eq(seen, {"2D4B22B4", "A9227024", "24B4D1A8", "2D4B22B4"})
end)

test("requests are rate limited: a cooldown, then a burst limit", function(s)
  world(s)
  s:command("emote", {"s1", "dance"})
  local ok, err = s:try_command("emote", {"s1", "dance"})
  test.ok(not ok and tostring(err):find("too%-fast"), "cooldown: " .. tostring(err))
  for _ = 1, 5 do s:advance(1600); s:command("emote", {"s1", "cheer"}) end
  s:advance(1600)
  ok, err = s:try_command("emote", {"s1", "cheer"})
  test.ok(not ok and tostring(err):find("too many"), "burst of 6 in 30 s: " .. tostring(err))
  s:advance(30000)
  test.ok(s:command("emote", {"s1", "cheer"}).serial, "allowed again after the window")
end)

test("a stop never waits for the cooldown and reaches everyone who saw the emote", function(s)
  world(s)
  s:command("emote", {"s1", "dance"})
  test.eq(s:command("emote-stop", {"s1"}), {stopped = true})
  test.eq(last(s, "online.emote.stop", "s1").data, {entity = "101", self = true, serial = 1})
  test.eq(last(s, "online.emote.stop", "s2").data, {entity = "101", self = false, serial = 1})
  test.eq(s:command("emote-stop", {"s1"}), {stopped = false}, "nothing to stop")
end)

test("refusals: an unknown emote, a moving player, a player not in the world", function(s)
  local w = world(s)
  local ok, err = s:try_command("emote", {"s1", "moonwalk"})
  test.ok(not ok and tostring(err):find("unknown"), tostring(err))
  w.poses.s1.speed_mps = 4
  ok, err = s:try_command("emote", {"s1", "dance"})
  test.ok(not ok and tostring(err):find("stand still"), tostring(err))
  ok, err = s:try_command("emote", {"s4", "dance"})
  test.ok(not ok and tostring(err):find("not%-ready"), tostring(err))
  test.eq(#sent(s, "online.emote"), 0, "nothing was played")
end)

test("walking off ends the emote for everyone", function(s)
  local w = world(s)
  s:command("emote", {"s1", "smoke"})
  w.poses.s1.x = 1.0
  s:advance(1000)
  test.eq(#sent(s, "online.emote.stop"), 0, "a step is not walking off")
  w.poses.s1.x = 2.0
  s:advance(1000)
  test.eq(#sent(s, "online.emote.stop", "s1"), 1)
  test.eq(#sent(s, "online.emote.stop", "s2"), 1)
  test.eq(s:export("emote_of", "s1"), nil)
end)

test("a timed emote ends by itself; an endless one ends after max_duration_s", function(s)
  world(s)
  s:command("emote", {"s1", "cheer"})
  test.eq(last(s, "online.emote", "s1").data.duration_ms, 10000)
  s:advance(9000)
  test.eq(#sent(s, "online.emote.stop"), 0)
  s:advance(2000)
  test.eq(#sent(s, "online.emote.stop", "s2"), 1, "cheer ran its 10 s")
  s:advance(2000)
  s:command("emote", {"s1", "dance"})
  s:advance(599000)
  test.eq(#sent(s, "online.emote.stop", "s1"), 1, "not yet")
  s:advance(2000)
  test.eq(#sent(s, "online.emote.stop", "s1"), 2, "ten minutes at most")
end)

test("a player who comes near later sees the emote; one who goes away is told it ended", function(s)
  local w = world(s)
  s:command("emote", {"s1", "dance"})
  w.poses.s4 = {entity = "104", x = 5, y = 5, z = 0, speed_mps = 0}
  s:advance(1000)
  test.eq(last(s, "online.emote", "s4").data.serial, 1, "s4 came near: it plays for them too")
  w.poses.s2.x = 200
  s:advance(1000)
  test.eq(last(s, "online.emote.stop", "s2").data.serial, 1, "s2 went away")
  test.eq(#sent(s, "online.emote.stop", "s1"), 0, "still playing for s1 and s4")
  test.eq(#sent(s, "online.emote", "s4"), 1, "s4 got it once")
end)

test("leaving ends the emote, and a viewer who leaves is not sent anything more", function(s)
  world(s)
  s:command("emote", {"s1", "dance"})
  s:emit("session.suspended", {session = "s2"})
  s:emit("session.closed", {session = "s1"})
  test.eq(#sent(s, "online.emote.stop", "s2"), 0, "s2 had left first")
  test.eq(s:export("emote_of", "s1"), nil)
end)

test("the SixM Menu's methods: play, list and stop with the caller's own session", function(s)
  world(s)
  local r = s:ui("online.social.emote", {emote = "drink"}, "s2")
  test.ok(r.ok and r.result.emote == "drink", "played")
  test.eq(last(s, "online.emote", "s2").data.self, true)
  test.eq(last(s, "online.emote", "s1").data.entity, "102", "s1 sees s2 drink")
  test.eq(s:ui("online.social.list", {}, "s2").result.playing, "drink")
  r = s:ui("online.social.emote", {emote = "nope"}, "s2")
  test.eq({r.ok, r.code}, {false, "unknown"})
  test.ok(s:ui("online.social.stop", {}, "s2").result.stopped)
end)

test("an invalid emote in config.toml is left out with a warning, the rest load", function(s)
  world(s)
  s:config({emotes = {
    {id = "ok", scenarios = {"53c5566f"}},
    {id = "Bad Id", scenarios = {"53C5566F"}},
    {id = "nohash", scenarios = {"xyz"}},
    {id = "badpuff", scenarios = {"53C5566F"}, puff = {asset = "core"}},
  }})
  local r = s:command("emotes", {"s1"})
  test.eq(#r.emotes, 1)
  s:command("emote", {"s1", "ok"})
  test.eq(last(s, "online.emote", "s1").data.scenario, "53C5566F", "hashes are sent upper case")
end)

-- ---- audit 0.2.40 -------------------------------------------------------------------------------------------------
test("S10: no emote from a vehicle seat, and an emote ends for everyone when its player gets into a vehicle", function(s)
  local w = world(s)
  w.seats.cs1 = {vehicle_id = "car1", seat = 0}
  local ok, err = s:try_command("emote", {"s1", "dance"})
  test.ok(not ok and tostring(err):find("vehicle"), "a parked car is still a vehicle: " .. tostring(err))
  test.eq(#sent(s, "online.emote"), 0, "nobody was sent anything")
  w.seats.cs1 = nil
  s:advance(2000)
  s:command("emote", {"s1", "dance"})
  w.seats.cs1 = {vehicle_id = "car1", seat = 1}
  s:advance(1000)
  test.eq(#sent(s, "online.emote.stop", "s2"), 1, "the viewer is told it ended")
  test.eq(s:export("emote_of", "s1"), nil)
end)

test("S11: every play says what is left of the server's maximum (max_ms), for viewers who come later too", function(s)
  local w = world(s)
  s:command("emote", {"s1", "dance"})
  test.eq(last(s, "online.emote", "s2").data.max_ms, 600000, "ten minutes")
  s:advance(60000)
  w.poses.s4 = {entity = "104", x = 5, y = 5, z = 0, speed_mps = 0}
  s:advance(1000)
  local late = last(s, "online.emote", "s4").data.max_ms
  test.ok(late <= 540000 and late >= 538000, "a later viewer gets what is left: " .. tostring(late))
  s:advance(2000)
  s:command("emote", {"s2", "cheer"})
  test.eq(last(s, "online.emote", "s1").data.max_ms, 10000, "a timed emote: its own end")
end)

test("S12: the emoter's game cancelled it (a key press): a stop with that play's serial ends it for everyone", function(s)
  world(s)
  local r = s:ui("online.social.emote", {emote = "dance"}, "s1")
  local serial = r.result.serial
  test.eq(s:ui("online.social.stop", {serial = serial + 1}, "s1").result.stopped, false, "another play's serial stops nothing")
  test.eq(#sent(s, "online.emote.stop", "s2"), 0)
  test.eq(s:ui("online.social.stop", {serial = serial}, "s1").result.stopped, true, "that play's serial stops it")
  test.eq(last(s, "online.emote.stop", "s2").data.serial, serial, "for everyone near")
  test.eq(s:export("emote_of", "s1"), nil, "and players coming later are not sent it again")
end)

test("S12: a cancel always gets through, even past the burst limit", function(s)
  world(s)
  for _ = 1, 2 do
    s:command("emote", {"s1", "dance"})
    s:command("emote-stop", {"s1"})
    s:advance(1600)
  end
  s:command("emote", {"s1", "dance"})
  s:advance(1600)
  local r = s:ui("online.social.emote", {emote = "smoke"}, "s1")
  test.ok(r.ok, "the 6th request in 30 s")
  local stopped = s:ui("online.social.stop", {}, "s1")
  test.eq({stopped.ok, stopped.code}, {false, "too_fast"}, "a plain stop past the burst is limited, as before")
  test.eq(s:ui("online.social.stop", {serial = r.result.serial}, "s1").result.stopped, true, "the game's cancel is not")
end)

-- Player blips: the online.blips layer "players" each player's game shows on its map.
local function players_on_map(s, viewer)
  local m = last(s, "online.blips", viewer)
  if not m then return nil end
  test.eq(m.data.layer, "players")
  local out = {}
  for _, b in ipairs(m.data.blips) do
    test.eq(b.kind, "player")
    out[#out + 1] = string.format("%s@%d,%d", b.id, b.x, b.y)
  end
  return table.concat(out, " ")
end
local function enter(s, ...)
  for _, session in ipairs({...}) do s:emit("session.character_activated", {session = session, character_id = "c" .. session}) end
end

test("player blips: every other player of the session is on each map, wherever they are", function(s)
  world(s)
  enter(s, "s1", "s2", "s3")
  test.eq(players_on_map(s, "s1"), "ps2@10,0 ps3@500,0", "s3 is 500 m away and still on the map")
  test.eq(last(s, "online.blips", "s1").data.blips[1].entity, "102", "bind near player to the exact replica")
  test.eq(players_on_map(s, "s3"), "ps1@0,0 ps2@10,0", "never yourself")
end)

test("player blips follow their players and are only resent when someone moved", function(s)
  local w = world(s)
  enter(s, "s1", "s2")
  local before = #sent(s, "online.blips", "s1")
  s:advance(3000)
  test.eq(#sent(s, "online.blips", "s1"), before, "nobody moved: nothing resent")
  w.poses.s2 = {entity = "102", x = 10.6, y = 0, z = 0, speed_mps = 0}
  s:advance(1000)
  test.eq(#sent(s, "online.blips", "s1"), before, "under player_blip_step_m: not resent")
  w.poses.s2 = {entity = "102", x = 40, y = 25, z = 0, speed_mps = 5}
  s:advance(1000)
  test.eq(players_on_map(s, "s1"), "ps2@40,25", "moved: the blip moves")
  w.poses.s2.entity = "18446744073709551615"
  s:advance(1000)
  local after = last(s, "online.blips", "s1").data.blips[1]
  test.eq({after.id, after.entity}, {"ps2", "18446744073709551615"},
          "respawn at the same location changes the binding and keeps a stable marker")
end)

test("player blips: a player who leaves or disconnects goes from every map at once", function(s)
  world(s)
  enter(s, "s1", "s2", "s3")
  s:emit("session.closed", {session = "s3"})
  test.eq(players_on_map(s, "s1"), "ps2@10,0", "disconnected: gone without waiting for the timer")
  s:emit("session.character_deactivated", {session = "s2", character_id = "cs2"})
  test.eq(players_on_map(s, "s1"), "", "left: an empty layer clears the map")
end)

test("player blips: players of another session (instance) are never shown", function(s)
  local w = world(s)
  enter(s, "s1", "s2", "s3")
  w.instances.cs3 = "private-7"
  s:advance(1000)
  test.eq(players_on_map(s, "s1"), "ps2@10,0", "s3 went to a private session")
  test.eq(players_on_map(s, "s3"), "", "and sees nobody of the public one")
end)

test("player blips can be turned off", function(s)
  world(s)
  s:config({player_blips = false})
  enter(s, "s1", "s2")
  s:advance(2000)
  test.eq(#sent(s, "online.blips", "s1"), 0, "off")
end)

test("player blips stay off when instances.read is not granted (never players of another session)", function(s)
  s:deny("instances.read")
  world(s)
  enter(s, "s1", "s2")
  s:advance(2000)
  test.eq(#sent(s, "online.blips", "s1"), 0, "no layer without knowing who shares the session")
end)

-- ---- other resources (docs/developers/ANIMATIONS.md) ----
local function states(s)
  local out = {}
  for _, e in ipairs(s.emitted) do
    local d = e.payload
    if e.name == "online.social.state" then out[#out + 1] = {d.resource, d.session, d.emote, d.ref or "", d.state, d.why or ""} end
  end
  return out
end

test("a resource plays an animation on a player: everyone near sees it, and it hears when it ends", function(s)
  world(s)
  s:emit("online.social.play", {session = "s1", emote = "mop", seconds = 5, ref = "clean-3"}, "acme.jobs")
  test.eq({last(s, "online.emote", "s1").data.scenario, last(s, "online.emote", "s2").data.scenario}, {"2BAB131E", "2BAB131E"})
  test.eq(last(s, "online.emote", "s1").data.duration_ms, 5000, "its own length")
  s:advance(6000)
  test.eq(states(s), {{"acme.jobs", "s1", "mop", "clean-3", "playing", ""}, {"acme.jobs", "s1", "mop", "clean-3", "ended", "time"}})
end)

test("a player who walks off, or is moving, tells the resource so", function(s)
  local w = world(s)
  s:emit("online.social.play", {session = "s1", emote = "phone", ref = 7}, "acme.jobs")
  w.poses.s1.x = 5
  s:advance(1000)
  w.poses.s1.speed_mps = 4
  s:emit("online.social.play", {session = "s1", emote = "phone"}, "acme.jobs")
  test.eq(states(s), {{"acme.jobs", "s1", "phone", 7, "playing", ""}, {"acme.jobs", "s1", "phone", 7, "ended", "walked off"},
                      {"acme.jobs", "s1", "phone", "", "refused", "moving"}})
end)

test("only the resource that started a play can stop it, a loop is refused, an unknown animation too", function(s)
  world(s)
  s:emit("online.social.play", {session = "s1", emote = "weld"}, "acme.jobs")
  s:emit("online.social.stop", {session = "s1"}, "other.thing")
  test.eq(#sent(s, "online.emote.stop", "s1"), 0, "not yours")
  s:emit("online.social.play", {session = "s1", emote = "weld"}, "acme.jobs")
  s:emit("online.social.stop", {session = "s1"}, "acme.jobs")
  test.eq(#sent(s, "online.emote.stop", "s1"), 1)
  s:advance(1000)
  s:emit("online.social.play", {session = "s1", emote = "backflip"}, "acme.jobs")
  local got = {}
  for _, r in ipairs(states(s)) do got[#got + 1] = r[5] .. ":" .. r[6] end
  test.eq(got, {"playing:", "refused:too-fast", "ended:stopped", "refused:unknown"})
end)

test("players = false keeps an animation for resources; a player's own emote reports to nobody", function(s)
  world(s)
  s:config({emotes = {{id = "cuffed", scenarios = {"2DE83FA1"}, players = false}, {id = "wave", scenarios = {"739EC644"}}}})
  test.eq(#s:command("emotes", {"s1"}).emotes, 1)
  local ok, why = s:try_command("emote", {"s1", "cuffed"})
  test.ok(not ok and tostring(why):find("unknown"), "a player cannot ask for it")
  s:command("emote", {"s1", "wave"})
  test.eq(#states(s), 0)
  s:emit("online.social.play", {session = "s2", emote = "cuffed"}, "acme.police")
  test.eq(states(s)[1][5], "playing")
end)

test("player blips: 63 others go out in messages that fit, everyone once, and stay in their layer while they move", function(s)
  local w = world(s)
  for i = 1, 60 do
    local id = "4294967" .. (100 + i)
    w.poses[id] = {entity = "1844674407370955" .. (1000 + i), x = -10000.125 - i, y = -10000.125, z = -1000.125, speed_mps = 5}
    s:player({session = id, name = id, character_id = "c" .. id})
    s:emit("session.character_activated", {session = id, character_id = "c" .. id})
  end
  enter(s, "s1", "s2", "s3")
  s:advance(1000)
  local function layers()
    local out, seen, n = {}, {}, 0
    for _, m in ipairs(sent(s, "online.blips", "s1")) do out[m.data.layer] = m.data.blips end
    for layer, blips in pairs(out) do
      local bytes = 100 + #layer
      for _, b in ipairs(blips) do
        bytes = bytes + #string.format('{"entity":"%s","id":"%s","kind":"player","x":%.3f,"y":%.3f,"z":%.3f},', b.entity, b.id, b.x, b.y, b.z)
        test.eq(seen[b.id], nil, "once"); seen[b.id] = layer; n = n + 1
      end
      test.ok(bytes < 4096, layer .. ": " .. bytes .. " bytes")
    end
    return seen, n
  end
  local before, n = layers()
  test.eq(n, 62, "every other player")
  for _, p in pairs(w.poses) do p.x = p.x / 9 + 3 end
  s:advance(1000)
  test.eq(layers(), before, "the same layers")
  for id in pairs(w.poses) do if #id > 3 then w.poses[id] = nil; s:emit("session.closed", {session = id}) end end
  s:advance(1000)
  test.eq(select(2, layers()), 2, "the other layers are emptied")
end)
