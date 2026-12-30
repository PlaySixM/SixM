// People who drive for a script (0.2.49): the orders (server/npc_drivers.hpp), tag 27 (protocol/codec.cpp), PopulationWorld
// on a server without a street of its own (stand-in clients drive the cars they are given), and the game module's rules.
#include "adapters/larp/traffic_roles.hpp"
#include "client/npc_entities.hpp"
#include "protocol/codec.hpp"
#include "server/npc_drivers.hpp"
#include "server/population_world.hpp"
#include "shared/host_profile.hpp"
#include <cmath>
#include <functional>
#include <iostream>
#include <map>
#include <string>

using namespace sixm;
using world::DriverOrder;

namespace {
int failures = 0;
void check(bool ok, const std::string &what) {
    if (ok) return;
    ++failures;
    std::cerr << "failed: " << what << "\n";
}
template <class F> bool throws(F f) {
    try { f(); } catch (const ProtocolError &) { return true; }
    return false;
}

void codec() {
    check(npcDriverCapability == Id(1) << 52 && compat::capabilityBit("npc-drivers") == npcDriverCapability, "the bit and its name");
    for (const auto &c : compat::capabilityNames)
        check(c.bit == npcDriverCapability || !(c.bit & npcDriverCapability), "a bit nobody else uses: " + std::string(c.name));
    Message m{Kind::own};
    m.session = 1, m.entity = 2, m.generation = 3;
    m.hasOwnership = true;
    m.ownership = {5, 1, intentDriveOrder};
    const auto plain = encode(m).size();
    m.hasDriveOrder = true;
    m.driveOrder = {DriveOrder::to, drive::fast, 24.f, 100.f, -200.f, 30.f};
    const auto bytes = encode(m);
    check(bytes.size() == plain + 3 + driveOrderBytes, "tag 27 is 18 bytes and its header");
    const auto back = decode(bytes);
    check(back.hasDriveOrder && back.driveOrder == m.driveOrder && back.ownership.intent == intentDriveOrder, "an order round-trips");
    m.driveOrder.order = DriveOrder::count;
    check(throws([&] { (void)encode(m); }), "no such order");
    m.driveOrder = {DriveOrder::wander, drive::styleCount, 10.f};
    check(throws([&] { (void)encode(m); }), "no such style");
    m.driveOrder = {DriveOrder::wander, 0, 61.f};
    check(throws([&] { (void)encode(m); }), "too fast");
    Message w{Kind::carUpdate};
    w.session = 1, w.entity = 2, w.generation = 1, w.status = carWrecked;
    check(decode(encode(w)).status == carWrecked, "a wreck round-trips");
    w.status = 4;
    check(throws([&] { (void)decode(encode(w)); }), "no such car update");
}

/// The orders without a world: arriving, fleeing, what is over once taken or wrecked.
void orders() {
    using world::DriverDirector; using world::Policy; using world::Registry; using world::SessionId; using world::Vec3;
    Registry r;
    DriverDirector d;
    const auto id = r.create(world::Kind::npcVehicle, Policy::nearest, 1, 0, {{0, 0, 0}, 0, {}}, "world", 7, 0, {}, nullptr, true);
    DriverOrder o;
    o.kind = DriverOrder::to, o.at = {100, 0, 0}, o.speed = 14;
    d.add(id, "chase", 1, o, {0, 0, 0}, 0);
    check(d.count() == 1 && d.count("chase") == 1 && d.count("other") == 0, "counted per resource");
    check(d.wire(id).order == DriveOrder::to && d.wire(id).x == 100.f && d.wire(id).speed == 14.f, "to: the place goes to the game");
    check(!d.sampled(id, {80, 0, 0}) && d.events.empty(), "not there yet");
    check(!d.sampled(id, {95, 0, 60}), "a bridge above it is not there");
    check(d.sampled(id, {90, 5, 1}) && d.events.size() == 1 && std::string(d.events[0].what) == "arrived", "arrived");
    check(d.wire(id).order == DriveOrder::stop && !d.sampled(id, {90, 5, 1}) && d.events.size() == 1, "...once, and stands");

    // Fleeing: away from the player, another place when the player gets in front, another way when it stands.
    Vec3 player{-20, 0, 0};
    const auto where = [&](SessionId s, const std::string &) { return s == 9 ? std::optional(player) : std::nullopt; };
    o = {};
    o.kind = DriverOrder::flee, o.from = 9, o.at = player, o.speed = 30;
    check(d.give(id, o, 1000) && d.wire(id).order == DriveOrder::wander, "flee: drives off at once");
    check(d.step(r, where, 1000).size() == 1 && d.wire(id).order == DriveOrder::to && d.wire(id).x > 300.f, "flee: to a place away from the player");
    check(d.step(r, where, 1500).empty(), "flee: not a new place each step");
    player = {60, 0, 0};
    check(d.step(r, where, 2000).empty(), "flee: a while with one place");
    check(d.step(r, where, 5100).size() == 1 && d.wire(id).x < -300.f, "flee: the player is in front now: back the other way");
    const auto before = d.wire(id);
    r.submit(7, id, r.find(id)->grant, {{1, 0, 0}, 0, {}}, 6000);
    (void)d.step(r, where, 6000);
    std::size_t turned = 0;
    for (std::int64_t t = 6500; t <= 11000; t += 500) turned += d.step(r, where, t).size();
    check(turned == 1 && std::abs(d.wire(id).y - before.y) > 100.f, "flee: stood for 4 s: another way (" + std::to_string(turned) + ")");
    player = {5000, 0, 0};
    check(d.step(r, [](SessionId, const std::string &) { return std::optional<Vec3>(); }, 30000).size() <= 1, "flee: the player is gone: goes on");

    check(d.taken(id, 9) && !d.taken(id, 9) && d.wire(id).order == DriveOrder::stop, "taken once");
    check(!d.give(id, o, 40000), "nobody at the wheel: no order");
    d.remove(id);
    check(d.count() == 0, "a removed one does not count");
}

struct Client {
    NpcEntities npcs{20};
    unsigned records{};
};
/// A server whose people and cars are its scripts' only, and stand-in clients that drive what they are given.
struct Bed {
    std::unique_ptr<PopulationWorld> w;
    std::vector<PopulationWorld::Player> players;
    std::map<Id, Client> clients;
    std::int64_t now = 1000;
    Id next = 1000, tick = 0;
    explicit Bed(std::size_t drivers = 4, bool street = false) {
        PopulationSettings s;
        s.maxDrivers = drivers;
        s.enabled = street;
        if (!street) s.scriptsOnly();
        w = std::make_unique<PopulationWorld>(s, [this] { return next++; });
    }
    void add(Id session, float x, bool drivers = true, bool traffic = false) {
        PopulationWorld::Player p;
        p.session = session;
        p.entity = 100 + session;
        p.at = {x, 0, 0};
        p.instance = "world";
        p.capable = p.active = true;
        p.traffic = traffic, p.peds = traffic, p.drivers = drivers;
        players.push_back(p);
        clients[session];
    }
    void take(std::vector<PopulationWorld::Out> outs) {
        for (auto &o : outs) {
            auto &c = clients[o.session];
            ++c.records;
            o.record.tick = tick;
            const auto m = decode(encode(o.record));  // as the wire has it
            if (c.npcs.handles(m)) c.npcs.apply(m, Id(now));
        }
    }
    void run(int ticks) {
        for (int i = 0; i < ticks; ++i, now += 50) {
            ++tick;
            take(w->tick(players, now, tick % 10 == 0));
            if (tick % 2) continue;
            for (auto &[session, c] : clients) {
                Message m{Kind::ownedSamples};
                m.session = session;
                m.owned = c.npcs.drive(.1f);
                m.ownedAttitude = true;
                if (!m.owned.empty()) (void)w->samples(session, m, now);
            }
        }
    }
    const NpcEntities::Npc *car(Id session, Id entity) {
        const auto &all = clients[session].npcs.all();
        const auto it = all.find(entity);
        return it == all.end() ? nullptr : &it->second;
    }
};
NpcApi::DriverSpawn wanted(float x, const std::string &order = "stop") {
    NpcApi::DriverSpawn q;
    q.resource = "chase", q.starts = 1;
    q.vehicle = 0xCA5, q.model = 0x1111, q.outfit = 2;
    q.x = x;
    q.heading = 90;
    q.drive.order = order;
    return q;
}

void world_() {
    Bed b;
    b.add(1, 0);
    b.add(2, 60);
    b.add(3, 0, false, true);  // 0.2.48: knows street cars, not these
    b.run(20);
    NpcApi &api = *b.w;
    check(!api.sharedNpcs() && !b.w->cars() && !b.w->pedestrians(), "no street of the server's own");
    check(api.npcSpawn({"bank", 0xDDD, 0, 0, 0, 0, 0, "stand"}).error == "population is off", "the street's functions stay off");
    auto q = wanted(30, "to");
    q.drive.x = 400, q.drive.speed = 10;
    const auto car = api.npcDriver(q);
    check(car.entity && car.error.empty(), "spawned: " + car.error);
    b.run(80);  // the others see a car once its paint is read, or after a while
    const auto *one = b.car(1, car.entity), *two = b.car(2, car.entity);
    check(one && two && one->owner != two->owner, "one of the two games runs it, the other sees it");
    if (!one || !two) return;
    check(one->model == 0xCA5 && two->driverModel == 0x1111 && two->driverOutfit == 2 && one->scripted && two->scripted, "the script's car and driver");
    const Id first = one->owner ? 1 : 2, second = first == 1 ? 2 : 1;
    check(b.car(first, car.entity)->intent == intentDriveOrder && b.car(first, car.entity)->order.x == 400.f, "its game has the order");
    b.run(100);
    check(api.npcDrivers().size() == 1 && api.npcDrivers()[0].x > 90.f && api.npcDrivers()[0].speed > 8.f, "it drives there, and the script reads where it is");
    // The player whose game runs it leaves: the other's goes on with the same order. It rides along, so it stays near.
    std::erase_if(b.players, [&](const auto &p) { return p.session == first; });
    b.clients.erase(first);
    b.players.front().at.x = api.npcDrivers()[0].x;
    b.run(30);
    const auto *now = b.car(second, car.entity);
    check(now && now->owner && now->order.order == DriveOrder::to && now->order.x == 400.f, "handed over with its order");
    const float at = api.npcDrivers()[0].x;
    // Everybody far away: it stands where it is; somebody near again: it goes on.
    b.players.front().at.x = 5000;
    b.run(60);
    const float left = api.npcDrivers()[0].x;
    b.run(200);
    check(!api.npcDrivers()[0].owner && api.npcDrivers()[0].x == left && left >= at && left < 385.f, "nobody near: it stands where it was");
    check(api.npcDriverEvents().empty(), "nothing happened yet");
    b.players.front().at.x = left;
    b.run(20);
    check(api.npcDrivers()[0].owner == second, "somebody near: driven again");
    for (int i = 0; i < 40; ++i) b.players.front().at.x = std::min(350.f, api.npcDrivers()[0].x), b.run(20);
    auto e = api.npcDriverEvents();
    check(e.size() == 1 && e[0].what == "arrived" && e[0].entity == car.entity && e[0].resource == "chase" && std::abs(e[0].x - 400) < 20,
          "arrived, once");
    check(api.npcDrivers()[0].order == "stop" && b.car(second, car.entity)->order.order == DriveOrder::stop, "...and told to stop");
    // Flee from the player beside it.
    NpcApi::DriveRequest f;
    f.order = "flee", f.from = second, f.style = "reckless";
    check(api.npcDrive(car.entity, f).error.empty(), "flee");
    const float gap = std::abs(api.npcDrivers()[0].x - 350);
    b.run(80);
    const auto d = api.npcDrivers()[0];
    check(b.car(second, car.entity)->order.order == DriveOrder::to && std::hypot(b.car(second, car.entity)->order.x - d.x, b.car(second, car.entity)->order.y - d.y) > 100, "flee: its game is sent to a place");
    check(d.order == "flee" && std::hypot(d.x - 350, d.y) > gap + 60 && b.car(second, car.entity)->order.style == drive::reckless, "it gets away from the player");
    // Its game says it is a wreck; the other clients may not.
    Message w{Kind::carUpdate};
    w.entity = car.entity, w.status = carWrecked;
    check(!b.w->carWreck(3, w), "not from a game that does not run it");
    check(b.w->carWreck(second, w) && !b.w->carWreck(second, w), "a wreck, once");
    e = api.npcDriverEvents();
    check(e.size() == 1 && e[0].what == "wrecked" && api.npcDrivers()[0].wrecked && !api.npcDrive(car.entity, f).error.empty(), "wrecked: told, and no more orders");
    check(api.npcRemove(car.entity).error.empty() && api.npcDrivers().empty(), "removed");
    b.run(2);
    check(!b.car(second, car.entity), "...on every screen");
    check(b.clients[3].records == 0, "a client without the bit was sent nothing");
}

/// A player gets in: the script hears who, the driver is out, and removing it waits until the player is out.
void taken() {
    Bed b;
    b.add(1, 0);
    b.add(2, 10);
    b.run(20);
    NpcApi &api = *b.w;
    const auto car = api.npcDriver(wanted(5));
    b.run(4);
    Message claim{Kind::claim};
    claim.session = 2, claim.entity = car.entity, claim.reason = claimEntered;
    if (const auto *c = b.car(2, car.entity)) claim.generation = c->generation;
    b.take(b.w->claim(2, claim, b.now));
    const auto e = api.npcDriverEvents();
    check(e.size() == 1 && e[0].what == "taken" && e[0].session == 2 && api.npcDrivers()[0].taken, "taken by that player");
    b.run(4);
    check(b.car(2, car.entity) && b.car(2, car.entity)->owner && b.car(2, car.entity)->intent == 0, "no order runs under the player");
    check(!api.npcDrive(car.entity, {"wander"}).error.empty(), "no order for a car a player has");
    for (auto &p : b.players)
        if (p.session == 2) p.seat = {car.entity, -1, enteringSeated}, p.seatMs = p.heardMs = Id(b.now);
    b.run(2);
    check(api.npcRemove(car.entity).error.empty() && api.npcDrivers().empty(), "removed for the script");
    b.run(4);
    check(b.car(2, car.entity) != nullptr, "...but not from under the player");
    for (auto &p : b.players) p.seat = {}, p.heardMs = Id(b.now) + 60000;
    b.run(4);
    check(b.car(2, car.entity) == nullptr, "gone once the player is out");
}

void limits() {
    {
        Bed b(0);
        check(!b.w->enabled() && b.w->npcDriver(wanted(0)).error.find("drivers are off") == 0, "off by default");
    }
    Bed b(2);
    b.add(1, 0);
    b.run(10);
    NpcApi &api = *b.w;
    auto q = wanted(0);
    q.drive.order = "fly";
    check(api.npcDriver(q).error.find("order is") == 0, "no such order");
    q = wanted(0);
    q.drive.style = "mad";
    check(api.npcDriver(q).error.find("style is") == 0, "no such style");
    q = wanted(0);
    q.drive.speed = 90;
    check(api.npcDriver(q).error.find("speed is") == 0, "too fast");
    q = wanted(0, "flee");
    q.drive.from = 77;
    check(api.npcDriver(q).error.find("no such player") == 0, "nobody to flee from");
    const auto a = api.npcDriver(wanted(0));
    check(a.entity && api.npcDriver(wanted(20)).entity && api.npcDriver(wanted(40)).error.find("limit") == 0, "the server's limit");
    check(api.npcRemove(a.entity).error.empty() && api.npcDriver(wanted(40)).entity, "a removed one makes room at once");
    Bed many(128);
    many.add(1, 0);
    many.run(10);
    std::size_t made = 0;
    while (made < 100 && many.w->npcDriver(wanted(float(made))).entity) ++made;
    check(made == world::DriverDirector::perResource, "a resource's limit (" + std::to_string(made) + ")");
    auto other = wanted(0);
    other.resource = "race";
    check(many.w->npcDriver(other).entity != 0, "another resource has its own");
}

/// The game module's side: what is no street car, which intents its driver has, how it brakes.
void module() {
    using namespace larp;
    WorldVehicleV1 e{};
    e.entity = 5, e.kind = WorldVehicleV1::kindNpcVehicle, e.model = 1, e.driverModel = 2;
    WorldVehiclesV1 w{};
    check(traffic::ambientSpawn(e, w, 0), "a street car is paced");
    e.scripted = 1;
    check(!traffic::ambientSpawn(e, w, 0) && !traffic::streetCar(e, {}), "a script's is not one of the street");
    e.role = WorldVehicleV1::roleOwner, e.intent = WorldVehicleV1::intentDriveOrder;
    check(traffic::wantsDriver(e) && WorldVehicleV1::intentDriveOrder == intentDriveOrder, "its driver stays at the wheel");
    e.intent = 0;
    check(!traffic::wantsDriver(e), "...until a player takes it");
    const auto r = traffic::report({{5, 7, {}, 0, 0, {}, true, false, true}}, {}, 1);
    check(r.count == 1 && r.entries[0].wrecked == 1, "a wreck is reported");
    float v = 20, metres = 0;
    for (int i = 0; i < 400 && v > 0; ++i) v = drive::braked(v, .016f), metres += v * .016f;
    check(v == 0 && metres > 15 && metres < 35, "stops from 72 km/h in about 25 m (" + std::to_string(metres) + ")");
    check(drive::braked(20, 5) == 20, "a long gap between passes is no wall");
    drive::Backwards b;
    check(!b.read(-5, 1000) && !b.read(-5, 4000) && b.read(-5, 5100), "4 s backwards");
    check(!b.read(3, 5200) && !b.read(-5, 5300), "...starts again after going forward");
}
}  // namespace

int main(int argc, char **argv) {
    const std::map<std::string, std::function<void()>> suites = {
        {"codec", codec}, {"orders", orders}, {"world", world_}, {"taken", taken}, {"limits", limits}, {"module", module}};
    if (argc > 1) {
        const auto it = suites.find(argv[1]);
        if (it == suites.end()) return 2;
        it->second();
    } else {
        for (const auto &[n, f] : suites) f();
    }
    if (failures) return 1;
    std::puts("passed all");
    return 0;
}
