#pragma once

#include "shared/ambient_record.hpp"
#include "shared/types.hpp"
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <sstream>

namespace sixm::ambient {

// Opt-in laboratory budget. Native capacity for ambient creation is still unqualified.
inline constexpr float radius = 120.f;
struct Models { std::set<std::uint64_t> pedestrians, vehicles; };
struct Report {
    int wanted{};
    std::map<std::uint32_t, AmbientItem> items;
};

inline std::optional<Report> parse(std::string_view payload, Pose origin, const Models &models) {
    if (payload.size() > 512) return {};
    std::istringstream in{std::string(payload)};
    std::string part, word;
    if (!(in >> part)) return {};
    Report report;
    if (part.size() == 5 && part[3] == 'w' && part[4] >= '0' && part[4] <= '5') {
        report.wanted = part[4] - '0';
        part.resize(3);
    }
    // The entire pilot budget fits in one packet. Never forward an incomplete multipart snapshot.
    if (part != "0/0" && part != "1/1") return {};
    unsigned pedestrians{}, vehicles{};
    while (in >> word) {
        AmbientItem a;
        if (!AmbientItem::parse(word, a)) return {};
        const bool ped = a.kind == 'p';
        if (!(ped ? models.pedestrians : models.vehicles).contains(a.model) ||
            (a.driver && !models.pedestrians.contains(a.driver))) return {};
        pedestrians += ped || a.driver != 0;
        vehicles += !ped;
        if (pedestrians > ambientPedBudget || vehicles > ambientVehicleBudget ||
            !(std::hypot(a.x-origin.x, a.y-origin.y, a.z-origin.z) <= radius) ||
            !report.items.emplace(a.id, a).second) return {};
    }
    if (report.items.empty() != (part == "0/0")) return {};
    return report;
}

inline bool plausible(const Report &before, const Report &after, float seconds) {
    for (const auto &[id, a] : after.items) {
        auto prior = before.items.find(id);
        if (prior == before.items.end()) continue;
        const auto &p = prior->second;
        if (a.kind != p.kind || a.model != p.model ||
            std::hypot(a.x-p.x, a.y-p.y, a.z-p.z) > 3.f + seconds * (a.kind == 'p' ? 15.f : 100.f)) return false;
    }
    return true;
}

inline unsigned creations(const Report *before, const Report &after) {
    unsigned count{};
    for (const auto &[id, a] : after.items) {
        if (before) {
            const auto it = before->items.find(id);
            if (it != before->items.end()) {
                count += a.driver && a.driver != it->second.driver;
                continue;
            }
        }
        count += 1 + (a.driver != 0);
    }
    return count;
}
} // namespace sixm::ambient
