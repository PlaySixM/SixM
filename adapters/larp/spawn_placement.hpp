#pragma once
#include "remote_placement.hpp"
#include "../../shared/spawn_pose.hpp"
#include "place_readback.hpp"
#include <algorithm>
#include <cstddef>
#include <optional>

namespace sixm::larp {
struct SpawnPlacement {
    static constexpr auto channelName=L"SpawnPlacement";
    Id session{}, selection{}, epoch{}, timestamp{};
    uint32_t interval{}, character{};
    NativePose target{};
    /// SixM Online: the server allows placement at any distance (a home or a respawn point). The game side
    /// then loads the area first, holds the character still until collision is there, and confirms.
    uint32_t farPlacement{};
    // The client owns this event for this attempt. Old mailbox bytes cannot keep a move armed.
    std::wstring permitName(DWORD pid) const {
        return L"Local\\SixM.Larp.SpawnPermit." + std::to_wstring(pid) + L"." + std::to_wstring(session) +
            L"." + std::to_wstring(selection) + L"." + std::to_wstring(timestamp);
    }
    bool armed(DWORD pid) const {
        const HANDLE permit=OpenEventW(SYNCHRONIZE,FALSE,permitName(pid).c_str());
        if (!permit) return false;
        const bool live=WaitForSingleObject(permit,0)==WAIT_OBJECT_0;
        CloseHandle(permit);
        return live;
    }
    bool replyExpired(Id now) const {
        return now < timestamp || now - timestamp > replyWindow();
    }
    Id replyWindow() const { return farPlacement ? 35000u : 5000u; }
    /// A far placement the game still reports as in progress (loading the area, or waiting for a cutscene
    /// after a save loads) may take this long in all; each "still working" answer restarts replyWindow().
    static constexpr Id farLimitMs = 180000u;
    bool farExpired(Id now) const { return now < timestamp || now - timestamp > farLimitMs; }
    bool current(const ObservationRecord &r, Id now) const {
        return session && selection && epoch && epoch==r.epoch && interval && interval==r.interval &&
            character && character==r.character && timestamp && timestamp<=now && now-timestamp<=1500 &&
            r.captureMs<=now && now-r.captureMs<=600 && target.valid();
    }
    bool withinLoadedArea(const ObservationRecord &r) const {
        return std::hypot(r.x-target.x,r.y-target.y,r.z-target.z)<=2.0 && std::abs(r.z-target.z)<=0.25;
    }
};
/// The game module answered that the player was put at the place: what to tell the server from the player's own next
/// reading, or nothing (look again, and in the end ask again). Standing there: the reading. After a far placement the
/// player may have run on or turned before that reading was taken: the place itself, which is where the server lets them
/// in; from there the server follows as it follows any walk.
///
/// A module of 0.2.46 or older answers when the setter returned, whether it took or not (`seenThere` false). Then a player
/// who is nearer to where they stood (`stood`, the last reading before that answer) than to the place was not put there.
/// `sinceMs`: from the last "still working" to the reading; `answeredMs`: from the answer to it. Later readings than
/// ranOnMs after the answer say nothing about the setter: exact ones only.
inline constexpr Id ranOnMs = 1000;
inline std::optional<Pose> placedPose(Pose observed, Pose expected, bool farPlacement, bool seenThere, Pose stood, Id sinceMs, Id answeredMs) {
    if (farPlacement ? matchesFarSpawn(observed, expected) : matchesSpawn(observed, expected)) return observed;
    if (!farPlacement || answeredMs > ranOnMs) return std::nullopt;
    const auto from = [&](Pose p) { return FromPlace{p.x - expected.x, p.y - expected.y, p.z - expected.z}; };
    const auto at = from(observed);
    const double seconds = double(std::min(sinceMs, ranOnMs)) / 1000;
    const bool ranOn = at.flat() <= 10 + 10 * seconds && std::abs(at.z) <= 5 + 5 * seconds && (seenThere || leftFor(at, from(stood)));
    return ranOn ? std::optional<Pose>(expected) : std::nullopt;
}
// 0.2.47: the module answers when the player was read at the place (place_readback.hpp), so this is the net under it.
// A completed native call can leave the player at the save. Only accelerate
// a retry after distinct, fresh readbacks far from target. Never shorten the
// streaming window or the last attempt. This state is local, outside the wire.
struct FarSpawnWatch {
    Id since{}, first{}, lastCapture{};
    bool stalled(const SpawnPlacement &request, const ObservationRecord &r, Id now, unsigned failures) {
        if (!request.farPlacement || failures >= 2 || r.captureMs > now || now - r.captureMs > 600 ||
            !(std::hypot(r.x - request.target.x, r.y - request.target.y) > 50.0)) {
            since = first = lastCapture = 0;
            return false;
        }
        if (!since || now < since || r.sequence < first || r.captureMs < lastCapture ||
            r.captureMs - lastCapture > 1000) {
            since = now;
            first = r.sequence;
        }
        lastCapture = r.captureMs;
        return r.sequence > first && now - since >= 4000;
    }
};
// Display-only channel. Its contents can never submit a placement operation.
struct SpawnGuide : SpawnPlacement {
    static constexpr auto channelName=L"SpawnGuide";
};
/// True once for each session: what belongs to joining, not to every later placement.
struct OncePerSession {
    Id seen{};
    bool first(Id session) {
        if (!session || session == seen) return false;
        seen = session;
        return true;
    }
};
struct SpawnReceipt {
    static constexpr auto channelName=L"SpawnAttemptReceipt";
    Id session{}, selection{}, epoch{}, sequence{};
    uint32_t interval{}, character{};
    bool submitted{};
    bool pending{};  ///< a far placement is still loading: not an answer yet
    /// seenMark: the module read the player at the place (0.2.47). In bytes the record always had and nobody read, so
    /// releases mix; not a plain flag, because an older module leaves there whatever its memory held.
    uint32_t seenThere{};
    static constexpr uint32_t seenMark = 0x5EE27EAD;
    Id requestStamp{};
    bool matches(const SpawnPlacement& request) const {
        return request.timestamp && requestStamp == request.timestamp && session == request.session &&
            selection == request.selection && epoch == request.epoch && interval == request.interval &&
            character == request.character;
    }
    bool canFinish(const SpawnPlacement& request, const ObservationRecord& observation, Id now) const {
        return matches(request) && !(request.farPlacement ? request.farExpired(now) : request.replyExpired(now)) &&
            epoch == observation.epoch && interval == observation.interval && character == observation.character &&
            observation.captureMs <= now && now - observation.captureMs <= 600;
    }
};
static_assert(sizeof(SpawnReceipt) == 56 && offsetof(SpawnReceipt, seenThere) == 44 && offsetof(SpawnReceipt, requestStamp) == 48);
}
