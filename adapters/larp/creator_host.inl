// SixM Online character creator, the game side (Tier A). Included by vicehook_callback.cpp on the ViceHook script fiber,
// after CharacterCapture, SharedSpawn and NativePresenter.
//
// GTA VI has no face sliders: every person the game draws is an ambient ped model with its own face and body. A SixM
// look is one of those people (creator_catalogue.hpp). Changing the player's model in place does not work on this
// build (SET_PLAYER_MODEL only queues a request nothing applies), so a look is put on by moving control into a ped of
// that model (_CHANGE_PLAYER_PED 0x0AB768C90340657C, checked in game 2026-12-15: probe-results.md probe 5):
//   * the saved look (online.look -> PresentationRecord lookModel) is applied once the server has admitted the player
//     into the world, on foot and alive. A change of body suspends SixM's observation of the player (character_replaced)
//     and the client resumes it where the player stands (C016); everything in this module reads PLAYER_PED_ID afresh.
//     Other players see the new person because the client reports the model the game shows (runtime-model) and their
//     replicas follow it (peer_models.hpp).
//   * the body the player had before SixM changed it (the story character) is never deleted: it is kept hidden, frozen
//     and without collision, and comes back when the look is the story character or the player leaves SixM Online. Only
//     bodies SixM made are deleted.
//   * the creator mode (F8 > Online > Character > Edit Appearance, creator_records.hpp): a script camera with Face, Body
//     and Full views looks at a preview person who stands where the player stands (the player is hidden meanwhile), so
//     browsing never changes the player's body or SixM's tracking. Save moves control into the preview person; Cancel,
//     closing the menu or a stale record deletes it and gives the player back.
class CreatorHost {
    static constexpr uint64_t kChangePlayerPed = 0x0AB768C90340657Cull;  // _CHANGE_PLAYER_PED(int, Ped, BOOL, BOOL, BOOL)
    static constexpr uint64_t kGetPersonality = 0xD7A983AE08CAD2D6ull;   // _GET_PED_PERSONALITY(Ped) -> Hash
    static constexpr uint64_t kCreateCamera = 0x15B993B9A8320786ull;     // CREATE_CAMERA(Hash, BOOL) -> int
    static constexpr uint64_t kSetCamParams = 0x47C2B2F55B844000ull;     // SET_CAM_PARAMS
    static constexpr uint64_t kRenderScriptCams = 0x1B6BD1B0CCD7EE98ull; // RENDER_SCRIPT_CAMS
    static constexpr uint64_t kDestroyCam = 0x2802AEBAB1981F49ull;       // DESTROY_CAM
    static constexpr uint64_t kIsCamRendering = 0x3AC92C60BBEA0759ull;   // IS_CAM_RENDERING
    static constexpr uint64_t kIsModelAPed = 0x292E82253C0F6216ull;      // IS_MODEL_A_PED(64-bit key)
    static constexpr uint64_t kRequestModel = 0x9DB903CF05D701C5ull;
    static constexpr uint64_t kHasModelLoaded = 0x622A2E49ED7C4747ull;
    static constexpr uint64_t kModelNoLongerNeeded = 0xD742B065B5269106ull;
    static constexpr uint64_t kEntityModel = 0x6DEF2C9A2589560Cull;      // GET_ENTITY_MODEL (64-bit key)
    static constexpr uint64_t kCutscenePlaying = 0x5729033625EDA6F2ull;  // IS_CUTSCENE_PLAYING
    static constexpr Hash kScriptedCamera = 0x019286A9u;                 // joaat("default_scripted_camera")

    RecordChannel<CreatorControl> controlChannel;
    RecordChannel<CreatorStatus> statusChannel;
    bool channelsTried{}, channelsOpen{};
    CreatorStatus status{};

    Ped original{};        // the body before SixM changed it (the story character): never deleted
    Ped body{};            // the body SixM made that the player controls (empty: none)
    ULONGLONG showUntil{}; // a freshly made ped can be hidden once by the game: shown again until then

    // One model streams at a time (REQUEST_MODEL again every second until it is in, like vehicle_host.inl).
    struct Load {
        uint64_t key{};
        ULONGLONG started{}, nextRequest{};
        bool checked{};
    } load;
    enum class Loaded { waiting, ready, failed };

    // The saved look.
    uint32_t doneRevision{};       // the look revision carried out (or given up)
    bool hadLook{};                // the player was seen wearing that revision's (non-story) look
    unsigned failures{};
    ULONGLONG nextTry{}, notLiveSince{};
    ULONGLONG holdUntil{};         // after a creator Save: the server's online.look is awaited until then
    uint32_t holdRevision{};
    uint64_t holdModel{};
    look::Shape hold{};             // the body shape saved with it (body_host.inl keeps it on the player meanwhile)
    uint32_t holdOutfit{};         // the outfit saved with it (outfit_host.inl keeps it on the player meanwhile)
    look::Pieces holdPieces{};     // the pieces saved with it (piece_host.inl keeps them on the player meanwhile)
    bool storyGoneSaid{};
    unsigned leaveTries{};  // leave fix: restoreStory attempts at the leave
    Ped restored{};         // leave fix: the story character the last leave gave back

    // The body's personality (0.2.42, ped_personality.hpp): the lead of its build, through the game's own setter.
    ped_personality::GameMemory personalityMemory;
    ped_personality::Keeper personalityKeeper;
    int personalityState{};  // 0 not checked yet, 1 on, -1 off (build gate or a fault)

    // The creator visit.
    struct Visit {
        uint64_t id{};
        Ped player{};
        Vector3 at{};
        float facing{};
        Ped preview{};
        uint64_t previewKey{}, playerModel{}, failedKey{};
        int cam{};
        bool camMade{}, playerHidden{};
        ULONGLONG previewShowUntil{};  // a fresh preview person can be hidden once by the game: shown again until then
        uint32_t view{~0u};
        // The camera glides between shots: from, to and when the move started (creatorBlend); now is the last shot set.
        CreatorShot camFrom{}, camTo{}, camNow{};
        ULONGLONG blendStart{}, lastShot{};
        bool blending{};
        CreatorOrbit orbit{};       // look around, eased towards the menu's (CreatorControl orbitYaw, orbitPitch, zoom)
        // Idle animations (CreatorControl::idle): the scenario the person on screen plays, on whom and since when.
        Ped idler{};
        ULONGLONG idleSince{};
        unsigned idleTurn{};
        ULONGLONG introStart{};     // the intro before a first-time character's creator (0: none or over)
        int turn{};
        Entity turned{};
        Ped shown{};               // the person on screen (the preview person, or the player as they are)
        look::Shape shape{};       // the body shape the sliders set (CreatorControl 2 and 3)
        uint32_t outfit{};         // the Outfit row's choice (CreatorControl::outfit; 0: as the game made them)
        CreatorControl control{};  // the menu's last record (pieces and tattoos for piece_host.inl)
    } v;
    bool visiting{};
    uint64_t lastVisit{}, handledSerial{};

