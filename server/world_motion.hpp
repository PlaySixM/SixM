#pragma once
// 0.2.43 one persistent world (2026-12-18):
// the server's people and cars no game runs carry on by
// themselves while they are within the active radius of some player. A person walks from pavement spot to pavement spot
// (the footprints and spots the games reported), a car drives from lane spot to lane spot in its lane's direction at its
// cruise speed; parked cars stay. When a game runs one again (the nearest player came close) it takes it over where it
// is, moving (in-place hand-over: tag 254). Pure rules over the registry and the spots, no clock (tests drive it).
#include "server/entity_registry.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <random>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sixm::world {

/// Spots of one class in a uniform grid (cell metres), for "the spots near here" without scanning all of them.
class SpotGrid {
  public:
    struct Item {
        Vec3 at{};
        float heading{};  ///< degrees (lanes); 0 for pavement
    };
    explicit SpotGrid(float cell = 32.f) : cell_(cell) {}
    void clear() { cells_.clear(); }
    void add(const std::string &instance, Vec3 at, float heading = 0.f) { cells_[instance][key(cx(at.x), cx(at.y))].push_back({at, heading}); }
    template <class F> void within(const std::string &instance, Vec3 at, float radius, F &&f) const {
        const auto world = cells_.find(instance);
        if (world == cells_.end()) return;
        const auto &grid = world->second;
        const int r = int(std::ceil(radius / cell_));
        const int x0 = cx(at.x), y0 = cx(at.y);
        for (int dx = -r; dx <= r; ++dx)
            for (int dy = -r; dy <= r; ++dy) {
                auto it = grid.find(key(x0 + dx, y0 + dy));
                if (it == grid.end()) continue;
                for (const auto &i : it->second) {
                    const float x = i.at.x - at.x, y = i.at.y - at.y;
                    if (x * x + y * y <= radius * radius) f(i);
                }
            }
    }
    bool empty() const { return cells_.empty(); }

  private:
    int cx(float v) const { return int(std::floor(v / cell_)); }
    static std::uint64_t key(int x, int y) {
        return (std::uint64_t(std::uint32_t(x)) << 32) | std::uint32_t(y);
    }
    float cell_;
    std::unordered_map<std::string, std::unordered_map<std::uint64_t, std::vector<Item>>> cells_;
};

/// Sync timing for the people and cars a game runs. Its owner's sample is stamped when it arrives (Entity::sampledMs) and
/// goes to the viewers on a later tick: the next one, or one after when a viewer's byte budget was spent. It went out as
/// it was, so every pose was 0 to 50 ms (or 100) older than its tick said, a different age each time: a car at 40 m/s
/// was drawn up to 2-4 m behind itself from one sample to the next and every viewer's copy surged, and a person's
/// speed, which viewers work out from the poses' ticks, changed with every sample. Now the pose that goes out is the
/// sample carried on at its own velocity to the tick's time, at most relayReckonMaxMs. What no game runs (the server
/// moves it itself) and what has no fresh sample of its owner goes out as it is. `nowMs` 0: as before.
/// `nowMs` is the time the tick was due (TickSchedule), which a sample that arrived while a late tick waited is
/// after: that one is carried back, relayBackMaxMs at most.
inline constexpr std::int64_t relayReckonMaxMs = 150, relayBackMaxMs = 60;
inline Sample relayedSample(const Entity &e, std::int64_t nowMs) {
    Sample s = e.sample;
    if (!nowMs || !e.owner || !e.sampled || nowMs == e.sampledMs) return s;
    const float speed = speedOf(s.velocity);
    if (!std::isfinite(speed) || !(speed > .2f)) return s;
    const float dt = float(std::clamp(nowMs - e.sampledMs, -relayBackMaxMs, relayReckonMaxMs)) / 1000.f;
    s.position.x += s.velocity.x * dt;
    s.position.y += s.velocity.y * dt;
    s.position.z += s.velocity.z * dt;
    return s;
}

/// Whether the pose of `e` goes to `viewer` now. Not while another game has just been given it and has not reported
/// it yet, when the last sample the server holds is this viewer's own: that game let the car go a moment ago and
/// carries it on from its own, newer, position; the server's copy of its sample is a tenth of a second older and
/// put its car back by that much (2 m at 50 km/h) for the moment until the new owner's first pose.
inline bool relayToViewer(const Entity &e, SessionId viewer, SessionId lastSampler) {
    // Never held back: what is pinned for good (a dead person's place: Policy::none), which has no sample to come.
    return e.policy == Policy::none || !(e.owner && e.owner != viewer && !e.sampled && lastSampler == viewer);
}

