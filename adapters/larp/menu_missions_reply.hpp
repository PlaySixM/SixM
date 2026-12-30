#pragma once
// Network client side of F8 Online > Missions: the server's answer to online.missions.list / start / ready (online.missions
// menu(): {missions: [{id, name, description, min_players, max_players, players, state, joined, reward, note}],
// current?: {id, name, state, players, max_players, ready, you_ready}, text}) into MenuMissions. Untrusted text: cut
// and cleaned; only ids the menu could send back are kept.
#include "menu_missions.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <string>
#include <string_view>

namespace sixm::larp {

namespace missiondetail {
inline std::string clean(std::string t) {
    for (char &c : t)
        if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
    return t;
}
inline void text(const msix::rt::json::Value *v, char *dst, std::size_t size) {
    menuCopyText(dst, size, v && v->is_string() ? clean(v->string()).c_str() : "");
}
inline std::uint8_t small(const msix::rt::json::Value *v) {
    return v && v->is_number() && v->number() >= 0 && v->number() <= 255 ? std::uint8_t(v->number()) : 0;
}
inline bool yes(const msix::rt::json::Value *v) { return v && v->is_bool() && v->boolean(); }
inline std::uint8_t state(const msix::rt::json::Value *v) {
    const std::string s = v && v->is_string() ? v->string() : std::string();
    return s == "lobby" ? MenuMission::lobby : s == "full" ? MenuMission::full : s == "starting" ? MenuMission::starting
         : s == "running" ? MenuMission::running : MenuMission::none;
}
}  // namespace missiondetail

/// False (and `error`, the server's message when it refused) when the answer is not a mission list.
inline bool menuMissionsFromReply(std::string_view reply, MenuMissions &out, std::string &error) {
    namespace json = msix::rt::json;
    using namespace missiondetail;
    json::Value msg;
    json::ParseError err;
    if (!json::parse(reply, msg, err) || !msg.is_object()) return error = "The server's answer could not be read", false;
    const auto *ok = msg.find("ok");
    if (!ok || !ok->is_bool() || !ok->boolean()) {
        const auto *m = msg.find("message");
        error = m && m->is_string() && !m->string().empty() ? clean(m->string()) : "This server has no missions";
        return false;
    }
    const auto *r = msg.find("result");
    const auto *rows = r && r->is_object() ? r->find("missions") : nullptr;
    if (!rows || !rows->is_array()) return error = "This server has no missions", false;
    out.count = 0;
    out.rows = {};
    for (const auto &row : rows->array()) {
        if (out.count == out.rows.size()) break;
        if (!row.is_object()) continue;
        const auto *id = row.find("id");
        if (!id || !id->is_string() || !menuModelValid(id->string().c_str()) || id->string().size() >= sizeof(MenuMission::id))
            continue;  // only ids the menu can send back
        auto &m = out.rows[out.count++];
        menuCopyText(m.id, sizeof(m.id), id->string().c_str());
        text(row.find("name"), m.name, sizeof(m.name));
        if (!m.name[0]) menuCopyText(m.name, sizeof(m.name), m.id);
        text(row.find("description"), m.description, sizeof(m.description));
        text(row.find("reward"), m.reward, sizeof(m.reward));
        text(row.find("note"), m.note, sizeof(m.note));
        m.minPlayers = small(row.find("min_players"));
        m.maxPlayers = small(row.find("max_players"));
        m.players = small(row.find("players"));
        m.state = state(row.find("state"));
        m.joined = yes(row.find("joined")) ? 1 : 0;
    }
    const auto *cur = r->find("current");
    const auto *curId = cur && cur->is_object() ? cur->find("id") : nullptr;
    out.inMission = curId && curId->is_string() && !curId->string().empty() ? 1 : 0;
    out.currentState = out.inMission ? state(cur->find("state")) : 0;
    out.currentPlayers = out.inMission ? small(cur->find("players")) : 0;
    out.currentMax = out.inMission ? small(cur->find("max_players")) : 0;
    out.currentReady = out.inMission ? small(cur->find("ready")) : 0;
    out.youReady = out.inMission && yes(cur->find("you_ready")) ? 1 : 0;
    text(out.inMission ? cur->find("name") : nullptr, out.currentName, sizeof(out.currentName));
    text(r->find("text"), out.text, sizeof(out.text));
    return true;
}

}  // namespace sixm::larp