    static uint64_t modelOf(const Entity &e) {
        if (!e.valid()) return 0;
        const auto key = vh::invoke<uint64_t>(kEntityModel, e);
        return returned() ? key : 0;
    }
    static bool exists(const Entity &e) { return e.valid() && ENTITY::DOES_ENTITY_EXIST(e) && returned(); }
    static Ped me() {
        const auto p = PLAYER::PLAYER_PED_ID();
        return returned() ? p : Ped{};
    }
    // Kept out of sight and out of the way (the story character while the player is someone else; the player while a
    // preview person stands in for them).
    static void hide(const Ped &p, bool h) {
        if (!exists(p)) return;
        ENTITY::SET_ENTITY_VISIBLE(p, h ? FALSE : TRUE);
        ENTITY::SET_ENTITY_COLLISION(p, h ? FALSE : TRUE, h ? FALSE : TRUE, FALSE);
        ENTITY::FREEZE_ENTITY_POSITION(p, h ? TRUE : FALSE);
        ENTITY::SET_ENTITY_INVINCIBLE(p, h ? TRUE : FALSE);
    }
    // Only peds SixM made, never the player's.
    static void remove(Ped &p) {
        if (!exists(p)) { p = {}; return; }
        if (p == me()) return;
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(p, TRUE, TRUE);
        Entity ref = p;
        PED::DELETE_PED(reinterpret_cast<Any>(&ref));
        if (exists(p)) {
            ref = p;
            ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&ref));
        }
        p = {};
    }
    Loaded loadModel(uint64_t key, ULONGLONG now) {
        if (load.key != key) load = {key, now, 0, false};
        if (!load.checked) {
            load.checked = true;
            const bool ped = vh::invoke<bool>(kIsModelAPed, key);  // the complete 64-bit key, as Kerosene checks it
            if (!returned() || !ped) return Loaded::failed;
        }
        if (now >= load.nextRequest) {
            vh::invoke<void>(kRequestModel, key, uint64_t(0));
            if (!returned()) return Loaded::failed;
            load.nextRequest = now + 1000;
        }
        const bool in = vh::invoke<bool>(kHasModelLoaded, key);
        if (returned() && in) return Loaded::ready;
        return now - load.started > 12000 ? Loaded::failed : Loaded::waiting;
    }
    // A ped of the model a little above where the player stands (so it is not made inside the player), visible and kept
    // by SixM. The caller puts it on the spot once the body there is out of the way.
    static Ped makePed(uint64_t key, const Vector3 &at, float heading) {
        Ped p{};
        if (!spawnPed(key, Vector3{at.x, at.y, at.z + 0.5f}, heading, &p) || !p.valid()) return {};
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(p, TRUE, TRUE);
        ENTITY::SET_ENTITY_HEADING(p, heading);
        ENTITY::SET_ENTITY_VISIBLE(p, TRUE);
        vh::invoke<void>(kModelNoLongerNeeded, key);
        return p;
    }
    // Moves control into `np` (checked: PLAYER_PED_ID follows within 1.5 s).
    static bool takeControl(const Ped &np) {
        const int player = PLAYER::GET_PLAYER_INDEX();
        if (!returned()) return false;
        vh::invoke<uint64_t>(kChangePlayerPed, player, np, FALSE, FALSE, FALSE);
        if (!returned()) return false;
        for (int i = 0; i < 30; ++i) {
            if (me() == np) return true;
            nativeLockRepair().check("before a wait");
            scriptWait(50);
            nativeLockRepair().passStart();
        }
        return me() == np;
    }
    // The player becomes `np`, standing at `at`. The body left behind: the story character is kept hidden, a body SixM
    // made is deleted, anything else is left as it is.
    // The player's abilities (0.2.41 hotfix, "a creator look can't run"): a ped made of an ambient model has that NPC's
    // attribute ranks (stamina, max stamina, health, strength...), not the player's, and control moving into it does not
    // carry them. These are the ePedAttribute ranks Kerosene's "Fight Like Your Character" copies across the same change
    // (Kerosene-SixM-body src/asplayer.cpp, VIper's verified list), without 29 (body muscle: the look's body is SixM's).
    static constexpr int kAbilityRanks[] = {0, 1, 2, 3, 19, 20, 24, 25, 26, 27, 30, 31, 32, 33, 35};
    static constexpr int kAbilityCount = int(sizeof(kAbilityRanks) / sizeof(kAbilityRanks[0]));
    struct Abilities { int rank[kAbilityCount]{}; bool known[kAbilityCount]{}; };
    static Abilities abilitiesOf(const Ped &p) {
        Abilities a;
        for (int i = 0; i < kAbilityCount; ++i) {
            const int v = ATTRIBUTE::GET_ATTRIBUTE_RANK(p, kAbilityRanks[i]);
            a.known[i] = returned();
            a.rank[i] = a.known[i] ? v : 0;
        }
        return a;
    }
    static void carryAbilities(const Ped &np, const Abilities &mine) {
        const Abilities before = abilitiesOf(np);
        int set = 0;
        for (int i = 0; i < kAbilityCount; ++i)
            if (mine.known[i] && mine.rank[i] > 0 && (!before.known[i] || before.rank[i] != mine.rank[i])) {
                ATTRIBUTE::SET_ATTRIBUTE_BASE_RANK(np, kAbilityRanks[i], mine.rank[i]);
                if (returned()) ++set;
            }
        vh::invoke<void>(0x76405DE098A97F2Full, np, 100.f);  // _RESTORE_PED_STAMINA: start with full stamina
        const Abilities after = abilitiesOf(np);
        // What really changed: SET_ATTRIBUTE_BASE_RANK finds the ped's attribute record first (RVA 0x018AF640) and does
        // nothing without one, and GET_ATTRIBUTE_RANK then reads 0. A body made of an ambient model has no records
        // (12-16 log: "15 of 15 ranks set (stamina 0 -> 0 ...)"), so only a rank read back counts.
        int took = 0;
        for (int i = 0; i < kAbilityCount; ++i) took += mine.known[i] && mine.rank[i] > 0 && after.known[i] && after.rank[i] == mine.rank[i];
        // ranks 1 stamina, 31 max stamina, 30 max health: indexes 1, 11, 10 of kAbilityRanks
        char line[300];
        std::snprintf(line, sizeof line,
                      "SixM creator: the player's abilities carried to the new body: %d of %d ranks set, %d read back%s (stamina %d -> %d, "
                      "max stamina %d -> %d, max health %d -> %d; the player's %d/%d/%d)",
                      set, kAbilityCount, took, set && !took ? " (the body keeps no attribute ranks)" : "", before.rank[1], after.rank[1],
                      before.rank[11], after.rank[11], before.rank[10], after.rank[10], mine.rank[1], mine.rank[11], mine.rank[10]);
        logLine(line);
    }
    // ---- fighting as the player (0.2.42 fix, 2026-12-16) ------------------------------------------------------
    // A creator body is an ambient ped (its model's CIVMALE/CIVFEMALE side, "bs_ai" brawling style, an NPC's health
    // settings and config flags). In game with a creator character: no punch landed (melee_frames 511, melee_hits 0), no
    // shot (shots 0), a given gun gone on the weapon wheel, and trying to take a car the character only shook his head.
    // Jason and Lucia never had it. The same carry-over as Kerosene's "Fight Like Your Character" (SixMMenu's own Model
    // Changer, Kerosene src/asplayer.cpp; SixM's creator never ran it), read from the player's ped before control moves:
    //   * the side: relationship group and default group (a ped of the model's own group treats civilians as its own:
    //     lock-on is Interact, not fight, and a car's driver of that group is not jacked);
    //   * the interaction personality, the brawling style (the punches and kicks the ped knows), the player's health
    //     settings (health_sp_player), at least the player's max health;
    //   * four ped flags that stop a player fighting, cleared: 25 DisableMelee, 131 DisableGrappleByPlayer,
    //     197 BlockWeaponSwitching, 724 DisablePlayerLockon;
    //   * empty hands, so the fists are ready.
    // Logged ("SixM creator: fighting as the player: ..."), with the config flags, combat attributes and inventory that
    // still differ from the story character (kept hidden), so the next in-game report says what else to carry.
    static constexpr uint32_t kPlayerHealthConfig = 0xBACA8EF9u;  // joaat("health_sp_player")
    static constexpr int kFightBlockers[] = {25, 131, 197, 724};
    struct Fighter {
        bool known{};
        uint32_t group{}, home{}, interaction{}, brawl{};
        int maxHealth{};
    };
    static Fighter fighterOf(const Ped &p) {
        Fighter f;
        if (!exists(p)) return f;
        f.group = uint32_t(PED::GET_PED_RELATIONSHIP_GROUP_HASH(p));
        bool ok = returned();
        f.home = uint32_t(PED::GET_PED_RELATIONSHIP_GROUP_DEFAULT_HASH(p));
        ok = returned() && ok;
        f.interaction = uint32_t(PED::_GET_PED_INTERACTION_PERSONALITY(p));
        ok = returned() && ok;
        f.brawl = uint32_t(PED::_GET_PED_BRAWLING_STYLE(p));
        ok = returned() && ok;
        f.maxHealth = ENTITY::GET_ENTITY_MAX_HEALTH(p, FALSE);
        if (!returned()) f.maxHealth = 0;
        f.known = ok;
        return f;
    }
    void carryFighter(const Ped &np, const Fighter &you) {
        const Fighter before = fighterOf(np);
        if (you.group) PED::SET_PED_RELATIONSHIP_GROUP_HASH(np, you.group);
        if (you.home) PED::SET_PED_RELATIONSHIP_GROUP_DEFAULT_HASH(np, you.home);
        if (you.interaction) PED::_SET_PED_INTERACTION_PERSONALITY(np, you.interaction);
        if (you.brawl) PED::_SET_PED_BRAWLING_STYLE(np, you.brawl);
        PED::_SET_PED_HEALTH_CONFIG(np, kPlayerHealthConfig);
        if (you.maxHealth > 0 && before.maxHealth > 0 && before.maxHealth < you.maxHealth) {
            ENTITY::SET_ENTITY_MAX_HEALTH(np, you.maxHealth);
            const int h = ENTITY::GET_ENTITY_HEALTH(np);
            if (returned() && h > 0 && h < you.maxHealth) ENTITY::SET_ENTITY_HEALTH(np, you.maxHealth, Entity{}, FALSE, FALSE);
        }
        std::string cleared;
        for (const int flag : kFightBlockers) {
            const BOOL on = PED::GET_PED_CONFIG_FLAG(np, flag);
            if (!returned() || !on) continue;
            PED::SET_PED_CONFIG_FLAG(np, flag, FALSE);
            cleared += (cleared.empty() ? "" : " ") + std::to_string(flag);
        }
        const Hash fists = WEAPON::_GET_DEFAULT_UNARMED_WEAPON_HASH(np);
        if (returned() && fists) WEAPON::SET_CURRENT_PED_WEAPON(np, fists, TRUE, 0, FALSE, FALSE, 0);
        const Fighter after = fighterOf(np);
        char line[420];
        std::snprintf(line, sizeof line,
                      "SixM creator: fighting as the player: side %08X -> %08X (yours %08X), default group %08X -> %08X (yours %08X), "
                      "interaction personality %08X -> %08X (yours %08X), brawling style %08X -> %08X (yours %08X), max health %d -> %d "
                      "(yours %d), health settings health_sp_player, flags cleared [%s]%s",
                      before.group, after.group, you.group, before.home, after.home, you.home, before.interaction, after.interaction,
                      you.interaction, before.brawl, after.brawl, you.brawl, before.maxHealth, after.maxHealth, you.maxHealth, cleared.c_str(),
                      you.known ? "" : " (the player's ped did not answer every read)");
        logLine(line);
    }
    /// What still differs from the story character (kept hidden): config flags 0..1115, combat attributes 0..162 (the
    /// 1.0.2.1 numbers, VISE), and the inventory each one has. Evidence only: nothing copied.
    void logFighterDiff(const Ped &np) {
        if (!exists(original) || original == np || !exists(np)) return;
        std::string flags, attrs;
        int flagCount = 0, attrCount = 0;
        char item[24];
        for (int f = 0; f < 1116; ++f) {
            const BOOL a = PED::GET_PED_CONFIG_FLAG(original, f);
            if (!returned()) break;
            const BOOL b = PED::GET_PED_CONFIG_FLAG(np, f);
            if (!returned()) break;
            if ((a != FALSE) == (b != FALSE)) continue;
            ++flagCount;
            if (flags.size() < 600) { std::snprintf(item, sizeof item, "%s%d=%d", flags.empty() ? "" : " ", f, a != FALSE); flags += item; }
        }
        for (int c = 0; c < 163; ++c) {
            const BOOL a = PED::_GET_PED_COMBAT_ATTRIBUTE(original, c);
            if (!returned()) break;
            const BOOL b = PED::_GET_PED_COMBAT_ATTRIBUTE(np, c);
            if (!returned()) break;
            if ((a != FALSE) == (b != FALSE)) continue;
            ++attrCount;
            if (attrs.size() < 400) { std::snprintf(item, sizeof item, "%s%d=%d", attrs.empty() ? "" : " ", c, a != FALSE); attrs += item; }
        }
        const int invYou = INVENTORY::_INVENTORY_GET_INVENTORY_ID_FROM_PED(original);
        const bool invYouOk = returned();
        const int invBody = INVENTORY::_INVENTORY_GET_INVENTORY_ID_FROM_PED(np);
        const bool invBodyOk = returned();
        std::string line = "SixM creator: the body still differs from the story character: " + std::to_string(flagCount) +
                           " config flag(s) (the story character's value) [" + flags + "], " + std::to_string(attrCount) +
                           " combat attribute(s) [" + attrs + "]; inventory id: story character " +
                           (invYouOk ? std::to_string(invYou) : std::string("?")) + ", body " +
                           (invBodyOk ? std::to_string(invBody) : std::string("?"));
        logLine(line.c_str());
    }
    // ---- the body's personality (ped_personality.hpp) ----------------------------------------------------------------
    bool personalityReady() {
        if (personalityState) return personalityState > 0;
        personalityState = -1;
        personalityMemory.base = reinterpret_cast<uint64_t>(getGameBase());
        if (const char *why = ped_personality::gate(personalityMemory, personalityMemory.base)) {
            char line[200];
            std::snprintf(line, sizeof line, "SixM creator: personality: off: %s (a creator body keeps the one the game picks)", why);
            logLine(line);
            return false;
        }
        personalityState = 1;
        return true;
    }
    static uint32_t personalityOf(const Ped &p, bool &known) {
        const Hash h = vh::invoke<Hash>(kGetPersonality, p);
        known = returned();
        return known ? uint32_t(h) : 0u;
    }
    // The lead of the body's build: Lucia's for a woman's body, Jason's for a man's.
    static uint32_t wantedPersonality(const Ped &p) {
        const CreatorFace *f = creatorFaceByKey(modelOf(p));
        return ped_personality::leadFor(f ? f->body : 'm');
    }
    // Through the game's own setter; false when off, the ped isn't found or a call faulted (a fault turns it off).
    bool setPersonality(const Ped &p, uint32_t want) {
        if (!personalityReady()) return false;
        bool fault = false;
        const bool ok = ped_personality::apply(personalityMemory, p.a, p.b, want, fault);
        if (fault) {
            personalityState = -1;
            logLine("SixM creator: personality: a fault in the game's personality routine; off for this session");
        }
        return ok;
    }
    // A new creator body, control already moved: what the game picked, the lead's set, and the read-back (the in-game
    // evidence line for "heavy characters can't run").
    void givePersonality(const Ped &np, uint32_t before, bool beforeKnown) {
        bool pickedKnown = false, afterKnown = false;
        const uint32_t picked = personalityOf(np, pickedKnown);
        const uint32_t want = wantedPersonality(np);
        const bool set = !(pickedKnown && picked == want) && setPersonality(np, want);
        const uint32_t after = personalityOf(np, afterKnown);
        personalityKeeper.reset();
        char line[360];
        std::snprintf(line, sizeof line,
                      "SixM creator: personality: the player's before %08X%s, the game gave the new body %08X%s (%s), wanted %08X (%s): "
                      "set by the game's setter %d -> %08X%s%s",
                      unsigned(before), beforeKnown ? "" : " (no answer)", unsigned(picked), pickedKnown ? "" : " (no answer)",
                      ped_personality::nameOf(picked), unsigned(want), ped_personality::nameOf(want), int(set), unsigned(after),
                      afterKnown ? "" : " (no answer)", afterKnown && after == want ? "" : " -- NOT the wanted one");
        logLine(line);
    }
    // While the player is in a SixM body: the wanted personality back if the game picked another (ped_personality
    // Keeper: a check every 2 s, at most 5 re-applies a minute).
    void keepPersonality(ULONGLONG now) {
        const Ped cur = me();
        const bool mine = body.valid() && cur == body && personalityState >= 0;
        bool known = false;
        const uint32_t current = mine ? personalityOf(cur, known) : 0u;
        const uint64_t key = mine ? (cur.a * 0x9E3779B97F4A7C15ull) ^ cur.b : 0;
        const uint32_t want = mine ? wantedPersonality(cur) : 0u;
        switch (personalityKeeper.update(now, key, want, current, known)) {
        case ped_personality::Keeper::Act::none: return;
        case ped_personality::Keeper::Act::giveUp:
            logLine("SixM creator: personality: the game keeps picking another one; left to the game until the body changes");
            return;
        case ped_personality::Keeper::Act::apply: break;
        }
        const bool set = setPersonality(cur, want);
        bool afterKnown = false;
        const uint32_t after = personalityOf(cur, afterKnown);
        char line[240];
        std::snprintf(line, sizeof line, "SixM creator: personality: the game picked %08X (%s) again; %08X put back %d -> %08X",
                      unsigned(current), ped_personality::nameOf(current), unsigned(want), int(set), unsigned(after));
        logLine(line);
    }
    bool becomeBody(Ped np, const Vector3 &at, float heading, const char *why) {
        Ped cur = me();
        if (!exists(cur) || !exists(np)) return false;
        if (body.valid() && body != cur && body != np) remove(body);  // a body SixM made that the game took the player out of
        const int health = ENTITY::GET_ENTITY_HEALTH(cur);
        const bool healthKnown = returned();
        // Read before control moves, so the game can't have changed them yet (as Kerosene does).
        const Abilities mine = abilitiesOf(cur);
        // The ped personality (0.2.42, ped_personality.hpp): the game picks the body's personality again when control
        // moves (its model's PlayerPersonality, else its own) and _SET_PED_PERSONALITY refuses a player's ped, so the
        // body gets the lead of its build through the game's own setter, after control moved.
        const Hash personality = vh::invoke<Hash>(kGetPersonality, cur);
        const bool personalityKnown = returned();
        const Fighter you = fighterOf(cur);  // the player's side, moves and health settings, before control moves
        if (!takeControl(np)) return false;
        if (np != original) {
            carryAbilities(np, mine);
            givePersonality(np, personalityKnown ? uint32_t(personality) : 0u, personalityKnown);
            carryFighter(np, you);
        } else {
            personalityKeeper.reset();
        }
        // The body left behind goes out of the way first, then the new one takes its spot.
        if (cur == body) remove(body);
        else if (cur == original) hide(original, true);
        else if (!exists(original)) { original = cur; hide(original, true); }
        // The hidden story character must survive while the player is far away in a SixM body (single player needs it).
        if (exists(original) && original != np) ENTITY::SET_ENTITY_AS_MISSION_ENTITY(original, TRUE, TRUE);
        else hide(cur, true);  // not ours to delete
        hide(np, false);
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(np, at, FALSE, FALSE, FALSE, -1.f);
        ENTITY::SET_ENTITY_HEADING(np, heading);
        if (healthKnown && health > 0) {
            const int maximum = ENTITY::GET_ENTITY_MAX_HEALTH(np, FALSE);
            if (returned() && maximum > 0) ENTITY::SET_ENTITY_HEALTH(np, std::min(health, maximum), Entity{}, FALSE, FALSE);
        }
        body = np == original ? Ped{} : np;
        if (body.valid()) logFighterDiff(np);
        showUntil = GetTickCount64() + 2000;
        char line[200];
        std::snprintf(line, sizeof(line), "SixM creator: the player is now %016llX (%s)%s", (unsigned long long)modelOf(np), why,
                      body.valid() ? "; the story character is kept hidden" : "");
        logLine(line);
        return true;
    }
    // Back to the story character, where the player stands. False when it is gone (the creator body stays).
    bool restoreStory(const char *why) {
        const Ped cur = me();
        if (!body.valid() || cur != body) return true;
        if (!exists(original)) {
            if (!storyGoneSaid) logLine("SixM creator: the story character is gone; the player keeps the SixM body");
            storyGoneSaid = true;
            return false;
        }
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(cur, FALSE);
        const float heading = ENTITY::GET_ENTITY_HEADING(cur);
        hide(original, false);
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(original, at, FALSE, FALSE, FALSE, -1.f);
        if (!becomeBody(original, at, heading, why)) { hide(original, true); return false; }
        return true;
    }

    // ---- when a body may change --------------------------------------------------------------------------------------
    // The server admitted the player (the client says so), SixM observes them steadily, on foot, alive, no cutscene, no
    // fade and no spawn placement running.
    static const char *blocker(const CharacterCapture &capture, const PresentationRecord *rec, bool spawnBusy, ULONGLONG now) {
        if (!rec) return "not in a SixM Online session";
        if (!rec->worldAdmitted) return "waiting for the server to admit you";
        if (!capture.available || now - capture.readySince < 3000) return "waiting for your character";
        if (spawnBusy) return "waiting for the spawn";
        const auto ped = me();
        if (!ped.valid() || ped != capture.last) return "your character changed";
        if (ENTITY::IS_ENTITY_DEAD(ped) || !returned()) return "you are down";
        if (PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE) || !returned()) return "get out of the vehicle first";
        const BOOL cutscene = vh::invoke<BOOL>(kCutscenePlaying);
        if (!returned() || cutscene) return "a cutscene is playing";
        if (CAM::IS_SCREEN_FADED_OUT() || !returned()) return "the screen is faded";
        return nullptr;
    }

    // ---- the saved look ----------------------------------------------------------------------------------------------
    void applyLook(const CharacterCapture &capture, const PresentationRecord *rec, bool spawnBusy, ULONGLONG now) {
        if (!rec) {
            // Out of SixM Online for a while (left, disconnected): the story character comes back for single player.
            if (!notLiveSince) notLiveSince = now;
            if (body.valid() && now - notLiveSince > 10000 && now >= nextTry && capture.available && !blockerOffline(capture)) {
                nextTry = now + 10000;
                restoreStory("left SixM Online");
            }
            doneRevision = 0;
            hadLook = false;
            return;
        }
        notLiveSince = 0;
        if (!rec->lookRevision) return;  // the server has said nothing about a look yet
        if (holdUntil) {
            // A creator Save moved the player already: the server's notice of that look ends the wait.
            if (now >= holdUntil || (rec->lookRevision != holdRevision && rec->lookModel == holdModel)) holdUntil = 0;
            else return;
        }
        const uint64_t want = rec->lookModel;
        const Ped cur = me();
        const bool have = want ? modelOf(cur) == want : (!body.valid() || cur != body);
        if (have) {
            doneRevision = rec->lookRevision;
            failures = 0;
            hadLook = want != 0;
            return;
        }
        // The saved look was on and is gone with no new notice (the game put another body on the player: a respawn, a
        // story switch): it goes on again, as on joining, rather than waiting for a look change that never comes.
        if (hadLook && want && doneRevision == rec->lookRevision) {
            hadLook = false;
            doneRevision = 0;
            failures = 0;
            char line[160];
            std::snprintf(line, sizeof(line), "SixM creator: the saved look %016llX came off the player (now %016llX): putting it on again",
                          (unsigned long long)want, (unsigned long long)modelOf(cur));
            logLine(line);
        }
        if (doneRevision == rec->lookRevision || now < nextTry) return;
        if (blocker(capture, rec, spawnBusy, now)) return;
        bool ok;
        if (!want) {
            ok = restoreStory("the story character is the saved look");
        } else if (!creatorFaceByKey(want)) {
            // Only the creator's people: a server cannot turn a player into an animal or any other model. This also
            // refuses the arcade player models taken off the list in 0.2.41.1 (they can't run; gen_creator_catalogue.py
            // RETIRED) when an older server still offers them: the player stays who they are.
            ok = false;
            if (doneRevision != rec->lookRevision) {
                char line[160];
                std::snprintf(line, sizeof(line), "SixM creator: the server's look %016llX is not one of the creator's people; refused",
                              (unsigned long long)want);
                logLine(line);
            }
            doneRevision = rec->lookRevision;
            return;
        } else {
            const Loaded l = loadModel(want, now);
            if (l == Loaded::waiting) return;
            ok = false;
            if (l == Loaded::ready) {
                const Vector3 at = ENTITY::GET_ENTITY_COORDS(cur, FALSE);
                const float heading = ENTITY::GET_ENTITY_HEADING(cur);
                Ped np = makePed(want, at, heading);
                ok = np.valid() && becomeBody(np, at, heading, "the saved look");
                if (!ok) remove(np);
            }
            load = {};
        }
        if (ok) { failures = 0; doneRevision = rec->lookRevision; return; }
        nextTry = now + 10000;
        char line[160];
        std::snprintf(line, sizeof(line), "SixM creator: the saved look %016llX did not go on (attempt %u)", (unsigned long long)want, failures + 1);
        logLine(line);
        if (++failures >= 3) {
            doneRevision = rec->lookRevision;
            logLine("SixM creator: giving up on this look until it changes");
        }
    }
    static bool blockerOffline(const CharacterCapture &capture) {
        const auto ped = me();
        if (!ped.valid() || ped != capture.last) return true;
        if (ENTITY::IS_ENTITY_DEAD(ped) || !returned()) return true;
        return PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE) || !returned();
    }

    // ---- the creator visit -------------------------------------------------------------------------------------------
    void cameraOn() {
        v.cam = vh::invoke<int>(kCreateCamera, kScriptedCamera, TRUE);
        v.camMade = returned() && v.cam > 0;
        if (!v.camMade) { logLine("SixM creator: no script camera on this build; the game camera stays"); return; }
        v.view = ~0u;
    }
    void place(const CreatorShot &s) {
        const CreatorCamRotation r = creatorCamRotation(s);
        vh::invoke<void>(kSetCamParams, v.cam, Vector3{s.x, s.y, s.z}, Vector3{r.pitch, r.roll, r.yaw}, s.fov, 0, 1, 1, 2, FALSE, FALSE);
        v.camNow = s;
    }
    // The first shot eases in from the game camera (RENDER_SCRIPT_CAMS' own ease); every later view glides from where
    // the camera is to the new framing (creatorBlend), so moving between framings never cuts. Look around follows the
    // menu's orbit eased (about a fifth of a second), so a held key or stick turns the camera smoothly. The person stands
    // right of the middle (creatorScreenX), clear of the menu's panel.
    void shoot(const CreatorControl &c, ULONGLONG now) {
        if (!v.camMade) return;
        if (v.introStart) {
            const bool skip = c.intro == 2 || (GetAsyncKeyState(VK_RETURN) & 0x8000) || (GetAsyncKeyState(VK_SPACE) & 0x8000);
            CreatorShot s{};
            if (!skip && creatorIntroShot(float(now - v.introStart), v.at.x, v.at.y, v.at.z, v.facing, s)) {
                place(s);
                if (v.view == ~0u) {
                    vh::invoke<void>(kRenderScriptCams, TRUE, TRUE, 800, TRUE, FALSE, 0);
                    v.view = ~1u;  // the creator's first framing glides in from the intro's last shot
                }
                return;
            }
            v.introStart = 0;
            logLine(skip ? "SixM creator: intro skipped" : "SixM creator: intro over");
        }
        const uint32_t view = c.view < creatorViewCount ? c.view : uint32_t(CreatorView::full);
        const CreatorOrbit want = creatorOrbit(c.orbitYaw, c.orbitPitch, c.zoom ? c.zoom : 100);
        const float dt = v.lastShot ? std::min(0.1f, float(now - v.lastShot) / 1000.f) : 1.f;
        v.lastShot = now;
        const float k = std::min(1.f, dt * 10.f);
        float dyaw = std::fmod(want.yaw - v.orbit.yaw, 360.f);
        if (dyaw > 180.f) dyaw -= 360.f;
        if (dyaw < -180.f) dyaw += 360.f;
        v.orbit.yaw += dyaw * k;
        v.orbit.pitch += (want.pitch - v.orbit.pitch) * k;
        v.orbit.zoom += (want.zoom - v.orbit.zoom) * k;
        const CreatorShot target = creatorShot(CreatorView(view), v.at.x, v.at.y, v.at.z, v.facing, v.orbit, creatorScreenX);
        if (view != v.view) {
            if (v.view == ~0u) {
                place(target);
                vh::invoke<void>(kRenderScriptCams, TRUE, TRUE, 1000, TRUE, FALSE, 0);
                v.blending = false;
            } else {
                v.camFrom = v.camNow;
                v.blendStart = now;
                v.blending = true;
            }
            v.view = view;
        }
        if (v.blending) {
            const float t = float(now - v.blendStart) / creatorBlendMs;
            place(creatorBlend(v.camFrom, target, t));  // towards the shot as it is now (look around may move it)
            if (t >= 1.f) v.blending = false;
        } else if (std::memcmp(&target, &v.camNow, sizeof target) != 0) {
            place(target);
        }
    }
    // Idle animations: the person on screen stands as people wait (arms crossed, weight shifting, looking about), one
    // of the game's own standing scenarios (Kerosene's Animations list), changed every 20 s. Cleared before the person
    // becomes the player or the visit ends.
    static constexpr Hash kIdles[] = {0x03F4C5C7u, 0x27800188u, 0x240964F6u, 0xC6315488u, 0xD80F2705u};  // arms crossed, wait
    void idle(const Ped &shown, bool on, ULONGLONG now) {
        if (!on || !shown.valid()) { stopIdle(); return; }
        if (shown != v.idler || now - v.idleSince > 20000) {
            if (shown != v.idler) stopIdle();
            TASK::TASK_START_SCENARIO_IN_PLACE_HASH(shown, kIdles[v.idleTurn++ % (sizeof kIdles / sizeof kIdles[0])], -1, TRUE, 0, -1.0f,
                                                    FALSE);
            if (!returned()) logLine("SixM creator: the idle animation did not start");
            v.idler = shown;
            v.idleSince = now;
        }
    }
    void stopIdle() {
        if (exists(v.idler)) TASK::CLEAR_PED_TASKS(v.idler, TRUE, FALSE);
        v.idler = {};
    }
    void cameraOff() {
        if (!v.camMade) return;
        vh::invoke<void>(kRenderScriptCams, FALSE, TRUE, 1000, TRUE, FALSE, 0);
        vh::invoke<void>(kDestroyCam, v.cam, FALSE);
        v.camMade = false;
    }
    void startVisit(const CreatorControl &c) {
        v = {};
        v.id = c.visit;
        v.player = me();
        v.at = ENTITY::GET_ENTITY_COORDS(v.player, FALSE);
        v.facing = creatorDegreesFromNative(ENTITY::GET_ENTITY_HEADING(v.player));  // degrees, as the shots and turns use
        v.playerModel = modelOf(v.player);
        ENTITY::FREEZE_ENTITY_POSITION(v.player, TRUE);
        visiting = true;
        lastVisit = c.visit;
        cameraOn();
        if (c.intro == 1) v.introStart = GetTickCount64();
        char line[160];
        std::snprintf(line, sizeof(line), "SixM creator: opened (visit %llu) at %.1f %.1f %.1f facing %.0f", (unsigned long long)v.id,
                      v.at.x, v.at.y, v.at.z, v.facing);
        logLine(line);
    }
    // keepPreview: Save moved control into the preview person; otherwise it is deleted and the player comes back.
    void endVisit(bool keepPreview, const char *why) {
        stopIdle();
        cameraOff();
        if (!keepPreview) {
            remove(v.preview);
            if (exists(v.player)) {
                hide(v.player, false);
                ENTITY::SET_ENTITY_HEADING(v.player, creatorNativeHeading(v.facing));
            }
        }
        load = {};
        visiting = false;
        char line[120];
        std::snprintf(line, sizeof(line), "SixM creator: closed (%s)", why);
        logLine(line);
        v = {};
    }
    void stepVisit(const CreatorControl &c, ULONGLONG now) {
        if (!exists(v.player) || me() != v.player) { endVisit(false, "the player's character changed"); return; }
        // Who to show: the player's own body when it is that person, else a preview person of the model.
        const uint64_t want = c.preview;
        const bool own = want == v.playerModel || !creatorFaceByKey(want);
        status.state = CreatorStatus::showing;
        status.text[0] = 0;
        if (own) {
            if (v.preview.valid()) remove(v.preview);
            v.previewKey = 0;
            if (v.playerHidden) { hide(v.player, false); ENTITY::FREEZE_ENTITY_POSITION(v.player, TRUE); v.playerHidden = false; }
        } else if (want == v.failedKey) {
            status.state = CreatorStatus::failed;  // the person shown before stays on screen
            std::snprintf(status.text, sizeof(status.text), "This person isn't available in this game build");
        } else if (want != v.previewKey) {
            const Loaded l = loadModel(want, now);
            if (l == Loaded::waiting) {
                status.state = CreatorStatus::loading;
            } else {
                // The player steps out of sight (and out of the way) before the person is made on the spot.
                const bool wasHidden = v.playerHidden;
                if (l == Loaded::ready && !v.playerHidden) { hide(v.player, true); v.playerHidden = true; }
                Ped np = l == Loaded::ready ? makePed(want, v.at, creatorNativeHeading(v.facing + float(c.turn))) : Ped{};
                load = {};
                if (!np.valid() && !wasHidden && v.playerHidden) {
                    hide(v.player, false);
                    ENTITY::FREEZE_ENTITY_POSITION(v.player, TRUE);
                    v.playerHidden = false;
                }
                if (!np.valid()) {
                    status.state = CreatorStatus::failed;
                    std::snprintf(status.text, sizeof(status.text), "This person isn't available in this game build");
                    v.failedKey = want;  // not tried again until the choice changes
                    char line[120];
                    std::snprintf(line, sizeof(line), "SixM creator: %016llX could not be made (not a ped here, or it did not stream)",
                                  (unsigned long long)want);
                    logLine(line);
                } else {
                    remove(v.preview);
                    ENTITY::SET_ENTITY_COORDS_NO_OFFSET(np, v.at, FALSE, FALSE, FALSE, -1.f);
                    ENTITY::FREEZE_ENTITY_POSITION(np, TRUE);
                    PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(np, TRUE);
                    v.preview = np;
                    v.previewKey = want;
                    v.turned = {};
                    v.previewShowUntil = now + 2000;
                }
            }
        }
        const Ped shown = v.preview.valid() && v.previewKey == want ? v.preview : (own ? v.player : Ped{});
        if (shown.valid() && (shown != v.turned || c.turn != v.turn)) {
            ENTITY::SET_ENTITY_HEADING(shown, creatorNativeHeading(v.facing + float(c.turn)));
            v.turned = shown;
            v.turn = c.turn;
        }
        if (v.preview.valid() && now < v.previewShowUntil) ENTITY::SET_ENTITY_VISIBLE(v.preview, TRUE);
        // The player stays out of sight while a preview person stands in for them (0.2.42 in-game fix: both were drawn
        // at the same spot). Kept every frame: the game, or anything that shows the player again, does not win.
        if (v.playerHidden && exists(v.player)) {
            ENTITY::SET_ENTITY_VISIBLE(v.player, FALSE);
            ENTITY::SET_ENTITY_COLLISION(v.player, FALSE, FALSE, FALSE);
        }
        v.shown = shown;
        v.shape.fat = c.fat;
        v.shape.muscle = c.muscle;
        v.shape.d = c.detail;
        v.outfit = c.outfit;
        v.control = c;
        shoot(c, now);
        idle(shown, c.idle != 0, now);
        status.shown = shown.valid() ? (shown == v.player ? v.playerModel : v.previewKey) : 0;
        if (v.camMade) {
            const BOOL on = vh::invoke<BOOL>(kIsCamRendering, v.cam);
            status.cameraRendering = returned() && on ? 1 : 0;
        }
    }
    void save(const CreatorControl &c, const PresentationRecord *rec, ULONGLONG now) {
        status.savedSerial = c.actionSerial;
        status.saveOk = 0;
        if (c.welcome) {  // a first look: the welcome card and the first steps once the creator closes
            welcomeAt = now;
            std::snprintf(welcomeName, sizeof welcomeName, "%.*s", int(sizeof c.welcomeName), c.welcomeName);
        }
        const uint64_t want = c.preview;
        hold.fat = c.fat;
        hold.muscle = c.muscle;
        hold.d = c.detail;
        holdOutfit = c.outfit;
        holdPieces = c.pieces;
        if (want == v.playerModel || !creatorFaceByKey(want)) {
            status.saveOk = 1;
            holdUntil = now + 15000;  // the body shape saved with it stays on until the server's online.look
            holdRevision = rec ? rec->lookRevision : 0;
            holdModel = v.playerModel;
            endVisit(false, "saved: the player already is this person");
            return;
        }
        if (!v.preview.valid() || v.previewKey != want) {
            std::snprintf(status.text, sizeof(status.text), "The person was still loading: your look goes on in a moment");
            endVisit(false, "saved while the person was loading");
            return;
        }
        stopIdle();  // the person becomes the player standing still, not in the middle of a scenario
        Ped np = v.preview;
        v.preview = {};
        ENTITY::FREEZE_ENTITY_POSITION(np, FALSE);
        PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(np, FALSE);
        const float heading = creatorNativeHeading(v.facing + float(c.turn));  // radians, as becomeBody sets it
        if (!becomeBody(np, v.at, heading, "saved in the creator")) {
            remove(np);
            std::snprintf(status.text, sizeof(status.text), "The game did not let you become this person");
            endVisit(false, "save failed: control did not move");
            return;
        }
        status.saveOk = 1;
        holdUntil = now + 15000;
        holdRevision = rec ? rec->lookRevision : 0;
        holdModel = want;
        endVisit(true, "saved");
    }

    // ---- what the creator draws (0.2.42) -------------------------------------------------------------------------------
    ULONGLONG welcomeAt{};
    char welcomeName[48]{};
    // A dark shade behind the menu's panel (left), fading out towards the person, as the reference creator has.
    static void shade() {
        constexpr int strips = 24;
        for (int i = 0; i < strips; ++i) {
            const float k = float(i) / strips;
            drawRect(0.42f * k, 0.f, 0.42f / strips + 0.001f, 1.f, unsigned(150 * (1.f - k) * (1.f - k)));
        }
    }
    // The intro's title card: the place, square and bold, a pink bar under it; "Enter: skip" in the corner.
    void introCard(ULONGLONG now) const {
        const float t = float(now - v.introStart);
        const float a = t < 600 ? t / 600 : t > creatorIntroMs - 800 ? (creatorIntroMs - t) / 800 : 1.f;
        boxes::creatorIntro(t < 6200 ? "SixM Online" : "Your story starts here", a);
    }
    // After a first save: the welcome card (6 s), then the first steps box (15 s).
    void welcome(ULONGLONG now) {
        if (!welcomeAt) return;
        const float t = float(now - welcomeAt);
        if (t > 22000) { welcomeAt = 0; return; }
        if (t < 7000) {
            const float a = t < 500 ? t / 500 : t > 6000 ? (7000 - t) / 1000 : 1.f;
            int h = CLOCK::GET_CLOCK_HOURS(), m = CLOCK::GET_CLOCK_MINUTES();
            char clock[16];
            std::snprintf(clock, sizeof clock, "%02d:%02d", std::clamp(h, 0, 23), std::clamp(m, 0, 59));
            char line[112];
            std::snprintf(line, sizeof line, "%s%s   |   %s", welcomeName[0] ? "You made it, " : "You made it", welcomeName, clock);
            boxes::creatorWelcome(line, a);
            return;
        }
        if (t > 7500) {
            const float a = t < 8000 ? (t - 7500) / 500 : t > 21000 ? (22000 - t) / 1000 : 1.f;
            boxes::creatorFirstSteps(a);
        }
    }

    ULONGLONG idleNext{};

