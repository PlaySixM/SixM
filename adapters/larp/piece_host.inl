// SixM Online creator pieces, the game side (0.2.42). Included by vicehook_callback.cpp on the ViceHook script fiber,
// after OutfitHost. The routines, the gate and each piece's plan are piece_looks.hpp's; the pieces are
// creator_pieces.hpp's (generated from the game's clothing catalogue).
//
// Who wears what (only the server's word, as outfits; the keys are OutfitHost's so the two agree on who is who):
//   * the player: the look's pieces (online.look -> PresentationRecord lookPieces); after a creator Save, the pieces
//     saved with it until the server's online.look arrives;
//   * the creator's preview person (or the player while the creator shows them as they are): the menu's pieces, live;
//   * every other player's replica: online.outfits (PresentationRecord peerPieces), by network entity.
// Pieces go on over the person's outfit: after OutfitHost dressed the ped (its dressings count moves), all of them go on
// again. A change puts the new pieces on and takes what is no longer wanted off by item; only a slot back to the person's
// own clothes has OutfitHost dress the whole look again first. Somebody it does not dress (the story character) gets the
// clothes they had on before SixM's first piece back (piece_looks.hpp ownClothes), and only then the costume comes off.
// One piece at a time over all peds (player, preview, replicas in that order), a step per frame. A ped whose pieces are
// on is checked every 2 s: a wanted piece the game took off (a respawn, a reload) puts them all on again (at most 5 times
// a minute). Evidence lines (ViceHook.log): "SixM pieces: <who>: <item> <name> on ..." / "... not put on: <why>".
class PieceHost {
    using Pieces = look::Pieces;
    static constexpr uint64_t kEntityModel = 0x6DEF2C9A2589560Cull;  // GET_ENTITY_MODEL (64-bit key)
    static constexpr ULONGLONG kLoadMs = 6000, kAskEveryMs = 1000, kSettleMs = 350, kCheckEveryMs = 2000;

    static uint64_t modelOf(const Ped &p) {
        if (!p.valid()) return 0;
        const auto key = vh::invoke<uint64_t>(kEntityModel, p);
        return returned() ? key : 0;
    }
    static Ped me() {
        const auto p = PLAYER::PLAYER_PED_ID();
        return returned() ? p : Ped{};
    }

    struct Subject {
        Ped ped{};
        uint64_t model{};
        Pieces asked{};             // the server's (or the menu's) word; `want` is that on this body (fittedTo)
        Pieces fitted{};
        char body{};                // 'm', 'f', 0 not known yet
        std::set<uint32_t> barred;  // pieces that knocked the look's clothes off: never put on again with this look
        Pieces want{}, on{};        // what the server (or the menu) wants; what SixM has put on since the look last went on
        uint32_t dressings{};       // OutfitHost's count when `on` was started
        bool waiting{};             // OutfitHost dresses the whole look again first (until waitUntil at most)
        bool settled{true};         // OutfitHost is not putting the look on now (pieces wait while it does)
        std::set<uint32_t> failed;  // pieces that did not go on: not counted as gone by the check
        ULONGLONG waitUntil{};
        std::set<uint32_t> back;    // their own clothes going on again
        std::vector<uint32_t> drop; // SixM's items to take off once those are on
        std::vector<piece_looks::Step> steps;
        size_t next{};
        ULONGLONG nextCheck{};
        std::deque<ULONGLONG> redos;
    };
    std::map<uint64_t, Subject> subjects;

    // What a person nobody dresses had on before SixM's first piece (ownClothes), until it is all back on them.
    struct Own { Ped ped{}; uint64_t model{}; std::vector<piece_looks::Worn> clothes; int tries{}; ULONGLONG next{}; };
    std::vector<Own> owns;
    static constexpr int kDropCategory = -2;  // a step: take `drop` off, the own clothes are on
    static constexpr int kOwnTries = 3;
    Own *ownOf(const Ped &ped, uint64_t model) {
        for (auto &o : owns)
            if (o.ped == ped && o.model == model) return &o;
        return nullptr;
    }
    /// Before the first piece goes on: false while the ped isn't there yet. A list that can't be read is remembered as empty
    /// (the pieces go on as before).
    bool rememberOwn(const Subject &s) {
        if (ownOf(s.ped, s.model)) return true;
        uint64_t ped = 0;
        bool ok = false;
        if (!cped(s.ped, ped)) return false;
        const auto w = worn(ped, ok);
        owns.push_back({s.ped, s.model, ok ? piece_looks::ownClothes(w) : std::vector<piece_looks::Worn>{}});
        return true;
    }
    /// Their own clothes first, then SixM's items (`drop`) off; the look's own steps follow. False: nothing of theirs is known.
    bool giveBack(Subject &s, const Pieces &p, std::vector<uint32_t> drop) {
        const Own *o = ownOf(s.ped, s.model);
        uint64_t ped = 0;
        bool ok = false;
        if (!o || !cped(s.ped, ped)) return false;
        const auto w = worn(ped, ok);
        if (!ok) return false;
        const auto items = piece_looks::ownToPutBack(o->clothes, w, p);
        if (items.empty()) return false;
        s.back = {items.begin(), items.end()};
        s.drop = std::move(drop);
        return true;
    }

