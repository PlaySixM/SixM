// SixM weapon sync (0.2.43), the game side. Included by vicehook_callback.cpp on the ViceHook script fiber, after
// RemoteReservations and replica_peds.inl.
//
//   * Capture (the local player, step 1). At the outer loop's pace (about 20 Hz): the weapon in hand (or the last one
//     drawn while it is holstered), drawn, aiming, reloading, in a vehicle, hand to hand, and while aiming the aim: the
//     gameplay camera's ray against the world (one shape test a tick), turned into a direction and distance from the
//     player's chest, and the replica aimed at by its server identity. Every frame while armed or aiming: shots
//     (IS_PED_SHOOTING) and reloads (IS_PED_RELOADING's rising edge) are counted. Published as WeaponObservation for the
//     client (weapon_observation.hpp); "SixM local_weapon ..." is logged on every change.
//   * Viewer (step 5). Every frame: each remote player's state from RemoteWeaponsV1 drives that player's replica through
//     the planner (remote_weapons.hpp): give (one of the game's four loadout collections until ViceHook exports an
//     arbitrary give, step 6), equip or holster, aim while moving (the replica's travel task is taken over meanwhile,
//     WeaponGate), a cosmetic shot per new shot, reload, and reset on death, a vehicle or a new replica.
//   * The local player is never hurt by a replica's shot. The cosmetic shot is a damage-0 single bullet that ignores the
//     local player (FireMode::blank); replicas are put in a SixM relationship group the local player cannot be damaged
//     by, and fire blanks; and for a moment after any cosmetic shot a health drop the game blames on a replica is written
//     back at once (ReplicaDamageGuard). A real weapon discharge is only used once step 0 confirms the immunity.
//
// Every native below that SixM did not call before 0.2.43 is marked IN-GAME CHECK: it is a guess from NativeDB labels,
// rage.tools and Kerosene's notes, and WEAPONS.md "Step 0 probe list" says how to settle it. A native that fails once
// (the call does not return) is logged and not used again this session; the feature then falls back as the design says.
class WeaponHost {
    // Verified in SixM before 0.2.43 (combat_host.inl, creator_host.inl, vicehook_callback.cpp, furniture_host.inl).
    static constexpr uint64_t kCurrentWeapon = 0x465FE2ABC5781BB4ull;     // GET_CURRENT_PED_WEAPON(ped, Hash*, int, BOOL)
    static constexpr uint64_t kGiveCollection = 0x338DA2FB7665FB50ull;    // _GIVE_WEAPON_COLLECTION_TO_PED(ped, loadout, "loadout")
    static constexpr uint64_t kInfiniteClip = 0x494358BE0455E1F9ull;      // SET_PED_INFINITE_AMMO_CLIP(ped, BOOL)
    static constexpr uint64_t kShapeResult = 0xAEF704E212175383ull;       // GET_SHAPE_TEST_RESULT
    static constexpr uint64_t kClearPedTasks = 0xE9500D321E10C3EDull;     // CLEAR_PED_TASKS(Ped, BOOL, BOOL) (social_host.inl)
    static constexpr uint64_t kEntityCoords = 0x6C660BB25792A0F9ull;      // GET_ENTITY_COORDS(Entity, BOOL)
    // IN-GAME CHECK (unverified on this build, WEAPONS.md 3a).
    static constexpr uint64_t kCarrying = 0x2BD74AAD0D65E791ull;          // IS_PED_CARRYING_WEAPON(ped, Hash)
    static constexpr uint64_t kHasWeapon = 0x770BD74372134FD0ull;         // HAS_PED_GOT_WEAPON(ped, Hash, int, BOOL)
    static constexpr uint64_t kReloading = 0x739BA6AEDB4EFF39ull;         // IS_PED_RELOADING(ped)
    static constexpr uint64_t kHolstered = 0x272EFAD142263DCAull;         // _IS_PED_CURRENT_WEAPON_HOLSTERED(ped)
    static constexpr uint64_t kAimAtCoord = 0xC7A4753FEECEA54Cull;        // TASK_GO_TO_COORD_WHILE_AIMING_AT_COORD
    static constexpr uint64_t kShootBullet = 0xF485D0741C588BD1ull;       // SHOOT_SINGLE_BULLET_BETWEEN_COORDS_IGNORE_ENTITY
    static constexpr uint64_t kMakeReload = 0x008104EC861E1AEEull;        // MAKE_PED_RELOAD(ped)
    static constexpr uint64_t kTaskReload = 0xA94632D29D2D6E90ull;        // TASK_RELOAD_WEAPON(ped, BOOL)
    static constexpr uint64_t kAddGroup = 0xD6A6DBC9C781CF9Aull;          // ADD_RELATIONSHIP_GROUP(name, Hash*)
    static constexpr uint64_t kSetGroup = 0x7D62226D37F58B53ull;          // SET_PED_RELATIONSHIP_GROUP_HASH(ped, Hash)
    static constexpr uint64_t kImmuneToGroup = 0x79B61FEAF10E504Eull;     // SET_ENTITY_CAN_BE_DAMAGED_BY_RELATIONSHIP_GROUP
    static constexpr uint64_t kBlanks = 0x6DD4FCE4589628ACull;            // SET_PED_CHANCE_OF_FIRING_BLANKS(ped, float, float)
    static constexpr uint64_t kWeaponEntity = 0x650F4A03C4C6F56Cull;      // GET_CURRENT_PED_WEAPON_ENTITY_INDEX(ped, int)

