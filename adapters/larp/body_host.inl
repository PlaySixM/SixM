// SixM Online body shape, the game side. Included by vicehook_callback.cpp on the ViceHook script fiber, after
// CreatorHost and RemoteReservations. The rules (build gate, store chain, base, keeper) are body_shape.hpp's.
//
// Who gets what (only the server's word, shared/presentation.hpp):
//   * the player: the look's fat and muscle (online.look -> PresentationRecord lookFat / lookMuscle); after a creator
//     Save, the values saved with it until the server's online.look arrives;
//   * the creator's preview person (or the player while the creator shows them as they are): the sliders' values
//     (CreatorControl 2), live;
//   * every other player's replica: online.bodies (PresentationRecord peerBodies), matched by the replica's network
//     entity, as emotes are (a replica's RemoteIdentity carries the viewer's own session: audit 0.2.40 B1). Its ped
//     comes from the lookup emotes use too (replica_peds.inl: ViceHook's own ped for the ticket, or on an older ViceHook
//     the one ViceHook-owned ped of the replica's model on its pose; never the player, never another replica's ped). A
//     ped that stops being the replica's, and a replica that goes, gets its own body back before it is let go.
// Outside a SixM session nothing is written, except what the dev probe asks for.
//
// Why here and not in the F8 menu: this module already owns everything the body has to follow (the server's record,
// the replicas' tickets, the creator's preview person, the moment the player's body changes), as native_cash.hpp
// reads the wallet here. The menu only shows the rows and sends the values with Save; Kerosene's own Body Shape page
// stays off (the server owns the body).
//
// 0.2.40: body types and per-part sliders go through the same keeper (a shape's parts add to Body Fat and Muscle per
// part, body_shape.hpp wanted()); the face shape (face_shape.hpp) moves the head's bones of the same people (player,
// preview person, replicas, probe person) through the pose hook, bound once per skeleton and again when the values or
// the skeleton change. A face that goes back to 0 has the game's own bone values put back, then its skeleton is let go.
//
// Dev probe (story mode or online), for the research probes P1-P7:
// Larp\mods\sixm-body-probe.txt, read every second while it exists; lines "key values", # comments:
//   player <fat> <muscle>   these values on the player, over the server's (-100..100, -40..100)
//   spawn <model key hex>   a probe person of that model 3 m in front of the player, facing them, held still
//   ped <fat> <muscle>      these values on the probe person
//   dump 1                  every body control of the player and the probe person, logged once per file change (P1)
//   watch 1                 the player's 38 fat and muscle inputs logged every second (P4)
//   attr <index> <rank>     SET_ATTRIBUTE_BASE_RANK on both, the ranks logged before and after (P6: 14 weight, 29 muscle)
//   shape <player|ped> <type=..,key=value,..>
//                           a body type, parts and face (shared/body_look.hpp keys) on the player or the probe person, on
//                           top of their fat and muscle (0.2.40 creator: in-game checks of face and body types)
//   hold <0|1|2|3>          the run guard's level on the player, fixed (0 none, 1 chest and belly, 2 and hips and legs,
//                           3 every part at the person's own values); the automatic guard rests while this is set
//                           (0.2.41 fat-run checks: which parts stop the run)
//
// Run guard (0.2.41, body_shape.hpp RunGuard): every pass the player's gait is read (on foot, the move blend ratio they
// ask for, running or sprinting); a shaped player who asks to run and walks for 2 s gets parts of their own ped held at
// the person's own values, one level at a time, until they run. Replicas are never held. Logged as "SixM body: run guard".
// Deleting the file ends the probe: the probe person is deleted and the player gets the server's values (or none).
class BodyHost {
    static constexpr uint64_t kEntityModel = 0x6DEF2C9A2589560Cull;  // GET_ENTITY_MODEL (64-bit key)
    static constexpr uint64_t keyPlayer = 1, keyPreview = 2, keyProbe = 3;
    static constexpr uint64_t keyRemote = 0x8000000000000000ull;     // | network entity

    body_shape::ImageMemory memory{};
    std::unique_ptr<body_shape::Keeper<body_shape::ImageMemory>> keeper;
    int state{};  // 0 unchecked, 1 on, -1 off
    ULONGLONG nextKeep{}, nextProbeRead{}, nextWatch{};
    look::Shape lastPreview{};
    bool lastPreviewing{};
    Ped lastPreviewPed{};

    // The face (face_shape.hpp): what is bound for each subject.
    struct FaceSubject {
        uint64_t ped{};                  ///< the ped object it was bound for
        uintptr_t skel{};                ///< its skeleton then (a new one is bound again)
        int slots{};
        std::int8_t face[look::faceSlots]{};
        bool bound{}, dirty{};
        ULONGLONG nextCheck{}, clearAt{};
    };
    std::map<uint64_t, FaceSubject> faces;
    bool facePending{};  // a bind waits for the table's 100 ms (the next update runs at once)
    bool faceSaidFull{};

