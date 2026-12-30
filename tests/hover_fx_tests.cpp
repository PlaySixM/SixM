// The Skyhook's look without a game (adapters/larp/hover_fx.hpp).
#include "adapters/larp/flight_bike.hpp"
#include "adapters/larp/hover_fx.hpp"
#include <iostream>
#include <stdexcept>
#include <string>

using namespace sixm;
using namespace sixm::larp;
using namespace sixm::larp::hoverfx;

static void check(bool ok, const std::string &what) {
    if (!ok) throw std::runtime_error(what);
}

int main() try {
    // A server without hoverbikes: the older flying Pulsebike has no hover state and gets nothing of this look.
    DesiredCar other;
    other.model = flight::donor, other.flags = carFlying | carBoosting;
    check(flight::observerFlying(other, flight::donor) && !flight::observerHovering(other, flight::donor), "the older flying Pulsebike is no Skyhook");
    other.flags |= carHover;
    check(flight::observerHovering(other, flight::donor) && !flight::observerHovering(other, 1), "a Skyhook in hover is one, another model is not");
    other.flags = carHover;
    check(!flight::observerHovering(other, flight::donor), "on its wheels it does not hover");
    // Off: nothing burns. Harder work: hotter, longer, brighter. Boost: most of all.
    HoverLook l;
    l.height = .4f;
    check(demand(l) == 0.f && burn(l, 1.f).lightStrength == 0.f && burn(l, 1.f).wash == 0.f, "a bike with hover off burns nothing");
    l.engaged = true;
    const auto idle = burn(l, demand(l));
    l.throttle = 1.f, l.speed = 40.f;
    const auto full = burn(l, demand(l));
    l.boost = 1.f;
    const auto boosted = burn(l, demand(l));
    check(idle.scale > 0.f && idle.scale < full.scale && full.scale < boosted.scale, "the jet grows with throttle and boost");
    check(idle.lightStrength < full.lightStrength && full.lightStrength < boosted.lightStrength, "so does its light");
    check(idle.wash > 0.f, "a hovering bike stirs dust");
    l.height = -1.f;
    check(burn(l, 1.f).wash == 0.f, "unknown height: no dust in the sky");
    l.height = 30.f;
    check(burn(l, 1.f).wash == 0.f, "no dust from 30 m up");
    l.speed = l.throttle = l.boost = NAN, l.height = NAN;
    const auto odd = burn(l, demand(l));
    check(std::isfinite(odd.scale + odd.heat + odd.lightRange + odd.jet.r) && odd.wash == 0.f, "broken numbers stay out of the game");
    float slow = 0.f, quick = 0.f;
    for (int i = 0; i < 30; ++i) slow = eased(slow, 1.f, 1.f / 30);
    for (int i = 0; i < 120; ++i) quick = eased(quick, 1.f, 1.f / 120);
    check(std::abs(slow - quick) < .001f, "the same at 30 and 120 frames a second");

    // Serials: nothing on first sight or after a long gap; a skipped frame loses nothing.
    Serial s;
    check(s.fresh(7) == 0 && s.fresh(7) == 0 && s.fresh(8) == 1 && s.fresh(10) == 2 && s.fresh(500) == 0 && s.fresh(501) == 1 && s.fresh(0) == 0, "serials");

    // The fins: one prop a side turns about the line along the belly. Hanging it is as it was made; risen, the outer end
    // is higher and every point keeps its distance from the hinge; left mirrors right.
    const auto put = [](const hoverfx::Pose &p, const HoverPoint &q) {
        const auto m = matrix(p.turn);
        return HoverPoint{float(p.at.x + m[0][0] * q.x + m[0][1] * q.y + m[0][2] * q.z), float(p.at.y + m[1][0] * q.x + m[1][1] * q.y + m[1][2] * q.z),
                          float(p.at.z + m[2][0] * q.x + m[2][1] * q.y + m[2][2] * q.z)};
    };
    const HoverPoint tip{.745f, .995f, -.76f}, leftTip{-.745f, .995f, -.76f};
    for (int i = 0; i <= 100; ++i) {
        const float t = i / 100.f;
        const auto a = put(finPose(0, t), tip), b = put(finPose(1, t), leftTip), h = put(finPose(0, t), finHinge);
        check(std::abs(a.x + b.x) < 1e-5f && std::abs(a.z - b.z) < 1e-5f && a.y == b.y, "the left fins mirror the right ones");
        check(std::abs(h.x - finHinge.x) < 1e-5f && std::abs(h.z - finHinge.z) < 1e-5f, "the hinge stays");
        check(std::abs(std::hypot(a.x - finHinge.x, a.z - finHinge.z) - std::hypot(tip.x - finHinge.x, tip.z - finHinge.z)) < 1e-4f, "it turns, it does not stretch");
        check(a.z >= HoverPoints::feet - 1e-4f, "nothing hangs lower than the feet");
    }
    check(std::abs(put(finPose(0, 0), tip).z - tip.z) < 1e-6f && put(finPose(0, 1), tip).z > tip.z + .2f, "risen in flight");
    check(std::abs(put(finPose(0, 1), tip).x - .7752f) < .01f, "24 degrees");
    // On its feet when nobody hovers it (the carrier's wheels hold its origin about .47 up), down on the cushion within half a second.
    check(std::abs(.47f + HoverPoints::standsUp + HoverPoints::feet) < .02f, "it stands on its feet");
    float up = HoverPoints::standsUp;
    for (int i = 0; i < 30; ++i) up = standing(up, true, 1 / 60.f);
    check(up == 0.f && std::abs(standing(0, false, 1.f) - 0) <= HoverPoints::standsUp && std::isfinite(standing(0, false, NAN)), "and comes down when it hovers");
    check(places(true).nozzles == 1 && places(true).nozzle[0].y == -1.47f && places(true).pod[1].x == .128f && places(true).pod[0].z == .238f, "the model's own points");
    check(bladeMoved(-1.f, 0.f) && !bladeMoved(.5f, .502f) && bladeMoved(.5f, .52f) && bladeMoved(.998f, 1.f) && !bladeMoved(1.f, 1.f), "blades move only when they do");

    // 32 bikes: eight get everything, the rest the pose, and two at the border don't take turns.
    Crowd crowd;
    std::uint64_t now = 1000;
    for (int f = 0; f < 3; ++f, now += 16)
        for (Id b = 1; b <= 32; ++b) crowd.see(b, 5.f * float(b), now);
    check(crowd.full() == Crowd::most, "eight full looks, got " + std::to_string(crowd.full()));
    check(crowd.see(1, 5.f, now) == Share::full && crowd.see(20, 100.f, now) == Share::pose && crowd.see(32, 900.f, now) == Share::none, "shares");
    int swaps = 0;
    Share was = crowd.see(8, 40.f, now);
    for (int f = 0; f < 200; ++f, now += 16)
        for (Id b = 1; b <= 32; ++b) {
            const auto got = crowd.see(b, b == 8 ? 41.f + (f & 1) : b == 9 ? 41.5f : 5.f * float(b), now);
            if (b == 8) swaps += got != was, was = got;
        }
    check(swaps <= 1, "no flicker at the border");
    for (Id b = 1; b <= 8; ++b) crowd.drop(b);
    for (int f = 0; f < 3; ++f, now += 16)
        for (Id b = 9; b <= 32; ++b) crowd.see(b, 3.f * float(b), now);
    check(crowd.full() == Crowd::most, "the next ones move up");
    check(crowd.see(9, NAN, now) == Share::none, "a bike nowhere gets nothing");

    // Flares: burn about 2.6 s, fall, end behind the bike; the same whatever the frame rate.
    auto a = thrown(2, 0, 0, 50, 0.f, 0, 20, 0), b = a;
    for (int i = 0; i < 60; ++i) fly(a, 1.f / 30);
    for (int i = 0; i < 240; ++i) fly(b, 1.f / 120);
    check(std::abs(a.y - b.y) < .5 && std::abs(a.z - b.z) < .5, "flares fly the same at any frame rate");
    check(a.z < 50 && a.y < 40 && !(a.vy > 20), "they fall behind");
    int lasts = 0;
    while (fly(a, 1.f / 30) && lasts < 1000) ++lasts;
    check(lasts < 40, "and burn out");
    std::cout << "hover look: ok\n";
    return 0;
} catch (const std::exception &e) {
    std::cerr << "FAILED: " << e.what() << "\n";
    return 1;
}
