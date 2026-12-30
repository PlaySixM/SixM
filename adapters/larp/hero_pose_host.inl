// SixM Heroes, pose engine: who is posed and how much (hero_skeleton.hpp the maths, hero_pose_game.hpp the game's threads).
// Included in vicehook_callback.cpp after powers_host.inl; everything here runs on the ViceHook script fiber.
//
//   show(key, ped, pose)   every frame a body has a pose; key: hero_pose_key::player, or the network entity of a player
//   stand(key, ped, move)  what to call instead when show() says no: a clip of the game's own for the movement (hero_clips.hpp)
//   frame(capture)         once a frame, after the last show(): eases out who was not shown, lets go of who is gone
//
// The pose comes in over 0.18 s and goes over 0.26 s. It is gone AT ONCE when the body dies, falls over (ragdoll), gets into a
// vehicle, a cutscene plays, the screen is dark for a teleport or a death, the character changes, or - for the player's own body -
// first person is on.
class HeroPoseHost {
  public:
    using Pose = sixm::hero::Pose;
    static constexpr uint64_t player = 1;  ///< the key of the player's own body
    /// The key of another player's body; their entity numbers begin at 1 as well.
    static constexpr uint64_t keyOf(uint64_t entity) { return entity ? entity | others : player; }
    /// The share of that body the bones have on the screen now, 0..1: 0 also while the game does not ask for them.
    float taken(uint64_t key) const {
        const auto it = shown_.find(key);
        if (it == shown_.end() || !usable()) return 0;
        const Shown &s = it->second;
        return s.skel && s.count && GetTickCount64() - s.countedAt < silentMs ? s.fade.value() : 0.f;
    }
    /// Bones were posed this session, and nothing is known against this body.
    bool works(uint64_t key) const {
        const auto it = shown_.find(key);
        return usable() && worked_ && !(key == player && firstPerson()) && (it == shown_.end() || !it->second.refused);
    }

    /// Whether bones can be posed at all this session. False: the caller plays the game's own clips (hero_clips).
    bool usable() const { return hp::engine().on >= 0 && !hp::engine().fault.load(); }

    /// The proportions of a posed body, for hero::Animator (the usual man's before it was read).
    const sixm::hero::Body &body(uint64_t key) const {
        static const sixm::hero::Body plain;
        const hp::Body *b = hp::engine().bodies.of(key);
        return b ? b->rig.retarget.body() : plain;
    }
    /// The way without bones: `move` as one of the game's clips, begun when it is another move or another `id` than before;
    /// Move::none ends it. Every frame, like show().
    void stand(uint64_t key, const Ped &ped, sixm::hero::Move move, uint32_t id = 0) {
        const ULONGLONG now = GetTickCount64();
        Stand &s = stands_[key];
        s.asked = true;
        if (s.ped == ped && s.move == move && s.id == id) return;
        if (s.clip.busy()) s.clip.stop(natives_, s.ped);
        s.ped = ped, s.move = move, s.id = id;
        if (s.halted) return;
        const auto clip = hp::standIn(move);
        if (!clip || badClips_.contains(uint64_t(clip->clip.dict) << 32 | clip->clip.clip)) return;
        judge(clip->clip, s.clip.begin(natives_, ped, clip->clip, now));
    }
    /// `velocity`: the body's in the world, m/s. False: this body is not posed; the log has the reason.
    bool show(uint64_t key, const Ped &ped, const Pose &pose, const Vector3 &velocity = {}) {
        if (!usable() || !key || !ped.valid()) return false;
        const ULONGLONG now = GetTickCount64();
        if (!hp::ensure(base(), now, [](const char *l) { logLine(l); })) return false;
        Shown &s = shown_[key];
        s.asked = true;
        s.ped = ped;
        s.pose = pose;
        s.velocity = velocity;
        return !s.refused;
    }
    /// Gone at once.
    void cut(uint64_t key) {
        if (const auto it = shown_.find(key); it != shown_.end()) drop(it->second, key), shown_.erase(it);
    }
    /// True: somebody is posed, so the next frame is needed.
    bool frame(const CharacterCapture &capture) {
        const ULONGLONG now = GetTickCount64();
        const float ms = last_ ? float(now - last_) : 0.f;
        last_ = now;
        if (const int f = hp::engine().fault.load(); f && !faultSaid_) {
            faultSaid_ = true;
            logLine(f == 1 ? "SixM hero: bone poses off: a fault on the skeleton stage" : f == 2 ? "SixM hero: bone poses off: a fault in the motion stage"
                                                                                                    : "SixM hero: bone poses off: a fault in the cloth stage");
            hp::engine().bodies.releaseAll();
            shown_.clear();
        }
        if (shown_.empty() && stands_.empty()) return false;
        const char *all = nullptr;
        if (vh::invoke<BOOL>(0x5729033625EDA6F2ull) && returned()) all = "a cutscene";  // IS_CUTSCENE_PLAYING
        else if (teleportCurtain.held() || deathCurtain.held()) all = "the dark screen";
        else if (!capture.available) all = "no character";
        const bool clips = stepStands(now, all, capture);
        for (auto it = shown_.begin(); it != shown_.end();) {
            Shown &s = it->second;
            const bool asked = std::exchange(s.asked, false);
            const char *stop = all ? all : blocked(it->first, s.ped, capture, true);
            if (stop) {
                if (!s.fade.gone()) say(it->first, "off at once: %s", stop);
                s.fade.cut();
                drop(s, it->first);
            } else {
                if (s.refused && s.trouble.retry(now)) s.refused = false;  // asked again: it may only have been loading
                const bool in = asked && !s.refused;
                if (!in || s.count || s.fade.value() < .05f) s.fade.step(in, ms);  // it grows once the game poses it, not before
                if (!s.fade.gone()) put(it->first, s, now);
            }
            if (!asked && s.fade.gone()) {
                drop(s, it->first);
                it = shown_.erase(it);
            } else {
                ++it;
            }
        }
        report(now);
        return clips || !shown_.empty();
    }

