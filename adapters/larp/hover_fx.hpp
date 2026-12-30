#pragma once
// Skyhook hoverbike, the look's decisions (docs/developers/HOVERBIKE_LOOK.md): what burns how strongly, how the blades
// stand, which bikes get the full look. Pure data and rules, no game calls (tests/hover_fx_tests.cpp);
// hover_skin_host.inl carries them out.
#include "hover_look.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <string_view>

namespace sixm::larp::hoverfx {

struct Colour { float r{}, g{}, b{}; };

// ---- where things are, bike-local metres ----
/// `own`: our model stands on the bike; else the stock Pulsebike, measured from its drawable (two exhausts, no pods).
struct Places {
    std::array<HoverPoint, 2> nozzle{};
    unsigned nozzles{};
    std::array<HoverPoint, 2> pod{};  ///< left, right: the muzzle flash
    HoverPoint flares{}, under{};
};
constexpr Places places(bool own) {
    return own ? Places{{{HoverPoints::nozzle, {}}}, 1, {{HoverPoints::podLeft, HoverPoints::podRight}}, {0.f, -.63f, -.45f}, {0.f, -.05f, -.68f}}
               : Places{{{{-.161f, -1.06f, -.166f}, {.161f, -1.06f, -.166f}}}, 2, {{{-.28f, 1.15f, .05f}, {.28f, 1.15f, .05f}}}, {0.f, -.90f, -.10f}, {0.f, 0.f, -.45f}};
}

// ---- effects ----
/// One name of an effect; the first that starts is kept for the session. `y`: it burns out of the back at yaw 0 (made
/// for a plane's nozzle) or needs turning by 180 degrees.
struct Effect { std::string_view asset, name; float scale{1}; bool turn{}; };
inline constexpr std::array jetNames{Effect{"veh_core", "veh_plane_afterburner"}, Effect{"core", "veh_plane_afterburner"},
                                     Effect{"core", "veh_exhaust_nitrous", 1.2f}};
inline constexpr std::array boostNames{Effect{"veh_core", "veh_exhaust_nitrous"}, Effect{"core", "veh_exhaust_nitrous"}};
inline constexpr std::array dustNames{Effect{"core", "veh_air_downwash_dirt"}, Effect{"core", "veh_air_downwash"},
                                      Effect{"veh_core", "veh_grd_disturb_dust_plane_jet"}};
inline constexpr std::array sprayNames{Effect{"core", "veh_air_downwash_water"}, Effect{"veh_core", "veh_grd_disturb_water_plane_jet"}};
inline constexpr std::array flareNames{Effect{"weap_core", "proj_trail_flare"}, Effect{"core", "proj_trail_flare"}};

constexpr float mix(float a, float b, float t) { return a + (b - a) * t; }
constexpr Colour mix(Colour a, Colour b, float t) { return {mix(a.r, b.r, t), mix(a.g, b.g, t), mix(a.b, b.b, t)}; }
inline float unit(float v) { return std::isfinite(v) ? std::clamp(v, 0.f, 1.f) : 0.f; }

inline constexpr Colour idleGlow{1.f, .50f, .14f}, fullJet{1.f, .62f, .26f}, boostJet{1.f, .80f, .55f};

/// What the engine shows now. heat: 0 idle .. 1 full; everything 0 when hover is off.
struct Burn {
    float heat{}, scale{}, boost{};
    Colour jet{};
    float lightRange{}, lightStrength{}, wash{};  ///< wash: dust or spray under the bike, 0 none .. 1
};
/// How hard the engine works, before easing: pushing, moving and hanging in the air all cost thrust.
inline float demand(const HoverLook &l) {
    if (!l.engaged) return 0.f;
    const float push = unit(std::abs(l.throttle)) * (l.throttle < 0 ? .5f : 1.f), going = unit(l.speed / 55.f);
    return unit(std::max({push * .75f + going * .25f, going * .6f, l.airborne ? .18f : 0.f, unit(l.boost)}));
}
inline Burn burn(const HoverLook &l, float heat) {
    Burn b;
    if (!l.engaged) return b;
    b.heat = unit(heat), b.boost = unit(l.boost);
    b.jet = mix(mix(idleGlow, fullJet, b.heat), boostJet, b.boost);
    b.scale = mix(mix(.12f, .40f, b.heat), .56f, b.boost);
    b.lightRange = mix(mix(1.8f, 5.f, b.heat), 8.f, b.boost);
    b.lightStrength = mix(mix(1.5f, 6.f, b.heat), 14.f, b.boost);
    // Air pressed down reaches the ground up to 7 m below; unknown height: none rather than dust in the sky.
    if (std::isfinite(l.height) && l.height >= 0.f && l.height < 7.f) {
        const float close = 1.f - l.height / 7.f;
        b.wash = close * close * mix(.45f, 1.f, std::max(b.heat, b.boost));
    }
    return b;
}
/// Eased by time, not by frames: up in about a third of a second, down slower.
inline float eased(float now, float to, float dt) {
    dt = std::isfinite(dt) ? std::clamp(dt, 0.f, .25f) : 0.f;
    return now + (to - now) * (1.f - std::exp(-dt * (to > now ? 6.f : 3.f)));
}

// ---- serials ----
/// Counts up elsewhere; how many are new here. The first sight of a bike plays nothing, nor does a jump of many.
struct Serial {
    std::uint32_t seen{};
    bool known{};
    unsigned fresh(std::uint32_t now) {
        const std::uint32_t n = now - seen;
        const bool play = known && n >= 1 && n <= 4;
        known = true, seen = now;
        return play ? n : 0;
    }
};

// ---- which bikes get what ----
enum class Share : std::uint8_t { none, pose, full };  ///< nothing; the props only; effects too
/// The nearest `most` within `reach` metres get everything; a bike that has it keeps it a little longer.
class Crowd {
  public:
    static constexpr unsigned most = 8;
    static constexpr float reach = 130.f, away = 420.f;
    Share see(Id bike, float metres, std::uint64_t now) {
        if (!std::isfinite(metres)) metres = away + 1;
        auto &s = bikes_[bike];
        s.metres = metres, s.at = now;
        unsigned nearer = 0;
        for (auto it = bikes_.begin(); it != bikes_.end();) {
            if (now - it->second.at > 1000) { it = bikes_.erase(it); continue; }
            const auto &o = it->second;
            // One that has it counts as 3 m nearer: two at the same distance don't take turns.
            const float a = o.metres - (o.full ? 3.f : 0.f), b = metres - (s.full ? 3.f : 0.f);
            nearer += it->first != bike && (a < b || (a == b && it->first < bike));
            ++it;
        }
        s.full = nearer < most && metres < reach + (s.full ? 15.f : 0.f);
        return s.full ? Share::full : metres < away ? Share::pose : Share::none;
    }
    void drop(Id bike) { bikes_.erase(bike); }
    unsigned full() const { return unsigned(std::count_if(bikes_.begin(), bikes_.end(), [](const auto &b) { return b.second.full; })); }

