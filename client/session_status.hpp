#pragma once
// C016: the multiplayer session as the player sees it, built only from this connection's own
// lifecycle: the transport, the login result and the server's non-script session notices. The
// in-game HUD shows it (sixm.session.changed, sixm.session.get); nothing a page or a server
// script sends can set it.
//
//   connecting -> authenticating -> loading_character / synchronising_world -> spawning -> connected
//   any state  -> disconnected (left, game closed) or failed (refused, lost, timed out)
//
// "connected" needs both a successful login and the server's session.spawned for this
// connection's own entity. A later session.loading (character switch, world reload) returns to
// loading until the next spawn, except while the character comes back from a death or a respawn:
// that re-admission keeps "connected" (0.2.41.1). One client process serves one connection: a reconnect is a new
// process and starts from "connecting"; "reconnecting" is reserved for a client that retries
// on its own (none does yet).
#include "client/login_refusal.hpp"
#include "client/rtt.hpp"
#include "shared/json.hpp"
#include "shared/server_rules.hpp"
#include "shared/ui_profile.hpp"

#include <msix/runtime/sdk/json.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace sixm::client {

enum class Link { connecting, authenticating, loading_character, synchronising_world, spawning, connected, reconnecting, disconnected, failed };

inline const char *linkName(Link l) {
    switch (l) {
    case Link::connecting: return "connecting";
    case Link::authenticating: return "authenticating";
    case Link::loading_character: return "loading_character";
    case Link::synchronising_world: return "synchronising_world";
    case Link::spawning: return "spawning";
    case Link::connected: return "connected";
    case Link::reconnecting: return "reconnecting";
    case Link::disconnected: return "disconnected";
    case Link::failed: return "failed";
    }
    return "connecting";
}

class SessionStatus {
  public:
    [[nodiscard]] Link state() const { return state_; }
    [[nodiscard]] unsigned generation() const { return generation_; }
    [[nodiscard]] bool ended() const { return state_ == Link::disconnected || state_ == Link::failed; }
    [[nodiscard]] bool needsCharacterPicker() const {
        return state_ == Link::loading_character && profileKnown_ && profile_.mode == "roleplay" &&
               std::find(profile_.resources.begin(), profile_.resources.end(), "character") != profile_.resources.end();
    }
    [[nodiscard]] bool profileKnown() const { return profileKnown_; }
    /// gameplay.toml [client.world] and [client.hud] for the game module (shared/server_rules.hpp rules::Rule).
    [[nodiscard]] std::uint32_t rules() const { return rules_; }
    /// Back from a death or a respawn, still connected, until the respawned character is admitted again.
    [[nodiscard]] bool respawning() const { return respawning_; }
    [[nodiscard]] const uiprofile::Profile &profile() const { return profile_; }
    // For the game's own panel and session card (client/hud_link.hpp).
    [[nodiscard]] const std::string &server() const { return server_; }
    [[nodiscard]] const std::string &message() const { return message_; }
    [[nodiscard]] long players() const { return players_; }
    [[nodiscard]] long capacity() const { return capacity_; }
    /// The elements the game draws itself (shared/presentation.hpp Presentation::nativeFlags), for the HUD.
    /// Proximity voice (client/voice/link.hpp hudJson): mode, own talking and mute, who is speaking nearby.
    bool setVoice(std::string json) {
        if (json == voice_) return false;
        voice_ = std::move(json);
        ++generation_;
        return true;
    }
    bool setNative(std::string json) {
        if (json == native_) return false;
        native_ = std::move(json);
        ++generation_;
        return true;
    }

