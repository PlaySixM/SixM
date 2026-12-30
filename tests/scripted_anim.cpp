// One of the game's animation clips on a ped (adapters/larp/scripted_anim.hpp) without the game: the two parameter blocks
// byte by byte, the player against a made-up game that can fail at every step, and the test file's lines.
#include "adapters/larp/interact_clips.hpp"
#include "adapters/larp/npc_pose.hpp"
#include "adapters/larp/scripted_anim_script.hpp"
#include <map>
#include <cstring>
#include <iostream>
#include <set>
#include <stdexcept>

using namespace sixm::larp::anim;

static void check(bool ok, const std::string &what) {
    if (!ok) throw std::runtime_error(what);
}
template <class T> static T at(const void *p, std::size_t offset) {
    T v;
    std::memcpy(&v, static_cast<const char *>(p) + offset, sizeof v);
    return v;
}

static void block() {
    // The hashes published next to their names: a wrong joaat fails silently in the game.
    check(joaat("relax") == 0x4349E22B && joaat("script") == 0xE7A8CDF1 && joaat("explosion") == 0xDD91088F, "ragdoll kinds");
    check(joaat("gameplay@ai_getup@player@enter@to_skydive") == 0x6F871F9A && joaat("from_back_01") == 0x1364361A, "the proven clip");
    check(joaat("STAND_Cheer") == joaat("stand_cheer") && joaat("stand_cheer") == 0x739EC644, "case does not count");

    // The block seen playing on this build (ViceHook docs/research/animation-clips.md), every byte.
    unsigned char want[0x90]{};
    const auto put = [&](std::size_t offset, auto v) { std::memcpy(want + offset, &v, sizeof v); };
    put(0x08, std::uint32_t(0x6F871F9A)), put(0x0C, std::uint32_t(0x1364361A)), put(0x14, 1.f), put(0x18, 1.f), put(0x20, .125f), put(0x24, .125f);
    put(0x28, std::int32_t(-1)), put(0x40, std::uint64_t(1)), put(0x48, std::uint64_t(0x8000)), put(0x50, -1.f);
    Clip c;
    c.dict = 0x6F871F9A, c.clip = 0x1364361A;
    const auto p = paramsOf(c);
    check(!std::memcmp(&p, want, sizeof want), "the defaults are the proven block");
    c.flags = flag::loop;
    c.rate = NAN, c.blendIn = 40, c.durationMs = 0, c.startPhase = -3;
    const auto q = paramsOf(c);
    check(at<std::uint64_t>(&q, 0x38) == 1 && at<float>(&q, 0x14) == 1 && at<float>(&q, 0x20) == 2 && at<std::int32_t>(&q, 0x28) == -1 &&
              at<float>(&q, 0x10) == 0, "bad numbers are not passed on (a duration of 0 would never start)");

    RagdollParams r;
    r.minMs = 700, r.maxMs = 1900;
    check(at<std::uint64_t>(&r, 0) == (0x4349E22Bull | 700ull << 32) && at<std::uint64_t>(&r, 8) == 1900 && at<std::uint64_t>(&r, 0x78) == 0, "the ragdoll block");
}

struct Game {
    using Ped = int;
    std::set<std::uint32_t> dictionaries{1}, clips{10};
    int loadsAfter{2}, startsAfter{2}, lasts{5};
    std::string broken;  ///< this native does not return
    int requests{}, releases{}, plays{}, stops{}, clears{}, polls{};
    bool there{true}, active{};

