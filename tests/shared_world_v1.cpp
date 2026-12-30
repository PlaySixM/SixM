// Shared world v1 (feature/shared-world-v1): NPC combat (server/npc_combat.hpp), in-place hand-over (tag 254), adopted
// robbery clerks, crew dispatch (server/crew_dispatch.hpp), the client's relay (client/npc_combat.hpp) and the game
// module's pure rules (adapters/larp/npc_roles.hpp, npc_fight_roles.hpp). Pure logic, every platform.
#include "adapters/larp/npc_fight_roles.hpp"
#include "adapters/larp/npc_roles.hpp"
#include "client/npc_combat.hpp"
#include "client/npc_entities.hpp"
#include "protocol/codec.hpp"
#include "server/crew_dispatch.hpp"
#include "server/npc_combat.hpp"
#include "server/population_world.hpp"
#include "shared/host_profile.hpp"
#include <cstdio>
#include <iostream>
#include <map>
#include <set>
#include <string>

using namespace sixm::world;
using sixm::Id;
namespace npcb = sixm::npcb;
using sixm::Message;

namespace {
int failures = 0;
void check(bool ok, const std::string &what) {
    if (!ok) {
        ++failures;
        std::cerr << "failed: " << what << "\n";
    }
}
Sample at(float x, float y, Vec3 v = {}) { return {{x, y, 0}, 0, v}; }
Candidate player(SessionId s, float x, float y) { return {s, {x, y, 0}, "world", 40, true}; }

/// Registry: a claim's hold (a fight holds longer than a touch) and a pinned body.
void registry() {
    Registry r;
    const auto e = r.create(Kind::npcPed, Policy::nearest, 1, 0, at(0, 0), "world", 0, 0, {player(1, 10, 0), player(2, 30, 0)});
    check(r.find(e)->owner == 1, "registry: nearest owns");
    check(r.claim(2, e, 100, 10000).has_value() && r.find(e)->owner == 2, "registry: a claim takes it");
    check(!r.claim(1, e, 5000).has_value() && r.find(e)->owner == 2, "registry: another claim within the fight's hold is refused");
    check(r.claim(1, e, 10200, 10000).has_value() && r.find(e)->owner == 1, "registry: after the hold another claim wins");
    // Distance migration waits for the hold too (the owner keeps sampling).
    std::vector<Candidate> far = {player(1, 200, 0), player(2, 5, 0)};
    check(r.submit(1, e, r.find(e)->grant, at(0, 0), 12500) == SampleResult::accepted, "registry: the owner samples");
    check(r.update(far, 13500).empty() && r.find(e)->owner == 1, "registry: no distance migration during a fight's hold");
    const auto v = r.find(e)->poseVersion;
    check(r.pin(e, at(3, 4, {5, 0, 0}), 13000), "registry: pin");
    const auto *b = r.find(e);
    check(b->policy == Policy::none && b->sample.position.x == 3 && b->sample.velocity.x == 0 && b->poseVersion == v + 1,
          "registry: a pinned body is server state, at rest, sent once more");
    check(!r.claim(2, e, 30000).has_value(), "registry: a body is never claimed");
    check(r.update({player(2, 5, 0)}, 60000).empty() && r.find(e)->owner == 1, "registry: a body never migrates (its owner keeps it)");
}

/// NpcCombat: engage, forwarded hits, body states, credits once, bodies go together.
void combat() {
    Registry r;
    NpcCombatConfig c;
    c.enabled = true;
    c.bodyStayMs = 5000;
    c.maxBodies = 2;
    NpcCombat f(c);
    const auto e = r.create(Kind::npcPed, Policy::nearest, 1, 0, at(0, 0), "world", 0, 0, {player(1, 10, 0)});
    check(!NpcCombat({}).engage(r, 2, e, {5, 0, 0}, "world", EngageReason::aim, 0).ok, "combat: off by default");
    auto g = f.engage(r, 2, e, {500, 0, 0}, "world", EngageReason::shot, 100);
    check(!g.ok && std::string(g.reason) == "out-of-range", "combat: an engage from afar is refused");
    g = f.engage(r, 2, e, {10, 0, 0}, "other", EngageReason::shot, 100);
    check(!g.ok && std::string(g.reason) == "other-instance", "combat: another instance");
    g = f.engage(r, 2, e, {10, 0, 0}, "world", EngageReason::melee, 100);
    check(!g.ok, "combat: a swing needs to be close");
    g = f.engage(r, 2, e, {3, 0, 0}, "world", EngageReason::shot, 100);
    check(g.ok && g.change && g.change->to == 2 && g.change->from == 1 && r.find(e)->owner == 2, "combat: the attacker owns it");
    const auto grant = r.find(e)->grant;
    g = f.engage(r, 3, e, {3, 0, 0}, "world", EngageReason::aim, 200);
    check(!g.ok && std::string(g.reason) == "held" && g.owner == 2, "combat: a second attacker is held off");
    auto route = f.hit(r, 3, e, 300);
    check(route.forward && route.owner == 2, "combat: the second attacker's hit goes to the owner");
    route = f.hit(r, 2, e, 300);
    check(!route.forward && std::string(route.reason) == "own", "combat: the owner's own hits are its game's");
    auto b = f.body(r, 3, e, grant, npcb::dead, at(1, 1), 3, 400);
    check(!b.ok && std::string(b.reason) == "not-owner", "combat: only the owner reports the body");
    b = f.body(r, 2, e, grant - 1, npcb::dead, at(1, 1), 3, 400);
    check(!b.ok && std::string(b.reason) == "stale-grant", "combat: an old grant is refused");
    b = f.body(r, 2, e, grant, npcb::handsUp, at(1, 1), 0, 400);
    check(!b.ok, "combat: hands up is not a body state");
    b = f.body(r, 2, e, grant, npcb::ragdoll, at(1, 1), 0, 400);
    check(b.ok && b.changed && !b.died, "combat: ragdoll");
    b = f.body(r, 2, e, grant, npcb::dead, at(2, 0), 3, 500);
    check(b.ok && b.died && b.credit == 3 && f.dead(e), "combat: dead, the forwarded attacker credited");
    check(r.find(e)->policy == Policy::none && r.find(e)->sample.position.x == 2, "combat: the body is pinned where it fell");
    b = f.body(r, 2, e, grant, npcb::normal, at(2, 0), 0, 600);
    check(!b.ok, "combat: a body does not get up");
    check(!f.engage(r, 2, e, {3, 0, 0}, "world", EngageReason::shot, 600).ok && !f.hit(r, 2, e, 600).forward, "combat: a body is no target");
    // A killer that never hit it gets nothing; credit once per entity.
    const auto e2 = r.create(Kind::npcPed, Policy::nearest, 1, 0, at(50, 0), "world", 0, 0, {player(2, 50, 0)});
    b = f.body(r, 2, e2, r.find(e2)->grant, npcb::dead, at(50, 0), 9, 700);
    check(b.ok && b.died && !b.credit, "combat: a killer that never fought it is not credited");
    const auto e3 = r.create(Kind::npcPed, Policy::nearest, 1, 0, at(60, 0), "world", 0, 0, {player(2, 60, 0)});
    f.engage(r, 2, e3, {60, 0, 0}, "world", EngageReason::melee, 800);
    b = f.body(r, 2, e3, r.find(e3)->grant, npcb::dead, at(60, 0), 2, 20000);
    check(b.ok && !b.credit, "combat: the killer's last hit must be recent");
    // Bodies: the oldest beyond maxBodies goes first, the rest after bodyStayMs, all at once.
    check(f.bodies() == 3, "combat: three bodies");
    const auto gone = f.expire(r, 20001);
    check(gone.size() == 2 && !r.find(e) && !r.find(e2) && r.find(e3), "combat: expired and over-cap bodies removed together");
    check(f.expire(r, 25001).size() == 1 && !r.find(e3), "combat: the last body after its stay");
    // Police officers (sticky): never claimed, hits forwarded to their wanted player.
    const auto cop = r.create(Kind::policePed, Policy::sticky, 1, 0, at(0, 0), "world", 7, 0);
    g = f.engage(r, 2, cop, {3, 0, 0}, "world", EngageReason::shot, 30000);
    check(!g.ok && std::string(g.reason) == "sticky" && f.hit(r, 2, cop, 30000).owner == 7, "combat: police stay with their player");
}

void crossingDriver() {
    using namespace sixm;
    PopulationSettings ps;
    ps.enabled = ps.combat.enabled = ps.handover = true;
    ps.director.models = {{0x2D0764B63AE0CB7Eull, 5}};
    ps.director.spots = {{30,30,0}};
    Id next = 700;
    PopulationWorld w(ps,[&]{return ++next;});
    std::vector<PopulationWorld::Player> players(2);
    for (auto &p : players) {
        p.session = &p == &players.front() ? 1 : 2;
        p.at = {p.session == 1 ? 10.f : 0.f,0,0};
        p.capable = p.active = p.combat = p.traffic = p.handover = true;
    }
    Id target{}, grant{}, newGrant{};
    bool visible = false;
    auto tick = [&](int now) {
        for (const auto &o : w.tick(players,now,now % 500 == 0)) {
            const auto &m = o.record;
            if (o.session == 1 && m.kind == sixm::Kind::enter && m.hasOwnership) {
                target = m.entity;
                grant = m.ownership.grant;
            }
            if (o.session == 2 && m.kind == sixm::Kind::enter) visible = true;
            if (o.session == 2 && m.kind == sixm::Kind::own && m.ownership.role == 1) {
                check(m.hasHandover && m.entity == target, "driver: keep the same walker");
                newGrant = m.ownership.grant;
            }
        }
        if (target && !newGrant) {
            Message s{sixm::Kind::ownedSamples};
            s.session = 1;
            s.owned.push_back({target,grant,30,30,0,0,0,0,0});
            w.samples(1,s,now);
        }
    };
    for (int now=0; now<=7000; now+=50) tick(now);
    check(visible && grant && !newGrant,"driver: second client sees a copy");
    auto &driver = players.back();
    driver.at = {30,25,0};
    driver.onFoot = false;
    tick(7050);
    driver.drive = Sample{driver.at,0,{15,0,0}};
    tick(7100);
    driver.drive->velocity = {0,15,0};
    driver.drive->position.z = 4;
    tick(7150);
    check(!newGrant, "driver: no takeover by passengers, passing cars or on a bridge");
    driver.drive->position = driver.at;
    tick(7200);
    check(newGrant && newGrant != grant && !w.deaths, "driver: expected contact transfers authority without damage");
    check(!w.npcBody({1,target,grant,npcb::dead,30,30,0,0,0}).ok, "driver: previous owner cannot kill the walker");
    check(w.npcBody({2,target,newGrant,npcb::ragdoll,30,30,0,0,0}).ok, "driver: actual knockdown accepted");
}

/// The population world: engage, forwarded hits, bodies on every capable screen, loot once, bodies gone together.
void combatWire() {
    using namespace sixm;
    PopulationSettings ps;
    ps.enabled = true;
    ps.seed = 11;
    ps.combat.enabled = true;
    ps.combat.bodyStayMs = 3000;
    ps.handover = true;
    ps.director.models = {{0x2D0764B63AE0CB7Eull, 5}};
    for (int i = 0; i < 8; ++i) ps.director.spots.push_back({30.f + float(i), 30.f, 0.f});
    Id next = 1000;
    PopulationWorld w(ps, [&] { return ++next; });
    check(w.npcCombat() && w.handover() && !w.robberyClerks() && !w.crewDispatch(), "combat-wire: switches");
    auto pl = [](Id s, float x, bool capable, Id entity) {
        PopulationWorld::Player p;
        p.session = s, p.at = {x, 0, 0}, p.instance = "world", p.capable = capable, p.active = true, p.entity = entity;
        p.combat = p.handover = capable && s != 3;  // session 3: a 0.2.43 client (no v1 bits)
        return p;
    };
    std::vector<PopulationWorld::Player> players = {pl(1, 0, true, 501), pl(2, 10, true, 502), pl(3, 20, true, 503), pl(4, 5, false, 504)};
    struct Seen { Id grant{}; bool owner{}; std::uint8_t state{}; bool handover{}; float x{}; };
    std::map<Id, std::map<Id, Seen>> seen;
    std::map<Id, std::int64_t> destroyedAt;
    std::size_t legacy = 0;
    std::int64_t now = 0;
    auto run = [&](int ticks) {
        for (int t = 0; t < ticks; ++t, now += 50) {
            for (auto &out : w.tick(players, now, now % 500 == 0)) {
                const auto &m = out.record;
                if (out.session == 4) ++legacy;
                auto &book = seen[out.session];
                if (m.kind == sixm::Kind::enter) book[m.entity] = {m.hasOwnership ? m.ownership.grant : 0, m.hasOwnership && m.ownership.role == 1};
                if (m.kind == sixm::Kind::own) {
                    auto &s = book[m.entity];
                    s.owner = m.ownership.role == 1;
                    if (s.owner) s.grant = m.ownership.grant;
                    s.handover = m.hasHandover;
                    if (m.hasHandover) check(m.ownership.role == 1, "combat-wire: tag 254 only on own role 1");
                }
                if ((m.kind == sixm::Kind::pose || m.kind == sixm::Kind::enter) && m.hasBehaviour) book[m.entity].state = m.behaviour.state;
                if (m.kind == sixm::Kind::pose) book[m.entity].x = m.position.x;
                if (m.kind == sixm::Kind::destroy) {
                    book.erase(m.entity);
                    destroyedAt[out.session] = now;
                }
            }
            if (t % 4 == 0)
                for (auto &[session, book] : seen) {
                    Message s{sixm::Kind::ownedSamples};
                    s.session = session;
                    for (auto &[entity, b] : book)
                        if (b.owner && b.state != npcb::dead) s.owned.push_back({entity, b.grant, 30, 30, 0, 0, 0, 0, 0});
                    if (!s.owned.empty()) w.samples(session, s, now);
                }
        }
    };
    run(60);
    // The NPC 1 runs nearest to the spots... pick any entity and its owner.
    Id target{}, owner{};
    for (auto &[session, book] : seen)
        for (auto &[entity, b] : book)
            if (b.owner && !target) target = entity, owner = session;
    check(target != 0, "combat-wire: an NPC with an owner");
    const Id attacker = owner == 2 ? 1 : 2;
    // A 0.2.43 client cannot engage; a capable one can.
    check(!w.npcEngage(3, target, 30, 30, 0, "", 2).error.empty(), "combat-wire: a client without the bit cannot engage");
    check(w.npcEngage(attacker, target, 30, 31, 0, "", 2).error.empty(), "combat-wire: engage accepted");
    run(2);
    check(seen[attacker][target].owner && seen[attacker][target].handover, "combat-wire: the attacker owns it, with tag 254");
    check(!seen[owner][target].owner, "combat-wire: the old owner was told");
    const Id third = attacker == 1 ? 2 : 1;  // the old owner now attacks too: forwarded
    check(w.npcHitRoute(third, target) == attacker, "combat-wire: the second attacker's hit goes to the new owner");
    check(w.npcHitRoute(attacker, target) == 0, "combat-wire: the owner's own hit stays in its game");
    // Death: the owner names the second attacker by its player entity.
    const Id thirdEntity = third == 1 ? 501 : 502;
    auto body = w.npcBody({attacker, target, seen[attacker][target].grant, npcb::dead, 30, 30, 0, 90, thirdEntity});
    check(body.ok && body.died && body.credit == third, "combat-wire: died, the second attacker credited");
    check(!w.npcBody({attacker, target, seen[attacker][target].grant, npcb::dead, 30, 30, 0, 90, thirdEntity}).credit,
          "combat-wire: credited once");
    run(4);
    check(seen[1][target].state == npcb::dead && seen[2][target].state == npcb::dead && seen[3][target].state == npcb::dead,
          "combat-wire: every capable screen shows it dead (a 0.2.43 client too)");
    check(legacy == 0, "combat-wire: the client without population gets nothing");
    destroyedAt.clear();
    run(70);  // past the body's stay
    check(!seen[1].count(target) && !seen[2].count(target) && !seen[3].count(target), "combat-wire: the body is gone everywhere");
    check(destroyedAt.size() >= 3 && destroyedAt[1] == destroyedAt[2] && destroyedAt[2] == destroyedAt[3],
          "combat-wire: the body went for everyone in the same tick");
    check(w.deaths == 1 && w.killsCredited == 1 && w.bodiesRemoved >= 1, "combat-wire: counters");
}

/// The cafe clerk (12-24): his owner's game had no floor yet, he fell and died of it. A new one at once; a killing counts.
void placedPeople() {
    using namespace sixm;
    PopulationSettings ps;
    ps.enabled = true;
    ps.combat.enabled = true;
    ps.director.models = {{0x2D0764B63AE0CB7Eull, 5}};
    ps.director.spots = {{900.f, 900.f, 0.f}};
    SiteConfig cafe;
    cafe.name = "cafe", cafe.center = {0, 0, 0}, cafe.radius = 100;
    cafe.npcs = {{0xAAA, 0, 1, {5, 0, 0}, 90, npcb::stand, 0}};
    ps.sites = {cafe};
    Id next = 1000;
    PopulationWorld w(ps, [&] { return ++next; });
    PopulationWorld::Player p;
    p.session = 1, p.entity = 501, p.instance = "world", p.capable = p.active = p.peds = p.combat = true;
    std::int64_t now = 0;
    std::map<Id, Id> grants;  // what this player's game shows, and the grant of what it runs
    float z = 0;
    const auto run = [&](std::int64_t ms) {
        for (const auto end = now + ms; now < end; now += 50) {
            for (auto &out : w.tick({p}, now, now % 500 == 0)) {
                const auto &m = out.record;
                if (m.kind == sixm::Kind::enter || m.kind == sixm::Kind::own) grants[m.entity] = m.ownership.grant;
                if (m.kind == sixm::Kind::destroy) grants.erase(m.entity);
            }
            Message s{sixm::Kind::ownedSamples};
            s.session = 1;
            for (auto &[entity, grant] : grants) s.owned.push_back({entity, grant, 5, 0, z, 90, 0, 0, 0});
            if (!s.owned.empty()) w.samples(1, s, now);
        }
    };
    const auto clerk = [&] { const auto v = w.npcList("cafe"); return v.size() == 1 ? v[0] : PopulationWorld::NpcInfo{}; };
    run(2000);
    const auto first = clerk();
    check(first.entity && grants.count(first.entity), "placed: the clerk stands there");
    check(w.npcBody({1, first.entity, grants[first.entity], npcb::dead, 5, 0, -19, 90, 0}).ok, "placed: his owner reports the fall");
    const auto second = clerk();
    check(second.entity && second.entity != first.entity && second.state == "normal" && second.z == 0, "placed: a new one stands there at once");
    run(1000);
    check(!grants.count(first.entity) && grants.count(second.entity), "placed: every game takes the old one away and shows the new one");
    z = -19;
    run(4000);
    check(clerk().entity == second.entity, "placed: below the floor: his own game has 5 s to put him back");
    run(4000);
    z = 0;
    const auto third = clerk();
    check(third.entity && third.entity != second.entity, "placed: then the server does");
    run(1000);
    check(w.npcEngage(1, third.entity, 5, 1, 0, "", 2).error.empty() &&
              w.npcBody({1, third.entity, grants[third.entity], npcb::dead, 5, 0, 0, 90, 0}).died && clerk().state == "dead",
          "placed: somebody fought him: he is dead");
    PopulationWorld w2(ps, [&] { return ++next; });
    now = 0;
    for (int i = 0; i < 6; ++i) {
        for (int k = 0; k < 20; ++k, now += 50)
            for (auto &out : w2.tick({p}, now, now % 500 == 0))
                if (out.record.kind == sixm::Kind::enter || out.record.kind == sixm::Kind::own) grants[out.record.entity] = out.record.ownership.grant;
        const auto v = w2.npcList("cafe");
        if (v.size() == 1) w2.npcBody({1, v[0].entity, grants[v[0].entity], npcb::dead, 5, 0, -19, 90, 0});
    }
    check(w2.putBackTotal == 3 && w2.npcList("cafe")[0].state == "dead", "placed: three times a minute, then he is dead, got " + std::to_string(w2.putBackTotal));
}

/// Tag 254: round trip, only on own role 1, skipped by a reader that does not know it.
void handover() {
    using namespace sixm;
    using sixm::Kind;
    Message m{Kind::own};
    m.session = 3, m.entity = 9, m.generation = 2;
    m.hasOwnership = true;
    m.ownership = {5, 1, 1};
    m.hasHandover = true;
    m.handover = {1, 2, 3, 45, .5f, -.25f, 0};
    const auto bytes = encode(m);
    const auto d = decode(bytes);
    check(d.hasHandover && d.handover.x == 1 && d.handover.heading == 45 && d.handover.vy == -.25f, "handover: round trip");
    Message bad = m;
    bad.ownership.role = 0;
    bool threw = false;
    try { (void)encode(bad); } catch (const ProtocolError &) { threw = true; }
    check(threw, "handover: not on a release (role 0)");
    Message enter{Kind::enter};
    enter.hasHandover = true;
    threw = false;
    try { (void)encode(enter); } catch (const ProtocolError &) { threw = true; }
    check(threw, "handover: only on own");
    // A 0.2.43 reader: an own record with tag 254 decodes, the tag skipped (decode skips tags it does not know; here the
    // tag is known, so emulate by checking the bytes end with tag 254 of 28 bytes).
    check(bytes.size() >= 31 && bytes[bytes.size() - 31] == handoverTag, "handover: tag 254, 28 bytes, last");
    check(npcCombatCapability == 1073741824 && npcHandoverCapability == 536870912 && robberyClerkCapability == 268435456 &&
              crewDispatchCapability == 134217728,
          "handover: the v1 bits");
    const Id used[] = {1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536, 131072, 262144, 524288};
    bool clear = true;
    for (Id u : used) clear = clear && !(u & (npcCombatCapability | npcHandoverCapability | robberyClerkCapability | crewDispatchCapability));
    check(clear, "handover: the v1 bits collide with nothing in use");
    check(compat::describe(npcCombatCapability | crewDispatchCapability) == "npc-combat,crew-dispatch", "handover: capability names");
}

/// An adopted robbery clerk: kind 9, only to clerk-capable games, sticky to the robber, gone when it leaves.
void clerk() {
    using namespace sixm;
    using sixm::Kind;
    PopulationSettings ps;
    ps.enabled = true;
    ps.seed = 5;
    ps.robberyClerks = true;
    ps.director.models = {{0x2D0764B63AE0CB7Eull, 5}};
    Id next = 2000;
    PopulationWorld w(ps, [&] { return ++next; });
    auto pl = [](Id s, float x, bool clerks) {
        PopulationWorld::Player p;
        p.session = s, p.at = {x, 0, 0}, p.instance = "world", p.capable = true, p.active = true, p.entity = 600 + s, p.clerks = clerks;
        return p;
    };
    std::vector<PopulationWorld::Player> players = {pl(1, 0, true), pl(2, 15, true), pl(3, 10, false)};
    std::map<Id, std::map<Id, std::uint8_t>> kinds;  // session -> entity -> tag 13 kind
    std::map<Id, std::map<Id, Id>> grants;
    std::int64_t now = 0;
    auto run = [&](int ticks) {
        for (int t = 0; t < ticks; ++t, now += 50)
            for (auto &out : w.tick(players, now, now % 500 == 0)) {
                const auto &m = out.record;
                if (m.kind == Kind::enter && m.hasIdentity) {
                    kinds[out.session][m.entity] = m.identity.kind;
                    if (m.hasOwnership && m.ownership.role == 1) grants[out.session][m.entity] = m.ownership.grant;
                }
                if (m.kind == Kind::destroy || m.kind == Kind::leaveScope) kinds[out.session].erase(m.entity);
            }
    };
    run(2);
    check(!w.npcAdopt({3, 0xABCD1234u, 0x2D0764B63AE0CB7Eull, 12, 0, 0, 0}).error.empty(), "clerk: a client without the bit cannot adopt");
    check(!w.npcAdopt({1, 0xABCD1234u, 0x2D0764B63AE0CB7Eull, 100, 0, 0, 0}).error.empty(), "clerk: too far from the robber");
    const auto r = w.npcAdopt({1, 0xABCD1234u, 0x2D0764B63AE0CB7Eull, 3, 0, 0, 90});
    check(r.error.empty() && r.entity, "clerk: adopted");
    check(w.npcAdopt({1, 0xABCD1234u, 0x2D0764B63AE0CB7Eull, 3, 0, 0, 90}).entity == r.entity, "clerk: a repeat is the same clerk");
    check(!w.npcAdopt({2, 0xABCD1234u, 0x2D0764B63AE0CB7Eull, 14, 0, 0, 90}).error.empty(), "clerk: one per site");
    run(2);
    check(kinds[1][r.entity] == entityAdoptedPed && grants[1].count(r.entity), "clerk: the robber runs it (kind 9, tag 14)");
    // Crime witnesses (0.2.43 final review): the server NPC behind a "crime-witnessed" <npc>, and which game runs it.
    const auto seen = w.npcWitness(r.entity);
    check(w.sharedNpcs() && seen && seen->owner == 1 && seen->alive && seen->instance.empty() && seen->x == 3,
          "witness: the clerk is a server NPC its robber's game runs, in the open world (\"\")");
    check(!w.npcWitness(987654321) && !w.npcWitness(601), "witness: an unknown id or a player's entity is no NPC");
    PopulationWorld off(PopulationSettings{}, [&] { return ++next; });
    check(!off.sharedNpcs() && !off.npcWitness(r.entity), "witness: population off: no shared NPCs, no witness");
    // Others see it once the robber's game reported it.
    Message s{Kind::ownedSamples};
    s.session = 1;
    s.owned.push_back({r.entity, grants[1][r.entity], 3, 0, 0, 90, 0, 0, 0});
    w.samples(1, s, now);
    run(2);
    check(kinds[2][r.entity] == entityAdoptedPed, "clerk: a capable game sees the same clerk (kind 9)");
    check(!kinds[3].count(r.entity), "clerk: a game without the bit never gets it (it keeps its own clerk)");
    const auto list = w.npcList("robbery:abcd1234");
    check(list.size() == 1 && list[0].entity == r.entity && list[0].behaviour == "stand", "clerk: listed for online.robberies as a teller");
    check(w.npcSetState(r.entity, "hands_up").error.empty(), "clerk: hands up for everyone");
    check(!w.npcBody({2, r.entity, 1, npcb::flee, 3, 0, 0, 0, 0}).ok, "clerk: only its robber reports it");
    check(w.npcBody({1, r.entity, grants[1][r.entity], npcb::flee, 3, 0, 0, 0, 0}).ok, "clerk: the robber's engine: it flees");
    // The robber walks away: it goes.
    players[0].at = {400, 0, 0};
    run(12);
    check(!kinds[2].count(r.entity) && w.npcList("robbery:abcd1234").empty(), "clerk: gone when its robber left");
    // npc-release and npcs.remove.
    players[0].at = {0, 0, 0};
    run(2);
    const auto r2 = w.npcAdopt({1, 0x11112222u, 0x2D0764B63AE0CB7Eull, 2, 0, 0, 0});
    check(r2.error.empty() && !w.npcRelease(2, r2.entity).error.empty() && w.npcRelease(1, r2.entity).error.empty(), "clerk: released by its robber");
    const auto r3 = w.npcAdopt({1, 0x33334444u, 0x2D0764B63AE0CB7Eull, 2, 0, 0, 0});
    check(r3.error.empty() && w.npcRemove(r3.entity).error.empty(), "clerk: removed by the resource");
}

/// Crew dispatch: who is a crew, what each player is told, only on change.
void crew() {
    CrewConfig c;
    c.crewDispatch = true;
    c.nativeDispatchOff = true;
    CrewDispatch d(c);
    auto p = [](std::uint64_t s, float x, int wanted, bool capable = true, std::string inst = "world") {
        return CrewPlayer{s, 100 + s, x, 0, 0, inst, wanted, capable};
    };
    const auto police = [](std::uint64_t s) { return s != 3; };
    auto v = d.step({p(1, 0, 2), p(2, 20, 0), p(3, 40, 0)}, 1000, police);
    check(v.size() == 1 && v[1].crew.empty() && v[1].stars == 2 && v[1].dispatchOff, "crew: alone: no crew, dispatch off where police serve");
    v = d.step({p(1, 0, 2), p(2, 20, 2), p(3, 40, 0)}, 20000, police);
    check(v.size() == 2 && v[1].crew == std::vector<std::uint64_t>{102} && v[2].crew == std::vector<std::uint64_t>{101}, "crew: two wanted together");
    v = d.step({p(1, 0, 2), p(2, 20, 2), p(3, 40, 0)}, 20500, police);
    check(v.empty(), "crew: nothing new, nothing sent");
    v = d.step({p(1, 0, 2), p(2, 20, 2), p(3, 40, 3)}, 90000, police);
    check(v.empty(), "crew: a later episode (outside the window) is its own; 3, alone without police, is told nothing");
    v = d.step({p(1, 0, 2), p(2, 500, 2), p(3, 40, 3)}, 91000, police);
    check(v.size() == 2 && v[1].crew.empty() && v[2].crew.empty(), "crew: too far apart");
    v = d.step({p(1, 0, 0), p(2, 500, 0), p(3, 40, 0)}, 92000, police);
    check(v.size() == 2 && v[1].stars == 0 && !v[1].dispatchOff, "crew: cleared");
    v = d.step({p(5, 0, 2, false), p(6, 1, 2)}, 100000, police);
    check(!v.count(5) && v[6].crew == std::vector<std::uint64_t>{105}, "crew: a client without the bit is named but never told");
    // The population world's notice.
    sixm::PopulationSettings ps;
    ps.enabled = true;
    ps.director.models = {{0x2D0764B63AE0CB7Eull, 5}};
    ps.crew = c;
    ps.police.enabled = true;
    ps.police.peds = {{0x2D0764B63AE0CB7Eull, 1}};
    Id next = 3000;
    sixm::PopulationWorld w(ps, [&] { return ++next; });
    auto pl = [](Id s, float x, int wanted) {
        sixm::PopulationWorld::Player q;
        q.session = s, q.at = {x, 0, 0}, q.instance = "world", q.capable = true, q.active = true, q.entity = 700 + s, q.crew = true,
        q.wanted = wanted;
        return q;
    };
    std::string text;
    for (auto &out : w.tick({pl(1, 0, 2), pl(2, 10, 2)}, 0, true))
        if (out.record.kind == sixm::Kind::notice && out.session == 1) text = out.record.text;
    check(text.find("\"name\":\"police.crew\"") != std::string::npos && text.find("\"crew\":[702]") != std::string::npos &&
              text.find("\"stars\":2") != std::string::npos && text.find("\"dispatch_off\":true") != std::string::npos,
          "crew: the notice " + text);
    sixm::NpcCombatClient client(sixm::populationCapability | sixm::crewDispatchCapability, 701);
    check(client.notice(text) && client.crewList() == std::vector<std::uint64_t>{702} && client.stars() == 2 && client.dispatchOff(),
          "crew: the client reads it");
    sixm::NpcCombatV1 rec{};
    client.fill(rec, 9, 1);
    check(rec.valid() && rec.crewCount == 1 && rec.crew[0] == 702 && rec.stars == 2 &&
              (rec.flags & sixm::NpcCombatV1::flagDispatchOff) && (rec.flags & sixm::NpcCombatV1::flagCrew),
          "crew: into the game's record");
}

/// The client relay: npc.hit into the record, the game's events into commands.
void client() {
    using namespace sixm;
    NpcCombatClient c(populationCapability | npcCombatCapability | robberyClerkCapability, 77);
    check(!NpcCombatClient(populationCapability, 1).notice(R"({"t":"event","name":"npc.hit","data":{"entity":5,"damage":20}})") ||
              NpcCombatClient(populationCapability, 1).hitsReceived == 0,
          "client: npc.hit ignored without the bit");
    check(c.notice(R"({"t":"event","name":"npc.hit","script":false,"data":{"attacker":42,"damage":25,"entity":1001,"kind":"m","weapon":2725352035}})"),
          "client: npc.hit");
    check(c.hits().size() == 1 && c.hits()[0].entity == 1001 && c.hits()[0].attacker == 42 && c.hits()[0].damage == 25 &&
              c.hits()[0].melee == 1 && c.hits()[0].weapon == 2725352035u && c.hits()[0].serial == 1,
          "client: the hit's fields");
    for (int i = 0; i < 20; ++i) c.notice(R"({"name":"npc.hit","data":{"entity":7,"damage":5}})");
    NpcCombatV1 r{};
    c.fill(r, 1, 2);
    check(r.hitCount == 16 && r.hitSerial == 21 && r.hits[15].serial == 21 && r.self == 77 && (r.flags & NpcCombatV1::flagCombat) &&
              (r.flags & NpcCombatV1::flagClerks) && !(r.flags & NpcCombatV1::flagHandover),
          "client: the newest 16 hits, flags as granted");
    NpcEventV1 e{};
    e.type = NpcEventV1::engage;
    e.entity = 9;
    e.reason = NpcEventV1::reasonShot;
    check(c.event(e, 0, 0, 0, 0, 1000) == "npc-engage 9 s", "client: engage");
    check(c.event(e, 0, 0, 0, 0, 1500).empty() && c.event(e, 0, 0, 0, 0, 2000) == "npc-engage 9 s", "client: engage at most once a second");
    e.type = NpcEventV1::hit;
    e.weapon = 0x1B06D571;
    e.hits = 1;
    check(c.event(e, 0, 0, 0, 0, 2000).empty() && c.event(e, 0, 0, 0, 0, 2010).empty(), "client: hits coalesce");
    auto lines = c.flush(2050);
    check(lines.size() == 1 && lines[0] == "npc-hit 9 1b06d571 2 f", "client: one npc-hit for both");
    check(c.flush(2060).empty(), "client: nothing pending");
    e = {};
    e.type = NpcEventV1::body;
    e.entity = 9, e.grant = 4, e.state = 4, e.other = 42;
    check(c.event(e, 1.5f, -2, 3, 90, 3000) == "npc-body 9 4 4 1.50 -2.00 3.00 90.0 42", "client: body");
    e = {};
    e.type = NpcEventV1::adopt;
    e.other = 0xABCD1234u, e.model = 0x2D0764B63AE0CB7Eull;
    check(c.event(e, 1, 2, 3, 4, 3000) == "npc-adopt abcd1234 2D0764B63AE0CB7E 1.00 2.00 3.00 4.0", "client: adopt");
    e = {};
    e.type = NpcEventV1::release;
    e.entity = 15;
    check(c.event(e, 0, 0, 0, 0, 3000) == "npc-release 15", "client: release");
    NpcCombatClient noClerks(populationCapability | npcCombatCapability, 1);
    e.type = NpcEventV1::adopt, e.other = 1, e.model = 1;
    check(noClerks.event(e, 0, 0, 0, 0, 0).empty(), "client: no adoption without the bit");
    HeadlessFighter f;
    auto b = f.damage(9, 3, 42, 30);
    check(b && b->state == npcb::ragdoll && !b->other, "client: headless first hit ragdolls");
    check(!f.damage(9, 3, 42, 30), "client: still ragdoll, nothing new");
    b = f.damage(9, 3, 43, 50);
    check(b && b->state == npcb::dead && b->other == 43 && !f.damage(9, 3, 42, 10), "client: dead at 100, the last damager named");
    // The event ring.
    NpcEventRing ring;
    std::uint64_t run = 0;
    std::uint32_t seenSerial = 0;
    for (int i = 0; i < 40; ++i) {
        NpcEventV1 x{};
        x.type = NpcEventV1::engage;
        x.entity = std::uint64_t(i);
        ring.push(x);
    }
    ring.record.run = 7;
    std::vector<std::uint64_t> got;
    forNewEvents(ring.record, run, seenSerial, [&](const NpcEventV1 &x) { got.push_back(x.entity); });
    check(got.size() == 32 && got.front() == 8 && got.back() == 39 && seenSerial == 40, "client: the newest 32 events, oldest first");
    got.clear();
    forNewEvents(ring.record, run, seenSerial, [&](const NpcEventV1 &x) { got.push_back(x.entity); });
    check(got.empty(), "client: nothing new");

    // Crime witnesses (2026-12-18 follow-up): an NPC this game runs saw another player's crime -> "crime-witnessed".
    NpcEventV1 w{};
    w.type = NpcEventV1::witness;
    w.entity = 501;  // the witnessing NPC
    w.other = 88;    // the criminal's player entity
    w.reason = 1;    // shooting
    NpcCombatClient pop(populationCapability, 77);  // with the server's pedestrians only (no v1 bits)
    check(pop.event(w, 0, 0, 0, 0, 1000).empty(), "witness: nothing while the server does not take the reports (an older server)");
    pop.setWitness(true);
    check(pop.event(w, 0, 0, 0, 0, 1000) == "crime-witnessed 88 0 1 501", "witness: the criminal, any generation, the crime, the NPC");
    NpcEventV1 self = w;
    self.other = 77;
    check(pop.event(self, 0, 0, 0, 0, 1000).empty(), "witness: never this player itself (its own game's law decides)");
    NpcEventV1 bad = w;
    bad.reason = 9;
    check(pop.event(bad, 0, 0, 0, 0, 1000).empty(), "witness: an unknown crime is dropped");
    bad = w;
    bad.entity = 0;
    check(pop.event(bad, 0, 0, 0, 0, 1000).empty(), "witness: no NPC, no report");
}

/// The game module's rules.
void game() {
    using namespace sixm;
    using namespace sixm::larp;
    // In-place hand-over: a live ped switches role; v0: a live one is released. 0.2.43 world-sync fix: one not live yet
    // only changes role, with or without the hand-over (it is shown nowhere: no re-creation queued behind the others).
    WorldEntitiesV1 rec{};
    rec.count = 2;
    rec.entries[0] = {};
    rec.entries[0].entity = 1, rec.entries[0].generation = 1, rec.entries[0].kind = 5, rec.entries[0].role = 1, rec.entries[0].model = 9;
    rec.entries[1] = rec.entries[0];
    rec.entries[1].entity = 2;
    std::vector<npc::Held> held = {{1, 1, 0, 9, 0, false}, {2, 1, 0, 9, 0, true}};
    auto p = npc::plan(held, rec, {}, true, {}, true);
    check(p.convert.size() == 2 && p.convert[0].first == 1 && p.convert[0].second == 1 && p.convert[1].first == 2 && p.release.empty(),
          "game: the live copy converts in place, the creating one changes role (no re-creation)");
    p = npc::plan(held, rec, {}, true, {}, false);
    check(p.convert.size() == 1 && p.convert[0].first == 2 && p.release == std::vector<std::uint64_t>{1},
          "game: v0 (no hand-over bit) re-creates the live one, the creating one changes role");
    p = npc::plan(held, rec, {}, false, {}, true);
    check(p.convert.empty() && p.release.empty(), "game: without remotePedHandle both stay copies");
    // This game's own adopted clerk is never created as a ticket; another game's is.
    WorldEntitiesV1 clerks{};
    clerks.count = 2;
    clerks.entries[0].entity = 5, clerks.entries[0].kind = npc::kindAdoptedPed, clerks.entries[0].role = 1, clerks.entries[0].model = 9;
    clerks.entries[1] = clerks.entries[0];
    clerks.entries[1].entity = 6, clerks.entries[1].role = 0;
    p = npc::plan({}, clerks, {}, true, {});
    check(p.create.size() == 1 && clerks.entries[p.create[0]].entity == 6, "game: a copy of another game's clerk only");
    check(npc::taskFor(1, 1, 6) == npc::Task::engine && npc::taskFor(0, 0, 6) == npc::Task::ragdoll && npc::taskFor(0, 0, 5) == npc::Task::down &&
              npc::taskFor(1, 1, 5) == npc::Task::engine && npc::taskFor(0, 0, 4) == npc::Task::dead && !npc::follows(6) && !npc::follows(5),
          "game: body states");
    // Body readings.
    check(fight::stateOf(200, 200, false, false) == 0 && fight::stateOf(10, 200, false, false) == 4 && fight::stateOf(40, 200, false, false) == 5 &&
              fight::stateOf(150, 200, false, true) == 6 && fight::stateOf(-1, -1, true, false) == 4,
          "game: alive, dead, down, ragdoll");
    fight::BodyWatch w;
    check(w.due(1, 0, 6, 0) == -1 && w.due(1, 0, 6, 200) == -1 && w.due(1, 0, 6, 300) == 6,
          "game: a ragdoll after its dwell");
    check(w.reported() == 0 && w.due(1, 0, 6, 320) == 6, "game: a failed coordinate read leaves the event due");
    w.queued(320);
    check(w.due(1, 6, 0, 400) == -1 && w.due(1, 6, 6, 500) == -1 && w.due(1, 6, 4, 510) == 4,
          "game: death is due immediately even during a fall");
    check(w.due(1, 6, 0, 520, false) == 4 && w.due(1, 6, 0, 550) == 4 && w.reported() == 6,
          "game: failed pose and health reads cannot consume or retract a death");
    sixm::NpcEventRing burst;
    burst.record.run = 9;
    sixm::NpcEventV1 death{};
    death.type = sixm::NpcEventV1::body;
    death.state = 4;
    death.grant = 1;
    death.entity = 42;
    burst.push(death);
    w.queued(550);
    for (unsigned i = 0; i < sixm::NpcEventsV1::capacity; ++i) burst.push({});
    std::uint64_t burstRun = 0;
    std::uint32_t burstSeen = 0;
    unsigned receivedDeaths = 0;
    auto poll = [&] {
        sixm::forNewEvents(burst.record, burstRun, burstSeen, [&](const auto &event) {
            if (event.type == sixm::NpcEventV1::body && event.entity == 42 && event.state == 4) ++receivedDeaths;
        });
    };
    poll();
    check(receivedDeaths == 0, "game: a crowded event ring can lose the first report");
    check(w.due(1, 6, 0, 1549) == -1 && w.due(1, 6, 0, 1550) == 4, "game: retry if the ring overwrote a death");
    burst.push(death);
    w.queued(1550);
    poll();
    poll();
    check(receivedDeaths == 1, "game: the retry reaches the reader once");
    check(w.due(1, 4, 0, 1600) == -1 && w.due(1, 0, 0, 3300) == -1, "game: a confirmed death is final");
    check(w.due(2, 5, 0, 3400, false) == -1 && w.due(2, 5, 0, 3900) == -1 && w.due(2, 5, 0, 4200) == 0,
          "game: a fresh grant reports the end of an inherited fall after valid observations");
    w.queued(4200);
    check(w.due(2, 0, 4, 4300) == 4 && w.due(3, 0, 0, 4350) == -1 && w.due(0, 0, 4, 4400) == -1,
          "game: no pending death crosses a grant boundary or reports without a grant");
    for (std::uint64_t now = 4500; now < 7500; now += 1000) {
        check(w.due(3, 0, 4, now) == 4, "game: terminal event retry");
        w.queued(now);
    }
    check(w.due(3, 0, 4, 7500) == -1 && w.due(3, 0, 0, 9000) == -1, "game: cap death retries and never undo the death");
    fight::Killer k;
    k.damaged(42, 1000);
    check(k.at(5000) == 42 && k.at(7000) == 0, "game: the killer within its window");
    fight::HitInbox inbox;
    NpcCombatV1 r{};
    r.hitCount = 2;
    r.hits[0].serial = 1, r.hits[1].serial = 2;
    r.hitSerial = 2;
    int applied = 0;
    inbox.take(r, 1, [&](const NpcHitV1 &) { ++applied; });
    inbox.take(r, 1, [&](const NpcHitV1 &) { ++applied; });
    check(applied == 2, "game: each forwarded hit once");
    inbox.take(r, 2, [&](const NpcHitV1 &) { ++applied; });
    check(applied == 4, "game: a new session applies its own");
    fight::EngageGate gate;
    check(gate.allow(1, 100) && !gate.allow(1, 600) && gate.allow(2, 600) && gate.allow(1, 1100), "game: engage gate");
    check(fight::pickClerk({{1, 2, false, true, false, false}, {2, 5, true, true, false, false}}) == 2, "game: the aimed-at ped is the clerk");
    check(fight::pickClerk({{1, 2, false, true, true, false}, {2, 7, false, true, false, false}, {3, 9, false, true, false, false}}) == 2,
          "game: else the nearest native human");
    check(fight::pickClerk({{1, 2, false, false, false, false}, {2, 3, false, true, false, true}}) == 0, "game: never an animal or a SixM ped");
    check(fight::pickHidden({{1, 1, false, true, false, false}, {2, 2, true, true, false, false}, {3, 5, true, true, false, false}}) == 2,
          "game: the same model near the copy is the local clerk");
    check(!fight::pickHidden({{1, 1, false, true, false, false}, {2, 4, true, true, false, false}}),
          "game: a missing clerk never hides a nearby stranger");
    check(fight::releaseClerk(1, 1, true, false) && fight::releaseClerk(1, 2, false, true) &&
          !fight::releaseClerk(1, 1, true, true) && !fight::releaseClerk(0, 1, false, true),
          "release a clerk on a falling robbery flag or site change without interrupting an active robbery");
    check(fight::showForInteraction(0.f) && fight::showForInteraction(6.f) && !fight::showForInteraction(6.1f) &&
          !fight::showForInteraction(-1.f), "nearby interactive actors cannot stay invisible during dressing or gait startup");
    // Crew dispatch episodes.
    dispatch::Episode ep;
    auto plan = ep.step(2, 7, {11, 12}, true, 1000);
    check(plan.join == std::vector<std::uint64_t>{11, 12} && plan.report == 11 && plan.dispatchOff, "game: crew joins, one report, dispatch off");
    plan = ep.step(2, 7, {11, 12}, true, 5000);
    check(plan.join.empty() && !plan.report && !plan.dispatchOff, "game: once per episode and incident");
    plan = ep.step(2, 7, {11, 12}, true, 11500);
    check(plan.report == 12, "game: the next report 10 s later");
    plan = ep.step(2, 8, {11, 12, 13}, false, 12000);
    check(plan.join == std::vector<std::uint64_t>{13} && !plan.dispatchOff, "game: a new member joins; no dispatch switch without the server's word");
    plan = ep.step(0, -1, {}, true, 13000);
    plan = ep.step(1, 9, {11}, true, 14000);
    check(plan.join == std::vector<std::uint64_t>{11} && plan.dispatchOff, "game: a new episode starts again");
    check(dispatch::joaat("am_clear") == 0xCF3A0F21u && dispatch::joaat("AM_HEAVYRAIN") == 0xC989B7CAu, "game: joaat");
}


/// 0.2.43 merge (feature/shared-world-v1 + feature/houses review fixes): the interactions between the two.
void merge() {
    namespace fight = sixm::larp::fight;
    namespace dispatch = sixm::larp::dispatch;
    // Review fix 9's witness window against v1's fighters and adopted clerks (NpcHost::witnesses). The pre-merge rule was
    // hear = open && inRange && owner: a fighter went deaf when the window closed, the adopted clerk too.
    const auto oldRule = [](bool owner, bool open, bool inRange) { return open && inRange && owner; };
    check(!oldRule(true, false, true) && fight::ears(false, true, true, false, true) == fight::Ears::hear,
          "merge: an owned fighter keeps hearing after the witness window closed");
    check(fight::ears(false, true, true, false, false) == fight::Ears::hear, "merge: a fighter out of witness range still hears");
    check(fight::ears(true, false, true, false, true) == fight::Ears::leave && fight::ears(true, false, true, true, true) == fight::Ears::leave,
          "merge: the store's own adopted clerk keeps the engine's events (never touched)");
    check(fight::ears(false, false, true, true, true) == fight::Ears::hear && fight::ears(false, false, true, false, true) == fight::Ears::deaf,
          "merge: an ordinary owned NPC still follows the witness window (review fix 9)");
    check(fight::ears(false, false, false, true, true) == fight::Ears::deaf, "merge: a copy never hears (its owner's game decides)");
    // A copy claimed while exposed (the engage that handed it over in place) becomes a fighter at once. Pre-merge:
    // `if (want == s.policy || s.exposed) return;` kept it protected for good (no body reports, invincible flag left).
    check(fight::policyChange(1, true, true, true) == 2, "merge: an exposed copy handed over becomes a fighter");
    check(fight::policyChange(1, false, true, true) == 0, "merge: a copy's exposure still holds its policy");
    check(fight::policyChange(2, true, true, false) == 0 && fight::policyChange(2, true, false, false) == 1 &&
              fight::policyChange(1, false, true, false) == 0 && fight::policyChange(2, false, true, false) == 1,
          "merge: policies otherwise as before");
    const auto back = fight::restoreAfterExposure(200, 150);
    check(back.maxHealth == 200 && back.health == 150, "merge: an exposure gives the maximum and health back");
    check(fight::restoreAfterExposure(200, 0).health == 200 && fight::restoreAfterExposure(200, 900).health == 200 &&
              fight::restoreAfterExposure(0, 150).maxHealth == 0,
          "merge: an unread health refills, an unread maximum leaves the ped as it is");
    // One switch for the game's own police dispatch (CombatHost), on either sign that the server's police serve.
    check(dispatch::serverPoliceServe(true, true, false) && dispatch::serverPoliceServe(false, false, true) &&
              dispatch::serverPoliceServe(false, true, true),
          "merge: the strict gate with server police, or the crew notice's dispatch_off, switch it off");
    check(!dispatch::serverPoliceServe(true, false, false) && !dispatch::serverPoliceServe(false, true, false) &&
              !dispatch::serverPoliceServe(false, false, false),
          "merge: otherwise it stays (or comes back) on: never a wanted player without police");
    // An engage never puts a game past what it can run and report (the strict population's per-class cap).
    {
        Registry r;
        NpcCombatConfig c;
        c.enabled = true;
        NpcCombat f(c);
        const auto e = r.create(Kind::npcPed, Policy::nearest, 1, 0, at(0, 0), "world", 0, 0, {player(1, 10, 0)});
        auto g = f.engage(r, 2, e, {3, 0, 0}, "world", EngageReason::shot, 100, true);
        check(!g.ok && std::string(g.reason) == "at-capacity" && r.find(e)->owner == 1, "merge: a full game does not claim the NPC");
        const auto route = f.hit(r, 2, e, 150);
        check(route.forward && route.owner == 1, "merge: its hits go to the owner instead");
        const auto b = f.body(r, 1, e, r.find(e)->grant, npcb::dead, at(0, 0), 2, 300);
        check(b.ok && b.died && b.credit == 2, "merge: and its kill still counts");
    }
    {
        using namespace sixm;
        PopulationSettings ps;
        ps.enabled = true;
        ps.seed = 11;
        ps.combat.enabled = true;
        ps.maxOwnedPeds = 1;
        ps.director.models = {{0x2D0764B63AE0CB7Eull, 5}};
        for (int i = 0; i < 8; ++i) ps.director.spots.push_back({30.f + float(i), 30.f, 0.f});
        Id next = 3000;
        PopulationWorld w(ps, [&] { return ++next; });
        auto pl = [](Id s, float x, Id entity) {
            PopulationWorld::Player p;
            p.session = s, p.at = {x, 0, 0}, p.instance = "world", p.capable = true, p.active = true, p.entity = entity;
            p.combat = true;
            return p;
        };
        std::vector<PopulationWorld::Player> players = {pl(1, 0, 501), pl(2, 10, 502), pl(3, 20, 503)};
        std::map<Id, std::map<Id, Id>> owned;  // session -> entity -> grant
        std::int64_t now = 0;
        for (int t = 0; t < 60; ++t, now += 50) {
            for (auto &out : w.tick(players, now, now % 500 == 0)) {
                const auto &m = out.record;
                if ((m.kind == sixm::Kind::enter || m.kind == sixm::Kind::own) && m.hasOwnership) {
                    if (m.ownership.role == 1) owned[out.session][m.entity] = m.ownership.grant;
                    else owned[out.session].erase(m.entity);
                }
                if (m.kind == sixm::Kind::destroy) owned[out.session].erase(m.entity);
            }
            if (t % 4 == 0)
                for (auto &[session, book] : owned) {
                    Message smp{sixm::Kind::ownedSamples};
                    smp.session = session;
                    for (auto &[entity, grant] : book) smp.owned.push_back({entity, grant, 30, 30, 0, 0, 0, 0, 0});
                    if (!smp.owned.empty()) w.samples(session, smp, now);
                }
        }
        Id full{}, target{}, targetOwner{};
        for (auto &[session, book] : owned)
            if (book.size() >= 1 && !full) full = session;
        for (auto &[session, book] : owned)
            if (session != full && !book.empty() && !target) target = book.begin()->first, targetOwner = session;
        check(full && target && owned[full].size() == 1, "merge: each game at its one-pedestrian cap (setup)");
        if (full && target) {
            const auto res = w.npcEngage(full, target, 30, 31, 0, "", 2);
            check(!res.error.empty() && res.error == "at-capacity", "merge: the population refuses an engage past the cap");
            check(w.npcHitRoute(full, target) == targetOwner, "merge: the full game's hits go to the NPC's owner");
        }
    }
}


// 0.2.43 final review #4 and #9: the forwarded hit's weapon, and the crew dispatch guard rail.
void review() {
    using namespace sixm::larp;
    fight::HitWeapon hw;
    std::map<std::uint32_t, int> asked;
    auto game = [&](std::uint32_t w) { ++asked[w]; return w == 0x5875B5DCu || w == fight::HitWeapon::unarmed; };
    check(hw.pick(0x5875B5DCu, game) == 0x5875B5DCu, "review #4: a weapon the game knows is used as it is");
    check(hw.pick(0xDEADBEEFu, game) == fight::HitWeapon::unarmed, "review #4: an unknown hash goes as the game's unarmed weapon");
    check(hw.pick(0, game) == fight::HitWeapon::unarmed, "review #4: a hit without a weapon goes as unarmed");
    check(hw.pick(fight::HitWeapon::unarmed, game) == fight::HitWeapon::unarmed, "review #4: unarmed stays unarmed");
    (void)hw.pick(0xDEADBEEFu, game);
    (void)hw.pick(0x5875B5DCu, game);
    check(asked[0xDEADBEEFu] == 1 && asked[0x5875B5DCu] == 1 && asked[fight::HitWeapon::unarmed] == 1,
          "review #4: the game is asked once per hash");
    check(hw.refused() == 2, "review #4: both uses of the unknown hash counted");
    fight::HitWeapon none;
    check(none.pick(0x12345678u, [](std::uint32_t) { return false; }) == 0, "review #4: no unarmed known (the native failed): 0");
    fight::HitWeapon flood;
    for (std::uint32_t i = 1; i <= 1000; ++i) (void)flood.pick(0x10000000u + i, game);
    check(flood.pick(0x5875B5DCu, game) == 0x5875B5DCu && flood.pick(0x10000001u, game) == fight::HitWeapon::unarmed,
          "review #4: a flood of new hashes is bounded and still refused");

    dispatch::StarGuard g;
    check(g.check(3, 100) == -1 && !g.watching(100), "review #9: not armed: nothing to undo");
    g.arm(2, 1000);
    check(g.watching(1000) && g.check(2, 1000) == -1, "review #9: the stars unchanged after the call: nothing");
    check(g.check(1, 1100) == -1, "review #9: a later drop (cleared, evaded) is not undone");
    check(g.check(3, 1200) == 2 && g.tripped(), "review #9: a later rise inside the watch is undone, back to 2, and trips");
    check(g.check(-1, 1300) == -1, "review #9: an unread level does nothing");
    check(g.check(4, 1000 + dispatch::StarGuard::watchMs + 1) == -1 && !g.watching(1000 + dispatch::StarGuard::watchMs + 1),
          "review #9: after the watch the stars are the game's again");
    dispatch::StarGuard h;
    h.arm(2, 5000);
    check(h.check(1, 5000) == 2, "review #9: right after the call any change (even a drop) is undone");
    check(h.check(5, 5010) == 2 && h.undone() == 2, "review #9: and a rise after that too");
    // r3 review fix 6: the raise only raises: stars a crew native raised are cleared first, then raised to the saved level.
    auto s = dispatch::restoreStars(4, 2);
    check(s.clear && s.raiseTo == 2, "r3 #6: raised 2 -> 4: clear, then raise to 2");
    s = dispatch::restoreStars(3, 0);
    check(s.clear && s.raiseTo == 0, "r3 #6: raised from none: clear only");
    s = dispatch::restoreStars(1, 3);
    check(!s.clear && s.raiseTo == 3, "r3 #6: lowered 3 -> 1: the raise alone");
    s = dispatch::restoreStars(-1, 2);
    check(s.clear && s.raiseTo == 2, "r3 #6: not read: clear and raise (the level is known)");
    s = dispatch::restoreStars(2, 2);
    check(!s.clear && !s.raiseTo, "r3 #6: unchanged: nothing");
    s = dispatch::restoreStars(2, -1);
    check(!s.clear && !s.raiseTo, "r3 #6: nothing to put back: nothing");
    dispatch::StarGuard k;
    k.arm(3, 0);
    check(k.check(3, 0) == -1 && k.check(3, 2000) == -1 && !k.tripped(), "review #9: unchanged throughout: never trips");
}

/// r3 review fix 3: a failed read of the combat record (the client writing it at that moment) is not a record gone; the
/// local clerks come back only after RecordGrace::graceMs without a good read, and the line says so at most every 30 s.
void grace() {
    using namespace sixm::larp::fight;
    RecordGrace g;
    check(!g.held(1000), "grace: nothing read yet: nothing serves");
    g.good(1000);
    check(g.held(1000) && g.held(1016) && g.held(1000 + RecordGrace::graceMs - 1), "grace: a failed read within 2 s: the last record serves");
    check(!g.held(1000 + RecordGrace::graceMs), "grace: 2 s without a good read: gone");
    // A client writing at 250 Hz and a game at 6 fps reading: a miss now and then never reaches the grace.
    std::uint64_t t = 5000;
    g.good(t);
    unsigned gone = 0;
    for (int i = 0; i < 600; ++i, t += 166) {
        if (i % 3) g.good(t);  // one read in three misses the lock
        gone += !g.held(t);
    }
    check(gone == 0, "grace: one miss in three at 6 fps: the clerks never flicker");
    g.reset();
    check(!g.held(t), "grace: reset (the session's record gone): nothing serves");
    LogThrottle l;
    unsigned skipped = 99;
    check(l.due(1000, skipped) && skipped == 0, "grace log: the first line at once");
    check(!l.due(2000, skipped) && !l.due(20000, skipped), "grace log: not again within 30 s");
    check(l.due(31000, skipped) && skipped == 2, "grace log: then with how many were held back");
}

/// Review fix 1: the client writes owned NPCs and police first into the game's 64 entries, then the nearest copies.
void order() {
    using namespace sixm;
    {
        NpcEntities copies(20);
        Message msg{sixm::Kind::enter};
        msg.entity = 99; msg.generation = 1; msg.tick = 10;
        msg.hasIdentity = true;
        copies.apply(msg, 100);
        msg.kind = sixm::Kind::pose;
        msg.tick = 12; msg.position.x = 2;
        copies.apply(msg, 200);
        msg.tick = 11; msg.position.x = -20;
        copies.apply(msg, 225);
        const auto &n = copies.all().at(99);
        check(n.pose.x == 2 && n.receivedMs == 200, "late pose cannot rewind or renew a copy");
        msg.kind = sixm::Kind::own;
        msg.hasOwnership = msg.hasHandover = true;
        msg.tick = 13; msg.ownership.grant = 7; msg.ownership.role = 1; msg.handover.x = 3;
        copies.apply(msg, 250);
        msg.handover.x = -20;
        copies.apply(msg, 260);
        msg.ownership.grant = 5; msg.ownership.role = 0;
        copies.apply(msg, 270);
        check(n.owner && n.grant == 7 && n.pose.x == 3 && copies.handovers == 1, "stale revoke and duplicate grant");
        msg.ownership.grant = 7;
        copies.apply(msg, 280);
        msg.ownership.role = 1;
        copies.apply(msg, 290);
        check(!n.owner && copies.ownChanges == 2, "retired grant cannot resurrect a simulator");
        msg.kind = sixm::Kind::pose;
        msg.tick = 14; msg.position.x = 4;
        copies.apply(msg, 300);
        check(n.pose.x == 4 && n.vx == 0, "replica motion starts a new sample window");
    }
    NpcEntities npcs(20);
    auto &all = npcs.mutableAll();
    auto add = [&](Id id, std::uint8_t kind, float x, bool owner = false, bool vehicle = false) {
        auto &n = all[id];
        n.entity = id, n.kind = kind, n.owner = owner, n.vehicle = vehicle;
        n.pose.x = x;
    };
    for (Id i = 1; i <= 80; ++i) add(i, 5, float(i));          // 80 pedestrians, the oldest ids nearest
    for (Id i = 500; i < 504; ++i) add(i, entityPolicePed, 300); // the newest ids: officers far away
    add(600, entityAdoptedPed, 200);
    add(700, 5, 400, true);                                       // this game runs it
    add(800, 7, 0, false, true);                                  // a car: never in the pedestrians' channel
    const Pose viewer{40, 0, 0, 0};
    auto o = pedestrianOrder(npcs, &viewer, 64);
    check(o.size() == 64, "order: capped at the channel's capacity");
    check(o[0]->entity == 700 && o[1]->entity == 500 && o[4]->entity == 503 && o[5]->entity == 600,
          "order: owned, then police (newest ids), then the clerk's copy");
    check(o[6]->entity == 40 && (o[7]->entity == 39 || o[7]->entity == 41), "order: then the copies nearest the viewer");
    bool car = false, distant = false;
    for (const auto *n : o) car |= n->vehicle, distant |= n->entity == 80 || n->entity == 1;
    check(!car && !distant, "order: no car, the farthest pedestrians are the ones left out");
    o = pedestrianOrder(npcs, nullptr, 64);
    check(o[0]->entity == 700 && o[1]->entity == 500 && o[6]->entity == 1 && o[63]->entity == 58, "order: id order without a viewer");
    o = pedestrianOrder(npcs, &viewer, 3);
    check(o.size() == 3 && o[2]->entity == 501, "order: a small limit keeps the order");
}

}  // namespace

int main(int argc, char **argv) {
    const std::string suite = argc > 1 ? argv[1] : "";
    const std::map<std::string, void (*)()> suites = {{"registry", registry}, {"combat", combat}, {"combat-wire", combatWire},
                                                      {"placed", placedPeople},
                                                      {"handover", handover}, {"clerk", clerk},   {"crew", crew},
                                                      {"client", client},     {"game", game},     {"merge", merge},
                                                      {"review", review},     {"order", order},
                                                      {"grace", grace}, {"crossing-driver",crossingDriver}};
    if (suite.empty())
        for (const auto &[name, f] : suites) f();
    else if (auto it = suites.find(suite); it != suites.end()) it->second();
    else {
        std::cerr << "unknown suite " << suite << "\n";
        return 2;
    }
    if (failures) return 1;
    std::cout << "shared-world-v1 ok\n";
    return 0;
}