    // The piece going on now.
#pragma warning(push)
#pragma warning(disable : 4324)  // the key is 16-aligned on purpose (the game reads it with aligned loads)
    struct Job {
        uint64_t key{};
        piece_looks::Step step{};
        int phase{};                 // 0 key, 1 loading, 2 put on, 3 settle
        alignas(16) uint8_t k[16]{};
        ULONGLONG started{}, nextAsk{}, settleAt{}, kitWait{};
        int asks{};
        std::vector<piece_looks::Worn> before;  // what was worn when the piece went on
    } job;
#pragma warning(pop)
    bool running{};

    model_looks::ImageLooks looks{};
    piece_looks::ImagePieces img{};
    piece_looks::KitPins<model_looks::ImageLooks> kits{};  // clothes of the game's own people (kit_pieces.hpp)
    static constexpr ULONGLONG kKitMs = 10000;             // for a person's kit to come in (the first read is from disk)
    int state{};  // 0 unchecked, 1 on, -1 off

    static const char *name(uint64_t key) {
        return key == OutfitHost::playerKey ? "the player" : key == OutfitHost::previewKey ? "the creator's preview person" : "a replica";
    }
    static void log(uint64_t key, const char *what, uint32_t item, const char *why = nullptr) {
        const auto *p = creatorPieceByItem(item);
        char line[240];
        std::snprintf(line, sizeof line, "SixM pieces: %s: %08X %s%s%s %s%s%s", name(key), unsigned(item), p ? p->name : "",
                      p && p->colour[0] ? " / " : "", p ? p->colour : "", what, why ? ": " : "", why ? why : "");
        logLine(line);
    }
    bool ready() {
        if (state) return state > 0;
        state = -1;
        looks.base = img.base = reinterpret_cast<uint64_t>(getGameBase());
        if (const char *why = piece_looks::gate(img, img.base)) {
            char line[200];
            std::snprintf(line, sizeof line, "SixM pieces: off: %s (looks keep their person's own clothes)", why);
            logLine(line);
            return false;
        }
        state = 1;
        logLine("SixM pieces: on (game build 1.0.2.1; catalogue pieces over the person's outfit, as Kerosene's Wardrobe)");
        return true;
    }
    bool cped(const Ped &p, uint64_t &out) const {
        out = 0;
        return p.valid() && ENTITY::DOES_ENTITY_EXIST(p) && returned() && looks.resolve(p.a, p.b, out) && out;
    }
    std::vector<piece_looks::Worn> worn(uint64_t ped, bool &ok) const {
        std::vector<piece_looks::Worn> out(piece_looks::mostComponents);
        uint32_t n = 0;
        ok = img.worn(ped, out.data(), uint32_t(out.size()), n);
        out.resize(n);
        return out;
    }

