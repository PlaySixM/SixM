#pragma once
// 0.2.43 fix (two-client test, 2026-12-18): one world, only the server's entities. A police car drove past on
// one screen and not on the other; a bus turned right on one screen and went straight on the other; a player was
// arrested by cops only his own game had. The game's own population was faded out only as the server's appeared
// (npc::Handover), so local-only cars, people and police lived next to the shared ones.
//
// Now, while the server runs the population for this player:
//   * Strict: the game's own pedestrians, scenario people, traffic, parked cars, boats, trains and random cops are at
//     density 0 once replacements are ready (four per vehicle class). They come back when the server has
//     sent nothing for emptyGraceMs (the empty-world safety: a server without population, or one that lost the player).
//   * Sweep: what the game made before (or makes anyway: dispatch, scenario spawns) near the player and that no other
//     game has is removed (localAmbient), a few each pass; what stays is counted (Census) and logged every 10 s, so the
//     next test proves it: local_vehicles=0 local_peds=0 while strict.
// Pure rules, no game headers: the game side is ambient_sweep.inl, the tests tests/npc_roles.cpp "ambient".
#include <cmath>
#include <numbers>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace sixm::larp::ambient {

// Keep native handles during a brief missing capture or stale publication.
// Never run stale tasks or keep handles across a world change or shutdown.
struct ResidentWindow {
    std::uint64_t lastFresh{};
    bool holding{};
    template<class Record>
    bool pause(const Record &r, std::uint64_t epoch, std::uint64_t now, bool permitted, bool fresh) {
        holding = false;
        if (!permitted || !epoch || r.epoch != epoch || !r.valid() || !r.count || !r.writtenUs) {
            lastFresh = 0;
            return false;
        }
        if (fresh) { lastFresh = now; return false; }
        holding = lastFresh && now >= lastFresh && now - lastFresh <= 3000;
        return holding;
    }
};

// A server placement streams the destination before the first shared car can
// exist there. Prevent new local parking for this brief window. Never delete
// existing vehicles, and never keep a non-population server suppressed.
struct ArrivalParking {
    std::uint64_t until{};
    void begin(std::uint64_t now) { until = now + 5000; }
    bool active(std::uint64_t now, bool permitted) {
        if (!permitted || now >= until) until = 0;
        return until != 0;
    }
};

/// The strict gate of one class (pedestrians, or cars). `granted`: the server's record asks for its own only;
/// `entities`: how many entities of the class the record holds now. On while the server sent any within emptyGraceMs.
struct Strict {
    static constexpr std::uint64_t emptyGraceMs = 10000;
    std::uint64_t lastSeenMs{};
    bool on{}, wasOn{};
    /// One pass. True on the pass the gate falls (the moment to refill the game's own street at once).
    bool update(bool granted, unsigned entities, std::uint64_t nowMs) {
        if (!granted) {
            lastSeenMs = 0;
        } else if (entities) {
            lastSeenMs = nowMs ? nowMs : 1;
        }
        const bool was = on;
        on = granted && lastSeenMs && nowMs - lastSeenMs < emptyGraceMs;
        if (on) wasOn = true;
        if (was && !on && wasOn) {
            wasOn = false;
            return true;
        }
        return false;
    }
    /// The game's own density this frame: 0 while on, else `nominal` (the world-state value, 1 without one).
    float density(float nominal) const { return on ? 0.f : (nominal > 0.f ? nominal : 0.f); }
};

