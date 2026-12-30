#pragma once
// SixM Arcade: the body of an AI player (docs/developers/ARENA.md, "AI players"): how it stands, walks, jumps, falls, is
// carried, thrown and drives on a stage. Pure: the time is handed in, everything is in the stage's frame
// (tests/arena_ai_tests.cpp). Who thinks for it is the resource's business; server/arena_ai.hpp has the players.
#include "shared/arena_stage.hpp"
#include <queue>
#include <utility>

namespace sixm::arena::ai {

inline constexpr float gravity = 9.8f, bodyRoom = .35f, bodyTall = 1.75f;
inline constexpr float stepUp = .45f;                    ///< walked over; higher needs a jump
inline constexpr float climbM = 1.05f, gapM = 3.6f;      ///< the most a jump gets up and across
inline constexpr float dropM = 1.5f;                     ///< down by itself only this far, unless the goal is down there
inline constexpr float walkAccel = 14.f, airAccel = 2.f, slideAccel = 14.f;
inline constexpr float runMps = 6.3f, aimMps = 3.2f, turnRate = 540.f;
inline constexpr float knockFrom = 2.2f;                 ///< a piece slower than this only pushes
inline constexpr float carWide = 1.f, carLong = 2.35f, carHighM = .55f;
inline constexpr float carMps = 34.f, carAccel = 9.f, carBrake = 14.f, carGrip = 13.f;

inline float flat(V3 v) { return std::hypot(v.x, v.y); }
inline float headingOf(V3 way) { return float(std::atan2(double(way.x), double(way.y)) * 180.0 / std::numbers::pi); }
inline V3 wayOf(float heading) {
    const double r = double(heading) * std::numbers::pi / 180.0;
    return {float(std::sin(r)), float(std::cos(r)), 0};
}
inline float towards(float from, float to, float most) { return turned(from + std::clamp(turned(to - from), -most, most)); }

/// The stage at one moment, quick to ask: every solid piece with its pose now and the one of the last look.
class Ground {
  public:
    struct Solid {
        std::uint16_t id{};
        Kind kind{};
        bool wall{};            ///< one runs into it: walls, beams, pillars, blocks
        bool moved{};
        V3 at{}, half{};        ///< half: half width and length, the whole height
        float yaw{}, pitch{}, roll{}, c{1}, s{}, lift{}, lean{};  ///< lift, lean: tangents of pitch and roll
        V3 was{};
        float wasYaw{};
        const Piece *piece{};

        V3 in(V3 p) const {
            const V3 d = p - at;
            return {d.x * c + d.y * s, -d.x * s + d.y * c, d.z};
        }
        V3 out(V3 p) const { return at + turn(p, c, s); }
        /// Where a point of it was at the last look.
        V3 before(V3 p) const {
            const double r = double(wasYaw) * std::numbers::pi / 180.0;
            return was + turn(p, float(std::cos(r)), float(std::sin(r)));
        }
        float top(V3 local) const { return at.z + local.y * lift - local.x * lean; }
        static V3 turn(V3 p, float c, float s) { return {p.x * c - p.y * s, p.x * s + p.y * c, p.z}; }
    };
    struct Floor { float z{}; const Solid *on{}; };

    void look(const StageModel &stage, std::int64_t ms) {
        std::swap(solids_, last_);
        solids_.clear();
        std::size_t k = 0;
        for (const auto &[id, e] : stage.pieces()) {
            const auto &p = e.piece;
            while (k < last_.size() && last_[k].id < id) ++k;
            if (!solid(stateAt(p, ms))) continue;
            const Solid *old = k < last_.size() && last_[k].id == id ? &last_[k] : nullptr;
            const Pose q = poseAt(p, ms);
            Solid s;
            if (old && old->yaw == q.yaw && old->pitch == q.pitch && old->roll == q.roll && old->kind == p.kind) s = *old;
            else {
                const double y = double(q.yaw) * std::numbers::pi / 180.0, d = std::numbers::pi / 180.0;
                const V3 size = shapes[std::size_t(p.kind)].size;
                s.id = id, s.kind = p.kind, s.yaw = q.yaw, s.pitch = q.pitch, s.roll = q.roll;
                s.c = float(std::cos(y)), s.s = float(std::sin(y));
                s.lift = float(std::tan(double(q.pitch) * d)), s.lean = float(std::tan(double(q.roll) * d));
                s.half = {size.x * .5f, size.y * .5f, size.z};
                s.wall = p.kind == Kind::wall || p.kind == Kind::beam || p.kind == Kind::pillar || p.kind == Kind::block;
            }
            s.at = q.at, s.piece = &p;
            s.was = old ? old->at : q.at, s.wasYaw = old ? old->yaw : q.yaw;
            s.moved = !(s.was == s.at) || s.wasYaw != s.yaw || (old && (old->pitch != s.pitch || old->roll != s.roll));
            solids_.push_back(s);
        }
        sort();
    }
    void clear() { solids_.clear(), last_.clear(), sort(); }

