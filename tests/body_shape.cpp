// SixM Online body shape (adapters/larp/body_shape.hpp): the build gate, the store chain, the fat and muscle formulas
// and the keeper's rules, on a stand-in for the game's memory. No game is involved.
#include "adapters/larp/body_shape.hpp"
#include "adapters/larp/ped_personality.hpp"
#include "adapters/larp/creator_catalogue.hpp"
#include "adapters/larp/replica_lookup.hpp"
#include "adapters/larp/face_shape.hpp"
#include <cmath>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void check(bool condition, const char *description) {
    if (!condition) throw std::runtime_error(description);
}
namespace bs = sixm::larp::body_shape;

// A sparse memory: only the bytes a test put there exist. The game's three routines are stand-ins.
struct FakeMemory {
    std::map<uint64_t, uint8_t> bytes;
    std::map<uint32_t, uint64_t> entities;  // ECS id -> entity
    std::vector<std::pair<uint32_t, float>> sets;
    uint64_t valuesAt{};                    // the store's value array (for the setter)
    std::map<uint32_t, uint16_t> slots;     // control id -> slot
    bool entityFaults{}, setFaults{};

    void put(uint64_t a, const void *d, size_t n) {
        for (size_t i = 0; i < n; ++i) bytes[a + i] = static_cast<const uint8_t *>(d)[i];
    }
    template <class T> void put(uint64_t a, T v) { put(a, &v, sizeof v); }
    bool read(uint64_t a, void *out, size_t n) const {
        for (size_t i = 0; i < n; ++i) {
            const auto it = bytes.find(a + i);
            if (it == bytes.end()) return false;
            static_cast<uint8_t *>(out)[i] = it->second;
        }
        return true;
    }
    bool entity(uint32_t ecs, uint64_t &out) const {
        if (entityFaults) return false;
        const auto it = entities.find(ecs);
        out = it == entities.end() ? 0 : it->second;
        return true;
    }
    bool set(uint64_t, uint32_t id, float v) {
        if (setFaults) return false;
        sets.emplace_back(id, v);
        const auto s = slots.find(id);
        if (s != slots.end()) put(valuesAt + s->second * 4ull, v);
        return true;
    }
    float value(uint32_t id) const {
        float v = 0;
        read(valuesAt + slots.at(id) * 4ull, &v, 4);
        return v;
    }
    void setValue(uint32_t id, float v) { put(valuesAt + slots.at(id) * 4ull, v); }
};

constexpr uint64_t kBase = 0x140000000ull;

// The image header and the routines' first bytes as build 1.0.2.1 has them, and the three type-index globals.
void image(FakeMemory &m, uint32_t stamp = bs::gameBuild) {
    m.put<uint32_t>(kBase + 0x3C, 0x100);
    m.put<uint32_t>(kBase + 0x100 + 8, stamp);
    m.put<uint32_t>(kBase + 0x100 + 0x18 + 0x38, bs::imageSize);
    m.put(kBase + bs::resolveRva, bs::resolvePrologue, sizeof bs::resolvePrologue);
    m.put(kBase + bs::entityRva, bs::entityPrologue, sizeof bs::entityPrologue);
    m.put(kBase + bs::setterRva, bs::setterPrologue, sizeof bs::setterPrologue);
    m.put<uint8_t>(kBase + bs::type3Rva, 2);
    m.put<uint8_t>(kBase + bs::type1Rva, 4);
    m.put<uint8_t>(kBase + bs::type2Rva, 1);
}

// One ped whose store holds every SixM input (and two controls of other kinds), each at base 0.2 (muscle 0.3).
// Returns the ped object's address. `n` picks a separate region for each ped.
uint64_t ped(FakeMemory &m, int n, bool lessInputs = true) {
    const uint64_t at = 0x200000000ull + uint64_t(n) * 0x100000;
    const uint64_t pedObj = at, ent = at + 0x1000, x = at + 0x2000, obj = at + 0x3000, a = at + 0x4000, c = at + 0x5000,
                   store = at + 0x6000, list = at + 0x7000, values = at + 0x8000;
    const uint32_t ecs = 0x50 + n;
    m.put<uint32_t>(pedObj + bs::ecsOffset, ecs);
    m.entities[ecs] = ent;
    // entity: type 2 -> slots at +0x18 + 2*6: first two "none", then slot 3; pointer at +0xA0 + 3*8 = x
    m.put<uint8_t>(ent + 0x18 + 12, 0x1E);
    m.put<uint8_t>(ent + 0x18 + 13, 0x1E);
    m.put<uint8_t>(ent + 0x18 + 14, 3);
    m.put<uint64_t>(ent + 0xA0 + 24, x);
    m.put<uint64_t>(x + 8, obj);
    // obj: type 4 -> slot 0
    m.put<uint8_t>(obj + 0x18 + 24, 0);
    m.put<uint64_t>(obj + 0xA0, a);
    m.put<uint64_t>(a + 0x18, c);
    m.put<uint8_t>(c + 0xC0 + 1, 2);  // t2 = 1 -> index 2
    m.put<uint64_t>(c + 0x10 + 16, store);
    std::vector<std::pair<uint32_t, float>> controls;
    for (const auto &p : bs::fatControls) {
        controls.emplace_back(p.more, 0.2f);
        if (lessInputs) controls.emplace_back(p.less, 0.2f);
    }
    for (const auto id : bs::muscleControls) controls.emplace_back(id, 0.3f);
    m.put<uint64_t>(store + 0x20, list);
    m.put<uint32_t>(store + 0x50, uint32_t(controls.size() + 2));
    m.put<uint64_t>(store + 0x68, values);
    uint16_t slot = 0;
    auto entry = [&](uint32_t id, uint32_t type, float v) {
        const uint64_t e = list + uint64_t(slot) * 12;
        m.put<uint32_t>(e, id);
        m.put<uint32_t>(e + 4, type);
        m.put<uint16_t>(e + 0xA, slot);
        m.put<float>(values + slot * 4ull, v);
        if (type == bs::bodyControlType) m.slots[id] = slot;
        ++slot;
    };
    entry(0x12345678u, 0x11111111u, 9.f);           // not a body control
    for (const auto &[id, v] : controls) entry(id, bs::bodyControlType, v);
    entry(0x0BADF00Du, bs::bodyControlType, 0.5f);  // a body control SixM doesn't drive
    m.valuesAt = values;
    return pedObj;
}
struct NoLog {
    std::vector<std::string> lines;
    void operator()(const char *l) { lines.emplace_back(l); }
};
bool approx(float a, float b) { return std::fabs(a - b) < 1e-4f; }
}  // namespace

