#pragma once
// Powers (shared/power_state.hpp), the local channels between the game module and the networking client, shared memory as
// player_state_channel.hpp. A client and a game module of different releases do not open each other's (name or layout).
//
//   PowerObservation (game module -> client): what the local player does with a power (powers_host.inl, 50 ms).
//   RemotePowersV1 (client -> game module): what the server granted the local player, and each remote player's state as the
//     server checked it, keyed by the replica's server entity and visibility generation. Old after 2 s: a client that went
//     away leaves nobody flying.
//
// Pure data and rules (tests/power_tests.cpp).
#include "../../shared/power_beam.hpp"
#include "../../shared/power_state.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <type_traits>

namespace sixm::larp {

struct PowerObservation {
    static constexpr auto channelName = L"PowerObservation";
    static constexpr std::uint32_t currentVersion = 2;  // 2: heat vision's aim
    std::uint32_t version{}, pid{}, interval{}, reserved0{};
    std::uint64_t epoch{}, stamp{};  ///< the observation epoch and the time of the write (GetTickCount64)
    std::uint64_t since{};           ///< when this activation began (GetTickCount64)
    std::uint8_t active{}, reserved1{};
    std::uint16_t serial{};
    std::uint32_t reserved2{};
    float aimHeading{}, aimPitch{}, aimReach{};  ///< heat vision, in the game's frame: radians, radians up, units
    std::uint32_t reserved3{};
};
static_assert(std::is_trivially_copyable_v<PowerObservation> && sizeof(PowerObservation) == 64);

struct RemotePowerSlot {
    std::uint64_t entity{}, generation{};
    std::uint64_t received{};    ///< GetTickCount64 when it was presented
    std::uint32_t elapsedMs{};   ///< the state's age then
    std::uint32_t epoch{};       ///< bumped on a new replica: shown as it is, no take-off effect
    std::uint8_t active{}, look{};
    std::uint16_t serial{};
    std::uint32_t aims{};        ///< how many aims have come: 0 none yet
    float aimHeading{}, aimPitch{}, aimReach{};  ///< heat vision, as in PowerObservation
    std::uint32_t reserved{};
};
static_assert(std::is_trivially_copyable_v<RemotePowerSlot> && sizeof(RemotePowerSlot) == 56);

struct RemotePowersV1 {
    static constexpr auto channelName = L"RemotePowersV1";
    std::uint32_t layout{sizeof(RemotePowersV1)}, count{};
    std::uint64_t epoch{};
    std::uint32_t interval{};
    std::uint32_t rev{};              ///< the grant's revision; 0: this server gave no powers
    std::uint64_t stamp{};
    std::uint32_t powers{}, look{};   ///< power::flight, power::jump; the trail
    float flightSpeed{}, jumpHeight{};  ///< game units a second, game units
    std::array<RemotePowerSlot, 32> slots{};
    bool validFor(std::uint64_t e, std::uint32_t i, std::uint64_t now) const {
        return layout == sizeof(RemotePowersV1) && count <= slots.size() && e && epoch == e && i && interval == i && stamp &&
               stamp <= now && now - stamp <= 2000;
    }
    const RemotePowerSlot *find(std::uint64_t entity) const {
        for (std::uint32_t k = 0; k < count && k < slots.size(); ++k)
            if (slots[k].entity == entity) return &slots[k];
        return nullptr;
    }
};
static_assert(std::is_trivially_copyable_v<RemotePowersV1> && sizeof(RemotePowersV1) == 48 + 32 * sizeof(RemotePowerSlot));

/// Client side of PowerObservation: the state each movement intent carries (power::Reports' cadence).
class PowerReports {
  public:
    void take(const PowerObservation &r, std::uint32_t pid, std::uint64_t epoch, std::uint32_t interval, std::uint64_t now) {
        if (r.version != PowerObservation::currentVersion || r.pid != pid || !epoch || r.epoch != epoch || !interval ||
            r.interval != interval || !r.stamp || r.stamp > now || now - r.stamp > 1000 || r.since > r.stamp)
            return;
        rec_ = r;
        have_ = true;
    }
    /// A game that stops reporting while flying (a loading screen, a pause) sends the plain state once: no body is left
    /// hanging in the air on other screens.
    std::optional<PowerState> next(std::uint64_t now) {
        if (!have_) return std::nullopt;
        PowerState s{};
        s.serial = rec_.serial;
        if (now >= rec_.stamp && now - rec_.stamp <= 1000) {
            s.active = rec_.active & PowerState::knownActive;
            s.elapsedMs = std::uint32_t(std::min<std::uint64_t>(now - std::min(now, rec_.since), 0xFFFFFFFFull));
        }
        return reports_.next(s, now);
    }
    /// Heat vision's aim, while the game says it is on. Nothing from a game that stopped reporting.
    const PowerObservation *aiming(std::uint64_t now) const {
        return have_ && (rec_.active & PowerState::beam) && now >= rec_.stamp && now - rec_.stamp <= 300 ? &rec_ : nullptr;
    }
    void reset() { *this = PowerReports{}; }

  private:
    PowerObservation rec_{};
    bool have_{};
    power::Reports reports_;
};

}  // namespace sixm::larp
