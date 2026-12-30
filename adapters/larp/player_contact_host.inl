// Contact between players, the game side (0.2.43 fix; the rules and why: player_contact.hpp). Included by
// vicehook_callback.cpp after combat_host.inl; runs every outer tick (50 ms in the world).
//   * Every replica: no takedowns, grapples, finishers or knockouts on it, and no ragdoll from the local player's impact,
//     bumps or melee, while the server does not allow them ("player.combat" players_takedowns / players_push).
//   * The local player: no ragdoll from bumps while connected with pushes off.
//   * A paired move on a replica that starts anyway is broken at once (the local player's and the replica's tasks).
//   * "player.struck": the victim's flinch and pain sound for an accepted punch.
// Every native that fails is logged once and not used again this session. IN-GAME CHECK: the config flags' sides,
// _GET_PED_GRAPPLER (guide name), _TOGGLE_PLAYER_PED_FLINCH (guide name: flinch away from a world point).
class PlayerContactHost {
    static constexpr uint64_t kSetConfigFlag = 0x40BE3B9CE6EC01B3ull;      // SET_PED_CONFIG_FLAG(E, int, BOOL) (proven)
    static constexpr uint64_t kSetBlocking = 0x988D727BD996A138ull;        // SET_RAGDOLL_BLOCKING_FLAGS(E, int) (Kerosene)
    static constexpr uint64_t kClearBlocking = 0x302FF5B42792EFE0ull;      // CLEAR_RAGDOLL_BLOCKING_FLAGS(E, Hash) (Kerosene)
    static constexpr uint64_t kPlayerImpact = 0x16F545DA2066C11Aull;       // SET_PED_CAN_RAGDOLL_FROM_PLAYER_IMPACT (Kerosene)
    static constexpr uint64_t kStealthKilled = 0x2163A20D79C4DC10ull;      // IS_PED_BEING_STEALTH_KILLED
    static constexpr uint64_t kGrappled = 0x4A74FBEAC42030DAull;           // GET_PED_IS_BEING_GRAPPLED
    static constexpr uint64_t kGrappler = 0x9DD62CE82F48514Aull;           // _GET_PED_GRAPPLER (guide name: IN-GAME CHECK)
    static constexpr uint64_t kClearNow = 0x834CDF67555CB075ull;           // CLEAR_PED_TASKS_IMMEDIATELY(E, BOOL, BOOL) (Kerosene)
    static constexpr uint64_t kFlinch = 0xD4EBCC4AF61C873Aull;             // _TOGGLE_PLAYER_PED_FLINCH(E, Vector3, float) (IN-GAME CHECK)
    static constexpr uint64_t kPain = 0xFC75A31343651E99ull;               // PLAY_PAIN(E, int, float, BOOL, BOOL) (Kerosene)

    contact::ReplicaBook book;
    contact::LocalGuard local;
    contact::PairedGuard paired;
    contact::StruckReactions struck;
    std::set<uint64_t> failed_;
    Ped localPed{};
    contact::Rules shownRules{true, true};
    bool rulesShown{};
    uint64_t replicaWrites{}, localWrites{}, reactions{}, loggedSeen{}, loggedReactions{};
    ULONGLONG nextLog{};

    static bool yes(BOOL v) { return (uint32_t(v) & 0xFF) != 0; }
    static uint64_t keyOf(const Ped &p) { return p.valid() ? (p.a * 0x9E3779B97F4A7C15ull) ^ p.b ^ 1ull : 0; }
    bool callOk(uint64_t hash, const char *name) {
        if (returned()) return true;
        if (failed_.insert(hash).second) {
            char line[128];
            std::snprintf(line, sizeof line, "SixM contact: %s did not return; not used again this session", name);
            logLine(line);
        }
        return false;
    }
    bool usable(uint64_t hash) const { return !failed_.contains(hash); }
    static bool exists(const Ped &p) { return p.valid() && ENTITY::DOES_ENTITY_EXIST(p) && returned(); }

