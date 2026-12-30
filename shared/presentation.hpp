#pragma once
// SixM Online native-first presentation (owner requirement, 2026-12-11).
//
// Server gameplay events -> this client-side model -> one fixed-size record a game-side presenter
// reads every frame. The presenter uses the game's own interfaces where SixM has them (the GPS
// waypoint, the player's health) and in-game drawn text otherwise (objective, checkpoints, race box,
// notifications). Gameplay code never depends on how a host presents: on a host without a presenter
// the CEF HUD shows the same events (the client reports which elements the game draws, see
// nativeFlags()).
//
// The record is plain data: no handles, no pointers, bounded text. It describes the whole desired
// presentation (not commands), so a presenter that misses frames, starts late or restarts converges
// on it, and an empty or stale record means "show nothing and clear what you made".
#include "shared/map_legend.hpp"
#include "shared/name_hash.hpp"
#include "shared/presentation_record.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <limits>
#include <vector>
#include <string>
#include <string_view>

namespace sixm {

template <std::size_t N> void boundedText(char (&out)[N], std::string_view text);
/// boundedText for a sentence people read: one that is too long ends after a whole word with "...", never inside a colour
/// code ("~y~") and with its colour closed.
template <std::size_t N> void clippedText(char (&out)[N], std::string_view text) {
    static_assert(N > 16);
    if (text.size() < N) return boundedText(out, text);
    std::string_view cut = text.substr(0, N - 7);  // "~s~..." and the end
    if (const auto space = cut.rfind(' '); space != cut.npos && space > cut.size() / 2) cut = cut.substr(0, space);
    const auto tildes = [](std::string_view s) { return std::count(s.begin(), s.end(), '~'); };
    if (tildes(cut) % 2) cut = cut.substr(0, cut.rfind('~'));
    while (!cut.empty() && (cut.back() == ' ' || cut.back() == ',' || cut.back() == '.' || cut.back() == ':' || (cut.back() & 0xC0) == 0x80)) cut.remove_suffix(1);
    boundedText(out, std::string(cut) + (tildes(cut) ? "~s~..." : "..."));
}

/// Copies UTF-8 `text` into `out`, cut between characters, control characters dropped.
template <std::size_t N> void boundedText(char (&out)[N], std::string_view text) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < text.size() && n + 1 < N;) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        const std::size_t len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (!len || i + len > text.size()) {
            ++i;  // invalid byte: skipped
            continue;
        }
        if (n + len + 1 > N)
            break;
        if (len == 1 && (c < 0x20 || c == 0x7F)) {
            ++i;
            continue;
        }
        std::memcpy(out + n, text.data() + i, len);
        n += len;
        i += len;
    }
    out[n] = '\0';
}

/// The game's own blip styles by SixM kind (shared/map_legend.hpp, which also names each kind's blip and files it
/// under the map's Online section). 0: unknown kind (not shown).
inline std::uint32_t blipStyle(std::string_view kind) { return map_legend::style(kind); }

static_assert(murmur64("player_story000_00") == 0x6B13B6B43F959856ull);

