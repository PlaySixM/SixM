// 0.2.44 player states, the game side (shared/player_state.hpp has the design). Included by vicehook_callback.cpp on the
// ViceHook script fiber, after RemoteReservations, ReplicaPeds and WeaponHost.
//
//   * Capture (every outer tick, 50 ms): what the local player's body does, read from the game, in this order (the first
//     that holds wins): dead (IS_ENTITY_DEAD or health 0), downed (Kerosene's thresholds: health <= 20 of more than 60,
//     or <= 100 while ragdolling), ragdoll, getting up, parachuting / sky diving, under water / swimming, on a ladder,
//     climbing, vaulting, falling (in the air 0.6 s without a jump or a vehicle), a scenario (its hash identified by
//     IS_PED_USING_SCENARIO_HASH against the scenarios SixM itself or the SixM Menu started on the player), crouched;
//     the phone flag; a carry link: a replica attached to the player (the game's own carry, or any attachment), or the
//     player attached to a replica. A posture must read twice in a row (100 ms) before it counts, except dead, downed and
//     ragdoll. Written to PlayerStateObservation; the client sends it (StateReports).
//   * Viewer (every outer tick): each remote player's state from RemoteStatesV1 runs its replica's state machine
//     (replica_states.hpp) and the action is made on the replica's ped; the state gate keeps the movement driver off a
//     held replica. A carry both sides agree on (pairAgreed) attaches the held replica to the holder's replica; a carry of
//     the local player (acceptHold: only while helpless, then while the holder holds) attaches the local player to the
//     holder's replica and reports heldBy. A replica the local player's game carries that does not agree within
//     disagreeMs is let go, so the local player never carries a ghost.
// Every native that fails is logged once and that effect is not used again this session. IN-GAME CHECK marks the reads
// and tasks not yet seen working in game.
class PlayerStateHost {
    static constexpr uint64_t kIsRagdoll = 0xA7E3A4AAB81B1688ull;          // IS_PED_RAGDOLL (reliable, V)
    static constexpr uint64_t kGettingUp = 0x0D0FF113D58B1E2Aull;          // IS_PED_GETTING_UP
    static constexpr uint64_t kEntityDead = 0x18AFB44582A4E077ull;         // IS_ENTITY_DEAD
    static constexpr uint64_t kHealth = 0x158C3F087DC97878ull;             // GET_ENTITY_HEALTH (verified)
    static constexpr uint64_t kMaxHealth = 0x92E8F3C3EA28A89Full;          // GET_ENTITY_MAX_HEALTH(E, BOOL)
    static constexpr uint64_t kSetHealth = 0x742054EA53D89812ull;          // SET_ENTITY_HEALTH(E, int, E, BOOL, BOOL)
    static constexpr uint64_t kSwimming = 0xED6A4B3D621CD89Cull;           // IS_PED_SWIMMING
    static constexpr uint64_t kUnderWater = 0xAC66D0CB3FDB7965ull;         // IS_PED_SWIMMING_UNDER_WATER
    static constexpr uint64_t kClimbing = 0xB74019DCAC1734B0ull;           // IS_PED_CLIMBING
    static constexpr uint64_t kVaulting = 0x0A8CF4A1EE838F2Eull;           // IS_PED_VAULTING
    static constexpr uint64_t kLadder = 0x4972AD4AA69BCBDBull;             // _IS_PED_CLIMBING_LADDER (guide name: IN-GAME CHECK)
    static constexpr uint64_t kInAir = 0xB68DFF497791C813ull;              // IS_ENTITY_IN_AIR (IS_PED_FALLING reads false)
    static constexpr uint64_t kJumping = 0xFF5F4068312543A6ull;            // IS_PED_JUMPING
    static constexpr uint64_t kParachuteState = 0x833686498630267Dull;     // GET_PED_PARACHUTE_STATE (IN-GAME CHECK)
    static constexpr uint64_t kFreeFall = 0xF0E3EDFF82317425ull;           // IS_PED_IN_PARACHUTE_FREE_FALL (IN-GAME CHECK)
    static constexpr uint64_t kUsingAnyScenario = 0x7F07AEBCA854B5CFull;   // IS_PED_USING_ANY_SCENARIO(E, BOOL) (checked)
    static constexpr uint64_t kUsingScenarioHash = 0xA837DD93CB2953EEull;  // IS_PED_USING_SCENARIO_HASH(E, Hash)
    static constexpr uint64_t kDucking = 0x4A3A181499F79EF6ull;            // IS_PED_DUCKING (suspect: IN-GAME CHECK)
    static constexpr uint64_t kCrouchMovement = 0x294D59B6750719B8ull;     // GET_PED_CROUCH_MOVEMENT(E, E) (inferred: IN-GAME CHECK)
    static constexpr uint64_t kAttached = 0x40A63F48119529C5ull;           // IS_ENTITY_ATTACHED
    static constexpr uint64_t kAttachedToEntity = 0x6B68FAC1EAB5C3ADull;   // IS_ENTITY_ATTACHED_TO_ENTITY
    static constexpr uint64_t kAttachedTo = 0x75A99B7EA928EC77ull;         // GET_ENTITY_ATTACHED_TO
    static constexpr uint64_t kFirstCarried = 0xB0D3D66927F932D5ull;       // _GET_FIRST_ENTITY_PED_IS_CARRYING (guide: IN-GAME CHECK)
    static constexpr uint64_t kCoords = 0x6C660BB25792A0F9ull;             // GET_ENTITY_COORDS(E, BOOL)
    static constexpr uint64_t kOffsetFromWorld = 0xD3651963B68394E5ull;    // GET_OFFSET_FROM_ENTITY_GIVEN_WORLD_COORDS
    static constexpr uint64_t kHeading = 0x91D0AAF83DCF226Aull;            // GET_ENTITY_HEADING (radians on this build)
    static constexpr uint64_t kRotation = 0x3CD34B701F635079ull;           // GET_ENTITY_ROTATION(E, int) (IN-GAME CHECK: units)
    static constexpr uint64_t kSetHeading = 0xBA3B9AE430D463F9ull;         // SET_ENTITY_HEADING
    static constexpr uint64_t kEntityExists = 0xD1F0E9882BD42914ull;       // DOES_ENTITY_EXIST
    static constexpr uint64_t kClearTasks = 0xE9500D321E10C3EDull;         // CLEAR_PED_TASKS(E, BOOL, BOOL)
    static constexpr uint64_t kScenarioInPlace = 0xEDD6EAB0ADB4ABC9ull;    // TASK_START_SCENARIO_IN_PLACE_HASH (works)
    static constexpr uint64_t kKnockedOut = 0xF5B6A5D706FBD80Full;         // TASK_KNOCKED_OUT(E, int, BOOL) (tested: ragdolls)
    static constexpr uint64_t kCanRagdoll = 0xA95AB1D54ED7C88Full;         // SET_PED_CAN_RAGDOLL
    static constexpr uint64_t kDuck = 0x679453DC5EB4A040ull;               // TASK_DUCK(E, int) (IN-GAME CHECK)
    static constexpr uint64_t kClimb = 0xBCAEED0E7626033Dull;              // TASK_CLIMB(E, BOOL) (IN-GAME CHECK)
    static constexpr uint64_t kSkyDive = 0x1AC94F5F9FE8C930ull;            // TASK_SKY_DIVE(E, BOOL) (IN-GAME CHECK)
    static constexpr uint64_t kParachute = 0x68117E542D0E3AC3ull;          // TASK_PARACHUTE(E, BOOL, BOOL) (IN-GAME CHECK)
    static constexpr uint64_t kAttach = 0x54F86920946442C7ull;             // ATTACH_ENTITY_TO_ENTITY (rotation in radians)
    static constexpr uint64_t kDetach = 0x4071352C9B321629ull;             // DETACH_ENTITY(E, BOOL, BOOL)
    static constexpr ULONGLONG kFallAfterMs = 600, kDisagreeMs = 2000, kHintMs = 4000, kScenarioCheckMs = 1500;
    static constexpr float kLinkSearchM = 4.f;

