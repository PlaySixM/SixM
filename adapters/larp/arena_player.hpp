#pragma once
// SixM Arcade: the player of this game on the way into an arena, in it, and out again, whatever ends it. Knows no native:
// Body does what it says (arena_host.inl) or notes it (tests/arena_game_tests.cpp, where every way out has a test).
//
// Body: bool there();                          the player's character can be moved
//       bool dead();  void revive();
//       V3 feet();  float heading();           world, clockwise
//       bool put(V3 feet, float heading);      the character, or the car it drives, stands there now
//       void hold(bool);                       cannot move, may look around; the car they drive as well
//       bool ground();                         the world round the player is loaded
//       void focus(const V3 *);                the game loads round this place; nullptr: round the player again
//       void watch(bool);                      out of sight and out of reach, the camera goes to the others
#include "../../shared/arena_wire.hpp"
#include <cmath>
#include <cstdint>
#include <optional>
#include <set>

namespace sixm::larp {

class ArenaPlayer {
  public:
    static constexpr std::uint64_t nearMs = 4000,  ///< the stage does not come at a distance: the held player goes there
        againMs = 300, groundMs = 10000, clockMs = 10000,
        noGroundMs = 30000;  ///< a slow disk: let go without ground under them they fall through the map
    static constexpr float thereM = 2.5f;

    // ---- what the server says ----
    void stage(const arena::wire::Stage &s) {
        arena_ = s.arena, frame_ = s.frame;
        todo_.reset(), until_ = 0, rebuilt_ = false, watching_ = false;
        // Someone who comes from another arena stays held where they are until the first place of this one.
        if (inside_) moving_ = true;
    }
    void built(const arena::wire::Built &b) { rebuilt_ = rebuilt_ || (b.replace && inside_ && !moving_); }
    template <class Body> void place(const arena::wire::Place &p, std::uint64_t now, Body &body) {
        if (p.arena != arena_ || !arena_) return;
        if (!inside_) {
            if (!p.enter) return;
            if (!landing_ || !home_) home_.reset(), homeless_ = true;  // on the way out of one into the next: home stays what it was
            landing_ = false, inside_ = true;
            if (body.there()) settle(body);
        }
        todo_ = p, since_ = now, tried_ = 0;
        until_ = p.frozenUntil, untilSince_ = now;
        moving_ = true, watching_ = false;
    }
    void freeze(const arena::wire::Freeze &f) {
        if (f.arena == arena_) until_ = f.on ? arena::wire::untilTold : 0;
    }
    void spectate(const arena::wire::Spectate &s) {
        if (s.arena == arena_) watching_ = s.on && inside_;
    }
    void leave(const arena::wire::Leave &l, std::uint64_t now) {
        if (l.arena == arena_ || !l.arena) out(Spot{l.back, l.heading}, now);
    }
    /// Every end nobody announced: the connection, the client, the resource, story mode. `home`: put the player back where
    /// they were; false when somebody else (leave_host.inl) puts them somewhere.
    void lost(std::uint64_t now, bool home = true) { out(home ? home_ : std::nullopt, now); }

    // ---- every frame ----
    /// standing: the last build stands and is solid (ArenaStands::standing). at(serial): the player stands at that place.
    template <class Body, class At> void step(std::uint64_t now, bool clockKnown, std::int64_t ms, bool standing, Body &body, At &&at) {
        if (standing) rebuilt_ = false;
        if (!body.there()) {
            fresh_ = true;  // the next one may be a new body: what was done to the old one is done to it as well
            return;
        }
        if (landing_) return land(now, body);
        if (inside_) settle(body);
        if (!inside_) {
            hold(body, false), watch(body, false), focus(body, nullptr);
            return;
        }
        if (todo_) {
            hold(body, true);
            const arena::V3 to = frame_.toWorld(todo_->at);
            if (!standing) {
                focus(body, &to);
                if (now - since_ < nearMs || early_ == todo_->serial + 1) return;
                early_ = todo_->serial + 1;  // from near by the game takes the objects for sure; nobody falls, they are held
                body.put(to, arena::wire::worldHeading(frame_, todo_->heading));
                return;
            }
            if (body.dead()) body.revive();
            watch(body, false);
            const arena::V3 d = body.feet() - to;
            if (tried_ && std::hypot(d.x, d.y, d.z) <= thereM) {
                at(todo_->serial);
                todo_.reset(), moving_ = false, tried_ = 0;
                focus(body, nullptr);
            } else if (!tried_ || now - tried_ >= againMs) {
                body.put(to, arena::wire::worldHeading(frame_, todo_->heading));
                tried_ = now;
            }
            return;
        }
        if (watching_ && body.dead()) body.revive();  // out of the game, not lying about in it
        watch(body, watching_);
        const bool wait = until_ < 0 || (until_ > 0 && (clockKnown ? ms < until_ : now - untilSince_ < clockMs));
        hold(body, moving_ || rebuilt_ || wait || watching_);
    }

    std::uint32_t arena() const { return arena_; }
    const arena::Frame &frame() const { return frame_; }
    bool inside() const { return inside_; }
    bool busy() const { return inside_ || landing_; }
    /// In the game and free to do something: keys count, pieces throw.
    bool playing() const { return inside_ && !moving_ && !watching_; }
    bool held() const { return held_; }
    bool watching() const { return watching_; }
    bool settled() const { return inside_ && !todo_ && !moving_; }