    const std::vector<Solid> &solids() const { return solids_; }
    const Solid *find(int id) const {
        const auto it = std::lower_bound(solids_.begin(), solids_.end(), id, [](const Solid &s, int n) { return int(s.id) < n; });
        return it != solids_.end() && int(it->id) == id ? &*it : nullptr;
    }
    /// The highest top between `down` under and `up` over the feet.
    std::optional<Floor> under(V3 feet, float up = stepUp, float down = stepUp, float rim = .15f) const {
        std::optional<Floor> best;
        near(feet, [&](const Solid &s) {
            const V3 d = s.in(feet);
            if (std::abs(d.x) > s.half.x + rim || std::abs(d.y) > s.half.y + rim) return false;
            const float z = s.top(d);
            if (z <= feet.z + up && z >= feet.z - down && (!best || z > best->z)) best = {z, &s};
            return false;
        });
        return best;
    }
    /// Something one runs into. low: what is not higher over the feet than this is walked or seen over.
    bool wall(V3 feet, float room = bodyRoom, float low = stepUp) const {
        return near(feet, [&](const Solid &s) {
            if (!s.wall) return false;
            const float over = s.at.z - feet.z;
            if (over <= low || over - s.half.z >= bodyTall - .1f) return false;
            const V3 d = s.in(feet);
            return std::abs(d.x) < s.half.x + room && std::abs(d.y) < s.half.y + room;
        });
    }
    /// Nothing between the eyes of one and the chest of the other.
    bool sees(V3 a, V3 b) const {
        const V3 d = b - a;
        const int n = std::max(1, int(flat(d) / .4f));
        for (int i = 1; i < n; ++i)
            if (wall(a + d * (float(i) / float(n)), .05f, 1.3f)) return false;
        return true;
    }
    /// f(solid) for everything whose box may be within a metre of this place; true from it ends the search.
    template <class Fn> bool near(V3 p, Fn &&fn) const {
        if (!wide_) return false;
        const int i = int(std::floor((p.x - low_.x) / cellM)), j = int(std::floor((p.y - low_.y) / cellM));
        if (i < 0 || j < 0 || i >= wide_ || j >= deep_) return false;
        const std::size_t c = std::size_t(j) * std::size_t(wide_) + std::size_t(i);
        for (std::uint32_t k = first_[c]; k < first_[c + 1]; ++k)
            if (fn(solids_[in_[k]])) return true;
        return false;
    }

