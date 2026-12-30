// 0.2.43 shared robbery world state: the wire texts (shared/robbery_world.hpp), the server's book (server/robbery_world.hpp:
// checks, first wins, interest, late joiners, resets, charges, limits) and, with the Larp extension, the client's side
// (adapters/larp/robbery_world_channel.hpp: notices, parts, the game frame, the game module's ring). Pure logic.
#include "server/robbery_world.hpp"
#include "shared/robbery_world.hpp"
#include "protocol/codec.hpp"
#include "shared/host_profile.hpp"
#ifdef SIXM_TEST_LARP_CHANNEL
#include "adapters/larp/robbery_world_channel.hpp"
#endif
#include <cmath>
#include <cstdio>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace sixm;

namespace {
void check(bool ok, const std::string &what) {
    if (!ok) throw std::runtime_error(what);
}
std::vector<std::string> words(const std::string &line) {
    std::istringstream in(line);
    std::vector<std::string> out;
    for (std::string w; in >> w;) out.push_back(w);
    return out;
}
const std::uint64_t kCase = rworld::modelKey("prop_am_jewel_counter_w_01a");
const std::uint64_t kRing = rworld::modelKey("prop_am_jewel_ring_01a");
const std::uint64_t kVault = rworld::modelKey("mint_door_vault_02a_2m5_r");
const std::uint64_t kBlown = rworld::modelKey("mint_door_vault_damaged_2m5_r");
const std::uint64_t kCharge = rworld::modelKey("prop_am_cs_heist_thermite_01a");
constexpr std::uint32_t kSite = 0x1A2B3C4D;

rworld::Report rep(std::uint8_t kind, std::uint64_t model, float x, float y, float z, std::uint8_t flags, float value = 0) {
    rworld::Report r;
    r.site = kSite;
    r.kind = kind;
    r.model = model;
    r.x = x, r.y = y, r.z = z;
    r.flags = flags;
    r.value = value;
    return r;
}
RobberyWorldBook::Where at(double x, double y, double z, std::uint64_t entity = 7, std::string instance = "") {
    return {x, y, z, std::move(instance), entity};
}

void codec() {
    // The capability bit is its own and has a name.
    check(robberyWorldCapability == (Id(1) << 24), "bit 24");
    for (const Id other : {markerCapability, gameplayCapability, spatialCapability, playerTagCapability, jumpCapability, runtimeReadyCapability,
                           vehicleCapability, spawnTargetCapability, voiceCapability, contentCapability, lookCapability, relocationCapability,
                           fastMotionCapability, playerSampleCapability, poseBatchCapability, vehicleLookCapability, weaponCapability,
                           populationCapability, trafficCapability, adaptiveRateCapability, spotCapability, playerStateCapability,
                           Id(1) << 23, Id(1) << 27, Id(1) << 28, Id(1) << 29, Id(1) << 30, Id(1) << 40, Id(1) << 41, Id(1) << 44, Id(1) << 63})
        check((other & robberyWorldCapability) == 0, "no collision with another capability bit");
    check(compat::capabilityBit("robbery-world") == robberyWorldCapability, "named robbery-world");
    // Hashes: murmur64 for models (the Bank-Heist-Mod's vault key), joaat for events.
    check(rworld::modelKey("mint_door_vault_01b_1m1_r") == 0xEE9320A659DC5F42ull, "a vault door key");
    check(rworld::joaat("unlocksafe") == 0x5900E392u, "joaat");
    // A report round-trips, with and without the clip.
    auto r = rep(rworld::glassCase, kCase, -680.25f, -100.5f, 5.f, rworld::broken | rworld::taken);
    auto line = rworld::format(r);
    check(line == "robbery-fixture 1a2b3c4d case " + [] { char b[20]; std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(kCase)); return std::string(b); }() +
                      " -680.25 -100.50 5.00 0.00 03", "report text: " + line);
    auto back = rworld::parseReport(words(line));
    check(back && back->kind == r.kind && back->model == r.model && back->x == r.x && back->flags == r.flags && !back->anim.any(), "report round trip");
    r.anim = {0x11112222, 0x33334444};
    back = rworld::parseReport(words(rworld::format(r)));
    check(back && back->anim == r.anim, "report with a clip");
    // Refused: unknown kind, a flag the kind cannot have, no flag, a bad number, extra words, site 0.
    for (const auto *bad : {"robbery-fixture 1a2b3c4d bogus 00000000000000aa 1 2 3 0 01", "robbery-fixture 1a2b3c4d loot 00000000000000aa 1 2 3 0 01",
                            "robbery-fixture 1a2b3c4d case 00000000000000aa 1 2 3 0 00", "robbery-fixture 1a2b3c4d case 00000000000000aa 1 nan 3 0 01",
                            "robbery-fixture 1a2b3c4d case 00000000000000aa 1 2 3 0 01 x", "robbery-fixture 00000000 case 00000000000000aa 1 2 3 0 01",
                            "robbery-fixture 1a2b3c4d case 00000000000000aa 1 2 3 0 40", "robbery-fixture 1a2b3c4d case 00000000000000aa 1 2 3 999 01",
                            "robbery-fixture 1a2b3c4d case 0 1 2 3 0 01"})
        check(!rworld::parseReport(words(bad)), std::string("refused: ") + bad);
    // Fixture lists round-trip; parts stay under a notice's size.
    std::vector<rworld::Fixture> list;
    for (int i = 0; i < int(rworld::partFixtures); ++i) {
        rworld::Fixture f;
        f.kind = rworld::glassCase;
        f.flags = rworld::broken | rworld::taken | rworld::gone * 0;
        f.model = 0xFFFFFFFFFFFFFFFFull - std::uint64_t(i);
        f.x = -99999.99f, f.y = 99999.99f, f.z = -1234.56f, f.value = -1.f;
        f.actor = 18446744073709551615ull;
        f.ageMs = 4294967295u, f.serial = 4294967295u, f.mine = i % 2 == 0;
        f.anim = {0xFFFFFFFF, 0xFFFFFFFF};
        list.push_back(f);
    }
    const auto text = rworld::formatFixtures(list.data(), list.size());
    check(text.size() + 300 < 4096, "a full part fits one notice: " + std::to_string(text.size()));
    auto parsed = rworld::parseFixtures(text);
    check(parsed && *parsed == list, "fixture list round trip");
    check(!rworld::parseFixtures(text + ";" + text.substr(0, text.find(';'))), "a part holds at most partFixtures");
    check(rworld::parseFixtures("") && rworld::parseFixtures("")->empty(), "empty list");
    check(!rworld::parseFixtures("1,aa,1,2,3,0,01,0,0,0,2,0,0"), "mine is 0 or 1");
    // The catalogue and clip texts round-trip and fit the config notice.
    const auto &cat = rworld::defaultCatalogue();
    check(!cat.empty() && cat.size() <= rworld::maxCatalogue, "default catalogue size");
    const auto ctext = rworld::formatCatalogue(cat);
    check(ctext.size() + 400 < 4096, "the catalogue fits one notice: " + std::to_string(ctext.size()));
    const auto cback = rworld::parseCatalogue(ctext);
    check(cback && cback->size() == cat.size(), "catalogue round trip");
    for (std::size_t i = 0; i < cat.size(); ++i)
        check((*cback)[i].kind == cat[i].kind && (*cback)[i].model == cat[i].model && (*cback)[i].after == cat[i].after &&
                  std::abs((*cback)[i].reach - cat[i].reach) < 0.06f, "catalogue entry " + std::to_string(i));
    bool swap = false;
    for (const auto &e : cat) swap = swap || (e.model == kVault && e.after == kBlown);
    check(swap, "the 2.5 m vault door swaps to its blown model");
    const std::vector<rworld::ActionAnim> anims{{rworld::openUp, {rworld::joaat("gameplay@interaction_prop@ambient@register@open@mid@unarmed@front@rh"),
                                                                  rworld::joaat("rf_enter")}, 1500}};
    const auto aback = rworld::parseActionAnims(rworld::formatActionAnims(anims));
    check(aback && *aback == anims, "clips round trip");
    check(!rworld::parseCatalogue("12:00000000000000aa:2.5") && !rworld::parseCatalogue("1:00000000000000aa:20"), "bad catalogue refused");
    // Actions.
    check(rworld::actionOf(rworld::glassCase, rworld::broken) == rworld::smash && rworld::actionOf(rworld::loot, rworld::taken) == rworld::grab &&
              rworld::actionOf(rworld::vault, rworld::open) == rworld::noAction && rworld::actionOf(rworld::till, rworld::open) == rworld::openUp &&
              rworld::actionOf(rworld::charge, rworld::planted) == rworld::plant,
          "actions");
}

