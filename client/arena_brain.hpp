#pragma once
// A test player's own head for SixM Arcade (--arena-bot, client/arena_trial.hpp): so that one person with one game can try
// matches that need more. It sees what a player sees (the stage, the HUD, the others), is slow now and then and errs now
// and then. Pure: the time and the chance are handed in (tests/arena_brain_tests.cpp).
#include "shared/arena_stage.hpp"
#include <random>

namespace sixm::client {

/// Is there something solid as tall as a person between two places of feet? Steps and plates one walks over are not.
inline bool arenaWall(const arena::StageModel &stage, arena::V3 feet, std::int64_t ms, float room = .3f) {
    for (const auto &[id, e] : stage.pieces()) {
        const auto &p = e.piece;
        if (p.kind != arena::Kind::wall && p.kind != arena::Kind::block && p.kind != arena::Kind::pillar && p.kind != arena::Kind::beam) continue;
        if (!arena::solid(arena::stateAt(p, ms))) continue;
        const auto q = arena::poseAt(p, ms);
        const auto size = arena::shapes[std::size_t(p.kind)].size, d = feet - q.at;
        if (d.z > -.5f || d.z < -size.z - 1.6f) continue;  // `at` is the middle of the top
        const double y = double(q.yaw) * 3.14159265358979 / 180., c = std::cos(y), s = std::sin(y);
        if (std::abs(d.x * c + d.y * s) < size.x * .5f + room && std::abs(-d.x * s + d.y * c) < size.y * .5f + room) return true;
    }
    return false;
}
inline bool arenaSees(const arena::StageModel &stage, arena::V3 a, arena::V3 b, std::int64_t ms) {
    const auto d = b - a;
    const int n = std::max(1, int(std::hypot(d.x, d.y) / .5f));
    for (int i = 1; i < n; ++i)
        if (arenaWall(stage, a + d * (float(i) / float(n)), ms, .05f)) return false;
    return true;
}

class ArenaBrain {
  public:
    using V3 = arena::V3;
    struct Other { std::uint64_t entity{}; V3 feet{}; bool foe{true}; };
    struct View {
        std::int64_t ms{};
        V3 feet{};
        bool car{}, shove{}, armed{};
        std::vector<Other> others;
    };
    struct Does {
        std::optional<V3> go;       ///< a new place to go to
        float mps{5};
        bool leap{};                ///< jump there, it is no way to walk
        std::uint64_t shove{}, shoot{}, ram{};
        std::uint64_t face{};       ///< look at this one, wherever it walks
    };
    explicit ArenaBrain(std::uint32_t seed) : rng_(seed) {}

    /// Something with a colour was called: go there.
    void called(arena::Colour c, std::int64_t ms) { call_ = {c, ms + 350 + std::int64_t(rnd() * 900), ms + 9000}; }
    /// A question with one colour for each answer..
    void asked(const std::vector<arena::Colour> &answers, std::int64_t ms) {
        if (answers.empty()) return;
        called(answers[std::size_t(rnd() * .999 * double(answers.size()))], ms);
        call_->from += 1000, call_->till = ms + 14000;  // reads first, then stays
    }
    void placed() { nextAt_ = 0, on_ = -1, fled_ = false; }

