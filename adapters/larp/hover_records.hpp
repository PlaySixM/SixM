#pragma once
// Skyhook rockets, the local channels between the game module and the networking client, and what one screen shows of a
// rocket. Pure data and rules (tests/hover_rocket_tests.cpp).
//
//   HoverAsksV1 (game module -> client): rockets fired, flares dropped, walls met; each goes to the server once.
//   HoverEventsV1 (client -> game module): what the server told. Places in the game's own frame, headings in radians
//   counter-clockwise as the game's.
//
// Both are rings with a running serial: a reader that missed a write catches up, one that starts late takes nothing old.
#include "../../shared/hover_rocket.hpp"
#include <array>
#include <cstdint>
#include <algorithm>
#include <optional>
#include <type_traits>
#include <vector>

namespace sixm::larp {

struct HoverAskRecord {
    std::uint32_t ring{}, serial{};
    std::uint8_t kind{}, pod{};
    std::uint16_t reserved{};
    std::uint32_t ageMs{};
    std::uint64_t bike{}, target{};
    double x{}, y{}, z{};
    float yaw{}, pitch{};  ///< radians, game frame
};
struct HoverAsksV1 {
    static constexpr auto channelName = L"HoverAsksV1";
    std::uint32_t layout{sizeof(HoverAsksV1)}, last{};
    std::uint64_t epoch{};
    std::array<HoverAskRecord, 16> list{};
    void add(HoverAskRecord a) {
        a.ring = ++last ? last : ++last;
        list[a.ring % list.size()] = a;
    }
};
static_assert(std::is_trivially_copyable_v<HoverAsksV1> && sizeof(HoverAskRecord) == 64);

struct HoverEvent {
    enum Type : std::uint8_t { none, launch, flares, end, ammo, refused };
    std::uint32_t ring{}, serial{};
    std::uint8_t type{}, pod{}, count{}, own{};  ///< own: about the local player's own bike or rocket
    std::uint32_t reserved{};
    std::uint64_t id{}, bike{}, target{}, received{};  ///< target: also the vehicle an end is on
    double x{}, y{}, z{};
    float yaw{}, pitch{}, speed{};
    std::uint32_t rockets{}, left{}, reloadMs{}, cooldownMs{}, lockM{};  ///< ammo; left: flares
    std::array<std::uint64_t, hover::maxFooled> ids{};      ///< flares: rockets; end: vehicles
    std::array<std::uint32_t, hover::maxEndHits> damage{};  ///< end
};
struct HoverEventsV1 {
    static constexpr auto channelName = L"HoverEventsV1";
    std::uint32_t layout{sizeof(HoverEventsV1)}, last{};
    std::uint64_t epoch{}, stamp{};
    std::array<HoverEvent, 48> list{};
    void add(HoverEvent e) {
        e.ring = ++last ? last : ++last;
        list[e.ring % list.size()] = e;
    }
};
static_assert(std::is_trivially_copyable_v<HoverEventsV1>);

template <class Ring> class HoverRingReader {
  public:
    template <class F> void read(const Ring &r, F &&f) {
        if (!r.epoch || r.layout != sizeof(Ring)) return;
        if (r.epoch != epoch_) {
            epoch_ = r.epoch;
            seen_ = r.last;
            return;
        }
        const auto n = std::uint32_t(r.list.size());
        std::uint32_t from = seen_ + 1;
        if (r.last - seen_ > n) from = r.last - n + 1;  // some were lost: the newest remain
        for (std::uint32_t s = from; s != r.last + 1; ++s)
            if (const auto &e = r.list[s % n]; s && e.ring == s) f(e);
        seen_ = r.last;
    }
    void reset() { *this = HoverRingReader{}; }

  private:
    std::uint64_t epoch_{};
    std::uint32_t seen_{};
};

/// The rockets one screen shows. The rider's own starts with the key press; another's a moment after the notice, since
/// other players' bikes are shown a moment late too. It goes off once: the rider's own where this game saw it meet
/// something, every other where the server says.
class RocketView {
  public:
    static constexpr double viewerWaitS = .12, blendS = .35, rushS = .2, holdS = .7, contactM = 3.2;
    struct Target { hover::Vec at, going; };
    struct Shown {
        std::uint64_t id{}, bike{}, target{};
        std::uint32_t serial{};
        bool own{}, decoyed{}, ending{}, holding{}, gone{};
        hover::Rocket fly{};
        hover::Vec decoy{}, off{}, endAt{};
        std::uint64_t endOn{};
        double left{}, wait{}, held{}, age{};
        hover::Vec at() const { return fly.at + off * std::max(0., 1 - age / blendS); }
    };
    struct Boom { hover::Vec at; bool own{}; };
    struct Met { std::uint32_t serial{}; std::uint32_t ageMs{}; hover::Vec at; };

