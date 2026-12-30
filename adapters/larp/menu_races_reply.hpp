#pragma once
// Network client side of F8 Online > Races: the server's answer to online.races.list / join / leave / route (online.races
// menu(): {races: [{id, name, mode, players, min_players, max_players, length_m, state, joined, distance_m}],
// current?: {id, name, state}, text}) into MenuRaces. Untrusted text: cut and cleaned; only ids the menu could send back
// are kept.
#include "menu_races.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <cmath>
#include <string>
#include <string_view>

namespace sixm::larp {

namespace racedetail {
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
inline std::int32_t metres(const msix::rt::json::Value *v, std::int32_t none) {
    return v && v->is_number() && std::isfinite(v->number()) && v->number() >= 0 && v->number() < 1e8 ? std::int32_t(v->number()) : none;
}
inline bool yes(const msix::rt::json::Value *v) { return v && v->is_bool() && v->boolean(); }
inline bool idOk(const msix::rt::json::Value *v, std::size_t size) {
    return v && v->is_string() && menuModelValid(v->string().c_str()) && v->string().size() < size;
}
}  // namespace racedetail

/// False (and `error`, the server's message when it refused) when the answer is not a race list.
inline bool menuRacesFromReply(std::string_view reply, MenuRaces &out, std::string &error) {
    namespace json = msix::rt::json;
    using namespace racedetail;
    json::Value msg;
    json::ParseError err;
    if (!json::parse(reply, msg, err) || !msg.is_object()) return error = "The server's answer could not be read", false;
    const auto *ok = msg.find("ok");
    if (!ok || !ok->is_bool() || !ok->boolean()) {
        const auto *m = msg.find("message");
        error = m && m->is_string() && !m->string().empty() ? clean(m->string()) : "This server has no races";
        return false;
    }
    const auto *r = msg.find("result");
    const auto *rows = r && r->is_object() ? r->find("races") : nullptr;
    if (!rows || !rows->is_array()) return error = "This server has no races", false;
    out.count = 0;
    out.rows = {};
    for (const auto &row : rows->array()) {
        if (out.count == out.rows.size()) break;
        if (!row.is_object()) continue;
        const auto *id = row.find("id");
        if (!idOk(id, sizeof(MenuRace::id))) continue;  // only ids the menu can send back
        auto &m = out.rows[out.count++];
        menuCopyText(m.id, sizeof(m.id), id->string().c_str());
        text(row.find("name"), m.name, sizeof(m.name));
        if (!m.name[0]) menuCopyText(m.name, sizeof(m.name), m.id);
        m.players = small(row.find("players"));
        m.minPlayers = small(row.find("min_players"));
        m.maxPlayers = small(row.find("max_players"));
        const auto *state = row.find("state");
        const std::string s = state && state->is_string() ? state->string() : std::string();
        m.state = s == "open" ? MenuRace::open : s == "waiting" ? MenuRace::waiting : s == "racing" ? MenuRace::racing
                : s == "closed" ? MenuRace::closed : MenuRace::none;
        m.joined = yes(row.find("joined")) ? 1 : 0;
        const auto *mode = row.find("mode");
        m.foot = mode && mode->is_string() && mode->string() == "foot" ? 1 : 0;
        m.distanceM = metres(row.find("distance_m"), -1);
        m.lengthM = metres(row.find("length_m"), 0);
    }
    const auto *cur = r->find("current");
    const auto *curId = cur && cur->is_object() ? cur->find("id") : nullptr;
    out.current = MenuRaces::notInRace;
    out.currentId[0] = out.currentName[0] = 0;
    if (idOk(curId, sizeof(out.currentId))) {
        const auto *state = cur->find("state");
        const std::string s = state && state->is_string() ? state->string() : std::string();
        out.current = s == "starting" ? MenuRaces::starting : s == "racing" ? MenuRaces::racing
                    : s == "finished" ? MenuRaces::finished : MenuRaces::lobby;
        menuCopyText(out.currentId, sizeof(out.currentId), curId->string().c_str());
        text(cur->find("name"), out.currentName, sizeof(out.currentName));
        if (!out.currentName[0]) menuCopyText(out.currentName, sizeof(out.currentName), out.currentId);
    }
    text(r->find("text"), out.text, sizeof(out.text));
    return true;
}

}  // namespace sixm::larp
