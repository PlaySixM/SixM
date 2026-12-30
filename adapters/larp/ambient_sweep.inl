// 0.2.43 fix 2 (two-client test, 2026-12-18): only the server's entities near the player. Included by
// vicehook_callback.cpp on the ViceHook script fiber after npc_host.inl and traffic_host.inl. The rules are
// ambient_rules.hpp's (tests/npc_roles.cpp "ambient"); this file only asks the game.
//
// While a strict gate is on (NpcHost::strict for people, TrafficHost::strict for cars), every 0.5 s: the game's own
// cars and people the player's nearby lists hold (GET_PED_NEARBY_VEHICLES / GET_PED_NEARBY_PEDS, about 50-66 m) that
// are local-only ambient population (ambient::localAmbient) are removed, at most ambient::maxRemovalsPerSweep a pass:
// a car's own occupants first, then the car. Never removed: SixM's entities (ViceHook's script owns every one), the
// player and the cars the player used (the last four, and GET_PLAYERS_LAST_VEHICLE), scenario peds (shop staff), mission
// entities of any script and members of the player's group (IS_ENTITY_A_MISSION_ENTITY, IS_PED_GROUP_MEMBER: a story
// mission's people and cars, companions; leave fix, audit #25), a car with a SixM ped or any of those in it. Every 10 s one evidence line, also while no gate is on:
//   "SixM population census strict_peds=1 strict_cars=1 local_vehicles=0 local_peds=0 scenario_peds=N kept_other=N
//    removed_vehicles=N removed_peds=N server_peds=N server_cars=N kept_types=T:N,..."
// local_vehicles and local_peds are the game's own ambient entities still near the player after the sweep: 0 while
// strict is the proof that only shared entities exist there.
// IN-GAME CHECK: GET_ENTITY_POPULATION_TYPE values on this build (6 seen on street peds and cars, VISE), removal with
// SET_ENTITY_AS_MISSION_ENTITY + DELETE_VEHICLE / DELETE_PED as Kerosene's deleteEntity.
// 0.2.43 review fixes (each read that does not return keeps the entity: nothing is removed on a doubt):
//   1. Shops: a ped inside an interior (GET_INTERIOR_FROM_ENTITY) or within ambient::siteReachM of a robbery site
//      (_GET_NEAREST_ROBBERY_SITE) is never removed, and stays spared for 5 minutes wherever it goes (ambient::SiteSpared):
//      a robbery (or another player's alarm) takes the clerk out of its scenario, and removing it then ended the robbery.
//      While the player is inside an interior or at a robbery site, the scenario density is left to the game
//      (atSite(), NpcHost::applyGate), so clerks are made at all.
//   2. Trains: a train or carriage (IS_THIS_MODEL_A_TRAIN), a vehicle attached to anything
//      (IS_ENTITY_ATTACHED) or pulling a trailer (IS_VEHICLE_ATTACHED_TO_TRAILER) is never removed (a deleted carriage of
//      a running train crashes the game).
//   6. Police: while the server runs no police ([population.police] off: serverPolice false), the game's own cops
//      (_IS_PED_A_COP) and cars with a cop in them are left alone: they are the only police then.
// The census line counts them: site_peds, trains, law.
class AmbientSweep {
    static constexpr uint64_t kBelongsToThisScript = 0x341ECCCD9DD4E67Full;  // DOES_ENTITY_BELONG_TO_THIS_SCRIPT
    static constexpr uint64_t kPopulationType = 0x492847A4521D779Dull;       // GET_ENTITY_POPULATION_TYPE(Entity)
    static constexpr uint64_t kIsPlayer = 0x73934974EDACB3CBull;             // IS_PED_A_PLAYER(Ped)
    static constexpr uint64_t kNearestSite = 0x9CC1940246AC4957ull;  // _GET_NEAREST_ROBBERY_SITE(Vector3, float, BOOL, BOOL) -> Hash (robbery_host.inl)
    static constexpr uint64_t kModelOf = 0x6DEF2C9A2589560Cull;      // GET_ENTITY_MODEL (64-bit key)
    static constexpr uint64_t kIsTrainModel = 0x3E120E8B03F73707ull; // IS_THIS_MODEL_A_TRAIN(model)
    static constexpr uint64_t kTrailerAttached = 0xC427798F0A4DD78Dull;  // IS_VEHICLE_ATTACHED_TO_TRAILER(Vehicle)
    static constexpr uint64_t kIsCop = 0xCC532654BF7AE433ull;        // _IS_PED_A_COP(Ped) (rage.tools consensus; "cop" from its uses)
    static constexpr uint64_t kIsMission = 0xB24B442EEC7E6F09ull;    // IS_ENTITY_A_MISSION_ENTITY(Entity) (SDK natives.h)
    uint64_t nextSweep_{}, nextCensus_{};
    ambient::Census last_{};
    uint64_t removedVehicles_{}, removedPeds_{}, sweeps_{};
    std::map<uint32_t, unsigned> keptTypes_;
    Vehicle playerCars_[4]{};  // leave fix: the player's last kPlayerCars cars (newest first)
    Entity group_{};
    bool groupKnown_{}, groupFailed_{};
    bool nearbyFailed_{};
    uint64_t retryVehiclesAt_{}, retryParkingAt_{};
    ambient::SiteSpared spared_;
    bool siteFailed_{}, interiorFailed_{}, trailerChecked_{}, trailerNative_{}, copChecked_{}, copNative_{}, atSite_{};
    unsigned sitePeds_{}, trains_{}, law_{};

