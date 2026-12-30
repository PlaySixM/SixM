// SixM Online combat, the game side (feature/combat). Included by vicehook_callback.cpp on the ViceHook script fiber,
// after CharacterCapture, RemoteReservations and NativePresenter.
//
// The server decides combat (server/combat.cpp). This module only observes the game and applies the server's word:
//   * Hits. Other players are host-owned replica peds in this game; a bullet or swing of the local player that lands
//     on one does nothing to that player's own game. A landed hit is recorded (CombatObservation) with the replica's
//     server entity and visibility generation, and the client reports it ("combat-hit"); the server checks it and
//     applies the damage, which the victim's game then shows through its health (NativeHealthDelivery). A hit counts
//     when, within a moment of a shot, either a bullet of the player's struck the area of a replica's body
//     (HAS_BULLET_IMPACTED_IN_AREA) or the replica the player aims at has been damaged by the player
//     (HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY, as Kerosene's bodyguards use it in game); one hit per shot. A swing counts
//     when a replica within reach was damaged by the player or lost health as its melee target; replicas take punches
//     on this game only while the player fights hand to hand (melee()). Nothing here sets a damage amount.
//   * Wanted level. The game's own level is published for the client ("wanted-observed"). The server's shared level
//     (PresentationRecord::wantedLevel) is given to the game once per change when it is higher; when the game then
//     loses the police, its report clears the shared stars on the server and they are not given back (audit 0.2.40
//     B2). A server clear takes the game's stars away unless the game has more than were cleared (a crime of its own
//     the server has not heard of).
//   * Death. A death the server decided (another player's hit) kills the local player once, so the game plays its own
//     death; the server then respawns the character and the client places it at the server's respawn point
//     (SharedSpawn far placement, which waits while the player is dead). A short card names the killer meanwhile.
//   * Regeneration. Where the server regenerates health and the game shows the server's health (gameHealth), the
//     game's own recharge is switched off, so health only rises when the server says so. Without gameHealth the
//     server's health never reaches the game, so the recharge stays on (audit 0.2.40 S1).
//   * NPC loot (0.2.42 hardening). The server credits a rise of the game's wallet only after a recent NPC kill of this
//     player's, so the record counts them (npcKills): twice a second the peds the game lists near the player
//     (GET_PED_NEARBY_PEDS) and the peds the player aimed at or fought in the last minute are looked at. A ped that is
//     down, human (no animals), not a player, not a replica and not SixM's own counts once, within kKillReach, when the
//     game names the player as its killer (_GET_PED_KILLER, else GET_PED_SOURCE_OF_DEATH); when neither names anyone,
//     when the game says the player damaged it, it was the player's target in the last minute, or (within kNearReach)
//     the player fought in the last 30 s.
//     0.2.42 fix (test 2026-12-16: npc_kills=0 after minutes of fist fights, one kill at 16.8 m): on this build a
//     killed NPC is often left at 6-10 health, neither ragdolled nor flagged dead (Kerosene's build table, downHealth
//     20), so IS_PED_DEAD_OR_DYING never saw it; and Kerosene found that native, called on every nearby ped, hangs the
//     game. "Down" is now Kerosene's isKilled: health at most kDownHealth with a max health above three times that, or
//     IS_ENTITY_DEAD. The kill natives are asked once a ped is down, never for the living. Native booleans are read from
//     their low byte (ViceHook's own reading: the rest of the cell is not part of the answer).
//     pedEpoch counts changes of the player's ped (a creator or appearance body, a story character switch or reload,
//     a revival): the server starts a new wallet baseline on each. Evidence: "SixM loot: ..." lines, and the scan's
//     counts in the 10 s "SixM combat:" line (scan_peds, down_seen).
//   * The loot float (0.2.42 fix, wallet_float.hpp): where the server credits loot (PresentationRecord::lootFloat), the
//     game's wallet is lowered to a small float once it has settled above kLowerAt, so a pickup always raises it (the
//     game caps pocket cash at $20,000, and a full wallet never rises). What is taken out is never credited.
class CombatHost {
    // GET_PLAYER_WANTED_LEVEL takes the player's PED on this build (VISE law-peds-world-1.0.2.1.md 1.5: "Takes Ped",
    // reads C4A+0x5F2C; ViceHook's native table: argument "e"; Kerosene's own reads pass the ped too). 0.2.43 fix (2026-12-18):
    // the
    // player index was passed, so every read was 0, the server never saw stars and never sent its police.
    static constexpr uint64_t kGetWanted = 0xF6740262543ACD06ull;          // GET_PLAYER_WANTED_LEVEL(Ped)
    static constexpr uint64_t kWantedIncident = 0xC6083B9EAAA46238ull;     // _GET_WANTED_INCIDENT_FOR_PED(Ped, slot, BOOL) -> id
    static constexpr uint64_t kDispatchCops = 0x7042B9CCAD69C9ECull;       // SET_DISPATCH_COPS_FOR_PLAYER(incident id, BOOL)
    bool saidWantedRead{}, dispatchChecked{}, dispatchNatives{}, dispatchWasOff{};
    int lastDispatchOff{-2};
    ULONGLONG nextDispatch{};
    RecordChannel<CombatObservation> channel;
    bool channelTried{}, channelOpen{};
    CombatObservation rec{};
    ULONGLONG nextPublish{}, nextWantedRead{}, nextRecharge{}, nextLog{};
    // Shots: each shot may produce one hit, for a short window after it.
    int pendingShots{};
    ULONGLONG shotWindowUntil{}, lastShot{};
    uint32_t weapon{};
    // The server's word, applied once per serial.
    uint32_t appliedWantedSerial{}, appliedDeathSerial{};
    ScriptedAnimNatives arrestAnim_;
    PoseHold<ScriptedAnimNatives> arrested_;  // hands up while the server's police arrest the player
    uint64_t arrestedUntil_{};
    bool raisePending{};
    bool rechargeOff{};
    // Evidence for the in-game check (logged every 10 s while anything happened).
    uint64_t shots{}, impactHits{}, damageHits{}, meleeHits{}, raised{}, cleared{}, kills{};

    // NPC loot: kills of NPCs by the local player and changes of the player's ped (see the header).
    static constexpr uint64_t kPedKiller = 0x1A1EA23ED253F291ull;   // _GET_PED_KILLER(Entity, Hash*) -> Entity (rage.tools: scripts compare it with PLAYER_PED_ID)
    static constexpr uint64_t kModelOf = 0x6DEF2C9A2589560Cull;     // GET_ENTITY_MODEL (64-bit key)
    static constexpr float kKillReach = 30.f;  // game metres: a kill the game names the player for counts this close
    static constexpr float kNearReach = 5.f;   // game metres: without any killer reading, a down NPC this close
    static constexpr int kDownHealth = 20;     // Kerosene's downHealth for build 1.0.2.1: killed peds are left at 6-10
    struct Watched { Ped ped{}; ULONGLONG at{}; };
    std::vector<Watched> judged;    // down peds already looked at (at: until when): each counts once
    std::vector<Watched> targets;   // peds the player aimed at or fought (not replicas), watched for their death for 60 s
    std::vector<Ped> scan;
    ULONGLONG nextKillScan{}, lastFightAt{}, nextDeadLog{}, nextWalletCheck{};
    Ped lastPlayerPed{};
    uint64_t lastModel{};
    bool lastPlayerDead{}, killerFailed{}, sourceFailed{}, nearbyFailed{}, scanLogged{};
    uint64_t killsByKiller{}, killsBySource{}, killsDamaged{}, killsTarget{}, killsNear{}, deadNotOurs{}, downSeen{};
    unsigned scanPeds{}, scanTargets{};
    int lastLowerFailure{-1};

