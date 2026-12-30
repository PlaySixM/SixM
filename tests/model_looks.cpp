// SixM Online outfits (adapters/larp/model_looks.hpp): the build gate, which look wears an outfit, the dressing's
// steps and timing, and the wardrobe that keeps the player, the preview person and replicas dressed, on a stand-in for
// the game. Also the generated outfit catalogue (creator_outfits.hpp) against the creator's people. No game is involved.
#include "adapters/larp/creator_catalogue.hpp"
#include "adapters/larp/creator_outfits.hpp"
#include "adapters/larp/model_looks.hpp"
#include "adapters/larp/piece_looks.hpp"
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void check(bool condition, const char *description) {
    if (!condition) throw std::runtime_error(description);
}
namespace ml = sixm::larp::model_looks;

struct FakePed {
    uint64_t id{};
    bool valid() const { return id != 0; }
    bool operator==(const FakePed &o) const { return id == o.id; }
};

// A game with models, their look tables, peds and how long a look's files take.
struct FakeGame {
    struct Model { uint64_t record; uint32_t number, filed; std::vector<uint32_t> looks; };
    std::map<uint64_t, Model> models;      // model key -> model
    std::map<uint64_t, uint64_t> peds;     // ped id -> model key (absent: gone)
    std::map<uint64_t, uint32_t> wearing;  // ped id -> look id it wears (what the game reports: id ^ 0x5A5A5A5A)
    std::map<uint32_t, uint64_t> readyAt;  // look id -> when its files are in (after the first request)
    uint64_t now{}, loadMs{300}, recycledOffset{};
    int keyFaults{}, refuseAsks{}, notYet{}, dressFault{};
    int requests{}, dresses{}, keyReads{};

    int target(const FakePed &p, ml::Target &t) {
        const auto it = peds.find(p.id);
        if (it == peds.end()) return 0;
        const auto m = models.find(it->second);
        if (m == models.end()) return 0;
        t = {p.id * 16, m->second.record, m->second.number, m->second.filed};
        return 1;
    }
    const Model *byRecord(uint64_t record) const {
        for (const auto &[k, m] : models)
            if (m.record == record) return &m;
        return nullptr;
    }
    int key(const ml::Target &t, int index, uint8_t *k) {
        ++keyReads;
        std::memset(k, 0, 16);
        if (keyFaults > 0) { --keyFaults; return -1; }
        const Model *m = byRecord(t.record);
        if (!m || index < 0 || size_t(index) >= m->looks.size()) return 1;  // the invalid key
        std::memcpy(k, &m->looks[size_t(index)], 4);
        std::memcpy(k + 4, &m->filed, 4);
        k[8] = 4;
        return 1;
    }
    static uint32_t idOf(const uint8_t *k) { uint32_t id; std::memcpy(&id, k, 4); return id; }
    int request(const uint8_t *k) {
        ++requests;
        if (refuseAsks > 0) { --refuseAsks; return 0; }
        readyAt.emplace(idOf(k), now + loadMs);
        return 1;
    }
    int resident(const uint8_t *k) {
        const auto it = readyAt.find(idOf(k));
        return it != readyAt.end() && now >= it->second ? 1 : 0;
    }
    int same(const FakePed &p, const ml::Target &t, uint64_t &ped) {
        ped = p.id * 16 + recycledOffset;
        const auto it = peds.find(p.id);
        if (it == peds.end()) return 0;
        const auto m = models.find(it->second);
        return m != models.end() && m->second.record == t.record ? 1 : 0;
    }
    int dress(uint64_t ped, const uint8_t *k) {
        if (dressFault) return -1;
        if (resident(k) != 1) return 2;
        if (notYet > 0) { --notYet; return 0; }
        ++dresses;
        wearing[ped / 16] = idOf(k);
        return 1;
    }
    uint32_t equipped(const FakePed &p) {
        const auto it = wearing.find(p.id);
        return it == wearing.end() ? 0x11111111u : it->second ^ 0x5A5A5A5Au;
    }
};

struct FakeMemory {
    std::map<uint64_t, uint8_t> bytes;
    void put(uint64_t a, const void *d, size_t n) {
        for (size_t i = 0; i < n; ++i) bytes[a + i] = static_cast<const uint8_t *>(d)[i];
    }
    bool read(uint64_t a, void *out, size_t n) const {
        for (size_t i = 0; i < n; ++i) {
            const auto it = bytes.find(a + i);
            if (it == bytes.end()) return false;
            static_cast<uint8_t *>(out)[i] = it->second;
        }
        return true;
    }
};

