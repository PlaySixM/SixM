#pragma once
// Runs on the SixM network loop: the F8 menu's (SixMMenu.asi) vehicle, apartment, personal vehicle and character creator
// actions, sent to the server on this client's own connection (adapters/larp/menu_mailbox.hpp). The menu owns its pages,
// input and drawing; this only relays, and writes the server's answers for the menu's pages (MenuPlayers, MenuOnline,
// MenuCreator).
#include "adapters/larp/menu_mailbox.hpp"
#include "adapters/larp/menu_heroes_reply.hpp"
#include "adapters/larp/menu_missions_reply.hpp"
#include "adapters/larp/menu_pages.hpp"
#include "adapters/larp/menu_races_reply.hpp"
#include "adapters/larp/observation_channel.hpp"
#include "protocol/codec.hpp"
#include "shared/vehicle_look.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <cmath>
#include <functional>
#include <random>
#include <string>
#include <string_view>
#include <utility>

namespace sixm::client {

/// The reply to online.players.list (server/gameplay.cpp: the server summary with "players" as the list) into the
/// menu's record. Untrusted text: names are cut and control characters dropped. False (and `error`) when it is not a
/// list.
inline bool menuPlayersFromReply(std::string_view reply, larp::MenuPlayers &out, std::string &error) {
    namespace json = msix::rt::json;
    json::Value msg;
    json::ParseError err;
    if (!json::parse(reply, msg, err) || !msg.is_object()) return error = "The server's answer could not be read", false;
    const auto *ok = msg.find("ok");
    if (!ok || !ok->is_bool() || !ok->boolean()) {
        const auto *m = msg.find("message");
        error = m && m->is_string() && !m->string().empty() ? m->string() : "The server has no player list";
        return false;
    }
    const auto *r = msg.find("result");
    const auto *rows = r && r->is_object() ? r->find("players") : nullptr;
    if (!rows || !rows->is_array()) return error = "The server has no player list", false;
    auto clean = [](std::string t) {
        for (char &c : t)
            if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
        return t;
    };
    auto text = [&](const json::Value *v, char *dst, std::size_t size) {
        larp::menuCopyText(dst, size, v && v->is_string() ? clean(v->string()).c_str() : "");
    };
    text(r->find("server"), out.server, sizeof(out.server));
    text(r->find("profile"), out.profile, sizeof(out.profile));
    const auto *capacity = r->find("capacity");
    out.capacity = capacity && capacity->is_number() && capacity->number() >= 0 && capacity->number() < 100000 ? std::int32_t(capacity->number()) : -1;
    out.players = std::int32_t(rows->array().size() < 100000 ? rows->array().size() : 99999);
    out.count = 0;
    out.rows = {};
    for (const auto &row : rows->array()) {
        if (out.count == out.rows.size()) break;
        if (!row.is_object()) continue;
        auto &p = out.rows[out.count++];
        const auto *name = row.find("name");
        larp::menuCopyText(p.name, sizeof(p.name), name && name->is_string() && !name->string().empty() ? clean(name->string()).c_str() : "A player");
        const auto *ping = row.find("ping_ms");
        p.pingMs = ping && ping->is_number() && ping->number() >= 0 && ping->number() < 100000 ? std::int32_t(ping->number()) : -1;
        const auto *voice = row.find("voice");
        const std::string v = voice && voice->is_string() ? voice->string() : "";
        p.voice = v == "talking" ? 3 : v == "on" ? 2 : v == "off" ? 1 : 0;
        const auto *me = row.find("me");
        p.me = me && me->is_bool() && me->boolean() ? 1 : 0;
        // The player's session (0.2.41): what the player actions name. Only a valid one is kept.
        const auto *session = row.find("session");
        if (session && session->is_string() && larp::menuSessionValid(session->string().c_str()))
            larp::menuCopyText(p.session, sizeof(p.session), session->string().c_str());
        const auto *blocked = row.find("blocked");  // you block their teleports and spectating
        p.blocked = blocked && blocked->is_bool() && blocked->boolean() ? 1 : 0;
    }
    out.text[0] = 0;
    return true;
}

/// A resource's refusal reads "code: sentence" (online.chat's player actions); the player sees the sentence.
inline std::string menuWithoutCode(const std::string &text) {
    std::size_t i = 0;
    while (i < text.size() && ((text[i] >= 'a' && text[i] <= 'z') || text[i] == '-' || text[i] == '_')) ++i;
    if (i == 0 || i + 1 >= text.size() || text[i] != ':' || text[i + 1] != ' ') return text;
    return text.substr(i + 2);
}

namespace menudetail {
inline std::string clean(std::string t) {
    for (char &c : t)
        if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
    return t;
}
/// The reply's result object, or null with `error` (the server's message when it refused).
inline const msix::rt::json::Value *result(const msix::rt::json::Value &msg, std::string &error, const char *none) {
    if (!msg.is_object()) return error = "The server's answer could not be read", nullptr;
    const auto *ok = msg.find("ok");
    if (!ok || !ok->is_bool() || !ok->boolean()) {
        const auto *m = msg.find("message");
        error = m && m->is_string() && !m->string().empty() ? clean(m->string()) : none;
        return nullptr;
    }
    const auto *r = msg.find("result");
    if (!r || !r->is_object()) return error = none, nullptr;
    return r;
}
inline void text(const msix::rt::json::Value *v, char *dst, std::size_t size) {
    larp::menuCopyText(dst, size, v && v->is_string() ? clean(v->string()).c_str() : "");
}
/// The server's own sentence for the player (online.garage's "text"), if the answer has one.
inline std::string said(const msix::rt::json::Value &r) {
    const auto *t = r.find("text");
    return t && t->is_string() ? clean(t->string()) : std::string();
}
}  // namespace menudetail

/// The reply to online.home.get / move / spawn / route (online.homes describe(): home, spawn_at_home, apartments) into
/// MenuOnline's apartment rows. Untrusted text: cut and cleaned. False (and `error`) when it is not a list.
inline bool menuHomesFromReply(std::string_view reply, larp::MenuOnline &out, std::string &error, std::string *said = nullptr) {
    namespace json = msix::rt::json;
    json::Value msg;
    json::ParseError err;
    if (!json::parse(reply, msg, err)) return error = "The server's answer could not be read", false;
    const auto *r = menudetail::result(msg, error, "The server has no apartments");
    if (!r) return false;
    // The server's own sentence (0.2.41: "You moved to X. You start at the marina..."), without its colour codes.
    if (said) {
        std::string t = menudetail::said(*r), plain;
        for (std::size_t i = 0; i < t.size(); ++i) {
            if (t[i] == '~' && i + 2 < t.size() && t[i + 2] == '~') { i += 2; continue; }
            plain += t[i];
        }
        *said = plain;
    }
    const auto *rows = r->find("apartments");
    if (!rows || !rows->is_array()) return error = "The server has no apartments", false;
    const auto *home = r->find("home");
    const auto *spawn = r->find("spawn_at_home");
    out.haveHome = home && home->is_object() ? 1 : 0;
    out.spawnAtHome = spawn && spawn->is_bool() && spawn->boolean() ? 1 : 0;
    out.homeCount = 0;
    out.homes = {};
    for (const auto &row : rows->array()) {
        if (out.homeCount == out.homes.size()) break;
        if (!row.is_object()) continue;
        const auto *id = row.find("id");
        if (!id || !id->is_string() || !larp::menuModelValid(id->string().c_str()) || id->string().size() >= sizeof(larp::MenuHome::id))
            continue;  // only ids the menu can send back
        auto &h = out.homes[out.homeCount++];
        larp::menuCopyText(h.id, sizeof(h.id), id->string().c_str());
        menudetail::text(row.find("name"), h.name, sizeof(h.name));
        if (!h.name[0]) larp::menuCopyText(h.name, sizeof(h.name), h.id);
        menudetail::text(row.find("area"), h.area, sizeof(h.area));
        menudetail::text(row.find("tier"), h.tier, sizeof(h.tier));
        menudetail::text(row.find("price_text"), h.price, sizeof(h.price));
        const auto *cur = row.find("current");
        const auto *avail = row.find("available");
        h.current = cur && cur->is_bool() && cur->boolean() ? 1 : 0;
        h.available = !avail || (avail->is_bool() && avail->boolean()) ? 1 : 0;
    }
    out.text[0] = 0;
    return true;
}

/// The reply to online.garage.* ({vehicle = {model, label, state, look} | nil, text}) into MenuOnline's personal vehicle.
/// The look's slots are parsed strictly (8 hex digits : 8 hex digits). False (and `error`) when the server refused.
inline bool menuVehicleFromReply(std::string_view reply, larp::MenuOnline &out, std::string &error, std::string *said = nullptr) {
    namespace json = msix::rt::json;
    json::Value msg;
    json::ParseError err;
    if (!json::parse(reply, msg, err)) return error = "The server's answer could not be read", false;
    const auto *r = menudetail::result(msg, error, "The server has no personal vehicles");
    if (!r) return false;
    if (said) *said = menudetail::said(*r);
    out.vehicleState = 0;
    out.slotCount = 0;
    out.slots = {};
    out.vehicleModel[0] = out.vehicleLabel[0] = 0;
    const auto *v = r->find("vehicle");
    if (!v || !v->is_object()) return true;  // none
    const auto *model = v->find("model");
    if (!model || !model->is_string() || !larp::menuModelValid(model->string().c_str())) return true;
    larp::menuCopyText(out.vehicleModel, sizeof(out.vehicleModel), model->string().c_str());
    menudetail::text(v->find("label"), out.vehicleLabel, sizeof(out.vehicleLabel));
    const auto *state = v->find("state");
    const std::string st = state && state->is_string() ? state->string() : "";
    out.vehicleState = st == "spawned" ? 2 : st == "destroyed" ? 3 : 1;
    const auto *look = v->find("look");
    const std::string l = look && look->is_string() ? look->string() : "";
    // 0.2.43: the shared look form (shared/vehicle_look.hpp), which may start with the kit preset. The menu fits slots only.
    if (const auto parsed = vlook::parse(l))
        for (std::uint32_t i = 0; i < parsed->count && out.slotCount < out.slots.size(); ++i)
            out.slots[out.slotCount++] = {parsed->slots[i].slot, parsed->slots[i].item};
    return true;
}

/// The reply to online.creator.get / set / reset (online.creator describe(): look {model, model_key, body, label}, saved,
/// people, changed_ms) into MenuCreator. Untrusted text: cut and cleaned; the model id must be one the menu could send back and the
/// key 16 hex digits. False (and `error`) when the server refused.
inline bool menuCreatorFromReply(std::string_view reply, larp::MenuCreator &out, std::string &error) {
    namespace json = msix::rt::json;
    json::Value msg;
    json::ParseError err;
    if (!json::parse(reply, msg, err)) return error = "The server's answer could not be read", false;
    const auto *r = menudetail::result(msg, error, "This server has no character creator");
    if (!r) return false;
    const auto *look = r->find("look");
    if (!look || !look->is_object()) return error = "This server has no character creator", false;
    const auto *model = look->find("model");
    const auto *key = look->find("model_key");
    const std::string id = model && model->is_string() ? model->string() : std::string();
    const std::string hex = key && key->is_string() ? key->string() : std::string();
    std::uint64_t k = 0;
    if (!id.empty()) {
        if (!larp::menuModelValid(id.c_str()) || id.size() >= sizeof(out.model) || hex.size() != 16)
            return error = "The server named a look this game cannot show", false;
        for (const char c : hex) {
            const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (d < 0) return error = "The server named a look this game cannot show", false;
            k = (k << 4) | std::uint64_t(d);
        }
    }
    out.modelKey = k;
    larp::menuCopyText(out.model, sizeof(out.model), id.c_str());
    menudetail::text(look->find("label"), out.label, sizeof(out.label));
    menudetail::text(look->find("body"), out.body, sizeof(out.body));
    out.fat = out.muscle = 0;
    if (const auto *shape = look->find("shape"); shape && shape->is_object()) {
        const auto *fat = shape->find("fat"), *muscle = shape->find("muscle");
        if (fat && fat->is_number() && fat->number() >= -100 && fat->number() <= 100) out.fat = std::int16_t(std::lround(fat->number()));
        if (muscle && muscle->is_number() && muscle->number() >= -40 && muscle->number() <= 100)
            out.muscle = std::int16_t(std::lround(muscle->number()));
    }
    out.detail = {};
    if (const auto *shape = look->find("shape"); shape && shape->is_object()) look::readDetail(*shape, out.detail);
    look::readPieces(*look, out.pieces);  // 0.2.42: the pieces and tattoos over the person's outfit
    // The outfit (0.2.40 servers): 8 hex digits, one of the person's own looks; anything else is none.
    out.outfit = 0;
    if (const auto *o = look->find("outfit"); o && o->is_string() && o->string().size() == 8) {
        std::uint32_t v = 0;
        bool ok = true;
        for (const char c : o->string()) {
            const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            ok = ok && d >= 0;
            v = (v << 4) | std::uint32_t(d < 0 ? 0 : d);
        }
        out.outfit = ok ? v : 0;
    }
    const auto *outfits = look->find("outfits");
    out.outfits = outfits && outfits->is_number() && outfits->number() >= 0 && outfits->number() < 1000 ? std::uint32_t(outfits->number()) : 0;
    const auto *saved = r->find("saved");
    out.saved = saved && saved->is_bool() && saved->boolean() ? 1 : 0;
    const auto *people = r->find("people");
    out.people = people && people->is_number() && people->number() >= 0 && people->number() < 100000 ? std::uint32_t(people->number()) : 0;
    // When the look last changed (0.2.39 servers): the menu sends the launcher's look only when that one is newer.
    const auto *changed = r->find("changed_ms");
    out.changedAt = changed && changed->is_number() && changed->number() > 0 && changed->number() < 9.0e15
                        ? std::uint64_t(changed->number()) : 0;
    out.text[0] = 0;
    return true;
}

/// The server's "player.menu" event (server/menu_policy.hpp: {enabled, mode, features = {name = bool}}, sent by the server
/// itself, never by a resource) into `out`'s enabled, features and mode. Special vehicles need an explicit grant.
/// False when the text is not that event or is malformed.
inline bool menuPolicyFromEvent(std::string_view wire, larp::MenuPolicy &out) {
    if (wire.size() > 4096 || wire.find("\"player.menu\"") == std::string_view::npos) return false;
    namespace json = msix::rt::json;
    json::Value msg;
    json::ParseError err;
    if (!json::parse(wire, msg, err) || !msg.is_object()) return false;
    const auto *t = msg.find("t"), *name = msg.find("name"), *script = msg.find("script"), *data = msg.find("data");
    if (!t || !t->is_string() || t->string() != "event" || !name || !name->is_string() || name->string() != "player.menu" ||
        !script || !script->is_bool() || script->boolean() || !data || !data->is_object())
        return false;
    const auto *enabled = data->find("enabled");
    if (!enabled || !enabled->is_bool()) return false;
    std::uint32_t bits = larp::legacyMenuMask;
    if (const auto *features = data->find("features"); features && features->is_object())
        for (int i = 0; i < larp::menuFeatureCount; ++i)
            if (const auto *f = features->find(larp::menuFeatureNames[i]); f && f->is_bool()) {
                if (f->boolean()) bits |= 1u << i;
                else bits &= ~(1u << i);
            }
    const auto *mode = data->find("mode");
    out.enabled = enabled->boolean() ? 1 : 0;
    out.features = bits;
    larp::menuCopyText(out.mode, sizeof(out.mode), mode && mode->is_string() ? mode->string().c_str() : "");
    return true;
}

class MenuMailbox {
    larp::RecordChannel<larp::MenuRequest> requests_;
    larp::RecordChannel<larp::MenuResult> results_;
    larp::RecordChannel<larp::MenuPlayers> players_;
    larp::RecordChannel<larp::MenuVehicleLook> looks_;
    larp::RecordChannel<larp::MenuOnline> online_;
    larp::RecordChannel<larp::MenuCreator> creator_;
    larp::RecordChannel<larp::MenuMissions> missions_;
    larp::RecordChannel<larp::MenuRaces> races_;
    larp::RecordChannel<larp::MenuPolicy> policy_;
    larp::RecordChannel<larp::MenuPages> pages_;
    larp::MenuPages pageList_{};
    larp::RecordChannel<larp::MenuHeroes> heroes_;
    larp::MenuHeroes heroList_{};
    std::string localPage_;
    larp::MenuPolicy rules_{};
    larp::MenuResult value_{};
    larp::MenuPlayers list_{};
    larp::MenuOnline info_{};
    larp::MenuCreator look_{};
    larp::MenuMissions jobs_{};
    larp::MenuRaces raceList_{};
    larp::MenuAction pendingAction_{}, local_{};
    Id lastSerial_{}, pending_{}, sentAt_{}, nextRead_{}, nextWrite_{};

