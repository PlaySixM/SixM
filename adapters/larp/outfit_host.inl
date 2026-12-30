// SixM Online outfits, the game side. Included by vicehook_callback.cpp on the ViceHook script fiber, after
// CreatorHost, RemoteReservations and ReplicaPeds. The routines, the gate and the wardrobe's rules are model_looks.hpp's;
// the outfits of each person are creator_outfits.hpp's (generated from the game's ped catalogues).
//
// Who wears what (only the server's word, shared/presentation.hpp):
//   * the player: the look's outfit (online.look -> PresentationRecord lookOutfit) while the player is that person;
//     after a creator Save, the outfit saved with it until the server's online.look arrives;
//   * the creator's preview person (or the player while the creator shows them as they are): the Outfit row's choice
//     (CreatorControl::outfit), live;
//   * every other player's replica: online.outfits (PresentationRecord peerOutfits), matched by the replica's network
//     entity as body shape is, and only while the replica's ped is the outfit's person (its model).
// A ped without an outfit is left as the game made it. Nothing is read or called before someone has an outfit; then the
// build gate runs once, and a fault in a game routine switches outfits off for the session (one line in ViceHook.log).
// Evidence lines (ViceHook.log): "SixM outfit: <who> in look N (id X) for outfit Y of <model> after T ms ...; the game
// reports Z" for each dressing, "... not put on: <why>" for each failure.
class OutfitHost {
    static constexpr uint64_t kEntityModel = 0x6DEF2C9A2589560Cull;     // GET_ENTITY_MODEL (64-bit key)
    static constexpr uint64_t kEquippedOutfit = 0xC876053467457493ull;  // _GET_EQUIPPED_OUTFIT_FOR_PED
    // The wardrobe dresses the lowest key first and a lower key waiting makes a running dressing step aside: the player,
    // the preview person, other players' replicas, then NPCs. 0.2.43 fix (two-client test 2026-12-18): NPCs had
    // the lower bit (0x4000...) and every shared pedestrian and driver went before another player, who showed in the
    // game's default clothes for 26 s. NPCs now share what is left (one dressing at a time, after every replica).
    static constexpr uint64_t keyPlayer = 1, keyPreview = 2;
    static constexpr uint64_t keyRemote = 0x4000000000000000ull;        // | network entity
    static constexpr uint64_t keyNpc = 0x8000000000000000ull;           // | NPC entity (shared pedestrians, npc_host.inl)
    static_assert(keyPreview < keyRemote && keyRemote < keyNpc, "players before NPCs");

    static uint64_t modelOf(const Ped &p) {
        if (!p.valid()) return 0;
        const auto key = vh::invoke<uint64_t>(kEntityModel, p);
        return returned() ? key : 0;
    }
    static bool exists(const Ped &p) { return p.valid() && ENTITY::DOES_ENTITY_EXIST(p) && returned(); }
    static Ped me() {
        const auto p = PLAYER::PLAYER_PED_ID();
        return returned() ? p : Ped{};
    }