    static bool yes(BOOL v) { return (uint32_t(v) & 0xFF) != 0; }
    /// 1: inside an interior or within siteReachM of a robbery site; 0: neither; -1 unknown (a read did not return).
    int siteOf(const Entity &e, float reach = ambient::siteReachM) {
        if (!interiorFailed_) {
            const int interior = INTERIOR::GET_INTERIOR_FROM_ENTITY(e);
            if (!returned()) {
                interiorFailed_ = true;
                logLine("SixM population sweep: GET_INTERIOR_FROM_ENTITY unavailable; shops are found by their robbery site only");
            } else if (interior != 0) {
                return 1;
            }
        }
        if (siteFailed_) return interiorFailed_ ? -1 : 0;
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(e, FALSE);
        if (!returned()) return -1;
        const Hash site = vh::invoke<Hash>(kNearestSite, Vector3{at.x, at.y, at.z}, reach, FALSE, FALSE);
        if (!returned()) {
            siteFailed_ = true;
            logLine("SixM population sweep: _GET_NEAREST_ROBBERY_SITE unavailable; shop staff are kept by their interior only");
            return interiorFailed_ ? -1 : 0;
        }
        return site ? 1 : 0;
    }
    /// A cop of the game's own (law): only asked while the server runs no police. -1 unknown.
    int cop(const Entity &p) {
        if (!copChecked_) {
            copChecked_ = true;
            copNative_ = nativeExists(kIsCop) != FALSE;
            if (!copNative_) logLine("SixM population sweep: _IS_PED_A_COP unavailable; the game's own cops are not told apart");
        }
        if (!copNative_) return -1;
        const BOOL c = vh::invoke<BOOL>(kIsCop, p);
        if (!returned()) return -1;
        return yes(c) ? 1 : 0;
    }
    /// 1: rail or coupled, 2: boat or in water, 0: ordinary vehicle, -1: unreadable.
    int protectedVehicle(const Vehicle &v) {
        const uint64_t model = vh::invoke<uint64_t>(kModelOf, v);
        if (!returned() || !model) return -1;
        // Pass the full model key, as for trains. The generated Hash wrapper narrows it.
        static const bool boatQuery = nativeExists(0xA48BC4EA86630383ull) != FALSE;
        if (boatQuery) {
            const BOOL boat = vh::invoke<BOOL>(0xA48BC4EA86630383ull, model);
            if (!returned()) return -1;
            if (yes(boat)) return 2;
        }
        const BOOL wet = ENTITY::IS_ENTITY_IN_WATER(v);
        if (!returned()) return -1;
        if (yes(wet)) return 2;
        const BOOL isTrain = vh::invoke<BOOL>(kIsTrainModel, model);
        if (!returned()) return -1;
        if (yes(isTrain)) return 1;
        // (GET_TRAIN_CARRIAGE is not asked: on a vehicle that is not a train its behaviour on this build is unknown.)
        const BOOL attached = ENTITY::IS_ENTITY_ATTACHED(v);
        if (!returned()) return -1;
        if (yes(attached)) return 1;  // a trailer on its truck, a carriage, a car on a tow truck
        if (!trailerChecked_) { trailerChecked_ = true; trailerNative_ = nativeExists(kTrailerAttached) != FALSE; }
        if (trailerNative_) {
            const BOOL pulling = vh::invoke<BOOL>(kTrailerAttached, v);
            if (!returned()) return -1;
            if (yes(pulling)) return 1;
        }
        return 0;
    }

