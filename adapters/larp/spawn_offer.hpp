#pragma once
#include "spawn_placement.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <cmath>
#include <string>

namespace sixm::larp {
struct SpawnOffer {
    Id selection{};
    Pose target{};
    /// SixM Online current-location admission: enter where the character stands within this many
    /// metres of the target (0: walk to the target).
    float admitRadius{};
    /// SixM Online: the server places the character at the target from any distance ("placement":"any").
    bool placeAnywhere{};
    Id serial{};
    bool replaces(const SpawnOffer &old) const {
        if(selection!=old.selection) return selection>old.selection;
        if(serial || old.serial) return serial>old.serial;
        // Older servers sent an unnumbered replacement when the target changed.
        return target.x!=old.target.x || target.y!=old.target.y || target.z!=old.target.z ||
               target.heading!=old.target.heading || admitRadius!=old.admitRadius || placeAnywhere!=old.placeAnywhere;
    }
};
inline Id spawnId(const msix::rt::json::Value *v) {
    if (!v || !v->is_string()) return 0;
    const auto &s=v->string();
    Id id{};
    auto end=s.data()+s.size();
    auto result=std::from_chars(s.data(),end,id);
    return result.ec==std::errc{} && result.ptr==end ? id : 0;
}
inline Id readSpawnGrant(std::string_view text,Id entity,Id selection) {
    namespace json=msix::rt::json;
    if (!entity || !selection || text.find("session.spawned")==text.npos) return 0;
    json::Value msg;
    json::ParseError error;
    if (!json::parse(text,msg,error)) return 0;
    auto name=msg.find("name"), tag=msg.find("t"), script=msg.find("script"), data=msg.find("data");
    if (!name || !name->is_string() || name->string()!="session.spawned" || !tag || !tag->is_string() || tag->string()!="event" ||
        !script || !script->is_bool() || script->boolean() || !data || spawnId(data->find("entity"))!=entity ||
        spawnId(data->find("selection"))!=selection) return 0;
    return spawnId(data->find("movement_grant"));
}
/// Any finite heading in degrees, as (-180, 180] (270 is -90, -180 is 180). A server or a resource may send 0..360 or
/// a heading turned past a full circle: a heading is never a reason to refuse an offer (2026-12-18).
inline float normalizeHeading(double degrees) {
    if (!std::isfinite(degrees)) return 0.f;
    double r=std::remainder(degrees,360.0);
    if (r<=-180.0) r+=360.0;
    return static_cast<float>(r);
}
/// The server's session.spawn_target for this welcome, or nothing. `why` (optional): why a session.spawn_target was
/// refused (empty when the text is not one: other notices are not refusals), for the client's log.
inline std::optional<SpawnOffer> readSpawnOffer(std::string_view text, Id frame, Id epoch, std::string *why=nullptr) {
    namespace json=msix::rt::json;
    if (why) why->clear();
    if (text.find("session.spawn_target")==text.npos) return {};
    auto refuse=[&](const char *reason) -> std::optional<SpawnOffer> {
        if (why) *why=reason;
        return {};
    };
    json::Value msg;
    json::ParseError error;
    if (!json::parse(text,msg,error)) return refuse("not JSON");
    auto name=msg.find("name"), tag=msg.find("t"), script=msg.find("script"), data=msg.find("data");
    if (!name || !name->is_string() || name->string()!="session.spawn_target") return {};  // another notice naming it
    if (!tag || !tag->is_string() || tag->string()!="event" || !script || !script->is_bool() || script->boolean() || !data)
        return refuse("not a server event with data");
    if (!frame || !epoch || spawnId(data->find("frame"))!=frame || spawnId(data->find("epoch"))!=epoch)
        return refuse("for another welcome (frame or epoch)");
    SpawnOffer offer;
    offer.selection=spawnId(data->find("selection"));
    if(auto serial=data->find("offer"); serial && !(offer.serial=spawnId(serial))) return refuse("a bad offer serial");
    auto get=[&](const char *key,float &value,double limit) {
        const auto v=data->find(key);
        if (!v || !v->is_number() || !std::isfinite(v->number()) || std::abs(v->number())>limit) return false;
        value=static_cast<float>(v->number());
        return true;
    };
    if (!offer.selection) return refuse("no selection");
    if (!get("x",offer.target.x,1e6) || !get("y",offer.target.y,1e6) || !get("z",offer.target.z,1e6))
        return refuse("a position missing, not finite or beyond 1e6");
    const auto heading=data->find("heading");
    if (!heading || !heading->is_number() || !std::isfinite(heading->number())) return refuse("no finite heading");
    offer.target.heading=normalizeHeading(heading->number());
    if (const auto place=data->find("placement"); place && place->is_string() && place->string()=="any") offer.placeAnywhere=true;
    if (const auto mode=data->find("admission"); mode && mode->is_string() && mode->string()=="current" &&
        (!get("radius",offer.admitRadius,20000) || offer.admitRadius<0)) offer.admitRadius=0;
    return offer;
}
}