/// A "0x6A067574" / "hash_6A067574" text (vi-data interiors.json) as the hash it writes; 0 when it is neither.
inline std::uint32_t writtenHash(std::string_view s) {
    const bool hex0x = s.size() >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X'), hexHash = s.starts_with("hash_");
    if (!hex0x && !hexHash) return 0;
    const auto hex = s.substr(hex0x ? 2 : 5);
    if (hex.empty() || hex.size() > 8) return 0;
    std::uint32_t v = 0;
    const auto [end, ec] = std::from_chars(hex.data(), hex.data() + hex.size(), v, 16);
    return ec == std::errc{} && end == hex.data() + hex.size() ? v : 0;
}
inline bool hashableName(std::string_view s) {
    if (s.empty() || s.size() > 96) return false;
    for (const char c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
    return true;
}

/// An interior named by the server, as GET_INTERIOR_LOCATION_AND_NAMEHASH reports it on this build: the low 32 bits of
/// murmur64 of the MLO name, NOT joaat (in game 2026-12-16: the interior at the Rico Huxley tower's roof gave 0xE54AD0F1
/// = murmur64("dn33_rfa_1_rta"); joaat of a name never matched). "0x..." / "hash_..." are taken as written. 0: nothing.
inline std::uint32_t interiorNameHash(std::string_view s) {
    if (s.empty() || s.size() > 96) return 0;
    if (const auto written = writtenHash(s)) return written;
    if (s.starts_with("0x") || s.starts_with("0X") || s.starts_with("hash_") || !hashableName(s)) return 0;
    return std::uint32_t(murmur64(s));
}

/// An entity set named by the server: "0x6A067574" / "hash_6A067574" (vi-data interiors.json) as written, a name as its
/// joaat hash (the story scripts pass vi-data's joaat hashes to ACTIVATE_INTERIOR_ENTITY_SET). 0: nothing usable.
inline std::uint32_t doorHash(std::string_view s) {
    if (s.empty() || s.size() > 96) return 0;
    if (s.starts_with("0x") || s.starts_with("0X") || s.starts_with("hash_")) return writtenHash(s);
    return hashableName(s) ? map_legend::joaat(s) : 0;
}

class Presentation {
  public:
    const PresentationRecord &record() const { return r_; }
    // The server still decides which blips exist. Between its coarse map
    // updates only follow the exact visible replica, never a name or nearest
    // actor. No change to the shared presentation record or waypoint ids.
    template <class Locate> bool followPlayerBlips(Locate locate) {
        if (playerBlips_.empty()) return false;
        bool changed = false;
        for (auto &b : r_.blips) {
            if (!b.id || b.style != blipStyle("player")) continue;
            const auto it = playerBlips_.find(b.id);
            if (it == playerBlips_.end()) continue;
            float x{}, y{}, z{};
            if (!locate(it->second, x, y, z) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) ||
                std::abs(x) > 1e6f || std::abs(y) > 1e6f || std::abs(z) > 1e4f ||
                std::hypot(x-b.x, y-b.y, z-b.z) < .025f) continue;
            b.x = x; b.y = y; b.z = z;
            changed = true;
        }
        if (changed) ++r_.blipsRevision;
        return changed;
    }
    /// The elements a host presenter draws itself, for the HUD ("native" in the session status).
    static std::string nativeFlags(std::uint32_t flags) {
        auto b = [&](std::uint32_t f) { return (flags & f) ? "true" : "false"; };
        return std::string("{\"objective\":") + b(PresentationRecord::gameText) + ",\"race\":" + b(PresentationRecord::gameText) +
               ",\"notifications\":" + b(PresentationRecord::gameText) + ",\"health\":" + b(PresentationRecord::gameHealth) +
               ",\"gps\":" + b(PresentationRecord::gameWaypoint) + ",\"blips\":" + b(PresentationRecord::gameBlips) +
               ",\"panel\":" + b(PresentationRecord::gameHud) + ",\"session\":" + b(PresentationRecord::gameHud) + "}";
    }
    void setFlags(std::uint32_t flags) { r_.flags = flags; }
    /// Binds the presentation to a session. Events that arrived before the binding (the first objective
    /// and rank right after login) are kept; switching from one session to another, or clear(), starts over.
    void setSession(std::uint64_t session) {
        if (session == r_.session) return;
        if (r_.session) {
            const auto flags = r_.flags;
            r_ = {};
            objectivePoint_ = homePoint_ = {};
            homeText_[0] = '\0';
            rank_ = 0;
            layers_.clear();
            raceLayers_.clear();
            playerBlips_.clear();
            nextIndex_ = 0;
            ambientIds_.clear(); ambientHost_ = ambientGeneration_ = ambientSequence_ = ambientStamp_ = 0;
            ambientEnded_ = false;
            peerBodies_.clear();
            peerOutfits_.clear();
            r_.doorEntrance = {}; r_.doorInside = {};
            r_.flags = flags;
        }
        r_.session = session;
    }
    /// Clears everything (leave, disconnect, character change).
    void clear() { setSession(0); }

    /// A server notice. Returns whether the record changed. `now`: presenter clock (ms).
    bool apply(std::string_view wire, std::uint64_t now) {
        namespace json = msix::rt::json;
        json::Value msg;
        json::ParseError error;
        if (wire.size() > 8192 || !json::parse(wire, msg, error))
            return false;
        auto str = [](const json::Value &v, const char *key) -> std::string_view {
            auto p = v.find(key);
            return p && p->is_string() ? std::string_view(p->string()) : std::string_view{};
        };
        auto t = msg.find("t");
        auto script = msg.find("script");
        auto data = msg.find("data");
        if (!t || !t->is_string() || t->string() != "event" || !script || !script->is_bool() || !data || !data->is_object())
            return false;
        const auto name = str(msg, "name");
        auto num = [&](const json::Value &v, const char *key, double lo, double hi, double &out) {
            auto p = v.find(key);
            if (!p || !p->is_number() || !std::isfinite(p->number()) || p->number() < lo || p->number() > hi)
                return false;
            out = p->number();
            return true;
        };
        // Final review (live test, spawn offer heading 270): a heading is any finite number of degrees, taken as
        // (-180, 180]; never a reason to drop a teleport, a door or a race respawn.
        auto headingOf = [&](const json::Value &v, const char *key, double &out) {
            auto p = v.find(key);
            if (!p || !p->is_number() || !std::isfinite(p->number())) return false;
            double r = std::remainder(p->number(), 360.0);
            if (r <= -180.0) r += 360.0;
            out = r;
            return true;
        };
        auto point = [&](const json::Value *v, PresentationRecord::Point &out) {
            out = {};
            double x, y, z, radius = 0;
            if (!v || !v->is_object() || !num(*v, "x", -1e6, 1e6, x) || !num(*v, "y", -1e6, 1e6, y) || !num(*v, "z", -1e4, 1e4, z))
                return false;
            (void)num(*v, "radius", 0, 1000, radius);
            out = {1, float(x), float(y), float(z), float(radius)};
            return true;
        };
        const auto &d = *data;
        if (!script->boolean()) {  // the server's own gameplay events
            if (name == "online.world_ambient") return applyAmbient(d, now);
            if (const auto order = applyOrder(name, d, now)) return *order;
            if (name == "world.keep_out") {  // {places = {{x, y, z, radius}}}: the whole list
                const auto list = d.find("places");
                const bool none = list && list->is_object() && list->object().empty();
                if (!list || (!list->is_array() && !none)) return false;
                orders::KeepOut next;
                if (!none)
                    for (const auto &p : list->array()) {
                        double x = 0, y = 0, z = 0, radius = 0;
                        if (next.count >= next.places.size()) break;
                        if (!p.is_object() || !num(p, "x", -1e6, 1e6, x) || !num(p, "y", -1e6, 1e6, y) || !num(p, "z", -1e4, 1e4, z) || !num(p, "radius", 1, 1000, radius)) continue;
                        next.places[next.count++] = {float(x), float(y), float(z), float(radius)};
                    }
                r_.keepOut = next;
                return true;
            }
            if (name.starts_with("player.") && name != "player.vitals") return applyCombat(name, d, now);
            if (name == "world.places") {  // {open}: on activation ([world] open_places, adapters/larp/open_places.hpp)
                const auto open = d.find("open");
                if (!open || !open->is_bool()) return false;
                const auto before = r_.combatFlags;
                if (open->boolean()) r_.combatFlags |= PresentationRecord::openPlaces;
                else r_.combatFlags &= ~std::uint32_t(PresentationRecord::openPlaces);
                return r_.combatFlags != before;
            }
            if (name == "wallet.changed") {  // {cash, bank} in dollars: the HUD shows the server's cash (18)
                double cash = 0;
                if (!num(d, "cash", -1e15, 1e15, cash)) return false;
                const auto v = static_cast<std::int64_t>(cash);
                if (v == r_.serverCash) return false;
                r_.serverCash = v;
                return true;
            }
            if (name != "player.vitals")
                return false;
            double h, mh, a = 0, ma = 0;
            if (!num(d, "health", 0, 1e6, h) || !num(d, "max_health", 1, 1e6, mh))
                return false;
            const bool armorKnown = num(d, "armor", 0, 1e6, a) && num(d, "max_armor", 1, 1e6, ma);
            r_.health = float(std::clamp(h / mh, 0.0, 1.0));
            r_.armor = armorKnown ? float(std::clamp(a / ma, 0.0, 1.0)) : -1.f;
            ++r_.healthRevision;
            return true;
        }
        if (!name.starts_with("online."))
            return false;  // resource events for other pages
        double v;
        if (name == "online.objective") {
            const auto text = str(d, "text");
            if (str(d, "source") == "home") {
                if (text.empty()) homePoint_ = {};
                else if (!point(&d, homePoint_)) return false;
                boundedText(homeText_, text);
                if (r_.raceActive || objectivePoint_.set) return true;
            } else {
                if (text.empty() || !point(&d, objectivePoint_)) objectivePoint_ = {};
                if (!text.empty() || r_.raceActive) boundedText(r_.objective, text);
                if (r_.raceActive && r_.next.set) return true;
                // In a race (lobby, or finished and waiting for the others) the GPS leads to the race's own
                // objective or nowhere: the home route returns only when the race ends.
                if (!text.empty() || r_.raceActive) { route(objectivePoint_); return true; }
            }
            boundedText(r_.objective, homeText_);
            route(homePoint_);
            return true;
        }
        // Player actions (online.chat: F8 > Online > Players > a player). The server's own positions, at any distance.
        if (name == "online.player.waypoint") {  // {x, y, z, name}: the GPS waypoint, once
            PresentationRecord::Point at{};
            if (!point(&d, at)) return false;
            r_.waypointAt = at;
            r_.waypointStamp = now ? now : 1;
            ++r_.waypointSerial;
            return true;
        }
        if (name == "online.player.teleport") {  // {x, y, z, heading, name, exact}: the target's position; the game places you by it (exact: on it)
            double heading = 0;
            PresentationRecord::Point at{};
            if (!point(&d, at)) return false;
            (void)headingOf(d, "heading", heading);
            r_.teleportAt = at;
            r_.teleportHeading = float(heading);
            const auto exact = d.find("exact");
            r_.teleportExact = exact && exact->is_bool() && exact->boolean() ? 1 : 0;
            r_.teleportStamp = now ? now : 1;
            ++r_.teleportSerial;
            return true;
        }
        if (name == "online.player.spectate") {  // {active, session, entity, name, x, y, z, heading}; active false: it ended
            const auto active = d.find("active");
            if (!active || !active->is_bool()) return false;
            if (!active->boolean()) {
                if (!r_.spectateActive) return false;
                r_.spectateActive = 0;
                r_.spectateEntity = r_.spectateAtStamp = 0;
                r_.spectateAt = {};
                r_.spectateName[0] = r_.spectateSession[0] = '\0';
                return true;
            }
            const auto session = str(d, "session");
            if (session.empty() || session.size() >= sizeof(r_.spectateSession) ||
                !std::all_of(session.begin(), session.end(), [](char c) { return c >= '0' && c <= '9'; }))
                return false;
            std::uint64_t entity = 0;
            const auto e = str(d, "entity");
            if (!e.empty() && std::from_chars(e.data(), e.data() + e.size(), entity).ec != std::errc{}) entity = 0;
            const bool same = r_.spectateActive && session == std::string_view(r_.spectateSession);
            if (!same) {
                ++r_.spectateSerial;
                boundedText(r_.spectateSession, session);
                r_.spectateAt = {};
            }
            r_.spectateActive = 1;
            if (entity) r_.spectateEntity = entity;
            if (const auto n = str(d, "name"); !n.empty()) boundedText(r_.spectateName, n);
            double heading = 0;
            PresentationRecord::Point at{};
            if (point(&d, at)) {
                r_.spectateAt = at;
                if (headingOf(d, "heading", heading)) r_.spectateHeading = float(heading);
                r_.spectateAtStamp = now ? now : 1;
            }
            return true;
        }
        if (name == "online.home_door") {  // {entrance:{x,y,z,heading}, inside:{x,y,z,heading}, label, interior:{name, hash?,
                                           // sets:[...]}, move:{serial, to}}; without entrance and inside: no door. The
                                           // interior's name: interiorNameHash (murmur64); its sets: doorHash (joaat)
            auto point = [&](const char *key, PresentationRecord::Point &p, float &heading) {
                p = {}; heading = 0;
                auto o = d.find(key);
                double x, y, z, h = 0;
                if (!o || !num(*o, "x", -1e6, 1e6, x) || !num(*o, "y", -1e6, 1e6, y) || !num(*o, "z", -1e4, 1e4, z)) return false;
                headingOf(*o, "heading", h);
                p.set = 1; p.x = float(x); p.y = float(y); p.z = float(z); p.radius = 1.6f; heading = float(h);
                return true;
            };
            const bool a = point("entrance", r_.doorEntrance, r_.doorEntranceHeading);
            const bool b = point("inside", r_.doorInside, r_.doorInsideHeading);
            r_.doorInteriorHash = 0;
            r_.doorSetCount = 0;
            r_.doorSets = {};
            r_.doorLabel[0] = '\0';
            if (!(a && b)) {
                r_.doorEntrance = {}; r_.doorInside = {};
            } else {
                boundedText(r_.doorLabel, str(d, "label"));
                if (auto in = d.find("interior"); in && in->is_object()) {
                    r_.doorInteriorHash = interiorNameHash(str(*in, "hash"));
                    if (!r_.doorInteriorHash) r_.doorInteriorHash = interiorNameHash(str(*in, "name"));
                    if (auto sets = in->find("sets"); sets && sets->is_array())
                        for (const auto &set : sets->array()) {
                            if (r_.doorSetCount >= PresentationRecord::maxDoorSets) break;
                            const auto h = set.is_string() ? doorHash(set.string()) : 0u;
                            if (h) r_.doorSets[r_.doorSetCount++] = h;
                        }
                }
                // The server's own move: a new serial for the game each time, whatever the server's serial was.
                if (auto mv = d.find("move"); mv && mv->is_object()) {
                    const auto to = str(*mv, "to");
                    if (to == "inside" || to == "outside") {
                        ++r_.doorMoveSerial;
                        r_.doorMoveTo = to == "inside" ? 1 : 2;
                        r_.doorMoveStamp = now ? now : 1;
                    }
                }
            }
            ++r_.doorRevision;
            return true;
        }
        if (name == "online.pool_door") {  // {entrance:{x,y,z,heading}, inside:{x,y,z,heading}, label, interior:bool,
                                           // interior_hash?, move:{to}}; without entrance and inside: no pool door
            auto point = [&](const char *key, PresentationRecord::Point &p, float &heading) {
                p = {}; heading = 0;
                auto o = d.find(key);
                double x, y, z, h = 0;
                if (!o || !num(*o, "x", -1e6, 1e6, x) || !num(*o, "y", -1e6, 1e6, y) || !num(*o, "z", -1e4, 1e4, z)) return false;
                headingOf(*o, "heading", h);
                p.set = 1; p.x = float(x); p.y = float(y); p.z = float(z); p.radius = 1.6f; heading = float(h);
                return true;
            };
            const bool a = point("entrance", r_.poolDoorEntrance, r_.poolDoorEntranceHeading);
            const bool b = point("inside", r_.poolDoorInside, r_.poolDoorInsideHeading);
            r_.poolDoorInterior = 0;
            r_.poolDoorInteriorHash = 0;
            r_.poolDoorLabel[0] = '\0';
            if (!(a && b)) {
                r_.poolDoorEntrance = {}; r_.poolDoorInside = {};
            } else {
                boundedText(r_.poolDoorLabel, str(d, "label"));
                if (auto in = d.find("interior"); in && in->is_bool()) r_.poolDoorInterior = in->boolean() ? 1 : 0;
                r_.poolDoorInteriorHash = interiorNameHash(str(d, "interior_hash"));
                if (r_.poolDoorInteriorHash) r_.poolDoorInterior = 1;
                if (auto mv = d.find("move"); mv && mv->is_object()) {
                    const auto to = str(*mv, "to");
                    if (to == "inside" || to == "outside") {
                        ++r_.poolDoorMoveSerial;
                        r_.poolDoorMoveTo = to == "inside" ? 1 : 2;
                        r_.poolDoorMoveStamp = now ? now : 1;
                    }
                }
            }
            ++r_.poolDoorRevision;
            return true;
        }
        if (name == "online.blips") {  // one layer's blips (home, races, players...), replacing that layer
            const auto layer = str(d, "layer");
            auto list = d.find("blips");
            // An empty Lua table reaches the client as {} (MSix scripting before msix.json.array): an empty layer.
            const bool none = list && list->is_object() && list->object().empty();
            if (layer.empty() || layer.size() > 32 || !list || (!list->is_array() && !none)) return false;
            std::vector<PresentationRecord::Blip> blips;
            // "players", and "players_2", "players_3"... when they do not fit one message.
            const bool players = layer == "players" || layer.starts_with("players_");
            if (players)
                if (const auto old = layers_.find(std::string(layer)); old != layers_.end())
                    for (const auto &b : old->second) playerBlips_.erase(b.id);
            static const msix::rt::json::Array noBlips;
            for (const auto &b : none ? noBlips : list->array()) {
                if (blips.size() >= PresentationRecord::maxBlips) break;
                double x, y, z;
                const auto id = str(b, "id");
                // "as" (0.2.47): the kind for a game that knows it; "kind" is then what an older game shows instead.
                auto style = blipStyle(str(b, "as"));
                if (!style) style = blipStyle(str(b, "kind"));
                if (id.empty() || id.size() > 64 || !style || !num(b, "x", -1e6, 1e6, x) || !num(b, "y", -1e6, 1e6, y) || !num(b, "z", -1e4, 1e4, z)) continue;
                double radius = 0;  // an area: any kind with one, the area kinds always
                if (!num(b, "radius", 5, 5000, radius)) radius = map_legend::byStyle(style)->kind.starts_with("area_") ? 100 : 0;
                blips.push_back({blipId(layer, id), style, float(x), float(y), float(z), float(radius)});
                if (players && style == blipStyle("player")) {
                    const auto entity = str(b, "entity");
                    if (entity.empty() || entity.size() > 20) continue;
                    std::uint64_t key{};
                    const auto result = std::from_chars(entity.data(), entity.data() + entity.size(), key);
                    if (result.ec == std::errc{} && result.ptr == entity.data() + entity.size() && key)
                        playerBlips_[blips.back().id] = key;
                }
            }
            auto &kept = layers_[std::string(layer)];
            if (sameBlips(kept, blips)) return true;  // sent again unchanged: nothing for the game to redo
            kept = std::move(blips);
            flattenBlips();
            return true;
        }
        // 0.2.41.2: online.chat sends every line as online.chat and, for older games without the chat feed, as
        // online.notify "from: text" too. This game shows the chat line itself (chat_feed.hpp), so that copy is dropped.
        if (name == "online.chat") {
            std::string line(str(d, "from"));
            line += ": ";
            line += str(d, "text");
            lastChat_ = std::move(line);
            lastChatAt_ = now ? now : 1;
            return false;  // the chat feed and history show it
        }
        if (name == "online.notify") {
            const auto text = str(d, "text");
            if (lastChatAt_ && now - lastChatAt_ < 3000 && sameChatCopy(text, lastChat_)) return true;
            note(text, now);
            return true;
        }
        if (name == "online.look") {  // {model, model_key: 16 hex digits or "" (story character), outfit: 8 hex or ""}
            auto hex = [](std::string_view s, std::size_t digits, std::uint64_t &out) {
                out = 0;
                if (s.size() != digits) return false;
                for (const char c : s) {
                    const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
                    if (v < 0) return false;
                    out = (out << 4) | std::uint64_t(v);
                }
                return true;
            };
            std::uint64_t model = 0, outfit = 0;
            const auto key = str(d, "model_key");
            if (!key.empty() && (!hex(key, 16, model) || !model)) return false;
            const auto o = str(d, "outfit");
            if (!o.empty() && !hex(o, 8, outfit)) outfit = 0;
            // shape {fat, muscle, type?, parts?, face?}: the body and face on top of the person's own (absent: the
            // person's own).
            double fat = 0, muscle = 0;
            look::ShapeDetail detail{};
            if (const auto *shape = d.find("shape"); shape && shape->is_object()) {
                if (!num(*shape, "fat", bodyFatMin, bodyFatMax, fat)) fat = 0;
                if (!num(*shape, "muscle", bodyMuscleMin, bodyMuscleMax, muscle)) muscle = 0;
                look::readDetail(*shape, detail);
            }
            r_.lookDetail = detail;
            look::readPieces(d, r_.lookPieces);  // pieces {slot: id | "off"}, ink [id]: over the person's outfit
            r_.lookModel = model;
            r_.lookOutfit = std::uint32_t(outfit);
            r_.lookFat = std::int16_t(std::lround(fat));
            r_.lookMuscle = std::int16_t(std::lround(muscle));
            ++r_.lookRevision;
            return true;
        }
        if (name == "online.bodies") {  // {full, bodies: [{session, entity?: decimal ids, fat, muscle, parts?, face?}]}; all 0
                                        // removes one
            const auto *full = d.find("full");
            const auto *list = d.find("bodies");
            const bool replace = full && full->is_bool() && full->boolean();
            // An empty Lua table arrives as {}: an empty list.
            if (!list || !(list->is_array() || (list->is_object() && list->object().empty()))) return false;
            if (replace) peerBodies_.clear();
            auto decimal = [](const json::Value *v, std::uint64_t &out) {
                out = 0;
                if (!v || !v->is_string()) return false;
                const auto &st = v->string();
                const auto res = std::from_chars(st.data(), st.data() + st.size(), out);
                return res.ec == std::errc{} && res.ptr == st.data() + st.size() && out != 0;
            };
            if (list->is_array()) {
                if (list->array().size() > 256) return false;
                for (const auto &b : list->array()) {
                    if (!b.is_object()) continue;
                    std::uint64_t session = 0, entity = 0;
                    double fat, muscle;
                    if (!decimal(b.find("session"), session) || session == r_.session ||
                        !num(b, "fat", bodyFatMin, bodyFatMax, fat) || !num(b, "muscle", bodyMuscleMin, bodyMuscleMax, muscle))
                        continue;
                    const auto *ep = b.find("entity");
                    if (ep && !decimal(ep, entity)) continue;  // a bad entity drops the entry; absent keeps the one known
                    const auto f = std::int16_t(std::lround(fat)), m = std::int16_t(std::lround(muscle));
                    look::ShapeDetail detail{};
                    look::readDetail(b, detail);  // parts and face beside fat and muscle (0.2.40)
                    if (!f && !m && !detail.any()) peerBodies_.erase(session);
                    else if (peerBodies_.contains(session) || peerBodies_.size() < PresentationRecord::maxPeerBodies) {
                        auto &body = peerBodies_[session];
                        if (ep) body.entity = entity;
                        body.fat = f;
                        body.muscle = m;
                        body.detail = detail;
                    }
                }
            }
            r_.peerBodies = {};
            std::size_t n = 0;
            for (const auto &[session, body] : peerBodies_)
                r_.peerBodies[n++] = {session, body.entity, body.fat, body.muscle, 0, body.detail};
            ++r_.peerBodiesRevision;
            return true;
        }
        if (name == "online.outfits") {  // {full, outfits: [{session, entity?: decimal ids, model_key: 16 hex, outfit: 8 hex or ""}]}
            const auto *full = d.find("full");
            const auto *list = d.find("outfits");
            if (!list || !(list->is_array() || (list->is_object() && list->object().empty()))) return false;
            if (full && full->is_bool() && full->boolean()) peerOutfits_.clear();
            auto decimal = [](const json::Value *v, std::uint64_t &out) {
                out = 0;
                if (!v || !v->is_string()) return false;
                const auto &st = v->string();
                const auto res = std::from_chars(st.data(), st.data() + st.size(), out);
                return res.ec == std::errc{} && res.ptr == st.data() + st.size() && out != 0;
            };
            auto hex = [](std::string_view s, std::size_t digits, std::uint64_t &out) {
                out = 0;
                if (s.size() != digits) return false;
                for (const char c : s) {
                    const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
                    if (v < 0) return false;
                    out = (out << 4) | std::uint64_t(v);
                }
                return true;
            };
            if (list->is_array()) {
                if (list->array().size() > 256) return false;
                for (const auto &o : list->array()) {
                    if (!o.is_object()) continue;
                    std::uint64_t session = 0, entity = 0, model = 0, outfit = 0;
                    if (!decimal(o.find("session"), session) || session == r_.session) continue;
                    const auto text = str(o, "outfit");
                    if (!text.empty() && (!hex(text, 8, outfit) || !outfit)) continue;  // a bad outfit drops the entry
                    if (outfit && (!hex(str(o, "model_key"), 16, model) || !model)) continue;
                    const auto *ep = o.find("entity");
                    if (ep && !decimal(ep, entity)) continue;  // a bad entity drops the entry; absent keeps the one known
                    look::Pieces pieces{};
                    look::readPieces(o, pieces);  // 0.2.42: the pieces and tattoos over the outfit
                    if (!outfit && pieces.empty()) {  // 0.2.47: pieces alone (a hero's costume) go over the body they have
                        peerOutfits_.erase(session);
                    } else if (peerOutfits_.contains(session) || peerOutfits_.size() < PresentationRecord::maxPeerOutfits) {
                        auto &w = peerOutfits_[session];
                        if (ep) w.entity = entity;
                        w.model = model;
                        w.outfit = std::uint32_t(outfit);
                        w.pieces = pieces;
                    }
                }
            }
            r_.peerOutfits = {};
            std::size_t n = 0;
            r_.peerPieces = {};
            for (const auto &[session, w] : peerOutfits_) {
                r_.peerPieces[n] = {session, w.entity, w.pieces};
                r_.peerOutfits[n++] = {session, w.entity, w.model, w.outfit, 0};
            }
            ++r_.peerOutfitsRevision;
            return true;
        }
        if (name == "online.rank.changed") {
            // The server's own online.notify announces RP and rank-ups (colour-coded); nothing is drawn twice.
            double rank = 0;
            if (!num(d, "rank", 0, 100000, rank))
                return false;
            rank_ = rank;
            return false;
        }
        // {layer?, areas: [{id, name, x, y, z, radius}]}: the race start circles (21, 0.2.43 [auto_join]); the list replaces the
        // last one of its layer (0.2.49: two resources with races each keep theirs), [] clears them. An entry without a position or with a radius outside 2-50 m is dropped.
        if (name == "online.race.areas") {
            const auto *list = d.find("areas");
            const bool none = list && list->is_object();  // an empty Lua table
            const std::string layer(str(d, "layer"));
            if (!list || (!list->is_array() && !none) || layer.size() > 32) return false;
            if (!raceLayers_.contains(layer) && raceLayers_.size() >= 16) return false;
            std::vector<PresentationRecord::RaceArea> own;
            if (!none) for (const auto &a : list->array()) {
                if (own.size() == PresentationRecord::maxRaceAreas) break;
                PresentationRecord::Point at{};
                if (!a.is_object() || !point(&a, at) || at.radius < 2 || at.radius > 50) continue;
                auto &area = own.emplace_back();
                area.at = at;
                boundedText(area.name, str(a, "name"));
            }
            if (own.empty()) raceLayers_.erase(layer);
            else raceLayers_[layer] = std::move(own);
            r_.raceAreas = {};
            r_.raceAreaCount = 0;
            for (const auto &[key, areas] : raceLayers_)
                for (const auto &area : areas)
                    if (r_.raceAreaCount < PresentationRecord::maxRaceAreas) r_.raceAreas[r_.raceAreaCount++] = area;
            return true;
        }
        if (name == "online.race.lobby") {
            if (!r_.raceActive || r_.raceTimeMs >= 0) {  // a new race: nothing of the last one stays
                r_.result[0] = r_.resultTitle[0] = '\0';
                r_.resultAt = r_.resultsAt = 0;
                r_.resultRowCount = 0;
                r_.resultRows = {};
            }
            r_.raceActive = 1;
            r_.raceFoot = str(d, "mode") == "foot";
            boundedText(r_.raceName, str(d, "name"));
            r_.position = r_.lap = r_.checkpoint = 0;
            r_.raceStart = 0;
            r_.raceTimeMs = r_.bestLapMs = -1;
            r_.missedAt = 0;
            if (num(d, "players", 0, 1000, v))
                r_.racers = int(v);
            if (num(d, "max_players", 0, 1000, v))
                r_.maxRacers = int(v);
            r_.lobbyEndsAt = num(d, "starts_in_ms", 1, 3'600'000, v) ? now + std::uint64_t(v) : 0;
            if (num(d, "laps", 0, 1000, v)) r_.laps = int(v);
            if (num(d, "checkpoints", 0, 10000, v)) r_.checkpoints = int(v);
            // The start gate, the way down the road from it and checkpoint 1 (18): drawn from the lobby on.
            point(d.find("start"), r_.raceStartAt);
            point(d.find("start_aim"), r_.raceStartAim);
            point(d.find("first"), r_.raceFirstAt);
            return true;
        }
        if (name == "online.race.countdown" && num(d, "seconds", 0, 10, v)) {
            r_.raceActive = 1;
            r_.countdown = int(v);
            r_.countdownAt = now;
            r_.lobbyEndsAt = 0;
            if (v == 0)
                r_.raceStart = now;
            return true;
        }
        if (name == "online.race.checkpoint") {
            double index = 0, total = 0, lap = 0, laps = 0;
            if (!num(d, "index", 0, 10000, index) || !num(d, "total", 1, 10000, total))
                return false;
            (void)num(d, "lap", 0, 1000, lap);
            (void)num(d, "laps", 0, 1000, laps);
            r_.raceActive = 1;
            r_.checkpoints = int(total);
            r_.lap = int(lap);
            r_.laps = int(laps);
            point(d.find("next"), r_.next);
            point(d.find("after"), r_.after);
            point(d.find("from"), r_.raceNextFrom);  // the leg into `next` (18): a gate there stands across it
            const auto finish = d.find("finish");
            r_.raceNextFinish = r_.next.set && finish && finish->is_bool() && finish->boolean();
            // The HUD counts checkpoints passed (GTA Online: CHECKPOINT 3/12); the server names the one ahead.
            r_.checkpoint = r_.next.set ? std::max(0, int(index) - 1) : int(index);
            double best = 0;
            if (num(d, "best_lap_ms", 0, 86'400'000, best)) r_.bestLapMs = int(best);
            nextIndex_ = int(index);
            raceBlips();
            route(r_.next);
            return true;
        }
        if (name == "online.race.position") {
            double position, racers, elapsed;
            if (!num(d, "position", 1, 1000, position) || !num(d, "racers", 1, 1000, racers))
                return false;
            r_.position = int(position);
            r_.racers = int(racers);
            if (num(d, "elapsed_ms", 0, 86'400'000, elapsed) && now >= std::uint64_t(elapsed))
                r_.raceStart = now - std::uint64_t(elapsed);
            return true;
        }
        if (name == "online.race.finished") {
            double position = 0, racers = 0, time = 0, cash = 0, rp = 0;
            (void)num(d, "position", 1, 1000, position);
            (void)num(d, "racers", 1, 1000, racers);
            (void)num(d, "time_ms", 0, 86'400'000, time);
            (void)num(d, "cash", 0, 1e12, cash);
            (void)num(d, "rp", 0, 1e9, rp);
            const auto ms = std::uint64_t(time);
            // The racer's own clock and place stop at the line (the others race on).
            r_.raceTimeMs = int(time);
            if (position >= 1) r_.position = int(position);
            if (racers >= 1) r_.racers = int(racers);
            double best = 0;
            if (num(d, "best_lap_ms", 0, 86'400'000, best)) r_.bestLapMs = int(best);
            r_.checkpoint = r_.checkpoints;
            // The result card: place in yellow, time, money in green, RP in blue (shared/text_markup.hpp).
            const int p = int(position);
            char clock[16];
            formatRaceTime(clock, ms);
            char text[96];
            std::snprintf(text, sizeof(text), "~y~%s~s~ of %.0f   %s   ~g~+$%.0f~s~   ~b~+%.0f RP~s~", ordinal(p).c_str(), racers, clock, cash, rp);
            boundedText(r_.result, text);
            boundedText(r_.resultTitle, p == 1 ? "WINNER" : "FINISHED");
            r_.resultAt = now;
            r_.next = r_.after = r_.raceNextFrom = {};
            r_.raceNextFinish = 0;
            raceBlips();
            route(objectivePoint_);
            return true;
        }
        if (name == "online.race.results") {  // {final, rows: [{position, name, time_ms | dnf}]}
            auto rows = d.find("rows");
            if (!rows || !rows->is_array()) return false;
            r_.resultRows = {};
            std::uint32_t n = 0;
            for (const auto &row : rows->array()) {
                if (n >= PresentationRecord::maxResultRows) break;
                double position = 0, time = 0;
                if (!row.is_object() || !num(row, "position", 1, 1000, position)) continue;
                auto &out = r_.resultRows[n++];
                out.position = int(position);
                const auto dnf = row.find("dnf");
                out.timeMs = (dnf && dnf->is_bool() && dnf->boolean()) || !num(row, "time_ms", 0, 86'400'000, time) ? -1 : int(time);
                boundedText(out.name, str(row, "name"));
            }
            r_.resultRowCount = n;
            const auto final = d.find("final");
            if (final && final->is_bool() && final->boolean()) {
                if (!r_.resultTitle[0]) boundedText(r_.resultTitle, "DNF");  // still racing when the race ended
                r_.resultsAt = now;
            }
            return true;
        }
        if (name == "online.race.missed") {  // passed the checkpoint after the one needed
            r_.missedAt = now ? now : 1;
            return true;
        }
        // {x, y, z, heading}: back to the last checkpoint (respawn), or onto a start grid slot at the countdown (grid, 18).
        if (name == "online.race.respawn" || name == "online.race.grid") {
            double heading = 0;
            PresentationRecord::Point at{};
            if (!point(&d, at) || !headingOf(d, "heading", heading)) return false;
            r_.respawnAt = at;
            r_.respawnHeading = float(heading);
            r_.respawnStamp = now ? now : 1;
            r_.respawnKind = name == "online.race.grid" ? 1 : 0;
            ++r_.respawnSerial;
            return true;
        }
        if (name == "online.race.ended") {
            r_.raceActive = 0;
            r_.raceName[0] = '\0';
            r_.next = r_.after = {};
            r_.countdown = -1;
            r_.raceStart = 0;
            r_.position = r_.racers = r_.lap = r_.laps = r_.checkpoint = r_.checkpoints = r_.maxRacers = 0;
            r_.raceTimeMs = r_.bestLapMs = -1;
            r_.lobbyEndsAt = r_.missedAt = 0;
            r_.respawnAt = {};
            r_.raceStartAt = r_.raceStartAim = r_.raceFirstAt = r_.raceNextFrom = {};
            r_.raceNextFinish = 0;
            nextIndex_ = 0;
            raceBlips();
            route(objectivePoint_.set ? objectivePoint_ : homePoint_);
            if (!objectivePoint_.set) boundedText(r_.objective, homeText_);
            return true;
        }
        return false;
    }

  private:
    static std::uint32_t blipId(std::string_view layer, std::string_view id) {
        return presentationBlipId(layer.data(), layer.size(), id.data(), id.size());
    }
    static std::string ordinal(int p) {
        const char *suffix = (p % 100 >= 11 && p % 100 <= 13) ? "th" : p % 10 == 1 ? "st" : p % 10 == 2 ? "nd" : p % 10 == 3 ? "rd" : "th";
        return std::to_string(p) + suffix;
    }
    /// The next checkpoint and the one after as the game's own map blips (GTA Online shows the next two): the next
    /// in the objective style, the one after in the minor objective style, and the finish line in the race finish
    /// style whichever of the two it is. Layer "race_cp"; empty when no checkpoint is ahead.
    void raceBlips() {
        std::vector<PresentationRecord::Blip> list;
        const bool lastLap = r_.lap >= r_.laps;
        const bool nextFinish = lastLap && nextIndex_ == r_.checkpoints;
        const bool afterFinish = lastLap && nextIndex_ + 1 == r_.checkpoints;
        auto add = [&](const char *id, const PresentationRecord::Point &p, std::uint32_t style) {
            if (p.set) list.push_back({blipId("race_cp", id), style, p.x, p.y, p.z});
        };
        add("next", r_.next, nextFinish ? blipStyle("race_finish") : blipStyle("objective"));
        add("after", r_.after, afterFinish ? blipStyle("race_finish") : blipStyle("objective_minor"));
        const auto it = layers_.find("race_cp");
        if (list.empty() && it == layers_.end()) return;
        if (it != layers_.end() && sameBlips(it->second, list)) return;
        if (list.empty()) layers_.erase(it);
        else layers_["race_cp"] = std::move(list);
        flattenBlips();
    }
    // Orders of the server's scripts for this player (server/player_loadout.hpp): the server's own events, never a script's page event.
    // Nothing: not one of them.
    std::optional<bool> applyOrder(std::string_view name, const msix::rt::json::Value &d, std::uint64_t now) {
        namespace json = msix::rt::json;
        const auto str = [](const json::Value &v, const char *key) -> std::string_view {
            const auto p = v.find(key);
            return p && p->is_string() ? std::string_view(p->string()) : std::string_view{};
        };
        if (name == "player.engine") {  // {on}: the engine of the vehicle this player drives
            const auto on = d.find("on");
            if (!on || !on->is_bool()) return false;
            r_.engineOn = on->boolean() ? 1 : 0;
            r_.engineStamp = now ? now : 1;
            ++r_.engineSerial;
            return true;
        }
        if (name == "player.control") {  // the whole state; a missing key is normal
            const auto is = [&](const char *key, bool missing) {
                const auto v = d.find(key);
                return v && v->is_bool() ? v->boolean() : missing;
            };
            const auto pose = str(d, "pose");
            const std::uint32_t next = (pose == "hands_up" ? orders::handsUp : 0u) | (pose == "cuffed" ? orders::cuffed : 0u) |
                                       (is("freeze", false) ? orders::frozen : 0u) | (is("weapons", true) ? 0u : orders::noWeapons) |
                                       (is("vehicles", true) ? 0u : orders::noVehicles);
            if (next == r_.control) return false;
            r_.control = next;
            return true;
        }
        if (name == "player.poses") {  // {poses = {{entity, pose}}}: everybody else in a pose, the whole list
            const auto list = d.find("poses");
            const bool none = list && list->is_object() && list->object().empty();
            if (!list || (!list->is_array() && !none)) return false;
            r_.peerPoses = {};
            r_.peerPoseCount = 0;
            if (none) return true;
            for (const auto &p : list->array()) {
                if (r_.peerPoseCount >= r_.peerPoses.size()) break;
                const auto entity = str(p, "entity"), pose = str(p, "pose");
                const auto what = pose == "hands_up" ? orders::Pose::handsUp : pose == "cuffed" ? orders::Pose::cuffed : orders::Pose::none;
                std::uint64_t key{};
                const auto got = std::from_chars(entity.data(), entity.data() + entity.size(), key);
                if (entity.empty() || got.ec != std::errc{} || got.ptr != entity.data() + entity.size() || !key || what == orders::Pose::none) continue;
                r_.peerPoses[r_.peerPoseCount++] = {key, what, 0};
            }
            return true;
        }
        if (name == "player.loadout") {  // {serial, clear, take = {hash}, give = {{hash, ammo?}}}
            const auto whole = [](const json::Value *v, double lo, double hi, double &out) {
                if (!v || !v->is_number() || !(v->number() >= lo && v->number() <= hi) || v->number() != std::floor(v->number())) return false;
                out = v->number();
                return true;
            };
            orders::Loadout o;
            double serial = 0, n = 0;
            if (!whole(d.find("serial"), 1, 4294967295.0, serial)) return false;
            o.serial = std::uint32_t(serial);
            const auto clear = d.find("clear");
            o.clear = clear && clear->is_bool() && clear->boolean() ? 1 : 0;
            if (const auto take = d.find("take"); take && take->is_array())
                for (const auto &v : take->array())
                    if (o.takeCount < o.take.size() && whole(&v, 1, 4294967295.0, n)) o.take[o.takeCount++] = std::uint32_t(n);
            if (const auto give = d.find("give"); give && give->is_array())
                for (const auto &v : give->array()) {
                    if (o.giveCount >= o.give.size()) break;
                    if (!v.is_object() || !whole(v.find("hash"), 1, 4294967295.0, n)) continue;
                    auto &slot = o.give[o.giveCount++];
                    slot.hash = std::uint32_t(n);
                    if (whole(v.find("ammo"), 0, orders::Loadout::maxAmmo, n)) slot.ammo = std::int32_t(n);
                }
            return r_.loadouts.add(o);
        }
        return std::nullopt;
    }
    int nextIndex_{};
    static bool sameBlips(const std::vector<PresentationRecord::Blip> &a, const std::vector<PresentationRecord::Blip> &b) {
        return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const auto &l, const auto &r) {
            return l.id == r.id && l.style == r.style && l.x == r.x && l.y == r.y && l.z == r.z && l.radius == r.radius;
        });
    }
    /// All layers in one list. When a server sends more than fits, what matters most stays: where to go now, the other
    /// players, homes and the vehicle, then the rest, and the places to rob last.
    void flattenBlips() {
        r_.blips = {};
        std::size_t n = 0;
        const auto rank = [](std::uint32_t style) {
            using G = map_legend::Group;
            const auto g = map_legend::group(style);
            return g == G::always ? 0 : g == G::players ? 1 : g == G::homes ? 2 : style == blipStyle("robbery") ? 4 : 3;
        };
        for (int want = 0; want <= 4; ++want)
            for (const auto &[_, list] : layers_)
                for (const auto &b : list)
                    if (rank(b.style) == want && n < PresentationRecord::maxBlips) r_.blips[n++] = b;
        ++r_.blipsRevision;
    }
    std::map<std::string, std::vector<PresentationRecord::Blip>> layers_;
    std::map<std::string, std::vector<PresentationRecord::RaceArea>> raceLayers_;  // online.race.areas
    std::map<std::uint32_t, std::uint64_t> playerBlips_;
    struct PeerShape { std::uint64_t entity{}; std::int16_t fat{}, muscle{}; look::ShapeDetail detail{}; };
    std::map<std::uint64_t, PeerShape> peerBodies_;  // online.bodies: session -> entity, fat, muscle, detail
    struct PeerWear { std::uint64_t entity{}, model{}; std::uint32_t outfit{}; look::Pieces pieces{}; };
    std::map<std::uint64_t, PeerWear> peerOutfits_;  // online.outfits: session -> entity, model, outfit
    // The native presenter sees only local lifetime IDs. Two successive hosts may report
    // the same game handle; a reused or re-entering handle must create a new representation.
    std::map<std::uint32_t, AmbientItem> ambientIds_;
    std::uint32_t nextAmbientId_{};
    std::uint64_t ambientHost_{}, ambientGeneration_{}, ambientSequence_{}, ambientStamp_{};
    bool ambientEnded_{};

    bool applyAmbient(const msix::rt::json::Value &data, std::uint64_t now) {
        auto id = [&](const char *key, std::uint64_t &value) {
            auto p = data.find(key);
            if (!p || !p->is_string() || p->string().empty()) return false;
            const auto &s = p->string();
            const auto result = std::from_chars(s.data(), s.data()+s.size(), value);
            return result.ec == std::errc{} && result.ptr == s.data()+s.size() && value != 0;
        };
        std::uint64_t host{}, generation{}, sequence{};
        if (!r_.session || !id("host", host) || host == r_.session || !id("generation", generation) || !id("sequence", sequence) ||
            generation < ambientGeneration_) return false;
        const bool current = generation == ambientGeneration_;
        if (current && (host != ambientHost_ || ambientEnded_ || sequence <= ambientSequence_)) return false;
        const auto list = data.find("items"), part = data.find("part"), ended = data.find("ended");
        if (!list || !list->is_array() || !part || !part->is_string() || !ended || !ended->is_bool() ||
            list->array().size() > ambientPedBudget + ambientVehicleBudget ||
            part->string() != (list->array().empty() ? "0/0" : "1/1") || (ended->boolean() && !list->array().empty())) return false;
        decltype(ambientIds_) replacement;
        auto result = decltype(r_.ambient){};
        auto next = nextAmbientId_;
        unsigned pedestrians{}, vehicles{}, n{};
        for (const auto &word : list->array()) {
            AmbientItem a;
            if (!word.is_string() || !AmbientItem::parse(word.string(), a)) return false;
            pedestrians += a.kind == 'p' || a.driver != 0;
            vehicles += a.kind == 'v';
            const auto sourceId = a.id;
            if (pedestrians > ambientPedBudget || vehicles > ambientVehicleBudget || replacement.contains(sourceId)) return false;
            const auto prior = ambientIds_.find(sourceId);
            if (current && prior != ambientIds_.end()) {
                if (a.model != prior->second.model || a.kind != prior->second.kind) return false;
                a.id = prior->second.id;
            } else {
                if (next == std::numeric_limits<std::uint32_t>::max()) return false;
                a.id = ++next;
            }
            replacement.emplace(sourceId, a);
            result[n++] = a;
        }
        ambientIds_ = std::move(replacement);
        nextAmbientId_ = next; ambientHost_ = host; ambientGeneration_ = generation; ambientSequence_ = sequence;
        ambientStamp_ = now; ambientEnded_ = ended->boolean();
        r_.worldRole = ambientEnded_ ? 0 : 2;
        r_.ambient = result;
        ++r_.ambientRevision;
        return true;
    }
  public:
    bool expireAmbient(std::uint64_t now) {
        if (r_.worldRole != 2 || now < ambientStamp_ || now - ambientStamp_ < 3000) return false;
        ambientIds_.clear();
        r_.ambient = {};
        r_.worldRole = 0;
        ++r_.ambientRevision;
        return true;
    }
    /// Shared world role from the server's reply to world-ambient (1 host, 2 mirror).
    void setWorldRole(std::uint32_t role) {
        if (role == r_.worldRole) return;
        r_.worldRole = role;
        if (role != 2) { ambientIds_.clear(); ambientEnded_ = true; r_.ambient = {}; ++r_.ambientRevision; }
    }
  private:
    void route(const PresentationRecord::Point &p) {
        const auto &d = r_.destination;
        if (p.set == d.set && p.x == d.x && p.y == d.y && p.z == d.z)
            return;
        r_.destination = p;
        ++r_.destinationRevision;
    }
    /// Combat notices (server/combat.cpp): wanted level, death, respawn, the server's combat rules, own hits.
    bool applyCombat(std::string_view name, const msix::rt::json::Value &d, std::uint64_t now) {
        auto str = [&](const char *key) -> std::string_view {
            auto p = d.find(key);
            return p && p->is_string() ? std::string_view(p->string()) : std::string_view{};
        };
        auto integer = [&](const char *key, double lo, double hi, double &out) {
            auto p = d.find(key);
            if (!p || !p->is_number() || !std::isfinite(p->number()) || p->number() < lo || p->number() > hi) return false;
            out = p->number();
            return true;
        };
        auto flag = [&](const char *key) {
            auto p = d.find(key);
            return p && p->is_bool() && p->boolean();
        };
        double v = 0, was = 0;
        if (name == "player.combat") {  // {regen, pvp, loot, players_takedowns, players_push}: on activation (PvP protection
                                        // keeps its own event's bits)
            constexpr std::uint32_t kept = PresentationRecord::openPlaces | PresentationRecord::pvpProtected | PresentationRecord::pvpAvailable;
            r_.combatFlags = (r_.combatFlags & kept) | PresentationRecord::combatOn |
                             (flag("regen") ? PresentationRecord::serverRegen : 0u) | (flag("loot") ? PresentationRecord::lootFloat : 0u) |
                             (flag("players_takedowns") ? PresentationRecord::playersTakedowns : 0u) |
                             (flag("players_push") ? PresentationRecord::playersPush : 0u) |
                             (flag("vehicle_hits") ? PresentationRecord::vehicleHits : 0u) |
                             (flag("downed") ? PresentationRecord::downedMode : 0u) |
                             (flag("witness_reports") ? PresentationRecord::witnessReports : 0u);
            return true;
        }
        if (name == "player.struck") {  // {kind, entity}: another player's punch on this one, accepted by the server (0.2.43)
            const auto kind = str("kind");
            r_.struckKind = kind == "melee" ? 1u : kind == "firearm" ? 2u : 0u;
            if (!r_.struckKind) return false;
            r_.struckEntity = integer("entity", 1, 9007199254740991.0, v) ? std::uint64_t(v) : 0u;
            r_.struckStamp = now ? now : 1;
            ++r_.struckSerial;
            return true;
        }
        if (name == "player.pvp_protection") {  // {enabled, available, why?}: the player's PvP protection (0.2.43)
            const auto before = r_.combatFlags;
            constexpr std::uint32_t bits = PresentationRecord::pvpProtected | PresentationRecord::pvpAvailable;
            r_.combatFlags = (r_.combatFlags & ~bits) | (flag("enabled") ? PresentationRecord::pvpProtected : 0u) |
                             (flag("available") ? PresentationRecord::pvpAvailable : 0u);
            if (str("why") == "menu-policy" && (before & PresentationRecord::pvpProtected))
                note("PvP protection is off: this server no longer allows it for you", now);
            return r_.combatFlags != before;
        }
        if (name == "player.wanted") {  // {level, was, source, origin, label?, reason}
            if (!integer("level", 0, 5, v)) return false;
            (void)integer("was", 0, 5, was);
            const auto source = str("source");
            r_.wantedLevel = int(v);
            // The game's stars are taken away only where the server ended stars the game was given or the player died:
            // a clear because this client left combat ("server") or left ("left") is no reason to undo the police's
            // own chase (fix 0.2.40: wanted on by default; nothing suppresses it), and "escaped" is the game's own 0.
            const auto reason = str("reason");
            // 0.2.43 fix: "arrested" (the server's police caught the player, server/police.hpp): the stars go and the game
            // plays the arrest (wantedClear 2, combat_host.inl).
            r_.wantedClear = source == "cleared" && (reason == "origin-cleared" || reason == "death") ? 1
                             : source == "cleared" && reason == "arrested"                         ? 2
                                                                                                    : 0;
            r_.wantedShared = source == "shared" ? 1 : 0;
            r_.wantedClearBelow = r_.wantedClear ? int(was) : 0;
            ++r_.wantedSerial;
            const auto origin = str("origin");
            if (source == "shared" && int(v) > int(was)) {
                // `label`: what a resource's raise calls it ("street deal"), else the player whose stars are shared.
                std::string line = flag("label") && !origin.empty() ? "Wanted: " : "Wanted: you are with ";
                line += origin.empty() ? std::string_view("a wanted player") : origin;
                note(line, now);
            } else if (r_.wantedClear && was > 0 && str("reason") == "origin-cleared") {
                note("Your crew lost the cops", now);
            } else if (r_.wantedClear == 2) {
                note("Busted: the police arrested you", now);
            }
            return true;
        }
        if (name == "player.died") {  // {cause, deaths, killer}
            ++r_.deathSerial;
            r_.deathStamp = now ? now : 1;
            r_.respawnedAt = 0;
            r_.protectedUntil = 0;
            boundedText(r_.killer, str("killer"));
            r_.health = 0;
            return true;
        }
        if (name == "player.respawned") {  // {location, health, armor, protected_ms}
            r_.respawnedAt = now ? now : 1;
            // The longer of the spawn protection and a teleport protection the server announced just before.
            const std::uint64_t spawn = integer("protected_ms", 1, 120000, v) ? (now ? now : 1) + std::uint64_t(v) : 0;
            r_.protectedUntil = std::max(r_.protectedUntil, spawn);
            r_.killer[0] = '\0';
            return true;
        }
        if (name == "player.wallet") {  // {mode, cap, bank}: [economy] game_wallet (20; docs/developers/GAME_WALLET.md)
            const auto mode = str("mode");
            r_.walletMode = mode == "sync" ? 3u : mode == "mirror" ? 2u : mode == "read" ? 1u : 0u;  // 3: 0.2.43 sync
            r_.walletBank = r_.walletMode || flag("bank") ? 1u : 0u;
            // Up to $1 billion (0.2.43): the game module raises the game's own $20,000 pocket limit for a cap above it
            // (adapters/larp/pocket_limit.hpp); an older module reads a cap above 20000 as 20000.
            r_.walletCap = integer("cap", 1, 1000000000, v) ? std::int64_t(v) : 20000;
            // 0.2.43 r3 review (sync): the largest fall charged as one purchase; absent: the game module's own default.
            r_.walletSpendMost = integer("spend_most", 1, 1000000000, v) ? std::int64_t(v) : 0;
            return true;
        }
        if (name == "player.protected") {  // {ms, reason}: teleport protection from now (0: it ended)
            if (!integer("ms", 0, 120000, v)) return false;
            r_.protectedUntil = v > 0 ? (now ? now : 1) + std::uint64_t(v) : 0;
            return true;
        }
        if (name == "player.hit") {  // {victim, damage, killed}: this player's own accepted hit
            if (!flag("killed")) return false;
            std::string line = "You killed ";
            line += str("victim").empty() ? std::string_view("a player") : str("victim");
            note(line, now);
            return true;
        }
        return false;
    }
    void note(std::string_view text, std::uint64_t now) {
        if (text.empty())
            return;
        std::move_backward(r_.notes.begin(), r_.notes.end() - 1, r_.notes.end());
        r_.notes[0] = {};
        r_.notes[0].at = now ? now : 1;
        clippedText(r_.notes[0].text, text);
    }
    PresentationRecord r_{};
    PresentationRecord::Point objectivePoint_{}, homePoint_{};
    char homeText_[sizeof(PresentationRecord::objective)]{};
    double rank_{};
    /// The notify copy of a chat line ("from: text", cut by an older server at 120 bytes, maybe inside a UTF-8 character,
    /// or cut on a character by a newer one) matches the chat line it copies: the same start, ignoring a broken last
    /// character and a U+FFFD replacement at the cut (12-17: Japanese and Russian lines showed twice).
    static bool sameChatCopy(std::string_view copy, std::string_view line) {
        if (copy.size() >= 3 && copy.substr(copy.size() - 3) == "\xEF\xBF\xBD") copy.remove_suffix(3);
        // drop a trailing incomplete UTF-8 sequence
        std::size_t back = 0;
        while (back < copy.size() && back < 4 && (static_cast<unsigned char>(copy[copy.size() - 1 - back]) & 0xC0) == 0x80) ++back;
        if (back < copy.size()) {
            const unsigned char lead = static_cast<unsigned char>(copy[copy.size() - 1 - back]);
            const std::size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
            if (need > back + 1) copy.remove_suffix(back + 1);
        }
        return !copy.empty() && line.size() >= copy.size() && line.compare(0, copy.size(), copy) == 0;
    }
    std::string lastChat_;        ///< the last online.chat line as "from: text" (its online.notify copy is dropped)
    std::uint64_t lastChatAt_{};
};

}  // namespace sixm
