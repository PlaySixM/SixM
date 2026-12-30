// What the server's scripts order for this player, in the game (0.2.49, shared/player_orders.hpp; [client.world]
// vehicle_keys in shared/server_rules.hpp). Included by vicehook_callback.cpp on the ViceHook script fiber, after
// replica_peds.inl and scripted_anim_host.inl. The weapons of msix.weapons are the SixM Menu's (adapters/menu/loadout_menu.inl).
//
//   * No keys: a modern car asks for "Clone Key", and its engine stays off until the story's Key Cloner is used. Two flags
//     of the car say so (Kerosene nokey.cpp, seen working in game); both go off while the player gets in and sits in it.
//     Its door lock is only opened under the driver: a car the server or another player locked stays locked from outside.
//   * Engine: on or off for the vehicle the player drives, read back 1.5 s later; the player is told when it cannot.
//   * Restraints: controls are kept from the player frame by frame, so nothing is left behind when the session ends. Hands
//     up is the clip of npc_pose.hpp. Cuffed is the game's own state (_CUFF_PED / UNCUFF_PED). [untested in game]
//   * The pose of another player is put on their replica; its movement driver waits only while the hands are up.
class PlayerOrdersHost {
    static constexpr uint64_t kNeedsKeys = 0xE0EF4FFB6A7C23C7ull;     // (vehicle, BOOL), flag 13
    static constexpr uint64_t kNeverUnlocks = 0xEF7185CF3B34C7C6ull;  // (vehicle, BOOL), flag 12
    static constexpr uint64_t kEngineRunning = 0xD33613CFE552CF8Aull; // GET_IS_VEHICLE_ENGINE_RUNNING(vehicle)
    static constexpr uint64_t kCuff = 0x69182E8B867EFC85ull;          // _CUFF_PED(ped)
    static constexpr uint64_t kUncuff = 0x707803B098BF90D3ull;        // UNCUFF_PED(ped)
    static constexpr uint64_t kCuffed = 0x436EF97A8B1AA64Cull;        // IS_PED_CUFFED(ped)

    struct Posed {
        uint64_t entity{};
        Ped ped{};
        orders::Pose pose{};
        PoseHold<ScriptedAnimNatives> hold;
        ULONGLONG next{};
        bool cuffed{}, seen{};
    };
    ScriptedAnimNatives anim_;
    PoseHold<ScriptedAnimNatives> own_;
    Ped body_{};
    bool ownCuffed_{}, noKeysFailed_{}, cuffFailed_{};
    ULONGLONG nextCuff_{}, nextHands_{}, nextKeys_{}, nextStreet_{};
    std::vector<Entity> opened_;  ///< street cars near the player that were opened
    std::vector<Posed> others_;
    orders::EngineOrder engine_;
    uint64_t session_{};
    uint32_t control_{};
    Entity stopped_{};  ///< the vehicle whose engine a command stopped last
    Entity freed_{};  ///< the vehicle whose key flags went off last
    std::string say_;

    static bool yes(BOOL v) { return returned() && (uint32_t(v) & 0xFF) != 0; }
    static uint64_t key(const Entity &e) { return e.valid() ? (e.a ^ (e.b * 0x9E3779B97F4A7C15ull)) | 1 : 0; }
    static bool exists(const Entity &e) { return e.valid() && yes(vh::invoke<BOOL>(0xD1F0E9882BD42914ull, e)); }

