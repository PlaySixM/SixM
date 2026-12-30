// [economy] game_wallet (0.2.43, docs/developers/GAME_WALLET.md), the game side. Included by vicehook_callback.cpp on
// the ViceHook script fiber, after CombatHost.
//
// "read": twice a second the game's own wallet (native_cash.hpp read) and BuckMe (readBank) go into WalletObservation,
// for the client's "wallet-observed" report. "mirror": also, while the player is alive in the world, the wallet is set
// to the character's server cash under the cap (wallet_mirror.hpp, native_cash.hpp change(): the game's own inventory
// code, checked, both ways). The loot float (wallet_float.hpp) stays off while mirroring. When the mirror ends, the
// wallet is put back to what the game's own changes left. Nothing here touches BuckMe: it is read only.
//
// "sync" (0.2.43, the game's cash is the player's SixM Online money): the mirror, plus the game's own spends are
// counted (wallet_sync.hpp WalletSpends) for the client's "wallet-spend <run> <total>", which the server charges to the
// character's SixM cash (server/wallet_sync.hpp); while a spend is on its way the mirror does not write the wallet back
// up. A SixM body with an empty wallet of its own is paid the SixM cash through the game's own credit first
// (wallet_seed.hpp, native_cash.hpp seed()), so the game's scripts can take money from it (an NPC's "give me $1").
//
// The pocket limit (pocket_limit.hpp): with the mirror or sync and a server cap above $20,000, the game's own $20,000
// limit for cash is raised in memory (native_cash.hpp limit::raise) and checked every 2 s; the mirror fills the pocket up
// to the raised limit only while the raise holds. It is put back once the mirror has ended and the wallet is the story's
// own again (at most $20,000).
static_assert(WalletSpends::kClampAt == PocketLimit::kStock, "a clamp lands on the game's own pocket limit");
class WalletHost {
    RecordChannel<WalletObservation> channel;
    bool channelTried{}, channelOpen{};
    WalletObservation rec{};
    ULONGLONG nextTick{}, nextLog{};
    bool wasMirroring{};
    int lastFailure{-1};
    WalletSeed seeder;
    ULONGLONG nextSeedTick{};
    int lastSeedResult{-1};
    WalletSpends spends;
    PocketLimit pocket;
    native_cash::limit::Raised pocketRaised;
    int lastPocketResult{-1};
    std::string lastPocketDiag_;  // 0.2.43 r4: the last diagnostic line logged (logged again only when it changes)
    ULONGLONG pocketDiagAt_{};
    uint64_t run{};  // this game run's id for the server's spend book (random, never 0)
    // TASK::IS_PED_BEING_ARRESTED(ped) -> int (adapters/menu/starter_weapons_menu.inl uses it too); off once it fails.
    static constexpr uint64_t kBeingArrested = 0xBA0129776F5F60C5ull;
    bool arrestReadOff{};
    // The game takes money on its own now (wallet_sync.hpp WalletSpends::penalty): the player dead or gone, being arrested,
    // the screen faded out (a respawn or a bust's move) or a character switch.
    bool feeState(const Ped &ped, bool pedOk, bool alive) {
        if (!pedOk || !alive) return true;
        const auto faded = CAM::IS_SCREEN_FADED_OUT();
        if (returned() && faded) return true;
        const auto switching = STREAMING::IS_PLAYER_SWITCH_IN_PROGRESS();
        if (returned() && switching) return true;
        if (arrestReadOff) return false;
        const int arrested = vh::invoke<int>(kBeingArrested, ped);
        if (!returned()) {
            arrestReadOff = true;
            logLine("SixM wallet: IS_PED_BEING_ARRESTED did not return: a bust's fee is seen by its fade only");
            return false;
        }
        return arrested != 0;
    }
    bool saidStuck{}, saidPocketWaits_{};
    ULONGLONG pocketUnreadSince_{};  // r3 review fix 9: the wallet unreadable since (0: read)
    leave::WalletPutBack leavePut;  // leave fix: the wallet step's writes
    unsigned leaveReadFails{};

    static uint64_t newRun() {
        LARGE_INTEGER q{};
        QueryPerformanceCounter(&q);
        uint64_t x = uint64_t(q.QuadPart) ^ (uint64_t(GetCurrentProcessId()) << 32) ^ GetTickCount64() * 0x9E3779B97F4A7C15ull;
        x ^= x >> 33; x *= 0xFF51AFD7ED558CCDull; x ^= x >> 33;
        return x ? x : 1;
    }
    static uint64_t pedKey(const Ped &p) { return p.valid() ? ((p.a ^ (p.b * 0x9E3779B97F4A7C15ull)) | 1) : 0; }

