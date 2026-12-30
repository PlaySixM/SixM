// SixM Online apartment doors in the game (online.home_door; shared/presentation_record.hpp 3 and 15), and the pool
// hall doors (online.pool_door, record 17: a second HomeDoorHost of Kind::pool, the same prompt, fade, safe load and
// fallback; its rooms need no interior unless the server says so). Included by vicehook_callback.cpp on the ViceHook
// script fiber, before NativePresenter, which owns one HomeDoorHost of each kind. The decisions
// (prompt, server moves, loading order, confirmation, fallback, log lines) are in home_door.hpp, tested headless; this
// file only gives them the game and draws:
//   * the E Enter / Exit prompt (bottom right, as before; E or the pad's context button, context_key.hpp), the fade, and a marker over the apartment's street door
//     within 40 m, like GTA Online's door corona;
//   * the natives, each checked with returned(): the streaming focus (SET_FOCUS_POS_AND_VEL / CLEAR_FOCUS), collision
//     (collisionAt), the interior at the inside point (GET_INTERIOR_AT_COORDS, IS_VALID_INTERIOR, PIN_INTERIOR_IN_MEMORY,
//     IS_INTERIOR_READY, UNPIN_INTERIOR), its name hash and origin (GET_INTERIOR_LOCATION_AND_NAMEHASH), the entity sets
//     the server lists (_IS_INTERIOR_ENTITY_SET_VALID, IS_INTERIOR_ENTITY_SET_ACTIVE, ACTIVATE_INTERIOR_ENTITY_SET with
//     (0, TRUE): the last two arguments are not documented, so the log says how many sets are on afterwards), the floor
//     (START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE + GET_SHAPE_TEST_RESULT, as Kerosene's dash and impact probes
//     use them: status 2, hit flag, end point), the placement (SET_ENTITY_COORDS_NO_OFFSET, SET_ENTITY_HEADING, teleport
//     protection) and the interior and room the player is in (GET_INTERIOR_FROM_ENTITY, GET_ROOM_KEY_FROM_ENTITY);
//   * for surveying, one line whenever the player's interior changes (home kind only): "SixM interior: ..." with the
//     interior's name hash (low 32 bits of murmur64 of its name), its origin, the room and where the player stands;
//   * pool halls: "E  Enter Pool hall" beside the table the server says the player is near (poolNearTable, from
//     pool_host.inl) when this door is that table's hall and the player cannot reach the table (out of its prompt,
//     which holds the key, and not come in through the door), and "Pool hall entrance" over the street door's marker.
// A native that does not return makes that step report "nothing yet" (the transition then declines at its deadline,
// with the player still at the door), never a guess.
// home_door.hpp is included at the top of vicehook_callback.cpp (outside its namespaces).

class HomeDoorHost {
  public:
    enum class Kind { home, pool };
    explicit HomeDoorHost(Kind kind = Kind::home) : kind_(kind) {
        world_.tag = kind == Kind::pool ? "pool door" : "home door";
        machine_.setTag(world_.tag);
    }

