// msix.interact, the game side (interact_records.hpp has the records and the rules, docs/developers/INTERACT.md the API).
// Included by vicehook_callback.cpp on the ViceHook script fiber, after NpcHost, ReplicaPeds, PromptBoard and scripted_anim_host.inl.
//   * the prompt: every frame the nearest target the player faces among what the server shows this player, one at a time;
//     a door, a pool table or furniture (PromptBoard::taken) goes first. A press is handed to the client once.
//   * reactions: the NPC turns to the player (its owner's game; the others follow its pose) and says one of the game's own
//     lines (every game, on its own copy). IN-GAME CHECK: TASK_TURN_PED_TO_FACE_ENTITY on a resident ped, and which speech
//     contexts PLAY_PED_AMBIENT_SPEECH_NATIVE takes: both are logged; a line the game refuses is silence, nothing else.
//   * clips (interact_clips.hpp): the player's and the person's arms at a handover, a nod at greet and nod. The person's only
//     in the game that runs them: a pose carries no clip, so other games see them turn and hear them.
class InteractHost {
    static constexpr uint64_t kClosestObject = 0xB6C9BC961EBC05DDull;  // GET_CLOSEST_OBJECT_OF_TYPE(Vector3, float, key, key, BOOL, BOOL)
    static constexpr std::uint64_t objectEveryMs = 400, pressEveryMs = 350, holdMs = InteractAttention::holdMs;
    static constexpr DWORD padKeys[4] = {VK_GAMEPAD_DPAD_RIGHT, VK_GAMEPAD_DPAD_LEFT, VK_GAMEPAD_DPAD_UP, VK_GAMEPAD_DPAD_DOWN};

    HeldChannel<InteractRecord> in_;
    RecordChannel<InteractPress> out_;
    bool outTried_{}, outOpen_{};
    InteractRecord r_{};
    InteractPick pick_;
    std::uint64_t serial_{}, pressedAt_{}, reactSeen_{};
    unsigned pressedOption_{};
    std::array<sixm::larp_input::FurnitureKey, InteractPrompt::maxOptions> keys_{};
    std::array<bool, InteractPrompt::maxOptions> padDown_{};
    struct Object { std::uint32_t n{}; Vector3 at{}; bool found{}; std::uint64_t next{}; };
    std::array<Object, InteractRecord::maxPrompts> objects_{};
    bool objectsFailed_{};
    ScriptedAnimNatives anims_;
    InteractClips<ScriptedAnimNatives> clips_;
    std::set<int> clipSaid_;
    InteractAttention attention_;
    InteractCalm calm_;
    std::map<std::uint64_t, InteractCalm::Why> calmSaid_;
    std::uint64_t facedAt_{};

    static bool yes(BOOL v) { return (uint32_t(v) & 0xFF) != 0; }
    static bool coords(const Entity &e, Vector3 &at) {
        at = ENTITY::GET_ENTITY_COORDS(e, FALSE);
        return returned() && std::isfinite(at.x) && std::isfinite(at.y) && std::isfinite(at.z);
    }
    void resetKeys() { for (auto &k : keys_) k.reset(); }

