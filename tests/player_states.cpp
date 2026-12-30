// 0.2.44 player states (shared/player_state.hpp): tag 19 and playerStateCapability (protocol/codec.cpp), the server's
// checks, forwarding and late-join rules (server/player_states.hpp), the carry agreement both games and every viewer use,
// the sender's cadence, the client's replicas (client/replicas.cpp), the server's held markers that keep every replica
// through a body change or a respawn (World::hold / World::resume), and the viewer's replica state machine
// (adapters/larp/replica_states.hpp). Pure logic, every platform.
#include "adapters/larp/replica_states.hpp"
#include "adapters/larp/downed_policy.hpp"
#include "adapters/larp/player_state_channel.hpp"
#include "shared/player_tag.hpp"
#include "adapters/mock/marker.hpp"
#include "client/replicas.hpp"
#include "protocol/codec.hpp"
#include "server/player_states.hpp"
#include "server/world.hpp"
#include "shared/host_profile.hpp"
#include <cstdio>
#include <iostream>
#include <map>
#include <string>
#include <vector>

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
template <class F> bool throws(F f) {
    try {
        f();
    } catch (const ProtocolError &) {
        return true;
    }
    return false;
}
PlayerState carrying(Id held) {
    PlayerState s{};
    s.link = held;
    s.linkRole = PlayerState::holding;
    s.linkKind = PlayerState::carry;
    s.offset[0] = pstate::cm(.25f);
    s.offset[1] = pstate::cm(-.1f);
    s.offset[2] = pstate::cm(.6f);
    s.rotation[2] = pstate::angle(90.f);
    return s;
}
PlayerState posture(std::uint8_t p, std::uint16_t serial = 1, std::uint32_t arg = 0) {
    PlayerState s{};
    s.posture = p;
    s.serial = serial;
    s.arg = arg;
    return s;
}
Message intent(const PlayerState &s) {
    Message m{Kind::intent};
    m.session = 1;
    m.entity = 3;
    m.grant = 1;
    m.sequence = 5;
    m.stamp = 1000;
    m.frameId = 17;
    m.frameEpoch = 99;
    m.motion = {0, 0, 90.f, 0};
    m.hasPlayerState = true;
    m.playerState = s;
    return m;
}

// ---- codec: tag 19, golden bytes, bounds, older readers ----------------------------------------------------------------
void codec() {
    check(playerStateCapability == 4194304, "capability bit 1<<22");
    check(compat::capabilityBit("player-states") == playerStateCapability, "canonical capability name");
    for (const Id reserved : {Id(1) << 27, Id(1) << 28, Id(1) << 29, Id(1) << 30, Id(1) << 63, Id(65536), smoothSyncCapabilities,
                              spotCapability, weaponCapability, trafficCapability, populationCapability, vehicleLookCapability, npcDriverCapability})
        check(!(playerStateCapability & reserved), "a bit nobody else uses");
    // An intent with a scenario: golden bytes of the tag (after the spatial tag).
    auto s = posture(PlayerState::scenario, 0x0102, 0xA1B2C3D4u);
    s.flags = PlayerState::enterIntro;
    s.elapsedMs = 1500;
    const auto bytes = encode(intent(s));
    const auto tail = hex(bytes.substr(bytes.size() - 37));
    check(tail == "1322000f020201d4c3b2a1dc05000000000000000000000000000000000000000000000000", "tag 19 golden bytes: " + tail);
    const auto back = decode(bytes);
    check(back.hasPlayerState && back.playerState == s && back.playerState.elapsedMs == 1500, "tag 19 round trip");
    // A carry on a pose: the link, the offset and the rotation come back as sent.
    Message pose{Kind::pose};
    pose.session = 1;
    pose.entity = 7;
    pose.generation = 2;
    pose.tick = 40;
    pose.frameId = 17;
    pose.frameEpoch = 99;
    pose.hasPlayerState = true;
    pose.playerState = carrying(9);
    const auto p2 = decode(encode(pose));
    check(p2.playerState == pose.playerState && pstate::metres(p2.playerState.offset[2]) == .6f &&
          std::abs(pstate::degrees(p2.playerState.rotation[2]) - 90.f) < .01f, "carry round trip");
    // Bounds: what the encoder refuses, and the decoder refuses the same bytes.
    auto bad = [&](PlayerState st) { return throws([&] { (void)encode(intent(st)); }); };
    check(bad(posture(PlayerState::maxPosture + 1)), "unknown posture refused");
    auto f = posture(0);
    f.flags = 0x80;
    check(bad(f), "unknown flag refused");
    auto l = carrying(9);
    l.link = 0;
    check(bad(l), "a link role without a partner refused");
    l = carrying(9);
    l.offset[1] = 400;
    l.offset[0] = 300;
    check(bad(l), "an offset past 3 m refused");
    l = carrying(9);
    l.linkRole = PlayerState::heldBy;
    check(bad(l), "an offset on the held side refused");
    auto raw = bytes;
    raw[raw.size() - 37 + 3] = 0x7F;  // posture byte
    check(throws([&] { (void)decode(raw); }), "a decoded unknown posture refused");
    auto shortTag = bytes.substr(0, bytes.size() - 37);
    shortTag += Bytes{0x13, 0x03, 0x00, 0x01, 0x02, 0x03};
    check(throws([&] { (void)decode(shortTag); }), "a tag 19 of the wrong length refused");
    // Not on records it does not belong to: a welcome with tag 19 is an unknown tag there (skipped by every reader).
    Message w{Kind::welcome};
    w.major = 1;
    w.minor = 2;
    w.session = 1;
    w.entity = 2;
    w.hz = 20;
    auto wb = encode(w);
    wb += Bytes{0x13, 0x02, 0x00, 0xAA, 0xBB};
    check(!decode(wb).hasPlayerState, "tag 19 elsewhere is skipped");
    Message bye{Kind::bye};
    bye.hasPlayerState = true;
    check(throws([&] { (void)encode(bye); }), "tag 19 only on intent, enter and pose");
}

