// 0.2.43 shared robbery world state, the game side (robbery_world_channel.hpp, shared/robbery_world.hpp; the evidence and
// probes: measured in game). Included by vicehook_callback.cpp
// after RobberyHost, on the ViceHook script fiber.
//
// Game-native first: the robbery itself stays the game's (its scripts, its clerk, its pickups and amounts). This module only
// watches what the local player's game does to a robbery place and puts other players' changes into this game with the
// game's own natives, on the game's own objects:
//   * watch (the robber's game), only while the server has robbery world state on and the player is at one of the game's
//     robbery sites (_GET_NEAREST_ROBBERY_SITE): the catalogue's models near the player (GET_CLOSEST_OBJECT_OF_TYPE, a
//     few models per pass) are watched; a change is reported once: glass or fragment broken (HAS_OBJECT_BEEN_BROKEN, the
//     fragment's health), looted (_IS_ENTITY_FULLY_LOOTED; loot gone, hidden or picked up next to the player), a door's
//     open ratio (_GET_DOOR_FROM_ENTITY, _GET_DOOR_OPEN_RATIO), a model swap (a blown vault door), a charge appearing and
//     going off, and an interior entity set switching (the place's robbed dressing). With it goes the clip the player's
//     game plays at that moment, when it is one the server listed (IS_ENTITY_PLAYING_ANIM).
//   * apply (every game near the place): each fixture the server sends, again and again while near (an interior that
//     loads late, an object streamed out and back in, low frame rates: nothing is applied only once): glass broken
//     (BREAK_ENTITY_GLASS: the game's own shatter, shards and sound; BREAK_ALL_OBJECT_FRAGMENT_BONES when that leaves it
//     whole), looted (_SET_ENTITY_FULLY_LOOTED, and loot hidden without collision; a safe _SET_ROBBERY_SAFE_STATE
//     "empty_safe"), doors and vault doors at the same ratio (the door system, as the Bank-Heist-Mod opens vaults), a
//     model swap where the catalogue has one, the robber's charge as a copy of the same model where it was planted, the
//     sight of the blast once when it went off (0.2.43 final review #13: never a real explosion, which on this build
//     cannot be made harmless; the game's explosion particle and a camera jolt, larp::ChargeFx; no sound), the entity
//     set as in the robber's game, and the robber's clip on the robber's replica (PLAY_ENTITY_SCRIPTED_ANIM, the
//     Bank-Heist-Mod's parameter block).
//   * undo: a fixture or place that goes (the server reset the place after its cooldown, or the player walked away) is put
//     back: fragment fixed, loot unlooted and shown, the door at its old ratio, the swap removed, the copy deleted, the set
//     as it was; a place the server reset is also reset in this game (_FORCE_RESET_ROBBERY_SITE).
// The player's own changes (Fix::mine) are applied too (idempotent: the game already shows them, and after streaming they
// stay as the server has them) but get no copy, explosion or clip. Every native is checked; one that does not return
// switches its technique off for the session and says so once in ViceHook.log ("SixM robbery world: ...").
class RobberyWorldHost {
    static constexpr uint64_t kNearestSite = 0x9CC1940246AC4957ull;     // _GET_NEAREST_ROBBERY_SITE(Vector3, float, BOOL, BOOL)
    static constexpr uint64_t kClosestObject = 0xB6C9BC961EBC05DDull;   // GET_CLOSEST_OBJECT_OF_TYPE(Vector3, float, key, key, BOOL, BOOL)
    static constexpr uint64_t kEntityExists = 0xD1F0E9882BD42914ull;    // DOES_ENTITY_EXIST
    static constexpr uint64_t kCoords = 0x6C660BB25792A0F9ull;          // GET_ENTITY_COORDS(E, BOOL)
    static constexpr uint64_t kHeading = 0x91D0AAF83DCF226Aull;         // GET_ENTITY_HEADING (radians on this build)
    static constexpr uint64_t kSetHeading = 0xBA3B9AE430D463F9ull;      // SET_ENTITY_HEADING
    static constexpr uint64_t kVisible = 0x805BFB3500369134ull;         // IS_ENTITY_VISIBLE
    static constexpr uint64_t kSetVisible = 0x37B27ED0E86B4B03ull;      // SET_ENTITY_VISIBLE(E, BOOL)
    static constexpr uint64_t kSetCollision = 0xF6BAC47309907DF6ull;    // SET_ENTITY_COLLISION(E, BOOL, BOOL, BOOL)
    static constexpr uint64_t kAttached = 0x40A63F48119529C5ull;        // IS_ENTITY_ATTACHED
    static constexpr uint64_t kFreeze = 0x294E68AB82610485ull;          // FREEZE_ENTITY_POSITION
    static constexpr uint64_t kMissionEntity = 0xF7D1A79123E63D77ull;   // SET_ENTITY_AS_MISSION_ENTITY
    static constexpr uint64_t kDeleteObject = 0x78DD3D9C6CE6EBD9ull;    // DELETE_OBJECT(Object*)
    static constexpr uint64_t kBroken = 0xB633BC1D754048F3ull;          // HAS_OBJECT_BEEN_BROKEN(Object, BOOL)
    static constexpr uint64_t kFragHealth = 0x6472FA69490402F8ull;      // GET_OBJECT_FRAGMENT_DAMAGE_HEALTH(Object, BOOL, BOOL)
    static constexpr uint64_t kBreakGlass = 0x091CF70CD19B72E9ull;      // BREAK_ENTITY_GLASS(E, Vector3, float, Vector3, float, int, BOOL)
    static constexpr uint64_t kBreakAll = 0xBE5AA4907B9D41DCull;        // BREAK_ALL_OBJECT_FRAGMENT_BONES(Object)
    static constexpr uint64_t kFixFragment = 0xB83742EA063E97ECull;     // FIX_OBJECT_FRAGMENT(Object)
    static constexpr uint64_t kIsLooted = 0xFD17A8A9721BE166ull;        // _IS_ENTITY_FULLY_LOOTED(E)
    static constexpr uint64_t kSetLooted = 0x700167729430A0C2ull;       // _SET_ENTITY_FULLY_LOOTED(E, BOOL)
    static constexpr uint64_t kSafeState = 0xCC83D880123F409Dull;       // _SET_ROBBERY_SAFE_STATE(Object, Hash) -> BOOL
    static constexpr uint64_t kDoorFromEntity = 0x00D31BCE46639701ull;  // _GET_DOOR_FROM_ENTITY(Object) -> door id (64-bit)
    static constexpr uint64_t kDoorFlags = 0x395269F19E3F424Eull;       // _REQUEST_SET_DOOR_FLAGS(id, BOOL, int, int, int)
    static constexpr uint64_t kDoorSetRatio = 0xD86113579EC79365ull;    // _SET_DOOR_OPEN_RATIO(id, float, BOOL, int)
    static constexpr uint64_t kDoorGetRatio = 0x568293CB26F4DBBCull;    // _GET_DOOR_OPEN_RATIO(id) -> float
    static constexpr uint64_t kModelSwap = 0xDF490A53EF4DDE7Cull;       // CREATE_MODEL_SWAP(Vector3, float, key, key, BOOL)
    static constexpr uint64_t kRemoveSwap = 0x5EB347E87DB1E3D9ull;      // REMOVE_MODEL_SWAP(Vector3, float, key, key, BOOL)
    // The blast's sight (ChargeFx). Not ADD_EXPLOSION (0x6256DACF8290A709): no "no damage" argument on this build.
    static constexpr uint64_t kPtfxLoaded = 0x6EC70A299A448D0Dull;      // HAS_NAMED_PTFX_ASSET_LOADED(Hash)
    static constexpr uint64_t kRequestPtfx = 0x43F2B1700D4DCAC4ull;     // REQUEST_NAMED_PTFX_ASSET(Hash)
    static constexpr uint64_t kUsePtfx = 0x3DCB22ED5EF24F80ull;         // USE_PARTICLE_FX_ASSET(Hash)
    static constexpr uint64_t kFxOnceAt = 0xAEF262DAD70A4BA1ull;        // non-looped particle at a point (Kerosene, in game)
    static constexpr uint64_t kShake = 0xAFADFAD6264CE4B9ull;           // SHAKE_GAMEPLAY_CAM(Hash, float)
    static constexpr uint64_t kInteriorAt = 0xA3B96F8F322C9361ull;      // GET_INTERIOR_AT_COORDS(Vector3) -> int
    static constexpr uint64_t kSetActive = 0xEDA0A7BDCD7EF35Dull;       // IS_INTERIOR_ENTITY_SET_ACTIVE(int, Hash)
    static constexpr uint64_t kActivateSet = 0xEE3128C6E8B2F554ull;     // ACTIVATE_INTERIOR_ENTITY_SET(int, Hash, int, BOOL)
    static constexpr uint64_t kDeactivateSet = 0xF85AE000CC47E5D3ull;   // DEACTIVATE_INTERIOR_ENTITY_SET(int, Hash, BOOL)
    static constexpr uint64_t kResetSite = 0xEF59D745E01C1081ull;       // _FORCE_RESET_ROBBERY_SITE(Hash, BOOL, BOOL, BOOL)
    static constexpr uint64_t kRequestDict = 0xCDE06B4B579D5D52ull;     // REQUEST_ANIM_DICT(joaat)
    static constexpr uint64_t kDictLoaded = 0xFF64BF35D8009017ull;      // HAS_ANIM_DICT_LOADED(joaat)
    static constexpr uint64_t kPlayAnim = 0xB818030E885E113Aull;        // PLAY_ENTITY_SCRIPTED_ANIM(E, params*)
    static constexpr uint64_t kPlayingAnim = 0x593B6EB7211B62A3ull;     // IS_ENTITY_PLAYING_ANIM(E, dict, clip, int)
    static constexpr uint64_t kStopAnim = 0x2BF15FF56800C95Eull;        // STOP_ANIM_TASK(E, dict, clip, float)
    static constexpr float kSiteReach = 60.f, kApplyRange = 100.f, kSameM = 0.75f;
    /// The game stops naming a site it counts as robbed (state 7, heist-research.md): the last site is kept this long while
    /// the player stays within kSiteKeepM of where it was named, so a vault opened after the alarm is still reported.
    static constexpr ULONGLONG kSiteKeepMs = 10 * 60 * 1000;
    static constexpr float kSiteKeepM = 80.f;
    static constexpr unsigned kScanPerPass = 12, kApplyPerPass = 10, kMaxWatches = 64, kMaxCopies = 8;

