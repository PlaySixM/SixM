// The story partner on a server (0.2.49). Included by vicehook_callback.cpp, on the ViceHook script fiber.
//
// In free roam the other protagonist follows the player: walks along, talks, holds hands, draws a gun and shoots with
// them. On a server that is a person only this game has. It was worse on a SixM body: creator_host.inl keeps the story
// character hidden, frozen and without collision, and to the game that hidden body was the partner: an invisible person
// who talked and fired, with a save of either protagonist.
//
// While a session is live, once a second:
//   * the game's own switch "a partner is active" (_IS_SWITCH_PARTNER_ACTIVE, the one its scripts ask before every use of
//     the partner) is off;
//   * the partner (_GET_PARTNER_PED) and the story character the creator hid are out of the group, without a task, deaf,
//     silent, unarmed, unseen, frozen and without collision.
// Nobody is deleted: single player needs them. settleMs after the session, everything read here goes back.
class StoryPartnerHost {
    static constexpr uint64_t kActive = 0x11826210DD9800F0ull;        // _IS_SWITCH_PARTNER_ACTIVE() -> BOOL
    static constexpr uint64_t kSetActive = 0x9A6A856B3A41D3ABull;     // _SET_IS_SWITCH_PARTNER_ACTIVE(BOOL)
    static constexpr uint64_t kPartner = 0xDA47D31E9BE29968ull;       // _GET_PARTNER_PED() -> Ped
    static constexpr uint64_t kBuddyRemove = 0x8453F121B238CB53ull;   // _BUDDY_REMOVE_PED(Ped, Ped)
    static constexpr ULONGLONG everyMs = 1000, settleMs = 5000;
    struct Kept { Ped ped{}; bool byCreator{}; unsigned times{}; };
    std::vector<Kept> kept_;
    ULONGLONG next_{}, goneSince_{};
    bool wasActive_{}, failed_{};

    static bool yes(BOOL v) { return (uint32_t(v) & 0xFF) != 0; }
    static bool there(const Ped &p) { return p.valid() && yes(ENTITY::DOES_ENTITY_EXIST(p)) && returned(); }
    void quiet(const Ped &p, const Ped &me, bool byCreator) {
        auto it = std::find_if(kept_.begin(), kept_.end(), [&](const Kept &k) { return k.ped == p; });
        const bool first = it == kept_.end();
        if (first) {
            // Before anything is changed: who it was and what it was doing, for the next report.
            const Vector3 a = ENTITY::GET_ENTITY_COORDS(p, FALSE), b = ENTITY::GET_ENTITY_COORDS(me, FALSE);
            const bool seen = yes(ENTITY::IS_ENTITY_VISIBLE(p));
            char line[220];
            std::snprintf(line, sizeof line, "SixM partner: %s %016llX, %.1f m away, %s: kept out of the session",
                          byCreator ? "the story character left behind" : "the story partner",
                          (unsigned long long)vh::invoke<uint64_t>(0x6DEF2C9A2589560Cull, p), std::hypot(a.x - b.x, a.y - b.y, a.z - b.z),
                          seen ? "seen" : "unseen");
            logLine(line);
            it = kept_.insert(kept_.end(), Kept{p, byCreator});
        }
        ++it->times;
        PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(p, TRUE);
        AUDIO::STOP_PED_SPEAKING(p, TRUE);
        PED::REMOVE_PED_FROM_GROUP(p);
        vh::invoke<void>(kBuddyRemove, me, p);
        TASK::CLEAR_PED_TASKS(p, FALSE, FALSE);
        WEAPON::SET_CURRENT_PED_WEAPON(p, WEAPON::_GET_DEFAULT_UNARMED_WEAPON_HASH(p), TRUE, 0, FALSE, FALSE, 0);
        if (byCreator) return;  // hidden by creator_host.inl, which shows it again too
        ENTITY::SET_ENTITY_VISIBLE(p, FALSE);
        ENTITY::SET_ENTITY_COLLISION(p, FALSE, FALSE, FALSE);
        ENTITY::FREEZE_ENTITY_POSITION(p, TRUE);
        ENTITY::SET_ENTITY_INVINCIBLE(p, TRUE);
    }
    void giveBack() {
        for (const auto &k : kept_) {
            if (!there(k.ped)) continue;
            PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(k.ped, FALSE);
            AUDIO::STOP_PED_SPEAKING(k.ped, FALSE);
            if (k.byCreator) continue;
            ENTITY::FREEZE_ENTITY_POSITION(k.ped, FALSE);
            ENTITY::SET_ENTITY_COLLISION(k.ped, TRUE, TRUE, FALSE);
            ENTITY::SET_ENTITY_INVINCIBLE(k.ped, FALSE);
            ENTITY::SET_ENTITY_VISIBLE(k.ped, TRUE);
        }
        if (wasActive_) vh::invoke<void>(kSetActive, TRUE);
        if (!kept_.empty() || wasActive_) logLine("SixM partner: the story's partner is the game's own again");
        kept_.clear();
        wasActive_ = false;
    }