// ---- server rules: checks, forwarding, late join ----------------------------------------------------------------------
void rules() {
    const auto live = posture(PlayerState::ragdoll);
    auto dead = posture(PlayerState::dead);
    check(pstates::deathEdge(pstates::Verdict::accepted, false, live, dead), "a native fall can end in death");
    check(!pstates::deathEdge(pstates::Verdict::accepted, true, live, dead), "unknown character on admission");
    check(!pstates::deathEdge(pstates::Verdict::accepted, false, live, posture(PlayerState::downed)), "downed is not dead");
    check(!pstates::deathEdge(pstates::Verdict::accepted, false, dead, dead), "a changed dead body is not another death");
    for (auto verdict : {pstates::Verdict::refreshed, pstates::Verdict::limited, pstates::Verdict::refused})
        check(!pstates::deathEdge(verdict, false, live, dead), "refused or repeated deaths are ignored");
    dead.elapsedMs = 3000;
    check(!pstates::deathEdge(pstates::Verdict::accepted, false, live, dead), "a stale dead posture cannot kill");
    {
        pstates::Track held{};
        pstates::holdDowned(held, true, 100);
        const auto first = held.shown;
        pstates::accept({}, held, live, 3, {}, 500);
        pstates::holdDowned(held, true, 600);
        check(held.shown == first && held.receivedMs == 100, "an old live input cannot reset a downed episode");
        check(pstates::forward(held, 60000).posture == PlayerState::downed, "server hold outlasts missing inputs");
        pstates::holdDowned(held, false, 60001);
        check(!held.heldByServer && held.shown.posture == PlayerState{}.posture && held.shown.serial != first.serial,
              "revive clears the remote pose before the next input");
    }
    pstates::Config c;
    pstates::Track t;
    std::map<std::uint64_t, pstates::Partner> world{{9, {2.f, true}}, {10, {30.f, true}}, {11, {1.f, false}}};
    auto partner = [&](std::uint64_t e) -> std::optional<pstates::Partner> {
        const auto it = world.find(e);
        return it == world.end() ? std::nullopt : std::optional{it->second};
    };
    check(pstates::accept(c, t, posture(PlayerState::ragdoll), 3, partner, 1000) == pstates::Verdict::accepted, "a ragdoll");
    check(pstates::accept(c, t, posture(PlayerState::ragdoll), 3, partner, 1100) == pstates::Verdict::refreshed, "the same again refreshes");
    check(t.changedMs == 1000 && t.receivedMs == 1100, "a refresh keeps the change time");
    check(pstates::accept(c, t, carrying(3), 3, partner, 1200) == pstates::Verdict::refused, "never a link to itself");
    check(pstates::accept(c, t, carrying(10), 3, partner, 1200) == pstates::Verdict::refused, "a new link to a player 30 m away refused");
    check(pstates::accept(c, t, carrying(11), 3, partner, 1200) == pstates::Verdict::refused, "a new link into another instance refused");
    check(pstates::accept(c, t, carrying(12), 3, partner, 1200) == pstates::Verdict::refused, "a new link to nobody refused");
    check(t.shown.posture == PlayerState::ragdoll, "a refused state leaves the last one");
    check(pstates::accept(c, t, carrying(9), 3, partner, 1300) == pstates::Verdict::accepted, "a link to a player 2 m away");
    world[9].distanceM = 40.f;  // they walked off together? the link stays, it was checked when it began
    auto moved = carrying(9);
    moved.offset[2] = pstate::cm(.7f);
    check(pstates::accept(c, t, moved, 3, partner, 1400) == pstates::Verdict::accepted, "an established link is not checked again");
    // Rate: at most maxChangesPerSecond changes a second.
    pstates::Track r;
    unsigned limited = 0;
    for (unsigned i = 0; i < 30; ++i)
        if (pstates::accept(c, r, posture(PlayerState::crouch, std::uint16_t(i)), 3, partner, 5000 + i) == pstates::Verdict::limited) ++limited;
    check(limited == 10 && r.shown.serial == 19, "20 changes a second, the rest dropped");
    check(pstates::accept(c, r, posture(PlayerState::crouch, 99), 3, partner, 6100) == pstates::Verdict::accepted, "a new second");
    // Forwarding: the age, stale states, dead stays.
    pstates::Track f;
    auto sc = posture(PlayerState::scenario, 4, 0x1234);
    sc.elapsedMs = 700;
    (void)pstates::accept(c, f, sc, 3, partner, 10000);
    check(pstates::forward(f, 10250).elapsedMs == 950, "age: the sender's plus the server's");
    check(pstates::forward(f, 10000 + pstates::staleMs + 1).plain(), "a state not refreshed goes plain");
    pstates::Track d;
    (void)pstates::accept(c, d, posture(PlayerState::dead, 2), 3, partner, 10000);
    check(pstates::forward(d, 10000 + 60000).posture == PlayerState::dead, "a dead player stays dead for everyone while away");
    // Due: an enter while not plain (late join), a change at once, refreshes, a stale state told once.
    pstates::Sent sent{};
    check(pstates::due(f, true, sent, 10100), "a late joiner gets the scenario on enter");
    pstates::Track plain;
    (void)pstates::accept(c, plain, PlayerState{}, 3, partner, 10000);
    check(!pstates::due(plain, true, sent, 10100), "an enter of a plain player carries nothing");
    check(!pstates::due(pstates::Track{}, true, sent, 10100), "nothing before the first state");
    sent = {pstates::forward(f, 10100), 10100};
    check(pstates::due(f, false, sent, 10200), "within a second of a change: every pose");
    check(!pstates::due(f, false, sent, 11050) && pstates::due(f, false, sent, 11150), "then once a second");
    sent = {pstates::forward(f, 11300), 11300};
    check(pstates::due(f, false, sent, 10000 + pstates::staleMs + 500), "gone stale: told it is plain");
    sent = {pstates::forward(f, 10000 + pstates::staleMs + 500), 10000 + pstates::staleMs + 500};
    check(!pstates::due(f, false, sent, 10000 + pstates::staleMs + 2500), "and then nothing more");
    (void)pstates::accept(c, f, PlayerState{}, 3, partner, 30000);
    check(pstates::due(f, false, sent, 30100) && !pstates::due(f, false, {PlayerState{}, 30100}, 31200), "back to plain: told, then quiet");
    // 0.2.43 two-client test: a viewer without a record of the player (a view made again) still gets a plain state that
    // just changed: its replica may show the state before.
    check(pstates::due(f, false, pstates::Sent{}, 30500) && !pstates::due(f, false, pstates::Sent{}, 31200),
          "a fresh view gets a plain state within a second of its change, not later");
}