    using Dir = RobberyWorldV1;
    HeldChannel<Dir> directiveChannel;
    std::unique_ptr<Dir> dir = std::make_unique<Dir>();
    std::unique_ptr<Dir> incoming = std::make_unique<Dir>();
    bool on{};
    ULONGLONG nextRead{}, nextSite{}, nextWatch{}, nextApply{}, nextPublish{}, nextSets{};
    uint32_t site{};  ///< the game's robbery site the player is at (0 none)
    /// 0.2.43 r4: the player stands inside an interior (GET_INTERIOR_AT_COORDS; true when that native is off: as before).
    /// New props are watched only then: every robbery fixture is inside its place (a till, a case, a vault), while the
    /// catalogue's common cash piles also lie in parked cars outdoors (the marina spawn's 835467D409DEC45F at site
    /// CDEF04F3, reported as looted when the owner broke into a car there).
    bool indoors{};
    uint32_t lastSite{};
    Vector3 lastSiteAt{};
    ULONGLONG lastSiteTime{};
    std::set<uint64_t> failed;  ///< natives that did not return: their technique is off this session
    std::set<std::string> said; ///< evidence lines already logged

    static bool yes(BOOL v) { return (uint32_t(v) & 0xFF) != 0; }
    static uint64_t key(const Entity &e) { return e.valid() ? (e.a ^ (e.b << 1)) | 1 : 0; }
    static float flat(const Vector3 &a, float x, float y) { return std::hypot(a.x - x, a.y - y); }
    void once(const std::string &line) {
        if (said.size() < 400 && said.insert(line).second) logLine(("SixM robbery world: " + line).c_str());
    }
    /// After a native: false (and that technique switched off, said once) when it did not return.
    bool ok(uint64_t hash, const char *name) {
        if (returned()) return true;
        if (failed.insert(hash).second) once(std::string(name) + " did not return: not used again this session");
        return false;
    }
    bool usable(uint64_t hash) const { return !failed.contains(hash); }
    /// The sight of a charge another player's game set off: the game's explosion particle where it was and a camera
    /// jolt by distance (larp::ChargeFx). No damage of any kind: the robber's own game did that. True when done (or
    /// when it cannot be: the natives are off), false while the particle asset loads.
    bool blast(const Vector3 &where, const Vector3 &me) {
        if (usable(kPtfxLoaded) && usable(kRequestPtfx) && usable(kUsePtfx) && usable(kFxOnceAt)) {
            const BOOL loaded = vh::invoke<BOOL>(kPtfxLoaded, Hash(ChargeFx::asset));
            if (!ok(kPtfxLoaded, "HAS_NAMED_PTFX_ASSET_LOADED")) return true;
            if (!yes(loaded)) {
                vh::invoke<void>(kRequestPtfx, Hash(ChargeFx::asset));
                (void)ok(kRequestPtfx, "REQUEST_NAMED_PTFX_ASSET");
                return false;
            }
            vh::invoke<void>(kUsePtfx, Hash(ChargeFx::asset));
            if (!ok(kUsePtfx, "USE_PARTICLE_FX_ASSET")) return true;
            (void)vh::invoke<int>(kFxOnceAt, int(rworld::joaat(ChargeFx::effect)), where, Vector3{}, ChargeFx::scale, FALSE, FALSE,
                                  FALSE, FALSE, 0);
            if (ok(kFxOnceAt, "the explosion particle")) once("a charge went off on another player's screen (particle and jolt only, no damage)");
        }
        const float jolt = ChargeFx::shakeAt(dir->shake, std::hypot(where.x - me.x, where.y - me.y, where.z - me.z));
        if (jolt > 0.f && usable(kShake)) {
            vh::invoke<void>(kShake, Hash(rworld::joaat(ChargeFx::shakeName)), jolt);
            (void)ok(kShake, "SHAKE_GAMEPLAY_CAM");
        }
        return true;
    }
    bool exists(const Entity &e) {
        if (!e.valid()) return false;
        const BOOL v = vh::invoke<BOOL>(kEntityExists, e);
        return returned() && yes(v);
    }
    std::optional<Vector3> coords(const Entity &e) {
        const Vector3 v = vh::invoke<Vector3>(kCoords, e, FALSE);
        if (!returned() || !std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) return std::nullopt;
        return v;
    }
    Entity closest(float x, float y, float z, float radius, uint64_t model) {
        // world_settled.hpp: not while the place streams in, not in a frame another host asked in, never after a fault.
        if (!usable(kClosestObject) || !worldSettled().take(settled::robbery, GetTickCount64())) return {};
        const Entity e = vh::invoke<Entity>(kClosestObject, Vector3{x, y, z}, radius, model, uint64_t(0), FALSE, FALSE);
        if (!ok(kClosestObject, "GET_CLOSEST_OBJECT_OF_TYPE")) {
            worldSettled().failed();
            return {};
        }
        closestObjectReturned("robbery", model, exists(e));
        return e;
    }
    std::optional<bool> readBool(uint64_t hash, const char *name, const Entity &e) {
        if (!usable(hash)) return std::nullopt;
        const BOOL v = vh::invoke<BOOL>(hash, e);
        if (!ok(hash, name)) return std::nullopt;
        return yes(v);
    }
    std::optional<bool> broken(const Entity &e) {
        if (!usable(kBroken)) return std::nullopt;
        const BOOL v = vh::invoke<BOOL>(kBroken, e, FALSE);
        if (!ok(kBroken, "HAS_OBJECT_BEEN_BROKEN")) return std::nullopt;
        return yes(v);
    }
    std::optional<float> fragHealth(const Entity &e) {
        if (!usable(kFragHealth)) return std::nullopt;
        const float v = vh::invoke<float>(kFragHealth, e, FALSE, FALSE);
        if (!ok(kFragHealth, "GET_OBJECT_FRAGMENT_DAMAGE_HEALTH") || !std::isfinite(v)) return std::nullopt;
        return v;
    }
    uint64_t doorOf(const Entity &e) {
        if (!usable(kDoorFromEntity)) return 0;
        const uint64_t id = vh::invoke<uint64_t>(kDoorFromEntity, e);
        return ok(kDoorFromEntity, "_GET_DOOR_FROM_ENTITY") ? id : 0;
    }
    std::optional<float> doorRatio(uint64_t id) {
        if (!id || !usable(kDoorGetRatio)) return std::nullopt;
        const float r = vh::invoke<float>(kDoorGetRatio, id);
        if (!ok(kDoorGetRatio, "_GET_DOOR_OPEN_RATIO") || !std::isfinite(r)) return std::nullopt;
        return r;
    }
    void setDoor(uint64_t id, float ratio) {
        if (!id || !usable(kDoorSetRatio)) return;
        if (usable(kDoorFlags)) {
            vh::invoke<void>(kDoorFlags, id, TRUE, 1, 0, 0);  // as the Bank-Heist-Mod: scripted, before the ratio
            ok(kDoorFlags, "_REQUEST_SET_DOOR_FLAGS");
        }
        vh::invoke<void>(kDoorSetRatio, id, ratio, FALSE, 2);
        ok(kDoorSetRatio, "_SET_DOOR_OPEN_RATIO");
    }
    int interiorAt(float x, float y, float z) {
        if (!usable(kInteriorAt)) return 0;
        const int i = vh::invoke<int>(kInteriorAt, Vector3{x, y, z});
        return ok(kInteriorAt, "GET_INTERIOR_AT_COORDS") ? i : 0;
    }
    std::optional<bool> setActive(int interior, uint32_t set) {
        if (!interior || !usable(kSetActive)) return std::nullopt;
        const BOOL v = vh::invoke<BOOL>(kSetActive, interior, set);
        if (!ok(kSetActive, "IS_INTERIOR_ENTITY_SET_ACTIVE")) return std::nullopt;
        return yes(v);
    }
    void switchSet(int interior, uint32_t set, bool active) {
        if (!interior) return;
        if (active && usable(kActivateSet)) {
            vh::invoke<void>(kActivateSet, interior, set, 0, TRUE);
            ok(kActivateSet, "ACTIVATE_INTERIOR_ENTITY_SET");
        } else if (!active && usable(kDeactivateSet)) {
            vh::invoke<void>(kDeactivateSet, interior, set, FALSE);
            ok(kDeactivateSet, "DEACTIVATE_INTERIOR_ENTITY_SET");
        }
    }
    void deleteObject(Object &o) {
        if (!exists(o)) { o = {}; return; }
        vh::invoke<void>(kMissionEntity, o, TRUE, TRUE);
        Entity ref = o;
        vh::invoke<void>(kDeleteObject, reinterpret_cast<Any>(&ref));
        o = {};
    }
    const Dir::Entry *entryFor(uint64_t model, uint8_t kind) const {
        for (uint32_t i = 0; i < dir->entries; ++i)
            if (dir->catalogue[i].model == model && (!kind || dir->catalogue[i].kind == kind)) return &dir->catalogue[i];
        return nullptr;
    }
    /// The directive's fixture at that place (the server's word), or null.
    const Dir::Fix *known(uint64_t model, uint8_t kind, float x, float y, float z) const {
        for (uint32_t i = 0; i < dir->fixtures; ++i) {
            const auto &f = dir->fix[i];
            if (f.model != model || f.kind != kind) continue;
            if (kind == rworld::entitySet || (std::hypot(f.x - x, f.y - y) <= kSameM && std::fabs(f.z - z) <= kSameM)) return &f;
        }
        return nullptr;
    }

