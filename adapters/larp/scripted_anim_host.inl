// The game's side of scripted_anim.hpp, included in vicehook_callback.cpp: the natives, and a test that plays clips on the
// player's own character.
//
// Test builds only (CMake option SIXM_ANIM_TEST, off by default; without it none of the test is compiled in):
// Larp\mods\sixm-anim-test.txt (beside this module), looked for once a second and run once each time it is saved. On foot and alive only; nobody else sees it. Every step is a "SixM anim:" line in ViceHook.log.
//   (empty)                                    the clip that was seen playing on this build, once
//   play <dict> <clip> [loop=1] [for=<ms>] [hold=1] [upper=1] [move=1] [rate= phase= in= out= ms= clear=0 flags= flags2= ik=]
//   stop | wait <ms> | exists <dict> | ragdoll <kind> <min ms> <max ms>
//   fly [rot=<pitch, degrees>] [roll=] [up=<m>] [for=<ms>] [mps=<m/s, one circle>] [sky=1] [gravity=1] [deg=1]
//       up, turned, down on the same spot. A "play ... for=" line right before it goes on meanwhile: pose and pitch together.
// A name may be its hash (0x........).
struct ScriptedAnimNatives {
    using Ped = ::Ped;
    static constexpr uint64_t kPlay = 0xB818030E885E113Aull;         // PLAY_ENTITY_SCRIPTED_ANIM(E, params*)
    static constexpr uint64_t kExists = 0xF280EAF2AC80BB34ull;       // DOES_ANIM_DICT_EXIST(joaat)
    static constexpr uint64_t kRequest = 0xCDE06B4B579D5D52ull;      // REQUEST_ANIM_DICT(joaat)
    static constexpr uint64_t kLoaded = 0xFF64BF35D8009017ull;       // HAS_ANIM_DICT_LOADED(joaat)
    static constexpr uint64_t kRemove = 0xAC5CC2B9B89CEBAFull;       // REMOVE_ANIM_DICT(joaat)
    static constexpr uint64_t kPlaying = 0x593B6EB7211B62A3ull;      // IS_ENTITY_PLAYING_ANIM(E, dict, clip, flags: bit 0 set)
    static constexpr uint64_t kTime = 0x61D7758C9D8ADFC7ull;         // GET_ENTITY_ANIM_CURRENT_TIME(E, dict, clip)
    static constexpr uint64_t kStop = 0x2BF15FF56800C95Eull;         // STOP_ANIM_TASK(E, dict, clip, blend out)
    static constexpr uint64_t kClear = 0xE9500D321E10C3EDull;        // CLEAR_PED_TASKS(E, BOOL, BOOL)
    static constexpr uint64_t kEntityExists = 0xD1F0E9882BD42914ull; // DOES_ENTITY_EXIST
    static constexpr uint64_t kRagdoll = 0x54B629567F80CD9Aull;      // _REQUEST_RAGDOLL_FOR_PED(E, params*) -> BOOL

    /// Shared by every user in this module: a native that did not return is not called again this session, said once; a
    /// dictionary is let go when its last user is done.
    static std::set<uint64_t> &off() { static std::set<uint64_t> s; return s; }
    static std::map<uint32_t, unsigned> &users() { static std::map<uint32_t, unsigned> m; return m; }
    static bool worked(uint64_t hash, const char *name) {
        if (returned()) return true;
        if (off().insert(hash).second) {
            char line[160];
            std::snprintf(line, sizeof line, "SixM anim: %s did not return; not used again this session", name);
            logLine(line);
        }
        return false;
    }
    static bool usable(uint64_t hash) { return !off().contains(hash); }
    static bool yes(BOOL v) { return (uint32_t(v) & 0xFF) != 0; }
    template <class... A> static anim::Reply ask(uint64_t hash, const char *name, A... a) {
        if (!usable(hash)) return anim::Reply::failed;
        const BOOL v = vh::invoke<BOOL>(hash, a...);
        return !worked(hash, name) ? anim::Reply::failed : yes(v) ? anim::Reply::yes : anim::Reply::no;
    }
    template <class... A> static bool act(uint64_t hash, const char *name, A... a) {
        if (!usable(hash)) return false;
        vh::invoke<void>(hash, a...);
        return worked(hash, name);
    }