    Does think(const arena::StageModel &stage, const View &v) {
        Does out;
        const auto *here = under(stage, v.feet, v.ms, v.car);
        const int on = here ? here->id : -1;
        const Other *other{};
        float gap = 1e9f;
        for (const auto &o : v.others)
            if (const float d = flat(o.feet - v.feet); o.foe && std::abs(o.feet.z - v.feet.z) < 2.5f && d < gap) other = &o, gap = d;

        if (other && v.shove && !v.car && gap < 2.2f && v.ms >= handAt_) handAt_ = v.ms + 1200 + std::int64_t(rnd() * 2500), out.shove = other->entity;
        const bool sees = other && v.armed && !v.car && gap < 60 && arenaSees(stage, v.feet, other->feet, v.ms);
        if (sees) out.face = other->entity;
        if (sees && !saw_) handAt_ = std::max(handAt_, v.ms + 400 + std::int64_t(rnd() * 400));  // nobody shoots at once
        saw_ = sees;
        if (sees && v.ms >= handAt_) {
            handAt_ = v.ms + 700 + std::int64_t(rnd() * 900);
            if (rnd() < .55) out.shoot = other->entity;  // the others go past
        }
        if (other && v.car && gap < 5.5f && v.ms >= handAt_) {  // hit: then away from them, for another run
            handAt_ = v.ms + 2500, out.ram = other->entity, awayTill_ = v.ms + 2200, nextAt_ = 0;
        }
        if (!here) return out;  // in the air
        const bool shaky = trouble(stage, *here, v.ms);
        const bool new_ = on != on_;
        on_ = on;
        if (shaky && !fled_) fled_ = true, nextAt_ = std::min(nextAt_, v.ms + 200 + std::int64_t(rnd() * (rnd() < .12 ? 1500 : 350)));
        if (!shaky) fled_ = false;
        const bool glass = here->kind == arena::Kind::glass;
        if (new_ && glass) nextAt_ = v.ms + 350 + std::int64_t(rnd() * 900);
        if (v.ms < nextAt_) return out;
        nextAt_ = v.ms + 500 + std::int64_t(rnd() * 1100);

        const arena::Piece *to{};
        bool stuck{};
        if (call_ && v.ms >= call_->till) call_.reset();
        if (call_ && v.ms >= call_->from) to = nearest(stage, v, [&](const arena::Piece &p) { return p.colour == call_->colour; });
        if (!to) to = pane(stage, v, *here);
        if (to) {
            const auto way = aim(stage, v, *here, *to, out);
            if (way.go || to->id == here->id) return way;
            stuck = true;  // no way from here: try from somewhere else
        }
        if (hasGlass_ && here->colour == arena::Colour::cyan) return out;  // across: wait for the others

        if (v.car && other && v.ms >= awayTill_ && !shaky) {
            const V3 to = other->feet + V3{float(rnd() - .5) * 3, float(rnd() - .5) * 3, 0};
            if (under(stage, to, v.ms, true)) return out.go = to, out.mps = 11 + float(rnd()) * 5, nextAt_ = v.ms + 400, out;
        }
        if (v.armed && other && rnd() < .55) {  // nearer, or round them
            const V3 d = other->feet - v.feet;
            const float n = std::max(.1f, flat(d)), k = n > 12 ? 5.f : n < 5 ? -3.f : 0.f, side = rnd() < .5 ? -3.f : 3.f;
            const V3 to = v.feet + V3{d.x / n * k - d.y / n * side, d.y / n * k + d.x / n * side, 0};
            if (const auto *p = under(stage, to, v.ms, false); p && !trouble(stage, *p, v.ms) && !arenaWall(stage, to, v.ms, .5f)) return out.go = to, out;
        }
        if (other && v.shove && !shaky && gap < 9 && rnd() < .6) {
            if (const auto *p = under(stage, other->feet, v.ms, false); p && !trouble(stage, *p, v.ms)) return aimAt(stage, v, other->feet, out);
        }
        to = roam(stage, v, *here, shaky || stuck);
        return to ? aim(stage, v, *here, *to, out) : out;
    }