    // ---- watch: the local player's own robbery ------------------------------------------------------------------------
    struct Watch {
        Entity e{};
        uint8_t kind{};
        uint64_t model{};
        float x{}, y{}, z{}, heading{};
        bool wasBroken{}, wasLooted{}, wasHidden{}, ours{};
        float health{-1}, ratio{}, reportedRatio{};
        uint64_t door{};
        uint8_t reported{};
        ULONGLONG seen{}, ratioSince{}, stillSince{};
    };
    std::vector<Watch> watches;
    std::set<uint64_t> ownCopies;  ///< charge copies this module spawned (never watched)
    unsigned scanAt{};
    struct SetWatch {
        int interior{};
        uint32_t set{};
        bool active{}, reported{};
    };
    std::vector<SetWatch> sets;
    int setsInterior{};
    // The ring the client reads.
    RecordChannel<RobberyFixtureObservationV1> ringChannel;
    bool ringTried{}, ringOpen{};
    RobberyFixtureObservationV1 ring{};

    std::pair<uint32_t, uint32_t> clipNow(const Ped &me, uint8_t action) {
        if (!action || !usable(kPlayingAnim)) return {0, 0};
        for (uint32_t i = 0; i < dir->clips; ++i) {
            const auto &c = dir->clipList[i];
            if (c.action != action) continue;
            const BOOL playing = vh::invoke<BOOL>(kPlayingAnim, me, c.dict, c.clip, 3);
            if (!ok(kPlayingAnim, "IS_ENTITY_PLAYING_ANIM")) return {0, 0};
            if (yes(playing)) return {c.dict, c.clip};
        }
        return {0, 0};
    }
    void report(const Ped &me, uint8_t kind, uint64_t model, float x, float y, float z, float value, uint8_t flags, ULONGLONG now) {
        if (!site || !flags) return;
        if (const auto *f = known(model, kind, x, y, z)) {
            const bool sameValue = !rworld::valued(kind) || std::fabs(f->value - value) <= (kind == rworld::entitySet ? 0.5f : 0.08f);
            if ((f->flags & flags) == flags && sameValue) return;  // the server already has it (another player's, or ours applied)
        }
        const auto clip = clipNow(me, rworld::actionOf(kind, flags));
        auto &it = ring.items[ring.next % ring.items.size()];
        it = {};
        it.at = now;
        it.seq = ring.next++;
        it.site = site;
        it.model = model;
        it.x = x, it.y = y, it.z = z, it.value = value;
        it.dict = clip.first, it.clip = clip.second;
        it.kind = kind;
        it.flags = flags;
        char line[200];
        std::snprintf(line, sizeof line, "SixM robbery world: this game %s %s %016llX at %.2f,%.2f,%.2f value %.2f clip %08X/%08X (site %08X)",
                      flags & rworld::broken ? "broke" : flags & rworld::taken ? "looted" : flags & rworld::open ? "opened" :
                      flags & rworld::exploded ? "exploded" : flags & rworld::planted ? "planted" : "used",
                      std::string(rworld::kindName(kind)).c_str(), static_cast<unsigned long long>(model), x, y, z, value,
                      unsigned(clip.first), unsigned(clip.second), unsigned(site));
        logLine(line);
        publishRing(now, true);
    }
    void publishRing(ULONGLONG now, bool force) {
        if (!force && now < nextPublish) return;
        nextPublish = now + 500;
        if (!ringTried) { ringTried = true; ringOpen = ringChannel.open(GetCurrentProcessId(), true); }
        if (!ringOpen) return;
        ring.version = RobberyFixtureObservationV1::currentVersion;
        ring.pid = GetCurrentProcessId();
        ring.stamp = now;
        ringChannel.transfer(ring, true);
    }
    void scan(const Vector3 &at) {
        if (!dir->entries) return;
        for (unsigned n = 0; n < kScanPerPass && n < dir->entries; ++n) {
            const auto &entry = dir->catalogue[scanAt++ % dir->entries];
            for (const uint64_t model : {entry.model, entry.after}) {
                if (!model) continue;
                const Entity e = closest(at.x, at.y, at.z, entry.reach + 1.5f, model);
                if (!exists(e) || ownCopies.contains(key(e))) continue;
                bool have = false;
                for (const auto &w : watches) have = have || w.e == e;
                if (have) continue;
                const auto p = coords(e);
                if (!p) continue;
                if (model == entry.after) {
                    // The swapped-in model (a blown vault door) where a watched original stood: that one is broken.
                    for (auto &w : watches)
                        if (w.model == entry.model && std::hypot(w.x - p->x, w.y - p->y) <= 1.f && !(w.reported & rworld::broken)) {
                            w.reported |= rworld::broken;
                            pendingReports.push_back({w.kind, w.model, w.x, w.y, w.z, 0.f, rworld::broken});
                        }
                    continue;
                }
                if (watches.size() >= kMaxWatches) return;
                Watch w;
                w.e = e;
                w.kind = entry.kind;
                w.model = model;
                w.x = p->x, w.y = p->y, w.z = p->z;
                const float h = vh::invoke<float>(kHeading, e);
                w.heading = returned() && std::isfinite(h) ? h : 0.f;
                w.wasBroken = broken(e).value_or(false);
                w.health = fragHealth(e).value_or(-1.f);
                w.wasLooted = readBool(kIsLooted, "_IS_ENTITY_FULLY_LOOTED", e).value_or(false);
                const auto visible = readBool(kVisible, "IS_ENTITY_VISIBLE", e);
                w.wasHidden = visible && !*visible;
                if (entry.kind == rworld::door || entry.kind == rworld::vault || entry.kind == rworld::shutter) {
                    w.door = doorOf(e);
                    w.ratio = w.reportedRatio = doorRatio(w.door).value_or(0.f);
                }
                w.seen = GetTickCount64();
                w.stillSince = w.ratioSince = GetTickCount64();
                watches.push_back(w);
            }
        }
    }
    struct Pending {
        uint8_t kind{};
        uint64_t model{};
        float x{}, y{}, z{}, value{};
        uint8_t flags{};
    };
    std::vector<Pending> pendingReports;
    void check(const Ped &me, const Vector3 &at, ULONGLONG now) {
        for (auto it = watches.begin(); it != watches.end();) {
            auto &w = *it;
            const float d = std::hypot(at.x - w.x, at.y - w.y);
            const bool atHand = d <= 3.5f + 1.5f && std::fabs(at.z - w.z) <= 4.f;
            if (!exists(w.e)) {
                // Gone next to the player moments after it was seen: picked up (loot) or gone off (a charge). Streaming
                // takes objects only far away, so a vanishing at arm's length is the game's own doing.
                if (now - w.seen <= 1500 && atHand) {
                    if (w.kind == rworld::loot || w.kind == rworld::trolley) pendingReports.push_back({w.kind, w.model, w.x, w.y, w.z, 0.f, rworld::taken});
                    if (w.kind == rworld::charge && (w.reported & rworld::planted))
                        pendingReports.push_back({w.kind, w.model, w.x, w.y, w.z, w.heading, rworld::exploded});
                } else if (w.kind == rworld::charge && (w.reported & rworld::planted) && d <= 40.f && now - w.seen <= 1500) {
                    pendingReports.push_back({w.kind, w.model, w.x, w.y, w.z, w.heading, rworld::exploded});
                }
                it = watches.erase(it);
                continue;
            }
            if (d > 25.f) {  // walked away: watched again when atHand
                it = watches.erase(it);
                continue;
            }
            w.seen = now;
            const uint8_t allowed = rworld::allowedFlags(w.kind);
            if ((allowed & rworld::broken) && !(w.reported & rworld::broken) && !w.wasBroken && atHand) {
                const bool b = broken(w.e).value_or(false);
                const auto h = fragHealth(w.e);
                if (b || (h && w.health > 0 && *h < w.health - 0.05f)) {
                    w.reported |= rworld::broken;
                    pendingReports.push_back({w.kind, w.model, w.x, w.y, w.z, 0.f, rworld::broken});
                }
            }
            if ((allowed & rworld::taken) && !(w.reported & rworld::taken) && !w.wasLooted && atHand) {
                bool taken = readBool(kIsLooted, "_IS_ENTITY_FULLY_LOOTED", w.e).value_or(false);
                if (!taken && w.kind == rworld::loot) {
                    const auto visible = readBool(kVisible, "IS_ENTITY_VISIBLE", w.e);
                    const auto attached = readBool(kAttached, "IS_ENTITY_ATTACHED", w.e);
                    taken = (visible && !*visible && !w.wasHidden) || (attached && *attached);
                }
                if (taken) {
                    w.reported |= rworld::taken;
                    pendingReports.push_back({w.kind, w.model, w.x, w.y, w.z, 0.f, rworld::taken});
                }
            }
            if (w.door && atHand) {
                // Only a settled ratio this game's own player caused: a door still swinging, or one this module is moving
                // to the server's ratio, is never reported (two games would chase each other's swings).
                if (const auto r = doorRatio(w.door)) {
                    if (std::fabs(*r - w.ratio) > 0.02f) { w.ratio = *r; w.ratioSince = now; }
                    if (now - w.ratioSince >= 600 && std::fabs(*r - w.reportedRatio) > 0.1f && !movedHere(w.model, w.x, w.y, w.z, now)) {
                        w.reportedRatio = *r;
                        pendingReports.push_back({w.kind, w.model, w.x, w.y, w.z, *r, rworld::open});
                    }
                }
            }
            if (w.kind == rworld::charge && !(w.reported & rworld::planted)) {
                // Planted: lying still and not in a hand (a charge the player carries is attached to them) for a second.
                const auto p = coords(w.e);
                const bool attached = readBool(kAttached, "IS_ENTITY_ATTACHED", w.e).value_or(true);
                if (!p || attached || std::hypot(p->x - w.x, p->y - w.y, p->z - w.z) > 0.05f) {
                    if (p) w.x = p->x, w.y = p->y, w.z = p->z;
                    w.stillSince = now;
                } else if (now - w.stillSince >= 1000) {
                    const float h = vh::invoke<float>(kHeading, w.e);
                    if (returned() && std::isfinite(h)) w.heading = h;
                    w.reported |= rworld::planted;
                    pendingReports.push_back({w.kind, w.model, w.x, w.y, w.z, w.heading, rworld::planted});
                }
            }
            ++it;
        }
        for (const auto &p : pendingReports) report(me, p.kind, p.model, p.x, p.y, p.z, p.value, p.flags, now);
        pendingReports.clear();
    }
    /// The interior's entity sets the research lists for robbery places: the robbed dressing is one that switches.
    void checkSets(const Ped &me, const Vector3 &at, ULONGLONG now) {
        const auto &kSets = rworld::robberyEntitySets;
        const int interior = interiorAt(at.x, at.y, at.z);
        if (interior != setsInterior) {
            setsInterior = interior;
            sets.clear();
            for (const auto s : kSets)
                if (const auto a = setActive(interior, s)) sets.push_back({interior, s, *a, false});
            return;
        }
        for (auto &s : sets) {
            const auto a = setActive(s.interior, s.set);
            if (!a || *a == s.active) continue;
            s.active = *a;
            report(me, rworld::entitySet, s.set, at.x, at.y, at.z, *a ? 1.f : 0.f, rworld::used, now);
        }
    }

