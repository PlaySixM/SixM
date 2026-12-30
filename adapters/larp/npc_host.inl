// Shared pedestrians (0.2.43), the game side. Included by vicehook_callback.cpp on the ViceHook script fiber, after RemoteReservations
// and ReplicaPeds, before OutfitHost (which dresses the NPCs this host lists). The rules are npc_roles.hpp's (tested
// headless); this file only talks to ViceHook, the game and the two client channels.
//
// Every pass (frame(), once per game frame while there is anything to do):
//   * reads SixMWorldEntitiesV1.<pid> (the client writes it on every presentation pass);
//   * every 50 ms: the lifecycle. Each NPC entity gets one ViceHook ticket in its own key space (npc::keyFor: never a
//     player's), nearest first, at most one new creation a pass, within ViceHook's in-flight and live limits
//     (remotePedCountsV1). A replica is followed like a remote player (PedFollow); an owner is given
//     TASK_WANDER_STANDARD once it is live and its pose is read every 50 ms. v0: a role change is release + re-create;
//   * every 100 ms (world-sync fix; was 200): SixMOwnedReportV1.<pid> (owned poses, grants echoed, created/failed flags);
//   * every 10 s: "SixM npc stats ..." in ViceHook.log.
// Owners need ViceHook's remotePedHandle (resolved at run time, never through the import library): with an older
// ViceHook the game shows every NPC as a replica, and replicas stay in the clothes the game gave them.
// Population gate (applyGate, called next to RemoteReservations::applyWorld's density calls), 0.2.43 fix 2 (strict):
// while the record says suppressPeds and holds server pedestrians, the game's own ped and scenario ped density are 0;
// they stream back naturally when the grant ends or the server has sent none for 10 s (ambient::Strict).
// Spot scouting (scout(), 0.2.43 fix): while the client asks for spots (SixMSpotReportV1 exists), ~7 probes a second
// around the player (pavement: GET_SAFE_COORD_FOR_PED; lanes: GET_CLOSEST_VEHICLE_NODE_WITH_HEADING; kerbs:
// GET_POSITION_BY_SIDE_OF_ROAD), written once a second; the server spawns its people and cars there.
#if defined(VH_REMOTE_PED_RESERVATION_VERSION) && defined(VH_REMOTE_PED_POSE_VERSION) && defined(VH_REMOTE_PED_DRIVE_VERSION)
class NpcHost {
    using Reserve = uint64_t (*)(VhReplicaKey);
    using Cancel = void (*)(uint64_t);
    using State = VhPedState (*)(uint64_t);
    using Submit = BOOL (*)(uint64_t, uint64_t, Vector3, float);
    using ReadPose = BOOL (*)(uint64_t, Vector3 *, float *);
    using Present = BOOL (*)(uint64_t, Vector3, float);
    using Drive = BOOL (*)(uint64_t, int, Vector3, float, float, VhDriveState *);
    using Handle = BOOL (*)(uint64_t, Ped *);
    using Counts = BOOL (*)(VhRemoteCounts *);
    Reserve reserve_{};
    Cancel cancel_{};
    State state_{};
    Submit submit_{};
    ReadPose readPose_{};
    Present present_{};
    Drive drive_{};
    Handle handle_{};
    Counts counts_{};

    HeldChannel<WorldEntitiesV1> in_;
    HeldChannel<OwnedReportV1> out_;
    WorldEntitiesV1 record_{};
    ambient::ResidentWindow residentWindow_{};
    bool usable_{};
    uint64_t epoch_{};

    struct Slot {
        uint64_t entity{}, model{}, grant{}, ticket{};
        uint32_t generation{}, look{};
        uint8_t role{}, intent{};
        bool submitted{}, live{}, tasked{}, protectedPed{};
        bool hearing{};  ///< 0.2.43 fix: events not blocked (a witness of the local player's crime, ambient::WitnessWindow)
        uint8_t kind{}, state{};               // 0.2.43: police officer (8); the state the ped shows now
        bool seated{};                         // an officer riding in its police car (link)
        npc::Task task{npc::Task::none};       // the task given (none: not yet)
        uint64_t taskedAt{}, nextSurfaceMs{};
        npc::WanderWatch walk{};
        uint64_t reservedAt{}, submittedAt{}, modelRequestedAt{}, lastPoseMs{};
        Ped ped{};
        NativePose pose{};
        Vec3f velocity{};
        PedFollow follow{};
        npc::GroundCorrection surface{};
        npc::FirstGait firstGait{};
        npc::ReplicaStride stride{};
        bool gaitHeld{};
        uint64_t followedUs{};
        TargetSmoother smooth{};               // 0.2.43 smooth replicas: the led target without the sample-arrival jumps
        MotionEstimator motion{};              // 0.2.43 smooth replicas: an owner's velocity from QPC-timed poses
        DressHold dressHold{};                 // 0.2.43 smooth replicas: hidden until dressed (no visible clothes change)
        bool dressHeld{};
        DriveBackoff backoff{};
        // Shared world v1 (npc_fight_roles.hpp).
        bool bound{};                          // this game's own adopted clerk: a native ped, no ViceHook ticket
        uint8_t policy{};                      // 1 protected (invincible, deaf), 2 a fighter (owner with combat on)
        fight::BodyWatch body{};               // owner: what its engine did, reported on change
        fight::Killer killer{};
        bool exposed{};                        // replica: takes the local player's hits on this game (health refilled)
        uint64_t exposedAt{};
        int maxBeforeExposure{}, healthBeforeExposure{};  // put back when the exposure ends (fight::restoreAfterExposure)
        // 0.2.43 world-sync fix: a new person fades in (npc::fadeAlpha) instead of appearing at once.
        uint64_t fadeFrom{};
        bool fading{}, faded{};
        // 0.2.43 churn fix: its entity left the record (the server removed it or took it out of this game's view): it
        // fades out from leaveFromAlpha (npc::fadeOutAlpha), and stays if the entity comes back unchanged meanwhile.
        uint64_t leavingFrom{};
        int leaveFromAlpha{255};
        uint64_t attendUntil{};                // 0.2.46 msix.interact.react: it stands with a player until then
        npc::PostKeeper keeper{};              // 0.2.46: a placed person pushed away or turned round goes back
        npc::FrozenTurn turn{};                // msix.interact: who has to stay frozen looks at a player
        uint64_t limpUntil{};                  // thrown or carried by a power (power_moves_host.inl): left to it until then
        npc::PostHold hold{};                  // 0.2.46: a placed person stands frozen until there is a reason to move
        uint64_t groundAt{}, heldFrom{}, seatAt{};  // the next look at the ground under the post; since when; the last seating
        npc::PostHold::Ground ground{};
        bool saidHeld{}, saidGround{}, saidTrial{}, saidOff{};
        uint64_t standAt{};                    // the next look at the floor they stand on
        float standZ{NAN};                     // the height of somebody standing there (NAN: not known)
        uint64_t hurtAt{}, beatenAt{};         // last hurt by anybody; by this player on foot (InteractCalm)
        bool holdHidden{}, softShow{};         // not seen while held in the air; then it fades in, however near
        uint64_t lingerFrom{};                 // since when it waits, made but unseen, for the player to look away
        bool unseen{};                         // ...now
    };
    std::vector<Slot> slots_;
    struct Post { uint32_t generation{}; NativePose at{}; };
    std::map<uint64_t, Post> posts_;  // where each person was first seen this session (the server has no other word for it)
    // Shared world v1: NPC fights, in-place hand-over and adopted clerks (SixMNpcCombatV1 in, SixMNpcEventsV1 out).
    HeldChannel<NpcCombatV1> combatIn_;
    NpcCombatV1 combat_{};
    bool combatUsable_{};
    fight::RecordGrace combatGrace_{};  // r3 review fix 3: a failed read is not a record gone
    fight::LogThrottle goneLog_{};
    HeldChannel<NpcEventsV1> eventsOut_;
    NpcEventRing ring_{};
    bool ringDirty_{};
    fight::HitInbox inbox_{};
    fight::HitWeapon hitWeapon_{};  // review #4: a forwarded weapon hash is checked before the game sees it
    fight::EngageGate engage_{};
    struct Hidden { uint64_t entity{}; Ped ped{}; };
    std::vector<Hidden> hidden_;                  // local clerks hidden under another game's adopted clerk
    VisibilityWatch visibility_;                  // owner's live test fix: no server NPC stays hidden
    std::map<uint32_t, Ped> adoptedNative_;       // robbery site -> the clerk this game adopted
    uint64_t nextHideAt_{}, lastShotMs_{};
    bool saidHits_{}, saidRagdoll_{}, saidApply_{}, saidHandover_{}, saidWeapon_{};
    static constexpr uint64_t kModelOf = 0x6DEF2C9A2589560Cull;      // GET_ENTITY_MODEL, the 64-bit key
    static constexpr uint64_t kIsMission = 0xB24B442EEC7E6F09ull;    // IS_ENTITY_A_MISSION_ENTITY
    static constexpr uint64_t kNearestSite = 0x9CC1940246AC4957ull; // _GET_NEAREST_ROBBERY_SITE
    static constexpr uint64_t kRagdoll = 0x54B629567F80CD9Aull;      // _REQUEST_RAGDOLL_FOR_PED(Ped, params*) -> BOOL (IN-GAME CHECK)
    static constexpr int kExposedHealth = 1000;
    static constexpr float kFirearmReach = 120.f, kMeleeReach = 4.f;
    bool combatOn() const { return combatUsable_ && (combat_.flags & NpcCombatV1::flagCombat); }
    bool handoverOn() const { return combatUsable_ && (combat_.flags & NpcCombatV1::flagHandover) && handle_; }
    bool clerksOn() const { return combatUsable_ && (combat_.flags & NpcCombatV1::flagClerks); }
    void push(const NpcEventV1 &e) { ring_.push(e); ringDirty_ = true; }
    struct Failed { uint64_t entity, grant, until; };
    std::vector<Failed> failed_;  // reported with failed=1 for a second, not re-created meanwhile
    npc::Cadence life_{npc::poseEveryMs}, poses_{npc::poseEveryMs}, report_{npc::reportEveryMs}, stats_{npc::statsEveryMs};
    npc::Stats stats_line_{};
    npc::Gate gate_{};
    uint64_t sequence_{};
    bool reported_{};  // the last report had entries (one empty report follows the last owned NPC)
    bool pedGateFailed_{}, scenarioGateFailed_{}, saidNoHandle_{}, copsGateFailed_{}, saidNoScenario_{};
    ambient::Strict strict_{};  // 0.2.43 fix 2: only the server's pedestrians (ambient_rules.hpp)
    bool copsOff_{};            // review fix 6: SET_CREATE_RANDOM_COPS(FALSE) is in force (written on each change)
    // Spot scouting (0.2.43 fix).
    HeldChannel<SpotReportV1> spotsOut_;
    SpotReportV1 spots_{};
    npc::Scout scoutSeq_{};
    npc::RoadScout roadScout_{};
    npc::HeadingUnits nodeUnits_{};
    struct RawRoad { float x, y, z, h; Vector3 side; bool sideOk; };
    std::vector<RawRoad> rawRoads_;  // lanes found before the heading units were known
    uint64_t nextProbeMs_{}, nextSpotWriteMs_{}, nextSpotCheckMs_{}, spotSequence_{}, probes_{};
    bool spotsWanted_{}, safeCoordFailed_{}, nodeFailed_{}, sideFailed_{}, saidSpots_{};
    unsigned roadQueries_{}, roadsKept_{}, kerbsKept_{};
    std::function<Vehicle(uint32_t)> carOf_;  // traffic_host.inl's car handles (police officers ride in police cars)
    static constexpr float rideUntilM = 25.f;  // an officer leaves its car to arrest a player this close
    static constexpr uint64_t createTimeoutMs = 10000;   // reserved but never live: failed (the server may re-order)
    static constexpr uint64_t evictPauseMs = 500;        // review fix 1: between two copies released for room
    uint64_t lastEvictMs_{};
    npc::VhLimits limits_{};            // 0.2.43 world-sync fix: ViceHook.remotepeds (in_flight, max_live)
    bool groundFailed_{};
    struct FollowWindow {
        unsigned startupTimeout{}, snaps{}, nudges{}, placed{}, tasks{}, driveRefused{}, stale{}, readMisses{}, correctedZ{}, noGait{}, gaitChecks{};
        unsigned midChecks{}, midStill{}, assists{};
        double vertical{}, horizontal{};
    } window_;
    unsigned grounded_{};               // people created on the ground under a spot that was in the air or below it
    npc::ZoneSampler zone_{};           // area models (AmbientSweep reports the game's own population here)
    static constexpr std::int64_t frameBudgetUs = 1000;   // replica follow work per frame