  private:
    struct Call { arena::Colour colour{}; std::int64_t from{}, till{}; };
    double rnd() { return std::uniform_real_distribution<>(0, 1)(rng_); }
    static float flat(V3 d) { return std::hypot(d.x, d.y); }
    static bool floor(const arena::Piece &p) {
        return p.kind == arena::Kind::tile || p.kind == arena::Kind::slab || p.kind == arena::Kind::floor || p.kind == arena::Kind::ramp;
    }
    static bool trouble(const arena::StageModel &stage, const arena::Piece &p, std::int64_t ms) {
        if (arena::stateAt(p, ms) != arena::State::normal) return true;
        const auto it = stage.pieces().find(p.id);
        return it != stage.pieces().end() && std::any_of(it->second.later.begin(), it->second.later.end(), [&](const auto &l) { return l.state && l.from < ms + 400; });
    }
    static const arena::Piece *under(const arena::StageModel &stage, V3 feet, std::int64_t ms, bool car) {
        for (const auto &[id, e] : stage.pieces())
            if (arena::standsOn(e.piece, feet, ms, .3f, car ? 1.6f : .3f)) return &e.piece;
        return nullptr;
    }
    template <class Fn> const arena::Piece *nearest(const arena::StageModel &stage, const View &v, Fn &&want) const {
        const arena::Piece *best{};
        float at = 1e9f;
        for (const auto &[id, e] : stage.pieces())
            if (const float d = flat(e.piece.at - v.feet); floor(e.piece) && std::abs(e.piece.at.z - v.feet.z) < 1.2f && d < at && arena::solid(arena::stateAt(e.piece, v.ms)) && want(e.piece))
                best = &e.piece, at = d;
        return best;
    }
    /// The next row of glass, a pane that held before if there is one; past the last one the ground on the other side.
    const arena::Piece *pane(const arena::StageModel &stage, const View &v, const arena::Piece &here) {
        std::vector<const arena::Piece *> row;
        float first = 1e9f;
        hasGlass_ = false;
        for (const auto &[id, e] : stage.pieces()) {
            const auto &p = e.piece;
            if (p.kind != arena::Kind::glass) continue;
            hasGlass_ = true;
            if (p.at.y < here.at.y + 1.2f || !arena::solid(arena::stateAt(p, v.ms)) || (here.kind == arena::Kind::glass && std::abs(p.at.x - here.at.x) > 4.f)) continue;
            if (p.at.y < first - .5f) row.clear(), first = p.at.y;
            if (p.at.y < first + .5f) row.push_back(&p);
        }
        if (!hasGlass_ || (here.kind != arena::Kind::glass && here.colour == arena::Colour::cyan)) return nullptr;
        if (row.empty()) return nearest(stage, v, [&](const arena::Piece &p) { return p.at.y > v.feet.y && p.colour == arena::Colour::cyan; });
        const auto known = [](const arena::Piece *p) { return p->colour == arena::Colour::lime; };
        const auto by = [&](const arena::Piece *a, const arena::Piece *b) { return flat(a->at - v.feet) < flat(b->at - v.feet); };
        std::sort(row.begin(), row.end(), by);
        if (const auto it = std::find_if(row.begin(), row.end(), known); it != row.end()) return *it;
        return row[std::size_t(rnd() * .999 * double(std::min<std::size_t>(2, row.size())))];
    }
    const arena::Piece *roam(const arena::StageModel &stage, const View &v, const arena::Piece &here, bool shaky) {
        const float reach = here.kind == arena::Kind::slab || here.kind == arena::Kind::floor ? 14.f : 7.f;
        const arena::Piece *best{};
        double score = -1e9;
        for (const auto &[id, e] : stage.pieces()) {
            const auto &p = e.piece;
            const float d = flat(p.at - v.feet);
            if (!floor(p) || p.id == here.id || d > (v.car ? reach * 2 : reach) || p.at.z - v.feet.z > 1.1f || p.at.z - v.feet.z < -1.5f || trouble(stage, p, v.ms)) continue;
            const double s = rnd() * 6 - (shaky ? d : 0) - flat(p.at) * .06 + (p.at.z - v.feet.z);  // rather to the middle, rather up
            if (s > score) best = &p, score = s;
        }
        return best;
    }
    Does aim(const arena::StageModel &stage, const View &v, const arena::Piece &here, const arena::Piece &to, Does out) {
        const auto q = arena::poseAt(to, v.ms);
        const float room = to.kind == arena::Kind::glass ? .5f : 1.6f;
        if (to.id == here.id) return out;
        return aimAt(stage, v, q.at + V3{float(rnd() - .5) * room, float(rnd() - .5) * room, 0}, out);
    }
    /// On foot as far as there is ground; over a gap no wider than a jump it jumps, over a wider one it stays where it is.
    Does aimAt(const arena::StageModel &stage, const View &v, V3 to, Does out) {
        const V3 d = to - v.feet;
        const float n = flat(d);
        if (n < .2f) return out;
        out.go = to, out.mps = v.car ? 8.f + float(rnd()) * 5 : 4.6f;
        if (v.car) return out;
        const auto ground = [&](float at) {
            const V3 p{v.feet.x + d.x * at / n, v.feet.y + d.y * at / n, v.feet.z};
            return under(stage, p, v.ms, false) || under(stage, p + V3{0, 0, d.z}, v.ms, false);
        };
        const float step = .35f;
        float last = 0;
        for (float at = step; at < n; at += step) {
            if (ground(at)) {
                last = at;
                continue;
            }
            float shore = at;
            while (shore < n && !(ground(shore) && ground(std::min(n, shore + .7f)))) shore += step;  // more than a corner
            if (shore - last > 3.6f) return out.go.reset(), out;
            if (last > 1.f) return out.go = V3{v.feet.x + d.x * (last - .2f) / n, v.feet.y + d.y * (last - .2f) / n, v.feet.z}, nextAt_ = v.ms + std::int64_t(last / out.mps * 1000) + 60, out;  // up to the edge first
            if (const float land = shore + .7f; land < n) out.go = V3{v.feet.x + d.x * land / n, v.feet.y + d.y * land / n, to.z};
            return out.leap = true, nextAt_ = v.ms + 900, out;
        }
        if (std::abs(d.z) > .3f && n < 5.f) out.leap = true;
        return out;
    }

    std::mt19937 rng_;
    std::optional<Call> call_;
    std::int64_t nextAt_{}, handAt_{}, awayTill_{};
    int on_{-1};
    bool fled_{}, hasGlass_{}, saw_{};
};

}  // namespace sixm::client
