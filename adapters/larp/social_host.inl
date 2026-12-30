// SixM Online emotes and name tag settings, the game side. Included by vicehook_callback.cpp on the ViceHook script fiber,
// after RemoteReservations, NativePresenter and CreatorHost (social_records.hpp has the design).
//
// GTA VI 1.0.2.1 has no single-clip animation native for scripts (TASK_PLAY_ANIM is not in the build; Kerosene's
// research), so an emote is one of the game's own scenarios, played in place with TASK_START_SCENARIO_IN_PLACE_HASH the
// way Kerosene's Animations menu does it (checked in game: IS_PED_USING_ANY_SCENARIO turns on). A scenario brings its
// clips and, for smoking and drinking, its own prop. The server's config.toml picks the scenario hashes (Kerosene's
// catalogue of the game's scenario infos, src/animations_data.inc), so a hash that turns out wrong is fixed there.
//
//   * the local player (self): played on PLAYER_PED_ID once the server echoes the request; on foot and alive only.
//     Moving (W A S D, Space, or the left stick of pad 1) ends it here at once. Whenever this module ends or refuses the
//     player's own play by itself (a key press, a vehicle, death, the game did not play it), SocialStatus says so
//     (cancelled or refused, with the serial) and the network client tells the server, which stops it for everyone
//     (audit 0.2.40 S10, S12).
//   * a nearby player: played on their replica. The replica is a ViceHook-owned ped with no handle export, so it is found
//     by the shared lookup (replica_peds.inl: network entity -> lease -> ticket -> ViceHook's ped for it, or on an older
//     ViceHook the one ViceHook-owned ped of the replica's model on its pose), on foot (never in a vehicle seat, S10). Its movement driver waits while the emote plays (socialGate.holds), so
//     no walk or stand task ends the scenario; the hold ends with the emote (the server's stop), when the server's target
//     for that player moves 0.75 m away, or when the server's own maximum has passed (socialHoldExpired, S11).
//   * smoking: a short looped particle effect at the head every few seconds (asset, effect and scale from the server).
//   * drinking: the player who drinks gets drunk for a while: _SET_PED_DRUNKNESS, an optional camera shake and a slow
//     warm haze drawn over the game.
//   * an optional prop (model key, bone, offset) is attached only when the server's config asks for one.
// Every native is checked; one that fails is logged and that effect is not used again this session.
class SocialHost {
    static constexpr uint64_t kClearPedTasks = 0xE9500D321E10C3EDull;          // CLEAR_PED_TASKS(Ped, BOOL, BOOL)
    static constexpr uint64_t kStartScenarioInPlace = 0xEDD6EAB0ADB4ABC9ull;   // TASK_START_SCENARIO_IN_PLACE_HASH
    static constexpr uint64_t kUsingAnyScenario = 0x7F07AEBCA854B5CFull;       // IS_PED_USING_ANY_SCENARIO(Ped, BOOL)
    static constexpr uint64_t kEntityCoords = 0x6C660BB25792A0F9ull;           // GET_ENTITY_COORDS(Entity, BOOL)
    static constexpr uint64_t kEntityExists = 0xD1F0E9882BD42914ull;           // DOES_ENTITY_EXIST
    static constexpr uint64_t kOnFoot = 0x4C80A64DFE011982ull;                 // IS_PED_ON_FOOT
    static constexpr uint64_t kDeadOrDying = 0x7736AFC7CCE82124ull;            // IS_PED_DEAD_OR_DYING(Ped, BOOL)
    static constexpr uint64_t kRequestPtfx = 0x43F2B1700D4DCAC4ull;            // REQUEST_NAMED_PTFX_ASSET(Hash)
    static constexpr uint64_t kPtfxLoaded = 0x6EC70A299A448D0Dull;             // HAS_NAMED_PTFX_ASSET_LOADED(Hash)
    static constexpr uint64_t kUsePtfxAsset = 0x3DCB22ED5EF24F80ull;           // USE_PARTICLE_FX_ASSET(Hash)
    static constexpr uint64_t kStartFxOnEntity = 0x5841BD5608DDAE5Full;        // START_PARTICLE_FX_LOOPED_ON_ENTITY (research)
    static constexpr uint64_t kStopFxLooped = 0xF774ECC4DD68F0C5ull;           // STOP_PARTICLE_FX_LOOPED(int, BOOL)
    static constexpr uint64_t kShakeGameplayCam = 0xAFADFAD6264CE4B9ull;       // SHAKE_GAMEPLAY_CAM(Hash, float)
    static constexpr uint64_t kStopCamShaking = 0x6F049A061F21BC2Dull;         // STOP_GAMEPLAY_CAM_SHAKING(BOOL)
    static constexpr uint64_t kSetDrunkness = 0xA4FB052CBF9330AAull;           // _SET_PED_DRUNKNESS(Ped, BOOL, float) (guide)
    static constexpr uint64_t kIsDrunk = 0x10E774DDAF0EDB19ull;                // _IS_PED_EFFECTIVELY_DRUNK(Ped)
    static constexpr uint64_t kHowDrunk = 0xB965429790489BBDull;               // _HOW_DRUNK_IS_PED(Ped) -> float
    static constexpr uint64_t kResetDrunkness = 0x11F9F41C1A1C8E20ull;         // _RESET_PED_DRUNKNESS(Ped), as the game's bar scripts end it
    static constexpr uint64_t kAttach = 0x54F86920946442C7ull;                 // ATTACH_ENTITY_TO_ENTITY
    static constexpr uint64_t kBoneIndex = 0x41A551CEC0BD72F7ull;              // GET_PED_BONE_INDEX(Ped, int)
    static constexpr uint64_t kMissionEntity = 0xF7D1A79123E63D77ull;          // SET_ENTITY_AS_MISSION_ENTITY
    static constexpr uint64_t kDeleteObject = 0x78DD3D9C6CE6EBD9ull;           // DELETE_OBJECT(Object*)
    static constexpr ULONGLONG kCheckAfterMs = 1500, kGiveUpMs = 10000;

