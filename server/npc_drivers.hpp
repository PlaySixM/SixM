#pragma once
// People who drive for a script (0.2.49, a server owner's wish: stolen-car chases): msix.npcs.spawn with `vehicle`, and
// msix.npcs.drive. The car and its driver are one shared-traffic car (Kind::npcVehicle, Policy::nearest, Entity::scripted):
// which player's game runs it, how it goes to another one, how everybody else sees it and how a player takes it are the
// registry's and the traffic's (server/entity_registry.hpp, server/traffic.hpp), nothing here. This only keeps what the
// script ordered and works out where the driver goes now; PopulationWorld sends that to the game that runs the car (tag 27).
// Without anybody near the car stands where it was; its order goes with the enter to the next game that runs it.
//
// Fleeing is worked out here, not in the game: the driver is sent to a place on the far side of whoever it runs from, and
// to another one when that no longer leads away or the car gets no further.
//
// Pure rules, no clock and no randomness (tests/npc_drivers.cpp).
#include "protocol/codec.hpp"
#include "server/entity_registry.hpp"
#include "shared/drive_style.hpp"
#include <functional>
#include <map>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

namespace sixm::world {

struct DriverOrder {
    enum Kind : std::uint8_t { stop, to, wander, flee };
    Kind kind{stop};
    Vec3 at{};                 ///< to: where. flee without `from`: the place to get away from
    SessionId from{};          ///< flee: the player to get away from
    float speed{};             ///< m/s
    std::uint8_t style{drive::normal};
    float arriveM = 15.f;      ///< to: there when this near (a place off the road is reached from the road beside it)
};
inline const char *orderName(DriverOrder::Kind k) {
    static constexpr const char *names[] = {"stop", "to", "wander", "flee"};
    return names[k];
}

class DriverDirector {
  public:
    static constexpr std::size_t perResource = 32;  ///< as a site's extras
    static constexpr float fleeM = 400.f;           ///< how far away a fleeing driver's next place is
    static constexpr float fleeNextM = 120.f;       ///< ...and how near it before the next one
    static constexpr std::int64_t fleeAgainMs = 4000, stuckMs = 4000;

    struct Driver {
        std::string resource;
        std::uint32_t starts{};    ///< the resource's start it was made in (a stopped or restarted one leaves none behind)
        DriverOrder order;
        Vec3 goal{};               ///< flee: where it goes now
        bool hasGoal{};
        std::int64_t goalMs{};
        Vec3 pursuer{};            ///< flee: where whoever it runs from was last
        Vec3 last{};               ///< where it last got further
        std::int64_t lastMs{};
        unsigned turns{};          ///< how often it stood: the next place lies another way
        bool taken{}, wrecked{};
        bool removed{};            ///< by its script: gone, or waiting for a player to get out
    };
    /// What a script hears about its driver (the event npcs.driver).
    struct Event {
        EntityId id{};
        const char *what{};        ///< arrived, taken, wrecked
        SessionId session{};       ///< taken: who
    };

    std::size_t count(const std::string &resource = {}) const {  ///< the server's, or a resource's
        std::size_t n = 0;
        for (const auto &[id, d] : drivers_) n += !d.removed && (resource.empty() || d.resource == resource);
        return n;
    }
    void remove(EntityId id) {
        if (const auto it = drivers_.find(id); it != drivers_.end()) it->second.removed = true;
    }
    const Driver *find(EntityId id) const {
        const auto it = drivers_.find(id);
        return it == drivers_.end() ? nullptr : &it->second;
    }
    const std::map<EntityId, Driver> &all() const { return drivers_; }