    // What `key` should wear on `ped` (of `model`). Nothing wanted forgets it: the ped keeps what it has.
    void want(uint64_t key, const Ped &ped, uint64_t model, const Pieces &asked, OutfitHost &outfits, ULONGLONG now) {
        if (asked.empty() && !subjects.count(key)) return;
        auto &s = subjects[key];
        uint32_t dressings = 0;
        bool settled = true;
        const bool dressed = outfits.wears(key, dressings, settled);
        if (s.ped != ped || s.model != model) {  // another ped: start over
            if (running && job.key == key) running = false;
            s = Subject{};
            s.ped = ped;
            s.model = model;
            s.dressings = dressings;
        }
        uint64_t object = 0;
        const char body = s.body ? s.body : cped(ped, object) ? img.body(object) : 0;
        if (body != s.body || s.asked != asked) {
            s.body = body;
            s.asked = asked;
            s.fitted = body ? piece_looks::fittedTo(asked, body) : asked;
        }
        const Pieces &p = s.fitted;
        if (s.want != p) {
            if (running && job.key == key) running = false;
            if (piece_looks::ownBack(s.on, p) && dressed && outfits.redress(key)) {
                s.waiting = true;  // the person's own clothes back first, then every piece again
                s.waitUntil = now + 12000;
            } else {
                std::vector<uint32_t> off;
                const auto stay = piece_looks::itemsOf(p);
                for (const uint32_t item : piece_looks::itemsOf(s.on))
                    if (!stay.count(item) && !piece_looks::staysUntilReplaced(item, p)) off.push_back(item);
                s.back.clear();
                s.drop.clear();
                // Piece by piece: what SixM put on and is no longer wanted comes off by item (a tattoo taken away; a
                // piece replaced in its slot comes off anyway when the new one goes on). Somebody without a look of their
                // own to put back (the story character) gets the clothes they came in first.
                object = 0;
                if ((dressed || !piece_looks::ownBack(s.on, p) || !giveBack(s, p, off)) && cped(s.ped, object))
                    for (const uint32_t item : off) img.removeItem(object, item);
            }
            s.want = p;
            s.failed.clear();
            s.barred.clear();
            plan(s);
        }
        s.settled = settled;
        if (dressed && dressings != s.dressings) {  // the look went on again: every piece again
            s.dressings = dressings;
            s.waiting = false;
            s.on = {};
            plan(s);
        }
        if (s.waiting && now >= s.waitUntil) {  // the look did not go on again: the pieces go on as it is
            s.waiting = false;
            s.on = {};
            plan(s);
        }
    }
    // The steps still to do: what is wanted and not on yet (in stepsOf's order: slots off, pieces, tattoos).
    void plan(Subject &s) {
        s.steps.clear();
        s.next = 0;
        for (const uint32_t item : s.back) s.steps.push_back({item, -1});
        if (!s.drop.empty()) s.steps.push_back({0, kDropCategory});
        const auto onItems = piece_looks::itemsOf(s.on);
        for (const auto &st : piece_looks::stepsOf(s.want)) {
            if (st.item && (onItems.count(st.item) || s.barred.count(st.item))) continue;
            if (!st.item) {
                bool already = false;
                for (size_t i = 0; i < s.on.count; ++i)
                    already |= s.on.pieces[i].off && s.on.pieces[i].slot < creatorSlotCount &&
                               creatorSlots[s.on.pieces[i].slot].category == st.category;
                if (already) continue;
            }
            s.steps.push_back(st);
        }
        s.on = s.want;  // what will be on once the steps ran (a step that fails is logged, not retried until a change)
    }

