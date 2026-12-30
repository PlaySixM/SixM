// Shared traffic and parked cars (0.2.43 stages 5-6), the game
// side. Included by vicehook_callback.cpp on the ViceHook script fiber after vehicle_host.inl and npc_host.inl. The rules
// are traffic_roles.hpp's (tested headless); this file only talks to ViceHook, the game and the two client channels.
//
// Every frame: reads SixMWorldVehiclesV1.<pid>; moves replica cars toward the client's pose (VehicleFollow, velocity
// steered, once the car's handle is known; else a placement each frame); the strict density gate (0.2.43 fix 2).
// Every 50 ms: the lifecycle. Each server car gets a ViceHook vehicle ticket (traffic::carKey), an NPC car with a driver
// model also a ped ticket (traffic::driverKey) seated with remoteVehicleSeat at -1 once both are live. Owners first,
// then nearest, one creation a pass, at most two in flight. Role changes are in place (no re-creation): an owner's
// driver is given TASK_VEHICLE_DRIVE_WANDER + SET_DRIVE_TASK_CRUISE_SPEED; a replica's driver has its tasks cleared and
// the car is followed. The paint (WorldVehicleV1::look) goes on with LookApplier as for players' cars.
// Owned cars: read every 50 ms (remoteVehicleRead; attitude from GET_ENTITY_ROTATION with the car's handle), reported
// at 10 Hz moving / 1 Hz still in SixMOwnedVehiclesV1.<pid> with the local player's claims (entering a server car, or
// hitting one while driving).
// Handles: ViceHook keeps them to itself. The driver's handle comes from remotePedHandle (ViceHook 0.2.43, optional),
// the car's from GET_VEHICLE_PED_IS_USING(driver) or, for a car the local player uses, the player's; each proven to be
// this ticket's car by model, script ownership and position (as OwnedVehicles::isCar). Without a handle: replicas are
// placed every frame, owners cannot drive (they stand, reported where they are).
// The vehicles the game lists near a ped (GET_PED_NEARBY_VEHICLES, about 50-66 m): the script array it writes a pointer
// to (vehicle_host.inl's layout, as Kerosene reads it; VISE entity-lifecycle 5 has the count at +0x08: the larger sane
// count of the two is used, slots past the real count are empty references and skipped). Shared by TrafficHost (handles)
// and AmbientSweep (ambient_sweep.inl). False: the native is unavailable.
struct AmbientNearby {
    static constexpr uint64_t kNearbyVehicles = 0x05DEF27D30079634ull;  // GET_PED_NEARBY_VEHICLES(Ped, Any)
    static bool readable(uint64_t p, size_t n) {
        if (p < 0x10000 || p + n < p) return false;
        MEMORY_BASIC_INFORMATION mi{};
        for (uint64_t q = p & ~0xFFFull; q < p + n; q += 0x1000)
            if (!VirtualQuery(reinterpret_cast<void *>(q), &mi, sizeof(mi)) || mi.State != MEM_COMMIT ||
                (mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) || !(mi.Protect & 0xEE))
                return false;
        return true;
    }
    static bool vehicles(const Ped &around, std::vector<Vehicle> &out) {
        alignas(16) uint64_t buf[8] = {};
        vh::invoke<void>(kNearbyVehicles, around, reinterpret_cast<Any>(buf));
        if (!returned()) return false;
        const uint64_t arr = buf[0];
        if (!readable(arr, 0x30)) return false;
        const auto *q = reinterpret_cast<const uint64_t *>(arr);
        const uint64_t a = q[1] & 0xFFFFFFFFull, b = q[2] & 0xFFFFFFFFull;
        const uint64_t count = std::max(a <= 512 ? a : 0, b <= 512 ? b : 0);
        if (!count) return !a && !b;
        if (!readable(arr + 0x28, size_t(count) * 16)) return false;
        for (uint64_t i = 0; i < count; ++i) {
            Vehicle e{};
            e.a = q[5 + i * 2];
            e.b = q[6 + i * 2];
            if (e.valid()) out.push_back(e);
        }
        return true;
    }
};
#if defined(VH_REMOTE_VEHICLE_VERSION) && defined(VH_REMOTE_PED_RESERVATION_VERSION)
class TrafficHost {
    using PedReserve = uint64_t (*)(VhReplicaKey);
    using PedCancel = void (*)(uint64_t);
    using PedState = VhPedState (*)(uint64_t);
    using PedSubmit = BOOL (*)(uint64_t, uint64_t, Vector3, float);
    using PedHandle = BOOL (*)(uint64_t, Ped *);
    using CarReserve = uint64_t (*)(VhReplicaKey);
    using CarSubmit = BOOL (*)(uint64_t, uint64_t, Vector3, float);
    using CarState = VhPedState (*)(uint64_t);
    using CarRead = BOOL (*)(uint64_t, VhVehicleView *);
    using CarPresent = BOOL (*)(uint64_t, Vector3, float);
    using CarCancel = void (*)(uint64_t);
    using CarSeat = BOOL (*)(uint64_t, uint64_t, int);
    PedReserve pedReserve_{};
    PedCancel pedCancel_{};
    PedState pedState_{};
    PedSubmit pedSubmit_{};
    PedHandle pedHandle_{};
    CarReserve carReserve_{};
    CarSubmit carSubmit_{};
    CarState carState_{};
    CarRead carRead_{};
    CarPresent carPresent_{};
    CarCancel carCancel_{};
    CarSeat carSeat_{};

    HeldChannel<WorldVehiclesV1> in_;
    HeldChannel<OwnedVehiclesReportV1> out_;
    WorldVehiclesV1 record_{};
    ambient::ResidentWindow residentWindow_{};
    bool usable_{};
    uint64_t epoch_{};

    struct Slot {
        uint64_t entity{}, model{}, driverModel{}, grant{}, carTicket{}, driverTicket{};
        uint32_t generation{}, driverOutfit{};
        uint8_t kind{}, role{}, intent{};
        float cruise{};
        uint32_t style{};
        uint8_t order{}, driveStyle{};  ///< intentDriveOrder
        float goX{}, goY{}, goZ{};
        sixm::drive::Backwards backwards{};
        bool plainStyle{};     ///< its style only made it reverse: DSN_Cruise from now on
        float braking{-1.f};   ///< a stop order: the speed it is brought down through (-1: not begun)
        bool wrecked{};
        unsigned wreckReads{};
        uint64_t wreckAt{}, orderAt{};
        bool carSubmitted{}, carLive{}, driverSubmitted{}, driverLive{}, seated{}, tasked{}, failed{};
        unsigned paintAttempts{};
        uint64_t retryPaintAt{};
        bool presetTried{};    ///< 0.2.48: its first preset was chosen (LookApplier::firstPreset)
        uint64_t presetAt{};   ///< when that went on (0: none)
        bool driverLeft{}, driverFled{}, driverQueued{};
        const char *creationStage{"model"};
        uint64_t liveAt{}, jackedAt{};
        uint64_t reservedAt{}, submittedAt{}, modelAt{}, driverModelAt{}, seatAt{}, lastPoseMs{}, nextResolve{};
        traffic::ReportState reportState{};
        Vehicle car{};
        Ped driver{};
        uint64_t handleAt{};  ///< when the car's handle was found (hide until painted)
        bool hidden{};        ///< kept invisible until its server look holds (vehicle_look_apply.hpp hideUntilPainted)
        uint64_t revealUntil{};  ///< owner's live test fix: the driver is made visible every pass until then
        Ped revealed{};          ///< the driver handle last made visible (a new handle is made visible at once)
        bool driverHidden{};     ///< r3 review fix 10: the driver is alpha-hidden with its car (traffic::hideDriver)
        bool driverWatchdog{};   ///< the watchdog had to show the driver: never hidden again on this slot
        Ped driverHiddenPed{};   ///< the handle driverHidden was applied to
        // 0.2.43 world-sync fix ("pops in out of nowhere"): shown with a fade (npc::fadeAlpha), car and seated driver.
        uint64_t fadeFrom{};
        bool fading{}, shownOnce{};
        /// World-sync audit: the handle came while the car was new (live < freshMs) or still hidden. A car the player has
        /// already seen without a handle (a parked car found within the nearby list's 50-66 m) is never hidden or faded:
        /// it was vanishing for up to 3 s right in front of the player.
        bool fresh{};
        bool openSpawn{};     ///< created where the player could see it (traffic::deferVisible)
        Vehicle lastHandle{}; ///< review fix 14: the handle the look and the hiding were last for
        NativePose pose{}, submittedPose{};
        uint64_t verifiedPoseAt{};
        float pitch{}, roll{};
        Vec3f velocity{};
        traffic::FirstSpeed speed{};  // its velocity is known since this game took it (traffic::publishable)
        VehicleFollow follow{};
        int ticketSeat{-2};
        bool ticketCurrent{};
        Vehicle doorCar{};        ///< the copy doorLocked was put on
        bool doorLocked{};        ///< driver's door (traffic::driverDoorLocked)
        uint64_t doorAt{};        ///< when it is put on again
        uint64_t carriedUntil{}, tumbleUntil{};  // power_moves_host.inl places it; it turns over as its owner's does
        NativePose parkedTarget{}, parkedObserved{};
        traffic::CorrectionProbe correction{};
        traffic::Astray astray{};
        bool droveOff{};
        traffic::RoadRecovery road{};
        traffic::RoadHeight height{};
        TargetSmoother smooth{};      // 0.2.43 smooth replicas: the led target without the sample-arrival jumps
        SampleYawRate yaw{};          // 0.2.43 smooth replicas: the turn rate its samples show (traffic sends none)
        MotionEstimator motion{};     // 0.2.43 smooth replicas: an owned car's velocity from QPC-timed reads
        uint64_t lookRev{};
        vlook::Look lookTarget{};
        LookApplier look{};
    };
    std::vector<Slot> slots_;
    VisibilityWatch visibility_;  // owner's live test fix: nothing this host shows stays hidden (visibility_watch.hpp)
    std::vector<Vehicle> nearbyCars_;  // the player's nearby vehicles, read at most once per lifecycle pass
    uint64_t nearbyAt_{};
    struct NearbyPose { Vehicle car; NativePose pose; };
    std::vector<NearbyPose> nearbyPoses_;
    bool positionsRead_{}, positionsOK_{};
    // First owner's paint wins: reads waiting for the next report.
    uint64_t nextParkingRead_{};
    std::vector<OwnedVehiclesReportV1::CarLook> paintReads_;
    // The local player toward a shared car (sent on its intents), and other players' replicas tasked for theirs.
    traffic::LocalEntering local_{};
    struct Rider { uint64_t player{}, car{}; uint8_t flags{}; int8_t seat{}; bool tasked{}; uint64_t since{}; };
    std::vector<Rider> riders_;
    bool saidNoEnterTask_{};
    struct Failed { uint64_t entity, grant, until; };
    std::vector<Failed> failed_;
    traffic::Claims claims_;
    traffic::Gate gate_;
    RotationUnits rotationUnits_;
    npc::Cadence life_{traffic::lifeEveryMs}, reads_{traffic::readEveryMs}, report_{traffic::movingReportMs}, stats_{npc::statsEveryMs};
    npc::Stats statsLine_{};
    uint64_t sequence_{};
    std::size_t reportCursor_{};
    bool reported_{}, saidNoHandle_{}, saidNoDrive_{}, gateFailed_{};
    // 0.2.43 fix 2 (strict): only the server's cars while it sends any (ambient_rules.hpp).
    ambient::Strict trafficStrict_{}, parkedStrict_{};
    traffic::LotArrival lotArrival_{};
    bool boatsOff_{}, trainsOff_{}, extrasFailed_{}, generatorFailed_{};
    uint64_t nextGenerators_{}, nextExtras_{}, nextRestore_{};
    leave::GeneratorAreas generatorsOff_;  // leave fix: the boxes whose parked-car generators the gate switched off
    static constexpr uint64_t createTimeoutMs = 15000;
    static constexpr uint64_t freshMs = 1500;  // world-sync audit: a handle this soon after live is a new car's
    bool nearbyOK_{};
    bool nearbyAt(const Ped &player, uint64_t now) {
        if (!nearbyAt_ || nearbyAt_ != now) {
            nearbyAt_ = now;
            positionsRead_ = false;
            nearbyCars_.clear();
            nearbyOK_ = AmbientNearby::vehicles(player, nearbyCars_);
        }
        return nearbyOK_;
    }
    static constexpr uint64_t kEntityModel = 0x6DEF2C9A2589560Cull;          // GET_ENTITY_MODEL (64-bit key)
    static constexpr uint64_t kBelongsToThisScript = 0x341ECCCD9DD4E67Full;  // DOES_ENTITY_BELONG_TO_THIS_SCRIPT

