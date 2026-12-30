#pragma once
// The server's word on hoverbike rockets (notices sixm.hover.*, server/hover_rockets.hpp) as the client reads them.
// Checked and bounded: a notice that does not fit is dropped whole.
#include "shared/hover_rocket.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <cmath>
#include <string_view>
#include <variant>

namespace sixm::client {

using HoverNotice = std::variant<std::monostate, hover::Launch, hover::Decoy, hover::End, hover::Ammo, hover::Refused>;

inline HoverNotice hoverNoticeFromEvent(std::string_view wire) {
    if (wire.size() > 8192 || wire.find("\"sixm.hover.") == std::string_view::npos) return {};
    namespace json = msix::rt::json;
    json::Value msg;
    json::ParseError error;
    if (!json::parse(wire, msg, error) || !msg.is_object()) return {};
    const auto *t = msg.find("t"), *name = msg.find("name"), *d = msg.find("data");
    if (!t || !t->is_string() || t->string() != "event" || !name || !name->is_string() || !d || !d->is_object()) return {};
    bool ok = true;
    const auto check = [&ok](const json::Value *v, double lo, double hi) {
        if (v && v->is_number() && std::isfinite(v->number()) && v->number() >= lo && v->number() <= hi) return v->number();
        ok = false;
        return 0.;
    };
    const auto number = [&](const json::Value &from, const char *key, double lo, double hi) { return check(from.find(key), lo, hi); };
    constexpr double ids = 9007199254740991., serials = 4294967295.;
    const auto place = [&] { return hover::Vec{number(*d, "x", -1e6, 1e6), number(*d, "y", -1e6, 1e6), number(*d, "z", -1e5, 1e5)}; };
    const auto &n = name->string();
    if (n == "sixm.hover.launch") {
        hover::Launch l;
        l.id = std::uint64_t(number(*d, "id", 1, ids));
        l.serial = std::uint32_t(number(*d, "serial", 0, serials));
        l.bike = std::uint64_t(number(*d, "bike", 1, ids));
        l.target = std::uint64_t(number(*d, "target", 0, ids));
        l.pod = std::uint8_t(number(*d, "pod", 0, 1));
        l.at = place();
        l.heading = float(number(*d, "yaw", -360, 360));
        l.pitch = float(number(*d, "pitch", -90, 90));
        l.speed = float(number(*d, "speed", 1, 300));
        if (ok) return l;
    } else if (n == "sixm.hover.flares") {
        hover::Decoy f;
        f.bike = std::uint64_t(number(*d, "bike", 1, ids));
        f.at = place();
        const auto *list = d->find("fooled");
        if (!ok || !list || !list->is_array() || list->array().size() > hover::maxFooled) return {};
        for (const auto &i : list->array()) f.fooled.push_back(std::uint64_t(check(&i, 1, ids)));
        if (ok) return f;
    } else if (n == "sixm.hover.end") {
        hover::End e;
        e.id = std::uint64_t(number(*d, "id", 1, ids));
        e.entity = std::uint64_t(number(*d, "entity", 0, ids));
        e.at = place();
        const auto *list = d->find("hits");
        if (!ok || !list || !list->is_array() || list->array().size() > hover::maxEndHits) return {};
        for (const auto &h : list->array()) {
            if (!h.is_object()) return {};
            e.hits.push_back({std::uint64_t(number(h, "entity", 1, ids)), std::uint32_t(number(h, "damage", 0, 1000))});
        }
        if (ok) return e;
    } else if (n == "sixm.hover.ammo") {
        const hover::Ammo a{std::uint32_t(number(*d, "rockets", 0, 1000)), std::uint32_t(number(*d, "flares", 0, 1000)), std::uint32_t(number(*d, "reload_ms", 0, 4e6)),
                            std::uint32_t(number(*d, "cooldown_ms", 0, 4e6)), std::uint32_t(number(*d, "lock_m", 0, 5000))};
        if (ok) return a;
    } else if (n == "sixm.hover.refused") {
        hover::Refused r{std::uint32_t(number(*d, "serial", 0, serials)), {}};
        const auto *why = d->find("why");
        if (!ok || !why || !why->is_string() || why->string().size() > 32) return {};
        r.why = why->string();
        return r;
    }
    return {};
}

}  // namespace sixm::client
