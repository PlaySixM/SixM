#pragma once
// Heat vision on the server (shared/power_beam.hpp, docs/developers/POWERS.md): how long a beam may last and what it hits.
// The client sends where it looks; nothing it says names a victim. Five times a second the nearest body on that line is
// hit: a player through the server's own health, a person by the game that runs it, a car catches fire for everybody.
//
// Never hit: whom super strength never hits either (server/power_moves.hpp), without its rest between two blows, since a
// beam is many small ones. In a safe zone the beam is only light. A late aim hits nothing; a late player is not punished.
//
// BeamBook has no clock, socket or world of its own (tests/power_beam_tests.cpp).
#include "shared/power_beam.hpp"
#include "server/power_moves.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace sixm::powers {

class BeamBook {
  public:
    static constexpr std::uint32_t aimFreshMs = 700;     ///< an older aim hits nothing: its player's line stands still
    static constexpr std::uint32_t coolMs = 1000;        ///< off a car this long, and it is cold again
    static constexpr std::uint32_t burnsMs = 8000, burnAgainMs = 15000, tellEveryMs = 1000;
    static constexpr float lateM = .35f;                 ///< what the shooter saw is a moment old, also of somebody standing

    /// `hooks`: those of super strength, `may` asking for heat vision. `safe`: no harm at this place.
    BeamBook(Heat settings, MoveHooks hooks, std::function<bool(const std::string &instance, float x, float y, float z)> safe)
        : set_(settings), hooks_(std::move(hooks)), safe_(std::move(safe)) {}

    /// May the player show a beam now? No longer once its energy is used up, until some has come back.
    bool lit(const std::string &session) const {
        const auto it = eyes_.find(session);
        return set_.on && (it == eyes_.end() || it->second.energy.on() || it->second.energy.ready());
    }
    /// Every server tick, for every player whose beam is or was on. `on`: it is shown now. `aim`: its last, `aimMs` old.
    /// False: nothing left to step for this player.
    bool step(const std::string &session, bool on, const std::optional<PowerAim> &aim, std::uint64_t aimMs, std::uint64_t nowMs) {
        auto it = eyes_.find(session);
        if (it == eyes_.end()) {
            if (!on) return false;
            it = eyes_.emplace(session, Eyes{}).first;
        }
        Eyes &e = it->second;
        const bool was = e.on;
        e.on = e.energy.step(nowMs, on);
        if (e.on && !was) e.sinceMs = nowMs, e.tickMs = nowMs + power::beamGlowMs, e.rest = 0;
        if (!e.on) {
            if (e.energy.share() < 1.f) return true;
            eyes_.erase(it);  // full again: nothing left to remember
            return false;
        }
        if (nowMs < e.tickMs) return true;
        // One blow a tick, none made up for a tick the server missed.
        e.tickMs = std::max(e.tickMs + power::beamTickMs, nowMs + power::beamTickMs / 2);
        if (aim && aim->valid() && aimMs <= aimFreshMs) strike(session, e, *aim, nowMs);
        return true;
    }
    void forget(const std::string &session) { eyes_.erase(session); }
    std::uint64_t hits{}, burnt{};

  private:
    /// A little more than the player's own game gives it, so a beam does not end early on a slow line.
    struct Energy : power::BeamEnergy {
        Energy() : BeamEnergy(power::beamFullMs + 500, power::beamRefillMs, power::beamLeastMs / 2) {}
    };
    struct Eyes {
        Energy energy;
        bool on{};
        std::uint64_t sinceMs{}, tickMs{};
        std::uint64_t target{}, targetMs{}, toldMs{};  ///< what it was on last, and when
        std::uint32_t heatMs{};                        ///< how long it has been on that car
        double rest{};                                 ///< the part of a point of damage not dealt yet
    };
    Heat set_;
    MoveHooks hooks_;
    std::function<bool(const std::string &, float, float, float)> safe_;
    std::map<std::string, Eyes> eyes_;
    std::map<std::uint64_t, std::uint64_t> burning_;  ///< car -> when it may catch fire again
    std::uint64_t nextId_{std::uint64_t(1) << 40};  ///< apart from the moves'

