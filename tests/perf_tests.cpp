// Headless measurements of the game module's per-frame and per-tick paths (adapters/larp), before and after the
// performance changes of 2026-12-14. The game itself cannot run here: each case runs the real code path (HudText,
// heat::Scanner, RecordChannel, the permit event, a flushed log file) on this process and prints what one call
// costs; docs/PERFORMANCE.md turns the per-call costs into per-frame and per-second figures.
//
//   perf-tests frame-cost   the per-subsystem timer's arithmetic and report line (fake clock)
//   perf-tests hud-width    HudText::width, cached, against the uncached DirectWrite layout per call
//   perf-tests heat-budget  heat::Scanner::step's budget: QPC (now) against GetTickCount64 (before)
//   perf-tests host-calls   permit event, record channel, log line: cost per call
#include "adapters/larp/draw_tally.hpp"
#include "adapters/larp/frame_cost.hpp"
#include "adapters/larp/deferred_log.hpp"
#include "adapters/larp/heat_records.hpp"
#include "adapters/larp/hud_text.hpp"
#include "adapters/larp/observation_channel.hpp"
#include "adapters/larp/remote_placement.hpp"
#include "shared/presentation_record.hpp"
#include <share.h>
#include <Xinput.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#pragma comment(lib, "dwrite.lib")

using namespace sixm::larp;

