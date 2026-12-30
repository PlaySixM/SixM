// Powers, the game side (shared/power_state.hpp has the state, power_records.hpp the channels, power_flight.hpp the flyer's
// movement, docs/developers/POWERS.md the whole). Included by vicehook_callback.cpp on the ViceHook script fiber.
//   * the local player: keys -> PowerPilot -> the player's coordinates every frame. Only with the server's grant; when that
//     goes in the air the player is brought down, never dropped.
//   * other players: a flying or super-jumping replica stands on its replicated path every frame, turned by the same pose
//     function as in the flyer's own game. begin() runs before RemoteReservations::frame, which leaves those replicas alone.
// Every native that does not return is off for the session with one "SixM powers:" line; the movement goes on without it.
//
// IN-GAME CHECK, test builds only (CMake option SIXM_ANIM_TEST), with Larp\mods\sixm-power-test.txt (read once a second):
//   pose flight | pose skydive | pose none | pose clip <dict> <clip>   the body's animation (default: flight, by the speed)
//   arms 1                                                              arms ahead at high speed (never seen playing over the dive)
//   tilt <degrees>                                                      added to the body's pitch
//   air <dict> <clip> | land <dict> <clip>                              another clip for the held pose | one played on landing
//   camera game | jump | always                                         when the camera is ours: never, in a jump, also in flight (default)
//   do=takeoff | do=land | do=jump | do=beam                            once, when the file changes: as the player's keys would
//   do=lift | do=hurl | do=drop | do=punch | do=slam                    the same, for the nearest body, wherever the camera looks
//   bones 0 | 1 | cut                                                   no bone poses: clips and rotation; poses again; gone at once, then again
//   do=pose                                                             stands like a hero, as K would
//   punch <dict> <clip> [<rate> [<start 0..1>]]                         another clip for the arm of a punch (power_moves_host.inl)
//   fx <effect> [scale] [seconds] [count] [radius]                      once: an effect of `core` on the body, or (count 1-16) in a ring round the feet
//   jolt <0-2>                                                          once: JOLT_SHAKE
class PowersHost {
    static constexpr uint64_t kSetCoords = 0x53E25C7ADC65CCAEull;   // SET_ENTITY_COORDS_NO_OFFSET(E, Vector3, BOOL, BOOL, BOOL, float)
    static constexpr uint64_t kSetVelocity = 0x91692E90E3664484ull; // SET_ENTITY_VELOCITY(E, Vector3)
    static constexpr uint64_t kSetRotation = 0x0121BBE16337CEB2ull; // SET_ENTITY_ROTATION(E, Vector3, int, BOOL), radians
    static constexpr uint64_t kIsJumping = 0xFF5F4068312543A6ull;   // IS_PED_JUMPING
    static constexpr uint64_t kIsFalling = 0x0E3B205C046D5EFDull;   // IS_PED_FALLING
    static constexpr uint64_t kCanRagdoll = 0xA95AB1D54ED7C88Full;  // SET_PED_CAN_RAGDOLL(Ped, BOOL)
    static constexpr uint64_t kSkyDive = 0x1AC94F5F9FE8C930ull;     // TASK_SKY_DIVE(Ped, BOOL)
    static constexpr uint64_t kClearNow = 0x834CDF67555CB075ull;    // CLEAR_PED_TASKS_IMMEDIATELY(E, BOOL, BOOL)
    static constexpr uint64_t kInAir = 0xB68DFF497791C813ull;       // IS_ENTITY_IN_AIR
    static constexpr uint64_t kProbe = 0xAEF704E212175383ull;       // GET_SHAPE_TEST_RESULT
    static constexpr uint64_t kPtfxLoaded = 0x6EC70A299A448D0Dull;  // HAS_NAMED_PTFX_ASSET_LOADED(Hash)
    static constexpr uint64_t kUsePtfx = 0x3DCB22ED5EF24F80ull;     // USE_PARTICLE_FX_ASSET(Hash)
    static constexpr uint64_t kLoopOn = 0x5841BD5608DDAE5Full;      // looped particle on an entity
    static constexpr uint64_t kStopLoop = 0xF774ECC4DD68F0C5ull;    // STOP_PARTICLE_FX_LOOPED(int, BOOL)
    static constexpr uint32_t kCore = 0xC27BFEA1u;                  // the particle asset that is always loaded
    static constexpr unsigned maxTrails = 12;                       // per viewer, their own included
    static constexpr ULONGLONG publishMs = 50, holdMs = 120;
    static constexpr float teleportM = 15.f;

