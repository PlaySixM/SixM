#pragma once
// 0.2.43 teleport prewarm, the game side (2026-12-18).
// Pure rules; vicehook_callback.cpp draws it.
//
// Whatever moved the player (the F8 menu's Teleport to Waypoint, Locations and Go to Coordinates, Teleport to Player, an
// apartment door, the game's own respawn), the game module sees the player's position jump. The screen goes dark at
// once and stays dark until the destination is ready:
//   * the game reports the collision around the player loaded and the player has stopped moving (the menu holds the
//     player at several heights over the spot while the ground streams in, then lets go);
//   * most of the server's people and cars there (the client told the server the destination: shared/prewarm.hpp) were
//     created and placed: at least liveWanted, and twice as many as are still being created; after sparseAfterMs fewer than
//     liveWanted will do (a quiet street, water). Not all of them: the server goes on adding to a street for ten seconds
//     and more, so somebody was being created whenever the limit came (twice on 12-24: 20 and 15 live, 2 and
//     3 being created);
//   * at least minHoldMs passed (the server's first batch takes a step and a round trip).
// maxHoldMs ends it whatever happens (a laggy client, a server without population, a lost reply): the teleport always
// finishes.
//
// 0.2.47, a placement by the server (joining, the place after a death: SharedSpawn, PlaceWatch below): the screen goes dark
// when the placement starts, not when the street's records arrive, and stays dark in one go until the player stands there,
// is dressed (Dress) and the street is ready. Loading the place has a limit of its own (maxPlaceMs); maxHoldMs counts from
// the arrival, and is cut so that the whole black is maxBlackMs (with leastHoldMs for the clothes and the ground of a late
// arrival). The first shared lot then raises no curtain of its own: one placement, one dark screen.
//
// Then the picture fades back in over fadeInMs; meanwhile new people and cars skip their own fade-in
// (NpcHost/TrafficHost: curtainHeld()), so they are already standing there when the screen clears.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace sixm::larp::curtain {

inline constexpr float jumpM = 40.f;                  ///< a horizontal move this far between two frames...
inline constexpr float jumpMps = 150.f;               ///< ...faster than this: a teleport (no car, no fall is that fast)
inline constexpr std::uint64_t minHoldMs = 1200, maxHoldMs = 6000, sparseAfterMs = 3500, fadeInMs = 450;
inline constexpr std::uint64_t settleMs = 500;        ///< the player still (within settleM) this long
inline constexpr float settleM = 3.f;
inline constexpr float readyRadiusM = 120.f;
inline constexpr unsigned liveWanted = 6;
inline constexpr std::uint64_t maxPlaceMs = 15000;    ///< a placement that is still loading its place: the screen clears
inline constexpr std::uint64_t maxBlackMs = 10000;    ///< the same once the place is loaded, and the whole black of a placement
inline constexpr std::uint64_t leastHoldMs = 2500;    ///< ...but this long after the place was loaded, and after the arrival
inline constexpr std::uint64_t gapMs = 700;           ///< a new body (the saved look) is no player for about 0.1 s
inline constexpr std::uint64_t doorWaitMs = 3500;     ///< Start Inside: the server moves the player in 2 to 2.5 s after the door

/// Enough of the near street stands there to look at.
inline bool mostlyThere(unsigned live, unsigned pending) { return live && live >= 2 * pending; }

/// The player's clothes. unknown: the server has not said which look yet.
enum class Dress { done, waiting, unknown };