    anim::Reply exists(uint32_t dict) { return usable(kPlay) ? ask(kExists, "DOES_ANIM_DICT_EXIST", dict) : anim::Reply::failed; }
    anim::Reply loaded(uint32_t dict) { return ask(kLoaded, "HAS_ANIM_DICT_LOADED", dict); }
    anim::Reply playing(const Ped &p, uint32_t dict, uint32_t clip) { return ask(kPlaying, "IS_ENTITY_PLAYING_ANIM", p, dict, clip, 3); }
    bool alive(const Ped &p) { return p.valid() && ask(kEntityExists, "DOES_ENTITY_EXIST", p) == anim::Reply::yes; }
    bool request(uint32_t dict) {
        if (!act(kRequest, "REQUEST_ANIM_DICT", dict)) return false;
        ++users()[dict];
        return true;
    }
    void release(uint32_t dict) {
        const auto it = users().find(dict);
        if (it == users().end() || --it->second) return;
        users().erase(it);
        (void)act(kRemove, "REMOVE_ANIM_DICT", dict);
    }
    bool clear(const Ped &p) { return act(kClear, "CLEAR_PED_TASKS", p, TRUE, FALSE); }
    bool play(const Ped &p, anim::ScriptedAnimParams &params) { return act(kPlay, "PLAY_ENTITY_SCRIPTED_ANIM", p, reinterpret_cast<Any>(&params)); }
    void stop(const Ped &p, uint32_t dict, uint32_t clip, float blendOutS) { (void)act(kStop, "STOP_ANIM_TASK", p, dict, clip, blendOutS); }
    /// How far into the clip, 0..1; below 0: not known.
    static float time(const Ped &p, uint32_t dict, uint32_t clip) {
        if (!usable(kTime)) return -1.f;
        const float t = vh::invoke<float>(kTime, p, dict, clip);
        return worked(kTime, "GET_ENTITY_ANIM_CURRENT_TIME") && std::isfinite(t) ? t : -1.f;
    }
    /// The ped falls over for minMs..maxMs. The answer is the native's own.
    static anim::Reply ragdoll(const Ped &p, anim::RagdollParams &params) { return ask(kRagdoll, "_REQUEST_RAGDOLL_FOR_PED", p, reinterpret_cast<Any>(&params)); }
};

#ifdef SIXM_ANIM_TEST
struct AnimTestHost {
    ScriptedAnimNatives natives;
    anim::ClipPlayer<ScriptedAnimNatives> player;
    std::vector<anim::TestCommand> commands;
    std::size_t at{};
    FILETIME seen{};
    bool hadFile{};
    ULONGLONG nextLook{}, waitUntil{}, playedAt{}, nextTime{}, ragdollAt{};
    // "fly": where and when it began (0: not flying)
    anim::FlyTest fly;
    ULONGLONG flyAt{}, flySaid{};
    Vector3 flyFrom{};
    float flyHeading{};
    Ped flyer{};

    static void say(const std::string &s) { logLine(("SixM anim: " + s).c_str()); }

