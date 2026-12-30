// Pure server and ambient rules. No game or wall clock required.
#include "adapters/larp/ambient_rules.hpp"
#include "server/traffic.hpp"
#include <cstdio>
#include <map>

namespace {
using namespace sixm::world;
namespace ambient = sixm::larp::ambient;
int failures{};
void check(bool ok, const char *name) {
    if (!ok) {
        std::fprintf(stderr, "FAILED: %s\n", name);
        ++failures;
    }
}
TrafficConfig config() {
    TrafficConfig c;
    c.persistent = c.parked = true;
    c.models = {11, 12, 13, 14};
    c.looks = {"FDB508CB:00000005", "FDB508CB:00000009"};
    c.parkedPerArea = c.maxKept = 6;
    return c;
}
void sources() {
    auto cfg = config();
    TrafficDirector traffic(cfg, 42);
    traffic.observe(1, "world", {}, 1000);
    for (int i = 1; i <= 10; ++i)
        check(traffic.observe(1, "world", {float(i * 8), 0, 0}, 1000 + i * 1000) == 8.f, "speed remains available");
    for (int i = 12; i < 19; ++i) traffic.observe(1, "world", {80, 0, 0}, 1000 * i);
    check(!traffic.roadSpotsTotal(), "sprinting or off-road driving does not author lanes");
    check(!traffic.parkedSpotsTotal(), "a traffic light does not author a parking bay");
    traffic.learnRoad("world", {{80, 0, 0}, 90}, 20000);
    traffic.learnKerb("world", {{80, 10, 0}, 90}, 20000);
    check(traffic.roadSpotsTotal() == 1 && traffic.parkedSpotsTotal() == 1, "native surveys still teach spots");
    ambient::ParkingSurvey survey;
    for (int i = 0; i < 4; ++i) survey.observe(9, 1000, 10.f + i * 6.25f, 0, 0);
    check(!survey.ready(9, 1500, 0, 0, 0), "four samples closer than server spacing cannot start a handoff");
    check(ambient::laneCandidate(12, true, true) && !ambient::laneCandidate(12, false, true) &&
          !ambient::laneCandidate(12, true, false) && !ambient::laneCandidate(50, true, true),
          "only grounded driven ambient traffic can teach a lane");
}
bool spawnNextTo(Vec3 car, Vec3 velocity, bool filler) {
    Registry r;
    auto c = config();
    const float y = filler ? -230.f : -90.f;
    c.parkedSpots.push_back({{0, y, 0}, 0});
    if (filler) {
        c.fillRadius = 300;
        c.parkedFillMin = 180;
        c.parkedFillArea = 80;
    }
    car.y += y;
    r.create(Kind::streetVehicle, Policy::driver, 777, 0, {car, 0, velocity}, "world", 1, 100);
    TrafficDirector traffic(c, 42);
    return !traffic.step(r, {{1, {}, "world"}}, 200).spawned.empty();
}
void obstacles() {
    for (const bool filler : {false, true}) {
        check(!spawnNextTo({6.8f, 0, 2.5f}, {}, filler), "horizontal clearance covers a bad height read");
        check(!spawnNextTo({0, -17, 0}, {0, 28, 0}, filler), "never build a car in an oncoming driver's path");
        check(spawnNextTo({0, -17, 0}, {0, -28, 0}, filler), "traffic moving away does not block the spot");
        check(spawnNextTo({0, -17, 8}, {0, 28, 0}, filler), "traffic on an overpass does not block the lane");
    }
    RegistryConfig limits;
    limits.maxOwnedVehicles = 1;
    Registry r(limits);
    auto c = config();
    c.parked = false;
    c.traffic = true;
    c.drivers = {{42, 1}};
    c.carsPerArea = 2;
    TrafficDirector traffic(c, 9);
    const std::vector<Candidate> drivers{{1, {}, "world"}};
    traffic.learnRoad("world", {{0, -100, 0}, 0}, 100);
    const auto first = traffic.step(r, drivers, 100);
    check(first.spawned.size() == 1, "first moving car is assigned");
    r.create(Kind::streetVehicle, Policy::driver, 777, 0, {{50, -117, 0}, 0, {0, 28, 0}}, "world", 2, 200);
    traffic.learnRoad("world", {{50, -100, 0}, 0}, 200);
    const auto second = traffic.step(r, drivers, 200);
    check(second.spawned.empty() && !traffic.letGo && r.ownedOfClass(1, true) == 1,
          "a rejected spawn cannot force another car to relinquish ownership");
}
void stability() {
    Registry r;
    auto c = config();
    for (int i = 0; i < 6; ++i) c.parkedSpots.push_back({{-25.f + 10.f * i, -30, 0}, 0});
    c.parkedSpots.push_back({{5000, 0, 0}, 0});
    TrafficDirector traffic(c, 9);
    Candidate first{1, {}, "world"}, second{2, {2, 0, 0}, "world"}, away{3, {5000, 75, 0}, "world"};
    first.arriving = first.curtain = true;
    traffic.step(r, {first}, 100);
    first.arriving = first.curtain = false;
    std::map<EntityId, std::pair<std::uint64_t, std::string>> cars;
    for (const auto &[id, e] : r.all()) cars[id] = {e.model, traffic.dress(id)->look};
    check(cars.size() == 6, "shared lot fills behind curtain");
    bool stable = true;
    for (int i = 1; i <= 3600; ++i) {
        first.heading = float(i % 360);
        second.heading = first.heading + 180;
        auto step = traffic.step(r, {first, second, away}, 100 + 500 * i);
        stable &= step.spawned.empty() && step.destroyed.empty() && r.all().size() == cars.size();
        for (const auto &[id, look] : cars)
            stable &= r.find(id) && traffic.dress(id) && r.find(id)->model == look.first && traffic.dress(id)->look == look.second;
    }
    check(stable, "30 minutes at budget preserves nearby parked identities and looks under remote pressure");
    first.position.x = 9656.f;
    for (int i = 1; i <= 1500; ++i) traffic.step(r, {first}, 1800100 + i * 500);
    first.position.x = 0;
    const auto returned = traffic.step(r, {first, second}, 2550600);
    check(returned.spawned.empty() && r.all().size() == cars.size() &&
          std::all_of(cars.begin(), cars.end(), [&](const auto &car) { return r.find(car.first); }),
          "six-mile return after 12 minutes away keeps the same lot without budget pressure");
}
void arrival() {
    Registry r;
    auto c = config();
    // A real surveyed lot competes with many pre-existing kerbs on side streets.
    for (int i = 0; i < 4; ++i) c.parkedSpots.push_back({{10.f + 9.f * i, 0, 0}, 0});
    for (int i = -10; i <= 10; ++i) c.parkedSpots.push_back({{float(i * 10), 100, 0}, 0});
    TrafficDirector traffic(c, 42);
    Candidate arriving{1, {}, "world"};
    arriving.arriving = arriving.curtain = true;
    traffic.step(r, {arriving}, 500);
    unsigned bays = 0;
    for (const auto &[id, e] : r.all())
        bays += ambient::coveredBay(e.sample.position.x, e.sample.position.y, e.sample.position.z);
    check(bays == 4, "nearby shared bays are reserved before distant kerbs during a covered join");
    Registry watched;
    Candidate observer{2, {-20, 0, 0}, "world"};
    observer.heading = 90.f;
    traffic.step(watched, {arriving, observer}, 1000);
    for (const auto &[id, e] : watched.all())
        check(!ambient::coveredBay(e.sample.position.x, e.sample.position.y, e.sample.position.z),
              "a second observer vetoes a visible arrival bay");
}
}
int main() {
    sources();
    obstacles();
    stability();
    arrival();
    std::printf("traffic street tests: %d failures\n", failures);
    return failures ? 1 : 0;
}
