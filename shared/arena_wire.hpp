#pragma once
// SixM Arcade: what the server and a player's game say to each other about an arena (docs/developers/ARENA.md). Only between
// a server with [arena] on and a client that negotiated arenaCapability (protocol/codec.hpp), so neither ever meets an
// older one here. Pure: no clock, no socket, no JSON library (tests/arena_wire_tests.cpp).
//
// Server -> client: notices {"t":"event","name":"sixm.arena","script":true,"data":{"b":"<base64>"}}. The bytes are
//   version (u8), then messages one after the other: type (u8), length (u16), body; little endian.
// A reader skips a type it does not know and bytes a later version put at the end of a body; a frame that does not hold
// is dropped whole. frames() cuts a list of messages into notices, pieceMessages() a stage into messages that fit one.
// Client -> server: gameplay commands "arena-use <what> <arena> ..." (Ask).
//
// Places, directions and speeds are in the stage's frame (shared/arena.hpp Frame), metres; only Leave::back is a place in
// the world. Times are the arena clock (msix.time.now_ms), which a game learns with Ask::clock and ClockSync.
// Headings of players, cars, arrows and gates are clockwise like every heading on SixM's wire, 0 along the stage's +y;
// worldHeading() turns one into the world's. (Yaws of pieces and Frame::heading turn the other way: shared/arena.hpp.)
#include "shared/arena.hpp"
#include <charconv>
#include <cstdio>
#include <cstring>
#include <limits>
#include <type_traits>
#include <variant>

