// Leaving SixM Online (0.2.43 leave fix, audit #20-#27): the decision logic of the one leave routine
// (adapters/larp/leave_plan.hpp), which restores run for which way out and in which order, and the small rules the
// fix added beside it (the minimap's previous value, the pause lift, the generator areas, the sweep's spared entities).
// Pure, no game: leave_host.inl asks the game and runs the steps the same way the runner below does.
#include "adapters/larp/leave_plan.hpp"
#include "adapters/larp/quit_plan.hpp"
#include "adapters/larp/minimap_keeper.hpp"
#include "adapters/larp/ambient_rules.hpp"
#include <functional>
#include <iostream>
#include <string>
#include <vector>

using namespace sixm::larp;
using leave::Outcome;
using leave::Plan;
using leave::Step;

namespace {
int failures = 0;
void check(bool ok, const std::string &what) {
    if (!ok) {
        ++failures;
        std::cerr << "failed: " << what << "\n";
    }
}

/// What the game looks like to the routine.
leave::Moment free(std::uint64_t now) { return {true, true, true, false, now}; }

/// Runs one tick the way LeaveHost::update does; `act` answers each step. Returns the steps run this tick, in order.
std::vector<Step> tick(Plan &plan, const leave::Moment &m, const std::function<Outcome(Step)> &act, bool *finished = nullptr) {
    std::vector<Step> ran;
    for (unsigned guard = 0; guard < leave::stepCount; ++guard) {
        const Step s = plan.next(m);
        if (s == Step::count) break;
        ran.push_back(s);
        if (plan.finish(s, act(s), m.now)) {
            if (finished) *finished = true;
            break;
        }
    }
    return ran;
}
Outcome allDone(Step) { return Outcome::done; }
std::string names(const std::vector<Step> &v) {
    std::string out;
    for (auto s : v) out += std::string(out.empty() ? "" : ",") + leave::name(s);
    return out;
}
/// A session that was live, then ended at `at`.
Plan leftAt(std::uint64_t at) {
    Plan p;
    p.observe(true, at - 1000);
    check(p.observe(false, at) == Plan::Edge::began, "a live session that ends begins the leave");
    return p;
}

// Every way out looks the same to the routine: the presentation goes from live to not live. What differs is what the
// game shows meanwhile (a player at once, or a loading screen / story menu first). The capture is never asked.
void paths() {
    // Leave, a kick, the client killed, the server gone, the network lost: the player is there, free, at once.
    for (const char *path : {"leave", "kick", "client killed", "server shutdown", "network lost"}) {
        Plan p = leftAt(100000);
        check(p.holdSaves(), std::string(path) + ": story saves held from the first tick");
        const auto first = tick(p, free(100000), allDone);
        check(names(first) == "shield,entities", std::string(path) + ": the immediate steps at once: " + names(first));
        check(p.holdSaves(), std::string(path) + ": still held while the body waits its grace");
        check(tick(p, free(100000 + Plan::settleMs - 1), allDone).empty(), std::string(path) + ": nothing more within the grace");
        const auto second = tick(p, free(100000 + Plan::settleMs), allDone);
        check(names(second) == "options,combat,world,interior,body,wallet,pocket",
              std::string(path) + ": then the settled steps and the chain in order: " + names(second));
        check(p.holdSaves(), std::string(path) + ": still held for the starter weapons' take-back");
        bool finished = false;
        const auto third = tick(p, free(100000 + Plan::weaponsMs), allDone, &finished);
        check(names(third) == "weapons" && finished && !p.holdSaves(), std::string(path) + ": done, saves released after the take-back time");
    }
    {   // 12-24, in the game: 20.6 s, 10 of them only waiting for the menu's take-back. The menu says when it is done.
        Plan p = leftAt(100000);
        tick(p, free(100000), allDone);
        auto m = free(100000 + Plan::settleMs);
        tick(p, m, allDone);
        check(p.holdSaves(), "saves held while the menu still has weapons to take back");
        m.now += 1500, m.weaponsBack = true;
        bool finished = false;
        check(names(tick(p, m, allDone, &finished)) == "weapons" && finished && !p.holdSaves(), "taken back: done at once, not after 20 s");
        Plan q = leftAt(100000);
        auto early = free(100000);
        early.weaponsBack = true;
        check(names(tick(q, early, allDone)) == "shield,entities", "no starter weapons at all: the other steps still keep their order");
    }
    // The game back at its story menu (or a loading screen): no player ped. Only what needs none runs; the rest waits
    // (saves held) until a player is there.
    {
        Plan p = leftAt(5000);
        leave::Moment none{false, false, false, false, 5000};
        check(names(tick(p, none, allDone)) == "entities", "story menu: only entities at once without a player");
        none.now = 60000;
        check(names(tick(p, none, allDone)) == "world" && p.holdSaves(), "story menu: the world once settled; everything else waits, saves held");
        bool finished = false;
        const auto back = tick(p, free(61000), allDone, &finished);
        check(names(back) == "shield,options,combat,interior,body,wallet,pocket,weapons" && finished,
              "story menu: all of it once a player is back: " + names(back));
    }
}

// The chain never runs out of order: the wallet waits for the body (the put-back must land in the story character's own
// wallet), the pocket for the wallet, the weapons for the pocket; a waiting step holds the ones after it only.
void order() {
    Plan p = leftAt(0);
    tick(p, free(0), allDone);
    std::vector<Step> seen;
    unsigned bodyRuns = 0;
    auto act = [&](Step s) {
        seen.push_back(s);
        if (s == Step::body && ++bodyRuns < 3) return Outcome::wait;  // control moves on the third try
        return Outcome::done;
    };
    for (std::uint64_t t = Plan::settleMs; t <= Plan::weaponsMs + 1000; t += 100) tick(p, free(t), act);
    check(names(seen) == "options,combat,world,interior,body,body,body,wallet,pocket,weapons", "chain order with a waiting body: " + names(seen));
    check(!p.holdSaves(), "finished");
    // A step that waits is not asked again before retryMs.
    Plan q = leftAt(0);
    unsigned shieldRuns = 0;
    auto shieldWaits = [&](Step s) { if (s == Step::shield) ++shieldRuns; return s == Step::shield ? Outcome::wait : Outcome::done; };
    tick(q, free(0), shieldWaits);
    tick(q, free(Plan::retryMs - 1), shieldWaits);
    check(shieldRuns == 1, "a waiting step is retried only after retryMs");
    tick(q, free(Plan::retryMs), shieldWaits);
    check(shieldRuns == 2, "and then again");
    // An immediate step that waits never holds the chain.
    const auto chain = tick(q, free(Plan::settleMs), shieldWaits);
    check(names(chain).find("body") != std::string::npos, "the chain is not held by a waiting immediate step: " + names(chain));
}

// Dead, in a vehicle, in a cutscene: the body and the interior wait (nothing is forced), the saves stay held; the
// immediate steps still run. Once free, the routine goes on.
void blocked() {
    struct Case { const char *what; leave::Moment m; } cases[] = {
        {"dead", {true, false, true, false, 0}},
        {"in a vehicle", {true, true, false, false, 0}},
        {"in a cutscene", {true, true, true, true, 0}},
    };
    for (auto c : cases) {
        Plan p = leftAt(0);
        c.m.now = 0;
        check(names(tick(p, c.m, allDone)) == "shield,entities", std::string(c.what) + ": the immediate steps run");
        c.m.now = 600000;
        check(names(tick(p, c.m, allDone)) == "options,combat,world", std::string(c.what) + ": the settled steps run, the body waits, ten minutes on");
        check(p.holdSaves() && p.first() == Step::interior, std::string(c.what) + ": saves held at the interior step");
        const char *why = p.blocker(c.m);
        check(why != nullptr, std::string(c.what) + ": the log says why");
        bool finished = false;
        tick(p, free(600000), allDone, &finished);
        check(finished, std::string(c.what) + ": done once free");
    }
    // Dead: the wallet also waits (a dead player's wallet is not read).
    Plan p = leftAt(0);
    tick(p, free(Plan::settleMs), [](Step s) { return s == Step::wallet ? Outcome::wait : Outcome::done; });
    check(p.first() == Step::wallet, "the wallet is next");
    check(p.blocker({true, false, true, false, Plan::settleMs + 1000}) != nullptr, "a dead player holds the wallet");
}

// Giving up ends a step (the story character the game deleted, a wallet the game refuses); the pocket limit gives up on
// its own after pocketMs, so a wallet that never comes down cannot hold the saves for ever.
void giveUp() {
    Plan p = leftAt(0);
    bool finished = false;
    for (std::uint64_t t = 0; t <= Plan::settleMs + Plan::pocketMs + Plan::weaponsMs; t += 250)
        tick(p, free(t), [](Step s) {
            if (s == Step::body) return Outcome::gaveUp;
            return s == Step::pocket ? Outcome::wait : Outcome::done;
        }, &finished);
    check(finished && !p.holdSaves(), "a body that gave up and a pocket that waited too long still finish");
    check(p.gaveUp(Step::body) && p.gaveUp(Step::pocket) && !p.gaveUp(Step::wallet), "what gave up is remembered");
}

// A step with nothing to do (no SixM body, no apartment kept) is skipped at once: a player in a vehicle or a cutscene
// with nothing to undo there never holds the saves (review #3).
void skipped() {
    Plan p = leftAt(0);
    const leave::Moment driving{true, true, false, false, 0};
    tick(p, driving, allDone);
    check(p.skip(Step::interior, 1) == false && !p.outstanding(Step::interior), "interior skipped (nothing kept)");
    check(p.skip(Step::body, 1) == false && !p.outstanding(Step::body), "body skipped (no SixM body)");
    bool finished = false;
    for (std::uint64_t t = 0; t <= Plan::weaponsMs; t += 500) {
        leave::Moment m = driving;
        m.now = t;
        tick(p, m, allDone, &finished);
    }
    check(finished && !p.holdSaves(), "finished while still driving: nothing held for nothing");
    Plan idle;
    check(!idle.skip(Step::body, 0) && idle.outstanding(Step::body) == false, "no leave: nothing to skip");
}

// Idempotent: the routine starts once per session that went live, never again on later not-live ticks or before a new
// session; coming back mid-way stops it (the hosts own the game again) and the next leave runs every step again.
void rejoin() {
    Plan never;
    check(never.observe(false, 0) == Plan::Edge::none && !never.active(), "no session ever: nothing to restore");
    Plan p = leftAt(0);
    check(p.observe(false, 10) == Plan::Edge::none, "a second not-live tick does not restart it");
    tick(p, free(0), allDone);
    check(p.observe(true, 2000) == Plan::Edge::resumed && !p.holdSaves(), "back in a session: stopped, nothing held by it");
    check(p.next(free(3000)) == Step::count, "nothing runs while live");
    check(p.observe(false, 4000) == Plan::Edge::began, "the next leave begins again");
    check(names(tick(p, free(4000), allDone)) == "shield,entities", "every step again (each checks its own state)");
    bool finished = false;
    tick(p, free(4000 + Plan::weaponsMs), allDone, &finished);
    check(finished, "finished");
    check(p.observe(false, 90000) == Plan::Edge::none && !p.active(), "nothing more after it finished");
    check(p.observe(true, 91000) == Plan::Edge::none && p.observe(false, 92000) == Plan::Edge::began, "a new session, a new leave");
    // The grace counts from the latest leave, not the first.
    Plan g = leftAt(0);
    g.observe(true, 3000);
    g.observe(false, 4000);
    tick(g, free(4000), allDone);
    check(g.next(free(4000 + Plan::settleMs - 1)) == Step::count, "grace from the new leave");
}

// r3 review fix 7: a presentation gap of a few seconds (a stall, a Wi-Fi blip) is not a leave: the weather lock,
// regeneration, dispatch, generators and the wanted cap stay as they are (before: undone, then put on again: the weather
// popped). Only after settleMs does the world come back to the story's.
void gap() {
    Plan p = leftAt(0);
    std::vector<Step> seen;
    auto act = [&](Step s) { seen.push_back(s); return Outcome::done; };
    for (std::uint64_t t = 0; t < Plan::settleMs; t += 100) tick(p, free(t), act);
    check(names(seen) == "shield,entities", "gap: within the grace only shield and entities: " + names(seen));
    check(p.blocker(free(1000)) != nullptr, "gap: the log says why the world waits");
    check(p.observe(true, Plan::settleMs - 1) == Plan::Edge::resumed, "gap: the session came back");
    for (std::uint64_t t = Plan::settleMs; t < 3 * Plan::settleMs; t += 100) tick(p, free(t), act);
    check(names(seen) == "shield,entities", "gap: nothing of the world, combat or options ran");
    // A real leave: after the grace, the world, combat and options come back to the story's.
    check(p.observe(false, 100000) == Plan::Edge::began, "gap: a later leave");
    seen.clear();
    tick(p, free(100000 + Plan::settleMs - 1), act);
    check(names(seen) == "shield,entities", "gap: still only those within its grace");
    tick(p, free(100000 + Plan::settleMs), act);
    check(names(seen) == "shield,entities,options,combat,world,interior,body,wallet,pocket", "gap: then the rest: " + names(seen));
}

// The story character's own cash and the wallet step's decisions (#21, #22).
void storyCash() {
    leave::StoryCash c;
    c.observe(false, 5000, 7);
    check(!c.known(), "never read on a SixM body");
    c.observe(true, -1, 7);
    check(!c.known(), "never an unread wallet");
    c.observe(true, 5000, 7);
    check(c.known() && c.cash() == 5000 && c.ped() == 7, "read on the story character");
    c.observe(true, 100, 7);
    check(c.cash() == 5000, "read once");
    check(c.target(0) == -1 && !c.pending(), "nothing written by SixM: nothing put back (the game's own wallet)");
    c.wrote();
    check(c.pending() && c.target(12345) == 5000, "SixM wrote (the loot float took it to $100): the story's $5,000 back");
    check(c.owns(7, false), "the story character read at the join owns it");
    check(c.owns(9, true), "a character the creator knows (the SixM body, the restored story character) too");
    check(!c.owns(9, false), "another character (a story save loaded) never");
    c.done();
    check(!c.known() && !c.pending(), "forgotten once put back");
    // Written before it was read (a broken earlier session left the player in a SixM body): the mirror's own rule.
    leave::StoryCash late;
    late.wrote();
    late.observe(true, 900, 7);
    check(!late.known(), "never read after SixM wrote: it would be SixM's money");
    check(late.target(1500) == 1500 && late.target(0) == -1, "the mirror's put-back, or nothing");
    leave::StoryCash big;
    big.observe(true, 50000, 1);
    big.wrote();
    check(big.target(0) == 20000, "never above the game's own $20,000 pocket");
    leave::StoryCash broke;
    broke.observe(true, 0, 1, 1000);
    check(!broke.known(), "a wallet reading $0 is not taken at once (an inventory not ready yet)");
    broke.observe(true, 700, 1, 1500);
    check(broke.known() && broke.cash() == 700 && broke.settled(), "the real reading a moment later is");
    broke.done();
    broke.observe(true, 0, 1, 1000);
    broke.wrote();
    check(broke.target(0) == -1, "nothing known and no mirror put-back: nothing written");
    // r3 review fix 9: a story character who joined with $0 has $0 to come back to.
    using SC = leave::StoryCash;
    leave::StoryCash zero;
    zero.observe(true, 0, 3, 1000);
    zero.observe(true, 0, 3, 1000 + SC::zeroConfirmMs - 1);
    check(!zero.known(), "r3: $0 not before zeroConfirmMs");
    zero.observe(true, 0, 3, 1000 + SC::zeroConfirmMs);
    check(zero.known() && zero.cash() == 0 && !zero.settled(), "r3: $0 for zeroConfirmMs on one ped: the story's own $0 (still watched)");
    zero.observe(true, 400, 3, 9000);
    check(zero.known() && zero.cash() == 400 && zero.settled(), "r3: the inventory came late: its real cash replaces the $0");
    leave::StoryCash flip;
    flip.observe(true, 0, 3, 1000);
    flip.observe(true, 0, 4, 1000 + SC::zeroConfirmMs);  // another ped (a body change): the wait starts again
    check(!flip.known(), "r3: $0 readings on two peds are not one");
    flip.observe(true, 0, 4, 1000 + 2 * SC::zeroConfirmMs);
    check(flip.known() && flip.ped() == 4, "r3: $0 on the second ped for zeroConfirmMs");
    flip.observe(true, 900, 3, 20000);
    check(flip.cash() == 0, "r3: another ped's reading never replaces it");
    flip.wrote();
    flip.observe(true, 900, 4, 21000);
    check(flip.cash() == 0 && flip.settled(), "r3: after SixM wrote the wallet a reading is SixM's money: never taken");
    check(flip.target(5000) == 0, "r3: the put-back target is the story's $0 (not the mirror's rule)");

    // Two sessions: the first wrote nothing (no game wallet mode), the story character played on, the second mirrors.
    leave::StoryCash two;
    two.observe(true, 5000, 7);
    two.newSession();  // the next session goes live: an unwritten reading is an earlier session's
    check(!two.known(), "a reading nobody wrote over is not kept for the next session (review #1)");
    two.observe(true, 12000, 7);
    two.wrote();
    two.newSession();  // a quick rejoin before the put-back: still the story character's
    check(two.known() && two.cash() == 12000 && two.target(0) == 12000, "the session's own reading, kept while written over");

    using Act = leave::WalletPutBack::Act;
    constexpr auto hold = leave::WalletPutBack::holdMs;
    // r3 review fix 9: the story's $0: done at $0 or $1 (change() never writes 0); SixM's cash taken down to $1.
    {
        leave::WalletPutBack e;
        check(e.decide(0, 0, 0) == Act::done && e.decide(1, 0, 0) == Act::done, "r3: $0 target: an empty wallet or $1 is done");
        check(e.decide(15000, 0, 0) == Act::write && leave::WalletPutBack::writable(0) == 1, "r3: SixM's $15,000 there: written down to $1");
        check(e.decide(1, 0, hold - 1) == Act::verify && e.decide(1, 0, hold) == Act::done, "r3: and it must hold");
        check(e.decide(15000, -1, 0) == Act::done && leave::WalletPutBack::writable(700) == 700, "r3: -1: nothing; a real target as it is");
    }
    leave::WalletPutBack w;
    check(w.decide(5000, 5000, 0) == Act::done, "already right: done, nothing written");
    check(w.decide(100, 5000, 0) == Act::write, "write");
    check(w.decide(5000, 5000, hold - 1) == Act::verify, "written: it must hold a while (the game can undo a write)");
    check(w.decide(100, 5000, hold - 1) == Act::verify, "not written over while the game may still take it up");
    check(w.decide(100, 5000, hold) == Act::write, "the game undid it: again");
    check(w.decide(100, 5000, 2 * hold) == Act::write, "a third time");
    check(w.decide(100, 5000, 3 * hold) == Act::gaveUp, "then given up (three writes)");
    leave::WalletPutBack held;
    held.decide(100, 5000, 0);
    check(held.decide(5000, 5000, hold) == Act::done, "it held: done");
    leave::WalletPutBack none;
    check(none.decide(100, -1, 0) == Act::done, "no target: nothing");
}

// #27: SET_GAME_PAUSED(FALSE) once per pause while connected, not every frame.
void pauseLift() {
    leave::PauseLift l;
    check(!l.step(true, true, 0), "no pause flags: nothing");
    check(l.step(true, true, 1), "the flags rise: lifted once");
    for (int i = 0; i < 100; ++i) check(!l.step(true, true, 1), "not again while they stay (every frame before)");
    check(l.step(true, true, 3), "another set of flags: once more");
    check(!l.step(true, false, 0) && !l.step(true, true, 3), "a failed read changes nothing");
    check(!l.step(true, true, 0) && l.step(true, true, 1), "a new pause after they fell: once");
    check(!l.step(false, true, 1) && !l.step(false, true, 2), "never while not connected");
    check(l.step(true, true, 2), "connected again with flags set: once");
    check(!l.step(true, true, 2), "the same pause (flags never fell): not again (the live pause patches keep the world running)");
}

// #27: only the parked-car generator boxes the gate switched off are switched on again.
void generators() {
    leave::GeneratorAreas a;
    a.off(0, 0, 0);
    a.off(30, 0, 0);  // within joinM of the first: the same box
    a.off(500, 0, 0);
    check(a.count() == 2 && !a.overflow(), "two boxes");
    check(a.at(1).x == 500.f, "kept where switched off");
    for (unsigned i = 0; i < leave::GeneratorAreas::most + 5; ++i) a.off(float(i) * 1000.f, 5000.f, 0);
    check(a.overflow(), "too many: the global call");
    a.clear();
    check(a.count() == 0 && !a.overflow(), "cleared once switched on again");
}

// #27: the minimap override goes back to what the game had before SixM took it, not always FALSE.
void minimapRestore() {
    namespace mm = minimap;
    mm::Keeper k;
    check(k.releaseValue() == 0, "unknown: the game's own rule (0)");
    k.remember(1);  // a story sequence had it on
    check(k.step(true, 0) == mm::Call::show, "shown");
    k.remember(0);  // read again while SixM holds it: ignored
    check(k.previous() == 1, "the value from before SixM took it is kept");
    check(k.step(false, 10) == mm::Call::release && k.releaseValue() == 1, "release gives the story's 1 back");
    k.remember(7);
    check(k.previous() == -1 && k.releaseValue() == 0, "a byte that is not 0 or 1 is not believed");
    k.remember(0);
    k.step(true, 20);
    check(k.step(false, 30) == mm::Call::release && k.releaseValue() == 0, "the game had it off: off");
}

// #25: the strict sweep never takes a mission entity of any script, a companion, or anything with one aboard.
void ambientSpare() {
    ambient::Facts f{};
    f.known = true;
    f.type = 6;
    check(ambient::localAmbient(f), "an ambient street ped is swept");
    f.mission = true;
    check(!ambient::localAmbient(f), "a mission entity or companion (or a car with one aboard) never");
    f.mission = false;
    f.player = true;
    check(!ambient::localAmbient(f), "the player's cars (the last four) never");
}
// F8 > Leave and Quit Game: the game closes only after the leave routine, once, and never while a session is live.
void quitGame() {
    using Say = quit::Plan::Say;
    const auto ask = [](std::uint64_t serial, std::uint64_t at) {
        quit::QuitRecord r{};
        r.pid = 7, r.serial = serial, r.stamp = at;
        return r;
    };
    {
        quit::Plan p;
        check(p.tick({}, 7, true, false, 1000) == Say::nothing, "nothing asked");
        const auto r = ask(1, 2000);
        check(p.tick(r, 7, true, false, 2000) == Say::waiting, "the press is taken");
        check(p.tick(r, 7, true, false, 6000) == Say::nothing, "still in the server: the game stays open");
        check(p.tick(r, 7, false, true, 7000) == Say::nothing && p.tick(r, 7, false, true, 12000) == Say::nothing, "still putting things back");
        check(p.tick(r, 7, false, false, 12200) == Say::nothing, "done: a moment for the game");
        check(p.tick(r, 7, false, false, 13700) == Say::close, "then it closes");
        check(p.tick(r, 7, false, false, 13900) == Say::nothing, "once");
    }
    {
        quit::Plan p;
        const auto r = ask(1, 1000);
        check(p.tick(r, 7, false, false, 1000) == Say::waiting && p.tick(r, 7, false, false, 1200) == Say::nothing &&
                  p.tick(r, 7, false, false, 2800) == Say::close, "not in a server: it just closes");
    }
    {
        quit::Plan p;
        const auto r = ask(1, 1000);
        p.tick(r, 7, true, false, 1000);
        p.tick(r, 7, false, true, 3000);
        check(p.tick(r, 7, true, false, 4000) == Say::rejoined && p.tick(r, 7, false, false, 90000) == Say::nothing,
              "joined again before it closed: it stays open");
    }
    {
        quit::Plan p;
        const auto r = ask(1, 1000);
        p.tick(r, 7, true, false, 1000);
        p.tick(r, 7, false, true, 3000);
        check(p.state(7, quit::Hold::vehicle).phase == quit::Phase::closing && p.state(7, quit::Hold::vehicle).hold == quit::Hold::vehicle,
              "the menu sees that it closes and what holds it up");
        check(p.tick(r, 7, false, true, 61000) == Say::gaveUp, "a step that cannot run: the game stays open");
        check(p.state(7, quit::Hold::vehicle).phase == quit::Phase::gaveUp && p.state(7, {}).serial == 1, "and the menu sees that too");
        check(p.tick(ask(2, 70000), 7, false, false, 70000) == Say::waiting, "a new press starts again");
    }
    {
        quit::Plan p;
        p.tick(ask(1, 1000), 7, true, false, 1000);
        auto stop = ask(2, 3000);
        stop.cancel = 1;
        check(p.tick(stop, 7, false, true, 3100) == Say::cancelled && p.state(7, {}).phase == quit::Phase::cancelled &&
                  p.tick(stop, 7, false, false, 30000) == Say::nothing, "stopped from the menu: it stays open");
    }
    {   // what holds the leave routine up
        leave::Plan p;
        p.observe(true, 1000);
        p.observe(false, 2000);
        leave::Moment m{true, true, false, false, 3000};
        check(p.holds(m) == quit::Hold::none, "the first seconds are nobody's fault");
        m.now = 8000;
        check(p.holds(m) == quit::Hold::vehicle, "in a vehicle");
        m.cutscene = true;
        check(p.holds(m) == quit::Hold::cutscene, "a cutscene");
        m.alive = false;
        check(p.holds(m) == quit::Hold::down, "down");
        m.ped = false;
        check(p.holds(m) == quit::Hold::loading, "a loading screen");
        m = {true, true, false, false, 8000};
        p.skip(leave::Step::interior, 8000);
        p.skip(leave::Step::body, 8000);
        check(p.holds(m) == quit::Hold::none, "nothing left that needs the player on foot");
    }
    {
        quit::Plan p;
        check(p.tick(ask(1, 1000), 7, false, false, 9000) == Say::nothing, "an old request is not carried out");
        check(p.tick(ask(2, 9000), 8, false, false, 9000) == Say::nothing, "another game's request");
    }
}
}  // namespace

int main(int argc, char **argv) {
    const std::string which = argc > 1 ? argv[1] : "";
    if (which.empty() || which == "paths") paths();
    if (which.empty() || which == "order") order();
    if (which.empty() || which == "blocked") blocked();
    if (which.empty() || which == "give-up") giveUp();
    if (which.empty() || which == "skipped") skipped();
    if (which.empty() || which == "rejoin") rejoin();
    if (which.empty() || which == "gap") gap();
    if (which.empty() || which == "story-cash") storyCash();
    if (which.empty() || which == "pause-lift") pauseLift();
    if (which.empty() || which == "generators") generators();
    if (which.empty() || which == "minimap") minimapRestore();
    if (which.empty() || which == "ambient") ambientSpare();
    if (which.empty() || which == "quit") quitGame();
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "leave ok\n";
    return 0;
}
