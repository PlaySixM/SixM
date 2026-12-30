#pragma once
// The server's word on this player's powers (notice "sixm.powers.grant", server/powers.hpp) as the client keeps it. Checked
// and bounded: a notice that does not fit is dropped whole and the last grant stays.
#include "shared/power_state.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <cmath>
#include <optional>
#include <string_view>

namespace sixm::client {

inline std::optional<power::ClientGrant> powerGrantFromEvent(std::string_view wire) {
    if (wire.size() > 2048 || wire.find("\"sixm.powers.grant\"") == std::string_view::npos) return std::nullopt;
    namespace json = msix::rt::json;
    json::Value msg;
    json::ParseError error;
    if (!json::parse(wire, msg, error) || !msg.is_object()) return std::nullopt;
    const auto *t = msg.find("t"), *name = msg.find("name"), *d = msg.find("data");
    if (!t || !t->is_string() || t->string() != "event" || !name || !name->is_string() || name->string() != "sixm.powers.grant" || !d ||
        !d->is_object())
        return std::nullopt;
    const auto number = [&](const char *key, double lo, double hi) -> std::optional<double> {
        const auto *v = d->find(key);
        if (!v || !v->is_number() || !std::isfinite(v->number()) || v->number() < lo || v->number() > hi) return std::nullopt;
        return v->number();
    };
    const auto rev = number("rev", 1, 4294967295.), powers = number("powers", 0, 65535), look = number("look", 0, 255),
               flight = number("flight_mps", 1, 100), jump = number("jump_m", 1, 100);
    if (!rev || !powers || !look || !flight || !jump) return std::nullopt;
    power::ClientGrant g;
    g.rev = std::uint32_t(*rev);
    g.powers = std::uint16_t(*powers) & power::knownPowers;  // a later server's powers are not known here
    g.look = std::uint8_t(*look);
    g.flightMps = float(*flight);
    g.jumpM = float(*jump);
    if (const auto glow = number("glow", 0, 0xFFFFFF)) g.glow = std::uint32_t(*glow);  // a server before the hexlord sends none
    return g;
}

}  // namespace sixm::client
