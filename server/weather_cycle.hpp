#pragma once
// The server's weather cycle (0.2.43), like GTA Online and FiveM
// servers: the server picks the next weather on a schedule and every player's game shows it (world.state; the game
// module blends to it over transition_s, a joiner gets it at once: adapters/larp/world_settings.hpp).
//
// gameplay.toml [world.weather]: enabled, min_minutes / max_minutes (real minutes one weather lasts, picked at random in
// between), transition_s, step and types = [{name, weight, level}]. The next weather is a weighted pick among the types
// whose level is within `step` of the current one (level 0 clear ... 4 storm), so the sky builds up and clears through
// cloud instead of jumping from sun to a thunderstorm. A weather set from outside (a resource, /weather) is kept for a
// full interval before the cycle moves on from it; /weather <name> holds it until /weather auto (hold()).
// Pure logic, every platform; GameplayCapabilities (server/capabilities.cpp) runs it.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

namespace sixm::weather {

struct Type {
    std::string name;
    double weight = 1;
    int level = 0;
};

struct CycleConfig {
    bool enabled = false;
    std::int64_t min_s = 900, max_s = 1800;  ///< real seconds one weather lasts (picked uniformly in between)
    std::int64_t transition_s = 60;           ///< the game blends to the next weather over this long
    int step = 1;                             ///< the largest level change from one weather to the next
    std::vector<Type> types;
};

class Cycle {
    CycleConfig cfg_;
    std::mt19937_64 rng_;
    std::string last_;           // what the cycle set, or the outside weather it follows
    std::int64_t nextAt_ = 0;    // ms of the next change
    bool held_ = false;

    const Type *find(const std::string &name) const {
        for (const auto &t : cfg_.types)
            if (t.name == name) return &t;
        return nullptr;
    }
    std::int64_t duration() {
        const std::int64_t lo = std::max<std::int64_t>(1, cfg_.min_s), hi = std::max(lo, cfg_.max_s);
        return std::uniform_int_distribution<std::int64_t>(lo, hi)(rng_) * 1000;
    }

  public:
    Cycle(CycleConfig cfg, std::uint64_t seed) : cfg_(std::move(cfg)), rng_(seed) {}

    bool enabled() const { return cfg_.enabled && !cfg_.types.empty(); }
    bool held() const { return held_; }
    std::int64_t nextChangeMs() const { return nextAt_; }
    std::int64_t transitionS() const { return cfg_.transition_s; }
    const CycleConfig &config() const { return cfg_; }

    /// A weighted pick among the types within `step` levels of `from` (any type when `from` is none of them).
    std::string pick(const std::string &from) {
        const Type *cur = find(from);
        std::vector<const Type *> options;
        std::vector<double> weights;
        for (const auto &t : cfg_.types)
            if (t.weight > 0 && (!cur || std::abs(t.level - cur->level) <= cfg_.step)) {
                options.push_back(&t);
                weights.push_back(t.weight);
            }
        if (options.empty()) return cur ? cur->name : (cfg_.types.empty() ? std::string{} : cfg_.types.front().name);
        std::discrete_distribution<std::size_t> d(weights.begin(), weights.end());
        return options[d(rng_)]->name;
    }

    /// The weather the world starts with: `initial` when it is one of the types, else a weighted pick.
    std::string start(std::int64_t nowMs, const std::string &initial) {
        if (!enabled()) return initial;
        last_ = find(initial) ? initial : pick({});
        nextAt_ = nowMs + duration();
        return last_;
    }

    /// One pass with the world's weather now. Returns the weather to set now ("" for none).
    std::string update(std::int64_t nowMs, const std::string &current) {
        if (!enabled() || held_) return {};
        if (!nextAt_) {
            start(nowMs, current);
            return last_ == current ? std::string{} : last_;
        }
        if (current != last_) {  // set from outside: kept for a full interval
            last_ = current;
            nextAt_ = nowMs + duration();
            return {};
        }
        if (nowMs < nextAt_) return {};
        nextAt_ = nowMs + duration();
        const std::string next = pick(current);
        if (next == current) return {};
        last_ = next;
        return next;
    }

    /// /weather <name> holds the operator's weather (on); /weather auto (off) lets the cycle move on from `current`, the
    /// world's weather, on its next pass.
    void hold(bool on, std::int64_t nowMs, const std::string &current = {}) {
        held_ = on;
        if (!on) {
            last_ = current;  // the held weather counts as the cycle's own: no extra interval
            nextAt_ = nowMs;
        }
    }
};

}  // namespace sixm::weather