/// The placement under way, from its first loading frame until the player is seen at the place. A setter that returned can
/// leave the player where they were (12-24): the module sets again (place_readback.hpp), which is the same placement.
struct Placing {
    bool on{}, joining{};  ///< joining: this session has not placed the player yet
    float distance{};      ///< from the player to the place
    bool loading{true};    ///< the place loads; false: it is loaded, and the player is being put there
};
class PlaceWatch {
  public:
    static constexpr std::uint64_t awaitMs = 8000;
    static constexpr float nearM = 15.f;
    /// Every step of the job that nothing blocks.
    void run(std::uint64_t session, float x, float y, float z, bool loading = true) {
        on_ = true, awaiting_ = false, loading_ = loading;
        session_ = session, x_ = x, y_ = y, z_ = z;
    }
    /// `seen`: the player was read at the place already; they may have moved on since.
    void submitted(std::uint64_t now, bool seen = false) { awaiting_ = on_, looked_ = false, seen_ = seen, since_ = now; }
    /// Declined, cancelled, or something else has the player (a cutscene).
    void stop() { on_ = false; }
    Placing look(std::uint64_t now, float x, float y, float z) {
        if (!on_) return {};
        const float d = std::hypot(x - x_, y - y_);
        if (awaiting_ && looked_ && (seen_ || (d <= nearM && std::abs(z - z_) <= nearM))) {
            on_ = false;
            placed_ = session_;
            return {};
        }
        if (awaiting_ && now - since_ >= awaitMs) {
            on_ = false;
            return {};
        }
        looked_ = true;
        return {true, session_ != placed_, d, loading_};
    }

  private:
    bool on_{}, awaiting_{}, looked_{}, seen_{}, loading_{true};
    std::uint64_t session_{}, placed_{}, since_{};
    float x_{}, y_{}, z_{};
};

/// What the game says this frame.
struct Input {
    std::uint64_t now{};
    bool available{};          ///< a live player character
    float x{}, y{}, z{};       ///< the player, native frame
    bool collisionLoaded{};    ///< HAS_COLLISION_LOADED_AROUND_ENTITY
    bool population{};         ///< the server sends people or cars to this game (its records are there)
    bool interior{};           ///< the player is inside an interior (no street to wait for)
    unsigned pending{};        ///< server people and cars within readyRadiusM not live yet (being created)
    unsigned live{};           ///< ...live there (created and placed)
    std::uint64_t parkingSession{};
    bool parkingReady{}; // near shared lot, with all nearby cars presented
    bool parkingSurvey{}; // four locally sampled empty spaces, with car prewarm offered
    bool parkingArrival{}; // first authorised shared lot, while on foot
    Placing place{};       ///< the server's placement
    bool dark{};           ///< the death curtain is up: the placement goes on under this one, however near
    bool admitted{};       ///< the server let the player in
    Dress dress{Dress::done};
    bool homeDoor{};       ///< the player stands at their home's door
    bool doorFading{};     ///< a door fades to black: it takes over from here
};

enum class Phase { idle, holding, fadingIn };
enum class Why { none, ready, sparse, interior, noPopulation, timeout };

inline const char *text(Why w) {
    switch (w) {
    case Why::ready: return "ready";
    case Why::sparse: return "sparse street";
    case Why::interior: return "interior";
    case Why::noPopulation: return "no server population";
    case Why::timeout: return "timeout";
    default: return "-";
    }
}