// ---- the pair rule, the sender's cadence ------------------------------------------------------------------------------
void pairs() {
    const auto holder = carrying(9);
    check(!pstate::pairAgreed(holder, 3, PlayerState{}, 9), "a standing player is not carried on the holder's claim alone");
    check(pstate::pairAgreed(holder, 3, posture(PlayerState::downed), 9), "a downed player is");
    check(pstate::pairAgreed(holder, 3, posture(PlayerState::dead), 9), "a dead player is");
    check(pstate::pairAgreed(holder, 3, posture(PlayerState::ragdoll), 9), "a ragdolling player is");
    PlayerState held{};
    held.link = 3;
    held.linkRole = PlayerState::heldBy;
    held.linkKind = PlayerState::carry;
    check(pstate::pairAgreed(holder, 3, held, 9), "a player that says it is held by the holder");
    held.link = 4;
    check(!pstate::pairAgreed(holder, 3, held, 9), "held by someone else");
    check(!pstate::pairAgreed(holder, 3, carrying(5), 9), "a player holding someone is not carried");
    check(!pstate::pairAgreed(carrying(8), 3, posture(PlayerState::dead), 9), "the holder holds another player");
    // The held player's own game.
    check(!pstate::acceptHold(holder, 3, 9, PlayerState::normal, false), "standing: not picked up");
    check(pstate::acceptHold(holder, 3, 9, PlayerState::downed, false), "downed: picked up");
    check(pstate::acceptHold(holder, 3, 9, PlayerState::normal, true), "once held, held while the holder holds");
    check(!pstate::acceptHold(PlayerState{}, 3, 9, PlayerState::dead, true), "let go");
    // Transient postures heard of late are not started.
    auto v = posture(PlayerState::vaulting);
    v.elapsedMs = 400;
    check(pstate::startable(v), "a vault just now");
    v.elapsedMs = 4000;
    check(!pstate::startable(v), "a vault 4 s ago");
    v = posture(PlayerState::dead);
    v.elapsedMs = 600000;
    check(pstate::startable(v), "a death long ago still shows");
    // Cadence: a change at once, refreshed each second while not plain, quiet while plain, nothing without a reading.
    pstate::Reports r;
    check(!r.next(std::nullopt, 0, 100), "no reading: nothing");
    auto first = r.next(PlayerState{}, 0, 100);
    check(first && first->plain(), "the first reading goes out");
    check(!r.next(PlayerState{}, 0, 2000), "plain: quiet");
    auto s = r.next(posture(PlayerState::ragdoll, 2), 2100, 2150);
    check(s && s->posture == PlayerState::ragdoll && s->elapsedMs == 50, "a change at once, with its age");
    check(!r.next(posture(PlayerState::ragdoll, 2), 2100, 2600), "not again within a second");
    s = r.next(posture(PlayerState::ragdoll, 2), 2100, 3200);
    check(s && s->elapsedMs == 1100, "refreshed after a second");
    check(r.next(PlayerState{}, 3300, 3300).has_value(), "back to plain at once");
}

