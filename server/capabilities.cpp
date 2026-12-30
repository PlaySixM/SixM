#include "server/capabilities.hpp"
#include "protocol/codec.hpp"

#include <msix/server/json.hpp>
#include "shared/heading.hpp"
#include "shared/world_clock.hpp"
#include "shared/json.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <iostream>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace sixm {
namespace gp = msix::gameplay;
namespace scr = msix::script;
namespace srv = msix::server;
namespace fs = std::filesystem;
using scr::Value;

namespace {

// Structured notices use the same whole-record budget as the UI broker.

const Value &field(const Value &table, std::string_view key) {
    static const Value nil;
    const Value *v = table.find(key);
    return v != nullptr ? *v : nil;
}
std::string text(const Value &t, std::string_view key, std::string fallback) {
    const Value &v = field(t, key);
    return v.is_string() ? v.as_string() : fallback;
}
std::int64_t integer(const Value &t, std::string_view key, std::int64_t fallback) {
    const Value &v = field(t, key);
    return v.is_int() ? v.as_int() : fallback;
}
double number(const Value &t, std::string_view key, double fallback) {
    const Value &v = field(t, key);
    return v.is_number() ? v.as_number() : fallback;
}
bool boolean(const Value &t, std::string_view key, bool fallback) {
    const Value &v = field(t, key);
    return v.is_bool() ? v.as_bool() : fallback;
}

Value fromJson(const srv::Json &j) {
    switch (j.kind()) {
    case srv::Json::Kind::Bool: return Value(j.as_bool());
    case srv::Json::Kind::Int: return Value(j.as_int());
    case srv::Json::Kind::Number: return Value(j.as_number());
    case srv::Json::Kind::String: return Value(j.as_string());
    case srv::Json::Kind::Array: {
        Value::Array a;
        for (const auto &x : j.as_array())
            a.push_back(fromJson(x));
        return Value(std::move(a));
    }
    case srv::Json::Kind::Object: {
        Value::Map m;
        for (const auto &[k, v] : j.as_object())
            m.push_back(scr::MapEntry{k, fromJson(v)});
        return Value(std::move(m));
    }
    default: return Value();
    }
}
srv::Json toJson(const Value &v) {
    if (v.is_bool()) return srv::Json(v.as_bool());
    if (v.is_int()) return srv::Json(v.as_int());
    if (v.is_number()) return srv::Json(v.as_number());
    if (v.is_string()) return srv::Json(v.as_string());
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

/// `key` inline, or the JSON file named by `key_file` (relative to the data directory).
Value inlineOrFile(const Value &section, std::string_view key, const fs::path &dir) {
    const std::string file = text(section, std::string(key) + "_file", "");
    if (file.empty())
        return field(section, key);
    std::ifstream in(fs::path(file).is_absolute() ? fs::path(file) : dir / file, std::ios::binary);
    if (!in)
        throw std::runtime_error("gameplay.toml: cannot read " + file);
    std::stringstream ss;
    ss << in.rdbuf();
    // A file the operator configured (the appearance catalogue lists every creator person, ~70 KB): up to 4 MiB, not
    // the 64 KB a network message gets.
    srv::Json::ParseLimits limits;
    limits.max_bytes = 4u << 20;
    auto j = srv::Json::parse(ss.str(), limits);
    if (!j)
        throw std::runtime_error("gameplay.toml " + file + ": " + j.error().message());
    return fromJson(j.value());
}

gp::Location location(const Value &t) {
    // The heading as every game takes it, (-180, 180] (shared/heading.hpp: configs write 0-360).
    return {number(t, "x", 0), number(t, "y", 0), number(t, "z", 0), double(normalHeading(number(t, "heading", 0))), text(t, "world", "")};
}

template <class T>
T must(gp::Result<T> r, const char *what) {
    if (!r)
        throw std::runtime_error(std::string("gameplay.toml ") + what + ": " + r.error().message());
    return std::move(r).value();
}

} // namespace

std::unique_ptr<GameplayCapabilities> GameplayCapabilities::open(const Value &cfg, const fs::path &dir, msix::data::Database &db,
                                                                 gp::GameplayServices &services, gp::SessionCoordinator &sessions,
                                                                 scr::ResourceManager &resources, const std::string &serverId,
                                                                 Notify notify, Gameplay::LookupPose pose,
                                                                 Gameplay::LookupVisible visible) {
    std::unique_ptr<GameplayCapabilities> c(new GameplayCapabilities());
    c->sessions_ = &sessions;
    c->services_ = &services;
    c->resources_ = &resources;
    c->notify_ = std::move(notify);
    c->pose_ = std::move(pose);
    c->visible_ = std::move(visible);

    // [vitals]
    const Value &vs = field(cfg, "vitals");
    gp::VitalsConfig vc;
    vc.armor_absorption_percent = integer(vs, "armor_absorption_percent", 100);
    c->armorShare_ = std::clamp<std::int64_t>(vc.armor_absorption_percent, 0, 100);
    c->runtimeRespawn_=boolean(vs,"runtime_respawn",false);
    c->observeNativeDeaths_=boolean(vs, "observe_native_deaths", true);
    const auto onDeath = text(vs, "on_death", "");
    if (vs.find("on_death") && onDeath != "respawn" && onDeath != "downed")
        throw std::runtime_error("[vitals] on_death must be respawn or downed");
    c->downedMode_ = onDeath == "downed";
    // Downed players remain admitted. Only a real respawn changes the activation.
    if (c->downedMode_) c->runtimeRespawn_ = false;
    vc.respawn_health = integer(vs, "respawn_health", 0);
    vc.respawn_clears_armor = boolean(vs, "respawn_clears_armor", true);
    if (const Value &points = field(vs, "spawn_points"); points.is_array())
        for (const auto &p : points.as_array())
            vc.spawn_points.push_back({text(p, "name", ""), location(p)});
    c->vitals_ = must(gp::VitalsService::create(db, services.characters(), std::move(vc)), "[vitals]");
    c->readCombat(cfg);  // [combat]: shared wanted level, damage between players, regeneration, items (server/combat.cpp)
    if (c->downedMode_ && (!c->combat_.enabled || !c->observeNativeDeaths_ || c->vitals_->spawn_points().empty()))
        throw std::runtime_error("[vitals] on_death=downed needs combat enabled, observe_native_deaths=true and a vitals spawn point");

    // [world]: the capabilities the client runtime publishes, and the server's starting state.
    const Value &ws = field(cfg, "world");
    auto caps = must(gp::WorldCapabilities::from_value(inlineOrFile(ws, "capabilities", dir)), "[world] capabilities");
    gp::WorldConfig wc;
    wc.start_hour = integer(ws, "start_hour", 12);
    wc.start_minute = integer(ws, "start_minute", 0);
    wc.time_scale = number(ws, "time_scale", 1.0);
    // 0.2.43 real-PC audit: a game drops the whole world state with a clock rate outside 0-120 (adapters/larp/
    // world_settings.hpp): clamped here, and in every world.state sent (send()) whatever a resource sets later.
    if (!(wc.time_scale >= 0.0 && wc.time_scale <= maxTimeScale)) {
        const double was = wc.time_scale;
        wc.time_scale = clampTimeScale(was);
        std::cout << "{\"event\":\"config_warning\",\"section\":\"world\",\"key\":\"time_scale\",\"value\":" << (std::isfinite(was) ? was : -1.0)
                  << ",\"used\":" << wc.time_scale << ",\"why\":\"games take 0 to 120\"}\n";
    }
    wc.time_frozen = boolean(ws, "time_frozen", false);
    wc.weather = text(ws, "weather", "");
    wc.max_transition_s = integer(ws, "max_transition_s", 600);
    if (const Value &op = field(ws, "open_places"); !op.is_nil()) {
        if (!op.is_bool()) throw std::runtime_error("gameplay.toml: [world] open_places must be true or false");
        c->openPlaces_ = op.as_bool();
    }
    if (const Value &d = field(ws, "density"); d.is_map())
        for (const auto &e : d.as_map())
            wc.density[e.key] = e.value.as_number(-1);
    if (const Value &cycle = field(ws, "weather_cycle"); cycle.is_array())
        for (const auto &s : cycle.as_array())
            wc.weather_cycle.push_back({text(s, "weather", ""), integer(s, "duration_s", 600), integer(s, "transition_s", -1)});
    // 0.2.43 [world.dynamic_weather]: the server's weather cycle (server/weather_cycle.hpp). It decides the world's
    // first weather too (unless [world] weather names one of its types).
    if (const Value &dw = field(ws, "dynamic_weather"); !dw.is_nil()) {
        const auto bad = [](const std::string &why) { return std::runtime_error("gameplay.toml: [world.dynamic_weather] " + why); };
        if (!dw.is_map()) throw bad("must be a table");
        weather::CycleConfig dyn;
        dyn.enabled = boolean(dw, "enabled", false);
        dyn.min_s = std::llround(number(dw, "min_minutes", 15) * 60);
        dyn.max_s = std::llround(number(dw, "max_minutes", 30) * 60);
        dyn.transition_s = integer(dw, "transition_s", 60);
        dyn.step = static_cast<int>(integer(dw, "step", 1));
        if (const Value &types = field(dw, "types"); types.is_array())
            for (const auto &t : types.as_array())
                dyn.types.push_back({text(t, "name", ""), number(t, "weight", 1), static_cast<int>(integer(t, "level", 0))});
        if (dyn.enabled) {
            if (dyn.types.empty()) throw bad("types is empty");
            if (dyn.min_s < 60 || dyn.max_s < dyn.min_s || dyn.max_s > 7 * 86400) throw bad("needs 1 <= min_minutes <= max_minutes <= 10080");
            if (dyn.transition_s < 0 || dyn.transition_s > wc.max_transition_s) throw bad("transition_s must be 0 to [world] max_transition_s");
            if (dyn.step < 0) throw bad("step must be 0 or more");
            if (!wc.weather_cycle.empty()) throw bad("and [world] weather_cycle cannot both be on: use one");
            bool weighted = false;
            for (const auto &t : dyn.types) {
                if (!caps.weathers.contains(t.name)) throw bad("type \"" + t.name + "\" is not in [world.capabilities] weathers");
                if (!(t.weight >= 0) || t.level < 0 || t.level > 9) throw bad("type \"" + t.name + "\" needs weight >= 0 and level 0-9");
                weighted = weighted || t.weight > 0;
            }
            if (!weighted) throw bad("needs one type with a weight above 0");
            c->weatherCycle_ = std::make_unique<weather::Cycle>(
                std::move(dyn), static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
            wc.weather = c->weatherCycle_->start(static_cast<std::int64_t>(millis()), wc.weather);
        }
    }
    c->world_ = must(gp::WorldStateService::create(std::move(caps), std::move(wc)), "[world]");

    // [vehicles]
    const Value &vh = field(cfg, "vehicles");
    auto catalogue = must(gp::VehicleCatalogue::from_value(inlineOrFile(vh, "catalogue", dir)), "[vehicles] catalogue");
    gp::VehicleConfig vhc;
    vhc.server_id = serverId;
    vhc.max_per_owner = static_cast<std::uint32_t>(std::clamp<std::int64_t>(integer(vh, "max_per_owner", 10), 1, 10'000));
    vhc.max_spawned = static_cast<std::size_t>(std::clamp<std::int64_t>(integer(vh, "max_spawned", 256), 1, 100'000));
    vhc.max_keys = static_cast<std::size_t>(std::clamp<std::int64_t>(integer(vh, "max_keys", 16), 0, 256));
    vhc.max_condition = integer(vh, "max_condition", 1000);
#ifdef SIXM_GAMEPLAY_VEHICLES
    // No speed limit (0.2.41.6): every model gets
    // the service's largest limit, so a driven vehicle is never refused for its speed. The catalogue's max_speed_mps
    // stays readable to resources (msix.vehicles.models) as the model's nominal top speed only.
    for (auto &[id, model] : catalogue.models) model.max_speed_mps = unlimitedSpeedMps;
    vhc.default_max_speed_mps = unlimitedSpeedMps;
    vhc.owner_grace_s = std::clamp<std::int64_t>(integer(vh, "owner_grace_s", 60), 0, 86'400);
    vhc.max_entitlements = static_cast<std::size_t>(std::clamp<std::int64_t>(integer(vh, "max_entitlements", 256), 0, 10'000));
#endif
    c->vehicles_ = must(gp::VehicleService::create(db, std::move(catalogue), vhc), "[vehicles]");
    c->trackDriverPose_ = boolean(vh, "track_driver_pose", false);
    c->driverWrecks_ = boolean(vh, "driver_wrecks", false);
    c->streamRadius_ = std::clamp(number(vh, "stream_radius_m", 400), 1.0, 100'000.0);
    c->airRadius_ = std::clamp(number(vh, "air_stream_radius_m", 3000), c->streamRadius_, 100'000.0);
    c->streamIntervalMs_ = static_cast<unsigned>(1000 / std::clamp<std::int64_t>(integer(vh, "stream_hz", 4), 1, 30));

    // [instances]
    const Value &is = field(cfg, "instances");
    gp::InstanceConfig ic;
    ic.default_instance = text(is, "default_instance", "world");
    ic.max_instances = static_cast<std::size_t>(std::clamp<std::int64_t>(integer(is, "max_instances", 4096), 1, 1'000'000));
    ic.max_members = static_cast<std::size_t>(std::clamp<std::int64_t>(integer(is, "max_members", 1024), 1, 1'000'000));
    c->instances_ = must(gp::InstanceService::create(ic), "[instances]");

#ifdef SIXM_GAMEPLAY_APPEARANCE
    // [character_appearance] (C011): the catalogue the client runtime publishes (inline or
    // catalogue_file). [appearance] keeps the schema 1 capabilities.
    // Without one, schema 2 appearances are refused and msix.appearance reports unsupported;
    // schema 1 documents keep working.
    const Value &as = field(cfg, "character_appearance");
    std::shared_ptr<const gp::AppearanceCatalogue> looks;
    if (const Value doc = inlineOrFile(as, "catalogue", dir); !doc.is_nil())
        looks = must(gp::AppearanceCatalogue::from_value(doc), "[character_appearance] catalogue");
    gp::AppearanceConfig ac;
    if (const auto &models=field(as,"reportable_base_models"); models.is_array()) {
        for (const auto &item : models.as_array()) {
            if (!item.is_string() || !looks || !looks->model(item.as_string()))
                throw std::runtime_error("reportable_base_models requires catalogue model IDs");
            c->reportableModels_.insert(item.as_string());
        }
    }
    // 0.2.42.1 (live 2026-12-16: 0.2.41.x players logged in and never spawned): game clients take player.appearance and
    // peer.appearance only with a catalogue etag they were built for (adapters/larp/peer_models.hpp), and the 0.2.42
    // creator catalogue has a new one, so an older client never reported its model and was never admitted. Model ids are
    // names and every reported model is checked against reportable_base_models, so a catalogue that only adds people can
    // announce an etag older clients know: "8a5a65a38008785d" is accepted by every client since 0.2.38.
    if (const auto &tag = field(as, "client_catalogue_etag"); !tag.is_nil()) {
        const bool hex = tag.is_string() && tag.as_string().size() == 16 &&
                         std::all_of(tag.as_string().begin(), tag.as_string().end(), [](char ch) { return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'); });
        if (!hex || !looks) throw std::runtime_error("[character_appearance] client_catalogue_etag needs a catalogue and 16 lowercase hex digits");
        c->clientCatalogueEtag_ = tag.as_string();
    }
    ac.max_previews = static_cast<std::size_t>(std::clamp<std::int64_t>(integer(as, "max_previews", 256), 1, 100'000));
    ac.preview_idle_ms = std::clamp<std::int64_t>(integer(as, "preview_idle_s", 600), 1, 86'400) * 1000;
    c->appearance_ = must(gp::AppearanceService::create(db, services.characters(), std::move(looks), ac), "[character_appearance]");
#endif

    gp::CapabilityBindingOptions options;
    options.sessions = &sessions;
    if (auto st = gp::bind_capabilities(resources, {c->vehicles_.get(), c->world_.get(), c->vitals_.get(), c->instances_.get(), services.property()}, options); !st)
        throw std::runtime_error("capability bindings: " + st.message());
#ifdef SIXM_GAMEPLAY_VEHICLES
    // Keep the mutating sequence inside one host call. A resource callback may exhaust its
    // execution budget while SQLite is writing, even inside a Lua pcall or cleanup handler.
    // hoverbike: a Skyhook (hoverbike.spawn below), marked in its metadata; spawnedVehicles() gives its driver the grant.
    const auto spawnDriven = [v=c->vehicles_.get()](const scr::NativeCall& call, const Value::Array& args, bool hoverbike) -> scr::Result<Value> {
            using E = scr::ErrorCode;
            if (args.size()!=1 || !args[0].is_map()) return {E::InvalidArgument,"expected one vehicle request"};
            const auto& a=args[0];
            const auto character=text(a,"character_id","");
            const auto model=hoverbike ? std::string("pulsebike") : text(a,"model","");
            const auto previous=text(a,"replace","");
            const auto generation=text(a,"generation","");
            const auto idle=integer(a,"idle_despawn_s",0);
            // bound = false (0.2.41.1): the car is not despawned when its character stops playing. Another player may
            // have taken it; idle_despawn_s cleans it up once nobody is in it.
            const bool bound=!a.find("bound") || !field(a,"bound").is_bool() || field(a,"bound").as_bool();
            const auto& point=field(a,"location");
            const auto finite = [&](std::string_view key) {
                const auto& n = field(point,key);
                return n.is_number() && std::isfinite(n.as_number());
            };
            if (character.empty() || model.empty() || !point.is_map() || !finite("x") || !finite("y") || !finite("z") ||
                !finite("heading") || text(point,"world","").empty() ||
                (a.find("idle_despawn_s") && !field(a,"idle_despawn_s").is_int()) || idle<0 || idle>86400 ||
                (a.find("bound") && !field(a,"bound").is_bool()) ||
                (a.find("replace") && previous.empty()) || (a.find("generation") && generation.empty()) ||
                (previous.empty() != generation.empty()))
                return {E::InvalidArgument,"invalid spawn_driven arguments"};
            if (v->seat_of(character)) return {E::InvalidState,"occupied: get out first"};
            const gp::Owner owner{"character",character};
            if (!previous.empty()) {
                auto old=v->get(previous);
                if (!old || !old.value().temporary || old.value().owner!=owner ||
                    text(old.value().metadata,"resource","")!=call.resource ||
                    std::to_string(old.value().generation)!=generation)
                    return {E::InvalidArgument,"stale: previous car not owned by this resource and character"};
                if (std::any_of(old.value().seats.begin(),old.value().seats.end(),[](const auto& id){return !id.empty();}))
                    return {E::InvalidState,"occupied: previous car still has occupants"};
            }
            const std::string resource(call.resource);
            const auto flight = integer(a, "flight_speed", 0);
            if (a.find("flight_speed") && (resource != "vehicles.freeroam" || model != "pulsebike" ||
                !field(a, "flight_speed").is_int() || flight < 15 || flight > 75))
                return {E::InvalidArgument, "invalid flight request"};
            if (hoverbike && flight) return {E::InvalidArgument, "invalid flight request"};
            const Value metadata = hoverbike
                ? Value::map({{"resource",Value(resource)}, {"hoverbike",Value(true)}})
                : flight
                ? Value::map({{"resource",Value(resource)}, {"flight_speed",Value(flight)}})
                : Value::map({{"resource",Value(resource)}});
            auto created=v->spawn_temporary(gp::Actor{"resource:"+resource},owner,model,location(point),
                                            {bound ? character : std::string(),idle},"",metadata);
            if (!created) return {E::InvalidState,created.error().message()};
            const auto& car=created.value();
            const auto rollback=[&](const std::string& why) -> scr::Result<Value> {
                auto removed=v->despawn(car.id,"spawn_failed");
                if (!removed) {
                    std::cerr << "vehicle replacement rollback failed for " << car.id << ": " << removed.error().message() << '\n';
                    return {E::InvalidState,"vehicle replacement cleanup failed"};
                }
                return {E::InvalidState,why};
            };
            const auto seat=v->enter(car.id,car.generation,character,0);
            if (!seat) return rollback(seat.error().message());
            if (!previous.empty()) {
                const auto retired=v->despawn(previous,"replaced");
                if (!retired) return rollback(retired.error().message());
            }
            return Value::map({{"vehicle_id",Value(car.id)},{"generation",Value(std::to_string(car.generation))}});
        };
    auto driven = resources.register_function("vehicles.spawn_driven", "vehicles.manage",
        [spawnDriven](const scr::NativeCall& call, const Value::Array& args) { return spawnDriven(call, args, false); },
        "Spawns a bound temporary car with its driver, optionally replacing an empty car of the same character and resource");
    if (!driven) throw std::runtime_error("vehicles.spawn_driven: "+driven.message());
    auto hovering = resources.register_function("hoverbike.spawn", "sixm.hoverbike",
        [spawnDriven, self=c.get()](const scr::NativeCall& call, const Value::Array& args) -> scr::Result<Value> {
            if (!self->hoverFlags_) return {scr::ErrorCode::InvalidState, "off: [hoverbike] enabled is not true in gameplay.toml"};
            const auto flying = [&] {
                int n = 0;
                for (const auto &car : self->vehicles_->spawned()) n += boolean(car.metadata, "hoverbike", false);
                return n;
            };
            const bool replaces = args.size() == 1 && args[0].is_map() && !text(args[0], "replace", "").empty();
            if (flying() - (replaces ? 1 : 0) >= self->hoverMost_) return {scr::ErrorCode::InvalidState, "limit: no more hoverbikes on this server now"};
            return spawnDriven(call, args, true);
        }, "Spawns a Skyhook hoverbike with its rider: {character_id, location, idle_despawn_s?, bound?, replace?, generation?} as vehicles.spawn_driven");
    if (!hovering) throw std::runtime_error("hoverbike.spawn: "+hovering.message());
#endif
#ifdef SIXM_GAMEPLAY_APPEARANCE
    {
        gp::CapabilityBindingOptions ao = options;
        ao.route_events = false;  // the sink below routes them, with notices
        if (auto st = gp::bind_appearance(resources, *c->appearance_, ao); !st)
            throw std::runtime_error("appearance bindings: " + st.message());
    }
    // The creator's people and each session's saved look (permission sixm.looks; online.creator): a reported model that
    // is one of the creator's people is accepted only when it is the look the session saved. Other reportable models
    // (the story character) and "unavailable" stay accepted, so a modified client cannot show itself as another of the
    // creator's people without saving it (audit 0.2.39 round 2, L6). Without online.creator nothing changes.
    {
        GameplayCapabilities *looks = c.get();
        auto people = resources.register_function("looks.people", "sixm.looks",
            [looks](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
                const Value *list = args.size() == 1 && args[0].is_map() ? &field(args[0], "models") : nullptr;
                if (!list || !list->is_array() || list->as_array().size() > 4096)
                    return scr::Status{scr::ErrorCode::InvalidArgument, "looks.people({models = {...}})"};
                std::set<std::string> ids;
                for (const auto &m : list->as_array())
                    if (m.is_string() && looks->reportableModels_.contains(m.as_string())) ids.insert(m.as_string());
                looks->creatorModels_ = std::move(ids);
                return Value(std::int64_t(looks->creatorModels_.size()));
            }, "The character creator's people: reported models a session may show only as its saved look");
        if (!people) throw std::runtime_error("looks.people: " + people.message());
        auto expect = resources.register_function("looks.expect", "sixm.looks",
            [looks](const scr::NativeCall &, const Value::Array &args) -> scr::Result<Value> {
                if (args.size() != 1 || !args[0].is_map())
                    return scr::Status{scr::ErrorCode::InvalidArgument, "looks.expect({session = ..., model = id or \"\"})"};
                const std::string session = text(args[0], "session", ""), model = text(args[0], "model", "");
                if (session.empty() || session.size() > 128 || model.size() > 64)
                    return scr::Status{scr::ErrorCode::InvalidArgument, "looks.expect needs a session and a model (\"\": the story character)"};
                looks->expectedLooks_[session] = model;
                return Value(true);
            }, "The look a session saved (a creator person's id, or \"\" for the story character or no look)");
        if (!expect) throw std::runtime_error("looks.expect: " + expect.message());
    }
#endif
    // Events go to the resources (with the character's session) and become notices.
    GameplayCapabilities *self = c.get();
    gp::EventSink sink = [self](std::string_view event, const Value &payload) {
        const Value p = gp::with_session(self->sessions_, payload);
        self->resources_->emit(event, p);
        self->forward(event, p);
        if (self->downedMode_ && event == "gameplay.player.died") {
            auto notice = p;
            const auto source = text(p, "source", "");
            if (!source.empty() && source != text(p, "character_id", "") && self->sessions_->session_of_character(source)) {
                notice.set("damage_cause", text(p, "cause", ""));
                notice.set("cause", "player");
            }
            self->resources_->emit("gameplay.player.downed", notice);
        }
    };
    c->vitals_->set_event_sink(sink);
    if (c->downedMode_) {
        auto revive = resources.register_function("players.revive", "vitals.manage",
            [self, &db, &services, sink](const scr::NativeCall&, const Value::Array& args) -> scr::Result<Value> {
                using E = scr::ErrorCode;
                if (args.size() != 1 || !args.front().is_map() || !field(args.front(), "health").is_int())
                    return {E::InvalidArgument, "expected character_id and integer health"};
                const auto character = text(args.front(), "character_id", "");
                const auto hp = integer(args.front(), "health", 0);
                const auto session = self->sessions_->session_of_character(character);
                if (!session || !self->dead(*session) || !self->pose_)
                    return {E::NotFound, "character is not downed in this world"};
                const auto at = self->pose_(*session);
                const auto current = self->vitals_->get(character);
                if (!at || !current || current.value().state != "dead" || hp < 1 || hp > current.value().max_health)
                    return {E::InvalidArgument, "need an admitted downed character and health in 1..max_health"};
                // The SDK chooses respawn health at service creation. A short-lived
                // view of the same store commits one transition at the requested HP.
                gp::VitalsConfig cfg;
                cfg.respawn_health = hp;
                auto service = gp::VitalsService::create(db, services.characters(), std::move(cfg));
                if (!service) return {E::InvalidArgument, "revive service unavailable"};
                service.value()->set_event_sink([sink](std::string_view event, const Value &payload) {
                    auto p = payload;
                    if (event == "gameplay.player.respawned") p.set("revived", true);
                    sink(event, p);
                });
                const auto &pos = at->pose;
                auto restored = service.value()->respawn(character, {pos.x, pos.y, pos.z, pos.heading, ""});
                if (!restored) return {E::InvalidArgument, "cannot revive this character"};
                return gp::to_value(restored.value());
            }, "Revive an admitted downed character in place at the specified health");
        if (!revive) throw std::runtime_error("players.revive: " + revive.message());
    }
    c->world_->set_event_sink(sink);
    c->vehicles_->set_event_sink(sink);
    c->instances_->set_event_sink(sink);
#ifdef SIXM_GAMEPLAY_APPEARANCE
    c->appearance_->set_event_sink(sink);
#endif
    return c;
}

GameplayCapabilities::~GameplayCapabilities() = default;

void GameplayCapabilities::updateWeather() {
    if (!weatherCycle_ || !weatherCycle_->enabled()) return;
    const Id now = millis();
    if (weatherChecked_ && now - weatherChecked_ < 1000) return;
    weatherChecked_ = now;
    const std::string current = world_->snapshot().weather;
    const std::string next = weatherCycle_->update(static_cast<std::int64_t>(now), current);
    if (next.empty()) return;
    // world.state goes to every playing session (gameplay.world.changed, forward()); each game blends over transition_s.
    const auto st = world_->set_weather(next, weatherCycle_->transitionS());
    std::cout << "{\"event\":\"weather_changed\",\"by\":\"cycle\",\"weather\":" << srv::Json(next).dump() << ",\"previous\":"
              << srv::Json(current).dump() << ",\"transition_s\":" << weatherCycle_->transitionS() << ",\"ok\":" << (st.ok() ? "true" : "false")
              << ",\"next_change_in_s\":" << (weatherCycle_->nextChangeMs() - static_cast<std::int64_t>(now)) / 1000 << "}\n";
}

GameplayReply GameplayCapabilities::holdWeather(const std::string &name) {
    if (auto st = world_->set_weather(name, 10); !st) return {false, st.message()};
    if (weatherCycle_) weatherCycle_->hold(true, static_cast<std::int64_t>(millis()));
    std::cout << "{\"event\":\"weather_changed\",\"by\":\"operator\",\"weather\":" << srv::Json(name).dump() << ",\"held\":"
              << (weatherCycle_ && weatherCycle_->enabled() ? "true" : "false") << "}\n";
    return {true, {}};
}

GameplayReply GameplayCapabilities::resumeWeatherCycle() {
    if (!weatherCycle_ || !weatherCycle_->enabled()) return {false, "this server has no weather cycle ([world.dynamic_weather])"};
    weatherCycle_->hold(false, static_cast<std::int64_t>(millis()), world_->snapshot().weather);
    weatherChecked_ = 0;
    updateWeather();
    return {true, {}};
}

std::string GameplayCapabilities::weatherMode() const {
    if (!weatherCycle_ || !weatherCycle_->enabled()) return {};
    return weatherCycle_->held() ? "held (/weather auto resumes the cycle)" : "cycle";
}

void GameplayCapabilities::suppressPedestrians(const std::string &session, bool on) {
    auto [it, fresh] = pedGate_.try_emplace(session);
    if (!fresh && it->second.on == on) return;
    it->second.on = on;
    if (playing_.contains(session) && world_) send(session, "world.state", gp::to_value(world_->snapshot()));
}

void GameplayCapabilities::send(const std::string &session, const std::string &name, const Value &data) {
    if (session.empty() || !notify_)
        return;
    // 0.2.43 shared pedestrians: a session that shows the server's pedestrians gets pedestrians = 0. Its revisions are its
    // own, strictly rising, so a re-send after a change is never taken for an old record (adapters/larp/world_settings.hpp).
    Value gated;
    const Value *payload = &data;
    // 0.2.43 real-PC audit: a clock rate above maxTimeScale makes the game drop the whole world state: sent clamped.
    if (name == "world.state" && data.is_map())
        if (const Value *clock = data.find("clock"); clock && clock->is_map())
            if (const Value *scale = clock->find("time_scale");
                scale && scale->is_number() && !(scale->as_number() >= 0.0 && scale->as_number() <= maxTimeScale)) {
                gated = data;
                Value fixed = *clock;
                fixed.set("time_scale", Value(clampTimeScale(scale->as_number())));
                gated.set("clock", std::move(fixed));
                payload = &gated;
            }
    if (name == "world.state" && data.is_map())
        if (auto g = pedGate_.find(session); g != pedGate_.end()) {
            if (payload != &gated) gated = data;
            if (const Value *d = data.find("density"); g->second.on && d && d->is_map()) {
                Value density = *d;
                density.set("pedestrians", Value(0.0));
                gated.set("density", std::move(density));
            }
            const Value *r = data.find("revision");
            const std::int64_t revision = std::max<std::int64_t>(r && r->is_int() ? r->as_int() : 1, g->second.revision + 1);
            g->second.revision = revision;
            gated.set("revision", Value(revision));
            payload = &gated;
        }
    std::string text = srv::Json::object({{"t", srv::Json("event")}, {"name", srv::Json(name)}, {"data", toJson(*payload)}, {"script", srv::Json(false)}})
                           .dump();
    if (text.size() > maxText) // Signal overflow without sending a partial document.
        text = srv::Json::object({{"t", srv::Json("event")}, {"name", srv::Json(name + ".too_large")}, {"data", srv::Json::object()}, {"script", srv::Json(false)}})
                   .dump();
    notify_(session, std::move(text));
}

void GameplayCapabilities::forward(std::string_view event, const Value &p) {
    const std::string session = text(p, "session", "");
    combatEvent(event, p);
    if (event == "gameplay.world.changed") {
        for (const auto &[s, character] : playing_)
            send(s, "world.state", p);
    } else if (event == "gameplay.player.vitals_changed") {
        if (text(p, "state", "") == "dead") deadSessions_.insert(session);
        else deadSessions_.erase(session);
        send(session, "player.vitals", p);
    } else if (event == "gameplay.player.damaged") {
        send(session, "player.damaged", Value::map({{"cause", field(p, "cause")}, {"source", field(p, "source")},
                                                   {"health_lost", field(p, "health_lost")}, {"armor_lost", field(p, "armor_lost")},
                                                   {"killed", field(p, "killed")}}));
    } else if (event == "gameplay.player.died") {
        nativeDeaths_.erase(session);  // A credited hit or a script already resolved the death.
        const auto character = text(p, "character_id", "");
        if (vehicles_->seat_of(character)) (void)vehicles_->leave(character, "died");
        // The killer's name when another player's hit killed (combat: the source is the attacker's character).
        std::string killer;
        if (const auto source = text(p, "source", ""); !source.empty() && source != character)
            if (const auto s = sessions_->session_of_character(source)) killer = displayName(*s);
        send(session, "player.died", Value::map({{"cause", text(p, "cause", "")}, {"deaths", integer(p, "deaths", 0)}, {"killer", killer}}));
    } else if (event == "gameplay.player.respawned") {
        nativeDeaths_.erase(session);
#ifdef SIXM_GAMEPLAY_APPEARANCE
        if ((runtimeRespawn_ || (downedMode_ && !boolean(p, "revived", false))) && playing_.contains(session)) {
            observedModels_.erase(session);
            characterSelections_[session]=++nextCharacterSelection_;
            sendOwnAppearance(session,playing_.at(session));
        }
#endif
        auto result = Value::map({{"location", field(p, "location")}, {"health", integer(p, "health", 0)}, {"armor", integer(p, "armor", 0)},
                                  {"protected_ms", std::int64_t(combat_.enabled ? combat_.spawnProtectionMs : 0)}});
        if (boolean(p, "revived", false)) result.set("revived", true);
        send(session, "player.respawned", result);
    } else if (event == "gameplay.instance.entered") {
        const auto character = text(p, "character_id", "");
        if (!character.empty() && vehicles_->seat_of(character))
            (void)vehicles_->leave(character, "instance_changed");
        send(session, "player.instance", Value::map({{"instance", text(p, "instance", "")}, {"interior_id", text(p, "interior_id", "")},
                                                    {"property_id", text(p, "property_id", "")}, {"location", field(p, "location")}}));
        lastStream_ = 0;  // what the player is shown changes with the instance
    }
#ifdef SIXM_GAMEPLAY_APPEARANCE
    // Previews go to their owner only; nobody else sees an appearance before it is committed.
    if (event == "gameplay.appearance.preview_started" || event == "gameplay.appearance.preview_changed") {
        resetLoot(text(p, "owner", ""), "creator");  // the creator's body has no wallet of the character's
        sendDocument(text(p, "owner", ""), "appearance.preview",
                     Value::map({{"preview_id", text(p, "preview_id", "")}, {"character_id", text(p, "character_id", "")}, {"state", "active"},
                                 {"base_revision", integer(p, "base_revision", 0)}, {"revision", integer(p, "version", 0)}, {"view", field(p, "view")},
                                 {"catalogue", catalogueTag()}}),
                     field(p, "appearance"));
    } else if (event == "gameplay.appearance.preview_ended") {
        resetLoot(text(p, "owner", ""), "creator");
        Value ended = Value::map({{"preview_id", text(p, "preview_id", "")}, {"character_id", text(p, "character_id", "")}, {"state", "ended"},
                                  {"reason", text(p, "reason", "")}});
        if (field(p, "revision").is_int())
            ended.set("revision", integer(p, "revision", 0));
        send(text(p, "owner", ""), "appearance.preview", ended);
    }
#endif
    // The vehicle service let a driven vehicle catch up after a run of refused samples (msix_gameplay 0.5.1).
    if (event == "gameplay.vehicle.recovered")
        std::cout << "{\"event\":\"vehicle_recovered\",\"vehicle_id\":\"" << jsonEscape(text(p, "vehicle_id", "")) << "\",\"refused\":"
                  << integer(p, "refused", 0) << ",\"after_ms\":" << integer(p, "after_ms", 0) << ",\"jump_m\":" << number(p, "jump_m", 0) << "}\n";
    // Evidence for operators (0.2.41.6): every spawn and despawn, so "my car didn't come" can be told apart from a
    // refusal (resource_log) or a game that did not create it (the client's log).
    if (event == "gameplay.vehicle.spawned" || event == "gameplay.vehicle.despawned") {
        const Value &at = field(p, "location");
        std::cout << "{\"event\":\"" << (event == "gameplay.vehicle.spawned" ? "vehicle_spawned" : "vehicle_despawned")
                  << "\",\"vehicle_id\":\"" << jsonEscape(text(p, "vehicle_id", "")) << "\",\"model\":\"" << jsonEscape(text(p, "model", ""))
                  << "\",\"reason\":\"" << jsonEscape(text(p, "reason", "")) << "\",\"x\":" << std::round(number(at, "x", 0))
                  << ",\"y\":" << std::round(number(at, "y", 0)) << ",\"z\":" << std::round(number(at, "z", 0)) << "}\n";
    }
    // Vehicle events need no forwarding of their own: the next stream pass sends the state.
    if (event.starts_with("gameplay.vehicle."))
        lastStream_ = 0;
}

void GameplayCapabilities::sendCombat(const std::string &session) {
    const bool pvp = combat_.pvp || inArena(session);  // an arena's own rules say who may hurt whom
    send(session, "player.combat", Value::map({{"regen", combat_.regen && healthShown_}, {"pvp", pvp}, {"wanted_share", combat_.wantedShare},
                                               {"downed", downedMode_},
                                               {"loot", combat_.lootEnabled && healthShown_ && services_ && services_->economy()},
                                               {"players_takedowns", combat_.playersTakedowns}, {"players_push", combat_.playersPush},
                                               // review fix 8: the victim's game reports car hits ("combat-struck")
                                               {"vehicle_hits", combat_.vehicleHits && pvp},
                                               // follow-up: shared NPCs' games report remote players' crimes
                                               {"witness_reports", combat_.witnessReports}}));
}

void GameplayCapabilities::observe(std::string_view event, const Value &p) {
    const std::string session = text(p, "session", "");
    if (event == "session.character_activated") {
        nativeDeaths_.erase(session);
        const std::string character = text(p, "character_id", "");
        playing_[session] = character;
        characterSelections_[session] = ++nextCharacterSelection_;
        loot_.forget(session);  // NPC loot: another character's wallet, kills and baseline start afresh
        pvp_.join(combat_, character);  // PvP protection: the server's default the first time; a returning character keeps its own
        send(session, "world.state", gp::to_value(world_->snapshot()));
        // The story decides which places are open; with [world] open_places every player's game opens the same list.
        send(session, "world.places", Value::map({{"open", openPlaces_}}));
        if (combat_.enabled)  // the game module switches its own health recharge off where the server regenerates (and
                              // the game shows the server's health: audit 0.2.40 S1)
            // loot: NPC loot is credited here, so the game module keeps the game's wallet low (adapters/larp/wallet_float.hpp).
        {
            sendCombat(session);
            sendPvp(session);  // after player.combat (0.2.43)
        }
        if (auto v = vitals_->get(character)) {
            const auto payload = gp::to_value(v.value());
            if (text(payload, "state", "") == "dead") deadSessions_.insert(session);
            else deadSessions_.erase(session);
            if (downedMode_ && deadSessions_.contains(session))
                if (const auto at = downedPositions_.find(character); at != downedPositions_.end())
                    respawnTargets_[session] = at->second;
            send(session, "player.vitals", payload);
        }
        sendOwnAppearance(session, character);  // restores the stored appearance on every login
#ifdef SIXM_GAMEPLAY_VEHICLES
        vehicles_->character_returned(character);  // its bound vehicles stay
#endif
        lastStream_ = 0;
    } else if (event == "session.character_deactivated" || event == "session.suspended") {
        // A player who stops playing or loses the connection leaves any vehicle seat.
        const std::string character = text(p, "character_id", "");
        if (!character.empty() && vehicles_->seat_of(character))
            (void)vehicles_->leave(character, event == "session.suspended" ? "suspended" : "deactivated");
        if (!character.empty())
            instances_->forget(character, event == "session.suspended" ? "suspended" : "deactivated");
#ifdef SIXM_GAMEPLAY_VEHICLES
        if (!character.empty())
            vehicles_->character_left(character);  // bound vehicles despawn after [vehicles] owner_grace_s
#endif
        // A connection that switches character stays open: clear the vehicles it was shown.
        if (event == "session.character_deactivated")
            if (auto it = streamed_.find(session); it != streamed_.end())
                for (const auto &[vehicle, state] : it->second)
                    send(session, "vehicle.removed", Value::map({{"vehicle_id", vehicle}}));
        forget(session);
    } else if (event == "session.closed") {
        forget(session);
    } else if (event == "gameplay.character.appearance_changed") {
        // Resent to every viewer on the next pass.
        const std::string character = text(p, "character_id", "");
        for (const auto &[s, c] : playing_)
            if (c == character) {
                appearanceOf_.erase(s);
                sendOwnAppearance(s, character);
                resetLoot(s, "appearance");  // the game puts the player in another body: its wallet reads 0 for a moment
            }
        lastStream_ = 0;
    }
}

void GameplayCapabilities::forget(const std::string &session) {
    forgetCombat(session);
#ifdef SIXM_GAMEPLAY_APPEARANCE
    observedModels_.erase(session);
    expectedLooks_.erase(session);
#endif
    deadSessions_.erase(session);
    nativeDeaths_.erase(session);
    healthReportAt_.erase(session);
    playing_.erase(session);
    characterSelections_.erase(session);
    for (auto &[viewer, sent] : appearanceSent_) sent.erase(session);
    streamed_.erase(session);
    looks_.forgetViewer(session);
    appearanceSent_.erase(session);
    appearanceOf_.erase(session);
#ifdef SIXM_GAMEPLAY_APPEARANCE
    appearance_->forget_owner(session);  // a preview ends with its owner's session or character
#endif
}

void GameplayCapabilities::observeNativeDeath(const std::string &session, Id selection) {
    // With runtime respawn enabled the client already reports vitals-observed
    // and holds an incoming vehicle hit for attribution. Leave that path alone.
    if (inArena(session)) return;  // its game says so itself ("vitals-observed 0"), and the arena decides
    if (!observeNativeDeaths_ || runtimeRespawn_ || !healthShown_ || !combat_.enabled ||
        !selection || !playing_.contains(session) || deadSessions_.contains(session)) return;
    nativeDeaths_.try_emplace(session, PendingDeath{selection, millis() + 400});
}

void GameplayCapabilities::updateNativeDeaths() {
    if (nativeDeaths_.empty()) return;
    const Id now = millis();
    // Remove each observation before firing synchronous gameplay events. A
    // handler may release this session or resolve a different pending death.
    std::vector<std::string> due;
    for (const auto &[session, pending] : nativeDeaths_)
        if (now >= pending.due) due.push_back(session);
    for (const auto &session : due) {
        const auto pending = nativeDeaths_.find(session);
        if (pending == nativeDeaths_.end() || now < pending->second.due) continue;
        const Id selection = pending->second.selection;
        const auto cause = pending->second.cause;
        nativeDeaths_.erase(pending);
        const auto active = characterSelections_.find(session);
        const auto owner = playing_.find(session);
        if (active == characterSelections_.end() || Id(active->second) != selection ||
            owner == playing_.end() || deadSessions_.contains(session)) continue;
        const auto character = owner->second;
        // This can only lower the reporting character's own vitals. Use the
        // normal service so death, vehicle release and Lua events agree.
        if (auto v = vitals_->get(character); v && v.value().state == "alive")
            (void)vitals_->kill(character, cause, "game");
    }
}

void GameplayCapabilities::update() {
    world_->update();
    updateWeather();
    updateNativeDeaths();
    updateCombat();
#ifdef SIXM_GAMEPLAY_APPEARANCE
    appearance_->update();
#endif
    const Id now = millis();
    if (lastStream_ != 0 && now - lastStream_ < streamIntervalMs_)
        return;
    lastStream_ = now;
#ifdef SIXM_GAMEPLAY_VEHICLES
    (void)vehicles_->update();  // bound and idle spawns
#endif
    if (trackDriverPose_ && pose_)
        updateDrivenVehicles();
    streamVehicles();
    streamAppearances();
}

void GameplayCapabilities::updateDrivenVehicles() {
    for (const auto &vehicle : vehicles_->spawned()) {
        if (vehicle.seats.empty() || vehicle.seats.front().empty())
            continue;
        // A vehicle a client drives with full samples (C013) is not derived from the avatar.
        if (auto sampled = vehicleSampledAt_.find(vehicle.id); sampled != vehicleSampledAt_.end() && millis() - sampled->second < 1000)
            continue;
        const auto &driver = vehicle.seats.front();
        auto session = sessions_->session_of_character(driver);
        if (!session || !playing_.contains(*session) || playing_.at(*session) != driver)
            continue;
        const auto instance = instances_->of(driver).instance;
        const auto &at = vehicle.location;
        if (instance != (at.world.empty() ? instances_->default_instance() : at.world))
            continue;
        const auto source = pose_(*session);
        if (!source)
            continue;
        const auto &p = source->pose;
        if (p.x == at.x && p.y == at.y && p.z == at.z && p.heading == at.heading)
            continue;
        // The normal driver service checks the seat, generation and movement envelope.
        // On refusal the previous accepted transform stays authoritative.
        (void)vehicles_->drive(vehicle.id, vehicle.generation, driver, {p.x, p.y, p.z, p.heading, at.world});
    }
}

void GameplayCapabilities::streamVehicles() {
    const auto spawned = vehicles_->spawned();
    // 0.2.43: each spawn's look (server/vehicle_looks.hpp), from its record's metadata.look and the games' reports.
    {
        std::set<std::string> ids;
        const Id now = millis();
        for (const auto &v : spawned) {
            ids.insert(v.id);
            using Seed = VehicleLookBook::Seed;
            const auto seed = looks_.observe(v.id, v.generation, text(v.metadata, "look", ""), now);
            if (seed == Seed::invalid || seed == Seed::changed)
                std::cout << "{\"event\":\"" << (seed == Seed::invalid ? "vehicle_look_refused" : "vehicle_look") << "\",\"vehicle_id\":\""
                          << jsonEscape(v.id) << "\",\"generation\":" << v.generation << ",\"source\":\"metadata\",\"rev\":" << looks_.rev(v.id) << "}\n";
            // 0.2.43 fix 3: a new driver drops the last driver's condition (their own comes with their first report).
            std::string driverSession;
            if (!v.seats.empty() && !v.seats.front().empty())
                if (const auto ds = sessions_->session_of_character(v.seats.front()); ds && playing_.contains(*ds) && playing_.at(*ds) == v.seats.front())
                    driverSession = *ds;
            if (looks_.driver(v.id, driverSession))
                std::cout << "{\"event\":\"vehicle_look\",\"vehicle_id\":\"" << jsonEscape(v.id) << "\",\"generation\":" << v.generation
                          << ",\"source\":\"driver_changed\",\"rev\":" << looks_.rev(v.id) << "}\n";
        }
        looks_.retain(ids);
    }
    for (const auto &[session, character] : playing_) {
        std::optional<Pose> at;
        if (pose_)
            if (auto s = pose_(session))
                at = s->pose;
        const auto seat = vehicles_->seat_of(character);
        const std::string here = instances_->of(character).instance;
        auto &sent = streamed_[session];
        const bool lookClient = looks_.client(session);
        std::set<std::string> current;
        for (const auto &v : spawned) {
            const bool inside = seat && seat->vehicle_id == v.id;
            const std::string there = v.location.world.empty() ? instances_->default_instance() : v.location.world;
            bool near = false;
            if (there != here) continue;
            if (at) {
                const double dx = v.location.x - at->x, dy = v.location.y - at->y, dz = v.location.z - at->z;
                near = dx * dx + dy * dy + dz * dz <= streamRadius_ * streamRadius_;
            }
            if (!inside && !near)
                continue;
            // Occupants as sessions: clients know players by session, not by character.
            Value::Array seats, seatEntities;
            for (const auto &occupant : v.seats) {
                const auto s = occupant.empty() ? std::optional<std::string>{} : sessions_->session_of_character(occupant);
                const bool current = s && playing_.contains(*s) && playing_.at(*s)==occupant &&
                                     instances_->of(occupant).instance==here;
                seats.emplace_back(current ? Value(*s) : Value(false));
                const auto spatial = current && pose_ ? pose_(*s) : std::nullopt;
                seatEntities.emplace_back(spatial ? Value(std::to_string(spatial->entity)) : Value(false));
            }
            if (const auto *ai = arenas_ ? arenas_->aiAt(v.id) : nullptr) {
                if (seats.empty()) seats.emplace_back(false), seatEntities.emplace_back(false);
                seats.front() = Value(std::to_string(ai->id)), seatEntities.front() = Value(std::to_string(ai->entity));
            }
            const Value state = Value::map({{"vehicle_id", v.id}, {"generation", std::to_string(v.generation)}, {"model", v.model},
                                            {"stream_interval_ms", std::int64_t(streamIntervalMs_)}, {"plate", v.plate}, {"locked", v.locked}, {"condition", v.condition},
                                            {"x", v.location.x}, {"y", v.location.y}, {"z", v.location.z}, {"heading", double(normalHeading(v.location.heading))},
                                            {"world", v.location.world}, {"seats", Value(std::move(seats))},
                                            {"seat_entities", Value(std::move(seatEntities))}});
            Value extended = state;
            if (auto e = vehicleEntities_.find(v.id); e != vehicleEntities_.end() && e->second.generation==v.generation)
                extended.set("entity", std::to_string(e->second.entity));
            // 0.2.43 fix (two-client test 2026-12-18): whether this player may get in (an unlocked car, or the owner
            // or a key holder of a locked one): its game locks the copy's doors only when not (vehicle_client.hpp).
            if (v.locked) {
                const auto access = vehicles_->has_access(v.id, character);
                extended.set("access", access && access.value());
            }
#ifdef SIXM_GAMEPLAY_VEHICLES
            extended.set("health", Value::map({{"engine", v.health.engine}, {"body", v.health.body}, {"tank", v.health.tank}}));
            extended.set("temporary", v.temporary);
#endif
            if (lookClient) extended.set("look_rev", std::to_string(looks_.rev(v.id)));  // 0.2.43: "0" no look yet
            const std::string key = extended.to_string();
            current.insert(v.id);
            if (auto it = sent.find(v.id); it == sent.end() || it->second != key) {
                sent[v.id] = key;
                send(session, "vehicle.state", extended);
            }
            // 0.2.43: the look on stream enter and on change only, after the state that names the spawn.
            if (auto look = looks_.deliver(session, v.id)) {
                Value data = Value::map({{"vehicle_id", v.id}, {"generation", std::to_string(look->generation)},
                                         {"rev", std::to_string(look->rev)}, {"look", look->look}});
                if (!look->state.empty()) data.set("state", look->state);  // 0.2.43 fix 3: the car's condition, radio track
                if (auto e = vehicleEntities_.find(v.id); e != vehicleEntities_.end() && e->second.generation == v.generation)
                    data.set("entity", std::to_string(e->second.entity));
                send(session, "vehicle.look", data);
            }
        }
        for (auto it = sent.begin(); it != sent.end();) {
            if (current.contains(it->first)) {
                ++it;
                continue;
            }
            send(session, "vehicle.removed", Value::map({{"vehicle_id", it->first}}));
            looks_.left(session, it->first);
            it = sent.erase(it);
        }
    }
}

} // namespace sixm

namespace sixm {

#ifdef SIXM_GAMEPLAY_APPEARANCE
std::string GameplayCapabilities::catalogueTag() const {
    const auto &cat = appearance_->catalogue();
    if (!cat) return {};
    return clientCatalogueEtag_.empty() ? cat->etag() : clientCatalogueEtag_;
}
std::string GameplayCapabilities::reportedModel(const std::string &session) const {
    const auto it=observedModels_.find(session);
    return it==observedModels_.end() ? std::string{} : it->second.name;
}
Id GameplayCapabilities::selectedActivation(const std::string &session) const {
    const auto it=characterSelections_.find(session);
    return it==characterSelections_.end() ? 0 : it->second;
}
Id GameplayCapabilities::readySelection(const std::string &session) const {
    if (runtimeRespawn_ && deadSessions_.contains(session)) return 0;
    const auto selection = characterSelections_.find(session);
    const auto model = observedModels_.find(session);
    return selection != characterSelections_.end() && model != observedModels_.end() &&
           reportableModels_.contains(model->second.name) ? selection->second : 0;
}
bool GameplayCapabilities::suspendRuntime(const std::string &session,const std::string &activation) {
    const auto selected=selectedActivation(session);
    if (!selected || activation!=std::to_string(selected)) return false;
    auto &observed=observedModels_[session];
    if (observed.name!="unavailable") observed={"unavailable",observed.revision+1,0};
    resetLoot(session, "runtime");
    return true;
}
bool GameplayCapabilities::reportModel(const std::string &session, const std::string &activation, const std::string &model) {
    const auto owner=characterSelections_.find(session);
    if ((runtimeRespawn_ && deadSessions_.contains(session)) || owner==characterSelections_.end() || activation!=std::to_string(owner->second) || reportableModels_.empty() ||
        (model!="unavailable" && !reportableModels_.contains(model)))
        return false;
    // One of the creator's people: only the one this session saved (looks.expect). No saved look: none of them.
    if (creatorModels_.contains(model)) {
        const auto want=expectedLooks_.find(session);
        if (want==expectedLooks_.end() || want->second!=model) return false;
    }
    auto &observed=observedModels_[session];
    if (observed.name==model) return true;
    const auto now=millis();
    if (observed.revision && now-observed.changedAt<1500) return false;
    observed={model,observed.revision+1,now};
    resetLoot(session, "model");  // another body: the wallet the game shows next is not a pickup
    return true;
}
#endif
void GameplayCapabilities::streamAppearances() {
    if (!visible_)
        return;
    for (const auto &[viewer, character] : playing_) {
        auto peers = visible_(viewer);
        auto &sent = appearanceSent_[viewer];
        std::set<std::string> current;
        if (peers)
            for (const auto &peer : *peers) {
                if (arena::ai::isId(peer.session)) {
                    lookOfAi(viewer, peer, current);
                    continue;
                }
                const std::string ps = std::to_string(peer.session);
                auto playing = playing_.find(ps);
                if (playing == playing_.end())
                    continue;  // connected but no character yet: nothing to dress
                auto cached = appearanceOf_.find(ps);
                if (cached == appearanceOf_.end()) {
#ifdef SIXM_GAMEPLAY_APPEARANCE
                    auto record = appearance_->get(playing->second);
                    if (!record)
                        continue;
                    const auto &r = record.value();
                    // Peers get the visual part only: roleplay traits stay with the owner.
                    const Value look = r.schema != gp::kAppearanceSchemaV2 ? r.appearance
                                       : gp::AppearanceCatalogue::visual(r.problem.empty() ? r.resolved : r.appearance);
                    cached = appearanceOf_.emplace(ps, toJson(Value::map({{"revision", r.revision}, {"appearance", look}})).dump()).first;
#else
                    auto record = services_->characters().get(playing->second);
                    if (!record)
                        continue;
                    cached = appearanceOf_.emplace(ps, toJson(Value::map({{"appearance", record.value().appearance}})).dump()).first;
#endif
                }
                current.insert(ps);
                Id observedRevision{};
#ifdef SIXM_GAMEPLAY_APPEARANCE
                auto observed=observedModels_.find(ps);
                if (observed!=observedModels_.end()) observedRevision=observed->second.revision;
#endif
                if (auto it = sent.find(ps); it != sent.end() && it->second.entity == peer.entity &&
                    it->second.generation == peer.generation && it->second.document == cached->second && it->second.observedRevision==observedRevision)
                    continue;
                sent[ps] = {peer.entity,peer.generation,cached->second,observedRevision};
                auto parsed = srv::Json::parse(cached->second);
                const Value stored = parsed ? fromJson(parsed.value()) : Value();
                Value header = Value::map({{"session", ps}, {"entity", std::to_string(peer.entity)}, {"generation", std::to_string(peer.generation)}});
#ifdef SIXM_GAMEPLAY_APPEARANCE
                header.set("selection", characterSelections_.at(ps));
                if (observedRevision) {
                    header.set("runtime_model",observed->second.name);
                    header.set("runtime_revision",static_cast<std::int64_t>(observedRevision));
                }
                header.set("revision", integer(stored, "revision", 0));
                header.set("catalogue", catalogueTag());
#endif
                sendDocument(viewer, "peer.appearance", header, field(stored, "appearance"));
            }
        // A peer that left the view is sent again when it returns (its replica was retired).
        for (auto it = sent.begin(); it != sent.end();)
            it = current.contains(it->first) ? std::next(it) : sent.erase(it);
    }
}

} // namespace sixm

namespace sixm {

std::string GameplayCapabilities::instanceOf(const std::string &session) const {
    auto it = playing_.find(session);
    if (it == playing_.end()) return {};
    auto current=instances_->of(it->second).instance;
    // The wire-compatible open world is also used by legacy clients without a character session.
    return current==instances_->default_instance() ? std::string{} : current;
}

} // namespace sixm

namespace sixm {

void GameplayCapabilities::sendDocument(const std::string &session, const std::string &name, const Value &header, const Value &doc) {
    if (session.empty())
        return;
    auto withPart = [&](const Value &part, std::int64_t i, std::int64_t n) {
        Value d = header;
        d.set("part", i);
        d.set("parts", n);
        d.set("appearance", part);
        return d;
    };
    auto size = [&](const Value &part) {
        return srv::Json::object({{"t", srv::Json("event")}, {"name", srv::Json(name)}, {"data", toJson(withPart(part, 9999, 9999))}, {"script", srv::Json(false)}})
            .dump()
            .size();
    };
    constexpr std::size_t kLimit = maxText;
    if (!doc.is_map() || size(doc) <= kLimit) {
        send(session, name, withPart(doc, 1, 1));
        return;
    }
    // Too large for one notice: the same header and revision in several parts. Part 1 has every
    // field but parameters, items and traits; each part has schema and model and some of those
    // entries. A client merges the three maps of all parts.
    Value base{Value::Map{}}, ident{Value::Map{}};
    for (const auto &e : doc.as_map()) {
        if (e.key == "parameters" || e.key == "items" || e.key == "traits")
            continue;
        base.set(e.key, e.value);
        if (e.key == "schema" || e.key == "model")
            ident.set(e.key, e.value);
    }
    if (size(base) > kLimit) {  // what every part 1 must carry does not fit: refuse the document
        send(session, name, withPart(doc, 1, 1));
        return;
    }
    std::vector<Value> parts;
    Value current = base;
    std::size_t used = size(base);
    const auto identitySize = size(ident);
    for (const char *section : {"parameters", "items", "traits"}) {
        const auto *entries = doc.find(section);
        if (!entries || !entries->is_map()) continue;
        Value::Map group;
        // The section names are literals. Each first entry adds ,"section":{} to
        // the nonempty base; later entries need a comma. Measure escaped keys and
        // values with the same encoder as the final envelope, once per entry.
        const auto sectionCost = std::string_view(section).size() + 6;
        for (const auto &entry : entries->as_map()) {
            const auto entryCost = srv::Json(entry.key).dump().size() + 1 + toJson(entry.value).dump().size();
            if (used + (group.empty() ? sectionCost : 1) + entryCost > kLimit) {
                if (!group.empty()) current.set(section, Value(std::move(group)));
                group.clear();
                parts.push_back(std::move(current));
                current = ident;
                used = identitySize;
                if (used + sectionCost + entryCost > kLimit) {
                    send(session, name, withPart(doc, 1, 1));
                    return;
                }
            }
            used += (group.empty() ? sectionCost : 1) + entryCost;
            group.push_back(entry);
        }
        if (!group.empty()) current.set(section, Value(std::move(group)));
    }
    parts.push_back(std::move(current));
    const auto n = static_cast<std::int64_t>(parts.size());
    for (std::int64_t i = 0; i < n; ++i)
        send(session, name, withPart(parts[static_cast<std::size_t>(i)], i + 1, n));
}

void GameplayCapabilities::sendOwnAppearance(const std::string &session, const std::string &character) {
#ifdef SIXM_GAMEPLAY_APPEARANCE
    auto r = appearance_->get(character);
    if (!r)
        return;
    const auto &rec = r.value();
    const bool v2 = rec.schema == gp::kAppearanceSchemaV2;
    Value header = Value::map({{"character_id", character}, {"revision", rec.revision}, {"schema", rec.schema}, {"valid", rec.problem.empty()},
                               {"catalogue", catalogueTag()}});
    if (auto it=characterSelections_.find(session); it!=characterSelections_.end() && !reportableModels_.empty())
        header.set("model_activation",it->second);
    if(runtimeRespawn_) header.set("runtime_respawn",true);
    sendDocument(session, "player.appearance", header, v2 && rec.problem.empty() ? rec.resolved : rec.appearance);
#else
    (void)session;
    (void)character;
#endif
}

} // namespace sixm

namespace sixm {

std::vector<SpawnedVehicle> GameplayCapabilities::spawnedVehicles() const {
    std::vector<SpawnedVehicle> out;
    vehicleWorlds_.clear();
    int hoverbikes = 0;
    std::vector<std::string> fallen;
    for (const auto &v : vehicles_->spawned()) {
        vehicleWorlds_[v.id] = v.location;
        SpawnedVehicle s;
        s.id = v.id;
        s.spawn = v.generation;
        s.sample.pose = {static_cast<float>(v.location.x), static_cast<float>(v.location.y), static_cast<float>(v.location.heading),
                         static_cast<float>(v.location.z)};
        // Same form as instanceOf(): the open world is "" on the wire side, so a car in it is seen
        // by players near it (not only by its occupants).
        s.instance = v.location.world.empty() || v.location.world == instances_->default_instance() ? std::string{} : v.location.world;
#ifdef SIXM_GAMEPLAY_VEHICLES
        if (auto m = vehicles_->catalogue().models.find(v.model); m != vehicles_->catalogue().models.end())
        {
            s.modelKey = m->second.key;
            // A model that flies whatever its category (the P-996 LAZER is "military"): "air": true in its metadata.
            const Value *flies = m->second.metadata.find("air");
            s.air = m->second.category == "plane" || m->second.category == "helicopter" || (flies && flies->is_bool() && flies->as_bool());
        }
        s.sample.motion = {static_cast<float>(v.motion.pitch), static_cast<float>(v.motion.roll), static_cast<float>(v.motion.vx),
                           static_cast<float>(v.motion.vy), static_cast<float>(v.motion.vz), static_cast<float>(v.motion.yaw_rate)};
#endif
        auto sessionOf = [&](const std::string &character) -> Id {
            if (character.empty()) return 0;
            auto session = sessions_->session_of_character(character);
            if (!session) return 0;
            // A session transition can precede the vehicle service's seat-release event.
            // Never use that old seat to pin an avatar or issue a grant in its new instance.
            const auto active = playing_.find(*session);
            if (active == playing_.end() || active->second != character || instanceOf(*session) != s.instance) return 0;
            Id id{};
            auto [ptr, ec] = std::from_chars(session->data(), session->data() + session->size(), id);
            return ec == std::errc{} && ptr == session->data() + session->size() ? id : 0;
        };
        for (std::size_t i = 0; i < v.seats.size(); ++i)
            if (const Id s2 = sessionOf(v.seats[i])) {
                s.occupants.push_back(s2);
                if (i == 0) s.driver = s2;
            }
        if (const auto *ai = arenas_ && !s.driver ? arenas_->aiAt(v.id) : nullptr; ai && ai->car && ai->body.car) {
            s.driver = ai->id;
            s.occupants.push_back(ai->id);
            const auto &b = ai->body;
            s.sample.pose = {ai->origin.x, ai->origin.y, normalHeading(ai->heading), ai->origin.z};
            s.sample.motion = {b.pitch, b.roll, ai->speed.x, ai->speed.y, ai->speed.z, b.yawRate};
        }
        if (v.temporary && v.model == "pulsebike" && text(v.metadata, "resource", "") == "vehicles.freeroam") {
            const auto speed = integer(v.metadata, "flight_speed", 0);
            if (speed >= 15 && speed <= 75) {
                s.air = true;
                if (s.driver && flightAllowed_ && flightAllowed_(std::to_string(s.driver)))
                    s.flightSpeed = static_cast<std::uint8_t>(speed);
            }
        } else if (hoverFlags_ && v.temporary && v.model == "pulsebike" && boolean(v.metadata, "hoverbike", false) && ++hoverbikes <= hoverMost_) {
            s.air = true;
            if (s.driver) s.flightSpeed = hoverSpeed_, s.hoverGrant = hoverFlags_;
            if (const auto air = hoverAir_.find(v.id); air != hoverAir_.end()) {
                if (s.driver) air->second.leftAt = 0;
                else if (!air->second.leftAt) air->second.leftAt = millis();
                else if (millis() - air->second.leftAt > hoverFallMs) fallen.push_back(v.id);
            }
        }
        out.push_back(std::move(s));
    }
    // Nobody said where it landed (its rider's game is gone): it would hang in the air for whoever comes later.
    for (const auto &id : fallen) {
        hoverAir_.erase(id);
        std::cout << "{\"event\":\"hoverbike_lost\",\"vehicle_id\":\"" << jsonEscape(id) << "\"}\n";
        (void)vehicles_->despawn(id, "left_in_the_air");
    }
    return out;
}

VehicleDriveResult GameplayCapabilities::driveVehicle(const std::string &session, const std::string &vehicleId, Id spawn,
                                                     const VehicleSample &sample, bool flagged) {
    auto playing = playing_.find(session);
    if (playing == playing_.end() || deadSessions_.contains(session) || !valid(sample))
        return {};
    const auto spawned = vehicleWorlds_.find(vehicleId);  // from this tick's spawned list: no database read
    if (spawned == vehicleWorlds_.end())
        return {};
    const std::string &world = spawned->second.world;
    if (instances_->of(playing->second).instance != (world.empty() ? instances_->default_instance() : world))
        return {};
    const gp::Location where{sample.pose.x, sample.pose.y, sample.pose.z, sample.pose.heading, world};
#ifdef SIXM_GAMEPLAY_VEHICLES
    const gp::VehicleMotion motion{sample.motion.pitch, sample.motion.roll, sample.motion.vx, sample.motion.vy, sample.motion.vz, sample.motion.yawRate};
    auto drive = [&] { return vehicles_->drive(vehicleId, spawn, playing->second, where, motion); };
#else
    auto drive = [&] { return vehicles_->drive(vehicleId, spawn, playing->second, where); };
#endif
    auto st = drive();
    const Id now = millis();
    VehicleDriveResult out;
    if (!st.ok() && gp::reason_of(st) == gp::reason::kTooFast) {
        // Never refused for speed (0.2.41.6): with the limit lifted, only a jump no driving explains reaches here (a
        // teleport, a respawn, a burst of samples after a stall). drive() already checked the seat, the generation and
        // the instance before the movement; the car is taken where the driver's game has it, then the sample is driven
        // from there so its orientation and velocity are kept.
        const auto &at = spawned->second;
        const double jump = std::hypot(sample.pose.x - at.x, sample.pose.y - at.y, sample.pose.z - at.z);
        if (const auto moved = vehicles_->move(vehicleId, spawn, where); moved.ok())
            st = drive();
        if (st.ok()) {
            out.relocated = true;
            out.jumpM = jump;
            std::uint64_t refused = 0;
            if (auto run = refusals_.find(vehicleId); run != refusals_.end())
                refused = run->second.count;
            const bool activity = instances_->of(playing->second).instance != instances_->default_instance();
            // Evidence for operators: every relocation (in an activity too: a race resource sees the jump here).
            std::cout << "{\"event\":\"vehicle_relocated\",\"session\":\"" << jsonEscape(session) << "\",\"vehicle_id\":\""
                      << jsonEscape(vehicleId) << "\",\"jump_m\":" << std::round(jump * 10) / 10 << ",\"by\":\""
                      << (flagged ? "client" : "server") << "\",\"activity\":" << (activity ? "true" : "false")
                      << ",\"refused\":" << refused << "}\n";
        }
    }
    if (st.ok()) {
        out.ok = true;
        vehicleSampledAt_[vehicleId] = now;
        spawned->second = where;  // a second sample in this tick measures from here
        if (hoverFlags_) {
            if (sample.flying && sample.hasHover) hoverAir_[vehicleId] = {session, where, 0};
            else hoverAir_.erase(vehicleId);
        }
        // Evidence for operators: a run of refusals ended (the vehicle is accepted again).
        if (auto run = refusals_.find(vehicleId); run != refusals_.end()) {
            std::cout << "{\"event\":\"vehicle_sample_recovered\",\"session\":\"" << jsonEscape(session) << "\",\"vehicle_id\":\""
                      << jsonEscape(vehicleId) << "\",\"refused\":" << run->second.count << ",\"after_ms\":" << now - run->second.startedAt
                      << ",\"reason\":\"" << jsonEscape(run->second.reason) << "\"}\n";
            refusals_.erase(run);
        }
        return out;
    }
    // Evidence for operators: why a driver's sample was refused (never speed now: not-owner, stale, invalid), per
    // vehicle. The first five of a run, then one line every five seconds with the run's count.
    auto &run = refusals_[vehicleId];
    if (!run.count) run.startedAt = now;
    ++run.count;
    run.reason = std::string(gp::reason_of(st));
    if (run.count <= 5 || now - run.loggedAt >= 5000) {
        run.loggedAt = now;
        std::cout << "{\"event\":\"vehicle_sample_refused\",\"session\":\"" << jsonEscape(session) << "\",\"vehicle_id\":\"" << jsonEscape(vehicleId)
                  << "\",\"reason\":\"" << jsonEscape(run.reason) << "\",\"run\":" << run.count << ",\"run_ms\":" << now - run.startedAt
                  << ",\"detail\":\"" << jsonEscape(std::string(st.message())) << "\"}\n";
    }
    return out;
}

GameplayReply GameplayCapabilities::hoverDown(const std::string &session, Id entity, double x, double y, double z, double heading) {
    const auto link = std::find_if(vehicleEntities_.begin(), vehicleEntities_.end(), [&](const auto &e) { return e.second.entity == entity; });
    if (!entity || link == vehicleEntities_.end()) return {false, "stale: no vehicle has this entity"};
    const auto air = hoverAir_.find(link->first);
    if (air == hoverAir_.end() || air->second.session != session || !air->second.leftAt) return {false, "stale: not left in the air by you"};
    // Where it can have fallen from there: as far as it was fast, and not up.
    const auto &from = air->second.where;
    if (std::hypot(x - from.x, y - from.y) > 120 + 75. * double(millis() - air->second.leftAt) / 1000 || z > from.z + 15 || z < from.z - 600)
        return {false, "invalid: it cannot lie there"};
    const gp::Location where{x, y, z, heading, from.world};
    const auto moved = vehicles_->move(link->first, link->second.generation, where);
    if (!moved.ok()) return {false, std::string(moved.message())};
    if (const auto w = vehicleWorlds_.find(link->first); w != vehicleWorlds_.end()) w->second = where;
    hoverAir_.erase(air);
    lastStream_ = 0;
    return {true, "ok"};
}

bool GameplayCapabilities::placeVehicle(const std::string &vehicleId, Id spawn, const VehicleSample &sample) {
    const auto spawned = vehicleWorlds_.find(vehicleId);
    if (spawned == vehicleWorlds_.end() || !valid(sample)) return false;
    const gp::Location where{sample.pose.x, sample.pose.y, sample.pose.z, sample.pose.heading, spawned->second.world};
    if (!vehicles_->move(vehicleId, spawn, where).ok()) return false;
    spawned->second = where;
    return true;
}

bool GameplayCapabilities::releaseDriver(const std::string &session, const std::string &vehicleId) {
    auto playing = playing_.find(session);
    if (playing == playing_.end())
        return false;
    const auto seat = vehicles_->seat_of(playing->second);
    if (!seat || seat->vehicle_id != vehicleId || seat->seat != 0)
        return false;
    if (!vehicles_->leave(playing->second, "stale"))
        return false;
    std::cout << "{\"event\":\"vehicle_driver_released\",\"session\":\"" << jsonEscape(session) << "\",\"vehicle_id\":\""
              << jsonEscape(vehicleId) << "\",\"reason\":\"no samples from the driver's client\"}\n";
    lastStream_ = 0;
    return true;
}

void GameplayCapabilities::linkVehicleEntity(const std::string &vehicleId, Id entity, Id generation) {
    if (entity)
        vehicleEntities_[vehicleId] = {entity,generation};
    else {
        vehicleEntities_.erase(vehicleId);
        vehicleSampledAt_.erase(vehicleId);
        damageReportedAt_.erase(vehicleId);
        refusals_.erase(vehicleId);
        hoverAir_.erase(vehicleId);
    }
    lastStream_ = 0;  // vehicle.state names the new entity on the next pass
}

GameplayReply GameplayCapabilities::observedHealth(const std::string &session, const std::vector<std::string> &words) {
    int permille = -1;
    if (words.size() != 2 && !(downedMode_ && words.size() == 3 && words[1] == "0"))
        return {false, "usage: vitals-observed <0-1000>"};
    const auto &w = words[1];
    auto [ptr, ec] = std::from_chars(w.data(), w.data() + w.size(), permille);
    if (ec != std::errc{} || ptr != w.data() + w.size() || permille < 0 || permille > 1000) return {false, "invalid health"};
    const auto playing = playing_.find(session);
    if (playing == playing_.end() || deadSessions_.contains(session)) return {false, "not playing"};
    if (inArena(session)) return arenaObserved(session, permille);
    if (downedMode_ && permille == 0) {
        const std::string cause = words.size() == 3 ? words[2] : "game";
        if (cause != "fall" && cause != "vehicle" && cause != "npc" && cause != "drowning" &&
            cause != "fire" && cause != "game") return {false, "invalid environmental cause"};
        const auto selection = characterSelections_.find(session);
        if (selection == characterSelections_.end()) return {false, "no active character"};
        observeNativeDeath(session, selection->second);
        const auto pending = nativeDeaths_.find(session);
        if (pending == nativeDeaths_.end()) return {false, "death observation unavailable"};
        if (pending->second.cause == "game") pending->second.cause = cause;
        return {true, "pending"};
    }
    const auto now = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
    auto &last = healthReportAt_[session];
    if (last && now - last < 500) return {false, "too frequent"};
    last = now;
    const auto &character = playing->second;
    auto got = vitals_->get(character);
    if (!got) return {false, "not alive"};
    const auto &v = got.value();
    if (v.state != "alive" || v.max_health <= 0) return {false, "not alive"};
    const std::int64_t target = (std::int64_t(permille) * v.max_health + 999) / 1000;  // round up: never more than seen
    if (target >= v.health) return {true, "unchanged"};
    // Teleport protection (combat.cpp): the game's own damage right after a teleport (a fall from the placement) is not
    // taken, and the game gets the server's health back. A death the game reports still counts below.
    if (permille > 0 && combat_.enabled && teleport_.active(session, millis())) {
        resendVitals(session, character);
        return {true, "protected"};
    }
    // The game's own death is a death, armour or not (a refused report left the server alive while the game
    // respawned the player elsewhere: feature/combat).
    if (permille == 0) {
        auto k = vitals_->kill(character, "game", "game");
        return k ? GameplayReply{true, "died"} : GameplayReply{false, "declined"};
    }
    if (ward_ && ward_(session, int(v.health - target), {})) {
        resendVitals(session, character);
        return {true, "warded"};
    }
    // SixM keeps armour on the server only (no native armour is set), so the game's health took the whole hit:
    // the server applies it through the vitals service, whose armour absorbs its share first. The health the
    // server keeps then goes back into the game (gameHealth), as armour would have left it.
    auto r = vitals_->damage(gp::Actor{"game:" + session}, character, v.health - target, "game");
    if (!r) return {false, "declined"};
    const auto &done = r.value();
    return {true, done.killed ? "died" : "health " + std::to_string(done.vitals.health)};
}

GameplayReply GameplayCapabilities::vehicleCommand(const std::string &session, const std::vector<std::string> &words) {
    auto playing = playing_.find(session);
    if (playing == playing_.end())
        return {false, "no-character: choose a character first"};
    if (words.size() < 3)
        return {false, "invalid: usage " + words.front() + " <entity> ..."};
    Id entity{};
    if (auto [p, ec] = std::from_chars(words[1].data(), words[1].data() + words[1].size(), entity); ec != std::errc{} || p != words[1].data() + words[1].size())
        return {false, "invalid: entity is a decimal number"};
    // An entity names one spawn: after a despawn or respawn it no longer resolves.
    const auto link = std::find_if(vehicleEntities_.begin(), vehicleEntities_.end(), [&](const auto &e) { return e.second.entity == entity; });
    if (!entity || link == vehicleEntities_.end())
        return {false, "stale: no vehicle has this entity"};
    auto record = vehicles_->get(link->first);
    if (!record || record.value().state != "spawned" || record.value().generation!=link->second.generation)
        return {false, "stale: this spawn of the vehicle no longer exists"};
    const std::uint64_t generation = record.value().generation;
    if (deadSessions_.contains(session) || instances_->of(playing->second).instance !=
        (record.value().location.world.empty() ? instances_->default_instance() : record.value().location.world) ||
        record.value().seats.empty() || record.value().seats.front() != playing->second)
        return {false, "not-owner: only the driver reports the vehicle's runtime state"};
    if (words.front() == "vehicle-model") {
        // The runtime's readback of the game model it shows for this vehicle (evidence for the catalogue).
        if (words.size() != 3)
            return {false, "invalid: usage vehicle-model <entity> <0x key>"};
        const auto &models = vehicles_->catalogue().models;
        const auto model = models.find(record.value().model);
#ifdef SIXM_GAMEPLAY_VEHICLES
        const std::string expected = model != models.end() && model->second.key ? gp::hex_key(model->second.key) : std::string();
#else
        const std::string expected;
#endif
        std::string observed = words[2];
        for (auto &ch : observed) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        if (observed.starts_with("0X")) observed[1] = 'x';
        auto &counts = modelReports_[record.value().model];
        const bool match = !expected.empty() && observed == expected;
        ++(match ? counts.matched : counts.differed);
        std::cout << "{\"event\":\"vehicle_model_readback\",\"model\":\"" << jsonEscape(record.value().model) << "\",\"expected\":\"" << expected
                  << "\",\"observed\":\"" << jsonEscape(observed.substr(0, 32)) << "\",\"match\":" << (match ? "true" : "false") << "}\n";
        return {true, match ? "model matches the catalogue" : "model differs from the catalogue"};
    }
#ifdef SIXM_GAMEPLAY_VEHICLES
    if (words.size() != 5 && !(words.size() == 6 && words[5] == "wrecked"))
        return {false, "invalid: usage vehicle-damage <entity> <engine> <body> <tank> [wrecked]"};
    if (words.size() == 6 && !driverWrecks_)
        return {false, "restricted: wreck reports from clients are disabled ([vehicles] driver_wrecks)"};
    // One report a second per vehicle: a readback, not a stream.
    if (auto last = damageReportedAt_.find(link->first); last != damageReportedAt_.end() && millis() - last->second < 800)
        return {false, "rate-limited: one damage report a second"};
    gp::VehicleHealth health;
    std::int64_t *parts[] = {&health.engine, &health.body, &health.tank};
    for (int i = 0; i < 3; ++i) {
        const auto &w = words[2 + i];
        if (auto [p, ec] = std::from_chars(w.data(), w.data() + w.size(), *parts[i]); ec != std::errc{} || p != w.data() + w.size())
            return {false, "invalid: health parts are integers"};
    }
    auto r = vehicles_->report_damage(link->first, generation, playing->second, health, words.size() == 6);
    damageReportedAt_[link->first] = millis();
    if (!r)
        return {false, std::string(gp::reason_of(r.error())) + ": " + r.error().message()};
    return {true, "condition " + std::to_string(r.value().condition)};
#else
    return {false, "unsupported: vehicle damage needs msix_gameplay 0.5"};
#endif
}

GameplayReply GameplayCapabilities::vehicleLookCommand(const std::string &session, const std::vector<std::string> &words) {
    auto playing = playing_.find(session);
    if (playing == playing_.end())
        return {false, "no-character: choose a character first"};
    if (!looks_.client(session))
        return {false, "unsupported: this client did not negotiate vehicle looks"};
    if (words.size() != 4)
        return {false, "invalid: usage vehicle-look <entity> <generation> <look>"};
    Id entity{}, generation{};
    for (auto [word, out] : {std::pair{&words[1], &entity}, std::pair{&words[2], &generation}})
        if (auto [p, ec] = std::from_chars(word->data(), word->data() + word->size(), *out); ec != std::errc{} || p != word->data() + word->size())
            return {false, "invalid: entity and generation are decimal numbers"};
    const auto link = std::find_if(vehicleEntities_.begin(), vehicleEntities_.end(), [&](const auto &e) { return e.second.entity == entity; });
    if (!entity || link == vehicleEntities_.end() || link->second.generation != generation)
        return {false, "stale: no vehicle has this entity"};
    auto record = vehicles_->get(link->first);
    if (!record || record.value().state != "spawned" || record.value().generation != generation)
        return {false, "stale: this spawn of the vehicle no longer exists"};
    const auto &car = record.value();
    const std::string there = car.location.world.empty() ? instances_->default_instance() : car.location.world;
    if (deadSessions_.contains(session) || instances_->of(playing->second).instance != there)
        return {false, "not-owner: this vehicle is not in your world"};
    const std::string driver = car.seats.empty() ? std::string() : car.seats.front();
    // A driver whose client cannot report (an older release) does not hold the first look back.
    bool driverReports = false;
    if (!driver.empty())
        if (const auto s = sessions_->session_of_character(driver); s && playing_.contains(*s) && playing_.at(*s) == driver)
            driverReports = looks_.client(*s);
    bool nearby = false;
    if (pose_)
        if (const auto at = pose_(session)) {
            const double dx = car.location.x - at->pose.x, dy = car.location.y - at->pose.y, dz = car.location.z - at->pose.z;
            nearby = dx * dx + dy * dy + dz * dz <= streamRadius_ * streamRadius_;
        }
    const auto outcome = looks_.report({session, link->first, generation, words[3], driver == playing->second, driverReports, nearby, millis()});
    if (outcome.verdict != VehicleLookBook::Verdict::accepted)
        return {outcome.verdict == VehicleLookBook::Verdict::unchanged, outcome.reason};
    std::cout << "{\"event\":\"vehicle_look\",\"vehicle_id\":\"" << jsonEscape(link->first) << "\",\"generation\":" << generation
              << ",\"source\":\"" << (outcome.first ? (driver == playing->second ? "first_driver" : "first_viewer") : "driver")
              << "\",\"session\":\"" << jsonEscape(session) << "\",\"rev\":" << looks_.rev(link->first)
              << ",\"bytes\":" << looks_.find(link->first)->look.size() << "}\n";
    lastStream_ = 0;  // every viewer gets it on the next pass
    return {true, outcome.reason};
}

} // namespace sixm
