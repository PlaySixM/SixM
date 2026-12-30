#pragma once
// Shared police (0.2.43, "director
// police"): every game's own random cops and dispatch are off in a shared instance; instead, while the server's wanted
// level of a player is above 0 the server spawns police units near that player, owned by that player's game
// (Policy::sticky: never migrated, never claimed) and tasked there to chase it; every other player sees copies. Units
// scale with the stars (units_per_star, capped by max_units), one new unit per spawn interval; extra units retire when
// the stars drop, all of them when the stars reach 0, when the player leaves, dies, goes into another instance or
// stops being able to run them. A unit is a police car (when the preset lists police vehicles and the player's game runs
// server cars: traffic's car path, the driving officer drawn with the car) with the other officers
// seated in it, or officers on foot.
//
// Pure rules over the entity registry, no clock and no randomness of its own (tests/police_sites.cpp).
#include "server/population.hpp"
#include "shared/npc_behaviour.hpp"

namespace sixm::world {

struct PoliceConfig {
    bool enabled = false;
    std::vector<PedModel> peds;           ///< officer models (required when enabled)
    std::vector<std::uint64_t> vehicles;  ///< police car models; empty: officers on foot
    std::size_t unitsPerStar = 1;
    std::size_t maxUnits = 4;             ///< per wanted player
    std::size_t pedsPerUnit = 2;          ///< officers per unit (the first drives)
    float spawnMin = 70.f;                ///< metres from the wanted player (out of sight, mostly)
    float spawnMax = 160.f;
    std::int64_t spawnEveryMs = 2000;     ///< at most one new unit per wanted player this often
    std::size_t trailLength = 64;         ///< positions kept per player (where it drove: road for the cars)
    float trailSpacing = 10.f;
    /// 0.2.43 fix (two-client test 2026-12-18: arrested by cops only his own game had): the arrest is the
    /// server's. A wanted player on foot, slower than arrestMaxSpeed, with one of its own officers within arrestRadius
    /// for arrestHoldMs is arrested (PoliceStep::arrested): the server clears the stars ("arrested"), the units retire
    /// and resources hear sixm.police.arrested (fine, jail).
    bool arrest = true;
    float arrestRadius = 3.f;
    float arrestMaxSpeed = 1.5f;
    std::int64_t arrestHoldMs = 3000;
};

/// A player as the police see it this step.
struct WantedPlayer {
    SessionId session{};
    Vec3 at{};
    float heading{};       ///< degrees, clockwise from +y (as player poses)
    std::string instance;
    int wanted{};          ///< the server's effective wanted level (0..5)
    bool eligible{};       ///< capable, active, alive, in a populated instance
    std::uint64_t target{};///< the wire entity of the player's ped (the chase target the owner's game is told)
    bool cars{};           ///< its game runs server cars (trafficCapability): units come in police cars
    float speed{};         ///< m/s (the server's marker)
    bool onFoot{true};     ///< not seated in a car (an arrest is on foot)
};

/// 0.2.43 review fix 7: whether a player counts as on foot for an arrest. Seated in anything is not on foot: a shared car
/// (tag 17 enteringSeated, sent only for shared traffic: `seatedShared`), a SixM car (the server's own seat:
/// `seatedSixmCar`), or any other car its game reports (weapon state flag inVehicle, sent on every change by 0.2.43
/// clients: `weaponSeen`, `weaponInVehicle`). Before, a player in its own or a story car was "on foot" and was arrested
/// in the seat. An older client sends no weapon state: the first two still apply.
inline bool onFootForArrest(bool seatedShared, bool seatedSixmCar, bool weaponSeen, bool weaponInVehicle) {
    return !seatedShared && !seatedSixmCar && !(weaponSeen && weaponInVehicle);
}

struct PoliceStep {
    struct Spawn {
        EntityId id{};
        Kind kind{};
        SessionId owner{};
        EntityId link{};         ///< an officer: the car it sits in (0: on foot)
        std::uint64_t target{};  ///< the chase target (wire entity)
        std::uint64_t driverModel{};  ///< a police car: its driving officer (drawn with the car, traffic's path)
        std::uint32_t driverOutfit{};
    };
    std::vector<Spawn> spawned;
    std::vector<EntityId> destroyed;
    std::vector<OwnerChange> owners;
    std::vector<SessionId> arrested;  ///< caught this step (the caller clears their stars)
};

class PoliceDirector {
  public:
    PoliceDirector(PoliceConfig config, std::uint64_t seed) : cfg_(std::move(config)), rng_(seed) {}
    void wear(const Season *s) { season_ = s; }  ///< what people wear now (server/winter_looks.hpp)
    const PoliceConfig &config() const { return cfg_; }
    bool enabled() const { return cfg_.enabled && !cfg_.peds.empty(); }

