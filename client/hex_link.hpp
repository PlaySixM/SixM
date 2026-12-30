#pragma once
// The server's word on the hexlord's powers (notices sixm.hex.*, server/hex_powers.hpp) as the client reads them. Checked
// and bounded: a notice that does not fit is dropped whole.
#include "shared/hex_power.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <cmath>
#include <optional>
#include <string_view>
#include <variant>

namespace sixm::client {

using HexNotice = std::variant<std::monostate, hex::Bolt, hex::Shown, hex::Ended, hex::Struck, hex::Refused, hex::Own>;

inline HexNotice hexNoticeFromEvent(std::string_view wire) {
    if (wire.size() > 8192 || wire.find("\"sixm.hex.") == std::string_view::npos) return {};
    namespace json = msix::rt::json;
    json::Value msg;
    json::ParseError error;
    if (!json::parse(wire, msg, error) || !msg.is_object()) return {};
    const auto *t = msg.find("t"), *name = msg.find("name"), *d = msg.find("data");
    if (!t || !t->is_string() || t->string() != "event" || !name || !name->is_string() || !d || !d->is_object()) return {};
    bool ok = true;
    const auto fits = [](const json::Value *v, double lo, double hi) { return v && v->is_number() && std::isfinite(v->number()) && v->number() >= lo && v->number() <= hi; };
    const auto number = [&](const json::Value &from, const char *key, double lo, double hi) {
        const auto *v = from.find(key);
        if (fits(v, lo, hi)) return v->number();
        ok = false;
        return 0.;
    };
    constexpr double ids = 9007199254740991., u32 = 4294967295.;
    const auto id = [&](const json::Value &from, const char *key, double least = 1) { return std::uint64_t(number(from, key, least, ids)); };
    const auto place = [&](const json::Value &from, const char *key) { return float(number(from, key, key[0] == 'z' || key[1] == 'z' ? -1e5 : -1e6, key[0] == 'z' || key[1] == 'z' ? 1e5 : 1e6)); };
    const auto &n = name->string();
    if (n == "sixm.hex.bolt") {
        hex::Bolt b;
        b.id = id(*d, "id"), b.actor = id(*d, "entity"), b.storm = id(*d, "storm", 0);
        b.serial = std::uint32_t(number(*d, "serial", 0, u32)), b.glow = std::uint32_t(number(*d, "glow", 0, 0xFFFFFF));
        b.x = place(*d, "x"), b.y = place(*d, "y"), b.z = place(*d, "z");
        const auto *hits = d->find("hits");
        if (!ok || !hits || !hits->is_array() || hits->array().size() > hex::boltHits) return {};
        for (const auto &h : hits->array()) {
            if (!h.is_object()) return {};
            hex::BoltHit to;
            to.entity = id(h, "entity"), to.by = id(h, "by"), to.kind = hex::BodyKind(std::uint8_t(number(h, "kind", 0, 2)));
            to.x = place(h, "x"), to.y = place(h, "y"), to.z = place(h, "z");
            to.vx = float(number(h, "vx", -100, 100)), to.vy = float(number(h, "vy", -100, 100)), to.vz = float(number(h, "vz", -100, 100));
            to.ms = std::uint32_t(number(h, "ms", 0, 10000)), to.damage = std::uint32_t(number(h, "damage", 0, 1000));
            b.hits.push_back(to);
        }
        if (!ok) return {};
        return b;
    }
    if (n == "sixm.hex.show") {
        hex::Shown s;
        s.id = id(*d, "id"), s.actor = id(*d, "entity");
        s.kind = hex::Shown::Kind(std::uint8_t(number(*d, "kind", 1, hex::Shown::lastKind)));  // a later server's kinds are not known here
        s.serial = std::uint32_t(number(*d, "serial", 0, u32)), s.glow = std::uint32_t(number(*d, "glow", 0, 0xFFFFFF));
        s.sinceMs = std::uint32_t(number(*d, "since_ms", 0, u32)), s.leftMs = std::uint32_t(number(*d, "left_ms", 0, 600000));
        s.x = place(*d, "x"), s.y = place(*d, "y"), s.z = place(*d, "z"), s.yaw = float(number(*d, "yaw", -360, 360));
        s.tx = place(*d, "tx"), s.ty = place(*d, "ty"), s.tz = place(*d, "tz");
        s.radius = float(number(*d, "r", 0, 100)), s.share = float(number(*d, "share", 0, 1));
        const auto *members = d->find("members");
        if (!ok || !members || !members->is_array() || members->array().size() > hex::cageMost) return {};
        for (const auto &m : members->array()) {
            if (!fits(&m, 1, ids)) return {};
            s.members.push_back(std::uint64_t(m.number()));
        }
        return s;
    }
    if (n == "sixm.hex.end") {
        hex::Ended e{id(*d, "id"), id(*d, "entity"), hex::Shown::Kind(std::uint8_t(number(*d, "kind", 1, hex::Shown::lastKind))),
                     hex::Ended::How(std::uint8_t(number(*d, "how", 1, hex::Ended::gone)))};
        if (!ok) return {};
        return e;
    }
    if (n == "sixm.hex.struck") {
        hex::Struck s{id(*d, "id"), id(*d, "entity"), place(*d, "x"), place(*d, "y"), place(*d, "z"), float(number(*d, "share", 0, 1))};
        if (!ok) return {};
        return s;
    }
    if (n == "sixm.hex.refused") {
        hex::Refused r;
        r.serial = std::uint32_t(number(*d, "serial", 0, u32)), r.leftMs = std::uint32_t(number(*d, "left_ms", 0, 600000));
        const auto *why = d->find("why");
        if (!ok || !why || !why->is_string() || why->string().size() > 22) return {};
        r.why = why->string();
        return r;
    }
    if (n == "sixm.hex.own") {
        hex::Own o;
        o.energy = float(number(*d, "energy", 0, hex::energyMost));
        const auto *cooling = d->find("cooling_ms");
        if (!ok || !cooling || !cooling->is_array() || cooling->array().size() != o.coolingMs.size()) return {};
        for (std::size_t i = 0; i < o.coolingMs.size(); ++i) {
            if (!fits(&cooling->array()[i], 0, 600000)) return {};
            o.coolingMs[i] = std::uint32_t(cooling->array()[i].number());
        }
        return o;
    }
    return {};
}

}  // namespace sixm::client
