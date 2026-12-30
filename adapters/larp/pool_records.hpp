#pragma once
// SixM Online pool (8-ball, server resource online.pool): the plain records between the network client, the game module
// (pool_host.inl in sixm-larp-callback.asi) and the F8 menu (SixMMenu.asi), and the table maths every game near a table
// must do the same way. Data only: no handles, bounded text. Pure maths and text, tested headless (tests/pool_tests.cpp).
//
//   server --online.pool.match--> client --PoolState--> game module, menu        (the match as the server sees it)
//   server --online.pool.near--> client --PoolState::nearby--> game module, menu (the table the player is near: the
//                                                                                 prompt, an auto-start countdown)
//   menu --PoolControl--> game module                                              (aim, power, spin, Play, Shoot, Leave)
//   game module --PoolRequest--> client --online.pool.*--> server                  (join, strike, result, witness, leave)
//   game module --PoolStatus--> menu                                               (table near, aim, what it is doing)
//
// Table space: metres from the centre of the playing surface, x along its length, y across (right-handed seen from
// above). The game module derives the frame from the engine's six pocket positions (poolTableFrame), so every game that
// sees the same table entity gets the same frame, and the server judges positions in the same units.
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <type_traits>

namespace sixm::larp {

inline constexpr int poolBalls = 16;
inline constexpr float poolBallRadius = 0.028575f;

/// The game's ball models: index = ball number (0 the cue ball), keys = murmur64 of prop_am_pool_ball_cue and
/// prop_am_pool_ball_01a .. 15a (tools/creator/gen_creator_catalogue.py murmur64).
inline constexpr std::uint64_t poolBallKeys[poolBalls] = {
    0xF09E41F14FEB602Cull, 0x05225D29F4E69C85ull, 0x7EDFD48BC986176Dull, 0xC0F2713ADABD8377ull,
    0xC624F866EBE4A9FAull, 0xB0409B65FC36806Eull, 0x4D7757E4175B3AA7ull, 0x9CA17951FFB24B03ull,
    0x41EB04B1D104C203ull, 0x6DA41DEBD8A44491ull, 0x4C3E07F9974FA23Full, 0x995AE8FBDE529694ull,
    0x77EA6A0C3201AA98ull, 0xFA9A5BCB02E3DA86ull, 0x2D7FF0AE0FC14FE5ull, 0x29507D7F7D9CEEEEull};

/// The game's pool table models (its pool script's 17 table slots use these three; online.pool config [[models]]).
struct PoolTableModel {
    std::uint64_t key;
    const char *id;
};
inline constexpr PoolTableModel poolTableModels[] = {
    {0x85D0327384C390FCull, "prop_am_pool_table_01a"},
    {0x301C91A7E61709BCull, "prop_am_pool_table_03a"},
    {0x893DD7C3EDEC2753ull, "prop_am_pool_table_top_01a"},
};
inline const char *poolTableModelId(std::uint64_t key) noexcept {
    for (const auto &m : poolTableModels)
        if (m.key == key) return m.id;
    return nullptr;
}

struct PoolBall {
    float x{}, y{};
};

/// The known table the server says the player stands near (online.pool.near): the game's "E  Pool: play" prompt comes
/// from it whatever the game's own table lookup finds, and the auto-start countdown with it.
struct PoolNear {
    enum State : std::uint32_t { none = 0, free = 1, waiting = 2, playing = 3, yours = 4 };
    std::uint32_t state{};        ///< State; none: no known table near
    std::uint32_t revision{};     ///< +1 for each online.pool.near
    float x{}, y{}, z{}, heading{};  ///< the table as the server lists it (heading in degrees)
    std::uint64_t model{};        ///< its model key (poolTableModels)
    char id[32]{};
    char name[48]{};
    char waiter[32]{};            ///< state waiting: who waits there
    std::uint64_t autoAt{};       ///< client uptime when the auto-start begins (0: no countdown)
    char autoWith[32]{};          ///< the other player of the countdown
};

/// Client -> game module and menu: the match the server last described (online.pool.match), plus the answer to the
/// game's newest request. Owned by the client; rewritten at least every 250 ms while it relays (stamp).
struct PoolState {
    static constexpr auto channelName = L"PoolState";
    enum Phase : std::uint32_t { none = 0, waiting = 1, aiming = 2, rolling = 3, ended = 4 };
    enum Ack : std::uint32_t { idle = 0, sent = 1, done = 2, refused = 3, failed = 4 };
    std::uint32_t version{1}, pid{};
    std::uint64_t stamp{};        ///< client uptime (GetTickCount64) of the last write
    std::uint64_t connection{};   ///< the client's admission nonce: requests carry it
    std::uint64_t revision{};     ///< the server's snapshot revision (0: no match)
    std::uint64_t match{};        ///< FNV-1a of matchId (0: no match)
    char matchId[48]{};
    std::uint32_t phase{};        ///< Phase
    std::uint32_t you{};          ///< 0 a spectator, else your seat (1 or 2)
    std::uint32_t shooter{};      ///< whose turn: 1 or 2
    std::uint32_t serial{};       ///< the last shot's number (the next shot is serial + 1)
    std::uint32_t rack{};         ///< 1: the balls are in the engine's rack (no positions yet)
    std::uint32_t on{};           ///< bit b: ball b is on the table
    std::array<PoolBall, poolBalls> pos{};  ///< table space, for the balls on the table (rack == 0)
    float tableX{}, tableY{}, tableZ{}, tableHeading{};  ///< where the server's table is; heading in degrees
    std::uint64_t tableModel{};   ///< its model key
    char tableId[32]{};
    std::uint32_t strikeSerial{}; ///< phase rolling: the shot to play (0: none)
    float angle{}, power{}, spin{}, ox{}, oy{};
    char names[2][32]{};
    std::uint32_t groups[2]{};    ///< 0 open table, 1 solids, 2 stripes
    std::uint32_t left[2]{};      ///< balls of that group still on the table
    std::uint64_t turnEndsAt{};   ///< client uptime when the shooter's time runs out (0: no clock)
    std::uint32_t winner{};       ///< phase ended: 1 or 2 (0: nobody)
    std::uint32_t ackState{};     ///< Ack, for ackSerial
    std::uint64_t ackSerial{};    ///< the PoolRequest this answers
    char reason[24]{};
    char text[120]{};             ///< the server's last line ("Ada potted 3; Ada shoots again")
    char ackText[120]{};          ///< why the newest request was refused, or what it did
    PoolNear nearby{};            ///< online.pool.near: kept across matches (a match event leaves it alone)
};

/// Game module -> client: one request at a time, a new serial for each. Owned by the client (it reads the newest serial
/// once, only for its own connection and while fresh) and answered in PoolState::ack*.
struct PoolRequest {
    static constexpr auto channelName = L"PoolRequest";
    enum Kind : std::uint32_t { none = 0, join = 1, leave = 2, strike = 3, result = 4, witness = 5, get = 6, decline = 7 };
    std::uint32_t version{1}, pid{};
    std::uint64_t connection{}, serial{}, stamp{};  ///< connection: PoolState::connection; stamp: GetTickCount64()
    std::uint32_t kind{};         ///< Kind
    std::uint32_t shot{};         ///< strike, result, witness: the shot's number
    float x{}, y{}, z{}, heading{};  ///< join: the table the game found (heading in degrees)
    std::uint64_t model{};        ///< join: its model key (poolTableModels)
    float angle{}, power{}, spin{}, ox{}, oy{};  ///< strike
    std::int32_t firstHit{-2};    ///< result: the first ball the cue ball touched; -1 none; -2 not known
    std::uint32_t pocketed{};     ///< result, witness: bit b, ball b went down in this shot
    std::array<PoolBall, poolBalls> pos{};  ///< result: where every ball still on the table lies
};

/// Menu -> game module (owned by the game module, rewritten at least every 250 ms while the pool page is open).
struct PoolControl {
    static constexpr auto channelName = L"PoolControl";
    enum Action : std::uint32_t { none = 0, join = 1, leave = 2, shoot = 3, camera = 4, decline = 5 };
    std::uint32_t version{1}, pid{};
    std::uint64_t stamp{};        ///< GetTickCount64() of the write
    std::uint32_t open{};         ///< the pool page is open: the cue follows aim
    float aim{};                  ///< the cue's direction, degrees in table space (0 = +x, 90 = +y)
    float power{};                ///< 0..1
    float spin{};                 ///< -1 (draw) .. 1 (follow)
    float ox{}, oy{};             ///< where the cue meets the ball, -1..1
    std::uint32_t action{};       ///< Action, once per actionSerial
    std::uint32_t reserved{};
    std::uint64_t actionSerial{};
};

/// Game module -> menu (owned by the game module, rewritten every update).
struct PoolStatus {
    static constexpr auto channelName = L"PoolStatus";
    std::uint32_t version{1}, pid{};
    std::uint64_t stamp{};
    std::uint32_t tableNear{};    ///< a pool table is within reach (Play Here works)
    std::uint32_t simulating{};   ///< the engine simulates the match's table here
    std::uint32_t moving{};       ///< balls are rolling here
    std::uint32_t camera{};       ///< the table camera is on
    std::int32_t aimBall{-1};     ///< the ball on the aim line (_GET_BALL_ALONG_POOL_CUE_DIRECTION), -1 none
    float aim{};                  ///< the aim in effect, table degrees
    std::uint64_t handledAction{};///< PoolControl::actionSerial carried out last
    char text[96]{};              ///< what it is doing, or why it can't
};
static_assert(std::is_trivially_copyable_v<PoolState> && std::is_trivially_copyable_v<PoolRequest> &&
              std::is_trivially_copyable_v<PoolControl> && std::is_trivially_copyable_v<PoolStatus>);

inline constexpr std::uint64_t poolLeaseMs = 1500;
inline bool poolFresh(std::uint64_t stamp, std::uint64_t now, std::uint64_t lease = poolLeaseMs) noexcept {
    return stamp && stamp <= now && now - stamp <= lease;
}

/// FNV-1a of a match id (PoolState::match).
inline std::uint64_t poolMatchHash(const char *id) noexcept {
    std::uint64_t h = 1469598103934665603ull;
    for (; id && *id; ++id) h = (h ^ std::uint8_t(*id)) * 1099511628211ull;
    return h;
}

// ---- the table frame ------------------------------------------------------------------------------------------------

/// A table's frame in the game's world: centre, the surface height, the unit vector of its length (x) axis; y is x
/// turned 90 degrees anticlockwise seen from above. halfLength and halfWidth come from the pockets.
struct PoolFrame {
    float cx{}, cy{}, z{};
    float ax{1.f}, ay{0.f};
    float halfLength{}, halfWidth{};
    bool fromPockets{};
    PoolBall toTable(float wx, float wy) const noexcept {
        const float dx = wx - cx, dy = wy - cy;
        return {dx * ax + dy * ay, -dx * ay + dy * ax};
    }
    void toWorld(PoolBall t, float &wx, float &wy) const noexcept {
        wx = cx + t.x * ax - t.y * ay;
        wy = cy + t.x * ay + t.y * ax;
    }
};

/// An entity's front in the game's heading convention: heading 0 looks along +Y, 90 along -X (degrees).
inline void poolFront(float headingDeg, float &fx, float &fy) noexcept {
    const double a = double(headingDeg) * 3.14159265358979323846 / 180.0;
    fx = float(-std::sin(a));
    fy = float(std::cos(a));
}

/// The frame from the engine's six pocket positions (_GET_POCKET_POSITION_ON_POOL_TABLE): the centre is their mean;
/// the two pockets nearest the centre are the side pockets, so the width axis joins them and the length axis is
/// square to it. Its sign follows the table entity's front (then its right), so every game agrees. Without usable
/// pockets the entity's own position and front are the frame (fromPockets false).
inline PoolFrame poolTableFrame(const float (*pockets)[3], int count, float entityX, float entityY, float entityZ,
                                float headingDeg) noexcept {
    PoolFrame f;
    float fx, fy;
    poolFront(headingDeg, fx, fy);
    f.cx = entityX; f.cy = entityY; f.z = entityZ; f.ax = fx; f.ay = fy;
    if (!pockets || count != 6) return f;
    float cx = 0, cy = 0, cz = 0;
    for (int i = 0; i < 6; ++i) {
        if (!std::isfinite(pockets[i][0]) || !std::isfinite(pockets[i][1]) || !std::isfinite(pockets[i][2])) return f;
        cx += pockets[i][0]; cy += pockets[i][1]; cz += pockets[i][2];
    }
    cx /= 6; cy /= 6; cz /= 6;
    int a = -1, b = -1;
    float da = 1e30f, db = 1e30f;
    for (int i = 0; i < 6; ++i) {
        const float d = std::hypot(pockets[i][0] - cx, pockets[i][1] - cy);
        if (d < da) { b = a; db = da; a = i; da = d; }
        else if (d < db) { b = i; db = d; }
    }
    const float wx = pockets[a][0] - pockets[b][0], wy = pockets[a][1] - pockets[b][1];
    const float wl = std::hypot(wx, wy);
    if (wl < 0.2f) return f;  // not a table's pockets
    float lx = -wy / wl, ly = wx / wl;  // square to the width axis
    float d = lx * fx + ly * fy;
    if (std::fabs(d) < 0.1f) d = lx * fy - ly * fx;  // the front runs across the table: its right decides
    if (d < 0) { lx = -lx; ly = -ly; }
    f.cx = cx; f.cy = cy; f.z = cz; f.ax = lx; f.ay = ly; f.fromPockets = true;
    for (int i = 0; i < 6; ++i) {
        const PoolBall t = f.toTable(pockets[i][0], pockets[i][1]);
        f.halfLength = std::fmax(f.halfLength, std::fabs(t.x));
        f.halfWidth = std::fmax(f.halfWidth, std::fabs(t.y));
    }
    return f;
}

/// The heading (degrees, the game's convention) of a direction `tableDeg` degrees from the table's +x axis.
inline float poolWorldHeading(const PoolFrame &f, float tableDeg) noexcept {
    const double a = double(tableDeg) * 3.14159265358979323846 / 180.0;
    const double dx = f.ax * std::cos(a) - f.ay * std::sin(a), dy = f.ay * std::cos(a) + f.ax * std::sin(a);
    double h = std::atan2(-dx, dy) * 180.0 / 3.14159265358979323846;
    if (h < 0) h += 360.0;
    return float(h);
}

/// The angle _HIT_POOL_CUE_BALL and _SET_POOL_CUE_HEADING take: the cue's world heading less the table entity's
/// rotation, both in degrees (the game's pool script: heading mod 360 minus the table rotation * 57.29578), in [0, 360).
inline float poolEngineAngle(const PoolFrame &f, float tableDeg, float tableHeadingDeg) noexcept {
    float a = std::fmod(poolWorldHeading(f, tableDeg) - tableHeadingDeg, 360.f);
    if (a < 0) a += 360.f;
    return a;
}

/// A Vector2 argument of the VM: x and y packed in one 8-byte cell (ViceHook types.h: a Vector3 is x,y in one cell
/// and z in the next).
inline std::uint64_t poolPack2(float x, float y) noexcept {
    std::uint32_t a, b;
    std::memcpy(&a, &x, 4);
    std::memcpy(&b, &y, 4);
    return std::uint64_t(a) | (std::uint64_t(b) << 32);
}

/// A ball that left the table: below the cloth (it dropped into a pocket) or outside the rails.
inline bool poolPocketed(float z, float surfaceZ, PoolBall t, float halfLength, float halfWidth) noexcept {
    if (!std::isfinite(z) || !std::isfinite(t.x) || !std::isfinite(t.y)) return true;
    if (z < surfaceZ - 0.06f) return true;
    return std::fabs(t.x) > halfLength + 0.15f || std::fabs(t.y) > halfWidth + 0.15f;
}

/// One shot as a game watches it: which ball the cue ball touched first, and when every ball has stopped.
class PoolShotWatch {
  public:
    void start(const std::array<PoolBall, poolBalls> &at, std::uint32_t on, std::uint64_t now) noexcept {
        start_ = last_ = at;
        on_ = on;
        began_ = now;
        stillSince_ = 0;
        firstHit_ = -1;
        cueMoved_ = false;
    }
    /// A sample of where the balls are (`on`: still on the table). True once the balls have stopped: nothing moved more
    /// than `eps` metres for `stillMs` (and the cue ball moved at all, or `giveUpMs` passed).
    bool sample(const std::array<PoolBall, poolBalls> &at, std::uint32_t on, std::uint64_t now, float eps = 0.0008f,
                std::uint64_t stillMs = 500, std::uint64_t giveUpMs = 2500) noexcept {
        bool moving = on != on_;
        for (int b = 0; b < poolBalls; ++b) {
            if (!(on & (1u << b))) continue;
            if (std::hypot(at[b].x - last_[b].x, at[b].y - last_[b].y) > eps) moving = true;
            const float fromStart = std::hypot(at[b].x - start_[b].x, at[b].y - start_[b].y);
            if (b == 0 && fromStart > 0.003f) cueMoved_ = true;
            if (b > 0 && firstHit_ < 0 && fromStart > 0.003f && (on_ & (1u << b))) firstHit_ = b;
        }
        for (int b = 1; b < poolBalls; ++b)  // a ball that went straight down moved too
            if (firstHit_ < 0 && (on_ & (1u << b)) && !(on & (1u << b))) firstHit_ = b;
        last_ = at;
        on_ = on;
        if (moving) { stillSince_ = 0; return false; }
        if (!stillSince_) stillSince_ = now;
        if (!cueMoved_ && now - began_ < giveUpMs) return false;
        return now - stillSince_ >= stillMs;
    }
    /// The first object ball that moved: 1..15, or -1 (nothing was hit).
    int firstHit() const noexcept { return firstHit_; }
    bool cueMoved() const noexcept { return cueMoved_; }