void rules() {
    RobberyWorldBook b;
    const std::uint64_t t = 1000;
    // Only a negotiated client reports; a player without a position cannot.
    check(b.report("s1", rep(rworld::glassCase, kCase, 10, 10, 1, rworld::broken), at(10, 10, 1), t).verdict == RobberyWorldBook::Verdict::refused,
          "no capability");
    b.setClient("s1", true, t);
    b.setClient("s2", true, t);
    check(b.report("s1", rep(rworld::glassCase, kCase, 10, 10, 1, rworld::broken), std::nullopt, t).reason.starts_with("no_position"), "no position");
    // Out of reach (flat and vertical), not a fixture, the wrong kind, a flag the kind cannot have.
    check(b.report("s1", rep(rworld::glassCase, kCase, 10, 10, 1, rworld::broken), at(20, 10, 1), t).reason.starts_with("out_of_range"), "far");
    check(b.report("s1", rep(rworld::glassCase, kCase, 10, 10, 1, rworld::broken), at(10, 10, 9), t).reason.starts_with("out_of_range"), "above");
    check(b.report("s1", rep(rworld::glassCase, 0x1234, 10, 10, 1, rworld::broken), at(10, 10, 1), t).reason.starts_with("not_fixture"), "unknown model");
    check(b.report("s1", rep(rworld::loot, kCase, 10, 10, 1, rworld::taken), at(10, 10, 1), t).reason.starts_with("not_fixture"), "wrong kind");
    check(b.report("s1", rep(rworld::glassCase, kCase, 10, 10, 1, rworld::open), at(10, 10, 1), t).reason.starts_with("invalid"), "bad flag");
    // Accepted, then the same again is "already" (no change, no event).
    auto o = b.report("s1", rep(rworld::glassCase, kCase, 10, 10, 1, rworld::broken), at(11, 10, 1), t);
    check(o.verdict == RobberyWorldBook::Verdict::accepted && o.added == rworld::broken, "accepted");
    check(b.report("s1", rep(rworld::glassCase, kCase, 10.2f, 10, 1, rworld::broken), at(11, 10, 1), t + 10).verdict ==
              RobberyWorldBook::Verdict::unchanged,
          "the same case (within sameM) again: unchanged");
    // Two players at the same case at once: the first wins each flag.
    o = b.report("s2", rep(rworld::glassCase, kCase, 10, 10, 1, rworld::broken | rworld::taken), at(9, 10, 1, 8), t + 20);
    check(o.verdict == RobberyWorldBook::Verdict::accepted && o.added == rworld::taken, "the second gets only what was still there");
    check(b.report("s1", rep(rworld::glassCase, kCase, 10, 10, 1, rworld::taken), at(11, 10, 1), t + 30).verdict == RobberyWorldBook::Verdict::unchanged,
          "taken once only");
    // A swapped-in model counts as its original (the blown vault door).
    o = b.report("s1", rep(rworld::vault, kBlown, 14, 10, 1, rworld::broken), at(12, 10, 1), t + 40);
    check(o.verdict == RobberyWorldBook::Verdict::accepted && o.fixture.model == kVault, "after model -> original");
    // A door's ratio changes both ways; a small change is noise.
    check(b.report("s1", rep(rworld::vault, kVault, 14, 10, 1, rworld::open, 1.f), at(12, 10, 1), t + 50).valueChanged, "vault opened");
    check(b.report("s1", rep(rworld::vault, kVault, 14, 10, 1, rworld::open, 0.98f), at(12, 10, 1), t + 60).verdict ==
              RobberyWorldBook::Verdict::unchanged,
          "a 2% wobble is no change");
    check(b.report("s1", rep(rworld::vault, kVault, 14, 10, 1, rworld::open, 0.f), at(12, 10, 1), t + 70).valueChanged, "closed again");
    // Outside the site's radius around its first fixture: refused.
    check(b.report("s1", rep(rworld::glassCase, kCase, 90, 10, 1, rworld::broken), at(90, 10, 1), t + 80).reason.starts_with("out_of_site"),
          "out of the site");
    // The same site hash in another instance is another place.
    check(b.report("s1", rep(rworld::glassCase, kCase, 90, 10, 1, rworld::broken), at(90, 10, 1, 7, "session:2"), t + 90).verdict ==
              RobberyWorldBook::Verdict::accepted,
          "instances are separate");
    // Rate: a burst, then refusals until tokens come back.
    RobberyWorldBook r;
    r.setClient("s", true, 0);
    int refused = 0;
    for (int i = 0; i < 40; ++i)
        if (r.report("s", rep(rworld::loot, kRing, 0, 0, 0, rworld::taken), at(0, 0, 0), 5000).reason.starts_with("too_fast")) ++refused;
    check(refused == 40 - int(r.settings().burst), "burst then too_fast");
    // Limits: fixtures per site.
    RobberyWorldBook l;
    l.setClient("s", true, 0);
    RobberyWorldBook::Settings s;
    std::size_t accepted = 0;
    for (std::size_t i = 0; i < rworld::maxFixtures + 5; ++i) {
        const float x = float(i % 40) * 1.f, y = float(i / 40) * 1.f;
        if (l.report("s", rep(rworld::loot, kRing, x, y, 0, rworld::taken), at(x, y, 0), 100000 * (i + 1)).verdict == RobberyWorldBook::Verdict::accepted)
            ++accepted;
    }
    check(accepted == rworld::maxFixtures, "at most maxFixtures per site, then refused");
    // Entity sets: any set hash, the value 0 or 1 only; changes back and forth.
    RobberyWorldBook e;
    e.setClient("s", true, 0);
    check(e.report("s", rep(rworld::entitySet, 0xC5A40B64, 0, 0, 0, rworld::used, 1.f), at(0, 0, 0), 1).verdict == RobberyWorldBook::Verdict::accepted,
          "entity set on");
    check(e.report("s", rep(rworld::entitySet, 0xC5A40B64, 3, 3, 0, rworld::used, 0.f), at(3, 3, 0), 2).valueChanged, "the same set elsewhere in the site");
    check(e.report("s", rep(rworld::entitySet, 0xC5A40B64, 3, 3, 0, rworld::used, 0.5f), at(3, 3, 0), 3).reason.starts_with("invalid"), "0/1 only");
    check(e.report("s", rep(rworld::entitySet, 0x12345678, 3, 3, 0, rworld::used, 1.f), at(3, 3, 0), 4).reason.starts_with("not_fixture"),
          "only the robbery places' entity sets");
    // One session cannot open place after place (a cheat filling the server's places): three per window.
    RobberyWorldBook q;
    q.setClient("s", true, 0);
    int opened = 0;
    for (std::uint32_t i = 0; i < 6; ++i) {
        auto rr = rep(rworld::loot, kRing, float(i) * 500, 0, 0, rworld::taken);
        rr.site = 0x100 + i;
        if (q.report("s", rr, at(float(i) * 500, 0, 0), 1000 + i).verdict == RobberyWorldBook::Verdict::accepted) ++opened;
    }
    check(opened == 3, "three new places per window, then too_many_places");
    auto later = rep(rworld::loot, kRing, 9000, 0, 0, rworld::taken);
    later.site = 0x200;
    check(q.report("s", later, at(9000, 0, 0), 1000 + 11 * 60 * 1000).verdict == RobberyWorldBook::Verdict::accepted, "and again after the window");
}

