// The game's script lock after a faulted native (adapters/larp/native_lock.hpp) and the "world settled" gate before
// natives that walk the game's object lists (adapters/larp/world_settled.hpp). No game: a made-up image and lock.
#include "adapters/larp/native_lock.hpp"
#include "adapters/larp/world_settled.hpp"

#include <cstdio>
#include <map>
#include <vector>

using namespace sixm::larp;
static int failures = 0;
static void check(bool ok, const char *what) {
    if (!ok) ++failures, std::printf("FAIL %s\n", what);
}

struct Image {
    std::map<std::uint64_t, unsigned char> bytes;
    void put(std::uint64_t at, const void *data, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) bytes[at + i] = static_cast<const unsigned char *>(data)[i];
    }
    template <class T> void value(std::uint64_t at, T v) { put(at, &v, sizeof v); }
    bool read(std::uint64_t a, void *out, std::size_t n) const {
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = bytes.find(a + i);
            if (it == bytes.end()) return false;
            static_cast<unsigned char *>(out)[i] = it->second;
        }
        return true;
    }
};
static Image game(std::uint64_t base) {
    using namespace native_lock;
    Image m;
    m.value<std::uint32_t>(base + 0x3C, 0x100);
    m.value<std::uint32_t>(base + 0x100 + 8, gameBuild);
    m.value<std::uint32_t>(base + 0x100 + 0x18 + 0x38, imageSize);
    m.put(base + acquireRva, acquireHead, sizeof acquireHead);
    m.put(base + unlockRva, unlockHead, sizeof unlockHead);
    m.put(base + stubRva, stubHead, sizeof stubHead);
    m.value<std::int32_t>(base + stubRva + sizeof stubHead, std::int32_t(lockRva - (stubRva + sizeof stubHead + 4)));
    return m;
}

// The game's lock as its code keeps it: owner in the high half of the word, the depth beside it.
struct Lock {
    std::uint64_t word = 0xFFFFFFFF00000000ull;
    std::uint32_t depth = 0;
    int unlocks = 0;
    bool readable = true;
    void take(std::uint32_t who) { word = (std::uint64_t(who) << 32) | 1, ++depth; }
    bool word_(std::uint64_t &out) const { return readable ? (out = word, true) : false; }
    struct View {
        Lock &l;
        bool word(std::uint64_t &out) const { return l.word_(out); }
        bool depth(std::uint32_t &out) const { return l.readable ? (out = l.depth, true) : false; }
        bool unlock() const {
            ++l.unlocks;
            if (--l.depth == 0) l.word = 0xFFFFFFFF00000000ull;
            return true;
        }
    };
};

static void lock() {
    using namespace native_lock;
    const std::uint64_t base = 0x7FFD00000000ull;
    Image m = game(base);
    check(bind(m, base) == base + lockRva, "the build's lock is found");
    check(stubRva + sizeof stubHead + 4 + 0x05EC11D9 == lockRva, "the stub's own reference, as it is in the game: lea rdi,[rip+5EC11D9h]");
    {
        Image other = m;
        other.value<std::uint32_t>(base + 0x100 + 8, gameBuild + 1);
        check(!bind(other, base), "another build: nothing");
        other = m;
        other.value<unsigned char>(base + unlockRva + 3, 0x90);
        check(!bind(other, base), "another unlock: nothing");
        other = m;
        other.value<std::int32_t>(base + stubRva + sizeof stubHead, 0x1234);
        check(!bind(other, base), "a stub that names another global: nothing");
        check(!bind(m, 0) && !bind(Image{}, base), "no image: nothing");
    }
    Lock l;
    check(held(Lock::View{l}, 7) == 0 && release(Lock::View{l}, 7, 0) == 0 && l.unlocks == 0, "a free lock is left alone");
    l.take(9);
    check(held(Lock::View{l}, 7) == 0 && release(Lock::View{l}, 7, 0) == 0 && l.unlocks == 0 && ownerOf(l.word) == 9,
          "the game's own thread keeps its lock");
    // Depth 0 before the call, the faulted native's stub took one level and never gave it back: depth 0 after.
    l = {};
    int before = held(Lock::View{l}, 7);
    l.take(7);
    check(before == 0 && release(Lock::View{l}, 7, before) == 1 && l.depth == 0 && ownerOf(l.word) == nobody, "depth 0 before gives depth 0 after");
    check(release(Lock::View{l}, 7, before) == 0 && l.unlocks == 1, "once: a second repair (ViceHook's, then the module's) finds nothing");
    // An outer level held before the call stays held after the fault.
    l = {};
    l.take(7);
    before = held(Lock::View{l}, 7);
    l.take(7);  // the faulted call's own
    check(before == 1 && release(Lock::View{l}, 7, before) == 1 && l.depth == 1 && ownerOf(l.word) == 7, "an outer level held before the call stays held");
    check(release(Lock::View{l}, 7, before) == 0 && l.depth == 1, "and stays on a second look");
    l = {};
    l.take(7), l.take(7);
    before = held(Lock::View{l}, 7);
    l.take(7), l.take(7), l.take(7);  // a body that took it again inside
    check(before == 2 && release(Lock::View{l}, 7, before) == 3 && l.depth == 2, "every level of the call, none from before it");
    // A call that did not fault gave its level back itself: nothing changes.
    l = {};
    l.take(7);
    before = held(Lock::View{l}, 7);
    check(release(Lock::View{l}, 7, before) == 0 && l.unlocks == 0 && l.depth == 1, "a call that did not fault changes nothing (outer level held)");
    l = {};
    check(release(Lock::View{l}, 7, held(Lock::View{l}, 7)) == 0 && l.unlocks == 0, "a call that did not fault changes nothing (free lock)");
    l = {};
    for (int i = 0; i < 20; ++i) l.take(7);
    check(release(Lock::View{l}, 7, 0) == 8 && l.unlocks == 8, "never more than eight levels in one go");
    l = {};
    l.take(7);
    check(release(Lock::View{l}, 7, -1) == 0 && l.unlocks == 0, "what was held before is not known: nothing is given back");
    l.readable = false;
    check(held(Lock::View{l}, 7) == -1 && release(Lock::View{l}, 7, 0) == -1 && l.unlocks == 0, "a lock that cannot be read is not touched");
    l = {};
    l.take(nobody);
    check(held(Lock::View{l}, nobody) == 0 && release(Lock::View{l}, nobody, 0) == 0 && l.unlocks == 0, "a thread without a number owns nothing");
}