  private:
    static constexpr float cellM = 4.f, marginM = 1.5f;
    void sort() {
        wide_ = deep_ = 0;
        if (solids_.empty()) return;
        V3 lo{1e9f, 1e9f, 0}, hi{-1e9f, -1e9f, 0};
        const auto reach = [](const Solid &s) {
            return V3{std::abs(s.c) * s.half.x + std::abs(s.s) * s.half.y + marginM, std::abs(s.s) * s.half.x + std::abs(s.c) * s.half.y + marginM, 0};
        };
        for (const auto &s : solids_) {
            const V3 r = reach(s);
            lo.x = std::min(lo.x, s.at.x - r.x), lo.y = std::min(lo.y, s.at.y - r.y);
            hi.x = std::max(hi.x, s.at.x + r.x), hi.y = std::max(hi.y, s.at.y + r.y);
        }
        low_ = lo;
        wide_ = std::min(400, int((hi.x - lo.x) / cellM) + 1), deep_ = std::min(400, int((hi.y - lo.y) / cellM) + 1);
        first_.assign(std::size_t(wide_) * std::size_t(deep_) + 1, 0);
        const auto each = [&](const Solid &s, auto &&fn) {
            const V3 r = reach(s);
            const int i0 = std::clamp(int((s.at.x - r.x - lo.x) / cellM), 0, wide_ - 1), i1 = std::clamp(int((s.at.x + r.x - lo.x) / cellM), 0, wide_ - 1);
            const int j0 = std::clamp(int((s.at.y - r.y - lo.y) / cellM), 0, deep_ - 1), j1 = std::clamp(int((s.at.y + r.y - lo.y) / cellM), 0, deep_ - 1);
            for (int j = j0; j <= j1; ++j)
                for (int i = i0; i <= i1; ++i) fn(std::size_t(j) * std::size_t(wide_) + std::size_t(i));
        };
        for (const auto &s : solids_) each(s, [&](std::size_t c) { ++first_[c + 1]; });
        for (std::size_t c = 1; c < first_.size(); ++c) first_[c] += first_[c - 1];
        in_.resize(first_.back());
        fill_.assign(first_.begin(), first_.end() - 1);
        for (std::size_t n = 0; n < solids_.size(); ++n) each(solids_[n], [&](std::size_t c) { in_[fill_[c]++] = std::uint16_t(n); });
    }
    std::vector<Solid> solids_, last_;
    V3 low_{};
    int wide_{}, deep_{};
    std::vector<std::uint32_t> first_, fill_;
    std::vector<std::uint16_t> in_;
};

/// A jump from `from` that comes down at `to`: its first speed, or nothing when nobody jumps that far or that high.
inline std::optional<V3> leap(V3 from, V3 to, float *seconds = nullptr) {
    const V3 d = to - from;
    if (d.z > climbM) return std::nullopt;
    const float up = d.z > .75f ? std::sqrt(2 * gravity * (d.z + .15f)) : 4.35f;
    const float t = (up + std::sqrt(std::max(0.f, up * up - 2 * gravity * d.z))) / gravity;
    if (flat(d) / t > runMps + .4f) return std::nullopt;
    if (seconds) *seconds = t;
    return V3{d.x / t, d.y / t, up};
}

/// Along a straight line on foot: where the ground ends, and where it goes on.
struct Ahead {
    float edge{1e9f};           ///< metres to the end of the ground, or to a step too high to walk
    std::optional<V3> shore;    ///< a place to jump to behind it
    const Ground::Solid *on{};
    bool wall{};                ///< ran into something first, at `edge`
};
inline Ahead ahead(const Ground &g, V3 feet, V3 way, float far, float reach, float down) {
    Ahead a;
    constexpr float step = .25f;
    float z = feet.z;
    for (float at = step; at < far + step; at += step) {
        const V3 p{feet.x + way.x * std::min(at, far), feet.y + way.y * std::min(at, far), z};
        if (const auto f = g.under(p, stepUp, down, .1f); f && !g.wall({p.x, p.y, f->z}, bodyRoom - .1f)) {
            z = f->z;
            continue;
        }
        a.edge = at - step;
        for (float over = at; over <= a.edge + gapM + .3f; over += step) {
            const V3 q{feet.x + way.x * over, feet.y + way.y * over, z};
            if (g.wall(q, bodyRoom, climbM)) {
                a.wall = true;
                return a;
            }
            const auto f = g.under(q, climbM, down, 0);
            if (!f || (over - at < step && std::abs(f->z - z) <= stepUp)) continue;
            // Not the very rim, and never past the place one wants to be at.
            const float in = std::min(over + .45f, std::max(over + .1f, reach));
            const V3 land{feet.x + way.x * in, feet.y + way.y * in, f->z};
            if (const auto l = g.under(land, stepUp, stepUp, -.05f); l && !g.wall({land.x, land.y, l->z})) {
                a.shore = V3{land.x, land.y, l->z}, a.on = l->on;
                return a;
            }
        }
        return a;
    }
    return a;
}
/// Whether the straight way there can be walked, with jumps over gaps.
inline bool clear(const Ground &g, V3 from, V3 to, float down) {
    V3 at = from;
    for (int i = 0; i < 24; ++i) {
        const V3 d = to - at;
        const float n = flat(d);
        if (n < .3f) return true;
        const V3 way{d.x / n, d.y / n, 0};
        const auto a = ahead(g, at, way, n, n, down);
        if (a.edge >= n - .3f) return true;
        if (!a.shore) return false;
        at = *a.shore;
    }
    return false;
}

/// A way round what stands or gapes between here and there: over a grid of one metre, as far as it gets.
class Router {
  public:
    static constexpr int side = 72, most = 500;
    std::vector<V3> find(const Ground &g, V3 from, V3 to, float down) {
        struct Step { float f; int n; bool operator<(const Step &o) const { return f > o.f; } };
        const V3 mid = (from + to) * .5f;
        const int ox = std::clamp(int(std::lround(from.x - mid.x)) + side / 2, 1, side - 2), oy = std::clamp(int(std::lround(from.y - mid.y)) + side / 2, 1, side - 2);
        const auto place = [&](int n) { return V3{from.x + float(n % side - ox), from.y + float(n / side - oy), z_[std::size_t(n)]}; };
        const auto left = [&](int n) { return flat(place(n) - to); };
        cost_.assign(side * side, 1e9f), z_.assign(side * side, 0), by_.assign(side * side, -1), done_.assign(side * side, 0);
        std::priority_queue<Step> open;
        const int start = oy * side + ox;
        cost_[std::size_t(start)] = 0, z_[std::size_t(start)] = from.z;
        open.push({left(start), start});
        int best = start, looked = 0;
        float bestLeft = left(start);
        while (!open.empty() && looked < most) {
            const int n = open.top().n;
            open.pop();
            if (std::exchange(done_[std::size_t(n)], 1)) continue;
            ++looked;
            const V3 at = place(n);
            if (const float l = left(n); l < bestLeft) best = n, bestLeft = l;
            if (bestLeft < .75f) break;
            const auto go = [&](int m, float z, float price) {
                const float c = cost_[std::size_t(n)] + price;
                if (done_[std::size_t(m)] || c >= cost_[std::size_t(m)]) return;
                cost_[std::size_t(m)] = c, z_[std::size_t(m)] = z, by_[std::size_t(m)] = n;
                open.push({c + left(m), m});
            };
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    if (!dx && !dy) continue;
                    const float len = dx && dy ? 1.41f : 1.f;
                    const int x = n % side + dx, y = n / side + dy;
                    if (x < 0 || y < 0 || x >= side || y >= side) continue;
                    const V3 half{at.x + float(dx) * .5f, at.y + float(dy) * .5f, at.z}, next{at.x + float(dx), at.y + float(dy), at.z};
                    const auto a = g.under(half, stepUp, down, .1f);
                    const auto b = a ? g.under({next.x, next.y, a->z}, stepUp, down, 0) : std::nullopt;
                    if (a && b) {
                        // Close to a wall is fine, close to an edge a little less so.
                        if (!g.wall({half.x, half.y, a->z}) && !g.wall({next.x, next.y, b->z})) go(y * side + x, b->z, len);
                        continue;
                    }
                    for (int k = 1; k <= 4; ++k) {  // over the gap or up the step
                        const int u = n % side + dx * k, v = n / side + dy * k;
                        if (u < 0 || v < 0 || u >= side || v >= side || float(k) * len > gapM + .8f) break;
                        const V3 q{at.x + float(dx * k), at.y + float(dy * k), at.z};
                        if (g.wall(q, .3f, climbM)) break;
                        const auto f = g.under(q, climbM, down, -.2f);
                        if (!f || g.wall({q.x, q.y, f->z}, .3f)) continue;
                        if (leap(at, {q.x, q.y, f->z})) go(v * side + u, f->z, float(k) * len + 2.f);
                        break;
                    }
                }
        }
        std::vector<V3> way;
        if (best == start) return way;
        for (int n = best; n != start && n >= 0; n = by_[std::size_t(n)]) way.push_back(place(n));
        std::reverse(way.begin(), way.end());
        if (bestLeft < 1.5f && clear(g, way.back(), to, down)) way.push_back(to);
        return way;
    }

