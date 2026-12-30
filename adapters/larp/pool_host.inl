// SixM Online pool (8-ball, server resource online.pool), the game side. Included by vicehook_callback.cpp on the
// ViceHook script fiber, after CreatorHost. Records and table maths: pool_records.hpp.
//
// The server runs the match; this module shows it on the game's own table with the engine's pool simulation (the
// natives the game's pool script uses):
//   * at a pool table the player sees the game-style prompt "E  Pool: play" (bottom right, as the apartment door's);
//     E, or F8 > Online > Pool > Play Here (PoolControl join), sends the table to the server (online.pool.join). The
//     table is the one the server says the player is near (online.pool.near, PoolState::near: its own list, so the
//     prompt does not depend on the game's lookup), else the one the game's lookup found (an unlisted table).
//     2026-12-16, nm2_1: the prompt came only from GET_CLOSEST_OBJECT_OF_TYPE, which is unverified in game and found
//     nothing there, silently; each table the server names now logs once what the lookup finds there;
//   * an auto-start countdown from the server (two players near one table) shows above the prompt, with E to play now;
//   * in a match (as a player, or as a spectator nearTable the table) the module finds the table entity the server names,
//     starts a simulation on it (_START_POOL_TABLE_SIMULATION, _SET_POOL_TABLE_OBJECT), makes 16 balls of the game's
//     own models and racks them (_PLACE_POOL_BALLS false), or puts them where the server's layout says (entity
//     positions, then _PLACE_POOL_BALLS true);
//   * on the shooter's game the cue follows the aim (_SET_POOL_CUE_HEADING, _SET_POOL_CUE_STRIKE_OFFSET,
//     _SET_POOL_TABLE_CUE_ACTIVE): Left/Right turn it (Shift: fine), holding E fills the power and letting go shoots
//     (online.pool.strike), as the minigolf putt; the F8 page does the same with spin and English, and its Aim wins
//     while it is open;
//   * when the server's snapshot carries the shot (phase rolling), every game here plays it with _HIT_POOL_CUE_BALL
//     and the same values, watches the balls until they stop (PoolShotWatch: first ball hit, pocketed), and the
//     shooter's game reports the result (online.pool.result); the opponent's game reports what its replay did
//     (online.pool.witness). The next snapshot's layout is then put on every table, so replays that differ converge;
//   * a top-down table camera (on for the two players, Camera toggles it) and a square HUD box with the players, their
//     groups, whose shot it is and the clock.
// Everything this module made (balls, simulation, camera) goes when the match ends, the record goes stale or the
// client stops relaying. The table entity is the world's and is never touched beyond the simulation.
//
// The table's collision (2026-12-16, table ds_2, VODKA 0.7.6: walking into it went straight through it). Many of
// the game's tables stand in rooms of the ordinary map that were dressed to be seen, not entered (no door entity, a
// sealed room, a floor only a scripted lift reaches: online.pool config.toml, the door notes), and the game's own
// pool script only ever plays at tables the world-event system hands it. Before a table is offered (the prompt, Play
// Here) or used for a match, this module checks the game's table entity has collision (DOES_ENTITY_HAVE_PHYSICS, not
// GET_ENTITY_COLLISION_DISABLED) after asking for collision there; if it has none, it places SixM's own table of the
// same model exactly there (spawnObject, frozen, with collision) and uses that one: a player can stand at it and the
// balls lie on a solid cloth. Every outcome is one log line ("SixM pool: table at ..."). SixM's table goes when the
// player is 40 m away with no match at it. Where the game's lookup finds no table at all at the match's table (the
// server's point), SixM places its own there after 3 s in the same way, so a match can be played at a listed table
// whatever the lookup does.
//
// The context key (E): while the pool prompt shows, or the player plays a match, the pool hall door's prompt at the
// same spot is held back (poolHoldsContextKey, read by NativePresenter::drawDoor): one key, one meaning. Step back
// from the table to see "Leave Pool hall". (poolHoldsContextKey is declared in vicehook_callback.cpp, before the
// presenter.)
//
// Beside a table one cannot reach (2026-12-16, ds_4: next to it behind the hall's glass, in the building next
// door, out of the prompt's range): the table the server says the player is near goes to the pool hall door
// (poolNearTable), which offers "E  Enter Pool hall" there unless the player came in through its door. The table's
// own prompt is measured flat (2D, poolPromptRadius) with a height window (poolPromptHeight) around the server's
// table, so a slightly different floor height never hides it.

class PoolHost {
    static constexpr uint64_t kClosestObject = 0xB6C9BC961EBC05DDull;  // GET_CLOSEST_OBJECT_OF_TYPE(Vector3, float, key, BOOL, BOOL, BOOL)
    static constexpr uint64_t kStartSim = 0x55BA386B4D608246ull;       // _START_POOL_TABLE_SIMULATION() -> int
    static constexpr uint64_t kSetTable = 0xC8F5969A8EA2F52Bull;       // _SET_POOL_TABLE_OBJECT(Entity, int)
    static constexpr uint64_t kSetBall = 0x031736BF9126F80Dull;        // _SET_POOL_TABLE_BALL_OBJECT(Object, int ball, int)
    static constexpr uint64_t kPlaceBalls = 0x0C684A9E1350568Eull;     // _PLACE_POOL_BALLS(int, BOOL fromEntities)
    static constexpr uint64_t kCueHeading = 0x412FBFBBAD843E28ull;     // _SET_POOL_CUE_HEADING(int, float deg)
    static constexpr uint64_t kStrikeOffset = 0xFBEE0B72DA4A38F0ull;   // _SET_POOL_CUE_STRIKE_OFFSET(int, Vector2)
    static constexpr uint64_t kCueActive = 0x1447D878C2BBC92Cull;      // _SET_POOL_TABLE_CUE_ACTIVE(int, BOOL)
    static constexpr uint64_t kAiming = 0x29D7CBBB791D763Full;         // _SET_POOL_AIMING_ENABLED(int, BOOL)
    static constexpr uint64_t kBallAlongCue = 0x6C2973E1EC132C3Dull;   // _GET_BALL_ALONG_POOL_CUE_DIRECTION(int, f, f, f, Any*)
    static constexpr uint64_t kHit = 0x18CF65CAE4C1D544ull;            // _HIT_POOL_CUE_BALL(int, angle, power, spin, Ped)
    static constexpr uint64_t kPocket = 0xD542F43AAF6245E2ull;         // _GET_POCKET_POSITION_ON_POOL_TABLE(int, int, Vector3*)
    static constexpr uint64_t kStopSim = 0x25FB18B92A6F2FE1ull;        // _STOP_SIMULATING_POOL_TABLE(int)
    static constexpr uint64_t kCreateCamera = 0x15B993B9A8320786ull;   // CREATE_CAMERA(Hash, BOOL) -> int
    static constexpr uint64_t kSetCamParams = 0x47C2B2F55B844000ull;   // SET_CAM_PARAMS
    static constexpr uint64_t kRenderScriptCams = 0x1B6BD1B0CCD7EE98ull;
    static constexpr uint64_t kDestroyCam = 0x2802AEBAB1981F49ull;
    static constexpr Hash kScriptedCamera = 0x019286A9u;               // joaat("default_scripted_camera")

