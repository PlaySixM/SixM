// Apartment doors in the game without the game: adapters/larp/home_door.hpp against a fake world, and the
// online.home_door notice into the presentation record (shared/presentation.hpp, record 15).
#include "adapters/larp/home_door.hpp"
#include "adapters/larp/context_key.hpp"
#include "shared/presentation.hpp"
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void check(bool condition, const char *description) {
    if (!condition) throw std::runtime_error(description);
}
using sixm::door::Collision;
using sixm::door::Me;
using sixm::door::Pt;
using sixm::door::Spec;

struct FakeWorld {
    Collision col = Collision::ready;
    int interior = 0;               ///< what GET_INTERIOR_AT_COORDS gives at the inside point
    bool isReady = true, valid = true;
    std::uint32_t hash = 0;         ///< the interior's name hash (0: the game says none)
    int playerInterior = 0;
    std::uint32_t room = 0;
    /// The floor: `floor` false = none anywhere; else floorOffset m from the point the probe was meant for (the probe starts
    /// 1 m above it), except within `hole` m of holeAt (no floor there: a stairwell, a wall).
    bool floor = true;
    double floorOffset = -1.0, hole = 0;
    Pt holeAt{};
    int probes = 0;
    int focusCalls = 0, clearCalls = 0, pins = 0, unpins = 0, setsCalls = 0;
    std::vector<Pt> placed;
    std::vector<std::string> lines;
    bool focused() const { return focusCalls > clearCalls; }
    bool pinned() const { return pins > unpins; }

    Collision collision(const Pt &) { return col; }
    void focus(const Pt &) { ++focusCalls; }
    void clearFocus() { ++clearCalls; }
    int interiorAt(const Pt &) { return interior; }
    bool interiorValid(int) { return valid; }
    bool ready(int) { return isReady; }
    void pin(int) { ++pins; }
    void unpin(int) { ++unpins; }
    std::uint32_t nameHash(int, Pt &origin) {
        origin = {true, 1.5, 2.5, 3.5, 0.f};
        return hash;
    }
    bool floorBelow(const Pt &from, double depth, double &z) {
        ++probes;
        if (!floor || (hole > 0 && std::hypot(from.x - holeAt.x, from.y - holeAt.y) < hole)) return false;
        z = from.z - 1.0 + floorOffset;
        return from.z - z <= depth;
    }
    std::uint32_t roomOfPlayer() { return room; }
    int activateSets(int, const std::uint32_t *, int count, int &v) {
        ++setsCalls;
        v = count;
        return count;
    }
    bool place(const Pt &p) {
        placed.push_back(p);
        return true;
    }
    int interiorOfPlayer() { return playerInterior; }
    void log(const char *l) { lines.emplace_back(l); }
    bool logged(const char *part) const {
        for (const auto &l : lines)
            if (l.find(part) != std::string::npos) return true;
        return false;
    }
};
using Machine = sixm::door::Machine<FakeWorld>;

Spec door() {
    Spec s;
    s.entrance = {true, -569.5, -613.9, 3.4, 0.1f};
    s.inside = {true, -543.3, -537.0, 73.3, 0.f};
    s.interiorHash = 0xD3312364u;
    return s;
}
Me at(const Pt &p, std::uint64_t sequence, bool mayMove = true) {
    Me m;
    m.available = true;
    m.mayMove = mayMove;
    m.interval = 7;
    m.sequence = sequence;
    m.x = p.x; m.y = p.y; m.z = p.z;
    return m;
}

// Runs the machine tick by tick (50 ms) with the player at `where(t)` until `until` ms have passed.
template <class Where> std::uint64_t run(Machine &m, FakeWorld &w, const Spec &s, std::uint64_t now, std::uint64_t until, Where where,
                                         std::uint64_t &seq) {
    for (std::uint64_t t = 0; t < until; t += 50) m.step(w, s, where(now + t, ++seq), now + t);
    return now + until;
}