    RecordChannel<SocialPrefs> prefsChannel;
    RecordChannel<SocialStatus> statusChannel;
    bool channelsTried{}, prefsOpen{}, statusOpen{};
    SocialStatus status{};
    ULONGLONG nextStatus{};

    struct Play {
        SocialEmote e{};
        Ped ped{};
        bool started{}, done{}, checked{}, anchored{}, lookupSaid{};
        int attempts{};
        ULONGLONG since{}, startedAt{}, nextTry{}, nextPuff{}, puffStop{}, offFootSince{};
        int fx{};
        Object prop{};
        float anchorX{}, anchorY{};
    };
    std::array<Play, SocialRecord::maxEmotes> plays{};
    unsigned playCount{};

    // Drunk (the local player only).
    ULONGLONG drunkUntil{}, drunkStart{}, nextShake{};
    uint64_t drunkSerial{};  ///< the play that made the player drunk (the same play starting again does not restart it)
    bool drunkApplied{};
    float drunkLevel{}, shakeAmplitude{};
    uint32_t shake{};
    Ped drunkPed{};
    // Natives that failed once: not used again this session.
    bool puffFailed{}, drunkFailed{}, shakeFailed{}, propFailed{};
    using PadState = DWORD(WINAPI *)(DWORD, void *);
    PadState padState{};
    bool padTried{};

    static bool exists(const Entity &e) {
        if (!e.valid()) return false;
        const BOOL ok = vh::invoke<BOOL>(kEntityExists, e);
        return returned() && ok;
    }
    static Ped me() {
        const auto p = PLAYER::PLAYER_PED_ID();
        return returned() ? p : Ped{};
    }
    static bool coords(const Entity &e, Vector3 &out) {
        out = vh::invoke<Vector3>(kEntityCoords, e, FALSE);
        return returned();
    }
    static void say(const char *what, const SocialEmote &e, const char *extra = "") {
        char line[256];
        std::snprintf(line, sizeof(line), "SixM social: %s emote=%s %s%llu serial=%llu scenario=%08X%s", what, e.emote,
                      e.self ? "self entity=" : "entity=", e.entity, e.serial, e.scenario, extra);
        logLine(line);
    }
    void setStatus(uint32_t state, const SocialEmote &e, const char *text) {
        status.state = state;
        status.serial = e.serial;
        std::snprintf(status.emote, sizeof(status.emote), "%s", e.emote);
        std::snprintf(status.text, sizeof(status.text), "%s", text ? text : "");
        nextStatus = 0;
    }

    // The replica of a nearby player: the shared lookup (replica_peds.inl), the same ped body shape writes to.
    static Ped findReplica(const RemoteReservations &remotes, uint64_t entity) { return replicaPeds.resolve(remotes, entity); }

