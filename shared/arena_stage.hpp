#pragma once
// SixM Arcade: a stage as it is told piece by piece (shared/arena_wire.hpp). The server and every game keep one and feed it
// the same messages, so all of them have the same piece in the same state at the same place at the same time. Pure, no
// clock (tests/arena_wire_tests.cpp).
//
// A change or a motion may begin later. Until then the piece goes on as before; several may wait. A new one takes the place
// of those of its own sort (state, colour, motion) that wait for the same time or a later one: the last word counts.
// A motion begins where the piece stands at that moment, so a second move goes on from the first and nothing jumps.
#include "shared/arena_wire.hpp"
#include <map>

namespace sixm::arena {

/// The piece as if it had stood still where it is at `ms`: what a new motion starts from.
inline void settle(Piece &p, std::int64_t ms) {
    const Pose q = poseAt(p, ms);
    p.at = q.at, p.yaw = q.yaw, p.pitch = q.pitch, p.roll = q.roll;
    p.motion = {};
}

class StageModel {
  public:
    struct Later {
        std::int64_t from{};
        std::optional<State> state;
        std::optional<Colour> colour;
        std::optional<Motion> motion;
    };
    struct Entry {
        Piece piece;
        std::vector<Later> later;  ///< by time
    };

    /// What was sent of a build; it counts when it is built.
    void add(const wire::Pieces &m) {
        if (m.build != building_) aside_.clear(), building_ = m.build;
        for (const auto &p : m.pieces)
            if (aside_.size() < maxPieces) aside_.push_back(p);
    }
    /// False: pieces are missing (never on one connection; the stage stays as it was).
    bool built(const wire::Built &m) {
        std::vector<Piece> list;
        if (m.build == building_) list = std::move(aside_);
        aside_.clear();
        std::map<std::uint16_t, Entry> next = m.replace ? std::map<std::uint16_t, Entry>{} : pieces_;
        for (const auto &p : list) next[p.id] = {p, {}};
        if (next.size() != m.total) return false;
        pieces_ = std::move(next), build_ = m.build;
        return true;
    }
    void change(const wire::Change &m) {
        each(m.which, [&](Entry &e) {
            put(e, {m.from, m.state, m.colour, std::nullopt});
        });
    }
    void move(const wire::Move &m) {
        each(m.which, [&](Entry &e) { put(e, {m.motion.from, std::nullopt, std::nullopt, m.motion}); });
    }
    /// Carries out what is due; call it with the clock before reading pieces. A clock that steps back a little is fine.
    void advance(std::int64_t ms) {
        for (auto &[id, e] : pieces_) due(e, ms);
    }
    void clear() { pieces_.clear(), aside_.clear(), build_ = building_ = 0; }

    std::uint32_t build() const { return build_; }  ///< the last one built, 0: none
    const std::map<std::uint16_t, Entry> &pieces() const { return pieces_; }
    const Piece *find(std::uint16_t id) const {
        const auto it = pieces_.find(id);
        return it == pieces_.end() ? nullptr : &it->second.piece;
    }

    static void due(Entry &e, std::int64_t ms) {
        std::size_t n = 0;
        for (; n < e.later.size() && e.later[n].from <= ms; ++n) apply(e.piece, e.later[n]);
        if (n) e.later.erase(e.later.begin(), e.later.begin() + std::ptrdiff_t(n));
    }

  private:
    static void apply(Piece &p, const Later &l) {
        if (l.state) p.before = p.state, p.state = *l.state, p.stateFrom = l.from;
        if (l.colour) p.colour = *l.colour;
        if (l.motion) {
            settle(p, l.from);
            p.motion = *l.motion, p.motion.was = {};
            if (p.motion.type == Motion::Type::tilt) p.motion.was = {p.pitch, p.roll, 0}, p.pitch = p.roll = 0;  // `by` is the whole lean
            if (p.motion.type == Motion::Type::none) p.motion = {};
        }
    }
    void put(Entry &e, Later l) {
        for (auto &o : e.later)
            if (o.from >= l.from) {
                if (l.state) o.state.reset();
                if (l.colour) o.colour.reset();
                if (l.motion) o.motion.reset();
            }
        std::erase_if(e.later, [](const Later &o) { return !o.state && !o.colour && !o.motion; });
        if (e.later.size() >= wire::maxPending) apply(e.piece, e.later.front()), e.later.erase(e.later.begin());
        const auto at = std::find_if(e.later.begin(), e.later.end(), [&](const Later &o) { return o.from > l.from; });
        e.later.insert(at, l);
    }
    template <class Fn> void each(const wire::Which &w, Fn &&fn) {
        if (w.all) {
            for (auto &[id, e] : pieces_) fn(e);
            return;
        }
        for (const auto id : w.ids)
            if (const auto it = pieces_.find(id); it != pieces_.end()) fn(it->second);
    }
    std::map<std::uint16_t, Entry> pieces_;
    std::vector<Piece> aside_;
    std::uint32_t building_{}, build_{};
};

}  // namespace sixm::arena