void enterAndLeave() {
    FakeWorld w;
    Machine m;
    const auto s = door();
    std::uint64_t seq = 1, now = 1000;
    m.step(w, s, at(s.entrance, seq), now);
    check(m.prompt() && !m.promptExit(), "at the street door: Enter apartment");
    m.step(w, s, at({true, -560, -613.9, 3.4}, ++seq), now += 50);
    check(!m.prompt(), "away from the door: no prompt");
    m.step(w, s, at(s.entrance, ++seq), now += 50);
    check(m.press(s, at(s.entrance, seq), now), "(A) starts the transition");
    check(m.fade(now + 225) > 0.4f && m.fade(now + 225) < 0.6f, "fading out");
    // The interior is not streamed in for 2 s: nothing moves.
    now = run(m, w, s, now, 2000, [&](std::uint64_t, std::uint64_t q) { return at(s.entrance, q); }, seq);
    check(w.placed.empty() && w.focused() && m.phase() == Machine::Phase::loading, "loading: focus on the inside, nobody moved");
    w.interior = 42;
    w.hash = 0xD3312364u;
    w.isReady = false;
    now = run(m, w, s, now, 500, [&](std::uint64_t, std::uint64_t q) { return at(s.entrance, q); }, seq);
    check(w.placed.empty() && w.pinned(), "pinned in memory while it gets ready");
    w.isReady = true;
    m.step(w, s, at(s.entrance, ++seq), now += 50);
    check(w.placed.size() == 1 && std::abs(w.placed[0].z - s.inside.z) < 1e-6, "placed at the inside point once it is ready");
    check(w.logged("going in: loading the inside point") && w.logged("collision loaded at the inside point") &&
              w.logged("interior 42 found at the inside point") && w.logged("interior 42 ready after") &&
              w.logged("name 0xD3312364 (the apartment's, wanted 0xD3312364), origin 1.50, 2.50, 3.50") &&
              w.logged("floor 72.30 under the inside point (1.00 m below it)") && w.logged("moving the player in to"),
          "each step going in is logged once");
    check(w.setsCalls == 0, "no entity sets listed: none turned on");
    w.playerInterior = 42;
    const Pt standing{true, s.inside.x + 0.1, s.inside.y, s.inside.z - 0.3};
    now = run(m, w, s, now, 1000, [&](std::uint64_t, std::uint64_t q) { return at(standing, q); }, seq);
    check(m.lastOk() && !w.focused() && !w.pinned(), "confirmed inside; focus cleared and interior unpinned");
    check(w.logged("placement observed inside") && w.logged("0xD3312364") && w.logged("matches"), "the log says where and which interior");
    now = run(m, w, s, now, 600, [&](std::uint64_t, std::uint64_t q) { return at(standing, q); }, seq);
    check(m.phase() == Machine::Phase::idle && m.prompt() && m.promptExit(), "inside: Exit apartment");
    // Out again: no interior checks, back at the street door.
    w.interior = 0;
    check(m.press(s, at(standing, seq), now), "(A) inside");
    now = run(m, w, s, now, 1500, [&](std::uint64_t, std::uint64_t q) { return at(standing, q); }, seq);
    check(w.placed.size() == 2 && w.placed[1].x == s.entrance.x, "placed at the street door");
    w.playerInterior = 0;
    now = run(m, w, s, now, 1200, [&](std::uint64_t, std::uint64_t q) { return at(s.entrance, q); }, seq);
    check(m.lastOk() && w.logged("placement observed outside"), "confirmed outside");
}

void declines() {
    const auto s = door();
    {  // The interior at the inside point is another one: nobody moves.
        FakeWorld w;
        Machine m;
        w.interior = 9; w.hash = 0x12345678u;
        std::uint64_t seq = 1, now = 1000;
        m.step(w, s, at(s.entrance, seq), now);
        m.press(s, at(s.entrance, seq), now);
        run(m, w, s, now, 2000, [&](std::uint64_t, std::uint64_t q) { return at(s.entrance, q); }, seq);
        check(w.placed.empty() && !w.focused() && !w.pinned(), "a wrong interior: declined, cleaned up");
        check(w.logged("0x12345678, not the apartment's 0xD3312364"), "the log names both hashes");
    }
    {  // The game names no interior hash: allowed, and said.
        FakeWorld w;
        Machine m;
        w.interior = 9; w.hash = 0; w.playerInterior = 9;
        std::uint64_t seq = 1, now = 1000;
        m.step(w, s, at(s.entrance, seq), now);
        m.press(s, at(s.entrance, seq), now);
        now = run(m, w, s, now, 600, [&](std::uint64_t, std::uint64_t q) { return at(s.entrance, q); }, seq);
        run(m, w, s, now, 1000, [&](std::uint64_t, std::uint64_t q) { return at(s.inside, q); }, seq);
        check(m.lastOk() && w.logged("the game gave no name"), "no name hash: entered, logged");
    }
    {  // Never streams in: declined after 15 s, the player never moved.
        FakeWorld w;
        Machine m;
        std::uint64_t seq = 1, now = 1000;
        m.step(w, s, at(s.entrance, seq), now);
        m.press(s, at(s.entrance, seq), now);
        run(m, w, s, now, 17000, [&](std::uint64_t, std::uint64_t q) { return at(s.entrance, q); }, seq);
        check(w.placed.empty() && !w.focused() && w.logged("no ready interior at the inside point"), "load deadline: stays at the door");
    }
    {  // The character changes while loading.
        FakeWorld w;
        Machine m;
        w.col = Collision::waiting;
        std::uint64_t seq = 1, now = 1000;
        m.step(w, s, at(s.entrance, seq), now);
        m.press(s, at(s.entrance, seq), now);
        now = run(m, w, s, now, 1000, [&](std::uint64_t, std::uint64_t q) { return at(s.entrance, q); }, seq);
        auto other = at(s.entrance, ++seq);
        other.interval = 8;
        m.step(w, s, other, now);
        check(m.phase() == Machine::Phase::fadeIn && !w.focused() && w.placed.empty(), "a new character: declined, focus cleared");
    }
    {  // The door changes (another apartment) before the player moved.
        FakeWorld w;
        Machine m;
        w.col = Collision::waiting;
        std::uint64_t seq = 1, now = 1000;
        m.step(w, s, at(s.entrance, seq), now);
        m.press(s, at(s.entrance, seq), now);
        now = run(m, w, s, now, 800, [&](std::uint64_t, std::uint64_t q) { return at(s.entrance, q); }, seq);
        auto moved = s;
        moved.inside.x += 30;
        m.step(w, moved, at(s.entrance, ++seq), now);
        check(m.phase() == Machine::Phase::fadeIn && w.logged("the door changed"), "a changed door ends the transition");
    }
    {  // Walking away during the fade.
        FakeWorld w;
        Machine m;
        std::uint64_t seq = 1, now = 1000;
        m.step(w, s, at(s.entrance, seq), now);
        m.press(s, at(s.entrance, seq), now);
        m.step(w, s, at({true, s.entrance.x + 5, s.entrance.y, s.entrance.z}, ++seq), now + 100);
        check(w.placed.empty() && w.logged("walked away"), "walked away from the door");
    }
}