    static bool yes(BOOL v) { return (uint32_t(v) & 0xFF) != 0; }
    static bool exists(const Entity &e) {
        if (!e.valid()) return false;
        const BOOL ok = vh::invoke<BOOL>(kEntityExists, e);
        return returned() && yes(ok);
    }
    static Vector3 coordsOf(const Entity &e, bool &ok) {
        const Vector3 v = vh::invoke<Vector3>(kCoords, e, FALSE);
        ok = returned() && std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        return v;
    }
    std::set<uint64_t> failed_;  ///< natives that failed once (by hash): not used again this session
    /// One read; false (and logged once) when the native did not return.
    bool readBool(uint64_t hash, const char *name, const Entity &e, bool &out) {
        if (failed_.contains(hash)) return false;
        const BOOL v = vh::invoke<BOOL>(hash, e);
        if (!returned()) {
            failed_.insert(hash);
            char line[160];
            std::snprintf(line, sizeof line, "SixM state: %s unavailable; that state is not read", name);
            logLine(line);
            return false;
        }
        out = yes(v);
        return true;
    }
    bool callOk(uint64_t hash, const char *name) {
        if (returned()) return true;
        if (failed_.insert(hash).second) {
            char line[160];
            std::snprintf(line, sizeof line, "SixM state: %s refused; not used again this session", name);
            logLine(line);
        }
        return false;
    }

    // ---- capture ----
    RecordChannel<PlayerStateObservation> channel;
    bool channelTried{}, channelOpen{};
    PlayerStateObservation rec{};
    std::uint8_t candidate{}, candidateReads{};
    uint32_t candidateArg{};
    ULONGLONG inAirSince{};
    uint32_t scenarioArg{};
    bool scenarioKnown{};
    ULONGLONG nextLocalLog{}, nextCrouchLog{}, ladderSince{};
    int crouchLogged{-1};
    bool duckLogged{};
    PlayerStateObservation logged{};
    // The local player held by a remote holder (acceptHold): the holder's entity and ticket, while attached.
    uint64_t heldBy{}, heldByKind{};
    Ped heldByPed{};

