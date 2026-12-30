// Shared police and NPC sites (0.2.43): server/police.hpp, server/population_sites.hpp, tag 18 (protocol/codec.cpp),
// the npcs.* API (server/npc_api.hpp) and PopulationWorld end to end without sockets (3 capable clients + 1 legacy).
#include "server/police.hpp"
#include "server/combat_rules.hpp"
#include "server/population_sites.hpp"
#include "server/population_world.hpp"
#include "shared/npc_behaviour.hpp"
#include "protocol/codec.hpp"
#include <cmath>
#include <cstdio>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <string>

using namespace sixm::world;
namespace npcb = sixm::npcb;

namespace {
int failures = 0;
void check(bool ok, const std::string &what) {
    if (!ok) {
        ++failures;
        std::cerr << "failed: " << what << "\n";
    }
}
Candidate player(SessionId s, float x, float y, std::string instance = "world") { return {s, {x, y, 0}, std::move(instance), 40, true}; }
WantedPlayer wanted(SessionId s, float x, int stars, bool eligible = true, std::string instance = "world", bool cars = true) {
    return {s, {x, 0, 0}, 90.f, std::move(instance), stars, eligible, 500 + s, cars};
}
PoliceConfig policeConfig() {
    PoliceConfig c;
    c.enabled = true;
    c.peds = {{0x1111, 4}, {0x2222, 2}};
    c.vehicles = {0xCA5};
    c.maxUnits = 4;
    c.pedsPerUnit = 2;
    c.spawnEveryMs = 1000;
    return c;
}
std::size_t count(const Registry &r, Kind k, SessionId owner = 0) {
    std::size_t n = 0;
    for (const auto &[id, e] : r.all()) n += e.kind == k && (!owner || e.owner == owner);
    return n;
}

/// Policy::sticky: never moved by distance, silence or a claim; its owner leaving makes it dormant (its director retires it).
void sticky() {
    Registry r;
    const auto id = r.create(Kind::policePed, Policy::sticky, 1, 0, {{0, 0, 0}, 0, {}}, "world", 7, 0);
    check(r.find(id)->owner == 7, "sticky: created for its wanted player");
    check(!r.claim(8, id, 100), "sticky: a claim never takes it");
    auto ch = r.update({player(7, 900, 0), player(8, 1, 0)}, 10000);  // owner far and silent for 10 s
    check(ch.empty() && r.find(id)->owner == 7, "sticky: no distance or lease migration");
    ch = r.update({player(8, 1, 0)}, 11000);
    check(ch.size() == 1 && r.find(id)->owner == 0 && r.find(id)->dormant, "sticky: owner left -> dormant, never handed to another player");
}

/// Wanted stars spawn units near the wanted player, owned by it; one unit per interval; car + seated officers.
void policeSpawn() {
    Registry r;
    PoliceDirector d(policeConfig(), 1);
    std::int64_t now = 0;
    auto s = d.step(r, {wanted(1, 0, 0), wanted(2, 50, 0)}, now);
    check(s.spawned.empty() && r.all().empty(), "police: nobody wanted -> no police");
    for (int i = 0; i < 6; ++i, now += 500) s = d.step(r, {wanted(1, 0, 2), wanted(2, 50, 0)}, now);
    check(d.units(1) == 2 && d.units(2) == 0, "police: 2 stars -> 2 units (" + std::to_string(d.units(1)) + ")");
    check(count(r, Kind::policeVehicle, 1) == 2 && count(r, Kind::policePed, 1) == 2,
          "police: a car (its driving officer drawn with it) and 1 riding officer per unit, owned by the wanted player");
    bool linked = true, sticky = true, far = true;
    for (const auto &[id, e] : r.all()) {
        sticky = sticky && e.policy == Policy::sticky;
        far = far && distance(e.sample.position, {0, 0, 0}) >= 69.f;
    }
    check(sticky, "police: every police entity is sticky");
    check(far, "police: spawned at least spawn_min_m from the player (fallback behind it)");
    // Rate: from zero, the second unit waits for the interval.
    Registry r2;
    PoliceDirector d2(policeConfig(), 1);
    d2.step(r2, {wanted(1, 0, 3)}, 0);
    d2.step(r2, {wanted(1, 0, 3)}, 500);
    check(d2.units(1) == 1, "police: one new unit per spawn interval");
    // Officers carry their car as the link.
    PoliceStep one = PoliceDirector(policeConfig(), 3).step(r2, {wanted(9, 0, 1)}, 0);
    for (const auto &sp : one.spawned)
        if (sp.kind == Kind::policePed) linked = linked && sp.link && r2.find(sp.link) && r2.find(sp.link)->kind == Kind::policeVehicle && sp.target == 509;
    const bool driver = one.spawned.size() == 2 && one.spawned[0].kind == Kind::policeVehicle && one.spawned[0].driverModel &&
                        (one.spawned[0].driverModel == 0x1111 || one.spawned[0].driverModel == 0x2222);
    check(linked && driver, "police: the car's driver is an officer, the other officer rides in it, chase target = the player's entity");
    // A wanted player whose game runs no server cars gets its officers on foot.
    Registry r5;
    PoliceDirector d5(policeConfig(), 4);
    d5.step(r5, {wanted(1, 0, 1, true, "world", false)}, 0);
    check(count(r5, Kind::policeVehicle) == 0 && count(r5, Kind::policePed) == 2, "police: no car capability -> on foot");
    // Without police cars: officers on foot.
    auto foot = policeConfig();
    foot.vehicles.clear();
    Registry r3;
    PoliceDirector d3(foot, 1);
    const auto fs = d3.step(r3, {wanted(1, 0, 1)}, 0);
    check(count(r3, Kind::policeVehicle) == 0 && count(r3, Kind::policePed) == 2 && fs.spawned[0].link == 0, "police: no cars -> on foot");
    // Trail: a player who drove 200 m gets units on its trail.
    Registry r4;
    PoliceDirector d4(policeConfig(), 5);
    std::int64_t t = 0;
    for (int x = 0; x <= 200; x += 10, t += 500) d4.step(r4, {wanted(1, float(x), 0)}, t);
    d4.step(r4, {wanted(1, 200, 1)}, t);
    bool onTrail = count(r4, Kind::policeVehicle) == 1;
    for (const auto &[id, e] : r4.all())
        onTrail = onTrail && std::abs(e.sample.position.y) < .01f && e.sample.position.x >= 40.f - .01f && e.sample.position.x <= 130.f + .01f;
    check(onTrail, "police: spawned on the player's trail between spawn_min_m and spawn_max_m");
}

/// Stars scale the units (capped); fewer stars retire units; 0, leaving, dying or another instance retire all.
void policeScale() {
    Registry r;
    PoliceDirector d(policeConfig(), 2);
    std::int64_t now = 0;
    for (int i = 0; i < 20; ++i, now += 500) d.step(r, {wanted(1, 0, 5)}, now);
    check(d.units(1) == 4, "police: 5 stars capped at max_units 4");
    auto s = d.step(r, {wanted(1, 0, 1)}, now += 500);
    check(d.units(1) == 1 && s.destroyed.size() == 6 && count(r, Kind::policePed) == 1, "police: 1 star -> 3 units retired (6 entities)");
    s = d.step(r, {wanted(1, 0, 0)}, now += 500);
    check(d.units(1) == 0 && r.all().empty() && s.destroyed.size() == 2, "police: 0 stars -> all retired");
    for (int i = 0; i < 4; ++i, now += 500) d.step(r, {wanted(1, 0, 2)}, now);
    d.step(r, {}, now += 500);
    check(r.all().empty(), "police: the wanted player leaves -> retired");
    for (int i = 0; i < 4; ++i, now += 500) d.step(r, {wanted(1, 0, 2)}, now);
    d.step(r, {wanted(1, 0, 2, false)}, now += 500);
    check(r.all().empty(), "police: dead / no capability -> retired");
    for (int i = 0; i < 4; ++i, now += 500) d.step(r, {wanted(1, 0, 2)}, now);
    d.step(r, {wanted(1, 0, 2, true, "race:1")}, now += 500);
    check(d.units(1) <= 1 && count(r, Kind::policePed) <= 2, "police: another instance -> the old units retired");
    // A unit whose officer the registry lost (owner gone) is retired as a whole.
    Registry r2;
    PoliceDirector d2(policeConfig(), 2);
    d2.step(r2, {wanted(1, 0, 1)}, 0);
    r2.update({player(2, 0, 0)}, 100);  // the owner is gone from the registry's view: dormant
    const auto s2 = d2.step(r2, {wanted(1, 0, 1)}, 100);
    check(!s2.destroyed.empty(), "police: a unit no longer held by its player is retired");
    PoliceConfig off = policeConfig();
    off.enabled = false;
    Registry r3;
    PoliceDirector d3(off, 1);
    d3.step(r3, {wanted(1, 0, 3)}, 0);
    check(r3.all().empty(), "police: off -> nothing");
}

SiteConfig bank() {
    SiteConfig s;
    s.name = "bank";
    s.center = {1000, 0, 0};
    s.radius = 100;
    s.despawnAfterMs = 5000;
    s.npcs = {{0xAAA, 2, 4, {1001, 0, 0}, 90, npcb::stand, 0}, {0xBBB, -1, 3, {1005, 2, 0}, 180, npcb::guard, 0},
              {0xCCC, 0, 1, {1010, 5, 0}, 0, npcb::scenario, 0x1234}};
    return s;
}

/// A site's NPCs exist while a player is within its radius, owned by the nearest player, and go after despawn_after_s.
void sites() {
    Registry r;
    SiteDirector d({bank()}, 3);
    auto s = d.step(r, {player(1, 0, 0)}, 0);
    check(s.spawned.empty() && !d.list()[0].active, "sites: nobody near -> inactive");
    s = d.step(r, {player(1, 950, 0), player(2, 1020, 0)}, 500);
    check(s.spawned.size() == 3 && d.list()[0].active && s.activity.size() == 1 && s.activity[0].second, "sites: a player within radius activates it");
    const auto ids = d.site("bank")->npcs;
    check(ids.size() == 3 && r.find(ids[0])->model == 0xAAA && r.find(ids[0])->look == 2 && r.find(ids[0])->sample.heading == 90.f,
          "sites: placements keep model, outfit, heading");
    check(r.find(ids[1])->look < 3, "sites: random outfit within the model's count");
    check(s.spawned[2].behaviour == npcb::scenario && s.spawned[2].arg == 0x1234, "sites: behaviour and arg");
    check(r.find(ids[0])->owner == 2, "sites: the nearest player owns");
    check(d.siteOf(ids[1]) == "bank", "sites: siteOf");
    // Extras: only at an active site; removed now; gone with the site.
    SiteStep x;
    const auto extra = d.add("bank", {0xDDD, 0, 1, {1003, 0, 0}, 0, npcb::stand, 0}, r, {player(2, 1020, 0)}, 600, x);
    check(extra && d.site("bank")->npcs.size() == 4 && x.spawned.size() == 1, "sites: a resource adds an NPC at an active site");
    check(!d.add("nope", {0xDDD}, r, {}, 600, x), "sites: unknown site refused");
    SiteStep rm;
    check(d.remove(ids[0], r, rm) && rm.destroyed.size() == 1 && !r.find(ids[0]), "sites: remove a fixed NPC");
    check(!d.remove(424242, r, rm), "sites: remove of a non-site entity refused");
    // The same person in a new body (fell through the world): the same spot, a new id, listed in the same place.
    SiteStep again;
    const auto old = d.site("bank")->npcs[0];
    const auto fresh = d.replace(old, r, {player(2, 1020, 0)}, 700, again);
    check(fresh && fresh != old && !r.find(old) && r.find(fresh)->sample.position.x == 1005 && r.find(fresh)->owner == 2 &&
              again.destroyed == std::vector<EntityId>{old} && again.spawned.size() == 1 && d.site("bank")->npcs[0] == fresh && d.siteOf(fresh) == "bank",
          "sites: replace puts a new body on the same spot");
    check(!d.replace(424242, r, {}, 700, again), "sites: only a site's own people");
    // Players leave: after despawn_after_s every NPC goes and the site is inactive.
    d.step(r, {player(1, 0, 0)}, 1000);
    check(d.site("bank")->active && r.all().size() == 3, "sites: kept during the despawn delay");
    s = d.step(r, {player(1, 0, 0)}, 6500);
    check(!d.site("bank")->active && r.all().empty() && s.destroyed.size() == 3 && !s.activity.back().second, "sites: despawned after the delay");
    SiteStep y;
    check(!d.add("bank", {0xDDD}, r, {}, 7000, y), "sites: no extras while inactive");
    // Re-activation: the fixed placements come back (new ids).
    s = d.step(r, {player(1, 990, 0)}, 7500);
    check(s.spawned.size() == 3, "sites: re-activation spawns the fixed NPCs again");
    // Another instance does not activate it.
    Registry r2;
    SiteDirector d2({bank()}, 3);
    d2.step(r2, {player(1, 1000, 0, "home:1")}, 0);
    check(r2.all().empty(), "sites: a player in another instance does not activate it");
}

/// Inside a site with ambient models, the pedestrian director spawns those models; outside, the preset's.
void zones() {
    PopulationConfig c;
    c.enabled = true;
    c.models = {{0x1, 1}};
    c.zones = {{"world", {0, 0, 0}, 200, {{0x5017D1E7, 1}}}};
    c.spots = {{50, 0, 0}, {1050, 0, 0}};
    PopulationDirector d(c, 1);
    Registry r;
    for (std::int64_t t = 0; t < 10000; t += 500) d.step(r, {player(1, 0, 0), player(2, 1000, 0)}, t);
    bool inZone = false, outside = false, wrong = false;
    for (const auto &[id, e] : r.all()) {
        const bool in = distance(e.sample.position, {0, 0, 0}) <= 200;
        inZone |= in && e.model == 0x5017D1E7;
        outside |= !in && e.model == 0x1;
        wrong |= (in && e.model != 0x5017D1E7) || (!in && e.model != 0x1);
    }
    check(inZone && outside && !wrong, "zones: zone models inside, preset models outside");
    // Site NPCs are not the pedestrian director's (it neither counts nor despawns them).
    Registry r2;
    SiteDirector s({bank()}, 1);
    s.step(r2, {player(1, 1000, 0)}, 0);
    PopulationConfig c2 = c;
    c2.pedsPerArea = 1;
    PopulationDirector d2(c2, 1);
    for (std::int64_t t = 0; t < 30000; t += 500) d2.step(r2, {player(1, 1000, 0)}, t);
    check(s.site("bank")->npcs.size() == 3, "zones: the pedestrian director leaves site NPCs alone");
}

void behaviour() {
    using namespace sixm::npcb;
    check(parseBehaviour("stand")->behaviour == stand && parseBehaviour("guard")->behaviour == guard, "behaviour: stand, guard");
    check(parseBehaviour("wander:25")->behaviour == wanderArea && parseBehaviour("wander:25")->arg == 25, "behaviour: wander:<m>");
    check(parseBehaviour("scenario:0xA1B2C3D4")->arg == 0xA1B2C3D4u, "behaviour: scenario hash");
    check(!parseBehaviour("wander:0") && !parseBehaviour("scenario:") && !parseBehaviour("dance"), "behaviour: bad text refused");
    check(behaviourText(wanderArea, 25) == "wander:25" && behaviourText(scenario, 0x1234) == "scenario:0x00001234", "behaviour: text");
    check(parseState("hands_up") == handsUp && parseState("dead") == dead && !parseState("sleep") && std::string(stateName(cower)) == "cower",
          "behaviour: states");
}

std::string hex(const sixm::Bytes &b) {
    static const char *d = "0123456789abcdef";
    std::string out;
    for (auto c : b) out += d[c >> 4], out += d[c & 15];
    return out;
}
/// Tag 18 golden bytes, round trips, placement rules.
void codec() {
    using namespace sixm;
    Message p{sixm::Kind::pose};
    p.session = 1, p.entity = 2, p.generation = 3, p.tick = 4;
    p.hasBehaviour = true;
    p.behaviour = {2, 1, 0x1234, 9, 7};
    const auto pb = encode(p);
    check(hex(pb) == "09" "0100000000000000" "0200000000000000" "0300000000000000" "0400000000000000"
                     "00000000" "00000000" "00000000" "0000000000000000"
                     "121600" "02" "01" "34120000" "0900000000000000" "0700000000000000",
          "codec: pose + tag 18 golden bytes (" + hex(pb) + ")");
    const auto pd = decode(pb);
    check(pd.hasBehaviour && pd.behaviour.behaviour == 2 && pd.behaviour.state == 1 && pd.behaviour.arg == 0x1234 &&
              pd.behaviour.link == 9 && pd.behaviour.target == 7, "codec: tag 18 round trip");
    Message e{sixm::Kind::enter};
    e.session = 1, e.entity = 2, e.generation = 3, e.tick = 4;
    e.hasIdentity = true;
    e.identity = {6, 0x1111, 0, 1};
    e.hasOwnership = true;
    e.ownership = {5, 1, npcb::chase};
    e.hasBehaviour = true;
    e.behaviour = {2, 0, 0, 10, 20};
    const auto ed = decode(encode(e));
    check(ed.identity.kind == 6 && ed.ownership.intent == npcb::chase && ed.hasBehaviour && ed.behaviour.target == 20, "codec: police enter round trip");
    Message own{sixm::Kind::own};
    own.session = 1, own.entity = 2, own.generation = 3;
    own.hasOwnership = true;
    own.ownership = {4, 1, 5};
    own.hasBehaviour = true;
    own.behaviour = {5, 0, 0, 0, 0};
    check(decode(encode(own)).behaviour.behaviour == 5, "codec: own + tag 18");
    Message bad{sixm::Kind::intent};
    bad.hasBehaviour = true;
    bool threw = false;
    try { (void)encode(bad); } catch (const ProtocolError &) { threw = true; }
    check(threw, "codec: tag 18 only on enter, pose, own");
    // A wrong length is refused; on a record kind that does not carry it, tag 18 is an unknown tag (skipped).
    auto wrong = pb;
    wrong[pb.size() - 22 - 2] = 21;
    threw = false;
    try { (void)decode(wrong); } catch (const ProtocolError &) { threw = true; }
    check(threw, "codec: tag 18 of the wrong length refused");
    Message l{sixm::Kind::leaveScope};
    l.session = 1, l.entity = 2, l.generation = 3;
    auto lb = encode(l);
    lb.insert(lb.end(), {18, 1, 0, 0xAA});
    check(!decode(lb).hasBehaviour, "codec: tag 18 elsewhere skipped");
    // Pedestrian records are unchanged (no tag 18 unless set).
    Message plain{sixm::Kind::pose};
    plain.session = 1, plain.entity = 2, plain.generation = 3, plain.tick = 4;
    check(encode(plain).size() == pb.size() - 25, "codec: records without tag 18 unchanged");
}

/// PopulationWorld end to end: 3 capable players (1 wanted) + 1 legacy; police units owned by the wanted player's game,
/// seen by the others with tag 18; a bank site via the npcs.* API; set_state reaches every screen.
void wire() {
    using namespace sixm;
    PopulationSettings ps;
    ps.enabled = true;
    ps.seed = 7;
    ps.director.models = {{0x2D0764B63AE0CB7Eull, 5}};
    ps.director.pedsPerArea = 0;  // no pedestrians: police and sites only
    ps.police = policeConfig();
    ps.sites = {bank()};
    Id next = 1000;
    PopulationWorld w(ps, [&] { return ++next; });
    auto pl = [](Id s, float x, bool capable, int stars = 0) {
        PopulationWorld::Player p;
        p.session = s, p.at = {x, 0, 0}, p.heading = 90, p.instance = "world", p.capable = capable, p.active = true;
        p.wanted = stars, p.entity = 100 + s, p.traffic = capable;
        return p;
    };
    // Heat and Dev, Testing: two players six metres apart, one witnessed shot, foot patrol only.
    {
        auto foot=ps;
        foot.sites.clear();
        foot.police.vehicles.clear();
        foot.police.spawnMin=70;
        foot.police.spawnMax=80;
        Id seq=5000;
        PopulationWorld test(foot,[&]{return ++seq;});
        combat::Config cfg{};
        combat::WantedBook wanted(&cfg);
        check(wanted.raise("1",1,"witnessed shooting",10000),"witness accepted");
        std::vector<PopulationWorld::Player> pair={pl(1,0,true,wanted.dispatchLevel("1")),pl(2,6,true)};
        std::map<Id,std::set<Id>> officers;
        Message poses{sixm::Kind::ownedSamples};
        poses.session=1;
        for (auto &out:test.tick(pair,10000,true)) {
            const auto &m=out.record;
            if(m.kind!=sixm::Kind::enter || m.identity.kind!=entityPolicePed) continue;
            officers[out.session].insert(m.entity);
            if(out.session==1 && m.hasOwnership && m.ownership.role==1)
                poses.owned.push_back({m.entity,m.ownership.grant,m.position.x,m.position.y,m.position.z,m.position.heading});
        }
        check(poses.owned.size()==2 && officers[2].empty(),"only the owner sees officers before the first pose");
        test.samples(1,poses,10050);
        for (auto &out:test.tick(pair,10100,false)) {
            const auto &m=out.record;
            if(m.kind==sixm::Kind::enter && m.identity.kind==entityPolicePed)
                officers[out.session].insert(m.entity);
        }
        check(officers[1].size()==2 && officers[1]==officers[2],"witness and bystander receive the same two police officers");
        wanted.clear("1","arrested",10500);
        pair[0].wanted=wanted.dispatchLevel("1");
        test.tick(pair,10500,true);
        check(test.police().total()==0,"arrest retires the shared patrol");
    }
    std::vector<PopulationWorld::Player> players = {pl(1, 0, true, 2), pl(2, 20, true), pl(3, 40, true), pl(4, 10, false, 3)};
    struct Seen { std::uint8_t kind{}; bool owner{}; Id grant{}; std::uint8_t intent{}, behaviour{}, state{}; Id link{}, target{}; float x{}; std::uint64_t driver{}; std::string look; };
    std::map<Id, std::map<Id, Seen>> seen;
    std::size_t legacy = 0;
    std::int64_t now = 0;
    auto run = [&](int ticks) {
        for (int t = 0; t < ticks; ++t, now += 50) {
            for (auto &out : w.tick(players, now, now % 500 == 0)) {
                const auto &m = out.record;
                if (out.session == 4) ++legacy;
                auto &b = seen[out.session];
                if (m.kind == sixm::Kind::enter) {
                    b[m.entity] = {m.identity.kind, m.hasOwnership && m.ownership.role == 1, m.hasOwnership ? m.ownership.grant : 0,
                                   m.hasOwnership ? m.ownership.intent : std::uint8_t(0)};
                    b[m.entity].x = m.position.x;
                    if (m.hasDress) b[m.entity].driver = m.dress.driverModel, b[m.entity].look = m.dress.look;
                } else if (m.kind == sixm::Kind::own) {
                    b[m.entity].owner = m.ownership.role == 1;
                    if (b[m.entity].owner) b[m.entity].grant = m.ownership.grant, b[m.entity].intent = m.ownership.intent;
                } else if (m.kind == sixm::Kind::leaveScope || m.kind == sixm::Kind::destroy) {
                    b.erase(m.entity);
                    continue;
                }
                if (m.hasBehaviour && b.count(m.entity)) {
                    auto &s = b[m.entity];
                    s.behaviour = m.behaviour.behaviour, s.state = m.behaviour.state, s.link = m.behaviour.link, s.target = m.behaviour.target;
                }
            }
            if (t % 4 == 0)
                for (auto &[session, book] : seen) {
                    Message s{sixm::Kind::ownedSamples};
                    s.session = session;
                    for (auto &[entity, b] : book)
                        if (b.owner && s.owned.size() < 32) s.owned.push_back({entity, b.grant, b.x, 0, 0, 0, 0, 0, 0});
                    if (!s.owned.empty()) w.samples(session, s, now);
                }
        }
    };
    run(80);  // 4 s
    check(legacy == 0, "wire: the legacy client gets no police (even wanted)");
    std::size_t officers = 0, cars = 0, chase = 0, driven = 0;
    for (const auto &[id, s] : seen[1]) {
        officers += s.kind == entityPolicePed && s.owner;
        cars += s.kind == entityNpcVehicle && s.owner;
        driven += s.kind == entityNpcVehicle && s.owner && s.intent == intentDriveChase && (s.driver == 0x1111 || s.driver == 0x2222);
        chase += s.kind == entityPolicePed && s.intent == npcb::chase && s.behaviour == npcb::chase && s.target == 101 && s.link &&
                 seen[1].count(s.link) && seen[1][s.link].kind == entityNpcVehicle;
    }
    check(driven == 2, "wire: police cars go as NPC cars with an officer driving, intent drive-chase");
    check(cars == 2 && officers == 2 && chase == 2, "wire: the wanted player's game runs 2 units, officers ride in their cars (" +
                                                       std::to_string(cars) + " cars, " + std::to_string(officers) + " officers, " +
                                                       std::to_string(chase) + " chasing)");
    bool same = true;
    for (Id v : {2, 3}) {
        std::size_t n = 0;
        for (const auto &[id, s] : seen[1])
            if (auto it = seen[v].find(id); it != seen[v].end() && !it->second.owner && it->second.kind == s.kind && it->second.target == s.target) ++n;
        same = same && n == 4;
    }
    check(same, "wire: the other players see the same police (same ids, kinds, target)");
    // 0.2.43 fix: a police car's siren is on every screen (look state slot), and its paint is the first owner's read.
    bool sirens = true;
    Id policeCar = 0;
    for (Id v : {1, 2, 3})
        for (const auto &[id, s] : seen[v])
            if (s.kind == entityNpcVehicle && s.driver) sirens = sirens && s.look == "5AD10002:00000001", policeCar = id;
    check(sirens && policeCar, "wire: police cars carry the siren on (5AD10002:00000001) for every viewer");
    {
        Message paint{sixm::Kind::carUpdate};
        paint.session = 1;
        paint.entity = policeCar;
        paint.text = "FDB508CB:00000005,5AD10001:12345678";
        const auto outs = w.carLook(1, paint);
        bool shared = !outs.empty();
        for (const auto &o : outs) shared = shared && o.record.text == "FDB508CB:00000005,5AD10002:00000001";
        check(shared, "wire: the owner's paint of a police car goes to the others, siren kept, a reported radio dropped");
        paint.text = "FDB508CB:00000009";
        check(w.carLook(1, paint).empty(), "wire: first report wins for police cars too");
    }
    // Stars drop to 0: every screen loses them.
    players[0].wanted = 0;
    run(20);
    std::size_t left = 0;
    for (Id v : {1, 2, 3})
        for (const auto &[id, s] : seen[v]) left += s.kind == entityPolicePed || s.kind == entityNpcVehicle;
    check(left == 0 && w.police().total() == 0, "wire: wanted 0 -> police gone everywhere");
    // The wanted player leaves: its police go, never to another player.
    players[0].wanted = 3;
    run(60);
    check(w.police().units(1) == 3, "wire: 3 stars -> 3 units");
    players.erase(players.begin());
    seen.erase(1);
    run(20);
    left = 0;
    for (Id v : {2, 3})
        for (const auto &[id, s] : seen[v]) left += s.kind == entityPolicePed || s.kind == entityNpcVehicle;
    check(left == 0 && w.police().total() == 0, "wire: the wanted player left -> its police retired, not handed on");
    // Sites through the API.
    NpcApi &api = w;
    check(api.npcSites().size() == 1 && !api.npcSites()[0].active, "api: the bank is listed, inactive");
    check(!api.npcSpawn({"bank", 0xDDD, 0, 1002, 0, 0, 0, "stand"}).error.empty(), "api: spawn at an inactive site refused");
    players[0].at = {990, 0, 0};
    players[1].at = {1010, 0, 0};
    run(40);
    const auto sitesNow = api.npcSites();
    check(sitesNow[0].active && sitesNow[0].npcs.size() == 3, "api: the bank is active with its 3 NPCs");
    const auto list = api.npcList("bank");
    check(list.size() == 3 && list[1].behaviour == "guard" && list[2].behaviour == "scenario:0x00001234" && list[0].state == "normal",
          "api: list shows behaviours and states");
    bool everyone = true;
    for (const auto &n : list)
        for (Id v : {2, 3}) everyone = everyone && seen[v].count(n.entity);
    check(everyone, "api: both players have every bank NPC (same ids)");
    const auto teller = list[0].entity;
    check(api.npcSetState(teller, "hands_up").error.empty(), "api: set_state hands_up");
    check(!api.npcSetState(teller, "sleep").error.empty() && !api.npcSetState(999999, "cower").error.empty(), "api: bad state / entity refused");
    run(4);
    check(seen[2][teller].state == npcb::handsUp && seen[3][teller].state == npcb::handsUp, "api: every screen (owner too) gets the state");
    const auto added = api.npcSpawn({"bank", 0xDDD, 0, 1003, 1, 0, 45, "wander:10"});
    check(added.error.empty() && added.entity, "api: spawn an extra NPC (" + added.error + ")");
    check(!api.npcSpawn({"bank", 0xDDD, 0, 5000, 0, 0, 0, "stand"}).error.empty(), "api: spawn outside the site refused");
    check(!api.npcSpawn({"bank", 0xDDD, 0, 1003, 0, 0, 0, "chase"}).error.empty(), "api: chase is the police's");
    run(20);
    check(seen[2].count(added.entity) && seen[3].count(added.entity), "api: the extra reaches both players");
    check(api.npcList("bank").size() == 4 && api.npcList("").size() == 4, "api: list includes the extra");
    check(api.npcRemove(added.entity).error.empty(), "api: remove the extra");
    run(4);
    check(!seen[2].count(added.entity) && !seen[3].count(added.entity), "api: removed on every screen");
    check(!api.npcRemove(teller + 5000).error.empty(), "api: remove of an unknown entity refused");
    check(legacy == 0, "wire: the legacy client never got anything");
}
}  // namespace