void bodyShapeTest() {
    // The formulas: fat moves both inputs of each part (more up, or less up), muscle the one input; only what the
    // ped has; clamped; a setting of 0 leaves its controls out.
    {
        bs::Values base;
        for (const auto &p : bs::fatControls) base[p.more] = 0.1f, base[p.less] = 0.2f;
        for (const auto id : bs::muscleControls) base[id] = 0.3f;
        auto w = bs::wanted(base, 60, 0);
        check(w.size() == 24 && approx(w[0x722B3991u], 0.7f) && approx(w[0xE79422CFu], 0.2f), "heavier: more = base + 0.6, less stays");
        w = bs::wanted(base, -100, 0);
        check(w.size() == 24 && approx(w[0x722B3991u], 0.1f) && approx(w[0xE79422CFu], 1.2f), "leaner: less = base + 1");
        w = bs::wanted(base, 0, -40);
        check(w.size() == 14 && approx(w[0x083E8443u], -0.1f), "muscle: base - 0.4");
        w = bs::wanted(base, 100, 100);
        check(w.size() == 38 && approx(w[0x083E8443u], 1.3f) && approx(w[0xEFC858C0u], 1.1f), "both: every input");
        base[0xEFC858C0u] = 0.9f;
        check(approx(bs::wanted(base, 100, 0)[0xEFC858C0u], 1.5f), "kept inside -0.5..1.5");
        check(bs::wanted(base, 0, 0).empty(), "the person's own body: nothing");
        check(bs::wanted(base, 500, -500).size() == 38 && approx(bs::wanted(base, 500, 0)[0x722B3991u], 1.1f), "settings are clamped");
        bs::Values single{{0x722B3991u, 0.2f}};
        check(approx(bs::wanted(single, -50, 0)[0x722B3991u], -0.3f), "a part with one input goes both ways on it");
    }
    // The gate: build stamp, image size and the routines' first bytes.
    {
        FakeMemory m;
        image(m);
        bs::Chain<FakeMemory> c{m, kBase};
        check(!c.gate(), "build 1.0.2.1 with its routines passes");
        FakeMemory other;
        image(other, 1794606037u);
        check(bs::Chain<FakeMemory>{other, kBase}.gate() == std::string("needs game build 1.0.2.1"), "another build is refused");
        m.put<uint8_t>(kBase + bs::setterRva + 3, 0xCC);
        check(c.gate() && std::strstr(c.gate(), "routines"), "a changed setter is refused");
        FakeMemory empty;
        check(bs::Chain<FakeMemory>{empty, kBase}.gate() != nullptr, "an unreadable image is refused");
    }
    // The store chain and the controls.
    {
        FakeMemory m;
        image(m);
        const uint64_t p = ped(m, 1);
        bs::Chain<FakeMemory> c{m, kBase};
        bool fault = false;
        const uint64_t store = c.storeOf(p, fault);
        check(store == 0x200100000ull + 0x6000 && !fault, "ped -> entity -> components -> store");
        std::vector<bs::Control> list;
        c.controls(store, list);
        check(list.size() == 39 && list[0].id == 0x722B3991u && list[0].has && approx(list[0].value, 0.2f), "the body controls, with values");
        m.entityFaults = true;
        check(!c.storeOf(p, fault) && fault, "a fault in the entity look-up is reported");
        m.entityFaults = false;
        fault = false;
        check(!c.storeOf(0x999, fault) && !fault, "an unknown ped is no store, not a fault");
    }
    // The keeper.
    {
        FakeMemory m;
        image(m);
        const uint64_t p = ped(m, 2);
        bs::Keeper<FakeMemory> k(m, kBase);
        bs::Applied a;
        NoLog log;
        check(k.apply(1, p, 0xAAA, 0, 0, 1000, a, log) && a.state == bs::Applied::idle && m.sets.empty(), "0, 0: nothing is touched");
        check(k.apply(1, p, 0xAAA, 50, 0, 1000, a, log) && a.state == bs::Applied::settling && m.sets.empty(),
              "a new model waits for its look to settle before its own body is read");
        check(k.apply(1, p, 0xAAA, 50, 0, 3100, a, log) && a.state == bs::Applied::wrote && a.writes == 12 && k.base(0xAAA) &&
                  k.base(0xAAA)->size() == 38 && log.lines.size() == 1,
              "then read (38 controls) and fat written: 12 'more' inputs move, the 'less' inputs already hold their base");
        check(approx(m.value(0xEFC858C0u), 0.7f) && approx(m.value(0x74A5940Eu), 0.2f), "belly more = 0.2 + 0.5");
        m.sets.clear();
        check(k.apply(1, p, 0xAAA, 50, 0, 3600, a, log) && a.state == bs::Applied::kept && m.sets.empty(), "held: nothing written again");
        // The game puts its look back (an outfit change): written again.
        for (const auto &pair : bs::fatControls) m.setValue(pair.more, 0.2f);
        check(k.apply(1, p, 0xAAA, 50, 0, 4100, a, log) && a.writes == 12, "a look re-applied by the game: written again");
        // A control the game sets back every time: given up after 3 set-backs in 10 s.
        for (int i = 0; i < 4; ++i) {
            m.setValue(0x722B3991u, 0.2f);
            m.sets.clear();
            k.apply(1, p, 0xAAA, 50, 0, 4600 + i * 500, a, log);
        }
        int said = 0;
        for (const auto &l : log.lines) said += l.find("722B3991") != std::string::npos ? 1 : 0;
        check(said == 1 && a.givenUp == 1 && m.sets.empty(),
              "the fourth set-back in 10 s: that control is left to the game (and said once)");
        m.sets.clear();
        k.apply(1, p, 0xAAA, 50, 0, 7000, a, log);
        check(m.sets.empty() && a.givenUp == 1, "and stays left");
        // New values: the game gets another chance at every control.
        k.apply(1, p, 0xAAA, 50, 40, 7500, a, log);
        check(a.writes == 15 && approx(m.value(0x722B3991u), 0.7f) && approx(m.value(0x083E8443u), 0.7f), "muscle added, the given-up one tried again");
        // Fat back to 0: those controls get their own values once, muscle stays.
        m.sets.clear();
        k.apply(1, p, 0xAAA, 0, 40, 8000, a, log);
        check(a.state == bs::Applied::restored && approx(m.value(0xEFC858C0u), 0.2f) && approx(m.value(0x083E8443u), 0.7f),
              "fat to 0: its own values back");
        // Everything back to 0: the muscle inputs back once, then nothing.
        k.apply(1, p, 0xAAA, 0, 0, 8500, a, log);
        check(approx(m.value(0x083E8443u), 0.3f) && !k.subject(1)->touched, "own body: everything back");
        m.sets.clear();
        m.setValue(0x083E8443u, 0.9f);  // the game's own business now
        k.apply(1, p, 0xAAA, 0, 0, 9000, a, log);
        check(m.sets.empty(), "and the game's values are not touched again");
        // A second ped of the same model: the base is known, no wait.
        const uint64_t q = ped(m, 3);
        k.apply(2, q, 0xAAA, -100, 0, 9000, a, log);
        check(a.writes == 12 && approx(m.value(0x74A5940Eu), 1.2f) && log.lines.size() == 2, "a model's base is kept: leaner at once");
        // A new ped for the subject (a replica made again): armed afresh.
        const uint64_t r = ped(m, 4);
        k.apply(2, r, 0xAAA, -100, 0, 9500, a, log);
        check(a.writes == 12 && k.subject(2)->ped == r, "a new ped for a subject: armed afresh");
        k.forget(2);
        check(!k.subject(2), "forgotten");
        // A setter fault is reported to the caller (the module switches off).
        m.setFaults = true;
        check(!k.apply(3, ped(m, 5), 0xAAA, 30, 0, 10000, a, log), "a fault in the setter is reported");
    }
    // Audit 0.2.40 S13: a subject forgotten while its ped kept SixM's values (a replica out of sight for a pass) and armed
    // again with the same values: nothing is written, but the values count as SixM's, so the owner's later reset to 0, 0
    // gives the ped its own body back (it stayed at belly 0.800 before).
    {
        FakeMemory m;
        image(m);
        const uint64_t p = ped(m, 6);
        bs::Keeper<FakeMemory> k(m, kBase);
        bs::Applied a;
        NoLog log;
        k.apply(7, p, 0xBBB, 60, 0, 1000, a, log);
        k.apply(7, p, 0xBBB, 60, 0, 3100, a, log);
        check(approx(m.value(0xEFC858C0u), 0.8f), "belly written: 0.2 + 0.6");
        k.forget(7);
        m.sets.clear();
        k.apply(7, p, 0xBBB, 60, 0, 3600, a, log);
        check(m.sets.empty() && k.subject(7)->touched && k.subject(7)->written.size() == 12,
              "armed again: nothing to write, the 12 inputs that differ from the own body count as SixM's");
        k.apply(7, p, 0xBBB, 0, 0, 4100, a, log);
        check(a.state == bs::Applied::restored && approx(m.value(0xEFC858C0u), 0.2f) && !k.subject(7)->touched,
              "the owner's reset to 0, 0: the own body back");
    }
    // Audit 0.2.40 M14: model 0 (the model could not be read) never shares a cached base: each subject reads its own.
    {
        FakeMemory m;
        image(m);
        bs::Keeper<FakeMemory> k(m, kBase);
        bs::Applied a;
        NoLog log;
        const uint64_t p = ped(m, 8);
        k.apply(1, p, 0, 50, 0, 1000, a, log);
        k.apply(1, p, 0, 50, 0, 3100, a, log);
        check(a.state == bs::Applied::wrote && a.writes == 12 && !k.base(0), "written, no base cached for model 0");
        const uint64_t q = ped(m, 9);
        m.setValue(0xEFC858C0u, 0.4f);  // this person's own belly
        k.apply(2, q, 0, 50, 0, 3200, a, log);
        check(a.state == bs::Applied::settling, "another model-0 ped waits to read its own body");
        k.apply(2, q, 0, 50, 0, 5300, a, log);
        check(a.state == bs::Applied::wrote && approx(m.value(0xEFC858C0u), 0.9f), "and is shaped from it (0.4 + 0.5)");
    }
    // Audit 0.2.40 S14 (adapters/larp/replica_lookup.hpp): without ViceHook's handle export, a ped found near a replica is
    // that replica only when it stands on the replica's pose, has the replica's known model, is not the player, is no
    // other replica's and is not known to belong to another script than ViceHook's.
    {
        namespace rl = sixm::larp;
        const float onPose = 0.2f * 0.2f, metreAway = 1.0f;
        check(rl::replicaCandidate(onPose, 0xAAA, 0xAAA, false, false), "on the pose, same model: the replica");
        check(rl::replicaCandidate(onPose, 0xAAA, 0xAAA, false, false, rl::ReplicaOwner::thisScript), "and owned by ViceHook's script");
        check(!rl::replicaCandidate(onPose, 0xAAA, 0xAAA, false, false, rl::ReplicaOwner::other), "an NPC of another script: never");
        check(!rl::replicaCandidate(metreAway, 0xAAA, 0xAAA, false, false), "1 m away: someone else");
        check(!rl::replicaCandidate(onPose, 0xBBB, 0xAAA, false, false), "another model: someone else");
        check(!rl::replicaCandidate(onPose, 0, 0, false, false) && !rl::replicaCandidate(onPose, 0xAAA, 0, false, false),
              "an unknown model is never guessed");
        check(!rl::replicaCandidate(onPose, 0xAAA, 0xAAA, true, false), "never the player");
        check(!rl::replicaCandidate(onPose, 0xAAA, 0xAAA, false, true), "never a ped another replica has");
        check(rl::replicaReach <= 0.35f, "the reach is as tight as the emotes'");
    }

    // 0.2.40: body types and per-part sliders. A part adds to Body Fat (its fat pairs) or Muscle (its muscle inputs); the
    // shape keys move the game's own breast, belly, hip and butt controls; only what the ped has.
    {
        namespace lk = sixm::look;
        bs::Values base;
        for (const auto &c : bs::partControls) {
            base[c.more] = 0.1f;
            if (c.less) base[c.less] = 0.2f;
        }
        lk::Shape sh;
        sh.d.parts[lk::chestFat] = 50;
        auto w = bs::wanted(base, sh);
        check(w.size() == 2 && approx(w[0xFBC18785u], 0.6f) && approx(w[0x47164EB7u], 0.2f),
              "chest fat +50: only the chest's pair, its 'more' input +0.5 (its 'less' held at its own)");
        sh = {};
        sh.fat = 20;
        sh.d.parts[lk::bellyFat] = -50;
        w = bs::wanted(base, sh);
        check(approx(w[0x74A5940Eu], 0.5f) && approx(w[0x9FFEC641u], 0.5f) && approx(w[0xEFC858C0u], 0.1f),
              "Body Fat 20 + belly -50 = -30 on the belly and love handles: their 'less' inputs +0.3");
        check(approx(w[0xFBC18785u], 0.3f), "and every other part has Body Fat's +0.2");
        sh = {};
        sh.muscle = 10;
        sh.d.parts[lk::armsMuscle] = 40;
        w = bs::wanted(base, sh);
        check(approx(w[0xC0FD5915u], 0.6f) && approx(w[0xA981E727u], 0.6f) && approx(w[0x083E8443u], 0.2f),
              "Muscle 10 + arms 40: biceps and triceps +0.5, the back +0.1");
        sh = {};
        sh.d.parts[lk::hipWidth] = 60;
        sh.d.parts[lk::breasts] = -40;
        sh.d.parts[lk::bellyRound] = -30;
        w = bs::wanted(base, sh);
        check(w.size() == 4 && approx(w[0x6C83D62Bu], 0.7f) && approx(w[0x48F90678u], 0.6f) && approx(w[0xA1AEDE2Au], -0.2f),
              "shape keys: a single input goes both ways, the breast pair like fat");
        bs::Values man = base;
        man.erase(0x377B0101u), man.erase(0x48F90678u);
        check(bs::wanted(man, sh).size() == 2, "a body without breast controls gets none written");  // hip width, belly round
        sh = {};
        sh.fat = 100;
        sh.d.parts[lk::neckFat] = 100;
        check(approx(bs::wanted(base, sh)[0x334633C1u], 1.5f), "sums stay inside -0.5..1.5");
        check(bs::ours(0x377B0101u) && bs::ours(0x5A502AE2u) && !bs::ours(0x0BADF00Du) && bs::inputCount == 43, "the 43 inputs");
        int inputs = 0;
        for (const auto &c : bs::partControls) inputs += c.less ? 2 : 1;
        check(inputs == bs::inputCount, "inputCount counts partControls");
        // Every type is in range and its key is the server's; choosing one sets the parts, a change makes it custom.
        for (int t = 0; t < lk::typeCount; ++t)
            for (int i = 0; i < lk::partCount; ++i)
                check(lk::types[t].parts[i] >= -100 && lk::types[t].parts[i] <= 100, "preset values in range");
        lk::ShapeDetail d;
        lk::applyType(d, lk::heavy);
        check(d.type == lk::heavy && d.parts[lk::bellyFat] == 100 && lk::typeOfParts(d) == lk::heavy, "Heavy");
        lk::applyType(d, lk::own);
        check(!d.anyParts() && lk::typeOfParts(d) == lk::own, "Own Build: every part 0");
        check(lk::partIndex("butt_size") == lk::buttSize && lk::faceIndex("neck_sides") == lk::neckSides && lk::typeIndex("stocky") == lk::stocky &&
                  lk::partIndex("nose") < 0, "keys");
    }
    // 0.2.41 run guard: a hold leaves its parts at the person's own values; each level holds the one before it too.
    {
        namespace lk = sixm::look;
        bs::Values base;
        for (const auto &c : bs::partControls) {
            base[c.more] = 0.1f;
            if (c.less) base[c.less] = 0.2f;
        }
        lk::Shape sh;
        sh.fat = 100;
        sh.muscle = 100;
        sh.d.parts[lk::bellyRound] = 50;
        sh.d.parts[lk::hipWidth] = 50;
        const auto full = bs::wanted(base, sh);
        check(full.size() == 40 && full.count(0xFBC18785u) && full.count(0x9E37DC2Eu), "fat, muscle and two shape keys: 40 inputs");
        const auto torso = bs::wanted(base, sh, bs::Hold::torso);
        // chest pair, belly pair, love-handle pair (belly), chest muscle, belly and love-handle muscle, belly roundness
        check(torso.size() == 40 - 10 && !torso.count(0xFBC18785u) && !torso.count(0x47164EB7u) && !torso.count(0xEFC858C0u) &&
                  !torso.count(0xB0C81E7Fu) && !torso.count(0xF8CA1901u) && !torso.count(0x860A629Au) && !torso.count(0xA1AEDE2Au),
              "torso: chest and belly fat and muscle and belly roundness stay the person's own");
        check(torso.count(0x525A6395u) && torso.count(0x722B3991u) && torso.count(0x6C83D62Bu), "torso: legs, back and hips still shaped");
        const auto lower = bs::wanted(base, sh, bs::Hold::lower);
        // and the hips, butt, thighs, calves pairs (8), hips, butt, thigh, calf muscle (4), hip width
        check(lower.size() == 30 - 13 && !lower.count(0x525A6395u) && !lower.count(0x4C92B04Au) && !lower.count(0x9E37DC2Eu) &&
                  !lower.count(0x6C83D62Bu) && !lower.count(0xFBC18785u),
              "lower: hips, butt and legs held too");
        check(lower.count(0x722B3991u) && lower.count(0xC8A41369u) && lower.count(0x083E8443u), "lower: back, arms and neck still shaped");
        check(bs::wanted(base, sh, bs::Hold::all).empty(), "all: nothing written");
        check(std::string(bs::holdName(bs::Hold::lower)) == "chest, belly, hips and legs", "hold names");

        // The keeper: a part held now that was written before gets its own value back once; released, it is written again.
        FakeMemory m;
        image(m);
        bs::Keeper<FakeMemory> k(m, kBase);
        const uint64_t p = ped(m, 40);
        NoLog log;
        bs::Applied a;
        k.apply(1, p, 0xCCC, 100, 0, 1000, a, log);
        k.apply(1, p, 0xCCC, 100, 0, 3100, a, log);
        check(a.writes == 12 && approx(m.value(0xEFC858C0u), 1.2f), "heavy: every fat pair's 'more' input written");
        m.sets.clear();
        check(k.apply(1, p, 0xCCC, lk::Shape{100, 0, {}}, 3600, a, log, bs::Hold::torso) && a.state == bs::Applied::restored &&
                  a.writes == 3 && approx(m.value(0xEFC858C0u), 0.2f) && approx(m.value(0xFBC18785u), 0.2f) &&
                  approx(m.value(0x525A6395u), 1.2f),
              "torso held: chest, belly and love handles back to their own values, legs stay heavy");
        m.sets.clear();
        check(k.apply(1, p, 0xCCC, lk::Shape{100, 0, {}}, 4100, a, log, bs::Hold::torso) && m.sets.empty(), "held: nothing written");
        check(k.apply(1, p, 0xCCC, lk::Shape{100, 0, {}}, 4600, a, log, bs::Hold::all) && a.writes == 9 && !k.subject(1)->touched &&
                  approx(m.value(0x525A6395u), 0.2f),
              "all held: the player's own ped is the person's own body");
        m.sets.clear();
        check(k.apply(1, p, 0xCCC, lk::Shape{100, 0, {}}, 5100, a, log) && a.writes == 12 && approx(m.value(0xEFC858C0u), 1.2f),
              "released: shaped again");
    }
    // The run guard's rules: a level more every 2 s of asking to run and walking; the level that brings the run back
    // stays; with every part held and still walking it is not the body: shape back on, rest a minute.
    {
        bs::RunGuard g;
        NoLog log;
        const bs::Gait stuck{true, true, false}, runs{true, true, true}, idle{true, false, false}, car{false, true, false};
        check(!g.update(1000, true, stuck, log) && g.hold() == bs::Hold::none, "first sight of a walk: no hold yet");
        check(!g.update(2500, true, stuck, log) && g.hold() == bs::Hold::none, "1.5 s: still none");
        check(g.update(3000, true, stuck, log) && g.hold() == bs::Hold::torso && log.lines.size() == 1, "2 s asking and walking: torso");
        check(!g.update(4000, true, idle, log) && !g.update(9000, true, car, log) && g.hold() == bs::Hold::torso,
              "not asking to run, or in a car: no evidence, the level stays");
        check(!g.update(9500, true, stuck, log) && g.update(11500, true, stuck, log) && g.hold() == bs::Hold::lower, "2 s more: lower");
        check(!g.update(12000, true, runs, log) && g.settled() && g.hold() == bs::Hold::lower && log.lines.size() == 3 &&
                  log.lines.back().find("runs again with chest, belly, hips and legs") != std::string::npos,
              "runs: the level is kept and logged");
        check(!g.update(20000, true, stuck, log) && !g.update(30000, true, stuck, log) && g.hold() == bs::Hold::lower,
              "settled: a later walk (a place that makes everyone walk) changes nothing");
        g.reset();
        check(g.hold() == bs::Hold::none && !g.settled(), "a new ped, model or shape: from the start");
        check(!g.update(1000, true, runs, log) && g.hold() == bs::Hold::none && !g.settled(), "running shaped: nothing to do");
        log.lines.clear();
        g.update(2000, true, stuck, log);
        g.update(4000, true, stuck, log);
        g.update(6000, true, stuck, log);
        g.update(8000, true, stuck, log);
        check(g.hold() == bs::Hold::all, "three levels: every part");
        check(g.update(10000, true, stuck, log) && g.hold() == bs::Hold::none && log.lines.size() == 4 &&
                  log.lines.back().find("not the body shape") != std::string::npos,
              "still walking with the own body: not the shape, the shape goes back on");
        check(!g.update(12000, true, stuck, log) && !g.update(69000, true, stuck, log) && g.hold() == bs::Hold::none, "resting a minute");
        g.update(70000, true, stuck, log);
        check(g.update(72000, true, stuck, log) && g.hold() == bs::Hold::torso, "then watching again");
        check(g.update(73000, false, stuck, log) && g.hold() == bs::Hold::none, "no body on the player: no hold");
    }
    // The run assist (0.2.41 hotfix): any player, shaped or not; every 2 s of asking to run and walking, logged on the
    // first, every 10th and the first run after.
    {
        bs::RunAssist a;
        NoLog log;
        const bs::Gait stuck{true, true, false}, runs{true, true, true}, idle{true, false, false}, car{false, true, false};
        check(!a.update(1000, stuck, log) && !a.update(2500, stuck, log), "assist: not before 2 s of asking and walking");
        check(a.update(3000, stuck, log) && a.assists() == 1 && a.logThis(), "assist: 2 s -> the first assist, logged");
        check(!a.update(4000, idle, log) && !a.update(4500, car, log), "assist: not asking or in a car: nothing");
        check(!a.update(5000, stuck, log) && a.update(7000, stuck, log) && a.assists() == 2 && !a.logThis(), "assist: again after 2 s more, quiet");
        check(!a.update(7500, runs, log) && log.lines.size() == 1 && log.lines[0].find("runs again (after 2") != std::string::npos,
              "assist: the run that follows is logged once");
        check(!a.update(8000, runs, log) && log.lines.size() == 1, "assist: once");
        for (uint64_t t = 9000; a.assists() < 10; t += 2000) a.update(t, stuck, log);
        check(a.logThis(), "assist: every 10th logged");
        a.reset();
        check(a.assists() == 0 && !a.update(1000, runs, log), "assist: a new ped or model starts again; running needs nothing");
    }
    // The gait log (0.2.42): a sample every 5 s while moving on foot in the first 3 minutes, the top speed of every pass,
    // then one summary.
    {
        bs::GaitLog g;
        using A = bs::GaitLog::Act;
        check(g.update(1000, true, 0.2f, false, false) == A::none, "gait: standing is not sampled");
        check(g.update(1500, true, 1.4f, false, false) == A::sample && g.samples() == 1, "gait: walking is sampled");
        check(g.update(2000, true, 6.8f, true, true) == A::none && g.top() > 6.7f, "gait: not before 5 s, but the top speed counts");
        check(g.update(3000, false, 9.f, false, false) == A::none && g.top() < 6.9f, "gait: a car's speed is not the legs'");
        check(g.update(6500, true, 4.5f, true, false) == A::sample && g.ran() == 1 && g.sprinted() == 0, "gait: a running sample");
        check(g.update(11500, true, std::nanf(""), false, false) == A::none, "gait: no speed, no sample");
        check(g.update(180999, true, 2.f, false, false) == A::sample && g.samples() == 3, "gait: samples until 3 minutes");
        check(g.update(181000, true, 2.f, false, false) == A::summary, "gait: then one summary");
        check(g.update(190000, true, 2.f, false, false) == A::none && g.update(200000, true, 2.f, false, false) == A::none,
              "gait: and nothing after it");
        g.reset();
        check(g.update(1000, true, 0.f, false, false) == A::none && g.update(181000, true, 0.f, false, false) == A::none,
              "gait: a body that never moved has no summary");
    }
    // The keeper with a whole shape: parts are written like fat and muscle, a parts change gives the game another chance.
    {
        FakeMemory m;
        image(m);
        bs::Keeper<FakeMemory> k(m, kBase);
        bs::Applied a;
        NoLog log;
        const uint64_t p = ped(m, 10);
        sixm::look::Shape sh;
        sh.d.parts[sixm::look::legsFat] = 30;
        k.apply(7, p, 0xCCC, sh, 1000, a, log);
        k.apply(7, p, 0xCCC, sh, 3100, a, log);
        check(a.state == bs::Applied::wrote && a.writes == 2 && approx(m.value(0x525A6395u), 0.5f) && approx(m.value(0x4C92B04Au), 0.5f),
              "legs fat +30: thighs and calves");
        sh.d.parts[sixm::look::legsFat] = 0;
        k.apply(7, p, 0xCCC, sh, 3600, a, log);
        check(a.state == bs::Applied::restored && approx(m.value(0x525A6395u), 0.2f), "back to 0: their own values once");
        k.apply(7, p, 0xCCC, sh, 4100, a, log);
        check(a.writes == 0, "then nothing");
    }
    // The face (adapters/larp/face_shape.hpp): the table, the values, the head's directions, the offsets and the pose.
    {
        namespace fs = sixm::larp::face_shape;
        namespace lk = sixm::look;
        check(fs::joaat("adder") == 0xB779A091u && fs::joaat("ADDER") == 0xB779A091u, "joaat (lower case)");
        for (int i = 0; i < lk::faceCount; ++i) {
            check(fs::controls[i].face == i, "the face table follows body_look.hpp's order");
            check(fs::controls[i].lo < 0 && fs::controls[i].hi > 0, "every control goes both ways");
        }
        check(fs::controls[lk::headWidth].hi <= 0.10f && fs::controls[lk::eyeSize].hi <= 0.12f, "the head and eyes grow only a little");
        check(approx(fs::valueOf(lk::jawWidth, 100), 0.25f) && approx(fs::valueOf(lk::jawWidth, -100), -0.25f) &&
                  approx(fs::valueOf(lk::headWidth, -50), -0.075f) && approx(fs::valueOf(lk::headWidth, 300), 0.10f) && fs::valueOf(lk::jawWidth, 0) == 0,
              "a slider in the control's units, clamped");
        const float eyeL[3] = {0.03f, 0.1f, 1.7f}, eyeR[3] = {-0.03f, 0.1f, 1.7f}, head[3] = {0, 0, 1.7f}, neck[3] = {0, 0, 1.5f};
        fs::Basis b;
        check(fs::basisOf(eyeL, eyeR, head, neck, b) && approx(b.side[0], 1) && approx(b.up[2], 1) && approx(b.fwd[1], 1),
              "side to the left eye, up from the neck, forward to the eyes");
        check(!fs::basisOf(eyeL, eyeL, head, neck, b), "no basis from one point");

        // A stand-in skeleton: every bone of the table at its own slot, identity rotations, the head facing +y.
        struct FakeSkel {
            std::map<std::string, int> bones;
            int slotsN = 40;
            bool noHead = false;
            uintptr_t skel() const { return 0x5000; }
            int slots() const { return slotsN; }
            int bone(const char *name) {
                auto it = bones.find(name);
                if (it != bones.end()) return it->second;
                const int i = int(bones.size());
                bones[name] = i;
                return i;
            }
            int slot(int b) const { return b < slotsN ? b : -1; }
            int parent(int b) const { return b + 100; }
            bool worldPos(int b, float *o) {
                if (noHead) return false;
                const float l[3] = {0.03f, 0.1f, 1.7f}, r[3] = {-0.03f, 0.1f, 1.7f}, h[3] = {0, 0, 1.7f}, n[3] = {0, 0, 1.5f};
                const float *src = b == bone("fb_l_eyeball") ? l : b == bone("fb_r_eyeball") ? r : b == bone("skel_head") ? h
                                 : b == bone("skel_neck1") ? n : h;
                std::memcpy(o, src, 12);
                return true;
            }
            bool worldRot(int, float *q) { q[0] = q[1] = q[2] = 0, q[3] = 1; return true; }
        } g;
        lk::ShapeDetail d;
        d.face[lk::jawWidth] = 100;
        d.face[lk::chinForward] = 100;
        d.face[lk::cheeksOut] = 100;
        d.face[lk::eyeSize] = -100;
        fs::Set S;
        check(fs::build(g, d.face, nullptr, S) && S.n == 13 && S.skel == 0x5000 && S.slots == 40, "every head bone of the table gets an entry");
        auto edit = [&](const char *name) -> const fs::Edit * {
            for (int i = 0; i < S.n; ++i) if (S.e[i].bone == g.bone(name)) return &S.e[i];
            return nullptr;
        };
        const fs::Edit *jaw = edit("fb_jaw"), *chin = edit("bm_chin"), *cl = edit("bm_l_cheek"), *cr = edit("bm_r_cheek"),
                       *eye = edit("fb_l_eyeball"), *headE = edit("bm_head");
        check(jaw && approx(jaw->s[0], 1.25f) && approx(jaw->s[1], 1) && approx(jaw->s[2], 1), "jaw width: the jaw's side axis x1.25");
        check(chin && approx(chin->t[1], 0.012f) && approx(chin->t[0], 0) && approx(chin->t[2], 0), "chin forward: 12 mm forward");
        check(cl && cr && approx(cl->t[0], 0.010f) && approx(cr->t[0], -0.010f), "cheekbones out: mirrored");
        check(eye && approx(eye->s[0], 0.88f) && approx(eye->s[2], 0.88f), "eye size: every axis");
        check(headE && approx(headE->s[0], 1) && approx(headE->t[0], 0), "a control at 0 holds the game's own value");
        g.noHead = true;
        fs::Set none;
        check(!fs::build(g, d.face, nullptr, none), "no head to steer by: nothing is bound");
        g.noHead = false;

        // The pose: offsets on the game's own values; never on SixM's own from the frame before.
        std::vector<float> buf(size_t(40) * 12, 0.f);
        for (int sl = 0; sl < 40; ++sl) buf[size_t(sl) * 12 + 8] = buf[size_t(sl) * 12 + 9] = buf[size_t(sl) * 12 + 10] = 1.f;
        float *chinPose = buf.data() + size_t(chin->slot) * 12;
        chinPose[5] = 0.05f;
        check(fs::pose(S, buf.data(), 40) && approx(chinPose[5], 0.062f), "the chin goes 12 mm forward of the game's");
        check(fs::pose(S, buf.data(), 40) && approx(chinPose[5], 0.062f), "the game did not pose it again: still 12 mm, not 24");
        chinPose[5] = 0.07f;  // the game posed it again
        fs::pose(S, buf.data(), 40);
        check(approx(chinPose[5], 0.082f), "a new pose of the game: 12 mm forward of that");
        float *jawPose = buf.data() + size_t(jaw->slot) * 12;
        check(approx(jawPose[8], 1.25f), "the jaw scaled");
        check(!fs::pose(S, buf.data(), 39), "a skeleton with another slot count is left alone");
        // Rebinding carries what is known of the game's own values over (no jump from SixM's own offsets).
        fs::Set again;
        lk::ShapeDetail zero{};
        fs::build(g, zero.face, &S, again);
        fs::pose(again, buf.data(), 40);
        check(approx(chinPose[5], 0.07f) && approx(jawPose[8], 1.f), "all 0: the game's own values come back");

        // Every skeleton SixM shapes: found by the pose thread, rebound at most every 100 ms, a slot per subject.
        static fs::Table t;  // large: not on the stack
        check(!t.find(0x5000) && t.bind(1, S, 1000) == fs::Table::Bound::ok && t.find(0x5000) && t.live(1), "bound and found");
        check(t.bind(1, S, 1050) == fs::Table::Bound::later && t.bind(1, S, 1100) == fs::Table::Bound::ok, "at most every 100 ms");
        fs::Set other = S;
        other.skel = 0x6000;
        check(t.bind(2, other, 1100) == fs::Table::Bound::ok && t.find(0x6000) && t.find(0x5000) && t.used() == 2, "two subjects");
        other.skel = 0x7000;
        check(t.bind(2, other, 1300) == fs::Table::Bound::ok && !t.find(0x6000) && t.find(0x7000), "a new skeleton replaces the old");
        t.clear(1);
        check(!t.find(0x5000) && !t.live(1) && t.used() == 1, "cleared");
        for (uint64_t key = 10; key < 10 + fs::Table::size; ++key) {
            fs::Set x = S;
            x.skel = 0x10000 + key;
            t.bind(key, x, 5000);
        }
        check(t.used() == fs::Table::size && t.bind(999, S, 6000) == fs::Table::Bound::full, "a full table says so");
        t.clearAll();
        check(!t.used() && !t.find(0x7000), "clearAll");

        // The gate: the four routines and the pose routine's first bytes, as build 1.0.2.1 has them.
        FakeMemory m;
        for (const auto &sg : fs::sigs) m.put(kBase + sg.rva, sg.b, sg.n);
        m.put(kBase + fs::poseRoutine.rva, fs::poseRoutine.b, fs::poseRoutine.n);
        check(!fs::gate(m, kBase), "the face's gate passes on 1.0.2.1");
        m.put<uint8_t>(kBase + fs::skelPoseRva, 0xE9);  // another mod's jump
        check(fs::gate(m, kBase) && std::string(fs::gate(m, kBase)).find("pose routine") != std::string::npos, "a hooked pose routine: off");
        m.put<uint8_t>(kBase + fs::worldRotRva, 0xCC);
        check(fs::gate(m, kBase) && std::string(fs::gate(m, kBase)).find("skeleton routines") != std::string::npos, "another build: off");
    }
}