    // A wallet for a SixM body (wallet_seed.hpp): only with game_wallet = "sync", while the player controls the body SixM
    // made, alive on foot in the world of a SixM session (`r`), its wallet reads $0 and the character has SixM cash.
    void seedBody(const CharacterCapture &capture, const CreatorHost &creator, const PresentationRecord *r, ULONGLONG now) {
        if (now < nextSeedTick) return;
        nextSeedTick = now + 500;
        if (!r || r->walletMode != 3) { seeder.observe(0, 0, now); return; }
        Ped made{}, story{};
        const auto ped = PLAYER::PLAYER_PED_ID();
        const bool pedOk = returned() && ped.valid();
        const bool onBody = r && pedOk && creator.madeBody(made, story) && made == ped;
        const bool alive = onBody && capture.available && !(ENTITY::IS_ENTITY_DEAD(ped) && returned()) &&
                           PED::IS_PED_ON_FOOT(ped) && returned();
        if (!onBody) { seeder.observe(0, 0, now); return; }
        int64_t cash = -1;
        if (!alive || !native_cash::read(getGameBase(), &cash)) return;  // dead, in a vehicle, unreadable: wait
        seeder.observe(pedKey(made), cash, now);
        if (r->serverCash < 1 || !seeder.due(now, true)) return;  // no SixM cash: an empty pocket, as in single player
        const int64_t amount = WalletMirror::target(r->serverCash, r->walletCap, pocket.effective());
        const auto result = native_cash::seed(getGameBase(), made.a, made.b, story.a, story.b, amount, pocket.effective());
        char line[220];
        if (result == native_cash::Seeded::paid) {
            seeder.paid(now);
            storyCash.wrote();  // leave fix: SixM wrote a wallet this session (the leave routine puts the story's back)
            std::snprintf(line, sizeof line, "SixM wallet: the SixM body's empty wallet: $%lld (the SixM cash) paid in through the "
                          "game's own credit", (long long)amount);
            logLine(line);
            return;
        }
        if (result == native_cash::Seeded::notReady) seeder.later(now);  // a body just made: its inventory comes a moment later
        else seeder.fail(now);
        if (int(result) != lastSeedResult) {
            lastSeedResult = int(result);
            std::snprintf(line, sizeof line, "SixM wallet: the SixM body's wallet not seeded: %s%s", native_cash::text(result),
                          seeder.off() ? "; off for this run" : "");
            logLine(line);
        }
    }

    void publish(ULONGLONG now) {
        if (!channelTried) { channelTried = true; channelOpen = channel.open(GetCurrentProcessId(), true); }
        if (!channelOpen) return;
        rec.version = WalletObservation::currentVersion;
        rec.pid = GetCurrentProcessId();
        rec.stamp = now;
        rec.written = walletMirror.written();
        rec.writes = walletMirror.writes();
        rec.run = run;
        rec.spent = spends.total();
        channel.transfer(rec, true);
    }
    bool write(int64_t target, bool raise, ULONGLONG now, const char *why) {
        int64_t before = -1, after = -1;
        const auto result = native_cash::change(getGameBase(), target, raise, &before, &after, pocket.effective());
        char line[200];
        if (result == native_cash::Lowered::ok) {
            walletMirror.wrote(before, after, now);
            storyCash.wrote();  // leave fix: the leave routine puts the story character's own cash back
            spends.wrote(after, now);  // SixM's own write: never a spend
            std::snprintf(line, sizeof line, "SixM wallet: %s %lld -> %lld (SixM wrote %lld net; reported %lld)", why, (long long)before,
                          (long long)after, (long long)walletMirror.written(), (long long)walletMirror.counted(after));
            logLine(line);
            return true;
        }
        walletMirror.fail(now);
        if (int(result) != lastFailure) {
            lastFailure = int(result);
            std::snprintf(line, sizeof line, "SixM wallet: not set (%lld -> %lld): %s%s", (long long)before, (long long)target,
                          native_cash::text(result), walletMirror.off() ? "; the mirror is off for this run" : "");
            logLine(line);
        }
        return false;
    }