void gate() {
    const uint64_t base = 0x140000000ull;
    FakeMemory m;
    check(ml::gate(m, base) != nullptr, "an unreadable image is refused");
    const uint32_t pe = 0x100, stamp = ml::gameBuild, size = ml::imageSize;
    m.put(base + 0x3C, &pe, 4);
    m.put(base + pe + 8, &stamp, 4);
    m.put(base + pe + 0x18 + 0x38, &size, 4);
    check(std::string(ml::gate(m, base)).find("routines") != std::string::npos, "the build but no routines: refused");
    for (const auto &p : ml::prologues) m.put(base + p.rva, p.bytes, p.size);
    check(ml::gate(m, base) == nullptr, "build 1.0.2.1 with every routine in place: on");
    const unsigned char patched = 0xCC;
    m.put(base + ml::dressRva + 3, &patched, 1);
    check(ml::gate(m, base) != nullptr, "one routine patched: off");
    const uint32_t other = ml::gameBuild + 1;
    m.put(base + pe + 8, &other, 4);
    check(std::string(ml::gate(m, base)).find("1.0.2.1") != std::string::npos, "another build: off");
}

void lookIndex() {
    const std::vector<uint32_t> ids = {0xA1, 0xA2, 0xA3};
    const uint32_t catalogue[] = {0xA3, 0xA1, 0xA2};
    check(ml::lookIndex(ids, catalogue, 3, 0xA2) == 1, "the runtime look with the outfit's id");
    const uint32_t other[] = {0xC1, 0xC2, 0xC3, 0xC4};
    check(ml::lookIndex(ids, other, 4, 0xC2) == 1, "ids that differ from the catalogue: the outfit's place in it");
    check(ml::lookIndex(ids, other, 4, 0xC4) == -1, "a place past the model's looks: none");
    check(ml::lookIndex(ids, other, 4, 0xD0) == -1 && ml::lookIndex(ids, other, 4, 0) == -1, "not the person's: none");
}

FakeGame world() {
    FakeGame g;
    g.models[0x2D0764B63AE0CB7Eull] = {0x9000, 17, 0xF11ED001u, {0x10, 0x11, 0x12, 0x13}};
    g.models[0x682F75490EDA43FBull] = {0x9100, 18, 0xF11ED002u, {0x20, 0x21}};
    g.models[0x1111ull] = {0x9200, 19, 0, {}};  // a model without looks of its own
    g.peds[1] = 0x2D0764B63AE0CB7Eull;
    g.peds[2] = 0x682F75490EDA43FBull;
    g.peds[3] = 0x1111ull;
    return g;
}

