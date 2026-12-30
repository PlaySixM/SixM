// SixM Online crime and combat (feature/combat): the server's rules (server/combat_rules.hpp) and, with the Larp
// extension, the client's side of them (shared/presentation.hpp combat notices, adapters/larp/combat_observation.hpp).
#include "server/combat_rules.hpp"
#include "server/npc_rate.hpp"
#include "adapters/larp/player_shield.hpp"
#include "adapters/larp/melee_hits.hpp"
#include "adapters/larp/wallet_float.hpp"
#include "adapters/larp/wallet_mirror.hpp"
#include "adapters/larp/pocket_limit.hpp"
#include "adapters/larp/wallet_seed.hpp"
#include "adapters/larp/wallet_sync.hpp"
#include "adapters/larp/robbery_room.hpp"
#include "server/wallet_sync.hpp"
#ifdef SIXM_TEST_LARP_CHANNEL
#include "adapters/larp/wallet_observation.hpp"
#include "adapters/larp/combat_observation.hpp"
#include "adapters/larp/robbery_channel.hpp"
#include "shared/presentation.hpp"
#endif
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>

using namespace sixm;
using namespace sixm::combat;

namespace {
void check(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}
Pose at(float x, float y, float z = 0, float heading = 0) { return {x, y, heading, z}; }
Config enabled() {
    Config c;
    c.enabled = true;
    return c;
}
int levelOf(const std::vector<WantedChange> &changes, const std::string &s, int fallback = -1) {
    for (const auto &c : changes)
        if (c.session == s) return c.level;
    return fallback;
}
const WantedChange *changeOf(const std::vector<WantedChange> &changes, const std::string &s) {
    for (const auto &c : changes)
        if (c.session == s) return &c;
    return nullptr;
}

void wanted() {
    Config c = enabled();
    WantedBook book(&c);
    std::uint64_t t = 100000;
    auto later = [&] { return t += 1500; };  // past the rate limit
    // a commits a crime in car1; d sits in a's car 200 m away (a vehicle counts at any distance); b stands 10 m away
    // on foot; e is far; f is in another instance.
    book.observe("a", 2, later());
    auto ch = book.takeChanges();
    check(levelOf(ch, "a") == 2 && changeOf(ch, "a")->source == "own", "the reporter's own stars");
    std::vector<Participant> players{{"a", at(0, 0), "world", "car1"}, {"b", at(10, 0), "world", ""}, {"d", at(200, 0), "world", "car1"},
                                     {"e", at(500, 0), "world", ""}, {"f", at(5, 0), "apartment", "car1"}};
    book.share(players, t);
    ch = book.takeChanges();
    check(levelOf(ch, "d") == 2 && changeOf(ch, "d")->source == "shared" && changeOf(ch, "d")->origin == "a",
          "in the origin's vehicle: shared at the origin's level, at any distance");
    check(levelOf(ch, "b") == -1 && book.level("b") == 0, "close by on foot: not wanted");
    check(levelOf(ch, "e") == -1 && book.level("e") == 0, "far away: not wanted");
    check(levelOf(ch, "f") == -1 && book.level("f") == 0, "another instance: not wanted");
    book.share(players, t);
    check(book.takeChanges().empty(), "no repeat while nothing changed");
    // No chains: d's stars are shared, so b getting into d's car (not a's) stays clean.
    players[1].vehicle = "car2";
    players[2].vehicle = "car2";
    book.share(players, t);
    check(book.level("b") == 0, "shared stars do not spread further");
    // Leaving the car keeps the stars until the game loses the police or the origin clears.
    check(book.level("d") == 2, "a sharer who leaves the car stays wanted");
    players[2].vehicle = "car1";
    // The origin's game goes to 4: its crew follows.
    book.observe("a", 4, later());
    book.share(players, t);
    ch = book.takeChanges();
    check(levelOf(ch, "a") == 4 && levelOf(ch, "d") == 4, "a higher origin level reaches the crew");
    // d's game shows the stars, then loses the police while still in a's car: d is clear, and stays clear.
    book.observe("d", 4, later());
    book.observe("d", 0, later());
    book.share(players, t);
    ch = book.takeChanges();
    check(levelOf(ch, "d") == 0 && changeOf(ch, "d")->reason == "escaped" && book.level("d") == 0, "losing the police clears, next to the origin too");
    // The origin escapes; its next crime is shared with d again.
    book.observe("a", 0, later());
    ch = book.takeChanges();
    check(levelOf(ch, "a") == 0 && changeOf(ch, "a")->reason == "escaped", "the origin's own stars clear");
    book.observe("a", 3, later());
    book.share(players, t);
    ch = book.takeChanges();
    check(levelOf(ch, "d") == 3, "a new wanted episode is shared again");
    // The origin escapes: every star it shared clears together.
    book.observe("a", 0, later());
    ch = book.takeChanges();
    check(levelOf(ch, "d") == 0 && changeOf(ch, "d")->reason == "origin-cleared" && changeOf(ch, "d")->was == 3,
          "the crew's stars clear with the origin's");
    // An echo of shared stars is not a crime of one's own; a level above them is.
    book.observe("a", 3, later());
    book.share(players, t);
    (void)book.takeChanges();
    book.observe("d", 3, later());
    check(book.dispatchLevel("d")==0 && book.dispatchLevel("a")==3, "only the origin gets a crew patrol");
    check(book.own("d") == 0 && book.takeChanges().empty(), "the shared level echoed by the game is not d's own");
    book.observe("d", 5, later());
    check(book.own("d") == 5 && book.level("d") == 5, "a higher level is d's own crime");
    // Death and leaving clear; leaving origin clears its crew.
    book.clear("d", "death", t);
    ch = book.takeChanges();
    check(levelOf(ch, "d") == 0 && changeOf(ch, "d")->reason == "death", "death clears");
    book.share(players, later());
    (void)book.takeChanges();
    check(book.level("d") == 3, "back in the car: shared again");
    book.forget("a", t);
    ch = book.takeChanges();
    check(levelOf(ch, "d") == 0 && !changeOf(ch, "a"), "a leaving origin clears its crew and sends itself nothing");
    // Configuration: sharing off, vehicle sharing off, minimum level, drop.
    for (int variant = 0; variant < 2; ++variant) {
        Config off = enabled();
        (variant ? off.wantedShareVehicle : off.wantedShare) = false;
        WantedBook none(&off);
        none.observe("a", 3, t);
        none.share(players, t);
        check(none.level("d") == 0, "sharing off");
    }
    Config drop = enabled();
    drop.wantedShareDrop = 1;
    drop.wantedShareMinLevel = 2;
    WantedBook lower(&drop);
    lower.observe("a", 1, t);
    lower.share(players, t);
    check(lower.level("d") == 0, "below the minimum level nothing is shared");
    lower.observe("a", 3, t + 1500);
    lower.share(players, t + 1500);
    check(lower.level("d") == 2, "shared one star below the origin");
    // A dead origin shares nothing; a protected player is given nothing.
    WantedBook deadOrigin(&c);
    deadOrigin.observe("a", 3, t);
    auto deadPlayers = players;
    deadPlayers[0].alive = false;
    deadOrigin.share(deadPlayers, t);
    check(deadOrigin.level("d") == 0, "a dead origin shares nothing");
    WantedBook shield(&c);
    auto fresh = players;
    fresh[2].shielded = true;
    shield.observe("a", 3, t);
    shield.share(fresh, t);
    check(shield.level("d") == 0, "spawn protection: no shared stars");
    // Audit 0.2.40 S5: a client that did not declare combat support neither shares nor is given stars.
    for (int who : {0, 2}) {
        WantedBook old(&c);
        auto oldPlayers = players;
        oldPlayers[who].supported = false;
        old.observe("a", 3, t);
        old.share(oldPlayers, t);
        check(old.level("d") == 0, "S5: shared stars only between clients that take part");
    }
}

// Audit 0.2.40 B2: a wanted player must not be able to push stars onto strangers. Sharing is with the occupants of
// the wanted player's vehicle only; a player who never committed a crime can always lose shared stars, and stays
// clear; wanted changes are rate limited per player.
void wantedGrief() {
    Config c = enabled();  // the defaults
    WantedBook book(&c);
    std::uint64_t t = 50000;
    auto later = [&] { return t += 1500; };  // past the rate limit
    // The griefer stands 10 m from a stranger at the spawn: the stranger is not made wanted.
    std::vector<Participant> spawn{{"griefer", at(0, 0), "world", ""}, {"stranger", at(10, 0), "world", ""}};
    book.observe("griefer", 1, later());
    book.share(spawn, t);
    (void)book.takeChanges();
    check(book.level("stranger") == 0, "B2: a player close by does not share a wanted player's stars");
    // In the griefer's car the stranger does share them, but losing the police clears them for good, even while the
    // griefer stays in the car.
    std::vector<Participant> car{{"griefer", at(0, 0), "world", "car1"}, {"stranger", at(1, 0), "world", "car1"}};
    book.share(car, t);
    check(book.level("stranger") == 1, "B2: an occupant of the wanted player's vehicle shares the stars");
    book.observe("stranger", 1, later());  // its game shows them
    book.observe("stranger", 0, later());
    book.share(car, t);
    book.share(car, later());
    auto ch = book.takeChanges();
    check(book.level("stranger") == 0 && levelOf(ch, "stranger") == 0, "B2: a stranger who loses the police stays clear next to the origin");
    // A new crime of the origin's own does not pull the stranger back in either; once the origin's wanted episode
    // ends, the next one may be shared again.
    book.observe("griefer", 3, later());
    book.share(car, t);
    check(book.level("stranger") == 0, "B2: a stranger who escaped stays clear while the origin stays wanted");
    book.observe("griefer", 0, later());
    book.observe("griefer", 2, later());
    book.share(car, t);
    check(book.level("stranger") == 2, "B2: a new wanted episode of the origin is shared again");
}

// Audit 0.2.40 B2: a modified client toggling its wanted level floods every occupant with changes; at most one
// change per second goes through, and the latest report is applied once the second has passed.
void wantedRate() {
    Config c = enabled();
    WantedBook book(&c);
    std::vector<Participant> car{{"a", at(0, 0), "world", "car1"}, {"b", at(1, 0), "world", "car1"}};
    std::uint64_t t = 10000;
    book.observe("a", 5, t);
    book.share(car, t);
    int changesForB = 0;
    for (auto &x : book.takeChanges()) changesForB += x.session == "b";
    for (int i = 0; i < 20; ++i) {  // 5, 0, 5, 0 ... ten times a second for two seconds
        t += 100;
        book.observe("a", i % 2 ? 5 : 0, t);
        book.share(car, t);
        for (auto &x : book.takeChanges()) changesForB += x.session == "b";
    }
    check(changesForB <= 6, "B2: wanted toggling is rate limited (at most one change a second per player)");
    // A report within the second is not lost: it waits, and the server ends where the game is.
    WantedBook once(&c);
    once.observe("a", 5, 1000);
    once.observe("a", 0, 1100);
    once.share(car, 1100);
    check(once.level("a") == 5, "B2: a report within the second waits");
    once.share(car, 2000);
    check(once.level("a") == 0 && once.level("b") == 0, "B2: the waiting report is applied after the second");
}

// Audit 0.2.40 S2: after the server clears a crew, a report the sharer's game sent before it applied the clear (the
// five-second repeat, or the moment before its game drops the stars) must not make the sharer an origin and give the
// stars back to the player who just lost the police.
void wantedLate() {
    Config c = enabled();
    WantedBook book(&c);
    std::vector<Participant> car{{"a", at(0, 0), "world", "car1"}, {"s", at(1, 0), "world", "car1"}};
    const std::uint64_t t = 10000;
    book.observe("a", 2, t);
    book.share(car, t);
    book.observe("s", 2, t + 500);  // s's game shows the shared stars
    (void)book.takeChanges();
    book.observe("a", 0, t + 1500);  // a loses the police: the crew clears
    auto ch = book.takeChanges();
    check(levelOf(ch, "s") == 0 && changeOf(ch, "s")->reason == "origin-cleared", "S2: the sharer clears with its origin");
    book.observe("s", 2, t + 2000);  // late: sent before s's game applied the clear
    book.share(car, t + 2000);
    ch = book.takeChanges();
    check(book.own("s") == 0 && book.level("s") == 0, "S2: a late report at the cleared level is not a crime of the sharer's own");
    check(book.level("a") == 0 && levelOf(ch, "a") == -1, "S2: the player who lost the police does not get the stars back");
    // More stars than were cleared are a new crime of its own.
    book.observe("s", 3, t + 2500);
    check(book.own("s") == 3, "S2: a level above the cleared one is the sharer's own crime");

    // Once its game shows the clear (it reports 0), or after a few seconds, a report is believed again.
    WantedBook acked(&c);
    acked.observe("a", 2, t);
    acked.share(car, t);
    acked.observe("a", 0, t + 1500);
    acked.observe("s", 0, t + 1700);  // s's game applied the clear
    acked.observe("s", 2, t + 1900);
    check(acked.own("s") == 2, "S2: after the game showed the clear, its report is a crime of its own");
    WantedBook timed(&c);
    timed.observe("a", 2, t);
    timed.share(car, t);
    timed.observe("a", 0, t + 1500);
    timed.observe("s", 2, t + 1500 + 3100);
    check(timed.own("s") == 2, "S2: the window after a clear ends");

    // The other way round: just after the server gives a passenger stars, a 0 its game reported before it showed
    // them is not an escape; once it showed them, a 0 is.
    WantedBook given(&c);
    given.observe("a", 2, t);
    given.share(car, t);
    given.observe("s", 0, t + 200);
    check(given.level("s") == 2, "S2: a report from before the shared stars arrived is not an escape");
    given.observe("s", 2, t + 600);
    given.observe("s", 0, t + 900);
    check(given.level("s") == 0, "S2: after its game showed the stars, losing them is an escape");
}

// A resource's raise (online.robberies's alarm, msix.combat.raise_wanted): a shared level with a label for an origin,
// never lowering, lost like any shared level, and never spreading through a car (only own stars spread).
void wantedRaise() {
    Config c = enabled();
    WantedBook book(&c);
    const std::uint64_t t = 10000;
    check(book.raise("r", 3, "a bank robbery crew", t), "raised");
    check(book.dispatchLevel("r")==3, "server alarm dispatches even without local stars");
    auto shooting=book;
    check(shooting.raise("h",1,"witnessed shooting",t) && shooting.dispatchLevel("h")==1,
          "a witnessed shooting summons the first shared patrol");
    shooting.observe("h",1,t+1000);
    check(shooting.dispatchLevel("h")==1,"the game's echo preserves the patrol");
    shooting.clear("h","arrested",t+2000);
    check(shooting.dispatchLevel("h")==0,"arrest ends the response");
    auto ch = book.takeChanges();
    check(levelOf(ch, "r") == 3 && changeOf(ch, "r")->source == "shared" && changeOf(ch, "r")->origin == "@a bank robbery crew",
          "a raise is a shared level whose origin is its label");
    check(book.raise("r", 2, "x", t + 100) && book.level("r") == 3 && book.takeChanges().empty(), "a raise never lowers");
    book.observe("r", 0, t + 200);
    check(book.level("r") == 3, "a 0 from before the game showed the stars is not an escape");
    book.observe("r", 3, t + 600);
    check(book.own("r") == 0, "the game showing the raised stars is not a crime of its own");
    std::vector<Participant> car{{"r", at(0, 0), "world", "car1"}, {"p", at(1, 0), "world", "car1"}};
    book.share(car, t + 700);
    check(book.level("p") == 0, "raised stars do not spread to passengers");
    book.observe("r", 0, t + 2000);
    ch = book.takeChanges();
    check(book.level("r") == 0 && levelOf(ch, "r") == 0 && changeOf(ch, "r")->reason == "escaped", "losing the police ends a raise");
    WantedBook own(&c);
    own.observe("o", 4, t);
    check(own.raise("o", 3, "x", t + 100) && own.level("o") == 4, "a player already wanted higher keeps their level");
}

// Audit 0.2.40 S3: ranged hits need the attacker to face the victim (on foot), a victim takes at most so much player
// damage a second from everyone together, and melee reaches about 2.5 m.
void hitValidation() {
    Config c = enabled();
    HitBudget budget;
    Body a{"1", "ca", "world", at(0, 0, 0, 0), 0, true, 0};  // heading 0 faces +Y
    Body front{"2", "cb", "world", at(0, 20), 0, true, 0};
    Body behind{"2", "cb", "world", at(0, -20), 0, true, 0};
    auto unseen = a;
    unseen.inOpponentView = false;
    for (const auto kind : {HitKind::firearm, HitKind::melee})
        check(judgeHit(c, unseen, front, kind, 0, 1, budget, 1000).reason == "attacker-out-of-view",
              "one-way replication must not deal damage");
    check(judgeHit(c, a, front, HitKind::firearm, 0, 1, budget, 1000).ok, "S3: a shot at a player in front");
    check(judgeHit(c, a, behind, HitKind::firearm, 0, 1, budget, 2000).reason == "facing-away", "S3: no shot at a player behind the attacker");
    // Per victim: two attackers with full budgets together deal at most the victim's cap in a second.
    HitBudget shared;
    Body x{"3", "cx", "world", at(5, 0), 0, true, 0}, y{"4", "cy", "world", at(-5, 0), 0, true, 0};
    Body v{"5", "cv", "world", at(0, 0), 0, true, 0};
    x.pose.heading = 270;  // faces -X, towards v
    y.pose.heading = 90;
    int damage = 0;
    for (int i = 0; i < 2; ++i) {
        damage += judgeHit(c, x, v, HitKind::firearm, 0, 8, shared, 5000 + i).damage;
        damage += judgeHit(c, y, v, HitKind::firearm, 0, 8, shared, 5000 + i).damage;
    }
    check(damage <= 100, "S3: one victim takes at most 100 player damage a second");
    // Melee: 2.5 m when standing.
    HitBudget swings;
    Body near{"2", "cb", "world", at(0, 2.3f), 0, true, 0};
    Body reach{"2", "cb", "world", at(0, 4.5f), 0, true, 0};
    check(judgeHit(c, a, near, HitKind::melee, 0, 1, swings, 20000).ok, "S3: melee at 2.3 m");
    check(judgeHit(c, a, reach, HitKind::melee, 0, 1, swings, 30000).reason == "out-of-range", "S3: no melee at 4.5 m");
    Body runner = reach;
    runner.speedMps = 6;  // both running: at most 1 m more
    runner.pose = at(0, 3.4f);
    check(judgeHit(c, a, runner, HitKind::melee, 0, 1, swings, 40000).ok, "S3: a little more reach between moving players");
    runner.pose = at(0, 3.7f);
    check(judgeHit(c, a, runner, HitKind::melee, 0, 1, swings, 50000).reason == "out-of-range", "S3: but no more than 1 m");
    // A drive-by may shoot behind; a facing check of 180 degrees is off.
    HitBudget other;
    Body driver = a;
    driver.inVehicle = true;
    check(judgeHit(c, driver, behind, HitKind::firearm, 0, 1, other, 60000).ok, "S3: from a vehicle, any direction");
    Config any = c;
    any.firearmConeDeg = 180;
    check(judgeHit(any, a, behind, HitKind::firearm, 0, 1, other, 61000).ok, "S3: firearm_cone_deg 180 turns the facing check off");
    // A weapon that deals more than the cap lands once per refill.
    Config heavy = c;
    heavy.weaponDamage[0xABCDu] = 150;
    HitBudget big;
    check(judgeHit(heavy, a, front, HitKind::firearm, 0xABCDu, 3, big, 70000).hits == 1, "S3: a heavy weapon: one hit");
    check(judgeHit(heavy, a, front, HitKind::firearm, 0xABCDu, 1, big, 70500).reason == "victim-capped", "S3: then the victim's cap");
}

void hits() {
    Config c = enabled();
    c.victimDamagePerSecond = 0;  // covered by hit-validation
    HitBudget budget;
    Body a{"1", "ca", "world", at(0, 0), 0, true, 0};
    Body b{"2", "cb", "world", at(20, 0), 0, true, 0};
    auto v = judgeHit(c, a, b, HitKind::firearm, 0, 3, budget, 1000);
    check(v.ok && v.hits == 3 && v.damage == 3 * c.firearmDamage, "a firearm hit in range: the server's damage");
    c.weaponDamage[0x1234ABCDu] = 35;
    v = judgeHit(c, a, b, HitKind::firearm, 0x1234ABCDu, 1, budget, 1000);
    check(v.ok && v.damage == 35, "a configured weapon's damage");
    check(!judgeHit(c, a, b, HitKind::firearm, 0, 9, budget, 1000).ok, "more hits than a report may carry");
    check(judgeHit(c, a, a, HitKind::firearm, 0, 1, budget, 1000).reason == "self", "not oneself");
    Body far = b;
    far.pose = at(200, 0);
    check(judgeHit(c, a, far, HitKind::firearm, 0, 1, budget, 1000).reason == "out-of-range", "beyond the weapon's reach");
    far.speedMps = 100;  // a moving target is allowed the latency of its speed
    check(judgeHit(c, a, far, HitKind::firearm, 0, 1, budget, 1000).ok, "latency allowance for speed");
    Body dead = b;
    dead.alive = false;
    check(judgeHit(c, a, dead, HitKind::firearm, 0, 1, budget, 1000).reason == "victim-dead", "not a dead victim");
    Body deadA = a;
    deadA.alive = false;
    check(judgeHit(c, deadA, b, HitKind::firearm, 0, 1, budget, 1000).reason == "attacker-dead", "not from a dead attacker");
    Body other = b;
    other.instance = "apartment-1";
    check(judgeHit(c, a, other, HitKind::firearm, 0, 1, budget, 1000).reason == "other-instance", "not across instances");
    Body shielded = b;
    shielded.protectedUntil = 6000;
    check(judgeHit(c, a, shielded, HitKind::firearm, 0, 1, budget, 1000).reason == "victim-protected", "spawn protection");
    Body fresh = a;
    fresh.protectedUntil = 6000;
    v = judgeHit(c, fresh, b, HitKind::firearm, 0, 1, budget, 1000);
    check(v.ok && v.endAttackerProtection, "attacking ends one's own protection");
    Config off = c;
    off.pvp = false;
    check(judgeHit(off, a, b, HitKind::firearm, 0, 1, budget, 1000).reason == "pvp-off", "pvp off");
    // Audit 0.2.40 S5: only between clients that declared combat support.
    Body old = b;
    old.supported = false;
    check(judgeHit(c, a, old, HitKind::firearm, 0, 1, budget, 1000).reason == "victim-unsupported", "S5: an old client is not hit");
    check(judgeHit(c, old, a, HitKind::firearm, 0, 1, budget, 1000).reason == "attacker-unsupported", "S5: nor does it hit");
    // The budget: 12 hits a second; a burst beyond it is cut, then refills.
    HitBudget fresh2;
    int total = 0;
    for (int i = 0; i < 5; ++i) total += judgeHit(c, a, b, HitKind::firearm, 0, 8, fresh2, 5000).hits;
    check(total == c.hitsPerSecond, "the per-second hit budget");
    check(judgeHit(c, a, b, HitKind::firearm, 0, 1, fresh2, 5000).reason == "too-fast", "an empty budget refuses");
    check(judgeHit(c, a, b, HitKind::firearm, 0, 8, fresh2, 5500).hits == 6, "half a second refills half");
    // Melee: reach, cone, one hit per swing and a recovery.
    HitBudget swings;
    Body nearFront{"2", "cb", "world", at(0, 1.5f), 0, true, 0};   // heading 0 faces +Y
    Body nearBehind{"2", "cb", "world", at(0, -2.2f), 0, true, 0};  // beyond meleeFacingFreeM: the facing check applies
    v = judgeHit(c, a, nearFront, HitKind::melee, 0, 5, swings, 10000);
    check(v.ok && v.hits == 1 && v.damage == c.meleeDamage, "one swing, one melee hit");
    check(judgeHit(c, a, nearFront, HitKind::melee, 0, 1, swings, 10300).reason == "too-fast", "melee recovery");
    check(judgeHit(c, a, nearFront, HitKind::melee, 0, 1, swings, 10800).ok, "after recovery");
    check(judgeHit(c, a, nearBehind, HitKind::melee, 0, 1, swings, 12000).reason == "behind", "melee cone");
    check(judgeHit(c, a, b, HitKind::melee, 0, 1, swings, 13000).reason == "out-of-range", "melee reach");
}

// Fix 0.2.40 (punches between players must work): the facing and hit checks of S3 do not refuse a normal punch.
void meleeRules() {
    Config c = enabled();
    c.victimDamagePerSecond = 0;
    auto swing = [&](Body attacker, Pose victimAt, std::uint64_t now) {
        HitBudget fresh;
        Body victim{"2", "cb", "world", victimAt, 0, true, 0};
        return judgeHit(c, attacker, victim, HitKind::melee, 0, 1, fresh, now);
    };
    Body a{"1", "ca", "world", at(0, 0, 0, 0), 0, true, 0};  // heading 0 faces +Y
    check(swing(a, at(0, 1.0f), 1000).ok, "a punch at 1 m in front");
    check(swing(a, at(0, 2.4f), 1000).ok, "a punch at 2.4 m in front (the 2.5 m reach)");
    check(swing(a, at(0, 2.6f), 1000).reason == "out-of-range", "not at 2.6 m when both stand still");
    // The server's heading lags the lock-on turn: anywhere in the front half counts.
    check(swing(a, at(2.0f, 0.2f), 1000).ok, "a punch at a player 84 degrees to the side");
    check(swing(a, at(-2.0f, 0.2f), 1000).ok, "the same on the other side");
    // At arm's length the positions' lag decides the direction: no facing check at 1.5 m or less.
    check(swing(a, at(0, -1.4f), 1000).ok, "a punch at 1.4 m whose server direction is behind (positions a moment old)");
    check(swing(a, at(0, -2.2f), 1000).reason == "behind", "but not at a player 2.2 m behind");
    // Melee never uses the firearm cone.
    Config narrow = c;
    narrow.firearmConeDeg = 10;
    {
        HitBudget fresh;
        Body victim{"2", "cb", "world", at(1.6f, 1.2f), 0, true, 0};  // 53 degrees to the side
        check(judgeHit(narrow, a, victim, HitKind::melee, 0, 1, fresh, 1000).ok, "the firearm cone does not apply to melee");
        check(judgeHit(narrow, a, Body{"3", "cc", "world", at(16.f, 12.f), 0, true, 0}, HitKind::firearm, 0, 1, fresh, 1000).reason ==
                  "facing-away",
              "while it still applies to a shot");
    }
    // Two players fighting while moving get a little more reach (both speeds x latency, at most 1 m).
    Body mover = a;
    mover.speedMps = 3;
    check(swing(mover, at(0, 3.2f), 1000).ok, "moving: 3.2 m");
    // A combo: one hit per swing, at most one swing per melee_recovery_ms (700 ms), every swing after that counts.
    HitBudget combo;
    Body victim{"2", "cb", "world", at(0, 1.0f), 0, true, 0};
    int landed = 0;
    for (std::uint64_t t = 10000; t < 13000; t += 750) landed += judgeHit(c, a, victim, HitKind::melee, 0, 1, combo, t).ok;
    check(landed == 4, "four punches 750 ms apart all land");
    check(judgeHit(c, a, victim, HitKind::melee, 0, 1, combo, 12400).reason == "too-fast", "one 150 ms after the last is one swing too many");
    // The cone and the facing-free distance are configurable (melee_cone_deg, melee_facing_free_m).
    Config strict = c;
    strict.meleeConeDeg = 30;
    strict.meleeFacingFreeM = 0;
    HitBudget s;
    check(judgeHit(strict, a, Body{"2", "cb", "world", at(2.0f, 0.2f), 0, true, 0}, HitKind::melee, 0, 1, s, 1000).reason == "behind",
          "a 30 degree cone refuses a punch to the side");
    // 0.2.41 lag compensation: the attacker punched the victim it was shown, the victim's position of a moment ago.
    {
        PoseHistory h;
        for (std::uint64_t t = 20000; t <= 21000; t += 25) h.record("2", at(0, 1.0f + float(t - 20000) * .006f), t);  // runs off at 6 m/s
        const Pose now = at(0, 7.0f);
        const Pose rewound = h.closest("2", now, a.pose, c.rewindMs, 21000);
        check(c.rewindMs == 500 && std::abs(rewound.y - 4.0f) < .31f, "the closest position within 500 ms (sampled every 50 ms)");
        check(swing(a, now, 21000).reason == "out-of-range", "the victim's current position is out of reach");
        PoseHistory near;
        for (std::uint64_t t = 20000; t <= 21000; t += 50) near.record("2", at(0, 1.0f + float(t - 20000) * .002f), t);  // 2 m/s
        check(swing(a, at(0, 3.0f), 21000).reason == "out-of-range" && swing(a, near.closest("2", at(0, 3.0f), a.pose, c.rewindMs, 21000), 21000).ok,
              "a punch thrown at where it was shown 500 ms ago lands");
        check(near.closest("2", at(0, 5.0f), a.pose, 0, 21000).y == 5.0f, "rewind_ms 0: the current position only");
        check(near.closest("2", at(0, 5.0f), a.pose, c.rewindMs, 23000).y == 5.0f, "a history older than the window is not used");
        near.forget("2");
        check(near.closest("2", at(0, 5.0f), a.pose, c.rewindMs, 21000).y == 5.0f, "a player who left has no history");
    }
}

// 2026-12-15: after a teleport the player is protected and healed (server side).
void teleport() {
    Config c = enabled();
    TeleportGuard g;
    check(!g.moved("a", at(0, 0), 0, c.teleportDetectM, 1000), "the first position is no jump");
    check(!g.moved("a", at(1.5f, 0), 6, c.teleportDetectM, 1250), "walking");
    check(!g.moved("a", at(16.5f, 0), 60, c.teleportDetectM, 1500), "a fast car covers 15 m in a quarter second");
    check(g.moved("a", at(400, 0), 0, c.teleportDetectM, 1750), "400 m in a quarter second on foot: a teleport");
    check(!g.moved("a", at(400, 10), 0, c.teleportDetectM, 2000), "the next position counts from the new place");
    check(!g.moved("a", at(440, 10), 0, c.teleportDetectM, 2250), "40 m: under the 50 m threshold");
    g.lost("a");  // loading screen
    check(!g.moved("a", at(-3000, 0), 0, c.teleportDetectM, 9000), "after leaving the world, the next position starts afresh");
    check(!g.moved("a", at(-3000, 45), 0, c.teleportDetectM, 13000), "under the threshold whatever the gap");
    {
        // 0.2.43 r3 review: a Wi-Fi blip while driving at 40 m/s. The marker holds and reads 0 m/s while no sample comes;
        // the next sample, 1 s later, is 50+ m on. Judged by the time between samples: no teleport.
        using S = TeleportGuard::Sample;
        TeleportGuard d;
        check(!d.moved("car", at(0, 0), 40, c.teleportDetectM, 1000, S{990, 50990}), "driving");
        check(!d.moved("car", at(10, 0), 40, c.teleportDetectM, 1250, S{1240, 51240}), "10 m in a quarter second");
        check(!d.moved("car", at(10, 0), 0, c.teleportDetectM, 1500, S{1240, 51240}), "no new sample: nothing judged");
        check(!d.moved("car", at(10, 0), 0, c.teleportDetectM, 1750, S{1240, 51240}), "still none");
        check(!d.moved("car", at(10, 0), 0, c.teleportDetectM, 2000, S{1240, 51240}), "still none (a second gone)");
        check(!d.moved("car", at(70, 0), 40, c.teleportDetectM, 2250, S{2245, 52245}), "60 m after a 1 s gap at 40 m/s: no teleport");
        check(!d.moved("car", at(80, 0), 40, c.teleportDetectM, 2500, S{2495, 52495}), "and on");
        // The old rule (time between passes, the speed of the last pass) took the same drive for a teleport.
        TeleportGuard old;
        check(!old.moved("car", at(10, 0), 40, c.teleportDetectM, 1250), "the old rule: driving");
        check(!old.moved("car", at(10, 0), 0, c.teleportDetectM, 2000), "the old rule: held at 0 m/s");
        check(old.moved("car", at(70, 0), 40, c.teleportDetectM, 2250), "the old rule: the false teleport the review found");
        // A late sample before the gap (it arrived bunched) does not shorten the gap: its client time counts.
        TeleportGuard late;
        check(!late.moved("car", at(0, 0), 40, c.teleportDetectM, 1000, S{1000, 50000}), "driving");
        check(!late.moved("car", at(5, 0), 40, c.teleportDetectM, 2000, S{1990, 50100}), "a sample taken long ago, arrived late");
        check(!late.moved("car", at(70, 0), 40, c.teleportDetectM, 2250, S{2240, 51600}), "1.5 s of game time between them: no teleport");
        // A real teleport is still one: on foot, or from a standing car, far beyond any speed.
        check(d.moved("car", at(900, 0), 0, c.teleportDetectM, 2750, S{2745, 52745}), "820 m in a quarter second at 40 m/s: a teleport");
        TeleportGuard foot;
        check(!foot.moved("p", at(0, 0), 1.5f, c.teleportDetectM, 1000, S{1000, 1000}), "standing");
        check(!foot.moved("p", at(0, 0), 0, c.teleportDetectM, 31000, S{1000, 1000}), "30 s with no sample (standing still)");
        check(foot.moved("p", at(400, 0), 0, c.teleportDetectM, 31250, S{31240, 31240}), "then 400 m at once: a teleport");
        check(foot.moved("p", at(0, 0), std::numeric_limits<float>::quiet_NaN(), c.teleportDetectM, 31500, S{31490, 31490}),
              "a NaN speed counts as standing (no allowance from it)");
        // A passenger: its marker rides its car (World::pin) with no sample of its own for minutes.
        TeleportGuard ride;
        check(!ride.moved("r", at(0, 0), 1, c.teleportDetectM, 1000, S{1000, 1000}), "gets in");
        bool calm = true;
        for (int i = 1; i <= 240; ++i)  // a minute at 30 m/s: 7.5 m a pass, the same sample throughout
            calm = calm && !ride.moved("r", at(7.5f * float(i), 0), 30, c.teleportDetectM, 1000 + std::uint64_t(i) * 250, S{1000, 1000});
        check(calm, "riding a minute without a sample of its own: no teleport");
        check(!ride.moved("r", at(1802, 2), 1, c.teleportDetectM, 61250, S{61240, 61240}), "gets out: its own sample again, no teleport");
        check(ride.moved("r", at(2400, 2), 0, c.teleportDetectM, 61500, S{61240, 61240}),
              "moved 600 m in a pass with no sample (a server relocation of the marker): a teleport");
    }
    // Protection: from now for the configured time, extended by a later teleport, ended by attacking.
    check(!g.active("a", 1000) && g.until("a") == 0, "not protected before");
    g.begin("a", c.teleportProtectionMs, 20000);
    check(g.active("a", 34999) && !g.active("a", 35000), "15 s of protection");
    g.begin("a", c.teleportProtectionMs, 30000);
    check(g.until("a") == 45000, "a later teleport extends it");
    g.begin("a", c.teleportProtectionMs, 25000);
    check(g.until("a") == 45000, "an earlier one never shortens it");
    g.end("a");
    check(!g.active("a", 30001), "attacking ends it");
    g.begin("b", 0, 1000);
    check(g.until("b") == 0, "teleport_protection_s 0: off");
    // It protects against player hits like spawn protection (the server feeds both into Body::protectedUntil).
    HitBudget budget;
    Body attacker{"1", "ca", "world", at(0, 0, 0, 0), 0, true, 0};
    Body victim{"2", "cb", "world", at(0, 10), 0, true, 0};
    g.begin("2", c.teleportProtectionMs, 50000);
    victim.protectedUntil = g.until("2");
    check(judgeHit(c, attacker, victim, HitKind::firearm, 0, 1, budget, 60000).reason == "victim-protected", "a teleported player cannot be hit");
    check(judgeHit(c, attacker, victim, HitKind::firearm, 0, 1, budget, 65001).ok, "15 s later it can");
    // Full health unless another player hit it lately.
    check(teleportHeals(c, 0, 100000), "never hit: healed");
    check(!teleportHeals(c, 90000, 100000), "hit 10 s ago: no heal (a teleport is no way out of a fight)");
    check(teleportHeals(c, 60000, 100000), "hit 40 s ago: healed");
    Config noLock = c;
    noLock.teleportHealLockMs = 0;
    check(teleportHeals(noLock, 99999, 100000), "teleport_heal_lock_s 0: always healed");
    g.forget("2");
    check(g.until("2") == 0, "leaving forgets it");
}

// Audit 0.2.40 S4: spawn protection counts from when the player is back in the world. With runtime admission the
// death screen and placement come first; the 5 s used to run out before the player was there.
void spawnProtection() {
    SpawnShield shield;
    shield.respawned("b", 5000, true, 1000);  // the server's respawn decision
    check(shield.until("b") > 30000 && shield.awaiting("b"), "S4: protected while it is not back yet");
    shield.admitted("b", 5000, 21000);  // back in the world 20 s later
    check(shield.until("b") == 26000 && !shield.awaiting("b"), "S4: five seconds from the admission");
    shield.admitted("b", 5000, 24000);  // another admission (a pause, a loading screen) does not extend it
    check(shield.until("b") == 26000, "S4: only the admission after a respawn counts");
    shield.end("b");
    check(shield.until("b") == 0, "S4: attacking ends it");
    shield.respawned("c", 5000, false, 1000);  // no runtime admission: back at once
    check(shield.until("c") == 6000, "S4: without admission it starts at the respawn");
    shield.respawned("d", 5000, true, 1000);
    check(shield.until("d") == 1000 + 5000 + SpawnShield::admissionWaitMs, "S4: an admission that never comes ends it anyway");
    shield.respawned("e", 0, true, 1000);
    check(shield.until("e") == 0, "S4: no protection configured");
}

void regen() {
    Config c = enabled();
    check(regenAmount(c, 30, 100, 1000, 5000) == 0, "no regeneration soon after damage");
    check(regenAmount(c, 30, 100, 1000, 9000) == 2, "regeneration after the delay");
    check(regenAmount(c, 49, 100, 0, 9000) == 1, "up to the cap only");
    check(regenAmount(c, 50, 100, 0, 9000) == 0, "none at the cap");
    check(regenAmount(c, 0, 100, 0, 9000) == 0, "none for the dead");
    Config off = c;
    off.regen = false;
    check(regenAmount(off, 30, 100, 0, 9000) == 0, "off");
    Config full = c;
    full.regenCapPercent = 100;
    check(regenAmount(full, 99, 100, 0, 9000) == 1, "a full cap");
}

void respawn() {
    Config c = enabled();
    check(!respawnTarget(c, at(0, 0), std::nullopt), "no points and no home: the ordinary spawn");
    c.respawnPoints = {{"hospital.north", at(0, 1000)}, {"hospital.south", at(0, -1000)}};
    auto t = respawnTarget(c, at(10, -700), std::nullopt);
    check(t && t->y == -1000, "the nearest hospital to the death");
    t = respawnTarget(c, at(10, -700), at(0, -650));
    check(t && t->y == -650, "a nearer home wins");
    c.respawnHomeFirst = true;  // SixM Online (2026-12-15): back at the house wherever the death was
    t = respawnTarget(c, at(0, 900), at(0, -650));
    check(t && t->y == -650, "home first: the home even when a hospital is nearer");
    check(respawnTarget(c, at(0, 900), std::nullopt)->y == 1000, "home first without a home: the nearest point");
    c.respawnHomeFirst = false;
    c.respawnAtHome = false;
    t = respawnTarget(c, at(10, -700), at(0, -650));
    check(t && t->y == -1000, "home not used when switched off");
    t = respawnTarget(c, std::nullopt, std::nullopt);
    check(t && t->y == 1000, "unknown death place: the first point");
}

void items() {
    Config c = enabled();
    c.items = {{"snack", 25, 0, 2, 3000}, {"armour", 0, 50, 1, 0}};
    c.itemCombatLockMs = 5000;
    ItemBook book;
    check(book.use(c, "c1", "cake", 0, 1000).reason == "unknown-item", "unknown item");
    auto u = book.use(c, "c1", "snack", 0, 1000);
    check(u.ok && u.item->health == 25 && u.left == 1, "first snack");
    check(book.use(c, "c1", "snack", 0, 2000).reason == "cooldown", "snack cooldown");
    check(book.use(c, "c1", "snack", 0, 4000).ok, "second snack");
    check(book.use(c, "c1", "snack", 0, 9000).reason == "none-left", "stock per life");
    check(book.use(c, "c1", "armour", 8000, 9000).reason == "in-combat", "no item right after taking damage");
    check(book.use(c, "c1", "armour", 1000, 9000).ok, "armour after the lock");
    book.refund("c1", "armour");
    check(book.left(c, "c1", "armour") == 1, "a refused use is given back");
    book.restock("c1");
    check(book.left(c, "c1", "snack") == 2 && book.use(c, "c1", "snack", 0, 20000).ok, "a respawn restocks");
    check(validItemName("med-kit_2") && !validItemName("Med Kit") && !validItemName(""), "item names");
}

// The game module's side of god mode and teleport protection (adapters/larp/player_shield.hpp).
void playerShield() {
    using sixm::larp::PlayerShield;
    using W = PlayerShield::Write;
    PlayerShield s;
    // Nobody is invincible by default: the first decision of a character interval says so to the game, once.
    check(s.decide(false, 1, 1000) == W::off, "a new interval: the game is told the player can be damaged");
    check(s.decide(false, 1, 1100) == W::none, "once");
    check(s.decide(false, 2, 1200) == W::off, "and again for the next interval (a respawn, a new ped)");
    check(!s.protectedAt(1200, 0), "no protection without a teleport");
    // God Mode (the F8 toggle): on, re-applied every 250 ms, off once when it ends.
    check(s.decide(true, 2, 2000) == W::on && s.on(), "God Mode on");
    check(s.decide(true, 2, 2100) == W::none, "not every frame");
    check(s.decide(true, 2, 2250) == W::on, "again after 250 ms (the game's scripts reset it)");
    check(s.decide(false, 2, 2300) == W::off && !s.on(), "God Mode off");
    // A placement SixM makes protects for 15 s after its last step.
    s.protect(10000);
    s.protect(12000);  // still placing (a far placement calls it every step)
    check(s.protectedAt(26999, 0) && !s.protectedAt(27000, 0), "15 s from the end of the placement");
    check(s.decide(s.protectedAt(13000, 0), 2, 13000) == W::on, "invincible while protected");
    check(s.decide(s.protectedAt(27000, 0), 2, 27000) == W::off, "damageable again after");
    // The server's word (player.protected) protects too; ended early when the player attacks (server sends 0).
    check(s.protectedAt(30000, 40000) && !s.protectedAt(30000, 0) && !s.protectedAt(40000, 40000), "the server's protectedUntil");
    // A jump of the player's position on foot is a teleport (a menu teleport, the game's own respawn).
    PlayerShield j;
    check(!j.sample(1000, 5, 0, 0, 0, false), "the first sample");
    check(!j.sample(1050, 5, 0.4f, 0, 0, false), "walking");
    check(!j.sample(1100, 5, 2.4f, 0, -2.5f, false), "falling");
    check(j.sample(1150, 5, 900, 300, 20, false) && j.protectedAt(1150, 0) && j.protectedAt(16149, 0), "900 m in 50 ms: protected 15 s");
    check(!j.sample(1200, 5, 960, 300, 20, true), "in a vehicle never (a jet; a race respawn protects itself)");
    check(!j.sample(1250, 6, -500, 0, 0, false), "a new interval starts afresh");
    check(!j.sample(4000, 6, 0, 0, 0, false), "nor after a long gap (a pause, loading)");
    // Leaving SixM: off once if SixM had the player invincible; nothing otherwise.
    PlayerShield r;
    check(!r.release(), "nothing to release");
    r.decide(true, 1, 100);
    r.protect(100);
    check(r.release() && !r.protectedAt(200, 0) && !r.on(), "released: damageable, protection gone");
    // A write that did not reach the game is tried again.
    PlayerShield f;
    check(f.decide(true, 1, 100) == W::on, "on");
    f.failed();
    check(f.decide(true, 1, 110) == W::on, "a failed write is repeated at once");
}

void walletMirror() {
    // [economy] game_wallet = "mirror" (adapters/larp/wallet_mirror.hpp): the game's wallet shows the server's cash under
    // the cap; SixM's own writes never reach NPC loot (the report is the wallet minus them).
    using sixm::larp::WalletMirror;
    check(WalletMirror::target(15000, 20000) == 15000, "the wallet shows the server's cash");
    check(WalletMirror::target(55000, 20000) == 20000 && WalletMirror::target(55000, 99999) == 20000,
          "above $20,000 the pocket shows its cap (the rest stays on the server)");
    check(WalletMirror::target(9000, 5000) == 5000, "a server's lower game_wallet_cap");
    check(WalletMirror::target(0, 20000) == 1 && WalletMirror::target(-5, 20000) == 1, "an empty balance shows $1 (never 0)");
    // The game's own pocket limit raised (pocket_limit.hpp): the pocket shows the whole cash, up to the server's cap.
    check(WalletMirror::target(100000, 1000000000, 1000000000) == 100000, "raised pocket: the $100,000 welcome shows in full");
    check(WalletMirror::target(100000, 50000, 1000000000) == 50000, "raised pocket: a server's lower cap still applies");
    check(WalletMirror::target(100000, 1000000000, 20000) == 20000, "the raise not holding: the game's $20,000 pocket (old behaviour)");
    check(WalletMirror::target(100000, 1000000000) == 20000, "an old caller (no pocket): $20,000");
    check(WalletMirror::target(5000000000LL, 2000000000, 5000000000LL) == 1000000000, "never above $1 billion, whatever is asked");
    check(WalletMirror::target(100000, 1000000000, 5) == 20000, "a pocket below the game's own is the game's own");

    // A game wallet driven by the mirror, the pickups and the purchases of a test player; the server's real LootBook.
    Config c = enabled();
    c.lootKillWindowMs = 60000;
    c.lootPickupsPerKill = 1;
    using O = LootBook::Outcome;
    LootBook book;
    book.salt(3);
    WalletMirror m;
    std::int64_t game = 100;    // the story save's pocket cash
    std::int64_t server = 15000; // the character's cash on the server (dollars)
    int kills = 0;
    std::uint64_t now = 1000;
    int credited = 0;
    auto tick = [&](std::uint64_t dt) {  // one pass of the game module (wallet_host.inl) and the report the server gets
        now += dt;
        m.observe(game, now);
        if (m.due(server, 20000, now)) {
            const std::int64_t before = game;
            game = WalletMirror::target(server, 20000);
            m.wrote(before, game, now);
            m.observe(game, now);
        }
        const auto d = book.observe(c, "s1", {m.counted(game), kills, 0}, false, now);
        if (d.outcome == O::credit) {
            server += d.rise;  // the server's grant comes back as the new balance (wallet.changed)
            book.credited(c, "s1");
            ++credited;
        }
        return d.outcome;
    };
    auto settle = [&] { for (int i = 0; i < 5; ++i) tick(1000); };  // the wallet settles, a write is checked
    check(tick(0) == O::baseline, "the first report sets the baseline");
    settle();
    check(game == 15000 && m.written() == 14900 && m.counted(game) == 100, "the mirror raised the wallet to the server's cash; "
          "the report still reads the story's $100");
    check(credited == 0 && server == 15000, "a mirror raise is never a rise to NPC loot: no credit from the mirror's own write");
    server = 14200;  // the framework charged $800 (rent): the wallet follows down
    settle();
    check(game == 14200 && m.counted(game) == 100 && credited == 0, "a server charge lowers the wallet; nothing is credited");
    // A real pickup after an NPC kill: credited once, and the mirror writes nothing (the wallet already shows it).
    ++kills;
    settle();
    game += 250;  // the game booked the cash the NPC dropped
    settle();
    check(credited == 1 && server == 14450, "the pickup is credited once");
    const unsigned writes = m.writes();
    settle();
    check(game == 14450 && m.writes() == writes && credited == 1, "the wallet already shows the new balance: no write, no second credit");
    // A rise the server does not take (no kill: an ATM, a trainer): the mirror takes it back out, still no credit.
    game += 500;
    settle();
    check(game == 14450 && server == 14450 && credited == 1, "an uncredited rise is mirrored away and never credited");
    // Above the cap: the wallet holds $20,000, the report and the loot rules are unchanged.
    server = 26000;
    settle();
    check(game == 20000 && credited == 1, "a balance above $20,000: the wallet shows the cap, nothing credited");
    // A game that undoes the write: taken back out of `written` (as the float does), off after three.
    WalletMirror u;
    u.observe(500, 0);
    u.wrote(500, 15000, 100);
    u.observe(500, 200);
    check(u.written() == 0 && u.undone() == 1, "a write the game undid is not counted");
    u.fail(300);
    u.fail(400);
    check(u.off() && !u.due(15000, 20000, 100000), "three failures turn the mirror off for the run");
    // Spending money the mirror put there: the report never goes below 0.
    WalletMirror spend;
    spend.observe(100, 0);
    spend.wrote(100, 15000, 10);
    spend.observe(15000, 20);
    spend.observe(5000, 30);  // the player bought a car in the game
    check(spend.counted(5000) == 0, "spending SixM's money moves the report's baseline to 0, never below");
    // The mirror ends: the wallet is put back to what the game's own changes left.
    WalletMirror back;
    back.observe(100, 0);
    back.wrote(100, 15000, 10);
    back.observe(15000, 6000);
    back.observe(15250, 8000);  // a pickup while mirroring
    check(back.restore() == 350, "leaving puts back the story's $100 and the $250 picked up");
    check(!back.due(-1, 20000, 100000), "no write while the server's cash is unknown");
    WalletMirror creator;
    creator.observe(0, 0);
    check(!creator.due(15000, 20000, 100000) && creator.counted(0) == 0, "a body with no wallet (it reads 0) is never written");
    // The raised pocket: the mirror fills it; when the raise stops holding it comes back down to $20,000; leaving puts
    // back the story's own wallet (never more than the game's $20,000).
    WalletMirror big;
    big.observe(100, 0);
    check(big.due(100000, 1000000000, 2000, 1000000000), "raised: a write is due for the $100,000");
    big.wrote(100, 100000, 2000);
    big.observe(100000, 2100);
    big.observe(100000, 6000);
    check(!big.due(100000, 1000000000, 8000, 1000000000) && big.counted(100000) == 100, "raised: the wallet holds $100,000, the report still the story's $100");
    check(big.due(100000, 1000000000, 8000, 20000), "the raise lost: the wallet is due to come down to $20,000");
    big.wrote(100000, 20000, 8000);
    big.observe(20000, 8100);
    big.observe(20000, 12000);
    check(big.counted(20000) == 100 && big.restore() == 100, "back at $20,000, the report unchanged; leaving puts back $100");

    // 0.2.43 review fix: the story's saves are held until the wallet is the story's own again (ended() done).
    using E = WalletMirror::Ended;
    WalletMirror never;
    check(never.ended() == E::done, "nothing written: done at once (story saves may resume)");
    WalletMirror leave;
    leave.observe(100, 0);
    leave.wrote(100, 15000, 10);  // the last mirror write just before leaving, not verified yet
    check(leave.ended() == E::wait && leave.restore() == 0, "a write still being verified: wait (before the fix: ended, SixM cash kept)");
    leave.observe(15000, 3000);  // verified
    check(leave.ended() == E::write && leave.restore() == 100, "then the put-back is due");
    leave.wrote(15000, 100, 3100);
    leave.restoring();
    check(leave.ended() == E::done || leave.ended() == E::wait, "the put-back written");
    leave.observe(15000, 3200);  // the game undid the put-back
    check(leave.ended() == E::write, "a put-back the game undid: not done, written again");
    leave.wrote(15000, 100, 14000);
    leave.restoring();
    leave.observe(100, 14100);
    leave.observe(100, 17000);  // held past kVerifyMs
    check(leave.ended() == E::done, "the put-back held: done");
    leave.wrote(100, 15000, 20000);  // the next session mirrors again
    leave.observe(15000, 23000);
    check(leave.ended() == E::write, "a new session's writes: not done until put back again (an old put-back does not count)");
    WalletMirror stuck;
    stuck.observe(100, 0);
    stuck.wrote(100, 15000, 10);
    stuck.observe(15000, 3000);
    stuck.fail(4000);
    stuck.fail(5000);
    stuck.fail(6000);
    check(stuck.off() && stuck.ended() == E::stuck, "the mirror off with SixM's cash in the wallet: stuck (saves stay held)");
    WalletMirror dead;
    dead.observe(100, 0);
    dead.wrote(100, 15000, 10);
    dead.observe(15000, 3000);
    dead.observe(0, 4000);  // dead or a body without a wallet: nothing to write to yet
    check(dead.ended() == E::wait, "no wallet to write to: wait (saves stay held)");

    // 0.2.43 review (robbery earnings game-native, no double count): with the mirror on, a till or vault stack the game puts
    // in the wallet stays on screen while the robbery runs (due holdDown), reaches the server once as an uncredited rise
    // (sixm.wallet.rise: the robbery's take), and the escape's grant is the only credit: the wallet then already shows it.
    {
        constexpr std::int64_t kBig = 1000000000;
        Config rc = enabled();
        LootBook rb;
        rb.salt(9);
        WalletMirror rm;
        std::int64_t g = 100, srv = 15000;
        std::uint64_t t = 1000;
        std::int64_t take = 0, lootCredited = 0;
        auto pass = [&](std::uint64_t dt, bool robbing) {
            t += dt;
            rm.observe(g, t);
            if (rm.due(srv, kBig, t, kBig, robbing)) {  // the raised pocket (pocket_limit.hpp) holds
                const std::int64_t before = g;
                g = WalletMirror::target(srv, kBig, kBig);
                rm.wrote(before, g, t);
                rm.observe(g, t);
            }
            const auto d = rb.observe(rc, "r1", {rm.counted(g), 0, 0}, false, t);
            if (d.outcome == LootBook::Outcome::credit) lootCredited += d.rise;
            if (d.outcome == LootBook::Outcome::noKill && robbing) take += d.rise;  // online.robberies' sixm.wallet.rise
        };
        for (int i = 0; i < 5; ++i) pass(1000, false);
        check(g == 15000 && srv == 15000, "mirrored before the robbery");
        for (int i = 0; i < 6; ++i) { g += 2500; pass(1000, true); }  // six vault stacks, one a second
        for (int i = 0; i < 3; ++i) pass(1000, true);
        check(g == 30000 && take == 15000 && lootCredited == 0, "each grab stays on screen and counts once towards the take");
        srv += take;  // the escape: online.robberies grants the take (one member)
        for (int i = 0; i < 3; ++i) pass(1000, false);
        check(srv == 30000 && g == 30000 && take == 15000 && lootCredited == 0,
              "paid once: the server's cash and the wallet agree, nothing credited twice");
        g += 1000;  // a forfeited grab (arrested): the hold ends, the wallet comes back down to the server's cash
        pass(1000, true);
        for (int i = 0; i < 3; ++i) pass(1000, false);
        check(g == srv && srv == 30000, "a forfeited take is written back down once the robbery is over");
    }
}

void pocketLimit() {
    {   // 0.2.43 r3 review fix 9: after the mirror, the raise stays only while the wallet needs it, and goes on the first
        // valid reading at or under $20,000 (the leave routine's pocket step gives up after 30 s; this never does).
        using P = sixm::larp::PocketLimit;
        check(P::hold(true, 5000) && P::hold(true, -1), "r3: wanted: kept");
        check(P::hold(false, 25000) && !P::hold(false, 20000) && !P::hold(false, 0), "r3: not wanted: kept only above $20,000");
        check(P::hold(false, -1, 1000) && !P::hold(false, -1, P::kUnreadMs), "r3: unreadable: the next valid reading decides, for a minute at most");
    }
    // GTA VI's own $20,000 pocket limit, raised while SixM mirrors (adapters/larp/pocket_limit.hpp).
    using sixm::larp::PocketLimit;
    using sixm::larp::PocketLimitEntry;
    const PocketLimitEntry one[] = {{0xD7E2D44Au, 20000}};
    check(PocketLimit::plan(one, 1) == 1u, "the cash item's $20,000 entry is raised");
    const PocketLimitEntry mixed[] = {{0xD7E2D44Au, 20000}, {0xF8248DC6u, 999999999}, {0x12345678u, 20000}, {0x1u, -1}};
    check(PocketLimit::plan(mixed, 4) == 0b0101u, "only the entries at exactly $20,000; other limits and 'no limit' (-1) stay");
    const PocketLimitEntry none[] = {{0xD7E2D44Au, 15000}};
    check(PocketLimit::plan(none, 1) == 0u && PocketLimit::plan(nullptr, 0) == 0u, "no $20,000 entry: nothing raised");
    PocketLimitEntry many[PocketLimit::kMaxEntries + 1];
    for (auto &e : many) e = {1u, 20000};
    check(PocketLimit::plan(many, PocketLimit::kMaxEntries + 1) == 0u, "a record with too many entries is not touched");

    check(PocketLimit::wanted(3, 1000000000) && PocketLimit::wanted(2, 50000), "sync or mirror with a cap above $20,000");
    check(!PocketLimit::wanted(3, 20000) && !PocketLimit::wanted(1, 1000000000) && !PocketLimit::wanted(0, 1000000000),
          "a cap of $20,000 or less, read only, or off: the game's own limit (other servers, story mode)");
    check(PocketLimit::keep(false, true, 100000) && !PocketLimit::keep(false, true, 20000) && !PocketLimit::keep(false, false, 100000),
          "after the mirror ends the raise is kept until the story's own wallet (<= $20,000) is back");

    PocketLimit l;
    check(l.effective() == 20000 && !l.raised(), "the game's $20,000 until raised");
    check(l.due(true, 0) && !l.due(false, 0), "due only while wanted");
    l.held(1000);
    check(l.raised() && l.effective() == PocketLimit::kRaised, "raised: the mirror's pocket is $1 billion");
    check(!l.due(true, 2000) && l.due(true, 1000 + PocketLimit::kCheckMs), "checked again every 2 s");
    check(!l.restoreDue(true) && l.restoreDue(false), "put back once not kept");
    l.refused(4000);
    check(!l.raised() && l.effective() == 20000 && !l.due(true, 5000) && l.due(true, 4000 + PocketLimit::kRetryMs),
          "a raise that does not hold: $20,000 again, retried later");
    for (int i = 1; i < PocketLimit::kMaxFailures; ++i) l.refused(100000);
    check(l.off() && !l.due(true, 10000000), "off for the run after repeated refusals");
    PocketLimit u;
    u.unsupported();
    check(u.off() && u.effective() == 20000, "another game build: never raised");
    PocketLimit r;
    r.held(0);
    r.restored(500);
    check(!r.raised() && r.effective() == 20000 && r.due(true, 500), "put back: $20,000, raised again when wanted");
}

// PvP protection (0.2.43): the server's rules (PvpBook, judgeHit) and the game's undo of a replica's damage (PvpGuard).
void pvpProtection() {
    Config c = enabled();
    c.victimDamagePerSecond = 0;
    PvpBook book;
    book.join(c, "1");
    book.join(c, "2");
    check(!book.on("1") && !book.on("2"), "off by default");
    Config dflt = c;
    dflt.pvpProtectionDefault = true;
    PvpBook onBook;
    onBook.join(dflt, "1");
    check(onBook.on("1"), "pvp_protection_default: on when the character joins");
    dflt.pvpProtection = false;
    onBook.join(dflt, "3");
    check(!onBook.on("3"), "the default never switches it on where the server does not offer it");

    auto a = book.request(c, "1", true, 0, 1000);
    check(a.ok && a.changed && a.on && book.on("1"), "switched on");
    a = book.request(c, "1", true, 0, 2000);
    check(a.ok && !a.changed && a.on, "already on: nothing changes, no cooldown taken");
    a = book.request(c, "1", false, 0, 2000);
    check(!a.ok && a.reason == "cooldown" && a.waitMs == c.pvpProtectionCooldownMs - 1000 && book.on("1"), "a change waits the cooldown");
    a = book.request(c, "1", false, 3, 1000 + c.pvpProtectionCooldownMs);
    check(a.ok && a.changed && !a.on, "switching off: after the cooldown, even while wanted");
    a = book.request(c, "1", true, 2, 1000 + 2 * c.pvpProtectionCooldownMs);
    check(!a.ok && a.reason == "wanted" && !book.on("1"), "not switched on while wanted");
    book.fought("1", 70000);
    a = book.request(c, "1", true, 0, 70000 + c.pvpProtectionCombatMs - 1);
    check(!a.ok && a.reason == "in-combat" && a.waitMs == 1, "not switched on within the combat window of a fight");
    a = book.request(c, "1", true, 0, 70000 + c.pvpProtectionCombatMs);
    check(a.ok && a.on, "switched on once the fight is over");
    check(book.forceOff("1") && !book.on("1") && !book.forceOff("1"), "the server switches it off (the menu policy)");
    a = book.request(c, "1", true, 0, 70000 + c.pvpProtectionCombatMs + 1);
    check(!a.ok && a.reason == "cooldown", "a forced off keeps the player's last change's cooldown");
    Config off = c;
    off.pvpProtection = false;
    check(book.request(off, "2", true, 0, 1000).reason == "off", "a server without PvP protection refuses it");
    check(book.request(off, "2", false, 0, 1000).ok, "switching off is always fine there");
    check(book.request(c, "2", true, 0, 500000).ok && book.on("2"), "on");
    book.join(c, "2");
    check(book.on("2"), "a returning character (a reconnect) keeps its switch");
    book.fought("2", 600000);
    book.join(c, "2");
    check(book.request(c, "2", false, 0, 600000 + c.pvpProtectionCooldownMs).ok &&
              book.request(c, "2", true, 0, 600000 + 2 * c.pvpProtectionCooldownMs - 1).reason == "cooldown",
          "a reconnect keeps the cooldown");
    book.forget("2");
    check(!book.on("2"), "forgotten");

    // Hits: a protected player takes no player damage and deals none.
    HitBudget budget;
    Body x{"1", "cx", "world", at(0, 0), 0, true, 0};
    Body y{"2", "cy", "world", at(20, 0), 0, true, 0};
    check(judgeHit(c, x, y, HitKind::firearm, 0, 1, budget, 1000).ok, "unprotected: the hit lands");
    Body py = y;
    py.pvpProtected = true;
    check(judgeHit(c, x, py, HitKind::firearm, 0, 1, budget, 2000).reason == "victim-pvp-protected", "a protected victim takes no hit");
    check(judgeHit(c, x, py, HitKind::melee, 0, 1, budget, 3000).reason == "victim-pvp-protected", "nor a punch");
    Body px = x;
    px.pvpProtected = true;
    check(judgeHit(c, px, y, HitKind::firearm, 0, 1, budget, 4000).reason == "attacker-pvp-protected", "a protected player deals no hit");
}
void pvpGuard() {
    sixm::larp::PvpGuard g;
    check(g.pass(true, 1, 200, false, false) == 0, "the first protected pass only takes the health");
    check(g.pass(true, 1, 150, false, true) == 200 && g.undone() == 1, "another player's damage is undone");
    check(g.pass(true, 1, 200, false, false) == 0, "put back: nothing to do");
    check(g.pass(true, 1, 180, false, false) == 0, "the world's damage (a fall, NPCs, traffic) is kept");
    check(g.pass(true, 1, 170, false, true) == 180, "undone to after the world's damage, not before it");
    check(g.pass(true, 1, 190, false, false) == 0 && g.pass(true, 1, 185, false, true) == 190, "a rise counts as the health to keep");
    check(g.pass(false, 1, 100, false, true) == 0, "not protected: nothing is undone");
    check(g.pass(true, 1, 100, false, false) == 0 && g.pass(true, 1, 90, false, true) == 100, "protected again: from the health then");
    check(g.pass(true, 1, 0, true, true) == 0, "a death is never undone");
    check(g.pass(true, 2, 120, false, true) == 0, "a new character interval starts afresh");
    check(g.pass(true, 2, 100, false, true) == 120, "then undoes as before");
    // 0.2.43: guarded wherever the game shows the server's health, never put back above the server's health (`cap`): a
    // server hit delivered in the same pass as the replica's own damage stays.
    sixm::larp::PvpGuard h;
    check(h.pass(true, 1, 200, false, false, 200) == 0, "full health");
    check(h.pass(true, 1, 170, false, true, 200) == 200, "the replica's punch on this game (30) is undone: the server never sees it");
    check(h.pass(true, 1, 200, false, false, 200) == 0, "back to 200");
    check(h.pass(true, 1, 150, false, true, 180) == 180, "server hit (to 180) and the replica's punch in one pass: back to the server's 180");
    check(h.pass(true, 1, 180, false, true, 180) == 0, "at the server's health: nothing to put back");
    check(h.pass(true, 1, 175, false, false, 180) == 0 && h.pass(true, 1, 160, false, true, -1) == 175, "an unknown cap undoes to the last health");

    // 0.2.43 review fix 8 (2026-12-18: car damage between players works as in GTA Online; on-foot bumps never).
    using VC = sixm::larp::VehicleContact;
    using K = VC::Kind;
    check(VC::classify(true, true, false, 15.f, 0.f) == K::strike, "a run-over: another player's car at 54 km/h hit the player on foot");
    check(VC::classify(true, true, false, 20.f, 18.f) == K::strike, "a car-to-car crash: the occupant is struck by the other player's car");
    check(VC::classify(true, true, false, 1.f, 0.5f) == K::touch && VC::undo(K::touch), "a slow touch: undone, never damage");
    check(VC::classify(true, false, false, 0.f, 0.f) == K::onFoot && VC::undo(K::onFoot), "an on-foot bump or jump: undone, never damage");
    check(VC::classify(true, false, false, 0.f, 30.f) == K::onFoot, "on foot is never a car hit, however fast the player moves");
    check(VC::classify(true, true, true, 25.f, 25.f) == K::ownRide && !VC::undo(K::ownRide), "the crash of the car the player rides in is the world's");
    check(VC::classify(true, true, false, 0.f, 20.f) == K::selfCrash && !VC::undo(K::selfCrash), "driving into a parked player car: the world's");
    check(VC::classify(false, true, false, 30.f, 0.f) == K::none, "nothing flagged: nothing");
    check(VC::undo(K::strike), "a car hit is undone on the game (the server applies it once: no double count)");
    check(VC::permille(200, 150, 200) == 250 && VC::permille(200, 199, 1000) == 1 && VC::permille(200, 0, 200) == 1000, "the loss in permille");
    check(VC::permille(150, 150, 200) == 0 && VC::permille(150, 160, 200) == 0 && VC::permille(150, 100, 0) == 0, "no loss: nothing to report");

    // The server's side: the victim's report applies the loss when the attacker is in a car near it and someone moved.
    // 0.2.43 final review: off unless the server turns it on (the SixM Online preset and mode).
    check(!Config{}.vehicleHits && !Config{}.witnessReports, "car damage between players and crime witnesses are off by default");
    Config c = enabled();
    c.vehicleHits = true;
    Body car{"1", "cx", "world", at(0, 0), 15.f, true, 0};
    car.inVehicle = true;
    Body walker{"2", "cy", "world", at(3, 0), 0.f, true, 0};
    auto v = judgeStruck(c, car, walker, 250, 200, 1000);
    check(v.ok && v.damage == 50, "a run-over counts: 25% of the victim's 200 health");
    Body occupant = walker;
    occupant.inVehicle = true;
    occupant.speedMps = 10.f;
    v = judgeStruck(c, car, occupant, 600, 200, 1000);
    check(v.ok && v.damage == 120, "a car-to-car crash hurts the occupant");
    Body slow = car;
    slow.speedMps = 0.5f;
    check(judgeStruck(c, slow, walker, 100, 200, 1000).reason == "too-slow", "a slow touch never hurts");
    Body onFoot = car;
    onFoot.inVehicle = false;
    check(judgeStruck(c, onFoot, walker, 100, 200, 1000).reason == "attacker-on-foot", "an on-foot bump never does");
    Body far = walker;
    far.pose = at(80, 0);
    check(judgeStruck(c, car, far, 100, 200, 1000).reason == "out-of-range", "a car far away hit nobody");
    Body prot = walker;
    prot.pvpProtected = true;
    check(judgeStruck(c, car, prot, 100, 200, 1000).reason == "victim-pvp-protected", "PvP protection holds for cars too");
    check(judgeStruck(c, car, walker, 0, 200, 1000).reason == "invalid-amount" && judgeStruck(c, car, walker, 1001, 200, 1000).reason == "invalid-amount",
          "the amount is 1-1000 permille");
    check(judgeStruck(c, car, walker, 1, 200, 1000).damage == 1 && judgeStruck(c, car, walker, 1000, 200, 1000).damage == 200, "1 point at least, the whole health at most");
    Config noCars = c;
    noCars.vehicleHits = false;
    check(judgeStruck(noCars, car, walker, 100, 200, 1000).reason == "vehicle-hits-off", "[combat] vehicle_hits = false");

    // Follow-up (momentum damage as in the real game; a one-hit kill credited). The amount is the victim game's own
    // engine's; the server caps it at what the closing speed and the car's mass make plausible.
    check(struckCapPermille(c, 1.5f, 1500, false) == 0, "a slow touch: nothing is plausible");
    const int slowRam = struckCapPermille(c, 6.f, 1500, true), fastRam = struckCapPermille(c, 25.f, 1500, true);
    check(slowRam > 0 && slowRam < 300 && fastRam == 1000, "a ram at 22 km/h hurts an occupant a little; at 90 km/h it may kill");
    check(struckCapPermille(c, 6.f, 12000, true) > 2 * slowRam, "a heavy truck at the same speed hurts much more (mass)");
    check(struckCapPermille(c, 6.f, 1500, false) > slowRam, "a player on foot is hurt more than one sitting in a car");
    check(struckCapPermille(c, 20.f, 0, false) == 1000, "a run-over at 72 km/h may kill (unknown mass: a 1500 kg car)");
    Body ram = car;
    ram.speedMps = 6.f;
    Body seated = walker;
    seated.inVehicle = true;
    auto clamped = judgeStruck(c, ram, seated, 900, 200, 1000);
    check(clamped.ok && clamped.reason == "clamped" && clamped.damage == (slowRam * 200 + 999) / 1000,
          "an implausible amount for the speed is cut to the momentum's cap, not refused");
    auto gentle = judgeStruck(c, ram, seated, 50, 200, 1000);
    check(gentle.ok && gentle.reason.empty() && gentle.damage == 10, "the game's own smaller amount is taken as it is");
    Body fast = car;
    fast.speedMps = 20.f;
    auto kill = judgeStruck(c, fast, walker, 1000, 200, 1000, 1500, 130);
    check(kill.ok && kill.damage >= 130, "a run-over that killed in the victim's game kills here too (the driver credited)");
    auto notKill = judgeStruck(c, ram, walker, 1000, 200, 1000, 1500, 130);
    check(notKill.ok && notKill.reason == "clamped" && notKill.damage < 130, "at 22 km/h a 'kill' is not plausible: cut, no kill credited");
    PoseHistory hist;
    hist.record("a", at(0, 0), 1000, 25.f);
    hist.record("a", at(1, 0), 1100, 0.f);
    check(hist.peakSpeed("a", 1500, 1200) == 25.f && hist.peakSpeed("a", 50, 1200) == 0.f, "the speed before the car stopped counts");

#ifdef SIXM_TEST_LARP_CHANNEL
    // The client: a struck record becomes "combat-struck", the frames of one crash summed; an older client skips kind 2.
    using sixm::larp::CombatObservation;
    using sixm::larp::CombatReports;
    CombatObservation rec{};
    rec.version = CombatObservation::currentVersion;
    rec.pid = 7;
    rec.interval = 3;
    rec.epoch = 5;
    rec.stamp = 1000;
    CombatReports reports;
    reports.take(rec, 7, 5, 3, 1000);  // the observation starts (earlier serials mean nothing)
    rec.hits[1] = {42, 9, 1000, 1, 0, CombatObservation::struck, 300};
    rec.hits[2] = {42, 9, 1000, 2, 0, CombatObservation::struck, 900};
    rec.hitSerial = 2;
    reports.take(rec, 7, 5, 3, 1000);
    check(reports.next(1000) == "combat-client 1", "declared first");
    std::string line;
    for (std::uint64_t t = 1000; t < 1100 && line.find("combat-struck") == std::string::npos; t += 10) line = reports.next(t);
    check(line == "combat-struck 42 9 1000", "summed, at most the whole health");
    CombatReports withMass;
    CombatObservation rec2 = rec;
    rec2.hitSerial = 0;
    withMass.take(rec2, 7, 5, 3, 2000);
    rec2.stamp = 2000;
    rec2.hits[1] = {43, 4, 2000, 1, 2400, CombatObservation::struck, 350};
    rec2.hitSerial = 1;
    withMass.take(rec2, 7, 5, 3, 2000);
    check(withMass.struckPending(), "a car hit waits (the game's own death report is held back meanwhile)");
    std::string massLine;
    for (std::uint64_t t = 2000; t < 2100 && massLine.find("combat-struck") == std::string::npos; t += 10) massLine = withMass.next(t);
    check(massLine == "combat-struck 43 4 350 2400" && !withMass.struckPending(), "the car's mass travels with the loss");
#endif
}

// Crime witnesses (2026-12-18 follow-up: NPCs are shared, so a shared NPC sees a crime whoever's game runs it). The
// game that owns the NPC reports a remote player's crime; the server checks it against the criminal's own weapon state and
// raises its stars to at least the crime's level (judgeWitness, WitnessBook, WantedBook::raise).
void crimeWitness() {
    Config c = enabled();
    c.witnessReports = true;
    WitnessBook book;
    Body reporter{"1", "c1", "world", at(0, 0), 0, true, 0};
    Body criminal{"2", "c2", "world", at(30, 0), 0, true, 0};
    // The witness: a server NPC the reporter's game runs, alive, 10 m from the criminal (0.2.43 final review).
    CrimeEvidence seen;
    seen.shared = seen.npcFound = seen.npcOwned = seen.npcAlive = true;
    seen.npcInstance = "world";
    seen.npcAt = at(20, 0);
    CrimeEvidence armed = seen;
    armed.known = true;
    armed.receivedMs = 1000;
    armed.armed = true;
    armed.lastShotMs = 1000;  // it fired
    armed.violenceMs = 1000;  // and hit someone near the NPC
    auto v = judgeWitness(c, reporter, criminal, Crime::shooting, armed, book, 1500);
    check(v.ok && v.level == 1, "an NPC the reporter's game owns saw another player shoot: the shooter gets a star");
    // Several games' NPCs (or one game's many NPCs) saw the same shooting: one raise.
    Body reporter3{"3", "c3", "world", at(10, 10), 0, true, 0};
    check(judgeWitness(c, reporter3, criminal, Crime::shooting, armed, book, 1600).reason == "already-raised",
          "a second witness game within the cooldown raises nothing more");
    // Both games see it: the criminal's own game raises its own stars (wanted-observed) and a witness game reports too:
    // raises never add (WantedBook::raise is "at least").
    WantedBook w(&c);
    w.observe("2", 1, 1000);
    check(w.level("2") == 1, "the criminal's own game: one star");
    check(w.raise("2", v.level, "witnessed shooting", 1100) && w.level("2") == 1, "the witness raise on top: still one star, not two");
    // No false crime from a fist fight between players: a punch accepted as a hit on another player just before.
    CrimeEvidence fists = seen;
    fists.known = true;
    fists.receivedMs = 5000;
    fists.melee = true;
    fists.lastPlayerMeleeMs = 4900;
    check(judgeWitness(c, reporter, criminal, Crime::melee, fists, book, 5000).reason == "fist-fight", "a fist fight between players is no crime");
    fists.lastPlayerMeleeMs = 0;
    check(judgeWitness(c, reporter, criminal, Crime::melee, fists, book, 5000).ok, "a punch on an NPC is an assault");
    // A client cannot invent a crime: the criminal's own weapon state must agree (shooting, a punch).
    CrimeEvidence holstered = seen;
    holstered.known = true;
    holstered.receivedMs = 9000;
    WitnessBook fresh;
    check(judgeWitness(c, reporter, criminal, Crime::shooting, holstered, fresh, 9100).reason == "no-shot", "no weapon drawn: no shooting");
    check(judgeWitness(c, reporter, criminal, Crime::melee, holstered, fresh, 9100).reason == "no-melee", "not fighting: no assault");
    CrimeEvidence stale = armed;
    stale.receivedMs = 1000;
    check(judgeWitness(c, reporter, criminal, Crime::shooting, stale, fresh, 1000 + c.witnessEvidenceMs + 1).reason == "no-shot",
          "an old shot does not back a new crime");
    check(judgeWitness(c, reporter, criminal, Crime::theft, holstered, fresh, 9200).reason == "not-in-a-car", "a player on foot stole no car");
    CrimeEvidence driving = holstered;
    driving.inVehicle = true;
    check(judgeWitness(c, reporter, criminal, Crime::theft, driving, fresh, 9300).ok, "the thief just got into the car: a car theft");
    CrimeEvidence longDriving = driving;
    longDriving.receivedMs = 1000;
    WitnessBook framed;
    check(judgeWitness(c, reporter, criminal, Crime::theft, longDriving, framed, 60000).reason == "not-in-a-car",
          "a player driving its own car for a minute is no thief (a framing report)");
    CrimeEvidence older = seen;  // a client without weapon states (0.2.42): a car theft on the witness game's word
    WitnessBook olderBook;
    check(judgeWitness(c, reporter, criminal, Crime::theft, older, olderBook, 20000).ok, "no weapon states at all: the witness game's word");
    check(judgeWitness(c, reporter, criminal, Crime::killing, holstered, fresh, 9400).reason == "no-violence",
          "a killing needs damage or a kill the server accepted from the criminal");
    Body far = criminal;
    far.pose = at(400, 0);
    CrimeEvidence farNpc = armed;
    farNpc.npcAt = at(390, 0);
    farNpc.violenceMs = 30000;
    check(judgeWitness(c, reporter, far, Crime::killing, farNpc, fresh, 30000).reason == "out-of-range", "a reporter far away saw nothing");
    check(judgeWitness(c, reporter, reporter, Crime::shooting, armed, fresh, 30000).reason == "self", "never one's own crime");
    Body dead = criminal;
    dead.alive = false;
    check(judgeWitness(c, reporter, dead, Crime::theft, older, fresh, 40000).reason == "criminal-dead", "not a dead player");
    Config off = c;
    off.witnessReports = false;
    check(judgeWitness(off, reporter, criminal, Crime::theft, older, fresh, 50000).reason == "witnesses-off", "[combat] witness_reports = false");
    WitnessBook later;
    check(later.take("2", Crime::theft, 10000, 1000) && !later.take("2", Crime::theft, 10000, 10999) && later.take("2", Crime::theft, 10000, 11000) &&
              later.take("2", Crime::melee, 10000, 11000),
          "one raise per criminal and crime per cooldown; another crime is its own");
    check(crimeStars(c, Crime::killing) == 2 && crimeStars(c, Crime::explosion) == 2 && crimeStars(c, Crime::shooting) == 1, "the default stars per crime");
    WitnessBook harass;
    int accepted = 0;
    for (int i = 0; i < 20; ++i) {
        Body victim = criminal;
        victim.session = "v" + std::to_string(i);
        victim.character = "cv" + std::to_string(i);
        accepted += judgeWitness(c, reporter, victim, Crime::theft, older, harass, 100000 + i * 100).ok;
    }
    check(accepted == c.witnessReporterPerMinute, "one reporter: at most witness_reporter_per_minute raises a minute");

    // 0.2.43 final review: the <npc> word was only logged, "killing" was taken from a car seat and "shooting" from a gun held.
    const std::uint64_t t = 500000;
    CrimeEvidence shot = seen;
    shot.known = true;
    shot.receivedMs = t;
    shot.armed = true;
    shot.lastShotMs = t - 500;
    auto judge = [&](const CrimeEvidence &ev, Crime k, std::uint64_t when) {
        WitnessBook b;
        return judgeWitness(c, reporter, criminal, k, ev, b, when).reason;
    };
    check(judge(shot, Crime::shooting, t).empty(), "a shot just now near a server NPC the reporter's game runs: a witnessed shooting");
    CrimeEvidence spoofed = shot;
    spoofed.npcFound = false;
    check(judge(spoofed, Crime::shooting, t) == "no-such-npc", "a spoofed <npc>: no server NPC by that id");
    CrimeEvidence notMine = shot;
    notMine.npcOwned = false;
    check(judge(notMine, Crime::shooting, t) == "npc-not-yours", "an NPC another game runs: not this reporter's witness");
    CrimeEvidence tooFar = shot;
    tooFar.npcAt = at(30 + c.witnessNpcRangeM + 1, 0);
    check(judge(tooFar, Crime::shooting, t) == "npc-too-far", "an NPC more than 40 m from the criminal saw nothing");
    tooFar.npcAt = at(30 + c.witnessNpcRangeM - 1, 0);
    check(judge(tooFar, Crime::shooting, t).empty(), "within 40 m: seen");
    CrimeEvidence noWorld = shot;
    noWorld.shared = false;
    check(judge(noWorld, Crime::shooting, t) == "no-population", "no shared NPCs (population off, no NpcApi): no witnesses");
    CrimeEvidence body = shot;
    body.npcAlive = false;
    check(judge(body, Crime::shooting, t) == "npc-dead", "a body sees nothing");
    CrimeEvidence elsewhere = shot;
    elsewhere.npcInstance = "home:7";
    check(judge(elsewhere, Crime::shooting, t) == "other-instance", "an NPC of another instance saw nothing");
    CrimeEvidence holding = shot;
    holding.lastShotMs = 0;
    check(judge(holding, Crime::shooting, t) == "no-shot", "holding the starter pistol is no shooting");
    holding.lastShotMs = t - c.witnessEvidenceMs - 1;
    check(judge(holding, Crime::shooting, t) == "no-shot", "a shot long ago is no shooting now");
    holding.lastAimMs = t - 100;
    check(judge(holding, Crime::shooting, t).empty(), "aiming at people just now: brandishing counts");
    CrimeEvidence noStates = seen;
    noStates.lastShotMs = t;  // without weapon states the shot cannot be the criminal's own
    check(judge(noStates, Crime::shooting, t) == "no-shot", "no weapon states: no shooting on the witness game's word");
    CrimeEvidence seated = seen;
    seated.known = true;
    seated.receivedMs = t;
    seated.inVehicle = true;
    check(judge(seated, Crime::killing, t) == "no-violence", "in a vehicle without a kill: no killing");
    seated.violenceMs = t - c.witnessKillEvidenceMs - 1;
    check(judge(seated, Crime::killing, t) == "no-violence", "a hit long ago is no killing now");
    seated.violenceMs = t - 2000;
    check(judge(seated, Crime::killing, t).empty(), "a run-over the server accepted near the NPC: a witnessed killing");

    // The ledger behind violenceMs: per attacker, near the witness, in its instance, recent.
    ViolenceLedger led;
    led.record("2", at(25, 0), "world", t - 3000);
    led.record("2", at(500, 0), "world", t - 1000);
    led.record("2", at(22, 0), "home:7", t - 500);
    check(led.latestNear("2", at(20, 0), "world", c.witnessSceneM, c.witnessKillEvidenceMs, t) == t - 3000,
          "the hit near the NPC counts; one far away or in another instance does not");
    check(led.latestNear("2", at(20, 0), "world", c.witnessSceneM, 2000, t) == 0, "too old: nothing");
    check(led.latestNear("9", at(20, 0), "world", c.witnessSceneM, c.witnessKillEvidenceMs, t) == 0, "another player's hits are not this one's");
    for (int i = 0; i < 40; ++i) led.record("2", at(25, 0), "world", t + i);
    check(led.latestNear("2", at(20, 0), "world", c.witnessSceneM, c.witnessKillEvidenceMs, t + 40) == t + 39, "the newest is kept");
    led.forget("2");
    check(led.sessions() == 0, "forgotten when the player leaves");
}

// One punch, one server hit (fix 0.2.43). The attacker's
// game made the replica within reach damageable "with health 1000", but the game kept the replica at its max health of
// 150, so every frame read as a health drop and every frame the replica was the melee target was a punch: the logs had
// melee_frames=218 melee_on_replica=218 melee_hits=218 for about four punches, and the server took one of that stream
// every melee_recovery_ms (10 x 10 = the victim's 100 health in about 7 s).
void meleeGate() {
    // 0.2.43 review fix 12: the replica's fill goes to the max the game read back after SET_ENTITY_MAX_HEALTH(1000).
    using sixm::larp::replicaFillTarget;
    using sixm::larp::replicaMaxReverted;
    check(replicaFillTarget(1000, 150, 1000) == 1000, "the game took 1000: filled to 1000");
    check(replicaFillTarget(150, 150, 1000) == 150, "the game kept 150: filled to 150 (a write of 1000 it may refuse is never made)");
    check(replicaFillTarget(-1, 150, 1000) == 150 && replicaFillTarget(-1, 0, 1000) == 100, "an unread max: the one before, else 100");
    check(replicaFillTarget(5000, 150, 1000) == 1000, "never above what was asked");
    check(replicaMaxReverted(150, 1000) && !replicaMaxReverted(1000, 1000) && !replicaMaxReverted(-1, 1000) && !replicaMaxReverted(150, 150),
          "a max that went back below the fight max is set again");
    {  // A game that refuses any health above the max (no clamp): every refill lands; the replica never ratchets down.
        int maxHealth = 150, health = 150;
        auto setHealth = [&](int h) { if (h <= maxHealth) health = h; };  // refused above the max
        const int fill = replicaFillTarget(maxHealth, 150, 1000);
        for (int punch = 0; punch < 50; ++punch) {
            health -= 12;                      // a punch on this game
            if (health < fill) setHealth(fill);
        }
        check(health == 150, "50 punches later the replica is still at full health (before: a write of 1000 refused, 150 - 50 x 12)");
    }
    // A replica whose game caps its health at 150: whatever the module writes, it reads back 150.
    struct CappedReplica {
        int health = 150;
        void write(int) { health = 150; }  // SET_ENTITY_HEALTH(1000) on a ped of max health 150
    };
    // 200 frames at 20 fps (10 s) holding the replica as the melee target, four real punches (30 each) at frames 20, 60,
    // 100 and 140; the damaged-by flag is only set on a punch's frame.
    auto fight = [](bool fixed) {
        CappedReplica r;
        sixm::larp::MeleeHitGate gate;
        int assumed = 1000;  // the old module's memory of what it wrote
        gate.held(r.health);
        unsigned hits = 0;
        for (int f = 0; f < 200; ++f) {
            const std::uint64_t now = 10000 + std::uint64_t(f) * 50;
            const bool punch = f == 20 || f == 60 || f == 100 || f == 140;
            if (punch) r.health -= 30;
            if (fixed) hits += gate.frame(r.health, punch, true, now);
            else hits += (punch || r.health < assumed);  // flagged || (dropped && targeted)
            r.write(1000);  // refill
            assumed = 1000;
            gate.held(r.health);
        }
        return hits;
    };
    check(fight(false) == 200, "before: a hit every frame on a capped replica (the 4-punch kill)");
    check(fight(true) == 4, "now: four punches, four hits");
    // A punch whose damage lands over two frames is one hit; two punches 0.45 s apart are two.
    sixm::larp::MeleeHitGate g;
    g.held(150);
    check(g.frame(130, true, true, 1000) && (g.held(150), true), "the punch");
    check(!g.frame(140, true, true, 1050), "its second frame (50 ms later) is the same punch");
    g.held(150);
    check(g.frame(125, false, true, 1450), "the next punch of a jab chain (0.45 s) counts");
    g.held(150);
    check(!g.frame(150, true, true, 2000), "the flag alone, no fall of health: no punch");
    check(!g.frame(120, false, false, 2500), "a fall that neither names the player nor is its melee target: not this player's punch");
    sixm::larp::MeleeHitGate unknown;
    check(!unknown.frame(-1, true, true, 1000) && !unknown.frame(120, true, true, 1100), "no reading, then a first reading: only a baseline");
}

// A headless fist fight at SixM Online's numbers (0.2.43, 2026-12-18): 200 health (twice the game's base 100),
// melee_damage 20, firearm_damage 25: ten punches or eight body shots from full health; one report, one hit.
void pvpFight() {
    Config c = enabled();
    c.meleeDamage = 20;
    c.firearmDamage = 25;
    c.victimDamagePerSecond = 200;
    const int maxHealth = 200;
    Body a{"1", "ca", "world", at(0, 0, 0, 0), 0, true, 0};
    Body v{"2", "cb", "world", at(0, 1.0f), 0, true, 0};
    // Punches as a player throws them (about 0.8 s apart): every one lands for 20.
    HitBudget budget;
    int health = maxHealth, punches = 0;
    for (std::uint64_t t = 10000; health > 0 && punches < 50; t += 800) {
        const auto verdict = judgeHit(c, a, v, HitKind::melee, 0, 1, budget, t);
        check(verdict.ok && verdict.hits == 1 && verdict.damage == 20, "one punch, one hit of 20");
        health -= verdict.damage;
        ++punches;
    }
    check(punches == 10, "ten punches put down a player at full health (8-12 wanted)");
    // An attacker's game reporting every frame (the 0.2.43 bug) gets at most one swing per melee_recovery_ms: over 3 s
    // that is 5 hits, not 60.
    HitBudget stream;
    int landed = 0;
    for (std::uint64_t t = 20000; t < 23000; t += 50) landed += judgeHit(c, a, v, HitKind::melee, 0, 1, stream, t).ok;
    check(landed == 5, "a per-frame report stream: one swing per 700 ms");
    // Firearms: eight body hits from full health, never more than victim_damage_per_second from everyone in a second.
    HitBudget shots;
    health = maxHealth;
    int hits = 0;
    for (std::uint64_t t = 30000; health > 0 && hits < 50; t += 150) {
        const auto verdict = judgeHit(c, a, Body{"2", "cb", "world", at(0, 20.f), 0, true, 0}, HitKind::firearm, 0, 1, shots, t);
        if (!verdict.ok) continue;
        health -= verdict.damage;
        hits += verdict.hits;
    }
    check(hits == 8, "eight pistol hits from full health, as GTA Online");
    HitBudget burst;
    const auto spray = judgeHit(c, a, Body{"2", "cb", "world", at(0, 20.f), 0, true, 0}, HitKind::firearm, 0, 8, burst, 40000);
    check(spray.ok && spray.damage <= 200, "a burst never deals more than the victim's cap in a second");
}

// [economy] game_wallet = "sync" (0.2.43), the server's ledger rules: the game's spends charged once, never below 0.
void walletSync() {
    using namespace sixm::walletsync;
    SpendBook b;
    auto d = b.report("c1", 0xABC, 0);
    check(d.kind == SpendDecision::baseline, "the first report of a run is its baseline");
    d = b.report("c1", 0xABC, 3000);
    check(d.kind == SpendDecision::charge && d.amount == 3000 && d.key == "game-spend:c1:0000000000000abc:3000", "a $3,000 repair is charged");
    check(SpendBook::chargeCents(d.amount, 500000) == 300000, "with $5,000 cash: all of it");
    b.applied("c1", 0xABC, 3000);
    check(b.report("c1", 0xABC, 3000).kind == SpendDecision::stale, "the same total again (a resend, a lost reply): nothing");
    check(b.report("c1", 0xABC, 2000).kind == SpendDecision::stale, "an older total: nothing");
    d = b.report("c1", 0xABC, 3001);
    check(d.kind == SpendDecision::charge && d.amount == 1, "the NPC's $1: charged");
    check(SpendBook::chargeCents(1, 0) == 0 && SpendBook::chargeCents(5000, 120000) == 120000,
          "overspend: never below 0, only the cash there is (the server pushes the real cash back down)");
    b.applied("c1", 0xABC, 3001);
    // Reconnect: the same character and game run, another session: the applied total is kept by character and run.
    check(b.report("c1", 0xABC, 3001).kind == SpendDecision::stale && b.report("c1", 0xABC, 3501).amount == 500,
          "a reconnect resumes the run: earlier spends are never charged again");
    // A new game run (the game restarted): its own baseline.
    check(b.report("c1", 0xDEF, 0).kind == SpendDecision::baseline && b.report("c1", 0xDEF, 10).amount == 10, "a new run");
    // Another character never shares a run's total.
    check(b.report("c2", 0xABC, 3501).kind == SpendDecision::baseline, "by character");
    // Server restart (a new book): the first report is the baseline, so nothing before it is charged twice.
    SpendBook restarted;
    check(restarted.report("c1", 0xABC, 3501).kind == SpendDecision::baseline, "after a restart: the baseline, no double charge");
    check(SpendBook::key("c1", 0xABC, 3501) == "game-spend:c1:0000000000000abc:3501", "the request key: character, run, total");
    // Parsing.
    std::uint64_t run = 0;
    std::int64_t total = 0;
    check(parseSpend("abc", "3000", run, total) && run == 0xABC && total == 3000, "parse");
    check(!parseSpend("0", "1", run, total) && !parseSpend("ABC", "1", run, total) && !parseSpend("abc", "-1", run, total) &&
              !parseSpend("abc", "99999999999999", run, total) && !parseSpend("12345678901234567", "1", run, total),
          "a malformed report is refused");
}
// The game side of sync: spends counted (debounced, never across a body change, $0 confirmed) and reported in sequence.
void walletSpends() {
    using sixm::larp::WalletSpends;
    using sixm::larp::SpendReports;
    WalletSpends w;
    w.server(5000);
    w.observe(1, 5000, 0);
    w.observe(1, 2000, 1000);  // a $3,000 repair
    check(w.total() == 0, "not before the wallet settles");
    w.observe(1, 2000, 1000 + WalletSpends::kSettleMs);
    check(w.total() == 3000 && w.holding(1000 + WalletSpends::kSettleMs), "a settled fall is a spend; the mirror waits for the server");
    w.server(2000);
    check(!w.holding(1000 + WalletSpends::kSettleMs + 1), "the server charged it: the mirror may write again");
    w.wrote(2500, 3000);  // the server's pay (mirror write) is never a spend
    w.observe(1, 2500, 4000);
    w.observe(1, 2500, 5000);
    check(w.total() == 3000, "SixM's own write: no spend");
    w.observe(1, 2400, 6000);  // a pickup and a purchase in the same moment: their sum
    w.observe(1, 2450, 6300);
    w.observe(1, 2450, 6300 + WalletSpends::kSettleMs);
    check(w.total() == 3050, "debounced: only the settled difference");
    w.observe(1, 2600, 8000);
    w.observe(1, 2600, 9000);
    check(w.total() == 3050, "a rise (loot, a till) is never a spend");
    w.observe(1, 0, 10000);  // a body's inventory not ready for a moment
    w.observe(1, 2600, 11000);
    w.observe(1, 2600, 12000);
    check(w.total() == 3050, "a $0 reading for a moment is no spend");
    w.observe(2, 0, 13000);  // another body
    w.observe(2, 0, 30000);
    check(w.total() == 3050, "a change of body is no spend, however long it reads $0");
    w.observe(2, 800, 31000);  // the body paid in
    w.observe(2, 800, 32000);
    w.observe(2, 0, 33000);    // spent every last dollar
    w.observe(2, 0, 33000 + WalletSpends::kZeroConfirmMs - 1);
    check(w.total() == 3050, "a fall to $0: not before kZeroConfirmMs");
    w.observe(2, 0, 33000 + WalletSpends::kZeroConfirmMs);
    check(w.total() == 3850, "then all of it is a spend");
    // The raised pocket (pocket_limit.hpp): a fall to $0 from above the game's own $20,000 is the game taking the pocket
    // (busted), not a purchase; it counts as at most $20,000, what it cost before the raise.
    WalletSpends busted;
    busted.server(100000);
    busted.observe(4, 100000, 0);
    busted.observe(4, 0, 1000);
    busted.observe(4, 0, 1000 + WalletSpends::kZeroConfirmMs);
    check(busted.total() == WalletSpends::kZeroMost, "a $100,000 pocket taken: $20,000 counted, not the whole SixM balance");
    busted.wrote(100000, 20000);  // the mirror puts the SixM cash back
    busted.observe(4, 99000, 21000);  // a $1,000 purchase from the raised pocket
    busted.observe(4, 99000, 21000 + WalletSpends::kSettleMs);
    check(busted.total() == WalletSpends::kZeroMost + 1000, "a purchase above $20,000 is counted in full");
    // 0.2.43 review fix: any other fall the game makes on its own from the raised pocket (a hospital or police fee as a
    // percentage, a mugger) counts at most $20,000 too, never the rest of the SixM balance: a fall during or just after a
    // penalty state (penalty(): dead, being arrested, faded out for a respawn or a bust).
    WalletSpends fee;
    fee.server(1000000);
    fee.observe(5, 1000000, 0);
    fee.penalty(500);              // the player died: the host reads it dead, then faded out
    fee.observe(0, 0, 600);        // dead: no readings count
    fee.penalty(9000);             // the respawn's fade
    fee.observe(5, 1000000, 9500); // back on its feet: a fresh baseline
    fee.observe(5, 900000, 10000); // 10% of a $1,000,000 pocket taken by the hospital, after the respawn
    fee.observe(5, 900000, 10000 + WalletSpends::kSettleMs);
    check(fee.total() == WalletSpends::kZeroMost, "a $100,000 hospital fee after a death: $20,000 counted, not $100,000");
    const std::uint64_t later = 9000 + WalletSpends::kPenaltyMs + 1000;
    fee.observe(5, 899990, later);
    fee.observe(5, 899990, later + WalletSpends::kSettleMs);
    check(fee.total() == WalletSpends::kZeroMost + 10, "a small purchase after it is counted in full");
    // 0.2.43 final review: a purchase is charged in full, however big (a $50,000 car part was charged $20,000).
    fee.observe(5, 849990, later + 5000);
    fee.observe(5, 849990, later + 5000 + WalletSpends::kSettleMs);
    check(fee.total() == WalletSpends::kZeroMost + 10 + 50000, "a $50,000 purchase is charged in full");
    // Two purchases within kSettleMs are one fall, charged in full too.
    fee.observe(5, 829990, later + 10000);
    fee.observe(5, 799990, later + 10000 + 500);
    check(fee.total() == WalletSpends::kZeroMost + 10 + 50000, "not before the wallet settles");
    fee.observe(5, 799990, later + 10500 + WalletSpends::kSettleMs);
    check(fee.total() == WalletSpends::kZeroMost + 10 + 50000 + 50000, "$20,000 + $30,000 within 750 ms: $50,000 in full");
    // A bust: being arrested, then the fee at the police station.
    fee.penalty(later + 20000);
    fee.observe(5, 699990, later + 20100);
    fee.observe(5, 699990, later + 20100 + WalletSpends::kSettleMs);
    check(fee.total() == 2 * WalletSpends::kZeroMost + 10 + 100000, "a $100,000 bust fee: $20,000");

    // 0.2.43 r3 review: a fall that is not a fee is charged at most the largest cash purchase (purchaseMost); a fall onto
    // exactly the game's own $20,000 is the game's clamp (SixM's raised pocket limit was lost), never charged.
    auto settle = [](WalletSpends &w, std::uint64_t ped, std::int64_t cash, std::uint64_t at) {
        w.observe(ped, cash, at);
        w.observe(ped, cash, at + WalletSpends::kSettleMs);
    };
    WalletSpends big;
    big.server(1000000);
    big.observe(6, 1000000, 0);
    settle(big, 6, 960000, 1000);  // a $40,000 purchase
    check(big.total() == 40000 && big.capped() == 0, "r3: a $40,000 purchase is charged in full");
    settle(big, 6, 960000 - WalletSpends::kPurchaseMost, 5000);
    check(big.total() == 40000 + WalletSpends::kPurchaseMost && big.capped() == 0, "r3: a purchase of exactly the largest is in full");
    std::int64_t at = 960000 - WalletSpends::kPurchaseMost;
    settle(big, 6, at - 300000, 9000);  // a mugger takes $300,000 of a raised pocket
    check(big.total() == 40000 + 2 * WalletSpends::kPurchaseMost && big.capped() == 1 && big.lastFall() == 300000 &&
              big.lastCharged() == WalletSpends::kPurchaseMost,
          "r3: a $300,000 mugging is charged at most the largest purchase, not the SixM balance");
    at -= 300000;
    settle(big, 6, at - 500, 13000);  // a pickpocket's $500: indistinguishable from a purchase, charged as one
    check(big.total() == 40000 + 2 * WalletSpends::kPurchaseMost + 500, "r3: a small theft is charged as it fell");
    at -= 500;
    // The clamp: the game rebuilt its cash item and held the wallet to $20,000.
    const auto before = big.total();
    settle(big, 6, WalletSpends::kClampAt, 17000);
    check(big.total() == before && big.clamps() == 1, "r3: a fall onto exactly $20,000 is the game's clamp: not charged");
    check(big.clamped() && !big.clamped(), "r3: the host hears of the clamp once (it raises the pocket again)");
    settle(big, 6, WalletSpends::kClampAt - 10, 21000);
    check(big.total() == before + 10, "r3: after the clamp, a $10 purchase from the $20,000 pocket is charged");
    big.wrote(at, 25000);  // the pocket raised again, the mirror writes the SixM cash back
    settle(big, 6, at, 26000);
    check(big.total() == before + 10, "r3: the mirror's write back up is no spend");
    // A clamp during a fee state is still a clamp; a fee after a death stays at most $20,000.
    big.penalty(30000);
    settle(big, 6, WalletSpends::kClampAt, 30100);
    check(big.total() == before + 10 && big.clamps() == 2, "r3: a clamp while dead or busted: not charged either");
    big.wrote(at, 32000);
    big.penalty(40000);
    settle(big, 6, at - 15000, 40100);
    check(big.total() == before + 10 + 15000, "r3: a $15,000 hospital fee after a death is charged as it fell");
    big.penalty(50000);
    settle(big, 6, at - 15000 - 200000, 50100);
    check(big.total() == before + 10 + 15000 + WalletSpends::kZeroMost, "r3: a $200,000 fee after a death: at most $20,000");
    // A wallet within the game's own pocket never clamps: a fall from $20,000 or below onto it cannot happen, and a fall
    // from below is a purchase.
    WalletSpends small;
    small.observe(7, 19000, 0);
    settle(small, 7, 18000, 1000);
    check(small.total() == 1000 && small.clamps() == 0, "r3: a purchase within the game's own pocket");
    // The largest purchase is the server's to set ("player.wallet" spend_most); 0 or less: the default.
    WalletSpends set;
    set.purchaseMost(100000);
    set.observe(8, 500000, 0);
    settle(set, 8, 420000, 1000);
    check(set.total() == 80000, "r3: spend_most $100,000: an $80,000 purchase in full");
    settle(set, 8, 220000, 5000);
    check(set.total() == 180000, "r3: spend_most $100,000: a $200,000 fall charged $100,000");
    set.purchaseMost(0);
    check(set.purchaseMost() == WalletSpends::kPurchaseMost, "r3: spend_most 0: the default");
    set.purchaseMost(5000);
    set.penalty(9000);
    settle(set, 8, 200000, 9100);
    check(set.total() == 185000, "r3: a fee is never more than the largest purchase either");

    SpendReports r;
    check(r.next(0xABC, 0, true, 1000) == "wallet-spend abc 0", "the first report: the run's baseline 0");
    check(r.next(0xABC, 0, true, 2000).empty(), "unchanged: not again before kResendMs");
    check(r.next(0xABC, 3000, true, 2100) == "wallet-spend abc 3000", "a change: at once");
    check(r.next(0xABC, 3001, true, 2150).empty(), "at most 5 a second");
    check(r.next(0xABC, 3001, true, 2300) == "wallet-spend abc 3001", "then the newest total");
    check(r.next(0xABC, 3001, true, 2300 + SpendReports::kResendMs) == "wallet-spend abc 3001", "resent: a lost report is made good");
    check(r.next(0xABC, 3001, false, 99999).empty() && r.next(0, 5, true, 99999).empty(), "off or no run: nothing");
}

// The SixM body's wallet (0.2.43 fix, wallet_seed.hpp): an NPC's "give me $1" could not be paid from a body with no wallet.
void walletSeed() {
    using S = larp::WalletSeed;
    S s;
    s.observe(0, 0, 0);
    check(!s.due(100000), "not on a SixM body: never seeded");
    s.observe(7, 0, 1000);
    check(!s.due(1000 + S::kSettleMs - 1), "the body's wallet reads $0 only just now: wait for it to settle");
    s.observe(7, 0, 1000 + S::kSettleMs);
    check(s.due(1000 + S::kSettleMs), "a SixM body with an empty wallet for kSettleMs is due a seed");
    s.paid(4000);
    check(!s.due(4500) && s.pending(), "one seed at a time");
    s.observe(7, 100, 4800);
    check(!s.pending() && s.seeds() == 1 && !s.due(5000), "the seed showed: done, nothing due");
    s.observe(7, 99, 9000);  // the NPC took $1
    check(!s.due(20000), "a wallet with money left is never seeded");
    s.observe(7, 0, 20000);  // spent the rest
    check(!s.due(20000 + S::kSettleMs), "spent to $0 again: not before kReseedMs after the last seed");
    s.observe(7, 0, 4000 + S::kReseedMs);
    check(s.due(4000 + S::kReseedMs), "spent to $0 again: seeded again after kReseedMs");
    check(s.due(20000 + S::kSettleMs, true), "sync (the player's own SixM cash): paid in again without the wait");

    S late;  // the game never books it
    late.observe(9, 0, 0);
    late.observe(9, 0, S::kSettleMs);
    check(late.due(S::kSettleMs), "due");
    late.paid(S::kSettleMs);
    late.observe(9, 0, S::kSettleMs + S::kVerifyMs + 1);
    check(!late.pending() && late.seeds() == 0, "a seed that never shows is a failure");
    check(!late.due(S::kSettleMs + S::kVerifyMs + 2), "a failure waits kRetryMs");
    std::uint64_t t = S::kSettleMs + S::kVerifyMs + 1 + S::kRetryMs;
    check(late.due(t), "retried after kRetryMs");
    late.fail(t);
    late.fail(t + S::kRetryMs);
    check(late.off() && !late.due(t + 10 * S::kRetryMs), "three failures: off for the run");

    S ready;  // an inventory not ready yet is asked again later, never counted as a failure
    ready.observe(5, 0, 0);
    for (int i = 0; i < 10; ++i) ready.later(S::kSettleMs + std::uint64_t(i) * S::kNotReadyMs);
    check(!ready.off() && ready.due(S::kSettleMs + 10 * S::kNotReadyMs), "not ready: asked again, never off");

    S swap;  // a new body starts afresh, and the old body's pending seed does not count for it
    swap.observe(1, 0, 0);
    swap.paid(S::kSettleMs);
    swap.observe(2, 50, S::kSettleMs + 10);
    check(!swap.pending() && swap.seeds() == 0, "another body's money is not the seed showing");
    swap.observe(2, 0, 20000);
    swap.observe(2, 0, 20000 + S::kSettleMs);
    check(swap.due(20000 + S::kSettleMs), "a new body with an empty wallet is seeded without waiting kReseedMs");
    swap.observe(0, 0, 30000);
    check(!swap.due(30000 + S::kSettleMs), "back on the story character: never seeded");
}

// 0.2.43 robbery earnings (server/combat_rules.hpp CashClaims, routeRise): where a rise of the game's wallet goes. A
// claimed rise (a crew member inside a place being robbed) is always the robbery's take, never NPC loot; a rise from $0
// only when the character has no SixM cash; nothing reaches both the loot credit and the take.
// 0.2.43 final review: a forwarded NPC hit names only a weapon the server knows, and its damage is capped.
void npcHitForward() {
    auto f = forwardNpcHit(0x1B06D571u, true, 25);
    check(f.weapon == 0x1B06D571u && f.damage == 25, "a known weapon and its damage go as they are");
    f = forwardNpcHit(0xDEADBEEFu, false, 25);
    check(f.weapon == 0 && f.damage == 25, "an unknown hash goes as 0 (the game's unarmed)");
    f = forwardNpcHit(0x1B06D571u, true, 100000);
    check(f.damage == maxForwardedNpcDamage, "the damage is capped per report");
    check(forwardNpcHit(1, true, -5).damage == 0, "never negative");
}

// 0.2.43 final review (findings 4 and 5): the game module's NPC reports, limited per session and NPC with bursts.
void npcRate() {
    using L = NpcReportLimits;
    L l;
    // Two officers' hits in one flush (client/npc_combat.hpp flush, same moment): both pass. Before, one npc-hit per
    // session every 50 ms dropped the second.
    check(l.take("1", L::hit, 501, 1000) && l.take("1", L::hit, 502, 1000), "two NPCs' hits of one flush both pass");
    // A burst on one NPC passes, a stream does not; it refills.
    int burst = 1;  // 501 took one already
    while (l.take("1", L::hit, 501, 1000)) ++burst;
    check(burst == int(L::perNpc[L::hit].burst), "a burst of hits on one NPC: up to its bucket");
    check(!l.take("1", L::hit, 501, 1000), "then too frequent");
    check(l.take("1", L::hit, 501, 1100), "100 ms later: two more (20 a second)");
    // A body: ragdoll then dead within moments; the death is never refused (BodyWatch sends it once).
    check(l.take("1", L::body, 700, 2000) && l.take("1", L::body, 700, 2001), "ragdoll then dead at once: both");
    for (int i = 0; i < 20; ++i) (void)l.take("1", L::body, 700, 2002);
    check(!l.take("1", L::body, 700, 2003), "a stream of body reports on one NPC is cut");
    check(l.take("1", L::body, 700, 2003, true), "but a change to dead always passes");
    // The key is the parsed NPC id: npc-engage per NPC, npc-adopt per robbery site, npc-release per NPC (before, adopt and
    // release had no limit at all and the body key was the raw entity text).
    check(l.take("1", L::engage, 9, 3000) && l.take("1", L::engage, 10, 3000), "engages of two NPCs at once");
    int adopts = 0;
    for (int i = 0; i < 10; ++i) adopts += l.take("1", L::adopt, 0xABCD1234u, 4000);
    check(adopts == int(L::perNpc[L::adopt].burst), "npc-adopt is limited per site");
    int releases = 0;
    for (int i = 0; i < 10; ++i) releases += l.take("1", L::release, 77, 4000);
    check(releases == int(L::perNpc[L::release].burst), "npc-release is limited per NPC");
    // One session cannot get a fresh burst by naming a new NPC each time: its own bucket over all of them.
    L s;
    int distinct = 0;
    for (std::uint64_t e = 1; e <= 200; ++e) distinct += s.take("2", L::hit, e, 5000);
    check(distinct == int(L::perSession.burst), "new ids every time: the session's bucket holds");
    check(s.take("3", L::hit, 1, 5000), "another session has its own");
    // Memory: at most maxKeys NPCs per session; idle ones are dropped first; all of it goes when the session leaves.
    L m;
    for (std::uint64_t e = 0; e < L::maxKeys; ++e) (void)m.take("4", L::engage, e, std::uint64_t(e) * 100);
    check(m.keys("4") == L::maxKeys, "maxKeys remembered");
    check(m.take("4", L::engage, 999999, 10000000) && m.keys("4") <= L::maxKeys, "a new one later: the idle ones made room");
    L flood;
    int deaths = 0;
    for (std::uint64_t e = 0; e < 1000; ++e) deaths += flood.take("6", L::body, e, 1000, true);
    check(deaths == 1000 && flood.keys("6") == L::maxKeys, "1,000 deaths at once all pass; memory stops at maxKeys NPCs");
    check(!flood.take("6", L::body, 5000, 1000), "a new non-final body report then waits");
    m.forget("4");
    check(m.keys("4") == 0 && m.sessions() == 0, "forgotten on disconnect");
    // Logs: the first 20 per session and kind, then one in 50.
    L g;
    int written = 0;
    for (int i = 0; i < 1000; ++i) written += g.logDue("5", L::hit);
    check(written == 20 + 19, "a stream of npc_hit lines: the first 20, then the 51st, 101st ... 951st");
    check(g.logged("5", L::hit) == 1000 && g.logged("5", L::body) == 0, "counted per kind");
}

void riseRouting() {
    using O = LootBook::Outcome;
    using R = sixm::combat::RiseRoute;
    sixm::combat::CashClaims claims;
    claims.claim("s1", 5000, 1000);
    check(claims.claimed("s1", 5999) && !claims.claimed("s1", 6000), "a claim lasts its time");
    check(!claims.claimed("s2", 2000), "another session is not claimed");
    claims.claim("s1", 999999, 1000);
    check(claims.claimed("s1", 60999) && !claims.claimed("s1", 61000), "at most 60 s");
    claims.claim("s1", 0, 2000);
    check(!claims.claimed("s1", 2000), "0 releases");
    claims.claim("s1", 5000, 3000);
    claims.forget("s1");
    check(!claims.claimed("s1", 3000) && claims.size() == 0, "forgotten with the session");

    const O all[] = {O::tooFrequent, O::baseline, O::noLoot, O::off, O::fromZero, O::noKillData, O::noKill, O::tooLarge, O::credit};
    for (const O o : all) {
        const auto unclaimed = sixm::combat::routeRise(o, false, false);
        const auto claimed = sixm::combat::routeRise(o, true, false);
        const bool none = o == O::tooFrequent || o == O::baseline || o == O::noLoot || o == O::fromZero;
        check(none ? claimed.kind == R::nothing : claimed.kind == R::resources && std::string(claimed.outcome) == "claimed",
              "claimed: every rise is the robbery's, never NPC loot");
        check(o == O::credit ? unclaimed.kind == R::loot : none ? unclaimed.kind == R::nothing : unclaimed.kind == R::resources,
              "unclaimed: loot is loot, the rest goes to resources as before, loot off included");
    }
    check(std::string(sixm::combat::routeRise(O::off, false, false).outcome) == "loot-off", "with [combat.loot] off resources still hear it");
    check(sixm::combat::routeRise(O::fromZero, true, true).kind == R::resources, "from $0 with no SixM cash: a grab into an empty pocket");
    check(sixm::combat::routeRise(O::fromZero, false, true).kind == R::nothing, "from $0 unclaimed: nothing (a body's wallet coming back)");

    // The whole path with the mirror and the hold while robbing (wallet_mirror.hpp; review's due holdDown): a till paid in
    // four grants right after a kill of the clerk, while claimed, reaches the take once and NPC loot never.
    Config c = enabled();
    c.lootKillWindowMs = 60000;
    LootBook book;
    book.salt(3);
    sixm::larp::WalletMirror mirror;
    std::int64_t game = 100, server = 5000, take = 0, loot = 0;
    std::uint64_t t = 1000;
    int killsSeen = 0;
    auto pass = [&](std::uint64_t dt, bool robbing, bool claim) {
        t += dt;
        mirror.observe(game, t);
        if (mirror.due(server, 1000000000, t, 1000000000, robbing)) {
            const std::int64_t before = game;
            game = sixm::larp::WalletMirror::target(server, 1000000000, 1000000000);
            mirror.wrote(before, game, t);
            mirror.observe(game, t);
        }
        const auto d = book.observe(c, "r", {mirror.counted(game), killsSeen, 0}, false, t);
        const auto route = sixm::combat::routeRise(d.outcome, claim, false);
        if (route.kind == R::loot) { loot += d.rise; book.credited(c, "r"); server += d.rise; }
        if (route.kind == R::resources && claim) take += d.rise;
    };
    for (int i = 0; i < 4; ++i) pass(1000, false, false);
    check(game == 5000, "mirrored");
    killsSeen = 1;  // the clerk
    pass(1000, false, false);
    const int grants[] = {450, 300, 110, 15};  // the till's own grants (ROBBERIES.md, traced 2026-12-05)
    for (const int g : grants) { game += g; pass(300, true, true); }
    for (int i = 0; i < 4; ++i) pass(1000, true, true);
    check(take == 875 && loot == 0 && game == 5875 && server == 5000, "the till: $875 to the take, on screen, none as NPC loot");
    server += take;  // the escape's grant (one member)
    for (int i = 0; i < 4; ++i) pass(1000, false, false);
    check(server == 5875 && game == 5875 && take == 875 && loot == 0, "paid once: the server's cash and the pocket agree");
    // Busted: the take is lost and the pocket comes back down to the server's cash.
    game += 300;
    pass(1000, true, true);
    check(take == 1175 && loot == 0, "the grab reached the take (which the arrest forfeits: online.robberies pays nothing)");
    for (int i = 0; i < 4; ++i) pass(1000, false, false);
    check(game == server && server == 5875, "a forfeited grab is written back down, nothing credited");

    // The pocket limit not raised (robbery_room.hpp): $20,000 or more of SixM cash fills the game's own $20,000 pocket and
    // no grab could register. While robbing the wallet is written down to a float (SixM's own write: no fall reported),
    // every grab rises from there, and after the robbery the mirror puts the SixM cash back.
    using sixm::larp::RobberyRoom;
    check(RobberyRoom::lowerTo(20000, 20000, true) == RobberyRoom::kFloat, "full pocket while robbing: room");
    check(RobberyRoom::lowerTo(20000, 1000000000, true) < 0, "the raise holds: nothing to do (the grabs stay on screen)");
    check(RobberyRoom::holdsMirror(20000, true) && !RobberyRoom::holdsMirror(1000000000, true) && !RobberyRoom::holdsMirror(20000, false),
          "the mirror waits only while robbing with the game's own pocket");
    check(RobberyRoom::lowerTo(20000, 20000, false) < 0 && RobberyRoom::lowerTo(RobberyRoom::kLowerAt - 1, 20000, true) < 0, "not robbing, or room left");
    {
        LootBook b2;
        b2.salt(5);
        sixm::larp::WalletMirror m2;
        const std::int64_t pocket = RobberyRoom::kStock, cap = 1000000000;
        std::int64_t g = 900, srv = 80000, take2 = 0, loot2 = 0;
        std::uint64_t t2 = 1000;
        auto step2 = [&](std::uint64_t dt, bool robbing) {
            t2 += dt;
            m2.observe(g, t2);
            if (const auto room = RobberyRoom::lowerTo(g, pocket, robbing); room >= 0 && m2.due(room, cap, t2, pocket)) {
                const std::int64_t before = g;
                g = room;
                m2.wrote(before, g, t2);
                m2.observe(g, t2);
            } else if (!RobberyRoom::holdsMirror(pocket, robbing) && m2.due(srv, cap, t2, pocket, robbing)) {
                const std::int64_t before = g;
                g = sixm::larp::WalletMirror::target(srv, cap, pocket);
                m2.wrote(before, g, t2);
                m2.observe(g, t2);
            }
            const auto d = b2.observe(c, "q", {m2.counted(g), 0, 0}, false, t2);
            const auto route = sixm::combat::routeRise(d.outcome, robbing, false);
            if (route.kind == R::loot) loot2 += d.rise;
            if (route.kind == R::resources && robbing) take2 += d.rise;
        };
        for (int i = 0; i < 4; ++i) step2(1000, false);
        check(g == 20000, "the SixM cash above $20,000: a full pocket");
        for (int i = 0; i < 4; ++i) step2(1000, true);
        check(g == RobberyRoom::kFloat && take2 == 0, "room made, nothing reported as taken or spent");
        // A grab every 3 s (a case smashed, a stack picked up): the pocket is written down in the pauses (1.5 s settled).
        for (int i = 0; i < 30; ++i) {
            check(g + 2500 <= pocket, "every grab fits in the pocket");
            g += 2500;
            step2(1000, true); step2(1000, true); step2(1000, true);
        }
        for (int i = 0; i < 4; ++i) step2(1000, true);
        check(take2 == 75000 && loot2 == 0, "thirty $2,500 stacks all register: $75,000 to the take");
        srv += take2;
        for (int i = 0; i < 4; ++i) step2(1000, false);
        check(g == 20000 && take2 == 75000 && loot2 == 0, "after the robbery the pocket shows the SixM cash (capped at $20,000), no double count");
    }
}

void lootRules() {
    // NPC loot (0.2.42 hardening, server/combat_rules.hpp LootBook): a wallet rise is credited only after a recent NPC kill
    // of the player's; a death, a respawn, a new body, a reconnect start a new baseline; the limits are the server's.
    Config c = enabled();
    c.lootKillWindowMs = 60000;
    c.lootPickupsPerKill = 1;
    using O = LootBook::Outcome;
    LootBook book;
    book.salt(7);
    auto see = [&](std::int64_t cash, int kills, int body, std::uint64_t now, bool dead = false) {
        return book.observe(c, "s1", {cash, kills, body}, dead, now);
    };
    check(see(500, 3, 0, 1000).outcome == O::baseline, "the first report only sets the baseline (kills before it allow nothing)");
    check(see(520, 3, 0, 1300).outcome == O::tooFrequent, "at most one report in 400 ms");
    check(see(620, 3, 0, 2000).outcome == O::noKill, "a rise with no NPC kill (an ATM, a saved game, a trainer) is not loot");
    check(see(620, 4, 0, 3000).outcome == O::noLoot, "a kill alone credits nothing");
    auto d = see(740, 4, 0, 4000);
    check(d.outcome == O::credit && d.from == 620 && d.rise == 120, "the pickup right after the kill is loot");
    check(d.key == "7.1:4:740", "its request key: the baseline token, the kill count and the wallet (no time)");
    book.credited(c, "s1");
    check(see(860, 4, 0, 5000).outcome == O::noKill, "one pickup per kill (pickups_per_kill 1)");
    check(see(860, 5, 0, 6000).outcome == O::noLoot && see(10860, 5, 0, 7000).outcome == O::tooLarge,
          "a rise above max_per_pickup after a kill is not one pickup");
    check(see(100, 5, 0, 8000).outcome == O::noLoot, "spending moves the baseline");
    check(see(100, 6, 0, 9000).outcome == O::noLoot && see(200, 6, 0, 70000).outcome == O::noKill,
          "a pickup later than kill_window_s after the kill is not loot");
    // Several kills allow several pickups, at most five kills' worth.
    see(200, 9, 0, 71000);
    for (int i = 0; i < 3; ++i) {
        check(see(300 + 100 * i, 9, 0, 72000 + 1000 * i).outcome == O::credit, "three kills, three pickups");
        book.credited(c, "s1");
    }
    check(see(600, 9, 0, 75000).outcome == O::noKill, "and no fourth");
    see(600, 110, 0, 76000);
    check(book.allowance("s1") == 0, "a jump of more than 100 kills is not believed");
    see(600, 3, 0, 77000);
    check(book.allowance("s1") == 0, "a lower count (the game module restarted) allows nothing");
    see(600, 4, 0, 78000);
    check(book.allowance("s1") == 1, "the next kill after a restarted count does");
    // A body change (creator, appearance, story character switch, reload, revival): new baseline, the kills' allowance gone.
    d = see(0, 4, 1, 79000);
    check(d.outcome == O::baseline && d.bodyReset && book.allowance("s1") == 0, "another ped epoch starts a new baseline");
    see(0, 5, 1, 80000);
    check(see(600, 5, 1, 81000).outcome == O::fromZero, "a wallet that read 0 (the creator's body) coming back is not loot");
    // 0.2.49: at exactly $0 every pickup was lost. A wallet that has read 0 for a while in this body is an empty pocket: a rise
    // after a kill made meanwhile may be credited (the caller checks the server's own cash); a loading one never.
    {
        Config z = c;
        LootBook pocket;
        pocket.salt(9);
        auto at = [&](std::int64_t cash, int kills, int body, std::uint64_t now, bool dead = false) {
            return pocket.observe(z, "z", {cash, kills, body}, dead, now);
        };
        check(at(0, 0, 0, 1000).outcome == O::baseline, "joined with nothing");
        for (std::uint64_t t = 4000; t <= 13000; t += 3000) at(0, 0, 0, t);
        check(at(0, 1, 0, 14000).outcome == O::noLoot, "a kill");
        auto p = at(45, 1, 0, 15000);
        check(p.outcome == O::fromZero && p.emptyPocket && p.rise == 45 && p.key == "9.1:1:45", "its cash, picked up with an empty pocket");
        pocket.credited(z, "z");
        check(at(90, 1, 0, 16000).outcome == O::noKill, "one pickup per kill here too");
        // Spent back to 0: a kill from before that does not count, one after it does, once the 0 has stood.
        at(90, 2, 0, 17000);
        at(0, 2, 0, 18000);
        check(!at(50, 2, 0, 29000).emptyPocket, "a kill from before the wallet was empty allows nothing");
        at(0, 2, 0, 30000);
        at(0, 3, 0, 31000);
        check(!at(50, 3, 0, 32000).emptyPocket, "a wallet at 0 for two seconds may be coming back");
        at(0, 3, 0, 33000);
        at(0, 4, 0, 44000);
        check(!at(2001, 4, 0, 45000).emptyPocket, "more than one pickup gives is not one");
        at(0, 4, 0, 46000);
        check(!at(50, 4, 0, 58000).emptyPocket, "no new kill: an ATM, a trainer");
        // A new body, a respawn, a reset and a death start over.
        at(0, 5, 0, 59000);
        at(0, 5, 0, 70000);
        at(0, 5, 1, 71000);
        at(0, 6, 1, 72000);
        check(!at(500, 6, 1, 73000).emptyPocket, "another body: its wallet comes back late, right after a kill");
        at(0, 6, 1, 74000);
        at(0, 6, 1, 85000);
        pocket.reset("z");
        at(0, 6, 1, 86000);
        at(0, 7, 1, 87000);
        check(!at(500, 7, 1, 88000).emptyPocket, "a respawn or an appearance change: the same");
        at(0, 7, 1, 89000);
        at(0, 7, 1, 100000, true);
        at(0, 8, 1, 101000);
        at(0, 9, 1, 102000);
        check(!at(500, 9, 1, 103000).emptyPocket, "and a death");
        z.lootRequireKill = false;
        at(0, 9, 1, 104000);
        check(!at(50, 9, 1, 120000).emptyPocket, "require_kill = false still wants a kill at $0");
        LootBook old;
        old.observe(z, "o", {0, -1, -1}, false, 1000);
        check(!old.observe(z, "o", {50, -1, -1}, false, 20000).emptyPocket, "and a game that reports kills");
        z.lootRequireKill = true;
        z.lootEnabled = false;
        at(0, 10, 1, 121000);
        at(0, 11, 1, 132000);
        p = at(50, 11, 1, 133000);
        check(p.outcome == O::off && !p.emptyPocket, "loot off: nothing");
    }
    // Death: nothing while dead, and the kills before it allow nothing after it.
    see(600, 6, 1, 82000);
    check(book.allowance("s1") > 0, "a kill");
    check(see(650, 6, 1, 83000, true).outcome == O::baseline && book.allowance("s1") == 0, "dead: the wallet only sets the baseline");
    check(see(700, 7, 1, 84000, true).outcome == O::baseline && book.allowance("s1") == 0, "kills while dead allow nothing");
    check(see(700, 7, 1, 85000).outcome == O::baseline, "the first report after death is a baseline");
    check(see(760, 7, 1, 86000).outcome == O::noKill, "own dropped cash picked up after death is not loot");
    // Respawn, the creator, a character switch, the client declaring itself again: the server resets the book.
    see(760, 8, 1, 87000);
    check(book.reset("s1") && book.allowance("s1") == 0, "a respawn resets the baseline and the allowance");
    check(see(900, 8, 1, 88000).outcome == O::baseline, "after a reset the next report is a baseline");
    // Reconnect: the session is forgotten; a new one starts with a baseline and the old kills count for nothing.
    see(900, 9, 1, 89000);
    book.forget("s1");
    check(see(1000, 9, 1, 90000).outcome == O::baseline, "a reconnect starts with a baseline");
    check(see(1100, 9, 1, 91000).outcome == O::noKill, "and kills from before it allow nothing");
    check(see(1100, 10, 1, 92000).outcome == O::noLoot, "a kill after the reconnect");
    check(see(1200, 10, 1, 93000).outcome == O::credit, "allows its pickup");
    book.credited(c, "s1");
    check(see(1200, 10, 1, 94000).outcome == O::noLoot, "and a retried report of the same wallet is no rise");
    // A different token per baseline: a pickup after a new baseline never shares a key with an earlier one.
    book.forget("s2");
    auto a = book.observe(c, "s2", {100, 0, 0}, false, 1000);
    book.observe(c, "s2", {100, 1, 0}, false, 2000);
    auto k1 = book.observe(c, "s2", {200, 1, 0}, false, 3000).key;
    book.reset("s2");
    book.observe(c, "s2", {100, 2, 0}, false, 4000);
    book.observe(c, "s2", {100, 3, 0}, false, 5000);
    auto k2 = book.observe(c, "s2", {200, 3, 0}, false, 6000).key;
    check(a.outcome == O::baseline && !k1.empty() && !k2.empty() && k1 != k2, "each baseline has its own token");
    // A game that reports no kills (record version 1): its rises are never loot.
    check(book.observe(c, "s3", {100, -1, -1}, false, 1000).outcome == O::baseline &&
              book.observe(c, "s3", {200, -1, -1}, false, 2000).outcome == O::noKillData,
          "a game without kill data is never credited");
    // require_kill = false: any rise within the limits (the fallback for a game whose kill reading fails).
    Config any = c;
    any.lootRequireKill = false;
    LootBook loose;
    loose.observe(any, "s", {100, -1, -1}, false, 1000);
    check(loose.observe(any, "s", {200, -1, -1}, false, 2000).outcome == O::credit, "require_kill false credits a rise");
    Config off = c;
    off.lootEnabled = false;
    LootBook none;
    none.observe(off, "s", {100, 0, 0}, false, 1000);
    none.observe(off, "s", {100, 1, 0}, false, 2000);
    check(none.observe(off, "s", {200, 1, 0}, false, 3000).outcome == O::off, "enabled = false: nothing");
    // The loot float (0.2.42 fix, test 2026-12-16): a story wallet at the game's $20,000 cap never rises, so no
    // pickup was ever seen. The game module lowers it to a small float and reports its own count (the wallet plus what it
    // took out: adapters/larp/wallet_float.hpp), so the lowering sends nothing new; a raw drop (a stale count) only moves
    // the baseline. Either way the story cash is never converted and the next pickup after a kill is a rise.
    LootBook flt;
    auto f = [&](std::int64_t cash, int kills, std::uint64_t now) { return flt.observe(c, "f", {cash, kills, 0}, false, now).outcome; };
    check(f(20000, 0, 1000) == O::baseline, "a full story wallet at join only sets the baseline (never converted)");
    check(f(20000, 1, 2000) == O::noLoot, "a kill; the lowering to the float leaves the count at 20000");
    check(f(20060, 1, 3000) == O::credit, "the next pickup is a rise of the count");
    flt.credited(c, "f");
    check(f(100, 1, 4000) == O::noLoot, "a raw drop to the float is never credited");
    check(f(100, 2, 5000) == O::noLoot && f(180, 2, 6000) == O::credit, "and the pickup after it is a rise");
    // The limits: what the ledger says was credited in the last hour and day (it survives a restart).
    c.lootMaxHour = 10000;
    c.lootMaxDay = 50000;
    check(LootBook::room(c, 0, 0) == 10000, "a fresh character may loot max_per_hour");
    check(LootBook::room(c, 9950, 9950) == 50, "the hour's room");
    check(LootBook::room(c, 10000, 10000) == 0 && LootBook::room(c, 12000, 12000) == 0, "the hour is full");
    check(LootBook::room(c, 0, 49980) == 20 && LootBook::room(c, 0, 50000) == 0, "the day is full");
}

#ifdef SIXM_TEST_LARP_CHANNEL
std::string event(const std::string &name, const std::string &data) {
    return R"({"t":"event","name":")" + name + R"(","script":false,"data":)" + data + "}";
}

// 0.2.43 shared robberies (robbery_channel.hpp): the server's notices -> the directive the game module reads; the
// game module's robbery-site record -> "rob-site" commands, only while the server has robberies on.
void robberyReports() {
    using sixm::larp::RobberyDirectiveV1;
    using sixm::larp::RobberyObservation;
    auto script = [](const std::string &name, const std::string &data) {
        return R"({"t":"event","name":")" + name + R"(","script":true,"data":)" + data + "}";
    };
    sixm::larp::RobberyReports rr;
    RobberyObservation rec{};
    rec.version = RobberyObservation::currentVersion;
    rec.pid = 7, rec.epoch = 5, rec.interval = 2, rec.stamp = 1000, rec.site = 0xABCD1234u, rec.flags = 1u << 3;
    rr.take(rec, 7, 5, 2, 1000);
    check(rr.next(1000).empty(), "nothing while the server has robberies off");
    check(rr.notice(script("online.robbery.config", R"({"enabled":true})"), 1000) && rr.enabled(), "robberies on");
    check(!rr.notice(script("online.robbery.config", R"({"enabled":true})"), 1000), "no change, no write");
    check(rr.next(1000) == "rob-site abcd1234 00000008", "the site and the robbing flag");
    check(rr.next(1500).empty(), "a repeat waits");
    check(rr.next(6100) == "rob-site abcd1234 00000008", "repeated every 5 s while flagged");
    rec.flags = 0, rec.stamp = 7000;
    rr.take(rec, 7, 5, 2, 7000);
    check(rr.next(7200) == "rob-site abcd1234 00000000", "the flag gone is reported once");
    // 0.2.43 robbery earnings: the interior the player stands in rides along (the server finds the place's kind by it).
    rec.flags = 1u << 3, rec.interior = 0xC344D3AAu, rec.stamp = 8000;
    rr.take(rec, 7, 5, 2, 8000);
    check(rr.next(8300) == "rob-site abcd1234 00000008 c344d3aa", "the interior as a fourth word");
    rec.interior = 0x09D182E1u, rec.stamp = 8400;
    rr.take(rec, 7, 5, 2, 8400);
    check(rr.next(9400) == "rob-site abcd1234 00000008 09d182e1", "another interior at the same site is reported");
    rec.interior = 0, rec.flags = 0, rec.stamp = 8500;
    rr.take(rec, 7, 5, 2, 8500);
    check(rr.next(10500) == "rob-site abcd1234 00000000", "no interior: three words (an older server reads them alike)");
    RobberyObservation older = rec;
    older.version = 1;
    older.stamp = 8600, older.flags = 8;
    rr.take(older, 7, 5, 2, 8600);
    check(rr.next(11600).empty(), "a record of another version is not read");
    rec.site = 0, rec.stamp = 9000;
    rr.take(rec, 7, 5, 2, 9000);
    check(rr.next(12000).empty() && rr.next(15000).empty(), "no site: nothing");
    RobberyObservation stale = rec;
    stale.stamp = 1000, stale.site = 0x11u, stale.flags = 8;
    rr.take(stale, 7, 5, 2, 9000);
    check(rr.next(16000).empty(), "a stale record is ignored");
    // The directive: other players' robberies near this player.
    check(rr.notice(script("online.robbery.state", R"({"site":2882343476,"phase":"active","place":"x"})"), 2000), "a robbery");
    auto d = rr.directive(2000);
    check(d.enabled == 1 && d.count >= 1, "the site is listed");
    const RobberyDirectiveV1::Site *s = nullptr;
    for (std::uint32_t k = 0; k < d.count; ++k) if (d.sites[k].site == 0xABCD1234u) s = &d.sites[k];
    check(s && s->phase == RobberyDirectiveV1::active, "active");
    const auto serial = s->serial;
    check(!rr.notice(script("online.robbery.state", R"({"site":2882343476,"phase":"active"})"), 2100), "the same phase: no change");
    check(rr.notice(script("online.robbery.state", R"({"site":2882343476,"phase":"ended"})"), 2200), "ended");
    d = rr.directive(2200);
    for (std::uint32_t k = 0; k < d.count; ++k) if (d.sites[k].site == 0xABCD1234u) s = &d.sites[k];
    check(s->phase == RobberyDirectiveV1::ended && s->serial > serial, "a new serial for the change");
    check(!rr.notice(script("online.robbery.state", R"({"site":0,"phase":"active"})"), 2300), "site 0 (unknown) is skipped");
    check(!rr.notice(script("online.robbery.state", R"({"site":5,"phase":"bogus"})"), 2300), "an unknown phase is skipped");
    for (int k = 0; k < 12; ++k)
        (void)rr.notice(script("online.robbery.state", R"({"site":)" + std::to_string(100 + k) + R"(,"phase":"active"})"), 3000);
    check(rr.directive(3000).count == 8, "at most eight sites");
    check(rr.directive(3000).valid(3000) && !rr.directive(3000).valid(20000), "stamped: a stale directive is invalid");
    check(rr.notice(script("online.robbery.config", R"({"enabled":false})"), 4000) && rr.directive(4000).count == 0, "off clears it");
    rr.disconnect();
    check(!rr.enabled() && rr.directive(5000).count == 0, "a disconnect forgets the server's word");

    // 0.2.43 r4 (test 2026-12-18): the server tells a crew member the robbery is theirs ("member"), so their game
    // never sounds its own site's alarm as another player's (the robbing bit was 0 and the game alarmed itself).
    sixm::larp::RobberyReports m;
    check(m.notice(script("online.robbery.config", R"({"enabled":true})"), 100), "r4: on");
    auto siteOf = [](const RobberyDirectiveV1 &dir, std::uint32_t hash) -> const RobberyDirectiveV1::Site * {
        for (std::uint32_t k = 0; k < dir.count; ++k) if (dir.sites[k].site == hash) return &dir.sites[k];
        return nullptr;
    };
    check(m.notice(script("online.robbery.state", R"({"site":3454993651,"phase":"active","member":true})"), 200), "r4: a member's notice");
    const auto *own = siteOf(m.directive(200), 0xCDEF04F3u);
    check(own && own->phase == RobberyDirectiveV1::active && own->mine == 1, "r4: the player's own robbery");
    check(!m.notice(script("online.robbery.state", R"({"site":3454993651,"phase":"active"})"), 300) &&
              siteOf(m.directive(300), 0xCDEF04F3u)->mine == 1, "r4: the broadcast after the HUD never takes it back");
    check(m.notice(script("online.robbery.state", R"({"site":3454993651,"phase":"escape"})"), 400) &&
              siteOf(m.directive(400), 0xCDEF04F3u)->mine == 1, "r4: still theirs in the escape");
    check(m.notice(script("online.robbery.state", R"({"site":3454993651,"phase":"ended"})"), 500), "r4: ended");
    check(m.notice(script("online.robbery.state", R"({"site":3454993651,"phase":"active"})"), 600) &&
              siteOf(m.directive(600), 0xCDEF04F3u)->mine == 0, "r4: a later robbery there by someone else: not theirs");
    check(m.notice(script("online.robbery.state", R"({"site":3454993651,"phase":"active","member":true})"), 700) &&
              siteOf(m.directive(700), 0xCDEF04F3u)->mine == 1, "r4: joining it (walked in): theirs from then on");
    check(m.notice(script("online.robbery.state", R"({"site":1,"phase":"active"})"), 800) && siteOf(m.directive(800), 1u)->mine == 0,
          "r4: a bystander's notice (an older server too): another player's robbery");
    // The interior is repeated every 5 s while the player stands in one at a site (the server's proof lasts 15 s).
    RobberyObservation in{};
    in.version = RobberyObservation::currentVersion;
    in.pid = 7, in.epoch = 5, in.interval = 2, in.stamp = 1000, in.site = 0x5EED2001u, in.interior = 0x926689DCu;
    m.take(in, 7, 5, 2, 1000);
    check(m.next(1000) == "rob-site 5eed2001 00000000 926689dc", "r4: inside a store at its site");
    check(m.next(3000).empty(), "r4: no repeat before 5 s");
    in.stamp = 6000;
    m.take(in, 7, 5, 2, 6000);
    check(m.next(6000) == "rob-site 5eed2001 00000000 926689dc", "r4: repeated every 5 s while inside");
    in.interior = 0, in.stamp = 7000;
    m.take(in, 7, 5, 2, 7000);
    check(m.next(7000) == "rob-site 5eed2001 00000000", "r4: stepping outside is reported");
    in.stamp = 13000;
    m.take(in, 7, 5, 2, 13000);
    check(m.next(13000).empty(), "r4: outdoors at a site with no flag: no repeat (as before)");
}

void walletReports() {
    // [economy] game_wallet: the server's "player.wallet" into the presentation record, and the client's report of the
    // game module's record ("wallet-observed").
    Presentation p;
    p.setSession(7);
    const auto &r = p.record();
    check(r.walletMode == 0 && r.walletCap == 20000, "off until the server says");
    check(p.apply(event("player.wallet", R"({"mode":"mirror","cap":15000,"bank":false})"), 100) && r.walletMode == 2 &&
              r.walletCap == 15000 && r.walletBank == 1, "mirror, its cap; BuckMe is read whenever the wallet is");
    check(p.apply(event("player.wallet", R"({"mode":"sync","cap":1000000000})"), 100) && r.walletMode == 3 && r.walletCap == 1000000000,
          "sync with the Online cap: the game module raises the pocket for it (pocket_limit.hpp)");
    check(p.apply(event("player.wallet", R"({"mode":"read","cap":2000000000})"), 100) && r.walletMode == 1 && r.walletCap == 20000,
          "read; a cap above $1 billion is refused (the game's $20,000)");
    check(r.walletSpendMost == 0, "r3: no spend_most: the game module's own largest purchase");
    check(p.apply(event("player.wallet", R"({"mode":"sync","cap":1000000000,"spend_most":75000})"), 100) && r.walletSpendMost == 75000,
          "r3: spend_most: the largest fall charged as one purchase");
    check(p.apply(event("player.wallet", R"({"mode":"sync","cap":1000000000,"spend_most":0})"), 100) && r.walletSpendMost == 0,
          "r3: spend_most out of range: the default");
    sixm::larp::WalletReports reports;
    sixm::larp::WalletObservation o{};
    o.cash = 14200;
    o.bank = 51000;
    o.state = sixm::larp::WalletObservation::mirroring;
    check(reports.next(o, false, 1000).empty(), "nothing while the server does not ask");
    check(reports.next(o, true, 1000) == "wallet-observed 14200 51000 on", "the report: cash, BuckMe, the mirror's state");
    check(reports.next(o, true, 1500).empty(), "at most once a second");
    check(reports.next(o, true, 5000).empty(), "nothing new: nothing sent");
    o.cash = 14450;
    check(reports.next(o, true, 5000) == "wallet-observed 14450 51000 on", "a change is sent");
    check(reports.next(o, true, 36000) == "wallet-observed 14450 51000 on", "and every 30 s anyway");
    o.cash = -1;
    o.state = sixm::larp::WalletObservation::unsupported;
    check(reports.next(o, true, 37000) == "wallet-observed -1 51000 unsupported", "an unreadable wallet is -1");
}

void presentationNotices() {
    Presentation p;
    p.setSession(7);
    check(p.apply(event("player.combat", R"({"regen":true,"pvp":true})"), 100), "combat rules");
    const auto &r = p.record();
    check((r.combatFlags & PresentationRecord::combatOn) && (r.combatFlags & PresentationRecord::serverRegen), "flags");
    check(!(r.combatFlags & PresentationRecord::lootFloat), "no loot float unless the server credits loot");
    check(p.apply(event("player.combat", R"({"regen":true,"pvp":true,"loot":true})"), 100) && (r.combatFlags & PresentationRecord::lootFloat),
          "loot credited: the game keeps its wallet at the float");
    // The server's cash for the HUD (0.2.42 loot fix): the money shown in SixM Online.
    check(r.serverCash == -1, "the server's cash is unknown at first");
    check(p.apply(event("wallet.changed", R"({"cash":1250,"bank":30})"), 110) && r.serverCash == 1250, "wallet.changed sets it");
    check(!p.apply(event("wallet.changed", R"({"cash":1250,"bank":40})"), 120), "the same cash changes nothing");
    check(!p.apply(event("wallet.changed", R"({"bank":40})"), 120) && r.serverCash == 1250, "a notice without cash is refused");
    check(p.apply(event("wallet.changed", R"({"cash":1310,"bank":40})"), 130) && r.serverCash == 1310, "a loot credit raises it");
    check(p.apply(event("player.wanted", R"({"level":3,"was":0,"source":"shared","origin":"Alex","reason":""})"), 200), "shared wanted");
    check(r.wantedLevel == 3 && r.wantedShared && !r.wantedClear && r.wantedSerial == 1, "shared level recorded");
    check(std::string(r.notes[0].text).find("Alex") != std::string::npos, "a note names the origin");
    check(std::string(r.notes[0].text) == "Wanted: you are with Alex", "a player's shared stars");
    {
        Presentation raised;
        check(raised.apply(event("player.wanted", R"({"level":2,"was":0,"source":"shared","origin":"street deal","label":true,"reason":""})"), 200) &&
                  std::string(raised.record().notes[0].text) == "Wanted: street deal", "a resource's raise says what for, not with whom");
    }
    check(p.apply(event("player.wanted", R"({"level":0,"was":3,"source":"cleared","origin":"","reason":"origin-cleared"})"), 300), "clear");
    check(r.wantedLevel == 0 && r.wantedClear && r.wantedClearBelow == 3 && r.wantedSerial == 2, "a clear keeps what was cleared");
    check(!p.apply(event("player.wanted", R"({"level":9})"), 300) && r.wantedSerial == 2, "a level out of range is refused");
    check(p.apply(event("player.died", R"({"cause":"weapon","deaths":1,"killer":"Sam"})"), 1000), "death");
    check(r.deathSerial == 1 && r.deathStamp == 1000 && std::string(r.killer) == "Sam" && !r.respawnedAt, "death recorded with the killer");
    check(p.apply(event("player.respawned", R"({"location":{},"health":100,"armor":0,"protected_ms":5000})"), 9000), "respawn");
    check(r.respawnedAt == 9000 && r.protectedUntil == 14000 && !r.killer[0], "respawn ends the death card, starts protection");
    check(p.apply(event("player.hit", R"({"victim":"Sam","damage":20,"killed":true})"), 9500) &&
              std::string(r.notes[0].text) == "You killed Sam", "a kill note");
    check(!p.apply(event("player.hit", R"({"victim":"Sam","damage":20,"killed":false})"), 9600), "an ordinary hit changes nothing");
    check(!p.apply(event("player.unknown", "{}"), 9600), "unknown player notices are ignored");
    check(p.apply(event("player.vitals", R"({"health":50,"max_health":100,"armor":0,"max_armor":100})"), 9700) && r.health == 0.5f,
          "vitals still apply");
    // Teleport protection (2026-12-15): the server's window, which a respawn's shorter spawn protection never cuts.
    check(p.apply(event("player.died", R"({"cause":"weapon","deaths":2,"killer":"Sam"})"), 20000) && r.protectedUntil == 0, "death ends it");
    check(p.apply(event("player.protected", R"({"ms":15000,"reason":"teleport"})"), 21000) && r.protectedUntil == 36000, "15 s from the notice");
    check(p.apply(event("player.respawned", R"({"location":{},"health":100,"armor":0,"protected_ms":5000})"), 21001) &&
              r.protectedUntil == 36000, "the respawn's 5 s do not shorten the teleport's 15 s");
    check(p.apply(event("player.protected", R"({"ms":0,"reason":"attacked"})"), 22000) && r.protectedUntil == 0, "attacking ends it");
    check(!p.apply(event("player.protected", R"({"ms":-1})"), 22000), "a bad window is refused");
    // PvP protection (0.2.43): the server's word, kept across a later player.combat.
    check(p.apply(event("player.pvp_protection", R"({"enabled":true,"available":true})"), 22000) &&
              (r.combatFlags & PresentationRecord::pvpProtected) && (r.combatFlags & PresentationRecord::pvpAvailable),
          "PvP protection on");
    check(!p.apply(event("player.pvp_protection", R"({"enabled":true,"available":true})"), 22000), "the same word changes nothing");
    check(p.apply(event("player.combat", R"({"regen":true,"pvp":true})"), 22100) && (r.combatFlags & PresentationRecord::pvpProtected),
          "player.combat keeps the PvP protection bits");
    check(p.apply(event("player.pvp_protection", R"({"enabled":false,"available":false,"why":"menu-policy"})"), 22200) &&
              !(r.combatFlags & (PresentationRecord::pvpProtected | PresentationRecord::pvpAvailable)),
          "switched off by the server's menu policy");
    // Wanted on by default: only a server clear of given stars or a death takes the game's own stars away.
    p.apply(event("player.wanted", R"({"level":2,"was":0,"source":"own","origin":"","reason":""})"), 23000);
    check(p.apply(event("player.wanted", R"({"level":0,"was":2,"source":"cleared","origin":"","reason":"server"})"), 23100) &&
              !r.wantedClear && r.wantedLevel == 0, "a clear because this client left combat leaves the game's stars alone");
    check(p.apply(event("player.wanted", R"({"level":0,"was":2,"source":"cleared","origin":"","reason":"left"})"), 23200) && !r.wantedClear,
          "so does one because it left");
    check(p.apply(event("player.wanted", R"({"level":0,"was":2,"source":"cleared","origin":"","reason":"death"})"), 23300) &&
              r.wantedClear && r.wantedClearBelow == 2, "a death clears them");
}

void lootReports() {
    // NPC loot (0.2.42): the game's wallet, its NPC kill count and its ped epoch go to the server as "cash-observed".
    using namespace sixm::larp;
    // The loot float (0.2.42 fix, adapters/larp/wallet_float.hpp): the game module lowers a full wallet to kFloat and
    // reports its own count (the wallet plus what it took out), so a lowering is never a fall nor a rise.
    {
        using W = WalletFloat;
        W w;
        w.observe(20000, 1000);
        check(w.counted(20000) == 20000 && !w.due(1000), "a full wallet is counted as it is and settles first");
        check(!w.due(1000 + W::kSettleMs - 1) && w.due(1000 + W::kSettleMs), "lowered once unchanged kSettleMs");
        w.lowered(20000, W::kFloat, 4000);
        check(w.taken() == 20000 - W::kFloat && w.counted(W::kFloat) == 20000, "the lowering leaves the count where it was (never credited)");
        w.observe(W::kFloat, 4500);
        check(!w.due(9000), "at the float: nothing to do");
        w.observe(160, 6000);
        check(w.counted(160) == 20060, "a pickup is a rise of the count");
        w.observe(0, 10000);
        check(w.counted(0) == 0, "a wallet that reads 0 (the creator's body) is reported as 0 (the server ignores a rise from it)");
        w.observe(W::kLowerAt - 1, 11000);
        check(!w.due(20000), "below kLowerAt it stays");
        w.observe(700, 21000);
        check(w.due(24000), "at kLowerAt and settled: due again");
        const auto before = w.counted(700);
        w.lowered(700, W::kFloat, 24000);
        check(w.counted(W::kFloat) == before, "the count holds");
        w.observe(700, 24500);  // the game put the wallet back: the lowering did not hold
        check(w.counted(700) == before && w.undone() == 1, "a lowering the game undid is taken back out of the count");
        w.observe(750, 30000);
        check(w.counted(750) == before + 50, "and a pickup after it is still a rise");
        check(!w.due(30000 + W::kSettleMs) && !w.due(24500 + W::kRetryMs - 1) && w.due(24500 + W::kRetryMs),
              "after an undone lowering it waits kRetryMs");
        // A refused or ineffective write: tried again later, off after kMaxFailures in a row.
        W bad;
        bad.observe(20000, 0);
        bad.lowered(20000, 20000, 5000);  // the getter read the same: nothing was taken
        check(bad.taken() == 0 && bad.counted(20000) == 20000 && !bad.due(5000 + W::kRetryMs - 1) && bad.due(5000 + W::kRetryMs),
              "a write that changed nothing takes nothing and waits");
        bad.failed(40000);
        bad.failed(80000);
        check(bad.off() && !bad.due(1000000), "off after three failures in a row");
        // The getter read back a smaller drop than asked (a pickup landed meanwhile): only the drop read is taken.
        W part;
        part.observe(1000, 0);
        part.lowered(1000, 150, 5000);
        check(part.taken() == 850 && part.counted(150) == 1000, "only what the game's getter shows as gone");
    }
    CombatObservation rec{};
    rec.version = CombatObservation::currentVersion;
    rec.pid = 42;
    rec.interval = 3;
    rec.epoch = 99;
    rec.stamp = 1000;
    rec.wanted = 0;
    CombatReports reports;
    reports.setGameCash(500);
    check(reports.next(900).empty(), "no wallet report before the client declared combat");
    reports.take(rec, 42, 99, 3, 1000);
    check(reports.next(1000) == "combat-client 1", "the declaration first");
    check(reports.next(1000) == "wanted-observed 0", "then the wanted level");
    check(reports.next(1000) == "cash-observed 500 0 0", "then the wallet with kills and ped epoch (the server's baseline)");
    check(reports.next(1100).empty(), "an unchanged wallet is not repeated");
    // A kill of the player's: reported at once (the server times its loot window from it), the wallet unchanged.
    rec.npcKills = 1;
    rec.stamp = 1900;
    reports.take(rec, 42, 99, 3, 2000);
    check(reports.next(2000) == "cash-observed 500 1 0", "a new NPC kill is reported with the wallet");
    reports.setGameCash(620);
    check(reports.next(2500).empty(), "at most one wallet report a second");
    check(reports.next(3000) == "cash-observed 620 1 0", "the pickup's rise after the kill");
    reports.setGameCash(-1);
    check(reports.next(4000).empty(), "an unknown wallet is not reported");
    // A body change (creator, appearance, story character switch, revival): the reading follows late, so it waits 2 s.
    reports.setGameCash(0);
    rec.pedEpoch = 1;
    rec.stamp = 5000;
    reports.take(rec, 42, 99, 3, 5000);
    check(reports.next(5000).empty(), "after a ped change the wallet waits for the reading to settle");
    const auto repeat = reports.next(6900);  // the wanted level's five-second repeat may come meanwhile
    check(repeat.empty() || repeat.rfind("wanted-observed ", 0) == 0, "nothing but the wanted repeat while it settles");
    check(reports.next(6950).empty(), "still no wallet before 2 s");
    reports.setGameCash(620);
    check(reports.next(7000) == "cash-observed 620 1 1", "then the wallet of the new body, with the new epoch (a new baseline)");
    // Death or loading: the client leaves the world and declares itself again; its next wallet is a fresh baseline.
    reports.reset();
    rec.stamp = 8000;
    reports.take(rec, 42, 99, 3, 8000);
    check(reports.next(8000) == "combat-client 1", "after a reset the client declares itself again");
    check(reports.next(8000) == "wanted-observed 0", "and its wanted level");
    check(reports.next(8000) == "cash-observed 620 1 1", "and its wallet again, a fresh baseline for the server");
    // Reconnect / another game: a new observation epoch; the record's count goes on.
    reports.reset();
    rec.epoch = 100;
    rec.stamp = 9000;
    reports.take(rec, 42, 100, 3, 9000);
    check(reports.next(9000) == "combat-client 1" && reports.next(9000) == "wanted-observed 0" &&
              reports.next(9000) == "cash-observed 620 1 1",
          "a new observation (reconnect) declares and sends its baseline again");
    // 0.2.43 robbery earnings: an unchanged wallet is repeated every 3 s, so a report the server refused (two bunched
    // within its 400 ms by network jitter) or lost is made good: the last grab of a robbery is never left unreported.
    {
        CombatReports again;
        again.setGameCash(900);
        again.take(rec, 42, 100, 3, 9000);
        (void)again.next(9000); (void)again.next(9000);
        check(again.next(9000) == "cash-observed 900 1 1", "the baseline");
        again.setGameCash(1775);
        check(again.next(10000) == "cash-observed 1775 1 1", "the till's grab (say the server refused it)");
        check(again.next(12000).empty(), "not repeated within 3 s");
        check(again.next(13000) == "cash-observed 1775 1 1", "repeated after 3 s: the server sees the rise it missed");
        check(again.next(13500).empty(), "and not again at once");
    }
    // An old game module (record version 1): its wallet without kills, which the server never credits.
    CombatReports old;
    CombatObservation v1 = rec;
    v1.version = 1;
    v1.npcKills = 0;
    v1.pedEpoch = 0;
    old.setGameCash(300);
    old.take(v1, 42, 100, 3, 9000);
    check(old.next(9000) == "combat-client 1" && old.next(9000) == "wanted-observed 0", "a version 1 record is still read (combat works)");
    check(old.next(9000) == "cash-observed 300", "its wallet goes without kill data");
    // A newer record than this client knows: not read at all.
    CombatReports newer;
    CombatObservation v3 = rec;
    v3.version = CombatObservation::currentVersion + 1;
    newer.setGameCash(300);
    newer.take(v3, 42, 100, 3, 9000);
    check(newer.next(9000).empty(), "a record of a newer version is not read");
}

void clientReports() {
    using namespace sixm::larp;
    CombatObservation rec{};
    rec.version = CombatObservation::currentVersion;
    rec.pid = 42;
    rec.interval = 3;
    rec.epoch = 99;
    rec.stamp = 1000;
    rec.wanted = 0;
    CombatReports reports;
    check(reports.next(900).empty(), "nothing before the game module's record");
    reports.take(rec, 42, 99, 3, 1000);
    check(reports.next(1000) == "combat-client 1", "the client declares combat support first (S5)");
    check(reports.next(1000) == "wanted-observed 0", "the first wanted report");
    check(reports.next(1100).empty(), "nothing more");
    auto hit = [&](std::uint64_t entity, std::uint32_t kind, std::uint64_t stamp) {
        ++rec.hitSerial;
        rec.hits[rec.hitSerial % CombatObservation::ringSize] = {entity, 4, stamp, rec.hitSerial, 0xABCDu, kind, 0};
    };
    for (int i = 0; i < 10; ++i) hit(17, CombatObservation::firearm, 1100);
    hit(18, CombatObservation::melee, 1100);
    rec.stamp = 1150;
    reports.take(rec, 42, 99, 3, 1200);
    check(reports.next(1200) == "combat-hit 17 4 0000ABCD 8 f", "hits on one player, eight at most per command");
    check(reports.next(1250).empty(), "M1: at most ten hit reports a second (the server refuses closer ones); the rest waits");
    check(reports.next(1300) == "combat-hit 17 4 0000ABCD 2 f", "the rest");
    check(reports.next(1400) == "combat-hit 18 4 0000ABCD 1 m", "a melee hit");
    check(reports.next(1500).empty(), "all sent");
    reports.take(rec, 42, 99, 3, 1500);
    check(reports.next(1500).empty(), "a record read twice reports nothing twice");
    rec.wanted = 2;
    hit(17, CombatObservation::firearm, 1500);
    rec.stamp = 1600;
    reports.take(rec, 42, 99, 3, 1600);
    check(reports.next(1600) == "wanted-observed 2", "a wanted change goes first");
    check(reports.next(1610) == "combat-hit 17 4 0000ABCD 1 f", "then the hit");
    check(reports.next(6700) == "wanted-observed 2", "a wanted level is repeated every five seconds");
    hit(17, CombatObservation::firearm, 100);  // landed long ago: stale
    rec.stamp = 6800;
    reports.take(rec, 42, 99, 3, 6800);
    check(reports.next(6800).empty(), "stale hits are dropped");
    CombatObservation wrong = rec;
    wrong.pid = 43;
    hit(17, CombatObservation::firearm, 6800);
    wrong.hitSerial = rec.hitSerial;
    wrong.hits = rec.hits;
    reports.take(wrong, 42, 99, 3, 6800);
    check(!reports.pending(), "another process's record is ignored");
    rec.interval = 4;  // a new observation interval: what the old one had is not resent
    rec.stamp = 6900;
    reports.take(rec, 42, 99, 4, 6900);
    check(!reports.pending(), "a new interval starts after the hits it finds");
    reports.reset();
    check(reports.gameWanted() == -1 && reports.next(7000).empty(), "reset");
    // Audit 0.2.40 S2: the level is repeated every five seconds at 0 too, so a report the server held back while its
    // notice was on the way is made good.
    rec.wanted = 0;
    rec.stamp = 7100;
    reports.take(rec, 42, 99, 4, 7100);
    check(reports.next(7100) == "combat-client 1", "after a reset the client declares itself again");
    check(reports.next(7100) == "wanted-observed 0", "the level after a reset");
    check(reports.next(9000).empty(), "not before five seconds");
    rec.stamp = 12100;
    reports.take(rec, 42, 99, 4, 12100);
    check(reports.next(12100) == "wanted-observed 0", "no stars are repeated every five seconds too");
    check(reports.withdraw() == "combat-client 0" && reports.withdraw().empty(), "withdrawn once");
    reports.take(rec, 42, 99, 4, 12200);
    check(reports.next(12200) == "combat-client 1", "and declared again when it can take part");
    // Fix 0.2.40: a game whose wanted level cannot be read still takes part in fights (its hits and the hits on it).
    CombatReports blind;
    CombatObservation nowanted = rec;
    nowanted.wanted = -1;
    nowanted.stamp = 13000;
    blind.take(nowanted, 42, 99, 4, 13000);
    check(blind.next(13000) == "combat-client 1", "declared without a wanted reading");
    check(blind.next(13000).empty(), "and no wanted report");
    ++nowanted.hitSerial;
    nowanted.hits[nowanted.hitSerial % CombatObservation::ringSize] = {21, 4, 13000, nowanted.hitSerial, 0, CombatObservation::melee, 0};
    nowanted.stamp = 13050;
    blind.take(nowanted, 42, 99, 4, 13050);
    check(blind.next(13200) == "combat-hit 21 4 00000000 1 m", "its punches are reported");
}

#endif
}  // namespace