void interest() {
    RobberyWorldBook b;
    b.setClient("robber", true, 0);
    b.setClient("near", true, 0);
    b.setClient("far", true, 0);
    b.setClient("other", true, 0);
    check(b.deliver("near", at(0, 0, 0), 10).empty(), "nothing before any change");
    check(b.report("robber", rep(rworld::glassCase, kCase, 0, 0, 0, rworld::broken), at(1, 0, 0, 5), 100).verdict == RobberyWorldBook::Verdict::accepted,
          "robbed");
    // The viewer near gets the site with the robber's entity and its age; the robber gets it marked mine; far and another
    // instance get nothing.
    auto d = b.deliver("near", at(50, 0, 0), 600);
    check(d.size() == 1 && !d[0].gone && d[0].fixtures.size() == 1 && d[0].fixtures[0].actor == 5 && !d[0].fixtures[0].mine &&
              d[0].fixtures[0].ageMs == 500,
          "near: whole state");
    d = b.deliver("robber", at(1, 0, 0), 600);
    check(d.size() == 1 && d[0].fixtures[0].mine, "robber: mine");
    check(b.deliver("far", at(500, 0, 0), 600).empty(), "far: nothing");
    check(b.deliver("other", at(1, 0, 0, 9, "session:2"), 600).empty(), "another instance: nothing");
    // Nothing again until a change; a change goes to everyone who has it.
    check(b.deliver("near", at(50, 0, 0), 700).empty(), "no resend without a change");
    b.report("robber", rep(rworld::glassCase, kCase, 0, 0, 0, rworld::taken), at(1, 0, 0, 5), 800);
    d = b.deliver("near", at(50, 0, 0), 900);
    check(d.size() == 1 && d[0].fixtures[0].flags == (rworld::broken | rworld::taken), "change delivered");
    // A late joiner walking in gets the whole state at once.
    d = b.deliver("far", at(100, 0, 0), 1000);
    check(d.size() == 1 && d[0].fixtures.size() == 1 && d[0].fixtures[0].flags == (rworld::broken | rworld::taken), "late joiner");
    // Hysteresis: 140 m keeps it (leave 160), 170 m sends gone; coming back sends it again.
    check(b.deliver("far", at(140, 0, 0), 1100).empty(), "still in");
    d = b.deliver("far", at(170, 0, 0), 1200);
    check(d.size() == 1 && d[0].gone, "gone when out of range");
    check(b.deliver("far", at(130, 0, 0), 1300).empty(), "not back until within interest (120)");
    d = b.deliver("far", at(100, 0, 0), 1400);
    check(d.size() == 1 && !d[0].gone, "back again");
    // No position (dead screen, not playing): gone.
    d = b.deliver("near", std::nullopt, 1500);
    check(d.size() == 1 && d[0].gone, "no position: gone");
    // resend: everything again (a respawn).
    b.resend("robber");
    d = b.deliver("robber", at(1, 0, 0), 1600);
    check(d.size() == 1 && !d[0].gone, "resend");
}

