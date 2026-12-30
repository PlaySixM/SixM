#pragma once
// SixM Online furniture (server resource online.furniture): the plain records between the network client, the game module
// (furniture_host.inl in sixm-larp-callback.asi) and the editor page (ui/furniture), and the editor's maths that every
// game does the same way. Data only: no handles, bounded text. Pure maths and text, tested headless
// (tests/furniture_tests.cpp).
//
//   server --online.furniture (parts)--> client --FurnitureLayout--> game module   (the room the player is in: its pieces)
//   game module --FurnitureRequest--> client --online.furniture.begin--> server    (H inside your own home: open the editor)
//   editor page --online.furniture.pointer--> client --FurnitureControl--> game     (the page has the input: cursor, look,
//                                                                                    camera keys, what is being placed)
//   game module --FurnitureStatus--> client --pointer's reply--> editor page        (preview ready, where it stands,
//                                                                                    the piece under the cursor)
//
// Adapted from IMZ Map Editor (MIT License, Copyright (c) 2026 IMZ; third_party/imz-map-editor/LICENSE), src/editor.cpp:
// the fly camera's look and move step (moveCam), the per-piece box test of the picking ray (ray), standing a model's
// bottom on the hit point (standAt), the floor-plane point (planePoint) and the angle snap (snapAngle, wrap180). Changed
// for SixM: the ray goes through the page's cursor instead of the screen centre, pieces turn about z only, the camera
// and every piece stay inside the home's interior zone, and nothing is read from the keyboard here (the page sends it).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <type_traits>
#include <utility>

