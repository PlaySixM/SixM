// Included on the ViceHook game script fiber alongside CharacterCapture and RemoteReservations.
#ifdef VH_REMOTE_VEHICLE_VERSION
#include "hover_host.inl"  // Skyhook hoverbike
class OwnedVehicles {
    struct Lease {
        CarKey key{};
        flight::Pilot pilot{};
        uint64_t pilotUs{};
        uint64_t plumeAt{};
        // A hoverbike whose rider got off or fell in the air: it falls in this game by itself (frame() leaves it alone) until
        // the server has it somewhere else or somebody rides it. aloft: 1 the local player rode it, 2 another player.
        uint8_t aloft{};
        uint64_t aloftAt{}, fallAt{}, restAt{};
        NativePose fellFrom{};
        unsigned hoverBits{};  // Skyhook: DriverAttitude::hoverValid and the state byte while the local player hovers
        uint32_t queuedOver{}, followStation{};
        bool flightLogged{};
        Id model{};
        uint64_t ticket{}, correction{}, nextSeat{}, nextStreaming{}, driverWait{};
        uint64_t leasedAt{}, submittedAt{}, readAt{};
        unsigned noted{};  // the wait notes already logged for this lease (Note bits)
        bool attempted{}, submitted{}, firstRead{}, failed{};
        struct Seat { Id rider{}, ticket{}; bool local{}; RemoteExit exit{}; };
        std::array<Seat,maxTrialSeats> seated{};
        StrayWatch stray{};
        VehicleRecovery recovery{};
        // 0.2.41.1, frame-driven presentation (vehicle_follow.hpp): the car's own handle once proven (resolveCar), the
        // follower's state, and whether frame() moves this car (another player's, created, the local player not
        // driving it).
        Vehicle car{};
        uint64_t nextResolve{};
        unsigned resolveMisses{};
        VehicleFollow follow{};
        TargetSmoother smooth{};  // 0.2.43 smooth replicas: the presented target without its step changes
        bool framed{}, passenger{}, lent{};  // lent: super strength, this game runs it and nobody sits in it
        uint64_t carriedUntil{};
        PassengerVelocity cabin{};
        // 0.2.43, the car's look (vehicle_look_apply.hpp): the server's look put on this copy, the copy's last read (for
        // the client's reports), and whether the evidence line was logged.
        LookApplier look{};
        FirstPaint paint{};  // 0.2.48: unseen until its paint is on
        vlook::Look lastRead{};
        unsigned lastUnknown{};
        uint64_t lastReadAt{}, nextLookRead{}, nextStationRead{};
        bool lookEvidence{}, presetNoted{}, driving{};
        // 0.2.43 fix 3: this copy's repair memory (vehiclelook::Game::beginStates), the next radio track check, and the
        // driver's track's length once this game played it (audit 2: an ended track is never forced again).
        CopyCondition condition{};
        uint64_t nextRadio{};
        uint32_t radioTrack{};
        float radioDuration{};
        // 0.2.43 fix 4: the passenger's track follower (tries with backoff, then gives up), and what the condition lines
        // last logged for this car (the driver's read, the viewer's sets: logged when they change).
        RadioFollow radio{};
        PassengerStation station{};
        std::string conditionLogged, appliedLogged, paintLogged;
        bool rawLogged{};
        // 0.2.43 fix: the server's lock as this game shows it (carLocked), and whether the player is near enough to get in.
        DoorAccess doors{DoorAccess::unknown};
        uint64_t retryDoors{};
        bool nearPlayer{};
        bool used{};  // the local player sits in it or is getting in
        bool ridden{};  // another player sits in it
        uint64_t bornAt{};  // when this game first read this copy: from then on it could be seen (FirstPaint)
        Vehicle lastHandle{};  // review fix 14: the handle the lock and look were last put on (another one starts afresh)
    };
    std::array<Lease,maxTrialCars> leases{};
    VehicleIntent intents{}, latest{};
    // The client's mailboxes, held between ticks (HeldChannel, observation_channel.hpp).
    HeldChannel<VehicleIntent> input;
    HeldChannel<VehicleFeedback> output;
    // 0.2.43 looks (vehicle_look_records.hpp): the server's looks in, this game's reads out. Absent with a client that
    // did not negotiate vehicleLookCapability: nothing is applied or reported, the evidence lines still are.
    HeldChannel<VehicleLooks> lookInput;
    HeldChannel<VehicleLookReadback> lookOutput;
    VehicleLooks looks{};
    uint64_t nextLooksRead{};
    bool lookReadsChanged{};
    /// The driver re-reads the car they drive this often (a Mod Shop or Kerosene paint change reaches the others).
    static constexpr uint64_t driverLookReadMs=2000;
    RotationUnits rotationUnits;
    bool anyFramed{}, steerChecked{}, steerAvailable{};
    unsigned cabinFrames{}, cabinMoves{}, cabinSnaps{}, cabinRejected{};
    uint64_t cabinReportAt{};
    // Smooth sync C: the attitude of the car the local player drives, for the client's samples (DriverAttitude).
    HeldChannel<DriverAttitude> attitudeOutput;
    DriverAttitude driverAttitude{};
    bool attitudeChanged{};
    void readDriverAttitude(const Lease &l, uint64_t now) {
        if (l.pilot.flying) now = flightCaptureMs(now);
        if (l.hoverBits) now = std::uint64_t(std::int64_t(now) + frameClockLeadMs());  // even steps, even times
        // A level hover also needs to reach viewers before rotation units
        // have been learned. Publish the mode even if rotation reads fail.
        const unsigned flightFlags = l.pilot.flying ? DriverAttitude::pilotFlying |
            (l.pilot.thrust > 0.f ? DriverAttitude::pilotBoosting : 0u) | DriverAttitude::throttleBits(l.pilot.throttle) | l.hoverBits : 0u;
        if (l.model == flight::donor) {
            driverAttitude = {epoch, now, interval, flightFlags, l.key};
            attitudeChanged = true;
        }
        const Vector3 rotation = ENTITY::GET_ENTITY_ROTATION(l.car, 2);
        if (!returned()) return;
        const float heading = ENTITY::GET_ENTITY_HEADING(l.car);
        if (!returned()) return;
        rotationUnits.observe({rotation.x, rotation.y, rotation.z}, heading);  // the driven car is level most of the time
        if (!rotationUnits.scale || !std::isfinite(rotation.x) || !std::isfinite(rotation.y)) return;
        constexpr float degrees = 180.f / std::numbers::pi_v<float>;
        const unsigned flags = DriverAttitude::rotationValid | flightFlags;
        driverAttitude = {epoch, now, interval, flags, l.key, std::remainder(rotation.x / rotationUnits.scale * degrees, 360.f),
                          std::remainder(rotation.y / rotationUnits.scale * degrees, 360.f)};
        attitudeChanged = true;
    }
    unsigned handleLogs{}, lentSeen{}, lentTurn{};
    // Every vehicle model streamed for a current lease -> when REQUEST_MODEL was last issued for it.
    std::map<Id,uint64_t> requestedModels;
    static bool modelLoaded(Id model) {
        nativeInit(0x622A2E49ED7C4747ull); // HAS_MODEL_LOADED
        nativePush64(model); auto result=nativeCall();
        return returned() && result && result[0]!=0;
    }
    // 0.2.38: the request is repeated every second until the model is in (report 2026-12-14: from 19:51 to
    // 20:23 no SixM car was created, ground cars included, while the log showed nothing; a one-shot request that the
    // streamer dropped would wait for ever).
    bool modelReady(Id model, uint64_t now) {
        auto it=requestedModels.find(model);
        if(it!=requestedModels.end() && modelLoaded(model)) return true;
        if(it==requestedModels.end() || now-it->second>=1000) {
            nativeInit(0x9DB903CF05D701C5ull); // REQUEST_MODEL, keep the complete 64-bit key
            nativePush64(model); nativePush64(0); nativeCall();
            if(!returned()) return false;
            requestedModels[model]=now;
        }
        return modelLoaded(model);
    }
    // Evidence only (the names are "corroborated" in the native table, not behaviour-checked): does the game know it?
    static int modelFact(uint64_t native, Id model) {
        nativeInit(native); nativePush64(model); auto result=nativeCall();
        return returned() && result ? int(result[0]!=0) : -1;
    }
    enum Note : unsigned { waitReserve=1, waitCollision=2, waitModel=4, waitCreate=8, modelFacts=16, collisionSkipped=32, waitSettle=64, seatLost=128,
                           readFailing=256, modelRetrying=512 };
    // The local player's seat (0.2.38, report 2026-12-14: after getting into a new car the camera sometimes
    // stays put when the car turns). SixM puts the player in with a warp (SET_PED_INTO_VEHICLE) the moment the car
    // exists, which on a replace is right after the exit from the old car. The warp now waits until the player has
    // been out of any vehicle for a second and the gameplay camera renders (at most 3 s), and the log records what
    // the camera did after each seat, so the next test shows whether the warp was the cause (TECHNICAL_UNKNOWNS U13).
    static constexpr uint64_t settleMs=1000, cameraWaitMs=3000, cameraWatchMs=20000;
    uint64_t onFootSince{};
    bool inVehicle{};
    struct CameraWatch { CarKey key{}; uint64_t until{}; unsigned samples{}, wide{}; float widest{}; bool warped{}; } camera;
    static float cameraHeading() { const float h=CAM::GET_GAMEPLAY_CAM_RELATIVE_HEADING(); return returned() && std::isfinite(h) ? h : 0.f; }
    void cameraSeated(const Lease &l,bool warped,uint64_t now) {
        const bool gameplay=CAM::IS_GAMEPLAY_CAM_RENDERING() && returned();
        const bool cinematic=CAM::IS_CINEMATIC_CAM_RENDERING() && returned();
        char facts[120];
        std::snprintf(facts,sizeof(facts),"via=%s gameplay_cam=%d cinematic_cam=%d rel_heading=%.1f",warped?"warp":"enter",int(gameplay),int(cinematic),
                      cameraHeading());
        event("camera_at_seat",l,facts);
        camera={l.key,now+cameraWatchMs,0,0,0.f,warped};
    }
    // While the player drives the car it was seated in, how far the camera stays from straight behind (relative
    // heading). A camera that follows stays near 0 between turns; one that doesn't drifts as the car turns.
    void cameraSample(uint64_t now) {
        if(!camera.until) return;
        if(now<camera.until) {
            if(!inVehicle) return;
            const auto player=PLAYER::PLAYER_PED_ID();
            if(!returned()) return;
            const float speed=ENTITY::GET_ENTITY_SPEED(player);
            if(!returned() || !(speed>8.f)) return;
            const float h=std::abs(cameraHeading());
            ++camera.samples;
            if(h>60.f) ++camera.wide;
            camera.widest=std::max(camera.widest,h);
            return;
        }
        char line[200];
        std::snprintf(line,sizeof(line),"SixM vehicle camera_follow entity=%llu spawn=%llu via=%s moving_samples=%u off_by_over_60=%u widest=%.0f",
                      camera.key.entity,camera.key.spawn,camera.warped?"warp":"enter",camera.samples,camera.wide,camera.widest);
        logLine(line);
        camera={};
    }
    static constexpr uint64_t noteAfterMs=3000, createGiveUpMs=15000;  // collision and model: vehicle_look_apply.hpp
    RecordChannel<VehicleCreateReport> reports;
    bool reportsOpen{};
    uint64_t reportSerial{};
    void report(const Lease &l,VehicleCreateReport::State state,const char *reason) {
        if(!reportsOpen) reportsOpen=reports.open(GetCurrentProcessId(),true);
        if(!reportsOpen) return;
        VehicleCreateReport r{};
        r.serial=++reportSerial; r.stamp=GetTickCount64(); r.model=l.model; r.entity=l.key.entity; r.spawn=l.key.spawn;
        r.state=state;
        menuCopyText(r.reason,sizeof(r.reason),reason);
        reports.transfer(r,true);
    }
    // A create that cannot complete: logged with its reason, and reported when the local player was to drive it.
    void fail(Lease &l,const char *reason,bool self,const char *detail=nullptr) {
        l.failed=true;
        event("create_failed",l,detail ? detail : reason);
        if(self) report(l,VehicleCreateReport::failed,reason);
    }
    Id epoch{}; unsigned interval{};
    CarStreamGrace streamGrace{};
    HMODULE module=GetModuleHandleW(L"ViceHook.dll");
#define SIXM_VEHICLE_EXPORT(name) decltype(&name) name##Fn=reinterpret_cast<decltype(&name)>(GetProcAddress(module,#name))
    SIXM_VEHICLE_EXPORT(reserveRemoteVehicle);
    SIXM_VEHICLE_EXPORT(remoteVehicleSubmit);
    SIXM_VEHICLE_EXPORT(remoteVehicleState);
    SIXM_VEHICLE_EXPORT(remoteVehicleRead);
    SIXM_VEHICLE_EXPORT(remoteVehiclePresent);
    SIXM_VEHICLE_EXPORT(cancelRemoteVehicle);
    SIXM_VEHICLE_EXPORT(remoteVehicleBackendAvailable);
    SIXM_VEHICLE_EXPORT(remoteVehicleSeat);
    using Correct=BOOL (*)(uint64_t,Vector3,float);
    Correct correct=reinterpret_cast<Correct>(GetProcAddress(module,"remoteVehicleCorrect"));
    using Unseat=BOOL (*)(uint64_t,uint64_t);
    Unseat unseat=reinterpret_cast<Unseat>(GetProcAddress(module,"remoteVehicleUnseat"));
#undef SIXM_VEHICLE_EXPORT
    bool ready() const {
        return reserveRemoteVehicleFn && remoteVehicleSubmitFn && remoteVehicleStateFn && remoteVehicleReadFn &&
               remoteVehiclePresentFn && cancelRemoteVehicleFn && remoteVehicleBackendAvailableFn && remoteVehicleSeatFn && unseat && correct &&
               remoteVehicleBackendAvailableFn();
    }
    static void event(const char* what,const Lease &l,const char *detail=nullptr) {
        char line[512];  // 0.2.43 fix 4: a condition_applied line names up to 11 slots
        std::snprintf(line,sizeof(line),"SixM vehicle %s entity=%llu spawn=%llu ticket=%llu model=0x%016llX%s%s",what,l.key.entity,l.key.spawn,
                      l.ticket,l.model,detail ? " " : "",detail ? detail : "");
        logLine(line);
    }
    // ---- the car's own handle (0.2.41.1) ------------------------------------------------------------------------------
    // ViceHook keeps native handles to itself; frame-driven presentation needs the car's to set its velocity. A handle is
    // taken only when it is this car beyond doubt: a vehicle of this script (ViceHook's, which owns every SixM car), of
    // the lease's model, standing exactly where remoteVehicleRead just read the ticket's car (5 cm), and no other lease's.
    // Candidates: the car the local player uses, then the player's nearby vehicles (GET_PED_NEARBY_VEHICLES, the game's
    // managed array as Kerosene reads it, MIT; the same layout ReplicaPeds reads for peds). Checked again every tick.
    static constexpr uint64_t kEntityModel = 0x6DEF2C9A2589560Cull;       // GET_ENTITY_MODEL (64-bit key)
    static constexpr uint64_t kBelongsToThisScript = 0x341ECCCD9DD4E67Full;  // DOES_ENTITY_BELONG_TO_THIS_SCRIPT
    static constexpr uint64_t kNearbyVehicles = 0x05DEF27D30079634ull;    // GET_PED_NEARBY_VEHICLES(Ped, Any)
    static constexpr uint64_t kSteerBias = 0x1611B03C7B2551EEull;         // SET_VEHICLE_STEER_BIAS(Vehicle, float)
    static bool readableMemory(uint64_t p, size_t n) {
        if (p < 0x10000 || p + n < p) return false;
        MEMORY_BASIC_INFORMATION mi{};
        for (uint64_t q = p & ~0xFFFull; q < p + n; q += 0x1000)
            if (!VirtualQuery(reinterpret_cast<void *>(q), &mi, sizeof(mi)) || mi.State != MEM_COMMIT ||
                (mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) || !(mi.Protect & 0xEE))
                return false;
        return true;
    }
    bool isCar(const Lease &l, Vehicle e, const VhVehicleView &v) const {
        if (!e.valid()) return false;
        for (const auto &other : leases) if (&other != &l && other.key.entity && other.car == e) return false;
        const bool exists = ENTITY::DOES_ENTITY_EXIST(e);
        if (!returned() || !exists) return false;
        const auto model = vh::invoke<uint64_t>(kEntityModel, e);
        if (!returned() || model != v.model) return false;
        const BOOL ours = vh::invoke<BOOL>(kBelongsToThisScript, e);
        if (!returned() || !(uint32_t(ours) & 0xFF)) return false;
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(e, FALSE);
        if (!returned()) return false;
        return std::hypot(at.x - v.position.x, at.y - v.position.y, at.z - v.position.z) < .05f;
    }
    void resolveCar(Lease &l, const VhVehicleView &v, uint64_t now) {
        if (l.car.valid()) {
            if (isCar(l, l.car, v)) return;
            if (l.paint.busy()) {  // its handle goes while it waits for its paint: never left unseen
                const bool there = ENTITY::DOES_ENTITY_EXIST(l.car);
                if (returned() && there && vh::invoke<uint64_t>(kEntityModel, l.car) == v.model && returned()) ENTITY::RESET_ENTITY_ALPHA(l.car);
                l.paint.done = true;
            }
            l.car = {};
            l.follow.reset();
        }
        if (now < l.nextResolve) return;
        l.nextResolve = now + 500;
        const auto player = PLAYER::PLAYER_PED_ID();
        if (!returned() || !player.valid()) return;
        if (v.localSeat >= -1) {
            const auto using_ = PED::GET_VEHICLE_PED_IS_USING(player, FALSE);
            if (returned() && isCar(l, using_, v)) l.car = using_;
        }
        if (!l.car.valid()) {
            alignas(16) uint64_t buf[8] = {};
            vh::invoke<void>(kNearbyVehicles, player, reinterpret_cast<Any>(buf));
            const uint64_t arr = returned() ? buf[0] : 0;
            if (readableMemory(arr, 0x30)) {
                const auto *q = reinterpret_cast<const uint64_t *>(arr);
                const uint64_t count = q[2];
                if (count && count <= 512 && readableMemory(arr + 0x28, size_t(count) * 16))
                    for (uint64_t i = 0; i < count && !l.car.valid(); ++i) {
                        Vehicle e{};
                        e.a = q[5 + i * 2];
                        e.b = q[6 + i * 2];
                        if (isCar(l, e, v)) l.car = e;
                    }
            }
        }
        if (l.car.valid()) {
            l.follow.reset();
            if (!(l.car == l.lastHandle)) {
                // Review fix 14: another copy (re-created): its lock and the driver's door are set again, and its look put
                // on again (not on the car the local player drives: the driver's look is its own).
                l.doors = DoorAccess::unknown; l.retryDoors = 0;
                if (!l.driving) l.look = {};
                l.paint = {};
                l.paint.born = l.bornAt;
                l.lastHandle = l.car;
            }
            if (handleLogs < 64) { ++handleLogs; event("handle_found", l, "presentation=velocity"); }
        } else if (++l.resolveMisses == 4 && handleLogs < 64) {
            ++handleLogs;
            event("handle_not_found", l, "presentation=teleport_each_frame");
        }
    }
    // ---- the car's look (0.2.43) --------------------------------------------------------------------------------------
    // With the car's handle (resolveCar): the evidence line once (VEHICLES.md step 1: what this game's copy reads), the
    // server's look put on (LookApplier), and the copy read again after each check and, while the local player drives
    // it, every driverLookReadMs. IN-GAME CHECK: the whole path (step 5 of VEHICLES.md): B sees A's colour within 1 s.
    // A read is about 50 native calls: at most lookBudgetPerTick reads, fits or checks per tick, so 32 cars arriving
    // at once are read over a few ticks instead of in one.
    static constexpr unsigned lookBudgetPerTick=4;
    unsigned lookBudget{};
    unsigned conditionLogs{};
    void readLook(Lease &l,uint64_t now) {
        if(lookBudget) --lookBudget;
        // 0.2.43 fix: the driver's read carries the radio station (vlook::radioSlot): passengers and viewers tune to it.
        l.lastRead=vehiclelook::read(l.car,l.lastUnknown,l.driving);
        l.lastReadAt=now;
        lookReadsChanged=true;
        if(l.driving) logDriverCondition(l);
    }
    /// 0.2.43 fix 4: the driver's condition as read, logged when it changes (the live test's crash left no trace of what
    /// the driver's game read), and once per car the health getters' raw cells (vehiclelook::cellNumber decodes them).
    void logDriverCondition(Lease &l) {
        if(conditionLogs>=96) return;
        char facts[200];
        auto text=vehiclelook::conditionText(l.lastRead);
        // 0.2.43 fix 5: the raw cells again whenever the read changes (the crash test needs the health the game kept).
        if(!l.rawLogged || text!=l.conditionLogged) {
            l.rawLogged=true;
            ++conditionLogs;
            auto raw=[&](uint64_t native) { const auto r=vehiclelook::rawCell(l.car,native); return r ? (unsigned long long)*r : ~0ull; };
            std::snprintf(facts,sizeof facts,"body=0x%016llX engine=0x%016llX tank=0x%016llX dirt=0x%016llX",raw(vehiclelook::kBodyHealth),
                          raw(vehiclelook::kEngineHealth),raw(vehiclelook::kTankHealth),raw(vehiclelook::kDirt));
            event("condition_raw",l,facts);
        }
        if(text==l.conditionLogged) return;
        l.conditionLogged=text;
        ++conditionLogs;
        event("condition_read",l,text.c_str()+1);  // without the leading blank
    }
    /// 0.2.43 car colour fix: the copy's preset and paint as read (with the paint items' colours), logged when they change:
    /// the driver's line and a viewer's read-back of the same car should show the same preset, items and colours.
    unsigned paintLogs{};
    void logPaint(Lease &l,const char *what) {
        if(paintLogs>=96) return;
        auto paint=vlook::paintPart(l.lastRead);
        paint.preset=l.lastRead.preset;
        const auto text=vlook::format(paint);
        if(text==l.paintLogged) return;
        l.paintLogged=text;
        ++paintLogs;
        char facts[160];
        std::snprintf(facts,sizeof facts,"entity=%llu spawn=%llu model=0x%016llX rev=%llu",l.key.entity,l.key.spawn,l.model,l.look.rev);
        vehiclelook::log(what,facts,paint,l.lastUnknown);
    }
    /// `remoteDriver`: another player drives this car (their game reports its condition and radio track).
    /// 0.2.48 (FirstPaint): a car that has just arrived is seen in its own paint, not in the game's pick first.
    void firstPaint(Lease &l,const CarLook *target,uint64_t now) {
        const int a=l.paint.alpha(target && target->look.hasPaint(),l.look.pending(target ? target->rev : 0),l.used,now,l.ridden);
        if(a<0) return;
        if(a>=255) ENTITY::RESET_ENTITY_ALPHA(l.car);
        else ENTITY::SET_ENTITY_ALPHA(l.car,a,FALSE);
    }
    void lookTick(Lease &l,const VhVehicleView &v,const CarLook *target,uint64_t now,bool remoteDriver) {
        // A crowded car park can exhaust the cosmetic budget before the
        // passenger's vehicle. Check our own cabin before that early return.
        if (target && v.localSeat >= 0 && !l.driving && remoteDriver) {
            const auto wanted = target->look.itemIn(vlook::radioSlot);
            if (l.station.due(wanted, now)) {
                if (wanted != l.station.station) {
                    l.radio = {};
                    l.nextRadio = now + 500;
                    l.radioTrack = 0;
                }
                if (l.station.retune(wanted, vehiclelook::readRadio(l.car,true), now))
                    vehiclelook::tuneRadio(l.car, wanted);
            }
        } else l.station = {};
        // Check the station cheaply between full condition reads. Send a
        // coherent look (station, track, time) only on an actual change.
        if (l.driving && v.localSeat == -1 && now >= l.nextStationRead) {
            l.nextStationRead = now + 250;
            const auto station = vehiclelook::readRadio(l.car, true);
            if (station > 0 && station != l.lastRead.itemIn(vlook::radioSlot)) l.nextLookRead = now;
        }
        if(!vehiclelook::available()) return;
        firstPaint(l,target,now);
        if(!lookBudget) return;
        char facts[160];
        if(!l.lookEvidence) {
            l.lookEvidence=true;
            readLook(l,now);
            std::snprintf(facts,sizeof facts,"entity=%llu spawn=%llu model=0x%016llX local_seat=%d",l.key.entity,l.key.spawn,l.model,v.localSeat);
            vehiclelook::log("look",facts,l.lastRead,l.lastUnknown);
        }
        // 0.2.43 car colour fix: the look's factory preset now goes on every copy, this one too (LookApplier, the
        // look_preset_put line); a preset of another kit (a police version's on a plain copy) cannot, and is noted once.
        std::string applied;
        vehiclelook::Game game{l.car,&l.condition,&applied};
        static const vlook::Look none{};
        // 0.2.43 fix: a held look is checked again every 5 s (a re-rolled paint put back), except on the car the local
        // player drives (their own change is reported, never undone).
        // Audit 2: the 5 s check puts the condition back only while another player drives the car (a parked car's damage
        // done here stays).
        const auto r=l.look.tick(target ? target->rev : 0,target ? target->look : none,now,game,!l.driving,l.driving,remoteDriver);  // review fix 10
        using E=LookApplier::Event;
        if(r.event!=E::none) {
            if(lookBudget) --lookBudget;
            std::snprintf(facts,sizeof facts,"rev=%llu asked=%u held=%u fitted=%u unknown=%u preset=0x%08X%s",l.look.rev,r.asked,r.held,r.fitted,
                          r.unknown,r.preset,r.presetPut ? " preset_put=1" : "");
            event(r.event==E::applied ? "look_applied" : r.event==E::held ? "look_held" : r.event==E::refitted ? "look_refitted" :
                  r.event==E::drifted ? "look_drifted" : "look_gave_up",l,facts);
            if(r.presetMissing && !l.presetNoted && target) {
                l.presetNoted=true;
                std::snprintf(facts,sizeof facts,"preset=0x%08X rev=%llu instead=0x%08X",target->look.preset,target->rev,r.preset);
                event("look_preset_other_kit",l,facts);
            }
        }
        // 0.2.43 fix 4: the condition put on this copy, each slot as wanted and as read back after (the live test's viewer
        // logged nothing about it). Logged when it differs from the last line for this car.
        if(!applied.empty() && conditionLogs<96) {
            std::string line="rev="+std::to_string(l.look.rev)+(remoteDriver ? " driver=remote" : " driver=none")+applied;
            if(line!=l.appliedLogged) {
                l.appliedLogged=line;
                ++conditionLogs;
                event("condition_applied",l,line.c_str());
            }
        }
        // 0.2.43 fix 6: a health or dirt set on this copy read back on a later frame (the same frame's read never shows it).
        if(!l.driving) vehiclelook::settleNumbers(l.car);
        if(r.event==E::held || r.event==E::gaveUp) {
            readLook(l,now);
            logPaint(l,"look_readback");  // 0.2.43 car colour fix: what this copy shows, read back after the look went on
        }
        if(v.localSeat==-1 && now>=l.nextLookRead && lookBudget) {  // the local player drives it: their changes are reported
            l.nextLookRead=now+driverLookReadMs;
            readLook(l,now);
            logPaint(l,"look_driver_read");
        }
        // 0.2.43 fix 3: a passenger in another player's car hears the driver's song at the driver's point in it. Audit 2: only
        // a passenger (a station plays one timeline per game: following a car one stands next to took over the player's own
        // radio, and two such cars fought over it) and only while that player drives (a parked car's last song is not
        // forced again and again).
        if(target && !l.driving && v.localSeat>=0 && remoteDriver && now>=l.nextRadio) followRadio(l,target->look,now);
    }
    unsigned radioLogs{};
    RadioFollow::Game radioGame{};
    /// 0.2.43 fix 4 (RadioFollow): a track is forced at most 3 times 1, 3 and 6 s apart, a skip at most 3 times, then given
    /// up; two tracks given up with no force ever taking turn forcing off for this game (the station is still followed).
    /// Each action and outcome is logged once per track.
    void followRadio(Lease &l,const vlook::Look &look,uint64_t now) {
        l.nextRadio=now+RadioFollow::checkMs;
        const uint32_t station=look.itemIn(vlook::radioSlot), track=look.itemIn(vlook::radioTrackSlot), start=look.itemIn(vlook::radioStartSlot);
        if(!station || station==vlook::radioOff || !track || !start || !vehiclelook::trackSettable()) return;
        if (!l.car.valid() || vehiclelook::readRadio(l.car,true) != int64_t(station)) return;
        if (station != l.followStation || track != l.radio.track) {
            l.followStation = station;
            l.queuedOver = 0;
            l.radio = {};
        }
        const auto here=vehiclelook::trackOf(station);
        if(here.track==track && here.duration>0.f) { l.radioTrack=track; l.radioDuration=here.duration; }
        const float want=radioPosition(start,now);
        const auto plan=l.radio.next(here.track,here.time,here.duration,track,want,l.radioTrack==track ? l.radioDuration : 0.f,radioGame);
        l.nextRadio=now+plan.waitMs;
        if(plan.step==RadioStep::force) {
            const float advance = radioQueueAdvance(plan.tries,l.queuedOver,here.track,track,here.time,here.duration);
            if (advance > 0 && vehiclelook::has(vehiclelook::kAdvanceStation)) {
                const auto advanced = vh::invoke<BOOL>(vehiclelook::kAdvanceStation,station,advance);
                event(returned() && (advanced & 0xff) ? "radio_queue_advanced" : "radio_advance_failed", l);
            } else if (!l.queuedOver || here.track != l.queuedOver) {
                if (vehiclelook::queueTrack(station,track)) l.queuedOver=here.track;
                else event("radio_queue_unavailable",l);
            }
        }
        else if(plan.step==RadioStep::skip) vh::invoke<BOOL>(vehiclelook::kSkipToTime,uint64_t(station),want);
        using N=RadioFollow::Note;
        if(plan.note==N::none || radioLogs>=96) return;
        ++radioLogs;
        // The car's station on this game too: a force that never takes on a station this game does not play says why.
        const int64_t carStation=(plan.note==N::gaveUp || plan.note==N::off) ? vehiclelook::readRadio(l.car,true) : -2;
        char car[16]="-", facts[220];
        if(carStation>=0) std::snprintf(car,sizeof car,"0x%08X",unsigned(carStation));
        std::snprintf(facts,sizeof facts,"station=0x%08X track=0x%08X here=0x%08X at=%.1f length=%.1f want=%.1f tries=%u car_station=%s",
                      station,track,here.track,here.time,here.duration,want,plan.tries,car);
        event(plan.note==N::forced ? "radio_track_forced" : plan.note==N::took ? "radio_track_took" : plan.note==N::skipped ? "radio_track_skipped" :
              plan.note==N::gaveUp ? "radio_track_gave_up" : "radio_track_sync_off",l,facts);
        if(plan.note==N::off) logLine("SixM vehicle radio: forcing the driver's track never took on this game; passengers follow the station only");
    }
    void publishLookReads(uint64_t now) {
        if(!lookReadsChanged) return;
        const auto pid=GetCurrentProcessId();
        VehicleLookReadback out{epoch,now,interval};
        for(const auto &l:leases)
            if(l.key.entity && l.lastReadAt && out.count<out.cars.size())
                out.cars[out.count++]={l.key,l.lastReadAt,l.look.appliedRev,l.lastUnknown,l.driving ? 1u : 0u,l.lastRead};
        if(lookOutput.write(pid,out)) lookReadsChanged=false;
    }
    // ---- getting into another player's car (0.2.43 fix, vehicle_presentation.hpp entrySeat and EntryGuard) -------------
    KeyEdge keyF{}, keyG{};
    bool entryNativesChecked{}, entryNatives{}, guardNatives{};
    EntryGuard guard{};
    Vehicle guardCar{};
    // SixM's last TASK_ENTER_VEHICLE for a passenger seat (EntryGuard ownTask): its car and when.
    Vehicle taskCar{};
    uint64_t taskAt{};
    // 0.2.43 entry-start fix: the passenger entry the assist started, watched until the player is getting in.
    Vehicle startCar{};
    CarKey startKey{};
    uint64_t startTicket{};
    int startSeat{-2};
    uint64_t startAt{};
    unsigned startRetries{};
    bool startReasserted{};
    bool shuffleBlocked{};  // pcfPreventAutoShuffleToDriversSeat is set on the local player (flagPed)
    Ped flagPed{};
    static constexpr uint64_t kTrySeat = 0x29BE432D90B37A53ull;     // GET_SEAT_PED_IS_TRYING_TO_ENTER(Ped) -> int
    static constexpr uint64_t kJacking = 0xE2049E25B51B006Eull;     // IS_PED_JACKING(Ped) -> BOOL
    static constexpr uint64_t kClearTasks = 0xE9500D321E10C3EDull;  // CLEAR_PED_TASKS(Ped, BOOL, BOOL)
    static constexpr uint64_t kIntoVehicle = 0x61E3F9C208A4F29Dull; // SET_PED_INTO_VEHICLE(Ped, Vehicle, seat) (VISE: called)
    static constexpr uint64_t kConfigFlag = 0x40BE3B9CE6EC01B3ull;  // SET_PED_CONFIG_FLAG(Ped, id, BOOL)
    void checkEntryNatives() {
        if(entryNativesChecked) return;
        entryNativesChecked=true;
        entryNatives=nativeExists(0xB92F63573DF1AF55ull)!=FALSE && nativeExists(0x355B131B1FAD3E4Eull)!=FALSE;
        guardNatives=entryNatives && nativeExists(kTrySeat)!=FALSE && nativeExists(kJacking)!=FALSE && nativeExists(kClearTasks)!=FALSE &&
                     nativeExists(kIntoVehicle)!=FALSE && nativeExists(kConfigFlag)!=FALSE;
        if(!entryNatives) logLine("SixM vehicle entry: TASK_ENTER_VEHICLE or IS_VEHICLE_SEAT_FREE unavailable; the game's own entry only");
        else if(!guardNatives) logLine("SixM vehicle entry: a guard native is unavailable; entries into other players' cars are not watched");
    }
    const DesiredCar *intentOf(const Lease &l) const {
        for(unsigned i=0;i<intents.count && i<intents.cars.size();++i) if(intents.cars[i].key==l.key) return &intents.cars[i];
        return nullptr;
    }
    static constexpr uint64_t kHasDoor = 0x668E1BDBC2DA5019ull;    // _DOES_VEHICLE_HAVE_DOOR(Vehicle, door) -> BOOL (rage.tools)
    static constexpr uint64_t kModelSeats = 0x00C5E83C65A878C9ull; // GET_VEHICLE_MODEL_NUMBER_OF_SEATS(model) -> int
    bool doorChecked{}, doorNative{}, seatsNative{};
    /// Passenger seats this copy really has (0.2.43 fix 2). GET_VEHICLE_MAX_NUMBER_OF_PASSENGERS said 5 for a
    /// two-seat car (0xC5DFEB180225A12A): seat 1 (rear left) was picked, a
    /// seat the car does not have, and the game's entry fell back to the driver's seat. As ViceHook (VI-MP lesson 4): never
    /// past the model's seat count; and, on a car with front doors, a front or rear seat only with its own door, as the
    /// game's scripts test _DOES_VEHICLE_HAVE_DOOR(car, 1 or 3) before TASK_ENTER_VEHICLE. IN-GAME CHECK: both natives.
    int passengerSeats(const Lease &l,bool *usable) {
        if(!doorChecked) { doorChecked=true; doorNative=nativeExists(kHasDoor)!=FALSE; seatsNative=nativeExists(kModelSeats)!=FALSE; }
        int passengers=VEHICLE::GET_VEHICLE_MAX_NUMBER_OF_PASSENGERS(l.car);
        if(!returned()) passengers=0;
        int modelSeats=0;
        if(seatsNative) { modelSeats=vh::invoke<int>(kModelSeats,l.model); if(!returned()) modelSeats=0; }
        bool doors[4]{};
        if(doorNative)
            for(int d=0;d<4;++d) { const BOOL has=vh::invoke<BOOL>(kHasDoor,l.car,d); doors[d]=returned() && (uint32_t(has)&0xFF); }
        return usableSeats(passengers,modelSeats,doorNative ? doors : nullptr,usable);
    }
    /// The native seat entrySeat picks on this copy (-2: none): a seat this car has, free in the server's seat list and in
    /// the game.
    int pickSeat(const Lease &l,const DesiredCar &want,bool driverKey,bool right) {
        bool usable[maxTrialSeats]{};
        const int passengers=passengerSeats(l,usable);
        bool free[maxTrialSeats]{};
        for(int i=0;i<passengers;++i) {
            if(!usable[i] || want.riders[size_t(i+1)]) continue;
            const BOOL seatFree=VEHICLE::IS_VEHICLE_SEAT_FREE(l.car,i);
            free[i]=returned() && (uint32_t(seatFree)&0xFF);
        }
        const BOOL driverSeatFree=VEHICLE::IS_VEHICLE_SEAT_FREE(l.car,-1);
        const bool driverFree=!want.riders[0] && returned() && (uint32_t(driverSeatFree)&0xFF);
        return entrySeat(driverKey,driverFree,free,passengers,right);
    }
    /// TASK_ENTER_VEHICLE for `seat` with its door open on this game (never the driver's door while another player drives).
    void enterSeat(Ped player,const Lease &l,int seat,uint64_t now) {
        if(seat>=0 && seat<3) VEHICLE::SET_VEHICLE_INDIVIDUAL_DOORS_LOCKED(l.car,seat+1,1);  // door 1..3 (4, 5: hood, trunk)
        else if(seat<0) VEHICLE::SET_VEHICLE_INDIVIDUAL_DOORS_LOCKED(l.car,0,1);
        ENTITY::FREEZE_ENTITY_POSITION(player,FALSE);
        // Speed 2: the player runs to the door, as GTA Online's entry. Flags 1: resume if interrupted.
        TASK::TASK_ENTER_VEHICLE(player,l.car,10000,seat,2.f,1);
        taskCar=seat>=0 ? l.car : Vehicle{};
        taskAt=now;
    }
    /// The local player's seat in `car` (-2: none), seats -1 .. passengers-1 (as ViceHook's remoteVehicleRead).
    static int seatIn(Vehicle car,Ped player) {
        int passengers=VEHICLE::GET_VEHICLE_MAX_NUMBER_OF_PASSENGERS(car);
        if(!returned() || passengers<0) return -2;
        passengers=std::min<int>(passengers,int(maxTrialSeats)-1);
        for(int s=-1;s<passengers;++s) {
            const auto occupant=VEHICLE::GET_PED_IN_VEHICLE_SEAT(car,s);
            if(!returned()) return -2;
            if(occupant==player) return s;
        }
        return -2;
    }
    /// Every frame (EntryGuard): the local player's entry into, or ride in, a SixM car another player drives.
    void guardEntry(Ped player,uint64_t now,Vehicle passengerCar) {
        if(!guardNatives) return;
        const Vehicle using_=PED::GET_VEHICLE_PED_IS_USING(player,FALSE);
        const bool usingCar=returned() && using_.valid();
        Lease *lease=nullptr;
        if(usingCar) for(auto &l:leases) if(l.key.entity && l.car.valid() && l.car==using_) lease=&l;
        const DesiredCar *want=lease ? intentOf(*lease) : nullptr;
        const bool remoteDriver=want && want->riders[0] && want->riders[0]!=intents.self;
        // No auto shuffle into the driver's seat while another player drives the car the player uses (VI-MP lesson 1);
        // the flag goes again with that car, so the player's own cars shuffle as the game does.
        if(!(flagPed==player)) { flagPed=player; shuffleBlocked=false; }  // another ped (a character switch): its own flags
        // Shared street cars have no personal lease. On the passenger's game
        // a delayed driver replica can leave the wheel briefly vacant.
        const bool prevent=remoteDriver || (!lease && usingCar && passengerCar.valid() && passengerCar==using_);
        if(prevent!=shuffleBlocked) {
            if (prevent) {
                const auto existing=PED::GET_PED_CONFIG_FLAG(player,pcfPreventAutoShuffleToDriversSeat);
                if (returned() && !(existing & 0xff)) {
                    vh::invoke<void>(kConfigFlag,player,pcfPreventAutoShuffleToDriversSeat,TRUE);
                    shuffleBlocked=returned();
                }
            } else {
                vh::invoke<void>(kConfigFlag,player,pcfPreventAutoShuffleToDriversSeat,FALSE);
                if(returned()) shuffleBlocked=false;
            }
        }
        if(!lease || !want) { guard={}; guardCar={}; return; }
        if(!(guardCar==lease->car)) { guard={}; guardCar=lease->car; }
        const bool gettingIn=(uint32_t(PED::IS_PED_GETTING_INTO_A_VEHICLE(player))&0xFF) && returned();
        const bool jacking=(uint32_t(vh::invoke<BOOL>(kJacking,player))&0xFF) && returned();
        if(!gettingIn && !jacking) { guard.step(remoteDriver,false,false,-2,-2,now); return; }  // nothing to watch
        int trySeat=-2;
        if(gettingIn) { trySeat=vh::invoke<int>(kTrySeat,player); if(!returned()) trySeat=-2; }
        const int seat=seatIn(lease->car,player);
        const bool ownTask=taskCar==lease->car && now-taskAt<EntryGuard::stuckMs;
        const auto action=guard.step(remoteDriver,gettingIn,jacking,trySeat,seat,now,ownTask);
        if(action==EntryGuard::Action::none) return;
        auto &l=*lease;
        char facts[128];
        std::snprintf(facts,sizeof facts,"try_seat=%d seat=%d jacking=%d remote_driver=%d",trySeat,seat,int(jacking),int(remoteDriver));
        vh::invoke<void>(kClearTasks,player,FALSE,FALSE);
        if(action==EntryGuard::Action::reseat) {
            // Already in a passenger seat: back in it at once (CLEAR_PED_TASKS keeps a seated ped in the car).
            if(seatIn(l.car,player)!=seat) vh::invoke<void>(kIntoVehicle,player,l.car,seat);
            event("entry_reseated",l,facts);
            return;
        }
        if(action==EntryGuard::Action::redirect) {
            const Vector3 me=ENTITY::GET_ENTITY_COORDS(player,FALSE);
            const Vector3 at=ENTITY::GET_ENTITY_COORDS(l.car,FALSE);
            const float h=ENTITY::GET_ENTITY_HEADING(l.car);
            const int to=returned() ? pickSeat(l,*want,false,onRightSide(me.x,me.y,at.x,at.y,h)) : -2;
            if(to>=0 && seat==-1) {  // already in the driver's seat (the jack went through here): straight to a passenger seat
                vh::invoke<void>(kIntoVehicle,player,l.car,to);
                std::snprintf(facts+std::strlen(facts),sizeof facts-std::strlen(facts)," to=%d",to);
                event("entry_reseated",l,facts);
                return;
            }
            if(to>=0) {
                enterSeat(player,l,to,now);
                std::snprintf(facts+std::strlen(facts),sizeof facts-std::strlen(facts)," to=%d",to);
                event("entry_redirected",l,facts);
                return;
            }
        }
        event("entry_cleared",l,facts);  // hung, redirected too often, or no passenger seat free: F starts again
    }
    /// 0.2.43 entry-start fix (sixm::larp::entryStep): an assisted passenger entry that has not started within entryStartMs
    /// tries the seat on the other side once, then seats the player directly; cancelled when the player walks away.
    void startWatch(Ped player,uint64_t now) {
        Lease *lp=nullptr;
        for(auto &x:leases) if(x.car==startCar && x.key==startKey && x.ticket && x.ticket==startTicket) { lp=&x; break; }
        const DesiredCar *want=lp ? intentOf(*lp) : nullptr;
        if(!lp || !want || !passengerRetryAllowed(*want,startSeat)) { startCar={}; return; }
        auto &l=*lp;
        const bool aboard=(uint32_t(PED::IS_PED_IN_ANY_VEHICLE(player,FALSE,FALSE,FALSE))&0xFF)!=0;
        if(!returned()) return;
        const bool gettingIn=(uint32_t(PED::IS_PED_GETTING_INTO_A_VEHICLE(player))&0xFF)!=0;
        if(!returned()) return;
        const Vector3 me=ENTITY::GET_ENTITY_COORDS(player,FALSE);
        if(!returned()) return;
        const Vector3 at=ENTITY::GET_ENTITY_COORDS(l.car,FALSE);
        if(!returned()) return;
        const float h=ENTITY::GET_ENTITY_HEADING(l.car);
        if(!returned()) return;
        const float d=std::hypot(at.x-me.x,at.y-me.y,at.z-me.z);
        // Live test 15:35:
        // the game's own enter on the same F press can win over SixM's passenger task and go for the
        // driver's door. Once, 150-1000 ms after the press: if the game says jacking, or the seat it is trying is the
        // driver's, SixM's passenger task is given again before the pull-out plays.
        if(!startReasserted && !aboard && now-startAt>=150 && now-startAt<1000) {
            const bool jacking=(uint32_t(vh::invoke<BOOL>(kJacking,player))&0xFF) && returned();
            int trySeat=-2;
            if(gettingIn) { trySeat=vh::invoke<int>(kTrySeat,player); if(!returned()) trySeat=-2; }
            if(jacking || trySeat==-1) {
                startReasserted=true;
                const BOOL freeNow=VEHICLE::IS_VEHICLE_SEAT_FREE(l.car,startSeat);
                if(!returned() || !(uint32_t(freeNow)&0xFF)) { startCar={}; return; }
                if(guardNatives) vh::invoke<void>(kClearTasks,player,FALSE,FALSE);
                enterSeat(player,l,startSeat,now);
                char why[96];
                std::snprintf(why,sizeof why,"seat=%d jacking=%d try_seat=%d after_ms=%llu",startSeat,int(jacking),trySeat,(unsigned long long)(now-startAt));
                event("entry_reasserted",l,why);
                return;
            }
        }
        auto step=sixm::larp::entryStep(now-startAt,aboard || gettingIn,startRetries,d);
        if(step==sixm::larp::EntryStep::wait) return;
        if(step==sixm::larp::EntryStep::done || step==sixm::larp::EntryStep::cancel) { startCar={}; return; }
        const BOOL dead=ENTITY::IS_ENTITY_DEAD(player);
        if(!returned() || (uint32_t(dead)&0xFF)) { startCar={}; return; }
        const bool right=onRightSide(me.x,me.y,at.x,at.y,h);
        char facts[96];
        if(step==sixm::larp::EntryStep::otherSeat) {
            const int seat=pickSeat(l,*want,false,!right);
            ++startRetries;
            if(seat>=0 && seat!=startSeat) {
                if(guardNatives) vh::invoke<void>(kClearTasks,player,FALSE,FALSE);
                enterSeat(player,l,seat,now);
                std::snprintf(facts,sizeof facts,"from=%d seat=%d after_ms=%llu",startSeat,seat,(unsigned long long)(now-startAt));
                event("entry_other_side",l,facts);
                startSeat=seat;
                startAt=now;
                return;
            }
        }
        // Still not started (or no other seat): put the player in a free passenger seat, as the game does for a blocked door.
        const int seat=pickSeat(l,*want,false,right);
        if(seat>=0 && guardNatives) {
            vh::invoke<void>(kClearTasks,player,FALSE,FALSE);
            vh::invoke<void>(kIntoVehicle,player,l.car,seat);
            std::snprintf(facts,sizeof facts,"seat=%d after_ms=%llu distance=%.1f",seat,(unsigned long long)(now-startAt),d);
            event("entry_seated_directly",l,facts);
        } else {
            std::snprintf(facts,sizeof facts,"seat=%d natives=%d",seat,int(guardNatives));
            event("entry_not_started",l,facts);
        }
        startCar={};
    }
public:
    // One-shot visual only. Never create fire, an explosion or a persistent
    // effect handle. Use the same core particle API as the robbery visuals.
    void exhaust(Lease &l, const Vector3 &at, const Vector3 &nose, bool boost, uint64_t now) {
        if (!std::isfinite(at.x + at.y + at.z) || !std::isfinite(nose.x + nose.y + nose.z) ||
            std::abs(std::hypot(nose.x,nose.y,nose.z) - 1.f) > .1f) return;
        const Vector3 jet{at.x - nose.x * 1.14f, at.y - nose.y * 1.14f, at.z - nose.z * 1.14f + .12f};
        static const bool light = nativeExists(0xF206D80B2D261FB3ull) != FALSE;
        if (light) GRAPHICS::DRAW_LIGHT_WITH_RANGE(jet, 255, boost ? 119 : 78, 24, boost ? 3.f : .95f, boost ? 4.f : .7f);
        if (now < l.plumeAt) return;
        l.plumeAt = now + (boost ? 48 : 110);
        constexpr uint64_t loaded = 0x6EC70A299A448D0Dull, request = 0x43F2B1700D4DCAC4ull,
                           use = 0x3DCB22ED5EF24F80ull, once = 0xAEF262DAD70A4BA1ull;
        static const bool fx = nativeExists(loaded) && nativeExists(request) && nativeExists(use) && nativeExists(once);
        if (!fx) return;
        const auto ready = vh::invoke<BOOL>(loaded, Hash(ChargeFx::asset));
        if (!returned()) return;
        if (!(ready & 0xff)) {
            vh::invoke<void>(request, Hash(ChargeFx::asset));
            l.plumeAt = now + 500;
            return;
        }
        vh::invoke<void>(use, Hash(ChargeFx::asset));
        if (!returned()) return;
        constexpr float deg = 180.f / std::numbers::pi_v<float>;
        Vector3 rotation{-std::asin(std::clamp(nose.z,-1.f,1.f))*deg, 0.f, std::atan2(nose.x,-nose.y)*deg};
        (void)vh::invoke<int>(once, int(rworld::joaat("veh_exhaust_flame")), jet, rotation,
                              boost ? 1.7f : .48f, FALSE, FALSE, FALSE, FALSE, 0);
    }
    HoverHost hover;
    double hoverTime{}, hoverSceneTime{};  ///< frameClock.time() of the last frame flown, and of the last one drawn
    /// One frame of a Skyhook, instead of the simple flight below: the server's grant is in `want`, the caller checked the
    /// handle, the driver and that both are alive.
    void hoverRide(Lease &l, const DesiredCar &want, Ped player, const Vector3 &at, const Vector3 &nose, float speed, float height, unsigned top,
                   bool blocked, uint64_t now) {
        const auto h = ENTITY::GET_ENTITY_HEADING(l.car);
        if (!returned() || !std::isfinite(h)) return hoverThaw();
        if (hoverFrozen.valid() && !(hoverFrozen == l.car)) hoverThaw();
        const auto turned = ENTITY::GET_ENTITY_ROTATION(l.car, 2);
        const bool turnedRead = returned() && std::isfinite(turned.x + turned.y + turned.z);
        if (!rotationUnits.scale && turnedRead) rotationUnits.observe({turned.x, turned.y, turned.z}, h);
        std::optional<std::pair<double, double>> attitude;
        if (const auto scale = rotationUnits.scale; scale && turnedRead) attitude.emplace(turned.x / scale, turned.y / scale);
        hover.attitude(attitude);
        // By the frames' own steps, never the time between two script calls (frame_clock.hpp).
        const double dt = l.pilotUs ? frameClock.time() - hoverTime : .016;
        if (!(dt > 0)) return hover.still();
        l.pilotUs = presentationMicros(), hoverTime = frameClock.time();
        HoverHost::Car car{l.key.entity, l.key.spawn, l.car, {at.x, at.y, at.z}, {}, &want};
        const auto ride = hover.ride(car, player, nose, h, speed, height, top, uint8_t((want.flags & carHoverGrant) >> carHoverGrantShift), blocked, dt, now);
        auto m = ride.move;
        if (ride.back) {
            hoverThawAt = {};
            hoverThaw();
            vh::invoke<void>(0x53E25C7ADC65CCAEull, l.car, Vector3{float(ride.back->x), float(ride.back->y), float(ride.back->z)}, FALSE, FALSE, FALSE, -1.f);  // SET_ENTITY_COORDS_NO_OFFSET
            ENTITY::SET_ENTITY_VELOCITY(l.car, Vector3{});
            (void)returned();
            return;
        }
        if (m.active && hover.way() == HoverHost::Way::placed && !hoverFrozen.valid()) {
            ENTITY::FREEZE_ENTITY_POSITION(l.car, TRUE);
            if (returned()) hoverFrozen = l.car;
            else hover.cannotPlace("FREEZE_ENTITY_POSITION failed");
        }
        const bool placed = hoverFrozen.valid();
        if (!m.active || hover.way() == HoverHost::Way::off) hoverThaw(), hover.follow({at.x, at.y, at.z}, {}, dt, blocked, hoverScreen, player, l.car, now);
        else {
            hoverThawAt = Vector3{m.vx, m.vy, m.vz};
            // The rotation first: setting it stops the bike on some builds, and the velocity then starts it again.
            if (const auto scale = rotationUnits.scale)
                ENTITY::SET_ENTITY_ROTATION(l.car, Vector3{m.pitch * scale, m.bank * scale, m.yaw * scale}, 2, TRUE);
            else ENTITY::SET_ENTITY_HEADING(l.car, m.yaw);
            HoverHost::Pt to{at.x, at.y, at.z};
            if (placed) {
                to = hover.place(to, m, l.car, player, now);
                hoverThawAt = Vector3{m.vx, m.vy, m.vz};
                vh::invoke<void>(0x53E25C7ADC65CCAEull, l.car, Vector3{float(to.x), float(to.y), float(to.z)}, FALSE, FALSE, FALSE, -1.f);  // SET_ENTITY_COORDS_NO_OFFSET
            } else ENTITY::SET_ENTITY_VELOCITY(l.car, Vector3{m.vx, m.vy, m.vz});
            const bool set = returned();
            if (set) hover.wrote(to, m, placed);
            const HoverHost::Pt shown = placed ? to : to + HoverHost::Pt{m.vx, m.vy, m.vz} * std::clamp(dt, 0., .1);  // where it stands when this frame is drawn
            if (set) {
                hover.follow(shown, m, dt, blocked, hoverScreen, player, l.car, now);
                hover.even(shown, now);
            }
            if (!set && placed) hoverThaw(), hover.cannotPlace("SET_ENTITY_COORDS_NO_OFFSET failed");
            else if (!set) hover.stop();
            else if (!hover.skinned() && (m.throttle > .01f || m.boosting))
                exhaust(l, Vector3{float(shown.x), float(shown.y), float(shown.z)}, nose, m.boosting, now);
        }
        // What the simple flight reports, so the samples, the sound and older viewers need nothing new.
        l.pilot.flying = m.active;
        l.pilot.thrust = m.boosting ? 1.f : 0.f;
        l.pilot.throttle = std::abs(m.throttle);
        l.hoverBits = hover.attitudeBits();
    }
    /// The bike frozen while it is placed (hover_hold.hpp): let go as soon as a frame does not fly it, with the
    /// speed it had. The handle is kept apart from the lease, which may be gone by then.
    Vehicle hoverFrozen{};
    Vector3 hoverThawAt{};
    void hoverThaw() {
        if (!hoverFrozen.valid()) return;
        const Vehicle bike = std::exchange(hoverFrozen, Vehicle{});
        const auto there = ENTITY::DOES_ENTITY_EXIST(bike);
        if (!returned() || !there) return;
        ENTITY::FREEZE_ENTITY_POSITION(bike, FALSE);
        if (!returned()) logLine("SixM Skyhook: the bike could not be let go again");
        ENTITY::SET_ENTITY_VELOCITY(bike, hoverThawAt);
        (void)returned();
    }
    /// Skyhook, every frame after flightFrame: the server's word on rockets, and everything of them and the bikes to be seen.
    /// `street`: the server's traffic (TrafficHost): its cars can be locked, and a blast is shown on them.
    template <class Street> bool hoverScene(bool hidden, const Street &street) {
        const double dt = std::clamp(frameClock.time() - hoverSceneTime, 0., .25);
        hoverSceneTime = frameClock.time();
        const auto now = GetTickCount64();
        const bool fresh = intents.self && intents.validFor(epoch, interval, now) && permittedNow();
        const bool some = fresh && std::any_of(intents.cars.begin(), intents.cars.begin() + intents.count,
                                               [](const DesiredCar &c) { return (c.flags & (carHover | carHoverGrant)) != 0; });
        const bool falls = std::any_of(leases.begin(), leases.end(), [](const Lease &l) { return l.aloft != 0; });
        if (!some && !falls && hover.idle() && !hover.riding() && now < hoverQuietUntil) return false;
        hoverQuietUntil = now + 250;  // nothing of it near: the mailbox is looked at four times a second
        std::vector<HoverHost::Car> cars;
        Id mine = 0;
        if (fresh)
            for (auto &l : leases) {
                const DesiredCar *want = l.key.entity && l.car.valid() ? intentOf(l) : nullptr;
                if (!want) continue;
                const Vector3 at = ENTITY::GET_ENTITY_COORDS(l.car, FALSE);
                if (!returned() || !std::isfinite(at.x + at.y + at.z)) continue;
                if (l.driving) mine = l.key.entity;
                if (l.model == flight::donor) hoverFall(l, *want, at, now);
                cars.push_back({l.key.entity, l.key.spawn, l.car, {at.x, at.y, at.z}, {want->vx, want->vy, want->vz}, want});
            }
        if (fresh)
            street.forEachShown([&](Id entity, const Vehicle &car, const Vec3f &going) {
                const Vector3 at = ENTITY::GET_ENTITY_COORDS(car, FALSE);
                if (returned() && std::isfinite(at.x + at.y + at.z)) cars.push_back({entity, 0, car, {at.x, at.y, at.z}, {going.x, going.y, going.z}, nullptr});
            });
        hover.begin(fresh ? epoch : 0, std::move(cars), mine, now);
        const auto player = PLAYER::PLAYER_PED_ID();
        if (!returned() || !player.valid()) return false;
        const auto me = ENTITY::GET_ENTITY_COORDS(player, FALSE);
        if (!returned()) return false;
        hover.show(me, !hidden, dt, now);
        return some || !hover.idle();
    }
    uint64_t hoverQuietUntil{};
    void hoverFall(Lease &l, const DesiredCar &want, const Vector3 &at, uint64_t now) {
        if ((l.driving && hover.riding() == l.key.entity && hover.engaged()) || (want.flags & carHover)) {
            l.aloft = l.driving ? 1 : 2;
            l.aloftAt = now;
            l.fallAt = l.restAt = 0;
            return;
        }
        if (!l.aloft) return;
        if (want.riders[0] || l.driving) {  // on its wheels under its rider, or the seat list is a moment late
            if (l.fallAt || now - l.aloftAt > 1500) l.aloft = 0, l.fallAt = 0;
            return;
        }
        if (!l.fallAt) l.fallAt = now, l.fellFrom = want.pose, l.restAt = 0;
        const auto &p = want.pose;
        if (now - l.fallAt < 700) l.fellFrom = p;  // the last samples of the ride still arrive
        else if (std::hypot(p.x - l.fellFrom.x, p.y - l.fellFrom.y, p.z - l.fellFrom.z) > .3f) {  // the server knows where it lies
            l.aloft = 0, l.fallAt = 0;
            return;
        }
        if (l.aloft != 1) return;
        const float speed = ENTITY::GET_ENTITY_SPEED(l.car);
        if (!returned()) return;
        if (!(speed < .4f)) l.restAt = 0;
        else if (!l.restAt) l.restAt = now;
        if (now - l.fallAt < 1000 || !((l.restAt && now - l.restAt > 500) || now - l.fallAt > 9000)) return;
        const float heading = ENTITY::GET_ENTITY_HEADING(l.car);
        if (returned() && std::isfinite(heading)) hover.landed(l.key.entity, at, heading);
        l.aloft = 2;  // said once
    }
    HoverHost::Screen hoverScreen{};
    bool flightFrame(bool blocked, HoverHost::Screen screen = {}) {
        hoverScreen = screen;
        const bool flew = flightStep(blocked);
        if (!hoverRode) {
            hoverThaw();
            hover.stop();
            for (auto &l : leases) l.hoverBits = 0;
        }
        smoothRide = hoverRode && hover.engaged();
        hoverRode = false;
        return hover.cameraRest(screen, GetTickCount64()) || flew;
    }
    bool hoverRode{};
    bool flightStep(bool blocked) {
        const auto now = GetTickCount64();
        if (streamGrace.holding || !intents.self || !intents.stamp || intents.stamp > now || now - intents.stamp > 400 ||
            intents.epoch != epoch || intents.interval != interval) return false;
        for (auto &l : leases) {
            if (!l.driving || l.model != flight::donor || !l.ticket || !l.car.valid()) continue;
            const auto *want = intentOf(l);
            const unsigned cap = want ? flight::limit(*want, intents.self) : 0;
            if (!cap || !permittedNow()) { l.pilot = {}; l.pilotUs = 0; continue; }
            const auto player = PLAYER::PLAYER_PED_ID();
            if (!returned() || !player.valid()) continue;
            const auto rider = VEHICLE::GET_PED_IN_VEHICLE_SEAT(l.car, -1);
            if (!returned() || rider != player) continue;
            // The handle can be recycled between samples. Check the owning
            // ticket, driver, full model key and current script before a write.
            VhVehicleView verified{};
            if (!remoteVehicleReadFn || !remoteVehicleReadFn(l.ticket, &verified) ||
                verified.localSeat != -1 || verified.model != flight::donor || !isCar(l, l.car, verified)) continue;
            const auto destroyed = ENTITY::IS_ENTITY_DEAD(l.car);
            if (!returned() || destroyed) continue;
            const auto alive = !ENTITY::IS_ENTITY_DEAD(player);
            if (!returned() || !alive) continue;
            const auto at = ENTITY::GET_ENTITY_COORDS(l.car, FALSE);
            if (!returned()) continue;
            const auto height = ENTITY::GET_ENTITY_HEIGHT_ABOVE_GROUND(l.car, TRUE);
            if (!returned()) continue;
            const auto nose = ENTITY::GET_ENTITY_FORWARD_VECTOR(l.car);
            if (!returned()) continue;
            const auto speed = ENTITY::GET_ENTITY_SPEED(l.car);
            if (!returned() || !std::isfinite(speed) || speed < 0 || speed >= 130) continue;
            if (want->flags & (uint32_t(sixm::hover::Grant::hover) << carHoverGrantShift)) {
                DWORD front{};
                GetWindowThreadProcessId(GetForegroundWindow(), &front);
                hoverRide(l, *want, player, at, nose, speed, height, cap, blocked || front != GetCurrentProcessId(), now);
                return hoverRode = true;
            }
            if (!l.flightLogged) {
                logLine("SixM flight: using the stock Pulsebike fallback, no custom shell installed");
                l.flightLogged = true;
            }
            DWORD foreground{};
            GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
            flight::Controls controls;
            if (!blocked && foreground == GetCurrentProcessId()) {
                auto key = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
                controls = {key('W') ? 1.f : 0.f, float(key('A')) - float(key('D')),
                            key(VK_CONTROL), key(VK_SHIFT), key('S') || key(VK_SPACE), key('Q')};
                using Pad = DWORD(WINAPI *)(DWORD, void *);
                static const auto padRead = []() -> Pad {
                    const auto mod = LoadLibraryExW(L"xinput1_4.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
                    return mod ? reinterpret_cast<Pad>(GetProcAddress(mod, "XInputGetState")) : nullptr;
                }();
                struct { DWORD packet; WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; } pad{};
                if (padRead && padRead(0, &pad) == ERROR_SUCCESS) {
                    if (pad.rt > 30) controls.throttle = std::max(controls.throttle, float(pad.rt) / 255.f);
                    auto stick = [](int axis) {
                        return -std::copysign(std::max(0.f, (std::abs(axis) - 9000.f) / 23768.f), float(axis));
                    };
                    if (!controls.turn) controls.turn = stick(pad.lx);
                    controls.stickPitch = stick(pad.ly);
                    controls.up |= (pad.buttons & 0x1000) != 0;
                    controls.down |= (pad.buttons & 0x2000) != 0;
                    controls.brake |= pad.lt > 30;
                    controls.boost |= (pad.buttons & (0x0100 | 0x0040)) != 0;
                }
            }
            const auto us = presentationMicros();
            const float dt = l.pilotUs ? float(us - l.pilotUs) * 1e-6f : .016f;
            l.pilotUs = us;
            const auto move = l.pilot.step(dt, at.z, height, nose.x, nose.y, speed, cap, controls);
            if (move.active) {
                const auto h = ENTITY::GET_ENTITY_HEADING(l.car);
                if (returned() && std::isfinite(h)) {
                    if (!rotationUnits.scale) {
                        const auto r = ENTITY::GET_ENTITY_ROTATION(l.car, 2);
                        if (returned()) rotationUnits.observe({r.x,r.y,r.z}, h);
                    }
                    const auto scale = rotationUnits.scale;
                    if (scale) ENTITY::SET_ENTITY_ROTATION(l.car, Vector3{move.pitch * scale, move.roll * scale,
                        wrapRadians(h + move.yaw) * scale}, 2, TRUE);
                    else if (std::abs(move.yaw) > .0001f) ENTITY::SET_ENTITY_HEADING(l.car, h + move.yaw);
                }
                ENTITY::SET_ENTITY_VELOCITY(l.car, Vector3{move.x, move.y, move.z});
                if (!returned()) l.pilot.flying = false;
                else if (l.pilot.throttle > .01f || l.pilot.thrust > 0) exhaust(l, at, nose, l.pilot.thrust > 0, now);
            }
            if (!blocked) {
                char label[96];
                std::snprintf(label, sizeof label, "%s   %d km/h    BOOST %d%%",
                    l.pilot.flying ? (l.pilot.speed < 1.f ? "HOVER" : "FLIGHT") : "LIFT  Ctrl / A",
                    int(speed * 3.6f), int(l.pilot.charge * 100.f));
                boxes::pilot(label, l.pilot.charge, l.pilot.speed < 2.f ? "Ctrl up   Shift down   Space brake   Q boost" : nullptr);
            }
            return true;
        }
        return false;
    }

    /// Every frame: the entry guard (above), then F or G within entryRangeM of another player's car the local player may
    /// enter, on foot: a TASK_ENTER_VEHICLE for the seat entrySeat picks (F: the driver's seat when free, else a passenger
    /// seat; G: a passenger seat). The game's own F went for the locked driver's door of a copy another player drives (the
    /// head shake, then the shuffle jack: EntryGuard). The client then asks the server for that seat (occupancy: "getin");
    /// a refusal takes the player out again (seatRefused, StrayWatch). F or G while an entry hangs (getting in, not seated, for
    /// entryRetryMs) starts it again. `blocked`: the chat box or a page has the keys. IN-GAME CHECK: TASK_ENTER_VEHICLE(ped,
    /// vehicle, timeout, seat, speed, flags 1) on a ViceHook copy; IS_VEHICLE_SEAT_FREE; F / G as this build's enter keys;
    /// config flag 51 stops the shuffle across; CLEAR_PED_TASKS keeps a seated passenger in the car.
    /// `streetCars` (TrafficHost): a street car nearer than the player's cars is the one meant, and the game's own key does it.
    template<class Street> void entryFrame(bool blocked,Vehicle passengerCar,const Street &streetCars) {
        DWORD pid{};
        GetWindowThreadProcessId(GetForegroundWindow(),&pid);
        const bool front=pid==GetCurrentProcessId() && !blocked;
        const bool f=keyF.pressed(front && (GetAsyncKeyState('F')&0x8000)!=0);  // read every frame: a held key is no press
        const bool g=keyG.pressed(front && (GetAsyncKeyState('G')&0x8000)!=0);
        checkEntryNatives();
        if(!entryNatives || !permittedNow()) return;
        const auto now=GetTickCount64();
        const auto player=PLAYER::PLAYER_PED_ID();
        if(!returned() || !player.valid()) return;
        guardEntry(player,now,passengerCar);
        // A grace period retains vehicle handles, never permission to retry an old entry.
        if(!intents.validFor(epoch,interval,now)) { startCar={}; return; }
        if(startCar.valid()) startWatch(player,now);
        if(!f && !g) return;
        const bool aboard=PED::IS_PED_IN_ANY_VEHICLE(player,FALSE,FALSE,FALSE) && returned();
        const bool gettingIn=PED::IS_PED_GETTING_INTO_A_VEHICLE(player) && returned();
        if(aboard) return;
        if(gettingIn) {
            // An entry that hangs: F or G again clears it and starts a new one below (never one younger than entryRetryMs).
            if(!guardNatives || !guard.since || now-guard.since<entryRetryMs) return;
            vh::invoke<void>(kClearTasks,player,FALSE,FALSE);
            guard={};
        }
        // Review fix 16: only a player who could walk to a door now: alive, not ragdolled, the phone away (F and G also
        // fire on the game's own keys; the chat box and SixM's pages already block them: `blocked`).
        const BOOL dead=ENTITY::IS_ENTITY_DEAD(player);
        if(!returned() || (uint32_t(dead)&0xFF)) return;
        const BOOL ragdoll=PED::IS_PED_RAGDOLL(player);
        if(!returned() || (uint32_t(ragdoll)&0xFF)) return;
        if(playerUsingPhone(player)) return;
        const Vector3 me=ENTITY::GET_ENTITY_COORDS(player,FALSE);
        if(!returned()) return;
        Lease *best=nullptr;
        const DesiredCar *bestCar=nullptr;
        float bestD=streetCars.nearestCarM(me,entryRangeM);
        Vector3 bestAt{};
        float bestHeading=0;
        for(auto &l:leases) {
            if(!l.key.entity || !l.car.valid() || l.driving) continue;
            const DesiredCar *want=intentOf(l);
            if(!want || seatedBy(*want,intents.self)) continue;
            const Vector3 at=ENTITY::GET_ENTITY_COORDS(l.car,FALSE);
            if(!returned()) continue;
            const float d=std::hypot(at.x-me.x,at.y-me.y,at.z-me.z);
            if(d>=bestD) continue;
            const float h=ENTITY::GET_ENTITY_HEADING(l.car);
            if(!returned()) continue;
            best=&l; bestCar=want; bestD=d; bestAt=at; bestHeading=h;
        }
        if(!best) return;
        auto &l=*best;
        char facts[96];
        if(bestCar->flags&carLocked) {  // the server's lock: the game refuses (doors locked), as the server would
            std::snprintf(facts,sizeof facts,"key=%c locked=1",f ? 'F' : 'G');
            event("entry_refused",l,facts);
            return;
        }
        const bool right=onRightSide(me.x,me.y,bestAt.x,bestAt.y,bestHeading);
        const int seat=pickSeat(l,*bestCar,f,right);
        if(seat==-2) {
            std::snprintf(facts,sizeof facts,"key=%c full=1",f ? 'F' : 'G');
            event("entry_refused",l,facts);
            return;
        }
        enterSeat(player,l,seat,now);
        std::snprintf(facts,sizeof facts,"key=%c seat=%d side=%s distance=%.1f task=%d",f ? 'F' : 'G',seat,right ? "right" : "left",bestD,
                      int(returned()));
        event("entry_assist",l,facts);
        guard={};  // a new entry: its own redirects and age (the guard dates it from the first frame it sees it)
        guardCar=l.car;
        if(seat>=0) { startCar=l.car; startKey=l.key; startTicket=l.ticket; startSeat=seat; startAt=now; startRetries=0; startReasserted=false; }
        else startCar={};
    }
    /// 0.2.43 shared traffic (traffic_host.inl): a player car's proven handle by its wire entity, and back.
    Vehicle carOf(uint64_t entity) const {
        for (const auto &l : leases) if (l.key.entity == entity && l.car.valid()) return l.car;
        return {};
    }
    uint64_t entityOf(Vehicle v) const {
        if (!v.valid()) return 0;
        for (const auto &l : leases) if (l.key.entity && l.car == v) return l.key.entity;
        return 0;
    }
    // ---- super strength (power_moves_host.inl): the players' cars nobody sits in ----
    /// This game runs it: the server lent it to this player.
    bool ownedCar(uint64_t entity,Vehicle &car) {
        for(auto &l:leases) if(entity && l.key.entity==entity && l.lent && l.car.valid()) { car=l.car; return true; }
        return false;
    }
    bool shownCar(uint64_t entity,Vehicle &car) {
        for(auto &l:leases) if(entity && l.key.entity==entity && l.car.valid()) { car=l.car; return true; }
        return false;
    }
    /// Every car this game holds a handle of (car_parts_host.inl).
    template<class F> void forEachCar(F &&f) const { for(const auto &l:leases) if(l.car.valid()) f(l.car); }
    void carried(uint64_t entity,uint64_t until) { for(auto &l:leases) if(entity && l.key.entity==entity) l.carriedUntil=until; }
    /// f(entity, handle, model, why): why not, "" for one that can be taken.
    template<class F> void forEachStanding(F &&f) const {
        for(const auto &l:leases) {
            if(!l.key.entity || !l.firstRead) continue;
            const DesiredCar *want=intentOf(l);
            const char *why=!l.car.valid() ? "its handle is not known yet" : !want ? "it is going" : l.driving || l.passenger ||
                std::any_of(want->riders.begin(),want->riders.end(),[](Id r){return r!=0;}) ? "somebody sits in it" : "";
            f(uint64_t(l.key.entity),l.car,uint64_t(l.model),why);
        }
    }
    /// Every game frame (0.2.41.1): moves the cars of other players toward where the client has them now. True while
    /// there is one to move (the loop then runs every frame).
    bool frame() {
        if (!anyFramed || streamGrace.holding) return false;
        const auto pid = GetCurrentProcessId();
        input.read(pid, latest);  // on contention the previous one serves
        const auto now = GetTickCount64();
        if (!latest.validFor(epoch, interval, now)) return true;
        const auto wallUs = presentationMicros();
        if (!steerChecked) {
            steerChecked = true;
            steerAvailable = nativeExists(kSteerBias) != FALSE;
            logLine(steerAvailable ? "SixM vehicle frame presentation: velocity, heading and steering"
                                   : "SixM vehicle frame presentation: velocity and heading (no steering native)");
        }
        for (auto &l : leases) {
            if (!l.framed || !l.ticket || l.carriedUntil > now) continue;  // over a player's head: power_moves_host.inl places it
            const DesiredCar *car = nullptr;
            for (unsigned i = 0; i < latest.count && !car; ++i) if (latest.cars[i].key == l.key) car = &latest.cars[i];
            if (!car || car->controlling || l.driving || !car->poseUs || l.fallAt) { l.cabin = {}; continue; }
            // Another player's Skyhook at 40 m/s shows every millisecond of the script's jitter: led to the frame's own time.
            const auto nowUs = flight::observerFlying(*car, l.model) && frameClock.us() ? frameClock.us() : wallUs;
            const auto lead = trafficLead(car->poseUs, nowUs);
            const Vec3f raw{car->vx, car->vy, car->vz};
            const Vec3f velocity = lead.motion(raw);
            const NativePose led = leadPose(car->pose, raw, car->yawRate, car->poseUs, nowUs, lead.elapsedUs);
            if (!led.valid()) continue;
            // 0.2.43 smooth replicas (the ride stuttered for a passenger): the client's presented pose changes in steps
            // (its render clock catching up at 0.85-1.15x, a late sample's prediction corrected, a write the game reads a
            // frame late); every step was a surge of the car's velocity, which the passenger's camera rides with.
            const float yawRate = car->yawRate * lead.weight;
            const NativePose target = l.smooth.step(led, velocity, yawRate, nowUs);
            if (!target.valid()) continue;
            const Vector3 goal{target.x, target.y, target.z};
            if (l.car.valid()) {
                const Vector3 at = ENTITY::GET_ENTITY_COORDS(l.car, FALSE);
                if (!returned()) continue;
                const float heading = ENTITY::GET_ENTITY_HEADING(l.car);
                if (!returned()) continue;
                const Vector3 rotation = ENTITY::GET_ENTITY_ROTATION(l.car, 2);
                const bool rotated = returned();
                if (rotated) rotationUnits.observe({rotation.x, rotation.y, rotation.z}, heading);
                // Smooth sync C: a client that sends the attitude (carAttitude) gets aircraft mode while the car is in the
                // air or tilted (vehicle_follow.hpp). IN-GAME CHECK: IS_ENTITY_IN_AIR on a replica plane and helicopter.
                FollowAttitude attitude{};
                const bool hasAttitude = (car->flags & carAttitude) != 0;
                if (hasAttitude) attitude = {car->pitch * std::numbers::pi_v<float> / 180.f, car->roll * std::numbers::pi_v<float> / 180.f};
                const bool flies = flight::observerFlying(*car, l.model);
                if (flies && !hover.skinned() && ((car->flags & carBoosting) || std::hypot(velocity.x, velocity.y, velocity.z) > 2.f)) {
                    const auto nose = ENTITY::GET_ENTITY_FORWARD_VECTOR(l.car);
                    if (returned()) exhaust(l, at, nose, (car->flags & carBoosting) != 0, now);
                }
                const bool inAir = flies || (hasAttitude && ENTITY::IS_ENTITY_IN_AIR(l.car) && returned());
                const NativePose actual{at.x, at.y, at.z, wrapRadians(heading)};
                if (!actual.valid()) continue;
                const auto step = l.follow.step(actual, target, velocity, yawRate, nowUs,
                                                hasAttitude || flies ? &attitude : nullptr, inAir);
                if (step.rest || step.air || step.snap || !l.passenger) l.cabin = {};
                if (step.rest) continue;  // parked where it should be: the game's physics keeps it on its wheels (0.2.43 fix)
                if (l.passenger) {
                    ++cabinFrames;
                    cabinSnaps += step.snap;
                    if (now >= cabinReportAt) {
                        char facts[160];
                        std::snprintf(facts,sizeof facts,"frames=%u assisted=%u snaps=%u rejected=%u",cabinFrames,cabinMoves,cabinSnaps,cabinRejected);
                        event("passenger_motion",l,facts);
                        cabinReportAt = now + 5000;
                        cabinFrames = cabinMoves = cabinSnaps = cabinRejected = 0;
                    }
                }
                // The whole rotation (order 2: yaw, then pitch, then roll, as shared/vehicle.hpp orientation()), in the
                // units RotationUnits learned. IN-GAME CHECK: SET_ENTITY_ROTATION pitch/roll on an airborne replica,
                // and the roll's sign (right side down positive in the server frame).
                const auto airRotation = [&] {
                    return Vector3{step.pitch * rotationUnits.scale, step.roll * rotationUnits.scale, step.heading * rotationUnits.scale};
                };
                if (step.snap) {
                    if (remoteVehiclePresentFn(l.ticket, goal, target.radians) != FALSE) {
                        ENTITY::SET_ENTITY_VELOCITY(l.car, Vector3{velocity.x, velocity.y, velocity.z});
                        if (step.air && rotationUnits.scale) ENTITY::SET_ENTITY_ROTATION(l.car, airRotation(), 2, TRUE);
                    }
                } else if (step.air) {
                    ENTITY::SET_ENTITY_VELOCITY(l.car, Vector3{step.velocity.x, step.velocity.y, step.velocity.z});
                    if (rotationUnits.scale) ENTITY::SET_ENTITY_ROTATION(l.car, airRotation(), 2, TRUE);
                    else if (std::abs(wrapRadians(step.heading - heading)) > .01f) ENTITY::SET_ENTITY_HEADING(l.car, step.heading);
                } else {
                    NativePose next{};
                    if (l.follow.travel.advance(actual, target, velocity, nowUs, next)) {
                        if (remoteVehiclePresentFn(l.ticket, {next.x,next.y,next.z}, next.radians)) {
                            l.follow.travel.base = next;
                            cabinMoves += l.passenger;
                        } else cabinRejected += l.passenger;
                    }
                    const auto move = l.passenger ? l.cabin.sample(step.velocity, nowUs) : step.velocity;
                    ENTITY::SET_ENTITY_VELOCITY(l.car, Vector3{move.x, move.y, move.z});
                    if (rotated && rotationUnits.scale) {
                        const auto r = rotationUnits.withHeading({rotation.x, rotation.y, rotation.z}, heading, step.heading);
                        ENTITY::SET_ENTITY_ROTATION(l.car, Vector3{r.x, r.y, r.z}, 2, TRUE);
                    } else if (std::abs(wrapRadians(step.heading - heading)) > .01f) {
                        ENTITY::SET_ENTITY_HEADING(l.car, step.heading);
                    }
                }
                if (steerAvailable) VEHICLE::SET_VEHICLE_STEER_BIAS(l.car, step.steer);
            } else {
                remoteVehiclePresentFn(l.ticket, goal, target.radians);  // no handle: a teleport, but every frame
            }
        }
        return true;
    }
    void update(const CharacterCapture &capture,RemoteReservations &peds) {
        const auto pid=GetCurrentProcessId();
        const bool attached=input.available(pid);
        if(attached) input.read(pid,intents);
        else intents={};
        const auto now=GetTickCount64();  // read after the publisher's stamp
        // A frame with no publisher is common during ordinary offline play.
        peds.seatedVehicles.clear();
        if(requestedModels.empty() && !attached && std::none_of(leases.begin(),leases.end(),[](const Lease &l){return l.key.entity!=0;})) return;
        const bool authorized=attached && capture.pairWasEnabled && permittedNow() && ready();
        const bool available=authorized && capture.available;
        const bool fresh=available && intents.validFor(capture.record.epoch,capture.interval,now);
        const auto end=intents.cars.begin()+(fresh ? intents.count : 0);
        const bool reset=capture.record.epoch!=epoch || capture.interval!=interval;
        const bool wasHolding=streamGrace.holding;
        if(streamGrace.wait(intents,capture.record.epoch,capture.interval,now,authorized,fresh,reset)) {
            if(!wasHolding) logLine("SixM vehicle: holding resident tickets across a publication gap");
            for(const auto &l:leases)
                if(l.ticket) for(const auto &seat:l.seated)
                    if(seat.rider && !seat.local && seat.ticket &&
                       peds.ticketFor(l.key.session,l.key.world,seat.rider)==seat.ticket)
                        peds.seatedVehicles.insert(seat.ticket);
            return;
        }
        if(wasHolding) logLine(fresh && !reset ? "SixM vehicle: publication resumed" : "SixM vehicle: hold expired or withdrawn");
        bool playerKnown=false;
        Vector3 playerAt{};
        if(available) {
            const auto player=PLAYER::PLAYER_PED_ID();
            if(returned()) { playerAt=ENTITY::GET_ENTITY_COORDS(player,FALSE); playerKnown=returned(); }
            const bool aboard=returned() && PED::IS_PED_IN_ANY_VEHICLE(player,FALSE,FALSE,FALSE) && returned();
            if(aboard) onFootSince=0;
            else if(inVehicle || !onFootSince) onFootSince=now;
            inVehicle=aboard;
            cameraSample(now);
        }
        epoch=capture.record.epoch; interval=capture.interval;
        lookBudget=lookBudgetPerTick;
        if(now>=nextLooksRead) {  // 0.2.43: the server's looks, five times a second (the client writes them on change)
            nextLooksRead=now+200;
            if(!lookInput.available(pid)) looks={};
            else lookInput.read(pid,looks);  // on contention the previous one serves
        }
        const bool looksValid=looks.epoch==epoch && looks.interval==interval && looks.count<=looks.cars.size();

        VehicleFeedback out{epoch,now,interval,0,available};
        for(auto &l:leases) {
            if(!l.key.entity) continue;
            if(reset || std::none_of(intents.cars.begin(),end,[&](const DesiredCar &c){return c.key==l.key;})) {
                // A current, authorised stream-out can release riders before retiring the car.
                // On world/permit loss the resident owns deferred cleanup without editing actors.
                // A lost vehicle has no seat to poll. Waiting for unseat on
                // an absent ticket would permanently consume a lease.
                if(fresh && !reset && l.ticket && remoteVehicleStateFn(l.ticket)==VhPedState::owned) {
                    bool waiting=false;
                    for(auto &s:l.seated) {
                        if(!s.rider) continue;
                        if(!s.local && peds.ticketFor(l.key.session,l.key.world,s.rider)!=s.ticket) {s={}; continue;}
                        if(now>=l.nextSeat && unseat(l.ticket,s.ticket)) {s={}; continue;}
                        if(now>=l.nextSeat && s.exit.stuck(now,s.local,false) &&
                           peds.retireStuckRider(l.key.session,l.key.world,s.rider,s.ticket)) {
                            event("remote_exit_recover",l,"stream_out"); s={}; continue;
                        }
                        waiting=true;
                        if(!s.local) peds.seatedVehicles.insert(s.ticket);
                    }
                    if(waiting) {
                        if(now>=l.nextSeat) l.nextSeat=now+250;
                        continue;
                    }
                }
                if(l.ticket) { cancelRemoteVehicleFn(l.ticket); event("retire_requested",l); }
                if(l.lastReadAt) lookReadsChanged=true;  // its read leaves VehicleLookReport1
                l={};
            }
        }
        for(auto it=intents.cars.begin();it!=end;++it) {
            const auto &car=*it;
            auto lease=std::find_if(leases.begin(),leases.end(),[&](const Lease &l){return l.key==car.key;});
            if(lease==leases.end()) {
                if(now-capture.readySince<1500 || std::any_of(leases.begin(),leases.end(),[&](const Lease &held){
                    return held.key.entity==car.key.entity && held.key.session==car.key.session && held.key.spawn==car.key.spawn;
                })) continue;
                lease=std::find_if(leases.begin(),leases.end(),[](const Lease &l){return !l.key.entity;});
                if(lease==leases.end()) continue;
                lease->key=car.key;
                lease->model=car.model;
                lease->leasedAt=now;
                char where[96];
                std::snprintf(where,sizeof(where),"at=%.1f,%.1f,%.1f",car.pose.x,car.pose.y,car.pose.z);
                event("leased",*lease,where);
            }
            auto &l=*lease;
            // 0.2.41: every remote rider's ped is held, before any read below can skip this car for a frame (the local
            // player's own entry animation fails remoteVehicleRead): a held ped is never walked to the pose the server
            // pins to the car, and a seated one is never pulled out by an on-foot move.
            // 0.2.41.1: only while this game has the car,
            // read within carGoneMs. A car not created yet, or one this game cannot read, held its riders hidden and
            // frozen where their replica was made for as long as it existed; they now follow the server on foot until
            // the car is there to seat them in. Riders already seated stay held (below).
            if(riderHoldable(l.readAt,now))
                holdRiders(car,intents.self,[&](Id rider){return peds.ticketFor(car.key.session,car.key.world,rider);},
                           [&](uint64_t ticket){peds.seatedVehicles.insert(ticket);});
            for(const auto &s:l.seated) if(s.rider && !s.local && s.ticket) peds.seatedVehicles.insert(s.ticket);
            // The local player is to drive it: a failure is reported to the F8 menu, which brings a car back.
            const bool self=car.riders[0] && car.riders[0]==intents.self;
            const uint64_t waited=now-l.leasedAt;
            auto note=[&](Note bit,const char *what,const char *detail=nullptr) {
                if(l.noted & bit) return;
                l.noted|=bit; event(what,l,detail);
            };
            if(!l.ticket) l.ticket=reserveRemoteVehicleFn({car.key.session,car.key.entity,car.key.world,car.key.spawn});
            if(!l.ticket) { if(waited>noteAfterMs) note(waitReserve,"waiting_reservation"); continue; }
            Vector3 pos{car.pose.x,car.pose.y,car.pose.z};
            if(!l.attempted && !l.failed) {
                if(now<l.nextStreaming) continue;
                l.nextStreaming=now+250;
                // Do not serialize two slow streaming operations. Request the model
                // even while a remote driver approaches unloaded terrain.
                const bool loadedModel=modelReady(car.model,now);
                const auto collision=collisionAt(pos);
                if(collision==Collision::unavailable) {
                    if(self || car.controlling) { l.attempted=true; fail(l,"collision_unavailable",self); }
                    else {
                        note(waitCollision,"collision_unavailable");
                        l.nextStreaming=now+2000;  // a failed probe must never permit an ungrounded spawn
                        l.leasedAt=now;
                    }
                    continue;
                }
                if(collision==Collision::waiting) {
                    if(waited>noteAfterMs) note(waitCollision,"waiting_collision");
                    // The player's own car stands a few metres away, where the world is loaded anyway: a collision
                    // query that never says so must not hold the car back for ever. 0.2.43: nor another player's car
                    // near the player (vehicle_look_apply.hpp createWithoutCollision).
                    const float distance=playerKnown ? std::hypot(pos.x-playerAt.x,pos.y-playerAt.y,pos.z-playerAt.z) : -1.f;
                    if(!createWithoutCollision(self,waited,distance)) continue;
                    char why[96];
                    std::snprintf(why,sizeof why,"creating without the collision check (%s, %.0f away)",self ? "own car" : "near the player",distance);
                    note(collisionSkipped,"collision_timeout",why);
                }
                if(!(l.noted & modelFacts)) {
                    char facts[96];
                    std::snprintf(facts,sizeof(facts),"in_cdimage=%d is_vehicle=%d loaded=%d",modelFact(0x8E930071290C4928ull,car.model),
                                  modelFact(0xD21824F5CAB09D98ull,car.model),int(modelLoaded(car.model)));
                    note(modelFacts,"model_requested",facts);
                }
                if(!loadedModel) {
                    if(waited>noteAfterMs) note(waitModel,"waiting_model");
                    const auto wait=modelWait(self,waited);
                    if(wait!=ModelWait::wait) {
                        char facts[96];
                        std::snprintf(facts,sizeof(facts),"model_not_loaded after_ms=%llu in_cdimage=%d",waited,modelFact(0x8E930071290C4928ull,car.model));
                        if(wait==ModelWait::fail) fail(l,"model_not_loaded",self,facts);
                        else {  // 0.2.43: another player's car is asked for again every modelRetryMs, never given up
                            note(modelRetrying,"model_retrying",facts);
                            l.nextStreaming=now+modelRetryMs;
                        }
                    }
                    continue;
                }
                l.attempted=true;
                l.submitted=remoteVehicleSubmitFn(l.ticket,car.model,pos,car.pose.radians)!=FALSE;
                l.submittedAt=now;
                char after[48];
                std::snprintf(after,sizeof(after),"after_ms=%llu",waited);
                if(l.submitted) event("submitted",l,after);
                else fail(l,"submission_refused",self,after);
            }
            if(!l.submitted && !l.submittedAt) continue;
            const auto phase=remoteVehicleStateFn(l.ticket);
            const bool absent=phase==VhPedState::absent;
            const bool refused=!l.submitted && l.failed && phase==VhPedState::reserved;
            if(phase!=VhPedState::owned) {
                // No writes through a handle from an old ticket. A failed
                // observation of an owned vehicle never authorizes a respawn.
                l.framed=false;
                l.car={};
                l.cabin={};
                if(absent || phase==VhPedState::retiring) {
                    l.seated={};
                    l.readAt=0;
                    l.driving=l.passenger=false;
                    if(l.lastReadAt) { l.lastReadAt=0; lookReadsChanged=true; }
                }
                if(l.recovery.retry(self || car.controlling || l.driving,absent,refused,now)) {
                    const auto recovery=l.recovery;
                    const auto reserved=refused ? l.ticket : 0;
                    event("remote_recover",l,absent ? "ticket_absent" : "reservation_empty");
                    l={};
                    l.key=car.key;
                    l.model=car.model;
                    l.ticket=reserved;
                    l.leasedAt=now;
                    l.recovery=recovery;
                    continue;
                }
                if(!l.submitted) continue;
                if(!l.firstRead && !l.failed && now-l.submittedAt>=createGiveUpMs) {
                    char state[48];
                    std::snprintf(state,sizeof(state),"not_created state=%u",unsigned(phase));
                    fail(l,"not_created",self,state);
                } else if(!l.firstRead && now-l.submittedAt>noteAfterMs) note(waitCreate,"waiting_create");
                continue;
            }
            l.recovery.next=0;
            VhVehicleView v{};
            const bool read=remoteVehicleReadFn(l.ticket,&v) && v.model==car.model;
            // 0.2.41.3: the game reads a car's heading as 0 to 2 pi; a pose is valid only within -pi to pi. Every car
            // facing west of north (about half of them) failed this check after a good read, silently: it was never
            // presented, never seated anyone (its own driver included: no samples, "vehicle_driver_released"), and
            // since 0.2.41.1 its riders were held hidden at the car's spawn.
            ActualCar view{car.key,readCarPose(v.position.x,v.position.y,v.position.z,v.headingRad),v.model,v.localSeat};
            if(!read || !view.pose.valid()) {
                l.framed=false;
                // Evidence (0.2.41.1): a created car this game never reads is neither presented nor seats anyone.
                const uint64_t since=l.firstRead ? l.readAt : l.submittedAt;
                if(now-since>noteAfterMs) {
                    char facts[160];
                    std::snprintf(facts,sizeof(facts),"read=%d read_model=0x%016llX heading=%.3f pose_valid=%d was_read=%d",int(read),v.model,
                                  v.headingRad,int(view.pose.valid()),int(l.firstRead));
                    note(readFailing,"read_failing",facts);
                }
                continue;
            }
            if(!l.readAt) l.bornAt=now;
            l.readAt=now;  // only a usable read: riders are held only while this game really has the car
            if(!l.firstRead) {
                l.firstRead=true;
                char after[48];
                std::snprintf(after,sizeof(after),"after_ms=%llu",waited);
                event("model_and_pose_read",l,after);
                if(self) report(l,VehicleCreateReport::created,"");
            }
            out.cars[out.count++]=view;
            // Another player's car (the local player not at its wheel): moved every frame by frame().
            l.framed=!car.controlling && v.localSeat!=-1 && car.poseUs;
            l.driving=v.localSeat==-1;
            if (!l.driving || !flight::limit(car, intents.self)) {
                l.pilot = {};
                l.pilotUs = 0;
            }
            l.passenger=v.localSeat>=0;
            if(!l.framed || !l.passenger) l.cabin={};
            // 0.2.43: the handle is also wanted for the car's look (VEHICLES.md 3A fallback, widened from framed cars):
            // its evidence read, a server look being put on, the car the local player drives.
            const CarLook *wantedLook=looksValid ? looks.find(l.key) : nullptr;
            const bool lookWork=vehiclelook::available() && (!l.lookEvidence || l.driving || l.look.pending(wantedLook ? wantedLook->rev : 0));
            // 0.2.43 fix: the handle also near the player (getting in, the lock) and for every other player's car (its
            // look is checked again every 5 s).
            l.nearPlayer=playerKnown && std::hypot(view.pose.x-playerAt.x,view.pose.y-playerAt.y,view.pose.z-playerAt.z)<=entryRangeM+6.f;
            l.lent=car.controlling && v.localSeat==-2 && std::all_of(car.riders.begin(),car.riders.end(),[](Id r){return !r;});
            l.used=v.localSeat!=-2;
            l.ridden=std::any_of(car.riders.begin(),car.riders.end(),[](Id r){return r!=0;});
            if(l.framed || lookWork || l.driving || l.lent || l.nearPlayer || l.paint.busy() || (wantedLook && v.localSeat!=-1)) resolveCar(l,v,now);  // driving: its attitude
            else if(l.car.valid()) { l.car={}; l.follow.reset(); l.smooth.reset(); }
            if(l.framed) anyFramed=true;
            else { l.follow.reset(); l.smooth.reset(); }
            if(l.car.valid()) lookTick(l,v,wantedLook,now,car.riders[0] && car.riders[0]!=intents.self);
            // 0.2.43 fix (two-client test 2026-12-18): the F8 lock on every screen. A car the server has locked for
            // this character is locked in this game (the game refuses, as the server would); unlocked again when the
            // server unlocks it, with the driver's door locked again while another player drives (ViceHook, VI-MP 3).
            if(l.driving) { l.doors=DoorAccess::unknown; l.retryDoors=0; }
            else if(l.car.valid()) {
                const auto access=doorAccess(car,intents.self);
                if(access!=l.doors && now>=l.retryDoors) {
                    const bool locked=access==DoorAccess::locked;
                    VEHICLE::SET_VEHICLE_DOORS_LOCKED(l.car,locked ? 2 : 1);
                    bool ok=returned();
                    if(!locked) {
                        // A driver arriving or leaving does not change the F8 lock bit.
                        VEHICLE::SET_VEHICLE_INDIVIDUAL_DOORS_LOCKED(l.car,0,access==DoorAccess::passengerOnly ? 2 : 1);
                        ok=returned() && ok;
                    }
                    if(ok) {
                        if(locked || l.doors==DoorAccess::locked) event(locked ? "lock_applied" : "unlock_applied",l);
                        l.doors=access;
                        l.retryDoors=0;
                    } else {
                        l.doors=DoorAccess::unknown;
                        l.retryDoors=now+500;
                    }
                }
            }
            if(l.driving && l.car.valid()) readDriverAttitude(l,now);  // smooth sync C: the driven car's pitch and roll
            else if(l.lent && l.car.valid()) {  // super strength: one of them each time, the client keeps the others'
                if(lentSeen==lentTurn) readDriverAttitude(l,now);
                ++lentSeen;
            }
            for(size_t i=0;i<car.riders.size();++i) {
                const Id rider=car.riders[i];
                auto &bound=l.seated[i];
                if (bound.rider == rider) bound.exit = {};
                if(bound.rider && !bound.local && peds.ticketFor(car.key.session,car.key.world,bound.rider)!=bound.ticket) bound={};
                if(bound.rider && bound.rider!=rider) {
                    // ViceHook unlocks the driver door when it starts a remote exit, even on
                    // a driver-to-driver handover. Reapply the current policy on the next read.
                    if(i==0 && !bound.local && now>=l.nextSeat) l.doors=DoorAccess::unknown;
                    // An actor can move directly between seats. Releasing the old
                    // server binding must not eject the local player from the new seat.
                    if((bound.local && v.localSeat>=-2 && v.localSeat!=static_cast<int>(i)-1) ||
                       (now>=l.nextSeat && unseat(l.ticket,bound.ticket))) {
                        bound={}; event("exit_confirmed",l);
                    } else if(now>=l.nextSeat && bound.exit.stuck(now,bound.local,false) &&
                              peds.retireStuckRider(car.key.session,car.key.world,bound.rider,bound.ticket)) {
                        event("remote_exit_recover",l,"occupant_changed");
                        bound={};
                        continue;
                    } else {
                        if(!bound.local) peds.seatedVehicles.insert(bound.ticket);
                        continue;
                    }
                }
                if(!rider) continue;
                const bool local=rider==intents.self;
                if(!local && !bound.rider && boundElsewhere(l.seated,i,rider)) continue;
                const Id driver=car.riders.empty() ? 0 : car.riders[0];
                const bool remoteDriver=driver && driver!=intents.self;
                // VI-MP lesson 1: the game shuffles a passenger into an empty driver's seat. While the server
                // has someone else driving (their replica not seated yet), put the local player back.
                if(local && i>0 && remoteDriver && v.localSeat==-1 && now>=l.nextSeat) {
                    if(remoteVehicleSeatFn(l.ticket,0,int(i)-1)) {
                        bound={rider,0,true};
                        event("shuffle_reverted",l);
                    }
                    continue;
                }
                // VI-MP lesson 2: seat the known remote driver before the local passenger, so a late driver
                // replica cannot eject the passenger. Wait at most 2 s, then seat the passenger anyway.
                if(local && !bound.rider && i>0 && remoteDriver && !l.seated[0].rider) {
                    if(!l.driverWait) l.driverWait=now;
                    if(now-l.driverWait<2000) continue;
                }
                if(local && i>0 && (!remoteDriver || l.seated[0].rider)) l.driverWait=0;
                const uint64_t ped=local ? 0 : peds.ticketFor(car.key.session,car.key.world,rider);
                if(!local && !ped) continue;
                // 0.2.41: a remote rider already seated is checked every 250 ms and seated again if the game took it
                // out (remoteVehicleSeat is a no-op for a ped already in that seat).
                if(!local && bound.rider==rider && now>=l.nextSeat && !remoteVehicleSeatFn(l.ticket,ped,int(i)-1)) {
                    if(!(l.noted & seatLost)) { l.noted|=seatLost; event("seat_recheck_failed",l); }
                }
                if(!bound.rider && now>=l.nextSeat) {
                    // A local seat while on foot is a warp: wait for the exit from the old car and the camera.
                    const bool warp=local && !inVehicle;
                    bool hold=false;
                    if(warp) {
                        const uint64_t out=onFootSince ? now-onFootSince : 0;
                        const bool gameplayCam=CAM::IS_GAMEPLAY_CAM_RENDERING() && returned();
                        hold=out<settleMs || (!gameplayCam && out<cameraWaitMs);
                        if(hold) note(waitSettle,"seat_waiting_settle",gameplayCam ? "on_foot_ms<1000" : "gameplay_cam=0");
                    }
                    if(!hold && remoteVehicleSeatFn(l.ticket,ped,int(i)-1)) {
                        bound={rider,ped,local}; event("seat_confirmed",l);
                        if(local) cameraSeated(l,warp,now);
                    }
                }
                if(!local && bound.rider) peds.seatedVehicles.insert(ped);
            }
            // 0.2.41: the local player sits in this car in a seat that is refused (seatRefused: locked, or another
            // player's, the driver's included): after StrayWatch::strayMs the game takes them out.
            if(l.stray.due(seatRefused(car,v.localSeat,intents.self),now)) {
                unseat(l.ticket,0);
                event("entry_refused",l,v.localSeat==-1 ? "seat=driver" : "seat=passenger");
            }
            if(now>=l.nextSeat) l.nextSeat=now+250;
            const bool displaced=std::hypot(car.pose.x-view.pose.x,car.pose.y-view.pose.y,car.pose.z-view.pose.z)>.015f ||
                std::abs(std::remainder(car.pose.radians-view.pose.radians,2.f*std::numbers::pi_v<float>))>.005f;
            // The driver's own game is in charge of the car it drives: a server correction never moves it (report 2026-12-14: after a heavy crash the car was pulled back far away).
            // Others follow the server.
            if(car.controlling || l.driving || self || l.framed) l.correction=car.correction;  // framed: frame() presents it
            else if(displaced) {
                if(remoteVehiclePresentFn(l.ticket,pos,car.pose.radians)!=FALSE) l.correction=car.correction;
            } else l.correction=car.correction;
        }
        anyFramed=std::any_of(leases.begin(),leases.end(),[](const Lease &l){return l.key.entity && l.framed;});
        // Release streamed models no current lease uses.
        if(capture.available) for(auto it=requestedModels.begin(); it!=requestedModels.end();) {
            const Id m=it->first;
            const bool used=std::any_of(intents.cars.begin(),end,[&](const DesiredCar &c){return c.model==m;});
            if(used) {++it; continue;}
            nativeInit(0xD742B065B5269106ull); // SET_MODEL_AS_NO_LONGER_NEEDED
            nativePush64(m); nativeCall();
            it = returned() ? requestedModels.erase(it) : std::next(it);
        }
        lentTurn=lentSeen ? (lentTurn+1)%lentSeen : 0;
        lentSeen=0;
        if(attitudeChanged) { attitudeOutput.write(pid,driverAttitude); attitudeChanged=false; }
        output.write(pid,out);
        publishLookReads(now);
    }
};
#else
struct OwnedVehicles {template<class F> void forEachCar(F&&) const {} bool ownedCar(uint64_t,Vehicle&) {return false;} bool shownCar(uint64_t,Vehicle&) {return false;} void carried(uint64_t,uint64_t) {} template<class F> void forEachStanding(F&&) const {} void update(const CharacterCapture&,RemoteReservations&) {} template<class S> void entryFrame(bool,Vehicle,const S&) {} bool flightFrame(bool) {return false;} template<class T> bool hoverScene(bool,const T&) {return false;}};
#endif
