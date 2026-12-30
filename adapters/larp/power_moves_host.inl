// Super strength, the game side (shared/power_moves.hpp, power_move_records.hpp, docs/developers/POWERS.md). Included by
// vicehook_callback.cpp on the ViceHook script fiber, after powers_host.inl, npc_host.inl and traffic_host.inl.
//   * the local player's keys, only with the power "strength" and on foot (IN-GAME CHECK, keyboard and mouse only so far):
//       left mouse, unarmed   the game's own punch; the server decides what it sends flying
//       X                     slam the ground; in flight: dive straight down and slam
//       Z                     take up the car or person in front; then Z or left mouse throws it along the camera, X puts it
//                             down. After power::holdMs it goes down by itself, and the player is told before.
//       K                     stands like a hero until the player moves; with any power
//     A press that does nothing says why: a line in the log, and a hint on the screen where it is a rule.
//   * the end of a hold, however it comes: the game that held the body sets it down beside its player, never on them
//     (Lower), and every game keeps the two from touching until it lies there.
//   * what the server told (PowerMovesV1): the wind-up and the blow of every player near, and the bodies they hit. This
//     game pushes the bodies it runs, and its own player. A person another game runs is thrown here the same way for the
//     eye, and is put right by that game's samples; a car simply follows them, with its pitch and roll while it tumbles.
//   * what a player holds stands over that player's head here too, not where the last sample had it.
// Nothing here decides that somebody was hit. Animals and a game's own street are never touched: only entities the server
// named. A native that does not return is off for the session with one "SixM powers:" line.

/// The street's cars (traffic_host.inl) and the players' own (vehicle_host.inl): super strength takes either.
struct StrongCars {
    TrafficHost &street;
    OwnedVehicles &players;
    bool ownedCar(uint64_t entity, Vehicle &car) { return street.ownedCar(entity, car) || players.ownedCar(entity, car); }
    bool shownCar(uint64_t entity, Vehicle &car) { return street.shownCar(entity, car) || players.shownCar(entity, car); }
    void carried(uint64_t entity, uint64_t until) { street.carried(entity, until), players.carried(entity, until); }
    void tumbling(uint64_t entity, uint64_t until) { street.tumbling(entity, until); }  // a player's car brings its own attitude
};
class PowerMovesHost {
    static constexpr uint64_t kSetCoords = 0x53E25C7ADC65CCAEull;   // SET_ENTITY_COORDS_NO_OFFSET(E, Vector3, BOOL, BOOL, BOOL, float)
    static constexpr uint64_t kSetVelocity = 0x91692E90E3664484ull; // SET_ENTITY_VELOCITY(E, Vector3)
    static constexpr uint64_t kPtfxLoaded = 0x6EC70A299A448D0Dull;  // HAS_NAMED_PTFX_ASSET_LOADED(Hash)
    static constexpr uint64_t kUsePtfx = 0x3DCB22ED5EF24F80ull;     // USE_PARTICLE_FX_ASSET(Hash)
    static constexpr uint64_t kFxOnceAt = 0xAEF262DAD70A4BA1ull;    // non-looped particle at a point (robbery_world_host.inl)
    static constexpr uint64_t kToLocal = 0xD3651963B68394E5ull;     // GET_OFFSET_FROM_ENTITY_GIVEN_WORLD_COORDS
    static constexpr uint64_t kModelBox = 0x2FAB58182347222Aull;    // GET_MODEL_DIMENSIONS(key, Vector3*, Vector3*) (furniture_host.inl)
    static constexpr uint64_t kModelOf = 0x6DEF2C9A2589560Cull;     // GET_ENTITY_MODEL (64-bit key)
    static constexpr uint64_t kNoTouch = 0x7DDC3C721FC840F9ull;     // SET_ENTITY_NO_COLLISION_ENTITY(E, E, BOOL this frame), UNPROVEN
    static constexpr uint64_t kShake = 0xAFADFAD6264CE4B9ull;       // SHAKE_GAMEPLAY_CAM(Hash, float)
    static constexpr uint32_t kCore = 0xC27BFEA1u;                  // the particle asset that is always loaded
    static constexpr float gravity = 9.8f, viewFx = 60.f;
    static constexpr ULONGLONG lateMs = 1500;   ///< an effect older than this is not shown; what it did still is
    static constexpr ULONGLONG waitMs = 2000;   ///< for a body this game was only just given
    static constexpr ULONGLONG carHoldMs = 300, tumbleMs = 4000;
    static constexpr std::size_t maxPushes = 32, maxActs = 12;

    std::set<uint64_t> off_;
    static void say(const std::string &s) { logLine(("SixM powers: " + s).c_str()); }
    static bool yes(BOOL v) { return (uint32_t(v) & 0xFF) != 0; }
    bool usable(uint64_t hash) const { return !off_.contains(hash); }
    bool worked(uint64_t hash, const char *name) {
        if (returned()) return true;
        if (off_.insert(hash).second) say(std::string(name) + " did not return; not used again this session");
        return false;
    }
    void velocity(const Entity &e, const Vector3 &v) {
        if (!usable(kSetVelocity)) return;
        vh::invoke<void>(kSetVelocity, e, v);
        (void)worked(kSetVelocity, "SET_ENTITY_VELOCITY");
    }
    static std::optional<Vector3> coords(const Entity &e) {
        const Vector3 v = ENTITY::GET_ENTITY_COORDS(e, FALSE);
        if (!returned() || !std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) return std::nullopt;
        return v;
    }

    // ---- the channels ---------------------------------------------------------------------------------------------------
    HeldChannel<PowerMovesV1> in_;
    RecordChannel<PowerMoveAsksV1> out_;
    bool outTried_{}, outOpen_{};
    PowerMovesV1 r_{};
    PowerMoveAsksV1 asks_{};
    PowerMoveReader reader_;
    uint32_t ask(power::Move move, const Vector3 &at, float heading, float pitch, ULONGLONG now, uint8_t flags = 0, uint64_t entity = 0) {
        PowerMoveAsk a{};
        a.move = uint8_t(move);
        a.flags = flags;
        a.x = at.x, a.y = at.y, a.z = at.z;
        a.heading = heading, a.pitch = pitch;
        a.entity = entity;
        asks_.add(a);
        powerGate.used(now);
        return asks_.last;
    }