    /// The server granted this connection its entity (welcome): the account login comes next.
    /// `spawnGated`: the server admits characters on a verified spawn (runtime readiness) and
    /// sends session.spawned; otherwise a successful login is the admission.
    bool joined(Id entity, bool spawnGated) {
        entity_ = entity;
        spawnGated_ = spawnGated;
        return set(Link::authenticating, "");
    }
    /// The login result (request 0) and, for a refusal, the server's reason (client/login_refusal.hpp).
    bool login(bool ok, std::string_view reason = {}) {
        loggedIn_ = ok;
        if (!ok) return set(Link::failed, loginRefusal(reason));
        return spawnGated_ ? false : set(Link::connected, "");
    }
    /// A server notice. Returns true when what the HUD shows changed.
    bool notice(std::string_view text) {
        namespace json = msix::rt::json;
        if (ended() || text.empty() || text.front() != '{') return false;
        json::Value v;
        json::ParseError err;
        if (!json::parse(text, v, err) || !v.is_object()) return false;
        const auto *t = v.find("t"), *n = v.find("name"), *s = v.find("script"), *d = v.find("data");
        // Only the server's own lifecycle notices; a script event never moves the session state.
        if (!t || !t->is_string() || t->string() != "event" || !n || !n->is_string() || !s || !s->is_bool() || s->boolean() ||
            !d || !d->is_object())
            return false;
        const std::string &name = n->string();
        if (name == "ui.profile") return applyProfile(*d);
        // The same options for this player alone, over the server's (a police officer on duty without a wanted level).
        if (name == "client.options") {
            const auto next = rules::apply(rules_, d);
            if (next == rules_) return false;
            rules_ = next;
            ++generation_;
            return true;
        }
        // A death or a respawn. The
        // server re-admits the same character after it: its readiness drops, and session.loading and
        // session.spawn_target come again until the respawned body is in (session.spawned). The network session
        // stays up all the while, so the player stays connected and the HUD shows no joining card.
        if (name == "player.died" || name == "player.respawned") {
            // In-place revival keeps the same admission. There will be no
            // session.spawned to clear the pending flag on this path.
            const auto *revived = d->find("revived");
            if (state_ == Link::connected)
                respawning_ = !(name == "player.respawned" && revived && revived->is_bool() && revived->boolean());
            return false;
        }
        if (name == "session.loading") {
            bool changed = false;
            if (const auto *srv = d->find("server"); srv && srv->is_string() && srv->string() != server_ && srv->string().size() <= 128) {
                server_ = srv->string();
                changed = true;
            }
            const auto *ph = d->find("phase");
            const std::string phase = ph && ph->is_string() ? ph->string() : "";
            spawned_ = false;
            const Link next = phase == "account" ? Link::authenticating : phase == "character" ? Link::loading_character : Link::synchronising_world;
            if (respawning_ && state_ == Link::connected && next == Link::synchronising_world) {
                if (changed) ++generation_;
                return changed;
            }
            respawning_ = false;  // a character switch or a new sign-in is a real reload
            return set(next, next == Link::loading_character ? characterHint() : "") || changed;
        }
        if (name == "session.spawn_target") return state_ == Link::connected ? false : set(Link::spawning, "");
        if (name == "session.spawned") {
            const auto *e = d->find("entity"), *sel = d->find("selection");
            if (!loggedIn_ || !e || !e->is_string() || e->string() != std::to_string(entity_)) return false;
            spawned_ = true;
            respawning_ = false;
            if (sel && sel->is_string() && sel->string().size() <= 20) selection_ = sel->string();
            return set(Link::connected, "");
        }
        return false;
    }
    /// The reply to a latency probe: the server's player count, when it sends one.
    bool pong(std::string_view text) {
        namespace json = msix::rt::json;
        json::Value v;
        json::ParseError err;
        if (!json::parse(text, v, err) || !v.is_object()) return false;
        const auto *p = v.find("players"), *c = v.find("capacity");
        if (!p || !p->is_number() || !c || !c->is_number()) return false;
        const long players = static_cast<long>(p->number()), capacity = static_cast<long>(c->number());
        if (players < 0 || capacity <= 0 || players > 100000 || capacity > 100000) return false;
        const bool changed = players != players_ || capacity != capacity_;
        players_ = players;
        capacity_ = capacity;
        return changed;
    }
    /// The connection ended. `failed`: refused, lost or timed out; otherwise the player left.
    bool end(bool failed, std::string message) {
        if (ended()) return false;
        return set(failed ? Link::failed : Link::disconnected, std::move(message));
    }