void fallback() {
    FakeWorld w;
    Machine m;
    const auto s = door();
    w.interior = 5; w.hash = s.interiorHash;
    std::uint64_t seq = 1, now = 1000;
    m.step(w, s, at(s.entrance, seq), now);
    m.press(s, at(s.entrance, seq), now);
    now = run(m, w, s, now, 600, [&](std::uint64_t, std::uint64_t q) { return at(s.entrance, q); }, seq);
    check(w.placed.size() == 1, "placed inside");
    // Falls through the floor: 9.8 m/s^2.
    const auto t0 = now;
    now = run(m, w, s, now, 3600, [&](std::uint64_t t, std::uint64_t q) {
        const double dt = double(t - t0) / 1000.0;
        return at({true, s.inside.x, s.inside.y, s.inside.z - 4.9 * dt * dt}, q);
    }, seq);
    check(w.placed.size() == 2 && w.placed[1].x == s.entrance.x && w.logged("back to the door"), "a fall: taken back to the door");
    now = run(m, w, s, now, 1200, [&](std::uint64_t, std::uint64_t q) { return at(s.entrance, q); }, seq);
    check(!m.lastOk() && m.fellBack() && w.logged("back at the door after a failed entry"), "the fallback is not a success");
    check(!w.focused() && !w.pinned(), "cleaned up after the fallback");
    // A settled placement 2.5 m under the target (a floor lower than the data said) still counts.
    FakeWorld w2;
    Machine m2;
    w2.interior = 5; w2.playerInterior = 5;
    seq = 1; now = 1000;
    m2.step(w2, s, at(s.entrance, seq), now);
    m2.press(s, at(s.entrance, seq), now);
    now = run(m2, w2, s, now, 600, [&](std::uint64_t, std::uint64_t q) { return at(s.entrance, q); }, seq);
    run(m2, w2, s, now, 1200, [&](std::uint64_t, std::uint64_t q) { return at({true, s.inside.x, s.inside.y, s.inside.z - 2.5}, q); }, seq);
    check(m2.lastOk(), "landed on a floor 2.5 m lower: inside");
    // Placed but not in an interior: not inside (fallback).
    FakeWorld w3;
    Machine m3;
    w3.interior = 5; w3.playerInterior = 0;
    seq = 1; now = 1000;
    m3.step(w3, s, at(s.entrance, seq), now);
    m3.press(s, at(s.entrance, seq), now);
    now = run(m3, w3, s, now, 600, [&](std::uint64_t, std::uint64_t q) { return at(s.entrance, q); }, seq);
    run(m3, w3, s, now, 4000, [&](std::uint64_t, std::uint64_t q) { return at(s.inside, q); }, seq);
    check(w3.placed.size() == 2 && m3.fellBack(), "standing outside any interior at the inside point: back to the door");
}

// The floor under the inside point decides where the player stands (1 m above it), wherever the data put the point.
void floors() {
    const auto s0 = door();
    auto enter = [&](FakeWorld &w, Machine &m, const Spec &s, std::uint64_t &now, std::uint64_t &seq, std::uint64_t ms) {
        m.step(w, s, at(s.entrance, seq), now);
        check(m.press(s, at(s.entrance, seq), now), "pressed");
        now = run(m, w, s, now, ms, [&](std::uint64_t, std::uint64_t q) { return at(s.entrance, q); }, seq);
    };
    {  // The point is on the floor itself (map data): the player stands 1 m higher.
        FakeWorld w;
        Machine m;
        w.interior = 5; w.hash = s0.interiorHash; w.playerInterior = 5;
        w.floorOffset = 0.0;
        std::uint64_t seq = 1, now = 1000;
        enter(w, m, s0, now, seq, 600);
        check(w.placed.size() == 1 && std::abs(w.placed[0].z - (s0.inside.z + 1.0)) < 1e-6 && w.placed[0].x == s0.inside.x,
              "a point on the floor: placed 1 m above it");
        check(w.logged("floor 73.30 under the inside point (0.00 m below it): standing at -543.30, -537.00, 74.30"), "the floor is logged");
        run(m, w, s0, now, 1000, [&](std::uint64_t, std::uint64_t q) { return at({true, s0.inside.x, s0.inside.y, s0.inside.z + 1.0}, q); }, seq);
        check(m.lastOk(), "standing there: inside");
    }
    {  // Nothing under the point (a stairwell, a table edge): a floor beside it in the same interior.
        FakeWorld w;
        Machine m;
        w.interior = 5; w.hash = s0.interiorHash; w.playerInterior = 5;
        w.hole = 0.5; w.holeAt = s0.inside;
        std::uint64_t seq = 1, now = 1000;
        enter(w, m, s0, now, seq, 600);
        check(w.placed.size() == 1 && std::abs(std::hypot(w.placed[0].x - s0.inside.x, w.placed[0].y - s0.inside.y) - 1.0) < 1e-6,
              "placed 1 m beside the point");
        check(w.logged("no floor under the inside point; floor 72.30 found 1.0 m beside it"), "logged");
    }
    {  // No floor anywhere (collision without the room's floor yet): retried for 3 s, then the point as given.
        FakeWorld w;
        Machine m;
        w.interior = 5; w.hash = s0.interiorHash; w.playerInterior = 5;
        w.floor = false;
        std::uint64_t seq = 1, now = 1000;
        enter(w, m, s0, now, seq, 2500);
        check(w.placed.empty() && w.probes > 17 && w.probes <= 17 * 12, "still looking for the floor after 2 s (a few probes a second)");
        w.floor = true;
        now = run(m, w, s0, now, 400, [&](std::uint64_t, std::uint64_t q) { return at(s0.entrance, q); }, seq);
        check(w.placed.size() == 1 && std::abs(w.placed[0].z - s0.inside.z) < 1e-6, "the floor appeared: placed on it");
        FakeWorld w2;
        Machine m2;
        w2.interior = 5; w2.hash = s0.interiorHash; w2.playerInterior = 5;
        w2.floor = false;
        seq = 1; now = 1000;
        enter(w2, m2, s0, now, seq, 4000);
        check(w2.placed.size() == 1 && w2.placed[0].z == s0.inside.z && w2.logged("no floor found within 2.5 m under the inside point"),
              "never a floor: the point as given after 3 s, said");
    }
    {  // A floor far below the point (the street under a sky interior) is no floor of the room.
        FakeWorld w;
        Machine m;
        w.interior = 5; w.hash = s0.interiorHash; w.playerInterior = 5;
        w.floorOffset = -20.0;
        std::uint64_t seq = 1, now = 1000;
        enter(w, m, s0, now, seq, 4000);
        check(w.placed.size() == 1 && w.placed[0].z == s0.inside.z && w.logged("no floor found"), "20 m below is not the floor");
    }
    {  // Going out: the street door is used as measured (no probe).
        FakeWorld w;
        Machine m;
        auto s = s0;
        std::uint64_t seq = 1, now = 1000;
        s.moveSerial = 6; s.moveTo = 2; s.moveStamp = now;
        m.step(w, s, at(s.inside, seq), now);
        run(m, w, s, now, 600, [&](std::uint64_t, std::uint64_t q) { return at(s.inside, q); }, seq);
        check(w.placed.size() == 1 && w.placed[0].z == s.entrance.z && w.probes == 0, "the street door as it is");
    }
}