    // ---- bodies on their way --------------------------------------------------------------------------------------------
    struct Push {
        uint64_t entity{};
        power::BodyKind kind{};
        bool mine{}, self{};
        Vector3 v{};
        uint32_t ms{}, damage{};
        uint64_t attacker{};
        ULONGLONG told{}, began{}, down{};
    };
    std::vector<Push> pushes_;
    /// One frame of a push. False: done, or never possible.
    bool push(Push &p, NpcHost &npcs, StrongCars &cars, ULONGLONG now) {
        if (p.kind == power::BodyKind::car) {
            Vehicle car{};
            if (!cars.ownedCar(p.entity, car)) return !p.began && now - p.told < waitMs;
            if (!p.began) {
                p.began = now;
                ENTITY::SET_ENTITY_DYNAMIC(car, TRUE);
                (void)returned();
                PHYSICS::ACTIVATE_PHYSICS(car);
                (void)returned();
                note(p, "car thrown");
            }
            const float t = float(now - p.began) / 1000.f;
            if (now - p.began > carHoldMs) return false;
            velocity(car, {p.v.x, p.v.y, p.v.z - gravity * t});
            return true;
        }
        Ped ped{};
        if (p.self) {
            ped = PLAYER::PLAYER_PED_ID();
            if (!returned() || !ped.valid()) return false;
        } else if (p.mine ? !npcs.ownedPed(p.entity, ped) : !npcs.shownPed(p.entity, ped)) {
            return !p.began && now - p.told < waitMs;
        }
        if (!p.began) {
            p.began = now;
            anim::RagdollParams fall;
            fall.minMs = int(p.ms);
            fall.maxMs = int(p.ms) + 1500;
            const auto got = ScriptedAnimNatives::ragdoll(ped, fall);
            if (got == anim::Reply::failed) return note(p, "cannot fall: _REQUEST_RAGDOLL_FOR_PED refused"), false;
            if (!p.self) npcs.knocked(p.entity, now + 1200);
            if (p.mine && !p.self && p.damage) npcs.hurt(p.entity, int(p.damage), p.attacker, now);
            note(p, p.self ? "this player is thrown" : p.mine ? "person thrown" : "copy thrown");
        }
        // It takes about 60 ms to go limp (seen in game); a standing body would only slide, so the push goes on just past that.
        const bool limp = yes(PED::IS_PED_RAGDOLL(ped)) && returned();
        if (limp && !p.down) p.down = now;
        if (now - p.began > 600 || (p.down && now - p.down > 100)) return false;
        velocity(ped, {p.v.x, p.v.y, p.v.z - (p.down ? gravity * float(now - p.down) / 1000.f : 0.f)});
        return true;
    }
    static void note(const Push &p, const char *what) {
        char line[200];
        std::snprintf(line, sizeof line, "%s entity=%llu v=%.1f %.1f %.1f by=%llu", what, (unsigned long long)p.entity, p.v.x, p.v.y, p.v.z,
                      (unsigned long long)p.attacker);
        say(line);
    }

    // ---- players making a move ------------------------------------------------------------------------------------------
    struct Act {
        Ped ped{};
        anim::ClipPlayer<ScriptedAnimNatives> clip;
        ULONGLONG until{};       ///< the arms come down then (0: while it holds something)
        uint64_t target{};       ///< what it holds, when this game knows
        ULONGLONG liftedAt{};
        uint32_t liftMs{};
        std::optional<Vector3> from;  ///< where that stood
        bool holds{};
        Entity ghost{};          ///< what is held goes through things while it is over a head
        ULONGLONG raiseAt{}, limpAt{};
        float up{1.5f};          ///< how high its middle goes over the player's, when the hands are not known
        float under{.2f};        ///< from its middle down to its underside
        bool warned{};
    };
    ScriptedAnimNatives clips_;
    std::map<uint64_t, Act> acts_;  ///< by player entity; 0: the local player
    bool armsOff_{}, armsHeld_{};
    unsigned armsFailed_{};
    static anim::Clip armsUp() {
        anim::Clip c;
        c.dict = anim::joaat("ambient@scenarios@shared@lying@ground@onfront@armsup@male_a@average@base");
        c.clip = anim::joaat("base");
        c.flags = anim::flag::holdLastFrame | anim::flag::upperBody | anim::flag::secondary;
        c.blendIn = .15f;
        c.blendOut = .2f;
        c.clearTasks = false;
        return c;
    }
    void raise(Act &a, const Ped &ped, ULONGLONG now) {
        if (a.clip.busy() && !(a.ped == ped)) a.clip.stop(clips_, Ped{});
        a.ped = ped;
        if (armsOff_ || a.clip.busy() || now < a.raiseAt) return;
        a.raiseAt = now + 500;
        const auto s = a.clip.begin(clips_, ped, armsUp(), now);
        judge(s);
    }
    void judge(anim::Step s) {
        if (s == anim::Step::noDictionary || s == anim::Step::loadTimeout || s == anim::Step::neverStarted || s == anim::Step::unavailable) {
            if (++armsFailed_ < 3 || armsOff_) return;  // on another player's body it can fail for that body's own reasons
            armsOff_ = true;
            say(std::string("arms up: ") + anim::nameOf(s) + "; the arms stay down this session");
        }
    }
    bool pedOf(uint64_t who, const RemoteReservations &remotes, Ped &ped) const {
        if (!who) {
            ped = PLAYER::PLAYER_PED_ID();
            return returned() && ped.valid();
        }
        uint64_t ticket{}, model{};
        Vector3 at{};
        return remotes.replicaOf(who, ticket, at, model) && ticket && RemoteReservations::replicaHandle(ticket, ped) == 1;
    }
    /// What a player holds goes over its head, this frame. True while it is there.
    bool carry(Act &a, uint64_t who, const Ped &ped, NpcHost &npcs, StrongCars &cars, PowersHost &powers, ULONGLONG now) {
        if (!a.target || !usable(kSetCoords)) return false;
        Vehicle car{};
        Ped person{};
        const bool isCar = cars.shownCar(a.target, car), isPerson = !isCar && npcs.shownPed(a.target, person);
        if (!isCar && !isPerson) return false;
        const Entity body = isCar ? Entity(car) : Entity(person);
        const auto at = coords(ped), was = coords(body);
        if (!at || !was) return false;
        if (!a.from) {
            a.from = was;
            solid(a.ghost);
            a.ghost = body;
            std::erase_if(lowers_, [&](const Lower &l) { return l.body == body; });
            if (isCar) a.under = -boxOf(modelOf(body)).lo[2], a.up = std::max(2.1f, 1.35f + a.under);  // its floor stays over the head
            else a.under = .2f;
            ENTITY::SET_ENTITY_COLLISION(body, FALSE, FALSE, FALSE);
            (void)returned();
            const Box b = isCar ? boxOf(modelOf(body)) : Box{{-.3f, -.3f, -.9f}, {.3f, .3f, .9f}};
            powers.held(who, isCar ? power::Held::car : power::Held::person, {(b.hi[0] - b.lo[0]) / 2, (b.hi[1] - b.lo[1]) / 2, (b.hi[2] - b.lo[2]) / 2}, a.up);
        }
        if (isPerson && now >= a.limpAt) {
            a.limpAt = now + 7000;
            anim::RagdollParams fall;
            fall.minMs = 8000, fall.maxMs = 9000;
            (void)ScriptedAnimNatives::ragdoll(person, fall);
        }
        if (isCar) cars.carried(a.target, now + 200);
        else npcs.knocked(a.target, now + 400);
        // Its underside on the palms, wherever the pose has them now (shared/hero_input.hpp).
        const float s = power::liftShare(float(now - a.liftedAt) / 1000.f, float(a.liftMs) / 1000.f), h = ENTITY::GET_ENTITY_HEADING(ped);
        const auto palms = returned() && std::isfinite(h) ? powers.hands(who) : std::nullopt;
        const auto o = palms ? power::heldOver(*palms, a.under, a.up, s) : hero::V3{0, 0, a.up};
        const float cosH = palms ? std::cos(h) : 1.f, sinH = palms ? std::sin(h) : 0.f;
        const Vector3 up{at->x + o.x * cosH - o.y * sinH, at->y + o.x * sinH + o.y * cosH, at->z + o.z};
        const Vector3 to{a.from->x + (up.x - a.from->x) * s, a.from->y + (up.y - a.from->y) * s, a.from->z + (up.z - a.from->z) * std::min(1.f, s * 1.3f)};
        vh::invoke<void>(kSetCoords, body, to, FALSE, FALSE, FALSE, -1.f);
        if (!worked(kSetCoords, "SET_ENTITY_COORDS_NO_OFFSET")) return false;
        velocity(body, {});
        return true;
    }
    static bool exists(const Entity &e) {
        if (!e.valid()) return false;
        const BOOL there = ENTITY::DOES_ENTITY_EXIST(e);
        return returned() && yes(there);
    }
    static void solid(Entity &e) {
        if (exists(e)) {
            ENTITY::SET_ENTITY_COLLISION(e, TRUE, TRUE, TRUE);
            (void)returned();
        }
        e = Entity{};
    }
    uint64_t modelOf(const Entity &e) {
        if (!usable(kModelOf)) return 0;
        const uint64_t m = vh::invoke<uint64_t>(kModelOf, e);
        return worked(kModelOf, "GET_ENTITY_MODEL") ? m : 0;
    }

