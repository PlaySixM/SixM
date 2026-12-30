// The hero cape's cloth (shared/hero_cape.hpp): it stays whole, off the body, the same at every frame rate, and behind a
// flying hero. `hero-cape-tests dump <file>` writes the frames of the demo flight (docs/developers/HERO_LOOKS.md).
#include "shared/hero_cape.hpp"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
namespace {
using namespace sixm::hero::cape;
void check(bool ok, const std::string &what) { if (!ok) throw std::runtime_error(what); }

// A person 1.8 m tall, feet at z -1: upright at lean 0, face down at lean 90, flying toward -y.
Body person(float lean, V3 velocity) {
    const float a = lean * 3.14159265f / 180.f, s = std::sin(a), c = std::cos(a);
    const auto turn = [&](V3 p) { return V3{p.x, p.y * c - p.z * s, p.y * s + p.z * c}; };
    Body b;
    b.left = turn({-0.17f, 0.115f, 0.545f}); b.right = turn({0.17f, 0.115f, 0.545f});
    b.back = turn({0, 1, 0}); b.down = turn({0, 0, -1}); b.velocity = velocity;
    const Capsule all[] = {{{-0.16f, 0.03f, 0.42f}, {0.16f, 0.03f, 0.42f}, 0.125f}, {{-0.06f, 0.005f, 0.33f}, {-0.05f, 0.005f, 0.05f}, 0.15f},
                           {{0.06f, 0.005f, 0.33f}, {0.05f, 0.005f, 0.05f}, 0.15f}, {{-0.08f, 0.02f, -0.03f}, {0.08f, 0.02f, -0.03f}, 0.145f},
                           {{-0.10f, 0.02f, -0.08f}, {-0.15f, 0.03f, -0.50f}, 0.105f}, {{0.10f, 0.02f, -0.08f}, {0.15f, 0.03f, -0.50f}, 0.105f},
                           {{-0.15f, 0.04f, -0.50f}, {-0.18f, 0.055f, -0.92f}, 0.085f}, {{0.15f, 0.04f, -0.50f}, {0.18f, 0.055f, -0.92f}, 0.085f},
                           {{-0.21f, 0.03f, 0.40f}, {-0.42f, 0.02f, 0.17f}, 0.075f}, {{0.21f, 0.03f, 0.40f}, {0.42f, 0.02f, 0.17f}, 0.075f}};
    for (const auto &k : all) b.capsules[b.count++] = {turn(k.a), turn(k.b), k.r};
    return b;
}
// The demo: stand, take off, hover, fly, boost, brake, land.
Body demo(float t) {
    struct Key { float t, lean, vy, vz; };
    static constexpr Key keys[] = {{0, 0, 0, 0}, {1.6f, 0, 0, 0}, {1.9f, 4, 0, 9}, {2.7f, 4, 0, 4}, {3.3f, 6, 0, 0.3f}, {4.4f, 6, -2, 0.3f}, {5.3f, 62, -35, 0},
                                   {6.4f, 80, -45, 0}, {7.0f, 80, -45, 0}, {7.4f, 86, -80, 0}, {9.2f, 86, -80, 0}, {10.2f, -8, -14, -2}, {11.0f, 2, -2, -4}, {11.5f, 0, 0, 0}, {14, 0, 0, 0}};
    std::size_t i = 0;
    while (i + 2 < std::size(keys) && t > keys[i + 1].t) ++i;
    const Key &a = keys[i], &b = keys[i + 1];
    float u = std::clamp((t - a.t) / (b.t - a.t), 0.f, 1.f);
    u = u * u * (3 - 2 * u);
    const auto m = [u](float p, float q) { return p + (q - p) * u; };
    return person(m(a.lean, b.lean), {0, m(a.vy, b.vy), m(a.vz, b.vz)});
}
float deepest(const Cape &cape, const Body &b) {
    float worst = 0;
    for (std::size_t i = Cape::across; i < Cape::points; ++i)
        for (std::size_t k = 0; k < b.count; ++k) {
            const auto &c = b.capsules[k];
            const V3 ab = c.b - c.a, p = cape.all()[i];
            const float t = std::clamp(dot(p - c.a, ab) / dot(ab, ab), 0.f, 1.f);
            worst = std::max(worst, c.r - length(p - (c.a + ab * t)));
        }
    return worst;
}
float stretch(const Cape &cape) {
    float worst = 0;
    for (std::size_t r = 1; r + 1 < Cape::along; ++r)
        for (std::size_t c = 0; c < Cape::across; ++c) worst = std::max(worst, length(cape.at(r, c) - cape.at(r + 1, c)) / Cape::rest(r, c, r + 1, c) - 1.f);
    return worst;
}
V3 hem(const Cape &c) { V3 s; for (std::size_t k = 0; k < Cape::across; ++k) s = s + c.at(Cape::along - 1, k) * (1.f / Cape::across); return s; }

void tests() {
    for (const float fps : {20.f, 30.f, 60.f, 144.f}) {
        Cape cape;
        float in = 0, long_ = 0, jerk = 0;
        V3 last{}; float lastTime = -1;
        for (float t = 0; t < 14; t += 1 / fps) {
            const Body b = demo(t);
            cape.update(b, 1 / fps);
            in = std::max(in, deepest(cape, b));
            long_ = std::max(long_, stretch(cape));
            for (const auto &p : cape.all()) check(std::isfinite(p.x + p.y + p.z) && length(p) < 3.f, "a point left the hero");
            if (lastTime >= 0) jerk = std::max(jerk, length(hem(cape) - last) * fps);
            last = hem(cape); lastTime = t;
        }
        std::printf("%3.0f fps: deepest in the body %.1f mm, longest link +%.1f %%, hem %.1f m/s at most\n", double(fps), double(in * 1000), double(long_ * 100), double(jerk));
        check(in < 0.03f, "the cape goes into the body");
        check(long_ < 0.25f, "the cape stretches");
        check(jerk < 25.f, "the cape snaps");
    }
    // Standing it hangs down the back; flying it streams behind, above the legs.
    Cape cape;
    for (int i = 0; i < 300; ++i) cape.update(person(0, {}), 1 / 30.f);
    check(hem(cape).z < -0.45f && hem(cape).y > 0.02f && hem(cape).y < 0.7f, "hangs behind the hero");
    for (int i = 0; i < 90; ++i) cape.update(person(80, {0, -60, 0}), 1 / 30.f);
    check(hem(cape).y > 0.4f && hem(cape).z > -0.25f, "streams behind in flight");
    // The same at every frame rate (steps of 1/120 s): 60 and 120 fps agree on a steady body.
    Cape a, b;
    a.reset(person(0, {})); b.reset(person(0, {}));
    for (int i = 0; i < 120; ++i) a.update(person(0, {}), 1 / 60.f);
    for (int i = 0; i < 240; ++i) b.update(person(0, {}), 1 / 120.f);
    check(length(hem(a) - hem(b)) < 0.03f, "60 and 120 fps agree");
    // A teleport or a long gap lays it out again; a bad time does nothing.
    Body far = person(0, {});
    far.left.x += 50; far.right.x += 50;
    a.update(far, 1 / 60.f);
    check(std::fabs(hem(a).x - 50) < 0.1f, "a jump of the body: laid out again there");
    const V3 before = hem(a);
    a.update(far, -1.f); a.update(far, std::nanf(""));
    check(length(hem(a) - before) == 0, "no time, no step");
    // The cost, for 12 heroes at once (the trail limit).
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 600; ++i) b.update(demo(float(i) / 60), 1 / 60.f);
    std::printf("one cape, one frame at 60 fps: %.0f us\n", std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 600);
}
int dump(const char *path) {
    std::ofstream f(path, std::ios::binary);
    if (!f) return 1;
    Cape cape;
    for (int i = 0; i < 14 * 30; ++i) {
        const float t = float(i) / 30;
        const Body b = demo(t);
        cape.update(b, 1 / 30.f);
        const float lean = std::atan2(b.down.y, -b.down.z) * 57.29578f;
        const float head[4] = {t, lean, -b.velocity.y, b.velocity.z};
        f.write(reinterpret_cast<const char *>(head), sizeof head);
        f.write(reinterpret_cast<const char *>(cape.all().data()), sizeof(V3) * Cape::points);
    }
    return f ? 0 : 1;
}
}  // namespace
int main(int argc, char **argv) {
    if (argc == 3 && !std::strcmp(argv[1], "dump")) return dump(argv[2]);
    try { tests(); } catch (const std::exception &e) { std::printf("FAIL %s\n", e.what()); return 1; }
    std::puts("hero cape: ok");
}
