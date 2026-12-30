// SixM Online shared robberies, the game side (0.2.43; robbery_channel.hpp, server/examples/online.robberies). Included by vicehook_callback.cpp after CharacterCapture.
//
// Only while the server has robberies on (RobberyDirectiveV1::enabled, from online.robbery.config; off by default):
//   * Twice a second: the robbery site nearest the local player (_GET_NEAREST_ROBBERY_SITE within kReach) and the
//     player's flag bits there (_HAS_PED_ROBBERY_SITE_FLAG for kRobberyFlagBits), published for the client, which sends
//     "rob-site" on a change. Which bit means "robbing" is GUESSED (bit 3): IN-GAME CHECK 2 in ROBBERIES.md.
//   * The server's robberies near this player: a site another player robs (phase active or escape) gets its alarm in
//     this game once (_TRIGGER_ROBBERY_SITE_ALARM, the clerk and customers react here as there); when the server says it
//     ended, a site this game alarmed is calmed and reset (_TRIGGER_ROBBERY_CALM_PEDS, _FORCE_RESET_ROBBERY_SITE). A
//     site this player robs is left to the game's own robbery. IN-GAME CHECK 4.
// A native that does not return (another build, a wrong signature) switches its part off for the session and logs it.
// Evidence: "SixM robbery: ..." lines in ViceHook.log.
class RobberyHost {
    static constexpr uint64_t kNearestSite = 0x9CC1940246AC4957ull;  // _GET_NEAREST_ROBBERY_SITE(Vector3, float, BOOL, BOOL) -> Hash
    static constexpr uint64_t kPedSiteFlag = 0x3666A6F0D1E16AE4ull;  // _HAS_PED_ROBBERY_SITE_FLAG(Ped, int site, int bit) -> BOOL
    static constexpr uint64_t kSiteAlarm = 0x458EBEB961382E0Aull;    // _TRIGGER_ROBBERY_SITE_ALARM(Hash site, Ped)
    static constexpr uint64_t kCalmPeds = 0xB01C41F816321FF0ull;     // _TRIGGER_ROBBERY_CALM_PEDS(int site)
    static constexpr uint64_t kResetSite = 0xEF59D745E01C1081ull;    // _FORCE_RESET_ROBBERY_SITE(Hash site, BOOL, BOOL, BOOL)
    static constexpr float kReach = 30.f;                            // metres: a site's point within this is "here"
    static constexpr int kRobbingBit = 3;                            // GUESSED (online.robberies site_robbing_bits)
    RecordChannel<RobberyObservation> channel;
    bool channelTried{}, channelOpen{};
    HeldChannel<RobberyDirectiveV1> directiveChannel;
    RobberyDirectiveV1 directive{};
    RobberyObservation rec{};
    ULONGLONG nextPoll{}, nextRead{}, nextPublish{};
    bool on{}, pollFailed{}, alarmFailed{}, calmFailed{}, interiorFailed{};
    std::map<uint32_t, uint32_t> applied;  // site -> the directive serial applied
    std::set<uint32_t> alarmed;            // sites this game sounded for another player's robbery
    uint32_t loggedSite{}, loggedFlags{}, loggedInterior{};
    uint32_t robbedSite{};  // the robbery site the wallet hold follows (robbingHere)

    void publish(ULONGLONG now) {
        if (!channelTried) { channelTried = true; channelOpen = channel.open(GetCurrentProcessId(), true); }
        if (!channelOpen) return;
        rec.version = RobberyObservation::currentVersion;
        rec.pid = GetCurrentProcessId();
        rec.stamp = now;
        channel.transfer(rec, true);
    }
    static bool yes(BOOL v) { return (uint32_t(v) & 0xFF) != 0; }
    void clearObservation() {
        if (npcHost && rec.site) npcHost->robberyFlag(rec.site, false);
        rec.site = rec.flags = rec.interior = 0;
        robbedSite = 0;
    }

    void poll(const Entity &ped) {
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
        if (!returned() || !std::isfinite(at.x) || !std::isfinite(at.y) || !std::isfinite(at.z)) return;
        const Hash site = vh::invoke<Hash>(kNearestSite, Vector3{at.x, at.y, at.z}, kReach, FALSE, FALSE);
        if (!returned()) {
            pollFailed = true;
            logLine("SixM robbery: _GET_NEAREST_ROBBERY_SITE did not return: robbery sites are not read this session");
            return;
        }
        uint32_t flags = 0;
        if (site) {
            for (const int bit : kRobberyFlagBits) {
                const BOOL b = vh::invoke<BOOL>(kPedSiteFlag, ped, int(uint32_t(site)), bit);
                if (!returned()) {
                    pollFailed = true;
                    logLine("SixM robbery: _HAS_PED_ROBBERY_SITE_FLAG did not return: robbery sites are not read this session");
                    return;
                }
                if (yes(b)) flags |= 1u << bit;
            }
        }
        ++rec.polls;
        // Adopt on a rising edge and release when the flag falls or the player leaves the site.
        const bool robbingNow = site && (flags & (1u << kRobbingBit));
        const bool robbingBefore = rec.site == uint32_t(site) && (rec.flags & (1u << kRobbingBit));
        if (npcHost && sixm::larp::fight::releaseClerk(rec.site, uint32_t(site), robbingBefore, robbingNow))
            npcHost->robberyFlag(rec.site, false);
        if (npcHost && robbingNow && !robbingBefore) npcHost->robberyFlag(uint32_t(site), true);
        // 0.2.43 robbery earnings (kinds): the interior the player stands in while a site is near, by the name hash the game
        // gives it (GET_INTERIOR_LOCATION_AND_NAMEHASH: low 32 bits of murmur64 of the MLO name, as home_door_host.inl reads
        // it). Reported with the site ("rob-site <site> <flags> <interior>"): the server's table of the game's own interiors
        // (online.robberies places_table.lua) gives the place its kind: bank, jewellery store, store, gas station, liquor.
        int interior = 0;
        uint32_t nameHash = 0;
        if (site && !interiorFailed) {
            interior = INTERIOR::GET_INTERIOR_FROM_ENTITY(ped);
            if (!returned()) { interiorFailed = true; interior = 0; }
            if (interior) {
                alignas(16) float where[8] = {};
                alignas(8) uint64_t name[2] = {};
                INTERIOR::GET_INTERIOR_LOCATION_AND_NAMEHASH(interior, reinterpret_cast<Any>(where), reinterpret_cast<Any>(name));
                if (returned()) nameHash = uint32_t(name[0]);
                else interiorFailed = true;
            }
            if (interiorFailed) logLine("SixM robbery: the interior natives did not return: places are reported without their interior");
        }
        rec.site = uint32_t(site);
        rec.flags = flags;
        rec.interior = nameHash;
        if (rec.site != loggedSite || rec.flags != loggedFlags || rec.interior != loggedInterior) {
            loggedSite = rec.site;
            loggedFlags = rec.flags;
            loggedInterior = rec.interior;
            char line[192];
            std::snprintf(line, sizeof line, "SixM robbery: site=%08X flags=%08X at %.1f,%.1f,%.1f interior=%d interior_name=%08X", unsigned(rec.site),
                          unsigned(rec.flags), at.x, at.y, at.z, interior, unsigned(nameHash));
            logLine(line);
        }
    }