    // ---- down again -----------------------------------------------------------------------------------------------------
    // A car let go over somebody's head fell on them and killed them (2026-12-24). So the game that held it takes it down to
    // a free place beside its player, through nothing, and only there is it a solid thing again. Goes on without a grant and
    // without a session: a revoked power must not drop a car either.
    static constexpr ULONGLONG apartMs = 2500;
    struct Lower {
        uint64_t entity{};
        bool car{}, mine{}, local{}, thrown{}, placed{}, down{};
        Entity body{};
        Ped under{};             ///< who held it
        Vector3 from{}, to{};
        ULONGLONG began{}, downAt{};
    };
    std::vector<Lower> lowers_;
    /// A place on the ground beside `ped`, clear of it by the body's own size: ahead if that is free.
    std::optional<Vector3> placeFor(const Ped &ped, const Vector3 &at, const Entity &body, bool car, PowersHost &powers) {
        constexpr float rad = std::numbers::pi_v<float> / 180.f;
        const float heading = ENTITY::GET_ENTITY_HEADING(ped);
        if (!returned() || !std::isfinite(heading)) return std::nullopt;
        const float lies = ENTITY::GET_ENTITY_HEADING(body);
        if (!returned() || !std::isfinite(lies)) return std::nullopt;
        const Box b = car ? boxOf(modelOf(body)) : Box{{-.4f, -.9f, -.35f}, {.4f, .9f, .35f}};
        const float wide = std::max(std::abs(b.lo[0]), std::abs(b.hi[0])), length = std::max(std::abs(b.lo[1]), std::abs(b.hi[1]));
        for (const float way : power::putWays) {
            const float a = heading + way * rad, x = -std::sin(a), y = std::cos(a);
            const float d = power::putDistance(wide, length, (a - lies) / rad), end = 2.f * d - power::playerHalfM - power::gapM;
            const auto blocked = [&](float up) { return powers.see({at.x, at.y, at.z + up}, {at.x + x * end, at.y + y * end, at.z + up}, ped).has_value(); };
            if (blocked(-.1f) || blocked(.7f)) continue;
            const auto floor = powers.ground({at.x + x * d, at.y + y * d, at.z + 1.f}, 3.5f, ped);
            if (floor) return Vector3{at.x + x * d, at.y + y * d, at.z + 1.f - *floor - b.lo[2] + .05f};
        }
        return std::nullopt;
    }
    /// The end of a hold on this screen. `thrown`: its push follows (pushes_).
    void release(uint64_t who, Act &a, bool thrown, NpcHost &npcs, StrongCars &cars, PowersHost &powers, ULONGLONG now) {
        powers.heldNothing(who);
        if (!a.ghost.valid()) return;
        Lower l;
        l.entity = a.target, l.body = std::exchange(a.ghost, Entity{}), l.under = a.ped;
        l.local = !who, l.thrown = thrown, l.began = now;
        Vehicle car{};
        Ped person{};
        l.car = cars.shownCar(l.entity, car);
        l.mine = l.local && (l.car ? cars.ownedCar(l.entity, car) : npcs.ownedPed(l.entity, person));
        const auto from = exists(l.body) ? coords(l.body) : std::nullopt;
        if (!from) return;
        l.from = l.to = *from;
        if (thrown) {
            Entity e = l.body;
            solid(e);
            l.down = true, l.downAt = now;
        } else if (l.mine) {
            const auto at = coords(l.under);
            if (const auto place = at ? placeFor(l.under, *at, l.body, l.car, powers) : std::nullopt) l.to = *place, l.placed = true;
            else if (at && powers.flying()) {  // from up there it falls, but from behind the flyer
                const float h = ENTITY::GET_ENTITY_HEADING(l.under), d = power::putDistance(1.2f, 2.8f, 0);
                if (returned() && std::isfinite(h)) l.to = {at->x + std::sin(h) * d, at->y - std::cos(h) * d, from->z - 1.f};
            }
            char line[200];
            std::snprintf(line, sizeof line, "put down entity=%llu %s: %.1f m beside, %.1f m lower", (unsigned long long)l.entity,
                          l.placed ? "on the ground" : powers.flying() ? "in the air" : "no free place, it stays over the player", std::hypot(l.to.x - from->x, l.to.y - from->y), from->z - l.to.z);
            say(line);
        }
        if (lowers_.size() >= maxActs) { solid(lowers_.front().body); lowers_.erase(lowers_.begin()); }
        lowers_.push_back(l);
    }
    void stepLowers(NpcHost &npcs, StrongCars &cars, ULONGLONG now) {
        for (auto it = lowers_.begin(); it != lowers_.end();) {
            Lower &l = *it;
            const ULONGLONG gone = now - l.began;
            if (!exists(l.body) || (l.down && gone > apartMs)) { it = lowers_.erase(it); continue; }
            if (!l.down) {
                bool there = false;
                if (l.mine) {
                    if (l.car) cars.carried(l.entity, now + 200);
                    else npcs.knocked(l.entity, now + 400);
                    const auto p = power::putPath(float(gone) / float(power::lowerMs));
                    if (usable(kSetCoords))
                        vh::invoke<void>(kSetCoords, l.body, Vector3{l.from.x + (l.to.x - l.from.x) * p.flat, l.from.y + (l.to.y - l.from.y) * p.flat, l.from.z + (l.to.z - l.from.z) * p.down},
                                         FALSE, FALSE, FALSE, -1.f);
                    there = gone >= power::lowerMs || !usable(kSetCoords) || !worked(kSetCoords, "SET_ENTITY_COORDS_NO_OFFSET");
                    velocity(l.body, {});
                } else {  // another game brings it down: solid here when its samples have it down
                    const auto is = coords(l.body);
                    there = gone > 1200 || (is && is->z < l.from.z - 1.f);
                }
                if (there) {
                    Entity e = l.body;
                    solid(e);
                    if (l.mine && l.car) {
                        ENTITY::SET_ENTITY_DYNAMIC(l.body, TRUE);
                        (void)returned();
                        PHYSICS::ACTIVATE_PHYSICS(l.body);
                        (void)returned();
                    }
                    l.down = true, l.downAt = now;
                }
            }
            if (usable(kNoTouch) && exists(l.under)) {
                vh::invoke<void>(kNoTouch, l.under, l.body, TRUE);
                (void)worked(kNoTouch, "SET_ENTITY_NO_COLLISION_ENTITY");
            }
            // Whatever the body still does to its holder does not hurt them. No longer than it needs: it is no shield.
            if (l.local && (!l.down || now - l.downAt < (l.placed ? 400u : l.thrown ? 700u : 1500u))) powerGate.protectUntil = std::max<uint64_t>(powerGate.protectUntil, now + 100);
            ++it;
        }
    }

