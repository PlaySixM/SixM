// The server's weather cycle (0.2.43, server/weather_cycle.hpp): the schedule, weighted picks within `step` levels,
// a weather set from outside kept for an interval, and the operator's hold and resume. The cycle is one per server:
// every session is sent the world's one weather (GameplayCapabilities::forward, gameplay.world.changed) and a joiner the
// current snapshot (session.character_activated); tests/gameplay-capabilities.ps1 checks that through real clients.
#include "server/weather_cycle.hpp"
#include "adapters/larp/snow.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <string>

using namespace sixm::weather;

namespace {
int failures = 0;
void check(bool ok, const std::string &what) {
    if (!ok) {
        ++failures;
        std::cerr << "failed: " << what << "\n";
    }
}

CycleConfig online() {
    CycleConfig c;
    c.enabled = true;
    c.min_s = 600;
    c.max_s = 1200;
    c.transition_s = 90;
    c.step = 1;
    // The SixM Online preset's types (server/presets/online/gameplay.toml [world.dynamic_weather]).
    c.types = {{"clear", 25, 0},          {"sunny", 20, 0},  {"highpressure", 15, 0},  {"scattered_clouds", 15, 1},
               {"clouds", 12, 1},         {"mixed", 8, 1},   {"haze", 5, 1},           {"overcast_light", 8, 2},
               {"overcast", 7, 2},        {"drizzle", 5, 2}, {"shower", 7, 3},         {"rain", 8, 3},
               {"heavyrain", 5, 3},       {"thunder_storm", 8, 4}};
    return c;
}
int levelOf(const CycleConfig &c, const std::string &name) {
    for (const auto &t : c.types)
        if (t.name == name) return t.level;
    return -1;
}

void schedule() {
    Cycle cycle(online(), 7);
    check(cycle.enabled() && cycle.transitionS() == 90, "an enabled cycle with its blend");
    check(cycle.start(1000, "clear") == "clear", "a configured first weather that is a type is kept");
    const auto next = cycle.nextChangeMs();
    check(next >= 1000 + 600000 && next <= 1000 + 1200000, "the first change comes min..max after the start");
    check(cycle.update(next - 1, "clear").empty(), "nothing changes before it is due");
    std::string now = "clear";
    int changes = 0;
    std::int64_t t = next;
    for (int i = 0; i < 2000; ++i) {
        const auto was = now;
        const auto set = cycle.update(t, now);
        const auto due = cycle.nextChangeMs();
        check(due >= t + 600000 && due <= t + 1200000, "every interval is within min..max");
        if (!set.empty()) {
            ++changes;
            check(set != was, "a change is a different weather");
            check(std::abs(levelOf(cycle.config(), set) - levelOf(cycle.config(), was)) <= 1,
                  "the next weather is within one level (" + was + " -> " + set + ")");
            now = set;
        }
        t = due;
    }
    check(changes > 500, "the weather does change (" + std::to_string(changes) + " of 2000 intervals)");

    Cycle fresh(online(), 11);
    const auto first = fresh.start(0, "");
    check(levelOf(fresh.config(), first) >= 0, "without a first weather the cycle picks one of its types");
    Cycle unknown(online(), 12);
    check(levelOf(unknown.config(), unknown.start(0, "hurricane")) >= 0, "a first weather outside the types is replaced");

    CycleConfig off = online();
    off.enabled = false;
    Cycle disabled(off, 1);
    check(!disabled.enabled() && disabled.start(0, "rain") == "rain" && disabled.update(99999999, "rain").empty(), "off: the world keeps its weather");
}

void weights() {
    Cycle cycle(online(), 3);
    std::map<int, int> byLevel;
    std::string now = cycle.start(0, "clear");
    std::int64_t t = 0;
    for (int i = 0; i < 20000; ++i) {
        t = cycle.nextChangeMs();
        if (auto set = cycle.update(t, now); !set.empty()) now = set;
        ++byLevel[levelOf(cycle.config(), now)];
    }
    // The preset's comment: about 44% clear, 35% some cloud, 12% grey, 7% rain, 2% storm.
    const double clearShare = double(byLevel[0]) / 20000, cloudShare = double(byLevel[1]) / 20000,
                 wetShare = double(byLevel[3] + byLevel[4]) / 20000, stormShare = double(byLevel[4]) / 20000;
    check(clearShare > 0.38 && clearShare < 0.5, "mostly clear (" + std::to_string(clearShare) + " of the time)");
    check(cloudShare > 0.29 && cloudShare < 0.41, "often some cloud (" + std::to_string(cloudShare) + ")");
    check(wetShare > 0.05 && wetShare < 0.14, "rain and storms come, now and then (" + std::to_string(wetShare) + ")");
    check(stormShare > 0.005 && stormShare < 0.04, "a storm is rare (" + std::to_string(stormShare) + ")");
    // A weight of 0 is never picked; with no candidate in reach the current weather stays.
    CycleConfig c = online();
    for (auto &x : c.types)
        if (x.name == "sunny") x.weight = 0;
    Cycle noSun(c, 5);
    bool sunny = false;
    for (int i = 0; i < 2000; ++i) sunny = sunny || noSun.pick("clear") == "sunny";
    check(!sunny, "a type weighted 0 is never picked");
    CycleConfig lone;
    lone.enabled = true;
    lone.step = 0;
    lone.types = {{"clear", 1, 0}, {"rain", 1, 3}};
    Cycle steady(lone, 1);
    check(steady.pick("clear") == "clear" && steady.pick("rain") == "rain", "step 0 keeps the level");
}

void outsideAndOperator() {
    Cycle cycle(online(), 9);
    cycle.start(0, "clear");
    // A resource sets rain: kept a full interval, then the cycle moves on from it.
    check(cycle.update(5000, "rain").empty(), "a weather set from outside is not overridden at once");
    const auto due = cycle.nextChangeMs();
    check(due >= 5000 + 600000, "it is kept a full interval");
    check(cycle.update(due - 1, "rain").empty(), "still kept just before the interval ends");
    const auto after = cycle.update(due, "rain");
    check(after.empty() || std::abs(levelOf(cycle.config(), after) - 3) <= 1, "then the cycle moves on from it");

    // /weather thunder_storm holds; nothing changes however long it is held.
    Cycle held(online(), 4);
    held.start(0, "clear");
    held.hold(true, 1000);
    bool changed = false;
    for (std::int64_t t = 1000; t < 48LL * 3600 * 1000; t += 60000) changed = changed || !held.update(t, "thunder_storm").empty();
    check(held.held() && !changed, "an operator's weather is held until /weather auto");
    // /weather auto: the cycle moves on from the held weather on its next pass.
    const std::int64_t resumeAt = 48LL * 3600 * 1000;
    held.hold(false, resumeAt, "thunder_storm");
    check(!held.held() && held.nextChangeMs() == resumeAt, "auto: the next pass is due at once");
    std::string next;
    for (int i = 0; i < 50 && next.empty(); ++i) next = held.update(held.nextChangeMs(), "thunder_storm");
    check(!next.empty() && levelOf(held.config(), next) >= 3, "auto: the storm clears through rain (" + next + ")");
}

void sameForEveryone() {
    // One cycle per server: two servers with the same seed agree, so the result depends on the schedule only, never on
    // who asks. (Each session gets the world's one weather; the cycle has no per-session state at all.)
    Cycle a(online(), 42), b(online(), 42);
    std::string wa = a.start(0, ""), wb = b.start(0, "");
    bool same = wa == wb;
    for (int i = 0; i < 200; ++i) {
        const auto ta = a.nextChangeMs(), tb = b.nextChangeMs();
        same = same && ta == tb;
        if (auto s = a.update(ta, wa); !s.empty()) wa = s;
        if (auto s = b.update(tb, wb); !s.empty()) wb = s;
        same = same && wa == wb;
    }
    check(same, "the cycle is deterministic for its seed");
}
}  // namespace