    // The game, as model_looks::Dresser and Wardrobe use it.
    struct Game {
        model_looks::ImageLooks img{};
        int target(const Ped &p, model_looks::Target &t) {
            if (!exists(p)) return 0;
            uint64_t ped = 0, info = 0, record = 0;
            if (!img.resolve(p.a, p.b, ped)) return -1;
            if (!ped || !img.read(ped + model_looks::modelInfoOffset, &info, 8) || !info) return 0;
            uint32_t number = 0, filed = 0;
            const int r = img.model(modelOf(p), number, record);
            if (r < 0) return -1;
            if (!r || record != info) return 0;  // the ped's own model only
            if (!img.read(record + model_looks::filedOffset, &filed, 4)) filed = 0;
            t = {ped, record, number, filed};
            return 1;
        }
        int key(const model_looks::Target &t, int index, uint8_t *k) { return img.look(t.number, uint32_t(index), k); }
        int request(const uint8_t *k) { return img.request(k); }
        int resident(const uint8_t *k) { return img.resident(k); }
        int same(const Ped &p, const model_looks::Target &t, uint64_t &ped) {
            ped = 0;
            if (!exists(p)) return 0;
            if (!img.resolve(p.a, p.b, ped)) return -1;
            uint64_t info = 0;
            return ped && img.read(ped + model_looks::modelInfoOffset, &info, 8) && info == t.record ? 1 : 0;
        }
        int dress(uint64_t ped, const uint8_t *k) { return img.dress(ped, k); }
        uint32_t equipped(const Ped &p) {
            if (!exists(p)) return 0;
            const int v = vh::invoke<int>(kEquippedOutfit, p);
            return returned() ? uint32_t(v) : 0u;
        }
    } game;
    std::unique_ptr<model_looks::Wardrobe<Game, Ped>> wardrobe;
    int state{};  // 0 unchecked, 1 on, -1 off
    ULONGLONG nextWants{};
    // 0.2.43 fix: replicas kept invisible until dressed (DressHold, remote_lease.hpp), by network entity.
    struct Held { Ped ped{}; DressHold hold{}; bool hidden{}; ULONGLONG lastSeen{}; };
    std::map<uint64_t, Held> holds;
    unsigned heldShown{}, heldTimedOut{};
    VisibilityWatch visibility;  // owner's live test fix: no replica stays hidden past its hold
    static void setHidden(const Ped &ped, bool hide) {
        if (!exists(ped)) return;
        if (hide) ENTITY::SET_ENTITY_ALPHA(ped, 0, FALSE);
        else ENTITY::RESET_ENTITY_ALPHA(ped);
    }
    bool dressedNow(uint64_t key, const Ped &ped) const {
        const auto *s = wardrobe ? wardrobe->subject(key) : nullptr;
        return s && s->want.ped == ped && s->phase == model_looks::Wardrobe<Game, Ped>::State::done;
    }
    /// Every pass: each replica of this game, its hold (hidden until dressed, at most DressHold::holdMs).
    void holdReplicas(const RemoteReservations &remotes, ULONGLONG now, const RemoteWeaponsV1 *combat) {
        std::set<uint64_t> seen;
        const Ped self = me();
        remotes.forEachReplicaIdentity([&](const RemoteIdentity &id, uint64_t, const Vector3 &, uint64_t) {
            const uint64_t entity = id.entity;
            if (!entity) return;
            const Ped ped = replicaPeds.resolve(remotes, entity);
            if (!ped.valid() || ped == self) return;
            seen.insert(entity);
            auto &h = holds[entity];
            h.lastSeen = now;
            if (!(h.ped == ped)) {  // a new body (a swap, a re-creation): held again
                h.ped = ped;
                h.hold.reset();
                h.hidden = false;
            }
            const bool dressed = state > 0 && dressedNow(keyRemote | entity, ped);
            const bool urgent = !h.hold.shown && !dressed && combat && combat->combatVisible(entity, id.generation);
            const bool hide = h.hold.hidden(dressed, now, urgent ? 0 : DressHold::holdMs);
            if (hide) setHidden(ped, true);  // every pass: the game's own fade-in or a repair must not show it
            else if (h.hidden || urgent) {
                setHidden(ped, false);
                char line[160];
                std::snprintf(line, sizeof line, "SixM outfit: replica entity=%llu shown after %llu ms (%s)", (unsigned long long)entity,
                              (unsigned long long)(now - h.hold.since), dressed ? "dressed" : urgent ? "combat priority" : "not dressed yet: time limit");
                logLine(line);
                if (!urgent) ++(dressed ? heldShown : heldTimedOut);
            }
            h.hidden = hide;
            // Owner's live test audit: a replica hidden longer than its hold allows, or hidden while its hold says shown
            // (a hold forgotten while the ped lived on, a new hold on a ped left at alpha 0), is shown again and logged.
            const VisibilityWatch::Key k{ped.a, ped.b};
            if (visibility.due(k, now)) {
                const int alpha = ENTITY::GET_ENTITY_ALPHA(ped);
                const bool aOk = returned();
                const BOOL visible = aOk ? ENTITY::IS_ENTITY_VISIBLE(ped) : TRUE;
                if (aOk && returned()) {
                    const auto v = visibility.observe(k, alpha < 255 || !(uint32_t(visible) & 0xFF), hide, DressHold::holdMs + 2000, now);
                    if (v.unhide) {
                        ENTITY::RESET_ENTITY_ALPHA(ped);
                        ENTITY::SET_ENTITY_VISIBLE(ped, TRUE);
                        if (hide) h.hold.shown = true, h.hidden = false;  // too long: not held again for this body
                        if (v.log) {
                            char line[200];
                            std::snprintf(line, sizeof line, "SixM outfit: replica entity=%llu unhidden (%s, %llu ms, alpha %d)",
                                          (unsigned long long)entity, VisibilityWatch::text(v.why), (unsigned long long)v.hiddenMs, alpha);
                            logLine(line);
                        }
                    }
                }
            }
        });
        visibility.forget(now);
        // Review fix 13: kept DressHold::forgetMs after last seen (an unresolved pass is not a new replica).
        for (auto it = holds.begin(); it != holds.end();)
            it = seen.count(it->first) || !DressHold::forget(it->second.lastSeen, now) ? std::next(it) : holds.erase(it);
        dressHeldEntities.clear();
        for (const auto &[entity, h] : holds)
            if (h.hidden && seen.count(entity)) dressHeldEntities.insert(entity);
    }

