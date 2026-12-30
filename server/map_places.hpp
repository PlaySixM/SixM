#pragma once
// online.blips as a script sends it (msix.ui.send): the checks that save its author a search. A kind no game knows was left
// out without a word, an area with a radius the game does not draw as well.
#include "shared/map_legend.hpp"

#include <msix/scripting/value.hpp>

#include <cmath>
#include <set>
#include <string>

namespace sixm::mapplaces {

inline constexpr double minRadius = 5, maxRadius = 5000;  ///< metres; radius on any kind draws an area

inline bool known(std::string_view kind) {
    return map_legend::find(kind) || kind == "area_red" || kind == "area_yellow" || kind == "area_green" || kind == "area_blue";
}
/// What is wrong with the event's data ("" : nothing). `unknown`: kinds the game has no icon for.
inline std::string check(const msix::script::Value &data, std::set<std::string> &unknown) {
    const auto *list = data.is_map() ? data.find("blips") : nullptr;
    if (!list || !list->is_array()) return {};
    for (const auto &b : list->as_array()) {
        if (!b.is_map()) continue;
        for (const char *key : {"kind", "as"})
            if (const auto *k = b.find(key); k && k->is_string() && !known(k->as_string())) unknown.insert(k->as_string().substr(0, 40));
        const auto *r = b.find("radius");
        if (r && !r->is_nil() && (!r->is_number() || !std::isfinite(r->as_number()) || r->as_number() < minRadius || r->as_number() > maxRadius))
            return "online.blips: radius is 5 to 5000 metres";
    }
    return {};
}

}  // namespace sixm::mapplaces
