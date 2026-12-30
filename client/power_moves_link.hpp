#pragma once
// The server's word on moves (notices sixm.powers.move, .impact and .refused, server/power_moves.hpp) as the client reads
// them. Checked and bounded: a notice that does not fit is dropped whole.
#include "shared/power_moves.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <cmath>
#include <optional>
#include <string_view>
#include <variant>

namespace sixm::client {

using MoveNotice = std::variant<std::monostate, power::MoveStart, power::MoveImpact, power::MoveRefused>;

inline MoveNotice moveNoticeFromEvent(std::string_view wire) {
    if (wire.size() > 8192 || wire.find("\"sixm.powers.") == std::string_view::npos) return {};
    namespace json = msix::rt::json;
    json::Value msg;
    json::ParseError error;
    if (!json::parse(wire, msg, error) || !msg.is_object()) return {};
    const auto *t = msg.find("t"), *name = msg.find("name"), *d = msg.find("data");
    if (!t || !t->is_string() || t->string() != "event" || !name || !name->is_string() || !d || !d->is_object()) return {};
    bool ok = true;
    const auto number = [&ok](const json::Value &from, const char *key, double lo, double hi) {
        const auto *v = from.find(key);
        if (v && v->is_number() && std::isfinite(v->number()) && v->number() >= lo && v->number() <= hi) return v->number();
        ok = false;
        return 0.;
    };
    constexpr double ids = 9007199254740991.;
    if (name->string() == "sixm.powers.refused") {
        power::MoveRefused r;
        r.serial = std::uint32_t(number(*d, "serial", 0, 4294967295.));
        const auto *why = d->find("why");
        if (!ok || !why || !why->is_string() || why->string().size() > 32) return {};
        r.why = why->string();
        return r;
    }
    const bool start = name->string() == "sixm.powers.move";
    if (!start && name->string() != "sixm.powers.impact") return {};
    const auto id = std::uint64_t(number(*d, "id", 1, ids)), actor = std::uint64_t(number(*d, "entity", 0, ids));
    const auto move = power::Move(std::uint8_t(number(*d, "move", 1, power::lastMove)));
    const auto flags = std::uint8_t(number(*d, "flags", 0, 255));
    const float x = float(number(*d, "x", -1e6, 1e6)), y = float(number(*d, "y", -1e6, 1e6)), z = float(number(*d, "z", -1e5, 1e5));
    if (start) {
        power::MoveStart s{id, actor, std::uint64_t(number(*d, "target", 0, ids)), move, flags, x, y, z, float(number(*d, "yaw", -360, 360)),
                           std::uint32_t(number(*d, "in_ms", 0, 10000)), std::uint32_t(number(*d, "serial", 0, 4294967295.))};
        if (!ok) return {};
        return s;
    }
    power::MoveImpact i{id, actor, move, flags, x, y, z, float(number(*d, "r", 0, 100)), {}};
    const auto *hits = d->find("hits");
    if (!ok || !hits || !hits->is_array() || hits->array().size() > power::maxHits) return {};
    for (const auto &h : hits->array()) {
        if (!h.is_object()) return {};
        i.hits.push_back({std::uint64_t(number(h, "entity", 1, ids)), std::uint64_t(number(h, "by", 1, ids)), power::BodyKind(std::uint8_t(number(h, "kind", 0, 2))),
                          float(number(h, "vx", -100, 100)), float(number(h, "vy", -100, 100)), float(number(h, "vz", -100, 100)),
                          std::uint32_t(number(h, "ms", 0, 10000)), std::uint32_t(number(h, "damage", 0, 1000))});
    }
    if (!ok) return {};
    return i;
}

}  // namespace sixm::client
