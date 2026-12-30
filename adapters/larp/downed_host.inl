// Roleplay opt-in only. A held, living local character uses the same native
// knockout as the remote state viewer. No resurrection, screen, camera or
// persistent player-control changes. If the engine already committed a death
// the story sequence may still run. Never try to abort it from this fiber.
class DownedHost {
    Ped owner{};
    uint64_t session{}, nextKnock{}, retryAt{}, nextContext{};
    bool configured{}, protectedInjury{}, posed{}, channelReady{};
    int knockoutHealth{};
    injury::Context context{};
    injury::Hold hold{};
    RecordChannel<injury::Observation> channel;
    static bool yes(BOOL b) { return (uint32_t(b) & 255u) != 0; }
    // Kerosene's sandbox and the replica viewer observe a knockout forcing
    // the ped to 10 HP on the next frame. Undo only that task's known drop.
    void restoreKnockoutHealth() {
        if (!knockoutHealth) return;
        const int hp = ENTITY::GET_ENTITY_HEALTH(owner);
        if (returned() && hp == 10 && knockoutHealth > hp)
            ENTITY::SET_ENTITY_HEALTH(owner, knockoutHealth, Entity{}, FALSE, FALSE);
        knockoutHealth = 0;
    }
    void rise() {
        if (!posed) return;
        posed = false;
        if (yes(ENTITY::IS_ENTITY_DEAD(owner)) || !returned() ||
            yes(PED::IS_PED_IN_ANY_VEHICLE(owner, FALSE, FALSE, FALSE)) || !returned()) return;
        if (yes(PED::IS_PED_RAGDOLL(owner)) && returned()) TASK::CLEAR_PED_TASKS(owner, FALSE, FALSE);
    }
    void release() {
        if (!owner.valid()) return;
        const auto current = PLAYER::PLAYER_PED_ID();
        if (returned() && current == owner) {
            restoreKnockoutHealth();
            rise();
            if (protectedInjury) PED::_0x3AF3ADE13DC2D490(owner, TRUE);
        }
        owner = {};
        knockoutHealth = 0;
        context = {};
        hold = {};
        configured = protectedInjury = posed = false;
        session = nextKnock = nextContext = 0;
    }
    void noteContext(uint64_t now, bool inCar) {
        if (inCar) context.drove = now;
        if (yes(PED::IS_PED_FALLING(owner)) && returned()) context.fell = now;
        if (yes(FIRE::IS_ENTITY_ON_FIRE(owner)) && returned()) context.burned = now;
        if (yes(PED::IS_PED_SWIMMING_UNDER_WATER(owner)) && returned()) context.submerged = now;
        nextContext = now + 150;
    }
    injury::Cause reason(uint64_t now, bool dead) const {
        bool car = false, other = false;
        if (dead) {
            const auto source = PED::GET_PED_SOURCE_OF_DEATH(owner);
            if (returned() && source.valid() && source != owner && yes(ENTITY::DOES_ENTITY_EXIST(source)) && returned()) {
                car = yes(ENTITY::IS_ENTITY_A_VEHICLE(source)) && returned();
                other = !car && yes(ENTITY::IS_ENTITY_A_PED(source)) && returned() &&
                        !yes(PED::IS_PED_A_PLAYER(source)) && returned();
            }
        }
        return context.cause(now, car, other);
    }
  public:
    bool active() const { return owner.valid() && hold.active(GetTickCount64()); }
    void update(const CharacterCapture &capture, const PresentationRecord *r, uint64_t now) {
        const bool enabled = r && (r->combatFlags & PresentationRecord::downedMode) &&
                             (r->flags & PresentationRecord::gameHealth) && r->healthRevision && r->health >= 0.f;
        if (!enabled || !capture.available || session != r->session || owner != capture.last) release();
        if (!enabled || !capture.available) return;
        const auto me = PLAYER::PLAYER_PED_ID();
        if (!returned() || !me.valid() || me != capture.last) return;
        owner = me;
        session = r->session;
        restoreKnockoutHealth();
        if (!channelReady && now >= retryAt) {
            channel.close();
            channelReady = channel.open(GetCurrentProcessId(), true);
            retryAt = now + 2000;
        }
        const bool dead = yes(ENTITY::IS_ENTITY_DEAD(me));
        if (!returned()) return;
        if (channelReady && !configured && !dead) {
            // Vise profile 1.0.2.1 identifies SET_PED_DIES_WHEN_INJURED.
            // ViceHook confirms its (Entity, BOOL) signature. [untested] on the local body.
            PED::_0x3AF3ADE13DC2D490(me, FALSE);
            protectedInjury = returned();
            configured = true;
            logLine(protectedInjury ? "SixM downed: native injury policy requested" : "SixM downed: native injury policy unavailable");
        }
        const bool inCar = yes(PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE));
        const bool seatKnown = returned();
        const bool confirmed = injury::down(true, r->healthRevision, r->health);
        bool fatal = false, readable = true;
        if (!confirmed && !dead) {
            fatal = yes(PED::IS_PED_FATALLY_INJURED(me));
            readable = returned();
            if (readable && !fatal) {
                fatal = yes(TASK::IS_PED_IN_WRITHE(me));
                readable = returned();
            }
        }
        if (!confirmed && (now >= nextContext || fatal || dead)) noteContext(now, seatKnown && inCar);
        if (hold.sample(now, confirmed, channelReady && readable, fatal, dead, r->respawnedAt)) {
            injury::Observation report{GetCurrentProcessId(), capture.interval, r->healthRevision, reason(now, dead),
                                       session, capture.record.epoch, now, r->health};
            if (!channel.transfer(report, true)) {
                hold.pendingUntil = 0;
                hold.armed = true;
            } else logLine("SixM downed: local injury observed");
        }
        if (!hold.active(now)) { rise(); nextKnock = 0; }
    }
    // Only the server may initiate a knockout. Wait until the local shield
    // was applied, never run the task on a seated or already falling actor.
    void pose(uint64_t now) {
        if (!hold.server || !owner.valid() || now < nextKnock || !playerShield.on()) return;
        const auto me = PLAYER::PLAYER_PED_ID();
        if (!returned() || me != owner || yes(ENTITY::IS_ENTITY_DEAD(me)) || !returned() ||
            yes(PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE)) || !returned()) return;
        nextKnock = now + 1200;
        if (yes(PED::IS_PED_RAGDOLL(me)) || !returned() || yes(TASK::IS_PED_IN_WRITHE(me)) || !returned() ||
            yes(ENTITY::IS_ENTITY_IN_AIR(me)) || !returned() || yes(ENTITY::IS_ENTITY_IN_WATER(me)) || !returned()) return;
        const int hp = ENTITY::GET_ENTITY_HEALTH(me);
        if (!returned() || hp <= 0) return;
        TASK::TASK_KNOCKED_OUT(me, 0, FALSE);
        posed = returned();
        if (posed) knockoutHealth = hp;
    }
    // Frame-local locks leave camera, pause, chat and the menu available.
    bool controls(const CharacterCapture &capture) const {
        if (!active() || !capture.available || owner != capture.last) return false;
        const auto player = PLAYER::GET_PLAYER_INDEX();
        if (returned() && player >= 0) PLAYER::DISABLE_PLAYER_FIRING(Any(player), TRUE);
        static constexpr const char *inputs[] = {
            "INPUT_MOVE_LR", "INPUT_MOVE_UD", "INPUT_SPRINT", "INPUT_JUMP", "INPUT_DUCK", "INPUT_ENTER", "INPUT_VEH_EXIT",
            "INPUT_ATTACK", "INPUT_AIM", "INPUT_MELEE_ATTACK_LIGHT", "INPUT_MELEE_ATTACK_HEAVY", "INPUT_COVER",
            "INPUT_VEH_ACCELERATE", "INPUT_VEH_BRAKE", "INPUT_VEH_MOVE_LR", "INPUT_VEH_MOVE_UD", "INPUT_VEH_ATTACK"
        };
        static const auto controls = [] {
            std::array<uint32_t, std::size(inputs)> result{};
            for (size_t i = 0; i < result.size(); ++i) {
                uint32_t hash{};
                for (const char *s = inputs[i]; *s; ++s) {
                    hash += uint32_t(*s >= 'A' && *s <= 'Z' ? *s + ('a' - 'A') : *s);
                    hash += hash << 10;
                    hash ^= hash >> 6;
                }
                hash += hash << 3;
                hash ^= hash >> 11;
                result[i] = hash + (hash << 15);
            }
            return result;
        }();
        for (auto key : controls) PAD::DISABLE_CONTROL_ACTION(0, Hash(key), TRUE);
        return true;
    }
};