int main(int argc, char **argv) try {
    if (argc != 2) return 2;
    const std::map<std::string, void (*)()> suites = {
        {"wanted", wanted}, {"wanted-grief", wantedGrief}, {"wanted-rate", wantedRate}, {"wanted-late", wantedLate}, {"wanted-raise", wantedRaise}, {"hits", hits}, {"hit-validation", hitValidation}, {"spawn-protection", spawnProtection}, {"regen", regen}, {"respawn", respawn}, {"items", items},
        {"melee", meleeRules}, {"teleport", teleport}, {"player-shield", playerShield}, {"loot", lootRules}, {"wallet-mirror", walletMirror}, {"pocket-limit", pocketLimit}, {"wallet-seed", walletSeed}, {"wallet-sync", walletSync}, {"wallet-spends", walletSpends}, {"pvp-protection", pvpProtection}, {"pvp-guard", pvpGuard}, {"crime-witness", crimeWitness},
        {"melee-gate", meleeGate}, {"pvp-fight", pvpFight}, {"rise-routing", riseRouting}, {"npc-rate", npcRate}, {"npc-hit-forward", npcHitForward},
#ifdef SIXM_TEST_LARP_CHANNEL
        {"presentation", presentationNotices}, {"client-reports", clientReports}, {"loot-reports", lootReports},
        {"wallet-reports", walletReports}, {"robbery-reports", robberyReports},
#endif
    };
    suites.at(argv[1])();
    std::cout << "passed " << argv[1] << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