  private:
    std::vector<float> cost_, z_;
    std::vector<int> by_;
    std::vector<std::uint8_t> done_;
};

/// What a body is to do; who thinks says it anew when it changes.
struct Wish {
    std::optional<V3> go;
    bool height{};              ///< the goal has a height of its own
    float mps{5};
    std::optional<float> face;  ///< heading
    bool bold{};
    float boost{};
    bool aims{};
};
/// Somebody or something else in the way: feet, and for a car its size.
struct Other {
    V3 at{}, way{};
    float heading{};
    bool car{}, own{};          ///< own: another AI player, which gives way as well
};

struct Body {
    V3 at{}, way{};             ///< feet (a car: under its middle), metres a second
    float heading{};
    bool ground{};
    int piece{-1};
    bool car{};
    float pitch{}, roll{}, yawRate{};
    bool backing{};             ///< a car that came to an edge or a wall: backwards until there is room to turn
    std::int64_t limpFrom{}, limpTill{}, pushedTill{}, touchAt{-10000}, hopAt{-10000}, routeAt{-10000}, jumpedAt{-10000};
    bool hop{};                 ///< one jump, now
    float landed{};             ///< the speed it came down with in this step
    std::vector<V3> route;
    std::optional<V3> routed;   ///< the goal the route is for
    bool direct{true}, lost{};  ///< direct: the straight way is good. lost: waits for a route

    bool limp(std::int64_t ms) const { return ms < limpTill; }
};

inline void put(Body &b, V3 at, float heading) {
    const bool car = b.car;
    b = {};
    b.at = at, b.heading = heading, b.car = car;
}
/// Thrown: a speed, and lying about for a while (0: stays on its feet).
inline void push(Body &b, V3 speed, int ragdollMs, std::int64_t ms) {
    if (b.car) {
        b.way = b.way + speed;
        if (speed.z > .5f) b.ground = false;
        return;
    }
    b.way = speed, b.pushedTill = ms + 600;
    if (speed.z > .5f) b.ground = false, b.piece = -1;
    if (ragdollMs > 0) {
        if (!b.limp(ms)) b.limpFrom = ms;
        b.limpTill = std::max(b.limpTill, ms + ragdollMs + 700);  // and up again
    }
    b.route.clear(), b.routed.reset();
}