    /// `ok`: the player is somebody on foot and alive, asked only when a test wants to run.
    template <class Ok> void tick(ULONGLONG now, Ok ok) {
        if (now >= nextLook) {
            nextLook = now + 1000;
            look();
        }
        if (at >= commands.size() && !player.busy() && !ragdollAt && !flyAt) return;
        const Ped me = PLAYER::PLAYER_PED_ID();
        if (returned() && me.valid() && ragdollAt) {  // before "on foot": somebody lying down may not count as that
            const bool down = ScriptedAnimNatives::yes(PED::IS_PED_RAGDOLL(me)) && returned();
            if (!down && now - ragdollAt < 1500) return;
            say(down ? "ragdoll: the character is down after " + std::to_string(now - ragdollAt) + " ms" : "ragdoll: the character stayed up");
            ragdollAt = 0;
            return;
        }
        // In the air "on foot" may say no: there, only a death or another body ends it.
        const bool here = returned() && me.valid();
        if (!here || !(flyAt ? me == flyer && !ScriptedAnimNatives::yes(ENTITY::IS_ENTITY_DEAD(me)) && returned() : ok(me))) {
            say("test ended: only on foot and alive");
            if (flyAt) endFly(here && me == flyer);
            player.stop(natives, me);
            commands.clear();
            at = 0, ragdollAt = 0;
            return;
        }
        if (flyAt) stepFly(me, now);
        if (player.busy()) {
            const auto step = player.step(natives, me, now);
            if (step == anim::Step::started) {
                say("started " + std::to_string(now - playedAt) + " ms after the request");
                playedAt = now;
                nextTime = now;
            } else if (step != anim::Step::none) {
                say(std::string(anim::nameOf(step)) + " (" + std::to_string(now - playedAt) + " ms)");
            }
            if (player.playing() && now >= nextTime) {
                nextTime = now + 500;
                char line[96];
                std::snprintf(line, sizeof line, "playing, %.3f of the clip", ScriptedAnimNatives::time(me, player.clip().dict, player.clip().clip));
                say(line);
            }
            if (player.playing() && now - playedAt >= stopAfter) {
                player.stop(natives, me);
                say("stopped by the test after " + std::to_string(stopAfter) + " ms");
            }
            // The next line waits for the clip, unless it is there to stop it or to wait beside it.
            if (player.busy() && (at >= commands.size() || (commands[at].kind != anim::TestCommand::Kind::stop &&
                                                            commands[at].kind != anim::TestCommand::Kind::wait &&
                                                            commands[at].kind != anim::TestCommand::Kind::fly))) return;
        }
        if (flyAt || now < waitUntil || at >= commands.size()) return;
        run(commands[at++], me, now);
    }

  private:
    ULONGLONG stopAfter{};

    void beginFly(const anim::FlyTest &f, const Ped &me, ULONGLONG now) {
        flyFrom = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        const bool placed = returned() && std::isfinite(flyFrom.x) && std::isfinite(flyFrom.y) && std::isfinite(flyFrom.z);
        flyHeading = ENTITY::GET_ENTITY_HEADING(me);
        if (!placed || !returned() || !std::isfinite(flyHeading)) { say("fly: no position"); return; }
        fly = f, flyAt = now, flySaid = now, flyer = me;
        if (!fly.gravity) {
            ENTITY::SET_ENTITY_HAS_GRAVITY(me, FALSE);
            if (!returned()) say("fly: SET_ENTITY_HAS_GRAVITY did not return");
        }
        if (fly.sky) {
            vh::invoke<void>(0x1AC94F5F9FE8C930ull, me, TRUE);
            say(returned() ? "fly: TASK_SKY_DIVE returned" : "fly: TASK_SKY_DIVE did not return");
        }
    }
    void turn(const Ped &me, float pitch, float roll, float heading) {
        constexpr float radians = std::numbers::pi_v<float> / 180.f;
        const float unit = fly.degrees ? 1.f / radians : 1.f;  // the headings are radians on this build
        ENTITY::SET_ENTITY_ROTATION(me, Vector3{pitch * radians * unit, roll * radians * unit, heading * unit}, 2, TRUE);
    }
    void stepFly(const Ped &me, ULONGLONG now) {
        const auto t = std::uint32_t(std::min<ULONGLONG>(now - flyAt, fly.total()));
        const auto a = fly.at(t, flyHeading);
        const Vector3 to{flyFrom.x + a.x, flyFrom.y + a.y, flyFrom.z + a.z};
        vh::invoke<void>(0x53E25C7ADC65CCAEull, me, to, FALSE, FALSE, FALSE, -1.f);  // SET_ENTITY_COORDS_NO_OFFSET
        if (!returned()) { say("fly: SET_ENTITY_COORDS_NO_OFFSET did not return"); endFly(true); return; }
        vh::invoke<void>(0x91692E90E3664484ull, me, Vector3{});  // SET_ENTITY_VELOCITY
        const float heading = flyHeading + a.turn;
        turn(me, fly.pitch * a.share, fly.roll * a.share, heading);
        const bool turned = returned();
        if (now >= flySaid) {
            flySaid = now + 500;
            const Vector3 r = ENTITY::GET_ENTITY_ROTATION(me, 2), p = ENTITY::GET_ENTITY_COORDS(me, FALSE);
            char line[224];
            std::snprintf(line, sizeof line, "fly %u ms: asked pitch %.0f roll %.0f, the game reads %.3f %.3f %.3f (heading %.3f), %.2f m up, %.2f m off its place%s", t,
                          fly.pitch * a.share, fly.roll * a.share, r.x, r.y, r.z, heading, p.z - flyFrom.z, std::hypot(p.x - to.x, p.y - to.y, p.z - to.z),
                          turned ? "" : ", SET_ENTITY_ROTATION did not return");
            say(line);
        }
        if (t >= fly.total()) { endFly(true); say("fly: down again"); }
    }
    void endFly(bool there) {
        if (there) {
            if (fly.sky) vh::invoke<void>(0x834CDF67555CB075ull, flyer, FALSE, FALSE);  // CLEAR_PED_TASKS_IMMEDIATELY
            if (!fly.gravity) ENTITY::SET_ENTITY_HAS_GRAVITY(flyer, TRUE);
            turn(flyer, 0, 0, flyHeading);
        }
        flyAt = 0;
        flyer = {};
    }