    void set(std::uint32_t state, const char *text, Id now) {
        value_.state = state;
        larp::menuCopyText(value_.text, sizeof(value_.text), text);
        value_.stamp = now;
        nextWrite_ = 0;
    }
    static const char *doneText(larp::MenuAction a) {
        switch (a) {
        case larp::MenuAction::spawnVehicle: return "Vehicle spawned: everyone in your session sees it";
        case larp::MenuAction::spawnFlight: return "Flight bike requested. Hold Space to lift, Ctrl to descend, Shift to boost.";
        case larp::MenuAction::deleteVehicle: return "Your vehicle was removed";
        case larp::MenuAction::repairVehicle: return "Vehicle repaired";
        case larp::MenuAction::lockVehicle: return "Vehicle locked";
        case larp::MenuAction::unlockVehicle: return "Vehicle unlocked";
        case larp::MenuAction::heal: return "Healed";
        case larp::MenuAction::listPlayers: return "Player list updated";
        case larp::MenuAction::leaveActivity: return "You left the race or mission";
        case larp::MenuAction::respawnRace: return "Back to your last checkpoint";
        case larp::MenuAction::listHomes: return "Apartment list updated";
        case larp::MenuAction::moveHome: return "This is your home now";
        case larp::MenuAction::homeSpawnOn: return "You will start at home";
        case larp::MenuAction::homeSpawnOff: return "You will start at the marina";
        case larp::MenuAction::routeHome: return "GPS route home set";
        case larp::MenuAction::personalVehicle: return "Personal vehicle updated";
        case larp::MenuAction::registerVehicle: return "This is your personal vehicle now";
        case larp::MenuAction::requestVehicle: return "Your personal vehicle is parked nearby";
        case larp::MenuAction::releaseVehicle: return "You no longer have a personal vehicle";
        case larp::MenuAction::creatorGet: return "Your look";
        case larp::MenuAction::creatorSet: return "Look saved: everyone sees you as this person now";
        case larp::MenuAction::creatorReset: return "Look saved: the story character";
        case larp::MenuAction::emote: return "Emote: everyone near you sees it";
        case larp::MenuAction::emoteStop: return "Emote stopped";
        case larp::MenuAction::missionsList: return "Mission list updated";
        case larp::MenuAction::missionStart: return "You are in the mission lobby";
        case larp::MenuAction::missionReady: return "Ready";
        case larp::MenuAction::minigolfJoin: return "You are in the minigolf lobby";
        case larp::MenuAction::minigolfStart: return "Minigolf starts";
        case larp::MenuAction::minigolfLeave: return "You left minigolf";
        case larp::MenuAction::playerWaypoint:
        case larp::MenuAction::nearestWaypoint: return "Waypoint set";
        case larp::MenuAction::playerTeleport: return "Teleporting";
        case larp::MenuAction::playerSpectate: return "Spectating";
        case larp::MenuAction::spectateStop: return "Stopped spectating";
        case larp::MenuAction::blockPlayer: return "Teleports blocked";
        case larp::MenuAction::unblockPlayer: return "Teleports allowed";
        case larp::MenuAction::openHomes: return "Opening Homes";
        case larp::MenuAction::blockedFeature: return "Disabled on this server";
        case larp::MenuAction::pvpProtectionOn: return "PvP protection on";
        case larp::MenuAction::pvpProtectionOff: return "PvP protection off";
        case larp::MenuAction::racesList: return "Race list updated";
        case larp::MenuAction::raceJoin: return "You joined the race";
        case larp::MenuAction::raceLeave: return "You left the race";
        case larp::MenuAction::raceRoute: return "GPS set to the race start";
        case larp::MenuAction::heroesList: return "Hero list updated";
        case larp::MenuAction::heroChoose: return "Done";
        case larp::MenuAction::openChat: return "Opening the chat";
        case larp::MenuAction::openPage: return "Opening the page";
        case larp::MenuAction::leaveServer: return "Leaving the server";
        default: return "Done";
        }
    }

public:
    enum State : std::uint32_t { none = 0, sent = 1, done = 2, refused = 3, failed = 4 };
    static constexpr Id replyTimeoutMs = 5000;