/// The time a tick was due, from the times its passes ran. Viewers map a tick's number to a time by the quickest
/// arrivals they have seen, so a pose relayed on a tick that ran late has to be the entity at the time the tick was
/// DUE: carried on to the late pass's own time it was drawn that much ahead (40 m/s, a tick 20 ms late: 0.8 m, pulled
/// back by the next sample). The server's loop keeps its ticks on a fixed schedule and makes a late one up; this
/// follows that schedule without being told it: each call is one period after the last, never after `nowMs` (a pass
/// that ran on time pulls it to the schedule), never more than maxLateMs before it. The period is the mean time
/// between calls since the schedule began; until learnTicks of them, and after a stall of a second, the answer is
/// `nowMs` (as before). `slack` keeps a period measured a little short from drifting the schedule back: it is the most
/// the measurement can be off by.
struct TickSchedule {
    static constexpr double maxLateMs = 100;
    static constexpr std::uint64_t learnTicks = 40, keepTicks = 12000;
    double due{}, period{};
    std::int64_t last{}, first{};
    std::uint64_t calls{};
    bool started{};
    std::int64_t at(std::int64_t nowMs) {
        if (!started || nowMs < last || nowMs - last > 1000) {
            started = true;
            first = nowMs;
            calls = 0;
            due = double(nowMs);
        } else {
            ++calls;
            period = double(nowMs - first) / double(calls);
            if (calls < learnTicks) due = double(nowMs);
            else due = std::clamp(due + period + std::max(.02, 1.5 * maxLateMs / double(calls)), double(nowMs) - maxLateMs, double(nowMs));
            if (calls >= keepTicks) {  // the oldest half is forgotten: a clock that changed pace is followed
                calls /= 2;
                first = nowMs - std::int64_t(period * double(calls));
            }
        }
        last = nowMs;
        return std::int64_t(due + .5);
    }
};

struct MotionConfig {
    float activeRadius = 1000.f;  ///< carried on while some player is within this (beyond: a record where it stopped)
    float walkMps = 1.3f;
    float carMps = 11.f;          ///< a car without its own cruise speed
    float pedHop = 18.f;          ///< the next pavement spot within this...
    float pedHopMin = 5.f;        ///< ...and beyond this
    float carHop = 45.f;          ///< the next lane spot within this
    float carTurn = 50.f;         ///< degrees: a lane that keeps the car's direction within this
    /// Never into a game's view: a person or car the server moves does not step nearer a player within this (that
    /// game's view radius + 5 m). A street's density near a player is the spawn rules' (what games run), not what wanders
    /// in from the rest of the world (live test: more people than a game shows, the farthest leaving its view).
    float pedKeepOut = 115.f, carKeepOut = 255.f;
};

/// Moves the dormant people and cars `move` selects, every step (dt seconds).
class WorldMotion {
  public:
    explicit WorldMotion(MotionConfig c = {}, std::uint64_t seed = 1) : cfg_(c), rng_(seed), moveRng_(seed) {}
    const MotionConfig &config() const { return cfg_; }
    void setActiveRadius(float r) { cfg_.activeRadius = r; }
    void setKeepOut(float peds, float cars) { cfg_.pedKeepOut = peds, cfg_.carKeepOut = cars; }
    SpotGrid pavement, lanes;