    bool cuff(const Ped &ped, bool on, const char *who) {
        if (cuffFailed_) return false;
        vh::invoke<void>(on ? kCuff : kUncuff, ped);
        if (!returned()) {
            cuffFailed_ = true;
            logLine("SixM orders: the game's cuff call did not return; only the controls are held");
            return false;
        }
        char line[96];
        std::snprintf(line, sizeof line, "SixM orders: %s %s", who, on ? "cuffed" : "no longer cuffed");
        logLine(line);
        return true;
    }
    /// Street cars around a player on foot, twice a second: unlocked before they stand at the door, so the game offers
    /// to get in instead of a grey "Clone Key" beside "Smash Window".
    void streetCars(const Ped &me, const OwnedVehicles &vehicles, ULONGLONG now) {
        if (noKeysFailed_ || now < nextStreet_) return;
        nextStreet_ = now + 500;
        std::vector<Vehicle> around;
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(me, TRUE);
        if (!returned() || !AmbientNearby::vehicles(me, around)) return;
        std::erase_if(opened_, [&](const Entity &e) { return std::none_of(around.begin(), around.end(), [&](const Vehicle &v) { return v == e; }); });
        for (const auto &car : around) {
            const Vector3 p = ENTITY::GET_ENTITY_COORDS(car, TRUE);
            if (!returned()) return;
            const float metres = std::hypot(p.x - at.x, p.y - at.y, p.z - at.z);
            if (metres > orders::streetCarM) continue;
            bool server = false;
            vehicles.forEachCar([&](const auto &own) { server = server || own == car; });
            const Entity sits = VEHICLE::GET_PED_IN_VEHICLE_SEAT(car, -1);
            if (!returned()) return;
            if (!orders::opensStreetCar(metres, server, sits.valid())) continue;
            const int lock = VEHICLE::GET_VEHICLE_DOOR_LOCK_STATUS(car);
            const bool known = std::find(opened_.begin(), opened_.end(), Entity(car)) != opened_.end();
            if (!returned() || (known && lock <= 1)) continue;
            VEHICLE::SET_VEHICLE_DOORS_LOCKED(car, 1);
            vh::invoke<void>(kNeedsKeys, car, FALSE);
            vh::invoke<void>(kNeverUnlocks, car, FALSE);
            if (!returned()) return;
            if (known) continue;
            opened_.push_back(car);
            char line[96];
            std::snprintf(line, sizeof line, "SixM orders: a street car %.0f m away opens without a key (lock %d)", metres, lock);
            logLine(line);
        }
    }
    void freeKeys(const Entity &car, bool driver, ULONGLONG now) {
        if (noKeysFailed_ || (car == freed_ && now < nextKeys_)) return;
        const bool first = !(car == freed_);
        freed_ = car;
        nextKeys_ = now + 1000;  // the game may set them again while the player gets in
        vh::invoke<void>(kNeedsKeys, car, FALSE);
        bool ok = returned();
        vh::invoke<void>(kNeverUnlocks, car, FALSE);
        ok = ok && returned();
        if (driver) VEHICLE::SET_VEHICLE_DOORS_LOCKED(car, 1);
        if (!ok) {
            noKeysFailed_ = true;
            logLine("SixM orders: the key flags of a vehicle cannot be changed on this build; \"Clone Key\" stays");
        } else if (first) logLine("SixM orders: this vehicle needs no key");
    }
    void vehicle(const PresentationRecord &r, const Ped &me, const OwnedVehicles &vehicles, ULONGLONG now) {
        const bool noKeys = (r.serverRules & rules::noVehicleKeys) != 0;
        Entity car = PED::GET_VEHICLE_PED_IS_USING(me, FALSE);
        if (!returned()) car = {};
        Entity near_ = car;
        if (noKeys && !near_.valid()) {
            near_ = PED::GET_VEHICLE_PED_IS_ENTERING(me, FALSE);
            if (!returned()) near_ = {};
        }
        if (noKeys && !car.valid()) streetCars(me, vehicles, now);
        bool driver = false;
        if (car.valid()) {
            const Entity at = VEHICLE::GET_PED_IN_VEHICLE_SEAT(car, -1);
            driver = returned() && at == me;
        }
        const bool running = car.valid() && yes(vh::invoke<BOOL>(kEngineRunning, car));
        if (noKeys && near_.valid() && !(driver && running)) freeKeys(near_, driver, now);
        switch (engine_.step(r.engineSerial, r.engineOn != 0, r.engineStamp, key(car), driver, running, now)) {
        case orders::EngineOrder::Do::set:
            if (r.engineOn) freed_ = {}, freeKeys(car, true, now);
            VEHICLE::SET_VEHICLE_ENGINE_ON(car, r.engineOn ? TRUE : FALSE, TRUE, r.engineOn ? FALSE : TRUE);  // off: it stays off
            stopped_ = r.engineOn ? Entity{} : car;
            logLine(!returned() ? "SixM orders: the engine call did not return" : r.engineOn ? "SixM orders: engine on" : "SixM orders: engine off");
            break;
        case orders::EngineOrder::Do::notDriver: say_ = words::word(words::engineDriver); break;
        case orders::EngineOrder::Do::failed: say_ = words::word(words::engineFailed); break;
        case orders::EngineOrder::Do::nothing: break;
        }
    }
    /// The local player's pose; None lets go.
    void ownPose(orders::Pose pose, const Ped &me, bool alive, ULONGLONG now) {
        const bool cuffs = pose == orders::Pose::cuffed && alive;
        if (cuffs != ownCuffed_ && !cuffFailed_) {
            if (cuffs || exists(body_)) (void)cuff(cuffs ? me : body_, cuffs, "the player");
            ownCuffed_ = cuffs;
            nextCuff_ = now + 1000;
        } else if (cuffs && now >= nextCuff_ && !cuffFailed_) {  // something in the game took them off
            nextCuff_ = now + 1000;
            const bool on = yes(vh::invoke<BOOL>(kCuffed, me));
            if (returned() && !on) vh::invoke<void>(kCuff, me);
        }
        const bool hands = pose == orders::Pose::handsUp && alive && !yes(PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE));
        own_.set(anim_, me, hands ? NpcPose::handsUp : NpcPose::none);
    }
    void letGo(Posed &p) {
        const bool here = exists(p.ped);
        if (here) p.hold.set(anim_, p.ped, NpcPose::none);
        if (p.cuffed && here) (void)cuff(p.ped, false, "another player");
        p.cuffed = false;
    }
    void peers(const PresentationRecord *r, const RemoteReservations &remotes, ULONGLONG now) {
        for (auto &p : others_) p.seen = false;
        const uint32_t n = r ? std::min<uint32_t>(r->peerPoseCount, uint32_t(r->peerPoses.size())) : 0;
        for (uint32_t i = 0; i < n; ++i) {
            const auto &want = r->peerPoses[i];
            auto it = std::find_if(others_.begin(), others_.end(), [&](const Posed &p) { return p.entity == want.entity; });
            if (it == others_.end()) {
                others_.emplace_back();
                it = others_.end() - 1;
                it->entity = want.entity;
            }
            it->seen = true;
            if (it->pose != want.pose) letGo(*it), it->pose = want.pose, it->next = 0;
            if (now < it->next) continue;
            it->next = now + 500;
            const Ped ped = replicaPeds.resolve(remotes, want.entity);
            if (!ped.valid()) continue;
            if (!(ped == it->ped)) it->hold = {}, it->cuffed = false, it->ped = ped;  // a new body: the old one is gone
            const bool seated = yes(PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE));
            it->hold.set(anim_, ped, it->pose == orders::Pose::handsUp && !seated ? NpcPose::handsUp : NpcPose::none);
            if (it->pose == orders::Pose::cuffed && !it->cuffed) it->cuffed = cuff(ped, true, "another player");
        }
        std::erase_if(others_, [&](Posed &p) {
            if (p.seen) return false;
            letGo(p);
            return true;
        });
    }

  public:
    /// Every tick (50 ms). After SocialHost, which clears the held replicas first.
    void update(const CharacterCapture &capture, const RemoteReservations &remotes, const OwnedVehicles &vehicles, const PresentationRecord *r) {
        const auto now = GetTickCount64();
        if ((r ? r->session : 0) != session_) {
            session_ = r ? r->session : 0;
            engine_.session();
            // An engine a command stopped may start by itself again once that session is over.
            if (exists(stopped_)) VEHICLE::SET_VEHICLE_ENGINE_ON(stopped_, FALSE, TRUE, FALSE);
            stopped_ = {};
            freed_ = {};
        }
        peers(r, remotes, now);
        for (const auto &p : others_)
            if (p.pose == orders::Pose::handsUp && p.hold.pose() != NpcPose::none) socialGate.hold(p.entity);
        const uint32_t control = r ? r->control : 0;
        if (!capture.available) return;
        const Ped me = capture.last;
        if (!(me == body_)) {
            // The body left behind may be the story character, which the player gets back on leaving: never still cuffed.
            if (ownCuffed_ && exists(body_)) (void)cuff(body_, false, "the body left behind");
            own_ = {}, ownCuffed_ = false, body_ = me;
        }
        const bool alive = !yes(PED::IS_PED_DEAD_OR_DYING(me, TRUE));
        if (control != control_) {
            control_ = control;
            char line[96];
            std::snprintf(line, sizeof line, "SixM orders: restraints %s (%u)", control ? "set by the server" : "off", unsigned(control));
            logLine(line);
        }
        ownPose(orders::poseOf(control), me, alive, now);
        if (r) vehicle(*r, me, vehicles, now);
        if (alive && orders::blocked(control, false).fight && now >= nextHands_) {  // what they hold is put away, not taken
            nextHands_ = now + 250;
            alignas(16) uint64_t held[2]{};
            vh::invoke<uint64_t>(0x465FE2ABC5781BB4ull, me, held, 0, FALSE);  // GET_CURRENT_PED_WEAPON
            const Hash fists = WEAPON::_GET_DEFAULT_UNARMED_WEAPON_HASH(me);
            if (returned() && fists && uint32_t(held[0]) && uint32_t(held[0]) != uint32_t(fists))
                WEAPON::SET_CURRENT_PED_WEAPON(me, fists, TRUE, 0, FALSE, FALSE, 0);
        }
    }
    /// Every frame: the clips go on and the controls are held. True while it has something to do.
    bool frame(const CharacterCapture &capture) {
        const auto now = GetTickCount64();
        bool busy = false;
        for (auto &p : others_)
            if (p.hold.pose() != NpcPose::none) (void)p.hold.step(anim_, p.ped, now), busy = true;
        if (!capture.available || !(capture.last == body_)) return busy;
        if (own_.pose() != NpcPose::none) (void)own_.step(anim_, body_, now), busy = true;
        if (!control_) return busy;
        const auto b = orders::blocked(control_, yes(PED::IS_PED_IN_ANY_VEHICLE(body_, FALSE, FALSE, FALSE)));
        const auto off = [](std::initializer_list<uint32_t> keys) {
            for (const auto k : keys) PAD::DISABLE_CONTROL_ACTION(0, Hash(k), TRUE);
        };
        using anim::joaat;
        if (b.move) off({joaat("INPUT_MOVE_LR"), joaat("INPUT_MOVE_UD"), joaat("INPUT_SPRINT"), joaat("INPUT_DUCK"), joaat("INPUT_VEH_ACCELERATE"),
                         joaat("INPUT_VEH_BRAKE"), joaat("INPUT_VEH_MOVE_LR"), joaat("INPUT_VEH_MOVE_UD")});
        if (b.acrobat) off({joaat("INPUT_JUMP"), joaat("INPUT_COVER")});
        if (b.enter) off({joaat("INPUT_ENTER")});
        if (b.fight) {
            off({joaat("INPUT_ATTACK"), joaat("INPUT_AIM"), joaat("INPUT_MELEE_ATTACK_LIGHT"), joaat("INPUT_MELEE_ATTACK_HEAVY"),
                 joaat("INPUT_VEH_ATTACK"), joaat("INPUT_SELECT_WEAPON")});
            const auto player = PLAYER::GET_PLAYER_INDEX();
            if (returned() && player >= 0) PLAYER::DISABLE_PLAYER_FIRING(Any(player), TRUE);
        }
        return true;
    }
    /// A sentence for the player, once.
    std::string takeSay() { return std::exchange(say_, {}); }
};

/// The weapons the server's scripts ordered, for the SixM Menu (SixMLoadoutOrders). Written with the presenter's record.
struct LoadoutsNow {
    bool live{};
    uint64_t session{};
    orders::Loadouts list{};
};
inline LoadoutsNow loadoutsNow;
/// The player is a body SixM made (SixMOwnBody).
inline bool ownBodyNow{};