    static const char *roleName(uint8_t role) { return role == WorldVehicleV1::roleOwner ? "owned" : "replica"; }
    const WorldVehicleV1 *entry(uint64_t entity) const {
        if (!usable_) return nullptr;
        for (unsigned i = 0; i < record_.count && i < WorldVehiclesV1::capacity; ++i)
            if (record_.entries[i].entity == entity && traffic::isCar(record_.entries[i])) return &record_.entries[i];
        return nullptr;
    }
    void log(const char *what, const Slot &s, const char *detail = nullptr) {
        char line[300];
        std::snprintf(line, sizeof line, "SixM car %s entity=%llu kind=%u role=%s model=%016llX driver=%016llX outfit=%u car_ticket=%llu%s%s", what,
                      (unsigned long long)s.entity, unsigned(s.kind), roleName(s.role), (unsigned long long)s.model,
                      (unsigned long long)s.driverModel, s.driverOutfit, (unsigned long long)s.carTicket, detail ? " " : "", detail ? detail : "");
        logLine(line);
    }
    void dropDriver(Slot &s) {
        if (s.driverTicket && pedCancel_) pedCancel_(s.driverTicket);
        s.driverTicket = 0;
        s.driverSubmitted = s.driverLive = s.seated = s.tasked = false;
        s.driver = {};
        s.driverQueued = s.driverWatchdog = s.driverLeft = s.driverFled = false;
        s.seatAt = 0;
        s.driverHidden = false;  // its ped retires with the ticket
        s.driverHiddenPed = {};
    }
    void release(Slot &s, const char *why) {
        const NativePose viewer{me_.x, me_.y, me_.z, 0.f};
        NativePose target{};
        const NativePose *pending = s.carSubmitted ? &s.submittedPose : nullptr;
        if (!s.carLive && !pending) {
            if (const auto *e = entry(s.entity); e && e->generation == s.generation && e->model == s.model) {
                target = {e->x, e->y, e->z, 0.f};
                pending = &target;
            }
        }
        const auto range = traffic::releaseRange(haveViewer_ ? &viewer : nullptr, s.carLive,
            s.submittedPose, s.verifiedPoseAt, GetTickCount64(), pending);
        const bool closeBy = range.nearby && !curtainHeldNow();
        dropDriver(s);
        if (s.carTicket && carCancel_) carCancel_(s.carTicket);
        char detail[160];
        std::snprintf(detail, sizeof detail, "%s distance_m=%.0f%s source=%s", why, range.metres,
                      closeBy ? " NEAR" : "", range.source);
        log("released", s, detail);
        nearReleases_ += closeBy;
        unknownReleases_ += s.carLive && range.metres < 0.f;
        s.carTicket = 0;
    }
    unsigned nearReleases_{}, unknownReleases_{};
    unsigned snapAccepted_{}, snapBlocked_{}, snapRejected_{}, snapStreaming_{}, snapReads_{};
    unsigned travelQueued_{}, travelBlocked_{}, roadFrames_{};
    float maxResidual_{}, worstFlat_{}, worstDz_{};
    uint64_t worstCar_{}, worstAgeMs_{};
    NativePose worstAt_{}, worstGoal_{};
    Vector3 me_{};
    bool haveViewer_{};
    void releaseAll(const char *why) {
        for (auto &s : slots_) release(s, why);
        slots_.clear();
        failed_.clear();
        reportCursor_ = 0;
        local_ = {};
        claims_ = {};
        riders_.clear();
        paintReads_.clear();
        deferred_.clear();
        nextAmbientSubmit_ = 0;
        viewDeferred_.clear();
        viewSince_.clear();
    }
    void fail(Slot &s, const char *why) {
        if (s.role == WorldVehicleV1::roleOwner) failed_.push_back({s.entity, s.grant, GetTickCount64() + 1000});
        release(s, why);
        s.entity = 0;
    }
    static bool modelReady(uint64_t model, uint64_t &requestedAt, uint64_t now) {
        nativeInit(0x622A2E49ED7C4747ull);  // HAS_MODEL_LOADED
        nativePush64(model);
        const auto r = nativeCall();
        if (returned() && r && r[0]) return true;
        if (!requestedAt || now - requestedAt >= 1000) {
            nativeInit(0x9DB903CF05D701C5ull);  // REQUEST_MODEL
            nativePush64(model);
            nativePush64(0);
            nativeCall();
            requestedAt = now;
            if (returned()) ambientPressure.note(now, true);
        }
        return false;
    }
    /// Whether `v` is this slot's car: a vehicle of this script (ViceHook's), of its model, where its ticket reads it.
    bool isOurCar(const Slot &s, Vehicle v, const VhVehicleView &view) const {
        if (!v.valid()) return false;
        for (const auto &o : slots_)
            if (&o != &s && o.entity && o.car == v) return false;
        const bool exists = ENTITY::DOES_ENTITY_EXIST(v);
        if (!returned() || !exists) return false;
        const auto model = vh::invoke<uint64_t>(kEntityModel, v);
        if (!returned() || model != view.model) return false;
        const BOOL ours = vh::invoke<BOOL>(kBelongsToThisScript, v);
        if (!returned() || !(uint32_t(ours) & 0xFF)) return false;
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(v, FALSE);
        if (!returned()) return false;
        return std::hypot(at.x - view.position.x, at.y - view.position.y, at.z - view.position.z) < .5f;
    }
    /// The driver's handle (remotePedHandle), once; invincible and deaf to events (v0, as NPC pedestrians).
    Ped driverOf(Slot &s) {
        if (s.driver.valid() || !pedHandle_ || !s.driverLive) return s.driver;
        Ped p{};
        if (!pedHandle_(s.driverTicket, &p) || !p.valid()) return {};
        s.driver = p;
        ENTITY::SET_ENTITY_INVINCIBLE(p, TRUE);
        PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(p, TRUE);
        return p;
    }
    /// The car's handle: from its seated driver, else the car the local player uses. Checked every pass.
    void resolveCar(Slot &s, uint64_t now) {
        VhVehicleView view{};
        s.ticketCurrent = false;
        if (!s.carLive || !carRead_(s.carTicket, &view) || view.model != s.model) return;
        s.ticketSeat = view.localSeat;
        const auto current = readCarPose(view.position.x, view.position.y, view.position.z, view.headingRad);
        if (!current.valid()) return;
        s.ticketCurrent = true;
        if (s.role != WorldVehicleV1::roleReplica || s.ticketSeat == -1) s.correction = {};
        else if (const float residual = s.correction.observe(now, current); residual >= 0.f) {
            ++snapReads_;
            maxResidual_ = std::max(maxResidual_, residual);
        }
        s.submittedPose = current;
        s.verifiedPoseAt = now;
        if (s.car.valid() && isOurCar(s, s.car, view)) return;
        if (s.car.valid()) { s.car = {}; s.follow.reset(); }
        if (now < s.nextResolve) return;
        s.nextResolve = now + traffic::resolveAgainMs(now - s.liveAt);
        if (const Ped d = driverOf(s); d.valid()) {
            const Vehicle v = PED::GET_VEHICLE_PED_IS_USING(d, FALSE);
            if (returned() && isOurCar(s, v, view)) s.car = v;
        }
        const auto player = PLAYER::PLAYER_PED_ID();
        const bool playerOk = returned() && player.valid();
        if (!s.car.valid() && playerOk) {  // the car the local player uses, enters or jacks (GET_VEHICLE_PED_IS_USING covers entering)
            const Vehicle v = PED::GET_VEHICLE_PED_IS_USING(player, FALSE);
            if (returned() && isOurCar(s, v, view)) s.car = v;
        }
        // 0.2.43 fix (two-client test 2026-12-18: cars in another paint on the other screen): a car without a seated
        // driver (every parked car, a car whose driver is not seated yet) had no handle, so its paint was never put on
        // (nor read for the first look): the player's nearby vehicles too (vehicle_host.inl's proven scan, ~50-66 m).
        if (!s.car.valid() && playerOk) {
            if (!nearbyAt(player, now)) return;
            for (const auto &v : nearbyCars_)
                if (isOurCar(s, v, view)) { s.car = v; break; }
        }
        // Distant parked vehicles wait for an authenticated nearby handle.
        // The closest-vehicle native faulted during the two-client field test.
        if (s.car.valid()) {
            s.follow.reset();
            if (!(s.car == s.lastHandle)) {
                // Review fix 14: another copy (re-created, streamed in again): its paint is put on again and it is hidden
                // until it holds; the old copy's look and hiding said nothing about this one (the game's paint showed).
                s.look = {};
                s.hidden = false;
                s.fading = s.shownOnce = false;  // world-sync fix: the new copy fades in too
                // One created in view is on screen before its handle is known: hiding it now to fade it in would blink.
                const float metres = std::hypot(current.x - me_.x, current.y - me_.y, current.z - me_.z);
                const bool seen = haveViewer_ && npcHost && traffic::alreadySeen(now - s.liveAt, metres, true) &&
                                  npcHost->inSight({current.x, current.y, current.z - .3f});
                s.fresh = (!s.openSpawn && !seen && now - s.liveAt <= freshMs) || hiddenNow(s.car);
                s.handleAt = now;
                s.presetTried = false;  // another copy: built from the same preset again
                s.presetAt = 0;
                s.lastHandle = s.car;
            }
            log("handle_found", s);
        }
    }
    /// Owner AI: the driver drives on its own. IN-GAME CHECK: TASK_VEHICLE_DRIVE_WANDER(ped, vehicle, speed, style,
    /// false) and SET_DRIVE_TASK_CRUISE_SPEED as in GTA V (PROBES.md R3); ViceHook's resident peds are kinematic and may
    /// be frozen (as npc_host.inl wander()), the car too: both unfrozen first.
    void drive(Slot &s) {
        const Ped d = driverOf(s);
        if (!d.valid() || !s.car.valid() || !s.seated) return;
        ENTITY::FREEZE_ENTITY_POSITION(s.car, FALSE);
        ENTITY::FREEZE_ENTITY_POSITION(d, FALSE);
        VEHICLE::SET_VEHICLE_ENGINE_ON(s.car, TRUE, TRUE, FALSE);  // IN-GAME CHECK: argument meaning as in GTA V
        if (s.intent == WorldVehicleV1::intentDriveOrder) return driveOrder(s, d);
        if (s.intent == WorldVehicleV1::intentDriveChase) {
            // 0.2.43 police car (server/police.hpp): its owner is the wanted player's game; the driving officer chases the
            // local player. IN-GAME CHECK: TASK_VEHICLE_CHASE(driver, target, flags) with this SDK's three arguments.
            const Ped player = PLAYER::PLAYER_PED_ID();
            if (!returned() || !player.valid()) return;
            PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(d, FALSE);
            TASK::TASK_VEHICLE_CHASE(d, player, 0);
            s.tasked = returned();
            if (s.tasked) PED::SET_PED_KEEP_TASK(d, TRUE);
            log(s.tasked ? "drive_chase" : "drive_chase_unavailable", s);
            return;
        }
        TASK::TASK_VEHICLE_DRIVE_WANDER(d, s.car, s.cruise, Hash(s.style), FALSE);
        s.tasked = returned();
        if (s.tasked) {
            TASK::SET_DRIVE_TASK_CRUISE_SPEED(d, s.cruise);
            PED::SET_PED_KEEP_TASK(d, TRUE);
            char detail[80];
            std::snprintf(detail, sizeof detail, "cruise=%.1f style=%u", s.cruise, s.style);
            log("drive_wander", s, detail);
        } else if (!saidNoDrive_) {
            saidNoDrive_ = true;
            logLine("SixM car: TASK_VEHICLE_DRIVE_WANDER unavailable; owned cars stand");
        }
    }
    /// A script's driver (server/npc_drivers.hpp): to a place, wander, or stop. NOT SEEN IN THE GAME YET.
    /// - TASK_VEHICLE_DRIVE_TO_DESTINATION(ped, vehicle, destination, speed, style, int, float, float, BOOL, BOOL): the types
    ///   are the SDK's (hash identity, 199 calls in the game's scripts); the meaning up to `style` and the last five values
    ///   (0, 7, 7, false, false) are those of an MIT tool that drives with them in the game (simplecameraVI autodrive).
    /// - The driving style is a hash (shared/drive_style.hpp); DSN_Race's effect is not known, watched by drive::Backwards.
    /// - Stopping has no task: the task is cleared, watchOrder slows the car and holds it with the handbrake.
    void driveOrder(Slot &s, Ped d) {
        const auto &style = sixm::drive::info(s.driveStyle);
        const Hash hash = Hash(s.plainStyle ? sixm::drive::styleCruise : style.hash);
        PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(d, TRUE);  // a shot or a horn does not end what the script ordered
        if (s.order == WorldVehicleV1::orderStop) {
            TASK::CLEAR_PED_TASKS(d, FALSE, FALSE);
            s.tasked = returned();
            s.braking = -1.f;
            log("drive_stop", s);
            return;
        }
        VEHICLE::SET_VEHICLE_HANDBRAKE(s.car, FALSE);
        PED::SET_DRIVER_ABILITY(d, style.ability);
        PED::SET_DRIVER_AGGRESSIVENESS(d, style.aggressiveness);
        if (s.order == WorldVehicleV1::orderTo)
            TASK::TASK_VEHICLE_DRIVE_TO_DESTINATION(d, s.car, Vector3{s.goX, s.goY, s.goZ}, s.cruise, hash, 0, 7.f, 7.f, FALSE, FALSE);
        else TASK::TASK_VEHICLE_DRIVE_WANDER(d, s.car, s.cruise, hash, FALSE);
        s.tasked = returned();
        if (s.tasked) {
            TASK::SET_DRIVE_TASK_CRUISE_SPEED(d, s.cruise);
            PED::SET_PED_KEEP_TASK(d, TRUE);
        }
        char detail[120];
        std::snprintf(detail, sizeof detail, "order=%u speed=%.1f style=%s hash=%08X to=%.0f,%.0f,%.0f", unsigned(s.order), s.cruise,
                      std::string(style.name).c_str(), unsigned(s.plainStyle ? sixm::drive::styleCruise : style.hash), s.goX, s.goY, s.goZ);
        log(s.tasked ? "drive_order" : "drive_order_unavailable", s, detail);
    }
    /// Every pass for a script's car this game runs: the stop, a style that only reverses, and whether it is a wreck.
    void watchOrder(Slot &s, uint64_t now) {
        const float dt = s.orderAt && now > s.orderAt ? float(now - s.orderAt) / 1000.f : 0.f;
        s.orderAt = now;
        const float nose = s.velocity.x * -std::sin(s.pose.radians) + s.velocity.y * std::cos(s.pose.radians);
        if (s.order == WorldVehicleV1::orderStop) {
            if (!s.speed.known) return;  // just taken over: not yet known how fast it goes
            // Its own count from there on: the measured speed is that of some passes ago and would brake far too weakly.
            s.braking = s.braking < 0.f ? std::max(0.f, nose) : sixm::drive::braked(s.braking, dt);
            if (s.braking > 1.f) VEHICLE::SET_VEHICLE_FORWARD_SPEED(s.car, s.braking, FALSE);
            else VEHICLE::SET_VEHICLE_HANDBRAKE(s.car, TRUE);
        } else if (!s.plainStyle && sixm::drive::info(s.driveStyle).hash != sixm::drive::styleCruise && s.backwards.read(nose, now)) {
            s.plainStyle = true;
            s.tasked = false;
            log("drive_backwards", s);
        }
        if (s.wrecked || now < s.wreckAt) return;
        s.wreckAt = now + 1000;
        const BOOL drives = VEHICLE::IS_VEHICLE_DRIVEABLE(s.car, FALSE, FALSE);
        if (!returned()) return;
        s.wreckReads = (uint32_t(drives) & 0xFF) ? 0 : s.wreckReads + 1;
        if (s.wreckReads >= 2) s.wrecked = true, log("wrecked", s);
    }
    void becomeReplica(Slot &s) {
        s.braking = -1.f;
        if (const Ped d = driverOf(s); d.valid() && s.tasked) TASK::CLEAR_PED_TASKS(d, FALSE, FALSE);
        if (s.intent == WorldVehicleV1::intentDriveOrder && s.car.valid()) VEHICLE::SET_VEHICLE_HANDBRAKE(s.car, FALSE);
        s.tasked = false;
        s.road = {};
        s.height = {};
        s.follow.reset();
        s.smooth.reset();
        s.yaw.reset();
        s.motion.reset();
        s.speed.reset();
        s.lastPoseMs = 0;
        s.astray.back();
        s.droveOff = false;
    }
    // Include in-flight tickets: the game's nearby query cannot see them yet.
    bool occupied(const Slot &self, const NativePose &target, const NativePose &viewer, uint64_t now, bool ridingSelf = false,
                  const NativePose *movingFrom = nullptr) {
        if (!ridingSelf && traffic::conflict(target, viewer)) return true;
        auto beside = [&](const Slot &other, NativePose otherPose) {
            if (!movingFrom || !other.carLive || !other.ticketCurrent || !other.car.valid() ||
                other.ticketSeat >= -1 || other.entity == local_.car ||
                !ambient::recentCarPose(other.verifiedPoseAt, now)) return false;
            otherPose.radians = other.submittedPose.radians;
            return traffic::parallelStep(*movingFrom, target, otherPose);
        };
        auto adjacent = [&](const Slot &other) {
            return self.kind==WorldVehicleV1::kindParkedVehicle && other.kind==self.kind &&
                   !self.carSubmitted && other.carLive && other.ticketCurrent && other.ticketSeat < -1 &&
                   other.car.valid() && ambient::recentCarPose(other.verifiedPoseAt,now) &&
                   !traffic::parkedConflict(target,other.submittedPose);
        };
        // Includes pending tickets and live replicas without a resolved handle.
        for (const auto &other : slots_) {
            if (!other.entity || other.entity == self.entity || !other.carSubmitted) continue;
            if (other.correction.reserved(now) && traffic::conflict(target, other.correction.requested)) return true;
            if (traffic::conflict(target, other.submittedPose) && !adjacent(other) &&
                !beside(other, other.submittedPose)) return true;
        }
        const auto player = PLAYER::PLAYER_PED_ID();
        if (!returned() || !player.valid() || !nearbyAt(player, now)) return true;
        // One snapshot per pass. In-flight placements are also checked
        // against the current submitted poses above, including this frame.
        if (!positionsRead_) {
            positionsRead_ = true;
            positionsOK_ = false;
            nearbyPoses_.clear();
            for (const auto &car : nearbyCars_) {
                const bool exists = ENTITY::DOES_ENTITY_EXIST(car);
                if (!returned()) return true;
                if (!exists) continue;
                const auto pos = ENTITY::GET_ENTITY_COORDS(car, FALSE);
                const NativePose pose{pos.x,pos.y,pos.z,0.f};
                if (!returned() || !pose.valid()) return true;
                nearbyPoses_.push_back({car,pose});
            }
            positionsOK_ = true;
        }
        if (!positionsOK_) return true;
        for (const auto &[v,at] : nearbyPoses_) {
            if (v == self.car || !traffic::conflict(target, at)) continue;
            // Do not exempt a different local vehicle, or a parked one now being driven.
            const auto it=std::find_if(slots_.begin(),slots_.end(),[&](const Slot &other) {
                return other.entity && other.car==v && (adjacent(other) || beside(other,at));
            });
            if (it==slots_.end()) return true;
            if (beside(*it,at)) continue;
            const auto speed=ENTITY::GET_ENTITY_SPEED(v);
            if (!returned() || !std::isfinite(speed) || speed>.1f ||
                traffic::parkedConflict(target,{at.x,at.y,at.z,it->submittedPose.radians})) return true;
        }
        return false;
    }
    bool blockedOnArrival(const Slot &s, uint64_t now) {
        const auto player = PLAYER::PLAYER_PED_ID();
        if (!returned() || !player.valid() || !nearbyAt(player, now)) return false;
        for (const auto &v : nearbyCars_) {
            if (v == s.car || !ENTITY::DOES_ENTITY_EXIST(v) || !returned()) continue;
            const auto at = ENTITY::GET_ENTITY_COORDS(v, FALSE);
            if (!returned() || !traffic::sameBay(s.submittedPose, {at.x,at.y,at.z,0.f})) continue;
            // Only retire our own new empty ticket. Do not touch the other vehicle.
            const auto driver = VEHICLE::GET_PED_IN_VEHICLE_SEAT(s.car, -1);
            if (!returned() || driver.valid()) return false;
            const auto passengers = VEHICLE::GET_VEHICLE_NUMBER_OF_PASSENGERS(s.car);
            return returned() && passengers == 0;
        }
        return false;
    }
    std::unordered_map<uint64_t, uint64_t> deferred_;
    uint64_t nextAmbientSubmit_{};
    unsigned streamingDeferrals_{}, cameraDeferrals_{}, occupancyDeferrals_{}, pacedWaits_{}, projectionFailures_{};
    std::unordered_map<uint64_t, uint64_t> viewDeferred_;
    Vector3 meWas_{};
    uint64_t meAt_{};
    float mySpeed_{};  ///< the player's, m/s (traffic::immediateReveal)
    std::unordered_map<uint64_t, uint64_t> viewSince_;  ///< since when a car near the player waits to be out of view
    unsigned openSpawns_{};
    bool ambientCandidate(const WorldVehicleV1 &e) const {
        return traffic::ambientSpawn(e, record_, local_.car);
    }
    bool deferInView(const WorldVehicleV1 &e, const NativePose &at, uint64_t now, bool *open = nullptr) {
        if (!traffic::checkSpawnView(curtainHeldNow(), ambientCandidate(e))) return false;
        // Project at the last possible moment too: the camera can turn during streaming.
        float u{}, v{};
        const auto on = GRAPHICS::GET_SCREEN_COORD_FROM_WORLD_COORD({at.x, at.y, at.z + .5f},
            reinterpret_cast<Any>(&u), reinterpret_cast<Any>(&v));
        if (!returned()) { ++projectionFailures_; return true; }
        if (on == FALSE) { viewSince_.erase(e.entity); return false; }  // out of view: a later wait in view starts over
        const float metres = std::hypot(at.x - me_.x, at.y - me_.y, at.z - me_.z);
        const uint64_t since = viewSince_.try_emplace(e.entity, now).first->second;
        // In plain sight, or behind a house? One probe of the map, only for a car that would have to wait.
        const bool covered = haveViewer_ && npcHost && traffic::deferVisible(true, metres, now - since, false, mySpeed_) &&
                             !npcHost->inSight({at.x, at.y, at.z - .3f}, true);
        if (!haveViewer_ || traffic::deferVisible(true, metres, now - since, covered, mySpeed_)) { ++cameraDeferrals_; return true; }
        if (open) *open = true;
        return false;
    }
    /// The driver's door of a car near the player (traffic::driverDoorLocked).
    void driverDoor(Slot &s, uint64_t now) {
        if (!s.carLive || !s.ticketCurrent || !s.car.valid() || !haveViewer_ ||
            std::hypot(s.submittedPose.x - me_.x, s.submittedPose.y - me_.y, s.submittedPose.z - me_.z) > traffic::driverDoorRangeM) return;
        const Entity occupant = VEHICLE::GET_PED_IN_VEHICLE_SEAT(s.car, -1);
        if (!returned()) return;
        const bool own = occupant.valid() && (s.ticketSeat == -1 || (s.driver.valid() ? occupant == s.driver : s.driverTicket != 0));
        const bool lock = traffic::driverDoorLocked(traffic::wheelHeld(record_, s.entity, false), occupant.valid(), own);
        const bool changed = !(s.doorCar == s.car) || s.doorLocked != lock;
        if (!changed && now < s.doorAt) return;
        VEHICLE::SET_VEHICLE_INDIVIDUAL_DOORS_LOCKED(s.car, 0, lock ? 2 : 1);
        s.doorAt = now + traffic::driverDoorAgainMs;
        if (!returned()) return;
        if (changed && (lock || s.doorCar == s.car)) log(lock ? "driver_door_locked" : "driver_door_open", s);
        s.doorCar = s.car;
        s.doorLocked = lock;
    }
    void lifecycle(const CharacterCapture &capture, uint64_t now) {
        for (auto &s : slots_) {
            if (!s.carTicket) continue;
            const auto st = uint32_t(carState_(s.carTicket));
            if (s.carSubmitted && residentPedLost(st)) { fail(s, s.carLive ? "lost" : "creation failed"); continue; }
            if (!s.carLive && now - s.reservedAt > createTimeoutMs &&
                !(s.carSubmitted && st == uint32_t(ResidentPedState::owned))) {
                log("timeout_stage", s, s.creationStage);
                fail(s, "creation timeout");
                continue;
            }
            if (s.carSubmitted && !s.carLive && st == uint32_t(ResidentPedState::owned)) {
                s.carLive = true;
                s.liveAt = now;
                statsLine_.spawned(now - s.submittedAt);
                log("live", s);
            }
            if (s.driverTicket && pedState_) {
                const auto ps = uint32_t(pedState_(s.driverTicket));
                if (s.driverSubmitted && residentPedLost(ps)) { log("driver_lost", s); dropDriver(s); }
                else if (s.driverSubmitted && !s.driverLive && ps == uint32_t(ResidentPedState::owned)) s.driverLive = true;
            }
        }
        std::erase_if(slots_, [](const Slot &s) { return !s.entity; });
        std::erase_if(failed_, [&](const Failed &f) { return now >= f.until; });
        std::erase_if(deferred_, [now](const auto &item){ return item.second <= now; });
        std::erase_if(viewDeferred_, [now](const auto &item){ return item.second <= now; });
        std::erase_if(viewSince_, [&](const auto &item){ return !entry(item.first); });
        WorldVehiclesV1 wanted = record_;
        // Consume a bypass permanently. A curtain lifting or a rider leaving
        // must never reapply an old deferral to an already reserved car.
        if (curtainHeldNow()) viewDeferred_.clear();
        for (unsigned i = 0; i < wanted.count; ++i) {
            auto &e = wanted.entries[i];
            if (!viewDeferred_.count(e.entity)) continue;
            if (!ambientCandidate(e)) viewDeferred_.erase(e.entity);
            else e.kind = 0;
        }
        for (unsigned i = 0; i < wanted.count; ++i) {
            auto &e = wanted.entries[i];
            if (!ambientCandidate(e)) deferred_.erase(e.entity);
            else if (deferred_.count(e.entity)) e.kind = 0;
        }
        if (!usable_) wanted.count = 0;
        for (unsigned i = 0; i < wanted.count; ++i)
            for (const auto &f : failed_)
                if (wanted.entries[i].entity == f.entity) wanted.entries[i].kind = 0;
        std::vector<traffic::Held> held;
        for (const auto &s : slots_) held.push_back({s.entity, s.generation, s.model, !s.carLive});
        if (ambientPressure.holding(now))
            ambientPressure.deferNew(wanted, held, [&](const WorldVehicleV1 &e){ return ambientCandidate(e); });
        const NativePose viewer{float(capture.record.x), float(capture.record.y), float(capture.record.z), 0.f};
        const auto p = traffic::reservationChoices(held, wanted, viewer, npcHost ? npcHost->vhLimits().inFlight : traffic::maxInFlight);
        for (const auto entity : p.release)
            for (auto &s : slots_)
                if (s.entity == entity) { release(s, "changed"); s.entity = 0; }
        std::erase_if(slots_, [](const Slot &s) { return !s.entity; });
        for (const auto i : p.create) {
            const auto &e = wanted.entries[i];
            if (!traffic::poseOf(e).valid() || deferInView(e, traffic::poseOf(e), now)) {
                viewDeferred_[e.entity] = now + 750;
                continue;
            }
            // A distant request used to hold a creation ticket for 15 seconds
            // waiting for collision, blocking nearby cars. Probe a bounded set
            // per pass, then recheck at submission as the car may have moved.
            const bool background = ambientCandidate(e);
            const auto terrain = background && !curtainHeldNow() ? collisionAt({e.x, e.y, e.z}) : Collision::ready;
            if (terrain != Collision::ready) {
                if (terrain == Collision::waiting) ambientPressure.note(now, false);
                ++streamingDeferrals_;
                viewDeferred_[e.entity] = now + traffic::streamRetryMs(traffic::poseOf(e), viewer);
                continue;
            }
            // Moving traffic can be blocked by native cars too.
            if (background || e.kind == WorldVehicleV1::kindParkedVehicle) {
                Slot candidate{};
                candidate.entity = e.entity;
                candidate.kind = e.kind; // Use the same bay clearance at reservation and submission.
                const auto target = traffic::poseOf(e);
                if (!target.valid() || occupied(candidate, target, viewer, now)) {
                    ++occupancyDeferrals_;
                    // The teleport curtain bypasses sight checks, never occupancy.
                    deferred_[e.entity] = now + (e.kind == WorldVehicleV1::kindParkedVehicle ? 1500 : 500);
                    continue;
                }
            }
            const auto k = traffic::carKey(e.entity, e.generation);
            const uint64_t ticket = carReserve_({k.session, k.entity, k.world, k.generation});
            if (!ticket) { deferred_[e.entity] = now + 250; continue; }
            Slot s{};
            s.entity = e.entity; s.model = e.model; s.generation = e.generation; s.kind = e.kind; s.carTicket = ticket;
            s.reservedAt = now;
            slots_.push_back(s);
            break;  // the remaining candidates are alternatives only
        }
        for (auto &s : slots_) {
            const auto *e = entry(s.entity);
            if (!e) continue;
            // In place: role, intent, grant, driver, paint follow the record.
            const uint8_t role = e->role;
            if (s.droveOff && role == s.role && role == WorldVehicleV1::roleReplica && s.ticketSeat < -1) {
                viewDeferred_[s.entity] = now + 1000;
                release(s, "drove off its server position");
                s.entity = 0;
                continue;
            }
            s.droveOff = false;
            const bool promoted = role != s.role && role == WorldVehicleV1::roleOwner;
            s.kind = e->kind;
            if (role != s.role) {
                if (role == WorldVehicleV1::roleReplica) becomeReplica(s);
                s.tasked = false;
                s.role = role;
                log("role", s);
            }
            if (e->intent != s.intent || e->cruise != s.cruise || e->order != s.order || e->driveStyle != s.driveStyle ||
                e->goX != s.goX || e->goY != s.goY || e->goZ != s.goZ) s.tasked = false;
            if (s.intent == WorldVehicleV1::intentDriveOrder && e->intent != s.intent && role == WorldVehicleV1::roleOwner && s.car.valid())
                VEHICLE::SET_VEHICLE_HANDBRAKE(s.car, FALSE);  // a player took it: not with the script's brake on
            if (e->driveStyle != s.driveStyle) s.plainStyle = false, s.backwards = {};
            s.order = e->order; s.driveStyle = e->driveStyle; s.goX = e->goX; s.goY = e->goY; s.goZ = e->goZ;
            s.intent = e->intent; s.cruise = e->cruise; s.style = e->style;
            if (s.role == WorldVehicleV1::roleOwner && (promoted || s.grant != e->grant)) {
                s.grant = e->grant;
                s.reportState = {};
                s.lastPoseMs = 0;
                s.motion.reset();
                s.speed.reset();
                s.velocity = {};
            }
            if (e->driverModel != s.driverModel || e->driverOutfit != s.driverOutfit) {
                dropDriver(s);
                s.driverModel = e->driverModel;
                s.driverOutfit = e->driverOutfit;
            }
            if (!traffic::wantsDriver(*e) && s.driverTicket && !e->jacked) dropDriver(s);
            if (e->jacked && !s.jackedAt) {
                s.jackedAt = now;
                log("driver_jacked", s);
            }
            if (s.carLive) {
                resolveCar(s, now);
                if (!s.ticketCurrent) continue;
                if (s.kind == WorldVehicleV1::kindParkedVehicle && !s.shownOnce &&
                    s.car.valid() && s.fresh && s.ticketSeat < -1 && ambientCandidate(*e) &&
                    s.handleAt == now && blockedOnArrival(s, now)) {
                    ++occupancyDeferrals_;
                    deferred_[s.entity] = now + 5000;
                    release(s, "bay filled during creation");
                    s.entity = 0;
                    continue;
                }
            }
            if (s.jackedAt && s.carLive) jackedDriver(s, now);
            if (e->hasLook && !(e->look == s.lookTarget)) s.lookTarget = e->look, ++s.lookRev;
            // The car: model streamed, then submitted where the server has it (the collision there loaded first, at
            // most createTimeoutMs, then fail the reservation without spawning).
            if (!s.carSubmitted) {
                const NativePose at = traffic::poseOf(*e);
                s.creationStage = "model";
                if (!at.valid() || !modelReady(s.model, s.modelAt, now)) continue;
                s.creationStage = "pacing";
                const bool ambientCar = ambientCandidate(*e);
                if (!traffic::paced(now, nextAmbientSubmit_, curtainHeldNow(), ambientCar)) { ++pacedWaits_; continue; }
                const Vector3 pos{at.x, at.y, at.z};
                s.creationStage = "collision";
                const auto c = collisionAt(pos);
                if (c != Collision::ready) {
                    if (c == Collision::waiting) ambientPressure.note(now, false);
                    if (ambientCar && !curtainHeldNow()) {
                        ++streamingDeferrals_;
                        viewDeferred_[s.entity] = now + traffic::streamRetryMs(at, viewer);
                        release(s, "terrain unavailable");
                        s.entity = 0;
                    }
                    continue;
                }
                if (ambientCar && waterAtStreetSpot(at.x, at.y, at.z - .6f)) {
                    deferred_[s.entity] = now + 5000;
                    release(s, "water at road spawn");
                    s.entity = 0;
                    continue;
                }
                if (occupied(s, at, viewer, now)) {
                    ++occupancyDeferrals_;
                    deferred_[s.entity] = now + 1500;
                    release(s, "blocked spawn");
                    s.entity = 0;
                    continue;
                }
                bool open = false;
                if (deferInView(*e, at, now, &open)) {
                    viewDeferred_[s.entity] = now + 750;
                    release(s, "visible spawn");
                    s.entity = 0;
                    continue;
                }
                s.submittedPose = at;
                s.carSubmitted = carSubmit_(s.carTicket, s.model, pos, at.radians) != FALSE;
                s.creationStage = s.carSubmitted ? "resident" : "submit";
                if (s.carSubmitted) {
                    s.submittedAt = now;
                    s.openSpawn = open;
                    openSpawns_ += open;
                    viewSince_.erase(s.entity);
                    if (ambientCar) nextAmbientSubmit_ = now + 300;
                }
                continue;
            }
            bool claimed = traffic::protectDriver(local_, s.entity, s.ticketSeat);
            // A player on the passenger side keeps a driver who is already at the wheel, but none is put there now.
            if (s.carLive && traffic::wantsDriver(*e) && !e->jacked)
                claimed = claimed || (s.seated ? traffic::wheelHeld(record_, s.entity)
                                               : !traffic::mayPlaceDriver(record_, *e, local_, s.ticketSeat));
            // Its driver: a ped ticket of its own, created at the car, seated once both are live.
            if (s.carLive && traffic::wantsDriver(*e) && !e->jacked && pedReserve_ && pedSubmit_) {
                // Existing driver tickets finish normally. Defer only a new background
                // driver, leaving seating, police, local claims and all car work running.
                const bool wait = ambientPressure.holding(now) && ambientPressure.waitForDriver(
                    now, claimed, s.driverTicket != 0, ambientCandidate(*e));
                if (!claimed && !s.driverTicket && !wait) {
                    const auto k = traffic::driverKey(s.entity, s.generation);
                    s.driverTicket = pedReserve_({k.session, k.entity, k.world, k.generation});
                }
                if (!claimed && s.driverTicket && !s.driverSubmitted && modelReady(s.driverModel, s.driverModelAt, now)) {
                    VhVehicleView view{};
                    if (carRead_(s.carTicket, &view) && view.model == s.model && view.localSeat != -1) {
                        // Game headings run to 2*pi. ViceHook rejects poses outside +/-pi,
                        // leaving cars facing one half of the compass permanently driverless.
                        const auto at = readCarPose(view.position.x, view.position.y, view.position.z + 2.f, view.headingRad);
                        if (at.valid()) {
                            s.driverSubmitted = pedSubmit_(s.driverTicket, s.driverModel, Vector3{at.x, at.y, at.z}, at.radians) != FALSE;
                            if (s.driverSubmitted && at.radians != view.headingRad) log("driver_heading_normalized", s);
                        }
                    }
                }
                if (s.driverLive && !s.seated) {
                    const Ped driver = driverOf(s);
                    Entity occupant{};
                    bool readOk = false;
                    if (s.car.valid() && !claimed) {
                        occupant = VEHICLE::GET_PED_IN_VEHICLE_SEAT(s.car, -1);
                        readOk = returned();
                    }
                    const auto action = traffic::driverSeat(s.ticketCurrent, claimed, s.car.valid(), s.driverQueued,
                        readOk, occupant.valid(), driver.valid() && occupant == driver);
                    if (action == traffic::DriverSeat::confirmed) {
                        s.seated = true;
                        log("driver_seated", s);
                    } else if (action == traffic::DriverSeat::request && now - s.seatAt >= 500) {
                        s.seatAt = now;
                        if (carSeat_(s.carTicket, s.driverTicket, -1)) {
                            if (!s.driverQueued) log("driver_seat_requested", s);
                            s.driverQueued = true;
                        }
                    }
                }
            }
            driverDoor(s, now);
            // Only an AI handover may seed speed. A player taking the wheel,
            // especially mid-drift, must keep native momentum and suspension.
            if (s.role == WorldVehicleV1::roleOwner && WorldVehicleV1::aiIntent(s.intent) && !e->jacked &&
                s.carLive && s.car.valid() && s.ticketCurrent && !claimed && s.seated) {
                if (promoted) {
                    const auto *c = npcHost ? npcHost->combatRecord() : nullptr;
                    const float speed = std::hypot(e->vx, e->vy);
                    if (c && (c->flags & NpcCombatV1::flagHandover) && speed > .5f)
                        VEHICLE::SET_VEHICLE_FORWARD_SPEED(s.car, speed, FALSE);
                }
                if (!s.tasked) drive(s);
                if (s.intent == WorldVehicleV1::intentDriveOrder) watchOrder(s, now);
            }
            // First owner's paint wins: an owner whose server car has no paint reads its copy's once and reports it. A look
            // with only state slots (a police car's siren) is no paint.
            const bool serverPaint = e->hasLook && e->look.hasPaint();
            // 0.2.43 world-sync fix: a parked car waits with nobody running it (no owner read its paint, so each screen kept
            // its own pick): a copy of one reads it too (the server takes the first report of a game that sees it).
            const bool reader = s.role == WorldVehicleV1::roleOwner || s.kind == WorldVehicleV1::kindParkedVehicle;
            // 0.2.48: a car nobody has painted yet gets its preset first (a new one while it is still unseen); the read below
            // then names it, so no game changes the car later.
            if (s.car.valid() && !s.presetTried && !serverPaint && reader && s.ticketSeat < -1 &&
                traffic::canApplyTrafficLook(s.ticketCurrent, local_, s.entity, s.ticketSeat) && vehiclelook::available()) {
                s.presetTried = true;
                vehiclelook::Game game{s.car};
                if (LookApplier::firstPreset(game, s.entity * 0x9E3779B97F4A7C15ull ^ s.generation)) s.presetAt = now ? now : 1;
            }
            if ((s.kind != WorldVehicleV1::kindParkedVehicle || now >= nextParkingRead_) &&
                !(s.presetAt && now - s.presetAt < traffic::paintReadAfterMs) &&
                traffic::readPaintNow(reader, serverPaint, s.car.valid(), s.paintAttempts >= 3 || now < s.retryPaintAt, s.liveAt ? now - s.liveAt : 0) &&
                vehiclelook::available() && paintReads_.size() < OwnedVehiclesReportV1::lookCapacity) {
                // Stay below the server's shared claims/paint budget. Retry a
                // missed mailbox read without retrying forever on unsupported models.
                const bool parking = s.kind == WorldVehicleV1::kindParkedVehicle;
                if (parking) nextParkingRead_ = now + 260;
                ++s.paintAttempts;
                s.retryPaintAt = now + 5000;
                unsigned unknown = 0;
                auto look = vehiclelook::read(s.car, unknown);
                // Name the same approved factory preset the first viewer would apply.
                // Other kits can have different preset lists even on the same model.
                if (parking && !look.preset && look.hasPaint()) {
                    vehiclelook::Game game{s.car};
                    look.preset=LookApplier::choosePreset(game,look).preset;
                }
                char facts[80];
                std::snprintf(facts, sizeof facts, "entity=%llu model=0x%016llX", (unsigned long long)s.entity, (unsigned long long)s.model);
                vehiclelook::log("look traffic_first_read", facts, look, unknown);
                if (!look.empty()) paintReads_.push_back({s.entity, look});
            }
            // The paint (LookApplier, VEHICLES.md 3A): only with the car's handle, checked again every 5 s (0.2.43 fix).
            if (s.car.valid() && s.lookRev && traffic::canApplyTrafficLook(s.ticketCurrent, local_, s.entity, s.ticketSeat) && vehiclelook::available()) {
                vehiclelook::Game game{s.car};
                const auto r = s.look.tick(s.lookRev, s.lookTarget, now, game);
                if (r.event != LookApplier::Event::none) {
                    char facts[112];
                    std::snprintf(facts, sizeof facts, "rev=%llu asked=%u held=%u fitted=%u%s", (unsigned long long)s.lookRev, r.asked, r.held,
                                  r.fitted, r.event == LookApplier::Event::drifted ? " drifted=1" : r.event == LookApplier::Event::gaveUp ? " gave_up=1" : "");
                    if (r.event == LookApplier::Event::gaveUp && r.mismatchSlot) {
                        const auto used = std::strlen(facts);
                        std::snprintf(facts + used, sizeof facts - used, " slot=%08X want=%08X got=%lld",
                                      r.mismatchSlot, r.expectedItem, (long long)r.actualItem);
                    }
                    log("paint", s, facts);
                }
            }
            // Paint can arrive after admission. Keep streaming and appearance independent.
            if (s.car.valid()) {
                const bool close = traffic::immediateReveal(std::hypot(e->x-me_.x,e->y-me_.y,e->z-me_.z), claimed || s.ticketSeat >= -1, mySpeed_);
                if (close && (!s.shownOnce || s.hidden || s.fading)) {
                    // The physical vehicle already collides. Never put a
                    // transparent obstacle in front of a nearby player.
                    ENTITY::SET_ENTITY_VISIBLE(s.car, TRUE);
                    ENTITY::RESET_ENTITY_ALPHA(s.car);
                    s.shownOnce = true;
                    s.hidden = s.fading = false;
                    s.revealUntil = now + 5000;
                }
                const bool hide = traffic::waitForTrafficPaint(s.fresh, s.shownOnce, serverPaint, vehiclelook::available(),
                                                               s.look.holds(s.lookRev), now - s.handleAt,
                                                               s.presetAt && now - s.presetAt < traffic::presetPartsMs);
                if (!hide && !s.shownOnce && !s.hidden) {  // shown at once (no paint to wait for): faded in when new
                    if (s.fresh) startFade(s, now);
                    else s.shownOnce = true;
                }
                if (hide != s.hidden) {
                    s.hidden = hide;
                    // Owner's live test: the drivers stayed invisible after "shown". r3 review fix 10: the driver floated
                    // visibly in the unseen car for up to 3-5 s; now it is hidden with the car and shown with it
                    // (hideDriverWithCar below), and the watchdog never lets it stay hidden longer than the car.
                    if (hide) ENTITY::SET_ENTITY_ALPHA(s.car, 0, FALSE), s.fading = false, s.shownOnce = false;
                    else startFade(s, now);
                    if (!hide) {
                        s.revealUntil = now + 5000;
                        char facts[64];
                        std::snprintf(facts, sizeof facts, "after_ms=%llu painted=%d", (unsigned long long)(now - s.handleAt),
                                      int(s.look.holds(s.lookRev)));
                        log("shown", s, facts);
                    }
                }
            }
            hideDriverWithCar(s, now);
            fade(s, now);
            reveal(s, now);
        }
        visibility_.forget(now);
    }
    /// 0.2.43 world-sync fix: the car (and its seated driver) fade in over npc::fadeInMs when first shown with a handle.
    void startFade(Slot &s, uint64_t now) {
        if (curtainHeldNow()) {  // teleport prewarm: behind the dark screen it is simply there when the picture comes back
            s.shownOnce = true;
            s.fading = false;
            if (s.car.valid()) ENTITY::RESET_ENTITY_ALPHA(s.car);
            return;
        }
        s.shownOnce = true;
        s.fading = true;
        s.fadeFrom = now;
        if (s.car.valid()) ENTITY::SET_ENTITY_ALPHA(s.car, npc::fadeAlpha(0), FALSE);
    }
    void fade(Slot &s, uint64_t now) {
        if (!s.fading) return;
        const int a = npc::fadeAlpha(now - s.fadeFrom);
        const Ped d = s.driverLive && !s.driverHidden && !s.jackedAt ? driverOf(s) : Ped{};
        if (a >= 255 || !s.car.valid()) {
            s.fading = false;
            if (s.car.valid()) ENTITY::RESET_ENTITY_ALPHA(s.car);
            if (d.valid()) makeVisible(d);
            return;
        }
        ENTITY::SET_ENTITY_ALPHA(s.car, a, FALSE);
        if (d.valid()) ENTITY::SET_ENTITY_ALPHA(d, a, FALSE);
    }
    /// r3 review fix 10: the driver's alpha follows its car's hiding (traffic::hideDriver), applied on every change and to a
    /// new handle; shown at once when the car is, when it is jacked or when the car's handle goes.
    void hideDriverWithCar(Slot &s, uint64_t now) {
        const Ped d = s.driverLive ? driverOf(s) : Ped{};
        if (!d.valid()) {
            s.driverHidden = false;
            s.driverHiddenPed = {};
            return;
        }
        const bool want = traffic::hideDriver(s.hidden, s.car.valid(), true, s.jackedAt != 0, s.driverWatchdog, s.seated);
        if (want == s.driverHidden && d == s.driverHiddenPed) return;
        if (want) ENTITY::SET_ENTITY_ALPHA(d, 0, FALSE);
        else if (s.fading) ENTITY::SET_ENTITY_VISIBLE(d, TRUE), ENTITY::SET_ENTITY_ALPHA(d, npc::fadeAlpha(now - s.fadeFrom), FALSE);
        else makeVisible(d);
        s.driverHidden = want;
        s.driverHiddenPed = d;
        if (!want) s.revealUntil = std::max(s.revealUntil, now + 5000);  // reveal() keeps it shown 5 s
    }
    /// RESET_ENTITY_ALPHA + SET_ENTITY_VISIBLE(TRUE) (VISE natives-verified: h->, h,b->).
    static void makeVisible(const Entity &e) {
        ENTITY::RESET_ENTITY_ALPHA(e);
        ENTITY::SET_ENTITY_VISIBLE(e, TRUE);
    }
    /// Hidden as the game says (alpha below 255, or not visible); false when it cannot be read.
    static bool hiddenNow(const Entity &e) {
        const int alpha = ENTITY::GET_ENTITY_ALPHA(e);
        if (!returned()) return false;
        const BOOL visible = ENTITY::IS_ENTITY_VISIBLE(e);
        if (!returned()) return false;
        return alpha < 255 || !(uint32_t(visible) & 0xFF);
    }
    /// Owner's live test fix: the driver made visible every pass for 5 s after the car is shown and whenever its handle
    /// changes; then the watchdog (VisibilityWatch, every 500 ms): the driver and the car only while the car waits for its
    /// paint (at most vehicle_look_apply.hpp showAfterMs, 2 s more allowed; r3 review fix 10: the driver with its car).
    void reveal(Slot &s, uint64_t now) {
        const Ped d = s.driverLive ? driverOf(s) : Ped{};
        if (d.valid() && !s.driverHidden && !s.fading && (now < s.revealUntil || !(d == s.revealed))) {  // r3 #10: not while hidden with its car
            makeVisible(d);
            if (!(d == s.revealed)) s.revealUntil = std::max(s.revealUntil, now + 5000);
            s.revealed = d;
        }
        auto watch = [&](const Entity &e, bool intended, uint64_t maxMs, const char *what) {
            if (!e.valid()) return;
            const VisibilityWatch::Key k{e.a, e.b};
            if (!visibility_.due(k, now)) return;
            const auto v = visibility_.observe(k, hiddenNow(e), intended, maxMs, now);
            if (!v.unhide) return;
            makeVisible(e);
            if (e == s.car) s.hidden = false, s.fading = false, s.shownOnce = true;
            if (e == d) s.driverHidden = false, s.driverWatchdog = true;  // r3 #10: never hidden again on this slot
            if (v.log) {
                char facts[96];
                std::snprintf(facts, sizeof facts, "%s %s after_ms=%llu", what, VisibilityWatch::text(v.why), (unsigned long long)v.hiddenMs);
                log("unhidden", s, facts);
            }
        };
        // r3 review fix 10: the driver is meant hidden only with its car, for no longer than the car may be.
        if (d.valid()) watch(d, s.driverHidden || s.fading, showAfterMs + 2000, "driver");
        if (s.car.valid()) watch(s.car, s.hidden || s.fading, showAfterMs + 2000, "car");
    }
    void follow(const CharacterCapture &capture, uint64_t nowUs, uint64_t now) {
        for (auto &s : slots_) {
            if (!s.carLive || s.role != WorldVehicleV1::roleReplica) continue;
            const auto *e = entry(s.entity);
            if (now < s.carriedUntil || !traffic::currentBinding(e, s.generation, s.model, s.role, s.grant) ||
                traffic::protectDriver(local_, s.entity, s.ticketSeat) ||
                !s.ticketCurrent || !ambient::recentCarPose(s.verifiedPoseAt, now)) {
                s.yaw.reset();
                s.follow.reset();
                s.road = {};
                s.height = {};
                s.smooth.reset();
                continue;
            }
            const Vec3f raw{e->vx, e->vy, e->vz};
            // 0.2.43 smooth replicas ("traffic moves in blocks"): the heading led at the turn rate the samples show, the
            // position led through one stalled packet when it drives straight (trafficLeadCapUs), and the
            // jump each sample's arrival time puts in it taken out smoothly.
            const NativePose sample = traffic::poseOf(*e);
            const float turn = s.yaw.observe(sample, e->poseUs, std::hypot(raw.x, raw.y, raw.z));
            const auto lead = trafficLead(e->poseUs, nowUs, trafficLeadCapUs(turn));
            const Vec3f velocity = lead.motion(raw);
            const float speed = std::hypot(velocity.x, velocity.y, velocity.z);
            const float yawRate = turn * lead.weight;
            const NativePose led = leadPose(sample, raw, turn, e->poseUs, nowUs, lead.elapsedUs);
            if (!led.valid()) continue;
            const NativePose target = s.smooth.step(led, velocity, yawRate, nowUs);
            if (!target.valid()) continue;
            // A first correction is not proof of rest. Recheck changed parking targets.
            if (traffic::parkedAtRest(e->kind, speed, s.follow.resting, s.parkedTarget, target,
                                      s.parkedObserved, s.submittedPose)) continue;
            if (s.car.valid()) {
                const Vector3 at = ENTITY::GET_ENTITY_COORDS(s.car, FALSE);
                if (!returned()) continue;
                const float heading = ENTITY::GET_ENTITY_HEADING(s.car);
                if (!returned()) continue;
                const Vector3 rotation = ENTITY::GET_ENTITY_ROTATION(s.car, 2);
                const bool rotated = returned() && std::isfinite(rotation.x) &&
                                     std::isfinite(rotation.y) && std::isfinite(rotation.z);
                const float error = std::hypot(at.x - led.x, at.y - led.y, at.z - led.z);
                if (!std::isfinite(error) || !std::isfinite(heading)) continue;
                if (rotated) rotationUnits_.observe({rotation.x, rotation.y, rotation.z}, heading);
                if (error > statsLine_.errorMax) {
                    worstCar_ = s.entity;
                    worstAgeMs_ = nowUs > e->poseUs ? (nowUs - e->poseUs) / 1000 : 0;
                    worstAt_ = {at.x, at.y, at.z, heading};
                    worstGoal_ = led;
                    worstFlat_ = std::hypot(at.x - led.x, at.y - led.y);
                    worstDz_ = at.z - led.z;
                }
                statsLine_.error(error);
                const NativePose actual{at.x, at.y, at.z, wrapRadians(heading)};
                const bool trafficCar = e->kind == WorldVehicleV1::kindNpcVehicle && s.ticketSeat < -1 &&
                                        !s.correction.reserved(now) && ambientCandidate(*e);
                NativePose followGoal = target;
                if (!trafficCar) s.road = {};
                else if (s.road.shorten(actual, followGoal, velocity, now)) ++roadFrames_;
                const auto step = s.follow.step(actual, followGoal, velocity, yawRate, nowUs);
                bool sunken = false;
                if (s.height.probe(actual, target, trafficCar && lead.weight > 0.f, speed, now)) {
                    alignas(16) float ground[4]{NAN};
                    alignas(16) float normal[8]{};
                    const BOOL found = MISC::GET_GROUND_Z_AND_NORMAL_FOR_3D_COORD(
                        Vector3{target.x, target.y, target.z + .5f},
                        reinterpret_cast<Any>(ground), reinterpret_cast<Any>(normal));
                    sunken = returned() && (uint32_t(found) & 0xff) &&
                             traffic::RoadHeight::embedded(actual, target, ground[0]) &&
                             !waterAtStreetSpot(target.x, target.y, ground[0]);
                }
                const bool recover = e->kind == WorldVehicleV1::kindParkedVehicle &&
                                     traffic::recoverParked(e->kind, speed, ambientCandidate(*e), s.ticketSeat, actual, target);
                if (step.rest && !recover && !sunken) {
                    s.parkedTarget = target;
                    s.parkedObserved = s.submittedPose;
                    continue;
                }
                if (step.snap || recover || sunken) {
                    if (!s.correction.due(now)) { s.follow.reset(); continue; }
                    s.correction.defer(now);
                    if (occupied(s, target, {me_.x, me_.y, me_.z, 0.f}, now, s.ticketSeat >= 0)) {
                        ++snapBlocked_;
                        s.follow.reset();
                        continue;
                    }
                    // A replica can travel beyond the terrain loaded at initial spawn.
                    if (collisionAt({target.x, target.y, target.z}) != Collision::ready) {
                        ++snapStreaming_;
                        s.follow.reset();
                        if (trafficCar && haveViewer_)
                            s.droveOff = s.astray.leave(std::hypot(at.x - target.x, at.y - target.y),
                                                        std::hypot(at.x - me_.x, at.y - me_.y), now);
                        continue;
                    }
                    if (carPresent_(s.carTicket, {target.x, target.y, target.z}, target.radians) == FALSE) {
                        ++snapRejected_;
                        s.follow.reset();
                        continue;
                    }
                    ++snapAccepted_;
                    s.astray.back();
                    if (sunken) log("road_height_recovery", s);
                    s.correction.sent(now, target);
                    ENTITY::SET_ENTITY_VELOCITY(s.car, Vector3{velocity.x, velocity.y, sunken ? 0.f : velocity.z});
                } else {
                    NativePose next{};
                    if (replicaTravelFresh(e->poseUs, nowUs) && s.follow.travel.advance(actual, followGoal, velocity, nowUs, next)) {
                        if (!occupied(s, next, {me_.x, me_.y, me_.z, 0.f}, now, s.ticketSeat >= 0,
                                      trafficCar ? &actual : nullptr) &&
                            ENTITY::HAS_COLLISION_LOADED_AROUND_POSITION(Vector3{next.x,next.y,next.z}) && returned() &&
                            carPresent_(s.carTicket, {next.x,next.y,next.z}, next.radians)) {
                            s.follow.travel.base = next;
                            s.submittedPose = next;
                            ++travelQueued_;
                        } else ++travelBlocked_;
                    }
                    ENTITY::SET_ENTITY_VELOCITY(s.car, Vector3{step.velocity.x, step.velocity.y, step.velocity.z});
                    if (now < s.tumbleUntil && rotationUnits_.scale) {
                        const float deg = std::numbers::pi_v<float> / 180.f * rotationUnits_.scale;
                        ENTITY::SET_ENTITY_ROTATION(s.car, Vector3{e->pitch * deg, e->roll * deg, step.heading * rotationUnits_.scale}, 2, TRUE);
                    } else if (rotated && rotationUnits_.scale) {
                        const auto r = rotationUnits_.withHeading({rotation.x, rotation.y, rotation.z}, heading, step.heading);
                        ENTITY::SET_ENTITY_ROTATION(s.car, Vector3{r.x, r.y, r.z}, 2, TRUE);
                    } else if (std::abs(wrapRadians(step.heading - heading)) > .01f) {
                        ENTITY::SET_ENTITY_HEADING(s.car, step.heading);
                    }
                }
            } else {
                // The ticket already submitted the initial pose. Wait for a proven
                // handle before correcting, without consuming the first follow step.
                s.follow.reset();
            }
        }
    }
    void readOwned(uint64_t now) {
        for (auto &s : slots_) {
            if (!s.carLive || s.role != WorldVehicleV1::roleOwner) continue;
            VhVehicleView view{};
            if (!carRead_(s.carTicket, &view) || view.model != s.model) continue;
            const auto pose = readCarPose(view.position.x, view.position.y, view.position.z, view.headingRad);
            if (!pose.valid()) continue;
            // 0.2.43 smooth replicas: the slope over QPC-timed reads (at least 60 ms; MotionEstimator): GetTickCount64's
            // 15.6 ms steps over 50 ms gave every viewer a velocity +-30% off, and each one surged the copy.
            const auto m = s.motion.observe({pose.x, pose.y, pose.z}, presentationMicros());
            s.velocity = m.source && std::hypot(m.velocity.x, m.velocity.y, m.velocity.z) <= 90.f ? m.velocity : Vec3f{};
            (void)s.speed.read(m.source != 0, now);
            s.pose = pose;
            s.lastPoseMs = now;
            traffic::attitude(view.rotationNative.x, view.rotationNative.y, rotationUnits_.scale, s.pitch, s.roll);
        }
    }
    void claims(uint64_t now) {
        const auto player = PLAYER::PLAYER_PED_ID();
        if (!returned() || !player.valid()) return;
        const Vehicle using_ = PED::GET_VEHICLE_PED_IS_USING(player, FALSE);
        const bool usingOk = returned() && using_.valid();
        // "Using" includes passengers and a ped still approaching the door.
        const bool driving = usingOk && VEHICLE::GET_PED_IN_VEHICLE_SEAT(using_, -1) == player && returned();
        float speed = 0.f;
        if (driving) {
            speed = ENTITY::GET_ENTITY_SPEED(using_);
            if (!returned()) speed = 0.f;
        }
        const Vector3 me = ENTITY::GET_ENTITY_COORDS(player, FALSE);
        if (!returned()) return;
        for (auto &s : slots_) {
            if (!s.carLive || !s.ticketCurrent) continue;
            const bool mine = usingOk && s.car.valid() && s.car == using_;
            // A car this game already drives with its AI: entering it still claims (the server drops the AI intent).
            if (s.role == WorldVehicleV1::roleOwner && (!mine || !WorldVehicleV1::aiIntent(s.intent))) continue;
            const auto *e = entry(s.entity);
            if (!e) continue;
            const float d = std::hypot(e->x - me.x, e->y - me.y, e->z - me.z);
            const bool wheel = mine && traffic::takingWheel(local_, s.entity) &&
                               (local_.flags != traffic::enterSeated || driving);
            bool touching = false;
            if (!mine && s.car.valid() && traffic::Claims::possibleHit(driving, speed, d) &&
                nativeExists(0xB3C37BDC65DCFB59ull) != FALSE) {
                const BOOL contact = ENTITY::IS_ENTITY_TOUCHING_ENTITY(using_, s.car);
                touching = returned() && (uint32_t(contact) & 0xFF);
            }
            const auto reason = traffic::Claims::reasonFor(wheel, driving, speed, d, touching);
            if (reason && claims_.raise(s.entity, reason, now)) log(reason == 1 ? "claim_entered" : "claim_hit", s);
        }
    }
    void writeReport(uint64_t now) {
        std::vector<traffic::Owned> owned;
        std::vector<std::pair<Slot *, float>> liveSlots;
        // Only echo an offer after a covered game frame, including an empty
        // report when this client has no cars to run yet.
        const auto echo = parkingSession() && teleportCurtain.preparingParking(epoch_) ? record_.parkingOffer : 0u;
        bool due = echo || !claims_.pending.empty();
        for (auto &s : slots_) {
            if (s.role != WorldVehicleV1::roleOwner) continue;
            if (!traffic::currentBinding(entry(s.entity), s.generation, s.model, s.role, s.grant)) continue;
            const bool running = s.carLive && (!WorldVehicleV1::aiIntent(s.intent) || s.tasked || !driverOf(s).valid());
            if (!traffic::publishable(running, s.lastPoseMs, now, s.speed.known)) continue;
            const float speed = std::hypot(s.velocity.x, s.velocity.y, s.velocity.z);
            due = due || s.reportState.dueOnSlot(now, speed);
            liveSlots.emplace_back(&s, speed);
            owned.push_back({s.entity, s.grant, s.pose, s.pitch, s.roll, s.velocity, true, false, s.wrecked});
        }
        for (const auto &f : failed_) owned.push_back({f.entity, f.grant, {}, 0, 0, {}, false, true}), due = true;
        due = due || !paintReads_.empty() || local_ != lastSent_ || (local_.flags && now - lastEnteringMs_ >= 250);
        if (!echo && owned.empty() && !reported_ && claims_.pending.empty() && paintReads_.empty() && !local_.flags && !lastSent_.flags) return;
        if (!due && !(owned.empty() && reported_)) return;
        auto r = traffic::report(owned, claims_.pending, ++sequence_, reportCursor_);
        r.parkingEcho = echo;
        r.enteringCar = local_.car;
        r.enteringSeat = local_.seat;
        r.enteringFlags = local_.flags;
        for (const auto &p : paintReads_)
            if (r.looks < OwnedVehiclesReportV1::lookCapacity) r.lookReads[r.looks++] = p;
        if (out_.write(GetCurrentProcessId(), r)) {
            reported_ = !owned.empty();
            const traffic::ReportWindow window(owned.size(), reportCursor_);
            for (std::size_t i = 0; i < r.count; ++i) {
                const auto index = window.index(i, owned.size());
                if (index >= liveSlots.size()) continue; // failed creation
                const auto &[slot, speed] = liveSlots[index];
                slot->reportState.published(now, speed);
            }
            reportCursor_ = r.count < owned.size() ? window.index(r.count, owned.size()) : 0;
            claims_.pending.clear();
            paintReads_.clear();
            lastSent_ = local_;
            lastEnteringMs_ = now;
        }
    }
    traffic::LocalEntering lastSent_{};
    uint64_t lastEnteringMs_{};
    /// The jacked NPC driver on every screen (traffic::jackedDriver): out, flee, gone. IN-GAME CHECK: TASK_LEAVE_VEHICLE
    /// as this SDK declares it (ped, vehicle, flags, ...); flags 256 (GTA V "warp if blocked"); then TASK_WANDER_STANDARD
    /// as the flee (no TASK_SMART_FLEE_PED in this SDK).
    void jackedDriver(Slot &s, uint64_t now) {
        const Ped d = driverOf(s);
        if (!d.valid()) return;
        const bool inCar = s.car.valid() && PED::IS_PED_IN_VEHICLE(d, s.car, FALSE, FALSE, FALSE) && returned();
        switch (traffic::jackedDriver(inCar, s.driverLeft, s.driverFled, now - s.jackedAt)) {
        case traffic::DriverAction::leave:
            ENTITY::FREEZE_ENTITY_POSITION(d, FALSE);
            TASK::TASK_LEAVE_VEHICLE(d, s.car, 256, Entity{}, Any(0), 0);
            s.driverLeft = true;
            log("driver_leave", s, returned() ? nullptr : "native=unavailable");
            break;
        case traffic::DriverAction::flee:
            ENTITY::FREEZE_ENTITY_POSITION(d, FALSE);
            PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(d, FALSE);
            TASK::TASK_WANDER_STANDARD(d, 10.f, 10);
            s.driverFled = true;
            log("driver_flee", s);
            break;
        case traffic::DriverAction::release:
            log("driver_gone", s);
            dropDriver(s);
            s.jackedAt = 0;
            s.driverModel = 0;
            break;
        default:
            break;
        }
    }
    /// The local player's state toward a shared car (server car or player car), for its intents (tag 17). IN-GAME CHECK:
    /// IS_PED_GETTING_INTO_A_VEHICLE, GET_SEAT_PED_IS_TRYING_TO_ENTER, IS_PED_JACKING, GET_PED_IN_VEHICLE_SEAT as in GTA V
    /// (no GET_VEHICLE_PED_IS_TRYING_TO_ENTER in this SDK: GET_VEHICLE_PED_IS_USING covers a car being entered).
    void readLocal(const OwnedVehicles &players) {
        const auto player = PLAYER::PLAYER_PED_ID();
        if (!returned() || !player.valid()) { local_ = {}; return; }
        const Vehicle v = PED::GET_VEHICLE_PED_IS_USING(player, FALSE);
        uint64_t car = 0;
        if (returned() && v.valid()) {
            // Not `ticketCurrent`: ViceHook does not read a car while the local player gets into it, so nobody was told
            // about the entry until it was over.
            for (const auto &s : slots_) if (s.carLive && s.car.valid() && s.car == v) car = s.entity;
            if (!car) car = players.entityOf(v);
        }
        if (!car) { local_ = {}; return; }
        const bool gettingIn = (uint32_t(PED::IS_PED_GETTING_INTO_A_VEHICLE(player)) & 0xFF) != 0;
        if (!returned()) { local_ = {}; return; }
        const bool jacking = gettingIn && (uint32_t(PED::IS_PED_JACKING(player)) & 0xFF) && returned();
        const int trySeat = gettingIn ? PED::GET_SEAT_PED_IS_TRYING_TO_ENTER(player) : -2;
        if (gettingIn && !returned()) { local_ = {}; return; }
        const bool in = (uint32_t(PED::IS_PED_IN_VEHICLE(player, v, FALSE, FALSE, FALSE)) & 0xFF) != 0;
        if (!returned()) { local_ = {}; return; }
        const bool wasSeated = local_.car == car && local_.flags == traffic::enterSeated;
        int seat = wasSeated ? local_.seat : -2;
        if (in && !gettingIn) {
            seat = -2;
            for (int i = -1; i < 6; ++i) {
                const Entity occupant = VEHICLE::GET_PED_IN_VEHICLE_SEAT(v, i);
                if (!returned()) break;
                if (occupant == player) { seat = i; break; }
            }
        }
        const auto was = local_;
        local_ = traffic::localEntering(car, gettingIn, jacking, trySeat, in, seat, wasSeated);
        if (local_ != was) {
            char line[160];
            std::snprintf(line, sizeof line, "SixM car local_entering car=%llu seat=%d flags=%u", (unsigned long long)local_.car, int(local_.seat),
                          unsigned(local_.flags));
            logLine(line);
        }
    }
    /// Other players getting into, jacking or getting out of their copies of shared cars, on this screen. IN-GAME CHECK:
    /// TASK_ENTER_VEHICLE(ped, vehicle, timeout ms, seat, speed, flags) as this SDK declares it; flags 1 (resume) | 8
    /// (jack anyone, GTA V's value) when jacking. A replica tasked here is held from the follow (seatedVehicles) until it
    /// sits; with a missing native or after 6 s the old seat-swap (remoteVehicleSeat) seats it.
    void runRiders(RemoteReservations &remotes, const OwnedVehicles &players, uint64_t now) {
        const bool natives = nativeExists(0xB92F63573DF1AF55ull) != FALSE && nativeExists(0x5B6F41FD2C24319Eull) != FALSE;
        if (!natives && !saidNoEnterTask_) {
            saidNoEnterTask_ = true;
            logLine("SixM car: TASK_ENTER_VEHICLE / TASK_LEAVE_VEHICLE unavailable; other players are seated without the animation");
        }
        std::vector<Rider> next;
        for (unsigned i = 0; i < record_.riders && i < WorldVehiclesV1::riderCapacity; ++i) {
            const auto &st = record_.riderStates[i];
            if (!traffic::validRiderSeat(st.seat, st.flags)) continue;
            Rider r{st.player, st.car, st.flags, st.seat, false, now};
            for (const auto &old : riders_)
                if (old.player == st.player && old.car == st.car && old.flags == st.flags && old.seat == st.seat) r = old;
            uint64_t ticket = 0, model = 0;
            Vector3 at{};
            const Ped ped = replicaPeds.resolve(remotes, st.player);
            const bool haveReplica = ped.valid() && remotes.replicaOf(st.player, ticket, at, model) && ticket;
            const Slot *slot = nullptr;
            for (const auto &s : slots_) if (s.entity == st.car && s.carLive) slot = &s;
            const Vehicle car = slot ? (slot->ticketCurrent && ambient::recentCarPose(slot->verifiedPoseAt, now)
                                         ? slot->car : Vehicle{}) : players.carOf(st.car);
            const bool inCar = haveReplica && car.valid() && PED::IS_PED_IN_VEHICLE(ped, car, FALSE, FALSE, FALSE) && returned();
            // A rear-to-front move is still "in car". Retry only a verified empty
            // destination. Keep holding the actual rider throughout the transition.
            bool wrongSeat = false;
            if (inCar && slot && st.flags == traffic::enterSeated) {
                const auto occupant = VEHICLE::GET_PED_IN_VEHICLE_SEAT(car, int(st.seat));
                wrongSeat = returned() && !occupant.valid();
            }
            const auto action = traffic::riderAction(st.flags, haveReplica, car.valid(), inCar, r.tasked, now - r.since, natives, wrongSeat);
            if (traffic::holdRider(st.flags, haveReplica, car.valid(), inCar)) remotes.trafficRiders.insert(ticket);
            switch (action) {
            case traffic::RiderAction::enter:
            case traffic::RiderAction::enterJacking:
                ENTITY::FREEZE_ENTITY_POSITION(ped, FALSE);
                TASK::TASK_ENTER_VEHICLE(ped, car, 10000, int(st.seat), 1.f, action == traffic::RiderAction::enterJacking ? 1 | 8 : 1);
                r.tasked = true;
                logLine(action == traffic::RiderAction::enterJacking ? "SixM car rider_task jacking" : "SixM car rider_task entering");
                break;
            case traffic::RiderAction::seat:
                if (slot && slot->carTicket) {
                    // Never force the replica onto another occupant. In a jack,
                    // wait for the previous driver to leave before seating.
                    const auto occupant = VEHICLE::GET_PED_IN_VEHICLE_SEAT(car, int(st.seat));
                    if (returned() && !occupant.valid() && carSeat_(slot->carTicket, ticket, int(st.seat)))
                        remotes.trafficRiders.insert(ticket);
                }
                break;  // a player car: OwnedVehicles seats its riders from the server's seat list
            case traffic::RiderAction::exit:
                TASK::TASK_LEAVE_VEHICLE(ped, car, 0, Entity{}, Any(0), 0);
                r.tasked = true;
                logLine("SixM car rider_task exiting");
                break;
            default:
                break;
            }
            next.push_back(r);
        }
        riders_ = std::move(next);
    }
    void statsLine() {
        unsigned owned = 0, replicas = 0, drivers = 0, handles = 0;
        unsigned inactive = 0, reserve = 0, loading = 0, pending = 0, seating = 0, driving = 0;
        for (const auto &s : slots_) {
            (s.role == WorldVehicleV1::roleOwner ? owned : replicas) += s.carLive;
            drivers += s.seated;
            handles += s.car.valid();
            if (!s.carLive || s.kind != WorldVehicleV1::kindNpcVehicle) continue;
            const auto *e = entry(s.entity);
            if (!e || !traffic::wantsDriver(*e) || e->jacked) ++inactive;
            else if (!s.driverTicket) ++reserve;
            else if (!s.driverSubmitted) ++loading;
            else if (!s.driverLive) ++pending;
            else if (!s.seated) ++seating;
            else if (s.tasked) ++driving;
        }
        if (record_.count || cameraDeferrals_ || projectionFailures_ || occupancyDeferrals_ || pacedWaits_) {
            char counts[256];
            std::snprintf(counts, sizeof counts, "SixM driver stages inactive=%u reserve=%u loading=%u pending_driver=%u seating=%u seated=%u tasked=%u",
                          inactive, reserve, loading, pending, seating, drivers, driving);
            logLine(counts);
            std::snprintf(counts, sizeof counts, "SixM car admission requested=%u pending=%u camera_deferred=%u projection_failed=%u occupied=%u pacing_waits=%u streaming_deferred=%u",
                          unsigned(record_.count), unsigned(slots_.size()) - owned - replicas, cameraDeferrals_, projectionFailures_, occupancyDeferrals_, pacedWaits_, streamingDeferrals_);
            logLine(counts);
            streamingDeferrals_ = cameraDeferrals_ = projectionFailures_ = occupancyDeferrals_ = pacedWaits_ = 0;
        }
        if (!owned && !replicas && !statsLine_.errorFrames) return;
        unsigned smoothSnaps = 0;
        float yawMax = 0;
        for (auto &s : slots_) smoothSnaps += s.smooth.snaps, s.smooth.snaps = 0, yawMax = std::max(yawMax, std::abs(s.yaw.rate));
        char line[300];
        std::snprintf(line, sizeof line,
                      "SixM car stats owned=%u replicas=%u drivers=%u handles=%u error_m_mean=%.3f error_m_max=%.3f spawn_ms_p95=%u smooth_snaps=%u "
                      "yaw_rate_max=%.2f car_near_total=%u car_unknown_range_total=%u",
                      owned, replicas, drivers, handles, statsLine_.errorMean(), statsLine_.errorMax, statsLine_.spawnP95(), smoothSnaps, yawMax, nearReleases_, unknownReleases_);
        logLine(line);
        std::snprintf(line, sizeof line, "SixM car correction attempts accepted=%u blocked=%u rejected=%u terrain=%u reads=%u "
                      "max_residual_m=%.2f worst_entity=%llu worst_xy_m=%.2f worst_dz_m=%.2f age_ms=%llu at=%.1f,%.1f goal=%.1f,%.1f",
                      snapAccepted_, snapBlocked_, snapRejected_, snapStreaming_, snapReads_, maxResidual_,
                      (unsigned long long)worstCar_, worstFlat_, worstDz_, (unsigned long long)worstAgeMs_,
                      worstAt_.x, worstAt_.y, worstGoal_.x, worstGoal_.y);
        logLine(line);
        if (travelQueued_ || travelBlocked_ || roadFrames_) {
            std::snprintf(line, sizeof line, "SixM car travel queued=%u blocked=%u road_frames=%u", travelQueued_, travelBlocked_, roadFrames_);
            logLine(line);
            travelQueued_ = travelBlocked_ = roadFrames_ = 0;
        }
        snapAccepted_ = snapBlocked_ = snapRejected_ = snapStreaming_ = snapReads_ = 0;
        worstCar_ = worstAgeMs_ = 0;
        worstAt_ = worstGoal_ = {};
        maxResidual_ = worstFlat_ = worstDz_ = 0.f;
        statsLine_.reset();
    }