    std::set<uint64_t> off_;
    static void say(const std::string &s) { logLine(("SixM powers: " + s).c_str()); }
    static bool yes(BOOL v) { return (uint32_t(v) & 0xFF) != 0; }
    bool worked(uint64_t hash, const char *name) {
        if (returned()) return true;
        if (off_.insert(hash).second) say(std::string(name) + " did not return; not used again this session");
        return false;
    }
    bool usable(uint64_t hash) const { return !off_.contains(hash); }
    static bool gameInFront() {
        DWORD pid{};
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        return pid == GetCurrentProcessId();
    }
    static bool finite(const Vector3 &v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

    // ---- a body in the air, the player's own or a replica's --------------------------------------------------------------
    struct Body {
        Ped ped{};
        const power::FlightPose *lies{};  // of motions_, set by every place()
        BodyLean lean;          // bones or the ped's rotation (body_lean.hpp)
        power::Attitude bones{}, wants{};  // the lean of its pose, and the lean without bones
        float heading{};
        bool stretch{};         // the jump is at its stretched part
        anim::ClipPlayer<ScriptedAnimNatives> clip;
        bool posed{}, flying{};
        bool sky{}, light{};    // TASK_SKY_DIVE is on it; its gravity is off
        ULONGLONG skyAt{}, hoverAt{}, posedAt{};
        JumpPose jump;          // a super jump's push-off, air and landing
        int trail{};
        uint32_t trailFx{};
        ULONGLONG trailAt{};
    };
    ScriptedAnimNatives clips_;
    RotationUnits units_;
    // Seen in game (2026-12-24, a test build's "fly" line): the rotation takes, belly down, 0.00 m off its place with gravity off.
    // Lying needs TASK_SKY_DIVE; a standing body only leans at the same pitch. Upright, no task is needed. So: the task while
    // it flies ahead, none while it hovers or lands. The arms stay back: the clip for them never played over the task (in game
    // 2026-12-24); test builds can ask for it.
    enum class PoseKind : uint8_t { flight, skydive, none, clip } poseKind_{PoseKind::flight};
    anim::Clip poseClip_{};
    bool armsWanted_{}, armsOff_{}, armsHeld_{};
    static anim::Clip armsAhead() {
        anim::Clip c;
        c.dict = anim::joaat("ambient@scenarios@shared@lying@ground@onfront@armsup@male_a@average@base");
        c.clip = anim::joaat("base");
        c.flags = anim::flag::holdLastFrame | anim::flag::upperBody | anim::flag::secondary;
        c.blendIn = c.blendOut = .25f;
        c.clearTasks = false;  // the sky dive goes on
        return c;
    }
    /// Kept loaded while somebody may fly here, so speeding up does not wait for a file.
    void holdArms(bool on) {
        if (on == armsHeld_) return;
        if (!on) clips_.release(armsAhead().dict);
        else if (!clips_.request(armsAhead().dict)) { armsOff_ = true; return; }
        armsHeld_ = on;
    }
    float tilt_{};
    unsigned trails_{};
    // A super jump: the sky dive's stretched body (JumpPose). Test builds can hold a clip instead ("air <dict> <clip>").
    bool airOff_{};
    static anim::Clip armsWide() {
        anim::Clip c;
        c.dict = anim::joaat("gameplay@ai_getup@player@enter@to_skydive");
        c.clip = anim::joaat("from_back_01");
        c.flags = anim::flag::holdLastFrame;
        c.blendIn = c.blendOut = .25f;
        return c;
    }
    anim::Clip airClip_{}, landClip_{};  // test builds only, none by default
    bool playsJump(const Ped &ped) {
        const BOOL up = vh::invoke<BOOL>(kIsJumping, ped);
        if (worked(kIsJumping, "IS_PED_JUMPING") && yes(up)) return true;
        const BOOL down = vh::invoke<BOOL>(kIsFalling, ped);
        return worked(kIsFalling, "IS_PED_FALLING") && yes(down);
    }
    /// `elapsed`: since the jump began, also for a body that came into view in the middle of it.
    void poseJump(Body &b, uint64_t elapsed, float up, float dt, ULONGLONG now) {
        const auto failed = [this](anim::Step s) {
            if (s != anim::Step::noDictionary && s != anim::Step::loadTimeout && s != anim::Step::neverStarted && s != anim::Step::unavailable) return;
            airOff_ = true;
            say(std::string("the clip for a jump: ") + anim::nameOf(s) + "; not used again this session");
        };
        if (b.clip.busy()) failed(b.clip.step(clips_, b.ped, now));
        const auto what = b.jump.step(elapsed, up, dt);
        if (what == JumpPose::Do::dive) b.stretch = true;
        if (what == JumpPose::Do::stand) b.stretch = false, straighten(b);
        if (!b.lean.clips()) {  // the bones have it
            if (b.posed && b.lean.taken() >= 1.f) straighten(b);
        } else if (b.stretch && !b.posed) {
            if (!airClip_.dict || airOff_) skyDive(b, now);
            else b.posed = true, failed(b.clip.begin(clips_, b.ped, airClip_, now));
        }
    }
    void straighten(Body &b) {
        b.clip.stop(clips_, b.ped);
        if (b.posed) (void)clips_.clear(b.ped);
        b.sky = b.posed = false;
    }
    // Landed from a jump: the game finishes its own. Whoever still hangs in it after a while is put on their feet.
    struct Landed { Ped ped{}; uint64_t ticket{}; ULONGLONG at{}; };  // ticket 0: the player
    std::vector<Landed> landed_;
    void settle(ULONGLONG now) {
        std::erase_if(landed_, [&](const Landed &l) {
            if (now - l.at < 1500) return false;
            Ped ped{};
            const bool there = l.ticket ? RemoteReservations::replicaHandle(l.ticket, ped) == 1 && ped == l.ped : (ped = PLAYER::PLAYER_PED_ID(), returned() && ped == l.ped);
            if (!there) return true;
            const BOOL dead = ENTITY::IS_ENTITY_DEAD(ped);
            const bool busy = powerGate.local && !l.ticket;  // in the air again
            if (!busy && returned() && !yes(dead) && playsJump(ped)) {
                say("still in the jump 1.5 s after it landed: stood up");
                (void)clips_.clear(ped);
            }
            return true;
        });
        const bool jumping = powerGate.local && active_ == PowerState::superJump;
        if (limpOff_ && !jumping && std::none_of(landed_.begin(), landed_.end(), [](const Landed &l) { return !l.ticket; })) {
            const Ped ped = PLAYER::PLAYER_PED_ID();
            if (returned() && ped.valid()) ragdolls(ped, true);
        }
    }
    bool limpOff_{};
    /// Off from a super jump's start until it has landed: a long fall would turn the game's own jump into a limp body half-way down.
    void ragdolls(const Ped &ped, bool on) {
        limpOff_ = !on;
        if (!usable(kCanRagdoll)) return;
        vh::invoke<void>(kCanRagdoll, ped, on ? TRUE : FALSE);
        (void)worked(kCanRagdoll, "SET_PED_CAN_RAGDOLL");
    }

    // ---- the camera -----------------------------------------------------------------------------------------------------
    // A script camera that keeps its place from the body (BodyCamera), in flight with what speed does to the picture
    // (SpeedView). It needs the game's own camera to go on turning with the mouse underneath it, which is UNPROVEN: when the
    // look keys say that the player turns and the game's camera does not, a flight goes back to the game's for the session.
    enum class CameraFor : uint8_t { none, jump, always } cameraFor_{CameraFor::always};
    SpeedView view_;
    LookCheck looks_;
    bool keysAway_{};  // a page or the chat has them, and rightly the camera stands still
    // A body that flies away head first is small: at 65 m/s the bike's distance and lens left a dot of it (seen 2026-12-25).
    static constexpr float flightBack = .3f, flightWide = .5f;
    ULONGLONG camBeatUntil_{};  // after a landing it stays for the beat
    BodyCamera body_;
    ScriptCamera cam_;
    bool camSaid_{};
    float camYaw0_{}, camTurned_{};
    Vec3f camStood_{}, camEye_{};
    void cameraOn(ULONGLONG now) {
        camBeatUntil_ = 0;
        if (cam_.off() || cam_.shown() || cameraFor_ == CameraFor::none) return;
        cam_.drop(now, true);
        if (!ScriptCamera::gameShows()) return;
        const auto eye = ScriptCamera::gameEye();
        const auto look = ScriptCamera::looking();
        if (!eye || !look || !body_.begin(pilot_.at, *eye, look->yaw, look->pitch)) return;
        if (!cam_.make(now)) {
            if (cam_.off()) say("no script camera; the game's own stays in a jump");
            return;
        }
        camYaw0_ = look->yaw, camTurned_ = 0;
        view_.reset(), looks_ = {};
        aimCamera(0);
        if (!cam_.show(now)) return;
        if (!camSaid_) camSaid_ = true, say("the camera goes with the body, fov " + std::to_string(int(cam_.fov())));
    }
    void aimCamera(float dt) {
        if (!cam_.shown()) return;
        const auto look = ScriptCamera::looking();
        if (!look) return;
        const auto [yaw, pitch] = *look;
        camTurned_ = std::max(camTurned_, std::abs(std::remainder(yaw - camYaw0_, 2.f * std::numbers::pi_v<float>)));
        const Vec3f body = camBeatUntil_ ? camStood_ : pilot_.at;
        const bool flight = pilot_.mode == PowerPilot::Mode::flight;
        if (flight && !keysAway_ && looks_.stuck(ScriptCamera::control(anim::joaat("INPUT_LOOK_LR")), yaw, pitch, dt)) {
            say("the player looks around but the game's camera stands still under ours: flights use the game's from now on");
            cameraFor_ = CameraFor::jump;
            cameraAway(GetTickCount64());
            return;
        }
        const float speed = flight ? std::hypot(pilot_.velocity.x, pilot_.velocity.y, pilot_.velocity.z) : 0.f;
        const auto *turning = motion(0);
        const auto v = view_.step(speed, flight && pilot_.boosting(), flight && turning ? -turning->turnRate : 0.f, dt);
        Vec3f eye = body_.at(body, yaw, pitch, dt, flight ? BodyCamera::flightFollowS : BodyCamera::followS, v.back * flightBack);
        eye.z -= v.dip;
        const Vec3f head{body.x, body.y, body.z + .6f}, d{eye.x - head.x, eye.y - head.y, eye.z - head.z};
        const float far_ = std::hypot(d.x, d.y, d.z);
        if (const auto wall = far_ > .1f ? probe(head, eye) : std::nullopt) {  // not behind a wall
            const float k = std::clamp((wall->distance - .25f) / far_, .1f, 1.f);
            eye = {head.x + d.x * k, head.y + d.y * k, head.z + d.z * k};
        }
        camEye_ = eye;
        constexpr float rad = std::numbers::pi_v<float> / 180.f;
        const auto now = GetTickCount64();
        if (!cam_.set(eye, pitch + v.shakePitch * rad, v.roll * rad, yaw + v.shakeYaw * rad, v.wide * flightWide, now)) camBeatUntil_ = 0;
    }
    /// Back to the game's camera, eased; the script camera is destroyed when that is over.
    void cameraAway(ULONGLONG now) {
        if (!cam_.shown()) return;
        camBeatUntil_ = 0;
        cam_.away(now);
        char line[96];
        std::snprintf(line, sizeof line, "the game's camera is back; it turned %.0f degrees meanwhile", camTurned_ * 180.f / std::numbers::pi_v<float>);
        say(line);
    }

    static uint32_t trailOf(uint8_t look) {
        switch (look) {
        case 1: return anim::joaat("veh_engine_smoke_plane_jet");
        case 2: return anim::joaat("ent_amb_fire_sparkler");
        case 3: return anim::joaat("ent_amb_electric_crackle");
        default: return 0;
        }
    }
    void stopTrail(Body &b) {
        if (!b.trail) return;
        if (usable(kStopLoop)) {
            vh::invoke<void>(kStopLoop, b.trail, FALSE);
            (void)worked(kStopLoop, "STOP_PARTICLE_FX_LOOPED");
        }
        b.trail = 0;
        if (trails_) --trails_;
    }
    void trail(Body &b, uint8_t look, bool wanted, ULONGLONG now) {
        const uint32_t fx = wanted ? trailOf(look) : 0;
        if (b.trail && fx != b.trailFx) stopTrail(b);
        if (!fx || b.trail || trails_ >= maxTrails || now < b.trailAt || !usable(kLoopOn) || !usable(kUsePtfx)) return;
        b.trailAt = now + 2000;  // asked again at most this often
        const BOOL loaded = vh::invoke<BOOL>(kPtfxLoaded, kCore);
        if (!worked(kPtfxLoaded, "HAS_NAMED_PTFX_ASSET_LOADED") || !yes(loaded)) return;
        vh::invoke<void>(kUsePtfx, kCore);
        if (!worked(kUsePtfx, "USE_PARTICLE_FX_ASSET")) return;
        const Vector3 none{};
        const int handle = vh::invoke<int>(kLoopOn, fx, b.ped, none, none, 1.f, FALSE, FALSE, FALSE, FALSE, 0);
        if (!worked(kLoopOn, "START_PARTICLE_FX_LOOPED_ON_ENTITY") || !handle) return;
        b.trail = handle;
        b.trailFx = fx;
        ++trails_;
    }
    // ---- what each body does (shared/power_motion.hpp) --------------------------------------------------------------------
    // In the air place() steps it, else motions(): for everybody whose power state or strength move is on.
    struct Moving {
        power::MotionTracker tracker;
        power::MotionTracker::In aim;  ///< only the beam's part
        hero::Animator animator;       ///< the pose of this frame, for the bones and for what the hands hold
        Vector3 was{};
        Vec3f speed{}, going{};        ///< on foot, worked out from its places; and what the pose's hair and clothes feel
        bool stepped{}, known{};
        float restS{}, idleS{};
    };
    HeroPoseHost &poses_;
    bool bonesWanted_{true}, bonesCut_{};  // test builds: bones 0, bones cut
    static constexpr float posedM = 120.f;  ///< farther players keep the clips; eight bodies can be posed
    std::map<uint64_t, Moving> motions_;  ///< by player entity; 0: the local player
    std::vector<uint64_t> uprights_;      ///< who flies standing (hex_host.inl); 0: the local player
    bool upright(uint64_t who) const { return std::find(uprights_.begin(), uprights_.end(), who) != uprights_.end(); }
    void track(Moving &m, uint64_t who, const power::MotionTracker::In &in, float dt) {
        const auto was = m.tracker.now().phase;
        const auto &n = m.tracker.step(in, dt);
        m.stepped = true;
        m.animator.step(power::heroInput(n), dt, poses_.body(HeroPoseHost::keyOf(who)));
        m.going = {in.vx, in.vy, in.vz};
        if (n.phase == was || (who && n.phase != power::Phase::windUp && n.phase != power::Phase::land && n.phase != power::Phase::brake)) return;
        char line[200];
        std::snprintf(line, sizeof line, "motion of %s: %s after %.2f s of %s, %.0f m/s, push %.0f, turn %.0f deg/s, impact %.1f", who ? "another player" : "this player", power::nameOf(n.phase),
                      n.beforeS, power::nameOf(n.before), n.speed, n.push, n.turnRate * 57.3f, n.impact);
        say(line);
    }
    /// Places and turns the body. `heading`: radians, the game's; `velocity`: metres a second.
    bool place(Body &b, Vec3f at, Vec3f velocity, float heading, float dt, bool flying, uint64_t elapsed, ULONGLONG now, uint64_t who, uint16_t serial) {
        if (!usable(kSetCoords)) return false;
        vh::invoke<void>(kSetCoords, b.ped, Vector3{at.x, at.y, at.z}, FALSE, FALSE, FALSE, -1.f);
        if (!worked(kSetCoords, "SET_ENTITY_COORDS_NO_OFFSET")) return false;
        if (usable(kSetVelocity)) {
            vh::invoke<void>(kSetVelocity, b.ped, Vector3{velocity.x, velocity.y, velocity.z});
            (void)worked(kSetVelocity, "SET_ENTITY_VELOCITY");
        }
        if (!b.light) {
            b.light = true;
            ENTITY::SET_ENTITY_HAS_GRAVITY(b.ped, FALSE);
            (void)returned();  // without it the next frame's place corrects the fall
        }
        Moving &m = motions_[who];
        b.lies = &m.tracker.pose();
        power::MotionTracker::In in = m.aim;
        in.flying = flying, in.jumping = !flying, in.upright = upright(who);
        in.sinceS = float(std::min<uint64_t>(elapsed, 3600000)) / 1000.f, in.serial = serial;
        in.vx = velocity.x, in.vy = velocity.y, in.vz = velocity.z, in.headingDeg = -heading * 180.f / std::numbers::pi_v<float>;
        if (velocity.z < -20.f)  // a dive turns over in time to land on its feet
            if (const auto below = see(at, {at.x, at.y, at.z - 40.f}, b.ped)) in.groundM = std::max(*below - PowerPilot::rootM, 0.f);
        track(m, who, in, dt);
        power::Attitude a{};
        if (m.tracker.now().phase == power::Phase::windUp) {
        } else if (!flying) {
            constexpr auto crouch = uint64_t(power::windUpS * 1000.f);
            poseJump(b, elapsed > crouch ? elapsed - crouch : 1, velocity.z, dt, now);
            a.pitch = b.jump.pitch();
        } else if (b.jump.begun()) {  // out of a jump: the sky dive goes on, a clip does not
            if (!b.sky) straighten(b);
            b.jump = {}, b.stretch = false;
        }
        if (flying) {
            a = b.lies->now();
            if (in.upright) a.pitch *= power::MotionTracker::uprightLean, a.roll *= power::MotionTracker::uprightLean;
            a.pitch += tilt_;
            poseTask(b, in.upright, now);
        }
        b.bones = leanOf(m.animator.now()), b.wants = a, b.heading = heading;
        turn(b.ped, b.lean.step(poses_.taken(HeroPoseHost::keyOf(who)), b.bones, a, dt), heading);
        b.flying = flying;
        return true;
    }
    /// After the poses of this frame are settled: a body whose bones came or went just now is turned to match, in this same frame.
    void leanNow(Body &b, uint64_t who) {
        const float taken = poses_.taken(HeroPoseHost::keyOf(who));
        if (b.light && taken != b.lean.taken()) turn(b.ped, b.lean.step(taken, b.bones, b.wants, 0), b.heading);
    }
    void turn(const Ped &ped, power::Attitude a, float heading) {
        if (usable(kSetRotation)) {
            constexpr float radians = std::numbers::pi_v<float> / 180.f;
            const float scale = units_.scale ? units_.scale : 1.f;  // the headings and the camera are radians on this build
            vh::invoke<void>(kSetRotation, ped, Vector3{a.pitch * radians * scale, a.roll * radians * scale, heading * scale}, 2, TRUE);
            if (worked(kSetRotation, "SET_ENTITY_ROTATION")) return;
        }
        ENTITY::SET_ENTITY_HEADING(ped, heading);
    }
    /// `upright`: it never lies, so the game never needs a lying body under ours.
    void poseTask(Body &b, bool upright, ULONGLONG now) {
        if (poseKind_ == PoseKind::flight) {
            const auto want = b.lean.clips() && !upright ? b.lies->arms() : power::Arms::hover;  // the bones lie by themselves
            if (want != power::Arms::hover) {
                b.hoverAt = 0;
                skyDive(b, now);
            } else if (b.sky) {
                if (!b.hoverAt) b.hoverAt = now;
                if (now - b.hoverAt >= 250) {  // in the air and blended, so it lands on its feet
                    (void)clips_.clear(b.ped);
                    b.sky = b.posed = false;
                }
            }
            armsClip(b, want == power::Arms::fast, now);
        } else if (poseKind_ == PoseKind::clip) {
            if (b.clip.busy()) (void)b.clip.step(clips_, b.ped, now);
            else if (now >= b.posedAt) {
                b.posedAt = now + 3000;
                b.posed = true;
                const auto s = b.clip.begin(clips_, b.ped, poseClip_, now);
                if (s != anim::Step::none) say(std::string("the pose clip: ") + anim::nameOf(s));
            }
        } else if (poseKind_ == PoseKind::skydive) {
            skyDive(b, now);
        }
    }
    void skyDive(Body &b, ULONGLONG now) {
        if (b.sky || !usable(kSkyDive)) return;
        b.sky = b.posed = true;
        b.skyAt = now;
        vh::invoke<void>(kSkyDive, b.ped, TRUE);
        (void)worked(kSkyDive, "TASK_SKY_DIVE");
    }
    void armsClip(Body &b, bool wanted, ULONGLONG now) {
        if (!wanted || !armsWanted_ || armsOff_ || !b.sky) {
            if (b.clip.busy()) b.clip.stop(clips_, b.ped);
            return;
        }
        auto s = anim::Step::none;
        if (b.clip.busy()) s = b.clip.step(clips_, b.ped, now);
        else if (now - b.skyAt >= 500 && now >= b.posedAt) {  // after the dive's own beginning
            holdArms(true);
            b.posedAt = now + 1000;
            s = b.clip.begin(clips_, b.ped, armsAhead(), now);
        }
        if (s == anim::Step::started && !armsSaid_) armsSaid_ = true, say("arms ahead: started");
        if (s == anim::Step::noDictionary || s == anim::Step::loadTimeout || s == anim::Step::neverStarted || s == anim::Step::unavailable) {
            armsOff_ = true;
            say(std::string("arms ahead: ") + anim::nameOf(s) + "; the arms stay back this session");
        }
    }
    bool armsSaid_{};
#ifdef SIXM_ANIM_TEST
    enum class TestDo : uint8_t { nothing, takeoff, land, jump } testDo_{TestDo::nothing};
#endif
    /// Gravity back. Also for a body the game has taken over (dead, knocked over, in a car).
    void heavy(Body &b) {
        if (!b.light) return;
        b.light = false;
        ENTITY::SET_ENTITY_HAS_GRAVITY(b.ped, TRUE);
        (void)returned();
    }
    anim::ClipPlayer<ScriptedAnimNatives> lander_;  // landClip_, test builds only
    /// Back to a standing body. `there`: the ped still exists.
    void letGo(Body &b, float heading, bool there, uint64_t ticket, ULONGLONG now) {
        stopTrail(b);
        const bool jumped = b.jump.begun();
        b.clip.stop(clips_, there ? b.ped : Ped{});
        if (there) {
            heavy(b);
            const BOOL dead = ENTITY::IS_ENTITY_DEAD(b.ped);
            if (returned() && yes(dead)) { b = Body{}; return; }  // it falls: the game's, not stood up again
            // From a jump: already on its feet, unless the ground came early.
            if (jumped) {
                if (b.posed) straighten(b);
                if (usable(kSetVelocity)) vh::invoke<void>(kSetVelocity, b.ped, Vector3{0, 0, -4.f});
                (void)returned();
                if (landed_.size() < 32) landed_.push_back({b.ped, ticket, now});
                turn(b.ped, {}, heading);
                if (landClip_.dict && !ticket) (void)lander_.begin(clips_, b.ped, landClip_, now);
                b = Body{};
                return;
            }
            if (b.posed && usable(kClearNow)) {
                vh::invoke<void>(kClearNow, b.ped, FALSE, FALSE);
                (void)worked(kClearNow, "CLEAR_PED_TASKS_IMMEDIATELY");
            }
            if (usable(kSetVelocity)) vh::invoke<void>(kSetVelocity, b.ped, Vector3{});
            turn(b.ped, {}, heading);
        }
        b = Body{};
    }

    // ---- the local player -----------------------------------------------------------------------------------------------
    HeldChannel<RemotePowersV1> in_;
    RecordChannel<PowerObservation> out_;
    bool outTried_{}, outOpen_{};
    RemotePowersV1 r_{};
    bool usable_{};
    PowerPilot pilot_;
    Body me_;
    DoubleTap tap_, padTap_;
    bool padWas_{}, pressCounts_{}, probeOff_{}, bringingDown_{};
    ULONGLONG pressedAt_{}, nextPublish_{}, since_{};
    uint64_t lastUs_{};
    float lastDt_{};
    uint16_t serial_{};
    uint8_t active_{};
    uint32_t saidRev_{};
    bool beam_{};                  // heat vision is on (power_beam_host.inl), and where it goes
    float beamHeading_{}, beamPitch_{}, beamReach_{};
    ULONGLONG beamAskedUntil_{};   // test builds: do=beam
    power::Move moveAsked_{};      // test builds: do=lift and the like
    bool poseAsked_{};             // test builds: do=pose
    std::string hexAsked_;         // test builds: hex <word> [number] (hex_host.inl)
    power::Act begun_{};           // this player's move that the server has not answered yet
    std::optional<anim::Clip> punchClip_;  // test builds: another arm for a punch
    std::string hint_, hinted_;
    ULONGLONG hintedAt_{};
    bool holding_{};               // a car or a person over the head (power_moves_host.inl)
    std::optional<Vec3f> dived_;   // where a dive just met the ground
    Vector3 was_{};  // on foot: the last frame's position
    Ped wasPed_{};

    std::optional<ProbeHit> probe(const Vec3f &a, const Vec3f &b) { return probe(a, b, me_.ped); }
    /// For the way of a body: fences, bars and glass stop it, which the ordinary look goes through (the last number: 7 leaves
    /// out glass, what one can see through and what nothing collides with; 4 only the last). Leaves (256) stop nobody.
    std::optional<ProbeHit> solid(const Vec3f &a, const Vec3f &b) { return probe(a, b, me_.ped, -1 & ~256, 4); }
    std::optional<ProbeHit> probe(const Vec3f &a, const Vec3f &b, const Ped &through, int what = -1, int leaveOut = 7) {
        if (probeOff_) return std::nullopt;
        const int h = SHAPETEST::START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE({a.x, a.y, a.z}, {b.x, b.y, b.z}, what, through, leaveOut);
        alignas(16) uint64_t got[2] = {}, end[2] = {}, normal[2] = {}, ent[2] = {};
        const bool started = returned();
        const auto st = started ? vh::invoke<uint32_t>(kProbe, h, got, end, normal, ent, FALSE) : 0u;
        if (!started || !returned()) {
            probeOff_ = true;
            say("the shape test is unavailable; powers that move the player are off");
            return std::nullopt;
        }
        if (st != 2 || !(got[0] & 0xFF)) return std::nullopt;
        Vector3 at{}, n{};
        std::memcpy(&at, end, sizeof at);
        std::memcpy(&n, normal, sizeof n);
        if (!finite(at)) return std::nullopt;
        ProbeHit hit{std::hypot(at.x - a.x, at.y - a.y, at.z - a.z), {}};
        if (finite(n)) hit.normal = {n.x, n.y, n.z};
        return hit;
    }
    struct Keys { FlightInput in; bool space{}, pad{}; };  // pad: its A alone
    struct Presses { bool twice{}, jump{}, fly{}; ULONGLONG at{}; };
    ULONGLONG lateSaid_{}, slowSaid_{};
    bool mapTold_{};
    /// What was pressed since the last frame, from the sampler (key_taps.hpp): no tap is too short, and the times are the keys' own.
    Presses presses(const Keys &k, bool blocked, ULONGLONG now) {
        Presses p;
        using larp_input::PowerKeys;
        powerKeys.key[PowerKeys::space].read([&](const larp_input::KeyTrace::Event &e) {
            if (blocked || now >= e.at + larp_input::KeyTrace::staleMs) return;
            p.twice = tap_.step(e.down, e.at) || p.twice;
            if (!e.down) return;
            p.jump = true, p.at = e.at;
            if (tap_.late() && tap_.late() < 1000 && (r_.powers & power::flight) && now - lateSaid_ > 5000) {
                lateSaid_ = now;
                say("Space twice, but " + std::to_string(tap_.late()) + " ms after the first: a double tap is at most " + std::to_string(DoubleTap::windowMs) + " ms");
            }
        });
        p.fly = powerKeys.key[PowerKeys::fly].pressed(now) && !blocked;
        if (blocked) tap_.clear(false), padTap_.clear(k.pad);
        else {
            p.twice = padTap_.step(k.pad, now) || p.twice;
            if (k.pad && !padWas_) p.jump = true, p.at = now;
        }
        padWas_ = k.pad;
        return p;
    }
    Keys keys(bool blocked) const {
        Keys k;
        const Vector3 rot = CAM::GET_GAMEPLAY_CAM_ROT(2);
        if (returned() && std::isfinite(rot.x) && std::isfinite(rot.z)) k.in.camPitch = rot.x, k.in.camYaw = rot.z;
        else k.in.camYaw = pilot_.heading;
        DWORD foreground{};
        GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
        if (blocked || foreground != GetCurrentProcessId()) return k;
        const auto key = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
        k.in.forward = float(key('W')) - float(key('S'));
        k.in.right = float(key('D')) - float(key('A'));
        k.space = key(VK_SPACE);
        k.in.up = float(k.space) - float(key(VK_CONTROL));
        k.in.boost = key(VK_SHIFT);
        using Pad = DWORD(WINAPI *)(DWORD, void *);
        static const auto padRead = []() -> Pad {
            const auto mod = LoadLibraryExW(L"xinput1_4.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            return mod ? reinterpret_cast<Pad>(GetProcAddress(mod, "XInputGetState")) : nullptr;
        }();
        struct { DWORD packet; WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; } pad{};
        if (padRead && padRead(0, &pad) == ERROR_SUCCESS) {
            const auto stick = [](int axis) { return std::copysign(std::max(0.f, (std::abs(float(axis)) - 9000.f) / 23768.f), float(axis)); };
            if (!k.in.forward) k.in.forward = stick(pad.ly);
            if (!k.in.right) k.in.right = stick(pad.lx);
            if (!k.in.up) k.in.up = (pad.rt > 30 ? float(pad.rt) / 255.f : 0.f) - (pad.lt > 30 ? float(pad.lt) / 255.f : 0.f);
            k.in.boost = k.in.boost || (pad.buttons & 0x0040);
            k.pad = (pad.buttons & 0x1000) != 0;
            k.space = k.space || k.pad;
        }
        return k;
    }
    void end(ULONGLONG now, const char *why, bool there) {
        if (pilot_.mode == PowerPilot::Mode::off && !powerGate.local) return;
        char line[200];
        std::snprintf(line, sizeof line, "%s ended: %s, serial %u, %llu ms, z %.1f, impact %.1f m/s%s", active_ == PowerState::flying ? "flight" : "jump", why,
                      unsigned(serial_), (unsigned long long)(now - since_), pilot_.at.z, pilot_.impact,
                      !me_.jump.begun() ? "" : me_.posed ? ", still stretched" : ", on its feet");
        say(line);
        letGo(me_, pilot_.heading, there, 0, now);
        if (!there) motions_.erase(0);  // dead, in a car: no landing is made up
        if (there && pilot_.grounded && cam_.shown() && active_ == PowerState::flying) view_.land(pilot_.impact), camBeatUntil_ = now + SpeedView::landMs, camStood_ = pilot_.at;
        else cameraAway(now);
        dived_ = pilot_.diving && pilot_.grounded ? std::optional<Vec3f>(pilot_.at) : std::nullopt;
        pilot_.stop();
        bringingDown_ = false;
        wasPed_ = {};
        active_ = 0;
        powerGate.local = false;
        powerGate.protectUntil = now + 1000;
        nextPublish_ = 0;
    }
    void begun(uint8_t what, const Ped &ped, ULONGLONG now) {
        if (!powerGate.local) me_ = Body{};
        me_.ped = ped;
        active_ = what;
        if (what == PowerState::superJump) ragdolls(ped, false);
        if (what == PowerState::superJump || cameraFor_ == CameraFor::always) cameraOn(now);
        else cameraAway(now);
        ++serial_;
        since_ = now;
        // Its "not loaded" counts only once it has said "loaded" where the player stands.
        mapTold_ = mapTold_ || collisionAt(Vector3{pilot_.at.x, pilot_.at.y, pilot_.at.z}) == Collision::ready;
        powerGate.local = true;
        bringingDown_ = false;
        nextPublish_ = 0;
        char line[160];
        std::snprintf(line, sizeof line, "%s begins, serial %u at %.1f %.1f %.1f, speed %.0f m/s, jump %.0f m", what == PowerState::flying ? "flight" : "jump",
                      unsigned(serial_), pilot_.at.x, pilot_.at.y, pilot_.at.z, r_.flightSpeed, r_.jumpHeight);
        say(line);
    }
    void publish(const CharacterCapture &capture, ULONGLONG now) {
        if (now < nextPublish_ || !usable_) return;
        nextPublish_ = now + publishMs;
        const auto pid = GetCurrentProcessId();
        if (!outTried_) outTried_ = true, outOpen_ = out_.open(pid, true);
        if (!outOpen_) return;
        PowerObservation o{};
        o.version = PowerObservation::currentVersion;
        o.pid = pid;
        o.interval = capture.interval;
        o.epoch = capture.record.epoch;
        o.stamp = now;
        o.since = active_ || holding_ || beam_ ? since_ : now;
        o.active = uint8_t(active_ | (holding_ ? PowerState::holding : 0) | (beam_ ? PowerState::beam : 0));
        o.serial = serial_;
        o.aimHeading = beamHeading_, o.aimPitch = beamPitch_, o.aimReach = beamReach_;
        out_.transfer(o, true);
    }
    void local(const CharacterCapture &capture, const PowerBlock &block, ULONGLONG now, float dt) {
        const bool blocked = keysAway_ = bool(block);
        const bool airborne = pilot_.mode != PowerPilot::Mode::off;
        const uint32_t granted = usable_ && !probeOff_ ? r_.powers : 0u;
        if (!airborne && !granted) { tap_.clear(false); padTap_.clear(false); pressCounts_ = false; return; }
        const Ped ped = PLAYER::PLAYER_PED_ID();
        const bool there = returned() && ped.valid();
        if (!there || !capture.available) { end(now, "no player", false); return; }
        if (airborne && !(ped == me_.ped)) { end(now, "another body", false); return; }
        const auto is = [&](BOOL v) { return yes(v) && returned(); };
        const char *cannot = is(ENTITY::IS_ENTITY_DEAD(ped)) ? "dead" : is(PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE)) ? "in a vehicle" :
                             is(PED::IS_PED_RAGDOLL(ped)) ? "knocked over" : nullptr;
        const Keys k = keys(blocked);
        const Presses p = presses(k, blocked, now);
        if (cannot) {  // the body is the game's now
            if (p.fly) say(std::string("J refused: ") + cannot);
            heavy(me_);
            end(now, cannot, false);
            tap_.clear(true), padTap_.clear(true);
            pressCounts_ = false;
            return;
        }
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
        if (!returned() || !finite(at)) { end(now, "no position", true); return; }
        bool twice = p.twice || p.fly, leap = false;
        if (p.fly && !(granted & power::flight)) say("J refused: no flight here");
#ifdef SIXM_ANIM_TEST
        if (const auto ask = std::exchange(testDo_, TestDo::nothing); ask != TestDo::nothing) {
            const bool inFlight = pilot_.mode == PowerPilot::Mode::flight;
            if (block.dark) leap = false;
            else if (ask == TestDo::jump) leap = !airborne;
            else twice = inFlight == (ask == TestDo::land);
            say(std::string("test file: ") + (ask == TestDo::jump ? "jump" : ask == TestDo::land ? "land" : "take off") + (leap || twice ? "" : ": not now"));
        }
#endif
        if (airborne) {
            if (std::hypot(at.x - pilot_.at.x, at.y - pilot_.at.y, at.z - pilot_.at.z) > teleportM + std::hypot(pilot_.velocity.x, pilot_.velocity.y, pilot_.velocity.z) * dt) {
                end(now, "placed somewhere else", true);
                return;
            }
            FlightInput in = k.in;
            if (pilot_.mode == PowerPilot::Mode::flight && !(granted & power::flight)) {
                if (!bringingDown_) say("the grant is gone: coming down");
                bringingDown_ = true;
                pilot_.landing = true;
                in = FlightInput{};
                active_ = 0;
            } else if (twice && pilot_.mode == PowerPilot::Mode::flight) {
                pilot_.landing = true;
            } else if (twice && (granted & power::flight)) {  // out of a jump
                pilot_.fly(pilot_.at, pilot_.velocity, pilot_.heading);
                begun(PowerState::flying, ped, now);
            }
            step(in, dt, now);
            return;
        }
        const float heading = ENTITY::GET_ENTITY_HEADING(ped);
        if (!returned() || !std::isfinite(heading)) return;
        const Vector3 rotation = ENTITY::GET_ENTITY_ROTATION(ped, 2);
        if (returned()) units_.observe({rotation.x, rotation.y, rotation.z}, heading);
        // From the positions: GET_ENTITY_VELOCITY's hash is not settled on this build.
        Vec3f moving{};
        if (dt > 0.f && wasPed_ == ped) moving = {(at.x - was_.x) / dt, (at.y - was_.y) / dt, (at.z - was_.z) / dt};
        if (std::hypot(moving.x, moving.y, moving.z) > 60.f) moving = {};
        was_ = at;
        wasPed_ = ped;
        if (twice && (granted & power::flight)) {
            pressCounts_ = false;
            const BOOL air = vh::invoke<BOOL>(kInAir, ped);
            pilot_.fly({at.x, at.y, at.z}, moving, heading, worked(kInAir, "IS_ENTITY_IN_AIR") && !yes(air) && !is(PED::IS_PED_SWIMMING(ped)));
            begun(PowerState::flying, ped, now);
            step(k.in, dt, now);
            return;
        }
        if (p.jump) {
            const BOOL air = vh::invoke<BOOL>(kInAir, ped);
            pressCounts_ = !blocked && worked(kInAir, "IS_ENTITY_IN_AIR") && !yes(air) && !is(PED::IS_PED_SWIMMING(ped)) && !is(PED::IS_PED_CLIMBING(ped));
            pressedAt_ = p.at;
        }
        if (!k.space || blocked) pressCounts_ = false;  // a tap stays the game's own jump
        if ((leap || (pressCounts_ && now - pressedAt_ >= holdMs)) && (granted & power::jump)) {
            pressCounts_ = false;
            if (is(PED::IS_PED_CLIMBING(ped))) return;
            const BOOL air = vh::invoke<BOOL>(kInAir, ped);  // the game's own jump may have begun already
            pilot_.jump({at.x, at.y, at.z}, moving, heading, r_.jumpHeight, worked(kInAir, "IS_ENTITY_IN_AIR") && !yes(air));
            begun(PowerState::superJump, ped, now);
            step(k.in, dt, now);
        }
    }
    void step(const FlightInput &in, float dt, ULONGLONG now) {
        const bool flying = pilot_.mode == PowerPilot::Mode::flight;
        pilot_.carrying = holding_;
        pilot_.step(dt, in, std::clamp(r_.flightSpeed, 5.f, 80.f), [this](const Vec3f &a, const Vec3f &b) { return solid(a, b); },
                    [this](const Vec3f &p) { return !mapTold_ || collisionAt(Vector3{p.x, p.y, p.z}) != Collision::waiting; });
        if (pilot_.rescued) {
            char line[120];
            std::snprintf(line, sizeof line, "under the map, or no ground below: back at the last safe place %.1f %.1f %.1f", pilot_.at.x, pilot_.at.y, pilot_.at.z);
            say(line);
        }
        if (pilot_.slowed && now - slowSaid_ > 5000) slowSaid_ = now, say("the map ahead is not loaded yet: slower");
        if (bringingDown_ && pilot_.waiting() > 2.f) { end(now, "the grant is gone and there is no ground below", true); return; }
        if (!place(me_, pilot_.at, pilot_.velocity, pilot_.heading, dt, flying, now - since_, now, 0, serial_)) { end(now, "the player cannot be moved", true); return; }
        aimCamera(dt);
        trail(me_, uint8_t(r_.look), flying && !bringingDown_ && !pilot_.windingUp(), now);
        if (probeOff_) end(now, "no shape test", true);
        else if (pilot_.mode == PowerPilot::Mode::off) end(now, "landed", true);
    }

    // ---- other players --------------------------------------------------------------------------------------------------
    struct Other { Body body; uint64_t ticket{}; float heading{}; uint16_t serial{}; bool seen{}; };
    std::map<uint64_t, Other> others_;

    void replicas(RemoteReservations &remotes, float dt, ULONGLONG now) {
        for (auto &[entity, o] : others_) o.seen = false;
        for (uint32_t i = 0; usable_ && i < r_.count; ++i) {
            const auto &slot = r_.slots[i];
            if (!powerGate.holds(slot.entity)) continue;
            RemoteReservations::Flight f;
            Ped ped{};
            if (!remotes.flightOf(slot.entity, f)) continue;
            auto &o = others_[slot.entity];
            const bool handle = RemoteReservations::replicaHandle(f.ticket, ped) == 1;
            if (o.ticket != f.ticket || (handle && !(o.body.ped == ped))) {
                letGo(o.body, o.heading, false, 0, now);  // the body it was is gone: its effect and its clip's dictionary go too
                o = Other{};
                o.ticket = f.ticket;
                o.body.ped = ped;
            }
            o.seen = true;
            if (o.serial != slot.serial || !o.body.flying != !(slot.active & PowerState::flying)) {
                char line[160];
                std::snprintf(line, sizeof line, "replica entity=%llu %s serial=%u elapsed_ms=%u handle=%d z=%.1f", (unsigned long long)slot.entity,
                              slot.active & PowerState::flying ? "flies" : "jumps", unsigned(slot.serial), slot.elapsedMs, int(handle), f.target.z);
                if (o.serial != slot.serial) say(line);
                o.serial = slot.serial;
            }
            o.heading = f.target.radians;
            const Vec3f at{f.target.x, f.target.y, f.target.z};
            const bool flying = (slot.active & PowerState::flying) != 0;
            if (!handle || !place(o.body, at, f.velocity, f.target.radians, dt, flying, slot.elapsedMs, now, slot.entity, slot.serial)) { remotes.placeFlight(f); continue; }
            trail(o.body, slot.look, flying, now);
        }
        for (auto it = others_.begin(); it != others_.end();) {
            if (it->second.seen) { ++it; continue; }
            Ped ped{};
            const bool there = RemoteReservations::replicaHandle(it->second.ticket, ped) == 1 && ped == it->second.body.ped;
            letGo(it->second.body, it->second.heading, there, it->second.ticket, now);
            remotes.flightEnded(it->first);
            it = others_.erase(it);
        }
    }

#ifdef SIXM_ANIM_TEST
    // ---- effects to look at: docs/developers/HERO_LOOKS.md, Effects ----------------------------------------------------
    static constexpr uint64_t kLoopAt = 0x98DF1D7AC33CD18Cull;     // looped particle at a point: a handle, 0 for a one-shot or an unknown one
    static constexpr uint64_t kJolt = 0xAFADFAD6264CE4B9ull;       // SHAKE_GAMEPLAY_CAM(Hash, float)
    std::vector<int> shown_;
    ULONGLONG shownUntil_{};
    void stopShown() {
        for (const int handle : shown_)
            if (usable(kStopLoop)) {
                vh::invoke<void>(kStopLoop, handle, FALSE);
                (void)worked(kStopLoop, "STOP_PARTICLE_FX_LOOPED");
            }
        shown_.clear();
    }
    void show(const std::string &name, float scale, float seconds, int count, float radius, ULONGLONG now) {
        stopShown();
        const Ped me = PLAYER::PLAYER_PED_ID();
        if (!returned() || !usable(kPtfxLoaded) || !usable(kUsePtfx)) return;
        const BOOL loaded = vh::invoke<BOOL>(kPtfxLoaded, kCore);
        if (!worked(kPtfxLoaded, "HAS_NAMED_PTFX_ASSET_LOADED") || !yes(loaded)) return;
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(me, TRUE), none{};
        if (!returned() || !finite(at)) return;
        const uint64_t how = count ? kLoopAt : kLoopOn;
        for (int i = 0; i < std::max(count, 1) && usable(how); ++i) {
            vh::invoke<void>(kUsePtfx, kCore);
            if (!worked(kUsePtfx, "USE_PARTICLE_FX_ASSET")) break;
            const float turn = 2.f * std::numbers::pi_v<float> * float(i) / float(std::max(count, 1));
            const Vector3 spot{at.x + radius * std::cos(turn), at.y + radius * std::sin(turn), at.z - .95f};
            const int handle = count ? vh::invoke<int>(kLoopAt, anim::hashOf(name), spot, none, scale, FALSE, FALSE, FALSE, FALSE, 0)
                                     : vh::invoke<int>(kLoopOn, anim::hashOf(name), me, none, none, scale, FALSE, FALSE, FALSE, FALSE, 0);
            if (!worked(how, "the test effect")) break;
            if (handle) shown_.push_back(handle);
        }
        shownUntil_ = now + ULONGLONG(seconds * 1000.f);
        say("effect " + name + ": " + std::to_string(shown_.size()) + " of " + std::to_string(std::max(count, 1)) + " started as a loop" +
            (shown_.empty() ? " (0: unknown here, or it plays once)" : ""));
    }

    // ---- the test file --------------------------------------------------------------------------------------------------
    ULONGLONG nextTest_{};
    FILETIME testSeen_{};
    bool testLooked_{};
    void testFile(ULONGLONG now) {
        if (!shown_.empty() && now >= shownUntil_) stopShown();
        if (now < nextTest_) return;
        nextTest_ = now + 1000;
        const bool first = !std::exchange(testLooked_, true);  // what a file already there says to do is not done again
        const std::wstring path = ownFile(L"sixm-power-test.txt");
        WIN32_FILE_ATTRIBUTE_DATA fa{};
        if (path.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa) || CompareFileTime(&fa.ftLastWriteTime, &testSeen_) == 0) return;
        std::ifstream in{std::filesystem::path(path)};
        if (!in) return;
        testSeen_ = fa.ftLastWriteTime;
        poseKind_ = PoseKind::flight;
        armsWanted_ = false;
        tilt_ = 0;
        airOff_ = false;
        airClip_ = {}, landClip_ = {};
        cameraFor_ = CameraFor::always;
        bonesWanted_ = true;
        punchClip_.reset();
        std::string line, note = "test file:";
        for (int n = 0; n < 16 && std::getline(in, line); ++n) {
            std::istringstream words(line);
            std::string what, kind, dict, clip;
            float degrees{};
            words >> what;
            if (what == "tilt" && words >> degrees && std::isfinite(degrees)) {
                tilt_ = std::clamp(degrees, -180.f, 180.f);
                note += " tilt " + std::to_string(int(tilt_));
            } else if ((what == "air" || what == "land") && words >> dict >> clip) {
                anim::Clip c = armsWide();
                c.dict = anim::hashOf(dict), c.clip = anim::hashOf(clip);
                if (what == "land") c.flags = 0, landClip_ = c;
                else airClip_ = c;
                note += " " + what + " clip";
            } else if (what == "punch" && words >> dict >> clip) {
                anim::Clip c;
                c.dict = anim::hashOf(dict), c.clip = anim::hashOf(clip);
                if (float v{}; words >> v) c.rate = v;
                if (float v{}; words >> v) c.startPhase = v;
                punchClip_ = c;
                note += " punch clip";
            } else if (what == "camera" && words >> kind) {
                cameraFor_ = kind == "game" ? CameraFor::none : kind == "always" ? CameraFor::always : CameraFor::jump;
                note += " camera " + kind;
            } else if (what == "bones" && words >> kind) {
                bonesWanted_ = kind != "0", bonesCut_ = !first && kind == "cut";
                note += " bones " + kind;
            } else if (what.starts_with("do=")) {
                const auto ask = what == "do=takeoff" ? TestDo::takeoff : what == "do=land" ? TestDo::land : what == "do=jump" ? TestDo::jump : TestDo::nothing;
                if (!first) testDo_ = ask;
                if (!first && what == "do=beam") beamAskedUntil_ = now + 2500;
                if (!first && what == "do=pose") poseAsked_ = true;
                if (!first && what == "do=drop") moveAsked_ = power::Move::drop;
                if (!first)
                    for (const auto &[name, move] : {std::pair{"do=lift", power::Move::lift}, {"do=hurl", power::Move::hurl}, {"do=punch", power::Move::punch}, {"do=slam", power::Move::slam}})
                        if (what == name) moveAsked_ = move;
                note += " " + what + (first ? " (was there already: not done)" : "");
            } else if (what == "hex" && words >> kind) {
                if (!first) std::getline(words, clip), hexAsked_ = kind + clip;
                note += " hex " + kind;
            } else if (what == "fx" && words >> kind) {
                float scale = 1.f, seconds = 3.f, radius = 1.5f;
                int count = 0;
                (void)(words >> scale >> seconds >> count >> radius);
                if (!std::isfinite(scale) || !std::isfinite(seconds) || !std::isfinite(radius)) continue;
                if (!first) show(kind, std::clamp(scale, .05f, 5.f), std::clamp(seconds, .1f, 20.f), std::clamp(count, 0, 16), std::clamp(radius, 0.f, 10.f), now);
            } else if (what == "jolt" && words >> degrees && std::isfinite(degrees)) {
                if (!first && usable(kJolt)) {
                    vh::invoke<void>(kJolt, Hash(anim::joaat("JOLT_SHAKE")), std::clamp(degrees, 0.f, 2.f));
                    (void)worked(kJolt, "SHAKE_GAMEPLAY_CAM");
                }
                note += " jolt";
            } else if (what == "arms" && words >> kind) {
                armsWanted_ = kind != "0";
                note += " arms " + kind;
            } else if (what == "pose" && words >> kind) {
                if (kind == "none") poseKind_ = PoseKind::none;
                if (kind == "skydive") poseKind_ = PoseKind::skydive;
                if (kind == "clip" && words >> dict >> clip) {
                    poseKind_ = PoseKind::clip;
                    poseClip_ = anim::Clip{};
                    poseClip_.dict = anim::hashOf(dict);
                    poseClip_.clip = anim::hashOf(clip);
                    poseClip_.flags = anim::flag::loop;
                }
                note += " pose " + kind;
            }
        }
        say(note);
    }
#endif