  public:
    /// `live`: a session is on. `story`: the character the creator keeps hidden (invalid when the player is it).
    void update(bool live, const CharacterCapture &capture, const Ped &story) {
        const auto now = GetTickCount64();
        if (!live) {
            if (kept_.empty() && !wasActive_) return;
            if (!goneSince_) goneSince_ = now;
            if (now - goneSince_ >= settleMs) giveBack();
            return;
        }
        goneSince_ = 0;
        if (failed_ || now < next_ || !capture.available) return;
        next_ = now + everyMs;
        const Ped me = PLAYER::PLAYER_PED_ID();
        if (!returned() || !me.valid() || me != capture.last) return;
        const bool active = yes(vh::invoke<BOOL>(kActive));
        if (!returned()) {
            failed_ = true;
            logLine("SixM partner: _IS_SWITCH_PARTNER_ACTIVE did not return; the story's partner is left alone");
            return;
        }
        if (active) {
            const Ped partner = vh::invoke<Ped>(kPartner);
            if (returned() && partner != me && partner != story && there(partner)) quiet(partner, me, false);
            if (!wasActive_) logLine("SixM partner: the game had a partner active; off while the session is on");
            wasActive_ = true;
            vh::invoke<void>(kSetActive, FALSE);
        }
        // The player chose the story character's own look again: it is the player now, not somebody to keep quiet.
        for (auto it = kept_.begin(); it != kept_.end();) {
            if (it->ped != me) { ++it; continue; }
            PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(me, FALSE);
            AUDIO::STOP_PED_SPEAKING(me, FALSE);
            if (!it->byCreator) {  // the game made the hidden partner the player: they must be able to move and be seen
                ENTITY::FREEZE_ENTITY_POSITION(me, FALSE);
                ENTITY::SET_ENTITY_COLLISION(me, TRUE, TRUE, FALSE);
                ENTITY::SET_ENTITY_INVINCIBLE(me, FALSE);
                ENTITY::SET_ENTITY_VISIBLE(me, TRUE);
                logLine("SixM partner: the story's partner is the player now; free and seen again");
            }
            it = kept_.erase(it);
        }
        // The game can task them again (a script that was already running): each pass says it once more.
        for (std::size_t i = 0; i < kept_.size(); ++i)
            if (kept_[i].ped != me && !kept_[i].byCreator && there(kept_[i].ped)) quiet(Ped(kept_[i].ped), me, false);
        if (story != me && there(story)) quiet(story, me, true);
    }
};

// Focus, the slow motion ability (both sticks, Caps Lock), on a server (0.2.49). Time runs on for everybody there
// (live_pause.hpp), so it only darkened the player's own picture, and with some graphics settings the picture broke into
// green and yellow blocks for 7 s. It does not start on a server; one already running ends.
class FocusBlock {
    ULONGLONG next_{};
    bool failed_{}, said_{};
  public:
    /// Every game frame while a session is on.
    void frame(const Ped &me, ULONGLONG now) {
        for (const auto key : {anim::joaat("INPUT_SPECIAL_ABILITY"), anim::joaat("INPUT_SPECIAL_ABILITY_ACTION"), anim::joaat("INPUT_SPECIAL_ABILITY_PC")})
            PAD::DISABLE_CONTROL_ACTION(0, Hash(key), TRUE);
        if (failed_ || now < next_) return;
        next_ = now + 100;
        for (int slot = 0; slot < 2; ++slot) {
            const BOOL on = PLAYER::IS_SPECIAL_ABILITY_ACTIVE(me, slot);
            if (!returned()) { failed_ = true; return; }
            if (!(uint32_t(on) & 0xFF)) continue;
            PLAYER::_SPECIAL_ABILITY_SET_DISABLED(me, slot, TRUE);
            if (!said_) logLine("SixM focus: slow motion is off on a server; ended");
            said_ = true;
        }
    }
};