    // One frame of the running piece.
    void stepJob(ULONGLONG now) {
        auto it = subjects.find(job.key);
        if (it == subjects.end()) { running = false; return; }
        Subject &s = it->second;
        uint64_t ped = 0;
        if (!cped(s.ped, ped)) { running = false; return; }
        if (job.phase == 0) {
            if (piece_looks::baresBody(job.step, s.want, s.failed)) { running = false; return; }  // they keep their own clothes
            if (job.step.category == kDropCategory) { dropOurs(s, ped); running = false; return; }
            if (!job.step.item) {  // a slot taken off: its categories come off
                bool ok = false;
                const auto w = worn(ped, ok);
                const auto cats = piece_looks::takeOffFirst(job.step.category, w);
                if (ok && !cats.empty() && !img.removeCategories(ped, cats.data(), uint32_t(cats.size()))) state = -1;
                char line[160];
                std::snprintf(line, sizeof line, "SixM pieces: %s: slot of category %d taken off (%zu part(s))%s", name(job.key),
                              job.step.category, cats.size(), ok ? "" : "; its list could not be read");
                logLine(line);
                running = false;
                return;
            }
            const int k = img.key(ped, job.step.item, job.k);
            if (k < 0) { state = -1; running = false; return; }
            const auto *kit = k == 0 ? kitPieceByItem(job.step.item) : nullptr;
            const char body = kit ? img.body(ped) : 0;
            if (kit && (!body || creatorPieceFits(kit->piece, body)) && kits.possible(kit->pin)) {
                if (!job.kitWait) job.kitWait = now;
                if (now - job.kitWait < kKitMs) return;  // keepKits asks for it; the key is tried again next frame
                log(job.key, "not put on", job.step.item, "the kit it comes from didn't load");
                s.failed.insert(job.step.item);
                running = false;
                return;
            }
            if (k == 0) {
                log(job.key, "not put on", job.step.item, "the game has no such piece for this body");
                s.failed.insert(job.step.item);
                running = false;
                return;
            }
            job.phase = 1;
            job.started = now;
        }
        if (job.phase == 1) {
            const int in = looks.resident(job.k);
            if (in < 0) { state = -1; running = false; return; }
            if (!in) {
                if (now - job.started > kLoadMs) {
                    log(job.key, "not put on", job.step.item, "its files didn't load");
                    s.failed.insert(job.step.item);
                    running = false;
                    return;
                }
                if (now >= job.nextAsk) {
                    if (looks.request(job.k) < 0) { state = -1; running = false; return; }
                    job.nextAsk = now + kAskEveryMs;
                    ++job.asks;
                }
                return;
            }
            job.phase = 2;
        }
        if (job.phase == 2) {
            bool ok = false;
            const auto w = worn(ped, ok);
            job.before = w;
            const auto cats = piece_looks::takeOffFirst(job.step.category, w);
            if (ok && !cats.empty() && !img.removeCategories(ped, cats.data(), uint32_t(cats.size()))) { state = -1; running = false; return; }
            uint64_t lo = 0;
            uint32_t hi = 0;
            std::memcpy(&lo, job.k, 8);
            std::memcpy(&hi, job.k + 8, 4);
            const BOOL on = vh::invoke<BOOL>(piece_looks::wearNative, s.ped, lo, uint64_t(hi), TRUE);
            if (!returned() || !on) {
                log(job.key, "not put on", job.step.item, "the game didn't take it (the person may be too far away)");
                s.failed.insert(job.step.item);
                running = false;
                return;
            }
            job.phase = 3;
            job.settleAt = now + kSettleMs;
            return;
        }
        if (job.phase == 3 && now >= job.settleAt) {
            bool ok = false;
            const auto w = worn(ped, ok);
            bool shown = false;
            for (const auto &c : w) shown |= c.item == job.step.item;
            if (const auto lost = ok ? piece_looks::knockedOff(job.step.item, s.want, job.before, w) : std::vector<uint32_t>{}; !lost.empty()) {
                img.removeItem(ped, job.step.item);
                s.barred.insert(job.step.item);
                log(job.key, "taken off again", job.step.item, "the game does not wear it together with the look's clothes");
                s.on = {};
                plan(s);  // the clothes go back on now, without it
                running = false;
                return;
            }
            auto keep = piece_looks::itemsOf(s.want);
            keep.insert(s.back.begin(), s.back.end());
            size_t removed = 0;
            if (ok && int(creatorPieceByItem(job.step.item) ? creatorPieceByItem(job.step.item)->slot : -1) != creatorInkSlot())
                for (const uint32_t other : piece_looks::replacedBy(job.step.item, w, keep)) removed += img.removeItem(ped, other);
            char what[96];
            std::snprintf(what, sizeof what, "on after %llu ms (%d ask(s)), %zu replaced%s", (unsigned long long)(now - job.started), job.asks,
                          removed, shown ? "" : ", NOT SHOWN yet");
            log(job.key, what, job.step.item);
            running = false;
        }
    }