  private:
    struct Spot {
        arena::V3 at{};
        float heading{};
    };
    void out(std::optional<Spot> to, std::uint64_t now) {
        const bool was = inside_;
        arena_ = 0, inside_ = moving_ = rebuilt_ = watching_ = false, until_ = 0, todo_.reset();
        if (!was) {  // never got in: they still stand where they were
            if (landing_ && !to) to_.reset();  // on the way back, and somebody else takes over
            return;
        }
        to_ = to, landing_ = true, since_ = now, tried_ = 0;
    }
    /// Home is where the character is before the arena moves it; without a character there is no such place yet.
    template <class Body> void settle(Body &body) {
        if (!homeless_) return;
        homeless_ = false;
        if (const arena::V3 at = body.feet(); at.x != 0 || at.y != 0 || at.z != 0) home_ = {at, body.heading()};
    }
    template <class Body> void land(std::uint64_t now, Body &body) {
        watch(body, false), focus(body, nullptr);
        if (!to_) return done(body);
        hold(body, true);
        if (body.dead()) body.revive();
        if (!tried_) since_ = now;  // the time without a character does not count
        const arena::V3 d = body.feet() - to_->at;
        const bool there = tried_ && std::hypot(d.x, d.y) <= thereM && std::abs(d.z) <= 4;
        if (!there && (!tried_ || now - tried_ >= againMs)) body.put(to_->at, to_->heading), tried_ = now;
        const bool ground = body.ground();
        if ((there && now - since_ >= againMs && ground) || now - since_ >= (ground ? groundMs : noGroundMs)) done(body);
    }
    template <class Body> void done(Body &body) {
        landing_ = homeless_ = false, home_.reset(), to_.reset();
        hold(body, false);
    }
    template <class Body> void hold(Body &body, bool on) {
        if (on || held_) body.hold(on);  // said again every frame: a new car, a task of the game
        held_ = on;
    }
    template <class Body> void watch(Body &body, bool on) {
        if (on != watched_ || (on && fresh_)) body.watch(on);
        watched_ = on, fresh_ = false;
    }
    template <class Body> void focus(Body &body, const arena::V3 *at) {
        if (at || focused_) body.focus(at);
        focused_ = at != nullptr;
    }

    std::uint32_t arena_{};
    arena::Frame frame_{};
    std::optional<Spot> home_, to_;
    std::optional<arena::wire::Place> todo_;
    std::int64_t until_{};
    std::uint64_t since_{}, tried_{}, untilSince_{};
    std::uint64_t early_{};
    bool homeless_{};  ///< in, and home is not known yet
    bool inside_{}, landing_{}, moving_{}, rebuilt_{}, watching_{};
    bool held_{}, watched_{}, focused_{}, fresh_{};
};

/// The bodies this game made invisible: whoever only watches. One that cannot be reached when it should be seen again (far
/// away, not loaded) is tried until it can; it may be the same body that comes back. see(entity, on): true when it was done.
class ArenaHidden {
  public:
    template <class See> void step(const std::set<std::uint64_t> &want, See &&see) {
        for (const auto entity : hidden_)
            if (!want.contains(entity)) back_.insert(entity);
        hidden_ = want;
        std::erase_if(back_, [&](std::uint64_t entity) { return want.contains(entity) || see(entity, true); });
        while (back_.size() > 256) back_.erase(back_.begin());  // the oldest: they left the server long ago
        for (const auto entity : hidden_) (void)see(entity, false);
    }
    bool any() const { return !hidden_.empty(); }
    std::size_t waiting() const { return back_.size(); }

  private:
    std::set<std::uint64_t> hidden_, back_;
};

/// A key of the arena: once for each press, never one held since before, not while something else has the keyboard.
class ArenaKey {
  public:
    bool pressed(bool down, bool free, std::uint64_t now) {
        const bool was = std::exchange(down_, down);
        if (!free) armed_ = false;
        if (!down) armed_ = free;
        if (!down || was || !free || !armed_ || now - last_ < 200) return false;
        last_ = now;
        return true;
    }

  private:
    bool down_{true}, armed_{};
    std::uint64_t last_{};
};

/// Whom a shove meets: the nearest one in front, 2.4 m and 50 degrees to each side; the server checks it again.
/// f(entity, feet) for every other player of the arena through `each`.
inline constexpr float shoveReach = 2.4f;
template <class Each> std::uint64_t shoveTarget(arena::V3 me, float headingClockwise, Each &&each) {
    std::uint64_t best = 0;
    float bestD = shoveReach;
    const float r = headingClockwise * std::numbers::pi_v<float> / 180.f, fx = std::sin(r), fy = std::cos(r);
    each([&](std::uint64_t entity, arena::V3 at) {
        const auto d = at - me;
        const float flat = std::hypot(d.x, d.y);
        if (!entity || std::abs(d.z) > 1.5f || flat >= bestD) return;
        if (flat > .4f && (d.x * fx + d.y * fy) / flat < .64f) return;
        best = entity, bestD = flat;
    });
    return best;
}

}  // namespace sixm::larp
