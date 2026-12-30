#pragma once
// 0.2.43 final review (findings 4 and 5): the limits on the game module's NPC reports (npc-engage, npc-hit, npc-body,
// npc-adopt, npc-release; server/combat.cpp npcCommand). They skip the command bucket every other command shares
// (server/gameplay.cpp), so they have their own here:
//   * a token bucket per session, kind and NPC (the parsed entity id; the robbery-site hash for npc-adopt): bursts pass (a
//     client flushes the hits on two officers at once, client/npc_combat.hpp flush), a stream does not;
//   * one bucket per session over all of them (a client naming a new entity every time gets no fresh burst each time),
//     and at most maxKeys NPCs remembered per session (idle full buckets go first);
//   * `force`: a report that must never be lost (an NPC's state change to dead: BodyWatch never sends it again) passes
//     whatever is left, and is still charged;
//   * everything about a session goes when it leaves (forget), and the log lines each kind writes per session are
//     counted so a stream writes the first logFirst and then one in logEvery (logDue).
// Pure logic, no clock of its own (tests/combat_tests.cpp "npc-rate").
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <string>
#include <utility>

namespace sixm::combat {

class NpcReportLimits {
  public:
    /// zone (0.2.43 world-sync, area models): one bucket per session (key 0), never one per model.
    enum Kind : int { engage = 0, hit = 1, body = 2, adopt = 3, release = 4, zone = 5 };
    static constexpr int kinds = 6;
    struct Rate {
        double perSecond{}, burst{};
    };
    /// Per session, kind and NPC. The client sends an engage per NPC at most once a second and hits per NPC and weapon
    /// every 100 ms (client/npc_combat.hpp); a body reports normal, ragdoll, down and dead as its engine changes it.
    static constexpr std::array<Rate, kinds> perNpc{{{2, 4}, {20, 12}, {12, 8}, {1, 3}, {2, 4}, {2, 8}}};
    /// Per session over every kind and NPC.
    static constexpr Rate perSession{80, 60};
    static constexpr std::size_t maxKeys = 256;
    static constexpr std::uint64_t logFirst = 20, logEvery = 50;

    /// One report of `kind` about `key` from `session` at `now` (ms). True: handle it; false: too frequent.
    bool take(const std::string &session, Kind kind, std::uint64_t key, std::uint64_t now, bool force = false) {
        auto &s = sessions_[session];
        refill(s.all, perSession, now);
        const std::pair<int, std::uint64_t> id{int(kind), key};
        auto it = s.keys.find(id);
        if (it == s.keys.end()) {
            if (s.keys.size() >= maxKeys) prune(s, now);
            if (s.keys.size() >= maxKeys) {  // a flood of new ids: wait for the old ones to go idle
                if (!force) return false;
                s.all.tokens = std::max(0.0, s.all.tokens - 1);  // a death still passes; nothing more is remembered
                return true;
            }
            it = s.keys.emplace(id, Bucket{perNpc[kind].burst, now}).first;
        }
        Bucket &b = it->second;
        refill(b, perNpc[kind], now);
        if (!force && (b.tokens < 1 || s.all.tokens < 1)) return false;
        b.tokens = std::max(0.0, b.tokens - 1);
        s.all.tokens = std::max(0.0, s.all.tokens - 1);
        return true;
    }
    /// Whether this log line of `kind` for `session` is written (the first logFirst, then one in logEvery); counts it.
    bool logDue(const std::string &session, Kind kind) {
        const std::uint64_t n = ++sessions_[session].logged[std::size_t(kind)];
        return n <= logFirst || n % logEvery == 1;
    }
    std::uint64_t logged(const std::string &session, Kind kind) const {
        const auto it = sessions_.find(session);
        return it == sessions_.end() ? 0 : it->second.logged[std::size_t(kind)];
    }
    void forget(const std::string &session) { sessions_.erase(session); }
    std::size_t sessions() const { return sessions_.size(); }
    std::size_t keys(const std::string &session) const {
        const auto it = sessions_.find(session);
        return it == sessions_.end() ? 0 : it->second.keys.size();
    }

  private:
    struct Bucket {
        double tokens{-1};  ///< -1: new (full on its first refill)
        std::uint64_t at{};
    };
    struct Session {
        Bucket all;
        std::map<std::pair<int, std::uint64_t>, Bucket> keys;
        std::array<std::uint64_t, kinds> logged{};
    };
    static void refill(Bucket &b, Rate r, std::uint64_t now) {
        if (b.tokens < 0) {
            b.tokens = r.burst;
            b.at = now;
            return;
        }
        if (now > b.at) b.tokens = std::min(r.burst, b.tokens + double(now - b.at) * r.perSecond / 1000.0);
        b.at = std::max(b.at, now);
    }
    /// Drops the NPCs whose buckets have refilled (nothing to remember about them).
    static void prune(Session &s, std::uint64_t now) {
        for (auto it = s.keys.begin(); it != s.keys.end();) {
            refill(it->second, perNpc[std::size_t(it->first.first)], now);
            it = it->second.tokens >= perNpc[std::size_t(it->first.first)].burst ? s.keys.erase(it) : std::next(it);
        }
    }
    std::map<std::string, Session> sessions_;
};

}  // namespace sixm::combat
