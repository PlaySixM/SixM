// SixM Online: the one lookup from another player's network entity to the ped of their replica, shared by emotes
// (social_host.inl) and body shape (body_host.inl). Included by vicehook_callback.cpp on the ViceHook script fiber, after
// RemoteReservations. The rules are replica_lookup.hpp's (tested headless).
//
// entity -> RemoteReservations::replicaOf (the lease of that entity: ticket, the replica's own pose and model) ->
//   1. ViceHook's remotePedHandle(ticket) when this ViceHook exports it: the ticket's own ped, exact;
//   2. otherwise the game's lists: the player's nearby peds (GET_PED_NEARBY_PEDS, its managed-array layout as Kerosene
//      reads it, MIT) and the closest ped at the replica's pose (GET_CLOSEST_PED). A ped is taken only when exactly one
//      passes replicaCandidate: owned by this script (ViceHook's, which owns every replica: DOES_ENTITY_BELONG_TO_THIS_
//      SCRIPT), of the replica's model, within 0.35 m of its pose, not the player, no other replica's or SixM's own.
// In the 0.2.40 two-player test GET_CLOSEST_PED alone never returned the replica of entity 9 (ticket 1 live and visible),
// so emotes gave up; the nearby list and the owner check are the fallback, the export is the fix.
// Each result is logged once per ticket: "SixM replica: entity=9 ticket=1 ped by handle|lists" or "... no ped".
class ReplicaPeds {
    static constexpr uint64_t kEntityModel = 0x6DEF2C9A2589560Cull;       // GET_ENTITY_MODEL (64-bit key)
    static constexpr uint64_t kBelongsToThisScript = 0x341ECCCD9DD4E67Full;  // DOES_ENTITY_BELONG_TO_THIS_SCRIPT
    static constexpr uint64_t kNearbyPeds = 0x8173B594DC070A03ull;        // GET_PED_NEARBY_PEDS(Ped, Any, int)
    static constexpr uint64_t kClosestPed = 0x58807E9B3CC54789ull;        // GET_CLOSEST_PED
    static constexpr uint64_t kEntityCoords = 0x6C660BB25792A0F9ull;      // GET_ENTITY_COORDS(Entity, BOOL)
    static constexpr uint64_t kEntityExists = 0xD1F0E9882BD42914ull;      // DOES_ENTITY_EXIST

    struct Slot {
        uint64_t ticket{};
        Ped ped{};
        ULONGLONG nextScan{};
        int said{-1};  // the last result logged: -1 none yet, 0 no ped, 1 handle, 2 lists
    };
    std::map<uint64_t, Slot> slots_;  // network entity -> its replica's ped
    std::vector<Ped> nearby_;
    ULONGLONG nearbyAt_{};
    bool nearbyFailed_{}, closestFailed_{};

    static bool exists(const Ped &p) {
        if (!p.valid()) return false;
        const BOOL ok = vh::invoke<BOOL>(kEntityExists, p);
        return returned() && ok;
    }
    static Ped player() {
        const auto p = PLAYER::PLAYER_PED_ID();
        return returned() ? p : Ped{};
    }
    static float distanceSq(const Ped &p, const Vector3 &at) {
        const Vector3 q = vh::invoke<Vector3>(kEntityCoords, p, FALSE);
        if (!returned()) return 1e9f;
        const float dx = q.x - at.x, dy = q.y - at.y, dz = q.z - at.z;
        return dx * dx + dy * dy + dz * dz;
    }
    static uint64_t modelOf(const Ped &p) {
        const auto key = vh::invoke<uint64_t>(kEntityModel, p);
        return returned() ? key : 0;
    }
    static ReplicaOwner ownerOf(const Ped &p) {
        const BOOL ours = vh::invoke<BOOL>(kBelongsToThisScript, p);
        if (!returned()) return ReplicaOwner::unknown;
        return (uint32_t(ours) & 0xFF) ? ReplicaOwner::thisScript : ReplicaOwner::other;  // the low byte, as ViceHook reads it
    }
    static bool readable(uint64_t p, size_t n) {
        if (p < 0x10000 || p + n < p) return false;
        MEMORY_BASIC_INFORMATION mi{};
        for (uint64_t q = p & ~0xFFFull; q < p + n; q += 0x1000)
            if (!VirtualQuery(reinterpret_cast<void *>(q), &mi, sizeof(mi)) || mi.State != MEM_COMMIT ||
                (mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) || !(mi.Protect & 0xEE))
                return false;
        return true;
    }
    void refreshNearby(const Ped &self, ULONGLONG now) {
        if (now < nearbyAt_) return;
        nearbyAt_ = now + 250;
        nearby_.clear();
        if (nearbyFailed_ || !self.valid()) return;
        if (!nearbyPeds(self, nearby_)) {
            nearbyFailed_ = true;
            logLine("SixM replica: GET_PED_NEARBY_PEDS unavailable; only the closest ped is looked at");
        }
    }
    void say(uint64_t entity, const Slot &s, int result, const char *extra = "") {
        if (s.said == result) return;
        char line[200];
        static const char *const how[] = {"no ped", "ped by handle", "ped by lists"};
        std::snprintf(line, sizeof line, "SixM replica: entity=%llu ticket=%llu %s%s", (unsigned long long)entity,
                      (unsigned long long)s.ticket, how[result], extra);
        logLine(line);
    }