// The creator body's personality (adapters/larp/ped_personality.hpp, 0.2.42): the build gate, the call through the
// game's setter, the keeper's rules and the lead each creator person gets. No game is involved.
void pedPersonalityTest() {
    namespace pp = sixm::larp::ped_personality;
    struct Memory : FakeMemory {
        std::map<std::pair<uint64_t, uint64_t>, uint64_t> peds;  // script reference -> ped object
        bool resolveFaults{};
        mutable bool setterFaults{};
        mutable std::vector<std::pair<uint32_t, uint32_t>> calls;  // (ECS id, hash)
        bool resolve(uint64_t a, uint64_t b, uint64_t &out) const {
            if (resolveFaults) return false;
            const auto it = peds.find({a, b});
            out = it == peds.end() ? 0 : it->second;
            return true;
        }
        bool setPersonality(uint32_t ecs, uint32_t hash) const {
            if (setterFaults) return false;
            calls.emplace_back(ecs, hash);
            return true;
        }
    };
    // The gate: PE stamp and size, the resolver's and the setter's first bytes.
    {
        Memory m;
        check(pp::gate(m, kBase) != nullptr, "personality gate: nothing readable, off");
        image(m);
        check(pp::gate(m, kBase) && std::string(pp::gate(m, kBase)).find("personality routine") != std::string::npos,
              "personality gate: no setter bytes, off");
        m.put(kBase + pp::setterRva, pp::setterPrologue, sizeof pp::setterPrologue);
        check(!pp::gate(m, kBase), "personality gate: passes on 1.0.2.1");
        m.put<uint8_t>(kBase + pp::setterRva, 0xE9);  // another mod's jump
        check(pp::gate(m, kBase) != nullptr, "personality gate: a hooked setter, off");
        Memory other;
        image(other, bs::gameBuild + 1);
        other.put(kBase + pp::setterRva, pp::setterPrologue, sizeof pp::setterPrologue);
        check(pp::gate(other, kBase) && std::string(pp::gate(other, kBase)).find("1.0.2.1") != std::string::npos,
              "personality gate: another build, off");
    }
    // The call: the script reference resolved to the ped object, its ECS id, the setter with the hash.
    {
        Memory m;
        m.peds[{7, 9}] = 0x300000000ull;
        m.put<uint32_t>(0x300000000ull + bs::ecsOffset, 0x1234);
        bool fault = true;
        check(pp::apply(m, 7, 9, pp::jason, fault) && !fault && m.calls.size() == 1 && m.calls[0] == std::make_pair(0x1234u, pp::jason),
              "apply: the setter gets the ECS id and the hash");
        check(!pp::apply(m, 7, 10, pp::lucia, fault) && !fault && m.calls.size() == 1, "apply: an unknown ped is not set");
        m.peds[{8, 8}] = 0x310000000ull;  // a ped object whose ECS id can't be read
        check(!pp::apply(m, 8, 8, pp::lucia, fault) && !fault && m.calls.size() == 1, "apply: no ECS id, no call");
        m.setterFaults = true;
        check(!pp::apply(m, 7, 9, pp::jason, fault) && fault, "apply: a fault in the setter is reported");
        m.setterFaults = false;
        m.resolveFaults = true;
        check(!pp::apply(m, 7, 9, pp::jason, fault) && fault, "apply: a fault in the resolver is reported");
    }
    // The keeper: a new body is set at once, then checked every 2 s; at most 5 re-applies a minute, then left alone.
    {
        pp::Keeper k;
        using A = pp::Keeper::Act;
        check(k.update(1000, 0, pp::jason, 1, true) == A::none, "keeper: no SixM body, nothing");
        check(k.update(1000, 42, pp::jason, 0x674A4A31u, true) == A::apply && k.applies() == 1, "keeper: a body with another one: set");
        check(k.update(1500, 42, pp::jason, 0x674A4A31u, true) == A::none, "keeper: not before 2 s");
        check(k.update(3000, 42, pp::jason, pp::jason, true) == A::none, "keeper: the wanted one: nothing");
        check(k.update(5000, 42, pp::jason, 0x674A4A31u, false) == A::none, "keeper: no answer: nothing");
        for (uint64_t t = 7000; t < 15000; t += 2000) k.update(t, 42, pp::jason, 0x674A4A31u, true);
        check(k.applies() == 5, "keeper: 5 in the minute");
        check(k.update(15000, 42, pp::jason, 0x674A4A31u, true) == A::giveUp, "keeper: the 6th gives up (once)");
        check(k.update(80000, 42, pp::jason, 0x674A4A31u, true) == A::none, "keeper: given up until the body changes");
        check(k.update(81000, 43, pp::jason, 0x674A4A31u, true) == A::apply && k.applies() == 1, "keeper: a new body starts again");
        check(k.update(84000, 43, pp::lucia, pp::jason, true) == A::apply && k.want() == pp::lucia, "keeper: a new wish starts again");
    }
    // Every creator person gets a lead: Lucia's for a woman's body, Jason's for a man's (never an arcade personality).
    {
        std::size_t men = 0, women = 0;
        for (const auto &f : sixm::larp::creatorFaces) {
            check(f.body == 'm' || f.body == 'f', "every creator person has a man's or a woman's body");
            const uint32_t want = pp::leadFor(f.body);
            check(want == (f.body == 'f' ? pp::lucia : pp::jason), "the lead of the body's build");
            men += f.body == 'm';
            women += f.body == 'f';
        }
        check(men > 0 && women > 0, "people of both builds");
        check(pp::leadFor('f') == 0xD058819Fu && pp::leadFor('m') == 0x072B3FF4u, "joaat(player_lucia), joaat(player_jason)");
        check(std::string(pp::nameOf(pp::arcadeMale)) == "player_arcade_male", "names in the log");
    }
}