    // ---- apply: everyone's changes in this game ------------------------------------------------------------------------
    struct Applied {
        uint64_t model{};
        uint8_t kind{}, flags{};
        uint32_t site{}, serial{};
        float x{}, y{}, z{}, value{};
        uint64_t after{};
        Entity e{};
        uint64_t door{};
        float doorWas{}, target{2.f};
        bool doorKnown{}, swapped{}, looted{}, broke{}, setKnown{}, setWas{};
        ULONGLONG movedAt{};  ///< when this module last moved its door (its own watch does not report that swing)
        int interior{}, breakTries{};
        Object copy{};
        uint32_t fxSerial{}, animSerial{};
        bool seen{};
    };
    std::vector<Applied> applied;
    std::map<uint32_t, uint32_t> siteResets;  ///< site -> the reset count last seen
    std::map<uint32_t, bool> siteOwners;      ///< site -> whether this game keeps it
    unsigned applyAt{};
    struct Anim {
        Ped ped{};
        uint32_t dict{}, clip{}, ms{};
        ULONGLONG since{}, until{};
        bool started{};
    };
    std::vector<Anim> anims;

    Applied *find(const Dir::Fix &f) {
        for (auto &a : applied)
            if (a.model == f.model && a.kind == f.kind && a.site == f.site &&
                (f.kind == rworld::entitySet || (std::hypot(a.x - f.x, a.y - f.y) <= kSameM && std::fabs(a.z - f.z) <= kSameM)))
                return &a;
        return nullptr;
    }
    /// Whether this module moved that door lately (within 8 s: a vault door's whole swing).
    bool movedHere(uint64_t model, float x, float y, float z, ULONGLONG now) const {
        for (const auto &a : applied)
            if (a.model == model && std::hypot(a.x - x, a.y - y) <= kSameM && std::fabs(a.z - z) <= kSameM && a.movedAt && now - a.movedAt < 8000)
                return true;
        return false;
    }
    void breakIt(Applied &a) {
        if (a.after) {
            if (!a.swapped && usable(kModelSwap)) {
                vh::invoke<void>(kModelSwap, Vector3{a.x, a.y, a.z}, 1.5f, a.model, a.after, FALSE);
                if (ok(kModelSwap, "CREATE_MODEL_SWAP")) {
                    a.swapped = true;
                    once("model swap applied for a blown fixture");
                }
            }
            return;
        }
        if (!exists(a.e) || broken(a.e).value_or(true)) return;
        if (a.breakTries++ < 2 && usable(kBreakGlass)) {
            // The game's own glass break over the whole case: its shatter, shards and sound in this game.
            vh::invoke<void>(kBreakGlass, a.e, Vector3{a.x, a.y, a.z + 0.9f}, 1.5f, Vector3{0.f, 0.f, -1.f}, 1.0f, 0, FALSE);
            ok(kBreakGlass, "BREAK_ENTITY_GLASS");
            a.broke = true;
        } else if (usable(kBreakAll)) {
            vh::invoke<void>(kBreakAll, a.e);
            if (ok(kBreakAll, "BREAK_ALL_OBJECT_FRAGMENT_BONES")) once("BREAK_ENTITY_GLASS left a fixture whole: its fragments were broken instead");
            a.broke = true;
        }
    }
    void lootIt(Applied &a) {
        if (!exists(a.e)) return;
        if (usable(kSetLooted) && !readBool(kIsLooted, "_IS_ENTITY_FULLY_LOOTED", a.e).value_or(false)) {
            vh::invoke<void>(kSetLooted, a.e, TRUE);
            ok(kSetLooted, "_SET_ENTITY_FULLY_LOOTED");
        }
        if (a.kind == rworld::loot) {
            vh::invoke<void>(kSetVisible, a.e, FALSE);
            ok(kSetVisible, "SET_ENTITY_VISIBLE");
            vh::invoke<void>(kSetCollision, a.e, FALSE, FALSE, FALSE);
            ok(kSetCollision, "SET_ENTITY_COLLISION");
        }
        if (a.kind == rworld::safe && !a.looted && usable(kSafeState)) {
            (void)vh::invoke<BOOL>(kSafeState, a.e, rworld::joaat("empty_safe"));
            ok(kSafeState, "_SET_ROBBERY_SAFE_STATE");
        }
        a.looted = true;
    }
    void openIt(Applied &a, float ratio) {
        if (!exists(a.e)) return;
        if (!a.door) a.door = doorOf(a.e);
        if (!a.door) {
            once("a door fixture has no door id here (_GET_DOOR_FROM_ENTITY 0): it is left as it is");
            return;
        }
        const auto now = doorRatio(a.door);
        if (!a.doorKnown && now) {
            a.doorWas = *now;
            a.doorKnown = true;
        }
        // Asked again only for a new ratio, or every 3 s while it is not there (a door the game held or reset): never
        // every pass while it swings.
        const ULONGLONG t = GetTickCount64();
        if ((!now || std::fabs(*now - ratio) > 0.08f) && (std::fabs(a.target - ratio) > 0.01f || !a.movedAt || t - a.movedAt >= 3000)) {
            setDoor(a.door, ratio);
            a.target = ratio;
            a.movedAt = t;
        }
    }
    void setIt(Applied &a, bool active) {
        if (!a.interior) a.interior = interiorAt(a.x, a.y, a.z);
        const auto now = setActive(a.interior, uint32_t(a.model));
        if (!now) return;
        if (!a.setKnown) {
            a.setWas = *now;
            a.setKnown = true;
        }
        if (*now != active) switchSet(a.interior, uint32_t(a.model), active);
    }
    void copyIt(Applied &a, float heading) {
        if (exists(a.copy) || ownCopies.size() >= kMaxCopies) return;
        Object o{};
        if (!spawnObject(a.model, Vector3{a.x, a.y, a.z}, &o) || !o.valid()) {
            once("a charge copy could not be made (spawnObject refused)");
            return;
        }
        vh::invoke<void>(kMissionEntity, o, TRUE, TRUE);
        // Final review: the heading in radians, wrapped to (-pi, pi] (whatever the record carried).
        const float wrapped = std::isfinite(heading) ? float(std::remainder(double(heading), 2.0 * 3.14159265358979323846)) : 0.f;
        vh::invoke<void>(kSetHeading, o, wrapped);
        vh::invoke<void>(kFreeze, o, TRUE);
        vh::invoke<void>(kSetCollision, o, FALSE, FALSE, FALSE);
        a.copy = o;
        ownCopies.insert(key(o));
    }
    void dropCopy(Applied &a) {
        if (!a.copy.valid()) return;
        ownCopies.erase(key(a.copy));
        deleteObject(a.copy);
    }
    /// Puts back what this module applied (a fixture or place that went).
    void undo(Applied &a) {
        dropCopy(a);
        if (a.swapped && usable(kRemoveSwap)) {
            vh::invoke<void>(kRemoveSwap, Vector3{a.x, a.y, a.z}, 1.5f, a.model, a.after, FALSE);
            ok(kRemoveSwap, "REMOVE_MODEL_SWAP");
        }
        if (a.kind == rworld::entitySet) {
            if (a.setKnown) switchSet(a.interior ? a.interior : interiorAt(a.x, a.y, a.z), uint32_t(a.model), a.setWas);
            return;
        }
        const Entity e = exists(a.e) ? a.e : closest(a.x, a.y, a.z, 0.6f, a.model);
        if (!exists(e)) return;
        if ((a.flags & rworld::taken) && usable(kSetLooted)) {
            vh::invoke<void>(kSetLooted, e, FALSE);
            ok(kSetLooted, "_SET_ENTITY_FULLY_LOOTED");
            if (a.kind == rworld::loot) {
                vh::invoke<void>(kSetVisible, e, TRUE);
                vh::invoke<void>(kSetCollision, e, TRUE, TRUE, TRUE);
            }
        }
        if ((a.flags & rworld::broken) && !a.after && usable(kFixFragment)) {
            vh::invoke<void>(kFixFragment, e);
            ok(kFixFragment, "FIX_OBJECT_FRAGMENT");
        }
        if (a.doorKnown && a.door) setDoor(a.door, a.doorWas);
    }
    void playClip(const Dir::Fix &f, const RemoteReservations &remotes, ULONGLONG now) {
        uint32_t dict = f.dict, clip = f.clip, ms = 1500;
        if (!dict || !clip) {
            const uint8_t action = rworld::actionOf(f.kind, f.flags);
            for (uint32_t i = 0; i < dir->clips; ++i)
                if (dir->clipList[i].action == action) {
                    dict = dir->clipList[i].dict, clip = dir->clipList[i].clip, ms = dir->clipList[i].ms;
                    break;
                }
        }
        if (!dict || !clip || !f.actor || anims.size() >= 8) return;
        const Ped ped = replicaPeds.resolve(remotes, f.actor);
        if (!exists(ped)) return;
        if (usable(kRequestDict)) {
            vh::invoke<void>(kRequestDict, dict);
            ok(kRequestDict, "REQUEST_ANIM_DICT");
        }
        anims.push_back({ped, dict, clip, ms, now, now + 1500 + ms, false});
    }
    void runClips(ULONGLONG now) {
        for (auto it = anims.begin(); it != anims.end();) {
            auto &a = *it;
            if (!a.started) {
                const BOOL loaded = vh::invoke<BOOL>(kDictLoaded, a.dict);
                if (ok(kDictLoaded, "HAS_ANIM_DICT_LOADED") && yes(loaded) && exists(a.ped) && usable(kPlayAnim)) {
                    // The Bank-Heist-Mod's parameter block (works on 1.0.2.1): dict, clip, phase, rate, weight, blends, duration, flags.
                    // The blends are seconds, not GTA V's rates (4 would fade in for four seconds, longer than the clip); +50 below
                    // zero: use +20 (adapters/larp/scripted_anim.hpp).
                    alignas(16) uint8_t p[0x200]{};
                    const float one = 1.f, blend = .25f, zero = 0.f, unused = -1.f;
                    const int32_t duration = -1;
                    const uint32_t flags = 0;
                    std::memcpy(p + 0x08, &a.dict, 4);
                    std::memcpy(p + 0x0C, &a.clip, 4);
                    std::memcpy(p + 0x10, &zero, 4);
                    std::memcpy(p + 0x14, &one, 4);
                    std::memcpy(p + 0x18, &one, 4);
                    std::memcpy(p + 0x20, &blend, 4);
                    std::memcpy(p + 0x24, &blend, 4);
                    std::memcpy(p + 0x28, &duration, 4);
                    std::memcpy(p + 0x38, &flags, 4);
                    std::memcpy(p + 0x50, &unused, 4);
                    vh::invoke<void>(kPlayAnim, a.ped, reinterpret_cast<Any>(p));
                    if (ok(kPlayAnim, "PLAY_ENTITY_SCRIPTED_ANIM")) {
                        a.started = true;
                        a.until = now + a.ms;
                        once("the robber's clip played on a replica");
                    }
                }
                if (!a.started && now >= a.until) {
                    it = anims.erase(it);
                    continue;
                }
            } else if (now >= a.until) {
                if (exists(a.ped) && usable(kStopAnim)) {
                    vh::invoke<void>(kStopAnim, a.ped, a.dict, a.clip, 4.f);
                    ok(kStopAnim, "STOP_ANIM_TASK");
                }
                it = anims.erase(it);
                continue;
            }
            ++it;
        }
    }
    void apply(const Vector3 &at, const RemoteReservations &remotes, ULONGLONG now) {
        // A place the server reset: this game's own robbery site there is reset too (once per reset).
        for (uint32_t i = 0; i < dir->sites; ++i) {
            const uint32_t s = dir->siteHashes[i], r = dir->siteResets[i];
            auto known = siteResets.find(s);
            if (known != siteResets.end() && r > known->second && usable(kResetSite)) {
                for (auto &a : applied)
                    if (a.site == s) undo(a);
                applied.erase(std::remove_if(applied.begin(), applied.end(), [&](const Applied &a) { return a.site == s; }), applied.end());
                // This game's own watches start again: a case broken again after the reset is a new change.
                watches.clear();
                sets.clear();
                setsInterior = 0;
                vh::invoke<void>(kResetSite, Hash(s), FALSE, FALSE, FALSE);
                if (ok(kResetSite, "_FORCE_RESET_ROBBERY_SITE")) {
                    char line[96];
                    std::snprintf(line, sizeof line, "SixM robbery world: site %08X put back (the server reset it)", unsigned(s));
                    logLine(line);
                }
            }
            siteResets[s] = r;
            // Evidence: which game keeps the place (its door swings win; server/robbery_world.hpp "Owner").
            const bool owner = dir->siteOwner[i] != 0;
            if (siteOwners[s] != owner) {
                siteOwners[s] = owner;
                char line[112];
                std::snprintf(line, sizeof line, "SixM robbery world: this game %s place %08X", owner ? "now keeps" : "no longer keeps", unsigned(s));
                logLine(line);
            }
        }
        for (auto &a : applied) a.seen = false;
        // Fixtures that went from the directive (a reset, the place out of range): put back.
        for (uint32_t i = 0; i < dir->fixtures; ++i)
            if (auto *a = find(dir->fix[i])) a->seen = true;
        for (auto it = applied.begin(); it != applied.end();) {
            if (it->seen) { ++it; continue; }
            undo(*it);
            it = applied.erase(it);
        }
        if (!dir->fixtures) return;
        for (unsigned n = 0; n < kApplyPerPass && n < dir->fixtures; ++n) {
            const auto &f = dir->fix[applyAt++ % dir->fixtures];
            if (std::hypot(at.x - f.x, at.y - f.y) > kApplyRange) continue;
            Applied *a = find(f);
            if (!a) {
                Applied x;
                x.model = f.model, x.kind = f.kind, x.site = f.site;
                x.x = f.x, x.y = f.y, x.z = f.z;
                if (const auto *e = entryFor(f.model, f.kind)) x.after = e->after;
                applied.push_back(x);
                a = &applied.back();
            }
            a->flags |= f.flags;
            a->value = f.value;
            const ULONGLONG age = ULONGLONG(f.ageMs) + (now >= dir->stamp ? now - dir->stamp : 0);
            const bool fresh = age <= dir->freshMs;
            if (f.kind != rworld::entitySet && !(a->after && (f.flags & rworld::broken)) && !(f.kind == rworld::charge)) {
                // The object as it stands now (it may have been streamed out and in: a new handle).
                if (!exists(a->e)) {
                    a->e = closest(f.x, f.y, f.z, 0.6f, f.model);
                    a->looted = a->broke = false;
                    a->breakTries = 0;
                    a->door = 0;
                }
            }
            if (f.flags & rworld::broken) breakIt(*a);
            if (f.flags & rworld::taken) lootIt(*a);
            if ((f.flags & rworld::open) && (f.kind == rworld::door || f.kind == rworld::vault || f.kind == rworld::shutter)) openIt(*a, f.value);
            if (f.kind == rworld::entitySet && (f.flags & rworld::used)) setIt(*a, f.value >= 0.5f);
            if (f.kind == rworld::charge) {
                const bool live = (f.flags & rworld::planted) && !(f.flags & (rworld::exploded | rworld::gone));
                if (live && !f.mine) copyIt(*a, f.value);
                else dropCopy(*a);
                if ((f.flags & rworld::exploded) && !(f.flags & rworld::gone) && !f.mine && fresh && a->fxSerial != f.serial &&
                    dir->explosion >= 0 && blast(Vector3{f.x, f.y, f.z}, at))
                    a->fxSerial = f.serial;  // shown once (while the particle asset loads: false, tried next pass while fresh)
            }
            if (!f.mine && fresh && a->animSerial != f.serial) {
                a->animSerial = f.serial;
                playClip(f, remotes, now);
            }
            a->serial = f.serial;
        }
    }
    void clear() {
        for (auto &a : applied) undo(a);
        applied.clear();
        watches.clear();
        sets.clear();
        setsInterior = 0;
        anims.clear();
        siteResets.clear();
        siteOwners.clear();
    }