    struct World {
        Entity ped{};
        const char *tag = "home door";
        bool failed{};  ///< a native did not return during this transition (logged once)
        void note(const char *what) {
            if (failed) return;
            failed = true;
            char line[128];
            std::snprintf(line, sizeof line, "SixM %s: %s did not return", tag, what);
            logLine(line);
        }
        static Vector3 at(const ::sixm::door::Pt &p) { return Vector3{float(p.x), float(p.y), float(p.z)}; }
        ::sixm::door::Collision collision(const ::sixm::door::Pt &p) {
            switch (collisionAt(at(p))) {
            case Collision::ready: return ::sixm::door::Collision::ready;
            case Collision::waiting: return ::sixm::door::Collision::waiting;
            default: return ::sixm::door::Collision::unavailable;
            }
        }
        void focus(const ::sixm::door::Pt &p) {
            STREAMING::SET_FOCUS_POS_AND_VEL(at(p), Vector3{0.f, 0.f, 0.f});
            if (!returned()) note("SET_FOCUS_POS_AND_VEL");
        }
        void clearFocus() {
            STREAMING::CLEAR_FOCUS();
            if (!returned()) note("CLEAR_FOCUS");
        }
        int interiorAt(const ::sixm::door::Pt &p) {
            const int id = INTERIOR::GET_INTERIOR_AT_COORDS(at(p));
            if (!returned()) { note("GET_INTERIOR_AT_COORDS"); return 0; }
            return id;
        }
        bool interiorValid(int id) {
            const BOOL v = INTERIOR::IS_VALID_INTERIOR(id);
            if (!returned()) { note("IS_VALID_INTERIOR"); return false; }
            return v;
        }
        bool ready(int id) {
            const BOOL v = INTERIOR::IS_INTERIOR_READY(id);
            if (!returned()) { note("IS_INTERIOR_READY"); return false; }
            return v;
        }
        void pin(int id) {
            INTERIOR::PIN_INTERIOR_IN_MEMORY(id);
            if (!returned()) note("PIN_INTERIOR_IN_MEMORY");
        }
        void unpin(int id) {
            INTERIOR::UNPIN_INTERIOR(id);
            if (!returned()) note("UNPIN_INTERIOR");
        }
        std::uint32_t nameHash(int id, ::sixm::door::Pt &origin) {
            std::uint32_t hash = 0;
            if (!interiorInfo(id, hash, origin)) { note("GET_INTERIOR_LOCATION_AND_NAMEHASH"); return 0; }
            return hash;
        }
        /// GET_INTERIOR_LOCATION_AND_NAMEHASH: the name hash (low 32 bits of murmur64 of the MLO name on this build) and
        /// the interior's origin. Vector3* and Hash*: room for the VM's 16-byte vector and a 64-bit cell, zeroed.
        static bool interiorInfo(int id, std::uint32_t &hash, ::sixm::door::Pt &origin) {
            alignas(16) float where[8]{};
            alignas(8) std::uint64_t cell[2]{};
            INTERIOR::GET_INTERIOR_LOCATION_AND_NAMEHASH(id, reinterpret_cast<Any>(where), reinterpret_cast<Any>(cell));
            if (!returned()) return false;
            hash = std::uint32_t(cell[0]);
            origin = {std::isfinite(where[0]) && std::isfinite(where[1]) && std::isfinite(where[2]), where[0], where[1], where[2], 0.f};
            return true;
        }
        bool floorBelow(const ::sixm::door::Pt &from, double depth, double &z) {
            const Vector3 a{float(from.x), float(from.y), float(from.z)};
            const Vector3 b{float(from.x), float(from.y), float(from.z - depth)};
            // 1 the map, 16 props (furniture); the player is not in the way (still at the door, and ignored).
            const int h = SHAPETEST::START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE(a, b, 1 | 16, ped, 7);
            if (!returned()) { note("START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE"); return false; }
            alignas(16) std::uint64_t hit[2]{}, end[2]{}, normal[2]{}, ent[2]{};
            const auto status = vh::invoke<std::uint32_t>(0xAEF704E212175383ull, h, hit, end, normal, ent, FALSE);  // GET_SHAPE_TEST_RESULT
            if (!returned()) { note("GET_SHAPE_TEST_RESULT"); return false; }
            if (status != 2 || !(hit[0] & 0xFF)) return false;
            float at[4]{};
            std::memcpy(at, end, sizeof at);
            if (!std::isfinite(at[2]) || std::abs(at[0] - a.x) > 0.5f || std::abs(at[1] - a.y) > 0.5f) return false;
            z = at[2];
            return true;
        }
        /// IS_POINT_ON_ROAD (no vehicle): the street door is on a road (snapOffRoad).
        bool onRoad(const ::sixm::door::Pt &p, bool &known) {
            const BOOL v = PATHFIND::IS_POINT_ON_ROAD(at(p), Entity{});
            known = returned();
            return known && v;
        }
        /// A level line from `from` to `to` against the map and props (as floorBelow): the first thing it hits.
        bool wallAlong(const ::sixm::door::Pt &from, const ::sixm::door::Pt &to, ::sixm::door::Pt &hitAt) {
            const int h = SHAPETEST::START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE(at(from), at(to), 1 | 16, ped, 7);
            if (!returned()) { note("START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE"); return false; }
            alignas(16) std::uint64_t hit[2]{}, end[2]{}, normal[2]{}, ent[2]{};
            const auto status = vh::invoke<std::uint32_t>(0xAEF704E212175383ull, h, hit, end, normal, ent, FALSE);  // GET_SHAPE_TEST_RESULT
            if (!returned()) { note("GET_SHAPE_TEST_RESULT"); return false; }
            if (status != 2 || !(hit[0] & 0xFF)) return false;
            float e[4]{};
            std::memcpy(e, end, sizeof e);
            if (!std::isfinite(e[0]) || !std::isfinite(e[1]) || !std::isfinite(e[2]) || std::abs(e[2] - float(from.z)) > 1.0f) return false;
            hitAt = {true, e[0], e[1], e[2], 0.f};
            return true;
        }
        int activateSets(int id, const std::uint32_t *sets, int count, int &valid) {
            int on = 0;
            valid = 0;
            for (int i = 0; i < count; ++i) {
                const int h = int(sets[i]);
                const BOOL ok = INTERIOR::_IS_INTERIOR_ENTITY_SET_VALID(id, h);
                if (!returned()) { note("_IS_INTERIOR_ENTITY_SET_VALID"); return on; }
                if (!ok) {
                    char line[96];
                    std::snprintf(line, sizeof line, "SixM %s: entity set 0x%08X is not in this interior", tag, unsigned(sets[i]));
                    logLine(line);
                    continue;
                }
                ++valid;
                BOOL active = INTERIOR::IS_INTERIOR_ENTITY_SET_ACTIVE(id, h);
                if (!returned()) { note("IS_INTERIOR_ENTITY_SET_ACTIVE"); return on; }
                if (!active) {
                    INTERIOR::ACTIVATE_INTERIOR_ENTITY_SET(id, h, 0, TRUE);
                    if (!returned()) { note("ACTIVATE_INTERIOR_ENTITY_SET"); return on; }
                    active = INTERIOR::IS_INTERIOR_ENTITY_SET_ACTIVE(id, h);
                    if (!returned()) { note("IS_INTERIOR_ENTITY_SET_ACTIVE"); return on; }
                }
                if (active) ++on;
            }
            return on;
        }
        bool place(const ::sixm::door::Pt &p) {
            if (!ped.valid()) return false;
            playerShield.protect(GetTickCount64());  // a door is a teleport too: no fall damage meanwhile
            ENTITY::SET_ENTITY_COORDS_NO_OFFSET(ped, at(p), FALSE, FALSE, FALSE, -1.f);
            if (!returned()) { note("SET_ENTITY_COORDS_NO_OFFSET"); return false; }
            ENTITY::SET_ENTITY_HEADING(ped, p.heading);
            if (!returned()) note("SET_ENTITY_HEADING");
            return true;
        }
        int interiorOfPlayer() {
            if (!ped.valid()) return 0;
            const int id = INTERIOR::GET_INTERIOR_FROM_ENTITY(ped);
            if (!returned()) { note("GET_INTERIOR_FROM_ENTITY"); return 0; }
            return id;
        }
        std::uint32_t roomOfPlayer() {
            if (!ped.valid()) return 0;
            const Hash room = INTERIOR::GET_ROOM_KEY_FROM_ENTITY(ped);
            if (!returned()) { note("GET_ROOM_KEY_FROM_ENTITY"); return 0; }
            return std::uint32_t(room);
        }
        void log(const char *line) { logLine(line); }
    };