    /// The nearest object of the prompt's models, looked for every 0.4 s.
    bool object(const InteractPrompt &p, const Vector3 &me, std::uint64_t now, Vector3 &at) {
        if (objectsFailed_) return false;
        Object *o = nullptr;
        for (auto &e : objects_) if (e.n == p.n) { o = &e; break; }
        if (!o) for (auto &e : objects_) {
            bool used = false;
            for (std::uint32_t i = 0; i < r_.count; ++i) used = used || r_.prompts[i].n == e.n;
            if (!e.n || !used) { e = {}; e.n = p.n; o = &e; break; }
        }
        if (!o) return false;
        if (now >= o->next) {
            o->next = now + objectEveryMs;
            const bool before = o->found;
            o->found = false;
            float best = p.radius + 1.f;
            for (std::uint32_t i = 0; i < p.modelCount && i < InteractPrompt::maxModels; ++i) {
                // world_settled.hpp: not while the place streams in, not in a frame another host asked in, never after a
                // fault. Not asked: what was found before stays, and it is looked for again next time.
                if (!worldSettled().take(settled::interact, GetTickCount64())) {
                    o->found = before;
                    o->next = now + 100;
                    break;
                }
                const Entity e = vh::invoke<Entity>(kClosestObject, me, p.radius + 1.f, p.model[i], uint64_t(0), FALSE, FALSE);
                if (!returned()) {
                    worldSettled().failed();
                    objectsFailed_ = true;
                    logLine("SixM interact: GET_CLOSEST_OBJECT_OF_TYPE unavailable; prompts at objects are off");
                    return false;
                }
                Vector3 q{};
                const bool real = e.valid() && coords(e, q);
                closestObjectReturned("interact", p.model[i], real);
                if (!real) continue;
                const float d = std::hypot(q.x - me.x, q.y - me.y);
                if (d < best) best = d, o->at = q, o->found = true;
            }
        }
        at = o->at;
        return o->found;
    }
    void press(const InteractPrompt &p, unsigned option, std::uint64_t now) {
        if (now - pressedAt_ < pressEveryMs) return;
        pressedAt_ = now;
        pressedOption_ = option;
        if (!outTried_) { outTried_ = true; outOpen_ = out_.open(GetCurrentProcessId(), true); serial_ = now; }
        InteractPress out{};
        out.pid = GetCurrentProcessId();
        out.stamp = now;
        out.serial = ++serial_;
        out.n = p.n;
        std::memcpy(out.option, p.option[option].id, sizeof out.option);
        std::memcpy(out.label, p.option[option].label, sizeof out.label);
        const bool sent = outOpen_ && out_.transfer(out, true);
        char line[180];
        std::snprintf(line, sizeof line, "SixM interact: %s pressed at prompt %u option=%s%s", promptBoard.pad ? "pad" : "key", unsigned(p.n),
                      out.option, sent ? "" : " (not handed to the client)");
        logLine(line);
    }
    /// The game's own line for a reaction (whole context hashes, VISE ambient-speech-1.0.2.1); 0: none.
    static uint32_t lineOf(std::uint32_t kind) {
        switch (kind) {
        case InteractReact::greet: return 0x9C023ECAu;
        case InteractReact::refuse: return 0xA2BF3AD2u;
        case InteractReact::handover: return 0x697B520Fu;
        case InteractReact::bye: return 0x9AE2B3FCu;
        default: return 0;
        }
    }
    /// The request as the game's scripts fill it: 8-byte cells, the 16-byte entity spoken to from byte 0x2C.
    static bool speak(const Ped &ped, const Ped &to, uint32_t context) {
        alignas(16) unsigned char q[0x60]{};
        const auto put = [&](std::size_t at, const auto &v) { std::memcpy(q + at, &v, sizeof v); };
        put(0x10, context);
        put(0x18, std::int32_t(-1));
        put(0x1C, std::uint32_t(0xA7D938A5u));
        put(0x24, std::uint32_t(4));
        put(0x28, std::uint32_t(2));
        if (to.valid()) { put(0x2C, to.a); put(0x34, to.b); }
        put(0x40, std::uint64_t(0x0001010100000002ull));
        const BOOL ok = AUDIO::PLAY_PED_AMBIENT_SPEECH_NATIVE(ped, reinterpret_cast<Any>(q));
        return returned() && yes(ok);
    }
    /// Hands free: on foot, standing, alive, not aiming, no phone, no scenario. A native that does not answer counts as no.
    static bool handsFree(const Ped &ped, bool isMe) {
        const auto is = [](BOOL v) { return yes(v) || !returned(); };
        if (!yes(PED::IS_PED_ON_FOOT(ped)) || !returned()) return false;
        if (is(ENTITY::IS_ENTITY_DEAD(ped)) || is(PED::IS_PED_RAGDOLL(ped)) || is(TASK::IS_PED_GETTING_UP(ped)) || is(PED::IS_PED_SWIMMING(ped)) ||
            is(PED::IS_PED_FALLING(ped)) || is(PED::IS_PED_JUMPING(ped)) || is(PED::IS_PED_CLIMBING(ped)) || is(PED::IS_PED_IN_MELEE_COMBAT(ped)))
            return false;
        if (!isMe) return !is(PED::IS_PED_FLEEING(ped));
        const int index = PLAYER::GET_PLAYER_INDEX();
        return returned() && !is(PLAYER::IS_PLAYER_FREE_AIMING(index)) && !is(PED::IS_PED_USING_ANY_SCENARIO(ped, FALSE)) && !playerUsingPhone(ped);
    }
    void clips(bool busy, std::uint64_t now) {
        bool person = false;
        for (std::uint32_t i = 0; i < r_.count; ++i) person = person || (r_.prompts[i].n == pick_.shown() && r_.prompts[i].target == InteractPrompt::npc);
        clips_.warm(anims_, person);
        if (!clips_.busy()) return;
        const Ped me = PLAYER::PLAYER_PED_ID();
        if (!returned()) return;
        clips_.frame(anims_, me, now, [&](const Ped &ped, bool isMe) { return !(isMe && busy) && handsFree(ped, isMe); },
                     [&](bool isMe, anim::Step step, std::uint64_t ms) {
                         // What went wrong is said once; a clip that starts each time (how long it took is what the test looks at).
                         if (step == anim::Step::ended || (step != anim::Step::started && !clipSaid_.insert(int(step)).second)) return;
                         char line[140];
                         std::snprintf(line, sizeof line, "SixM interact: clip on %s: %s (%llu ms)", isMe ? "the player" : "the person", anim::nameOf(step),
                                       (unsigned long long)ms);
                         logLine(line);
                     });
    }
    static bool turnTo(const Ped &ped, const Ped &to, int ms) {
        ENTITY::FREEZE_ENTITY_POSITION(ped, FALSE);
        TASK::TASK_TURN_PED_TO_FACE_ENTITY(ped, to, ms, 0.f, 0.f, 0.f);
        return returned();
    }
    Ped playerPed(const RemoteReservations &remotes, std::uint64_t entity) const {
        return entity == r_.self ? PLAYER::PLAYER_PED_ID() : replicaPeds.resolve(remotes, entity);
    }
    /// Before anything else each frame: a fight behind an open page or while the player aims counts too.
    void fights(NpcHost &npcs, std::uint64_t now) {
        const auto is = [](BOOL v) { return yes(v) && returned(); };
        const Ped me = PLAYER::PLAYER_PED_ID();
        if (returned() && me.valid()) {
            const int index = PLAYER::GET_PLAYER_INDEX();
            const bool aims = returned() && is(PLAYER::IS_PLAYER_FREE_AIMING(index));
            calm_.player(now, aims || is(PED::IS_PED_SHOOTING(me)) || is(PED::IS_PED_IN_MELEE_COMBAT(me)));
        }
        std::map<std::uint64_t, InteractCalm::Why> said;
        for (std::uint32_t i = 0; i < r_.count; ++i) {
            const auto &p = r_.prompts[i];
            if (p.target != InteractPrompt::npc) continue;
            calm_.see(p.entity, now, npcs.mood(p.entity));
            const auto why = calm_.why(p.entity, now);
            const auto was = calmSaid_.find(p.entity);
            said[p.entity] = why;
            if (why == (was == calmSaid_.end() ? InteractCalm::Why::open : was->second)) continue;
            static constexpr const char *text[] = {"prompt back", "no prompt: the person is not calm", "no prompt: the player fights or aims",
                                                   "no prompt: the player hurt them"};
            char line[120];
            std::snprintf(line, sizeof line, "SixM interact: entity=%llu %s", (unsigned long long)p.entity, text[std::size_t(why)]);
            logLine(line);
        }
        calmSaid_.swap(said);
    }
    /// The player walked round somebody they deal with: that person follows with their body, four looks a second.
    void facing(const RemoteReservations &remotes, NpcHost &npcs, std::uint64_t now) {
        if (now - facedAt_ < 250) return;
        facedAt_ = now;
        attention_.each(now, [&](const InteractAttention::One &e) {
            const Ped ped = npcs.reactingPed(e.entity);
            if (!ped.valid() || !calm_.settled(e.entity, now)) return false;
            const Ped to = playerPed(remotes, e.to);
            Vector3 a{}, b{};
            if (!npcs.attend(e.entity, e.until)) return to.valid() && coords(to, b) && npcs.attendFrozen(e.entity, e.until, b.x, b.y);
            if (!to.valid() || !coords(ped, a) || !coords(to, b)) return false;
            const Vector3 f = ENTITY::GET_ENTITY_FORWARD_VECTOR(ped);
            if (!returned() || !InteractAttention::off(f.x, f.y, b.x - a.x, b.y - a.y)) return false;
            const bool ok = turnTo(ped, to, int(holdMs));
            char line[120];
            std::snprintf(line, sizeof line, "SixM interact: turns after the player entity=%llu ok=%d", (unsigned long long)e.entity, ok ? 1 : 0);
            logLine(line);
            return true;
        });
    }
    void reactions(const RemoteReservations &remotes, NpcHost &npcs, std::uint64_t now) {
        for (;;) {  // the oldest not played yet first
            const InteractReact *next = nullptr;
            for (const auto &e : r_.reacts)
                if (e.serial > reactSeen_ && (!next || e.serial < next->serial)) next = &e;
            if (!next) return;
            reactSeen_ = next->serial;
            if (!interactFresh(next->at, now, interactReactMs)) continue;
            const Ped ped = npcs.reactingPed(next->entity);
            calm_.see(next->entity, now, npcs.mood(next->entity));
            if (!ped.valid() || !calm_.settled(next->entity, now)) continue;  // no greeting out of a fight
            const Ped to = playerPed(remotes, next->to);
            attention_.hear(next->kind, next->entity, next->to, now);
            const auto until = now + (next->kind == InteractReact::bye ? 2500 : holdMs);
            const bool free = npcs.attend(next->entity, until);
            Vector3 b{};
            const bool frozen = !free && to.valid() && coords(to, b) && npcs.attendFrozen(next->entity, until, b.x, b.y);
            const bool owner = free || frozen;  // IN-GAME CHECK: the nod and the hand-over on somebody frozen
            if (next->kind == InteractReact::attend) continue;
            const bool turned = frozen || (free && to.valid() && turnTo(ped, to, next->kind == InteractReact::bye ? 1500 : int(holdMs)));
            clips_.react(next->kind, next->to == r_.self && to.valid() ? std::optional<Ped>(to) : std::nullopt,
                         owner ? std::optional<Ped>(ped) : std::nullopt, now);
            const uint32_t context = lineOf(next->kind);
            const bool said = context && speak(ped, to, context);
            char line[220];
            std::snprintf(line, sizeof line, "SixM interact: react entity=%llu kind=%u role=%s turn=%d speech=%08X accepted=%d",
                          (unsigned long long)next->entity, unsigned(next->kind), owner ? "owned" : "replica", turned ? 1 : 0, unsigned(context), said ? 1 : 0);
            logLine(line);
        }
    }

