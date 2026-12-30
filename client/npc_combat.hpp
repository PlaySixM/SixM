#pragma once
// Shared world v1 (feature/shared-world-v1), client side: the notices the server sends about NPC fights and crew
// dispatch (npc.hit, police.crew) into the game channel SixMNpcCombatV1, and the game module's events (SixMNpcEventsV1:
// engage, hit, body, adopt, release) into the gameplay commands npc-engage / npc-hit / npc-body / npc-adopt /
// npc-release (server/combat.cpp npcCommand). Pure logic (no Windows, no game): tests/shared_world_v1.cpp; the channel
// side is client/npc_channel.hpp, the headless test client's own fighting below (tests/shared-combat.ps1).
#include "protocol/codec.hpp"
#include "shared/npc_behaviour.hpp"
#include "shared/npc_combat_channel.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace sixm {

namespace npcjson {
/// The value text after "key": in a flat JSON object our server wrote (numbers, strings, arrays of numbers).
inline std::optional<std::string_view> raw(std::string_view text, std::string_view key) {
    const std::string pattern = "\"" + std::string(key) + "\":";
    const auto at = text.find(pattern);
    if (at == std::string_view::npos) return std::nullopt;
    return text.substr(at + pattern.size());
}
template <class T> bool number(std::string_view text, std::string_view key, T &out) {
    const auto r = raw(text, key);
    if (!r) return false;
    std::string_view v = *r;
    while (!v.empty() && v.front() == ' ') v.remove_prefix(1);
    double d{};
    const auto [p, ec] = std::from_chars(v.data(), v.data() + v.size(), d);
    if (ec != std::errc{} || !std::isfinite(d)) return false;
    out = T(d);
    return true;
}
inline bool boolean(std::string_view text, std::string_view key, bool &out) {
    const auto r = raw(text, key);
    if (!r) return false;
    if (r->starts_with("true")) return out = true, true;
    if (r->starts_with("false")) return out = false, true;
    return false;
}
inline bool string(std::string_view text, std::string_view key, std::string &out) {
    const auto r = raw(text, key);
    if (!r || !r->starts_with("\"")) return false;
    const auto end = r->find('"', 1);
    if (end == std::string_view::npos) return false;
    out = std::string(r->substr(1, end - 1));
    return true;
}
inline bool numbers(std::string_view text, std::string_view key, std::vector<std::uint64_t> &out, std::size_t max) {
    const auto r = raw(text, key);
    if (!r || !r->starts_with("[")) return false;
    const auto end = r->find(']');
    if (end == std::string_view::npos) return false;
    std::string_view list = r->substr(1, end - 1);
    out.clear();
    while (!list.empty() && out.size() < max) {
        while (!list.empty() && (list.front() == ',' || list.front() == ' ')) list.remove_prefix(1);
        if (list.empty()) break;
        std::uint64_t v{};
        const auto [p, ec] = std::from_chars(list.data(), list.data() + list.size(), v);
        if (ec != std::errc{}) return false;
        out.push_back(v);
        list.remove_prefix(std::size_t(p - list.data()));
    }
    return true;
}
}  // namespace npcjson

class NpcCombatClient {
  public:
    /// `caps`: the welcome's capabilities (what this session was granted).
    explicit NpcCombatClient(Id caps, Id self) : caps_(caps), self_(self) {}
    bool combat() const { return (caps_ & npcCombatCapability) != 0; }
    bool handover() const { return (caps_ & npcHandoverCapability) != 0; }
    bool clerks() const { return (caps_ & robberyClerkCapability) != 0; }
    bool crew() const { return (caps_ & crewDispatchCapability) != 0; }
    /// Area models (0.2.43 world-sync): the server runs the population for this session.
    bool population() const { return (caps_ & populationCapability) != 0; }
    /// Crime witnesses: the server takes "crime-witnessed" ("player.combat" witness_reports, the presentation record).
    void setWitness(bool on) { witness_ = on; }
    bool witness() const { return witness_; }

