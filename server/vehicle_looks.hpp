#pragma once
// 0.2.43: one look per spawned car on the server, the same for every player. Every game creates its own copy of a SixM car, and the game picks a paint preset for each copy on its own: two
// players saw two colours. The server now keeps one look per spawn (shared/vehicle_look.hpp), sends it to every
// player who sees the car and takes the games' readbacks to fill and update it. Pure logic, no gameplay service:
// GameplayCapabilities (server/capabilities.cpp) feeds it each stream pass and sends what it says.
//
// Where a car's look comes from, in order:
//   1. its record's metadata.look (a personal vehicle's saved paint, online.garage; a resource may set it at any time);
//   2. the first look report: the driver's game, or with no driver that reports, any player's game within the stream.
//      Every other game then shows that copy's paint;
//   3. the driver's changes (Mod Shop, Kerosene paint): only from the driver, at most one change every changeMs.
// A look lives as long as the spawn: a new generation starts again from metadata.look.
//
// Wire (vehicleLookCapability, protocol/codec.hpp): the notice vehicle.look {vehicle_id, generation, entity, rev, look, state}
// ("state", 0.2.43 fix 3: the condition slots of the look, sent apart so an older 0.2.43 client never fits them as parts)
// goes to a session when the car enters its stream with a look, and again only when rev changes (never with a pose:
// vehicle.state is resent at 4 Hz while the car moves); vehicle.state carries look_rev (0: no look yet). Sessions
// without the capability get neither, and their reports are refused.
#include "shared/vehicle_look.hpp"
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace sixm {

class VehicleLookBook {
  public:
    using Ms = std::uint64_t;
    /// A driver's next change is taken this long after the last one.
    static constexpr Ms changeMs = 2000;
    struct Car {
        std::uint64_t generation{};
        std::string look;  ///< canonical text ("" none yet)
        std::uint64_t rev{};  ///< server-wide serial of the look (0 none)
        std::string seed;  ///< the metadata.look text last seen
        Ms changedAt{};
        std::string conditionBy;  ///< 0.2.43 fix 3: the session whose report gave the condition slots ("" none)
    };
    enum class Seed { unchanged, none, seeded, changed, invalid };
    /// The server's tick: a spawned car and its record's metadata.look text ("" when it has none). A new car or a new
    /// spawn starts from it; a later change of metadata.look (a resource saved a new look) replaces the car's look.
    Seed observe(const std::string &vehicle, std::uint64_t generation, std::string_view metadataLook, Ms now) {
        auto it = cars_.find(vehicle);
        if (it == cars_.end() || it->second.generation != generation) {
            Car car{generation};
            car.seed = std::string(metadataLook);
            const auto canon = vlook::canonical(metadataLook);
            Seed result = metadataLook.empty() ? Seed::none : canon ? Seed::seeded : Seed::invalid;
            if (canon && !canon->empty()) {
                car.look = *canon;
                car.rev = ++serial_;
            } else if (canon) {
                result = Seed::none;
            }
            cars_[vehicle] = std::move(car);
            return result;
        }
        auto &car = it->second;
        if (metadataLook == car.seed) return Seed::unchanged;
        car.seed = std::string(metadataLook);
        const auto canon = vlook::canonical(metadataLook);
        if (!canon) return Seed::invalid;
        if (canon->empty() || *canon == car.look) return Seed::unchanged;
        car.look = *canon;
        car.rev = ++serial_;
        car.changedAt = now;
        return Seed::changed;
    }
    /// Forgets every car not in `spawned` (call after observing them all).
    void retain(const std::set<std::string> &spawned) {
        for (auto it = cars_.begin(); it != cars_.end();) it = spawned.contains(it->first) ? std::next(it) : cars_.erase(it);
    }
    const Car *find(const std::string &vehicle) const {
        const auto it = cars_.find(vehicle);
        return it == cars_.end() ? nullptr : &it->second;
    }
    std::uint64_t rev(const std::string &vehicle) const {
        const auto *car = find(vehicle);
        return car ? car->rev : 0;
    }

    // ---- reports: "vehicle-look <entity> <generation> <look>" ----------------------------------------------------
    enum class Verdict { accepted, unchanged, invalid, stale, notAllowed, rateLimited, unsupported };
    struct Report {
        std::string_view session, vehicle;
        std::uint64_t generation{};
        std::string_view text;
        bool controller{};     ///< the reporter drives the car (seat 0)
        bool driverReports{};  ///< someone drives it whose client negotiated the capability
        bool nearby{};         ///< the reporter is within the car's stream radius
        Ms now{};
    };
    struct Outcome {
        Verdict verdict{};
        std::string reason;
        bool first{};  ///< accepted as the car's first look
    };
    Outcome report(const Report &r) {
        if (!client(std::string(r.session))) return {Verdict::unsupported, "unsupported: this client did not negotiate vehicle looks"};
        auto it = cars_.find(std::string(r.vehicle));
        if (it == cars_.end() || it->second.generation != r.generation) return {Verdict::stale, "stale: this spawn of the vehicle no longer exists"};
        auto canon = vlook::canonical(r.text);
        if (!canon || canon->empty()) return {Verdict::invalid, "invalid: not a vehicle look"};
        // 0.2.43 fix 3: a car's condition (damage, engine, lights, radio track) comes from its driver only; a nearby player's
        // first look gives the paint (its game reads no condition, and none is taken from it).
        if (!r.controller)
            if (const auto look = vlook::parse(*canon)) canon = vlook::format(vlook::split(*look).first);
        if (canon->empty()) return {Verdict::invalid, "invalid: not a vehicle look"};
        auto &car = it->second;
        const bool first = car.look.empty();
        if (first ? !(r.controller || (!r.driverReports && r.nearby)) : !r.controller)
            return {Verdict::notAllowed, first ? "not-owner: the driver reports this car's look, or a player near it when nobody drives"
                                               : "not-owner: only the driver changes a car's look"};
        if (*canon == car.look) return {Verdict::unchanged, "unchanged"};
        if (car.changedAt && r.now - car.changedAt < changeMs) return {Verdict::rateLimited, "rate-limited: one look change every 2 seconds"};
        car.look = *canon;
        car.rev = ++serial_;
        car.changedAt = r.now ? r.now : 1;
        const auto kept = vlook::parse(car.look);
        car.conditionBy = kept && kept->count != vlook::split(*kept).first.count ? std::string(r.session) : std::string();
        return {Verdict::accepted, first ? "look set" : "look changed", first};
    }
    /// 0.2.43 fix 3 (audit 2): the session that drives `vehicle` now ("" nobody). Another driver than the one whose report
    /// gave the car's condition (an older client that never reports one, a car changing hands) drops it: no game goes on
    /// putting the last driver's damage and song on the car. Nobody driving keeps it (a late joiner sees the parked car as
    /// it was left). True when the look changed.
    bool driver(const std::string &vehicle, const std::string &session) {
        auto it = cars_.find(vehicle);
        if (it == cars_.end() || session.empty() || it->second.conditionBy.empty() || it->second.conditionBy == session) return false;
        auto &car = it->second;
        car.conditionBy.clear();
        const auto look = vlook::parse(car.look);
        if (!look) return false;
        const auto paint = vlook::format(vlook::split(*look).first);
        if (paint == car.look) return false;
        car.look = paint;
        car.rev = ++serial_;
        return true;
    }

    // ---- sessions and deliveries ---------------------------------------------------------------------------------
    /// The session negotiated vehicleLookCapability (true), or its connection ended (false: everything about it goes).
    void setClient(const std::string &session, bool on) {
        if (on) clients_.insert(session);
        else {
            clients_.erase(session);
            delivered_.erase(session);
        }
    }
    bool client(const std::string &session) const { return clients_.contains(session); }
    struct Notice {
        std::uint64_t generation{}, rev{};
        std::string look;   ///< paint, parts, radio station, siren: what every 0.2.43 client knows
        std::string state;  ///< 0.2.43 fix 3: the condition slots (vlook::conditionSlot), "" none; an older client ignores it
    };
    /// The vehicle.look notice `session` needs for `vehicle` now: on its stream enter when the car has a look, then
    /// only when the look changes. Nothing for a session without the capability.
    std::optional<Notice> deliver(const std::string &session, const std::string &vehicle) {
        if (!client(session)) return std::nullopt;
        const auto *car = find(vehicle);
        if (!car || !car->rev) return std::nullopt;
        auto &sent = delivered_[session][vehicle];
        if (sent == car->rev) return std::nullopt;
        sent = car->rev;
        Notice notice{car->generation, car->rev, car->look, {}};
        if (const auto look = vlook::parse(car->look)) {  // canonical already: always parses
            const auto [paint, state] = vlook::split(*look);
            notice.look = vlook::format(paint);
            notice.state = vlook::format(state);
        }
        return notice;
    }
    /// The car left the session's stream (vehicle.removed): on its next enter the look is sent again.
    void left(const std::string &session, const std::string &vehicle) {
        if (auto it = delivered_.find(session); it != delivered_.end()) it->second.erase(vehicle);
    }
    /// The session stopped playing (a character switch keeps the connection, and its capability).
    void forgetViewer(const std::string &session) { delivered_.erase(session); }

  private:
    std::map<std::string, Car> cars_;
    std::set<std::string> clients_;
    std::map<std::string, std::map<std::string, std::uint64_t>> delivered_;  // session -> vehicle -> rev sent
    std::uint64_t serial_{};
};

} // namespace sixm
