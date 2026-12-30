#pragma once
// "Hidden too long" watchdog (0.2.43).
// The game module hides some entities on purpose and for a short time only: a server car until
// its paint holds (traffic_host.inl, at most vehicle_look_apply.hpp showAfterMs), another player's replica until it is
// dressed (outfit_host.inl, DressHold::holdMs). Whatever the cause (the game not undoing alpha on a seated ped, a hold
// forgotten while its ped lived on, a handle that changed, something else entirely), a ped or car this module shows
// must never stay hidden. Each host reads, every readEveryMs, whether the entity is hidden (alpha below 255 or not
// visible: GET_ENTITY_ALPHA, IS_ENTITY_VISIBLE, VISE natives-verified) and says whether it means it hidden now and for
// how long it may; the watch answers when to put it back (RESET_ENTITY_ALPHA, SET_ENTITY_VISIBLE TRUE), and whether to
// log it (once per hidden episode). Pure: tests/visibility_watch in core-tests.
#include <cstdint>
#include <iterator>
#include <map>

namespace sixm::larp {

class VisibilityWatch {
  public:
    static constexpr std::uint64_t readEveryMs = 500;  ///< how often a host reads an entity (the natives cost a little)
    static constexpr std::uint64_t retryMs = 500;      ///< between two put-backs of one entity
    static constexpr std::uint64_t forgetMs = 10000;   ///< an entity not read for this long is forgotten
    // Never fold the two handle words into one. Adjacent handles could
    // otherwise share the read deadline and starve the second body forever.
    struct Key {
        std::uint64_t a, b;
        constexpr Key(std::uint64_t first, std::uint64_t second = 0) : a(first), b(second) {}
        bool operator<(const Key& rhs) const {
            return a < rhs.a || (a == rhs.a && b < rhs.b);
        }
    };
    enum class Why { none, notIntended, tooLong };
    struct Verdict {
        bool unhide{};  ///< put it back now
        Why why{Why::none};
        bool log{};                ///< the first put-back of this hidden episode
        std::uint64_t hiddenMs{};  ///< hidden for this long (as far as the watch has seen)
    };
    /// One reading of entity `key`: `hidden` as the game says; `intended`: this module means it hidden now, for at most
    /// `maxIntendedMs` (0: no limit given, but intended hides are expected to end by themselves).
    Verdict observe(Key key, bool hidden, bool intended, std::uint64_t maxIntendedMs, std::uint64_t now) {
        const std::uint64_t t = now ? now : 1;  // 0 means "never" in a record
        auto &r = seen_[key];
        r.lastSeen = t;
        Verdict v;
        if (!hidden) {
            r.hiddenSince = 0;
            r.logged = false;
            r.intendedSince = intended ? (r.intendedSince ? r.intendedSince : t) : 0;
            return v;
        }
        if (!r.hiddenSince) r.hiddenSince = t;
        v.hiddenMs = t - r.hiddenSince;
        if (intended) {
            if (!r.intendedSince) r.intendedSince = t;
            if (!maxIntendedMs || t - r.intendedSince <= maxIntendedMs) return v;
            v.why = Why::tooLong;
        } else {
            r.intendedSince = 0;
            v.why = Why::notIntended;
        }
        if (r.lastTry && t - r.lastTry < retryMs) return v;
        r.lastTry = t;
        v.unhide = true;
        v.log = !r.logged;
        r.logged = true;
        ++unhidden_;
        return v;
    }
    /// Whether `key` is due a reading (every readEveryMs).
    bool due(Key key, std::uint64_t now) const {
        const auto it = seen_.find(key);
        return it == seen_.end() || now < it->second.lastSeen || now - it->second.lastSeen >= readEveryMs;
    }
    /// Forgets entities not read for forgetMs (gone, or out of the host's hands).
    void forget(std::uint64_t now) {
        for (auto it = seen_.begin(); it != seen_.end();)
            it = now > it->second.lastSeen && now - it->second.lastSeen > forgetMs ? seen_.erase(it) : std::next(it);
    }
    std::size_t size() const { return seen_.size(); }
    unsigned unhidden() const { return unhidden_; }
    static const char *text(Why w) {
        return w == Why::tooLong ? "hidden too long" : w == Why::notIntended ? "hidden, not by SixM's intent" : "";
    }

  private:
    struct Record {
        std::uint64_t lastSeen{}, hiddenSince{}, intendedSince{}, lastTry{};
        bool logged{};
    };
    std::map<Key, Record> seen_;
    unsigned unhidden_{};
};

}  // namespace sixm::larp