    /// The character or the session went away: no transition survives it (focus cleared, interior unpinned).
    void reset() { machine_.reset(world_); }
    void resetSession() { machine_.resetSession(world_); }

    void step(const CharacterCapture &capture, const PresentationRecord &r) {
        spec_ = specOf(r);
        streetDoor(capture);
        if (kind_ == Kind::pool && spec_.usable() && poolNearTable.set &&
            poolHallOfTable(spec_.inside.x, spec_.inside.y, spec_.inside.z, poolNearTable.x, poolNearTable.y, poolNearTable.z)) {
            spec_.table = {true, poolNearTable.x, poolNearTable.y, poolNearTable.z, 0.f};
            spec_.tableRadius = poolHallNearRadius;
            spec_.tableHeight = poolHallNearHeight;
        }
        const auto me = meOf(capture);
        world_.ped = capture.last;
        if (machine_.phase() == Machine::Phase::idle) world_.failed = false;
        const auto now = GetTickCount64();
        if (kind_ == Kind::home) watchInterior(capture, now);
        // A server move waiting on the player: say why every 2 s (a move not carried out is otherwise silent).
        if (machine_.movePending(spec_) && !me.mayMove && now - blockLoggedAt_ >= 2000) {
            blockLoggedAt_ = now;
            const char *why = me.available ? mayMoveBlock(capture) : "no character captured";
            char line[200];
            std::snprintf(line, sizeof line, "SixM %s: server move waiting: %s", world_.tag, why ? why : "not near the door yet");
            logLine(line);
        }
        machine_.step(world_, spec_, me, now);
        // Leave fix (audit #26): the door of the apartment or hall the player is inside, kept past reset() (a capture drop
        // or the leave resets the machine, which forgets `inside`): forgotten only once the player is seen out of the
        // machine's own inside zone. leave_host.inl's interior step reads it.
        if (machine_.inside() && spec_.usable()) insideSpec_ = spec_;
        else if (insideSpec_.usable() && me.available &&
                 (::sixm::door::flat(me, insideSpec_.inside) > Machine::insideKeepRadius ||
                  std::abs(me.z - insideSpec_.inside.z) > Machine::insideKeepHeight))
            insideSpec_ = {};
    }
    /// Leaving SixM Online (leave_host.inl, step interior): the door of the apartment or pool hall the player was last
    /// inside, when `at` (the player now) is still there (Machine's own inside rule: insideKeepRadius flat, insideKeepHeight
    /// up or down from the inside point). False: not inside one (nothing to do).
    bool leftInside(const Vector3 &at, ::sixm::door::Spec &where) const {
        if (!insideSpec_.usable() || !std::isfinite(at.x) || !std::isfinite(at.y) || !std::isfinite(at.z)) return false;
        const auto &in = insideSpec_.inside;
        if (std::hypot(double(at.x) - in.x, double(at.y) - in.y) > Machine::insideKeepRadius ||
            std::abs(double(at.z) - in.z) > Machine::insideKeepHeight)
            return false;
        where = insideSpec_;
        return true;
    }
    /// The player is out (or left on their own): nothing kept.
    void forgetInside() { insideSpec_ = {}; }
    /// A door is kept for the leave (the interior step has something to check).
    bool insideKept() const { return insideSpec_.usable(); }

