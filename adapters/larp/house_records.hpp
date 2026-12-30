#pragma once
// SixM Builder (server resource online.builder): the plain records between the network client, the game module (house_host.inl in
// sixm-larp-callback.asi) and the builder page (ui/builder), and the maths both sides do alike. Data only: no handles, bounded text.
// Pure maths and text, tested headless (tests/house_relay_tests.cpp).
//
//   server --online.builder.houses/lock/door/gone/edit--> client --HouseIndex--> game module   (which houses are near, their doors,
//                                                                                               the lot being built on)
//   game module --HouseRequest--> client                 (the text of a house it does not have yet; E at a door)
//   client --HouseText--> game module                    (that one text; a document is up to 12 KB, so one at a time)
//   client --online.builder.door--> server               (E at a door, on this client's own connection)
//   builder page --online.builder.pointer--> client --HouseControl--> game module   (cursor, look, keys, the drawing, the ghost)
//   game module --HouseView--> client --pointer's reply--> builder page             (the camera, the floor, the blocked cells)
//
// The client works out where the cursor is from the game's camera (HouseView) and the call's own cursor, so an answer always belongs to
// the call it answers, not to the game's last frame.
#include "furniture_records.hpp"
#include "../../shared/house_kit.hpp"
#include <optional>
#include <string_view>
#include <vector>