  private:
    struct Shown {
        Ped ped{};
        Pose pose{};
        Vector3 velocity{};
        hp::Fade fade;
        bool asked{}, refused{}, saidFrames{};
        hp::Trouble trouble;
        uintptr_t cped{}, skel{}, readSkel{};  ///< readSkel: the one the log has a line about
        uint32_t readCount{};
        ULONGLONG boundAt{};
        uint32_t count{};        ///< how often the game posed it, and when that last grew
        ULONGLONG countedAt{};
    };
    std::map<uint64_t, Shown> shown_;
    static constexpr uint64_t others = 1ull << 62;
    static constexpr ULONGLONG silentMs = 400;
    bool worked_{};
    struct Stand {
        Ped ped{};
        sixm::hero::Move move{};
        uint32_t id{};
        anim::ClipPlayer<ScriptedAnimNatives> clip;
        bool asked{}, halted{};  ///< halted: the body is dead, down, in a vehicle or not to be seen; nothing plays
    };
    std::map<uint64_t, Stand> stands_;
    std::set<uint64_t> badClips_, saidClips_;  ///< not on this build: not asked for again; named in the log already
    ScriptedAnimNatives natives_;
    void judge(const anim::Clip &c, anim::Step s) {
        if (s != anim::Step::noDictionary && s != anim::Step::loadTimeout && s != anim::Step::neverStarted && s != anim::Step::unavailable) return;
        const uint64_t id = uint64_t(c.dict) << 32 | c.clip;
        const bool never = s == anim::Step::noDictionary || s == anim::Step::unavailable;  // the others can be that body's own reasons
        if (never) badClips_.insert(id);
        if (!saidClips_.insert(id).second) return;
        char line[160];
        std::snprintf(line, sizeof line, "SixM hero: the clip %08X %08X: %s%s", c.dict, c.clip, anim::nameOf(s), never ? "; not used again this session" : "");
        logLine(line);
    }
    bool stepStands(ULONGLONG now, const char *all, const CharacterCapture &capture) {
        for (auto it = stands_.begin(); it != stands_.end();) {
            Stand &s = it->second;
            if (!std::exchange(s.asked, false)) {
                s.clip.stop(natives_, s.ped);
                it = stands_.erase(it);
                continue;
            }
            const bool stop = all || blocked(it->first, s.ped, capture, false);
            if (stop && !s.halted) s.clip.stop(natives_, s.ped);
            if (!stop && s.halted)  // a held clip begins again with the next stand(), a blow that is over does not
                if (const auto c = hp::standIn(s.move); c && c->lasting) s.move = sixm::hero::Move::none;
            s.halted = stop;
            if (s.clip.busy()) {
                const anim::Clip c = s.clip.clip();
                judge(c, s.clip.step(natives_, s.ped, now));
            }
            ++it;
        }
        return !stands_.empty();
    }
    ULONGLONG last_{}, nextReport_{};
    bool faultSaid_{}, fullSaid_{};
    std::unique_ptr<hp::Rig> rig_;      // too large for the fiber's stack
    std::unique_ptr<hp::Frame> frame_;