    RecordChannel<PoolControl> controlChannel;
    RecordChannel<PoolStatus> statusChannel;
    bool channelsTried{}, channelsOpen{};
    PoolState st{};
    bool stFresh{};
    PoolControl ctl{};
    bool ctlFresh{};
    PoolStatus status{};
    uint64_t handledAction{};

    // The table to play on at one place: the game's (gameSolid) or SixM's own in its place (ownTable).
    struct Solid {
        enum State { idle, checking, gameSolid, verifying, ownTable, unknown };
        Entity world{};          // the game's table entity
        Object own{};            // SixM's table in its place
        uint64_t model{};
        Vector3 at{};
        float heading{};         // native units, copied as read
        State state{idle};
        ULONGLONG since{}, placedAt{};
    } solid;

    // The table the game's lookup found where the player stands (an unlisted table's prompt and Play Here).
    Entity nearTable{};
    uint64_t nearModel{};
    char nearWhy[96]{};
    ULONGLONG nextScan{};
    char lookupLogged[32]{};  // the server's table whose lookup result was logged last

    // Where the player is (each update) and the prompt: the table E joins.
    Vector3 pedAt{};
    bool pedOk{}, announced{};
    struct Prompt {
        bool on{}, fromServer{};
        Vector3 at{};
        float heading{};  // degrees
        uint64_t model{};
        char id[32]{};
    } prompt;
    char promptLogged[32]{};
    ULONGLONG joinPressedAt{};

    // The shooter's keys: E held fills the power (armed once E was up during this shot), let go shoots.
    bool eArmed{}, charging{};
    ULONGLONG chargeStart{}, lastKeyFrame{};
    float power{}, lastSpin{}, lastOx{}, lastOy{};

    // The match shown here.
    struct Match {
        uint64_t id{};
        Entity table{};
        float tableHeading{};  // degrees, from the entity
        int sim{-1};
        std::array<Object, poolBalls> balls{};
        int made{};            // balls made so far
        bool racked{}, ready{}, framed{};
        PoolFrame frame{};
        float surfaceZ{};
        uint64_t appliedRevision{};
        uint32_t playedShot{};
        bool watching{};
        ULONGLONG watchStart{};
        PoolShotWatch watch;
        uint32_t reportedShot{};
        uint32_t pendingStrike{};
        ULONGLONG lookedSince{}, nextLook{};
        bool cueOn{};
        float aim{};
        int cam{};
        bool camMade{}, camWanted{true};
        bool ownLogged{};      // "the lookup found no table: SixM places its own" logged
        char why[96]{};
    } m;

    // The newest request to the client.
    PoolRequest out{};
    bool outPending{};
    ULONGLONG outWritten{};
    uint64_t nextSerial{1};

    static Ped me() {
        const auto p = PLAYER::PLAYER_PED_ID();
        return returned() ? p : Ped{};
    }
    static bool exists(const Entity &e) { return e.valid() && ENTITY::DOES_ENTITY_EXIST(e) && returned(); }
    static Entity closest(Vector3 at, float radius, uint64_t model) {
        // world_settled.hpp: not while the place streams in, not in a frame another host asked in, never after a fault.
        if (!worldSettled().take(settled::pool, GetTickCount64())) return {};
        const auto e = vh::invoke<Entity>(kClosestObject, at, radius, model, FALSE, FALSE, FALSE);
        if (returned()) {
            closestObjectReturned("pool", model, exists(e));
            return e;
        }
        if (!worldSettled().off()) logLine("SixM pool: GET_CLOSEST_OBJECT_OF_TYPE did not return: no host asks the game for objects again in this game run");
        worldSettled().failed();
        return {};
    }
    static float headingDeg(const Entity &e) {
        const float r = ENTITY::GET_ENTITY_HEADING(e);
        return returned() ? creatorDegreesFromNative(r) : 0.f;  // this build: radians (creator_records.hpp)
    }