    /// The screen is on its way to black for this door (the teleport curtain does not clear into it).
    bool fading() const { return machine_.phase() == Machine::Phase::fadeOut; }
    /// The prompt, (A), the fade and the door marker. Returns whether it drew. padBlocked: the SixM Menu or chat has the
    /// pad (no prompt then). outlined(text, x, y, size, rgb, alpha, align); project(wx, wy, wz, sx&, sy&) -> on screen.
    template <class Outlined, class Project>
    bool draw(const CharacterCapture &capture, bool padBlocked, Outlined &&outlined, Project &&project) {
        const auto now = GetTickCount64();
        bool drew = false;
        // The context key (contextKey, read once a frame: E on the keyboard or the pad's INPUT_CONTEXT_A, context_key.hpp).
        if (machine_.prompt() && !padBlocked && machine_.phase() == Machine::Phase::idle && contextKey.pressed) {
            if (mayMoveLocal(capture)) {
                auto me = meOf(capture);
                me.mayMove = true;
                if (!machine_.press(spec_, me, now)) {  // a started transition logs its own steps
                    char line[120];
                    std::snprintf(line, sizeof line, "SixM %s: E pressed at the prompt; no transition started", world_.tag);
                    logLine(line);
                }
            } else {
                const char *why = mayMoveBlock(capture);
                char line[200];
                std::snprintf(line, sizeof line, "SixM %s: E pressed at the prompt, not taken: %s", world_.tag, why ? why : "the player may not move");
                logLine(line);
            }
        }
        if (const float a = machine_.fade(now); a > 0) {
            drawRect(0, 0, 1, 1, 0x00000000u | unsigned(a * 255));
            drew = true;
        }
        if (machine_.phase() == Machine::Phase::idle && spec_.usable() && capture.available && !promptBoard.hidden) {
            // The marker over the street door: within 40 m, not while standing in the doorway. A pool hall's says what
            // it is ("Pool hall entrance"): its table is upstairs or out of sight.
            const double d = std::hypot(capture.record.x - spec_.entrance.x, capture.record.y - spec_.entrance.y);
            if (d < 40 && d > 1.2 && std::abs(capture.record.z - spec_.entrance.z) < 8) {
                float x = NAN, y = NAN;
                if (project(float(spec_.entrance.x), float(spec_.entrance.y), float(spec_.entrance.z) + 1.4f, x, y) && x >= 0 && x <= 1 &&
                    y >= 0 && y <= 1) {
                    const float size = std::clamp(0.045f - float(d) / 1200.f, 0.022f, 0.045f);
                    outlined("\xE2\x96\xBC", x, y - size, size, kMarker, 0.9f, 1);
                    if (kind_ == Kind::pool) {
                        const std::string text = words::word(words::poolEntrance, "{name}", label_[0] ? label_ : words::word(words::poolHall));
                        outlined(text.c_str(), x, y - size - 0.026f, 0.020f, 0xF2F2F2u, 0.9f, 1);
                    }
                    drew = true;
                }
            }
        }
        if (machine_.prompt() && !padBlocked) {
            const bool exit = machine_.promptExit(), atTable = machine_.promptTable();
            // Beside the table: below where the table's own prompt and countdown sit (0.76, 0.80).
            const float y0 = exit || atTable ? 0.84f : 0.80f;
            std::string text;
            if (kind_ == Kind::pool) {
                text = words::word(atTable ? words::doorEnterNamed : exit ? words::doorLeaveNamed : words::poolGoIn, "{name}",
                                   label_[0] ? label_ : words::word(words::poolHall));
            } else if (label_[0] && words::letters(label_) <= kPromptLabelMax) {
                // 0.2.43: the home's own name, as the game's prompts name a place ("E  Enter Key Lento House").
                text = words::word(exit ? words::doorLeaveNamed : words::doorEnterNamed, "{name}", label_);
            } else {
                text = words::word(exit ? words::doorLeave : words::doorEnter);
            }
            promptRow("E", "A", text.c_str(), y0);
            drew = true;
        }
        return drew;
    }