    /// The game position of a nearby player by name (the Larp adapter's), for Online > Players' waypoints.
    std::function<bool(const std::string &name, float &x, float &y, float &z)> locate;

    /// Owns the mappings for this admission. The connection nonce tells the menu which admission is live.
    bool bind(DWORD pid) {
        if (!requests_.open(pid, true) || !results_.open(pid, true) || !players_.open(pid, true) || !looks_.open(pid, true) ||
            !online_.open(pid, true) || !creator_.open(pid, true) || !missions_.open(pid, true) || !policy_.open(pid, true) || !races_.open(pid, true) ||
            !pages_.open(pid, true) || !heroes_.open(pid, true))
            return false;
        try {
            std::random_device nonce;
            value_.connection = (Id(nonce()) << 32) | Id(nonce());
        } catch (const std::exception &) {
            return false;
        }
        value_.pid = pid;
        list_.pid = pid;
        list_.connection = value_.connection;
        info_.pid = pid;
        info_.connection = value_.connection;
        look_.pid = pid;
        look_.connection = value_.connection;
        jobs_.pid = pid;
        heroList_.pid = pid;
        heroList_.connection = value_.connection;
        jobs_.connection = value_.connection;
        raceList_.pid = pid;
        raceList_.connection = value_.connection;
        rules_.pid = pid;
        rules_.connection = value_.connection;
        pageList_.pid = pid;
        pageList_.connection = value_.connection;
        return value_.connection != 0;
    }
    /// Session facts for Online > Server Info: this client's round trip, its release and the server's name.
    void facts(long pingMs, const std::string &version, const std::string &server, long players, long capacity) {
        list_.myPingMs = pingMs >= 0 && pingMs < 100000 ? std::int32_t(pingMs) : -1;
        larp::menuCopyText(list_.release, sizeof(list_.release), version.c_str());
        if (!server.empty()) larp::menuCopyText(list_.server, sizeof(list_.server), server.c_str());
        if (!list_.listedAt) {
            list_.players = players >= 0 && players < 100000 ? std::int32_t(players) : -1;
            list_.capacity = capacity > 0 && capacity < 100000 ? std::int32_t(capacity) : -1;
        }
    }
    /// A notice from the server: the menu policy ("player.menu") for the menu's MenuPolicy record. True when it was one.
    bool notice(std::string_view wire) {
        larp::MenuPolicy next = rules_;
        if (!menuPolicyFromEvent(wire, next)) return false;
        next.serial = rules_.serial + 1;
        rules_ = next;
        nextWrite_ = 0;
        return true;
    }
    const larp::MenuPolicy &policy() const { return rules_; }
    /// The pages this server sent that the player can open now (Online > Server Pages), sorted as they should be listed.
    template<class Pages> void pages(const Pages &list) {
        larp::MenuPages next{};
        for (const auto &p : list) {
            if (next.count == next.rows.size()) break;
            if (!p.listed) continue;  // the page's resource opens it by itself (sixm.listed = false)
            auto &row = next.rows[next.count];
            if (!larp::menuModelValid(p.id.c_str()) || p.id.size() >= sizeof(row.id)) continue;  // only ids the menu can send back
            larp::menuCopyText(row.id, sizeof(row.id), p.id.c_str());
            larp::menuCopyText(row.title, sizeof(row.title), menudetail::clean(p.title.empty() ? p.id : p.title).c_str());
            row.key = p.key;
            ++next.count;
        }
        if (next == pageList_) return;
        pageList_.count = next.count;
        pageList_.rows = next.rows;
        nextWrite_ = 0;
    }
    /// The page an openPage request names (after takeLocal returned openPage).
    const std::string &localPage() const { return localPage_; }
    /// The request the client carries out itself (Open Chat, Leave Server), once; none otherwise.
    larp::MenuAction takeLocal() { return std::exchange(local_, larp::MenuAction::none); }
    ~MenuMailbox() {
        larp::MenuResult offline{};  // the menu sees no live admission once this client stops relaying
        results_.transfer(offline, true);
    }