    /// A server notice (the wire JSON). True when it was one of ours.
    bool notice(std::string_view text) {
        if (text.size() > 4096) return false;
        if (combat() && text.find("\"name\":\"npc.hit\"") != std::string_view::npos) {
            NpcHitV1 h{};
            std::string kind;
            if (!npcjson::number(text, "entity", h.entity) || !npcjson::number(text, "damage", h.damage) || h.damage <= 0) return true;
            npcjson::number(text, "attacker", h.attacker);
            npcjson::number(text, "weapon", h.weapon);
            h.melee = npcjson::string(text, "kind", kind) && kind == "m" ? 1 : 0;
            h.serial = ++hitSerial_;
            hits_.push_back(h);
            while (hits_.size() > NpcCombatV1::hitCapacity) hits_.pop_front();
            ++hitsReceived;
            return true;
        }
        if (crew() && text.find("\"name\":\"police.crew\"") != std::string_view::npos) {
            std::vector<std::uint64_t> list;
            int stars = 0;
            bool off = false;
            npcjson::numbers(text, "crew", list, NpcCombatV1::crewCapacity);
            npcjson::number(text, "stars", stars);
            npcjson::boolean(text, "dispatch_off", off);
            crew_ = std::move(list);
            stars_ = std::clamp(stars, 0, 5);
            dispatchOff_ = off;
            ++crewNotices;
            return true;
        }
        return false;
    }

    /// The record for the game (every pass).
    void fill(NpcCombatV1 &r, std::uint64_t epoch, std::uint64_t writtenUs) const {
        r = {};
        r.epoch = epoch;
        r.writtenUs = writtenUs;
        r.self = self_;
        r.flags = (combat() ? NpcCombatV1::flagCombat : 0) | (handover() ? NpcCombatV1::flagHandover : 0) |
                  (clerks() ? NpcCombatV1::flagClerks : 0) | (crew() ? NpcCombatV1::flagCrew : 0) |
                  (crew() && dispatchOff_ ? NpcCombatV1::flagDispatchOff : 0);
        r.hitSerial = hitSerial_;
        for (const auto &h : hits_) r.hits[r.hitCount++] = h;
        r.stars = stars_;
        for (const auto c : crew_) r.crew[r.crewCount++] = c;
    }

    /// One game event, its position already in the server frame (x, y, z, heading degrees). Returns the command to send
    /// now ("" none: throttled, coalesced into a later flush(), or not granted).
    std::string event(const NpcEventV1 &e, float x, float y, float z, float heading, std::uint64_t nowMs) {
        char line[200];
        switch (e.type) {
        case NpcEventV1::engage: {
            if (!combat() || !e.entity || e.reason < 1 || e.reason > 3) return {};
            auto &last = engagedAt_[e.entity];
            if (last && nowMs - last < engageEveryMs) return {};
            last = nowMs ? nowMs : 1;
            std::snprintf(line, sizeof line, "npc-engage %llu %c", (unsigned long long)e.entity, "?asm"[e.reason]);
            return line;
        }
        case NpcEventV1::hit: {
            if (!combat() || !e.entity || !e.hits) return {};
            auto &p = pending_[{e.entity, e.weapon, e.melee}];
            p += std::min<std::uint32_t>(e.hits, 20);
            return {};
        }
        case NpcEventV1::body:
            if (!e.entity || !e.grant || e.state >= npcb::stateCount) return {};
            if (!combat() && !(clerks() && e.state >= 1 && e.state <= 3)) return {};
            std::snprintf(line, sizeof line, "npc-body %llu %llu %u %.2f %.2f %.2f %.1f %llu", (unsigned long long)e.entity,
                          (unsigned long long)e.grant, unsigned(e.state), double(x), double(y), double(z), double(heading),
                          (unsigned long long)e.other);
            return line;
        case NpcEventV1::adopt:
            if (!clerks() || !e.other || !e.model) return {};
            std::snprintf(line, sizeof line, "npc-adopt %08x %016llX %.2f %.2f %.2f %.1f", unsigned(e.other & 0xFFFFFFFFu),
                          (unsigned long long)e.model, double(x), double(y), double(z), double(heading));
            return line;
        case NpcEventV1::release:
            if (!clerks() || !e.entity) return {};
            std::snprintf(line, sizeof line, "npc-release %llu", (unsigned long long)e.entity);
            return line;
        case NpcEventV1::witness:  // an NPC this game runs saw another player's crime (generation 0: by entity)
            if (!witness_ || !e.entity || !e.other || e.reason < 1 || e.reason > 4 || e.other == self_) return {};
            std::snprintf(line, sizeof line, "crime-witnessed %llu 0 %u %llu", (unsigned long long)e.other, unsigned(e.reason),
                          (unsigned long long)e.entity);
            return line;
        case NpcEventV1::zone:  // a person or car of the game's own population near the player (area models)
            if (!population() || !e.model || (e.reason != NpcEventV1::zonePerson && e.reason != NpcEventV1::zoneCar)) return {};
            std::snprintf(line, sizeof line, "npc-zone %c %016llX %.1f %.1f %.1f", e.reason == NpcEventV1::zoneCar ? 'c' : 'p',
                          (unsigned long long)e.model, double(x), double(y), double(z));
            return line;
        default: return {};
        }
    }
    /// Coalesced hits ("npc-hit"), at most one command per NPC and weapon every flushEveryMs.
    std::vector<std::string> flush(std::uint64_t nowMs) {
        std::vector<std::string> out;
        if (pending_.empty() || (flushedAt_ && nowMs - flushedAt_ < flushEveryMs)) return out;
        flushedAt_ = nowMs ? nowMs : 1;
        for (const auto &[k, hits] : pending_) {
            char line[120];
            std::snprintf(line, sizeof line, "npc-hit %llu %x %u %c", (unsigned long long)k.entity, unsigned(k.weapon),
                          unsigned(std::min<std::uint32_t>(hits, 8)), k.melee ? 'm' : 'f');
            out.push_back(line);
        }
        pending_.clear();
        return out;
    }
    void setSelf(Id self) { self_ = self; }
    const std::deque<NpcHitV1> &hits() const { return hits_; }
    const std::vector<std::uint64_t> &crewList() const { return crew_; }
    int stars() const { return stars_; }
    bool dispatchOff() const { return dispatchOff_; }
    static constexpr std::uint64_t engageEveryMs = 1000, flushEveryMs = 100;
    std::uint64_t hitsReceived{}, crewNotices{};