    // ---- the arm of a punch ---------------------------------------------------------------------------------------------
    // The game's own swing shows only for a real click with empty hands, and only on that player's screen.
    struct Swing {
        Ped ped{};
        anim::ClipPlayer<ScriptedAnimNatives> clip;
        ULONGLONG due{}, playing{};
        bool began{}, asIs{};    ///< asIs: the game may be swinging by itself
    };
    std::map<uint64_t, Swing> swings_;  ///< by player entity; 0: the local player
    bool punchHeld_{};
    static anim::Clip punchArm(const std::optional<anim::Clip> &other) {
        anim::Clip c = InteractClips<ScriptedAnimNatives>::reach(false);  // seen in game: the right arm goes out
        c.rate = 2.2f, c.startPhase = .1f;
        if (other) c.dict = other->dict, c.clip = other->clip, c.rate = other->rate, c.startPhase = other->startPhase;
        c.blendIn = .06f, c.blendOut = .2f;
        return c;
    }
    void swing(uint64_t who, const Ped &ped, bool asIs, ULONGLONG now) {
        if (swings_.size() >= maxActs && !swings_.contains(who)) return;
        Swing &s = swings_[who];
        if (s.clip.busy()) s.clip.stop(clips_, s.ped);
        s.ped = ped, s.asIs = asIs, s.began = false, s.playing = 0;
        s.due = now + (asIs ? 60 : 0);
    }
    void stepSwings(const RemoteReservations &remotes, const PowersHost &powers, ULONGLONG now) {
        for (auto it = swings_.begin(); it != swings_.end();) {
            Swing &s = it->second;
            Ped ped{};
            const bool there = pedOf(it->first, remotes, ped) && ped == s.ped;
            bool done = !there;
            anim::Step step = anim::Step::none;
            if (there && !s.began && now >= s.due) {
                s.began = true;
                if (s.asIs && yes(PED::IS_PED_IN_MELEE_COMBAT(ped)) && returned()) {
                    say("punch arm: the game's own swing");
                    done = true;
                } else step = s.clip.begin(clips_, ped, punchArm(powers.punchClip()), now);
            } else if (there && s.began) step = s.clip.step(clips_, ped, now);
            if (step == anim::Step::started) s.playing = now;
            if (step != anim::Step::none && !(step == anim::Step::ended)) {
                char line[160];
                std::snprintf(line, sizeof line, "punch arm of %s: %s after %llu ms", it->first ? "another player" : "this player", anim::nameOf(step), (unsigned long long)(now - s.due));
                say(line);
            }
            done = done || (s.began && (!s.clip.busy() || (s.playing ? now - s.playing >= 650 : now - s.due >= 1500)));
            if (done) {
                s.clip.stop(clips_, there ? ped : Ped{});
                it = swings_.erase(it);
            } else ++it;
        }
    }
    void blow(const Vector3 &at, float strength, bool ring, const std::optional<Vector3> &me) {
        const float d = me ? std::hypot(at.x - me->x, at.y - me->y, at.z - me->z) : 1e9f;
        if (d > viewFx) return;
        if (ring && usable(kPtfxLoaded) && usable(kUsePtfx) && usable(kFxOnceAt)) {
            const BOOL loaded = vh::invoke<BOOL>(kPtfxLoaded, kCore);
            if (worked(kPtfxLoaded, "HAS_NAMED_PTFX_ASSET_LOADED") && yes(loaded)) {
                vh::invoke<void>(kUsePtfx, kCore);
                if (worked(kUsePtfx, "USE_PARTICLE_FX_ASSET")) {
                    (void)vh::invoke<int>(kFxOnceAt, int(slamFx_), Vector3{at.x, at.y, at.z - .9f}, Vector3{}, slamScale_, FALSE, FALSE, FALSE, FALSE, 0);
                    (void)worked(kFxOnceAt, "the slam particle");
                }
            }
        }
        const float jolt = strength * (1.f - d / viewFx);
        if (jolt > .02f && usable(kShake)) {
            vh::invoke<void>(kShake, Hash(anim::joaat("JOLT_SHAKE")), jolt);
            (void)worked(kShake, "SHAKE_GAMEPLAY_CAM");
        }
    }
    uint32_t slamFx_{anim::joaat("exp_air_grenade")};  // seen in game (robbery_world_host.inl); a dust ring would suit better
    float slamScale_{.6f};