void reset() {
    RobberyWorldBook b;
    b.setClient("r", true, 0);
    b.setClient("v", true, 0);
    b.report("r", rep(rworld::glassCase, kCase, 0, 0, 0, rworld::broken), at(1, 0, 0), 100);
    auto d = b.deliver("v", at(10, 0, 0), 200);
    check(d.size() == 1 && d[0].reset == 0, "delivered");
    // A resource resets the place: everyone near gets it empty with the reset count raised.
    check(b.reset("", kSite, 300).size() == 1, "reset one site");
    d = b.deliver("v", at(10, 0, 0), 400);
    check(d.size() == 1 && d[0].fixtures.empty() && d[0].reset == 1, "empty state after the reset");
    check(b.reset("", kSite, 500).empty(), "an empty site is not reset again");
    // The case can be broken again after the reset.
    check(b.report("r", rep(rworld::glassCase, kCase, 0, 0, 0, rworld::broken), at(1, 0, 0), 600).verdict == RobberyWorldBook::Verdict::accepted,
          "robbable again");
    // Idle: after resetIdleMs without a change the book resets it itself.
    RobberyWorldBook::Settings s;
    s.resetIdleMs = 10000;
    s.tombstoneMs = 5000;
    RobberyWorldBook i(s);
    i.setClient("r", true, 0);
    i.setClient("v", true, 0);
    i.report("r", rep(rworld::loot, kRing, 0, 0, 0, rworld::taken), at(0, 0, 0), 100);
    i.deliver("v", at(5, 0, 0), 200);
    check(i.tick(5000).empty(), "not idle yet");
    auto resets = i.tick(10200);
    check(resets.size() == 1 && resets[0].reason == "idle", "idle reset");
    d = i.deliver("v", at(5, 0, 0), 10300);
    check(d.size() == 1 && d[0].fixtures.empty(), "viewers get the empty place");
    // After the tombstone the site is erased; a viewer that had it is told it is gone.
    i.tick(16000);
    check(i.sites().empty(), "erased");
    d = i.deliver("v", at(5, 0, 0), 16100);
    check(d.size() == 1 && d[0].gone, "gone after erase");

    // 0.2.43 final review: the idle reset never comes before the longest robbery cooldown (bank 40 min) by default, and a
    // resource holding the place (online.robberies for its cooldown_s) keeps it robbed until it puts it back itself.
    check(RobberyWorldBook::Settings{}.resetIdleMs >= 40ull * 60 * 1000, "the default idle reset is past a bank's 40 min cooldown");
    RobberyWorldBook h(s);
    h.setClient("r", true, 0);
    h.hold(kSite, std::nullopt, 60000);  // the robbery starts before any fixture is reported
    h.report("r", rep(rworld::loot, kRing, 0, 0, 0, rworld::taken), at(0, 0, 0), 100);
    check(h.tick(10200).empty() && h.tick(59000).empty(), "held: no idle reset during the resource's cooldown");
    resets = h.tick(60000);
    check(resets.size() == 1 && resets[0].reason == "idle" && h.holds() == 0, "the hold over: the idle reset comes, the hold is gone");
    RobberyWorldBook o(s);
    o.setClient("r", true, 0);
    o.hold(kSite, std::string("home:1"), 60000);  // another instance's hold
    o.hold(kSite + 1, std::nullopt, 60000);       // another site's
    o.report("r", rep(rworld::loot, kRing, 0, 0, 0, rworld::taken), at(0, 0, 0), 100);
    check(o.tick(10200).size() == 1, "a hold of another instance or another site does not hold this one");
    RobberyWorldBook lifted(s);
    lifted.setClient("r", true, 0);
    lifted.hold(kSite, std::nullopt, 60000);
    lifted.hold(kSite, std::nullopt, 0);
    lifted.report("r", rep(rworld::loot, kRing, 0, 0, 0, rworld::taken), at(0, 0, 0), 100);
    check(lifted.tick(10200).size() == 1, "a hold of 0 lifts it");
}