    // The scenario hashes SixM itself (an emote: selfScenarioHint) or the SixM Menu's Animations page (ScenarioHint, this
    // module owns the channel) started on the local player lately: the candidates IS_PED_USING_SCENARIO_HASH is asked about.
    RecordChannel<ScenarioHint> hintChannel;
    bool hintTried{}, hintOpen{}, scenarioIntro{};
    uint32_t identifyScenario(const Ped &me, ULONGLONG now) {
        scenarioIntro = false;
        if (failed_.contains(kUsingScenarioHash)) return 0;
        struct Candidate { uint32_t hash; bool intro; };
        Candidate candidates[2]{};
        unsigned n = 0;
        if (selfScenarioHint.hash && now - selfScenarioHint.at <= kHintMs) candidates[n++] = {selfScenarioHint.hash, selfScenarioHint.intro};
        ScenarioHint h{};
        if (hintOpen && hintChannel.transfer(h, false) && h.version == ScenarioHint::currentVersion && h.pid == GetCurrentProcessId() &&
            h.hash && h.stamp <= now && now - h.stamp <= kHintMs && (!n || candidates[0].hash != h.hash))
            candidates[n++] = {h.hash, (h.flags & 1) != 0};
        for (unsigned i = 0; i < n; ++i) {
            const BOOL on = vh::invoke<BOOL>(kUsingScenarioHash, me, Hash(candidates[i].hash));
            if (!callOk(kUsingScenarioHash, "IS_PED_USING_SCENARIO_HASH")) return 0;
            if (yes(on)) { scenarioIntro = candidates[i].intro; return candidates[i].hash; }
        }
        return 0;
    }
    /// The replica (network entity) whose ped is `e`, by the shared lookup.
    template <class Remotes> static uint64_t entityOfPed(const Remotes &remotes, const Entity &e, Ped &pedOut) {
        uint64_t found = 0;
        remotes.forEachReplica([&](uint64_t entity, uint64_t, Vector3, uint64_t) {
            if (found) return;
            const Ped p = replicaPeds.resolve(remotes, entity);
            if (p.valid() && p == Ped(e)) { found = entity; pedOut = p; }
        });
        return found;
    }
    /// The held body's root in the holder's frame (game units) and its rotation relative to the holder (degrees).
    void linkOffset(const Entity &holder, const Entity &held) {
        bool ok = false;
        const Vector3 at = coordsOf(held, ok);
        if (!ok) return;
        const Vector3 local = vh::invoke<Vector3>(kOffsetFromWorld, holder, at);
        if (callOk(kOffsetFromWorld, "GET_OFFSET_FROM_ENTITY_GIVEN_WORLD_COORDS") && std::isfinite(local.x) && std::isfinite(local.y) &&
            std::isfinite(local.z)) {
            rec.offset[0] = local.x;
            rec.offset[1] = local.y;
            rec.offset[2] = local.z;
        }
        // IN-GAME CHECK: GET_ENTITY_ROTATION's units on this build (the camera's rotations are radians; this reads them as
        // degrees when any is past 2*pi). Yaw from the headings, which are radians here.
        const float hh = vh::invoke<float>(kHeading, holder);
        const bool hhOk = returned();
        const float dh = vh::invoke<float>(kHeading, held);
        if (hhOk && returned() && std::isfinite(hh) && std::isfinite(dh)) rec.rotation[2] = std::remainder(dh - hh, 2.f * 3.14159265f) * 180.f / 3.14159265f;
        if (!failed_.contains(kRotation)) {
            const Vector3 r = vh::invoke<Vector3>(kRotation, held, 2);
            if (callOk(kRotation, "GET_ENTITY_ROTATION") && std::isfinite(r.x) && std::isfinite(r.y)) {
                const bool degrees = std::abs(r.x) > 6.3f || std::abs(r.y) > 6.3f || std::abs(r.z) > 6.3f;
                rec.rotation[0] = degrees ? r.x : r.x * 180.f / 3.14159265f;
                rec.rotation[1] = degrees ? r.y : r.y * 180.f / 3.14159265f;
            }
        }
    }
    template <class Remotes> void readLinks(const Ped &me, const Remotes &remotes) {
        rec.link = rec.linkGeneration = 0;
        rec.linkRole = rec.linkKind = 0;
        for (auto &v : rec.offset) v = 0;
        for (auto &v : rec.rotation) v = 0;
        // Held: the local player attached to a replica (by SixM's acceptance below, or anything else).
        bool attached = false;
        if (readBool(kAttached, "IS_ENTITY_ATTACHED", me, attached) && attached) {
            const Entity to = vh::invoke<Entity>(kAttachedTo, me);
            Ped holder{};
            if (returned() && to.valid())
                if (const uint64_t e = entityOfPed(remotes, to, holder)) {
                    rec.link = e;
                    rec.linkRole = PlayerState::heldBy;
                    rec.linkKind = heldBy == e ? std::uint8_t(heldByKind) : std::uint8_t(PlayerState::attached);
                    return;
                }
        }
        // Holding: the game's own carry (the first thing the player carries), else any replica attached to the player.
        bool ok = false;
        const Vector3 at = coordsOf(me, ok);
        if (!ok) return;
        Entity carried{};
        if (!failed_.contains(kFirstCarried)) {
            carried = vh::invoke<Entity>(kFirstCarried, me);
            if (!callOk(kFirstCarried, "_GET_FIRST_ENTITY_PED_IS_CARRYING")) carried = {};
        }
        remotes.forEachReplica([&](uint64_t entity, uint64_t, Vector3 p, uint64_t) {
            if (rec.link || std::hypot(p.x - at.x, p.y - at.y, p.z - at.z) > kLinkSearchM) return;
            const Ped ped = replicaPeds.resolve(remotes, entity);
            if (!ped.valid()) return;
            bool on = carried.valid() && Entity(ped) == carried;
            if (!on) {
                const BOOL a = vh::invoke<BOOL>(kAttachedToEntity, ped, me);
                on = callOk(kAttachedToEntity, "IS_ENTITY_ATTACHED_TO_ENTITY") && yes(a);
            }
            if (!on) return;
            rec.link = entity;
            rec.linkRole = PlayerState::holding;
            rec.linkKind = carried.valid() && Entity(ped) == carried ? PlayerState::carry : PlayerState::attached;
            linkOffset(me, ped);
        });
    }
    /// The posture the game shows now (before debouncing). `arg`: its argument (scenario hash, parachute state).
    std::uint8_t readPosture(const Ped &me, ULONGLONG now, uint32_t &arg) {
        arg = 0;
        bool b = false;
        bool dead = readBool(kEntityDead, "IS_ENTITY_DEAD", me, b) && b;
        const int health = vh::invoke<int>(kHealth, me);
        const bool healthOk = returned();
        const int maxHealth = vh::invoke<int>(kMaxHealth, me, FALSE);
        const bool maxOk = returned();
        if (healthOk && health <= 0) dead = true;
        if (dead) return PlayerState::dead;
        const bool ragdoll = readBool(kIsRagdoll, "IS_PED_RAGDOLL", me, b) && b;
        // Kerosene's "down" thresholds (src/builds/b1794606036.h): a player the game keeps alive but helpless.
        if (healthOk && maxOk && ((maxHealth > 60 && health <= 20) || (ragdoll && health <= 100))) return PlayerState::downed;
        if (ragdoll) return PlayerState::ragdoll;
        if (readBool(kGettingUp, "IS_PED_GETTING_UP", me, b) && b) return PlayerState::gettingUp;
        const bool inVehicle = yes(PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE)) && returned();
        if (inVehicle) { inAirSince = 0; return PlayerState::normal; }  // seats and doors: tag 17 and the car sync
        if (powerGate.local) { inAirSince = 0; return PlayerState::normal; }  // a power, not a fall (powers_host.inl)
        const bool inAir = readBool(kInAir, "IS_ENTITY_IN_AIR", me, b) && b;
        // The parachute reads count only in the air (their values on the ground are not known for this build).
        if (inAir && !failed_.contains(kParachuteState)) {
            const int chute = vh::invoke<int>(kParachuteState, me);
            if (callOk(kParachuteState, "GET_PED_PARACHUTE_STATE") && (chute == 1 || chute == 2)) {
                arg = uint32_t(chute);
                return PlayerState::parachuting;
            }
        }
        if (inAir && readBool(kFreeFall, "IS_PED_IN_PARACHUTE_FREE_FALL", me, b) && b) return PlayerState::skydiving;
        if (readBool(kUnderWater, "IS_PED_SWIMMING_UNDER_WATER", me, b) && b) return PlayerState::diving;
        if (readBool(kSwimming, "IS_PED_SWIMMING", me, b) && b) { inAirSince = 0; return PlayerState::swimming; }
        // A guide name, not seen in game: a read that stays on for a minute is taken as the wrong native and dropped.
        if (readBool(kLadder, "_IS_PED_CLIMBING_LADDER", me, b) && b) {
            if (!ladderSince) ladderSince = now;
            if (now - ladderSince > 60000) {
                failed_.insert(kLadder);
                logLine("SixM state: _IS_PED_CLIMBING_LADDER read on for a minute; not read again this session");
            } else {
                return PlayerState::ladder;
            }
        } else {
            ladderSince = 0;
        }
        if (readBool(kClimbing, "IS_PED_CLIMBING", me, b) && b) return PlayerState::climbing;
        if (readBool(kVaulting, "IS_PED_VAULTING", me, b) && b) return PlayerState::vaulting;
        const bool jumping = readBool(kJumping, "IS_PED_JUMPING", me, b) && b;
        if (!inAir) inAirSince = 0;
        else if (!inAirSince) inAirSince = now;
        if (inAir && !jumping && now - inAirSince >= kFallAfterMs) return PlayerState::falling;
        bool scenario = false;
        if (!failed_.contains(kUsingAnyScenario)) {
            const BOOL v = vh::invoke<BOOL>(kUsingAnyScenario, me, FALSE);
            scenario = callOk(kUsingAnyScenario, "IS_PED_USING_ANY_SCENARIO") && yes(v);
        }
        if (scenario) {
            if (!scenarioKnown) {  // identified once per scenario (two native calls at most)
                scenarioKnown = true;
                scenarioArg = identifyScenario(me, now);
            }
            arg = scenarioArg;
            return PlayerState::scenario;
        }
        scenarioKnown = false;
        scenarioArg = 0;
        const bool ducking = readBool(kDucking, "IS_PED_DUCKING", me, b) && b;
        // IN-GAME CHECK: which read shows a crouch on this build. IS_PED_DUCKING decides (one survey says it always reads
        // false: then crouch is never sent, never wrongly); GET_PED_CROUCH_MOVEMENT is only logged until it is known.
        if (!failed_.contains(kCrouchMovement)) {
            const int crouch = vh::invoke<int>(kCrouchMovement, me, Entity{});
            if (callOk(kCrouchMovement, "GET_PED_CROUCH_MOVEMENT") && (crouch != crouchLogged || ducking != duckLogged) && now >= nextCrouchLog) {
                crouchLogged = crouch;
                duckLogged = ducking;
                nextCrouchLog = now + 2000;
                char line[128];
                std::snprintf(line, sizeof line, "SixM state: crouch evidence ducking=%d crouch_movement=%d", int(ducking), crouch);
                logLine(line);
            }
        }
        if (ducking) return PlayerState::crouch;
        return PlayerState::normal;
    }
    void publish(ULONGLONG now) {
        if (!channelTried) { channelTried = true; channelOpen = channel.open(GetCurrentProcessId(), true); }
        if (!channelOpen) return;
        rec.version = PlayerStateObservation::currentVersion;
        rec.pid = GetCurrentProcessId();
        rec.stamp = now;
        channel.transfer(rec, true);
    }
    void logLocal(ULONGLONG now) {
        if (rec.posture == logged.posture && rec.arg == logged.arg && rec.link == logged.link && rec.linkRole == logged.linkRole &&
            rec.flags == logged.flags)
            return;
        if (now < nextLocalLog && rec.posture == logged.posture) return;
        nextLocalLog = now + 250;
        logged = rec;
        char line[220];
        std::snprintf(line, sizeof line, "SixM state: local posture=%s arg=%08X flags=%u serial=%u link=%llu role=%u kind=%u",
                      pstate::postureName(rec.posture), rec.arg, unsigned(rec.flags), unsigned(rec.serial),
                      (unsigned long long)rec.link, unsigned(rec.linkRole), unsigned(rec.linkKind));
        logLine(line);
    }
    template <class Remotes> void captureLocal(const CharacterCapture &capture, const Remotes &remotes, ULONGLONG now, bool downed) {
        // The menu's hint channel exists from the start, so the first scenario of a session is not missed.
        if (!hintTried) { hintTried = true; hintOpen = hintChannel.open(GetCurrentProcessId(), true); }
        if (!capture.available) {
            rec.interval = 0;
            publish(now);
            return;
        }
        rec.interval = capture.interval;
        rec.epoch = capture.record.epoch;
        const auto me = PLAYER::PLAYER_PED_ID();
        if (!returned() || !me.valid() || me != capture.last) { publish(now); return; }
        uint32_t arg = 0;
        const std::uint8_t seen = downed ? std::uint8_t(PlayerState::downed) : readPosture(me, now, arg);
        // Debounce: two reads in a row, except the postures that must show at once.
        if (seen != candidate || arg != candidateArg) { candidate = seen; candidateArg = arg; candidateReads = 0; }
        if (candidateReads < 2) ++candidateReads;
        const bool immediate = seen == PlayerState::dead || seen == PlayerState::downed || seen == PlayerState::ragdoll;
        if ((candidateReads >= 2 || immediate) && (seen != rec.posture || arg != rec.arg)) {
            rec.posture = seen;
            rec.arg = arg;
            rec.flags = 0;
            ++rec.serial;
            rec.since = now;
        }
        rec.flags = std::uint8_t(rec.flags & ~PlayerState::phone);
        if (playerUsingPhone(me)) rec.flags |= PlayerState::phone;
        if (rec.posture == PlayerState::scenario && rec.arg && scenarioIntro) rec.flags |= PlayerState::enterIntro;
        const uint64_t linkBefore = rec.link;
        const std::uint8_t roleBefore = rec.linkRole;
        float offsetBefore[3], rotationBefore[3];
        std::copy(std::begin(rec.offset), std::end(rec.offset), offsetBefore);
        std::copy(std::begin(rec.rotation), std::end(rec.rotation), rotationBefore);
        readLinks(me, remotes);
        if (rec.link != linkBefore || rec.linkRole != roleBefore) {
            ++rec.serial;
        } else if (rec.linkRole == PlayerState::holding) {
            // A carried body moves with the carry animation: the offset is sent again only when it moved 10 cm or turned
            // 10 degrees, so viewers are not re-attached (and the state not resent) on every tick.
            const bool moved = std::hypot(rec.offset[0] - offsetBefore[0], rec.offset[1] - offsetBefore[1], rec.offset[2] - offsetBefore[2]) >= .1f;
            bool turned = false;
            for (int i = 0; i < 3; ++i) turned |= std::abs(std::remainder(rec.rotation[i] - rotationBefore[i], 360.f)) >= 10.f;
            if (!moved && !turned) {
                std::copy(std::begin(offsetBefore), std::end(offsetBefore), rec.offset);
                std::copy(std::begin(rotationBefore), std::end(rotationBefore), rec.rotation);
            }
        }
        publish(now);
        logLocal(now);
    }

    // ---- viewer ----
    HeldChannel<RemoteStatesV1> remoteChannel;
    RemoteStatesV1 remote{};
    struct Remote {
        std::uint8_t tagPosture{};
        larp::ReplicaStateMachine sm;
        Ped ped{};
        std::uint32_t epoch{};
        int knockedHealth{-1};       ///< health before a knockout (given back the next tick)
        bool attached{};             ///< attached to its holder's replica by this module
        uint64_t attachedTo{};
        float attachedOffset[3]{}, attachedRotation[3]{};
        ULONGLONG carriedSince{};    ///< the local player's game carries it (its own carry) since, without agreement
        ULONGLONG seen{};
        uint32_t scenario{};         ///< the scenario started on it, checked once kScenarioCheckMs later
        ULONGLONG scenarioAt{};
        bool scenarioRetried{};
    };
    std::map<uint64_t, Remote> remotes_;
    uint64_t starts{}, knockouts{}, standUps{}, scenarios{}, attaches{}, detaches{}, letGo{};
    ULONGLONG nextViewerLog{};

    void act(Remote &r, const RemoteStateSlot &slot, const larp::ReplicaStep &step, uint64_t entity) {
        using larp::ReplicaAction;
        const Ped &ped = r.ped;
        if (step.start == ReplicaAction::none) return;
        if (r.attached && step.start == ReplicaAction::knockOut) return;  // a carried body is not thrown off its holder
        if (step.clearFirst || step.start == ReplicaAction::clear || step.start == ReplicaAction::standUp) {
            vh::invoke<void>(kClearTasks, ped, step.start == ReplicaAction::clear || step.clearFirst ? TRUE : FALSE, FALSE);
            (void)callOk(kClearTasks, "CLEAR_PED_TASKS");
        }
        ++starts;
        switch (step.start) {
        case ReplicaAction::scenario:
            if (step.face && std::isfinite(slot.heading)) vh::invoke<void>(kSetHeading, ped, slot.heading);
            if (failed_.contains(kScenarioInPlace)) break;
            vh::invoke<void>(kScenarioInPlace, ped, Hash(step.arg), -1, step.enterIntro ? TRUE : FALSE, Hash(0), -1.0f, FALSE);
            if (callOk(kScenarioInPlace, "TASK_START_SCENARIO_IN_PLACE_HASH")) {
                ++scenarios;
                if (r.scenario != step.arg) r.scenarioRetried = false;
                r.scenario = step.arg;
                r.scenarioAt = GetTickCount64();
            }
            break;
        case ReplicaAction::knockOut:
        case ReplicaAction::keepDown: {
            if (step.start == ReplicaAction::keepDown) {
                bool down = false;
                if (!readBool(kIsRagdoll, "IS_PED_RAGDOLL", ped, down) || down) break;  // still down: nothing to do
            }
            if (failed_.contains(kKnockedOut)) break;
            const int hp = vh::invoke<int>(kHealth, ped);
            r.knockedHealth = returned() && hp > 0 ? hp : -1;
            vh::invoke<void>(kCanRagdoll, ped, TRUE);
            vh::invoke<void>(kKnockedOut, ped, 0, FALSE);
            if (callOk(kKnockedOut, "TASK_KNOCKED_OUT")) ++knockouts;
            break;
        }
        case ReplicaAction::standUp:
            ++standUps;
            break;
        case ReplicaAction::duck:
            if (!failed_.contains(kDuck)) { vh::invoke<void>(kDuck, ped, -1); (void)callOk(kDuck, "TASK_DUCK"); }
            break;
        case ReplicaAction::climb:
            if (!failed_.contains(kClimb)) { vh::invoke<void>(kClimb, ped, TRUE); (void)callOk(kClimb, "TASK_CLIMB"); }
            break;
        case ReplicaAction::skyDive:
            if (!failed_.contains(kSkyDive)) { vh::invoke<void>(kSkyDive, ped, TRUE); (void)callOk(kSkyDive, "TASK_SKY_DIVE"); }
            break;
        case ReplicaAction::parachute:
            if (!failed_.contains(kParachute)) { vh::invoke<void>(kParachute, ped, TRUE, FALSE); (void)callOk(kParachute, "TASK_PARACHUTE"); }
            break;
        default:
            break;
        }
        char line[200];
        std::snprintf(line, sizeof line, "SixM state: replica entity=%llu posture=%s action=%u arg=%08X serial=%u elapsed_ms=%u",
                      (unsigned long long)entity, pstate::postureName(slot.posture), unsigned(step.start), step.arg,
                      unsigned(slot.serial), slot.elapsedMs);
        logLine(line);
    }
    bool attach(const Ped &held, const Ped &holder, const float off[3], const float rot[3]) {
        if (failed_.contains(kAttach)) return false;
        const Vector3 offset{off[0], off[1], off[2]}, rotation{rot[0], rot[1], rot[2]};
        // Bone 0: the holder's root; the offset is in the holder's frame as the holder's game read it.
        vh::invoke<void>(kAttach, held, holder, 0, offset, rotation, FALSE, FALSE, FALSE, FALSE, 2);
        if (!callOk(kAttach, "ATTACH_ENTITY_TO_ENTITY")) return false;
        ++attaches;
        return true;
    }
    void detach(const Ped &ped) {
        if (!exists(ped)) return;
        vh::invoke<void>(kDetach, ped, TRUE, TRUE);
        if (callOk(kDetach, "DETACH_ENTITY")) ++detaches;
    }
    static bool sameAttach(const Remote &r, uint64_t to, const float off[3], const float rot[3]) {
        if (!r.attached || r.attachedTo != to) return false;
        for (int i = 0; i < 3; ++i)
            if (std::abs(r.attachedOffset[i] - off[i]) > .08f || std::abs(r.attachedRotation[i] - rot[i]) > .15f) return false;
        return true;
    }
    template <class Remotes> void view(const CharacterCapture &capture, const Remotes &remotes, ULONGLONG now) {
        stateGate.clear();
        const auto pid = GetCurrentProcessId();
        const bool fresh = capture.available && remoteChannel.read(pid, remote) && remote.validFor(capture.record.epoch, capture.interval, now);
        if (!fresh) {
            // Nothing new (a gap, the client's world held): what the replicas show stays; their holds too, so a dead body
            // does not get up meanwhile.
            for (auto &[entity, r] : remotes_) {
                stateGate.notePosture(entity, r.tagPosture);
                if (r.sm.holds() || r.attached) stateGate.holdAction(entity, r.attached, r.sm);
            }
            return;
        }
        const Ped me = PLAYER::PLAYER_PED_ID();
        const bool meOk = returned() && me.valid() && me == capture.last;
        for (std::uint32_t k = 0; k < remote.count && k < remote.slots.size(); ++k) {
            const auto &slot = remote.slots[k];
            if (!slot.entity) continue;
            Remote &r = remotes_[slot.entity];
            r.seen = now;
            r.tagPosture = slot.posture;
            stateGate.notePosture(slot.entity, slot.posture);
            const Ped ped = replicaPeds.resolve(remotes, slot.entity);
            if (!ped.valid()) {
                if (r.ped.valid()) { r.sm.reset(); r.ped = {}; r.attached = false; }
                continue;
            }
            const bool newPed = !(ped == r.ped);
            if (newPed) { r.sm.reset(); r.ped = ped; r.attached = false; r.knockedHealth = -1; }
            const bool rebase = newPed || slot.epoch != r.epoch;
            r.epoch = slot.epoch;
            if (r.knockedHealth > 0) {  // the knockout's drop to 10, given back (Kerosene's ragdoll gun)
                const int hp = vh::invoke<int>(kHealth, ped);
                if (returned() && hp < r.knockedHealth && hp <= 10) vh::invoke<void>(kSetHealth, ped, r.knockedHealth, Entity{}, FALSE, FALSE);
                r.knockedHealth = -1;
            }
            PlayerState s = slot.state();
            const ULONGLONG since = now >= slot.received ? now - slot.received : 0;
            s.elapsedMs = pstate::aged(slot.elapsedMs, since);
            auto step = r.sm.update(s, rebase, now);
            // An emote the server plays for everyone (social_host.inl) is that player's scenario too: shown once, by the
            // emote host, not started again here.
            if (socialGate.holds(slot.entity) && (step.start == larp::ReplicaAction::scenario || step.start == larp::ReplicaAction::clear))
                step = {};
            // In the air with a power its body is the powers host's: a fall seen just before take-off neither starts nor ends there.
            if (powerGate.holds(slot.entity) && (step.start == larp::ReplicaAction::skyDive || step.start == larp::ReplicaAction::clear))
                step = {};
            act(r, slot, step, slot.entity);
            // A scenario whose clips were still streaming does not start (the replica would stand in its base pose): it is
            // started once more, as the emote host does.
            if (r.scenario && r.scenarioAt && now - r.scenarioAt >= kScenarioCheckMs) {
                r.scenarioAt = 0;
                const bool still = r.sm.active() == larp::ReplicaAction::scenario && r.sm.shown().arg == r.scenario;
                if (still && !failed_.contains(kUsingAnyScenario)) {
                    const BOOL on = vh::invoke<BOOL>(kUsingAnyScenario, ped, FALSE);
                    if (callOk(kUsingAnyScenario, "IS_PED_USING_ANY_SCENARIO") && !yes(on) && !r.scenarioRetried) {
                        r.scenarioRetried = true;
                        larp::ReplicaStep again{larp::ReplicaAction::scenario, r.scenario, true, true, (slot.flags & PlayerState::enterIntro) != 0};
                        act(r, slot, again, slot.entity);
                    }
                }
            }
            if (r.sm.holds() || r.attached) stateGate.holdAction(slot.entity, r.attached, r.sm);
        }
        // Carries: a replica held by another replica (both agree), the local player held by a replica (acceptHold), and
        // replicas the local player's own game carries.
        for (std::uint32_t k = 0; k < remote.count && k < remote.slots.size(); ++k) {
            const auto &holder = remote.slots[k];
            if (holder.linkRole != PlayerState::holding || !holder.link) continue;
            const auto h = remotes_.find(holder.entity);
            if (h == remotes_.end() || !h->second.ped.valid()) continue;
            if (holder.link == remote.self && remote.self) {
                if (!meOk) continue;
                const bool accepted = heldBy == holder.entity;
                if (pstate::acceptHold(holder.state(), holder.entity, remote.self, rec.posture, accepted)) {
                    if (!accepted && attach(me, h->second.ped, holder.offset, holder.rotation)) {
                        heldBy = holder.entity;
                        heldByKind = holder.linkKind;
                        heldByPed = h->second.ped;
                        char line[128];
                        std::snprintf(line, sizeof line, "SixM state: carried by entity=%llu", (unsigned long long)holder.entity);
                        logLine(line);
                    }
                }
                continue;
            }
            const RemoteStateSlot *held = remote.find(holder.link);
            auto r = remotes_.find(holder.link);
            if (!held || r == remotes_.end() || !r->second.ped.valid()) continue;
            if (!pstate::pairAgreed(holder.state(), holder.entity, held->state(), held->entity)) continue;
            if (!sameAttach(r->second, holder.entity, holder.offset, holder.rotation) &&
                attach(r->second.ped, h->second.ped, holder.offset, holder.rotation)) {
                r->second.attached = true;
                r->second.attachedTo = holder.entity;
                for (int i = 0; i < 3; ++i) { r->second.attachedOffset[i] = holder.offset[i]; r->second.attachedRotation[i] = holder.rotation[i]; }
            }
            if (r->second.attached) stateGate.hold(holder.link, true);
        }
        // Let go: replicas attached here whose holder no longer holds them (or disagrees now).
        for (auto &[entity, r] : remotes_) {
            if (!r.attached) continue;
            const RemoteStateSlot *holder = remote.find(r.attachedTo);
            const RemoteStateSlot *self = remote.find(entity);
            const bool still = holder && self && pstate::pairAgreed(holder->state(), holder->entity, self->state(), entity);
            if (!still) {
                detach(r.ped);
                r.attached = false;
                r.sm.reset();  // shown again from its own state
            }
        }
        // The local player let go by its holder (or the holder gone).
        if (heldBy) {
            const RemoteStateSlot *holder = remote.find(heldBy);
            const bool still = meOk && holder && holder->linkRole == PlayerState::holding && holder->link == remote.self;
            if (!still) {
                if (meOk) detach(me);
                char line[128];
                std::snprintf(line, sizeof line, "SixM state: let go by entity=%llu", (unsigned long long)heldBy);
                logLine(line);
                heldBy = heldByKind = 0;
                heldByPed = {};
            }
        }
        // The local player's own game carries a replica (rec: holding): a carry its player does not agree with is ended
        // here after kDisagreeMs, so this player does not walk off with a body nobody else sees carried.
        if (meOk && rec.linkRole == PlayerState::holding && rec.link) {
            auto &r = remotes_[rec.link];
            const RemoteStateSlot *held = remote.find(rec.link);
            PlayerState mine{};
            mine.link = rec.link;
            mine.linkRole = PlayerState::holding;
            const bool agreed = held && remote.self && pstate::pairAgreed(mine, remote.self, held->state(), rec.link);
            if (agreed) r.carriedSince = 0;
            else if (!r.carriedSince) r.carriedSince = now;
            else if (now - r.carriedSince >= kDisagreeMs && r.ped.valid()) {
                detach(r.ped);
                ++letGo;
                r.carriedSince = 0;
                char line[160];
                std::snprintf(line, sizeof line, "SixM state: let go of entity=%llu (its player is not carried)", (unsigned long long)rec.link);
                logLine(line);
            }
            stateGate.hold(rec.link, true);  // attached to this player: the movement driver leaves it be
        }
        for (auto it = remotes_.begin(); it != remotes_.end();)
            it = now - it->second.seen > 10000 ? remotes_.erase(it) : std::next(it);
        if (now >= nextViewerLog) {
            nextViewerLog = now + 10000;
            if (starts || attaches || detaches) {
                char line[220];
                std::snprintf(line, sizeof line, "SixM state: viewer actions=%llu scenarios=%llu knockouts=%llu stand_ups=%llu attaches=%llu detaches=%llu let_go=%llu",
                              (unsigned long long)starts, (unsigned long long)scenarios, (unsigned long long)knockouts,
                              (unsigned long long)standUps, (unsigned long long)attaches, (unsigned long long)detaches,
                              (unsigned long long)letGo);
                logLine(line);
            }
        }
    }

  public:
    /// Every outer tick (20 Hz), after the remote players' update and the weapon host.
    template <class Remotes> void update(const CharacterCapture &capture, const Remotes &remotes, bool downed) {
        const auto now = GetTickCount64();
        captureLocal(capture, remotes, now, downed);
        view(capture, remotes, now);
    }
};
