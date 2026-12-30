#pragma once
// The official realm and the street and city resources of December 2026 (`ids`). An official realm refuses to start when one of its online.*
// resources does not run, and online.progression refuses it when a resource outside its currency_resources holds a
// currency permission. A server whose owner keeps their own online.progression/config.toml or gameplay.toml has neither
// line for a resource that is new: only that one stays off then, named with what to add, and the realm starts as before.
//
// The isolation is as strict as it was: such a resource is taken out of the manager before anything starts, so it holds
// no permission at all; any other resource, one online.progression forbids, and any older online.* one are not touched.
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <msix/scripting/scripting.hpp>

namespace sixm::newer {

// online.messages and online.texts hold no currency permission, but they are just as new: a gameplay.toml from before
// them has no [grants] line for either, online.messages then fails at its first command, and one failed online.*
// resource refused the whole realm.
inline constexpr std::array<std::string_view, 7> ids{"online.underworld", "online.business", "online.city", "online.jobs.courier",
                                                     "online.messages", "online.texts", "online.perks"};
inline bool is(std::string_view id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); }

struct Off {
    std::string id, message;
};

namespace detail {
using msix::script::Value;
inline const Value *in(const Value *table, std::string_view key) { return table && table->is_map() ? table->find(key) : nullptr; }
inline std::vector<std::string> strings(const Value *list) {
    std::vector<std::string> out;
    if (list && list->is_array())
        for (const auto &v : list->as_array())
            if (v.is_string()) out.push_back(v.as_string());
    return out;
}
inline bool has(const std::vector<std::string> &v, const std::string &s) { return std::find(v.begin(), v.end(), s) != v.end(); }
/// online.progression's config.toml as it runs; nil when it is not installed or not readable.
inline Value policyFile(const msix::script::ResourceManager &resources) {
    const auto info = resources.resource("online.progression");
    if (!info) return {};
    const auto &folder = info.value().directory;
    const auto manifest = msix::script::load_manifest(folder);
    if (!manifest || manifest.value().config_file.empty()) return {};
    std::ifstream file(folder / manifest.value().config_file, std::ios::binary);
    std::ostringstream text;
    text << file.rdbuf();
    auto parsed = msix::script::parse_toml(text.str(), "online.progression");
    return parsed ? std::move(parsed).value() : Value{};
}
} // namespace detail

/// Takes the newer resources this official server is not set up for out of `resources` (after discover(), before anything
/// starts). `cfg` is gameplay.toml with its mode.
inline std::vector<Off> hold(msix::script::ResourceManager &resources, const msix::script::Value &cfg) {
    using namespace detail;
    const Value file = policyFile(resources);
    const Value *official = in(in(in(&cfg, "resource_config"), "online.progression"), "official");
    if (!official) official = in(&file, "official");
    const auto forbidden = strings(in(official, "forbidden_resources")), listed = strings(in(official, "currency_resources"));
    const auto currency = official ? strings(in(official, "currency_permissions")) : std::vector<std::string>{"economy.admin", "economy.transfer"};

    std::map<std::string, std::string> off;
    std::vector<msix::script::ResourceInfo> installed;
    for (const auto id : ids)
        if (auto info = resources.resource(id); info && !has(forbidden, info.value().id)) installed.push_back(std::move(info).value());
    for (const auto &r : installed) {
        std::string add, missing;
        const bool money = std::any_of(r.permissions_requested.begin(), r.permissions_requested.end(), [&](const auto &p) { return has(currency, p); });
        if (money && !has(listed, r.id))
            add = "\"" + r.id + "\" to currency_resources under [official] in resources/online.progression/config.toml";
        for (const auto &p : r.permissions_requested)
            if (!has(r.permissions_effective, p)) missing += (missing.empty() ? "\"" : ", \"") + p + "\"";
        if (!missing.empty())
            add += (add.empty() ? "" : ", and ") + missing + " to the list \"" + r.id + "\" = [...] under [grants] in gameplay.toml";
        if (!add.empty()) off[r.id] = r.id + " stays off, the rest of the server runs. To turn it on, add " + add + ", then restart the server";
    }
    for (bool again = true; again;) {  // online.city shows online.business: without the one the other cannot start
        again = false;
        for (const auto &r : installed)
            for (const auto &need : r.dependencies)
                if (!off.count(r.id) && off.count(need.id)) {
                    off[r.id] = r.id + " stays off, the rest of the server runs: it needs " + need.id + ", which is off";
                    again = true;
                }
    }
    std::vector<Off> out;
    for (auto &[id, message] : off)
        if (resources.remove_resource(id)) out.push_back({id, std::move(message)});
    return out;
}

} // namespace sixm::newer