    // ---- what stands near ------------------------------------------------------------------------------------------------
    struct Box { float lo[3]{-1.f, -2.4f, -.7f}, hi[3]{1.f, 2.4f, .9f}; };  // an ordinary car, when the game does not say
    std::map<uint64_t, Box> boxes_;
    const Box &boxOf(uint64_t model) {
        const auto [it, fresh] = boxes_.try_emplace(model);
        if (!fresh || !model || !usable(kModelBox)) return it->second;
        alignas(16) float lo[8] = {}, hi[8] = {};
        vh::invoke<void>(kModelBox, model, reinterpret_cast<Any>(lo), reinterpret_cast<Any>(hi));
        if (!worked(kModelBox, "GET_MODEL_DIMENSIONS")) return it->second;
        for (int i = 0; i < 3; ++i)
            if (!std::isfinite(lo[i]) || !std::isfinite(hi[i]) || !(hi[i] > lo[i]) || hi[i] - lo[i] > 30.f) return it->second;
        for (int i = 0; i < 3; ++i) it->second.lo[i] = lo[i], it->second.hi[i] = hi[i];
        return it->second;
    }
    struct Near {
        uint64_t entity{};
        bool car{};
        power::LiftSight sight;
        float bearing{};        ///< toward it, radians as the game's headings
        std::string why;        ///< why it cannot be taken up; "" when it can
        float rank{};
    };
    struct Survey { std::vector<Near> all; unsigned people{}, street{}, players{}; };
    /// Everybody and every car within 15 m, how far its nearest side is and how far that is off the camera and the body.
    Survey survey(const Vector3 &at, float camera, float facing, NpcHost &npcs, StrongCars &cars) {
        Survey out;
        const auto add = [&](uint64_t entity, const Entity &e, bool car, uint64_t model, const char *cannot) {
            Near n;
            n.entity = entity, n.car = car;
            const auto p = *cannot && !e.valid() ? std::nullopt : coords(e);
            if (!p) {
                n.sight.distance = 1e6f, n.why = *cannot ? cannot : "it has no place";
                out.all.push_back(std::move(n));
                return;
            }
            float dx = p->x - at.x, dy = p->y - at.y;
            const float middle = std::hypot(dx, dy);
            if (middle > 15.f) return;
            const auto off = [](float x, float y, float yaw) { return std::abs(std::remainder(std::atan2(-x, y) - yaw, 2.f * std::numbers::pi_v<float>)) * 180.f / std::numbers::pi_v<float>; };
            n.sight = {std::max(0.f, middle - .3f), off(dx, dy, camera), off(dx, dy, facing), p->z - at.z};
            if (car && usable(kToLocal)) {
                const Vector3 in = vh::invoke<Vector3>(kToLocal, e, at);
                const bool ok = worked(kToLocal, "GET_OFFSET_FROM_ENTITY_GIVEN_WORLD_COORDS") && std::isfinite(in.x) && std::isfinite(in.y) && std::isfinite(in.z);
                const float h = ENTITY::GET_ENTITY_HEADING(e);
                if (ok && returned() && std::isfinite(h)) {
                    const Box &b = boxOf(model);
                    const float cx = std::clamp(in.x, b.lo[0], b.hi[0]) - in.x, cy = std::clamp(in.y, b.lo[1], b.hi[1]) - in.y, cz = std::clamp(in.z, b.lo[2], b.hi[2]) - in.z;
                    n.sight.distance = std::hypot(cx, cy, std::max(0.f, std::abs(cz) - 1.f));
                    const float wx = cx * std::cos(h) - cy * std::sin(h), wy = cx * std::sin(h) + cy * std::cos(h);
                    if (!*cannot && std::hypot(cx, cy) <= .05f && in.z > b.hi[2] + .5f) cannot = "the player stands on it";
                    if (std::hypot(cx, cy) > .05f) {  // the side nearest to the player, or the middle: whichever is looked at more
                        n.sight.camera = std::min(n.sight.camera, off(wx, wy, camera));
                        n.sight.facing = std::min(n.sight.facing, off(wx, wy, facing));
                    }
                }
            }
            n.bearing = std::atan2(-dx, dy);
            n.why = cannot;
            const char *why = "";
            if (const auto r = power::liftRank(n.sight, why); n.why.empty() && r) n.rank = *r;
            else if (n.why.empty()) n.why = why;
            out.all.push_back(std::move(n));
        };
        npcs.forEachStanding([&](uint64_t entity, const Ped &p) { ++out.people, add(entity, p, false, 0, ""); });
        cars.street.forEachStanding([&](uint64_t entity, const Vehicle &v, uint64_t model, const char *why) { ++out.street, add(entity, v, true, model, why); });
        cars.players.forEachStanding([&](uint64_t entity, const Vehicle &v, uint64_t model, const char *why) { ++out.players, add(entity, v, true, model, why); });
        return out;
    }
    static std::string describe(const Near &n) {
        char s[200];
        if (n.sight.distance > 1e5f) std::snprintf(s, sizeof s, "%s %llu", n.car ? "car" : "person", (unsigned long long)n.entity);
        else std::snprintf(s, sizeof s, "%s %llu at %.1f m, camera %.0f deg, body %.0f deg, height %.1f", n.car ? "car" : "person", (unsigned long long)n.entity, n.sight.distance,
                           n.sight.camera, n.sight.facing, n.sight.height);
        return s + (n.why.empty() ? std::string() : ": " + n.why);
    }

