// Shared world v1 (feature/shared-world-v1): crew dispatch, the game side. Included by vicehook_callback.cpp after robbery_host.inl; the rules are npc_fight_roles.hpp's
// dispatch::Episode (tested headless). Reads the crew view the client put in SixMNpcCombatV1 (NpcHost holds the
// channel) from the server's notice police.crew {crew, stars, dispatch_off}.
//
// Every 500 ms while the local player is wanted and the server named a crew:
//   * once per wanted episode, each crew member's copy (another player's replica ped here) joins the local incident:
//     VI_RAISE_PLAYER_WANTED_LEVEL on the copy (DISPATCH.md probe 3), else a crime report naming it
//     (_QUEUE_LAW_REPORT_CRIME crime_robbery): the game's own police and radio then speak of several suspects ("two of
//     'em", "multiple suspects"). IN-GAME CHECK: probes 1-3 (the incident ids, the plural lines);
//   * the guard rail of section 5 (0.2.43 final review #9): the local player's own stars are read before each crew
//     native (these two and the description report), right after it and on every frame for StarGuard::watchMs; a
//     change is undone at once before CombatHost reads the stars for the client, and every crew native is off for the
//     rest of the session ("SixM dispatch: guard rail"). r3 review fix 6: VI_RAISE_PLAYER_WANTED_LEVEL (0x88C97E5E37D82C5F,
//     (ped, level), applied at once; CombatHost gives the server's shared level with it) only raises, so stars a crew
//     native raised were never lowered: CLEAR_PLAYER_WANTED_LEVEL (0x6D738559B1B46693, the player's ped: the server's
//     clear and Never Wanted use it) first, then the raise to the saved level (dispatch::restoreStars). Off in the Online preset ([population.police] crew_dispatch =
//     false) until the DISPATCH.md probes pass;
//   * one description report per crew member, 10 s apart (_QUEUE_LAW_REPORT_PED, probe 2). IN-GAME CHECK;
//   * dispatch_off (the server's police serve this player): the game's own units must not double up with SixM's police.
//     0.2.43 merge: CombatHost::dispatchOff is the one switch (it also puts the dispatch back on when the server's
//     police stop serving); it reads the same notice (NpcHost::crewDispatchOff, dispatch::serverPoliceServe). Here
//     only a log line per incident. IN-GAME CHECK: probe 5.
// A native that does not return switches its part off for the session and logs it. Evidence: "SixM dispatch: ...".
class DispatchHost {
    // GET_PLAYER_WANTED_LEVEL takes the player's PED on this build (combat_host.inl's 0.2.43 fix, VISE "Takes Ped"); this
    // host passed the player index (final review: every read was 0, so no crew member ever joined).
    static constexpr uint64_t kGetWanted = 0xF6740262543ACD06ull;       // GET_PLAYER_WANTED_LEVEL(Ped)
    static constexpr uint64_t kIncidentForPed = 0xC6083B9EAAA46238ull;  // _GET_WANTED_INCIDENT_FOR_PED(ped, 0, bool) -> int
    static constexpr uint64_t kRaiseWanted = 0x88C97E5E37D82C5Full;     // VI_RAISE_PLAYER_WANTED_LEVEL(ped, level)
    static constexpr uint64_t kClearWanted = 0x6D738559B1B46693ull;     // CLEAR_PLAYER_WANTED_LEVEL(ped)
    static constexpr uint64_t kReportCrime = 0xE97A422A2EF46064ull;     // _QUEUE_LAW_REPORT_CRIME(crime hash, ped)
    static constexpr uint64_t kReportPed = 0x30378601D0006082ull;       // _QUEUE_LAW_REPORT_PED(ped, bool)
    static constexpr uint32_t kCrimeRobbery = dispatch::joaat("crime_robbery");
    dispatch::Episode episode_{};
    dispatch::StarGuard guard_{};
    ULONGLONG next_{};
    bool wantedFailed_{}, incidentFailed_{}, raiseFailed_{}, crimeFailed_{}, reportFailed_{}, saidOn_{}, saidGuard_{}, saidGuardFailed_{};

    /// The local player's stars; -1 not read (the guard rail then does nothing, the episode ends).
    int stars(const Ped &me) {
        if (wantedFailed_ || !me.valid()) return -1;
        const int level = vh::invoke<int>(kGetWanted, me);
        if (!returned()) {
            wantedFailed_ = true;
            logLine("SixM dispatch: GET_PLAYER_WANTED_LEVEL did not return: crew dispatch is off this session");
            return -1;
        }
        return level;
    }
    std::int64_t incidentOf(const Ped &p) {
        if (incidentFailed_) return -1;
        const int id = vh::invoke<int>(kIncidentForPed, p, 0, FALSE);
        if (!returned()) {
            incidentFailed_ = true;
            logLine("SixM dispatch: _GET_WANTED_INCIDENT_FOR_PED did not return: incidents are not read this session");
            return -1;
        }
        return id;
    }