    // Replicas: the script handle found for each ticket.
    struct Replica { uint64_t ticket{}; Ped ped{}; };
    std::map<uint64_t, Replica> replicas;  // network entity -> replica

    // The dev probe.
    struct Probe {
        bool on{};
        bool player{}, ped{}, dump{}, watch{};
        int playerFat{}, playerMuscle{}, pedFat{}, pedMuscle{};
        look::ShapeDetail playerDetail{}, pedDetail{};
        uint64_t spawnKey{};
        int attrIndex{-1}, attrRank{};
        int hold{-1};
    } probe;
    FILETIME probeTime{};
    Ped probePed{};
    uint64_t probePedKey{}, probeFailedKey{};
    bool probeDumpDone{}, probeAttrDone{};
    int probeHold{-1};  // "hold N" in the probe file: the run guard's level fixed; -1 the automatic guard

    // The run guard (0.2.41): armed for one ped, model and shape of the player.
    body_shape::RunGuard runGuard;
    uint64_t guardPed{}, guardModel{};
    look::Shape guardShape{};
    // The run assist (0.2.41 hotfix, body_shape.hpp RunAssist): every player in a SixM session, shaped or not.
    body_shape::RunAssist runAssist;
    Ped assistPed{};
    uint64_t assistModel{};
    bool assistAskSaid{};  // "asks to run" seen once for this ped and model (evidence that the gait reads the input)
    // The gait log (0.2.42, body_shape.hpp GaitLog): the first minutes in each body, for the in-game run check.
    body_shape::GaitLog gaitLog;

    static uint64_t modelOf(const Ped &p) {
        if (!p.valid()) return 0;
        const auto key = vh::invoke<uint64_t>(kEntityModel, p);
        return returned() ? key : 0;
    }
    static bool exists(const Ped &p) { return p.valid() && ENTITY::DOES_ENTITY_EXIST(p) && returned(); }
    // The player's gait for the run guard: every native's answer checked, a missing one counts as "no".
    static body_shape::Gait gaitOf(const Ped &p) {
        body_shape::Gait g;
        const bool foot = PED::IS_PED_ON_FOOT(p) && returned();
        const bool air = ENTITY::IS_ENTITY_IN_AIR(p) && returned();
        const bool ragdoll = PED::IS_PED_RAGDOLL(p) && returned();
        const float asked = TASK::GET_PED_DESIRED_MOVE_BLEND_RATIO(p);
        const bool askedOk = returned();
        const bool running = TASK::IS_PED_RUNNING(p) && returned();
        const bool sprinting = TASK::IS_PED_SPRINTING(p) && returned();
        g.onFoot = foot && !air && !ragdoll;
        g.wantsRun = askedOk && std::isfinite(asked) && asked >= body_shape::runIntent;
        g.running = running || sprinting;
        return g;
    }
    // The hold for the player's own ped this pass: the probe's fixed level, or the run guard's (re-armed when the ped,
    // its model or the values change).
    body_shape::Hold playerHold(const Ped &self, const look::Shape &mine, ULONGLONG now) {
        if (probeHold >= 0) return body_shape::Hold(std::min(probeHold, 3));
        uint64_t cped = 0;
        if (!exists(self) || !memory.resolve(self.a, self.b, cped) || !cped) return body_shape::Hold::none;
        const uint64_t model = modelOf(self);
        if (cped != guardPed || model != guardModel || !mine.sameAs(guardShape)) {
            runGuard.reset();
            guardPed = cped, guardModel = model, guardShape = mine;
        }
        if (!mine.bodyAny()) return body_shape::Hold::none;
        runGuard.update(now, true, gaitOf(self), [](const char *line) { logLine(line); });
        return runGuard.hold();
    }
    static Ped me() {
        const auto p = PLAYER::PLAYER_PED_ID();
        return returned() ? p : Ped{};
    }
    void log(const char *line) { logLine(line); }
    // The run assist: natives only (no game memory), so it runs even when the body module is off or has nothing to do.
    void assistRun(ULONGLONG now, const look::Shape &shape) {
        const Ped self = me();
        if (!exists(self)) return;
        const uint64_t model = modelOf(self);
        if (!(self == assistPed) || model != assistModel) {
            runAssist.reset();
            gaitLog.reset();
            assistPed = self, assistModel = model, assistAskSaid = false;
        }
        const auto g = gaitOf(self);
        logGait(now, self, model, g, shape);
        if (g.onFoot && g.wantsRun && !assistAskSaid) {
            assistAskSaid = true;
            char line[160];
            std::snprintf(line, sizeof line, "SixM body: run check: model %016llX asks to run, running %d", (unsigned long long)model,
                          int(g.running));
            logLine(line);
        }
        if (!runAssist.update(now, g, [](const char *line) { logLine(line); })) return;
        // Once per ped and model, before the stamina and blend steps (0.2.41b, research-fog-run.md): clear what the
        // model or a script may have put on the ped's locomotion (a desired motion type, a walk style, a max blend cap).
        if (runAssist.assists() == 1) {
            vh::invoke<void>(0x2705DD77A70824A4ull, self);  // _CLEAR_PED_DESIRED_LOCO_MOTION_TYPE(Ped)
            const bool loco = returned();
            vh::invoke<void>(0xBA5FD42BD0178906ull, self);  // _CLEAR_PED_WALK_STYLE(Ped)
            const bool walk = returned();
            vh::invoke<void>(0x213B0A1D34B279B2ull, self);  // _CLEAR_PED_MAX_MOVE_BLEND_RATIO(Ped)
            const bool cap = returned();
            char cleared[200];
            std::snprintf(cleared, sizeof cleared,
                          "SixM body: run assist: cleared the motion type %d, walk style %d, max move blend %d (model %016llX)",
                          int(loco), int(walk), int(cap), (unsigned long long)model);
            logLine(cleared);
        }
        const float stamina = vh::invoke<float>(0x76C5574A88A5E358ull, self);   // _GET_PED_STAMINA
        const bool staminaOk = returned();
        const float maxStamina = vh::invoke<float>(0x49EC11AA34BD501Dull, self); // _GET_PED_MAX_STAMINA
        const bool maxOk = returned();
        const float asked = TASK::GET_PED_DESIRED_MOVE_BLEND_RATIO(self);
        vh::invoke<void>(0x76405DE098A97F2Full, self, 100.f);  // _RESTORE_PED_STAMINA
        const bool restored = returned();
        PED::SET_PED_MAX_MOVE_BLEND_RATIO(self, 3.f);           // 3 = sprint allowed
        const bool maxBlend = returned();
        PED::SET_PED_MOVE_RATE_OVERRIDE(self, 1.f);             // the game's normal leg speed
        const bool rate = returned();
        if (!runAssist.logThis()) return;
        char line[300];
        std::snprintf(line, sizeof line,
                      "SixM body: run assist #%u: the player asks to run (blend %.2f) but walks (model %016llX, stamina %.1f of %.1f): "
                      "stamina restored %d, max move blend 3 %d, move rate 1 %d",
                      runAssist.assists(), double(asked), (unsigned long long)model, staminaOk ? double(stamina) : -1.0,
                      maxOk ? double(maxStamina) : -1.0, int(restored), int(maxBlend), int(rate));
        logLine(line);
    }

