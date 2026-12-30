#pragma once
// Crew dispatch: when two or more players are wanted together
// (their episodes began within startWindowMs of each other and they are within radiusM, in one instance), each one's
// game is told the others (their player entities), so its own police radio can treat them as one incident ("two of
// 'em", "multiple suspects"; the game side registers the crew copies, adapters/larp/dispatch_roles.hpp). Separately,
// the game's own dispatch can be switched off on games the server's police serve, so the two never double up (probe 5).
// Pure rules, no clock of their own (tests/shared_world_v1.cpp).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace sixm::world {

struct CrewConfig {
    bool crewDispatch = false;        ///< [population.police] crew_dispatch
    bool nativeDispatchOff = false;   ///< [population.police] native_dispatch_off
    std::int64_t startWindowMs = 60000;
    float radiusM = 150.f;
    std::size_t maxCrew = 8;          ///< others named to one player
};

struct CrewPlayer {
    std::uint64_t session{}, entity{};  ///< entity: the player's own ped on the wire
    float x{}, y{}, z{};
    std::string instance;
    int wanted{};
    bool capable{};                    ///< negotiated crewDispatchCapability
};

/// What one player's game is told (sent when it changes).
struct CrewView {
    std::vector<std::uint64_t> crew;   ///< the other crew members' player entities, nearest first
    int stars{};
    bool dispatchOff{};
    bool operator==(const CrewView &) const = default;
};

class CrewDispatch {
  public:
    explicit CrewDispatch(CrewConfig c = {}) : cfg_(c) {}
    const CrewConfig &config() const { return cfg_; }
    bool enabled() const { return cfg_.crewDispatch || cfg_.nativeDispatchOff; }

    /// One step. `policeFor(session)`: the server's police serve this player now (dispatch off applies). Returns the
    /// views that changed (session -> view), capable players only.
    template <class PoliceFor>
    std::map<std::uint64_t, CrewView> step(const std::vector<CrewPlayer> &players, std::int64_t nowMs, PoliceFor &&policeFor) {
        // Episode starts.
        std::set<std::uint64_t> present;
        for (const auto &p : players) {
            present.insert(p.session);
            auto &since = since_[p.session];
            if (p.wanted <= 0) since = 0;
            else if (!since) since = nowMs ? nowMs : 1;
        }
        for (auto it = since_.begin(); it != since_.end();) it = present.count(it->first) ? std::next(it) : since_.erase(it);
        std::map<std::uint64_t, CrewView> next;
        for (const auto &p : players) {
            if (!p.capable) continue;
            CrewView v;
            v.stars = std::max(0, p.wanted);
            v.dispatchOff = cfg_.nativeDispatchOff && p.wanted > 0 && policeFor(p.session);
            if (cfg_.crewDispatch && p.wanted > 0) {
                std::vector<std::pair<float, std::uint64_t>> mates;
                for (const auto &o : players) {
                    if (o.session == p.session || o.wanted <= 0 || !o.entity || o.instance != p.instance) continue;
                    const auto a = since_[p.session], b = since_[o.session];
                    if (!a || !b || std::llabs(a - b) > cfg_.startWindowMs) continue;
                    const float d = std::hypot(o.x - p.x, o.y - p.y, o.z - p.z);
                    if (d > cfg_.radiusM) continue;
                    mates.push_back({d, o.entity});
                }
                std::sort(mates.begin(), mates.end());
                for (std::size_t i = 0; i < mates.size() && i < cfg_.maxCrew; ++i) v.crew.push_back(mates[i].second);
            }
            next[p.session] = std::move(v);
        }
        std::map<std::uint64_t, CrewView> changed;
        for (auto &[s, v] : next) {
            auto it = sent_.find(s);
            if (it == sent_.end() ? (v.crew.empty() && !v.dispatchOff) : it->second == v) continue;
            changed[s] = v;
        }
        for (auto it = sent_.begin(); it != sent_.end();) it = next.count(it->first) ? std::next(it) : sent_.erase(it);
        for (const auto &[s, v] : changed) sent_[s] = v;
        return changed;
    }

  private:
    CrewConfig cfg_;
    std::map<std::uint64_t, std::int64_t> since_;  ///< session -> when its current wanted episode began (0: not wanted)
    std::map<std::uint64_t, CrewView> sent_;
};

}  // namespace sixm::world