/// 0.2.43 fix (two-client test 2026-12-18: arrested by cops only his game had): the arrest is the server's. Its
/// own officer within 3 m of a still player on foot for 3 s: arrested once; moving, driving or no officer near: never.
void policeArrest() {
    auto cfg = policeConfig();
    cfg.vehicles.clear();  // officers on foot
    Registry r;
    PoliceDirector d(cfg, 7);
    std::int64_t now = 0;
    auto at = [](WantedPlayer w, float speed, bool foot) { w.speed = speed; w.onFoot = foot; return w; };
    d.step(r, {at(wanted(1, 0, 1), 0, true)}, now);
    check(d.units(1) == 1, "arrest: a unit came");
    // Nobody near yet (spawned 70 m away): no arrest however long the player stands.
    bool any = false;
    for (int i = 0; i < 10; ++i) any |= !d.step(r, {at(wanted(1, 0, 1), 0, true)}, now += 500).arrested.empty();
    check(!any, "arrest: no officer within 3 m -> nothing");
    // The owner's game brings an officer to the player.
    for (auto &[id, e] : r.all())
        if (e.kind == Kind::policePed) { const_cast<Entity &>(e).sample.position = {1.5f, 0, 0}; break; }
    check(d.step(r, {at(wanted(1, 0, 1), 3.f, true)}, now += 500).arrested.empty(), "arrest: a running player is not arrested");
    check(d.step(r, {at(wanted(1, 0, 1), 0, false)}, now += 500).arrested.empty(), "arrest: a player in a car is not arrested");
    std::vector<SessionId> got;
    for (int i = 0; i < 8 && got.empty(); ++i) got = d.step(r, {at(wanted(1, 0, 1), .2f, true)}, now += 500).arrested;
    check(got == std::vector<SessionId>{1}, "arrest: still on foot with an officer near for 3 s -> arrested");
    check(d.step(r, {at(wanted(1, 0, 1), .2f, true)}, now += 500).arrested.empty(), "arrest: once (the hold starts again)");
    // Cleared by the caller: the units go.
    d.step(r, {at(wanted(1, 0, 0), .2f, true)}, now += 500);
    check(d.units(1) == 0 && count(r, Kind::policePed) == 0, "arrest: stars cleared -> the police retire");
    auto off = cfg;
    off.arrest = false;
    Registry r2;
    PoliceDirector d2(off, 7);
    d2.step(r2, {at(wanted(1, 0, 1), 0, true)}, 0);
    for (auto &[id, e] : r2.all()) const_cast<Entity &>(e).sample.position = {0, 0, 0};
    bool arrested = false;
    for (std::int64_t t = 500; t < 10000; t += 500) arrested |= !d2.step(r2, {at(wanted(1, 0, 1), 0, true)}, t).arrested.empty();
    check(!arrested, "arrest: off in the config -> never");
    // 0.2.43 review fix 7: seated in any car is not on foot (before: only a shared traffic car counted, so a player in its
    // own or a story car was arrested in the seat).
    check(onFootForArrest(false, false, false, false) && onFootForArrest(false, false, true, false), "on foot: nothing says seated");
    check(!onFootForArrest(true, false, false, false), "a shared traffic car's seat (tag 17) is not on foot");
    check(!onFootForArrest(false, true, false, false), "a SixM car's seat is not on foot");
    check(!onFootForArrest(false, false, true, true), "any car the game reports (weapon state inVehicle) is not on foot");
    check(onFootForArrest(false, false, false, true), "an older client (no weapon state seen): only the seats the server knows");
}