void entitySets() {
    FakeWorld w;
    Machine m;
    auto s = door();
    s.setCount = 2;
    s.sets[0] = 0x6A067574u;
    s.sets[1] = 0x054EB369u;
    w.interior = 5; w.hash = s.interiorHash; w.playerInterior = 5;
    std::uint64_t seq = 1, now = 1000;
    m.step(w, s, at(s.entrance, seq), now);
    m.press(s, at(s.entrance, seq), now);
    now = run(m, w, s, now, 600, [&](std::uint64_t, std::uint64_t q) { return at(s.entrance, q); }, seq);
    run(m, w, s, now, 1000, [&](std::uint64_t, std::uint64_t q) { return at(s.inside, q); }, seq);
    check(w.setsCalls == 1 && w.logged("entity sets on 2 of 2"), "listed sets turned on once, before the placement");
}

void serverMoves() {
    const auto s0 = door();
    {  // Let In / Start Inside: within 25 m of the door, no prompt needed.
        FakeWorld w;
        Machine m;
        w.interior = 5; w.playerInterior = 5;
        auto s = s0;
        std::uint64_t seq = 1, now = 5000;
        const Pt near{true, s.entrance.x + 10, s.entrance.y, s.entrance.z};
        m.step(w, s, at(near, seq), now);
        s.moveSerial = 1; s.moveTo = 1; s.moveStamp = now;
        check(m.movePending(s), "a move waits");
        m.step(w, s, at(near, ++seq, false), now += 50);
        check(m.phase() == Machine::Phase::idle && m.movePending(s), "no control (a cutscene): the move waits");
        m.step(w, s, at(near, ++seq), now += 50);
        check(m.phase() == Machine::Phase::fadeOut && !m.movePending(s), "the move starts");
        now = run(m, w, s, now, 600, [&](std::uint64_t, std::uint64_t q) { return at(near, q); }, seq);
        run(m, w, s, now, 1000, [&](std::uint64_t, std::uint64_t q) { return at(s.inside, q); }, seq);
        check(m.lastOk() && w.placed.size() == 1, "moved in by the server");
        // The same serial again does nothing.
        const auto before = w.placed.size();
        run(m, w, s, now + 2000, 1000, [&](std::uint64_t, std::uint64_t q) { return at(near, q); }, seq);
        check(w.placed.size() == before, "one placement per serial");
    }
    {  // A guest moved out: the server already sends their own door (none) while the game confirms; it still finishes.
        FakeWorld w;
        Machine m;
        auto s = s0;
        std::uint64_t seq = 1, now = 1000;
        s.moveSerial = 6; s.moveTo = 2; s.moveStamp = now;
        m.step(w, s, at(s.inside, seq), now);
        now = run(m, w, s, now, 600, [&](std::uint64_t, std::uint64_t q) { return at(s.inside, q); }, seq);
        check(w.placed.size() == 1 && m.phase() == Machine::Phase::confirming, "placed outside, confirming");
        Spec none;
        run(m, w, none, now, 1000, [&](std::uint64_t, std::uint64_t q) { return at(s0.entrance, q); }, seq);
        check(m.lastOk() && w.logged("placement observed outside"), "the door went away after the move: still confirmed");
    }
    {  // Far from the door: declined.
        FakeWorld w;
        Machine m;
        auto s = s0;
        s.moveSerial = 3; s.moveTo = 1; s.moveStamp = 1000;
        std::uint64_t seq = 1;
        m.step(w, s, at({true, s.entrance.x + 100, s.entrance.y, s.entrance.z}, seq), 1100);
        check(m.phase() == Machine::Phase::idle && w.logged("declined: 100 m from the door"), "100 m away: declined");
    }
    {  // Stale: not carried out.
        FakeWorld w;
        Machine m;
        auto s = s0;
        s.moveSerial = 4; s.moveTo = 1; s.moveStamp = 1000;
        std::uint64_t seq = 1;
        m.step(w, s, at(s.entrance, seq), 12000);
        check(m.phase() == Machine::Phase::idle && !m.movePending(s) && w.logged("not carried out"), "a stale move is dropped");
    }
    {  // Leave Apartment / asked to leave: from anywhere in the apartment.
        FakeWorld w;
        Machine m;
        auto s = s0;
        std::uint64_t seq = 1, now = 1000;
        const Pt room{true, s.inside.x + 12, s.inside.y + 4, s.inside.z};
        s.moveSerial = 5; s.moveTo = 2; s.moveStamp = now;
        m.step(w, s, at(room, seq), now);
        check(m.phase() == Machine::Phase::fadeOut, "the server moves the player out");
        now = run(m, w, s, now, 600, [&](std::uint64_t, std::uint64_t q) { return at(room, q); }, seq);
        check(w.placed.size() == 1 && w.placed[0].x == s.entrance.x, "placed at the street door");
        run(m, w, s, now, 1000, [&](std::uint64_t, std::uint64_t q) { return at(s.entrance, q); }, seq);
        check(m.lastOk(), "out");
    }
    {  // Nothing usable: no door at all; a transition ends.
        FakeWorld w;
        Machine m;
        Spec none;
        m.step(w, none, at(s0.entrance, 1), 1000);
        check(!m.prompt(), "no door: no prompt");
    }
}

