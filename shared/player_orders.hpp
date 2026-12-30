#pragma once
// What a server's scripts order for one player (0.2.49): weapons (msix.weapons), restraints (msix.players.control) and the
// engine of the vehicle they drive (/engineon). The server half is server/player_loadout.hpp; the events player.loadout,
// player.control, player.poses and player.engine become fields of the presentation record (shared/presentation.hpp), and
// the game does them: player_orders_host.inl, and for the weapons the SixM Menu (adapters/menu/loadout_menu.inl), the only
// plugin that can hand out a weapon. Plain data and pure rules: tests/player_orders_tests.cpp.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

namespace sixm::orders {

/// One player.loadout notice: clear, then take, then give; once per serial.
struct Loadout {
    static constexpr std::size_t maxGive = 16, maxTake = 32;
    static constexpr std::int32_t maxAmmo = 9999;
    struct Give {
        std::uint32_t hash{};
        std::int32_t ammo{-1};  ///< exactly this many rounds of its type afterwards; -1: as the game gives it
    };
    std::uint32_t serial{};
    std::uint8_t clear{}, giveCount{}, takeCount{}, reserved{};
    std::array<Give, maxGive> give{};
    std::array<std::uint32_t, maxTake> take{};
};
/// The orders not older than the last clear, oldest first. What does not fit pushes the oldest out.
struct Loadouts {
    static constexpr std::size_t most = 8;
    std::uint32_t count{}, reserved{};
    std::array<Loadout, most> list{};
    /// False: a serial this list already had (a notice told twice).
    bool add(const Loadout &o) {
        if (!o.serial || (count && o.serial <= list[count - 1].serial)) return false;
        if (o.clear) count = 0;  // everything before it is gone anyway
        if (count == most) {
            std::move(list.begin() + 1, list.end(), list.begin());
            --count;
        }
        list[count++] = o;
        return true;
    }
};

/// [population] keep_out: the places where the game puts none of its own parked vehicles (a helipad a script uses).
struct KeepOut {
    static constexpr std::size_t most = 32;
    struct Place { float x{}, y{}, z{}, radius{}; };
    std::uint32_t count{};
    std::array<Place, most> places{};
    static bool inside(const Place &p, float x, float y, float z) {
        const float dx = x - p.x, dy = y - p.y;
        return dx * dx + dy * dy <= p.radius * p.radius && z - p.z < height(p) && p.z - z < height(p);
    }
    static float height(const Place &p) { return p.radius < 10.f ? 10.f : p.radius; }  ///< up and down
    [[nodiscard]] bool has(float x, float y, float z) const {
        for (std::uint32_t i = 0; i < count && i < most; ++i)
            if (inside(places[i], x, y, z)) return true;
        return false;
    }
};

/// The player's restraints; none set: normal.
enum Control : std::uint32_t { handsUp = 1, cuffed = 2, frozen = 4, noWeapons = 8, noVehicles = 16 };
enum class Pose : std::uint32_t { none, handsUp, cuffed };
inline Pose poseOf(std::uint32_t control) { return control & cuffed ? Pose::cuffed : control & handsUp ? Pose::handsUp : Pose::none; }

/// What the game keeps from the player this frame. The camera, the menus, chat and voice always stay.
struct Blocked {
    bool move{};      ///< walking, running, jumping, cover; in a vehicle: driving
    bool fight{};     ///< drawing, aiming, shooting, hitting
    bool enter{};     ///< getting into a vehicle
    bool acrobat{};   ///< jumping, climbing, cover (hands are tied)
    bool any() const { return move || fight || enter || acrobat; }
};
/// vehicle_keys = false: the doors of a street car open too ("F (Clone Key)" grey, only the window
/// left). A car of the server or a player keeps its own lock, and one somebody sits in stays as the game has it.
inline constexpr float streetCarM = 8.f;
inline bool opensStreetCar(float metres, bool serverCar, bool occupied) { return metres <= streetCarM && !serverCar && !occupied; }

inline Blocked blocked(std::uint32_t c, bool inVehicle) {
    Blocked b;
    b.move = (c & (frozen | handsUp)) != 0 || (inVehicle && (c & noVehicles));
    b.fight = (c & (noWeapons | handsUp | cuffed)) != 0;
    b.enter = !inVehicle && (c & (noVehicles | frozen | handsUp)) != 0;  // somebody in a vehicle may always get out
    b.acrobat = b.move || (c & cuffed);
    return b;
}

/// The game removes weapons by carry class, the first of the class it finds. `own`: the classes of the weapons a story
/// character owns (-1 unknown); none on a body SixM made. False: one of the player's own could go.
inline bool mayRemoveClass(int cls, const std::vector<int> &own) {
    for (const int c : own)
        if (c == cls || c < 0) return false;
    return true;
}
/// The menu's side of the loadouts: which order is next, and when everything goes back. A story character keeps its weapons
/// in the story save, so what it carried before the first order is remembered per body and put back once the session has
/// been gone for graceMs; story saves stay blocked until settled().
class LoadoutPlan {
  public:
    static constexpr std::uint64_t settleMs = 1000;  ///< alive and free this long before anything is done
    static constexpr std::uint64_t graceMs = 1500;
    static constexpr std::uint64_t busyMs = 60000;   ///< a job that never reported
    struct Step {
        enum Kind { nothing, order, putBack } kind{nothing};
        Loadout order_{};
        std::uint64_t body{};  ///< putBack: whose
    };
    struct Held { std::uint32_t hash{}; std::int32_t ammo{-1}; };

