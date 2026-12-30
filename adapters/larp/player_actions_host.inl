// SixM Online player actions in the game (F8 > Online > Players > a player; online.chat): the GPS waypoint, Teleport to
// Player and the Spectate camera, from the presentation record (shared/presentation_record.hpp 14; the server's own
// positions, in the game's frame). Included by vicehook_callback.cpp on the ViceHook script fiber, after
// replica_peds.inl. Placement and camera math: player_actions.hpp (tested headless).
//
//   * Waypoint: _SET_NEW_WAYPOINT_AT_COORD once per serial while fresh (10 s).
//   * Teleport: once per serial while fresh (30 s). The spot behind the target (teleportSpot); the player, or the car
//     they drive. The streaming focus goes there first (SET_FOCUS_POS_AND_VEL, as SharedSpawn's far placement); after
//     4 s without collision the player waits at the spot frozen until it loads (20 s at most). Teleport protection
//     (player_shield.hpp) for the whole placement and 15 s after; the server sees the jump and protects too (combat).
//   * Spectate: while the record says so. The player's own ped is frozen, hidden and protected; a script camera stands
//     behind the spectated player (their replica when this game has it, which the server streams to it because the
//     spectator's interest follows them, else the server's position every 0.5 s) and glides after them; the streaming
//     focus follows them (focusDue). It ends when the record does (Backspace and Stop Spectating go through the menu and
//     the server), and the player gets control back once the ground under them is loaded again.
class PlayerActionsHost {
    static constexpr uint64_t kSetWaypoint = 0x43D5F41AED047FF0ull;      // _SET_NEW_WAYPOINT_AT_COORD
    static constexpr uint64_t kCreateCamera = 0x15B993B9A8320786ull;     // CREATE_CAMERA(Hash, BOOL) -> int
    static constexpr uint64_t kSetCamParams = 0x47C2B2F55B844000ull;     // SET_CAM_PARAMS
    static constexpr uint64_t kRenderScriptCams = 0x1B6BD1B0CCD7EE98ull; // RENDER_SCRIPT_CAMS
    static constexpr uint64_t kDestroyCam = 0x2802AEBAB1981F49ull;       // DESTROY_CAM
    static constexpr uint64_t kCutscenePlaying = 0x5729033625EDA6F2ull;  // IS_CUTSCENE_PLAYING
    static constexpr Hash kScriptedCamera = 0x019286A9u;                 // joaat("default_scripted_camera")

    uint64_t session_{};
    uint32_t waypointDone_{}, teleportDone_{};

    struct Teleport {
        bool active{};
        Entity moved{};          ///< the player, or the car they drive
        bool vehicle{};
        ActionPoint spot{}, theirs{};  ///< where the player goes, and where the other player stands
        float heading{};
        ULONGLONG started{}, deadline{};
        bool focused{}, held{};
    } tp_;

    struct Spectate {
        bool active{};
        uint32_t serial{};
        uint64_t entity{};
        Ped self{};
        int cam{};
        bool camMade{}, focused{}, eyeSet{}, releasing{};
        ActionPoint focusAt{}, eye{}, last{}, look{};
        float heading{};  ///< the followed heading, turned smoothly (spectateTurn)
        uint64_t lastUs{};  ///< QPC time of the last camera frame: GetTickCount64 steps by 15.6 ms, so glides stuttered
        ULONGLONG focusSetAt{}, lastFrame{}, releaseUntil{};
        char name[48]{};
        SpectateSource source{};
    } sp_;

    static bool cutscene() {
        const BOOL c = vh::invoke<BOOL>(kCutscenePlaying);
        return !returned() || c;
    }