    static uintptr_t base() { return reinterpret_cast<uintptr_t>(getGameBase()); }  // not the process: a host may map the game elsewhere
    template <class... A> static void say(uint64_t key, const char *format, A... a) {
        char text[300], line[360];
        std::snprintf(text, sizeof text, format, a...);
        if (key == player) std::snprintf(line, sizeof line, "SixM hero: player: %s", text);
        else std::snprintf(line, sizeof line, "SixM hero: body %llu: %s", (unsigned long long)(key & ~others), text);
        logLine(line);
    }
    static bool yes(BOOL v) { return returned() && (uint32_t(v) & 0xFF) != 0; }
    static bool firstPerson() { return yes(vh::invoke<BOOL>(0xE391F2AC5DB3E2CBull, FALSE, FALSE, FALSE)); }
    static const char *blocked(uint64_t key, const Ped &ped, const CharacterCapture &capture, bool bones) {
        if (key == player && !(ped == capture.last)) return "another character";
        if (!yes(ENTITY::DOES_ENTITY_EXIST(ped))) return "the body is gone";
        if (yes(ENTITY::IS_ENTITY_DEAD(ped))) return "dead";
        if (yes(PED::IS_PED_RAGDOLL(ped))) return "fell over";
        if (yes(PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE))) return "in a vehicle";
        if (bones && key == player && firstPerson()) return "first person";
        return nullptr;
    }
    static void drop(Shown &s, uint64_t key) {
        if (s.skel) hp::engine().bodies.release(key);
        s.skel = s.cped = 0, s.count = 0;
    }
    /// The body's skeleton is known and bound; false: not now.
    bool bound(uint64_t key, Shown &s, ULONGLONG now) {
        const uintptr_t cped = hp::resolvePed(base(), s.ped.a, s.ped.b);
        if (!cped) {
            if (const char *no = s.trouble.step(now, false, true, 0, 0)) refuse(key, s, now, no);
            return false;
        }
        // The same ped keeps its object while its body can be made anew (clothes, another model): asked every frame.
        hp::GameSkeleton g;
        if (!g.openFor(base(), cped)) {
            refuse(key, s, now, "its skeleton can't be read");
            return false;
        }
        hp::Body *b = hp::engine().bodies.of(key);
        if (b && s.skel == g.obj && s.cped == cped && b->rig.count == g.count && b->rig.layout == g.layout) return true;
        if (!rig_) rig_ = std::make_unique<hp::Rig>();
        if (const char *no = hp::build(g, *rig_)) {
            refuse(key, s, now, g.fault ? "a game routine failed" : no);
            return false;
        }
        rig_->skel = g.obj, rig_->count = g.count, rig_->layout = g.layout;
        b = hp::engine().bodies.bind(key, *rig_);
        if (!b) {
            if (!std::exchange(fullSaid_, true)) logLine("SixM hero: eight bodies are posed already; more keep the game's own animation");
            s.trouble.refuse("eight are posed already", now), s.refused = true;
            return false;
        }
        s.refused = false, s.cped = cped, s.skel = g.obj, s.boundAt = now, s.saidFrames = false, s.count = 0;
        if (std::exchange(s.readSkel, g.obj) == g.obj && std::exchange(s.readCount, g.count) == g.count) return true;  // tried again: said already
        s.readCount = g.count;
        const auto &size = rig_->retarget.body();
        say(key, "body read: %d bones (%d ours, %d muscle bones), made facing %s, topmost bone %s%s, legs x%.2f, hips %.2f m, %s spine", int(g.count), rig_->nodes,
            rig_->helpers, rig_->backwards ? "backwards" : "ahead", rig_->round.w < .5f ? "turned by the game" : "not turned", rig_->hipsTurned ? ", hips turned instead" : "",
            size.scale, size.at[sixm::hero::at(sixm::hero::Bone::pelvis)].z + size.floor, rig_->shortSpine ? "three-bone" : "four-bone");
        return true;
    }
    void refuse(uint64_t key, Shown &s, ULONGLONG now, const char *why) {
        if (s.trouble.refuse(why, now)) say(key, "not posed: %s; the game's own clips are used for it", why);
        s.refused = true;
        drop(s, key);
    }
    void put(uint64_t key, Shown &s, ULONGLONG now) {
        if (!bound(key, s, now)) return;
        hp::Body *b = hp::engine().bodies.of(key);
        if (!frame_) frame_ = std::make_unique<hp::Frame>();
        if (const uint32_t n = b->posed.load(); n != s.count) s.count = n, s.countedAt = now, worked_ = true;
        const bool numbers = hp::evaluate(b->rig, s.pose, s.fade.value(), *frame_);
        if (const char *no = s.trouble.step(now, true, numbers, s.boundAt, b->posed.load())) return refuse(key, s, now, no);
        if (!numbers) return;  // the last good one goes on for a moment
        hp::Wind wind;
        const float speed = std::hypot(s.velocity.x, s.velocity.y, s.velocity.z);
        if (std::isfinite(speed) && speed > windFrom) {
            wind.on = true;
            wind.v[0] = s.velocity.x * windFrom / speed, wind.v[1] = s.velocity.y * windFrom / speed, wind.v[2] = s.velocity.z * windFrom / speed;
        }
        hp::engine().bodies.publish(*b, *frame_, wind, now);
        if (!s.saidFrames && now - s.boundAt > 1500) {
            s.saidFrames = true;
            counts(key, *b);
        }
    }
    static constexpr float windFrom = 9.f;  ///< m/s: hair and clothes never feel more than this
    static void counts(uint64_t key, const hp::Body &b) {
        say(key, "stages: skeleton %u, motion %u, cloth %u, other maps %u; %d of its bones are in the frame", b.posed.load(), b.built.load(), b.dressed.load(), b.stale.load(),
            std::max(b.motion.found, b.cloth.found));
    }
    void report(ULONGLONG now) {
        if (now < nextReport_) return;
        nextReport_ = now + 10000;
        for (const auto &[key, s] : shown_) if (s.saidFrames) if (const hp::Body *b = hp::engine().bodies.of(key)) counts(key, *b);
    }
};