  public:
    /// From ViceHook's keyboard handler, before the frame: a tap shorter than a frame counts too.
    void key(DWORD vk, bool up, bool repeated, std::uint64_t now) {
        for (unsigned i = 0; i < InteractPrompt::maxOptions; ++i) {
            if (int(vk) == interactKeys[i]) keys_[i].event(!up, repeated, now);
            if (vk == padKeys[i]) { padDown_[i] = !up; keys_[i].event(!up, repeated, now); }
        }
    }
    void keysElsewhere() { resetKeys(); }  ///< typed into a page or the chat
    /// Whether the option on this letter is offered now (G also gets into other players' cars, vehicle_host.inl).
    bool offers(int vk) const {
        for (std::uint32_t i = 0; i < r_.count; ++i)
            for (std::uint32_t k = 0; r_.prompts[i].n == pick_.shown() && k < r_.prompts[i].options; ++k)
                if (interactKeys[r_.prompts[i].option[k].slot] == vk) return true;
        return false;
    }

    /// Every frame. `blocked`: a page, the menu, chat or phone has the keys, or the player is down. `keyboard`: the game's
    /// window has the keyboard, no modifier held. `busy`: no clip on the player (down, in the creator, another clip). padBlock:
    /// set when the game must not see the D-pad now.
    bool frame(const CharacterCapture &capture, const RemoteReservations &remotes, NpcHost &npcs, bool blocked, bool keyboard, bool busy,
               bool &padBlock) {
        const auto now = GetTickCount64();
        const auto pid = GetCurrentProcessId();
        if (!in_.available(pid)) r_ = {};
        else (void)in_.read(pid, r_);
        const bool usable = r_.version == 1 && r_.pid == pid && interactFresh(r_.stamp, now, interactLeaseMs) &&
                            r_.count <= r_.prompts.size() && permittedNow();
        if (!usable) {
            pick_.clear();
            resetKeys();
            clips_.clear(anims_);
            attention_.clear();
            if (!r_.pid) calm_.clear();
            if (!r_.pid) reactSeen_ = 0;  // the client went: a new one counts from the server's next number
            return false;
        }
        if (!r_.reactCount) reactSeen_ = 0;  // another server counts from one again
        fights(npcs, now);
        reactions(remotes, npcs, now);
        facing(remotes, npcs, now);
        clips(busy, now);
        const auto none = [&] { pick_.clear(); resetKeys(); return r_.count != 0; };
        if (!r_.count) return none();
        if (blocked || !capture.available || promptBoard.taken(now)) return none();
        const Ped ped = PLAYER::PLAYER_PED_ID();
        Vector3 at{};
        if (!returned() || !ped.valid() || !coords(ped, at)) return none();
        InteractPick::Me me{at.x, at.y, at.z, 0.f, 1.f, false};
        me.vehicle = yes(PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE)) && returned();
        const Vector3 forward = ENTITY::GET_ENTITY_FORWARD_VECTOR(ped);
        if (returned())
            if (const float len = std::hypot(forward.x, forward.y); std::isfinite(len) && len > 0.01f) me.fx = forward.x / len, me.fy = forward.y / len;
        const int index = PLAYER::GET_PLAYER_INDEX();
        if (returned() && !me.vehicle && yes(PLAYER::IS_PLAYER_FREE_AIMING(index)) && returned()) return none();
        pick_.begin();
        for (std::uint32_t i = 0; i < r_.count; ++i) {
            const auto &p = r_.prompts[i];
            Vector3 q{p.x, p.y, p.z};
            if (!p.options || p.options > InteractPrompt::maxOptions) continue;
            bool keysOk = true;
            for (std::uint32_t k = 0; k < p.options; ++k) keysOk = keysOk && p.option[k].slot < InteractPrompt::maxOptions;
            if (!keysOk) continue;
            if (p.target == InteractPrompt::npc) {
                const Ped who = npcs.reactingPed(p.entity);
                if (!who.valid() || calm_.why(p.entity, now) != InteractCalm::Why::open || !coords(who, q)) continue;
            } else if (p.target == InteractPrompt::player) {
                if (calm_.playerFights(now)) continue;
                const Ped who = replicaPeds.resolve(remotes, p.entity);
                if (!who.valid() || !coords(who, q)) continue;
            } else if (p.target == InteractPrompt::models) {
                if (!object(p, at, now, q)) continue;
                q.z = at.z;  // a cash machine's origin may be at its foot or on the wall
            }
            (void)pick_.offer(me, p.n, q.x, q.y, q.z, p.radius, p.height, p.vehicle);
        }
        const std::uint32_t was = pick_.shown(), n = pick_.end();
        if (n != was) resetKeys();
        if (!n) return none();
        const InteractPrompt *p = nullptr;
        for (std::uint32_t i = 0; i < r_.count; ++i) if (r_.prompts[i].n == n) p = &r_.prompts[i];
        for (unsigned k = 0; k < InteractPrompt::maxOptions; ++k) {
            const bool down = (keyboard && (GetAsyncKeyState(interactKeys[k]) & 0x8000)) || padDown_[k];
            const int option = interactAt(*p, k);
            if (keys_[k].frame(option >= 0, down, now)) press(*p, unsigned(option), now);
        }
        // Right alone is the game's own context button; the other arrows do something else there.
        padBlock = promptBoard.pad && (p->options > 1 || p->option[0].slot != 0) && !me.vehicle;
        promptOptions(*p, now - pressedAt_ < 160 ? int(pressedOption_) : -1);
        return true;
    }
};
InteractHost *interactHost = nullptr;  // the callback's, for uiKey (set in callback(), on the script fiber)