class Curtain {
  public:
    /// One frame. Returns how dark the screen is (0..1).
    float step(const Input &in) {
        began_ = ended_ = arrived_ = false;
        if (!in.available && phase_ == Phase::holding) {
            if (!gapFrom_) gapFrom_ = in.now;
            if (in.now - gapFrom_ < gapMs) return 1.f;
        }
        if (in.available) gapFrom_ = 0;
        if (!in.available) {  // no character (loading, a cutscene): nothing to hold, nothing to fade
            have_ = false;
            if (phase_ == Phase::holding) end(in.now, Why::timeout);
            phase_ = Phase::idle;  // no picture to hold: never a dark screen without a character
            return 0.f;
        }
        const float dxy = have_ ? std::hypot(in.x - lx_, in.y - ly_) : 0.f;
        const float dt = have_ && in.now > lt_ ? float(in.now - lt_) / 1000.f : 0.f;
        const bool jump = have_ && dxy > jumpM && (dt <= 0.f || dxy / dt > jumpMps);
        // Settling: the player has stayed within settleM since stillFrom_.
        if (!have_ || std::hypot(in.x - sx_, in.y - sy_, in.z - sz_) > settleM) sx_ = in.x, sy_ = in.y, sz_ = in.z, stillFrom_ = in.now;
        lx_ = in.x, ly_ = in.y, lt_ = in.now, have_ = true;
        if (in.parkingSession && in.parkingSession != session_) {
            if (session_) parkingSeen_ = placementCovers_;
            placementCovers_ = false;
            session_ = in.parkingSession;
            firstPopulation_ = in.now;
            preparing_ = false;
        }
        if (in.population && !firstPopulation_) firstPopulation_ = in.now;
        // A placement: dark from its start. One that ran out of time (spent_) shows the world and is not darkened again.
        if (in.place.on && spentAt_) spentAt_ = in.now;
        if (spentAt_ && in.now - spentAt_ >= spentMs) spentAt_ = 0;
        const bool covers = in.place.on && (in.place.joining || in.dark || in.place.distance > jumpM);
        if (covers && !spentAt_ && !(placed_ && phase_ == Phase::holding)) {
            begin(in.now);
            placed_ = true, joining_ = in.place.joining;
            placeFrom_ = loadedAt_ = in.now;
            if (joining_) parkingSeen_ = placementCovers_ = true;
        }
        // Never start a survey blackout on a walker, during a capture gap or while driving.
        const bool surveyed = in.parkingSession && in.parkingSurvey && !in.interior &&
                              dt > 0.f && dt < .5f && dxy <= .25f * dt && in.now - stillFrom_ >= settleMs;
        const bool join = !parkingSeen_ && ((in.population && in.parkingArrival) || surveyed) &&
                          in.now - firstPopulation_ < 15000 && dxy <= settleM && (dt <= 0.f || dxy <= 2.f * dt);
        if (join) parkingSeen_ = true;
        if ((join && phase_ == Phase::idle) || (jump && !spentAt_ && (in.population || phase_ == Phase::holding))) {  // only where the server runs the population (SixM Online)
            begin(in.now);
            preparing_ = join && surveyed && !jump;
            prepareFrom_ = preparing_ ? in.now : 0;
        }
        if (phase_ == Phase::holding && placed_ && in.place.on) {  // loading the place, or not seen there yet
            from_ = stillFrom_ = in.now;
            onWay_ = true;
            if (in.place.loading) loadedAt_ = in.now;
            if (in.now - placeFrom_ >= (in.place.loading ? maxPlaceMs : maxBlackMs) && (in.place.loading || in.now - loadedAt_ >= leastHoldMs)) end(in.now, Why::timeout), spentAt_ = in.now;
        } else if (phase_ == Phase::holding) {
            if (onWay_) onWay_ = false, arrived_ = true, placeMs_ = in.now - beganAt_;
            const std::uint64_t held = in.now - from_;
            // The lot survey of a join runs under the placement's curtain.
            if (placed_ && joining_ && surveyed && !preparing_ && !prepareFrom_ && held + minHoldMs <= maxHoldMs)
                preparing_ = true, prepareFrom_ = in.now;
            if (in.admitted && !admittedAt_) admittedAt_ = in.now;
            // Not admitted for a moment (a new body): the clothes are still changing.
            const bool dressed = in.dress == Dress::done ||
                                 (in.dress == Dress::unknown && (!placed_ || (held >= sparseAfterMs && !(admittedAt_ && !in.admitted))));
            const bool joined = !joining_ || (admittedAt_ && (!in.homeDoor || in.now - admittedAt_ >= doorWaitMs));
            const bool settled = in.collisionLoaded && in.now - stillFrom_ >= settleMs;
            const bool late = held >= maxHoldMs || (placed_ && held >= leastHoldMs && in.now - beganAt_ >= maxBlackMs);
            Why why = Why::none;
            if (in.doorFading && held < maxHoldMs + 1000) why = Why::none;
            else if (late) why = Why::timeout;
            else if (held >= minHoldMs && settled && dressed && joined) {
                if (in.interior) why = Why::interior;
                else if (preparing_ && (in.now - prepareFrom_ < minHoldMs || (!in.parkingReady && in.now - prepareFrom_ < sparseAfterMs))) why = Why::none;
                else if (!in.population && placed_ && held < sparseAfterMs) why = Why::none;  // it starts after the admission
                else if (!in.population) why = Why::noPopulation;  // the records went (a session change): only the ground
                else if (in.live >= liveWanted && mostlyThere(in.live, in.pending)) why = Why::ready;
                else if ((!in.pending || mostlyThere(in.live, in.pending)) && held >= sparseAfterMs) why = Why::sparse;
            }
            if (why != Why::none) end(in.now, why);
        }
        if (phase_ == Phase::fadingIn && in.now - fadeFrom_ >= fadeInMs) phase_ = Phase::idle;
        return dark(in.now);
    }
    // Limit reports to the start of the hold so a queued echo expires before any fade.
    bool preparingParking(std::uint64_t id) const {
        return preparing_ && id && session_ == id && phase_ == Phase::holding && lt_ - prepareFrom_ < minHoldMs - 300;
    }
    /// The screen is dark or clearing: people and cars created now show at once (no fade-in of their own).
    bool held() const { return phase_ != Phase::idle; }
    Phase phase() const { return phase_; }
    bool began() const { return began_; }
    bool ended() const { return ended_; }
    bool arrived() const { return arrived_; }  ///< the placed player was seen at the place this frame
    bool placed() const { return placed_; }    ///< this hold belongs to a placement
    bool joining() const { return joining_; }
    Why why() const { return why_; }
    std::uint64_t heldMs() const { return heldMs_; }
    std::uint64_t placeMs() const { return placeMs_; }  ///< ...of it, until the player was at the server's place
    unsigned count() const { return count_; }