  private:
    struct Key {
        std::uint64_t entity{};
        std::uint32_t weapon{};
        std::uint8_t melee{};
        bool operator<(const Key &o) const {
            return entity != o.entity ? entity < o.entity : weapon != o.weapon ? weapon < o.weapon : melee < o.melee;
        }
    };
    Id caps_{}, self_{};
    bool witness_{};
    std::uint32_t hitSerial_{};
    std::deque<NpcHitV1> hits_;
    std::vector<std::uint64_t> crew_;
    int stars_{};
    bool dispatchOff_{};
    std::map<std::uint64_t, std::uint64_t> engagedAt_;
    std::map<Key, std::uint32_t> pending_;
    std::uint64_t flushedAt_{};
};

/// The headless test client's NPC fights (no game): it attacks the nearest server NPC after a while; an NPC it runs
/// takes the damage of its own hits and of the hits the server forwards, ragdolls on the first and dies at 100.
class HeadlessFighter {
  public:
    struct Body {
        int damage{};
        std::uint8_t state{};      ///< reported
        std::uint64_t lastDamager{};
    };
    /// A forwarded hit (npc.hit) or one of this client's own on an NPC it runs: the body report to send, if any.
    std::optional<NpcEventV1> damage(std::uint64_t entity, std::uint64_t grant, std::uint64_t damager, int amount) {
        auto &b = bodies_[entity];
        if (b.state == npcb::dead) return std::nullopt;
        b.damage += amount;
        b.lastDamager = damager;
        const std::uint8_t want = b.damage >= 100 ? std::uint8_t(npcb::dead) : std::uint8_t(npcb::ragdoll);
        if (want == b.state) return std::nullopt;
        b.state = want;
        NpcEventV1 e{};
        e.type = NpcEventV1::body;
        e.entity = entity;
        e.grant = grant;
        e.state = want;
        e.other = want == npcb::dead ? damager : 0;
        return e;
    }
    std::uint8_t state(std::uint64_t entity) const {
        const auto it = bodies_.find(entity);
        return it == bodies_.end() ? std::uint8_t(npcb::normal) : it->second.state;
    }

  private:
    std::map<std::uint64_t, Body> bodies_;
};

}  // namespace sixm
