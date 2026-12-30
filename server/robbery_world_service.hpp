#pragma once
// 0.2.43 shared robbery world state: the server's glue around RobberyWorldBook (server/robbery_world.hpp). Gameplay
// (server/gameplay.cpp) owns one when gameplay.toml [robbery_world] enabled = true, routes the "robbery-fixture" player
// command here, calls update() every tick, and binds msix.robbery_world.* for resources.
//
// Wire (robberyWorldCapability, protocol/codec.hpp; only to and from sessions that negotiated it):
//   robbery.world {enabled, catalogue, anims, explosion, shake, fresh_ms}   the fixture catalogue and the effects; sent when
//       the server first has the player's position, after every respawn or reconnect, and every 30 s
//   robbery.site {site ("%08x"), instance, rev, reset, owner, part, parts, fixtures}   a site's whole state (in parts of
//       rworld::partFixtures), when the player comes near it and after every change; again every 30 s
//   robbery.site {site, instance, gone = true}   the site left the player's interest
//   robbery-fixture ...   (client) a fixture change its game saw (shared/robbery_world.hpp)
// Resource events: sixm.robbery.fixture {session, character_id, site, instance, kind, model, flags, added, value, x, y, z}
// for every accepted change (`added`: the flags this player set first: the first at a case wins it), and
// sixm.robbery.reset {site, instance, reason} for every reset, sixm.robbery.owner {site, instance, session, previous, reason}
// when the place's owner changes (server/robbery_world.hpp "Owner"). A report that comes second ("already") is told too,
// with added = 0 and first = false.
#include "server/robbery_world.hpp"
#include "server/ui_pages.hpp"

#include <msix/scripting/value.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace sixm {

class RobberyWorldService {
    using Json = msix::server::Json;
  public:
    using Value = msix::script::Value;
    using Ms = RobberyWorldBook::Ms;
    using Where = RobberyWorldBook::Where;
    struct Hooks {
        std::function<std::optional<Where>(const std::string &session)> where;   ///< nullopt: not in the world
        std::function<void(const std::string &session, const std::string &name, std::string text)> notice;
        std::function<void(std::string_view event, const Value &payload)> emit;
        std::function<std::string(const std::string &session)> character;      ///< "" none
    };
    struct Config {
        bool enabled{};
        RobberyWorldBook::Settings book{};
        int explosionType{58};       ///< the game's explosion type for a charge going off on other screens: 58 breach (explosions.json; 2 is a molotov); -1 none
        double explosionShake{0.3};  ///< camera shake of that explosion
        std::uint32_t freshMs{2500}; ///< how old a change may be for viewers to still play its clip, glass and explosion
        std::vector<rworld::ActionAnim> anims;
    };
    static constexpr Ms resendMs = 30000, deliverMs = 200;