    void stopPuff(Play &p) {
        if (!p.fx) return;
        vh::invoke<void>(kStopFxLooped, p.fx, FALSE);
        p.fx = 0;
    }
    void removeProp(Play &p) {
        if (!exists(p.prop)) { p.prop = {}; return; }
        vh::invoke<void>(kMissionEntity, p.prop, TRUE, TRUE);
        Entity ref = p.prop;
        vh::invoke<void>(kDeleteObject, reinterpret_cast<Any>(&ref));
        p.prop = {};
    }
    // The ped plays a scenario now (true when that can't be read: as before, the scenario is ended).
    static bool usingScenario(const Ped &ped) {
        const BOOL using_ = vh::invoke<BOOL>(kUsingAnyScenario, ped, FALSE);
        return !returned() || using_;
    }
    // On foot (true when that can't be read).
    static bool onFoot(const Ped &ped) {
        const BOOL foot = vh::invoke<BOOL>(kOnFoot, ped);
        return !returned() || foot;
    }
    // The ped has been off foot (in a vehicle) for a second while the emote plays (S10). One odd read is not enough.
    static bool leftFoot(Play &p, ULONGLONG now) {
        if (onFoot(p.ped)) { p.offFootSince = 0; return false; }
        if (!p.offFootSince) p.offFootSince = now;
        return now - p.offFootSince >= 1000;
    }
    // Ends what this module started on the ped (the scenario, its puff and prop). The ped itself is never touched again.
    // Its tasks are cleared only while it still plays a scenario, so a player who already got into a vehicle or aims is
    // not interrupted (audit 0.2.40 M12).
    void finish(Play &p, const char *why) {
        stopPuff(p);
        removeProp(p);
        if (p.started && exists(p.ped) && usingScenario(p.ped)) vh::invoke<void>(kClearPedTasks, p.ped, TRUE, FALSE);
        if (p.started || p.attempts) say(why, p.e);
        if (p.e.self && status.serial == p.e.serial && status.state == SocialStatus::playing)
            setStatus(SocialStatus::idle, p.e, "");
        p.started = false;
        p.done = true;
    }

    bool start(Play &p, ULONGLONG now) {
        ++p.attempts;
        vh::invoke<void>(kClearPedTasks, p.ped, TRUE, FALSE);
        vh::invoke<void>(kStartScenarioInPlace, p.ped, Hash(p.e.scenario), -1, (p.e.effects & socialEnter) ? TRUE : FALSE,
                         Hash(0), -1.0f, FALSE);
        const bool ok = returned();
        say(ok ? "started" : "start refused", p.e, p.attempts > 1 ? " (again)" : "");
        if (!ok) return false;
        if (p.e.self) selfScenarioHint = {p.e.scenario, now, (p.e.effects & socialEnter) != 0};  // 0.2.44: synced as a state too
        p.started = true;
        p.checked = false;
        p.startedAt = now;
        p.nextPuff = now + 2500;
        if (p.e.self && (p.e.effects & socialDrunk) && !drunkFailed && p.e.serial != drunkSerial) {  // M13: once per play
            drunkSerial = p.e.serial;
            drunkStart = now;
            drunkUntil = now + p.e.drunkMs;
            drunkLevel = p.e.drunkLevel;
            shake = p.e.shake;
            shakeAmplitude = p.e.shakeAmplitude;
            nextShake = now + 1500;
            drunkApplied = false;
        }
        return true;
    }

    void puff(Play &p, ULONGLONG now) {
        if (!(p.e.effects & socialPuff) || puffFailed || !p.started) return;
        if (p.fx && now >= p.puffStop) stopPuff(p);
        if (p.fx || now < p.nextPuff) return;
        p.nextPuff = now + p.e.fxEveryMs;
        const BOOL loaded = vh::invoke<BOOL>(kPtfxLoaded, Hash(p.e.fxAsset));
        if (!returned()) { puffFailed = true; logLine("SixM social: particle assets unavailable; no smoke puffs"); return; }
        if (!loaded) { vh::invoke<void>(kRequestPtfx, Hash(p.e.fxAsset)); return; }
        vh::invoke<void>(kUsePtfxAsset, Hash(p.e.fxAsset));
        const Vector3 offset{p.e.fxOffset[0], p.e.fxOffset[1], p.e.fxOffset[2]}, rotation{};
        const int fx = vh::invoke<int>(kStartFxOnEntity, Hash(p.e.fxName), p.ped, offset, rotation, p.e.fxScale, FALSE, FALSE,
                                       FALSE, FALSE, 0);
        if (!returned() || !fx) {
            puffFailed = true;
            char line[160];
            std::snprintf(line, sizeof(line), "SixM social: smoke puff fx=%08X asset=%08X did not start (handle %d); no smoke puffs",
                          p.e.fxName, p.e.fxAsset, fx);
            logLine(line);
            return;
        }
        p.fx = fx;
        p.puffStop = now + p.e.fxLengthMs;
    }