    /// Units a player with `stars` gets.
    std::size_t unitsFor(int stars) const {
        return stars <= 0 ? 0 : std::min(cfg_.maxUnits, std::size_t(stars) * cfg_.unitsPerStar);
    }

    PoliceStep step(Registry &r, const std::vector<WantedPlayer> &players, std::int64_t nowMs) {
        PoliceStep out;
        if (!enabled()) {
            for (auto &[s, book] : units_) retireAll(r, book.list, out);
            units_.clear();
            return out;
        }
        // Retire the units of players that are gone, cleared or no longer able to run them.
        for (auto it = units_.begin(); it != units_.end();) {
            const WantedPlayer *p = nullptr;
            for (const auto &w : players)
                if (w.session == it->first) p = &w;
            const bool keep = p && p->eligible && p->wanted > 0 && p->instance == it->second.instance;
            if (!keep) {
                retireAll(r, it->second.list, out);
                trail_.erase(it->first);
                it = units_.erase(it);
                continue;
            }
            // A unit the registry no longer holds for its player (destroyed, owner gone): forget it.
            auto &list = it->second.list;
            for (auto &u : list) {
                const auto owned = [&](EntityId id) {
                    const Entity *e = r.find(id);
                    return e && e->owner == it->first;
                };
                if ((u.vehicle && !owned(u.vehicle)) || std::any_of(u.peds.begin(), u.peds.end(), [&](EntityId id) { return !owned(id); })) {
                    retire(r, u, out);
                    u = {};
                }
            }
            std::erase_if(list, [](const Unit &u) { return !u.vehicle && u.peds.empty(); });
            const std::size_t want = unitsFor(p->wanted);
            while (list.size() > want) {
                retire(r, list.back(), out);
                list.pop_back();
            }
            // The arrest: its own officer next to it while it stands still on foot, for arrestHoldMs.
            auto &book = it->second;
            const float near = nearestOfficer(r, list, it->first, p->at);
            if (cfg_.arrest && p->onFoot && p->speed <= cfg_.arrestMaxSpeed && near <= cfg_.arrestRadius) {
                if (!book.closeSince) book.closeSince = nowMs ? nowMs : 1;
                if (nowMs - book.closeSince >= cfg_.arrestHoldMs) {
                    out.arrested.push_back(it->first);
                    book.closeSince = 0;
                }
            } else {
                book.closeSince = 0;
            }
            ++it;
        }
        // Trails and new units.
        for (const auto &w : players) {
            if (!w.eligible) continue;
            auto &t = trail_[w.session];
            if (t.empty() || distance(t.back(), w.at) >= cfg_.trailSpacing) {
                t.push_back(w.at);
                while (t.size() > cfg_.trailLength) t.pop_front();
            }
            if (w.wanted <= 0) continue;
            auto &book = units_[w.session];
            if (book.list.empty()) book.instance = w.instance;
            if (book.list.size() >= unitsFor(w.wanted) || nowMs < book.nextSpawnMs) continue;
            book.nextSpawnMs = nowMs + cfg_.spawnEveryMs;
            book.list.push_back(spawnUnit(r, w, nowMs, out));
        }
        std::erase_if(units_, [](const auto &e) { return e.second.list.empty() && !e.second.nextSpawnMs; });
        return out;
    }

    /// Units (live) of a session.
    std::size_t units(SessionId s) const {
        auto it = units_.find(s);
        return it == units_.end() ? 0 : it->second.list.size();
    }
    std::size_t total() const {
        std::size_t n = 0;
        for (const auto &[s, b] : units_) n += b.list.size();
        return n;
    }

