#include "server/diagnostics.hpp"
#include <algorithm>
#include <iostream>
#include "shared/platform.hpp"

namespace sixm {
void Diagnostics::report(unsigned hz, Id tick, size_t peers, size_t playing, size_t entities,
                         Id admissionRejections, bool final) {
    auto now = Clock::now();
    double seconds = std::chrono::duration<double>(now - previous).count();
    auto ticks = tick - previousTick;
    double micros = std::chrono::duration<double, std::micro>(tickTime).count();
    const auto memory = platform::workingSetBytes();
    std::cout << "{\"event\":\"server_stats\",\"schema\":1,\"final\":" << (final ? "true" : "false")
              << ",\"uptime_ms\":" << std::chrono::duration_cast<std::chrono::milliseconds>(now - start).count()
              << ",\"connections_active\":" << peers << ",\"clients_playing\":" << playing
              << ",\"entities_active\":" << entities << ",\"connections_total\":" << connections
              << ",\"disconnections_total\":" << disconnections << ",\"rejections_total\":"
              << rejected + admissionRejections << ",\"admission_rejections_total\":" << admissionRejections
              << ",\"protocol_errors_total\":" << protocolErrors << ",\"tick_total\":" << tick
              << ",\"tick_target_hz\":" << hz << ",\"tick_hz\":" << (seconds > 0 ? ticks / seconds : 0)
              << ",\"tick_mean_us\":" << (ticks ? micros / ticks : 0)
              << ",\"messages_sent\":" << sent.messages << ",\"bytes_sent\":" << sent.bytes
              << ",\"messages_received\":" << received.messages << ",\"bytes_received\":" << received.bytes
              << ",\"working_set_bytes\":" << (memory ? std::to_string(*memory) : "null")
              << "}\n";
    previous = now;
    previousTick = tick;
    tickTime = {};
}
void Diagnostics::reportNetwork(unsigned snapshotHz) {
    const auto now = Clock::now();
    const double seconds = std::chrono::duration<double>(now - previousNetwork).count();
    auto rate = [&](Id value, Id before) { return seconds > 0 ? double(value - before) / seconds : 0.0; };
    std::cout << "{\"event\":\"net_stats\",\"schema\":1,\"snapshot_hz\":" << snapshotHz
              << ",\"messages_sent_per_s\":" << rate(sent.messages, previousMessages)
              << ",\"bytes_sent_per_s\":" << rate(sent.bytes, previousBytes)
              << ",\"socket_writes_per_s\":" << rate(sent.writes, previousWrites)
              << ",\"status_queries_per_s\":" << rate(statusQueries, previousStatus)
              << ",\"tick_late_max_ms\":" << std::chrono::duration<double, std::milli>(tickLateMax).count()
              << ",\"loop_max_ms\":" << std::chrono::duration<double, std::milli>(loopMax).count();
    // Smooth sync F: the tick's cost spread (one tick = World::step, every viewer's records and the flush).
    auto percentile = [&](double q) {
        if (tickUs.empty()) return 0.0;
        const auto k = std::min(tickUs.size() - 1, static_cast<std::size_t>(q * double(tickUs.size() - 1) + .5));
        std::nth_element(tickUs.begin(), tickUs.begin() + std::ptrdiff_t(k), tickUs.end());
        return double(tickUs[k]);
    };
    const double p50 = percentile(.5), p95 = percentile(.95), p99 = percentile(.99);
    const auto us = [](Clock::duration d) { return std::chrono::round<std::chrono::microseconds>(d).count(); };
    std::cout << ",\"tick_p50_us\":" << std::lround(p50) << ",\"tick_p95_us\":" << std::lround(p95) << ",\"tick_p99_us\":" << std::lround(p99) << ",\"tick_max_us\":" << us(slowest.total)
              << ",\"slowest_world_us\":" << us(slowest.world) << ",\"slowest_views_us\":" << us(slowest.views)
              << ",\"slowest_population_us\":" << us(slowest.population) << ",\"slowest_output_us\":" << us(slowest.output)
              << ",\"ticks\":" << tickUs.size() << "}\n";
    tickUs.clear();
    slowest = {};
    previousNetwork = now;
    previousWrites = sent.writes;
    previousMessages = sent.messages;
    previousBytes = sent.bytes;
    previousStatus = statusQueries;
    loopMax = tickLateMax = {};
}
} // namespace sixm