// Winter weathers in the game (adapters/larp/snow.hpp): what is asked of the game, and that all of it is handed back.
struct FakeGame {
    float ground = sixm::larp::snow::gameDecides, windSpeed = -1;
    bool answers = true, covered = false;
    bool cover(bool on) { if (answers) covered = on; return answers; }
    bool level(float v) { if (answers) ground = v; return answers; }
    bool wind(float v) { if (answers) windSpeed = v; return answers; }
};
/// The game's memory, sparse, by address.
struct Memory {
    mutable std::map<std::uint64_t, unsigned char> at;
    mutable int writes = 0;
    bool refuse = false;
    std::uint64_t refuseAt = 0;
    bool read(std::uint64_t a, void *out, std::size_t n) const {
        for (std::size_t i = 0; i < n; ++i) {
            const auto f = at.find(a + i);
            if (f == at.end()) return false;
            static_cast<unsigned char *>(out)[i] = f->second;
        }
        return true;
    }
    void place(std::uint64_t a, const void *data, std::size_t n) const {
        for (std::size_t i = 0; i < n; ++i) at[a + i] = static_cast<const unsigned char *>(data)[i];
    }
    bool write(std::uint64_t a, const void *data, std::size_t n) const {
        if (refuse || (refuseAt && a == refuseAt)) return false;
        ++writes;
        place(a, data, n);
        return true;
    }
    bool writeConstant(std::uint64_t a, const void *data, std::size_t n) const { return write(a, data, n); }
    template <class T> void set(std::uint64_t a, T v) { place(a, &v, sizeof v); }
    template <class T> T get(std::uint64_t a) const { T v{}; read(a, &v, sizeof v); return v; }
};
void winter() {
    namespace snow = sixm::larp::snow;
    const unsigned clear = snow::find("snow_clear"), light = snow::find("snow"), storm = snow::find("blizzard");
    check(clear && light && storm && !snow::find("clear") && !snow::find("") && !snow::look(0) && !snow::look(snow::lookCount + 1),
          "snow weathers by name");
    FakeGame g;
    snow::Presentation p;
    p.update(0, 1000, 0, g);
    check(!p.holding() && g.ground == snow::gameDecides, "no snow: the game is left alone");
    p.update(light, 2000, 0, g);
    check(g.ground == 1.f && g.windSpeed == -1, "a joiner gets the snow at once");
    check(g.covered, "and the sheet of snow on the ground");
    p.update(clear, 10000, 90, g);
    check(g.ground == 1.f && g.covered, "the ground stays white when the fall ends");
    p.update(storm, 110000, 10, g);
    check(g.windSpeed == 12.f, "the blizzard has its wind");
    p.update(0, 200000, 100, g);
    check(g.windSpeed < 0, "the wind goes back");
    p.update(0, 250000, 100, g);
    check(std::fabs(g.ground - .5f) < .01f && p.holding(), "the snow melts over the blend");
    p.update(0, 251000, 100, g);
    check(!g.covered, "the sheet of snow goes half way through the thaw");
    p.update(0, 300001, 100, g);
    check(g.ground == snow::gameDecides && !p.holding(), "melted: the game decides again");
    p.update(storm, 400000, 0, g);
    g.answers = false;
    check(!p.release(g) && p.holding(), "leaving waits while the game does not answer");
    g.answers = true;
    check(p.release(g) && g.ground == snow::gameDecides && g.windSpeed < 0, "leaving hands everything back");
    check(!g.covered, "the sheet of snow too");
    for (const auto &l : snow::looks)
        check(l.base == "clear" || l.base == "overcast", "it does not rain on the snow");
    // What the game does not take is asked again, on its own, until it does.
    FakeGame deaf;
    deaf.answers = false;
    snow::Presentation q;
    q.update(storm, 1000, 0, deaf);
    check(deaf.windSpeed == -1 && !deaf.covered, "a game that takes nothing yet");
    deaf.answers = true;
    q.update(storm, 1500, 0, deaf);
    check(deaf.windSpeed == -1 && deaf.covered, "the ground is asked every frame, the rest every 2 s");
    q.update(storm, 3000, 0, deaf);
    check(deaf.windSpeed == 12.f, "a wind refused at first comes 2 s later");
    deaf.answers = false;
    q.update(clear, 10000, 0, deaf);
    check(q.holding(), "an end the game did not take is kept in mind");
    deaf.answers = true;
    q.update(clear, 12000, 0, deaf);
    check(deaf.windSpeed < 0 && deaf.covered, "and asked again too");
    // The build gate, on an image made here.
    struct Image {
        std::uint32_t stamp = snow::gameBuild; unsigned char first = snow::snowReader[0]; float value = snow::gameDecides;
        bool read(std::uint64_t a, void *out, std::size_t n) const {
            const std::uint64_t base = 0x140000000ull, pe = 0x200;
            unsigned char head[sizeof snow::snowReader];
            std::memcpy(head, snow::snowReader, sizeof head); head[0] = first;
            const std::uint32_t at = pe, size = snow::imageSize;
            const void *from = a == base + 0x3C ? static_cast<const void *>(&at) : a == base + pe + 8 ? &stamp
                : a == base + pe + 0x50 ? static_cast<const void *>(&size) : a == base + snow::snowReaderRva ? head
                : a == base + snow::snowOverrideRva ? static_cast<const void *>(&value) : nullptr;
            if (!from) return false;
            std::memcpy(out, from, n);
            return true;
        }
    } image;
    check(snow::bind(image, 0x140000000ull) == 0x140000000ull + snow::snowOverrideRva, "the override on build 1.0.2.1");
    auto other = image; other.stamp ^= 1;
    auto moved = image; moved.first = 0;
    auto odd = image; odd.value = 1e9f;
    check(!snow::bind(other, 0x140000000ull) && !snow::bind(moved, 0x140000000ull) && !snow::bind(odd, 0x140000000ull) && !snow::bind(image, 0),
          "never on another build, other code or an odd value");
    // The sheet of snow, on the game's memory as this build has it (sparse, by address).
    using snow::cover::Cover, snow::cover::Kind;
    constexpr std::uint64_t base = 0x140000000ull, object = 0x920E0D240ull, whiteTexture = 0x906ED02D0ull;
    Memory fresh;
    fresh.set(base + 0x3C, std::uint32_t(0x200));
    fresh.set(base + 0x208, snow::gameBuild);
    fresh.set(base + 0x250, snow::imageSize);
    for (const auto &c : snow::cover::code) fresh.place(base + c.rva, c.bytes, sizeof c.bytes);
    fresh.set(base + snow::cover::objectRva, object);
    fresh.set(base + snow::cover::handleRva, std::uint32_t(0x0FFFFFFF));
    fresh.set(base + snow::cover::coverageRva, std::uint64_t(0));
    fresh.set(base + snow::cover::whiteRva, whiteTexture);
    fresh.place(base + snow::cover::rectRva, snow::cover::rect, sizeof snow::cover::rect);
    fresh.set(object + snow::cover::modeAt, std::uint32_t(0));
    fresh.set(object + snow::cover::enabledAt, static_cast<unsigned char>(1));
    fresh.set(object + snow::cover::nearAt, 512.f);
    fresh.set(object + snow::cover::lastCameraAt, 100.f);
    constexpr std::uint64_t winterRows = 0x920740400ull, sheetRows = 0x9207404C0ull;
    for (const std::uint64_t rows : {winterRows, sheetRows}) {
        fresh.set(rows, base + snow::cover::rowsVtableRva);
        fresh.set(rows + 8, snow::cover::rowsCount);
        fresh.set(rows + 12, snow::cover::rowsStride);
        fresh.set(rows + 14, std::uint16_t(0x0108));
    }
    fresh.set(object + snow::cover::winterRowsAt, winterRows);
    fresh.set(object + snow::cover::sheetRowsAt, sheetRows);
    const auto inPlace = [&](const Memory &m) {
        return m.get<std::uint64_t>(object + snow::cover::winterRowsAt) == winterRows && m.get<std::uint64_t>(object + snow::cover::sheetRowsAt) == sheetRows;
    };
    const auto exchanged = [&](const Memory &m) {
        return m.get<std::uint64_t>(object + snow::cover::winterRowsAt) == sheetRows && m.get<std::uint64_t>(object + snow::cover::sheetRowsAt) == winterRows;
    };
    const auto mode = [&](const Memory &m) { return m.get<std::uint32_t>(object + snow::cover::modeAt); };
    const auto map = [&](const Memory &m) { return m.get<std::uint64_t>(base + snow::cover::coverageRva); };
    const auto last = [&](const Memory &m) { return m.get<float>(object + snow::cover::lastCameraAt); };
    {
        Memory m = fresh;
        Cover sheet;
        check(sheet.set(m, base, Kind::whole) && mode(m) == 2 && map(m) == whiteTexture && last(m) > 1e8f,
              "the whole map under snow, begun at the camera on the game's next frame");
        const int before = m.writes;
        check(sheet.set(m, base, Kind::whole) && m.writes == before, "nothing is written again while it holds");
        check(sheet.set(m, base, Kind::storm) && mode(m) == 3, "the other mode");
        m.set(object + snow::cover::lastCameraAt, 100.f);
        check(sheet.release(m) && mode(m) == 0 && map(m) == 0 && last(m) > 1e8f && !sheet.holding(), "winter over: the game's own again");
        check(sheet.set(m, base, Kind::whole) && mode(m) == 2, "and back next winter");
        m.refuse = true;
        check(!sheet.release(m) && sheet.holding(), "an end that could not be written is tried again");
        m.refuse = false;
        check(sheet.release(m) && mode(m) == 0, "until it is");
    }
    {
        // How the shader mixes: the near tiles (black in this build) count only inside the map's rectangle.
        const auto near = [](const float (&r)[4], float x, float y) {
            const auto sat = [](float v) { return std::clamp(v, 0.f, 1.f); };
            return std::min({sat((x - r[0]) / 3), sat((y - r[1]) / 3), sat((r[2] - x) / 3), sat((r[3] - y) / 3)});
        };
        Memory m = fresh;
        Cover sheet;
        float r[4]{};
        check(m.read(base + snow::cover::rectRva, r, sizeof r) && near(r, -1193, 709) == 1, "the game's own: black tiles at the camera");
        sheet.set(m, base, Kind::whole);
        m.read(base + snow::cover::rectRva, r, sizeof r);
        for (const float x : {-9000.f, -3584.f, 0.f, 4608.f, 9000.f})
            for (const float y : {-9000.f, 0.f, 9000.f}) {
                const float u = (x - r[0]) / (r[2] - r[0]), v = 1 - (y - r[1]) / (r[3] - r[1]);
                check(near(r, x, y) == 0 && u > .4f && u < .6f && v > .4f && v < .6f, "with the sheet: the white map alone, inside its edges");
            }
        sheet.release(m);
        m.read(base + snow::cover::rectRva, r, sizeof r);
        check(!std::memcmp(r, snow::cover::rect, sizeof r), "and the game's rectangle again afterwards");
    }
    {
        // Trees and hedges: the sheet draws with winter's rows, and the game always owns each buffer once.
        Memory m = fresh;
        Cover sheet;
        check(sheet.set(m, base, Kind::whole) && exchanged(m) && sheet.rows(), "the sheet draws with winter's rows");
        check(sheet.set(m, base, Kind::storm) && sheet.set(m, base, Kind::whole) && exchanged(m), "and they are not exchanged back by asking again");
        check(sheet.release(m) && inPlace(m) && !sheet.rows(), "each in its own place afterwards");
        m.refuseAt = object + snow::cover::winterRowsAt;
        check(!sheet.set(m, base, Kind::whole) && inPlace(m) && mode(m) == 0, "half an exchange is taken back, the snow waits");
        m.refuseAt = 0;
        check(sheet.set(m, base, Kind::whole) && exchanged(m), "and comes with the next frame");
        m.refuseAt = object + snow::cover::sheetRowsAt;
        check(!sheet.release(m) && exchanged(m) && sheet.holding(), "half a return too");
        m.refuseAt = 0;
        check(sheet.release(m) && inPlace(m), "until it works");
        sheet.set(m, base, Kind::whole);
        m.set(object + snow::cover::winterRowsAt, winterRows);  // the game made them anew
        m.set(object + snow::cover::sheetRowsAt, sheetRows);
        check(sheet.set(m, base, Kind::whole) && exchanged(m) && sheet.release(m) && inPlace(m), "rows the game made anew are exchanged again");
        m = fresh;
        m.set(sheetRows + 12, std::uint16_t(0x40));
        Cover plain;
        check(plain.set(m, base, Kind::whole) && inPlace(m) && mode(m) == 2 && !plain.rows() && plain.release(m) && inPlace(m),
              "rows of another shape stay: snow, with bare trees");
    }
    {
        Memory m = fresh;  // the game has a map of its own, or is loading one
        m.set(base + snow::cover::coverageRva, std::uint64_t(0x1234560));
        Cover sheet;
        check(sheet.set(m, base, Kind::whole) && map(m) == 0x1234560 && sheet.release(m) && map(m) == 0x1234560, "a map of the game's is left alone");
        m = fresh;
        m.set(base + snow::cover::handleRva, std::uint32_t(0x01000005));
        Cover loading;
        check(loading.set(m, base, Kind::whole) && map(m) == 0, "also while it loads");
    }
    {
        Memory m = fresh;
        m.set(base + snow::cover::objectRva, std::uint64_t(0));
        Cover sheet;
        check(!sheet.set(m, base, Kind::whole) && sheet.state() == Cover::State::ready && !m.writes, "before the game made the object: wait");
        m.set(base + snow::cover::objectRva, object);
        m.set(object + snow::cover::modeAt, std::uint32_t(77));
        check(!sheet.set(m, base, Kind::whole) && !m.writes, "an object that does not look like one is left alone");
        m.set(object + snow::cover::modeAt, std::uint32_t(0));
        check(sheet.set(m, base, Kind::whole), "then it works");
        Memory moved = fresh;
        moved.set(base + snow::cover::rectRva, 0.f);
        Cover third;
        check(!third.set(moved, base, Kind::whole) && third.state() == Cover::State::unusable && !moved.writes, "another rectangle: nothing is touched");
        Memory patched = fresh;
        patched.set(base + snow::cover::code[3].rva, static_cast<unsigned char>(0xCC));
        Cover other_;
        check(!other_.set(patched, base, Kind::whole) && other_.state() == Cover::State::unusable && !patched.writes, "other code: nothing is touched");
    }
}