void charges() {
    RobberyWorldBook::Settings s;
    s.chargeTimeoutMs = 60000;
    RobberyWorldBook b(s);
    b.setClient("planter", true, 0);
    b.setClient("v", true, 0);
    // Planted with a heading; exploded reported alone implies planted.
    auto o = b.report("planter", rep(rworld::charge, kCharge, 0, 0, 0, rworld::planted, 90.f), at(1, 0, 0), 100);
    check(o.verdict == RobberyWorldBook::Verdict::accepted && o.fixture.value == 90.f, "planted with its heading");
    o = b.report("v", rep(rworld::charge, kCharge, 5, 5, 0, rworld::exploded), at(5, 5, 0), 200);
    check(o.verdict == RobberyWorldBook::Verdict::accepted && (o.fixture.flags & rworld::planted) && (o.fixture.flags & rworld::exploded),
          "exploded implies planted");
    // The planter leaves before it goes off: the charge is gone for everyone (no explosion shown), and stays gone.
    b.report("planter", rep(rworld::charge, kCharge, 0, 0, 0, rworld::planted, 0.f), at(1, 0, 0), 300);
    b.setClient("planter", false, 400);
    auto ex = b.takeExpired();
    check(ex.size() == 1 && ex[0].reason == "planter_left", "planter left");
    const auto f = b.fixtures("", kSite, 500);
    bool gone = false;
    for (const auto &x : f) gone = gone || (x.model == kCharge && x.x == 0 && (x.flags & rworld::gone));
    check(gone, "gone flag");
    b.setClient("p2", true, 500);
    o = b.report("p2", rep(rworld::charge, kCharge, 0, 0, 0, rworld::exploded), at(1, 0, 0), 600);
    check(!(o.added & rworld::exploded), "a removed charge does not go off afterwards");
    // A charge nobody sets off is gone after the timeout.
    b.report("p2", rep(rworld::charge, kCharge, 2, 0, 0, rworld::planted, 0.f), at(1, 0, 0), 1000);
    b.tick(30000);
    check(b.takeExpired().empty(), "not yet");
    b.tick(62000);
    ex = b.takeExpired();
    check(ex.size() == 1 && ex[0].reason == "timeout", "timed out");
}