void record() {
    sixm::Presentation p;
    p.setSession(7);
    auto ev = [](const std::string &data) {
        return std::string(R"({"t":"event","name":"online.home_door","script":true,"data":)") + data + "}";
    };
    p.apply(ev(R"({"entrance":{"x":1,"y":2,"z":3},"inside":{"x":4,"y":5,"z":186},"label":"Rico Huxley Hotels",)"
               R"("interior":{"name":"int_hot_1_gfa_bespoke","sets":["hash_6A067574","0x054EB369","bad name!"]}})"),
            100);
    const auto &r = p.record();
    check(r.doorInteriorHash == 0xDCD8D588u, "the interior's name as the game reports it (murmur64, not joaat 0xD3312364)");
    check(r.doorSetCount == 2 && r.doorSets[0] == 0x6A067574u && r.doorSets[1] == 0x054EB369u, "sets as vi-data writes them");
    check(std::string(r.doorLabel) == "Rico Huxley Hotels" && r.doorMoveSerial == 0, "label; no move");
    p.apply(ev(R"({"entrance":{"x":1,"y":2,"z":3},"inside":{"x":4,"y":5,"z":186},"interior":{"name":"x","hash":"0xF4D4E720"},)"
               R"("move":{"serial":99,"to":"inside"}})"),
            200);
    check(r.doorInteriorHash == 0xF4D4E720u && r.doorSetCount == 0, "an explicit hash wins; sets cleared");
    check(r.doorMoveSerial == 1 && r.doorMoveTo == 1 && r.doorMoveStamp == 200, "a move: the game's own serial, stamped");
    p.apply(ev(R"({"entrance":{"x":1,"y":2,"z":3},"inside":{"x":4,"y":5,"z":186},"move":{"serial":99,"to":"outside"}})"), 300);
    check(r.doorMoveSerial == 2 && r.doorMoveTo == 2 && r.doorInteriorHash == 0, "the same server serial is a new move");
    p.apply(ev(R"({"entrance":{"x":1,"y":2,"z":3},"inside":{"x":4,"y":5,"z":186},"move":{"to":"sideways"}})"), 400);
    check(r.doorMoveSerial == 2, "an unknown move is no move");
    p.apply(ev(R"({})"), 500);
    check(!r.doorEntrance.set && !r.doorInside.set && r.doorSetCount == 0 && r.doorLabel[0] == 0, "no door");
    // Lua's empty table for sets arrives as {}: no sets.
    p.apply(ev(R"({"entrance":{"x":1,"y":2,"z":3},"inside":{"x":4,"y":5,"z":186},"interior":{"name":"a","sets":{}}})"), 600);
    check(r.doorSetCount == 0 && r.doorInteriorHash == sixm::interiorNameHash("a") && r.doorInteriorHash == 0xF6597889u, "empty sets");
    check(sixm::doorHash("hash_ZZ") == 0 && sixm::doorHash("0x") == 0 && sixm::doorHash("") == 0, "bad hashes are 0");
    check(sixm::doorHash("lo_int101_mot1_clutter_01") == 0xBC4F79E2u, "an entity set's name: joaat (vi-data, the story scripts)");
    // The interior name hash the game reports (in game 2026-12-16 at the Rico Huxley tower's roof: 0xE54AD0F1).
    check(sixm::murmur64("dn33_rfa_1_rta") == 0x999DD7BDE54AD0F1ull && sixm::interiorNameHash("dn33_rfa_1_rta") == 0xE54AD0F1u,
          "murmur64 of an interior name");
    check(sixm::interiorNameHash("DN33_RFA_1_RTA") == 0xE54AD0F1u, "case does not matter");
    check(sixm::murmur64("nm16_apt_1_gfa_bespoke") == 0x790AC5230AD6F1F3ull && sixm::murmur64("lo_int101_mot_1_gfe_bespoke") == 0xA0379457D2E79F22ull &&
              sixm::murmur64("nb15b_hot_1_f1a_bespoke") == 0xC5BDD78557E10E2Full && sixm::murmur64("ky35_hse_1_gfa_bespoke") == 0xE2289C634905FBC6ull,
          "the catalogue's names (tools build_catalogue.py murmur64): 22, 27, 23 and 22 bytes");
    check(sixm::murmur64("") == 0 && sixm::interiorNameHash("") == 0 && sixm::interiorNameHash("0xZZ") == 0 &&
              sixm::interiorNameHash("bad name") == 0 && sixm::interiorNameHash("hash_0AD6F1F3") == 0x0AD6F1F3u,
          "written hashes as written; nothing usable is 0");
    p.setSession(8);
    check(p.record().doorMoveSerial == 0 && p.record().doorInteriorHash == 0, "a new session starts without door");
}