    /// `isPed`: a person this moves (the director's); `isCar`: a moving car this moves (its cruise m/s, 0: not one).
    /// Returns how many moved.
    std::size_t step(Registry &r, const std::vector<Candidate> &players, float dt, std::int64_t nowMs,
                     const std::function<bool(const Entity &)> &isPed, const std::function<float(const Entity &)> &isCar) {
        std::vector<EntityId> ids;
        ids.reserve(r.all().size());
        for (const auto &[id, e] : r.all()) ids.push_back(id);
        return advance(r, players, ids.data(), ids.size(), dt, nowMs, isPed, isCar);
    }
    /// The same, spread over the server's ticks: every entity still moves once per `roundMs` by the time that passed for
    /// it, but one call moves only the share of the round that is due. Moving all of a persistent world's people and cars
    /// in one tick (about 11,000 on SixM Online) held that tick for 50 to 80 ms once a second, for every player.
    std::size_t stepShare(Registry &r, const std::vector<Candidate> &players, std::int64_t nowMs, std::int64_t roundMs,
                          const std::function<bool(const Entity &)> &isPed, const std::function<float(const Entity &)> &isCar) {
        if (roundAt_ >= round_.size() && (!roundStarted_ || nowMs - roundStarted_ >= roundMs)) {
            round_.clear();
            for (const auto &[id, e] : r.all())
                if (!e.owner && e.policy == Policy::nearest) round_.push_back(id);
            roundAt_ = 0;
            roundStarted_ = nowMs;
        }
        if (roundAt_ >= round_.size()) return 0;
        // One tick more than has passed, so the last share is done within the round. A late tick catches up over the next
        // ones (a tenth of the round each at most) instead of becoming the long tick this avoids.
        const double due = std::min(1.0, double(nowMs - roundStarted_ + 50) / double(roundMs));
        const auto until = std::min({round_.size(), std::size_t(std::ceil(due * double(round_.size()))),
                                     roundAt_ + std::max<std::size_t>(32, round_.size() / 10)});
        if (until <= roundAt_) return 0;
        const auto from = std::exchange(roundAt_, until);
        return advance(r, players, round_.data() + from, until - from, 0.f, nowMs, isPed, isCar);
    }