    void noteTarget(const Entity &e, ULONGLONG now) {
        if (!e.valid()) return;
        for (auto &t : targets)
            if (t.ped == e) { t.at = now; return; }
        if (targets.size() >= 32) targets.erase(targets.begin());
        targets.push_back({e, now});
    }
    /// The player's ped or model changed, or it came back to life: a new epoch (the server starts a new wallet baseline).
    void trackPlayerPed(const Ped &ped, ULONGLONG now) {
        const uint64_t model = vh::invoke<uint64_t>(kModelOf, ped);
        const bool modelOk = returned() && model;
        const bool dead = ENTITY::IS_ENTITY_DEAD(ped) && returned();
        const char *why = nullptr;
        if (!(ped == lastPlayerPed)) why = "another ped";
        else if (modelOk && lastModel && model != lastModel) why = "another model";
        else if (lastPlayerDead && !dead) why = "revived";
        if (why && lastPlayerPed.valid()) {
            ++rec.pedEpoch;
            char line[128];
            std::snprintf(line, sizeof line, "SixM loot: player ped changed (%s), ped epoch %u", why, unsigned(rec.pedEpoch));
            logLine(line);
            publish(now, true);
        }
        lastPlayerPed = ped;
        if (modelOk) lastModel = model;
        lastPlayerDead = dead;
    }
    /// A native's boolean: its low byte (ViceHook reads booleans so; the rest of the cell is not part of the answer).
    static bool yes(BOOL v) { return (uint32_t(v) & 0xFF) != 0; }
    /// Down: Kerosene's isKilled for this build (health at most kDownHealth with a max above three times that), or
    /// flagged dead. -1: unknown (a native did not return).
    static int down(const Ped &p) {
        const int hp = ENTITY::GET_ENTITY_HEALTH(p);
        if (!returned()) return -1;
        if (hp <= kDownHealth) {
            const int max = ENTITY::GET_ENTITY_MAX_HEALTH(p, FALSE);
            if (returned() && max > kDownHealth * 3) return 1;
        }
        const BOOL dead = ENTITY::IS_ENTITY_DEAD(p);
        if (!returned()) return -1;
        return yes(dead) ? 1 : 0;
    }
    bool judgedNow(const Ped &p, ULONGLONG now) const {
        return std::any_of(judged.begin(), judged.end(), [&](const Watched &j) { return j.ped == p && now < j.at; });
    }
    /// Looked at: not again until `until` (counted or not for good: 10 min; undecided: a moment).
    void judge(const Ped &p, ULONGLONG until) {
        for (auto &j : judged)
            if (j.ped == p) { j.at = until; return; }
        if (judged.size() >= 256) judged.erase(judged.begin());
        judged.push_back({p, until});
    }
    /// Down NPCs near the player that it killed: npcKills. `me`: the player's ped (alive).
    template <class Remotes> void scanKills(const Remotes &remotes, const Ped &me, ULONGLONG now) {
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        if (!returned()) return;
        scan.clear();
        if (!nearbyFailed && !ReplicaPeds::nearbyPeds(me, scan)) {
            nearbyFailed = true;
            logLine("SixM loot: GET_PED_NEARBY_PEDS unavailable; only peds the player aimed at or fought are watched");
        }
        scanPeds = unsigned(scan.size());
        if (!scanLogged && !scan.empty()) {
            scanLogged = true;
            char line[128];
            std::snprintf(line, sizeof line, "SixM loot: first scan: the game lists %u peds near the player", scanPeds);
            logLine(line);
        }
        std::erase_if(targets, [&](const Watched &t) { return now - t.at > 60000; });
        scanTargets = unsigned(targets.size());
        for (const auto &t : targets)
            if (std::find(scan.begin(), scan.end(), t.ped) == scan.end()) scan.push_back(t.ped);
        std::erase_if(judged, [&](const Watched &j) { return now >= j.at; });
        for (const auto &p : scan) {
            if (!p.valid() || p == me || judgedNow(p, now)) continue;
            const BOOL there = ENTITY::DOES_ENTITY_EXIST(p);
            if (!returned() || !yes(there)) continue;
            const BOOL isPed = ENTITY::IS_ENTITY_A_PED(p);
            if (returned() && !yes(isPed)) { judge(p, now + 600000); continue; }  // an aimed-at vehicle or object
            if (down(p) != 1) continue;  // alive (or unknown): looked at again on the next pass
            ++downSeen;
            const BOOL player = PED::IS_PED_A_PLAYER(p);
            const bool playerOk = returned();
            const BOOL human = PED::IS_PED_HUMAN(p);
            const bool animal = returned() && !yes(human);
            // A player's ped, an animal, another player's replica or SixM's own ped: never an NPC kill.
            if (!playerOk || yes(player) || animal || ReplicaPeds::ownedHere(p) || replicaAt(remotes, p)) {
                judge(p, now + 600000);
                continue;
            }
            const Vector3 q = ENTITY::GET_ENTITY_COORDS(p, FALSE);
            if (!returned()) continue;
            const float d = std::hypot(q.x - at.x, q.y - at.y, q.z - at.z);
            if (d > kKillReach) { judge(p, now + 2000); continue; }  // too far now: judged when the player comes closer
            // Who killed it, as the game recorded it.
            int named = 0;  // 1: the player, -1: someone else, 0: nobody named / no reading
            const char *how = "";
            if (!killerFailed) {
                alignas(16) uint64_t killWeapon[2] = {};
                const Entity k = vh::invoke<Entity>(kPedKiller, p, killWeapon);
                if (!returned()) {
                    killerFailed = true;
                    logLine("SixM loot: _GET_PED_KILLER unavailable; GET_PED_SOURCE_OF_DEATH decides");
                } else if (k.valid()) {
                    named = k == me ? 1 : -1;
                    how = "killer";
                }
            }
            if (!named && !sourceFailed) {
                const Entity src = PED::GET_PED_SOURCE_OF_DEATH(p);
                if (!returned()) {
                    sourceFailed = true;
                    logLine("SixM loot: GET_PED_SOURCE_OF_DEATH unavailable");
                } else if (src.valid()) {
                    named = src == me ? 1 : -1;
                    how = "source of death";
                }
            }
            if (!named) {  // a ped left at a few health points is not dead to the game: nobody is named
                const BOOL hit = ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY(p, me, TRUE, FALSE);
                if (returned() && yes(hit)) { named = 1; how = "damaged"; }
            }
            if (!named && std::any_of(targets.begin(), targets.end(), [&](const Watched &t) { return t.ped == p; })) {
                named = 1;
                how = "target";
            }
            if (!named && d <= kNearReach && lastFightAt && now - lastFightAt < 30000) {
                named = 1;
                how = "near";
            }
            if (!named && d > kNearReach) { judge(p, now + 2000); continue; }  // looked at again if the player comes closer
            judge(p, now + 600000);
            if (named != 1) {
                ++deadNotOurs;
                if (now >= nextDeadLog) {
                    nextDeadLog = now + 1000;
                    char line[128];
                    std::snprintf(line, sizeof line, "SixM loot: down NPC %.1f m away is not the player's kill (%s)", double(d),
                                  named < 0 ? "the game names another killer" : "no killer named");
                    logLine(line);
                }
                continue;
            }
            ++rec.npcKills;
            if (how[0] == 'k') ++killsByKiller;
            else if (how[0] == 's') ++killsBySource;
            else if (how[0] == 'd') ++killsDamaged;
            else if (how[0] == 't') ++killsTarget;
            else ++killsNear;
            char line[128];
            std::snprintf(line, sizeof line, "SixM loot: NPC kill %u by the player (%s, %.1f m)", unsigned(rec.npcKills), how, double(d));
            logLine(line);
            publish(now, true);
        }
    }
    /// The loot float (wallet_float.hpp): the game's wallet lowered once it settled above kLowerAt. `on`: the server
    /// credits loot and the player is alive in the world.
    void keepWalletLow(bool on, ULONGLONG now) {
        if (!on || now < nextWalletCheck) return;
        nextWalletCheck = now + 500;
        int64_t cash = 0;
        if (!native_cash::read(getGameBase(), &cash)) return;
        walletFloat.observe(cash, now);
        if (!walletFloat.due(now)) return;
        int64_t before = -1, after = -1;
        const auto result = native_cash::lower(getGameBase(), WalletFloat::kFloat, &before, &after);
        char line[200];
        if (result == native_cash::Lowered::ok) {
            walletFloat.lowered(before, after, now);
            storyCash.wrote();  // leave fix (audit #22): the leave routine puts the story character's own cash back
            std::snprintf(line, sizeof line, "SixM loot: wallet lowered %lld -> %lld (float; SixM counts %lld, taken %lld, never credited)",
                          (long long)before, (long long)after, (long long)walletFloat.counted(after), (long long)walletFloat.taken());
            logLine(line);
            return;
        }
        walletFloat.failed(now);
        if (int(result) != lastLowerFailure) {
            lastLowerFailure = int(result);
            std::snprintf(line, sizeof line, "SixM loot: wallet not lowered (%lld): %s%s", (long long)before, native_cash::text(result),
                          walletFloat.off() ? "; the float is off for this run" : "");
            logLine(line);
        }
    }

