// SixM Online minigolf in the game (server/examples/online.minigolf, adapters/larp/golf_records.hpp). Included on the
// ViceHook game script fiber by vicehook_callback.cpp. The server owns the game; this only shows it and plays the local
// player's putt:
//   * the balls: one golf ball object per player (prop_am_golf_ball_01a), frozen where the server has it; another
//     player's shot is replayed along the path the server relays, then the ball rests where the server says;
//   * the putt, on the local player's turn: at the ball, hold the context key (E) for the power meter and release. The
//     ball is aimed where the character faces. The game's physics rolls a dynamic ball; when the game gives no ball
//     that rolls, the fallback putt (golf_putt.hpp) rolls it in code. The sampled path goes to the client
//     (GolfShotReport), which sends it to the server; the server's answer comes back as the shot event;
//   * the HUD: a square panel (course, hole, par, stroke, whose turn, time), the power bar, the prompt and the
//     scorecard between holes and at the end, drawn with ViceHook's overlay like the race panel.
// Every native operation is checked. A ball object that cannot be created turns ball objects off for the session
// (logged once) and the putt uses the fallback roll. Nothing here moves the player.
// Native evidence (minigolf.md probes G1-G4): object creation through ViceHook's spawnObject and SET_ENTITY_VELOCITY on
// a dynamic object are untested for golf balls in this build.
class GolfHost {
    static constexpr uint64_t kBallModel = 0x0CA1156CC57EFC26ull;  // murmur64("prop_am_golf_ball_01a")
    golf::Tuning tune{};
    GolfView v{};
    bool live{}, objectsFailed{}, objectsLogged{};
    uint64_t lastTurn{}, lastShotSerial{}, puttTurn{};  // lastTurn: the turn whose balls are placed; puttTurn: the one putted
    struct Ball {
        std::string name;
        Object obj{};
        GolfPoint at{};
        bool placed{}, hidden{};
    };
    std::vector<Ball> balls;
    // Replay of another player's shot.
    struct Replay { std::string name; std::vector<GolfPoint> path; uint64_t start{}; bool holed{}; GolfPoint rest{}; } replay;
    bool replaying{};
    // The local putt.
    enum class Putt { idle, charging, rolling, sent } putt = Putt::idle;
    uint64_t chargeStart{}, rollStart{}, lastSample{}, slowSince{}, sentAt{}, reportSerial{};
    float power{};
    std::vector<GolfPoint> samples;
    GolfPoint aimFrom{};
    bool physics{};
    float dirX{}, dirY{1};

    static bool ok() { return returned(); }
    static Vector3 vec(GolfPoint p) { return Vector3{p.x, p.y, p.z}; }
    static GolfPoint pt(Vector3 p) { return GolfPoint{p.x, p.y, p.z}; }