    /// The local player fired.
    void fired(std::uint32_t serial, std::uint64_t bike, const hover::Vec &at, const hover::Vec &way, double speed, std::uint64_t target) {
        Shown s;
        s.own = true, s.serial = serial, s.bike = bike, s.target = target;
        s.fly.at = at, s.fly.way = way, s.fly.speed = speed;
        add(s);
    }
    /// `pod`: where this screen has that pod now, if it shows the bike.
    void launched(std::uint64_t id, std::uint32_t serial, bool own, std::uint64_t bike, std::uint64_t target, const hover::Vec &at, const hover::Vec &way, double speed,
                  const hover::Vec *pod) {
        if (own)
            for (auto &s : list_)
                if (s.own && !s.id && s.serial == serial) {
                    s.id = id;
                    s.target = target;  // the server's word on the lock
                    return;
                }
        if (std::any_of(list_.begin(), list_.end(), [&](const Shown &s) { return s.id == id; })) return;
        Shown s;
        s.id = id, s.serial = serial, s.bike = bike, s.target = target, s.own = own;
        s.fly.at = at, s.fly.way = way, s.fly.speed = speed;
        s.wait = own ? 0 : viewerWaitS;
        if (pod && (*pod - at).length() < 60) s.off = *pod - at;
        add(s);
    }
    void refused(std::uint32_t serial) {
        std::erase_if(list_, [&](const Shown &s) { return s.own && !s.id && s.serial == serial; });
    }
    void fooled(std::uint64_t id, const hover::Vec &to) {
        for (auto &s : list_)
            if (s.id == id && !s.ending) s.decoyed = true, s.decoy = to, s.holding = false;
    }
    /// `on`: a vehicle, then `at` is the offset from it.
    void ended(std::uint64_t id, std::uint64_t on, const hover::Vec &at) {
        for (auto &s : list_)
            if (s.id == id) {
                s.ending = true, s.endOn = on, s.endAt = at, s.held = 0;
                return;
            }
        Shown s;  // its launch was never seen: only the blast
        s.id = id, s.ending = true, s.endOn = on, s.endAt = at, s.held = rushS;
        add(s);
    }

    /// One frame. `find`: a vehicle as this screen shows it. `probe`: the first thing between two points of the rider's
    /// own rocket's way, if any.
    template <class Find, class Probe> void frame(double dt, Find &&find, Probe &&probe, std::vector<Boom> &booms, std::vector<Met> &met) {
        dt = std::clamp(dt, 0., .25);
        for (auto &s : list_) {
            std::optional<Target> aim;
            if (s.ending) {
                hover::Vec to = s.endAt;
                if (s.endOn) {
                    const auto on = find(s.endOn);
                    to = on ? on->at + s.endAt : s.fly.at;
                }
                s.held += dt;
                const double d = (to - s.fly.at).length();
                if (s.gone || s.held >= rushS || d < 4) {
                    if (!s.gone) booms.push_back({to, s.own});
                    s.gone = s.ending = true, s.held = 1e9;
                } else {
                    s.fly.at = s.fly.at + (to - s.fly.at) * std::min(1., dt / std::max(dt, rushS - s.held + dt));
                    s.off = {};
                }
                continue;
            }
            if (s.gone) {  // went off here already; stays a while to swallow the server's word on it
                s.held += dt;
                continue;
            }
            if (s.wait > 0) {
                s.wait -= dt;
                continue;
            }
            if (s.target && !s.decoyed) aim = find(s.target);
            if (s.holding) {  // it is there; the server has not said yet what came of it
                if (aim) s.fly.at = aim->at;
                s.held += dt;
                continue;
            }
            const hover::Vec was = s.at();
            for (s.left += dt; s.left >= hover::RocketRule::stepS; s.left -= hover::RocketRule::stepS) {
                s.age += hover::RocketRule::stepS;
                if (s.decoyed) s.fly.step(&s.decoy);
                else if (aim) s.fly.step(&aim->at, aim->going);
                else s.fly.step(nullptr);
                if (aim && (aim->at - s.fly.at).length() < contactM) {
                    s.held = 0;
                    if (s.own) booms.push_back({s.fly.at, true}), s.gone = true;
                    else s.holding = true;
                    break;
                }
            }
            if (s.own && !s.gone)
                if (const auto wall = probe(s, was, s.at())) {
                    booms.push_back({*wall, true});
                    met.push_back({s.serial, std::uint32_t(s.fly.age * 1000), *wall});
                    s.gone = true, s.held = 0;
                }
        }
        std::erase_if(list_, [](const Shown &s) {
            return s.held >= 1e8 || (s.holding && s.held > holdS) || (s.gone && s.held > 3) || s.fly.age > hover::RocketRule::lifeS + 1;
        });
    }
    const std::vector<Shown> &list() const { return list_; }
    /// In the air on this screen.
    static bool visible(const Shown &s) { return !s.gone && !(s.wait > 0) && !s.holding; }
    void clear() { list_.clear(); }

  private:
    std::vector<Shown> list_;
    void add(const Shown &s) {
        if (list_.size() >= 96) list_.erase(list_.begin());
        list_.push_back(s);
    }
};

}  // namespace sixm::larp