    void publish(ULONGLONG now, bool force) {
        if (!channelTried) { channelTried = true; channelOpen = channel.open(GetCurrentProcessId(), true); }
        if (!channelOpen || (!force && now < nextPublish)) return;
        nextPublish = now + 200;
        rec.version = CombatObservation::currentVersion;
        rec.pid = GetCurrentProcessId();
        rec.stamp = now;
        channel.transfer(rec, true);
    }
    /// `amount`: struck: the permille lost; `extra`: struck: the attacker's car mass (kg, 0 unknown) in the weapon field.
    void addHit(const RemoteIdentity &id, uint32_t kind, ULONGLONG now, uint32_t amount = 0, uint32_t extra = 0) {
        auto &h = rec.hits[(rec.hitSerial + 1) % CombatObservation::ringSize];
        h = {id.entity, id.generation, now, rec.hitSerial + 1, kind == CombatObservation::struck ? extra : weapon, kind, amount};
        ++rec.hitSerial;
        publish(now, true);
    }
    int gameWanted(const Ped &ped) {
        const int level = vh::invoke<int>(kGetWanted, ped);
        const int stars = returned() && level >= 0 && level <= 6 ? std::min(level, 5) : -1;
        if (stars > 0 && !saidWantedRead) {
            saidWantedRead = true;
            char line[96];
            std::snprintf(line, sizeof line, "SixM combat: the game's wanted level read %d (by the player's ped)", stars);
            logLine(line);
        }
        return stars;
    }
    /// 0.2.43 fix: while the server runs the population here (strict pedestrian gate), the game's own police dispatch
    /// for the player's wanted incidents is off: the server's police (shared, owned by this game) are the only police.
    /// Once a second while wanted. IN-GAME CHECK: _GET_WANTED_INCIDENT_FOR_PED + SET_DISPATCH_COPS_FOR_PLAYER (VISE ABI:
    /// incident id, not a player index) stop the game's own units arriving.
    void dispatchOff(const Ped &ped, int wanted, bool serverPolice, ULONGLONG now) {
        if (!serverPolice && dispatchWasOff && dispatchNatives && now >= nextDispatch) {
            // Review fix 6: the server's police are gone (left the server, police off, an empty world): the game's own
            // dispatch for the player's incidents comes back, once.
            nextDispatch = now + 1000;
            int on = 0;
            for (int slot = 0; slot < 3; ++slot) {
                const int incident = vh::invoke<int>(kWantedIncident, ped, slot, FALSE);
                if (!returned() || incident < 0) continue;
                vh::invoke<void>(kDispatchCops, uint64_t(uint32_t(incident)), TRUE);
                on += returned();
            }
            dispatchWasOff = false;
            lastDispatchOff = -2;
            char line[128];
            std::snprintf(line, sizeof line, "SixM combat: the game's own police dispatch back on for %d wanted incident(s)", on);
            logLine(line);
            return;
        }
        if (!serverPolice || wanted <= 0 || now < nextDispatch) return;
        nextDispatch = now + 1000;
        if (!dispatchChecked) {
            dispatchChecked = true;
            dispatchNatives = nativeExists(kWantedIncident) != FALSE && nativeExists(kDispatchCops) != FALSE;
            if (!dispatchNatives) logLine("SixM combat: the game's dispatch switch is unavailable; random cops are off, its dispatch is not");
        }
        if (!dispatchNatives) return;
        int off = 0;
        for (int slot = 0; slot < 3; ++slot) {
            const int incident = vh::invoke<int>(kWantedIncident, ped, slot, FALSE);
            if (!returned() || incident < 0) continue;
            vh::invoke<void>(kDispatchCops, uint64_t(uint32_t(incident)), FALSE);
            off += returned();
        }
        if (off > 0) dispatchWasOff = true;
        if (off != lastDispatchOff) {
            lastDispatchOff = off;
            char line[192];
            std::snprintf(line, sizeof line, "SixM combat: the game's own police dispatch off for %d wanted incident(s) (the server's police only, or none: [client.world])", off);
            logLine(line);
        }
    }
    /// The replica (if any) standing where `e` stands: game entities and replica tickets are only matched by position.
    template <class Remotes> static std::optional<RemoteIdentity> replicaAt(const Remotes &remotes, Entity e) {
        if (!e.valid()) return std::nullopt;
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(e, FALSE);
        if (!returned()) return std::nullopt;
        std::optional<RemoteIdentity> found;
        float best = 0.75f;
        remotes.forEachRemote([&](const RemoteIdentity &id, Vector3 p) {
            const float d = std::hypot(p.x - at.x, p.y - at.y, p.z - at.z);
            if (d < best) { best = d; found = id; }
        });
        return found;
    }
    static bool damagedBy(Entity victim, Ped attacker) {
        const BOOL hit = ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY(victim, attacker, TRUE, FALSE);
        if (!returned() || !yes(hit)) return false;  // the low byte only (fix 0.2.43: the whole cell read true)
        ENTITY::CLEAR_ENTITY_LAST_DAMAGE_ENTITY(victim);  // the flag stays set otherwise
        return true;
    }