    void attachProp(Play &p) {
        if (!(p.e.effects & socialProp) || propFailed || !p.started || p.prop.valid()) return;
        Vector3 at{};
        if (!coords(p.ped, at)) return;
        Object obj{};
        if (!spawnObject(p.e.propModel, at, &obj) || !exists(obj)) {
            propFailed = true;
            logLine("SixM social: the emote prop was not created; no props");
            return;
        }
        int bone = 0;
        if (p.e.propBone >= 0) {
            bone = vh::invoke<int>(kBoneIndex, p.ped, p.e.propBone);
            if (!returned()) bone = 0;
        }
        const Vector3 offset{p.e.propOffset[0], p.e.propOffset[1], p.e.propOffset[2]};
        const Vector3 rotation{p.e.propRotation[0], p.e.propRotation[1], p.e.propRotation[2]};
        vh::invoke<void>(kAttach, obj, p.ped, bone, offset, rotation, FALSE, FALSE, FALSE, FALSE, 2);
        p.prop = obj;
        char line[160];
        std::snprintf(line, sizeof(line), "SixM social: prop %016llX attached bone=%d returned=%d", p.e.propModel, bone, int(returned()));
        logLine(line);
    }

    // The local player moved (keyboard while the game has focus, or pad 1's left stick).
    bool localMoveInput() {
        DWORD pid{};
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        if (pid != GetCurrentProcessId()) return false;
        static constexpr int kMoveKeys[] = {'W', 'A', 'S', 'D', VK_SPACE};
        for (const int vk : kMoveKeys)
            if (GetAsyncKeyState(vk) & 0x8000) return true;
        if (!padTried) {
            padTried = true;
            if (HMODULE m = LoadLibraryW(L"xinput1_4.dll")) padState = reinterpret_cast<PadState>(GetProcAddress(m, "XInputGetState"));
        }
        if (padState) {
            struct { DWORD packet; WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; } pad{};
            if (padState(0, &pad) == ERROR_SUCCESS && (std::abs(int(pad.lx)) > 14000 || std::abs(int(pad.ly)) > 14000)) return true;
        }
        return false;
    }

    void stepSelf(Play &p, ULONGLONG now) {
        if (!p.ped.valid()) {
            const Ped ped = me();
            if (!exists(ped)) return;
            const BOOL foot = vh::invoke<BOOL>(kOnFoot, ped);
            const bool footOk = returned();
            const BOOL dead = vh::invoke<BOOL>(kDeadOrDying, ped, TRUE);
            if (footOk && !foot) {
                setStatus(SocialStatus::refused, p.e, words::word(words::emoteVehicle));  // the server stops it (S10)
                say("refused (in a vehicle)", p.e);
                p.done = true;
                return;
            }
            if (returned() && dead) { setStatus(SocialStatus::cancelled, p.e, ""); p.done = true; return; }
            p.ped = ped;
        }
        if (!p.started) {
            if (now < p.nextTry) return;
            p.nextTry = now + 1000;
            if (start(p, now)) setStatus(SocialStatus::playing, p.e, "");
            else if (p.attempts >= 2) {
                setStatus(SocialStatus::refused, p.e, words::word(words::emoteFailed));
                p.done = true;
            }
            return;
        }
        if (now - p.startedAt > 800 && localMoveInput()) {
            finish(p, "ended by moving");
            setStatus(SocialStatus::cancelled, p.e, "");  // the server stops it for everyone (S12)
            return;
        }
        if (leftFoot(p, now)) {  // got into a vehicle (one the server may not know): stopped for everyone (S10)
            finish(p, "ended: in a vehicle");
            setStatus(SocialStatus::cancelled, p.e, "");
            return;
        }
    }