// ---- held markers: a body change or a respawn keeps every replica ----------------------------------------------------
void held() {
    World w(20, {0, 0, 0, 0});
    const Grant a = w.reserve(), b = w.reserve();
    w.join(a, Pose{0, 0, 0, 0});
    w.join(b, Pose{5, 0, 0, 0});
    View va, vb;
    (void)w.observe(a, va, true);
    (void)w.observe(b, vb, true);
    const Id genOfB = va.visible.at(b.entity), genOfA = vb.visible.at(a.entity);
    // A's game goes away for a moment (the creator swaps its body): held, still in the world.
    check(w.hold(a) && w.markers.at(a.entity).held, "held");
    w.step();
    auto toB = w.observe(b, vb, true);
    for (const auto &m : toB) check(m.kind == Kind::pose, "B sees A stay: no destroy, no enter");
    check(vb.visible.at(a.entity) == genOfA, "B's replica of A keeps its generation");
    auto toA = w.observe(a, va, true);
    for (const auto &m : toA) check(m.kind == Kind::pose, "A keeps its view of B");
    // A comes back 0.2 m away (the same spot): no teleport; with a newer movement grant.
    Grant a2 = a;
    a2.version = 2;
    check(w.resume(a2, Pose{.2f, 0, 45.f, 0}) && !w.markers.at(a.entity).held, "resumed");
    check(w.markers.at(a.entity).grant.version == 2 && w.markers.at(a.entity).relocatedTick == 0, "same spot: not relocated");
    Message in{Kind::intent};
    in.session = a.session;
    in.entity = a.entity;
    in.grant = 2;
    in.sequence = 1;
    in.stamp = 1;
    in.motion = {.5f, 0, 90.f, 0};
    check(w.intent(a2, in), "the newer movement grant moves it");
    // A respawn 30 m away: relocated, so viewers place it there (the pose goes out as a teleport). Further than the
    // interest it simply leaves their scope.
    check(w.hold(a2), "held again (a death)");
    check(w.resume(a2, Pose{30, 10, 0, 3}), "resumed at the respawn point");
    w.step();
    toB = w.observe(b, vb, true);
    bool teleported = false;
    for (const auto &m : toB)
        if (m.entity == a.entity) teleported = m.kind == Kind::pose && m.teleport == 1;
    check(teleported, "the respawn is a teleport for viewers, not a new replica");
    check(va.visible.at(b.entity) == genOfB, "A's replica of B was never made again");
    check(!w.hold(Grant{99, 99, 99, 1}) && !w.resume(Grant{99, 99, 99, 1}, std::nullopt), "only an entity in the world");
}

// ---- the client's replicas ---------------------------------------------------------------------------------------------
struct StateRecorder final : MarkerAdapter {
    struct Call {
        PlayerState s;
        bool rebase;
    };
    std::vector<Call> calls;
    void presentState(Handle, const PlayerState &s, bool rebase) override { calls.push_back({s, rebase}); }
};
void replicas() {
    StateRecorder a;
    a.start();
    Replicas r(a, 1);
    Message m{Kind::enter};
    m.session = 1;
    m.entity = 5;
    m.generation = 1;
    m.tick = 1;
    m.hasPlayerState = true;
    m.playerState = posture(PlayerState::dead, 3);
    m.playerState.elapsedMs = 20000;
    r.apply(m);
    check(a.calls.size() == 1 && a.calls[0].rebase && a.calls[0].s.posture == PlayerState::dead, "a late joiner: the dead body, as a baseline");
    m.kind = Kind::pose;
    m.tick = 2;
    m.playerState = posture(PlayerState::normal, 4);
    r.apply(m);
    check(a.calls.size() == 2 && !a.calls[1].rebase && r.visible().at(5).state.serial == 4, "a newer pose: the new state");
    m.tick = 1;
    m.playerState = posture(PlayerState::ragdoll, 9);
    r.apply(m);
    check(a.calls.size() == 2, "an older pose is ignored");
    m.tick = 3;
    m.hasPlayerState = false;
    r.apply(m);
    check(a.calls.size() == 2 && r.visible().at(5).hasState, "a pose without the tag keeps the state");
    // A world reload makes the replica again: it gets the state as a baseline.
    a.loseWorld();
    a.loadWorld();
    r.render(3);
    check(a.calls.size() == 3 && a.calls.back().rebase && a.calls.back().s.serial == 4, "made again: the state as it is now");
}