// GET_ENTITY_HEADING uses radians. SpotReportV1 uses degrees, with the sign
// changed only once by NpcChannel::takeSpots when entering the server frame.
inline float roadDegrees(float radians) {
    return std::remainder(radians, 2.f * std::numbers::pi_v<float>) * (180.f / std::numbers::pi_v<float>);
}
// Survey separated parts of the nearby list before the shared parking gate opens.
// A single probe per half-second can miss the entire join window on a busy lot.
// Keep the normal budget once shared bays exist. No extra nearby scans.
inline bool probeParking(std::size_t index, std::size_t count, std::uint64_t sweep, bool established) {
    if (!count || index >= count) return false;
    const auto offset = (index + count - sweep % count) % count;
    return !offset || (!established && (offset == count / 3 || offset == 2 * count / 3));
}
// Compare the supporting surface, not the vehicle's centre. A bridge or
// raised dock can have water below it and still be valid ground.
inline bool waterAtSurface(bool found, float waterZ, float surfaceZ) {
    return found && std::isfinite(waterZ) && std::isfinite(surfaceZ) && waterZ >= surfaceZ - .15f;
}
inline bool parkingCandidate(float speed, float dz, bool grounded, bool driveable) {
    return grounded && driveable && speed >= 0.f && speed < .05f && std::abs(dz) <= 4.f;
}
inline bool laneCandidate(float speed, bool driver, bool grounded) {
    return driver && grounded && speed > 4.f && speed < 40.f;
}

inline bool recentCarPose(std::uint64_t verifiedAt, std::uint64_t now) {
    return verifiedAt && now >= verifiedAt && now - verifiedAt <= 500;
}
// Never count moving cars as replacements for parking spaces or vice versa.
inline void updateCars(Strict &moving, Strict &parked, bool trafficGranted, bool parkingGranted,
                       unsigned drivers, unsigned spaces, std::uint64_t now) {
    constexpr unsigned minimum = 4;
    moving.update(trafficGranted, drivers >= minimum ? drivers : 0, now);
    parked.update(parkingGranted, spaces >= minimum ? spaces : 0, now);
}

// A parked-only replacement must never remove moving traffic or cars
// waiting at lights. Occupied vehicles require an active traffic replacement.
inline bool sweepVehicle(bool movingGate, bool parkedGate, bool occupied, bool still) {
    return occupied || !still ? movingGate : parkedGate;
}

inline bool replacementReady(bool live, bool hidden, bool parked, bool seated) {
    return live && !hidden && (parked || seated);
}

/// GET_ENTITY_POPULATION_TYPE values the game gives its own street (VISE ePopType: 1 random permanent, 2 random
/// patrol, 3 random scenario, 4 and 5 unnamed ambient, 6 seen on every street ped and car). 0 unknown, 7 mission, 8
/// replay, 9 tool and anything else is never touched.
inline bool ambientType(std::uint32_t type) { return type >= 1 && type <= 6; }

/// What the game says about one entity near the player.
struct Facts {
    bool script{};       ///< DOES_ENTITY_BELONG_TO_THIS_SCRIPT: ViceHook's (every SixM entity) or SixM's own
    bool player{};       ///< the local player's ped, or the car the player uses or last used
    bool scenario{};     ///< a ped using a scenario (shop staff a robbery takes over; VISE entity-lifecycle 3)
    bool scriptAboard{}; ///< a vehicle with a SixM ped in it (a replica rides a car the game made: never ours to take)
    bool known{};        ///< every read succeeded
    std::uint32_t type{};///< GET_ENTITY_POPULATION_TYPE
    // Added after `type` (review fixes), so positional initialisers of the fields above keep their meaning.
    /// 0.2.43 review fix 1: a ped at a robbery site (a shop's clerk or customer: _GET_NEAREST_ROBBERY_SITE finds a site
    /// within siteReachM of it), inside an interior, or seen so before (SiteSpared): a robbery takes the clerk out of its
    /// scenario (another player's alarm too), and removing it then ends the robbery mid-way.
    bool site{};
    /// 0.2.43 review fix 2: a train or carriage (IS_THIS_MODEL_A_TRAIN), or a vehicle attached to anything or pulling a
    /// trailer: deleting one of those (a carriage of a running train) crashes the game.
    bool train{};
    /// 0.2.43 review fix 6: a cop of the game's own (or a car with one in it) while the server runs no police of its own
    /// ([population.police] off): the game's police are then the only police.
    bool law{};
    /// Leave fix (audit #25): a mission entity of any script (IS_ENTITY_A_MISSION_ENTITY: a story mission's car or ped, a
    /// companion a script keeps) or a member of the player's group, or a car with one aboard: never the sweep's.
    bool mission{};
};
/// Whether a game entity near the player is local-only ambient population to remove while the gate is strict.
inline bool localAmbient(const Facts &f) {
    return f.known && !f.script && !f.player && !f.scenario && !f.scriptAboard && !f.site && !f.train && !f.law && !f.mission &&
           ambientType(f.type);
}