    /// Leave fix (audit #25): 1 a mission entity of any script (IS_ENTITY_A_MISSION_ENTITY: a story mission's, a script's
    /// companion) or, for a ped, a member of the player's group (IS_PED_GROUP_MEMBER of GET_PED_GROUP_INDEX); 0 neither;
    /// -1 unknown (nothing is removed on a doubt). A group native that does not return is not asked again (logged once).
    int missionOrCompanion(const Entity &e, bool ped, const Ped &player) {
        const BOOL m = vh::invoke<BOOL>(kIsMission, e);
        if (!returned()) return -1;
        if (yes(m)) return 1;
        if (!ped || groupFailed_) return 0;
        if (!groupKnown_) {
            group_ = PED::GET_PED_GROUP_INDEX(player);
            if (!returned()) {
                groupFailed_ = true;
                logLine("SixM population sweep: GET_PED_GROUP_INDEX unavailable; companions are kept by their mission status only");
                return 0;
            }
            groupKnown_ = true;
        }
        const BOOL member = PED::IS_PED_GROUP_MEMBER(e, group_, FALSE);
        if (!returned()) {
            groupFailed_ = true;
            logLine("SixM population sweep: IS_PED_GROUP_MEMBER unavailable; companions are kept by their mission status only");
            return 0;
        }
        return yes(member) ? 1 : 0;
    }
    /// Leave fix (audit #25): the cars the player used, the last kPlayerCars of them (only the very last was kept, so the
    /// car the player had before it was removed within about 60 m).
    static constexpr std::size_t kPlayerCars = 4;
    void rememberPlayerCar(const Vehicle &v) {
        if (playerCar(v)) return;
        for (std::size_t i = kPlayerCars - 1; i > 0; --i) playerCars_[i] = playerCars_[i - 1];
        playerCars_[0] = v;
    }
    bool playerCar(const Vehicle &v) const {
        if (!v.valid()) return false;
        for (const auto &c : playerCars_)
            if (c.valid() && c == v) return true;
        return false;
    }