// ---- the viewer's replica state machine (adapters/larp/replica_states.hpp) --------------------------------------------
void nativeDowned() {
    namespace injury = sixm::larp::injury;
    check(!injury::down(false, 2, 0) && !injury::down(true, 0, 0) && !injury::down(true, 2, -1) &&
          !injury::down(true, 2, .01f) && injury::down(true, 2, 0), "only confirmed server zero in downed mode holds a player");
    injury::Hold hold{};
    check(!hold.sample(50, false, true, false, true, 0) && !hold.active(50), "ignore a stale dead body during admission");
    check(!hold.sample(100, false, true, false, false, 0) && !hold.active(100), "ordinary movement arms but does not hold");
    check(hold.sample(110, false, true, true, false, 0) && hold.active(110), "one native fatal report starts a bounded hold");
    check(!hold.sample(120, false, true, true, false, 0) && !hold.active(3110), "unacknowledged hold expires even while hurt");
    check(!hold.sample(3200, true, true, false, false, 0) && hold.active(700000), "server owns hold duration");
    check(!hold.sample(700010, false, true, true, false, 700010) && !hold.active(700010), "revive ends hold immediately");
    check(!hold.sample(704000, false, true, true, false, 700010), "stale writhe cannot repeat an injury after recovery");
    check(!hold.sample(704100, false, true, false, false, 700010) &&
          hold.sample(704200, false, true, false, true, 700010), "after a healthy sample another death can be reported");
    check(!hold.sample(704250, false, true, false, false, 704250) && !hold.active(704250),
          "a fast revive cancels pending injury even if the server's zero was missed");
    injury::Observation report{7, 2, 10, injury::fall, 42, 13, 4000, .9f};
    check(report.valid(7,42,13,2,10,.9f,3000,0,4010) && report.valid(7,42,13,2,11,.7f,3000,0,4010),
          "same life and an in-flight lower health revision remain eligible");
    check(!report.valid(7,42,13,2,10,.9f,3000,0,7001) && !report.valid(7,42,13,3,10,.9f,3000,0,4010) &&
          !report.valid(7,43,13,2,10,.9f,3000,0,4010) && !report.valid(7,42,13,2,11,1.f,3000,0,4010) &&
          !report.valid(7,42,13,2,11,.1f,3000,4000,4010), "stale, replaced, healed and revived samples are rejected");
    check(!report.ready(4100,true,0) && report.ready(6000,true,0) && !report.ready(6300,false,6000) &&
          report.ready(7000,false,6000), "vehicle attribution is bounded and retries are throttled");
    injury::Context context{};
    context.fell = 10;
    check(context.cause(20,false,false)==injury::fall && context.cause(20,false,true)==injury::npc &&
          context.cause(20,true,false)==injury::vehicle && context.cause(2000,false,false)==injury::game,
          "native cause hints expire and defer to a direct vehicle hit");
    context.submerged = 100;
    check(context.cause(110,false,false)==injury::drowning, "submerged injury");
    context.burned = 120;
    check(context.cause(130,false,false)==injury::fire, "burning injury");
}
void machine() {
    nativeDowned();
    using namespace larp;
    ReplicaStateMachine sm;
    auto step = [&](const PlayerState &s, bool rebase, std::uint64_t now) { return sm.update(s, rebase, now); };
    // A scenario: started once (facing first), held; a refresh starts nothing.
    auto sc = posture(PlayerState::scenario, 1, 0xABCD);
    auto a = step(sc, false, 1000);
    check(a.start == ReplicaAction::scenario && a.arg == 0xABCD && a.face && sm.holds(), "a scenario starts once, facing first");
    a = step(sc, false, 1500);
    check(a.start == ReplicaAction::none && sm.holds(), "its refresh starts nothing");
    // Another scenario (a new serial): ended and started again.
    a = step(posture(PlayerState::scenario, 2, 0xBEEF), false, 2000);
    check(a.start == ReplicaAction::scenario && a.arg == 0xBEEF && a.clearFirst, "another scenario replaces it");
    // A ragdoll, then getting up: the knockout, the stand-up, the follow back after the blend.
    a = step(posture(PlayerState::ragdoll, 3), false, 3000);
    check(a.start == ReplicaAction::knockOut && a.clearFirst, "a ragdoll knocks the replica out");
    a = step(posture(PlayerState::ragdoll, 3), false, 4400);
    check(a.start == ReplicaAction::keepDown, "kept down: checked again before it would wear off");
    a = step(posture(PlayerState::gettingUp, 4), false, 5000);
    check(a.start == ReplicaAction::standUp && sm.holds(), "getting up: stood up, still held");
    a = step(posture(PlayerState::normal, 5), false, 5200);
    check(a.start == ReplicaAction::none && sm.holds(), "the blend back: held while it stands up");
    a = step(posture(PlayerState::normal, 5), false, 5000 + ReplicaStateMachine::standUpMs + 10);
    check(!sm.holds(), "then followed again");
    // Dead from a ragdoll: stays down; a late joiner sees it down at once (no replay).
    a = step(posture(PlayerState::dead, 6), true, 9000);
    check(a.start == ReplicaAction::knockOut && sm.holds(), "dead: down");
    // Back alive (a respawn): stood up, no scenario left.
    a = step(PlayerState{}, false, 12000);
    check(a.start == ReplicaAction::standUp, "respawned: stood up");
    // A transient posture heard of late is not started; a plain refresh after it starts nothing.
    auto v = posture(PlayerState::vaulting, 8);
    v.elapsedMs = 5000;
    a = step(v, true, 20000);
    check(a.start == ReplicaAction::none && !sm.holds(), "a vault 5 s old: nothing");
    v.elapsedMs = 100;
    v.serial = 9;
    a = step(v, false, 21000);
    check(a.start == ReplicaAction::climb && sm.holds(), "a vault now: the climb task");
    a = step(v, false, 21000 + ReplicaStateMachine::transientHoldMs + 10);
    check(!sm.holds(), "a transient hold lasts only so long");
    // Parachute and sky dive: their tasks; crouch: the duck task, not held (it walks crouched).
    check(step(posture(PlayerState::skydiving, 10), false, 22000).start == ReplicaAction::skyDive, "free fall");
    check(step(posture(PlayerState::parachuting, 11), false, 23000).start == ReplicaAction::parachute, "canopy");
    a = step(posture(PlayerState::crouch, 12), false, 24000);
    check(a.start == ReplicaAction::duck && !sm.holds(), "crouch: walked crouched");
    a = step(PlayerState{}, false, 25000);
    check(a.start == ReplicaAction::clear, "standing up from a crouch");
    // An unknown scenario (hash 0: the respawn's wake-up) plays nothing and holds nothing: in the 0.2.43 two-client test
    // the "normal" after it never arrived and the replica stood frozen for 5 minutes while its player walked 25 m.
    a = step(posture(PlayerState::scenario, 13, 0), false, 26000);
    check(a.start == ReplicaAction::none && !sm.holds(), "an unknown scenario: nothing played, nothing held");
    a = step(posture(PlayerState::scenario, 14, 0xABCD), false, 27000);
    check(a.start == ReplicaAction::scenario && sm.holds(), "a known one after it: played and held");
    a = step(posture(PlayerState::scenario, 15, 0), false, 28000);
    check(a.start == ReplicaAction::clear && !sm.holds(), "an unknown one after a known one: cleared, not held");
    // A hold its player has plainly left (a state never received): the driver follows again after a second of motion;
    // never for a knockout or a carry.
    StateGate gate;
    gate.hold(7);
    gate.hold(8, true);
    check(gate.holds(7) && gate.posedOnly(7) && gate.holds(8) && !gate.posedOnly(8) && !gate.posedOnly(9), "the gate tells animation holds from fixed ones");
    gate.hold(7, true);
    check(!gate.posedOnly(7), "a carry or knockout on top makes it fixed");
    gate.clear();
    step(posture(PlayerState::scenario, 16, 0xABCD), false, 29000);
    gate.holdAction(7, false, sm);
    const auto oldEpisode = gate.episode(7);
    gate.clear();
    step(posture(PlayerState::scenario, 17, 0xABCD), false, 30000);
    gate.holdAction(7, false, sm);
    check(gate.posedOnly(7) && gate.episode(7) != oldEpisode, "same animation with new serial starts a fresh hold");
    gate.clear();
    step(posture(PlayerState::dead, 18, 0), false, 31000);
    gate.holdAction(7, false, sm);
    check(gate.holds(7) && !gate.posedOnly(7), "death takes priority over earlier motion");
    gate.notePosture(7, sm.shown().posture);
    gate.notePosture(8, PlayerState::downed);
    check(gate.hideTag(7) && !gate.hideTag(8), "death hides only that player, not knocked-out players");
    gate.clear();
    gate.notePosture(7, PlayerState::dead);
    check(gate.hideTag(7), "death stays hidden through a held frame");
    gate.clear();
    gate.notePosture(7, PlayerState{}.posture);
    check(!gate.hideTag(7), "respawn restores nameplate");
    PostureHoldCheck stationary;
    check(!stationary.movedOn(true, 9, 1, 2, 2, 2000000) && !stationary.movedOn(true, 9, 1, 2, 2, 4000000),
          "stale velocity alone cannot end an animation");
    PostureHoldCheck motion;
    check(!motion.movedOn(true, 1, 0, 0, 1.4f, 0), "startup at clock zero does not underflow");
    check(!motion.movedOn(true, 1, 1, 0, 0, 450000) && !motion.movedOn(true, 1, 2, 1, 0, 900000),
          "a short transition retains the animation");
    check(motion.movedOn(true, 1, 2, 1, 0, 1000000) && motion.movedOn(true, 1, 2, 1, 0, 1300000),
          "a missed normal after walking away releases even if velocity keeps dropping to zero");
    check(!motion.movedOn(true, 2, 3, 1, 0, 1400000) && !motion.movedOn(true, 2, 3.1f, 1, 0, 3100000),
          "a new animation regains its hold and ignores small drift");
    check(!motion.movedOn(false, 2, 9, 1, 8, 4500000) && !motion.movedOn(false, 2, 19, 1, 9, 6200000),
          "a carried or unconscious replica never follows a displacement");
    check(!motion.movedOn(true, 3, 0, 0, 2, 7000000) && motion.movedOn(true, 3, 2, 0, 2, 8100000) &&
          motion.movedOn(true, 3, 2, 0, 0, 8200000) && !motion.movedOn(false, 3, 2, 0, 0, 8300000),
          "release survives a stop but never overrides a carry");
    PostureHoldCheck hold;
    check(!hold.stale(true, 1.4f, 1000000) && !hold.stale(true, 1.4f, 1900000) && hold.stale(true, 1.4f, 2000000),
          "an animation hold under a player walking on for 1 s: ignored");
    check(!hold.stale(true, .3f, 2100000) && !hold.stale(true, 1.4f, 2200000), "a pause starts the count again");
    check(!hold.stale(false, 6.f, 9000000) && !hold.stale(false, 6.f, 19000000), "a knockout or a carry is never ignored");
}