/// Metres: a ped this close to a robbery site's point is its staff or a customer (robbery_host.inl reads the player's site
/// within 30 m; a shop is smaller).
inline constexpr float siteReachM = 30.f;
/// Metres: while the player is this close to a robbery site (or inside), the game makes scenario people again (the
/// clerk of a store, a gas station, a liquor or jewellery store), before the player can see the counter.
inline constexpr float siteStaffReachM = 80.f;

/// 0.2.43 review fix 1: peds once seen at a robbery site stay spared for keepMs, wherever they go (a clerk who flees the
/// counter, a customer running out), so a robbery is never ended by the sweep. Keyed by the game's handle (a reused handle
/// only spares some other ped for a while). Pure; tests/npc_roles.cpp "ambient".
class SiteSpared {
  public:
    static constexpr std::uint64_t keepMs = 300000;
    static constexpr std::size_t most = 256;
    /// `a`, `b`: the game's 16-byte entity reference (ViceHook's Entity).
    void spare(std::uint64_t a, std::uint64_t b, std::uint64_t nowMs) {
        if (!a && !b) return;
        for (auto &e : list_)
            if (e.a == a && e.b == b) { e.at = nowMs; return; }
        if (list_.size() >= most) list_.erase(list_.begin());
        list_.push_back({a, b, nowMs});
    }
    bool spared(std::uint64_t a, std::uint64_t b, std::uint64_t nowMs) const {
        for (const auto &e : list_)
            if (e.a == a && e.b == b && nowMs >= e.at && nowMs - e.at < keepMs) return true;
        return false;
    }
    void prune(std::uint64_t nowMs) {
        std::erase_if(list_, [&](const Entry &e) { return nowMs < e.at || nowMs - e.at >= keepMs; });
    }
    std::size_t size() const { return list_.size(); }

  private:
    struct Entry { std::uint64_t a, b, at; };
    std::vector<Entry> list_;
};

/// At most this many removals per sweep (a removal costs 0.04-0.4 ms; both games ran at 9-24 FPS).
// Only behind the opaque loading curtain. Ordinary sweeps require an off-camera position.
inline bool coveredBay(float dx, float dy, float dz) {
    const float d2 = dx*dx + dy*dy;
    return d2 > 36.f && d2 <= 60.f*60.f && dz > -2.f && dz < 2.f;
}
// Empty, roadworthy local cars are evidence of a lot, never authority to
// delete a car. Repeated reports of the same space must not count twice.
struct ParkingSurvey {
    // Match TrafficConfig::parkedSpacing and TrafficDirector's minimum footprint.
    // Four reports that the server merges into two bays cannot sustain parking.
    static constexpr float spacing = 7.f;
    struct Bay { float x{}, y{}, z{}; std::uint64_t at{}; };
    Bay bays[4]{};
    std::uint64_t epoch{};
    void observe(std::uint64_t session, std::uint64_t now, float x, float y, float z) {
        if (epoch != session) { *this = {}; epoch = session; }
        auto *slot = &bays[0];
        for (auto &b : bays) {
            if (b.at && std::hypot(b.x-x,b.y-y) < spacing) { slot = &b; break; }
            if (b.at < slot->at) slot = &b;
        }
        *slot = {x,y,z,now};
    }
    bool ready(std::uint64_t session, std::uint64_t now, float x, float y, float z) const {
        if (!session || epoch != session) return false;
        for (const auto &b : bays) {
            if (!b.at || now < b.at || now - b.at > 3000 || !coveredBay(b.x-x,b.y-y,b.z-z)) return false;
            for (const auto &other : bays)
                if (&b != &other && std::hypot(b.x-other.x,b.y-other.y) < spacing) return false;
        }
        return true;
    }
};
inline bool outOfSightForSweep(bool projected, bool readOk, float metresSquared, bool vehicle) {
    const float radius = vehicle ? 40.f : 20.f;
    return readOk && !projected && metresSquared > radius * radius;
}
inline constexpr unsigned maxRemovalsPerSweep = 6;
inline constexpr std::uint64_t sweepEveryMs = 500, censusEveryMs = 10000;