// Pool hall doors (online.pool_door): a room of the ordinary map, no interior to wait for; the log names the pool door.
void poolRoom() {
    FakeWorld w;
    Machine m;
    m.setTag("pool door");
    Spec s;
    s.entrance = {true, -1053.5, -1363.5, 3.3, 4.71f};
    s.inside = {true, -1084.31, -1364.25, 3.6, 1.57f};
    s.needInterior = false;
    std::uint64_t seq = 1, now = 1000;
    m.step(w, s, at(s.entrance, seq), now);
    check(m.prompt() && !m.promptExit(), "at the street: the pool hall prompt");
    check(m.press(s, at(s.entrance, seq), now), "(A) starts the transition");
    w.interior = 0;  // no interior anywhere: the map's own room
    now = run(m, w, s, now, 700, [&](std::uint64_t, std::uint64_t q) { return at(s.entrance, q); }, seq);
    check(w.placed.size() == 1 && w.placed[0].x == s.inside.x && w.pins == 0, "placed beside the table without an interior");
    const Pt standing{true, s.inside.x, s.inside.y + 0.2, s.inside.z - 0.9};  // the ped settles on the floor
    now = run(m, w, s, now, 1200, [&](std::uint64_t, std::uint64_t q) { return at(standing, q); }, seq);
    check(m.lastOk() && !w.focused(), "confirmed without an interior");
    check(w.logged("SixM pool door: placement observed inside") && w.logged("a room of the map"), "the log names the pool door");
    check(!w.logged("SixM home door"), "no home door lines");
    now = run(m, w, s, now, 600, [&](std::uint64_t, std::uint64_t q) { return at(standing, q); }, seq);
    check(m.prompt() && m.promptExit(), "beside the table: Leave");
    // Collision that never loads: declined at the deadline with the player still in the street.
    FakeWorld w2;
    Machine m2;
    m2.setTag("pool door");
    w2.col = Collision::waiting;
    std::uint64_t seq2 = 1, t = 1000;
    m2.step(w2, s, at(s.entrance, seq2), t);
    check(m2.press(s, at(s.entrance, seq2), t), "pressed");
    run(m2, w2, s, t, 17000, [&](std::uint64_t, std::uint64_t q) { return at(s.entrance, q); }, seq2);
    check(w2.placed.empty() && w2.logged("SixM pool door: transition in declined") && w2.logged("did not load"),
          "no collision there: nobody moves");
}