    // The player's body values as the keeper takes them below (a creator Save waiting for the server, else the look).
    static look::Shape creatorOrLook(const CreatorHost &creator, const PresentationRecord *rec) {
        look::Shape s{};
        if (creator.savedBody(s)) return s;
        if (rec && rec->lookRevision) s = lookShapeOf(*rec);
        return s;
    }
    // One gait line (GaitLog): speed, what the game asks of the legs, what they do, the sprint key, the personality and
    // stamina, and the body's shape and run guard level. "asked" below 1.5 with shift held: the game's player control
    // never asks this ped to run (the arcade models' failure); asked 2-3 and running 0: the locomotion refuses it.
    void logGait(ULONGLONG now, const Ped &self, uint64_t model, const body_shape::Gait &g, const look::Shape &shape) {
        const float speed = ENTITY::GET_ENTITY_SPEED(self);
        const bool speedOk = returned() && std::isfinite(speed);
        const bool running = TASK::IS_PED_RUNNING(self) && returned();
        const bool sprinting = TASK::IS_PED_SPRINTING(self) && returned();
        const auto act = gaitLog.update(now, g.onFoot, speedOk ? speed : 0.f, running, sprinting);
        if (act == body_shape::GaitLog::Act::none) return;
        char line[360];
        if (act == body_shape::GaitLog::Act::summary) {
            std::snprintf(line, sizeof line,
                          "SixM body: gait summary: model %016llX in its first %u s: top speed %.1f m/s, %u moving samples, %u running, "
                          "%u sprinting (fat %d, muscle %d, type %s)",
                          (unsigned long long)model, unsigned(body_shape::GaitLog::spanMs / 1000), double(gaitLog.top()), gaitLog.samples(),
                          gaitLog.ran(), gaitLog.sprinted(), shape.fat, shape.muscle, look::typeKey(shape.d.type));
            logLine(line);
            return;
        }
        const float asked = TASK::GET_PED_DESIRED_MOVE_BLEND_RATIO(self);
        const bool askedOk = returned();
        const Hash personality = vh::invoke<Hash>(0xD7A983AE08CAD2D6ull, self);  // _GET_PED_PERSONALITY
        const bool personalityOk = returned();
        const float stamina = vh::invoke<float>(0x76C5574A88A5E358ull, self);     // _GET_PED_STAMINA
        const bool staminaOk = returned();
        const float maxStamina = vh::invoke<float>(0x49EC11AA34BD501Dull, self);  // _GET_PED_MAX_STAMINA
        const bool maxOk = returned();
        const bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        std::snprintf(line, sizeof line,
                      "SixM body: gait: model %016llX personality %08X%s: speed %.1f m/s (top %.1f), asked blend %.2f, running %d, "
                      "sprinting %d, shift %d, stamina %.0f of %.0f, fat %d muscle %d type %s, run guard holds %s",
                      (unsigned long long)model, unsigned(personality), personalityOk ? "" : "?", speedOk ? double(speed) : -1.0,
                      double(gaitLog.top()), askedOk ? double(asked) : -1.0, int(running), int(sprinting), int(shift),
                      staminaOk ? double(stamina) : -1.0, maxOk ? double(maxStamina) : -1.0, shape.fat, shape.muscle,
                      look::typeKey(shape.d.type), body_shape::holdName(runGuard.hold()));
        logLine(line);
    }