    bool works(const char *n) const { return broken != n; }
    Reply exists(std::uint32_t d) { return !works("exists") ? Reply::failed : dictionaries.count(d) ? Reply::yes : Reply::no; }
    Reply loaded(std::uint32_t) { return !works("loaded") ? Reply::failed : loadsAfter-- <= 0 ? Reply::yes : Reply::no; }
    Reply playing(Ped, std::uint32_t, std::uint32_t c) {
        if (!works("playing")) return Reply::failed;
        ++polls;
        return active && clips.count(c) && polls > startsAfter && polls <= startsAfter + lasts ? Reply::yes : Reply::no;
    }
    bool alive(Ped) const { return there; }
    bool request(std::uint32_t) { return works("request") ? (++requests, true) : false; }
    void release(std::uint32_t) { ++releases; }
    bool clear(Ped) { return works("clear") ? (++clears, true) : false; }
    bool play(Ped, ScriptedAnimParams &) { return works("play") ? (++plays, active = true) : false; }
    void stop(Ped, std::uint32_t, std::uint32_t, float) { ++stops, active = false; }
};
static Clip some(std::uint32_t dict = 1, std::uint32_t clip = 10) {
    Clip c;
    c.dict = dict, c.clip = clip;
    return c;
}
/// Every step that is something, until it is idle (or `frames` ran out).
static std::vector<Step> run(Game &g, ClipPlayer<Game> &p, int frames = 1000, std::uint64_t from = 1000) {
    std::vector<Step> out;
    for (int i = 0; i < frames && p.busy(); ++i)
        if (const auto s = p.step(g, 7, from + std::uint64_t(i) * 16); s != Step::none) out.push_back(s);
    return out;
}
static void player() {
    using Steps = std::vector<Step>;
    {
        Game g;
        ClipPlayer<Game> p;
        check(p.begin(g, 7, some(), 1000) == Step::none && p.busy() && !p.playing(), "on its way");
        check(run(g, p) == Steps{Step::started, Step::ended} && g.plays == 1 && g.clears == 1 && g.stops == 0, "loads, plays, ends");
        check(g.requests == 1 && g.releases == 1 && !p.busy(), "and lets the dictionary go");
        check(p.step(g, 7, 9000) == Step::none, "idle costs nothing");
    }
    {
        Game g;
        ClipPlayer<Game> p;
        check(p.begin(g, 7, some(2), 1000) == Step::noDictionary && p.begin(g, 7, some(0), 1000) == Step::noDictionary && !p.busy() && !g.requests, "no such dictionary");
        p.begin(g, 7, some(1, 11), 1000);
        check(run(g, p) == Steps{Step::neverStarted} && g.stops == 1 && g.releases == 1, "a clip the dictionary lacks: told, and stopped (it would leave a bind pose)");
    }
    {
        Game g;
        g.loadsAfter = 100000;
        ClipPlayer<Game> p;
        p.begin(g, 7, some(), 1000);
        check(run(g, p) == Steps{Step::loadTimeout} && !g.plays && !g.stops && g.requests == g.releases, "never loads");
    }
    for (const char *native : {"exists", "request", "loaded", "clear", "play", "playing"}) {
        Game g;
        g.broken = native;
        ClipPlayer<Game> p;
        const auto first = p.begin(g, 7, some(), 1000);
        const auto rest = run(g, p);
        check((first == Step::unavailable && rest.empty()) || rest == Steps{Step::unavailable}, std::string(native) + " does not return: over");
        check(!p.busy() && g.requests == g.releases, std::string(native) + ": nothing left behind");
    }
    {
        Game g;
        g.lasts = 100000;
        ClipPlayer<Game> p;
        p.begin(g, 7, some(), 1000);
        run(g, p, 20);
        check(p.playing(), "a long clip plays on");
        check(p.step(g, 8, 2000) == Step::interrupted && g.stops == 0 && g.releases == 1, "another ped (a respawn): the old one is not touched");
        g.polls = 0, g.loadsAfter = 0;
        p.begin(g, 7, some(), 3000);
        run(g, p, 20, 3000);
        p.stop(g, 7);
        check(!p.busy() && g.stops == 1 && g.requests == g.releases, "stopped by the caller");
        p.stop(g, 7);
        check(g.stops == 1 && g.releases == 2, "twice does nothing");
        g.polls = 0;
        p.begin(g, 7, some(), 5000);
        run(g, p, 20, 5000);
        p.begin(g, 7, some(), 6000);
        check(g.stops == 2 && g.requests == g.releases + 1 && p.busy(), "a new clip replaces the old one");
        g.there = false;
        check(p.step(g, 7, 6016) == Step::interrupted && g.requests == g.releases, "the ped is gone");
    }
}