namespace detail {
/// A piece that moves meets a body: the speed of its surface there, and the shortest way out of it.
struct Touch { V3 speed{}, out{}; };
inline std::optional<Touch> touches(const Ground::Solid &s, V3 feet, float dt, float room, float low, float tall) {
    const float over = s.at.z - feet.z;
    if (over <= low || over - s.half.z >= tall) return std::nullopt;
    const V3 d = s.in(feet);
    const float ox = s.half.x + room - std::abs(d.x), oy = s.half.y + room - std::abs(d.y);
    if (ox <= 0 || oy <= 0) return std::nullopt;
    Touch t;
    if (s.moved && dt > 0) {
        const V3 in{std::clamp(d.x, -s.half.x, s.half.x), std::clamp(d.y, -s.half.y, s.half.y), 0};
        t.speed = (s.out(in) - s.before(in)) * (1 / dt);
    }
    t.out = ox < oy ? Ground::Solid::turn({d.x < 0 ? -ox : ox, 0, 0}, s.c, s.s) : Ground::Solid::turn({0, d.y < 0 ? -oy : oy, 0}, s.c, s.s);
    return t;
}
/// The same as the players' games do with their own player (adapters/larp/arena_stands.hpp).
inline V3 knock(V3 speed) {
    const float f = flat(speed), k = f > 0 ? std::clamp(f * 1.15f, 3.f, 14.f) / f : 0;
    return {speed.x * k, speed.y * k, std::clamp(1.5f + f * .25f, 2.f, 4.5f)};
}
inline void carried(Body &b, const Ground &g) {
    if (!b.ground || b.piece < 0) return;
    const auto *s = g.find(b.piece);
    if (!s || !s->moved) return;
    const double r = double(s->wasYaw) * std::numbers::pi / 180.0;
    const float c = float(std::cos(r)), n = float(std::sin(r));
    const V3 d = b.at - s->was, in{d.x * c + d.y * n, -d.x * n + d.y * c, d.z};
    b.at = s->out(in);
    if (s->kind != Kind::beam || b.car) b.heading = turned(b.heading - turned(s->yaw - s->wasYaw));  // headings run clockwise, yaws the other way
    b.at.z = s->top(s->in(b.at));
}
/// Out of whatever it stands in, and no further into it.
inline void outOfWalls(Body &b, const Ground &g, float room, float low, float tall) {
    for (int i = 0; i < 2; ++i) {
        bool any = false;
        g.near(b.at, [&](const Ground::Solid &s) {
            if (!s.wall) return false;
            const auto t = touches(s, b.at, 0, room, low, tall);
            if (!t) return false;
            const float n = flat(t->out);
            if (n < 1e-4f) return false;
            const V3 way = t->out * (1 / n);
            b.at = b.at + t->out;
            if (const float into = b.way.x * way.x + b.way.y * way.y; into < 0) b.way = b.way - way * into;
            return any = true;
        });
        if (!any) break;
    }
}
/// A wall between two points a little above the ground.
inline bool between(const Ground &g, V3 a, V3 b, float low, float tall) {
    return g.near((a + b) * .5f, [&](const Ground::Solid &s) {
        const float over = s.at.z - a.z;
        if (!s.wall || over <= low || over - s.half.z >= tall) return false;
        const V3 p = s.in(a), q = s.in(b);
        float from = 0, till = 1;
        for (const auto &[x, y, half] : {std::array{p.x, q.x, s.half.x}, std::array{p.y, q.y, s.half.y}}) {
            if (std::abs(y - x) < 1e-5f) {
                if (std::abs(x) >= half) return false;
                continue;
            }
            const float one = (-half - x) / (y - x), two = (half - x) / (y - x);
            from = std::max(from, std::min(one, two)), till = std::min(till, std::max(one, two));
        }
        return from < till;
    });
}
inline void approach(V3 &way, V3 want, float most) {
    const V3 d{want.x - way.x, want.y - way.y, 0};
    const float n = flat(d), k = n > most ? most / n : 1.f;
    way.x += d.x * k, way.y += d.y * k;
}
}  // namespace detail