    static const char *name(uint64_t key) {
        return key == keyPlayer ? "the player" : key == keyPreview ? "the creator's preview person" : (key & keyRemote) ? "a replica" : "an NPC";
    }
    bool ready() {
        if (state) return state > 0;
        state = -1;
        game.img.base = reinterpret_cast<uint64_t>(getGameBase());
        if (const char *why = model_looks::gate(game.img, game.img.base)) {
            char line[200];
            std::snprintf(line, sizeof line, "SixM outfit: off: %s (players are dressed as the game picks)", why);
            logLine(line);
            return false;
        }
        wardrobe = std::make_unique<model_looks::Wardrobe<Game, Ped>>(game);
        wardrobe->names(&OutfitHost::name);
        state = 1;
        logLine("SixM outfit: on (game build 1.0.2.1; the game's whole-look dressing, as Kerosene's Character Looks)");
        return true;
    }
    // What `key` should wear: `outfit` of person `model` on `ped`, when the ped is that person and the outfit theirs.
    void want(uint64_t key, const Ped &ped, uint64_t model, uint32_t outfit) {
        const uint32_t *first = nullptr;
        const size_t n = outfit && model ? creatorOutfits(model, &first) : 0;
        if (!n || !ped.valid() || modelOf(ped) != model) {
            wardrobe->forget(key);
            return;
        }
        wardrobe->want(key, {ped, model, outfit, first, n});
    }