    /// 1 this script's (ViceHook's: SixM), 0 not, -1 unknown.
    static int ours(const Entity &e) {
        const BOOL r = vh::invoke<BOOL>(kBelongsToThisScript, e);
        if (!returned()) return -1;
        return (uint32_t(r) & 0xFF) ? 1 : 0;
    }
    static bool exists(const Entity &e) { return e.valid() && ENTITY::DOES_ENTITY_EXIST(e) && returned(); }
    static uint32_t typeOf(const Entity &e, bool &ok) {
        const uint32_t t = vh::invoke<uint32_t>(kPopulationType, e);
        ok = returned();
        return t;
    }
    /// Kerosene's deleteEntity: a mission entity of this script first, then the DELETE_* native on a copy of the
    /// reference (the native clears it). True when the entity is gone.
    static bool remove(const Entity &e, bool vehicle) {
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(e, TRUE, TRUE);
        if (!returned()) return false;
        Entity ref = e;
        if (vehicle) VEHICLE::DELETE_VEHICLE(reinterpret_cast<Any>(&ref));
        else PED::DELETE_PED(reinterpret_cast<Any>(&ref));
        if (exists(e)) {
            ref = e;
            ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&ref));
        }
        return !exists(e);
    }
    /// Area models: the model and place of one of the game's own people or cars, to NpcHost (npc::ZoneSampler throttles).
    void sample(const Entity &e, bool car, uint64_t now) {
        if (!npcHost) return;
        const uint64_t model = vh::invoke<uint64_t>(kModelOf, e);
        if (!returned() || !model) return;
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(e, FALSE);
        if (!returned()) return;
        npcHost->zoneSample(car, model, at.x, at.y, at.z, now);
    }
    static bool safeToSweep(const Entity &e, const Vector3 &viewer, bool vehicle) {
        const auto at = ENTITY::GET_ENTITY_COORDS(e, FALSE);
        if (!returned() || !std::isfinite(at.x) || !std::isfinite(at.y) || !std::isfinite(at.z)) return false;
        const float x = at.x - viewer.x, y = at.y - viewer.y;
        float u{}, v{};
        const auto on = GRAPHICS::GET_SCREEN_COORD_FROM_WORLD_COORD({at.x, at.y, at.z + .5f},
                           reinterpret_cast<Any>(&u), reinterpret_cast<Any>(&v));
        return ambient::outOfSightForSweep(on != FALSE, returned(), x*x + y*y, vehicle);
    }
    /// [population] keep_out: the game's parked-vehicle generators off in the places near the player, on again when the
    /// session ends or a place goes; what it had parked there already leaves in sweep().
    void restoreKeptOff() {
        for (unsigned i = 0; i < keptOff_.count; ++i) {
            const auto &p = keptOff_.places[i];
            const float up = orders::KeepOut::height(p);
            VEHICLE::SET_ALL_VEHICLE_GENERATORS_ACTIVE_IN_AREA(Vector3{p.x - p.radius, p.y - p.radius, p.z - up}, Vector3{p.x + p.radius, p.y + p.radius, p.z + up}, TRUE, FALSE);
            if (!returned()) return;
        }
        keptOff_ = {};  // the next session's places are switched off afresh
        logLine("SixM keep out: the game's parked vehicles are back");
    }
    void keepOutGenerators(uint64_t now) {
        const auto box = [&](const orders::KeepOut::Place &p, BOOL on) {
            const float up = orders::KeepOut::height(p);
            VEHICLE::SET_ALL_VEHICLE_GENERATORS_ACTIVE_IN_AREA(Vector3{p.x - p.radius, p.y - p.radius, p.z - up}, Vector3{p.x + p.radius, p.y + p.radius, p.z + up}, on, FALSE);
            return returned();
        };
        const bool same = keepOut_.count == keptOff_.count && std::memcmp(keepOut_.places.data(), keptOff_.places.data(), sizeof keepOut_.places) == 0;
        if (!same) {
            for (unsigned i = 0; i < keptOff_.count; ++i) (void)box(keptOff_.places[i], TRUE);
            keptOff_ = keepOut_;
            nextKeepOut_ = 0;
            char line[80];
            std::snprintf(line, sizeof line, "SixM keep out: %u place%s without the game's parked vehicles", keptOff_.count, keptOff_.count == 1 ? "" : "s");
            logLine(line);
        }
        if (!keptOff_.count || now < nextKeepOut_) return;
        nextKeepOut_ = now + 10000;  // again: the traffic gate's end switches whole areas on
        for (unsigned i = 0; i < keptOff_.count; ++i) (void)box(keptOff_.places[i], FALSE);
    }
    void sweep(bool peds, bool moving, bool parking, bool serverPolice, bool coveredLot = false) {
        ambient::Census c{};
        keptTypes_.clear();
        sitePeds_ = trains_ = law_ = 0;
        const Ped player = PLAYER::PLAYER_PED_ID();
        if (!returned() || !player.valid()) return;
        const auto viewer = ENTITY::GET_ENTITY_COORDS(player, FALSE);
        if (!returned() || !std::isfinite(viewer.x) || !std::isfinite(viewer.y)) return;
        ++sweeps_;
        const auto now = GetTickCount64();
        spared_.prune(now);
        atSite_ = siteOf(player, ambient::siteStaffReachM) == 1;  // in a shop (an interior) or near a robbery site
        Vehicle using_ = PED::GET_VEHICLE_PED_IS_USING(player, FALSE);
        if (!returned()) { using_ = {}; coveredLot = false; }
        if (using_.valid()) rememberPlayerCar(using_);
        if (const Vehicle last = PLAYER::GET_PLAYERS_LAST_VEHICLE(); returned() && last.valid()) rememberPlayerCar(last);
        groupKnown_ = false;  // the player's group is read again on its first use this sweep
        unsigned budget = ambient::maxRemovalsPerSweep;
        std::vector<Vehicle> vehicles;
        // A transient unreadable vehicle list or a failed ped query must
        // not disable traffic observations for the rest of the session.
        if (now >= retryVehiclesAt_) {
            if (!AmbientNearby::vehicles(player, vehicles)) {
                if (!retryVehiclesAt_) logLine("SixM population sweep: vehicle list unavailable, retrying");
                retryVehiclesAt_ = now + 2000;
            } else retryVehiclesAt_ = 0;
        }
        unsigned laneProbes = 0;
        for (std::size_t index = 0; index < vehicles.size(); ++index) {
            const auto &v = vehicles[index];
            if (!exists(v)) continue;
            ambient::Facts f{};
            const int mine = ours(v);
            bool typed = false;
            f.type = typeOf(v, typed);
            f.script = mine == 1;
            f.player = v == using_ || playerCar(v);  // leave fix (audit #25): the player's earlier cars too
            // Occupants: a SixM ped (a replica, a server driver) makes it ours to keep; the game's own go with the car.
            std::vector<Ped> occupants;
            bool driver = false;
            bool seatsRead = true;
            bool lawRead = true;
            for (int seat = -1; seat < 6; ++seat) {
                const Entity p = VEHICLE::GET_PED_IN_VEHICLE_SEAT(v, seat);
                if (!returned()) { if (seat < 1) seatsRead = false; break; }
                if (!p.valid()) continue;
                if (p == player) f.player = true;
                const int pedOurs = ours(p);
                const BOOL isPlayer = vh::invoke<BOOL>(kIsPlayer, p);
                if (pedOurs != 0 || (returned() && isPlayer)) f.scriptAboard = true;
                else {
                    occupants.push_back(p);
                    if (seat == -1) driver = true;
                }
                if (pedOurs == 0) {  // leave fix (audit #25): a mission or companion occupant keeps the car (and itself)
                    const int m = missionOrCompanion(p, true, player);
                    if (m == 1) f.mission = true;
                    else if (m < 0) seatsRead = false;
                }
                if (!serverPolice && pedOurs == 0) {  // review fix 6: a car with a cop of the game's own in it
                    const int isCop = cop(p);
                    if (isCop == 1) f.law = true;
                    else if (isCop < 0 && copNative_) lawRead = false;
                }
            }
            if (f.script || f.player) continue;
            if (!f.mission) {
                const int m = missionOrCompanion(v, false, player);
                if (m == 1) f.mission = true;
                else if (m < 0) seatsRead = false;  // unknown: nothing removed on a doubt
            }
            const int trainNow = protectedVehicle(v);
            if (trainNow == 2) { ++c.keptOther; continue; } // no road samples or local removal
            f.train = trainNow == 1;
            f.known = mine >= 0 && typed && seatsRead && lawRead && trainNow >= 0;
            if (f.train) ++trains_;
            if (f.law) ++law_;
            if (!ambient::localAmbient(f)) {
                if (!f.scriptAboard) ++keptTypes_[f.type], ++c.keptOther;
                continue;
            }
            // Area models (2026-12-18): a car of the game's own traffic here, before it goes (no police car).
            bool copAboard = false;
            if (serverPolice) {
                for (const auto &p : occupants) copAboard |= cop(p) != 0;
                if (!copAboard) sample(v, true, now);
            } else {
                sample(v, true, now);  // f.law already kept every car with a cop of the game's own aboard
            }
            // Rotate a bounded sample across the nearby list. A reported
            // space is still subject to the server's sight/spacing checks and
            // every client's local occupancy veto. Never remove a car to report it.
            const bool emptyAmbient = occupants.empty() && !f.law && !copAboard;
            const bool needSpeed = emptyAmbient || moving != parking || (npcHost && !occupants.empty() && !f.law && !copAboard);
            const float speed = needSpeed ? ENTITY::GET_ENTITY_SPEED(v) : -1.f;
            const bool speedKnown = needSpeed && returned() && std::isfinite(speed) && speed >= 0.f;
            const bool parkedHere = emptyAmbient && speedKnown && speed < .05f;
            if (npcHost && now >= retryParkingAt_ && emptyAmbient &&
                ambient::probeParking(index, vehicles.size(), sweeps_, parking)) {
                if (parkedHere) {
                    const BOOL grounded = VEHICLE::IS_VEHICLE_ON_ALL_WHEELS(v);
                    const bool groundOk = returned();
                    const BOOL drives = VEHICLE::IS_VEHICLE_DRIVEABLE(v, FALSE, FALSE);
                    if (!groundOk || !returned()) {
                        // A stale handle must not disable parking discovery for the entire game.
                        if (!retryParkingAt_) logLine("SixM spots: ambient parking checks unavailable, retrying");
                        retryParkingAt_ = now + 2000;
                    } else {
                        retryParkingAt_ = 0;
                        const Vector3 at = ENTITY::GET_ENTITY_COORDS(v, FALSE);
                        if (returned() && ambient::parkingCandidate(speed, at.z - viewer.z, yes(grounded), yes(drives))) {
                            const float heading = ENTITY::GET_ENTITY_HEADING(v);
                            if (returned()) npcHost->parkingSample(at.x, at.y, at.z, ambient::roadDegrees(heading));
                        }
                    }
                }
            }
            // 0.2.43 marina fix: a car of the game's own traffic driving here is a lane for the server's cars.
            if (npcHost && driver && !f.law && !copAboard && speedKnown && speed > 4.f && laneProbes < 2) {
                ++laneProbes;
                const BOOL grounded = VEHICLE::IS_VEHICLE_ON_ALL_WHEELS(v);
                if (returned() && ambient::laneCandidate(speed, driver, yes(grounded))) {
                    const Vector3 at = ENTITY::GET_ENTITY_COORDS(v, FALSE);
                    const bool atOk = returned();
                    const float heading = ENTITY::GET_ENTITY_HEADING(v);
                    if (atOk && returned()) npcHost->laneSample(at.x, at.y, at.z, ambient::roadDegrees(heading), speed, now);
                }
            }
            bool replace = moving && parking;
            if (moving != parking && speedKnown)
                replace = ambient::sweepVehicle(moving, parking, !occupants.empty(), speed < .1f);
            const auto kept = [&] { ++c.localVehicles; if (parkedHere) ++c.localParked; };
            // On first join the local lot can fill every bay before any shared ticket exists.
            // Only while fully covered, retire verified empty ambient cars in the lot.
            bool covered = false;
            // Approaching in a car is still a covered arrival. The player's own
            // vehicle, previously used cars and all occupied cars were excluded
            // above. A failed current-vehicle read cancels cover for this sweep.
            if (coveredLot && budget && parkedHere) {
                const auto at = ENTITY::GET_ENTITY_COORDS(v, FALSE);
                if (returned()) covered = ambient::coveredBay(at.x-viewer.x, at.y-viewer.y, at.z-viewer.z);
            }
            if (!covered && keepOut_.count && budget && parkedHere) {  // a place the server keeps free, also in view
                const auto at = ENTITY::GET_ENTITY_COORDS(v, FALSE);
                if (returned()) covered = keepOut_.has(at.x, at.y, at.z);
            }
            if (!covered && (!replace || !budget || !safeToSweep(v, viewer, true))) { kept(); continue; }
            --budget;
            for (const auto &p : occupants) remove(p, false);
            if (remove(v, true)) ++c.removedVehicles;
            else kept();
        }
        std::vector<Ped> people;
        if (!ReplicaPeds::nearbyPeds(player, people) && !nearbyFailed_) {
            nearbyFailed_ = true;
            logLine("SixM population sweep: GET_PED_NEARBY_PEDS unavailable; only the density gate keeps the game's own people away");
        }
        for (const auto &p : people) {
            if (p == player || !exists(p)) continue;
            ambient::Facts f{};
            const int mine = ours(p);
            bool typed = false;
            f.type = typeOf(p, typed);
            f.script = mine == 1;
            const BOOL isPlayer = vh::invoke<BOOL>(kIsPlayer, p);
            const bool playerRead = returned();
            if (playerRead && isPlayer) continue;  // another player's own ped (never in a SixM game; kept anyway)
            const BOOL scenario = PED::IS_PED_USING_ANY_SCENARIO(p, FALSE);
            const bool scenarioRead = returned();
            f.scenario = scenarioRead && scenario;
            const Vehicle in = PED::GET_VEHICLE_PED_IS_USING(p, FALSE);
            if (!returned()) continue;  // Unknown seat ownership: never delete a possible occupant.
            if (in.valid()) {
                if (in == using_ || playerCar(in)) f.player = true;  // a passenger of the player's own car
                else continue;  // in a car: the car's sweep decides (a SixM car keeps its riders)
            }
            if (f.script || mine < 0) continue;  // SixM's own, or unknown: never removed (and not asked further)
            // Review fix 1: shop staff and customers, once seen at a robbery site or inside, stay (SiteSpared).
            bool siteRead = true;
            if (spared_.spared(p.a, p.b, now)) {
                f.site = true;
            } else {
                const int here = siteOf(p);
                siteRead = here >= 0;
                if (here == 1) { f.site = true; spared_.spare(p.a, p.b, now); }
            }
            bool lawRead = true;
            if (!serverPolice) {  // review fix 6: the game's own cops are the only police then
                const int isCop = cop(p);
                f.law = isCop == 1;
                lawRead = isCop >= 0 || !copNative_;
            }
            const int mission = missionOrCompanion(p, true, player);  // leave fix (audit #25)
            f.mission = mission == 1;
            f.known = typed && playerRead && scenarioRead && siteRead && lawRead && mission >= 0;
            if (f.site) ++sitePeds_;
            if (f.law) ++law_;
            // Area models: a person of the game's own population here (a street ped, or one at a bench or a stall:
            // never a shop's staff, a cop, a mission's or a companion).
            if (f.known && !f.script && !f.player && !f.site && !f.mission && !f.law && ambient::ambientType(f.type) && cop(p) != 1)
                sample(p, false, now);
            if (f.scenario) { ++c.scenarioPeds; continue; }
            if (!ambient::localAmbient(f)) {
                if (!f.player) ++keptTypes_[f.type], ++c.keptOther;
                continue;
            }
            if (!peds || !budget || !safeToSweep(p, viewer, false)) { ++c.localPeds; continue; }
            --budget;
            if (remove(p, false)) ++c.removedPeds;
            else ++c.localPeds;
        }
        removedVehicles_ += c.removedVehicles;
        removedPeds_ += c.removedPeds;
        last_ = c;
    }

  public:
    /// Every outer pass. `peds`, `cars`: the strict gates (NpcHost::strict, TrafficHost::strict). `serverPolice`: the
    /// server runs police of its own (NpcHost::serverPolice; else the game's own cops are kept).
    orders::KeepOut keepOut_{}, keptOff_{};  // what the server asked for; what is switched off
    uint64_t nextKeepOut_{};
    void setKeepOut(const orders::KeepOut *k) { keepOut_ = k ? *k : orders::KeepOut{}; }
    void update(const CharacterCapture &capture, bool peds, bool moving, bool parking, unsigned serverPeds, unsigned serverCars, bool serverPolice, bool coveredLot = false, bool survey = false) {
        if (!capture.available) return;
        if (!permittedNow()) {  // the session is gone: the game's own parked cars come back
            if (keptOff_.count) restoreKeptOff();
            return;
        }
        const auto now = GetTickCount64();
        const bool cars = moving || parking;
        const bool observing = peds || cars || coveredLot || survey || keepOut_.count;
        if (keepOut_.count || keptOff_.count) keepOutGenerators(now);
        if (observing && now >= nextSweep_) {
            nextSweep_ = now + ambient::sweepEveryMs;
            sweep(peds, moving, parking, serverPolice, coveredLot);
        }
        if (!peds && !cars) atSite_ = false;
        if (now < nextCensus_) return;
        nextCensus_ = now + ambient::censusEveryMs;
        if (!observing) {  // counted anyway (nothing removed): what the game shows of its own without the gates
            sweep(false, false, false, serverPolice);
            if (!sweeps_) return;
        }
        std::string types;
        for (const auto &[t, n] : keptTypes_) {
            char part[24];
            std::snprintf(part, sizeof part, "%s%u:%u", types.empty() ? "" : ",", t, n);
            types += part;
        }
        char line[544];
        std::snprintf(line, sizeof line,
                      "SixM population census strict_peds=%d strict_cars=%d local_vehicles=%u local_peds=%u scenario_peds=%u kept_other=%u "
                      "removed_vehicles=%llu removed_peds=%llu server_peds=%u server_cars=%u kept_types=%s site_peds=%u at_site=%d trains=%u "
                      "law=%u server_police=%d local_parked=%u",
                      int(peds), int(cars), last_.localVehicles, last_.localPeds, last_.scenarioPeds, last_.keptOther,
                      (unsigned long long)removedVehicles_, (unsigned long long)removedPeds_, serverPeds, serverCars,
                      types.empty() ? "-" : types.c_str(), sitePeds_, int(atSite_), trains_, law_, int(serverPolice), last_.localParked);
        logLine(line);
    }
    /// Review fix 1: the player is inside an interior (a shop) or at a robbery site, as the last sweep read it. The game
    /// makes the shop's staff then (NpcHost::applyGate leaves the scenario density to the game).
    bool atSite() const { return atSite_; }
};
