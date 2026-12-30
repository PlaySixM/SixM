#pragma once
#include "networking/record_counts.hpp"
#include <vector>

namespace sixm {
struct Diagnostics {
    Id connections{}, disconnections{}, rejected{}, protocolErrors{};
    net::RecordCounts sent, received;
    Clock::duration tickTime{};
    // 0.2.41.1 (event net_stats, per report window): the longest loop pass, the latest tick start, status queries.
    Clock::duration loopMax{}, tickLateMax{};
    Id statusQueries{};
    /// Smooth sync F: each tick's duration in the window (net_stats tick_p50_us / tick_p99_us / tick_max_us).
    std::vector<float> tickUs;
    // Keep the breakdown for the actual slowest tick, not independent maxima.
    struct TickCost {
        Clock::duration total{}, world{}, views{}, population{}, output{};
    } slowest;
    void tickDone(TickCost tick) {
        if (tickUs.size() >= 100000) return;
        tickUs.push_back(std::chrono::duration<float, std::micro>(tick.total).count());
        if (tick.total > slowest.total) slowest = tick;
    }
    void report(unsigned hz, Id tick, size_t peers, size_t playing, size_t entities,
                Id admissionRejections, bool final);
    /// Prints net_stats (after report) and starts the next window.
    void reportNetwork(unsigned snapshotHz);

  private:
    Clock::time_point start = Clock::now(), previous = start;
    Id previousTick{};
    Id previousWrites{}, previousMessages{}, previousBytes{}, previousStatus{};
    Clock::time_point previousNetwork = start;
};
} // namespace sixm
