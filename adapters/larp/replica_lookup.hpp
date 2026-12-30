#pragma once
// SixM Online: which game ped is the replica of another player's network entity. Emotes (social_host.inl) and body shape
// (body_host.inl) both act on that ped, through the one lookup in replica_peds.inl; this header holds its rules, tested
// headless (tests/social_tests.cpp "lookup", tests/body_shape.cpp). C++17, no game calls.
//
// The way there: network entity -> the remote ped manager's lease (RemoteReservations, by l.id.entity; never by session:
// a replica carries the viewer's own session, audit 0.2.40 B1) -> its ViceHook ticket -> the ped.
//   1. Exact: ViceHook's remotePedHandle(ticket) (SixM fork, VH_REMOTE_PED_HANDLE_VERSION) gives the ticket's own ped.
//      When that export answers "no ped", nothing is guessed.
//   2. Older ViceHook (no such export): the ped is picked from the game's own lists (the player's nearby peds, then the
//      closest ped at the replica's pose), and only when exactly one ped passes replicaCandidate: it belongs to this
//      script (ViceHook owns every replica), has the replica's known model, stands within replicaReach of the replica's
//      own pose (remotePedReadPose reads that same ped), is not the player and is no other replica's (audit 0.2.40 S14).
//      Two peds passing is not an answer either.
#include <cstdint>
#include <vector>

namespace sixm::larp {

inline constexpr float replicaReach = 0.35f;   ///< metres between the replica's pose and the ped (the same ped: ~0)
inline constexpr float replicaSearch = 0.8f;   ///< GET_CLOSEST_PED's radius at the pose; replicaReach decides

/// What is known of the ped's owner: ViceHook's script (every replica), another (an NPC), or unreadable.
enum class ReplicaOwner { unknown, thisScript, other };

/// A ped seen near a replica is that replica's (old ViceHook only; with remotePedHandle the ticket's ped is exact).
constexpr bool replicaCandidate(float distanceSq, std::uint64_t pedModel, std::uint64_t replicaModel, bool player, bool claimed,
                                ReplicaOwner owner = ReplicaOwner::unknown) noexcept {
    return !player && !claimed && owner != ReplicaOwner::other && replicaModel != 0 && pedModel == replicaModel &&
           distanceSq <= replicaReach * replicaReach;
}

/// How a replica's ped was found.
enum class ReplicaSource { none, handle, scan };

/// The lookup for one ticket. `handle(ticket, ped)` asks ViceHook for the ticket's ped: 1 found, 0 no ped (exact: nothing
/// is guessed), -1 this ViceHook has no such export. Without the export `scan(visit)` offers candidate peds (visit(ped),
/// repeats allowed) and `pass(ped)` applies replicaCandidate to one; exactly one distinct ped passing is the answer.
template <class Ped, class Handle, class Scan, class Pass>
Ped resolveReplica(std::uint64_t ticket, Handle &&handle, Scan &&scan, Pass &&pass, ReplicaSource &source) {
    source = ReplicaSource::none;
    if (!ticket) return Ped{};
    Ped exact{};
    const int h = handle(ticket, exact);
    if (h > 0) {
        if (!exact.valid()) return Ped{};
        source = ReplicaSource::handle;
        return exact;
    }
    if (h == 0) return Ped{};
    std::vector<Ped> passing;
    scan([&](const Ped &p) {
        if (!p.valid()) return;
        for (const auto &q : passing)
            if (q == p) return;
        if (pass(p)) passing.push_back(p);
    });
    if (passing.size() != 1) return Ped{};
    source = ReplicaSource::scan;
    return passing.front();
}

}  // namespace sixm::larp