    // Crime witnesses (2026-12-18 follow-up: NPCs are shared, so a shared NPC sees a crime whoever's game runs it).
    // Five times a second while the server takes the reports: each other player's replica within 80 m of the local player
    // is read (its shots from weapon sync, a jacking then seated, a punch and on whom); a crime within the witness range
    // of an NPC this game owns becomes a witness event (NpcHost::pushWitness -> SixMNpcEventsV1 -> "crime-witnessed"),
    // and those NPCs hear events for the window (their reaction reaches every screen through their poses). Crimes
    // against this player's own NPCs by this player stay the game's own (NpcHost::witnesses, the game's law). A killing
    // is the server's own word (npc-body with the killer, server/combat.cpp).
    // IN-GAME CHECK: IS_PED_JACKING / IS_PED_IN_MELEE_COMBAT / GET_MELEE_TARGET_FOR_PED on a replica.
    ambient::TheftWatch theftWatch;
    ambient::WitnessThrottle witnessThrottle;
    ULONGLONG nextWitness{};
    uint64_t witnessReported{};
    template <class Remotes> void witnessRemote(const Remotes &remotes, const Ped &ped, const PresentationRecord *r, ULONGLONG now) {
        if (!npcHost || !r || !(r->combatFlags & PresentationRecord::witnessReports) || now < nextWitness) return;
        nextWitness = now + 200;
        const Vector3 me = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
        if (!returned()) return;
        std::vector<std::pair<RemoteIdentity, Vector3>> closeBy;
        remotes.forEachRemote([&](const RemoteIdentity &id, Vector3 p) {
            if (std::hypot(p.x - me.x, p.y - me.y, p.z - me.z) <= 80.f) closeBy.push_back({id, p});
        });
        for (const auto &[id, p] : closeBy) {
            const Ped rp = replicaPeds.resolve(remotes, id.entity, {ped});
            if (!rp.valid() || rp == ped) continue;
            ambient::ReplicaDeeds d;
            const auto shot = remoteShotAt.find(id.entity);
            d.shooting = shot != remoteShotAt.end() && now >= shot->second && now - shot->second <= 500;
            if (!d.shooting) d.shooting = yes(PED::IS_PED_SHOOTING(rp)) && returned();
            if (yes(PED::IS_PED_JACKING(rp)) && returned()) theftWatch.jacking(id.entity, now);
            if (yes(PED::IS_PED_IN_ANY_VEHICLE(rp, FALSE, FALSE, FALSE)) && returned()) d.theft = theftWatch.seated(id.entity, now);
            if (yes(PED::IS_PED_IN_MELEE_COMBAT(rp)) && returned()) {
                const Entity t = PED::GET_MELEE_TARGET_FOR_PED(rp);
                if (returned() && t.valid()) {
                    // A fist fight: the target is this player or another player's replica. Anyone else is an NPC.
                    if (t == ped || replicaAt(remotes, t)) d.meleeOnPlayer = true;
                    else d.meleeOnNpc = true;
                }
            }
            uint64_t npc{};
            float metres{};
            if (npcHost->nearestOwnedWitness(p.x, p.y, p.z, npc, metres)) d.ownedNpcM = metres;
            const auto crime = ambient::remoteCrime(d);
            if (!witnessThrottle.due(id.entity, crime, now)) continue;
            npcHost->pushWitness(npc, id.entity, uint8_t(crime), p.x, p.y, p.z, now);
            ++witnessReported;
            char line[160];
            std::snprintf(line, sizeof line, "SixM crime witnessed: entity %llu (crime %d) seen by NPC %llu at %.1f m",
                          (unsigned long long)id.entity, int(crime), (unsigned long long)npc, double(metres));
            logLine(line);
        }
    }

    // PvP protection (0.2.43, player_shield.hpp PvpGuard).
    PvpGuard pvp;
    int pvpLogged{};  // 0 not guarded, 1 server's damage only, 2 PvP protection
    uint64_t struckReports{};  // review fix 8: car hits reported to the server
    static constexpr uint64_t kEntityMass = 0xA558E927B96DD88Cull;  // _GET_ENTITY_MASS(Entity) -> float (rage.tools exe-behaviour)
    static constexpr uint64_t kStrikeDeathMs = 600;  // a car's hit read this long before the death is its cause
    struct StrikeSeen { RemoteIdentity id{}; ULONGLONG at{}; float mass{}; };
    StrikeSeen lastStrike{};
    struct CarSpeed { RemoteIdentity id{}; float mps{}; ULONGLONG at{}; };
    std::vector<CarSpeed> carSpeeds;  // nearby replicas' cars: the highest speed of the last kSpeedKeepMs
    static constexpr ULONGLONG kSpeedKeepMs = 700;
    bool wasAlive{}, massChecked{}, massNative{};
    ULONGLONG nextPvpLog{};