/// 0.2.43 r3 review (wanted players saw almost no server police): police and pedestrians share a game's 32 NPC slots.
/// The registry hands a player's farthest pedestrians on (or returns them) when its police take it past maxOwnedPeds; a
/// viewer is sent at most 32 people: what it runs, then police, then the nearest pedestrians.
void pedBudget() {
    RegistryConfig rc;  // as SixM Online runs it (gameplay.cpp, PopulationSettings)
    rc.ownerRadius = 200, rc.maxOwned = 64, rc.maxOwnedPeds = 30, rc.maxOwnedVehicles = 30;
    Registry r(rc);
    const std::vector<Candidate> alone = {player(7, 0, 0)};
    std::vector<EntityId> peds;
    for (int i = 0; i < 28; ++i)  // 25-70 m out, as the Online preset spawns them
        peds.push_back(r.create(Kind::npcPed, Policy::nearest, 1, 0, {{25.f + float(i) * 1.6f, 0, 0}, 0, {}}, "world", 0, 0, alone));
    check(r.ownedOfClass(7, false) == 28, "budget: 28 pedestrians run by the lone player");
    std::vector<EntityId> police;
    for (int i = 0; i < 8; ++i)  // 4 stars: 4 units of 2 officers on foot, 70-160 m out
        police.push_back(r.create(Kind::policePed, Policy::sticky, 0x1111, 0, {{0, 80.f + float(i) * 10.f, 0}, 0, {}}, "world", 7, 0));
    check(r.ownedOfClass(7, false) == 36, "budget: police come on top (36: more than the game shows)");
    // A pedestrian in a fight (claimed) stays with its fighter.
    check(!r.claim(7, peds.back(), 100, 10000), "budget: the farthest is claimed (a fight), already its own");
    std::vector<OwnerChange> changes;
    const auto all = [](const Entity &) { return true; };
    auto gone = r.shedPeds(7, {0, 0, 0}, alone, 200, &changes, all);
    check(gone.size() == 6 && changes.empty(), "budget: alone, its 6 farthest free pedestrians are returned for removal (" +
                                                   std::to_string(gone.size()) + ")");
    bool farthest = true;
    for (const auto id : gone) farthest = farthest && id != peds.back() && r.find(id)->sample.position.x >= 25.f + 20.f * 1.6f;
    check(farthest, "budget: the farthest go, never the one in a fight");
    for (const auto id : gone) r.destroy(id);
    check(r.ownedOfClass(7, false) == 30 && count(r, Kind::policePed, 7) == 8, "budget: 30 run by it, all 8 officers kept");
    // Two more officers: with another player near and room, its pedestrians go to that player instead.
    for (int i = 0; i < 2; ++i) r.create(Kind::policePed, Policy::sticky, 0x1111, 0, {{0, 150, 0}, 0, {}}, "world", 7, 0);
    const std::vector<Candidate> two = {player(7, 0, 0), player(8, 30, 0)};
    changes.clear();
    gone = r.shedPeds(7, {0, 0, 0}, two, 20000, &changes, all);
    check(gone.empty() && changes.size() == 2 && changes[0].to == 8 && changes[1].to == 8, "budget: handed to the nearby player with room");
    check(r.ownedOfClass(7, false) == 30 && r.ownedOfClass(8, false) == 2, "budget: 30 and 2");
    // Nothing removable and nobody else: the pedestrians stay (never a site NPC removed).
    r.create(Kind::policePed, Policy::sticky, 0x1111, 0, {{0, 160, 0}, 0, {}}, "world", 7, 0);
    gone = r.shedPeds(7, {0, 0, 0}, alone, 20000, &changes, [](const Entity &) { return false; });
    check(gone.empty() && r.ownedOfClass(7, false) == 31, "budget: nothing removable: kept");

    // What one viewer is sent: 3 of its own, 30 copied pedestrians (25-70 m), another player's 8 officers (70-160 m).
    Registry v(rc);
    std::map<EntityId, std::uint32_t> visible;
    std::vector<EntityId> own, copies, cops;
    for (int i = 0; i < 3; ++i) own.push_back(v.create(Kind::npcPed, Policy::sticky, 1, 0, {{0, 100.f + float(i), 0}, 0, {}}, "world", 1, 0));
    for (int i = 0; i < 30; ++i) copies.push_back(v.create(Kind::npcPed, Policy::sticky, 1, 0, {{25.f + float(i) * 1.5f, 5, 0}, 0, {}}, "world", 2, 0));
    for (int i = 0; i < 8; ++i) cops.push_back(v.create(Kind::policePed, Policy::sticky, 0x1111, 0, {{-70.f - float(i) * 11.f, 0, 0}, 0, {}}, "world", 2, 0));
    const auto car = v.create(Kind::npcVehicle, Policy::sticky, 9, 0, {{10, 0, 0}, 0, {}}, "world", 2, 0);
    for (const auto &[id, e] : v.all()) visible[id] = e.generation;
    auto drop = pedsOverBudget(v, 1, {0, 0, 0}, visible, {}, 32);
    std::set<EntityId> dropped(drop.begin(), drop.end());
    bool copiesFarthest = dropped.size() == 9;
    for (int i = 0; i < 30; ++i) copiesFarthest = copiesFarthest && (dropped.count(copies[std::size_t(i)]) != 0) == (i >= 21);
    check(copiesFarthest, "budget: the 9 farthest copied pedestrians make way (" + std::to_string(dropped.size()) + ")");
    bool kept = !dropped.count(car);
    for (const auto id : own) kept = kept && !dropped.count(id);
    for (const auto id : cops) kept = kept && !dropped.count(id);
    check(kept, "budget: its own, every officer (even at 150 m) and cars stay");
    check(pedsOverBudget(v, 1, {0, 0, 0}, visible, {}, 64).empty(), "budget: within the budget nothing goes");
    // A shown pedestrian is not swapped for a slightly nearer new one (no flicker at the edge).
    const std::set<EntityId> shownSet(copies.begin(), copies.begin() + 20);
    std::map<EntityId, std::uint32_t> edge = visible;
    edge.erase(copies[20]);  // 31 copies in view: 20 shown nearest + copies[21] shown at the edge + one new nearer
    const auto shownAt = [&](EntityId id) { return shownSet.count(id) != 0 || id == copies[21]; };
    drop = pedsOverBudget(v, 1, {0, 0, 0}, edge, shownAt, 32);
    check(std::find(drop.begin(), drop.end(), copies[21]) == drop.end(), "budget: the shown one at the edge stays");
}

