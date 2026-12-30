-- Tests of online.creator: sixm-server --test-resource server/examples/online.creator

-- The services this resource calls, as stand-ins: per-character data and the player's position in the world.
local function services(s, data)
  local w = {data = data or {}, poses = {}}
  s:dependency("gameplay.characters", {version = "2.0.0"})
  s:stub("session.character", function(q) return ({s1 = "c1", s2 = "c2"})[q.session] end, "sessions.read")
  s:stub("characters.data.get", function(q) local d = w.data[q.character_id]; return d and d[q.key] end, "characters.data")
  s:stub("characters.data.set", function(q)
    w.data[q.character_id] = w.data[q.character_id] or {}
    w.data[q.character_id][q.key] = q.value
    return true
  end, "characters.data")
  s:stub("world.player_pose", function(q) return w.poses[q.session] end, "world.read")
  w.active = {s1 = true, s2 = true}
  s:stub("session.list", function()
    local out = {}
    for _, id in ipairs({"s1", "s2"}) do
      out[#out + 1] = {session = id, state = w.active[id] and "active" or "authenticated", character_id = id == "s1" and "c1" or "c2"}
    end
    return out
  end, "sessions.read")
  s:player({session = "s1", name = "Ada", character_id = "c1"})
  s:player({session = "s2", name = "Bo", character_id = "c2"})
  return w
end
local function last(s, name, to)
  local list = s:messages({name = name, to = to})
  return list[#list]
end
local MALE, FEMALE = "a_m_y_aa_streetwear_casual_mixed_mid_00", "a_f_y_aa_streetwear_casual_mixed_mid_00"

test("the catalogue: 613 male and 405 female people, each with its 64-bit model key", function(s)
  services(s)
  local r = s:command("creator", {"s1"})
  test.eq({r.people, r.male, r.female}, {1018, 613, 405})
  test.eq({r.saved, r.look.model, r.look.label}, {false, "", "Story character"})
end)

test("a first-time character: the story body now, and the creator prompt once it is in the world", function(s)
  local w = services(s)
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  test.eq(last(s, "online.look", "s1").data.model, "", "no look yet: the game's own character")
  s:advance(30000)
  test.eq(#s:messages({name = "online.notify", to = "s1"}), 0, "no prompt before the player is in the world")
  w.poses.s1 = {x = 1, y = 2, z = 3}
  s:advance(5000)
  test.eq(#s:messages({name = "online.notify", to = "s1"}), 0, "not at once")
  s:advance(9000)
  local notes = s:messages({name = "online.notify", to = "s1"})
  test.eq(#notes, 1, "one prompt")
  test.ok(notes[1].data.text:find("Edit Appearance"), "it says where the creator is")
  s:advance(30000)
  test.eq(#s:messages({name = "online.notify", to = "s1"}), 1, "only once")
end)

test("choosing a person saves it, tells the game and nobody is prompted any more", function(s)
  local w = services(s)
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  local r = s:command("creator-set", {"s1", FEMALE})
  test.eq({r.saved, r.look.model, r.look.body, r.look.model_key}, {true, FEMALE, "female", "DA38B803052ADE88"})
  test.eq(w.data.c1.look.model, FEMALE)
  local look = last(s, "online.look", "s1").data
  test.eq({look.model, look.model_key, look.label, look.index, look.count}, {FEMALE, "DA38B803052ADE88", "Streetwear", 2, 405})
  w.poses.s1 = {x = 1, y = 2, z = 3}
  s:advance(60000)
  local notes = s:messages({name = "online.notify", to = "s1"})
  test.eq(#notes, 1, "the saved notice only, no prompt")
  test.ok(notes[1].data.text:find("Look saved"))
end)

test("a saved look goes to the game on every entry into the world", function(s)
  local w = services(s, {c2 = {look = {v = 1, model = MALE, since = 1}}})
  s:emit("session.character_activated", {session = "s2", character_id = "c2"})
  local look = last(s, "online.look", "s2").data
  test.eq({look.model, look.body, look.label, look.model_key}, {MALE, "male", "Streetwear", "2D0764B63AE0CB7E"})
  w.poses.s2 = {x = 1, y = 2, z = 3}
  s:advance(60000)
  test.eq(#s:messages({name = "online.notify", to = "s2"}), 0, "no prompt with a look")
end)

test("only people of the catalogue, a valid outfit, and not too fast", function(s)
  services(s)
  local ok, err = s:try_command("creator-set", {"s1", "a_c_dog_00"})
  test.ok(not ok and err:find("not%-found"), "an unknown person is refused")
  ok, err = s:try_command("creator-set", {"s1", MALE, "xyz"})
  test.ok(not ok and err:find("invalid"), "a bad outfit is refused")
  local r = s:command("creator-set", {"s1", MALE, "bf8c5f40"})
  test.eq(r.look.outfit, "BF8C5F40")
  ok, err = s:try_command("creator-set", {"s1", FEMALE})
  test.ok(not ok and err:find("busy"), "a second change at once is refused")
  s:advance(2500)
  test.eq(s:command("creator-set", {"s1", FEMALE}).look.model, FEMALE)
end)

test("back to the story character is a saved choice too", function(s)
  local w = services(s, {c1 = {look = {v = 1, model = MALE, since = 1}}})
  local r = s:command("creator-reset", {"s1"})
  test.eq({r.saved, r.story, r.look.model}, {true, true, ""})
  test.eq(w.data.c1.look.model, "")
  test.eq(last(s, "online.look", "s1").data.model_key, "")
end)

test("a person this server no longer offers: no look, the player is told and prompted", function(s)
  local w = services(s, {c1 = {look = {v = 1, model = "a_m_y_gone_00", since = 1}}})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  test.eq(last(s, "online.look", "s1").data.model, "")
  local notes = s:messages({name = "online.notify", to = "s1"})
  test.ok(notes[1] and notes[1].data.text:find("no longer offered"))
  test.eq(s:command("creator", {"s1"}).saved, false)
  w.poses.s1 = {x = 1, y = 2, z = 3}
  s:advance(14000)
  test.eq(#s:messages({name = "online.notify", to = "s1"}), 2, "and asked to create a new one")
end)

test("the arcade player models (0.2.41.1, can't run) are not offered: a saved one is removed, a new choice refused", function(s)
  local w = services(s, {c1 = {look = {v = 2, model = "ag_beu_player01_m_00", shape = {fat = 0, muscle = 0}, since = 1}},
                         c2 = {look = {v = 1, model = "ag_beu_player02_f_00", since = 1}}})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  test.eq(last(s, "online.look", "s1").data.model, "", "the story character instead")
  test.eq({s:command("creator", {"s1"}).saved, s:command("creator", {"s2"}).saved}, {false, false}, "asked to make a new look")
  for _, gone in ipairs({"ag_beu_player01_m_00", "ag_beu_player03_m_00", "ag_beu_player02_f_00"}) do
    local ok, err = s:try_command("creator-set", {"s1", gone})
    test.ok(not ok and err:find("not%-found"), gone .. " is refused")
  end
  test.eq({w.data.c1.look.model, w.data.c2.look.model}, {"ag_beu_player01_m_00", "ag_beu_player02_f_00"}, "records are left as they are")
end)

test("look_of: the look for other resources, without saving anything", function(s)
  local w = services(s, {c1 = {look = {v = 1, model = MALE, since = 1}}})
  test.eq(s:export("look_of", "c1").model, MALE)
  test.eq(s:export("look_of", "c2"), nil)
  test.eq(w.data.c2, nil)
end)

test("no character: refused", function(s)
  services(s)
  s:player({session = "s9", name = "Nobody"})
  local ok, err = s:try_command("creator", {"s9"})
  test.ok(not ok and err:find("no%-character"))
end)

-- ---- body shape ------------------------------------------------------------------------------------------------------
test("body shape: saved with the look (v2), clamped, sent to the owner's game", function(s)
  local w = services(s)
  local r = s:command("creator-set", {"s1", MALE, "-", "35", "250"})
  test.eq({r.look.shape.fat, r.look.shape.muscle}, {35, 100}, "muscle is clamped to 100")
  test.eq({w.data.c1.look.v, w.data.c1.look.shape.fat, w.data.c1.look.shape.muscle}, {2, 35, 100})
  test.eq(w.data.c1.look.outfit, nil, "- is no outfit")
  local look = last(s, "online.look", "s1").data
  test.eq({look.shape.fat, look.shape.muscle}, {35, 100})
  s:advance(2500)
  r = s:command("creator-set", {"s1", FEMALE, "", "-300", "-12.6"})
  test.eq({r.look.shape.fat, r.look.shape.muscle}, {-100, -13}, "fat clamped to -100, muscle rounded")
  s:advance(2500)
  local ok, err = s:try_command("creator-set", {"s1", FEMALE, "", "lots"})
  test.ok(not ok and err:find("invalid"), "a body value that is not a number is refused")
  test.eq(w.data.c1.look.shape.fat, -100, "and nothing changed")
end)

test("body shape: kept when a change leaves it out, cleared by the story character, 0 for a v1 look", function(s)
  local w = services(s, {c2 = {look = {v = 1, model = MALE, since = 1}}})
  test.eq(s:export("look_of", "c2").shape, {fat = 0, muscle = 0}, "a v1 record has the person's own body")
  s:command("creator-set", {"s1", MALE, "", "-40", "20"})
  s:advance(2500)
  local r = s:command("creator-set", {"s1", FEMALE})
  test.eq({r.look.model, r.look.shape.fat, r.look.shape.muscle}, {FEMALE, -40, 20}, "a new face keeps the body")
  s:advance(2500)
  r = s:command("creator-reset", {"s1"})
  test.eq({r.look.model, r.look.shape.fat, r.look.shape.muscle}, {"", 0, 0})
  test.eq(w.data.c1.look.shape, {fat = 0, muscle = 0})
end)

test("online.bodies: everyone else's body on entry, every change to the others, never a client's own", function(s)
  local w = services(s, {c2 = {look = {v = 2, model = MALE, shape = {fat = 60, muscle = 0}, since = 1}}})
  s:emit("session.character_activated", {session = "s2", character_id = "c2"})
  local d = last(s, "online.bodies", "s1").data
  test.eq({d.full, #d.bodies, d.bodies[1].session, d.bodies[1].fat, d.bodies[1].muscle}, {false, 1, "s2", 60, 0},
          "an active player learns of a new body")
  test.eq(last(s, "online.bodies", "s2").data.full, true, "the newcomer gets the whole list")
  test.eq(#last(s, "online.bodies", "s2").data.bodies, 0, "which never has its own body")
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  d = last(s, "online.bodies", "s1").data
  test.eq({d.full, #d.bodies, d.bodies[1].session, d.bodies[1].fat}, {true, 1, "s2", 60})
  local before = #s:messages({name = "online.bodies", to = "s2"})
  s:command("creator-set", {"s1", FEMALE, "", "0", "0"})
  test.eq(#s:messages({name = "online.bodies", to = "s2"}), before, "a body that stays the person's own says nothing")
  s:advance(2500)
  s:command("creator-set", {"s1", FEMALE, "", "-50", "80"})
  d = last(s, "online.bodies", "s2").data
  test.eq({d.full, d.bodies[1].session, d.bodies[1].fat, d.bodies[1].muscle}, {false, "s1", -50, 80})
  w.active.s1 = false
  s:emit("session.closed", {session = "s1"})
  d = last(s, "online.bodies", "s2").data
  test.eq({d.bodies[1].session, d.bodies[1].fat, d.bodies[1].muscle}, {"s1", 0, 0}, "a player who leaves goes back to 0")
end)

-- B1 (audit 0.2.40): a game knows other players by the network entity of their replica, never by their session (its
-- replicas all carry the viewer's own session). Every online.bodies entry names the player's entity.
test("online.bodies: each body names its player's network entity, and a new entity (respawn) is sent again", function(s)
  local w = services(s, {c2 = {look = {v = 2, model = MALE, shape = {fat = 60, muscle = 0}, since = 1}}})
  w.poses.s2 = {entity = "202", x = 1, y = 2, z = 3}
  s:emit("session.character_activated", {session = "s2", character_id = "c2"})
  local d = last(s, "online.bodies", "s1").data
  test.eq({d.bodies[1].session, d.bodies[1].entity, d.bodies[1].fat}, {"s2", "202", 60}, "the change names s2's entity")
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  d = last(s, "online.bodies", "s1").data
  test.eq({d.full, d.bodies[1].session, d.bodies[1].entity}, {true, "s2", "202"}, "the whole list names it too")
  local before = #s:messages({name = "online.bodies", to = "s1"})
  s:advance(3000)
  test.eq(#s:messages({name = "online.bodies", to = "s1"}), before, "nothing new while the entity stays")
  w.poses.s2.entity = "203"  -- s2 respawned: a new body, a new entity
  s:advance(1000)
  d = last(s, "online.bodies", "s1").data
  test.eq({d.full, d.bodies[1].session, d.bodies[1].entity, d.bodies[1].fat}, {false, "s2", "203", 60}, "sent again with the new entity")
  test.eq(#s:messages({name = "online.bodies", to = "s2"}), 1, "never to the player's own game")
end)

test("online.bodies: a body whose player is not in the world yet is sent once the entity is known", function(s)
  local w = services(s, {c2 = {look = {v = 2, model = MALE, shape = {fat = 0, muscle = 50}, since = 1}}})
  s:emit("session.character_activated", {session = "s2", character_id = "c2"})
  local d = last(s, "online.bodies", "s1").data
  test.eq({d.bodies[1].session, d.bodies[1].entity, d.bodies[1].muscle}, {"s2", nil, 50}, "no entity yet")
  w.poses.s2 = {entity = "77", x = 0, y = 0, z = 0}
  s:advance(1000)
  d = last(s, "online.bodies", "s1").data
  test.eq({d.bodies[1].session, d.bodies[1].entity, d.bodies[1].muscle}, {"s2", "77", 50}, "then with it")
end)

test("the server is told each session's saved look: a game shows one of the creator's people only once saved", function(s)
  services(s)
  local expected, people = {}, nil
  s:stub("looks.people", function(q) people = q.models; return #q.models end, "sixm.looks")
  s:stub("looks.expect", function(q) expected[q.session] = q.model; return true end, "sixm.looks")
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  test.eq(people and #people, 1018, "every person of the creator is listed once")
  test.eq(expected.s1, "", "no look yet: none of the creator's people")
  local r = s:command("creator-set", {"s1", FEMALE})
  test.eq(expected.s1, FEMALE, "the saved person, before the game is told to show it")
  test.ok(r.changed_ms > 0, "the look carries when it changed (the launcher's older look file does not undo it)")
  s:advance(3000)
  s:command("creator-reset", {"s1"})
  test.eq(expected.s1, "", "back to the story character")
end)

test("without the server's look check (an older server or no sixm.looks grant) the creator still works", function(s)
  services(s)
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  test.eq(s:command("creator-set", {"s1", MALE}).look.model, MALE)
  test.eq(s:command("creator", {"s1"}).changed_ms > 0, true)
end)

-- ---- body type, parts and face (0.2.40, shape v = 2) ---------------------------------------------------------------
test("shape detail: type, parts and face saved (v = 2), rounded, clamped, zeros and unknown keys left out", function(s)
  local w = services(s)
  local r = s:command("creator-set", {"s1", MALE, "-", "10", "-", "type=athletic,chest_muscle=45,jaw_width=-30.4," ..
                                      "chin_size=250,belly_fat=0,nose_size=40,eye_size=-12.5"})
  local sh = w.data.c1.look.shape
  test.eq({sh.v, sh.fat, sh.muscle, sh.type}, {2, 10, 0, "athletic"}, "muscle - keeps the saved 0")
  test.eq(sh.parts, {chest_muscle = 45}, "belly 0 is left out")
  test.eq(sh.face, {jaw_width = -30, chin_size = 100, eye_size = -13}, "rounded and clamped; nose_size is not a key")
  test.eq(r.look.shape.face.jaw_width, -30)
  local look = last(s, "online.look", "s1").data
  test.eq({look.shape.type, look.shape.parts.chest_muscle, look.shape.face.chin_size}, {"athletic", 45, 100})
  s:advance(2500)
  local ok, err = s:try_command("creator-set", {"s1", MALE, "-", "-", "-", "jaw_width=wide"})
  test.ok(not ok and err:find("invalid"), "a face value that is not a number is refused")
  ok, err = s:try_command("creator-set", {"s1", MALE, "-", "-", "-", "jaw_width"})
  test.ok(not ok and err:find("invalid"), "an item without a value is refused")
  test.eq(w.data.c1.look.shape.face.jaw_width, -30, "and nothing changed")
end)

test("shape detail: kept when a change leaves it out, replaced as a whole when given, gone with the story character", function(s)
  local w = services(s)
  s:command("creator-set", {"s1", MALE, "-", "0", "0", "type=heavy,belly_fat=100,cheeks_out=40"})
  s:advance(2500)
  local r = s:command("creator-set", {"s1", FEMALE, "-", "20"})
  test.eq({r.look.model, r.look.shape.fat, r.look.shape.type, r.look.shape.parts.belly_fat, r.look.shape.face.cheeks_out},
          {FEMALE, 20, "heavy", 100, 40}, "a new face and fat keep the type, parts and face")
  s:advance(2500)
  r = s:command("creator-set", {"s1", FEMALE, "-", "-", "-", "head_width=10"})
  test.eq({r.look.shape.type, r.look.shape.parts, r.look.shape.face}, {"own", nil, {head_width = 10}},
          "a new detail replaces the saved one: no parts any more")
  s:advance(2500)
  r = s:command("creator-set", {"s1", FEMALE, "-", "0", "0", "type=own"})
  test.eq(r.look.shape, {fat = 0, muscle = 0}, "all back to 0: the person's own body, as a v1 shape")
  test.eq(w.data.c1.look.shape, {fat = 0, muscle = 0})
  s:advance(2500)
  s:command("creator-set", {"s1", FEMALE, "-", "-", "-", "type=mystery,hip_width=30"})
  test.eq(w.data.c1.look.shape.type, "custom", "an unknown type reads as custom")
  s:advance(2500)
  r = s:command("creator-reset", {"s1"})
  test.eq(r.look.shape, {fat = 0, muscle = 0})
end)

test("shape detail: a record written by hand is read leniently, out-of-range values clamped, bad ones dropped", function(s)
  services(s, {c2 = {look = {v = 2, model = MALE, since = 1,
                             shape = {fat = 5, muscle = 0, v = 2, type = "slim", parts = {legs_fat = -500, bogus = 3},
                                      face = {jaw_size = "x", chin_width = 20}}}}})
  local sh = s:export("look_of", "c2").shape
  test.eq({sh.v, sh.type, sh.parts, sh.face}, {2, "slim", {legs_fat = -100}, {chin_width = 20}})
end)

test("shape detail: the UI method takes {type, parts, face} tables as the game sends them", function(s)
  local w = services(s)
  local r = s:ui("online.creator.set", {model = MALE, fat = -20, muscle = 30, type = "curvy",
                                         parts = {hip_width = 60, butt_size = 70}, face = {jaw_forward = -15}}, "s1")
  test.ok(r.ok, r.message)
  test.eq(r.result.look.shape.type, "curvy", "answered with the look")
  local sh = w.data.c1.look.shape
  test.eq({sh.fat, sh.muscle, sh.type, sh.parts, sh.face}, {-20, 30, "curvy", {hip_width = 60, butt_size = 70}, {jaw_forward = -15}})
  s:advance(2500)
  r = s:ui("online.creator.set", {model = MALE, parts = {hip_width = "lots"}}, "s1")
  test.eq(r.code, "invalid", "a part that is not a number is a page error")
end)

test("online.bodies: type, parts and face go to everyone else with fat and muscle; a face-only change is sent too", function(s)
  local w = services(s, {c2 = {look = {v = 2, model = MALE, since = 1,
                                       shape = {fat = 0, muscle = 0, v = 2, type = "own", face = {jaw_width = 50}}}}})
  w.poses.s2 = {entity = "202", x = 1, y = 2, z = 3}
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  s:emit("session.character_activated", {session = "s2", character_id = "c2"})
  local d = last(s, "online.bodies", "s1").data
  test.eq({d.bodies[1].session, d.bodies[1].entity, d.bodies[1].fat, d.bodies[1].face}, {"s2", "202", 0, {jaw_width = 50}},
          "a body with only a face shape is a body to show")
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  d = last(s, "online.bodies", "s1").data
  test.eq({d.full, d.bodies[1].face}, {true, {jaw_width = 50}}, "and in the whole list")
  s:command("creator-set", {"s2", MALE, "-", "-", "-", "type=athletic,arms_muscle=50"})
  d = last(s, "online.bodies", "s1").data
  test.eq({d.full, d.bodies[1].parts, d.bodies[1].face}, {false, {arms_muscle = 50}, nil}, "the new detail, the face gone")
  s:advance(2500)
  local before = #s:messages({name = "online.bodies", to = "s1"})
  s:command("creator-set", {"s2", MALE, "-", "-", "-", "type=custom,arms_muscle=50"})
  test.eq(#s:messages({name = "online.bodies", to = "s1"}), before, "only the label changed: nothing to send")
  s:advance(2500)
  s:command("creator-set", {"s2", MALE, "-", "-", "-", "type=own"})
  d = last(s, "online.bodies", "s1").data
  test.eq({d.bodies[1].fat, d.bodies[1].muscle, d.bodies[1].parts, d.bodies[1].face}, {0, 0, nil, nil}, "back to their own")
end)

-- ---- outfits (0.2.40): one of the person's own looks, kept with the look and shown to everyone --------------------
local M1, M2, F1, F2 = "F55B4ADD", "BF8C5F40", "A39A4319", "50739CCD"  -- MALE's and FEMALE's first two outfits (config faces)

test("outfits: each person lists its own looks; only one of them is kept", function(s)
  local w = services(s)
  local r = s:command("creator-set", {"s1", MALE, M2:lower()})
  test.eq({r.look.outfit, r.look.outfit_index, r.look.outfits}, {M2, 2, 40}, "upper case, its place and how many")
  test.eq(w.data.c1.look.outfit, M2)
  test.eq(last(s, "online.look", "s1").data.outfit, M2, "the owner's game is told")
  s:advance(2500)
  local ok, err = s:try_command("creator-set", {"s1", MALE, F1})
  test.ok(not ok and err:find("not one of this person"), "another person's outfit is refused")
  ok, err = s:try_command("creator-set", {"s1", MALE, "00000000"})
  test.ok(not ok and err:find("invalid"), "a made-up outfit is refused")
  test.eq(w.data.c1.look.outfit, M2, "and nothing changed")
end)

test("outfits: left out, the saved one stays with the same person; a new person or - clears it", function(s)
  local w = services(s)
  s:command("creator-set", {"s1", MALE, M1})
  s:advance(2500)
  local r = s:command("creator-set", {"s1", MALE})
  test.eq({r.look.outfit, r.look.outfit_index}, {M1, 1}, "the same person again keeps the outfit")
  s:advance(2500)
  r = s:command("creator-set", {"s1", FEMALE})
  test.eq({r.look.outfit, r.look.outfit_index, w.data.c1.look.outfit}, {F1, 1, nil},
          "another person: the old outfit is not theirs; none saved wears their first")
  s:advance(2500)
  s:command("creator-set", {"s1", FEMALE, F1})
  s:advance(2500)
  s:advance(2500)
  r = s:command("creator-set", {"s1", FEMALE, F2:lower()})
  test.eq({r.look.outfit, r.look.outfit_index}, {F2, 2})
  s:advance(2500)
  r = s:command("creator-set", {"s1", FEMALE, "-"})
  test.eq({r.look.outfit, r.look.outfit_index, w.data.c1.look.outfit}, {F1, 1, nil}, "- clears the choice: the first again")
  s:advance(2500)
  test.eq(s:command("creator-reset", {"s1"}).look.outfits, 0, "the story character has no outfits here")
end)

test("outfits: a saved outfit the person no longer has is dropped, the person stays", function(s)
  local w = services(s, {c1 = {look = {v = 2, model = MALE, outfit = "4D4D874A", since = 1}}})
  local r = s:command("creator", {"s1"})
  test.eq({r.saved, r.look.model, r.look.outfit}, {true, MALE, M1}, "the person's first outfit instead")
  test.eq(s:export("look_of", "c1").outfit, M1)
  test.eq(w.data.c1.look.outfit, "4D4D874A", "nothing is written by reading")
end)

test("a look saved before outfits wears the person's first: every game shows the same", function(s)
  local w = services(s, {c2 = {look = {v = 2, model = MALE, shape = {fat = 0, muscle = 0}, since = 1}}})
  w.poses.s2 = {entity = "202", x = 1, y = 2, z = 3}
  s:emit("session.character_activated", {session = "s2", character_id = "c2"})
  test.eq(last(s, "online.look", "s2").data.outfit, M1, "the owner's game")
  local d = last(s, "online.outfits", "s1").data
  test.eq({d.outfits[1].session, d.outfits[1].outfit}, {"s2", M1}, "and everyone else's")
  test.eq(w.data.c2.look.outfit, nil, "nothing is written")
end)

test("online.outfits: everyone else's outfit on entry, every change to the others, a leaver's cleared", function(s)
  local w = services(s, {c2 = {look = {v = 2, model = MALE, outfit = M1, since = 1}}})
  w.poses.s2 = {entity = "202", x = 1, y = 2, z = 3}
  s:emit("session.character_activated", {session = "s2", character_id = "c2"})
  local d = last(s, "online.outfits", "s1").data
  test.eq({d.full, #d.outfits, d.outfits[1].session, d.outfits[1].entity, d.outfits[1].outfit},
          {false, 1, "s2", "202", M1}, "an active player learns of a new outfit, by entity")
  test.eq(d.outfits[1].model_key, "2D0764B63AE0CB7E", "with the person it belongs to")
  d = last(s, "online.outfits", "s2").data
  test.eq({d.full, #d.outfits}, {true, 0}, "the newcomer gets the whole list, never its own")
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  d = last(s, "online.outfits", "s1").data
  test.eq({d.full, d.outfits[1].session, d.outfits[1].outfit}, {true, "s2", M1})
  s:command("creator-set", {"s1", FEMALE})
  d = last(s, "online.outfits", "s2").data
  test.eq({d.full, d.outfits[1].session, d.outfits[1].outfit}, {false, "s1", F1}, "a new look: its first outfit")
  local before = #s:messages({name = "online.outfits", to = "s2"})
  s:advance(2500)
  s:command("creator-set", {"s1", FEMALE, F1})
  test.eq(#s:messages({name = "online.outfits", to = "s2"}), before, "the same outfit again says nothing")
  s:advance(2500)
  s:command("creator-set", {"s1", FEMALE, F2})
  d = last(s, "online.outfits", "s2").data
  test.eq({d.full, d.outfits[1].session, d.outfits[1].outfit}, {false, "s1", F2})
  w.poses.s2.entity = "203"  -- s2 respawned
  s:advance(1000)
  d = last(s, "online.outfits", "s1").data
  test.eq({d.outfits[1].session, d.outfits[1].entity, d.outfits[1].outfit}, {"s2", "203", M1}, "sent again with the new entity")
  w.active.s1 = false
  s:emit("session.closed", {session = "s1"})
  d = last(s, "online.outfits", "s2").data
  test.eq({d.outfits[1].session, d.outfits[1].outfit}, {"s1", ""}, "a player who leaves: no outfit")
end)

-- Pieces (0.2.42, look v = 3): catalogue clothing pieces and tattoos over the person's outfit.
local TEE_M, TEE_F, HAT_M, INK_A, INK_B = "5A25A67E", "EE8FED89", "ED843525", "B18CFC9A", "DA40D3D4"

test("pieces and tattoos are saved with the look, sent to the owner and to everyone else", function(s)
  local w = services(s)
  w.poses.s1, w.poses.s2 = {x = 1, y = 2, z = 3, entity = "101"}, {x = 4, y = 5, z = 6, entity = "202"}
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  s:emit("session.character_activated", {session = "s2", character_id = "c2"})
  local r = s:command("creator-set", {"s1", MALE, "-", "-", "-", "-", "tshirts=" .. TEE_M .. ",hats=off", INK_A .. "," .. INK_B})
  test.eq({r.look.pieces.tshirts, r.look.pieces.hats, r.look.ink[1], r.look.ink[2]}, {TEE_M, "off", INK_A, INK_B})
  test.eq(w.data.c1.look.v, 3, "a look with pieces is v = 3")
  local look = last(s, "online.look", "s1").data
  test.eq({look.pieces.tshirts, look.ink[2]}, {TEE_M, INK_B}, "the owner's game gets them")
  local d = last(s, "online.outfits", "s2").data
  test.eq({d.outfits[1].session, d.outfits[1].pieces.tshirts, d.outfits[1].ink[1]}, {"s1", TEE_M, INK_A}, "and everyone else's")
  s:advance(2500)
  r = s:command("creator-set", {"s1", MALE})
  test.eq({r.look.pieces.tshirts, #r.look.ink}, {TEE_M, 2}, "left out: the saved pieces stay")
end)

test("a piece must be of its slot and fit the person's body", function(s)
  services(s)
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  local ok, err = pcall(s.command, s, "creator-set", {"s1", MALE, "-", "-", "-", "-", "tshirts=" .. TEE_F})
  test.ok(not ok and tostring(err):find("does not fit"), "a women's T-shirt on a man is refused")
  ok, err = pcall(s.command, s, "creator-set", {"s1", MALE, "-", "-", "-", "-", "hats=" .. TEE_M})
  test.ok(not ok and tostring(err):find("is not a hats piece"), "a T-shirt is not a hat")
  ok, err = pcall(s.command, s, "creator-set", {"s1", MALE, "-", "-", "-", "-", "wings=" .. TEE_M})
  test.ok(not ok and tostring(err):find("is not a slot"), "unknown slots are refused")
  ok, err = pcall(s.command, s, "creator-set", {"s1", MALE, "-", "-", "-", "-", "-", TEE_M})
  test.ok(not ok and tostring(err):find("not a tattoo"), "only tattoos are ink")
end)

test("a new person keeps the pieces that fit its body; an empty list clears them", function(s)
  local w = services(s)
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  s:command("creator-set", {"s1", MALE, "-", "-", "-", "-", "tshirts=" .. TEE_M .. ",hats=" .. HAT_M, INK_A})
  s:advance(2500)
  local r = s:command("creator-set", {"s1", FEMALE})
  test.eq({r.look.pieces.tshirts, r.look.pieces.hats}, {nil, nil}, "men's pieces do not go on a woman")
  s:advance(2500)
  r = s:command("creator-set", {"s1", MALE, "-", "-", "-", "-", "tshirts=" .. TEE_M})
  test.eq(r.look.pieces.tshirts, TEE_M)
  s:advance(2500)
  local saved = w.data.c1.look
  saved.pieces.shoes = "FFFFFFFF"  -- a piece this server no longer offers is left out when the look is read
  r = s:command("creator", {"s1"})
  test.eq({r.look.pieces.tshirts, r.look.pieces.shoes}, {TEE_M, nil})
end)
