#pragma once
// SixM Online apartment doors in the game: the game-free part of walking in and out (tested headless, tests/home_door.cpp).
// home_door_host.inl gives it the game (natives) and draws the prompt, the fade and the door marker.
//
// What a door does (online.home_door, shared/presentation_record.hpp 3 and 15):
//   * At the entrance or at the inside point: the (A) prompt. (A) fades out (450 ms), then the transition loads the
//     destination and places the player there, then fades in. The server's own moves (Let In, Start Inside, Leave
//     Apartment, guests asked to leave, a surveyor's home-try) start the same transition, once per serial while fresh.
//   * Loading, the safe way: the streaming focus moves to the destination (an apartment interior can be far from its
//     door, even high above the city), collision is requested there and must be loaded; going in, the interior must
//     be at the inside point, valid, pinned in memory and ready, be the one the server named (its name hash, when the
//     game reports one: the low 32 bits of murmur64 of its name), and the entity sets the server listed (its furniture)
//     are turned on, all before the player moves. Then the floor: a line probed down from just above the point finds
//     the floor (or, when there is none under it, a floor within 2 m beside it in the same interior) and the player
//     stands 1 m above it (the ped's origin). Without a floor after 3 s the point is used as given. 15 s at most;
//     until then the player has not moved and stays at the door.
//   * Confirming: the player must then stand still near the point (two observations 0.5 s apart, height steady), and
//     going in, be inside an interior. A player who fell (a wrong floor height, a hole) is taken back to the door it
//     came from once (fallback); never twice. Every outcome is one log line with what a surveyor needs to confirm an
//     interior (positions, the interior handle and name hash, the sets turned on, how long it took), and each step
//     going in is logged once: loading, collision loaded, interior found and pinned, ready (its name hash and origin),
//     the floor, the move.
//   * Whatever ends a transition (success, a decline, the character changing, the session ending) clears the
//     streaming focus and unpins the interior.
//   * Pool halls (Spec::table): a player beside the hall's table who did not come in through the door (behind the
//     hall's glass, in the building next door) gets the way in where they stand; a failed entry from there goes back
//     to where they stood, not to the street door.
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>

