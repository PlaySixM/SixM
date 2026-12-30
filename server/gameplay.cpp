#include "shared/service.hpp"
#include "server/gameplay.hpp"
#include "shared/vehicle_look.hpp"
#include "server/resource_commands.hpp"
#include "server/modes.hpp"
#include "server/stock_resources.hpp"
#include "server/newer_resources.hpp"
#include "server/join_spawn.hpp"
#include "shared/spawn_pose.hpp"
#include "server/auth.hpp"
#include "server/ambient.hpp"
#include "adapters/larp/creator_outfits.hpp"
#include "adapters/larp/snow.hpp"
#include "server/winter_list.hpp"
#include "adapters/larp/creator_catalogue.hpp"
#include "protocol/codec.hpp"
#include "server/http_api.hpp"
#include "server/resource_api.hpp"
#include "server/ui_pages.hpp"
#include "server/player_status.hpp"
#include "server/operators.hpp"
#include "server/menu_policy.hpp"
#include "server/wallet_sync.hpp"
#include "server/interact.hpp"
#include "server/hover_rockets.hpp"
#include "server/power_beam.hpp"
#include "server/power_moves.hpp"
#include "server/hex_powers.hpp"
#include "server/powers.hpp"
#include "server/robbery_world_service.hpp"
#include "shared/heading.hpp"
#include "server/starter_weapons.hpp"
#include "server/player_loadout.hpp"
#include "server/voice_channels.hpp"
#include "server/map_places.hpp"
#include "server/character_names.hpp"
#include "shared/http.hpp"
#include "shared/json.hpp"
#include "shared/ui_profile.hpp"
#include "shared/mod_policy.hpp"
#include "shared/stop_signals.hpp"
#include "shared/release.hpp"
#ifdef SIXM_GAMEPLAY_CAPABILITIES
#include "server/capabilities.hpp"
#include "server/stream_content.hpp"
#include "server/stream_sounds.hpp"
#endif

#include <msix/data/sqlite.hpp>
#include <msix/gameplay/script_bindings.hpp>
#include <msix/gameplay/server_adapter.hpp>
#include <msix/gameplay/services.hpp>
#include <msix/gameplay/session.hpp>
#include <msix/scripting/scripting.hpp>
#include <msix/server/msix_server.hpp>
#include <msix/server/scripting_adapter.hpp>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <random>
#include <deque>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <charconv>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <utility>

namespace sixm {
namespace gp = msix::gameplay;
namespace scr = msix::script;
namespace srv = msix::server;
// (A011) SixM account join tokens: server/auth.hpp.
namespace fs = std::filesystem;
using scr::Value;

namespace {

std::string readFile(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    if (!in)
        throw std::runtime_error("cannot read " + p.string());
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

const Value &field(const Value &table, std::string_view key) {
    static const Value nil;
    const Value *v = table.is_map() ? table.find(key) : nullptr;
    return v ? *v : nil;
}
std::string text(const Value &table, std::string_view key, std::string fallback) {
    const Value &v = field(table, key);
    return v.is_string() ? v.as_string() : fallback;
}
std::int64_t integer(const Value &table, std::string_view key, std::int64_t fallback) {
    const Value &v = field(table, key);
    return v.is_int() ? v.as_int() : fallback;
}
bool boolean(const Value &table, std::string_view key, bool fallback) {
    const Value &v = field(table, key);
    return v.is_bool() ? v.as_bool() : fallback;
}
std::vector<std::string> strings(const Value &table, std::string_view key) {
    std::vector<std::string> out;
    const Value &v = field(table, key);
    if (v.is_array())
        for (const auto &x : v.as_array())
            if (x.is_string())
                out.push_back(x.as_string());
    return out;
}

/// The voice relay's id of a session (its connection's number); 0 for a session without a connection ("recovered:...").
Id voiceId(const std::string &session) {
    Id id{};
    const auto r = std::from_chars(session.data(), session.data() + session.size(), id);
    return r.ec == std::errc{} && r.ptr == session.data() + session.size() ? id : 0;
}

/// 0.2.43 police and sites: a ped model is 16 hex digits or a creator catalogue model name ("s_m_x_lc_policeambient_00");
/// 0 when neither.
std::uint64_t pedModelKey(const std::string &s) {
    std::uint64_t key{};
    if (s.size() == 16) {
        const auto r = std::from_chars(s.data(), s.data() + s.size(), key, 16);
        if (r.ec == std::errc{} && r.ptr == s.data() + s.size()) return key;
    }
    const auto *face = larp::creatorFaceById(s.c_str());
    return face ? face->key : 0;
}

/// True in a build without the game lists (tools/gamedata/README.md): the server modes name people it cannot know. They are left
/// out there, so that every mode starts; a build with lists still refuses a wrong name.
constexpr bool noGameLists = larp::creatorFaceCount == 1 && !larp::creatorFaces[0].key;

/// [population.police] and [[population.sites]] (server/police.hpp, server/population_sites.hpp). Vehicle models are
/// catalogue names, resolved to keys when the vehicle catalogue is loaded (Gameplay::population()).
void readPopulationExtras(const Value &pop, PopulationSettings &ps) {
    const auto fail = [](const std::string &what) { throw std::runtime_error("gameplay.toml: [population] " + what); };
    const auto num = [&](const Value &t, const char *key, double fallback, double lo, double hi, const std::string &where) {
        const Value &v = field(t, key);
        if (v.is_nil()) return fallback;
        const double x = v.as_number(lo - 1);
        if (!(x >= lo && x <= hi))
            fail(where + " " + key + " must be a number from " + std::to_string(lo) + " to " + std::to_string(hi));
        return x;
    };
    const auto pedModels = [&](const Value &t, const char *key, const std::string &where) {
        std::vector<world::PedModel> out;
        for (const auto &name : strings(t, key)) {
            const auto k = pedModelKey(name);
            if (!k && noGameLists) continue;
            if (!k) fail(where + " " + key + ": unknown ped model \"" + name.substr(0, 60) + "\" (16 hex digits or a creator model name)");
            out.push_back({k, std::uint32_t(std::max<std::size_t>(1, larp::creatorOutfits(k)))});
        }
        return out;
    };
    // Warm clothes while it snows (server/winter_looks.hpp): on, with SixM's list, unless said otherwise.
    ps.winter.warm = larp::winterLooks();
    ps.winter.people = larp::winterPeople();
    if (const Value &w = field(pop, "winter"); !w.is_nil()) {
        if (!w.is_map()) fail("winter must be a table");
        for (const auto &e : w.as_map())
            if (e.key != "enabled" && e.key != "looks" && e.key != "people")
                fail("winter has an unknown key \"" + e.key.substr(0, 40) + "\" (enabled, looks, people)");
        ps.winter.enabled = boolean(w, "enabled", true);
        if (!field(w, "looks").is_nil()) {  // "model: 3, 7, 12": the server's own list replaces SixM's
            ps.winter.warm.clear();
            for (const auto &line : strings(w, "looks")) {
                const auto colon = line.find(':');
                const auto model = pedModelKey(line.substr(0, colon));
                const auto looks = larp::creatorOutfits(model);
                if (colon == std::string::npos || !looks) fail("winter looks: \"<person model>: 3, 7, 12\", not \"" + line.substr(0, 60) + "\"");
                std::istringstream in(line.substr(colon + 1));
                for (std::string n; std::getline(in, n, ',');) {
                    const auto a = n.find_first_not_of(' '), b = n.find_last_not_of(' ');
                    std::uint32_t look{};
                    const char *first = a == std::string::npos ? n.data() : n.data() + a, *last = a == std::string::npos ? n.data() : n.data() + b + 1;
                    const auto r = std::from_chars(first, last, look);
                    if (first == last || r.ec != std::errc{} || r.ptr != last || look >= looks)
                        fail("winter looks: \"" + line.substr(0, 60) + "\": this person has looks 0 to " + std::to_string(looks - 1));
                    ps.winter.warm[model].push_back(look);
                }
            }
        }
    }
    if (const Value &w = field(pop, "winter"); w.is_map() && !field(w, "people").is_nil()) {
        ps.winter.people.clear();
        for (const auto &name : strings(w, "people")) {
            const auto model = pedModelKey(name);
            if (!ps.winter.warm.count(model)) fail("winter people: no warm looks known for \"" + name.substr(0, 60) + "\"");
            ps.winter.people.push_back(model);
        }
    }
    const Value &pol = field(pop, "police");
    if (!pol.is_nil()) {
        if (!pol.is_map()) fail("police must be a table");
        for (const auto &e : pol.as_map())
            if (e.key != "enabled" && e.key != "ped_models" && e.key != "vehicle_models" && e.key != "units_per_star" &&
                e.key != "max_units" && e.key != "peds_per_unit" && e.key != "spawn_min_m" && e.key != "spawn_max_m" &&
                e.key != "spawn_every_s" && e.key != "arrest" && e.key != "arrest_radius_m" && e.key != "arrest_hold_s" &&
                e.key != "crew_dispatch" && e.key != "native_dispatch_off" && e.key != "crew_radius_m" && e.key != "crew_window_s")
                fail("police has an unknown key \"" + e.key.substr(0, 40) + "\"");
        auto &c = ps.police;
        c.enabled = boolean(pol, "enabled", false);
        // Crew dispatch and the game's own dispatch off (feature/shared-world-v1, server/crew_dispatch.hpp): off by default.
        ps.crew.crewDispatch = boolean(pol, "crew_dispatch", false);
        ps.crew.nativeDispatchOff = boolean(pol, "native_dispatch_off", false);
        ps.crew.radiusM = float(num(pol, "crew_radius_m", 150, 10, 1000, "police"));
        ps.crew.startWindowMs = std::int64_t(num(pol, "crew_window_s", 60, 1, 600, "police") * 1000);
        c.peds = pedModels(pol, "ped_models", "police");
        ps.policeVehicleNames = strings(pol, "vehicle_models");
        c.unitsPerStar = std::size_t(num(pol, "units_per_star", 1, 1, 4, "police"));
        c.maxUnits = std::size_t(num(pol, "max_units", 4, 1, 8, "police"));
        c.pedsPerUnit = std::size_t(num(pol, "peds_per_unit", 2, 1, 4, "police"));
        c.spawnMin = float(num(pol, "spawn_min_m", 70, 20, 300, "police"));
        c.spawnMax = float(num(pol, "spawn_max_m", 160, 30, 400, "police"));
        c.spawnEveryMs = std::int64_t(num(pol, "spawn_every_s", 2, 0.5, 60, "police") * 1000);
        // 0.2.43 fix: the server's arrest (server/police.hpp).
        c.arrest = boolean(pol, "arrest", true);
        c.arrestRadius = float(num(pol, "arrest_radius_m", 3, 1, 10, "police"));
        c.arrestHoldMs = std::int64_t(num(pol, "arrest_hold_s", 3, 1, 30, "police") * 1000);
        if (c.spawnMax <= c.spawnMin) fail("police spawn_max_m must exceed spawn_min_m");
        if (c.peds.empty() && noGameLists) c.enabled = false;
        if (c.enabled && c.peds.empty()) fail("police enabled requires ped_models");
    }
    // [population.combat] (feature/shared-world-v1, server/npc_combat.hpp): NPCs fought by players, off by default.
    const Value &cmb = field(pop, "combat");
    if (!cmb.is_nil()) {
        if (!cmb.is_map()) fail("combat must be a table");
        for (const auto &e : cmb.as_map())
            if (e.key != "enabled" && e.key != "engage_range_m" && e.key != "hold_s" && e.key != "body_stay_s" && e.key != "max_bodies")
                fail("combat has an unknown key \"" + e.key.substr(0, 40) + "\"");
        auto &c = ps.combat;
        c.enabled = boolean(cmb, "enabled", false);
        c.engageRangeM = float(num(cmb, "engage_range_m", 120, 5, 300, "combat"));
        c.holdMs = std::int64_t(num(cmb, "hold_s", 10, 2, 120, "combat") * 1000);
        c.bodyStayMs = std::int64_t(num(cmb, "body_stay_s", 60, 5, 600, "combat") * 1000);
        c.maxBodies = std::size_t(num(cmb, "max_bodies", 24, 1, 64, "combat"));
    }
    // [population] robbery_clerks (feature/shared-world-v1): the robber's game adopts the store's own clerk for everyone.
    ps.robberyClerks = boolean(pop, "robbery_clerks", false);
    // [population] in_place_handover (feature/shared-world-v1): a new owner turns its copy into the owned NPC in place.
    ps.handover = boolean(pop, "in_place_handover", false);
    // "sites+" adds to the mode's sites (modes.cpp merges it). Without a mode, or in a mode without people, it is still here:
    // no sites is an empty list, so it is the whole list then.
    Value sites = field(pop, "sites");
    if (const Value &more = field(pop, "sites+"); !more.is_nil()) {
        if (!more.is_array() || !(sites.is_nil() || sites.is_array())) fail("\"sites+\" must be [[population.\"sites+\"]] tables");
        Value::Array all = sites.is_nil() ? Value::Array{} : sites.as_array();
        for (const auto &t : more.as_array()) all.push_back(t);
        sites = Value(std::move(all));
    }
    if (!sites.is_nil()) {
        if (!sites.is_array()) fail("sites must be [[population.sites]] tables");
        std::set<std::string> names;
        for (const auto &t : sites.as_array()) {
            if (!t.is_map()) fail("sites must be [[population.sites]] tables");
            for (const auto &e : t.as_map())
                if (e.key != "name" && e.key != "instance" && e.key != "x" && e.key != "y" && e.key != "z" && e.key != "radius_m" &&
                    e.key != "despawn_after_s" && e.key != "ambient_models" && e.key != "npcs" && e.key != "max_extras")
                    fail("sites has an unknown key \"" + e.key.substr(0, 40) + "\"");
            world::SiteConfig sc;
            sc.name = text(t, "name", "");
            if (sc.name.empty() || sc.name.size() > 64 || !names.insert(sc.name).second) fail("sites: every site needs a unique name");
            const std::string where = "site \"" + sc.name + "\"";
            sc.instance = text(t, "instance", "world");
            const auto coord = [&](const Value &tt, const char *k, const std::string &w) {
                const Value &v = field(tt, k);
                if (!v.is_number() || !std::isfinite(v.as_number()) || std::abs(v.as_number()) > 1e5) fail(w + ": " + k + " is required");
                return float(v.as_number());
            };
            sc.center = {coord(t, "x", where), coord(t, "y", where), coord(t, "z", where)};
            sc.radius = float(num(t, "radius_m", 120, 10, 1000, where));
            sc.despawnAfterMs = std::int64_t(num(t, "despawn_after_s", 20, 1, 3600, where) * 1000);
            sc.maxExtras = std::size_t(num(t, "max_extras", 32, 0, 64, where));
            sc.ambientModels = pedModels(t, "ambient_models", where);
            const Value &npcs = field(t, "npcs");
            if (!npcs.is_nil() && !npcs.is_array()) fail(where + ": npcs must be [[population.sites.npcs]] tables");
            if (npcs.is_array())
                for (const auto &n : npcs.as_array()) {
                    world::SiteNpc sn;
                    const std::string model = text(n, "model", "");
                    sn.model = pedModelKey(model);
                    if (!sn.model && noGameLists) continue;
                    if (!sn.model) fail(where + ": unknown npc model \"" + model.substr(0, 60) + "\"");
                    sn.outfits = std::uint32_t(std::max<std::size_t>(1, larp::creatorOutfits(sn.model)));
                    const Value &o = field(n, "outfit");
                    if (o.is_int()) sn.outfit = std::int32_t(std::clamp<std::int64_t>(o.as_int(), 0, 4095));
                    else if (!o.is_nil() && !(o.is_string() && o.as_string() == "random")) fail(where + ": outfit is a number or \"random\"");
                    sn.at = {coord(n, "x", where), coord(n, "y", where), coord(n, "z", where)};
                    sn.heading = float(num(n, "heading", 0, -720, 720, where));
                    const auto b = npcb::parseBehaviour(text(n, "behaviour", "stand"));
                    if (!b || b->behaviour == npcb::chase)
                        fail(where + ": behaviour is \"stand\", \"guard\", \"wander\", \"wander:<m>\" or \"scenario:<hash>\"");
                    sn.behaviour = b->behaviour;
                    sn.arg = b->arg;
                    sc.npcs.push_back(sn);
                }
            if (sc.npcs.size() > 48) fail(where + ": at most 48 npcs");
            ps.sites.push_back(std::move(sc));
        }
    }
}

/// "gameplay.banking/main.lua:30: insufficient-funds: ..." plus a traceback -> "insufficient-funds: ...".
std::string playerMessage(std::string message) {
    if (auto nl = message.find('\n'); nl != std::string::npos)
        message.resize(nl);
    for (;;) {
        auto colon = message.find(".lua:");
        if (colon == std::string::npos)
            break;
        auto next = message.find(": ", colon + 5);
        if (next == std::string::npos)
            break;
        message.erase(0, next + 2);
    }
    if (message.size() > 300)
        message.resize(300);
    return message;
}

std::string money(std::int64_t cents, const std::string &currency) {
    const auto whole = cents / 100, part = (cents < 0 ? -cents : cents) % 100;
    std::string p = std::to_string(part);
    if (p.size() < 2)
        p = "0" + p;
    return std::to_string(whole) + "." + p + " " + currency;
}

// ---- JSON <-> Value (UI bridge calls carry JSON; the services take Values) ----------------
Value toValue(const srv::Json &j) {
    switch (j.kind()) {
    case srv::Json::Kind::Bool: return Value(j.as_bool());
    case srv::Json::Kind::Int: return Value(j.as_int());
    case srv::Json::Kind::Number: return Value(j.as_number());
    case srv::Json::Kind::String: return Value(j.as_string());
    case srv::Json::Kind::Array: {
        Value::Array a;
        for (const auto &x : j.as_array())
            a.push_back(toValue(x));
        return Value(std::move(a));
    }
    case srv::Json::Kind::Object: {
        Value::Map m;
        for (const auto &[k, v] : j.as_object())
            m.push_back(scr::MapEntry{k, toValue(v)});
        return Value(std::move(m));
    }
    default: return Value();
    }
}
srv::Json toJson(const Value &v) {
    if (v.is_bool())
        return srv::Json(v.as_bool());
    if (v.is_int())
        return srv::Json(v.as_int());
    if (v.is_number())
        return srv::Json(v.as_number());
    if (v.is_string())
        return srv::Json(v.as_string());
    if (v.is_array()) {
        srv::JsonArray a;
        for (const auto &x : v.as_array())
            a.push_back(toJson(x));
        return srv::Json(std::move(a));
    }
    if (v.is_map()) {
        srv::JsonObject o;
        for (const auto &e : v.as_map())
            o.emplace_back(e.key, toJson(e.value));
        return srv::Json(std::move(o));
    }
    return srv::Json();
}
/// A gameplay reason code as the page contract's error code.
std::string pageCode(std::string_view reason) {
    if (reason == "stale" || reason == "unsupported" || reason == "restricted" || reason == "conflict") return std::string(reason);
    if (reason == "insufficient-funds") return "insufficient_funds";
    if (reason == "amount-limit" || reason == "balance-limit") return "limit_exceeded";
    if (reason == "no-session" || reason == "no-character") return "no_character";
    if (reason == "invalid") return "invalid_params";
    if (reason == "not-found") return "not_found";
    if (reason == "not-owner") return "not_allowed";
    if (reason == "name-taken") return "name_taken";
    if (reason == "slot-limit") return "slot_limit";
    if (reason == "unsupported") return "unsupported_appearance";
    if (reason == "capacity") return "inventory_full";
    if (reason == "in-use") return "in_use";
    if (reason == "retired") return "retired";
    return "error";
}

/// The SixM connections as msix_server sees them: players list, kick, capacity.
class Players final : public srv::ISessionProvider {
  public:
    gp::SessionCoordinator *coordinator = nullptr;
    std::function<void(const std::string &, const std::string &)> notify;
    std::function<void(const std::string &)> announce;  // a message to everyone (console, dashboard, /announce)
    std::vector<srv::SessionInfo> sessions() override {
        std::vector<srv::SessionInfo> out;
        if (!coordinator)
            return out;
        const std::string admitting = coordinator->admitting_account();
        for (const auto &i : coordinator->sessions()) {
            if (!admitting.empty() && i.account_id == admitting)
                continue;  // a reconnecting player does not take their own slot
            srv::SessionInfo s;
            s.session_id = i.session_id;
            s.identity = i.identity;
            s.name = i.display_name;
            s.connected_at = std::chrono::system_clock::time_point(std::chrono::milliseconds(i.connected_at));
            out.push_back(std::move(s));
        }
        return out;
    }
    srv::Status disconnect(std::string_view session_id, std::string_view reason) override {
        if (!coordinator)
            return {srv::ErrorCode::Unavailable, "not ready"};
        auto st = coordinator->kick(session_id, reason);
        if (!st)
            return {srv::ErrorCode::NotFound, st.message()};
        return {};
    }
    srv::Status send_message(std::string_view session_id, std::string_view text) override {
        if (!coordinator)
            return {srv::ErrorCode::Unavailable, "not ready"};
        if (session_id.empty()) {
            if (announce)
                announce(std::string(text));
            else
                for (const auto &i : coordinator->sessions())
                    notify(i.session_id, "[server] " + std::string(text));
        } else
            notify(std::string(session_id), "[server] " + std::string(text));
        return {};
    }
};

struct Bucket {
    double tokens = 0;
    std::chrono::steady_clock::time_point last{};
    int logins = 0;
};

} // namespace

struct Gameplay::Impl : gp::ISessionHost {
    std::uint64_t vehicleModelKey(const std::string &name) const;  ///< a catalogue name's (or 16 hex digits'); 0: neither
    Kick kick;
    GameplayCounters counters;
    std::string currency = "USD";
    bool requireCharacterToMove = true;
    double rate = 5, burst = 10;
    int loginAttempts = 3;
    std::set<std::string> allowed, noSession;
    std::map<std::string, Bucket> buckets;
    // C016: in-session latency probes ("ping"), answered outside the command bucket but at most
    // once per 250 ms per session.
    std::map<std::string, std::chrono::steady_clock::time_point> pings;
    // SixM Online player list: each client's own reported round trip ("ping <ms>", server/player_status.hpp).
    PlayerStatusBook playerStatus;
    const std::chrono::steady_clock::time_point statusEpoch = std::chrono::steady_clock::now();
    std::int64_t statusNowMs() const {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - statusEpoch).count();
    }
    // SixM Online shared world: per instance one player's game supplies the pedestrians and traffic
    // ("world host"); its ambient snapshots go to the players who see it, whose games mirror them.
    LookupVisible visible;
    LookupPose ambientPose;
    bool ambientEnabled{};
    ambient::Models ambientModels;
    PopulationSettings population;  // 0.2.43 shared pedestrians: [population] + [online] ambient_ped_models
    bool playersCars{};
    Gameplay::LooseCars looseCars;  // the players' own cars nobody sits in ([powers.strength] players_cars)
    NpcApi *npcApi{};               // 0.2.43 sites and police: the npcs.* Lua functions (set while [population] or its drivers are on)
    struct AmbientHost {
        std::string instance;
        Id frame{}, epoch{}, entity{}, generation{};
        std::chrono::steady_clock::time_point seen{};
        ambient::Report report;
    };
    Id nextAmbientGeneration{};
    std::map<std::string, AmbientHost> worldHosts;
    struct AmbientSource { std::string host; Id generation{}, sequence{}; };
    std::map<std::string, AmbientSource> ambientSource; // each recipient has its own source lease
    struct AmbientLimit {
        std::chrono::steady_clock::time_point last{};
        double creationTokens = ambientPedBudget + ambientVehicleBudget;
    };
    std::map<std::string, AmbientLimit> ambientLimits;
    uiprofile::Profile ui; // gameplay.toml [ui]: what the client shows (default: freeroam)
    // SixM Online: gameplay.toml [online] realm. "official" turns on first-party progression and its
    // isolation checks (declared by the online.* resources); "" or "community" otherwise.
    std::string onlineRealm;
    std::map<std::string, Pose> readyPoses; // C016: the position each session's runtime-ready reported
    std::map<std::string, Pose> characterSpawns; // SixM Online: per-character spawn (home), set by a resource
    std::vector<Pose> joinSpawns;                // the owner's [[vitals.spawn_points]] with join = true
    std::set<std::string> movementLogged;
    struct Notice {
        std::string session, text;
        std::string state; // a state event (wallet.changed): a newer one replaces it
    };
    std::deque<Notice> notices;
    Listing listed;
    std::string boot = std::to_string(std::random_device{}()) + std::to_string(std::random_device{}());

    // Server directory registration (background thread; the main loop never waits on HTTP).
    std::string directoryUrl, directoryToken, directoryHost;
    unsigned heartbeatS = 30, gamePort = 0;
    std::string version, protocol, tlsPin;
    std::atomic<std::uint32_t> playing{0};
    std::thread directoryThread;
    std::mutex directoryMutex;
    std::condition_variable directoryWake;
    bool directoryStop = false;
    // The website's registration (docs/hosting/REGISTRATION.md): <data>/state/registration.json makes the
    // server send the website a heartbeat every 30 s (background thread, same stop signal as above).
    fs::path dataDir;
    std::thread registrationThread;
    std::mutex teamMutex;
    std::optional<std::vector<std::pair<std::string, std::string>>> pendingTeam; // the website team, for the main loop
    std::vector<std::pair<std::string, std::string>> appliedTeam;

    std::unique_ptr<msix::data::Database> db;
    std::unique_ptr<gp::GameplayServices> services;
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    // C009: vitals, world state and vehicles. Declared before the resource manager, whose
    // native functions use these services, so it outlives them.
    std::unique_ptr<GameplayCapabilities> capabilities;
#endif
    std::unique_ptr<hover::RocketBook> hoverbikes;  // Skyhook ([hoverbike] enabled; server/hover_rockets.hpp)
    Gameplay::HoverWorld hoverWorld;
    std::vector<std::uint32_t> arenaStepUs;  // printed at shutdown (arena_stats)
    std::unique_ptr<arena::Service> arenas;  // SixM Arcade (server/arena_service.hpp); off without [arena] enabled
    Gameplay::ArenaWorld arenaWorld;
    std::uint64_t hoverLogs{};
    // 0.2.43 shared robbery world state ([robbery_world]; server/robbery_world_service.hpp). Before the resource manager,
    // whose msix.robbery_world.* functions use it.
    std::unique_ptr<RobberyWorldService> robberyWorld;
    // A011: who may log in. "sixm:<join token>" (SixM accounts) and/or "synthetic:<name>"
    // (development only, enabled explicitly by authentication = "synthetic" or "sixm+synthetic").
    struct Identity final : gp::IAccountIdentityProvider {
        auth::Verifier *verifier = nullptr;
        bool synthetic = false;
        gp::SyntheticIdentityProvider syntheticProvider{true};
        // The join token's "perks" by session, for msix.players.perks. Written while the login runs (`session` is the
        // one logging in), so a resource finds them in its first event about the player.
        std::string session;
        std::map<std::string, auth::Perks> perks;
        std::string_view name() const override { return "sixm"; }
        scr::Result<gp::AuthenticatedIdentity> authenticate(std::string_view credential) override {
            constexpr scr::ErrorCode denied = scr::ErrorCode::PermissionDenied;
            if (credential.starts_with("sixm:")) {
                if (!verifier)
                    return scr::Status{denied, "not_accepted: this server does not accept SixM accounts"};
                const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
                auto o = verifier->verify(credential.substr(5), now);
                if (!o.ok)
                    return scr::Status{denied, o.code + ": " + o.message};
                if (o.player.perks.holder && !session.empty()) perks[session] = o.player.perks;
                return gp::AuthenticatedIdentity{"sixm", o.player.sub, o.player.name};
            }
            if (credential.starts_with("synthetic:")) {
                if (!synthetic)
                    return scr::Status{denied, "not_accepted: development logins are disabled on this server"};
                return syntheticProvider.authenticate(credential);
            }
            return scr::Status{denied, "malformed: unknown kind of login (sixm:<token> or synthetic:<name>)"};
        }
    } identity;
    std::unique_ptr<auth::Verifier> verifier;
    // Resource UI methods, events and store (docs/RESOURCE_API.md). Declared before the resource
    // manager, whose native functions use it, so it outlives them.
    std::unique_ptr<ResourceApi> resourceApi;
    // Outbound HTTP for resources (msix.http.*, server/http_api.hpp); outlives the manager too.
    std::unique_ptr<HttpApi> httpApi;
    std::unique_ptr<scr::ResourceManager> resources;
    // [resources] start: the resources this server starts (from its mode or gameplay.toml).
    std::vector<std::string> startList;
    bool startListed = false;
    std::set<std::string> notAdded;  // new stock resources this server could not take yet (named once at the start)
    std::string startListFrom;  // for messages: "[resources] start" or "mode roleplay"
    void startListedResources() {
        if (!startListed) return;
        for (const auto &id : startList) {
            if (!resources->resource(id)) {
                if (notAdded.contains(id)) continue;
                const auto from = sixm::stock::packaged(sixm::stock::package(), id);
                std::cout << "{\"event\":\"resource_failed\",\"resource\":\"" << jsonEscape(id) << "\",\"error\":\""
                          << jsonEscape(startListFrom + " needs " + id + ", which is not installed: no resources/" + id + "/resource.toml" +
                                        (from.empty() ? "" : ". Copy the folder " + sixm::stock::shown(from) + " to resources, or leave it out: [resources] \"start-\" = [\"" + id + "\"]"))
                          << "\"}\n";
                continue;
            }
            (void)resources->start(id);  // a failure is reported with the resource's own error
        }
    }
    // After an update: when a resource that ran before does not start any more, the old folders come back before
    // anybody joins (server/stock_resources.hpp).
    void settleRefresh(sixm::stock::Refresh &refresh) {
        const auto started = [&] {
            std::vector<sixm::stock::Started> out;
            for (const auto &r : resources->resources()) {
                sixm::stock::Started s{r.id, r.state == scr::ResourceState::Started, r.last_error, {}};
                for (const auto &d : r.dependencies) s.needs.push_back(d.id);
                out.push_back(std::move(s));
            }
            return out;
        };
        try {
            for (auto back = refresh.check(started()); !back.empty(); back = refresh.check(started())) {
                std::string names, errors;
                for (const auto &id : back) names += (names.empty() ? "" : ", ") + id;
                for (const auto &s : started())
                    if (!s.running && !s.error.empty()) errors += (errors.empty() ? "" : "; ") + s.id + ": " + s.error.substr(0, s.error.find('\n'));
                for (const auto &id : back) (void)resources->stop(id);
                for (const auto &p : refresh.putBack(back))
                    std::cout << "{\"event\":\"warning\",\"text\":\"resource update: the old version could not be put back: " << jsonEscape(p) << "\"}\n";
                std::cout << "{\"event\":\"resource_put_back\",\"resources\":\"" << jsonEscape(names) << "\",\"message\":\""
                          << jsonEscape("the new version did not start, so the old one is back: " + names + ". Error: " + errors) << "\"}\n";
                if (startListed) startListedResources();
                else (void)resources->start_all();
            }
            refresh.finish(started());
            for (const auto &note : refresh.notes()) std::cout << "{\"event\":\"warning\",\"text\":\"resource update: " << jsonEscape(note) << "\"}\n";
        } catch (const std::exception &e) {
            std::cout << "{\"event\":\"warning\",\"text\":\"resource update: " << jsonEscape(e.what()) << "\"}\n";
        }
    }
    // "restart schedule" (server/process_restart.hpp).
    bool processRestarts = false;
    std::optional<std::string> restartRequest;
    void scheduledRestart(const std::string &reason) {
        log("scheduled_restart", "\"process\":" + std::string(processRestarts ? "true" : "false") + ",\"reason\":\"" + jsonEscape(reason) + "\"");
        if (processRestarts) {
            restartRequest = reason;
            return;
        }
        if (const auto st = server->restart(reason); !st) {
            std::cout << "{\"event\":\"warning\",\"text\":\"restart: " << jsonEscape(st.message()) << "\"}\n";
            return;
        }
        startListedResources();  // MSix starts every resource itself only without a list
        for (const auto &r : resources->resources())
            if (r.state != scr::ResourceState::Started && !r.last_error.empty())
                std::cout << "{\"event\":\"resource_failed\",\"resource\":\"" << jsonEscape(r.id) << "\",\"error\":\""
                          << jsonEscape(r.last_error) << "\"}\n";
    }
    // resource watch (hot reload, server/resource_commands.hpp); after `resources`, which it uses.
    std::unique_ptr<sixm::resources::Watcher> watcher;
    // Server content (resource.toml [client]): rebuilt when the set of running resources or one of
    // their start counts changes (a restart, a hot reload), checked at most once a second.
    sixm::content::Store content;
    std::string contentKey, contentIndex;
    std::map<std::string, Value> resourceConfig;  // [resource_config], for [client] ui_if
    bool contentChanged = false;
    // Server-sent game content (resource.toml [client] stream, gameplay.toml [stream], server/stream_content.hpp): rebuilt
    // with the pages. streamChanged: send the new content.stream event to every player who negotiated it.
    sixm::stream::Store stream;
    std::string streamEvent;
    bool streamChanged = false;
    // Server sounds (msix.sound.*, server/stream_sounds.hpp): notices only for clients with streamSoundCapability.
    sixm::stream::SoundBudget soundBudget;
    sixm::stream::SoundsPlaying soundsPlaying;
    std::uint64_t nextSoundId = 0;
    std::vector<std::pair<std::string, std::string>> soundNotices;
    std::chrono::steady_clock::time_point contentChecked{};
    void refreshContent() {
        std::string key;
        for (const auto &r : resources->resources())
            if (r.state == scr::ResourceState::Started)
                key += r.id + ":" + std::to_string(r.starts) + ";";
        if (key == contentKey)
            return;
        contentKey = key;
        content.clear();
        for (const auto &r : resources->resources())
            if (const auto own = resourceConfig.find(r.id);
                r.state == scr::ResourceState::Started && content::pagesOn(r.directory, own == resourceConfig.end() ? nullptr : &own->second))
                for (const auto &problem : content.addResource(r.id, r.directory))
                    std::cout << "{\"event\":\"content_refused\",\"resource\":\"" << jsonEscape(problem.resource)
                              << "\",\"error\":\"" << jsonEscape(problem.message) << "\"}\n";
        for (const auto &page : content.pages())
            for (const auto &w : page.warnings)
                std::cout << "{\"event\":\"content_warning\",\"resource\":\"" << jsonEscape(page.resource) << "\",\"page\":\""
                          << jsonEscape(page.id) << "\",\"warning\":\"" << jsonEscape(w) << "\"}\n";
        auto index = content.indexEvent();
        if (index.size() > maxText) {
            std::cout << "{\"event\":\"content_refused\",\"resource\":\"\",\"error\":\"the page list is larger than one "
                         "message; send fewer pages\"}\n";
            content.clear();
            index = content.indexEvent();
        }
        if (index != contentIndex) {
            contentIndex = std::move(index);
            contentChanged = true;
            if (!content.pages().empty() || !contentKey.empty())
                std::cout << "{\"event\":\"content\",\"pages\":" << content.pages().size() << ",\"bytes\":" << content.bytes() << "}\n";
        }
        refreshStream();
    }
    void refreshStream() {
        // Sounds of resources that are no longer running stop for everyone who hears them.
        for (const auto &res : soundsPlaying.resources()) {
            const bool running = std::any_of(resources->resources().begin(), resources->resources().end(), [&](const auto &r) {
                return r.id == res && r.state == scr::ResourceState::Started;
            });
            if (!running)
                for (auto &[id, sessions] : soundsPlaying.stopResource(res))
                    for (auto &s : sessions) soundNotices.emplace_back(s, sixm::stream::soundStopText(id));
        }
        stream.clear();
        if (!stream.config().enabled)
            return;
        for (const auto &r : resources->resources())
            if (r.state == scr::ResourceState::Started)
                for (const auto &problem : stream.addResource(r.id, r.directory))
                    std::cout << "{\"event\":\"stream_refused\",\"resource\":\"" << jsonEscape(problem.resource) << "\",\"error\":\""
                              << jsonEscape(problem.message) << "\"}\n";
        stream.finish();
        for (const auto &w : stream.warnings())
            std::cout << "{\"event\":\"stream_warning\",\"warning\":\"" << jsonEscape(w) << "\"}\n";
        auto event = stream.event();
        if (event != streamEvent) {
            streamEvent = std::move(event);
            streamChanged = true;
            std::size_t sounds = 0, textures = 0, models = 0;
            for (const auto &e : stream.entries())
                (e.kind == sixm::stream::Kind::sound ? sounds : e.kind == sixm::stream::Kind::texture ? textures : models)++;
            std::cout << "{\"event\":\"stream\",\"files\":" << stream.entries().size() << ",\"bytes\":" << stream.bytes()
                      << ",\"sounds\":" << sounds << ",\"textures\":" << textures << ",\"models\":" << models << ",\"digest\":\""
                      << stream.digest() << "\"}\n";
        }
    }
    std::unique_ptr<srv::ScriptingResourceController> controller;
    Players players;
    std::unique_ptr<srv::ServerManager> server;
    std::unique_ptr<gp::ServerAdmission> admission;
    std::unique_ptr<gp::SessionCoordinator> sessions;
    std::unique_ptr<srv::ScriptingErrorForwarder> errors;

    // Console (opt-in): lines read on a helper thread, run on the main thread.
    struct ConsoleInput {
        std::mutex mutex;
        std::deque<std::string> lines;
    };
    std::shared_ptr<ConsoleInput> consoleInput = std::make_shared<ConsoleInput>();
    // 0.2.41.1: console commands from <data>/operator-commands.txt, for hosts whose service has no console input
    // (Gameplay::update reads the file once a second and deletes it).
    std::chrono::steady_clock::time_point nextInbox{};

    // The F8 menu's policy (server/menu_policy.hpp, gameplay.toml [menu]): the configuration, each player's resource
    // override (msix.menu.set_policy, by identity, so a resumed session keeps it), what each game was told last, and
    // the blocked attempts already reported (one sixm.menu.blocked per session and feature every 2 s).
    menupolicy::Config menuPolicy;
    std::map<std::string, menupolicy::Override> menuOverrides;
    std::map<std::string, menupolicy::Effective> menuSent;
    std::map<std::string, Value> clientOptions;  ///< session -> what a resource set (players.set_client_options)
    std::map<std::pair<std::string, unsigned>, std::chrono::steady_clock::time_point> menuReported;
    // [spawn] starter_weapons (server/starter_weapons.hpp): what every player is given on joining and after a respawn.
    starter::Book starterWeapons;
    // New characters' names (server/character_names.hpp). The looks of the names in use are read once, when somebody first
    // makes a character, and again after one was given up.
    bool latinNames = false;
    std::string characterServer;
    std::optional<std::set<std::string>> nameLooks;
    struct NameProblem {
        std::string code, text;  ///< "" / "": the name is fine; code invalid_name or name_taken
    };
    NameProblem nameProblem(const std::string &name) {
        if (auto why = names::problem(name, latinNames); !why.empty()) return {"invalid_name", std::move(why)};
        if (!nameLooks) {
            auto all = db->read<std::set<std::string>>([&](msix::data::Transaction &tx) -> scr::Result<std::set<std::string>> {
                auto rows = tx.query("SELECT name FROM characters WHERE server_id = ? AND state = 'active'", {characterServer});
                if (!rows) return rows.error();
                std::set<std::string> out;
                for (const auto &r : rows.value()) out.insert(names::look(r.text(0)));
                return out;
            });
            if (!all) return {};  // the service refuses the same name itself
            nameLooks = std::move(all).value();
        }
        if (nameLooks->contains(names::look(name))) return {"name_taken", "this name, or one that looks like it, is taken"};
        return {};
    }
    std::map<std::string, std::string> suspendedAs;  // character -> the session whose connection was lost (its weapons and restraints wait)
    loadout::Book loadouts;      // msix.weapons (server/player_loadout.hpp)
    loadout::Controls controls;  // msix.players.control
    loadout::Poses poses;        // what the others show of them
    std::int64_t posesAt = 0;
    std::set<std::string> unknownPlaces;  // online.blips kinds the log named already, by resource
    bool vehicleKeys = true;     // [client.world] vehicle_keys: a car without its key does not start
    std::uint32_t startsOf(const std::string &resource) const {
        const auto r = resources->resource(resource);
        return r && (r.value().state == scr::ResourceState::Started || r.value().state == scr::ResourceState::Starting) ? r.value().starts : 0;
    }
    VoiceChannels *voiceChannels{};  // msix.voice (server/voice_channels.hpp), the relay's; null without voice
    /// What happened in the channels since the last tick, for the resources.
    void voiceEvents() {
        if (!voiceChannels) return;
        for (const auto &e : voiceChannels->take()) {
            const std::string session = std::to_string(e.session);
            if (e.kind == VoiceChannels::Event::Kind::callEnded)
                resources->emit("voice.call_ended", Value::map({{"resource", Value(e.resource)}, {"a", Value(session)}, {"b", Value(std::to_string(e.other))},
                                                                {"reason", Value(e.hungUp ? "hangup" : "left")}}));
            else
                resources->emit(e.kind == VoiceChannels::Event::Kind::talkStart ? "voice.talk_start" : "voice.talk_stop",
                                Value::map({{"resource", Value(e.resource)}, {"channel", Value(e.channel)}, {"session", Value(session)}}));
        }
    }
    std::unique_ptr<interact::Book> interact;  // 0.2.46 msix.interact (server/interact.hpp)
    std::unique_ptr<powers::Book> powers;      // msix.powers (server/powers.hpp)
    std::unique_ptr<powers::HexBook> hexes;    // the hexlord's (server/hex_powers.hpp)
    std::function<void(const std::string &session, const std::string &instance, const Pose &to)> gateAhead;
    std::uint64_t powerMoveLogs{}, powerHitLogs{}, hexLogs{};
    std::unique_ptr<powers::MoveBook> moves;   // super strength (server/power_moves.hpp)
    std::unique_ptr<powers::BeamBook> beams;   // heat vision (server/power_beam.hpp)
    std::vector<powers::Zone> powerZones(const Value &cfg, const powers::Settings &s) const {
        std::vector<powers::Zone> zones = s.safe;
        if (!(s.safeSpawnM > 0)) return zones;
        const auto add = [&](const Value &list) {
            if (!list.is_array()) return;
            for (const auto &p : list.as_array()) {
                const Value &x = field(p, "x"), &y = field(p, "y"), &z = field(p, "z");
                if (x.is_number() && y.is_number() && z.is_number())
                    zones.push_back({float(x.as_number()), float(y.as_number()), float(z.as_number()), float(s.safeSpawnM)});
            }
        };
        add(field(field(cfg, "vitals"), "spawn_points"));
        add(field(field(cfg, "combat"), "respawn_points"));
        return zones;
    }
    void starterWeaponsEvent(std::string_view event, const Value &p) {
        if (event != "session.character_activated") return;
        const std::string session = text(p, "session", "");
        if (!loadouts.owns(session))
            if (auto data = starterWeapons.occasion(session, "join")) uiEvent(session, "player.starter_weapons", toJson(*data));
        bodyAgain(session);  // a resumed session: what scripts decided before still holds
        if (!population.director.keepOut.empty()) {  // the game keeps its own parked vehicles off these places
            Value::Array places;
            for (const auto &k : population.director.keepOut)
                places.push_back(Value::map({{"x", Value(double(k.at.x))}, {"y", Value(double(k.at.y))}, {"z", Value(double(k.at.z))}, {"radius", Value(double(k.radius))}}));
            uiEvent(session, "world.keep_out", toJson(Value::map({{"places", Value(std::move(places))}})));
        }
    }
    /// A new body (a respawn, a reconnection): a script's list of weapons and its restraints again.
    void bodyAgain(const std::string &session) {
        if (auto data = loadouts.again(session)) uiEvent(session, "player.loadout", toJson(*data));
        if (const auto *c = controls.of(session)) uiEvent(session, "player.control", toJson(loadout::controlData(*c)));
    }
    /// player.poses: twice a second while anybody has ever been posed (joins, deaths and instance changes show up here too).
    void posesTick() {
        if (statusNowMs() - posesAt < 500) return;
        posesAt = statusNowMs();
        const auto held = controls.posed();
        if (held.empty() && !poses.used()) return;
        const auto instanceOf = [this](const std::string &character) {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
            if (capabilities) return capabilities->instances().of(character).instance;
#endif
            return std::string();
        };
        std::vector<loadout::Poses::Viewer> viewers;
        std::map<std::string, std::string> where;
        for (const auto &i : sessions->sessions())
            if (i.state == gp::SessionState::Active) viewers.push_back({i.session_id, where[i.session_id] = instanceOf(i.character_id)});
        std::vector<loadout::Poses::Posed> posed;
        for (const auto &[session, pose] : held) {
            const auto at = where.find(session);
            const auto body = at != where.end() && ambientPose ? ambientPose(session) : std::nullopt;
            if (!body) continue;
#ifdef SIXM_GAMEPLAY_CAPABILITIES
            if (capabilities && capabilities->dead(session)) continue;  // the body lies; the pose comes back with the respawn
#endif
            posed.push_back({session, at->second, std::to_string(body->entity), pose});
        }
        poses.update(posed, viewers, [this](const std::string &session, const Value &data) { uiEvent(session, "player.poses", toJson(data)); });
    }
    /// A list set by a script replaces the starter weapons: one still waiting in the game is not given on top.
    void starterWeaponsOff(const std::string &session) {
        if (starterWeapons.config().weapons.empty()) return;
        if (auto data = starterWeapons.occasion(session, "other", false)) uiEvent(session, "player.starter_weapons", toJson(*data));
    }
    /// A respawn: the vitals service's events reach GameplayCapabilities, not observe(), so its player.respawned notice
    /// is the occasion (whoever respawned the player: gameplay.lifecycle, the server's fallback, a resource).
    static bool respawnNotice(const std::string &text) { return text.find("\"name\":\"player.respawned\"") != std::string::npos; }
    void starterWeaponsRespawn(const std::string &session) {
        if (arenas && arenas->inside(session)) return;  // an arena's loadout, not the open world's weapons
        if (!loadouts.owns(session))
            if (auto data = starterWeapons.occasion(session, "respawn")) uiEvent(session, "player.starter_weapons", toJson(*data));
        bodyAgain(session);
    }
    std::chrono::steady_clock::time_point nextMenuCheck{};
    // [economy] game_wallet (docs/developers/GAME_WALLET.md): "off", "read" (the game reports its wallet and BuckMe) or
    // "mirror" (and the game's wallet shows the character's cash, up to gameWalletCap dollars).
    std::string gameWallet = "off";  // 0.2.43 "sync": the mirror, and the game's own spends charged (server/wallet_sync.hpp)
    walletsync::SpendBook spendBook;  // "sync": the spends applied, by character and game run
    std::map<std::string, std::chrono::steady_clock::time_point> spendReportAt;
    std::int64_t gameWalletCap = 20000;
    std::string gameBank = "off";  // "read": the game reports its BuckMe balance too (it is never written)
    bool walletReports() const { return gameWallet != "off" || gameBank == "read"; }
    struct WalletSeen {
        std::int64_t cash = -1, bank = -1, at = 0;  // dollars; at: Unix ms
        std::string mirror;                         // the game module's mirror state ("on", "no-wallet", ...)
    };
    std::map<std::string, WalletSeen> walletSeen;  // session -> the game's last wallet-observed report

    std::string identityOf(const std::string &session) {
        auto info = sessions->session(session);
        return info ? info->identity : std::string{};
    }
    /// Every role the player holds for the menu's rules (operators, server.toml roles and their parents, a resource's).
    std::set<std::string> menuRoles(const std::string &session) {
        auto info = sessions->session(session);
        if (!info || !server) return {};
        std::map<std::string, std::string> parents;
        for (const auto &r : server->access().roles()) parents[r.name] = r.inherits;
        std::vector<std::string> assigned = server->access().roles_of(info->identity);
        if (operatorStore)
            if (auto role = operatorStore->roleOf(info->identity); !role.empty()) assigned.push_back(accessRole(role));
        const auto o = menuOverrides.find(info->identity);
        return menupolicy::rolesOf(assigned, [&](const std::string &r) {
            const auto it = parents.find(r);
            return it == parents.end() ? std::string() : it->second;
        }, o == menuOverrides.end() ? std::vector<std::string>{} : o->second.roles);
    }
    menupolicy::Effective menuFor(const std::string &session) {
        const auto o = menuOverrides.find(identityOf(session));
        return menupolicy::resolve(menuPolicy, menuRoles(session), o == menuOverrides.end() ? nullptr : &o->second);
    }
    /// Tells the player's game its menu policy when it changed. A game that has heard nothing keeps every feature, so a
    /// player with everything is only told once something was taken away before (servers without [menu] send nothing).
    void sendMenuPolicy(const std::string &session) {
        if (session.empty() || session.starts_with("recovered:")) return;
        const auto e = menuFor(session);
        const auto it = menuSent.find(session);
        if (it == menuSent.end() ? e.open() : it->second == e) return;
        menuSent[session] = e;
        uiEvent(session, "player.menu", toJson(menupolicy::eventData(menuPolicy, e)));
#ifdef SIXM_GAMEPLAY_CAPABILITIES
        if (capabilities) capabilities->pvpPolicyChanged(session);  // a protection the policy took away goes off (0.2.43)
#endif
        log("menu_policy", "\"session\":\"" + jsonEscape(session) + "\",\"enabled\":" + (e.enabled ? "true" : "false") +
                               ",\"features\":\"" + e.features.to_string() + "\"");
    }
    /// Once a second: role changes (operator set, the website team) reach the players' games.
    void menuTick() {
        const auto now = std::chrono::steady_clock::now();
        if (now < nextMenuCheck) return;
        nextMenuCheck = now + std::chrono::seconds(1);
        std::set<std::string> live;
        for (const auto &i : sessions->sessions()) {
            if (i.state == gp::SessionState::Suspended || i.session_id.starts_with("recovered:")) continue;
            live.insert(i.session_id);
            sendMenuPolicy(i.session_id);
        }
        std::erase_if(menuSent, [&](const auto &kv) { return !live.contains(kv.first); });
        std::erase_if(menuReported, [&](const auto &kv) { return now - kv.second > std::chrono::seconds(10); });
        // Nobody stays cuffed by a resource that stopped or started over.
        const auto starts = [this](const std::string &resource) { return startsOf(resource); };
        loadouts.sweep(starts);
        for (const auto &session : controls.sweep(starts)) uiEvent(session, "player.control", srv::Json::object());
        if (voiceChannels) voiceChannels->sweep(starts);
    }
    /// A player tried a feature the policy blocks: sixm.menu.blocked for the resources (and the log), at most once per
    /// session and feature every 2 s. source: "server" (the server refused the action) or "menu" (the menu's report).
    void menuBlocked(const std::string &session, menupolicy::Feature f, const std::string &method, const char *source) {
        const auto now = std::chrono::steady_clock::now();
        auto &last = menuReported[{session, static_cast<unsigned>(f)}];
        if (last != std::chrono::steady_clock::time_point{} && now - last < std::chrono::seconds(2)) return;
        last = now;
        std::string character;
        if (auto c = sessions->active_character(session)) character = c.value();
        log("menu_blocked", "\"session\":\"" + jsonEscape(session) + "\",\"feature\":\"" + std::string(menupolicy::nameOf(f)) +
                                "\",\"method\":\"" + jsonEscape(method) + "\",\"source\":\"" + source + "\"");
        Value::Map e{{"session", Value(session)}, {"feature", Value(std::string(menupolicy::nameOf(f)))},
                     {"method", Value(method)}, {"source", Value(source)}};
        if (!character.empty()) e.push_back({"character_id", Value(character)});
        resources->emit("sixm.menu.blocked", Value(std::move(e)));
    }

    // Operators (server/operators.hpp): roles by SixM account, in <data>/operators.toml, and the
    // in-game commands typed in the lobby chat with a '/'.
    std::unique_ptr<operators::Store> operatorStore;
    Gameplay::OperatorHooks operatorHooks;
    /// MSix roles carrying each website role's permissions, so built-in commands (kick, ban, announce,
    /// resource restart) run as the operator's own identity: checked, and audited with who did it.
    static std::string accessRole(const std::string &role) { return "sixm-" + role; }
    struct OperatorHost final : operators::Host {
        Impl *m = nullptr;
        std::vector<operators::Player> players() override {
            std::vector<operators::Player> out;
            for (const auto &i : m->sessions->sessions())
                if (i.state != gp::SessionState::Suspended && !i.session_id.starts_with("recovered:"))
                    out.push_back({i.session_id, i.identity, i.display_name});
            return out;
        }
        operators::Reply execute(const operators::Player &actor, const std::string &line) override {
            auto r = m->server->execute(srv::Invoker{actor.identity, srv::InvocationSource::Game, {}}, line);
            return {r.ok(), r.message};
        }
        operators::Reply mute(const operators::Player &target, bool muted) override {
            if (!m->operatorHooks.mute) return {false, "proximity voice is off on this server"};
            auto r = m->operatorHooks.mute(target.session, muted);
            return {r.ok, r.text};
        }
        operators::Reply voiceRange(float metres) override {
            if (!m->operatorHooks.voiceRange) return {false, "proximity voice is off on this server"};
            auto r = m->operatorHooks.voiceRange(metres);
            return {r.ok, r.text};
        }
#ifdef SIXM_GAMEPLAY_CAPABILITIES
        static operators::Reply status(const scr::Status &st) { return {st.ok(), st.ok() ? std::string{} : playerMessage(st.message())}; }
        operators::Reply setTime(int hour, int minute) override {
            if (!m->capabilities) return {false, "this server has no world clock"};
            if (!m->capabilities->world().capabilities().clock) return {false, "the game runtime does not show the server's clock"};
            return status(m->capabilities->world().set_time(hour, minute, 0));
        }
        operators::Reply setWeather(const std::string &name) override {
            if (!m->capabilities) return {false, "this server has no world state"};
            // 0.2.43 [world.dynamic_weather]: "auto" hands the weather back to the server's cycle; a name holds it.
            if (name == "auto") {
                auto r = m->capabilities->resumeWeatherCycle();
                return {r.ok, r.text};
            }
            const auto &w = m->capabilities->world().capabilities().weathers;
            if (w.empty()) return {false, "the game runtime publishes no weathers on this server"};
            if (!w.contains(name)) {
                std::string names;
                for (const auto &x : w) names += (names.empty() ? "" : ", ") + x;
                return {false, "unknown weather (" + names + ")"};
            }
            auto r = m->capabilities->holdWeather(name);
            return {r.ok, r.ok ? std::string{} : playerMessage(r.text)};
        }
        operators::Reply setDensity(double value) override {
            if (!m->capabilities) return {false, "this server has no world state"};
            const auto &channels = m->capabilities->world().capabilities().density_channels;
            if (channels.empty()) return {false, "the game runtime publishes no density channels on this server"};
            for (const auto &c : channels)
                if (auto st = m->capabilities->world().set_density(c, value); !st) return status(st);
            return {true, {}};
        }
#else
        operators::Reply setTime(int, int) override { return {false, "this server has no world clock"}; }
        operators::Reply setWeather(const std::string &) override { return {false, "this server has no world state"}; }
        operators::Reply setDensity(double) override { return {false, "this server has no world state"}; }
#endif
        std::string serverInfo() override {
            const auto cfg = m->server->config();
            std::string out = cfg.name + "\nPlayers " + std::to_string(players().size()) + "/" + std::to_string(cfg.max_players) +
                              "  realm " + (m->onlineRealm.empty() ? std::string("none") : m->onlineRealm) + "  id " + m->listed.serverId;
#ifdef SIXM_GAMEPLAY_CAPABILITIES
            if (m->capabilities) {
                const auto w = m->capabilities->world().snapshot();
                char clock[16];
                std::snprintf(clock, sizeof clock, "%02lld:%02lld", static_cast<long long>(w.clock.hour), static_cast<long long>(w.clock.minute));
                out += std::string("\nWorld time ") + clock + (w.clock.frozen ? " (frozen)" : "") +
                       "  weather " + (w.weather.empty() ? std::string("default") : w.weather);
                if (const auto mode = m->capabilities->weatherMode(); !mode.empty()) out += " (" + mode + ")";
                std::string density;
                for (const auto &[c, v] : w.density) {
                    char num[16];
                    std::snprintf(num, sizeof num, "%.2g", v);
                    density += (density.empty() ? "" : ", ") + c + " " + num;
                }
                if (!density.empty()) out += "\nDensity " + density;
            }
#endif
            out += "\n" + (m->operatorHooks.voiceInfo ? m->operatorHooks.voiceInfo() : std::string("Proximity voice off"));
            return out;
        }
        void record(const operators::Player &actor, const std::string &role, const std::string &command, const std::string &target,
                    const std::string &outcome, const std::string &detail) override {
            m->log("operator_command", "\"actor\":\"" + jsonEscape(actor.identity) + "\",\"name\":\"" + jsonEscape(actor.name) +
                                       "\",\"session\":\"" + jsonEscape(actor.session) + "\",\"role\":\"" + jsonEscape(role) +
                                       "\",\"command\":\"" + jsonEscape(command) + "\",\"target\":\"" + jsonEscape(target) +
                                       "\",\"outcome\":\"" + jsonEscape(outcome) + "\",\"detail\":\"" + jsonEscape(ui::clip(detail, 300)) + "\"");
            srv::AuditEntry e;
            e.time = std::chrono::system_clock::now();
            e.actor = actor.identity;
            e.source = "game";
            e.action = "operator /" + command;
            e.target = target;
            e.outcome = outcome == "ok" ? "ok" : outcome == "denied" ? "denied" : outcome == "failed" ? "failed" : "invalid";
            e.detail = ui::clip(detail, 300);
            m->server->audit().record(std::move(e));
        }
    } operatorHost;
    std::unique_ptr<operators::Commands> operatorCommands;

    /// The MSix role assignments follow operators.toml: each operator holds exactly sixm-<role>.
    void syncOperatorAccess() {
        auto &access = server->access();
        for (const auto &[who, roles] : access.runtime_assignments())
            for (const auto &role : roles)
                if (role.starts_with("sixm-") && accessRole(operatorStore->roleOf(who)) != role)
                    (void)access.revoke(who, role);
        for (const auto &op : operatorStore->list()) {
            const auto held = access.roles_of(op.identity);
            if (std::find(held.begin(), held.end(), accessRole(op.role)) == held.end())
                if (auto st = access.assign(op.identity, accessRole(op.role)); !st)
                    log("operator_warning", "\"identity\":\"" + jsonEscape(op.identity) + "\",\"error\":\"" + jsonEscape(st.message()) + "\"");
        }
    }
    /// A '/' line typed in the lobby chat by the player of `session`.
    operators::Reply operatorCommand(const std::string &session, const std::string &line) {
        auto info = sessions->session(session);
        if (!info) return {false, "log in first"};
        auto reply = operatorCommands->run({session, info->identity, info->display_name}, line);
        // "/job-start" in the chat: a line the operator commands do not know runs as a player
        // command when [player_commands] allows it (resource commands, as FiveM's chat commands).
        if (!reply.ok && reply.text.starts_with("Unknown command /")) {
            std::vector<std::string> words;
            std::istringstream in(line.substr(1));
            for (std::string w; in >> w && words.size() <= 64;) words.push_back(w);
            if (!words.empty())
                if (const auto engine = engineCommand(session, words.front())) return {engine->ok, engine->text};
            if (!words.empty() && words.front() != "chat" && allowed.contains(words.front())) {
                auto r = playerCommand(session, words);
                return {r.ok, r.text};
            }
        }
        return reply;
    }
    /// "/engineon" and "/engineoff" (12-29): for servers where cars start without their key, and for players who may use the
    /// menu's vehicle tools. The game does it and says why it could not (not the driver, no vehicle).
    std::optional<GameplayReply> engineCommand(const std::string &session, const std::string &name) {
        if (name != "engineon" && name != "engineoff") return std::nullopt;
        if (allowed.contains(name)) return std::nullopt;  // the server's own script has a command of this name
        const auto set = clientOptions.find(session);  // msix.players.set_client_options, for this player alone
        const bool keys = set == clientOptions.end() ? vehicleKeys : boolean(field(set->second, "world"), "vehicle_keys", vehicleKeys);
        if (keys && !menuFor(session).allowed(menupolicy::Feature::vehicle_tools))
            return GameplayReply{false, "not_allowed: a car starts with its key on this server"};
        uiEvent(session, "player.engine", srv::Json::object({{"on", srv::Json(name == "engineon")}}));
        return GameplayReply{true, name == "engineon" ? "engine on" : "engine off"};
    }
    /// A resource command run by a player: `words` = name and arguments; the player's own session
    /// goes first (unless [player_commands] says otherwise). The name must be allowed.
    GameplayReply playerCommand(const std::string &session, const std::vector<std::string> &words) {
        const std::string &name = words.front();
        // The commands behind the F8 menu's server actions (spawncar, heal-self, player-teleport ...): typed, they are
        // refused for a player whose menu policy blocks the feature, as the menu's own requests are.
        if (const auto feature = menupolicy::featureOfCommand(name); feature && !menuFor(session).allowed(*feature)) {
            menuBlocked(session, *feature, name, "server");
            return {false, "menu_disabled: " + menupolicy::refusal(*feature)};
        }
        std::vector<std::string> args;
        if (!noSession.contains(name))
            args.push_back(session);  // the player's own session, never one the client chose
        args.insert(args.end(), words.begin() + 1, words.end());
        auto info = sessions->session(session);
        auto r = resources->execute_command(name, args, scr::CommandInvoker{info ? info->identity : session, false});
        resources->update();
        if (!r) {
            log("command", "\"session\":\"" + jsonEscape(session) + "\",\"command\":\"" + jsonEscape(name) + "\",\"ok\":false");
            return {false, playerMessage(r.error().message())};
        }
        log("command", "\"session\":\"" + jsonEscape(session) + "\",\"command\":\"" + jsonEscape(name) + "\",\"ok\":true");
        const Value &v = r.value();
        return {true, v.is_string() ? v.as_string() : v.to_string()};
    }
    /// The private reply to a '/' line, in the sender's chat.
    void operatorReply(const std::string &session, const std::string &text) {
        uiEvent(session, "online.chat", srv::Json::object({{"from", srv::Json("SixM")}, {"text", srv::Json(ui::clip(text, 900))},
                                                           {"kind", srv::Json("reply")}}), true);
    }
    /// A notice to everyone: the plain notice every client shows, and a server notice in the lobby chat.
    void announceAll(const std::string &text) {
        for (const auto &i : sessions->sessions()) {
            notify(i.session_id, "[server] " + text);
            if (i.state == gp::SessionState::Active && ui.name == "online")
                uiEvent(i.session_id, "online.chat", srv::Json::object({{"from", srv::Json("SERVER")}, {"text", srv::Json(ui::clip(text, 400))},
                                                                         {"kind", srv::Json("notice")}}), true);
        }
    }
    /// operator set / operator remove from the console or the management API.
    srv::CommandResult changeOperator(const srv::Invoker &by, const std::string &who, const std::string &role, std::string source, bool remove) {
        const bool api = by.source == srv::InvocationSource::Api;
        if (api) source = "website";  // a dashboard key manages the website team only
        if (source.empty()) source = remove ? "" : "local";
        if (!source.empty() && source != "local" && source != "website")
            return srv::CommandResult::failure(srv::ErrorCode::InvalidArgument, "source must be local or website");
        std::string target = operators::identityOf(who, this->identity.synthetic);
        std::string name;
        if (target.empty())
            for (const auto &p : operatorHost.players())
                if (p.session == who || p.name == who) {
                    if (!target.empty() && target != p.identity)
                        return srv::CommandResult::failure(srv::ErrorCode::InvalidArgument, "two players are called " + who + ": use the account id");
                    target = p.identity;
                    name = p.name;
                }
        if (target.empty())
            return srv::CommandResult::failure(srv::ErrorCode::InvalidArgument,
                                               "not an account id (sxm_...) or the name of a player on the server: " + who.substr(0, 64));
        if (name.empty())
            for (const auto &p : operatorHost.players())
                if (p.identity == target) name = p.name;
        const auto before = *operatorStore;
        const auto change = remove ? operatorStore->remove(target, source)
                                   : operatorStore->set({target, role, source, name, by.identity, 0});
        if (!change.ok) return srv::CommandResult::failure(srv::ErrorCode::InvalidArgument, change.message);
        if (change.changed) {
            std::string error;
            if (!operatorStore->save(error)) {
                *operatorStore = before;
                return srv::CommandResult::failure(srv::ErrorCode::Internal, error);
            }
            syncOperatorAccess();
            log("operator_changed", "\"by\":\"" + jsonEscape(by.identity) + "\",\"identity\":\"" + jsonEscape(target) + "\",\"role\":\"" +
                                    jsonEscape(remove ? std::string{} : role) + "\",\"source\":\"" + jsonEscape(source) + "\"");
            for (const auto &p : operatorHost.players())
                if (p.identity == target)
                    notify(p.session, remove ? "You are no longer a server operator." : "You are now " + role + " on this server. Type /help in the chat.");
        }
        return srv::CommandResult::success(change.message, srv::Json::object({{"id", srv::Json(operators::shortId(target))},
                                                                               {"changed", srv::Json(change.changed)}}));
    }
    /// The website team from a registration heartbeat becomes the server's "website" operators, the
    /// way the dashboard agent applies it: local and gameplay.toml operators are never changed.
    void applyWebsiteTeam(const std::vector<std::pair<std::string, std::string>> &team) {
        if (!operatorStore || team == appliedTeam)
            return;
        const srv::Invoker by{"registration:website", srv::InvocationSource::Console, {}};
        std::set<std::string> listed;
        bool failed = false;
        for (const auto &[playerId, role] : team) {
            const std::string identity = operators::identityOf(playerId, false);
            if (identity.empty() || !operators::permissionsOf(role))
                continue;
            listed.insert(identity);
            const operators::Operator *current = operatorStore->find(identity);
            if (current && (current->source != "website" || current->role == role))
                continue;  // already right, or set locally (the website never replaces that)
            if (!changeOperator(by, playerId, role, "website", false).ok()) failed = true;
        }
        for (const auto &op : operatorStore->list())
            if (op.source == "website" && !listed.count(op.identity))
                if (!changeOperator(by, operators::shortId(op.identity), {}, "website", true).ok()) failed = true;
        if (!failed)
            appliedTeam = team;
    }
    srv::Json operatorJson() const {
        srv::Json list = srv::Json::array(), commands = srv::Json::array();
        for (const auto &op : operatorStore->list()) {
            srv::Json perms = srv::Json::array();
            const unsigned held = operators::permissionsOf(op.role).value_or(0);
            for (auto p : {operators::view, operators::configure, operators::moderate, operators::team, operators::security})
                if (held & p) perms.push(srv::Json(operators::permissionName(p)));
            list.push(srv::Json::object({{"id", srv::Json(operators::shortId(op.identity))}, {"identity", srv::Json(op.identity)},
                                         {"role", srv::Json(op.role)}, {"source", srv::Json(op.source)}, {"name", srv::Json(op.name)},
                                         {"set_by", srv::Json(op.by)}, {"set_at", srv::Json(op.at)}, {"permissions", std::move(perms)}}));
        }
        for (const auto &c : operators::catalogue())
            commands.push(srv::Json::object({{"name", srv::Json(c.name)}, {"permission", srv::Json(operators::permissionName(c.permission))},
                                             {"usage", srv::Json(c.usage)}}));
        return srv::Json::object({{"operators", std::move(list)}, {"commands", std::move(commands)}});
    }

    ~Impl() {
        // Startup may throw before Gameplay exists, and an exit can skip Gameplay::stop(). Tear down in stop()'s order:
        // the manager calls the session and resource providers while it is destroyed, and resources (their scripts
        // list sessions) must stop before the session coordinator goes. Members otherwise die in reverse declaration
        // order, which freed the coordinator before the resource controller (a fault in
        // SessionCoordinator::sessions at exit, 12 December). Safe after stop(): everything below is then already empty.
        if (directoryThread.joinable() || registrationThread.joinable()) {
            {
                std::lock_guard lock(directoryMutex);
                directoryStop = true;
            }
            directoryWake.notify_all();
            if (directoryThread.joinable()) directoryThread.join();
            if (registrationThread.joinable()) registrationThread.join();
        }
        if (server) server.reset();
        if (resources) {
            resources->set_observer(nullptr);
            resources->stop_all();
            resources->update();
        }
        controller.reset();
        errors.reset();
        players.coordinator = nullptr;
        sessions.reset();
        admission.reset();
    }

    void disconnect(std::string_view connection_id, std::string_view reason) override {
        if (kick)
            kick(std::string(connection_id), std::string(reason));
    }

    /// A text notice for a player (at most 1000 bytes, cut between characters).
    void notify(const std::string &session, std::string text) {
        if (session.empty() || session.starts_with("recovered:"))
            return;
        notices.push_back({session, ui::clip(text, 1000), {}});
    }
    void notifyCharacter(const std::string &character, const std::string &text) {
        if (auto s = sessions->session_of_character(character))
            notify(*s, text);
    }

    /// Events go to the resources, and the ones a player should see become notices.
    void observe(std::string_view event, const Value &p) {
        // Another character, or none: out of the arena first, while their health and place can still be put back.
        if (arenas && (event == "session.character_deactivated" || event == "session.suspended" || event == "session.closed"))
            arenas->gone(text(p, "session", ""), event == "session.character_deactivated");
#ifdef SIXM_GAMEPLAY_CAPABILITIES
        if (capabilities)
            capabilities->observe(event, p);
#endif
        // A lost connection comes back as a session of another number: what scripts decided goes with the player, before a script hears of it.
        if (event == "session.suspended") suspendedAs[text(p, "character_id", "")] = text(p, "session", "");
        if (event == "session.character_activated" || event == "session.character_deactivated") {
            if (const auto before = suspendedAs.extract(text(p, "character_id", "")); before && event == "session.character_activated") {
                loadouts.resumed(before.mapped(), text(p, "session", ""));
                controls.resumed(before.mapped(), text(p, "session", ""));
            }
        }
        resources->emit(event, p);
        if (event == "session.character_deactivated" || event == "session.closed") {
            const std::string session = text(p, "session", "");
            loadouts.ended(session);
            if (controls.forget(session) && event == "session.character_deactivated") uiEvent(session, "player.control", srv::Json::object());
            if (event == "session.closed") loadouts.forget(session);
            if (voiceChannels) voiceChannels->leaveAll(voiceId(session));
        }
        if (event == "gameplay.character.created" && nameLooks) nameLooks->insert(names::look(text(p, "name", "")));
        if (event == "gameplay.character.retired") nameLooks.reset();
        if (event == "session.character_activated") poses.joined(text(p, "session", ""));
        starterWeaponsEvent(event, p);  // 0.2.43: a join (server/starter_weapons.hpp; a respawn: the capability notice hook)
        auto str = [&](std::string_view k) { return text(p, k, ""); };
        // UI events for the pages of the affected players.
        if (event == "gameplay.economy.transaction") {
            std::set<std::string> touched;
            for (const char *side : {"from", "to"}) {
                const Value &o = field(p, side);
                if (text(o, "kind", "") == "character")
                    touched.insert(text(o, "id", ""));
            }
            for (const auto &c : touched)
                if (auto s = sessions->session_of_character(c))
                    uiEvent(*s, "wallet.changed", wallet(c));
        } else if (event == "gameplay.inventory.changed") {
            const Value &o = field(p, "owner");
            if (text(o, "kind", "") == "character")
                if (auto s = sessions->session_of_character(text(o, "id", "")))
                    inventoryEvent(*s, text(o, "id", ""));
        } else if (event == "gameplay.shop.purchased" || event == "gameplay.property.purchased" || event == "gameplay.property.sold") {
            // Shop and property sales move money in their own transaction and report it with these
            // events, not gameplay.economy.transaction: refresh the wallets they touched.
            std::set<std::string> touched{str("character_id")};
            if (event == "gameplay.property.sold" && str("to") != "market")
                touched.insert(str("to"));
            for (const auto &c : touched)
                if (!c.empty())
                    if (auto s = sessions->session_of_character(c))
                        uiEvent(*s, "wallet.changed", wallet(c));
        }
        if (event == "session.character_activated") {
            notify(str("session"), std::string(boolean(p, "resumed", false) ? "resumed " : "playing ") + str("name"));
            // The pages (HUD, inventory) show the newly active character at once.
            if (const auto c = str("character_id"); !c.empty()) {
                uiEvent(str("session"), "wallet.changed", wallet(c));
                inventoryEvent(str("session"), c);
                // [economy] game_wallet: the game reports its wallet (and BuckMe), and with "mirror" shows the character's
                // cash in its own wallet (docs/developers/GAME_WALLET.md). Before wallet.changed's balance is used.
                if (walletReports())
                    uiEvent(str("session"), "player.wallet",
                            srv::Json::object({{"mode", srv::Json(gameWallet == "off" ? std::string("read") : gameWallet)},
                                               {"cap", srv::Json(gameWalletCap)}, {"bank", srv::Json(gameBank == "read")}}));
            }
        }
        else if (event == "session.character_deactivated") {
            releaseAmbient(str("session"));
            withdrawAmbientViewer(str("session"));
            notify(str("session"), "stopped playing (" + str("reason") + ")");
        }
        else if (event == "gameplay.economy.transaction") {
            const auto amount = integer(p, "amount", 0);
            const std::string cur = str("currency");
            const Value &to = field(p, "to"), &from = field(p, "from");
            if (text(to, "kind", "") == "character" && text(from, "kind", "") != "character")
                notifyCharacter(text(to, "id", ""), "received " + money(amount, cur) + " (" + str("kind") + ")");
            else if (text(to, "kind", "") == "character" && text(from, "kind", "") == "character" &&
                     text(to, "id", "") != text(from, "id", "")) {
                notifyCharacter(text(to, "id", ""), "received " + money(amount, cur) + " from another player");
                notifyCharacter(text(from, "id", ""), "sent " + money(amount, cur));
            }
        } else if (event == "gameplay.property.access_changed")
            notifyCharacter(str("character_id"), "access to " + str("property_id") + ": " + str("level"));
    }

    void log(std::string_view kind, const std::string &body) { std::cout << "{\"event\":\"" << kind << "\"," << body << "}\n"; }

    // ---- UI bridge calls (page contract of the UI library's demo_api.json, money in whole dollars) ----
    srv::Json wallet(const std::string &character) {
        std::int64_t cash = 0, bank = 0;
        if (auto a = services->economy()->accounts({"character", character}))
            for (const auto &x : a.value())
                if (x.currency == currency)
                    (x.kind == "bank" ? bank : cash) = x.balance;
        return srv::Json::object({{"cash", srv::Json(cash / 100)}, {"bank", srv::Json(bank / 100)}});
    }
    /// A character's main inventory as the pages see it: the items in slot order, the total weight
    /// and the capacity.
    struct Inventory {
        ui::List items;
        std::int64_t weight = 0, capacity = 0;
    };
    Inventory inventory(const std::string &character) {
        auto main = services->inventory()->container({"character", character}, "main");
        std::vector<srv::Json> items;
        std::int64_t weight = 0;
        std::map<std::string, gp::ItemDefinition> defs;
        if (auto d = services->inventory()->definitions())
            for (auto &x : d.value())
                defs[x.id] = x;
        if (main)
            if (auto list = services->inventory()->items(main.value().id))
                for (const auto &i : list.value()) {
                    const auto &def = defs[i.def_id];
                    weight += def.weight * i.quantity;
                    // The pages' contract (the UI library's demo_api.json) limits an item id to 32
                    // characters, and the UI host refuses longer ones before they reach the server.
                    // Instance ids are longer, so the item's definition id is sent instead; inventory.drop
                    // accepts either (C005: a drop through the real page).
                    // FUTURE CORRECTION (flagged at C005 acceptance): unstackable items of one kind then
                    // share an id, so a page cannot address one particular instance. Fix by agreeing a
                    // page item id with the UI library (a longer limit, or a short per-character handle the
                    // server maps back to the instance), then send the instance itself again.
                    const std::string &pageId = i.id.size() <= 32 ? i.id : i.def_id;
                    // Labels are at most 64 bytes (MSix item definitions; 256 here as a bound); the
                    // category comes from free metadata and is cut to 32 bytes, so every item fits a page.
                    items.push_back(srv::Json::object({{"id", srv::Json(pageId)},
                                                       {"name", srv::Json(ui::clip(def.label.empty() ? i.def_id : def.label, 256))},
                                                       {"category", srv::Json(ui::clip(text(def.metadata, "category", "misc"), 32))},
                                                       {"quantity", srv::Json(i.quantity)},
                                                       {"weight", srv::Json(def.weight)},
                                                       {"usable", srv::Json(boolean(def.metadata, "usable", false))}}));
                }
        return {ui::List(std::move(items)), weight, main ? main.value().max_weight : 0};
    }
    /// One page of the inventory: {items, weight, capacity, total, revision, next_cursor}. The weight and
    /// capacity are always those of the whole inventory.
    std::optional<srv::Json> inventoryPage(const Inventory &inv, std::size_t offset, std::size_t limit, std::size_t budget) {
        srv::Json out = srv::Json::object({{"weight", srv::Json(inv.weight)}, {"capacity", srv::Json(inv.capacity)}});
        if (!ui::page(out, "items", "", inv.items, offset, limit, budget))
            return std::nullopt;
        return out;
    }
    /// inventory.changed carries the first page, so a small inventory needs no further call; when
    /// next_cursor is not null the page asks inventory.list for the rest. It is built once per tick,
    /// when the notices are taken: a resource that changes many items in one call costs one event.
    std::map<std::string, std::string> inventoryChanged; // session -> its character
    void inventoryEvent(const std::string &session, const std::string &character) {
        if (!session.empty() && !character.empty())
            inventoryChanged[session] = character;
    }
    void sendInventoryEvents() {
        for (const auto &[session, character] : inventoryChanged)
            if (auto first = inventoryPage(inventory(character), 0, ui::maxPage, ui::eventBudget("inventory.changed", false)))
                uiEvent(session, "inventory.changed", std::move(*first));
        inventoryChanged.clear();
    }
    /// A reply is sent whole or refused: one that would not fit a record becomes a too_large error
    /// (lists that can grow are paged, so this only guards against unforeseen sizes).
    std::string uiReply(std::int64_t id, srv::Json result) {
        std::string text = ui::replyText(id, std::move(result));
        if (text.size() > maxText) {
            log("ui_reply_too_large", "\"bytes\":" + std::to_string(text.size()));
            return uiError(id, "too_large", "the reply does not fit one UI message");
        }
        return text;
    }
    /// Other active players a character may pay, by name: [{id, name}].
    ui::List payees(const std::string &session) {
        std::vector<std::pair<std::string, std::string>> named;
        for (const auto &s : sessions->sessions())
            if (s.state == gp::SessionState::Active && s.session_id != session)
                if (auto c = services->characters().get(s.character_id))
                    named.emplace_back(c.value().name, s.session_id);
        std::sort(named.begin(), named.end());
        std::vector<srv::Json> out;
        for (auto &[name, sid] : named)
            out.push_back(srv::Json::object({{"id", srv::Json(sid)}, {"name", srv::Json(name)}}));
        return ui::List(std::move(out));
    }
    std::string uiError(std::int64_t id, std::string code, std::string message) {
        return srv::Json::object({{"t", srv::Json("reply")},
                                  {"id", srv::Json(id)},
                                  {"ok", srv::Json(false)},
                                  {"code", srv::Json(std::move(code))},
                                  {"message", srv::Json(std::move(message))}})
            .dump();
    }
    std::string uiFailure(std::int64_t id, const scr::Status &st) {
        return uiError(id, pageCode(gp::reason_of(st)), playerMessage(st.message()));
    }
    /// Pushes a UI event (BRIDGE event JSON) to a session as a notice. An event is sent whole or not at
    /// all: the data of every event the server sends is bounded to fit one record (inventory.changed
    /// carries only the first page). wallet.changed is a state: one still queued for the session is
    /// replaced by the newer one, so a burst of payments sends the latest balance once (inventory.changed
    /// is built once per tick instead, see sendInventoryEvents).
    std::optional<powers::Actor> powerActor(const std::string &session) const {
        if (!ambientPose || !sessions->active_character(session)) return std::nullopt;
        const auto p = ambientPose(session);
        if (!p) return std::nullopt;
        powers::Actor a{p->entity, {}, p->pose.x, p->pose.y, p->pose.z, p->pose.heading, p->speedMps, p->onFoot, std::uint32_t(playerStatus.ping(session, statusNowMs()).value_or(0))};
#ifdef SIXM_GAMEPLAY_CAPABILITIES
        if (capabilities) a.instance = capabilities->instanceOf(session);
#endif
        return a;
    }
    static powers::Target powerTarget(const NpcApi::Body &b) {
        return {b.entity, b.car ? powers::BodyKind::car : powers::BodyKind::person, b.x, b.y, b.z, b.vx, b.vy, b.vz, b.owner ? std::to_string(b.owner) : std::string{}};
    }
    void uiEvent(const std::string &session, const std::string &name, srv::Json data, bool script = false) {
        if (session.empty() || session.starts_with("recovered:"))
            return;
        queueStructuredNotice(session, name, ui::eventText(name, std::move(data), script));
    }
    void sendAmbient(const std::string &viewer, const std::string &host, const srv::Json &items, bool ended = false) {
        auto &s = ambientSource[viewer];
        if (s.host != host) s = {host, ++nextAmbientGeneration, 0};
        uiEvent(viewer, "online.world_ambient", srv::Json::object({
            {"part", srv::Json(items.as_array().empty() ? "0/0" : "1/1")},
            {"host", srv::Json(host)}, {"generation", srv::Json(std::to_string(s.generation))},
            {"sequence", srv::Json(std::to_string(++s.sequence))}, {"ended", srv::Json(ended)}, {"items", items}}));
    }
    void releaseAmbient(const std::string &session) {
        auto host = worldHosts.find(session);
        if (host == worldHosts.end()) return;
        for (auto it = ambientSource.begin(); it != ambientSource.end();) {
            if (it->second.host != session) { ++it; continue; }
            sendAmbient(it->first, session, srv::Json::array(), true);
            it = ambientSource.erase(it);
        }
        worldHosts.erase(host);
    }
    void withdrawAmbientViewer(const std::string &viewer) {
        const auto it = ambientSource.find(viewer);
        if (it == ambientSource.end()) return;
        sendAmbient(viewer, it->second.host, srv::Json::array(), true);
        ambientSource.erase(it);
    }
    void queueStructuredNotice(const std::string &session, const std::string &name, std::string text) {
        if (session.empty() || session.starts_with("recovered:")) return;
        if (text.size() > maxText) {
            log("ui_event_dropped", "\"name\":\"" + name + "\",\"bytes\":" + std::to_string(text.size()));
            return;
        }
        const bool state = name == "wallet.changed" || name == "online.world_ambient";
        if (state)
            for (auto &n : notices)
                if (n.session == session && n.state == name) {
                    n.text = std::move(text);
                    return;
                }
        notices.push_back({session, std::move(text), state ? name : std::string{}});
    }
    /// A character as the pages expect it (the runtime's UI shapes). Its metadata is not sent: it is
    /// the resources' data (permission characters.data, up to 16 KiB), which no page uses and which
    /// would not fit a UI message.
    srv::Json characterJson(const gp::Character &c, const std::string &active) {
        return srv::Json::object({{"character_id", srv::Json(c.id)},
                                  {"account_id", srv::Json(c.account_id)},
                                  {"name", srv::Json(c.name)},
                                  {"appearance", toJson(c.appearance)},
                                  {"retired", srv::Json(c.state == "retired")},
                                  {"selected", srv::Json(c.id == active)}});
    }
    void characterEvent(const std::string &session, const char *what, const std::string &account, const std::string &character) {
        uiEvent(session, std::string("gameplay.character.") + what,
                srv::Json::object({{"v", srv::Json(1)}, {"account_id", srv::Json(account)}, {"character_id", srv::Json(character)}}), true);
    }

    std::string uiCall(const std::string &session, const std::string &raw, std::uint64_t request, bool preparing) {
        auto parsed = srv::Json::parse(raw);
        if (!parsed || !parsed.value().is_object())
            return uiError(0, "invalid_call", "the call must be a JSON object");
        const srv::Json &call = parsed.value();
        const srv::Json *idv = call.find("id");
        const std::int64_t id = idv ? idv->as_int() : 0;
        const srv::Json *mv = call.find("method");
        if (!mv || !mv->is_string())
            return uiError(id, "invalid_call", "method missing");
        const std::string method = mv->as_string();
        static const std::set<std::string> characterSetup{
            "characters.account", "characters.get", "characters.list", "characters.create", "characters.select",
            "characters.retire", "characters.capabilities", "characters.appearance_models",
            "characters.appearance_get", "characters.appearance_save"};
        if (preparing && !characterSetup.contains(method))
            return uiError(id,"loading","join the shared world first");
        // params (app methods) or the first object in args (script functions).
        srv::Json params = srv::Json::object();
        if (const srv::Json *p = call.find("params"); p && p->is_object())
            params = *p;
        else if (const srv::Json *a = call.find("args"); a && a->is_array() && !a->as_array().empty() && a->as_array()[0].is_object())
            params = a->as_array()[0];
        auto param = [&](std::string_view k) -> const srv::Json * { return params.find(k); };
        auto info = sessions->session(session);
        if (!info)
            return uiError(id, "no_session", "log in first");
        // Identity comes from the connection; account_id and character_id from the page are ignored.
        if (method == "characters.account")
            return uiReply(id, srv::Json::object({{"account_id", srv::Json(info->account_id)}, {"display_name", srv::Json(info->display_name)}}));
        if (method == "characters.get") {
            const srv::Json *c = param("character_id");
            auto ch = c && c->is_string() ? services->characters().get(c->as_string()) : scr::Result<gp::Character>(scr::Status{scr::ErrorCode::NotFound, "not-found: no such character"});
            if (!ch || ch.value().account_id != info->account_id)
                return uiError(id, "not_found", "no such character on this account");
            return uiReply(id, characterJson(ch.value(), info->character_id));
        }
        if (method == "characters.retire") {
            const srv::Json *c = param("character_id");
            if (!c || !c->is_string())
                return uiError(id, "invalid_params", "character_id is required");
            if (auto st = services->characters().retire(info->account_id, c->as_string()); !st)
                return uiFailure(id, st);
            characterEvent(session, "retired", info->account_id, c->as_string());
            return uiReply(id, srv::Json::object({{"retired", srv::Json(true)}}));
        }
#ifdef SIXM_GAMEPLAY_APPEARANCE
        if (method == "characters.appearance_models") {
            const auto &catalogue = capabilities->appearance().catalogue();
            if (!catalogue) return uiError(id, "unsupported", "no appearance catalogue configured");
            const auto models = toJson(catalogue->describe_models());
            const ui::List list(models.as_array());
            const auto from = ui::start(param("cursor"), param("limit"), list);
            if (!from.code.empty()) return uiError(id, from.code, from.message);
            auto out = srv::Json::object({{"catalogue", srv::Json(catalogue->etag())}, {"runtime", srv::Json(catalogue->runtime())}});
            if (!ui::page(out, "models", "", list, from.offset, from.limit, ui::replyBudget(id)))
                return uiError(id, "too_large", "a model description exceeds the page budget");
            return uiReply(id, std::move(out));
        }
#endif
        if (method == "characters.capabilities")
            return uiReply(id, toJson(services->characters().capabilities().to_value()));
        if (method == "characters.list") {
            auto list = services->characters().list(info->account_id);
            if (!list)
                return uiFailure(id, list.error());
            std::vector<srv::Json> all;
            for (const auto &c : list.value())
                all.push_back(characterJson(c, info->character_id));
            const ui::List characters(std::move(all));
            const ui::Start from = ui::start(param("cursor"), param("limit"), characters);
            if (!from.code.empty())
                return uiError(id, from.code, from.message);
            srv::Json out = srv::Json::object({{"account_id", srv::Json(info->account_id)},
                                               {"max_characters", srv::Json(static_cast<std::int64_t>(services->characters().config().max_characters_per_account))}});
            if (!ui::page(out, "characters", "", characters, from.offset, from.limit, ui::replyBudget(id)))
                return uiError(id, "too_large", "a character does not fit one UI message");
            return uiReply(id, std::move(out));
        }
        if (method == "characters.create") {
            const srv::Json *name = param("name"), *app = param("appearance");
            if (!name || !name->is_string() || !app || !app->is_object())
                return uiError(id, "invalid_params", "name and appearance are required");
            if (const auto why = nameProblem(name->as_string()); !why.code.empty()) return uiError(id, why.code, why.text);
            auto snap = sessions->create_character(session, name->as_string(), toValue(*app));
            if (!snap)
                return uiFailure(id, snap.error());
            characterEvent(session, "created", info->account_id, snap.value().character.id);
            return uiReply(id, characterJson(snap.value().character, snap.value().character.id));
        }
        if (method == "characters.select") {
            const srv::Json *c = param("character_id");
            if (!c || !c->is_string())
                return uiError(id, "invalid_params", "character_id is required");
            auto snap = sessions->select_character(session, c->as_string());
            if (!snap)
                return uiFailure(id, snap.error());
            characterEvent(session, "selected", info->account_id, snap.value().character.id);
            return uiReply(id, characterJson(snap.value().character, snap.value().character.id));
        }
        // The F8 menu's policy (gameplay.toml [menu], msix.menu.set_policy): what it blocks for this player is refused
        // here, whoever asks (the menu, a page, a modified game), before any resource serves it.
        if (const auto feature = menupolicy::featureOfMethod(method); feature && !menuFor(session).allowed(*feature)) {
            menuBlocked(session, *feature, method, "server");
            return uiError(id, "menu_disabled", menupolicy::refusal(*feature));
        }
        // The menu's report of a blocked row or hotkey the player pressed ({feature}): only for resources to hear of it.
        if (method == "sixm.menu.blocked") {
            const srv::Json *f = param("feature");
            const auto feature = f && f->is_string() ? menupolicy::featureOf(f->as_string()) : std::nullopt;
            if (!feature) return uiError(id, "invalid_params", "feature is required");
            if (!menuFor(session).allowed(*feature)) menuBlocked(session, *feature, "", "menu");
            return uiReply(id, srv::Json::object({{"feature", srv::Json(std::string(menupolicy::nameOf(*feature)))}}));
        }
        // 0.2.46: the player pressed the key of a prompt a resource shows them ({n, option, label}; server/interact.hpp).
        // One that no longer holds is not taken, without a word: the prompt on their screen changes by itself.
        if (method == "sixm.interact.use") {
            const srv::Json *n = param("n"), *option = param("option"), *label = param("label");
            if (!n || !n->is_int() || n->as_int() < 1 || n->as_int() > 0xFFFFFFFFll || !option || !option->is_string() || !label ||
                !label->is_string())
                return uiError(id, "invalid_params", "n, option and label are required");
            const auto used = interact->use(session, std::uint32_t(n->as_int()), option->as_string(), label->as_string(), statusNowMs());
            if (!used.ok) log("interact_not_taken", "\"session\":\"" + jsonEscape(session) + "\",\"why\":\"" + used.why + "\"");
            return uiReply(id, srv::Json::object({{"taken", srv::Json(used.ok)}}));
        }
        // 0.2.46: which keys open the server's pages on this PC ({pages: {city: "F4"}}), for msix.interact.page_key.
        if (method == "sixm.interact.keys") {
            const srv::Json *pages = param("pages");
            if (!pages || !pages->is_object() || pages->as_object().size() > 64) return uiError(id, "invalid_params", "pages is required");
            std::map<std::string, std::string> keys;
            for (const auto &[page, key] : pages->as_object()) {
                const bool plain = key.is_string() && !key.as_string().empty() && key.as_string().size() <= 12 &&
                                   std::all_of(key.as_string().begin(), key.as_string().end(), [](unsigned char c) { return std::isalnum(c) || c == ' '; });
                if (!plain || page.empty() || page.size() > 64) return uiError(id, "invalid_params", "a page's key is a short name");
                keys.emplace(page, key.as_string());
            }
            interact->keys(session, std::move(keys));
            return uiReply(id, srv::Json::object({}));
        }
        // PvP protection (0.2.43, F8 > Online > PvP Protection; server/combat.cpp): {enabled: bool}. The menu policy's
        // "pvp_protection" feature was checked above.
        if (method == "online.freeroam.pvp_protection") {
            const srv::Json *on = param("enabled");
            if (!on || !on->is_bool()) return uiError(id, "invalid_params", "enabled is required");
#ifdef SIXM_GAMEPLAY_CAPABILITIES
            if (!capabilities) return uiError(id, "unsupported", "This server has no combat");
            const auto r = capabilities->pvpProtection(session, on->as_bool());
            if (!r.ok) return uiError(id, "refused", r.text);
            return uiReply(id, srv::Json::object({{"text", srv::Json(r.text)},
                                                  {"enabled", srv::Json(capabilities->pvpProtected(session))}}));
#else
            return uiError(id, "unsupported", "This server has no combat");
#endif
        }
        // SixM Online interaction menu. online.session is answered here; the others run the online
        // resources' player commands with the connection's own session (a page cannot name another).
        const auto serverSummary = [&] {
            return srv::Json::object({{"server", srv::Json(listed.name)},
                                      {"players", srv::Json(static_cast<std::int64_t>(playing.load()))},
                                      {"capacity", srv::Json(static_cast<std::int64_t>(listed.capacity))},
                                      {"profile", srv::Json(ui.name)}, {"realm", srv::Json(onlineRealm)}});
        };
        if (method == "online.session") return uiReply(id, serverSummary());
        static const std::map<std::string, std::string> commandOf{
            {"online.profile", "online-profile"}, {"online.activities.list", "activities"},
            {"online.activities.join", "activity-join"}, {"online.activities.leave", "activity-leave"},
            // SixM Online races (online.races): back to the racer's last checkpoint; F8 > Online > Races (0.2.43: the
            // list, Join / Leave, a GPS waypoint to a start; join is also the start area's E prompt).
            {"online.races.respawn", "race"}, {"online.races.list", "race"}, {"online.races.join", "race"},
            {"online.races.leave", "race"}, {"online.races.route", "race"},
            // SixM Online co-op missions (online.missions): the F8 Missions page (list, start or join, ready).
            {"online.missions.list", "mission"}, {"online.missions.start", "mission"}, {"online.missions.ready", "mission"},
            // SixM Online sessions (online.sessions): public, solo, invite-only on this server.
            {"online.sessions.current", "online-session"}, {"online.sessions.get", "online-session"}, {"online.sessions.public", "session-public"},
            {"online.sessions.solo", "session-solo"}, {"online.sessions.invite_only", "session-invite-only"},
            {"online.sessions.invite", "session-invite"}, {"online.sessions.accept", "session-accept"},
            // SixM Online homes (online.homes).
            {"online.home.get", "home"}, {"online.home.move", "home-move"}, {"online.home.spawn", "home-spawn"},
            {"online.home.route", "home-route"},
            // SixM Online freeroam (vehicles.freeroam and online.freeroam): the caller and their own car only.
            {"online.freeroam.spawn", "spawncar"}, {"online.freeroam.delete", "dv"}, {"online.freeroam.repair", "repair-car"},
            {"online.freeroam.flight", "spawnflight"},
            {"online.freeroam.lock", "lock-car"}, {"online.freeroam.unlock", "unlock-car"}, {"online.freeroam.getout", "getout"},
            {"online.freeroam.heal", "heal-self"},
            // SixM Online lobby chat and player list (online.chat).
            {"online.chat.send", "chat"}, {"online.players", "players"},
            // The Z player list: name, ping and voice state of everyone on the server (online.chat).
            {"online.players.list", "player-list"},
            // Player actions (online.chat, F8 > Online > Players > a player): the server's own positions, at any distance.
            // waypoint without a player: the nearest other player. locate: positions only (one player, or everyone in
            // your session: the feed for far-player map blips).
            {"online.players.locate", "player-locate"}, {"online.players.waypoint", "player-waypoint"},
            {"online.players.teleport", "player-teleport"}, {"online.players.spectate", "player-spectate"},
            {"online.players.spectate_stop", "player-spectate-stop"},
            // Block Teleports (online.chat): {player, blocked}: they can't teleport to or spectate you.
            {"online.players.block", "player-block"}};
        // Lobby chat lines starting with '/' are commands (server/operators.hpp): never broadcast.
        if (method == "online.chat.send")
            if (const srv::Json *t = param("text"); t && t->is_string() && t->as_string().starts_with("/") && t->as_string().size() <= 240) {
                const auto r = operatorCommand(session, t->as_string());
                if (!r.ok) return uiError(id, "refused", r.text);
                operatorReply(session, r.text);
                return uiReply(id, srv::Json::object({{"result", srv::Json(ui::clip(r.text, 900))}, {"command", srv::Json(true)}}));
            }
        if (commandOf.contains(method)) {
            std::vector<std::string> args{session};
            if (method == "online.sessions.current") args.push_back("summary");
            if (method == "online.races.respawn") args.push_back("respawn");
            if (method == "online.races.list") args.push_back("ui-list");
            if (method == "online.races.join") args.push_back("ui-join");
            if (method == "online.races.leave") args.push_back("ui-leave");
            if (method == "online.races.route") args.push_back("ui-route");
            if (method == "online.missions.list") args.push_back("ui-list");
            if (method == "online.missions.start") args.push_back("ui-start");
            if (method == "online.missions.ready") args.push_back("ui-ready");
            // One string parameter for the methods that take one; never the caller's own session.
            const char *needs = method == "online.chat.send" ? "text" : method == "online.freeroam.spawn" ? "model" : method == "online.activities.join" ? "instance_id" : method == "online.sessions.invite" ? "session"
                              : method == "online.sessions.accept" ? "host" : method == "online.home.move" ? "home_id"
                              : method == "online.missions.start" ? "mission_id"
                              : method == "online.races.join" || method == "online.races.route" ? "race_id"
                              : method.starts_with("online.players.") && method != "online.players.list" &&
                                        method != "online.players.spectate_stop" ? "player" : nullptr;
            if (method == "online.players.block") {  // {player, blocked: bool}
                const srv::Json *on = param("blocked");
                if (!on || !on->is_bool()) return uiError(id, "invalid_params", "blocked is required");
            }
            if (method == "online.home.spawn") {  // {enabled: bool}
                const srv::Json *on = param("enabled");
                if (!on || !on->is_bool()) return uiError(id, "invalid_params", "enabled is required");
                args.push_back(on->as_bool() ? "on" : "off");
            }
            if (needs) {
                const srv::Json *v = param(needs);
                // none: the newest invitation; the nearest player (waypoint); everyone in your session (locate)
                const bool optional = method == "online.sessions.accept" || method == "online.players.waypoint" ||
                                      method == "online.players.locate";
                if (optional && !v) {
                } else if (!v || !v->is_string() || v->as_string().empty()) {
                    return uiError(id, "invalid_params", std::string(needs) + " is required");
                } else if (v->as_string().size() > (method == "online.chat.send" ? 480u : 64u)) {
                    // 480 bytes: 120 characters of any language (Japanese is 3 bytes a character, Russian 2)
                    return uiError(id, "invalid_params", std::string(needs) + " is too long (at most " +
                                                             (method == "online.chat.send" ? "480" : "64") + " bytes)");
                } else {
                    args.push_back(v->as_string());
                }
            }
            if (method == "online.players.block") args.push_back(param("blocked")->as_bool() ? "on" : "off");
            auto r = resources->execute_command(commandOf.at(method), args, scr::CommandInvoker{info->display_name, false});
            if (!r) {
                const std::string msg = playerMessage(r.error().message());
                if (msg.starts_with("unknown command")) return uiError(id, "unsupported", "SixM Online is not running on this server");
                const auto colon = msg.find(':');
                return uiError(id, pageCode(colon == std::string::npos ? "" : msg.substr(0, colon)), msg);
            }
            srv::Json out = toJson(r.value());
            if (method == "online.sessions.current") {
                const auto *mode = out.find("mode"), *count = out.find("players");
                if (!mode || !mode->is_string() || !count || !count->is_int() || count->as_int() < 1)
                    return uiError(id, "unsupported", "the session resource cannot report room occupancy");
                auto snapshot = serverSummary();
                snapshot.set("room", srv::Json::object({{"mode", *mode}, {"players", *count}}));
                return uiReply(id, std::move(snapshot));
            }
            if (method == "online.players.list") {
                const auto *rows = out.find("players");
                if (!out.is_object() || !rows || !rows->is_array())
                    return uiError(id, "unsupported", "the chat resource cannot list players");
                auto list = serverSummary();
                list.set("players", *rows);
                return uiReply(id, std::move(list));
            }
            if (!out.is_object()) out = srv::Json::object({{"result", std::move(out)}});
            return uiReply(id, std::move(out));
        }
        // Methods served by resources (msix.ui.register_method). Their names never overlap the
        // built-in ones above and below (ResourceApi::reserved); the page's "resource" is advisory.
        if (resourceApi) {
            const srv::Json *uiv = call.find("resource");
            std::string characterName;
            if (!info->character_id.empty())
                if (auto c = services->characters().get(info->character_id))
                    characterName = c.value().name;
            if (auto reply = resourceApi->call(method, params, id, {session, info->account_id, info->character_id, characterName, info->display_name},
                                               uiv && uiv->is_string() ? uiv->as_string() : std::string{}))
                return *reply;
        }
        // Everything below acts as the session's active character.
        auto character = sessions->active_character(session);
        if (!character)
            return uiFailure(id, character.error());
        const std::string me = character.value();
        const gp::Actor actor{"player:" + info->identity};
        const std::string key = "ui:" + boot + ":" + session + ":" + std::to_string(request);
        auto amount = [&]() -> std::int64_t {
            const srv::Json *a = param("amount");
            return a && a->is_int() ? a->as_int() : 0;
        };
#ifdef SIXM_GAMEPLAY_APPEARANCE
        if (method == "characters.appearance_get" || method == "characters.appearance_save") {
            auto &service = capabilities->appearance();
            const auto &catalogue = service.catalogue();
            if (!catalogue) return uiError(id, "unsupported", "no appearance catalogue configured");
            auto record = service.get(me);
            if (!record) return uiFailure(id, record.error());
            if (method == "characters.appearance_save") {
                const auto *app = param("appearance"), *etag = param("catalogue"), *revision = param("revision");
                const auto *schema = app ? app->find("schema") : nullptr;
                if (!app || !app->is_object() || !schema || !schema->is_int() || schema->as_int() != 2 ||
                    !revision || !revision->is_int() || revision->as_int() < 0 || !etag || !etag->is_string())
                    return uiError(id, "invalid_params", "schema 2 appearance, catalogue and revision are required");
                const auto* expected = param("expected_character_id");
                if (!expected || !expected->is_string() || expected->as_string()!=me)
                    return uiError(id, "stale", "the active character changed");
                if (etag->as_string() != catalogue->etag()) return uiError(id, "stale", "the catalogue changed");
                record = service.set(me, toValue(*app), revision->as_int());
                if (!record) return uiFailure(id, record.error());
            }
            const auto &r = record.value();
            auto result=srv::Json::object({{"character_id", srv::Json(me)}, {"revision", srv::Json(r.revision)},
                {"catalogue", srv::Json(catalogue->etag())}, {"appearance", toJson(r.appearance)}});
            const auto observed=capabilities->reportedModel(session);
            if (!observed.empty()) result.set("runtime_model",srv::Json(observed));
            return uiReply(id,std::move(result));
        }
#endif
        if (method == "characters.set_appearance") {
            const srv::Json *app = param("appearance");
            if (!app || !app->is_object())
                return uiError(id, "invalid_params", "appearance is required");
#ifdef SIXM_GAMEPLAY_APPEARANCE
            if (const auto *schema = app->find("schema"); schema && schema->is_int() && schema->as_int() == 2)
                return uiError(id, "invalid_params", "use characters.appearance_save and the current revision");
            auto current = capabilities->appearance().get(me);
            if (!current) return uiFailure(id, current.error());
            if (current.value().schema == 2)
                return uiError(id, "invalid_params", "a schema 2 character requires a revisioned save");
#endif
            if (auto st = services->characters().set_appearance(me, toValue(*app)); !st)
                return uiFailure(id, st);
            characterEvent(session, "appearance_changed", info->account_id, me);
            return uiReply(id, srv::Json::object({{"character_id", srv::Json(me)}, {"appearance", *app}}));
        }
        if (method == "wallet.get")
            return uiReply(id, wallet(me));
        if (method == "hud.snapshot") {
            // C016: health and armour come from the same authority as player.vitals (the vitals
            // service), with maxima and the character they belong to. Wallet fields stay for
            // existing pages; the freeroam HUD does not show them.
            auto w = wallet(me);
            srv::Json out = srv::Json::object({{"character_id", srv::Json(me)}, {"cash", *w.find("cash")}, {"bank", *w.find("bank")},
                                               {"job", srv::Json("")}});
#ifdef SIXM_GAMEPLAY_CAPABILITIES
            if (capabilities) {
                auto v = capabilities->vitals().get(me);
                if (!v) return uiFailure(id, v.error());
                const auto &x = v.value();
                out.set("health", srv::Json(x.health));
                out.set("max_health", srv::Json(x.max_health));
                out.set("armor", srv::Json(x.armor));
                out.set("max_armor", srv::Json(x.max_armor));
                out.set("state", srv::Json(x.state));
                out.set("source", srv::Json("vitals"));
                return uiReply(id, std::move(out));
            }
#endif
            auto attributes = services->characters().attributes(me);
            if (!attributes) return uiFailure(id, attributes.error());
            out.set("health", srv::Json(integer(attributes.value(), "health", 100)));
            out.set("armor", srv::Json(integer(attributes.value(), "armor", 0)));
            out.set("source", srv::Json("attributes"));
            return uiReply(id, std::move(out));
        }
        if (method == "bank.summary") {
            // The last 10 transactions (details cut to 100 bytes) and the first page of payees; the page
            // asks bank.payees for more when payees_next_cursor is not null.
            auto w = wallet(me);
            srv::JsonArray tx;
            if (auto acc = services->economy()->account({"character", me}, currency, "bank"); acc && !acc.value().id.empty())
                if (auto lines = services->economy()->ledger(acc.value().id, 10))
                    for (const auto &l : lines.value())
                        tx.push_back(srv::Json::object({{"id", srv::Json(l.transaction_id)},
                                                        {"kind", srv::Json(ui::clip(l.kind, 32))},
                                                        {"amount", srv::Json(l.delta / 100)},
                                                        {"detail", srv::Json(ui::clip(l.reason, 100))}}));
            srv::Json out = srv::Json::object({{"cash", *w.find("cash")}, {"bank", *w.find("bank")}, {"transactions", srv::Json(std::move(tx))}});
            if (!ui::page(out, "payees", "payees_", payees(session), 0, ui::maxPage, ui::replyBudget(id)))
                return uiError(id, "too_large", "the bank summary does not fit one UI message");
            return uiReply(id, std::move(out));
        }
        if (method == "bank.payees") {
            const ui::List all = payees(session);
            const ui::Start from = ui::start(param("cursor"), param("limit"), all);
            if (!from.code.empty())
                return uiError(id, from.code, from.message);
            srv::Json out = srv::Json::object();
            if (!ui::page(out, "payees", "", all, from.offset, from.limit, ui::replyBudget(id)))
                return uiError(id, "too_large", "a payee does not fit one UI message");
            return uiReply(id, std::move(out));
        }
        if (method == "bank.deposit" || method == "bank.withdraw") {
            const auto a = amount();
            if (a <= 0)
                return uiError(id, "invalid_params", "amount must be a positive whole number");
            auto r = services->economy()->move_between_kinds(actor, {"character", me}, currency, method == "bank.deposit" ? "cash" : "bank", a * 100, key);
            if (!r)
                return uiFailure(id, r.error());
            return uiReply(id, wallet(me));
        }
        if (method == "bank.transfer") {
            const auto a = amount();
            const srv::Json *to = param("to");
            if (a <= 0 || !to)
                return uiError(id, "invalid_params", "to and a positive amount are required");
            const std::string target = to->is_string() ? to->as_string() : std::to_string(to->as_int());
            auto other = sessions->active_character(target);
            if (target == session || !other)
                return uiError(id, "unknown_payee", "that player is not available");
            const srv::Json *ref = param("reference");
            const std::string reason = ref && ref->is_string() && !ref->as_string().empty() ? ref->as_string().substr(0, 100) : "transfer";
            auto r = services->economy()->transfer_from_character(actor, me, "bank", {"character", other.value()}, "bank", currency, a * 100, reason, key);
            if (!r)
                return uiFailure(id, r.error());
            return uiReply(id, wallet(me));
        }
        if (method == "inventory.list") {
            // Pages: {cursor, limit}, both optional; without a cursor, the first page.
            const Inventory inv = inventory(me);
            const ui::Start from = ui::start(param("cursor"), param("limit"), inv.items);
            if (!from.code.empty())
                return uiError(id, from.code, from.message);
            auto page = inventoryPage(inv, from.offset, from.limit, ui::replyBudget(id));
            if (!page)
                return uiError(id, "too_large", "an item does not fit one UI message");
            return uiReply(id, std::move(*page));
        }
        if (method == "inventory.drop") {
            const srv::Json *item = param("item"), *q = param("quantity");
            if (!item || !item->is_string())
                return uiError(id, "invalid_params", "item is required");
            const std::int64_t qty = q && q->is_int() ? q->as_int() : 1;
            // Only items in the character's own main inventory can be dropped.
            auto main = services->inventory()->container({"character", me}, "main");
            if (!main)
                return uiFailure(id, main.error());
            bool found = false;
            if (auto list = services->inventory()->items(main.value().id))
                for (const auto &i : list.value())
                    if (i.id == item->as_string() || i.def_id == item->as_string()) {
                        found = true;
                        if (auto st = services->inventory()->remove(actor, i.id, std::min(qty, i.quantity)); !st)
                            return uiFailure(id, st);
                        break;
                    }
            if (!found)
                return uiError(id, "not_found", "no such item");
            // The first page of the inventory after the drop, as inventory.list returns it.
            auto page = inventoryPage(inventory(me), 0, ui::maxPage, ui::replyBudget(id));
            if (!page)
                return uiError(id, "too_large", "an item does not fit one UI message");
            return uiReply(id, std::move(*page));
        }
        if (method == "jobs.list")
            return uiReply(id, srv::Json(srv::JsonArray{}));
        return uiError(id, "unknown_method", method + " is not available on this server");
    }
};

Gameplay::Gameplay(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Gameplay::~Gameplay() {
    if (impl_)
        shutdown();
}

// Server sounds (server/stream_sounds.hpp, docs/developers/STREAM_CONTENT.md): msix.sound.play / move / stop, permission
// sixm.sound. A resource plays only its own stream sounds; the notices go only to clients that negotiated
// streamSoundCapability (server/main.cpp).
void Gameplay::registerSoundApi(Impl &m) {
    Impl *self = &m;
    constexpr auto invalid = scr::ErrorCode::InvalidArgument;
    const auto position = [](const Value &at, float &x, float &y, float &z) {
        auto coord = [](const Value &v, float &out) {
            if (!v.is_number()) return false;
            const double d = v.as_number();
            if (!std::isfinite(d) || std::fabs(d) > 100000) return false;
            out = static_cast<float>(d);
            return true;
        };
        if (at.is_array() && at.as_array().size() == 3)
            return coord(at.as_array()[0], x) && coord(at.as_array()[1], y) && coord(at.as_array()[2], z);
        return at.is_map() && coord(field(at, "x"), x) && coord(field(at, "y"), y) && coord(field(at, "z"), z);
    };
    auto play = m.resources->register_function(
        "sound.play", "sixm.sound",
        [self, position](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            if (args.size() != 1 || !args.front().is_map())
                return scr::Status{invalid, "sound.play expects {name = sound, to = session | {sessions} | \"all\" | \"near\", at = {x, y, z}, "
                                            "range = metres, volume = 0..1, loop = bool}"};
            const Value &a = args.front();
            if (!self->stream.config().enabled)
                return scr::Status{scr::ErrorCode::NotFound, "unavailable: server content is off (gameplay.toml [stream] enabled)"};
            const std::string resource(call.resource);
            sixm::stream::SoundPlay p;
            p.resource = resource;
            p.name = text(a, "name", "");
            const auto *entry = self->stream.sound(resource, p.name);
            if (!entry)
                return scr::Status{scr::ErrorCode::NotFound, "not-found: " + resource + " sends no sound \"" + p.name.substr(0, 80) +
                                                                 "\" (a .opus file in its stream folder, named by its path without .opus)"};
            p.hash = entry->hash;
            const Value &at = field(a, "at");
            if (!at.is_nil()) {
                if (!position(at, p.x, p.y, p.z)) return scr::Status{invalid, "invalid: at is {x = .., y = .., z = ..}"};
                p.positional = true;
            }
            const Value &range = field(a, "range"), &volume = field(a, "volume"), &loop = field(a, "loop");
            if (!range.is_nil() && (!range.is_number() || range.as_number() < 1 || range.as_number() > 200))
                return scr::Status{invalid, "invalid: range is 1 to 200 metres"};
            if (!volume.is_nil() && (!volume.is_number() || volume.as_number() < 0 || volume.as_number() > 1))
                return scr::Status{invalid, "invalid: volume is 0 to 1"};
            if (!loop.is_nil() && !loop.is_bool()) return scr::Status{invalid, "invalid: loop is true or false"};
            if (range.is_number()) p.range = static_cast<float>(range.as_number());
            if (volume.is_number()) p.volume = static_cast<float>(volume.as_number());
            p.loop = loop.as_bool(false);
            // Who hears it.
            std::vector<std::string> to;
            const Value &target = field(a, "to");
            const auto active = [self](const std::string &s) {
                const auto info = self->sessions->session(s);
                return info && info->state == gp::SessionState::Active;
            };
            if (target.is_string() && (target.as_string() == "all" || target.as_string() == "near")) {
                const bool near = target.as_string() == "near";
                if (near && !p.positional) return scr::Status{invalid, "invalid: to = \"near\" needs at"};
                for (const auto &s : self->sessions->sessions()) {
                    if (s.state != gp::SessionState::Active) continue;
                    if (near) {
                        const auto pose = self->ambientPose ? self->ambientPose(s.session_id) : std::nullopt;
                        if (!pose) continue;
                        const float dx = pose->pose.x - p.x, dy = pose->pose.y - p.y, dz = pose->pose.z - p.z;
                        if (std::sqrt(dx * dx + dy * dy + dz * dz) > p.range + 25) continue;
                    }
                    to.push_back(s.session_id);
                }
            } else if (target.is_string() && !target.as_string().empty()) {
                if (!active(target.as_string())) return scr::Status{scr::ErrorCode::NotFound, "not-found: no active session " + target.as_string().substr(0, 64)};
                to.push_back(target.as_string());
            } else if (target.is_array() && target.as_array().size() <= 256) {
                for (const auto &v : target.as_array())
                    if (v.is_string() && active(v.as_string()) && std::find(to.begin(), to.end(), v.as_string()) == to.end())
                        to.push_back(v.as_string());
            } else {
                return scr::Status{invalid, "invalid: to is a session, a list of sessions, \"all\" or \"near\""};
            }
            const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
            if (!self->soundBudget.take(resource, now))
                return scr::Status{scr::ErrorCode::LimitExceeded, "busy: at most 10 sounds every 5 seconds per resource"};
            p.id = ++self->nextSoundId;
            const auto text = sixm::stream::soundPlayText(p);
            for (const auto &s : to) self->soundNotices.emplace_back(s, text);
            self->soundsPlaying.started(p.id, resource, to, p.loop);
            return Value(std::int64_t(p.id));
        },
        "Plays one of this resource's stream sounds for players; returns its id");
    if (!play) throw std::runtime_error("sound.play: " + play.message());
    auto move = m.resources->register_function(
        "sound.move", "sixm.sound",
        [self, position](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            if (args.size() != 1 || !args.front().is_map()) return scr::Status{invalid, "sound.move expects {id = id, at = {x, y, z}}"};
            const auto id = static_cast<std::uint64_t>(field(args.front(), "id").as_int(0));
            float x = 0, y = 0, z = 0;
            if (!position(field(args.front(), "at"), x, y, z)) return scr::Status{invalid, "invalid: at is {x = .., y = .., z = ..}"};
            const auto *to = self->soundsPlaying.sessions(id, std::string(call.resource));
            if (!to) return Value(false);
            const auto text = sixm::stream::soundMoveText(id, x, y, z);
            for (const auto &s : *to) self->soundNotices.emplace_back(s, text);
            return Value(true);
        },
        "Moves a playing sound of this resource");
    if (!move) throw std::runtime_error("sound.move: " + move.message());
    auto stop = m.resources->register_function(
        "sound.stop", "sixm.sound",
        [self](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            if (args.size() != 1 || !args.front().is_map()) return scr::Status{invalid, "sound.stop expects {id = id}"};
            const auto id = static_cast<std::uint64_t>(field(args.front(), "id").as_int(0));
            const auto *to = self->soundsPlaying.sessions(id, std::string(call.resource));
            if (!to) return Value(false);
            const auto text = sixm::stream::soundStopText(id);
            for (const auto &s : *to) self->soundNotices.emplace_back(s, text);
            self->soundsPlaying.stopped(id);
            return Value(true);
        },
        "Stops a sound of this resource for everyone who hears it");
    if (!stop) throw std::runtime_error("sound.stop: " + stop.message());
}

std::unique_ptr<Gameplay> Gameplay::open(const fs::path &data, Kick kick, bool console, LookupPose lookup, LookupVisible visible) {
    (void)gp::verify_dll_abi();
    (void)scr::verify_dll_abi();
    (void)srv::verify_dll_abi();
    auto m = std::make_unique<Impl>();
    m->kick = std::move(kick);
    const fs::path dir = fs::absolute(data);
    m->dataDir = dir;
    auto cfgValue = scr::parse_toml(readFile(dir / "gameplay.toml"), "gameplay.toml");
    if (!cfgValue)
        throw std::runtime_error("gameplay.toml: " + cfgValue.error().message());
    std::cout << "{\"event\":\"gameplay_config\",\"file\":\"" << jsonEscape((dir / "gameplay.toml").string()) << "\",\"menu\":"
              << (field(cfgValue.value(), "menu").is_map() ? "true" : "false") << "}\n";
    // Server modes (server/modes.hpp): the mode's layers under gameplay.toml. No mode: gameplay.toml alone.
    std::string modeFrom;
    const std::string modeName = modes::requested(cfgValue.value(), &modeFrom);
    modes::Mode mode;
    const Value effectiveCfg = modeName.empty() ? cfgValue.value() : modes::apply(dir, modeName, cfgValue.value(), mode);
    const Value &cfg = effectiveCfg;
    if (modeName.empty())
        if (const auto [section, name] = modes::misplaced(dir, cfg); !name.empty())
            std::cout << "{\"event\":\"mode_warning\",\"message\":\""
                      << jsonEscape("No mode is on: mode = \"" + name + "\" stands under [" + section + "]" +
                                    (section == "listing" ? ", which is only the word the server list shows" : "") + ". To run the " + name +
                                    " mode, write mode = \"" + name + "\" at the very top of gameplay.toml, above the first [section].")
                      << "\"}\n";
    if (!modeName.empty()) {
        if (mode.communityDefaults)
            std::cout << R"({"event":"mode_defaults","message":"Using Roleplay lists in place of stock community commands or UI."})" << '\n';
        if (!mode.ownCommands.empty()) {
            std::string names;
            for (std::size_t i = 0; i < mode.ownCommands.size() && i < 20; ++i) names += (i ? ", \"" : "\"") + mode.ownCommands[i] + "\"";
            std::cout << "{\"event\":\"mode_warning\",\"message\":\""
                      << jsonEscape("Your allowed list in [player_commands] is the SixM Online one with commands of your own, and it stays as it is: "
                                    "Roleplay's own commands (me, pay, jobs) are off. To have them, delete allowed and no_session there and write \"allowed+\" = [" +
                                    names + "]")
                      << "\"}\n";
        }
        if (!mode.missingCommands.empty() && mode.ownCommands.empty()) {
            std::string names;
            for (std::size_t i = 0; i < mode.missingCommands.size() && i < 20; ++i) names += (i ? ", \"" : "\"") + mode.missingCommands[i] + "\"";
            std::cout << "{\"event\":\"mode_warning\",\"message\":\""
                      << jsonEscape("Players cannot use these commands of the " + modeName + " mode: " + names +
                                    ". The allowed list in your gameplay.toml's [player_commands] replaces the mode's. To have them, add them "
                                    "to it, or write \"allowed+\" = [...] with only your own commands instead.")
                      << "\"}\n";
        }
        if (!mode.untouched.empty()) {
            std::string names;
            for (std::size_t i = 0; i < mode.untouched.size() && i < 40; ++i) names += (i ? ", " : "") + mode.untouched[i];
            std::cout << "{\"event\":\"mode_defaults\",\"message\":\""
                      << jsonEscape("Your gameplay.toml still has SixM's own values here, so the " + modeName + " mode's are used: " + names + ".") << "\"}\n";
        }
        if (!mode.addedCommands.empty()) {
            std::string names;
            for (std::size_t i = 0; i < mode.addedCommands.size(); ++i) names += (i ? ", \"" : "\"") + mode.addedCommands[i] + "\"";
            std::cout << "{\"event\":\"mode_defaults\",\"message\":\""
                      << jsonEscape("Added the " + modeName + " mode's commands to your allowed list: " + names +
                                    ". To leave one out, write \"allowed-\" = [...] under [player_commands].")
                      << "\"}\n";
        }
        if (mode.characterFallback)
            std::cout << R"({"event":"mode_warning","message":"[ui].resources lacks character. Using automatic character defaults where not overridden. Add character to enable the picker."})" << '\n';
        std::string chain, replaced;
        for (std::size_t i = 0; i < mode.chain.size(); ++i)
            chain += std::string(i ? "," : "") + "\"" + jsonEscape(mode.chain[i]) + "\"";
        for (std::size_t i = 0; i < mode.replaced.size() && i < 40; ++i)
            replaced += std::string(i ? "," : "") + "\"" + jsonEscape(mode.replaced[i]) + "\"";
        std::cout << "{\"event\":\"mode\",\"name\":\"" << jsonEscape(modeName) << "\",\"from\":\"" << jsonEscape(modeFrom)
                  << "\",\"chain\":[" << chain << "],\"source\":\"" << jsonEscape(mode.sources.back()) << "\",\"description\":\""
                  << jsonEscape(mode.description) << "\",\"replaced_by_gameplay_toml\":[" << replaced << "]}\n";
    }
    std::vector<std::string> startStorage;
    const std::vector<std::string> *startIds = modes::startList(cfg, startStorage);
    const std::string clientOptions = modes::clientOptionsJson(cfg);
    const Value &g = field(cfg, "gameplay"), &limits = field(cfg, "limits"), &cmds = field(cfg, "player_commands");
    // A011: authentication = "sixm" (production), "synthetic" (development) or "sixm+synthetic".
    const std::string authMode = text(g, "authentication", "synthetic");
    if (authMode != "sixm" && authMode != "synthetic" && authMode != "sixm+synthetic")
        throw std::runtime_error("gameplay.toml: authentication must be \"sixm\", \"synthetic\" or \"sixm+synthetic\"");
    m->identity.synthetic = authMode != "sixm";
    m->listed.auth = authMode;
    // 0.2.41.1: clients older than this release (or naming none: 0.2.41 and older) are refused with "Update required".
    m->listed.minClientVersion = text(g, "min_client_version", "");
    if (!m->listed.minClientVersion.empty() && !sixm::release::valid(m->listed.minClientVersion))
        throw std::runtime_error("gameplay.toml: [gameplay] min_client_version must be a release such as \"0.2.41.1\"");
    m->currency = text(g, "currency", "USD");
    m->requireCharacterToMove = boolean(g, "require_character_to_move", true);
    m->rate = static_cast<double>(std::clamp<std::int64_t>(integer(limits, "commands_per_second", 5), 1, 100));
    m->burst = static_cast<double>(std::clamp<std::int64_t>(integer(limits, "command_burst", 10), 1, 200));
    m->loginAttempts = static_cast<int>(std::clamp<std::int64_t>(integer(limits, "login_attempts", 3), 1, 20));
    for (auto &c : strings(cmds, "allowed"))
        m->allowed.insert(c);
    for (auto &c : strings(cmds, "no_session"))
        m->noSession.insert(c);
    const Value &listing = field(cfg, "listing"), &directory = field(cfg, "directory");
    m->listed.region = text(listing, "region", "local").substr(0, 32);
    m->listed.mode = text(listing, "mode", "freeroam").substr(0, 32);
    m->listed.tags = strings(listing, "tags");
    if (m->listed.tags.size() > 8)
        m->listed.tags.resize(8);
    m->listed.visibility = text(listing, "visibility", "private") == "public" ? "public" : "private";
    if (const Value &net = field(cfg, "network"); !net.is_nil()) {
        if (!net.is_map()) throw std::runtime_error("gameplay.toml: [network] must be a table");
        for (const auto &e : net.as_map()) {
            if ((e.key == "upnp" && e.value.is_bool()) || (e.key == "upnp_router" && e.value.is_string())) continue;
            if (e.key == "upnp" || e.key == "upnp_router")
                throw std::runtime_error("gameplay.toml: [network] has upnp = true or false and upnp_router = \"http://...\"");
            // Ignored before 0.2.49 too: no reason to keep a server from starting.
            std::cout << "{\"event\":\"warning\",\"text\":\"gameplay.toml: [network] " << jsonEscape(e.key) << " does nothing here; the port and address are in server.toml\"}\n";
        }
        m->listed.upnp = boolean(net, "upnp", false);
        m->listed.upnpRouter = text(net, "upnp_router", "");
    }
    {   // C016/C017: [mods], the modification policy the status reply advertises (absent: none).
        const Value &mods = field(cfg, "mods");
        modpolicy::Policy policy;
        policy.mode = text(mods, "mode", "");
        if (cfg.find("mods")) {
            if (!mods.is_map() || policy.mode.empty())
                throw std::runtime_error("gameplay.toml: [mods] requires an explicit policy mode");
            const auto checkedList = [](const Value &table, const char *key) {
                const auto *value = table.find(key);
                if (value && (!value->is_array() || std::any_of(value->as_array().begin(), value->as_array().end(),
                        [](const Value &item){ return !item.is_string(); })))
                    throw std::runtime_error(std::string("gameplay.toml: [mods] ") + key + " must be a list of strings");
                return strings(table,key);
            };
            if ((mods.find("extensions") && !field(mods,"extensions").is_bool()) ||
                (mods.find("note") && !field(mods,"note").is_string()) ||
                (mods.find("allowed") && !field(mods,"allowed").is_array()))
                throw std::runtime_error("gameplay.toml: invalid [mods] extensions, note or allowed field type");
            policy.extensions = boolean(mods, "extensions", false);
            if (const Value &al = field(mods, "allowed"); al.is_array())
                for (const auto &x : al.as_array()) {
                    if (!x.is_map()) throw std::runtime_error("gameplay.toml: [[mods.allowed]] entries need an id");
                    policy.allowed.push_back({text(x, "id", ""), checkedList(x, "versions"), checkedList(x, "sha256")});
                }
            policy.categories = checkedList(mods, "categories");
            policy.gameplay = checkedList(mods, "gameplay");
            policy.restricted = checkedList(mods, "restricted");
            policy.note = text(mods, "note", "");
        }
        try {
            modpolicy::validate(policy);
        } catch (const std::invalid_argument &e) {
            throw std::runtime_error(std::string("gameplay.toml: ") + e.what());
        }
        m->listed.modsPolicy = modpolicy::json(policy);
    }
    {   // C016: [ui] profile, resources and hud_modules; absent keys keep the freeroam defaults.
        const Value &uiCfg = field(cfg, "ui");
        const bool hasResources = field(uiCfg, "resources").is_array(), hasModules = field(uiCfg, "hud_modules").is_array();
        const auto resources = strings(uiCfg, "resources"), modules = strings(uiCfg, "hud_modules");
        try {
            m->ui = uiprofile::make(text(uiCfg, "profile", ""), hasResources ? &resources : nullptr, hasModules ? &modules : nullptr);
        } catch (const std::invalid_argument &e) {
            throw std::runtime_error(std::string("gameplay.toml: ") + e.what());
        }
        m->ui.mode = modeName;
        m->vehicleKeys = boolean(field(field(cfg, "client"), "world"), "vehicle_keys", true);
        m->ui.options = clientOptions;
    }
    {   // [presence]: whether players' Discord shows this server (client/discord_presence.hpp). Absent: on.
        const Value &pr = field(cfg, "presence");
        if (pr.is_map()) {
            for (const auto &e : pr.as_map())
                if (e.key != "enabled")  // custom text on players' profiles is not offered (see shared/ui_profile.hpp)
                    throw std::runtime_error("gameplay.toml: [presence] " + e.key + " is not a setting (only enabled)");
            const Value &on = field(pr, "enabled");
            if (!on.is_nil() && !on.is_bool()) throw std::runtime_error("gameplay.toml: [presence] enabled must be true or false");
            m->ui.presence.enabled = on.is_bool() ? on.as_bool() : true;
        } else if (!pr.is_nil()) {
            throw std::runtime_error("gameplay.toml: [presence] must be a table");
        }
    }
    {   // [stream]: server-sent game content (docs/developers/STREAM_CONTENT.md). Absent: off.
        const Value &st = field(cfg, "stream");
        if (st.is_map()) {
            sixm::stream::ServerConfig sc;
            for (const auto &e : st.as_map())
                if (e.key != "enabled" && e.key != "max_mib" && e.key != "rate_mib_s" && e.key != "replace" && e.key != "stock_keys")
                    throw std::runtime_error("gameplay.toml: [stream] has an unknown key \"" + e.key.substr(0, 40) +
                                             "\" (enabled, max_mib, rate_mib_s, replace, stock_keys)");
            const auto flag = [&](const char *key) {
                const Value &v = field(st, key);
                if (!v.is_nil() && !v.is_bool()) throw std::runtime_error(std::string("gameplay.toml: [stream] ") + key + " is true or false");
                return v.as_bool(false);
            };
            sc.enabled = flag("enabled");
            sc.replace = flag("replace");
            const auto whole = [&](const char *key, std::int64_t fallback, std::int64_t lo, std::int64_t hi) {
                const Value &v = field(st, key);
                if (v.is_nil()) return fallback;
                if (!v.is_int() || v.as_int() < lo || v.as_int() > hi)
                    throw std::runtime_error(std::string("gameplay.toml: [stream] ") + key + " is a whole number from " + std::to_string(lo) +
                                             " to " + std::to_string(hi));
                return v.as_int();
            };
            sc.maxBytes = std::uint64_t(whole("max_mib", 512, 1, 2048)) << 20;
            sc.rateMiBs = static_cast<std::uint32_t>(whole("rate_mib_s", 64, 1, 1024));
            if (const auto keys = text(st, "stock_keys", ""); !keys.empty())
                sc.stockKeys = fs::path(keys).is_absolute() ? fs::path(keys) : dir / keys;
            m->stream.configure(std::move(sc));
        } else if (!st.is_nil()) {
            throw std::runtime_error("gameplay.toml: [stream] must be a table");
        }
    }
    std::vector<world::PedModel> popFallback;  // [online] ambient_ped_models, for a [population] without models
    {   // SixM Online: [online] realm = "official" | "community" (absent: community, no progression).
        const Value &online = field(cfg, "online");
        m->onlineRealm = text(online, "realm", "");
        m->ambientEnabled = boolean(online, "ambient_enabled", false);
        // A model is 16 hex digits; 0.2.43 shared pedestrians: "<model>:<outfits>" names how many outfits the server
        // may choose from (absent: the creator catalogue's count for the model, else 1).
        const auto readModels = [&](const char *key, auto &out) {
            for (std::string s : strings(online, key)) {
                std::uint32_t outfits = 0;
                if (const auto colon = s.find(':'); colon != std::string::npos) {
                    const auto n = std::from_chars(s.data() + colon + 1, s.data() + s.size(), outfits);
                    if (n.ec != std::errc{} || n.ptr != s.data() + s.size() || !outfits || outfits > 4096)
                        throw std::runtime_error(std::string("invalid outfit count in [online] ") + key);
                    s.resize(colon);
                }
                std::uint64_t model{};
                const auto result = std::from_chars(s.data(), s.data()+s.size(), model, 16);
                if (s.size() != 16 || result.ec != std::errc{} || result.ptr != s.data()+s.size() || !model)
                    throw std::runtime_error(std::string("invalid ambient model in [online] ") + key);
                out.insert(model);
                if (std::string_view(key) == "ambient_ped_models") {  // [population] without its own models uses these
                    if (!outfits) outfits = std::uint32_t(std::max<std::size_t>(1, larp::creatorOutfits(model)));
                    popFallback.push_back({model, outfits});
                }
            }
        };
        readModels("ambient_ped_models", m->ambientModels.pedestrians);
        readModels("ambient_vehicle_models", m->ambientModels.vehicles);
        if (m->ambientEnabled && m->ambientModels.pedestrians.empty() && m->ambientModels.vehicles.empty())
            throw std::runtime_error("[online] ambient_enabled requires an explicit ambient model catalogue");
        if (!m->onlineRealm.empty() && m->onlineRealm != "official" && m->onlineRealm != "community")
            throw std::runtime_error("gameplay.toml: [online] realm must be \"official\" or \"community\"");
    }
    // Where players without a home join: the owner's spawn points with join = true (server/join_spawn.hpp).
    if (m->onlineRealm != "official") {
        const auto coordinate = [](const Value &p, const char *key) {
            const Value &v = field(p, key);
            return v.is_number() ? static_cast<float>(v.as_number()) : 0.f;
        };
        std::vector<joinspawn::Point> points;
        if (const Value &list = field(field(cfg, "vitals"), "spawn_points"); list.is_array())
            for (const auto &p : list.as_array())
                points.push_back({{coordinate(p, "x"), coordinate(p, "y"), normalHeading(coordinate(p, "heading")), coordinate(p, "z")}, boolean(p, "join", false)});
        m->joinSpawns = joinspawn::configured(points);
        if (!m->joinSpawns.empty())
            std::cout << "{\"event\":\"join_spawn\",\"points\":" << m->joinSpawns.size()
                      << ",\"message\":\"players without a home join at your [[vitals.spawn_points]] with join = true\"}\n";
        else if (joinspawn::own(points))
            std::cout << "{\"event\":\"join_spawn\",\"points\":0,\"message\":\"players join at the marina; your [[vitals.spawn_points]] are for respawns. "
                         "To let players join at a point, add join = true to it\"}\n";
    }
    {   // 0.2.43 shared pedestrians (server/population_world.hpp): [population] enabled = false by default.
        const Value &pop = field(cfg, "population");
        if (cfg.find("population") && !pop.is_map()) throw std::runtime_error("gameplay.toml: [population] must be a table");
        auto &ps = m->population;
        auto &d = ps.director;
        const auto num = [&](const char *key, double fallback, double lo, double hi) {
            const Value &v = field(pop, key);
            if (v.is_nil()) return fallback;
            const double x = v.as_number(lo - 1);
            if (!(x >= lo && x <= hi))
                throw std::runtime_error(std::string("gameplay.toml: [population] ") + key + " must be a number from " +
                                         std::to_string(lo) + " to " + std::to_string(hi));
            return x;
        };
        if (pop.is_map())
            for (const auto &e : pop.as_map())
                if (e.key != "enabled" && e.key != "classes" && e.key != "peds_per_area" && e.key != "spawn_min_m" &&
                    e.key != "spawn_max_m" && e.key != "owner_radius_m" && e.key != "despawn_after_s" && e.key != "spots" &&
                    e.key != "seed" && e.key != "models" && e.key != "cars_per_area" && e.key != "parked_per_area" && e.key != "car_spawn_min_m" &&
                    e.key != "car_spawn_max_m" && e.key != "car_models" && e.key != "car_looks" && e.key != "road_spots" &&
                    e.key != "parked_spots" && e.key != "cruise_min_mps" && e.key != "cruise_max_mps" && e.key != "driving_style" &&
                    e.key != "car_despawn_after_s" && e.key != "sites" && e.key != "sites+" && e.key != "police" && e.key != "winter" && e.key != "combat" &&
                    e.key != "robbery_clerks" && e.key != "in_place_handover" && e.key != "ped_area_m" && e.key != "car_area_m" &&
                    e.key != "parked_area_m" && e.key != "ped_recycle_m" && e.key != "car_recycle_m" && e.key != "viewer_peds" &&
                    e.key != "viewer_cars" && e.key != "max_owned_peds" && e.key != "max_owned_cars" && e.key != "spawn_near_m" &&
                    e.key != "near_share" && e.key != "near_share_m" && e.key != "car_spawn_near_m" && e.key != "car_near_share" &&
                    e.key != "car_near_share_m" && e.key != "persistent" && e.key != "world_peds" &&
                    e.key != "world_cars" && e.key != "world_fill_m" && e.key != "car_world_fill_m" && e.key != "ped_view_m" &&
                    e.key != "car_view_m" && e.key != "car_grant_m" && e.key != "active_radius_m" && e.key != "crowd_keep" && e.key != "keep_out" && e.key != "drivers")
                    throw std::runtime_error("gameplay.toml: [population] has an unknown key \"" + e.key.substr(0, 40) + "\"");
        ps.enabled = boolean(pop, "enabled", false);
        ps.maxDrivers = std::size_t(num("drivers", 0, 0, 128));  // people who drive for scripts, also with enabled = false
        // classes: "pedestrians" (0.2.43), "traffic" and "parked" (0.2.43 stages 5-6). Absent: pedestrians only.
        if (pop.is_map() && pop.find("classes")) {
            ps.pedestrians = false;
            for (const auto &c : strings(pop, "classes")) {
                if (c == "pedestrians") ps.pedestrians = true;
                else if (c == "traffic") ps.traffic.traffic = true;
                else if (c == "parked") ps.traffic.parked = true;
                else throw std::runtime_error("gameplay.toml: [population] classes: \"pedestrians\", \"traffic\" or \"parked\"");
            }
        }
        {   // Cars (server/traffic.hpp): caps per 200 m, spawn distances, models, looks, spots, driving.
            auto &t = ps.traffic;
            t.carsPerArea = std::size_t(num("cars_per_area", 20, 0, 32));
            t.parkedPerArea = std::size_t(num("parked_per_area", 20, 0, 48));
            t.spawnsPerStep = 2;  // 0.2.43 fix: a street fills in seconds (each game still creates one car at a time)
            t.spawnMin = float(num("car_spawn_min_m", 60, 20, 300));
            t.spawnMax = float(num("car_spawn_max_m", 180, 40, 400));
            if (t.spawnMax <= t.spawnMin) throw std::runtime_error("gameplay.toml: [population] car_spawn_max_m must exceed car_spawn_min_m");
            t.cruiseMin = float(num("cruise_min_mps", 9, 2, 40));
            t.cruiseMax = float(num("cruise_max_mps", 15, 2, 60));
            if (t.cruiseMax < t.cruiseMin) throw std::runtime_error("gameplay.toml: [population] cruise_max_mps must be at least cruise_min_mps");
            t.style = std::uint32_t(num("driving_style", 786603, 0, 4294967295.0));
            t.despawnAfterMs = std::int64_t(num("car_despawn_after_s", 10, 1, 600) * 1000);
            // 0.2.43 world-sync fix: where the cars are counted (moving / parked) and where nobody needs one (0: off).
            t.areaRadius = float(num("car_area_m", 200, 40, 400));
            t.parkedAreaRadius = float(num("parked_area_m", 0, 0, 400));
            t.recycleRadius = float(num("car_recycle_m", 0, 0, 400));
            // Never where a car is spawned out of view (it would go at once): beyond car_spawn_max_m.
            if (t.recycleRadius > 0.f) t.recycleRadius = std::max(t.recycleRadius, t.spawnMax + 15.f);
            // 0.2.43 no dead zone: car_spawn_min_m holds only for a lane a player could see; out of view down to
            // car_spawn_near_m (0: the old ring), and car_near_share moving cars kept within car_near_share_m.
            t.nearMin = float(num("car_spawn_near_m", 0, 0, 300));
            if (t.nearMin > t.spawnMin) throw std::runtime_error("gameplay.toml: [population] car_spawn_near_m must not exceed car_spawn_min_m");
            t.nearShare = std::size_t(num("car_near_share", 0, 0, 32));
            t.nearShareRadius = float(num("car_near_share_m", 60, 10, 200));
            if (t.nearMin > 0.f) {
                t.viewRange = std::max(t.viewRange, t.spawnMax + 10.f);  // a car seen popping in anywhere in the ring counts
                t.stillHalfAngle = 90.f;  // a player standing still may look around
            }
            for (std::string k : strings(pop, "car_models")) {  // 16 hex digits; absent: the catalogue's ground cars
                std::uint64_t model{};
                const auto r = std::from_chars(k.data(), k.data() + k.size(), model, 16);
                if (k.size() != 16 || r.ec != std::errc{} || r.ptr != k.data() + k.size() || !model)
                    throw std::runtime_error("gameplay.toml: [population] car_models must be 16 hex digit model keys");
                t.models.push_back(model);
            }
            for (const auto &l : strings(pop, "car_looks")) {  // vehicle looks (shared/vehicle_look.hpp); "" = the game's own
                const auto look = vlook::parse(l);
                if (!look) throw std::runtime_error("gameplay.toml: [population] car_looks must be vehicle looks (\"SLOT:ITEM,...\")");
                t.looks.push_back(vlook::format(*look));
            }
            const auto spots = [&](const char *key, std::vector<world::Spot> &out) {  // "x y z heading", server frame
                for (const auto &spot : strings(pop, key)) {
                    std::istringstream in(spot);
                    world::Spot v{};
                    std::string extra;
                    if (!(in >> v.at.x >> v.at.y >> v.at.z >> v.heading) || (in >> extra) || !std::isfinite(v.at.x) ||
                        !std::isfinite(v.at.y) || !std::isfinite(v.at.z) || !std::isfinite(v.heading))
                        throw std::runtime_error(std::string("gameplay.toml: [population] ") + key + " must be \"x y z heading\" strings");
                    out.push_back(v);
                }
            };
            spots("road_spots", t.roadSpots);
            spots("parked_spots", t.parkedSpots);
        }
        // 0.2.43 fix: a full street around every player (GTA Online's 25-40 people in view). 0.2.43 r3 review: a game shows
        // 32 NPC people, police included, and is sent 32 at most (PopulationSettings::viewerPeds); SixM Online uses 28.
        d.pedsPerArea = std::size_t(num("peds_per_area", 32, 0, 64));
        d.spawnsPerStep = 3;
        d.spawnMin = float(num("spawn_min_m", 25, 5, 200));
        d.spawnMax = float(num("spawn_max_m", 90, 10, 250));
        if (d.spawnMax <= d.spawnMin) throw std::runtime_error("gameplay.toml: [population] spawn_max_m must exceed spawn_min_m");
        ps.ownerRadius = float(num("owner_radius_m", 200, 20, 250));
        // An entity spawned for a player must be one that player may run: cars spawn up to car_spawn_max_m away, and a car
        // nobody may run is never made (0.2.43 fix: owner_radius_m 90 with cars at 60-180 m left only a 30 m ring).
        ps.ownerRadius = std::max({ps.ownerRadius, d.spawnMax + 10.f, (ps.traffic.traffic || ps.traffic.parked) ? std::min(250.f, ps.traffic.spawnMax + 10.f) : 0.f});
        ps.maxOwned = 64;  // every class together; 30 pedestrians and 30 cars each at most (the game's owned reports)
        d.despawnAfterMs = std::int64_t(num("despawn_after_s", 10, 1, 600) * 1000);
        // 0.2.43 world-sync fix: where the people are counted, where nobody needs one (0: off), what one game is sent and
        // runs (its 32 NPC people and 32 server cars; adapters/larp npc_roles.hpp maxSlots, traffic_roles.hpp maxCars).
        d.areaRadius = float(num("ped_area_m", 200, 20, 400));
        d.recycleRadius = float(num("ped_recycle_m", 0, 0, 400));
        if (d.recycleRadius > 0.f) d.recycleRadius = std::max(d.recycleRadius, d.spawnMax + 15.f);  // as cars
        // 0.2.43 no dead zone: spawn_min_m holds only for a spot a player could see; out of view down to spawn_near_m (0:
        // the old ring), and near_share people kept within near_share_m of every player.
        d.nearMin = float(num("spawn_near_m", 0, 0, 200));
        if (d.nearMin > d.spawnMin) throw std::runtime_error("gameplay.toml: [population] spawn_near_m must not exceed spawn_min_m");
        d.nearShare = std::size_t(num("near_share", 0, 0, 32));
        d.nearShareRadius = float(num("near_share_m", 40, 5, 200));
        if (d.nearMin > 0.f) {
            d.viewRange = std::max(d.viewRange, d.spawnMax + 10.f);
            d.stillHalfAngle = 100.f;
        }
        // 0.2.43 one persistent world population: the server's people and cars are world state (dormant records beyond what
        // games run, never removed for distance), the world around each player filled out to world_fill_m /
        // car_world_fill_m, within a world budget of world_peds people and world_cars cars. false: the old despawn and
        // recycling rules. ped_view_m: how far a game is shown (and runs) NPC people (0: 150).
        ps.persistent = boolean(pop, "persistent", false);
        ps.maxKeptPeds = std::size_t(num("world_peds", 6000, 100, 50000));
        ps.maxKeptCars = std::size_t(num("world_cars", 3000, 50, 25000));
        ps.crowdKeep = std::size_t(num("crowd_keep", 36, 0, 1000));
        ps.fillPedsM = float(num("world_fill_m", 0, 0, 2000));
        ps.fillCarsM = float(num("car_world_fill_m", 0, 0, 3000));
        ps.pedViewM = float(num("ped_view_m", 0, 0, 250));
        ps.carViewM = float(num("car_view_m", 0, 0, 400));
        ps.carGrantM = float(num("car_grant_m", 140, 0, 250));
        // Nearer than this a car would be handed to a game that is already looking at the spot.
        if (ps.carGrantM > 0.f && ps.carGrantM < 80.f) throw std::runtime_error("gameplay.toml: [population] car_grant_m must be 0 (off) or 80 to 250");
        ps.activeRadius = float(num("active_radius_m", 1000, 100, 5000));
        if (ps.pedViewM > 0.f && ps.pedViewM < d.spawnMax + 10.f)
            throw std::runtime_error("gameplay.toml: [population] ped_view_m must be at least spawn_max_m + 10");
        ps.viewerPeds = std::size_t(num("viewer_peds", 32, 0, 32));
        ps.viewerCars = std::size_t(num("viewer_cars", 32, 0, 32));
        ps.maxOwnedPeds = std::size_t(num("max_owned_peds", 30, 1, 30));
        ps.maxOwnedVehicles = std::size_t(num("max_owned_cars", 30, 1, 30));
        ps.seed = std::uint64_t(num("seed", 0, 0, 1e15));
        for (const auto &spot : strings(pop, "spots")) {  // "x y z": fixed spawn points (demos, tests), server frame
            std::istringstream in(spot);
            world::Vec3 v{};
            std::string extra;
            if (!(in >> v.x >> v.y >> v.z) || (in >> extra) || !std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
                throw std::runtime_error("gameplay.toml: [population] spots must be \"x y z\" strings");
            d.spots.push_back(v);
        }
        for (const auto &line : strings(pop, "keep_out")) {  // "x y z radius": no people and cars are put there
            std::istringstream in(line);
            world::KeepOut k{};
            std::string extra;
            if (!(in >> k.at.x >> k.at.y >> k.at.z >> k.radius) || (in >> extra) || !std::isfinite(k.at.x) || !std::isfinite(k.at.y) ||
                !std::isfinite(k.at.z) || !(k.radius >= 5.f && k.radius <= 1000.f) || d.keepOut.size() >= 32)
                throw std::runtime_error("gameplay.toml: [population] keep_out must be at most 32 \"x y z radius\" strings, radius 5 to 1000 m");
            d.keepOut.push_back(k);
        }
        ps.traffic.keepOut = d.keepOut;
        std::erase_if(d.spots, [&](const world::Vec3 &at) { return world::keptOut(d.keepOut, at); });
        for (auto *spots : {&ps.traffic.roadSpots, &ps.traffic.parkedSpots})
            std::erase_if(*spots, [&](const world::Spot &s) { return world::keptOut(d.keepOut, s.at); });
        for (const auto &raw : strings(pop, "models")) {  // "<16 hex digits>[:outfits]", like [online] ambient_ped_models
            std::string t = raw;
            std::uint32_t outfits = 0;
            if (const auto colon = t.find(':'); colon != std::string::npos) {
                const auto n = std::from_chars(t.data() + colon + 1, t.data() + t.size(), outfits);
                if (n.ec != std::errc{} || n.ptr != t.data() + t.size() || !outfits || outfits > 4096)
                    throw std::runtime_error("gameplay.toml: invalid outfit count in [population] models");
                t.resize(colon);
            }
            std::uint64_t model{};
            const auto r = std::from_chars(t.data(), t.data() + t.size(), model, 16);
            if (t.size() != 16 || r.ec != std::errc{} || r.ptr != t.data() + t.size() || !model)
                throw std::runtime_error("gameplay.toml: invalid model in [population] models");
            if (!outfits) outfits = std::uint32_t(std::max<std::size_t>(1, larp::creatorOutfits(model)));
            d.models.push_back({model, outfits});
        }
        if (d.models.empty()) d.models = popFallback;  // configs from before [population] models
        if (ps.enabled && (ps.pedestrians || ps.traffic.traffic) && d.models.empty())
            throw std::runtime_error("gameplay.toml: [population] enabled requires [population] models (pedestrians, drivers)");
        ps.traffic.drivers = d.models;  // NPC drivers: [population] models with their outfits, as the pedestrians
        ps.pedOutfits = [](std::uint64_t model) { return std::uint32_t(std::min<std::size_t>(larp::creatorOutfits(model), 4096)); };
        readPopulationExtras(pop, ps);
    }
    // [menu]: the F8 menu's policy (server/menu_policy.hpp, docs/developers/MENU_POLICY.md). Absent: everyone, all of it.
    m->menuPolicy = menupolicy::parse(field(cfg, "menu"));
    if (!field(cfg, "menu").is_map() || !field(cfg, "menu").find("mode"))  // 0.2.48 changed what a server gets that doesn't say
        std::cout << "{\"event\":\"menu_default\",\"message\":\"The mod menu is for admins and moderators"
                  << (m->menuPolicy.features[static_cast<std::size_t>(menupolicy::Feature::vehicle_spawn)].kind == menupolicy::Rule::allow ? "; every player may spawn a car" : "")
                  << ". For every player: [menu] mode = \\\"everyone\\\" in gameplay.toml.\"}\n";
    m->starterWeapons.configure(starter::parse(field(cfg, "spawn")));  // [spawn] starter_weapons (server/starter_weapons.hpp)
    {   // [economy]: the game's own wallet (docs/developers/GAME_WALLET.md).
        const Value &eco = field(cfg, "economy");
        if (cfg.find("economy") && !eco.is_map()) throw std::runtime_error("gameplay.toml: [economy] must be a table");
        if (eco.is_map())
            for (const auto &e : eco.as_map())
                if (e.key != "game_wallet" && e.key != "game_wallet_cap" && e.key != "game_bank")
                    throw std::runtime_error("gameplay.toml: [economy] has an unknown key \"" + e.key.substr(0, 40) +
                                             "\" (game_wallet, game_wallet_cap, game_bank)");
        m->gameWallet = text(eco, "game_wallet", "off");
        if (m->gameWallet != "off" && m->gameWallet != "read" && m->gameWallet != "mirror" && m->gameWallet != "sync")
            throw std::runtime_error("gameplay.toml: [economy] game_wallet is \"off\", \"read\", \"mirror\" or \"sync\"");
        if (const Value *cap = eco.find("game_wallet_cap")) {
            // Above 20000 (0.2.43): a game module that raises the game's own $20,000 pocket limit fills the pocket up to
            // this; an older one (or a raise the game refuses) keeps $20,000 (adapters/larp/pocket_limit.hpp).
            if (!cap->is_int() || cap->as_int() < 1 || cap->as_int() > 1000000000)
                throw std::runtime_error("gameplay.toml: [economy] game_wallet_cap is a whole number of dollars from 1 to "
                                         "1000000000 (above 20000 only where the game module raises GTA VI's $20,000 pocket)");
            m->gameWalletCap = cap->as_int();
        }
        // BuckMe can be read, not mirrored: the game takes money out of it only through its own spending and transfers,
        // and a balance written by hand makes it refuse every bank transaction until the save is loaded again.
        m->gameBank = text(eco, "game_bank", "off");
        if (m->gameBank != "off" && m->gameBank != "read")
            throw std::runtime_error("gameplay.toml: [economy] game_bank is \"off\" or \"read\": BuckMe cannot be mirrored safely "
                                     "(docs/developers/GAME_WALLET.md, \"BuckMe\")");
    }
    {   // [operators]: the operators file and owners that need no website (docs/hosting/OPERATORS.md).
        const Value &ops = field(cfg, "operators");
        if (cfg.find("operators") && !ops.is_map())
            throw std::runtime_error("gameplay.toml: [operators] must be a table");
        const std::string file = text(ops, "file", "operators.toml");
        m->operatorStore = std::make_unique<operators::Store>(fs::path(file).is_absolute() ? fs::path(file) : dir / file, m->identity.synthetic);
        std::vector<std::string> owners;
        for (const auto &o : strings(ops, "owners")) {
            const std::string id = operators::identityOf(o, m->identity.synthetic);
            if (id.empty())
                throw std::runtime_error("gameplay.toml: [operators] owners must be SixM account ids (sxm_...), not \"" + o.substr(0, 40) + "\"");
            owners.push_back(id);
        }
        m->operatorStore->setConfigOwners(owners);
        try {
            m->operatorStore->load();
        } catch (const std::runtime_error &e) {
            throw std::runtime_error(std::string(e.what()) + " (" + m->operatorStore->file().string() + ")");
        }
    }
    m->listed.gameplay = true;
    // Synthetic authentication is for development: such servers are never listed publicly.
    if (m->identity.synthetic) {
        m->listed.visibility = "private";
        m->listed.synthetic = true;
    }
    m->directoryUrl = text(directory, "url", "");
    m->directoryHost = text(directory, "host", "");
    m->heartbeatS = static_cast<unsigned>(std::clamp<std::int64_t>(integer(directory, "heartbeat_s", 30), 5, 300));
    if (const std::string tf = text(directory, "token_file", ""); !tf.empty()) {
        m->directoryToken = readFile(fs::path(tf).is_absolute() ? fs::path(tf) : dir / tf);
        while (!m->directoryToken.empty() && (m->directoryToken.back() == '\n' || m->directoryToken.back() == '\r' || m->directoryToken.back() == ' '))
            m->directoryToken.pop_back();
    }

    // Persistence and services.
    const fs::path dbFile = dir / text(g, "database", "state/gameplay.db");
    fs::create_directories(dbFile.parent_path());
    auto db = msix::data::Database::open(msix::data::make_sqlite_provider({dbFile}));
    if (!db)
        throw std::runtime_error("database: " + db.error().message());
    m->db = std::move(db).value();
    gp::ServicesConfig sc;
    sc.characters.server_id = text(g, "server_id", "sixm-dev");
    // [vitals] max_health (0.2.43, 2026-12-18: online players have at least double the game's base health, 100 on
    // the SixM bodies): the health attribute's maximum and a new character's health. Respawns and teleport heals go to it,
    // regeneration stops at [combat] regen_cap_percent of it; the game shows the share (NativeHealthDelivery).
    const std::int64_t maxHealth = integer(field(cfg, "vitals"), "max_health", 100);
    if (maxHealth < 1 || maxHealth > 10000)
        throw std::runtime_error("gameplay.toml: [vitals] max_health must be 1-10000");
    sc.characters.attributes = {
        {"health", gp::AttributeDefinition::Type::Integer, 0, maxHealth, Value(maxHealth)},
        {"armor", gp::AttributeDefinition::Type::Integer, 0, 100, Value(std::int64_t{0})},
        // SixM Online: reputation points (online.progression); the rank is derived from it.
        {"rp", gp::AttributeDefinition::Type::Integer, 0, 100'000'000, Value(std::int64_t{0})}
    };
    m->listed.serverId = sc.characters.server_id;
    {
        const std::string &id = sc.characters.server_id;
        if (id.empty() || id.size() > 64 ||
            !std::all_of(id.begin(), id.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; }))
            throw std::runtime_error("gameplay.toml: server_id must be 1-64 of a-z, 0-9 and '-'");
    }
    if (authMode != "synthetic") {
        // Characters and directory entries belong to the server_id: a public server needs its own.
        if (text(g, "server_id", "").empty() || sc.characters.server_id == "sixm-dev")
            throw std::runtime_error("gameplay.toml: SixM accounts need a server_id of this server's own (not the sample \"sixm-dev\")");
        const Value &a = field(cfg, "auth");
        m->listed.requireAccountStatus = boolean(a, "require_online_status", false);
        // 0.2.43 (a community server on a VPS refused every login when its account check got no answer): what a login
        // gets when the account service cannot be reached. The join token is still verified (signature, this server's
        // key, expiry, one use); only the "signed out or suspended in the last minutes" check is skipped.
        {
            const std::string unavailable = text(a, "online_status_unavailable", m->onlineRealm == "official" ? "refuse" : "admit");
            if (unavailable != "admit" && unavailable != "refuse")
                throw std::runtime_error("gameplay.toml: [auth] online_status_unavailable must be \"admit\" or \"refuse\"");
            if (unavailable == "admit" && m->onlineRealm == "official")
                throw std::runtime_error("gameplay.toml: an official realm refuses logins it cannot check ([auth] online_status_unavailable = \"refuse\")");
            m->listed.admitWhenAccountServiceUnavailable = unavailable == "admit";
        }
        auth::Config ac;
        ac.issuer = text(a, "issuer", "");
        if (ac.issuer.rfind("https://", 0) != 0 && ac.issuer.rfind("http://", 0) != 0)
            throw std::runtime_error("gameplay.toml: [auth] issuer must be the account service's URL");
        ac.jwksUrl = text(a, "jwks_url", "");
        if (const std::string jf = text(a, "jwks_file", ""); !jf.empty())
            ac.jwksFile = (fs::path(jf).is_absolute() ? fs::path(jf) : dir / jf).string();
        ac.refreshS = static_cast<unsigned>(std::clamp<std::int64_t>(integer(a, "jwks_refresh_s", 600), 60, 86400));
        // A011 follow-up: no audience is accepted until the server binds its TLS key
        // (bindServerKey); server_id and addr:host:port audiences are never accepted, since a
        // server's own status cannot vouch for them (audit B008-1).
        if (!text(a, "public_address", "").empty())
            std::cout << "{\"event\":\"warning\",\"text\":\"[auth] public_address is no longer used: join tokens are bound to the server's TLS key\"}\n";
        m->listed.issuer = ac.issuer;
        while (!m->listed.issuer.empty() && m->listed.issuer.back() == '/')
            m->listed.issuer.pop_back();
        // Persistent single use: token ids live in the gameplay database until they expire, so a
        // restart does not let a used token in again. The unique key makes it atomic.
        if (auto st = m->db->migrate("sixm.auth", {{1, "join token ids", {"CREATE TABLE sixm_join_tokens (jti TEXT PRIMARY KEY, exp INTEGER NOT NULL)",
                                                                           "CREATE INDEX sixm_join_tokens_exp ON sixm_join_tokens (exp)"}}});
            !st)
            throw std::runtime_error("database: " + st.message());
        const std::int64_t skew = ac.skewS;
        const std::size_t cap = ac.maxRecentTokens;
        m->verifier = std::make_unique<auth::Verifier>(std::move(ac));
        msix::data::Database *tokenDb = m->db.get();
        m->verifier->setConsumer([tokenDb, skew, cap](const std::string &jti, std::int64_t exp, std::int64_t now) {
            auto r = tokenDb->write<int>([&](msix::data::Transaction &tx) -> scr::Result<int> {
                if (auto d = tx.execute("DELETE FROM sixm_join_tokens WHERE exp < ?", {now - skew}); !d)
                    return d.error();
                auto n = tx.query_one("SELECT COUNT(*) FROM sixm_join_tokens");
                if (!n)
                    return n.error();
                if (n.value() && static_cast<std::size_t>((*n.value()).integer(0)) >= cap)
                    return -1;
                auto ins = tx.execute("INSERT INTO sixm_join_tokens (jti, exp) VALUES (?, ?) ON CONFLICT (jti) DO NOTHING", {jti, exp});
                if (!ins)
                    return ins.error();
                return ins.value() == 1 ? 1 : 0;
            });
            return r ? r.value() : -1; // a database error refuses the login (fail closed)
        });
        m->verifier->start();
        m->identity.verifier = m->verifier.get();
        std::cout << "{\"event\":\"auth_ready\",\"issuer\":\"" << jsonEscape(m->listed.issuer) << "\",\"keys\":"
                  << m->verifier->keyCount() << ",\"error\":\"" << jsonEscape(m->verifier->fetchError()) << "\"}\n";
    }
    sc.characters.max_characters_per_account = static_cast<std::uint32_t>(std::clamp<std::int64_t>(integer(g, "max_characters", 2), 1, 16));
    sc.characters.name_max = names::maxBytes;  // 24 letters of any alphabet; server/character_names.hpp has the rules
    const std::string nameRule = text(g, "character_names", "any");
    if (nameRule != "any" && nameRule != "latin") throw std::runtime_error("gameplay.toml [gameplay] character_names is \"any\" or \"latin\"");
    m->latinNames = nameRule == "latin";
    m->characterServer = sc.characters.server_id;
    // Appearance capabilities: published by the runtime (appearance_file, JSON) or configured inline.
    Value appearance = field(cfg, "appearance");
    if (const std::string af = text(g, "appearance_file", ""); !af.empty()) {
        auto j = srv::Json::parse(readFile(fs::path(af).is_absolute() ? fs::path(af) : dir / af));
        if (!j)
            throw std::runtime_error("gameplay.toml appearance_file: " + j.error().message());
        appearance = toValue(j.value());
    }
    auto caps = gp::AppearanceCapabilities::from_value(appearance);
    if (!caps)
        throw std::runtime_error("gameplay.toml [appearance]: " + caps.error().message());
    sc.appearance = caps.value();
    sc.economy = gp::EconomyConfig{{{m->currency, m->currency, 1'000'000'000'00, 10'000'000'00}}, integer(g, "starting_cash", 0), m->currency};
    sc.inventory = gp::InventoryConfig{{}, 30, 50'000};
    sc.shops = true;
    sc.property = true;
    auto services = gp::GameplayServices::create(*m->db, sc);
    if (!services)
        throw std::runtime_error("gameplay services: " + services.error().message());
    m->services = std::move(services).value();

    // Resources.
    scr::ManagerConfig rc;
    rc.resources_directory = dir / text(g, "resources", "resources");
    rc.log_level = scr::LogLevel::Info;
    // A script call's limit is processor time (msix_scripting, script_clock.hpp): a slow save or a busy host does not
    // use it up, as it did with real time (a payout cut off in the middle). A call that only waits ends after 20 times
    // this, 2 to 10 s; the instruction limit (5 million per call) also stops a runaway script. gameplay.toml:
    // script_time_per_call_ms, 50-1000.
    rc.limits.time_per_call = std::chrono::milliseconds(std::clamp<std::int64_t>(integer(g, "script_time_per_call_ms", 250), 50, 1000));
    rc.log = [](scr::LogLevel level, std::string_view resource, std::string_view message) {
        // [client] is SixM's (server content, server/client_content.hpp), not MSix's: not "ignored".
        if (message == "unknown key 'client' in resource.toml (ignored)")
            return;
        std::cout << "{\"event\":\"resource_log\",\"level\":\"" << scr::to_string(level) << "\",\"resource\":\"" << jsonEscape(resource)
                  << "\",\"message\":\"" << jsonEscape(message.substr(0, 400)) << "\"}\n";
    };
    const Value &grants = field(cfg, "grants");
    if (grants.is_map())
        for (const auto &e : grants.as_map())
            rc.grants[e.key] = strings(grants, e.key);
    // [resource_config."<id>"]: top-level keys replace those of the resource's own config.toml
    // (a preset switches a resource's options without a copy of its configuration).
    if (const Value &overrides = field(cfg, "resource_config"); overrides.is_map())
        for (const auto &e : overrides.as_map()) {
            if (!e.value.is_map())
                throw std::runtime_error("gameplay.toml: [resource_config.\"" + e.key + "\"] must be a table");
            rc.config_overrides[e.key] = e.value;
            m->resourceConfig[e.key] = e.value;
        }
    // Resources nobody edited follow the server package after an update; edited ones are named (server/stock_resources.hpp).
    const sixm::stock::Rules stockRules{dir, rc.resources_directory, sixm::stock::package(), rc.grants, readFile(dir / "gameplay.toml")};
    std::optional<sixm::stock::Refresh> refresh;
    if (const auto wrong = sixm::stock::repair(stockRules); !wrong.empty())
        std::cout << "{\"event\":\"warning\",\"text\":\"resource update: " << jsonEscape(wrong) << "\"}\n";
    // The resources a mode starts and this server does not have yet come from the package: mode = "roleplay" on a server
    // set up for freeroam needs no copying by hand.
    if (startIds) {
        std::vector<std::string> problems;
        for (const auto &id : sixm::stock::addMissing(stockRules, *startIds, problems))
            std::cout << "{\"event\":\"resource_added\",\"resource\":\"" << jsonEscape(id)
                      << "\",\"message\":\"added from the server package: this server's mode starts it\"}\n";
        for (const auto &p : problems)
            std::cout << "{\"event\":\"warning\",\"text\":\"resource not added from the server package: " << jsonEscape(p) << "\"}\n";
        // The same for the ones this server version brought. An official server checks what it runs (online.progression),
        // so there they are only named.
        const auto fresh = sixm::stock::addNew(stockRules, *startIds,
                                               m->onlineRealm == "official" ? "an official server gets no resource by itself"
                                               : !modes::updateUnedited(cfg) ? "[resources] update_unedited is false" : "");
        for (const auto &id : fresh.added)
            std::cout << "{\"event\":\"resource_added\",\"resource\":\"" << jsonEscape(id)
                      << "\",\"message\":\"new in this server version, added from the server package: this server's mode starts it. To leave it out: [resources] \\\"start-\\\" = [\\\""
                      << jsonEscape(id) << "\\\"]\"}\n";
        for (const auto &[id, why] : fresh.left) {
            m->notAdded.insert(id);
            std::cout << "{\"event\":\"resource_held\",\"resource\":\"" << jsonEscape(id) << "\",\"message\":\""
                      << jsonEscape(id + " is new in this server version and was not added: " + why) << "\"}\n";
        }
        for (const auto &p : fresh.problems)
            std::cout << "{\"event\":\"warning\",\"text\":\"resource update: " << jsonEscape(p) << "\"}\n";
    }
    if (modeName.empty()) {
        if (const auto ids = sixm::stock::notHere(stockRules); !ids.empty()) {
            std::string names;
            for (const auto &id : ids) names += (names.empty() ? "" : ", ") + id;
            std::cout << "{\"event\":\"resources_new\",\"count\":" << ids.size() << ",\"message\":\""
                      << jsonEscape("This server version has new resources that your server does not have: " + names +
                                    ". Your server runs without them." +
                                    (sizeof SIXM_SERVICE_WEBSITE > 1 ? " How to add them: " SIXM_SERVICE_WEBSITE "/docs/upgrading" : "")) << "\"}\n";
        }
    }
    if (m->onlineRealm != "official" && modes::updateUnedited(cfg)) {
        refresh.emplace(stockRules);
        const auto report = refresh->run();
        const auto waiting = [](const std::vector<std::string> &ids) {
            std::string s;
            for (const auto &id : ids) s += (s.empty() ? ". These stay with it: " : ", ") + id;
            return s;
        };
        // A resource this server does not start (a roleplay server has the freeroam ones too) needs nothing from the owner.
        const auto used = [&](const std::string &id, const std::vector<std::string> &others) {
            const auto starts = [&](const std::string &r) { return !startIds || std::find(startIds->begin(), startIds->end(), r) != startIds->end(); };
            return starts(id) || std::any_of(others.begin(), others.end(), starts);
        };
        for (const auto &id : report.updated)
            std::cout << "{\"event\":\"resource_updated\",\"resource\":\"" << jsonEscape(id)
                      << "\",\"message\":\"updated to this server version (nobody had edited it); the old files are in backups/resources\"}\n";
        for (const auto &k : report.edited)
            if (used(k.files.id, k.waiting))
                std::cout << "{\"event\":\"resource_outdated\",\"resource\":\"" << jsonEscape(k.files.id) << "\",\"files\":" << k.files.behind.size()
                      << ",\"message\":\"" << jsonEscape(k.message + waiting(k.waiting)) << "\"}\n";
        for (const auto &h : report.held)
            if (used(h.id, h.waiting))
                std::cout << "{\"event\":\"resource_held\",\"resource\":\"" << jsonEscape(h.id) << "\",\"message\":\""
                      << jsonEscape(h.id + " stays at version " + h.installed + " and was not updated" + (h.offered == h.installed ? "" : " to " + h.offered) + ": " + h.reason + waiting(h.waiting))
                      << "\"}\n";
        for (const auto &p : report.problems)
            std::cout << "{\"event\":\"warning\",\"text\":\"resource update: " << jsonEscape(p) << "\"}\n";
    }
    auto rm = scr::ResourceManager::create(std::move(rc));
    if (!rm)
        throw std::runtime_error("resources: " + rm.error().message());
    m->resources = std::move(rm).value();
    m->controller = std::make_unique<srv::ScriptingResourceController>(*m->resources);

    // Server management.
    auto serverCfg = srv::load_server_config(dir / "server.toml");
    if (!serverCfg)
        throw std::runtime_error("server.toml: " + serverCfg.error().message());
    srv::ServerOptions so;
    so.config = std::move(serverCfg).value();
    so.config_file = dir / "server.toml";
    // [resources] start (a mode, or gameplay.toml): only those resources start, after the server.
    if (startIds) {
        so.config.autostart_resources = false;
        m->startList = *startIds;
        m->startListed = true;
    }
    so.sessions = &m->players;
    so.resources = m->controller.get();
    auto server = srv::ServerManager::create(std::move(so));
    if (!server)
        throw std::runtime_error("server management: " + server.error().message());
    m->server = std::move(server).value();
    {   // Operator roles (server/operators.hpp) as MSix roles: the website role's permissions, plus the
        // built-in permissions its in-game commands run with. Defined before start() loads state.toml.
        const std::vector<srv::RoleDefinition> roles{
            {"sixm-viewer", "SixM operator: view", {"sixm.view", "server.status", "players.list"}, "", false},
            {"sixm-moderator", "SixM operator: view, moderate",
             {"sixm.moderate", "players.kick", "bans.read", "bans.manage", "server.announce"}, "sixm-viewer", false},
            {"sixm-developer", "SixM operator: view, configure", {"sixm.configure", "resources.list", "resources.manage"}, "sixm-viewer", false},
            {"sixm-admin", "SixM operator: view, configure, moderate", {"sixm.configure", "resources.list", "resources.manage"}, "sixm-moderator", false},
            {"sixm-owner", "SixM operator: view, configure, moderate, team, security",
             {"sixm.team", "sixm.security", "allowlist.read", "allowlist.manage", "sixm.operators.read"}, "sixm-admin", false}};
        for (auto role : roles)
            if (auto st = m->server->access().define_role(std::move(role)); !st)
                throw std::runtime_error("operator roles: " + st.message());
    }

    // Sessions: admission through the server's policies.
    m->admission = std::make_unique<gp::ServerAdmission>(*m->server);
    gp::SessionConfig sessionCfg;
    sessionCfg.max_sessions = m->server->config().max_players;
    sessionCfg.reconnect_grace = std::chrono::seconds(std::clamp<std::int64_t>(integer(g, "reconnect_grace_s", 120), 0, 86'400));
    sessionCfg.duplicate_policy = text(g, "duplicate_login", "reject") == "replace" ? gp::SessionConfig::DuplicatePolicy::Replace
                                                                                    : gp::SessionConfig::DuplicatePolicy::Reject;
    auto coordinator = gp::SessionCoordinator::create(*m->services, m->identity, sessionCfg, m->admission.get(), m.get());
    if (!coordinator)
        throw std::runtime_error("sessions: " + coordinator.error().message());
    m->sessions = std::move(coordinator).value();
    m->listed.name = m->server->config().name;
    m->listed.description = m->server->config().description;
    m->listed.capacity = m->server->config().max_players;
    Impl *self = m.get();
    m->players.coordinator = m->sessions.get();
    m->players.notify = [self](const std::string &s, const std::string &t) { self->notify(s, t); };
    m->sessions->set_error_sink([](std::string_view what) {
        std::cout << "{\"event\":\"session_warning\",\"message\":\"" << jsonEscape(what) << "\"}\n";
    });

    if (auto st = gp::bind_gameplay(*m->resources, *m->services, {&m->identity, m->sessions.get()}); !st)
        throw std::runtime_error("bind: " + st.message());
    // After binding: route events to resources and to players' notices.
    m->services->set_event_sink([self](std::string_view e, const Value &p) { self->observe(e, p); });
    m->sessions->set_event_sink([self](std::string_view e, const Value &p) { self->observe(e, p); });
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    m->capabilities = GameplayCapabilities::open(
        cfg, dir, *m->db, *m->services, *m->sessions, *m->resources, sc.characters.server_id,
        [self](const std::string &s, std::string t) {
            const bool respawn = self->respawnNotice(t) && t.find("\"revived\":true") == std::string::npos;
            self->queueStructuredNotice(s, "gameplay.capability", std::move(t));
            if (respawn) self->starterWeaponsRespawn(s);  // 0.2.43: after player.respawned (server/starter_weapons.hpp)
        }, lookup, visible);
    // Combat takes part only where the games show the server's health (the online profile; audit 0.2.40 S1).
    m->capabilities->setHealthShown(m->ui.name == "online");
    if (m->ui.name != "online" && boolean(field(cfg, "vitals"), "observe_native_deaths", false))
        throw std::runtime_error("[vitals] observe_native_deaths=true requires [ui] profile=online for native health observations");
    if (m->capabilities->downedMode()) {
        if (m->ui.name != "online")
            throw std::runtime_error("[vitals] on_death=downed requires [ui] profile=online for native health observations");
        if (!m->startListed || std::find(m->startList.begin(), m->startList.end(), "gameplay.lifecycle") != m->startList.end())
            throw std::runtime_error("[vitals] on_death=downed requires an explicit resource start list without gameplay.lifecycle (use start-)");
    }
    // PvP protection (0.2.43): only where the menu policy's "pvp_protection" feature allows it for the player.
    m->capabilities->setPvpAllowed([self](const std::string &s) { return self->menuFor(s).allowed(menupolicy::Feature::pvp_protection); });
    m->capabilities->setFlightAllowed([self](const std::string &s) {
        // Use the effective policy already sent for this admission. Avoid querying
        // the role store for every bike on every replication pass.
        const auto it = self->menuSent.find(s);
        return it != self->menuSent.end() && it->second.allowed(menupolicy::Feature::special_vehicles);
    });
    // Combat: a character's home is one of the safe points it may respawn at (the nearest wins).
    m->capabilities->setHomeLookup([self](const std::string &s) -> std::optional<Pose> {
        const auto character = self->sessions->active_character(s);
        if (!character) return std::nullopt;
        const auto it = self->characterSpawns.find(character.value());
        return it == self->characterSpawns.end() ? std::nullopt : std::optional<Pose>(it->second);
    });
#endif
    // Resources may message the player of a session (permission players.notify).
    (void)m->resources->register_function(
        "players.notify", "players.notify",
        [self](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            if (args.empty() || !args[0].is_map())
                return scr::Status{scr::ErrorCode::InvalidArgument, "players.notify({session = ..., text = ...})"};
            const std::string s = text(args[0], "session", ""), t = text(args[0], "text", "");
            if (s.empty() || t.empty() || t.size() > 1000)
                return scr::Status{scr::ErrorCode::InvalidArgument, "session and text (1-1000 bytes) are required"};
            self->notify(s, t);
            return Value(true);
        },
        "Sends a line of text to the player of a session");
    // SixM Online: a resource sends a UI event to one player (permission sixm.ui.send). Only names
    // in the online. namespace; the HUD
    // treats every field as untrusted. Lua tables cannot hold nil, so top-level keys listed in
    // `nulls` are sent as JSON null (online.race.checkpoint's next/after at the finish).
    auto uiSendBinding = m->resources->register_function(
        "ui.send", "sixm.ui.send",
        [self](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            constexpr scr::ErrorCode invalid = scr::ErrorCode::InvalidArgument;
            if (args.size() != 1 || !args.front().is_map())
                return scr::Status{invalid, "ui.send expects {session = string, name = \"online.…\", data = table}"};
            const Value &a = args.front();
            const std::string session = text(a, "session", ""), name = text(a, "name", "");
            const auto onlineName = [](const std::string &n) {
                constexpr std::string_view prefix = "online.";
                if (!n.starts_with(prefix) || n.size() == prefix.size() || n.size() > prefix.size() + 60) return false;
                return std::all_of(n.begin() + prefix.size(), n.end(), [](char c) {
                    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.';
                });
            };
            if (!onlineName(name))
                return scr::Status{invalid, "invalid: ui.send names must match ^online\\.[a-z0-9_.]{1,60}$"};
            if (name == "online.world_ambient")
                return scr::Status{invalid, "restricted: ambient snapshots belong to the elected host"};
            const Value &data = field(a, "data");
            const bool emptyTable = data.is_array() && data.as_array().empty();
            if (!data.is_map() && !emptyTable)
                return scr::Status{invalid, "invalid: ui.send data must be a table with string keys"};
            if (name == "online.blips") {  // server/map_places.hpp
                std::set<std::string> unknown;
                if (const auto error = mapplaces::check(data, unknown); !error.empty()) return scr::Status{invalid, "invalid: " + error};
                for (const auto &kind : unknown)
                    if (self->unknownPlaces.size() < 256 && self->unknownPlaces.insert(std::string(call.resource) + " " + kind).second)
                        self->log("map_kind_unknown", "\"resource\":\"" + jsonEscape(std::string(call.resource)) + "\",\"kind\":\"" + jsonEscape(kind) +
                                                          "\",\"message\":\"online.blips: the game has no icon of this kind and shows nothing (docs/developers/MESSAGES.md lists them)\"");
            }
            if (session.empty())
                return scr::Status{invalid, "invalid: ui.send needs a session"};
            const auto info = self->sessions->session(session);
            if (!info)
                return scr::Status{scr::ErrorCode::NotFound, "not-found: no session " + session.substr(0, 64)};
            srv::Json json = emptyTable ? srv::Json::object() : toJson(data);
            const Value &nulls = field(a, "nulls");
            if (!nulls.is_nil() && !nulls.is_array())
                return scr::Status{invalid, "invalid: ui.send nulls must be a list of keys"};
            if (nulls.is_array())
                for (const auto &k : nulls.as_array()) {
                    if (!k.is_string() || k.as_string().empty() || k.as_string().size() > 64)
                        return scr::Status{invalid, "invalid: ui.send nulls must be a list of keys"};
                    json.set(k.as_string(), srv::Json());
                }
            // A suspended session has no connection: nothing is queued and the call says so.
            if (info->state == gp::SessionState::Suspended) return Value(false);
            // Sent whole or not at all: an event over one record is dropped and logged by uiEvent.
            const bool fits = ui::eventText(name, json, true).size() <= maxText;
            self->uiEvent(session, name, std::move(json), true);
            return Value(fits);
        },
        "Sends an online.* UI event to the player of a session");
    if (!uiSendBinding) throw std::runtime_error("ui.send: " + uiSendBinding.message());
    // A monotonic server clock in milliseconds (no permission): os.time() has whole seconds only.
    auto clockBinding = m->resources->register_function(
        "time.now_ms", "",
        [self](const scr::NativeCall &, const Value::Array &) -> scr::Result<Value> { return Value(self->statusNowMs()); },
        "Milliseconds since the server started (monotonic)");
    if (!clockBinding) throw std::runtime_error("time.now_ms: " + clockBinding.message());
    // SixM Online: the realm this server declares (gameplay.toml [online] realm; "" when absent).
    auto realmBinding = m->resources->register_function(
        "online.realm", "",
        [self](const scr::NativeCall &, const Value::Array &) -> scr::Result<Value> { return Value(self->onlineRealm); },
        "The server's SixM Online realm: official, community or empty");
    if (!realmBinding) throw std::runtime_error("online.realm: " + realmBinding.message());
    // Read-only: the installed resources and their effective permissions, so an official online
    // resource can check the isolation policy it declares (permission sixm.online.policy).
    auto policyBinding = m->resources->register_function(
        "online.resources", "sixm.online.policy",
        [self](const scr::NativeCall &, const Value::Array &) -> scr::Result<Value> {
            Value::Array rows;
            for (const auto &r : self->resources->resources()) {
                Value::Array perms;
                for (const auto &p : r.permissions_effective) perms.emplace_back(p);
                rows.emplace_back(Value::Map{{"id", Value(r.id)}, {"permissions", Value(std::move(perms))}});
            }
            return Value(std::move(rows));
        },
        "Lists installed resources and their effective permissions");
    if (!policyBinding) throw std::runtime_error("online.resources: " + policyBinding.message());
    // SixM Online: where a character enters the world (its home). The server then offers that pose with
    // far placement; the game loads the area and places the character (permission sixm.online.spawn).
    auto setSpawnBinding = m->resources->register_function(
        "online.set_spawn", "sixm.online.spawn",
        [self](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            if (args.size() != 1 || !args.front().is_map()) return scr::Status{scr::ErrorCode::InvalidArgument, "online.set_spawn({character_id, x, y, z, heading})"};
            const Value &a = args.front();
            const std::string id = text(a, "character_id", "");
            auto num = [&](const char *k, double limit, float &out) {
                const Value *v = a.find(k);
                if (!v || !v->is_number() || !std::isfinite(v->as_number()) || std::abs(v->as_number()) > limit) return false;
                out = static_cast<float>(v->as_number());
                return true;
            };
            Pose p{};
            if (id.empty() || id.size() > 64 || !num("x", 1e5, p.x) || !num("y", 1e5, p.y) || !num("z", 1e4, p.z) || !num("heading", 360, p.heading))
                return scr::Status{scr::ErrorCode::InvalidArgument, "online.set_spawn: character_id and finite x, y, z, heading"};
            p.heading = normalHeading(p.heading);  // 0.2.43: a home at 270 degrees left the join stuck (shared/heading.hpp)
            if (self->characterSpawns.size() >= 100000 && !self->characterSpawns.contains(id))
                return scr::Status{scr::ErrorCode::InvalidArgument, "online.set_spawn: too many spawns"};
            self->characterSpawns[id] = p;
            return Value(true);
        },
        "Sets where a character enters the world (SixM Online home spawn)");
    if (!setSpawnBinding) throw std::runtime_error("online.set_spawn: " + setSpawnBinding.message());
    auto clearSpawnBinding = m->resources->register_function(
        "online.clear_spawn", "sixm.online.spawn",
        [self](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            if (args.size() != 1 || !args.front().is_map()) return scr::Status{scr::ErrorCode::InvalidArgument, "online.clear_spawn({character_id})"};
            return Value(self->characterSpawns.erase(text(args.front(), "character_id", "")) > 0);
        },
        "Clears a character's SixM Online spawn (back to the server spawn)");
    if (!clearSpawnBinding) throw std::runtime_error("online.clear_spawn: " + clearSpawnBinding.message());
    // 0.2.43 shared NPCs (server/npc_api.hpp, permission sixm.npcs): sites (banks, military bases) and their NPCs, the
    // same entity ids for every player; a state set here (hands up, cower, flee, dead) is applied by every game.
    {
        using E = scr::ErrorCode;
        const auto off = [] { return scr::Status{E::InvalidState, "population is off ([population] enabled = false)"}; };
        const auto entityArg = [](const Value::Array &args) -> std::uint64_t {
            if (args.size() != 1 || !args.front().is_map()) return 0;
            const Value &v = field(args.front(), "entity");
            return v.is_int() && v.as_int() > 0 ? std::uint64_t(v.as_int()) : 0;
        };
        const auto hex = [](std::uint64_t v) {
            char b[20];
            std::snprintf(b, sizeof b, "%016llX", static_cast<unsigned long long>(v));
            return std::string(b);
        };
        const auto bind = [&](const char *name, auto fn, const char *what) {
            auto st = m->resources->register_function(name, "sixm.npcs", std::move(fn), what);
            if (!st) throw std::runtime_error(std::string(name) + ": " + st.message());
        };
        bind("npcs.sites", [self, off](const scr::NativeCall &, const Value::Array &) -> scr::Result<Value> {
            if (!self->npcApi) return off();
            Value::Array rows;
            for (const auto &s : self->npcApi->npcSites()) {
                Value::Array ids;
                for (const auto id : s.npcs) ids.push_back(Value(std::int64_t(id)));
                rows.push_back(Value::map({{"name", Value(s.name)}, {"instance", Value(s.instance)}, {"x", Value(double(s.x))},
                                           {"y", Value(double(s.y))}, {"z", Value(double(s.z))}, {"radius", Value(double(s.radius))},
                                           {"active", Value(s.active)}, {"npcs", Value(std::move(ids))}}));
            }
            return Value(std::move(rows));
        }, "Lists the NPC sites (banks, bases), whether a player is near each, and their NPC entity ids");
        bind("npcs.list", [self, off, hex](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            if (!self->npcApi) return off();
            const std::string site = args.size() == 1 && args.front().is_map() ? text(args.front(), "site", "") : std::string();
            Value::Array rows;
            for (const auto &n : self->npcApi->npcList(site))
                rows.push_back(Value::map({{"entity", Value(std::int64_t(n.entity))}, {"site", Value(n.site)}, {"model", Value(hex(n.model))},
                                           {"outfit", Value(std::int64_t(n.outfit))}, {"behaviour", Value(n.behaviour)},
                                           {"state", Value(n.state)}, {"x", Value(double(n.x))}, {"y", Value(double(n.y))},
                                           {"z", Value(double(n.z))}, {"heading", Value(double(n.heading))},
                                           {"owner", Value(std::to_string(n.owner))}}));
            return Value(std::move(rows));
        }, "Lists a site's NPCs (or every site NPC): entity, model, outfit, behaviour, state, position, owning session");
        bind("npcs.set_state", [self, off, entityArg](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            if (!self->npcApi) return off();
            const auto entity = entityArg(args);
            if (!entity) return scr::Status{E::InvalidArgument, "npcs.set_state({entity = id, state = \"hands_up\"|\"cower\"|\"flee\"|\"dead\"|\"normal\"})"};
            const auto r = self->npcApi->npcSetState(entity, text(args.front(), "state", ""));
            if (!r.error.empty()) return scr::Status{E::InvalidArgument, "npcs.set_state: " + r.error};
            return Value(true);
        }, "Sets an NPC's state (hands_up, cower, flee, dead, normal); every game applies it");
        // People who drive (server/npc_drivers.hpp).
        const auto driversOff = [] { return scr::Status{E::InvalidState, "drivers are off ([population] drivers = 0)"}; };
        const auto running = [self](const std::string &resource) -> std::uint32_t {
            const auto r = self->resources->resource(resource);
            return r && (r.value().state == scr::ResourceState::Started || r.value().state == scr::ResourceState::Starting) ? r.value().starts : 0;
        };
        const auto finite = [](const Value &a, const char *k, double limit, float &out) {
            const Value *v = a.find(k);
            if (!v || !v->is_number() || !std::isfinite(v->as_number()) || std::abs(v->as_number()) > limit) return false;
            out = float(v->as_number());
            return true;
        };
        // order, speed, style, arrive_m, and `to` = {x, y, z} or `from` = session or {x, y, z}. "" or what is wrong.
        const auto driveArgs = [finite](const Value &a, const char *otherwise, NpcApi::DriveRequest &q) -> std::string {
            q.order = text(a, "order", otherwise);
            q.style = text(a, "style", "normal");
            if (a.find("speed") && !finite(a, "speed", 1000, q.speed)) return "speed is a number (m/s)";
            if (a.find("speed") && !(q.speed >= 1.f)) return "speed is 1 to 60 (m/s)";
            if (a.find("arrive_m") && !finite(a, "arrive_m", 1000, q.arriveM)) return "arrive_m is a number";
            const auto place = [&](const Value &p) { return p.is_map() && finite(p, "x", 1e5, q.x) && finite(p, "y", 1e5, q.y) && finite(p, "z", 1e4, q.z); };
            if (q.order == "to" && !place(field(a, "to"))) return "order \"to\" needs to = {x, y, z}";
            if (q.order == "flee") {
                const Value &from = field(a, "from");
                if (from.is_map() ? place(from) : false) return {};
                const std::string s = from.is_string() ? from.as_string() : std::string();
                const auto r = std::from_chars(s.data(), s.data() + s.size(), q.from);
                if (s.empty() || r.ec != std::errc{} || r.ptr != s.data() + s.size() || !q.from) return "order \"flee\" needs from = a player's session or {x, y, z}";
            }
            return {};
        };
        bind("npcs.spawn", [self, off, driversOff, running, finite, driveArgs](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            if (args.size() == 1 && args.front().is_map() && args.front().find("vehicle")) {
                const Value &a = args.front();
                if (!self->npcApi || !self->population.maxDrivers) return driversOff();
                if (a.find("site") || a.find("behaviour")) return scr::Status{E::InvalidArgument, "npcs.spawn: a driver has no site and no behaviour"};
                NpcApi::DriverSpawn q;
                q.resource = std::string(call.resource);
                q.starts = running(q.resource);
                q.vehicle = self->vehicleModelKey(text(a, "vehicle", ""));
                if (!q.vehicle) return scr::Status{E::InvalidArgument, "npcs.spawn: vehicle is a vehicle catalogue name or 16 hex digits"};
                q.model = pedModelKey(text(a, "model", ""));
                if (!q.model) return scr::Status{E::InvalidArgument, "npcs.spawn: model is 16 hex digits or a creator model name"};
                if (const Value &o = field(a, "outfit"); o.is_int()) q.outfit = std::int32_t(std::clamp<std::int64_t>(o.as_int(), 0, 4095));
                q.instance = text(a, "instance", "");
                if (!finite(a, "x", 1e5, q.x) || !finite(a, "y", 1e5, q.y) || !finite(a, "z", 1e4, q.z))
                    return scr::Status{E::InvalidArgument, "npcs.spawn: finite x, y, z are required"};
                if (a.find("heading") && !finite(a, "heading", 720, q.heading)) return scr::Status{E::InvalidArgument, "npcs.spawn: heading in degrees"};
                if (const auto wrong = driveArgs(a, "stop", q.drive); !wrong.empty()) return scr::Status{E::InvalidArgument, "npcs.spawn: " + wrong};
                const auto r = self->npcApi->npcDriver(q);
                if (!r.error.empty()) return scr::Status{E::InvalidState, "npcs.spawn: " + r.error};
                return Value(std::int64_t(r.entity));
            }
            if (!self->npcApi) return off();
            if (args.size() != 1 || !args.front().is_map())
                return scr::Status{E::InvalidArgument, "npcs.spawn({site, model, x, y, z, heading, behaviour, outfit}) or, for a driver, "
                                                       "({vehicle, model, x, y, z, heading, order, ...})"};
            const Value &a = args.front();
            NpcApi::SpawnRequest q;
            q.site = text(a, "site", "");
            q.model = pedModelKey(text(a, "model", ""));
            q.behaviour = text(a, "behaviour", "stand");
            if (const Value &o = field(a, "outfit"); o.is_int()) q.outfit = std::int32_t(std::clamp<std::int64_t>(o.as_int(), 0, 4095));
            const auto num = [&](const char *k, double limit, float &out) {
                const Value *v = a.find(k);
                if (!v || !v->is_number() || !std::isfinite(v->as_number()) || std::abs(v->as_number()) > limit) return false;
                out = float(v->as_number());
                return true;
            };
            if (!num("x", 1e5, q.x) || !num("y", 1e5, q.y) || !num("z", 1e4, q.z)) 
                return scr::Status{E::InvalidArgument, "npcs.spawn: finite x, y, z are required"};
            if (a.find("heading") && !num("heading", 720, q.heading)) return scr::Status{E::InvalidArgument, "npcs.spawn: heading in degrees"};
            if (!q.model) return scr::Status{E::InvalidArgument, "npcs.spawn: model is 16 hex digits or a creator model name"};
            const auto r = self->npcApi->npcSpawn(q);
            if (!r.error.empty()) return scr::Status{E::InvalidState, "npcs.spawn: " + r.error};
            return Value(std::int64_t(r.entity));
        }, "Adds an NPC at an active site (shared with every player); it goes when the site deactivates. With vehicle: a person at "
           "the wheel of that car, who drives as ordered (npcs.drive)");
        bind("npcs.drive", [self, driversOff, entityArg, driveArgs](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            if (!self->npcApi || !self->population.maxDrivers) return driversOff();
            const auto entity = entityArg(args);
            if (!entity) return scr::Status{E::InvalidArgument, "npcs.drive({entity, order = \"to\"|\"wander\"|\"flee\"|\"stop\", to, from, speed, style, arrive_m})"};
            NpcApi::DriveRequest q;
            if (const auto wrong = driveArgs(args.front(), "", q); !wrong.empty()) return scr::Status{E::InvalidArgument, "npcs.drive: " + wrong};
            for (const auto &d : self->npcApi->npcDrivers())
                if (d.entity == entity && d.resource != call.resource) return scr::Status{E::InvalidState, "npcs.drive: another resource's driver"};
            const auto r = self->npcApi->npcDrive(entity, q);
            if (!r.error.empty()) return scr::Status{E::InvalidState, "npcs.drive: " + r.error};
            return Value(true);
        }, "Tells one of this resource's drivers what to do: to (a place), wander, flee (from a player or a place) or stop");
        bind("npcs.drivers", [self, hex, entityArg](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            const auto entity = entityArg(args);
            Value::Array rows;
            if (self->npcApi)
                for (const auto &d : self->npcApi->npcDrivers()) {
                    if (d.resource != call.resource || (entity && d.entity != entity)) continue;
                    rows.push_back(Value::map({{"entity", Value(std::int64_t(d.entity))}, {"vehicle", Value(hex(d.vehicle))}, {"model", Value(hex(d.model))},
                                               {"order", Value(d.order)}, {"instance", Value(d.instance)}, {"x", Value(double(d.x))}, {"y", Value(double(d.y))},
                                               {"z", Value(double(d.z))}, {"heading", Value(double(d.heading))}, {"speed", Value(double(d.speed))},
                                               {"owner", Value(d.owner ? std::to_string(d.owner) : std::string())}, {"taken", Value(d.taken)},
                                               {"wrecked", Value(d.wrecked)}}));
                }
            return Value(std::move(rows));
        }, "This resource's drivers (or the one named by entity): where each is, its speed and order, the session whose game runs it "
           "(\"\": nobody near, it stands)");
        bind("npcs.remove", [self, off, entityArg](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            if (!self->npcApi) return off();
            const auto entity = entityArg(args);
            if (!entity) return scr::Status{E::InvalidArgument, "npcs.remove({entity = id})"};
            return Value(self->npcApi->npcRemove(entity).error.empty());
        }, "Removes a site NPC now (a fixed one returns when the site activates again)");
        // Street business (online.underworld). The session is a playing one's number; the world answers from its own state.
        const auto sessionArg = [](const Value::Array &args) -> std::uint64_t {
            const std::string s = args.size() == 1 && args.front().is_map() ? text(args.front(), "session", "") : std::string();
            std::uint64_t n{};
            const auto r = std::from_chars(s.data(), s.data() + s.size(), n);
            return r.ec == std::errc{} && r.ptr == s.data() + s.size() ? n : 0;
        };
        bind("npcs.near", [self, off, hex, sessionArg](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            if (!self->npcApi) return off();
            const auto session = sessionArg(args);
            const Value *r = session ? args.front().find("radius") : nullptr;
            const double radius = r && r->is_number() ? r->as_number() : 0;
            if (!session || !(radius >= 1 && radius <= 30)) return scr::Status{E::InvalidArgument, "npcs.near({session, radius = 1-30})"};
            Value::Array rows;
            for (const auto &n : self->npcApi->npcNear(session, float(radius)))
                rows.push_back(Value::map({{"entity", Value(std::int64_t(n.entity))}, {"model", Value(hex(n.model))}, {"x", Value(double(n.x))},
                                           {"y", Value(double(n.y))}, {"z", Value(double(n.z))}, {"distance", Value(double(n.distance))}}));
            return Value(std::move(rows));
        }, "Living, calm shared pedestrians within radius (1-30 m) of a player, nearest first, at most 8");
        bind("npcs.street_car", [self, off, hex, sessionArg](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            if (!self->npcApi) return off();
            const auto session = sessionArg(args);
            if (!session) return scr::Status{E::InvalidArgument, "npcs.street_car({session})"};
            const auto car = self->npcApi->npcStreetCar(session);
            if (!car) return Value();
            std::string name;
#if defined(SIXM_GAMEPLAY_CAPABILITIES) && defined(SIXM_GAMEPLAY_VEHICLES)
            if (self->capabilities)
                for (const auto &[n, model] : self->capabilities->vehicles().catalogue().models)
                    if (model.key == car->model) { name = n; break; }
#endif
            return Value::map({{"entity", Value(std::int64_t(car->entity))}, {"key", Value(hex(car->model))}, {"model", Value(name)},
                               {"parked", Value(car->parked)}, {"x", Value(double(car->x))}, {"y", Value(double(car->y))},
                               {"z", Value(double(car->z))}, {"heading", Value(double(car->heading))}, {"speed", Value(double(car->speed))}});
        }, "The shared street car (traffic or parked) a player drives now, with its catalogue model name (\"\": not in the catalogue); nil "
           "otherwise. Garage, dealer and spawned cars are never street cars");
        bind("npcs.take_car", [self, off, entityArg, sessionArg](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            if (!self->npcApi) return off();
            const auto entity = entityArg(args);
            const auto session = sessionArg(args);
            if (!entity || !session) return scr::Status{E::InvalidArgument, "npcs.take_car({session, entity})"};
            return Value(self->npcApi->npcTakeCar(session, entity).error.empty());
        }, "Takes the street car a player drives (sold): true once; it leaves the street for everyone when nobody sits in it");
    }
    m->ambientPose = lookup;
    // 0.2.46 press-E prompts and what people do when spoken to (server/interact.hpp, permission sixm.interact).
    {
        interact::Hooks hooks;
        hooks.player = [self](const std::string &s) -> std::optional<interact::Where> {
            if (!self->ambientPose || !self->sessions->active_character(s)) return std::nullopt;
            const auto p = self->ambientPose(s);
            if (!p) return std::nullopt;
            std::string instance;
#ifdef SIXM_GAMEPLAY_CAPABILITIES
            if (self->capabilities) instance = self->capabilities->instanceOf(s);
#endif
            return interact::Where{p->pose.x, p->pose.y, p->pose.z, std::move(instance), p->speedMps};
        };
        hooks.able = [self](const std::string &s) {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
            return !self->capabilities || !self->capabilities->dead(s);
#else
            return true;
#endif
        };
        hooks.entityOf = [self](const std::string &s) -> std::uint64_t {
            const auto p = self->ambientPose ? self->ambientPose(s) : std::nullopt;
            return p ? p->entity : 0;
        };
        hooks.character = [self](const std::string &s) -> std::string {
            const auto c = self->sessions->active_character(s);
            return c ? std::string(c.value()) : std::string{};
        };
        hooks.npc = [self](std::uint64_t entity) -> std::optional<interact::Where> {
            const auto n = self->npcApi ? self->npcApi->npcWitness(entity) : std::nullopt;
            if (!n || !n->alive) return std::nullopt;
            return interact::Where{n->x, n->y, n->z, n->instance};
        };
        hooks.running = [self](const std::string &resource) -> std::uint32_t {
            const auto r = self->resources->resource(resource);
            return r && (r.value().state == scr::ResourceState::Started || r.value().state == scr::ResourceState::Starting) ? r.value().starts : 0;
        };
        hooks.notice = [self](const std::string &s, const char *name, Value v) { self->uiEvent(s, name, toJson(v), true); };
        hooks.used = [self](Value v) { self->resources->emit("interact.used", v); };
        m->interact = std::make_unique<interact::Book>(std::move(hooks));
        using E = scr::ErrorCode;
        const auto bind = [&](const char *name, auto fn, const char *what) {
            auto st = m->resources->register_function(name, "sixm.interact", std::move(fn), what);
            if (!st) throw std::runtime_error(std::string(name) + ": " + st.message());
        };
        const auto sessionOf = [](const Value::Array &args) { return args.size() == 1 ? text(args.front(), "session", "") : std::string(); };
        bind("interact.show", [self, sessionOf](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = sessionOf(args);
            if (session.empty()) return scr::Status{E::InvalidArgument, "interact.show({session, id, options, entity | player | x, y, z | models})"};
            std::string error;
            auto prompt = interact::parse(args.front(), error);
            if (!prompt) return scr::Status{E::InvalidArgument, "interact.show: " + error};
            const auto r = self->interact->show(std::string(call.resource), session, std::move(*prompt));
            if (!r.error.empty()) return scr::Status{E::InvalidState, "interact.show: " + r.error};
            return Value(r.ok);
        }, "Shows a player the press-E prompt at an NPC, a player, a place or an object, or replaces the one with this id. false: their client "
           "is too old, or they or the target are not there");
        bind("interact.hide", [self, sessionOf](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = sessionOf(args);
            if (session.empty()) return scr::Status{E::InvalidArgument, "interact.hide({session, id})"};
            return Value(self->interact->hide(std::string(call.resource), session, text(args.front(), "id", "")));
        }, "Takes a prompt away (without an id: every prompt of this resource); true when it was shown");
        bind("interact.supported", [self, sessionOf](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = sessionOf(args);
            if (session.empty()) return scr::Status{E::InvalidArgument, "interact.supported({session})"};
            return Value(self->interact->client(session));
        }, "Whether that player's client draws prompts");
        bind("interact.page_key", [self, sessionOf](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = sessionOf(args), page = session.empty() ? std::string() : text(args.front(), "page", "");
            if (page.empty()) return scr::Status{E::InvalidArgument, "interact.page_key({session, page})"};
            const auto key = self->interact->pageKey(session, page);
            return key.empty() ? Value() : Value(key);
        }, "The key that opens a server page on that player's PC (\"F4\"), nil when it is not known or the page has none");
        bind("interact.react", [self, sessionOf](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = sessionOf(args), kind = session.empty() ? std::string() : text(args.front(), "kind", "");
            const Value entity = session.empty() ? Value() : field(args.front(), "entity");
            if (!entity.is_int() || entity.as_int() <= 0 ||
                std::find(interact::reactKinds.begin(), interact::reactKinds.end(), kind) == interact::reactKinds.end())
                return scr::Status{E::InvalidArgument, "interact.react({session, entity, kind = \"greet\"|\"nod\"|\"refuse\"|\"handover\"|\"bye\"})"};
            return Value(self->interact->react(session, std::uint64_t(entity.as_int()), kind));
        }, "An NPC turns to the player and greets, nods, refuses, hands over or says goodbye, for everyone near; false: no such NPC");
    }
    // Powers (server/powers.hpp, docs/developers/POWERS.md, permission sixm.powers): off unless [powers] enabled = true.
    {
        powers::Settings settings;
        if (const Value *t = cfg.find("powers")) {
            std::string error;
            const auto read = powers::parseSettings(*t, error);
            if (!read) throw std::runtime_error("gameplay.toml: [powers] " + error);
            settings = *read;
        }
        powers::Hooks hooks;
        hooks.character = [self](const std::string &s) -> std::string {
            const auto c = self->sessions->active_character(s);
            return c ? std::string(c.value()) : std::string{};
        };
        hooks.alive = [self](const std::string &s) {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
            return !self->capabilities || !self->capabilities->dead(s);
#else
            return true;
#endif
        };
        hooks.running = [self](const std::string &resource) -> std::uint32_t {
            const auto r = self->resources->resource(resource);
            return r && (r.value().state == scr::ResourceState::Started || r.value().state == scr::ResourceState::Starting) ? r.value().starts : 0;
        };
        hooks.notice = [self](const std::string &s, const char *name, Value v) { self->uiEvent(s, name, toJson(v), true); };
        hooks.changed = [self](Value v) { self->resources->emit("powers.changed", v); };
        if (settings.enabled) {
            std::string all;
            for (const auto &n : powers::names)
                if (settings.everyone.powers & n.bit) all += (all.empty() ? "" : ",") + std::string(n.name);
            std::cout << "{\"event\":\"powers\",\"enabled\":true,\"everyone\":\"" << all << "\",\"flight_mps\":" << settings.everyone.flightMps
                      << ",\"jump_m\":" << settings.everyone.jumpM << "}\n";
        }
        if (settings.enabled) {  // super strength
            self->playersCars = settings.strength.playersCars;
            powers::MoveHooks h;
            h.may = [self](const std::string &s) { return self->powers->can(s, power::strength); };
            h.mayPose = [self](const std::string &s) {
                return std::any_of(powers::names.begin(), powers::names.end(), [&](const auto &n) { return self->powers->can(s, power::Power(n.bit)); });
            };
            h.actor = [self](const std::string &s) { return self->powerActor(s); };
            h.flying = [self](const std::string &s) { const auto p = self->ambientPose(s); return p && p->flying; };
            h.knows = [self](const std::string &s) { return self->powers->client(s); };
            h.around = [self](const std::string &instance, float x, float y, float z, float radius) {
                std::vector<powers::Target> out;
                self->powers->forEachClient([&](const std::string &s) {
                    const auto a = self->powerActor(s);
                    if (a && a->onFoot && a->instance == instance && std::hypot(a->x - x, a->y - y, a->z - z) <= radius)
                        out.push_back({a->entity, powers::BodyKind::player, a->x, a->y, a->z, 0, 0, 0, s});
                });
                if (self->npcApi)
                    for (const auto &b : self->npcApi->npcBodies(instance, x, y, z, radius)) out.push_back(self->powerTarget(b));
                if (self->looseCars.around)
                    for (const auto &b : self->looseCars.around(instance, x, y, z, radius)) out.push_back(self->powerTarget(b));
                return out;
            };
            h.find = [self](std::uint64_t entity) -> std::optional<powers::Target> {
                auto b = self->npcApi ? self->npcApi->npcBodyOf(entity) : std::nullopt;
                if (!b && self->looseCars.find) b = self->looseCars.find(entity);
                return b ? std::optional(self->powerTarget(*b)) : std::nullopt;
            };
            h.take = [self](const std::string &s, std::uint64_t entity, std::uint32_t ms) {
                std::uint64_t session{};
                const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), session);
                if (ec != std::errc{} || end != s.data() + s.size()) return false;
                if (self->looseCars.find && self->looseCars.find(entity)) return self->looseCars.lend(session, entity, ms);
                return self->npcApi && self->npcApi->npcHand(session, entity, ms);
            };
            h.carried = [self](std::uint64_t entity, bool held) { if (self->looseCars.carried) self->looseCars.carried(entity, held); };
            h.strike = [self](const std::string &s, const std::string &victim, int damage) {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
                return !self->capabilities || self->capabilities->powerStrike(s, victim, damage);
#else
                (void)s, (void)victim, (void)damage;
                return true;
#endif
            };
            h.audience = [self](const std::string &instance, float x, float y, float z) {
                std::vector<std::string> out;
                self->powers->forEachClient([&](const std::string &s) {
                    const auto a = self->powerActor(s);
                    if (a && a->instance == instance && std::hypot(a->x - x, a->y - y, a->z - z) <= power::viewM) out.push_back(s);
                });
                return out;
            };
            h.notice = hooks.notice;
            h.landed = [self](Value v) { self->resources->emit("powers.hit", v); };
            auto zones = self->powerZones(cfg, settings);
            std::cout << "{\"event\":\"power_strength\",\"on\":" << (settings.strength.on ? "true" : "false") << ",\"players\":" << (settings.strength.players ? "true" : "false")
                      << ",\"people\":" << (settings.strength.people ? "true" : "false") << ",\"cars\":" << (settings.strength.cars ? "true" : "false")
                      << ",\"safe_zones\":" << zones.size() << "}\n";
            std::cout << "{\"event\":\"power_heat_vision\",\"on\":" << (settings.heat.on ? "true" : "false") << ",\"players\":" << (settings.heat.players ? "true" : "false")
                      << ",\"people\":" << (settings.heat.people ? "true" : "false") << ",\"cars\":" << (settings.heat.cars ? "true" : "false")
                      << ",\"damage\":" << settings.heat.damagePlayers << "}\n";
            auto beam = h;
            beam.may = [self](const std::string &s) { return self->powers->can(s, power::heat); };
            beam.landed = [self](Value v) {
                if (++self->powerHitLogs <= 200 || self->powerHitLogs % 100 == 1)
                    std::cout << "{\"event\":\"power_beam_hit\",\"session\":\"" << jsonEscape(text(v, "session", "")) << "\",\"kind\":\"" << jsonEscape(text(v, "kind", ""))
                              << "\",\"victim\":\"" << jsonEscape(text(v, "victim", "")) << "\"}\n";
                self->resources->emit("powers.hit", v);
            };
            powers::HexHooks x;
            x.street = h;
            x.street.knows = [self](const std::string &s) { return self->powers->hexClient(s); };
            x.street.audience = [self](const std::string &instance, float ax, float ay, float az) {
                std::vector<std::string> out;
                self->powers->forEachClient([&](const std::string &s) {
                    const auto a = self->powers->hexClient(s) ? self->powerActor(s) : std::nullopt;
                    if (a && a->instance == instance && std::hypot(a->x - ax, a->y - ay, a->z - az) <= hex::viewM) out.push_back(s);
                });
                return out;
            };
            x.may = [self](const std::string &s, std::uint16_t which) {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
                if (self->capabilities && self->capabilities->inArena(s)) return false;  // a game's own rules
#endif
                return self->powers->can(s, which);
            };
            x.glow = [self](const std::string &s) { return self->powers->effective(s).glow; };
            x.viewers = [self] {
                std::vector<std::string> out;
                self->powers->forEachClient([&](const std::string &s) { if (self->powers->hexClient(s)) out.push_back(s); });
                return out;
            };
            x.safe = [self](const std::string &instance, float ax, float ay, float az) { return self->moves->safe(instance, ax, ay, az); };
            x.held = [self](std::uint64_t entity) { return self->moves->holds(entity); };
            x.holding = [self](const std::string &s) { return self->moves->heldBy(s) != 0; };
            x.banish = [self](std::uint64_t entity) { return self->npcApi && self->npcApi->npcBanish(entity); };
            x.ahead = [self](const std::string &s, const std::string &instance, power::Vec to, float yaw) {
                if (self->gateAhead) self->gateAhead(s, instance, Pose{to.x, to.y, to.z, yaw});
            };
            x.changed = hooks.changed;
            const auto &hx = settings.hex;
            std::cout << "{\"event\":\"power_hex\",\"on\":" << (hx.on ? "true" : "false") << ",\"players\":" << (hx.players ? "true" : "false")
                      << ",\"people\":" << (hx.people ? "true" : "false") << ",\"cars\":" << (hx.cars ? "true" : "false")
                      << ",\"cage_players\":" << (hx.cagePlayers ? "true" : "false") << ",\"damage\":" << hx.damagePlayers << ",\"ward\":" << hx.ward << "}\n";
            m->hexes = std::make_unique<powers::HexBook>(settings.hex, std::move(x));
#ifdef SIXM_GAMEPLAY_CAPABILITIES
            if (m->capabilities)
                m->capabilities->setWard([self](const std::string &victim, int damage, const std::string &from) {
                    return self->hexes->absorb(victim, damage, from, std::uint64_t(self->statusNowMs()));
                });
#endif
            m->moves = std::make_unique<powers::MoveBook>(settings.strength, std::move(zones), std::move(h));
            m->beams = std::make_unique<powers::BeamBook>(settings.heat, std::move(beam),
                                                          [self](const std::string &instance, float x, float y, float z) { return self->moves->safe(instance, x, y, z); });
        }
        m->powers = std::make_unique<powers::Book>(std::move(settings), std::move(hooks));
        using E = scr::ErrorCode;
        const auto bind = [&](const char *name, auto fn, const char *what) {
            auto st = m->resources->register_function(name, "sixm.powers", std::move(fn), what);
            if (!st) throw std::runtime_error(std::string(name) + ": " + st.message());
        };
        const auto sessionOf = [](const Value::Array &args) { return args.size() == 1 ? text(args.front(), "session", "") : std::string(); };
        bind("powers.grant", [self, sessionOf](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = sessionOf(args);
            if (session.empty()) return scr::Status{E::InvalidArgument, "powers.grant({session, powers, look, flight_mps, jump_m, glow})"};
            std::string error;
            const auto g = powers::parse(args.front(), self->powers->settings(), error);
            if (!g) return scr::Status{E::InvalidArgument, "powers.grant: " + error};
            return Value(self->powers->grant(std::string(call.resource), session, *g, std::uint64_t(self->statusNowMs())));
        }, "Gives a player powers (\"flight\", \"jump\", \"strength\", \"heat_vision\", \"bolt\", \"ward\", \"cage\", \"gate\", \"storm\", \"banish\") in place of what this resource gave before. false: [powers] is off, their client is too "
           "old, or they are not in the world");
        bind("powers.revoke", [self, sessionOf](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = sessionOf(args);
            if (session.empty()) return scr::Status{E::InvalidArgument, "powers.revoke({session, powers})"};
            std::string error;
            std::uint16_t which = 0;
            if (const Value list = field(args.front(), "powers"); !list.is_nil() && (!powers::detail::powersList(list, which, error) || !which))
                return scr::Status{E::InvalidArgument, "powers.revoke: powers is a list of " + powers::detail::list()};
            return Value(self->powers->revoke(std::string(call.resource), session, which, std::uint64_t(self->statusNowMs())));
        }, "Takes powers this resource gave (without a list: all of them); true when it had given any");
        bind("powers.get", [self, sessionOf](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = sessionOf(args);
            if (session.empty()) return scr::Status{E::InvalidArgument, "powers.get({session})"};
            const auto g = self->powers->effective(session);
            Value::Array list;
            for (const auto &n : powers::names)
                if (g.powers & n.bit) list.emplace_back(std::string(n.name));
            return Value::map({{"powers", Value(std::move(list))}, {"look", Value(std::string(powers::looks[g.look]))}, {"flight_mps", Value(g.flightMps)},
                               {"jump_m", Value(g.jumpM)}, {"glow", Value(hex::glowText(g.glow))}});
        }, "What a player has from every resource and [powers] everyone: {powers, look, flight_mps, jump_m, glow}");
        bind("powers.supported", [self, sessionOf](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = sessionOf(args);
            if (session.empty()) return scr::Status{E::InvalidArgument, "powers.supported({session})"};
            const Value which = field(args.front(), "power");
            if (which.is_nil()) return Value(self->powers->client(session));
            const std::uint16_t bit = which.is_string() ? powers::bitOf(which.as_string()) : std::uint16_t(0);
            if (!bit) return scr::Status{E::InvalidArgument, "powers.supported: power is one of " + powers::detail::list()};
            return Value((bit & self->powers->settings().allow) != 0 && (bit & power::hexPowers ? self->powers->hexClient(session) : self->powers->client(session)));
        }, "Whether that player can have powers: [powers] is on and their client knows them. With power = \"bolt\": that one, here and by their client");
        bind("powers.enabled", [self](const scr::NativeCall &, const Value::Array &) -> scr::Result<Value> {
            return Value(self->powers->settings().enabled);
        }, "Whether powers are on on this server: [powers] enabled in gameplay.toml");
    }
    // SixM Arcade (docs/developers/ARENA.md, permission sixm.arena): off unless [arena] enabled = true.
    {
        const auto settings = arena::Settings::parse(cfg.find("arena"));
        arena::ServiceHost h;
#ifdef SIXM_GAMEPLAY_CAPABILITIES
        m->capabilities->arenaHost(h);
#else
        if (settings.enabled) throw std::runtime_error("gameplay.toml: [arena] this server is built without instances and health");
#endif
        h.now = [self] { return self->statusNowMs(); };
        h.running = [self](const std::string &resource) -> std::uint32_t {
            const auto r = self->resources->resource(resource);
            return r && (r.value().state == scr::ResourceState::Started || r.value().state == scr::ResourceState::Starting) ? r.value().starts : 0;
        };
        h.seen = [self](const std::string &s) -> std::optional<arena::Seen> {
            if (!self->arenaWorld.seen || !self->sessions->active_character(s)) return std::nullopt;
#ifdef SIXM_GAMEPLAY_CAPABILITIES
            if (self->capabilities && self->capabilities->dead(s)) return std::nullopt;
#endif
            return self->arenaWorld.seen(s);
        };
        h.stand = [self](const std::string &s, const arena::Where &at) {
            if (self->arenaWorld.stand) self->arenaWorld.stand(s, Pose{at.at.x, at.at.y, normalHeading(at.heading), at.at.z});
        };
        h.watch = [self](const std::string &s, const std::string &target) {
            if (self->arenaWorld.watch) self->arenaWorld.watch(s, target);
        };
        h.notice = [self](const std::string &s, std::string text) { self->queueStructuredNotice(s, "sixm.arena", std::move(text)); };
        h.emit = [self](std::string_view name, const Value &v) { self->resources->emit(name, v); };
        h.tell = [self](const std::string &s, std::string text) { self->uiEvent(s, "online.notify", toJson(Value::map({{"text", Value(std::move(text))}})), true); };
        h.entity = [self] { return self->arenaWorld.entity ? self->arenaWorld.entity() : 0; };
        h.show = [self](const arena::ServiceHost::Puppet &q) { if (self->arenaWorld.show) self->arenaWorld.show(q); };
        h.hide = [self](const arena::ai::Member &m) {
            if (self->arenaWorld.hide) self->arenaWorld.hide(m);
#ifdef SIXM_GAMEPLAY_CAPABILITIES
            if (self->capabilities) self->capabilities->forgetAi(m.session);
#endif
        };
        // What people wear is known to a game from online.creator's list; the AI players' clothes come the same way.
        h.dress = [self](const std::string &viewer, const std::vector<arena::ServiceHost::Dressed> &all) {
            Value::Array list;
            for (const auto &d : all)
                list.push_back(Value::map({{"session", Value(std::to_string(d.session))}, {"entity", Value(std::to_string(d.entity))},
                                           {"model_key", Value(std::string(d.look ? d.look->key : ""))},
                                           {"outfit", Value(std::string(d.look ? d.look->outfit : ""))}}));
            self->uiEvent(viewer, "online.outfits", toJson(Value::map({{"full", Value(false)}, {"outfits", Value(std::move(list))}})), true);
        };
        m->arenas = std::make_unique<arena::Service>(settings, std::move(h));
        m->arenas->bind(*m->resources);
#ifdef SIXM_GAMEPLAY_CAPABILITIES
        if (settings.enabled) m->capabilities->setArenas(m->arenas.get());
#endif
        if (settings.enabled) std::cout << "{\"event\":\"arenas\",\"enabled\":true,\"max\":" << settings.maxArenas << "}\n";
    }
    // Skyhook hoverbikes (docs/developers/HOVERBIKE.md, permission sixm.hoverbike): off unless [hoverbike] enabled = true.
    {
        hover::Settings settings;
        if (const Value *t = cfg.find("hoverbike")) {
            std::string error;
            const auto read = hover::parseSettings(*t, error);
            if (!read) throw std::runtime_error("gameplay.toml: [hoverbike] " + error);
            settings = *read;
        }
        if (settings.enabled) {
            if (settings.safeSpawnM > 0)
                for (const Value *list : {&field(field(cfg, "vitals"), "spawn_points"), &field(field(cfg, "combat"), "respawn_points")})
                    if (list->is_array())
                        for (const auto &p : list->as_array()) {
                            const Value &x = field(p, "x"), &y = field(p, "y"), &z = field(p, "z");
                            if (x.is_number() && y.is_number() && z.is_number())
                                settings.safe.push_back({x.as_number(), y.as_number(), z.as_number(), settings.safeSpawnM});
                        }
#ifdef SIXM_GAMEPLAY_CAPABILITIES
            if (m->capabilities) m->capabilities->setHoverbikes(settings.grantFlags(), static_cast<std::uint8_t>(settings.topSpeed), settings.maxBikes);
#endif
            hover::Hooks h;
            h.rider = [self](const std::string &s) -> std::optional<hover::Rider> {
                if (!self->hoverWorld.rider || !self->sessions->active_character(s)) return std::nullopt;
#ifdef SIXM_GAMEPLAY_CAPABILITIES
                if (self->capabilities && self->capabilities->dead(s)) return std::nullopt;
#endif
                auto r = self->hoverWorld.rider(s);
                if (r) r->rttMs = std::uint32_t(self->playerStatus.ping(s, self->statusNowMs()).value_or(0));
                return r;
            };
            h.marks = [self](const std::string &instance, double agoMs) { return self->hoverWorld.marks ? self->hoverWorld.marks(instance, agoMs) : std::vector<hover::Mark>{}; };
            h.audience = [self](const std::string &instance, const hover::Vec &at, double radius) {
                return self->hoverWorld.audience ? self->hoverWorld.audience(instance, at, radius) : std::vector<std::string>{};
            };
            h.strike = [self](const std::string &s, const std::string &victim, int damage) {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
                return !self->capabilities || self->capabilities->powerStrike(s, victim, damage, "rocket");
#else
                (void)s, (void)victim, (void)damage;
                return true;
#endif
            };
            h.notice = [self](const std::string &s, const char *name, Value v) { self->uiEvent(s, name, toJson(v), true); };
            h.emit = [self](const char *name, Value v) { self->resources->emit(name, v); };
            // The street's cars and people, the way super strength reaches them (above), also on a server without powers.
            h.street.actor = [self](const std::string &s) { return self->powerActor(s); };
            h.street.knows = [self](const std::string &s) {
                return (self->hoverWorld.client && self->hoverWorld.client(s)) || (self->powers && self->powers->settings().enabled && self->powers->client(s));
            };
            h.street.around = [self](const std::string &instance, float x, float y, float z, float radius) {
                std::vector<powers::Target> out;
                if (self->npcApi)
                    for (const auto &b : self->npcApi->npcBodies(instance, x, y, z, radius))
                        if (!self->moves || !self->moves->holds(b.entity)) out.push_back(self->powerTarget(b));
                return out;
            };
            h.street.find = [self](std::uint64_t entity) -> std::optional<powers::Target> {
                const auto b = self->npcApi ? self->npcApi->npcBodyOf(entity) : std::nullopt;
                return b ? std::optional(self->powerTarget(*b)) : std::nullopt;
            };
            h.street.take = [self](const std::string &s, std::uint64_t entity, std::uint32_t ms) {
                std::uint64_t session{};
                const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), session);
                return ec == std::errc{} && end == s.data() + s.size() && self->npcApi && self->npcApi->npcHand(session, entity, ms);
            };
            h.street.audience = [self](const std::string &instance, float x, float y, float z) {
                std::vector<std::string> out;
                if (self->powers && self->powers->settings().enabled)
                    self->powers->forEachClient([&](const std::string &s) {
                        const auto a = self->powerActor(s);
                        if (a && a->instance == instance && std::hypot(a->x - x, a->y - y, a->z - z) <= power::viewM) out.push_back(s);
                    });
                return out;
            };
            h.crime = [self](const std::string &s, const std::string &instance, const hover::Vec &at) {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
                if (self->capabilities) self->capabilities->explosionSeen(s, instance, float(at.x), float(at.y), float(at.z));
#else
                (void)s, (void)instance, (void)at;
#endif
            };
            std::cout << "{\"event\":\"hoverbike\",\"enabled\":true,\"top_speed_mps\":" << settings.topSpeed << ",\"max_bikes\":" << settings.maxBikes << ",\"rockets\":"
                      << (settings.rockets ? settings.rocketCount : 0) << ",\"flares\":" << (settings.flares ? settings.flareCount : 0) << ",\"damage_players\":" << settings.damagePlayers
                      << ",\"street_cars\":" << (settings.streetCars ? "true" : "false") << ",\"street_people\":" << (settings.streetPeople ? "true" : "false")
                      << ",\"safe_zones\":" << settings.safe.size() << "}\n";
            m->hoverbikes = std::make_unique<hover::RocketBook>(std::move(settings), std::move(h));
        }
        const auto bind = [&](const char *name, auto fn, const char *what) {
            auto st = m->resources->register_function(name, "sixm.hoverbike", std::move(fn), what);
            if (!st) throw std::runtime_error(std::string(name) + ": " + st.message());
        };
        bind("hoverbike.enabled", [self](const scr::NativeCall &, const Value::Array &) -> scr::Result<Value> { return Value(self->hoverbikes != nullptr); },
             "Whether hoverbikes are on on this server: [hoverbike] enabled in gameplay.toml");
        bind("hoverbike.status", [self](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = args.size() == 1 ? text(args.front(), "session", "") : std::string();
            if (session.empty()) return scr::Status{scr::ErrorCode::InvalidArgument, "hoverbike.status({session})"};
            if (!self->hoverbikes || !self->hoverWorld.rider) return Value();
            const auto r = self->hoverWorld.rider(session);
            if (!r) return Value();
            const auto left = self->hoverbikes->left(session, std::uint64_t(self->statusNowMs()));
            return Value::map({{"entity", Value(std::int64_t(r->bike))}, {"rockets", Value(std::int64_t(left.rockets))}, {"flares", Value(std::int64_t(left.flares))}});
        }, "The hoverbike a player rides now and what is left on it: {entity, rockets, flares}; nil when they ride none");
        bind("hoverbike.refill", [self](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = args.size() == 1 ? text(args.front(), "session", "") : std::string();
            const auto count = [&](const char *key, std::optional<int> &out) {
                const Value &v = args.size() == 1 ? field(args.front(), key) : field(Value(), key);
                if (v.is_nil()) return true;
                if (!v.is_int() || v.as_int() < 0 || v.as_int() > 200) return false;
                out = int(v.as_int());
                return true;
            };
            std::optional<int> rockets, flares;
            if (session.empty() || !count("rockets", rockets) || !count("flares", flares))
                return scr::Status{scr::ErrorCode::InvalidArgument, "hoverbike.refill({session, rockets = 0-200?, flares = 0-200?})"};
            if (!self->hoverbikes || !self->sessions->active_character(session)) return Value(false);
            return Value(self->hoverbikes->refill(session, rockets, flares, std::uint64_t(self->statusNowMs())));
        }, "Sets a player's rockets and flares (left out: full); false: hoverbikes are off or the player is not in the world");
    }
    // 0.2.43 shared robbery world state (server/robbery_world_service.hpp): the robbing player's game reports each robbery
    // fixture it changes (a case broken, loot taken, a vault door open, a charge), the server checks and keeps one state per
    // place and sends it to everyone near (robberyWorldCapability). Resources reset a place (permission sixm.robbery_world).
    if (auto rw = RobberyWorldService::configure(cfg); rw.enabled) {
        RobberyWorldService::Hooks hooks;
        hooks.where = [self](const std::string &s) -> std::optional<RobberyWorldBook::Where> {
            if (!self->ambientPose || !self->sessions->active_character(s)) return std::nullopt;
            const auto p = self->ambientPose(s);
            if (!p) return std::nullopt;
            std::string instance;
#ifdef SIXM_GAMEPLAY_CAPABILITIES
            if (self->capabilities) instance = self->capabilities->instanceOf(s);
#endif
            return RobberyWorldBook::Where{p->pose.x, p->pose.y, p->pose.z, instance, p->entity};
        };
        hooks.notice = [self](const std::string &s, const std::string &name, std::string t) { self->queueStructuredNotice(s, name, std::move(t)); };
        hooks.emit = [self](std::string_view e, const Value &p) { self->resources->emit(e, p); };
        hooks.character = [self](const std::string &s) -> std::string {
            const auto c = self->sessions->active_character(s);
            return c ? std::string(c.value()) : std::string{};
        };
        m->robberyWorld = std::make_unique<RobberyWorldService>(std::move(rw), std::move(hooks));
        std::cout << "{\"event\":\"robbery_world\",\"enabled\":true,\"fixture_models\":"
                  << m->robberyWorld->config().book.catalogue.size() << "}\n";
    }
    {
        // msix.robbery_world.reset({site = <hash number or "hex">, instance = string?}) -> sites reset;
        // msix.robbery_world.state({site, instance?}) -> {{kind, model, flags, value, x, y, z, instance}, ...}.
        const auto siteArg = [](const Value::Array &args, std::optional<std::string> &instance) -> std::optional<std::uint32_t> {
            if (args.size() != 1 || !args.front().is_map()) return std::nullopt;
            const Value *v = args.front().find("site");
            if (const Value *i = args.front().find("instance"); i && i->is_string()) instance = i->as_string();
            if (!v) return std::nullopt;
            if (v->is_int() && v->as_int() >= 0 && v->as_int() <= 0xFFFFFFFFll) return std::uint32_t(v->as_int());
            if (v->is_string()) {
                std::string h = v->as_string();
                if (h.size() > 2 && h[0] == '0' && (h[1] == 'x' || h[1] == 'X')) h = h.substr(2);
                std::uint64_t out = 0;
                if (rworld::detail::hex(h, 8, out)) return std::uint32_t(out);
            }
            return std::nullopt;
        };
        auto resetBinding = m->resources->register_function(
            "robbery_world.reset", "sixm.robbery_world",
            [self, siteArg](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
                std::optional<std::string> instance;
                const auto site = siteArg(args, instance);
                if (!site) return scr::Status{scr::ErrorCode::InvalidArgument, "robbery_world.reset expects {site = hash (number or hex), instance = string?}"};
                if (!self->robberyWorld) return Value(std::int64_t(0));
                return Value(std::int64_t(self->robberyWorld->reset(*site, instance, "resource")));
            }, "Puts a robbery place back for every player (cases whole, loot back, doors closed); site 0 resets every place. Returns "
               "how many places were reset (0 when robbery world state is off)");
        if (!resetBinding) throw std::runtime_error("robbery_world.reset: " + resetBinding.message());
        auto stateBinding = m->resources->register_function(
            "robbery_world.state", "sixm.robbery_world",
            [self, siteArg](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
                std::optional<std::string> instance;
                const auto site = siteArg(args, instance);
                if (!site) return scr::Status{scr::ErrorCode::InvalidArgument, "robbery_world.state expects {site = hash (number or hex), instance = string?}"};
                if (!self->robberyWorld) return Value(Value::Array{});
                return self->robberyWorld->state(*site, instance);
            }, "The changed fixtures of a robbery place: {kind, model, flags, value, x, y, z, instance} each");
        if (!stateBinding) throw std::runtime_error("robbery_world.state: " + stateBinding.message());
        // 0.2.43 final review: msix.robbery_world.hold({site, instance?, ms}) -> true: no idle reset of the place for ms (the
        // resource's own cooldown; 0 lifts it); msix.robbery_world.client({session}) -> whether that player's game reports
        // the fixtures it robs (robberyWorldCapability), so a robbery's take can wait for them.
        auto holdBinding = m->resources->register_function(
            "robbery_world.hold", "sixm.robbery_world",
            [self, siteArg](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
                std::optional<std::string> instance;
                const auto site = siteArg(args, instance);
                const Value *ms = site ? args.front().find("ms") : nullptr;
                if (!site || !ms || !ms->is_number() || ms->as_number() < 0 || ms->as_number() > 30.0 * 86400 * 1000)
                    return scr::Status{scr::ErrorCode::InvalidArgument, "robbery_world.hold expects {site = hash (number or hex), instance = string?, ms = 0..30 days}"};
                if (!self->robberyWorld) return Value(false);
                self->robberyWorld->hold(*site, instance, RobberyWorldService::Ms(ms->as_number()));
                return Value(true);
            }, "Keeps a robbery place as it is (no idle reset) for ms: the resource puts it back when its own cooldown ends. "
               "false when robbery world state is off");
        if (!holdBinding) throw std::runtime_error("robbery_world.hold: " + holdBinding.message());
        auto clientBinding = m->resources->register_function(
            "robbery_world.client", "sixm.robbery_world",
            [self](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
                if (args.size() != 1 || !args.front().is_map() || text(args.front(), "session", "").empty())
                    return scr::Status{scr::ErrorCode::InvalidArgument, "robbery_world.client expects {session = string}"};
                return Value(self->robberyWorld && self->robberyWorld->client(text(args.front(), "session", "")));
            }, "Whether the player's game reports the robbery fixtures it changes (false when robbery world state is off)");
        if (!clientBinding) throw std::runtime_error("robbery_world.client: " + clientBinding.message());
    }
    // Generic developer API: UI methods and events served by resources, and a store per resource
    // (msix.ui.*, msix.store.*; docs/RESOURCE_API.md).
    {
        ResourceApi::Host host;
        host.online = [self](const std::string &s) {
            auto info = self->sessions->session(s);
            return info && info->state == gp::SessionState::Active;
        };
        host.sessionOfCharacter = [self](const std::string &c) -> std::optional<std::string> {
            if (auto s = self->sessions->session_of_character(c))
                return std::string(*s);
            return std::nullopt;
        };
        host.activeSessions = [self] {
            std::vector<std::string> out;
            for (const auto &s : self->sessions->sessions())
                if (s.state == gp::SessionState::Active)
                    out.push_back(s.session_id);
            return out;
        };
        host.deliver = [self](const std::string &s, std::string t) { self->notices.push_back({s, std::move(t), {}}); };
        host.log = [](const std::string &event, const srv::Json &fields) {
            std::string body = fields.dump();
            std::cout << "{\"event\":\"" << event << "\"" << (body.size() > 2 ? "," + body.substr(1) : std::string("}")) << "\n";
        };
        m->resourceApi = ResourceApi::install(*m->resources, *m->db, ResourceApi::parseConfig(field(cfg, "resource_api")), std::move(host));
    }
    {   // Outbound HTTP (msix.http.*): permission http.request, targets in gameplay.toml [http] allow.
        HttpApi::Host host;
        host.officialRealm = m->onlineRealm == "official";
        host.log = [](const std::string &event, const srv::Json &fields) {
            std::string body = fields.dump();
            std::cout << "{\"event\":\"" << event << "\"" << (body.size() > 2 ? "," + body.substr(1) : std::string("}")) << "\n";
        };
        m->httpApi = HttpApi::install(*m->resources, HttpApi::parseConfig(field(cfg, "http"), dir), std::move(host));
    }
    auto spatialBinding = m->resources->register_function(
        "world.player_pose", "world.read",
        [lookup = std::move(lookup)](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            if (args.size() != 1 || !args.front().is_map() || text(args.front(), "session", "").empty())
                return scr::Status{scr::ErrorCode::InvalidArgument, "world.player_pose expects {session = string}"};
            auto state = lookup(text(args.front(), "session", ""));
            if (!state) return Value();
            return Value(Value::Map{{"entity", Value(std::to_string(state->entity))},
                                    {"world", Value(std::to_string(state->frame))},
                                    {"generation", Value(std::to_string(state->epoch))},
                                    {"tick", Value(std::to_string(state->tick))},
                                    {"speed_mps", Value(double(state->speedMps))},
                                    {"moving", Value(state->speedMps > 0)},
                                    {"x", Value(double(state->pose.x))}, {"y", Value(double(state->pose.y))},
                                    {"z", Value(double(state->pose.z))}, {"heading", Value(double(state->pose.heading))}});
        }, "Reads the authoritative server pose for an active connection");
    if (!spatialBinding) throw std::runtime_error("world.player_pose: " + spatialBinding.message());
    registerSoundApi(*m);
    m->visible = visible;
    auto visibleBinding = m->resources->register_function(
        "world.visible_players", "world.read",
        [visible](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            if (args.size() != 1 || !args.front().is_map() || text(args.front(), "session", "").empty())
                return scr::Status{scr::ErrorCode::InvalidArgument, "world.visible_players expects {session = string}"};
            auto peers = visible(text(args.front(), "session", ""));
            if (!peers) return Value();
            Value::Array rows;
            for (const auto &peer : *peers)
                if (!arena::ai::isId(peer.session)) rows.emplace_back(Value::Map{{"session", Value(std::to_string(peer.session))},
                                             {"player", Value(std::to_string(peer.player))},
                                             {"entity", Value(std::to_string(peer.entity))},
                                             {"visibility_generation", Value(std::to_string(peer.generation))},
                                             {"x", Value(double(peer.pose.x))}, {"y", Value(double(peer.pose.y))},
                                             {"z", Value(double(peer.pose.z))}, {"heading", Value(double(peer.pose.heading))},
                                             {"speed_mps", Value(double(peer.speedMps))}});
            return Value(std::move(rows));
        }, "Lists active remote players in the session's replicated area of interest");
    if (!visibleBinding) throw std::runtime_error("world.visible_players: " + visibleBinding.message());
    // SixM Online player list: a session's own reported round trip (permission sixm.players.status).
    auto playerStatusBinding = m->resources->register_function(
        "players.status", "sixm.players.status",
        [self](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            if (args.size() != 1 || !args.front().is_map() || text(args.front(), "session", "").empty())
                return scr::Status{scr::ErrorCode::InvalidArgument, "players.status expects {session = string}"};
            const std::string session = text(args.front(), "session", "");
            if (!self->sessions->session(session)) return Value();
            Value::Map out;
            if (const auto ping = self->playerStatus.ping(session, self->statusNowMs())) out.emplace_back(scr::MapEntry{"ping_ms", Value(*ping)});
            // Operators: the role shown as a tag in the player list and chat (server/operators.hpp).
            if (const auto info = self->sessions->session(session); info && self->operatorStore)
                if (auto role = self->operatorStore->roleOf(info->identity); !role.empty()) out.emplace_back(scr::MapEntry{"role", Value(role)});
            // Proximity voice as the server's relay sees it (docs/VOICE.md): on, off or talking; absent without voice.
            if (self->operatorHooks.voiceState)
                if (auto voice = self->operatorHooks.voiceState(session); !voice.empty()) out.emplace_back(scr::MapEntry{"voice", Value(voice)});
            return Value(std::move(out));
        }, "The player's own reported round trip in ms (ping_ms, absent when unknown), operator role (role, absent for players) "
           "and proximity voice (voice: on, off or talking; absent when the player has no voice chat)");
    if (!playerStatusBinding) throw std::runtime_error("players.status: " + playerStatusBinding.message());
    // What the account service says this player may be given here (the join token's claim "perks", server/auth.hpp).
    // Read only, from the token of this connection: it changes at the player's next join (permission sixm.players.perks).
    auto perksBinding = m->resources->register_function(
        "players.perks", "sixm.players.perks",
        [self](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            if (args.size() != 1 || !args.front().is_map() || text(args.front(), "session", "").empty())
                return scr::Status{scr::ErrorCode::InvalidArgument, "players.perks expects {session = string}"};
            const std::string session = text(args.front(), "session", "");
            if (!self->sessions->session(session)) return Value();
            Value::Map out;
            if (const auto it = self->identity.perks.find(session); it != self->identity.perks.end()) {
                out.emplace_back(scr::MapEntry{"holder", Value(it->second.holder)});
                out.emplace_back(scr::MapEntry{"badge", Value(it->second.badge)});
            }
            return Value(std::move(out));
        }, "What the SixM account service says this player may be given on this server: {holder = Unix seconds since when, badge = "
           "false when the player hides it}; {} for everyone else and on servers that are not the network's own");
    if (!perksBinding) throw std::runtime_error("players.perks: " + perksBinding.message());
    // The account id operators.toml, the console and the website name a player by ("sxm_..."; sdk#11), so a resource's
    // config can hold a staff list its owner can fill in (permission sixm.players.identity).
    auto identityBinding = m->resources->register_function(
        "players.identity", "sixm.players.identity",
        [self](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            if (args.size() != 1 || !args.front().is_map() || text(args.front(), "session", "").empty())
                return scr::Status{scr::ErrorCode::InvalidArgument, "players.identity expects {session = string}"};
            const std::string identity = self->identityOf(text(args.front(), "session", ""));
            return identity.empty() ? Value() : Value(operators::shortId(identity));
        }, "The player's SixM account id (\"sxm_...\"), as operators.toml and the console write it; on a server with other "
           "logins their identity (\"synthetic:alice\"); nil for an unknown session");
    if (!identityBinding) throw std::runtime_error("players.identity: " + identityBinding.message());
    // What the character page is held to, for resources that make characters themselves (msix.session.create_character).
    auto nameBinding = m->resources->register_function(
        "characters.check_name", "sessions.manage",
        [self](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            if (args.size() != 1 || !args.front().is_map() || !field(args.front(), "name").is_string())
                return scr::Status{scr::ErrorCode::InvalidArgument, "characters.check_name expects {name = string}"};
            const auto why = self->nameProblem(text(args.front(), "name", ""));
            if (why.code.empty()) return Value::map({{"ok", Value(true)}});
            return Value::map({{"ok", Value(false)}, {"code", Value(why.code)}, {"message", Value(why.text)}});
        }, "Whether a new character may have this name: {ok, code? = \"invalid_name\" | \"name_taken\", message?}");
    if (!nameBinding) throw std::runtime_error("characters.check_name: " + nameBinding.message());
    // Weapons and restraints per player (server/player_loadout.hpp, docs/developers/WEAPONS_AND_CONTROL.md).
    {
        using E = scr::ErrorCode;
        // Playing, connected and not in an arena (its loadout is the arena's): else the call changes nothing and says false.
        const auto there = [self](const std::string &session) {
            const auto info = self->sessions->session(session);
            return info && info->state == gp::SessionState::Active && !(self->arenas && self->arenas->inside(session));
        };
        const auto sessionOf = [](const Value::Array &args) { return args.size() == 1 && args.front().is_map() ? text(args.front(), "session", "") : std::string(); };
        const auto bind = [&](const char *name, const char *permission, auto fn, const char *what) {
            auto st = m->resources->register_function(name, permission, std::move(fn), what);
            if (!st) throw std::runtime_error(std::string(name) + ": " + st.message());
        };
        bind("weapons.give", "sixm.weapons", [self, sessionOf, there](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = sessionOf(args);
            if (session.empty()) return scr::Status{E::InvalidArgument, "weapons.give({session, weapon, ammo} or {session, weapons = {{weapon, ammo}, ...}})"};
            std::string error;
            const auto list = loadout::items(args.front(), loadout::maxGive, false, error);
            if (!list) return scr::Status{E::InvalidArgument, "weapons.give: " + error};
            if (!there(session)) return Value(false);
            const auto data = self->loadouts.give(session, *list, error);
            if (!data) return scr::Status{E::InvalidArgument, "weapons.give: " + error};
            self->uiEvent(session, "player.loadout", toJson(*data));
            return Value(true);
        }, "Gives a player weapons with exactly `ammo` rounds (without it: as the game gives them); for one they have it sets the rounds. "
           "false: they are not playing, or in an arena");
        bind("weapons.remove", "sixm.weapons", [self, sessionOf, there](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = sessionOf(args);
            if (session.empty()) return scr::Status{E::InvalidArgument, "weapons.remove({session, weapon} or {session, weapons = {\"WEAPON_PISTOL\", ...}})"};
            std::string error;
            const auto list = loadout::items(args.front(), loadout::maxTake, true, error);
            if (!list) return scr::Status{E::InvalidArgument, "weapons.remove: " + error};
            if (!there(session)) return Value(false);
            self->uiEvent(session, "player.loadout", toJson(self->loadouts.remove(session, *list)));
            return Value(true);
        }, "Takes weapons from a player");
        bind("weapons.set", "sixm.weapons", [self, sessionOf, there](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = sessionOf(args);
            if (session.empty() || !args.front().find("weapons"))
                return scr::Status{E::InvalidArgument, "weapons.set({session, weapons = {{weapon, ammo}, ...}}), {} for none"};
            std::string error;
            auto list = loadout::items(args.front(), loadout::maxGive, false, error);
            if (!list) return scr::Status{E::InvalidArgument, "weapons.set: " + error};
            if (!there(session)) return Value(false);
            const std::string resource(call.resource);
            self->starterWeaponsOff(session);
            self->uiEvent(session, "player.loadout", toJson(self->loadouts.set(session, resource, self->startsOf(resource), std::move(*list))));
            return Value(true);
        }, "Gives a player exactly these weapons and takes every other. The list is kept: it comes back after a respawn and a reconnection, "
           "give and remove change it, and starter weapons stay away, until weapons.release, or the character or this resource stops");
        bind("weapons.release", "sixm.weapons", [self, sessionOf](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = sessionOf(args);
            if (session.empty()) return scr::Status{E::InvalidArgument, "weapons.release({session})"};
            return Value(self->loadouts.release(session));
        }, "Ends a weapons.set: the player keeps what they carry, and the server's starter weapons count again from the next respawn");
        bind("weapons.list", "sixm.weapons", [self, sessionOf](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = sessionOf(args);
            if (session.empty()) return scr::Status{E::InvalidArgument, "weapons.list({session})"};
            const auto *list = self->loadouts.list(session);
            if (!list) return Value();
            Value::Array out;
            for (const auto &w : *list) {
                char hash[12];
                std::snprintf(hash, sizeof hash, "0x%08X", unsigned(w.hash));
                Value::Map one{{"weapon", Value(std::string(hash))}};
                if (w.ammo) one.push_back({"ammo", Value(*w.ammo)});
                out.emplace_back(std::move(one));
            }
            return Value(std::move(out));
        }, "The list of the player's weapons.set as give and remove left it: {{weapon = \"0x5875B5DC\", ammo}}; nil without a set. "
           "What a script decided, not what the game counts");
        bind("players.control", "sixm.players.control", [self, sessionOf, there](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = sessionOf(args);
            if (session.empty())
                return scr::Status{E::InvalidArgument, "players.control({session, pose = \"none\"|\"hands_up\"|\"cuffed\", freeze = bool, weapons = bool, vehicles = bool})"};
            std::string error;
            const auto c = loadout::control(args.front(), error);
            if (!c) return scr::Status{E::InvalidArgument, "players.control: " + error};
            if (!there(session)) return Value(false);
            const std::string resource(call.resource);
            self->controls.set(session, resource, self->startsOf(resource), *c, std::uint64_t(self->statusNowMs()));
            self->uiEvent(session, "player.control", toJson(loadout::controlData(*c)));
            self->log("player_control", "\"session\":\"" + jsonEscape(session) + "\",\"resource\":\"" + jsonEscape(resource) + "\",\"state\":" +
                                            toJson(loadout::controlData(*c)).dump());
            return Value(true);
        }, "Holds a player to a pose and a set of restraints: the whole state each time, a missing key is normal, {session} alone lets go. "
           "It lasts until the character or this resource stops. false: they are not playing, or in an arena");
        bind("players.controlled", "sixm.players.control", [self, sessionOf](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = sessionOf(args);
            if (session.empty()) return scr::Status{E::InvalidArgument, "players.controlled({session})"};
            const auto *c = self->controls.of(session);
            if (!c) return Value();
            return Value(Value::Map{{"pose", Value(c->pose)}, {"freeze", Value(c->freeze)}, {"weapons", Value(c->weapons)}, {"vehicles", Value(c->vehicles)}});
        }, "What players.control holds a player to now: {pose, freeze, weapons, vehicles}; nil when nothing does");
        bind("players.engine", "sixm.players.control", [self, sessionOf, there](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = sessionOf(args);
            const Value on = session.empty() ? Value() : field(args.front(), "on");
            if (!on.is_bool()) return scr::Status{E::InvalidArgument, "players.engine({session, on = true|false})"};
            if (!there(session)) return Value(false);
            self->uiEvent(session, "player.engine", srv::Json::object({{"on", srv::Json(on.as_bool())}}));
            return Value(true);
        }, "Starts (no key asked) or stops the engine of the vehicle a player drives; their game says why when it cannot");
    }
    // Voice channels and calls (server/voice_channels.hpp, docs/developers/VOICE_CHANNELS.md).
    {
        using E = scr::ErrorCode;
        const auto bind = [&](const char *name, auto fn, const char *what) {
            auto st = m->resources->register_function(name, "sixm.voice", std::move(fn), what);
            if (!st) throw std::runtime_error(std::string(name) + ": " + st.message());
        };
        const auto arg = [](const Value::Array &args, const char *key) { return args.size() == 1 && args.front().is_map() ? text(args.front(), key, "") : std::string(); };
        const auto named = [](const std::string &n) {
            return !n.empty() && n.size() <= 64 && n != "proximity" && std::all_of(n.begin(), n.end(), [](unsigned char c) {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == ':' || c == '-';
            });
        };
        // The relay's id of a player who is playing now; 0: nobody.
        const auto playing = [self](const std::string &session) -> Id {
            const auto info = self->sessions->session(session);
            return self->voiceChannels && info && info->state == gp::SessionState::Active ? voiceId(session) : 0;
        };
        bind("voice.join", [self, arg, named, playing](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = arg(args, "session"), channel = arg(args, "channel");
            const Value here = session.empty() ? Value() : field(args.front(), "same_instance");
            if (session.empty() || !named(channel) || !(here.is_nil() || here.is_bool()))
                return scr::Status{E::InvalidArgument, "voice.join({session, channel, same_instance = bool}): channel is 1-64 of a-z A-Z 0-9 _ . : -, not \"proximity\""};
            const Id id = playing(session);
            if (!id) return Value(false);
            std::optional<std::string> only;
            if (here.as_bool(false)) {
                only.emplace();
#ifdef SIXM_GAMEPLAY_CAPABILITIES
                if (self->capabilities) *only = self->capabilities->instanceOf(session);
#endif
            }
            const std::string resource(call.resource);
            const auto &limits = self->voiceChannels->limits();
            switch (self->voiceChannels->join(resource, self->startsOf(resource), channel, id, std::move(only))) {
            case VoiceChannels::Joined::yes: return Value(true);
            case VoiceChannels::Joined::noClient: return Value(false);
            case VoiceChannels::Joined::tooMany:
                return scr::Status{E::InvalidState, "voice.join: the player is in " + std::to_string(limits.perPlayer) + " channels already"};
            case VoiceChannels::Joined::full:
                return scr::Status{E::InvalidState, "voice.join: the channel has " + std::to_string(limits.members) + " players already"};
            default:
                return scr::Status{E::InvalidState, "voice.join: this resource has " + std::to_string(limits.perResource) + " channels already"};
            }
        }, "Puts a player into a voice channel of this resource: they hear it wherever they are, and their radio key speaks into the first one "
           "they join (voice.talk_to changes it). false: not playing, no voice chat, or a client that is too old");
        bind("voice.leave", [self, arg, named](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = arg(args, "session"), channel = arg(args, "channel");
            if (session.empty() || !named(channel)) return scr::Status{E::InvalidArgument, "voice.leave({session, channel})"};
            return Value(self->voiceChannels && self->voiceChannels->leave(std::string(call.resource), channel, voiceId(session)));
        }, "Takes a player out of a channel; true when they were in it");
        bind("voice.talk_to", [self, arg, named](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = arg(args, "session"), channel = arg(args, "channel");
            if (session.empty() || (channel != "proximity" && !named(channel)))
                return scr::Status{E::InvalidArgument, "voice.talk_to({session, channel = \"police\" or \"proximity\"})"};
            return Value(self->voiceChannels &&
                         self->voiceChannels->talkTo(std::string(call.resource), channel == "proximity" ? std::string() : channel, voiceId(session)));
        }, "Which of their channels a player's radio key speaks into; \"proximity\": none, only people nearby hear them. false: they are not in it");
        bind("voice.call", [self, arg, playing](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            const std::string a = arg(args, "a"), b = arg(args, "b");
            if (a.empty() || b.empty()) return scr::Status{E::InvalidArgument, "voice.call({a = session, b = session})"};
            const Id one = playing(a), two = playing(b);
            const std::string resource(call.resource);
            return Value(one && two && self->voiceChannels->call(resource, self->startsOf(resource), one, two));
        }, "Connects two players: the voice key also reaches the other one, wherever they are, until voice.hangup or one of them leaves "
           "(voice.call_ended). false: one is not playing, is in a call, or has a client that is too old");
        bind("voice.hangup", [self, arg](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = arg(args, "session");
            if (session.empty()) return scr::Status{E::InvalidArgument, "voice.hangup({session})"};
            return Value(self->voiceChannels && self->voiceChannels->hangUp(std::string(call.resource), voiceId(session)));
        }, "Ends the call this resource connected the player in; true when there was one");
        bind("voice.status", [self, arg](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = arg(args, "session");
            if (session.empty()) return scr::Status{E::InvalidArgument, "voice.status({session})"};
            if (!self->sessions->session(session)) return Value();
            const Id id = voiceId(session);
            Value::Map out{{"supported", Value(self->voiceChannels && self->voiceChannels->client(id))}};
            Value::Array in;
            std::string to;
            if (self->voiceChannels) {
                const auto [channels, target] = self->voiceChannels->of(std::string(call.resource), id);
                for (const auto &name : channels) in.emplace_back(name);
                to = target;
                if (const Id other = self->voiceChannels->partner(id)) out.push_back({"call", Value(std::to_string(other))});
            }
            out.push_back({"channels", Value(std::move(in))});
            out.push_back({"talks_to", Value(to.empty() ? std::string("proximity") : to)});
            return Value(std::move(out));
        }, "{supported, channels, talks_to, call?}: whether the player's client can do it, this resource's channels they are in, the one their "
           "radio key speaks into (\"proximity\": none of them), and the other player of a call; nil for an unknown session");
    }
    // Spectate (online.chat, F8 > Online > Players > Spectate): the viewer's replication follows another player, so their
    // game streams that player's surroundings and replica at any distance (permission sixm.players.spectate).
    auto spectateBinding = m->resources->register_function(
        "players.spectate", "sixm.players.spectate",
        [self](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            if (args.size() != 1 || !args.front().is_map() || text(args.front(), "session", "").empty())
                return scr::Status{scr::ErrorCode::InvalidArgument, "players.spectate expects {session = string, target = string?}"};
            if (!self->operatorHooks.spectate) return Value(false);
            const auto entity = self->operatorHooks.spectate(text(args.front(), "session", ""), text(args.front(), "target", ""));
            if (!entity) return Value(false);
            return Value(Value::Map{{"entity", Value(std::to_string(*entity))}});
        }, "Moves a player's replication interest to another player of the same instance (target), or back to their own "
           "(no target). {entity} of the target (\"0\" when cleared), or false when either is not in the world");
    if (!spectateBinding) throw std::runtime_error("players.spectate: " + spectateBinding.message());
    // Per-player permission checks from Lua (FiveM's IsPlayerAceAllowed): whether the server roles of
    // a session's identity hold a permission. Operators hold their sixm-<role> role; owners add custom
    // roles and permissions in server.toml [[roles]] (permission sixm.players.permissions).
    auto allowedBinding = m->resources->register_function(
        "players.allowed", "sixm.players.permissions",
        [self](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            constexpr scr::ErrorCode invalid = scr::ErrorCode::InvalidArgument;
            if (args.size() != 1 || !args.front().is_map())
                return scr::Status{invalid, "players.allowed expects {session = string, permission = string}"};
            const std::string session = text(args.front(), "session", ""), permission = text(args.front(), "permission", "");
            const bool name = !permission.empty() && permission.size() <= 64 && permission.front() >= 'a' && permission.front() <= 'z' &&
                              std::all_of(permission.begin(), permission.end(), [](char c) {
                                  return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
                              });
            if (session.empty() || !name)
                return scr::Status{invalid, "players.allowed: permission is 1-64 of [a-z0-9._-], starting with a letter (no wildcards)"};
            const auto info = self->sessions->session(session);
            if (!info || !self->server) return Value(false);
            return Value(self->server->access().allowed(info->identity, permission));
        }, "Whether the player of a session holds a server permission (their roles, operators included)");
    if (!allowedBinding) throw std::runtime_error("players.allowed: " + allowedBinding.message());
    // Resources raise a player's wanted level (online.robberies's alarm; permission sixm.wanted):
    // msix.combat.raise_wanted({session, level = 1-5, label}) gives it as a shared level labelled `label` (the game raises
    // its stars, the server's police come); never lowers. False when combat is off or the session is not playing.
    auto raiseWantedBinding = m->resources->register_function(
        "combat.raise_wanted", "sixm.wanted",
        [self](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            const std::int64_t level = args.size() == 1 && args.front().is_map() ? integer(args.front(), "level", 0) : 0;
            const std::string session = args.size() == 1 && args.front().is_map() ? text(args.front(), "session", "") : std::string{};
            const std::string label = args.size() == 1 && args.front().is_map() ? text(args.front(), "label", "") : std::string{};
            if (session.empty() || level < 1 || level > 5 || label.size() > 48)
                return scr::Status{scr::ErrorCode::InvalidArgument, "combat.raise_wanted expects {session = string, level = 1-5, label = string (at most 48 bytes)?}"};
            if (!self->capabilities) return Value(false);
            return Value(self->capabilities->raiseWanted(session, int(level), label));
        }, "Raises a playing session's wanted level (1-5) as a shared level labelled `label` (\"Wanted: <label>\"); never "
           "lowers. True when it has at least that level now; false when combat is off or the session is not playing");
    if (!raiseWantedBinding) throw std::runtime_error("combat.raise_wanted: " + raiseWantedBinding.message());
    // 0.2.43 robbery earnings (permission sixm.cash.claim): msix.combat.claim_cash({session, ms}) claims the session's wallet
    // rises for `ms` (at most 60000; 0 releases): each is told to resources (sixm.wallet.rise, outcome "claimed") and never
    // credited as NPC loot. online.robberies renews it every tick for a crew member inside a place being robbed.
    auto claimCashBinding = m->resources->register_function(
        "combat.claim_cash", "sixm.cash.claim",
        [self](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = args.size() == 1 && args.front().is_map() ? text(args.front(), "session", "") : std::string{};
            const std::int64_t ms = args.size() == 1 && args.front().is_map() ? integer(args.front(), "ms", -1) : -1;
            if (session.empty() || ms < 0 || ms > 60000)  // combat::CashClaims::kMaxMs
                return scr::Status{scr::ErrorCode::InvalidArgument, "combat.claim_cash expects {session = string, ms = 0-60000}"};
            if (!self->capabilities) return Value(false);
            return Value(self->capabilities->claimCash(session, std::uint64_t(ms)));
        }, "Claims a playing session's wallet rises for `ms` (0-60000; 0 releases): each is told to resources as sixm.wallet.rise "
           "(outcome \"claimed\") and never credited as NPC loot. False when combat is off or the session is not playing");
    if (!claimCashBinding) throw std::runtime_error("combat.claim_cash: " + claimCashBinding.message());
    // The F8 menu's policy per player (server/menu_policy.hpp, docs/developers/MENU_POLICY.md): what a player gets
    // (permission sixm.menu.read) and a framework's word on it (sixm.menu.manage), e.g. when it makes someone an admin.
    // msix.menu.get_policy(session) / msix.menu.set_policy(session, {enabled =, roles =, features =} | nil).
    const auto sessionArg = [](const Value::Array &args) -> std::string {
        if (args.empty()) return {};
        if (args.front().is_string()) return args.front().as_string();
        return args.front().is_map() ? text(args.front(), "session", "") : std::string{};
    };
    auto menuGet = m->resources->register_function(
        "menu.get_policy", "sixm.menu.read",
        [self, sessionArg](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = sessionArg(args);
            if (session.empty()) return scr::Status{scr::ErrorCode::InvalidArgument, "menu.get_policy(session)"};
            if (!self->sessions->session(session)) return Value();
            const auto o = self->menuOverrides.find(self->identityOf(session));
            const bool overridden = o != self->menuOverrides.end();
            return menupolicy::describe(self->menuPolicy, self->menuFor(session), self->menuRoles(session), overridden, session);
        }, "The F8 menu's policy for a player: {session, enabled, mode, features = {name = bool}, roles, overridden}; nil "
           "when the session is not playing");
    if (!menuGet) throw std::runtime_error("menu.get_policy: " + menuGet.message());
    auto menuSet = m->resources->register_function(
        "menu.set_policy", "sixm.menu.manage",
        [self, sessionArg](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            constexpr scr::ErrorCode invalid = scr::ErrorCode::InvalidArgument;
            const std::string session = sessionArg(args);
            if (session.empty()) return scr::Status{invalid, "menu.set_policy(session, {enabled = bool, roles = {...}, features = {name = bool}} | nil)"};
            const std::string identity = self->identityOf(session);
            if (identity.empty()) return scr::Status{scr::ErrorCode::NotFound, "not-found: the session is not playing"};
            const Value *t = args.size() > 1 ? &args[1] : nullptr;
            if (!t || t->is_nil()) {
                self->menuOverrides.erase(identity);
            } else {
                menupolicy::Override o;
                std::string error;
                if (!menupolicy::parseOverride(*t, o, error)) return scr::Status{invalid, "menu.set_policy: " + error};
                if (o.empty()) self->menuOverrides.erase(identity);
                else self->menuOverrides[identity] = std::move(o);
            }
            self->log("menu_override", "\"session\":\"" + jsonEscape(session) + "\",\"resource\":\"" + jsonEscape(std::string(call.resource)) +
                                           "\",\"cleared\":" + (self->menuOverrides.contains(identity) ? "false" : "true"));
            self->sendMenuPolicy(session);  // the player's game hears it at once
            return menupolicy::describe(self->menuPolicy, self->menuFor(session), self->menuRoles(session),
                                        self->menuOverrides.contains(identity), session);
        }, "Changes the F8 menu's policy for one player until cleared (nil) or the player leaves: {enabled = bool, roles = "
           "{role, ...} (held for the menu's rules), features = {name = bool}}. Returns the new policy (get_policy's shape)");
    if (!menuSet) throw std::runtime_error("menu.set_policy: " + menuSet.message());
    // [client.world] for one player (a police officer on duty without a wanted level). The game applies it; a game from
    // before 0.2.46 ignores the event.
    auto clientOptionsBinding = m->resources->register_function(
        "players.set_client_options", "sixm.players.client",
        [self, sessionArg, cfg](const scr::NativeCall &call, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = sessionArg(args);
            if (session.empty())
                return scr::Status{scr::ErrorCode::InvalidArgument, "players.set_client_options(session, {world = {name = bool}, command_keys = {X = \"command\"}} | nil)"};
            if (self->identityOf(session).empty()) return scr::Status{scr::ErrorCode::NotFound, "not-found: the session is not playing"};
            const Value over = args.size() > 1 ? args[1] : Value{};
            const auto it = self->clientOptions.find(session);
            Value event;
            try {
                event = modes::clientOptionsFor(cfg, it == self->clientOptions.end() ? Value{} : it->second, over);
            } catch (const std::runtime_error &e) {
                return scr::Status{scr::ErrorCode::InvalidArgument, std::string("players.set_client_options: ") + e.what()};
            }
            if (over.is_nil()) self->clientOptions.erase(session);
            else self->clientOptions[session] = over;
            self->uiEvent(session, "client.options", toJson(event));
            self->log("client_options", "\"session\":\"" + jsonEscape(session) + "\",\"resource\":\"" + jsonEscape(std::string(call.resource)) +
                                            "\",\"options\":" + toJson(event).dump());
            return Value(true);
        }, "Changes the options of [client.world] and [client.command_keys] for one player until they leave: {world = {wanted_level = false}, "
           "command_keys = {X = \"handsup\"}}; "
           "nil gives the server's own back. Replaces what was set before");
    if (!clientOptionsBinding) throw std::runtime_error("players.set_client_options: " + clientOptionsBinding.message());
    // [economy] game_wallet: the game's own wallet and BuckMe as its client last reported them (permission
    // sixm.players.wallet). Advisory: the player's game reports it, so never pay out from it.
    auto gameWalletBinding = m->resources->register_function(
        "players.game_wallet", "sixm.players.wallet",
        [self, sessionArg](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
            const std::string session = sessionArg(args);
            if (session.empty()) return scr::Status{scr::ErrorCode::InvalidArgument, "players.game_wallet(session)"};
            const auto it = self->walletSeen.find(session);
            if (!self->walletReports() || it == self->walletSeen.end() || !self->sessions->session(session)) return Value();
            Value::Map out{{"mode", Value(self->gameWallet)}, {"cap", Value(self->gameWalletCap)}, {"observed_ms", Value(it->second.at)},
                           {"mirror", Value(it->second.mirror)}};
            if (it->second.cash >= 0) out.push_back({"cash", Value(it->second.cash)});
            if (it->second.bank >= 0) out.push_back({"bank", Value(it->second.bank)});
            return Value(std::move(out));
        }, "The game's own pocket cash (cash) and BuckMe balance (bank) in dollars as the player's game last reported them, "
           "with observed_ms (Unix ms), mode, cap and the mirror's state; nil without a report or with [economy] game_wallet off");
    if (!gameWalletBinding) throw std::runtime_error("players.game_wallet: " + gameWalletBinding.message());
    gp::ServerCommandOptions commandOptions;
    commandOptions.backup_directory = dir / "state" / "backups";
    commandOptions.sessions = m->sessions.get();
    if (auto st = gp::register_server_commands(*m->server, *m->services, commandOptions); !st)
        throw std::runtime_error("server commands: " + st.message());
    if (auto st = srv::register_script_command(*m->server, *m->resources); !st)
        throw std::runtime_error("script command: " + st.message());
    // resource refresh / resource ensure <id> (server/resource_commands.hpp)
    if (auto st = m->server->register_command(
            {"resource update", "Resource: the server package's version of the files you did not edit (yours stay)", std::string(srv::perm::kResourcesManage),
             {srv::ArgSpec{"id", srv::ArgType::Word}}},
            [stockRules](const srv::Invoker &, const srv::CommandArgs &a) {
                const auto r = sixm::stock::updateOne(stockRules, a.text("id"));
                return r.ok ? srv::CommandResult::success(r.text) : srv::CommandResult::failure(srv::ErrorCode::InvalidArgument, r.text);
            });
        !st)
        throw std::runtime_error("resource commands: " + st.message());
    if (auto st = sixm::resources::registerCommands(*m->server, *m->resources, {m->onlineRealm == "official"}); !st)
        throw std::runtime_error("resource commands: " + st.message());
    // resource info <id> and resource watch on|off|status (hot reload while developing).
    m->watcher = std::make_unique<sixm::resources::Watcher>(
        *m->resources, sixm::resources::CommandOptions{m->onlineRealm == "official"},
        [](const std::string &resource, bool ok, const std::string &message) {
            std::cout << "{\"event\":\"resource_reload\",\"resource\":\"" << jsonEscape(resource) << "\",\"ok\":" << (ok ? "true" : "false")
                      << ",\"message\":\"" << jsonEscape(message) << "\"}\n";
        });
    if (auto st = sixm::resources::registerDevCommands(*m->server, *m->resources, *m->watcher); !st)
        throw std::runtime_error("resource commands: " + st.message());
    // operator set / remove / list (console, and the dashboard agent through the management API).
    m->operatorHost.m = self;
    m->operatorCommands = std::make_unique<operators::Commands>(*m->operatorStore, m->operatorHost);
    m->players.announce = [self](const std::string &t) { self->announceAll(t); };
    {
        const auto reg = [&](srv::CommandSpec spec, srv::CommandHandler handler) {
            if (auto st = m->server->register_command(std::move(spec), std::move(handler)); !st)
                throw std::runtime_error("operator commands: " + st.message());
        };
        reg({"operator set", "Operators: give a SixM account a role (owner, admin, developer, moderator, viewer)", "sixm.operators.manage",
             {srv::ArgSpec{"player", srv::ArgType::Word, true, "sxm_... or the name of a player on the server"},
              srv::ArgSpec{"role", srv::ArgType::Word}, srv::ArgSpec{"source", srv::ArgType::Word, false, "local (default) or website"}}},
            [self](const srv::Invoker &by, const srv::CommandArgs &a) {
                return self->changeOperator(by, a.text("player"), a.text("role"), a.text("source"), false);
            });
        reg({"operator remove", "Operators: take a SixM account's role away", "sixm.operators.manage",
             {srv::ArgSpec{"player", srv::ArgType::Word}, srv::ArgSpec{"source", srv::ArgType::Word, false, "only an entry with this source"}}},
            [self](const srv::Invoker &by, const srv::CommandArgs &a) {
                return self->changeOperator(by, a.text("player"), {}, a.text("source"), true);
            });
        reg({"operator list", "Operators: every operator with role and source, and the in-game commands", "sixm.operators.read", {}},
            [self](const srv::Invoker &, const srv::CommandArgs &) {
                std::string text;
                for (const auto &op : self->operatorStore->list())
                    text += (text.empty() ? "" : "\n") + operators::shortId(op.identity) + "  " + op.role + "  " + op.source +
                            (op.name.empty() ? "" : "  " + op.name);
                return srv::CommandResult::success(text.empty() ? "no operators (operator set <sxm_id|name> <role>)" : text, self->operatorJson());
            });
    }
    m->errors = std::make_unique<srv::ScriptingErrorForwarder>(*m->server);
    m->resources->set_observer(m->errors.get());
    m->resources->discover();
    for (const auto &d : m->resources->diagnostics())
        std::cout << "{\"event\":\"resource_problem\",\"message\":\"" << jsonEscape(d.status.message()) << "\"}\n";
    if (m->onlineRealm == "official")  // new resources this server's own files do not know yet stay off (newer_resources.hpp)
        for (const auto &o : sixm::newer::hold(*m->resources, cfg)) {
            std::cout << "{\"event\":\"resource_off\",\"resource\":\"" << jsonEscape(o.id) << "\",\"message\":\"" << jsonEscape(o.message) << "\"}\n";
            std::erase(m->startList, o.id);
        }
    if (auto st = m->server->start(); !st)
        throw std::runtime_error("server start: " + st.message());
    m->startListFrom = modeName.empty() ? "[resources] start" : "mode " + modeName;
    m->startListedResources();  // a failure is reported below with the resource's own error
    if (refresh) m->settleRefresh(*refresh);
    m->server->set_restart_handler([self](const std::string &reason) { self->scheduledRestart(reason); });
    m->syncOperatorAccess();
    std::cout << "{\"event\":\"operators\",\"count\":" << m->operatorStore->list().size() << ",\"file\":\""
              << jsonEscape(m->operatorStore->file().string()) << "\"}\n";
    std::size_t started = 0;
    std::string officialFailure;
    for (const auto &r : m->resources->resources())
        if (r.state == scr::ResourceState::Started)
            ++started;
        else if (m->startListed && r.state == scr::ResourceState::Stopped && r.last_error.empty())
            continue;  // installed, not in [resources] start: stays stopped (resource ensure starts it)
        else {
            std::cout << "{\"event\":\"resource_failed\",\"resource\":\"" << jsonEscape(r.id) << "\",\"error\":\""
                      << jsonEscape(r.last_error) << "\"}\n";
            if (r.id.starts_with("online.") && !sixm::newer::is(r.id))
                officialFailure += (officialFailure.empty() ? "" : "; ") + r.id + ": " + playerMessage(r.last_error);
        }
    // An official realm runs only with all its online resources: one that refused to start (for
    // example its isolation check found a sandbox resource) stops the server instead of leaving a
    // half-official world. The newest ones (newer_resources.hpp) only stay off.
    if (m->onlineRealm == "official" && !officialFailure.empty()) {
        std::cout << "{\"event\":\"online_realm_refused\",\"error\":\"" << jsonEscape(officialFailure) << "\"}\n";
        m->resources->stop_all();
        throw std::runtime_error("official realm: " + officialFailure);
    }
    // Permissions a resource requested and the operator did not grant: say so once, with the fix.
    for (const auto &r : m->resources->resources())
        if (r.state != scr::ResourceState::Started)
            continue;
        else if (const auto missing = sixm::resources::missingPermissionsText(r); !missing.empty())
            std::cout << "{\"event\":\"resource_permissions_missing\",\"resource\":\"" << jsonEscape(r.id) << "\",\"message\":\""
                      << jsonEscape(missing) << "\"}\n";
    // [development] watch_resources = true: hot reload from the start (never on an official realm).
    if (const Value &dev = field(cfg, "development"); dev.is_map() && field(dev, "watch_resources").as_bool(false)) {
        std::string why;
        if (m->watcher->enable(true, &why))
            std::cout << "{\"event\":\"resource_watch\",\"enabled\":true}\n";
        else
            std::cout << "{\"event\":\"warning\",\"text\":\"[development] watch_resources: " << jsonEscape(why) << "\"}\n";
    }
    m->refreshContent();
    m->contentChanged = false;  // nobody has joined yet
    m->streamChanged = false;
    std::cout << "{\"event\":\"gameplay_ready\",\"resources\":" << started << ",\"recovered_sessions\":" << m->sessions->stats().recovered
              << ",\"server_id\":\"" << jsonEscape(sc.characters.server_id) << "\"}\n";

    if (console) {
        std::thread([input = m->consoleInput] {
            platform::leaveStopToOthers();  // it outlives everything else, up to the restart of the process
            std::string line;
            while (std::getline(std::cin, line)) {
                if (line.starts_with("\xEF\xBB\xBF"))  // a byte-order mark from piped PowerShell input
                    line.erase(0, 3);
                while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
                    line.pop_back();
                std::lock_guard lock(input->mutex);
                if (input->lines.size() < 256) input->lines.push_back(line);
            }
        }).detach();
    }
    return std::unique_ptr<Gameplay>(new Gameplay(std::move(m)));
}

bool Gameplay::registerAdminCommand(const std::string &name, const std::string &description, const std::string &usage, AdminHandler handler) {
    srv::CommandSpec spec{name, description, std::string(srv::perm::kPlayersKick),
                          {srv::ArgSpec{"args", srv::ArgType::Text, false, usage}}};
    const auto st = impl_->server->register_command(std::move(spec), [handler = std::move(handler)](const srv::Invoker &, const srv::CommandArgs &a) {
        const auto r = handler(a.words("args"));
        return r.ok ? srv::CommandResult::success(r.text) : srv::CommandResult::failure(srv::ErrorCode::InvalidArgument, r.text);
    });
    return st.ok();
}

void Gameplay::setOperatorHooks(OperatorHooks hooks) { impl_->operatorHooks = std::move(hooks); }
void Gameplay::setVoiceChannels(VoiceChannels *channels) { impl_->voiceChannels = channels; }

std::string Gameplay::operatorRole(const std::string &session) const {
    const auto info = impl_->sessions->session(session);
    return info && impl_->operatorStore ? impl_->operatorStore->roleOf(info->identity) : std::string{};
}

Gameplay::Ticket Gameplay::inspectTicket(const std::string &credential) {
    if (!impl_->verifier || !credential.starts_with("sixm:"))
        return {false, "not_accepted: SixM account required"};
    auto checked = impl_->verifier->inspect(std::string_view(credential).substr(5), std::time(nullptr));
    if (!checked.ok) return {false, checked.code + ": " + checked.message};
    // Only a look: the login itself uses the token up, atomically (setConsumer above).
    const auto used = impl_->db->read<bool>([&](msix::data::Transaction &tx) -> scr::Result<bool> {
        auto row = tx.query_one("SELECT 1 FROM sixm_join_tokens WHERE jti = ?", {checked.player.jti});
        if (!row) return row.error();
        return row.value().has_value();
    });
    if (used && used.value()) return {false, "replayed: this join token was already used; get a new one"};
    return {true, {}, checked.player.sub, checked.player.jti, checked.player.exp};
}

GameplayReply Gameplay::login(const std::string &session, const std::string &credential, const std::string &address, bool secure) {
    Impl &m = *impl_;
    Bucket &b = m.buckets[session];
    if (++b.logins > m.loginAttempts) {
        ++m.counters.logins_refused;
        return {false, "rate-limited: too many login attempts"};
    }
    if (m.sessions->session(session)) {
        ++m.counters.logins_refused;
        return {false, "invalid: already logged in"};
    }
    // A011: a join token on a plain connection may have been read on the way; refuse it.
    if (credential.starts_with("sixm:") && !secure) {
        ++m.counters.logins_refused;
        m.log("login_refused", "\"session\":\"" + jsonEscape(session) + "\",\"reason\":\"insecure_connection\"");
        return {false, "insecure_connection: SixM accounts need an encrypted (TLS) connection"};
    }
    m.identity.perks.erase(session);
    m.identity.session = session;
    auto r = m.sessions->connect(session, credential, address);
    m.identity.session.clear();
    m.resources->update();
    if (!r) {
        m.identity.perks.erase(session);
        ++m.counters.logins_refused;
        std::string why = r.error().message();
        // Account refusals keep their own code first ("expired: ...", "unknown_key: ...").
        if (constexpr std::string_view pre = "unauthenticated: "; why.starts_with(pre)) {
            static const std::set<std::string> codes = {"malformed", "bad_signature", "unknown_key", "wrong_issuer", "wrong_audience",
                                                         "expired", "not_yet_valid", "replayed", "unavailable", "not_accepted"};
            const std::string rest = why.substr(pre.size());
            if (codes.count(rest.substr(0, rest.find(':'))))
                why = rest;
        }
        if (!credential.empty() && why.find(credential) != std::string::npos) why = "authentication refused";
        m.log("login_refused", "\"session\":\"" + jsonEscape(session) + "\",\"reason\":\"" + jsonEscape(why) + "\"");
        return {false, playerMessage(why)};
    }
    // Official Online runs its automatic character selection synchronously in
    // the authenticated resource update above. A failed selection has no menu
    // to unblock it. Community servers can deliberately wait for manual choice.
    if (m.onlineRealm == "official" && !m.sessions->active_character(session)) {
        ++m.counters.logins_refused;
        m.log("login_refused", "\"session\":\"" + jsonEscape(session) + "\",\"reason\":\"character_unavailable\"");
        m.identity.perks.erase(session);
        (void)m.sessions->disconnect(session, "character_unavailable", true);
        m.resources->update();
        return {false, "character_unavailable: the server could not open your character. Please rejoin."};
    }
    ++m.counters.logins;
    std::string playing;
    if (auto c = m.sessions->active_character(session))
        if (auto ch = m.services->characters().get(c.value()))
            playing = ch.value().name;
    m.log("login", "\"session\":\"" + jsonEscape(session) + "\"" +
                    (credential.starts_with("sixm:") ? ",\"identity\":\"" + jsonEscape(r.value().identity) + "\"" : "") + ",\"resumed\":" +
                       (r.value().resumed ? "true" : "false") + ",\"character\":\"" + jsonEscape(playing) + "\"");
    std::string reply = "welcome " + r.value().display_name;
    if (r.value().resumed)
        reply += " (session resumed)";
    if (!playing.empty())
        reply += "; playing " + playing;
    else
        reply += "; no character yet: characters, character-create <name>, character-select <name>";
    return {true, reply};
}

bool Gameplay::hasSelectedCharacter(const std::string &session) const {
    return bool(impl_->sessions->active_character(session));
}

bool Gameplay::supportsRuntimeAdmission() const {
#ifdef SIXM_GAMEPLAY_APPEARANCE
    return impl_->capabilities && impl_->capabilities->supportsRuntimeAdmission();
#else
    return false;
#endif
}

Id Gameplay::selectedActivation(const std::string &session) const {
#ifdef SIXM_GAMEPLAY_APPEARANCE
    if (impl_->capabilities) return impl_->capabilities->selectedActivation(session);
#endif
    return 0;
}
Id Gameplay::readySelection(const std::string &session) const {
#ifdef SIXM_GAMEPLAY_APPEARANCE
    if (impl_->capabilities) return impl_->capabilities->readySelection(session);
#endif
    return 0;
}

GameplayReply Gameplay::command(const std::string &session, const std::string &line, std::uint64_t request, Id readyFrame, Id readyEpoch, bool spawned, const Pose *spawnTarget, const ResumeWindow *resume, float admissionRadius, bool farSpawn, const std::function<bool(Pose)> &spawnClear) {
    Impl &m = *impl_;
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    // SixM Online combat reports from the game module (server/combat.cpp): hits land in bursts and a wanted level
    // changes with the game, so they have their own limits there instead of the command bucket.
    if (m.capabilities && m.capabilities->combatEnabled() && (line.starts_with("combat-hit ") || line.starts_with("combat-struck ") || line.starts_with("crime-witnessed ") || line.starts_with("wanted-observed ") || line.starts_with("combat-client ") || line.starts_with("cash-observed "))) {
        if (!m.sessions->session(session)) return {false, "no-session: log in first"};
        if (readyFrame && !spawned) return {false, "loading: join the shared world first"};
        std::vector<std::string> words;
        std::istringstream in(line);
        for (std::string w; in >> w;) {
            if (w.size() > 32 || words.size() >= 8) return {false, "invalid: command too long"};
            words.push_back(w);
        }
        // A cuffed player's hits do not count (msix.players.control{weapons = false}); one already on its way does.
        if (!words.empty() && words.front() == "combat-hit" && m.controls.harmless(session, std::uint64_t(m.statusNowMs())))
            return {false, "restrained"};
        auto reply = m.capabilities->combatCommand(session, words);
        if (!reply.ok) ++m.counters.commands_refused;
        return reply;
    }
    // Shared world v1 (feature/shared-world-v1): the game module's reports about the server's NPCs (server/combat.cpp
    // npcCommand). Fights come in bursts, so they have their own limits there instead of the command bucket.
    if (m.capabilities && m.npcApi && line.starts_with("npc-")) {
        if (!m.sessions->session(session)) return {false, "no-session: log in first"};
        if (readyFrame && !spawned) return {false, "loading: join the shared world first"};
        std::vector<std::string> words;
        std::istringstream in(line);
        for (std::string w; in >> w;) {
            if (w.size() > 32 || words.size() >= 10) return {false, "invalid: command too long"};
            words.push_back(w);
        }
        auto reply = m.capabilities->npcCommand(session, words);
        if (!reply.ok) ++m.counters.commands_refused;
        return reply;
    }
#endif
    // SixM Arcade: what a player's game says of the arena it is in (shared/arena_wire.hpp); the limit is in Service::ask.
    if (m.arenas->settings().enabled && line.starts_with(arena::wire::command)) {
        if (!m.sessions->session(session)) return {false, "no-session: log in first"};
        if (readyFrame && !spawned) return {false, "loading: join the shared world first"};
        const auto ask = arena::wire::parseAsk(line);
        const std::string why = ask ? m.arenas->ask(session, *ask) : "usage: arena-use <what> <arena> ...";
        return {why.empty(), why.empty() ? "ok" : why};
    }
    // Skyhook rockets and flares (server/hover_rockets.hpp): their cooldowns are their limit, not the command bucket.
    if (m.hoverbikes && line.starts_with("hover-use ")) {
        if (!m.sessions->session(session)) return {false, "no-session: log in first"};
        if (readyFrame && !spawned) return {false, "loading: join the shared world first"};
        std::vector<std::string> words;
        std::istringstream in(line);
        for (std::string w; in >> w;) {
            if (w.size() > 32 || words.size() >= 12) return {false, "invalid: command too long"};
            words.push_back(w);
        }
        const auto ask = hover::parseAsk(words);
        if (!ask) return {false, "usage: hover-use fire|flares|wall|down ..."};
#ifdef SIXM_GAMEPLAY_CAPABILITIES
        if (ask->kind == hover::Ask::down) return m.capabilities ? m.capabilities->hoverDown(session, ask->bike, ask->at.x, ask->at.y, ask->at.z, ask->heading) : GameplayReply{};
#endif
        const std::string why = m.hoverbikes->ask(session, *ask, std::uint64_t(m.statusNowMs()));
        if (++m.hoverLogs <= 200 || m.hoverLogs % 100 == 1)
            std::cout << "{\"event\":\"hover_use\",\"session\":\"" << jsonEscape(session) << "\",\"kind\":" << unsigned(ask->kind) << ",\"serial\":" << ask->serial
                      << ",\"refused\":\"" << why << "\",\"hits\":" << m.hoverbikes->hits << "}\n";
        return {why.empty(), why.empty() ? "ok" : why};
    }
    // Super strength (server/power_moves.hpp): its cooldowns are its limit, not the command bucket.
    if (m.moves && line.starts_with("power-use ")) {
        if (!m.sessions->session(session)) return {false, "no-session: log in first"};
        if (readyFrame && !spawned) return {false, "loading: join the shared world first"};
        std::vector<std::string> words;
        std::istringstream in(line);
        for (std::string w; in >> w;) {
            if (w.size() > 32 || words.size() >= 10) return {false, "invalid: command too long"};
            words.push_back(w);
        }
        const auto use = power::moveFromWords(words);
        if (!use) return {false, "usage: power-use <move> <flags> <serial> <x> <y> <z> <yaw> <pitch> <entity>"};
        const auto hitsBefore = m.moves->hits;
        const std::string why = m.moves->use(session, *use, std::uint64_t(m.statusNowMs()));
        if (++m.powerMoveLogs <= 200 || m.powerMoveLogs % 100 == 1)
            std::cout << "{\"event\":\"power_move\",\"session\":\"" << jsonEscape(session) << "\",\"move\":" << unsigned(use->move) << ",\"serial\":" << use->serial
                      << ",\"refused\":\"" << why << "\",\"hits_at_once\":" << m.moves->hits - hitsBefore << "}\n";
        return {why.empty(), why.empty() ? "ok" : why};
    }
    // The hexlord's powers (server/hex_powers.hpp): cooldowns, energy and the book's own limit, not the command bucket.
    if (m.hexes && line.starts_with("hex-use ")) {
        if (!m.sessions->session(session)) return {false, "no-session: log in first"};
        if (readyFrame && !spawned) return {false, "loading: join the shared world first"};
        if (!m.powers->hexClient(session)) return {false, "unsupported"};
        std::vector<std::string> words;
        std::istringstream in(line);
        for (std::string w; in >> w;) {
            if (w.size() > 32 || words.size() >= 12) return {false, "invalid: command too long"};
            words.push_back(w);
        }
        const auto ask = hex::askFromWords(words);
        if (!ask) return {false, "usage: hex-use <spell> <serial> <x> <y> <z> <yaw> <pitch> <tx> <ty> <tz> <amount>"};
        const auto hitsBefore = m.hexes->hits;
        const std::string why = m.hexes->use(session, *ask, std::uint64_t(m.statusNowMs()));
        if (++m.hexLogs <= 200 || m.hexLogs % 100 == 1)
            std::cout << "{\"event\":\"hex_use\",\"session\":\"" << jsonEscape(session) << "\",\"spell\":\"" << hex::spellNames[std::size_t(ask->spell)] << "\",\"serial\":" << ask->serial
                      << ",\"refused\":\"" << why << "\",\"hits_at_once\":" << m.hexes->hits - hitsBefore << "}\n";
        return {why.empty(), why.empty() ? "ok" : why};
    }
    // 0.2.43 shared robbery world state (robberyWorldCapability): a smash-and-grab reports in bursts, so its reports have
    // their own limit (server/robbery_world.hpp: 8 a second, burst 16) instead of the command bucket other commands share.
    if (m.robberyWorld && line.starts_with("robbery-fixture ")) {
        if (!m.sessions->session(session)) return {false, "no-session: log in first"};
        if (readyFrame && !spawned) return {false, "loading: join the shared world first"};
        std::vector<std::string> words;
        std::istringstream in(line);
        for (std::string w; in >> w;) {
            if (w.size() > 32 || words.size() >= 12) return {false, "invalid: command too long"};
            words.push_back(w);
        }
        const auto [ok, text] = m.robberyWorld->command(session, words);
        if (!ok) ++m.counters.commands_refused;
        return {ok, text};
    }
    // [economy] game_wallet = "sync" (0.2.43, server/wallet_sync.hpp): "wallet-spend <run hex> <total>", the game's own
    // spends this game run. The difference to the total already applied is charged to the character's cash (never below 0,
    // request key game-spend:<character>:<run>:<total>); a spend above the cash there is is charged in part and the real
    // cash pushed down to the game (wallet.changed), which corrects the wallet.
    if (line.starts_with("wallet-spend ")) {
        if (m.gameWallet != "sync") return {false, "unsupported: [economy] game_wallet is not \"sync\""};
        if (!m.sessions->session(session)) return {false, "no-session: log in first"};
        const auto character = m.sessions->active_character(session);
        if (!character) return {false, "no-character: choose a character first"};
        std::istringstream in(line.substr(13));
        std::string a, b, extra;
        in >> a >> b >> extra;
        std::uint64_t run = 0;
        std::int64_t total = 0;
        if (!extra.empty() || !walletsync::parseSpend(a, b, run, total)) return {false, "usage: wallet-spend <run hex> <total>"};
        const auto now = std::chrono::steady_clock::now();
        auto &last = m.spendReportAt[session];
        if (last != std::chrono::steady_clock::time_point{} && now - last < std::chrono::milliseconds(150)) return {false, "too frequent"};
        last = now;
        const std::string id = character.value();
        const auto d = m.spendBook.report(id, run, total);
        if (d.kind == walletsync::SpendDecision::baseline) return {true, "baseline"};
        if (d.kind != walletsync::SpendDecision::charge) return {true, "unchanged"};
        auto *economy = m.services->economy();
        std::int64_t balance = 0;
        if (auto acc = economy->account({"character", id}, m.currency, "cash")) balance = acc.value().balance;
        else return {false, "economy unavailable"};
        const std::int64_t take = walletsync::SpendBook::chargeCents(d.amount, balance);
        if (take > 0) {
            auto r = economy->take(gp::Actor{"server:game-wallet"}, {"character", id}, m.currency, "cash", take, "spent in the game", d.key);
            if (!r && gp::reason_of(r.error()) != gp::reason::kRequestReused) return {false, "refused: the economy did not take it"};
        }
        m.spendBook.applied(id, run, total);
        m.log("game_wallet_spend", "\"session\":\"" + jsonEscape(session) + "\",\"character_id\":\"" + jsonEscape(id) +
                                         "\",\"spent\":" + std::to_string(d.amount) + ",\"charged_cents\":" + std::to_string(take) +
                                         ",\"short\":" + (take < d.amount * 100 ? "true" : "false"));
        // Spent more than the cash there was (or nothing to take): the game gets the real cash back at once.
        if (take < d.amount * 100) m.uiEvent(session, "wallet.changed", m.wallet(id));
        return {true, "charged " + std::to_string(take / 100)};
    }
    // [economy] game_wallet: "wallet-observed <cash> <bank> <mirror state>", the game's own wallet and BuckMe in dollars
    // (-1: unknown) for msix.players.game_wallet, at most once a second from the client. Only a report: nothing is credited
    // from it (NPC loot stays "cash-observed", server/combat.cpp).
    if (line.starts_with("wallet-observed ")) {
        if (!m.walletReports()) return {false, "unsupported: [economy] game_wallet is off"};
        if (!m.sessions->session(session)) return {false, "no-session: log in first"};
        std::istringstream in(line.substr(16));
        long long cash = -2, bank = -2;
        std::string state;
        in >> cash >> bank >> state;
        if (cash < -1 || cash > 2000000000LL || bank < -1 || bank > 2000000000000LL || state.size() > 24 ||
            !std::all_of(state.begin(), state.end(), [](char c) { return (c >= 'a' && c <= 'z') || c == '-'; }))
            return {false, "usage: wallet-observed <cash> <bank> <mirror state>"};
        auto &seen = m.walletSeen[session];
        const auto unixMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        if (seen.at && unixMs - seen.at < 500) return {false, "too frequent"};
        seen = {cash, bank, unixMs, state};
        return {true, "wallet observed"};
    }
    // C016: "ping" measures the round trip on this session's own connection. It is answered
    // before the command bucket (a latency probe must not use up a player's commands) but at most
    // once per 250 ms. The reply carries the count the status query reports.
    // The original world-ambient words remain compatible within the qualified operator budget.
    if (line.starts_with("world-ambient ")) {
        if (!m.ambientEnabled || m.ui.name != "online") return {false, "unsupported: ambient mirroring disabled"};
        auto info = m.sessions->session(session);
        if (!info || info->state == gp::SessionState::Suspended || !m.sessions->active_character(session) || (readyFrame && !spawned))
            return {false, "not-ready: ambient requires a playing character"};
        const auto now = std::chrono::steady_clock::now();
        auto &limit = m.ambientLimits[session];
        if (limit.last != std::chrono::steady_clock::time_point{}) {
            const auto elapsed = now - limit.last;
            if (elapsed < std::chrono::milliseconds(250)) return {false, "rate-limited: world-ambient"};
            limit.creationTokens = std::min<double>(ambientPedBudget + ambientVehicleBudget,
                limit.creationTokens + std::chrono::duration<double>(elapsed).count());
        }
        limit.last = now;
        const auto pose = m.ambientPose(session);
        const auto peers = m.visible(session);
        if (!pose || !peers) return {false, "not-ready: no active world entity"};
        auto report = ambient::parse(std::string_view(line).substr(14), pose->pose, m.ambientModels);
        if (!report) return {false, "invalid: world-ambient snapshot"};

        // Session identifiers are decimal. Compare numerically even when their lengths differ.
        auto outranks = [](int aWanted, const std::string &a, int bWanted, const std::string &b) {
            if (aWanted != bWanted) return aWanted > bWanted;
            return a.size() == b.size() ? a < b : a.size() < b.size();
        };
        const auto instance = instanceOf(session);
        auto self = m.worldHosts.find(session);
        if (self != m.worldHosts.end()) {
            const auto &h = self->second;
            if (h.instance != instance || h.epoch != pose->epoch || h.frame != pose->frame || h.entity != pose->entity ||
                now - h.seen >= std::chrono::seconds(3)) {
                m.releaseAmbient(session);
                self = m.worldHosts.end();
            } else if (!ambient::plausible(h.report, *report, std::chrono::duration<float>(now - h.seen).count())) {
                return {false, "invalid: ambient continuity"};
            }
        }
        std::vector<std::string> displaced;
        for (const auto &peer : *peers) {
            auto other = std::to_string(peer.session);
            auto it = m.worldHosts.find(other);
            if (it == m.worldHosts.end() || it->second.instance != instance) continue;
            if ((self == m.worldHosts.end() && report->wanted == 0) ||
                outranks(it->second.report.wanted, other, report->wanted, session)) {
                m.releaseAmbient(session);
                return {true, "mirror"};
            }
            displaced.push_back(other);
        }
        // A small complete snapshot can still change every identity on every update. Give each
        // connection one new body per second, with a burst for the initial population. Losing
        // the lease cannot refill this budget. Movement of retained identities has no cost.
        const auto cost = ambient::creations(self != m.worldHosts.end() ? &self->second.report : nullptr, *report);
        if (cost > limit.creationTokens) return {false, "rate-limited: ambient creation budget"};
        limit.creationTokens -= cost;
        for (const auto &old : displaced) m.releaseAmbient(old);
        auto &h = m.worldHosts[session];
        if (!h.generation) {
            h.generation = ++m.nextAmbientGeneration;
            m.log("world_host", "\"instance\":\"" + jsonEscape(instance) + "\",\"session\":\"" + jsonEscape(session) +
                               "\",\"generation\":" + std::to_string(h.generation));
        }
        h.instance = instance; h.frame = pose->frame; h.epoch = pose->epoch; h.entity = pose->entity;
        h.seen = now; h.report = std::move(*report);
        // Ambient identities are presentation-only handles local to this lease. Never look them up
        // in the player, vehicle, garage or property services.
        for (const auto &peer : *peers) {
            const auto viewer = std::to_string(peer.session);
            if (!m.sessions->active_character(viewer) || m.worldHosts.contains(viewer)) continue;
            // Two hosts can both see this mirror without seeing each other. Bind the mirror to just one.
            const auto &source = m.ambientSource[viewer].host;
            auto old = m.worldHosts.find(source);
            if (source != session && old != m.worldHosts.end() && old->second.instance == instance &&
                outranks(old->second.report.wanted, source, h.report.wanted, session)) continue;
            srv::Json items = srv::Json::array();
            for (const auto &[_, a] : h.report.items) {
                if (std::hypot(a.x-peer.pose.x, a.y-peer.pose.y, a.z-peer.pose.z) <= ambient::radius)
                    items.push(srv::Json(a.word()));
            }
            m.sendAmbient(viewer, session, items);
        }
        return {true, "host"};
    }
    // "ping <ms>" also reports the client's own smoothed round trip for the player list. A client sends
    // the number only after a pong said "ping_report":true (server/player_status.hpp).
    if (const auto probe = PlayerStatusBook::parse(line)) {
        if (!m.sessions->session(session))
            return {false, "no-session: log in first"};
        const auto now = std::chrono::steady_clock::now();
        auto &last = m.pings[session];
        if (last != std::chrono::steady_clock::time_point{} && now - last < std::chrono::milliseconds(250))
            return {false, "rate-limited: ping"};
        last = now;
        if (probe->report) m.playerStatus.report(session, probe->ms, m.statusNowMs());
        return {true, "{\"pong\":true,\"players\":" + std::to_string(m.playing.load()) + ",\"capacity\":" +
                          std::to_string(m.listed.capacity) + ",\"ping_report\":true}"};
    }
    ++m.counters.commands;
    // Rate limit (token bucket per connection).
    Bucket &b = m.buckets[session];
    const auto now = std::chrono::steady_clock::now();
    if (b.last == std::chrono::steady_clock::time_point{})
        b.tokens = m.burst;
    else
        b.tokens = std::min(m.burst, b.tokens + std::chrono::duration<double>(now - b.last).count() * m.rate);
    b.last = now;
    if (b.tokens < 1) {
        ++m.counters.rate_limited;
        return {false, "rate-limited: too many commands"};
    }
    b.tokens -= 1;
    if (!m.sessions->session(session)) {
        ++m.counters.commands_refused;
        return {false, "no-session: log in first"};
    }
    // UI bridge call: "ui <BRIDGE call JSON>"; the reply text is the BRIDGE reply JSON.
    if (line.rfind("ui ", 0) == 0) {
        const std::string reply = m.uiCall(session, line.substr(3), request, readyFrame && !spawned);
        m.resources->update();
        const bool ok = reply.find("\"ok\":true") != std::string::npos;
        if (!ok)
            ++m.counters.commands_refused;
        return {ok, reply};
    }
    std::vector<std::string> words;
    std::istringstream in(line);
    // 0.2.43 fix (two-client test 2026-12-18): a car's look is one word of up to vlook::maxInput characters. With
    // the 128 cap every real look (8 slots and the radio slot: 151 characters) was refused as "command too long", so the
    // server never had a look and each game showed its own paint and its own radio.
    const std::size_t wordMax = line.starts_with("vehicle-look ") ? vlook::maxInput : 128;
    for (std::string w; in >> w;) {
        if (w.size() > wordMax || words.size() >= 16) {
            ++m.counters.commands_refused;
            return {false, "invalid: command too long"};
        }
        words.push_back(w);
    }
    if (words.empty())
        return {false, "invalid: empty command"};
    const std::string name = words.front();
#ifdef SIXM_GAMEPLAY_APPEARANCE
    if (name=="runtime-suspend") {
        const bool ok=spawnTarget && words.size()==4 && words[2]==std::to_string(readyFrame) &&
            words[3]==std::to_string(readyEpoch) && m.capabilities->suspendRuntime(session,words[1]);
        if (!ok) ++m.counters.commands_refused;
        if (ok) {
            m.releaseAmbient(session);
            m.withdrawAmbientViewer(session);
        }
        return {ok,ok ? "runtime suspended" : "suspension declined"};
    }
    if (name=="runtime-model" || name=="runtime-ready") {
        const bool framed = name=="runtime-ready";
        Pose observed{};
        const bool positionOk = !spawnTarget || (words.size()==9 &&
            parseSpawnNumber(words[5],observed.x) && parseSpawnNumber(words[6],observed.y) &&
            parseSpawnNumber(words[7],observed.z) && parseSpawnNumber(words[8],observed.heading,720.f) &&
            ((observed.heading = normalHeading(observed.heading)), true) &&  // 0.2.43: any game heading (a 270 echo) admits
            (matchesOfferedSpawn(observed,*spawnTarget,framed && farSpawn) || (framed && resume && withinResume(observed,resume->last,resume->elapsedMs)) ||
             (framed && withinAdmission(observed,*spawnTarget,admissionRadius))));
        const bool valid = framed ? readyFrame && readyEpoch && positionOk && words.size()==(spawnTarget ? 9 : 5) &&
            words[3]==std::to_string(readyFrame) && words[4]==std::to_string(readyEpoch) :
            !readyFrame && words.size()==3;
        const bool ok = valid && (!framed || !spawnClear || spawnClear(observed)) &&
                        m.capabilities->reportModel(session,words[1],words[2]);
        if (!ok) ++m.counters.commands_refused;
        else if (framed && spawnTarget) m.readyPoses[session] = observed;  // C016: where it (re)enters the world
        return {ok,ok ? "model observed" : "model report declined"};
    }
#endif
    if (readyFrame && !spawned && name!="characters" && name!="character-create" && name!="character-select" &&
        name!="character-menu" && name!="character-retire" && name!="help") {
        ++m.counters.commands_refused;
        return {false,"loading: join the shared world first"};
    }
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (name == "vitals-observed" && m.capabilities) {
        // SixM Online: the game's own health bar is the one the player sees; its drops lower the
        // server's health. Only on a server whose [ui] profile is "online", and never upwards.
        auto reply = m.ui.name == "online" ? m.capabilities->observedHealth(session, words)
                                           : GameplayReply{false, "health reports are not used on this server"};
        if (!reply.ok) ++m.counters.commands_refused;
        return reply;
    }
    // A heal or armour item ([[combat.items]]); "where": the caller's own server position, for [[combat.respawn_points]].
    if ((name == "use-item" || name == "where") && m.capabilities && m.capabilities->combatEnabled()) {
        auto reply = m.capabilities->combatCommand(session, words);
        if (!reply.ok) ++m.counters.commands_refused;
        return reply;
    }
    if ((name == "vehicle-damage" || name == "vehicle-model") && m.capabilities) {
        auto reply = m.capabilities->vehicleCommand(session, words);
        if (!reply.ok) ++m.counters.commands_refused;
        return reply;
    }
    if (name == "vehicle-look" && m.capabilities) {  // 0.2.43 (vehicleLookCapability): what the game reads on its copy
        auto reply = m.capabilities->vehicleLookCommand(session, words);
        if (!reply.ok) ++m.counters.commands_refused;
        return reply;
    }
#endif
    if (name == "help") {
        std::string list;
        for (const auto &c : m.allowed)
            list += (list.empty() ? "" : ", ") + c;
        return {true, list};
    }
    // "chat /kick bob": the lobby chat's commands, as the UI path above (server/operators.hpp).
    if (name == "chat" && m.allowed.contains(name) && words.size() > 1 && words[1].starts_with("/")) {
        const auto r = m.operatorCommand(session, line.substr(line.find('/')));
        if (!r.ok) ++m.counters.commands_refused;
        return {r.ok, r.text};
    }
    if (auto engine = m.engineCommand(session, name)) {
        if (!engine->ok) ++m.counters.commands_refused;
        return *engine;
    }
    if (!m.allowed.contains(name)) {
        ++m.counters.commands_refused;
        m.log("command_refused", "\"session\":\"" + jsonEscape(session) + "\",\"command\":\"" + jsonEscape(name.substr(0, 40)) + "\"");
        return {false, "unknown command: " + name.substr(0, 40)};
    }
    return m.playerCommand(session, std::vector<std::string>(words.begin(), words.end()));
}

void Gameplay::disconnect(const std::string &session, bool graceful) {
    Impl &m = *impl_;
    if (m.robberyWorld) m.robberyWorld->setClient(session, false);
    if (m.hoverbikes) m.hoverbikes->forget(session);
    m.arenas->setClient(session, false);
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (m.capabilities) m.capabilities->setVehicleLookClient(session, false);
    if (m.capabilities) m.capabilities->forgetPedestrians(session);
#endif
    m.buckets.erase(session);
    m.pings.erase(session);
    m.starterWeapons.setClient(session, false);
    if (m.interact) m.interact->setClient(session, false);
    if (m.moves) m.moves->forget(session, std::uint64_t(m.statusNowMs()));
    if (m.beams) m.beams->forget(session);
    if (m.hexes) m.hexes->forget(session, std::uint64_t(m.statusNowMs()));
    if (m.powers) m.powers->setClient(session, false);
    m.playerStatus.forget(session);
    m.identity.perks.erase(session);
    m.releaseAmbient(session);
    m.ambientLimits.erase(session);
    m.ambientSource.erase(session);
    m.readyPoses.erase(session);
    m.movementLogged.erase(session);
    m.walletSeen.erase(session);
    m.menuSent.erase(session);
    m.clientOptions.erase(session);
    m.spendReportAt.erase(session);
    // A player who leaves loses what resources set for their menu; a lost connection keeps it for the reconnect.
    if (graceful)
        if (const auto identity = m.identityOf(session); !identity.empty()) m.menuOverrides.erase(identity);
    if (m.sessions->session(session))
        (void)m.sessions->disconnect(session, graceful ? "left" : "connection lost", graceful);
    m.resources->update();
}

bool Gameplay::downedMode() const {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    return impl_->capabilities && impl_->capabilities->downedMode();
#else
    return false;
#endif
}

void Gameplay::observeNativeDeath(const std::string &session, Id selection) {
#ifdef SIXM_GAMEPLAY_APPEARANCE
    if (impl_->capabilities && selection && selectedActivation(session) == selection)
        impl_->capabilities->observeNativeDeath(session, selection);
#else
    (void)session;
    (void)selection;
#endif
}

bool Gameplay::dead(const std::string &session) const {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    return impl_->capabilities && impl_->capabilities->dead(session);
#else
    (void)session;
    return false;
#endif
}

bool Gameplay::damageProtected(const std::string &session) const {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    return impl_->capabilities && impl_->capabilities->damageProtected(session);
#else
    (void)session;
    return false;
#endif
}

const weapons::Config &Gameplay::weaponConfig() const {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (impl_->capabilities) return impl_->capabilities->weaponConfig();
#endif
    static const weapons::Config defaults;
    return defaults;
}

bool Gameplay::mayMove(const std::string &session) {
    Impl &m = *impl_;
    if (dead(session)) return false;
    if (!m.requireCharacterToMove)
        return true;
    if (m.sessions->active_character(session))
        return true;
    ++m.counters.movement_refused;
    // 0.2.43: a player whose login has not succeeded (or was refused) has no session at all; saying "no active
    // character" sent a community server's operator looking for a character problem when the login was refused.
    if (m.movementLogged.insert(session).second)
        m.log("movement_refused", "\"session\":\"" + jsonEscape(session) + "\",\"reason\":\"" +
                                      (m.sessions->session(session) ? "no active character" : "not signed in (no successful login yet)") + "\"");
    return false;
}

/// Console commands an operator left in <data>/operator-commands.txt (one per line; at most 32 lines of 1000 bytes).
/// The file is renamed before it is read, so a line written while it is read waits for the next file, then deleted.
/// Writing there needs the same access as editing gameplay.toml, so it grants nothing new.
static std::vector<std::string> readOperatorInbox(const fs::path &dataDir) {
    std::vector<std::string> out;
    std::error_code ec;
    const fs::path file = dataDir / "operator-commands.txt", taken = dataDir / ".operator-commands.reading";
    if (dataDir.empty() || !fs::is_regular_file(file, ec)) return out;
    fs::rename(file, taken, ec);
    if (ec) return out;
    {
        std::ifstream in(taken, std::ios::binary);
        std::string line;
        while (out.size() < 32 && std::getline(in, line)) {
            if (line.starts_with("\xEF\xBB\xBF")) line.erase(0, 3);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (!line.empty() && line.size() <= 1000 && line.front() != '#') out.push_back(line);
        }
    }
    fs::remove(taken, ec);
    std::cout << "{\"event\":\"operator_inbox\",\"commands\":" << out.size() << "}\n";
    return out;
}

void Gameplay::announce(const std::string &text) {
    impl_->announceAll(text);
    std::cout << "{\"event\":\"announce\",\"text\":\"" << jsonEscape(text) << "\"}\n";
}

void Gameplay::update() {
    Impl &m = *impl_;
    m.sessions->update();
    if (m.httpApi)
        m.httpApi->deliver();  // responses of outbound requests, before the resources' timers and events
    m.resources->update();
    if (m.watcher)
        m.watcher->poll();
    {
        std::optional<std::vector<std::pair<std::string, std::string>>> team;
        {
            std::lock_guard lock(m.teamMutex);
            team.swap(m.pendingTeam);
        }
        if (team)
            m.applyWebsiteTeam(*team);
    }
    if (const auto now = std::chrono::steady_clock::now(); now - m.contentChecked >= std::chrono::seconds(1)) {
        m.contentChecked = now;
        m.refreshContent();
    }
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (m.capabilities)
        m.capabilities->update();
#endif
    if (m.robberyWorld) m.robberyWorld->update();
    if (m.hoverbikes) m.hoverbikes->step(std::uint64_t(m.statusNowMs()));
    if (m.arenas->arenas()) {
        const auto before = std::chrono::steady_clock::now();
        m.arenas->step();
        if (m.arenaStepUs.size() < 200000)
            m.arenaStepUs.push_back(std::uint32_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - before).count()));
    } else m.arenas->step();
    if (m.interact) m.interact->update(m.statusNowMs());
    if (m.powers) m.powers->update(std::uint64_t(m.statusNowMs()));
    if (m.moves) m.moves->step(std::uint64_t(m.statusNowMs()));
    if (m.hexes) m.hexes->step(std::uint64_t(m.statusNowMs()));
    m.menuTick();
    m.posesTick();
    m.voiceEvents();
    m.server->update();
    if (!m.worldHosts.empty()) {
        const auto now = std::chrono::steady_clock::now();
        for (auto it = m.worldHosts.begin(); it != m.worldHosts.end();) {
            auto current = it++;
            const auto &h = current->second;
            const auto p = m.ambientPose(current->first);
            if (!p || p->frame != h.frame || p->epoch != h.epoch || p->entity != h.entity ||
                h.instance != instanceOf(current->first) || now - h.seen >= std::chrono::seconds(3))
                m.releaseAmbient(current->first);
        }
        for (auto it = m.ambientSource.begin(); it != m.ambientSource.end();) {
            const auto peers = m.visible(it->first);
            auto h = m.worldHosts.find(it->second.host);
            if (h != m.worldHosts.end() && peers &&
                std::any_of(peers->begin(), peers->end(), [&](const auto &p) { return std::to_string(p.session) == it->second.host; })) {
                ++it;
            } else {
                if (h != m.worldHosts.end()) m.sendAmbient(it->first, it->second.host, srv::Json::array(), true);
                it = m.ambientSource.erase(it);
            }
        }
    }
    std::deque<std::string> lines;
    {
        std::lock_guard lock(m.consoleInput->mutex);
        lines.swap(m.consoleInput->lines);
    }
    if (const auto now = std::chrono::steady_clock::now(); now >= m.nextInbox) {
        m.nextInbox = now + std::chrono::seconds(1);
        for (auto &line : readOperatorInbox(m.dataDir)) lines.push_back(std::move(line));
    }
    for (const auto &line : lines) {
        if (line.empty())
            continue;
        auto r = m.server->execute(srv::Invoker{std::string(srv::kConsoleIdentity), srv::InvocationSource::Console, {}}, line);
        std::cout << "{\"event\":\"console\",\"ok\":" << (r.ok() ? "true" : "false") << ",\"output\":\"" << jsonEscape(r.message)
                  << "\"}\n";
    }
}

std::vector<std::pair<std::string, std::string>> Gameplay::takeNotices() {
    impl_->sendInventoryEvents();
    std::vector<std::pair<std::string, std::string>> out;
    out.reserve(impl_->notices.size());
    for (auto &n : impl_->notices)
        out.emplace_back(std::move(n.session), std::move(n.text));
    impl_->notices.clear();
    return out;
}

std::string Gameplay::playingCharacter(const std::string &session) const {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (impl_->capabilities) return impl_->capabilities->playingCharacter(session);
#endif
    (void)session;
    return {};
}

std::string Gameplay::publicName(const std::string &session) const {
    auto info = impl_->sessions->session(session);
    return info ? info->display_name : std::string{};
}

std::string Gameplay::instanceOf(const std::string &session) const {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (impl_->capabilities) return impl_->capabilities->instanceOf(session);
#endif
    return {};
}

Listing Gameplay::listing() const { return impl_->listed; }

void Gameplay::bindServerKey(const std::string &pin) {
    Impl &m = *impl_;
    if (!m.verifier)
        return;
    if (pin.rfind("sha256/", 0) != 0)
        throw std::runtime_error("SixM accounts need TLS: join tokens are bound to the server's TLS key");
    m.verifier->setAudiences({"pin:" + pin});
    m.listed.tokenAudience = "pin";
}

void Gameplay::setPlayers(std::uint32_t playing) { impl_->playing = playing; }

std::string Gameplay::uiProfileEvent(std::string_view serverName) const { return uiprofile::eventText(impl_->ui, serverName); }
const sixm::content::Store &Gameplay::content() const { return impl_->content; }
bool Gameplay::takeContentChanged() { return std::exchange(impl_->contentChanged, false); }
sixm::stream::Store &Gameplay::stream() { return impl_->stream; }
const sixm::stream::Store &Gameplay::stream() const { return impl_->stream; }
const std::string &Gameplay::streamEvent() const { return impl_->streamEvent; }
bool Gameplay::takeStreamChanged() { return std::exchange(impl_->streamChanged, false); }
std::vector<std::pair<std::string, std::string>> Gameplay::takeSoundNotices() { return std::exchange(impl_->soundNotices, {}); }

std::optional<Pose> Gameplay::spawnFor(const std::string &session) const {
    const Impl &m = *impl_;
    auto character = m.sessions->active_character(session);
    if (!character) return std::nullopt;
    const auto it = m.characterSpawns.find(character.value());
    return it == m.characterSpawns.end() ? std::nullopt : std::optional<Pose>(it->second);
}

const std::vector<Pose> &Gameplay::joinSpawns() const { return impl_->joinSpawns; }

std::optional<Pose> Gameplay::respawnFor(const std::string &session) const {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (impl_->capabilities) return impl_->capabilities->respawnTarget(session);
#endif
    (void)session;
    return std::nullopt;
}

void Gameplay::respawnAdmitted(const std::string &session, bool placed) {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (impl_->capabilities) impl_->capabilities->respawnAdmitted(session, placed);
#endif
    (void)session;
    (void)placed;
}

void Gameplay::setRuntimeAdmission(bool on) {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (impl_->capabilities) impl_->capabilities->setRuntimeAdmission(on);
#endif
    (void)on;
}

std::optional<Pose> Gameplay::readyPose(const std::string &session) const {
    const auto it = impl_->readyPoses.find(session);
    return it == impl_->readyPoses.end() ? std::nullopt : std::optional<Pose>(it->second);
}

void Gameplay::startDirectory(unsigned gamePort, std::string version, std::string protocol, std::string tlsPin) {
    Impl &m = *impl_;
    if (m.directoryUrl.empty())
        return;
    if (m.directoryToken.empty())
        throw std::runtime_error("gameplay.toml [directory]: token_file is required to register");
    const auto url = http::parseUrl(m.directoryUrl);
    m.gamePort = gamePort;
    m.version = std::move(version);
    m.protocol = std::move(protocol);
    m.tlsPin = std::move(tlsPin);
    Impl *self = &m;
    m.directoryThread = std::thread([self, url] {
        std::string id, secret;
        auto entry = [self] {
            srv::JsonArray tags;
            for (const auto &t : self->listed.tags)
                tags.push_back(srv::Json(t));
            auto j = srv::Json::object({{"name", srv::Json(self->listed.name)},
                                        {"description", srv::Json(self->listed.description)},
                                        {"port", srv::Json(static_cast<std::int64_t>(self->gamePort))},
                                        {"region", srv::Json(self->listed.region)},
                                        {"mode", srv::Json(self->listed.mode)},
                                        {"version", srv::Json(self->version)},
                                        {"protocol", srv::Json(self->protocol)},
                                        {"players", srv::Json(static_cast<std::int64_t>(self->playing.load()))},
                                        {"capacity", srv::Json(static_cast<std::int64_t>(self->listed.capacity))},
                                        {"tags", srv::Json(std::move(tags))},
                                        {"gameplay", srv::Json(true)},
                                        {"visibility", srv::Json(self->listed.visibility)},
                                        {"server_id", srv::Json(self->listed.serverId)},
                                        {"auth", srv::Json(self->listed.auth)}});
            if (!self->listed.tokenAudience.empty())
                j.set("token_audience", srv::Json(self->listed.tokenAudience));
            if (!self->listed.issuer.empty())
                j.set("issuer", srv::Json(self->listed.issuer));
            if (!self->tlsPin.empty())
                j.set("tls_pin", srv::Json(self->tlsPin));
            if (!self->directoryHost.empty())
                j.set("host", srv::Json(self->directoryHost));
            return j.dump();
        };
        auto say = [](const std::string &kind, const std::string &body) {
            std::cout << "{\"event\":\"" << kind << "\"," << body << "}\n";
        };
        for (;;) {
            if (id.empty()) {
                auto r = http::request(url, "POST", "/v1/servers", {"Authorization: Bearer " + self->directoryToken}, entry(), 3000);
                auto j = srv::Json::parse(r.body);
                if (r.status == 201 && j && j.value().find("id") && j.value().find("secret")) {
                    id = j.value().find("id")->as_string();
                    secret = j.value().find("secret")->as_string();
                    say("directory_registered", "\"id\":\"" + jsonEscape(id) + "\",\"visibility\":\"" + self->listed.visibility + "\"");
                } else
                    say("directory_error", "\"status\":" + std::to_string(r.status) + ",\"message\":\"" + jsonEscape(r.error.empty() ? r.body.substr(0, 200) : r.error) + "\"");
            } else {
                auto r = http::request(url, "POST", "/v1/servers/" + id + "/heartbeat", {"X-Server-Secret: " + secret}, entry(), 3000);
                if (r.status == 404) {
                    id.clear();  // the directory forgot us (restart or expiry): register again
                    continue;
                }
                if (r.status != 200)
                    say("directory_error", "\"status\":" + std::to_string(r.status) + ",\"message\":\"" + jsonEscape(r.error) + "\"");
            }
            std::unique_lock lock(self->directoryMutex);
            if (self->directoryWake.wait_for(lock, std::chrono::seconds(self->heartbeatS), [self] { return self->directoryStop; }))
                break;
        }
        if (!id.empty()) {
            auto r = http::request(url, "DELETE", "/v1/servers/" + id, {"X-Server-Secret: " + secret}, "", 2000);
            say("directory_unregistered", "\"status\":" + std::to_string(r.status));
        }
    });
}

namespace {

struct Registration {
    std::string id, key, issuer;
};

std::int64_t unixMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

/// <data>/state/registration.json: {"id":"srv_...","key":"sm1_..."} and optionally "issuer". "" when
/// it is valid, otherwise what is wrong with it (in words for the server owner).
std::string readRegistration(const fs::path &file, const std::string &defaultIssuer, Registration &out) {
    std::string text;
    try {
        text = readFile(file);
    } catch (const std::exception &) {
        return "cannot read " + file.string();
    }
    auto parsed = srv::Json::parse(text);
    if (!parsed || !parsed.value().is_object())
        return file.string() + " is not valid JSON. Write it again with the register command (docs/hosting/REGISTRATION.md).";
    const srv::Json &j = parsed.value();
    auto str = [&j](std::string_view k) {
        const srv::Json *v = j.find(k);
        return v && v->is_string() ? v->as_string() : std::string();
    };
    out.id = str("id");
    out.key = str("key");
    out.issuer = str("issuer").empty() ? defaultIssuer : str("issuer");
    const auto hex = [](const std::string &s, std::size_t from) {
        return s.find_first_not_of("0123456789abcdef", from) == std::string::npos;
    };
    if (out.id.size() != 28 || out.id.rfind("srv_", 0) != 0 || !hex(out.id, 4))
        return "the registration ID in " + file.string() + " is not a " SIXM_SERVICE_SITE " registration ID (srv_ and 24 characters).";
    if (out.key.size() != 47 || out.key.rfind("sm1_", 0) != 0 ||
        out.key.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-", 4) != std::string::npos)
        return "the registration key in " + file.string() + " is not a " SIXM_SERVICE_SITE " server key (sm1_ and 43 characters). Copy it again, or make a new one on the website (Security > Rotate key).";
    if (out.issuer.rfind("https://", 0) != 0 && out.issuer.rfind("http://127.0.0.1", 0) != 0)
        return "the issuer in " + file.string() + " must be an https:// address.";
    return {};
}

/// What the website said, in words for the server owner, from a heartbeat's HTTP status and body.
std::string heartbeatProblem(const http::Response &r, const std::string &issuer) {
    std::string message;
    if (auto j = srv::Json::parse(r.body); j && j.value().is_object())
        if (const srv::Json *m = j.value().find("message"); m && m->is_string())
            message = m->as_string().substr(0, 200);
    switch (r.status) {
    case 0:
        return "cannot reach " + issuer + " (" + r.error + "). This machine needs outgoing HTTPS (TCP 443) to the internet.";
    case 401:
        return "the website does not accept this registration key (it was rotated or revoked, or the ID and key do not belong together). "
               "Copy both from your server's page on " SIXM_SERVICE_SITE ", or rotate the key there, and register again.";
    case 400:
        if (message.find("sentAt") != std::string::npos)
            return "the website refused the heartbeat because this machine's clock is off by more than a minute. Turn on time sync (NTP).";
        return "the website refused the heartbeat: " + message;
    case 403:
        return "the website refused the heartbeat (HTTP 403" + (message.empty() ? std::string() : ": " + message) + ").";
    case 429:
        return "the website is limiting this address (HTTP 429): too many requests from it. The server tries again in two minutes.";
    default:
        return "the website answered HTTP " + std::to_string(r.status) + (message.empty() ? std::string() : ": " + message);
    }
}

void writeStatus(const fs::path &file, const srv::Json &status) {
    std::error_code ec;
    const fs::path tmp = file.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out)
            return;
        out << status.dump() << "\n";
    }
    fs::rename(tmp, file, ec);
    if (ec)
        fs::remove(tmp, ec);
}

} // namespace

void Gameplay::startRegistration(unsigned gamePort, std::string release, std::string tlsPin, std::string skipReason) {
    Impl &m = *impl_;
    const fs::path file = m.dataDir / "state" / "registration.json";
    const fs::path statusFile = m.dataDir / "state" / "registration-status.json";
    std::error_code ec;
    // Console: "registration" says whether the website gets heartbeats and whether the launcher lists the server.
    registerAdminCommand("registration", SIXM_SERVICE_SITE " registration: heartbeats, and whether the launcher lists this server", "",
                         [file, statusFile, skipReason](const std::vector<std::string> &) -> GameplayReply {
        std::error_code e;
        if (!fs::exists(file, e))
            return {true, sizeof SIXM_SERVICE_WEBSITE == 1 ? "Not registered: this server build knows no website that lists servers."
                          : "Not registered on " SIXM_SERVICE_SITE ": the launcher does not list this server. Create a registration at "
                          SIXM_SERVICE_WEBSITE "/developers, then save its ID and key on this host (docs/hosting/REGISTRATION.md)."};
        if (!skipReason.empty())
            return {true, "Registered, but no heartbeats: " + skipReason};
        std::string text;
        try {
            text = readFile(statusFile);
        } catch (const std::exception &) {
            return {true, "Registered; the first heartbeat has not been sent yet (it goes within a few seconds)."};
        }
        auto j = srv::Json::parse(text);
        if (!j || !j.value().is_object())
            return {true, "Registered; the status file is being written. Try again."};
        auto str = [&j](std::string_view k) {
            const srv::Json *v = j.value().find(k);
            return v && v->is_string() ? v->as_string() : std::string();
        };
        const srv::Json *last = j.value().find("last_heartbeat");
        const std::int64_t lastMs = last ? last->as_int() : 0;
        std::string out = "Registration " + str("id") + ": " + str("state") + ". " + str("message");
        if (lastMs > 0)
            out += " Last accepted heartbeat " + std::to_string((unixMs() - lastMs) / 1000) + " s ago.";
        return {true, out};
    });
    if (!skipReason.empty()) {
        if (fs::exists(file, ec) && skipReason.rfind("a timed run", 0) != 0) {
            std::cout << "{\"event\":\"registration\",\"state\":\"off\",\"message\":\"" << jsonEscape(skipReason) << "\"}\n";
            writeStatus(statusFile, srv::Json::object({{"state", srv::Json("off")}, {"message", srv::Json(skipReason)}, {"at", srv::Json(unixMs())},
                                                       {"last_heartbeat", srv::Json(static_cast<std::int64_t>(0))}}));
        }
        return;
    }
    // The thread runs on every server players can reach: a registration saved while the server runs
    // (sixm register, start --register) starts heartbeats within seconds, without a restart.
    const std::string defaultIssuer = m.listed.issuer.rfind("https://", 0) == 0 ? m.listed.issuer : SIXM_SERVICE_ACCOUNTS;
    // In-game operator commands, reported for the website's display ("ingame.kick", "ingame.resource-restart").
    std::vector<std::string> ingame;
    for (const auto &c : operators::catalogue()) {
        std::string name = "ingame." + c.name;
        std::replace(name.begin(), name.end(), ' ', '-');
        bool ok = name.size() <= 39 && name.size() > 7 && name[7] >= 'a' && name[7] <= 'z';
        for (std::size_t i = 7; ok && i < name.size(); ++i)
            ok = (name[i] >= 'a' && name[i] <= 'z') || name[i] == '-';
        if (ok && ingame.size() < 64) ingame.push_back(name);
    }
    Impl *self = &m;
    const auto started = std::chrono::steady_clock::now();
    m.registrationThread = std::thread([self, file, statusFile, defaultIssuer, gamePort, release, tlsPin, ingame, started]() mutable {
        std::int64_t sequence = 0, lastOk = 0;
        std::string lastState, lastMessage;
        auto lastLogged = std::chrono::steady_clock::time_point{};
        bool sendCapabilities = true;
        srv::Json website = srv::Json::object();  // what the last accepted heartbeat's answer said about the listing
        auto report = [&](const std::string &state, const std::string &id, const std::string &issuer, const std::string &message, int status) {
            srv::Json j = srv::Json::object({{"state", srv::Json(state)}, {"id", srv::Json(id)}, {"issuer", srv::Json(issuer)},
                                             {"message", srv::Json(message)}, {"http_status", srv::Json(static_cast<std::int64_t>(status))},
                                             {"at", srv::Json(unixMs())}, {"last_heartbeat", srv::Json(lastOk)},
                                             {"port", srv::Json(static_cast<std::int64_t>(gamePort))}, {"tls_pin", srv::Json(tlsPin)},
                                             {"version", srv::Json(release)}, {"website", website}});
            writeStatus(statusFile, j);
            const auto now = std::chrono::steady_clock::now();
            // A change of state is always printed; a lasting problem again every ten minutes.
            if (state != lastState || message != lastMessage || (state != "connected" && now - lastLogged >= std::chrono::minutes(10))) {
                // One write per line: the main loop prints on the same stream.
                const std::string line = "{\"event\":\"registration\",\"state\":\"" + state + "\",\"id\":\"" + jsonEscape(id) + "\"" +
                                         (status ? ",\"http_status\":" + std::to_string(status) : std::string()) +
                                         ",\"message\":\"" + jsonEscape(message) + "\"}\n";
                std::cout.write(line.data(), static_cast<std::streamsize>(line.size()));
                std::cout.flush();
                lastLogged = now;
            }
            lastState = state;
            lastMessage = message;
        };
        for (;;) {
            unsigned waitS = self->heartbeatS;
            Registration reg;
            std::error_code missing;
            if (!fs::exists(file, missing)) {
                if (!lastState.empty()) {  // the registration was removed: stop sending
                    const std::string line = "{\"event\":\"registration\",\"state\":\"off\",\"message\":\"no registration: heartbeats stopped\"}\n";
                    std::cout.write(line.data(), static_cast<std::streamsize>(line.size()));
                    std::cout.flush();
                    lastState.clear();
                    lastMessage.clear();
                }
                fs::remove(statusFile, missing);
                waitS = 30;
            } else if (const std::string problem = readRegistration(file, defaultIssuer, reg); !problem.empty()) {
                report("error", reg.id, reg.issuer, problem, 0);
                waitS = 60;
            } else {
                http::Url url;
                std::string urlProblem;
                try {
                    url = http::parseUrl(reg.issuer);
                } catch (const std::exception &e) {
                    urlProblem = std::string("the issuer ") + reg.issuer + " is not a valid address: " + e.what();
                }
                if (!urlProblem.empty()) {
                    report("error", reg.id, reg.issuer, urlProblem, 0);
                    waitS = 60;
                } else {
                    const std::uint32_t capacity = std::clamp<std::uint32_t>(self->listed.capacity, 1, 1024);
                    const std::uint32_t players = std::min(self->playing.load(), capacity);
                    sequence = std::max(sequence + 1, unixMs());
                    srv::Json caps = srv::Json::array();
                    if (sendCapabilities)
                        for (const auto &c : ingame) caps.push(srv::Json(c));
                    srv::Json body = srv::Json::object({
                        {"protocol", srv::Json(static_cast<std::int64_t>(1))}, {"sequence", srv::Json(sequence)}, {"sentAt", srv::Json(unixMs())},
                        {"capacity", srv::Json(static_cast<std::int64_t>(capacity))}, {"playerCount", srv::Json(static_cast<std::int64_t>(players))},
                        {"version", srv::Json(release.empty() ? std::string("unknown") : release.substr(0, 64))}, {"capabilities", std::move(caps)},
                        {"uptime", srv::Json(static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::steady_clock::now() - started).count()))},
                        {"port", srv::Json(static_cast<std::int64_t>(gamePort))}});
                    if (!tlsPin.empty())
                        body.set("tlsPin", srv::Json(tlsPin));
                    const std::vector<std::string> headers = {"Authorization: Bearer " + reg.key, "Accept: application/json",
                                                              "User-Agent: sixm-server/" + release};  // http::request adds Content-Type
                    const std::string path = "/v1/developer/agent/" + reg.id + "/heartbeat";
                    // IPv4 first: the website lists the address the heartbeat comes from, and players join over IPv4.
                    http::Url v4 = url;
                    v4.ipv4Only = true;
                    http::Response r = http::request(v4, "POST", path, headers, body.dump(), 8000);
                    if (r.status == 0)
                        r = http::request(url, "POST", path, headers, body.dump(), 8000);
                    if (r.status == 200) {
                        lastOk = unixMs();
                        std::optional<std::vector<std::pair<std::string, std::string>>> team;
                        std::string listing = "heartbeats arrive: the website shows this server online";
                        auto answer = srv::Json::parse(r.body);
                        if (answer && answer.value().is_object()) {
                            // The website's view of the listing (0.2.39 website): listed, why not, the address it saw.
                            website = srv::Json::object();
                            for (const char *k : {"listed", "listing", "visibility", "endpoint"})
                                if (const srv::Json *v = answer.value().find(k)) website.set(k, *v);
                            if (const srv::Json *note = answer.value().find("listing"); note && note->is_string() && !note->as_string().empty())
                                listing = "online on the website. " + note->as_string().substr(0, 300);
                        }
                        if (answer && answer.value().is_object())
                            if (const srv::Json *t = answer.value().find("team"); t && t->is_array()) {
                                team.emplace();
                                for (const auto &member : t->as_array()) {
                                    const srv::Json *pid = member.find("playerId"), *role = member.find("role");
                                    if (pid && role && pid->is_string() && role->is_string() && operators::validAccountId(pid->as_string()) &&
                                        operators::permissionsOf(role->as_string()) && team->size() < 256)
                                        team->emplace_back(pid->as_string(), role->as_string());
                                }
                                std::sort(team->begin(), team->end());
                            }
                        if (team) {
                            std::lock_guard lock(self->teamMutex);
                            self->pendingTeam = std::move(team);
                        }
                        report("connected", reg.id, reg.issuer, listing, 200);
                    } else if (r.status == 400 && sendCapabilities && r.body.find("apabilit") != std::string::npos) {
                        sendCapabilities = false;  // an older website: send the heartbeat again without them
                        waitS = 1;
                    } else if (r.status == 409) {
                        sequence = unixMs() + 1000;  // another installation used this key, or the clock went back
                        report("error", reg.id, reg.issuer,
                               "the website saw a newer heartbeat with this key: is the same registration key used by another server? Each server needs its own registration.",
                               409);
                        waitS = 10;
                    } else {
                        report("error", reg.id, reg.issuer, heartbeatProblem(r, reg.issuer), r.status);
                        if (r.status == 401 || r.status == 429 || r.status == 403)
                            waitS = 120;
                    }
                }
            }
            // Wait, but start again at once when the registration file changes (register, rotate, unregister).
            std::error_code t;
            const auto stamp = fs::exists(file, t) ? fs::last_write_time(file, t) : fs::file_time_type{};
            bool stop = false, changed = false;
            for (unsigned waited = 0; waited < waitS && !stop && !changed; waited += 2) {
                std::unique_lock lock(self->directoryMutex);
                stop = self->directoryWake.wait_for(lock, std::chrono::seconds(std::min(2u, waitS - waited)), [self] { return self->directoryStop; });
                lock.unlock();
                const auto now = fs::exists(file, t) ? fs::last_write_time(file, t) : fs::file_time_type{};
                changed = now != stamp;
            }
            if (stop)
                break;
        }
    });
}

void Gameplay::setProcessRestarts(bool on) { impl_->processRestarts = on; }
std::optional<std::string> Gameplay::takeRestart() { return std::exchange(impl_->restartRequest, std::nullopt); }

void Gameplay::shutdown() {
    Impl &m = *impl_;
    if (m.directoryThread.joinable() || m.registrationThread.joinable()) {
        {
            std::lock_guard lock(m.directoryMutex);
            m.directoryStop = true;
        }
        m.directoryWake.notify_all();
        if (m.directoryThread.joinable())
            m.directoryThread.join();
        if (m.registrationThread.joinable())
            m.registrationThread.join();
    }
    if (!m.sessions)
        return;
    m.arenas->closeAll();
    if (auto &us = m.arenaStepUs; !us.empty()) {
        std::sort(us.begin(), us.end());
        const auto &c = m.arenas->counters();
        std::cout << "{\"event\":\"arena_stats\",\"steps\":" << us.size() << ",\"p50_us\":" << us[us.size() / 2] << ",\"p99_us\":" << us[us.size() * 99 / 100]
                  << ",\"max_us\":" << us.back() << ",\"notices\":" << c.notices << ",\"bytes\":" << c.bytes << ",\"largest\":" << c.largest
                  << ",\"asks\":" << c.asks << ",\"refused\":" << c.refused;
        if (auto ai = m.arenas->aiStepUs(); !ai.empty()) {
            std::sort(ai.begin(), ai.end());
            std::cout << ",\"ai_steps\":" << ai.size() << ",\"ai_p50_us\":" << ai[ai.size() / 2] << ",\"ai_p95_us\":" << ai[ai.size() * 95 / 100]
                      << ",\"ai_max_us\":" << ai.back();
        }
        std::cout << "}\n";
        us.clear();
    }
    m.sessions->close_all("server shutting down");
    (void)m.server->stop("server shutting down");
    m.resources->stop_all();
    m.resources->update();
    m.resources->set_observer(nullptr);
    m.errors.reset();
    m.server.reset();
    m.players.coordinator = nullptr;
    m.sessions.reset();
    m.admission.reset();
    m.resources.reset();
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    // After the resources (their natives use these services), before what the services use.
    m.capabilities.reset();
#endif
    m.services.reset();
    m.verifier.reset();
    m.db.reset();
    std::cout << "{\"event\":\"gameplay_stopped\"}\n";
}

const GameplayCounters &Gameplay::counters() const { return impl_->counters; }

} // namespace sixm

namespace sixm {

std::vector<SpawnedVehicle> Gameplay::spawnedVehicles() const {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (impl_->capabilities) return impl_->capabilities->spawnedVehicles();
#endif
    return {};
}

VehicleDriveResult Gameplay::driveVehicle(const std::string &session, const std::string &vehicleId, Id spawn, const VehicleSample &sample,
                                          bool flagged) {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (impl_->capabilities) return impl_->capabilities->driveVehicle(session, vehicleId, spawn, sample, flagged);
#else
    (void)session, (void)vehicleId, (void)spawn, (void)sample, (void)flagged;
#endif
    return {};
}

bool Gameplay::releaseDriver(const std::string &session, const std::string &vehicleId) {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (impl_->capabilities) return impl_->capabilities->releaseDriver(session, vehicleId);
#else
    (void)session, (void)vehicleId;
#endif
    return false;
}

double Gameplay::vehicleAirRadius() const {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (impl_->capabilities) return impl_->capabilities->vehicleAirRadius();
#endif
    return 0;
}

double Gameplay::vehicleStreamRadius() const {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (impl_->capabilities) return impl_->capabilities->vehicleStreamRadius();
#endif
    return 0;
}

bool Gameplay::snowing() const {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (impl_->capabilities) return larp::snow::find(impl_->capabilities->world().snapshot().weather) != 0;
#endif
    return false;
}

const PopulationSettings &Gameplay::population() const {
    // Cars without [population] car_models: the vehicle catalogue's ground cars (unrestricted, not "planned", with a key).
    auto &t = impl_->population.traffic;
    if (impl_->population.enabled && (t.traffic || t.parked) && t.models.empty() && impl_->capabilities) {
#ifdef SIXM_GAMEPLAY_VEHICLES
        static const std::set<std::string> ground = {"compact", "coupe", "muscle", "pickup", "sedan", "sports", "super", "suv", "van"};
        for (const auto &[name, model] : impl_->capabilities->vehicles().catalogue().models)
            if (model.key && !model.restricted && model.support != "planned" && ground.count(model.category)) t.models.push_back(model.key);
#endif
    }
    return impl_->population;
}

void Gameplay::setLooseCars(LooseCars cars) {
    if (impl_->playersCars) impl_->looseCars = std::move(cars);
}

bool Gameplay::placeVehicle(const std::string &vehicleId, Id spawn, const VehicleSample &sample) {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (impl_->capabilities) return impl_->capabilities->placeVehicle(vehicleId, spawn, sample);
#else
    (void)vehicleId, (void)spawn, (void)sample;
#endif
    return false;
}

void Gameplay::setNpcApi(NpcApi *api) {
    impl_->npcApi = api;
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (impl_->capabilities) impl_->capabilities->setNpcApi(api);  // shared world v1: npc-* commands (server/combat.cpp)
#endif
}

void Gameplay::npcDrivers() {
    auto *api = impl_->npcApi;
    if (!api) return;
    for (const auto &e : api->npcDriverEvents())
        impl_->resources->emit("npcs.driver", Value::map({{"entity", Value(std::int64_t(e.entity))}, {"resource", Value(e.resource)}, {"what", Value(e.what)},
                                                          {"session", Value(e.session ? std::to_string(e.session) : std::string())},
                                                          {"x", Value(double(e.x))}, {"y", Value(double(e.y))}, {"z", Value(double(e.z))}}));
    for (const auto &d : api->npcDrivers()) {
        const auto r = impl_->resources->resource(d.resource);
        if (!r || (r.value().state != scr::ResourceState::Started && r.value().state != scr::ResourceState::Starting) || r.value().starts != d.starts)
            (void)api->npcRemove(d.entity);
    }
}

bool Gameplay::policeArrest(const std::string &session) {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (impl_->capabilities) return impl_->capabilities->policeArrest(session);
#else
    (void)session;
#endif
    return false;
}

int Gameplay::wantedLevel(const std::string &session, bool own) const {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (impl_->capabilities) return own ? impl_->capabilities->dispatchWantedLevel(session) : impl_->capabilities->wantedLevel(session);
#else
    (void)session, (void)own;
#endif
    return 0;
}

std::uint64_t Gameplay::vehicleModelKey(const std::string &name) const { return impl_->vehicleModelKey(name); }
std::uint64_t Gameplay::Impl::vehicleModelKey(const std::string &name) const {
#if defined(SIXM_GAMEPLAY_CAPABILITIES) && defined(SIXM_GAMEPLAY_VEHICLES)
    if (capabilities) {
        const auto &models = capabilities->vehicles().catalogue().models;
        if (auto m = models.find(name); m != models.end()) return m->second.key;
    }
#endif
    std::uint64_t key{};
    const auto r = std::from_chars(name.data(), name.data() + name.size(), key, 16);
    return name.size() == 16 && r.ec == std::errc{} && r.ptr == name.data() + name.size() ? key : 0;
}

void Gameplay::suppressPedestrians(const std::string &session, bool on) {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (impl_->capabilities) impl_->capabilities->suppressPedestrians(session, on);
#else
    (void)session, (void)on;
#endif
}

bool Gameplay::arenasEnabled() const { return impl_->arenas->settings().enabled; }
void Gameplay::setArenaWorld(ArenaWorld world) { impl_->arenaWorld = std::move(world); }
void Gameplay::setArenaClient(const std::string &session, bool on) { impl_->arenas->setClient(session, on); }
std::optional<Pose> Gameplay::arenaHome(const std::string &session) const {
    const auto at = impl_->arenas->home(session);
    return at ? std::optional(Pose{at->at.x, at->at.y, normalHeading(at->heading), at->at.z}) : std::nullopt;
}
const arena::Service &Gameplay::arenas() const { return *impl_->arenas; }

bool Gameplay::hoverbikesEnabled() const { return impl_->hoverbikes != nullptr; }
void Gameplay::setHoverWorld(HoverWorld world) { impl_->hoverWorld = std::move(world); }
void Gameplay::hoverMounted(const std::string &session) {
    if (impl_->hoverbikes) impl_->hoverbikes->mounted(session, std::uint64_t(impl_->statusNowMs()));
}

bool Gameplay::robberyWorldEnabled() const { return impl_->robberyWorld != nullptr; }
void Gameplay::setRobberyWorldClient(const std::string &session, bool on) {
    if (impl_->robberyWorld) impl_->robberyWorld->setClient(session, on);
}
void Gameplay::setStarterWeaponsClient(const std::string &session, bool on) { impl_->starterWeapons.setClient(session, on); }
void Gameplay::setInteractClient(const std::string &session, bool on) {
    if (impl_->interact) impl_->interact->setClient(session, on);
}
bool Gameplay::powersEnabled() const { return impl_->powers && impl_->powers->settings().enabled; }
void Gameplay::setPowersClient(const std::string &session, bool on) {
    if (impl_->powers) impl_->powers->setClient(session, on);
}
bool Gameplay::hexEnabled() const { return powersEnabled() && impl_->powers->settings().hex.on; }
void Gameplay::setHexClient(const std::string &session) {
    if (impl_->powers) impl_->powers->setHexClient(session);
}
void Gameplay::setGateAhead(std::function<void(const std::string &, const std::string &, const Pose &)> ahead) { impl_->gateAhead = std::move(ahead); }
bool Gameplay::hexStepped(const std::string &session, const Pose &at) {
    Impl &m = *impl_;
    if (!m.hexes || !m.hexes->stepped(session, at.x, at.y, at.z, std::uint64_t(m.statusNowMs()))) return false;
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (m.capabilities) m.capabilities->steppedThrough(session);
#endif
    return true;
}
Gameplay::PowerAllowance Gameplay::powersOf(const std::string &session) const {
    if (!impl_->powers) return {};
    auto allowed = impl_->powers->allowed(session);
    if (!impl_->moves || !impl_->moves->heldBy(session)) allowed &= std::uint8_t(~PowerState::holding);
    if (!impl_->beams || !impl_->beams->lit(session)) allowed &= std::uint8_t(~PowerState::beam);
    return {allowed, impl_->powers->look(session)};
}
bool Gameplay::powerBeam(const std::string &session, bool on, const std::optional<PowerAim> &aim, std::uint64_t aimMs) {
    return impl_->beams && impl_->beams->step(session, on, aim, aimMs, std::uint64_t(impl_->statusNowMs()));
}
float Gameplay::powerSpeed(const std::string &session) const {
    if (!impl_->powers) return 0.f;
    const auto now = std::uint64_t(impl_->statusNowMs());
    const double thrown = impl_->moves ? impl_->moves->pushSpeed(session, now) : 0;  // by somebody's strength
    return float(std::max(impl_->powers->topSpeed(session, now), thrown));
}
void Gameplay::addPowerSpawn(const Pose &at) {
    if (!impl_->moves || !(impl_->powers->settings().safeSpawnM > 0)) return;
    const float radius = float(impl_->powers->settings().safeSpawnM);
    impl_->moves->addSafe({at.x, at.y, at.z, radius});
    std::cout << "{\"event\":\"power_safe_spawn\",\"x\":" << at.x << ",\"y\":" << at.y << ",\"z\":" << at.z << ",\"radius\":" << radius << "}\n";
}
void Gameplay::powersShowed(const std::string &session, std::uint8_t before, std::uint8_t after) {
    if (impl_->powers) impl_->powers->showed(session, before, after);
    if (impl_->moves && (before & PowerState::flying) && !(after & PowerState::flying)) impl_->moves->landedFlight(session, std::uint64_t(impl_->statusNowMs()));
}

void Gameplay::setVehicleLookClient(const std::string &session, bool on) {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (impl_->capabilities) impl_->capabilities->setVehicleLookClient(session, on);
#else
    (void)session, (void)on;
#endif
}

void Gameplay::linkVehicleEntity(const std::string &vehicleId, Id entity, Id generation) {
#ifdef SIXM_GAMEPLAY_CAPABILITIES
    if (impl_->capabilities) impl_->capabilities->linkVehicleEntity(vehicleId, entity, generation);
#else
    (void)vehicleId, (void)entity, (void)generation;
#endif
}

} // namespace sixm