namespace sixm::arena::wire {

inline constexpr std::uint8_t version = 1;
inline constexpr std::string_view noticeName = "sixm.arena", command = "arena-use ";
/// Bytes of one frame at most: with base64 and the notice round it, it stays under a record's 4096 (protocol maxText).
inline constexpr std::size_t maxFrame = 2976, maxBody = maxFrame - 4;
inline constexpr std::size_t maxPending = 8;     ///< changes of one piece that wait for their time (arena_stage.hpp)
inline constexpr std::size_t maxWeapons = 12, maxRows = 16, maxTop = 4, maxKeys = 4;
inline constexpr std::int64_t maxTime = 1LL << 53;
inline constexpr float maxSpeed = 120.f;         ///< a push, m/s

// ---- helpers for places ----

/// A heading in the stage (clockwise, 0 = +y) as the world's (clockwise from north).
inline float worldHeading(const Frame &f, float inStage) { return turned(inStage - f.heading); }
inline float stageHeading(const Frame &f, float inWorld) { return turned(inWorld + f.heading); }
/// A direction or speed of the stage's frame in the world's, and back.
inline V3 worldWay(const Frame &f, V3 v) { return Frame{{}, f.heading}.toWorld(v); }
inline V3 stageWay(const Frame &f, V3 v) { return Frame{{}, f.heading}.toStage(v); }

// ---- server -> client ----

enum class Damage : std::uint8_t { none, all, teams, npcs, count };  ///< who may hurt whom; teams: not one's own
inline constexpr std::array<std::string_view, std::size_t(Damage::count)> damageNames{"none", "all", "teams", "npcs"};
struct Rules {
    Damage damage{};
    bool fallDamage{}, shove{}, carsBurn{};
    bool operator==(const Rules &) const = default;
};
/// The arena this player belongs to from now on: where its stage stands. Everything the game had of another one goes.
struct Stage {
    std::uint32_t arena{};
    Frame frame{};
    float killZ{-maxReach};
    std::int16_t minute{-1};      ///< minute of the day the arena's sky stands at, -1: the world's
    std::string weather{};        ///< a weather of world.state, "": the world's
    Rules rules{};
};
struct RulesNow { std::uint32_t arena{}; Rules rules{}; float killZ{-maxReach}; };
/// Pieces of one build. The game keeps them aside until its Built comes.
struct Pieces { std::uint32_t arena{}, build{}; std::vector<Piece> pieces; };
/// All pieces of `build` were sent: they appear together (replace: in place of every earlier piece). `total` is how many
/// the stage has now. The game answers Ask::ready when they stand.
struct Built { std::uint32_t arena{}, build{}; std::uint16_t total{}; bool replace{}; };
/// Which pieces: all, or a list.
struct Which {
    bool all{};
    std::vector<std::uint16_t> ids;
    bool operator==(const Which &) const = default;
};
struct Change { std::uint32_t arena{}; Which which; std::optional<State> state; std::optional<Colour> colour; std::int64_t from{}; };
/// `motion.was` does not travel: every side works it out where the piece stands when it begins (arena_stage.hpp).
struct Move { std::uint32_t arena{}; Which which; Motion motion; };
struct Marks { std::uint32_t arena{}; std::vector<Mark> marks; };
struct Unmark { std::uint32_t arena{}; Which which; };
/// This player stands there now. The game puts the player (and the car they drive) there as soon as the stage's last build
/// stands, holds them until `frozenUntil`, and answers Ask::at with the serial. `enter`: into the arena, own weapons away.
inline constexpr std::int64_t untilTold = -1;  ///< frozen until a Freeze or a Place says otherwise
struct Place {
    std::uint32_t arena{}, serial{};
    bool enter{};
    V3 at{};
    float heading{};
    std::int64_t frozenUntil{};   ///< 0: not held, untilTold, or the arena clock
    std::uint8_t team{};          ///< enter: 0 none
    Colour colour{};
};
struct Freeze { std::uint32_t arena{}; bool on{}; };
/// Out of the arena: unfrozen, own weapons and own look back, the stage gone, their feet at `back` (world).
enum class Why : std::uint8_t { left, closed, quit, cannot, count };  ///< cannot: their game could not build the stage
inline constexpr std::array<std::string_view, std::size_t(Why::count)> whyNames{"left", "closed", "quit", "cannot"};
struct Leave { std::uint32_t arena{}; Why why{}; V3 back{}; float heading{}; };
struct Weapon {
    std::uint32_t hash{};
    std::uint16_t ammo{};
    bool operator==(const Weapon &) const = default;
};
/// Exactly these weapons, the first one drawn. armour and health: 0-1000 of a thousand, -1 as they are.
struct Loadout { std::uint32_t arena{}; std::vector<Weapon> weapons; std::int16_t armour{-1}, health{-1}; };
/// The player's own car in the arena: the vehicle entity they are seated in (entity 0: none any more).
struct Car { std::uint32_t arena{}; std::uint64_t entity{}, spawn{}; Colour colour{}; bool locked{}, strong{}; };
/// `entity` (a player of the arena) is thrown with `speed`; `by`: who shoved it, 0 the game. Everybody in the arena is
/// told; only the game that runs that player, or drives its car, throws it.
struct Push { std::uint32_t arena{}, serial{}; std::uint64_t entity{}, by{}; V3 speed{}; std::uint16_t ragdollMs{}; };
struct Spectate { std::uint32_t arena{}; bool on{}; };
struct Trail { std::uint32_t arena{}; std::uint64_t entity{}; bool on{}; Colour colour{}; float length{}, height{}; };
/// Who is in the arena, as far as it changed.
struct Member {
    enum Flag : std::uint8_t { watching = 1, dead = 2, gone = 4 };  ///< gone: no longer in the arena
    std::uint64_t entity{};
    std::uint8_t team{};
    Colour colour{};
    std::uint8_t flags{};
    bool operator==(const Member &) const = default;
};
struct Members { std::uint32_t arena{}; std::vector<Member> members; };
/// The answer to Ask::clock: its token and the arena clock when the server read it.
struct Clock { std::uint32_t token{}; std::int64_t ms{}; };

/// The match HUD. Each part: not named (stays as it is), taken away, or new.
template <class T> struct Part {
    enum class Is : std::uint8_t { same, off, set } is{};
    T value{};
    void set(T v) { is = Is::set, value = std::move(v); }
    void off() { is = Is::off, value = {}; }
    explicit operator bool() const { return is == Is::set; }
    bool operator==(const Part &) const = default;
};
enum class Tone : std::uint8_t { info, good, bad, count };
inline constexpr std::array<std::string_view, std::size_t(Tone::count)> toneNames{"info", "good", "bad"};
enum class Key : std::uint8_t { action, alt, count };
inline constexpr std::array<std::string_view, std::size_t(Key::count)> keyNames{"action", "alt"};
/// Bytes of UTF-8 each text may have. With all of them full a Hud still fits one frame (tests/arena_wire_tests.cpp).
inline constexpr std::size_t labelBytes = 32, titleBytes = 64, textBytes = 160, nameBytes = 48, noteBytes = 32;
struct Hud {
    struct Top { std::string label, value; bool operator==(const Top &) const = default; };
    struct Countdown { std::int64_t ends{}; std::uint16_t urgentS{}; bool operator==(const Countdown &) const = default; };
    struct Row {
        std::uint8_t place{};
        std::string name, note;
        Colour colour{};
        bool me{}, out{};
        bool operator==(const Row &) const = default;
    };
    struct Board { std::string title; std::vector<Row> rows; bool operator==(const Board &) const = default; };
    struct Goal { std::string title, text; float progress{-1}; bool operator==(const Goal &) const = default; };  ///< progress -1: no bar
    struct Banner { std::string title, text; Colour colour{}; Tone tone{}; std::uint32_t ms{}; bool operator==(const Banner &) const = default; };
    struct Toast { std::string text; Tone tone{}; bool operator==(const Toast &) const = default; };
    struct Count { std::int64_t from{}; std::uint8_t n{}; bool operator==(const Count &) const = default; };
    struct KeyHint { Key key{}; std::string label; bool operator==(const KeyHint &) const = default; };
    std::uint32_t arena{};
    Part<std::vector<Top>> top;
    Part<Countdown> clock;
    Part<Board> board;
    Part<Goal> goal;
    Part<Banner> banner;
    Part<Toast> toast;
    Part<Count> count;
    Part<std::vector<KeyHint>> keys;
    bool operator==(const Hud &) const = default;
};

/// These marks go with a player of the arena: their `at` (and a wall's `to`) count from that player's feet, along the stage's
/// axes. Comes right after the Marks; a Marks that names one again without a Follow leaves it standing where it says.
struct Follow {
    struct One { std::uint16_t mark{}; std::uint64_t entity{}; bool operator==(const One &) const = default; };
    std::uint32_t arena{};
    std::vector<One> marks;
};
/// How fast this player walks and runs, 1 as always. Ends with the arena.
inline constexpr float minPace = .8f, maxPace = 1.2f;
struct Pace { std::uint32_t arena{}; float factor{1}; };

/// The order is the type's number on the wire: only ever add at the end.
using Message = std::variant<Stage, RulesNow, Pieces, Built, Change, Move, Marks, Unmark, Place, Freeze, Leave, Loadout, Car, Push, Spectate, Trail, Members, Clock, Hud, Follow, Pace>;

namespace detail {

struct Out {
    std::string b;
    template <class T> void raw(T v) {
        static_assert(std::is_integral_v<T>);
        auto u = std::make_unsigned_t<T>(v);
        for (std::size_t i = 0; i < sizeof(T); ++i) b += char(u & 0xFF), u = std::make_unsigned_t<T>(std::uint64_t(u) >> 8);
    }
    void u8(std::uint8_t v) { b += char(v); }
    void flag(bool v) { u8(v ? 1 : 0); }
    void flags(bool one, bool two, bool four = false) { u8(std::uint8_t((one ? 1 : 0) | (two ? 2 : 0) | (four ? 4 : 0))); }
    void f(float v) {
        std::uint32_t u;
        std::memcpy(&u, &v, 4);
        raw(u);
    }
    void v3(const V3 &v) { f(v.x), f(v.y), f(v.z); }
    template <class E> void e(E v) { u8(std::uint8_t(v)); }
    void text(const std::string &s) { u8(std::uint8_t(s.size())), b += s; }
};
struct In {
    std::string_view b;
    std::size_t at{};
    bool ok{true};
    template <class T> T raw() {
        if (b.size() - at < sizeof(T)) return ok = false, at = b.size(), T{};
        std::uint64_t u = 0;
        for (std::size_t i = 0; i < sizeof(T); ++i) u |= std::uint64_t(std::uint8_t(b[at + i])) << (8 * i);
        at += sizeof(T);
        return T(u);
    }
    std::uint8_t u8() { return raw<std::uint8_t>(); }
    bool flag() {
        const auto v = u8();
        if (v > 1) ok = false;
        return v == 1;
    }
    float f(float lo, float hi) {
        const auto u = raw<std::uint32_t>();
        float v;
        std::memcpy(&v, &u, 4);
        if (!(v >= lo && v <= hi)) return ok = false, 0.f;  // also not a number
        return v;
    }
    V3 v3(float most) {
        V3 v;
        v.x = f(-most, most), v.y = f(-most, most), v.z = f(-most, most);
        return v;
    }
    template <class E> E e() {
        const auto v = u8();
        if (v >= std::uint8_t(E::count)) return ok = false, E{};
        return E(v);
    }
    std::int64_t time(std::int64_t lo = 0) {
        const auto v = raw<std::int64_t>();
        if (v < lo || v > maxTime) return ok = false, 0;
        return v;
    }
    std::size_t count(std::size_t n, std::size_t most) {
        if (n > most) return ok = false, 0;
        return n;
    }
    std::string text(std::size_t most);
};

}  // namespace detail

/// Text a HUD may show: valid UTF-8 without control characters, at most `most` bytes.
inline bool plain(std::string_view s, std::size_t most) {
    if (s.size() > most) return false;
    for (std::size_t i = 0; i < s.size();) {
        const auto c = std::uint8_t(s[i]);
        if (c < 0x20 || c == 0x7F) return false;
        const std::size_t n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
        if (!n || i + n > s.size()) return false;
        for (std::size_t k = 1; k < n; ++k)
            if ((std::uint8_t(s[i + k]) & 0xC0) != 0x80) return false;
        const auto second = n > 1 ? std::uint8_t(s[i + 1]) : 0;
        if ((c == 0xE0 && second < 0xA0) || (c == 0xED && second > 0x9F) || (c == 0xF0 && second < 0x90) || (c == 0xF4 && second > 0x8F)) return false;
        i += n;
    }
    return true;
}
inline std::string detail::In::text(std::size_t most) {
    const std::size_t n = u8();
    if (!ok || b.size() - at < n || !plain(b.substr(at, n), most)) return ok = false, std::string();
    std::string s(b.substr(at, n));
    at += n;
    return s;
}

namespace detail {

inline void put(Out &o, const Rules &r) { o.e(r.damage), o.flags(r.fallDamage, r.shove, r.carsBurn); }
inline Rules rules(In &i) {
    Rules r;
    r.damage = i.e<Damage>();
    const auto f = i.u8();
    r.fallDamage = f & 1, r.shove = f & 2, r.carsBurn = f & 4;
    return r;
}
inline void put(Out &o, const Which &w) {
    o.flag(w.all);
    if (w.all) return;
    o.raw(std::uint16_t(w.ids.size()));
    for (const auto id : w.ids) o.raw(id);
}
inline Which which(In &i, std::size_t most) {
    Which w;
    w.all = i.flag();
    if (w.all) return w;
    const auto n = i.count(i.raw<std::uint16_t>(), most);
    w.ids.reserve(n);
    for (std::size_t k = 0; k < n && i.ok; ++k) w.ids.push_back(i.raw<std::uint16_t>());
    return w;
}
inline void put(Out &o, const Motion &m, bool was) {
    o.e(m.type);
    if (m.type == Motion::Type::none) return o.raw(m.from);
    o.v3(m.by), o.v3(m.pivot), o.f(m.rate), o.raw(m.periodMs), o.raw(m.from);
    if (was) o.v3(m.was);
}
inline Motion motion(In &i, bool was) {
    Motion m;
    m.type = i.e<Motion::Type>();
    if (m.type == Motion::Type::none) return m.from = i.time(), m;
    m.by = i.v3(2 * maxReach), m.pivot = i.v3(maxReach), m.rate = i.f(-3600, 3600), m.periodMs = i.raw<std::uint32_t>(), m.from = i.time();
    if (m.periodMs > 3600000) i.ok = false;
    if (was) m.was = i.v3(360);
    return m;
}
inline constexpr std::uint8_t pieceTurned = 1, pieceState = 2, pieceMotion = 4;
inline void put(Out &o, const Piece &p) {
    const bool lean = p.yaw != 0 || p.pitch != 0 || p.roll != 0, state = p.state != State::normal || p.before != State::normal, moves = p.motion.type != Motion::Type::none;
    o.raw(p.id), o.e(p.kind), o.e(p.colour);
    o.u8(std::uint8_t((lean ? pieceTurned : 0) | (state ? pieceState : 0) | (moves ? pieceMotion : 0)));
    o.v3(p.at);
    if (lean) o.f(p.yaw), o.f(p.pitch), o.f(p.roll);
    if (state) o.e(p.state), o.e(p.before), o.raw(p.stateFrom);
    if (moves) put(o, p.motion, true);
}
inline Piece piece(In &i) {
    Piece p;
    p.id = i.raw<std::uint16_t>(), p.kind = i.e<Kind>(), p.colour = i.e<Colour>();
    const auto f = i.u8();
    if (f > 7) i.ok = false;
    p.at = i.v3(3 * maxReach);  // where it stands now, moved along
    if (f & pieceTurned) p.yaw = i.f(-360, 360), p.pitch = i.f(-360, 360), p.roll = i.f(-360, 360);
    if (f & pieceState) p.state = i.e<State>(), p.before = i.e<State>(), p.stateFrom = i.time();
    if (f & pieceMotion) p.motion = motion(i, true);
    return p;
}
inline constexpr std::size_t maxPieceBytes = 5 + 12 + 12 + 10 + 1 + 24 + 4 + 4 + 8 + 12, markBytes = 2 + 1 + 1 + 12 + 12 + 4 + 4;

template <class T, class Fn> void put(Out &o, const Part<T> &p, Fn &&fn) {
    o.e(p.is);
    if (p) fn(p.value);
}
template <class T, class Fn> void part(In &i, Part<T> &p, Fn &&fn) {
    const auto is = i.u8();
    if (is > 2) return void(i.ok = false);
    if (is == 1) p.off();
    if (is == 2) p.is = Part<T>::Is::set, fn(p.value);
}

inline void body(Out &o, const Stage &m) {
    o.raw(m.arena), o.v3(m.frame.origin), o.f(m.frame.heading), o.f(m.killZ), o.raw(m.minute), o.text(m.weather), put(o, m.rules);
}
inline void body(Out &o, const RulesNow &m) { o.raw(m.arena), put(o, m.rules), o.f(m.killZ); }
inline void body(Out &o, const Pieces &m) {
    o.raw(m.arena), o.raw(m.build), o.raw(std::uint16_t(m.pieces.size()));
    for (const auto &p : m.pieces) put(o, p);
}
inline void body(Out &o, const Built &m) { o.raw(m.arena), o.raw(m.build), o.raw(m.total), o.flag(m.replace); }
inline void body(Out &o, const Change &m) {
    o.raw(m.arena), put(o, m.which), o.u8(m.state ? std::uint8_t(*m.state) : 0xFF), o.u8(m.colour ? std::uint8_t(*m.colour) : 0xFF), o.raw(m.from);
}
inline void body(Out &o, const Move &m) { o.raw(m.arena), put(o, m.which), put(o, m.motion, false); }
inline void body(Out &o, const Marks &m) {
    o.raw(m.arena), o.u8(std::uint8_t(m.marks.size()));
    for (const auto &k : m.marks) o.raw(k.id), o.e(k.kind), o.e(k.colour), o.v3(k.at), o.v3(k.to), o.f(k.heading), o.f(k.radius);
}
inline void body(Out &o, const Unmark &m) { o.raw(m.arena), put(o, m.which); }
inline void body(Out &o, const Place &m) {
    o.raw(m.arena), o.raw(m.serial), o.flag(m.enter), o.v3(m.at), o.f(m.heading), o.raw(m.frozenUntil), o.u8(m.team), o.e(m.colour);
}
inline void body(Out &o, const Freeze &m) { o.raw(m.arena), o.flag(m.on); }
inline void body(Out &o, const Leave &m) { o.raw(m.arena), o.e(m.why), o.v3(m.back), o.f(m.heading); }
inline void body(Out &o, const Loadout &m) {
    o.raw(m.arena), o.raw(m.armour), o.raw(m.health), o.u8(std::uint8_t(m.weapons.size()));
    for (const auto &w : m.weapons) o.raw(w.hash), o.raw(w.ammo);
}
inline void body(Out &o, const Car &m) { o.raw(m.arena), o.raw(m.entity), o.raw(m.spawn), o.e(m.colour), o.flags(m.locked, m.strong); }
inline void body(Out &o, const Push &m) { o.raw(m.arena), o.raw(m.serial), o.raw(m.entity), o.raw(m.by), o.v3(m.speed), o.raw(m.ragdollMs); }
inline void body(Out &o, const Spectate &m) { o.raw(m.arena), o.flag(m.on); }
inline void body(Out &o, const Trail &m) { o.raw(m.arena), o.raw(m.entity), o.flag(m.on), o.e(m.colour), o.f(m.length), o.f(m.height); }
inline void body(Out &o, const Members &m) {
    o.raw(m.arena), o.u8(std::uint8_t(m.members.size()));
    for (const auto &p : m.members) o.raw(p.entity), o.u8(p.team), o.e(p.colour), o.u8(p.flags);
}
inline void body(Out &o, const Follow &m) {
    o.raw(m.arena), o.u8(std::uint8_t(m.marks.size()));
    for (const auto &k : m.marks) o.raw(k.mark), o.raw(k.entity);
}
inline void body(Out &o, const Pace &m) { o.raw(m.arena), o.f(m.factor); }
inline void body(Out &o, const Clock &m) { o.raw(m.token), o.raw(m.ms); }
inline void body(Out &o, const Hud &m) {
    o.raw(m.arena);
    put(o, m.top, [&](const auto &v) {
        o.u8(std::uint8_t(v.size()));
        for (const auto &t : v) o.text(t.label), o.text(t.value);
    });
    put(o, m.clock, [&](const auto &v) { o.raw(v.ends), o.raw(v.urgentS); });
    put(o, m.board, [&](const auto &v) {
        o.text(v.title), o.u8(std::uint8_t(v.rows.size()));
        for (const auto &r : v.rows) o.u8(r.place), o.text(r.name), o.text(r.note), o.e(r.colour), o.flags(r.me, r.out);
    });
    put(o, m.goal, [&](const auto &v) { o.text(v.title), o.text(v.text), o.f(v.progress); });
    put(o, m.banner, [&](const auto &v) { o.text(v.title), o.text(v.text), o.e(v.colour), o.e(v.tone), o.raw(v.ms); });
    put(o, m.toast, [&](const auto &v) { o.text(v.text), o.e(v.tone); });
    put(o, m.count, [&](const auto &v) { o.raw(v.from), o.u8(v.n); });
    put(o, m.keys, [&](const auto &v) {
        o.u8(std::uint8_t(v.size()));
        for (const auto &k : v) o.e(k.key), o.text(k.label);
    });
}

inline void read(In &i, Stage &m) {
    m.arena = i.raw<std::uint32_t>(), m.frame.origin = i.v3(1e6f), m.frame.heading = i.f(-360, 360), m.killZ = i.f(-2 * maxReach, 2 * maxReach);
    m.minute = i.raw<std::int16_t>(), m.weather = i.text(labelBytes), m.rules = rules(i);
    if (m.minute < -1 || m.minute >= 1440) i.ok = false;
}
inline void read(In &i, RulesNow &m) { m.arena = i.raw<std::uint32_t>(), m.rules = rules(i), m.killZ = i.f(-2 * maxReach, 2 * maxReach); }
inline void read(In &i, Pieces &m) {
    m.arena = i.raw<std::uint32_t>(), m.build = i.raw<std::uint32_t>();
    const auto n = i.count(i.raw<std::uint16_t>(), maxPieces);
    for (std::size_t k = 0; k < n && i.ok; ++k) m.pieces.push_back(piece(i));
}
inline void read(In &i, Built &m) {
    m.arena = i.raw<std::uint32_t>(), m.build = i.raw<std::uint32_t>(), m.total = i.raw<std::uint16_t>(), m.replace = i.flag();
    if (m.total > maxPieces) i.ok = false;
}
inline void read(In &i, Change &m) {
    m.arena = i.raw<std::uint32_t>(), m.which = which(i, maxPieces);
    const auto s = i.u8(), c = i.u8();
    if (s != 0xFF) m.state = State(s), i.ok = i.ok && s < std::uint8_t(State::count);
    if (c != 0xFF) m.colour = Colour(c), i.ok = i.ok && c < std::uint8_t(Colour::count);
    m.from = i.time();
}
inline void read(In &i, Move &m) { m.arena = i.raw<std::uint32_t>(), m.which = which(i, maxPieces), m.motion = motion(i, false); }
inline void read(In &i, Marks &m) {
    m.arena = i.raw<std::uint32_t>();
    const auto n = i.count(i.u8(), maxMarks);
    for (std::size_t k = 0; k < n && i.ok; ++k) {
        Mark a;
        a.id = i.raw<std::uint16_t>(), a.kind = i.e<MarkKind>(), a.colour = i.e<Colour>(), a.at = i.v3(maxReach), a.to = i.v3(maxReach);
        a.heading = i.f(-360, 360), a.radius = i.f(0, maxReach);
        m.marks.push_back(a);
    }
}
inline void read(In &i, Unmark &m) { m.arena = i.raw<std::uint32_t>(), m.which = which(i, maxMarks); }
inline void read(In &i, Place &m) {
    m.arena = i.raw<std::uint32_t>(), m.serial = i.raw<std::uint32_t>(), m.enter = i.flag(), m.at = i.v3(maxReach), m.heading = i.f(-360, 360);
    m.frozenUntil = i.time(untilTold), m.team = i.u8(), m.colour = i.e<Colour>();
}
inline void read(In &i, Freeze &m) { m.arena = i.raw<std::uint32_t>(), m.on = i.flag(); }
inline void read(In &i, Leave &m) { m.arena = i.raw<std::uint32_t>(), m.why = i.e<Why>(), m.back = i.v3(1e6f), m.heading = i.f(-360, 360); }
inline void read(In &i, Loadout &m) {
    m.arena = i.raw<std::uint32_t>(), m.armour = i.raw<std::int16_t>(), m.health = i.raw<std::int16_t>();
    if (m.armour < -1 || m.armour > 1000 || m.health < -1 || m.health > 1000) i.ok = false;
    const auto n = i.count(i.u8(), maxWeapons);
    for (std::size_t k = 0; k < n && i.ok; ++k) {
        Weapon w;
        w.hash = i.raw<std::uint32_t>(), w.ammo = i.raw<std::uint16_t>();
        m.weapons.push_back(w);
    }
}
inline void read(In &i, Car &m) {
    m.arena = i.raw<std::uint32_t>(), m.entity = i.raw<std::uint64_t>(), m.spawn = i.raw<std::uint64_t>(), m.colour = i.e<Colour>();
    const auto f = i.u8();
    m.locked = f & 1, m.strong = f & 2;
}
inline void read(In &i, Push &m) {
    m.arena = i.raw<std::uint32_t>(), m.serial = i.raw<std::uint32_t>(), m.entity = i.raw<std::uint64_t>(), m.by = i.raw<std::uint64_t>(), m.speed = i.v3(maxSpeed);
    m.ragdollMs = i.raw<std::uint16_t>();
}
inline void read(In &i, Spectate &m) { m.arena = i.raw<std::uint32_t>(), m.on = i.flag(); }
inline void read(In &i, Trail &m) {
    m.arena = i.raw<std::uint32_t>(), m.entity = i.raw<std::uint64_t>(), m.on = i.flag(), m.colour = i.e<Colour>(), m.length = i.f(0, maxReach), m.height = i.f(0, 20);
}
inline void read(In &i, Members &m) {
    m.arena = i.raw<std::uint32_t>();
    const auto n = i.count(i.u8(), maxPlayers);
    for (std::size_t k = 0; k < n && i.ok; ++k) {
        Member p;
        p.entity = i.raw<std::uint64_t>(), p.team = i.u8(), p.colour = i.e<Colour>(), p.flags = i.u8();
        m.members.push_back(p);
    }
}
inline void read(In &i, Follow &m) {
    m.arena = i.raw<std::uint32_t>();
    const auto n = i.count(i.u8(), maxMarks);
    for (std::size_t k = 0; k < n && i.ok; ++k) {
        Follow::One a;
        a.mark = i.raw<std::uint16_t>(), a.entity = i.raw<std::uint64_t>();
        m.marks.push_back(a);
    }
}
inline void read(In &i, Pace &m) { m.arena = i.raw<std::uint32_t>(), m.factor = i.f(minPace, maxPace); }
inline void read(In &i, Clock &m) { m.token = i.raw<std::uint32_t>(), m.ms = i.time(); }
inline void read(In &i, Hud &m) {
    m.arena = i.raw<std::uint32_t>();
    part(i, m.top, [&](auto &v) {
        for (std::size_t n = i.count(i.u8(), maxTop); n && i.ok; --n) {
            Hud::Top t;
            t.label = i.text(labelBytes), t.value = i.text(labelBytes);
            v.push_back(std::move(t));
        }
    });
    part(i, m.clock, [&](auto &v) { v.ends = i.time(), v.urgentS = i.raw<std::uint16_t>(); });
    part(i, m.board, [&](auto &v) {
        v.title = i.text(titleBytes);
        for (std::size_t n = i.count(i.u8(), maxRows); n && i.ok; --n) {
            Hud::Row r;
            r.place = i.u8(), r.name = i.text(nameBytes), r.note = i.text(noteBytes), r.colour = i.e<Colour>();
            const auto f = i.u8();
            r.me = f & 1, r.out = f & 2;
            v.rows.push_back(std::move(r));
        }
    });
    part(i, m.goal, [&](auto &v) { v.title = i.text(titleBytes), v.text = i.text(textBytes), v.progress = i.f(-1, 1); });
    part(i, m.banner, [&](auto &v) { v.title = i.text(titleBytes), v.text = i.text(textBytes), v.colour = i.e<Colour>(), v.tone = i.e<Tone>(), v.ms = i.raw<std::uint32_t>(); });
    part(i, m.toast, [&](auto &v) { v.text = i.text(textBytes), v.tone = i.e<Tone>(); });
    part(i, m.count, [&](auto &v) { v.from = i.time(), v.n = i.u8(); });
    part(i, m.keys, [&](auto &v) {
        for (std::size_t n = i.count(i.u8(), maxKeys); n && i.ok; --n) {
            Hud::KeyHint k;
            k.key = i.e<Key>(), k.label = i.text(labelBytes);
            v.push_back(std::move(k));
        }
    });
}

inline constexpr std::string_view digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
inline std::string base64(std::string_view in) {
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < in.size(); i += 3) {
        std::uint32_t v = std::uint32_t(std::uint8_t(in[i])) << 16;
        if (i + 1 < in.size()) v |= std::uint32_t(std::uint8_t(in[i + 1])) << 8;
        if (i + 2 < in.size()) v |= std::uint8_t(in[i + 2]);
        out += digits[v >> 18], out += digits[v >> 12 & 63];
        out += i + 1 < in.size() ? digits[v >> 6 & 63] : '=';
        out += i + 2 < in.size() ? digits[v & 63] : '=';
    }
    return out;
}
inline std::optional<std::string> unbase64(std::string_view in) {
    if (in.size() % 4) return std::nullopt;
    std::string out;
    out.reserve(in.size() / 4 * 3);
    for (std::size_t i = 0; i < in.size(); i += 4) {
        std::uint32_t v = 0;
        int pad = 0;
        for (std::size_t k = 0; k < 4; ++k) {
            const char c = in[i + k];
            if (c == '=' && i + 4 == in.size() && k >= 2) {
                ++pad, v <<= 6;
                continue;
            }
            const auto d = digits.find(c);
            if (pad || d == std::string_view::npos) return std::nullopt;
            v = v << 6 | std::uint32_t(d);
        }
        out += char(v >> 16 & 0xFF);
        if (pad < 2) out += char(v >> 8 & 0xFF);
        if (pad < 1) out += char(v & 0xFF);
    }
    return out;
}

}  // namespace detail