    void strike(const std::string &session, Eyes &e, const PowerAim &aim, std::uint64_t nowMs) {
        const auto a = hooks_.actor(session);
        if (!a || !a->onFoot || safe_(a->instance, a->x, a->y, a->z)) return;
        const power::Vec eyes{a->x, a->y, a->z + power::eyesM}, dir = power::along(aim.yawDeg(), aim.pitchDeg());
        const float reach = std::min(aim.reachM() + 1.f, power::beamRangeM);  // its wall may be the body itself
        const float late = lateM + a->speedMps * .1f + float(std::min<std::uint32_t>(a->rttMs, 500)) * .0005f;
        const Target *best = nullptr;
        float bestAt = 1e9f;
        const float half = reach / 2;
        const auto near = hooks_.around(a->instance, eyes.x + dir.x * half, eyes.y + dir.y * half, eyes.z + dir.z * half, half + 4);
        for (const auto &t : near) {
            if (t.entity == a->entity) continue;
            const auto at = power::beamMeets(eyes, dir, reach, {t.entity, t.kind, t.x, t.y, t.z}, late + std::hypot(t.vx, t.vy) * .2f);
            if (at && *at < bestAt) bestAt = *at, best = &t;
        }
        // The first body stops the beam, also one it may not harm.
        if (!best || !wants(best->kind) || safe_(a->instance, best->x, best->y, best->z)) return;
        const bool same = best->entity == e.target && nowMs - e.targetMs <= coolMs;
        if (!same) e.heatMs = 0, e.rest = 0, e.toldMs = 0;
        e.heatMs += same ? std::uint32_t(std::min<std::uint64_t>(nowMs - e.targetMs, 2 * power::beamTickMs)) : power::beamTickMs;
        e.target = best->entity;
        e.targetMs = nowMs;
        power::MoveImpact out{0, a->entity, Move::beam, 0, best->x, best->y, best->z, 0, {}};
        if (best->kind == BodyKind::car) {
            std::erase_if(burning_, [&](const auto &b) { return b.second <= nowMs; });
            if (e.heatMs < power::beamBurnMs || burning_.contains(best->entity)) return;
            burning_[best->entity] = nowMs + burnAgainMs;
            ++burnt;
            out.hits.push_back({best->entity, a->entity, best->kind, 0, 0, 0, burnsMs, 0});
            tell(out, hooks_.audience(a->instance, best->x, best->y, best->z));
        } else {
            const bool player = best->kind == BodyKind::player;
            e.rest += double(player ? set_.damagePlayers : set_.damagePeople) * power::beamTickMs / 1000.;
            const int points = int(e.rest);
            e.rest -= points;
            if (!points) return;
            if (player) {
                if (!hooks_.knows(best->owner) || !hooks_.strike(session, best->owner, points)) return;
            } else {
                std::string by = best->owner;
                if (by.empty() || !hooks_.knows(by)) {
                    if (!hooks_.take(session, best->entity, 3000)) return;
                    by = session;
                }
                const auto runs = by == session ? a : hooks_.actor(by);
                if (!runs) return;
                out.hits.push_back({best->entity, runs->entity, best->kind, 0, 0, 0, 0, std::uint32_t(points)});
                tell(out, {by});  // only the game that runs the person
            }
        }
        ++hits;
        if (e.toldMs && nowMs - e.toldMs < tellEveryMs) return;
        e.toldMs = nowMs;
        hooks_.landed(Value::map({{"session", Value(session)}, {"power", Value(std::string("heat_vision"))}, {"entity", Value(std::int64_t(best->entity))},
                                  {"kind", Value(std::string(best->kind == BodyKind::car ? "car" : best->kind == BodyKind::player ? "player" : "person"))},
                                  {"victim", best->kind == BodyKind::player ? Value(best->owner) : Value()}}));
    }
    bool wants(BodyKind k) const { return k == BodyKind::car ? set_.cars : k == BodyKind::player ? set_.players : set_.people; }
    void tell(power::MoveImpact &i, const std::vector<std::string> &to) {
        i.id = ++nextId_;
        const Value v = MoveBook::wire(i);
        for (const auto &who : to) hooks_.notice(who, "sixm.powers.impact", v);
    }
};
}  // namespace sixm::powers