    /// Reads the newest request (once per serial, only for this connection and while fresh) and sends it.
    /// sendCommand(text) sends a background command and returns its request id (0: not sent).
    template<class SendCommand>
    void tick(Id now, SendCommand sendCommand) {
        if (now >= nextRead_) {
            nextRead_ = now + 32;
            larp::MenuRequest req{};
            if (requests_.transfer(req, false) && req.version == larp::MenuRequest::currentVersion && req.pid == value_.pid &&
                req.connection == value_.connection && req.serial && req.serial != lastSerial_ &&
                larp::menuFresh(req.stamp, now)) {
                lastSerial_ = req.serial;
                value_.serial = req.serial;
                char command[4096];
                // Register This Vehicle: the look the menu read for this very request (else the model only).
                larp::MenuVehicleLook look{};
                const bool haveLook = req.action == larp::MenuAction::registerVehicle && looks_.transfer(look, false) &&
                                      look.version == 1 && look.pid == value_.pid && look.serial == req.serial;
                if (haveLook && look.count > look.slots.size()) look.count = std::uint32_t(look.slots.size());
                if (req.action == larp::MenuAction::openPage) {
                    req.model[sizeof(req.model) - 1] = 0;
                    bool listed = false;
                    for (std::uint32_t i = 0; i < pageList_.count; ++i) listed = listed || !std::strcmp(pageList_.rows[i].id, req.model);
                    if (listed) {
                        localPage_ = req.model;
                        local_ = req.action;
                        set(done, doneText(req.action), now);
                    } else {
                        set(refused, "This server has no such page", now);
                    }
                } else if (larp::menuActionLocal(req.action)) {
                    local_ = req.action;
                    set(done, doneText(req.action), now);
                } else if (pending_) {
                    set(refused, "Wait for your last request to finish", now);
                } else if (!larp::menuCommand(req, command, sizeof(command), haveLook ? &look : nullptr)) {
                    set(refused, req.action == larp::MenuAction::spawnVehicle ? "That model name is not valid"
                                 : req.action == larp::MenuAction::moveHome ? "That apartment is not valid"
                                 : req.action == larp::MenuAction::creatorSet ? "That person is not valid"
                                 : req.action == larp::MenuAction::emote ? "That emote is not valid"
                                 : req.action == larp::MenuAction::missionStart ? "That mission is not valid"
                                 : req.action == larp::MenuAction::heroChoose ? "That hero is not valid"
                                 : req.action == larp::MenuAction::raceJoin || req.action == larp::MenuAction::raceRoute
                                       ? "That race is not valid"
                                 : req.action == larp::MenuAction::playerWaypoint || req.action == larp::MenuAction::playerTeleport ||
                                           req.action == larp::MenuAction::playerSpectate || larp::menuPlayerAction(req.action)
                                       ? "That player is not valid"
                                                                            : "Unknown menu request", now);
                } else if (const Id id = sendCommand(command)) {
                    pending_ = id;
                    pendingAction_ = req.action;
                    sentAt_ = now;
                    set(sent, "Asking the server...", now);
                } else {
                    set(failed, "Not connected to a SixM server", now);
                }
            }
        }
        if (pending_ && now - sentAt_ >= replyTimeoutMs) {
            pending_ = 0;
            set(failed, "The server did not answer", now);
        }
        if (now >= nextWrite_) {
            value_.stamp = now;
            list_.stamp = now;
            info_.stamp = now;
            look_.stamp = now;
            jobs_.stamp = now;
            raceList_.stamp = now;
            (void)races_.transfer(raceList_, true);
            pageList_.stamp = now;
            (void)pages_.transfer(pageList_, true);
            heroList_.stamp = now;
            (void)heroes_.transfer(heroList_, true);
            rules_.stamp = now;
            (void)policy_.transfer(rules_, true);
            (void)missions_.transfer(jobs_, true);
            (void)players_.transfer(list_, true);
            (void)online_.transfer(info_, true);
            (void)creator_.transfer(look_, true);
            if (results_.transfer(value_, true)) nextWrite_ = now + 250;
        }
    }