  private:
    using Machine = ::sixm::door::Machine<World>;
    static constexpr std::uint32_t kMarker = 0x5AAEEA;  // GTA Online's blue door corona
    static constexpr std::size_t kPromptLabelMax = 22;   // characters; a longer name would run past the prompt's box: "Enter home"
    Kind kind_{Kind::home};
    World world_;
    Machine machine_;
    ::sixm::door::Spec spec_{};
    ::sixm::door::Spec insideSpec_{};  ///< leave fix: the door the player is inside (leftInside)
    char label_[48]{};
    std::uint64_t blockLoggedAt_{};
    std::uint64_t watchAt_{};
    int watched_{-1};  ///< the interior the player was last seen in (-1: not looked yet, 0: outside)

    /// The street door off the road (home_door.hpp snapOffRoad): decided once per door, while idle, with the player within
    /// 60 m of it (the street around it streamed in); a moved door replaces the server's point for the marker, the
    /// prompt and the way out. One log line per door.
    struct Snap {
        ::sixm::door::Pt from;
        bool decided{};
        int tries{};               ///< looked at up to 3 times, 3 s apart (the street may still be streaming in after a spawn)
        std::uint64_t nextAt{};
        ::sixm::door::StreetSnap result;
    } snap_;
    void streetDoor(const CharacterCapture &capture) {
        if (!spec_.entrance.set) return;
        const auto &e = spec_.entrance;
        const bool same = snap_.from.set && std::abs(snap_.from.x - e.x) < 0.01 && std::abs(snap_.from.y - e.y) < 0.01 &&
                          std::abs(snap_.from.z - e.z) < 0.01;
        if (!same) snap_ = {e, false, 0, 0, {}};
        const auto now = GetTickCount64();
        if (!snap_.decided && now >= snap_.nextAt && capture.available && machine_.phase() == Machine::Phase::idle &&
            std::hypot(capture.record.x - e.x, capture.record.y - e.y) < 60 && std::abs(capture.record.z - e.z) < 20) {
            world_.ped = capture.last;
            snap_.result = ::sixm::door::snapOffRoad(world_, e);
            snap_.nextAt = now + 3000;
            snap_.decided = snap_.result.moved || ++snap_.tries >= 3;
            if (!snap_.decided) return;  // logged once decided
            char line[300];
            if (snap_.result.moved)
                std::snprintf(line, sizeof line,
                              "SixM %s: the street door (%.2f, %.2f, %.2f) is on the road: moved %.1f m to %.2f, %.2f, %.2f, in front of %s",
                              world_.tag, e.x, e.y, e.z, snap_.result.distance, snap_.result.to.x, snap_.result.to.y, snap_.result.to.z,
                              snap_.result.why);
            else
                std::snprintf(line, sizeof line, "SixM %s: the street door (%.2f, %.2f, %.2f) stays: %s", world_.tag, e.x, e.y, e.z,
                              snap_.result.why);
            logLine(line);
        }
        if (snap_.decided && snap_.result.moved) spec_.entrance = snap_.result.to;
    }