    void deleteObject(Object &o) {
        if (!o.valid()) return;
        const BOOL exists = ENTITY::DOES_ENTITY_EXIST(o);
        if (ok() && exists) {
            ENTITY::SET_ENTITY_AS_MISSION_ENTITY(o, TRUE, TRUE);
            Entity ref = o;  // the DELETE natives take the address of a reference and clear it
            ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&ref));
        }
        o = Object{};
    }
    Ball *find(const char *name) {
        for (auto &b : balls) if (b.name == name) return &b;
        return nullptr;
    }
    // A frozen ball at `at` for player `name`; nullptr when ball objects are off.
    Ball *place(const char *name, GolfPoint at, bool visible = true) {
        Ball *b = find(name);
        if (!b) { balls.push_back({name}); b = &balls.back(); }
        b->at = at;
        if (objectsFailed) return b;
        if (b->obj.valid()) {
            const BOOL exists = ENTITY::DOES_ENTITY_EXIST(b->obj);
            if (!ok() || !exists) b->obj = Object{};
        }
        if (!b->obj.valid()) {
            Object o{};
            if (!spawnObject(kBallModel, vec(at), &o) || !o.valid()) {
                objectsFailed = true;
                logLine("SixM minigolf: golf ball object not created (spawnObject); balls are not shown, putts use the fallback roll");
                return b;
            }
            b->obj = o;
            ENTITY::SET_ENTITY_AS_MISSION_ENTITY(o, TRUE, TRUE);
            if (!objectsLogged) { objectsLogged = true; logLine("SixM minigolf: golf ball object created"); }
        }
        ENTITY::FREEZE_ENTITY_POSITION(b->obj, TRUE);
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(b->obj, vec(at), FALSE, FALSE, FALSE, -1.f);
        ENTITY::SET_ENTITY_VISIBLE(b->obj, visible ? TRUE : FALSE);
        b->placed = true;
        b->hidden = !visible;
        return b;
    }
    void clearAll() {
        for (auto &b : balls) deleteObject(b.obj);
        balls.clear();
        replaying = false;
        putt = Putt::idle;
        lastTurn = 0;
    }
    bool read() {
        RecordChannel<GolfView> channel;
        GolfView next{};
        if (!channel.open(GetCurrentProcessId(), false) || !channel.transfer(next, false)) return false;
        const auto now = GetTickCount64();
        if (next.version != 1 || next.pid != GetCurrentProcessId() || !next.stamp || next.stamp > now || now - next.stamp > 5000)
            return false;
        next.course[sizeof(next.course) - 1] = next.shooter[sizeof(next.shooter) - 1] = next.shotBy[sizeof(next.shotBy) - 1] = 0;
        next.shotReason[sizeof(next.shotReason) - 1] = next.endReason[sizeof(next.endReason) - 1] = 0;
        if (next.ballCount > next.balls.size()) next.ballCount = std::uint32_t(next.balls.size());
        if (next.rowCount > next.rows.size()) next.rowCount = std::uint32_t(next.rows.size());
        if (next.shotPathCount > next.shotPath.size()) next.shotPathCount = std::uint32_t(next.shotPath.size());
        for (auto &b : next.balls) b.name[sizeof(b.name) - 1] = 0;
        for (auto &r : next.rows) r.name[sizeof(r.name) - 1] = 0;
        v = next;
        return true;
    }
    void report(bool holed, uint32_t durationMs) {
        RecordChannel<GolfShotReport> channel;
        GolfShotReport r{};
        r.pid = GetCurrentProcessId();
        r.connection = v.connection;
        r.serial = ++reportSerial;
        r.stamp = GetTickCount64();
        r.turn = puttTurn;
        r.holed = holed ? 1 : 0;
        r.durationMs = durationMs;
        r.count = golfThin(samples, samples.size(), r.path);
        if (!channel.open(GetCurrentProcessId(), false) || !channel.transfer(r, true))
            logLine("SixM minigolf: the putt could not be handed to the SixM client");
        putt = Putt::sent;
        sentAt = r.stamp;
        char line[160];
        std::snprintf(line, sizeof(line), "SixM minigolf: putt turn=%llu power=%.2f %s points=%u holed=%d ms=%u", (unsigned long long)puttTurn,
                      double(power), physics ? "physics" : "fallback", r.count, int(holed), durationMs);
        logLine(line);
    }
    // The local player's putt. Returns whether it needs every frame.
    bool stepPutt(const CharacterCapture &capture) {
        const auto now = GetTickCount64();
        if (putt == Putt::sent) {
            if (now - sentAt > 6000) putt = Putt::idle;  // no answer: the turn event decides
            return false;
        }
        if (!v.myTurn || v.turn == 0) { if (putt != Putt::rolling) putt = Putt::idle; }
        if (putt == Putt::idle || putt == Putt::charging) {
            if (!v.myTurn || !v.turn || !capture.available) { putt = Putt::idle; return false; }
            const auto ped = PLAYER::PLAYER_PED_ID();
            if (!ok()) return false;
            const BOOL inVehicle = PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE);
            if (!ok() || inVehicle) { putt = Putt::idle; return false; }
            const Vector3 me = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
            if (!ok()) return false;
            atBall = std::hypot(me.x - v.ball.x, me.y - v.ball.y) <= 1.6f && std::abs(me.z - v.ball.z) <= 2.0f;
            if (!atBall) { putt = Putt::idle; return true; }
            const bool held = contextKey.down && !keysBlocked;  // E or the pad's context button (context_key.hpp)
            if (putt == Putt::idle) {
                if (held) { putt = Putt::charging; chargeStart = now; }
                return true;
            }
            power = golf::meter(double(now - chargeStart), tune);
            if (held) return true;
            // Released: hit it where the character faces.
            const Vector3 f = ENTITY::GET_ENTITY_FORWARD_VECTOR(ped);
            if (!ok()) { putt = Putt::idle; return true; }
            const float len = std::hypot(f.x, f.y);
            if (len < 0.1f) { putt = Putt::idle; return true; }
            dirX = f.x / len; dirY = f.y / len;
            puttTurn = v.turn;
            aimFrom = v.ball;
            samples.assign(1, v.ball);
            rollStart = lastSample = now;
            slowSince = 0;
            physics = false;
            if (Ball *b = place(v.shooter, v.ball); b && b->obj.valid()) {
                ENTITY::FREEZE_ENTITY_POSITION(b->obj, FALSE);
                ENTITY::SET_ENTITY_DYNAMIC(b->obj, TRUE);
                ENTITY::SET_ENTITY_HAS_GRAVITY(b->obj, TRUE);
                ENTITY::SET_ENTITY_COLLISION(b->obj, TRUE, TRUE, TRUE);
                PHYSICS::ACTIVATE_PHYSICS(b->obj);
                const float s = power * tune.maxSpeed;
                ENTITY::SET_ENTITY_VELOCITY(b->obj, Vector3{dirX * s, dirY * s, 0.f});
                physics = ok();
            }
            if (!physics) return fallbackPutt();
            putt = Putt::rolling;
            return true;
        }
        // Rolling (physics): sample until the ball stops, drops into the cup or is lost.
        Ball *b = find(v.shooter[0] ? v.shooter : "");
        if (!b || !b->obj.valid()) return fallbackPutt();
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(b->obj, FALSE);
        const float speed = ENTITY::GET_ENTITY_SPEED(b->obj);
        if (!ok()) return fallbackPutt();
        const GolfPoint here = pt(at);
        // It never moved: this object does not roll. The fallback putt takes over from the ball.
        if (now - rollStart > 600 && golf::flat(here, aimFrom) < 0.02f && samples.size() <= 7) {
            logLine("SixM minigolf: the golf ball did not roll (SET_ENTITY_VELOCITY); using the fallback putt");
            place(v.shooter, aimFrom);
            return fallbackPutt();
        }
        if (now - lastSample >= uint64_t(tune.sampleMs)) { samples.push_back(here); lastSample = now; }
        const bool holed = golf::inCup(here, v.cup, tune);
        const bool lost = here.z < aimFrom.z - 3.f;
        if (speed < 0.05f) { if (!slowSince) slowSince = now; } else slowSince = 0;
        const bool stopped = slowSince && now - slowSince >= 500;
        if (holed || lost || stopped || now - rollStart >= uint64_t(tune.maxRollMs)) {
            if (holed) samples.push_back(v.cup);
            else if (golf::flat(samples.back(), here) > 0.01f) samples.push_back(here);
            if (samples.size() < 2) samples.push_back(here);
            ENTITY::FREEZE_ENTITY_POSITION(b->obj, TRUE);
            report(holed, uint32_t(now - rollStart));
        }
        return true;
    }
    bool fallbackPutt() {
        bool holed = false;
        uint32_t ms = 0;
        samples = golf::simulate(aimFrom, dirX, dirY, power, v.cup, holed, ms, tune);
        // The local ball shows the same roll as everyone else's replay.
        replay = {v.shooter, samples, GetTickCount64(), holed, samples.back()};
        replaying = true;
        report(holed, ms);
        return true;
    }
    bool atBall{};
    // Another player's shot (and the local one after a fallback putt): along the relayed path, 100 ms per segment.
    bool stepReplay() {
        if (!replaying) return false;
        const auto now = GetTickCount64();
        const auto &p = replay.path;
        const double t = double(now - replay.start) / tune.sampleMs;
        const std::size_t i = std::size_t(t);
        if (p.size() < 2 || i + 1 >= p.size()) {
            replaying = false;
            place(replay.name.c_str(), replay.rest, !replay.holed);
            return false;
        }
        const float f = float(t - double(i));
        place(replay.name.c_str(), GolfPoint{p[i].x + (p[i + 1].x - p[i].x) * f, p[i].y + (p[i + 1].y - p[i].y) * f,
                                             p[i].z + (p[i + 1].z - p[i].z) * f});
        return true;
    }
    void syncBalls() {
        // A new shot event: replay others' shots; the local ball rests where the server put it (an out-of-bounds or a
        // refused putt goes back).
        if (v.shotSerial != lastShotSerial) {
            lastShotSerial = v.shotSerial;
            if (v.shotYou) {
                if (putt == Putt::sent || putt == Putt::idle) putt = Putt::idle;
                if (!replaying) place(v.shotBy, v.shotRest, !v.shotHoled);
                else replay.rest = v.shotRest, replay.holed = v.shotHoled;
            } else if (v.shotPathCount >= 2) {
                replay = {v.shotBy, std::vector<GolfPoint>(v.shotPath.begin(), v.shotPath.begin() + v.shotPathCount), GetTickCount64(),
                          v.shotHoled != 0, v.shotRest};
                replaying = true;
            } else {
                place(v.shotBy, v.shotRest, !v.shotHoled);
            }
        }
        if (v.turn && v.turn != lastTurn) {
            lastTurn = v.turn;
            // Every ball on the hole, and the shooter's (on the tee before its first putt).
            for (auto &b : balls) b.placed = false;
            for (std::uint32_t i = 0; i < v.ballCount; ++i)
                if (!(replaying && replay.name == v.balls[i].name)) place(v.balls[i].name, v.balls[i].at);
            if (!(replaying && replay.name == v.shooter)) place(v.shooter, v.ball);
            for (auto &b : balls)
                if (!b.placed && !(replaying && replay.name == b.name) && b.obj.valid()) {
                    ENTITY::SET_ENTITY_VISIBLE(b.obj, FALSE);
                    b.hidden = true;
                }
        }
    }

    // ---- drawing: hud_boxes.hpp (boxes::golfing) ----

  public:
    ~GolfHost() = default;
    /// Each callback tick: the server's picture of the game, the balls.
    void update(const CharacterCapture &capture) {
        const bool now_live = read() && (v.active || v.lobby || (v.cardFinal && v.cardAt && GetTickCount64() - v.cardAt < 30000));
        if (!now_live) {
            if (live) { clearAll(); logLine("SixM minigolf: game over or client gone; balls removed"); }
            live = false;
            return;
        }
        if (!live) logLine("SixM minigolf: game view live");
        live = true;
        if (!v.active) {  // lobby or the final scorecard: no balls
            for (auto &b : balls) deleteObject(b.obj);
            balls.clear();
            replaying = false;
            putt = Putt::idle;
            return;
        }
        (void)capture;
        syncBalls();
    }
    /// Each frame while it returns true: the putt, the replay and the HUD.
    bool keysBlocked = false;  // the chat box is open (vicehook_callback.cpp): E typed there never putts (0.2.42 review)
    bool frame(const CharacterCapture &capture, bool blocked = false) {
        if (!live) return false;
        keysBlocked = blocked;
        const auto now = GetTickCount64();
        if (v.active) {
            stepPutt(capture);
            stepReplay();
            boxes::golfing::panel(v, now);
            if (v.myTurn && v.turn && (putt == Putt::charging || putt == Putt::idle)) boxes::golfing::putt(putt == Putt::charging, atBall, power);
        } else if (v.lobby) {
            boxes::golfing::panel(v, now);
        }
        boxes::golfing::card(v, now);
        return true;  // overlay drawing lasts one frame
    }
    void shutdown() { clearAll(); }
};