/// The falling snow: emitters all around the camera, under the open sky only.
void fallingSnow() {
    namespace snow = sixm::larp::snow;
    using namespace snow::fall;
    unsigned before = 0;
    for (const char *name : {"snow_light", "snow", "snow_heavy", "blizzard"}) {
        const auto *l = snow::look(snow::find(name));
        check(l && l->emitters > before && l->emitters <= most, "each look falls thicker than the one before");
        if (l) before = l->emitters;
    }
    check(!snow::look(snow::find("snow_clear"))->emitters && !snow::look(snow::find("snow_cloudy"))->emitters, "and nothing falls in the two without");
    // A house from x = -6 to 0, its roof at 12 m, in a world whose ground is at 0; the camera stands beside it at 2 m.
    int rays = 0;
    const auto world = [&](float x, float, float &top) { ++rays; top = x < 0 && x > -6 ? 12.f : 0.f; return true; };
    const Box box;
    const Air centre{{1, 1, 2}, {0, 1, 0}, 0};
    Sky sky;
    std::uint32_t seed = 1;
    Point p{};
    check(!place(sky, centre, box, 1000, seed, p), "nothing falls where the sky was not looked at yet");
    check(place(sky, centre, box, 1000, seed, p, false), "unless roofs do not count");
    std::uint64_t now = 1000;
    for (int i = 0; i < 80; ++i, now += 33) check(sky.look(centre, box.across, now, 6, world) <= 6, "a few rays a frame");
    check(rays == 81, "each cell once, then not again for a while");
    int made = 0, low = 0, high = 0, left = 0, right = 0;
    for (int i = 0; i < 2000; ++i) {
        if (!place(sky, centre, box, now, seed, p)) continue;
        ++made;
        check(!(p.x < 0 && p.x > -6 && p.z < 12), "none in the house");
        check(p.z > 0 && p.z <= 2 + box.above && std::fabs(p.x - 1) <= box.across / 2 && std::fabs(p.y - 1) <= box.across / 2, "none under the ground, all in the box");
        low += p.z < 2; high += p.z > 4; left += p.x < -6; right += p.x > 4;
    }
    check(made > 1900 && low > 200 && high > 200 && left == 0 && right > 200, "in all of the air around the camera");
    check(!place(sky, {{-3, 1, 2}, {0, 1, 0}, 0}, {5.f, 2.f, 4.f, 0.f}, now, seed, p), "none for a camera in the house");
    check(!place(sky, centre, box, now + Sky::freshMs + 2000, seed, p), "what was seen long ago does not count");
    check(!place(sky, {{501, 1, 2}, {0, 1, 0}, 0}, box, now, seed, p), "nor what was seen elsewhere, where the cells wrap");
    check(night(12) == 0 && night(6.5f) == 0 && night(19.5f) == 0 && night(0) == 1 && night(21) == 1 && night(5) == 1 && night(20) > .4f && night(20) < .6f, "night, with a dusk and a dawn");
    check(emitters(12, 0) == 12 && emitters(12, 1) == 24 && emitters(48, 1) == most && !emitters(0, 1), "twice as many at night, up to the most");
    check(brightness(0) == 1 && brightness(1) > 1.3f && brightness(1) < 1.5f, "and somewhat brighter");
    // On the move. The camera at 10, 20, 30, looking along y.
    const auto is = [](Point a, float x, float y, float z) { return std::hypot(a.x - x, a.y - y, a.z - z) < .01f; };
    const Point camera{10, 20, 30};
    const Air stands = air(camera, 0, 0, {}, box, .8f);
    check(is(stands.centre, 10, 20 + box.ahead, 30) && stands.stretch == 0, "a camera that stands: the box as it was");
    const Air drives = air(camera, 0, 0, {0, 20, 0}, box, .8f);
    check(is(drives.centre, 10, 20 + box.ahead + 16, 30) && drives.stretch == 10, "20 m/s into the picture: 20 times the lead ahead, and longer");
    const Air back = air(camera, 0, 0, {0, -20, 0}, box, .8f);
    check(is(back.centre, 10, 20 + box.ahead, 30) && back.stretch == 0, "looking back from the car: the box stays in the picture");
    check(is(air(camera, 0, 0, {20, 0, 0}, box, .8f).centre, 13, 20 + box.ahead, 30), "looking out to the side: a little only");
    check(is(air(camera, 0, 0, {0, 0, -30}, box, .8f).centre, 10, 20 + box.ahead, 27), "falling counts too");
    check(is(air(camera, 0, -1.5707963f, {0, 0, -30}, box, .8f).centre, 10, 20 + box.ahead, 6), "and in full when the camera looks down");
    check(is(air(camera, 0, 0, {0, 20, 0}, box, 0).centre, 10, 20 + box.ahead, 30), "no lead, no change of place");
    int far = 0;
    for (int i = 0; i < 500; ++i) {
        check(place(sky, drives, box, now, seed, p, false) && p.y > 41 - 11.01f && p.y < 41 + 11.01f && std::fabs(p.x - 10) < 6.01f, "within the longer box");
        far += p.y > 48;
    }
    check(far > 20, "and all along it");
    Motion m;
    std::uint64_t us = 1000000;
    float y = 0;
    for (int i = 0; i < 45; ++i, us += 33333, y += 20 * .033333f) m.see({0, y, 0}, us);
    check(std::fabs(m.speed().y - 20) < .2f && std::fabs(m.metres() - 20) < .2f, "20 m/s measured");
    m.see({0, y, 0}, us - 33333);
    check(std::fabs(m.metres() - 20) < .2f, "the same moment twice changes nothing");
    m.see({0, y + 9, 0}, us);
    check(std::fabs(m.metres() - 20) < .2f, "a cut to a camera near by: the car goes on");
    m.see({0, y + 900, 0}, us + 33333);
    check(m.metres() == 0, "a teleport: no lead");
    for (int i = 0; i < 90; ++i) m.see({0, 0, -3.f * i}, us + 66666 + 33333ull * i);
    check(std::fabs(m.speed().z + 60) < .5f, "60 m/s at most, down as well");
    // At speed the sky ahead is known in time, whichever way the car goes and the camera looks.
    for (const float yaw : {0.f, .8f, 2.3f, 3.9f}) for (const float pitch : {0.f, -.6f}) {
        Sky road;
        int lost = 0, all = 0;
        for (int i = 0; i < 300; ++i) {
            const float gone = float(i);  // a metre a frame: 30 m/s
            const Point car{-std::sin(yaw) * gone, std::cos(yaw) * gone, 50};
            const Air there = air(car, yaw, pitch, {-std::sin(yaw) * 30, std::cos(yaw) * 30, 0}, box, .8f);
            const std::uint64_t at = 1000 + 33ull * unsigned(i);
            check(road.look(there, box.across, at, 6 + 6, [](float, float, float &top) { top = 0; return true; }) <= 12, "a few rays more at speed");
            if (i < 30) continue;
            for (int e = 0; e < 24; ++e, ++all) lost += !place(road, there, box, at, seed, p);
        }
        check(lost * 200 < all, "driving: hardly any emitter without a place");
    }
    // The numbers of the looks on the move, by day and at night.
    const auto count = [](const char *name, float dark, float speed) {
        const unsigned n = sixm::larp::snow::look(sixm::larp::snow::find(name))->emitters;
        return moving(n, emitters(n, dark), pace(speed));
    };
    for (const float dark : {0.f, .5f, 1.f}) {
        for (const auto *name : {"snow_light", "snow", "snow_heavy", "blizzard"}) {
            const unsigned n = sixm::larp::snow::look(sixm::larp::snow::find(name))->emitters;
            check(count(name, dark, 0) == emitters(n, dark) && count(name, dark, 2) == emitters(n, dark), "standing or walking: the number as it was");
            check(grown(n, pace(2)) == 1.f, "standing or walking: the flakes as they were");
            for (float v = 0; v < 30; v += .25f) {
                const unsigned a = count(name, dark, v), b = count(name, dark, v + .25f);
                check(b >= a && b - a <= 4 && b <= most, "no step in the number");
                const float g = grown(n, pace(v)), h = grown(n, pace(v + .25f));
                check(h >= g && h - g < .051f && h < 1.251f, "no step in the size");
            }
        }
        check(count("snow", dark, 10) == most && count("snow", dark, 40) == most, "snow: the most from 10 m/s");
        check(count("snow_light", dark, 10) * 2 < count("snow", dark, 10) && count("snow_light", dark, 10) > 20, "light snow: clearly thinner on the move");
        check(!moving(0, 0, 1), "no emitters: none on the move");
    }
    check(grown(12, 1) == 1.f && grown(28, 1) > 1.2f && grown(48, 1) > 1.2f, "larger flakes only where the number is at its end");
    Sky blind;
    for (int i = 0; i < 80; ++i) blind.look(centre, box.across, 1000 + 33 * i, 6, [](float, float, float &) { return false; });
    check(!place(blind, centre, box, 3700, seed, p), "no answer from the game: nothing falls");
}
int main(int argc, char **argv) {
    const std::string suite = argc > 1 ? argv[1] : "";
    if (suite.empty() || suite == "schedule") schedule();
    if (suite.empty() || suite == "weights") weights();
    if (suite.empty() || suite == "falling-snow") fallingSnow();
    if (suite.empty() || suite == "override") outsideAndOperator();
    if (suite.empty() || suite == "shared") sameForEveryone();
    if (suite.empty() || suite == "winter") winter();
    if (failures) std::cerr << failures << " weather check(s) failed\n";
    else std::cout << "weather tests passed\n";
    return failures ? 1 : 0;
}