namespace sixm::larp {

inline constexpr float furnitureDeg = 0.01745329252f;

struct FurniturePiece {
    std::uint32_t id{};       ///< the layout's piece number (server)
    std::uint32_t reserved{};
    std::uint64_t key{};      ///< the model key (murmur64 of the prop name)
    float x{}, y{}, z{};      ///< offset from the layout's base (the interior's inside point), metres
    float rz{};               ///< yaw, degrees
    float bottom{};           ///< the model's bottom below its origin (box min z), metres
    float pad{};
};

/// Client -> game module: the layout of the home the player is inside (online.furniture). Owned by the client; rewritten
/// at least every 250 ms while it relays (stamp).
struct FurnitureLayout {
    static constexpr auto channelName = L"FurnitureLayout";
    static constexpr std::uint32_t maxPieces = 128;
    enum Ack : std::uint32_t { idle = 0, sent = 1, done = 2, refused = 3, failed = 4 };
    std::uint32_t version{1}, pid{};
    std::uint64_t stamp{};        ///< client uptime (GetTickCount64) of the last write
    std::uint64_t connection{};   ///< the client's admission nonce: requests carry it
    std::uint64_t revision{};     ///< the server's layout revision
    std::uint64_t serial{};       ///< +1 each time a whole layout (all its parts) arrived
    std::uint32_t active{};       ///< inside a home: base and zone are valid
    std::uint32_t edit{};         ///< the local player owns this home (H opens the editor)
    char home[48]{};
    char owner[48]{};
    float baseX{}, baseY{}, baseZ{};
    float radius{}, below{}, above{};
    std::uint32_t count{};
    std::uint32_t reserved{};
    std::array<FurniturePiece, maxPieces> pieces{};
    std::uint32_t ackState{};     ///< Ack, for ackSerial
    std::uint32_t reserved2{};
    std::uint64_t ackSerial{};    ///< the FurnitureRequest this answers
    char ackText[96]{};
};

/// Game module -> client: one request at a time, a new serial for each (only "open the editor" for now).
struct FurnitureRequest {
    static constexpr auto channelName = L"FurnitureRequest";
    enum Kind : std::uint32_t { none = 0, open = 1 };
    std::uint32_t version{1}, pid{};
    std::uint64_t connection{}, serial{}, stamp{};
    std::uint32_t kind{};
    std::uint32_t reserved{};
};

/// Client (the editor page's input) -> game module. Owned by the client; rewritten at least every 250 ms while the page
/// is open. The game takes the editor camera only while it is fresh and open.
struct FurnitureControl {
    static constexpr auto channelName = L"FurnitureControl";
    enum Mode : std::uint32_t { browse = 0, placing = 1, dragging = 2 };
    enum Move : std::uint32_t { forward = 1, left = 2, back = 4, right = 8, down = 16, up = 32 };
    std::uint32_t version{1}, pid{};
    std::uint64_t stamp{};
    std::uint64_t serial{};       ///< +1 for each page call
    std::uint32_t open{};         ///< the editor page is open and sends its input
    std::uint32_t over{};         ///< the cursor is over the game (not over a bar or the shelf)
    float x{.5f}, y{.5f};         ///< the cursor, fractions of the window
    double lookX{}, lookY{};      ///< pixels moved with the right button held, summed since the page opened
    std::uint32_t move{};         ///< Move bits held now
    std::uint32_t fast{};
    std::uint32_t mode{};         ///< Mode
    std::uint32_t selected{};     ///< the selected piece (0 none)
    std::uint64_t model{};        ///< place: the model to preview
    float rz{};                   ///< place: the preview's yaw, degrees
    float bottom{};               ///< place: the model's bottom below its origin
    std::uint32_t drag{};         ///< drag: the piece being moved
    float lift{};                 ///< drag or place: height added, metres
};

/// Game module -> client, rewritten every frame while the editor is on (the page reads it with each pointer call).
struct FurnitureStatus {
    static constexpr auto channelName = L"FurnitureStatus";
    enum Preview : std::uint32_t { none = 0, loading = 1, ready = 2, failed = 3 };
    std::uint32_t version{1}, pid{};
    std::uint64_t stamp{};
    std::uint64_t handled{};      ///< FurnitureControl::serial seen last
    std::uint32_t camera{};       ///< the editor camera is on
    std::uint32_t preview{};      ///< Preview
    std::uint32_t hit{};          ///< the cursor's ray hit something in the room
    std::uint32_t valid{};        ///< the preview (or dragged piece) may stand where it is
    float x{}, y{}, z{};          ///< where it stands (world)
    std::uint32_t hover{};        ///< the piece under the cursor (0 none)
    std::uint32_t count{};        ///< pieces standing in the room
    char why[48]{};               ///< why it may not stand there
};
static_assert(std::is_trivially_copyable_v<FurnitureLayout> && std::is_trivially_copyable_v<FurnitureRequest> &&
              std::is_trivially_copyable_v<FurnitureControl> && std::is_trivially_copyable_v<FurnitureStatus>);

inline constexpr std::uint64_t furnitureLeaseMs = 1500;
inline bool furnitureFresh(std::uint64_t stamp, std::uint64_t now, std::uint64_t lease = furnitureLeaseMs) noexcept {
    return stamp && stamp <= now && now - stamp <= lease;
}

/// The command a FurnitureRequest becomes (a UI call on the player's own connection). False when it is not valid.
inline bool furnitureCommand(const FurnitureRequest &r, char *out, std::size_t size) noexcept {
    if (!out || size < 64 || r.kind != FurnitureRequest::open) return false;
    const int n = std::snprintf(out, size, R"(ui {"id":4,"method":"online.furniture.begin","params":{}})");
    return n > 0 && std::size_t(n) < size;
}

// ---- the editor's maths ------------------------------------------------------------------------------------------------

struct FVec {
    float x{}, y{}, z{};
};
inline FVec operator+(FVec a, FVec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline FVec operator-(FVec a, FVec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline FVec operator*(FVec a, float k) { return {a.x * k, a.y * k, a.z * k}; }
inline float dot(FVec a, FVec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline FVec cross(FVec a, FVec b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(FVec a) { return std::sqrt(dot(a, a)); }
inline FVec unit(FVec a) {
    const float l = length(a);
    return l > 1e-6f ? a * (1.f / l) : FVec{0, 1, 0};
}

/// Degrees into [-180, 180) (IMZ wrap180).
inline float wrap180(float a) {
    if (!std::isfinite(a)) return 0.f;
    a = std::fmod(a + 180.f, 360.f);
    if (a < 0) a += 360.f;
    return a - 180.f;
}
/// The nearest multiple of `step` degrees (IMZ snapAngle); step 0 leaves it.
inline float snapAngle(float a, float step) { return step > 0 ? std::round(a / step) * step : a; }

/// The game's camera axes for yaw and pitch in degrees (IMZ camFwd / camRight): yaw 0 looks along +y, yaw 90 along -x.
inline FVec camForward(float yawDeg, float pitchDeg) {
    const float y = yawDeg * furnitureDeg, p = pitchDeg * furnitureDeg;
    return {-std::sin(y) * std::cos(p), std::cos(y) * std::cos(p), std::sin(p)};
}
inline FVec camRight(float yawDeg) { return {std::cos(yawDeg * furnitureDeg), std::sin(yawDeg * furnitureDeg), 0.f}; }

/// The ray through a point of the window: sx, sy fractions (0,0 top left), fovDeg the camera's vertical field of view,
/// aspect width / height. The direction is a unit vector.
inline FVec cursorRay(float yawDeg, float pitchDeg, float fovDeg, float aspect, float sx, float sy) {
    const FVec f = camForward(yawDeg, pitchDeg), r = camRight(yawDeg), u = unit(cross(r, f));
    const float tv = std::tan(std::clamp(fovDeg, 5.f, 150.f) * furnitureDeg * 0.5f);
    const float th = tv * std::clamp(aspect, 0.2f, 5.f);
    const float nx = std::clamp(sx, 0.f, 1.f) * 2.f - 1.f, ny = 1.f - std::clamp(sy, 0.f, 1.f) * 2.f;
    return unit(f + r * (nx * th) + u * (ny * tv));
}

/// Where the ray meets the horizontal plane at height z (IMZ planePoint), within `reach` metres ahead.
inline bool planePoint(FVec from, FVec dir, float z, FVec &out, float reach = 60.f) {
    if (std::fabs(dir.z) < 1e-4f) return false;
    const float t = (z - from.z) / dir.z;
    if (t < 0.f || t > reach) return false;
    out = {from.x + dir.x * t, from.y + dir.y * t, z};
    return true;
}

/// A model's origin standing on a surface point: its bottom (box min z, below the origin when negative) on the point
/// (IMZ standAt), raised by `lift`.
inline FVec standAt(FVec hit, float bottom, float lift = 0.f) { return {hit.x, hit.y, hit.z - bottom + lift}; }

/// A model's box in its own axes (GET_MODEL_DIMENSIONS min and max).
struct FBox {
    FVec lo{-.5f, -.5f, 0.f}, hi{.5f, .5f, 1.f};
};
/// The distance along the ray to a piece's box (IMZ ray: the slab test in the entity's axes, 5 cm of slack), turned
/// rzDeg about z at `origin`; negative when the ray misses it within maxT.
inline float rayBox(FVec from, FVec dir, FVec origin, float rzDeg, const FBox &box, float maxT) {
    const float a = rzDeg * furnitureDeg;
    // The entity's axes: x right, y forward, z up (heading convention: forward = (-sin, cos)).
    const FVec ax[3] = {{std::cos(a), std::sin(a), 0.f}, {-std::sin(a), std::cos(a), 0.f}, {0.f, 0.f, 1.f}};
    const float lo[3] = {box.lo.x - .05f, box.lo.y - .05f, box.lo.z - .05f}, hi[3] = {box.hi.x + .05f, box.hi.y + .05f, box.hi.z + .05f};
    float t0 = 0.f, t1 = maxT;
    const FVec o = from - origin;
    for (int k = 0; k < 3; ++k) {
        const float p = dot(o, ax[k]), d = dot(dir, ax[k]);
        if (std::fabs(d) < 1e-6f) {
            if (p < lo[k] || p > hi[k]) return -1.f;
            continue;
        }
        float ta = (lo[k] - p) / d, tb = (hi[k] - p) / d;
        if (ta > tb) std::swap(ta, tb);
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
        if (t0 > t1) return -1.f;
    }
    return t0;
}

/// The home's interior zone (online.homes zone_radius_m, zone_below_m, zone_above_m) around its inside point.
struct FZone {
    FVec base{};
    float radius{30}, below{4}, above{16};
};
/// Whether a piece's origin may stand at `p`: within the zone's radius less `margin` and between its floor and ceiling
/// (the server checks the same: online.furniture offset()).
inline bool insideZone(const FZone &z, FVec p, float margin = .5f) {
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
    const float dx = p.x - z.base.x, dy = p.y - z.base.y, dz = p.z - z.base.z;
    return std::sqrt(dx * dx + dy * dy) <= z.radius - margin && dz >= -z.below && dz <= z.above - margin;
}
/// The editor camera kept inside the zone: horizontally within its radius, between its floor and ceiling.
inline FVec clampToZone(const FZone &z, FVec p) {
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return z.base + FVec{0, 0, 1.6f};
    FVec d = p - z.base;
    const float flat = std::sqrt(d.x * d.x + d.y * d.y), r = std::max(1.f, z.radius - .5f);
    if (flat > r) { d.x *= r / flat; d.y *= r / flat; }
    d.z = std::clamp(d.z, -z.below + .3f, std::max(-z.below + .3f, z.above - .3f));
    return z.base + d;
}

/// The fly camera (IMZ moveCam): yaw and pitch turn with the mouse (degrees per pixel), the keys move it along its own
/// axes (metres a second, `fast` four times), then it stays inside the zone.
struct FlyCam {
    FVec at{};
    float yaw{}, pitch{};
    void look(float dx, float dy, float degPerPixel = .12f) {
        if (!std::isfinite(dx) || !std::isfinite(dy)) return;
        yaw = wrap180(yaw - dx * degPerPixel);
        pitch = std::clamp(pitch - dy * degPerPixel, -89.f, 89.f);
    }
    void step(std::uint32_t keys, bool fast, float dt, const FZone &zone, float speed = 3.f) {
        dt = std::clamp(dt, 0.f, .1f);
        float fwd = 0, side = 0, up = 0;
        if (keys & FurnitureControl::forward) fwd += 1;
        if (keys & FurnitureControl::back) fwd -= 1;
        if (keys & FurnitureControl::right) side += 1;
        if (keys & FurnitureControl::left) side -= 1;
        if (keys & FurnitureControl::up) up += 1;
        if (keys & FurnitureControl::down) up -= 1;
        const float v = speed * (fast ? 4.f : 1.f) * dt;
        // Walking keys stay level (a room, not the sky): forward is the camera's heading on the floor plane.
        const FVec f = unit(FVec{camForward(yaw, 0).x, camForward(yaw, 0).y, 0}), r = camRight(yaw);
        at = clampToZone(zone, at + (f * fwd + r * side) * v + FVec{0, 0, up * v});
    }
};

// The third-person and idle cameras can be several metres behind the player,
// pointing back at the front door. Start above the player looking into the room.
inline FlyCam roomView(const FZone &zone, FVec player, float headingRad) {
    const float yaw = std::isfinite(headingRad) ? wrap180(headingRad / furnitureDeg) : 0.f;
    if (!insideZone(zone, player, 0.f)) player = zone.base;
    return {clampToZone(zone, player + FVec{0, 0, .98f}), yaw, -21.f};
}

/// What the game must do to show a layout, given what stands now: delete pieces gone from it (or whose model changed),
/// create new ones, move those whose place or yaw changed. Indices into `want` (create, move) and ids (remove).
struct FurniturePlan {
    std::array<std::uint32_t, FurnitureLayout::maxPieces> remove{}, create{}, move{};
    std::uint32_t removeCount{}, createCount{}, moveCount{};
};
template <class Standing>  // Standing: a range of {id, key, x, y, z, rz}
inline FurniturePlan furniturePlan(const Standing &now, std::size_t nowCount, const FurniturePiece *want, std::uint32_t wantCount) {
    FurniturePlan p;
    auto same = [](float a, float b, float eps) { return std::fabs(a - b) <= eps; };
    for (std::size_t i = 0; i < nowCount; ++i) {
        const auto &s = now[i];
        bool keep = false;
        for (std::uint32_t j = 0; j < wantCount; ++j)
            if (want[j].id == s.id && want[j].key == s.key) { keep = true; break; }
        if (!keep && p.removeCount < p.remove.size()) p.remove[p.removeCount++] = s.id;
    }
    for (std::uint32_t j = 0; j < wantCount; ++j) {
        const auto &w = want[j];
        std::size_t at = nowCount;
        for (std::size_t i = 0; i < nowCount; ++i)
            if (now[i].id == w.id && now[i].key == w.key) { at = i; break; }
        if (at == nowCount) {
            if (p.createCount < p.create.size()) p.create[p.createCount++] = j;
        } else {
            const auto &s = now[at];
            if (!same(s.x, w.x, .005f) || !same(s.y, w.y, .005f) || !same(s.z, w.z, .005f) || !same(wrap180(s.rz - w.rz), 0.f, .05f))
                if (p.moveCount < p.move.size()) p.move[p.moveCount++] = j;
        }
    }
    return p;
}

}  // namespace sixm::larp
