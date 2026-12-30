#pragma once
// "The world around the player has settled": the one check before any native that walks the game's lists of objects
// (GET_CLOSEST_OBJECT_OF_TYPE and its kind). After a teleport, a respawn or a dark screen the game streams the new place
// in for seconds; the freeze of 2026-12-24 came 37 ms after the teleport curtain cleared in an interior, 2.7 s after a
// 5.8 km teleport and 3.7 s after a respawn (native_lock.hpp has what happened then).
//   - settled: settleMs after the last of: no body, another body (respawn, character change), dead, a placement under
//     way, the teleport curtain held, a move of more than jumpM between two looks (any teleport, also the menu's).
//   - one host a frame: the first that asks has the frame; a second host waits for the next one.
//   - a native of this kind that faulted once is never called again in this game run, by any host.
// Pure: tests/native_lock_tests.cpp.
#include <cmath>
#include <cstdint>

namespace sixm::larp::settled {
struct Moment {
    bool body{};       ///< the player's ped is there
    std::uint64_t ped{};  ///< its identity (0 without one)
    float x{}, y{}, z{};
    bool dead{};
    bool placing{};    ///< a spawn or far placement is running
    bool curtain{};    ///< the teleport curtain is not idle
};
enum class Why : std::uint8_t { settled, noBody, newBody, dead, placing, curtain, jump, start };
inline const char *text(Why w) {
    switch (w) {
        case Why::settled: return "settled";
        case Why::noBody: return "no body";
        case Why::newBody: return "a new body";
        case Why::dead: return "dead";
        case Why::placing: return "being placed";
        case Why::curtain: return "the teleport curtain";
        case Why::jump: return "a teleport";
        case Why::start: return "the start";
    }
    return "?";
}

class World {
  public:
    static constexpr std::uint64_t settleMs = 5000;
    static constexpr float jumpM = 60.f;  ///< further than this between two looks is no driving (a look is a frame, 1 s at most)

    /// Once a pass of the module, before the hosts.
    void frame(const Moment &m, std::uint64_t now) {
        ++frame_;
        owner_ = 0;
        Why why = Why::settled;
        if (!m.body) why = Why::noBody;
        else if (m.dead) why = Why::dead;
        else if (m.placing) why = Why::placing;
        else if (m.curtain) why = Why::curtain;
        else if (!had_ || m.ped != ped_) why = had_ || everHad_ ? Why::newBody : Why::start;
        else if (!std::isfinite(m.x) || !std::isfinite(m.y) || !std::isfinite(m.z) ||
                 std::hypot(m.x - x_, m.y - y_, m.z - z_) > jumpM) why = Why::jump;
        if (m.body) had_ = everHad_ = true, ped_ = m.ped, x_ = m.x, y_ = m.y, z_ = m.z;
        else had_ = false;
        if (why != Why::settled || !since_) since_ = now ? now : 1, why_ = why == Why::settled ? Why::start : why;
    }
    [[nodiscard]] bool settled(std::uint64_t now) const { return since_ && had_ && now >= since_ && now - since_ >= settleMs; }
    /// Why it last was not (for the log).
    [[nodiscard]] Why why() const { return why_; }
    /// Whether host `host` (any non-zero number of its own) may call a list-walking native now.
    [[nodiscard]] bool take(unsigned host, std::uint64_t now) {
        if (failed_ || !host || !settled(now)) return false;
        if (owner_ && owner_ != host) return false;
        owner_ = host;
        return true;
    }
    /// A list-walking native faulted: none is called again in this game run.
    void failed() { failed_ = true; }
    [[nodiscard]] bool off() const { return failed_; }

  private:
    std::uint64_t since_{}, ped_{}, frame_{};
    float x_{}, y_{}, z_{};
    unsigned owner_{};
    bool had_{}, everHad_{}, failed_{};
    Why why_{Why::start};
};
/// The hosts' numbers for take().
enum Host : unsigned { robbery = 1, pool = 2, interact = 3 };
}  // namespace sixm::larp::settled