  public:
    ~RobberyWorldHost() = default;
    /// Every outer loop pass.
    void update(const CharacterCapture &capture, const RemoteReservations &remotes) {
        const auto now = GetTickCount64();
        if (now >= nextRead) {
            nextRead = now + 250;
            const bool got = directiveChannel.read(GetCurrentProcessId(), *incoming) && incoming->valid(now);
            const bool enabled = got && incoming->enabled;
            if (got) std::swap(dir, incoming);
            if (enabled != on) {
                on = enabled;
                logLine(on ? "SixM robbery world: on (the server shares robbery places)" : "SixM robbery world: off");
                if (!on) clear();
            }
        }
        if (!on || !capture.available) return;
        const auto me = PLAYER::PLAYER_PED_ID();
        if (!returned() || !me.valid() || me != capture.last) return;
        const auto at = coords(me);
        if (!at) return;
        ring.epoch = capture.record.epoch;
        ring.interval = capture.interval;
        if (now >= nextSite && usable(kNearestSite)) {
            nextSite = now + 500;
            const Hash s = vh::invoke<Hash>(kNearestSite, Vector3{at->x, at->y, at->z}, kSiteReach, FALSE, FALSE);
            site = ok(kNearestSite, "_GET_NEAREST_ROBBERY_SITE") ? uint32_t(s) : 0;
            if (site) {
                lastSite = site, lastSiteAt = *at, lastSiteTime = now;
            } else if (lastSite && now - lastSiteTime < kSiteKeepMs &&
                       std::hypot(at->x - lastSiteAt.x, at->y - lastSiteAt.y, at->z - lastSiteAt.z) <= kSiteKeepM) {
                site = lastSite;  // robbed (state 7): the game no longer names it, the player is still there
            }
            if (!site) { watches.clear(); sets.clear(); setsInterior = 0; }
            if (site) {
                const int interior = interiorAt(at->x, at->y, at->z);
                indoors = interior != 0 || !usable(kInteriorAt);
                if (!indoors) {
                    char line[160];
                    std::snprintf(line, sizeof line, "at site %08X outdoors: its props are not watched (a robbery's are inside its place)",
                                  unsigned(site));
                    once(line);
                }
            }
        }
        if (site && now >= nextWatch) {
            nextWatch = now + 250;
            if (indoors) scan(*at);  // what is already watched (seen indoors) is still checked: a charge going off outside
            check(me, *at, now);
        }
        if (site && now >= nextSets) {
            nextSets = now + 1000;
            checkSets(me, *at, now);
        }
        if (now >= nextApply) {
            nextApply = now + 250;
            apply(*at, remotes, now);
        }
        runClips(now);
        publishRing(now, false);
    }
};