    // The game's own pocket limit for cash: raised (or checked) while kept (PocketLimit::keep), else put back.
    void pocketLimit(bool want, ULONGLONG now) {
        using native_cash::limit::Result;
        if (pocket.restoreDue(want)) {
            const int back = native_cash::limit::restore(getGameBase(), PocketLimit::kRaised, &pocketRaised);
            pocket.restored(now);
            lastPocketResult = -1;
            saidPocketWaits_ = false;
            char line[160];
            std::snprintf(line, sizeof line, "SixM wallet: the game's own pocket limit put back to $%lld (%d entr%s)",
                          (long long)PocketLimit::kStock, back, back == 1 ? "y" : "ies");
            logLine(line);
            return;
        }
        if (!pocket.due(want, now)) return;
        const bool was = pocket.raised();
        native_cash::limit::Record found;
        native_cash::limit::Diag diag;
        const Result result = native_cash::limit::raise(getGameBase(), PocketLimit::kRaised, &pocketRaised, &found, &diag);
        if (result == Result::ok) {
            pocket.held(now);
            lastPocketDiag_.clear();  // a later failure is logged at once
            if (!was) {
                char line[400];
                int n = std::snprintf(line, sizeof line, "SixM wallet: the game's own pocket limit for cash raised from $%lld to $%lld (%d of %d entr%s:",
                                      (long long)PocketLimit::kStock, (long long)PocketLimit::kRaised, pocketRaised.count, found.count,
                                      found.count == 1 ? "y" : "ies");
                for (int i = 0; i < found.count && n > 0 && n < int(sizeof line) - 40; ++i)
                    n += std::snprintf(line + n, sizeof line - n, " %08X=%lld", found.entries[i].variant, (long long)found.entries[i].most);
                if (n > 0 && n < int(sizeof line) - 2) std::snprintf(line + n, sizeof line - n, ")");
                logLine(line);
                lastPocketResult = int(result);
            }
            return;
        }
        // 0.2.43 r4: only another build or a fault is final; a record not there or not as expected is data the game may
        // build later (a new body, a respawn): checked again (pocket_limit.hpp waiting), never written before it passes.
        if (result == Result::unsupported || result == Result::faulted) pocket.unsupported();
        else pocket.waiting(now);
        logPocketDiag(result, diag, now);
        if (int(result) != lastPocketResult) {
            lastPocketResult = int(result);
            char line[400];
            int n = std::snprintf(line, sizeof line, "SixM wallet: the game's own pocket limit stays $%lld: %s%s",
                                  (long long)PocketLimit::kStock, native_cash::limit::text(result), pocket.off() ? "; off for this run" : "");
            for (int i = 0; i < found.count && n > 0 && n < int(sizeof line) - 40; ++i)
                n += std::snprintf(line + n, sizeof line - n, "%s%08X=%lld", i ? " " : " (cash item entries: ", found.entries[i].variant,
                                   (long long)found.entries[i].most);
            if (found.count && n > 0 && n < int(sizeof line) - 2) std::snprintf(line + n, sizeof line - n, ")");
            logLine(line);
        }
    }

    /// 0.2.43 r4: every value the pocket limit's checks saw (native_cash.hpp limit::Diag), so the next run's log shows
    /// the real layout: the manager, the record array and count, the cash record's index, key, neighbour, definition
    /// pointer, list and count, the list's first entries and the record's 0x68 bytes. Logged when it changes (pointers
    /// aside, the same failure again is one line), at most every 30 s.
    void logPocketDiag(native_cash::limit::Result result, const native_cash::limit::Diag &d, ULONGLONG now) {
        char line[1100];
        int n = std::snprintf(line, sizeof line,
                              "SixM wallet: pocket limit check: %s (%s); manager=%llX records=%llX n=%u index=%llu key=%08X key_before=%08X "
                              "rec=%llX def=%llX list=%llX count=%u entries=[",
                              native_cash::limit::text(d.step), native_cash::limit::text(result), (unsigned long long)d.manager,
                              (unsigned long long)d.records, d.n, (unsigned long long)d.index, d.key, d.keyBefore,
                              (unsigned long long)d.rec, (unsigned long long)d.def, (unsigned long long)d.list, d.count);
        for (int i = 0; i < d.shown && n > 0 && n < int(sizeof line) - 64; ++i)
            n += std::snprintf(line + n, sizeof line - n, "%s%08X=%lld", i ? " " : "", d.first[i].variant, (long long)d.first[i].most);
        if (n > 0 && n < int(sizeof line) - 16) n += std::snprintf(line + n, sizeof line - n, "] rec_bytes=");
        for (int i = 0; d.recRead && i < int(std::size(d.raw)) && n > 0 && n < int(sizeof line) - 20; ++i)
            n += std::snprintf(line + n, sizeof line - n, "%s%016llX", i ? "." : "", (unsigned long long)d.raw[i]);
        if (!d.recRead && n > 0 && n < int(sizeof line) - 8) std::snprintf(line + n, sizeof line - n, "-");
        // The same check failing the same way: one line (the addresses may move with a rebuilt record).
        char key[96];
        std::snprintf(key, sizeof key, "%d/%d/%u/%08X/%u/%d", int(result), int(d.step), d.n, d.key, d.count, d.shown);
        if (lastPocketDiag_ == key && now - pocketDiagAt_ < 300000) return;
        if (lastPocketDiag_ != key && pocketDiagAt_ && now - pocketDiagAt_ < 30000) return;
        lastPocketDiag_ = key;
        pocketDiagAt_ = now;
        logLine(line);
    }

