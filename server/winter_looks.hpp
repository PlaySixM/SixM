#pragma once
// Winter clothes (0.2.46): while the server's weather is a snow weather, its people are drawn from the warm looks of their
// models: pedestrians, drivers, police, placed people without a look of their own. Model and look number travel as ever,
// so every client, an older one too, shows the same clothes. When the weather turns, only people far from every
// player are changed. Players' characters and the story's are not the server's people: never touched.
//
// Both lists come from tools/creator (winter.txt, winter_people.txt -> winter_looks.inc), or from [population.winter].
#include <algorithm>
#include <cstdint>
#include <random>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sixm::world {

struct WinterConfig {
    bool enabled = true;                                                ///< [population.winter] enabled
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> warm; ///< model -> its warm look numbers (one more often: named more often)
    std::vector<std::uint64_t> people;                                  ///< who is on the street and drives in winter
};

/// What people wear now. The directors share the world's one.
class Season {
  public:
    Season() = default;
    explicit Season(WinterConfig c) : cfg_(std::move(c)) {
        std::erase_if(cfg_.warm, [](const auto &w) { return w.second.empty(); });
        std::erase_if(cfg_.people, [&](std::uint64_t m) { return !warm(m); });
    }
    /// The weather is a snow weather (or no longer). True when people are to dress differently from now on.
    bool snow(bool on) {
        on = on && cfg_.enabled && !cfg_.warm.empty();
        if (on == winter_) return false;
        winter_ = on;
        ++turn_;
        return true;
    }
    bool winter() const { return winter_; }
    std::uint64_t turn() const { return turn_; }  ///< counts the changes
    const std::vector<std::uint32_t> *warm(std::uint64_t model) const {
        const auto it = cfg_.warm.find(model);
        return it == cfg_.warm.end() ? nullptr : &it->second;
    }
    bool isWarm(std::uint64_t model, std::uint32_t look) const {
        const auto *w = warm(model);
        return w && std::find(w->begin(), w->end(), look) != w->end();
    }
    std::size_t models() const { return cfg_.warm.size(); }

    /// A look of this model for now: a warm one in winter when it has one, else any of its `looks`.
    template <class Rng> std::uint32_t look(std::uint64_t model, std::uint32_t looks, Rng &rng) const {
        if (const auto *w = winter_ ? warm(model) : nullptr) return (*w)[pick(w->size(), rng)];
        return std::uniform_int_distribution<std::uint32_t>(0, looks ? looks - 1 : 0)(rng);
    }
    /// A person out of `models` (M: {model, outfits}). In winter only models with a warm look, if any has one.
    template <class M, class Rng> std::pair<std::uint64_t, std::uint32_t> person(const std::vector<M> &models, Rng &rng) const {
        if (winter_) {
            std::vector<const M *> dressed;
            for (const auto &m : models)
                if (warm(m.model)) dressed.push_back(&m);
            if (!dressed.empty()) {
                const auto &m = *dressed[pick(dressed.size(), rng)];
                return {m.model, look(m.model, m.outfits, rng)};
            }
        }
        const auto &m = models[pick(models.size(), rng)];
        return {m.model, look(m.model, m.outfits, rng)};
    }
    /// The same for the street and its drivers: in winter only the winter's people are out (an empty list: as person()).
    template <class M, class Rng> std::pair<std::uint64_t, std::uint32_t> passerBy(const std::vector<M> &models, Rng &rng) const {
        if (!winter_ || cfg_.people.empty()) return person(models, rng);
        const auto model = cfg_.people[pick(cfg_.people.size(), rng)];
        return {model, look(model, 0, rng)};
    }

  private:
    template <class Rng> static std::size_t pick(std::size_t n, Rng &rng) { return std::uniform_int_distribution<std::size_t>(0, n - 1)(rng); }
    WinterConfig cfg_;
    bool winter_{};
    std::uint64_t turn_{};
};

}  // namespace sixm::world
