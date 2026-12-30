#pragma once
// SixM Online shared world: the pedestrians and vehicles one player's game (the world host) supplies, and
// the copies the other players' games show.
//   AmbientSnapshot: the host's game -> its SixM client (shared memory "Ambient"), sent to the server as
//   world-ambient commands; the mirrored list comes back in PresentationRecord::ambient.
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace sixm {

inline constexpr unsigned ambientPedBudget = 2, ambientVehicleBudget = 1;

struct AmbientItem {
    std::uint32_t id{};      ///< the host game's handle (stable while the entity lives); 0: empty slot
    std::uint8_t kind{};     ///< 'p' pedestrian, 'v' vehicle
    std::uint64_t model{};   ///< model key
    std::uint64_t driver{};  ///< vehicles: the driver's model key (0: no driver)
    float x{}, y{}, z{}, heading{}, speed{};

    /// One world-ambient word: p|v<id hex>.<model hex>[.<driver model hex>],x,y,z,heading,speed (the server
    /// validates the same shape).
    std::string word() const {
        char b[128], d[24] = "";
        if (kind == 'v' && driver) std::snprintf(d, sizeof d, ".%llX", static_cast<unsigned long long>(driver));
        std::snprintf(b, sizeof b, "%c%X.%llX%s,%.2f,%.2f,%.2f,%.1f,%.1f", kind == 'v' ? 'v' : 'p', id,
                      static_cast<unsigned long long>(model), d, x, y, z, heading, speed);
        return b;
    }
    /// Parses a word; false when it does not have that shape.
    static bool parse(std::string_view w, AmbientItem &out) {
        if (w.size() < 12 || w.size() > 128 || (w.front() != 'p' && w.front() != 'v')) return false;
        AmbientItem a;
        a.kind = static_cast<std::uint8_t>(w.front());
        w.remove_prefix(1);
        const auto take = [](std::string_view &s, char delim) {
            const auto end = s.find(delim);
            const auto word = s.substr(0, end);
            s = end == s.npos ? std::string_view{} : s.substr(end + 1);
            return word;
        };
        const auto hex = [](std::string_view s, auto &n) {
            if (s.empty() || s.size() > 2 * sizeof(n)) return false;
            auto result = std::from_chars(s.data(), s.data() + s.size(), n, 16);
            return result.ec == std::errc{} && result.ptr == s.data() + s.size() && n != 0;
        };
        auto ids = take(w, ',');
        if (!hex(take(ids, '.'), a.id) || ids.empty()) return false;
        const bool hasDriver = ids.find('.') != ids.npos;
        if (!hex(take(ids, '.'), a.model) || (hasDriver && (a.kind != 'v' || !hex(ids, a.driver)))) return false;
        float *fields[] = {&a.x, &a.y, &a.z, &a.heading, &a.speed};
        for (auto *field : fields) {
            if (field == &a.speed && w.find(',') != w.npos) return false;
            const auto num = take(w, ',');
            auto digits = num;
            if (!digits.empty() && digits.front() == '-') digits.remove_prefix(1);  // C++17: the F8 menu reads this record too
            const auto dot = digits.find('.');
            const auto whole = digits.substr(0, dot);
            auto decimal = [](std::string_view s) { return !s.empty() && s.find_first_not_of("0123456789") == s.npos; };
            if (!decimal(whole) || whole.size() > 6) return false;
            if (dot != digits.npos && (digits.size() - dot > 3 || !decimal(digits.substr(dot+1)))) return false;
            const auto result = std::from_chars(num.data(), num.data()+num.size(), *field, std::chars_format::fixed);
            if (result.ec != std::errc{} || result.ptr != num.data()+num.size() || !std::isfinite(*field)) return false;
        }
        if (a.heading < -180 || a.heading > 360 || a.speed < 0 || a.speed > (a.kind == 'p' ? 15.f : 100.f)) return false;
        out = a;
        return true;
    }
};

struct AmbientSnapshot {
    static constexpr auto channelName = L"Ambient";
    static constexpr std::uint32_t currentVersion = 2;  // 2: driver models and the player's wanted level
    static constexpr std::size_t maxItems = 30;
    std::uint32_t version{currentVersion}, pid{};
    std::uint32_t wanted{};      ///< this player's wanted level (0-5): a wanted player hosts its area
    std::uint64_t stamp{};       ///< GetTickCount64 of the snapshot
    std::uint32_t revision{};    ///< increments with each snapshot
    std::uint32_t count{};
    std::array<AmbientItem, maxItems> items{};
};

}  // namespace sixm