public:
    void update(const CharacterCapture &capture, const PresentationRecord *rec, bool spawnBusy) {
        const auto pid = GetCurrentProcessId();
        const ULONGLONG now = GetTickCount64();
        if (!channelsTried) {
            channelsTried = true;
            channelsOpen = controlChannel.open(pid, true) && statusChannel.open(pid, true);
            if (!channelsOpen) logLine("SixM creator: the menu's creator records could not be opened; creator mode is off");
        }
        CreatorControl c{};
        const bool haveControl = channelsOpen && controlChannel.transfer(c, false) && c.version == CreatorControl::currentVersion && c.pid == pid &&
                                 creatorFresh(c.stamp, now, 2500);
        // A creator body made a moment ago: the game can hide a fresh ped once. Never while the creator hides the player
        // behind a preview person (before 0.2.42's fix this shared the preview's timer and showed the player again).
        if (body.valid() && now < showUntil && me() == body && !(visiting && v.playerHidden)) ENTITY::SET_ENTITY_VISIBLE(body, TRUE);
        // The cards and the shade are drawn by frame(), every game frame: update() runs on the observation tick
        // (20 Hz while paired), and ViceHook's overlay keeps only what was drawn in the frame it shows (0.2.42 test:
        // drawn from here they flashed on one frame in three).
        // With the creator closed the rest (about 10 natives: blocker, look check, body report) runs at 5 Hz, not every
        // frame (audit 2026-12-15). A visit, or a menu asking to open one, is handled every frame.
        if (!visiting && !(haveControl && c.open) && now < idleNext) return;
        idleNext = now + 200;
        const char *why = blocker(capture, rec, spawnBusy, now);
        status.worldReady = why ? 0 : 1;
        if (visiting) {
            const bool sameVisit = haveControl && c.visit == v.id;
            if (sameVisit && c.action == CreatorControl::save && c.actionSerial && c.actionSerial != handledSerial) {
                handledSerial = c.actionSerial;
                save(c, rec, now);
            } else if (!sameVisit || !c.open) {
                endVisit(false, sameVisit ? "cancelled" : "the menu closed");
            } else if (!rec || !capture.available) {
                endVisit(false, "the session or the character went away");
            } else {
                stepVisit(c, now);
            }
        } else if (haveControl && c.open && c.visit && c.visit != lastVisit) {
            if (why) {
                lastVisit = c.visit;  // refused once per opening; the menu says why
                status = CreatorStatus{};
                status.visit = c.visit;
                status.state = CreatorStatus::failed;
                std::snprintf(status.text, sizeof(status.text), "Can't open the creator now: %s", why);
            } else {
                status = CreatorStatus{};
                status.visit = c.visit;
                startVisit(c);
                stepVisit(c, now);
            }
        }
        if (!visiting) {
            if (haveControl && c.action == CreatorControl::save && c.actionSerial && c.actionSerial != handledSerial)
                handledSerial = c.actionSerial;  // a save for a visit that never opened here
            applyLook(capture, rec, spawnBusy, now);
            keepPersonality(now);
        }
        status.version = 1;
        status.pid = pid;
        status.intro = visiting && v.introStart ? 1u : 0u;
        status.stamp = now;
        status.worldReady = why ? 0 : 1;
        status.body = modelOf(me());
        if (!visiting && status.state != CreatorStatus::failed) status.state = CreatorStatus::off;
        status.text[sizeof(status.text) - 1] = 0;
        {  // the face shape's state (face_shape.hpp), for the menu's Face Shape rows
            const auto &fs = face_shape::state();
            status.face = fs.on > 0 ? 1 : fs.on < 0 ? -1 : 0;
            std::snprintf(status.faceWhy, sizeof status.faceWhy, "%s", fs.on < 0 ? fs.why : "");
        }
        if (channelsOpen) statusChannel.transfer(status, true);
    }
    /// Every game frame (the callback's inner loop): the creator's camera glides and the player stays hidden behind
    /// a preview person frame by frame, and the intro card, the panel's shade, the welcome card and the first steps
    /// box are drawn. Returns true while any of them is on screen (the loop then runs every frame, never idling).
    bool frame() {
        const ULONGLONG now = GetTickCount64();
        if (visiting) {
            shoot(v.control, now);  // the camera at the game's frame rate, not the 20 Hz tick (stutter)
            if (v.playerHidden && exists(v.player)) ENTITY::SET_ENTITY_VISIBLE(v.player, FALSE);
            if (v.introStart) introCard(now);
            else shade();
        }
        welcome(now);
        return visiting || welcomeAt != 0;
    }
    bool active() const { return visiting; }
    /// Leaving SixM Online (leave_host.inl, step body; audit #20). applyLook's own restore needed the capture, which never
    /// comes back after a kick or a crash, so the player stayed in the SixM body and the story character stayed hidden,
    /// frozen, invincible and without collision. This needs only the player ped (the leave routine checks alive, on foot,
    /// no cutscene first): an open creator visit is closed, the story character comes back where the player stands
    /// (restoreStory: _CHANGE_PLAYER_PED, the SixM body deleted, the story character shown, unfrozen, with collision and
    /// damageable), a SixM body the player is no longer in is deleted, and a story character still hidden while the
    /// player is someone else (the game switched character) is shown again. gaveUp: the story character is gone (the
    /// player keeps the SixM body) or control would not move three times.
    leave::Outcome leaveBody() {
        if (visiting) endVisit(false, "left SixM Online");
        holdUntil = 0;
        load = {};
        doneRevision = 0;
        hadLook = false;
        const Ped cur = me();
        if (!cur.valid()) return leave::Outcome::wait;
        if (body.valid() && body != cur) {  // a SixM body the game took the player out of: not left standing about
            remove(body);
            logLine("SixM leave: body: a SixM body the player was no longer in deleted");
        }
        if (body.valid() && cur == body) {
            if (!exists(original)) {
                logLine("SixM leave: body: the story character is gone (the game deleted it); the player keeps the SixM body");
                storyGoneSaid = true;
                return leave::Outcome::gaveUp;
            }
            if (!restoreStory("left SixM Online")) {
                if (++leaveTries < 3) return leave::Outcome::wait;
                leaveTries = 0;
                logLine("SixM leave: body: control would not move back to the story character (3 tries); the player keeps the SixM body");
                return leave::Outcome::gaveUp;
            }
            leaveTries = 0;
            personalityKeeper.reset();
            restored = original;  // for the wallet step
            original = {};        // nothing hidden any more: a later leave has nothing to do here
            logLine("SixM leave: body: the story character is back (shown, unfrozen, with collision, damageable)");
            return leave::Outcome::done;
        }
        leaveTries = 0;
        if (exists(original) && original != cur) {  // hidden for a SixM body, and the player is now someone else
            hide(original, false);
            original = {};  // the game's again: not touched by a later leave
            logLine("SixM leave: body: the story character SixM hid is shown again (the player is another character now)");
        }
        return leave::Outcome::done;
    }
    /// The story character SixM keeps while the player is in a SixM body, or the one the last leave gave back (invalid
    /// when never).
    Ped storyCharacter() const { return original.valid() ? original : restored; }
    /// The story character while SixM keeps it hidden behind a SixM body (story_partner_host.inl); invalid otherwise.
    Ped hiddenStory() const { return body.valid() ? original : Ped{}; }
    /// The body step has something to do: a creator visit, a SixM body, or a story character SixM hid that is not the
    /// player (audit review: otherwise the step would wait for a free player for nothing, holding the saves).
    bool leaveNeeded() const { return visiting || body.valid() || (original.valid() && original != me()); }
    /// The body SixM made for the player's look and the story character kept hidden (wallet_seed.hpp). False when the player
    /// has no SixM body.
    bool madeBody(Ped &made, Ped &story) const {
        if (!body.valid()) return false;
        made = body;
        story = original;
        return true;
    }
    /// Body shape (body_host.inl): while a visit is open, the person on screen and the values the sliders set.
    bool previewBody(Ped &p, look::Shape &shape) const {
        if (!visiting || !v.shown.valid()) return false;
        p = v.shown;
        shape = v.shape;
        return true;
    }
    /// Outfits (outfit_host.inl): while a visit is open, the person on screen and the Outfit row's choice.
    bool previewOutfit(Ped &p, uint32_t &outfit) const {
        if (!visiting || !v.shown.valid()) return false;
        p = v.shown;
        outfit = v.outfit;
        return true;
    }
    /// Whether the saved look still has to go on (teleport_curtain.hpp keeps the screen dark meanwhile). A look that failed
    /// once, was refused or belongs to an open creator is not waited for.
    bool lookPending(const PresentationRecord &rec) const {
        if (visiting || holdUntil || failures || !rec.lookRevision) return false;
        const uint64_t want = rec.lookModel;
        if (want && !creatorFaceByKey(want)) return false;
        const Ped cur = me();
        if (want ? modelOf(cur) == want : (!body.valid() || cur != body)) return false;
        return doneRevision != rec.lookRevision || (hadLook && want);
    }
    /// After a Save, until the server's online.look for it arrives: the person and the outfit saved with it.
    bool savedOutfit(uint64_t &model, uint32_t &outfit) const {
        if (!holdUntil || GetTickCount64() >= holdUntil) return false;
        model = holdModel;
        outfit = holdOutfit;
        return true;
    }
    /// Pieces (piece_host.inl): while a visit is open, the person on screen and the pieces the menu shows on them.
    bool previewPieces(Ped &p, look::Pieces &pieces) const {
        if (!visiting || !v.shown.valid()) return false;
        p = v.shown;
        pieces = v.control.pieces;
        return true;
    }
    /// After a Save, until the server's online.look for it arrives: the pieces saved with it.
    bool savedPieces(look::Pieces &pieces) const {
        if (!holdUntil || GetTickCount64() >= holdUntil) return false;
        pieces = holdPieces;
        return true;
    }
    /// After a Save, until the server's online.look for it arrives: the body shape saved with it.
    bool savedBody(look::Shape &shape) const {
        if (!holdUntil || GetTickCount64() >= holdUntil) return false;
        shape = hold;
        return true;
    }
};