// Beside the table, behind the hall's glass (2026-12-16, ds_4: the table 2.6-3 m away in the building next door,
// out of its prompt, the street door 31 m below): "Enter Pool hall" there, the same move to the inside point; once in,
// no such prompt (the table's own shows), back after leaving through the door.
void poolNearTable() {
    FakeWorld w;
    Machine m;
    m.setTag("pool door");
    Spec s;
    s.entrance = {true, -598.66, -794.25, 3.10, 3.61f};
    s.inside = {true, -621.10, -797.71, 34.41, 1.79f};
    s.needInterior = false;
    s.table = {true, -623.05, -798.14, 33.41, 0.f};  // ds_4, as the server lists it (the entity's origin, on the floor)
    s.tableRadius = 10;
    s.tableHeight = 3;
    std::uint64_t seq = 1, now = 1000;
    const Pt glass{true, -625.6, -799.4, 34.4};  // 2.8 m from the table, 4.7 m from the inside point
    m.step(w, s, at(glass, seq), now);
    check(m.prompt() && m.promptTable() && !m.promptExit(), "behind the glass: Enter Pool hall");
    m.step(w, s, at({true, -633.5, -798.1, 34.4}, ++seq), now += 50);
    check(!m.prompt(), "10.5 m from the table: nothing");
    m.step(w, s, at({true, -625.6, -799.4, 38.0}, ++seq), now += 50);
    check(!m.prompt(), "a floor up (3.6 m above the table): nothing");
    m.step(w, s, at({true, -625.6, -799.4, 33.6}, ++seq), now += 50);
    check(m.prompt() && m.promptTable(), "a slightly different floor height: still offered");
    m.step(w, s, at(s.entrance, ++seq), now += 50);
    check(m.prompt() && !m.promptTable() && !m.promptExit(), "the street door keeps its own prompt");
    m.step(w, s, at(glass, ++seq), now += 50);
    check(m.press(s, at(glass, seq), now), "E beside the table starts the move");
    now = run(m, w, s, now, 700, [&](std::uint64_t, std::uint64_t q) { return at(glass, q); }, seq);
    check(w.placed.size() == 1 && w.placed[0].x == s.inside.x, "placed at the hall's inside point");
    check(w.logged("SixM pool door: going in from beside the table: loading the inside point"), "the log says where from");
    const Pt standing{true, s.inside.x, s.inside.y + 0.2, s.inside.z - 0.9};
    now = run(m, w, s, now, 1800, [&](std::uint64_t, std::uint64_t q) { return at(standing, q); }, seq);
    check(m.lastOk() && m.inside() && m.prompt() && m.promptExit(), "in the hall: Leave at the inside point");
    const Pt table{true, -624.0, -797.0, 34.4};  // walking up to the table in the hall
    m.step(w, s, at(table, ++seq), now += 50);
    check(!m.prompt(), "in the hall beside the table: no Enter prompt (the table's own prompt shows)");
    // Out through the door: outside again, and the prompt beside the table comes back.
    m.step(w, s, at(standing, ++seq), now += 50);
    check(m.press(s, at(standing, seq), now), "Leave");
    now = run(m, w, s, now, 1800, [&](std::uint64_t, std::uint64_t q) {
        return at(w.placed.size() >= 2 ? Pt{true, s.entrance.x, s.entrance.y, s.entrance.z - 0.9} : standing, q);
    }, seq);
    check(w.placed.size() == 2 && w.placed[1].x == s.entrance.x && !m.inside(), "out at the street door");
    m.step(w, s, at(glass, ++seq), now += 50);
    check(m.prompt() && m.promptTable(), "back beside the glass: offered again");
    // Walking far from the hall also ends "inside" (another way out than the door).
    FakeWorld w2;
    Machine m2;
    std::uint64_t seq2 = 1, t = 1000;
    m2.step(w2, s, at(glass, seq2), t);
    check(m2.press(s, at(glass, seq2), t), "pressed");
    t = run(m2, w2, s, t, 700, [&](std::uint64_t, std::uint64_t q) { return at(glass, q); }, seq2);
    t = run(m2, w2, s, t, 1800, [&](std::uint64_t, std::uint64_t q) { return at(standing, q); }, seq2);
    check(m2.inside(), "in");
    m2.step(w2, s, at({true, -660.0, -797.7, 34.4}, ++seq2), t += 50);
    check(!m2.inside(), "39 m away: no longer in the hall");
    // A failed entry from beside the table goes back there, not to the street door.
    FakeWorld w3;
    Machine m3;
    m3.setTag("pool door");
    std::uint64_t seq3 = 1, t3 = 1000;
    m3.step(w3, s, at(glass, seq3), t3);
    check(m3.press(s, at(glass, seq3), t3), "pressed");
    t3 = run(m3, w3, s, t3, 6000, [&](std::uint64_t, std::uint64_t q) {
        return at(w3.placed.size() == 1 ? Pt{true, s.inside.x, s.inside.y, s.inside.z - 8} : glass, q);  // fell through the floor
    }, seq3);
    check(w3.placed.size() == 2 && w3.placed[1].x == glass.x && w3.placed[1].y == glass.y && m3.fellBack() && !m3.inside(),
          "fell through: back where the player stood");
    check(w3.logged("loading where the player stood"), "the log says so");
}