void dresser() {
    FakeGame g = world();
    ml::Dresser<FakeGame, FakePed> d(g);
    const uint32_t cat[] = {0x10, 0x11, 0x12, 0x13};
    check(d.start(FakePed{1}, 0x12, cat, 4, 0) == ml::Result::running && d.index() == 2 && d.lookId() == 0x12, "starts on look 2");
    const int reads = g.keyReads;
    ml::Result r = ml::Result::running;
    uint64_t t = 0;
    for (; t <= 20000 && r == ml::Result::running; t += 50) {
        g.now = t;
        r = d.step(t);
    }
    check(r == ml::Result::done && g.wearing[1] == 0x12, "the look goes on once its files are in");
    check(t >= 300 && t <= 800, "as soon as the files are in (0.3 s here), not later");
    check(g.requests == 1, "the files asked for once while they load");
    d.start(FakePed{1}, 0x13, cat, 4, 30000);
    check(g.keyReads == reads + 1, "the model's look table is read once and kept");

    FakeGame slow = world();
    slow.loadMs = 1800;
    ml::Dresser<FakeGame, FakePed> delayed(slow);
    delayed.start(FakePed{1}, 0x10, cat, 4, 0);
    for (slow.now = 0; slow.now < 1800; slow.now += 100)
        check(delayed.step(slow.now) == ml::Result::running && !delayed.calls(), "never dress before the look is resident");
    check(delayed.step(1800) == ml::Result::done && delayed.calls() == 1, "a late look is applied once");
    delayed.start(FakePed{1}, 0x11, cat, 4, 2000);
    slow.now = 2000;
    delayed.step(slow.now);
    slow.recycledOffset = 16;
    slow.now = 4000;
    check(delayed.step(slow.now) == ml::Result::noPed && !delayed.calls(), "same-model handle reuse cancels the old dressing");
    slow.recycledOffset = 0;
    delayed.start(FakePed{1}, 0x12, cat, 4, 4100);
    slow.now = 4100;
    delayed.step(slow.now);
    slow.now = 15000;
    check(delayed.step(slow.now) == ml::Result::notLoaded && !delayed.calls(), "no stale call after a long stall");

    // Refused asks: given up after three in a row (one a second).
    FakeGame h = world();
    h.refuseAsks = 99;
    ml::Dresser<FakeGame, FakePed> d2(h);
    d2.start(FakePed{1}, 0x10, cat, 4, 0);
    r = ml::Result::running;
    for (t = 0; t <= 20000 && r == ml::Result::running; t += 100) { h.now = t; r = d2.step(t); }
    check(r == ml::Result::notLoaded && h.requests == 3 && t >= 2000 && t <= 2200, "three refused asks a second apart: not loaded");

    // The game says not yet a few times: asked again every 0.25 s.
    FakeGame n = world();
    n.notYet = 3;
    ml::Dresser<FakeGame, FakePed> d3(n);
    d3.start(FakePed{1}, 0x11, cat, 4, 0);
    r = ml::Result::running;
    for (t = 0; t <= 20000 && r == ml::Result::running; t += 50) { n.now = t; r = d3.step(t); }
    check(r == ml::Result::done && d3.calls() == 4 && t >= 300 + 3 * 250, "not yet three times, then on");

    // A key read that faults is read again 0.2 s later.
    FakeGame k = world();
    ml::Dresser<FakeGame, FakePed> d4(k);
    d4.start(FakePed{1}, 0x11, cat, 4, 0);
    k.keyFaults = 1;
    r = ml::Result::running;
    for (t = 0; t <= 20000 && r == ml::Result::running; t += 50) { k.now = t; r = d4.step(t); }
    check(r == ml::Result::done, "a faulting key read is asked again");

    // The ped changes model or goes while its look loads.
    FakeGame c = world();
    ml::Dresser<FakeGame, FakePed> d5(c);
    d5.start(FakePed{1}, 0x11, cat, 4, 0);
    c.now = 100;
    d5.step(100);
    c.peds[1] = 0x682F75490EDA43FBull;
    r = ml::Result::running;
    for (t = 150; t <= 20000 && r == ml::Result::running; t += 50) { c.now = t; r = d5.step(t); }
    check(r == ml::Result::noPed, "another model now: given up, nothing put on");
    check(!c.wearing.count(1), "and nothing was worn");

    // What can't start.
    FakeGame s = world();
    ml::Dresser<FakeGame, FakePed> d6(s);
    check(d6.start(FakePed{9}, 0x10, cat, 4, 0) == ml::Result::noPed, "no ped");
    check(d6.start(FakePed{3}, 0x10, cat, 4, 0) == ml::Result::noLooks, "a model without looks of its own");
    const uint32_t theirs[] = {0x20, 0x21};
    check(d6.start(FakePed{2}, 0x10, theirs, 2, 0) == ml::Result::noSuchLook, "an outfit that is not the person's");
    s.dressFault = 1;
    d6.start(FakePed{1}, 0x10, cat, 4, 0);
    r = ml::Result::running;
    for (t = 0; t <= 20000 && r == ml::Result::running; t += 50) { s.now = t; r = d6.step(t); }
    check(r == ml::Result::faulted, "a fault in the game's dressing is reported");
}

