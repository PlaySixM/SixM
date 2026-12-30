#pragma once
#include <cstdint>

namespace sixm::larp {
// ViceHook's VhPedState (sdk/inc/main.h) as a number, so the decision below is testable without the SDK.
enum class ResidentPedState : uint32_t { absent, reserved, submitted, owned, retiring };

// A remote avatar may be known hundreds of metres before the floor is streamed.
// Delay only its initial creation. Never move an existing player or ground a jump.
// Nearby players must remain visible on hosts with unreliable terrain answers.
struct RemoteArrival {
    RemoteArrival() = default;  // Never accept a reservation ticket via aggregate initialization.
    uint64_t nearSince{}, refusedSince{};
    uint32_t reservedInterval{};
    bool obsolete(uint32_t interval) const {
        return reservedInterval && interval && interval != reservedInterval;
    }
    bool rejected(uint64_t now) {
        if (!refusedSince) refusedSince = now;
        return now >= refusedSince && now - refusedSince >= 1000;
    }
    bool wait(bool waiting, float distance, uint64_t now) {
        if (!waiting) { nearSince = 0; return false; }
        if (distance > 100.f) { nearSince = 0; return true; }
        if (!nearSince) nearSince = now;
        return now >= nearSince && now - nearSince < 600;
    }
};

// A submitted remote character that the resident backend neither creates nor owns any more is lost:
// its creation ran past the backend's creation timeout (the late character is destroyed when it
// appears), the creation failed, a liveness check found the character gone, or the slot was released.
// Its pose and model reads then fail for good, so the callback must release the lease and reserve the
// player again. A state the callback cannot read (no export) is not a loss.
constexpr bool residentPedLost(uint32_t state) {
    return state != uint32_t(ResidentPedState::submitted) && state != uint32_t(ResidentPedState::owned);
}

// 0.2.41.1: a created replica the game shows hidden
// (visible 0 or alpha below 255) was repaired once per lease, at creation, often while still off screen; it stayed
// hidden until a new lease (spectating) repaired it. The repair is now due again every everyMs while it stays hidden,
// slowing to slowEveryMs after fastTries attempts.
struct RemoteRepair {
    static constexpr uint64_t everyMs = 1000, slowEveryMs = 5000;
    static constexpr unsigned fastTries = 10;
    uint64_t next{};
    unsigned count{};
    bool due(bool hidden, uint64_t now) {
        if (!hidden || now < next) return false;
        ++count;
        next = now + (count < fastTries ? everyMs : slowEveryMs);
        return true;
    }
};

// A drive command the game refused froze that replica for the rest of its lease (one transient failure, the replica
// then stood where it was while the player moved on). It is retried after a back-off that doubles from firstMs to
// maxMs; an accepted command resets it.
struct DriveBackoff {
    static constexpr uint64_t firstMs = 250, maxMs = 4000;
    uint64_t retryAt{}, wait{};
    bool ready(uint64_t now) const { return now >= retryAt; }
    uint64_t failed(uint64_t now) {
        wait = wait ? (wait * 2 < maxMs ? wait * 2 : maxMs) : firstMs;
        retryAt = now + wait;
        return wait;
    }
    void succeeded() { retryAt = wait = 0; }
};

// 0.2.43 fix (two-client test, 2026-12-18: another player was seen in the game's default clothes for 26 s, until
// the shared outfit dresser reached them behind dozens of NPCs). A replica now stays invisible (alpha 0, the visibility
// repair held off) until it wears its outfit, at most holdMs after this game first had it; with no outfit known by
// then, or the dressing failed or taking longer, it shows as it is. A new body (a body swap, a re-creation) is held
// again. Never held again once shown for this body: a later redress never hides a player who is already on screen.
struct DressHold {
    static constexpr uint64_t holdMs = 3000;
    uint64_t since{};  ///< when this body was first seen (0: not yet)
    bool shown{};      ///< released for this body
    /// One pass: `dressed` the replica wears its outfit now. True while it is to stay hidden.
    /// `limitMs`: the longest hold (shared NPCs wait for one dressing at a time, after every player: longer).
    bool hidden(bool dressed, uint64_t now, uint64_t limitMs = holdMs) {
        if (shown) return false;
        if (!since) since = now ? now : 1;
        if (dressed || now - since >= limitMs) shown = true;
        return !shown;
    }
    void reset() { *this = {}; }
    /// 0.2.43 review fix 13: a hold is kept this long after its replica was last seen. The replica's ped can go unresolved
    /// for a pass or two (ReplicaPeds' 500 ms rescan pause, ViceHook reporting no ped for a moment); dropping the hold
    /// then hid the same, already dressed replica again for up to holdMs.
    static constexpr uint64_t forgetMs = 10000;
    static bool forget(uint64_t lastSeen, uint64_t now) { return now >= lastSeen && now - lastSeen > forgetMs; }
};
}  // namespace sixm::larp