  public:
    TrafficHost() {
        const auto m = GetModuleHandleW(L"ViceHook.dll");
        if (!m) return;
        pedReserve_ = reinterpret_cast<PedReserve>(GetProcAddress(m, "reserveRemotePed"));
        pedCancel_ = reinterpret_cast<PedCancel>(GetProcAddress(m, "cancelRemotePed"));
        pedState_ = reinterpret_cast<PedState>(GetProcAddress(m, "remotePedState"));
        pedSubmit_ = reinterpret_cast<PedSubmit>(GetProcAddress(m, "remotePedSubmit"));
        pedHandle_ = reinterpret_cast<PedHandle>(GetProcAddress(m, "remotePedHandle"));  // optional (0.2.43 ViceHook)
        carReserve_ = reinterpret_cast<CarReserve>(GetProcAddress(m, "reserveRemoteVehicle"));
        carSubmit_ = reinterpret_cast<CarSubmit>(GetProcAddress(m, "remoteVehicleSubmit"));
        carState_ = reinterpret_cast<CarState>(GetProcAddress(m, "remoteVehicleState"));
        carRead_ = reinterpret_cast<CarRead>(GetProcAddress(m, "remoteVehicleRead"));
        carPresent_ = reinterpret_cast<CarPresent>(GetProcAddress(m, "remoteVehiclePresent"));
        carCancel_ = reinterpret_cast<CarCancel>(GetProcAddress(m, "cancelRemoteVehicle"));
        carSeat_ = reinterpret_cast<CarSeat>(GetProcAddress(m, "remoteVehicleSeat"));
    }
    /// Every game frame. True while there is a car to move or the gate is on.
    bool frame(const CharacterCapture &capture, RemoteReservations &remotes, const OwnedVehicles &players) {
        const auto pid = GetCurrentProcessId();
        if (!in_.available(pid)) record_ = {};
        else in_.read(pid, record_);
        const auto nowUs = presentationMicros();
        const auto now = GetTickCount64();
        if (usable_ && capture.replacingLocalBody(now) && permittedNow() && record_.epoch == epoch_
            && traffic::usable(record_, nowUs)) return true;
        const bool allowed = capture.pairWasEnabled && permittedNow();
        const bool current = capture.available && allowed && traffic::usable(record_, nowUs);
        if (residentWindow_.pause(record_, epoch_, now, allowed, current)) {
            if (usable_) logLine("SixM traffic: retaining native handles during a world update gap");
            usable_ = false;
            return true;
        }
        remotes.trafficRiders.clear();
        usable_ = current;
        haveViewer_ = capture.available;
        if (capture.available) {
            const Vector3 at{float(capture.record.x), float(capture.record.y), float(capture.record.z)};
            if (const uint64_t dt = now - meAt_; !meAt_ || dt >= 250) {  // how fast the player moves; a teleport is no speed
                const float v = meAt_ && dt < 2000 ? std::hypot(at.x - meWas_.x, at.y - meWas_.y, at.z - meWas_.z) * 1000.f / float(dt) : 0.f;
                mySpeed_ = v < 120.f ? v : 0.f;
                meWas_ = at;
                meAt_ = now;
            }
            me_ = {at.x, at.y, at.z};
        }
        if (!carReserve_ || !carSubmit_ || !carState_ || !carRead_ || !carPresent_ || !carCancel_ || !carSeat_) return gate_.traffic || gate_.parked;
        if (usable_ && record_.epoch != epoch_) {
            releaseAll("new session");
            trafficStrict_ = parkedStrict_ = {};
            lotArrival_ = {};
            epoch_ = record_.epoch;
        }
        if (!usable_) {
            if (!slots_.empty() || local_.flags || !riders_.empty() || !claims_.pending.empty()) releaseAll("no record");
            if (reported_ || lastSent_.flags) writeReport(now);
            return gate_.traffic || gate_.parked;
        }
        if (!pedHandle_ && !saidNoHandle_) {
            saidNoHandle_ = true;
            logLine("SixM car: this ViceHook has no remotePedHandle; owned NPC cars cannot drive, drivers stay undressed");
        }
        if (life_.due(now)) {
            lifecycle(capture, now);
            readLocal(players);
            claims(now);
        }
        runRiders(remotes, players, now);
        follow(capture, nowUs, now);
        const auto pass = npc::reportPass(reads_, report_, now);
        if (pass.read) readOwned(now);
        if (pass.report) writeReport(now);
        if (stats_.due(now)) statsLine();
        return !slots_.empty() || gate_.traffic || gate_.parked;
    }
    /// The density gate, after RemoteReservations::applyWorld (so it wins over the world-state traffic density).
    /// Moving traffic and parking require separate nearby replacements. Restore the
    /// native ambient stream naturally when a gate expires, never force a full
    /// population refill into occupied space on partial loss or teleport.
    /// IN-GAME CHECK: SET_RANDOM_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME, SET_PARKED_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME,
    /// SET_RANDOM_BOATS, SET_RANDOM_TRAINS, SET_DISABLE_RANDOM_TRAINS_THIS_FRAME and
    /// SET_ALL_VEHICLE_GENERATORS_ACTIVE_IN_AREA as in GTA V. `nominal`: the world-state traffic density (1 without).
    bool applyGate(float nominal) {
        const bool grantedTraffic = usable_ && record_.suppressTraffic, grantedParked = usable_ && record_.suppressParked;
        const auto now = GetTickCount64();
        const NativePose viewer{me_.x, me_.y, me_.z, 0.f};
        traffic::Coverage coverage{};
        bool trafficReady = false, parkingReady = false;
        if ((grantedTraffic || grantedParked) && haveViewer_ && record_.epoch == epoch_) {
            coverage = traffic::sharedCoverage(record_, viewer);
            for (const auto &s : slots_) {
                if (!s.ticketCurrent || !traffic::ticketReady(s.carLive, s.car.valid(), s.shownOnce, s.hidden, s.fading,
                        s.kind == WorldVehicleV1::kindParkedVehicle, s.seated, s.verifiedPoseAt, now) ||
                    !traffic::withinStreet(s.submittedPose, viewer)) continue;
                const auto *e = entry(s.entity);
                if (!e || e->generation != s.generation || e->kind != s.kind || e->model != s.model ||
                    !traffic::streetCar(*e, viewer)) continue;
                if (s.kind == WorldVehicleV1::kindParkedVehicle) parkingReady = true;
                else trafficReady = true;
                if (trafficReady && parkingReady) break;
            }
        }
        if (!residentWindow_.holding) coverage.apply(trafficStrict_, parkedStrict_, grantedTraffic, grantedParked, trafficReady, parkingReady, now);
        // Bridge the curtain to the first painted shared car, even while its
        // model and native handle are still loading.
        const bool wantTraffic = trafficStrict_.on;
        const bool covered = curtainHeldNow() && sharedLot();
        const bool pending = lotArrival_.suppress(grantedParked, covered, parkingReady, now);
        const bool wantParked = parkedStrict_.on || covered || pending;
        const bool was = gate_.traffic || gate_.parked;
        if (gate_.set(wantTraffic, wantParked)) {
            gateFailed_ = extrasFailed_ = generatorFailed_ = false;
            logLine(wantTraffic && wantParked ? "SixM car gate: traffic and parking" :
                    wantTraffic ? "SixM car gate: moving traffic only" : "SixM car gate: parking only");
        }
        if (now >= nextRestore_) {
            const bool extrasOk = gate_.suppressBoatsAndTrains() || releaseBoatsAndTrains();
            const bool areasOk = gate_.suppressGenerators() || releaseGenerators();
            if (!extrasOk || !areasOk) nextRestore_ = now + 2000;
        }
        if (!wantTraffic && !wantParked) {
            if (was) {
                logLine("SixM car gate off: the game's own traffic back");
            }
            return grantedTraffic || grantedParked;
        }
        if (gateFailed_) return true;
        if (wantTraffic) {
            const float d = trafficStrict_.density(nominal);
            VEHICLE::SET_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(d);
            VEHICLE::SET_RANDOM_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(d);
        }
        if (wantParked) VEHICLE::SET_PARKED_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(0.f);
        if (!returned()) {
            gateFailed_ = true;
            logLine("SixM car gate: a vehicle density call is unavailable");
        }
        if (gate_.suppressBoatsAndTrains() && !extrasFailed_) {
            VEHICLE::SET_DISABLE_RANDOM_TRAINS_THIS_FRAME(TRUE);
            if (now >= nextExtras_) {
                nextExtras_ = now + 2000;
                VEHICLE::SET_RANDOM_BOATS(FALSE);
                const bool boats = returned();
                boatsOff_ |= boats;
                VEHICLE::SET_RANDOM_TRAINS(FALSE);
                const bool trains = returned();
                trainsOff_ |= trains;
                extrasFailed_ = !boats || !trains;
                if (extrasFailed_) logLine("SixM car gate: boat or train switch unavailable");
            }
        }
        // A late join can have shared parking long before moving traffic. Keep the
        // native generators off through that interval, independently of traffic.
        if (gate_.suppressGenerators() && !generatorFailed_ && now >= nextGenerators_ &&
            generatorsOff_.count() < leave::GeneratorAreas::most) {
            nextGenerators_ = now + 2000;
            const auto player = PLAYER::PLAYER_PED_ID();
            if (returned() && player.valid()) {
                const auto at = ENTITY::GET_ENTITY_COORDS(player, FALSE);
                if (returned() && std::isfinite(at.x) && std::isfinite(at.y) && std::isfinite(at.z)) {
                    VEHICLE::SET_ALL_VEHICLE_GENERATORS_ACTIVE_IN_AREA(Vector3{at.x - 150.f, at.y - 150.f, at.z - 80.f},
                                                                       Vector3{at.x + 150.f, at.y + 150.f, at.z + 80.f}, FALSE, FALSE);
                    if (returned()) {
                        if (!generatorsOff_.count()) logLine(wantTraffic ? "SixM generators off: shared traffic and parking" :
                                                                          "SixM generators off: shared parking only");
                        generatorsOff_.off(at.x, at.y, at.z);
                    } else {
                        generatorFailed_ = true;
                        logLine("SixM car gate: area switch unavailable, using parked density");
                    }
                }
            }
        }
        return true;
    }
    bool releaseBoatsAndTrains() {
        if (boatsOff_) {
            VEHICLE::SET_RANDOM_BOATS(TRUE);
            if (returned()) boatsOff_ = false;
        }
        if (trainsOff_) {
            VEHICLE::SET_RANDOM_TRAINS(TRUE);
            if (returned()) trainsOff_ = false;
        }
        nextExtras_ = 0;
        return !boatsOff_ && !trainsOff_;
    }
    bool releaseGenerators() {
        nextGenerators_ = 0;
        if (!generatorsOff_.count()) return true;
        // Never reset unrelated generators globally. Coalesced boxes cover the
        // original areas with the join tolerance on each side.
        constexpr float half = 150.f + leave::GeneratorAreas::joinM, up = 80.f + leave::GeneratorAreas::joinM;
        bool restored = true;
        for (unsigned i = 0; i < generatorsOff_.count(); ++i) {
            const auto &b = generatorsOff_.at(i);
            VEHICLE::SET_ALL_VEHICLE_GENERATORS_ACTIVE_IN_AREA(Vector3{b.x - half, b.y - half, b.z - up},
                                                               Vector3{b.x + half, b.y + half, b.z + up}, TRUE, FALSE);
            restored &= returned();
        }
        if (restored) {
            generatorsOff_.clear();
            logLine("SixM generators restored");
        }
        return restored;
    }
    bool releaseExtras() {
        const bool boatsAndTrains = releaseBoatsAndTrains();
        return releaseGenerators() && boatsAndTrains;
    }
    /// 0.2.43 fix 2: the strict traffic gate is on (AmbientSweep removes the game's own cars near the player meanwhile).
    bool strict() const { return trafficStrict_.on || parkedStrict_.on; }
    bool movingStrict() const { return trafficStrict_.on; }
    bool parkingStrict() const { return parkedStrict_.on; }
    /// Live server cars shown here (the evidence line).
    unsigned liveCars() const {
        unsigned n = 0;
        for (const auto &s : slots_) n += s.carLive;
        return n;
    }
    /// 0.2.43 no dead zone and teleport prewarm: the server's cars around the player (record entries, native frame): live
    /// ones by distance (0-40, 40-80, 80+ m) and the ones within readyM not live yet (being created).
    void census(unsigned bands[3], unsigned &pending, float readyM, unsigned *liveNear = nullptr) const {
        if (!usable_) return;
        const auto now = GetTickCount64();
        for (unsigned i = 0; i < record_.count && i < WorldVehiclesV1::capacity; ++i) {
            const auto &e = record_.entries[i];
            if (!traffic::isCar(e) || !e.entity) continue;
            const float d = std::hypot(e.x - me_.x, e.y - me_.y, e.z - me_.z);
            bool live = false;
            for (const auto &s : slots_) {
                if (s.entity == e.entity && s.generation == e.generation && s.model == e.model && s.kind == e.kind &&
                    s.ticketCurrent && traffic::ticketReady(s.carLive, s.car.valid(), s.shownOnce, s.hidden, s.fading,
                        s.kind == WorldVehicleV1::kindParkedVehicle, s.seated, s.verifiedPoseAt, now)) {
                    live = true;
                    break;
                }
            }
            if (live && liveNear && d <= readyM) ++*liveNear;
            if (live) ++bands[d < 40.f ? 0 : d < 80.f ? 1 : 2];
            else if (d <= readyM) ++pending;
        }
    }
    bool canPrepareParking() const {
        if (!usable_ || !haveViewer_ || !record_.suppressParked ||
            residentWindow_.holding || record_.epoch != epoch_) return false;
        if (!carReserve_ || !carSubmit_ || !carState_ || !carRead_ || !carPresent_ || !carCancel_ || !carSeat_) return false;
        return true;
    }
    // Never survey a new lot from a moving vehicle. Existing server lots
    // can still replace local parked traffic under the arrival curtain.
    uint64_t parkingSession() const { return !local_.car && record_.parkingOffer && canPrepareParking() ? epoch_ : 0; }
    bool sharedLot() const {
        return canPrepareParking() && traffic::nearbyLot(record_, {me_.x,me_.y,me_.z,0.f});
    }
    bool hasRecord() const { return usable_ && record_.count > 0; }
    unsigned nearReleases() const { return nearReleases_; }
    /// Every car this game holds a handle of (car_parts_host.inl).
    template <class F> void forEachCar(F &&f) const {
        for (const auto &s : slots_)
            if (s.car.valid()) f(s.car);
    }
    /// The car handles of every live server car and its driver (never swept: they are ViceHook's anyway).
    template <class F> void forEachLive(F &&f) const {
        for (const auto &s : slots_)
            if (s.carLive) f(s.car, s.driver);
    }
    /// How far the nearest street car stands from `at` (no closer one than `within`: `within`).
    float nearestCarM(const Vector3 &at, float within) const {
        if (usable_) for (const auto &s : slots_)
            if (s.carLive && s.ticketCurrent && s.car.valid())
                within = std::min(within, std::hypot(s.submittedPose.x - at.x, s.submittedPose.y - at.y, s.submittedPose.z - at.z));
        return within;
    }
    /// OutfitHost: each live driver with its model and the outfit hash of its index (creator_outfits.hpp).
    template <class F> void forEachDressable(F &&f) const {
        for (const auto &s : slots_)
            if (s.driverLive && s.driver.valid()) f(s.entity, s.driver, s.driverModel, creatorOutfitAt(s.driverModel, s.driverOutfit));
    }
    /// The street car the local player rides in while another player has its wheel: the game must not slide them over
    /// (OwnedVehicles::guardEntry). With nobody at the wheel it may, as in the game.
    Vehicle passengerCar() const {
        if (usable_) for (const auto &s : slots_)
            if (s.carLive && s.ticketCurrent && s.car.valid() &&
                traffic::sharedPassenger(local_, s.entity, s.ticketSeat) && traffic::wheelHeld(record_, s.entity)) return s.car;
        return {};
    }
    // ---- Super strength (power_moves_host.inl) ----
    Slot *slotOfCar(uint64_t entity) {
        for (auto &s : slots_)
            if (entity && s.entity == entity && s.carLive && s.ticketCurrent && s.car.valid()) return &s;
        return nullptr;
    }
    /// A car this game runs with no player in it.
    bool ownedCar(uint64_t entity, Vehicle &car) {
        const Slot *s = slotOfCar(entity);
        if (!s || s->role != WorldVehicleV1::roleOwner || s->ticketSeat >= -1 || local_.car == entity) return false;
        car = s->car;
        return true;
    }
    bool shownCar(uint64_t entity, Vehicle &car) {
        const Slot *s = slotOfCar(entity);
        if (!s) return false;
        car = s->car;
        return true;
    }
    void carried(uint64_t entity, uint64_t until) { if (Slot *s = slotOfCar(entity)) s->carriedUntil = until; }
    void tumbling(uint64_t entity, uint64_t until) { if (Slot *s = slotOfCar(entity)) s->tumbleUntil = until; }
    template <class F> void forEachStanding(F &&f) const {
        for (const auto &s : slots_)
            if (s.carLive && s.ticketCurrent && s.car.valid() && s.ticketSeat < -1 && local_.car != s.entity) f(s.entity, s.car, s.model, "");
    }
    /// Every street car this game shows, driven or parked, none with the local player in it: f(entity, car, velocity).
    template <class F> void forEachShown(F &&f) const {
        for (const auto &s : slots_)
            if (s.entity && s.carLive && s.ticketCurrent && s.car.valid() && local_.car != s.entity) f(s.entity, s.car, s.velocity);
    }
    /// 0.2.43 police: the handle of a live server car by the low 32 bits of its entity (WorldEntityV1::link), for the
    /// officers riding in it (npc_host.inl); invalid while unknown.
    Vehicle carHandle(uint32_t link) const {
        for (const auto &s : slots_)
            if (link && uint32_t(s.entity) == link && s.carLive && s.ticketCurrent) return s.car;
        return {};
    }
};
#else
struct TrafficHost {
    template <class R, class V> bool frame(const CharacterCapture &, R &, const V &) { return false; }
    bool applyGate(float) { return false; }
    bool releaseExtras() { return true; }
    bool strict() const { return false; }
    bool movingStrict() const { return false; }
    bool parkingStrict() const { return false; }
    unsigned liveCars() const { return 0; }
    void census(unsigned *, unsigned &, float, unsigned * = nullptr) const {}
    uint64_t parkingSession() const { return 0; }
    bool sharedLot() const { return false; }
    bool hasRecord() const { return false; }
    unsigned nearReleases() const { return 0; }
    template <class F> void forEachCar(F &&) const {}
    template <class F> void forEachLive(F &&) const {}
    template <class F> void forEachDressable(F &&) const {}
    Vehicle passengerCar() const { return {}; }
    float nearestCarM(const Vector3 &, float within) const { return within; }
    Vehicle carHandle(uint32_t) const { return {}; }
    bool ownedCar(uint64_t, Vehicle &) { return false; }
    bool shownCar(uint64_t, Vehicle &) { return false; }
    void carried(uint64_t, uint64_t) {}
    void tumbling(uint64_t, uint64_t) {}
    template <class F> void forEachStanding(F &&) const {}
    template <class F> void forEachShown(F &&) const {}
};
#endif
static TrafficHost *trafficHost = nullptr;  // the callback's, for OutfitHost (set in callback(), on the script fiber)
