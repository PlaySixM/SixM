// Leaving SixM Online, the game side (0.2.43 leave fix, audit #20-#27). Included by vicehook_callback.cpp on the ViceHook
// script fiber, after every host it calls. The plan, its order and why: leave_plan.hpp.
//
// Once a tick, right after the presenter decided whether the presentation is live:
//   * while live: the story character's own cash is read once (StoryCash), before any host can write the wallet;
//   * on the tick it stops being live (Leave, a kick, the client killed, the server or network gone, the story menu):
//     the routine starts and the story's saves are held (holdSaves, LivePause's "saves" group when it is on) until
//     every step is done or has given up; the log says whether they really are (the group is opt-in: r3 review fix 4);
//   * each tick it runs every step whose turn it is and whose moment has come (Plan::next), each step's host doing
//     nothing where nothing is left to undo. Evidence in ViceHook.log: "SixM leave: ...".
// It needs the capture for nothing: only PLAYER_PED_ID and, for the body and the interior, a player who is alive, on
// foot and in no cutscene.
class LeaveHost {
    static constexpr uint64_t kCutscenePlaying = 0x5729033625EDA6F2ull;  // IS_CUTSCENE_PLAYING
    leave::Plan plan_;
    ULONGLONG nextCash_{};
    bool live_{}, walletStuck_{};
    quit::Hold holds_{};

    static uint64_t pedKey(const Ped &p) { return p.valid() ? ((p.a ^ (p.b * 0x9E3779B97F4A7C15ull)) | 1) : 0; }
    static bool yes(BOOL v) { return (uint32_t(v) & 0xFF) != 0; }