  public:
    // ---- leaving SixM Online (leave_host.inl; audit #21) -------------------------------------------------------------
    // The mirror's own put-back needed the capture (`alive`), which never comes back after a kick or a crash: SixM's cash
    // stayed in the wallet, the story's saves stayed held and the pocket limit stayed at $1 billion. These need only a
    // live player ped (the leave routine checks), and the wallet step runs after the body step, so the put-back lands in
    // the story character's own wallet.
    /// Step wallet: the wallet set to `target` (the story character's cash at the join, leave_plan.hpp StoryCash),
    /// through the same checked write as the mirror; done once the game's getter reads it, gaveUp after three writes
    /// that did not hold. The mirror's bookkeeping takes it as its put-back (holdStorySaves clears once it held).
    leave::Outcome leaveCash(int64_t target, ULONGLONG now) {
        int64_t cash = -1;
        if (!native_cash::read(getGameBase(), &cash)) {
            if (++leaveReadFails < 20) return leave::Outcome::wait;
            leaveReadFails = 0;
            leavePut = {};
            logLine("SixM leave: wallet: the game's wallet cannot be read; not put back");
            return leave::Outcome::gaveUp;
        }
        leaveReadFails = 0;
        char line[200];
        switch (leavePut.decide(cash, target, now)) {
        case leave::WalletPutBack::Act::verify:
            return leave::Outcome::wait;  // written: held this long before it counts (the game can undo a write)
        case leave::WalletPutBack::Act::done:
            // Nothing SixM wrote is in the wallet now: the mirror's and the float's books start afresh (no put-back of
            // their own after this one, and the story's saves are free of the mirror's hold).
            walletMirror.forget();
            walletFloat.forget();
            std::snprintf(line, sizeof line, "SixM leave: wallet: the story character's own cash is back ($%lld)", (long long)cash);
            logLine(line);
            leavePut = {};
            return leave::Outcome::done;
        case leave::WalletPutBack::Act::gaveUp:
            std::snprintf(line, sizeof line, "SixM leave: wallet: the game did not keep $%lld (it reads $%lld) after %u writes; left as it is",
                          (long long)target, (long long)cash, leave::WalletPutBack::maxWrites);
            logLine(line);
            leavePut = {};
            return leave::Outcome::gaveUp;
        case leave::WalletPutBack::Act::write:
            break;
        }
        // Its own write, not the mirror's write(): a refusal here must not count against the mirror (three would switch
        // it off for the run). The leave takes the put-back over: the mirror's books are dropped first, so its own end
        // branch (update(), while the capture lasts) never writes its restore() over this one. A put-back that gives up
        // keeps the saves held (LeaveHost::holdSaves), as the mirror's "stuck" did.
        if (wasMirroring) walletMirror.forget();
        int64_t before = -1, after = -1;
        const int64_t write = leave::WalletPutBack::writable(target);  // the story's own $0: $1, the least the game keeps
        const auto result = native_cash::change(getGameBase(), write, true, &before, &after, pocket.effective());
        if (result == native_cash::Lowered::ok)
            std::snprintf(line, sizeof line, "SixM leave: wallet: %lld -> %lld (the story character's own cash put back%s)", (long long)before,
                          (long long)after, target == 0 ? ": it had $0, $1 is the least the game keeps" : "");
        else
            std::snprintf(line, sizeof line, "SixM leave: wallet: not set (%lld -> %lld): %s", (long long)before, (long long)target,
                          native_cash::text(result));
        logLine(line);
        return leave::Outcome::wait;  // read back on the next runs
    }
    /// The mirror's own put-back amount (WalletMirror::restore; 0 nothing), for a story character whose cash was not read.
    int64_t mirrorRestore() const { return walletMirror.restore(); }
    /// Step pocket: the game's own $20,000 pocket limit back once the wallet holds at most that.
    leave::Outcome leavePocket(ULONGLONG now) {
        if (!pocket.raised()) return leave::Outcome::done;
        int64_t wallet = -1;
        if (!native_cash::read(getGameBase(), &wallet)) wallet = -1;
        pocketUnreadSince_ = wallet >= 0 ? 0 : pocketUnreadSince_ ? pocketUnreadSince_ : now;
        pocketLimit(PocketLimit::hold(false, wallet, pocketUnreadSince_ ? now - pocketUnreadSince_ : 0), now);
        if (!pocket.raised()) return leave::Outcome::done;
        if (!saidPocketWaits_) {
            saidPocketWaits_ = true;
            char line[200];
            std::snprintf(line, sizeof line, "SixM leave: pocket: the wallet holds $%lld (more than $%lld, or unread): the raised pocket "
                          "limit stays until it holds at most that, checked every 500 ms (also after this step)",
                          (long long)wallet, (long long)PocketLimit::kStock);
            logLine(line);
        }
        return leave::Outcome::wait;
    }