static void script() {
    std::string error;
    auto c = parseTest("", error);
    check(error.empty() && c.size() == 1 && c[0].clip.dict == 0x6F871F9A && c[0].clip.clip == 0x1364361A && c[0].clip.flags == 0, "an empty file: the proven clip");
    c = parseTest("# poses\r\nexists a@b\r\nplay a@b base loop=1 hold=1 for=3000 rate=0.5 clear=0 # slow\r\n\r\nwait 500\nstop\nragdoll relax 500 1500\nplay 0x6F871F9A 0x1364361A flags=0x31", error);
    check(error.empty() && c.size() == 6, "six lines");
    check(c[1].kind == TestCommand::Kind::play && c[1].clip.flags == 3 && c[1].ms == 3000 && c[1].clip.rate == .5f && !c[1].clip.clearTasks && c[1].clip.dict == joaat("a@b"), "options");
    check(c[4].ragdoll.kind == 0x4349E22B && c[4].ragdoll.minMs == 500 && c[4].ragdoll.maxMs == 1500, "ragdoll");
    check(c[5].clip.dict == 0x6F871F9A && c[5].clip.flags == 0x31 && c[5].ms == 10000, "hashes, raw flags, never longer than asked");
    for (const char *bad : {"play a@b", "play a@b c spin=1", "play a@b c rate=nan", "play a@b c rate=99", "play a@b c loop=2", "play a@b c flags=x", "wait", "wait -5",
                            "ragdoll relax 900 100", "ragdoll relax 1", "stop now", "dance", "exists 0x1FFFFFFFF"})
        check(parseTest(std::string("stop\n") + bad + "\n", error).empty() && error.find(bad) != std::string::npos, std::string("refused whole, and says which: ") + bad);
    std::string many;
    for (int i = 0; i < 65; ++i) many += "stop\n";
    check(parseTest(many, error).empty() && !error.empty(), "bounded");

    c = parseTest("play a@b base hold=1 for=7000\nfly rot=-80 up=3 for=5000 mps=20 sky=1\nfly\n", error);
    check(c.size() == 3 && c[1].kind == TestCommand::Kind::fly && c[1].fly.pitch == -80 && c[1].fly.mps == 20 && c[1].fly.sky && !c[1].fly.gravity && c[2].fly.up == 3, "fly");
    for (const char *bad : {"fly rot=200", "fly up=500", "fly mps=90", "fly for=1", "fly sky=2", "fly high"})
        check(parseTest(bad, error).empty() && !error.empty(), std::string("refused: ") + bad);
    for (const float heading : {0.f, 1.f, -2.5f}) {
        const auto &f = c[1].fly;
        const auto a = f.at(0, heading), b = f.at(f.total(), heading), late = f.at(f.total() + 5000, heading), mid = f.at(FlyTest::edgeMs, heading);
        check(a.z == 0 && a.share == 0 && std::hypot(a.x, a.y) < .001f, "it begins where the player stands");
        check(b.z == 0 && b.share == 0 && std::hypot(b.x, b.y) < .01f && late.z == 0, "and ends there");
        check(mid.z == 3 && mid.share == 1, "up and turned when the time in the air begins");
        const auto on = f.at(FlyTest::edgeMs + 100, heading);  // 100 ms at 20 m/s along the heading
        check(std::abs(on.x + 2 * std::sin(heading)) < .2f && std::abs(on.y - 2 * std::cos(heading)) < .2f, "forward is where it looks");
    }
}