    bool ready() {
        if (state) return state > 0;
        state = -1;
        memory.base = reinterpret_cast<uint64_t>(getGameBase());
        body_shape::Chain<body_shape::ImageMemory> chain{memory, memory.base};
        if (const char *why = chain.gate()) {
            char line[200];
            std::snprintf(line, sizeof line, "SixM body: off: %s (body fat and muscle are not drawn)", why);
            logLine(line);
            return false;
        }
        keeper = std::make_unique<body_shape::Keeper<body_shape::ImageMemory>>(memory, memory.base);
        state = 1;
        logLine("SixM body: on (game build 1.0.2.1; body controls by the method of KLVS and Z-ROX)");
        return true;
    }
    void fault() {
        state = -1;
        keeper.reset();
        faceStop();
        logLine("SixM body: a fault in the game's body routines; body shape is off for this session");
    }

    // ---- the face -------------------------------------------------------------------------------------------------------
    void faceStop() {
        face_shape::state().table.clearAll();
        faces.clear();
        facePending = false;
    }
    void faceForget(uint64_t key) {
        face_shape::state().table.clear(key);
        faces.erase(key);
    }
    void faceOff(const char *why) {
        auto &st = face_shape::state();
        st.on = -1;
        std::snprintf(st.why, sizeof st.why, "%s", why);
        char line[200];
        std::snprintf(line, sizeof line, "SixM face: off: %s (face shape is not drawn)", why);
        logLine(line);
        faceStop();
    }
    // The face values on the skeleton of ped object `cped` (subject `key`). A face of all 0 that was bound has the
    // game's own bone values put back for 1.5 s, then its skeleton is let go.
    void faceKeep(uint64_t key, uint64_t cped, const look::ShapeDetail &d, ULONGLONG now, const char *who) {
        auto &st = face_shape::state();
        if (st.fault.load() == 1) {
            st.fault.store(2);
            faceOff("a fault inside the game's pose");
        }
        const bool want = d.anyFace();
        auto it = faces.find(key);
        if (!want && it == faces.end()) return;
        if (st.on < 0) { if (it != faces.end()) faceForget(key); return; }
        if (!want) {
            FaceSubject &f = it->second;
            if (f.bound && !f.clearAt) f.clearAt = now + 1500, f.dirty = true;  // the zeros go on below, then it is let go
            else if (!f.bound || now >= f.clearAt) { faceForget(key); return; }
            if (!f.dirty) return;
        } else if (!face_shape::ensureHook(uintptr_t(memory.base), now, [](const char *line) { logLine(line); })) {
            return;  // off (logged), or trying again in a few seconds
        }
        FaceSubject &f = faces[key];
        if (want) f.clearAt = 0;
        const bool changed = f.dirty || cped != f.ped || std::memcmp(f.face, d.face, sizeof f.face) != 0;
        if (!changed && now < f.nextCheck) return;
        f.nextCheck = now + 1000;  // the skeleton is looked at again every second (a load, a model or outfit change)
        face_shape::Skeleton sk;
        if (!sk.open(uintptr_t(memory.base), uintptr_t(cped))) { f.dirty = true; return; }  // no skeleton yet (loading)
        if (!changed && sk.obj == f.skel && sk.n == f.slots) return;
        face_shape::Set set;
        const look::ShapeDetail zero{};
        const bool ok = face_shape::build(sk, want ? d.face : zero.face, st.table.live(key), set);
        if (sk.fault) { faceOff("a fault in the game's skeleton routines"); return; }
        if (!ok) { f.dirty = true; return; }  // no head to steer by yet
        switch (st.table.bind(key, set, now)) {
        case face_shape::Table::Bound::later: f.dirty = facePending = true; return;
        case face_shape::Table::Bound::full:
            if (!faceSaidFull) logLine("SixM face: every skeleton slot is in use: this one is drawn with its own face");
            faceSaidFull = true;
            return;
        case face_shape::Table::Bound::ok: break;
        }
        std::memcpy(f.face, want ? d.face : zero.face, sizeof f.face);
        f.ped = cped, f.skel = sk.obj, f.slots = sk.n, f.bound = true, f.dirty = false;
        if (probe.on || traceEvidence) {
            char line[200];
            std::snprintf(line, sizeof line, "SixM face: %s: %d head bones bound on skeleton %016llX (%d slots)%s", who, set.n,
                          (unsigned long long)sk.obj, sk.n, want ? "" : ", own face back");
            logLine(line);
        }
    }
    // Applies to one person (body and face). False when the module went off.
    bool keep(uint64_t key, const Ped &p, const look::Shape &shape, ULONGLONG now, const char *who,
              body_shape::Hold hold = body_shape::Hold::none) {
        if (!exists(p)) { keeper->forget(key); faceForget(key); return true; }
        uint64_t cped = 0;
        if (!memory.resolve(p.a, p.b, cped)) { fault(); return false; }
        if (!cped) return true;
        body_shape::Applied a;
        if (!keeper->apply(key, cped, modelOf(p), shape, now, a, [](const char *line) { logLine(line); }, hold)) { fault(); return false; }
        if (a.writes && (probe.on || traceEvidence)) {
            char line[240];
            std::snprintf(line, sizeof line, "SixM body: %s fat %d muscle %d type %s%s: %d controls written, %d present, %d left to the game%s%s",
                          who, shape.fat, shape.muscle, look::typeKey(shape.d.type), shape.d.anyParts() ? " (parts)" : "", a.writes,
                          a.present, a.givenUp, hold == body_shape::Hold::none ? "" : ", held at own: ",
                          hold == body_shape::Hold::none ? "" : body_shape::holdName(hold));
            logLine(line);
        }
        faceKeep(key, cped, shape.d, now, who);
        return true;
    }
    bool keep(uint64_t key, const Ped &p, int fat, int muscle, ULONGLONG now, const char *who) {
        look::Shape shape;
        shape.fat = fat;
        shape.muscle = muscle;
        return keep(key, p, shape, now, who);
    }
    // A replica's ped is let go: SixM's values on it go back to its own body first (when it is still there), then the
    // keeper forgets it. False when the module went off.
    bool release(uint64_t key, const Ped &p, ULONGLONG now) {
        const auto *subject = keeper->subject(key);
        if (subject && subject->touched && exists(p) && !keep(key, p, 0, 0, now, "replica let go")) return false;
        keeper->forget(key);
        faceForget(key);
        return true;
    }