/// PopulationWorld end to end with the Online preset's numbers: a lone player with 28 pedestrians around it gets 4 stars;
/// its game is sent every officer and never more than 32 people; another player near it too.
void policeSlots() {
    using namespace sixm;
    PopulationSettings ps;
    ps.enabled = true;
    ps.seed = 11;
    ps.ownerRadius = 200;
    ps.maxOwned = 64;  // as gameplay.cpp sets it
    ps.director.models = {{0x2D0764B63AE0CB7Eull, 5}};
    ps.director.pedsPerArea = 28;
    ps.director.spawnMin = 25, ps.director.spawnMax = 70, ps.director.spawnsPerStep = 4;
    for (int i = 0; i < 60; ++i) {  // pavement all round, 30-66 m out
        const float a = float(i) * 0.1047f * 2.f, d = 30.f + float(i % 10) * 4.f;
        ps.director.spots.push_back({std::sin(a) * d, std::cos(a) * d, 0});
    }
    ps.police = policeConfig();
    ps.police.vehicles.clear();  // on foot: 2 officers a unit, 8 at 4 stars
    ps.police.spawnMin = 70, ps.police.spawnMax = 160;
    Id next = 5000;
    PopulationWorld w(ps, [&] { return ++next; });
    auto pl = [](Id s, float x, int stars = 0) {
        PopulationWorld::Player p;
        p.session = s, p.at = {x, 0, 0}, p.heading = 0, p.instance = "world", p.capable = true, p.active = true;
        p.wanted = stars, p.entity = 100 + s, p.traffic = false;
        return p;
    };
    std::vector<PopulationWorld::Player> players = {pl(1, 0)};
    struct Seen { std::uint8_t kind{}; bool owner{}; Id grant{}; float x{}, y{}; };
    std::map<Id, std::map<Id, Seen>> seen;
    std::size_t most = 0;
    std::int64_t now = 0;
    auto run = [&](int ticks) {
        for (int t = 0; t < ticks; ++t, now += 50) {
            for (auto &out : w.tick(players, now, now % 500 == 0)) {
                const auto &m = out.record;
                auto &b = seen[out.session];
                if (m.kind == sixm::Kind::enter) {
                    b[m.entity] = {m.identity.kind, m.hasOwnership && m.ownership.role == 1, m.hasOwnership ? m.ownership.grant : 0,
                                   m.position.x, m.position.y};
                } else if (m.kind == sixm::Kind::own) {
                    b[m.entity].owner = m.ownership.role == 1;
                    if (b[m.entity].owner) b[m.entity].grant = m.ownership.grant;
                } else if (m.kind == sixm::Kind::leaveScope || m.kind == sixm::Kind::destroy) {
                    b.erase(m.entity);
                }
            }
            for (auto &[session, book] : seen) {
                std::size_t people = 0;
                for (const auto &[id, s] : book) people += s.kind == entityPolicePed || s.kind == entityPed;
                most = std::max(most, people);
            }
            if (t % 4 == 0)
                for (auto &[session, book] : seen) {
                    Message s{sixm::Kind::ownedSamples};
                    s.session = session;
                    for (auto &[entity, b] : book)
                        if (b.owner && s.owned.size() < 32) s.owned.push_back({entity, b.grant, b.x, b.y, 0, 0, 0, 0, 0});
                    if (!s.owned.empty()) w.samples(session, s, now);
                }
        }
    };
    const auto people = [&](Id session, std::uint8_t kind) {
        std::size_t n = 0;
        for (const auto &[id, s] : seen[session]) n += s.kind == kind;
        return n;
    };
    run(400);  // 20 s
    check(people(1, entityPed) == 28 && people(1, entityPolicePed) == 0, "slots: 28 pedestrians around the lone player (" +
                                                                                std::to_string(people(1, entityPed)) + ")");
    players[0].wanted = 4;
    run(200);  // 10 s: 4 units
    check(people(1, entityPolicePed) == 8, "slots: its game is sent all 8 officers (" + std::to_string(people(1, entityPolicePed)) + ")");
    check(people(1, entityPed) + people(1, entityPolicePed) <= 32 && w.registry().ownedOfClass(1, false) <= 30,
          "slots: at most 30 run by it and 32 sent (" + std::to_string(people(1, entityPed)) + " pedestrians)");
    check(w.pedsShed > 0, "slots: pedestrians made way for the police");
    // Another player arrives (not wanted): it sees the same 8 officers, and at most 32 people.
    players.push_back(pl(2, 10));
    run(200);
    check(people(2, entityPolicePed) == 8, "slots: the other player sees all 8 officers (" + std::to_string(people(2, entityPolicePed)) + ")");
    check(people(1, entityPolicePed) == 8, "slots: the wanted player still has them");
    check(most <= 32, "slots: no game was ever sent more than 32 people (" + std::to_string(most) + ")");
}

int main(int argc, char **argv) {
    const std::map<std::string, std::function<void()>> suites = {
        {"sticky", sticky}, {"police_spawn", policeSpawn}, {"police_scale", policeScale}, {"sites", sites},
        {"zones", zones},   {"behaviour", behaviour},     {"codec", codec},              {"wire", wire},
        {"police_arrest", policeArrest}, {"ped_budget", pedBudget}, {"police_slots", policeSlots}};
    if (argc > 1) {
        auto it = suites.find(argv[1]);
        if (it == suites.end()) return 2;
        it->second();
    } else {
        for (const auto &[n, f] : suites) f();
    }
    if (failures) return 1;
    std::puts("passed all");
    return 0;
}