    void stepRemote(Play &p, const RemoteReservations &remotes, ULONGLONG now) {
        float tx{}, ty{};
        const bool target = remotes.socialTarget(p.e.entity, tx, ty);
        if (target && !p.anchored) { p.anchorX = tx; p.anchorY = ty; p.anchored = true; }
        if (target && p.anchored && socialMovedAway(p.anchorX, p.anchorY, tx, ty)) { finish(p, "ended: the player walked off"); return; }
        // S11: held as long as the server plays it; this only guards a stop that never came.
        if (p.started && socialHoldExpired(p.e, now)) { finish(p, "released: past the server's maximum"); return; }
        if (!p.started) {
            if (now < p.nextTry) return;
            p.nextTry = now + 500;
            Ped ped = findReplica(remotes, p.e.entity);
            const bool seated = ped.valid() && !onFoot(ped);  // S10: never pulled out of a vehicle seat
            if (seated) ped = {};
            if (!ped.valid()) {
                if (!p.lookupSaid && now - p.since > 3000) {
                    p.lookupSaid = true;
                    say(seated ? "waiting: the player is in a vehicle" : "waiting for the replica", p.e);
                }
                if (now - p.since > kGiveUpMs) { say(seated ? "gave up: the player is in a vehicle" : "gave up: no replica ped found", p.e); p.done = true; }
                return;
            }
            p.ped = ped;
            if (!start(p, now) && p.attempts >= 2) p.done = true;
            return;
        }
        if (!exists(p.ped)) {  // M11: the puff and the prop go with it
            stopPuff(p);
            removeProp(p);
            p.started = false;
            p.ped = {};
            p.done = true;
            say("ended: the replica is gone", p.e);
            return;
        }
        if (leftFoot(p, now)) { finish(p, "ended: the player is in a vehicle"); return; }  // S10
    }

    void check(Play &p, ULONGLONG now) {
        if (!p.started || p.checked || now - p.startedAt < kCheckAfterMs) return;
        p.checked = true;
        const BOOL using_ = vh::invoke<BOOL>(kUsingAnyScenario, p.ped, FALSE);
        const bool ok = returned();
        char extra[64];
        std::snprintf(extra, sizeof(extra), " using_scenario=%d read_ok=%d", int(using_), int(ok));
        say("check", p.e, extra);
        if (ok && !using_ && p.attempts < 2) { p.started = false; p.nextTry = now + 500; }  // assets were streaming: once more
        else if (ok && !using_ && p.e.self) setStatus(SocialStatus::refused, p.e, words::word(words::emoteFailed));
    }

    void drunkStep(ULONGLONG now) {
        if (!drunkUntil) return;
        const Ped ped = me();
        if (now >= drunkUntil || drunkFailed || !exists(ped)) {
            if (drunkApplied && exists(drunkPed)) {
                vh::invoke<void>(kSetDrunkness, drunkPed, FALSE, 0.0f);
                vh::invoke<void>(kResetDrunkness, drunkPed);
            }
            if (shake && !shakeFailed && drunkApplied) vh::invoke<void>(kStopCamShaking, TRUE);
            if (drunkApplied) logLine("SixM social: sober again");
            drunkUntil = 0;
            drunkApplied = false;
            drunkPed = {};
            status.drunk = 0;
            nextStatus = 0;
            return;
        }
        if (!drunkApplied || drunkPed != ped) {
            vh::invoke<void>(kSetDrunkness, ped, TRUE, drunkLevel);
            if (!returned()) { drunkFailed = true; logLine("SixM social: _SET_PED_DRUNKNESS unavailable; haze only"); }
            const BOOL drunk = vh::invoke<BOOL>(kIsDrunk, ped);
            const bool drunkRead = returned();
            const float how = vh::invoke<float>(kHowDrunk, ped);
            char line[160];
            std::snprintf(line, sizeof(line), "SixM social: drunk level=%.2f for %llu ms is_drunk=%d how_drunk=%.2f read_ok=%d,%d",
                          drunkLevel, drunkUntil - now, int(drunk), how, int(drunkRead), int(returned()));
            logLine(line);
            drunkApplied = true;
            drunkPed = ped;
            status.drunk = 1;
            nextStatus = 0;
        }
        if (shake && !shakeFailed && now >= nextShake) {
            nextShake = now + 4000;
            vh::invoke<void>(kShakeGameplayCam, Hash(shake), shakeAmplitude);
            if (!returned()) { shakeFailed = true; logLine("SixM social: SHAKE_GAMEPLAY_CAM unavailable; no camera sway"); }
        }
    }