namespace sixm::larp {

inline constexpr std::size_t houseTextMax = house::kMaxText;
struct HouseDoorAt {
    std::int8_t level{}, x{}, y{}, v{}; ///< the door's edge: v 1 towards +y
    friend bool operator==(const HouseDoorAt &, const HouseDoorAt &) = default;
};
struct HouseLot {
    static constexpr std::uint32_t maxOpen = 40;
    char lot[40]{};
    std::uint64_t rev{};
    float x{}, y{}, z{}, h{};     ///< the lot's front left corner; h: degrees clockwise from north (+y)
    float floor{}, cell{};        ///< world z of the ground floor's top; metres
    std::int32_t w{}, d{};        ///< cells
    std::uint32_t locked{};       ///< the outside doors are not for everyone
    std::uint32_t may{};          ///< this player opens them
    std::uint32_t openCount{};
    std::array<HouseDoorAt, maxOpen> open{};
};
/// Client -> game module: the houses near the player. Rewritten at least every 250 ms while the client relays (stamp).
struct HouseIndex {
    static constexpr auto channelName = L"HouseIndex";
    static constexpr std::uint32_t maxLots = 32;
    enum Ack : std::uint32_t { idle = 0, sent = 1, done = 2, refused = 3, failed = 4 };
    std::uint32_t version{1}, pid{};
    std::uint64_t stamp{};
    std::uint64_t connection{};   ///< the client's admission nonce: requests carry it
    std::uint32_t count{};
    std::uint32_t building{};     ///< build mode: `edit` is valid
    std::array<HouseLot, maxLots> lots{};
    HouseLot edit{};              ///< the lot being built on (its floor NaN: never built)
    char editLabel[64]{};
    std::uint32_t ackState{};     ///< Ack, for ackSerial
    std::uint32_t reserved{};
    std::uint64_t ackSerial{};    ///< the door request this answers
    char ackText[96]{};
};
/// Client -> game module: the text of one house, the one HouseRequest asks for.
struct HouseText {
    static constexpr auto channelName = L"HouseText";
    std::uint32_t version{1}, pid{};
    std::uint64_t connection{};
    char lot[40]{};
    std::uint64_t rev{};
    std::uint32_t bytes{};
    std::uint32_t reserved{};
    char text[houseTextMax]{};
};
/// Game module -> client.
struct HouseRequest {
    static constexpr auto channelName = L"HouseRequest";
    std::uint32_t version{1}, pid{};
    std::uint64_t connection{};
    char wantLot[40]{};           ///< the text wanted now ("" none)
    std::uint64_t wantRev{};
    std::uint64_t serial{};       ///< a door request: a new number for each
    std::uint64_t stamp{};
    char lot[40]{};
    HouseDoorAt door{};
    std::uint32_t open{};
};

/// What the page is drawing now, before it is in the document.
struct HouseGhostItem {
    std::uint32_t what{};                  ///< house::Item
    float x{}, y{}, rz{};                  ///< cells; degrees clockwise
};
struct HouseGhost {
    static constexpr std::uint32_t maxMarks = 256, maxItems = 32;
    enum Kind : std::uint32_t { none, room, wall, erase, porch, stairs, opening, closet, cells, plan, item };
    std::uint32_t kind{}, ok{};
    std::int32_t x1{}, y1{}, x2{}, y2{};   ///< room, wall, erase: vertices; porch: x, y, w, h; stairs: x, y, dir, len
    HouseDoorAt edge{};                    ///< opening, closet
    std::uint32_t what{};                  ///< opening: house::Opening
    std::uint32_t gone{};                  ///< opening: a click takes it out
    std::int32_t side{};                   ///< opening: flip; closet: side
    std::uint32_t edgeCount{}, cellCount{}, itemCount{};
    std::array<HouseDoorAt, maxMarks> edges{};              ///< erase; opening: a row of windows, or its one edge
    std::array<std::array<std::int8_t, 2>, maxMarks> marks{}; ///< cells, erase
    std::array<HouseGhostItem, maxItems> items{};           ///< item, erase
};
/// Client (the page's input) -> game module, rewritten at least every 250 ms while the page is open.
struct HouseControl {
    static constexpr auto channelName = L"HouseControl";
    static constexpr std::uint32_t maxLit = 512;
    std::uint32_t version{1}, pid{};
    std::uint64_t stamp{};
    std::uint64_t serial{};       ///< +1 for each page call
    std::uint32_t open{};         ///< the page is open and talking
    std::uint32_t over{};         ///< the cursor is over the world
    float x{.5f}, y{.5f};         ///< the cursor, fractions of the window
    double lookX{}, lookY{}, wheel{}; ///< summed since the page opened
    std::uint32_t move{}, fast{}; ///< FurnitureControl::Move bits
    std::uint32_t level{}, plan{}, roof{}; ///< the floor worked on; seen from above; with its roof
    std::uint32_t litCount{};
    std::array<std::array<std::int8_t, 3>, maxLit> lit{};   ///< level, x, y
    HouseGhost ghost{};
    std::uint64_t textRev{};      ///< +1 when the drawing below changed
    std::uint32_t bytes{}, ghostBytes{};
    char text[houseTextMax]{};    ///< the drawing (canonical text)
    char ghostText[houseTextMax]{}; ///< ghost plan: the drawing being placed
};
/// Game module -> client, rewritten every frame of build mode.
struct HouseView {
    static constexpr auto channelName = L"HouseView";
    std::uint32_t version{1}, pid{};
    std::uint64_t stamp{};
    std::uint64_t handled{};      ///< HouseControl::serial seen last
    char lot[40]{};
    std::uint32_t camera{};       ///< the build camera is on
    std::uint32_t ready{};        ///< the ground was measured: floor and blocked are final
    float cx{}, cy{}, cz{}, yaw{}, pitch{}, fov{60}, aspect{16.f / 9}; ///< the camera, degrees
    float x{}, y{}, h{}, cell{}, floor{};
    std::uint32_t blockedRev{}, pieces{}, standing{};
    std::uint64_t blocked[4]{};   ///< bit y * 16 + x: nothing can be built on this cell
};
static_assert(std::is_trivially_copyable_v<HouseIndex> && std::is_trivially_copyable_v<HouseText> && std::is_trivially_copyable_v<HouseRequest> &&
              std::is_trivially_copyable_v<HouseControl> && std::is_trivially_copyable_v<HouseView>);

/// A lot's id as the server allows it (^[a-z0-9-]+$): it goes back in a command.
inline bool houseLotId(std::string_view s) noexcept {
    return !s.empty() && s.size() <= 32 && std::all_of(s.begin(), s.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}
/// The command an E at a door becomes (a UI call on the player's own connection). False when it is not valid.
inline bool houseDoorCommand(const HouseRequest &r, char *out, std::size_t size) noexcept {
    const std::string_view lot(r.lot, strnlen(r.lot, sizeof r.lot));
    if (!out || size < 64 || !houseLotId(lot) || r.door.level < 0 || r.door.level > 1) return false;
    const int n = std::snprintf(out, size, R"(ui {"id":4,"method":"online.builder.door","params":{"lot":"%.*s","level":%d,"x":%d,"y":%d,"d":"%s","open":%s}})",
                                int(lot.size()), lot.data(), r.door.level, r.door.x, r.door.y, r.door.v ? "v" : "h", r.open ? "true" : "false");
    return n > 0 && std::size_t(n) < size;
}

// ---- where things are ------------------------------------------------------------------------------------------------------------------

/// A lot in the world: its corner, its heading (clockwise degrees) and the height its house stands at.
struct HousePlace {
    float x{}, y{}, h{}, floor{};
    float c = 1, s = 0;
    HousePlace() = default;
    HousePlace(float bx, float by, float heading, float f)
        : x(bx), y(by), h(heading), floor(f), c(std::cos(heading * furnitureDeg)), s(std::sin(heading * furnitureDeg)) {}
    /// The house's own metres (house_kit.hpp) <-> the world.
    FVec world(FVec p) const { return {x + p.x * c + p.y * s, y - p.x * s + p.y * c, floor + p.z}; }
    FVec local(FVec w) const {
        const float dx = w.x - x, dy = w.y - y;
        return {dx * c - dy * s, dx * s + dy * c, w.z - floor};
    }
    FVec turn(FVec d) const { return {d.x * c + d.y * s, -d.x * s + d.y * c, d.z}; }
    FVec unturn(FVec d) const { return {d.x * c - d.y * s, d.x * s + d.y * c, d.z}; }
    float yaw(float local) const { return local - h * furnitureDeg; } ///< radians, the game's way round
};

/// The build camera as both sides know it: rays out of it (cursorRay) and points into its picture.
struct HouseEye {
    FVec at{};
    float yaw{}, pitch{}, fov{60}, aspect{16.f / 9};
    FVec ray(float sx, float sy) const { return cursorRay(yaw, pitch, fov, aspect, sx, sy); }
    /// Window fractions of a point; false behind the camera (closer than 0.2 m ahead).
    bool project(FVec p, float &sx, float &sy) const {
        const FVec f = camForward(yaw, pitch), r = camRight(yaw), u = unit(cross(r, f)), d = p - at;
        const float ahead = dot(d, f);
        if (!(ahead > .2f)) return false;
        const float tv = std::tan(std::clamp(fov, 5.f, 150.f) * furnitureDeg * .5f), th = tv * std::clamp(aspect, .2f, 5.f);
        sx = .5f + dot(d, r) / ahead / th * .5f;
        sy = .5f - dot(d, u) / ahead / tv * .5f;
        return std::isfinite(sx) && std::isfinite(sy);
    }
};

/// The cursor on a level's floor, in cells from the lot's corner; false when it points past it.
inline bool houseCursor(const HouseEye &eye, const HousePlace &place, float cell, int level, float sx, float sy, float &x, float &y) {
    FVec hit;
    if (!(cell > 0) || !planePoint(eye.at, eye.ray(sx, sy), place.floor + house::kStorey * float(level), hit, 250.f)) return false;
    const FVec l = place.local(hit);
    x = l.x / cell, y = l.y / cell;
    return std::isfinite(x) && std::isfinite(y) && std::fabs(x) < 200 && std::fabs(y) < 200;
}
/// The wall under the cursor: the nearest wall edge of the level the ray goes through, and the side it is seen from. From above (`flat`)
/// walls have no face: the edge within 0.3 cells of the cursor's place on the floor.
struct HouseWallHit {
    house::Edge at;
    int side{};
};
inline std::optional<HouseWallHit> houseWall(const HouseEye &eye, const HousePlace &place, float cell, int level, const house::Level &walls, float sx,
                                             float sy, bool flat) {
    std::optional<HouseWallHit> best;
    if (flat) {
        float x{}, y{}, closest = .3f;
        if (!houseCursor(eye, place, cell, level, sx, sy, x, y)) return best;
        for (const auto &e : walls.edges) {
            const float along = e.v ? y - e.y : x - e.x, off = e.v ? x - e.x : y - e.y;
            if (along < 0 || along > 1 || std::fabs(off) >= closest) continue;
            closest = std::fabs(off);
            best = HouseWallHit{e, off >= 0 ? 1 : 0};
        }
        return best;
    }
    const FVec from = place.local(eye.at), dir = place.unturn(eye.ray(sx, sy));
    const float z0 = house::kStorey * float(level);
    float closest = 250.f;
    for (const auto &e : walls.edges) {
        const float o = e.v ? from.x : from.y, d = e.v ? dir.x : dir.y, p = float(e.v ? e.x : e.y) * cell;
        if (std::fabs(d) < 1e-5f) continue;
        const float t = (p - o) / d;
        if (t <= 0 || t >= closest) continue;
        const float along = (e.v ? from.y + dir.y * t : from.x + dir.x * t) / cell - float(e.v ? e.y : e.x), z = from.z + dir.z * t - z0;
        if (along < 0 || along > 1 || z < 0 || z > house::kClear) continue;
        closest = t;
        best = HouseWallHit{e, d > 0 ? 0 : 1};
    }
    return best;
}

// ---- drawing on the overlay: it has upright rectangles only, so a line is a row of runs ---------------------------------------------------

/// A line `thick` pixels wide as rectangles in pixels, rect(x, y, w, h), at most `most`; cut to the window first. Returns how many.
template <class Rect> int houseLine(float x0, float y0, float x1, float y1, float width, float height, float thick, int most, Rect rect) {
    if (!std::isfinite(x0 + y0 + x1 + y1) || !(width > 0) || !(height > 0)) return 0;
    float t0 = 0, t1 = 1; // Liang-Barsky
    const float dx = x1 - x0, dy = y1 - y0;
    const float p[4] = {-dx, dx, -dy, dy}, q[4] = {x0, width - x0, y0, height - y0};
    for (int i = 0; i < 4; ++i) {
        if (p[i] == 0) {
            if (q[i] < 0) return 0;
        } else if (const float r = q[i] / p[i]; p[i] < 0) t0 = std::max(t0, r);
        else t1 = std::min(t1, r);
    }
    if (t0 >= t1) return 0;
    x1 = x0 + dx * t1, y1 = y0 + dy * t1, x0 += dx * t0, y0 += dy * t0;
    const bool flat = std::fabs(dx) >= std::fabs(dy);
    if (flat ? x1 < x0 : y1 < y0) std::swap(x0, x1), std::swap(y0, y1);
    const float rise = std::fabs(flat ? y1 - y0 : x1 - x0);
    const int n = std::clamp(int(std::ceil(rise / thick)), 1, std::max(1, most));
    for (int i = 0; i < n; ++i) {
        const float a = float(i) / float(n), b = float(i + 1) / float(n), m = (a + b) / 2;
        if (flat) rect(x0 + (x1 - x0) * a, y0 + (y1 - y0) * m - thick / 2, (x1 - x0) * (b - a), thick);
        else rect(x0 + (x1 - x0) * m - thick / 2, y0 + (y1 - y0) * a, thick, (y1 - y0) * (b - a));
    }
    return n;
}
/// A filled four-cornered shape (its corners in order, in pixels) as rows `row` pixels high, at most `most`.
template <class Rect> int houseFill(const float (&x)[4], const float (&y)[4], float width, float height, float row, int most, Rect rect) {
    float top = 1e9f, bottom = -1e9f;
    for (int i = 0; i < 4; ++i) {
        if (!std::isfinite(x[i] + y[i])) return 0;
        top = std::min(top, y[i]), bottom = std::max(bottom, y[i]);
    }
    top = std::max(top, 0.f), bottom = std::min(bottom, height);
    if (top >= bottom) return 0;
    const int rows = std::clamp(int(std::ceil((bottom - top) / row)), 1, std::max(1, most));
    const float step = (bottom - top) / float(rows);
    int n = 0;
    for (int r = 0; r < rows; ++r) {
        const float at = top + step * (float(r) + .5f);
        float left = 1e9f, right = -1e9f;
        for (int i = 0; i < 4; ++i) {
            const int j = (i + 1) % 4;
            if ((y[i] <= at) == (y[j] <= at)) continue;
            const float cut = x[i] + (x[j] - x[i]) * (at - y[i]) / (y[j] - y[i]);
            left = std::min(left, cut), right = std::max(right, cut);
        }
        left = std::max(left, 0.f), right = std::min(right, width);
        if (left < right) rect(left, top + step * float(r), right - left, step), ++n;
    }
    return n;
}

// ---- the ground --------------------------------------------------------------------------------------------------------------------------

/// The ground of a lot, measured a few points a frame: five points a cell (the middle and near each corner). A cell is blocked when one of
/// them has no ground, or it lies too far from the lot's usual height (a slope, a building, a tree, a road cutting).
struct HouseGround {
    static constexpr float kStep = .75f;
    static constexpr int kPoints = 5;
    int w{}, d{}, next{};
    std::vector<float> z; ///< NaN: nothing there
    void begin(int cellsW, int cellsD) {
        w = std::clamp(cellsW, 0, 16), d = std::clamp(cellsD, 0, 16), next = 0;
        z.assign(std::size_t(w) * std::size_t(d) * kPoints, NAN);
    }
    int size() const { return int(z.size()); }
    bool done() const { return next >= size(); }
    /// The next point to measure, in cells from the corner.
    void point(int i, float &x, float &y) const {
        static constexpr float at[kPoints][2] = {{.5f, .5f}, {.12f, .12f}, {.88f, .12f}, {.12f, .88f}, {.88f, .88f}};
        const int cell = i / kPoints;
        x = float(cell % w) + at[i % kPoints][0], y = float(cell / w) + at[i % kPoints][1];
    }
    void put(float height) {
        if (!done()) z[std::size_t(next++)] = height;
    }
    /// The blocked cells (bit y * 16 + x) and the highest ground of the others; `usual` when all are blocked.
    float judge(std::uint64_t (&blocked)[4], float usual) const {
        std::vector<float> all;
        for (const float v : z)
            if (std::isfinite(v)) all.push_back(v);
        for (auto &b : blocked) b = 0;
        if (!all.empty()) {
            std::nth_element(all.begin(), all.begin() + std::ptrdiff_t(all.size() / 2), all.end());
            usual = all[all.size() / 2];
        }
        float top = -1e9f;
        for (int c = 0; c < w * d; ++c) {
            bool bad = false;
            float high = -1e9f;
            for (int k = 0; k < kPoints; ++k) {
                const float v = z[std::size_t(c * kPoints + k)];
                bad = bad || !std::isfinite(v) || std::fabs(v - usual) > kStep;
                if (std::isfinite(v)) high = std::max(high, v);
            }
            const int bit = c / w * 16 + c % w;
            if (bad) blocked[bit / 64] |= 1ull << (bit % 64);
            else top = std::max(top, high);
        }
        return top > -1e8f ? top : usual;
    }
};

// ---- from one drawing to the next ------------------------------------------------------------------------------------------------------------

/// Which pieces of the house that stands can stay when it becomes `next`: for each piece of `next`, the standing piece it takes over, or -1.
/// A piece is the same when its model and its place are; everything left over goes.
inline std::vector<int> houseKeep(const std::vector<house::Piece> &now, const std::vector<house::Piece> &next) {
    const auto key = [](const house::Piece &p) {
        const auto mm = [](float v) { return std::int64_t(std::llround(double(v) * 500)); };
        return std::array<std::int64_t, 8>{p.row, mm(p.at.x), mm(p.at.y), mm(p.at.z), mm(p.pitch), mm(p.roll), mm(p.yaw), p.solid};
    };
    std::vector<std::pair<std::array<std::int64_t, 8>, int>> have;
    have.reserve(now.size());
    for (std::size_t i = 0; i < now.size(); ++i) have.emplace_back(key(now[i]), int(i));
    std::sort(have.begin(), have.end());
    std::vector<bool> taken(have.size());
    std::vector<int> out(next.size(), -1);
    for (std::size_t i = 0; i < next.size(); ++i) {
        const auto k = key(next[i]);
        for (auto it = std::lower_bound(have.begin(), have.end(), std::pair{k, -1}); it != have.end() && it->first == k; ++it) {
            const auto at = std::size_t(it - have.begin());
            if (taken[at]) continue;
            taken[at] = true;
            out[i] = it->second;
            break;
        }
    }
    return out;
}

/// Where somebody goes who stands in a house's way when it becomes solid (metres of the house, feet): up onto the floor and to the middle of
/// their cell. Nothing when they are not in its way: outside, or already standing free on one of its floors.
inline std::optional<FVec> houseStandClear(const std::vector<house::Level> &levels, const std::vector<house::Cell> &stairCells, FVec feet, float ground) {
    const int cx = int(std::floor(feet.x / house::kCell)), cy = int(std::floor(feet.y / house::kCell));
    if (levels.empty() || !std::isfinite(feet.x + feet.y + feet.z) || std::fabs(feet.x) > 200 || std::fabs(feet.y) > 200) return std::nullopt;
    const float height = float(levels.size()) * house::kStorey;
    if (feet.z < -ground - 2.f || feet.z > height + .3f) return std::nullopt;
    const float fx = feet.x / house::kCell - float(cx), fy = feet.y / house::kCell - float(cy);
    const auto middle = [&](int x, int y, float z) { return FVec{(float(x) + .5f) * house::kCell, (float(y) + .5f) * house::kCell, z}; };
    for (int n = int(levels.size()) - 1; n >= 0; --n) {
        const auto &l = levels[std::size_t(n)];
        const float floor = house::kStorey * float(n);
        if (n && feet.z < floor - .6f) continue;
        const bool in = l.room.at(cx, cy) >= 0 || (n == 0 && l.porch.at(cx, cy));
        if (!in) {
            // Beside a wall from the outside: a step away from it.
            for (int dir = 0; dir < 4; ++dir) {
                const float gap = dir == 0 ? 1 - fx : dir == 1 ? 1 - fy : dir == 2 ? fx : fy;
                if (gap * house::kCell < .6f && l.has(house::between(cx, cy, dir)) && n == 0) return middle(cx, cy, feet.z);
            }
            continue;
        }
        const bool stairs = std::any_of(stairCells.begin(), stairCells.end(), [&](const house::Cell &c) { return c.x == cx && c.y == cy; });
        const bool wall = fx < .2f || fx > .8f || fy < .2f || fy > .8f;
        if (!stairs && !wall && std::fabs(feet.z - floor) < .1f) return std::nullopt;
        if (!stairs) return middle(cx, cy, floor + .05f);
        // On the stairs' place: the nearest cell of the same room that is free of them.
        const int room = l.room.at(cx, cy);
        std::optional<FVec> best;
        float closest = 1e9f;
        for (const auto &c : room >= 0 ? l.rooms[std::size_t(room)].cells : std::vector<house::Cell>{}) {
            if (std::any_of(stairCells.begin(), stairCells.end(), [&](const house::Cell &s) { return s == c; })) continue;
            const FVec m = middle(c.x, c.y, floor + .05f);
            const float d = std::hypot(m.x - feet.x, m.y - feet.y);
            if (d < closest) closest = d, best = m;
        }
        return best;
    }
    return std::nullopt;
}

} // namespace sixm::larp
