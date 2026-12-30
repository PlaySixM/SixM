#pragma once
// Network client side of F8 Online > Heroes: the server's answer to powers.freeroam.state / choose (powers.freeroam view():
// {heroes: [{id, name, note, on?}], on, unavailable?, text?}) into MenuHeroes. Untrusted text: cut and cleaned; only ids the
// menu could send back are kept.
#include "menu_heroes.hpp"
#include "menu_missions_reply.hpp"

namespace sixm::larp {

/// False (and `error`, the server's message when it refused) when the answer is not a hero list.
inline bool menuHeroesFromReply(std::string_view reply, MenuHeroes &out, std::string &error) {
    namespace json = msix::rt::json;
    using namespace missiondetail;
    json::Value msg;
    json::ParseError err;
    if (!json::parse(reply, msg, err) || !msg.is_object()) return error = "The server's answer could not be read", false;
    const auto *ok = msg.find("ok");
    if (!ok || !ok->is_bool() || !ok->boolean()) {
        const auto *m = msg.find("message");
        error = m && m->is_string() && !m->string().empty() ? clean(m->string()) : "This server has no heroes";
        return false;
    }
    const auto *r = msg.find("result");
    const auto *rows = r && r->is_object() ? r->find("heroes") : nullptr;
    if (!rows || !rows->is_array()) return error = "This server has no heroes", false;
    out.count = 0;
    out.rows = {};
    for (const auto &row : rows->array()) {
        if (out.count == out.rows.size()) break;
        if (!row.is_object()) continue;
        const auto *id = row.find("id");
        if (!id || !id->is_string() || !menuModelValid(id->string().c_str()) || id->string().size() >= sizeof(MenuHero::id)) continue;
        auto &h = out.rows[out.count++];
        menuCopyText(h.id, sizeof(h.id), id->string().c_str());
        text(row.find("name"), h.name, sizeof(h.name));
        if (!h.name[0]) menuCopyText(h.name, sizeof(h.name), h.id);
        text(row.find("note"), h.note, sizeof(h.note));
        h.mine = yes(row.find("on")) ? 1 : 0;
    }
    out.on = yes(r->find("on")) ? 1 : 0;
    text(r->find("unavailable"), out.unavailable, sizeof(out.unavailable));
    text(r->find("text"), out.text, sizeof(out.text));
    return true;
}

}  // namespace sixm::larp