    static const char *roleName(uint8_t role) { return role == WorldEntityV1::roleOwner ? "owned" : "replica"; }
    const WorldEntityV1 *entry(uint64_t entity) const {
        if (!usable_) return nullptr;
        for (unsigned i = 0; i < record_.count && i < WorldEntitiesV1::capacity; ++i)
            if (record_.entries[i].entity == entity && npc::isPed(record_.entries[i].kind)) return &record_.entries[i];
        return nullptr;
    }
    /// Where a person is: its record entry (the server's), else its last owned pose.
    Vector3 placeOf(const Slot &s) const {
        if (const auto *e = entry(s.entity)) return {e->x, e->y, e->z};
        return {s.pose.x, s.pose.y, s.pose.z};
    }
    float distanceOf(const Slot &s) const {
        const auto p = placeOf(s);
        const float d = std::hypot(p.x - me_.x, p.y - me_.y, p.z - me_.z);
        return std::isfinite(d) ? d : -1.f;
    }
    void release(Slot &s, const char *why) {
        if (s.ticket && cancel_) cancel_(s.ticket);
        // 0.2.43 no dead zone: the distance from the player, and NEAR when a shown one goes within 80 m (never meant to).
        const float d = distanceOf(s);
        const bool closeBy = s.live && d >= 0.f && d <= 80.f && !curtainHeldNow();
        char line[240];
        std::snprintf(line, sizeof line, "SixM npc released%s entity=%llu ticket=%llu role=%s why=%s distance_m=%.0f", closeBy ? " NEAR" : "",
                      (unsigned long long)s.entity, (unsigned long long)s.ticket, roleName(s.role), why, d);
        logLine(line);
        nearReleases_ += closeBy;
        if (s.faded && s.entity) seenBefore_[s.entity] = GetTickCount64();
    }
    std::unordered_map<uint64_t, uint64_t> seenBefore_;  ///< people let go of while shown, and when (npc::seenBeforeMs)
    unsigned nearReleases_{};
    Vector3 me_{};
    void releaseAll(const char *why) {
        for (auto &s : slots_) release(s, why);
        slots_.clear();
        failed_.clear();
    }
    void fail(Slot &s, const char *why) {
        if (s.role == WorldEntityV1::roleOwner) failed_.push_back({s.entity, s.grant, GetTickCount64() + 1000});
        release(s, why);
        s.entity = 0;  // erased by the caller
    }
    bool modelReady(Slot &s, uint64_t now) {
        nativeInit(0x622A2E49ED7C4747ull);  // HAS_MODEL_LOADED, the full 64-bit key (as RemoteReservations)
        nativePush64(s.model);
        const auto r = nativeCall();
        if (returned() && r && r[0]) return true;
        if (!s.modelRequestedAt || now - s.modelRequestedAt >= 1000) {
            nativeInit(0x9DB903CF05D701C5ull);  // REQUEST_MODEL
            nativePush64(s.model);
            nativePush64(0);
            nativeCall();
            s.modelRequestedAt = now;
            if (returned()) ambientPressure.note(now, true);
        }
        return false;
    }
    /// The ped of a live slot (remotePedHandle), once; invincible and deaf to events on every screen (v0). ViceHook's
    /// owned policy already sets both on its peds (remote_ops.cpp); set again here in case a build does not.
    Ped pedOf(Slot &s) {
        if (s.ped.valid() || !handle_ || !s.live) return s.ped;
        Ped p{};
        if (!handle_(s.ticket, &p) || !p.valid()) return {};
        s.ped = p;
        if (!s.protectedPed) {
            s.protectedPed = true;
            ENTITY::SET_ENTITY_INVINCIBLE(p, TRUE);
            PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(p, TRUE);
            s.policy = 1;
        }
        return s.ped;
    }
    /// 0.2.43 merge: a copy's exposure ends (1.5 s without the local player's hits, or the copy became this game's own):
    /// invincible again only while still a copy, and its maximum and health as before (fight::restoreAfterExposure).
    void endExposure(Slot &s) {
        s.exposed = false;
        if (!s.ped.valid()) return;
        if (const auto r = fight::restoreAfterExposure(s.maxBeforeExposure, s.healthBeforeExposure); r.maxHealth > 0) {
            ENTITY::SET_ENTITY_MAX_HEALTH(s.ped, r.maxHealth);
            ENTITY::SET_ENTITY_HEALTH(s.ped, r.health, Entity{}, FALSE, FALSE);
        }
        if (s.role != WorldEntityV1::roleOwner) {
            ENTITY::SET_ENTITY_INVINCIBLE(s.ped, TRUE);  // a copy again (ViceHook's policy)
            s.policy = 1;
        }
    }
    /// Shared world v1: an NPC this game runs while NPC combat is on is a real ped (takes damage, hears gunfire, ragdolls,
    /// dies); otherwise, and every copy, stays protected (v0). Applied when the role or the switch changes.
    void applyPolicy(Slot &s) {
        if (s.bound || !s.ped.valid()) return;
        const bool owner = s.role == WorldEntityV1::roleOwner;
        if (owner && s.exposed) endExposure(s);  // 0.2.43 merge: a copy claimed while exposed is this game's own now
        const uint8_t want = fight::policyChange(s.policy, owner, combatOn() && (!placed(s) || s.hold.firm()), s.exposed);
        if (!want) return;
        ENTITY::SET_ENTITY_INVINCIBLE(s.ped, want == 1 ? TRUE : FALSE);
        const bool protectionSet = returned();
        PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(s.ped, want == 1 ? TRUE : FALSE);
        if (!protectionSet || !returned()) {
            s.policy = 0;  // retry instead of treating a protected owner as damageable
            return;
        }
        s.policy = want;
        s.hearing = want == 2;  // what witnesses() compares against
        char line[160];
        std::snprintf(line, sizeof line, "SixM npc policy entity=%llu role=%s %s", (unsigned long long)s.entity, roleName(s.role),
                      want == 2 ? "fighter (not invincible)" : "protected");
        logLine(line);
    }
    /// Shared world v1 (in-place hand-over): the live ped switches role where it stands. To owner: unfrozen, moving as the
    /// server last saw it (tag 254 velocity in the record), tasked from its intent on the next pass. To copy: its task
    /// cleared, following the owner's poses from now.
    void convert(Slot &s, uint8_t role, const WorldEntityV1 &e) {
        const uint8_t was = s.role;
        s.role = role;
        s.follow = {};
        s.followedUs = 0;
        s.surface = {};
        s.walk = {};
        s.firstGait = {};
        s.stride = {};
        s.gaitHeld = false;
        s.backoff = {};
        s.smooth.reset();
        s.motion.reset();
        s.lastPoseMs = 0;
        s.tasked = false;
        s.seated = false;
        s.hold = {};
        s.turn = {};
        s.groundAt = s.heldFrom = s.seatAt = s.standAt = 0;
        const npc::Task before = s.task;
        s.task = npc::Task::none;
        const Ped p = pedOf(s);
        bool velocity = false;
        if (role == WorldEntityV1::roleOwner) {  // also for one still being created (world-sync fix: converted, not re-made)
            s.intent = e.intent;
            s.grant = e.grant;
        }
        if (p.valid()) {
            if (role == WorldEntityV1::roleOwner) {
                // A placed person: this game may not have the floor under them yet (holdPost).
                ENTITY::FREEZE_ENTITY_POSITION(p, placed(s) ? TRUE : FALSE);
                ENTITY::SET_ENTITY_VELOCITY(p, Vector3{e.vx, e.vy, e.vz});  // IN-GAME CHECK: on a resident ped
                velocity = returned();
            } else if (before != npc::Task::none) {
                TASK::CLEAR_PED_TASKS(p, FALSE, FALSE);
            }
            applyPolicy(s);
        }
        char line[200];
        std::snprintf(line, sizeof line, "SixM npc handover entity=%llu %s->%s in place (no re-creation) velocity=%d%s", (unsigned long long)s.entity,
                      roleName(was), roleName(role), velocity ? 1 : 0, s.live ? "" : " (not live yet)");
        logLine(line);
    }
    unsigned neighbours(const Slot &s, NativePose at, float radius, bool includePending = false) const {
        unsigned n = 0;
        for (const auto &o : slots_) {
            if (&o == &s || !o.entity || o.leavingFrom || o.kind != WorldEntityV1::kindNpcPed ||
                (!o.live && !(includePending && o.submitted))) continue;
            if (npc::closeWalker(at, o.pose, radius)) ++n;
        }
        return n;
    }
    uint64_t nextDetour_{};
    bool detour(Slot &s, uint64_t now) {
        if (now < nextDetour_ || !s.walk.crowded(now) || neighbours(s, s.pose, 1.35f) < 2) return false;
        nextDetour_ = now + 450;  // one probe at a time, even when a whole group stopped together
        const float a = float((s.entity * 137u + (now / 6000) * 83u) % 360u) * .017453293f;
        const Vector3 nearPoint{s.pose.x + 6.f * std::cos(a), s.pose.y + 6.f * std::sin(a), s.pose.z};
        alignas(16) float out[8]{NAN,NAN,NAN};
        const BOOL found = PATHFIND::GET_SAFE_COORD_FOR_PED(nearPoint, TRUE, reinterpret_cast<Any>(out), npc::pavementFlags);
        if (!returned() || !yes(found)) return false;
        const NativePose to{out[0],out[1],out[2],0.f};
        if (!to.valid() || std::abs(to.z - s.pose.z) > 2.f) return false;
        const float d = std::hypot(to.x - s.pose.x, to.y - s.pose.y);
        const Vector3 dest{to.x,to.y,to.z};
        if (d < 3.f || d > 10.f || neighbours(s, to, 1.5f, true) || !offLane(dest) ||
            collisionAt(dest) != Collision::ready) return false;
        TASK::TASK_WANDER_IN_AREA(s.ped, dest, 2.f, 1.f, 2.f, FALSE);
        if (!returned()) return false;
        s.walk.detour(now);
        logLine("SixM npc: stalled group, walking one pedestrian to nearby pavement");
        return true;
    }
    /// Owner: walk on its own. IN-GAME CHECK: ViceHook keeps its resident peds kinematic (ABI 7.3 "no AI") and may
    /// freeze the origin (freezeOriginOnly / freezeAndProtect); the freeze is lifted first, as remotePedDrive does. Whether
    /// TASK_WANDER_STANDARD then walks the ped on the sidewalk (and keeps walking) is the in-game check of this slice.
    void wander(Slot &s, uint64_t now) {
        s.walk.proximity(now, [&] { return neighbours(s, s.pose, 1.35f); });
        if (!s.walk.due(now)) return;
        const Ped p = pedOf(s);
        if (!p.valid()) return;
        if (yes(ENTITY::IS_ENTITY_DEAD(p)) || yes(PED::IS_PED_RAGDOLL(p)) || yes(TASK::IS_PED_GETTING_UP(p)) ||
            yes(PED::IS_PED_IN_MELEE_COMBAT(p)) || yes(PED::IS_PED_SHOOTING(p)) ||
            yes(PED::IS_PED_FLEEING(p)) || yes(ENTITY::IS_ENTITY_IN_AIR(p))) {
            s.walk.reacting(now);
            return;
        }
        ENTITY::FREEZE_ENTITY_POSITION(p, FALSE);
        bool ok = returned();
        if (ok && s.walk.crowded(now)) {
            if (now < nextDetour_) return;
            if (detour(s, now)) return;
        }
        if (ok) {
            TASK::TASK_WANDER_STANDARD(p, 10.f, 10);
            ok = returned();
        }
        if (!ok && (s.walk.running || !s.walk.next)) logLine("SixM npc: walk dispatch failed, retrying");
        s.walk.attempt(now, ok);
        s.tasked = ok;
        s.task = ok ? npc::Task::wander : npc::Task::none;
        s.taskedAt = now;
        s.state = 0;
    }
    /// 0.2.43 police: an officer with a car (link) sits in it once the car is live here (traffic_host.inl), the owner's
    /// until the player is within rideUntilM (applyTask), a copy while its owner's pose stays at the car (then it gets
    /// out and follows again). Seats from the front passenger's. IN-GAME CHECK: SET_PED_INTO_VEHICLE on resident peds.
    void seat(Slot &s, const WorldEntityV1 &e) {
        if (!e.link || !carOf_ || s.kind != WorldEntityV1::kindPolicePed) return;
        const Vehicle car = carOf_(e.link);
        if (!car.valid()) return;
        const Vector3 c = ENTITY::GET_ENTITY_COORDS(car, TRUE);
        if (!returned()) return;
        const float away = std::hypot(c.x - e.x, c.y - e.y, c.z - e.z);
        const Ped p = pedOf(s);
        if (!p.valid()) return;
        if (s.role == WorldEntityV1::roleReplica && s.seated && away > 6.f) {  // its owner's officer got out
            TASK::CLEAR_PED_TASKS_IMMEDIATELY(p, FALSE, FALSE);
            s.seated = false;
            return;
        }
        if (s.seated || (s.task != npc::Task::none && s.role == WorldEntityV1::roleOwner)) return;  // once, before its task
        if (s.role == WorldEntityV1::roleReplica && away > 4.f) return;
        int taken = 0;
        for (const auto &o : slots_) taken += &o != &s && o.seated && o.kind == s.kind && entry(o.entity) && entry(o.entity)->link == e.link;
        ENTITY::FREEZE_ENTITY_POSITION(p, FALSE);
        PED::SET_PED_INTO_VEHICLE(p, car, taken);  // 0 front passenger, then the rear seats
        s.seated = returned();
        char line[160];
        std::snprintf(line, sizeof line, "SixM npc seated entity=%llu car=%u seat=%d role=%s ok=%d", (unsigned long long)s.entity,
                      unsigned(e.link), taken, roleName(s.role), s.seated ? 1 : 0);
        logLine(line);
    }
    /// A person placed to stand somewhere, run by this game (a clerk, a supplier, a teller).
    bool placed(const Slot &s) const {
        return s.role == WorldEntityV1::roleOwner && s.kind == WorldEntityV1::kindNpcPed && !s.bound && !s.seated &&
               (s.intent == WorldEntityV1::intentStand || s.intent == WorldEntityV1::intentScenario) && posts_.count(s.entity);
    }
    /// The interior at a place, when there is one, is streamed in. Nobody is made in one that is not.
    static bool interiorReady(const Vector3 &at) {
        const int id = INTERIOR::GET_INTERIOR_AT_COORDS(at);
        if (!returned() || !id) return true;
        const BOOL valid = INTERIOR::IS_VALID_INTERIOR(id);
        if (!returned() || !yes(valid)) return true;
        const BOOL ready = INTERIOR::IS_INTERIOR_READY(id);
        return !returned() || yes(ready);
    }
    /// Collision, interior and floor under a post: four looks a second.
    npc::PostHold::Ground groundUnder(Slot &s, uint64_t now) {
        using Ground = npc::PostHold::Ground;
        if (now < s.groundAt) return s.ground;
        s.groundAt = now + 250;
        if (!s.heldFrom || s.hold.firm()) s.heldFrom = now;
        const NativePose &post = posts_[s.entity].at;
        const Vector3 at{post.x, post.y, post.z};
        const BOOL around = ENTITY::HAS_COLLISION_LOADED_AROUND_ENTITY(s.ped);
        const bool collision = returned() && yes(around) && collisionAt(at) == Collision::ready, interior = interiorReady(at);
        const auto floor = npc::postFloor(at.z, [&](float from, float &z) { return probeGround(at, from, z); });
        // A player stands there for 15 s and the game still calls the place not loaded: it is as loaded as it gets.
        const bool here = std::hypot(at.x - me_.x, at.y - me_.y, at.z - me_.z) < 20.f && now - s.heldFrom >= 15000;
        s.ground = collision && interior && floor.found ? Ground::there : (collision && interior) || here ? Ground::noFloor : Ground::waiting;
        const bool there = s.ground == Ground::there;
        if (there ? s.saidGround : s.saidHeld) return s.ground;
        (there ? s.saidGround : s.saidHeld) = true;
        char line[200];
        std::snprintf(line, sizeof line, "SixM npc: entity=%llu %s (collision=%d interior=%d floor=%d, %.2f m under the post, %llu ms)",
                      (unsigned long long)s.entity, there ? "has the ground under its post" : "is held on its post until the ground is there",
                      collision ? 1 : 0, interior ? 1 : 0, floor.found ? 1 : 0, at.z - floor.ground, (unsigned long long)(now - s.heldFrom));
        logLine(line);
        return s.ground;
    }
    /// The z to stand at on a post: on its floor, or the spot's own height. Never a floor further down.
    float postZ(const Vector3 &at) {
        return npc::postFloor(at.z, [&](float from, float &z) { return probeGround(at, from, z); }).stand;
    }
    /// How far they are from standing on the floor where they are now (within a step of the post's); 0: not known.
    float offFloor(Slot &s, uint64_t now) {
        if (now >= s.standAt) {
            s.standAt = now + 250;
            const NativePose &post = posts_[s.entity].at;
            const Vector3 here{s.pose.x, s.pose.y, post.z};
            const auto floor = npc::postFloor(post.z, [&](float from, float &z) { return probeGround(here, from, z); });
            s.standZ = floor.found ? floor.stand : NAN;
        }
        return std::isfinite(s.standZ) ? s.pose.z - s.standZ : 0.f;
    }
    /// npc::PostHold. A reason to move: a player talks to them; they were hit, fight, run, fall or die; the server gave them
    /// a state; this player shoots, aims or fights within 30 m, or drives within 12 m (a frozen person is a wall to a car).
    /// IN-GAME CHECK: a person let go by the first shot falls as usual.
    void holdPost(Slot &s, const WorldEntityV1 &e, uint64_t now) {
        const Ped p = pedOf(s);
        if (!p.valid()) return;
        if (threat_.at != now) {
            threat_ = {now};
            const Ped player = PLAYER::PLAYER_PED_ID();
            if (returned() && player.valid()) {
                const int index = PLAYER::GET_PLAYER_INDEX();
                threat_.fights = (returned() && yes(PLAYER::IS_PLAYER_FREE_AIMING(index)) && returned()) ||
                                 (yes(PED::IS_PED_SHOOTING(player)) && returned()) || (yes(PED::IS_PED_IN_MELEE_COMBAT(player)) && returned());
                threat_.drives = yes(PED::IS_PED_IN_ANY_VEHICLE(player, FALSE, FALSE, FALSE)) && returned();
            }
        }
        const float near_ = std::hypot(s.pose.x - me_.x, s.pose.y - me_.y, s.pose.z - me_.z);
        const bool lifted = s.hold.lifted();  // let go they hang in the air again: only for what happens to themselves
        const bool reason = e.state != 0 || (!lifted && now < s.attendUntil) || s.keeper.busy() || s.killer.at(now) || (!lifted && threat_.fights && near_ < 30.f) ||
                            (!lifted && threat_.drives && near_ < 12.f) || yes(ENTITY::IS_ENTITY_DEAD(p)) || yes(PED::IS_PED_RAGDOLL(p)) ||
                            yes(TASK::IS_PED_GETTING_UP(p)) || yes(PED::IS_PED_FLEEING(p)) || yes(PED::IS_PED_IN_MELEE_COMBAT(p));
        const NativePose &post = posts_[s.entity].at;
        if (lifted && s.hold.frozen())
            if (const auto heading = s.turn.step(now, s.pose.radians, post.radians)) ENTITY::SET_ENTITY_HEADING(p, *heading);
        // One nobody sees yet is held at the very spot, not where it was made (that can be a metre up).
        const bool exact = s.holdHidden && s.hold.frozen() && now - s.seatAt >= 1000;
        const bool onPost = std::hypot(s.pose.x - post.x, s.pose.y - post.y) <= (exact ? .3f : npc::PostKeeper::awayM) &&
                            std::abs(s.pose.z - (exact ? postZ({post.x, post.y, post.z}) : post.z)) <= (exact ? .2f : 1.5f);
        const npc::PostHold::Stance stance{s.hold.frozen() ? 0.f : offFloor(s, now), s.holdHidden,
                                           nearestPlayer(Vector3{post.x, post.y, post.z}) < .8f};
        switch (s.hold.step(now, reason, onPost, [&] { return groundUnder(s, now); }, stance)) {
        case npc::PostHold::Do::nothing: return;
        case npc::PostHold::Do::trial:
            if (!s.saidTrial) {
                s.saidTrial = true;
                char line[160];
                std::snprintf(line, sizeof line, "SixM npc: entity=%llu no floor found under its post: let go, protected, to see whether it stands",
                              (unsigned long long)s.entity);
                logLine(line);
            }
            ENTITY::FREEZE_ENTITY_POSITION(p, FALSE);
            return;
        case npc::PostHold::Do::release: ENTITY::FREEZE_ENTITY_POSITION(p, FALSE); return;
        case npc::PostHold::Do::seat:
            if (!stance.level() && !s.saidOff) {
                s.saidOff = true;
                const BOOL inAir = ENTITY::IS_ENTITY_IN_AIR(p);
                char line[200];
                std::snprintf(line, sizeof line, "SixM npc: entity=%llu did not come down (z=%.2f, standing is %.2f, in_air=%d): put on the floor of its post",
                              (unsigned long long)s.entity, s.pose.z, s.standZ, returned() ? int(yes(inAir)) : -1);
                logLine(line);
            }
            s.seatAt = now;
            seatOnPost(p, post);
            return;
        case npc::PostHold::Do::freeze: ENTITY::FREEZE_ENTITY_POSITION(p, TRUE); return;
        }
    }
    void seatOnPost(const Ped &p, const NativePose &post) {
        const Vector3 at{post.x, post.y, post.z};
        ENTITY::FREEZE_ENTITY_POSITION(p, TRUE);
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(p, Vector3{at.x, at.y, postZ(at)}, FALSE, FALSE, FALSE, -1.f);
        ENTITY::SET_ENTITY_HEADING(p, post.radians);
    }
    struct Threat { uint64_t at{}; bool fights{}, drives{}; } threat_;
    /// A placed person back to their spot and heading (npc::PostKeeper). True while they walk or turn: no other task then.
    /// At their post not while this game's player stands with them; never in a fight. TASK_GO_TO_COORD_ANY_MEANS walks on
    /// the navigation mesh (VISE's notes know its arguments; the block TASK_FOLLOW_NAV_MESH_TO_COORD takes they do not),
    /// TASK_GO_STRAIGHT_TO_COORD the last steps (its values are one packed block, VISE notes 5.3, called there).
    /// IN-GAME CHECK: both on a resident ped, and TASK_TURN_PED_TO_FACE_COORD.
    bool keepPost(Slot &s, uint64_t now) {
        using Do = npc::PostKeeper::Do;
        const auto it = posts_.find(s.entity);
        if (it == posts_.end() || s.seated || s.bound) return false;
        const NativePose &post = it->second.at;
        const float off = std::hypot(s.pose.x - post.x, s.pose.y - post.y);
        if (s.hold.lifted() && s.hold.frozen() && off <= npc::PostKeeper::awayM) return false;  // let go to turn back they rise again: FrozenTurn
        if (!s.keeper.busy() && off <= npc::PostKeeper::awayM && std::hypot(s.pose.x - me_.x, s.pose.y - me_.y) < 3.f) return false;
        const auto what = s.keeper.step(now, s.pose, post, off > npc::PostKeeper::awayM && unseen(s, post));
        if (what == Do::nothing) return s.keeper.busy();
        if (what == Do::stand) {
            s.task = npc::Task::none;  // stands again
            s.tasked = false;
            return false;
        }
        const Ped p = pedOf(s);
        if (!p.valid()) { s.keeper.interrupted(now); return false; }
        const Ped player = PLAYER::PLAYER_PED_ID();
        const bool fell = std::abs(s.pose.z - post.z) > npc::PostKeeper::levelM && !s.killer.at(now);  // still tumbling: put back too
        if (yes(ENTITY::IS_ENTITY_DEAD(p)) || (!fell && (yes(PED::IS_PED_RAGDOLL(p)) || yes(TASK::IS_PED_GETTING_UP(p)))) ||
            yes(PED::IS_PED_IN_MELEE_COMBAT(p)) || yes(PED::IS_PED_SHOOTING(p)) || yes(PED::IS_PED_FLEEING(p)) ||
            (player.valid() && yes(PED::IS_PED_IN_COMBAT(p, player)))) {
            s.keeper.interrupted(now);
            return false;
        }
        const Vector3 at{post.x, post.y, post.z};
        if (what == Do::place && nearestPlayer(at) < .8f) {  // a player stands on the spot: as soon as they step aside
            s.keeper.interrupted(now);
            return false;
        }
        if (what != Do::place) {
            if (!s.hold.free(now, [&] { return groundUnder(s, now); })) { s.keeper.interrupted(now); return false; }
            ENTITY::FREEZE_ENTITY_POSITION(p, FALSE);
        }
        if (what == Do::place) {
            seatOnPost(p, post);
            s.hold.placed();
            s.task = npc::Task::none;
            s.tasked = false;
            ENTITY::SET_ENTITY_ALPHA(p, 0, FALSE);  // fades in there, once it stands (lifecycle)
            s.faded = s.fading = false;
            s.holdHidden = s.softShow = true;
        } else if (what == Do::walk) {
            TASK::TASK_GO_TO_COORD_ANY_MEANS(p, at, 1.f, Entity{}, FALSE, 0, -1.f);
        } else if (what == Do::straight) {
            struct GoStraight {
                float x, y, z, pad0, blend;
                int32_t timeoutMs;
                uint32_t stopAtEnd;
                float slide, heading;
                uint32_t rest[11];
            } go{post.x, post.y, post.z, 0.f, 1.f, int32_t(npc::PostKeeper::walkMs), 0, 0.f, post.radians, {}};
            static_assert(sizeof(GoStraight) == 0x50 && offsetof(GoStraight, timeoutMs) == 0x14 && offsetof(GoStraight, heading) == 0x20);
            struct Cells { uint64_t a, b; } block[5];  // ViceHook passes at most 16 bytes at a time, one after the other
            static_assert(sizeof block == sizeof go);
            std::memcpy(block, &go, sizeof go);
            vh::invoke<void>(0xB0E190742894A84Bull, p, block[0], block[1], block[2], block[3], block[4]);
        } else {
            TASK::TASK_TURN_PED_TO_FACE_COORD(p, Vector3{post.x - 5.f * std::sin(post.radians), post.y + 5.f * std::cos(post.radians), post.z},
                                              int(npc::PostKeeper::turnMs));
        }
        const bool ok = returned();
        char line[160];
        std::snprintf(line, sizeof line, "SixM npc: entity=%llu %s (%.1f m off) ok=%d", (unsigned long long)s.entity,
                      what == Do::place ? "put back on its place" : what == Do::walk ? "walks back to its place" :
                      what == Do::straight ? "steps back to its place" : "turns back", off, ok ? 1 : 0);
        logLine(line);
        return what != Do::place;
    }
    /// How near the nearest player this game knows is to a point.
    float nearestPlayer(const Vector3 &at) const {
        float best = std::hypot(at.x - me_.x, at.y - me_.y, at.z - me_.z);
        if (players_) players_([&](const Vector3 &q) { best = std::min(best, std::hypot(at.x - q.x, at.y - q.y, at.z - q.z)); });
        return best;
    }
    /// No player would see this person jump to their post: everybody is far from both places, or (of the other players,
    /// whose view is not known, only the distance counts) neither place is on this player's screen.
    bool unseen(const Slot &s, const NativePose &post) const {
        constexpr float seenM = 15.f;
        const Vector3 a{s.pose.x, s.pose.y, s.pose.z}, b{post.x, post.y, post.z};
        if (std::min(nearestPlayer(a), nearestPlayer(b)) > seenM) return true;
        bool others = false;
        if (players_) players_([&](const Vector3 &q) {
            others = others || std::hypot(a.x - q.x, a.y - q.y, a.z - q.z) <= seenM || std::hypot(b.x - q.x, b.y - q.y, b.z - q.z) <= seenM;
        });
        if (others) return false;
        const BOOL here = CAM::IS_SPHERE_VISIBLE(a, 1.f);
        const bool known = returned();
        const BOOL there = CAM::IS_SPHERE_VISIBLE(b, 1.f);
        return known && returned() && !yes(here) && !yes(there);
    }
    std::function<void(const std::function<void(const Vector3 &)> &)> players_;  // the other players' positions (setPlayers)
    /// 0.2.43 police and sites: the task for the slot's intent (owner) and state (every game), given when it changes and
    /// renewed every 5 s for chase / guard / flee. Every native here is a first SixM use: IN-GAME CHECK (arguments as in
    /// GTA V where the SDK names them; the SDK's argument types are generic).
    void applyTask(Slot &s, const WorldEntityV1 &e, uint64_t now) {
        if (poseOfState(e.state) == NpcPose::none) endPose(s.entity, s.ped);
        if (now < s.limpUntil) return;
        const auto want = npc::taskFor(s.role, s.intent, e.state);
        if (s.task == npc::Task::flee && want != npc::Task::flee && s.ped.valid()) fleeing(s.ped, false);
        if (placed(s)) {
            holdPost(s, e, now);
            if (!s.hold.firm() && want != npc::Task::dead) return;  // no task lets them fall
        }
        if (s.attendUntil) {
            const bool calm = want == npc::Task::wander || want == npc::Task::wanderArea || want == npc::Task::stand ||
                              want == npc::Task::guard || want == npc::Task::scenario;
            if (calm && now < s.attendUntil) return;
            s.attendUntil = 0;
            s.keeper.interrupted(now);
            s.task = npc::Task::none;  // its own task is given again
            s.tasked = false;
            s.walk = {};
        }
        if (want == npc::Task::wander) {
            wander(s, now);
            return;
        }
        s.walk = {};
        if ((want == npc::Task::stand || want == npc::Task::scenario) && keepPost(s, now)) return;
        const bool renew = npc::repeatTask(want, s.tasked, now - s.taskedAt);
        if (want == s.task && !renew) return;
        const Ped p = pedOf(s);
        if (!p.valid()) return;
        const Vector3 here{e.x, e.y, e.z};
        bool ok = true;
        const bool stands = placed(s) && (want == npc::Task::stand || want == npc::Task::scenario);  // holdPost froze them or not
        if (want != npc::Task::none && want != npc::Task::dead && !stands) ENTITY::FREEZE_ENTITY_POSITION(p, FALSE);
        switch (want) {
        case npc::Task::chase: {
            // The officer's target is this game's own player: police are owned by their wanted player's game.
            const Ped player = PLAYER::PLAYER_PED_ID();
            if (!returned() || !player.valid()) return;
            if (s.seated) {  // riding in its police car (its driver chases): out only when the player is close
                const Vector3 pp = ENTITY::GET_ENTITY_COORDS(player, TRUE);
                if (!returned() || std::hypot(pp.x - e.x, pp.y - e.y, pp.z - e.z) > rideUntilM) { s.taskedAt = now; return; }
                s.seated = false;
            }
            PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(p, FALSE);
            TASK::TASK_ARREST_PED(p, player);  // IN-GAME CHECK: an arrest chase on foot
            ok = returned();
            if (!ok) {
                TASK::TASK_COMBAT_PED(p, player, Hash{}, 0, 16, 0);  // IN-GAME CHECK: arguments (flags 0, 16 as GTA V)
                ok = returned();
            }
            break;
        }
        case npc::Task::stand: TASK::TASK_STAND_STILL(p, -1); ok = returned(); break;
        case npc::Task::guard: TASK::TASK_GUARD_CURRENT_POSITION(p, 10.f, 10.f, TRUE); ok = returned(); break;
        case npc::Task::wanderArea: TASK::TASK_WANDER_IN_AREA(p, here, float(e.arg ? e.arg : 10), 2.f, 6.f, FALSE); ok = returned(); break;
        case npc::Task::scenario:
            // No scenario task in this SDK's native table: stands where placed (IN-GAME CHECK for a scenario native).
            if (!saidNoScenario_) { saidNoScenario_ = true; logLine("SixM npc: no scenario task in this build; scenario NPCs stand"); }
            TASK::TASK_STAND_STILL(p, -1); ok = returned();
            break;
        case npc::Task::handsUp:
        case npc::Task::cower:  // the pose itself is a clip (npc_pose.hpp, stepPoses): the game's own tasks show nothing or not on everybody
            deaf(s, p);
            held_[s.entity].set(poseNatives_, p, poseOfState(e.state));
            break;
        case npc::Task::flee: {
            const Ped player = PLAYER::PLAYER_PED_ID();
            // 0.2.49: they ran a few steps, then turned round and shot. Deaf to what happens, never a fight, empty hands.
            deaf(s, p);
            fleeing(p, true);
            TASK::TASK_FLEE_PED(p, player, 100, -1);  // flee 100 m from this game's player
            ok = returned();
            break;
        }
        case npc::Task::dead:
            s.exposed = false;  // a later exposure timeout must never refill a corpse
            ENTITY::SET_ENTITY_INVINCIBLE(p, FALSE);
            ENTITY::SET_ENTITY_HEALTH(p, 0, Entity{}, FALSE, FALSE);  // IN-GAME CHECK: dies where it is, on every screen
            ok = returned();
            break;
        case npc::Task::none:
            if (s.task != npc::Task::none) TASK::CLEAR_PED_TASKS(p, FALSE, FALSE);  // back to following (a copy) after a state ends
            break;
        case npc::Task::wander: break;
        case npc::Task::engine: break;  // shared world v1: the owner's own engine runs the fight (nothing given)
        case npc::Task::ragdoll:
        case npc::Task::down: {
            // Shared world v1: a copy knocked over / wounded where its owner's engine put it. IN-GAME CHECK: on a
            // resident ped. GTA V's SET_PED_TO_RAGDOLL is not in 1.0.2.1; its type 0 is the kind "relax" here (scripted_anim.hpp).
            const int ms = npc::bodyHoldMs(want);
            ENTITY::FREEZE_ENTITY_POSITION(p, FALSE);
            anim::RagdollParams fall;
            fall.minMs = fall.maxMs = ms;
            const BOOL accepted = vh::invoke<BOOL>(kRagdoll, p, reinterpret_cast<Any>(&fall));
            ok = returned() && yes(accepted);
            if (!ok && !saidRagdoll_) { saidRagdoll_ = true; logLine("SixM npc: _REQUEST_RAGDOLL_FOR_PED refused or unavailable; knocked-over copies stand"); }
            break;
        }
        }
        char line[200];
        std::snprintf(line, sizeof line, "SixM npc task entity=%llu kind=%u role=%s task=%u state=%u ok=%d", (unsigned long long)s.entity,
                      unsigned(s.kind), roleName(s.role), unsigned(want), unsigned(e.state), ok ? 1 : 0);
        if (want != s.task) logLine(line);
        s.task = want, s.taskedAt = now, s.state = e.state;
        s.tasked = ok;
    }
    // ---- poses the server holds somebody in (0.2.49, npc_pose.hpp) ---------------------------------------------------
    ScriptedAnimNatives poseNatives_;
    std::map<uint64_t, PoseHold<ScriptedAnimNatives>> held_;
    static void deaf(Slot &s, const Ped &p) {
        PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(p, TRUE);
        s.hearing = false;
    }
    static void fleeing(const Ped &p, bool on) {
        PED::SET_PED_COMBAT_ATTRIBUTES(p, 8, on ? TRUE : FALSE);  // Combat__Attribute AlwaysFlee
        PED::SET_PED_COMBAT_ATTRIBUTES(p, 7, FALSE);              // AlwaysFight
        if (on) WEAPON::SET_CURRENT_PED_WEAPON(p, WEAPON::_GET_DEFAULT_UNARMED_WEAPON_HASH(p), TRUE, 0, FALSE, FALSE, 0);
    }
    void endPose(uint64_t entity, const Ped &p) {
        const auto it = held_.find(entity);
        if (it == held_.end()) return;
        it->second.set(poseNatives_, p, NpcPose::none);
        held_.erase(it);
    }
    /// Once a pass, after every slot: the clips go on, and stop with a person who went away.
    void stepPoses(uint64_t now) {
        for (auto it = held_.begin(); it != held_.end();) {
            Slot *s = slotOf(it->first);
            if (!s || !s->live || !s->ped.valid()) {
                it->second.set(poseNatives_, s ? s->ped : Ped{}, NpcPose::none);
                it = held_.erase(it);
                continue;
            }
            const bool gaveUp = it->second.failed();
            const bool shown = it->second.step(poseNatives_, s->ped, now);
            const bool hands = it->second.pose() == NpcPose::handsUp;
            if (shown || (!gaveUp && it->second.failed())) {
                char line[160];
                std::snprintf(line, sizeof line, "SixM npc pose entity=%llu %s %s", (unsigned long long)it->first, hands ? "hands_up" : "cower",
                              shown ? "seen playing" : "clip refused: the game's own task instead");
                logLine(line);
                if (!shown) {
                    if (hands) TASK::TASK_HANDS_UP(s->ped, -1, Ped{}, -1, 0);
                    else TASK::TASK_COWER(s->ped, -1, Ped{}, 0);
                    (void)returned();
                }
            }
            ++it;
        }
    }
    // ---- Shared world v1 ------------------------------------------------------------------------------------------
    static bool yes(BOOL v) { return (uint32_t(v) & 0xFF) != 0; }
    Slot *slotOf(uint64_t entity) {
        for (auto &s : slots_)
            if (s.entity == entity) return &s;
        return nullptr;
    }
    /// This game's own adopted clerks: an owner entry of kind 9 binds to the native ped adopted for its site (`arg`).
    /// The entry gone (the robbery ended, the server let it go): the slot goes, the ped stays the game's.
    void bindClerks(uint64_t now) {
        for (auto &s : slots_)
            if (s.bound && s.entity && (!entry(s.entity) || !npc::bound(*entry(s.entity)))) {
                logLine("SixM npc clerk released (the server no longer shares it)");
                for (auto it = adoptedNative_.begin(); it != adoptedNative_.end();) {
                    if (it->second != s.ped) { ++it; continue; }
                    releaseNative(it->second);
                    it = adoptedNative_.erase(it);
                }
                s.entity = 0;
            }
        if (!usable_) return;
        for (unsigned i = 0; i < record_.count && i < WorldEntitiesV1::capacity; ++i) {
            const auto &e = record_.entries[i];
            if (!npc::bound(e) || slotOf(e.entity)) continue;
            const auto it = adoptedNative_.find(e.arg);
            if (it == adoptedNative_.end() || !ENTITY::DOES_ENTITY_EXIST(it->second) || !returned()) continue;
            Slot s{};
            s.entity = e.entity; s.model = e.model; s.grant = e.grant; s.generation = e.generation; s.look = e.look;
            s.kind = e.kind; s.role = WorldEntityV1::roleOwner; s.intent = WorldEntityV1::intentNone;
            s.bound = s.submitted = s.live = s.tasked = true;
            s.ped = it->second;
            s.reservedAt = s.submittedAt = now;
            s.task = npc::Task::engine;
            slots_.push_back(s);
            char line[160];
            std::snprintf(line, sizeof line, "SixM npc clerk entity=%llu site=%08X: this game's own clerk, shared with everyone",
                          (unsigned long long)e.entity, unsigned(e.arg));
            logLine(line);
        }
    }
    /// The robbery host: the local player's robbing flag rose at `site` (true) or fell / the player left it (false).
    void robbing(uint32_t site, bool on, uint64_t now) {
        if (!site) return;
        if (!on) {
            const auto it = adoptedNative_.find(site);
            if (it == adoptedNative_.end()) return;
            for (auto &s : slots_)
                if (s.bound && s.ped == it->second) {
                    NpcEventV1 e{};
                    e.type = NpcEventV1::release;
                    e.entity = s.entity;
                    push(e);
                    s.entity = 0;
                }
            std::erase_if(slots_, [](const Slot &s) { return s.bound && !s.entity; });
            releaseNative(it->second);  // leave fix (audit #27): no longer SixM's mission entity
            adoptedNative_.erase(it);
            return;
        }
        if (!clerksOn() || adoptedNative_.count(site)) return;
        const Ped player = PLAYER::PLAYER_PED_ID();
        if (!returned() || !player.valid()) return;
        const Vector3 me = ENTITY::GET_ENTITY_COORDS(player, FALSE);
        if (!returned()) return;
        Entity aimed{};
        const int index = PLAYER::GET_PLAYER_INDEX();
        if (returned()) {
            if (!(PLAYER::GET_ENTITY_PLAYER_IS_FREE_AIMING_AT(index, reinterpret_cast<Any>(&aimed)) && returned() && aimed.valid())) {
                aimed = Entity{};
                if (!(PLAYER::GET_PLAYER_TARGET_ENTITY(index, reinterpret_cast<Any>(&aimed)) && returned())) aimed = Entity{};
            }
        }
        std::vector<Ped> around;
        (void)ReplicaPeds::nearbyPeds(player, around);
        if (aimed.valid() && std::find(around.begin(), around.end(), Ped(aimed)) == around.end()) around.push_back(Ped(aimed));
        std::vector<fight::ClerkCandidate> list;
        for (std::size_t k = 0; k < around.size() && k < 64; ++k) {
            const Ped p = around[k];
            if (!p.valid() || p == player || !ENTITY::DOES_ENTITY_EXIST(p) || !returned()) continue;
            const Vector3 q = ENTITY::GET_ENTITY_COORDS(p, FALSE);
            if (!returned()) continue;
            fight::ClerkCandidate c{k + 1, std::hypot(q.x - me.x, q.y - me.y, q.z - me.z), p == Ped(aimed), false, false, false};
            if (!yes(PED::IS_PED_HUMAN(p)) || !returned() || yes(PED::IS_PED_A_PLAYER(p)) || !returned()) continue;
            if (yes(vh::invoke<BOOL>(kIsMission, p)) || !returned()) continue;
            c.human = true;
            c.ours = ReplicaPeds::ownedHere(p) || slotOfPed(p);
            list.push_back(c);
        }
        const auto pick = fight::pickClerk(list);
        if (!pick) { logLine("SixM npc clerk: no clerk found near the robbery (nothing adopted)"); return; }
        const Ped clerk = around[pick - 1];
        const auto model = vh::invoke<uint64_t>(kModelOf, clerk);
        if (!returned() || !model) return;
        const Vector3 q = ENTITY::GET_ENTITY_COORDS(clerk, FALSE);
        if (!returned() || !std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z)) return;
        const float heading = ENTITY::GET_ENTITY_HEADING(clerk);
        if (!returned() || !std::isfinite(heading)) return;
        // A failed read must never strand a local actor as a mission entity.
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(clerk, TRUE, FALSE);
        if (!returned()) return;
        adoptedNative_[site] = clerk;
        NpcEventV1 e{};
        e.type = NpcEventV1::adopt;
        e.other = site;
        e.model = model;
        e.x = q.x, e.y = q.y, e.z = q.z, e.heading = heading;
        push(e);
        char line[160];
        std::snprintf(line, sizeof line, "SixM npc clerk adopted site=%08X model=%016llX (outfit: the game's own)", unsigned(site),
                      (unsigned long long)model);
        logLine(line);
        (void)now;
    }
    /// Owner's live test fix (invisible NPCs): a server NPC this game shows is never meant hidden; one the game says is
    /// hidden (alpha below 255 or not visible) is made visible again and logged once (VisibilityWatch, every 500 ms each).
    void watchVisible(uint64_t now) {
        for (auto &s : slots_) {
            if (!s.live || !s.ped.valid() || s.holdHidden) continue;
            const VisibilityWatch::Key k{s.ped.a, s.ped.b};
            if (!visibility_.due(k, now)) continue;
            const int alpha = ENTITY::GET_ENTITY_ALPHA(s.ped);
            if (!returned()) continue;
            const BOOL visible = ENTITY::IS_ENTITY_VISIBLE(s.ped);
            if (!returned()) continue;
            const auto v = visibility_.observe(k, alpha < 255 || !yes(visible), s.fading || s.dressHeld || s.gaitHeld || s.unseen, npc::lingerUnseenMs + npcDressHoldMs + npc::fadeInMs + 1500, now);
            if (!v.unhide) continue;
            ENTITY::RESET_ENTITY_ALPHA(s.ped);
            ENTITY::SET_ENTITY_VISIBLE(s.ped, TRUE);
            s.fading = false, s.faded = true;
            if (v.log) {
                char line[200];
                std::snprintf(line, sizeof line, "SixM npc unhidden entity=%llu role=%s alpha=%d visible=%d (%s, %llu ms)",
                              (unsigned long long)s.entity, roleName(s.role), alpha, int(yes(visible)), VisibilityWatch::text(v.why),
                              (unsigned long long)v.hiddenMs);
                logLine(line);
            }
        }
        visibility_.forget(now);
    }
    void restoreHidden() {
        for (const auto &h : hidden_)
            if (ENTITY::DOES_ENTITY_EXIST(h.ped) && returned()) {
                ENTITY::SET_ENTITY_VISIBLE(h.ped, TRUE);
                ENTITY::SET_ENTITY_COLLISION(h.ped, TRUE, TRUE, FALSE);
            }
        hidden_.clear();
    }
    bool slotOfPed(const Ped &p) const {
        for (const auto &s : slots_)
            if (s.ped.valid() && s.ped == p) return true;
        return false;
    }
    bool clerkShown(const WorldEntityV1 &e) {
        if (!clerksOn() || e.kind != npc::kindAdoptedPed || e.role != WorldEntityV1::roleReplica || !e.model || !e.arg) return false;
        const auto *s = slotOf(e.entity);
        return s && s->live && !s->bound && s->ped.valid() && s->generation == e.generation && s->model == e.model &&
               s->faded && !s->leavingFrom && yes(ENTITY::IS_ENTITY_VISIBLE(s->ped)) && returned() &&
               ENTITY::GET_ENTITY_ALPHA(s->ped) > 0 && returned();
    }
    // A customer, a scripted encounter or a clerk who has stepped out of a
    // scenario must keep their own visible body. Fail open on uncertain reads.
    bool matchingClerk(const Ped &p, const WorldEntityV1 &e, float &distance) {
        if (!p.valid() || slotOfPed(p) || !ENTITY::DOES_ENTITY_EXIST(p) || !returned()) return false;
        const Vector3 q = ENTITY::GET_ENTITY_COORDS(p, FALSE);
        if (!returned()) return false;
        distance = std::hypot(q.x - e.x, q.y - e.y, q.z - e.z);
        if (!(distance <= fight::hideReach) || vh::invoke<uint64_t>(kModelOf, p) != e.model || !returned()) return false;
        if (!yes(PED::IS_PED_HUMAN(p)) || !returned() || yes(PED::IS_PED_A_PLAYER(p)) || !returned() ||
            ReplicaPeds::ownedHere(p) || !yes(PED::IS_PED_USING_ANY_SCENARIO(p, FALSE)) || !returned()) return false;
        const BOOL mission = vh::invoke<BOOL>(kIsMission, p);
        if (!returned() || yes(mission)) return false;
        const auto site = vh::invoke<Hash>(kNearestSite, Vector3{q.x, q.y, q.z}, ambient::siteReachM, FALSE, FALSE);
        return returned() && uint32_t(site) == e.arg;
    }
    /// Other games' adopted clerks: the store's own clerk here hides under the copy (invisible, no collision) while it
    /// is shared, and comes back when the copy goes.
    void hideClerks(const Ped &player, uint64_t now) {
        for (auto it = hidden_.begin(); it != hidden_.end();) {
            const auto *e = entry(it->entity);
            float distance{};
            if (e && clerksOn() && e->kind == npc::kindAdoptedPed && e->role == WorldEntityV1::roleReplica &&
                (now < nextHideAt_ || (clerkShown(*e) && matchingClerk(it->ped, *e, distance)))) { ++it; continue; }
            if (ENTITY::DOES_ENTITY_EXIST(it->ped) && returned()) {
                ENTITY::SET_ENTITY_VISIBLE(it->ped, TRUE);
                ENTITY::SET_ENTITY_COLLISION(it->ped, TRUE, TRUE, FALSE);
            }
            logLine("SixM npc clerk: the local clerk is back");
            it = hidden_.erase(it);
        }
        if (now < nextHideAt_ || !usable_ || !clerksOn()) return;
        nextHideAt_ = now + 1000;
        std::vector<Ped> around;
        bool listed = false;
        for (unsigned i = 0; i < record_.count && i < WorldEntitiesV1::capacity; ++i) {
            const auto &e = record_.entries[i];
            if (!clerkShown(e)) continue;
            if (std::any_of(hidden_.begin(), hidden_.end(), [&](const Hidden &h) { return h.entity == e.entity; })) continue;
            if (!listed) { listed = true; (void)ReplicaPeds::nearbyPeds(player, around); }
            std::vector<fight::LocalPed> list;
            for (std::size_t k = 0; k < around.size() && k < 64; ++k) {
                const Ped p = around[k];
                float distance{};
                if (p == player || !matchingClerk(p, e, distance) || !yes(ENTITY::IS_ENTITY_VISIBLE(p)) || !returned()) continue;
                list.push_back({k + 1, distance, true, true, false, false});
            }
            const auto pick = fight::pickHidden(list);
            if (!pick) continue;  // looked at again in a second (the clerk may not be streamed in yet)
            const Ped p = around[pick - 1];
            ENTITY::SET_ENTITY_VISIBLE(p, FALSE);  // IN-GAME CHECK: the engine's robbery keeps running on it, unseen
            ENTITY::SET_ENTITY_COLLISION(p, FALSE, FALSE, FALSE);
            hidden_.push_back({e.entity, p});
            char line[160];
            std::snprintf(line, sizeof line, "SixM npc clerk: the local clerk hides under entity=%llu (site %08X)",
                          (unsigned long long)e.entity, unsigned(e.arg));
            logLine(line);
        }
    }
    /// This player hurt them. A bump with the car is no reason to sell nothing for a minute.
    static void beaten(Slot &s, const Ped &player, uint64_t now) {
        s.hurtAt = now;
        if (!yes(PED::IS_PED_IN_ANY_VEHICLE(player, FALSE, FALSE, FALSE)) && returned()) s.beatenAt = now;
    }
    /// Owned NPCs in a fight: forwarded hits applied, the engine's ragdoll / down / dead reported (with the killer).
    void ownedFights(const Ped &player, uint64_t now) {
        inbox_.take(combat_, record_.epoch, [&](const NpcHitV1 &h) {
            Slot *s = slotOf(h.entity);
            if (!s || s->role != WorldEntityV1::roleOwner || !s->ped.valid()) return;
            // 0.2.43 final review #4: the weapon hash came from another player's game through the server. The game
            // only gets one that IS_WEAPON_VALID (0xA30CCB4C6C838EE9, u32 -> bool, VISE natives-verified) knows; any
            // other (and a hit without a weapon) goes as the game's unarmed weapon, else 0. APPLY_DAMAGE_TO_PED
            // (0x29C0E72B968EA831) as VISE natives-verified-1.0.2.1 reads it from the binary: (ped 16B, i32 damage,
            // i32 flags, instigator 16B, bool, u32 weapon), the SDK's declaration. IN-GAME CHECK: the damage lands; if
            // the native does not return, the health is lowered directly.
            const std::uint32_t weapon = hitWeapon_.pick(h.weapon, [](std::uint32_t w) {
                const bool v = yes(WEAPON::IS_WEAPON_VALID(Hash(w)));
                return returned() && v;
            });
            if (weapon != h.weapon && h.weapon && h.weapon != fight::HitWeapon::unarmed && !saidWeapon_) {
                saidWeapon_ = true;
                char line[160];
                std::snprintf(line, sizeof line, "SixM npc hit: weapon %08X is not one this game knows: applied as %08X (logged once)",
                              unsigned(h.weapon), unsigned(weapon));
                logLine(line);
            }
            PED::APPLY_DAMAGE_TO_PED(s->ped, std::max(1, h.damage), 0, Entity{}, FALSE, Hash(weapon));
            bool ok = returned();
            if (!ok) {
                const int hp = ENTITY::GET_ENTITY_HEALTH(s->ped);
                if (returned()) {
                    ENTITY::SET_ENTITY_HEALTH(s->ped, std::max(0, hp - h.damage), Entity{}, FALSE, FALSE);
                    ok = returned();
                }
            }
            s->killer.damaged(h.attacker, now);
            s->hurtAt = now;
            if (!saidApply_ || !ok) {
                saidApply_ = true;
                char line[180];
                std::snprintf(line, sizeof line, "SixM npc hit applied entity=%llu damage=%d from=%llu ok=%d", (unsigned long long)h.entity,
                              int(h.damage), (unsigned long long)h.attacker, ok ? 1 : 0);
                logLine(line);
            }
        });
        for (auto &s : slots_) {
            if (s.role != WorldEntityV1::roleOwner || !s.live || !s.ped.valid()) continue;
            if (!s.bound && s.policy != 2) continue;  // protected (combat off): nothing happens to it
            if (yes(ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY(s.ped, player, TRUE, FALSE)) && returned()) {
                ENTITY::CLEAR_ENTITY_LAST_DAMAGE_ENTITY(s.ped);
                s.killer.damaged(combat_.self, now);
                beaten(s, player, now);
            }
            const int hp = ENTITY::GET_ENTITY_HEALTH(s.ped);
            const bool hpOk = returned();
            const int maxHp = ENTITY::GET_ENTITY_MAX_HEALTH(s.ped, FALSE);
            const bool maxOk = returned();
            const bool dead = yes(ENTITY::IS_ENTITY_DEAD(s.ped));
            const bool deadOk = returned();
            const bool ragdoll = yes(PED::IS_PED_RAGDOLL(s.ped));
            const bool ragdollOk = returned();
            uint8_t st = fight::stateOf(hpOk ? hp : -1, maxOk ? maxHp : -1, deadOk && dead, ragdollOk && ragdoll);
            if (s.bound && st == 0 && yes(PED::IS_PED_FLEEING(s.ped)) && returned()) st = 3;  // the engine's clerk runs
            if (!s.bound && !combatOn()) continue;
            const auto *owner = entry(s.entity);
            if (!owner || owner->role != WorldEntityV1::roleOwner || owner->generation != s.generation || owner->grant != s.grant) continue;
            const int report = s.body.due(s.grant, owner->state, st, now, st != 0 || (hpOk && maxOk && deadOk && ragdollOk));
            if (report < 0) continue;
            const Vector3 q = ENTITY::GET_ENTITY_COORDS(s.ped, FALSE);
            if (!returned() || !std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z)) continue;
            NpcEventV1 e{};
            e.type = NpcEventV1::body;
            e.entity = s.entity;
            e.grant = s.grant;
            e.state = uint8_t(report);
            e.other = report == 4 ? s.killer.at(now) : 0;
            e.x = q.x, e.y = q.y, e.z = q.z;
            e.heading = ENTITY::GET_ENTITY_HEADING(s.ped);
            if (!returned() || !std::isfinite(e.heading)) continue;
            push(e);
            s.body.queued(now);
            char line[180];
            std::snprintf(line, sizeof line, "SixM npc body entity=%llu state=%d killer=%llu", (unsigned long long)s.entity, report,
                          (unsigned long long)e.other);
            logLine(line);
        }
    }
    /// The local player against NPC copies: aiming at one or shooting / swinging at it engages it (the server hands it to
    /// this game); while the player is armed or fighting, the copies in reach take its hits on this game only (not
    /// invincible, health refilled), each landed hit is reported (npc-hit); 1.5 s later they are protected again.
    void replicaFights(const Ped &player, uint64_t now) {
        const int index = PLAYER::GET_PLAYER_INDEX();
        const bool indexOk = returned();
        const bool aiming = indexOk && yes(PLAYER::IS_PLAYER_FREE_AIMING(index)) && returned();
        const bool shooting = yes(PED::IS_PED_SHOOTING(player)) && returned();
        if (shooting) lastShotMs_ = now;
        const bool melee = yes(PED::IS_PED_IN_MELEE_COMBAT(player)) && returned();
        const bool armed = yes(WEAPON::IS_PED_ARMED(player, 6)) && returned();
        Entity aimed{};
        if (indexOk && !(PLAYER::GET_ENTITY_PLAYER_IS_FREE_AIMING_AT(index, reinterpret_cast<Any>(&aimed)) && returned() && aimed.valid()))
            aimed = Entity{};
        const Vector3 me = ENTITY::GET_ENTITY_COORDS(player, FALSE);
        if (!returned()) return;
        alignas(16) uint64_t current[2] = {};
        uint32_t weapon = 0;
        if (shooting || melee || aiming) {
            vh::invoke<uint64_t>(0x465FE2ABC5781BB4ull, player, current, 0, FALSE);  // GET_CURRENT_PED_WEAPON(ped, Hash*, int, bool)
            if (returned()) weapon = uint32_t(current[0]);
        }
        for (auto &s : slots_) {
            if (s.role != WorldEntityV1::roleReplica || !s.live || !s.ped.valid()) continue;
            const auto *e = entry(s.entity);
            if (!e || e->state == 4) continue;
            if (aimed.valid() && Ped(aimed) == s.ped && engage_.allow(s.entity, now)) {
                NpcEventV1 ev{};
                ev.type = NpcEventV1::engage;
                ev.entity = s.entity;
                ev.reason = shooting ? NpcEventV1::reasonShot : NpcEventV1::reasonAim;
                push(ev);
            }
            const Vector3 q = ENTITY::GET_ENTITY_COORDS(s.ped, FALSE);
            if (!returned()) continue;
            const float d = std::hypot(q.x - me.x, q.y - me.y, q.z - me.z);
            const bool inReach = ((armed || aiming || shooting || now - lastShotMs_ < 500) && d <= kFirearmReach) || (melee && d <= kMeleeReach);
            if (inReach) {
                if (!s.exposed) {
                    s.maxBeforeExposure = ENTITY::GET_ENTITY_MAX_HEALTH(s.ped, FALSE);
                    if (!returned() || s.maxBeforeExposure <= 0) continue;
                    s.healthBeforeExposure = ENTITY::GET_ENTITY_HEALTH(s.ped);
                    if (!returned() || s.healthBeforeExposure <= 0) continue;
                    s.exposed = true;
                    ENTITY::SET_ENTITY_INVINCIBLE(s.ped, FALSE);
                    ENTITY::SET_ENTITY_MAX_HEALTH(s.ped, kExposedHealth);
                    ENTITY::SET_ENTITY_HEALTH(s.ped, kExposedHealth, Entity{}, FALSE, FALSE);
                }
                s.exposedAt = now;
            }
            if (!s.exposed) continue;
            if (yes(ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY(s.ped, player, TRUE, FALSE)) && returned()) {
                ENTITY::CLEAR_ENTITY_LAST_DAMAGE_ENTITY(s.ped);
                ENTITY::SET_ENTITY_HEALTH(s.ped, kExposedHealth, Entity{}, FALSE, FALSE);
                beaten(s, player, now);
                const bool swing = melee && d <= kMeleeReach && now - lastShotMs_ > 250;
                if (engage_.allow(s.entity, now)) {
                    NpcEventV1 ev{};
                    ev.type = NpcEventV1::engage;
                    ev.entity = s.entity;
                    ev.reason = swing ? NpcEventV1::reasonMelee : NpcEventV1::reasonShot;
                    push(ev);
                }
                NpcEventV1 hit{};
                hit.type = NpcEventV1::hit;
                hit.entity = s.entity;
                hit.weapon = weapon;
                hit.hits = 1;
                hit.melee = swing ? 1 : 0;
                push(hit);
                if (!saidHits_) { saidHits_ = true; logLine("SixM npc: the player's first hit on an NPC copy (reported to the server)"); }
            } else if (now - s.exposedAt > 1500) {
                endExposure(s);
            }
        }
    }
    /// Every frame while there is something to do: the combat record in, the fights, the hidden clerks, the events out.
    void v1Frame(uint64_t now) {
        const auto pid = GetCurrentProcessId();
        NpcCombatV1 c{};
        const bool read = usable_ && combatIn_.read(pid, c);
        if (read && c.valid() && c.epoch == record_.epoch) {
            combat_ = c;
            combatGrace_.good(now);
            combatUsable_ = true;
        } else if (usable_ && !read && combatGrace_.held(now) && combat_.valid() && combat_.epoch == record_.epoch) {
            combatUsable_ = true;  // r3 review fix 3: the client is writing it now: the last good record serves
        } else {
            combatUsable_ = false;
            if (!usable_) combat_ = {}, combatGrace_.reset();
        }
        if (combatUsable_) {
            const Ped player = PLAYER::PLAYER_PED_ID();
            if (returned() && player.valid()) {
                ownedFights(player, now);
                if (combatOn()) replicaFights(player, now);
                if (clerksOn() || !hidden_.empty()) hideClerks(player, now);
            }
        }
        // Owner's live test audit: a clerk hidden under another game's copy is only kept hidden while the combat record
        // says so; without it (stale, the client gone) nothing would ever show it again.
        // r3 review fix 3: only once it has been gone for RecordGrace::graceMs (one failed read is the client writing).
        if (!combatUsable_ && !hidden_.empty() && !combatGrace_.held(now)) {
            restoreHidden();
            unsigned skipped = 0;
            if (goneLog_.due(now, skipped)) {
                char line[160];
                std::snprintf(line, sizeof line, "SixM npc clerk: the combat record is gone: the local clerks are back (%u more since the last line)",
                              skipped);
                logLine(line);
            }
        }
        if (ringDirty_) {
            if (!ring_.record.run) ring_.record.run = (uint64_t(GetCurrentProcessId()) << 32) ^ GetTickCount64();
            ringDirty_ = !eventsOut_.write(pid, ring_.record);
        }
    }
    void lifecycle(const CharacterCapture &capture, uint64_t now) {
        // ViceHook's live NPCs: live, lost, timed out.
        for (auto &s : slots_) {
            if (!s.ticket) continue;
            const auto st = state_ ? uint32_t(state_(s.ticket)) : uint32_t(ResidentPedState::owned);
            if (s.submitted && residentPedLost(st)) { fail(s, s.live ? "lost" : "creation failed"); continue; }
            if (!s.live && now - s.reservedAt > createTimeoutMs) { fail(s, "creation timeout"); continue; }
            if (s.submitted && !s.live && st == uint32_t(ResidentPedState::owned)) {
                s.live = true;
                stats_line_.spawned(now - s.submittedAt);
                char line[200];
                std::snprintf(line, sizeof line, "SixM npc %s entity=%llu model=%016llX outfit=%u ticket=%llu", roleName(s.role),
                              (unsigned long long)s.entity, (unsigned long long)s.model, s.look, (unsigned long long)s.ticket);
                logLine(line);
            }
            if (s.live && !s.ped.valid()) pedOf(s);
            if (s.live && s.ped.valid() && !s.bound) {
                if (s.leavingFrom) fadeOut(s, now);
                else if (!s.faded && !s.fading && placed(s) && !s.hold.settled(now, offFloor(s, now))) {
                    ENTITY::SET_ENTITY_ALPHA(s.ped, 0, FALSE);  // held on its post in the air: seen once it stands
                    s.holdHidden = s.softShow = true;
                }
                else if (s.holdHidden = false; !s.softShow && !s.faded && !s.seated && !curtainHeldNow() && fight::showForInteraction(distanceOf(s))) {
                    ENTITY::SET_ENTITY_VISIBLE(s.ped, TRUE);
                    const bool visible = returned();
                    ENTITY::RESET_ENTITY_ALPHA(s.ped);
                    s.faded = returned() && visible;
                    s.fading = s.dressHeld = s.gaitHeld = s.unseen = false;
                }
                else if (!holdForDress(s, now)) {
                    const auto *e = entry(s.entity);
                    s.gaitHeld = !s.faded && !s.fading && s.role == WorldEntityV1::roleReplica && !s.seated &&
                        e && npc::follows(e->state) && std::hypot(e->vx, e->vy) > PedFollow::moveEnter &&
                        s.firstGait.wait(now, [&] {
                            return (yes(TASK::IS_PED_WALKING(s.ped)) && returned()) ||
                                   (yes(TASK::IS_PED_RUNNING(s.ped)) && returned()) ||
                                   (yes(TASK::IS_PED_SPRINTING(s.ped)) && returned());
                        });
                    s.unseen = !s.gaitHeld && lingers(s, now);
                    if (s.gaitHeld || s.unseen) ENTITY::SET_ENTITY_ALPHA(s.ped, 0, FALSE);
                    else {
                        if (s.firstGait.timedOut && !s.fading && !s.faded) ++window_.startupTimeout;
                        fadeIn(s, now);
                    }
                }
            }
            if (s.live && s.ped.valid())
                if (const auto *e = entry(s.entity)) {
                    applyPolicy(s);
                    seat(s, *e);
                    applyTask(s, *e, now);
                }
        }
        std::erase_if(slots_, [](const Slot &s) { return !s.entity; });
        stepPoses(now);
        std::erase_if(failed_, [&](const Failed &f) { return now >= f.until; });
        // The plan: releases, then creations nearest first.
        WorldEntitiesV1 wanted = record_;
        if (!usable_) wanted.count = 0;
        for (unsigned i = 0; i < wanted.count; ++i)
            for (const auto &f : failed_)
                if (wanted.entries[i].entity == f.entity) wanted.entries[i].kind = 0;  // not again for a second
        std::vector<npc::Held> held;
        for (const auto &s : slots_)
            if (!s.bound) held.push_back({s.entity, s.generation, s.role, s.model, s.look, !s.live, s.leavingFrom != 0});
        npc::Budget b{};
        if (ambientPressure.holding(now))
            ambientPressure.deferNew(wanted, held, AmbientPressure::background);
        waitForUnseen(wanted, held, now);
        b.maxInFlight = limits_.inFlight;  // 0.2.43 world-sync fix: ViceHook's own limits (ViceHook.remotepeds)
        b.maxLive = limits_.maxLive;
        if (dressed_) {
            b.dressOpen = npc::Budget::dressQueueLimit;
            for (const auto &s : slots_)
                if (!s.bound && !s.leavingFrom && (!s.live || s.dressHeld) &&
                    s.look != 0xFFFFFFFFu && b.dressOpen && creatorOutfitAt(s.model, s.look)) --b.dressOpen;
        }
        VhRemoteCounts c{};
        if (counts_ && counts_(&c)) {
            b.inFlight = unsigned(c.queued + c.running);
            b.live = unsigned(c.live);
            // Its ticket table (players, people, car drivers and retiring ones): two entries stay for a player's replica.
            if (c.reservations + 2 >= npc::vhTicketTable) b.maxCreates = 0;
        }
        // Review fix 1: one copy makes room for an officer or an own NPC at a time; the next only after ViceHook has
        // had time to retire it (it counts as live until then).
        b.maxEvictions = !lastEvictMs_ || now - lastEvictMs_ >= evictPauseMs ? 1u : 0u;
        const NativePose viewer{float(capture.record.x), float(capture.record.y), float(capture.record.z), 0.f};
        const auto p = npc::plan(held, wanted, viewer, handle_ != nullptr, b, handoverOn());
        for (const auto entity : p.release) {
            const bool gone = std::find(p.gone.begin(), p.gone.end(), entity) != p.gone.end();
            for (auto &s : slots_) {
                if (s.entity != entity || s.bound) continue;
                // 0.2.43 churn fix: one shown here fades out (and may come back); one still being created just goes.
                // The reason says which ("changed": a new generation, model, look or a role change without hand-over).
                if (gone && s.live && s.ped.valid()) {
                    if (!s.leavingFrom) startLeaving(s, now);
                    continue;
                }
                release(s, gone ? "gone" : s.leavingFrom ? "changed while fading out" : "changed");
                s.entity = 0;
            }
        }
        for (const auto entity : p.evict)
            for (auto &s : slots_)
                if (s.entity == entity && !s.bound) {
                    release(s, "room for police or an own NPC");
                    s.entity = 0;
                    lastEvictMs_ = now;
                }
        for (const auto &[entity, role] : p.convert)  // shared world v1: hand-over in place
            for (auto &s : slots_)
                if (s.entity == entity && !s.bound)
                    if (const auto *e = entry(entity)) convert(s, role, *e);
        bindClerks(now);
        endLeaving(now);
        std::erase_if(slots_, [](const Slot &s) { return !s.entity; });
        for (const auto i : p.create) {
            const auto &e = wanted.entries[i];
            const auto k = npc::keyFor(e.entity, e.generation);
            // A released ticket of the same entity is still retiring: ViceHook refuses it until then (next pass).
            const uint64_t ticket = reserve_({k.session, k.entity, k.world, k.generation});
            if (!ticket) continue;
            Slot s{};
            s.entity = e.entity; s.model = e.model; s.grant = e.grant; s.ticket = ticket;
            s.generation = e.generation; s.look = e.look; s.intent = e.intent; s.kind = e.kind;
            s.role = npc::effectiveRole(e.role, handle_ != nullptr);
            s.reservedAt = now;
            s.pose = npc::poseOf(e);
            if (auto &post = posts_[e.entity]; !post.at.valid() || !post.generation || post.generation != e.generation + 1)
                post = {e.generation + 1, s.pose};
            if (posts_.size() > 512)  // a long session: only those still here
                std::erase_if(posts_, [this](const auto &p) { return !entry(p.first); });
            slots_.push_back(s);
        }
        // Both roles need streamed collision. Timeout cancels the ticket instead of dropping a body in mid-air.
        for (auto &s : slots_) {
            if (s.submitted) continue;
            const auto *e = entry(s.entity);
            if (!e || !modelReady(s, now)) continue;
            const NativePose at = npc::poseOf(*e);
            if (!at.valid()) continue;
            Vector3 pos{at.x, at.y, at.z};
            if (const auto ground = collisionAt(pos); ground != Collision::ready) {
                if (ground == Collision::waiting) ambientPressure.note(now, false);
                continue;
            }
            if (!interiorReady(pos)) continue;  // nobody is made in a room that is still streaming in
            if (s.role == WorldEntityV1::roleOwner && npc::streetWalker(*e)) {
                if (now < s.nextSurfaceMs) continue;
                s.nextSurfaceMs = now + 200;
                bool known{};
                pos.z = groundedZ(pos, &known);
                if (!known || !offLane(pos) || neighbours(s, {pos.x,pos.y,pos.z,0.f}, .85f, true)) {
                    // Do not occupy the limited creation queue for the full model timeout.
                    if (now - s.reservedAt >= 1500) fail(s, "no verified walking surface");
                    continue;
                }
            } else pos.z = placed(s) ? postZ(pos) : groundedZ(pos);
            s.submitted = submit_(s.ticket, s.model, pos, at.radians) != FALSE;
            if (s.submitted) {
                s.submittedAt = now;
                s.pose = {pos.x,pos.y,pos.z,at.radians};
            }
        }
        std::erase_if(slots_, [](const Slot &s) { return !s.entity; });
        // The owner's grant can be renewed by the server without a re-creation.
        for (auto &s : slots_)
            if (const auto *e = entry(s.entity); e && s.role == WorldEntityV1::roleOwner) s.grant = e->grant;
    }
    void follow(const CharacterCapture &capture, uint64_t nowUs) {
        const NativePose viewer{float(capture.record.x), float(capture.record.y), float(capture.record.z),
                                float(capture.record.heading * std::numbers::pi / 180.0)};
        struct Due { float distance; Slot *slot; const WorldEntityV1 *e; };
        std::vector<Due> due;
        const auto tick = GetTickCount64();
        for (auto &s : slots_) {
            if (!s.live || s.role != WorldEntityV1::roleReplica || tick < s.limpUntil) continue;
            const auto *e = entry(s.entity);
            if (!e || !npc::follows(e->state) || s.seated) continue;  // holding its own pose (hands up, cower, dead) or riding
            const float d = std::hypot(e->x - viewer.x, e->y - viewer.y, e->z - viewer.z);
            if (pedDueThisFrame(d, nowUs - s.followedUs)) due.push_back({d, &s, e});
        }
        // 0.2.43 smooth replicas: one waiting pedOverdueUs goes first (nearest-first starved the furthest ones every frame
        // the budget ran out: their walk timed out and they were snapped every few seconds).
        std::sort(due.begin(), due.end(), [nowUs](const Due &a, const Due &b) {
            return pedFollowBefore(a.distance, nowUs - a.slot->followedUs, b.distance, nowUs - b.slot->followedUs);
        });
        const auto budgetEnd = perf::qpc() + perf::qpcFrequency() * frameBudgetUs / 1000000;
        for (std::size_t k = 0; k < due.size(); ++k) {
            if (k && perf::qpc() > budgetEnd) {
                followSkipped_ += unsigned(due.size() - k);
                break;
            }
            auto &s = *due[k].slot;
            if (s.followedUs) followWaitMaxUs_ = std::max<uint64_t>(followWaitMaxUs_, nowUs - s.followedUs);
            Vector3 actual{};
            float heading{};
            s.followedUs = nowUs;  // A failing read must also yield its place in the overdue queue.
            if (!readPose_(s.ticket, &actual, &heading)) { ++window_.readMisses; continue; }
            s.pose = {actual.x, actual.y, actual.z, heading};  // the record is gone when release() measures distance
            const Vec3f sampleVelocity{due[k].e->vx, due[k].e->vy, due[k].e->vz};
            const NativePose led = leadPed(npc::poseOf(*due[k].e), sampleVelocity, due[k].e->poseUs, nowUs, replicaMaxLeadUs);
            if (!led.valid()) continue;
            stats_line_.error(std::hypot(actual.x - led.x, actual.y - led.y, actual.z - led.z));
            // 0.2.43 smooth replicas: the led target without the jump each sample's arrival time puts in it.
            const auto velocity = replicaVelocity(sampleVelocity, due[k].e->poseUs, nowUs);
            if ((sampleVelocity.x || sampleVelocity.y) && !velocity.x && !velocity.y) ++window_.stale;
            window_.vertical += std::abs(led.z - actual.z);
            window_.horizontal += std::hypot(led.x - actual.x, led.y - actual.y);
            NativePose target = s.smooth.step(led, velocity, 0.f, nowUs);
            // Ground walking corrections as at creation. Otherwise a tall server spot can undo the spawn probe
            // on the very first frame and snap the same ped back into mid-air every time it falls.
            if (std::abs(target.z - actual.z) > npc::airborneAbove - npc::pedRootAboveGround && std::abs(velocity.z) < 1.f) {
                bool known = true;  // a cached correction already has a verified surface
                const auto z = s.surface.walkingZ(target, nowUs, [this, &known](NativePose at) {
                    return groundedZ({at.x, at.y, at.z}, &known);
                });
                if (!known && s.kind == WorldEntityV1::kindNpcPed && !due[k].e->state &&
                    target.z > actual.z + npc::airborneAbove) continue;
                if (z != target.z) ++window_.correctedZ;
                target.z = z;
            }
            Ped known{};
            s.follow.worldGoal = RemoteReservations::worldWalk().on() && RemoteReservations::replicaHandle(s.ticket, known) == 1;
            auto step = s.follow.step({actual.x, actual.y, actual.z, heading}, target, velocity, nowUs, &viewer,
                                            PedFollow::Locomotion::walkingNpc);
            // Observe between commands, before applying any position correction. Never
            // infer a missing gait from a failed native or steer a stationary target.
            if (!step.command && step.place != PedStep::Place::snap && s.follow.moving && !s.leavingFrom && s.follow.probeTravel(nowUs)) {
                VhDriveState mid{-1, -1, -1, -1};
                int gait = -1;
                if (std::hypot(velocity.x, velocity.y) > PedFollow::moveEnter &&
                    drive_(s.ticket, 0, {}, 0.f, 0.f, &mid) && mid.walk >= 0 && mid.run >= 0 && mid.sprint >= 0) {
                    gait = mid.walk || mid.run || mid.sprint;
                    ++window_.midChecks;
                    if (!gait) ++window_.midStill;
                }
                Ped body{};
                if (s.stride.assist(nowUs, gait) &&
                    RemoteReservations::replicaHandle(s.ticket, body) == 1 && body == s.ped && body != capture.last &&
                    !yes(ENTITY::IS_ENTITY_DEAD(body)) && returned() &&
                    !yes(PED::IS_PED_RAGDOLL(body)) && returned() &&
                    !yes(PED::IS_PED_IN_ANY_VEHICLE(body, FALSE, FALSE, FALSE)) && returned()) {
                    TASK::SET_PED_DESIRED_MOVE_BLEND_RATIO(body, std::clamp(s.follow.lastBlend, 1.f, 2.f));
                    if (returned()) { s.stride.assisted(nowUs); ++window_.assists; }
                }
            }
            if (step.place == PedStep::Place::nudge && s.follow.moving &&
                s.stride.holdCorrection(nowUs, std::hypot(target.x - actual.x, target.y - actual.y))) {
                step.place = PedStep::Place::none;
                // The next body-speed estimate subtracts only corrections actually sent.
                s.follow.nudgedX = s.follow.nudgedY = 0.f;
            }
            if (step.place == PedStep::Place::nudge) ++window_.nudges;
            if (step.place == PedStep::Place::snap) {
                if (s.follow.fast || s.follow.farOff) ++window_.placed;
                else ++window_.snaps;
            }
            if (step.place != PedStep::Place::none && present_ &&
                !RemoteReservations::nudgeTravel(s.ticket, capture.last, s.follow, step))
                present_(s.ticket, {step.at.x, step.at.y, step.at.z}, step.at.radians);
            if (!step.command) continue;
            const auto ms = GetTickCount64();
            if (!s.backoff.ready(ms)) continue;
            VhDriveState state{-1, -1, -1, -1};
            if (step.command == 3 && s.follow.worldGoal
                    ? RemoteReservations::walkToPoint(s.ticket, capture.last, step, drive_, state)
                    : drive_(s.ticket, step.command, {step.goal.x, step.goal.y, step.goal.z}, step.goal.radians, std::clamp(step.blend, 1.f, 2.f), &state) != FALSE) {
                int priorGait = -1;
                // ViceHook returns the state BEFORE this command. Count observed gait only on travel renewals.
                if (s.follow.lastCommand == 3 && step.command == 3 && state.walk >= 0 && state.run >= 0 && state.sprint >= 0) {
                    ++window_.gaitChecks;
                    priorGait = state.walk || state.run || state.sprint;
                    if (!priorGait) ++window_.noGait;
                }
                Ped verified{};
                if (s.stride.accepted(nowUs, step.command == 3, priorGait) &&
                    RemoteReservations::replicaHandle(s.ticket, verified) == 1 &&
                    verified == s.ped && verified != capture.last &&
                    !yes(ENTITY::IS_ENTITY_DEAD(verified)) && returned() &&
                    !yes(PED::IS_PED_RAGDOLL(verified)) && returned()) {
                    PED::FORCE_PED_AI_AND_ANIMATION_UPDATE(verified, FALSE, FALSE);
                }
                ++window_.tasks;
                s.follow.accepted(step, nowUs);
                s.backoff.succeeded();
            } else {
                ++window_.driveRefused;
                s.backoff.failed(ms);
            }
        }
    }
    void readOwned(uint64_t now) {
        for (auto &s : slots_) {
            if (!s.live || s.role != WorldEntityV1::roleOwner) continue;
            Vector3 p{};
            float heading{};
            if (s.bound) {  // shared world v1: an adopted clerk is a native ped (heading in degrees there)
                if (!ENTITY::DOES_ENTITY_EXIST(s.ped) || !returned()) continue;
                p = ENTITY::GET_ENTITY_COORDS(s.ped, FALSE);
                if (!returned()) continue;
                heading = float(ENTITY::GET_ENTITY_HEADING(s.ped) * std::numbers::pi / 180.0);
                if (!returned()) continue;
            } else if (!readPose_(s.ticket, &p, &heading)) continue;
            const NativePose pose{p.x, p.y, p.z, wrapPedRadians(heading)};
            if (!pose.valid()) continue;
            // 0.2.43 smooth replicas: the slope over QPC-timed reads (MotionEstimator, at least 60 ms): two reads 50 ms apart
            // timed with GetTickCount64 (15.6 ms steps) gave every viewer a velocity +-30% off.
            const auto m = s.motion.observe({pose.x, pose.y, pose.z}, presentationMicros());
            s.velocity = m.source && std::hypot(m.velocity.x, m.velocity.y, m.velocity.z) <= 40.f ? m.velocity : Vec3f{};
            s.walk.observe(now, pose);
            s.pose = pose;
            s.lastPoseMs = now;
        }
    }
    void writeReport() {
        std::vector<npc::Owned> owned;
        for (const auto &s : slots_) {
            if (s.role != WorldEntityV1::roleOwner || s.leavingFrom) continue;  // fading out: no longer this game's to run
            NativePose at = s.pose;
            if (!s.lastPoseMs) {  // not live yet: where the server put it, created 0
                const auto *e = entry(s.entity);
                if (!e) continue;
                at = npc::poseOf(*e);
            }
            owned.push_back({s.entity, s.grant, at, s.velocity, s.live && (s.tasked || s.intent == WorldEntityV1::intentNone), false});
        }
        for (const auto &f : failed_) owned.push_back({f.entity, f.grant, {}, {}, false, true});
        if (owned.empty() && !reported_) return;  // nothing owned now and the empty report already went
        reported_ = !owned.empty();
        auto r = npc::report(owned, ++sequence_);
        out_.write(GetCurrentProcessId(), r);
    }
    /// 0.2.43 smooth replicas: a new person (a new ped after a re-creation, a role
    /// change without hand-over, a dormant one shown again) wore the clothes the game gave it until the wardrobe, one NPC
    /// at a time after every player (about 0.4 s each), put its look on: seconds later, in view. It now stays at alpha 0
    /// until it wears its look (OutfitHost, setDressedCheck) or npcDressHoldMs passed, then fades in. True while held.
    static constexpr uint64_t npcDressHoldMs = 6000;
    bool holdForDress(Slot &s, uint64_t now) {
        if (s.faded || s.fading || !dressed_ || s.look == 0xFFFFFFFFu || !creatorOutfitAt(s.model, s.look)) return s.dressHeld = false;
        const bool dressed = dressed_(s.entity, s.ped);
        const bool hide = s.dressHold.hidden(dressed, now, npcDressHoldMs);
        if (hide) {
            ENTITY::SET_ENTITY_ALPHA(s.ped, 0, FALSE);  // every pass: the game's own fade-in must not show it
            s.dressHeld = true;
            return true;
        }
        if (s.dressHeld) ++(dressed ? dressShown_ : dressTimedOut_);
        s.dressHeld = false;
        return false;
    }
    std::function<bool(uint64_t, const Ped &)> dressed_;  // OutfitHost: this NPC's ped wears its look now (or outfits are off)
    unsigned dressShown_{}, dressTimedOut_{};
    unsigned followSkipped_{};   // replicas left for the next frame by the follow budget (this stats window)
    uint64_t followWaitMaxUs_{}; // the longest a replica waited between two follows (this stats window)
    /// 0.2.43 world-sync fix: the fade-in of a new person (npc::fadeAlpha), started when its handle is first known; the
    /// watchdog (watchVisible) knows it is meant (s.fading) and lets it run.
    void fadeIn(Slot &s, uint64_t now) {
        if (s.faded) return;
        if (curtainHeldNow()) {  // teleport prewarm: behind the dark screen it is simply there when the picture comes back
            ENTITY::SET_ENTITY_VISIBLE(s.ped, TRUE);
            ENTITY::RESET_ENTITY_ALPHA(s.ped);
            s.fading = false, s.faded = true;
            return;
        }
        if (!s.fading) {
            s.fading = true;
            s.fadeFrom = now;
            ENTITY::SET_ENTITY_VISIBLE(s.ped, TRUE);
        }
        const int a = npc::fadeAlpha(now - s.fadeFrom);
        if (a >= 255) {
            ENTITY::RESET_ENTITY_ALPHA(s.ped);
            s.fading = false, s.faded = true;
        } else {
            ENTITY::SET_ENTITY_ALPHA(s.ped, a, FALSE);
        }
    }
    /// 0.2.43 churn fix: the entity of a live person left the record: it fades out from the alpha it has now.
    void startLeaving(Slot &s, uint64_t now) {
        s.leavingFrom = now ? now : 1;
        s.leaveFromAlpha = npc::leaveAlpha(s.dressHeld || s.gaitHeld || s.holdHidden || s.unseen, s.fading, s.faded, now - s.fadeFrom);
        s.fading = true;  // meant (watchVisible lets it run)
        s.faded = false;
    }
    void fadeOut(Slot &s, uint64_t now) {
        ENTITY::SET_ENTITY_ALPHA(s.ped, npc::fadeOutAlpha(now - s.leavingFrom, s.leaveFromAlpha), FALSE);
    }
    /// After the plan: a fading person whose entity is back in the record unchanged (the plan kept it) fades in again
    /// from where it is; one whose fade is over goes.
    void endLeaving(uint64_t now) {
        for (auto &s : slots_) {
            if (!s.entity || !s.leavingFrom || s.bound) continue;
            const uint64_t since = now - s.leavingFrom;
            if (entry(s.entity)) {
                const int alpha = npc::fadeOutAlpha(since, s.leaveFromAlpha);
                s.leavingFrom = 0;
                s.fading = !s.dressHeld && !s.gaitHeld && !s.holdHidden && !s.unseen, s.faded = false;
                s.fadeFrom = now - std::min<uint64_t>(now, npc::fadeInSince(alpha));
                ++cameBack_;
                continue;
            }
            if (since < npc::fadeOutMs && s.ped.valid()) continue;
            release(s, "gone (faded out)");
            s.entity = 0;
            ++fadedOut_;
        }
    }
    unsigned fadedOut_{}, cameBack_{};
    // ---- 0.2.48: nobody appears where the player looks (npc::waitUnseen) ----
    struct Sight { uint64_t from{}, at{}; bool seen{}; };  ///< since when it is in sight; the last look
    std::unordered_map<uint64_t, Sight> sight_;
    uint64_t sightSwept_{};
    unsigned sightLooks_{}, sightTurn_{}, unseenWaits_{}, unseenLingers_{};
    /// Whether the player sees a person's place: on the screen and nothing of the map before it. A look that fails says
    /// `unsure` (no by default, so a missing native never keeps the street empty; traffic_host.inl asks with yes: a car
    /// waits a few seconds at most).
  public:
    bool inSight(const Vector3 &feet, bool unsure = false) {
        float u{}, v{};
        const auto on = GRAPHICS::GET_SCREEN_COORD_FROM_WORLD_COORD({feet.x, feet.y, feet.z + .6f},
            reinterpret_cast<Any>(&u), reinterpret_cast<Any>(&v));
        if (!returned()) return unsure;
        if (on == FALSE) return false;
        const Vector3 cam = CAM::GET_FINAL_RENDERED_CAM_COORD();
        if (!returned() || !std::isfinite(cam.x) || !std::isfinite(cam.y) || !std::isfinite(cam.z)) return unsure;
        for (const float up : {1.6f, .7f}) {  // the head, then the waist: a low wall hides nobody
            const int h = SHAPETEST::START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE(cam, {feet.x, feet.y, feet.z + up}, 1, Entity{}, 7);
            if (!returned()) return unsure;
            alignas(16) uint64_t got[2] = {}, end[2] = {}, normal[2] = {}, hit[2] = {};
            const auto status = vh::invoke<uint32_t>(0xAEF704E212175383ull, h, got, end, normal, hit, FALSE);  // GET_SHAPE_TEST_RESULT
            if (!returned() || status != 2) return unsure;
            if (!(got[0] & 0xFF)) return true;
        }
        return false;
    }

  private:
    /// The last look at `entity`, renewed every 250 ms (a few a pass).
    const Sight &sight(uint64_t entity, const Vector3 &feet, uint64_t now) {
        auto &s = sight_[entity];
        if ((!s.at || now - s.at >= 250) && sightLooks_) {
            --sightLooks_;
            s.at = now ? now : 1;
            const bool seen = inSight(feet);
            if (!seen) s.from = 0;
            else if (!s.seen || !s.from) s.from = s.at;
            s.seen = seen;
        }
        return s;
    }
    /// New people of the street whom the player would see appear are left out of this pass (the planner's scratch copy).
    void waitForUnseen(WorldEntitiesV1 &wanted, const std::vector<npc::Held> &held, uint64_t now) {
        sightLooks_ = 4;
        if (now - sightSwept_ > 5000) {
            sightSwept_ = now;
            std::erase_if(sight_, [&](const auto &v) { return now - v.second.at > 5000; });
            std::erase_if(seenBefore_, [&](const auto &v) { return now - v.second > npc::seenBeforeMs; });
        }
        if (curtainHeldNow()) return;
        const unsigned count = std::min<unsigned>(wanted.count, WorldEntitiesV1::capacity);
        sightTurn_ += 4;  // another part of the list first each pass, so that everyone is looked at
        for (unsigned n = 0; n < count; ++n) {
            auto &e = wanted.entries[(n + sightTurn_) % count];
            if (!e.kind || !AmbientPressure::background(e)) continue;
            const float d = std::hypot(e.x - me_.x, e.y - me_.y, e.z - me_.z);
            if (!(d < npc::openSeenM)) continue;
            if (std::any_of(held.begin(), held.end(), [&](const auto &h) { return h.entity == e.entity; })) continue;
            if (const auto b = seenBefore_.find(e.entity); b != seenBefore_.end() && now - b->second <= npc::seenBeforeMs) continue;
            const auto &s = sight(e.entity, {e.x, e.y, e.z}, now);
            // Not looked at yet (this pass's looks are spent): the next pass.
            if (s.at && !npc::waitUnseen(s.seen, d, s.from ? now - s.from : 0)) continue;
            e.kind = 0;
            if (s.from == now) ++unseenWaits_;
        }
    }
    /// Made, dressed and still at alpha 0: it waits a moment while the player looks straight at the spot.
    bool lingers(Slot &s, uint64_t now) {
        const auto *e = entry(s.entity);
        if (s.fading || s.faded || s.softShow || s.seated || !e || !AmbientPressure::background(*e) || curtainHeldNow()) return false;
        const float d = distanceOf(s);
        if (!npc::lingerUnseen(true, d, 0)) return false;
        if (!s.lingerFrom) s.lingerFrom = now ? now : 1, ++unseenLingers_;
        const auto &look = sight(s.entity, placeOf(s), now);
        return npc::lingerUnseen(look.seen || !look.at, d, now - s.lingerFrom);
    }
    static bool probeGround(const Vector3 &at, float from, float &out, bool *answered = nullptr) {
        return groundBelow(Vector3{at.x, at.y, from}, out, answered);
    }
    /// The z to create a person at (npc::spawnZ): the ground the spot belongs to (npc::groundOf), not a roof over it.
    /// IN-GAME CHECK: GET_GROUND_Z_AND_NORMAL_FOR_3D_COORD(position, float* z, Vector3* normal) as GTA V's
    /// GET_GROUND_Z_AND_NORMAL_FOR_3D_COORD; a call that does not return keeps the spot's own height (logged once).
    float groundedZ(Vector3 at, bool *known = nullptr) {
        if (known) *known = false;
        bool answered = true;
        float ground = NAN;
        const bool valid = npc::groundOf(at.z, [&](float from, float &out) { return answered && probeGround(at, from, out, &answered); }, ground);
        if (!answered) {
            if (!groundFailed_) logLine("SixM npc: ground probe unavailable, deferring street walkers");
            groundFailed_ = true;
            return at.z;
        }
        if (known) *known = valid;
        const float out = npc::spawnZ(at.z, valid, ground);
        if (out != at.z) ++grounded_;
        return out;
    }
    void statsLine() {
        unsigned owned = 0, replicas = 0;
        for (const auto &s : slots_) (s.role == WorldEntityV1::roleOwner ? owned : replicas) += s.live;
        unsigned queued = 0, inFlight = 0;
        for (const auto &s : slots_)
            if (!s.live) (s.submitted ? inFlight : queued)++;
        if (owned || replicas || queued || inFlight || stats_line_.errorFrames || window_.readMisses) {
            char detail[512];
            const double frames = stats_line_.errorFrames ? double(stats_line_.errorFrames) : 1.;
            std::snprintf(detail, sizeof detail,
                          "SixM npc follow frames=%u xy_mean_m=%.3f z_mean_m=%.3f grounded_corrections=%u snaps=%u nudges=%u placed=%u "
                          "tasks=%u drive_refused=%u stale=%u read_misses=%u travel_checks=%u no_gait=%u queued=%u in_flight=%u gait_timeout=%u mid_checks=%u mid_still=%u assists=%u",
                          unsigned(stats_line_.errorFrames), window_.horizontal / frames, window_.vertical / frames,
                          window_.correctedZ, window_.snaps, window_.nudges, window_.placed, window_.tasks,
                          window_.driveRefused, window_.stale, window_.readMisses, window_.gaitChecks, window_.noGait, queued, inFlight, window_.startupTimeout,
                          window_.midChecks, window_.midStill, window_.assists);
            logLine(detail);
        }
        window_ = {};
        if (!owned && !replicas && !stats_line_.errorFrames && stats_line_.spawnMs.empty()) return;
        unsigned smoothSnaps = 0;
        for (auto &s : slots_) smoothSnaps += s.smooth.snaps, s.smooth.snaps = 0;
        char line[576];
        std::snprintf(line, sizeof line,
                      "SixM npc stats owned=%u replicas=%u error_m_mean=%.3f error_m_max=%.3f spawn_ms_p95=%u grounded=%u faded_out=%u came_back=%u "
                      "near_releases=%u lanes_from_traffic=%u follow_skipped=%u follow_wait_ms_max=%llu smooth_snaps=%u dress_shown=%u dress_timeouts=%u road_queries=%u road_hits=%u roads_kept=%u kerbs_kept=%u site_queries=%u site_hits=%u alt_queries=%u alt_hits=%u observed_parking=%u focus_probes=%u heading_known=%d",
                      owned, replicas, stats_line_.errorMean(), stats_line_.errorMax, stats_line_.spawnP95(), grounded_, fadedOut_, cameBack_,
                      nearReleases_, lanesFromTraffic_, followSkipped_, (unsigned long long)(followWaitMaxUs_ / 1000), smoothSnaps, dressShown_,
                      dressTimedOut_, roadQueries_, nodeUnits_.seen, roadsKept_, kerbsKept_, roadScout_.attempts, roadScout_.hits,
                      roadScout_.alternateQueries, roadScout_.alternateHits, ambientParking_, roadScout_.focusedQueries, int(nodeUnits_.known()));
        logLine(line);
        stats_line_.reset();
        followSkipped_ = 0, followWaitMaxUs_ = 0;
    }
    void addSpot(uint8_t kind, float x, float y, float z, float heading, float px, float py, float pz) {
        if (spots_.count >= SpotReportV1::capacity) return;
        if (!npc::keepSpot(spots_.entries, spots_.count, x, y, z, px, py, pz, 240.f, 70.f, kind == 1 ? 3.f : 6.f)) return;
        if (waterAtStreetSpot(x, y, z - (kind == 1 ? npc::pedRootAboveGround : .6f))) return;
        auto &e = spots_.entries[spots_.count++];
        e = {};
        if (kind == 2) ++roadsKept_;
        if (kind == 3) ++kerbsKept_;
        e.kind = kind;
        e.x = x, e.y = y, e.z = z, e.heading = heading;
    }
    bool offLane(Vector3 at) {
        const BOOL road = PATHFIND::IS_POINT_ON_ROAD(at, Entity{});
        return npc::offRoad(returned(), yes(road));
    }
    // Sparse areas must not permanently disable the pavement filter for the rest of the session.
    void probePavement(float px, float py, float pz) {
        float x{}, y{};
        scoutSeq_.around(px, py, 25.f, 110.f, x, y);
        alignas(16) float out[8]{NAN, NAN, NAN};
        const BOOL ok = PATHFIND::GET_SAFE_COORD_FOR_PED(Vector3{x, y, pz}, TRUE, reinterpret_cast<Any>(out), npc::pavementFlags);
        if (!returned()) {
            if (!safeCoordFailed_) logLine("SixM spots: GET_SAFE_COORD_FOR_PED unavailable, skipping probe");
            safeCoordFailed_ = true;
            return;
        }
        if (!yes(ok) || !std::isfinite(out[0]) || !std::isfinite(out[1]) || !std::isfinite(out[2])) return;
        if (offLane({out[0], out[1], out[2]}))
            addSpot(1, out[0], out[1], out[2] + npc::pedRootAboveGround, 0.f, px, py, pz);
    }

    /// One lane probe: the road node nearest a point of the 40-190 m ring, its direction, and the side of the road there
    /// (a kerb for a parked car). IN-GAME CHECK: GET_CLOSEST_VEHICLE_NODE_WITH_HEADING (position, Vector3* out, float*
    /// heading, node type 0 = roads, 3.0, 0) and GET_POSITION_BY_SIDE_OF_ROAD (position, -1, Vector3* out) as in GTA V.
    void probeRoad(float px, float py, float pz) {
        if (nodeFailed_) return;
        ++roadQueries_;
        float x{}, y{};
        if (roadScout_.next(px, py, x, y)) rawRoads_.clear();
        alignas(16) float node[8]{};
        alignas(16) std::uint64_t head[2]{};
        const int mode = roadScout_.filter();
        const BOOL ok = PATHFIND::GET_CLOSEST_VEHICLE_NODE_WITH_HEADING(Vector3{x, y, pz}, reinterpret_cast<Any>(node), reinterpret_cast<Any>(head), mode, 3.f, FALSE);
        if (!returned()) {
            if (mode) {
                roadScout_.alternateUnavailable = true;
                logLine("SixM spots: alternate node query unavailable; retaining standard road queries");
                return;
            }
            nodeFailed_ = true;
            logLine("SixM spots: GET_CLOSEST_VEHICLE_NODE_WITH_HEADING unavailable; no road spots from this game");
            return;
        }
        if (!(uint32_t(ok) & 0xFF) || !std::isfinite(node[0]) || (node[0] == 0.f && node[1] == 0.f)) return;
        float h{};
        std::memcpy(&h, head, sizeof h);
        if (!std::isfinite(h)) return;
        if (!std::isfinite(node[1]) || !std::isfinite(node[2])) return;
        if (mode && (std::hypot(node[0] - x, node[1] - y) > 40.f || std::abs(node[2] - pz) > 8.f)) return;
        roadScout_.found(mode);
        if (std::hypot(node[0] - px, node[1] - py) <= 190.f && std::abs(node[2] - pz) <= 8.f)
            roadScout_.hint(node[0], node[1], true);
        // Do not turn repeated reads of one node into evidence for radians.
        const bool repeat = std::any_of(rawRoads_.begin(), rawRoads_.end(), [&](const RawRoad &prior) {
            return std::hypot(node[0] - prior.x, node[1] - prior.y) < 1.f && std::abs(prior.h - h) < .01f;
        });
        if (repeat) return;
        nodeUnits_.observe(h);
        RawRoad r{node[0], node[1], node[2], h, {}, false};
        if (!sideFailed_) {
            alignas(16) float side[8]{};
            const BOOL sideOk = PATHFIND::GET_POSITION_BY_SIDE_OF_ROAD(Vector3{node[0], node[1], node[2]}, -1, reinterpret_cast<Any>(side));
            if (!returned()) {
                sideFailed_ = true;
                logLine("SixM spots: GET_POSITION_BY_SIDE_OF_ROAD unavailable; parked cars only where players parked");
            } else if ((uint32_t(sideOk) & 0xFF) && std::isfinite(side[0])) {
                const float off = std::hypot(side[0] - node[0], side[1] - node[1]);
                if (off >= 1.5f && off <= 15.f && std::abs(side[2] - node[2]) < 3.f) r.side = Vector3{side[0], side[1], side[2]}, r.sideOk = true;
            }
        }
        rawRoads_.push_back(r);
        if (!nodeUnits_.known()) {
            if (rawRoads_.size() > 24) rawRoads_.erase(rawRoads_.begin());
            return;
        }
        for (const auto &q : rawRoads_) {
            const float deg = nodeUnits_.toDegrees(q.h);
            addSpot(2, q.x, q.y, q.z + .6f, deg, px, py, pz);  // a car's origin sits above the road
            if (q.sideOk) addSpot(3, q.side.x, q.side.y, q.side.z + .6f, deg, px, py, pz);
        }
        rawRoads_.clear();
    }
    /// About seven probes a second (two pavement, one road in three) while the client wants spots; one write a second.
    void scout(const CharacterCapture &capture, uint64_t now) {
        const auto pid = GetCurrentProcessId();
        if (now >= nextSpotCheckMs_) {
            nextSpotCheckMs_ = now + 2000;
            spotsWanted_ = spotsOut_.available(pid);
            if (spotsWanted_ && !saidSpots_) {
                saidSpots_ = true;
                logLine("SixM spots: scouting pavement, lanes and kerbs for the server's population");
            }
        }
        if (!spotsWanted_ || !capture.available || now < nextProbeMs_) return;
        nextProbeMs_ = now + 150;
        const float px = float(capture.record.x), py = float(capture.record.y), pz = float(capture.record.z);
        if (!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(pz)) return;
        if (++probes_ % 3 == 0) probeRoad(px, py, pz);
        else probePavement(px, py, pz);
        if (now >= nextSpotWriteMs_ && spots_.count) {
            nextSpotWriteMs_ = now + 1000;
            spots_.layout = sizeof(SpotReportV1);
            spots_.sequence = ++spotSequence_;
            if (spotsOut_.write(pid, spots_)) spots_.count = 0;
        }
    }

  public:
    NpcHost() {
        const auto m = GetModuleHandleW(L"ViceHook.dll");
        if (!m) return;
        reserve_ = reinterpret_cast<Reserve>(GetProcAddress(m, "reserveRemotePed"));
        cancel_ = reinterpret_cast<Cancel>(GetProcAddress(m, "cancelRemotePed"));
        state_ = reinterpret_cast<State>(GetProcAddress(m, "remotePedState"));
        submit_ = reinterpret_cast<Submit>(GetProcAddress(m, "remotePedSubmit"));
        readPose_ = reinterpret_cast<ReadPose>(GetProcAddress(m, "remotePedReadPose"));
        present_ = reinterpret_cast<Present>(GetProcAddress(m, "remotePedPresent"));
        drive_ = reinterpret_cast<Drive>(GetProcAddress(m, "remotePedDrive"));
        handle_ = reinterpret_cast<Handle>(GetProcAddress(m, "remotePedHandle"));  // ViceHook 0.2.43 (piece A); optional
        counts_ = reinterpret_cast<Counts>(GetProcAddress(m, "remotePedCountsV1"));
        limits_ = remotePedLimits(m);
        char line[160];
        std::snprintf(line, sizeof line, "SixM npc: ViceHook limits in_flight=%u max_live=%u (ViceHook.remotepeds)", limits_.inFlight, limits_.maxLive);
        logLine(line);
    }
    /// ViceHook.remotepeds beside ViceHook.dll (npc::parseRemotePeds); the defaults when it cannot be read.
    static npc::VhLimits remotePedLimits(HMODULE vh) {
        wchar_t path[MAX_PATH]{};
        const DWORD n = GetModuleFileNameW(vh, path, MAX_PATH);
        if (!n || n >= MAX_PATH) return {};
        std::wstring file(path, n);
        const auto slash = file.find_last_of(L"\\/");
        file = (slash == std::wstring::npos ? std::wstring() : file.substr(0, slash + 1)) + L"ViceHook.remotepeds";
        FILE *f = _wfsopen(file.c_str(), L"rb", _SH_DENYNO);
        if (!f) return {};
        char text[1024]{};
        const std::size_t got = fread(text, 1, sizeof text - 1, f);
        fclose(f);
        return npc::parseRemotePeds(text, got);
    }
    /// 0.2.43 marina fix (Testing 37f8309, two players at the Vice Dock marina: server cars 0 for 15 minutes while the
    /// game's own traffic drove 22-24 cars around them, local_vehicles=24 strict_cars=0): the scout's node probes found
    /// no lane there the server could use, so it made no car and none ever drove there to teach one. A car of the game's
    /// own traffic driving past (AmbientSweep, a driver aboard, faster than laneMps) is a lane, in its direction: one a
    /// laneEveryMs, reported with the scout's spots (kind 2). Game-native: where the game itself drives its cars.
    void laneSample(float x, float y, float z, float headingDeg, float speed, uint64_t now) {
        if (!spotsWanted_ || !usable_ || now < nextLaneMs_ || !(speed > laneMps) || !std::isfinite(headingDeg)) return;
        const auto before = spots_.count;
        addSpot(2, x, y, z, headingDeg, me_.x, me_.y, me_.z);
        if (spots_.count != before) { ++lanesFromTraffic_; nextLaneMs_ = now + laneEveryMs; }
    }
    ambient::ParkingSurvey survey_{};
    bool surveyedLot(uint64_t session, uint64_t now) const {
        return usable_ && record_.epoch == session && survey_.ready(session,now,me_.x,me_.y,me_.z);
    }
    void parkingSample(float x, float y, float z, float headingDeg) {
        if (!spotsWanted_ || !usable_ || !std::isfinite(headingDeg)) return;
        const auto before = spots_.count;
        addSpot(3, x, y, z, headingDeg, me_.x, me_.y, me_.z);
        if (spots_.count != before) {
            if (ambient::coveredBay(x-me_.x,y-me_.y,z-me_.z))
                survey_.observe(record_.epoch,GetTickCount64(),x,y,z);
            ++ambientParking_;
            roadScout_.hint(x, y, false);
        }
    }
    unsigned lanesFromTraffic_{}, ambientParking_{};
    uint64_t nextLaneMs_{};
    static constexpr float laneMps = 4.f;
    static constexpr uint64_t laneEveryMs = 250;
    /// Area models (2026-12-18): one of the game's own people (`car` false) or cars near the player, for the
    /// server (an npc-zone event, npc::ZoneSampler: each model once per two minutes, one event per 0.6 s at most).
    void zoneSample(bool car, uint64_t model, float x, float y, float z, uint64_t now) {
        if (!usable_ || !zone_.due(model ^ (car ? 0x8000000000000000ull : 0), now)) return;
        NpcEventV1 ev{};
        ev.type = NpcEventV1::zone;
        ev.reason = car ? NpcEventV1::zoneCar : NpcEventV1::zonePerson;
        ev.model = model;
        ev.x = x, ev.y = y, ev.z = z;
        push(ev);
    }
    /// Every game frame. True while there is an NPC to move or the gate is on.
    bool frame(const CharacterCapture &capture) {
        const auto pid = GetCurrentProcessId();
        if (!in_.available(pid)) record_ = {};
        else in_.read(pid, record_);  // on contention the previous one serves
        const auto nowUs = presentationMicros();
        const auto now = GetTickCount64();
        if (usable_ && capture.replacingLocalBody(now) && permittedNow() && record_.epoch == epoch_
            && npc::usable(record_, nowUs)) return true;
        const bool allowed = capture.pairWasEnabled && permittedNow();
        const bool current = capture.available && allowed && npc::usable(record_, nowUs);
        if (residentWindow_.pause(record_, epoch_, now, allowed, current)) {
            if (usable_) logLine("SixM npc: retaining native handles during a world update gap");
            usable_ = false;
            return true;
        }
        usable_ = current;
        if (capture.available) me_ = {float(capture.record.x), float(capture.record.y), float(capture.record.z)};
        if (usable_) scout(capture, now);  // spots for the server's population, whether or not this game can run NPCs
        if (!reserve_ || !cancel_ || !submit_ || !readPose_ || !drive_) return gate_.on;  // no remote peds: the gate only
        if (usable_ && record_.epoch != epoch_) {
            if (!slots_.empty()) releaseAll("new session");
            epoch_ = record_.epoch;
            posts_.clear();
        }
        if (!usable_) {
            if (!slots_.empty()) releaseAll("no record");
            if (reported_) writeReport();
            restoreHidden();
            (void)releaseAdopted();  // leave fix (audit #27): released as mission entities, not only forgotten
            return gate_.on;
        }
        if (!handle_ && !saidNoHandle_) {
            saidNoHandle_ = true;
            logLine("SixM npc: this ViceHook has no remotePedHandle; every NPC is a replica, undressed");
        }
        if (life_.due(now)) {
            lifecycle(capture, now);
            witnesses(now);
            watchVisible(now);
        }
        v1Frame(now);  // shared world v1: fights, hand-over, clerks (only with the client's SixMNpcCombatV1)
        follow(capture, nowUs);
        const auto pass = npc::reportPass(poses_, report_, now);
        if (pass.read) readOwned(now);
        if (pass.report) writeReport();
        if (stats_.due(now)) statsLine();
        return !slots_.empty() || gate_.on;
    }
    /// The population gate, next to the world-state density calls (after RemoteReservations::applyWorld, so it wins).
    /// `nominal`: the world-state pedestrian density (1 without one). 0.2.43 fix 2 (two-client test 2026-12-18:
    /// local-only people and cops beside the shared ones): strict (ambient::Strict). From the first server pedestrian in
    /// the record the game's own pedestrians, scenario people and random cops are at 0 every frame, with no fade; they
    /// stream back naturally on grant loss or after 10 s without server peds. What the game made before is
    /// removed near the player by AmbientSweep (ambient_sweep.inl).
    /// Review fixes 1 and 6: `atSite`: the player is in a shop or at a robbery site (AmbientSweep::atSite): the scenario
    /// density is the game's there, so the shop has its clerk. The game's own random cops are off only while the server
    /// runs police of its own (record_.serverPolice); they are switched back on when the gate falls or police are off.
    /// gameplay.toml [client.world] police_dispatch or ambient_peds = false: no random cops of the game's own either.
    bool copsOffByRule_{};
    void setCopsOff(bool off) { copsOffByRule_ = off; }
    bool applyGate(const CharacterCapture &, float nominal, bool atSite = false) {
        const bool granted = usable_ && record_.suppressPeds;
        unsigned sent = 0;
        if (granted)
            for (unsigned i = 0; i < record_.count && i < WorldEntitiesV1::capacity; ++i) sent += npc::isPed(record_.entries[i].kind);
        const auto now = GetTickCount64();
        const bool refill = !residentWindow_.holding && strict_.update(granted, sent, now);
        const bool want = strict_.on, was = gate_.on;
        if (gate_.rise(want)) {
            pedGateFailed_ = scenarioGateFailed_ = false;
            logLine("SixM npc gate on (strict): only the server's pedestrians; the game's own are off and swept near the player");
        }
        if (refill) logLine("SixM npc gate: restoring natural pedestrian density");
        const bool copsOffWanted = residentWindow_.holding ? copsOff_ : (want && serverPolice()) || copsOffByRule_;
        if (copsOff_ != copsOffWanted && !copsGateFailed_) {
            // 0.2.43 shared police: the game's own random cops off while the server runs the population and its own police
            // (police for a wanted player come from the server, owned by that player's game). The game's dispatch for the
            // player's wanted incident is switched off by CombatHost (combat_host.inl, IN-GAME CHECK). Review fix 6:
            // without server police, or once the gate falls (leaving, an empty server), they are switched back on (the
            // setting lasts, so it is written on each change only).
            PED::SET_CREATE_RANDOM_COPS(copsOffWanted ? FALSE : TRUE);
            if (!returned()) { copsGateFailed_ = true; logLine("SixM npc gate: SET_CREATE_RANDOM_COPS unavailable"); }
            else {
                copsOff_ = copsOffWanted;
                logLine(copsOff_ ? copsOffByRule_ ? "SixM npc gate: the game's own random cops off ([client.world])"
                                                  : "SixM npc gate: the game's own random cops off (the server's police only)"
                                 : "SixM npc gate: the game's own random cops on (the server runs no police here)");
            }
        }
        if (!want) {
            if (was) logLine("SixM npc gate off: native pedestrians back (the world-state density applies again)");
            return granted;
        }
        if (!pedGateFailed_) {
            PED::SET_PED_DENSITY_MULTIPLIER_THIS_FRAME(strict_.density(nominal));
            if (!returned()) { pedGateFailed_ = true; logLine("SixM npc gate: ped density call unavailable"); }
        }
        if (!scenarioGateFailed_) {
            // IN-GAME CHECK: the scenario density native (GTA V's; first SixM use).
            PED::SET_SCENARIO_PED_DENSITY_MULTIPLIER_THIS_FRAME(atSite ? 1.f : strict_.density(1.f));  // review fix 1: shops keep staff
            if (!returned()) { scenarioGateFailed_ = true; logLine("SixM npc gate: scenario ped density call unavailable"); }
        }
        return true;
    }
    /// 0.2.43 fix (crime stays the game's to judge, ambient::WitnessWindow): while the local player shoots, jacks or
    /// fights, the shared pedestrians near it hear events (they can witness and call it in), deaf again 10 s later; 4 s
    /// after a crime one evidence line: "SixM crime verdict stars_before=B stars_after=A near_owned=N near_replicas=M".
    /// IN-GAME CHECK: a car stolen with shared NPCs watching gives stars, one stolen in an empty alley none.
    ambient::WitnessWindow witness_{};
    unsigned witnessOwned_{}, witnessReplicas_{};
    uint64_t meleeOnPlayerAt_{};
    // 2026-12-18 follow-up (shared NPCs witness whoever's game runs them): where other players' crimes happened
    // near NPCs this game owns (CombatHost::witnessRemote); those NPCs hear events for the window, so they react here and
    // every screen sees the reaction through their poses.
    ambient::RemoteCrimeSpots remoteCrimes_;
    uint64_t witnessEvents_{};
    /// Review fix 9: a fist fight with another player (its replica: a SixM ped that is none of the shared NPCs here) is
    /// not a crime the shared NPCs witness; the server decides player fights. A punch on anyone else still is.
    bool meleeCrime(const Ped &player, uint64_t now) {
        const BOOL inMelee = PED::IS_PED_IN_MELEE_COMBAT(player);
        if (!returned() || !((uint32_t(inMelee) & 0xFF) != 0)) return false;
        const Entity target = PED::GET_MELEE_TARGET_FOR_PED(player);
        if (returned() && target.valid()) {
            bool shared = false;
            for (const auto &s : slots_) shared = shared || (s.ped.valid() && s.ped == target);
            const BOOL sixm = vh::invoke<BOOL>(0x341ECCCD9DD4E67Full, target);  // DOES_ENTITY_BELONG_TO_THIS_SCRIPT
            if (!shared && returned() && (uint32_t(sixm) & 0xFF) != 0) meleeOnPlayerAt_ = now;  // another player's replica
            else if (shared || returned()) meleeOnPlayerAt_ = 0;
        }
        return !(meleeOnPlayerAt_ && now - meleeOnPlayerAt_ < 2000);  // between swings the last target counts
    }
    void witnesses(uint64_t now) {
        remoteCrimes_.prune(now);
        const Ped player = PLAYER::PLAYER_PED_ID();
        if (!returned() || !player.valid()) return;
        const bool shooting = PED::IS_PED_SHOOTING(player) && returned();
        const bool jacking = PED::IS_PED_JACKING(player) && returned();
        const bool melee = meleeCrime(player, now);
        const int stars = vh::invoke<int>(0xF6740262543ACD06ull, player);  // GET_PLAYER_WANTED_LEVEL(Ped), combat_host.inl
        const bool starsOk = returned();
        const bool open = witness_.update(shooting || jacking || melee, starsOk ? stars : -1, now);
        const Vector3 me = ENTITY::GET_ENTITY_COORDS(player, FALSE);
        if (!returned()) return;
        unsigned owned = 0, replicas = 0;
        for (auto &s : slots_) {
            if (!s.live || s.kind == WorldEntityV1::kindPolicePed) continue;  // officers: their chase task hears already
            const auto *e = entry(s.entity);
            const bool inRange = e && std::hypot(e->x - me.x, e->y - me.y, e->z - me.z) <= ambient::WitnessWindow::witnessRangeM;
            // Review fix 9: only the NPCs this game owns hear. A replica follows its owner's game (which saw the crime
            // too, or not): hearing here it fled or cowered locally, fought the follow code and snapped back.
            if (inRange) ++(s.role == WorldEntityV1::roleOwner ? owned : replicas);
            // 0.2.43 merge (fight::ears): v1's fighters keep hearing after the window closes; the store's own clerk this
            // game adopted (bound) keeps the engine's events (its robbery runs on them).
            const bool remoteNear = e && remoteCrimes_.around(e->x, e->y, e->z, now);  // another player's crime near it
            const auto ears = fight::ears(s.bound, s.role == WorldEntityV1::roleOwner && s.policy == 2,
                                          s.role == WorldEntityV1::roleOwner, open || remoteNear, inRange || remoteNear);
            if (ears == fight::Ears::leave) continue;
            const bool hear = ears == fight::Ears::hear && !(e && e->state >= 1 && e->state <= 3);  // told to give up, cower or run: nothing else
            if (hear == s.hearing) continue;
            const Ped p = pedOf(s);
            if (!p.valid()) continue;
            PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(p, hear ? FALSE : TRUE);
            s.hearing = hear;
        }
        if (open) witnessOwned_ = std::max(witnessOwned_, owned), witnessReplicas_ = std::max(witnessReplicas_, replicas);
        if (witness_.verdict(now)) {
            char line[200];
            std::snprintf(line, sizeof line, "SixM crime verdict stars_before=%d stars_after=%d near_owned=%u near_replicas=%u strict=%d", witness_.starsBefore,
                          starsOk ? stars : -1, witnessOwned_, witnessReplicas_, int(strict_.on));
            logLine(line);
            witnessOwned_ = witnessReplicas_ = 0;
        }
    }
    /// Crime witnesses: the nearest NPC this game owns to (x, y, z) that can witness (live, not the store's own adopted
    /// clerk, not dead): its entity and distance. False: none within the witness range.
    bool nearestOwnedWitness(float x, float y, float z, uint64_t &entity, float &metres) const {
        bool found = false;
        metres = ambient::remoteWitnessRangeM;
        for (const auto &s : slots_) {
            if (!s.live || s.role != WorldEntityV1::roleOwner || s.bound) continue;
            const auto *e = entry(s.entity);
            if (!e || e->state == 4) continue;  // dead
            const float d = std::hypot(e->x - x, e->y - y, e->z - z);
            if (d <= metres) { metres = d; entity = s.entity; found = true; }
        }
        return found;
    }
    /// Crime witnesses: the NPC `npc` this game owns saw the player `criminal` (its player entity) commit `crime` at
    /// (x, y, z): an event for the client ("crime-witnessed"), and the owned NPCs near it hear events for the window.
    void pushWitness(uint64_t npc, uint64_t criminal, uint8_t crime, float x, float y, float z, uint64_t now) {
        const auto *e = entry(npc);
        if (!e) return;
        NpcEventV1 ev{};
        ev.type = NpcEventV1::witness;
        ev.reason = crime;
        ev.entity = npc;
        ev.other = criminal;
        ev.x = e->x, ev.y = e->y, ev.z = e->z, ev.heading = e->heading;
        push(ev);
        remoteCrimes_.add(x, y, z, now);
        ++witnessEvents_;
    }
    /// 0.2.43 fix 2: the strict gate is on (AmbientSweep removes the game's own pedestrians near the player meanwhile).
    bool strict() const { return strict_.on; }
    /// 0.2.43 world-sync fix: ViceHook's limits (ViceHook.remotepeds), also for TrafficHost's creations.
    const npc::VhLimits &vhLimits() const { return limits_; }
    /// Review fix 6: the server runs police of its own for this player (policeCapability, WorldEntitiesV1::serverPolice).
    bool serverPolice() const { return usable_ && record_.serverPolice != 0; }
    /// 0.2.43 no dead zone and teleport prewarm: the server's people around the player (record entries, native frame):
    /// live ones by distance (0-40, 40-80, 80+ m) and the ones within readyM not live yet (being created).
    void census(unsigned bands[3], unsigned &pending, float readyM, unsigned *liveNear = nullptr) const {
        if (!usable_) return;
        for (unsigned i = 0; i < record_.count && i < WorldEntitiesV1::capacity; ++i) {
            const auto &e = record_.entries[i];
            if (!npc::isPed(e.kind) || !e.entity) continue;
            const float d = std::hypot(e.x - me_.x, e.y - me_.y, e.z - me_.z);
            bool live = false;
            for (const auto &s : slots_) live |= s.entity == e.entity && s.live;
            if (live && liveNear && d <= readyM) ++*liveNear;
            if (live) ++bands[d < 40.f ? 0 : d < 80.f ? 1 : 2];
            else if (d <= readyM) ++pending;
        }
    }
    bool hasRecord() const { return usable_ && record_.count > 0; }
    unsigned nearReleases() const { return nearReleases_; }
    /// Live server pedestrians shown here (the evidence line).
    unsigned livePeds() const {
        unsigned n = 0;
        for (const auto &s : slots_) n += s.live;
        return n;
    }
    /// 0.2.43 police: the car handles of traffic_host.inl (set by callback() once both hosts exist).
    void setCarLookup(std::function<Vehicle(uint32_t)> f) { carOf_ = std::move(f); }
    void setPlayers(std::function<void(const std::function<void(const Vector3 &)> &)> f) { players_ = std::move(f); }
    void setDressedCheck(std::function<bool(uint64_t, const Ped &)> f) { dressed_ = std::move(f); }
    /// Shared world v1: the client's SixMNpcCombatV1 as last read (null without it), for dispatch_host.inl.
    const NpcCombatV1 *combatRecord() const { return combatUsable_ ? &combat_ : nullptr; }
    /// 0.2.43 merge: the server's crew notice says its police serve this player (dispatch_off); CombatHost switches.
    bool crewDispatchOff() const {
        return combatUsable_ && (combat_.flags & NpcCombatV1::flagCrew) && (combat_.flags & NpcCombatV1::flagDispatchOff);
    }
    /// Shared world v1: robbery_host.inl's robbing flag at `site` rose (adopt the clerk) or fell (let it go).
    void robberyFlag(uint32_t site, bool on) { robbing(site, on, GetTickCount64()); }
    /// Leave fix (audit #27; leave_host.inl step entities): the store clerks this game adopted were made SixM's mission
    /// entities (SET_ENTITY_AS_MISSION_ENTITY) and only forgotten when the robbery or the session ended, so the game
    /// could never clean them up. Each is released (SET_PED_AS_NO_LONGER_NEEDED on a copy of its handle) and forgotten.
    /// False while this game still runs the shared NPCs (the leave routine waits: the clerk may still be the robbery's).
    bool releaseAdopted() {
        if (usable_) return false;
        for (auto &a : adoptedNative_) releaseNative(a.second);
        adoptedNative_.clear();
        return true;
    }
    static void releaseNative(const Ped &p) {
        if (!p.valid() || !ENTITY::DOES_ENTITY_EXIST(p) || !returned()) return;
        Ped ref = p;
        ENTITY::SET_PED_AS_NO_LONGER_NEEDED(reinterpret_cast<Any>(&ref));  // 0xC9AB631CDA6A22BD (SDK: ENTITY)
        logLine(returned() ? "SixM npc clerk: released (no longer SixM's mission entity)"
                           : "SixM npc clerk: SET_PED_AS_NO_LONGER_NEEDED did not return; the clerk stays a mission entity");
    }
    /// msix.interact (interact_host.inl): the ped of a calm person here, or none.
    Ped reactingPed(uint64_t entity) {
        Slot *s = slotOf(entity);
        const auto *e = s ? entry(entity) : nullptr;
        return e && s->live && !s->leavingFrom && !s->holdHidden && e->state == 0 ? pedOf(*s) : Ped{};
    }
    /// msix.interact: whether they are in a state to deal (InteractCalm). A native that does not answer says nothing. In a game
    /// that does not run them, a fight on their feet with another player is not known: down, fleeing and dead are.
    InteractCalm::Mood mood(uint64_t entity) {
        InteractCalm::Mood m;
        Slot *s = slotOf(entity);
        const auto *e = s ? this->entry(entity) : nullptr;
        if (!e) return m;
        m.hurtAt = s->hurtAt, m.beatenAt = s->beatenAt;
        const Ped p = s->live ? pedOf(*s) : Ped{};
        if (e->state != 0) m.upset = true;
        if (m.upset || !p.valid()) return m;
        const auto is = [](BOOL v) { return yes(v) && returned(); };
        m.falling = is(PED::IS_PED_FALLING(p));
        m.upset = is(ENTITY::IS_ENTITY_DEAD(p)) || is(PED::IS_PED_RAGDOLL(p)) || is(TASK::IS_PED_GETTING_UP(p)) || is(PED::IS_PED_FLEEING(p)) ||
                  is(PED::IS_PED_IN_MELEE_COMBAT(p)) || is(PED::IS_PED_SHOOTING(p));
        if (m.upset || !placed(*s)) return m;
        const NativePose &post = posts_[entity].at;
        m.upset = std::hypot(s->pose.x - post.x, s->pose.y - post.y) > 2.f || std::abs(s->pose.z - post.z) > 1.5f;
        return m;
    }
    /// It stands with a player until `until` instead of going its way. True: this game runs it, so this game turns it.
    bool attend(uint64_t entity, uint64_t until) {
        Slot *s = slotOf(entity);
        if (!s || s->role != WorldEntityV1::roleOwner || s->bound || s->seated) return false;
        if (const uint64_t now = GetTickCount64(); placed(*s) && (s->hold.lifted() || !s->hold.free(now, [&] { return groundUnder(*s, now); }))) return false;
        s->attendUntil = until;
        return true;
    }
    /// One who has to stay frozen (PostHold::lifted) looks at (x, y) until `until`, still frozen. True: this game turns them.
    bool attendFrozen(uint64_t entity, uint64_t until, float x, float y) {
        Slot *s = slotOf(entity);
        if (!s || s->role != WorldEntityV1::roleOwner || s->bound || s->seated || !placed(*s) || !s->hold.lifted() || !s->hold.frozen()) return false;
        s->turn.look(npc::FrozenTurn::towards(s->pose.x, s->pose.y, x, y), until);
        return true;
    }
    // ---- Super strength (power_moves_host.inl) ----
    bool ownedPed(uint64_t entity, Ped &ped) {
        Slot *s = slotOf(entity);
        return s && s->role == WorldEntityV1::roleOwner && shownPed(entity, ped);
    }
    bool shownPed(uint64_t entity, Ped &ped) {
        Slot *s = slotOf(entity);
        if (!s || !s->live || s->bound || s->leavingFrom) return false;
        ped = pedOf(*s);
        return ped.valid();
    }
    /// No task and no following until then: it lies, flies or is carried.
    void knocked(uint64_t entity, uint64_t until) {
        Slot *s = slotOf(entity);
        if (!s) return;
        s->limpUntil = std::max(s->limpUntil, until);
        s->task = npc::Task::none;  // its own task is given again afterwards
        s->tasked = false;
        s->walk = {};
        if (s->hold.frozen() || placed(*s)) {  // it stood frozen on its post
            ENTITY::FREEZE_ENTITY_POSITION(s->ped, FALSE);
            (void)returned();
            s->hold.thrown(until);
        }
        s->smooth.reset();
    }
    /// Damage a power did to a person this game runs, credited to `attacker` (a player entity), as ownedFights does it.
    void hurt(uint64_t entity, int damage, uint64_t attacker, uint64_t now) {
        Slot *s = slotOf(entity);
        if (!s || s->role != WorldEntityV1::roleOwner || s->policy != 2 || !s->ped.valid() || damage <= 0) return;
        PED::APPLY_DAMAGE_TO_PED(s->ped, damage, 0, Entity{}, FALSE, Hash(fight::HitWeapon::unarmed));
        if (!returned()) {
            const int hp = ENTITY::GET_ENTITY_HEALTH(s->ped);
            if (!returned()) return;
            ENTITY::SET_ENTITY_HEALTH(s->ped, std::max(0, hp - damage), Entity{}, FALSE, FALSE);
            if (!returned()) return;
        }
        s->killer.damaged(attacker, now);
    }
    /// Everybody shown here who is not dead or in a car: f(entity, ped).
    template <class F> void forEachStanding(F &&f) {
        for (auto &s : slots_) {
            const auto *e = entry(s.entity);
            if (!e || !s.live || s.bound || s.seated || s.leavingFrom || e->state == 4) continue;
            if (const Ped p = pedOf(s); p.valid()) f(s.entity, p);
        }
    }
    /// OutfitHost: each live NPC ped with its model and the outfit hash of its look (creator_outfits.hpp), when known.
    template <class F> void forEachDressable(F &&f) const {
        for (const auto &s : slots_)  // not a native clerk this game adopted, nor a copy of one (its outfit is unknown)
            if (s.live && s.ped.valid() && !s.bound && s.look != 0xFFFFFFFFu) f(s.entity, s.ped, s.model, creatorOutfitAt(s.model, s.look));
    }
};
#else
struct NpcHost {
    bool nearestOwnedWitness(float, float, float, uint64_t &, float &) const { return false; }
    void pushWitness(uint64_t, uint64_t, uint8_t, float, float, float, uint64_t) {}
    void zoneSample(bool, uint64_t, float, float, float, uint64_t) {}
    npc::VhLimits vhLimits() const { return {}; }
    bool strict() const { return false; }
    bool inSight(const Vector3 &, bool = false) { return true; }
    bool serverPolice() const { return false; }
    unsigned livePeds() const { return 0; }
    Ped reactingPed(uint64_t) { return {}; }
    InteractCalm::Mood mood(uint64_t) { return {}; }
    bool attend(uint64_t, uint64_t) { return false; }
    bool attendFrozen(uint64_t, uint64_t, float, float) { return false; }
    bool ownedPed(uint64_t, Ped &) { return false; }
    bool shownPed(uint64_t, Ped &) { return false; }
    void knocked(uint64_t, uint64_t) {}
    void hurt(uint64_t, int, uint64_t, uint64_t) {}
    template <class F> void forEachStanding(F &&) {}
    template <class F> void setCarLookup(F &&) {}
    template <class F> void setDressedCheck(F &&) {}
    bool frame(const CharacterCapture &) { return false; }
    void census(unsigned *, unsigned &, float, unsigned * = nullptr) const {}
    bool hasRecord() const { return false; }
    unsigned nearReleases() const { return 0; }
    void laneSample(float, float, float, float, float, uint64_t) {}
    bool surveyedLot(uint64_t, uint64_t) const { return false; }
    void parkingSample(float, float, float, float) {}
    void setCopsOff(bool) {}
    bool applyGate(const CharacterCapture &, float, bool = false) { return false; }
    template <class F> void forEachDressable(F &&) const {}
    const NpcCombatV1 *combatRecord() const { return nullptr; }
    bool crewDispatchOff() const { return false; }
    void robberyFlag(uint32_t, bool) {}
    bool releaseAdopted() { return true; }
};
#endif
static NpcHost *npcHost = nullptr;  // the callback's, for OutfitHost (set in callback(), on the script fiber)
