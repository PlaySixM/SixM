#pragma once
// SixM Arcade: a stage as objects standing in the game. Takes the pieces from arena::StageModel and keeps the objects of
// arena_kit.hpp in step with them: made a few a frame, unseen and not solid until the whole build is there, moved with
// poseAt(), falling, trembling and gone at the moment the server named, taken away completely at the end. World does the
// game's part (arena_host.inl) or a test's. Pure rules, no clock (tests/arena_game_tests.cpp).
#include "../../shared/arena_stage.hpp"
#include "arena_kit.hpp"
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace sixm::larp {

/// How a piece looks and holds at one moment.
struct ArenaPhase {
    arena::Pose pose{};
    arena::State state{};
    bool solid{}, shown{};
    float light{1};  ///< of its colour: a warning blinks, a crack flickers low
};
/// Two and a half blinks a second: under the three that are kept to for people who react to flashes.
inline constexpr std::int64_t arenaBlinkMs = 400;
inline ArenaPhase arenaPhase(const arena::Piece &p, std::int64_t ms) {
    using arena::State;
    ArenaPhase a;
    a.state = arena::stateAt(p, ms);
    a.pose = arena::poseAt(p, ms);
    a.solid = arena::solid(a.state);
    const std::int64_t since = std::max<std::int64_t>(0, ms - p.stateFrom);
    a.shown = a.state != State::gone && !(a.state == State::fall && since >= arena::fallMs);
    if (a.state == State::warn) a.light = since % arenaBlinkMs < arenaBlinkMs / 2 ? 1.f : .25f;
    if (a.state == State::crack) {  // sideways only: whoever stands on it keeps their feet
        const float t = float(since % 100000) / 1000.f, k = float(p.id % 7);
        a.pose.at.x += .02f * std::sin(t * 47.f + k), a.pose.at.y += .02f * std::sin(t * 39.f + 2 * k);
        a.light = .55f;
    }
    if (a.state == State::fall) {
        const float s = float(std::min(since, arena::fallMs)) / 1000.f, way = p.id % 2 ? 1.f : -1.f;
        a.pose.at.z -= arena::fallen(since);
        a.pose.pitch += way * 14.f * s, a.pose.roll += (p.id % 3 ? 9.f : -9.f) * s;
        a.light = std::max(0.f, 1 - s / 1.2f);
    }
    return a;
}

enum class ArenaMade : std::uint8_t { yes, wait, missing };

/// World: using Object = ...; ArenaMade create(const char *model, const ArenaSpot &, Object &) makes it unseen and not
/// solid; place(Object, ArenaSpot), solid(Object, bool), show(Object, bool), erase(Object), bool there(Object).
template <class World> class ArenaStands {
  public:
    using Object = typename World::Object;
    static constexpr int maxObjects = 1800;
    struct Stand {
        arena::Kind kind{};
        std::vector<Object> parts;
        bool whole{}, solid{}, shown{}, placed{};
        bool covered{}, bare{true};        ///< our own model stands over the stock one (ArenaSkins); the stock one is out of sight for it
        ArenaSpot last{};              ///< of the piece itself, to see whether it moved
        ArenaAxes was{}, is{};         ///< in the last frame, in this one
        bool moved{};                  ///< between the two
        ArenaPhase phase{};
        float step{};
    };

    /// One frame. `most`: objects made now at most; spent(): no time left. Before the clock is known, `ms` is 0.
    template <class Spent> void frame(arena::StageModel &model, const arena::Frame &at, std::int64_t ms, World &world, int most, Spent &&spent) {
        model.advance(ms);
        if (model.build() != build_ || model.pieces().size() != pieces_) take(model, world);
        bool all = !failed_;
        for (const auto &[id, e] : model.pieces()) {
            Stand &s = stands_[id];
            if (!s.whole && !failed_) {
                s.kind = e.piece.kind, s.step = arenaStep(e.piece);
                const auto parts = arenaParts(s.kind);
                while (s.parts.size() < parts.size() && most > 0 && !spent()) {
                    const auto axes = ArenaAxes::of(at, arena::poseAt(e.piece, ms));
                    Object o{};
                    if (objects_ >= maxObjects) { failed_ = "too many objects"; break; }
                    const auto made = world.create(parts[s.parts.size()].model, arenaSpot(axes, parts[s.parts.size()], s.step), o);
                    if (made == ArenaMade::missing) failed_ = parts[s.parts.size()].model;
                    if (made != ArenaMade::yes) break;
                    s.parts.push_back(o), ++objects_, --most;
                }
                s.whole = s.parts.size() == parts.size();
            }
            all = all && s.whole;
        }
        if (all && !shown_) shown_ = true;
        for (const auto &[id, e] : model.pieces()) {
            Stand &s = stands_[id];
            if (!s.whole || (!shown_ && !s.placed)) continue;
            set(s, e.piece, at, ms, world);
        }
        if (shown_)
            for (auto &s : spare_) drop(s);
        if (shown_) spare_.clear();
        check(world);
        sweep(world, 24);
    }
    /// Everything of the last build stands (and is solid where it should be).
    bool standing() const { return shown_ && build_; }
    std::uint32_t build() const { return build_; }
    /// The model that is missing, or why else this stage cannot stand.
    const char *failed() const { return failed_; }
    /// A build that cannot stand here, once: the server lets the player out. One that already stood stays playable.
    std::uint32_t cannot() {
        if (!failed_ || shown_ || told_ == build_) return 0;
        return told_ = build_;
    }
    int objects() const { return objects_; }
    std::size_t left() const { return trash_.size() + spare_.size() + stands_.size(); }
    const std::map<std::uint16_t, Stand> &stands() const { return stands_; }
    /// Our own model stands there from now on, or no longer.
    void cover(std::uint16_t id, bool on) {
        if (const auto it = stands_.find(id); it != stands_.end()) it->second.covered = on;
    }

    /// The stage is over. sweep() takes the objects away, some a frame.
    void clear() {
        for (auto &[id, s] : stands_) drop(s);
        for (auto &s : spare_) drop(s);
        stands_.clear(), spare_.clear();
        build_ = 0, pieces_ = 0, shown_ = false, failed_ = nullptr, next_ = 0, told_ = 0;
    }
    void sweep(World &world, std::size_t most) {
        for (; most && !trash_.empty(); --most) world.erase(trash_.back()), trash_.pop_back(), --objects_;
    }

    /// The solid piece under somebody's feet (world), the highest one.
    std::optional<std::uint16_t> under(const arena::StageModel &model, const arena::Frame &at, arena::V3 feet, std::int64_t ms, float above = .5f) const {
        const auto p = at.toStage(feet);
        std::optional<std::uint16_t> best;
        float top = -1e9f;
        for (const auto &[id, e] : model.pieces()) {
            const auto it = stands_.find(id);
            if (it == stands_.end() || !it->second.solid || !it->second.placed) continue;
            const auto &q = it->second.phase.pose;
            if (std::abs(q.at.x - p.x) > 12 || std::abs(q.at.y - p.y) > 12 || q.at.z <= top) continue;
            if (arena::standsOn(e.piece, p, ms, .15f, above)) best = id, top = q.at.z;
        }
        return best;
    }
    /// Where something that stood at `p` (world) on that piece in the last frame stands now.
    arena::V3 carried(std::uint16_t id, arena::V3 p) const {
        const auto it = stands_.find(id);
        return it == stands_.end() || !it->second.moved ? p : it->second.is.out(it->second.was.in(p));
    }

  private:
    void drop(Stand &s) {
        for (auto &o : s.parts) trash_.push_back(o);
        s = {};
    }
    void take(const arena::StageModel &model, World &world) {
        const bool other = model.build() != build_;
        build_ = model.build(), pieces_ = model.pieces().size();
        if (other) shown_ = false, failed_ = nullptr;
        // What no longer stands makes the new pieces of its kind: a wall that comes again needs no new objects.
        for (auto it = stands_.begin(); it != stands_.end();) {
            const auto *p = model.find(it->first);
            if (p && p->kind == it->second.kind) {
                ++it;
                continue;
            }
            if (it->second.whole) hide(it->second, world), spare_.push_back(std::move(it->second));
            else drop(it->second);
            it = stands_.erase(it);
        }
        for (const auto &[id, e] : model.pieces()) {
            if (stands_.contains(id)) continue;
            const auto s = std::find_if(spare_.begin(), spare_.end(), [&](const Stand &o) { return o.kind == e.piece.kind; });
            if (s == spare_.end()) continue;
            s->placed = false, s->step = arenaStep(e.piece);
            stands_.emplace(id, std::move(*s));
            spare_.erase(s);
        }
    }
    void hide(Stand &s, World &world) {
        const auto parts = arenaParts(s.kind);
        for (std::size_t i = 0; i < s.parts.size() && i < parts.size(); ++i) {
            if (s.solid && parts[i].solid) world.solid(s.parts[i], false);
            if (!s.bare && parts[i].shown) world.show(s.parts[i], false);
        }
        s.solid = s.shown = s.covered = false, s.bare = true;
    }
    void set(Stand &s, const arena::Piece &p, const arena::Frame &at, std::int64_t ms, World &world) {
        s.phase = arenaPhase(p, ms);
        const auto &q = s.phase.pose;
        const auto axes = ArenaAxes::of(at, q);
        const auto differs = [](float a, float b, float by) { return std::abs(a - b) > by; };
        const bool move = !s.placed || differs(q.at.x, s.last.at.x, 5e-4f) || differs(q.at.y, s.last.at.y, 5e-4f) || differs(q.at.z, s.last.at.z, 5e-4f) ||
                          differs(q.yaw, s.last.yaw, .01f) || differs(q.pitch, s.last.pitch, .01f) || differs(q.roll, s.last.roll, .01f);
        const auto parts = arenaParts(s.kind);
        s.was = s.placed ? s.is : axes, s.is = axes;
        s.moved = move && s.placed;
        // Off before it moves, on after: nobody is hit by a piece that only comes back to its place.
        const bool solid = s.phase.solid;
        if (!solid && s.solid)
            for (std::size_t i = 0; i < parts.size(); ++i)
                if (parts[i].solid) world.solid(s.parts[i], false);
        if (move) {
            for (std::size_t i = 0; i < parts.size(); ++i) world.place(s.parts[i], arenaSpot(axes, parts[i], s.step));
            s.last = {q.at, q.pitch, q.roll, q.yaw};
        } else s.is = s.was;
        if (solid && !s.solid)
            for (std::size_t i = 0; i < parts.size(); ++i)
                if (parts[i].solid) world.solid(s.parts[i], true);
        const bool stock = s.phase.shown && !s.covered;
        if (stock == s.bare)
            for (std::size_t i = 0; i < parts.size(); ++i)
                if (parts[i].shown) world.show(s.parts[i], stock);
        s.solid = solid, s.shown = s.phase.shown, s.bare = !stock, s.placed = true;
    }
    /// The game may take an object away by itself: a few are looked at every frame, a missing one is made again.
    void check(World &world) {
        if (!shown_ || stands_.empty()) return;
        auto it = stands_.upper_bound(next_);
        for (int n = 0; n < 4; ++n) {
            if (it == stands_.end()) it = stands_.begin();
            next_ = it->first;
            Stand &s = it->second;
            if (s.whole && std::any_of(s.parts.begin(), s.parts.end(), [&](const Object &o) { return !world.there(o); })) {
                drop(s);
                ++lost_;
            }
            ++it;
        }
    }

  public:
    unsigned lost() const { return lost_; }

  private:
    std::map<std::uint16_t, Stand> stands_;
    std::vector<Stand> spare_;
    std::vector<Object> trash_;
    std::uint32_t build_{};
    std::size_t pieces_{};
    bool shown_{};
    const char *failed_{};
    std::uint32_t told_{};
    int objects_{};
    std::uint16_t next_{};
    unsigned lost_{};
};

/// Our own models over the stock pieces: night-violet plates with a bright edge, one model for each colour. Only to look at;
/// what carries is the stock piece under it. A model that is not there (own models are off, an older start of the game)
/// leaves the stock piece in sight. The nearest pieces come first; what is over goes into a pool, a colour changes often.
template <class World> class ArenaSkins {
  public:
    using Object = typename World::Object;
    static constexpr int most = 700;
    /// name(kind, colour): the model, nullptr: none for it.
    template <class Name> void frame(ArenaStands<World> &stands, const arena::StageModel &model, World &world, int create, Name &&name) {
        for (auto it = on_.begin(); it != on_.end();) {
            const auto s = stands.stands().find(it->first);
            const auto *p = model.find(it->first);
            const char *want = p && s != stands.stands().end() ? name(p->kind, p->colour) : nullptr;
            if (want && want == it->second.model) {
                ++it;
                continue;
            }
            free(it->second, world), stands.cover(it->first, false);
            it = on_.erase(it);
        }
        for (const auto &[id, s] : stands.stands()) {
            if (!s.placed) continue;
            auto it = on_.find(id);
            if (it == on_.end()) {
                const auto *p = model.find(id);
                const char *want = p ? name(p->kind, p->colour) : nullptr;
                if (!want || missing_.contains(want)) continue;
                Skin k{want};
                auto &pool = pool_[want];
                if (!pool.empty()) k.object = pool.back(), pool.pop_back();
                else {
                    if (create <= 0 || made_ >= most) continue;
                    const auto got = world.create(want, spot(s), k.object);
                    if (got == ArenaMade::missing) missing_.insert(want);
                    --create;
                    if (got != ArenaMade::yes) continue;  // on its way
                    ++made_;
                }
                world.place(k.object, spot(s));
                it = on_.emplace(id, k).first;
                stands.cover(id, true);
            } else if (stands.cover(id, true); s.moved || !it->second.at) world.place(it->second.object, spot(s));
            it->second.at = !s.moved;  // once more after it stopped
            if (s.shown != it->second.seen) world.show(it->second.object, it->second.seen = s.shown);
        }
        check(stands, world);
    }
    /// The first of ours that stands in sight, for a look at what the game made of it.
    std::optional<Object> one() const {
        for (const auto &[id, k] : on_)
            if (k.seen) return k.object;
        return std::nullopt;
    }
    unsigned lost() const { return lost_; }
    void clear(World &world) {
        for (auto &[id, k] : on_) world.erase(k.object);
        for (auto &[name, list] : pool_)
            for (auto &o : list) world.erase(o);
        on_.clear(), pool_.clear(), made_ = 0;
    }
    std::size_t count() const { return on_.size(); }
    /// Those that wait for their colour too.
    std::size_t total() const { return std::size_t(made_); }
    std::size_t missing() const { return missing_.size(); }

  private:
    struct Skin {
        const char *model{};
        Object object{};
        bool seen{}, at{};
    };
    static ArenaSpot spot(const typename ArenaStands<World>::Stand &s) {
        ArenaSpot q;
        q.at = s.is.at;
        house::anglesOf(s.is.a, q.pitch, q.roll, q.yaw);
        return q;
    }
    /// The game may take one of ours away by itself: the stock piece is in sight again, and another one is made.
    void check(ArenaStands<World> &stands, World &world) {
        for (int n = 0; n < 4 && !on_.empty(); ++n) {
            auto it = on_.upper_bound(next_);
            if (it == on_.end()) it = on_.begin();
            next_ = it->first;
            if (world.there(it->second.object)) continue;
            stands.cover(it->first, false), --made_, ++lost_;
            on_.erase(it);
        }
    }
    void free(Skin &k, World &world) {
        if (k.seen) world.show(k.object, false);
        pool_[k.model].push_back(k.object);
    }
    std::map<std::uint16_t, Skin> on_;
    std::map<const char *, std::vector<Object>> pool_;
    std::set<const char *> missing_;
    int made_{};
    std::uint16_t next_{};
    unsigned lost_{};
};

/// A piece that moves into somebody: how fast its side is where it meets them. feet: world; the body is a cylinder of
/// .35 m and 1.75 m (a car: wider and lower). nullopt: it does not touch them, or they stand on it.
struct ArenaTouch {
    arena::V3 speed{};  ///< metres a second, world
    arena::V3 out{};    ///< the shortest way out of it, flat, world
};
inline std::optional<ArenaTouch> arenaTouch(arena::Kind kind, const ArenaAxes &was, const ArenaAxes &is, arena::V3 feet, float dt, float radius = .35f, float tall = 1.75f) {
    if (dt <= 0) return std::nullopt;
    const auto size = arena::shapes[std::size_t(kind)].size;
    const auto low = is.in({feet.x, feet.y, feet.z + .25f}), high = is.in({feet.x, feet.y, feet.z + tall});
    // The body's axis through the box: the part of it between the box's top and bottom.
    const float dz = high.z - low.z;
    float from = 0, to = 1;
    if (std::abs(dz) > 1e-4f) {
        const float a = (0 - low.z) / dz, b = (-size.z - low.z) / dz;
        from = std::max(from, std::min(a, b)), to = std::min(to, std::max(a, b));
    } else if (low.z > 0 || low.z < -size.z) return std::nullopt;
    if (from > to) return std::nullopt;
    const auto mid = low + (high - low) * ((from + to) / 2);
    const float ox = size.x / 2 + radius - std::abs(mid.x), oy = size.y / 2 + radius - std::abs(mid.y);
    if (ox <= 0 || oy <= 0) return std::nullopt;
    const arena::V3 in{std::clamp(mid.x, -size.x / 2, size.x / 2), std::clamp(mid.y, -size.y / 2, size.y / 2), mid.z};
    const auto now = is.out(in), then = was.out(in);
    ArenaTouch t;
    t.speed = (now - then) * (1 / dt);
    const auto way = ox < oy ? is.out({mid.x < 0 ? -ox : ox, 0, 0}) : is.out({0, mid.y < 0 ? -oy : oy, 0});
    t.out = way - is.at;
    t.out.z = 0;
    return t;
}
/// What a hit by such a piece does: away with its speed and up, never faster than somebody survives.
inline constexpr float arenaKnockFrom = 2.2f;  ///< slower only pushes
inline arena::V3 arenaKnock(const ArenaTouch &t) {
    const float flat = std::hypot(t.speed.x, t.speed.y), k = flat > 0 ? std::clamp(flat * 1.15f, 3.f, 14.f) / flat : 0;
    return {t.speed.x * k, t.speed.y * k, std::clamp(1.5f + flat * .25f, 2.f, 4.5f)};
}

}  // namespace sixm::larp