    void add(EntityId id, std::string resource, std::uint32_t starts, const DriverOrder &order, Vec3 at, std::int64_t nowMs) {
        auto &d = drivers_[id];
        d.resource = std::move(resource);
        d.starts = starts;
        d.last = at;
        give(id, order, nowMs);
    }
    void forget(EntityId id) { drivers_.erase(id); }
    /// A new order. False: no such driver, or nobody is at the wheel any more.
    bool give(EntityId id, const DriverOrder &order, std::int64_t nowMs) {
        const auto it = drivers_.find(id);
        if (it == drivers_.end() || it->second.taken || it->second.wrecked) return false;
        auto &d = it->second;
        d.order = order;
        d.hasGoal = false;
        d.pursuer = order.at;
        d.lastMs = nowMs;
        d.turns = 0;
        return true;
    }
    /// A player pulled the driver out (true once).
    bool taken(EntityId id, SessionId by) {
        const auto it = drivers_.find(id);
        if (it == drivers_.end() || it->second.taken) return false;
        it->second.taken = true;
        it->second.order.kind = DriverOrder::stop;
        events.push_back({id, "taken", by});
        return true;
    }
    /// The game that runs it says the car is wrecked (true once).
    bool wrecked(EntityId id) {
        const auto it = drivers_.find(id);
        if (it == drivers_.end() || it->second.wrecked) return false;
        it->second.wrecked = true;
        it->second.order.kind = DriverOrder::stop;
        events.push_back({id, "wrecked", 0});
        return true;
    }
    /// An accepted sample. True: it has arrived and stops (its order changed).
    bool sampled(EntityId id, Vec3 at) {
        const auto it = drivers_.find(id);
        if (it == drivers_.end()) return false;
        auto &o = it->second.order;
        if (o.kind != DriverOrder::to || std::hypot(at.x - o.at.x, at.y - o.at.y) > o.arriveM || std::abs(at.z - o.at.z) > 25.f) return false;
        o.kind = DriverOrder::stop;
        events.push_back({id, "arrived", 0});
        return true;
    }
    /// Twice a second: the fleeing drivers' places. `player`: where a session's player is, in that instance (nothing: not
    /// there). Returns the drivers whose game must hear of a new place.
    std::vector<EntityId> step(const Registry &r, const std::function<std::optional<Vec3>(SessionId, const std::string &)> &player, std::int64_t nowMs) {
        std::vector<EntityId> changed;
        for (auto &[id, d] : drivers_) {
            const auto *e = r.find(id);
            if (!e || d.order.kind != DriverOrder::flee) continue;
            const Vec3 at = e->sample.position;
            if (d.order.from)
                if (const auto p = player(d.order.from, e->instance)) d.pursuer = *p;
            bool stands = false;
            if (!e->owner || !e->sampled || std::hypot(at.x - d.last.x, at.y - d.last.y) > 8.f) d.last = at, d.lastMs = nowMs;
            else stands = nowMs - d.lastMs >= stuckMs;
            if (d.hasGoal && !stands && std::hypot(d.goal.x - at.x, d.goal.y - at.y) > fleeNextM &&
                (nowMs - d.goalMs < fleeAgainMs || leadsAway(d, at))) continue;
            if (stands) ++d.turns, d.lastMs = nowMs;
            else if (d.hasGoal) d.turns = 0;
            place(d, at, e->sample.heading);
            d.hasGoal = true;
            d.goalMs = nowMs;
            changed.push_back(id);
        }
        return changed;
    }
    /// Tag 27.
    DriveOrder wire(EntityId id) const {
        const auto *d = find(id);
        if (!d) return {};
        DriveOrder o{DriveOrder::stop, d->order.style, d->order.speed};
        const auto go = [&](Vec3 at) { o.order = DriveOrder::to, o.x = at.x, o.y = at.y, o.z = at.z; };
        if (d->order.kind == DriverOrder::to) go(d->order.at);
        else if (d->order.kind == DriverOrder::wander) o.order = DriveOrder::wander;
        else if (d->order.kind == DriverOrder::flee) {
            if (d->hasGoal) go(d->goal);
            else o.order = DriveOrder::wander;  // until the next step
        }
        return o;
    }
    std::vector<Event> events;

  private:
    /// Not towards whoever it runs from: the place lies within 100 degrees of straight away. Far enough off, any way will do.
    static bool leadsAway(const Driver &d, Vec3 at) {
        const float ax = at.x - d.pursuer.x, ay = at.y - d.pursuer.y, gx = d.goal.x - at.x, gy = d.goal.y - at.y;
        const float a = std::hypot(ax, ay), g = std::hypot(gx, gy);
        if (a > 250.f || a < 1.f || g < 1.f) return true;
        return (ax * gx + ay * gy) / (a * g) > -.17f;
    }
    static void place(Driver &d, Vec3 at, float heading) {
        float dx = at.x - d.pursuer.x, dy = at.y - d.pursuer.y;
        float l = std::hypot(dx, dy);
        const float h = heading * float(std::numbers::pi) / 180.f;
        if (l < 1.f || l > 250.f) dx = std::sin(h), dy = std::cos(h), l = 1.f;  // right on it, or lost: straight on
        // Stood there: 70 degrees to one side, then to the other, then back.
        static constexpr float turn[] = {0.f, 70.f, -70.f, 140.f, -140.f};
        const float t = turn[d.turns % 5] * float(std::numbers::pi) / 180.f;
        const float x = (dx * std::cos(t) - dy * std::sin(t)) / l, y = (dx * std::sin(t) + dy * std::cos(t)) / l;
        d.goal = {at.x + x * fleeM, at.y + y * fleeM, at.z};
    }
    std::map<EntityId, Driver> drivers_;
};

}  // namespace sixm::world