    /// `body`: the player's ped (0: none), `free`: alive, no cutscene, fade, arrest or match.
    Step step(std::uint64_t now, bool live, std::uint64_t session, const Loadouts &orders, std::uint64_t body, bool free) {
        if (busy_ && now - busySince_ < busyMs) return {};
        busy_ = false;
        if (live) {
            liveAt_ = now ? now : 1;
            if (session != session_) {
                // Another session without a gap: the body is put right first.
                if (session_ && !before_.empty()) return start(now, back());
                session_ = session;
                done_ = 0;
            }
        } else {
            if (session_ && now - liveAt_ < graceMs) return {};
            session_ = 0;
            done_ = 0;
            return before_.empty() ? Step{} : start(now, back());
        }
        if (!body || !free || body != body_) {
            body_ = body;
            freeSince_ = now;
            return {};
        }
        if (now - freeSince_ < settleMs) return {};
        for (std::uint32_t i = 0; i < orders.count && i < orders.list.size(); ++i)
            if (orders.list[i].serial > done_) {
                Step s;
                s.kind = Step::order;
                s.order_ = orders.list[i];
                s.body = body;
                return start(now, s);
            }
        return {};
    }
    /// Before the first order on a body: what it carried. Only the first time counts.
    bool knows(std::uint64_t body) const { return before_.count(body) != 0; }
    void remember(std::uint64_t body, std::vector<Held> carried) { before_.emplace(body, std::move(carried)); }
    const std::vector<Held> *before(std::uint64_t body) const {
        const auto it = before_.find(body);
        return it == before_.end() ? nullptr : &it->second;
    }
    void orderDone(std::uint32_t serial) { busy_ = false; done_ = std::max(done_, serial); }
    void putBackDone(std::uint64_t body) { busy_ = false; before_.erase(body); }
    /// The job could not be queued: the same step comes again.
    void cancel() { busy_ = false; }
    bool settled() const { return before_.empty() && !busy_; }
    std::uint32_t done() const { return done_; }

  private:
    Step back() const {
        Step s;
        s.kind = Step::putBack;
        s.body = before_.begin()->first;
        return s;
    }
    Step start(std::uint64_t now, const Step &s) {
        busy_ = true;
        busySince_ = now;
        return s;
    }
    std::map<std::uint64_t, std::vector<Held>> before_;
    std::uint64_t session_{}, body_{}, freeSince_{}, liveAt_{}, busySince_{};
    std::uint32_t done_{};
    bool busy_{};
};

/// The engine order: once per serial, while fresh, by the driver only; read back a moment later.
class EngineOrder {
  public:
    static constexpr std::uint64_t freshMs = 10000, checkMs = 1500;
    enum class Do { nothing, set, notDriver, failed };
    /// `running` counts only for the check. `vehicle`: a key of the vehicle, 0 none.
    Do step(std::uint32_t serial, bool on, std::uint64_t stamp, std::uint64_t vehicle, bool driver, bool running, std::uint64_t now) {
        if (serial != done_) {
            done_ = serial;
            checkAt_ = 0;
            if (!serial || !stamp || stamp > now || now - stamp > freshMs) return Do::nothing;
            if (!vehicle || !driver) return Do::notDriver;
            vehicle_ = vehicle;
            on_ = on;
            checkAt_ = now + checkMs;
            return Do::set;
        }
        if (!checkAt_ || now < checkAt_) return Do::nothing;
        checkAt_ = 0;
        return vehicle == vehicle_ && driver && on_ && !running ? Do::failed : Do::nothing;
    }
    void session() { done_ = 0; checkAt_ = 0; }

  private:
    std::uint32_t done_{};
    std::uint64_t vehicle_{}, checkAt_{};
    bool on_{};
};

}  // namespace sixm::orders