  public:
    explicit PowersHost(HeroPoseHost &poses) : poses_(poses) {}
    /// Last of all, after HeroPoseHost::frame.
    void lean() {
        if (powerGate.local) leanNow(me_, 0);
        for (auto &[entity, o] : others_) leanNow(o.body, entity);
    }
    /// That body's arms and trunk are the bones' business: no clip for a blow.
    bool bones(uint64_t who) const { return bonesWanted_ && poses_.works(HeroPoseHost::keyOf(who)); }
    /// Between its palms, from its place, unturned by its heading. None: nothing is known of that body.
    std::optional<hero::V3> hands(uint64_t who) const {
        const auto it = motions_.find(who);
        return it == motions_.end() ? std::nullopt : std::optional(it->second.animator.hands(poses_.body(HeroPoseHost::keyOf(who))));
    }
    std::optional<std::array<hero::V3, 2>> palms(uint64_t who) const {
        const auto it = motions_.find(who);
        return it == motions_.end() ? std::nullopt : std::optional(it->second.animator.palms(poses_.body(HeroPoseHost::keyOf(who))));
    }
    /// Before RemoteReservations::frame: what the client says now, and which replicas this host places.
    void begin(const CharacterCapture &capture) {
        const auto pid = GetCurrentProcessId();
        if (!in_.available(pid)) r_ = {};
        else (void)in_.read(pid, r_);  // on contention the previous one serves until it is old
        usable_ = capture.available && permittedNow() && r_.validFor(capture.record.epoch, capture.interval, GetTickCount64());
        powerGate.clear();
        for (uint32_t i = 0; usable_ && i < r_.count; ++i)
            if (r_.slots[i].active & (PowerState::flying | PowerState::superJump)) powerGate.hold(r_.slots[i].entity);
        if (usable_ && r_.rev != saidRev_) {
            saidRev_ = r_.rev;
            char line[128];
            std::snprintf(line, sizeof line, "granted rev=%u powers=%u look=%u flight=%.0f m/s jump=%.0f m", r_.rev, r_.powers, r_.look, r_.flightSpeed, r_.jumpHeight);
            say(line);
        }
    }
    // ---- for power_moves_host.inl ----
    const RemotePowersV1 *granted() const { return usable_ ? &r_ : nullptr; }
    bool flying() const { return pilot_.mode == PowerPilot::Mode::flight; }
    /// Straight down from the air. False: not flying, or being brought down.
    bool dive() {
        if (!flying() || bringingDown_ || !pilot_.canDive()) return false;
        pilot_.landing = false;
        return pilot_.diving = true;
    }
    bool diveLanded(Vec3f &at) {
        if (!dived_) return false;
        at = *dived_;
        dived_.reset();
        return true;
    }
    /// A few words on the screen, for a press that a rule refused. The same words not again for a while.
    void hint(const std::string &text, ULONGLONG now) {
        if (text == hinted_ && now - hintedAt_ < 4000) return;
        hinted_ = text, hintedAt_ = now, hint_ = text;
    }
    std::string takeHint() { return std::exchange(hint_, {}); }
    /// The body as it is turned now (radians), for the eyes.
    std::optional<BodyAxes> axes(const Ped &ped) const {
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
        if (!returned() || !finite(at)) return std::nullopt;
        const Body *in = powerGate.local && me_.ped == ped ? &me_ : nullptr;
        for (const auto &[entity, o] : others_) if (o.body.ped == ped) in = &o.body;
        if (in && in->lean.taken() > 0.f) {  // the ped stands upright, the bones lie
            constexpr float rad = std::numbers::pi_v<float> / 180.f;
            const auto a = in->lean.seen();
            return axesOf({at.x, at.y, at.z}, a.pitch * rad, a.roll * rad, in->heading);
        }
        const Vector3 r = ENTITY::GET_ENTITY_ROTATION(ped, 2);
        const float k = units_.scale ? units_.scale : 1.f;
        if (returned() && finite(r)) return axesOf({at.x, at.y, at.z}, r.x / k, r.y / k, r.z / k);
        const float h = ENTITY::GET_ENTITY_HEADING(ped);
        return axesOf({at.x, at.y, at.z}, 0, 0, returned() && std::isfinite(h) ? h : 0.f);
    }
    /// How far below that point the ground is, when it is within `reach`.
    std::optional<float> ground(const Vec3f &a, float reach, const Ped &through) { return see(a, {a.x, a.y, a.z - reach}, through); }
    const std::optional<anim::Clip> &punchClip() const { return punchClip_; }
    power::Move takeMoveAsked() { return std::exchange(moveAsked_, power::Move::none); }
    /// What a player's body does now, nullptr: nothing of ours. 0: the local player. For whatever poses it.
    const power::Motion *motion(uint64_t who) const {
        const auto it = motions_.find(who);
        return it == motions_.end() ? nullptr : &it->second.tracker.now();
    }
    /// The server's word on a move. This player's own began with the key (begins()).
    void act(uint64_t who, power::Act what, float agoS, float contactS) {
        auto &t = motions_[who].tracker;
        if (!who && std::exchange(begun_, power::Act::none) == what && t.now().act == what && t.now().actS < 1.5f) return;
        t.act(what, agoS, contactS);
    }
    void begins(power::Act what, float contactS) { motions_[0].tracker.act(what, 0, contactS), begun_ = what; }
    /// Where that act goes, radians as the game's.
    void aimAct(uint64_t who, float heading, float pitch) {
        constexpr float degrees = 180.f / std::numbers::pi_v<float>;
        if (const auto it = motions_.find(who); it != motions_.end()) it->second.tracker.aimAct(-heading * degrees, pitch * degrees);
    }
    void uprights(std::vector<uint64_t> who) { uprights_ = std::move(who); }
    /// Another place in one step (a gate), in the air too. The camera goes along.
    bool stepTo(const Ped &ped, const Vec3f &to, float heading) {
        if (powerGate.local) {  // the next frame puts the body there
            pilot_.at = to, pilot_.velocity = {}, pilot_.heading = heading;
            if (cam_.shown()) cameraAway(GetTickCount64());
        }
        if (!usable(kSetCoords)) return false;
        vh::invoke<void>(kSetCoords, ped, Vector3{to.x, to.y, to.z}, FALSE, FALSE, FALSE, -1.f);
        if (!worked(kSetCoords, "SET_ENTITY_COORDS_NO_OFFSET")) return false;
        ENTITY::SET_ENTITY_HEADING(ped, heading);
        return (void)returned(), true;
    }
    std::string takeHexAsked() { return std::exchange(hexAsked_, {}); }
    bool takePoseAsked() { return std::exchange(poseAsked_, false); }
    void held(uint64_t who, power::Held what, power::Dir half, float up) { motions_[who].tracker.hold(what, half, up); }
    void heldNothing(uint64_t who) { if (const auto it = motions_.find(who); it != motions_.end()) it->second.tracker.letGo(); }
    /// Last, after the strength and the beam hosts: everybody who is not in the air.
    void motions(const RemoteReservations &remotes) {
        const float dt = lastDt_;
        const Vector3 me = ENTITY::GET_ENTITY_COORDS(PLAYER::PLAYER_PED_ID(), FALSE);
        const bool meKnown = returned() && finite(me);
        if (usable_ && beam_) motions_.try_emplace(0);
        for (uint32_t i = 0; usable_ && i < r_.count; ++i)
            if (r_.slots[i].active) motions_.try_emplace(r_.slots[i].entity);
        for (auto it = motions_.begin(); it != motions_.end();) {
            auto &[who, m] = *it;
            Ped ped{};
            uint64_t ticket{}, model{};
            Vector3 near_{};
            const bool there = !who ? (ped = PLAYER::PLAYER_PED_ID(), returned() && ped.valid())
                                    : remotes.replicaOf(who, ticket, near_, model) && ticket && RemoteReservations::replicaHandle(ticket, ped) == 1;
            const Vector3 at = there ? ENTITY::GET_ENTITY_COORDS(ped, FALSE) : Vector3{};
            const float heading = there ? ENTITY::GET_ENTITY_HEADING(ped) : 0.f;
            if (!there || !returned() || !finite(at) || !std::isfinite(heading) || (!usable_ && !m.stepped)) { it = motions_.erase(it); continue; }
            constexpr float degrees = 180.f / std::numbers::pi_v<float>;
            const auto *slot = who ? r_.find(who) : nullptr;
            m.aim.beam = who ? slot && (slot->active & PowerState::beam) && slot->aims : beam_;
            if (m.aim.beam) m.aim.aimYawDeg = -(who ? slot->aimHeading : beamHeading_) * degrees, m.aim.aimPitchDeg = (who ? slot->aimPitch : beamPitch_) * degrees;
            if (!m.stepped) {
                if (m.known && dt > 0.f) {
                    const float k = 1.f - std::exp(-dt / .08f);
                    const Vec3f v{(at.x - m.was.x) / dt, (at.y - m.was.y) / dt, (at.z - m.was.z) / dt};
                    if (std::hypot(v.x, v.y, v.z) < 60.f) m.speed = {m.speed.x + (v.x - m.speed.x) * k, m.speed.y + (v.y - m.speed.y) * k, m.speed.z + (v.z - m.speed.z) * k};
                }
                auto in = m.aim;
                in.upright = upright(who);
                in.vx = m.speed.x, in.vy = m.speed.y, in.vz = m.speed.z, in.headingDeg = -heading * degrees;
                track(m, who, in, dt);
            } else m.speed = {};
            m.stepped = false, m.known = true, m.was = at;
            const uint64_t key = HeroPoseHost::keyOf(who);
            const auto &n = m.tracker.now();
            if (bonesWanted_ && !bonesCut_ && (!who || (meKnown && std::hypot(at.x - me.x, at.y - me.y, at.z - me.z) < posedM))) {
                if (!poses_.show(key, ped, m.animator.now(), {m.going.x, m.going.y, m.going.z}) && n.act == power::Act::pose) poses_.stand(key, ped, hero::Move::pose, n.actId);
            } else if (n.act == power::Act::pose) poses_.stand(key, ped, hero::Move::pose, n.actId);
            if (bonesCut_) poses_.cut(key);
            // Its movement plays to its end; a new one that begins meanwhile goes on from there.
            const bool idle = m.tracker.idle() && !m.aim.beam;
            m.idleS = idle ? m.idleS + dt : 0.f;
            m.restS = idle && m.animator.base() == hero::Move::none && m.animator.over() == hero::Move::none ? m.restS + dt : 0.f;
            if (m.restS > .3f || m.idleS > 3.f) it = motions_.erase(it);
            else ++it;
        }
        bonesCut_ = false;
    }
    // ---- for power_beam_host.inl ----
    /// Where the picture is seen from: our camera while it is shown, else the game's.
    std::optional<Vector3> viewedFrom() const {
        if (cam_.shown()) return Vector3{camEye_.x, camEye_.y, camEye_.z};
        const Vector3 v = CAM::GET_GAMEPLAY_CAM_COORD();
        return returned() && finite(v) ? std::optional(v) : std::nullopt;
    }
    bool holding() const { return holding_; }
    bool canSee() const { return !probeOff_; }
    /// How far from `a` toward `b` until something stands in the way, not counting that body.
    std::optional<float> see(const Vec3f &a, const Vec3f &b, const Ped &through) {
        const auto hit = probe(a, b, through);
        return hit ? std::optional(hit->distance) : std::nullopt;
    }
    bool beamAsked(ULONGLONG now) const { return now < beamAskedUntil_; }
    void setBeam(bool on, float heading, float pitch, float reach, ULONGLONG now) {
        beamHeading_ = heading, beamPitch_ = pitch, beamReach_ = reach;
        if (on == beam_) return;
        beam_ = on;
        ++serial_;
        if (!active_ && !holding_) since_ = now;
        nextPublish_ = 0;
    }
    void setHolding(bool on, ULONGLONG now) {
        if (on == holding_) return;
        holding_ = on;
        ++serial_;
        if (!active_) since_ = now;
        nextPublish_ = 0;
    }
    /// After it, every frame. `blocked`: the keys belong to a page, the chat, the phone. True: call again next frame.
    bool frame(const CharacterCapture &capture, RemoteReservations &remotes, const PowerBlock &block) {
        const auto now = GetTickCount64();
        const auto us = presentationMicros();
        const float dt = lastUs_ && us > lastUs_ ? std::min(float(us - lastUs_) / 1e6f, .1f) : 0.f;
        lastUs_ = us;
        lastDt_ = dt;
        if (cam_.shown() && camBeatUntil_) {  // the beat of a landing: the camera follows the player, who may walk on
            const Vector3 at = ENTITY::GET_ENTITY_COORDS(PLAYER::PLAYER_PED_ID(), FALSE);
            if (!returned() || !finite(at) || now >= camBeatUntil_ || std::hypot(at.x - camStood_.x, at.y - camStood_.y, at.z - camStood_.z) > 6.f) cameraAway(now);
            else camStood_ = {at.x, at.y, at.z}, aimCamera(dt);
        }
        cam_.drop(now);
        settle(now);
        if (lander_.busy()) (void)lander_.step(clips_, PLAYER::PLAYER_PED_ID(), now);
        powerKeys.wanted = usable_ && r_.powers != 0;
        if (!keyTapsRun) powerKeys.sample([front = !block.by && gameInFront()](int vk) { return front && (GetAsyncKeyState(vk) & 0x8000) != 0; }, now);
        if (!usable_ && !powerGate.local && others_.empty()) { holdArms(false); return !landed_.empty() || cam_.held() || limpOff_; }
#ifdef SIXM_ANIM_TEST
        testFile(now);
#endif
        if (block.dark) beamAskedUntil_ = 0;
        local(capture, block, now, dt);
        if (holding_ || beam_ || powerGate.local) powerGate.used(now);
        replicas(remotes, dt, now);
        publish(capture, now);
        return powerGate.local || !others_.empty() || !motions_.empty() || !landed_.empty() || cam_.held() || limpOff_ || (usable_ && r_.powers != 0);  // the keys are read every frame
    }
};