/// The evidence counts of one sweep (the 10 s log line keeps the last one and the totals).
struct Census {
    unsigned localVehicles{}, localPeds{};      ///< the game's own near the player, after this sweep's removals
    unsigned scenarioPeds{}, keptOther{};       ///< left alone: scenario staff, other types (mission, unknown)
    unsigned removedVehicles{}, removedPeds{};  ///< this sweep
    unsigned localParked{};  ///< retained empty stationary ambient vehicles with a verified speed
};

/// 0.2.43 fix (crime must raise stars exactly as the game decides). The shared NPCs are deaf to events
/// on every screen (v0: their reactions are the server's states), and with only shared NPCs left (Strict) the game's own
/// witnesses were gone: a carjacking or a shooting could never be called in. The game's law system is left to decide:
/// while the local player commits a crime the game can see (shooting, jacking, melee), the shared NPCs near the player
/// in this game hear events for witnessWindowMs (they can witness and call it in; an owner's reaction is what everyone
/// sees, as its pose is shared), then they are deaf again. SixM never raises stars itself; the evidence line says how
/// many shared NPCs were near and what the game's wanted level was before and after.
struct WitnessWindow {
    static constexpr std::uint64_t witnessWindowMs = 10000, verdictAfterMs = 4000;
    static constexpr float witnessRangeM = 45.f;
    std::uint64_t until{}, crimeAt{};
    int starsBefore{-1};
    bool open{}, verdictDue{};
    /// One pass: `crime` the local player shoots, jacks or fights this pass. True while NPCs near hear events.
    bool update(bool crime, int stars, std::uint64_t nowMs) {
        if (crime) {
            if (!open) { starsBefore = stars; crimeAt = nowMs; verdictDue = true; }
            until = nowMs + witnessWindowMs;
        }
        open = until && nowMs < until;
        return open;
    }
    /// True once, verdictAfterMs after a crime opened the window: the moment to log what the game decided.
    bool verdict(std::uint64_t nowMs) {
        if (!verdictDue || nowMs - crimeAt < verdictAfterMs) return false;
        verdictDue = false;
        return true;
    }
};