// Five players in one jewellery store (12-18): robbers, watchers, a late arrival, simultaneous actions, a conflict on
// one item, the owner leaving, a burst, and the reset reaching all five, each change delivered once and in order.
void five() {
    RobberyWorldBook b;
    const std::vector<std::string> all{"A", "B", "C", "D", "E"};
    std::map<std::string, RobberyWorldBook::Where> pos{{"A", at(0.5, 0, 0, 101)}, {"B", at(0.5, 0.5, 0, 102)}, {"C", at(1, 1.5, 0, 103)},
                                                       {"D", at(1.5, 1, 0, 104)}, {"E", at(300, 0, 0, 105)}};
    for (const auto &s : all) b.setClient(s, true, 0);
    std::map<std::string, std::uint64_t> lastRev;
    std::map<std::string, std::vector<rworld::Fixture>> view;
    std::map<std::string, int> got;
    auto pump = [&](std::uint64_t now) {
        for (const auto &s : all) {
            for (const auto &d : b.deliver(s, pos[s], now)) {
                if (d.gone) { view.erase(s); lastRev.erase(s); continue; }
                check(d.rev > lastRev[s], s + ": revisions only rise");
                lastRev[s] = d.rev;
                view[s] = d.fixtures;
                ++got[s];
            }
        }
    };
    auto flagsAt = [&](const std::string &s, std::uint64_t model, float x) {
        for (const auto &f : view[s])
            if (f.model == model && std::abs(f.x - x) < 0.1f) return f.flags;
        return std::uint8_t(0xFF);
    };
    pump(10);
    // Simultaneous: A and B smash two cases in the same tick; C and D grab the same ring in the same tick.
    check(b.report("A", rep(rworld::glassCase, kCase, 0, 0, 0, rworld::broken), pos["A"], 1000).verdict == RobberyWorldBook::Verdict::accepted, "A smashes");
    check(b.report("B", rep(rworld::glassCase, kCase, 3, 0, 0, rworld::broken), pos["B"], 1000).verdict == RobberyWorldBook::Verdict::accepted, "B smashes");
    const auto c = b.report("C", rep(rworld::loot, kRing, 1, 1, 0, rworld::taken), pos["C"], 1000);
    const auto d = b.report("D", rep(rworld::loot, kRing, 1, 1, 0, rworld::taken), pos["D"], 1000);
    check(c.verdict == RobberyWorldBook::Verdict::accepted && c.added == rworld::taken, "C first wins the ring");
    check(d.verdict == RobberyWorldBook::Verdict::unchanged && d.added == 0, "D second: already");
    auto h = b.takeHandovers();
    check(h.size() == 1 && h[0].to == "A" && h[0].reason == "first", "A keeps the place");
    pump(1100);
    for (const auto &s : {"A", "B", "C", "D"}) {
        check(got[s] == 1, std::string(s) + ": one delivery for the burst of changes");
        check(flagsAt(s, kCase, 0) == rworld::broken && flagsAt(s, kCase, 3) == rworld::broken && flagsAt(s, kRing, 1) == rworld::taken,
              std::string(s) + ": the same world");
    }
    check(!got.contains("E"), "E far away: nothing yet");
    // Every viewer sees who did what (the replica to animate); D's game is told the ring is C's (its own grab came second).
    for (const auto &f : view["D"])
        if (f.model == kRing) check(f.actor == 103 && !f.mine, "the ring is C's for D");
    for (const auto &f : view["C"])
        if (f.model == kRing) check(f.mine, "the ring is C's own for C");
    pump(1200);
    for (const auto &s : {"A", "B", "C", "D"}) check(got[s] == 1, std::string(s) + ": nothing duplicated");
    // E walks in mid-way: the whole current state at once.
    pos["E"] = at(40, 0, 0, 105);
    pump(1300);
    check(got["E"] == 1 && view["E"].size() == 3 && flagsAt("E", kRing, 1) == rworld::taken, "E's snapshot");
    // The owner's door swing holds against a different swing from another game for a moment.
    const std::uint64_t vault = rworld::modelKey("mint_door_vault_01a_1m1_r");
    check(b.report("A", rep(rworld::vault, vault, 2, 2, 0, rworld::open, 1.f), pos["A"], 2000).verdict == RobberyWorldBook::Verdict::accepted, "A opens");
    check(b.report("B", rep(rworld::vault, vault, 2, 2, 0, rworld::open, -1.f), pos["B"], 2500).reason.starts_with("owner_holds"), "owner holds");
    check(b.report("B", rep(rworld::vault, vault, 2, 2, 0, rworld::open, -1.f), pos["B"], 4000).verdict == RobberyWorldBook::Verdict::accepted,
          "later, B may swing it");
    pump(4100);
    // A plants a charge, then disconnects mid-robbery: the charge goes for everyone, the place goes to the nearest (B).
    b.report("A", rep(rworld::charge, kCharge, 1, 0, 0, rworld::planted, 45.f), pos["A"], 5000);
    pump(5100);
    b.setClient("A", false, 6000);
    pos.erase("A");
    h = b.takeHandovers();
    check(h.size() == 1 && h[0].from == "A" && h[0].to == "B" && h[0].reason == "left", "owner handed to the nearest");
    check(b.takeExpired().size() == 1, "A's charge gone");
    const std::vector<std::string> left{"B", "C", "D", "E"};
    std::map<std::string, int> before = got;
    std::vector<rworld::Fixture> first;
    for (const auto &s : left) {
        const auto ds = b.deliver(s, pos[s], 6100);
        check(ds.size() == 1 && ds[0].owner == (s == "B"), s + ": one delivery; B is told it keeps the place");
        std::vector<rworld::Fixture> fx = ds[0].fixtures;
        for (auto &f : fx) f.mine = false;
        if (first.empty()) first = fx;
        check(fx == first, s + ": identical state for everyone");
        bool gone = false;
        for (const auto &f : fx) gone = gone || (f.model == kCharge && (f.flags & rworld::gone));
        check(gone, s + ": the charge is gone");
        lastRev[s] = ds[0].rev;
    }
    // B walks away: C is the nearest left and keeps it.
    pos["B"] = at(400, 0, 0, 102);
    for (const auto &s : left) b.deliver(s, pos[s], 7000);
    b.tick(7100);
    h = b.takeHandovers();
    check(h.size() == 1 && h[0].from == "B" && (h[0].to == "C" || h[0].to == "D") && h[0].reason == "away", "away: handed on");
    // A burst from four robbers at once stays within the rate (nothing refused).
    for (const auto &s : {"C", "D", "E"})
        for (int i = 0; i < 16; ++i) {
            const float x = 5.f + float(i) * 0.1f;
            auto p = pos[s];
            p.x = x, p.y = 5;
            check(b.report(s, rep(rworld::loot, kRing, x, 5, 0, rworld::taken), p, 8000).verdict != RobberyWorldBook::Verdict::refused,
                  std::string(s) + ": a burst of 16 is never refused");
        }
    // Reset after the cooldown reaches all five (A again, reconnected, walking in).
    b.setClient("A", true, 9000);
    pos["A"] = at(2, 2, 0, 111);
    pos["B"] = at(10, 0, 0, 102);
    for (const auto &s : all) b.deliver(s, pos[s], 9100);
    check(b.reset("", kSite, 10000).size() == 1, "reset");
    for (const auto &s : all) {
        const auto ds = b.deliver(s, pos[s], 10100);
        check(ds.size() == 1 && !ds[0].gone && ds[0].fixtures.empty() && ds[0].reset == 1, s + ": the reset reaches everyone");
        check(b.deliver(s, pos[s], 10200).empty(), s + ": once");
    }
}
#ifdef SIXM_TEST_LARP_CHANNEL
std::string event(const std::string &name, const std::string &data) { return "{\"t\":\"event\",\"name\":\"" + name + "\",\"data\":" + data + "}"; }
void client() {
    using namespace sixm::larp;
    RobberyWorldClient c;
    // Config first: the catalogue and clips.
    const std::string cat = rworld::formatCatalogue(rworld::defaultCatalogue());
    check(c.notice(event("robbery.world", "{\"enabled\":true,\"catalogue\":\"" + cat + "\",\"anims\":\"\",\"explosion\":58,\"shake\":0.3,\"fresh_ms\":2500}"), 1),
          "config");
    check(!c.notice(event("robbery.world", "{\"enabled\":true,\"catalogue\":\"" + cat + "\",\"anims\":\"\",\"explosion\":58,\"shake\":0.3,\"fresh_ms\":2500}"), 2),
          "same config: no change");
    check(!c.notice(event("robbery.world", "{\"enabled\":true,\"catalogue\":\"zz\"}"), 3), "bad catalogue ignored");
    // A site in two parts.
    std::vector<rworld::Fixture> fx;
    for (int i = 0; i < 30; ++i) {
        rworld::Fixture f;
        f.kind = rworld::loot;
        f.flags = rworld::taken;
        f.model = kRing;
        f.x = float(i), f.y = 2, f.z = 3;
        f.actor = 77;
        f.ageMs = 100;
        f.serial = std::uint32_t(i + 1);
        fx.push_back(f);
    }
    const auto part = [&](int p, int parts, std::size_t from, std::size_t n, const std::string &rev) {
        return event("robbery.site", "{\"site\":\"1a2b3c4d\",\"instance\":\"\",\"rev\":\"" + rev + "\",\"reset\":0,\"part\":" + std::to_string(p) +
                                         ",\"parts\":" + std::to_string(parts) + ",\"fixtures\":\"" + rworld::formatFixtures(&fx[from], n) + "\"}");
    };
    check(!c.notice(part(1, 2, 0, 24, "9"), 10), "first part: waiting");
    check(c.notice(part(2, 2, 24, 6, "9"), 11), "second part: whole");
    check(!c.notice(part(1, 2, 0, 24, "9"), 12) && !c.notice(part(2, 2, 24, 6, "9"), 13), "a resend of the same state: no change");
    check(!c.notice(part(2, 2, 24, 6, "10"), 14), "a part out of order is dropped");
    // An older state arriving late (reordered) never replaces a newer one.
    check(!c.notice(part(1, 1, 0, 3, "5"), 15), "an older revision is ignored");
    // The directive in the game frame (here: shifted by +1000 x, heading + 1).
    auto d = std::make_unique<RobberyWorldV1>();
    c.directive(*d, 1000, [](const ServerPoint &p) -> std::optional<GamePoint> { return GamePoint{p.x + 1000, p.y, p.z, p.heading + 1}; });
    check(d->enabled && d->fixtures == 30 && d->fix[3].x == 1003.f && d->fix[3].actor == 77 && d->fix[3].ageMs == 100 + (1000 - 11) &&
              d->explosion == 58 && d->entries == rworld::defaultCatalogue().size() && d->sites == 1 && d->siteHashes[0] == kSite,
          "directive");
    check(d->valid(1000) && !d->valid(20000), "stale after 10 s");
    // Gone drops the site.
    check(c.notice(event("robbery.site", "{\"site\":\"1a2b3c4d\",\"instance\":\"\",\"gone\":true}"), 20), "gone");
    c.directive(*d, 1000, [](const ServerPoint &p) -> std::optional<GamePoint> { return GamePoint{p.x, p.y, p.z, 0}; });
    check(d->fixtures == 0 && d->sites == 0, "dropped");
    // The game module's ring -> commands (server frame), fresh items only, one every reportGapMs.
    RobberyFixtureObservationV1 ring{};
    ring.version = RobberyFixtureObservationV1::currentVersion;
    ring.pid = 42, ring.epoch = 5, ring.interval = 6;
    auto push = [&](std::uint64_t atMs, std::uint8_t kind, std::uint64_t model, std::uint8_t flags, float value) {
        auto &it = ring.items[ring.next % ring.items.size()];
        it = {};
        it.at = atMs, it.seq = ring.next++, it.site = kSite, it.model = model, it.x = 1010, it.y = 2, it.z = 3, it.value = value;
        it.kind = kind, it.flags = flags;
    };
    push(100, rworld::loot, kRing, rworld::taken, 0);         // old: before this client was here
    push(9000, rworld::glassCase, kCase, rworld::broken, 0);  // fresh
    push(9100, rworld::charge, kCharge, rworld::planted, 1.5f);
    ring.stamp = 9200;
    c.take(ring, 42, 5, 6, 9300);
    const auto toServer = [](const GamePoint &g) -> std::optional<ServerPoint> { return ServerPoint{g.x - 1000, g.y, g.z, g.heading * 10}; };
    auto cmd = c.next(9300, toServer);
    auto r = rworld::parseReport(words(cmd));
    check(r && r->kind == rworld::glassCase && r->x == 10.f && r->flags == rworld::broken, "fresh item sent, old one skipped: " + cmd);
    check(c.next(9350, toServer).empty(), "one per reportGapMs");
    cmd = c.next(9510, toServer);
    r = rworld::parseReport(words(cmd));
    check(r && r->kind == rworld::charge && std::abs(r->value - 15.f) < 0.01f, "charge heading converted: " + cmd);
    // A different epoch (another game session) is ignored.
    push(9500, rworld::loot, kRing, rworld::taken, 0);
    ring.stamp = 9500;
    c.take(ring, 42, 99, 6, 9500);
    check(c.next(9800, toServer).empty(), "other epoch ignored");
    // A respawn or load screen between the game's change and the send loses nothing and sends nothing twice.
    push(12000, rworld::glassCase, kCase, rworld::broken, 0);
    ring.stamp = 12000;
    c.take(ring, 42, 5, 6, 12000);
    c.reset();
    c.take(ring, 42, 5, 6, 12100);
    int cases = 0;
    for (std::uint64_t t = 12300; t < 14000; t += 250) {
        const auto sentNow = rworld::parseReport(words(c.next(t, toServer)));
        if (sentNow && sentNow->kind == rworld::glassCase && sentNow->x == 10.f) ++cases;
    }
    check(cases == 1, "kept through a respawn and sent once");
    // A queued report too old to be true of the place any more is dropped.
    push(13000, rworld::loot, kRing, rworld::taken, 0);
    ring.stamp = 13000;
    c.take(ring, 42, 5, 6, 13000);
    check(c.next(13000 + RobberyWorldClient::maxQueuedMs + 1, toServer).empty(), "stale report dropped");
    // Disconnect clears everything.
    c.disconnect();
    check(!c.enabled() && c.siteCount() == 0, "disconnect");
}
// 0.2.43 final review #13: a charge another player set off is shown, never a real explosion; the jolt fades with distance.
void chargeFx() {
    using sixm::larp::ChargeFx;
    check(ChargeFx::shakeAt(0.3f, 0.f) == 0.3f, "charge-fx: the configured jolt at the blast");
    check(std::fabs(ChargeFx::shakeAt(0.4f, ChargeFx::shakeReach / 2) - 0.2f) < 1e-6f, "charge-fx: half at half the reach");
    check(ChargeFx::shakeAt(0.4f, ChargeFx::shakeReach) == 0.f && ChargeFx::shakeAt(0.4f, 500.f) == 0.f, "charge-fx: none beyond the reach");
    check(ChargeFx::shakeAt(0.f, 1.f) == 0.f && ChargeFx::shakeAt(-1.f, 1.f) == 0.f && ChargeFx::shakeAt(0.3f, -1.f) == 0.f &&
              ChargeFx::shakeAt(0.3f, std::nanf("")) == 0.f && ChargeFx::shakeAt(std::nanf(""), 1.f) == 0.f,
          "charge-fx: no jolt configured, or a bad distance: none");
    check(ChargeFx::shakeAt(50.f, 0.f) == 2.f, "charge-fx: never above the channel's 2");
    check(sixm::rworld::joaat(ChargeFx::effect) == sixm::rworld::joaat("EXP_AIR_GRENADE") && ChargeFx::asset == sixm::rworld::joaat("core"),
          "charge-fx: the game's core asset and its one-shot grenade particle, by joaat");
}
#endif
}  // namespace

int main(int argc, char **argv) try {
    if (argc != 2) return 2;
    std::map<std::string, void (*)()> suites = {{"codec", codec}, {"rules", rules}, {"interest", interest}, {"reset", reset}, {"charges", charges}, {"five", five}};
#ifdef SIXM_TEST_LARP_CHANNEL
    suites["client"] = client;
    suites["charge-fx"] = chargeFx;
#endif
    suites.at(argv[1])();
    std::cout << "passed " << argv[1] << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