  private:
    /// Moves `ids`. dt 0: each by the time since its own last step (a second for a new one, 3 s at most).
    std::size_t advance(Registry &r, const std::vector<Candidate> &players, const EntityId *ids, std::size_t count, float dtAll,
                        std::int64_t nowMs, const std::function<bool(const Entity &)> &isPed,
                        const std::function<float(const Entity &)> &isCar) {
        std::size_t moved = 0;
        std::vector<std::pair<EntityId, Sample>> next;
        for (std::size_t n = 0; n < count; ++n) {
            const auto *found = r.find(ids[n]);
            if (!found) continue;
            const auto &e = *found;
            const auto id = e.id;
            if (e.owner || e.policy != Policy::nearest) continue;  // run by a game, or not this kind of entity
            const auto planar2 = [](Vec3 a, Vec3 b) {
                const float x = a.x-b.x, y = a.y-b.y;
                return x*x + y*y;
            };
            bool active = false;
            for (const auto &p : players)
                if (p.instance == e.instance && planar2(p.position, e.sample.position) <= cfg_.activeRadius * cfg_.activeRadius) {
                    active = true;
                    break;
                }
            if (!active) continue;
            const bool ped = e.kind == Kind::npcPed && isPed(e);
            const float cruise = e.kind == Kind::npcVehicle ? isCar(e) : 0.f;
            if (!ped && cruise <= 0.f) continue;
            // A waiting entity must stop extrapolating, including a walker at a dead end.
            const auto stop = [&] {
                const auto &v = e.sample.velocity;
                if (v.x || v.y || v.z) {
                    Sample still = e.sample;
                    still.velocity = {};
                    next.push_back({id, still});
                }
            };
            auto &goal = goals_[id];
            // A car or walker may return from client simulation on another
            // street. A goal is valid only for the grant that selected it.
            if (goal.set && goal.grant != e.grant) goal = {};
            const float dt = dtAll > 0.f ? dtAll : goal.steppedMs >= 0 ? std::clamp(float(nowMs - goal.steppedMs) / 1000.f, 0.f, 3.f) : 1.f;
            goal.steppedMs = nowMs;
            const float speed = ped ? cfg_.walkMps : cruise;
            if (!goal.set || std::hypot(goal.at.x - e.sample.position.x, goal.at.y - e.sample.position.y) < 1.5f) {
                if (!(ped ? nextWalk(e, goal) : nextLane(e, goal))) {
                    if (!ped && goal.noWayMs < 0) goal.noWayMs = nowMs;  // the end of a one-way street as far as it is known
                    stop();
                    continue;
                }
                goal.grant = e.grant;
            }
            bool intoView = false;
            const float keepOut = ped ? cfg_.pedKeepOut : cfg_.carKeepOut;
            // A car is judged by where this step takes it: its lane spot is up to carHop away, so judged by that it stood
            // that much short of the distance at which a game takes it.
            Vec3 reached = goal.at;
            if (!ped) {
                const float gx = goal.at.x - e.sample.position.x, gy = goal.at.y - e.sample.position.y, g = std::hypot(gx, gy);
                if (const float m = speed * dt; g > m) reached.x = e.sample.position.x + gx / g * m, reached.y = e.sample.position.y + gy / g * m;
            }
            // Beyond every player's active radius nobody moves it any more: it turns round there while a lane leads back. One
            // that can't drives out and stands (outside(), below: it holds nobody).
            if (!ped && outside(players, e.instance, reached)) {
                Entity back = e;
                back.sample.heading = std::remainder(bearing(e.sample.position, goal.at) + 180.f, 360.f);
                Goal other = goal;
                other.set = false;
                if (nextLane(back, other) && !outside(players, e.instance, other.at)) {
                    goal = other;
                    goal.grant = e.grant;
                    stop();
                    continue;
                }
            }
            for (const auto &p : players) {
                if (p.instance != e.instance) continue;
                const float dg = planar2(reached, p.position);
                if (dg < keepOut * keepOut && dg < planar2(e.sample.position, p.position)) { intoView = true; break; }
            }
            if (intoView) {  // it waits (another way next time)
                goal.set = false;
                stop();
                continue;
            }
            const float dx = goal.at.x - e.sample.position.x, dy = goal.at.y - e.sample.position.y, dz = goal.at.z - e.sample.position.z;
            const float d = std::hypot(dx, dy);
            if (d < .01f) { stop(); continue; }
            const float stepM = std::min(d, speed * dt);
            Sample s = e.sample;
            s.position = {e.sample.position.x + dx / d * stepM, e.sample.position.y + dy / d * stepM, e.sample.position.z + dz * (stepM / d)};
            s.heading = float(std::atan2(dx, dy) * 180.0 / 3.14159265358979);
            s.velocity = {dx / d * speed, dy / d * speed, 0.f};
            next.push_back({id, s});
        }
        // Commit one at a time so paths converging on one point also see reservations
        // made during this tick. A pre-existing overlap may separate, never tighten.
        for (auto &[id, s] : next) {
            const auto *e = r.find(id);
            if (!e) continue;
            const bool ped = e->kind == Kind::npcPed;
            if ((ped || e->kind == Kind::npcVehicle) && (s.velocity.x || s.velocity.y)) {
                bool blocked = false, crossing = false;
                const auto from = e->sample.position;
                const float dx = s.position.x - from.x, dy = s.position.y - from.y;
                const float len2 = dx*dx + dy*dy;
                const float clearance = ped ? 1.15f : 7.f;
                r.nearby(e->instance, s.position, clearance + 1.f + std::sqrt(len2), [&](const Entity &other) {
                    if (blocked || id == other.id || (ped ? other.kind != Kind::npcPed : !isVehicle(other.kind))) return;
                    const auto at = other.sample.position;
                    if (!ped) {  // only what stands in its own lane in front of it
                        const float len = std::sqrt(len2), ox = at.x - from.x, oy = at.y - from.y;
                        if (len <= 0.f || std::abs(at.z - from.z) >= 3.f) return;
                        const float along = (ox*dx + oy*dy) / len, across = std::abs(ox*dy - oy*dx) / len;
                        if (along <= .5f || along >= len + clearance || across >= laneHalf) return;
                        // One left standing where no player keeps the world going never moves on: it holds nobody.
                        if (!other.owner && outside(players, other.instance, at)) return;
                        // A parked car never gives way: at a corner's kerb it held the turn, and the street behind it, for good.
                        if (other.kind == Kind::parkedVehicle ||
                            (other.kind == Kind::npcVehicle && turn(other.sample.heading, bearing(from, s.position)) > 45.f)) crossing = true;
                        else {
                            blocked = true;
                            // At the end of a one-way street the first one would hold everyone behind it for good.
                            if (const auto g = goals_.find(other.id); !other.owner && g != goals_.end() && g->second.noWayMs >= 0 &&
                                nowMs - g->second.noWayMs >= strandedMs && stranded_.size() < 4096) stranded_.push_back(other.id);
                        }
                        return;
                    }
                    const float t = len2 > 0.f ? std::clamp(((at.x-from.x)*dx + (at.y-from.y)*dy) / len2, 0.f, 1.f) : 0.f;
                    if (t <= 0.f) return;
                    const Vec3 nearest{from.x + t*dx, from.y + t*dy, from.z + t*(s.position.z-from.z)};
                    if (std::abs(nearest.z - at.z) < 1.2f && std::hypot(nearest.x-at.x, nearest.y-at.y) < clearance) blocked = true;
                });
                if (!ped) {
                    // One going the same way always holds it (a queue stays a queue). One across its way, or parked, only for
                    // jamMs: cars waiting for each other round a junction would stand there for good.
                    auto &since = goals_[id].blockedMs;
                    if (!crossing) since = -1;
                    else if (since < 0) since = nowMs;
                    if (crossing && nowMs - since < jamMs) blocked = true;
                    // Past it, never onto it: where this step ends must be free, or the step ends a little farther on.
                    if (crossing && !blocked) {
                        const auto full = s.position;
                        blocked = true;
                        const float len = std::sqrt(len2);
                        for (float more = 0.f; more <= 12.f && len > 0.f; more += 3.f) {
                            const float part = (len + more) / len;
                            const Vec3 to{from.x + dx*part, from.y + dy*part, from.z + (full.z - from.z)*part};
                            if (!clearAt(r, *e, to)) continue;
                            s.position = to;
                            blocked = false;
                            if (more > 0.f) goals_[id].set = false;  // maybe past its lane spot: the next one from there, not back
                            break;
                        }
                    }
                }
                if (blocked) {
                    if (ped) goals_.erase(id);  // choose another pavement exit on the next step
                    if (!e->sample.velocity.x && !e->sample.velocity.y && !e->sample.velocity.z) continue;
                    s = e->sample;
                    s.velocity = {};
                }
            }
            const auto before = e->sample.position;
            if (r.hold(id, s, nowMs) && (s.velocity.x || s.velocity.y)) {
                ++moved;
                if (ped) {
                    auto &goal = goals_.at(id);
                    goal.from = before;
                    goal.walkedMs = nowMs;
                }
            }
        }
        if (goals_.size() > r.all().size() + 256)
            std::erase_if(goals_, [&](const auto &kv) { return !r.find(kv.first); });
        return moved;
    }