void poolRecord() {
    sixm::Presentation p;
    p.setSession(7);
    auto ev = [](const char *name, const std::string &data) {
        return std::string(R"({"t":"event","name":")") + name + R"(","script":true,"data":)" + data + "}";
    };
    p.apply(ev("online.home_door", R"({"entrance":{"x":1,"y":2,"z":3},"inside":{"x":4,"y":5,"z":186},"label":"Home"})"), 50);
    p.apply(ev("online.pool_door", R"({"entrance":{"x":-1053.5,"y":-1363.5,"z":3.3,"heading":270},)"
                                   R"("inside":{"x":-1084.31,"y":-1364.25,"z":3.6,"heading":90},"label":"Pool hall","interior":false,"table":"ds_2"})"),
            100);
    const auto &r = p.record();
    check(r.poolDoorEntrance.set && r.poolDoorInside.set && r.poolDoorEntranceHeading == -90.f /* 270, as (-180, 180] */ && r.poolDoorInterior == 0 &&
              std::string(r.poolDoorLabel) == "Pool hall" && r.poolDoorMoveSerial == 0,
          "the pool door: both points, its label, no interior");
    check(r.doorEntrance.set && std::string(r.doorLabel) == "Home", "the home door is kept beside it");
    p.apply(ev("online.pool_door", R"({"entrance":{"x":1,"y":2,"z":3},"inside":{"x":4,"y":5,"z":189},"interior":true,"move":{"to":"inside"}})"), 200);
    check(r.poolDoorInterior == 1 && r.poolDoorMoveSerial == 1 && r.poolDoorMoveTo == 1 && r.poolDoorMoveStamp == 200,
          "an interior to wait for; a server move");
    p.apply(ev("online.pool_door", R"({"entrance":{"x":1,"y":2,"z":3},"inside":{"x":4,"y":5,"z":189},"interior_hash":"hash_F4D4E720"})"), 300);
    check(r.poolDoorInterior == 1 && r.poolDoorInteriorHash == 0xF4D4E720u, "a named interior is an interior");
    p.apply(ev("online.pool_door", R"({"entrance":{"x":1,"y":2,"z":3},"inside":{"x":4,"y":5,"z":189},"interior_hash":"bk04_apt_1_gfa_bespoke"})"), 350);
    check(r.poolDoorInteriorHash == 0xC2A21A5Fu, "an interior's name: the hash the game reports (murmur64)");
    p.apply(ev("online.pool_door", R"({})"), 400);
    check(!r.poolDoorEntrance.set && !r.poolDoorInside.set && r.doorEntrance.set, "no pool door; the home door stays");
    p.setSession(8);
    check(!p.record().poolDoorEntrance.set && p.record().poolDoorMoveSerial == 0, "a new session has no pool door");
}
// E on the keyboard reaches SixM's prompts (LarpCity's layer never sends the pad's INPUT_CONTEXT_A for it).
void contextKey() {
    sixm::larp_input::ContextKey k;
    k.frame(true, false, false);
    check(!k.pressed && k.down, "E already held when reading starts: no press");
    k.frame(false, false, false);
    check(!k.pressed && !k.down, "let go");
    k.frame(true, false, false);
    check(k.pressed && k.down, "keyboard E: pressed the frame it goes down");
    k.frame(true, false, false);
    check(!k.pressed && k.down, "held: one press only");
    k.frame(false, true, true);
    check(k.pressed && k.down, "the pad's context button still works");
    k.frame(false, false, false);
    check(!k.pressed && !k.down, "nothing held");
    // The map open behind which a door is near: E chooses a row there and opens no door, not even as the map closes.
    k.event(true, false);
    k.menu(true);
    check(!k.pressed && !k.down, "E in the game's map: no press");
    k.frame(true, false, false);
    check(!k.pressed, "still held as the map closes: no press");
    k.frame(false, false, false);
    k.frame(true, false, false);
    check(k.pressed, "the next press counts");
}

// A street door on the road goes to the pavement in front of the building it faces.
struct RoadWorld {
    double roadMaxY = -470.0;  ///< the road: y below this (the lane the Banner Hotel's doorstep was in)
    double wallY = -464.0;     ///< the building's wall: a level line north hits it here
    bool answers = true, wall = true;
    double ground = 2.5;
    bool onRoad(const Pt &p, bool &known) {
        known = answers;
        return p.y < roadMaxY;
    }
    bool wallAlong(const Pt &from, const Pt &to, Pt &hit) {
        if (!wall || to.y <= from.y || to.y < wallY) return false;  // only northwards reaches the wall
        const double t = (wallY - from.y) / (to.y - from.y);
        hit = {true, from.x + (to.x - from.x) * t, wallY, from.z, 0.f};
        return true;
    }
    bool floorBelow(const Pt &from, double depth, double &z) {
        z = ground;
        return from.z - z <= depth;
    }
};
void streetSnap() {
    // Banner Hotel & Spa: the server's doorstep (-736.8, -473.2, 2.8), heading 9 degrees clockwise from north (the game's
    // -0.157 rad), in the road; the building north of it.
    const Pt banner{true, -736.8, -473.2, 2.8, -0.157f};
    RoadWorld w;
    auto r = sixm::door::snapOffRoad(w, banner);
    check(r.moved && r.to.y > w.roadMaxY && r.to.y < w.wallY && std::abs(r.to.y - (w.wallY - 1.2 * std::cos(0.157))) < 0.05,
          "on the road: 1.2 m in front of the wall it faces");
    check(r.to.x > banner.x && std::abs(r.to.z - (w.ground + 0.3)) < 1e-6 && r.to.heading == banner.heading, "along its heading, on the pavement");
    // The other way round (VC Heights' street point faces away from its building): the wall behind.
    Pt away = banner;
    away.heading = -0.157f + 3.14159265f;
    r = sixm::door::snapOffRoad(w, away);
    check(r.moved && r.to.y > w.roadMaxY && std::string(r.why) == "the wall behind the doorstep", "facing away: the wall behind");
    RoadWorld off;
    off.roadMaxY = -480;
    check(!sixm::door::snapOffRoad(off, banner).moved && std::string(sixm::door::snapOffRoad(off, banner).why) == "not on the road",
          "not on the road: stays");
    RoadWorld silent;
    silent.answers = false;
    check(!sixm::door::snapOffRoad(silent, banner).moved, "the game does not answer: stays");
    RoadWorld open;
    open.wall = false;
    check(!sixm::door::snapOffRoad(open, banner).moved, "no wall within 20 m: stays");
    RoadWorld wide;  // the pavement in front of the wall is road too (a plaza the game calls road): stays
    wide.roadMaxY = -460;
    check(!sixm::door::snapOffRoad(wide, banner).moved, "no point off the road: stays");
    RoadWorld steps;  // the floor there is far above the door: not this door's street
    steps.ground = 8.0;
    check(!sixm::door::snapOffRoad(steps, banner).moved, "a floor far from the door's height: stays");
}
}  // namespace

void homeDoorTest() {
    contextKey();
    streetSnap();
    enterAndLeave();
    declines();
    fallback();
    floors();
    entitySets();
    serverMoves();
    record();
    poolRoom();
    poolNearTable();
    poolRecord();
}