  private:
    struct Unit {
        EntityId vehicle{};
        std::vector<EntityId> peds;
    };
    struct Book {
        std::string instance;
        std::vector<Unit> list;
        std::int64_t nextSpawnMs{};
        std::int64_t closeSince{};  ///< an officer has been within arrestRadius of the still player since (0: not)
    };
    /// The distance from `at` to the nearest live officer of `owner`'s units (where its game last reported it).
    static float nearestOfficer(const Registry &r, const std::vector<Unit> &list, SessionId owner, const Vec3 &at) {
        float best = 1e9f;
        for (const auto &u : list)
            for (const auto id : u.peds)
                if (const Entity *e = r.find(id); e && e->owner == owner && !e->dormant) best = std::min(best, distance(e->sample.position, at));
        return best;
    }

    /// Where a unit appears: a trail point between spawnMin and spawnMax (where the player went: road when it drove),
    /// else spawnMin behind the player along its heading.
    Vec3 spawnPoint(const WantedPlayer &w) {
        std::vector<Vec3> ok;
        if (auto it = trail_.find(w.session); it != trail_.end())
            for (const auto &p : it->second) {
                const float d = distance(p, w.at);
                if (d >= cfg_.spawnMin && d <= cfg_.spawnMax) ok.push_back(p);
            }
        if (!ok.empty()) return ok[std::uniform_int_distribution<std::size_t>(0, ok.size() - 1)(rng_)];
        const float a = w.heading * 3.14159265f / 180.f;
        return {w.at.x - std::sin(a) * cfg_.spawnMin, w.at.y - std::cos(a) * cfg_.spawnMin, w.at.z};
    }

    const Season *season_{};
    Unit spawnUnit(Registry &r, const WantedPlayer &w, std::int64_t nowMs, PoliceStep &out) {
        Unit u;
        const Vec3 at = spawnPoint(w);
        // Facing the player (degrees clockwise from +y).
        const float heading = std::atan2(w.at.x - at.x, w.at.y - at.y) * 180.f / 3.14159265f;
        const auto officer = [&]() -> std::pair<std::uint64_t, std::uint32_t> {
            static const Season any;
            return (season_ ? *season_ : any).person(cfg_.peds, rng_);
        };
        std::size_t peds = std::max<std::size_t>(1, cfg_.pedsPerUnit);
        if (!cfg_.vehicles.empty() && w.cars) {  // a police car with its driving officer; the others ride along (link)
            const auto model = cfg_.vehicles[std::uniform_int_distribution<std::size_t>(0, cfg_.vehicles.size() - 1)(rng_)];
            const auto [dm, dout] = officer();
            u.vehicle = r.create(Kind::policeVehicle, Policy::sticky, model, 0, {at, heading, {}}, w.instance, w.session, nowMs, {},
                                 &out.owners);
            out.spawned.push_back({u.vehicle, Kind::policeVehicle, w.session, 0, w.target, dm, dout});
            --peds;
        }
        for (std::size_t i = 0; i < peds; ++i) {
            const auto [pm, outfit] = officer();
            const PedModel m{pm, 1};
            // On foot, officers stand a metre apart; in a car they sit in it (the game seats them, driver first).
            const Vec3 p = u.vehicle ? at : Vec3{at.x + float(i), at.y, at.z};
            const auto id = r.create(Kind::policePed, Policy::sticky, m.model, outfit, {p, heading, {}}, w.instance, w.session, nowMs,
                                     {}, &out.owners);
            u.peds.push_back(id);
            out.spawned.push_back({id, Kind::policePed, w.session, u.vehicle, w.target});
        }
        return u;
    }
    static void retire(Registry &r, const Unit &u, PoliceStep &out) {
        for (const auto id : u.peds)
            if (r.destroy(id)) out.destroyed.push_back(id);
        if (u.vehicle && r.destroy(u.vehicle)) out.destroyed.push_back(u.vehicle);
    }
    static void retireAll(Registry &r, std::vector<Unit> &list, PoliceStep &out) {
        for (const auto &u : list) retire(r, u, out);
        list.clear();
    }

    PoliceConfig cfg_;
    std::mt19937_64 rng_;
    std::map<SessionId, Book> units_;
    std::unordered_map<SessionId, std::deque<Vec3>> trail_;
};

}  // namespace sixm::world