    static Vector3 coords(const Entity &e) {
        const Vector3 v = ENTITY::GET_ENTITY_COORDS(e, FALSE);
        return returned() ? v : Vector3{0.f, 0.f, -1000.f};
    }
    void logSolid(const char *what) const {
        const char *id = poolTableModelId(solid.model);
        char line[260];
        std::snprintf(line, sizeof line, "SixM pool: table at %.2f %.2f %.2f (%s): %s", solid.at.x, solid.at.y, solid.at.z,
                      id ? id : "unknown model", what);
        logLine(line);
    }
    void releaseSolid() {
        if (solid.own.valid()) removeBall(solid.own);  // the same careful delete as a ball
        solid = Solid{};
    }
    /// SixM's table placed by placeOwn, half a second on: kept when it has collision. Without collision it gives way to
    /// `game` (the game's table) when there is one, else it is used anyway (nothing better at that point).
    Entity verifyOwn(const Entity &game, ULONGLONG now) {
        if (!exists(solid.own)) { releaseSolid(); return {}; }
        if (now - solid.placedAt < 500) return {};
        const BOOL phys = ENTITY::DOES_ENTITY_HAVE_PHYSICS(solid.own);
        const bool ok = returned();
        if (ok && !phys && game.valid()) {
            logSolid("SixM's own table has no collision either (the model has none here): the game's table is used, "
                     "balls may not lie on it");
            removeBall(solid.own);
            solid.state = Solid::unknown;
            return game;
        }
        logSolid(!ok ? "SixM's own table is in place (its collision could not be read)"
                 : phys ? "SixM's own table is in place and has collision"
                        : "SixM's own table is in place without collision (no other table here): it is used");
        solid.state = Solid::ownTable;
        return solid.own;
    }
    /// Places SixM's table of `model` at `at` (heading in native units), frozen, with collision. False when the game
    /// would not make it.
    bool placeOwn(uint64_t model, Vector3 at, float headingNative, ULONGLONG now) {
        Object o{};
        if (!spawnObject(model, at, &o) || !o.valid()) return false;
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(o, TRUE, TRUE);
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(o, at, FALSE, FALSE, FALSE, -1.f);
        ENTITY::SET_ENTITY_HEADING(o, headingNative);
        ENTITY::FREEZE_ENTITY_POSITION(o, TRUE);
        ENTITY::SET_ENTITY_COLLISION(o, TRUE, TRUE, TRUE);
        solid.own = o;
        solid.placedAt = now;
        solid.state = Solid::verifying;
        return true;
    }
    /// The match's table where the game's lookup finds none at the server's point (`at`, heading in degrees as the
    /// server lists it): SixM's own table there, placed once. {} while it is placed and checked, or when it cannot be.
    Entity ownTableAt(uint64_t model, Vector3 at, float headingDeg, ULONGLONG now) {
        const bool same = solid.state != Solid::idle && !solid.world.valid() && solid.model == model &&
                          std::hypot(solid.at.x - at.x, solid.at.y - at.y) < 0.5f && std::fabs(solid.at.z - at.z) < 0.5f;
        if (!same) {
            releaseSolid();
            solid.model = model;
            solid.at = at;
            solid.heading = creatorNativeHeading(headingDeg);
            solid.state = Solid::checking;
            solid.since = now;
        }
        switch (solid.state) {
        case Solid::ownTable: return exists(solid.own) ? Entity(solid.own) : (releaseSolid(), Entity{});
        case Solid::verifying: return verifyOwn(Entity{}, now);
        case Solid::checking: break;
        default: return {};  // it could not be placed: the match waits (m.why says so)
        }
        if (collisionAt(at) == Collision::waiting && now - solid.since < 8000) return {};  // the floor streams in first
        if (!placeOwn(model, at, solid.heading, now)) {
            logSolid("the game's lookup finds no table here and SixM could not place its own");
            solid.state = Solid::unknown;
            return {};
        }
        char what[160];
        std::snprintf(what, sizeof what, "the game's lookup finds no table here: SixM places its own at the server's point "
                      "(heading %.1f)", headingDeg);
        logSolid(what);
        return {};
    }

    /// The table to stand at and play on in place of `found` (the game's table, or SixM's own already there): the game's
    /// when it has collision, else SixM's own of the same model in the same place. {} while it is being checked.
    Entity solidTable(const Entity &found, uint64_t model, ULONGLONG now) {
        if (!exists(found)) return {};
        if (solid.own.valid() && found == solid.own) return exists(solid.own) ? found : Entity{};
        if (found != solid.world) {
            // Another table near the one a match here is played on (two tables in one room): the match's keeps its place.
            if (m.id && m.table.valid() && (m.table == solid.world || m.table == solid.own)) return found;
            releaseSolid();
            solid.world = found;
            solid.model = model;
            solid.at = coords(found);
            solid.heading = ENTITY::GET_ENTITY_HEADING(found);
            if (!returned()) solid.heading = 0.f;
            solid.state = Solid::checking;
            solid.since = now;
        }
        switch (solid.state) {
        case Solid::gameSolid:
        case Solid::unknown: return found;
        case Solid::ownTable: return exists(solid.own) ? Entity(solid.own) : (releaseSolid(), Entity{});
        case Solid::verifying: return verifyOwn(found, now);
        default: break;
        }
        // Checking the game's table: collision asked for around it, then its physics read.
        const auto loaded = collisionAt(solid.at);
        const BOOL phys = ENTITY::DOES_ENTITY_HAVE_PHYSICS(found);
        const bool physOk = returned();
        const BOOL off = ENTITY::GET_ENTITY_COLLISION_DISABLED(found);
        const bool offOk = returned();
        if (!physOk || !offOk) {
            logSolid("its collision could not be read (DOES_ENTITY_HAVE_PHYSICS / GET_ENTITY_COLLISION_DISABLED did not "
                     "return): the game's table is used");
            solid.state = Solid::unknown;
            return found;
        }
        if (phys && !off) {
            char what[96];
            std::snprintf(what, sizeof what, "the game's table has collision (physics 1, collision off 0) after %llu ms",
                          static_cast<unsigned long long>(now - solid.since));
            logSolid(what);
            solid.state = Solid::gameSolid;
            return found;
        }
        // Collision may still be streaming in after a teleport or a door: give it 2 s.
        if (now - solid.since < 2000 || loaded == Collision::waiting) {
            if (now - solid.since < 8000) return {};
        }
        if (!placeOwn(model, solid.at, solid.heading, now)) {
            logSolid(phys ? "the game's table has its collision turned off and SixM could not place its own: the game's is used"
                          : "the game's table has no collision and SixM could not place its own: the game's is used");
            solid.state = Solid::unknown;
            return found;
        }
        char what[160];
        std::snprintf(what, sizeof what, "the game's table has no collision (physics %d, collision off %d) after %llu ms: SixM "
                      "places its own table of the same model there", phys ? 1 : 0, off ? 1 : 0,
                      static_cast<unsigned long long>(now - solid.since));
        logSolid(what);
        return {};
    }