    // ---- the local player's keys ----------------------------------------------------------------------------------------
    ULONGLONG saidTyping_{}, saidVehicle_{};
    /// Every press that does nothing says why. `hint`: for the player, where it is a rule and not plain to see.
    static void refuse(const char *key, const std::string &why, PowersHost &powers, ULONGLONG now, const std::string &hint = {}) {
        say(std::string(key) + " refused: " + why);
        if (!hint.empty()) powers.hint(hint, now);
    }
    static std::string secondsLeft(ULONGLONG since, ULONGLONG cooldown, ULONGLONG now) { return std::to_string((since + cooldown - now + 999) / 1000) + " s"; }
    ULONGLONG punchAt_{}, slamAt_{}, liftAt_{}, hurlAt_{}, poseAt_{};
    uint32_t liftAsk_{};
    bool diving_{};
    /// With any power: it only shows.
    void poseKey(const CharacterCapture &capture, PowersHost &powers, const PowerBlock &block, ULONGLONG now) {
        const bool asked = powers.takePoseAsked(), key = powerKeys.key[larp_input::PowerKeys::pose].pressed(now) && !block;
        if ((!key && !(asked && !block.dark)) || now - poseAt_ < power::poseCooldownMs) return;
        const auto mine = acts_.find(0);
        const auto is = [](BOOL v) { return yes(v) && returned(); };
        const Ped ped = capture.last;
        const char *cannot = powerGate.local ? "in the air" : mine != acts_.end() ? "the hands are busy" : is(ENTITY::IS_ENTITY_DEAD(ped)) ? "dead" :
                             is(PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE)) ? "in a vehicle" : is(PED::IS_PED_RAGDOLL(ped)) ? "knocked over" :
                             is(PED::IS_PED_SWIMMING(ped)) ? "swimming" : nullptr;
        if (cannot) { refuse("K", cannot, powers, now); return; }
        const auto at = coords(ped);
        const float heading = ENTITY::GET_ENTITY_HEADING(ped);
        if (!at || !returned() || !std::isfinite(heading)) return;
        poseAt_ = now;
        powers.begins(power::Act::pose, 0);
        ask(power::Move::pose, *at, heading, 0, now);
    }
    void keys(const CharacterCapture &capture, PowersHost &powers, NpcHost &npcs, StrongCars &cars, const PowerBlock &block, ULONGLONG now) {
        using larp_input::PowerKeys;
        bool mouse = powerKeys.key[PowerKeys::mouse].pressed(now), slam = powerKeys.key[PowerKeys::slam].pressed(now), lift = powerKeys.key[PowerKeys::lift].pressed(now);
        const char *const key = slam ? "X" : "Z";
        if (block) {
            if ((slam || lift) && (!block.typing || now - saidTyping_ > 10000)) {
                if (block.typing) saidTyping_ = now;
                refuse(key, block.by ? block.by : "the screen is dark", powers, now);
            }
            mouse = slam = lift = false;
        }
        auto test = powers.takeMoveAsked();  // the test file, never in a release build
        if (test != power::Move::none && block.dark) say(std::string("test file: ") + nameOf(test) + ": not now, the screen is dark"), test = power::Move::none;
        if (test != power::Move::none) {
            say(std::string("test file: ") + nameOf(test));
            slam = slam || test == power::Move::slam || test == power::Move::drop;
            mouse = mouse || test == power::Move::punch || test == power::Move::hurl;
            lift = lift || test == power::Move::lift;
        }
        Vec3f landed{};
        const bool diveDone = powers.diveLanded(landed);
        if (!mouse && !slam && !lift && !diveDone && !diving_) return;
        const Ped ped = PLAYER::PLAYER_PED_ID();
        const bool pressed = slam || lift;
        if (!returned() || !(ped == capture.last)) {
            if (pressed) refuse(key, "the player's body is changing", powers, now);
            return;
        }
        const auto is = [](BOOL v) { return yes(v) && returned(); };
        const bool vehicle = is(PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE));
        const char *cannot = is(ENTITY::IS_ENTITY_DEAD(ped)) ? "dead" : vehicle ? "in a vehicle, or not yet out of it" : is(PED::IS_PED_RAGDOLL(ped)) ? "knocked over" :
                             is(PED::IS_PED_SWIMMING(ped)) ? "swimming" : is(PED::IS_PED_CLIMBING(ped)) ? "climbing" : nullptr;
        if (cannot) {
            diving_ = false;
            if (pressed && (!vehicle || now - saidVehicle_ > 3000)) {  // a driver may use the key for something else
                if (vehicle) saidVehicle_ = now;
                refuse(key, cannot, powers, now, is(PED::IS_PED_SWIMMING(ped)) ? "Not in the water" : "");
            }
            return;
        }
        const auto at = coords(ped);
        const float heading = ENTITY::GET_ENTITY_HEADING(ped);
        if (!at || !returned() || !std::isfinite(heading)) {
            if (pressed) refuse(key, "the game gave no place", powers, now);
            return;
        }
        float yaw = heading, pitch = 0;
        const Vector3 cam = CAM::GET_GAMEPLAY_CAM_ROT(2);
        if (returned() && std::isfinite(cam.x) && std::isfinite(cam.z)) yaw = cam.z, pitch = cam.x;
        if (diving_ && diveDone) {
            diving_ = false;
            slamAt_ = now;
            ask(power::Move::slam, {landed.x, landed.y, landed.z}, heading, 0, now, power::fromAir);
            return;
        }
        if (diving_ && !powers.flying()) diving_ = false;
        const auto mineIt = acts_.find(0);
        const bool holds = mineIt != acts_.end() && mineIt->second.holds;
        if (holds) {
            if (slam) ask(power::Move::drop, *at, yaw, 0, now);
            else if ((mouse || lift) && test != power::Move::punch && test != power::Move::lift) {
                if (now - hurlAt_ < 1000) return;  // the arms are on their way
                hurlAt_ = now;
                const auto *m = powers.motion(0);
                if (m && m->act == power::Act::hold) powers.begins(power::Act::hurl, float(power::hurlWindupMs(m->held == power::Held::car ? power::BodyKind::car : power::BodyKind::person)) / 1000.f);
                ask(power::Move::hurl, *at, yaw, pitch, now);
            }
            return;
        }
        if (powers.flying()) {
            if (slam && !diving_ && now - slamAt_ < power::slamCooldownMs) refuse(key, "too soon after the last slam", powers, now, "Slam again in " + secondsLeft(slamAt_, power::slamCooldownMs, now));
            else if (slam && !diving_ && !(diving_ = powers.dive())) refuse(key, "no dive from here", powers, now);
            else if (lift) refuse(key, "in flight", powers, now, "Land first, then lift");
            return;
        }
        if (powerGate.local) {
            if (pressed) refuse(key, "in a jump", powers, now);
            return;
        }
        if (test == power::Move::drop) {
            say("it holds nothing");
        } else if (slam && now - slamAt_ >= power::slamCooldownMs) {
            slamAt_ = now;
            Act &a = acts_[0];
            raise(a, ped, now);  // at once; the server's word brings the blow
            a.until = now + power::slamWindupMs + 400;
            powers.begins(power::Act::slam, float(power::slamWindupMs) / 1000.f);
            ask(power::Move::slam, *at, heading, 0, now);
        } else if (slam) {
            refuse(key, "too soon after the last slam", powers, now, "Slam again in " + secondsLeft(slamAt_, power::slamCooldownMs, now));
        } else if (test == power::Move::hurl) {
            say("it holds nothing");
        } else if (mouse && now - punchAt_ >= power::punchCooldownMs) {
            const bool armed = is(WEAPON::IS_PED_ARMED(ped, 7));
            const int index = PLAYER::GET_PLAYER_INDEX();
            if (test == power::Move::punch || (!armed && !(returned() && is(PLAYER::IS_PLAYER_FREE_AIMING(index))))) {
                punchAt_ = now;
                float toward = heading;
                if (test == power::Move::punch) {  // at the nearest, wherever the player looks
                    const auto s = survey(*at, yaw, heading, npcs, cars);
                    const auto n = std::min_element(s.all.begin(), s.all.end(), [](const Near &l, const Near &r) { return l.sight.distance < r.sight.distance; });
                    if (n != s.all.end()) toward = n->bearing, say("punch at the nearest: " + describe(*n));
                }
                powers.begins(power::Act::punch, float(power::punchContactMs) / 1000.f);
                ask(power::Move::punch, *at, toward, 0, now);
                if (!powers.bones(0)) swing(0, ped, test != power::Move::punch, now);
            }
        } else if (lift && now - liftAt_ < power::liftCooldownMs) {
            refuse(key, "too soon after the last lift", powers, now, "Lift again in " + secondsLeft(liftAt_, power::liftCooldownMs, now));
        } else if (lift) {
            liftAt_ = now;
            auto s = survey(*at, yaw, heading, npcs, cars);
            if (test == power::Move::lift)
                for (auto &n : s.all) {
                    const char *why = "";
                    if (const auto r = power::liftRank({n.sight.distance, 0, 0, n.sight.height}, why); r && n.sight.distance < 1e5f && n.why.find("looks at it") != std::string::npos) n.rank = *r, n.why.clear();
                }
            const Near *best = nullptr, *nearest = nullptr;
            for (const auto &n : s.all) {
                if (n.why.empty() && (!best || n.rank < best->rank)) best = &n;
                if (!nearest || n.sight.distance < nearest->sight.distance) nearest = &n;
            }
            if (best) {
                say("lift: " + describe(*best));
                liftAsk_ = ask(power::Move::lift, *at, yaw, pitch, now, 0, best->entity);
            } else {
                say("nothing to lift here: " + std::to_string(s.people) + " people, " + std::to_string(s.street) + " street cars, " + std::to_string(s.players) + " players' cars" +
                    (nearest ? "; nearest " + describe(*nearest) : std::string()));
                powers.hint("Nothing to lift in reach", now);
            }
        }
    }

    // ---- what the server told -------------------------------------------------------------------------------------------
    void heard(const PowerMoveEvent &e, const RemoteReservations &remotes, NpcHost &npcs, StrongCars &cars, PowersHost &powers, const std::optional<Vector3> &me, ULONGLONG now) {
        const auto move = power::Move(e.move);
        const uint64_t who = e.mine ? 0 : e.actor;
        const bool fresh = now >= e.received && now - e.received < lateMs;
        char line[200];
        if (e.type == PowerMoveEvent::refused) {
            std::snprintf(line, sizeof line, "refused ask=%u", e.ask);
            say(line);
            if (liftAsk_ && e.ask == liftAsk_) powers.hint("That can't be lifted now", now);
            return;
        }
        if (e.type == PowerMoveEvent::begun) {
            Ped ped{};
            const bool there = pedOf(who, remotes, ped);
            if (constexpr power::Act what[] = {power::Act::none, power::Act::punch, power::Act::slam, power::Act::lift, power::Act::hurl, power::Act::drop, power::Act::none, power::Act::pose};
                there && fresh && e.move < std::size(what) && what[e.move] != power::Act::none)
                powers.act(who, what[e.move], float(now - e.received) / 1000.f, float(e.inMs) / 1000.f);
            if (move == power::Move::drop) {
                if (e.mine && (e.flags & power::timeUp)) powers.hint("Held for " + std::to_string(power::holdMs / 1000) + " s: put down", now);
                letGo(who, false, npcs, cars, powers, now);
            } else if (move == power::Move::punch) {
                if (!e.mine && there && fresh && !powers.bones(who)) swing(who, ped, false, now);
            } else if (move == power::Move::lift) {
                Act &a = acts_[who];
                a.target = e.target;
                a.liftedAt = e.received;
                a.liftMs = std::max(e.inMs, 200u);
                a.from.reset();
                a.limpAt = 0;
                a.up = 1.5f;
                a.warned = false;
                a.holds = true;
                a.until = 0;
                if (there) raise(a, ped, now);
            } else if (move == power::Move::slam && there && fresh && !(e.flags & power::fromAir)) {
                Act &a = acts_[who];
                raise(a, ped, now);
                a.until = e.received + e.inMs + 150;
            }
            if (move != power::Move::punch || e.mine) {
                std::snprintf(line, sizeof line, "move id=%llu %s by=%llu in_ms=%u target=%llu", (unsigned long long)e.id, nameOf(move), (unsigned long long)e.actor, e.inMs,
                              (unsigned long long)e.target);
                say(line);
            }
            return;
        }
        if (move == power::Move::beam) {  // heat vision (power_beam_host.inl): nothing flies
            for (unsigned i = 0; i < e.count && i < e.hits.size(); ++i) {
                const auto &h = e.hits[i];
                if (h.kind == uint8_t(power::BodyKind::car)) burns_.push_back({h.entity, e.received + h.ms, false});
                else if (h.kind == uint8_t(power::BodyKind::person) && h.mine && h.damage) burnt_.push_back({h.entity, int(h.damage), e.actor});
            }
            return;
        }
        if (move == power::Move::hurl && e.id) {
            letGo(who, true, npcs, cars, powers, now);
        }
        else if (const auto it = acts_.find(who); it != acts_.end() && move == power::Move::slam) it->second.until = now + 120;
        const bool blast = move == power::Move::blast;  // a rocket: its fire and its jolt are hover_host.inl's
        if (blast) for (unsigned i = 0; i < e.count && i < e.hits.size(); ++i) scorched(e.hits[i], e.received, cars);
        if (blast) {}
        else if (fresh && move == power::Move::slam) blow({e.x, e.y, e.z}, (e.flags & power::fromAir) ? 1.2f : .8f, true, me);
        else if (fresh && e.count) blow({e.x, e.y, e.z}, .25f, false, me);
        for (unsigned i = 0; i < e.count && i < e.hits.size(); ++i) {
            const auto &h = e.hits[i];
            Push p;
            p.entity = h.entity;
            p.kind = power::BodyKind(h.kind);
            p.mine = h.mine != 0;
            p.self = p.kind == power::BodyKind::player;
            p.v = {h.vx, h.vy, h.vz};
            p.ms = h.ms;
            p.damage = h.damage;
            p.attacker = e.actor;
            p.told = e.received;
            if (p.kind == power::BodyKind::car && !p.mine) { tumbles_.emplace_back(h.entity, now + tumbleMs); continue; }
            if (p.self && !p.mine) continue;  // that player's own game throws it; its posture and its path come from there
            if (!p.mine && !fresh) continue;
            std::erase_if(pushes_, [&](const Push &o) { return o.entity == p.entity; });
            if (pushes_.size() < maxPushes) pushes_.push_back(p);
        }
        std::snprintf(line, sizeof line, "impact id=%llu %s by=%llu hits=%u at %.1f %.1f %.1f", (unsigned long long)e.id, nameOf(move), (unsigned long long)e.actor,
                      unsigned(e.count), e.x, e.y, e.z);
        say(line);
    }
    static const char *nameOf(power::Move m) {
        constexpr const char *names[] = {"none", "punch", "slam", "lift", "throw", "drop", "heat vision", "pose", "blast"};
        return uint8_t(m) <= power::lastMove ? names[uint8_t(m)] : "?";
    }
    std::vector<std::pair<uint64_t, ULONGLONG>> tumbles_;
    struct Burnt { uint64_t entity{}; int damage{}; uint64_t by{}; };
    std::vector<Burnt> burnt_;                          ///< people this game runs, in somebody's heat vision
  public:
    struct Burns { uint64_t entity{}; ULONGLONG until{}; bool person{}; };  ///< for PowerBeamHost

  private:
    std::vector<Burns> burns_;
    /// What a blast leaves on a body, the same in every game: fire for as long as the server said, and a car's engine loses
    /// what the server said on every copy of it. Never so much that the game sets off an explosion of its own.
    void scorched(const PowerMoveHit &h, ULONGLONG received, StrongCars &cars) {
        const bool person = h.kind == uint8_t(power::BodyKind::person);
        power::MoveHit hit;
        hit.kind = power::BodyKind(h.kind), hit.ms = h.ms;
        if (const auto ms = power::blastBurns(hit)) burns_.push_back({h.entity, received + ms, person});
        Vehicle car{};
        if (h.kind != uint8_t(power::BodyKind::car) || !h.damage || !cars.shownCar(h.entity, car)) return;
        const auto health = vehiclelook::readValue(car, vehiclelook::engineNumber);
        if (health && *health > power::blastEngineLeft)
            vehiclelook::setNumber(car, vehiclelook::engineNumber, std::max(power::blastEngineLeft, *health - float(h.damage)));
    }
    void letGo(uint64_t who, bool thrown, NpcHost &npcs, StrongCars &cars, PowersHost &powers, ULONGLONG now) {
        const auto it = acts_.find(who);
        if (it == acts_.end()) return;
        release(who, it->second, thrown, npcs, cars, powers, now);
        it->second.clip.stop(clips_, it->second.ped);
        acts_.erase(it);
    }
    void clear(NpcHost &npcs, StrongCars &cars, PowersHost &powers, ULONGLONG now) {
        for (auto &[who, a] : acts_) release(who, a, false, npcs, cars, powers, now), a.clip.stop(clips_, Ped{});
        acts_.clear();
        for (auto &[who, s] : swings_) s.clip.stop(clips_, Ped{});
        swings_.clear();
        pushes_.clear();
        tumbles_.clear();
        diving_ = false;
    }

  public:
    /// What that player holds up: its middle and half its length. For the light round it (hex_host.inl).
    std::optional<std::pair<Vector3, float>> lifted(uint64_t who) const {
        const auto it = acts_.find(who);
        if (it == acts_.end() || !it->second.ghost.valid()) return std::nullopt;
        const auto at = coords(it->second.ghost);
        return at ? std::optional(std::pair(*at, it->second.under > .25f ? 2.f : .8f)) : std::nullopt;
    }
    /// A bolt met this body: pushed and hurt like one of our blows, only by the game that runs it.
    void struck(const HexHit &h, uint64_t by, ULONGLONG now, StrongCars &cars) {
        if (!h.mine) return;
        Push p;
        p.entity = h.entity, p.kind = power::BodyKind(h.kind), p.mine = true, p.self = p.kind == power::BodyKind::player;
        p.v = {h.vx, h.vy, h.vz}, p.ms = h.ms, p.damage = h.damage, p.attacker = by, p.told = now;
        if (p.kind == power::BodyKind::car) {
            Vehicle car{};
            if (!cars.ownedCar(h.entity, car)) return;
            const auto health = h.damage ? vehiclelook::readValue(car, vehiclelook::engineNumber) : std::nullopt;
            if (health && *health > power::blastEngineLeft)  // never so much that the game sets off an explosion of its own
                vehiclelook::setNumber(car, vehiclelook::engineNumber, std::max(power::blastEngineLeft, *health - float(h.damage)));
            cars.tumbling(h.entity, now + tumbleMs);
        } else if (!h.ms) {  // it keeps standing
            if (!p.self && h.damage) burnt_.push_back({h.entity, int(h.damage), by});
            return;
        }
        std::erase_if(pushes_, [&](const Push &o) { return o.entity == p.entity; });
        if (pushes_.size() < maxPushes) pushes_.push_back(p);
    }
    std::vector<Burns> takeBurns() { return std::exchange(burns_, {}); }
    /// Every frame, after PowersHost::frame. True: call again next frame.
    bool frame(const CharacterCapture &capture, RemoteReservations &remotes, NpcHost &npcs, StrongCars &cars, PowersHost &powers, const PowerBlock &block) {
        const auto now = GetTickCount64();
        const auto pid = GetCurrentProcessId();
        const auto *grant = powers.granted();  // nothing at all on a server without powers
        if (!grant || !capture.available || !in_.available(pid)) {
            if (!acts_.empty() || !pushes_.empty() || !swings_.empty()) clear(npcs, cars, powers, now);
            stepLowers(npcs, cars, now);
            return !lowers_.empty();
        }
        if (!outTried_) outTried_ = true, outOpen_ = out_.open(pid, true);
        if (!armsHeld_ && !armsOff_) armsHeld_ = clips_.request(armsUp().dict), armsOff_ = !armsHeld_;  // loaded before the first slam
        if (!punchHeld_) punchHeld_ = true, (void)clips_.request(punchArm({}).dict);
        const uint32_t before = asks_.last;
        const bool begins = asks_.epoch != capture.record.epoch;
        asks_.epoch = capture.record.epoch;
        const auto me = coords(capture.last);
        if (in_.read(pid, r_) && r_.layout == sizeof(PowerMovesV1) && r_.epoch == capture.record.epoch)
            reader_.read(r_, r_.events, [&](const PowerMoveEvent &e) { heard(e, remotes, npcs, cars, powers, me, now); });
        for (const auto &b : burnt_) npcs.hurt(b.entity, b.damage, b.by, now);
        burnt_.clear();
        if ((grant->powers & power::strength) && permittedNow()) keys(capture, powers, npcs, cars, block, now);
        if (grant->powers && permittedNow()) poseKey(capture, powers, block, now);
        // Who holds something is a state of that player (a late joiner is told it too), what it holds only an event.
        for (uint32_t i = 0; i < grant->count; ++i) {
            const auto &slot = grant->slots[i];
            if (!(slot.active & PowerState::holding)) continue;
            Act &a = acts_[slot.entity];
            a.holds = true;
            a.until = 0;
            if (!a.liftedAt) a.liftedAt = now;
        }
        for (auto it = acts_.begin(); it != acts_.end();) {
            Act &a = it->second;
            Ped ped{};
            const bool there = pedOf(it->first, remotes, ped);
            const auto *slot = it->first ? grant->find(it->first) : nullptr;
            // Its end was missed (it left, or this game was away): the state is the last word, a moment after the event.
            if (a.holds && it->first && now - a.liftedAt > 2500 && (!slot || !(slot->active & PowerState::holding))) a.until = 1;
            if ((a.until && now >= a.until) || (!there && !it->first)) {
                release(it->first, a, false, npcs, cars, powers, now);
                a.clip.stop(clips_, there ? ped : Ped{});
                it = acts_.erase(it);
                continue;
            }
            if (there) {
                raise(a, ped, now);
                if (a.clip.busy()) judge(a.clip.step(clips_, ped, now));
                if (a.holds) (void)carry(a, it->first, ped, npcs, cars, powers, now);
            }
            ++it;
        }
        const auto mine = acts_.find(0);
        if (mine != acts_.end() && mine->second.holds && !mine->second.warned && now - mine->second.liftedAt >= power::holdMs - power::holdWarnMs) {
            mine->second.warned = true;
            powers.hint(std::to_string(power::holdWarnMs / 1000) + " s left: Z throws, X puts down", now);
        }
        stepLowers(npcs, cars, now);
        stepSwings(remotes, powers, now);
        powers.setHolding(mine != acts_.end() && mine->second.holds, now);
        for (std::size_t i = 0; i < pushes_.size();) {
            if (push(pushes_[i], npcs, cars, now)) ++i;
            else pushes_.erase(pushes_.begin() + std::ptrdiff_t(i));
        }
        for (const auto &[entity, until] : tumbles_) cars.tumbling(entity, until);
        std::erase_if(tumbles_, [&](const auto &t) { return now >= t.second; });
        if (outOpen_ && (begins || asks_.last != before)) out_.transfer(asks_, true);
        return !acts_.empty() || !pushes_.empty() || !lowers_.empty() || !swings_.empty() || (grant->powers & power::strength) != 0;
    }
};