  public:
    /// Every outer tick (20 Hz or slower), after the remote players' update.
    void update(const CharacterCapture &capture, const RemoteReservations &remotes) {
        const auto pid = GetCurrentProcessId();
        const ULONGLONG now = GetTickCount64();
        if (!channelsTried) {
            channelsTried = true;
            prefsOpen = prefsChannel.open(pid, true);
            statusOpen = statusChannel.open(pid, true);
            if (prefsOpen) { SocialPrefs initial{}; initial.pid = pid; initial.stamp = 0; prefsChannel.transfer(initial, true); }
        }
        // The player's own toggle (the F8 menu writes it; kept while the menu is away).
        if (prefsOpen) {
            SocialPrefs prefs{};
            if (prefsChannel.transfer(prefs, false) && prefs.version == 1 && prefs.pid == pid && prefs.stamp)
                socialGate.userTags = prefs.showTags != 0;
        }
        // The client's record: the server's name tag setting and the emotes to play.
        SocialRecord rec{};
        {
            RecordChannel<SocialRecord> channel;  // the client owns it; opened for this read only
            if (!channel.open(pid, false) || !channel.transfer(rec, false) || rec.version != 1 || rec.pid != pid ||
                !socialFresh(rec.stamp, now))
                rec = SocialRecord{};
        }
        socialGate.serverTags = rec.tagsEnabled != 0;
        socialGate.serverDistance = rec.tagDistance;

        const bool world = capture.available && permittedNow();
        // Plays the record no longer lists (stopped, run out, replaced) end; new ones begin.
        for (unsigned i = 0; i < playCount;) {
            Play &p = plays[i];
            bool wanted = false;
            for (std::uint32_t k = 0; world && k < rec.count && k < rec.emotes.size(); ++k) {
                const auto &e = rec.emotes[k];
                if (e.serial == p.e.serial && e.self == p.e.self && (e.self || e.entity == p.e.entity) && socialPlaying(e, now))
                    wanted = true;
            }
            if (!wanted) {
                if (!p.done) finish(p, "ended");
                plays[i] = plays[--playCount];
                plays[playCount] = Play{};
            } else {
                ++i;
            }
        }
        for (std::uint32_t k = 0; world && k < rec.count && k < rec.emotes.size(); ++k) {
            const auto &e = rec.emotes[k];
            if (!socialPlaying(e, now)) continue;
            bool known = false;
            for (unsigned i = 0; i < playCount; ++i)
                known |= plays[i].e.serial == e.serial && plays[i].e.self == e.self && (e.self || plays[i].e.entity == e.entity);
            if (known || playCount >= plays.size()) continue;
            // A new play on the same player replaces its previous one.
            for (unsigned i = 0; i < playCount; ++i)
                if (!plays[i].done && plays[i].e.self == e.self && (e.self || plays[i].e.entity == e.entity)) finish(plays[i], "replaced");
            Play &p = plays[playCount++];
            p = Play{};
            p.e = e;
            p.since = now;
        }
        socialGate.clearHolds();
        for (unsigned i = 0; i < playCount; ++i) {
            Play &p = plays[i];
            if (p.done) continue;
            if (p.e.self) stepSelf(p, now);
            else stepRemote(p, remotes, now);
            if (p.done) continue;
            if (!p.e.self) socialGate.hold(p.e.entity);
            check(p, now);
            puff(p, now);
            attachProp(p);
        }
        // M13: the drunk effect ends with the world or the server (the client left: its record says not online, or is gone).
        if (drunkUntil && (!world || !rec.online) && now < drunkUntil) drunkUntil = now;
        drunkStep(now);
        if (statusOpen && now >= nextStatus) {
            nextStatus = now + 250;
            status.pid = pid;
            status.stamp = now;
            statusChannel.transfer(status, true);
        }
    }

    /// Every frame: the drunk haze. True while it needs frames.
    bool draw() {
        if (!drunkUntil || !drunkApplied) return false;
        const ULONGLONG now = GetTickCount64();
        if (now >= drunkUntil) return false;
        // Fades in over 4 s and out over the last 6 s; pulses slowly in between.
        const float in = std::min(1.f, float(now - drunkStart) / 4000.f);
        const float out = std::min(1.f, float(drunkUntil - now) / 6000.f);
        const float pulse = 0.55f + 0.45f * std::sin(float(now % 100000) * 0.0021f);
        const float strength = std::clamp(drunkLevel, 0.f, 1.f) * in * out * pulse;
        const auto alpha = unsigned(std::lround(strength * 70.f));
        if (alpha) drawRect(0, 0, 1, 1, 0xC89A5A00u | alpha);
        return true;
    }
};