    // ---- capture ----
    RecordChannel<WeaponObservation> channel;
    bool channelTried{}, channelOpen{};
    WeaponObservation rec{};
    Ped lastPed{};
    uint32_t lastDrawn{};
    bool reloadingNow{};
    WeaponObservation logged{};
    bool holsterFailed{}, reloadFailed{}, probeFailed{};
    ULONGLONG nextLocalLog{};

    // ---- viewer ----
    HeldChannel<RemoteWeaponsV1> remoteChannel;
    RemoteWeaponsV1 remote{};
    struct Remote {
        RemoteWeaponPlan plan;
        uint64_t bodySerial{};  // Local to this plan. Compare the entire handle before advancing.
        Ped ped{};
        Vector3 aimAt{}, goalAt{};
        bool grouped{};
        ULONGLONG seen{}, nextCheck{};
        std::uint8_t lastShots{}, lastReloads{};
        std::uint32_t lastWeapon{};
    };
    std::map<uint64_t, Remote> remotes_;
    LoadoutCache loadouts;
    ReplicaDamageGuard guard;
    std::vector<Ped> firedBy;  // replicas that made a cosmetic shot within the guard's window
    Hash group{};
    bool groupTried{}, groupOk{}, immunityFailed{}, blanksFailed{}, carriedFailed{}, aimFailed{}, shootFailed{}, reloadTaskFailed{};
    ULONGLONG nextImmunity{}, nextViewerLog{};
    std::set<uint32_t> giveFailLogged;
    uint64_t gives{}, equips{}, holsters{}, aimStarts{}, aimRetargets{}, fired{}, dropped{}, reloads{}, resets{}, undone{};
    // IN-GAME CHECK: until step 0 confirms that SET_ENTITY_CAN_BE_DAMAGED_BY_RELATIONSHIP_GROUP keeps replica bullets off
    // the local player, a cosmetic shot is never a real discharge (chooseFireMode).
    static constexpr bool kImmunityConfirmed = false;

    static bool yes(BOOL v) { return (uint32_t(v) & 0xFF) != 0; }
    static Vector3 coordsOf(const Entity &e, bool &ok) {
        const Vector3 v = vh::invoke<Vector3>(kEntityCoords, e, FALSE);
        ok = returned() && std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        return v;
    }
    void say(const char *line) { logLine(line); }