/// One message as it stands in a frame; empty when it is too large for one (its sender bounds it before).
inline std::string encode(const Message &m) {
    detail::Out o;
    o.u8(std::uint8_t(m.index() + 1)), o.raw(std::uint16_t(0));
    std::visit([&](const auto &v) { detail::body(o, v); }, m);
    const std::size_t n = o.b.size() - 3;
    if (n > maxBody) return {};
    o.b[1] = char(n & 0xFF), o.b[2] = char(n >> 8);
    return std::move(o.b);
}
/// One more encoded message in the last of `list`, or in a new frame.
inline void append(std::vector<std::string> &list, const std::string &encoded) {
    if (encoded.empty()) return;
    if (list.empty() || list.back().size() + encoded.size() > maxFrame) list.emplace_back(1, char(version));
    list.back() += encoded;
}
/// Messages in order, as few frames as they need. `dropped` counts any that fit none.
inline std::vector<std::string> frames(const std::vector<Message> &list, std::size_t *dropped = nullptr) {
    std::vector<std::string> out;
    for (const auto &m : list) {
        const auto b = encode(m);
        if (b.empty() && dropped) ++*dropped;
        append(out, b);
    }
    return out;
}
/// The messages of a frame. nullopt: it does not hold (another version, a length past its end, a value out of bounds).
inline std::optional<std::vector<Message>> decode(std::string_view frame) {
    if (frame.empty() || frame.size() > maxFrame || std::uint8_t(frame[0]) != version) return std::nullopt;
    std::vector<Message> out;
    for (std::size_t at = 1; at < frame.size();) {
        if (frame.size() - at < 3) return std::nullopt;
        const auto type = std::uint8_t(frame[at]);
        const std::size_t n = std::uint8_t(frame[at + 1]) | std::size_t(std::uint8_t(frame[at + 2])) << 8;
        at += 3;
        if (!type || frame.size() - at < n) return std::nullopt;
        detail::In i{frame.substr(at, n)};
        at += n;
        std::optional<Message> m;
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            (void)((type == I + 1 && [&] {
                std::variant_alternative_t<I, Message> v;
                detail::read(i, v);
                m = std::move(v);
                return true;
            }()) || ...);
        }(std::make_index_sequence<std::variant_size_v<Message>>{});
        if (!m) continue;  // a later version's
        if (!i.ok) return std::nullopt;
        out.push_back(std::move(*m));
    }
    return out;
}