// ---- the client's reader of the game module's record (adapters/larp/player_state_channel.hpp) ------------------------
void channel() {
    using namespace larp;
    StateReports r;
    PlayerStateObservation o{};
    o.version = PlayerStateObservation::currentVersion;
    o.pid = 77;
    o.epoch = 5;
    o.interval = 2;
    o.stamp = 10000;
    o.since = 9000;
    o.posture = PlayerState::ragdoll;
    o.serial = 3;
    r.take(o, 78, 5, 2, 10050);  // another process
    check(!r.next(10050, 1.0), "another game's record is not read");
    r.take(o, 77, 5, 3, 10050);  // another interval
    check(!r.next(10050, 1.0), "another interval's record is not read");
    r.take(o, 77, 5, 2, 10050);
    auto s = r.next(10050, 1.0);
    check(s && s->posture == PlayerState::ragdoll && s->serial == 3 && s->elapsedMs == 1050, "a fresh record: the state and its age");
    check(!r.next(10300, 1.0), "not again within a second");
    // A carry: the offset in game units turns into centimetres of the frame's scale, the rotation into the wire's angle.
    o.posture = PlayerState::normal;
    o.serial = 4;
    o.link = 9;
    o.linkGeneration = 2;
    o.linkRole = PlayerState::holding;
    o.linkKind = PlayerState::carry;
    o.offset[0] = .2f;
    o.offset[1] = .1f;
    o.offset[2] = .5f;
    o.rotation[2] = 90.f;
    o.stamp = 10400;
    r.take(o, 77, 5, 2, 10400);
    s = r.next(10400, 1.2);  // 1.2 m per game unit
    check(s && s->link == 9 && s->linkRole == PlayerState::holding && s->offset[2] == 60 && s->offset[0] == 24 &&
          std::abs(pstate::degrees(s->rotation[2]) - 90.f) < .01f, "the carry's offset in the server's metres");
    // A stale record: nothing (the server keeps the last state).
    check(!r.next(12000, 1.0), "a stale record sends nothing");
    // A malformed link (an offset past 3 m) goes as the posture alone.
    o.offset[1] = 9.f;
    o.stamp = 12100;
    o.serial = 5;
    r.take(o, 77, 5, 2, 12100);
    s = r.next(12100, 1.0);
    check(s && s->valid() && !s->linkRole, "an impossible carry is dropped, the posture kept");
}

