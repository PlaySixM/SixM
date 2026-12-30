// Contact between players (0.2.43 fix, adapters/larp/player_contact.hpp): the rules from the server's word, which
// replicas get them and when, the local player's bump blocking, the paired-move guard, the victim's flinch, and the
// client's reading of "player.combat" / "player.struck" (shared/presentation.hpp). No game is involved.
#include "adapters/larp/player_contact.hpp"
#ifdef SIXM_TEST_LARP_CHANNEL
#include "shared/presentation.hpp"
#endif
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>

using namespace sixm::larp::contact;

namespace {
void check(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}

constexpr std::uint32_t kTakedowns = 64, kPush = 128;  // PresentationRecord::playersTakedowns / playersPush

void rules() {
    check(rulesOf(0, kTakedowns, kPush) == Rules{false, false}, "a server that says nothing allows neither");
    check(rulesOf(1 | 2 | 4, kTakedowns, kPush) == Rules{false, false}, "other combat bits allow nothing");
    check(rulesOf(kTakedowns, kTakedowns, kPush) == Rules{true, false} && rulesOf(kPush, kTakedowns, kPush) == Rules{false, true},
          "each permission on its own");
    check(!Rules{true, true}.blocksAnything() && Rules{true, false}.blocksAnything(), "blocks anything");
    // The bits: a player's impact, melee and the bumps; never bullets, vehicles, fire, explosions or falls.
    check(kReplicaBlocking == ((1u << 4) | (1u << 7) | (1u << 13) | (1u << 14) | (1u << 15)), "the replica's bits");
    check(kLocalBlocking == ((1u << 13) | (1u << 14) | (1u << 15)) && !(kLocalBlocking & rbfMelee),
          "the local player keeps melee knockdowns (an NPC's punch), loses the bumps");
    check(!(kReplicaBlocking & 1u) && !(kReplicaBlocking & 2u) && !(kReplicaBlocking & (1u << 5)) && !(kReplicaBlocking & (1u << 9)),
          "bullets, vehicles, explosions and falls stay");
    bool knockout = false, takedowns = false, grapple = false, hitReactions = false;
    for (int f : kNoTakedownFlags) {
        knockout |= f == 242;
        takedowns |= f == 273;
        grapple |= f == 131;
        hitReactions |= f == 26 || f == 25;  // DisableMeleeHitReactions / DisableMelee: punches must still land and show
    }
    check(knockout && takedowns && grapple && !hitReactions, "takedowns, grapples and knockouts off; punches and their reactions kept");
}

void replicaBook() {
    ReplicaBook b;
    const Rules off{false, false}, on{true, true}, pushOnly{false, true};
    auto s = b.due(7, 100, off, 1000);
    check(s && s->want == off && !s->had && s->takedownFlags() == true && s->pushBlocking() == true, "a new replica gets the rules");
    b.applied(7, 100, off, 1000);
    check(!b.due(7, 100, off, 1500), "not again at once");
    s = b.due(7, 100, off, 1000 + ReplicaBook::refreshMs);
    check(s && s->had == off, "again every refreshMs (a body swap may reset a ped's flags)");
    b.applied(7, 100, off, 3000);
    s = b.due(7, 200, off, 3100);
    check(s && !s->had, "a new ped for the same player: written at once, nothing to undo on it");
    b.applied(7, 200, off, 3100);
    s = b.due(7, 200, pushOnly, 3200);
    check(s && s->takedownFlags() == true && s->pushBlocking() == false, "the server allows pushes: the blocking is cleared");
    b.applied(7, 200, pushOnly, 3200);
    s = b.due(7, 200, on, 3300);
    check(s && s->takedownFlags() == false && s->pushBlocking() == std::nullopt, "takedowns allowed too: flags cleared, push left");
    b.applied(7, 200, on, 3300);
    check(!b.due(7, 200, on, 99999), "nothing to refresh while everything is allowed");
    check(!b.due(8, 300, on, 4000), "a replica the rules leave alone is never written");
    b.sweep(3300 + ReplicaBook::forgetMs + 1);
    check(b.size() == 0, "forgotten after forgetMs unseen");
}

void localGuard() {
    LocalGuard g;
    std::uint64_t clear = 0;
    check(g.next(0, true, 1000, &clear) == LocalGuard::Step::none, "no ped: nothing");
    check(g.next(11, false, 1000, &clear) == LocalGuard::Step::none, "pushes allowed: nothing");
    check(g.next(11, true, 1000, &clear) == LocalGuard::Step::set && g.holding(), "connected, push off: set");
    check(g.next(11, true, 1500, &clear) == LocalGuard::Step::none, "not again at once");
    check(g.next(11, true, 1000 + LocalGuard::refreshMs, &clear) == LocalGuard::Step::set, "refreshed");
    check(g.next(12, true, 2100, &clear) == LocalGuard::Step::set, "a new ped (creator body, respawn): set on it");
    check(g.next(12, false, 2200, &clear) == LocalGuard::Step::clear && clear == 12 && !g.holding(), "left: cleared on that ped");
    check(g.next(12, false, 2300, &clear) == LocalGuard::Step::none, "cleared once");
}

void paired() {
    PairReading r;
    r.distanceM = 1.f;
    check(!pairedWithMe(r), "a replica standing by is not paired");
    r.grappled = true;
    check(!pairedWithMe(r), "review fix 16: grappled within reach, grappler unknown: left alone (a positive match only)");
    r.grapplerKnown = true;
    r.grapplerIsMe = false;
    check(!pairedWithMe(r), "grappled by someone else (an NPC): left alone");
    r.grapplerIsMe = true;
    check(pairedWithMe(r), "grappled by the local player");
    PairReading far;
    far.stealthKilled = true;
    far.distanceM = 6.f;
    check(!pairedWithMe(far), "a stealth kill out of reach is not the local player's");
    far.distanceM = 1.2f;
    check(pairedWithMe(far), "a stealth takedown within reach");
    far.meInVehicle = true;
    check(!pairedWithMe(far), "review fix 16: never while the local player sits in a vehicle (the clear throws it out)");
    PairReading mine = r;
    mine.grapplerKnown = mine.grapplerIsMe = true;
    mine.meInVehicle = true;
    check(!pairedWithMe(mine), "not even a grapple the game names the player for, while in a vehicle");
    PairedGuard g;
    check(!g.reading(false, 1000), "nothing to break");
    check(g.reading(true, 1000) && !g.reading(true, 1100) && g.reading(true, 1000 + PairedGuard::cooldownMs), "at once, then spaced");
    check(g.breaks() == 2 && g.seen() == 3, "counted");
}

void struck() {
    StruckReactions s;
    check(s.pending(5) && !s.take(5, 1000, struckMelee, true, 1000), "the first reading is the baseline: an old punch is not replayed");
    check(!s.pending(5) && !s.take(5, 1000, struckMelee, true, 1100), "the same serial: nothing");
    check(s.take(6, 2000, struckMelee, true, 2050), "a new punch: flinch");
    check(!s.take(7, 2100, struckMelee, true, 2150), "within spacingMs: one flinch at a time");
    check(s.take(8, 2400, struckMelee, true, 2400), "after spacingMs: again");
    check(!s.take(9, 1000, struckMelee, true, 4000), "a late reading is not played");
    check(!s.take(10, 5000, struckFirearm, true, 5000), "only punches and kicks");
    check(!s.take(11, 6000, struckMelee, false, 6000), "not while dead");
}

#ifdef SIXM_TEST_LARP_CHANNEL
std::string event(const std::string &name, const std::string &data) {
    return R"({"t":"event","name":")" + name + R"(","script":false,"data":)" + data + "}";
}
void presentation() {
    using sixm::Presentation;
    using sixm::PresentationRecord;
    check(PresentationRecord::playersTakedowns == kTakedowns && PresentationRecord::playersPush == kPush, "the bits");
    Presentation p;
    p.setSession(7);
    const auto &r = p.record();
    check(p.apply(event("player.combat", R"({"regen":true,"pvp":true})"), 100), "combat rules");
    check(!(r.combatFlags & (PresentationRecord::playersTakedowns | PresentationRecord::playersPush)), "an older server allows neither");
    check(p.apply(event("player.combat", R"({"regen":true,"players_takedowns":true,"players_push":false})"), 110) &&
              (r.combatFlags & PresentationRecord::playersTakedowns) && !(r.combatFlags & PresentationRecord::playersPush),
          "the server's word");
    check(p.apply(event("player.combat", R"({"regen":true,"players_takedowns":false,"players_push":false})"), 120) &&
              !(r.combatFlags & PresentationRecord::playersTakedowns), "and taken back");
    const auto serial = r.struckSerial;
    check(p.apply(event("player.struck", R"({"kind":"melee","entity":4242})"), 200), "a punch");
    check(r.struckSerial == serial + 1 && r.struckKind == struckMelee && r.struckEntity == 4242 && r.struckStamp == 200, "recorded");
    check(p.apply(event("player.struck", R"({"kind":"melee","entity":0})"), 300) && r.struckEntity == 0 && r.struckSerial == serial + 2,
          "an attacker this player is not shown: no direction");
    check(!p.apply(event("player.struck", R"({"kind":"kiss"})"), 400) && r.struckSerial == serial + 2, "an unknown kind is refused");
}
#endif
}  // namespace

int main(int argc, char **argv) try {
    if (argc != 2) return 2;
    const std::map<std::string, void (*)()> suites = {
        {"rules", rules}, {"replica-book", replicaBook}, {"local-guard", localGuard}, {"paired", paired}, {"struck", struck},
#ifdef SIXM_TEST_LARP_CHANNEL
        {"presentation", presentation},
#endif
    };
    suites.at(argv[1])();
    std::cout << "passed " << argv[1] << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
