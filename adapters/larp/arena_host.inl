// SixM Arcade in the game (docs/developers/ARENA.md). Included on the ViceHook game script fiber by vicehook_callback.cpp,
// after the power hosts. The server says what the arena is; this builds it, puts the player in it and out again, and draws:
//   * the stage as frozen stock objects (arena_kit.hpp, arena_stands.hpp), a few made a frame, moved by the arena clock;
//   * the player's way in and out (arena_player.hpp), exactly the arena's weapons (arena_arms.hpp, with the SixM Menu),
//     pushes, what moving pieces do to whoever is in their way, the own car, watching the others;
//   * edges, colours, symbols, marks and trails over the picture (arena_draw.hpp) and the match HUD (arena_hud.hpp).
// Every end (the server's Leave, a lost connection or client, a new session) is out(): nothing of it stays.
//
// Larp\mods\sixm-arena.off switches all of it off. Larp\mods\sixm-arena-test.flag (first word: stage or show) makes a small
// arena over the player without a server, for as long as the file is there. NOTHING OF THIS HAS BEEN SEEN IN THE GAME YET
// (12-25): IN-GAME CHECK marks what only the game can answer. A native that does not return is not used again this session.
class ArenaHost {
    using V3 = arena::V3;
    static constexpr float kBody = 1.03f;  ///< a body's origin over its feet, as the server counts it
    static constexpr std::uint64_t kModelMs = 15000;