    void publish(ULONGLONG now) {
        if (!channelTried) { channelTried = true; channelOpen = channel.open(GetCurrentProcessId(), true); }
        if (!channelOpen) return;
        rec.version = WeaponObservation::currentVersion;
        rec.pid = GetCurrentProcessId();
        rec.stamp = now;
        channel.transfer(rec, true);
    }
    /// The replica (if any) standing where `e` stands: by position, as combat matches them (combat_host.inl replicaAt).
    template <class Remotes> static bool replicaAt(const Remotes &remotes, const Entity &e, RemoteIdentity &out) {
        if (!e.valid()) return false;
        bool ok = false;
        const Vector3 at = coordsOf(e, ok);
        if (!ok) return false;
        float best = 0.75f;
        bool found = false;
        remotes.forEachRemote([&](const RemoteIdentity &id, Vector3 p) {
            const float d = std::hypot(p.x - at.x, p.y - at.y, p.z - at.z);
            if (d < best) { best = d; out = id; found = true; }
        });
        return found;
    }
    /// The local player's state, read at the outer loop's pace. `ped`: the player's ped (alive or not).
    template <class Remotes> void readLocal(const Ped &ped, const Remotes &remotes) {
        if (!(ped == lastPed)) { lastPed = ped; lastDrawn = 0; }  // another character: its own weapons
        alignas(16) uint64_t current[2] = {};
        vh::invoke<uint64_t>(kCurrentWeapon, ped, current, 0, FALSE);
        uint32_t hand = returned() ? static_cast<uint32_t>(current[0]) : 0u;
        const Hash unarmed = WEAPON::_GET_DEFAULT_UNARMED_WEAPON_HASH(ped);
        if (returned() && hand == unarmed) hand = 0;
        // IN-GAME CHECK: what GET_CURRENT_PED_WEAPON returns while a gun is holstered (the unarmed hash, or the gun). The
        // holstered reading decides when it can be read.
        bool drawn = hand != 0;
        if (drawn && !holsterFailed) {
            const BOOL holstered = vh::invoke<BOOL>(kHolstered, ped);
            if (!returned()) { holsterFailed = true; say("SixM weapon: _IS_PED_CURRENT_WEAPON_HOLSTERED unavailable; drawn = a weapon in hand"); }
            else if (yes(holstered)) drawn = false;
        }
        if (hand) lastDrawn = hand;
        rec.weapon = hand ? hand : lastDrawn;
        uint32_t flags = drawn ? WeaponState::drawn : 0u;
        const int player = PLAYER::GET_PLAYER_INDEX();
        const bool playerOk = returned();
        Entity aimed{};
        bool aiming = false;
        if (playerOk) {
            aiming = yes(PLAYER::IS_PLAYER_FREE_AIMING(player)) && returned();
            if (PLAYER::GET_ENTITY_PLAYER_IS_FREE_AIMING_AT(player, reinterpret_cast<Any>(&aimed)) && returned() && aimed.valid()) aiming = true;
            else {
                aimed = Entity{};
                if (PLAYER::GET_PLAYER_TARGET_ENTITY(player, reinterpret_cast<Any>(&aimed)) && returned() && aimed.valid()) aiming = true;  // lock-on
                else aimed = Entity{};
            }
        }
        const bool inVehicle = yes(PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE)) && returned();
        const bool meleeNow = yes(PED::IS_PED_IN_MELEE_COMBAT(ped)) && returned();
        if (aiming) flags |= WeaponState::aiming;
        if (reloadingNow) flags |= WeaponState::reloading;
        if (inVehicle) flags |= WeaponState::inVehicle;
        if (meleeNow) flags |= WeaponState::melee;
        rec.flags = flags;
        rec.aimEntity = rec.aimGeneration = 0;
        rec.aimYawDeg = rec.aimPitchDeg = rec.aimDist = 0;
        if (!aiming || inVehicle) return;
        RemoteIdentity target{};
        if (replicaAt(remotes, aimed, target)) {
            rec.aimEntity = target.entity;
            rec.aimGeneration = target.generation;
        }
        // The aim: the gameplay camera's ray (rotations are radians on this build, furniture_host.inl) against the world,
        // ignoring the player; the direction and distance from the player's chest to where it hits (or 50 m along it).
        bool ok = false;
        const Vector3 me = coordsOf(ped, ok);
        if (!ok) return;
        const Vector3 cam = CAM::GET_GAMEPLAY_CAM_COORD();
        if (!returned()) return;
        const Vector3 rot = CAM::GET_GAMEPLAY_CAM_ROT(2);
        if (!returned() || !std::isfinite(rot.x) || !std::isfinite(rot.z)) return;
        const float dx = -std::sin(rot.z) * std::cos(rot.x), dy = std::cos(rot.z) * std::cos(rot.x), dz = std::sin(rot.x);
        Vector3 to{cam.x + dx * 150.f, cam.y + dy * 150.f, cam.z + dz * 150.f};
        Vector3 hit{cam.x + dx * defaultAimM, cam.y + dy * defaultAimM, cam.z + dz * defaultAimM};
        bool hitKnown = false;
        if (!probeFailed) {
            const int h = SHAPETEST::START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE(cam, to, -1, ped, 7);
            if (!returned()) {
                probeFailed = true;
                say("SixM weapon: aim shape test unavailable; viewers aim 50 m along the camera");
            } else {
                alignas(16) uint64_t got[2] = {}, end[2] = {}, normal[2] = {}, ent[2] = {};
                const auto st = vh::invoke<uint32_t>(kShapeResult, h, got, end, normal, ent, FALSE);
                if (returned() && st == 2 && (got[0] & 0xFF)) {
                    Vector3 at{};
                    std::memcpy(&at, end, sizeof(Vector3));
                    if (std::isfinite(at.x) && std::isfinite(at.y) && std::isfinite(at.z)) { hit = at; hitKnown = true; }
                }
            }
        }
        const Vector3 chest{me.x, me.y, me.z + 0.5f};  // IN-GAME CHECK: GET_ENTITY_COORDS of a ped is about its pelvis
        float yaw = 0, pitch = 0;
        if (!weapon::angles(hit.x - chest.x, hit.y - chest.y, hit.z - chest.z, yaw, pitch)) return;
        rec.aimYawDeg = yaw;  // clockwise from +Y, as the captured heading (CharacterCapture)
        rec.aimPitchDeg = pitch;
        rec.aimDist = hitKnown ? std::hypot(hit.x - chest.x, hit.y - chest.y, hit.z - chest.z) : 0.f;
    }
    void logLocal(ULONGLONG now) {
        const bool changed = rec.weapon != logged.weapon || (rec.flags & ~uint32_t(WeaponState::reloading)) != (logged.flags & ~uint32_t(WeaponState::reloading)) ||
                             rec.reloads != logged.reloads || rec.aimEntity != logged.aimEntity;
        if (!changed && !(rec.shots != logged.shots && now >= nextLocalLog)) return;
        nextLocalLog = now + 1000;
        logged = rec;
        char line[240];
        std::snprintf(line, sizeof line, "SixM local_weapon weapon=%08X flags=%u shots=%u reloads=%u aim_yaw=%.1f aim_pitch=%.1f aim_dist=%.1f aim_entity=%llu",
                      unsigned(rec.weapon), unsigned(rec.flags), unsigned(rec.shots), unsigned(rec.reloads), double(rec.aimYawDeg),
                      double(rec.aimPitchDeg), double(rec.aimDist), (unsigned long long)rec.aimEntity);
        say(line);
    }

    // ---- viewer ----
    /// The SixM replica group and the local player's immunity to it (IN-GAME CHECK: ADD_RELATIONSHIP_GROUP's arguments and
    /// whether SET_ENTITY_CAN_BE_DAMAGED_BY_RELATIONSHIP_GROUP holds bullets off; the guard below covers it meanwhile).
    void keepImmunity(const Ped &me, ULONGLONG now) {
        if (!groupTried) {
            groupTried = true;
            alignas(16) uint64_t cell[2] = {};
            const BOOL made = vh::invoke<BOOL>(kAddGroup, "SIXM_REPLICAS", cell);
            groupOk = returned() && cell[0];
            group = groupOk ? Hash(cell[0]) : Hash{};
            char line[120];
            std::snprintf(line, sizeof line, "SixM weapon: replica group %s (%08X, returned %d)", groupOk ? "made" : "unavailable", unsigned(group), int(yes(made)));
            say(line);
        }
        if (!groupOk || immunityFailed || now < nextImmunity) return;
        nextImmunity = now + 2000;  // the local ped can change (a story switch, the creator)
        vh::invoke<void>(kImmuneToGroup, me, FALSE, group);
        if (!returned()) { immunityFailed = true; say("SixM weapon: replica-group immunity unavailable; the damage guard alone protects the player"); }
    }
    void prepareReplica(Remote &r) {
        if (r.grouped) return;
        r.grouped = true;
        if (groupOk) vh::invoke<void>(kSetGroup, r.ped, group);
        vh::invoke<void>(kInfiniteClip, r.ped, TRUE);  // it fires and never reloads on its own (verified on the local player)
        if (!blanksFailed) {
            vh::invoke<void>(kBlanks, r.ped, 1.f, 1.f);
            if (!returned()) { blanksFailed = true; say("SixM weapon: SET_PED_CHANCE_OF_FIRING_BLANKS unavailable"); }
        }
    }
    int carries(const Ped &ped, uint32_t weapon) {
        if (!carriedFailed) {
            const BOOL c = vh::invoke<BOOL>(kCarrying, ped, Hash(weapon));
            if (returned()) return yes(c) ? 1 : 0;
            carriedFailed = true;
            say("SixM weapon: IS_PED_CARRYING_WEAPON unavailable; HAS_PED_GOT_WEAPON decides");
        }
        const BOOL h = vh::invoke<BOOL>(kHasWeapon, ped, Hash(weapon), 0, FALSE);
        return returned() ? (yes(h) ? 1 : 0) : -1;
    }
    static Vector3 aimPoint(const Vector3 &chest, const RemoteWeaponSlot &s) {
        // The slot's yaw is a game heading (radians, counter-clockwise from +Y: forward = (-sin, cos)).
        const float cp = std::cos(s.aimPitch);
        return {chest.x - std::sin(s.aimYaw) * cp * s.aimDist, chest.y + std::cos(s.aimYaw) * cp * s.aimDist, chest.z + std::sin(s.aimPitch) * s.aimDist};
    }
    /// The aim-while-moving task toward where the replica's movement driver would take it. IN-GAME CHECK: the argument
    /// list (natives.h: ped, goal, aim, float, float, int, int, Hash, Entity; read as blend, target radius, two flags,
    /// firing pattern 0 = never fires on its own, ignore entity), and whether remotePedPresent nudges cancel it.
    template <class Remotes> void aim(const Remotes &remotes, uint64_t entity, Remote &r, const Vector3 &body, const Vector3 &target) {
        NativePose goal{};
        Vec3f velocity{};
        Vector3 to = body;
        float blend = 1.f;
        if (remotes.aimGoal(entity, goal, velocity)) {
            const float speed = std::hypot(velocity.x, velocity.y);
            if (speed > 0.3f) {
                to = {goal.x + velocity.x * 0.3f, goal.y + velocity.y * 0.3f, goal.z, 0};
                blend = PedFollow::gaitBlend(speed);
            }
        }
        if (aimFailed) return;
        vh::invoke<void>(kAimAtCoord, r.ped, to, target, blend, 0.5f, 0, 0, Hash{}, Entity{});
        if (!returned()) { aimFailed = true; say("SixM weapon: TASK_GO_TO_COORD_WHILE_AIMING_AT_COORD unavailable; remote players are shown without aiming"); }
        r.aimAt = target;
        r.goalAt = to;
    }
    void shoot(const Remote &r, const RemoteWeaponSlot &s, const Vector3 &chest, const Vector3 &target, const Ped &me, unsigned shots, ULONGLONG now) {
        const FireMode mode = chooseFireMode(kImmunityConfirmed, !shootFailed, false);
        if (mode != FireMode::blank) { dropped += shots; return; }
        // From the weapon's muzzle (its entity), else a little in front of the chest.
        Vector3 from{chest.x, chest.y, chest.z};
        const Entity gun = vh::invoke<Entity>(kWeaponEntity, r.ped, 0);
        bool ok = false;
        if (returned() && gun.valid()) {
            const Vector3 g = coordsOf(gun, ok);
            if (ok) from = g;
        }
        if (!ok) {
            const float dx = target.x - chest.x, dy = target.y - chest.y, dz = target.z - chest.z, n = std::max(0.01f, std::hypot(dx, dy, dz));
            from = {chest.x + dx / n * 0.6f, chest.y + dy / n * 0.6f, chest.z + dz / n * 0.6f, 0};
        }
        for (unsigned i = 0; i < shots; ++i) {
            // IN-GAME CHECK: the argument order on this build (natives.h: from, to, int damage, BOOL, Hash weapon, Entity
            // owner, BOOL audible, float speed, BOOL invisible, Entity ignore, Entity), damage 0, the local player ignored.
            vh::invoke<void>(kShootBullet, from, target, 0, TRUE, Hash(s.weapon), r.ped, TRUE, -1.f, FALSE, me, Entity{});
            if (!returned()) { shootFailed = true; say("SixM weapon: SHOOT_SINGLE_BULLET_BETWEEN_COORDS_IGNORE_ENTITY unavailable; no cosmetic shots"); return; }
            ++fired;
        }
        guard.fired(now);
        if (std::find(firedBy.begin(), firedBy.end(), r.ped) == firedBy.end()) firedBy.push_back(r.ped);
    }
    void reload(const Remote &r) {
        if (!reloadFailed) {
            vh::invoke<BOOL>(kMakeReload, r.ped);
            if (returned()) { ++reloads; return; }
            reloadFailed = true;
            say("SixM weapon: MAKE_PED_RELOAD unavailable; TASK_RELOAD_WEAPON instead");
        }
        if (reloadTaskFailed) return;
        vh::invoke<void>(kTaskReload, r.ped, TRUE);
        if (!returned()) { reloadTaskFailed = true; say("SixM weapon: TASK_RELOAD_WEAPON unavailable; reloads are not shown"); }
        else ++reloads;
    }
    void holster(const Ped &ped) {
        const Hash fists = WEAPON::_GET_DEFAULT_UNARMED_WEAPON_HASH(ped);
        if (returned() && fists) WEAPON::SET_CURRENT_PED_WEAPON(ped, fists, TRUE, 0, FALSE, FALSE, 0);
        ++holsters;
    }
    void releaseAll() {
        for (auto &[entity, r] : remotes_)
            if (r.plan.aiming() && r.ped.valid()) vh::invoke<void>(kClearPedTasks, r.ped, FALSE, FALSE);
        remotes_.clear();
        weaponGate.clear();
    }
    /// Cosmetic shots must never hurt the local player: a drop the game blames on a replica that fired is written back.
    void guardLocal(const Ped &me, ULONGLONG now) {
        if (!guard.active(now)) { firedBy.clear(); return; }
        const int health = ENTITY::GET_ENTITY_HEALTH(me);
        if (!returned()) return;
        bool byReplica = false;
        for (const auto &p : firedBy)
            if (yes(ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY(me, p, TRUE, FALSE)) && returned()) byReplica = true;
        const int restore = guard.frame(health, byReplica, now);
        if (byReplica) ENTITY::CLEAR_ENTITY_LAST_DAMAGE_ENTITY(me);
        if (restore > 0) {
            ENTITY::SET_ENTITY_HEALTH(me, restore, Entity{}, FALSE, FALSE);
            ++undone;
            char line[120];
            std::snprintf(line, sizeof line, "SixM weapon: a replica's shot hurt the player (%d -> %d): undone", restore, health);
            say(line);
        }
    }

  public:
    const RemoteWeaponsV1 *combatView(const CharacterCapture &capture) const {
        return capture.available && remote.validFor(capture.record.epoch, capture.interval, GetTickCount64()) &&
               permittedNow() ? &remote : nullptr;
    }

    /// The outer loop's pass (about 20 times a second): the local player's state, published.
    template <class Remotes> void update(const CharacterCapture &capture, const Remotes &remotes) {
        const auto now = GetTickCount64();
        if (!capture.available) {
            rec.interval = 0;
            publish(now);
            return;
        }
        rec.interval = capture.interval;
        rec.epoch = capture.record.epoch;
        const auto ped = PLAYER::PLAYER_PED_ID();
        if (!returned() || !ped.valid() || ped != capture.last) { publish(now); return; }
        readLocal(ped, remotes);
        publish(now);
        logLocal(now);
    }

    /// Every game frame while the local player is armed or aiming, or a remote player's weapon shows: shots and reloads
    /// of the local player, and the remote players' replicas. Returns whether it needs the next frame.
    template <class Remotes> bool frame(const CharacterCapture &capture, const Remotes &remotes) {
        const auto now = GetTickCount64();
        bool needed = false;
        const auto me = PLAYER::PLAYER_PED_ID();
        const bool meOk = returned() && me.valid();
        // The local player's shots and reloads (step 1): one frame each.
        if (capture.available && meOk && me == capture.last && rec.interval) {
            bool armed = yes(WEAPON::IS_PED_ARMED(me, 7)) && returned();  // any weapon (7: melee, guns, explosives)
            if (!armed) {
                const int player = PLAYER::GET_PLAYER_INDEX();
                armed = returned() && yes(PLAYER::IS_PLAYER_FREE_AIMING(player)) && returned();
            }
            if (armed || reloadingNow) {
                needed = true;
                bool changed = false;
                if (yes(PED::IS_PED_SHOOTING(me)) && returned()) { ++rec.shots; changed = true; }  // IN-GAME CHECK: one frame per shot
                if (!reloadFailed) {
                    const BOOL r = vh::invoke<BOOL>(kReloading, me);
                    if (!returned()) { reloadFailed = true; say("SixM weapon: IS_PED_RELOADING unavailable; reloads are not sent"); }
                    else {
                        const bool now_ = yes(r);
                        if (now_ && !reloadingNow) { ++rec.reloads; changed = true; }
                        if (now_ != reloadingNow) changed = true;
                        reloadingNow = now_;
                    }
                }
                rec.flags = reloadingNow ? (rec.flags | WeaponState::reloading) : (rec.flags & ~uint32_t(WeaponState::reloading));
                if (changed) publish(now);
            }
        }

        // The remote players' replicas (step 5).
        weaponGate.clear();
        remoteChannel.read(GetCurrentProcessId(), remote);  // on contention the previous one serves
        if (!capture.available || !meOk || !remote.validFor(capture.record.epoch, capture.interval, now) || !permittedNow()) {
            if (!remotes_.empty()) releaseAll();
            return needed;
        }
        bool meAt = false;
        const Vector3 mine = coordsOf(me, meAt);
        if (remote.count) keepImmunity(me, now);
        for (std::uint32_t k = 0; k < remote.count && k < remote.slots.size(); ++k) {
            const auto &s = remote.slots[k];
            if (!s.entity) continue;
            auto found = remotes_.find(s.entity);
            if (found == remotes_.end()) {
                if (!s.weapon) continue;  // nothing to show yet
                found = remotes_.emplace(s.entity, Remote{}).first;
            }
            auto &r = found->second;
            r.seen = now;
            // A holstered weapon with nothing happening is looked at ten times a second, not every frame.
            const bool quiet = !r.plan.aiming() && !(s.flags & (WeaponState::drawn | WeaponState::aiming)) && s.shots == r.lastShots &&
                               s.reloads == r.lastReloads && s.weapon == r.lastWeapon && r.plan.inHand() == 0 && !r.plan.wantsCarried();
            if (quiet && now < r.nextCheck) continue;
            r.nextCheck = now + 100;
            r.lastShots = s.shots;
            r.lastReloads = s.reloads;
            r.lastWeapon = s.weapon;
            Ped ped = replicaPeds.resolve(remotes, s.entity, {me});
            bool alive = true, onFoot = true, inReach = true;
            Vector3 body{};
            if (ped.valid()) {
                bool ok = false;
                body = coordsOf(ped, ok);
                if (!ok) ped = Ped{};
                else {
                    alive = !(yes(ENTITY::IS_ENTITY_DEAD(ped)) && returned());
                    onFoot = !(yes(PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE)) && returned());
                    inReach = !meAt || std::hypot(body.x - mine.x, body.y - mine.y, body.z - mine.z) <= pedNearM;
                }
            }
            if (!inReach) ped = Ped{};  // far replicas are left alone (pedNearM, as smooth sync)
            const bool pedChanged = !(ped == r.ped);
            if (pedChanged) {
                r.ped = ped;
                r.grouped = false;
                if (++r.bodySerial == 0) ++r.bodySerial;
            }
            if (ped.valid()) prepareReplica(r);
            const Vector3 chest{body.x, body.y, body.z + 0.5f};
            const Vector3 target = s.aimsAtViewer && meAt ? Vector3{mine.x, mine.y, mine.z + 0.5f} : aimPoint(chest, s);
            WeaponFrame f;
            f.now = now;
            f.ped = ped.valid() ? r.bodySerial : 0;
            f.alive = alive;
            f.onFoot = onFoot;
            f.carried = ped.valid() && r.plan.wantsCarried() ? carries(ped, s.weapon) : -1;
            f.epoch = s.epoch;
            f.weapon = s.weapon;
            f.flags = s.flags;
            f.shots = s.shots;
            f.reloads = s.reloads;
            f.aimMoved = std::hypot(target.x - r.aimAt.x, target.y - r.aimAt.y, target.z - r.aimAt.z) > 0.5f ||
                         std::hypot(body.x - r.goalAt.x, body.y - r.goalAt.y) > 0.5f;
            const bool wasAiming = r.plan.aiming();
            const auto a = r.plan.step(f, loadouts);
            if (const int learned = r.plan.takeLearned(); learned >= 0) loadouts.learned(s.weapon, learned);
            if (a.reset && r.ped.valid()) {
                // Only an aim task of ours is ended, and only on foot and alive: a seat or a death must not be cleared.
                if (wasAiming && alive && onFoot && !pedChanged) vh::invoke<void>(kClearPedTasks, r.ped, FALSE, FALSE);
                if (!pedChanged) holster(r.ped);
                ++resets;
            }
            if (!ped.valid()) continue;
            if (a.giveLoadout >= 0) {
                // v1: a loadout collection (verified on the local player; Kerosene gave them to NPCs). IN-GAME CHECK on a
                // replica, and whether the replica's model (Jason, Lucia) limits what it can carry. v2: ViceHook's give.
                vh::invoke<void>(kGiveCollection, ped, Hash(weaponJoaat(weaponLoadouts[std::size_t(a.giveLoadout)])), Hash(weaponJoaat("loadout")));
                ++gives;
            }
            if (a.giveFailed && giveFailLogged.insert(s.weapon).second) {
                char line[140];
                std::snprintf(line, sizeof line, "SixM weapon: give failed hash=%08X how=loadouts entity=%llu (shown holstered; ViceHook's give is step 6)",
                              unsigned(s.weapon), (unsigned long long)s.entity);
                say(line);
            }
            if (a.holster) holster(ped);
            if (a.equip) {
                WEAPON::SET_CURRENT_PED_WEAPON(ped, Hash(a.equip), TRUE, 0, FALSE, FALSE, 0);
                ++equips;
            }
            if (a.aim == WeaponActions::Aim::start || a.aim == WeaponActions::Aim::retarget) {
                aim(remotes, s.entity, r, body, target);
                if (a.aim == WeaponActions::Aim::start) ++aimStarts; else ++aimRetargets;
            } else if (a.aim == WeaponActions::Aim::stop) {
                vh::invoke<void>(kClearPedTasks, ped, FALSE, FALSE);  // its movement driver dispatches its travel again
            }
            if (a.hold) weaponGate.hold(s.entity);
            if (a.fire) shoot(r, s, chest, target, me, a.fire, now);
            if (a.fire || a.dropped) {  // crime witnesses: it fired now, shown or not
                if (remoteShotAt.size() > 256) remoteShotAt.clear();
                remoteShotAt[s.entity] = now;
            }
            dropped += a.dropped;
            if (a.reload) reload(r);
            if (a.hold || r.plan.inHand() || a.fire) needed = true;
        }
        // Players that left (or whose slot went): their replicas are given back.
        for (auto it = remotes_.begin(); it != remotes_.end();) {
            if (it->second.seen == now) { ++it; continue; }
            if (it->second.plan.aiming() && it->second.ped.valid()) vh::invoke<void>(kClearPedTasks, it->second.ped, FALSE, FALSE);
            it = remotes_.erase(it);
        }
        guardLocal(me, now);
        if (guard.active(now)) needed = true;
        if (now >= nextViewerLog && (gives || fired || aimStarts || undone)) {
            nextViewerLog = now + 10000;
            char line[320];
            std::snprintf(line, sizeof line,
                          "SixM weapons: remotes=%zu gives=%llu equips=%llu holsters=%llu aims=%llu retargets=%llu fired=%llu dropped=%llu reloads=%llu resets=%llu undone=%llu",
                          remotes_.size(), gives, equips, holsters, aimStarts, aimRetargets, fired, dropped, reloads, resets, undone);
            say(line);
        }
        return needed;
    }
};