    // Their own clothes are on again: SixM's pieces come off. Own clothes that did not come: the pieces covering the body stay
    // on (better a costume than nothing).
    void dropOurs(Subject &s, uint64_t ped) {
        bool ok = false, missing = false;
        const auto w = worn(ped, ok);
        const Own *o = ownOf(s.ped, s.model);
        if (o)
            for (const auto &c : o->clothes) {
                if (!s.back.count(c.item)) continue;
                missing |= !ok || std::none_of(w.begin(), w.end(), [&](const piece_looks::Worn &x) { return x.item == c.item; });
            }
        size_t off = 0;
        for (const uint32_t item : s.drop) {
            const auto *c = creatorPieceByItem(item);
            if (missing && c && creatorPieceCovers(c->parts)) continue;
            off += img.removeItem(ped, item);
        }
        char line[160];
        std::snprintf(line, sizeof line, "SixM pieces: %s: their own clothes are back (%zu), %zu of ours off%s", name(s.ped == me() ? OutfitHost::playerKey : 0),
                      s.back.size(), off, missing ? "; some of theirs did not come, so the costume stays" : "");
        logLine(line);
        s.back.clear();
        s.drop.clear();
    }
    // The player left with a costume on, or is back in the story character that wore one: what is still missing goes on again.
    // Written off once all of it is on (they may change in their own wardrobe later), or after a few tries.
    void keepOwn(const OutfitHost &outfits, ULONGLONG now) {
        for (auto it = owns.begin(); it != owns.end();) {
            if (!it->ped.valid() || !ENTITY::DOES_ENTITY_EXIST(it->ped) || !returned() || modelOf(it->ped) != it->model) { it = owns.erase(it); continue; }
            Subject *s = nullptr;
            for (auto &[key, sub] : subjects)
                if (sub.ped == it->ped) s = &sub;
            const bool wearsOurs = s && (!s->want.empty() || s->next < s->steps.size() || running);
            if (wearsOurs || now < it->next || (!s && it->ped != me())) { ++it; continue; }
            it->next = now + 2000;
            uint64_t ped = 0;
            bool ok = false;
            if (!cped(it->ped, ped)) { ++it; continue; }
            const auto w = worn(ped, ok);
            if (!ok) { ++it; continue; }
            const auto items = piece_looks::ownToPutBack(it->clothes, w, {});
            if (items.empty() || it->tries >= kOwnTries) { it = owns.erase(it); continue; }
            ++it->tries;
            if (!s) {
                s = &subjects[OutfitHost::playerKey];
                *s = Subject{};
                s->ped = it->ped;
                s->model = it->model;
            }
            s->back = {items.begin(), items.end()};
            // What of ours is still on them and in no slot of theirs: a costume the last session put on.
            std::set<uint32_t> theirs;
            for (const auto &c : it->clothes) theirs.insert(c.item);
            s->drop.clear();
            for (const auto &c : w)
                if (!theirs.count(c.item) && creatorPieceByItem(c.item)) s->drop.push_back(c.item);
            s->want = {};
            plan(*s);
            ++it;
        }
        (void)outfits;
    }

#ifdef SIXM_ANIM_TEST
    // Test builds: what the game itself puts on the player (the parachute pack after a fall, 12-28).
    std::map<uint32_t, uint32_t> seenOn;
    Ped seenPed{};
    ULONGLONG seenNext{};
    void watchGame(ULONGLONG now) {
        if (now < seenNext) return;
        seenNext = now + 500;
        const Ped self = me();
        uint64_t ped = 0;
        bool ok = false;
        if (!cped(self, ped)) return;
        const auto w = worn(ped, ok);
        if (!ok) return;
        std::map<uint32_t, uint32_t> is;
        for (const auto &c : w) is[c.item] = c.category;
        if (seenPed == self)
            for (const auto *from : {&is, &seenOn})
                for (const auto &[item, category] : *from)
                    if (!(from == &is ? seenOn : is).count(item)) {
                        char line[120];
                        std::snprintf(line, sizeof line, "SixM pieces: watch: %s %08X category %08X", from == &is ? "+" : "-", item, category);
                        logLine(line);
                    }
        seenPed = self;
        seenOn = std::move(is);
    }
#endif
    // The kits of every piece somebody wears here: asked for while wanted (none wanted: nothing is asked for).
    void keepKits(ULONGLONG now) {
        std::set<uint64_t> wanted;
        for (const auto &[key, s] : subjects) piece_looks::kitsOf(s.want, wanted);
        if (wanted.empty() && !kits.size()) return;
        const auto *waiting = running && job.kitWait && job.phase == 0 ? kitPieceByItem(job.step.item) : nullptr;
        const bool was = kits.off();
        kits.tick(looks, wanted, waiting ? waiting->pin : 0, now);
        if (kits.off() && !was) logLine("SixM pieces: a fault while asking for a person's kit; clothes from kits are off for this session");
    }