    void writeReplica(const Ped &rp, const contact::ReplicaStep &step) {
        if (const auto on = step.takedownFlags(); on && usable(kSetConfigFlag))
            for (const int flag : contact::kNoTakedownFlags) {
                vh::invoke<void>(kSetConfigFlag, rp, flag, *on ? TRUE : FALSE);
                if (!callOk(kSetConfigFlag, "SET_PED_CONFIG_FLAG")) break;
            }
        if (const auto on = step.pushBlocking()) {
            if (*on) {
                if (usable(kSetBlocking)) {
                    vh::invoke<void>(kSetBlocking, rp, int(contact::kReplicaBlocking));
                    (void)callOk(kSetBlocking, "SET_RAGDOLL_BLOCKING_FLAGS");
                }
            } else if (usable(kClearBlocking)) {
                vh::invoke<void>(kClearBlocking, rp, Hash(contact::kReplicaBlocking));
                (void)callOk(kClearBlocking, "CLEAR_RAGDOLL_BLOCKING_FLAGS");
            }
            if (usable(kPlayerImpact)) {
                vh::invoke<void>(kPlayerImpact, rp, *on ? FALSE : TRUE);
                (void)callOk(kPlayerImpact, "SET_PED_CAN_RAGDOLL_FROM_PLAYER_IMPACT");
            }
            if (*on && usable(kSetConfigFlag)) {
                vh::invoke<void>(kSetConfigFlag, rp, contact::kMinorContactFlag, FALSE);
                (void)callOk(kSetConfigFlag, "SET_PED_CONFIG_FLAG");
            }
        }
        ++replicaWrites;
    }