    static bool yes(BOOL v) { return (std::uint32_t(v) & 0xFF) != 0; }
    static Vector3 vec(V3 p) { return Vector3{p.x, p.y, p.z}; }
    static bool finite(const Vector3 &v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
    template <class... A> static void say(const char *format, A... a) {
        char line[384];
        std::snprintf(line, sizeof line, format, a...);
        logLine(line);
    }
    /// The parts that do not work here, by name.
    struct Parts {
        std::set<std::string_view> off;
        bool can(std::string_view name) const { return !off.contains(name); }
        bool did(std::string_view name) {
            if (returned()) return true;
            if (off.insert(name).second) say("SixM arena: %s did not return; not used again this session", std::string(name).c_str());
            return false;
        }
    };
    Parts parts_;
    static std::optional<V3> coords(const Entity &e) {
        const Vector3 v = ENTITY::GET_ENTITY_COORDS(e, FALSE);
        if (!returned() || !finite(v)) return std::nullopt;
        return V3{v.x, v.y, v.z};
    }
    /// How fast something goes, from where it was: GET_ENTITY_VELOCITY's hash is not settled on this build.
    struct Meter {
        V3 at{}, speed{};
        double ms{};
        bool set{};
        void see(std::optional<V3> p, double now) {
            if (!p) return void(*this = {});
            const float dt = float(now - ms) / 1000.f;
            if (set && dt < .004f) return;
            const V3 v = set && dt < .5f ? (*p - at) * (1 / dt) : V3{};
            const bool jump = arenaFar(v, {}) > 90;  // put there
            speed = jump ? V3{} : speed + (v - speed) * std::min(1.f, dt * 18);
            at = *p, ms = now, set = true;
        }
    };
    Meter going_;  ///< the player's body, or the arena's own car they drive
    static void velocity(const Entity &e, V3 v) { vh::invoke<void>(0x91692E90E3664484ull, e, vec(v)), (void)returned(); }
    static bool exists(const Entity &e) {
        const BOOL there = ENTITY::DOES_ENTITY_EXIST(e);
        return returned() && yes(there);
    }

    /// What the stage costs, one line every 10 s while it stands.
    struct Costs {
        double stands{}, skins{}, draw{}, hud{}, place{}, spawnMost{};
        unsigned frames{}, spawned{}, placed{}, shown{}, solid{}, erased{};
        std::uint64_t at{};
        static double ms() {
            LARGE_INTEGER t{}, f{};
            QueryPerformanceCounter(&t), QueryPerformanceFrequency(&f);
            return double(t.QuadPart) * 1000. / double(f.QuadPart);
        }
        struct Take {
            double &to, from{ms()};
            explicit Take(double &t) : to(t) {}
            ~Take() { to += ms() - from; }
            Take(const Take &) = delete;
        };
    };
    Costs costs_;

    // ---- the stage's objects -------------------------------------------------------------------------------------------
    struct World {
        using Object = ::Object;
        ArenaHost &h;
        std::map<const char *, std::uint64_t> asked;
        std::set<std::string_view> ours;  ///< SixM's own models this game has loaded once
        int turn{};  ///< how the game takes a rotation: 0 not known yet, 1 radians, 2 degrees

        // Objects are made side by side: ViceHook gives a ticket, and the finished one waits here for whoever asks for its
        // model next (they are all alike until they are placed). One after the other took the game a frame each.
        struct Making { std::uint32_t ticket; const char *model; std::uint64_t at; };
        struct Made { Object object; std::uint64_t at; };
        std::vector<Making> making;
        std::map<const char *, std::vector<Made>> made;
        std::map<const char *, int> open;  ///< asked for in this frame and not there yet
        using Begin = std::uint32_t (*)(std::uint64_t, Vector3);
        using Poll = int (*)(std::uint32_t, Object *);
        Begin begin{};
        Poll poll{};
        int wayKnown{};  ///< 1: ViceHook has them, 2: an older one, which waits for each
        static constexpr std::size_t kMaking = 24;

        bool busy() const { return !making.empty() || !made.empty(); }
        std::size_t waiting(const char *model) const {
            std::size_t n = 0;
            for (const auto &m : making) n += m.model == model;
            return n;
        }
        static std::uintptr_t game() { return reinterpret_cast<std::uintptr_t>(getGameBase()); }
        /// Before the stage asks, once a frame: takes what the game has finished; nobody wanted it for a while: away with it.
        void frame(std::uint64_t now) {
            open.clear();
            for (auto it = making.begin(); it != making.end();) {
                Object o{};
                const int r = poll(it->ticket, &o);
                if (!r) {
                    ++it;
                    continue;
                }
                if (r > 0 && o.valid()) {
                    dress(o);
                    made[it->model].push_back({o, now});
                    h.costs_.spawnMost = std::max(h.costs_.spawnMost, double(now - it->at));
                }
                it = making.erase(it);
            }
            for (auto it = made.begin(); it != made.end();) {
                auto &list = it->second;
                std::erase_if(list, [&](const Made &m) { return now - m.at > 2000 && (erase(m.object), true); });
                it = list.empty() ? made.erase(it) : std::next(it);
            }
        }
        /// As every piece begins: ours, frozen, nothing breaks it, out of sight and not solid.
        void dress(Object o) {
            ENTITY::SET_ENTITY_AS_MISSION_ENTITY(o, TRUE, TRUE);
            ENTITY::FREEZE_ENTITY_POSITION(o, TRUE);
            ENTITY::SET_ENTITY_INVINCIBLE(o, TRUE);
            vh::invoke<void>(0xDE3E9304FE45C512ull, o, TRUE);  // SET_DISABLE_FRAG_DAMAGE: a panel must not break in one game only
            ENTITY::SET_ENTITY_LOD_DIST(o, 500);               // IN-GAME CHECK: theirs is 60 to 100 m
            ENTITY::SET_ENTITY_COLLISION(o, FALSE, FALSE, FALSE);
            ENTITY::SET_ENTITY_VISIBLE(o, FALSE);
        }
        ArenaMade create(const char *model, const ArenaSpot &at, Object &o) {
            o = Object{};
            if (const auto it = made.find(model); it != made.end() && !it->second.empty()) {
                o = it->second.back().object, it->second.pop_back();
                asked.erase(model);
                place(o, at);
                return ArenaMade::yes;
            }
            const auto now = GetTickCount64();
            const auto key = sixm::rage::key64(model);
            const auto since = asked.try_emplace(model, now).first->second;
            if (std::string_view(model).starts_with("sixm_") && ours.insert(model).second) ownFilesWatch(30000, true);  // as the hoverbike's
            const std::size_t mine = waiting(model);
            if (std::size_t(++open[model]) <= mine || making.size() >= kMaking) return ArenaMade::wait;  // one is on its way for each that asks
            const bool late = now - since > kModelMs && !mine;
            const auto missing = [&](const char *why) {
                asked.erase(model);
                say("SixM arena: model missing: %s (%s)", model, why);
                return ArenaMade::missing;
            };
            vh::invoke<void>(0x9DB903CF05D701C5ull, key, FALSE);  // REQUEST_MODEL
            const auto loaded = vh::invoke<std::uint64_t>(0x622A2E49ED7C4747ull, key);  // HAS_MODEL_LOADED
            if (!returned() || (loaded & 0xFF) == 0) return late ? missing("not loaded after 15 s") : ArenaMade::wait;
            if (script_room::left(game()) <= making.size()) return late ? missing("the game has no room for more objects") : ArenaMade::wait;
            if (!wayKnown) {
                const HMODULE hook = GetModuleHandleW(L"ViceHook.dll");
                begin = hook ? reinterpret_cast<Begin>(reinterpret_cast<void *>(GetProcAddress(hook, "spawnObjectBegin"))) : nullptr;
                poll = hook ? reinterpret_cast<Poll>(reinterpret_cast<void *>(GetProcAddress(hook, "spawnObjectPoll"))) : nullptr;
                wayKnown = begin && poll ? 1 : 2;
                if (wayKnown == 2) say("SixM arena: this ViceHook makes one object a frame");
            }
            ++h.costs_.spawned;
            if (wayKnown == 1) {
                if (const auto ticket = begin(key, vec(at.at))) {
                    making.push_back({ticket, model, now});
                    return ArenaMade::wait;
                }
                return late ? missing("the game did not begin it") : ArenaMade::wait;
            }
            if (!spawnObject(key, vec(at.at), &o) || !o.valid()) {
                o = Object{};
                return late ? missing("spawnObject refused it") : ArenaMade::wait;
            }
            asked.erase(model);
            dress(o);
            place(o, at);
            return ArenaMade::yes;
        }
        void place(Object o, const ArenaSpot &s) {
            Costs::Take take(h.costs_.place);
            ++h.costs_.placed;
            ENTITY::SET_ENTITY_COORDS_NO_OFFSET(o, vec(s.at), FALSE, FALSE, FALSE, -1.f);
            rotate(o, s);
        }
        /// As HouseHost::rotate: radians or degrees, found out once from the forward of a part that is clearly turned.
        void rotate(Object o, const ArenaSpot &s) {
            const auto set = [&](float k) { ENTITY::SET_ENTITY_ROTATION(o, Vector3{s.pitch * k, s.roll * k, s.yaw * k}, 2, TRUE); };
            constexpr float degrees = 180.f / std::numbers::pi_v<float>;
            if (!turn && (std::abs(s.yaw) > .5f || std::abs(s.pitch) > .5f)) {
                const auto want = house::axesOf(s.pitch, s.roll, s.yaw).y;
                for (int unit = 1; unit <= 2 && !turn; ++unit) {
                    set(unit == 1 ? 1.f : degrees);
                    const Vector3 f = ENTITY::GET_ENTITY_FORWARD_VECTOR(o);
                    if (returned() && finite(f) && f.x * want.x + f.y * want.y + f.z * want.z > .97f) turn = unit;
                }
                say("SixM arena: rotations are %s", turn == 1 ? "radians" : turn == 2 ? "degrees" : "neither radians nor degrees: the pieces may stand wrong");
                if (!turn) turn = 1;
            }
            set(turn == 2 ? degrees : 1.f);
        }
        void solid(Object o, bool on) { ++h.costs_.solid, ENTITY::SET_ENTITY_COLLISION(o, on ? TRUE : FALSE, on ? TRUE : FALSE, FALSE); }
        void show(Object o, bool on) { ++h.costs_.shown, ENTITY::SET_ENTITY_VISIBLE(o, on ? TRUE : FALSE); }
        bool there(Object o) { return exists(o) || !returned(); }
        void erase(Object o) {
            if (!exists(o)) return;
            ++h.costs_.erased;
            ENTITY::SET_ENTITY_AS_MISSION_ENTITY(o, TRUE, TRUE);
            Entity ref = o;  // the DELETE natives take the address of a reference and clear it
            ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&ref));
        }
    };

    // ---- the player's body ---------------------------------------------------------------------------------------------
    struct Body {
        ArenaHost &h;
        Ped ped{};
        bool here{};
        Entity frozen{};
        std::uint64_t frozeAt{}, focusAt{}, revivedAt{};
        unsigned revives{};

        bool there() const { return here; }
        /// The arena's own car, when this player drives it. Any other car stays behind.
        Vehicle car() const { return h.drives_ ? h.carObj_ : Vehicle{}; }
        bool dead() const {
            const BOOL d = ENTITY::IS_ENTITY_DEAD(ped);
            return returned() && yes(d);
        }
        void revive() {
            const auto now = GetTickCount64();
            if (now - revivedAt < 500 || !h.parts_.can("RESURRECT_PED")) return;
            revivedAt = now;
            PED::RESURRECT_PED(ped);  // IN-GAME CHECK: never used by SixM before; else the game's own respawn brings a new body
            if (!h.parts_.did("RESURRECT_PED")) return;
            TASK::CLEAR_PED_TASKS_IMMEDIATELY(ped, FALSE, FALSE);
            fill();
            say("SixM arena: brought back to life (try %u): %s", ++revives, dead() ? "still dead" : "alive");
        }
        void fill(int permille = 1000) {
            const int most = ENTITY::GET_ENTITY_MAX_HEALTH(ped, FALSE);
            if (returned() && most > 0) ENTITY::SET_ENTITY_HEALTH(ped, std::max(1, most * std::clamp(permille, 1, 1000) / 1000), Entity{}, FALSE, FALSE), (void)returned();
        }
        V3 feet() const {
            if (const auto c = car(); c.valid())
                if (const auto at = coords(c)) return *at;
            const auto at = coords(ped);
            return at ? *at - V3{0, 0, kBody} : V3{};
        }
        float heading() const {
            const float r = ENTITY::GET_ENTITY_HEADING(ped);
            return returned() && std::isfinite(r) ? arena::turned(-r * 180.f / std::numbers::pi_v<float>) : 0.f;
        }
        bool put(V3 feet, float clockwise) {
            const auto now = GetTickCount64();
            const float r = -clockwise * std::numbers::pi_v<float> / 180.f;
            arenaGate.movedUntil = now + 3000;
            h.pushes_.clear(), h.ride_.reset();
            if (const auto c = car(); c.valid()) {
                ENTITY::SET_ENTITY_COORDS_NO_OFFSET(c, vec(feet + V3{0, 0, .8f}), FALSE, FALSE, FALSE, -1.f);
                ENTITY::SET_ENTITY_ROTATION(c, Vector3{0, 0, 0}, 2, TRUE);  // on its wheels
                ENTITY::SET_ENTITY_HEADING(c, r);
                velocity(c, {});
                VEHICLE::SET_VEHICLE_ON_GROUND_PROPERLY(c, TRUE, 0, FALSE);
                return returned();
            }
            if (const BOOL in = PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE); returned() && yes(in)) TASK::CLEAR_PED_TASKS_IMMEDIATELY(ped, FALSE, FALSE);
            if (h.entering_ || !h.player_.inside()) TASK::CLEAR_PED_TASKS_IMMEDIATELY(ped, FALSE, FALSE), h.entering_ = false;
            ENTITY::SET_ENTITY_COORDS_NO_OFFSET(ped, vec(feet + V3{0, 0, kBody}), FALSE, FALSE, FALSE, -1.f);
            const bool ok = returned();
            ENTITY::SET_ENTITY_HEADING(ped, r);
            velocity(ped, {});
            return ok;
        }
        void hold(bool on) {
            const auto now = GetTickCount64();
            const Entity want = car().valid() ? Entity(car()) : Entity(ped);
            if (frozen.valid() && (!on || !(frozen == want))) {
                if (exists(frozen)) ENTITY::FREEZE_ENTITY_POSITION(frozen, FALSE), (void)returned();
                frozen = Entity{};
            }
            if (!on) return;
            if (!frozen.valid() || now - frozeAt > 500) {
                ENTITY::FREEZE_ENTITY_POSITION(want, TRUE);
                (void)returned();
                frozen = want, frozeAt = now;
            }
            h.stillKeys();
        }
        bool ground() const {
            const BOOL loaded = ENTITY::HAS_COLLISION_LOADED_AROUND_ENTITY(ped);
            return !returned() || yes(loaded);
        }
        void focus(const V3 *at) {
            const auto now = GetTickCount64();
            if (!at) {
                STREAMING::CLEAR_FOCUS(), (void)returned();
                focusAt = 0;
            } else if (now - focusAt > 500) {
                STREAMING::SET_FOCUS_POS_AND_VEL(vec(*at), Vector3{0, 0, 0}), (void)returned();
                focusAt = now;
            }
        }
        void watch(bool on) {
            if (on)
                if (const BOOL in = PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE); returned() && yes(in)) TASK::CLEAR_PED_TASKS_IMMEDIATELY(ped, FALSE, FALSE);
            ENTITY::SET_ENTITY_VISIBLE(ped, on ? FALSE : TRUE);
            ENTITY::SET_ENTITY_COLLISION(ped, on ? FALSE : TRUE, on ? FALSE : TRUE, FALSE);
            (void)returned();
            if (!on) h.closeCamera();
        }
    };
    struct Hands {
        const Ped &ped;
        std::uint64_t body() const { return ped.valid() ? (ped.a ^ (ped.b << 1)) | 1 : 0; }
        std::uint32_t inHand() const {
            alignas(16) std::uint64_t out[2] = {};
            vh::invoke<std::uint64_t>(0x465FE2ABC5781BB4ull, ped, out, 0, FALSE);  // GET_CURRENT_PED_WEAPON
            return returned() ? std::uint32_t(out[0]) : 0;
        }
        std::uint32_t unarmed() const {
            const Hash h = WEAPON::_GET_DEFAULT_UNARMED_WEAPON_HASH(ped);
            return returned() ? std::uint32_t(h) : 0;
        }
        void draw(std::uint32_t hash) const {
            if (hash) WEAPON::SET_CURRENT_PED_WEAPON(ped, Hash(hash), TRUE, 0, FALSE, FALSE, 0), (void)returned();
        }
        bool owns(std::uint32_t hash) const {
            const BOOL a = WEAPON::IS_PED_CARRYING_WEAPON(ped, Hash(hash));  // on the body: one put by somewhere cannot be drawn
            return (returned() && yes(a)) || (hash && inHand() == hash);
        }
        std::uint32_t type(std::uint32_t hash) const {
            const auto t = WEAPON::GET_PED_AMMO_TYPE_FROM_WEAPON(ped, Hash(hash));
            return returned() ? std::uint32_t(t) : 0;
        }
        int ammo(std::uint32_t type) const {
            const int n = WEAPON::GET_PED_AMMO_BY_TYPE(ped, Hash(type));
            return returned() ? n : 0;
        }
        void setAmmo(std::uint32_t type, int n) const { WEAPON::SET_PED_AMMO_BY_TYPE(ped, Hash(type), n, 0), (void)returned(); }
    };

    // ---- state ---------------------------------------------------------------------------------------------------------
    HeldChannel<ArenaInV1> inbox_;
    HeldChannel<ArenaOutV1> outbox_;
    std::unique_ptr<ArenaInV1> in_ = std::make_unique<ArenaInV1>();
    ArenaReceiver link_;
    ArenaClock clock_;
    arena::StageModel model_;
    World world_{*this};
    ArenaStands<World> stands_;
    ArenaSkins<World> skins_;
    ArenaPlayer player_;
    Body body_{*this};
    ArenaArms arms_;
    ArenaMatch match_;
    arena::wire::Rules rules_{};
    std::map<std::uint16_t, arena::Mark> marks_;
    std::map<std::uint16_t, std::uint64_t> follow_;  ///< a mark that goes with a player
    float pace_{1};
    Ped paced_{};
    std::map<std::uint64_t, arena::wire::Member> members_;
    struct Tail { arena::wire::Trail how; ArenaTrail line; };
    std::map<std::uint64_t, Tail> trails_;
    std::optional<arena::wire::Car> car_;
    Vehicle carObj_{};
    bool drives_{}, carLocked_{}, leaving_{}, entering_{}, off_{}, skinsOff_{}, skinsFit_{};
    std::uint32_t skinsFor_{};
    std::uint64_t self_{}, checkAt_{}, carAt_{}, armsAt_{}, touchAt_{}, hideAt_{}, quietSince_{}, softUntil_{};
    std::uint32_t readyFor_{};
    const char *failSaid_{};
    bool armourSaid_{};
    std::uint32_t armsLate_{};
    std::uint64_t armsSince_{};
    // Riding: the piece under the player before the pieces moved, and where they stood.
    struct Ride { std::uint16_t id{}; V3 at{}; arena::Pose pose{}; };
    std::optional<Ride> ride_;
    double lastMs_{};
    // Pushes that wait or last.
    struct Push { V3 speed{}; int ms{}; std::uint64_t told{}, began{}, down{}; };
    std::vector<Push> pushes_;
    // Keys.
    ArenaKey action_, alt_;
    // Crashes of the own car.
    float carSpeed_{};
    std::uint64_t carSpeedAt_{};
    std::map<std::uint64_t, std::uint64_t> hits_;
    // Watching.
    ScriptCamera camera_;
    std::uint64_t watched_{}, watchFocusAt_{};
    bool camOpen_{};
    ArenaHidden hidden_;
    // The picture.
    float shade_{}, aspect_{16.f / 9};
    std::uint64_t shadeAt_{}, farUntil_{};
    int askNative_{};       ///< the own projection is checked against the game's: >0 agreed, <0 the game's is used
    std::uint64_t eyeCheckAt_{};
    bool lightsSaid_{};
    // The local test.
    std::optional<ArenaScene> scene_;
    std::size_t sceneStep_{};
    std::int64_t sceneFrom_{};
    bool sceneRuns_{};

    static double localMs() { return double(presentationMicros()) / 1000.; }
    std::int64_t clockNow() const {
        if (scene_) return sceneRuns_ ? std::int64_t(localMs()) - sceneFrom_ : 0;
        return clock_.known() ? clock_.now(localMs()) : 0;
    }
    bool clockKnown() const { return scene_ || clock_.known(); }

    void ask(arena::wire::Ask a) {
        a.arena = player_.arena();
        if (!scene_ && a.arena) link_.ask(a);
    }
    static arena::wire::Ask question(arena::wire::Ask::What what) {
        arena::wire::Ask a{};
        a.what = what;
        return a;
    }

    // ---- what the server says ------------------------------------------------------------------------------------------
    void hear(const arena::wire::Message &m, std::uint64_t now) {
        namespace w = arena::wire;
        const auto here = [&](std::uint32_t arena) { return arena && arena == player_.arena(); };
        if (const auto *s = std::get_if<w::Stage>(&m)) {
            clearStage();
            player_.stage(*s);
            rules_ = s->rules, pace_ = 1;
            arenaGate.minute = s->minute;
            arenaGate.weather = s->weather.empty() ? 0 : WorldSettings::weatherHashOf(s->weather);
            say("SixM arena: arena %u at %.0f, %.0f, %.0f, turned %.0f", s->arena, s->frame.origin.x, s->frame.origin.y, s->frame.origin.z, s->frame.heading);
        } else if (const auto *r = std::get_if<w::RulesNow>(&m)) {
            if (here(r->arena)) rules_ = r->rules;
        } else if (const auto *p = std::get_if<w::Pieces>(&m)) {
            if (here(p->arena)) model_.add(*p);
        } else if (const auto *b = std::get_if<w::Built>(&m)) {
            if (!here(b->arena)) return;
            if (!model_.built(*b)) say("SixM arena: build %u is not whole; it is left out", b->build);
            else player_.built(*b);
        } else if (const auto *c = std::get_if<w::Change>(&m)) {
            if (here(c->arena)) model_.change(*c);
        } else if (const auto *v = std::get_if<w::Move>(&m)) {
            if (here(v->arena)) model_.move(*v);
        } else if (const auto *k = std::get_if<w::Marks>(&m)) {
            if (here(k->arena))
                for (const auto &one : k->marks)
                    if (marks_.size() < arena::maxMarks || marks_.contains(one.id)) marks_[one.id] = one, follow_.erase(one.id);
        } else if (const auto *u = std::get_if<w::Unmark>(&m)) {
            if (!here(u->arena)) return;
            if (u->which.all) marks_.clear(), follow_.clear();
            for (const auto id : u->which.ids) marks_.erase(id), follow_.erase(id);
        } else if (const auto *with = std::get_if<w::Follow>(&m)) {
            if (here(with->arena))
                for (const auto &one : with->marks)
                    if (marks_.contains(one.mark)) follow_[one.mark] = one.entity;
        } else if (const auto *pace = std::get_if<w::Pace>(&m)) {
            if (here(pace->arena)) pace_ = pace->factor;
        } else if (const auto *place = std::get_if<w::Place>(&m)) {
            if (!here(place->arena)) return;
            if (place->enter) {
                entering_ = true;
                arms_.enter(hands());
                arms_.loadout(hands(), {});  // none until it is told which
                if (body_.there()) body_.fill();
                say("SixM arena: into arena %u (place %u)", place->arena, place->serial);
            }
            const V3 to = player_.frame().toWorld(place->at);
            if (body_.there() && arenaFar(body_.feet(), to) > 60) farUntil_ = now + 12000;
            player_.place(*place, now, body_);
        } else if (const auto *f = std::get_if<w::Freeze>(&m)) player_.freeze(*f);
        else if (const auto *leave = std::get_if<w::Leave>(&m)) {
            if (leave->arena && !here(leave->arena)) return;
            player_.leave(*leave, now);
            out(leave->why == w::Why::closed ? "the arena closed" : leave->why == w::Why::quit ? "the server lets go" : leave->why == w::Why::cannot ? "this game could not build it" : "left");
        } else if (const auto *load = std::get_if<w::Loadout>(&m)) {
            if (here(load->arena)) loadout(*load);
        } else if (const auto *car = std::get_if<w::Car>(&m)) {
            if (!here(car->arena)) return;
            releaseCar();
            if (car->entity) car_ = *car;
        } else if (const auto *push = std::get_if<w::Push>(&m)) {
            const bool me = push->entity == self_ || (car_ && push->entity == car_->entity);
            if (here(push->arena) && me && pushes_.size() < 4) pushes_.push_back({arena::wire::worldWay(player_.frame(), push->speed), int(push->ragdollMs), now});
        } else if (const auto *watch = std::get_if<w::Spectate>(&m)) player_.spectate(*watch);
        else if (const auto *t = std::get_if<w::Trail>(&m)) {
            if (!here(t->arena)) return;
            if (!t->on) trails_.erase(t->entity);
            else trails_[t->entity].how = *t;
        } else if (const auto *list = std::get_if<w::Members>(&m)) {
            if (!here(list->arena)) return;
            for (const auto &one : list->members) {
                if (one.flags & w::Member::gone) members_.erase(one.entity), trails_.erase(one.entity);
                else members_[one.entity] = one;
            }
        } else if (const auto *h = std::get_if<w::Hud>(&m)) {
            if (here(h->arena)) match_.apply(*h, now);
        }
    }
    void loadout(const arena::wire::Loadout &l) {
        std::vector<ArenaArms::Item> items;
        for (const auto &w : l.weapons) items.push_back({w.hash, int(w.ammo)});
        arms_.loadout(hands(), std::move(items));
        armsSince_ = GetTickCount64(), armsLate_ = 0;
        if (l.health > 0 && body_.there()) body_.fill(l.health);
        if (l.armour > 0 && !armourSaid_) armourSaid_ = true, say("SixM arena: this game build has no native for body armour; it is left out");
    }
    Hands hands_{body_.ped};
    Hands &hands() { return hands_; }

    // ---- every way out -------------------------------------------------------------------------------------------------
    void clearStage() {
        skins_.clear(world_), stands_.clear();
        model_.clear();
        marks_.clear(), follow_.clear(), members_.clear(), trails_.clear();
        match_.clear();
        pushes_.clear(), ride_.reset(), hits_.clear();
        readyFor_ = 0, failSaid_ = nullptr;
        releaseCar();
        world_.asked.clear();
    }
    /// The arena is over: everything but the player's own way back (ArenaPlayer) ends in this frame.
    void out(const char *why) {
        const bool had = stands_.objects() || arms_.on() || match_.any() || player_.busy();
        clearStage();
        arms_.leave(hands());
        rules_ = {}, pace_ = 1;
        arenaGate.minute = -1, arenaGate.weather = 0;
        scene_.reset(), sceneRuns_ = false;
        if (had) say("SixM arena: over (%s); %zu objects to take away", why, stands_.left());
    }
    void lost(const char *why, bool home, std::uint64_t now) {
        player_.lost(now, home);
        out(why);
    }

    // ---- the player in the arena ---------------------------------------------------------------------------------------
    static void stillKeys() {
        static constexpr std::array keys{anim::joaat("INPUT_MOVE_LR"), anim::joaat("INPUT_MOVE_UD"), anim::joaat("INPUT_SPRINT"), anim::joaat("INPUT_JUMP"),
                                         anim::joaat("INPUT_DUCK"), anim::joaat("INPUT_ENTER"), anim::joaat("INPUT_VEH_EXIT"), anim::joaat("INPUT_ATTACK"),
                                         anim::joaat("INPUT_AIM"), anim::joaat("INPUT_MELEE_ATTACK_LIGHT"), anim::joaat("INPUT_MELEE_ATTACK_HEAVY"), anim::joaat("INPUT_COVER"),
                                         anim::joaat("INPUT_VEH_ACCELERATE"), anim::joaat("INPUT_VEH_BRAKE"), anim::joaat("INPUT_VEH_MOVE_LR"), anim::joaat("INPUT_VEH_MOVE_UD"),
                                         anim::joaat("INPUT_VEH_ATTACK")};
        for (const auto key : keys) PAD::DISABLE_CONTROL_ACTION(0, Hash(key), TRUE);
        noFiring();
    }
    static void noFiring() {
        const auto player = PLAYER::GET_PLAYER_INDEX();
        if (returned() && player >= 0) PLAYER::DISABLE_PLAYER_FIRING(Any(player), TRUE);
        (void)returned();
    }
    /// Whoever falls falls: the game offers the parachute of the player's own save, and with it a fall would take as long as they like.
    void noParachute() const {
        if (going_.speed.z > -6.5f) return;  // a jump on the stage lands more slowly than that
        for (const auto key : {anim::joaat("INPUT_SPRINT"), anim::joaat("INPUT_JUMP"), anim::joaat("INPUT_PARACHUTE_DEPLOY"), anim::joaat("INPUT_ENTER")}) PAD::DISABLE_CONTROL_ACTION(0, Hash(key), TRUE);
    }
    /// The arena's own car: found, kept as the server wants it, let go.
    void tendCar(OwnedVehicles &vehicles, std::uint64_t now) {
        drives_ = false;
        if (!car_) return;
        Vehicle car{};
        if (!vehicles.shownCar(car_->entity, car)) {
            carObj_ = {};
            return;
        }
        const bool fresh = !(carObj_ == car);
        carObj_ = car;
        const Entity driver = VEHICLE::GET_PED_IN_VEHICLE_SEAT(car, -1);
        drives_ = returned() && driver.valid() && driver == Entity(body_.ped);
        if (car_->locked && drives_)
            for (const auto key : {anim::joaat("INPUT_VEH_EXIT"), anim::joaat("INPUT_ENTER")}) PAD::DISABLE_CONTROL_ACTION(0, Hash(key), TRUE);
        if (!fresh && now - carAt_ < 500) return;
        carAt_ = now;
        VEHICLE::SET_VEHICLE_DOORS_LOCKED(car, car_->locked ? 2 : 1);
        if (fresh || car_->strong != carLocked_) {
            carLocked_ = car_->strong;
            VEHICLE::SET_VEHICLE_STRONG(car, car_->strong ? TRUE : FALSE);
            VEHICLE::SET_VEHICLE_CAN_BE_VISIBLY_DAMAGED(car, car_->strong ? FALSE : TRUE);
            VEHICLE::SET_VEHICLE_TYRES_CAN_BURST(car, car_->strong ? FALSE : TRUE);
        }
        if (drives_ && !rules_.carsBurn) {  // smokes at most: a fire would end the round for the wrong reason
            const float engine = VEHICLE::GET_VEHICLE_ENGINE_HEALTH(car);
            if (returned() && std::isfinite(engine) && engine < .45f) VEHICLE::SET_VEHICLE_ENGINE_HEALTH(car, .45f);
        }
        (void)returned();
    }
    void releaseCar() {
        if (car_ && carObj_.valid() && exists(carObj_)) {
            VEHICLE::SET_VEHICLE_DOORS_LOCKED(carObj_, 1);
            VEHICLE::SET_VEHICLE_STRONG(carObj_, FALSE);
            VEHICLE::SET_VEHICLE_CAN_BE_VISIBLY_DAMAGED(carObj_, TRUE);
            VEHICLE::SET_VEHICLE_TYRES_CAN_BURST(carObj_, TRUE);
            (void)returned();
        }
        car_.reset(), carObj_ = {}, drives_ = false;
    }
    /// What moves takes along who stands on it, throws or pushes who is in its way. dt: seconds since the last frame.
    void carry(std::int64_t ms, float dt, std::uint64_t now) {
        const auto was = std::exchange(ride_, std::nullopt);
        if (!player_.playing() || player_.held() || !pushes_.empty() || body_.dead()) return;
        const Entity what = drives_ ? Entity(carObj_) : Entity(body_.ped);
        V3 feet = body_.feet();
        V3 by{};
        if (was) {
            const auto s = stands_.stands().find(was->id);
            // A car keeps itself on a leaning plate; it is only taken along when the plate travels or turns.
            const bool travels = s != stands_.stands().end() && (arenaFar(s->second.phase.pose.at, was->pose.at) > 1e-4f || s->second.phase.pose.yaw != was->pose.yaw);
            if (s != stands_.stands().end() && s->second.solid && (travels || !drives_)) by = stands_.carried(was->id, was->at) - was->at;
        }
        // Worked out from where the pieces are, never from the engine's contact: a frozen object does not push reliably.
        if (now - touchAt_ > 1000)
            for (const auto &[id, s] : stands_.stands()) {
                using arena::Kind;
                if (!s.moved || !s.solid || (s.kind != Kind::wall && s.kind != Kind::beam && s.kind != Kind::pillar && s.kind != Kind::block)) continue;
                if (arenaFar(s.is.at, feet) > 14) continue;
                const auto t = drives_ ? arenaTouch(s.kind, s.was, s.is, feet - V3{0, 0, .4f}, dt, 1.3f, 1.4f) : arenaTouch(s.kind, s.was, s.is, feet, dt);
                if (!t) continue;
                if (std::hypot(t->speed.x, t->speed.y) >= arenaKnockFrom) {
                    touchAt_ = now;
                    pushes_.push_back({drives_ ? arenaKnock(*t) * .7f : arenaKnock(*t), 900, now});
                    return;
                }
                if (!drives_) by = by + t->out;
                break;
            }
        const float gone = std::sqrt(by.x * by.x + by.y * by.y + by.z * by.z);
        if (gone > 5e-4f && gone < 2.5f && parts_.can("carrying")) {
            // IN-GAME CHECK: a walking body keeps its step when it is moved like this.
            const auto at = coords(what);
            if (at) ENTITY::SET_ENTITY_COORDS_NO_OFFSET(what, vec(*at + by), FALSE, FALSE, FALSE, -1.f);
            if (at && drives_ && was) {
                const auto s = stands_.stands().find(was->id);
                if (const float turn = s->second.phase.pose.yaw - was->pose.yaw; std::abs(arena::turned(turn)) > .001f) {
                    const float r = ENTITY::GET_ENTITY_HEADING(what);
                    if (returned() && std::isfinite(r)) ENTITY::SET_ENTITY_HEADING(what, r + arena::turned(turn) * std::numbers::pi_v<float> / 180.f);
                }
            }
            (void)parts_.did("carrying");
            feet = feet + by;
        }
        if (const auto id = stands_.under(model_, player_.frame(), feet, ms, drives_ ? 1.2f : .5f)) ride_ = Ride{*id, feet, stands_.stands().at(*id).phase.pose};
    }
    /// The first push that lasts, as the heroes' throws do it (power_moves_host.inl).
    void throwing(std::uint64_t now) {
        if (pushes_.empty()) return;
        auto &p = pushes_.front();
        if (!player_.playing() || player_.held() || body_.dead() || now - p.told > 2500) {
            pushes_.erase(pushes_.begin());
            return;
        }
        if (drives_) {
            if (!p.began) {
                p.began = now;
                ENTITY::SET_ENTITY_DYNAMIC(carObj_, TRUE);
                PHYSICS::ACTIVATE_PHYSICS(carObj_);
                p.speed = p.speed + going_.speed;
            }
            velocity(carObj_, p.speed - V3{0, 0, 9.8f * float(now - p.began) / 1000.f});
            if (now - p.began > 200) pushes_.erase(pushes_.begin());
            return;
        }
        if (!p.began) {
            p.began = now;
            anim::RagdollParams fall;
            fall.minMs = std::max(200, p.ms), fall.maxMs = fall.minMs + 1500;
            if (p.ms > 0 && ScriptedAnimNatives::ragdoll(body_.ped, fall) == anim::Reply::failed) say("SixM arena: the player does not fall: _REQUEST_RAGDOLL_FOR_PED refused");
        }
        const BOOL limp = PED::IS_PED_RAGDOLL(body_.ped);
        if (returned() && yes(limp) && !p.down) p.down = now;
        if (now - p.began > 600 || (p.down && now - p.down > 100)) {
            pushes_.erase(pushes_.begin());
            return;
        }
        velocity(body_.ped, p.speed - V3{0, 0, p.down ? 9.8f * float(now - p.down) / 1000.f : 0.f});
    }
    /// How fast the player walks and runs. The game drops a rate over 1.15 (measured), and body_host.inl sets 1 now and then.
    void pace() {
        const float want = player_.playing() && !drives_ ? std::min(pace_, 1.15f) : 1.f;
        if (want == 1.f && !paced_.valid()) return;
        if (!parts_.can("SET_PED_MOVE_RATE_OVERRIDE")) return;
        PED::SET_PED_MOVE_RATE_OVERRIDE(body_.ped, want);
        paced_ = want == 1.f ? Ped{} : body_.ped;
        (void)parts_.did("SET_PED_MOVE_RATE_OVERRIDE");
    }
    bool other(std::uint64_t entity) const { return entity && entity != self_; }
    static bool plays(const arena::wire::Member &m) { return !(m.flags & (arena::wire::Member::watching | arena::wire::Member::dead)); }
    template <class Remotes> void keys(const Remotes &remotes, bool free, std::uint64_t now) {
        DWORD pid{};
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        const auto down = [&](int vk) { return pid == GetCurrentProcessId() && (GetAsyncKeyState(vk) & 0x8000) != 0; };
        const BOOL pad = PAD::IS_CONTROL_PRESSED(0, kContextControl);
        const bool padDown = returned() && yes(pad);
        const bool act = action_.pressed(down('T') || padDown, free, now), alt = alt_.pressed(down('B'), free, now);
        if (!act && !alt) return;
        if (player_.watching()) return next(remotes, act ? 1 : -1, now);
        if (!player_.playing() || body_.dead()) return;
        if (act && rules_.shove && !drives_) {
            auto a = question(arena::wire::Ask::What::shove);
            a.heading = body_.heading();
            a.entity = shoveTarget(body_.feet(), a.heading, [&](auto &&f) {
                remotes.forEachReplica([&](std::uint64_t entity, std::uint64_t, const Vector3 &at, std::uint64_t) {
                    if (const auto m = members_.find(entity); m != members_.end() && plays(m->second)) f(entity, V3{at.x, at.y, at.z - kBody});
                });
            });
            return ask(a);
        }
        auto a = question(arena::wire::Ask::What::key);
        a.key = alt ? arena::wire::Key::alt : arena::wire::Key::action;
        ask(a);
    }
    /// The own car ran into another player's: told with the speed it had just before.
    template <class Remotes> void crashes(const Remotes &remotes, OwnedVehicles &vehicles, std::uint64_t now) {
        if (!drives_ || !player_.playing()) return void(carSpeed_ = 0);
        const float speed = arenaFar(going_.speed, {});
        if (speed >= carSpeed_ || now - carSpeedAt_ > 350) carSpeed_ = speed, carSpeedAt_ = now;
        const BOOL hit = ENTITY::HAS_ENTITY_COLLIDED_WITH_ANYTHING(carObj_);
        if (!returned() || !yes(hit) || carSpeed_ < 2.f) return;
        const auto me = coords(carObj_);
        if (!me) return;
        std::uint64_t best = 0;
        float bestD = 6.5f;
        remotes.forEachReplica([&](std::uint64_t entity, std::uint64_t, const Vector3 &at, std::uint64_t) {
            const auto m = members_.find(entity);
            if (m == members_.end() || !plays(m->second)) return;
            if (const float d = arenaFar(*me, {at.x, at.y, at.z}); d < bestD) best = entity, bestD = d;
        });
        (void)vehicles;
        if (!best) return;
        auto &last = hits_[best];
        if (now - last < 800) return;
        last = now;
        auto a = question(arena::wire::Ask::What::hit);
        a.entity = best, a.speed = std::min(carSpeed_, 199.f);
        ask(a);
    }

    // ---- watching the others -------------------------------------------------------------------------------------------
    template <class Remotes> std::optional<V3> placeOf(const Remotes &remotes, std::uint64_t entity) const {
        std::uint64_t ticket{}, model{};
        Vector3 at{};
        if (!remotes.replicaOf(entity, ticket, at, model) || !finite(at)) return std::nullopt;
        return V3{at.x, at.y, at.z};
    }
    template <class Remotes> void next(const Remotes &remotes, int way, std::uint64_t) {
        std::vector<std::uint64_t> list;
        for (const auto &[entity, m] : members_)
            if (other(entity) && plays(m) && placeOf(remotes, entity)) list.push_back(entity);
        if (list.empty()) return void(watched_ = 0);
        const auto it = std::find(list.begin(), list.end(), watched_);
        const auto n = std::ptrdiff_t(list.size());
        const auto i = it == list.end() ? 0 : ((it - list.begin()) + way + n) % n;
        if (watched_ == list[std::size_t(i)]) return;
        watched_ = list[std::size_t(i)];
        auto a = question(arena::wire::Ask::What::watch);
        a.entity = watched_;
        ask(a);
    }
    template <class Remotes> void watchOthers(const Remotes &remotes, std::uint64_t now) {
        if (!player_.watching() || !body_.there()) return closeCamera();
        const auto m = members_.find(watched_);
        std::optional<V3> at = watched_ ? placeOf(remotes, watched_) : std::nullopt;
        if (!at || m == members_.end() || !plays(m->second)) next(remotes, 1, now), at = watched_ ? placeOf(remotes, watched_) : std::nullopt;
        if (camera_.off()) return;
        if (!camOpen_) {
            if (!camera_.make(now)) return;
            camOpen_ = true;
            const auto look = ScriptCamera::looking();
            (void)camera_.set({0, 0, 0}, look ? look->pitch : 0, 0, look ? look->yaw : 0, 0, now);
        }
        // The game's own camera goes on turning with the mouse underneath: the player looks round whom they watch.
        const auto look = ScriptCamera::looking().value_or(ScriptCamera::Look{});
        const float back = at ? 5.5f : 26.f, pitch = at ? look.pitch : std::min(look.pitch, -.35f);
        const V3 mid = at ? *at + V3{0, 0, .9f} : player_.frame().origin + V3{0, 0, 2};
        const V3 fore{-std::sin(look.yaw) * std::cos(pitch), std::cos(look.yaw) * std::cos(pitch), std::sin(pitch)};
        const V3 eye = mid - fore * back;
        if (!camera_.set({eye.x, eye.y, eye.z}, pitch, 0, look.yaw, 0, now)) return;
        (void)camera_.show(now);
        if (now - watchFocusAt_ > 500 && body_.there() && arenaFar(body_.feet(), mid) > 40) {
            STREAMING::SET_FOCUS_POS_AND_VEL(vec(mid), Vector3{0, 0, 0});
            (void)returned();
            watchFocusAt_ = now;
        }
    }
    void closeCamera() {
        const auto now = GetTickCount64();
        if (camOpen_) {
            camera_.away(now, 0);
            camOpen_ = false, watched_ = 0;
            if (watchFocusAt_) STREAMING::CLEAR_FOCUS(), (void)returned(), watchFocusAt_ = 0;
        }
        camera_.drop(now);
    }
    /// Whoever only watches is out of sight for everybody else too.
    template <class Remotes> void hideWatchers(const Remotes &remotes, std::uint64_t now) {
        if (now - hideAt_ < 300) return;
        hideAt_ = now;
        std::set<std::uint64_t> want;
        for (const auto &[entity, m] : members_)
            if (other(entity) && (m.flags & arena::wire::Member::watching)) want.insert(entity);
        const auto see = [&](std::uint64_t entity, bool on) {
            std::uint64_t ticket{}, model{};
            Vector3 at{};
            Ped ped{};
            if (!remotes.replicaOf(entity, ticket, at, model) || Remotes::replicaHandle(ticket, ped) != 1) return false;
            ENTITY::SET_ENTITY_VISIBLE(ped, on ? TRUE : FALSE);
            ENTITY::SET_ENTITY_COLLISION(ped, on ? TRUE : FALSE, on ? TRUE : FALSE, FALSE);
            return returned();
        };
        hidden_.step(want, see);
    }

    // ---- the picture ---------------------------------------------------------------------------------------------------
  public:  // hex_host.inl draws with it too
    struct Pen {
        HouseEye view;
        float w{}, h{};
        bool native{};
        int left{2000};
        bool full() const { return left <= 0; }
        V3 eye() const { return {view.at.x, view.at.y, view.at.z}; }
        static FVec f(V3 p) { return {p.x, p.y, p.z}; }
        static bool ask(V3 p, float &x, float &y) {
            const BOOL on = GRAPHICS::GET_SCREEN_COORD_FROM_WORLD_COORD(vec(p), reinterpret_cast<Any>(&x), reinterpret_cast<Any>(&y));
            return returned() && yes(on);
        }
        bool at(V3 p, float &x, float &y) const {
            if (native ? !ask(p, x, y) : !view.project(f(p), x, y)) return false;
            x *= w, y *= h;
            return true;
        }
        void rect(float x, float y, float rw, float rh, std::uint32_t rgba) {
            const float x0 = std::round(x), y0 = std::round(y), x1 = std::max(x0 + 1, std::round(x + rw)), y1 = std::max(y0 + 1, std::round(y + rh));
            drawRect(x0 / w, y0 / h, (x1 - x0) / w, (y1 - y0) / h, rgba);
        }
        void line(V3 a, V3 b, std::uint32_t rgba, float pixels, int most) {
            const FVec fore = camForward(view.yaw, view.pitch);
            const float da = dot(f(a) - view.at, fore), db = dot(f(b) - view.at, fore);
            if (da < .3f && db < .3f) return;  // the part behind the camera is cut off, not the line
            if (da < .3f) a = a + (b - a) * ((.3f - da) / (db - da));
            else if (db < .3f) b = b + (a - b) * ((.3f - db) / (da - db));
            float x0, y0, x1, y1;
            if (left <= 0 || !at(a, x0, y0) || !at(b, x1, y1)) return;
            left -= houseLine(x0, y0, x1, y1, w, h, std::max(1.f, std::round(pixels * h / 1080)), std::min(most, left), [&](float x, float y, float rw, float rh) { rect(x, y, rw, rh, rgba); });
        }
        void face(V3 a, V3 b, V3 c, V3 d, std::uint32_t rgba, int most) {
            const V3 p[4] = {a, b, c, d};
            float x[4], y[4];
            for (int i = 0; i < 4; ++i)
                if (!at(p[i], x[i], y[i])) return;
            if (left > 0) left -= houseFill(x, y, w, h, 3, std::min(most, left), [&](float rx, float ry, float rw, float rh) { rect(rx, ry, rw, rh, rgba); });
        }
    };
    std::optional<Pen> pen(std::uint64_t now) {
        const Vector3 at = CAM::GET_FINAL_RENDERED_CAM_COORD();
        if (!returned() || !finite(at)) return std::nullopt;
        const Vector3 rot = CAM::GET_FINAL_RENDERED_CAM_ROT(2);
        if (!returned() || !finite(rot)) return std::nullopt;
        float fov = CAM::GET_FINAL_RENDERED_CAM_FOV();
        if (!returned() || !std::isfinite(fov) || fov <= 0) return std::nullopt;
        constexpr float degrees = 180.f / std::numbers::pi_v<float>;
        if (fov < 3.2f) fov *= degrees;
        const HudText &hud = overlayText();
        Pen p{{{at.x, at.y, at.z}, rot.z * degrees, rot.x * degrees, fov, aspect_}, 1 / hud.pixelW(), 1 / hud.pixelH()};
        p.view.aspect = p.w / p.h;
        // The own sums save a native for every corner; whether they agree with the game is looked at twice a second.
        if (now >= eyeCheckAt_) {
            eyeCheckAt_ = now + 500;
            const FVec f = camForward(p.view.yaw, p.view.pitch), r = camRight(p.view.yaw);
            const FVec q = p.view.at + f * 20.f + r * 5.f;
            float x, y, gx, gy;
            if (p.view.project(q, x, y) && Pen::ask({q.x, q.y, q.z}, gx, gy)) {
                const bool same = std::abs(x - gx) < .012f && std::abs(y - gy) < .012f;
                const int before = askNative_;
                askNative_ = std::clamp(askNative_ + (same ? 1 : -2), -8, 8);
                if ((before >= 0) != (askNative_ >= 0) || (!before && same)) say("SixM arena: the drawing %s the game's own projection (%.3f, %.3f against %.3f, %.3f)", askNative_ >= 0 ? "agrees with" : "uses", x, y, gx, gy);
            }
        }
        p.native = askNative_ < 0;
        return p;
    }

  private:
    template <class Remotes> void trailsNow(const Remotes &remotes, OwnedVehicles &vehicles) {
        for (auto &[entity, t] : trails_) {
            std::optional<V3> at;
            if (entity == self_ || (car_ && entity == car_->entity)) at = drives_ ? coords(carObj_) : std::nullopt;
            else if (Vehicle car{}; vehicles.shownCar(entity, car)) at = coords(car);
            else at = placeOf(remotes, entity);
            if (at) t.line.add(*at - V3{0, 0, .5f}, t.how.length);
        }
    }
    template <class Remotes> bool picture(const Remotes &remotes, OwnedVehicles &vehicles, bool dark, std::int64_t ms, std::uint64_t now) {
        HudText &hud = overlayText();
        bool drew = false;
        const float dt = std::clamp(float(now - (shadeAt_ ? shadeAt_ : now)) / 1000.f, 0.f, .1f);
        shadeAt_ = now;
        if (!dark && player_.arena() && stands_.standing()) {
            trailsNow(remotes, vehicles);
            if (auto p = pen(now)) {
                int lights = 8;
                const auto light = [&](V3 at, std::uint32_t rgb, float range) {
                    if (lights-- <= 0 || !parts_.can("DRAW_LIGHT_WITH_RANGE")) return;
                    GRAPHICS::DRAW_LIGHT_WITH_RANGE(vec(at), int(rgb >> 16 & 0xFF), int(rgb >> 8 & 0xFF), int(rgb & 0xFF), range, 45.f);
                    (void)parts_.did("DRAW_LIGHT_WITH_RANGE");
                };
                for (const auto &[id, m] : marks_) {
                    const auto with = follow_.find(id);
                    if (with == follow_.end()) {
                        arenaMark(*p, player_.frame(), m, std::int64_t(now), light);
                        continue;
                    }
                    std::optional<V3> feet;  // where that player is shown in this game, now
                    if (with->second == self_) {
                        if (body_.there()) feet = coords(body_.ped);
                    } else feet = placeOf(remotes, with->second);
                    if (!feet) continue;
                    *feet = *feet - V3{0, 0, kBody};
                    arenaMark(*p, player_.frame(), m, std::int64_t(now), light, &*feet);
                }
                for (const auto &[entity, t] : trails_) arenaTrailWall(*p, t.line, t.how.colour, t.how.length, t.how.height);
                {
                    Costs::Take take(costs_.draw);
                    arenaPieces(*p, stands_, model_);
                }
                drew = true;
            }
        }
        if (!dark && match_.any()) {
            Costs::Take take(costs_.hud);
            match_.frame(now);
            const char *const caps[2] = {"T", "B"};
            drew = matchhud::draw(hud, match_, ms, clockKnown(), now, caps) || drew;
        }
        // Black while the player is taken far away: nobody should see half a stage, or the ground come in.
        const bool distant = farUntil_ && now < farUntil_ && player_.busy() && !player_.settled();
        shade_ = std::clamp(shade_ + (distant ? 6.f : -3.f) * dt, 0.f, 1.f);
        if (!distant) farUntil_ = 0;
        if (shade_ > 0) fillBox(hud, 0, 0, 1, 1, alphaByte(shade_)), drew = true;
        return drew;
    }

    // ---- the test without a server -------------------------------------------------------------------------------------
    void test(std::uint64_t now) {
        if (now >= checkAt_) {
            checkAt_ = now + 2000;
            const auto file = ownFile(L"sixm-arena-test.flag");
            const bool want = fileThere(file) && !link_.live() && body_.there();
            if (scene_ && !fileThere(file)) lost("the test file is gone", true, now);
            else if (!scene_ && want && !player_.busy() && !stands_.left()) {
                std::string word = "stage";
                if (std::ifstream f(file); f) f >> word;
                arena::Frame frame{body_.feet() + V3{0, 0, 40}, arena::turned(-body_.heading())};
                scene_ = arenaTestScene(word, frame);
                sceneStep_ = 0, sceneRuns_ = false, self_ = 0;
                say("SixM arena: test scene \"%s\" 40 m over the player (sixm-arena-test.flag)", word.c_str());
            }
        }
        if (!scene_) return;
        if (!sceneRuns_ && player_.settled()) sceneRuns_ = true, sceneFrom_ = std::int64_t(localMs());
        const auto ms = clockNow();
        while (scene_ && sceneStep_ < scene_->steps.size() && scene_->steps[sceneStep_].at <= ms) {
            if (scene_->steps[sceneStep_].at > 0 && !sceneRuns_) break;
            const auto step = scene_->steps[sceneStep_++];
            hear(step.say, now);
        }
        // Over the edge: up again, as a server would.
        if (sceneRuns_ && player_.playing() && body_.feet().z < player_.frame().origin.z - 20) {
            arena::wire::Place p;
            p.arena = player_.arena(), p.serial = 100 + std::uint32_t(now / 1000 % 1000);
            hear(p, now);
        }
    }

  public:
    ArenaArmsV1 arms() const { return arms_.record(); }
    void standIn(std::uint32_t hash, std::uint32_t own) { arms_.standIn(hash, own); }
    /// `live`: the session's presentation is there. leaving: leave_host.inl is putting the player back into the story.
    template <class Remotes> bool frame(const CharacterCapture &capture, const Remotes &remotes, OwnedVehicles &vehicles, bool live, bool leaving, bool keysBlocked, bool dark) {
        const auto now = GetTickCount64();
        if (off_) return false;
        const bool idle = !player_.arena() && !player_.busy() && !stands_.left() && !world_.busy() && !scene_ && !hidden_.any() && !camera_.held();
        if (idle && now < quietSince_) return false;
        quietSince_ = now + 100;  // looked for ten times a second while there is no arena
        if (idle && ownFlag(L"sixm-arena.off")) return off_ = true, logLine("SixM arena: off (sixm-arena.off)"), false;

        body_.ped = PLAYER::PLAYER_PED_ID();
        body_.here = returned() && body_.ped.valid() && capture.available && body_.ped == capture.last;

        // The server's word.
        const auto pid = GetCurrentProcessId();
        std::vector<std::string> frames;
        if (inbox_.read(pid, *in_)) frames = link_.take(in_.get(), now);
        else if (!inbox_.available(pid)) frames = link_.take(nullptr, now);
        if (link_.restarted() && player_.arena() && !scene_) lost("another connection", true, now);
        if (link_.live()) {
            self_ = in_->self;
            clock_.told(in_->clockKnown != 0, in_->clock);
            if (scene_ && !frames.empty()) lost("a real arena begins", true, now);
        } else if (!scene_ && (player_.arena() || arms_.on())) lost("the connection is gone", !leaving, now);
        if (leaving && (player_.arena() || arms_.on() || (!leaving_ && player_.busy()))) lost("back to the story", false, now);  // that routine puts the player somewhere
        if (leaving) arms_.forget();  // the next body is the story's
        leaving_ = leaving;
        if (!link_.live() && !scene_) clock_.reset();
        clock_.frame(localMs());
        for (const auto &f : frames)
            if (const auto list = arena::wire::decode(f))
                for (const auto &m : *list) hear(m, now);
        if (!live && !scene_ && player_.arena()) dark = true;
        test(now);

        // The stage.
        const auto ms = clockNow();
        tendCar(vehicles, now);
        const double local = localMs();
        const float dt = lastMs_ > 0 ? std::clamp(float(local - lastMs_) / 1000.f, 0.f, .1f) : 0.f;
        lastMs_ = local;
        world_.frame(now);
        perf::Budget time(shade_ > .9f ? 4.0 : 1.5);
        {
            Costs::Take take(costs_.stands);
            stands_.frame(model_, player_.frame(), ms, world_, shade_ > .9f ? 16 : 6, [&] { return time.spent(); });
        }
        // Their places every frame, whatever the PC has left: a plate seen standing where the real one has fallen misleads.
        if (Costs::Take take(costs_.skins); !skinsOff_ && stands_.standing()) {
            // Our own look is for the whole stage or not at all: half of it in concrete is worse than all of it.
            if (stands_.build() != skinsFor_) skinsFor_ = stands_.build(), skinsFit_ = script_room::left(World::game()) + skins_.total() > model_.pieces().size() + 30;
            if (skinsFit_) skins_.frame(stands_, model_, world_, time.spent() ? 4 : 24, [](arena::Kind k, arena::Colour c) { return arenaOwnModel(k, c); });
        }
        if (const char *why = stands_.failed(); why && why != failSaid_) {
            failSaid_ = why;
            say("SixM arena: the stage cannot be built here: %s", why);
        }
        if (const auto build = stands_.cannot()) {
            auto a = question(arena::wire::Ask::What::cannot);
            a.serial = build;
            ask(a);
        }
        if (stands_.standing() && stands_.build() != readyFor_) {
            readyFor_ = stands_.build();
            auto a = question(arena::wire::Ask::What::ready);
            a.serial = readyFor_;
            ask(a);
            say("SixM arena: build %u stands (%d objects)", readyFor_, stands_.objects());
        }

        // The player.
        going_.see(player_.busy() && body_.there() ? coords(drives_ ? Entity(carObj_) : Entity(body_.ped)) : std::nullopt, local);
        if (body_.there()) carry(ms, dt, now);
        player_.step(now, clockKnown(), ms, stands_.standing(), body_, [&](std::uint32_t serial) {
            auto a = question(arena::wire::Ask::What::at);
            a.serial = serial;
            ask(a);
        });
        if (body_.there()) throwing(now), pace();
        if (body_.there() && now - armsAt_ > 150) {
            armsAt_ = now;
            if (now - armsSince_ > 5000 && arms_.makeDo(hands())) say("SixM arena: no answer from the SixM Menu: the player's own weapon stands in");
            if (arms_.step(hands())) softUntil_ = now + 300;  // no shot from a weapon that does not belong here
            if (const auto m = arms_.missing(); m && now - armsSince_ > 8000 && m != armsLate_) {
                armsLate_ = m;
                say("SixM arena: weapon %08X did not come (is the SixM Menu loaded?)", m);
            }
        }
        if (now < softUntil_) noFiring();
        if (body_.there() && !drives_) noParachute();
        if (player_.inside()) {
            keys(remotes, !keysBlocked && !dark, now);
            crashes(remotes, vehicles, now);
        }
        watchOthers(remotes, now);
        hideWatchers(remotes, now);

        // What the others have to know.
        if (player_.busy() && !rules_.fallDamage && going_.speed.z < -6) fallUntil_ = now + 500;  // only the landing: longer would be a shield in the games with weapons
        arenaGate.inside = player_.busy();
        arenaGate.harmless = player_.busy() && (rules_.damage == arena::wire::Damage::none || !player_.playing() || player_.held() || now < fallUntil_);
        arenaGate.hud = match_.any();
        if (player_.busy()) arenaGate.movedUntil = std::max(arenaGate.movedUntil, now + 3000);
        if (link_.live()) (void)outbox_.write(pid, link_.record());

        const bool drew = picture(remotes, vehicles, dark, ms, now);
        if (++costs_.frames; now - costs_.at >= 10000) {
            const auto &c = costs_;
            if (const double n = c.frames; c.at && stands_.left())
                say("SixM arena cost: %u frames, ms a frame: stands %.2f skins %.2f draw %.2f hud %.2f; %u asked for (the longest took %.0f ms), %u placed in %.1f ms, %u shown, %u solid, %u erased; %d objects, %zu skins (%u lost), room for %u",
                    c.frames, c.stands / n, c.skins / n, c.draw / n, c.hud / n, c.spawned, c.spawnMost, c.placed, c.place, c.shown, c.solid, c.erased, stands_.objects(), skins_.count(), skins_.lost(), script_room::left(World::game()));
            if (const auto o = c.at && stands_.standing() ? skins_.one() : std::nullopt) {  // what the game made of ours
                const BOOL visible = ENTITY::IS_ENTITY_VISIBLE(*o);
                const int alpha = ENTITY::GET_ENTITY_ALPHA(*o);
                const auto at = coords(*o);
                const V3 w = at.value_or(V3{});
                say("SixM arena: one of our models: there %d visible %d alpha %d at %.1f, %.1f, %.1f", int(exists(*o)), int(yes(visible)), alpha, w.x, w.y, w.z);
            }
            costs_ = {}, costs_.at = now;
        }
        return drew || player_.arena() || player_.busy() || stands_.left() || camera_.held() || hidden_.any();
    }

  private:
    std::uint64_t fallUntil_{};
};
static ArenaHost *arenaHost = nullptr;