    // ---- the dev probe -------------------------------------------------------------------------------------------
    void readProbe(ULONGLONG now) {
        if (now < nextProbeRead) return;
        nextProbeRead = now + 1000;
        const std::wstring probePath = ownFile(L"sixm-body-probe.txt");
        if (probePath.empty()) return;
        WIN32_FILE_ATTRIBUTE_DATA fa{};
        if (!GetFileAttributesExW(probePath.c_str(), GetFileExInfoStandard, &fa)) {
            if (probe.on) {
                logLine("SixM body probe: ended (the file is gone)");
                endProbe();
            }
            return;
        }
        if (probe.on && CompareFileTime(&fa.ftLastWriteTime, &probeTime) == 0) return;
        probeTime = fa.ftLastWriteTime;
        Probe next{};
        next.on = true;
        if (FILE *f = _wfopen(probePath.c_str(), L"r")) {
            char buf[160];
            while (std::fgets(buf, sizeof buf, f)) {
                char key[16]{};
                long long a = 0, b = 0;
                unsigned long long hex = 0;
                if (buf[0] == '#' || std::sscanf(buf, "%15s", key) != 1) continue;
                const std::string k = key;
                if (k == "player" && std::sscanf(buf, "%*s %lld %lld", &a, &b) == 2) next.player = true, next.playerFat = int(a), next.playerMuscle = int(b);
                else if (k == "ped" && std::sscanf(buf, "%*s %lld %lld", &a, &b) == 2) next.ped = true, next.pedFat = int(a), next.pedMuscle = int(b);
                else if (k == "spawn" && std::sscanf(buf, "%*s %llx", &hex) == 1) next.spawnKey = hex;
                else if (k == "dump" && std::sscanf(buf, "%*s %lld", &a) == 1) next.dump = a != 0;
                else if (k == "watch" && std::sscanf(buf, "%*s %lld", &a) == 1) next.watch = a != 0;
                else if (k == "attr" && std::sscanf(buf, "%*s %lld %lld", &a, &b) == 2) next.attrIndex = int(a), next.attrRank = int(b);
                else if (k == "hold" && std::sscanf(buf, "%*s %lld", &a) == 1) next.hold = int(std::clamp(a, 0LL, 3LL));
                else if (k == "shape") {
                    char who[16]{}, items[128]{};
                    if (std::sscanf(buf, "%*s %15s %127s", who, items) == 2) {
                        look::ShapeDetail &d = std::string(who) == "player" ? next.playerDetail : next.pedDetail;
                        probeDetail(items, d);
                        if (std::string(who) == "player") next.player = true;
                        else next.ped = true;
                    }
                }
            }
            std::fclose(f);
        }
        next.playerFat = std::clamp(next.playerFat, body_shape::fatMin, body_shape::fatMax);
        next.pedFat = std::clamp(next.pedFat, body_shape::fatMin, body_shape::fatMax);
        next.playerMuscle = std::clamp(next.playerMuscle, body_shape::muscleMin, body_shape::muscleMax);
        next.pedMuscle = std::clamp(next.pedMuscle, body_shape::muscleMin, body_shape::muscleMax);
        if (!probe.on) logLine("SixM body probe: on (sixm-body-probe.txt)");
        if (probe.on && keeper) {  // a new file: the face of both is bound again from it
            faceForget(keyPlayer);
            faceForget(keyProbe);
        }
        probe = next;
        probeHold = probe.hold;
        probeDumpDone = probeAttrDone = false;
        char line[240];
        std::snprintf(line, sizeof line, "SixM body probe: player %s %d %d, ped %s %d %d, spawn %016llX, dump %d, watch %d, attr %d %d",
                      probe.player ? "on" : "off", probe.playerFat, probe.playerMuscle, probe.ped ? "on" : "off", probe.pedFat, probe.pedMuscle,
                      (unsigned long long)probe.spawnKey, probe.dump, probe.watch, probe.attrIndex, probe.attrRank);
        logLine(line);
    }
    // "type=athletic,jaw_width=40,...": the probe's shape detail (keys of shared/body_look.hpp, values -100..100).
    static void probeDetail(const char *items, look::ShapeDetail &d) {
        d = {};
        std::string text = items;
        size_t at = 0;
        while (at < text.size()) {
            const size_t comma = text.find(',', at);
            const std::string item = text.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
            at = comma == std::string::npos ? text.size() : comma + 1;
            const size_t eq = item.find('=');
            if (eq == std::string::npos) continue;
            const std::string key = item.substr(0, eq), value = item.substr(eq + 1);
            if (key == "type") {
                const int t = look::typeIndex(value);
                if (t >= 0) look::applyType(d, t);
                continue;
            }
            const int v = look::clampValue(std::atoi(value.c_str()));
            if (const int i = look::partIndex(key); i >= 0) d.parts[i] = std::int8_t(v), d.type = look::custom;
            else if (const int j = look::faceIndex(key); j >= 0) d.face[j] = std::int8_t(v);
        }
    }
    void endProbe() {
        probe = {};
        probeHold = -1;
        if (exists(probePed)) {
            ENTITY::SET_ENTITY_AS_MISSION_ENTITY(probePed, TRUE, TRUE);
            Entity ref = probePed;
            PED::DELETE_PED(reinterpret_cast<Any>(&ref));
        }
        probePed = {};
        probePedKey = 0;
        if (keeper) keeper->forget(keyProbe);
        faceForget(keyProbe);
        faceForget(keyPlayer);  // the player's face goes back to the server's (bound again)
    }
    void spawnProbePed(const Ped &self) {
        if (!probe.spawnKey || (probePedKey == probe.spawnKey && exists(probePed))) return;
        if (exists(probePed)) endProbePedOnly();
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(self, FALSE);
        const float h = ENTITY::GET_ENTITY_HEADING(self);  // radians on this build
        if (!returned()) return;
        const Vector3 spot{at.x - 3.f * std::sin(h), at.y + 3.f * std::cos(h), at.z};
        Ped p{};
        probePedKey = probe.spawnKey;  // tried once per key
        vh::invoke<void>(0x9DB903CF05D701C5ull, probe.spawnKey, uint64_t(0));  // REQUEST_MODEL
        if (!spawnPed(probe.spawnKey, spot, 0.f, &p) || !p.valid()) {
            if (probeFailedKey != probe.spawnKey) {  // tried again every 500 ms while it streams; said once
                char line[120];
                std::snprintf(line, sizeof line, "SixM body probe: %016llX not spawned yet (streaming, or not a ped here)",
                              (unsigned long long)probe.spawnKey);
                logLine(line);
            }
            probeFailedKey = probe.spawnKey;
            probePedKey = 0;
            return;
        }
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(p, TRUE, TRUE);
        ENTITY::SET_ENTITY_HEADING(p, creatorNativeHeading(creatorDegreesFromNative(h) + 180.f));  // facing the player
        ENTITY::FREEZE_ENTITY_POSITION(p, TRUE);
        PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(p, TRUE);
        probePed = p;
        char line[120];
        std::snprintf(line, sizeof line, "SixM body probe: spawned %016llX 3 m in front of the player", (unsigned long long)probe.spawnKey);
        logLine(line);
    }
    void endProbePedOnly() {
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(probePed, TRUE, TRUE);
        Entity ref = probePed;
        PED::DELETE_PED(reinterpret_cast<Any>(&ref));
        probePed = {};
        if (keeper) keeper->forget(keyProbe);
        faceForget(keyProbe);
    }
    // P1: every body control of a ped, and whether each of SixM's 38 inputs is there.
    void dump(const char *who, const Ped &p) {
        uint64_t cped = 0;
        if (!exists(p) || !memory.resolve(p.a, p.b, cped) || !cped) {
            char line[96];
            std::snprintf(line, sizeof line, "SixM body probe: dump %s: no ped", who);
            logLine(line);
            return;
        }
        bool f = false;
        const uint64_t store = keeper->chain().storeOf(cped, f);
        std::vector<body_shape::Control> list;
        keeper->chain().controls(store, list);
        int ours = 0;
        for (const auto &c : list) ours += body_shape::ours(c.id) ? 1 : 0;
        char line[200];
        std::snprintf(line, sizeof line, "SixM body probe: dump %s model %016llX store %016llX: %zu body controls, %d of SixM's 38 inputs",
                      who, (unsigned long long)modelOf(p), (unsigned long long)store, list.size(), ours);
        logLine(line);
        for (size_t i = 0; i < list.size(); i += 6) {
            std::string row = "SixM body probe:  ";
            for (size_t j = i; j < list.size() && j < i + 6; ++j) {
                char cell[40];
                std::snprintf(cell, sizeof cell, " %08X%s=%s%.3f", list[j].id, body_shape::ours(list[j].id) ? "*" : "", list[j].has ? "" : "?",
                              double(list[j].value));
                row += cell;
            }
            logLine(row.c_str());
        }
    }
    // P4: the player's inputs, every second.
    void watch(const Ped &p) {
        uint64_t cped = 0;
        if (!exists(p) || !memory.resolve(p.a, p.b, cped) || !cped) return;
        bool f = false;
        const uint64_t store = keeper->chain().storeOf(cped, f);
        std::vector<body_shape::Control> list;
        keeper->chain().controls(store, list);
        std::string row = "SixM body probe: watch fat";
        auto value = [&](uint32_t id) {
            for (const auto &c : list) if (c.id == id && c.has) return double(c.value);
            return -9.0;
        };
        char cell[24];
        for (const auto &pair : body_shape::fatControls) {
            std::snprintf(cell, sizeof cell, " %.2f/%.2f", value(pair.more), value(pair.less));
            row += cell;
        }
        row += " muscle";
        for (const auto id : body_shape::muscleControls) {
            std::snprintf(cell, sizeof cell, " %.2f", value(id));
            row += cell;
        }
        const float asked = TASK::GET_PED_DESIRED_MOVE_BLEND_RATIO(p);
        const auto g = gaitOf(p);
        char gait[120];
        std::snprintf(gait, sizeof gait, " | gait foot %d asked %.2f running %d hold %s", g.onFoot, double(asked), g.running,
                      body_shape::holdName(probeHold >= 0 ? body_shape::Hold(std::min(probeHold, 3)) : runGuard.hold()));
        row += gait;
        logLine(row.c_str());
    }
    void attributes(const Ped &self) {
        if (probe.attrIndex < 0 || probeAttrDone) return;
        probeAttrDone = true;
        for (const Ped &p : {self, probePed}) {
            if (!exists(p)) continue;
            const int before = ATTRIBUTE::GET_ATTRIBUTE_RANK(p, probe.attrIndex);
            const bool r1 = returned();
            ATTRIBUTE::SET_ATTRIBUTE_BASE_RANK(p, probe.attrIndex, probe.attrRank);
            const bool r2 = returned();
            const int after = ATTRIBUTE::GET_ATTRIBUTE_RANK(p, probe.attrIndex);
            char line[200];
            std::snprintf(line, sizeof line, "SixM body probe: attr %d on %s: rank %d%s -> set %d%s -> rank %d", probe.attrIndex,
                          p == self ? "the player" : "the probe person", before, r1 ? "" : " (no answer)", probe.attrRank,
                          r2 ? "" : " (no answer)", after);
            logLine(line);
        }
    }

public:
    BodyHost() = default;
    BodyHost(const BodyHost &) = delete;
    ~BodyHost() = default;