    /// The data of sixm.session.changed and the result of sixm.session.get.
    [[nodiscard]] std::string json(Id now, const RttTracker &rtt) const {
        std::string out = "{\"state\":\"" + std::string(linkName(state_)) + "\",\"generation\":" + std::to_string(generation_) +
                          ",\"server\":\"" + jsonEscape(server_) + "\",\"message\":\"" + jsonEscape(message_) + "\",\"selection\":\"" +
                          jsonEscape(selection_) + "\"";
        out += players_ >= 0 ? ",\"players\":" + std::to_string(players_) + ",\"capacity\":" + std::to_string(capacity_)
                             : std::string(",\"players\":null,\"capacity\":null");
        const char *rs = ended() ? "unavailable" : rtt.state(now);
        out += ",\"rtt\":{\"state\":\"" + std::string(rs) + "\",\"ms\":" +
               (std::string_view(rs) == "unavailable" ? std::string("null") : std::to_string(rtt.smoothedMs())) +
               ",\"last_ms\":" + (rtt.samples() ? std::to_string(rtt.lastMs()) : std::string("null")) +
               ",\"samples\":" + std::to_string(rtt.samples()) + ",\"lost\":" + std::to_string(rtt.lost()) + "}";
        out += ",\"packet_loss\":null"; // not measured on this transport
        out += ",\"profile\":{\"name\":\"" + jsonEscape(profile_.name) + "\",\"known\":" + (profileKnown_ ? "true" : "false") +
               ",\"hud_modules\":" + uiprofile::list(profile_.modules) + "}";
        if (!native_.empty()) out += ",\"native\":" + native_;  // SixM Online: what the game itself draws
        if (!voice_.empty()) out += ",\"voice\":" + voice_;     // proximity voice (docs/VOICE.md)
        out += "}";
        return out;
    }

  private:
    std::string native_;
    std::string voice_;
    bool set(Link next, std::string message) {
        if (next == state_ && message == message_) return false;
        state_ = next;
        message_ = std::move(message);
        ++generation_;
        return true;
    }
    std::string characterHint() const {
        if (!profileKnown_) return "Waiting for the server to load your character.";
        return std::find(profile_.resources.begin(), profile_.resources.end(), "character") != profile_.resources.end()
            ? "Press F2 to choose a character if prompted."
            : "Waiting for the server to select your character.";
    }

    bool applyProfile(const msix::rt::json::Value &d) {
        namespace json = msix::rt::json;
        auto strings = [](const json::Value *a, std::vector<std::string> &out) {
            if (!a || !a->is_array() || a->array().size() > 32) return false;
            for (const auto &x : a->array()) {
                if (!x.is_string()) return false;
                out.push_back(x.string());
            }
            return true;
        };
        std::vector<std::string> resources, modules;
        const auto *pn = d.find("profile");
        if (!strings(d.find("resources"), resources) || !strings(d.find("hud_modules"), modules)) return false;
        // A newer server may name modules this client does not have: those are left out.
        std::erase_if(modules, [](const std::string &m) {
            return std::find(uiprofile::hudModules().begin(), uiprofile::hudModules().end(), m) == uiprofile::hudModules().end();
        });
        try {
            profile_ = uiprofile::make(pn && pn->is_string() ? pn->string() : "", &resources, &modules);
        } catch (const std::invalid_argument &) {
            return false; // keep the client's default (freeroam)
        }
        // Roleplay and Online share a HUD profile. Only the server mode identifies the join flow.
        if (const auto *mode = d.find("mode"); mode && mode->is_string() && uiprofile::validId(mode->string()))
            profile_.mode = mode->string();
        profileKnown_ = true;
        if (state_ == Link::loading_character) message_ = characterHint();
        if (const auto *srv = d.find("server"); srv && srv->is_string() && !srv->string().empty() && srv->string().size() <= 128)
            server_ = srv->string();
        // gameplay.toml [presence] (client/discord_presence.hpp): sent only when the server changed it. A bad value keeps
        // the defaults; the server already refuses to start with one.
        profile_.presence = {};
        if (const auto *pr = d.find("presence"); pr && pr->is_object())
            if (const auto *on = pr->find("enabled"); on && on->is_bool()) profile_.presence.enabled = on->boolean();
        rules_ = rules::apply(0, d.find("options"));
        ++generation_;
        return true;
    }

    Link state_ = Link::connecting;
    std::string server_, message_, selection_;
    unsigned generation_ = 1;
    Id entity_{};
    bool loggedIn_ = false, spawned_ = false, profileKnown_ = false, spawnGated_ = true, respawning_ = false;
    long players_ = -1, capacity_ = -1;
    uiprofile::Profile profile_;
    std::uint32_t rules_{};
};

} // namespace sixm::client