    void send(PoolRequest r, ULONGLONG now) {
        r.version = 1;
        r.pid = GetCurrentProcessId();
        r.connection = st.connection;
        r.serial = (uint64_t(now) << 8) | (nextSerial++ & 0xFF);
        r.stamp = now;
        out = r;
        outPending = true;
        outWritten = 0;
        flush(now);
    }
    void flush(ULONGLONG now) {
        if (!outPending) return;
        if (st.ackSerial == out.serial && st.ackState >= PoolState::done) { outPending = false; return; }
        if (outWritten && now - outWritten < 1000) return;
        if (now - out.stamp > 4000) { outPending = false; return; }  // the client would refuse it as stale
        RecordChannel<PoolRequest> channel;
        if (channel.open(GetCurrentProcessId(), false) && channel.transfer(out, true)) outWritten = now;
    }

    // ---- the match's table ------------------------------------------------------------------------------------------
    void removeBall(Object &b) {
        if (!exists(b)) { b = {}; return; }
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(b, TRUE, TRUE);
        Entity ref = b;
        OBJECT::DELETE_OBJECT(reinterpret_cast<Any>(&ref));
        if (exists(b)) {
            ref = b;
            ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&ref));
        }
        b = {};
    }
    void cameraOff() {
        if (!m.camMade) return;
        vh::invoke<void>(kRenderScriptCams, FALSE, TRUE, 700, TRUE, FALSE, 0);
        vh::invoke<void>(kDestroyCam, m.cam, FALSE);
        m.camMade = false;
    }
    void teardown(const char *why) {
        if (!m.id && m.sim < 0 && !m.made) return;
        cameraOff();
        if (m.sim >= 0) {
            vh::invoke<void>(kCueActive, m.sim, FALSE);
            vh::invoke<void>(kStopSim, m.sim);
        }
        for (auto &b : m.balls) removeBall(b);
        char line[160];
        std::snprintf(line, sizeof(line), "SixM pool: table released (%s)", why);
        logLine(line);
        const bool cam = m.camWanted;
        m = Match{};
        m.camWanted = cam;
    }

    PoolBall tablePos(const Object &b, float &z) const {
        const Vector3 v = ENTITY::GET_ENTITY_COORDS(b, FALSE);
        if (!returned()) { z = -1000.f; return {1e9f, 1e9f}; }
        z = v.z;
        return m.frame.toTable(v.x, v.y);
    }
    // Where the balls lie here, and which are still on the table.
    uint32_t readBalls(std::array<PoolBall, poolBalls> &at) const {
        uint32_t on = 0;
        for (int b = 0; b < poolBalls; ++b) {
            float z;
            at[b] = tablePos(m.balls[b], z);
            if (exists(m.balls[b]) && !poolPocketed(z, m.surfaceZ, at[b], m.frame.halfLength, m.frame.halfWidth)) on |= 1u << b;
        }
        return on;
    }

    // The frame from the engine's pockets (fallback: the entity), and the cloth's height from the racked balls.
    void frameTable() {
        float pockets[6][3];
        int found = 0;
        for (int i = 0; i < 6; ++i) {
            Vector3 v{};
            const BOOL ok = vh::invoke<BOOL>(kPocket, m.sim, i, reinterpret_cast<Any>(&v));
            if (!returned() || !ok) break;
            pockets[i][0] = v.x; pockets[i][1] = v.y; pockets[i][2] = v.z;
            ++found;
        }
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(m.table, FALSE);
        m.frame = poolTableFrame(pockets, found, at.x, at.y, at.z, m.tableHeading);
        if (!m.frame.fromPockets) { m.frame.halfLength = 1.0f; m.frame.halfWidth = 0.5f; }
        char line[200];
        std::snprintf(line, sizeof(line), "SixM pool: frame %s centre %.3f %.3f %.3f axis %.3f %.3f half %.3f x %.3f heading %.1f",
                      m.frame.fromPockets ? "from pockets" : "from the entity (no pockets)", m.frame.cx, m.frame.cy, m.frame.z,
                      m.frame.ax, m.frame.ay, m.frame.halfLength, m.frame.halfWidth, m.tableHeading);
        logLine(line);
        m.framed = true;
    }

    // One step of getting the table ready; false while not ready.
    bool setup(ULONGLONG now) {
        if (m.ready) return true;
        if (!exists(m.table)) {
            if (now < m.nextLook) return false;
            m.nextLook = now + 1000;
            if (!m.lookedSince) m.lookedSince = now;
            const Vector3 at{st.tableX, st.tableY, st.tableZ};
            const Entity found = closest(at, 2.5f, st.tableModel);
            if (exists(found)) {
                m.table = solidTable(found, st.tableModel, now);
            } else if (now - m.lookedSince >= 3000 && pedOk && std::hypot(pedAt.x - at.x, pedAt.y - at.y) < 60.f) {
                // The game's lookup finds nothing at the server's table: SixM's own table there (see the header).
                if (!m.ownLogged) {
                    m.ownLogged = true;
                    const char *id = poolTableModelId(st.tableModel);
                    char line[220];
                    std::snprintf(line, sizeof line, "SixM pool: the game's lookup finds no %s at table %.31s (%.2f %.2f %.2f) "
                                  "after 3 s: SixM's own table is used there", id ? id : "table", st.tableId, at.x, at.y, at.z);
                    logLine(line);
                }
                m.table = ownTableAt(st.tableModel, at, st.tableHeading, now);
                m.nextLook = now + 250;
            } else {
                std::snprintf(m.why, sizeof(m.why), "looking for the table (come closer: the game draws it near you)");
                return false;
            }
            if (!exists(m.table)) {
                m.table = {};
                std::snprintf(m.why, sizeof(m.why), solid.state == Solid::unknown && !solid.world.valid()
                                                        ? "the table could not be set up here (ViceHook.log: SixM pool)"
                                                        : "setting up the table");
                return false;
            }
            m.tableHeading = headingDeg(m.table);
        }
        if (m.sim < 0) {
            // Both players' games once crashed at pool on a community server. Each engine pool call is
            // logged first, so the last line in ViceHook.log names the call a crash happened in.
            logLine("SixM pool: step start simulation");
            m.sim = vh::invoke<int>(kStartSim);
            if (!returned() || m.sim < 0) { m.sim = -1; std::snprintf(m.why, sizeof(m.why), "the game has no pool simulation"); return false; }
            char line[96];
            std::snprintf(line, sizeof(line), "SixM pool: step set table (simulation %d)", m.sim);
            logLine(line);
            vh::invoke<void>(kSetTable, m.table, m.sim);
        }
        if (m.made < poolBalls) {  // one ball per step: spawnObject waits a few frames
            const int b = m.made;
            Object o{};
            const Vector3 at{st.tableX, st.tableY, st.tableZ + 1.2f};
            if (!spawnObject(poolBallKeys[b], at, &o) || !o.valid()) {
                std::snprintf(m.why, sizeof(m.why), "the game would not make pool ball %d", b);
                return false;
            }
            ENTITY::SET_ENTITY_AS_MISSION_ENTITY(o, TRUE, TRUE);
            m.balls[b] = o;
            if (b == 0 || b == poolBalls - 1) logLine(b == 0 ? "SixM pool: step set ball 0" : "SixM pool: step set ball 15");
            vh::invoke<void>(kSetBall, o, b, m.sim);
            ++m.made;
            std::snprintf(m.why, sizeof(m.why), "setting up the table (%d of 16 balls)", m.made);
            return false;
        }
        if (!m.racked) {
            logLine("SixM pool: step rack balls");
            vh::invoke<void>(kPlaceBalls, m.sim, FALSE);
            m.racked = true;
            frameTable();
            return false;  // the rack settles; the cloth's height is read next step
        }
        const Vector3 cue = ENTITY::GET_ENTITY_COORDS(m.balls[0], FALSE);
        m.surfaceZ = returned() ? cue.z : m.frame.z;
        m.ready = true;
        m.why[0] = 0;
        logLine("SixM pool: table ready (16 balls racked)");
        return true;
    }

    // The server's layout on this table: the rack, or every ball where it says (pocketed balls under the table).
    void applyLayout() {
        if (st.rack) {
            vh::invoke<void>(kPlaceBalls, m.sim, FALSE);
        } else {
            for (int b = 0; b < poolBalls; ++b) {
                if (!exists(m.balls[b])) continue;
                const bool on = st.on & (1u << b);
                float wx, wy;
                m.frame.toWorld(st.pos[b], wx, wy);
                const Vector3 at = on ? Vector3{wx, wy, m.surfaceZ} : Vector3{m.frame.cx, m.frame.cy, m.surfaceZ - 3.f};
                ENTITY::SET_ENTITY_VISIBLE(m.balls[b], on ? TRUE : FALSE);
                ENTITY::SET_ENTITY_COORDS_NO_OFFSET(m.balls[b], at, FALSE, FALSE, FALSE, -1.f);
            }
            vh::invoke<void>(kPlaceBalls, m.sim, TRUE);
        }
        m.appliedRevision = st.revision;
    }

    float engineAngle(float tableDeg) const { return poolEngineAngle(m.frame, tableDeg, m.tableHeading); }

    void aimCue(ULONGLONG) {
        const bool mine = st.you && st.you == st.shooter && st.phase == PoolState::aiming;
        if (!mine) {
            if (m.cueOn) { vh::invoke<void>(kCueActive, m.sim, FALSE); m.cueOn = false; }
            status.aimBall = -1;
            return;
        }
        if (ctlFresh && ctl.open) m.aim = ctl.aim;
        const float a = engineAngle(m.aim);
        vh::invoke<void>(kAiming, m.sim, TRUE);
        vh::invoke<void>(kCueHeading, m.sim, a);
        vh::invoke<void>(kStrikeOffset, m.sim, poolPack2(ctlFresh ? ctl.ox : 0.f, ctlFresh ? ctl.oy : 0.f));
        vh::invoke<void>(kCueActive, m.sim, TRUE);
        m.cueOn = true;
        float dist = 99.f;
        const int ball = vh::invoke<int>(kBallAlongCue, m.sim, a, 1.8f, 0.025f, reinterpret_cast<Any>(&dist));
        status.aimBall = returned() && ball >= 0 && ball < poolBalls ? ball : -1;
        status.aim = m.aim;
    }

    void play(ULONGLONG now) {
        std::array<PoolBall, poolBalls> at{};
        const uint32_t on = readBalls(at);
        vh::invoke<void>(kStrikeOffset, m.sim, poolPack2(st.ox, st.oy));
        const bool mine = st.you && st.you == st.shooter;
        logLine(mine ? "SixM pool: step hit cue ball (my shot)" : "SixM pool: step hit cue ball (replay)");
        vh::invoke<void>(kHit, m.sim, st.angle, st.power, st.spin, mine ? me() : Ped{});
        if (m.cueOn) { vh::invoke<void>(kCueActive, m.sim, FALSE); m.cueOn = false; }
        m.playedShot = st.strikeSerial;
        m.watch.start(at, on, now);
        m.watching = true;
        m.watchStart = now;
        char line[160];
        std::snprintf(line, sizeof(line), "SixM pool: shot %u angle %.2f power %.3f spin %.2f (%s)", st.strikeSerial, st.angle,
                      st.power, st.spin, mine ? "mine" : "replay");
        logLine(line);
    }

    // Every frame while a shot rolls here: when the balls stop, the shooter reports, the opponent witnesses.
    void watchShot(ULONGLONG now) {
        if (!m.watching) return;
        std::array<PoolBall, poolBalls> at{};
        const uint32_t on = readBalls(at);
        const bool stopped = m.watch.sample(at, on, now);
        status.moving = stopped ? 0 : 1;
        if (!stopped && now - m.watchStart < 20000) return;
        m.watching = false;
        const uint32_t was = st.rack ? 0xFFFFu : st.on;  // on the table before the shot
        PoolRequest r{};
        r.shot = m.playedShot;
        r.pocketed = was & ~on;
        r.pos = at;
        for (int b = 0; b < poolBalls; ++b)
            if (!(on & (1u << b))) r.pos[b] = {};
        r.firstHit = m.watch.firstHit() > 0 ? m.watch.firstHit() : (m.watch.cueMoved() ? -1 : -2);
        if (st.you && st.you == st.shooter) {
            r.kind = PoolRequest::result;
            m.reportedShot = m.playedShot;
            send(r, now);
        } else if (st.you) {
            r.kind = PoolRequest::witness;
            send(r, now);
        }
        char line[160];
        std::snprintf(line, sizeof(line), "SixM pool: shot %u stopped, pocketed 0x%04X, first hit %d", m.playedShot, r.pocketed, r.firstHit);
        logLine(line);
    }

    void camera(ULONGLONG) {
        const bool want = m.ready && m.camWanted && st.you != 0 && (st.phase == PoolState::aiming || st.phase == PoolState::rolling);
        if (!want) { cameraOff(); return; }
        if (!m.camMade) {
            m.cam = vh::invoke<int>(kCreateCamera, kScriptedCamera, TRUE);
            m.camMade = returned() && m.cam > 0;
            if (!m.camMade) { m.camWanted = false; logLine("SixM pool: no script camera on this build"); return; }
            // Straight down over the cloth, the table's length across the screen.
            CreatorShot s{m.frame.cx, m.frame.cy, m.surfaceZ + 2.9f, -89.f, poolWorldHeading(m.frame, 90.f), 58.f};
            const CreatorCamRotation r = creatorCamRotation(s);
            vh::invoke<void>(kSetCamParams, m.cam, Vector3{s.x, s.y, s.z}, Vector3{r.pitch, r.roll, r.yaw}, s.fov, 0, 1, 1, 2, FALSE, FALSE);
            vh::invoke<void>(kRenderScriptCams, TRUE, TRUE, 700, TRUE, FALSE, 0);
        }
    }

    void scanNear(const CharacterCapture &capture, ULONGLONG now) {
        if (now < nextScan) return;
        nextScan = now + 1000;
        nearTable = {};
        nearModel = 0;
        nearWhy[0] = 0;
        if (!pedOk || !capture.available) return;
        const Vector3 at = pedAt;
        // SixM's own table, once placed, is not let go while the player is within 40 m of it or a match uses it.
        if (solid.state != Solid::idle && !m.id && std::hypot(at.x - solid.at.x, at.y - solid.at.y) > 40.f) releaseSolid();
        logLookup(now);
        for (const auto &model : poolTableModels) {
            const Entity e = closest(at, 3.0f, model.key);
            if (!exists(e)) continue;
            // Offered only once its collision is checked (and SixM's table placed where the game's has none).
            nearTable = solidTable(e, model.key, now);
            nearModel = model.key;
            if (!exists(nearTable)) {
                nearTable = {};
                nextScan = now + 250;
                std::snprintf(nearWhy, sizeof nearWhy, "checking the table's collision");
            } else if (solid.state == Solid::ownTable) {
                std::snprintf(nearWhy, sizeof nearWhy, "the game's table has no collision here: SixM placed its own");
            } else if (solid.state == Solid::unknown) {
                std::snprintf(nearWhy, sizeof nearWhy, "this table may have no collision (see ViceHook.log)");
            }
            return;
        }
    }

    /// Once per table the server names (within 3 m): what the game's own lookup finds there (in-game probe PP1). Evidence only: the prompt uses the server's table either way.
    void logLookup(ULONGLONG) {
        if (!stFresh || st.nearby.state == PoolNear::none || !st.nearby.id[0]) return;
        if (std::strncmp(lookupLogged, st.nearby.id, sizeof lookupLogged) == 0) return;
        const Vector3 t{st.nearby.x, st.nearby.y, st.nearby.z};
        if (std::hypot(pedAt.x - t.x, pedAt.y - t.y) > 3.f || std::fabs(pedAt.z - t.z) > poolPromptHeight) return;
        std::snprintf(lookupLogged, sizeof lookupLogged, "%s", st.nearby.id);
        const char *id = poolTableModelId(st.nearby.model);
        const Entity e = closest(t, 3.0f, st.nearby.model);
        char line[260];
        if (exists(e) && !(solid.own.valid() && e == solid.own)) {
            const Vector3 v = coords(e);
            std::snprintf(line, sizeof line, "SixM pool: table %.31s (the server's): the game's lookup finds %s at %.2f %.2f %.2f, "
                          "%.2f m from the server's point, heading %.1f", st.nearby.id, id ? id : "it", v.x, v.y, v.z,
                          std::hypot(v.x - t.x, v.y - t.y), headingDeg(e));
        } else {
            std::snprintf(line, sizeof line, "SixM pool: table %.31s (the server's) at %.2f %.2f %.2f: the game's lookup "
                          "(GET_CLOSEST_OBJECT_OF_TYPE) finds no %s within 3 m; the prompt uses the server's table",
                          st.nearby.id, t.x, t.y, t.z, id ? id : "table");
        }
        logLine(line);
    }

    /// The table E joins: the server's table near the player (online.pool.near), else the one the game's lookup found.
    void choosePrompt() {
        prompt = {};
        if (!stFresh || !pedOk) return;
        if (st.nearby.state != PoolNear::none) {
            const float d = std::hypot(pedAt.x - st.nearby.x, pedAt.y - st.nearby.y);
            if (d <= poolPromptRadius && std::fabs(pedAt.z - st.nearby.z) <= poolPromptHeight) {
                prompt.on = prompt.fromServer = true;
                prompt.at = Vector3{st.nearby.x, st.nearby.y, st.nearby.z};
                prompt.heading = st.nearby.heading;
                prompt.model = st.nearby.model;
                std::snprintf(prompt.id, sizeof prompt.id, "%s", st.nearby.id);
            }
        }
        if (!prompt.on && exists(nearTable)) {
            prompt.on = true;
            prompt.at = coords(nearTable);
            prompt.heading = headingDeg(nearTable);
            prompt.model = nearModel;
        }
        if (prompt.on && std::strncmp(promptLogged, prompt.id[0] ? prompt.id : "found", sizeof promptLogged) != 0) {
            std::snprintf(promptLogged, sizeof promptLogged, "%s", prompt.id[0] ? prompt.id : "found");
            char line[200];
            std::snprintf(line, sizeof line, "SixM pool: prompt at %s %.31s (%.2f %.2f %.2f)",
                          prompt.fromServer ? "the server's table" : "a table the game found", prompt.id, prompt.at.x,
                          prompt.at.y, prompt.at.z);
            logLine(line);
        } else if (!prompt.on) {
            promptLogged[0] = 0;
        }
    }

    void sendJoin(ULONGLONG now, const char *how) {
        PoolRequest r{};
        r.kind = PoolRequest::join;
        r.x = prompt.at.x; r.y = prompt.at.y; r.z = prompt.at.z;
        r.heading = prompt.heading;
        r.model = prompt.model;
        send(r, now);
        char line[160];
        std::snprintf(line, sizeof line, "SixM pool: join asked (%s) at %s %.31s", how,
                      prompt.fromServer ? "the server's table" : "a table the game found", prompt.id);
        logLine(line);
    }

    bool myShot() const {
        return m.ready && st.you && st.you == st.shooter && st.phase == PoolState::aiming && m.pendingStrike != st.serial + 1;
    }
    /// The shot with the aim in effect: from the F8 page's Shoot or the E key.
    bool strike(float pw, float spin, float ox, float oy, ULONGLONG now, const char *how) {
        if (!myShot()) {
            std::snprintf(status.text, sizeof(status.text), "Not your shot");
            return false;
        }
        PoolRequest r{};
        r.kind = PoolRequest::strike;
        r.shot = st.serial + 1;
        r.angle = engineAngle(m.aim);
        r.power = std::clamp(pw, 0.02f, 1.f);
        r.spin = std::clamp(spin, -1.f, 1.f);
        r.ox = std::clamp(ox, -1.f, 1.f);
        r.oy = std::clamp(oy, -1.f, 1.f);
        m.pendingStrike = r.shot;
        send(r, now);
        char line[120];
        std::snprintf(line, sizeof line, "SixM pool: shoot (%s) aim %.1f power %.2f", how, m.aim, r.power);
        logLine(line);
        return true;
    }

    void act(ULONGLONG now) {
        if (!ctlFresh || !ctl.actionSerial || ctl.actionSerial == handledAction) return;
        handledAction = ctl.actionSerial;
        status.handledAction = handledAction;
        PoolRequest r{};
        switch (ctl.action) {
        case PoolControl::join:
            if (!prompt.on) { std::snprintf(status.text, sizeof(status.text), "Stand at a pool table first"); return; }
            sendJoin(now, "F8 Play Here");
            break;
        case PoolControl::leave: r.kind = PoolRequest::leave; send(r, now); break;
        case PoolControl::decline: r.kind = PoolRequest::decline; send(r, now); break;
        case PoolControl::camera: m.camWanted = !m.camWanted; break;
        case PoolControl::shoot: strike(ctl.power, ctl.spin, ctl.ox, ctl.oy, now, "F8 Shoot"); break;
        default: break;
        }
    }

    static bool keyDown(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }
    static bool gameInFront() {
        DWORD pid{};
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        return pid == GetCurrentProcessId();
    }

    /// The shooter's keys, every frame of their shot: Left/Right turn the cue (Shift: fine), E held fills the power and
    /// letting go shoots. Off while the F8 pool page is open (its Aim wins), the pad is SixM's, or the game is not in
    /// front. Returns whether the keys are live.
    bool shooterKeys(bool padBlocked, ULONGLONG now) {
        if (!myShot() || padBlocked || !gameInFront() || (ctlFresh && ctl.open)) {
            charging = false;
            if (!myShot()) eArmed = false;
            lastKeyFrame = 0;
            return false;
        }
        const ULONGLONG dt = lastKeyFrame ? now - lastKeyFrame : 0;
        lastKeyFrame = now;
        const bool left = keyDown(VK_LEFT), right = keyDown(VK_RIGHT);
        if (left != right) m.aim = poolAimStep(m.aim, right ? 1 : -1, keyDown(VK_SHIFT), dt);
        const bool held = contextKey.down;  // E or the pad's context button (context_key.hpp)
        if (!eArmed) {  // E still down from joining or the last shot: wait for it to come up
            if (!held) eArmed = true;
            return true;
        }
        if (held) {
            if (!charging) { charging = true; chargeStart = now; }
            power = poolPowerMeter(now - chargeStart);
            return true;
        }
        if (charging) {
            charging = false;
            eArmed = false;
            strike(power, lastSpin, lastOx, lastOy, now, "E");
        }
        return true;
    }

    // The game-style prompt box (as the apartment door's, bottom right): a key cap when `key`.
    static void promptBox(const char *key, const char *text, float y0) {
        promptRow(key, key ? "A" : nullptr, text, y0);
    }

  public:
    void update(const CharacterCapture &capture) {
        const auto pid = GetCurrentProcessId();
        const ULONGLONG now = GetTickCount64();
        if (!channelsTried) {
            channelsTried = true;
            channelsOpen = controlChannel.open(pid, true) && statusChannel.open(pid, true);
            if (!channelsOpen) logLine("SixM pool: the menu's pool records could not be opened; Play Here is off");
        }
        {
            RecordChannel<PoolState> channel;
            PoolState s{};
            stFresh = channel.open(pid, false) && channel.transfer(s, false) && s.version == 1 && s.pid == pid &&
                      poolFresh(s.stamp, now, 2500);
            if (stFresh) {
                s.nearby.id[sizeof s.nearby.id - 1] = s.nearby.name[sizeof s.nearby.name - 1] = 0;
                s.nearby.waiter[sizeof s.nearby.waiter - 1] = s.nearby.autoWith[sizeof s.nearby.autoWith - 1] = 0;
                s.tableId[sizeof s.tableId - 1] = 0;
            }
            st = stFresh ? s : PoolState{};
        }
        // The pool hall door's prompt beside a table one cannot reach (home_door_host.inl) uses the server's table.
        poolNearTable.set = stFresh && st.nearby.state != PoolNear::none;
        if (poolNearTable.set) { poolNearTable.x = st.nearby.x; poolNearTable.y = st.nearby.y; poolNearTable.z = st.nearby.z; }
        if (stFresh && !announced) {
            announced = true;
            logLine("SixM pool: relaying (the prompt comes from the server's tables, then the game's own lookup)");
        }
        ctl = {};
        ctlFresh = channelsOpen && controlChannel.transfer(ctl, false) && ctl.version == 1 && ctl.pid == pid && poolFresh(ctl.stamp, now);
        if (ctlFresh) { lastSpin = ctl.spin; lastOx = ctl.ox; lastOy = ctl.oy; }
        pedOk = false;
        if (const auto ped = me(); ped.valid() && capture.available) {
            const Vector3 v = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
            if (returned()) { pedAt = v; pedOk = true; }
        }
        status.text[0] = 0;
        flush(now);
        scanNear(capture, now);
        choosePrompt();
        act(now);
        const bool inMatch = stFresh && st.match && st.phase != PoolState::none && capture.available;
        if (!inMatch) {
            teardown(stFresh ? "no match" : "the client stopped relaying");
        } else {
            if (m.id && m.id != st.match) teardown("another match");
            m.id = st.match;
            if (setup(now)) {
                if (st.phase == PoolState::rolling && st.strikeSerial && st.strikeSerial != m.playedShot) {
                    // Every game plays the shot from the server's layout before it (the rolling snapshot carries it),
                    // so a replay still running from the last shot, or a missed snapshot, never shifts the start.
                    m.watching = false;
                    applyLayout();
                    play(now);
                } else if (st.revision != m.appliedRevision && st.phase != PoolState::rolling && !m.watching) {
                    applyLayout();
                }
                if (st.phase != PoolState::rolling) m.pendingStrike = 0;
            }
            camera(now);
        }
        // The pool hall door's prompt (the same key) waits while the table's prompt shows or the player plays here.
        const bool joinable = prompt.on && !(prompt.fromServer && st.nearby.state == PoolNear::playing);
        poolHoldsContextKey = (joinable && !inMatch) || (inMatch && st.you != 0);
        status.version = 1;
        status.pid = pid;
        status.stamp = now;
        status.tableNear = prompt.on ? 1 : 0;
        status.simulating = m.ready ? 1 : 0;
        status.camera = m.camMade ? 1 : 0;
        if (!status.text[0] && m.why[0]) std::snprintf(status.text, sizeof(status.text), "%s", m.why);
        if (!status.text[0] && !inMatch && nearWhy[0]) std::snprintf(status.text, sizeof(status.text), "%s", nearWhy);
        if (channelsOpen) statusChannel.transfer(status, true);
    }

    /// Every frame: the prompt and its key, the shooter's keys, the rolling shot and the HUD box. padBlocked: the chat
    /// box or a SixM page has the keys (no prompt, no keys). True while there is something to draw.
    bool draw(const CharacterCapture &capture, bool padBlocked) {
        const ULONGLONG now = GetTickCount64();
        if (m.ready && m.watching) watchShot(now);
        const bool keys = m.ready && stFresh && shooterKeys(padBlocked, now);
        if (m.ready && stFresh) aimCue(now);  // every frame: the cue follows the aim smoothly
        const bool inMatch = stFresh && st.match && st.phase != PoolState::none && capture.available;
        if (!inMatch) {
            if (!stFresh || !capture.available || padBlocked) return false;
            char line[64], countdown[64];
            bool joins = false;
            if (prompt.fromServer) {
                joins = poolPromptText(st.nearby, now, line, sizeof line, countdown, sizeof countdown);
            } else {
                PoolNear none{};
                none.autoAt = st.nearby.autoAt;
                std::memcpy(none.autoWith, st.nearby.autoWith, sizeof none.autoWith);
                (void)poolPromptText(none, now, line, sizeof line, countdown, sizeof countdown);
                if (prompt.on) { std::snprintf(line, sizeof line, "Pool: play"); joins = true; }
            }
            if (!prompt.on) line[0] = 0;
            // JUST_PRESSED lasts one game frame: polled every frame while the prompt shows.
            if (prompt.on && joins && gameInFront() && now - joinPressedAt > 1500 && contextKey.pressed) {
                joinPressedAt = now;
                sendJoin(now, "E");
            }
            bool drew = false;
            if (countdown[0]) { promptBox(nullptr, countdown, line[0] ? 0.76f : 0.80f); drew = true; }
            if (line[0]) { promptBox(joins ? "E" : nullptr, line, 0.80f); drew = true; }
            if (!drew) return false;
            if (prompt.on && !joins) return true;
            if (prompt.on && now - joinPressedAt < 4000 && st.ackSerial == out.serial && st.ackText[0] &&
                st.ackState >= PoolState::refused)
                promptBox(nullptr, st.ackText, 0.84f);  // why the server said no ("too far", "busy")
            return true;
        }
        const bool mine = st.you && st.you == st.shooter && st.phase == PoolState::aiming;
        boxes::pool(st, m.why, now, mine, charging, power, keys || !(ctlFresh && ctl.open));
        return true;
    }
};