    /// The guard rail: the local stars put back when a crew native changed them (every frame while it watches).
    void guard(const Ped &me, ULONGLONG now) {
        if (!guard_.watching(now)) return;
        const int seen = stars(me);
        const int back = guard_.check(seen, now);
        if (back < 0) return;
        // r3 review fix 6: the raise alone cannot lower stars a crew native raised: clear first, then raise to `back`.
        const auto steps = dispatch::restoreStars(seen, back);
        bool sent = true;
        if (steps.clear) {
            vh::invoke<void>(kClearWanted, me);
            sent = returned();
        }
        if (steps.raiseTo > 0) {
            vh::invoke<void>(kRaiseWanted, me, steps.raiseTo);
            sent = sent && returned();
        }
        const int now2 = stars(me);
        raiseFailed_ = crimeFailed_ = reportFailed_ = true;  // they touched the local stars: never again this session
        char line[200];
        std::snprintf(line, sizeof line,
                      "SixM dispatch: guard rail: a crew native changed the local stars (%d); put back to %d (%s%s, now %d); "
                      "crew natives off this session",
                      seen, back, steps.clear ? "cleared, then raised: " : "raised: ", sent ? "sent" : "did not return", now2);
        if (!saidGuard_ || (now2 != back && !saidGuardFailed_)) logLine(line);  // at most twice a session
        saidGuardFailed_ = saidGuardFailed_ || (saidGuard_ && now2 != back);
        saidGuard_ = true;
    }

  public:
    template <class Remotes> void update(const CharacterCapture &capture, const Remotes &remotes) {
        const auto now = GetTickCount64();
        if (guard_.watching(now)) {
            const Ped me = PLAYER::PLAYER_PED_ID();
            if (returned() && me.valid()) guard(me, now);
        }
        if (now < next_) return;
        next_ = now + 500;
        const NpcCombatV1 *r = npcHost ? npcHost->combatRecord() : nullptr;
        if (!r || !(r->flags & NpcCombatV1::flagCrew) || !capture.available) return;
        if (!saidOn_) { saidOn_ = true; logLine("SixM dispatch: on (the server sends crew dispatch)"); }
        const Ped me = PLAYER::PLAYER_PED_ID();
        if (!returned() || !me.valid()) return;
        const int own = stars(me);
        const std::int64_t incident = own > 0 ? incidentOf(me) : -1;
        std::vector<std::uint64_t> crew(r->crew.begin(), r->crew.begin() + std::min<std::uint32_t>(r->crewCount, NpcCombatV1::crewCapacity));
        const auto plan = episode_.step(own, incident, crew, (r->flags & NpcCombatV1::flagDispatchOff) != 0, now);
        char line[200];
        for (const auto entity : plan.join) {
            const Ped copy = replicaPeds.resolve(remotes, entity, {me});
            if (!copy.valid()) continue;
            const char *how = "none";
            if (raiseFailed_ && crimeFailed_) continue;
            guard_.arm(own, now);
            if (!raiseFailed_) {
                vh::invoke<void>(kRaiseWanted, copy, std::max(1, own));
                if (returned()) how = "raise";
                else { raiseFailed_ = true; logLine("SixM dispatch: VI_RAISE_PLAYER_WANTED_LEVEL on a copy did not return"); }
            }
            if (!crimeFailed_) {
                vh::invoke<void>(kReportCrime, Hash(kCrimeRobbery), copy);
                if (returned()) how = how[0] == 'r' ? "raise+crime" : "crime";
                else { crimeFailed_ = true; logLine("SixM dispatch: _QUEUE_LAW_REPORT_CRIME did not return"); }
            }
            const int after = stars(me);
            std::snprintf(line, sizeof line, "SixM dispatch: crew member entity=%llu joined (%s) incident_me=%lld incident_them=%lld stars=%d->%d%s",
                          (unsigned long long)entity, how, (long long)incident, (long long)incidentOf(copy), own, after,
                          after != own ? " (the local stars changed: the guard rail puts them back)" : "");
            logLine(line);
            guard(me, now);  // at once, before the client reads the stars again
        }
        if (plan.report && !reportFailed_) {
            const Ped copy = replicaPeds.resolve(remotes, plan.report, {me});
            if (copy.valid()) {
                guard_.arm(own, now);
                vh::invoke<void>(kReportPed, copy, TRUE);
                if (!returned()) { reportFailed_ = true; logLine("SixM dispatch: _QUEUE_LAW_REPORT_PED did not return"); }
                else {
                    std::snprintf(line, sizeof line, "SixM dispatch: description report for crew member entity=%llu", (unsigned long long)plan.report);
                    logLine(line);
                }
                guard(me, now);
            }
        }
        if (plan.dispatchOff) {  // switched by CombatHost::dispatchOff (one switch, and back on when this ends)
            std::snprintf(line, sizeof line, "SixM dispatch: the server's police serve incident %lld (CombatHost switches the game's own dispatch off)",
                          (long long)incident);
            logLine(line);
        }
    }
};
