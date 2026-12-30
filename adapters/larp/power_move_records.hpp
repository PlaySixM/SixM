#pragma once
// Super strength (shared/power_moves.hpp), the local channels between the game module and the networking client, shared
// memory as power_records.hpp.
//
//   PowerMoveAsksV1 (game module -> client): the last moves the local player asked for; each goes to the server once.
//   PowerMovesV1 (client -> game module): the last moves the server told: begun, landed, refused. In the game's own frame.
//
// Both are rings with a running serial: a reader that missed a write catches up, one that starts late (a new session, a
// module that just loaded) takes nothing old. Pure data and rules (tests/power_move_tests.cpp).
#include "../../shared/power_moves.hpp"
#include <array>
#include <cstdint>
#include <type_traits>

namespace sixm::larp {

struct PowerMoveAsk {
    std::uint32_t serial{};
    std::uint8_t move{}, flags{};
    std::uint16_t reserved{};
    float x{}, y{}, z{}, heading{}, pitch{};  ///< the game's frame; heading in its radians, pitch in radians up
    std::uint32_t reserved2{};
    std::uint64_t entity{};
};
struct PowerMoveAsksV1 {
    static constexpr auto channelName = L"PowerMoveAsksV1";
    std::uint32_t layout{sizeof(PowerMoveAsksV1)}, last{};
    std::uint64_t epoch{};
    std::array<PowerMoveAsk, 8> asks{};
    void add(PowerMoveAsk a) {
        a.serial = ++last ? last : ++last;
        asks[a.serial % asks.size()] = a;
    }
};
static_assert(std::is_trivially_copyable_v<PowerMoveAsksV1> && sizeof(PowerMoveAsk) == 40);

struct PowerMoveHit {
    std::uint64_t entity{};
    std::uint8_t kind{};       ///< power::BodyKind
    std::uint8_t mine{};       ///< this game runs that body: it pushes it
    std::uint16_t ms{};
    std::uint32_t damage{};
    float vx{}, vy{}, vz{};    ///< metres a second
    std::uint32_t reserved{};
};
struct PowerMoveEvent {
    enum Type : std::uint8_t { none, begun, landed, refused };
    std::uint32_t serial{};
    std::uint8_t type{}, move{}, flags{}, count{};
    std::uint64_t id{}, actor{}, target{};
    std::uint64_t received{};  ///< GetTickCount64 when the client had it
    float x{}, y{}, z{}, heading{}, radius{};
    std::uint32_t inMs{};
    std::uint32_t ask{};       ///< the local player's own request (0: another player's)
    std::uint8_t mine{};       ///< the local player's own move
    std::uint8_t reserved[3]{};
    std::array<PowerMoveHit, power::maxHits> hits{};
};
struct PowerMovesV1 {
    static constexpr auto channelName = L"PowerMovesV1";
    std::uint32_t layout{sizeof(PowerMovesV1)}, last{};
    std::uint64_t epoch{}, stamp{};
    std::array<PowerMoveEvent, 16> events{};
    void add(PowerMoveEvent e) {
        e.serial = ++last ? last : ++last;
        events[e.serial % events.size()] = e;
    }
};
static_assert(std::is_trivially_copyable_v<PowerMovesV1> && sizeof(PowerMoveHit) == 32);

/// Reads a ring in order: each entry once, nothing from before the first look at it (of an epoch).
template <class Ring, class Entry> class RingReader {
  public:
    template <std::size_t N, class F> void read(const Ring &r, const std::array<Entry, N> &entries, F &&f) {
        if (!r.epoch) return;
        if (r.epoch != epoch_) {
            epoch_ = r.epoch;
            seen_ = r.last;
            return;
        }
        if (r.last == seen_) return;
        std::uint32_t from = seen_ + 1;
        if (r.last - seen_ > N) from = r.last - std::uint32_t(N) + 1;  // some were lost: the newest N remain
        for (std::uint32_t s = from; s != r.last + 1; ++s)
            if (const auto &e = entries[s % N]; e.serial == s && s) f(e);
        seen_ = r.last;
    }
    void reset() { *this = RingReader{}; }

  private:
    std::uint64_t epoch_{};
    std::uint32_t seen_{};
};
using PowerAskReader = RingReader<PowerMoveAsksV1, PowerMoveAsk>;
using PowerMoveReader = RingReader<PowerMovesV1, PowerMoveEvent>;

}  // namespace sixm::larp