    static leave::Moment moment(Ped &ped, ULONGLONG now) {
        leave::Moment m{};
        m.now = now;
        ped = PLAYER::PLAYER_PED_ID();
        m.ped = returned() && ped.valid() && ENTITY::DOES_ENTITY_EXIST(ped) && returned();
        if (!m.ped) { ped = {}; return m; }
        const BOOL dead = ENTITY::IS_ENTITY_DEAD(ped);
        m.alive = returned() && !yes(dead);
        const BOOL inVehicle = PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE);
        m.onFoot = returned() && !yes(inVehicle);
        const BOOL cutscene = vh::invoke<BOOL>(kCutscenePlaying);
        m.cutscene = !returned() || yes(cutscene);
        m.weaponsBack = menuWeaponsBack();
        return m;
    }

    /// The story character's own cash, once a session is live: on the story character only (never a SixM body), before
    /// SixM writes the wallet (StoryCash ignores a reading after the first write).
    void readStoryCash(const CharacterCapture &capture, const CreatorHost &creator, ULONGLONG now) {
        // In the world only (a loading screen's inventory may not be the character's yet).
        if (!capture.available || storyCash.settled() || now < nextCash_) return;  // a known $0 is still watched (r3 #9)
        nextCash_ = now + 250;
        const Ped ped = PLAYER::PLAYER_PED_ID();
        if (!returned() || !ped.valid()) return;
        Ped made{}, story{};
        const bool onMade = creator.madeBody(made, story) && made == ped;
        int64_t cash = -1;
        if (!native_cash::read(getGameBase(), &cash)) return;
        const bool knew = storyCash.known();
        const int64_t was = storyCash.cash();
        storyCash.observe(!onMade, cash, pedKey(ped), now);
        if (storyCash.known() && (!knew || storyCash.cash() != was)) {
            char line[140];
            std::snprintf(line, sizeof line, "SixM leave: the story character's own cash at the join: $%lld%s", (long long)storyCash.cash(),
                          knew ? " (read again: the inventory came late)" : "");
            logLine(line);
        }
    }

    leave::Outcome walletStep(const Ped &ped, CreatorHost &creator, WalletHost &w, ULONGLONG now) {
        if (!storyCash.pending()) {  // SixM wrote no wallet this session: nothing to put back, and nothing kept for later
            storyCash.done();
            return leave::Outcome::done;
        }
        Ped made{}, story{};
        const bool creatorKnows = (creator.madeBody(made, story) && (ped == made || ped == story)) ||
                                  (creator.storyCharacter().valid() && ped == creator.storyCharacter());
        if (!storyCash.owns(pedKey(ped), creatorKnows)) {
            // A story save loaded from the menu, or the other protagonist: that wallet is the game's own.
            logLine("SixM leave: wallet: the player is a character SixM did not know (a story save loaded?); its wallet is left alone");
            storyCash.done();
            return leave::Outcome::gaveUp;
        }
        const int64_t target = storyCash.target(w.mirrorRestore());  // 0: the story character's own $0 (r3 review fix 9)
        if (target < 0) {
            logLine("SixM leave: wallet: nothing known to put back (the story character's cash was not read before SixM wrote it)");
            storyCash.done();
            return leave::Outcome::gaveUp;
        }
        const auto o = w.leaveCash(target, now);
        if (o != leave::Outcome::wait) storyCash.done();
        if (o == leave::Outcome::gaveUp && !walletStuck_) {
            // SixM's money may still be in the wallet: no story save for the rest of this game run (the mirror's "stuck").
            walletStuck_ = true;
            logLine(liveSavesHeld() ? "SixM leave: wallet: SixM's cash could not be taken out; story saves stay held until the game restarts"
                                    : "SixM leave: wallet: SixM's cash could not be taken out; story saves are NOT held (the live pause "
                                      "\"saves\" group is off): a story save now keeps SixM's cash");
        }
        return o;
    }

  public:
    /// The story must not save yet (LivePause keeps its "saves" group on, when that group is used): while a session is
    /// live too (audit review: LivePause releases 5 s after the client's admission ends, which can come before the
    /// presentation goes; the group must still be on when the routine starts, else nothing could hold it), while the
    /// routine runs, and for the run after a wallet put-back that gave up.
    /// Steps of the routine are still to be done (a wallet that gave up is not: nothing more comes of waiting).
    bool restoring() const { return plan_.active(); }
    bool live() const { return live_; }
    /// What the player holds it up with (Leave and Quit Game says so).
    quit::Hold holds() const { return holds_; }
    bool holdSaves() const { return live_ || plan_.holdSaves() || walletStuck_; }

    /// `capture`: only for reading the story character's cash at the join; the restore never needs it.
    void update(const CharacterCapture &capture, NativePresenter &presenter, CreatorHost &creator, WalletHost &wallet, CombatHost &combat,
                RemoteReservations &remotes, NpcHost &npcs, TrafficHost &cars) {
        const ULONGLONG now = GetTickCount64();
        const bool live = presenter.liveRecord() != nullptr;
        // A new session: a story cash read for an earlier one that SixM never wrote over is not this session's.
        if (live && !live_ && !plan_.active()) storyCash.newSession();
        live_ = live;
        if (live) readStoryCash(capture, creator, now);
        switch (plan_.observe(live, now)) {
        case leave::Plan::Edge::began:
            // r3 review fix 4: the "saves" group is opt-in; say what really holds the story's saves.
            logLine(liveSavesHeld() ? "SixM leave: the SixM Online session ended: putting back what SixM changed (story saves held until done)"
                                    : "SixM leave: the SixM Online session ended: putting back what SixM changed (story saves not held: "
                                      "the live pause \"saves\" group is off)");
            break;
        case leave::Plan::Edge::resumed:
            logLine("SixM leave: back in a session before the restore finished; what is left waits for the next leave");
            break;
        default: break;
        }
        holds_ = quit::Hold::none;
        if (!plan_.active()) return;
        // Nothing to do for the interior or the body: done at once, never waiting for a free player (audit review).
        // (Neither can be the last step: weapons comes after them.)
        if (plan_.outstanding(leave::Step::interior) && !presenter.leaveInteriorNeeded()) plan_.skip(leave::Step::interior, now);
        if (plan_.outstanding(leave::Step::body) && !plan_.outstanding(leave::Step::interior) && !creator.leaveNeeded())
            plan_.skip(leave::Step::body, now);
        Ped ped{};
        const leave::Moment m = moment(ped, now);
        holds_ = plan_.holds(m);
        for (unsigned guard = 0; guard < leave::stepCount; ++guard) {
            const leave::Step s = plan_.next(m);
            if (s == leave::Step::count) break;
            leave::Outcome o = leave::Outcome::done;
            switch (s) {
            case leave::Step::shield: o = presenter.leaveShield(ped); break;
            case leave::Step::options: o = presenter.leaveOptions(ped, creator.storyCharacter()); break;
            case leave::Step::combat: o = combat.leave(ped, now); break;
            case leave::Step::world: {
                const bool weather = remotes.leaveWeather();
                const bool traffic = !cars.strict() && cars.releaseExtras();
                o = weather && traffic && presenter.minimapWithGame() ? leave::Outcome::done : leave::Outcome::wait;
                break;
            }
            case leave::Step::entities: o = npcs.releaseAdopted() ? leave::Outcome::done : leave::Outcome::wait; break;
            case leave::Step::interior: o = presenter.leaveInterior(ped, now); break;
            case leave::Step::body:
                o = creator.leaveBody();
                if (o != leave::Outcome::wait && presenter.shieldWasOn()) {
                    // The character the player is now (the story character back) may have been shielded while it was the
                    // player: damageable again too.
                    const Ped cur = PLAYER::PLAYER_PED_ID();
                    if (returned() && cur.valid()) {
                        ENTITY::SET_ENTITY_INVINCIBLE(cur, FALSE);
                        ENTITY::SET_ENTITY_CAN_BE_DAMAGED(cur, TRUE);
                    }
                }
                if (o != leave::Outcome::wait) {  // the wallet step reads the character the player is now
                    const Ped cur = PLAYER::PLAYER_PED_ID();
                    if (returned() && cur.valid()) ped = cur;
                }
                break;
            case leave::Step::wallet: o = walletStep(ped, creator, wallet, now); break;
            case leave::Step::pocket: o = wallet.leavePocket(now); break;
            case leave::Step::weapons: break;
            case leave::Step::count: break;
            }
            if (o == leave::Outcome::gaveUp) {
                char line[96];
                std::snprintf(line, sizeof line, "SixM leave: step %s gave up (see the line before)", leave::name(s));
                logLine(line);
            }
            if (plan_.finish(s, o, now)) {
                presenter.shieldForgotten();
                char line[160];
                std::snprintf(line, sizeof line, "SixM leave: done in %.1f s: the game is the story's own again%s",
                              double(now - plan_.since()) / 1000.0, liveSavesHeld() ? "; story saves may resume" : "");
                logLine(line);
                return;
            }
        }
        if (plan_.report(now)) {
            const char *why = plan_.blocker(m);
            char line[200];
            std::snprintf(line, sizeof line, "SixM leave: waiting at step %s: %s (story saves %s)", leave::name(plan_.first()),
                          why ? why : "checking", liveSavesHeld() ? "held" : "not held: the live pause \"saves\" group is off");
            logLine(line);
        }
    }
};