    /// Surveying: one log line whenever the player's interior changes (checked once a second), with what a surveyor needs to
    /// name it: the handle, its name hash (compare with the low 32 bits of murmur64 of a catalogue name), its origin and room.
    void watchInterior(const CharacterCapture &capture, std::uint64_t now) {
        if (!capture.available || !capture.last.valid() || now - watchAt_ < 1000) return;
        watchAt_ = now;
        const int id = INTERIOR::GET_INTERIOR_FROM_ENTITY(capture.last);
        if (!returned() || id == watched_) return;
        const int was = watched_;
        watched_ = id;
        const auto &p = capture.record;
        char line[300];
        if (!id) {
            if (was <= 0) return;
            std::snprintf(line, sizeof line, "SixM interior: the player left interior %d; at %.2f, %.2f, %.2f", was, p.x, p.y, p.z);
        } else {
            std::uint32_t hash = 0;
            ::sixm::door::Pt origin{};
            const bool info = World::interiorInfo(id, hash, origin);
            const Hash room = INTERIOR::GET_ROOM_KEY_FROM_ENTITY(capture.last);
            const bool roomOk = returned();
            std::snprintf(line, sizeof line,
                          "SixM interior: the player is in interior %d name 0x%08X origin %.2f, %.2f, %.2f room 0x%08X; at %.2f, %.2f, %.2f%s", id,
                          unsigned(hash), origin.x, origin.y, origin.z, roomOk ? unsigned(room) : 0u, p.x, p.y, p.z,
                          info ? "" : " (GET_INTERIOR_LOCATION_AND_NAMEHASH did not return)");
        }
        logLine(line);
    }

    ::sixm::door::Spec specOf(const PresentationRecord &r) {
        if (kind_ == Kind::pool) return poolSpecOf(r);
        ::sixm::door::Spec s;
        std::snprintf(label_, sizeof label_, "%.*s", int(sizeof r.doorLabel), r.doorLabel);  // the prompt names the home
        if (!r.doorEntrance.set || !r.doorInside.set) return s;
        s.entrance = {true, r.doorEntrance.x, r.doorEntrance.y, r.doorEntrance.z, r.doorEntranceHeading};
        s.inside = {true, r.doorInside.x, r.doorInside.y, r.doorInside.z, r.doorInsideHeading};
        s.interiorHash = r.doorInteriorHash;
        s.setCount = std::min<std::uint32_t>(r.doorSetCount, std::uint32_t(s.sets.size()));
        for (std::uint32_t i = 0; i < s.setCount; ++i) s.sets[i] = r.doorSets[i];
        s.moveSerial = r.doorMoveSerial;
        s.moveTo = r.doorMoveTo;
        s.moveStamp = r.doorMoveStamp;
        return s;
    }
    /// The pool hall door (online.pool_door): no entity sets; an interior only when the server says the inside point is in one.
    ::sixm::door::Spec poolSpecOf(const PresentationRecord &r) {
        ::sixm::door::Spec s;
        std::snprintf(label_, sizeof label_, "%.*s", int(sizeof r.poolDoorLabel), r.poolDoorLabel);
        if (!r.poolDoorEntrance.set || !r.poolDoorInside.set) return s;
        s.entrance = {true, r.poolDoorEntrance.x, r.poolDoorEntrance.y, r.poolDoorEntrance.z, r.poolDoorEntranceHeading};
        s.inside = {true, r.poolDoorInside.x, r.poolDoorInside.y, r.poolDoorInside.z, r.poolDoorInsideHeading};
        s.needInterior = r.poolDoorInterior != 0;
        s.interiorHash = r.poolDoorInteriorHash;
        s.moveSerial = r.poolDoorMoveSerial;
        s.moveTo = r.poolDoorMoveTo;
        s.moveStamp = r.poolDoorMoveStamp;
        return s;
    }
    /// mayMoveLocal costs several natives: asked only near a door, during a transition or with a server move waiting.
    ::sixm::door::Me meOf(const CharacterCapture &capture) const {
        ::sixm::door::Me me;
        me.available = capture.available && capture.last.valid();
        me.interval = capture.interval;
        me.sequence = capture.record.sequence;
        me.x = capture.record.x; me.y = capture.record.y; me.z = capture.record.z;
        if (!me.available || !spec_.usable()) return me;
        const bool atDoor = ::sixm::door::atPoint(me, spec_.entrance, 3) || ::sixm::door::atPoint(me, spec_.inside, 3) ||
                            (spec_.table.set && std::hypot(me.x - spec_.table.x, me.y - spec_.table.y) <= spec_.tableRadius &&
                             std::abs(me.z - spec_.table.z) <= spec_.tableHeight);
        const bool waiting = machine_.movePending(spec_);
        if (atDoor || waiting || machine_.phase() != Machine::Phase::idle) me.mayMove = mayMoveLocal(capture);
        return me;
    }
};