  public:
    /// The peds the game lists near `self` (appended to `out`). False when the native is unavailable. The native writes
    /// a pointer to the game's own managed array into the first cell ({type, ?, count, ?, element type, then 16-byte
    /// entity references from qword 5}; Kerosene, seen in game). Also used by NPC loot (combat_host.inl).
    static bool nearbyPeds(const Ped &self, std::vector<Ped> &out) {
        alignas(16) uint64_t buf[8] = {};
        vh::invoke<void>(kNearbyPeds, self, reinterpret_cast<Any>(buf), -1);
        if (!returned()) return false;
        const uint64_t arr = buf[0];
        if (!readable(arr, 0x30)) return true;
        const auto *q = reinterpret_cast<const uint64_t *>(arr);
        const uint64_t count = q[2];
        if (!count || count > 512 || !readable(arr + 0x28, size_t(count) * 16)) return true;
        for (uint64_t i = 0; i < count; ++i) {
            Ped e{};
            e.a = q[5 + i * 2];
            e.b = q[6 + i * 2];
            if (e.valid()) out.push_back(e);
        }
        return true;
    }
    /// Whether `p` surely belongs to this script (ViceHook's: every replica, and SixM's own peds); unknown: false.
    static bool ownedHere(const Ped &p) { return ownerOf(p) == ReplicaOwner::thisScript; }
    /// The ped of the replica of network entity `entity`, or none. `others`: peds that are never a replica (the creator's
    /// preview person, the body probe person).
    Ped resolve(const RemoteReservations &remotes, uint64_t entity, std::initializer_list<Ped> others = {}) {
        uint64_t ticket = 0, model = 0;
        Vector3 at{};
        if (!entity || !remotes.replicaOf(entity, ticket, at, model) || !ticket) {
            slots_.erase(entity);
            return {};
        }
        Slot &s = slots_[entity];
        if (s.ticket != ticket) s = Slot{ticket};
        const Ped self = player();
        // 1. Exact.
        Ped exact{};
        const int h = remotes.replicaHandle(ticket, exact);
        if (h >= 0) {
            s.ped = h > 0 && exact.valid() && !(exact == self) ? exact : Ped{};
            say(entity, s, s.ped.valid() ? 1 : 0, s.ped.valid() ? "" : " (ViceHook: the ticket has no ped now)");
            s.said = s.ped.valid() ? 1 : 0;
            return s.ped;
        }
        // 2. The game's lists. A ped found before that still stands on the pose is kept.
        if (s.ped.valid() && exists(s.ped) && !(s.ped == self) && distanceSq(s.ped, at) <= replicaReach * replicaReach) return s.ped;
        s.ped = {};
        const ULONGLONG now = GetTickCount64();
        if (now < s.nextScan) return {};
        s.nextScan = now + 500;
        auto claimed = [&](const Ped &p) {
            for (const auto &o : others)
                if (o.valid() && o == p) return true;
            for (const auto &[e, other] : slots_)
                if (e != entity && other.ped.valid() && other.ped == p) return true;
            return false;
        };
        auto pass = [&](const Ped &p) {
            return exists(p) && replicaCandidate(distanceSq(p, at), modelOf(p), model, p == self, claimed(p), ownerOf(p));
        };
        auto scan = [&](auto visit) {
            refreshNearby(self, now);
            for (const auto &p : nearby_) visit(p);
            if (closestFailed_) return;
            Entity found{};
            const BOOL hit = vh::invoke<BOOL>(kClosestPed, at, replicaSearch, TRUE, TRUE, reinterpret_cast<Any>(&found), FALSE, FALSE,
                                              FALSE, FALSE);
            if (!returned()) {
                closestFailed_ = true;
                logLine("SixM replica: GET_CLOSEST_PED unavailable");
                return;
            }
            if (hit && found.valid()) visit(Ped(found));
        };
        ReplicaSource source{};
        s.ped = resolveReplica<Ped>(ticket, [](uint64_t, Ped &) { return -1; }, scan, pass, source);
        char extra[96];
        std::snprintf(extra, sizeof extra, " (model %016llX, %zu nearby peds looked at)", (unsigned long long)model, nearby_.size());
        say(entity, s, s.ped.valid() ? 2 : 0, extra);
        s.said = s.ped.valid() ? 2 : 0;
        return s.ped;
    }
};
static ReplicaPeds replicaPeds;