  private:
    std::array<PoolBall, poolBalls> start_{}, last_{};
    std::uint32_t on_{};
    std::uint64_t began_{}, stillSince_{};
    int firstHit_{-1};
    bool cueMoved_{};
};

// ---- the prompt and the shooter's keys in game ---------------------------------------------------------------------

/// How near (metres, flat; and height) the player stands for the table's prompt (the server's join_radius_m is 4). A
/// pool hall door's inside point is 2 m from its table: the player arrives inside the prompt and one step back from the
/// table gets the door's "Leave" prompt (the same key: pool_host.inl).
inline constexpr float poolPromptRadius = 2.6f, poolPromptHeight = 2.5f;

/// The pool hall door's way in beside a table the player cannot reach (2026-12-16, ds_4: behind the hall's glass
/// in the building next door, the street door far below): "E  Enter Pool hall" within poolHallNearRadius of the table
/// the server says the player is near (flat) and poolHallNearHeight of its height, when the door shown is that table's
/// hall (poolHallOfTable) and the player did not come in through it (home_door.hpp Spec::near).
inline constexpr float poolHallNearRadius = 10.f, poolHallNearHeight = 3.f;
/// Whether a pool hall door whose inside point is (ix, iy, iz) is the hall of the table at (tx, ty, tz): its inside
/// point beside that table (the shipped doors put it 2 m away; ds_5's is 6.3 m from ds_4 in the same hall).
inline bool poolHallOfTable(double ix, double iy, double iz, double tx, double ty, double tz) {
    return std::hypot(ix - tx, iy - ty) <= 10.0 && std::fabs(iz - tz) <= 4.0;
}

/// The table prompt's text (`line`, after the key) and the countdown line (`countdown`, "" for none). Returns whether
/// the key joins (false: no prompt line, or a game is on there).
inline bool poolPromptText(const PoolNear &n, std::uint64_t now, char *line, std::size_t lineSize, char *countdown,
                           std::size_t countdownSize) noexcept {
    if (line && lineSize) line[0] = 0;
    if (countdown && countdownSize) countdown[0] = 0;
    if (!line || !countdown || lineSize < 8 || countdownSize < 8) return false;
    if (n.autoAt && n.autoWith[0]) {
        const std::uint64_t left = n.autoAt > now ? (n.autoAt - now + 999) / 1000 : 0;
        if (left) std::snprintf(countdown, countdownSize, "Pool with %.31s in %u s", n.autoWith, unsigned(left));
        else std::snprintf(countdown, countdownSize, "Pool with %.31s: starting", n.autoWith);
    }
    switch (n.state) {
    case PoolNear::free: std::snprintf(line, lineSize, "%s", n.autoAt ? "Pool: play now" : "Pool: play"); return true;
    case PoolNear::waiting:
        if (n.waiter[0]) std::snprintf(line, lineSize, "Pool: play %.31s", n.waiter);
        else std::snprintf(line, lineSize, "Pool: play");
        return true;
    case PoolNear::playing: std::snprintf(line, lineSize, "Pool: a game is on"); return false;
    default: return false;
    }
}

/// The power while the shoot key is held: up from 5 % to full in 1.6 s, back down, and again (let go to shoot).
inline float poolPowerMeter(std::uint64_t heldMs) noexcept {
    const float t = float(heldMs % 3200u) / 1600.f;
    const float p = t <= 1.f ? t : 2.f - t;
    return 0.05f + 0.95f * p;
}

/// The aim after `dtMs` of a turn key (dir -1 left, +1 right; fine: Shift), in the menu's range [-180, 180).
inline float poolAimStep(float aim, int dir, bool fine, std::uint64_t dtMs) noexcept {
    const float rate = fine ? 8.f : 70.f;  // degrees a second
    const float dt = float(dtMs > 100 ? 100 : dtMs) / 1000.f;  // a long frame turns no further than 0.1 s
    float a = std::fmod(aim + float(dir) * rate * dt + 180.f, 360.f);
    if (a < 0) a += 360.f;
    return a - 180.f;
}

// ---- the client's commands ------------------------------------------------------------------------------------------

/// The UI command the client sends for a request, or false when it is not one to send (unknown kind, a table model
/// that is not a pool table, numbers that are not finite).
inline bool poolCommand(const PoolRequest &r, char *out, std::size_t size) noexcept {
    if (!out || size < 64) return false;
    auto finite = [](float v) { return std::isfinite(v); };
    int n = 0;
    switch (r.kind) {
    case PoolRequest::join: {
        const char *model = poolTableModelId(r.model);
        if (!model || !finite(r.x) || !finite(r.y) || !finite(r.z) || !finite(r.heading)) return false;
        n = std::snprintf(out, size,
                          R"(ui {"id":4,"method":"online.pool.join","params":{"x":%.3f,"y":%.3f,"z":%.3f,"heading":%.2f,"model":"%s"}})",
                          r.x, r.y, r.z, r.heading, model);
        break;
    }
    case PoolRequest::leave: n = std::snprintf(out, size, R"(ui {"id":4,"method":"online.pool.leave"})"); break;
    case PoolRequest::get: n = std::snprintf(out, size, R"(ui {"id":4,"method":"online.pool.get"})"); break;
    case PoolRequest::decline: n = std::snprintf(out, size, R"(ui {"id":4,"method":"online.pool.decline"})"); break;
    case PoolRequest::strike:
        if (!finite(r.angle) || !finite(r.power) || !finite(r.spin) || !finite(r.ox) || !finite(r.oy) || !r.shot) return false;
        n = std::snprintf(out, size,
                          R"(ui {"id":4,"method":"online.pool.strike","params":{"serial":%u,"angle":%.3f,"power":%.4f,"spin":%.3f,"ox":%.3f,"oy":%.3f}})",
                          unsigned(r.shot), r.angle, r.power, r.spin, r.ox, r.oy);
        break;
    case PoolRequest::result:
    case PoolRequest::witness: {
        if (!r.shot) return false;
        const bool result = r.kind == PoolRequest::result;
        n = std::snprintf(out, size, R"(ui {"id":4,"method":"online.pool.%s","params":{"serial":%u,"pocketed":[)",
                          result ? "result" : "witness", unsigned(r.shot));
        bool first = true;
        for (int b = 0; b < poolBalls && n > 0 && std::size_t(n) < size; ++b)
            if (r.pocketed & (1u << b)) {
                n += std::snprintf(out + n, size - n, first ? "%d" : ",%d", b);
                first = false;
            }
        if (n <= 0 || std::size_t(n) >= size) return false;
        n += std::snprintf(out + n, size - n, "]");
        if (result) {
            if (r.firstHit >= -1 && r.firstHit <= 15 && r.firstHit != 0 && n > 0 && std::size_t(n) < size)
                n += std::snprintf(out + n, size - n, R"(,"first_hit":%d)", int(r.firstHit));
            if (n > 0 && std::size_t(n) < size) n += std::snprintf(out + n, size - n, R"(,"pos":[)");
            for (int b = 0; b < poolBalls && n > 0 && std::size_t(n) < size; ++b) {
                const PoolBall p = r.pos[b];
                if (!finite(p.x) || !finite(p.y)) return false;
                n += std::snprintf(out + n, size - n, b ? ",%.4f,%.4f" : "%.4f,%.4f", p.x, p.y);
            }
            if (n > 0 && std::size_t(n) < size) n += std::snprintf(out + n, size - n, "]");
        }
        if (n > 0 && std::size_t(n) < size) n += std::snprintf(out + n, size - n, "}}");
        break;
    }
    default: return false;
    }
    return n > 0 && std::size_t(n) < size;
}

}  // namespace sixm::larp