namespace sixm::door {

struct Pt {
    bool set{};
    double x{}, y{}, z{};
    float heading{};  ///< the game's own heading (radians, as the record carries it)
};

/// What the record says about the door this tick.
struct Spec {
    Pt entrance, inside;
    std::uint32_t interiorHash{};
    std::uint32_t setCount{};
    std::array<std::uint32_t, 16> sets{};
    std::uint32_t moveSerial{}, moveTo{};  ///< moveTo 1 inside, 2 outside
    std::uint64_t moveStamp{};
    /// Going in waits for an interior at the inside point (valid, pinned, ready) and confirms the player stands in one.
    /// false (pool halls, online.pool_door): rooms of the ordinary map, which are no interior; collision is enough.
    bool needInterior{true};
    /// Pool halls: the table the player is near (online.pool.near) when the hall's inside point is beside it. Within
    /// tableRadius of it (2D) and tableHeight of its height, out of the inside point's own prompt and not come in through
    /// this door, the prompt goes in from where the player stands (2026-12-16, ds_4: next to the table behind the
    /// hall's glass, the street door far below). Unset: no such prompt.
    Pt table;
    double tableRadius{10}, tableHeight{3};
    bool usable() const { return entrance.set && inside.set; }
};

/// The local character this tick.
struct Me {
    bool available{};       ///< a live observed character
    bool mayMove{};         ///< control, gameplay camera, on foot, alive, no cutscene (mayMoveLocal)
    std::uint64_t interval{};  ///< the observation interval (a new one: the character changed)
    std::uint64_t sequence{};  ///< the observation's sequence (a new sample)
    double x{}, y{}, z{};
};

enum class Collision { unavailable, waiting, ready };

inline double flat(const Me &m, const Pt &p) { return std::hypot(m.x - p.x, m.y - p.y); }
/// At a door point: within its prompt radius and 2 m of its height.
inline bool atPoint(const Me &m, const Pt &p, double radius = 1.6) {
    return p.set && std::abs(m.z - p.z) < 2.0 && flat(m, p) < radius;
}

/// A street door on the road (0.2.42, 2026-12-16: Banner Hotel's door marker in the middle of the road lane, a
/// car drove onto it): the door goes to the building it faces, on the pavement in front of its wall. Looked at once per
/// door near the player (the game must have the street streamed in). World:
///   bool onRoad(const Pt&, bool &known)          IS_POINT_ON_ROAD (known: the native returned)
///   bool wallAlong(const Pt &from, const Pt &to, Pt &hit)  the first wall or prop on the line (a level probe)
///   bool floorBelow(const Pt &from, double depth, double &z)
/// Along the door's heading first (an apartment's doorstep faces its building), then the other way; 1.2 m in front of
/// the first wall within 20 m, then 2 and 3 m, the first such point with a floor near the door's height and off the
/// road. Nothing found (or not on the road, or the game did not answer): the door stays where the server put it.
struct StreetSnap {
    bool moved{};
    Pt to;               ///< the door on the pavement (moved only)
    double distance{};   ///< how far it moved
    const char *why = "";
};
inline Pt alongHeading(const Pt &p, double heading, double distance) {
    // The game's heading: radians counter-clockwise from north (+y); forward is (-sin, cos).
    Pt out = p;
    out.x = p.x - std::sin(heading) * distance;
    out.y = p.y + std::cos(heading) * distance;
    return out;
}
template <class World> StreetSnap snapOffRoad(World &w, const Pt &door) {
    static constexpr double reach = 20, chest = 1.0, minWall = 1.5, aboveGround = 0.3, heightWindow = 2.5;
    StreetSnap r;
    bool known = false;
    if (!door.set) { r.why = "no door"; return r; }
    const bool road = w.onRoad(door, known);
    if (!known) { r.why = "IS_POINT_ON_ROAD did not return"; return r; }
    if (!road) { r.why = "not on the road"; return r; }
    for (int side = 0; side < 2; ++side) {
        const double heading = double(door.heading) + (side ? 3.14159265358979323846 : 0.0);
        Pt from = door;
        from.z += chest;
        const Pt to = alongHeading(from, heading, reach);
        Pt hit{};
        if (!w.wallAlong(from, to, hit) || !hit.set) continue;
        const double wall = std::hypot(hit.x - from.x, hit.y - from.y);
        if (wall < minWall || wall > reach + 0.5) continue;
        for (const double back : {1.2, 2.0, 3.0}) {
            if (wall - back < 0.5) break;
            Pt c = alongHeading(from, heading, wall - back);
            c.z = from.z + 1.0;
            double floorZ = 0;
            if (!w.floorBelow(c, 1.0 + chest + heightWindow, floorZ) || !std::isfinite(floorZ)) continue;
            if (std::abs(floorZ + aboveGround - door.z) > heightWindow) continue;
            c.z = floorZ + aboveGround;
            bool cKnown = false;
            if (w.onRoad(c, cKnown) || !cKnown) continue;
            c.heading = door.heading;
            r.moved = true;
            r.to = c;
            r.distance = std::hypot(c.x - door.x, c.y - door.y);
            r.why = side ? "the wall behind the doorstep" : "the wall the doorstep faces";
            return r;
        }
    }
    r.why = "no wall with pavement in front of it within 20 m";
    return r;
}

/// The door transition. World gives it the game:
///   Collision collision(const Pt&)       request collision there; loaded?
///   void focus(const Pt&) / clearFocus() the streaming focus
///   int interiorAt(const Pt&)            the interior handle there (0: none yet)
///   bool interiorValid(int), ready(int)  IS_VALID_INTERIOR, IS_INTERIOR_READY
///   void pin(int) / unpin(int)
///   std::uint32_t nameHash(int, Pt &origin)  the interior's name hash (0: the game did not say) and its origin
///   int activateSets(int, const std::uint32_t*, int, int &valid)  turns sets on; returns how many are on after
///   bool floorBelow(const Pt &from, double depth, double &z)  a line probed straight down from `from`: the first
///                                        thing it hits within `depth` m (the map, props); false: nothing
///   bool place(const Pt&)                the player there (teleport protection included); false: the call failed
///   int interiorOfPlayer()               the interior the player is in (0: outside)
///   std::uint32_t roomOfPlayer()         the room the player is in (its key, 0: none)
///   void log(const char*)
template <class World> class Machine {
  public:
    enum class Phase { idle, fadeOut, loading, confirming, fadeIn };
    static constexpr std::uint64_t fadeMs = 450, loadMs = 15000, confirmMs = 3500, settleMs = 500, moveFreshMs = 10000;
    static constexpr std::uint64_t floorWaitMs = 3000, floorRetryMs = 250;
    static constexpr double serverMoveRadius = 25, serverMoveHeight = 8, exitRadius = 80;
    /// The floor: probed from this far above the point down to this far below it; the player stands pedHeight above it.
    static constexpr double floorAbove = 1.0, floorBelow = 2.5, pedHeight = 1.0;
    /// Come in through the door: counts as inside while within this of the inside point (2D) and of its height.
    static constexpr double insideKeepRadius = 30, insideKeepHeight = 4;

    /// The log lines' name ("SixM <tag>: ..."): "home door", "pool door".
    void setTag(const char *tag) { tag_ = tag ? tag : "door"; }
    Phase phase() const { return phase_; }
    bool prompt() const { return prompt_; }
    /// The prompt is the exit (the player stands at the inside point).
    bool promptExit() const { return promptExit_; }
    /// The prompt goes in from beside the table (Spec::table), not from the street door.
    bool promptTable() const { return promptTable_; }
    /// The player came in through this door (or a server move) and is still in the hall or apartment: no near prompt.
    bool inside() const { return inside_; }
    /// How dark the screen is (0..1) during a transition.
    float fade(std::uint64_t now) const {
        if (phase_ == Phase::idle) return 0;
        if (phase_ == Phase::fadeOut) return now <= at_ ? 0.f : std::fmin(1.f, float(now - at_) / float(fadeMs));
        if (phase_ == Phase::fadeIn) return now <= at_ ? 1.f : std::fmax(0.f, 1.f - float(now - at_) / float(fadeMs));
        return 1;
    }
    /// A server move the game has not taken up yet.
    bool movePending(const Spec &s) const { return s.moveSerial && s.moveSerial != moveDone_; }
    /// The last outcome: placed and confirmed where it was going (a fallback to the door is not ok).
    bool lastOk() const { return lastOk_; }
    /// The last entry failed and the player was taken back to the door.
    bool fellBack() const { return fellBack_; }

    /// Ends everything: the character or session went away. Clears focus and pin.
    void reset(World &w) {
        cleanup(w);
        phase_ = Phase::idle;
        prompt_ = promptExit_ = promptTable_ = inside_ = false;
    }
    /// A new session: also forget which server moves were carried out.
    void resetSession(World &w) {
        reset(w);
        moveDone_ = 0;
    }

    /// (A) pressed while the prompt shows. Returns whether a transition started.
    bool press(const Spec &s, const Me &m, std::uint64_t now) {
        if (!prompt_ || phase_ != Phase::idle || !s.usable() || !m.available || !m.mayMove) return false;
        begin(s, m, now, !promptExit_, false, promptTable_);
        return true;
    }

    void step(World &w, const Spec &s, const Me &m, std::uint64_t now) {
        now_ = now;
        spec_ = &s;
        me_ = &m;
        // Once the player moved (confirming, or on the way back after a failed entry) the transition finishes with its own
        // points whatever the door says now: a guest's door turns into their own once the server sees them out.
        const bool moved = phase_ == Phase::confirming || fallback_;
        if (!m.available || (!s.usable() && !moved)) {
            if (phase_ != Phase::idle && phase_ != Phase::fadeIn) end(w, false, "the door or the character went away");
            phase_ = Phase::idle;
            prompt_ = promptExit_ = promptTable_ = false;
            if (!s.usable()) inside_ = false;  // the door went away (a lost observation frame keeps it)
            return;
        }
        if (phase_ == Phase::fadeIn) {
            if (now - at_ >= fadeMs) phase_ = Phase::idle;
            return;
        }
        if (phase_ == Phase::idle) {
            serverMove(w, s, m, now);
            if (phase_ != Phase::idle) return;
            // In the hall or apartment until the player walks far from the inside point or changes floor.
            if (inside_ && (flat(m, s.inside) > insideKeepRadius || std::abs(m.z - s.inside.z) > insideKeepHeight)) inside_ = false;
            const bool atEntrance = atPoint(m, s.entrance), atInside = atPoint(m, s.inside);
            const bool atTable = !atEntrance && !atInside && besideTable(s, m);
            prompt_ = (atEntrance || atInside || atTable) && m.mayMove;
            promptExit_ = atInside;
            promptTable_ = atTable;
            return;
        }
        prompt_ = false;
        if (m.interval != interval_) { end(w, false, "the character changed"); return; }
        // Before the player moved: a changed door (another apartment, moved points) ends the transition.
        if (phase_ != Phase::confirming && !fallback_ && (!same(s.entrance, doorEntrance_) || !same(s.inside, doorInside_))) {
            end(w, false, "the door changed");
            return;
        }
        if (phase_ == Phase::fadeOut) {
            if (!m.mayMove) { end(w, false, "control was taken (cutscene, vehicle, death)"); return; }
            // (A) at a door: the player must still be there; a server move only needs the player near where it began,
            // a press beside the table near where it was pressed.
            if (!atPoint(m, from_, server_ ? 6.0 : fromTable_ ? 3.0 : 1.6)) { end(w, false, "the player walked away from the door"); return; }
            if (now - at_ < fadeMs) return;
            phase_ = Phase::loading;
            at_ = loadingAt_ = now;
        }
        if (phase_ == Phase::loading) { load(w, s, m, now); return; }
        if (phase_ == Phase::confirming) confirm(w, m, now);
    }

  private:
    Phase phase_{Phase::idle};
    const char *tag_ = "home door";
    bool prompt_{}, promptExit_{}, promptTable_{}, inside_{}, fromTable_{}, entering_{}, server_{}, fallback_{}, focused_{}, setsDone_{},
        lastOk_{}, fellBack_{};
    bool needInterior_{true}, collisionSaid_{}, pinnedSaid_{}, readySaid_{}, floorDone_{};
    Pt from_{}, target_{}, doorEntrance_{}, doorInside_{}, origin_{};
    std::uint64_t at_{}, loadingAt_{}, startedAt_{}, interval_{}, placedSequence_{}, settleAt_{}, now_{}, floorSince_{}, floorTried_{};
    double settleZ_{};
    int pinned_{}, interior_{}, setsOn_{}, setsValid_{};
    std::uint32_t moveDone_{}, nameHash_{}, wantHash_{}, setCount_{};
    const Spec *spec_{};
    const Me *me_{};

    static bool same(const Pt &a, const Pt &b) {
        return a.set == b.set && std::abs(a.x - b.x) < 0.01 && std::abs(a.y - b.y) < 0.01 && std::abs(a.z - b.z) < 0.01;
    }
    /// Beside the table the door's hall is for (Spec::table), and not come in through the door.
    bool besideTable(const Spec &s, const Me &m) const {
        return s.table.set && !inside_ && flat(m, s.table) <= s.tableRadius && std::abs(m.z - s.table.z) <= s.tableHeight;
    }
    void begin(const Spec &s, const Me &m, std::uint64_t now, bool entering, bool server, bool fromTable = false) {
        entering_ = entering;
        server_ = server;
        fromTable_ = fromTable && entering;
        fallback_ = setsDone_ = fellBack_ = false;
        doorEntrance_ = s.entrance;
        doorInside_ = s.inside;
        from_ = server || fromTable_ ? Pt{true, m.x, m.y, m.z, 0} : entering ? s.entrance : s.inside;
        target_ = entering ? s.inside : s.entrance;
        wantHash_ = s.interiorHash;
        setCount_ = s.setCount;
        needInterior_ = s.needInterior;
        interval_ = m.interval;
        phase_ = Phase::fadeOut;
        at_ = startedAt_ = now;
        interior_ = setsOn_ = setsValid_ = 0;
        nameHash_ = 0;
        origin_ = {};
        collisionSaid_ = pinnedSaid_ = readySaid_ = floorDone_ = false;
        floorSince_ = floorTried_ = 0;
        prompt_ = promptExit_ = promptTable_ = false;
    }
    double seconds(std::uint64_t since) const { return double(now_ - since) / 1000.0; }
    /// The floor at the inside point: under it, else within 2 m beside it (in the same interior when one is needed).
    /// Returns the standing point (1 m above the floor) in `out`.
    bool findFloor(World &w, Pt &out, double &floorZ, double &aside) {
        static constexpr double ring[][2] = {{0, 0},        {1, 0},       {0, 1},        {-1, 0},       {0, -1},
                                             {0.7, 0.7},    {-0.7, 0.7},  {-0.7, -0.7},  {0.7, -0.7},   {2, 0},
                                             {0, 2},        {-2, 0},      {0, -2},       {1.4, 1.4},    {-1.4, 1.4},
                                             {-1.4, -1.4},  {1.4, -1.4}};
        for (const auto &d : ring) {
            Pt from = target_;
            from.x += d[0];
            from.y += d[1];
            from.z += floorAbove;
            double z = 0;
            if (!w.floorBelow(from, floorAbove + floorBelow, z) || !std::isfinite(z)) continue;
            Pt at = target_;
            at.x = from.x;
            at.y = from.y;
            at.z = z + pedHeight;
            if (needInterior_ && interior_ && (d[0] != 0 || d[1] != 0) && w.interiorAt(at) != interior_) continue;
            out = at;
            floorZ = z;
            aside = std::hypot(d[0], d[1]);
            return true;
        }
        return false;
    }
    void serverMove(World &w, const Spec &s, const Me &m, std::uint64_t now) {
        if (!s.moveSerial || s.moveSerial == moveDone_) return;
        char line[200];
        if (!s.moveStamp || now < s.moveStamp || now - s.moveStamp > moveFreshMs) {
            moveDone_ = s.moveSerial;
            std::snprintf(line, sizeof line, "SixM %s: server move %s not carried out within %llu s", tag_,
                          s.moveTo == 1 ? "inside" : "outside", static_cast<unsigned long long>(moveFreshMs / 1000));
            w.log(line);
            return;
        }
        if (!m.mayMove) return;  // waits (a fade, a cutscene) while the move is fresh
        moveDone_ = s.moveSerial;
        if (s.moveTo == 1) {
            if (atPoint(m, s.inside, 3)) return;  // already in
            if (flat(m, s.entrance) > serverMoveRadius || std::abs(m.z - s.entrance.z) > serverMoveHeight) {
                std::snprintf(line, sizeof line, "SixM %s: server move inside declined: %.0f m from the door", tag_, flat(m, s.entrance));
                w.log(line);
                return;
            }
            begin(s, m, now, true, true);
        } else if (s.moveTo == 2) {
            if (flat(m, s.inside) > exitRadius) {
                std::snprintf(line, sizeof line, "SixM %s: server move outside declined: %.0f m from the inside point", tag_,
                              flat(m, s.inside));
                w.log(line);
                return;
            }
            begin(s, m, now, false, true);
        } else return;
        std::snprintf(line, sizeof line, "SixM %s: the server moves the player %s", tag_, entering_ ? "inside" : "out");
        w.log(line);
    }
    void load(World &w, const Spec &s, const Me &m, std::uint64_t now) {
        if (!fallback_ && !m.mayMove) { end(w, false, "control was taken while loading"); return; }
        char line[300];
        if (now - loadingAt_ >= loadMs) {
            if (entering_ && needInterior_ && !interior_)
                std::snprintf(line, sizeof line, "no ready interior at the inside point (%.2f, %.2f, %.2f) within %llu s (last handle %d)",
                              target_.x, target_.y, target_.z, static_cast<unsigned long long>(loadMs / 1000), pinned_);
            else
                std::snprintf(line, sizeof line, "%s did not load within %llu s",
                              entering_ ? (needInterior_ ? "the apartment" : "the inside point") : "the street at the door",
                              static_cast<unsigned long long>(loadMs / 1000));
            end(w, false, line);
            return;
        }
        if (!focused_) {
            w.focus(target_);
            focused_ = true;
            std::snprintf(line, sizeof line, "SixM %s: %s: loading %s (%.2f, %.2f, %.2f)", tag_,
                          fromTable_ && !fallback_ ? "going in from beside the table" : entering_ ? "going in" : "going out",
                          entering_ ? "the inside point" : fallback_ && fromTable_ ? "where the player stood" : "the street door",
                          target_.x, target_.y, target_.z);
            w.log(line);
        }
        const auto c = w.collision(target_);
        if (c == Collision::unavailable) { end(w, false, "the collision query is unavailable"); return; }
        if (c == Collision::waiting) return;
        if (!collisionSaid_) {
            collisionSaid_ = true;
            std::snprintf(line, sizeof line, "SixM %s: collision loaded at the %s after %.1f s", tag_,
                          entering_ ? "inside point" : "street door", seconds(loadingAt_));
            w.log(line);
        }
        if (entering_ && needInterior_) {
            const int id = w.interiorAt(target_);
            if (!id || !w.interiorValid(id)) return;  // not streamed in yet
            if (pinned_ != id) {
                if (pinned_) w.unpin(pinned_);
                w.pin(id);
                pinned_ = id;
                if (!pinnedSaid_) {
                    pinnedSaid_ = true;
                    std::snprintf(line, sizeof line, "SixM %s: interior %d found at the inside point after %.1f s; pinned, waiting until it is ready",
                                  tag_, id, seconds(loadingAt_));
                    w.log(line);
                }
            }
            if (!w.ready(id)) return;
            interior_ = id;
            if (!readySaid_) {
                readySaid_ = true;
                nameHash_ = w.nameHash(id, origin_);
                const char *verdict = !s.interiorHash ? "the server named none"
                                      : !nameHash_    ? "the game gave no name"
                                      : nameHash_ == s.interiorHash ? "the apartment's"
                                                                    : "NOT the apartment's";
                std::snprintf(line, sizeof line, "SixM %s: interior %d ready after %.1f s: name 0x%08X (%s, wanted 0x%08X), origin %.2f, %.2f, %.2f",
                              tag_, id, seconds(loadingAt_), unsigned(nameHash_), verdict, unsigned(s.interiorHash), origin_.x, origin_.y,
                              origin_.z);
                w.log(line);
            }
            if (s.interiorHash && nameHash_ && nameHash_ != s.interiorHash) {
                std::snprintf(line, sizeof line, "the interior at the inside point is 0x%08X, not the apartment's 0x%08X",
                              unsigned(nameHash_), unsigned(s.interiorHash));
                end(w, false, line);
                return;
            }
            if (!setsDone_) {
                setsDone_ = true;
                setsValid_ = 0;
                setsOn_ = s.setCount ? w.activateSets(id, s.sets.data(), int(s.setCount), setsValid_) : 0;
            }
        }
        if (entering_ && !floorDone_) {
            if (!floorSince_) floorSince_ = now;
            if (floorTried_ && now - floorTried_ < floorRetryMs) return;
            floorTried_ = now;
            Pt at{};
            double floorZ = 0, aside = 0;
            if (findFloor(w, at, floorZ, aside)) {
                floorDone_ = true;
                if (aside > 0)
                    std::snprintf(line, sizeof line,
                                  "SixM %s: no floor under the inside point; floor %.2f found %.1f m beside it: standing at %.2f, %.2f, %.2f",
                                  tag_, floorZ, aside, at.x, at.y, at.z);
                else
                    std::snprintf(line, sizeof line, "SixM %s: floor %.2f under the inside point (%.2f m below it): standing at %.2f, %.2f, %.2f",
                                  tag_, floorZ, target_.z - floorZ, at.x, at.y, at.z);
                w.log(line);
                target_ = at;
            } else if (now - floorSince_ < floorWaitMs) {
                return;
            } else {
                floorDone_ = true;
                std::snprintf(line, sizeof line,
                              "SixM %s: no floor found within %.1f m under the inside point or 2 m beside it in %llu s: placing at the point as given",
                              tag_, floorBelow, static_cast<unsigned long long>(floorWaitMs / 1000));
                w.log(line);
            }
        }
        std::snprintf(line, sizeof line, "SixM %s: moving the player %s to %.2f, %.2f, %.2f (%.1f s after the press)", tag_,
                      entering_ ? "in" : "out", target_.x, target_.y, target_.z, seconds(startedAt_));
        w.log(line);
        if (!w.place(target_)) { end(w, false, "the game refused the placement"); return; }
        phase_ = Phase::confirming;
        at_ = now;
        placedSequence_ = m.sequence;
        settleAt_ = 0;
    }
    void confirm(World &w, const Me &m, std::uint64_t now) {
        if (m.sequence > placedSequence_) {
            const double dz = m.z - target_.z;
            const bool there = flat(m, target_) <= 1.0 && dz >= -3.0 && dz <= 1.0;
            const bool inInterior = !entering_ || !needInterior_ || w.interiorOfPlayer() != 0;
            if (there && inInterior) {
                if (!settleAt_ || std::abs(m.z - settleZ_) > 0.25) { settleAt_ = now; settleZ_ = m.z; }
                else if (now - settleAt_ >= settleMs) { end(w, true, nullptr); return; }
            } else settleAt_ = 0;
        }
        if (now - at_ < confirmMs) return;
        if (entering_ && !fallback_) {
            // Not standing in the apartment (fell through, a wall, no interior): back to the door it came from.
            char line[220];
            std::snprintf(line, sizeof line,
                          "SixM %s: not standing inside 3.5 s after placement (now %.2f, %.2f, %.2f; interior %d); back to the door", tag_,
                          m.x, m.y, m.z, w.interiorOfPlayer());
            w.log(line);
            fallback_ = fellBack_ = true;
            entering_ = false;
            target_ = fromTable_ ? from_ : doorEntrance_;  // back where the press was: beside the table, or the street door
            phase_ = Phase::loading;
            loadingAt_ = now;
            collisionSaid_ = false;
            if (focused_) { w.clearFocus(); focused_ = false; }
            if (pinned_) { w.unpin(pinned_); pinned_ = 0; }
            return;
        }
        end(w, false, "the placement was not observed");
    }
    void cleanup(World &w) {
        if (focused_) { w.clearFocus(); focused_ = false; }
        if (pinned_) { w.unpin(pinned_); pinned_ = 0; }
    }
    void end(World &w, bool ok, const char *why) {
        cleanup(w);
        lastOk_ = ok && !fallback_;
        if (ok) inside_ = entering_ && !fallback_;  // in through the door; out (or back after a failed entry): outside
        phase_ = Phase::fadeIn;
        at_ = now_;
        const Me m = me_ ? *me_ : Me{};
        const double took = double(now_ - startedAt_) / 1000.0;
        char line[400];
        if (ok && fallback_) {
            std::snprintf(line, sizeof line, "SixM %s: back at the door after a failed entry (%.2f, %.2f, %.2f); %.1f s", tag_, m.x, m.y,
                          m.z, took);
        } else if (ok && entering_ && !needInterior_) {
            std::snprintf(line, sizeof line,
                          "SixM %s: placement observed inside: at %.2f, %.2f, %.2f (target %.2f, %.2f, %.2f); a room of the map, no "
                          "interior needed (the player's interior %d, room 0x%08X); %.1f s",
                          tag_, m.x, m.y, m.z, target_.x, target_.y, target_.z, w.interiorOfPlayer(), unsigned(w.roomOfPlayer()), took);
        } else if (ok && entering_) {
            std::snprintf(line, sizeof line,
                          "SixM %s: placement observed inside: at %.2f, %.2f, %.2f (target %.2f, %.2f, %.2f); interior %d name "
                          "0x%08X (wanted 0x%08X%s), room 0x%08X; entity sets on %d of %u (valid %d); %.1f s",
                          tag_, m.x, m.y, m.z, target_.x, target_.y, target_.z, interior_, unsigned(nameHash_), unsigned(wantHash_),
                          !nameHash_ ? ", the game gave no name" : nameHash_ == wantHash_ ? ", matches" : "", unsigned(w.roomOfPlayer()),
                          setsOn_, unsigned(setCount_), setsValid_, took);
        } else if (ok) {
            std::snprintf(line, sizeof line, "SixM %s: placement observed outside at %.2f, %.2f, %.2f; %.1f s", tag_, m.x, m.y, m.z, took);
        } else {
            std::snprintf(line, sizeof line, "SixM %s: transition %s declined: %s%s", tag_, entering_ ? "in" : "out", why ? why : "",
                          fallback_ ? " (after a failed entry: the player may not be at the door)" : "");
        }
        w.log(line);
        fallback_ = false;
    }
};

}  // namespace sixm::door