    /// gameplay.toml [robbery_world]. Throws std::runtime_error on a bad value (the server refuses to start, as for
    /// every other section).
    static Config configure(const Value &gameplayToml) {
        Config c;
        const Value *t = gameplayToml.is_map() ? gameplayToml.find("robbery_world") : nullptr;
        if (!t) return c;
        if (!t->is_map()) throw std::runtime_error("gameplay.toml: [robbery_world] must be a table");
        auto num = [&](std::string_view key, double fallback, double lo, double hi) {
            const Value *v = t->find(key);
            if (!v) return fallback;
            if (!v->is_number() || v->as_number() < lo || v->as_number() > hi)
                throw std::runtime_error("gameplay.toml: [robbery_world] " + std::string(key) + " must be a number from " + std::to_string(lo) +
                                         " to " + std::to_string(hi));
            return v->as_number();
        };
        if (const Value *v = t->find("enabled")) {
            if (!v->is_bool()) throw std::runtime_error("gameplay.toml: [robbery_world] enabled must be true or false");
            c.enabled = v->as_bool();
        }
        auto &b = c.book;
        b.interestM = num("interest_m", b.interestM, 20, 500);
        b.leaveM = std::max(b.interestM + 10, num("leave_m", b.leaveM, 30, 600));
        b.siteRadiusM = num("site_radius_m", b.siteRadiusM, 10, 300);
        b.resetIdleMs = Ms(num("reset_idle_s", double(b.resetIdleMs / 1000), 60, 86400) * 1000);
        b.chargeTimeoutMs = Ms(num("charge_timeout_s", double(b.chargeTimeoutMs / 1000), 10, 3600) * 1000);
        b.perSecond = num("reports_per_second", b.perSecond, 1, 50);
        c.explosionType = int(num("explosion_type", c.explosionType, -1, 100));
        c.explosionShake = num("explosion_shake", c.explosionShake, 0, 2);
        c.freshMs = std::uint32_t(num("fresh_ms", c.freshMs, 0, 20000));
        bool defaults = true;
        if (const Value *v = t->find("default_fixtures")) {
            if (!v->is_bool()) throw std::runtime_error("gameplay.toml: [robbery_world] default_fixtures must be true or false");
            defaults = v->as_bool();
        }
        if (!defaults) b.catalogue.clear();
        if (const Value *list = t->find("fixtures")) {
            if (!list->is_array()) throw std::runtime_error("gameplay.toml: [[robbery_world.fixtures]] must be an array of tables");
            for (const auto &e : list->as_array()) {
                const auto bad = [](const std::string &why) { return std::runtime_error("gameplay.toml: [[robbery_world.fixtures]] " + why); };
                if (!e.is_map()) throw bad("entries are tables {kind, model, after?, reach_m?}");
                rworld::Entry entry;
                const Value *k = e.find("kind");
                entry.kind = k && k->is_string() ? rworld::kindFrom(k->as_string()) : rworld::none;
                if (!entry.kind || entry.kind == rworld::entitySet)
                    throw bad("kind must be case, loot, till, safe, door, vault, keypad, charge, trolley or shutter");
                const Value *m = e.find("model");
                entry.model = m && m->is_string() ? model(m->as_string()) : 0;
                if (!entry.model) throw bad("model must be a model name or its 64-bit key (\"0x...\")");
                if (const Value *a = e.find("after")) {
                    entry.after = a->is_string() ? model(a->as_string()) : 0;
                    if (!entry.after) throw bad("after must be a model name or its 64-bit key");
                }
                if (const Value *r = e.find("reach_m")) {
                    if (!r->is_number() || r->as_number() < 0.5 || r->as_number() > rworld::maxReach) throw bad("reach_m must be 0.5-8");
                    entry.reach = float(r->as_number());
                }
                b.catalogue.erase(std::remove_if(b.catalogue.begin(), b.catalogue.end(), [&](const rworld::Entry &x) { return x.model == entry.model; }),
                                  b.catalogue.end());
                b.catalogue.push_back(entry);
            }
        }
        if (b.catalogue.size() > rworld::maxCatalogue)
            throw std::runtime_error("gameplay.toml: [robbery_world] at most " + std::to_string(rworld::maxCatalogue) + " fixture models");
        if (const Value *list = t->find("anims")) {
            if (!list->is_array()) throw std::runtime_error("gameplay.toml: [[robbery_world.anims]] must be an array of tables");
            for (const auto &e : list->as_array()) {
                const auto bad = [](const std::string &why) { return std::runtime_error("gameplay.toml: [[robbery_world.anims]] " + why); };
                if (!e.is_map()) throw bad("entries are tables {action, dict, clip, ms?}");
                rworld::ActionAnim a;
                const Value *k = e.find("action");
                a.action = k && k->is_string() ? rworld::actionFrom(k->as_string()) : rworld::noAction;
                if (!a.action) throw bad("action must be smash, grab, open, keypad or plant");
                const Value *d = e.find("dict"), *cl = e.find("clip");
                a.anim.dict = d && d->is_string() ? hash32(d->as_string()) : 0;
                a.anim.clip = cl && cl->is_string() ? hash32(cl->as_string()) : 0;
                if (!a.anim.any()) throw bad("dict and clip must be names or their joaat (\"0x...\")");
                if (const Value *ms = e.find("ms")) {
                    if (!ms->is_number() || ms->as_number() < 100 || ms->as_number() > 20000) throw bad("ms must be 100-20000");
                    a.ms = std::uint32_t(ms->as_number());
                }
                if (c.anims.size() >= rworld::maxActionAnims) throw bad("at most 16");
                c.anims.push_back(a);
            }
        }
        return c;
    }
    /// A model name ("prop_am_till_01a", murmur64) or its key ("0x..." 16 hex digits); 0 when neither.
    static std::uint64_t model(const std::string &s) {
        if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
            std::uint64_t v = 0;
            return rworld::detail::hex(std::string_view(s).substr(2), 16, v) ? v : 0;
        }
        if (s.empty() || s.size() > 96) return 0;
        for (const char ch : s)
            if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_')) return 0;
        return rworld::modelKey(s);
    }
    /// A name (joaat) or "0x..." 8 hex digits; 0 when neither.
    static std::uint32_t hash32(const std::string &s) {
        if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
            std::uint64_t v = 0;
            return rworld::detail::hex(std::string_view(s).substr(2), 8, v) ? std::uint32_t(v) : 0;
        }
        if (s.empty() || s.size() > 128) return 0;
        return rworld::joaat(s);
    }

    RobberyWorldService(Config c, Hooks h) : c_(std::move(c)), h_(std::move(h)), book_(c_.book) {}
    bool enabled() const { return c_.enabled; }
    RobberyWorldBook &book() { return book_; }
    const Config &config() const { return c_; }

    /// The session's connection negotiated robberyWorldCapability (on) or ended (off).
    void setClient(const std::string &session, bool on) {
        book_.setClient(session, on, now());
        if (on) clients_[session] = {};
        else clients_.erase(session);
        flushExpired();
    }

    /// "robbery-fixture ..." from a session's game.
    std::pair<bool, std::string> command(const std::string &session, const std::vector<std::string> &words) {
        if (!book_.client(session)) return {false, "unsupported: this client did not negotiate robbery world state"};
        const auto r = rworld::parseReport(words);
        if (!r) return {false, "invalid: usage robbery-fixture <site> <kind> <model> <x> <y> <z> <value> <flags> [<dict> <clip>]"};
        const auto at = h_.where ? h_.where(session) : std::nullopt;
        const auto o = book_.report(session, *r, at, now());
        using V = RobberyWorldBook::Verdict;
        char line[400];
        std::snprintf(line, sizeof line,
                      "{\"event\":\"robbery_fixture\",\"session\":\"%s\",\"verdict\":\"%s\",\"reason\":\"%s\",\"site\":\"%08x\",\"kind\":\"%s\","
                      "\"model\":\"%016llx\",\"flags\":%u,\"added\":%u,\"value\":%.2f,\"x\":%.2f,\"y\":%.2f,\"z\":%.2f}\n",
                      jsonSafe(session).c_str(), o.verdict == V::accepted ? "accepted" : o.verdict == V::unchanged ? "unchanged" : "refused",
                      jsonSafe(o.reason).c_str(), unsigned(r->site), std::string(rworld::kindName(r->kind)).c_str(),
                      static_cast<unsigned long long>(r->model), unsigned(r->flags), unsigned(o.added), double(r->value), double(r->x),
                      double(r->y), double(r->z));
        if (o.verdict != V::unchanged) std::cout << line;
        // Accepted, and "already" (another player got there first: added = 0, first = false; the earnings side pays the first only).
        if ((o.verdict == V::accepted || o.verdict == V::unchanged) && h_.emit) {
            char model[20], site[12];
            std::snprintf(model, sizeof model, "%016llx", static_cast<unsigned long long>(o.fixture.model));
            std::snprintf(site, sizeof site, "%08x", unsigned(o.site));
            h_.emit("sixm.robbery.fixture",
                    Value::map({{"session", Value(session)}, {"character_id", Value(h_.character ? h_.character(session) : std::string{})},
                                {"site", Value(std::int64_t(o.site))}, {"site_hex", Value(std::string(site))}, {"instance", Value(o.instance)},
                                {"kind", Value(std::string(rworld::kindName(o.fixture.kind)))}, {"model", Value(std::string(model))},
                                {"flags", Value(std::int64_t(o.fixture.flags))}, {"added", Value(std::int64_t(o.added))},
                                {"first", Value(o.verdict == V::accepted && o.added != 0)},
                                {"value", Value(double(o.fixture.value))}, {"x", Value(double(o.fixture.x))}, {"y", Value(double(o.fixture.y))},
                                {"z", Value(double(o.fixture.z))}}));
        }
        flushExpired();
        if (o.verdict == V::refused) return {false, o.reason};
        return {true, o.verdict == V::accepted ? "ok" : "already"};
    }

    /// Resets a site (0: every site) of an instance (nullopt: every instance). Returns how many sites were reset.
    std::size_t reset(std::uint32_t site, const std::optional<std::string> &instance, const std::string &reason) {
        std::vector<RobberyWorldBook::SiteKey> done;
        if (instance) done = book_.reset(*instance, site, now());
        else
            for (const auto &key : book_.sites())
                if (!site || key.second == site)
                    for (auto &k : book_.reset(key.first, key.second, now())) done.push_back(k);
        for (const auto &k : done) announceReset(k, reason);
        return done.size();
    }

    /// No idle reset of the site (every instance when nullopt) for `ms` from now (0 lifts it): a resource runs the place's
    /// cooldown and puts it back itself (0.2.43 final review, msix.robbery_world.hold).
    void hold(std::uint32_t site, const std::optional<std::string> &instance, Ms ms) { book_.hold(site, instance, ms ? now() + ms : 0); }
    /// The session negotiated robberyWorldCapability: its game reports the fixtures it robs (msix.robbery_world.client).
    bool client(const std::string &session) const { return book_.client(session); }

    /// Every server tick.
    void update() {
        const Ms t = now();
        for (const auto &r : book_.tick(t)) announceReset(r.site, r.reason);
        flushExpired();
        if (t < nextDeliver_) return;
        nextDeliver_ = t + deliverMs;
        for (auto &[session, c] : clients_) {
            const auto at = h_.where ? h_.where(session) : std::nullopt;
            if (at && (!c.placed || t >= c.resendAt)) {
                // Placed again (a spawn, a respawn): the config and every site near at once, again 3 s and 10 s later, then
                // every resendMs (a client drops notices until its game shows the world: none is lost for long).
                if (!c.placed) c.sends = 0;
                c.placed = true;
                ++c.sends;
                c.resendAt = t + (c.sends == 1 ? 3000 : c.sends == 2 ? 7000 : resendMs);
                sendConfig(session);
                book_.resend(session);
            }
            if (!at) c.placed = false;
            for (const auto &d : book_.deliver(session, at, t)) sendSite(session, d);
        }
    }

    /// msix.robbery_world.state: a site's fixtures for resources.
    Value state(std::uint32_t site, const std::optional<std::string> &instance) const {
        Value::Array list;
        for (const auto &key : book_.sites()) {
            if (key.second != site || (instance && key.first != *instance)) continue;
            for (const auto &f : book_.fixtures(key.first, key.second, now())) {
                char model[20];
                std::snprintf(model, sizeof model, "%016llx", static_cast<unsigned long long>(f.model));
                list.push_back(Value::map({{"instance", Value(key.first)}, {"kind", Value(std::string(rworld::kindName(f.kind)))},
                                           {"model", Value(std::string(model))}, {"flags", Value(std::int64_t(f.flags))},
                                           {"value", Value(double(f.value))}, {"x", Value(double(f.x))}, {"y", Value(double(f.y))},
                                           {"z", Value(double(f.z))}}));
            }
        }
        return Value(std::move(list));
    }

  private:
    struct Client {
        bool placed{};
        int sends{};
        Ms resendAt{};
    };
    static Ms now() {
        return Ms(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    }
    static std::string jsonSafe(const std::string &s) {
        std::string out;
        for (const char ch : s.substr(0, 120)) out += (ch == '"' || ch == '\\' || std::uint8_t(ch) < 0x20) ? '?' : ch;
        return out;
    }
    void post(const std::string &session, const std::string &name, Json data) {
        if (h_.notice) h_.notice(session, name, ui::eventText(name, std::move(data), false));
    }
    void sendConfig(const std::string &session) {
        post(session, "robbery.world",
             Json::object({{"enabled", Json(true)}, {"catalogue", Json(rworld::formatCatalogue(c_.book.catalogue))},
                                {"anims", Json(rworld::formatActionAnims(c_.anims))}, {"explosion", Json(std::int64_t(c_.explosionType))},
                                {"shake", Json(c_.explosionShake)}, {"fresh_ms", Json(std::int64_t(c_.freshMs))}}));
    }
    void sendSite(const std::string &session, const RobberyWorldBook::Delivery &d) {
        char site[12];
        std::snprintf(site, sizeof site, "%08x", unsigned(d.site.second));
        if (d.gone) {
            post(session, "robbery.site", Json::object({{"site", Json(std::string(site))}, {"instance", Json(d.site.first)},
                                                             {"gone", Json(true)}}));
            return;
        }
        const std::size_t parts = std::max<std::size_t>(1, (d.fixtures.size() + rworld::partFixtures - 1) / rworld::partFixtures);
        for (std::size_t p = 0; p < parts; ++p) {
            const std::size_t from = p * rworld::partFixtures, n = std::min(rworld::partFixtures, d.fixtures.size() - std::min(from, d.fixtures.size()));
            post(session, "robbery.site",
                 Json::object({{"site", Json(std::string(site))}, {"instance", Json(d.site.first)},
                                    {"rev", Json(std::to_string(d.rev))}, {"reset", Json(std::int64_t(d.reset))}, {"owner", Json(d.owner)},
                                    {"part", Json(std::int64_t(p + 1))}, {"parts", Json(std::int64_t(parts))},
                                    {"fixtures", Json(rworld::formatFixtures(n ? &d.fixtures[from] : nullptr, n))}}));
        }
    }
    void announceReset(const RobberyWorldBook::SiteKey &k, const std::string &reason) {
        char line[200];
        std::snprintf(line, sizeof line, "{\"event\":\"robbery_world_reset\",\"site\":\"%08x\",\"instance\":\"%s\",\"reason\":\"%s\"}\n",
                      unsigned(k.second), jsonSafe(k.first).c_str(), jsonSafe(reason).c_str());
        std::cout << line;
        if (h_.emit)
            h_.emit("sixm.robbery.reset", Value::map({{"site", Value(std::int64_t(k.second))}, {"instance", Value(k.first)}, {"reason", Value(reason)}}));
    }
    void flushHandovers() {
        for (const auto &h : book_.takeHandovers()) {
            char line[300];
            std::snprintf(line, sizeof line, "{\"event\":\"robbery_world_owner\",\"site\":\"%08x\",\"from\":\"%s\",\"to\":\"%s\",\"reason\":\"%s\"}\n",
                          unsigned(h.site.second), jsonSafe(h.from).c_str(), jsonSafe(h.to).c_str(), jsonSafe(h.reason).c_str());
            std::cout << line;
            if (h_.emit)
                h_.emit("sixm.robbery.owner", Value::map({{"site", Value(std::int64_t(h.site.second))}, {"instance", Value(h.site.first)},
                                                          {"session", Value(h.to)}, {"previous", Value(h.from)}, {"reason", Value(h.reason)}}));
        }
    }
    void flushExpired() {
        flushHandovers();
        for (const auto &e : book_.takeExpired())
        {
            char line[160];
            std::snprintf(line, sizeof line, "{\"event\":\"robbery_charge_gone\",\"site\":\"%08x\",\"reason\":\"%s\"}\n", unsigned(e.site.second),
                          e.reason.c_str());
            std::cout << line;
        }
    }

    Config c_;
    Hooks h_;
    RobberyWorldBook book_;
    std::map<std::string, Client> clients_;
    Ms nextDeliver_{};
};

}  // namespace sixm