    // ---- teleport ----------------------------------------------------------------------------------------------------
    void endTeleport(const char *why) {
        if (!tp_.active) return;
        if (tp_.focused) STREAMING::CLEAR_FOCUS();
        if (tp_.held && tp_.moved.valid()) ENTITY::FREEZE_ENTITY_POSITION(tp_.moved, FALSE);
        playerShield.protect(GetTickCount64());
        tp_ = {};
        logLine(why);
    }
    void startTeleport(const PresentationRecord &r, const CharacterCapture &capture, ULONGLONG now) {
        endTeleport("SixM teleport: replaced by a newer one");
        const auto ped = PLAYER::PLAYER_PED_ID();
        if (!returned() || !ped.valid() || ped != capture.last) { logLine("SixM teleport declined: no player character"); return; }
        Entity moved = ped;
        bool vehicle = false;
        const BOOL in = PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE);
        if (returned() && in) {
            const auto v = PED::GET_VEHICLE_PED_IS_USING(ped, FALSE);
            if (returned() && v.valid()) { moved = v; vehicle = true; }
        }
        landing.stop();
        tp_.active = true;
        tp_.moved = moved;
        tp_.vehicle = vehicle;
        tp_.spot = teleportSpot(r.teleportAt.x, r.teleportAt.y, r.teleportAt.z, r.teleportHeading, vehicle, r.teleportExact != 0);
        tp_.theirs = {r.teleportAt.x, r.teleportAt.y, r.teleportAt.z};
        tp_.heading = r.teleportHeading;
        tp_.started = now;
        tp_.deadline = now + 20000;
        playerShield.protect(now);
        logLine(vehicle ? "SixM teleport: taking the player and their car to the other player"
                        : "SixM teleport: taking the player to the other player");
    }
    void stepTeleport(const CharacterCapture &capture, ULONGLONG now) {
        if (!tp_.active) return;
        playerShield.protect(now);  // for as long as it runs, and 15 s past its end
        if (!capture.available || now >= tp_.deadline) { endTeleport("SixM teleport ended: the ground there did not load in 20 s"); return; }
        const auto ped = PLAYER::PLAYER_PED_ID();
        if (!returned() || ped != capture.last) { endTeleport("SixM teleport cancelled: the player character changed"); return; }
        const bool dead = ENTITY::IS_ENTITY_DEAD(ped);
        if (!returned() || dead || cutscene()) return;  // the game's own death or scene first, within the deadline
        const Vector3 at{tp_.spot.x, tp_.spot.y, tp_.spot.z};
        if (!tp_.focused) {
            STREAMING::SET_FOCUS_POS_AND_VEL(at, Vector3{0.f, 0.f, 0.f});
            tp_.focused = returned();
        }
        const auto collision = collisionAt(at);
        if (collision == Collision::unavailable) { endTeleport("SixM teleport declined: collision query unavailable"); return; }
        if (collision == Collision::waiting) {
            if (!tp_.held && now - tp_.started > teleportHoldAfterMs) {
                ENTITY::SET_ENTITY_COORDS_NO_OFFSET(tp_.moved, Vector3{at.x, at.y, at.z + 1.f}, FALSE, FALSE, FALSE, -1.f);
                if (returned()) {
                    ENTITY::FREEZE_ENTITY_POSITION(tp_.moved, TRUE);
                    tp_.held = returned();
                    logLine("SixM teleport: holding the player at the other player while the ground loads");
                }
            }
            return;
        }
        if (tp_.held) ENTITY::FREEZE_ENTITY_POSITION(tp_.moved, FALSE);
        tp_.held = false;
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(tp_.moved, at, FALSE, FALSE, FALSE, -1.f);
        if (!returned()) { endTeleport("SixM teleport declined: coordinate setter failed"); return; }
        ENTITY::SET_ENTITY_HEADING(tp_.moved, tp_.heading);
        if (tp_.vehicle) ENTITY::SET_ENTITY_VELOCITY(tp_.moved, Vector3{0.f, 0.f, 0.f});
        landing.begin(tp_.moved, at, {tp_.theirs.x, tp_.theirs.y, tp_.theirs.z}, now);
        endTeleport(tp_.vehicle ? "SixM teleport: placed with the car beside the other player" : "SixM teleport: placed beside the other player");
    }

    // ---- spectate ----------------------------------------------------------------------------------------------------
    void startSpectate(const PresentationRecord &r, const CharacterCapture &capture, ULONGLONG now) {
        endSpectate("SixM spectate: switching player", now);
        sp_.releasing = false;
        const auto ped = PLAYER::PLAYER_PED_ID();
        if (!returned() || !ped.valid() || ped != capture.last) return;
        sp_.active = true;
        sp_.serial = r.spectateSerial;
        sp_.entity = r.spectateEntity;
        sp_.self = ped;
        std::memcpy(sp_.name, r.spectateName, sizeof sp_.name);
        sp_.name[sizeof sp_.name - 1] = 0;
        ENTITY::FREEZE_ENTITY_POSITION(ped, TRUE);
        ENTITY::SET_ENTITY_VISIBLE(ped, FALSE);
        playerShield.protect(now);
        sp_.cam = vh::invoke<int>(kCreateCamera, kScriptedCamera, TRUE);
        sp_.camMade = returned() && sp_.cam > 0;
        sp_.lastFrame = now;
        char line[128];
        std::snprintf(line, sizeof line, "SixM spectate: following %s (entity %llu)%s", sp_.name, (unsigned long long)sp_.entity,
                      sp_.camMade ? "" : "; no script camera on this build, the game camera stays");
        logLine(line);
    }
    void endSpectate(const char *why, ULONGLONG now) {
        if (!sp_.active) return;
        if (sp_.camMade) {
            vh::invoke<void>(kRenderScriptCams, FALSE, TRUE, 600, TRUE, FALSE, 0);
            vh::invoke<void>(kDestroyCam, sp_.cam, FALSE);
        }
        if (sp_.focused) STREAMING::CLEAR_FOCUS();
        if (sp_.self.valid()) ENTITY::SET_ENTITY_VISIBLE(sp_.self, TRUE);
        playerShield.protect(now);
        // Frozen until the ground under the player is loaded again (the focus was elsewhere), 8 s at most.
        const Ped self = sp_.self;
        sp_ = {};
        sp_.self = self;
        sp_.releasing = self.valid();
        sp_.releaseUntil = now + 8000;
        logLine(why);
    }
    void stepRelease(ULONGLONG now) {
        if (!sp_.releasing) return;
        playerShield.protect(now);
        bool ready = now >= sp_.releaseUntil;
        if (!ready) {
            const Vector3 at = ENTITY::GET_ENTITY_COORDS(sp_.self, FALSE);
            ready = !returned() || collisionAt(at) != Collision::waiting;
        }
        if (!ready) return;
        ENTITY::FREEZE_ENTITY_POSITION(sp_.self, FALSE);
        sp_.releasing = false;
        sp_.self = {};
        logLine("SixM spectate: the player has control again");
    }

  public:
    bool spectating() const { return sp_.active; }

    /// Every tick: the waypoint, the teleport, starting and ending spectate.
    void update(const CharacterCapture &capture, const PresentationRecord *r) {
        const auto now = GetTickCount64();
        if (!r || r->session != session_) {
            endTeleport("SixM teleport cancelled: the session ended");
            endSpectate("SixM spectate ended: the session ended", now);
            session_ = r ? r->session : 0;
            waypointDone_ = teleportDone_ = 0;
        }
        stepRelease(now);
        if (!r) return;
        auto fresh = [&](uint64_t stamp, uint64_t limit) { return stamp && stamp <= now && now - stamp <= limit; };
        if (r->waypointSerial != waypointDone_) {
            waypointDone_ = r->waypointSerial;
            if (r->waypointAt.set && fresh(r->waypointStamp, 10000)) {
                vh::invoke<void>(kSetWaypoint, r->waypointAt.x, r->waypointAt.y, r->waypointAt.z, 0);
                logLine(returned() ? "SixM player waypoint set" : "SixM player waypoint: _SET_NEW_WAYPOINT_AT_COORD did not return");
            }
        }
        if (r->teleportSerial != teleportDone_) {
            teleportDone_ = r->teleportSerial;
            if (r->teleportAt.set && fresh(r->teleportStamp, teleportFreshMs) && capture.available) {
                if (sp_.active) endSpectate("SixM spectate ended: teleporting", now);
                startTeleport(*r, capture, now);
            }
        }
        stepTeleport(capture, now);
        const bool wanted = r->spectateActive && capture.available && !tp_.active;
        if (wanted && (!sp_.active || sp_.serial != r->spectateSerial)) startSpectate(*r, capture, now);
        else if (!wanted && sp_.active) endSpectate("SixM spectate ended", now);
        if (sp_.active && r->spectateEntity) sp_.entity = r->spectateEntity;
    }

    /// Every frame while spectating: the camera, the focus, the hint. True while it needs frames.
    bool frame(const CharacterCapture &capture, const RemoteReservations &remotes, const PresentationRecord *r) {
        if (!sp_.active || !r) return false;
        const auto now = GetTickCount64();
        playerShield.protect(now);
        uint64_t ticket = 0, model = 0;
        Vector3 replica{};
        float replicaHeading = 0.f;
        const bool haveReplica = sp_.entity && remotes.replicaOf(sp_.entity, ticket, replica, model, &replicaHeading) && ticket;
        sp_.source = spectateSource(haveReplica, r->spectateAt.set != 0);
        ActionPoint target{};
        float heading = r->spectateHeading;
        if (sp_.source == SpectateSource::replica) {
            // The replica as the game draws it this frame, and its own heading (in a car: the car's), not the server's
            // heading of up to 0.5 s ago (0.2.41.1: "spectating is super laggy").
            target = {replica.x, replica.y, replica.z};
            if (std::isfinite(replicaHeading)) heading = replicaHeading;
        } else if (sp_.source == SpectateSource::server) target = {r->spectateAt.x, r->spectateAt.y, r->spectateAt.z};
        else return true;  // nothing known yet: the first position comes with the server's next update
        sp_.last = target;
        const uint64_t nowUs = presentationMicros();
        const float dtMs = sp_.eyeSet && sp_.lastUs && nowUs > sp_.lastUs ? float(nowUs - sp_.lastUs) / 1000.f : 0.f;
        // Looked at: the replica exactly (it moves every frame); the server's point (every 0.5 s) glided, never cut.
        sp_.look = !sp_.eyeSet || sp_.source == SpectateSource::replica ? target : spectateGlide(sp_.look, target, dtMs);
        sp_.heading = sp_.eyeSet ? spectateTurn(sp_.heading, heading, dtMs) : heading;
        if (focusDue(sp_.focusAt, target, sp_.focusSetAt, now, sp_.focused)) {
            STREAMING::SET_FOCUS_POS_AND_VEL(Vector3{target.x, target.y, target.z}, Vector3{0.f, 0.f, 0.f});
            sp_.focused = returned() || sp_.focused;
            sp_.focusAt = target;
            sp_.focusSetAt = now;
        }
        if (!sp_.camMade) return true;
        const ActionPoint want = spectateEye(sp_.look.x, sp_.look.y, sp_.look.z, sp_.heading);
        // A shorter glide than before (150 ms, was 250): the eye follows a driven car closely instead of trailing it.
        sp_.eye = sp_.eyeSet ? spectateGlide(sp_.eye, want, dtMs, 150.f) : want;
        sp_.lastFrame = now;
        sp_.lastUs = nowUs;
        const SpectateShot shot = spectateShot(sp_.eye, sp_.look.x, sp_.look.y, sp_.look.z);
        const CreatorCamRotation rot = creatorCamRotation(CreatorShot{shot.x, shot.y, shot.z, shot.pitch, shot.yaw, spectateFov});
        vh::invoke<void>(kSetCamParams, sp_.cam, Vector3{shot.x, shot.y, shot.z}, Vector3{rot.pitch, rot.roll, rot.yaw}, spectateFov,
                         0, 1, 1, 2, FALSE, FALSE);
        if (!sp_.eyeSet) {
            vh::invoke<void>(kRenderScriptCams, TRUE, TRUE, 600, TRUE, FALSE, 0);
            sp_.eyeSet = true;
        }
        (void)capture;
        char text[128];
        std::snprintf(text, sizeof text, "Spectating %s   Backspace: stop   F8: menu", sp_.name[0] ? sp_.name : "a player");
        boxes::looseLine(text, .5f, .90f);
        return true;
    }
};