  public:
    /// Damage between players is the server's (0.2.43, player_shield.hpp PvpGuard): every outer loop pass, before the
    /// character capture reads the health the client reports, damage this game dealt the player through another
    /// player's replica (its car, punch, bump or explosion) is undone, wherever the game shows the server's health
    /// (gameHealth) and while PvP protection is on. Hits between players go through the server (server/combat_rules.hpp),
    /// so one hit is one server damage and the game's own copy never reaches the server as "vitals-observed".
    /// IN-GAME CHECK: a replica's car ramming the player; a death in one hit cannot be undone.
    template <class Remotes> void pvpGuard(const CharacterCapture &capture, const Remotes &remotes, const PresentationRecord *r) {
        const bool combat = capture.available && r && (r->combatFlags & PresentationRecord::combatOn);
        const bool protectedNow = combat && (r->combatFlags & PresentationRecord::pvpProtected);
        const bool on = combat && (protectedNow || (r->flags & PresentationRecord::gameHealth));
        const int state = !on ? 0 : protectedNow ? 2 : 1;
        if (state != pvpLogged) {
            pvpLogged = state;
            logLine(state == 2 ? "SixM pvp: protected (damage from other players is undone)"
                    : state == 1 ? "SixM pvp: damage between players is the server's (a replica's own damage here is undone)"
                                 : "SixM pvp: not guarded");
        }
        if (!on) { (void)pvp.pass(false, capture.interval, -1, false, false); wasAlive = false; return; }
        const auto ped = PLAYER::PLAYER_PED_ID();
        const bool pedOk = returned() && ped.valid();
        if (!pedOk) { (void)pvp.pass(false, capture.interval, -1, false, false); wasAlive = false; return; }
        const bool dead = ENTITY::IS_ENTITY_DEAD(ped) && returned();
        int health = ENTITY::GET_ENTITY_HEALTH(ped);
        if (!returned()) health = -1;
        // Review fix 8 (2026-12-18: car damage between players works as in GTA Online): each replica that damaged
        // the player (or the player's car) is classified (VehicleContact): on foot or a slow touch is undone as before; a
        // car at speed is undone here and reported to the server with the attacker ("combat-struck"), which applies it;
        // the car the player rides in, or the player's own crash into a parked one, is the world's and kept.
        using VC = VehicleContact;
        VC::Kind contact = VC::Kind::none;
        RemoteIdentity striker{};
        float strikerMps = 0, strikerMass = 0;
        Vehicle strikerCar{};
        // Follow-up (momentum damage as in the real game, a one-hit kill credited): the car's hit is also read on
        // the pass the player died of it, so the death is reported with the driver.
        const bool justDied = dead && wasAlive;
        wasAlive = !dead && health > 0;
        if ((!dead && health > 0) || justDied) {
            const Vector3 me = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
            const bool meOk = returned();
            Vehicle ride = PED::GET_VEHICLE_PED_IS_USING(ped, FALSE);
            if (!returned()) ride = {};
            float myMps = ENTITY::GET_ENTITY_SPEED(ride.valid() ? ride : ped);
            if (!returned()) myMps = 0;
            std::vector<RemoteIdentity> nearby;
            remotes.forEachRemote([&](const RemoteIdentity &id, Vector3 p) {
                if (meOk && std::hypot(p.x - me.x, p.y - me.y, p.z - me.z) <= 150.f) nearby.push_back(id);
            });
            auto by = [&](const Entity &victim, const Entity &source) {
                const BOOL hit = ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY(victim, source, TRUE, FALSE);
                return returned() && yes(hit);
            };
            auto rank = [](VC::Kind k) { return k == VC::Kind::strike ? 3 : VC::undo(k) ? 2 : k == VC::Kind::none ? 0 : 1; };
            const ULONGLONG tNow = GetTickCount64();
            std::erase_if(carSpeeds, [&](const CarSpeed &cs) { return tNow - cs.at > kSpeedKeepMs; });
            for (const auto &id : nearby) {
                const Ped rp = replicaPeds.resolve(remotes, id.entity, {ped});
                if (!rp.valid() || rp == ped) continue;
                Vehicle car = PED::GET_VEHICLE_PED_IS_USING(rp, FALSE);
                if (!returned()) car = {};
                // The car's speed every pass, kept kSpeedKeepMs: at 9-25 FPS the pass after a crash reads a car that has
                // already slowed down, and a ram must not read as a touch.
                float peakMps = 0;
                if (car.valid()) {
                    const float sp = ENTITY::GET_ENTITY_SPEED(car);
                    if (returned() && std::isfinite(sp)) {
                        auto it = std::find_if(carSpeeds.begin(), carSpeeds.end(), [&](const CarSpeed &cs) { return cs.id == id; });
                        if (it == carSpeeds.end() || sp >= it->mps || tNow - it->at > kSpeedKeepMs) {
                            if (it == carSpeeds.end()) carSpeeds.push_back({id, sp, tNow});
                            else *it = {id, sp, tNow};
                        }
                    }
                    for (const auto &cs : carSpeeds) if (cs.id == id) peakMps = cs.mps;
                }
                bool flagged = by(ped, rp) || (car.valid() && by(ped, car));
                // A car-to-car crash: the game may name the replica's car only on the player's car.
                if (!flagged && ride.valid() && car.valid() && !(car == ride)) flagged = by(ride, car) || by(ride, rp);
                if (!flagged) continue;
                float carMps = car.valid() ? ENTITY::GET_ENTITY_SPEED(car) : 0.f;
                if (!returned() || !std::isfinite(carMps)) carMps = 0;
                carMps = std::max(carMps, peakMps);
                const VC::Kind k = VC::classify(true, car.valid(), car.valid() && car == ride, carMps, myMps);
                if (rank(k) > rank(contact)) { contact = k; striker = id; strikerMps = carMps; strikerCar = car; }
            }
            if (contact != VC::Kind::none) {
                ENTITY::CLEAR_ENTITY_LAST_DAMAGE_ENTITY(ped);  // the flags stay set otherwise
                if (ride.valid()) ENTITY::CLEAR_ENTITY_LAST_DAMAGE_ENTITY(ride);
            }
            if (contact == VC::Kind::strike && strikerCar.valid()) {  // the car's mass, as this game's physics has it
                if (!massChecked) { massChecked = true; massNative = nativeExists(kEntityMass) != FALSE; }
                if (massNative) {
                    const float kg = vh::invoke<float>(kEntityMass, strikerCar);
                    if (returned() && std::isfinite(kg) && kg > 0.f && kg < 100000.f) strikerMass = kg;
                }
                lastStrike = {striker, GetTickCount64(), strikerMass};
            }
        }
        // A hit that killed: the game's own death cannot be undone; it is reported as the whole health (1000), with the car's
        // driver, so the server applies the kill and credits it. A strike read a moment before the death counts too.
        if (justDied) {
            const auto t = GetTickCount64();
            const bool fresh = contact == VC::Kind::strike || (lastStrike.at && t - lastStrike.at <= kStrikeDeathMs);
            if (fresh && (r->combatFlags & PresentationRecord::vehicleHits) && !protectedNow) {
                const auto &who = contact == VC::Kind::strike ? striker : lastStrike.id;
                const float kg = contact == VC::Kind::strike ? strikerMass : lastStrike.mass;
                addHit(who, CombatObservation::struck, t, 1000u, uint32_t(std::lround(kg)));
                ++struckReports;
                logLine("SixM pvp: killed by another player's car: reported to the server (permille 1000)");
            }
            lastStrike = {};
            (void)pvp.pass(true, capture.interval, health, dead, false, -1);
            return;
        }
        const bool byPlayer = VC::undo(contact);
        // Never above the server's health: a server hit the game was given in this pass stays (NativeHealthDelivery).
        int cap = -1, maximum = 0;
        if (byPlayer) {
            maximum = ENTITY::GET_ENTITY_MAX_HEALTH(ped, FALSE);
            if (!returned()) maximum = 0;
        }
        if (byPlayer && (r->flags & PresentationRecord::gameHealth) && std::isfinite(r->health) && r->health > 0.f && r->health <= 1.f &&
            maximum > 0)
            cap = std::max(1, int(std::lround(double(r->health) * maximum)));
        const int back = pvp.pass(true, capture.interval, health, dead, byPlayer, cap);
        if (back <= 0) return;
        ENTITY::SET_ENTITY_HEALTH(ped, back, Entity{}, FALSE, FALSE);
        const auto now = GetTickCount64();
        // The server applies a car's hit (its protections, kill credit): only where it says it takes the report.
        const bool report = contact == VC::Kind::strike && (r->combatFlags & PresentationRecord::vehicleHits) && !protectedNow;
        const int lost = report ? VC::permille(back, health, maximum) : 0;
        if (lost > 0) {
            addHit(striker, CombatObservation::struck, now, uint32_t(lost), uint32_t(std::lround(strikerMass)));
            ++struckReports;
        }
        if (now >= nextPvpLog || lost > 0) {
            nextPvpLog = now + 5000;
            char line[200];
            std::snprintf(line, sizeof line, "SixM pvp: undid another player's damage %d -> %d (undone %u)%s%d%s%.1f m/s", health, back, pvp.undone(),
                          lost > 0 ? "; a car hit reported to the server, permille " : "; contact ", lost > 0 ? lost : int(contact),
                          " car speed ", double(strikerMps));
            logLine(line);
        }
    }
    /// The hands-up clip of an arrest has no end of its own: also stopped when the session is gone meanwhile.
    void endArrest(const Ped &ped) {
        if (arrested_.pose() != NpcPose::none && ped.valid()) arrested_.set(arrestAnim_, ped, NpcPose::none);
    }
    /// Leaving SixM Online (leave_host.inl, step combat; audit #22): health regeneration back (the recharge multiplier
    /// to 1) and the game's own police dispatch back on, which update() only did while the capture was available (never
    /// after a kick or a crash). Needs the player ped only; done once neither is SixM's any more.
    leave::Outcome leave(const Ped &ped, ULONGLONG now) {
        endArrest(ped);
        if (rechargeOff) {
            const int player = PLAYER::GET_PLAYER_INDEX();
            if (returned()) {
                PLAYER::SET_PLAYER_HEALTH_RECHARGE_MULTIPLIER(player, 1.f);
                if (returned()) {
                    rechargeOff = false;
                    logLine("SixM leave: combat: health regeneration back (recharge multiplier 1)");
                }
            }
        }
        if (dispatchWasOff && ped.valid()) dispatchOff(ped, 0, false, now);  // once its 1 s pace allows
        return rechargeOff || dispatchWasOff ? leave::Outcome::wait : leave::Outcome::done;
    }
    /// Every outer loop pass (about 20 times a second in play): the server's wanted level, death and recharge rule,
    /// and the published record.
    template <class Remotes> void update(const CharacterCapture &capture, const Remotes &remotes, const PresentationRecord *r) {
        const auto now = GetTickCount64();
        if (!capture.available || !r || !(r->combatFlags & PresentationRecord::combatOn)) {
            if (capture.available) endArrest(capture.last);
            if (rechargeOff && capture.available) {
                const int player = PLAYER::GET_PLAYER_INDEX();
                if (returned()) PLAYER::SET_PLAYER_HEALTH_RECHARGE_MULTIPLIER(player, 1.f);
                rechargeOff = false;
            }
            // [client.world] police_dispatch = false holds on a server without combat too.
            const bool rule = r && (r->serverRules & rules::noDispatch);
            if ((dispatchWasOff || rule) && capture.available && now >= nextDispatch) {  // review fix 6: left the server: the game's own dispatch back
                const auto p = PLAYER::PLAYER_PED_ID();
                if (returned() && p.valid()) dispatchOff(p, rule ? gameWanted(p) : 0, rule, now);
            }
            pendingShots = 0;
            rec.wanted = -1;
            rec.interval = 0;
            publish(now, false);
            return;
        }
        rec.interval = capture.interval;
        rec.epoch = capture.record.epoch;
        const auto ped = PLAYER::PLAYER_PED_ID();
        const bool pedOk = returned() && ped.valid();
        if (pedOk) trackPlayerPed(ped, now);
        if (!pedOk || ped != capture.last) { publish(now, false); return; }
        if (now >= nextWantedRead) {
            nextWantedRead = now + 250;
            rec.wanted = gameWanted(ped);
        }
        // Review fix 6: only where the server sends police of its own; otherwise the game's own dispatch stays (and is put
        // back on if this game had switched it off). 0.2.43 merge: the one switch for it; the server's crew notice
        // (dispatch_off, shared world v1) counts as the same sign (dispatch::serverPoliceServe).
        dispatchOff(ped, rec.wanted, (r->serverRules & rules::noDispatch) != 0 ||
                    npcHost && dispatch::serverPoliceServe(npcHost->strict(), npcHost->serverPolice(), npcHost->crewDispatchOff()), now);
        witnessRemote(remotes, ped, r, now);  // crime witnesses: other players' crimes near NPCs this game owns
        const bool dead = ENTITY::IS_ENTITY_DEAD(ped) && returned();
        if (dead) targets.clear();  // a kill counts only while the player lives
        else if (now >= nextKillScan) {
            nextKillScan = now + 500;
            scanKills(remotes, ped, now);
        }
        // The loot float: only where the server credits loot and the game shows the server's health (the client reports
        // the wallet only then), while the player is alive in the world.
        // Not while the game's wallet is the server's cash ([economy] game_wallet = "mirror" or "sync", wallet_host.inl):
        // there the wallet IS the player's money, and lowering it would be counted as a spend (test 2026-12-17:
        // the float took $1,400 of a synced $1,500 and wallet-spend charged it).
        keepWalletLow((r->combatFlags & PresentationRecord::lootFloat) && (r->flags & PresentationRecord::gameHealth) && !dead &&
                          r->walletMode < 2, now);

        if (arrested_.pose() != NpcPose::none) {
            if (now >= arrestedUntil_ || dead) arrested_.set(arrestAnim_, ped, NpcPose::none);
            else (void)arrested_.step(arrestAnim_, ped, now);
        }
        // Wanted: the server's shared level given to the game; a server clear taken from it.
        if (r->wantedSerial != appliedWantedSerial) {
            appliedWantedSerial = r->wantedSerial;
            raisePending = r->wantedShared && !r->wantedClear && r->wantedLevel > 0;
            if (r->wantedClear && rec.wanted > 0 && (rec.wanted <= r->wantedClearBelow || r->wantedClear == 2) && !dead) {
                PLAYER::CLEAR_PLAYER_WANTED_LEVEL(ped);
                if (returned()) { ++cleared; rec.wanted = 0; logLine("SixM combat: wanted level cleared by the server"); }
            }
            // 0.2.43 fix: the server's police arrested the player (server/police.hpp): hands up for 4 s, facing nobody.
            // 0.2.49: a clip (npc_pose.hpp); TASK_HANDS_UP returned and showed nothing.
            if (r->wantedClear == 2 && !dead) {
                ENTITY::FREEZE_ENTITY_POSITION(ped, FALSE);
                arrested_.set(arrestAnim_, ped, NpcPose::handsUp);
                arrestedUntil_ = now + 4000;
                logLine("SixM combat: arrested by the server's police (hands up)");
            }
        }
        if (r->serverRules & rules::noWanted) raisePending = false;  // this player gets no stars, shared ones included
        if (raisePending && !dead && rec.wanted >= 0) {
            // A new shared level the game does not show yet: given once. If the game drops it later (the player lost
            // the police), that is reported and the server ends the shared stars; nothing gives them back.
            raisePending = false;
            if (rec.wanted < r->wantedLevel) {
                PLAYER::VI_RAISE_PLAYER_WANTED_LEVEL(ped, r->wantedLevel);  // raises only
                if (returned()) {
                    ++raised;
                    char line[96];
                    std::snprintf(line, sizeof line, "SixM combat: shared wanted level %d given to the game (it showed %d)", r->wantedLevel, rec.wanted);
                    logLine(line);
                }
            }
        }

        // Death the server decided: the game's own player dies once (its own death screen and restart follow).
        if (r->deathSerial != appliedDeathSerial) {
            appliedDeathSerial = r->deathSerial;
            if (!(r->combatFlags & PresentationRecord::downedMode) && r->deathStamp && now >= r->deathStamp &&
                now - r->deathStamp < 5000 && !dead) {
                // The server's death wins over this game's own protection (player_shield.hpp): an invincible player would
                // not die, and the server would then count a dead player who is still walking about.
                playerShield.end();
                playerShield.failed();
                ENTITY::SET_ENTITY_INVINCIBLE(ped, FALSE);
                ENTITY::SET_ENTITY_CAN_BE_DAMAGED(ped, TRUE);
                ENTITY::SET_ENTITY_HEALTH(ped, 0, Entity{}, FALSE, FALSE);
                if (returned()) { ++kills; logLine("SixM combat: the server's death applied to the game"); }
                else logLine("SixM combat: health write unavailable; the death waits for the server respawn");
            }
            pendingShots = 0;
        }

        // Regeneration belongs to the server where it says so.
        if (now >= nextRecharge) {
            nextRecharge = now + 2000;
            const bool off = (r->combatFlags & PresentationRecord::serverRegen) && (r->flags & PresentationRecord::gameHealth);
            if (off || rechargeOff) {
                const int player = PLAYER::GET_PLAYER_INDEX();
                if (returned()) {
                    PLAYER::SET_PLAYER_HEALTH_RECHARGE_MULTIPLIER(player, off ? 0.f : 1.f);
                    rechargeOff = off && returned();
                }
            }
        }
        if (now >= nextLog && (shots || meleeFrames || raised || cleared || kills || rec.npcKills || deadNotOurs || downSeen || walletFloat.lowerings())) {
            nextLog = now + 10000;
            char line[520];
            std::snprintf(line, sizeof line, "SixM combat: shots=%llu impact_hits=%llu damage_hits=%llu melee_frames=%llu melee_on_replica=%llu melee_hits=%llu wanted_raised=%llu wanted_cleared=%llu deaths_applied=%llu npc_kills=%u (killer=%llu source=%llu damaged=%llu target=%llu near=%llu) dead_not_ours=%llu ped_epoch=%u scan_peds=%u scan_targets=%u down_seen=%llu wallet=%lld float_taken=%lld lowerings=%u loot_float=%d",
                          shots, impactHits, damageHits, meleeFrames, swingsOnReplicas, meleeHits, raised, cleared, kills, unsigned(rec.npcKills),
                          killsByKiller, killsBySource, killsDamaged, killsTarget, killsNear, deadNotOurs, unsigned(rec.pedEpoch), scanPeds, scanTargets,
                          downSeen, (long long)walletFloat.wallet(), (long long)walletFloat.taken(), walletFloat.lowerings(),
                          walletFloat.off() ? -1 : (r->combatFlags & PresentationRecord::lootFloat) ? 1 : 0);
            logLine(line);
        }
        publish(now, false);
    }