namespace {
void check(bool ok, const std::string &what) {
    if (!ok) throw std::runtime_error("FAILED: " + what);
}
double usSince(std::int64_t start) { return double(perf::qpc() - start) * 1e6 / double(perf::qpcFrequency()); }

DeferredLog testLog;
std::atomic<unsigned> delivered{};
std::atomic<bool> started{}, badOrder{};
void slowSink(const char* line) {
    const auto idx = delivered.load();
    if (idx == 0) { started = true; Sleep(2131); }
    if (std::to_string(idx) != line) badOrder = true;
    ++delivered;
}
void deferredLog() {
    testLog.push("0");
    testLog.pump(slowSink);
    for (int i=0; i<1000 && !started; ++i) Sleep(1);
    check(started, "slow writer started");
    const auto before = perf::qpc();
    for (unsigned i=1; i<=DeferredLog::capacity+5; ++i) {
        testLog.push(std::to_string(i).c_str());
        testLog.pump(slowSink);
    }
    const auto elapsed = usSince(before);
    check(elapsed < 100000 && !delivered, "blocked writer cannot stall the game");
    check(testLog.dropped() == 5, "overflow bounded and accounted");
    for(int i=0; i<5000 && delivered < DeferredLog::capacity+1; ++i) {
        testLog.pump(slowSink);
        Sleep(1);
    }
    check(!badOrder && delivered == DeferredLog::capacity+1, "FIFO, owned data, continued after full queue");
    check(testLog.slowWrites() && !testLog.submitFailures(), "slow flush measured separately");
    testLog.push(std::string(DeferredLog::lineSize, 'a').c_str());
    check(testLog.dropped()==6, "oversize record refused");
    std::cout << "2131 ms sink stall, producer batch " << elapsed << " us\n";
}
void frameCost() {
    perf::FrameCost cost(1000000, 10000);  // 1 tick = 1 us, 10 s window
    check(!cost.due(1), "a new window is not due");
    std::int64_t t = 1;
    for (int i = 0; i < 600; ++i) {
        cost.frame(t);
        cost.add(perf::draw, 100);
        cost.add(perf::labels, i == 300 ? 900 : 50);
        t += i == 100 ? 40000 : i == 200 ? 120000 : 16000;  // one 40 ms and one 120 ms frame
    }
    cost.add(perf::capture, 30);
    cost.add(perf::log, 20);
    check(cost.frames() == 599, "frame intervals counted between frames");
    check(!cost.due(t), "not due before 10 s");
    t = 10000001;  // the window started at the first due() question, at 1
    check(cost.stat(perf::labels).longest == 900 && cost.stat(perf::labels).calls == 600, "longest and calls kept");
    check(cost.due(t), "window due after 10 s");
    char line[1024];
    const int n = cost.report(t, line, sizeof line);
    const std::string text(line, std::size_t(n));
    std::cout << text << '\n';
    check(text.starts_with("SixM perf window_ms="), "report prefix");
    check(text.find(" frames=599 ") != std::string::npos, "frames in report");
    check(text.find(" hitch33=2 hitch50=1 hitch100=1 ") != std::string::npos, "hitch counts in report");
    check(text.find(" draw=600/100.0/100us") != std::string::npos, "draw section in report");
    check(text.find(" labels=600/") != std::string::npos && text.find("/900us") != std::string::npos, "labels section in report");
    check(text.find(" capture=1/30.0/30us") != std::string::npos && text.find(" log=1/20.0/20us") != std::string::npos,
          "tick and log sections in report");
    check(text.find(" spawn=") == std::string::npos, "sections without calls are left out");
    // Dispatch is now its own section outside draw, labels and capture.
    // (600*100 + 599*50 + 900 + 30 + 20) / 599 frames = 151.75...
    check(text.find(" ours_us_per_frame=151.8 ") != std::string::npos, "ours per frame includes log dispatch once");
    check(cost.frames() == 0 && cost.stat(perf::draw).calls == 0 && !cost.due(t + 1), "report starts a new window");
    perf::Budget budget(1.0);
    check(!budget.spent(), "a fresh budget is not spent");
}

// What NativePresenter::draw measures each frame during a race with a full notification feed.
std::vector<std::pair<std::string, float>> presenterFrame(int frame) {
    std::vector<std::pair<std::string, float>> spans = {
        {"Reach the ", .027f}, {"marina", .027f}, {" before the timer ends", .027f},  // objective, coloured
        {"Trial", .022f},                                                           // race title
        {"3", .0248f}, {"/8", .0248f}, {"2/3", .0248f}, {"5/12", .0248f},              // position, lap, checkpoint
        {"\xE2\x96\xBC", .05f}, {"120 m", .018f},                                       // checkpoint chevron, distance
    };
    char time[24];
    std::snprintf(time, sizeof time, "%02d:%02d.%01d", frame / 3600, frame / 60 % 60, frame / 6 % 10);
    spans.push_back({time, .0248f});  // the race clock changes every 100 ms
    for (const char *note : {"Alex joined the session", "You earned 250 RP", "Race starts in 30 s", "Home set: Vice Beach"}) {
        spans.push_back({note, .019f});  // feed box width (stripped text)
        spans.push_back({note, .019f});  // its coloured spans
    }
    return spans;
}

void hudWidth() {
    HudText cached, uncached;
    for (int frame = 0; frame < 3; ++frame)
        for (auto &[text, size] : presenterFrame(frame))
            check(std::abs(cached.width(text, size) - uncached.measureUncached(text, size)) < 1e-6f, "cached width equals measured");
    const int frames = 600;  // ten seconds at 60 fps
    std::size_t spans = 0;
    auto start = perf::qpc();
    for (int frame = 0; frame < frames; ++frame)
        for (auto &[text, size] : presenterFrame(frame)) { (void)uncached.measureUncached(text, size); ++spans; }
    const double before = usSince(start) / frames;
    const auto layouts0 = cached.layouts();
    start = perf::qpc();
    for (int frame = 0; frame < frames; ++frame)
        for (auto &[text, size] : presenterFrame(frame)) (void)cached.width(text, size);
    const double after = usSince(start) / frames;
    const auto layouts = cached.layouts() - layouts0;
    std::printf("hud-width: %zu spans/frame; before %.1f us/frame (one DirectWrite layout per span), "
                "after %.1f us/frame (%zu layouts in %d frames, the race clock)\n",
                spans / frames, before, after, layouts, frames);
    check(layouts <= std::size_t(frames / 6 + 2), "only changed text is laid out again");
    check(after * 3 < before, "the cache makes text measurement at least 3x cheaper");
}

// The step loop as it was before (GetTickCount64 budget), searching without applying anything.
struct OldScan {
    std::uintptr_t at = heat::kScanFrom, cur = 0, end = 0;
    bool done = false;
    bool step(ULONGLONG budgetMs) {
        const ULONGLONG t0 = GetTickCount64();
        std::uint32_t hits[heat::kMaxHits];
        while (at < heat::kScanTo) {
            if (cur < at || cur >= end) {
                bool search = false;
                if (!heat::region(at, &end, &search)) break;
                cur = search ? at : end;
            }
            for (; cur < end && cur < heat::kScanTo; cur += heat::kChunk) {
                const std::size_t len = std::size_t((end - cur) < heat::kChunk ? (end - cur) : heat::kChunk);
                (void)heat::scanChunk(cur, len, hits, heat::kMaxHits);
                if (GetTickCount64() - t0 >= budgetMs) { cur += heat::kChunk; return false; }
            }
            at = end;
        }
        done = true;
        return true;
    }
};

void heatBudget() {
    // Committed private memory for the search to cover, below 8 GB where the game keeps its records (this test
    // process's own heap sits far higher, outside the searched range).
    const std::size_t bytes = std::size_t(768) << 20;
    std::uint8_t *block = nullptr;
    for (std::uintptr_t base = 0x80000000ull; !block && base + bytes < heat::kScanTo; base += 0x10000000ull)
        block = static_cast<std::uint8_t *>(VirtualAlloc(reinterpret_cast<void *>(base), bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    check(block != nullptr, "test memory");
    for (std::size_t i = 0; i < bytes; i += 4096) block[i] = 1;
    struct Steps { std::vector<double> ms; double total{}; double at(double q) const { return ms[std::size_t(double(ms.size() - 1) * q)]; } };
    auto measure = [](auto &&step) {
        Steps r;
        for (bool finished = false; !finished;) {
            const auto start = perf::qpc();
            finished = step();
            r.ms.push_back(usSince(start) / 1000);
            r.total += r.ms.back();
        }
        if (r.ms.size() > 1) r.ms.pop_back();  // the last step ends early
        std::sort(r.ms.begin(), r.ms.end());
        return r;
    };
    OldScan old;
    const auto before = measure([&] { return old.step(4); });
    heat::Scanner scanner;
    scanner.start(heat::Mode::clearIdentification);
    const auto after = measure([&] { return scanner.step(2.0); });
    VirtualFree(block, 0, MEM_RELEASE);
    std::printf("heat-budget: before step(4 ms, GetTickCount64) median %.2f ms, max %.2f ms over %zu steps (%.0f ms searched); "
                "after step(2 ms, QPC) median %.2f ms, p90 %.2f ms, max %.2f ms over %zu steps (%.0f ms searched); %d record(s) changed\n",
                before.at(.5), before.at(1), before.ms.size(), before.total, after.at(.5), after.at(.9), after.at(1),
                after.ms.size(), after.total, scanner.changed());
    // The machine may preempt this thread mid-step; the median and p90 show the budget itself.
    check(after.at(.5) < 2.5 && after.at(.9) < 3.5, "a 2 ms step takes about 2 ms");
    check(scanner.changed() == 0, "no record in the test process");
}

struct BenchRecord {
    static constexpr auto channelName = L"PerfBench";
    std::uint8_t bytes[sizeof(RemotePlacement)]{};
};

// SixMMenu.asi polls the pad through XInputGetState on all four slots every frame when ViceHook exports no
// getPadState (SixM's ViceHook does not). An empty slot is the slow case.
void xinput() {
    using Get = DWORD(WINAPI *)(DWORD, XINPUT_STATE *);
    HMODULE m = LoadLibraryW(L"xinput1_4.dll");
    const auto get = m ? reinterpret_cast<Get>(GetProcAddress(m, "XInputGetState")) : nullptr;
    check(get != nullptr, "xinput1_4.dll");
    double slot[4]{};
    bool connected[4]{};
    constexpr int frames = 60;
    for (int f = 0; f < frames; ++f)
        for (DWORD i = 0; i < 4; ++i) {
            XINPUT_STATE st{};
            const auto t = perf::qpc();
            connected[i] = get(i, &st) == ERROR_SUCCESS;
            slot[i] += usSince(t) / frames;
        }
    std::printf("xinput: XInputGetState per frame (4 slots, as SixMMenu polls) %.1f us; per slot:", slot[0] + slot[1] + slot[2] + slot[3]);
    for (int i = 0; i < 4; ++i) std::printf(" %d=%.1f us (%s)", i, slot[i], connected[i] ? "pad" : "empty");
    std::printf("\n");
}
void hostCalls() {
    const auto pid = GetCurrentProcessId();
    constexpr int n = 20000;
    // The presentation permit: a named event the client owns, opened, waited on and closed per question.
    const auto name = L"Local\\SixM.Larp.PresentationPermit." + std::to_wstring(pid);
    HANDLE permit = CreateEventW(nullptr, TRUE, TRUE, name.c_str());
    check(permit != nullptr, "permit event");
    auto start = perf::qpc();
    int yes = 0;
    for (int i = 0; i < n; ++i) yes += presentationPermitted(pid);
    const double permitUs = usSince(start) / n;
    check(yes == n, "permit read");
    CloseHandle(permit);
    // A reader channel as the module opens them on each tick (map, copy, unmap), with the largest record.
    RecordChannel<BenchRecord> owner;
    check(owner.open(pid, true), "channel owner");
    BenchRecord record{};
    start = perf::qpc();
    for (int i = 0; i < n / 10; ++i) {
        RecordChannel<BenchRecord> reader;
        check(reader.open(pid, false) && reader.transfer(record, false), "channel read");
    }
    const double channelUs = usSince(start) / (n / 10);
    // One log line as ViceHook writes it: a shared-read file, timestamp, line, flush.
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring path = std::wstring(temp) + L"sixm-perf-log-" + std::to_wstring(pid) + L".log";
    FILE *log = _wfsopen(path.c_str(), L"w", _SH_DENYNO);
    check(log != nullptr, "log file");
    const char *line = "SixM remote_gait ticket=12 entity=3 requested=1 applied=1 walking=1 running=0 sprinting=0 speed=1.234 "
                       "blend=1.000 command=3 dt_ms=50 max_frame_ms=17 error_m=0.0123 error_deg=0.456 corrections=0 host_ms=123456 "
                       "game_ms=98765 game_frame=4321 target_age_ms=33 parked=0";
    std::vector<double> each;
    each.reserve(n / 4);
    for (int i = 0; i < n / 4; ++i) {
        const auto t = perf::qpc();
        SYSTEMTIME st;
        GetLocalTime(&st);
        std::fprintf(log, "[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        std::fprintf(log, "%s", line);
        std::fputc('\n', log);
        std::fflush(log);
        each.push_back(usSince(t));
    }
    std::fclose(log);
    DeleteFileW(path.c_str());
    std::sort(each.begin(), each.end());
    double sum = 0;
    for (double v : each) sum += v;
    std::printf("host-calls: permit check %.2f us; reader channel open+copy+close (%zu-byte record) %.2f us; "
                "log line avg %.2f us, p99 %.1f us, max %.0f us\n",
                permitUs, sizeof(RemotePlacement), channelUs, sum / double(each.size()),
                each[each.size() * 99 / 100], each.back());
    std::printf("record sizes: RemotePlacement %zu, PresentationRecord %zu bytes\n", sizeof(RemotePlacement),
                sizeof(sixm::PresentationRecord));
}
// The "SixM draw" line (draw_tally.hpp). 0.2.42's creator cards were drawn on the 20 Hz observation tick while the
// game ran at 45 fps: ViceHook's overlay keeps only what a frame drew, so they were on one frame in three and came and
// went about 28 times a second. Drawn every frame they appear once and stay.
void drawTally() {
    char line[256];
    {  // the 0.2.42 cadence: the tick (one frame in three) draws, the frames between do not
        DrawTally tally;
        check(tally.report(1, line, sizeof line) == 0, "the first call starts the window");
        for (int f = 0; f < 450; ++f) {
            const bool drawn[DrawTally::layerCount] = {f % 3 == 0, true};
            tally.frame(drawn);
        }
        check(tally.transitions(DrawTally::creator) >= 290, "drawn on the tick only: the card comes and goes every tick");
        const int n = tally.report(10001, line, sizeof line);
        check(n > 0 && std::string(line).find("creator_frames=150 creator_shown=150 creator_hidden=150") != std::string::npos,
              std::string("flashing counted: ") + line);
        std::printf("0.2.42 cadence: %s\n", line);
    }
    {  // the fix: every frame while the card is up
        DrawTally tally;
        tally.report(1, line, sizeof line);
        for (int f = 0; f < 450; ++f) {
            const bool drawn[DrawTally::layerCount] = {true, true};
            tally.frame(drawn);
        }
        check(tally.transitions(DrawTally::creator) == 1, "drawn every frame: shown once");
        check(tally.report(10001, line, sizeof line) > 0 &&
                  std::string(line).find("creator_frames=450 creator_shown=1 creator_hidden=0") != std::string::npos,
              std::string("steady: ") + line);
        std::printf("every frame: %s\n", line);
        for (int f = 0; f < 450; ++f) {
            const bool drawn[DrawTally::layerCount] = {true, true};
            tally.frame(drawn);
        }
        check(tally.report(20002, line, sizeof line) > 0 &&
                  std::string(line).find("creator_shown=0 creator_hidden=0") != std::string::npos,
              "a card still up in the next window is not counted as shown again");
        const bool off[DrawTally::layerCount] = {false, false};
        tally.frame(off);
        tally.idle();
        check(tally.transitions(DrawTally::creator) == 1, "put away once");
        tally.report(30003, line, sizeof line);
        tally.frame(off);
        check(tally.report(40004, line, sizeof line) == 0, "nothing drawn: no line");
    }
    {  // an idle wait while a layer was drawn counts as it going away
        DrawTally tally;
        const bool on[DrawTally::layerCount] = {true, true};
        tally.frame(on);
        tally.idle();
        check(tally.transitions(DrawTally::creator) == 2, "idle hides a drawn layer");
    }
}
}  // namespace

int main(int argc, char **argv) try {
    if (argc != 2) return 2;
    const std::map<std::string, void (*)()> suites = {
        {"frame-cost", frameCost}, {"hud-width", hudWidth}, {"heat-budget", heatBudget}, {"host-calls", hostCalls}, {"xinput", xinput},
        {"deferred-log", deferredLog}, {"draw-tally", drawTally}};
    suites.at(argv[1])();
    std::cout << "passed " << argv[1] << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