// msix.interact's reactions: who plays what and when, and what stops it.
struct Street {
    using Ped = int;
    std::map<std::uint32_t, int> held;                       ///< dictionary -> requests less releases
    std::map<int, std::pair<std::uint32_t, std::uint64_t>> on;  ///< ped -> clip playing, since
    std::vector<std::string> log;
    std::uint64_t now{1000};
    bool there{true}, loads{true};
    Reply exists(std::uint32_t) { return there ? Reply::yes : Reply::no; }
    bool request(std::uint32_t d) { return ++held[d], true; }
    void release(std::uint32_t d) { --held[d]; }
    Reply loaded(std::uint32_t d) { return loads && held[d] > 0 ? Reply::yes : Reply::no; }
    Reply playing(Ped p, std::uint32_t, std::uint32_t c) {
        const auto it = on.find(p);
        return it != on.end() && it->second.first == c && now - it->second.second < 3400 ? Reply::yes : Reply::no;
    }
    bool alive(Ped p) const { return p != 0; }
    bool clear(Ped p) { return log.push_back("clear " + std::to_string(p)), true; }
    bool play(Ped p, ScriptedAnimParams &q) {
        check(q.flags == (flag::upperBody | flag::secondary), "upper body only: they can go on walking");
        log.push_back("play " + std::to_string(p) + " " + std::to_string(now));
        return on[p] = {q.clip, now}, true;
    }
    void stop(Ped p, std::uint32_t, std::uint32_t, float out) {
        check(out > .2f, "a soft end");
        log.push_back("stop " + std::to_string(p) + " " + std::to_string(now));
        on.erase(p);
    }
    int loadedNow() const { int n = 0; for (const auto &h : held) n += h.second; return n; }
};
static void clips() {
    using namespace sixm::larp;
    using Clips = InteractClips<Street>;
    using Log = std::vector<std::string>;
    constexpr int me = 1, dealer = 2;
    const auto go = [](Street &g, Clips &c, std::uint64_t until, int busyPed = 0, int player = 1) {
        for (; g.now < until; g.now += 10) c.frame(g, player, g.now, [&](int p, bool) { return p != busyPed; }, [](bool, Step, std::uint64_t) {});
    };
    check(Clips::reach(true).dict == joaat("gameplay@gestures@amb@wyman@standing") && Clips::nod().clip == joaat("j_greet_nod_001"), "the names seen in game");
    {
        Street g;
        Clips c;
        c.warm(g, true);
        c.warm(g, true);
        check(g.loadedNow() == 2 && g.held.size() == 2, "both dictionaries load once while the prompt shows");
        c.react(InteractReact::handover, me, dealer, 1000);
        c.react(InteractReact::handover, me, dealer, 1000);
        go(g, c, 6000);
        check(g.log == Log{"clear 1", "play 1 1010", "play 2 1260", "stop 1 2820", "stop 2 3070"},
              "the player first, the person 250 ms later and without losing the turn; both cut after 1.8 s; no second clip on top");
        check(!c.busy() && g.loadedNow() == 2, "still loaded for the next sale");
        c.warm(g, false);
        check(g.loadedNow() == 0, "the prompt closed: let go");
    }
    {
        Street g;
        Clips c;
        c.react(InteractReact::greet, me, dealer, 1000);
        go(g, c, 1100);
        check(g.log == Log{"play 2 1010"} && g.on[dealer].first == Clips::nod().clip, "greet: only the person, a nod");
        c.react(InteractReact::refuse, me, 3, g.now);
        c.react(InteractReact::bye, me, 3, g.now);
        go(g, c, 1200);
        check(g.log.size() == 1, "refuse and bye have none");
        c.react(InteractReact::handover, me, std::nullopt, g.now);
        go(g, c, 1300);
        check(g.log.size() == 3 && g.on.count(me), "somebody another game runs: the player still reaches out");
        c.warm(g, true);
        c.clear(g);
        check(!c.busy() && g.on.empty() && g.loadedNow() == 0, "left the server: nothing goes on, nothing stays loaded");
    }
    {
        Street g;
        Clips c;
        c.warm(g, true);
        c.react(InteractReact::greet, me, dealer, 1000);
        go(g, c, 1500);
        c.react(InteractReact::handover, me, dealer, 1500);
        c.react(InteractReact::handover, me, dealer, 1500);
        c.react(InteractReact::nod, me, dealer, 1500);
        go(g, c, 6000);
        check(g.log == Log{"play 2 1010", "clear 1", "play 1 1510", "stop 2 1750", "play 2 1760", "stop 1 3320", "stop 2 3570"},
              "bought right after the greeting: the nod makes way for the arm, which goes on for its whole time");
        check(!c.busy() && g.loadedNow() == 2, "nothing left behind");
        g.log.clear();
        c.react(InteractReact::greet, me, dealer, g.now);
        go(g, c, 6100);
        c.react(InteractReact::handover, std::nullopt, dealer, g.now);
        go(g, c, 6150, dealer);
        check(g.log.back() == "stop 2 6100" && !c.busy(), "they run away before the arm: the nod stops at once");
    }
    {
        Street g;
        Clips c;
        c.react(InteractReact::handover, me, dealer, 1000);
        go(g, c, 1200, me);
        go(g, c, 1500);
        check(g.log == Log{"play 2 1260"}, "hands not free: the player's is dropped, not kept for later");
        go(g, c, 1600, dealer);
        check(g.log.back() == "stop 2 1500" && !c.busy() && g.loadedNow() == 0, "they run away: it stops at once");
        c.react(InteractReact::handover, me, std::nullopt, g.now);
        go(g, c, 1700);
        go(g, c, 1800, 0, 9);
        check(!c.busy() && g.loadedNow() == 0, "another body (a respawn)");
    }
    {
        Street g;
        Clips c;
        g.there = false;
        c.warm(g, true);
        c.react(InteractReact::handover, me, dealer, 1000);
        go(g, c, 2000);
        check(g.log.empty() && !c.busy() && g.loadedNow() == 0, "no such dictionary: silence");
        g.there = true, g.loads = false;
        c.react(InteractReact::handover, me, dealer, 2000);
        go(g, c, 3900);
        check(g.log.empty() && !c.busy() && g.loadedNow() == 0, "loads too slowly: dropped, never a late arm");
    }
}