    void look() {
        const std::wstring path = ownFile(L"sixm-anim-test.txt");
        WIN32_FILE_ATTRIBUTE_DATA fa{};
        if (path.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) {
            hadFile = false;
            return;
        }
        if (hadFile && CompareFileTime(&fa.ftLastWriteTime, &seen) == 0) return;
        std::ifstream in(std::filesystem::path(path), std::ios::binary);
        if (!in) return;  // still being written: next second
        hadFile = true;
        seen = fa.ftLastWriteTime;
        std::string text(8192, '\0');
        in.read(text.data(), std::streamsize(text.size()));
        text.resize(std::size_t(in.gcount()));
        std::string error;
        commands = anim::parseTest(text, error);
        at = 0, waitUntil = 0;
        say(error.empty() ? "test: " + std::to_string(commands.size()) + " line(s)" : "test file " + error);
    }
    void run(anim::TestCommand &c, const Ped &me, ULONGLONG now) {
        using Kind = anim::TestCommand::Kind;
        char hashes[48];
        std::snprintf(hashes, sizeof hashes, " (%08X %08X)", c.clip.dict, c.clip.clip);
        switch (c.kind) {
        case Kind::wait: waitUntil = now + c.ms; break;
        case Kind::stop:
            player.stop(natives, me);
            say("stop");
            break;
        case Kind::exists: {
            const auto r = natives.exists(c.clip.dict);
            say(c.text + hashes + (r == anim::Reply::yes ? ": yes" : r == anim::Reply::no ? ": no" : ": the native did not return"));
            break;
        }
        case Kind::play: {
            say(c.text + hashes);
            const auto step = player.begin(natives, me, c.clip, now);
            playedAt = now;
            stopAfter = c.ms;
            if (step != anim::Step::none) say(anim::nameOf(step));
            break;
        }
        case Kind::fly:
            say(c.text);
            beginFly(c.fly, me, now);
            break;
        case Kind::ragdoll: {
            const auto r = ScriptedAnimNatives::ragdoll(me, c.ragdoll);
            say(c.text + (r == anim::Reply::yes ? ": accepted" : r == anim::Reply::no ? ": refused by the game" : ": the native did not return"));
            if (r != anim::Reply::failed) ragdollAt = now;
            break;
        }
        }
    }
};
#endif