    void apply(const Entity &ped) {
        for (uint32_t k = 0; k < directive.count && k < directive.sites.size(); ++k) {
            const auto &s = directive.sites[k];
            if (!s.site || applied[s.site] == s.serial) continue;
            applied[s.site] = s.serial;
            char line[128];
            if (s.phase == RobberyDirectiveV1::active || s.phase == RobberyDirectiveV1::escape) {
                // This player's own robbery there: the game already runs it. 0.2.43 r4: the server says so (mine); the
                // robbing bit is a guess and was 0 in the test, so the game alarmed its own player's robbery.
                if (s.mine || (rec.site == s.site && (rec.flags & (1u << kRobbingBit)))) continue;
                if (alarmFailed || alarmed.count(s.site)) continue;
                vh::invoke<void>(kSiteAlarm, Hash(s.site), ped);
                if (!returned()) {
                    alarmFailed = true;
                    logLine("SixM robbery: _TRIGGER_ROBBERY_SITE_ALARM did not return: no alarms this session");
                    continue;
                }
                alarmed.insert(s.site);
                std::snprintf(line, sizeof line, "SixM robbery: alarm for site %08X (another player's robbery)", unsigned(s.site));
                logLine(line);
            } else if (s.phase == RobberyDirectiveV1::ended && alarmed.erase(s.site) && !calmFailed) {
                vh::invoke<void>(kCalmPeds, int(s.site));
                const bool calmed = returned();
                vh::invoke<void>(kResetSite, Hash(s.site), FALSE, FALSE, FALSE);
                if (!calmed || !returned()) {
                    calmFailed = true;
                    logLine("SixM robbery: calming or resetting a site did not return: sites are left as they are this session");
                    continue;
                }
                std::snprintf(line, sizeof line, "SixM robbery: site %08X calmed and reset (the robbery ended)", unsigned(s.site));
                logLine(line);
            }
        }
    }

  public:
    /// 0.2.43 review (robbery earnings game-native): the server runs a robbery (active or escape) at the site the player
    /// is at now. The wallet mirror then leaves grabbed cash on screen (wallet_host.inl); the take is the server's to pay.
    /// The site is remembered from the moment the player is at it, so the hold lasts through the escape (away from the
    /// site) for as long as the server still lists that robbery near the player.
    bool robbingHere() {
        if (!on) return robbedSite = 0, false;
        auto running = [&](uint32_t site) {
            for (uint32_t k = 0; site && k < directive.count && k < directive.sites.size(); ++k) {
                const auto &s = directive.sites[k];
                if (s.site == site && (s.phase == RobberyDirectiveV1::active || s.phase == RobberyDirectiveV1::escape)) return true;
            }
            return false;
        };
        if (rec.site && running(rec.site)) robbedSite = rec.site;
        else if (!running(robbedSite)) robbedSite = 0;
        return robbedSite != 0;
    }
    /// Every outer loop pass.
    void update(const CharacterCapture &capture) {
        const auto now = GetTickCount64();
        if (now >= nextRead) {
            nextRead = now + 250;
            RobberyDirectiveV1 d{};
            const bool got = directiveChannel.read(GetCurrentProcessId(), d) && d.valid(now);
            const bool enabled = got && d.enabled;
            if (enabled != on) {
                on = enabled;
                logLine(on ? "SixM robbery: on (the server has shared robberies)" : "SixM robbery: off");
                if (!on) { clearObservation(); applied.clear(); alarmed.clear(); }
            }
            if (got) directive = d;
        }
        if (!on || !capture.available) return;
        const auto ped = PLAYER::PLAYER_PED_ID();
        if (!returned() || !ped.valid() || ped != capture.last) return;
        rec.interval = capture.interval;
        rec.epoch = capture.record.epoch;
        if (!pollFailed && now >= nextPoll) {
            nextPoll = now + 500;
            poll(ped);
            if (pollFailed) clearObservation();
        }
        apply(ped);
        if (now >= nextPublish) {
            nextPublish = now + 250;
            publish(now);
        }
    }
};
