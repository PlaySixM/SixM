#pragma once
// SixM Arcade (shared/arena_wire.hpp), the local channels between the networking client and the game module, shared memory
// that the client owns (observation_channel.hpp):
//
//   ArenaInV1 (client -> game module): the server's frames about the arena in order, each until the module took it; the
//   arena clock; a stamp. The module builds, places and draws from them.
//   ArenaOutV1 (game module -> client): how far it read, and what it asks the server (wire::Ask). Each goes out once.
//
// Nothing may be lost here: a lost Change is a plate that never falls. So a frame leaves the client's queue only into a
// free slot, and a slot is free once the module said it read it. The way out does not depend on any of it: a channel that
// went away, a stamp that stands still or another epoch means the arena is over (ArenaReceiver::live()).
// Pure data and rules, no clock (tests/arena_game_tests.cpp).
#include "../../shared/arena_wire.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace sixm::larp {

struct ArenaSlot {
    std::uint32_t serial{};  ///< 0: empty
    std::uint32_t size{};
    std::array<char, arena::wire::maxFrame> bytes{};
};
struct ArenaInV1 {
    static constexpr auto channelName = L"ArenaInV1";
    std::uint32_t layout{sizeof(ArenaInV1)}, last{};
    std::uint64_t epoch{};       ///< one connection
    std::uint64_t stamp{};       ///< GetTickCount64 of the last write
    std::int64_t clock{};        ///< arena clock = presentationMicros() / 1000 + clock
    std::uint32_t clockKnown{};
    std::uint32_t inside{};      ///< the server has this player in an arena (it gets no older frame after that)
    std::uint64_t self{};        ///< this player's own entity: whom a Push means
    std::array<ArenaSlot, 8> slots{};
};
struct ArenaOutV1 {
    static constexpr auto channelName = L"ArenaOutV1";
    std::uint32_t layout{sizeof(ArenaOutV1)}, read{};  ///< the last frame taken, of `epoch`
    std::uint64_t epoch{};
    std::uint32_t last{};        ///< the last ask
    std::uint32_t reserved{};
    struct Entry {
        std::uint32_t serial{}, reserved{};
        arena::wire::Ask ask{};
    };
    std::array<Entry, 32> asks{};
};
static_assert(std::is_trivially_copyable_v<ArenaInV1> && std::is_trivially_copyable_v<ArenaOutV1>);

/// A client that stood still this long (a stall, not its end: then the channel is gone at once) lost the arena.
inline constexpr std::uint64_t arenaStaleMs = 10000;

/// The client's side.
class ArenaSender {
  public:
    static constexpr std::size_t maxQueue = 4096;
    explicit ArenaSender(std::uint64_t epoch = 1) { in_.epoch = epoch ? epoch : 1; }

    /// A checked frame of the server. One that begins or ends an arena makes everything still waiting before it pointless.
    /// False: the module has not read for so long that nothing more fits; the caller starts again with a new epoch.
    bool add(std::string frame, bool startsOrEnds) {
        if (startsOrEnds) queue_.clear();
        if (queue_.size() >= maxQueue) return false;
        queue_.push_back(std::move(frame));
        return true;
    }
    void clock(bool known, std::int64_t offset) { in_.clockKnown = known, in_.clock = offset; }
    void inside(bool on) { in_.inside = on; }
    /// The record to write now; `out`: what the module wrote last (nullptr: not read this time). True when it changed.
    bool fill(const ArenaOutV1 *out) {
        if (out && out->layout == sizeof(ArenaOutV1) && out->epoch == in_.epoch && in_.last - out->read < in_.slots.size() + 1) acked_ = out->read;
        bool changed = false;
        while (!queue_.empty() && in_.last - acked_ < in_.slots.size()) {
            const auto &f = queue_.front();
            auto &s = in_.slots[(in_.last + 1) % in_.slots.size()];
            s.serial = ++in_.last, s.size = std::uint32_t(f.size());
            std::memcpy(s.bytes.data(), f.data(), f.size());
            queue_.pop_front();
            changed = true;
        }
        return changed;
    }
    /// What the module asked since the last call.
    std::vector<arena::wire::Ask> asks(const ArenaOutV1 &out) {
        std::vector<arena::wire::Ask> list;
        if (out.layout != sizeof(ArenaOutV1) || out.epoch != in_.epoch) return list;
        std::uint32_t from = asked_ + 1;
        if (out.last - asked_ > out.asks.size()) from = out.last - std::uint32_t(out.asks.size()) + 1;
        for (std::uint32_t s = from; s != out.last + 1; ++s)
            if (const auto &e = out.asks[s % out.asks.size()]; e.serial == s) list.push_back(e.ask);
        asked_ = out.last;
        return list;
    }
    ArenaInV1 &record() { return in_; }
    std::size_t waiting() const { return queue_.size(); }

  private:
    ArenaInV1 in_{};
    std::deque<std::string> queue_;
    std::uint32_t acked_{}, asked_{};
};

/// The game module's side.
class ArenaReceiver {
  public:
    /// `in`: the record as read now, nullptr: no channel. `now`: GetTickCount64. The frames it had not seen, in order.
    std::vector<std::string> take(const ArenaInV1 *in, std::uint64_t now) {
        std::vector<std::string> list;
        if (!in || in->layout != sizeof(ArenaInV1) || !in->epoch || (now > in->stamp && now - in->stamp > arenaStaleMs)) {
            live_ = false;
            return list;
        }
        if (in->epoch != out_.epoch) out_ = {}, out_.epoch = in->epoch, fresh_ = true;
        live_ = true;
        while (out_.read != in->last) {
            const auto &s = in->slots[(out_.read + 1) % in->slots.size()];
            if (s.serial != out_.read + 1 || s.size > s.bytes.size()) break;
            list.emplace_back(s.bytes.data(), s.size);
            ++out_.read;
        }
        return list;
    }
    void ask(const arena::wire::Ask &a) {
        ++out_.last;
        out_.asks[out_.last % out_.asks.size()] = {out_.last, 0, a};
    }
    bool live() const { return live_; }
    std::uint64_t epoch() const { return out_.epoch; }
    /// Once after another connection began.
    bool restarted() { return std::exchange(fresh_, false); }
    ArenaOutV1 &record() { return out_; }

  private:
    ArenaOutV1 out_{};
    bool live_{}, fresh_{};
};

/// The arena clock in the game: the client's measure of it, followed gently, so a better measure never makes a piece jump.
/// It only leaps when it was wrong by more than leapMs.
class ArenaClock {
  public:
    static constexpr double leapMs = 400, perSecond = 60;  ///< catches up 60 ms in a second at most
    void told(bool known, std::int64_t offset) {
        if (!known) return;
        goal_ = double(offset);
        if (!known_ || std::abs(goal_ - offset_) > leapMs) offset_ = goal_;
        known_ = true;
    }
    /// Once a frame; localMs: presentationMicros() / 1000.0.
    void frame(double localMs) {
        const double most = last_ > 0 ? std::clamp(localMs - last_, 0., 100.) / 1000. * perSecond : 0;
        last_ = localMs;
        offset_ += std::clamp(goal_ - offset_, -most, most);
    }
    bool known() const { return known_; }
    std::int64_t now(double localMs) const { return std::int64_t(std::floor(localMs + offset_)); }
    void reset() { *this = {}; }

  private:
    double goal_{}, offset_{}, last_{};
    bool known_{};
};

}  // namespace sixm::larp