/// The notice's text round a frame, and the messages in one. Not one of ours: nullopt from isNotice() on.
inline std::string noticeText(std::string_view frame) {
    return "{\"t\":\"event\",\"name\":\"" + std::string(noticeName) + "\",\"script\":true,\"data\":{\"b\":\"" + detail::base64(frame) + "\"}}";
}
inline constexpr std::string_view noticeHead = "{\"t\":\"event\",\"name\":\"sixm.arena\",\"script\":true,\"data\":{\"b\":\"", noticeTail = "\"}}";
inline bool isNotice(std::string_view text) { return text.starts_with(noticeHead) && text.ends_with(noticeTail) && text.size() >= noticeHead.size() + noticeTail.size(); }
inline std::optional<std::vector<Message>> fromNotice(std::string_view text) {
    if (!isNotice(text) || text.size() > 4096) return std::nullopt;
    const auto frame = detail::unbase64(text.substr(noticeHead.size(), text.size() - noticeHead.size() - noticeTail.size()));
    return frame ? decode(*frame) : std::nullopt;
}

/// A stage's pieces as messages that each fit a frame, and the Built that ends them.
inline std::vector<Message> pieceMessages(std::uint32_t arena, std::uint32_t build, const std::vector<Piece> &pieces, std::size_t total, bool replace) {
    std::vector<Message> out;
    Pieces part{arena, build, {}};
    std::size_t bytes = 0;
    for (const auto &p : pieces) {
        detail::Out o;
        detail::put(o, p);
        if (bytes + o.b.size() > maxBody - 16) out.push_back(std::move(part)), part = {arena, build, {}}, bytes = 0;
        bytes += o.b.size();
        part.pieces.push_back(p);
    }
    if (!part.pieces.empty()) out.push_back(std::move(part));
    out.push_back(Built{arena, build, std::uint16_t(total), replace});
    return out;
}
inline std::vector<Message> markMessages(std::uint32_t arena, const std::vector<Mark> &marks) {
    constexpr std::size_t each = (maxBody - 8) / detail::markBytes;
    std::vector<Message> out;
    for (std::size_t at = 0; at < marks.size(); at += each)
        out.push_back(Marks{arena, {marks.begin() + std::ptrdiff_t(at), marks.begin() + std::ptrdiff_t(std::min(marks.size(), at + each))}});
    return out;
}