    /// The paired-move guard for one replica near the local player.
    void guard(const Ped &me, const Ped &rp, float distance, ULONGLONG now) {
        contact::PairReading r;
        r.distanceM = distance;
        r.meInVehicle = yes(PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE)) && returned();  // review fix 16
        if (r.meInVehicle) return;
        if (usable(kStealthKilled)) {
            const BOOL v = vh::invoke<BOOL>(kStealthKilled, rp);
            r.stealthKilled = callOk(kStealthKilled, "IS_PED_BEING_STEALTH_KILLED") && yes(v);
        }
        if (usable(kGrappled)) {
            const BOOL v = vh::invoke<BOOL>(kGrappled, rp);
            r.grappled = callOk(kGrappled, "GET_PED_IS_BEING_GRAPPLED") && yes(v);
        }
        if ((r.stealthKilled || r.grappled) && usable(kGrappler)) {
            const Entity by = vh::invoke<Entity>(kGrappler, rp);
            if (callOk(kGrappler, "_GET_PED_GRAPPLER") && by.valid()) {
                r.grapplerKnown = true;
                r.grapplerIsMe = by == me;
            }
        }
        if (!paired.reading(contact::pairedWithMe(r), now)) return;
        // Broken before it hurts anyone: the local player's move ends at once, and the replica's half of it with it.
        vh::invoke<void>(kClearNow, me, FALSE, FALSE);
        const bool cleared = callOk(kClearNow, "CLEAR_PED_TASKS_IMMEDIATELY");
        if (cleared) vh::invoke<void>(kClearNow, rp, FALSE, FALSE);
        char line[200];
        std::snprintf(line, sizeof line, "SixM contact: a %s on another player was broken (%.1f m%s)%s",
                      r.stealthKilled ? "stealth takedown" : "grapple", double(distance),
                      r.grapplerKnown ? (r.grapplerIsMe ? ", by this player" : ", grappler another ped") : "",
                      cleared ? "" : " -- the clear did not return");
        logLine(line);
    }

    /// The victim's flinch towards the attacker's replica (or a metre ahead when it is not shown here) and a pain sound.
    template <class Remotes> void react(const Ped &me, const Remotes &remotes, uint64_t attacker) {
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        if (!returned()) return;
        Vector3 from{at.x, at.y + 1.f, at.z};
        bool found = false;
        if (attacker)
            remotes.forEachRemote([&](const RemoteIdentity &id, Vector3 p) {
                if (!found && id.entity == attacker) { from = Vector3{p.x, p.y, p.z}; found = true; }
            });
        if (!found) {
            const float h = ENTITY::GET_ENTITY_HEADING(me);  // radians on this build
            if (returned() && std::isfinite(h)) from = Vector3{at.x - std::sin(h), at.y + std::cos(h), at.z};
        }
        bool any = false;
        if (usable(kFlinch)) {
            vh::invoke<void>(kFlinch, me, from, 1.0f);
            any = callOk(kFlinch, "_TOGGLE_PLAYER_PED_FLINCH") || any;
        }
        if (usable(kPain)) {
            vh::invoke<void>(kPain, me, 1, 0.f, FALSE, FALSE);
            any = callOk(kPain, "PLAY_PAIN") || any;
        }
        if (any) ++reactions;
    }

  public:
    PlayerContactHost() = default;
    PlayerContactHost(const PlayerContactHost &) = delete;
    PlayerContactHost &operator=(const PlayerContactHost &) = delete;

    template <class Remotes> void update(const CharacterCapture &capture, const Remotes &remotes, const PresentationRecord *r) {
        const ULONGLONG now = GetTickCount64();
        const bool live = capture.available && r;
        // Offline, or a server that never sent "player.combat" (combat off, an older server): nothing between players is
        // allowed, so the replicas still get the rules; leaving the session lets the local player go (the replicas leave).
        const contact::Rules rules = live ? contact::rulesOf(r->combatFlags, PresentationRecord::playersTakedowns, PresentationRecord::playersPush)
                                          : contact::Rules{true, true};
        if (live && (!rulesShown || !(rules == shownRules))) {
            rulesShown = true;
            shownRules = rules;
            char line[200];
            std::snprintf(line, sizeof line, "SixM contact: between players takedowns %s, pushes %s",
                          rules.takedowns ? "allowed" : "off (only punches and kicks)",
                          rules.push ? "allowed" : "off (players hold their ground)");
            logLine(line);
        }
        if (!live) {
            rulesShown = false;
            book.clear();
            struck.reset();
        }
        const Ped me = PLAYER::PLAYER_PED_ID();
        const bool meOk = returned() && me.valid();

        // The local player: bumps do not knock it over (set again on a new ped; cleared on the ped it was set on).
        uint64_t clearKey = 0;
        const auto step = local.next(meOk ? keyOf(me) : 0, live && !rules.push, now, &clearKey);
        if (step == contact::LocalGuard::Step::set && usable(kSetBlocking)) {
            vh::invoke<void>(kSetBlocking, me, int(contact::kLocalBlocking));
            if (callOk(kSetBlocking, "SET_RAGDOLL_BLOCKING_FLAGS")) { localPed = me; ++localWrites; }
        } else if (step == contact::LocalGuard::Step::clear) {
            if (clearKey == keyOf(localPed) && exists(localPed) && usable(kClearBlocking)) {
                vh::invoke<void>(kClearBlocking, localPed, Hash(contact::kLocalBlocking));
                (void)callOk(kClearBlocking, "CLEAR_RAGDOLL_BLOCKING_FLAGS");
            }
            localPed = Ped{};
        }
        if (!live || !meOk) return;

        // Every replica: the rules (again every 2 s, at once for a new ped); the guard for those within reach.
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        const bool atOk = returned();
        struct Near { RemoteIdentity id; float d; };
        std::vector<Near> seen;
        remotes.forEachRemote([&](const RemoteIdentity &id, Vector3 p) {
            seen.push_back({id, atOk ? std::hypot(p.x - at.x, p.y - at.y, p.z - at.z) : 1e9f});
        });
        for (const auto &n : seen) {
            const Ped rp = replicaPeds.resolve(remotes, n.id.entity, {me});
            if (!rp.valid() || rp == me) continue;
            const uint64_t key = keyOf(rp);
            if (const auto s = book.due(n.id.entity, key, rules, now)) {
                writeReplica(rp, *s);
                book.applied(n.id.entity, key, rules, now);
            }
            if (!rules.takedowns && n.d <= contact::kPairReachM + 1.f) guard(me, rp, n.d, now);
        }
        book.sweep(now);

        // The victim's side of an accepted punch.
        if (struck.pending(r->struckSerial)) {
            const BOOL dead = ENTITY::IS_ENTITY_DEAD(me);
            const bool alive = !(returned() && yes(dead));
            if (struck.take(r->struckSerial, r->struckStamp, r->struckKind, alive, now)) react(me, remotes, r->struckEntity);
        }

        // Every 10 s after a paired move or a flinch, else once a minute while the rules are written.
        const bool news = paired.seen() != loggedSeen || reactions != loggedReactions;
        if (now >= nextLog && (news || replicaWrites || localWrites)) {
            nextLog = now + (news ? 10000 : 60000);
            loggedSeen = paired.seen();
            loggedReactions = reactions;
            char line[240];
            std::snprintf(line, sizeof line,
                          "SixM contact: replicas=%zu replica_writes=%llu local_writes=%llu paired_seen=%llu paired_broken=%llu "
                          "flinches=%llu failed_natives=%zu",
                          book.size(), (unsigned long long)replicaWrites, (unsigned long long)localWrites,
                          (unsigned long long)paired.seen(), (unsigned long long)paired.breaks(), (unsigned long long)reactions,
                          failed_.size());
            logLine(line);
        }
    }
};
