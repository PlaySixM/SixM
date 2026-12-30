// Smooth sync steps 5-10: tag 11 and pose batches
// (protocol/codec.cpp), the server's player samples (server/world.cpp World::sample), per-viewer interest and send rates
// (World::observe options, server/entity_registry.hpp Scheduler::pickDue), the viewer's curve through velocities
// (client/replicas.cpp), the game's per-frame velocity (adapters/larp/motion_estimate.hpp), and a bandwidth/CPU bench of
// 32 players (old records and rates against the new ones). Pure logic, every platform.
#include "adapters/larp/motion_estimate.hpp"
#include "adapters/mock/marker.hpp"
#include "client/replicas.hpp"
#include "client/render_clock.hpp"
#include "protocol/codec.hpp"
#include "server/entity_registry.hpp"
#include "server/vehicle_world.hpp"
#include "server/world.hpp"
#include <chrono>
#include <cstdio>
#include <functional>
#include <iostream>
#include <map>
#include <random>
#include <set>
#include <string>

using namespace sixm;

namespace {
void check(bool ok, const std::string &what) {
    if (!ok) throw std::runtime_error(what);
}
std::string hex(const Bytes &b) {
    std::string out;
    char two[3];
    for (const auto c : b) {
        std::snprintf(two, sizeof two, "%02x", unsigned(c));
        out += two;
    }
    return out;
}
Message sampleIntent(Id sequence, Id stamp, Pose at, Velocity v) {
    Message m{Kind::intent};
    m.session = 1;
    m.entity = 3;
    m.grant = 1;
    m.sequence = sequence;
    m.stamp = stamp;
    m.frameId = 17;
    m.frameEpoch = 99;
    m.motion = {v.x / 10, v.y / 10, at.heading, v.z / 10};
    m.hasPlayerSample = true;
    m.playerSample = {at, v};
    return m;
}

// ---- codec: tag 11 and pose batches, golden bytes, bounds -------------------------------------------------------------
void codec() {
    // Tag 11 on an intent: 28 bytes after the spatial tag; round trip.
    auto m = sampleIntent(5, 1000, {1.5f, -2.f, 90.f, 3.f}, {4.f, 0.f, -1.f});
    const auto bytes = encode(m);
    const auto back = decode(bytes);
    check(back.hasPlayerSample && back.playerSample.pose.x == 1.5f && back.playerSample.pose.heading == 90.f &&
          back.playerSample.velocity.x == 4.f && back.playerSample.velocity.z == -1.f, "tag 11 intent round trip");
    // Golden: kind 8, then session..heading (8x5 + 4x3), tag 1 (20 bytes), tag 11 (28 bytes).
    const std::string golden = "08" "0100000000000000" "0300000000000000" "0100000000000000" "0500000000000000" "e803000000000000"
                               "cdcccc3e" "00000000" "0000b442"
                               "01" "1400" "1100000000000000" "6300000000000000" "cdccccbd"
                               "0b" "1c00" "0000c03f" "000000c0" "00004040" "0000b442" "00008040" "00000000" "000080bf";
    check(hex(bytes) == golden, "tag 11 intent golden bytes: " + hex(bytes));
    // Tag 11 on a pose: velocity only (12 bytes), skippable by a reader that does not know it (one TLV).
    Message pose{Kind::pose};
    pose.session = 1; pose.entity = 4; pose.generation = 2; pose.tick = 40; pose.position = {10, 20, 45, 1};
    pose.frameId = 17; pose.frameEpoch = 99;
    pose.hasPlayerSample = true;
    pose.playerSample.velocity = {3.f, 4.f, 0.f};
    const auto pb = encode(pose);
    const auto tlv = pb.size() - 15;
    check(pb[tlv] == playerSampleTag && pb[tlv + 1] == 12 && pb[tlv + 2] == 0, "tag 11 on a pose is one 12-byte TLV at the end");
    const auto pd = decode(pb);
    check(pd.hasPlayerSample && pd.playerSample.velocity.y == 4.f, "tag 11 pose round trip");
    // Bounds: not on other kinds, not without the frame, not non-finite, not twice, not the wrong length.
    auto noFrame = m;
    noFrame.frameId = noFrame.frameEpoch = 0;
    bool threw = false;
    try { encode(noFrame); } catch (const ProtocolError &) { threw = true; }
    check(threw, "tag 11 needs the spatial frame");
    auto bad = m;
    bad.playerSample.velocity.x = std::numeric_limits<float>::quiet_NaN();
    threw = false;
    try { encode(bad); } catch (const ProtocolError &) { threw = true; }
    check(threw, "a non-finite sample is refused");
    auto twice = bytes;
    twice.append(bytes.end() - 31, bytes.end());
    threw = false;
    try { decode(twice); } catch (const ProtocolError &) { threw = true; }
    check(threw, "a duplicate tag 11 is refused");
    auto shortTag = pb;
    shortTag[tlv + 1] = 8;
    shortTag.resize(shortTag.size() - 4);
    threw = false;
    try { decode(shortTag); } catch (const ProtocolError &) { threw = true; }
    check(threw, "a tag 11 of the wrong size is refused");

    // Pose batch: a player and a vehicle entry; golden bytes and quantisation.
    Message batch{Kind::poseBatch};
    batch.session = 7;
    batch.tick = 1234;
    BatchPose a;
    a.entity = 9; a.generation = 3; a.pose = {100.5f, -20.25f, 90.f, 30.f}; a.velocity = {1.23f, -4.56f, 0.f};
    BatchPose c;
    c.entity = 12; c.generation = 1; c.flags = batchVehicle | batchTeleport; c.pose = {0, 0, -179.99f, 500};
    c.velocity = {200.f, 0, -10.f}; c.pitch = 45.f; c.roll = -90.f; c.yawRate = 30.f;
    batch.batch = {a, c};
    const auto bb = encode(batch);
    check(bb.size() == 1 + 8 + 4 + 2 + batchPoseBytes + batchVehicleBytes, "batch size: 15 + 26 + 32 bytes");
    const std::string batchGolden = "2c" "0700000000000000" "d2040000" "0200"
                                    "09000000" "03" "00" "0000c942" "0000a2c1" "0000f041" "0040" "7b00" "38fe" "0000"
                                    "0c000000" "01" "03" "00000000" "00000000" "0000fa43" "0280" "204e" "0000" "18fc"
                                    "0020" "00c0" "b004";
    check(hex(bb) == batchGolden, "pose batch golden bytes: " + hex(bb));
    const auto bd = decode(bb);
    check(bd.kind == Kind::poseBatch && bd.session == 7 && bd.tick == 1234 && bd.batch.size() == 2, "batch decodes");
    const auto &p0 = bd.batch[0], &p1 = bd.batch[1];
    check(p0.entity == 9 && p0.generation == 3 && p0.flags == 0 && p0.pose.x == 100.5f && std::abs(p0.pose.heading - 90.f) < .01f &&
          std::abs(p0.velocity.x - 1.23f) < .006f && std::abs(p0.velocity.y + 4.56f) < .006f, "player entry quantised within 1 cm/s, 0.0055 degrees");
    check(p1.flags == (batchVehicle | batchTeleport) && std::abs(p1.pitch - 45.f) < .01f && std::abs(p1.roll + 90.f) < .01f &&
          std::abs(p1.yawRate - 30.f) < .03f && std::abs(std::remainder(p1.pose.heading + 179.99f, 360.f)) < .01f && p1.velocity.x == 200.f,
          "vehicle entry: attitude, yaw rate, heading across 180");
    check(batchable(9, {326.f, 0, 0}) && !batchable(9, {328.f, 0, 0}) && !batchable(Id(1) << 32, {}), "batchable: speed and entity range");
    // Fuzz: every truncation and random byte flips either decode or throw ProtocolError, never anything else.
    std::mt19937 rng(7);
    for (std::size_t cut = 1; cut < bb.size(); ++cut) {
        try { decode(bb.substr(0, cut)); } catch (const ProtocolError &) {}
    }
    for (int i = 0; i < 20000; ++i) {
        auto f = bb;
        for (int k = 0; k < 3; ++k) f[1 + rng() % (f.size() - 1)] = static_cast<unsigned char>(rng());
        try { decode(f); } catch (const ProtocolError &) {}
    }
    Message empty{Kind::poseBatch};
    empty.session = 1;
    threw = false;
    try { encode(empty); } catch (const ProtocolError &) { threw = true; }
    check(threw, "an empty batch is not sent");
    auto huge = bb;
    huge[13] = 0xFF; huge[14] = 0xFF;
    threw = false;
    try { decode(huge); } catch (const ProtocolError &) { threw = true; }
    check(threw, "a batch count over maxBatchPoses is refused");
}

// ---- World::sample: the game's position within the speed envelope -----------------------------------------------------
void worldSample() {
    World w(20, {0, 0, 0, 0});
    const auto g = w.reserve();
    w.join(g);
    auto intentFor = [&](Id seq, Id stamp, Pose at, Velocity v) {
        auto m = sampleIntent(seq, stamp, at, v);
        m.session = g.session; m.entity = g.entity; m.grant = g.version;
        return m;
    };
    const float limit = 60.f;
    // First sample: within a quarter second of travel + 2 m of the marker.
    check(w.sample(g, intentFor(1, 1000, {5, 0, 90, 0}, {5, 0, 0}), limit, 10000) == SampleVerdict::accepted, "first sample near the marker");
    auto &e = w.markers.at(g.entity);
    check(e.pose.x == 5 && e.velocity.x == 5 && e.sampled, "the marker is where the game has it");
    // At 15 FPS the client can poll input twice per frame. The second poll
    // has no fresh sample. It must not undo the first poll's position.
    {
        World low(20, {});
        const auto actor = low.reserve();
        low.join(actor);
        auto frame = sampleIntent(1, 100, {.25f, 0, 0, 0}, {5, 0, 0});
        frame.session = actor.session; frame.entity = actor.entity; frame.grant = actor.version;
        check(low.sample(actor, frame, 10, 100) == SampleVerdict::accepted, "first low FPS sample");
        Message poll{Kind::intent};
        poll.session = actor.session; poll.entity = actor.entity; poll.grant = actor.version;
        poll.sequence = 2; poll.stamp = 133;
        auto &marker = low.markers.at(actor.entity);
        check(low.intent(actor, poll) && marker.sampled && marker.sampleBase, "interleaved poll keeps the fresh sample");
        low.step();
        check(marker.pose.x == .25f && low.velocityOf(marker).x == 5, "an empty poll cannot stop a sprint");
        poll.sequence++; poll.stamp += 33; poll.jump = 1;
        check(low.intent(actor, poll) && marker.lastJumpTick == low.tick && !low.intent(actor, poll),
              "between-frame jump and duplicate rejection survive");
        frame.sequence = 4; frame.stamp = 167; frame.playerSample.pose.x = 4;
        check(low.sample(actor, frame, 10, 167) == SampleVerdict::clamped, "a poll cannot reset the movement envelope");
    }
    // 33 ms later at 5 m/s: accepted exactly.
    check(w.sample(g, intentFor(2, 1033, {5.165f, 0, 90, 0}, {5, 0, 0}), limit, 10033) == SampleVerdict::accepted, "a walk accepted");
    check(std::abs(e.pose.x - 5.165f) < 1e-4f, "taken as is, not integrated");
    // Stale sequence / stamp / grant / session: refused, nothing changes.
    check(w.sample(g, intentFor(2, 1066, {6, 0, 90, 0}, {}), limit, 10066) == SampleVerdict::refused, "an old sequence is refused");
    check(w.sample(g, intentFor(3, 1000, {6, 0, 90, 0}, {}), limit, 10066) == SampleVerdict::refused, "a stamp going back is refused");
    auto otherGrant = intentFor(4, 1066, {6, 0, 90, 0}, {});
    otherGrant.grant = 9;
    check(w.sample(g, otherGrant, limit, 10066) == SampleVerdict::refused && e.pose.x == 5.165f, "another grant is refused");
    // A little further than the envelope (a car over the limit): moved toward it by the envelope.
    const float reach = limit * .067f + World::sampleSlackM;
    const auto v = w.sample(g, intentFor(5, 1100, {5.165f + reach + 3, 0, 90, 0}, {0, 0, 0}), limit, 10100);
    check(v == SampleVerdict::clamped && std::abs(e.pose.x - (5.165f + reach)) < .01f, "a little over the envelope: moved by the envelope");
    // A teleport-sized jump: held where it was, standing (the relocation takes it), not flown across the map.
    const float held = e.pose.x;
    check(w.sample(g, intentFor(6, 1133, {held + 500, 0, 90, 0}, {9, 0, 0}), limit, 10133) == SampleVerdict::clamped &&
          e.pose.x == held && e.velocity.x == 0, "a teleport-sized jump holds the marker");
    check(w.sample(g, intentFor(7, 1166, {held + 501, 0, 90, 0}, {9, 0, 0}), limit, 10166) == SampleVerdict::clamped && e.pose.x == held,
          "and keeps holding while the client walks on over there (until the relocation)");
    check(w.sample(g, intentFor(8, 1199, {held + 1, 0, 90, 0}, {}), limit, 10199) == SampleVerdict::accepted && e.pose.x == held + 1,
          "a jump back into reach ends the hold");
    // The end of a teleport: a menu holds the player 28 m over the place until the ground has loaded (0.2.49).
    {
        World sky(30, {});
        const auto me = sky.reserve();
        sky.join(me);
        auto &m = sky.markers.at(me.entity);
        Id n = 0;
        const auto at = [&](Id t, float px, float z) {
            auto s = sampleIntent(++n, t, {px, 0, 0, z}, {});
            s.session = me.session, s.entity = me.entity, s.grant = me.version;
            return sky.sample(me, s, limit, t + 9000);
        };
        at(1000, 0, 11.6f);
        sky.step();
        check(at(1033, 3000, 40) == SampleVerdict::clamped && m.pose.x == 0, "far away: held until the relocation");
        sky.relocate(me, {3000, 0, 0, 40});
        for (int i = 0; i < 60; ++i) sky.step();
        check(at(3100, 3000.2f, 40) == SampleVerdict::accepted, "over the place");
        const auto down = at(3133, 3000.4f, 11.6f);
        check(down == SampleVerdict::accepted && m.pose.z == 11.6f && m.relocatedTick == sky.tick + 1,
              "it comes down: the marker stands there at once, as a teleport (" + std::to_string(int(down)) + ", " + std::to_string(m.pose.z) + ")");
        check(at(3166, 3000.4f, 40) == SampleVerdict::accepted && at(3200, 3040, 11.6f) == SampleVerdict::clamped && m.pose.z == 40,
              "another height too, but not one somewhere else");
        sky.relocate(me, {3000, 0, 0, 40});
        for (int i = 0; i < 13 * 30; ++i) sky.step();
        at(16000, 3000, 40);
        check(at(16033, 3000, 11.6f) == SampleVerdict::clamped && m.pose.z == 40, "long after a teleport it is a jump like any other");
    }
    // Sustained: samples each 2 m further than the speed allows gain only the slack's refill (2 m/s), not 2 m each.
    float x = e.pose.x;
    const float start = x;
    Id stamp = 1199, nowMs = 10199;  // the client's clock is the server's - 9000
    for (int i = 0; i < 30; ++i) {
        stamp += 33; nowMs += 33; x += limit * .033f + 2.f;
        w.sample(g, intentFor(Id(20 + i), stamp, {x, 0, 90, 0}, {}), limit, nowMs);
    }
    check(e.pose.x - start > limit * .95f && e.pose.x - start < limit * .99f + World::sampleSlackM + 2.f * 1.f + .5f, "no faster than the limit plus 2 m/s over a second (and the 2 m slack once): " + std::to_string(e.pose.x - start));
    // Stamps cannot buy reach: a client claiming 10 s passed (the server saw 100 ms) gets about the server's time: 150 ms
    // (100 ms, the 50 ms leeway, 1% drift), and the slack the last clamp used up refills at 2 m/s.
    const float before = e.pose.x;
    stamp += 10000; nowMs += 100;
    w.sample(g, intentFor(50, stamp, {x + 20, 0, 90, 0}, {}), limit, nowMs);  // 20 m on from its last report
    check(e.pose.x - before > limit * .145f && e.pose.x - before < limit * .155f + .4f, "client stamps are bounded by the server's clock: " + std::to_string(e.pose.x - before));
    // A velocity over the limit is scaled to it.
    const auto fastVerdict = w.sample(g, intentFor(60, stamp + 33, {e.pose.x, 0, 90, 0}, {400, 0, 0}), limit, nowMs + 33);
    check(fastVerdict != SampleVerdict::refused && std::abs(e.velocity.x - limit) < 1e-3f,
          "velocity clamped to the granted speed: " + std::to_string(int(fastVerdict)) + " " + std::to_string(e.velocity.x));
    // Reckoning: the tick a sample came on draws it where it was taken; then carried at most 100 ms, then held.
    w.sample(g, intentFor(61, stamp + 66, {e.pose.x, 0, 90, 0}, {10, 0, 0}), limit, nowMs + 66);
    const float x0 = e.pose.x;
    w.step();
    check(std::abs(e.pose.x - x0) < 1e-4f && e.speedMps == 10, "the first tick after a sample: where it was taken");
    w.step();
    check(std::abs(e.pose.x - (x0 + .5f)) < 1e-3f, "one tick (50 ms) of dead reckoning");
    for (int i = 0; i < 6; ++i) w.step();
    check(std::abs(e.pose.x - (x0 + 1.f)) < 1e-3f && e.speedMps == 0, "held after 100 ms: no runaway");
    check(w.velocityOf(e).x == 0, "a stale sample is sent as standing");
    // Intents again (the client's game module lost its per-frame reading): integrated as before.
    Message in{Kind::intent};
    in.session = g.session; in.entity = g.entity; in.grant = g.version; in.sequence = 70; in.stamp = stamp + 100; in.motion = {.5f, 0, 90, 0};
    check(w.intent(g, in) && !e.sampled, "an intent switches the marker back to integration");
    const float x1 = e.pose.x;
    w.step();
    check(std::abs(e.pose.x - (x1 + .25f)) < 1e-4f && std::abs(w.velocityOf(e).x - 5) < 1e-4f, "integrated, velocity from the intent");
    // A relocation resets the baseline: the next sample is measured from there.
    check(w.relocate(g, {1000, 1000, 0, 0}), "relocated");
    check(w.sample(g, intentFor(71, stamp + 200, {1001, 1000, 0, 0}, {}), limit, nowMs + 200) == SampleVerdict::accepted,
          "after a relocation: from there");
    // Riders: pinned to the car with its velocity.
    w.pin(e, {50, 50, 0, 10}, {20, 0, 0});
    check(e.pose.x == 50 && w.velocityOf(e).x == 20, "a rider rides with its car's velocity");
}

// ---- World::observe options: interest radius, nearest 31, chosen poses --------------------------------------------------
void observeOptions() {
    World w(20);
    const auto viewer = w.reserve();
    w.join(viewer);
    std::vector<Grant> others;
    for (int i = 0; i < 40; ++i) {
        const auto g = w.reserve();
        w.join(g, Pose{float(5 + 4 * i), 0, 0, 0});  // 5 .. 161 m
        others.push_back(g);
    }
    View legacy;
    std::size_t entered = 0;
    for (const auto &m : w.observe(viewer, legacy, true)) entered += m.kind == Kind::enter;
    check(entered == 1 + 12, "legacy: 50 m (self and 12 others)");
    View v;
    ObserveOptions o;
    o.enterM = 150; o.leaveM = 175; o.maxOthers = 31;
    std::set<Id> chosen{others[0].entity};
    o.chosen = &chosen;
    entered = 0;
    for (const auto &m : w.observe(viewer, v, false, 0, nullptr, &o)) entered += m.kind == Kind::enter;
    check(entered == 1 + 31 && v.visible.size() == 32, "150 m, capped at the nearest 31 others");
    check(!v.visible.contains(others[31].entity) && v.visible.contains(others[30].entity), "the cap keeps the nearest");
    std::set<Id> posed;
    for (const auto &m : w.observe(viewer, v, true, 16, nullptr, &o))
        if (m.kind == Kind::pose) posed.insert(m.entity);
    check(posed == chosen, "only the chosen get a pose (the snapshot rule is not used)");
    auto &shooter = w.markers.at(others[31].entity);
    const auto generation = v.visible.at(others[30].entity);
    shooter.pose.x = 124.9f;
    for (int i = 0; i < 100; ++i) {
        shooter.pose.x = i % 2 ? 125.1f : 124.9f;
        w.observe(viewer, v, false, 0, nullptr, &o);
        check(v.visible.at(others[30].entity) == generation, "slot boundary jitter keeps generation");
    }
    shooter.pose.x = 140.f;
    shooter.weapon.seen = true;
    shooter.weapon.aimTarget = viewer.entity;
    shooter.weapon.shown.flags = WeaponState::aiming;
    shooter.weapon.aimMs = o.nowMs = 100;
    w.observe(viewer, v, false, 0, nullptr, &o);
    check(v.visible.contains(others[31].entity) && v.visible.size() == 32, "aiming attacker gets a slot");
    o.nowMs = 1101;
    w.observe(viewer, v, false, 0, nullptr, &o);
    check(!v.visible.contains(others[31].entity), "stale aim loses priority");
    shooter.weapon.aimMs = o.nowMs;
    shooter.instance = "elsewhere";
    w.observe(viewer, v, false, 0, nullptr, &o);
    check(!v.visible.contains(others[31].entity), "aim cannot bypass instance isolation");
    shooter.instance.clear();
    shooter.held = true;
    check(!o.threatenedBy(shooter, viewer.entity), "held shooters cannot reserve a threat slot");
    shooter.held = false;
    shooter.pose.x = 300;
    w.observe(viewer, v, false, 0, nullptr, &o);
    check(!v.visible.contains(others[31].entity), "aim cannot bypass interest distance");
    // The shooter retained us across the enter boundary, but we had no free slot until now.
    // Return visibility must work both with and without the crowded-view preselection.
    shooter.pose.x = 160.f;
    for (const size_t cap : {size_t(31), size_t(64)}) {
        ObserveOptions edge = o;
        edge.maxOthers = cap;
        View target;
        edge.nowMs += 1001;
        w.observe(viewer, target, false, 0, nullptr, &edge);
        check(!target.visible.contains(others[31].entity), "expired aim cannot extend entry");
        shooter.weapon.aimMs = edge.nowMs;
        View spectator;
        spectator.focus = others.front().entity;
        w.observe(viewer, spectator, false, 0, nullptr, &edge);
        check(!spectator.visible.contains(others[31].entity), "aim does not extend spectated range");
        w.observe(viewer, target, false, 0, nullptr, &edge);
        check(target.visible.contains(others[31].entity), "return visibility inside the shooter's retention range");
        shooter.pose.x = 176.f;
        w.observe(viewer, target, false, 0, nullptr, &edge);
        check(!target.visible.contains(others[31].entity), "active shooter still leaves past outer radius");
        shooter.pose.x = 160.f;
        shooter.weapon.aimMs = o.nowMs;
    }
    shooter.pose.x = 140;
    {
        ObserveOptions crowded = o;
        crowded.maxOthers = 1;
        std::set<Id> riders{others.back().entity};
        crowded.coRiders = &riders;
        View seat;
        w.observe(viewer, seat, false, 0, &riders, &crowded);
        check(seat.visible.contains(others.back().entity) && seat.visible.size() == 2,
              "driver stays visible even when threatened at the replica cap");
    }
    shooter.weapon = {};
    // A nearer player arriving pushes the farthest out of the cap.
    w.markers.at(others[39].entity).pose.x = 1;
    std::size_t left = 0, came = 0;
    bool leftFirst = false;
    for (const auto &m : w.observe(viewer, v, false, 0, nullptr, &o)) {
        left += m.kind == Kind::leaveScope;
        if (m.kind == Kind::enter && m.entity == others[39].entity) came = 1, leftFirst = left == 1;
    }
    check(left == 1 && came == 1 && leftFirst && !v.visible.contains(others[30].entity),
          "a nearer player replaces the farthest, the leave first (never 32 others at once)");
}

// ---- Scheduler::pickDue: rates by distance and speed, budget, no starvation ---------------------------------------------
void scheduler() {
    using world::Kind;
    using world::Scheduler;
    Scheduler s;
    const Scheduler::Rates rates;
    check(Scheduler::intervalTicks(rates, 30, 1, false, 30) == 1 && Scheduler::intervalTicks(rates, 100, 1, false, 30) == 2 &&
          Scheduler::intervalTicks(rates, 300, 1, false, 30) == 3 && Scheduler::intervalTicks(rates, 600, 1, false, 30) == 6,
          "30 Hz: near every tick, 60-150 m every 2nd, 150-400 m 10 Hz, beyond 5 Hz");
    check(Scheduler::intervalTicks(rates, 600, 20, false, 30) == 1 && Scheduler::intervalTicks(rates, 2000, 1, true, 30) == 1,
          "fast or airborne: every tick at any distance");
    check(Scheduler::intervalTicks(rates, 300, 1, false, 20) == 2 && Scheduler::intervalTicks(rates, 600, 1, false, 20) == 4, "20 Hz: 10 and 5 Hz");
    // Four moving entities at the four distances, 60 ticks at 30 Hz with a roomy budget: counts follow the rates.
    std::map<world::EntityId, int> sent;
    for (std::uint64_t tick = 1; tick <= 60; ++tick) {
        std::vector<Scheduler::Candidate> c = {{1, Kind::playerPed, 20, 3, tick}, {2, Kind::playerPed, 100, 3, tick},
                                               {3, Kind::playerVehicle, 300, 10, tick}, {4, Kind::playerVehicle, 900, 10, tick}};
        for (const auto id : s.pickDue(7, c, 30, tick, rates, 4096)) ++sent[id];
    }
    check(sent[1] == 60 && sent[2] == 30 && sent[3] == 20 && sent[4] == 10, "rates: 30, 15, 10, 5 Hz");
    // Unchanged entities: a heartbeat a second.
    Scheduler h;
    int beats = 0;
    for (std::uint64_t tick = 1; tick <= 90; ++tick)
        beats += int(h.pickDue(7, {{1, Kind::playerPed, 10, 0, 42}}, 30, tick, rates).size());
    check(beats == 3, "a standing player: once a second");
    Marker standing{};
    Scheduler actions;
    auto sentAction = [&](Id tick, Velocity v = {}) {
        return !actions.pickDue(1, {{1, Kind::playerPed, 3, 0, standing.presentationVersion(v)}}, 20, tick, rates).empty();
    };
    check(sentAction(21, {4, 0, 0}) && sentAction(22) && !sentAction(23, {-0.f, 0, 0}),
          "a stop at identical coordinates is sent once, ahead of the heartbeat");
    standing.lastJumpTick = 24;
    check(sentAction(24) && !sentAction(25), "a takeoff at rest is immediately eligible");
    standing.state.changedMs = 1000;
    check(sentAction(26), "stationary posture changes are eligible");
    standing.entering = {40, -1, enteringEntering};
    check(sentAction(27), "entering from rest is eligible");
    standing.entering.seat = 0;
    check(sentAction(28), "a seat change is eligible");
    // A crowd over the budget: the budget holds, nearer ones go more often, nobody starves.
    Scheduler b;
    std::map<world::EntityId, int> got;
    for (std::uint64_t tick = 1; tick <= 120; ++tick) {
        std::vector<Scheduler::Candidate> c;
        for (world::EntityId i = 1; i <= 40; ++i) c.push_back({i, Kind::playerPed, float(i), 5, tick, false, false, 26});
        const auto pick = b.pickDue(7, c, 30, tick, rates, 26 * 10);
        check(pick.size() <= 10, "budget: at most 10 poses a tick");
        for (const auto id : pick) ++got[id];
    }
    check(got[1] > got[40] && got[40] > 0, "crowd: nearer more often, the farthest still sent");
    // Urgent (a relocation's teleport) goes out at once, over the budget.
    const auto urgent = b.pickDue(7, {{1, Kind::playerPed, 1, 5, 999, false, false, 26}, {50, Kind::playerPed, 900, 0, 1, false, true, 26}}, 30, 121,
                                  rates, 26);
    check(std::find(urgent.begin(), urgent.end(), world::EntityId(50)) != urgent.end(), "urgent entities skip the queue");
    b.forget(7);
}

// ---- The viewer: a curve through the velocities, 250 ms of reckoning, decaying corrections (step 7) ---------------------
struct Recorder final : MarkerAdapter {
    unsigned jumps{}, cancelled{};
    void presentJump(Handle, Id tick) override { if (tick) ++jumps; else ++cancelled; }
    std::map<Handle, Velocity> velocity;
    void presentMoving(Handle h, Pose p, Velocity v) override {
        velocity[h] = v;
        MarkerAdapter::present(h, p);
    }
};
Message playerPose(Id tick, Pose p, Velocity v, Kind kind = Kind::pose, bool withVelocity = true) {
    Message m{kind};
    m.session = 1; m.entity = 5; m.generation = 1; m.tick = tick; m.position = p;
    m.hasPlayerSample = withVelocity;
    m.playerSample.velocity = v;
    return m;
}
void replicas() {
    // Jittery 30 s streams at different server and client rates. Distinguish
    // a server pause (its tick stops) from a transport backlog (ticks keep
    // running and arrive together). Finally exercise a persistently slow server.
    for (int mode = 0; mode < 4; ++mode)
        for (unsigned hz : {20u, 30u})
            for (unsigned fps : {10u, 15u, 60u, 180u}) {
                RenderClock clock;
                Id sample = 1, noise = 4311;
                auto arrival = [&]() {
                    Id base = sample * 1000 / hz;
                    if (mode == 1 && base > 10000) base += 4000;
                    if (mode == 2 && base > 10000 && base < 14000) base = 14000;
                    if (mode == 3 && base > 10000) base += (base - 10000) / 8;
                    return base + 50 + noise % 31;
                };
                double last = -1e6;
                for (Id i = 1; i < 30 * fps; ++i) {
                    const auto now = i * 1000 / fps;
                    while (arrival() <= now) {
                        clock.observe(sample++, now, hz);
                        noise = noise * 6364136223846793005ull + 1442695040888963407ull;
                    }
                    if (!clock.started) continue;
                    const auto tick = clock.advance(now,100,hz);
                    check(tick >= last, "monotonic clock under jitter and variable pump rates");
                    last = tick;
                    if (now < 3000 || ((mode == 1 || mode == 2) && now >= 10000 && now < 14500)) continue;
                    check(tick - double(clock.lastTick) <= .25 * hz, "no held movement once fresh snapshots resume");
                }
                check(clock.snaps <= 1, "only a real backlog may snap the clock");
            }
    {
        // The pre-fix clock led by one client pump interval (~100 ms on a
        // slow pump) and continued to run for seconds after the server stopped.
        RenderClock clock;
        double drawn = 0;
        for (Id tick = 2; tick <= 100; tick += 2) {
            clock.observe(tick, 50*tick, 20);
            drawn = clock.advance(50*tick, 100, 20);
        }
        check(std::abs(drawn - clock.target(5000,100,20)) < .01, "10 Hz rendering keeps the requested buffer");
        for (Id now = 5010; now <= 9000; now += 10) drawn = clock.advance(now,100,20);
        check(drawn <= 111, "an outage cannot move playback seconds beyond the last sample");
        for (Id tick = 101; tick <= 140; ++tick) {
            const auto now = tick*50 + 4000;
            clock.observe(tick, now, 20);
            const auto next = clock.advance(now,100,20);
            check(next >= drawn, "server pause recovery never rewinds");
            drawn = next;
        }
        check(drawn <= 140 && drawn >= 134 && clock.snaps <= 1, "fresh poses usable after a four-second server pause");
    }
    {
        Recorder walker;
        walker.start();
        Replicas steps(walker, 1, 20);
        steps.apply(playerPose(1, {}, {}, Kind::enter));
        steps.render(17, 1000);
        (void)steps.report(1000,20,100,0,0);
        const auto idle = steps.report(11000,20,100,0,0);
        check(idle.find("\"moving_frames\":0") != std::string::npos, "idle heartbeats do not imply a moving player froze");
        steps.apply(playerPose(20, {.15f,0,0,0}, {}));
        steps.render(18.5,1075);
        check(walker.velocity.begin()->second.x > .3f, "a step after a second standing still is not stretched over that second");
        steps.render(20,1150);
        check(std::abs(walker.bindings().begin()->second.x - .15f) < .001f, "end the step on its real position");
        steps.apply(playerPose(21, {.35f,0,0,0}, {4,0,0}));
        steps.render(27,1500);
        const auto before = walker.bindings().begin()->second.x;
        steps.apply(playerPose(28, {.35f,0,0,0}, {}));
        steps.render(28,1550);
        const float dx = walker.bindings().begin()->second.x - before;
        check(dx < -.01f && std::abs(dx / .05f - walker.velocity.begin()->second.x) < .001f,
              "the walking driver receives actual correction speed rather than skating at zero");
        const auto stalled = steps.report(22000,20,100,0,0);
        check(stalled.find("\"moving_held_pct\":0") == std::string::npos &&
              stalled.find("\"moving_held_pct\":") != std::string::npos, "motion interrupted by a stale snapshot is counted");
    }
    {
        Recorder walker;
        walker.start();
        Replicas steps(walker, 1, 20);
        steps.apply(playerPose(1, {}, {}, Kind::enter));
        steps.apply(playerPose(5, {.2f, 0, 0, 0}, {}));
        steps.render(3, 100);
        check(std::abs(walker.velocity.begin()->second.x - 1.5f) < .001f, "a short step has the speed of the rendered curve");
        steps.apply(playerPose(7, {.2f, 0, 90, 0}, {6, 0, 0}));
        steps.render(6, 250);
        check(std::abs(walker.bindings().begin()->second.x - .2f) < .0001f && walker.velocity.begin()->second.x == 0,
              "turning in place cannot backslide on a stale sprint velocity");
        auto jump = playerPose(10, {.3f, 0, 90, .2f}, {1, 0, 1});
        jump.jump = 9;
        steps.apply(jump);
        steps.render(8, 350);
        check(!walker.jumps, "takeoff waits for the buffered pose");
        steps.render(9, 400);
        ++jump.tick;
        steps.apply(jump);
        steps.render(11, 500);
        check(walker.jumps == 1, "one takeoff per event");
        jump.tick = 31; jump.jump = 30;
        steps.apply(jump);
        jump.tick = 32; jump.teleport = 1;
        steps.apply(jump);
        steps.render(32, 1550);
        check(walker.jumps == 1 && walker.cancelled == 1, "clear both queued and active takeoff at a teleport destination");
        auto arriving = playerPose(40, {100, 2, 0, 0}, {7, 0, 0});
        arriving.teleport = 1;
        steps.apply(arriving);
        steps.render(39, 1900);
        check(walker.velocity.begin()->second.x == 0, "no lead before arrival");
        steps.render(40, 1950);
        check(walker.velocity.begin()->second.x == 7, "resume at the first valid tick");
    }
    Recorder a;
    a.start();
    Replicas r(a, 1, 20);
    // A player running a circle of 10 m radius at 5 m/s (0.5 rad/s), sampled at 20 Hz with velocities.
    auto truth = [](double s) { return Pose{float(10 * std::sin(.5 * s)), float(-10 * std::cos(.5 * s) + 10), 0, 0}; };
    auto truthV = [](double s) { return Velocity{float(5 * std::cos(.5 * s)), float(5 * std::sin(.5 * s)), 0}; };
    r.apply(playerPose(0, truth(0), truthV(0), Kind::enter));
    for (Id t = 1; t <= 40; ++t) r.apply(playerPose(t, truth(t / 20.0), truthV(t / 20.0)));
    float worstCurve = 0, worstLine = 0;
    for (double tick = 10; tick < 30; tick += .1) {
        r.render(tick, 1000 + Id(tick * 50));
        const auto p = a.bindings().begin()->second, q = truth(tick / 20);
        worstCurve = std::max(worstCurve, std::hypot(p.x - q.x, p.y - q.y));
        const double s0 = std::floor(tick) / 20, s1 = (std::floor(tick) + 1) / 20;
        const auto l = interpolatePose(truth(s0), truth(s1), float(tick - std::floor(tick)));
        worstLine = std::max(worstLine, std::hypot(l.x - q.x, l.y - q.y));
    }
    check(worstCurve < worstLine / 4 && worstCurve < .002f, "the Hermite curve follows a turn far closer than straight lines");
    const auto v = a.velocity.begin()->second;
    check(std::abs(std::hypot(v.x, v.y) - 5) < .05f, "the presented velocity is m/s (not per tick)");
    // Past the newest sample: carried on 250 ms (5 ticks), then held with zero velocity.
    r.render(42, 3000);
    const float at42 = a.bindings().begin()->second.x;
    r.render(40 + 5 + 3, 3300);
    const auto held = a.bindings().begin()->second;
    const Pose end = truth(2);
    const Velocity endV = truthV(2);
    check(std::abs(held.x - (end.x + endV.x * smoothReckonS)) < .01f && a.velocity.begin()->second.x == 0, "250 ms of reckoning, then held");
    check(at42 != held.x, "still moving at 100 ms past the newest");
    // The guess was wrong (the player stopped at 2 s): the next sample glides the replica back, no jump.
    r.apply(playerPose(49, end, {}));
    r.apply(playerPose(50, end, {}));
    r.render(48.1, 3305);
    const auto first = a.bindings().begin()->second;
    check(std::hypot(first.x - held.x, first.y - held.y) < .05f, "no jump when the correction comes (error carried over)");
    for (Id ms = 3310; ms < 4810; ms += 16) r.render(50, ms);
    const auto settled = a.bindings().begin()->second;
    check(std::hypot(settled.x - end.x, settled.y - end.y) < .01f, "the error decays to nothing within 1.5 s: " +
          std::to_string(settled.x) + "," + std::to_string(settled.y) + " vs " + std::to_string(end.x) + "," + std::to_string(end.y));
    // A teleport resets everything.
    auto tp = playerPose(60, {500, 0, 0, 0}, {});
    tp.teleport = 1;
    r.apply(tp);
    r.render(61, 4400);
    check(a.bindings().begin()->second.x == 500 && a.velocity.begin()->second.x == 0, "a teleport places it, no glide");
    // A viewer of an old server (no velocities): the 0.2.43 linear path, unchanged.
    Recorder b;
    b.start();
    Replicas old(b, 1, 20);
    old.apply(playerPose(0, {0, 0, 0, 0}, {}, Kind::enter, false));
    old.apply(playerPose(2, {2, 0, 0, 0}, {}, Kind::pose, false));
    old.render(1, 1000);
    check(std::abs(b.bindings().begin()->second.x - 1) < 1e-4f && std::abs(b.velocity.begin()->second.x - 20) < 1e-3f,
          "no velocities: linear, as before");
    // The report carries the smooth share and errors.
    (void)r.report(100, 20, 100, 5, 0);  // starts the window
    const auto line = r.report(20000, 20, 100, 5, 0);
    check(line.find("\"smooth_pct\":") != std::string::npos && line.find("\"velocity_error_mps\":") != std::string::npos, "replica_stats: smooth fields");
}

// ---- The game's per-frame velocity (step 5) -------------------------------------------------------------------------------
void motionEstimate() {
    using namespace larp;
    for (const double fps : {45.0, 60.0, 144.0}) {
        MotionEstimator m;
        std::mt19937 rng(3);
        std::uniform_real_distribution<double> jitter(-.3, .3);
        float worst = 0;
        double t = 0;
        for (int frame = 0; frame < int(fps * 3); ++frame) {
            t += (1 + jitter(rng)) / fps;
            const double s = 7 * std::sin(t);  // a sprint that speeds up and slows down
            const auto e = m.observe({float(s), 0, 0}, std::uint64_t(t * 1e6));
            if (t > .2) worst = std::max(worst, std::abs(e.velocity.x - float(7 * std::cos(t - .03))));
        }
        check(worst < .35f, "slope over 60 ms tracks a sprint within 0.35 m/s at " + std::to_string(int(fps)) + " fps");
    }
    // Versus the old estimate: two 50 ms-apart readings stamped in 15.6 ms steps.
    float oldWorst = 0;
    for (int k = 0; k < 64; ++k) {
        const double t0 = k * .0071, t1 = t0 + .05;
        auto stamp = [](double t) { return std::floor(t * 1000 / 15.625) * 15.625 / 1000; };
        const double measured = 5 * (t1 - t0) / (stamp(t1) - stamp(t0));
        if (std::isfinite(measured)) oldWorst = std::max(oldWorst, float(std::abs(measured - 5)));
    }
    check(oldWorst >= .99f, "the old 15.6 ms stamps were off by 1 m/s at 5 m/s");
    // A teleport restarts the history (no 1000 m/s spike).
    MotionEstimator tp;
    tp.observe({0, 0, 0}, 1000000);
    tp.observe({.1f, 0, 0}, 1016000);
    tp.observe({.2f, 0, 0}, 1033000);
    tp.observe({.3f, 0, 0}, 1050000);
    tp.observe({.4f, 0, 0}, 1066000);
    const auto after = tp.observe({500, 0, 0}, 1083000);
    check(after.source == 0 && after.velocity.x == 0, "after a teleport: no velocity until frames come");
    const auto resume = tp.observe({510, 0, 0}, 1500000);
    check(resume.source == 0, "a frame stall cannot seed the next walking velocity");
    // The native check: one that agrees is used, one that reads something else (a bone position) never.
    MotionEstimator good, wrong;
    for (int frame = 0; frame < 120; ++frame) {
        const double s = frame / 60.0;
        const Vec3f nativeV{5, 0, 0}, bone{float(5 * s) + 100, 50, 30};
        good.observe({float(5 * s), 0, 0}, std::uint64_t(1e6 + s * 1e6), &nativeV);
        wrong.observe({float(5 * s), 0, 0}, std::uint64_t(1e6 + s * 1e6), &bone);
    }
    check(good.check.verdict == 1 && good.observe({10.1f, 0, 0}, 3100000, nullptr).source == 1, "an agreeing native is adopted");
    const Vec3f nv{5, 0, 0};
    check(good.observe({10.2f, 0, 0}, 3120000, &nv).source == 2, "...and used when read");
    check(wrong.check.verdict == -1 && !wrong.wantNative(), "a native that reads something else is never used (and no longer called)");
}

// ---- Bench: 32 players and 16 cars, what one viewer is sent, old against new ------------------------------------------
struct BenchResult {
    double bytesPerS{}, posesPerS{}, usPerTick{};
};
BenchResult bench(bool smooth, unsigned hz, unsigned seconds) {
    World w(hz, {0, 0, 0, 0});
    VehicleWorld vw(400, 440);
    vw.setAirRadius(3000, 3300);
    world::Scheduler sched;
    std::vector<Grant> players;
    std::mt19937 rng(11);
    std::uniform_real_distribution<float> place(-45, 45), dir(-1, 1);
    for (int i = 0; i < 32; ++i) {
        const auto g = w.reserve();
        w.join(g, Pose{place(rng), place(rng), 0, 0});
        players.push_back(g);
    }
    std::vector<SpawnedVehicle> cars;
    for (int i = 0; i < 16; ++i)
        cars.push_back({"car" + std::to_string(i), Id(i + 1), 0x1234ull, {{place(rng) * 3, place(rng) * 3, 0, 0}, {0, 0, 0, 0, 0, 0}}, "", 0, {}, i >= 14});
    Id nextEntity = 100000;
    std::vector<View> views(players.size());
    std::vector<VehicleScope> scopes(players.size());
    std::vector<std::map<Id, std::pair<std::string, Id>>> names(players.size());
    std::vector<Velocity> vel(players.size());
    for (auto &v : vel) v = {dir(rng) * 6, dir(rng) * 6, 0};
    std::uint64_t bytes = 0, poses = 0;
    unsigned snapAcc = 0;
    const auto started = std::chrono::steady_clock::now();
    const Id ticks = Id(hz) * seconds;
    for (Id t = 1; t <= ticks; ++t) {
        // Everyone runs about at up to 6 m/s; samples (new) or intents (old) at the client rate.
        for (std::size_t i = 0; i < players.size(); ++i) {
            auto &e = w.markers.at(players[i].entity);
            if (std::abs(e.pose.x) > 45) vel[i].x = -std::copysign(std::abs(vel[i].x), e.pose.x);
            if (std::abs(e.pose.y) > 45) vel[i].y = -std::copysign(std::abs(vel[i].y), e.pose.y);
            Message m = sampleIntent(t, t * 1000 / hz, {e.pose.x + vel[i].x / float(hz), e.pose.y + vel[i].y / float(hz), 0, 0}, vel[i]);
            m.session = players[i].session; m.entity = players[i].entity; m.grant = players[i].version;
            if (smooth) w.sample(players[i], m, 60, t * 1000 / hz);
            else { m.hasPlayerSample = false; w.intent(players[i], m, 6); }
        }
        for (auto &c : cars) {
            c.sample.motion.vx = 20;
            c.sample.pose.x += 20.f / float(hz);
            if (c.sample.pose.x > 150) c.sample.pose.x = -150;
        }
        vw.sync(cars, [&] { return nextEntity++; }, [](Id) { return false; }, t);
        w.step();
        snapAcc += 10;
        const bool snapshot = snapAcc >= hz;
        if (snapshot) snapAcc -= hz;
        for (std::size_t i = 0; i < players.size(); ++i) {
            auto &view = views[i];
            std::vector<Message> out;
            std::vector<BatchPose> batch;
            std::set<Id> chosenP, chosenV;
            ObserveOptions o;
            const Pose origin = w.markers.at(players[i].entity).pose;
            if (smooth) {
                o.enterM = 150; o.leaveM = 175; o.maxOthers = 31; o.chosen = &chosenP;
                std::vector<world::Scheduler::Candidate> c;
                for (const auto &[id, gen] : view.visible) {
                    const auto &e = w.markers.at(id);
                    const auto v = w.velocityOf(e);
                    c.push_back({id, world::Kind::playerPed, std::hypot(e.pose.x - origin.x, e.pose.y - origin.y), std::hypot(v.x, v.y),
                                 std::uint64_t(e.pose.x * 1000) ^ (std::uint64_t(e.pose.y * 1000) << 20), false, false, batchPoseBytes});
                }
                for (const auto &[id, seen] : scopes[i].visible) {
                    const auto &e = vw.entities().at(id);
                    c.push_back({id, world::Kind::playerVehicle, std::hypot(e.sample.pose.x - origin.x, e.sample.pose.y - origin.y), 20, e.version,
                                 e.air, false, batchVehicleBytes});
                }
                for (const auto id : sched.pickDue(players[i].session, c, hz, t, {}, 4096)) (w.markers.contains(id) ? chosenP : chosenV).insert(id);
            }
            for (auto m : w.observe(players[i], view, snapshot, smooth ? 0 : 16, nullptr, smooth ? &o : nullptr)) {
                if (m.kind == Kind::pose || m.kind == Kind::enter) m.frameId = 1, m.frameEpoch = 1;
                if (m.kind == Kind::pose || m.kind == Kind::enter) {
                    m.playerName = "player" + std::to_string(m.entity);
                    m.player = m.entity + 1;
                }
                if (smooth && m.kind == Kind::pose) {
                    BatchPose b;
                    b.entity = m.entity; b.pose = m.position; b.velocity = w.velocityOf(w.markers.at(m.entity));
                    batch.push_back(b);
                    continue;
                }
                if (smooth && (m.kind == Kind::pose || m.kind == Kind::enter)) {
                    m.hasPlayerSample = true;
                    m.playerSample.velocity = w.velocityOf(w.markers.at(m.entity));
                }
                out.push_back(m);
            }
            for (auto m : vw.observe(players[i].session, origin, "", scopes[i], snapshot, t, smooth ? 0.f : 150.f, smooth ? &chosenV : nullptr)) {
                if (m.kind == Kind::pose || m.kind == Kind::enter) m.frameId = 1, m.frameEpoch = 1;
                if (smooth && m.kind == Kind::pose) {
                    BatchPose b;
                    b.entity = m.entity; b.flags = batchVehicle; b.pose = m.position;
                    b.velocity = {m.vehicle.motion.vx, m.vehicle.motion.vy, m.vehicle.motion.vz};
                    batch.push_back(b);
                    continue;
                }
                out.push_back(m);
            }
            if (!batch.empty()) {
                Message m{Kind::poseBatch};
                m.session = 1; m.tick = t; m.batch = std::move(batch);
                poses += m.batch.size();
                out.push_back(std::move(m));
            }
            for (const auto &m : out) {
                bytes += encode(m).size() + 4;
                poses += m.kind == Kind::pose;
            }
        }
    }
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - started).count();
    const double secondsRun = double(ticks) / hz;
    return {double(bytes) / secondsRun / players.size(), double(poses) / secondsRun / players.size(), us / double(ticks)};
}
void benchSuite() {
    const auto old20 = bench(false, 20, 10), new20 = bench(true, 20, 10), new30 = bench(true, 30, 10);
    char line[400];
    std::snprintf(line, sizeof line,
                  "{\"event\":\"smooth_bench\",\"players\":32,\"cars\":16,\"old_20hz_bytes_per_s\":%.0f,\"old_20hz_poses_per_s\":%.0f,\"old_20hz_us_per_tick\":%.0f,"
                  "\"new_20hz_bytes_per_s\":%.0f,\"new_20hz_poses_per_s\":%.0f,\"new_20hz_us_per_tick\":%.0f,"
                  "\"new_30hz_bytes_per_s\":%.0f,\"new_30hz_poses_per_s\":%.0f,\"new_30hz_us_per_tick\":%.0f}\n",
                  old20.bytesPerS, old20.posesPerS, old20.usPerTick, new20.bytesPerS, new20.posesPerS, new20.usPerTick,
                  new30.bytesPerS, new30.posesPerS, new30.usPerTick);
    std::cout << line;
    check(new20.bytesPerS < old20.bytesPerS * .6, "batches and rates: at most 60% of the old bytes at 20 Hz");
    check(new30.bytesPerS < old20.bytesPerS, "even at 30 Hz under the old 20 Hz bytes");
    check(new20.posesPerS >= old20.posesPerS * .9, "with at least as many poses (nearby every tick)");
}
}  // namespace

int main(int argc, char **argv) try {
    if (argc != 2) return 2;
    const std::map<std::string, std::function<void()>> suites = {
        {"codec", codec}, {"world-sample", worldSample}, {"observe-options", observeOptions}, {"scheduler", scheduler},
        {"replicas", replicas}, {"motion-estimate", motionEstimate}, {"bench", benchSuite},
    };
    suites.at(argv[1])();
    std::cout << "passed " << argv[1] << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