/// On foot, for dt seconds (at most a tenth). `router`: may look for a way this time, else nullptr. True when it did.
inline bool walk(Body &b, const Ground &g, const Wish &w, const std::vector<Other> &others, bool held, std::int64_t ms, float dt, Router *router) {
    b.landed = 0;
    if (held) {  // stands where it was put, as a player's game holds them
        b.way = {}, b.hop = false, b.limpTill = 0;
        if (const auto f = g.under(b.at)) b.ground = true, b.piece = f->on->id;
        if (w.face) b.heading = towards(b.heading, *w.face, turnRate * dt);
        return false;
    }
    bool searched = false;
    detail::carried(b, g);
    if (b.ground && !g.under(b.at)) b.ground = false, b.piece = -1;  // gone from under the feet: nobody jumps off what is not there
    const bool limp = b.limp(ms);
    V3 want{};
    const float down = w.bold ? 60.f : w.go && w.height && w.go->z < b.at.z - .6f ? std::max(dropM, b.at.z - w.go->z + .5f) : dropM;
    if (!limp && w.go) {
        const V3 goal = *w.go;
        if (!b.routed || flat(*b.routed - goal) > .8f) b.routed = goal, b.route.clear(), b.routeAt = -10000, b.lost = false, b.direct = true;
        if (b.ground && !w.bold && ms - b.routeAt >= (b.lost ? 0 : 350)) {
            b.direct = clear(g, b.at, goal, down);
            if (b.direct) b.route.clear(), b.lost = false, b.routeAt = ms;
            else if (!b.route.empty() && !b.lost && clear(g, b.at, b.route.front(), down)) b.routeAt = ms;
            else if (router) {
                b.route = router->find(g, b.at, goal, down);
                b.lost = false, b.routeAt = ms + 400, searched = true;
            } else b.lost = true;
        }
        while (!b.route.empty() && flat(b.route.front() - b.at) < .35f) b.route.erase(b.route.begin());
        if (b.ground && b.route.size() > 1)  // the furthest of the next few it can go to straight
            for (std::size_t i = std::min<std::size_t>(b.route.size(), 5); i-- > 1;)
                if (clear(g, b.at, b.route[i], down)) {
                    b.route.erase(b.route.begin(), b.route.begin() + std::ptrdiff_t(i));
                    break;
                }
        const V3 to = b.route.empty() ? goal : b.route.front();
        const V3 d = to - b.at;
        const float n = flat(d), most = std::min(w.mps, w.aims ? aimMps : runMps * 1.2f);
        const bool last = b.route.size() <= 1;
        if (n > .15f && most > 0) {
            const V3 way{d.x / n, d.y / n, 0};
            float mps = last ? std::min(most, std::sqrt(2 * walkAccel * .6f * n)) : most;
            if (b.ground) {
                const float speed = flat(b.way), stop = speed * speed / (2 * walkAccel) + .45f;
                const auto a = ahead(g, b.at, way, std::min(n, stop + .3f), n, down);
                if (a.edge < std::min(n, stop + .3f) - .05f && !a.wall) {
                    std::optional<V3> up;
                    if (a.shore && a.edge < .55f && ms - b.jumpedAt > 250) {
                        float t = 0;
                        V3 land = *a.shore;
                        up = leap(b.at, land, &t);
                        if (up && a.on && a.on->piece->motion.type != Motion::Type::none) {  // where it will be by then
                            const auto then = poseAt(*a.on->piece, ms + std::int64_t(t * 1000));
                            land = land + (then.at - a.on->at);
                            up = leap(b.at, land, &t);
                        }
                    }
                    if (up) {
                        b.way = *up, b.ground = false, b.piece = -1, b.jumpedAt = ms;
                        b.heading = towards(b.heading, headingOf(way), 60);
                    } else if (!w.bold && !(a.shore && a.edge >= .55f)) mps = std::min(mps, a.edge < .3f ? 0.f : std::sqrt(2 * walkAccel * (a.edge - .25f)));
                }
            }
            want = way * mps;
        }
        // On the way down after a jump it steers for where it lands, nothing more.
    }
    if (b.hop && !limp && b.ground && ms - b.jumpedAt > 250) b.way.z = 4.35f, b.ground = false, b.piece = -1, b.jumpedAt = ms;
    b.hop = false;

    if (b.ground) detail::approach(b.way, limp ? V3{} : want, (limp ? slideAccel : walkAccel) * dt), b.way.z = 0;
    else {
        if (!limp && ms - b.jumpedAt > 1200 && flat(want) > 0) detail::approach(b.way, want, airAccel * dt);
        b.way.z -= gravity * dt;
    }
    // Others are in the way: both give way when both can.
    for (const auto &o : others) {
        const V3 d = b.at - o.at;
        if (std::abs(d.z) > 1.6f) continue;
        if (o.car) {
            const Ground::Solid box{0, Kind::block, true, false, {o.at.x, o.at.y, o.at.z + 1.4f}, {carWide, carLong, 2.f}, 0, 0, 0,
                                    float(std::cos(double(-o.heading) * std::numbers::pi / 180.0)), float(std::sin(double(-o.heading) * std::numbers::pi / 180.0)), 0, 0, {}, 0, nullptr};
            if (const auto t = detail::touches(box, b.at, 0, bodyRoom, .25f, bodyTall)) {
                b.at = b.at + t->out;
                if (const float f = flat(o.way); f > 4 && ms - b.touchAt > 1000) b.touchAt = ms, push(b, detail::knock(o.way), 1200, ms);
            }
            continue;
        }
        const float n = flat(d), room = 2 * bodyRoom;
        if (n >= room) continue;
        const V3 way = n > .02f ? V3{d.x / n, d.y / n, 0} : wayOf(b.heading + 90);
        const V3 to = b.at + way * ((room - n) * (o.own ? .5f : 1.f));
        if (g.under(to, stepUp, stepUp) || !b.ground) b.at = to;  // nobody is shoved off the edge by standing there
        if (const float into = b.way.x * way.x + b.way.y * way.y; into < 0 && b.ground) b.way = b.way - way * (into * .8f);
    }

    const float fast = std::sqrt(b.way.x * b.way.x + b.way.y * b.way.y + b.way.z * b.way.z);
    const int parts = std::clamp(int(fast * dt / .25f) + 1, 1, 12);
    for (int i = 0; i < parts; ++i) {
        const V3 was = b.at;
        b.at = b.at + b.way * (dt / float(parts));
        detail::outOfWalls(b, g, bodyRoom - .02f, stepUp, bodyTall);
        if (b.ground) {
            auto f = g.under(b.at);
            if (!f && !limp && !w.bold && ms >= b.pushedTill && !g.under(b.at, stepUp, down, 0))  // nobody drifts over an edge while they turn
                if ((f = g.under(was))) b.at = was, b.way = {};
            if (f) b.at.z = f->z, b.piece = f->on->id;
            else b.ground = false, b.piece = -1;
        } else if (b.way.z <= 0) {
            const auto f = g.under({b.at.x, b.at.y, was.z}, .3f, was.z - b.at.z + .02f);
            if (f) b.landed = std::max(b.landed, -b.way.z), b.at.z = f->z, b.piece = f->on->id, b.ground = true, b.way.z = 0;
        }
    }
    // What moves hits it or shoves it along.
    if (ms - b.touchAt > 1000)
        g.near(b.at, [&](const Ground::Solid &s) {
            if (!s.wall || !s.moved) return false;
            const auto t = detail::touches(s, b.at, dt, bodyRoom, .25f, bodyTall);
            if (!t || flat(t->speed) < knockFrom) return false;
            b.touchAt = ms;
            push(b, detail::knock(t->speed), 900, ms);
            return true;
        });
    if (b.ground && !limp)
        if (const auto *s = g.find(b.piece); s && std::hypot(s->lift, s->lean) > .8f) {  // too steep to stand on
            const V3 fall = Ground::Solid::turn({s->lean, -s->lift, 0}, s->c, s->s);
            b.way = b.way + fall * (gravity * dt * 2);
        }
    if (!limp) {
        const float speed = flat(b.way);
        if (w.face) b.heading = towards(b.heading, *w.face, turnRate * dt);
        else if (speed > .6f) b.heading = towards(b.heading, headingOf(b.way), turnRate * dt);
    }
    return searched;
}