    /// Every game frame while the player fights (and the death card shows): shots and swings that landed on another
    /// player. Returns whether it needs the next frame.
    template <class Remotes> bool frame(const CharacterCapture &capture, const Remotes &remotes, const PresentationRecord *r) {
        if (!capture.available || !r || !(r->combatFlags & PresentationRecord::combatOn)) {
            if (!vulnerable.empty()) restoreReplicas();
            return false;
        }
        const auto now = GetTickCount64();
        const bool card = drawDeathCard(r, now);
        auto idle = [&] {  // no fighting now: the replicas are invincible again
            if (!vulnerable.empty()) restoreReplicas();
            return card;
        };
        if (r->combatFlags & PresentationRecord::downedMode) {
            if (injury::down(true, r->healthRevision, r->health)) return idle();
        } else if (r->deathSerial && r->deathStamp && (!r->respawnedAt || r->respawnedAt < r->deathStamp)) return idle();
        const auto ped = PLAYER::PLAYER_PED_ID();
        if (!returned() || !ped.valid() || ped != capture.last) return idle();
        if (ENTITY::IS_ENTITY_DEAD(ped) || !returned()) return idle();

        const BOOL shooting = PED::IS_PED_SHOOTING(ped);
        if (returned() && shooting) {
            ++shots;
            pendingShots = std::min(pendingShots + 1, 3);
            shotWindowUntil = now + 250;
            lastShot = lastFightAt = now;
            alignas(16) uint64_t current[2] = {};
            vh::invoke<uint64_t>(0x465FE2ABC5781BB4ull, ped, current, 0, FALSE);  // GET_CURRENT_PED_WEAPON(ped, Hash*, int, bool)
            weapon = returned() ? static_cast<uint32_t>(current[0]) : 0u;
        }
        if (pendingShots && now > shotWindowUntil) pendingShots = 0;
        const int playerIndex = PLAYER::GET_PLAYER_INDEX();
        const bool indexOk = returned();
        // Every frame while the player holds a gun or aims: a shot shows for one frame only, and the first one would be
        // missed at the outer loop's pace (audit 0.2.40 M4).
        bool ready = false;
        if (indexOk) {
            const BOOL aiming = PLAYER::IS_PLAYER_FREE_AIMING(playerIndex);
            ready = returned() && aiming;
        }
        if (!ready) {
            const BOOL armed = WEAPON::IS_PED_ARMED(ped, 6);  // guns or explosives
            ready = returned() && armed;
        }
        // Gunfire on other players (0.2.41: shots on a player never counted). ViceHook keeps every replica invincible, and an
        // invincible ped records no damage, so a bullet that struck one set no flag; only the pelvis-sized impact sphere
        // could see it. While the player holds a gun, aims or has a shot in flight, the replicas in gun range take
        // damage on this game only, as for punches (health 1000, filled again; invincible again 1.5 s after).
        if (ready || pendingShots) {
            const Vector3 me = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
            if (returned()) expose(remotes, ped, me, kFirearmReplicaReach, now);
            // NPC loot: the ped the player aims at (not another player's replica) is watched for its death.
            Entity aimedAt{};
            if (indexOk && aimedEntity(playerIndex, aimedAt) && !replicaAt(remotes, aimedAt)) noteTarget(aimedAt, now);
        }
        if (!pendingShots && indexOk) {
            // No shot of the player's is waiting for its hit: a "damaged by the player" flag on the replica it aims at is
            // left from earlier and must not turn the next missed shot into a hit (audit 0.2.40 M2).
            Entity aimed{};
            if (aimedEntity(playerIndex, aimed) && replicaAt(remotes, aimed))
                (void)damagedBy(aimed, ped);
            // Same for every replica exposed to gunfire, but never while fighting hand to hand: melee() reads them.
            if (!lastMeleeAt || now - lastMeleeAt >= 1500)
                for (auto &v : vulnerable) (void)damagedBy(v.ped, ped);
        }
        if (pendingShots) {
            // The replica the player aims at, if the game says the player damaged it.
            Entity aimed{};
            const int player = PLAYER::GET_PLAYER_INDEX();
            const bool aiming = returned() && aimedEntity(player, aimed);
            std::optional<RemoteIdentity> aimedReplica = aiming ? replicaAt(remotes, aimed) : std::nullopt;
            if (aimedReplica && damagedBy(aimed, ped)) {
                addHit(*aimedReplica, CombatObservation::firearm, now);
                ++damageHits;
                --pendingShots;
            }
            // Bullets of the player's that struck a replica's body: a 0.6 m sphere at pelvis height, so a wall or the
            // ground just behind the player is not a hit (0.9 m before: audit 0.2.40 M2).
            // 0.2.41: the replicas the player could shoot are no longer invincible while the player is armed (expose()),
            // so a bullet on one sets the game's own damaged-by flag, the surest sign of a hit.
            for (auto &v : vulnerable) {
                if (!pendingShots || (aimedReplica && *aimedReplica == v.id)) continue;
                if (damagedBy(v.ped, ped)) {
                    addHit(v.id, CombatObservation::firearm, now);
                    ++damageHits;
                    --pendingShots;
                }
            }
            remotes.forEachRemote([&](const RemoteIdentity &id, Vector3 p) {
                if (!pendingShots || (aimedReplica && *aimedReplica == id)) return;
                bool impact = MISC::HAS_BULLET_IMPACTED_IN_AREA(Vector3{p.x, p.y, p.z + 0.1f}, 0.6f, TRUE, TRUE) && returned();
                if (!impact)  // the chest and head too (0.2.41: only the pelvis sphere counted)
                    impact = MISC::HAS_BULLET_IMPACTED_IN_AREA(Vector3{p.x, p.y, p.z + 0.65f}, 0.45f, TRUE, TRUE) && returned();
                if (impact) {
                    addHit(id, CombatObservation::firearm, now);
                    ++impactHits;
                    --pendingShots;
                }
            });
        }
        // Swings: see melee().
        const bool fighting = melee(remotes, ped, now);
        refill();
        return card || ready || fighting || pendingShots > 0 || now - lastShot < 2000;
    }