// Empty hands on joining and after a respawn (0.2.49, 2026-12-28). A story save made with a gun drawn, or the server's pistol landing in
// the hand, put the player into the street armed, and the people around ran or shot. For settleMs after the
// player first stands in the world what they hold is put away (not taken); their own choice of a weapon ends it at once.
class EmptyHands {
    static constexpr uint64_t kCurrentWeapon = 0x465FE2ABC5781BB4ull;  // GET_CURRENT_PED_WEAPON(ped, Hash*, int, BOOL)
    static constexpr ULONGLONG settleMs = 45000, everyMs = 250;  // the server's pistol came 14 s after the first moment in the world (2026-12-28)
    ULONGLONG until_{}, next_{};
    bool wasLive_{}, armed_{}, chose_{};
    Ped body_{};
  public:
    /// Every game frame, so a short tap counts: the player picked, aimed or fired a weapon. The number keys, next and previous weapon and
    /// the vehicle's weapons are inputs of their own (release audit, 2026-12-30: only the wheel, aim and attack counted).
    void frame() {
        if (!armed_ || chose_) return;
        static const std::array<Hash, 29> picks = [] {
            std::array<Hash, 29> out{};
            std::size_t n = 0;
            for (const char *name : {"INPUT_SELECT_WEAPON", "INPUT_AIM", "INPUT_ATTACK", "INPUT_ACCURATE_AIM", "INPUT_DRAW_WEAPON", "INPUT_TOGGLE_HOLSTER",
                                     "INPUT_QUICK_SWAP_WEAPON", "INPUT_NEXT_WEAPON", "INPUT_PREV_WEAPON", "INPUT_SELECT_NEXT_WEAPON", "INPUT_SELECT_PREV_WEAPON",
                                     "INPUT_SELECT_WEAPON_UNARMED", "INPUT_SELECT_WEAPON_MELEE", "INPUT_SELECT_WEAPON_HANDGUN", "INPUT_SELECT_WEAPON_SHOTGUN",
                                     "INPUT_SELECT_WEAPON_SMG", "INPUT_SELECT_WEAPON_AUTO_RIFLE", "INPUT_SELECT_WEAPON_SNIPER", "INPUT_SELECT_WEAPON_HEAVY",
                                     "INPUT_SELECT_WEAPON_SPECIAL", "INPUT_VEH_AIM", "INPUT_VEH_ATTACK", "INPUT_VEH_CAR_AIM", "INPUT_VEH_CAR_ATTACK",
                                     "INPUT_VEH_PASSENGER_AIM", "INPUT_VEH_PASSENGER_ATTACK", "INPUT_VEH_SELECT_NEXT_WEAPON", "INPUT_VEH_SELECT_PREV_WEAPON",
                                     "INPUT_VEH_TOGGLE_HOLSTER"})
                out[n++] = Hash(anim::joaat(name));
            return out;
        }();
        for (const Hash key : picks)
            if ((uint32_t(PAD::IS_CONTROL_PRESSED(0, key)) & 0xFF) != 0) { chose_ = true; return; }
    }
    /// `standing`: the player is in the world, placed, alive and free.
    void update(bool live, bool dead, bool standing, const Ped &me, ULONGLONG now) {
        // Joining, dying, and another character: the game puts a weapon the new body is given straight into its hand.
        if (live && (!wasLive_ || dead || (standing && !(me == body_)))) armed_ = true, chose_ = false, until_ = 0;
        if (standing) body_ = me;
        wasLive_ = live;
        if (!live || !armed_ || dead || !standing) return;
        if (!until_) until_ = now + settleMs;
        if (now >= until_ || chose_) {
            armed_ = false;
            return;
        }
        if (now < next_) return;
        next_ = now + everyMs;
        alignas(16) uint64_t held[2]{};
        vh::invoke<uint64_t>(kCurrentWeapon, me, held, 0, FALSE);
        const Hash fists = WEAPON::_GET_DEFAULT_UNARMED_WEAPON_HASH(me);
        if (!returned() || !fists || !uint32_t(held[0]) || uint32_t(held[0]) == uint32_t(fists)) return;
        WEAPON::SET_CURRENT_PED_WEAPON(me, fists, TRUE, 0, FALSE, FALSE, 0);
        char line[96];
        std::snprintf(line, sizeof line, "SixM join: put %08X away; nobody picked it", unsigned(uint32_t(held[0])));
        logLine(line);
    }
};