/// Somebody a server holds in a pose (npc_pose.hpp).
static void pose() {
    using namespace sixm::larp;
    const Clip hands = clipOf(NpcPose::handsUp), low = clipOf(NpcPose::cower);
    check(hands.dict && low.dict && hands.dict != low.dict && (hands.flags & flag::loop) && hands.durationMs == -1, "two looping clips");
    check(poseOfState(0) == NpcPose::none && poseOfState(1) == NpcPose::handsUp && poseOfState(2) == NpcPose::cower && poseOfState(3) == NpcPose::none, "states");
    const auto hold = [](Game &g, PoseHold<Game> &h, std::uint64_t from, std::uint64_t to) {
        int seen = 0;
        for (auto t = from; t < to; t += 16) seen += h.step(g, 7, t);
        return seen;
    };
    Game g;
    g.dictionaries = {hands.dict, low.dict}, g.clips = {hands.clip}, g.lasts = 100000;
    PoseHold<Game> h;
    check(!hold(g, h, 1000, 1200) && !g.requests, "nobody holds a pose unasked");
    h.set(g, 7, NpcPose::handsUp);
    check(hold(g, h, 2000, 4000) == 1 && h.shown() && g.plays == 1, "the clip plays, once");
    h.set(g, 7, NpcPose::handsUp);
    check(!hold(g, h, 4000, 5000) && g.plays == 1, "told again: it goes on");
    g.active = false;  // the game took it off (a shove, a car)
    g.polls = 0, g.loadsAfter = 0;
    hold(g, h, 5000, 5100), g.active = false;
    check(hold(g, h, 5100, 8000) >= 1 && h.shown(), "taken off by the game: held again");
    h.set(g, 7, NpcPose::none);
    check(!h.shown() && g.stops >= 1 && g.requests == g.releases, "let go, nothing left behind");
    Game bad;
    PoseHold<Game> f;
    f.set(bad, 7, NpcPose::cower);
    check(!hold(bad, f, 1000, 6000) && f.failed(), "a clip the game lacks: given up after three tries, the caller takes the game's own task");
    f.set(bad, 7, NpcPose::handsUp);
    check(!f.failed(), "another pose is tried anew");
}

int main(int argc, char **argv) try {
    const std::string suite = argc > 1 ? argv[1] : "";
    if (suite == "block") block();
    else if (suite == "player") player();
    else if (suite == "script") script();
    else if (suite == "clips") clips();
    else if (suite == "pose") pose();
    else throw std::runtime_error("unknown suite \"" + suite + "\"");
    std::cout << "ok " << suite << "\n";
    return 0;
} catch (const std::exception &e) {
    std::cerr << "FAILED: " << e.what() << "\n";
    return 1;
}