    /// Hand to hand (fix 0.2.40: punches between players were never reported). ViceHook makes every replica invincible
    /// (remote_ops.cpp owned policy), and an invincible ped neither loses health nor records who hit it, so a punch on
    /// one set nothing the old check (HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY on the melee target) could see. While the player
    /// fights hand to hand, the replicas within reach take hits on this game only: not invincible, health 1000 and filled
    /// again after every hit, so a punch is recorded (Kerosene's melee lab, 2026-12-13: on the frame a punch lands the
    /// victim's health drops and the damaged-by flag turns on) and never kills the replica. A punch counts when the
    /// replica was damaged by the player, or lost health while it was the player's melee target. 1.5 s after the last
    /// melee frame each replica is invincible again with its own health. The server decides reach, facing and damage.
    /// 0.2.43 fix (melee_hits.hpp): `health` is what the game holds (read back after each write, never what was asked
    /// for), and `gate` turns the frames of one punch into one hit.
    struct Vulnerable { Ped ped{}; RemoteIdentity id{}; int maxHealth{}; int health{}; ULONGLONG seen{}; MeleeHitGate gate{}; int fightMax{}; };
    std::vector<Vulnerable> vulnerable;
    ULONGLONG lastMeleeAt{};
    uint64_t meleeFrames{}, swingsOnReplicas{};
    static constexpr int kReplicaFightHealth = 1000;
    static constexpr float kMeleeReplicaReach = 3.0f;  // game metres from the player: the server's limit is 2.5 + 1
    static bool exists(const Ped &p) { return p.valid() && ENTITY::DOES_ENTITY_EXIST(p) && returned(); }
    static void protectReplica(const Vulnerable &v) {
        if (!exists(v.ped)) return;
        if (v.maxHealth > 0) {
            ENTITY::SET_ENTITY_MAX_HEALTH(v.ped, v.maxHealth);
            ENTITY::SET_ENTITY_HEALTH(v.ped, v.maxHealth, Entity{}, FALSE, FALSE);
        }
        ENTITY::SET_ENTITY_INVINCIBLE(v.ped, TRUE);  // ViceHook's policy for a replica again
    }
    void restoreReplicas() {
        for (const auto &v : vulnerable) protectReplica(v);
        vulnerable.clear();
    }
    static constexpr float kFirearmReplicaReach = 120.0f;  // game metres: a replica further away is rarely hit
    /// The entity the player aims at: free aim, or the lock-on target (a controller's or assisted aim, 0.2.41).
    static bool aimedEntity(int player, Entity &out) {
        out = Entity{};
        if (PLAYER::GET_ENTITY_PLAYER_IS_FREE_AIMING_AT(player, reinterpret_cast<Any>(&out)) && returned() && out.valid()) return true;
        out = Entity{};
        return PLAYER::GET_PLAYER_TARGET_ENTITY(player, reinterpret_cast<Any>(&out)) && returned() && out.valid();
    }
    /// The replicas within `reach` of `me` take damage on this game from now (not invincible, health kReplicaFightHealth),
    /// until 1.5 s after they were last exposed. Returns them. `ok` false: none (the player's position is unknown).
    template <class Remotes>
    std::vector<Vulnerable *> expose(const Remotes &remotes, const Ped &ped, const Vector3 &me, float reach, ULONGLONG now, bool ok = true) {
        std::vector<Vulnerable *> out;
        if (!ok) return out;
        std::vector<RemoteIdentity> inReach;
        remotes.forEachRemote([&](const RemoteIdentity &id, Vector3 p) {
            if (std::hypot(p.x - me.x, p.y - me.y, p.z - me.z) <= reach) inReach.push_back(id);
        });
        std::vector<RemoteIdentity> exposed;
        for (const auto &id : inReach) {
            const Ped rp = replicaPeds.resolve(remotes, id.entity, {ped});
            if (!rp.valid() || rp == ped) continue;
            auto it = std::find_if(vulnerable.begin(), vulnerable.end(), [&](const Vulnerable &v) { return v.id == id; });
            if (it != vulnerable.end() && !(it->ped == rp)) {  // the replica was created again: a new ped
                vulnerable.erase(it);
                it = vulnerable.end();
            }
            if (it == vulnerable.end()) {
                Vulnerable v{rp, id};
                v.maxHealth = ENTITY::GET_ENTITY_MAX_HEALTH(rp, FALSE);
                if (!returned()) v.maxHealth = 0;
                ENTITY::SET_ENTITY_INVINCIBLE(rp, FALSE);
                if (!returned()) continue;
                ENTITY::SET_ENTITY_MAX_HEALTH(rp, kReplicaFightHealth);
                // Review fix 12: the max the game took (read back after the write), and the fill goes to it.
                int maxNow = ENTITY::GET_ENTITY_MAX_HEALTH(rp, FALSE);
                if (!returned()) maxNow = -1;
                v.fightMax = replicaFillTarget(maxNow, v.maxHealth, kReplicaFightHealth);
                ENTITY::SET_ENTITY_HEALTH(rp, v.fightMax, Entity{}, FALSE, FALSE);
                ENTITY::CLEAR_ENTITY_LAST_DAMAGE_ENTITY(rp);
                // What the game took (on this build a replica keeps max health 150 and so health 150, not 1000).
                const int held = ENTITY::GET_ENTITY_HEALTH(rp);
                v.health = returned() ? held : -1;
                v.gate.held(v.health);
                vulnerable.push_back(v);
                char line[200];
                std::snprintf(line, sizeof line, "SixM combat: replica of entity %llu takes hits here (reach %.0f m, max health was %d, max now %d, "
                              "filled to %d, holds %d)", (unsigned long long)id.entity, double(reach), v.maxHealth, maxNow, v.fightMax, v.health);
                logLine(line);
            }
            exposed.push_back(id);
        }
        // Pointers only after every push_back (the vector may have moved).
        for (auto &v : vulnerable)
            if (std::find(exposed.begin(), exposed.end(), v.id) != exposed.end()) {
                v.seen = now;
                out.push_back(&v);
            }
        return out;
    }
    /// Health back to full on every exposed replica (a hit must never kill one), and its last reading kept.
    void refill() {
        for (auto &v : vulnerable) {
            if (!exists(v.ped)) continue;
            const int hp = ENTITY::GET_ENTITY_HEALTH(v.ped);
            if (!returned()) continue;
            // Review fix 12: filled to the max the game holds (never a value it refuses), the max set again if it reverted.
            int maxNow = ENTITY::GET_ENTITY_MAX_HEALTH(v.ped, FALSE);
            if (!returned()) maxNow = -1;
            if (replicaMaxReverted(maxNow, v.fightMax)) {
                ENTITY::SET_ENTITY_MAX_HEALTH(v.ped, kReplicaFightHealth);
                const int again = ENTITY::GET_ENTITY_MAX_HEALTH(v.ped, FALSE);
                maxNow = returned() ? again : -1;
            }
            const int fill = maxNow > 0 ? replicaFillTarget(maxNow, v.maxHealth, kReplicaFightHealth) : v.fightMax;
            if (hp < fill) {
                ENTITY::SET_ENTITY_HEALTH(v.ped, fill, Entity{}, FALSE, FALSE);
                const int held = returned() ? ENTITY::GET_ENTITY_HEALTH(v.ped) : hp;
                v.health = returned() ? held : hp;  // what the game holds now, not what was asked for (fix 0.2.43)
            } else {
                v.health = hp;
            }
            v.gate.held(v.health);
        }
    }
    template <class Remotes> bool melee(const Remotes &remotes, const Ped &ped, ULONGLONG now) {
        const BOOL inMelee = PED::IS_PED_IN_MELEE_COMBAT(ped);
        const bool meleeNow = returned() && yes(inMelee);
        if (meleeNow) { lastMeleeAt = now; ++meleeFrames; }
        const bool active = lastMeleeAt && now - lastMeleeAt < 1500 && now - lastShot > 500;
        if (active) {
            Entity target{};
            if (meleeNow) {
                target = PED::GET_MELEE_TARGET_FOR_PED(ped);
                if (!returned()) target = Entity{};
                lastFightAt = now;
                if (target.valid() && !replicaAt(remotes, target)) noteTarget(target, now);  // NPC loot: watched for its death
            }
            const Vector3 me = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
            const bool meOk = returned();
            for (auto *v : expose(remotes, ped, me, kMeleeReplicaReach, now, meOk)) {
                const Ped rp = v->ped;
                const int hp = ENTITY::GET_ENTITY_HEALTH(rp);
                const bool hpOk = returned();
                const bool flagged = damagedBy(rp, ped);
                // One punch, one hit (fix 0.2.43, melee_hits.hpp): a real fall of the health the game holds, named by the
                // game or on the melee target, at most one per MeleeHitGate::punchMs.
                if (v->gate.frame(hpOk ? hp : -1, flagged, target.valid() && target == rp, now)) {
                    alignas(16) uint64_t current[2] = {};
                    vh::invoke<uint64_t>(0x465FE2ABC5781BB4ull, ped, current, 0, FALSE);  // GET_CURRENT_PED_WEAPON
                    weapon = returned() ? static_cast<uint32_t>(current[0]) : 0u;
                    addHit(v->id, CombatObservation::melee, now);
                    ++meleeHits;
                }
                if (meleeNow && target.valid() && target == rp) ++swingsOnReplicas;
            }
            refill();
        }
        // Back to invincible 1.5 s after the last melee frame, or when the replica moved out of reach.
        for (auto it = vulnerable.begin(); it != vulnerable.end();) {
            if (now - it->seen > 1500 || !exists(it->ped)) {
                protectReplica(*it);
                it = vulnerable.erase(it);
            } else {
                ++it;
            }
        }
        return active || !vulnerable.empty();
    }

    /// The server's death: a short line under the game's own death screen with who killed the player, until the
    /// server's respawn notice (at most 30 s).
    bool drawDeathCard(const PresentationRecord *r, ULONGLONG now) const {
        if (!death::cardShows(r->combatFlags & PresentationRecord::downedMode, r->deathSerial, r->deathStamp, r->respawnedAt, now)) return false;
        const std::string title = r->killer[0] ? words::word(words::deathKilled, "{name}", r->killer) : words::word(words::deathDied);
        const unsigned secs = unsigned((now - r->deathStamp) / 1000);
        char sub[128];
        std::snprintf(sub, sizeof sub, "%s%s", words::word(words::deathRespawn), secs % 2 ? "." : "..");
        boxes::deathCard(title.c_str(), sub);
        return true;
    }
};
