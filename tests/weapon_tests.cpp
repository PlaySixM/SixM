// Weapon sync (0.2.43): the protocol's tag 12, the server's checks and
// forwarding (server/weapon_rules.hpp), the client's readers and the viewer's planner (adapters/larp/weapon_observation.hpp,
// adapters/larp/remote_weapons.hpp), and the guard that keeps a replica's cosmetic shot from hurting the local player.
// Pure logic, every platform: nothing here touches a game.
#include "adapters/larp/remote_weapons.hpp"
#include "adapters/larp/weapon_observation.hpp"
#include "adapters/mock/marker.hpp"
#include "client/replicas.hpp"
#include "protocol/codec.hpp"
#include "server/weapon_rules.hpp"
#include "server/world.hpp"
#include "shared/host_profile.hpp"
#include <cstdio>
#include <functional>
#include <iostream>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace sixm;

namespace {
void check(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}
bool refused(const Bytes &b) {
    try {
        (void)decode(b);
    } catch (const ProtocolError &) {
        return true;
    }
    return false;
}
bool encodeRefused(const Message &m) {
    try {
        (void)encode(m);
    } catch (const ProtocolError &) {
        return true;
    }
    return false;
}
WeaponState pistol(std::uint8_t flags = WeaponState::drawn, std::uint8_t shots = 0) {
    WeaponState w;
    w.weapon = 0x1B06D571u;
    w.flags = flags;
    w.shots = shots;
    return w;
}

// ---- protocol ----------------------------------------------------------------------------------------------------
void codec() {
    check(weaponCapability == 131072 && weaponTag == 12 && weaponTlvBytes == 13, "capability bit 131072, tag 12, 13 bytes");
    for (Id other : {markerCapability, gameplayCapability, spatialCapability, playerTagCapability, jumpCapability, runtimeReadyCapability,
                     vehicleCapability, spawnTargetCapability, voiceCapability, contentCapability, lookCapability, relocationCapability,
                     fastMotionCapability, Id(8192), Id(16384), Id(32768), Id(65536)})
        check(!(other & weaponCapability), "the weapon bit is used by nothing else (nor by the reserved 8192..65536)");
    check(compat::capabilityBit("weapons") == weaponCapability && compat::describe(weaponCapability) == "weapons", "the capability has a name");

    Message pose{Kind::pose};
    pose.session = 7;
    pose.entity = 9;
    pose.generation = 2;
    pose.tick = 40;
    pose.position = {1, 2, 30, 4};
    const Bytes plain = encode(pose);
    pose.hasWeapon = true;
    pose.weapon.weapon = 0x1B06D571u;
    pose.weapon.flags = WeaponState::drawn | WeaponState::aiming;
    pose.weapon.shots = 250;
    pose.weapon.reloads = 7;
    pose.weapon.aimYaw = 0x4000;
    pose.weapon.aimPitch = -1;
    pose.weapon.aimDistDm = 1234;
    const Bytes withWeapon = encode(pose);
    const Bytes golden{12, 13, 0, 0x71, 0xD5, 0x06, 0x1B, 3, 250, 7, 0x00, 0x40, 0xFF, 0xFF, 0xD2, 0x04};
    check(withWeapon.size() == plain.size() + golden.size() && withWeapon.substr(0, plain.size()) == plain &&
              withWeapon.substr(plain.size()) == golden,
          "golden bytes: tag 12, length 13, then weapon, flags, shots, reloads, yaw, pitch, distance (little-endian)");
    const auto d = decode(withWeapon);
    check(d.hasWeapon && d.weapon == pose.weapon && d.position.x == 1 && d.tick == 40, "pose round trip");
    // On intent and enter too, with other extensions.
    Message intent{Kind::intent};
    intent.session = 7;
    intent.entity = 9;
    intent.sequence = 3;
    intent.frameId = 12;
    intent.frameEpoch = 5;
    intent.jump = 1;
    intent.hasWeapon = true;
    intent.weapon = pistol(WeaponState::drawn | WeaponState::aiming | WeaponState::aimsAtPlayer, 3);
    const auto di = decode(encode(intent));
    check(di.hasWeapon && di.weapon == intent.weapon && di.jump == 1 && di.frameId == 12, "intent round trip beside spatial and jump");
    Message enter{Kind::enter};
    enter.session = 7;
    enter.entity = 9;
    enter.generation = 1;
    enter.playerName = "Player One";
    enter.player = 4;
    enter.hasWeapon = true;
    enter.weapon = pistol();
    const auto de = decode(encode(enter));
    check(de.hasWeapon && de.weapon == enter.weapon && de.playerName == "Player One", "enter round trip beside the name tag");
    // Without the extension nothing is added (what an older viewer always gets).
    check(!decode(plain).hasWeapon && plain.find(Bytes{12, 13, 0}) == Bytes::npos, "no state, no tag");

    // Wrong kind, wrong length, duplicate, bad shape.
    Message hello{Kind::hello};
    hello.major = majorVersion;
    hello.minor = minorVersion;
    hello.caps = markerCapability;
    hello.hasWeapon = true;
    check(encodeRefused(hello), "never encoded on a hello");
    hello.hasWeapon = false;
    Bytes helloTagged = encode(hello);
    helloTagged.append(golden);
    check(refused(helloTagged), "a hello carrying tag 12 is refused");
    Bytes shortTag = plain;
    shortTag.append({12, 12, 0});
    shortTag.append(golden.substr(3, 12));
    check(refused(shortTag), "length 12 refused");
    Bytes longTag = plain;
    longTag.append({12, 14, 0});
    longTag.append(golden.substr(3));
    longTag.push_back(0);
    check(refused(longTag), "length 14 refused");
    Bytes duplicate = withWeapon;
    duplicate.append(golden);
    check(refused(duplicate), "a second tag 12 is refused");
    Bytes badFlags = withWeapon;
    badFlags[plain.size() + 7] = 64;
    check(refused(badFlags), "unknown flag bits refused");
    Bytes playerWithDistance = withWeapon;
    playerWithDistance[plain.size() + 7] = WeaponState::drawn | WeaponState::aiming | WeaponState::aimsAtPlayer;  // distance 1234
    check(refused(playerWithDistance), "aims at a player with a distance refused");
    Bytes playerNotAiming = withWeapon;
    playerNotAiming[plain.size() + 7] = WeaponState::drawn | WeaponState::aimsAtPlayer;
    playerNotAiming[plain.size() + 14] = playerNotAiming[plain.size() + 15] = 0;
    check(refused(playerNotAiming), "aims at a player without aiming refused");
    WeaponState bad = pistol();
    bad.flags = 128;
    pose.weapon = bad;
    check(encodeRefused(pose), "never encodes an invalid state");
    for (std::size_t cut = plain.size() + 1; cut < withWeapon.size(); ++cut)
        check(refused(withWeapon.substr(0, cut)), "every truncation of the tag is refused");
    // An unknown tag (what tag 12 is to an older decoder) is skipped.
    Bytes future = plain;
    future.append({99, 3, 0, 1, 2, 3});
    check(!decode(future).hasWeapon && decode(future).tick == 40, "unknown tags are skipped, as an old decoder skips tag 12");
    // Fuzz: random tails never crash the decoder; whatever decodes is a valid state.
    std::mt19937 rng(43);
    for (int i = 0; i < 20000; ++i) {
        Bytes b = plain;
        b.push_back(12);
        const int n = int(rng() % 20);
        for (int k = 0; k < n; ++k) b.push_back(static_cast<unsigned char>(rng() & 0xFF));
        if (rng() & 1) { b[plain.size() + 1] = 13; if (b.size() > plain.size() + 2) b[plain.size() + 2] = 0; }
        try {
            const auto m = decode(b);
            check(!m.hasWeapon || m.weapon.valid(), "fuzz: a decoded state is valid");
        } catch (const ProtocolError &) {
        }
    }
}

void quantise() {
    check(weapon::yawToWire(90) == 0x4000 && weapon::yawToWire(-90) == 0xC000 && weapon::yawToWire(360) == 0 && weapon::yawToWire(NAN) == 0,
          "yaw to the wire");
    for (float deg : {-179.9f, -45.f, 0.f, 12.3f, 179.9f}) {
        const float back = weapon::yawFromWire(weapon::yawToWire(deg));
        check(std::abs(std::remainder(back - deg, 360.f)) < 0.006f, "yaw round trip within half a step");
    }
    check(weapon::pitchToWire(90) == 32767 && weapon::pitchToWire(-90) == -32768 && weapon::pitchToWire(200) == 32767, "pitch clamps");
    for (float deg : {-89.f, -10.5f, 0.f, 33.3f})
        check(std::abs(weapon::pitchFromWire(weapon::pitchToWire(deg)) - deg) < 0.003f, "pitch round trip");
    check(weapon::distToWire(0) == 0 && weapon::distToWire(-3) == 0 && weapon::distToWire(0.01f) == 1 && weapon::distToWire(123.4f) == 1234 &&
              weapon::distToWire(1e9f) == 65535 && weapon::distFromWire(0) == defaultAimM && weapon::distFromWire(1234) == 123.4f,
          "distance in decimetres, 0 unknown");
    float yaw{}, pitch{};
    const auto dir = weapon::direction(30, 20);
    check(weapon::angles(dir.x, dir.y, dir.z, yaw, pitch) && std::abs(yaw - 30) < 1e-3f && std::abs(pitch - 20) < 1e-3f, "direction and angles agree");
    check(weapon::direction(90, 0).x > 0.999f, "yaw is clockwise from +Y (90 degrees points to +X)");
    check(!weapon::angles(0, 0, 0, yaw, pitch), "no angles for a zero vector");
}

void counters() {
    check(weapon::counterDelta(10, 13) == 3 && weapon::counterDelta(250, 4) == 10 && weapon::counterDelta(4, 4) == 0, "counter wraps at 256");
    check(weapon::counterDelta(4, 250) == 0 && weapon::counterDelta(0, 128) == 0 && weapon::counterDelta(0, 127) == 127, "a step of 128 or more is a reset");
    // Through the server: a shooter whose counter crosses 255 -> 0.
    weapons::Config c;
    weapons::Track t;
    (void)weapons::accept(c, t, pistol(WeaponState::drawn, 254), 1000);
    const auto a = weapons::accept(c, t, pistol(WeaponState::drawn, 2), 1100);
    check(a.granted == 4 && a.clamped == 0 && t.shown.shots == 254 + 4 - 256 && t.shotsTotal == 4, "server counts across the wrap");
}

// ---- server -------------------------------------------------------------------------------------------------------
void rules() {
    weapons::Config c;
    weapons::Track t;
    // The first state is a baseline: its counter is no shots.
    auto a = weapons::accept(c, t, pistol(WeaponState::drawn, 77), 1000);
    check(t.seen && a.granted == 0 && t.shotsTotal == 0 && t.shown.shots == 77 && a.changed, "first state: a baseline");
    // Fire rate: 20 a second by default; a burst of 30 in one step forwards 20 and signals 10.
    a = weapons::accept(c, t, pistol(WeaponState::drawn, 77 + 30), 1000);
    check(a.granted == 20 && a.clamped == 10 && t.clampedShots == 10 && t.shotsTotal == 20 && t.shown.shots == 97, "fire rate clamps");
    a = weapons::accept(c, t, pistol(WeaponState::drawn, 77 + 35), 1250);  // a quarter second refills 5
    check(a.granted == 5 && a.clamped == 0, "the bucket refills continuously");
    a = weapons::accept(c, t, pistol(WeaponState::drawn, 77 + 35), 1300);
    check(!a.changed && a.granted == 0, "an unchanged state changes nothing");
    // 0.2.43 final review (crime witnesses): when it last fired and last aimed; a gun held is neither.
    check(t.shotMs == 1250 && t.aimMs == 0, "the last shot's time; never aimed");
    (void)weapons::accept(c, t, pistol(WeaponState::drawn | WeaponState::aiming, 77 + 35), 1400);
    check(t.shotMs == 1250 && t.aimMs == 1400, "aiming without a shot: the aim's time, the shot's unchanged");
    c.maxShotsPerSecond = 2;
    weapons::Track slow;
    (void)weapons::accept(c, slow, pistol(WeaponState::drawn, 0), 0);
    a = weapons::accept(c, slow, pistol(WeaponState::drawn, 5), 10);
    check(a.granted == 2 && a.clamped == 3, "a configured rate");
    c.maxShotsPerSecond = 20;

    // Deny list: shown holstered (weapon 0, no flags), shots not counted.
    c.deny = {0xDEADBEEFu};
    weapons::Track denied;
    WeaponState rpg = pistol(WeaponState::drawn | WeaponState::aiming, 0);
    rpg.weapon = 0xDEADBEEFu;
    rpg.aimYaw = 100;
    (void)weapons::accept(c, denied, rpg, 0);
    rpg.shots = 3;
    a = weapons::accept(c, denied, rpg, 500);
    check(a.denied && denied.shown.weapon == 0 && denied.shown.flags == 0 && denied.shown.aimYaw == 0 && denied.shotsTotal == 0 &&
              denied.deniedStates == 2,
          "a denied weapon is shown holstered and its shots are not counted");
    // Allowed list.
    c.deny.clear();
    c.allowAny = false;
    c.allowed = {0x1B06D571u};
    check(c.shown(0x1B06D571u) && !c.shown(0xDEADBEEFu) && c.shown(0), "only the allowed list (and unarmed) is shown");
    c.allowAny = true;
    c.allowed.clear();

    // Weapon change keeps the previous one for hits for a second.
    weapons::Track swap;
    (void)weapons::accept(c, swap, pistol(), 0);
    WeaponState rifle = pistol();
    rifle.weapon = 0x83BF0278u;
    (void)weapons::accept(c, swap, rifle, 2000);
    check(swap.previousWeapon == 0x1B06D571u && swap.previousUntil == 3000, "the weapon before a change is remembered for freshMs");

    // Life and scope: dead or protected -> holstered; vehicle -> no aim.
    weapons::Track aiming;
    WeaponState aim = pistol(WeaponState::drawn | WeaponState::aiming, 9);
    aim.aimYaw = 1234;
    aim.aimPitch = 55;
    aim.aimDistDm = 300;
    (void)weapons::accept(c, aiming, aim, 0);
    auto shown = weapons::presented(aiming, {true, false, false});
    check(shown == aiming.shown, "alive and unprotected: as sent");
    shown = weapons::presented(aiming, {false, false, false});
    check(shown.flags == 0 && shown.weapon == aim.weapon && shown.shots == 9 && shown.aimYaw == 0, "dead: holstered, weapon and counter kept");
    shown = weapons::presented(aiming, {true, true, false});
    check(shown.flags == 0, "protected: holstered");
    shown = weapons::presented(aiming, {true, false, true});
    check(shown.has(WeaponState::drawn) && shown.has(WeaponState::inVehicle) && !shown.has(WeaponState::aiming) && shown.aimDistDm == 0,
          "in a vehicle: no aim (v1)");

    // Rates: enter always; drawn or aiming always; otherwise a second after a change.
    weapons::Track idle;
    (void)weapons::accept(c, idle, pistol(0), 10000);
    const auto idleShown = weapons::presented(idle, {});
    check(weapons::due(idle, idleShown, true, 50000) && weapons::due(idle, idleShown, false, 10900) && !weapons::due(idle, idleShown, false, 11100),
          "carried, holstered: on enter and within a second of a change");
    check(weapons::due(aiming, weapons::presented(aiming, {}), false, 999999), "drawn or aiming: on every record");
    check(!weapons::due(weapons::Track{}, WeaponState{}, true, 0), "nothing before a state");

    // Aimed at a player: the target's own viewer gets the flag, the others a distance.
    weapons::Track atYou;
    WeaponState target = pistol(WeaponState::drawn | WeaponState::aiming | WeaponState::aimsAtPlayer);
    (void)weapons::accept(c, atYou, target, 0);
    atYou.aimTarget = 21;
    auto mine = weapons::forViewer(weapons::presented(atYou, {}), 21, atYou.aimTarget, 12.5f);
    auto theirs = weapons::forViewer(weapons::presented(atYou, {}), 33, atYou.aimTarget, 12.5f);
    check(mine.has(WeaponState::aimsAtPlayer) && mine.aimDistDm == 0 && mine.valid(), "the player aimed at sees it aimed at itself");
    check(!theirs.has(WeaponState::aimsAtPlayer) && theirs.aimDistDm == 125 && theirs.valid(), "everyone else gets the distance to the target");
    auto unknown = weapons::forViewer(weapons::presented(atYou, {}), 33, 0, std::nullopt);
    check(!unknown.has(WeaponState::aimsAtPlayer) && unknown.aimDistDm == 0, "no target known: the default distance");
}

/// Old clients without the capability get nothing; another instance's player is never in view.
void forwarding() {
    weapons::Config c;
    weapons::Track t;
    (void)weapons::accept(c, t, pistol(WeaponState::drawn | WeaponState::aiming), 1000);
    check(weapons::forRecord(t, {}, true, false, 5, std::nullopt, 1100).has_value(), "a capable viewer gets the state");
    check(!weapons::forRecord(t, {}, false, true, 5, std::nullopt, 100), "a viewer without weaponCapability gets nothing, not even on enter");
    check(!weapons::forRecord(weapons::Track{}, {}, true, true, 5, std::nullopt, 100), "a player without a state sends nothing");
    const auto dead = weapons::forRecord(t, {false, false, false}, true, false, 5, std::nullopt, 60000);
    check(dead && dead->flags == 0, "a dead player is forwarded holstered on every record, long after its last state");
    weapons::Track holstered;
    (void)weapons::accept(c, holstered, pistol(0), 1000);
    check(!weapons::forRecord(holstered, {false, false, false}, true, false, 5, std::nullopt, 60000),
          "a holstered player who died: nothing new to say");

    // Instance: the world never shows a player of another instance, so its state never reaches that viewer.
    World world(20);
    auto a = world.reserve(), b = world.reserve();
    world.join(a);
    world.join(b);
    world.markers.at(b.entity).instance = "apartment-7";
    (void)weapons::accept(c, world.markers.at(b.entity).weapon, pistol(WeaponState::drawn), 0);
    View view;
    bool seesB = false;
    for (const auto &m : world.observe(a, view, true))
        if (m.entity == b.entity) seesB = true;
    check(!seesB, "a player in another instance is not in view, so its weapon is never forwarded");
    world.markers.at(b.entity).instance.clear();
    for (const auto &m : world.observe(a, view, true))
        if (m.entity == b.entity) seesB = true;
    check(seesB && world.markers.at(b.entity).weapon.seen, "same instance: in view, with its weapon track on the marker");
    world.depart(b);
    check(!world.markers.contains(b.entity), "leaving drops the track with the marker");
}

void crossCheck() {
    weapons::Config c;
    weapons::ShotLedger ledger;
    weapons::Evidence e{true, 1000, 0x1B06D571u, 0, 0, 3, WeaponState::drawn, 0};
    // Victim straight ahead (+Y, yaw 0).
    check(ledger.check(c, "s", e, 0x1B06D571u, 1, 0, 20, 1200).empty(), "the weapon in hand with shots made: passes");
    check(ledger.check(c, "s", e, 0x83BF0278u, 1, 0, 20, 1200) == "weapon_mismatch", "another weapon than in hand");
    e.previousWeapon = 0x83BF0278u;
    e.previousUntil = 1500;
    check(ledger.check(c, "s", e, 0x83BF0278u, 1, 0, 20, 1400).empty() && ledger.check(c, "s", e, 0x83BF0278u, 1, 0, 20, 1600) == "weapon_mismatch",
          "the previous weapon counts within freshMs of the change");
    // Shots: 3 made, 1 of slack.
    check(ledger.check(c, "s", e, 0x1B06D571u, 4, 0, 20, 1200).empty() && ledger.check(c, "s", e, 0x1B06D571u, 5, 0, 20, 1200) == "hit_without_shot",
          "no more hits than shots (+1 slack)");
    ledger.charge(c, "s", e, 0x1B06D571u, 3);
    check(ledger.chargedOf("s") == 3 && ledger.check(c, "s", e, 0x1B06D571u, 2, 0, 20, 1200) == "hit_without_shot" &&
              ledger.check(c, "s", e, 0x1B06D571u, 1, 0, 20, 1200).empty(),
          "accepted hits use their shots up");
    ledger.charge(c, "s", e, 0x1B06D571u, 8);
    check(ledger.chargedOf("s") == 3, "never charged past the shots made");
    // Pellets: a shotgun's one shot may land several hits.
    c.pellets[0xAAAA0001u] = 8;
    weapons::Evidence shotgun{true, 1000, 0xAAAA0001u, 0, 0, 1, WeaponState::drawn, 0};
    check(ledger.check(c, "g", shotgun, 0xAAAA0001u, 8, 0, 20, 1200).empty() && ledger.check(c, "g", shotgun, 0xAAAA0001u, 8 * 2 + 1, 0, 20, 1200) == "hit_without_shot",
          "pellets x shots (+1 slack shot)");
    ledger.charge(c, "g", shotgun, 0xAAAA0001u, 8);
    check(ledger.chargedOf("g") == 1, "eight pellet hits use one shot");
    // Aim cone: a fresh aiming state pointing away.
    weapons::Evidence aim{true, 1000, 0x1B06D571u, 0, 0, 10, WeaponState::drawn | WeaponState::aiming, 90.f};  // aims at +X
    check(ledger.check(c, "a", aim, 0x1B06D571u, 1, 20, 0, 1200).empty(), "victim along the aim: passes");
    check(ledger.check(c, "a", aim, 0x1B06D571u, 1, 0, 20, 1200) == "aim_cone", "victim 90 degrees off the aim");
    check(ledger.check(c, "a", aim, 0x1B06D571u, 1, 0, 20, 2500).empty(), "a stale aim is not judged");
    check(ledger.check(c, "a", aim, 0x1B06D571u, 1, 0, 1.5f, 1200).empty(), "point blank is not judged");
    // Old clients and "off".
    weapons::Evidence old{};
    check(ledger.check(c, "o", old, 0x12345678u, 8, 0, -20, 1200).empty(), "a client without the capability is judged as before");
    c.checks = weapons::CheckMode::off;
    check(ledger.check(c, "s", e, 0x83BF0278u, 8, 0, -20, 9999).empty(), "off checks nothing");
    ledger.forget("s");
    check(ledger.chargedOf("s") == 0, "forget");
}

// ---- client -------------------------------------------------------------------------------------------------------
larp::WeaponObservation record(std::uint64_t stamp, std::uint32_t shots = 0, std::uint32_t flags = WeaponState::drawn) {
    larp::WeaponObservation r;
    r.version = larp::WeaponObservation::currentVersion;
    r.pid = 77;
    r.interval = 3;
    r.epoch = 9;
    r.stamp = stamp;
    r.weapon = 0x1B06D571u;
    r.flags = flags;
    r.shots = shots;
    return r;
}
void reports() {
    const larp::WeaponReports::ToServer frame = [](float yaw, float dist, float &serverYaw, float &metres) {
        serverYaw = yaw + 10;  // a rotated frame
        metres = dist * 2;     // and scaled
        return true;
    };
    larp::WeaponReports r;
    check(!r.next(1000, frame), "nothing before a record");
    auto stale = record(100);
    r.take(stale, 77, 9, 3, 2000);
    check(!r.next(2000, frame), "a record older than a second is not taken");
    r.take(record(1000), 78, 9, 3, 1000);
    r.take(record(1000), 77, 8, 3, 1000);
    r.take(record(1000), 77, 9, 4, 1000);
    check(!r.next(1000, frame), "another process, epoch or interval is not taken");
    r.take(record(1000, 300), 77, 9, 3, 1000);
    auto s = r.next(1000, frame);
    check(s && s->has(WeaponState::drawn) && s->shots == 0 && s->weapon == 0x1B06D571u, "first: the counters start at 0 on the wire");
    r.take(record(1050, 305), 77, 9, 3, 1050);
    s = r.next(1050, frame);
    check(s && s->shots == 5, "shots as the game counted them");
    s = r.next(1100, frame);
    check(s && s->shots == 5, "drawn: on every intent");
    // Counter wrap on the wire.
    r.take(record(1150, 305 + 260), 77, 9, 3, 1150);
    s = r.next(1150, frame);
    check(s && s->shots == (5 + 260) % 256, "the wire counter wraps at 256");
    // A new epoch (the game module restarted): the wire goes on from where it was.
    auto restarted = record(1200, 2);
    restarted.epoch = 10;
    r.take(restarted, 77, 10, 3, 1200);
    s = r.next(1200, frame);
    check(s && s->shots == (5 + 260) % 256, "a new observation continues the wire counter (no burst, no reset)");
    restarted.shots = 4;
    restarted.stamp = 1250;
    r.take(restarted, 77, 10, 3, 1250);
    s = r.next(1250, frame);
    check(s && s->shots == (5 + 260 + 2) % 256, "and counts on from there");

    // Holstered and carried: once a second; a change at once.
    larp::WeaponReports h;
    auto carried = record(5000, 0, 0);
    h.take(carried, 77, 9, 3, 5000);
    check(h.next(5000, frame).has_value(), "the first state at once");
    check(!h.next(5050, frame) && !h.next(5900, frame), "unchanged and holstered: quiet");
    carried.stamp = 5950;
    h.take(carried, 77, 9, 3, 5950);
    check(h.next(6000, frame).has_value(), "once a second while carried");
    carried.flags = WeaponState::drawn;
    carried.stamp = 6050;
    h.take(carried, 77, 9, 3, 6050);
    check(h.next(6050, frame).has_value(), "a change at once");
    // Stale: one holstered state, then quiet.
    s = h.next(7200, frame);
    check(s && s->flags == 0 && s->weapon == 0x1B06D571u, "a record gone stale: shown holstered once");
    check(!h.next(7250, frame), "then nothing");

    // Aim: the frame conversion and the aimed-at player.
    larp::WeaponReports a;
    auto aiming = record(9000, 0, WeaponState::drawn | WeaponState::aiming);
    aiming.aimYawDeg = 80;
    aiming.aimPitchDeg = -5;
    aiming.aimDist = 12;
    a.take(aiming, 77, 9, 3, 9000);
    s = a.next(9000, frame);
    check(s && s->aimYaw == weapon::yawToWire(90) && s->aimPitch == weapon::pitchToWire(-5) && s->aimDistDm == 240, "aim in the server frame");
    check(a.aimCommand(9000).empty(), "no player aimed at: no command");
    aiming.aimEntity = 21;
    aiming.aimGeneration = 3;
    aiming.stamp = 9050;
    a.take(aiming, 77, 9, 3, 9050);
    s = a.next(9050, frame);
    check(s && s->has(WeaponState::aimsAtPlayer) && s->aimDistDm == 0 && s->valid(), "aimed at a player: the flag, no distance");
    check(a.aimCommand(9050) == "weapon-aim 21 3" && a.aimCommand(9060).empty(), "weapon-aim once per change");
    aiming.flags = WeaponState::drawn;
    aiming.stamp = 9100;
    a.take(aiming, 77, 9, 3, 9100);
    check(a.aimCommand(9150).empty() && a.aimCommand(9300) == "weapon-aim 0 0", "the aim's end, at most every 250 ms");
}

/// Replicas: keep and replace the state by tick, teleport and a new replica rebase, leave clears.
class WeaponRecorder final : public MarkerAdapter {
  public:
    struct Call { Handle h; WeaponState w; bool rebase; };
    std::vector<Call> calls;
    void presentWeapon(Handle h, const WeaponState &w, bool rebase) override { calls.push_back({h, w, rebase}); }
};
void replicas() {
    WeaponRecorder a;
    a.start();
    Replicas r(a, 1);
    Message m{Kind::enter};
    m.session = 1;
    m.entity = 5;
    m.generation = 1;
    m.hasWeapon = true;
    m.weapon = pistol(WeaponState::drawn, 10);
    r.apply(m);
    check(a.calls.size() == 1 && a.calls[0].rebase && a.calls[0].w.shots == 10, "enter: the state as a baseline");
    m.kind = Kind::pose;
    m.tick = 2;
    m.weapon.shots = 12;
    r.apply(m);
    check(a.calls.size() == 2 && !a.calls[1].rebase && a.calls[1].w.shots == 12 && r.visible().at(5).weapon.shots == 12, "a newer pose replaces it");
    m.tick = 1;
    m.weapon.shots = 99;
    r.apply(m);
    check(a.calls.size() == 2 && r.visible().at(5).weapon.shots == 12, "an older pose is ignored");
    m.tick = 3;
    m.hasWeapon = false;
    r.apply(m);
    check(a.calls.size() == 2 && r.visible().at(5).hasWeapon && r.visible().at(5).weapon.shots == 12, "a pose without the tag keeps the last state");
    m.tick = 4;
    m.teleport = 1;
    r.apply(m);
    check(a.calls.size() == 3 && a.calls[2].rebase, "a teleport rebases the counters");
    m.teleport = 0;
    m.kind = Kind::leaveScope;
    r.apply(m);
    check(!r.visible().contains(5), "leaving clears the replica and its state");
    // A replica entered before the world was there gets its state when it is created.
    a.loseWorld();
    m.kind = Kind::enter;
    m.generation = 2;
    m.tick = 5;
    m.hasWeapon = true;
    m.weapon = pistol(WeaponState::drawn, 40);
    r.apply(m);
    const auto before = a.calls.size();
    a.loadWorld();
    r.render(5);
    check(a.calls.size() == before + 1 && a.calls.back().rebase && a.calls.back().w.shots == 40, "a replica created later starts from the last state");
}

// ---- viewer game module -------------------------------------------------------------------------------------------
struct Viewer {
    larp::RemoteWeaponPlan plan;
    larp::LoadoutCache cache;
    larp::WeaponFrame f{1000, 0xAB, true, true, -1, 1, 0x1B06D571u, WeaponState::drawn, 0, 0, false};
    larp::WeaponActions step(int carried = -1) {
        f.carried = plan.wantsCarried() ? carried : -1;
        auto a = plan.step(f, cache);
        if (const int l = plan.takeLearned(); l >= 0) cache.learned(f.weapon, l);
        return a;
    }
};
void planner() {
    // Give: checked first, then each loadout for a second, then a back-off; the loadout that worked is learned.
    Viewer v;
    auto a = v.step();
    check(a.giveLoadout < 0 && v.plan.wantsCarried(), "a new weapon: is it carried already?");
    a = v.step(0);
    check(a.giveLoadout < 0, "not carried: the give comes next frame");
    a = v.step();
    check(a.giveLoadout == 0 && a.holster && !a.equip, "the first loadout; the hand is unknown after a give: holstered until carried");
    a = v.step(0);
    check(a.giveLoadout < 0 && !a.holster && !a.equip, "checked for a second");
    v.f.now += 1000;
    a = v.step(0);
    check(a.giveLoadout < 0, "not carried after a second: next loadout next frame");
    a = v.step();
    check(a.giveLoadout == 1, "the second loadout");
    a = v.step(1);
    check(a.equip == 0x1B06D571u, "carried and drawn: put in hand");
    check(v.cache.knows(0x1B06D571u) && v.cache.order(0x1B06D571u)[0] == 1 && v.cache.order(0x1B06D571u)[1] == 0, "the loadout is learned and tried first");
    // Back-off when no loadout gives it.
    Viewer none;
    none.f.weapon = 0x0BADF00Du;
    (void)none.step(0);
    int gives = 0, failures = 0;
    for (int i = 0; i < 60; ++i) {
        a = none.step(0);
        if (a.giveLoadout >= 0) ++gives;
        if (a.giveFailed) ++failures;
        none.f.now += 500;
    }
    check(gives >= 4 && failures >= 1, "every loadout is tried, then it fails");
    Viewer backoff;
    backoff.f.weapon = 0x0BADF00Du;
    while (!backoff.step(0).giveFailed) backoff.f.now += 500;
    const auto failedAt = backoff.f.now;
    gives = 0;
    while (backoff.f.now + 100 < failedAt + larp::RemoteWeaponPlan::firstBackoffMs) {
        backoff.f.now += 100;
        if (backoff.step(0).giveLoadout >= 0) ++gives;
    }
    check(gives == 0, "it backs off before trying again");
    backoff.f.now = failedAt + larp::RemoteWeaponPlan::firstBackoffMs;
    check(backoff.step(0).giveLoadout >= 0, "then tries again");

    // Equip on change, holster on holster.
    Viewer e;
    (void)e.step(1);
    a = e.step(1);
    check(e.plan.inHand() == 0x1B06D571u, "carried already: in hand without a give");
    e.f.flags = 0;
    a = e.step();
    check(a.holster && e.plan.inHand() == 0, "holstered");
    e.f.flags = WeaponState::drawn;
    e.f.weapon = 0x83BF0278u;
    a = e.step();
    check(!a.equip, "a new weapon waits for its check");
    a = e.step(1);
    check(a.equip == 0x83BF0278u, "a swap puts the new weapon in hand");

    // Aim: start, retarget at most every 250 ms, 200 ms hysteresis, the hold.
    e.f.flags = WeaponState::drawn | WeaponState::aiming;
    a = e.step();
    check(a.aim == larp::WeaponActions::Aim::start && a.hold, "aim starts and holds the replica");
    e.f.aimMoved = true;
    e.f.now += 100;
    check(e.step().aim == larp::WeaponActions::Aim::none, "no retarget within 250 ms");
    e.f.now += 200;
    check(e.step().aim == larp::WeaponActions::Aim::retarget, "retarget after 250 ms when it moved");
    e.f.flags = WeaponState::drawn;
    e.f.now += 10;
    a = e.step();
    check(a.aim == larp::WeaponActions::Aim::none && a.hold, "aim ended: held for the hysteresis");
    e.f.now += 150;
    check(e.step().hold, "still within 200 ms");
    e.f.now += 60;
    a = e.step();
    check(a.aim == larp::WeaponActions::Aim::stop && !a.hold, "after 200 ms: the travel task comes back");
    e.f.flags = WeaponState::drawn | WeaponState::aiming;
    (void)e.step();
    e.f.flags = WeaponState::drawn | WeaponState::aiming;
    e.f.now += 50;
    check(e.step().hold, "aiming again");

    // Fire: the counter step, at most 3 a frame, only in hand.
    e.f.shots = 2;
    a = e.step();
    check(a.fire == 2, "two new shots: two cosmetic shots");
    e.f.shots = 10;
    a = e.step();
    check(a.fire == 3, "at most 3 a frame");
    a = e.step();
    check(a.fire == 0, "a counter seen is not fired again");
    e.f.shots = 3;  // 10 -> 3: a step of 249 = a reset
    check(e.step().fire == 0, "a reset is no shots");
    e.f.reloads = 1;
    check(e.step().reload, "a reload");
    check(!e.step().reload, "once");
    e.f.flags = 0;
    (void)e.step();
    e.f.shots = 5;
    a = e.step();
    check(a.fire == 0 && a.dropped == 2, "no fire unless drawn (holstered shots are dropped)");
    e.f.flags = WeaponState::drawn;
    (void)e.step();
    e.f.epoch = 2;
    e.f.shots = 200;
    check(e.step().fire == 0, "a new baseline epoch shows no old shots");

    // Reset on a vehicle, death and lease loss.
    e.f.flags = WeaponState::drawn | WeaponState::aiming;
    (void)e.step();
    e.f.onFoot = false;
    a = e.step();
    check(a.reset && !a.hold && e.plan.inHand() == 0, "a vehicle: holstered, aim ended");
    e.f.shots = 220;  // shots in the vehicle: not shown (v1), and not replayed later
    a = e.step();
    check(a.fire == 0 && !a.hold, "nothing in the vehicle");
    e.f.onFoot = true;
    a = e.step();
    check(a.equip == 0x83BF0278u && a.giveLoadout < 0 && a.fire == 0, "out of the vehicle: back in hand without a new give, a new baseline");
    e.f.alive = false;
    a = e.step();
    check(a.reset, "death resets");
    e.f.alive = true;
    a = e.step();
    check(e.plan.wantsCarried(), "after death the weapon is checked again");
    (void)e.step(1);
    (void)e.step(1);
    e.f.ped = 0xCD;
    a = e.step();
    check(a.reset && e.plan.inHand() == 0 && e.plan.wantsCarried(), "a new ped (the lease was lost and made again): from the start");
    e.f.ped = 0;
    a = e.step();
    check(!e.step().hold, "no ped: nothing");

    larp::RemoteWeaponsV1 view{};
    view.count = 1;
    view.epoch = 7;
    view.interval = 2;
    view.stamp = 500;
    auto &slot = view.slots[0];
    slot.entity = 17;
    slot.generation = 3;
    slot.shots = 9;
    check(!view.combatVisible(17, 3), "old shot count alone does not skip dressing");
    for (auto flag : {WeaponState::drawn, WeaponState::aiming, WeaponState::melee}) {
        slot.flags = flag;
        check(view.combatVisible(17, 3) && !view.combatVisible(17, 4) && !view.combatVisible(16, 3),
              "combat visibility is scoped to the current player generation");
    }
    check(view.validFor(7, 2, 600) && !view.validFor(7, 3, 600) && !view.validFor(7, 2, 2501) &&
          !view.validFor(8, 2, 600), "reject stale combat snapshots");
    // The gate.
    larp::WeaponGate gate;
    gate.hold(9);
    gate.hold(9);
    check(gate.holds(9) && !gate.holds(10) && gate.heldCount == 1 && !gate.holds(0), "the gate");
    gate.clear();
    check(!gate.holds(9), "cleared every frame");
    check(larp::weaponJoaat("loadout") == larp::weaponJoaat("LOADOUT"), "joaat is case-blind");
}

/// The local player is never hurt by a replica's cosmetic shot (WEAPONS.md section 2 item 6).
void damageGuard() {
    using larp::FireMode;
    check(larp::chooseFireMode(false, true, true) == FireMode::blank, "without confirmed immunity: never a real discharge");
    check(larp::chooseFireMode(true, true, true) == FireMode::weapon, "with immunity: the weapon's own fire");
    check(larp::chooseFireMode(false, false, true) == FireMode::none, "no blank native and no immunity: no shot at all");
    larp::ReplicaDamageGuard g;
    check(g.frame(800, true, 100) == -1, "inactive: nothing is touched");
    g.fired(1000);
    check(g.frame(800, false, 1000) == -1, "the health before");
    check(g.frame(760, true, 1016) == 800 && g.undone() == 1, "a drop the game blames on a replica is written back");
    check(g.frame(800, false, 1033) == -1, "back where it was");
    check(g.frame(700, false, 1050) == -1, "a drop blamed on anyone else (an NPC, the server's own damage) is left alone");
    check(g.frame(650, true, 1066) == 700, "the next replica drop goes back to the latest health, not the first");
    check(g.frame(500, true, 2600) == -1, "after the window nothing is touched");
}
}  // namespace

int main(int argc, char **argv) try {
    if (argc != 2) return 2;
    const std::map<std::string, void (*)()> suites = {
        {"codec", codec},       {"quantise", quantise}, {"counters", counters},   {"rules", rules},
        {"forwarding", forwarding}, {"cross-check", crossCheck}, {"reports", reports}, {"replicas", replicas},
        {"planner", planner},   {"damage-guard", damageGuard},
    };
    suites.at(argv[1])();
    std::cout << "passed " << argv[1] << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