    /// The reply to a background command: ours only when it answers the pending request.
    bool reply(const Message &m, Id now) {
        if (!pending_ || m.request != pending_) return false;
        pending_ = 0;
        if (pendingAction_ == larp::MenuAction::listPlayers) {
            std::string error;
            if (m.status == 0 && menuPlayersFromReply(m.text, list_, error)) {
                list_.listedAt = now ? now : 1;
                for (std::uint32_t i = 0; i < list_.count; ++i) {
                    auto &p = list_.rows[i];
                    float x{}, y{}, z{};
                    p.located = !p.me && locate && locate(p.name, x, y, z) ? 1 : 0;
                    if (p.located) { p.x = x; p.y = y; p.z = z; }
                }
                set(done, doneText(pendingAction_), now);
            } else {
                larp::menuCopyText(list_.text, sizeof(list_.text), error.empty() ? "The server has no player list" : error.c_str());
                set(refused, list_.text, now);
            }
            return true;
        }
        if (larp::menuCreatorAction(pendingAction_)) {
            std::string error;
            if (m.status == 0 && menuCreatorFromReply(m.text, look_, error)) {
                look_.lookAt = now ? now : 1;
                set(done, doneText(pendingAction_), now);
            } else {
                if (error.empty()) error = "The server refused the request";
                if (pendingAction_ == larp::MenuAction::creatorGet) larp::menuCopyText(look_.text, sizeof(look_.text), error.c_str());
                set(refused, error.c_str(), now);
            }
            return true;
        }
        if (larp::menuMissionsAction(pendingAction_)) {  // F8 Online > Missions (online.missions)
            std::string error;
            if (m.status == 0 && larp::menuMissionsFromReply(m.text, jobs_, error)) {
                jobs_.listedAt = now ? now : 1;
                set(done, jobs_.text[0] ? jobs_.text : doneText(pendingAction_), now);
            } else {
                if (error.empty()) error = "The server refused the request";
                if (pendingAction_ == larp::MenuAction::missionsList) larp::menuCopyText(jobs_.text, sizeof(jobs_.text), error.c_str());
                set(refused, error.c_str(), now);
            }
            return true;
        }
        if (larp::menuHeroesAction(pendingAction_)) {  // F8 Online > Heroes (powers.freeroam)
            std::string error;
            if (m.status == 0 && larp::menuHeroesFromReply(m.text, heroList_, error)) {
                heroList_.listedAt = now ? now : 1;
                set(done, heroList_.text[0] ? heroList_.text : doneText(pendingAction_), now);
            } else {
                if (error.empty()) error = "The server refused the request";
                if (pendingAction_ == larp::MenuAction::heroesList) larp::menuCopyText(heroList_.text, sizeof(heroList_.text), error.c_str());
                set(refused, error.c_str(), now);
            }
            return true;
        }
        if (larp::menuRacesAction(pendingAction_)) {  // F8 Online > Races (online.races)
            std::string error;
            if (m.status == 0 && larp::menuRacesFromReply(m.text, raceList_, error)) {
                raceList_.listedAt = now ? now : 1;
                set(done, raceList_.text[0] ? raceList_.text : doneText(pendingAction_), now);
            } else {
                if (error.empty()) error = "The server refused the request";
                if (pendingAction_ == larp::MenuAction::racesList) larp::menuCopyText(raceList_.text, sizeof(raceList_.text), error.c_str());
                set(refused, error.c_str(), now);
            }
            return true;
        }
        if (larp::menuHomesAction(pendingAction_) || larp::menuVehicleAction(pendingAction_)) {
            std::string error, said;
            const bool homes = larp::menuHomesAction(pendingAction_);
            const bool ok = m.status == 0 && (homes ? menuHomesFromReply(m.text, info_, error, &said)
                                                    : menuVehicleFromReply(m.text, info_, error, &said));
            if (ok) {
                (homes ? info_.homesAt : info_.vehicleAt) = now ? now : 1;
                set(done, said.empty() ? doneText(pendingAction_) : said.c_str(), now);
            } else {
                if (error.empty() && pendingAction_ == larp::MenuAction::moveHome)
                    error = "Could not change home. Check ownership or buy it in /homes.";
                if (error.empty()) error = "The server refused the request";
                if (homes && pendingAction_ == larp::MenuAction::listHomes) larp::menuCopyText(info_.text, sizeof(info_.text), error.c_str());
                set(refused, error.c_str(), now);
            }
            return true;
        }
        namespace json = msix::rt::json;
        json::Value msg;
        json::ParseError err;
        const json::Value *ok = nullptr, *message = nullptr;
        if (m.status == 0 && json::parse(m.text, msg, err) && msg.is_object()) {
            ok = msg.find("ok");
            message = msg.find("message");
        }
        if (ok && ok->is_bool() && ok->boolean()) {
            // The server's own words when it sends them ({result: {text}}): "GPS set: go to ...", "Starting ...".
            const json::Value *result = msg.find("result");
            const json::Value *said = result && result->is_object() ? result->find("text") : nullptr;
            if (said && said->is_string() && !said->string().empty()) {
                std::string text = said->string();
                for (char &c : text)
                    if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
                set(done, text.c_str(), now);
            } else {
                set(done, doneText(pendingAction_), now);
            }
        } else if (message && message->is_string() && !message->string().empty()) {
            std::string text = message->string();
            for (char &c : text)
                if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
            if (larp::menuPlayerAction(pendingAction_)) text = menuWithoutCode(text);  // "too-fast: ..." -> "..."

            set(refused, text.c_str(), now);
        } else {
            set(refused, "The server refused the request", now);
        }
        return true;
    }
};
}  // namespace sixm::client