    static bool outside(const std::vector<Candidate> &players, const std::string &instance, Vec3 at, float radius) {
        for (const auto &p : players) {
            const float x = p.position.x - at.x, y = p.position.y - at.y;
            if (p.instance == instance && x*x + y*y <= radius * radius) return false;
        }
        return true;
    }
    bool outside(const std::vector<Candidate> &players, const std::string &instance, Vec3 at) const {
        return outside(players, instance, at, cfg_.activeRadius);
    }
    /// No vehicle within a car's length and width of `to`.
    static bool clearAt(const Registry &r, const Entity &e, Vec3 to) {
        bool clear = true;
        r.nearby(e.instance, to, landingM, [&](const Entity &other) {
            const auto at = other.sample.position;
            if (other.id != e.id && isVehicle(other.kind) && std::abs(at.z - to.z) < 3.f && std::hypot(at.x - to.x, at.y - to.y) < landingM) clear = false;
        });
        return clear;
    }

  public:
    /// Cars with no known way on for strandedMs that hold others up, since the last call (the caller moves the ones nobody can see).
    std::vector<EntityId> takeStranded() { return std::exchange(stranded_, {}); }
    /// Puts car `id` on another free lane within 1 km that leads on, more than `unseenM` from every player where it is and
    /// where it goes: it stays the same car. False: a player is near, or there is no such lane.
    bool moveOn(Registry &r, EntityId id, const std::vector<Candidate> &players, float unseenM, std::int64_t nowMs) {
        const auto *e = r.find(id);
        if (!e || e->owner || !outside(players, e->instance, e->sample.position, unseenM)) return false;
        std::vector<SpotGrid::Item> to;
        lanes.within(e->instance, e->sample.position, 1000.f, [&](const SpotGrid::Item &i) {
            if (std::hypot(i.at.x - e->sample.position.x, i.at.y - e->sample.position.y) > 100.f && outside(players, e->instance, i.at, unseenM)) to.push_back(i);
        });
        std::shuffle(to.begin(), to.end(), moveRng_);
        if (to.size() > 32) to.resize(32);
        for (const auto &i : to) {
            Entity there = *e;
            there.sample.position = i.at, there.sample.heading = i.heading, there.sample.velocity = {};
            Goal goal;
            if (!clearAt(r, there, i.at) || !nextLane(there, goal)) continue;
            if (!r.hold(id, there.sample, nowMs)) return false;
            goals_.erase(id);
            return true;
        }
        return false;
    }
    void forget(EntityId id) { goals_.erase(id); }
    // The viewer still has the old position while this tick's movements are
    // ranked for delivery. Keep that point for the admission pass only.
    bool walkedFromNear(EntityId id, Vec3 viewer, float radius, std::int64_t nowMs) const {
        const auto i = goals_.find(id);
        return i != goals_.end() && i->second.walkedMs == nowMs && distance(i->second.from, viewer) <= radius;
    }