// ---- name tags on the body (shared/player_tag.hpp TagAnchor::followBody) ---------------------------------------------
void tags() {
    RideAnchor roof;
    roof.remember(10, 20, 2, 10.5f, 20, 3.2f, 1000);
    check(roof.hold(true, 121000) && !roof.hold(true, 121001) && !roof.hold(false, 1001) &&
          !roof.hold(true, 999) && std::abs(20.f + roof.dx - 20.5f) < .001f,
          "short seat gap follows moving body but never a confirmed exit or stale seat");
    roof.remember(10, 20, 2, 30, 20, 3.2f, 1200);
    check(!roof.hold(true, 1201), "reject detached seat offset");
    PlayerBlipTween marker;
    PlayerBlipTween::Point p{};
    marker.retarget({}, {4,0,0}, 1000000);
    check(marker.step(1020000, p) && p.x == 2.f, "interpolate moving player marker");
    marker.retarget(p, {6,0,2}, 1030000);
    check(marker.step(1045000,p) && p.x == 4.5f && p.z == 1.f, "continue from interpolated position on a fresh sample");
    check(marker.step(1060000,p) && p.x == 6 && !marker.step(1070000,p), "stop at fresh position without overshoot");
    marker.retarget(p, {80,0,0}, 1080000);
    check(marker.step(1080001,p) && p.x == 80.f, "jump immediately on a teleport");
    marker.retarget(p, {82,0,0}, 1100000);
    marker.retarget(p, {84,0,0}, 1120000);
    check(marker.step(1120000,p) && p.x == 82.f, "same-frame refresh and draw cannot starve moving markers");
    TagAnchor t;
    check(vehicleTagHeight(.9f) > .9f && vehicleTagHeight(2.8f) > 2.8f &&
          vehicleTagHeight(NAN) == vehicleTagHeight(0.f) && vehicleTagHeight(50.f) < 2.f,
          "vehicle tags clear a roof and reject bad model bounds");
    // A player driving at 30 m/s: the tag stays exactly over the head, never trailing (the old world-point smoothing
    // trailed by about 1.35 m).
    float x = 0;
    for (std::uint64_t now = 1000; now <= 2000; now += 16) {
        t.followBody(x, 0, 10, x, 0, 11.7f, now);
        check(std::abs(t.x - x) < 1e-4f && std::abs(t.z - 11.7f) < 1e-4f, "the tag rides with the body");
        x += 30.f * .016f;
    }
    // Head bone jitter is smoothed: a 10 cm flicker for one frame moves the tag a little, not all the way.
    t.followBody(x, 0, 10, x + .1f, 0, 11.7f, 2016);
    check(t.x - x > 0.f && t.x - x < .1f, "a one-frame flicker is smoothed");
    // The body ragdolls (the head drops 1.5 m within the snap distance): it follows within a few frames.
    for (std::uint64_t now = 2032; now <= 2300; now += 16) t.followBody(x, 0, 10, x, 0, 10.2f, now);
    check(std::abs(t.z - 10.2f) < .01f, "the tag follows the head down");
    // A replica placed far away: the tag goes with it at once.
    t.followBody(500, 0, 10, 500, 0, 11.7f, 2316);
    check(std::abs(t.x - 500.f) < 1e-3f && std::abs(t.z - 11.7f) < 1e-3f, "teleport clears the old posture");
    t.followBody(501, 0, 10, 501, 0, 11.15f, 2332, false);
    check(t.x == 501.f && std::abs(t.z - 11.7f) < 1e-3f, "a missed head follows the current root without bobbing");
    t.followBody(502, 0, 10, 502, 0, 11.15f, 2450, false);
    check(t.x == 502.f && t.z < 11.3f, "after a sustained miss use the fallback offset");
    for (const auto dt : {8333u, 16667u, 33333u, 66667u}) {
        TagProjection screen;
        constexpr float px = 1.f / 1920.f, py = 1.f / 1080.f;
        std::uint64_t now = 1000000;
        screen.update(.5f, .5f, now, px, py);
        for (int i = 1; i <= 30; ++i) {
            now += dt;
            const float u = .5f + 9.f * float(i) * px;
            screen.update(u, .5f + (i % 2 ? py : -py), now, px, py);
            check(screen.x == u && std::abs(screen.y - .5f) < .81f * py, "fast horizontal run follows instantly while camera bob is damped");
        }
        for (int i = 1; i <= 30; ++i) {
            now += dt;
            const float previousX = screen.x, previousY = screen.y;
            const float u = .5f - 3.f * float(i) * px, v = .5f + 4.f * float(i) * py;
            screen.update(u, v, now, px, py);
            check(std::abs(screen.x - u) <= 3.f * px && std::abs(screen.y - v) <= 4.f * py, "bounded displacement when tracking a car");
            if (i > 3) check(std::abs((previousX - screen.x) / px - 3.f) < .01f &&
                             std::abs((screen.y - previousY) / py - 4.f) < .01f, "no alternating catch-up at constant velocity");
        }
        now += 160000;
        const float u = screen.x + px, v = screen.y + py;
        screen.update(u, v, now, px, py);
        check(screen.x == u && screen.y == v, "skip stale projections after a stall");
        screen = {};
        screen.update(u - px, v - py, now + dt, px, py);
        check(screen.x == u - px && screen.y == v - py, "seat changes and hidden frames start fresh");
    }
}
}  // namespace

int main(int argc, char **argv) try {
    if (argc != 2) return 2;
    const std::map<std::string, void (*)()> suites = {
        {"codec", codec}, {"rules", rules}, {"pairs", pairs}, {"held", held}, {"replicas", replicas}, {"machine", machine},
        {"channel", channel}, {"tags", tags},
    };
    suites.at(argv[1])();
    std::cout << "passed " << argv[1] << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
