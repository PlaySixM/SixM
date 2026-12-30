#pragma once
// F8 menu > Online > Leave and Quit Game: the game closes only once SixM has put back what it changed (leave_plan.hpp),
// so the story's next save is the player's own. Before, players closed the game with Alt+F4 while they were still in a
// server. The menu posts the request, the client leaves the server, and the game module closes the window here.
// Pure logic, no game headers (tests/leave_tests.cpp).
#include <cstdint>
#include <type_traits>

namespace sixm::larp::quit {

/// Menu -> game module (both in the game's process). The menu owns the mapping.
struct QuitRecord {
    static constexpr auto channelName = L"MenuQuit";
    std::uint32_t version{2}, pid{};
    std::uint64_t serial{};  ///< a new one for each press
    std::uint64_t stamp{};   ///< GetTickCount64() of the press
    std::uint32_t cancel{};  ///< the row again while it waits: the game stays open
};
static_assert(std::is_trivially_copyable_v<QuitRecord>);

enum class Phase : std::uint32_t { none, closing, closed, gaveUp, cancelled };
/// What the closing waits for that the player can see or do something about.
enum class Hold : std::uint32_t { none, vehicle, down, cutscene, loading };

/// Game module -> menu: how far it is. The module owns the mapping.
struct QuitState {
    static constexpr auto channelName = L"MenuQuitState";
    std::uint32_t version{1}, pid{};
    std::uint64_t serial{};  ///< the press it answers
    Phase phase{};
    Hold hold{};
};
static_assert(std::is_trivially_copyable_v<QuitState>);

inline constexpr std::uint64_t freshMs = 5000;    ///< an older request was meant for something else
inline constexpr std::uint64_t settleMs = 1500;   ///< after the last step: the game shows its own state before it closes
inline constexpr std::uint64_t giveUpMs = 60000;  ///< a step that cannot run (a cutscene): the game stays open

class Plan {
  public:
    enum class Say { nothing, waiting, close, gaveUp, rejoined, cancelled };

    /// Once a tick. `live`: a SixM session is presented. `restoring`: the leave routine still has steps to do.
    Say tick(const QuitRecord &r, std::uint32_t pid, bool live, bool restoring, std::uint64_t now) {
        if (r.version == 2 && r.pid == pid && r.serial && r.serial != seen_) {
            seen_ = r.serial;
            if (r.cancel) {
                since_ = 0;
                phase_ = Phase::cancelled;
                return Say::cancelled;
            }
            if (r.stamp && r.stamp <= now && now - r.stamp <= freshMs) {
                since_ = now ? now : 1;
                quiet_ = 0;
                left_ = !live;
                wasLive_ = live;
                phase_ = Phase::closing;
                return Say::waiting;
            }
        }
        if (!since_) return Say::nothing;
        if (live && left_ && !wasLive_) {  // they joined again
            since_ = 0;
            phase_ = Phase::cancelled;
            return Say::rejoined;
        }
        wasLive_ = live;
        if (!live) left_ = true;
        if (live || restoring) {
            quiet_ = 0;
            if (now - since_ < giveUpMs) return Say::nothing;
            since_ = 0;
            phase_ = Phase::gaveUp;
            return Say::gaveUp;
        }
        if (!quiet_) quiet_ = now ? now : 1;
        if (now - quiet_ < settleMs) return Say::nothing;
        since_ = 0;
        phase_ = Phase::closed;
        return Say::close;
    }
    [[nodiscard]] bool active() const { return since_ != 0; }
    /// For the menu. `hold`: what the leave routine waits for now.
    [[nodiscard]] QuitState state(std::uint32_t pid, Hold hold) const {
        QuitState s;
        s.pid = pid, s.serial = seen_, s.phase = phase_, s.hold = hold;
        return s;
    }

  private:
    std::uint64_t seen_{}, since_{}, quiet_{};
    Phase phase_{};
    bool left_{}, wasLive_{};
};

}  // namespace sixm::larp::quit