  private:
    /// A car waits for another only within this of its own line. A circle of 7 m also counted the oncoming lane and every
    /// car at the kerb: two cars that met stopped for each other for good, and the street behind them filled up.
    static constexpr float laneHalf = 2.f;
    static constexpr std::int64_t jamMs = 3000;
    static constexpr std::int64_t strandedMs = 10000;
    static constexpr float landingM = 4.5f;
    struct Goal {
        Vec3 at{};
        float heading{};
        bool set{};
        Vec3 from{};
        std::int64_t walkedMs{-1};
        std::uint64_t grant{};
        std::int64_t blockedMs{-1};  ///< a car: since when another stands in its way
        std::int64_t noWayMs{-1};    ///< a car: since when no known lane leads on
        std::int64_t steppedMs{-1};  ///< when it was last moved or looked at (stepShare: each by its own time)
    };
    static float bearing(Vec3 from, Vec3 to) { return float(std::atan2(to.x - from.x, to.y - from.y) * 180.0 / 3.14159265358979); }
    static float turn(float a, float b) { return std::abs(std::remainder(a - b, 360.f)); }
    /// A pavement spot pedHopMin..pedHop away, ahead of where it walks when it can (people keep going down the street).
    bool nextWalk(const Entity &e, Goal &g) {
        const float course = g.set ? g.heading : e.sample.heading;
        std::vector<Vec3> ahead, any;
        pavement.within(e.instance, e.sample.position, cfg_.pedHop, [&](const SpotGrid::Item &i) {
            const float d = std::hypot(i.at.x - e.sample.position.x, i.at.y - e.sample.position.y);
            if (d < cfg_.pedHopMin || std::abs(i.at.z - e.sample.position.z) > 1.f + .25f * d) return;
            any.push_back(i.at);
            if (turn(bearing(e.sample.position, i.at), course) <= 60.f) ahead.push_back(i.at);
        });
        auto &from = !ahead.empty() ? ahead : any;
        if (from.empty()) return false;
        const Vec3 at = from[std::uniform_int_distribution<std::size_t>(0, from.size() - 1)(rng_)];
        g = {.at = at, .heading = bearing(e.sample.position, at), .set = true, .steppedMs = g.steppedMs};
        return true;
    }
    /// The next lane spot in the car's direction (its lane's heading within carTurn, ahead of it).
    bool nextLane(const Entity &e, Goal &g) {
        const float course = g.set ? g.heading : e.sample.heading;
        const SpotGrid::Item *best = nullptr, *back = nullptr;
        float bestScore = 1e9f, backScore = 1e9f;
        lanes.within(e.instance, e.sample.position, cfg_.carHop, [&](const SpotGrid::Item &i) {
            const float d = std::hypot(i.at.x - e.sample.position.x, i.at.y - e.sample.position.y);
            if (d < 6.f) return;
            const float b = bearing(e.sample.position, i.at);
            // Only a lane it can drive that way: on a one-way street it turned round and back between the last two spots.
            if (const float t = turn(b, i.heading), s = d + t * .3f; t <= 90.f && s < backScore) backScore = s, back = &i;
            if (turn(i.heading, course) > cfg_.carTurn || turn(b, course) > cfg_.carTurn) return;
            const float score = d + turn(b, course) * .3f;
            if (score < bestScore) bestScore = score, best = &i;
        });
        if (!best) best = back;  // the end of the known lanes: it turns round, or into the next street
        if (!best) return false;
        g = {.at = best->at, .heading = best->heading, .set = true, .blockedMs = g.blockedMs, .steppedMs = g.steppedMs};
        return true;
    }
    MotionConfig cfg_;
    std::mt19937_64 rng_;
    std::mt19937_64 moveRng_;  ///< moveOn's own: a car put elsewhere never changes how people walk
    std::unordered_map<EntityId, Goal> goals_;
    std::vector<EntityId> stranded_;
    std::vector<EntityId> round_;    // stepShare: this round's entities, and how far it is
    std::size_t roundAt_{};
    std::int64_t roundStarted_{};
};

}  // namespace sixm::world