/// At the wheel. The car goes where its nose points, turns only as it rolls, and stops for an edge unless it is bold.
inline void drive(Body &b, const Ground &g, const Wish &w, const std::vector<Other> &others, bool held, std::int64_t ms, float dt) {
    b.landed = 0;
    const float before = b.heading;
    if (held) {
        b.way = {}, b.yawRate = 0;
        if (const auto f = g.under(b.at, 1.f, 1.f)) b.ground = true, b.piece = f->on->id, b.at.z = f->z;
        return;
    }
    detail::carried(b, g);
    g.near(b.at, [&](const Ground::Solid &s) {
        if (!s.wall || !s.moved || ms - b.touchAt <= 1000) return false;
        const auto t = detail::touches(s, b.at, dt, 1.3f, .4f, 1.4f);
        if (!t || flat(t->speed) < knockFrom) return false;
        b.touchAt = ms;
        push(b, detail::knock(t->speed) * .7f, 0, ms);
        return true;
    });
    // Its two ends are kept out of the walls one by one: squeezed, it could end up with a thin wall between them.
    const auto cut = [&](V3 at) { const V3 end = wayOf(b.heading) * 1.5f; return detail::between(g, at + end * -1.f, at + end, .6f, 1.4f); };
    const V3 good = b.at;
    const bool astride = cut(b.at);  // a wall was built there: it holds nobody
    V3 nose = wayOf(b.heading), side{nose.y, -nose.x, 0};
    float along = b.way.x * nose.x + b.way.y * nose.y, across = b.way.x * side.x + b.way.y * side.y;
    if (b.ground) {
        float want = 0, turn = 0;
        if (w.go) {
            const V3 d = *w.go - b.at;
            const float n = flat(d), off = n > .5f ? turned(headingOf(d) - b.heading) : 0.f;
            const float most = std::min(std::max(0.f, w.mps), carMps) * (1 + .35f * std::clamp(w.boost, 0.f, 1.f));
            const bool behind = std::abs(off) > 110 && n < 9;  // too close to turn round for: backwards a little
            if (n > 1.f) {
                want = behind ? -std::min(5.f, most) : std::min(most, std::max(4.f, most * (1 - std::min(.75f, std::abs(off) / 120))));
                turn = behind ? (off > 0 ? -1.f : 1.f) : std::clamp(off / 25, -1.f, 1.f);
            }
        }
        const auto *on = g.find(b.piece);  // thrown onto a wall: down from it, whichever way
        const bool bold = w.bold || on && on->wall && std::min(on->half.x, on->half.y) < carWide;
        if (bold) b.backing = false;
        if (!bold && (want > 0 || along > 1 || b.backing)) {
            const float dir = along < -.5f ? -1.f : 1.f, stop = along * along / (2 * carBrake * .8f) + 2.6f;
            const auto room = [&](float way, float most, bool walls) {  // metres of ground that way
                float z = b.at.z;
                for (float at = 1.f; at <= most; at += 1.f) {
                    const auto f = g.under({b.at.x + nose.x * at * way, b.at.y + nose.y * at * way, z}, .8f, 1.2f, 0);
                    if (!f || walls && g.wall({b.at.x + nose.x * at * way, b.at.y + nose.y * at * way, f->z}, .3f, .6f)) return at - 1;
                    z = f->z;
                }
                return most;
            };
            const float ground = room(dir, stop, false);
            if (ground < stop && ground > 3) want = std::min(want, std::sqrt(2 * carBrake * .6f * (ground - 2.6f)));
            else if (ground < stop) {
                if (dir > 0 && w.go && std::abs(along) < 1.5f) b.backing = true;
                want = std::min(want, 0.f);
            }
            const float off = w.go ? turned(headingOf(*w.go - b.at) - b.heading) : 0.f;
            if (!astride && want > 0 && std::abs(along) < 1.5f && std::abs(off) > 25 && room(1, 3, true) < 3) b.backing = true;  // its nose at a wall
            if (b.backing) {  // far enough back to drive a bend, not to and fro on the spot
                b.backing = w.go && room(-1, 4, true) > 3 && (room(1, 9, true) < 9 && std::abs(off) > 25 || room(1, 4, false) < 4);
                if (b.backing) want = -4, turn = off > 0 ? -1.f : 1.f;
            }
        }
        const float rate = carAccel * (1 + std::clamp(w.boost, 0.f, 1.f));
        const float change = want > along ? (along < -.5f ? carBrake : rate) : (along > .5f ? carBrake : rate);
        along += std::clamp(want - along, -change * dt, change * dt);
        across -= std::clamp(across, -carGrip * dt, carGrip * dt);
        const float v = std::abs(along), most = std::min(115.f, v > .1f ? std::min(v / 5.f, 11.f / v) * 57.3f : 0.f);
        b.yawRate = turn * most * (along < 0 ? -1.f : 1.f);
        b.heading = turned(b.heading + b.yawRate * dt);
        nose = wayOf(b.heading), side = {nose.y, -nose.x, 0};
        b.way = nose * along + side * across;
    } else b.way.z -= gravity * dt, b.yawRate *= .98f, b.heading = turned(b.heading + b.yawRate * dt);

    for (const auto &o : others) {
        if (!o.car) continue;
        const V3 d = b.at - o.at;
        if (std::abs(d.z) > 1.8f) continue;
        const float n = flat(d), room = 3.3f;  // round: near enough for bumper cars
        if (n >= room || n < .01f) continue;
        const V3 way{d.x / n, d.y / n, 0};
        const float into = (b.way.x - o.way.x) * way.x + (b.way.y - o.way.y) * way.y;
        b.at = b.at + way * ((room - n) * (o.own ? .5f : .8f));
        if (into < 0) {
            b.way = b.way - way * (into * (o.own ? .75f : .9f));
            const float r = way.x * nose.y - way.y * nose.x;
            b.heading = turned(b.heading + std::clamp(into * r * 2.f, -14.f, 14.f));
        }
    }
    const int parts = std::clamp(int(flat(b.way) * dt / .4f) + 1, 1, 8);
    for (int i = 0; i < parts; ++i) {
        const V3 was = b.at;
        b.at = b.at + b.way * (dt / float(parts));
        if (!astride) for (const float at : {1.5f, -1.5f}) {  // its two ends
            Body end = b;
            end.at = b.at + wayOf(b.heading) * at;
            const V3 from = end.at;
            detail::outOfWalls(end, g, carWide, .6f, 1.4f);
            b.at.x += end.at.x - from.x, b.at.y += end.at.y - from.y;
            b.way.x = end.way.x, b.way.y = end.way.y;
        }
        if (b.ground) {
            if (const auto f = g.under(b.at, .8f, .5f, .3f)) b.at.z = f->z, b.piece = f->on->id;
            else b.ground = false, b.piece = -1, b.way.z = 0;
        } else if (b.way.z <= 0) {
            const auto f = g.under({b.at.x, b.at.y, was.z}, .5f, was.z - b.at.z + .02f, .3f);
            if (f) b.landed = std::max(b.landed, -b.way.z), b.at.z = f->z, b.piece = f->on->id, b.ground = true, b.way.z = 0;
        }
    }
    if (!astride && (cut(b.at) || detail::between(g, good, {b.at.x, b.at.y, good.z}, .6f, 1.4f)))
        b.at.x = good.x, b.at.y = good.y, b.heading = before, b.way.x = b.way.y = 0;
    b.pitch = b.roll = 0;
    if (const auto *s = b.ground ? g.find(b.piece) : nullptr) {  // leans as the ground does
        const V3 n = s->in(s->at + wayOf(b.heading)), r = s->in(s->at + V3{wayOf(b.heading).y, -wayOf(b.heading).x, 0});
        const float k = float(180.0 / std::numbers::pi);
        b.pitch = std::atan(n.y * s->lift - n.x * s->lean) * k, b.roll = -std::atan(r.y * s->lift - r.x * s->lean) * k;
    } else if (!b.ground) b.pitch = std::clamp(b.way.z * 2.f, -25.f, 15.f);
    if (dt > 0) b.yawRate = turned(b.heading - before) / dt;
}

}  // namespace sixm::arena::ai