static void world() {
    using namespace settled;
    World w;
    Moment m{true, 5, -816.f, -243.f, 3.f};
    std::uint64_t t = 1000;
    check(!w.settled(t) && !w.take(robbery, t), "before the first look: not settled");
    w.frame(m, t);
    check(!w.settled(t) && w.why() == Why::start, "the first look starts the wait");
    for (; t < 5900; t += 100) w.frame(m, t), check(!w.take(robbery, t), "not within 5 s");
    w.frame(m, t = 6000);
    check(w.settled(t) && w.take(robbery, t), "settled after 5 s in place");
    check(w.take(robbery, t), "the same host again in the frame");
    check(!w.take(pool, t) && !w.take(interact, t), "no second host in the frame");
    w.frame(m, t += 16);
    check(w.take(pool, t) && !w.take(robbery, t), "the next frame is the first asker's");
    check(!w.take(0, t), "a host has a number");

    // The freeze: a respawn, 1 s later a 5.8 km teleport into the cafe, the curtain clears 2.7 s after it.
    const auto unsettle = [&](Moment now, Why why, const char *what) {
        w.frame(now, t += 16);
        check(!w.settled(t) && !w.take(robbery, t) && w.why() == why, what);
        for (std::uint64_t until = t + 4900; t < until; t += 100) w.frame(m, t), check(!w.take(robbery, t), what);
        w.frame(m, t += 200);
        check(w.take(robbery, t), "and settled again 5 s later");
    };
    Moment dead = m;
    dead.dead = true;
    unsettle(dead, Why::dead, "dead");
    Moment other = m;
    other.ped = 6;
    m = other;
    unsettle(other, Why::newBody, "a new body (respawn)");
    Moment far = m;
    far.x += 5800.f;
    m = far;
    unsettle(far, Why::jump, "a teleport");
    Moment curtain = m;
    curtain.curtain = true;
    unsettle(curtain, Why::curtain, "the teleport curtain");
    Moment placing = m;
    placing.placing = true;
    unsettle(placing, Why::placing, "a placement");
    unsettle(Moment{}, Why::noBody, "no body");
    // While the curtain is held the wait does not run down: 5 s count from its end.
    for (int i = 0; i < 400; ++i) w.frame(curtain, t += 16);
    w.frame(m, t += 16);
    w.frame(m, t += 4900);
    check(!w.settled(t - 100) && w.settled(t + 100), "the 5 s count from the end of what unsettled it");
    // Driving is no teleport: 55 m/s at 30 frames a second.
    w.frame(m, t += 6000);
    for (int i = 0; i < 300; ++i) {
        m.x += 55.f / 30.f;
        w.frame(m, t += 33);
    }
    check(w.settled(t) && w.take(interact, t), "driving fast keeps it settled");
    Moment nan = m;
    nan.x = std::nanf("");
    w.frame(nan, t += 16);
    check(!w.settled(t), "a position that is no number is no settled world");
    for (int i = 0; i < 400; ++i) w.frame(m, t += 16);
    check(w.take(robbery, t), "settled again");
    w.failed();
    w.frame(m, t += 16);
    check(w.off() && !w.take(robbery, t) && !w.take(pool, t) && !w.take(interact, t), "after one fault no host ever asks again");
}

int main() {
    lock();
    world();
    std::printf(failures ? "%d FAILED\n" : "passed native-lock\n", failures);
    return failures ? 1 : 0;
}