#ifdef SIXM_ANIM_TEST
// Test builds only: Larp\mods\sixm-hero-test.txt, read each time it is saved. One order a line, all carried out at once:
//   hero pose <name>|off   a still pose: arm, fly, hover, punch, t, crouch, carry
//   hero play <move> [s]   a movement of shared/hero_moves.hpp, from its beginning again every s seconds (3; 0: once)
//   hero demo              the real animator through a flight, blows and a lift, on the spot; the log names each part
//   hero clip <move>       what stands in for that movement when bones can't be posed
//   hero weight <0..1>     how much of the body it takes (1 without this line)
//   hero near <0..7>       the same pose on that many people nearest to the player
//   hero body <0|1>        0: not on the player
struct HeroPoseTest {
    std::string name;
    std::optional<sixm::hero::Move> move, clip;
    float again{3.f};
    std::unique_ptr<hp::Demo> demo;
    ULONGLONG since{}, stepped{};
    const char *part{};
    float weight{1.f};
    int others{};
    bool own{true};
    FILETIME seen{};
    bool hadFile{};
    ULONGLONG nextLook{}, nextNear{};
    std::vector<Ped> crowd;

    static void say(const std::string &s) { logLine(("SixM hero test: " + s).c_str()); }
    void tick(HeroPoseHost &host, const CharacterCapture &capture) {
        const ULONGLONG now = GetTickCount64();
        if (now >= nextLook) nextLook = now + 1000, look();
        if ((name.empty() && !move && !clip && !demo) || !capture.available) return;
        const float t = float(now - since) / 1000.f;
        if (clip) return host.stand(HeroPoseHost::player, capture.last, *clip, uint32_t(t / 3.f));
        sixm::hero::Pose pose;
        if (move) pose = sixm::hero::evaluate(*move, again > 0 ? std::fmod(t, again) : t, {}, host.body(HeroPoseHost::player));
        else if (demo) {
            const float at = std::fmod(t, hp::Demo::length);
            pose = demo->step(at, stepped ? float(now - stepped) / 1000.f : 0.f, host.body(HeroPoseHost::player));
            stepped = now;
            if (const char *p = hp::Demo::partAt(at); p != part) part = p, say(std::string("demo: ") + p);
        } else if (!hp::testPose(name, pose)) return;
        for (float &w : pose.weight) w *= weight;
        pose.rootWeight *= weight;
        if (own) host.show(HeroPoseHost::player, capture.last, pose);
        if (others <= 0) return;
        if (now >= nextNear) {
            nextNear = now + 500;
            std::vector<Ped> all;
            const Vector3 me = ENTITY::GET_ENTITY_COORDS(capture.last, FALSE);
            if (!returned() || !ReplicaPeds::nearbyPeds(capture.last, all)) return;
            std::vector<std::pair<float, Ped>> by;
            for (const Ped &p : all) {
                if (p == capture.last) continue;
                const Vector3 at = ENTITY::GET_ENTITY_COORDS(p, FALSE);
                if (returned()) by.push_back({std::hypot(at.x - me.x, at.y - me.y, at.z - me.z), p});
            }
            std::sort(by.begin(), by.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
            crowd.clear();
            for (std::size_t i = 0; i < by.size() && int(i) < others; ++i) crowd.push_back(by[i].second);
        }
        for (const Ped &p : crowd) host.show((p.a * 31 + p.b) | (1ull << 63), p, pose);
    }

  private:
    void look() {
        const std::wstring path = ownFile(L"sixm-hero-test.txt");
        WIN32_FILE_ATTRIBUTE_DATA fa{};
        if (path.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) {
            if (hadFile) name.clear(), move.reset(), clip.reset(), demo.reset(), say("file gone: off");
            hadFile = false;
            return;
        }
        if (hadFile && CompareFileTime(&fa.ftLastWriteTime, &seen) == 0) return;
        std::ifstream in{std::filesystem::path(path)};
        if (!in) return;
        hadFile = true, seen = fa.ftLastWriteTime;
        name.clear(), move.reset(), clip.reset(), demo.reset(), stepped = 0, part = nullptr, again = 3.f, since = GetTickCount64(), weight = 1.f, others = 0, own = true, crowd.clear(), nextNear = 0;
        for (std::string line; std::getline(in, line);) {
            std::istringstream words(line);
            std::string hero, what, value;
            if (!(words >> hero)) continue;
            words >> what >> value;
            sixm::hero::Pose probe;
            const float number = float(std::atof(value.c_str()));
            if (hero != "hero") say("not an order: " + line);
            else if (what == "pose" && (value == "off" || hp::testPose(value, probe))) name = value == "off" ? "" : value, say("pose " + value);
            else if ((what == "play" || what == "clip") && hp::moveOf(value)) {
                (what == "play" ? move : clip) = hp::moveOf(value);
                if (float s = 0; words >> s) again = std::clamp(s, 0.f, 60.f);
                say(what + " " + value);
            } else if (what == "demo") demo = std::make_unique<hp::Demo>(), say("demo");
            else if (what == "weight") weight = std::clamp(number, 0.f, 1.f), say("weight " + value);
            else if (what == "near") others = std::clamp(int(number), 0, 7), say("near " + value);
            else if (what == "body") own = number != 0, say(own ? "on the player" : "not on the player");
            else say("not an order: " + line);
        }
    }
};
#endif