  private:
    struct One { float metres{}; std::uint64_t at{}; bool full{}; };
    std::map<Id, One> bikes_;
};

// ---- the blades ----
struct Pose { HoverPoint at{}, turn{}; };  ///< turn: radians about x, y, z, applied y, x, z (the game's order 2)
using Matrix = std::array<std::array<double, 3>, 3>;
/// Radians about x, y, z of R = Rz Rx Ry.
inline HoverPoint angles(const Matrix &m) {
    return {float(std::asin(std::clamp(m[2][1], -1., 1.))), float(std::atan2(-m[2][0], m[2][2])), float(std::atan2(-m[0][1], m[1][1]))};
}
inline Matrix matrix(const HoverPoint &a) {
    const double cx = std::cos(a.x), sx = std::sin(a.x), cy = std::cos(a.y), sy = std::sin(a.y), cz = std::cos(a.z), sz = std::sin(a.z);
    return {{{cz * cy - sz * sx * sy, -sz * cx, cz * sy + sz * sx * cy}, {sz * cy + cz * sx * sy, cz * cx, sz * sy - cz * sx * cy}, {-cx * sy, sx, cx * cy}}};
}
/// The fins: one prop a side, made in the bike's own place as they hang below it. Both of a side turn about one line along the
/// belly (tools/hoverbike/skyhook.py HINGE, SPREAD): t 0 hanging .. 1 risen, in flight. Side 0 right, 1 left, its mirror image.
/// `lift`: the whole model higher (HoverPoints::standsUp).
inline constexpr HoverPoint finHinge{.105f, 0.f, -.552f};
inline constexpr float finRise = 24.f * 3.14159265f / 180.f;
inline Pose finPose(unsigned side, float t, float lift = 0.f) {
    const float s = side & 1 ? -1.f : 1.f, a = -finRise * unit(t), c = std::cos(a), n = std::sin(a);
    return {{s * (finHinge.x - (c * finHinge.x + n * finHinge.z)), 0.f, finHinge.z - (c * finHinge.z - n * finHinge.x) + lift}, {0.f, s * a, 0.f}};
}
/// How high our model stands on its carrier: up when hover is off, down again when it hovers; `now` of the last frame.
inline float standing(float now, bool hovers, float dt) {
    const float most = HoverPoints::standsUp / .35f * std::clamp(std::isfinite(dt) ? dt : 0.f, 0.f, .25f);
    return now + std::clamp((hovers ? 0.f : HoverPoints::standsUp) - now, -most, most);
}
inline bool bladeMoved(float shown, float now) { return shown < 0.f || std::abs(shown - now) > .004f || ((now <= 0.f || now >= 1.f) && shown != now); }

// ---- flares ----
/// Six burning flares thrown down and back, each on its own way. World metres.
struct Flare { double x{}, y{}, z{}; float vx{}, vy{}, vz{}, left{}; };
inline constexpr unsigned flaresAtOnce = 6;
inline constexpr float flareLasts = 2.6f;
inline Flare thrown(unsigned i, double x, double y, double z, float yaw, float vx, float vy, float vz) {
    const float side = (float(i % flaresAtOnce) - 2.5f) / 2.5f, a = yaw + side * 1.1f;  // a fan behind the bike
    const float push = 7.f + 1.5f * std::abs(side);
    return {x, y, z, vx * .55f + std::sin(a) * push, vy * .55f - std::cos(a) * push, vz * .3f - 1.5f, flareLasts + .12f * float(i % 3)};
}
/// False: burnt out.
inline bool fly(Flare &f, float dt) {
    dt = std::isfinite(dt) ? std::clamp(dt, 0.f, .1f) : 0.f;
    f.left -= dt;
    const float drag = std::exp(-dt * .9f);
    f.vx *= drag, f.vy *= drag, f.vz = f.vz * drag - 5.f * dt;
    f.x += double(f.vx) * dt, f.y += double(f.vy) * dt, f.z += double(f.vz) * dt;
    return f.left > 0.f;
}
/// Magnesium light: hard white, flickering, going out at the end.
inline float flareLight(const Flare &f, std::uint64_t now, unsigned i) {
    const float flicker = .8f + .2f * std::sin(float(now % 100000) * .045f + float(i) * 2.1f);
    return 9.f * flicker * unit(f.left / .5f);
}

}  // namespace sixm::larp::hoverfx