void wardrobe() {
    FakeGame g = world();
    ml::Wardrobe<FakeGame, FakePed> w(g);
    std::vector<std::string> lines;
    auto log = [&](const char *l) { lines.push_back(l); };
    const uint32_t a[] = {0x10, 0x11, 0x12, 0x13}, b[] = {0x20, 0x21};
    w.want(0x8000000000000009ull, {FakePed{2}, 0x682F75490EDA43FBull, 0x21, b, 2});  // a replica
    w.want(1, {FakePed{1}, 0x2D0764B63AE0CB7Eull, 0x13, a, 4});                       // the player
    uint64_t t = 0;
    auto run = [&](uint64_t until) {
        for (; t <= until; t += 50) {
            g.now = t;
            check(w.step(t, log), "no fault");
        }
    };
    run(400);
    check(g.wearing.count(1) && !g.wearing.count(2), "the player is dressed first");
    run(2000);
    check(g.wearing[2] == 0x21, "then the replica");
    check(w.subject(1)->phase == ml::Wardrobe<FakeGame, FakePed>::State::done && w.subject(1)->after == (0x13u ^ 0x5A5A5A5Au),
          "the game's readback is kept");
    const size_t dressed = size_t(g.dresses);
    run(5000);
    check(size_t(g.dresses) == dressed, "nothing is dressed again while it stays on");

    {
        // 0.2.43 churn fix: the read right after the look can be the outfit before it; the look's own id read later is
        // the look settling (kept), not the game changing it (859 + 644 second dressings in a two-client test).
        FakeGame g2 = world();
        ml::Wardrobe<FakeGame, FakePed> settle(g2);
        settle.want(1, {FakePed{1}, 0x2D0764B63AE0CB7Eull, 0x13, a, 4});
        uint64_t t2 = 0;
        for (; t2 <= 2000; t2 += 50) g2.now = t2, settle.step(t2, log);
        const int once = g2.dresses;
        g2.wearing[1] = 0x13u ^ 0x5A5A5A5Au;  // the game now reports 0x13: the id of the look put on
        for (; t2 <= 5000; t2 += 50) g2.now = t2, settle.step(t2, log);
        check(once == 1 && g2.dresses == once && settle.subject(1)->after == 0x13u, "the look's own id read later: kept, not dressed again");
        g2.wearing[1] = 0x10;  // the game really changed it
        for (; t2 <= 8000; t2 += 50) g2.now = t2, settle.step(t2, log);
        check(g2.dresses == once + 1 && g2.wearing[1] == 0x13, "another outfit after that is still put back");
    }
    // The game dresses the player again itself (a respawn): put back, at most 5 times a minute.
    g.wearing[1] = 0x10;
    run(7000);
    check(g.wearing[1] == 0x13, "a look the game changed is put back");
    for (int i = 0; i < 8; ++i) {
        g.wearing[1] = 0x10;
        run(t + 1500);
    }
    check(g.wearing[1] == 0x10, "not more than 5 times a minute");

    // A new choice replaces the old; 0 forgets it.
    w.want(1, {FakePed{1}, 0x2D0764B63AE0CB7Eull, 0x11, a, 4});
    run(t + 2000);
    check(g.wearing[1] == 0x11, "a new outfit goes on");
    w.want(1, {FakePed{1}, 0x2D0764B63AE0CB7Eull, 0, a, 4});
    check(w.subject(1) == nullptr, "no outfit: forgotten (the ped keeps what it has)");

    // A person with no such look: logged once, not asked again.
    FakeGame h = world();
    ml::Wardrobe<FakeGame, FakePed> w2(h);
    lines.clear();
    w2.want(5, {FakePed{2}, 0x682F75490EDA43FBull, 0x77, b, 2});
    for (uint64_t u = 0; u < 60000; u += 100) { h.now = u; w2.step(u, log); }
    check(lines.size() == 1 && lines[0].find("no such look") != std::string::npos, "an outfit the person lacks: said once");

    // Not loading: three tries 10 s apart, then given up until the want changes.
    FakeGame r = world();
    r.refuseAsks = 1000;
    ml::Wardrobe<FakeGame, FakePed> w3(r);
    w3.want(1, {FakePed{1}, 0x2D0764B63AE0CB7Eull, 0x12, a, 4});
    for (uint64_t u = 0; u < 120000; u += 100) { r.now = u; w3.step(u, log); }
    check(w3.subject(1)->tries == 3 && r.requests == 9, "three tries of three asks each, then it rests");

    // A ped the game won't change (too far away): asked again every 10 s for as long as it is wanted.
    FakeGame distant = world();
    distant.notYet = 1000;
    ml::Wardrobe<FakeGame, FakePed> w5(distant);
    w5.want(0x8000000000000001ull, {FakePed{2}, 0x682F75490EDA43FBull, 0x20, b, 2});
    uint64_t u = 0;
    for (; u < 100000; u += 100) { distant.now = u; w5.step(u, log); }
    check(w5.subject(0x8000000000000001ull)->phase == ml::Wardrobe<FakeGame, FakePed>::State::failed &&
              w5.subject(0x8000000000000001ull)->tries < 3, "a refused dressing is never given up while wanted");
    distant.notYet = 0;
    for (; u < 130000; u += 100) { distant.now = u; w5.step(u, log); }
    check(distant.wearing[2] == 0x20, "and goes on once the game takes it (the player came near)");
    // The player is never kept waiting behind a replica that is loading.
    FakeGame q = world();
    q.loadMs = 5000;
    ml::Wardrobe<FakeGame, FakePed> w6(q);
    w6.want(0x8000000000000001ull, {FakePed{2}, 0x682F75490EDA43FBull, 0x20, b, 2});
    for (u = 0; u < 1000; u += 50) { q.now = u; w6.step(u, log); }
    q.loadMs = 100;
    w6.want(1, {FakePed{1}, 0x2D0764B63AE0CB7Eull, 0x12, a, 4});
    for (; u < 2000; u += 50) { q.now = u; w6.step(u, log); }
    check(q.wearing[1] == 0x12 && !q.wearing.count(2), "the player first: the replica steps aside");
    for (; u < 9000; u += 50) { q.now = u; w6.step(u, log); }
    check(q.wearing[2] == 0x20 && w6.subject(0x8000000000000001ull)->tries == 0, "then the replica, without a try counted");
    // 0.2.43 fix (two-client test 2026-12-18): another player waited 26 s behind the shared NPCs. OutfitHost's keys
    // put replicas (0x4000... | entity) before NPCs (0x8000... | entity): a replica arriving while NPCs dress goes next.
    {
        FakeGame npcs = world();
        npcs.loadMs = 2500;  // an NPC dressing as logged: about 2.6 s each
        ml::Wardrobe<FakeGame, FakePed> wn(npcs);
        for (uint64_t i = 0; i < 10; ++i) wn.want(0x8000000000000000ull | (100 + i), {FakePed{2}, 0x682F75490EDA43FBull, 0x20, b, 2});
        uint64_t v = 0;
        for (; v < 1000; v += 50) { npcs.now = v; wn.step(v, log); }
        npcs.loadMs = 300;
        wn.want(0x4000000000000000ull | 70, {FakePed{1}, 0x2D0764B63AE0CB7Eull, 0x12, a, 4});
        const uint64_t asked = v;
        for (; v < asked + 1500 && !npcs.wearing.count(1); v += 50) { npcs.now = v; wn.step(v, log); }
        check(npcs.wearing.count(1) && npcs.wearing[1] == 0x12 && v - asked <= 1000,
              "a replica is dressed within a second even with ten NPCs waiting (the running NPC steps aside)");
    }

    // A replica that goes is forgotten; a fault switches the host off.
    w.forgetUnless([](uint64_t key) { return key == 1; });
    check(w.subject(0x8000000000000009ull) == nullptr, "a replica no longer there is forgotten");
    FakeGame f = world();
    f.dressFault = 1;
    ml::Wardrobe<FakeGame, FakePed> w4(f);
    w4.want(1, {FakePed{1}, 0x2D0764B63AE0CB7Eull, 0x12, a, 4});
    bool ok = true;
    for (uint64_t u = 0; u < 3000 && ok; u += 50) { f.now = u; ok = w4.step(u, log); }
    check(!ok, "a fault ends the wardrobe for the session (the host turns outfits off)");
}