    void update(const PresentationRecord *rec, const RemoteReservations &remotes, const CreatorHost &creator) {
        const ULONGLONG now = GetTickCount64();
        readProbe(now);
        Ped preview{};
        look::Shape pShape{};
        const bool previewing = creator.previewBody(preview, pShape);
        // The creator's sliders apply at once (and a face bind that waits for its 100 ms); everything else every 500 ms.
        const bool sliderMoved = previewing && (!lastPreviewing || !pShape.sameAs(lastPreview) || preview != lastPreviewPed);
        if (!sliderMoved && !facePending && now < nextKeep) return;
        if (now >= nextKeep) nextKeep = now + 500;
        facePending = false;
        const Ped previewBefore = lastPreviewPed;
        lastPreview = previewing ? pShape : look::Shape{};
        lastPreviewing = previewing;
        lastPreviewPed = previewing ? preview : Ped{};
        if (rec && !previewing) assistRun(now, creatorOrLook(creator, rec));  // any player in a SixM session (0.2.41 hotfix)
        // Anything to do at all? (Nothing touches game memory before there is.)
        bool anyPeer = false;
        if (rec)
            for (const auto &b : rec->peerBodies) anyPeer |= b.session != 0 && b.entity != 0;
        const bool want = probe.on || previewing || anyPeer || (rec && lookShapeOf(*rec).any()) || keeper;
        if (!want || !ready()) return;
        const Ped self = me();

        // The creator's preview person (or the player shown as they are).
        if (previewing) {
            if (previewBefore.valid() && previewBefore != preview && exists(previewBefore) &&
                !keep(keyPreview, previewBefore, 0, 0, now, "preview"))  // the person shown before gets their own body back
                return;
            if (previewBefore.valid() && previewBefore != preview) faceForget(keyPreview);
            if (!keep(keyPreview, preview, pShape, now, "preview")) return;
        } else if (keeper->subject(keyPreview)) {
            // The creator closed: a person still there (the player shown as they are, or the one saved) gets their own
            // body back first; the player's own values follow below.
            if (previewBefore.valid() && exists(previewBefore) && !keep(keyPreview, previewBefore, 0, 0, now, "preview")) return;
            keeper->forget(keyPreview);
            faceForget(keyPreview);
        }
        // The player.
        look::Shape mine{};
        if (probe.player) mine.fat = probe.playerFat, mine.muscle = probe.playerMuscle, mine.d = probe.playerDetail;
        else if (creator.savedBody(mine)) {}
        else if (rec && rec->lookRevision) mine = lookShapeOf(*rec);
        if (previewing && preview == self) faceForget(keyPlayer);  // the preview subject shapes the player meanwhile
        if (!(previewing && preview == self) && !keep(keyPlayer, self, mine, now, "player", playerHold(self, mine, now))) return;
        // Every other player's replica, by network entity (audit 0.2.40 B1, S13, S14).
        std::set<uint64_t> seen;
        remotes.forEachReplica([&](uint64_t entity, uint64_t ticket, const Vector3 &, uint64_t) {
            if (!entity || state <= 0) return;
            look::Shape shape{};
            if (rec) peerBodyOf(*rec, entity, shape);
            seen.insert(entity);
            const uint64_t key = keyRemote | entity;
            Replica &r = replicas[entity];
            if (r.ticket != ticket) {  // a new replica for this player: the old ped (if any) is let go
                if (!release(key, r.ped, now)) return;
                r = Replica{ticket, {}};
            }
            const auto *subject = keeper->subject(key);
            if (!shape.any() && !(subject && subject->touched) && !faces.count(key)) return;  // nothing to show or put back
            const Ped found = replicaPeds.resolve(remotes, entity, {lastPreviewPed, probePed});
            if (r.ped.valid() && !(found == r.ped)) {  // no longer the replica's ped: its own body back, then let go
                if (!release(key, r.ped, now)) return;
            }
            r.ped = found.valid() && !(found == self) ? found : Ped{};
            if (r.ped.valid()) keep(key, r.ped, shape, now, "replica");
        });
        if (state <= 0) return;
        // Replicas that are gone: their peds (when still there) get their own body back, then are forgotten.
        for (auto it = replicas.begin(); it != replicas.end();) {
            if (seen.count(it->first)) { ++it; continue; }
            if (!release(keyRemote | it->first, it->second.ped, now)) return;
            it = replicas.erase(it);
        }
        keeper->forgetUnless([&](uint64_t key) { return !(key & keyRemote) || seen.count(key & ~keyRemote); });
        for (auto it = faces.begin(); it != faces.end();) {
            const bool gone = (it->first & keyRemote) && !seen.count(it->first & ~keyRemote);
            if (gone) face_shape::state().table.clear(it->first);
            it = gone ? faces.erase(it) : std::next(it);
        }

        // The dev probe.
        if (probe.on) {
            spawnProbePed(self);
            if (exists(probePed) && probe.ped) {
                look::Shape ps{};
                ps.fat = probe.pedFat, ps.muscle = probe.pedMuscle, ps.d = probe.pedDetail;
                keep(keyProbe, probePed, ps, now, "probe person");
            }
            if (state <= 0) return;
            if (probe.dump && !probeDumpDone) {
                probeDumpDone = true;
                dump("player", self);
                if (exists(probePed)) dump("probe person", probePed);
            }
            attributes(self);
            if (probe.watch && now >= nextWatch) {
                nextWatch = now + 1000;
                watch(self);
            }
        }
    }
};