  public:
    /// 0.2.43 smooth replicas (NpcHost::holdForDress): shared NPC `entity`'s ped `ped` wears its look now, or nothing will
    /// dress it here (outfits off or failed): it is then shown at once.
    bool npcDressed(uint64_t entity, const Ped &ped) const {
        if (state < 0 || (state > 0 && !wardrobe)) return true;
        const auto *s = wardrobe ? wardrobe->subject(keyNpc | entity) : nullptr;
        using St = model_looks::Wardrobe<Game, Ped>::State;
        return s && s->want.ped == ped && (s->phase == St::done || s->phase == St::failed);
    }
    /// The player wears the server's outfit, or never will (none, another person's, outfits off, given up on).
    bool playerSettled(const PresentationRecord &rec) const {
        const uint32_t *first = nullptr;
        if (state < 0 || !rec.lookModel || !rec.lookOutfit || !creatorOutfits(rec.lookModel, &first)) return true;
        const Ped self = me();
        if (modelOf(self) != rec.lookModel) return true;  // CreatorHost::lookPending says whether that person still comes
        using St = model_looks::Wardrobe<Game, Ped>::State;
        const auto *s = wardrobe ? wardrobe->subject(keyPlayer) : nullptr;
        return s && s->want.ped == self && (s->phase == St::done || s->phase == St::failed);
    }
    static constexpr uint64_t playerKey = keyPlayer, previewKey = keyPreview, remoteKey = keyRemote;
    /// The look of `key` (piece_host.inl): true while it wears one here (dressings: how many times it went on so far).
    /// settled: the look is on, or given up on (not waiting to go on or going on now).
    bool wears(uint64_t key, uint32_t &dressings, bool &settled) const {
        dressings = 0;
        settled = true;
        const auto *s = wardrobe ? wardrobe->subject(key) : nullptr;
        if (!s) return false;
        dressings = s->dressings;
        settled = s->phase == model_looks::Wardrobe<Game, Ped>::State::done || s->phase == model_looks::Wardrobe<Game, Ped>::State::failed;
        return true;
    }
    /// Puts `key`'s look on again (a piece taken away: the person's own clothes come back). False when it wears none.
    bool redress(uint64_t key) { return wardrobe && wardrobe->redress(key); }
    void update(const PresentationRecord *rec, const RemoteReservations &remotes, const CreatorHost &creator, const RemoteWeaponsV1 *combat) {
        const ULONGLONG now = GetTickCount64();
        holdReplicas(remotes, now, combat);
        if (state < 0) return;
        if (now >= nextWants) {
            nextWants = now + 250;
            Ped preview{};
            uint32_t previewOutfit = 0;
            const bool previewing = creator.previewOutfit(preview, previewOutfit);
            uint64_t holdModel = 0;
            uint32_t playerOutfit = 0;
            uint64_t playerModel = 0;
            if (creator.savedOutfit(holdModel, playerOutfit)) playerModel = holdModel;
            else if (rec && rec->lookRevision) playerModel = rec->lookModel, playerOutfit = rec->lookOutfit;
            bool any = (previewing && previewOutfit) || (playerModel && playerOutfit) || wardrobe;
            if (rec)
                for (const auto &o : rec->peerOutfits) any |= o.session && o.entity && o.outfit;
            if (npcHost) npcHost->forEachDressable([&](uint64_t, const Ped &, uint64_t, uint32_t outfit) { any |= outfit != 0; });
            if (trafficHost) trafficHost->forEachDressable([&](uint64_t, const Ped &, uint64_t, uint32_t outfit) { any |= outfit != 0; });
            if (!any || !ready()) return;
            const Ped self = me();
            if (previewing && preview == self) {
                want(keyPlayer, self, modelOf(self), previewOutfit);  // the creator shows the player as they are
                wardrobe->forget(keyPreview);
            } else {
                if (previewing) want(keyPreview, preview, modelOf(preview), previewOutfit);
                else wardrobe->forget(keyPreview);
                want(keyPlayer, self, playerModel, playerOutfit);
            }
            std::set<uint64_t> seen;
            remotes.forEachReplica([&](uint64_t entity, uint64_t, const Vector3 &, uint64_t) {
                uint64_t model = 0;
                uint32_t outfit = 0;
                if (!entity || !rec || !peerOutfitOf(*rec, entity, model, outfit)) return;
                const Ped ped = replicaPeds.resolve(remotes, entity, {preview});
                if (!ped.valid() || ped == self) return;
                seen.insert(keyRemote | entity);
                want(keyRemote | entity, ped, model, outfit);
            });
            // Shared pedestrians: each live NPC in its look (npc_host.inl; WorldEntityV1::look is the outfit's index).
            if (npcHost)
                npcHost->forEachDressable([&](uint64_t entity, const Ped &ped, uint64_t model, uint32_t outfit) {
                    if (!outfit || !ped.valid() || ped == self || (entity & (keyRemote | keyNpc))) return;
                    seen.insert(keyNpc | entity);
                    want(keyNpc | entity, ped, model, outfit);
                });
            // Shared traffic: each seated driver in its outfit (traffic_host.inl). Car entity ids share the NPC key space
            // with pedestrians (one server id space, never the same id).
            if (trafficHost)
                trafficHost->forEachDressable([&](uint64_t entity, const Ped &ped, uint64_t model, uint32_t outfit) {
                    if (!outfit || !ped.valid() || ped == self || (entity & (keyRemote | keyNpc))) return;
                    seen.insert(keyNpc | entity);
                    want(keyNpc | entity, ped, model, outfit);
                });
            wardrobe->forgetUnless([&](uint64_t key) { return !(key & (keyRemote | keyNpc)) || seen.count(key); });
        }
        if (wardrobe && !wardrobe->step(now, [](const char *line) { logLine(line); })) {
            state = -1;
            wardrobe.reset();
            logLine("SixM outfit: a fault in the game's look routines; outfits are off for this session");
        }
    }
};
