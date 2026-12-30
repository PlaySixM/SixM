#pragma once
// Weapon sync (0.2.43), the local channels between the game module and the
// networking client. Same-machine shared memory like the other larp channels (observation_channel.hpp); a client and a
// game module of different releases do not open the other's channel (another name or `layout`), so they show no weapons
// instead of a misread record.
//
//   WeaponObservation (game module -> client): what the local player holds and does, written by the game module's
//     weapon capture (weapon_host.inl) at its 50 ms tick and on every shot or reload. Shots and reloads are 32-bit
//     counters of this game module; the client turns them into the protocol's wrapping 8-bit counters (WeaponReports).
//   RemoteWeaponsV1 (client -> game module): each remote player's weapon state as the server checked it, keyed by the
//     replica's server entity and visibility generation, with the aim already in the game's frame (LiveAdapter).
//
// WeaponReports is the client's side of WeaponObservation: pure logic, tested headless (tests/weapon_tests.cpp).
#include "../../shared/weapon_state.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <type_traits>

namespace sixm::larp {

struct WeaponObservation {
    static constexpr auto channelName = L"WeaponObservation";
    static constexpr std::uint32_t currentVersion = 1;
    std::uint32_t version{}, pid{}, interval{}, reserved0{};
    std::uint64_t epoch{}, stamp{};    ///< the observation epoch and the time of the last write (GetTickCount64)
    std::uint32_t weapon{};            ///< the weapon in hand, or the last one drawn while holstered; 0 none (unarmed)
    std::uint32_t flags{};             ///< WeaponState flags (aimsAtPlayer is set by the client from aimEntity)
    std::uint32_t shots{}, reloads{};  ///< counters since the game module started
    float aimYawDeg{};                 ///< the aim direction from the chest, clockwise degrees in the game's frame (as the pose heading)
    float aimPitchDeg{};               ///< up positive
    float aimDist{};                   ///< game units to the aim point; 0 unknown
    std::uint32_t reserved1{};
    std::uint64_t aimEntity{}, aimGeneration{};  ///< the replica aimed at, by the server's entity and generation; 0 none
};
static_assert(std::is_trivially_copyable_v<WeaponObservation> && sizeof(WeaponObservation) == 80,
              "the channel's layout must not change within a release");

struct RemoteWeaponSlot {
    std::uint64_t entity{}, generation{};  ///< the remote player's server entity and visibility generation
    std::uint32_t epoch{};                 ///< bumped on a new baseline (a new replica, a teleport): counters start afresh
    std::uint32_t weapon{};
    std::uint8_t flags{}, shots{}, reloads{}, aimsAtViewer{};  ///< aimsAtViewer: it aims at the local player
    float aimYaw{};                        ///< game radians, the replica heading's convention (NativePose::radians)
    float aimPitch{};                      ///< radians, up positive
    float aimDist{};                       ///< game units to the aim point (never 0: the default distance is filled in)
};
static_assert(std::is_trivially_copyable_v<RemoteWeaponSlot> && sizeof(RemoteWeaponSlot) == 40);

struct RemoteWeaponsV1 {
    static constexpr auto channelName = L"RemoteWeaponsV1";
    std::uint32_t layout{sizeof(RemoteWeaponsV1)}, count{};
    std::uint64_t epoch{};       ///< the local observation's epoch and interval it belongs to
    std::uint32_t interval{}, reserved{};
    std::uint64_t stamp{};       ///< GetTickCount64 of the write
    std::array<RemoteWeaponSlot, 32> slots{};
    bool validFor(std::uint64_t e, std::uint32_t i, std::uint64_t now) const {
        return layout == sizeof(RemoteWeaponsV1) && count <= slots.size() && e && epoch == e && i && interval == i && stamp &&
               stamp <= now && now - stamp <= 2000;
    }
    // Show armed players before cosmetic streaming completes, including a first
    // shot with no previous counter baseline. Holstered history is not a threat.
    bool combatVisible(std::uint64_t entity, std::uint64_t generation) const {
        const auto *slot = find(entity);
        return entity && generation && slot && slot->generation == generation &&
               (slot->flags & (WeaponState::drawn | WeaponState::aiming | WeaponState::melee));
    }
    const RemoteWeaponSlot *find(std::uint64_t entity) const {
        for (std::uint32_t k = 0; k < count && k < slots.size(); ++k)
            if (slots[k].entity == entity) return &slots[k];
        return nullptr;
    }
};
static_assert(std::is_trivially_copyable_v<RemoteWeaponsV1> && sizeof(RemoteWeaponsV1) == 32 + 32 * sizeof(RemoteWeaponSlot));

/// Client side of WeaponObservation: the state each movement intent carries, and "weapon-aim" commands.
class WeaponReports {
  public:
    /// The game frame -> the server frame: aim yaw (clockwise degrees) and distance (game units) in, yaw and metres out.
    using ToServer = std::function<bool(float yawDeg, float dist, float &serverYawDeg, float &metres)>;
    /// Reads one record. `epoch`/`interval`: the observation the client tracks; `pid`: the game process.
    void take(const WeaponObservation &r, std::uint32_t pid, std::uint64_t epoch, std::uint32_t interval, std::uint64_t now) {
        if (r.version != WeaponObservation::currentVersion || r.pid != pid || !epoch || r.epoch != epoch || !interval ||
            r.interval != interval || !r.stamp || r.stamp > now || now - r.stamp > 1000)
            return;
        if (!have_ || r.epoch != epoch_ || r.interval != interval_ || r.shots < baseShots_ || r.reloads < baseReloads_) {
            // A new observation (or a game module that started its counts again): the wire counters go on from where
            // they were, so viewers see no burst of old shots.
            const std::uint8_t shots = wireShots(), reloads = wireReloads();
            epoch_ = r.epoch;
            interval_ = r.interval;
            baseShots_ = r.shots;
            baseReloads_ = r.reloads;
            wireBaseShots_ = shots;
            wireBaseReloads_ = reloads;
        }
        have_ = true;
        rec_ = r;
        at_ = now;
    }
    /// The state for this intent, or nothing (WEAPONS.md 3b rates: every intent while drawn or aiming, at once on a change,
    /// once a second while a weapon is carried; one holstered state when the record goes stale).
    std::optional<WeaponState> next(std::uint64_t now, const ToServer &toServer) {
        const bool fresh = have_ && now >= at_ && now - at_ <= 1000;
        WeaponState s{};
        if (fresh) {
            s.weapon = rec_.weapon;
            s.flags = std::uint8_t(rec_.flags & (WeaponState::knownFlags & ~WeaponState::aimsAtPlayer));
            if (!s.weapon) s.flags = std::uint8_t(s.flags & ~WeaponState::drawn);
            s.shots = wireShots();
            s.reloads = wireReloads();
            if (s.has(WeaponState::aiming)) {
                float yaw = 0, metres = 0;
                if (toServer && std::isfinite(rec_.aimYawDeg) && toServer(rec_.aimYawDeg, rec_.aimDist, yaw, metres)) {
                    s.aimYaw = weapon::yawToWire(yaw);
                    s.aimPitch = weapon::pitchToWire(rec_.aimPitchDeg);
                    s.aimDistDm = rec_.aimDist > 0 ? weapon::distToWire(metres) : 0;
                }
                if (rec_.aimEntity) {
                    s.flags = std::uint8_t(s.flags | WeaponState::aimsAtPlayer);
                    s.aimDistDm = 0;
                }
            }
        } else {
            if (!sentSomething_) return std::nullopt;
            s = last_;  // gone stale (a pause, a loading screen): shown holstered once, counters kept
            s.flags = 0;
            s.aimYaw = 0;
            s.aimPitch = 0;
            s.aimDistDm = 0;
            if (last_ == s) return std::nullopt;
        }
        const bool active = s.flags & (WeaponState::drawn | WeaponState::aiming);
        const bool changed = !sentSomething_ || !(s == last_);
        const bool carried = s.weapon != 0;
        if (!active && !changed && !(carried && now - sentAt_ >= 1000)) return std::nullopt;
        if (!s.valid()) return std::nullopt;
        last_ = s;
        sentAt_ = now;
        sentSomething_ = true;
        return s;
    }
    /// "weapon-aim <entity> <generation>" when the replica aimed at changes, "weapon-aim 0 0" when the aim ends (at most
    /// every 250 ms); "" otherwise.
    std::string aimCommand(std::uint64_t now) {
        const bool fresh = have_ && now >= at_ && now - at_ <= 1000;
        const bool aiming = fresh && (rec_.flags & WeaponState::aiming);
        const std::uint64_t e = aiming ? rec_.aimEntity : 0, g = aiming && e ? rec_.aimGeneration : 0;
        if (e == aimSent_ && g == aimGenSent_) return {};
        if (aimAt_ && now >= aimAt_ && now - aimAt_ < 250) return {};
        aimSent_ = e;
        aimGenSent_ = g;
        aimAt_ = now ? now : 1;
        return "weapon-aim " + std::to_string(e) + " " + std::to_string(g);
    }
    /// Leaving the world: the next session starts afresh (its first state is a baseline on the server).
    void reset() { *this = WeaponReports{}; }

  private:
    std::uint8_t wireShots() const { return std::uint8_t(wireBaseShots_ + (have_ ? rec_.shots - baseShots_ : 0u)); }
    std::uint8_t wireReloads() const { return std::uint8_t(wireBaseReloads_ + (have_ ? rec_.reloads - baseReloads_ : 0u)); }
    bool have_{}, sentSomething_{};
    WeaponObservation rec_{};
    std::uint64_t at_{}, epoch_{}, sentAt_{}, aimSent_{}, aimGenSent_{}, aimAt_{};
    std::uint32_t interval_{}, baseShots_{}, baseReloads_{};
    std::uint8_t wireBaseShots_{}, wireBaseReloads_{};
    WeaponState last_{};
};

}  // namespace sixm::larp