  public:
    /// Every piece of the server's look is on the player, or was given up on.
    bool playerSettled(const PresentationRecord &rec) const {
        if (state < 0 || rec.lookPieces.empty()) return true;
        const auto it = subjects.find(OutfitHost::playerKey);
        if (it == subjects.end()) return false;
        const Subject &s = it->second;
        return s.ped == me() && s.asked == rec.lookPieces && !s.waiting && s.settled && s.next >= s.steps.size() &&
               !(running && job.key == OutfitHost::playerKey);
    }
    void update(const PresentationRecord *rec, const RemoteReservations &remotes, const CreatorHost &creator, OutfitHost &outfits) {
        if (state < 0) return;
        const ULONGLONG now = GetTickCount64();
        Ped preview{};
        Pieces previewPieces{}, playerPieces{};
        const bool previewing = creator.previewPieces(preview, previewPieces);
        if (!creator.savedPieces(playerPieces) && rec && rec->lookRevision) playerPieces = rec->lookPieces;
        bool any = !subjects.empty() || !owns.empty() || (previewing && !previewPieces.empty()) || !playerPieces.empty();
        if (rec)
            for (const auto &p : rec->peerPieces) any |= p.session && p.entity && !p.pieces.empty();
        if (!any || !ready()) return;

        const Ped self = me();
        std::set<uint64_t> seen;
        if (previewing && preview == self) {
            want(OutfitHost::playerKey, self, modelOf(self), previewPieces, outfits, now);
            seen.insert(OutfitHost::playerKey);
        } else {
            if (previewing) { want(OutfitHost::previewKey, preview, modelOf(preview), previewPieces, outfits, now); seen.insert(OutfitHost::previewKey); }
            want(OutfitHost::playerKey, self, modelOf(self), playerPieces, outfits, now);
            seen.insert(OutfitHost::playerKey);
        }
        remotes.forEachReplica([&](uint64_t entity, uint64_t, const Vector3 &, uint64_t) {
            Pieces p{};
            if (!entity || !rec || !peerPiecesOf(*rec, entity, p)) return;
            const Ped ped = replicaPeds.resolve(remotes, entity, {preview});
            if (!ped.valid() || ped == self) return;
            want(OutfitHost::remoteKey | entity, ped, modelOf(ped), p, outfits, now);
            seen.insert(OutfitHost::remoteKey | entity);
        });
        for (auto it = subjects.begin(); it != subjects.end();) {
            if (seen.count(it->first)) { ++it; continue; }
            if (running && job.key == it->first) running = false;
            it = subjects.erase(it);
        }

        keepOwn(outfits, now);
#ifdef SIXM_ANIM_TEST
        watchGame(now);
#endif
        keepKits(now);
        if (running) {
            stepJob(now);
            if (state < 0) logLine("SixM pieces: a fault in the game's piece routines; pieces are off for this session");
            return;
        }
        // Keep what is on, on: a wanted piece the game took off puts them all on again.
        for (auto &[key, s] : subjects) {
            if (s.waiting || !s.settled || s.next < s.steps.size() || now < s.nextCheck) continue;
            s.nextCheck = now + kCheckEveryMs;
            const auto items = piece_looks::itemsOf(s.want);
            if (items.empty()) continue;
            uint64_t ped = 0;
            bool ok = false;
            if (!cped(s.ped, ped)) continue;
            const auto w = worn(ped, ok);
            if (!ok) continue;
            size_t missing = 0;
            for (const uint32_t item : items) {
                if (s.failed.count(item) || s.barred.count(item)) continue;
                bool there = false;
                for (const auto &c : w) there |= c.item == item;
                missing += !there;
            }
            if (!missing) continue;
            while (!s.redos.empty() && now - s.redos.front() > 60000) s.redos.pop_front();
            if (s.redos.size() >= 5) continue;
            s.redos.push_back(now);
            char line[160];
            std::snprintf(line, sizeof line, "SixM pieces: %s: %zu wanted piece(s) gone: putting them on again", name(key), missing);
            logLine(line);
            s.on = {};
            plan(s);
        }
        // The next piece (lowest key first: the player, the preview person, then replicas).
        for (auto &[key, s] : subjects) {
            if (s.waiting || !s.settled || s.next >= s.steps.size()) continue;
            uint32_t dressings = 0;
            bool settled = true;
            if (!outfits.wears(key, dressings, settled) && !rememberOwn(s)) continue;  // nobody else can dress them again
            job = Job{};
            job.key = key;
            job.step = s.steps[s.next++];
            running = true;
            stepJob(now);
            if (state < 0) logLine("SixM pieces: a fault in the game's piece routines; pieces are off for this session");
            return;
        }
    }
};