    /// Review fix: the story must not save now: the mirror wrote SixM's cash into the wallet and it is not put back yet
    /// (LivePause keeps the "saves" patches on while this holds, connected or not).
    bool holdStorySaves() const { return wasMirroring && walletMirror.ended() != WalletMirror::Ended::done; }
    /// `robbing` (0.2.43 review): a robbery the server runs is active where the player is (RobberyHost::robbingHere): the
    /// mirror does not write the wallet down meanwhile (WalletMirror::due holdDown), so the grabbed cash shows.
    void update(const CharacterCapture &capture, const CreatorHost &creator, const PresentationRecord *r, bool robbing = false) {
        const auto now = GetTickCount64();
        seedBody(capture, creator, r, now);
        if (now < nextTick) return;
        nextTick = now + 500;
        const uint32_t mode = r ? r->walletMode : 0;
        const bool mirror = mode == 2 || mode == 3;  // 3: sync (the mirror, and the game's spends charged)
        const bool sync = mode == 3;
        if (!run) run = newRun();
        rec.syncing = sync ? 1u : 0u;
        if (const bool wanted = PocketLimit::wanted(mode, r ? r->walletCap : 0); wanted || pocket.raised()) {
            int64_t wallet = -1;
            if (!native_cash::read(getGameBase(), &wallet)) wallet = -1;
            // r3 review fix 9: not wanted any more (left, the server switched it off): kept while the wallet holds more
            // than the game's own $20,000 or cannot be read (up to a minute), put back on the first valid reading at or
            // under it, however long after the leave routine's pocket step gave up.
            pocketUnreadSince_ = wallet >= 0 ? 0 : pocketUnreadSince_ ? pocketUnreadSince_ : now;
            pocketLimit(PocketLimit::hold(wanted, wallet, pocketUnreadSince_ ? now - pocketUnreadSince_ : 0), now);
        }
        if (!mode && !wasMirroring) {
            if (rec.state != WalletObservation::off) { rec = {}; publish(now); }
            return;
        }
        int64_t cash = -1, bank = -1;
        if (!native_cash::read(getGameBase(), &cash)) cash = -1;
        if (!r || !r->walletBank || !native_cash::readBank(getGameBase(), &bank)) bank = -1;
        if (cash >= 0) walletMirror.observe(cash, now);
        rec.cash = cash;
        rec.bank = bank;
        const auto ped = PLAYER::PLAYER_PED_ID();
        const bool pedOk = returned() && ped.valid();
        const bool alive = capture.available && pedOk && !(ENTITY::IS_ENTITY_DEAD(ped) && returned());
        // sync: the game's own spends on this ped (a dead or missing player's readings start afresh).
        if (sync) {
            spends.server(r->serverCash);
            // 0.2.43 final review: falls during and just after a fee state are capped (the hospital, a bust); any other
            // settled fall is a purchase, charged in full.
            if (feeState(ped, pedOk, alive)) spends.penalty(now);
            spends.purchaseMost(r->walletSpendMost);  // 0: WalletSpends::kPurchaseMost
            const auto cappedBefore = spends.capped();
            if (alive && cash >= 0) spends.observe(pedKey(ped), cash, now);
            else spends.observe(0, 0, now);
            if (spends.capped() != cappedBefore) {
                char line[200];
                std::snprintf(line, sizeof line, "SixM wallet: the game took $%lld from the wallet; charged $%lld (at most a purchase or a fee)",
                              (long long)spends.lastFall(), (long long)spends.lastCharged());
                logLine(line);
            }
            // 0.2.43 r3 review: the game clamped the wallet to its own $20,000 (SixM's raised pocket limit was lost):
            // not charged; the raise is checked and made again now, then the mirror writes the SixM cash back.
            if (spends.clamped()) {
                pocket.recheck(now);
                const bool want = PocketLimit::wanted(mode, r->walletCap);
                if (want) pocketLimit(true, now);
                char line[200];
                std::snprintf(line, sizeof line, "SixM wallet: the game held the wallet to $%lld (its own pocket limit): not charged; "
                              "the raised pocket limit %s (clamp %u)",
                              (long long)WalletSpends::kClampAt, pocket.raised() ? "is back" : "could not be made again",
                              spends.clamps());
                logLine(line);
            }
        }
        if (mirror && alive && cash >= 0) {
            wasMirroring = true;
            const int64_t serverCash = r->serverCash;
            if (cash == 0) rec.state = WalletObservation::noWallet;  // a creator body has no wallet of its own
            else if (walletMirror.off()) rec.state = WalletObservation::unsupported;
            else rec.state = serverCash > WalletMirror::target(serverCash, r->walletCap, pocket.effective()) ? WalletObservation::capped : WalletObservation::mirroring;
            // 0.2.43 robbery earnings (robbery_room.hpp): a robbery here and only the game's own $20,000 pocket: room for the
            // grabs (SixM's own write down, never reported as a fall), else the mirror as usual.
            if (const int64_t room = RobberyRoom::lowerTo(cash, pocket.effective(), robbing);
                room >= 0 && !(sync && spends.holding(now)) && walletMirror.due(room, r->walletCap, now, pocket.effective()))
                write(room, true, now, "robbery: room for the grabs (the pocket limit is the game's own)");
            else if (cash > 0 && !(sync && spends.holding(now)) && !RobberyRoom::holdsMirror(pocket.effective(), robbing) &&
                     walletMirror.due(serverCash, r->walletCap, now, pocket.effective(), robbing))
                write(WalletMirror::target(serverCash, r->walletCap, pocket.effective()), true, now, "mirrored");
        } else if (!mirror && wasMirroring) {
            // Review fix: the story's saves stay held (holdStorySaves) until the wallet is the story's own again. Before,
            // a write still being verified or a mirror switched off ended this at once with SixM's cash in the wallet.
            switch (walletMirror.ended()) {
            case WalletMirror::Ended::done:
                wasMirroring = false;
                rec.state = WalletObservation::restored;
                logLine(liveSavesHeld() ? "SixM wallet: the wallet is the story's own again; story saves may resume"
                                        : "SixM wallet: the wallet is the story's own again");
                break;
            case WalletMirror::Ended::write:
                if (alive && cash > 0 && write(walletMirror.restore(), true, now, "mirror ended, put back")) walletMirror.restoring();
                break;
            case WalletMirror::Ended::stuck:
                if (!saidStuck) {
                    saidStuck = true;
                    logLine(liveSavesHeld() ? "SixM wallet: SixM's cash could not be taken out of the wallet (the mirror is off); story saves stay held until the game restarts"
                                            : "SixM wallet: SixM's cash could not be taken out of the wallet (the mirror is off); story saves are NOT held "
                                              "(the live pause \"saves\" group is off)");
                }
                break;
            case WalletMirror::Ended::wait: break;
            }
        } else if (!mirror) {
            rec.state = WalletObservation::reading;
        }
        if (now >= nextLog && (walletMirror.writes() || mirror)) {
            nextLog = now + 30000;
            char line[280];
            std::snprintf(line, sizeof line, "SixM wallet: mode=%u cash=%lld bank=%lld server=%lld cap=%lld pocket=%lld written=%lld writes=%u undone=%u spent=%lld state=%s",
                          mode, (long long)cash, (long long)bank, (long long)(r ? r->serverCash : -1), (long long)(r ? r->walletCap : 0),
                          (long long)pocket.effective(),
                          (long long)walletMirror.written(), walletMirror.writes(), walletMirror.undone(), (long long)spends.total(),
                          walletStateName(rec.state));
            logLine(line);
        }
        publish(now);
    }
};