void catalogue() {
    namespace larp = sixm::larp;
    size_t people = 0, total = 0;
    std::set<uint64_t> keys;
    for (const auto &l : larp::creatorOutfitLists) {
        check(larp::creatorFaceByKey(l.key) != nullptr, "every outfit list belongs to a creator person");
        check(keys.insert(l.key).second, "one list per person");
        check(l.count > 0 && l.count <= 96 && l.first + l.count <= sizeof(larp::creatorOutfitHashes) / 4, "a list is in range");
        std::set<uint32_t> seen;
        for (uint32_t i = 0; i < l.count; ++i)
            check(larp::creatorOutfitHashes[l.first + i] && seen.insert(larp::creatorOutfitHashes[l.first + i]).second,
                  "a person's outfits are non-zero and listed once");
        ++people;
        total += l.count;
    }
    check(people == larp::creatorFaceCount, "every creator person has outfits");
    check(total == sizeof(larp::creatorOutfitHashes) / 4, "every hash belongs to one list");
    const uint64_t streetwear = 0x2D0764B63AE0CB7Eull;
    check(larp::creatorOutfits(streetwear) == 40 && larp::creatorOutfitAt(streetwear, 1) == 0xBF8C5F40u &&
              larp::creatorOutfitIndex(streetwear, 0xBF8C5F40u) == 1,
          "Streetwear (male) has 40 outfits, the second BF8C5F40 (as online.creator's config)");
    check(larp::creatorOutfitIndex(streetwear, 0x4D4D874Au) == -1 && larp::creatorOutfitIndex(streetwear, 0) == -1 &&
              larp::creatorOutfits(0) == 0 && larp::creatorOutfitAt(streetwear, 40) == 0,
          "another person's outfit, 0, no person and past the end: none");
}
// 0.2.42: creator pieces (piece_looks.hpp): the gate, what a piece takes off first, what it replaces after, the order of
// a look's pieces and when the person's own clothes must come back.
void pieces() {
    namespace pl = sixm::larp::piece_looks;
    namespace lk = sixm::look;
    const uint64_t base = 0x140000000ull;
    FakeMemory m;
    const uint32_t pe = 0x100, stamp = ml::gameBuild, size = ml::imageSize;
    m.put(base + 0x3C, &pe, 4);
    m.put(base + pe + 8, &stamp, 4);
    m.put(base + pe + 0x18 + 0x38, &size, 4);
    for (const auto &p : ml::prologues) m.put(base + p.rva, p.bytes, p.size);
    check(pl::gate(m, base) != nullptr, "the outfit routines but not the piece routines: off");
    for (const auto &p : pl::prologues) m.put(base + p.rva, p.bytes, p.size);
    check(pl::gate(m, base) == nullptr, "every routine in place: on");

    const uint32_t hats = pl::joaat("hats"), tshirts = pl::joaat("tshirts"), shirts = pl::joaat("shirts"), hair = pl::joaat("hair");
    const auto cats = pl::categoriesOf(0);  // T-Shirts & Tops: tshirts tanktops, each with alt and proxy
    check(cats.size() == 6 && cats[0] == tshirts && cats[1] == pl::joaat("alttshirts") && cats[3] == pl::joaat("tanktops"),
          "a category's MetaPed parts, with alt and proxy");
    std::vector<pl::Worn> naked = {{1, hats}, {2, tshirts}, {3, shirts}};
    std::vector<pl::Worn> dressed = naked;
    dressed.push_back({4, pl::baseTops});
    dressed.push_back({5, pl::baseBottoms});
    check(pl::takeOffFirst(17, naked) == std::vector<uint32_t>{hats}, "a hat comes off any ped");
    check(pl::takeOffFirst(0, naked).empty(), "a T-shirt is not taken off a ped with no body under it (a hole would show)");
    check(pl::takeOffFirst(0, dressed) == std::vector<uint32_t>{tshirts}, "over a body: the T-shirt there comes off");
    check(pl::takeOffFirst(15, dressed).empty(), "nothing of a category the ped does not wear");
    // Two hair colours do not stack: after the new one, the other in its category goes; the look's own pieces stay.
    std::vector<pl::Worn> colours = {{10, hair}, {11, hair}, {12, hair}, {4, pl::baseTops}};
    check(pl::replacedBy(11, colours, {}) == std::vector<uint32_t>{10, 12}, "the others in its category");
    check(pl::replacedBy(11, colours, {12}) == std::vector<uint32_t>{10}, "except the look's other pieces");
    check(pl::replacedBy(99, colours, {}).empty(), "a piece that is not on replaces nothing");

    const int tees = sixm::larp::creatorSlotIndex("tshirts"), hatSlot = sixm::larp::creatorSlotIndex("hats");
    lk::Pieces p;
    p.set(std::size_t(tees), 0x5A25A67Eu);
    p.set(std::size_t(hatSlot), 0, true);
    p.addInk(0xB18CFC9Au);
    const auto steps = pl::stepsOf(p);
    check(steps.size() == 3 && steps[0].item == 0 && steps[0].category == 17 && steps[1].item == 0x5A25A67Eu &&
              steps[2].item == 0xB18CFC9Au && steps[2].category == 38,
          "slots off first, then pieces, then tattoos");
    check(pl::itemsOf(p) == std::set<uint32_t>{0x5A25A67Eu, 0xB18CFC9Au}, "the items a look keeps on");
    lk::Pieces q = p;
    q.addInk(0xDA40D3D4u);
    check(!pl::ownBack(p, q), "a new tattoo: piece by piece");
    q.removeInk(0xB18CFC9Au);
    check(!pl::ownBack(p, q), "a tattoo taken away: off by item");
    q.set(std::size_t(tees), 0xC04C0DECu);
    check(!pl::ownBack(p, q), "another T-shirt: it replaces the one there");
    q.set(std::size_t(hatSlot), 0, false);
    check(pl::ownBack(p, q), "the hat slot back to their own: the whole look goes on again first");

    // Clothes of the game's own people (kit_pieces.hpp): on the wire like any piece, not in the creator's catalogue.
    std::set<uint32_t> kitItems;
    for (const auto &k : sixm::larp::kitPieces) {
        check(kitItems.insert(k.piece.item).second && k.pin && k.piece.group >= 0xF000 && (k.piece.body == 'm' || k.piece.body == 'f'),
              "a kit piece once, for one body, with the person to load");
        for (const auto &c : sixm::larp::creatorPieces) check(c.item != k.piece.item, "not one of the creator's");
        check(sixm::larp::creatorPieceByItem(k.piece.item) == &k.piece, "found by item");
    }
    const auto slotOf = [](const char *id) { return std::size_t(sixm::larp::creatorSlotIndex(id)); };
    check(slotOf("coveralls") == sixm::larp::kit::suits && slotOf("gloves") == sixm::larp::kit::gloves, "the slots kit_pieces.hpp names by number");
    lk::Pieces hero;
    check(lk::readPiecesText(R"({"pieces":{"tshirts":"off","coveralls":"0CAF03B6","glasses":"B054F163","gloves":"C38A5104"}})", hero) &&
              hero.count == 4, "a costume read from the wire");
    const auto hs = pl::stepsOf(hero);
    check(hs.size() == 4 && hs[0].item == 0x0CAF03B6u && hs[1].item == 0xC38A5104u && hs[2].item == 0 && hs[3].item == 0xB054F163u,
          "kit clothes first, then the slots off, then the rest");
    check(!pl::baresBody(hs[2], hero, {}), "the suit is on: the T-shirt comes off");
    check(pl::baresBody(hs[2], hero, {0x0CAF03B6u}), "the suit did not come: they keep their T-shirt");
    check(!pl::baresBody(hs[2], hero, {0xC38A5104u}), "only the gloves did not come: the T-shirt comes off");
    // The story character's own clothes under a costume (12-28: Lucia stood there with nothing on after it came off).
    const uint32_t pants = pl::joaat("pants"), shoes = pl::joaat("shoes"), glasses = pl::joaat("shades");
    const std::vector<pl::Worn> lucia = {{101, tshirts}, {102, pants}, {103, shoes}, {104, hats}, {105, hair}, {4, pl::baseTops}, {5, pl::baseBottoms}, {106, pl::joaat("heads")}};
    const auto own = pl::ownClothes(lucia);
    check(own.size() == 5 && own[0].item == 101 && own[4].item == 105, "her clothes, hat and hair are written down; the body and head are not");
    const std::vector<pl::Worn> costumed = {{0x0CAF03B6u, pl::joaat("coveralls")}, {105, hair}, {4, pl::baseTops}, {5, pl::baseBottoms}};
    check(pl::ownToPutBack(own, costumed, {}) == std::vector<uint32_t>{101, 102, 103, 104}, "costume off: all that is missing goes on again");
    check(pl::ownToPutBack(own, lucia, {}).empty(), "nothing missing: nothing to do");
    const auto under = pl::ownToPutBack(own, costumed, hero);
    check(std::find(under.begin(), under.end(), 101u) == under.end() && std::find(under.begin(), under.end(), 102u) == under.end(),
          "with the suit still wanted no T-shirt or pants go on under it");
    lk::Pieces cap;
    cap.set(std::size_t(hatSlot), 0, true);
    check(pl::ownToPutBack(own, costumed, cap) == std::vector<uint32_t>{101, 102, 103}, "a slot the look takes off stays off");
    (void)glasses;
    // The same costume on the other body, and what happens to a suit that has no twin there.
    const auto her = pl::fittedTo(hero, 'f');
    check(her.count == 4 && her.pieces[0].off && her.in(slotOf("coveralls"))->item == 0x2016B0DBu && her.in(slotOf("gloves"))->item == 0xCE56A329u &&
              her.in(slotOf("glasses"))->item == 0xAF02F583u, "a man's costume on a woman's body is the woman's one");
    check(pl::fittedTo(hero, 'm') == hero && pl::fittedTo(her, 'm') == hero, "and back; on its own body it stays as it is");
    lk::Pieces blue;
    lk::readPiecesText(R"({"pieces":{"tshirts":"off","coveralls":"100A241E","gloves":"C38A5104"}})", blue);
    check(pl::fittedTo(blue, 'f').empty(), "no such suit for her: no gloves alone, and her own clothes stay on");
    // Armour that takes the suit off (seen in the game 12-25): the suit wins.
    lk::Pieces plated;
    lk::readPiecesText(R"({"pieces":{"coveralls":"48D7DA4F","gloves":"CE56A329","armour":"AA9DECEF"}})", plated);
    const std::vector<pl::Worn> suited{{0x48D7DA4Fu, 1}, {0xCE56A329u, 2}}, bare{{0xAA9DECEFu, 3}, {0xCE56A329u, 2}}, all{{0x48D7DA4Fu, 1}, {0xCE56A329u, 2}, {0xAA9DECEFu, 3}};
    check(pl::knockedOff(0xAA9DECEFu, plated, suited, bare) == std::vector<uint32_t>{0x48D7DA4Fu}, "the armour took the suit off");
    check(pl::knockedOff(0xAA9DECEFu, plated, suited, all).empty() && pl::knockedOff(0xAA9DECEFu, plated, bare, bare).empty(),
          "both worn, or the suit was not on before: not the armour's doing");
    lk::Pieces titan, civil;
    lk::readPiecesText(R"({"pieces":{"coveralls":"12709313"}})", titan);
    lk::readPiecesText(R"({"pieces":{"tshirts":"5A25A67E"}})", civil);
    check(pl::staysUntilReplaced(0x0CAF03B6u, titan) && !pl::staysUntilReplaced(0x0CAF03B6u, civil),
          "one suit for another: the old stays until the new is on; no suit any more: off at once");

    // The kits kept loaded: asked for every second while a piece waits, then every 3 s, and not once nobody wears one.
    struct Kits {
        int asks{}, has{1}, fault{};
        int model(uint64_t, uint32_t &n, uint64_t &) { n = 7; return has; }
        int look(uint32_t, uint32_t index, uint8_t *) { return index == 0 ? 1 : -1; }
        int request(const uint8_t *) { ++asks; return fault ? -1 : 1; }
    };
    std::set<uint64_t> wanted;
    pl::kitsOf(hero, wanted);
    check(wanted == std::set<uint64_t>{sixm::larp::kit::sportMen}, "one person's kit for the whole suit");
    const uint64_t pin = *wanted.begin();
    Kits game;
    pl::KitPins<Kits> pins;
    for (uint64_t t = 1000; t < 4000; t += 16) pins.tick(game, wanted, pin, t);
    check(game.asks == 3, "waiting: once a second");
    game.asks = 0;
    for (uint64_t t = 4000; t < 13000; t += 16) pins.tick(game, wanted, 0, t);
    check(game.asks == 3, "worn: every 3 seconds");
    pins.tick(game, {}, 0, 20000);
    check(pins.size() == 0 && game.asks == 3, "nobody wears one: not asked for");
    game.has = 0;
    pins.tick(game, wanted, pin, 21000);
    check(!pins.possible(pin) && !pins.off() && game.asks == 3, "a person this game does not have: the piece cannot come");
    pl::KitPins<Kits> bad;
    Kits faulty;
    faulty.fault = 1;
    bad.tick(faulty, wanted, pin, 1000);
    bad.tick(faulty, wanted, pin, 9000);
    check(bad.off() && !bad.possible(pin) && faulty.asks == 1, "a fault: kits off, never asked again");
}
}  // namespace

void modelLooksTest() {
    gate();
    lookIndex();
    dresser();
    wardrobe();
    catalogue();
    pieces();
}