// ---- client -> server ----

/// What a player's game says. Each is a word of evidence: the server decides what it means, and one that does not fit is
/// left out, never held against the player.
struct Ask {
    enum class What : std::uint8_t {
        ready,  ///< `serial`: that build stands, solid
        at,     ///< `serial`: the Place with it was carried out, the player stands there
        key,    ///< an arena key was pressed
        shove,  ///< the player shoves: `entity` is who the game sees in front (0: nobody), `heading` where to (world, clockwise)
        hit,    ///< the player's car (or body) ran into `entity` with `speed` m/s
        watch,  ///< a spectator looks at `entity` (0: at the stage)
        clock,  ///< `serial`: a token the answer carries back
        cannot, ///< `serial`: that build could not be made here; the server takes the player out, back into the world
        lost,   ///< the game hung for so long that it knows nothing of the arena any more: out as well (`serial` 0)
        count
    } what{};
    std::uint32_t arena{}, serial{};
    std::uint64_t entity{};
    Key key{};
    float heading{}, speed{};
    bool operator==(const Ask &) const = default;
};
inline constexpr std::array<std::string_view, std::size_t(Ask::What::count)> askNames{"ready", "at", "key", "shove", "hit", "watch", "clock", "cannot", "lost"};

inline std::string askCommand(const Ask &a) {
    char b[128];
    const auto e = static_cast<unsigned long long>(a.entity);
    int n = std::snprintf(b, sizeof b, "arena-use %s %u", std::string(askNames[std::size_t(a.what)]).c_str(), a.arena);
    const auto rest = sizeof b - std::size_t(n);
    switch (a.what) {
    case Ask::What::ready: case Ask::What::at: case Ask::What::clock: case Ask::What::cannot: case Ask::What::lost: std::snprintf(b + n, rest, " %u", a.serial); break;
    case Ask::What::key: std::snprintf(b + n, rest, " %s", std::string(keyNames[std::size_t(a.key)]).c_str()); break;
    case Ask::What::shove: std::snprintf(b + n, rest, " %llu %.1f", e, double(a.heading)); break;
    case Ask::What::hit: std::snprintf(b + n, rest, " %llu %.1f", e, double(a.speed)); break;
    case Ask::What::watch: std::snprintf(b + n, rest, " %llu", e); break;
    default: break;
    }
    return b;
}
/// nullopt: not one of these, or out of bounds.
inline std::optional<Ask> parseAsk(std::string_view line) {
    if (line.size() > 120 || !line.starts_with(command)) return std::nullopt;
    std::array<std::string_view, 5> w;
    std::size_t n = 0;
    for (std::size_t at = command.size(); at < line.size();) {
        const auto end = std::min(line.find(' ', at), line.size());
        if (end == at || n == w.size()) return std::nullopt;
        w[n++] = line.substr(at, end - at);
        at = end + 1;
        if (at == line.size()) return std::nullopt;
    }
    const auto num = [&](std::size_t i, auto &out) {
        const auto [end, ec] = std::from_chars(w[i].data(), w[i].data() + w[i].size(), out);
        return ec == std::errc{} && end == w[i].data() + w[i].size();
    };
    Ask a;
    const auto what = n ? number(askNames, w[0]) : std::nullopt;
    if (!what || n < 3 || !num(1, a.arena)) return std::nullopt;
    a.what = Ask::What(*what);
    if (!a.arena && a.what != Ask::What::clock) return std::nullopt;
    switch (a.what) {
    case Ask::What::ready: case Ask::What::at: case Ask::What::clock: case Ask::What::cannot: case Ask::What::lost: return n == 3 && num(2, a.serial) ? std::optional(a) : std::nullopt;
    case Ask::What::key: {
        const auto k = number(keyNames, w[2]);
        if (n != 3 || !k) return std::nullopt;
        return a.key = Key(*k), a;
    }
    case Ask::What::shove: return n == 4 && num(2, a.entity) && num(3, a.heading) && std::abs(a.heading) <= 720 ? std::optional(a) : std::nullopt;
    case Ask::What::hit: return n == 4 && num(2, a.entity) && a.entity && num(3, a.speed) && a.speed >= 0 && a.speed <= 200 ? std::optional(a) : std::nullopt;
    case Ask::What::watch: return n == 3 && num(2, a.entity) ? std::optional(a) : std::nullopt;
    default: return std::nullopt;
    }
}

/// The arena clock on the client. Ask::clock goes out a few times when an arena begins and every ten seconds after; the
/// answer with the shortest way there and back says most, and older ones count less, so a drifting clock is followed.
class ClockSync {
  public:
    std::uint32_t ask(std::int64_t localMs) {
        sent_ = localMs;
        return ++token_;
    }
    void heard(const Clock &c, std::int64_t localMs) {
        if (c.token != token_ || localMs < sent_) return;
        const std::int64_t trip = localMs - sent_;
        ++token_;  // this answer counts once
        if (!known_ || trip <= trip_ + (localMs - at_) / 1000) {  // an old answer gets a millisecond worse each second
            offset_ = c.ms + trip / 2 - localMs, trip_ = trip, at_ = localMs, known_ = true;
        }
    }
    bool known() const { return known_; }
    std::int64_t now(std::int64_t localMs) const { return localMs + offset_; }
    std::int64_t trip() const { return trip_; }

  private:
    std::uint32_t token_{};
    std::int64_t sent_{}, offset_{}, trip_{}, at_{};
    bool known_{};
};

}  // namespace sixm::arena::wire