  private:
    static constexpr std::uint64_t spentMs = 10000;
    void begin(std::uint64_t now) {
        if (phase_ != Phase::holding) {
            began_ = true, ++count_;
            beganAt_ = now;
            placed_ = joining_ = onWay_ = preparing_ = false;
            admittedAt_ = prepareFrom_ = placeMs_ = 0;
        }
        phase_ = Phase::holding;
        from_ = stillFrom_ = now;
    }
    void end(std::uint64_t now, Why why) {
        phase_ = Phase::fadingIn;
        fadeFrom_ = now;
        why_ = why;
        heldMs_ = now - beganAt_;
        ended_ = true;
    }
    float dark(std::uint64_t now) const {
        if (phase_ == Phase::holding) return 1.f;
        if (phase_ == Phase::fadingIn) return std::clamp(1.f - float(now - fadeFrom_) / float(fadeInMs), 0.f, 1.f);
        return 0.f;
    }
    Phase phase_{Phase::idle};
    std::uint64_t session_{};
    bool preparing_{}, parkingSeen_{}, have_{}, began_{}, ended_{};
    bool placed_{}, joining_{}, onWay_{}, arrived_{};
    bool placementCovers_{};  ///< a join's placement was dark: the lot of the session that follows raises no curtain
    std::uint64_t beganAt_{}, placeFrom_{}, loadedAt_{}, spentAt_{}, gapFrom_{}, admittedAt_{}, prepareFrom_{};
    float lx_{}, ly_{}, sx_{}, sy_{}, sz_{};
    std::uint64_t firstPopulation_{}, lt_{}, from_{}, fadeFrom_{}, stillFrom_{}, heldMs_{}, placeMs_{};
    Why why_{};
    unsigned count_{};
};

}  // namespace sixm::larp::curtain
