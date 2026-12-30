#pragma once
#include "../../shared/world_entities_channel.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace sixm::larp {

// A local admission brake, not a heap reading. The SDK streaming count hash is
// also labelled a robbery-site count. Use only existing movement and load evidence.
struct AmbientPressure {
    static constexpr std::uint64_t windowMs = 750, cooldownMs = 800, recoveryMs = 350;
    std::array<std::uint64_t, 8> recent{};
    unsigned cursor{}, requests{}, collisions{}, pauses{}, deferred{}, driverWaits{};
    std::uint64_t fastSince{}, until{}, recoverUntil{}, nextLog{}, epoch{};
    std::uint32_t interval{};

    bool holding(std::uint64_t now) const { return now < until; }
    bool waitForDriver(std::uint64_t now, bool claimed, bool ticket, bool backgroundDriver) {
        if (!holding(now) || claimed || ticket || !backgroundDriver) return false;
        ++driverWaits;
        return true;
    }
    void note(std::uint64_t now, bool model) {
        if (!fastSince || now < recoverUntil) return;
        // Four fresh model requests, eight terrain misses or a combination
        // within the window. Repeated polling of one unloaded model is free.
        if (model) {
            ++requests;
            recent[cursor++ % recent.size()] = now;
        } else ++collisions;
        recent[cursor++ % recent.size()] = now;
    }
    bool step(std::uint64_t now, std::uint64_t session, std::uint32_t span, float speed, bool curtain) {
        if (epoch != session || interval != span) {
            *this = {};
            epoch = session;
            interval = span;
        }
        if (curtain || !session || !span) {
            until = recoverUntil = fastSince = 0;
            recent.fill(0);
            return false;
        }
        if (!std::isfinite(speed) || speed < 35.f) {
            fastSince = 0;
            recent.fill(0);
            return false;
        }
        if (!fastSince) fastSince = now;
        const auto first = recent[cursor % recent.size()];
        if (now < recoverUntil || now - fastSince < 200 || !first || now - first > windowMs) return false;
        until = now + cooldownMs;
        recoverUntil = until + recoveryMs;
        recent.fill(0);
        ++pauses;
        return true;
    }

    static bool background(const WorldEntityV1 &e) {
        return e.kind == WorldEntityV1::kindNpcPed && !e.state && !e.link &&
               (e.intent == WorldEntityV1::intentNone || e.intent == WorldEntityV1::intentWander);
    }
    // Filter the planner's scratch copy before it allocates scarce jobs or
    // chooses an eviction victim. Never remove an existing ticket or a handover.
    template<typename Record, typename Held, typename IsBackground>
    void deferNew(Record &wanted, const Held &held, IsBackground backgroundOnly) {
        for (unsigned i = 0; i < wanted.count && i < Record::capacity; ++i) {
            auto &e = wanted.entries[i];
            if (!e.kind || !backgroundOnly(e)) continue;
            if (std::any_of(held.begin(), held.end(), [&](const auto &s){ return s.entity == e.entity; })) continue;
            e.kind = 0;
            ++deferred;
        }
    }
};

} // namespace sixm::larp