/// 2026-12-18 follow-up: shared NPCs witness whoever's game runs them. The game that owns a witnessing NPC watches
/// the other players' replicas near it and reports what it saw (the server raises the criminal's stars; server/
/// combat_rules.hpp judgeWitness). Crime codes as the server's combat::Crime.
enum RemoteCrime : std::uint8_t { crimeNone = 0, crimeShooting = 1, crimeAssault = 2, crimeTheft = 3, crimeKilling = 4 };
/// What this game reads of one replica in a pass.
struct ReplicaDeeds {
    bool shooting{};        ///< IS_PED_SHOOTING on the replica (its owner's shots, replayed by weapon sync)
    bool meleeOnNpc{};      ///< in melee with a ped that is no player and no replica (a shared or the game's own NPC)
    bool meleeOnPlayer{};   ///< in melee with the local player or another replica: a fist fight, never a crime here
    bool killedNpc{};       ///< an NPC this game runs died with this replica named as its killer
    bool theft{};           ///< TheftWatch: it jacked a car and now sits in it
    float ownedNpcM{-1.f};  ///< the nearest NPC this game owns (-1: none): only an owned NPC witnesses here
};
inline constexpr float remoteWitnessRangeM = WitnessWindow::witnessRangeM;
/// The crime to report for one replica this pass (crimeNone: nothing). The most serious one wins; a fist fight between
/// players is never one; without an owned NPC near, this game saw nothing (another game's NPC reports it).
inline RemoteCrime remoteCrime(const ReplicaDeeds &d) {
    if (d.ownedNpcM < 0.f || d.ownedNpcM > remoteWitnessRangeM) return crimeNone;
    if (d.killedNpc) return crimeKilling;
    if (d.shooting) return crimeShooting;
    if (d.theft) return crimeTheft;
    if (d.meleeOnNpc && !d.meleeOnPlayer) return crimeAssault;
    return crimeNone;
}
/// A replica's car theft: a jacking seen, then the replica seated within theftWindowMs (the server wants the thief
/// seated: judgeWitness "not-in-a-car"). True once per jacking.
class TheftWatch {
  public:
    static constexpr std::uint64_t theftWindowMs = 15000;
    void jacking(std::uint64_t replica, std::uint64_t now) {
        for (auto &e : list_) if (e.replica == replica) { e.at = now; return; }
        if (list_.size() >= 32) list_.erase(list_.begin());
        list_.push_back({replica, now});
    }
    bool seated(std::uint64_t replica, std::uint64_t now) {
        for (auto it = list_.begin(); it != list_.end(); ++it)
            if (it->replica == replica) {
                const bool fresh = now >= it->at && now - it->at <= theftWindowMs;
                list_.erase(it);
                return fresh;
            }
        return false;
    }

  private:
    struct Entry { std::uint64_t replica, at; };
    std::vector<Entry> list_;
};
/// Where remote players' crimes happened lately: the owned NPCs within the witness range of one hear events for
/// WitnessWindow::witnessWindowMs (they flee, cower or call it in, and every screen sees it through their synced poses).
class RemoteCrimeSpots {
  public:
    static constexpr std::size_t most = 16;
    void add(float x, float y, float z, std::uint64_t now) {
        if (list_.size() >= most) list_.erase(list_.begin());
        list_.push_back({x, y, z, now});
    }
    bool around(float x, float y, float z, std::uint64_t now) const {  // (not "near": a Windows macro)
        for (const auto &s : list_) {
            const float dx = s.x - x, dy = s.y - y, dz = s.z - z;
            if (now >= s.at && now - s.at < WitnessWindow::witnessWindowMs &&
                dx * dx + dy * dy + dz * dz <= remoteWitnessRangeM * remoteWitnessRangeM)
                return true;
        }
        return false;
    }
    void prune(std::uint64_t now) {
        std::erase_if(list_, [&](const Spot &s) { return now < s.at || now - s.at >= WitnessWindow::witnessWindowMs; });
    }
    std::size_t size() const { return list_.size(); }

  private:
    struct Spot { float x, y, z; std::uint64_t at; };
    std::vector<Spot> list_;
};
/// One report per replica and crime per everyMs from this game (the server's own cooldown dedupes across games).
class WitnessThrottle {
  public:
    static constexpr std::uint64_t everyMs = 3000;
    bool due(std::uint64_t replica, RemoteCrime k, std::uint64_t now) {
        if (k == crimeNone) return false;
        for (auto &e : list_)
            if (e.replica == replica && e.crime == k) {
                if (now >= e.at && now - e.at < everyMs) return false;
                e.at = now;
                return true;
            }
        if (list_.size() >= 64) list_.erase(list_.begin());
        list_.push_back({replica, k, now});
        return true;
    }

  private:
    struct Entry { std::uint64_t replica; RemoteCrime crime; std::uint64_t at; };
    std::vector<Entry> list_;
};

}  // namespace sixm::larp::ambient
